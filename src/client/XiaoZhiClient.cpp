#include "XiaoZhiClient.h"
#include "client/McpTools.h"
#include "Config.h"
#include "tests/TestAudio.h"
#include "SystemLogger.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <LittleFS.h>
#include "esp_websocket_client.h"
#include <opus.h>
#include "drivers/MotorDriver.h"
#include "drivers/CobLedDriver.h"
#include "drivers/SensorDriver.h"
#include "drivers/DisplayDriver.h"
#include "drivers/AudioDriver.h"
#include "os/SpaceOS_WindowManager.h"
#include "services/PeripheralControlService.h"

static Preferences sysPrefs;
static String s_lastAuthCode = "";
static esp_websocket_client_handle_t s_wsClient = nullptr;
static bool s_wsConnected = false;
static uint32_t s_lastWsDisconnectMs = 0;
static uint32_t s_wsReconnectBackoffMs = 3000;
static volatile bool s_isRestartingWs = false;
static bool s_cachedDeviceBound = false;
static uint32_t s_lastBoundCheckMs = 0;
static String s_wsUri = "";
static String s_wsHeaders = "";
static String s_sessionId = "";
static String s_lastSttText = "";
static String s_lastLlmText = "";
static String s_lastTtsSentence = "";
static String s_lastAiFullReply = "";
static String s_lastEmotion = "happy";
static volatile bool s_sttReceived = false;
static volatile bool s_llmReceived = false;
static volatile bool s_ttsReceived = false;
static volatile bool s_ttsFinished = true;
static volatile uint32_t s_lastAiReplyTime = 0;
static volatile bool s_localIntentHandled = false;
static uint32_t s_localIntentHandledMs = 0;
static String s_localIntentReplyText = "";
static volatile bool s_asyncConvAbort = false;

// Cấu hình AI Backend: 0 = XiaoZhi Cloud Hub, 1 = PC Local AI Gateway (Decor AI)
static int s_aiBackend = 1;
static String s_pcGatewayIp = "192.168.1.8";
static int s_pcGatewayPort = 8765;
static String s_aiModel = "gemini-flash-lite-latest";
static String s_ttsVoice = "vi-VN-HoaiMyNeural";
static String s_aiName = "XiaoZhi";
static String s_wakeWord = "XiaoZhi ơi";
static bool s_voiceWakeEnabled = true;
static bool s_liveModeEnabled = true;
static volatile bool s_voiceWakeTriggered = false;
static volatile bool s_voiceExitTriggered = false;
static bool s_aiConfigLoaded = false;

static void loadAIConfigIfNeeded() {
  if (s_aiConfigLoaded) return;
  s_aiConfigLoaded = true;
  if (LittleFS.exists(FILE_CONFIG)) {
    File file = LittleFS.open(FILE_CONFIG, "r");
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, file);
    file.close();
    if (!err) {
      if (doc["ai_backend"].is<int>()) {
        s_aiBackend = doc["ai_backend"].as<int>();
      }
      if (doc["pc_gateway_ip"].is<const char*>()) {
        s_pcGatewayIp = doc["pc_gateway_ip"].as<String>();
        if (s_pcGatewayIp == "192.168.1.238" || s_pcGatewayIp.length() == 0) {
          s_pcGatewayIp = "192.168.1.8";
        }
      }
      if (doc["pc_gateway_port"].is<int>()) {
        s_pcGatewayPort = doc["pc_gateway_port"].as<int>();
      }
      if (doc["ai_model"].is<const char*>()) {
        s_aiModel = doc["ai_model"].as<String>();
      }
      if (doc["tts_voice"].is<const char*>()) {
        s_ttsVoice = doc["tts_voice"].as<String>();
      }
      if (doc["ai_name"].is<const char*>()) {
        String n = doc["ai_name"].as<String>();
        n.trim();
        if (n.length() > 0) s_aiName = n;
      }
      if (doc["wake_word"].is<const char*>()) {
        String w = doc["wake_word"].as<String>();
        w.trim();
        if (w.length() > 0) s_wakeWord = w;
      }
      if (doc["voice_wake_enabled"].is<bool>()) {
        s_voiceWakeEnabled = doc["voice_wake_enabled"].as<bool>();
      }
      if (doc["live_mode_enabled"].is<bool>()) {
        s_liveModeEnabled = doc["live_mode_enabled"].as<bool>();
      }
    }
  }
}

static OpusDecoder* s_opusDecoder = nullptr;
static int16_t* s_pcmDecodeBuf = nullptr; // Cấp phát trong PSRAM khi cần

static void ensureOpusDecoder() {
  if (s_opusDecoder == nullptr) {
    int err = OPUS_OK;
    s_opusDecoder = opus_decoder_create(16000, 1, &err);
    if (err == OPUS_OK && s_opusDecoder != nullptr) {
      Serial.println("✅ [OPUS] Đã khởi tạo Opus Decoder 16000Hz Mono cho XiaoZhi Cloud TTS!");
    } else {
      Serial.printf("❌ [OPUS] Lỗi khởi tạo Opus Decoder (err=%d)\n", err);
    }
  }
  if (s_pcmDecodeBuf == nullptr) {
    s_pcmDecodeBuf = psramFound() ? (int16_t*)ps_malloc(1920 * sizeof(int16_t)) : (int16_t*)malloc(1920 * sizeof(int16_t));
  }
}


String XiaoZhiClient::getOrCreateDeviceUuid() {
  sysPrefs.begin("sys", false);
  String uuid = sysPrefs.getString("uuid", "");
  if (uuid.length() < 32) {
    uint8_t u[16];
    esp_fill_random(u, sizeof(u));
    u[6] = (u[6] & 0x0F) | 0x40; // Version 4
    u[8] = (u[8] & 0x3F) | 0x80; // Variant 1
    char buf[37];
    snprintf(buf, sizeof(buf), "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
      u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7],
      u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
    uuid = String(buf);
    sysPrefs.putString("uuid", uuid);
    Serial.printf("✨ Đã tạo UUID thiết bị mới: %s\n", uuid.c_str());
  }
  sysPrefs.end();
  return uuid;
}

String XiaoZhiClient::queryOTA(bool printToSerial) {
  loadAIConfigIfNeeded();
  if (isPcGatewayMode()) {
    if (printToSerial) {
      Serial.println("ℹ️ [AI GATEWAY] Đang chạy chế độ PC Local Gateway, bỏ qua truy vấn XiaoZhi Cloud OTA.");
    }
    return "";
  }

  if (WiFi.status() != WL_CONNECTED) {
    if (printToSerial) {
      Serial.println("⚠️ [XIAOZHI OTA] ESP32 chưa kết nối Wi-Fi, không thể kiểm tra OTA.");
    }
    return "";
  }

  String mac = WiFi.macAddress();
  mac.toLowerCase();
  String uuid = getOrCreateDeviceUuid();

  WiFiClientSecure client;
  client.setInsecure();
  client.setTimeout(2500);

  HTTPClient http;
  http.setTimeout(2500);
  http.begin(client, XIAOZHI_OTA_URL);
  http.setUserAgent(XIAOZHI_USER_AGENT);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Device-Id", mac);
  http.addHeader("Client-Id", uuid);
  http.addHeader("Activation-Version", "1");

  String reqBody = "{\"version\":2,\"mac_address\":\"" + mac + "\",\"uuid\":\"" + uuid + "\",\"board\":\"bread-compact-wifi\",\"board_type\":\"bread-compact-wifi\",\"flash_size\":16777216,\"psram_size\":8388608,\"chip_model_name\":\"esp32s3\",\"application\":{\"name\":\"xiaozhi\",\"version\":\"2.0.0\"}}";
  int httpCode = http.POST(reqBody);
  String payload = "";

  if (httpCode == HTTP_CODE_OK || httpCode == 200) {
    payload = http.getString();

    JsonDocument resDoc;
    DeserializationError err = deserializeJson(resDoc, payload);
    if (!err) {
      // 1. Kiểm tra mã kích hoạt
      bool isPendingActivation = false;
      const char* code = nullptr;
      const char* msg = "";
      if (resDoc["activation"]["code"].is<const char*>()) {
        code = resDoc["activation"]["code"];
        msg = resDoc["activation"]["message"] | "";
        s_lastAuthCode = String(code);
        isPendingActivation = true;
      } else {
        s_lastAuthCode = "";
      }

      // 2. Cập nhật cấu hình vào LittleFS
      JsonDocument cfgDoc;
      if (LittleFS.exists(FILE_CONFIG)) {
        File f = LittleFS.open(FILE_CONFIG, "r");
        deserializeJson(cfgDoc, f);
        f.close();
      }

      if (resDoc["websocket"]["url"].is<const char*>()) {
        cfgDoc["endpoint"] = resDoc["websocket"]["url"].as<const char*>();
      }
      cfgDoc["mac"] = mac;
      cfgDoc["uuid"] = uuid;

      if (isPendingActivation) {
        cfgDoc["bound"] = false;
        cfgDoc["token"] = "";
      } else {
        cfgDoc["bound"] = true;
        const char* token = resDoc["websocket"]["token"] | "test-token";
        cfgDoc["token"] = token;
      }

      File f = LittleFS.open(FILE_CONFIG, "w");
      if (f) {
        serializeJson(cfgDoc, f);
        f.close();
      }
      s_lastBoundCheckMs = 0; // Xóa cache để cập nhật ngay trạng thái bound

      // Nếu thiết bị đã liên kết và chưa kết nối WebSocket, tự động khởi chạy WebSocket nền
      if (!isPendingActivation && s_wsClient == nullptr) {
        startWebSocket();
      }

      if (printToSerial) {
        Serial.println("\n==================================================================");
        Serial.println("🚀 [XIAOZHI OTA] PHẢN HỒI TỪ MÁY CHỦ XIAOZHI (HTTP 200 OK)");
        Serial.println("==================================================================");
        Serial.printf("📡 Device Hardware MAC : %s\n", mac.c_str());
        Serial.printf("🆔 Device Client UUID  : %s\n", uuid.c_str());
        Serial.println("------------------------------------------------------------------");
        if (isPendingActivation) {
          Serial.println("🔑 TRẠNG THÁI: CHƯA LIÊN KẾT (CẦN THÊM THIẾT BỊ TRÊN XIAOZHI.ME)");
          Serial.printf("👉 MÃ XÁC THỰC (AUTH CODE) : >>>  %s  <<<\n", code);
          if (strlen(msg) > 0) {
            Serial.printf("💬 Hướng dẫn từ XiaoZhi     : %s\n", msg);
          }
          Serial.printf("🌐 Hãy mở https://xiaozhi.me -> Thêm thiết bị -> Nhập MAC [%s] và Mã [%s]\n", mac.c_str(), code);
        } else {
          Serial.println("🎉 TRẠNG THÁI: THIẾT BỊ ĐÃ LIÊN KẾT THÀNH CÔNG VỚI TÀI KHOẢN XIAOZHI!");
          Serial.printf("🔑 Token                     : %s\n", (const char*)(resDoc["websocket"]["token"] | "test-token"));
          Serial.println("💾 Đã tự động cập nhật cờ ĐÃ LIÊN KẾT (bound=true) vào /config.json!");
        }
        if (resDoc["websocket"]["url"].is<const char*>()) {
          Serial.printf("🌐 WebSocket Server Endpoint : %s\n", resDoc["websocket"]["url"].as<const char*>());
        }
        if (resDoc["mqtt"]["endpoint"].is<const char*>()) {
          Serial.printf("⚡ MQTT Broker               : %s\n", resDoc["mqtt"]["endpoint"].as<const char*>());
          Serial.printf("📦 MQTT Client ID            : %s\n", resDoc["mqtt"]["client_id"].as<const char*>());
        }
        if (resDoc["server_time"]["timestamp"].is<long long>()) {
          Serial.printf("⏰ Server Timestamp          : %lld (Timezone Offset: %d phút)\n",
                        resDoc["server_time"]["timestamp"].as<long long>(),
                        resDoc["server_time"]["timezone_offset"].as<int>());
        }
        Serial.println("------------------------------------------------------------------");
        Serial.println("📄 [NỘI DUNG RAW JSON TỪ XIAOZHI]:");
        Serial.println(payload);
        Serial.println("==================================================================\n");
      }
    }
  } else {
    String errPayload = http.getString();
    if (printToSerial) {
      Serial.printf("❌ [XIAOZHI OTA] Lỗi gọi API (HTTP %d): %s\n", httpCode, errPayload.c_str());
    }
  }

  http.end();
  return payload;
}

void XiaoZhiClient::getAIConfig(JsonDocument& doc) {
  loadAIConfigIfNeeded();
  if (LittleFS.exists(FILE_CONFIG)) {
    File file = LittleFS.open(FILE_CONFIG, "r");
    deserializeJson(doc, file);
    file.close();
  }

  if (!doc["endpoint"].is<const char*>() || strlen(doc["endpoint"]) == 0 || String(doc["endpoint"].as<const char*>()).indexOf("api.xiaozhi.me") != -1) {
    doc["endpoint"] = XIAOZHI_DEFAULT_ENDPOINT;
  }
  if (!doc["token"].is<const char*>()) {
    doc["token"] = "";
  }
  String hwMac = WiFi.macAddress();
  doc["hw_mac"] = hwMac;
  if (!doc["mac"].is<const char*>() || strlen(doc["mac"]) == 0) {
    doc["mac"] = hwMac;
  }
  doc["uuid"] = getOrCreateDeviceUuid();

  // Bổ sung cấu hình Backend PC Gateway & Cá nhân hóa tên AI / Wake Word
  doc["ai_backend"] = s_aiBackend;
  doc["pc_gateway_ip"] = s_pcGatewayIp;
  doc["pc_gateway_port"] = s_pcGatewayPort;
  doc["ai_model"] = s_aiModel;
  doc["tts_voice"] = s_ttsVoice;
  doc["ai_name"] = s_aiName;
  doc["wake_word"] = s_wakeWord;
  doc["voice_wake_enabled"] = s_voiceWakeEnabled;
  doc["live_mode_enabled"] = s_liveModeEnabled;
}

bool XiaoZhiClient::saveAIConfig(const String& body) {
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body);
  if (err) return false;

  loadAIConfigIfNeeded();
  JsonDocument fullDoc;
  if (LittleFS.exists(FILE_CONFIG)) {
    File rf = LittleFS.open(FILE_CONFIG, "r");
    if (rf) {
      deserializeJson(fullDoc, rf);
      rf.close();
    }
  }

  for (JsonPairConst kv : doc.as<JsonObjectConst>()) {
    fullDoc[kv.key()] = kv.value();
  }

  if (fullDoc["ai_backend"].is<int>()) s_aiBackend = fullDoc["ai_backend"].as<int>();
  if (fullDoc["pc_gateway_ip"].is<const char*>()) s_pcGatewayIp = fullDoc["pc_gateway_ip"].as<String>();
  if (fullDoc["pc_gateway_port"].is<int>()) s_pcGatewayPort = fullDoc["pc_gateway_port"].as<int>();
  if (fullDoc["ai_model"].is<const char*>()) s_aiModel = fullDoc["ai_model"].as<String>();
  if (fullDoc["tts_voice"].is<const char*>()) s_ttsVoice = fullDoc["tts_voice"].as<String>();
  if (fullDoc["ai_name"].is<const char*>()) {
    String n = fullDoc["ai_name"].as<String>();
    n.trim();
    if (n.length() > 0) s_aiName = n;
  }
  if (fullDoc["wake_word"].is<const char*>()) {
    String w = fullDoc["wake_word"].as<String>();
    w.trim();
    if (w.length() > 0) s_wakeWord = w;
  }
  if (fullDoc["voice_wake_enabled"].is<bool>()) {
    s_voiceWakeEnabled = fullDoc["voice_wake_enabled"].as<bool>();
  }
  if (fullDoc["live_mode_enabled"].is<bool>()) {
    s_liveModeEnabled = fullDoc["live_mode_enabled"].as<bool>();
  }

  fullDoc["ai_name"] = s_aiName;
  fullDoc["wake_word"] = s_wakeWord;
  fullDoc["voice_wake_enabled"] = s_voiceWakeEnabled;
  fullDoc["live_mode_enabled"] = s_liveModeEnabled;

  File file = LittleFS.open(FILE_CONFIG, "w");
  if (!file) return false;
  serializeJson(fullDoc, file);
  file.close();

  s_lastBoundCheckMs = 0; // Xóa cache để cập nhật ngay trạng thái bound
  s_aiConfigLoaded = true;
  Serial.println("✅ Đã cập nhật cấu hình AI (Backend, PC Gateway, Model) vào LittleFS!");

  // Khởi động lại kết nối WebSocket với backend mới
  stopWebSocket();
  startWebSocket();
  return true;
}

int XiaoZhiClient::getAiBackend() { loadAIConfigIfNeeded(); return s_aiBackend; }
void XiaoZhiClient::setAiBackend(int backend) { s_aiBackend = backend; }
String XiaoZhiClient::getPcGatewayIp() {
  loadAIConfigIfNeeded();
  if (s_pcGatewayIp == "192.168.1.238" || s_pcGatewayIp.length() == 0) {
    s_pcGatewayIp = "192.168.1.8";
  }
  return s_pcGatewayIp;
}
void XiaoZhiClient::setPcGatewayIp(const String& ip) { s_pcGatewayIp = ip; }
int XiaoZhiClient::getPcGatewayPort() { loadAIConfigIfNeeded(); return s_pcGatewayPort; }
void XiaoZhiClient::setPcGatewayPort(int port) { s_pcGatewayPort = port; }
String XiaoZhiClient::getAiModel() { loadAIConfigIfNeeded(); return s_aiModel; }
void XiaoZhiClient::setAiModel(const String& model) { s_aiModel = model; }
String XiaoZhiClient::getTtsVoice() { loadAIConfigIfNeeded(); return s_ttsVoice; }
void XiaoZhiClient::setTtsVoice(const String& voice) { s_ttsVoice = voice; }
String XiaoZhiClient::getAiName() {
  loadAIConfigIfNeeded();
  return s_aiName.length() > 0 ? s_aiName : String("XiaoZhi");
}
void XiaoZhiClient::setAiName(const String& name) {
  loadAIConfigIfNeeded();
  String n = name;
  n.trim();
  if (n.length() > 0) {
    s_aiName = n;
    JsonDocument doc;
    doc["ai_name"] = s_aiName;
    String body;
    serializeJson(doc, body);
    saveAIConfig(body);
  }
}
String XiaoZhiClient::getWakeWord() {
  loadAIConfigIfNeeded();
  return s_wakeWord.length() > 0 ? s_wakeWord : (getAiName() + " ơi");
}
void XiaoZhiClient::setWakeWord(const String& word) {
  loadAIConfigIfNeeded();
  String w = word;
  w.trim();
  if (w.length() > 0) {
    s_wakeWord = w;
    JsonDocument doc;
    doc["wake_word"] = s_wakeWord;
    String body;
    serializeJson(doc, body);
    saveAIConfig(body);
  }
}
bool XiaoZhiClient::isVoiceWakeEnabled() {
  loadAIConfigIfNeeded();
  return s_voiceWakeEnabled;
}
void XiaoZhiClient::setVoiceWakeEnabled(bool enabled) {
  loadAIConfigIfNeeded();
  s_voiceWakeEnabled = enabled;
}
bool XiaoZhiClient::isVoiceWakeTriggered() {
  return s_voiceWakeTriggered;
}
void XiaoZhiClient::clearVoiceWakeTrigger() {
  s_voiceWakeTriggered = false;
}
void XiaoZhiClient::triggerVoiceWake(const String& replyText, const String& userText) {
  if (userText.length() > 0) {
    s_lastSttText = userText;
    s_sttReceived = true;
  }
  if (replyText.length() > 0) {
    s_lastAiFullReply = replyText;
    s_llmReceived = true;
    s_lastAiReplyTime = millis();
  }
  s_voiceWakeTriggered = true;
}
bool XiaoZhiClient::isLiveModeEnabled() {
  loadAIConfigIfNeeded();
  return s_liveModeEnabled;
}
void XiaoZhiClient::setLiveModeEnabled(bool enabled) {
  loadAIConfigIfNeeded();
  s_liveModeEnabled = enabled;
}
bool XiaoZhiClient::isVoiceExitTriggered() {
  return s_voiceExitTriggered;
}
void XiaoZhiClient::clearVoiceExitTrigger() {
  s_voiceExitTriggered = false;
}
void XiaoZhiClient::triggerVoiceExit() {
  s_voiceExitTriggered = true;
}
bool XiaoZhiClient::isPcGatewayMode() { loadAIConfigIfNeeded(); return (s_aiBackend == 1); }

bool XiaoZhiClient::updatePcGatewayIpDynamic(const String& newIp, int newPort) {
  if (newIp.length() == 0 || newIp == "0.0.0.0" || newIp == "255.255.255.255") return false;
  loadAIConfigIfNeeded();
  bool changed = false;
  if (s_pcGatewayIp != newIp) {
    s_pcGatewayIp = newIp;
    changed = true;
  }
  if (newPort > 0 && s_pcGatewayPort != newPort) {
    s_pcGatewayPort = newPort;
    changed = true;
  }
  if (changed) {
    Serial.printf("🎯 [AUTO-DISCOVERY] PC AI Gateway cap nhat IP moi: %s:%d -> Tu dong ket noi lai!\n",
                  s_pcGatewayIp.c_str(), s_pcGatewayPort);
    if (isPcGatewayMode()) {
      stopWebSocket();
      startWebSocket();
    }
  }
  return changed;
}

String XiaoZhiClient::getLastAuthCode() {
  return s_lastAuthCode;
}

bool XiaoZhiClient::isDeviceBound() {
  if (isPcGatewayMode()) {
    return true; // Chế độ PC Gateway nội bộ LAN luôn sẵn sàng kết nối, không cần xiaozhi.me
  }
  if (s_lastAuthCode.length() > 0) {
    s_cachedDeviceBound = false;
    return false;
  }
  uint32_t now = millis();
  if (s_lastBoundCheckMs > 0 && (now - s_lastBoundCheckMs < 30000)) {
    return s_cachedDeviceBound;
  }
  s_lastBoundCheckMs = now;

  if (!LittleFS.exists(FILE_CONFIG)) {
    s_cachedDeviceBound = false;
    return false;
  }
  File f = LittleFS.open(FILE_CONFIG, "r");
  if (!f) return s_cachedDeviceBound; // Giữ giá trị cache an toàn nếu LittleFS đang bận
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) return s_cachedDeviceBound;
  if (doc["bound"].is<bool>()) {
    s_cachedDeviceBound = doc["bound"].as<bool>();
    return s_cachedDeviceBound;
  }
  if (doc["token"].is<const char*>()) {
    const char* t = doc["token"];
    s_cachedDeviceBound = (t && strlen(t) > 0);
    return s_cachedDeviceBound;
  }
  s_cachedDeviceBound = false;
  return false;
}

String XiaoZhiClient::getStoredToken() {
  if (!LittleFS.exists(FILE_CONFIG)) return "";
  File f = LittleFS.open(FILE_CONFIG, "r");
  if (!f) return "";
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) return "";
  if (!doc["token"].is<const char*>()) return "";
  return String(doc["token"].as<const char*>());
}

String XiaoZhiClient::getStoredMac() {
  if (LittleFS.exists(FILE_CONFIG)) {
    File f = LittleFS.open(FILE_CONFIG, "r");
    if (f) {
      JsonDocument doc;
      if (!deserializeJson(doc, f)) {
        f.close();
        if (doc["mac"].is<const char*>() && strlen(doc["mac"]) > 0) {
          String m = String(doc["mac"].as<const char*>());
          m.toLowerCase();
          return m;
        }
      } else {
        f.close();
      }
    }
  }
  String m = WiFi.macAddress();
  m.toLowerCase();
  return m;
}

String XiaoZhiClient::getStoredEndpoint() {
  if (LittleFS.exists(FILE_CONFIG)) {
    File f = LittleFS.open(FILE_CONFIG, "r");
    if (f) {
      JsonDocument doc;
      if (!deserializeJson(doc, f)) {
        f.close();
        if (doc["endpoint"].is<const char*>() && strlen(doc["endpoint"]) > 0) {
          return String(doc["endpoint"].as<const char*>());
        }
      } else {
        f.close();
      }
    }
  }
  return String(XIAOZHI_DEFAULT_ENDPOINT);
}

void XiaoZhiClient::unbindDevice() {
  stopWebSocket();
  JsonDocument doc;
  if (LittleFS.exists(FILE_CONFIG)) {
    File f = LittleFS.open(FILE_CONFIG, "r");
    deserializeJson(doc, f);
    f.close();
  }
  doc["bound"] = false;
  doc["token"] = "";
  doc["mac"] = "";
  File f = LittleFS.open(FILE_CONFIG, "w");
  if (f) {
    serializeJson(doc, f);
    f.close();
    Serial.println("🗑️ [XIAOZHI] Đã ngắt kết nối WebSocket và xóa Token, cờ liên kết khỏi /config.json!");
  }

  // Xóa UUID cũ để máy chủ XiaoZhi OTA nhận diện đây là yêu cầu cấp mã OTP mới
  sysPrefs.begin("sys", false);
  sysPrefs.remove("uuid");
  sysPrefs.end();
  Serial.println("✨ [XIAOZHI] Đã làm mới UUID thiết bị.");

  s_lastAuthCode = "";
}

String XiaoZhiClient::askXiaoZhiAI(const String& userText, String& outEmotion, float tempC, float humPct) {
  outEmotion = "happy";
  Serial.println("\n==================================================================");
  Serial.printf("🎙️ [XIAOZHI AI] ESP32 gửi nội dung lên Trợ lý: \"%s\"\n", userText.c_str());

  if (WiFi.status() == WL_CONNECTED) {
    // Nếu chưa kiểm tra OTA / Token lần nào, thử đồng bộ nhanh với XiaoZhi OTA Server
    if (s_lastAuthCode.length() == 0 && !LittleFS.exists(FILE_CONFIG)) {
      queryOTA(false);
    }

    // Gửi truy vấn AI trực tuyến (Tương thích OpenAI JSON API - trả về tiếng Việt không dấu chuẩn ST7789)
    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(8000);

    HTTPClient http;
    if (http.begin(client, "https://text.pollinations.ai/openai")) {
      http.addHeader("Content-Type", "application/json");

      JsonDocument reqDoc;
      reqDoc["model"] = "openai";
      JsonArray messages = reqDoc["messages"].to<JsonArray>();

      JsonObject sysMsg = messages.add<JsonObject>();
      sysMsg["role"] = "system";
      String sysPrompt =
        "Ban la XiaoZhi, tro ly ao AI de thuong tren Tram Decor Vu Tru (ESP32-S3). "
        "QUY TAC BAT BUOC: "
        "1. Chi tra loi bang TIENG VIET KHONG DAU (ASCII) de hien thi dep tren man hinh TFT 240x320. "
        "2. Bat dau cau tra loi bang 1 the bieu cam trong ngoac vuong: [HAPPY], [WINK], [CONFUSED], [COOL], hoac [SLEEPY]. "
        "3. Tra loi tu nhien, thong minh, vui ve, do dai 2-4 cau (khoang 35-65 tu). "
        "Thong so cam bien SHT31 hien tai cua phong: Nhiet do " + String(tempC, 1) + "C, Do am " + String(humPct, 0) + "%.";
      sysMsg["content"] = sysPrompt;

      JsonObject usrMsg = messages.add<JsonObject>();
      usrMsg["role"] = "user";
      usrMsg["content"] = userText;

      String reqBody;
      serializeJson(reqDoc, reqBody);

      int code = http.POST(reqBody);
      if (code == HTTP_CODE_OK || code == 200) {
        String respStr = http.getString();
        http.end();

        JsonDocument respDoc;
        if (!deserializeJson(respDoc, respStr)) {
          const char* content = respDoc["choices"][0]["message"]["content"];
          if (content && strlen(content) > 0) {
            String reply = String(content);
            reply.trim();
            if (reply.indexOf("[WINK]") >= 0) { outEmotion = "wink-left"; reply.replace("[WINK]", ""); }
            else if (reply.indexOf("[CONFUSED]") >= 0) { outEmotion = "confused"; reply.replace("[CONFUSED]", ""); }
            else if (reply.indexOf("[COOL]") >= 0) { outEmotion = "right"; reply.replace("[COOL]", ""); }
            else if (reply.indexOf("[SLEEPY]") >= 0) { outEmotion = "sleepy"; reply.replace("[SLEEPY]", ""); }
            else if (reply.indexOf("[HAPPY]") >= 0) { outEmotion = "happy"; reply.replace("[HAPPY]", ""); }
            reply.trim();
            Serial.printf("🤖 [XIAOZHI CLOUD REPLY] (%s): %s\n", outEmotion.c_str(), reply.c_str());
            Serial.println("==================================================================\n");
            return reply;
          }
        }
      } else {
        http.end();
      }
    }
  }

  // Phản hồi thông minh dự phòng ngay trên ESP32-S3 (kèm thông số cảm biến thực tế & mã kích hoạt XiaoZhi.me)
  String q = userText;
  q.toLowerCase();
  String fallback;
  if (q.indexOf("nhiet do") >= 0 || q.indexOf("thoi tiet") >= 0 || q.indexOf("nong") >= 0) {
    outEmotion = "happy";
    fallback = "Cam bien SHT31 tren Tram Decor dang do duoc nhiet do phong la " + String(tempC, 1) +
               " do C va do am la " + String(humPct, 0) + "%. Khong khi trong phong rat de chiu, ban nho uong du nuoc nhe!";
  } else if (q.indexOf("gio") >= 0 || q.indexOf("hom nay") >= 0) {
    outEmotion = "wink-left";
    struct tm ti;
    if (getLocalTime(&ti, 10)) {
      char tbuf[32];
      snprintf(tbuf, sizeof(tbuf), "%02d:%02d:%02d ngay %02d/%02d", ti.tm_hour, ti.tm_min, ti.tm_sec, ti.tm_mday, ti.tm_mon + 1);
      fallback = String("Bay gio la ") + tbuf + " (Gio chuan NTP GMT+7). Chuc ban mot ngay lam viec tran day nang luong cung Tram Decor Vu Tru!";
    } else {
      fallback = "Dong ho he thong dang hoat dong tren ESP32-S3. Ban co the xem gio lon ngay tren Man Hinh Cho Cyberpunk nhe!";
    }
  } else if (q.indexOf("chuyen") >= 0 || q.indexOf("vui") >= 0 || q.indexOf("vu tru") >= 0) {
    outEmotion = "wink-left";
    fallback = "Ngay xua co mot phi hanh gia mang theo ESP32-S3 len sao Hoa. Khi hoi AI tren tram rang sao Hoa co gi vui, XiaoZhi dap: Co wifi mien phi nhung ping hoi cao 15 phut anh sang!";
  } else if (q.indexOf("tinh nang") >= 0 || q.indexOf("tram") >= 0) {
    outEmotion = "happy";
    fallback = "Tram Decor Vu Tru chay chip ESP32-S3 N16R8 voi 9 ung dung Symbian S40: Man hinh cho NTP, Bieu cam AI, PC HUD, Quan ly Bo nho SD, Do dien ap DIO va Tro ly XiaoZhi!";
  } else {
    outEmotion = "happy";
    fallback = "Xin chao! Minh la tro ly ao XiaoZhi tren Tram Decor Vu Tru ESP32-S3. Hien tai he thong dang chay che do hoi thoai Text thong minh (khong can DAC), san sang tro chuyen cung ban!";
    if (s_lastAuthCode.length() > 0) {
      fallback += " (Ma kich hoat xiaozhi.me: " + s_lastAuthCode + ")";
    }
  }
  Serial.printf("🤖 [XIAOZHI LOCAL REPLY] (%s): %s\n", outEmotion.c_str(), fallback.c_str());
  Serial.println("==================================================================\n");
  return fallback;
}

String XiaoZhiClient::stripVietnameseToAscii(const String& s) {
  String r = s;
  const char* from[] = {
    "á","à","ả","ã","ạ","ă","ắ","ằ","ẳ","ẵ","ặ","â","ấ","ầ","ẩ","ẫ","ậ",
    "Á","À","Ả","Ã","Ạ","Ă","Ắ","Ằ","Ẳ","Ẵ","Ặ","Â","Ấ","Ầ","Ẩ","Ẫ","Ậ",
    "đ","Đ",
    "é","è","ẻ","ẽ","ẹ","ê","ế","ề","ể","ễ","ệ",
    "É","È","Ẻ","Ẽ","Ẹ","Ê","Ế","Ề","Ể","Ễ","Ệ",
    "í","ì","ỉ","ĩ","ị","Í","Ì","Ỉ","Ĩ","Ị",
    "ó","ò","ỏ","õ","ọ","ô","ố","ồ","ổ","ỗ","ộ","ơ","ớ","ờ","ở","ỡ","ợ",
    "Ó","Ò","Ỏ","Õ","Ọ","Ô","Ố","Ồ","Ổ","Ỗ","Ộ","Ơ","Ớ","Ờ","Ở","Ỡ","Ợ",
    "ú","ù","ủ","ũ","ụ","ư","ứ","ừ","ử","ữ","ự",
    "Ú","Ù","Ủ","Ũ","Ụ","Ư","Ứ","Ừ","Ử","Ữ","Ự",
    "ý","ỳ","ỷ","ỹ","ỵ","Ý","Ỳ","Ỷ","Ỹ","Ỵ"
  };
  const char* to[] = {
    "a","a","a","a","a","a","a","a","a","a","a","a","a","a","a","a","a",
    "A","A","A","A","A","A","A","A","A","A","A","A","A","A","A","A","A",
    "d","D",
    "e","e","e","e","e","e","e","e","e","e","e",
    "E","E","E","E","E","E","E","E","E","E","E",
    "i","i","i","i","i","I","I","I","I","I",
    "o","o","o","o","o","o","o","o","o","o","o","o","o","o","o","o","o",
    "O","O","O","O","O","O","O","O","O","O","O","O","O","O","O","O","O",
    "u","u","u","u","u","u","u","u","u","u","u",
    "U","U","U","U","U","U","U","U","U","U","U",
    "y","y","y","y","y","Y","Y","Y","Y","Y"
  };
  const size_t n = sizeof(from) / sizeof(from[0]);
  for (size_t i = 0; i < n; i++) {
    r.replace(from[i], to[i]);
  }

  // Lọc sạch toàn bộ byte ngoài bảng ASCII chuẩn (32..126, '\n') để tránh lỗi font màn hình ST7789
  String clean = "";
  clean.reserve(r.length());
  for (size_t i = 0; i < r.length(); i++) {
    uint8_t c = (uint8_t)r[i];
    if (c == '\n' || (c >= 32 && c <= 126)) {
      clean += (char)c;
    }
  }
  return clean;
}

String XiaoZhiClient::detectEmotionFromText(const String& text) {
  if (text.length() == 0) return "";

  // 1. Kiểm tra các mã Emoji UTF-8 phổ biến trả về từ mô hình LLM XiaoZhi:
  if (text.indexOf("😂") >= 0 || text.indexOf("🤣") >= 0 || text.indexOf("😹") >= 0) return "laughing";
  if (text.indexOf("🥰") >= 0 || text.indexOf("❤️") >= 0 || text.indexOf("💖") >= 0 || text.indexOf("💕") >= 0) return "loving";
  if (text.indexOf("😘") >= 0 || text.indexOf("😽") >= 0) return "kissy";
  if (text.indexOf("😋") >= 0 || text.indexOf("🤤") >= 0) return "delicious";
  if (text.indexOf("😎") >= 0 || text.indexOf("🕶️") >= 0) return "cool";
  if (text.indexOf("😜") >= 0 || text.indexOf("😝") >= 0 || text.indexOf("🤪") >= 0) return "silly";
  if (text.indexOf("😱") >= 0 || text.indexOf("🙀") >= 0) return "shocked";
  if (text.indexOf("😳") >= 0 || text.indexOf("🫣") >= 0) return "embarrassed";
  if (text.indexOf("😭") >= 0) return "crying";
  if (text.indexOf("😢") >= 0 || text.indexOf("🥺") >= 0 || text.indexOf("😞") >= 0) return "sad";
  if (text.indexOf("😡") >= 0 || text.indexOf("😠") >= 0 || text.indexOf("🤬") >= 0) return "angry";
  if (text.indexOf("😴") >= 0 || text.indexOf("🥱") >= 0 || text.indexOf("💤") >= 0) return "sleepy";
  if (text.indexOf("😮") >= 0 || text.indexOf("😲") >= 0) return "surprised";
  if (text.indexOf("🤔") >= 0 || text.indexOf("🧐") >= 0 || text.indexOf("🤨") >= 0) return "thinking";
  if (text.indexOf("😉") >= 0) return "winking";
  if (text.indexOf("😊") >= 0 || text.indexOf("😄") >= 0 || text.indexOf("😃") >= 0 ||
      text.indexOf("😀") >= 0 || text.indexOf("😆") >= 0 || text.indexOf("🤗") >= 0) {
    return "happy";
  }

  // 2. Kiểm tra các thẻ cảm xúc dạng văn bản [EMOTION]
  if (text.indexOf("[LAUGH]") >= 0 || text.indexOf("[LAUGHING]") >= 0) return "laughing";
  if (text.indexOf("[LOVING]") >= 0 || text.indexOf("[LOVE]") >= 0) return "loving";
  if (text.indexOf("[KISS]") >= 0 || text.indexOf("[KISSY]") >= 0) return "kissy";
  if (text.indexOf("[COOL]") >= 0) return "cool";
  if (text.indexOf("[RELAXED]") >= 0 || text.indexOf("[RELAX]") >= 0) return "relaxed";
  if (text.indexOf("[DELICIOUS]") >= 0) return "delicious";
  if (text.indexOf("[CONFIDENT]") >= 0) return "confident";
  if (text.indexOf("[SHOCKED]") >= 0) return "shocked";
  if (text.indexOf("[EMBARRASSED]") >= 0) return "embarrassed";
  if (text.indexOf("[SILLY]") >= 0) return "silly";
  if (text.indexOf("[CRYING]") >= 0) return "crying";
  if (text.indexOf("[SURPRISED]") >= 0) return "surprised";
  if (text.indexOf("[HAPPY]") >= 0) return "happy";
  if (text.indexOf("[WINK]") >= 0) return "winking";
  if (text.indexOf("[CONFUSED]") >= 0) return "confused";
  if (text.indexOf("[SLEEPY]") >= 0) return "sleepy";
  if (text.indexOf("[ANGRY]") >= 0) return "angry";
  if (text.indexOf("[THINKING]") >= 0) return "thinking";

  // 3. Phân tích ngữ nghĩa từ vựng tự nhiên (tiếng Việt không dấu / có dấu)
  String s = stripVietnameseToAscii(text);
  s.toLowerCase();
  if (s.indexOf("buon cuoi") >= 0 || s.indexOf("hai huoc") >= 0 || s.indexOf("truyen cuoi") >= 0 || s.indexOf("haha") >= 0) return "laughing";
  if (s.indexOf("yeu quy") >= 0 || s.indexOf("de thuong") >= 0 || s.indexOf("dang yeu") >= 0 || s.indexOf("yeu ban") >= 0) return "loving";
  if (s.indexOf("ngon qua") >= 0 || s.indexOf("thom ngon") >= 0 || s.indexOf("am thuc") >= 0 || s.indexOf("mon an") >= 0) return "delicious";
  if (s.indexOf("tuyet voi") >= 0 || s.indexOf("xuat sac") >= 0 || s.indexOf("pro") >= 0 || s.indexOf("xin xo") >= 0) return "cool";
  if (s.indexOf("chuc ngu ngon") >= 0 || s.indexOf("thu gian") >= 0 || s.indexOf("binh yen") >= 0) return "relaxed";
  if (s.indexOf("troi oi") >= 0 || s.indexOf("kinh ngac") >= 0 || s.indexOf("bat ngo") >= 0) return "shocked";
  if (s.indexOf("ngai qua") >= 0 || s.indexOf("nguong qua") >= 0) return "embarrassed";
  if (s.indexOf("ngonghinh") >= 0 || s.indexOf("ngo ghe") >= 0 || s.indexOf("hihi") >= 0) return "silly";
  if (s.indexOf("that khong") >= 0 || s.indexOf("that sao") >= 0) return "surprised";

  return "";
}

String XiaoZhiClient::transcribeMicAudioPcm16(const int16_t* pcmSamples, size_t sampleCount, uint32_t sampleRate, String& outUtf8Transcript) {
  outUtf8Transcript = "";
  if (!pcmSamples || sampleCount < 800) {
    return "";
  }
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("⚠️ [STT] Chưa kết nối WiFi, không thể gửi âm thanh nhận diện giọng nói.");
    return "";
  }

  // Tính mức năng lượng âm thanh (RMS / Peak) của đoạn thu
  uint32_t peak = 0;
  uint64_t sumAbs = 0;
  for (size_t i = 0; i < sampleCount; i++) {
    int32_t v = pcmSamples[i];
    uint32_t av = (uint32_t)(v < 0 ? -v : v);
    if (av > peak) peak = av;
    sumAbs += av;
  }
  uint32_t avgAbs = (uint32_t)(sumAbs / sampleCount);
  Serial.printf("🎙️ [STT] Bắt đầu xử lý %u mẫu PCM (%u byte @ %u Hz) | Peak=%u, Avg=%u\n",
                (unsigned)sampleCount, (unsigned)(sampleCount * 2), (unsigned)sampleRate,
                (unsigned)peak, (unsigned)avgAbs);

  // Đọc cấu hình token STT từ /config.json (Chỉ dùng Wit.ai nếu có, cô lập hoàn toàn Google STT)
  String witToken = "";
  if (LittleFS.exists(FILE_CONFIG)) {
    File f = LittleFS.open(FILE_CONFIG, "r");
    if (f) {
      JsonDocument doc;
      if (!deserializeJson(doc, f)) {
        if (doc["wit_token"].is<const char*>()) {
          witToken = doc["wit_token"].as<String>();
        } else if (doc["stt_key"].is<const char*>()) {
          witToken = doc["stt_key"].as<String>();
        }
      }
      f.close();
    }
  }

  // 1. Dùng Wit.ai Speech API nếu có cấu hình wit_token
  if (witToken.length() > 0) {
    Serial.println("🎙️ [STT] Đang gửi PCM lên Wit.ai Speech-to-Text API...");
    WiFiClientSecure witClient;
    witClient.setInsecure();
    witClient.setTimeout(8000);
    HTTPClient httpWit;
    if (httpWit.begin(witClient, "https://api.wit.ai/speech?v=20230215")) {
      httpWit.addHeader("Authorization", "Bearer " + witToken);
      httpWit.addHeader("Content-Type", "audio/raw; encoding=signed-integer; bits=16; rate=" + String(sampleRate) + "; endian=little");
      int code = httpWit.POST((uint8_t*)pcmSamples, sampleCount * sizeof(int16_t));
      if (code == 200) {
        String resp = httpWit.getString();
        httpWit.end();
        Serial.printf("✅ [STT WIT.AI]: %s\n", resp.c_str());
        JsonDocument witDoc;
        if (!deserializeJson(witDoc, resp)) {
          const char* txt = witDoc["text"] | "";
          if (strlen(txt) > 0) {
            outUtf8Transcript = String(txt);
            outUtf8Transcript.trim();
            String asciiText = stripVietnameseToAscii(outUtf8Transcript);
            Serial.printf("✅ [STT THÀNH CÔNG] UTF-8: \"%s\" -> ASCII: \"%s\"\n",
                          outUtf8Transcript.c_str(), asciiText.c_str());
            return asciiText;
          }
        }
      } else {
        Serial.printf("⚠️ [STT WIT.AI] HTTP %d: %s\n", code, httpWit.getString().c_str());
        httpWit.end();
      }
    }
  }

  // 2. Google Speech API v2 (ĐÃ CÔ LẬP / COMMENT THEO YÊU CẦU NGƯỜI DÙNG: Loại bỏ Google STT)
  /*
  if (googleKey.length() > 0) {
    String sttUrl = "http://www.google.com/speech-api/v2/recognize?output=json&lang=vi-VN&key=" + googleKey;
    HTTPClient http;
    http.begin(sttUrl);
    ...
  }
  */

  Serial.println("ℹ️ [STT] Google STT đã được cô lập. Âm thanh sẽ được truyền trực tiếp qua XiaoZhi Hub WebSocket!");
  return "";
}

// -------------------------------------------------------------
// -------------------------------------------------------------
// XIAOZHI MCP (MODEL CONTEXT PROTOCOL) & IOT TOOL CALLING
// -------------------------------------------------------------

// Hàm điều khiển vật lý phần cứng ĐÈN DECOR (Đèn ống Edison L/R + LED COB Nước chảy sao băng)
static void executeHardwareLightControl(bool turnOn) {
  if (turnOn) {
    Serial.println("💡 [HARDWARE LIGHT] -> BẬT TẤT CẢ ĐÈN TRẠM (Edison Tubes + COB Leds)!");
    MotorDriver::setEdisonBothMode(5); // Mode 5: Lò phản ứng & PC HUD lung linh
    MotorDriver::setEdisonBrightness(80);
    CobLeds::turnOn();
    MotorDriver::setFlowingLeds(true);
  } else {
    Serial.println("🌑 [HARDWARE LIGHT] -> TẮT TOÀN BỘ ĐÈN TRẠM (Edison Tubes + COB Leds)!");
    MotorDriver::setEdisonBothMode(0); // Mode 0: Tắt hoàn toàn
    MotorDriver::setEdisonBrightness(0);
    ledcWrite(4, 0); // Kênh 4 PWM Edison Trái
    ledcWrite(5, 0); // Kênh 5 PWM Edison Phải
    pinMode(PIN_EDISON_TUBE_L, OUTPUT);
    digitalWrite(PIN_EDISON_TUBE_L, LOW);
    pinMode(PIN_EDISON_TUBE_R, OUTPUT);
    digitalWrite(PIN_EDISON_TUBE_R, LOW);
    
    CobLeds::turnOff();
    MotorDriver::setFlowingLeds(false);
    pinMode(PIN_FLOWING_LED_L, OUTPUT);
    digitalWrite(PIN_FLOWING_LED_L, LOW);
    pinMode(PIN_FLOWING_LED_R, OUTPUT);
    digitalWrite(PIN_FLOWING_LED_R, LOW);
  }
}

// Hàm điều khiển vật lý phần cứng CỐI XAY GIÓ / QUẠT
static void executeHardwareFanControl(bool turnOn, uint8_t speed = 60) {
  if (turnOn) {
    Serial.printf("🌀 [HARDWARE FAN] -> BẬT CỐI XAY GIÓ (%d%%)!\n", speed);
    MotorDriver::setMotorSpeed(speed);
    MotorDriver::setMode(2); // 60%
  } else {
    Serial.println("🛑 [HARDWARE FAN] -> TẮT CỐI XAY GIÓ!");
    MotorDriver::setMotorSpeed(0);
    MotorDriver::setMode(0);
    ledcWrite(2, 0); // Kênh 2 PWM Motor
    pinMode(PIN_L298N_IN1_MOTOR, OUTPUT);
    digitalWrite(PIN_L298N_IN1_MOTOR, LOW);
  }
}

static bool executeLocalVoiceIntent(const String& rawText, bool isFromAi = false) {
  String s = XiaoZhiClient::stripVietnameseToAscii(rawText);
  s.toLowerCase();
  s.trim();
  if (s.length() == 0) return false;

  // Nếu là câu thoại từ AI nhưng lại là câu hỏi xác nhận ("bạn có muốn tắt đèn không?", "tắt đèn nhé?") -> bỏ qua
  if (isFromAi) {
    if (s.indexOf("khong?") >= 0 || s.indexOf("chua?") >= 0 || s.indexOf("nhe?") >= 0 || s.indexOf("ha?") >= 0) {
      return false;
    }
  }

  static unsigned long s_lastIntentActionMs = 0;
  unsigned long now = millis();

  bool handled = false;
  String replyMsg = "";

  // 1. Quạt / Cối xay gió L298N
  if ((!isFromAi && (s.indexOf("bat coi xay") >= 0 || s.indexOf("quay coi xay") >= 0 || s.indexOf("chay coi xay") >= 0 ||
                     s.indexOf("bat quat") >= 0 || s.indexOf("chay quat") >= 0 || s.indexOf("quay quat") >= 0 ||
                     s.indexOf("cho quat quay") >= 0 || s.indexOf("cho coi xay quay") >= 0)) ||
      (isFromAi && (s.indexOf("da bat quat") >= 0 || s.indexOf("da bat coi xay") >= 0 || s.indexOf("toi da bat quat") >= 0))) {
    executeHardwareFanControl(true, 60);
    replyMsg = "Da bat coi xay gio!";
    handled = true;
  } else if ((!isFromAi && (s.indexOf("tat coi xay") >= 0 || s.indexOf("dung coi xay") >= 0 || s.indexOf("ngung coi xay") >= 0 ||
                            s.indexOf("tat quat") >= 0 || s.indexOf("dung quat") >= 0 || s.indexOf("ngung quat") >= 0)) ||
             (isFromAi && (s.indexOf("da tat quat") >= 0 || s.indexOf("da dung quat") >= 0 ||
                           s.indexOf("da tat coi xay") >= 0 || s.indexOf("da dung coi xay") >= 0 ||
                           s.indexOf("toi da tat quat") >= 0))) {
    executeHardwareFanControl(false);
    replyMsg = "Da dung coi xay gio!";
    handled = true;
  }

  // 2. Tắt đèn (Chỉ nhận câu lệnh người dùng hoặc câu xác nhận hành động rõ ràng từ AI)
  else if ((!isFromAi && (s.indexOf("tat het den") >= 0 || s.indexOf("tat tat ca den") >= 0 || s.indexOf("tat ca den") >= 0 ||
                          s.indexOf("tat den edison") >= 0 || s.indexOf("tat den ong") >= 0 || s.indexOf("tat den cob") >= 0 ||
                          s.indexOf("tat den sao bang") >= 0 || s.indexOf("tat led cob") >= 0 || s.indexOf("tat den") >= 0 ||
                          s.indexOf("tat led") >= 0 || s.indexOf("tat sang") >= 0 || s.indexOf("toi den") >= 0 ||
                          s.indexOf("tat bot den") >= 0 || s.indexOf("tat den di") >= 0 || s.indexOf("tat bong den") >= 0 ||
                          s.indexOf("tat den phong") >= 0 || s.indexOf("tat den ngu") >= 0)) ||
           (isFromAi && (s.indexOf("da tat den") >= 0 || s.indexOf("toi da tat den") >= 0 ||
                         s.indexOf("tat den roi") >= 0 || s.indexOf("se tat den") >= 0 ||
                         s.indexOf("da tat sang") >= 0 || s.indexOf("tat den cho ban") >= 0 ||
                         s.indexOf("da tat led") >= 0 || s.indexOf("tat toan bo den") >= 0))) {
    executeHardwareLightControl(false);
    replyMsg = "Da tat toan bo den cua tram!";
    handled = true;
  }

  // 3. Bật đèn (Chỉ nhận câu lệnh người dùng hoặc câu xác nhận hành động rõ ràng từ AI)
  else if ((!isFromAi && (s.indexOf("bat het den") >= 0 || s.indexOf("bat tat ca den") >= 0 || s.indexOf("bat ca den") >= 0 ||
                          s.indexOf("bat den edison") >= 0 || s.indexOf("bat den ong") >= 0 || s.indexOf("bat den cob") >= 0 ||
                          s.indexOf("bat den sao bang") >= 0 || s.indexOf("bat led cob") >= 0 || s.indexOf("bat den") >= 0 ||
                          s.indexOf("mo den") >= 0 || s.indexOf("sang den") >= 0 || s.indexOf("bat sang") >= 0 ||
                          s.indexOf("bat led") >= 0 || s.indexOf("thap den") >= 0 || s.indexOf("bat den ngu") >= 0 ||
                          s.indexOf("bat den len") >= 0 || s.indexOf("bat den di") >= 0 || s.indexOf("bat bong den") >= 0 ||
                          s.indexOf("bat den phong") >= 0)) ||
           (isFromAi && (s.indexOf("da bat den") >= 0 || s.indexOf("toi da bat den") >= 0 ||
                         s.indexOf("bat den roi") >= 0 || s.indexOf("se bat den") >= 0 ||
                         s.indexOf("da mo den") >= 0 || s.indexOf("da bat sang") >= 0 ||
                         s.indexOf("bat den cho ban") >= 0 || s.indexOf("da bat led") >= 0))) {
    executeHardwareLightControl(true);
    replyMsg = "Da bat den cho ban roi nhe!";
    handled = true;
  }

  // 4. Âm lượng loa (CHỈ KHI NGƯỜI DÙNG RA LỆNH QUA MIC - KHÔNG ÁP DỤNG KHI AI NÓI)
  else if (!isFromAi && (s.indexOf("tang am luong") >= 0 || s.indexOf("to len") >= 0 || s.indexOf("cho to") >= 0 ||
                         s.indexOf("noi to") >= 0 || s.indexOf("bat to") >= 0 || s.indexOf("cho to tieng") >= 0)) {
    int curV = AudioDriver::getSpeakerVolumePct();
    int newV = min(100, curV + 20);
    AudioDriver::setSpeakerVolumePct(newV);
    AudioDriver::setXiaoZhiVolumePct(newV);
    replyMsg = "Da tang am luong len " + String(newV) + "%";
    handled = true;
  } else if (!isFromAi && (s.indexOf("giam am luong") >= 0 || s.indexOf("nho lai") >= 0 || s.indexOf("cho nho") >= 0 ||
                           s.indexOf("noi nho") >= 0 || s.indexOf("bat nho") >= 0 || s.indexOf("cho nho tieng") >= 0)) {
    int curV = AudioDriver::getSpeakerVolumePct();
    int newV = max(10, curV - 20);
    AudioDriver::setSpeakerVolumePct(newV);
    AudioDriver::setXiaoZhiVolumePct(newV);
    replyMsg = "Da giam am luong xuong " + String(newV) + "%";
    handled = true;
  }

  // 5. Chuyển chế độ màn hình SpaceOS & Ứng dụng chức năng (CHỈ KHI NGƯỜI DÙNG RA LỆNH QUA MIC - KHÔNG ÁP DỤNG KHI AI NÓI/ĐỌC TIN TỨC)
  else if (!isFromAi && (s == "thoat" || s == "thoat." || s == "thoat!" ||
                         s.indexOf("thoat ve man hinh cho") >= 0 || s.indexOf("thoat man hinh cho") >= 0 ||
                         s.indexOf("thoat tro ly") >= 0 || s.indexOf("thoat ai") >= 0 ||
                         s.indexOf("thoat che do") >= 0 || s.indexOf("ket thuc tro chuyen") >= 0 ||
                         s.indexOf("dung tro chuyen") >= 0 || s.indexOf("tam biet") >= 0 ||
                         s.indexOf("man hinh cho") >= 0 || s.indexOf("ve man hinh cho") >= 0 ||
                         s.indexOf("chuyen ve man hinh cho") >= 0 || s.indexOf("bat man hinh cho") >= 0)) {
    XiaoZhiClient::triggerVoiceExit();
    TestDisplay::setScreenMode("standby");
    replyMsg = "Da thoat ve man hinh cho!";
    handled = true;
  } else if (!isFromAi && (s.indexOf("man hinh pc") >= 0 || s.indexOf("thong so pc") >= 0 ||
                           s.indexOf("kiem tra may tinh") >= 0 || s.indexOf("pc hud") >= 0)) {
    TestDisplay::setScreenMode("pchud");
    replyMsg = "Da chuyen sang man hinh PC HUD!";
    handled = true;
  } else if (!isFromAi && (s.indexOf("man hinh bieu cam") >= 0 || s.indexOf("man hinh xiaozhi") >= 0 ||
                           s.indexOf("man hinh tro ly") >= 0)) {
    TestDisplay::setScreenMode("emoji");
    replyMsg = "Da chuyen sang man hinh bieu cam!";
    handled = true;
  } else if (!isFromAi && (s.indexOf("man hinh song am") >= 0 || s.indexOf("man hinh cam bien") >= 0 ||
                           s.indexOf("man hinh chan doan") >= 0)) {
    TestDisplay::setScreenMode("diag");
    replyMsg = "Da chuyen sang man hinh chan doan!";
    handled = true;
  } else if (!isFromAi && (s.indexOf("mo game") >= 0 || s.indexOf("choi game") >= 0 || s.indexOf("bat game") >= 0 ||
                           s.indexOf("tro choi") >= 0 || s.indexOf("game center") >= 0 || s.indexOf("trung tam tro choi") >= 0)) {
    TestDisplay::setScreenMode("games");
    replyMsg = "Bao cao Thuyen truong: Da mo Trung tam tro choi!";
    handled = true;
  } else if (!isFromAi && (s.indexOf("bat nhac") >= 0 || s.indexOf("mo nhac") >= 0 || s.indexOf("phat nhac") >= 0 ||
                           s.indexOf("trinh phat nhac") >= 0 || s.indexOf("may nghe nhac") >= 0 || s.indexOf("nghe nhac") >= 0 ||
                           s.indexOf("mo media") >= 0)) {
    TestDisplay::setScreenMode("media");
    TestDisplay::controlMediaPlayer("play", 0);
    replyMsg = "Bao cao Thuyen truong: Da mo Trinh phat nhac!";
    handled = true;
  } else if (!isFromAi && (s.indexOf("doi hinh nen") >= 0 || s.indexOf("next hinh nen") >= 0 || s.indexOf("doi anh nen") >= 0 ||
                           s.indexOf("next anh nen") >= 0 || s.indexOf("chuyen hinh nen") >= 0 || s.indexOf("chuyen anh nen") >= 0 ||
                           s.indexOf("hinh nen tiep theo") >= 0 || s.indexOf("anh nen tiep theo") >= 0 || s.indexOf("next wallpaper") >= 0)) {
    PeripheralControlService::cycleWallpaper(1);
    replyMsg = "Bao cao Thuyen truong: Da chuyen sang hinh nen tiep theo!";
    handled = true;
  } else if (!isFromAi && (s.indexOf("mo lich") >= 0 || s.indexOf("xem lich") >= 0 || s.indexOf("lich van nien") >= 0)) {
    TestDisplay::setScreenMode("calendar");
    replyMsg = "Bao cao Thuyen truong: Da mo Lich van nien!";
    handled = true;
  } else if (!isFromAi && (s.indexOf("mo dong ho") >= 0 || s.indexOf("xem dong ho") >= 0 || s.indexOf("dong ho bao thuc") >= 0)) {
    TestDisplay::setScreenMode("clock");
    replyMsg = "Bao cao Thuyen truong: Da mo Dong ho!";
    handled = true;
  }

  // 6. Khẩu lệnh tra cứu & Báo cáo trạng thái trạm vũ trụ (Chỉ huy Trạm báo cáo Thuyền trưởng)
  else if (!isFromAi && (s.indexOf("pin con bao nhieu") >= 0 || s.indexOf("kiem tra pin") >= 0 ||
                         s.indexOf("may phan tram pin") >= 0 || s.indexOf("tinh trang pin") >= 0 ||
                         s.indexOf("trang thai pin") >= 0 || s.indexOf("pin con may") >= 0 ||
                         s.indexOf("pin the nao") >= 0)) {
    PeripheralControlResult res = PeripheralControlService::getBatteryStatus();
    replyMsg = res.message;
    handled = true;
  } else if (!isFromAi && (s.indexOf("kiem tra wifi") >= 0 || s.indexOf("wifi the nao") >= 0 ||
                           s.indexOf("tinh trang wifi") >= 0 || s.indexOf("mang the nao") >= 0 ||
                           s.indexOf("trang thai wifi") >= 0 || s.indexOf("kiem tra mang") >= 0)) {
    PeripheralControlResult res = PeripheralControlService::getWifiStatus();
    replyMsg = res.message;
    handled = true;
  } else if (!isFromAi && (s.indexOf("kiem tra the nho") >= 0 || s.indexOf("the nho the nao") >= 0 ||
                           s.indexOf("kiem tra bo nho") >= 0 || s.indexOf("bo nho the nao") >= 0 ||
                           s.indexOf("dung luong the nho") >= 0 || s.indexOf("dung luong bo nho") >= 0)) {
    PeripheralControlResult res = PeripheralControlService::getStorageStatus();
    replyMsg = res.message;
    handled = true;
  } else if (!isFromAi && (s.indexOf("hien tai tram the nao") >= 0 || s.indexOf("tram the nao") >= 0 ||
                           s.indexOf("kiem tra tram") >= 0 || s.indexOf("bao cao tram") >= 0 ||
                           s.indexOf("tinh trang tram") >= 0 || s.indexOf("bao cao thuyen truong") >= 0 ||
                           s.indexOf("kiem tra he thong") >= 0 || s.indexOf("bao cao he thong") >= 0 ||
                           s.indexOf("tong the tram") >= 0)) {
    PeripheralControlResult res = PeripheralControlService::getStationFullReport();
    replyMsg = res.message;
    handled = true;
  }

  // 7. Đổi phong cách biểu cảm mắt XiaoZhi (CHỈ KHI NGƯỜI DÙNG RA LỆNH QUA MIC - KHÔNG ÁP DỤNG KHI AI NÓI/ĐỌC TIN TỨC)
  else if (!isFromAi && (s.indexOf("co be chibi") >= 0 || s.indexOf("bieu cam chibi") >= 0 ||
                         ((s.indexOf("doi") >= 0 || s.indexOf("chuyen") >= 0 || s.indexOf("bat") >= 0 || s.indexOf("thay") >= 0) &&
                          (s.indexOf("co be") >= 0 || s.indexOf("chibi") >= 0)))) {
    TestDisplay::setEmojiStyle(1);
    replyMsg = "Da doi bieu cam sang Co Be Chibi!";
    handled = true;
  } else if (!isFromAi && (s.indexOf("doi mat robot") >= 0 || s.indexOf("mat robot") >= 0 || s.indexOf("bieu cam robot") >= 0 ||
                           ((s.indexOf("doi") >= 0 || s.indexOf("chuyen") >= 0 || s.indexOf("bat") >= 0 || s.indexOf("thay") >= 0) &&
                            (s.indexOf("robot") >= 0 || s.indexOf("mat dong") >= 0)))) {
    TestDisplay::setEmojiStyle(2);
    replyMsg = "Da doi bieu cam sang Doi Mat Robot!";
    handled = true;
  } else if (!isFromAi && (s.indexOf("meo gome") >= 0 || s.indexOf("bieu cam meo") >= 0 ||
                           ((s.indexOf("doi") >= 0 || s.indexOf("chuyen") >= 0 || s.indexOf("bat") >= 0 || s.indexOf("thay") >= 0) &&
                            (s.indexOf("gome") >= 0 || s.indexOf("chu meo") >= 0 || s.indexOf("sang meo") >= 0)))) {
    TestDisplay::setEmojiStyle(3);
    replyMsg = "Da doi bieu cam sang Meo Gome!";
    handled = true;
  } else if (!isFromAi && (s.indexOf("mat neon") >= 0 || s.indexOf("bieu cam neon") >= 0 ||
                           ((s.indexOf("doi") >= 0 || s.indexOf("chuyen") >= 0 || s.indexOf("bat") >= 0 || s.indexOf("thay") >= 0) &&
                            (s.indexOf("neon") >= 0 || s.indexOf("mac dinh") >= 0)))) {
    TestDisplay::setEmojiStyle(0);
    replyMsg = "Da doi bieu cam ve Mat Neon mac dinh!";
    handled = true;
  }

  if (handled) {
    s_localIntentHandled = true;
    s_localIntentHandledMs = now;
    s_localIntentReplyText = replyMsg;
    s_lastAiFullReply = replyMsg;
    s_lastEmotion = "happy";
    Serial.printf("⚡ [VOICE/AI INTENT EXECUTED]: \"%s\" (fromAi=%d) -> %s\n", rawText.c_str(), isFromAi, replyMsg.c_str());
    if (!isFromAi) {
      TestAudio::playOkChime();
    }
    return true;
  }

  return false;
}

static void handleMcpMessage(const JsonDocument& doc) {
  JsonObjectConst payload = doc["payload"].is<JsonObjectConst>() ? doc["payload"].as<JsonObjectConst>() : doc.as<JsonObjectConst>();
  String method = payload["method"] | doc["method"] | "";
  int reqId = payload["id"] | doc["id"] | 1;
  String sid = doc["session_id"] | s_sessionId;

  Serial.printf("[XIAOZHI MCP] method=%s id=%d\n", method.c_str(), reqId);
  SystemLogger::log(LOG_LVL_INFO, "MCP", "Nhan MCP: method=%s id=%d", method.c_str(), reqId);

  JsonDocument resDoc;
  resDoc["session_id"] = sid;
  resDoc["type"] = "mcp";
  JsonObject responsePayload = resDoc["payload"].to<JsonObject>();
  responsePayload["jsonrpc"] = "2.0";
  responsePayload["id"] = reqId;

  if (method == "initialize") {
    JsonObject result = responsePayload["result"].to<JsonObject>();
    result["protocolVersion"] = "2024-11-05";
    JsonObject caps = result["capabilities"].to<JsonObject>();
    caps["tools"].to<JsonObject>();
    JsonObject sInfo = result["serverInfo"].to<JsonObject>();
    sInfo["name"] = "ESP32-S3-DecorStation";
    sInfo["version"] = "1.0.0";
    SystemLogger::log(LOG_LVL_INFO, "MCP", "Da phan hoi MCP initialize thanh cong");
  } else if (method == "notifications/initialized") {
    // Thong bao khoi tao MCP thanh cong tu server, khong can tra loi
    return;
  } else if (method == "tools/list") {
    JsonArray tools = responsePayload["result"]["tools"].to<JsonArray>();
    McpTools::appendDefinitions(tools);
    SystemLogger::log(LOG_LVL_INFO, "MCP", "Da dang ky %u cong cu MCP len Cloud", (unsigned)tools.size());
  } else if (method == "tools/call") {
    JsonObjectConst params = payload["params"].as<JsonObjectConst>();
    String toolName = params["name"] | "";
    JsonObjectConst args = params["arguments"].as<JsonObjectConst>();
    PeripheralControlResult outcome = McpTools::execute(toolName, args);

    JsonObject result = responsePayload["result"].to<JsonObject>();
    JsonArray content = result["content"].to<JsonArray>();
    JsonObject item = content.add<JsonObject>();
    item["type"] = "text";
    item["text"] = outcome.message;
    result["isError"] = !outcome.success;
    Serial.printf("[XIAOZHI MCP] %s -> %s\n", toolName.c_str(), outcome.message.c_str());
    SystemLogger::log(LOG_LVL_INFO, "MCP", "Execute %s -> %s", toolName.c_str(), outcome.success ? "OK" : "FAIL");
  } else {
    return;
  }

  String response;
  serializeJson(resDoc, response);
  esp_websocket_client_send_text(s_wsClient, response.c_str(), response.length(), pdMS_TO_TICKS(2000));
}

// Triển khai WebSocket Client nền kết nối XiaoZhi Cloud
// -------------------------------------------------------------

static void ws_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data) {
  esp_websocket_event_data_t *data = (esp_websocket_event_data_t *)event_data;
  switch (event_id) {
    case WEBSOCKET_EVENT_CONNECTED: {
      s_wsConnected = true;
      s_lastWsDisconnectMs = 0;
      s_wsReconnectBackoffMs = 3000;
      if (XiaoZhiClient::isPcGatewayMode()) {
        Serial.println("\n=======================================================");
        Serial.println("🟢 [PC GATEWAY WS] ĐÃ KẾT NỐI THÀNH CÔNG TỚI PC AI GATEWAY!");
        Serial.println("=======================================================");
        break;
      }
      ensureOpusDecoder();
      if (s_opusDecoder) {
        opus_decoder_ctl(s_opusDecoder, OPUS_RESET_STATE);
      }
      Serial.println("\n=======================================================");
      Serial.println("🟢 [XIAOZHI WS] ĐÃ KẾT NỐI THÀNH CÔNG VỚI XIAOZHI CLOUD!");
      Serial.println("🌐 [XIAOZHI HUB] Thiết bị hiện đang ONLINE trên Hub (xiaozhi.me)!");
      Serial.println("=======================================================");
      // Gửi bản tin hello theo chuẩn giao thức XiaoZhi Cloud Protocol v1 (Hỗ trợ Audio format PCM/Opus)
      const char* hello = "{\"type\":\"hello\",\"version\":1,\"transport\":\"websocket\",\"features\":{\"mcp\":true},\"audio_params\":{\"format\":\"pcm\",\"sample_rate\":16000,\"channels\":1,\"frame_duration\":60}}";
      esp_websocket_client_send_text(s_wsClient, hello, strlen(hello), pdMS_TO_TICKS(1500));
      break;
    }
    case WEBSOCKET_EVENT_DISCONNECTED:
      s_wsConnected = false;
      if (s_lastWsDisconnectMs == 0) s_lastWsDisconnectMs = millis();
      Serial.println("🟡 [XIAOZHI WS] Mất kết nối WebSocket tới XiaoZhi Cloud.");
      break;
    case WEBSOCKET_EVENT_DATA:
      if (data && data->data_len > 0 && data->data_ptr != nullptr) {
        if (data->op_code == 0x01) { // Text frame JSON
          #if DEBUG_SERIAL
          Serial.printf("📩 [AI WS RCV]: %.*s\n", (int)(data->data_len > 120 ? 120 : data->data_len), (const char*)data->data_ptr);
          #endif

          JsonDocument doc;
          DeserializationError err = deserializeJson(doc, (const char*)data->data_ptr, data->data_len);
          if (!err) {
            // 1. Trích xuất thuộc tính emotion / emoji tổng quát từ MỌI frame JSON
            if (doc["emotion"].is<const char*>()) {
              String em = doc["emotion"].as<String>();
              em.toLowerCase();
              em.trim();
              if (em.length() > 0) {
                s_lastEmotion = em;
                Serial.printf("🎭 [XIAOZHI WS EMOTION]: %s\n", s_lastEmotion.c_str());
              }
            } else if (doc["emoji"].is<const char*>()) {
              String em = doc["emoji"].as<String>();
              em.toLowerCase();
              em.trim();
              if (em.length() > 0) {
                s_lastEmotion = em;
                Serial.printf("🎭 [XIAOZHI WS EMOJI]: %s\n", s_lastEmotion.c_str());
              }
            }

            const char* type = doc["type"] | "";
            if (strcmp(type, "hello") == 0) {
              if (doc["session_id"].is<const char*>()) {
                s_sessionId = doc["session_id"].as<String>();
                Serial.printf("🤝 [XIAOZHI WS HELLO ACK] Session ID: %s\n", s_sessionId.c_str());

                // Đăng ký danh sách thiết bị IoT chuẩn XiaoZhi Cloud
                String iotDesc = "{\"session_id\":\"" + s_sessionId + "\",\"type\":\"iot\",\"descriptors\":["
                  "{\"name\":\"Light\",\"description\":\"He thong den trang tri tram vu tru gom den Edison va LED COB\",\"properties\":{\"power\":{\"type\":\"boolean\"},\"brightness\":{\"type\":\"integer\"}},\"methods\":{\"TurnOn\":{\"description\":\"Bat den\"},\"TurnOff\":{\"description\":\"Tat den\"}}},"
                  "{\"name\":\"Fan\",\"description\":\"Coi xay gio trang tri tram\",\"properties\":{\"power\":{\"type\":\"boolean\"},\"speed\":{\"type\":\"integer\"}},\"methods\":{\"TurnOn\":{\"description\":\"Bat coi xay\"},\"TurnOff\":{\"description\":\"Tat coi xay\"}}},"
                  "{\"name\":\"Speaker\",\"description\":\"Loa phat am thanh\",\"properties\":{\"volume\":{\"type\":\"integer\"}},\"methods\":{\"SetVolume\":{\"description\":\"Chinh am luong loa\"}}},"
                  "{\"name\":\"News\",\"description\":\"Ban tin thoi su ngay hom nay tu bao dien tu VNExpress\",\"properties\":{},\"methods\":{\"get_daily_news\":{\"description\":\"Doc ban tin thoi su moi nhat trong ngay\"}}}"
                  "]}";
                esp_websocket_client_send_text(s_wsClient, iotDesc.c_str(), iotDesc.length(), pdMS_TO_TICKS(1500));
                Serial.println("📡 [XIAOZHI IOT] Đã đăng ký thành công IoT Descriptors (Light, Fan, Speaker, News) lên Cloud!");
              }
              if (doc["audio_params"]["format"].is<const char*>()) {
                Serial.printf("🎧 [XIAOZHI SERVER AUDIO]: Format=%s | Rate=%d Hz\n",
                              doc["audio_params"]["format"].as<const char*>(),
                              doc["audio_params"]["sample_rate"].as<int>());
              }
            } else if (strcmp(type, "stt") == 0) {
              const char* txt = doc["text"] | "";
              if (strlen(txt) > 0) {
                s_lastSttText = String(txt);
                s_sttReceived = true;
                Serial.printf("🎤 [XIAOZHI WS STT]: \"%s\"\n", s_lastSttText.c_str());
                // Kiểm tra xem câu STT có chứa từ khóa đánh thức (Wake Word) hoặc tên AI không khi đang ở chế độ AOD / Sleep hoặc Màn hình chờ (Standby Mode 0)
                bool isSleepingOrStandby = DisplayDriver::isSleeping() || (TestDisplay::getCurrentMode() == 0);
                if (isSleepingOrStandby && XiaoZhiClient::isVoiceWakeEnabled()) {
                  String sttNorm = XiaoZhiClient::stripVietnameseToAscii(s_lastSttText);
                  sttNorm.toLowerCase();
                  String wkNorm = XiaoZhiClient::stripVietnameseToAscii(XiaoZhiClient::getWakeWord());
                  wkNorm.toLowerCase();
                  String nameNorm = XiaoZhiClient::stripVietnameseToAscii(XiaoZhiClient::getAiName());
                  nameNorm.toLowerCase();
                  if ((wkNorm.length() > 0 && sttNorm.indexOf(wkNorm) >= 0) ||
                      (nameNorm.length() >= 2 && sttNorm.indexOf(nameNorm) >= 0) ||
                      sttNorm.indexOf("tro ly") >= 0 || sttNorm.indexOf("thuc day") >= 0) {
                    s_voiceWakeTriggered = true;
                    Serial.printf("🔆 [STT WAKE MATCH] Phát hiện câu nói đánh thức \"%s\" từ Màn hình chờ / AOD!\n", s_lastSttText.c_str());
                  }
                }
                executeLocalVoiceIntent(s_lastSttText);
              }
            } else if (strcmp(type, "llm") == 0) {
              if (doc["text"].is<const char*>()) {
                const char* txt = doc["text"].as<const char*>();
                if (strlen(txt) > 0) {
                  s_lastLlmText = String(txt);
                  s_llmReceived = true;
                  s_lastAiReplyTime = millis();
                  Serial.printf("🤖 [XIAOZHI WS LLM TEXT]: \"%s\"\n", s_lastLlmText.c_str());
                  String emoFromTxt = XiaoZhiClient::detectEmotionFromText(s_lastLlmText);
                  if (emoFromTxt.length() > 0) {
                    s_lastEmotion = emoFromTxt;
                    Serial.printf("🎭 [XIAOZHI EMOTION FROM LLM TEXT]: %s\n", s_lastEmotion.c_str());
                  }
                  // Kích hoạt ngay lệnh điều khiển phần cứng nếu AI XiaoZhi phản hồi văn bản LLM
                  executeLocalVoiceIntent(s_lastLlmText, true);
                }
              }
            } else if (strcmp(type, "tts") == 0) {
              const char* st = doc["state"] | "";
              if (doc["text"].is<const char*>()) {
                const char* txt = doc["text"].as<const char*>();
                if (strlen(txt) > 0) {
                  // Nếu lệnh cục bộ đã xử lý, kiểm tra xem câu thoại server có phải là từ chối không
                  bool isRejection = false;
                  if (s_localIntentHandled && (millis() - s_localIntentHandledMs < 6000)) {
                    String norm = XiaoZhiClient::stripVietnameseToAscii(String(txt));
                    norm.toLowerCase();
                    if (norm.indexOf("khong the") >= 0 || norm.indexOf("xin loi") >= 0 ||
                        norm.indexOf("khong ho tro") >= 0 || norm.indexOf("toi la") >= 0) {
                      isRejection = true;
                    }
                  }

                  if (!isRejection) {
                    // Tránh trùng lặp câu nếu server gửi lại cùng đoạn text trong các frame liên tiếp
                    if (String(txt) != s_lastTtsSentence || (millis() - s_lastAiReplyTime > 1500)) {
                      s_lastTtsSentence = String(txt);
                      if (s_lastAiFullReply.length() > 0) {
                        s_lastAiFullReply += " ";
                      }
                      s_lastAiFullReply += String(txt);
                      s_ttsReceived = true;
                      s_lastAiReplyTime = millis();
                      Serial.printf("🔊 [XIAOZHI WS TTS ACCUM]: \"%s\" (Toàn bộ: \"%s\")\n", txt, s_lastAiFullReply.c_str());
                      String emoFromTxt = XiaoZhiClient::detectEmotionFromText(String(txt));
                      if (emoFromTxt.length() > 0) {
                        s_lastEmotion = emoFromTxt;
                        Serial.printf("🎭 [XIAOZHI EMOTION FROM TTS]: %s\n", s_lastEmotion.c_str());
                      }
                      // Kích hoạt ngay lệnh điều khiển phần cứng khi XiaoZhi Cloud phát ngôn ("Đã tắt đèn cho bạn", v.v.)
                      executeLocalVoiceIntent(String(txt), true);
                    }
                  }
                }
              }
              // CHỈ reset Opus và Audio Stream khi bắt đầu một phiên thoại mới (state == "start").
              // TUYỆT ĐỐI KHÔNG reset trên "sentence_start" để tránh cắt cụt câu và nuốt từ giữa các câu thoại!
              if (strcmp(st, "start") == 0) {
                if (s_opusDecoder) {
                  opus_decoder_ctl(s_opusDecoder, OPUS_RESET_STATE);
                }
                TestAudio::resetStreamPcm();
              }
              if (strcmp(st, "stop") == 0) {
                s_ttsFinished = true;
                Serial.println("⏹️ [XIAOZHI WS TTS STOP]: Máy chủ đã gửi xong toàn bộ chuỗi câu thoại TTS.");
              }
            } else if (strcmp(type, "iot") == 0) {
              String dName = doc["command"]["name"] | doc["name"] | "";
              String dMethod = doc["command"]["method"] | doc["method"] | "";
              Serial.printf("🛠️ [XIAOZHI IOT CMD]: Device=\"%s\" | Method=\"%s\"\n", dName.c_str(), dMethod.c_str());
              if (dName.equalsIgnoreCase("Light") || dName.equalsIgnoreCase("edison_lights") || dName.equalsIgnoreCase("cob_leds")) {
                if (dMethod.equalsIgnoreCase("TurnOn") || dMethod.equalsIgnoreCase("on")) {
                  executeHardwareLightControl(true);
                  s_lastAiFullReply = "Đã bật toàn bộ đèn của trạm!";
                  s_lastEmotion = "happy";
                  TestAudio::playOkChime();
                } else if (dMethod.equalsIgnoreCase("TurnOff") || dMethod.equalsIgnoreCase("off")) {
                  executeHardwareLightControl(false);
                  s_lastAiFullReply = "Đã tắt toàn bộ đèn của trạm!";
                  s_lastEmotion = "happy";
                  TestAudio::playOkChime();
                }
              } else if (dName.equalsIgnoreCase("Fan") || dName.equalsIgnoreCase("windmill")) {
                if (dMethod.equalsIgnoreCase("TurnOn") || dMethod.equalsIgnoreCase("on")) {
                  executeHardwareFanControl(true, 60);
                  s_lastAiFullReply = "Đã bật cối xay gió!";
                  s_lastEmotion = "happy";
                  TestAudio::playOkChime();
                } else if (dMethod.equalsIgnoreCase("TurnOff") || dMethod.equalsIgnoreCase("off")) {
                  executeHardwareFanControl(false);
                  s_lastAiFullReply = "Đã dừng cối xay gió!";
                  s_lastEmotion = "happy";
                  TestAudio::playOkChime();
                }
              }
              // Gửi gói tin states phản hồi XiaoZhi IoT Cloud
              if (s_sessionId.length() > 0) {
                String stateResp = "{\"session_id\":\"" + s_sessionId + "\",\"type\":\"iot\",\"states\":["
                  "{\"name\":\"Light\",\"state\":{\"power\":" + String((MotorDriver::getEdisonBrightness() > 0 || MotorDriver::getEdisonLeftBrightness() > 0) ? "true" : "false") + "}},"
                  "{\"name\":\"Fan\",\"state\":{\"power\":" + String(MotorDriver::getMotorSpeed() > 0 ? "true" : "false") + "}}"
                  "]}";
                esp_websocket_client_send_text(s_wsClient, stateResp.c_str(), stateResp.length(), pdMS_TO_TICKS(1000));
              }
            } else if (strcmp(type, "answer") == 0) {
              TestAudio::stopStreamPcmAsync(); // Xóa sạch bộ đệm âm thanh cũ để tránh phát đè hoặc tồn đọng
              bool wakeTriggered = doc["wake_triggered"] | false;
              bool exitStandby = doc["exit_to_standby"] | false;
              const char* txt = doc["text"] | "";
              if (strlen(txt) > 0) {
                s_lastAiFullReply = String(txt);
                s_llmReceived = true;
                s_ttsReceived = false; // Chỉ đánh dấu s_ttsReceived=true khi gói âm thanh PCM thực sự bắt đầu đổ về
                s_lastAiReplyTime = millis();
                const char* emo = doc["emotion"] | "";
                if (strlen(emo) > 0) {
                  s_lastEmotion = String(emo);
                } else {
                  s_lastEmotion = XiaoZhiClient::detectEmotionFromText(s_lastAiFullReply);
                }
                if (exitStandby) {
                  s_voiceExitTriggered = true;
                } else if (wakeTriggered || DisplayDriver::isSleeping() || TestDisplay::getCurrentMode() == 0) {
                  s_voiceWakeTriggered = true;
                }
                Serial.printf("🤖 [PC GATEWAY ANSWER]: \"%s\" | Emotion: %s | Wake=%d | Exit=%d\n", s_lastAiFullReply.c_str(), s_lastEmotion.c_str(), wakeTriggered, exitStandby);
                executeLocalVoiceIntent(s_lastAiFullReply, true);
              }
            } else if (strcmp(type, "wake") == 0) {
              const char* uTxt = doc["user_text"] | "";
              const char* rTxt = doc["reply"] | "";
              XiaoZhiClient::triggerVoiceWake(String(rTxt), String(uTxt));
              Serial.printf("🔆 [VOICE WAKE WS] Nhận tín hiệu đánh thức AI từ AOD/Standby: user=\"%s\"\n", uTxt);
            } else if (strcmp(type, "exit_ai") == 0) {
              XiaoZhiClient::triggerVoiceExit();
              Serial.println("🚪 [VOICE EXIT WS] Nhận tín hiệu thoát Trợ lý AI về Màn hình chờ!");
            } else if (strcmp(type, "done") == 0) {
              s_ttsFinished = true;
              Serial.println("⏹️ [PC GATEWAY DONE]: Đã nhận xong toàn bộ câu thoại từ PC Gateway.");
            } else if (strcmp(type, "mcp") == 0 || doc["payload"].is<JsonObjectConst>()) {
              if (doc["payload"].is<JsonObjectConst>() || doc["method"].is<const char*>()) {
                handleMcpMessage(doc);
              }
            }
          }
        } else if (data->op_code == 0x02) { // Binary frame
          if (data->data_len > 0 && data->data_ptr != nullptr) {
            static uint32_t s_binFrames = 0;
            s_binFrames++;

            if (XiaoZhiClient::isPcGatewayMode()) {
              // PC AI GATEWAY: Dữ liệu nhận được là Raw PCM 16kHz 16-bit Mono đã giải mã sẵn từ Edge-TTS!
              size_t sampleCount = data->data_len / sizeof(int16_t);
              if (sampleCount > 0) {
                if (s_binFrames <= 3 || s_binFrames % 30 == 0) {
                  Serial.printf("🔊 [PC GATEWAY PCM RX] Frame #%u | %d bytes PCM (%u mẫu) -> MAX98357A\n",
                                s_binFrames, data->data_len, (unsigned)sampleCount);
                }
                TestAudio::playStreamPcmAsync((const int16_t*)data->data_ptr, sampleCount);
                s_ttsReceived = true;
                s_lastAiReplyTime = millis();
              }
            } else {
              // XIAOZHI CLOUD: Dữ liệu nén Opus từ máy chủ Trung Quốc -> Giải mã Opus
              ensureOpusDecoder();
              int decodedSamples = -1;
              if (s_opusDecoder != nullptr) {
                decodedSamples = opus_decode(
                  s_opusDecoder,
                  (const unsigned char*)data->data_ptr,
                  data->data_len,
                  s_pcmDecodeBuf,
                  1920,
                  0
                );
              }

              if (decodedSamples > 0) {
                if (s_binFrames <= 3 || s_binFrames % 25 == 0) {
                  Serial.printf("🔊 [XIAOZHI OPUS RX] Frame #%u | Opus: %d bytes -> Giải mã %d mẫu PCM 16kHz -> MAX98357A\n",
                                s_binFrames, data->data_len, decodedSamples);
                }
                TestAudio::playStreamPcmAsync(s_pcmDecodeBuf, (size_t)decodedSamples);
              } else {
                // Nếu giải mã Opus thất bại (lỗi gói hoặc mất gói Wi-Fi):
                // Kích hoạt cơ chế che giấu mất gói (Packet Loss Concealment - PLC) của Opus
                if (s_opusDecoder != nullptr) {
                  int plcSamples = opus_decode(s_opusDecoder, NULL, 0, s_pcmDecodeBuf, 960, 0);
                  if (plcSamples > 0) {
                    TestAudio::playStreamPcmAsync(s_pcmDecodeBuf, (size_t)plcSamples);
                    if (s_binFrames <= 5 || s_binFrames % 25 == 0) {
                      Serial.printf("🛡️ [XIAOZHI OPUS PLC] Khung bị hỏng -> Bù suy hao %d mẫu mượt mà\n", plcSamples);
                    }
                  }
                } else if (data->data_len >= 640 && (data->data_len % 2 == 0)) {
                  // Chỉ dự phòng raw PCM nếu kích thước lớn thực sự
                  size_t sampleCount = data->data_len / sizeof(int16_t);
                  TestAudio::playStreamPcmAsync((const int16_t*)data->data_ptr, sampleCount);
                }
              }
            }
          }
        }
      }
      break;
    case WEBSOCKET_EVENT_ERROR:
      Serial.println("⚠️ [XIAOZHI WS] Sự kiện lỗi WebSocket.");
      break;
    default:
      break;
  }
}

void XiaoZhiClient::startWebSocket() {
  if (WiFi.status() != WL_CONNECTED) {
    return;
  }
  loadAIConfigIfNeeded();

  if (!isDeviceBound()) {
    return;
  }

  // Nếu client cũ đã tồn tại: kiểm tra xem còn kết nối không
  if (s_wsClient != nullptr) {
    if (esp_websocket_client_is_connected(s_wsClient) && s_wsConnected) {
      return; // Vẫn đang kết nối tốt, không tạo lại
    }
    // Client đã tồn tại nhưng chưa kết nối: esp_websocket_client tự động thử kết nối lại
    // Tuyệt đối không destroy & recreate liên tục để tránh rò rỉ socket lwIP!
    return;
  }

  if (isPcGatewayMode()) {
    // KẾT NỐI PC LOCAL AI GATEWAY (DECOR AI STATION)
    String host = s_pcGatewayIp.length() > 0 ? s_pcGatewayIp : "192.168.1.8";
    if (host == "192.168.1.238") host = "192.168.1.8";
    int port = s_pcGatewayPort > 0 ? s_pcGatewayPort : 8765;
    s_wsUri = "ws://" + host + ":" + String(port) + "/ws";
    s_wsHeaders = "";

    esp_websocket_client_config_t ws_cfg = {};
    ws_cfg.uri = s_wsUri.c_str();
    ws_cfg.headers = nullptr;
    ws_cfg.user_agent = "Decor_Esp32_Station/2.0";
    ws_cfg.cert_pem = nullptr; // Không SSL trên mạng nội bộ LAN
    ws_cfg.skip_cert_common_name_check = true;
    ws_cfg.ping_interval_sec = 15;
    ws_cfg.pingpong_timeout_sec = 30;
    ws_cfg.disable_pingpong_discon = false;
    ws_cfg.keep_alive_enable = true;
    ws_cfg.keep_alive_idle = 10;
    ws_cfg.keep_alive_interval = 5;
    ws_cfg.keep_alive_count = 3;
    ws_cfg.task_stack = 8192;
    ws_cfg.task_prio = 5;
    ws_cfg.buffer_size = 8192;

    Serial.println("\n🚀 [PC GATEWAY WS] Đang mở kết nối WebSocket tới PC Local AI Gateway...");
    Serial.printf("🌐 Endpoint : %s\n", s_wsUri.c_str());

    s_wsClient = esp_websocket_client_init(&ws_cfg);
    if (!s_wsClient) {
      Serial.println("❌ [PC GATEWAY WS] Không thể khởi tạo esp_websocket_client!");
      return;
    }

    esp_websocket_register_events(s_wsClient, WEBSOCKET_EVENT_ANY, ws_event_handler, (void*)s_wsClient);
    esp_err_t err = esp_websocket_client_start(s_wsClient);
    if (err != ESP_OK) {
      Serial.printf("❌ [PC GATEWAY WS] Lỗi khởi động WebSocket (0x%x)\n", err);
      esp_websocket_client_destroy(s_wsClient);
      s_wsClient = nullptr;
      s_wsConnected = false;
    }
    return;
  }

  // KẾT NỐI XIAOZHI CLOUD (TIÊU CHUẨN TRUNG QUỐC)
  String endpoint = getStoredEndpoint();
  if (endpoint.length() == 0 || !endpoint.startsWith("ws")) {
    endpoint = XIAOZHI_DEFAULT_ENDPOINT;
  }
  String token = getStoredToken();
  if (token.length() == 0) {
    token = "test-token";
  }
  String mac = getStoredMac();
  mac.toLowerCase(); // Bắt buộc viết thường để khớp với cơ sở dữ liệu XiaoZhi Hub!
  String uuid = getOrCreateDeviceUuid();

  s_wsUri = endpoint;
  s_wsHeaders = "Authorization: Bearer " + token + "\r\n"
              + "Device-Id: " + mac + "\r\n"
              + "Client-Id: " + uuid + "\r\n"
              + "Protocol-Version: 1\r\n";

  // DigiCert Global Root G2 CA PEM (xác thực chứng chỉ SSL api.tenclass.net)
  static const char XIAOZHI_CA_PEM[] =
    "-----BEGIN CERTIFICATE-----\n"
    "MIIDjjCCAnagAwIBAgIQAzrx5qcRqaC7KGSxHQn65TANBgkqhkiG9w0BAQsFADBh\n"
    "MQswCQYDVQQGEwJVUzEVMBMGA1UEChMMRGlnaUNlcnQgSW5jMRkwFwYDVQQLExB3\n"
    "d3cuZGlnaWNlcnQuY29tMSAwHgYDVQQDExdEaWdpQ2VydCBHbG9iYWwgUm9vdCBH\n"
    "MjAeFw0xMzA4MDExMjAwMDBaFw0zODAxMTUxMjAwMDBaMGExCzAJBgNVBAYTAlVT\n"
    "MRUwEwYDVQQKEwxEaWdpQ2VydCBJbmMxGTAXBgNVBAsTEHd3dy5kaWdpY2VydC5j\n"
    "b20xIDAeBgNVBAMTF0RpZ2lDZXJ0IEdsb2JhbCBSb290IEcyMIIBIjANBgkqhkiG\n"
    "9w0BAQEFAAOCAQ8AMIIBCgKCAQEAuzfNNNx7a8myaJCtSnX/RrohCgiN9RlUyfuI\n"
    "2/Ou8jqJkTx65qsGGmvPrC3oXgkkRLpimn7Wo6h+4FR1IAWsULecYxpsMNzaHxmx\n"
    "1x7e/dfgy5SDN67sH0NO3Xss0r0upS/kqbitOtSZpLYl6ZtrAGCSYP9PIUkY92eQ\n"
    "q2EGnI/yuum06ZIya7XzV+hdG82MHauVBJVJ8zUtluNJbd134/tJS7SsVQepj5Wz\n"
    "tCO7TG1F8PapspUwtP1MVYwnSlcUfIKdzXOS0xZKBgyMUNGPHgm+F6HmIcr9g+UQ\n"
    "vIOlCsRnKPZzFBQ9RnbDhxSJITRNrw9FDKZJobq7nMWxM4MphQIDAQABo0IwQDAP\n"
    "BgNVHRMBAf8EBTADAQH/MA4GA1UdDwEB/wQEAwIBhjAdBgNVHQ4EFgQUTiJUIBiV\n"
    "5uNu5g/6+rkS7QYXjzkwDQYJKoZIhvcNAQELBQADggEBAGBnKJRvDkhj6zHd6mcY\n"
    "1Yl9PMWLSn/pvtsrF9+wX3N3KjITOYFnQoQj8kVnNeyIv/iPsGEMNKSuIEyExtv4\n"
    "NeF22d+mQrvHRAiGfzZ0JFrabA0UWTW98kndth/Jsw1HKj2ZL7tcu7XUIOGZX1NG\n"
    "Fdtom/DzMNU+MeKNhJ7jitralj41E6Vf8PlwUHBHQRFXGU7Aj64GxJUTFy8bJZ91\n"
    "8rGOmaFvE7FBcf6IKshPECBV1/MUReXgRPTqh5Uykw7+U0b6LJ3/iyK5S9kJRaTe\n"
    "pLiaWN0bfVKfjllDiIGknibVb63dDcY3fe0Dkhvld1927jyNxF1WW6LZZm6zNTfl\n"
    "MrY=\n"
    "-----END CERTIFICATE-----\n";

  esp_websocket_client_config_t ws_cfg = {};
  ws_cfg.uri = s_wsUri.c_str();
  ws_cfg.headers = s_wsHeaders.c_str();
  ws_cfg.user_agent = XIAOZHI_USER_AGENT;
  ws_cfg.cert_pem = XIAOZHI_CA_PEM;
  ws_cfg.skip_cert_common_name_check = true;
  ws_cfg.ping_interval_sec = 10;
  ws_cfg.pingpong_timeout_sec = 15;
  ws_cfg.disable_pingpong_discon = false; // Bật phát hiện mất kết nối qua Ping/Pong
  ws_cfg.keep_alive_enable = true;        // TCP Keep-Alive chống router/NAT ngắt phiên TCP ngầm
  ws_cfg.keep_alive_idle = 10;
  ws_cfg.keep_alive_interval = 5;
  ws_cfg.keep_alive_count = 3;
  ws_cfg.task_stack = 12288;
  ws_cfg.task_prio = 5;
  ws_cfg.buffer_size = 8192;              // Bộ đệm 8KB chống nghẽn TLS & gói MCP lớn

  Serial.println("\n🚀 [XIAOZHI WS] Đang mở kết nối nền WebSocket tới XiaoZhi Cloud...");
  Serial.printf("🌐 Endpoint : %s\n", s_wsUri.c_str());
  Serial.printf("📡 Device-Id: %s (Lowercase)\n", mac.c_str());

  s_wsClient = esp_websocket_client_init(&ws_cfg);
  if (!s_wsClient) {
    Serial.println("❌ [XIAOZHI WS] Không thể khởi tạo esp_websocket_client!");
    return;
  }

  esp_websocket_register_events(s_wsClient, WEBSOCKET_EVENT_ANY, ws_event_handler, (void*)s_wsClient);

  esp_err_t err = esp_websocket_client_start(s_wsClient);
  if (err != ESP_OK) {
    Serial.printf("❌ [XIAOZHI WS] Lỗi khởi động WebSocket (0x%x)\n", err);
    esp_websocket_client_destroy(s_wsClient);
    s_wsClient = nullptr;
    s_wsConnected = false;
  }
}

void XiaoZhiClient::stopWebSocket() {
  if (s_wsClient != nullptr) {
    Serial.println("⏹️ [AI WS] Đang đóng kết nối WebSocket...");
    esp_websocket_client_handle_t temp = s_wsClient;
    s_wsClient = nullptr;
    s_wsConnected = false;
    esp_websocket_client_stop(temp);
    esp_websocket_client_destroy(temp);
  }
  if (s_opusDecoder != nullptr) {
    opus_decoder_destroy(s_opusDecoder);
    s_opusDecoder = nullptr;
  }
}

bool XiaoZhiClient::isWebSocketConnected() {
  if (s_wsClient == nullptr) return false;
  return (esp_websocket_client_is_connected(s_wsClient) && s_wsConnected);
}

void XiaoZhiClient::loopWebSocket() {
  static uint32_t s_lastWsCheck = 0;
  uint32_t now = millis();
  if (now - s_lastWsCheck < 2000) return;
  s_lastWsCheck = now;

  if (WiFi.status() != WL_CONNECTED) {
    if (s_wsClient != nullptr && s_wsConnected) {
      s_wsConnected = false;
    }
    return;
  }

  loadAIConfigIfNeeded();
  if (!isDeviceBound()) {
    if (s_wsClient != nullptr) {
      stopWebSocket();
    }
    return;
  }

  // Khởi tạo WebSocket Client 1 lần duy nhất khi có Wi-Fi
  // esp_websocket_client tự động duy trì và auto-reconnect an toàn trong task riêng
  if (s_wsClient == nullptr) {
    startWebSocket();
  }
}

String XiaoZhiClient::getSessionId() {
  return s_sessionId;
}

String XiaoZhiClient::getLastSttText() {
  return s_lastSttText;
}

String XiaoZhiClient::getLastLlmReply() {
  if (s_lastAiFullReply.length() > 0) {
    return s_lastAiFullReply;
  }
  if (s_lastLlmText.length() > 0 && s_lastLlmText != "😊") {
    return s_lastLlmText;
  }
  if (s_lastTtsSentence.length() > 0) {
    return s_lastTtsSentence;
  }
  return s_lastLlmText;
}

String XiaoZhiClient::getLastEmotion() {
  return s_lastEmotion;
}

bool XiaoZhiClient::isTtsFinished() {
  return s_ttsFinished;
}

uint32_t XiaoZhiClient::getLastAiReplyTime() {
  return s_lastAiReplyTime;
}

void XiaoZhiClient::clearLastTurn() {
  s_lastSttText = "";
  s_lastLlmText = "";
  s_lastTtsSentence = "";
  s_lastAiFullReply = "";
  s_lastEmotion = "";
  s_sttReceived = false;
  s_llmReceived = false;
  s_ttsReceived = false;
  s_ttsFinished = false;
  s_lastAiReplyTime = 0;
}

bool XiaoZhiClient::sendAudioToXiaoZhi(const int16_t* pcmSamples, size_t sampleCount, uint32_t sampleRate,
                                      String& outUserText, String& outAiReply, String& outEmotion,
                                      XiaoZhiProgressCallback onProgress) {
  outUserText = "";
  outAiReply = "";
  outEmotion = "happy";

  if (!pcmSamples || sampleCount < 800) {
    Serial.println("⚠️ [XIAOZHI AUDIO] Dữ liệu PCM quá ngắn, bỏ qua.");
    return false;
  }

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("⚠️ [XIAOZHI AUDIO] Chưa kết nối Wi-Fi.");
    return false;
  }

  // Chờ hoặc khởi động lại WebSocket nếu chưa kết nối
  if (!isWebSocketConnected()) {
    Serial.println("🔄 [AI AUDIO] WebSocket chưa kết nối, đang thiết lập lại kết nối...");
    stopWebSocket();
    startWebSocket();
    uint32_t t0 = millis();
    while (!isWebSocketConnected() && (millis() - t0 < 3500)) {
      delay(50);
    }
  }

  if (!isWebSocketConnected() || !s_wsClient) {
    Serial.println("❌ [XIAOZHI AUDIO] Không thể kết nối tới XiaoZhi WebSocket!");
    return false;
  }

  // Đặt lại dữ liệu hội thoại cho lượt mới
  clearLastTurn();

  // 1. Gửi bản tin bắt đầu thu âm
  if (isPcGatewayMode()) {
    TestAudio::stopStreamPcmAsync(); // Dừng phát âm thanh cũ khi người dùng bắt đầu nói câu mới
    String aiName = getAiName();
    String wakeW = getWakeWord();
    bool isWakeCheck = DisplayDriver::isSleeping() || (TestDisplay::getCurrentMode() == 0);
    String startMsg = "{\"type\":\"start\",\"model\":\"" + s_aiModel + "\",\"search\":true,\"sample_rate\":" + String(sampleRate) +
                      ",\"ai_name\":\"" + aiName + "\",\"wake_word\":\"" + wakeW + "\",\"wake_check\":" + (isWakeCheck ? "true" : "false") + "}";
    int retStart = esp_websocket_client_send_text(s_wsClient, startMsg.c_str(), startMsg.length(), pdMS_TO_TICKS(1500));
    if (retStart < 0) {
      Serial.println("❌ [PC GATEWAY AUDIO] Gửi start message thất bại!");
      return false;
    }
    Serial.printf("🎤 [PC GATEWAY AUDIO] Bắt đầu truyền %u mẫu PCM (%.1f giây @ %u Hz) tới PC Gateway...\n",
                  (unsigned)sampleCount, (float)sampleCount / sampleRate, (unsigned)sampleRate);
  } else {
    String sid = s_sessionId.length() > 0 ? s_sessionId : "";
    String startMsg = "{\"session_id\":\"" + sid + "\",\"type\":\"listen\",\"state\":\"start\",\"mode\":\"manual\"}";
    int retStart = esp_websocket_client_send_text(s_wsClient, startMsg.c_str(), startMsg.length(), pdMS_TO_TICKS(1500));
    if (retStart < 0) {
      Serial.println("❌ [XIAOZHI AUDIO] Gửi listen start thất bại!");
      return false;
    }
    Serial.printf("🎤 [XIAOZHI AUDIO] Bắt đầu truyền %u mẫu PCM (%.1f giây @ %u Hz) qua WebSocket...\n",
                  (unsigned)sampleCount, (float)sampleCount / sampleRate, (unsigned)sampleRate);
  }

  // 2. Truyền các khung âm thanh PCM (1024 mẫu = 2048 byte @ 16kHz)
  const uint8_t* bytePtr = (const uint8_t*)pcmSamples;
  size_t totalBytes = sampleCount * sizeof(int16_t);
  const size_t FRAME_BYTES = 2048; // 2048 byte

  size_t offset = 0;
  bool sendOk = true;
  while (offset < totalBytes && isWebSocketConnected()) {
    if (s_asyncConvAbort) {
      Serial.println("⏹️ [AI AUDIO] Huỷ gửi âm thanh do nhận lệnh abort.");
      return false;
    }
    size_t chunk = (totalBytes - offset > FRAME_BYTES) ? FRAME_BYTES : (totalBytes - offset);
    int bSent = esp_websocket_client_send_bin(s_wsClient, (const char*)(bytePtr + offset), chunk, pdMS_TO_TICKS(1000));
    if (bSent < 0) {
      Serial.printf("❌ [AI AUDIO] Gửi khung nhị phân thất bại tại offset %u!\n", (unsigned)offset);
      sendOk = false;
      break;
    }
    offset += chunk;
    delay(3);
  }

  // 3. Gửi bản tin kết thúc thu âm
  if (sendOk && isWebSocketConnected()) {
    if (isPcGatewayMode()) {
      String stopMsg = "{\"type\":\"end\"}";
      esp_websocket_client_send_text(s_wsClient, stopMsg.c_str(), stopMsg.length(), pdMS_TO_TICKS(1500));
      Serial.println("⏹️ [PC GATEWAY AUDIO] Đã kết thúc gửi âm thanh. Đang chờ PC suy luận & Edge-TTS Stream...");
    } else {
      String sid = s_sessionId.length() > 0 ? s_sessionId : "";
      String stopMsg = "{\"session_id\":\"" + sid + "\",\"type\":\"listen\",\"state\":\"stop\"}";
      esp_websocket_client_send_text(s_wsClient, stopMsg.c_str(), stopMsg.length(), pdMS_TO_TICKS(1500));
      Serial.println("⏹️ [AI AUDIO] Đã kết thúc truyền âm thanh. Đang chờ AI phản hồi...");
    }
  } else {
    Serial.println("⚠️ [AI AUDIO] Quá trình gửi âm thanh bị gián đoạn do mất kết nối socket.");
    return false;
  }

  // 4. Chờ nhận phản hồi STT và LLM/TTS từ server (hỗ trợ đọc bài báo dài lên đến 120 giây)
  uint32_t waitStart = millis();
  while ((millis() - waitStart < 120000) && isWebSocketConnected()) {
    if (s_asyncConvAbort) {
      Serial.println("⏹️ [AI AUDIO] Dừng chờ phản hồi do nhận lệnh abort.");
      break;
    }
    String currentPartial = (s_lastAiFullReply.length() > 0) ? s_lastAiFullReply : s_lastLlmText;
    if (onProgress) {
      onProgress(s_lastSttText, currentPartial, s_lastEmotion, false);
    }

    // Nếu máy chủ đã báo kết thúc phiên (done/tts stop) nhưng không có câu trả lời (VD: không nghe rõ lời nói)
    if (s_ttsFinished && !s_ttsReceived && !s_llmReceived) {
      Serial.println("ℹ️ [AI AUDIO] Máy chủ đã kết thúc phiên (không có nội dung lời nói rõ ràng).");
      break;
    }

    // Nếu máy chủ đã phát tín hiệu kết thúc TTS (type: tts/done, state: stop) VÀ loa đã phát xong hết dữ liệu PCM
    if ((s_ttsReceived || s_llmReceived) && s_ttsFinished && !TestAudio::isStreamPcmAsyncPlaying()) {
      Serial.println("✅ [AI AUDIO] Máy chủ đã gửi xong và Loa MAX98357A đã hoàn tất phát âm thanh.");
      break;
    }

    // Nếu sau 20 giây mà không nhận được bất kỳ phản hồi STT hay LLM/TTS nào -> Timeout
    if (!s_ttsReceived && !s_llmReceived && (millis() - waitStart > 20000)) {
      Serial.println("⏱️ [AI AUDIO] Timeout 20s không nhận được phản hồi từ AI Server.");
      break;
    }

    // Nếu đã nhận được LLM text nhưng sau 20 giây vẫn chưa nhận được luồng audio TTS -> Timeout
    if (s_llmReceived && !s_ttsReceived && (millis() - waitStart > 20000)) {
      Serial.println("⏱️ [AI AUDIO] Timeout 20s không nhận được luồng âm thanh TTS từ Gateway.");
      break;
    }

    // Nếu đã hoàn tất gửi từ server (s_ttsFinished) nhưng loa vẫn đang phát bài dài thì tiếp tục chờ loa phát hết
    if (s_ttsFinished && TestAudio::isStreamPcmAsyncPlaying()) {
      delay(50);
      continue;
    }

    // Nếu đã nhận audio và không còn câu mới trong 5 giây và loa đã dừng
    if (s_ttsReceived && s_lastAiReplyTime > 0 &&
        (millis() - s_lastAiReplyTime >= 5000) && !TestAudio::isStreamPcmAsyncPlaying()) {
      Serial.println("⏱️ [AI AUDIO] Đã qua 5s không có thêm câu thoại mới và Loa đã phát xong.");
      break;
    }

    delay(30);
  }

  if (s_sttReceived && s_lastSttText.length() > 0) {
    outUserText = s_lastSttText;
  }

  if (s_lastAiFullReply.length() > 0) {
    outAiReply = s_lastAiFullReply;
  } else if (s_lastLlmText.length() > 0 && s_lastLlmText != "😊") {
    outAiReply = s_lastLlmText;
  } else if (s_lastTtsSentence.length() > 0) {
    outAiReply = s_lastTtsSentence;
  }

  outEmotion = (s_lastEmotion.length() > 0) ? s_lastEmotion : "happy";

  if (onProgress) {
    onProgress(outUserText, outAiReply, outEmotion, true);
  }

  Serial.printf("✨ [XIAOZHI RESULT] STT: \"%s\" | AI: \"%s\" | Emotion: %s\n",
                outUserText.c_str(), outAiReply.c_str(), outEmotion.c_str());

  return (outUserText.length() > 0 || outAiReply.length() > 0);
}

// --- TÁC VỤ ĐÀM THOẠI BẤT ĐỒNG BỘ FREERTOS (CORE 0) ---
static int16_t* s_asyncConvPcm = nullptr;
static size_t s_asyncConvMaxCapacity = 160000; // 320 KB PSRAM (~10s âm thanh Mono 16kHz)
static size_t s_asyncConvSampleCount = 0;
static uint32_t s_asyncConvSampleRate = 16000;
static TaskHandle_t s_asyncConvTaskHandle = nullptr;
static volatile bool s_asyncConvRunning = false;
static volatile bool s_asyncConvHasResult = false;
static String s_asyncResultUserText = "";
static String s_asyncResultAiReply = "";
static String s_asyncResultEmotion = "happy";
static portMUX_TYPE s_asyncConvMux = portMUX_INITIALIZER_UNLOCKED;

static void asyncConversationTask(void* param) {
  Serial.println("🤖 [AI CONV TASK] Bắt đầu tác vụ đàm thoại bất đồng bộ trên Core 0...");
  String userText = "";
  String aiReply = "";
  String emotion = "happy";

  bool ok = XiaoZhiClient::sendAudioToXiaoZhi(
    s_asyncConvPcm,
    s_asyncConvSampleCount,
    s_asyncConvSampleRate,
    userText,
    aiReply,
    emotion,
    nullptr
  );

  taskENTER_CRITICAL(&s_asyncConvMux);
  s_asyncResultUserText = userText;
  s_asyncResultAiReply = aiReply;
  s_asyncResultEmotion = emotion;
  s_asyncConvHasResult = ok;
  s_asyncConvRunning = false;
  s_asyncConvTaskHandle = nullptr;
  taskEXIT_CRITICAL(&s_asyncConvMux);

  Serial.printf("🤖 [AI CONV TASK] Hoàn tất đàm thoại (ok=%d). Giải phóng task Core 0.\n", ok);
  vTaskDelete(NULL);
}

bool XiaoZhiClient::startAudioConversationAsync(const int16_t* pcmSamples, size_t sampleCount, uint32_t sampleRate) {
  if (!pcmSamples || sampleCount < 800) {
    Serial.println("⚠️ [AI ASYNC] Dữ liệu PCM quá ngắn, bỏ qua.");
    return false;
  }

  abortConversation();

  if (!s_asyncConvPcm) {
    if (psramFound()) {
      s_asyncConvPcm = (int16_t*)ps_malloc(s_asyncConvMaxCapacity * sizeof(int16_t));
    }
    if (!s_asyncConvPcm) {
      s_asyncConvPcm = (int16_t*)malloc(16000 * sizeof(int16_t)); // Fallback 32KB SRAM (~1s)
      s_asyncConvMaxCapacity = 16000;
    }
  }

  if (!s_asyncConvPcm) {
    Serial.println("❌ [AI ASYNC] Không thể cấp phát bộ đệm PCM!");
    return false;
  }

  size_t toCopy = (sampleCount < s_asyncConvMaxCapacity) ? sampleCount : s_asyncConvMaxCapacity;
  memcpy(s_asyncConvPcm, pcmSamples, toCopy * sizeof(int16_t));
  s_asyncConvSampleCount = toCopy;
  s_asyncConvSampleRate = sampleRate;

  taskENTER_CRITICAL(&s_asyncConvMux);
  s_asyncConvRunning = true;
  s_asyncConvAbort = false;
  s_asyncConvHasResult = false;
  s_asyncResultUserText = "";
  s_asyncResultAiReply = "";
  s_asyncResultEmotion = "happy";
  taskEXIT_CRITICAL(&s_asyncConvMux);

  BaseType_t res = xTaskCreatePinnedToCore(
    asyncConversationTask,
    "AiConvTask",
    4096, // Giảm từ 8192 xuống 4096 để tiết kiệm 4KB internal SRAM
    nullptr,
    2, // Priority 2 trên Core 0 (không nghẽn Core 1 UI)
    &s_asyncConvTaskHandle,
    0  // Pin to Core 0
  );

  return (res == pdPASS);
}

bool XiaoZhiClient::isConversationActive() {
  bool active = false;
  taskENTER_CRITICAL(&s_asyncConvMux);
  active = s_asyncConvRunning;
  taskEXIT_CRITICAL(&s_asyncConvMux);
  return active;
}

bool XiaoZhiClient::hasNewTurnResult() {
  bool hasRes = false;
  taskENTER_CRITICAL(&s_asyncConvMux);
  hasRes = s_asyncConvHasResult;
  taskEXIT_CRITICAL(&s_asyncConvMux);
  return hasRes;
}

void XiaoZhiClient::getLatestTurnResult(String& outUserText, String& outAiReply, String& outEmotion) {
  taskENTER_CRITICAL(&s_asyncConvMux);
  outUserText = s_asyncResultUserText;
  outAiReply = s_asyncResultAiReply;
  outEmotion = s_asyncResultEmotion;
  s_asyncConvHasResult = false;
  taskEXIT_CRITICAL(&s_asyncConvMux);
}

void XiaoZhiClient::abortConversation() {
  if (s_asyncConvRunning) {
    s_asyncConvAbort = true;
    uint32_t waitStart = millis();
    while (s_asyncConvRunning && (millis() - waitStart < 120)) {
      vTaskDelay(pdMS_TO_TICKS(10));
    }
  }
  taskENTER_CRITICAL(&s_asyncConvMux);
  s_asyncConvRunning = false;
  s_asyncConvHasResult = false;
  s_asyncConvAbort = false;
  s_asyncConvTaskHandle = nullptr;
  taskEXIT_CRITICAL(&s_asyncConvMux);
}

bool XiaoZhiClient::hasAllocatedDecoder() {
  return (s_opusDecoder != nullptr);
}

size_t XiaoZhiClient::trimMemory() {
  size_t totalFreed = 0;
  if (!isConversationActive() && s_asyncConvPcm != nullptr) {
    free(s_asyncConvPcm);
    s_asyncConvPcm = nullptr;
    totalFreed += s_asyncConvMaxCapacity * sizeof(int16_t);
    Serial.println("🧹 [TRIM XIAOZHI] Đã giải phóng bộ đệm async PCM (320 KB PSRAM)");
  }

  if (s_opusDecoder != nullptr && !TestAudio::isVoiceStreamActive()) {
    opus_decoder_destroy(s_opusDecoder);
    s_opusDecoder = nullptr;
    Serial.println("🧹 [TRIM XIAOZHI] Đã giải phóng Opus Decoder (~25 KB)");
    totalFreed += 25 * 1024;
  }
  return totalFreed;
}





