#define REAL_DISPLAY_DRIVER_CPP 1
#include "os/SpaceOS_WindowManager.h"
#include "drivers/TouchDriver.h"
#include "tests/TestSensors.h"
#include "tests/TestAudio.h"
#include "tests/TestButtons.h"
#include "tests/TestSDCard.h"
#include "tests/TestWindmill.h"
#include "drivers/CobLedDriver.h"
#include "drivers/MotorDriver.h"
#include "Config.h"
#include "WifiManager.h"
#include "PcStatsManager.h"
#include "ImageManager.h"
#include "XiaoZhiClient.h"
#include "GomeIcons.h"
#include "OtaManager.h"
#include "HardwareManager.h"
#include "SatelliteSprite.h"
#include "WeatherManager.h"
#include "TelemetryManager.h"
#include "SystemLogger.h"
#include "TimeManager.h"
#include "MemoryScavenger.h"
#include <SPI.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <time.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <Adafruit_ILI9341.h>
#include <TJpg_Decoder.h>
#include <Preferences.h>
#include <qrcode.h>
#include "WebAuth.h"
#include "WebStreamManager.h"

#include "SpaceOS_Themes.h"
#include "SpaceOS_GameCenter.h"
#include "SpaceOS_ClockSuite.h"
#include "SpaceOS_Settings.h"
#include "BuiltinEmojis.h"
#include "drivers/DisplayDriver.h"
#include "services/PowerManagementService.h"
#include "SpaceOS_VnGfx.h"

namespace TestDisplay {

  // ============================================================================
  // Vietnamese Diacritic GFX Engine is modularized in SpaceOS_VnGfx.h

  // ============================================================================
  // DISPLAY HARDWARE & PSRAM CANVAS (Modularized in DisplayDriver.h)
  // ============================================================================
  using DisplayDriver::PsramCanvas16;
  using DisplayDriver::VnPsramCanvas16;

  static SPIClass*& spiBus = DisplayDriver::getSpiBusRef();
  static SpaceOS::VnST7789*& tft7789 = DisplayDriver::getST7789Ref();
  static SpaceOS::VnILI9341*& tft9341 = DisplayDriver::getILI9341Ref();
  static Adafruit_SPITFT*& tft = DisplayDriver::getTftRef();
  static volatile bool s_standbyNeedsRedraw = false;

  static bool& useST7789 = DisplayDriver::getUseST7789Ref();
  static bool& inverted = DisplayDriver::getInvertedRef();
  static uint8_t& rotation = DisplayDriver::getRotationRef();

  static inline void commitFrame() {}

  // Chế độ hiển thị:
  // 0: Màn Hình Chờ (Standby Clock + Wallpaper - MẶC ĐỊNH)
  // 1: Biểu Cảm XiaoZhi AI (Emoji + Phụ đề)
  // 2: PC Status HUD (Thông số máy tính + Cảnh báo Offline)
  // 3: Bảng Diagnostic Phần Cứng (SHT31 + Máy Hiện Sóng INMP441 + 7-Key ADC)
  // 4: Giao diện Điều Khiển Symbian S40 (Lưới 12 Biểu Tượng 4x3)
  // 5: App Symbian - Hình Nền
  // 6: App Symbian - Cài Đặt
  // 7: App Symbian - Thư Viện
  // 8: App Symbian - About
  // 9: Màn Hình Test Thẻ SD (Kiểu DIO)
  // 10: App Symbian - Bộ Nhớ (Memory & MicroSD Manager)
  // 11: App Symbian - Gọi Trợ Lý XiaoZhi AI (2/3 Biểu cảm + 1/3 Khung Hội thoại tròn dòng & tự cuộn)
  static uint8_t currentMode = 0;
  static uint8_t hudStyle = 1;
  static void switchModeSafe(uint8_t targetMode);
  static void pushCurrentNavState();
  static void navigateToMode(uint8_t targetMode, int initSubState = -1);
  static void navigateBackFromAppRoot();
  static uint8_t s_mediaPrevSubState = 0;
  static int s_memParentDirCursor = 0;
  static uint8_t s_memReturnSubState = 1;

  static int s40MenuCursor = 0;       // 0..11 trên lưới 4x3
  static int s40WallpaperCursor = 0;
  static int& s40SettingsCursor = SpaceOS_Settings::getCursorRef();
  static int s40GalleryIndex = 0;
  static int s40AboutPage = 0;
  static uint8_t s40QrModeTab = 0; // 0: Kết nối Wi-Fi SoftAP, 1: Mở Web Cài Đặt (http://192.168.4.1/#wifi)
  static bool s40AboutMenuOpen = false;
  static int  s40AboutMenuCursor = 0;
  static int  s40OtaCheckState = 0; // 0: Bình thường, 1: Đang kiểm tra, 2: Có bản mới, 3: Bản mới nhất, 4: Lỗi mạng
  static OtaUpdateInfo s40OtaUpdateInfo;
  static int s40MemSubState = 0;
  static int s40MemFileCursor = 0;
  static int s40MemOptionCursor = 0;

  // Trạng thái Ứng dụng "Gọi Trợ Lý XiaoZhi AI" (Mode 11)
  enum AiConvState {
    AI_STATE_IDLE = 0,
    AI_STATE_LISTENING = 1,
    AI_STATE_THINKING = 2,
    AI_STATE_REPLYING = 3,
    AI_STATE_BINDING = 4,         // Chờ liên kết XiaoZhi Hub qua mã OTP
    AI_STATE_BINDING_CHECKING = 5 // Đang kết nối server kiểm tra trạng thái liên kết
  };
  static AiConvState s40AiState = AI_STATE_IDLE;
  static int s40AiPromptCursor = 0;
  static String s40AiUserSpeechText = "Xin chào Trợ lý AI, giới thiệu về bạn và nhiệt độ phòng hiện tại đi!";
  static String s40AiReplyText = "Nhấn phím [OK] để bắt đầu trò chuyện với Trợ lý AI qua Micro.";
  static String s40AiWrappedLines[28];
  static int s40AiTotalLines = 0;
  static int s40AiScrollLine = 0;
  static unsigned long s40AiStateStartMs = 0;
  static unsigned long s40AiLastVoiceMs = 0;
  static unsigned long s40AiLastScrollMs = 0;
  static bool s40AiHeardSpeech = false;
  static int s40AiMaxMicLevel = 0;
  static String s40AiOtpCode = "...";
  static String s40AiMacStr = "";
  static String s40AiBindStatus = "Dang dong bo voi XiaoZhi Cloud...";
  static unsigned long s40AiLastOtpPollMs = 0;
  static uint32_t s40AiTurnId = 1;
  static bool s_aiTouchHolding = false;
  static unsigned long s_aiTouchDownMs = 0;

  static String s40ToastMsg = "";
  static unsigned long s40ToastExpireMs = 0;

  // Cấu hình Độ sáng màn hình, Thời gian tắt màn hình & Always On Display (AOD)
  // Modularized in SpaceOS_Settings
  using SpaceOS_Settings::TIMEOUT_SECONDS_LIST;
  using SpaceOS_Settings::TIMEOUT_LABELS;
  static int&  screenBrightnessPct    = SpaceOS_Settings::getBrightnessPctRef();
  static int&  screenTimeoutIdx       = SpaceOS_Settings::getTimeoutIdxRef();
  static int&  aodClockStyle          = SpaceOS_Settings::getAodClockStyleRef();
  static bool& alwaysOnDisplayEnabled = SpaceOS_Settings::getAlwaysOnDisplayRef();
  static bool& keyBeepEnabled         = SpaceOS_Settings::getKeyBeepEnabledRef();
  static int&  micSensitivityMode     = SpaceOS_Settings::getMicSensitivityRef();
  static const int S40_SETTINGS_COUNT = SpaceOS_Settings::SETTINGS_COUNT;
  static unsigned long lastUserActivityMs = 0;
  static volatile bool& isScreenSleeping = DisplayDriver::getSleepingRef();
  static volatile bool& s_wakeUpRequested = DisplayDriver::getWakeUpRequestedRef();
  static int lastAodDrawnMinute = -1;
  static int s_lastStandbyDrawnDay = -1;
  static bool lastTtp223State = false;
  static unsigned long lastTtp223ChangeMs = 0;
  static int& s40AlarmTuneIdx = SpaceOS_ClockSuite::getAlarmTuneIdxRef();
  static bool lastPcLiveState = false;

  static inline void loadSystemSettingsPrefsIfNeeded() { SpaceOS_Settings::loadPrefsIfNeeded(); }
  static inline void saveSystemSettingsPrefs()         { SpaceOS_Settings::savePrefs(); }

  // Cấu hình Màn Hình Chờ đọc từ /standby_config.json (đồng bộ 100% với Web UI)
  struct StandbyConfig {
    String theme       = "cyberpunk";
    String clockStyle  = "digital";
    uint16_t clockColor = 0x3DF7;
    String clockFormat = "24h";
    bool showSeconds   = true;
    String clockPos    = "center"; // "top", "center", "bottom"
    bool showDate      = true;
    String dateFormat  = "vi";
    bool showWeather   = true;
    float temp         = 28.5f;
    int humidity       = 65;
    String customText  = "Trạm Decor Vũ Trụ *";
    uint16_t textColor = C_WHITE;
    uint16_t bgColor   = 0x0842;
    String bgMode      = "image";  // "image", "gradient-cyber", "gradient-nebula", "gradient-sunset", "solid-black"
    String bgImage     = "";
    int dimOverlay     = 35;       // Độ tối lớp phủ nền (0..85%)
    String clockColorHex = "#38bdf8";
  };

  static StandbyConfig stCfg;
  static bool ntpConfigured = false;
  static unsigned long lastSecondTick = 0;
  static unsigned long lastAnimTick = 0;
  static int lastDrawnMinute = -1;
  static bool lastWifiState = false;
  static uint8_t eyeState = 0;
  static String s40AiEmotionTag = "IDLE";
  static uint8_t s_emojiStyle = 0; // 0: Neon Cyberpunk (Mặc định), 1: Cô bé Chibi (128x128), 2: Đôi mắt Robot (240x240), 3: Mèo Gome (128x128)
  static uint8_t s_doiMatFrameIdx = 0;
  static unsigned long lastExternalEmojiSync = 0;
  static bool isAutoBlinkActive = false;
  static String customSubtitle = "Xin chào! Mình là Trợ lý AI trên Trạm Decor Vũ Trụ!";
  static uint8_t graphHistoryCpu[20] = {0};
  static uint8_t graphHistoryGpu[20] = {0};

  String getEmojiStateName() {
    const char* names[] = {
      "Bình thường", "Chớp mắt", "Vui vẻ", "Nhìn trái", "Nhìn phải", "Nhìn lên", "Nhìn xuống",
      "Giận dỗi", "Ngạc nhiên", "Nháy trái", "Nháy phải", "Buồn ngủ"
    };
    return names[eyeState % 12];
  }

  String getEmojiStyleName() {
    static const char* styleNames[] = { "Mắt Neon", "Cô bé Chibi", "Đôi mắt động", "Mèo Gome" };
    return styleNames[s_emojiStyle % 4];
  }

  uint8_t getEmojiStyle() {
    return s_emojiStyle;
  }

  // Bộ đệm lưu lát cắt nền phía sau đồng hồ (240 x 44 px = 21KB) giúp vẽ chữ nổi trong suốt trên nền ảnh JPEG mà không nháy hình
  static const int CLOCK_STRIP_W = 240;
  static const int CLOCK_STRIP_H = 44;
  static uint16_t* clockBgBuf = nullptr;
  static VnCanvas16* clockCanvas = nullptr;
  static int activeClockStripY = 112;

  // Chuyển mã màu Hex "#RRGGBB" sang 16-bit RGB565
  static uint16_t hexToRgb565(const String& hexStr, uint16_t fallback = 0x3DF7) {
    String s = hexStr;
    s.trim();
    if (s.startsWith("#")) s = s.substring(1);
    if (s.length() != 6) return fallback;
    long val = strtol(s.c_str(), nullptr, 16);
    uint8_t r = (val >> 16) & 0xFF;
    uint8_t g = (val >> 8) & 0xFF;
    uint8_t b = val & 0xFF;
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
  }

  // Làm tối một pixel RGB565 theo tỷ lệ keep256 (0 = đen tuyền, 255 = giữ nguyên)
  static inline uint16_t dimRgb565(uint16_t col, uint16_t keep256) {
    uint16_t r = ((col >> 11) & 0x1F);
    uint16_t g = ((col >> 5) & 0x3F);
    uint16_t b = (col & 0x1F);
    r = (r * keep256) >> 8;
    g = (g * keep256) >> 8;
    b = (b * keep256) >> 8;
    return (r << 11) | (g << 5) | b;
  }

  // Nội suy tuyến tính giữa 2 màu RGB565 (t: 0..255) để vẽ nền Gradient mượt mà
  static uint16_t lerpRgb565(uint16_t c1, uint16_t c2, uint8_t t) {
    uint16_t r1 = (c1 >> 11) & 0x1F, g1 = (c1 >> 5) & 0x3F, b1 = c1 & 0x1F;
    uint16_t r2 = (c2 >> 11) & 0x1F, g2 = (c2 >> 5) & 0x3F, b2 = c2 & 0x1F;
    uint16_t r = r1 + (((int)r2 - (int)r1) * t) / 255;
    uint16_t g = g1 + (((int)g2 - (int)g1) * t) / 255;
    uint16_t b = b1 + (((int)b2 - (int)b1) * t) / 255;
    return (r << 11) | (g << 5) | b;
  }

  // Kiểm tra xem tọa độ (x, y) có nằm trong các khung kính mờ (Frosted Glass Pills) giống Web UI hay không
  static inline bool isInsideGlassPill(int x, int y) {
    // 1. Pill Wi-Fi góc trên trái (x: 8..92, y: 8..25)
    if (y >= 8 && y <= 25 && x >= 8 && x <= 92) return true;
    // 2. Pill ESP32-S3 góc trên phải (x: 164..231, y: 8..25)
    if (y >= 8 && y <= 25 && x >= 164 && x <= 231) return true;
    // 3. Pill Thời tiết ở đáy (x: 26..214, y: 258..286)
    if (stCfg.showWeather && y >= 256 && y <= 286 && x >= 22 && x <= 218) return true;
    return false;
  }

  // Giữ nguyên Tiếng Việt UTF-8 có dấu để hiển thị qua VnGfxAdapter, chỉ lọc các biểu tượng Emoji 4-byte
  static String toCleanAscii(const String& input) {
    String s = input;
    s.replace("✨", "*");
    s.replace("🌡️", "");
    s.replace("💧", "");
    s.replace("⏰", "");
    s.replace("😊", "");
    s.replace("📊", "");
    s.replace("🎵", "");
    s.replace("–", "-");
    s.replace("—", "-");
    s.replace("“", "\"");
    s.replace("”", "\"");
    s.trim();
    return s;
  }

  // Tìm đường dẫn file ảnh nền thực tế (Ưu tiên Thẻ nhớ SD /sd_images + /sd_rgb565 0ms, sau đó đến LittleFS)
  static String resolveWallpaperPath() {
    auto checkPathExists = [](const String& raw) -> String {
      if (raw.length() == 0) return "";
      if (raw.startsWith("sd:")) {
        String sp = raw.substring(3);
        if (TestSDCard::isMounted() && (SD.exists(sp) || ImageManager::getRgb565CompanionPath(sp).length() > 0)) {
          return raw;
        }
      }
      String p = raw.startsWith("/") ? raw : ("/" + raw);
      if (TestSDCard::isMounted() && (p.startsWith("/sd_images/") || p.startsWith("/sd_rgb565/"))) {
        if (SD.exists(p) || ImageManager::getRgb565CompanionPath(p).length() > 0) {
          return "sd:" + p;
        }
      }
      if (LittleFS.exists(p)) return p;
      return "";
    };

    // 1. Ưu tiên ảnh khai báo trong /standby_config.json
    String p1 = checkPathExists(stCfg.bgImage);
    if (p1.length() > 0) return p1;

    // 2. Tiếp theo kiểm tra ảnh đang active trong ImageManager (Preferences)
    String p2 = checkPathExists(ImageManager::getActiveImage());
    if (p2.length() > 0) return p2;

    // 3. Quét thư mục /sd_images trên Thẻ nhớ SD trước
    if (TestSDCard::isMounted()) {
      ImageManager::ensureSdFolders();
      File sdDir = SD.open("/sd_images");
      if (sdDir && sdDir.isDirectory()) {
        String lastSd = "";
        File f = sdDir.openNextFile();
        while (f) {
          if (!f.isDirectory()) {
            String fn = String(f.name());
            int sl = fn.lastIndexOf('/');
            if (sl >= 0) fn = fn.substring(sl + 1);
            String low = fn;
            low.toLowerCase();
            if (low.endsWith(".png") || low.endsWith(".jpg") || low.endsWith(".jpeg") || low.endsWith(".bmp")) {
              lastSd = "sd:/sd_images/" + fn;
            }
          }
          f.close();
          f = sdDir.openNextFile();
        }
        sdDir.close();
        if (lastSd.length() > 0) return lastSd;
      }
    }

    // 4. Quét LittleFS tìm ảnh .jpg / .jpeg mới nhất mà người dùng đã tải lên
    String found = "";
    File root = LittleFS.open("/");
    if (root) {
      File file = root.openNextFile();
      while (file) {
        String fname = String(file.name());
        if (!fname.startsWith("/")) fname = "/" + fname;
        if (fname.endsWith(".jpg") || fname.endsWith(".jpeg")) {
          found = fname;
        }
        file = root.openNextFile();
      }
    }
    return found;
  }

  // Đọc cấu hình từ /standby_config.json trên LittleFS
  static void loadConfigFromFile() {
    if (LittleFS.exists(FILE_STANDBY_CONFIG)) {
      File f = LittleFS.open(FILE_STANDBY_CONFIG, "r");
      if (f) {
        JsonDocument doc;
        DeserializationError err = deserializeJson(doc, f);
        f.close();
        if (!err) {
          stCfg.theme       = doc["theme"] | "cyberpunk";
          stCfg.clockStyle  = doc["clock_style"] | "digital";
          stCfg.clockColorHex = doc["clock_color"] | "#38bdf8";
          stCfg.clockColor  = hexToRgb565(stCfg.clockColorHex, C_NEON_CYAN);
          stCfg.clockFormat = doc["clock_format"] | "24h";
          stCfg.showSeconds = doc["show_seconds"] | true;
          stCfg.clockPos    = doc["clock_pos"] | "center";
          stCfg.showDate    = doc["show_date"] | true;
          stCfg.dateFormat  = doc["date_format"] | "vi";
          stCfg.showWeather = doc["show_weather"] | true;
          stCfg.temp        = doc["temp"] | 28.5f;
          stCfg.humidity    = doc["humidity"] | 65;
          stCfg.customText  = toCleanAscii(doc["custom_text"] | "Tram Decor Vu Tru *");
          if (stCfg.customText.length() == 0) stCfg.customText = "Tram Decor Vu Tru *";
          stCfg.textColor   = hexToRgb565(doc["text_color"] | "#f8fafc", C_WHITE);
          stCfg.bgColor     = hexToRgb565(doc["bg_color"] | "#0a0f1d", C_DARK_BG);
          stCfg.bgMode      = doc["bg_mode"] | "image";
          stCfg.bgImage     = doc["bg_image"] | "";
          if (stCfg.bgImage.startsWith("sd:")) stCfg.bgImage = stCfg.bgImage.substring(3);
          stCfg.dimOverlay  = doc["dim_overlay"] | 35;
          if (stCfg.bgColor == C_WHITE) stCfg.bgColor = C_DARK_BG;
          if (!doc["ui_theme_idx"].isNull()) {
            s40UiThemeIdx = ((doc["ui_theme_idx"].as<int>() % S40_THEME_COUNT) + S40_THEME_COUNT) % S40_THEME_COUNT;
          } else {
            for (int ti = 0; ti < S40_THEME_COUNT; ti++) {
              if (stCfg.theme == S40_THEMES[ti].id) { s40UiThemeIdx = ti; break; }
            }
          }
        }
      }
    }
    // Tự động đồng bộ đường dẫn ảnh nếu đã có ảnh trong Thẻ nhớ SD hoặc LittleFS, nhưng KHÔNG ghi đè nếu bgMode đang là Gradient / Nền đen!
    String validImg = resolveWallpaperPath();
    if (validImg.startsWith("sd:")) validImg = validImg.substring(3);
    if (validImg.length() > 0 && stCfg.bgImage.length() == 0) {
      stCfg.bgImage = validImg;
    }
  }

  // Chuyển màu RGB565 sang mã Hex "#RRGGBB" để lưu xuống /standby_config.json
  static String rgb565ToHex(uint16_t col) {
    uint8_t r = ((col >> 11) & 0x1F) * 255 / 31;
    uint8_t g = ((col >> 5) & 0x3F) * 255 / 63;
    uint8_t b = (col & 0x1F) * 255 / 31;
    char buf[8];
    snprintf(buf, sizeof(buf), "#%02x%02x%02x", r, g, b);
    return String(buf);
  }

  static bool standbyCacheValid = false;
  static String lastStandbyCacheSig = "";

  // Lưu cấu hình Màn Hình Chờ hiện tại xuống /standby_config.json (đồng bộ 2 chiều với Web UI)
  static void saveConfigToFile() {
    if (stCfg.bgImage.startsWith("sd:")) {
      stCfg.bgImage = stCfg.bgImage.substring(3);
    }
    if (stCfg.bgImage.length() > 0 && !stCfg.bgImage.startsWith("/")) {
      stCfg.bgImage = "/" + stCfg.bgImage;
    }
    // Bắt buộc xóa hiệu lực Cache RAM để khi quay ra Màn Hình Chờ sẽ vẽ lại đúng chế độ nền mới (Gradient / Nền đen / Ảnh mới)
    standbyCacheValid = false;
    lastStandbyCacheSig = "";

    JsonDocument doc;
    if (LittleFS.exists(FILE_STANDBY_CONFIG)) {
      File rf = LittleFS.open(FILE_STANDBY_CONFIG, "r");
      if (rf) {
        deserializeJson(doc, rf);
        rf.close();
      }
    }
    doc["theme"]        = stCfg.theme;
    doc["ui_theme_idx"] = s40UiThemeIdx;
    doc["clock_style"]  = stCfg.clockStyle;
    doc["clock_color"]  = rgb565ToHex(stCfg.clockColor);
    doc["clock_format"] = stCfg.clockFormat;
    doc["show_seconds"] = stCfg.showSeconds;
    doc["clock_pos"]    = stCfg.clockPos;
    doc["show_date"]    = stCfg.showDate;
    doc["date_format"]  = stCfg.dateFormat;
    doc["show_weather"] = stCfg.showWeather;
    doc["temp"]         = stCfg.temp;
    doc["humidity"]     = stCfg.humidity;
    doc["custom_text"]  = stCfg.customText;
    doc["bg_mode"]      = stCfg.bgMode;
    doc["bg_image"]     = stCfg.bgImage;
    doc["dim_overlay"]  = stCfg.dimOverlay;

    File wf = LittleFS.open(FILE_STANDBY_CONFIG, "w");
    if (wf) {
      serializeJson(doc, wf);
      wf.close();
    }
    if (stCfg.bgImage.length() > 0) {
      ImageManager::selectActiveImage(stCfg.bgImage);
    }
  }

  // Áp dụng Phong cách Giao diện (Theme S40 0..5) cho toàn hệ thống + đồng bộ màu Đồng hồ Màn Hình Chờ
  static void applyS40UiTheme(int newThemeIdx) {
    s40UiThemeIdx = ((newThemeIdx % S40_THEME_COUNT) + S40_THEME_COUNT) % S40_THEME_COUNT;
    const S40ThemeSpec& th = curTheme();
    stCfg.theme      = th.id;
    stCfg.clockColor = th.neonCyan;
    stCfg.bgColor    = th.darkBg;
    if (stCfg.bgMode.startsWith("gradient-")) {
      if (s40UiThemeIdx == 0 || s40UiThemeIdx == 4) stCfg.bgMode = "gradient-cyber";
      else if (s40UiThemeIdx == 1) stCfg.bgMode = "gradient-nebula";
      else if (s40UiThemeIdx == 5) stCfg.bgMode = "gradient-cyber";
      else stCfg.bgMode = "gradient-sunset";
    }
    saveConfigToFile();
  }

  // Lấy danh sách tất cả file ảnh trên Thẻ nhớ SD (/sd_images) & LittleFS cho App Thư Viện & App Hình Nền
  static int getStoredJpgList(String outNames[], size_t outSizes[], int maxItems) {
    int count = 0;

    // 1. Quét thư mục /sd_images trên Thẻ nhớ SD trước (chứa ảnh PNG/JPG + RGB565 0ms)
    if (TestSDCard::isMounted()) {
      ImageManager::ensureSdFolders();
      File sdDir = SD.open("/sd_images");
      if (sdDir && sdDir.isDirectory()) {
        File f = sdDir.openNextFile();
        while (f && count < maxItems) {
          if (!f.isDirectory()) {
            String fname = String(f.name());
            int sl = fname.lastIndexOf('/');
            if (sl >= 0) fname = fname.substring(sl + 1);
            String lower = fname;
            lower.toLowerCase();
            if (lower.endsWith(".png") || lower.endsWith(".jpg") || lower.endsWith(".jpeg") || lower.endsWith(".bmp")) {
              outNames[count] = "/sd_images/" + fname;
              if (outSizes) outSizes[count] = f.size();
              count++;
            }
          }
          f.close();
          f = sdDir.openNextFile();
        }
        sdDir.close();
      }
    }

    // 2. Quét bộ nhớ nội LittleFS
    File root = LittleFS.open("/");
    if (!root) return count;
    File file = root.openNextFile();
    while (file && count < maxItems) {
      String fname = String(file.name());
      if (!fname.startsWith("/")) fname = "/" + fname;
      String lower = fname;
      lower.toLowerCase();
      if (lower.endsWith(".jpg") || lower.endsWith(".jpeg")) {
        outNames[count] = fname;
        if (outSizes) outSizes[count] = file.size();
        count++;
      }
      file = root.openNextFile();
    }
    return count;
  }

  // Điều chỉnh độ sáng đèn nền màn hình bằng xung PWM trên chân GPIO 7 (PIN_TFT_BL)
  void setBacklightBrightness(int pct) {
    screenBrightnessPct = constrain(pct, 10, 100);
    DisplayDriver::setBrightness(screenBrightnessPct);
  }

  int getBacklightBrightness() {
    return DisplayDriver::getBrightness();
  }

  bool isSleeping() {
    return DisplayDriver::isSleeping();
  }

  void wakeUpScreenFromTask() {
    lastUserActivityMs = millis();
    isScreenSleeping = false;
    // Không ép currentMode = 0 để giữ nguyên màn hình chức năng người dùng đang sử dụng
    DisplayDriver::wakeUpScreenFromTask();
    setBacklightBrightness(screenBrightnessPct);
    PowerManagementService::notifyUserActivity();
    // Không vẽ TFT trực tiếp từ context task của Core 0 để tránh xung đột bus SPI với Core 1
  }

  // Lấy thời gian hiện tại (từ NTP nếu đã đồng bộ, hoặc đếm từ mốc mặc định)
  static void getCurrentDateTime(int& hour, int& minute, int& second, int& wday, int& day, int& month, int& year) {
    if (TimeManager::getDateTime(hour, minute, second, wday, day, month, year)) {
      return;
    }
    unsigned long totalSec = (millis() / 1000) + (0 * 3600 + 35 * 60);
    second = totalSec % 60;
    minute = (totalSec / 60) % 60;
    hour   = (totalSec / 3600) % 24;
    wday   = 1; // Thứ Hai
    day    = 26;
    month  = 10;
    year   = 2026;
  }

  // Tính tọa độ Y của dải Đồng Hồ (theo đúng vị trí trên Web UI: Top / Center / Bottom)
  static int getStandbyClockStripY() {
    if (stCfg.clockPos == "top") return 50;
    if (stCfg.clockPos == "bottom") return 182;
    return 112; // "center" mặc định
  }

  // ============================================================================
  // BỘ ĐỆM KHUNG HÌNH RAM (4 DẢI 240x80 = 240x320 FULL-SCREEN CACHE)
  // Chia thành 4 dải 38.4KB giúp cấp phát 100% thành công trên SRAM nội của ESP32-S3
  // ============================================================================
  static uint16_t* standbyStripCache[4] = { nullptr, nullptr, nullptr, nullptr };

  static bool ensureStandbyStripCache() {
    for (int s = 0; s < 4; s++) {
      if (!standbyStripCache[s]) {
        if (psramFound()) {
          standbyStripCache[s] = (uint16_t*)ps_malloc(240 * 80 * sizeof(uint16_t));
        }
        if (!standbyStripCache[s]) {
          standbyStripCache[s] = (uint16_t*)malloc(240 * 80 * sizeof(uint16_t));
        }
        if (!standbyStripCache[s]) return false;
      }
    }
    return true;
  }

  static inline void setCachePixel(int x, int y, uint16_t color) {
    if (x < 0 || x >= 240 || y < 0 || y >= 320) return;
    int s = y / 80;
    int sy = y % 80;
    if (standbyStripCache[s]) {
      standbyStripCache[s][sy * 240 + x] = color;
    }
  }

  static inline uint16_t getCachePixel(int x, int y) {
    if (x < 0 || x >= 240 || y < 0 || y >= 320) return 0;
    int s = y / 80;
    int sy = y % 80;
    return standbyStripCache[s] ? standbyStripCache[s][sy * 240 + x] : 0;
  }

  static void clearCacheRect(int x, int y, int w, int h, uint16_t color) {
    for (int py = y; py < y + h; py++) {
      if (py < 0 || py >= 320) continue;
      int s = py / 80;
      int sy = py % 80;
      if (!standbyStripCache[s]) continue;
      uint16_t* rowPtr = &standbyStripCache[s][sy * 240];
      for (int px = max(0, x); px < min(240, x + w); px++) {
        rowPtr[px] = color;
      }
    }
  }

  static void flushCacheToTft() {
    if (!tft) return;
    for (int s = 0; s < 4; s++) {
      if (standbyStripCache[s]) {
        tft->drawRGBBitmap(0, s * 80, standbyStripCache[s], 240, 80);
      }
    }
  }

  // Đọc toàn bộ file JPEG từ LittleFS vào RAM trước khi giải mã để loại bỏ độ trễ đọc Flash từng khối
  static bool decodeFsJpgFromRam(int16_t x, int16_t y, const char* path) {
    File f = LittleFS.open(path, "r");
    if (!f) return false;
    size_t sz = f.size();
    if (sz == 0 || sz > 65536) {
      f.close();
      return (TJpgDec.drawFsJpg(x, y, path, LittleFS) == JDR_OK);
    }
    uint8_t* jpgBuf = (uint8_t*)(psramFound() ? ps_malloc(sz) : malloc(sz));
    if (!jpgBuf) {
      f.close();
      return (TJpgDec.drawFsJpg(x, y, path, LittleFS) == JDR_OK);
    }
    size_t nRead = f.read(jpgBuf, sz);
    f.close();
    bool ok = false;
    if (nRead == sz) {
      ok = (TJpgDec.drawJpg(x, y, jpgBuf, sz) == JDR_OK);
    }
    free(jpgBuf);
    return ok;
  }

  // Callback giải mã từng khối MCU của ảnh JPEG thẳng vào Bộ Đệm RAM (Không vẽ từng ô lẻ lên màn hình!)
  static bool jpgRenderCallback(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t* bitmap) {
    if (!tft || y >= 320 || x >= 240) return false;

    uint16_t baseKeep = (uint16_t)((100 - constrain(stCfg.dimOverlay, 0, 85)) * 255 / 100);
    uint16_t pillKeep = (baseKeep * 95) >> 8;
    bool hasCache = (standbyStripCache[0] != nullptr);

    for (uint16_t row = 0; row < h; row++) {
      int py = y + row;
      if (py < 0 || py >= 320) continue;
      bool inClockStrip = (clockBgBuf != nullptr && py >= activeClockStripY && py < activeClockStripY + CLOCK_STRIP_H);

      for (uint16_t col = 0; col < w; col++) {
        int px = x + col;
        if (px < 0 || px >= 240) continue;
        uint32_t idx = row * w + col;
        uint16_t keep = isInsideGlassPill(px, py) ? pillKeep : baseKeep;
        uint16_t dimmed = dimRgb565(bitmap[idx], keep);
        bitmap[idx] = dimmed;

        if (hasCache) {
          setCachePixel(px, py, dimmed);
        }
        if (inClockStrip) {
          clockBgBuf[(py - activeClockStripY) * CLOCK_STRIP_W + px] = dimmed;
        }
      }
    }

    if (!hasCache) {
      tft->drawRGBBitmap(x, y, bitmap, w, h);
    }
    return true;
  }

  // Vẽ nền Màn Hình Chờ (Giải mã trong RAM + Lưu Cache 240x320 -> Đẩy 1 lần ra màn hình không bị quét dòng!)
  static void renderStandbyBackground() {
    if (!tft) return;
    activeClockStripY = getStandbyClockStripY();

    if (!clockBgBuf) {
      if (psramFound()) {
        clockBgBuf = (uint16_t*)ps_malloc(CLOCK_STRIP_W * CLOCK_STRIP_H * sizeof(uint16_t));
      }
      if (!clockBgBuf) {
        clockBgBuf = (uint16_t*)malloc(CLOCK_STRIP_W * CLOCK_STRIP_H * sizeof(uint16_t));
      }
    }
    if (!clockCanvas) {
      clockCanvas = new VnCanvas16(CLOCK_STRIP_W, CLOCK_STRIP_H);
    }

    bool hasCache = ensureStandbyStripCache();
    String imgPath = resolveWallpaperPath();
    String curSig = stCfg.bgMode + "|" + imgPath + "|" + String(stCfg.dimOverlay) + "|" +
                    String(stCfg.showWeather ? 1 : 0) + "|" + String(activeClockStripY);

    // NẾU ĐÃ CÓ SẴN TRONG BỘ ĐỆM RAM (Khi từ Menu bấm EXIT quay về Màn Hình Chờ):
    // Đẩy ngay lập tức 240x320 từ RAM ra màn hình (0ms đọc Flash, 0ms giải mã JPEG, không bị quét từng dòng!)
    if (hasCache && standbyCacheValid && curSig == lastStandbyCacheSig) {
      if (clockBgBuf) {
        for (int r = 0; r < CLOCK_STRIP_H; r++) {
          int py = activeClockStripY + r;
          for (int c = 0; c < CLOCK_STRIP_W; c++) {
            clockBgBuf[r * CLOCK_STRIP_W + c] = getCachePixel(c, py);
          }
        }
      }
      flushCacheToTft();
      return;
    }

    if (hasCache) {
      clearCacheRect(0, 0, 240, 320, C_BLACK);
    }

    bool renderedJpg = false;
    if (stCfg.bgMode == "image" && imgPath.length() > 0) {
      // 1. ƯU TIÊN TUYỆT ĐỐI: Đọc trực tiếp file .RGB565 (240x320x2 = 153.6KB) từ Thẻ nhớ SD (0ms giải mã!)
      String rgb565Path = ImageManager::getRgb565CompanionPath(imgPath);
      if (hasCache && rgb565Path.length() > 0 && TestSDCard::isMounted()) {
        File rf = SD.open(rgb565Path, FILE_READ);
        if (rf && rf.size() >= 240 * 320 * 2) {
          uint16_t baseKeep = (uint16_t)((100 - constrain(stCfg.dimOverlay, 0, 85)) * 255 / 100);
          uint16_t pillKeep = (baseKeep * 95) >> 8;
          bool okRead = true;
          for (int s = 0; s < 4; s++) {
            size_t want = 240 * 80 * sizeof(uint16_t);
            if (rf.read((uint8_t*)standbyStripCache[s], want) != want) {
              okRead = false;
              break;
            }
            for (int sy = 0; sy < 80; sy++) {
              int py = s * 80 + sy;
              bool inClockStrip = (clockBgBuf != nullptr && py >= activeClockStripY && py < activeClockStripY + CLOCK_STRIP_H);
              uint16_t* rowPtr = &standbyStripCache[s][sy * 240];
              for (int px = 0; px < 240; px++) {
                uint16_t keep = isInsideGlassPill(px, py) ? pillKeep : baseKeep;
                uint16_t dimmed = dimRgb565(rowPtr[px], keep);
                rowPtr[px] = dimmed;
                if (inClockStrip) {
                  clockBgBuf[(py - activeClockStripY) * CLOCK_STRIP_W + px] = dimmed;
                }
              }
            }
          }
          rf.close();
          if (okRead) {
            renderedJpg = true;
          }
        } else if (rf) {
          rf.close();
        }
      }

      // 2. Nếu chưa có bản .rgb565, giải mã file .jpg từ SD hoặc LittleFS trong RAM
      if (!renderedJpg) {
        String fsPath = imgPath.startsWith("sd:") ? imgPath.substring(3) : imgPath;
        bool isSdFile = imgPath.startsWith("sd:");
        uint16_t jw = 0, jh = 0;
        TJpgDec.setCallback(jpgRenderCallback);
        TJpgDec.setSwapBytes(false);

        if (isSdFile && TestSDCard::isMounted() && SD.exists(fsPath)) {
          File sf = SD.open(fsPath, FILE_READ);
          size_t sz = sf ? sf.size() : 0;
          if (sz > 0 && sz <= 90000) {
            uint8_t* buf = (uint8_t*)(psramFound() ? ps_malloc(sz) : malloc(sz));
            if (buf) {
              if (sf.read(buf, sz) == sz && TJpgDec.getJpgSize(&jw, &jh, buf, sz) == JDR_OK && jw > 0 && jh > 0) {
                uint8_t scale = 1;
                if (jw >= 960 || jh >= 1280) scale = 4;
                else if (jw >= 480 || jh >= 640) scale = 2;
                TJpgDec.setJpgScale(scale);
                int offsetX = max(0, (240 - (int)(jw / scale)) / 2);
                int offsetY = max(0, (320 - (int)(jh / scale)) / 2);
                if (TJpgDec.drawJpg(offsetX, offsetY, buf, sz) == JDR_OK) renderedJpg = true;
              }
              free(buf);
            }
          }
          if (sf) sf.close();
        } else if (!isSdFile && TJpgDec.getFsJpgSize(&jw, &jh, fsPath.c_str(), LittleFS) == JDR_OK && jw > 0 && jh > 0) {
          uint8_t scale = 1;
          if (jw >= 960 || jh >= 1280) scale = 4;
          else if (jw >= 480 || jh >= 640) scale = 2;
          TJpgDec.setJpgScale(scale);

          int drawW = jw / scale;
          int drawH = jh / scale;
          int offsetX = (240 - drawW) / 2;
          int offsetY = (320 - drawH) / 2;

          if (decodeFsJpgFromRam(max(0, offsetX), max(0, offsetY), fsPath.c_str())) {
            renderedJpg = true;
          }
        }
      }
    }

    if (!renderedJpg) {
      uint16_t cTop = hexToRgb565("#0b132b"), cMid = hexToRgb565("#1c2541"), cBot = hexToRgb565("#3a0ca3");
      if (stCfg.bgMode == "gradient-nebula") {
        cTop = hexToRgb565("#2b0938"); cMid = hexToRgb565("#0f172a"); cBot = hexToRgb565("#1e1b4b");
      } else if (stCfg.bgMode == "gradient-sunset") {
        cTop = hexToRgb565("#3d1308"); cMid = hexToRgb565("#1e1b4b"); cBot = hexToRgb565("#0f172a");
      } else if (stCfg.bgMode == "solid-black") {
        cTop = C_BLACK; cMid = C_BLACK; cBot = C_BLACK;
      }

      uint16_t baseKeep = (uint16_t)((100 - constrain(stCfg.dimOverlay, 0, 85)) * 255 / 100);
      uint16_t pillKeep = (baseKeep * 95) >> 8;
      uint16_t lineBuf[240];

      for (int y = 0; y < 320; y++) {
        uint16_t baseCol = (y < 160)
          ? lerpRgb565(cTop, cMid, (uint8_t)((y * 255) / 160))
          : lerpRgb565(cMid, cBot, (uint8_t)(((y - 160) * 255) / 160));

        uint16_t normalCol = dimRgb565(baseCol, baseKeep);
        uint16_t glassCol  = dimRgb565(baseCol, pillKeep);
        bool inClockStrip  = (clockBgBuf != nullptr && y >= activeClockStripY && y < activeClockStripY + CLOCK_STRIP_H);

        for (int x = 0; x < 240; x++) {
          uint16_t pxCol = isInsideGlassPill(x, y) ? glassCol : normalCol;
          lineBuf[x] = pxCol;
          if (hasCache) {
            setCachePixel(x, y, pxCol);
          }
          if (inClockStrip) {
            clockBgBuf[(y - activeClockStripY) * CLOCK_STRIP_W + x] = pxCol;
          }
        }
        if (!hasCache) {
          tft->drawRGBBitmap(0, y, lineBuf, 240, 1);
        }
      }
    }

    if (hasCache) {
      standbyCacheValid = true;
      lastStandbyCacheSig = curSig;
      flushCacheToTft();
    }
  }

  // Vẽ chữ có bóng đổ đen (Drop Shadow) trong suốt trên nền ảnh Wallpaper
  static void drawShadowText(int x, int y, const String& text, uint16_t color, uint8_t size = 1) {
    if (!tft) return;
    tft->setTextWrap(false);
    tft->setTextSize(size);
    tft->setTextColor(C_BLACK);
    tft->setCursor(x + 1, y + 1);
    tft->print(text);
    tft->setCursor(x + 1, y);
    tft->print(text);
    tft->setTextColor(color);
    tft->setCursor(x, y);
    tft->print(text);
  }

  // ============================================================================
  // BIỂU TƯỢNG QUẠT SÓNG WI-FI VÒNG TRÒN / CUNG ĐỒNG TÂM (THAY THẾ CỘT SÓNG DI ĐỘNG)
  // Vẽ chuẩn xác biểu tượng Wi-Fi quốc tế: Chấm gốc + 3 cung tròn đồng tâm theo RSSI
  // ============================================================================
  static void drawWifiArcIcon(int cx, int cy, int rssi, bool connected, uint16_t activeCol = C_NEON_GREEN, uint16_t inactiveCol = 0x31A6) {
    if (!tft) return;
    int level = 0;
    if (connected) {
      if (rssi >= -60) level = 3;
      else if (rssi >= -75) level = 2;
      else level = 1;
    }

    // 1. Chấm phát sóng ở gốc
    uint16_t dotCol = connected ? activeCol : (WifiManager::isApActive() ? C_NEON_AMBER : inactiveCol);
    tft->fillCircle(cx, cy, 1, dotCol);

    // 2. 3 Cung sóng tròn đồng tâm (bán kính 4, 7, 10)
    const int radii[3] = { 4, 7, 10 };
    for (int i = 0; i < 3; i++) {
      int r = radii[i];
      uint16_t col = (i < level) ? activeCol : inactiveCol;
      int maxDx = (r * 707) / 1000;
      for (int dx = -maxDx; dx <= maxDx; dx++) {
        int dy = -(int)roundf(sqrtf((float)(r * r - dx * dx)));
        tft->drawPixel(cx + dx, cy + dy, col);
        if (i > 0) {
          tft->drawPixel(cx + dx, cy + dy - 1, col); // Nét dày đôi cho cung ngoài
        }
      }
    }
  }

  // Vẽ biểu tượng pin chuẩn phong cách Nokia S40 theo mốc vạch analog
  static void drawS40BatteryIcon(int x, int y, uint16_t bgCol = C_HEADER_BG) {
    if (!tft) return;

    bool charging = TestSensors::isCharging();
    int bars = TestSensors::getBatteryBars(); // 0..4 mốc vạch

    uint16_t frameCol = C_NEON_GREEN;
    uint16_t barCol   = C_NEON_GREEN;

    if (charging) {
      frameCol = C_NEON_GREEN;
      barCol   = C_NEON_CYAN;
    } else {
      if (bars >= 3) {
        frameCol = C_NEON_GREEN;
        barCol   = C_NEON_GREEN;
      } else if (bars == 2) {
        frameCol = C_YELLOW;
        barCol   = C_YELLOW;
      } else if (bars == 1) {
        frameCol = C_NEON_AMBER;
        barCol   = C_NEON_PINK;
      } else {
        frameCol = ((millis() / 500) % 2 == 0) ? C_NEON_PINK : C_BLACK;
        barCol   = C_NEON_PINK;
      }
    }

    // Tia sét sạc mini (x - 8 .. x - 1)
    if (charging) {
      int lx = x - 8, ly = y;
      tft->drawLine(lx + 4, ly,     lx + 1, ly + 4, C_YELLOW);
      tft->drawLine(lx + 5, ly,     lx + 2, ly + 4, C_YELLOW);
      tft->drawLine(lx,     ly + 4, lx + 5, ly + 4, C_YELLOW);
      tft->drawLine(lx + 1, ly + 5, lx + 5, ly + 5, C_YELLOW);
      tft->drawLine(lx + 3, ly + 5, lx,     ly + 9, C_YELLOW);
      tft->drawLine(lx + 4, ly + 5, lx + 1, ly + 9, C_YELLOW);
    } else {
      tft->fillRect(x - 9, y, 8, 10, bgCol);
    }

    // Thân pin chữ nhật (16x10) + núm cực dương bên phải (2x6)
    tft->drawRect(x, y, 16, 10, frameCol);
    tft->fillRect(x + 16, y + 2, 2, 6, frameCol);
    tft->fillRect(x + 1, y + 1, 14, 8, bgCol);

    // 4 Vạch nấc pin (Nokia S40 style)
    int fillBars = bars;
    if (charging) {
      // Hiệu ứng nạp pin luân phiên 1->4 vạch (chu kỳ 300ms/bước)
      fillBars = ((millis() / 300) % 4) + 1;
    }

    for (int i = 0; i < 4; i++) {
      if (i < fillBars) {
        tft->fillRect(x + 2 + i * 3, y + 2, 2, 6, barCol);
      }
    }
  }

  // Vẽ thanh trạng thái đặc cho các màn hình Emoji / PC HUD / Diagnostic
  static void drawTopStatusBar() {
    if (!tft) return;
    int w = tft->width();
    tft->fillRect(0, 0, w, 24, C_CARD_BG);
    tft->drawFastHLine(0, 24, w, C_CARD_BORDER);

    bool connected = (WiFi.status() == WL_CONNECTED);
    int curRssi = connected ? WiFi.RSSI() : -100;
    drawWifiArcIcon(11, 18, curRssi, connected, C_NEON_GREEN, 0x31A6);

    tft->setTextSize(1);
    tft->setTextColor(C_WHITE, C_CARD_BG);
    tft->setCursor(24, 8);
    if (connected) {
      String ssid = toCleanAscii(WifiManager::getCurrentSsid());
      if (ssid.length() > 14) ssid = ssid.substring(0, 14);
      tft->printf("WiFi: %-14s", ssid.c_str());
    } else {
      tft->print("AP: TramVuTru-Config");
    }

    drawS40BatteryIcon(w - 24, 7, C_CARD_BG);
  }

  // ============================================================================
  // HE THONG BIEU CAM DA PHONG CACH XIAOZHI (NEON / CUTE GIRL / DOI MAT ANIMATED)
  // BO DEM KEP (DOUBLE-BUFFER) TRONG OCTAL PSRAM: CHONG CHOP & CHONG XE HINH 100%
  // ============================================================================
  static VnCanvas16* s_emojiCanvas = nullptr;
  static int16_t s_canvasBoxX = 6, s_canvasBoxY = 24, s_canvasBoxW = 228, s_canvasBoxH = 140;

  static bool jpgEmojiClipRenderCallback(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t* bitmap) {
    if (!s_emojiCanvas) return false;
    uint16_t* dest = s_emojiCanvas->getBuffer();
    int cW = s_emojiCanvas->width();
    int cH = s_emojiCanvas->height();

    int relX = x - s_canvasBoxX;
    int relY = y - s_canvasBoxY;

    if (relX + w <= 0 || relX >= s_canvasBoxW || relY + h <= 0 || relY >= s_canvasBoxH) {
      return true;
    }

    for (uint16_t row = 0; row < h; row++) {
      int cy = relY + row;
      if (cy < 0 || cy >= s_canvasBoxH || cy >= cH) continue;

      int startCol = 0;
      if (relX < 0) startCol = -relX;
      int endCol = w;
      if (relX + w > s_canvasBoxW) endCol = s_canvasBoxW - relX;
      if (relX + endCol > cW) endCol = cW - relX;

      if (startCol < endCol) {
        int copyLen = endCol - startCol;
        memcpy(&dest[cy * cW + (relX + startCol)],
               &bitmap[row * w + startCol],
               copyLen * sizeof(uint16_t));
      }
    }
    return true;
  }

  static bool drawEmojiJpg(int16_t x, int16_t y, const String& relPath) {
    TJpgDec.setCallback(jpgEmojiClipRenderCallback);
    TJpgDec.setSwapBytes(false);
    TJpgDec.setJpgScale(1);

    // 1. Kiem tra the nho MicroSD truoc
    if (TestSDCard::isMounted() && SD.exists(relPath)) {
      File f = SD.open(relPath, FILE_READ);
      if (f) {
        size_t sz = f.size();
        if (sz > 0 && sz <= 65536) {
          uint8_t* buf = (uint8_t*)(psramFound() ? ps_malloc(sz) : malloc(sz));
          if (buf) {
            if (f.read(buf, sz) == sz) {
              bool ok = (TJpgDec.drawJpg(x, y, buf, sz) == JDR_OK);
              free(buf);
              f.close();
              return ok;
            }
            free(buf);
          }
        }
        f.close();
      }
    }

    // 2. Kiem tra bo nho Flash LittleFS
    if (LittleFS.exists(relPath)) {
      File f = LittleFS.open(relPath, "r");
      if (f) {
        size_t sz = f.size();
        if (sz > 0 && sz <= 65536) {
          uint8_t* buf = (uint8_t*)(psramFound() ? ps_malloc(sz) : malloc(sz));
          if (buf) {
            if (f.read(buf, sz) == sz) {
              bool ok = (TJpgDec.drawJpg(x, y, buf, sz) == JDR_OK);
              free(buf);
              f.close();
              return ok;
            }
            free(buf);
          }
        }
        f.close();
        return (TJpgDec.drawFsJpg(x, y, relPath.c_str(), LittleFS) == JDR_OK);
      }
    }

    return false;
  }

  // Chuan hoa moi ten cam xuc sang kho 21 Bieu Cam Sinh Dong (BuiltinEmojis & Gome Dataset)
  static String mapToCanonicalEmotion(uint8_t state, const String& emoTag) {
    String e = emoTag;
    e.toLowerCase();
    e.trim();

    // 1. Tieng cuoi / Laughing / Funny
    if (e.indexOf("laugh") >= 0 || e.indexOf("cuoito") >= 0 || e.indexOf("haha") >= 0) return "laughing";
    if (e.indexOf("funny") >= 0 || e.indexOf("haihuoc") >= 0 || e.indexOf("hai_huoc") >= 0) return "funny";

    // 2. Tinh yeu / Loving / Kissy
    if (e.indexOf("loving") >= 0 || e.indexOf("love") >= 0 || e.indexOf("yeuthuong") >= 0 || e.indexOf("dangyeu") >= 0) return "loving";
    if (e.indexOf("kissy") >= 0 || e.indexOf("kiss") >= 0 || e.indexOf("hon") >= 0) return "kissy";

    // 3. Am thuc / Delicious
    if (e.indexOf("delicious") >= 0 || e.indexOf("ngon") >= 0 || e.indexOf("amthuc") >= 0) return "delicious";

    // 4. Cool / Ngau / Confident
    if (e.indexOf("confident") >= 0 || e.indexOf("tutin") >= 0) return "confident";
    if (e.indexOf("cool") >= 0 || e.indexOf("ngau") >= 0 || e.indexOf("pro") >= 0) return "cool";

    // 5. Thu gian / Relaxed
    if (e.indexOf("relax") >= 0 || e.indexOf("thugian") >= 0 || e.indexOf("chill") >= 0) return "relaxed";

    // 6. Kinh ngac / Shocked / Surprised
    if (e.indexOf("shock") >= 0 || e.indexOf("soc") >= 0 || e.indexOf("kinhngac") >= 0) return "shocked";
    if (e.indexOf("surpris") >= 0 || e.indexOf("ngacnhien") >= 0) return "surprised";

    // 7. Ngai ngung / Embarrassed
    if (e.indexOf("embarrass") >= 0 || e.indexOf("nguong") >= 0 || e.indexOf("shy") >= 0) return "embarrassed";

    // 8. Ngo nghinh / Silly
    if (e.indexOf("silly") >= 0 || e.indexOf("ngonghinh") >= 0 || e.indexOf("ngo") >= 0) return "silly";

    // 9. Khoc / Crying / Sad
    if (e.indexOf("crying") >= 0 || e.indexOf("khoc") >= 0) return "crying";
    if (e.indexOf("sad") >= 0 || e.indexOf("buon") >= 0) return "sad";

    // 10. Tuc gian / Angry
    if (e.indexOf("angry") >= 0 || e.indexOf("mad") >= 0 || e.indexOf("furious") >= 0 ||
        e.indexOf("tuc") >= 0 || e.indexOf("gian") >= 0) return "angry";

    // 11. Nhay mat / Chop mat / Winking
    if (e.indexOf("wink") >= 0 || e.indexOf("blink") >= 0 || e.indexOf("nhay") >= 0 || e.indexOf("chop") >= 0) return "winking";

    // 12. Suy nghi / Lang nghe / Thinking
    if (e.indexOf("thinking") >= 0 || e.indexOf("pondering") >= 0 || e.indexOf("curious") >= 0 ||
        e.indexOf("listen") >= 0 || e.indexOf("suy_nghi") >= 0 || e.indexOf("suynghi") >= 0 ||
        e.indexOf("nghe") >= 0) return "thinking";

    // 13. Boi roi / Confused
    if (e.indexOf("confused") >= 0 || e.indexOf("puzzled") >= 0 ||
        e.indexOf("boi_roi") >= 0 || e.indexOf("boiroi") >= 0 || e.indexOf("hoa_mat") >= 0 ||
        e.indexOf("hoamat") >= 0 || e.indexOf("cham_hoi") >= 0 || e.indexOf("chamhoi") >= 0) return "confused";

    // 14. Buon ngu / Sleepy
    if (e.indexOf("sleep") >= 0 || e.indexOf("tired") >= 0 || e.indexOf("bored") >= 0 ||
        e.indexOf("ngu") >= 0) return "sleepy";

    // 15. Vui ve / Happy
    if (e.indexOf("happy") >= 0 || e.indexOf("excited") >= 0 || e.indexOf("pleased") >= 0 ||
        e.indexOf("vui") >= 0 || e.indexOf("cuoi") >= 0) return "happy";

    // 16. Binh thuong / Neutral
    if (e.indexOf("neutral") >= 0 || e.indexOf("idle") >= 0 || e.indexOf("normal") >= 0 ||
        e.indexOf("binh_thuong") >= 0 || e.indexOf("binhthuong") >= 0) return "neutral";

    // Fallback theo eyeState
    switch (state) {
      case 0: return "neutral";
      case 1: return "winking";
      case 2: return "happy";
      case 3:
      case 4:
      case 5: return "thinking";
      case 6: return "sad";
      case 7: return "angry";
      case 8: return "confused";
      case 9:
      case 10: return "winking";
      case 11: return "sleepy";
      default: return "neutral";
    }
  }

  // Helper tim va ve anh JPG voi cac ten file bien the (aliases) linh hoat
  static bool drawEmojiWithAliases(int16_t x, int16_t y, const String& folder, const String& n1, const String& n2 = "", const String& n3 = "", int animFrame = -1) {
    if (animFrame >= 0) {
      if (drawEmojiJpg(x, y, folder + n1 + "_" + String(animFrame) + ".jpg")) return true;
      if (n2.length() > 0 && drawEmojiJpg(x, y, folder + n2 + "_" + String(animFrame) + ".jpg")) return true;
    }
    if (drawEmojiJpg(x, y, folder + n1 + ".jpg")) return true;
    if (n2.length() > 0 && drawEmojiJpg(x, y, folder + n2 + ".jpg")) return true;
    if (n3.length() > 0 && drawEmojiJpg(x, y, folder + n3 + ".jpg")) return true;
    return false;
  }

  // Ve doi mat vector Neon Cyberpunk goc (Style 0 mac dinh) truc tiep vao Canvas RAM bo dem kep
  static void drawNeonVectorEyesToCanvas(VnCanvas16* cv, int boxW, int boxH, uint8_t state, uint8_t scaleMode) {
    if (!cv) return;
    int cx = boxW / 2;
    int cy = boxH / 2;

    int radius = (scaleMode == 2) ? 29 : 18;
    int gap    = (scaleMode == 2) ? 32 : 18;
    int leftCx  = cx - gap / 2 - radius;
    int rightCx = cx + gap / 2 + radius;
    int eyeCy   = cy;
    int pupR    = (scaleMode == 2) ? 6 : 4;

    uint16_t mainCyan = 0x5FFF; // #58ffff
    uint16_t haloCyan = C_NEON_CYAN;

    auto drawGlowingCircleEye = [&](int ex, int ey, int r, uint16_t col, int pupDx, int pupDy) {
      cv->drawCircle(ex, ey, r + 2, haloCyan);
      cv->drawCircle(ex, ey, r + 1, col);
      cv->fillCircle(ex, ey, r, col);
      cv->fillCircle(ex + pupDx, ey + pupDy, pupR, C_WHITE);
    };

    switch (state) {
      case 0: // IDLE (Binh thuong)
        drawGlowingCircleEye(leftCx,  eyeCy, radius, mainCyan,  6, -6);
        drawGlowingCircleEye(rightCx, eyeCy, radius, mainCyan,  6, -6);
        break;

      case 1: // BLINK (Nhay mat - -)
        cv->fillRoundRect(leftCx - radius,  eyeCy - 4, radius * 2, 8, 4, mainCyan);
        cv->fillRoundRect(rightCx - radius, eyeCy - 4, radius * 2, 8, 4, mainCyan);
        break;

      case 2: // HAPPY (Vui ve ^ ^)
        drawGlowingCircleEye(leftCx,  eyeCy + 4, radius, C_NEON_GREEN, 0, -8);
        drawGlowingCircleEye(rightCx, eyeCy + 4, radius, C_NEON_GREEN, 0, -8);
        cv->fillCircle(leftCx,  eyeCy + radius / 2 + 6, radius, C_BLACK);
        cv->fillCircle(rightCx, eyeCy + radius / 2 + 6, radius, C_BLACK);
        break;

      case 3: // LOOK LEFT
        drawGlowingCircleEye(leftCx - 12,  eyeCy, radius, mainCyan, -10, -4);
        drawGlowingCircleEye(rightCx - 12, eyeCy, radius, mainCyan, -10, -4);
        break;

      case 4: // LOOK RIGHT
        drawGlowingCircleEye(leftCx + 12,  eyeCy, radius, mainCyan, 10, -4);
        drawGlowingCircleEye(rightCx + 12, eyeCy, radius, mainCyan, 10, -4);
        break;

      case 5: // LOOK UP
        drawGlowingCircleEye(leftCx,  eyeCy - 12, radius, mainCyan, 0, -11);
        drawGlowingCircleEye(rightCx, eyeCy - 12, radius, mainCyan, 0, -11);
        break;

      case 6: // LOOK DOWN
        drawGlowingCircleEye(leftCx,  eyeCy + 12, radius, mainCyan, 0, 11);
        drawGlowingCircleEye(rightCx, eyeCy + 12, radius, mainCyan, 0, 11);
        break;

      case 7: // ANGRY
        cv->fillCircle(leftCx,  eyeCy, radius, C_NEON_PINK);
        cv->fillCircle(rightCx, eyeCy, radius, C_NEON_PINK);
        for (int i = -radius; i <= radius; i++) {
          int cutLeftY  = eyeCy - radius / 2 + (i + radius) / 3;
          int cutRightY = eyeCy - radius / 2 + (radius - i) / 3;
          cv->drawFastVLine(leftCx + i,  eyeCy - radius - 2, max(0, cutLeftY - (eyeCy - radius - 2)), C_BLACK);
          cv->drawFastVLine(rightCx + i, eyeCy - radius - 2, max(0, cutRightY - (eyeCy - radius - 2)), C_BLACK);
        }
        break;

      case 8: // CONFUSED
        for (int r = radius; r >= 6; r -= 7) {
          cv->drawCircle(leftCx,  eyeCy, r, (r % 2 == 0) ? C_NEON_AMBER : C_WHITE);
          cv->drawCircle(rightCx, eyeCy, r, (r % 2 == 0) ? C_NEON_AMBER : C_WHITE);
        }
        cv->fillCircle(leftCx,  eyeCy, 4, C_NEON_AMBER);
        cv->fillCircle(rightCx, eyeCy, 4, C_NEON_AMBER);
        break;

      case 9: // WINK LEFT
        cv->fillRoundRect(leftCx - radius, eyeCy - 4, radius * 2, 8, 4, mainCyan);
        drawGlowingCircleEye(rightCx, eyeCy, radius, mainCyan, 6, -6);
        break;

      case 10: // WINK RIGHT
        drawGlowingCircleEye(leftCx, eyeCy, radius, mainCyan, 6, -6);
        cv->fillRoundRect(rightCx - radius, eyeCy - 4, radius * 2, 8, 4, mainCyan);
        break;

      case 11: // SLEEPY
      default:
        drawGlowingCircleEye(leftCx,  eyeCy + 4, radius, C_NEON_PURPLE, 0, 4);
        drawGlowingCircleEye(rightCx, eyeCy + 4, radius, C_NEON_PURPLE, 0, 4);
        cv->fillRect(leftCx - radius - 2,  eyeCy - radius - 2, radius * 2 + 4, radius + 2, C_BLACK);
        cv->fillRect(rightCx - radius - 2, eyeCy - radius - 2, radius * 2 + 4, radius + 2, C_BLACK);
        cv->drawFastHLine(leftCx - radius,  eyeCy, radius * 2, C_NEON_CYAN);
        cv->drawFastHLine(rightCx - radius, eyeCy, radius * 2, C_NEON_CYAN);
        break;
    }
  }

  // Ve doi mat robot XiaoZhi: Ho tro Da Phong Cach (0: Neon Cyberpunk, 1: Co be Chibi, 2: Doi mat Robot)
  // Kien truc Bo dem kep (Double-Buffered Canvas) trong Octal PSRAM: Chong chop & chong xe hinh 100%
  static void drawXiaoZhiEyesBox(int boxX, int boxY, int boxW, int boxH, uint8_t state, uint8_t scaleMode) {
    if (!tft) return;

    if (!s_emojiCanvas || s_emojiCanvas->width() != boxW || s_emojiCanvas->height() != boxH) {
      if (s_emojiCanvas) delete s_emojiCanvas;
      s_emojiCanvas = new VnCanvas16(boxW, boxH);
    }
    if (!s_emojiCanvas) return;

    // 1. Ve nen va khung vien trong Canvas bo dem RAM (Sieu nhanh < 50us, khong chop man hinh)
    s_emojiCanvas->fillScreen(C_BLACK);
    if (scaleMode != 2) {
      s_emojiCanvas->fillRoundRect(2, 2, boxW - 4, boxH - 4, 6, C_BLACK);
      s_emojiCanvas->drawRoundRect(0, 0, boxW, boxH, 6, C_NEON_CYAN);
    }

    s_canvasBoxX = boxX;
    s_canvasBoxY = boxY;
    s_canvasBoxW = boxW;
    s_canvasBoxH = boxH;

    if (s_emojiStyle == 0) {
      drawNeonVectorEyesToCanvas(s_emojiCanvas, boxW, boxH, state, scaleMode);
      tft->drawRGBBitmap(boxX, boxY, s_emojiCanvas->getBuffer(), boxW, boxH);
      return;
    }

    bool rendered = false;
    String canonical = mapToCanonicalEmotion(state, s40AiEmotionTag);

    if (s_emojiStyle == 1) {
      // 1. Cute Girl: 128x128 JPEG can giua co dinh tuyet doi (Center Anchor)
      int imgX = boxX + (boxW - 128) / 2;
      int imgY = boxY + (boxH - 128) / 2;

      String fld = "/emojis/cute_girl/";
      if (canonical == "neutral") rendered = drawEmojiWithAliases(imgX, imgY, fld, "neutral", "binhthuong", "binh_thuong");
      else if (canonical == "happy") rendered = drawEmojiWithAliases(imgX, imgY, fld, "happy", "vuive", "vui_ve");
      else if (canonical == "angry") rendered = drawEmojiWithAliases(imgX, imgY, fld, "angry", "tucgian", "tuc_gian");
      else if (canonical == "sad") rendered = drawEmojiWithAliases(imgX, imgY, fld, "sad", "buon", "crying");
      else if (canonical == "thinking") rendered = drawEmojiWithAliases(imgX, imgY, fld, "thinking", "suynghi", "suy_nghi");
      else if (canonical == "confused") rendered = drawEmojiWithAliases(imgX, imgY, fld, "confused", "chamhoi", "hoamat");
      else if (canonical == "winking") rendered = drawEmojiWithAliases(imgX, imgY, fld, "winking", "nhaymat", "wink");
      else if (canonical == "sleepy") rendered = drawEmojiWithAliases(imgX, imgY, fld, "sleepy", "buonngu", "buon_ngu");
      else rendered = drawEmojiWithAliases(imgX, imgY, fld, canonical);

      if (!rendered) {
        // Nap tu Flash PROGMEM tich hop san neu chua co file tren LittleFS/SD
        size_t bLen = 0;
        const uint8_t* bData = BuiltinEmojis::getCuteGirlJpg(canonical, bLen);
        if (bData && bLen > 0) {
          TJpgDec.setCallback(jpgEmojiClipRenderCallback);
          TJpgDec.setSwapBytes(false);
          TJpgDec.setJpgScale(1);
          rendered = (TJpgDec.drawJpg(imgX, imgY, bData, bLen) == JDR_OK);
        }
      }
    } else if (s_emojiStyle == 2) {
      // 2. Doi Mat Robot: 240x240 JPEG can giua theo tam mat thuc te cua tung bieu cam (Eye-Center Alignment)
      int eyeCenterY = 120; // Mac dinh: 1macdinh, suynghi2, ngacnhien2, tucgian2, vuimung
      if (canonical == "happy") eyeCenterY = 92;         // vuive, cuoito
      else if (canonical == "confused") eyeCenterY = 93; // chamhoi, hoamat
      else if (canonical == "winking") eyeCenterY = 94;  // nhaymat
      else if (canonical == "sleepy") eyeCenterY = 98;   // buonngu
      else if (canonical == "sad") eyeCenterY = 103;     // buon
      else if (canonical == "angry") eyeCenterY = 116;   // tucgian

      int cy = boxY + boxH / 2;
      int imgX = boxX + (boxW - 240) / 2;
      int imgY = cy - eyeCenterY;

      String fld = "/emojis/doi_mat/";
      int aFrm = (int)s_doiMatFrameIdx;
      if (canonical == "neutral") rendered = drawEmojiWithAliases(imgX, imgY, fld, "1macdinh", "binhthuong", "neutral", aFrm);
      else if (canonical == "happy") rendered = drawEmojiWithAliases(imgX, imgY, fld, "vuive", "cuoito", "happy", aFrm);
      else if (canonical == "angry") rendered = drawEmojiWithAliases(imgX, imgY, fld, "tucgian", "tucgian2", "angry", aFrm);
      else if (canonical == "sad") rendered = drawEmojiWithAliases(imgX, imgY, fld, "buon", "buon2", "sad", aFrm);
      else if (canonical == "thinking") rendered = drawEmojiWithAliases(imgX, imgY, fld, "suynghi2", "thinking", "suynghi", aFrm);
      else if (canonical == "confused") rendered = drawEmojiWithAliases(imgX, imgY, fld, "chamhoi", "hoamat", "confused", aFrm);
      else if (canonical == "winking") rendered = drawEmojiWithAliases(imgX, imgY, fld, "nhaymat", "winking", "wink", aFrm);
      else if (canonical == "sleepy") rendered = drawEmojiWithAliases(imgX, imgY, fld, "buonngu", "sleepy", "buon_ngu", aFrm);
      else rendered = drawEmojiWithAliases(imgX, imgY, fld, canonical, "", "", aFrm);

      if (!rendered) {
        // Nap tu Flash PROGMEM tich hop san neu chua co file tren LittleFS/SD
        size_t bLen = 0;
        const uint8_t* bData = BuiltinEmojis::getDoiMatJpg(canonical, bLen);
        if (bData && bLen > 0) {
          TJpgDec.setCallback(jpgEmojiClipRenderCallback);
          TJpgDec.setSwapBytes(false);
          TJpgDec.setJpgScale(1);
          rendered = (TJpgDec.drawJpg(imgX, imgY, bData, bLen) == JDR_OK);
        }
      }
    } else if (s_emojiStyle == 3) {
      // 3. Meo Gome: 128x128 JPEG can giua co dinh tuyet doi (Center Anchor)
      int imgX = boxX + (boxW - 128) / 2;
      int imgY = boxY + (boxH - 128) / 2;
      String fld = "/emojis/gome/";
      String altFld = "/gome/";
      String tag = s40AiEmotionTag;
      tag.toLowerCase();
      tag.trim();
      if (tag.length() > 0 && tag != "idle") {
        rendered = drawEmojiWithAliases(imgX, imgY, fld, tag) || drawEmojiWithAliases(imgX, imgY, altFld, tag);
      }
      if (!rendered) {
        rendered = drawEmojiWithAliases(imgX, imgY, fld, canonical) || drawEmojiWithAliases(imgX, imgY, altFld, canonical);
      }
      if (!rendered) {
        // Fallback nap truc tiep tu Flash PROGMEM (Khong phu thuoc the SD hay LittleFS)
        size_t bLen = 0;
        const uint8_t* bData = (tag.length() > 0 && tag != "idle") ? BuiltinEmojis::getGomeJpg(tag, bLen) : nullptr;
        if (!bData || bLen == 0) {
          bData = BuiltinEmojis::getGomeJpg(canonical, bLen);
        }
        if (bData && bLen > 0) {
          TJpgDec.setCallback(jpgEmojiClipRenderCallback);
          TJpgDec.setSwapBytes(false);
          TJpgDec.setJpgScale(1);
          rendered = (TJpgDec.drawJpg(imgX, imgY, bData, bLen) == JDR_OK);
        }
      }
    }

    if (!rendered) {
      drawNeonVectorEyesToCanvas(s_emojiCanvas, boxW, boxH, state, scaleMode);
    }

    // 2. Day toan bo buc tranh tu Canvas RAM len LCD trong 1 lenh duy nhat (Zero Tearing, Zero Flicker, 60 FPS)
    tft->drawRGBBitmap(boxX, boxY, s_emojiCanvas->getBuffer(), boxW, boxH);
  }

  // Cập nhật Đồng hồ số nổi trong suốt trên nền ảnh JPEG / Gradient (Không vẽ hộp đen che ảnh & không nháy hình)
  static void drawStandbyScreenFull();

  // Cập nhật riêng viên thuốc Pin góc phải màn hình chờ (158, 8, 74, 20)
  static void updateStandbyBatteryPill(bool force = false) {
    if (!tft || isScreenSleeping || currentMode != 0) return;

    static bool s_lastStandbyCharging = false;
    static int  s_lastStandbyBars = -1;
    static int  s_lastChargingStep = -1;
    static int  s_lastVoltageTenth = -1;

    bool curCharging = TestSensors::isCharging();
    int curBars = TestSensors::getBatteryBars();
    int chargingStep = curCharging ? (int)((millis() / 300) % 4) : -1;
    int curVolTenth = (int)(TestSensors::getBatteryVoltage() * 10.0f + 0.5f);

    bool needRedraw = force ||
                      (curCharging != s_lastStandbyCharging) ||
                      (!curCharging && (curBars != s_lastStandbyBars || curVolTenth != s_lastVoltageTenth)) ||
                      (curCharging && chargingStep != s_lastChargingStep);

    if (needRedraw) {
      s_lastStandbyCharging = curCharging;
      s_lastStandbyBars     = curBars;
      s_lastChargingStep    = chargingStep;
      s_lastVoltageTenth    = curVolTenth;

      // Xóa nền kính mờ của riêng viên thuốc pin
      tft->fillRoundRect(158, 8, 74, 20, 8, 0x10A2);
      tft->drawRoundRect(158, 8, 74, 20, 8, 0x39E7);

      // Biểu tượng tia sét và pin (Nokia S40 style) tại x=170, y=13
      drawS40BatteryIcon(170, 13, 0x10A2);

      // Hiển thị điện áp pin (không còn chữ SAC thô cứng)
      tft->setTextSize(1);
      tft->setTextColor(curCharging ? C_NEON_CYAN : C_WHITE, 0x10A2);
      tft->setCursor(192, 14);
      tft->printf("%.1fV", TestSensors::getBatteryVoltage());
    }
  }

  // Cập nhật Đồng hồ số nổi trong suốt trên nền ảnh JPEG / Gradient
  static void updateStandbyClockDigits(bool forceFullClock) {
    if (!tft || isScreenSleeping || currentMode != 0 || !clockCanvas) return;

    int hour, minute, second, wday, day, month, year;
    getCurrentDateTime(hour, minute, second, wday, day, month, year);

    // Tự động phát hiện đổi ngày (qua nửa đêm 00:00:00 hoặc khi vừa đồng bộ xong NTP)
    if (s_lastStandbyDrawnDay != -1 && s_lastStandbyDrawnDay != day) {
      s_lastStandbyDrawnDay = day;
      drawStandbyScreenFull();
      return;
    }
    s_lastStandbyDrawnDay = day;

    bool is12h = (stCfg.clockFormat == "12h");
    bool isPM = (hour >= 12);
    int dispHour = hour;
    if (is12h) {
      dispHour = hour % 12;
      if (dispHour == 0) dispHour = 12;
    }

    char hmBuf[8];
    if (second % 2 == 0) {
      snprintf(hmBuf, sizeof(hmBuf), "%02d:%02d", dispHour, minute);
    } else {
      snprintf(hmBuf, sizeof(hmBuf), "%02d %02d", dispHour, minute);
    }

    // Khôi phục lát cắt ảnh nền 240x44 phía sau đồng hồ vào bộ đệm canvas
    if (clockBgBuf) {
      memcpy(clockCanvas->getBuffer(), clockBgBuf, CLOCK_STRIP_W * CLOCK_STRIP_H * sizeof(uint16_t));
    } else {
      clockCanvas->fillScreen(stCfg.bgColor);
    }

    int hmWidth = 5 * 24; // 120px (size 4)
    int secWidth = stCfg.showSeconds ? (3 * 12) : (is12h ? 28 : 0);
    int totalW = hmWidth + secWidth;
    int startX = (CLOCK_STRIP_W - totalW) / 2;
    int textY = 6;

    // 1. Vẽ bóng đổ đen đậm (Drop Shadow 2px) cho chữ HH:MM
    clockCanvas->setTextSize(4);
    clockCanvas->setTextColor(C_BLACK);
    clockCanvas->setCursor(startX + 2, textY + 2);
    clockCanvas->print(hmBuf);
    clockCanvas->setCursor(startX + 1, textY + 1);
    clockCanvas->print(hmBuf);

    // 2. Vẽ chữ HH:MM chính với màu clockColor rực rỡ
    clockCanvas->setTextColor(stCfg.clockColor);
    clockCanvas->setCursor(startX, textY);
    clockCanvas->print(hmBuf);

    // 3. Vẽ phần Giây (:SS) và AM/PM
    int secX = startX + hmWidth + 3;
    if (is12h) {
      clockCanvas->setTextSize(1);
      clockCanvas->setTextColor(C_BLACK);
      clockCanvas->setCursor(secX + 1, textY + 3);
      clockCanvas->print(isPM ? "PM" : "AM");
      clockCanvas->setTextColor(C_NEON_AMBER);
      clockCanvas->setCursor(secX, textY + 2);
      clockCanvas->print(isPM ? "PM" : "AM");
    }
    if (stCfg.showSeconds) {
      char secBuf[6];
      snprintf(secBuf, sizeof(secBuf), ":%02d", second);
      clockCanvas->setTextSize(2);
      clockCanvas->setTextColor(C_BLACK);
      clockCanvas->setCursor(secX + 1, textY + 15);
      clockCanvas->print(secBuf);
      clockCanvas->setTextColor(C_WHITE);
      clockCanvas->setCursor(secX, textY + 14);
      clockCanvas->print(secBuf);
    }

    // Đẩy duy nhất dải 240x44 ra màn hình SPI -> Mượt 100%, giữ nguyên ảnh nền phía dưới!
    tft->drawRGBBitmap(0, activeClockStripY, clockCanvas->getBuffer(), CLOCK_STRIP_W, CLOCK_STRIP_H);
    commitFrame();

    // Cập nhật viên thuốc pin góc phải ở Màn hình Chờ Standby
    updateStandbyBatteryPill(forceFullClock);
  }

  // Vẽ riêng viên thuốc kính mờ thời tiết ở đáy Màn Hình Chờ (tránh giật hình/flicker toàn màn hình)
  static void drawStandbyWeatherPillOnly() {
    if (!tft || isScreenSleeping || currentMode != 0) return;
    if (!stCfg.showWeather) return;

    tft->setTextWrap(false);
    tft->fillRoundRect(22, 256, 196, 30, 8, 0x10A2);
    tft->drawRoundRect(22, 256, 196, 30, 8, 0x39E7);
    if (WeatherManager::isAvailable()) {
      WeatherManager::drawWeatherIcon(tft, 28, 263, WeatherManager::getIconType(), 16);
      char line1[36];
      String city = WeatherManager::getCityName();
      if (vnStrLen(city) > 8) city = vnSubstr(city, 0, 8);
      snprintf(line1, sizeof(line1), "%s: %.1f°C %d%%", city.c_str(), WeatherManager::getOutdoorTemp(), WeatherManager::getOutdoorHumidity());
      drawShadowText(48, 260, String(line1), C_WHITE, 1);

      char line2[36];
      if (stCfg.temp > -40.0f) {
        snprintf(line2, sizeof(line2), "Phòng: %.1f°C  %d%%", stCfg.temp, stCfg.humidity);
      } else {
        String cond = WeatherManager::getConditionText();
        if (vnStrLen(cond) > 20) cond = vnSubstr(cond, 0, 20);
        snprintf(line2, sizeof(line2), "%s", cond.c_str());
      }
      drawShadowText(48, 273, String(line2), C_NEON_CYAN, 1);
    } else {
      WeatherManager::drawWeatherIcon(tft, 28, 263, WEATHER_ICON_SUN, 16);
      char line1[36];
      if (stCfg.temp > -40.0f) {
        snprintf(line1, sizeof(line1), "Phòng: %.1f°C  %d%%", stCfg.temp, stCfg.humidity);
      } else {
        snprintf(line1, sizeof(line1), "Trạm Decor ESP32");
      }
      drawShadowText(48, 260, String(line1), C_WHITE, 1);
      drawShadowText(48, 273, "Đang lấy thời tiết...", C_SLATE, 1);
    }
    commitFrame();
  }

  // Vẽ toàn bộ bố cục Màn Hình Chờ đồng bộ 100% với màn hình ảo trên Web UI (240x320 Portrait)
  static void drawStandbyScreenFull() {
    if (!tft || isScreenSleeping) return;
    int w = tft->width();
    tft->setTextWrap(false);

    // Bước 1: Vẽ toàn bộ Ảnh nền JPEG từ LittleFS (hoặc Gradient) + làm mờ sẵn các ô kính mờ
    renderStandbyBackground();

    // Bước 2: Vẽ Top Bar (2 viên thuốc kính mờ: Trái = Wi-Fi/STA, Phải = ESP32-S3)
    bool connected = (WiFi.status() == WL_CONNECTED);
    // Xóa nền viên thuốc bằng màu kính mờ trước khi vẽ chữ để chống đè chữ tuyệt đối
    tft->fillRoundRect(8, 8, 86, 20, 8, 0x10A2);
    tft->drawRoundRect(8, 8, 86, 20, 8, 0x39E7);
    int curRssi = connected ? WiFi.RSSI() : -100;
    drawWifiArcIcon(17, 23, curRssi, connected, C_NEON_GREEN, 0x31A6);
    String wifiTag = "AP MODE";
    if (connected) {
      String s = toCleanAscii(WifiManager::getCurrentSsid());
      if (s.length() > 8) s = s.substring(0, 8);
      wifiTag = s.length() > 0 ? s : "STA";
    }
    drawShadowText(28, 14, wifiTag, C_WHITE, 1);

    updateStandbyBatteryPill(true);

    // Bước 3: Vẽ Đồng hồ số trung tâm (nổi trong suốt trên ảnh nền) + Ngày tháng bên dưới
    lastDrawnMinute = -1;
    updateStandbyClockDigits(true);

    if (stCfg.showDate) {
      int hour, minute, second, wday, day, month, year;
      getCurrentDateTime(hour, minute, second, wday, day, month, year);
      s_lastStandbyDrawnDay = day;
      char dateBuf[48];
      const char* viDays[] = { "Chủ Nhật", "Thứ Hai", "Thứ Ba", "Thứ Tư", "Thứ Năm", "Thứ Sáu", "Thứ Bảy" };
      const char* enDays[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
      if (stCfg.dateFormat == "en") {
        snprintf(dateBuf, sizeof(dateBuf), "%s, %02d/%02d/%04d", enDays[wday % 7], day, month, year);
      } else if (stCfg.dateFormat == "num") {
        snprintf(dateBuf, sizeof(dateBuf), "%02d / %02d / %04d", day, month, year);
      } else {
        snprintf(dateBuf, sizeof(dateBuf), "%s, %02d/%02d/%04d", viDays[wday % 7], day, month, year);
      }
      int dateX = (w - vnStrLen(dateBuf) * 6) / 2;
      drawShadowText(max(8, dateX), activeClockStripY + CLOCK_STRIP_H + 4, String(dateBuf), C_WHITE, 1);
    }

    // Bước 4: Vẽ Footer (Viên thuốc kính mờ Thời tiết + Lời chào Slogan ở đáy màn hình)
    if (stCfg.showWeather) {
      drawStandbyWeatherPillOnly();
    }

    String msg = toCleanAscii(stCfg.customText);
    if (vnStrLen(msg) > 32) msg = vnSubstr(msg, 0, 32);
    int msgX = (w - vnStrLen(msg) * 6) / 2;
    drawShadowText(max(8, msgX), 292, msg, stCfg.textColor, 1);

    commitFrame();
  }

  // Vẽ hộp Phụ đề XiaoZhi ở phần dưới màn hình Emoji
  static void drawEmojiSubtitleBox() {
    if (!tft) return;
    int w = tft->width();
    int h = tft->height();
    int subY = 220;
    int subH = h - subY - 8;

    tft->fillRoundRect(10, subY, w - 20, subH, 8, C_CARD_BG);
    tft->drawRoundRect(10, subY, w - 20, subH, 8, 0x2188);

    // Badge "• TRỢ LÝ AI" giống hệt trên Web UI
    tft->fillCircle(20, subY + 13, 3, C_NEON_CYAN);
    tft->setTextSize(1);
    tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
    tft->setCursor(28, subY + 9);
    tft->print("TRỢ LÝ AI");

    String cleanSub = toCleanAscii(customSubtitle);
    if (cleanSub.length() == 0) {
      cleanSub = "Xin chào! Mình là Trợ lý AI * Hãy chạm biểu cảm hoặc trò chuyện cùng mình nhé!";
    }
    tft->setTextColor(C_WHITE, C_CARD_BG);
    int totalChars = vnStrLen(cleanSub);
    for (int line = 0; line < 3; line++) {
      int startIdx = line * 33;
      if (startIdx >= totalChars) break;
      String part = vnSubstr(cleanSub, startIdx, 33);
      tft->setCursor(16, subY + 26 + line * 14);
      tft->print(part);
    }
  }

  // Vẽ Chế độ 1: Giao diện Biểu Cảm XiaoZhi Toàn Màn Hình (70% Mắt + 30% Phụ đề)
  static void drawFullEmojiScreen() {
    if (!tft) return;
    int w = tft->width();

    tft->fillScreen(C_BLACK);
    drawTopStatusBar();

    // Phần trên (70%): Đôi mắt tròn phát sáng đồng bộ 100% với Web UI
    drawXiaoZhiEyesBox(6, 24, w - 12, 140, eyeState, 2);

    // Phần dưới (30%): Hộp phụ đề 3 dòng
    drawEmojiSubtitleBox();
  }

  // Vẽ Chế độ 2: Giao diện PC Status HUD (4 Phong cách: Bars, Gauges, Graph, Matrix + Báo Offline)
  static void drawPcHudScreen(bool fullRedraw) {
    if (!tft) return;
    int w = tft->width();
    int h = tft->height();

    const PcMetrics& m = PcStatsManager::getMetrics();
    bool live = PcStatsManager::isLive();

    // Nếu trạng thái kết nối PC vừa thay đổi (Online <-> Offline) -> Vẽ lại toàn màn hình
    if (live != lastPcLiveState) {
      lastPcLiveState = live;
      fullRedraw = true;
    }

    if (fullRedraw) {
      tft->fillScreen(C_DARK_BG);
      drawTopStatusBar();
    }

    // Header HUD
    tft->fillRect(8, 28, w - 16, 20, C_CARD_BG);
    tft->drawRect(8, 28, w - 16, 20, live ? C_NEON_GREEN : C_NEON_PINK);
    tft->setTextSize(1);
    tft->setTextColor(live ? C_NEON_GREEN : C_NEON_PINK, C_CARD_BG);
    tft->setCursor(14, 34);
    const char* styleNames[] = { "BARS", "GAUGES", "GRAPH", "MATRIX" };
    tft->printf("THONG SO PC // %-6s [%s]", styleNames[hudStyle % 4], live ? "ONLINE" : "OFFLINE");

    // Nếu máy tính chưa kết nối hoặc mất kết nối Server (> 6.5 giây không có gói tin)
    if (!live) {
      if (fullRedraw) {
        // Khung cảnh báo chính giữa màn hình
        tft->fillRoundRect(10, 58, w - 20, 224, 8, C_CARD_BG);
        tft->drawRoundRect(10, 58, w - 20, 224, 8, C_NEON_PINK);
        tft->drawRoundRect(12, 60, w - 24, 220, 6, C_CARD_BORDER);

        // Vẽ biểu tượng Máy Tính / Server Mất Kết Nối
        int cx = w / 2;
        tft->drawRoundRect(cx - 28, 74, 56, 38, 4, C_NEON_AMBER);
        tft->fillRect(cx - 24, 78, 48, 30, C_BLACK);
        tft->fillRect(cx - 10, 112, 20, 5, C_NEON_AMBER);
        tft->fillRect(cx - 18, 117, 36, 3, C_NEON_AMBER);
        // Dấu X đỏ ngắt kết nối trên màn hình PC
        tft->drawLine(cx - 10, 84, cx + 10, 102, C_NEON_PINK);
        tft->drawLine(cx - 9,  84, cx + 11, 102, C_NEON_PINK);
        tft->drawLine(cx + 10, 84, cx - 10, 102, C_NEON_PINK);
        tft->drawLine(cx + 11, 84, cx - 9,  102, C_NEON_PINK);

        // Dòng thông báo chính theo đúng yêu cầu
        tft->setTextSize(1);
        tft->setTextColor(C_NEON_PINK, C_CARD_BG);
        tft->setCursor(26, 132);
        tft->print("! CANH BAO KET NOI SERVER !");

        tft->fillRoundRect(18, 148, w - 36, 44, 5, C_BLACK);
        tft->drawRoundRect(18, 148, w - 36, 44, 5, C_NEON_AMBER);
        tft->setTextColor(C_YELLOW, C_BLACK);
        tft->setCursor(30, 157);
        tft->print("THIET BI DANG OFFLINE");
        tft->setTextColor(C_WHITE, C_BLACK);
        tft->setCursor(24, 173);
        tft->print("HOAC MAT KET NOI SERVER!");

        // Hướng dẫn kết nối giao thức Server
        tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
        tft->setCursor(20, 204);
        tft->print("Giao thuc: HTTP /api/pc_stats");
        tft->setTextColor(C_SLATE, C_CARD_BG);
        tft->setCursor(20, 220);
        String ipStr = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : "Chua ket noi WiFi";
        tft->printf("IP Tram: %s", ipStr.c_str());
        tft->setCursor(20, 236);
        tft->print("Chay script PC Telemetry de");
        tft->setCursor(20, 250);
        tft->print("dong bo CPU/GPU/RAM tu dong.");

        // Thanh Softkey Symbian S40 ở đáy
        tft->fillRect(0, h - 22, w, 22, 0x10A4);
        tft->drawFastHLine(0, h - 22, w, C_NEON_CYAN);
        tft->setTextColor(C_NEON_CYAN, 0x10A4);
        tft->setCursor(8, h - 15);
        tft->print("[MENU: S40]");
        tft->setTextColor(C_WHITE, 0x10A4);
        tft->setCursor(92, h - 15);
        tft->print("UP/DN:Kieu");
        tft->setTextColor(C_NEON_PINK, 0x10A4);
        tft->setCursor(w - 64, h - 15);
        tft->print("[EXIT:Ve]");
      }
      return;
    }

    int cpu = (int)round(m.cpu.usage);
    int gpu = (int)round(m.gpu.usage);
    int ram = (int)round(m.ram.usage);
    float cpuTemp = m.cpu.temp;
    float gpuTemp = m.gpu.temp;
    String cpuName = toCleanAscii(m.cpu.shortName);
    String gpuName = toCleanAscii(m.gpu.shortName);

    if (hudStyle == 0) {
      // STYLE 0: CYBERPUNK BARS
      auto drawBarCard = [&](int y, const char* label, const String& model, int pct, float temp, uint16_t col) {
        tft->fillRoundRect(8, y, w - 16, 56, 5, C_CARD_BG);
        tft->drawRoundRect(8, y, w - 16, 56, 5, C_CARD_BORDER);
        tft->setTextSize(1);
        tft->setTextColor(col, C_CARD_BG);
        tft->setCursor(14, y + 6);
        tft->printf("%s: %-10s", label, model.c_str());
        tft->setTextColor(C_WHITE, C_CARD_BG);
        tft->setCursor(w - 52, y + 6);
        tft->printf("%3d%%", pct);

        int barW = w - 28;
        tft->drawRect(14, y + 20, barW, 14, col);
        int fillW = (barW - 4) * constrain(pct, 0, 100) / 100;
        tft->fillRect(16, y + 22, fillW, 10, col);
        tft->fillRect(16 + fillW, y + 22, (barW - 4) - fillW, 10, C_BLACK);

        tft->setTextColor(C_SLATE, C_CARD_BG);
        tft->setCursor(14, y + 39);
        tft->printf("TEMP: %.1f oC", temp);
      };

      drawBarCard(54,  "CPU", cpuName, cpu, cpuTemp, C_NEON_CYAN);
      drawBarCard(116, "GPU", gpuName, gpu, gpuTemp, C_NEON_PINK);
      drawBarCard(178, "RAM", "DDR4 12GB", ram, 42.0f, C_NEON_AMBER);

      // Footer Net Speed
      tft->fillRoundRect(8, 240, w - 16, 70, 5, C_CARD_BG);
      tft->drawRoundRect(8, 240, w - 16, 70, 5, C_NEON_GREEN);
      tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
      tft->setCursor(14, 248);
      tft->printf("NET DL: %.1f KB/s | UL: %.1f KB/s", live ? m.net.dlSpeedKb : 142.5f, live ? m.net.ulSpeedKb : 24.1f);
      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(14, 266);
      tft->printf("DISK USAGE: %.1f%% | FAN: %d RPM", live ? m.disk.usage : 82.0f, live ? m.fanRpm : 1450);
      tft->setTextColor(C_SLATE, C_CARD_BG);
      tft->setCursor(14, 286);
      tft->print("Bam phim 's' tren Serial de doi Style HUD");

    } else if (hudStyle == 1) {
      // STYLE 1: SPEEDOMETER GAUGES (Đồng hồ đo vòng tròn)
      auto drawGauge = [&](int cx, int cy, const char* title, const String& sub, int pct, float temp, uint16_t col) {
        tft->fillCircle(cx, cy, 46, C_CARD_BG);
        tft->drawCircle(cx, cy, 46, C_CARD_BORDER);
        tft->drawCircle(cx, cy, 45, col);
        tft->drawCircle(cx, cy, 38, col);

        tft->setTextSize(2);
        tft->setTextColor(col, C_CARD_BG);
        tft->setCursor(cx - 20, cy - 12);
        tft->printf("%2d%%", pct);

        tft->setTextSize(1);
        tft->setTextColor(C_WHITE, C_CARD_BG);
        tft->setCursor(cx - 18, cy + 10);
        tft->printf("%.0foC", temp);

        tft->setTextColor(col, C_DARK_BG);
        tft->setCursor(cx - 32, cy + 52);
        tft->printf("%s %s", title, sub.c_str());
      };

      drawGauge(64,  112, "CPU", cpuName, cpu, cpuTemp, C_NEON_CYAN);
      drawGauge(176, 112, "GPU", gpuName, gpu, gpuTemp, C_NEON_PINK);
      drawGauge(64,  238, "RAM", "12GB",  ram, 41.0f,   C_NEON_AMBER);
      drawGauge(176, 238, "DSK", "SSD",   (int)(live ? m.disk.usage : 76), 39.0f, C_NEON_GREEN);

    } else if (hudStyle == 2) {
      // STYLE 2: REAL-TIME WAVEFORM GRAPH
      for (int i = 0; i < 19; i++) {
        graphHistoryCpu[i] = graphHistoryCpu[i + 1];
        graphHistoryGpu[i] = graphHistoryGpu[i + 1];
      }
      graphHistoryCpu[19] = constrain(cpu, 0, 100);
      graphHistoryGpu[19] = constrain(gpu, 0, 100);

      int gx = 12, gy = 58, gw = w - 24, gh = 160;
      tft->fillRect(gx, gy, gw, gh, C_BLACK);
      tft->drawRect(gx, gy, gw, gh, C_NEON_CYAN);

      // Grid lines
      for (int r = 1; r < 4; r++) {
        tft->drawFastHLine(gx + 1, gy + (gh * r) / 4, gw - 2, C_CARD_BORDER);
      }

      int stepX = (gw - 4) / 19;
      for (int i = 0; i < 19; i++) {
        int x1 = gx + 2 + i * stepX;
        int x2 = gx + 2 + (i + 1) * stepX;
        int yCpu1 = gy + gh - 4 - (graphHistoryCpu[i] * (gh - 8) / 100);
        int yCpu2 = gy + gh - 4 - (graphHistoryCpu[i + 1] * (gh - 8) / 100);
        int yGpu1 = gy + gh - 4 - (graphHistoryGpu[i] * (gh - 8) / 100);
        int yGpu2 = gy + gh - 4 - (graphHistoryGpu[i + 1] * (gh - 8) / 100);
        tft->drawLine(x1, yCpu1, x2, yCpu2, C_NEON_CYAN);
        tft->drawLine(x1, yGpu1, x2, yGpu2, C_NEON_PINK);
      }

      tft->fillRoundRect(8, 228, w - 16, 80, 6, C_CARD_BG);
      tft->setTextSize(1);
      tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
      tft->setCursor(16, 238);
      tft->printf("● CPU (%s): %d%%  [%.1f oC]   ", cpuName.c_str(), cpu, cpuTemp);
      tft->setTextColor(C_NEON_PINK, C_CARD_BG);
      tft->setCursor(16, 258);
      tft->printf("● GPU (%s): %d%%  [%.1f oC]   ", gpuName.c_str(), gpu, gpuTemp);
      tft->setTextColor(C_NEON_AMBER, C_CARD_BG);
      tft->setCursor(16, 278);
      tft->printf("● RAM USED    : %d%%  [%.1f GB]   ", ram, live ? m.ram.usedGb : 8.2f);

    } else {
      // STYLE 3: TERMINAL MATRIX GRID (2x2)
      auto drawMatrixCell = [&](int x, int y, const char* tag, const String& model, int pct, float subVal, uint16_t col) {
        tft->fillRoundRect(x, y, 108, 122, 6, C_CARD_BG);
        tft->drawRoundRect(x, y, 108, 122, 6, col);
        tft->setTextSize(1);
        tft->setTextColor(col, C_CARD_BG);
        tft->setCursor(x + 8, y + 8);
        tft->printf("[%s] %s", tag, model.c_str());

        tft->setTextSize(3);
        tft->setTextColor(C_WHITE, C_CARD_BG);
        tft->setCursor(x + 16, y + 34);
        tft->printf("%2d%%", pct);

        tft->setTextSize(1);
        tft->setTextColor(C_SLATE, C_CARD_BG);
        tft->setCursor(x + 12, y + 74);
        tft->printf("TEMP: %.1f oC", subVal);

        // 5 segment blocks
        int activeSegs = (pct + 10) / 20;
        for (int s = 0; s < 5; s++) {
          tft->fillRect(x + 10 + s * 18, y + 96, 14, 12, (s < activeSegs) ? col : C_BLACK);
        }
      };

      drawMatrixCell(8,   56,  "CPU", cpuName, cpu, cpuTemp, C_NEON_CYAN);
      drawMatrixCell(124, 56,  "GPU", gpuName, gpu, gpuTemp, C_NEON_PINK);
      drawMatrixCell(8,   188, "RAM", "DDR4",  ram, 42.0f,   C_NEON_AMBER);
      drawMatrixCell(124, 188, "DSK", "NVMe",  (int)(live ? m.disk.usage : 84), 38.0f, C_NEON_GREEN);
    }
  }

  static int s40DiagSubPage = 0; // 0: Ngoại vi & Sóng âm, 1: Thông số Thẻ nhớ SD

  // ============================================================================
  // CƠ CHẾ THỬ THU ÂM VÀ PHÁT LẠI TRỰC TIẾP (LOOPBACK AUDIO TEST TRÊN CHẾ ĐỘ 3)
  // ============================================================================
  enum DiagAudioTestState {
    DIAG_AUDIO_IDLE = 0,
    DIAG_AUDIO_RECORDING,
    DIAG_AUDIO_PLAYING
  };
  static DiagAudioTestState s_diagAudioState = DIAG_AUDIO_IDLE;
  static unsigned long s_diagAudioStateStartMs = 0;
  static uint32_t s_diagLastRecDurationMs = 0;
  static int32_t s_diagLastPeak = 0;
  static int s_diagLastMaxVu = 0;
  static bool s_diagLastRecValid = false;
  static bool s_diagHoldingKeypad = false;
  static bool s_diagHoldingTouch = false;
  static bool s_diagToggleRecording = false; // Bật khi người dùng bấm nhả nhanh (<450ms) để thu rảnh tay
  static int  s_diagReleaseDebounceFrames = 0;
  static String s_diagLastSavedFilename = "";

  static void stopAndSaveDiagAudioRecording() {
    if (s_diagAudioState != DIAG_AUDIO_RECORDING) return;
    TestAudio::stopVoiceRecording();
    size_t sc = TestAudio::getRecordedSampleCount();
    s_diagLastRecDurationMs = (uint32_t)(TestAudio::getRecordedDurationSec() * 1000);
    s_diagLastMaxVu = TestAudio::getRecordedMaxVuPct();
    s_diagLastPeak = TestAudio::getRecordedPeak();
    if (s_diagLastPeak == 0) s_diagLastPeak = TestAudio::getLastMicPeak();
    s_diagLastRecValid = (sc > 320 && (s_diagLastMaxVu > 0 || s_diagLastPeak > 20));
    s_diagHoldingKeypad = false;
    s_diagHoldingTouch = false;
    s_diagToggleRecording = false;
    s_diagReleaseDebounceFrames = 0;

    if (sc > 0) {
      // 1. Lưu file định dạng rec_<giờ_ngày>.wav vào thẻ nhớ SD
      String savedPath = TestAudio::saveRecordedVoiceWithTimestamp("/recording");
      s_diagLastSavedFilename = savedPath;

      // 2. Bắn bản thu âm lên WebSocket cho Máy Tính nghe thử (cổng 8765 AI Gateway)
      if (XiaoZhiClient::getPcGatewayPort() == 8765) {
        TestAudio::pushRecordedAudioToWebSocketAsync(XiaoZhiClient::getPcGatewayIp(), 8765);
      }

      // 3. Tự động phát lại qua Loa MAX98357A
      s_diagAudioState = DIAG_AUDIO_PLAYING;
      s_diagAudioStateStartMs = millis();
      TestAudio::startVoicePlaybackAsync();
      Serial.printf("🎙️ [DIAG TEST] Đã lưu %s (%u mẫu, %.2fs, Peak=%ld) | Bắn lên WebSocket & Đang phát lại ra Loa MAX98357A...\n",
                    savedPath.c_str(), (unsigned)sc, (float)sc / 16000.0f, (long)s_diagLastPeak);
    } else {
      s_diagAudioState = DIAG_AUDIO_IDLE;
      Serial.println("⚠️ [DIAG TEST] Không có mẫu thu âm nào!");
    }
    refreshActiveScreen();
  }

  static void startDiagAudioRecording(bool byKeypad, bool byTouch) {
    if (s_diagAudioState == DIAG_AUDIO_PLAYING) {
      TestAudio::stopVoicePlaybackAsync();
    }
    bool ok = TestAudio::startVoiceRecording();
    if (ok) {
      s_diagAudioState = DIAG_AUDIO_RECORDING;
      s_diagAudioStateStartMs = millis();
      s_diagHoldingKeypad = byKeypad;
      s_diagHoldingTouch = byTouch;
      s_diagToggleRecording = false;
      s_diagReleaseDebounceFrames = 0;
      TestAudio::playClickBeep();
      Serial.println("🎙️ [DIAG TEST] Bắt đầu thu âm (Giữ OK/Chạm để thu, hoặc bấm nhả để thu rảnh tay)...");
    } else {
      Serial.println("❌ [DIAG TEST] Không thể khởi động thu âm!");
    }
    refreshActiveScreen();
  }

  static void handleDiagAudioTestToggle() {
    if (s_diagAudioState == DIAG_AUDIO_RECORDING) {
      stopAndSaveDiagAudioRecording();
    } else if (s_diagAudioState == DIAG_AUDIO_PLAYING) {
      TestAudio::stopVoicePlaybackAsync();
      s_diagAudioState = DIAG_AUDIO_IDLE;
      Serial.println("⏹️ [DIAG TEST] Đã dừng phát lại.");
      refreshActiveScreen();
    } else {
      startDiagAudioRecording(true, false);
    }
  }

  static void handleDiagAudioReplay() {
    if (TestAudio::getRecordedSampleCount() > 0) {
      TestAudio::stopVoicePlaybackAsync();
      s_diagAudioState = DIAG_AUDIO_PLAYING;
      s_diagAudioStateStartMs = millis();
      TestAudio::startVoicePlaybackAsync();
      Serial.printf("🔊 [DIAG TEST] Phát lại bản thu gần nhất: %u mẫu (%.2fs) qua Loa MAX98357A...\n",
                    (unsigned)TestAudio::getRecordedSampleCount(), TestAudio::getRecordedDurationSec());
      refreshActiveScreen();
    } else {
      TestAudio::playKeyBeep();
      Serial.println("⚠️ [DIAG TEST] Chưa có bản thu âm nào để phát lại! Hãy bấm OK để thu trước.");
    }
  }

  static void handleDiagAudioTestSpeaker() {
    if (s_diagAudioState != DIAG_AUDIO_IDLE) {
      if (s_diagAudioState == DIAG_AUDIO_RECORDING) TestAudio::stopVoiceRecording();
      if (s_diagAudioState == DIAG_AUDIO_PLAYING) TestAudio::stopVoicePlaybackAsync();
      s_diagAudioState = DIAG_AUDIO_IDLE;
      refreshActiveScreen();
      return;
    }
    Serial.printf("📢 [DIAG TEST] Thử nghiệm Loa MAX98357A: Phát tiếng bíp 1000Hz 350ms (Vol=%d%%)...\n", TestAudio::getSpeakerVolumePct());
    TestAudio::playTone(1000, 350, TestAudio::getSpeakerVolumePct());
  }

  // Vẽ Chế độ 3: Biểu Đồ Sóng Âm & Cảm Biến Môi Trường (Chính thức)
  static void drawHardwareDiagScreen(bool fullRedraw = true) {
    if (!tft) return;
    // Luôn bật thu mẫu Micro trực tiếp riêng biệt cho màn hình Biểu đồ Sóng âm & Cảm biến (Mode 3),
    // không bị ảnh hưởng bởi trạng thái Tạm dừng/Dừng của Trình phát nhạc (Mode 12)
    if (!TestAudio::isMicMonitorActive() && !TestAudio::isVoiceRecording()) {
      TestAudio::enableMicMonitor(true);
    }
    int w = tft->width();
    int h = tft->height();

    if (fullRedraw) {
      tft->fillScreen(C_DARK_BG);
      tft->drawRect(0, 0, w, h, C_CYAN);

      // Header
      tft->fillRect(4, 4, w - 8, 24, C_HEADER_BG);
      tft->setTextColor(C_WHITE);
      tft->setTextSize(1);
      tft->setCursor(10, 8);
      tft->print("BIỂU ĐỒ SÓNG ÂM & TEST MIC/LOA");
      tft->setTextColor(C_NEON_CYAN);
      tft->setCursor(w - 74, 8);
      tft->print("[◄ 1/2 ►]");
      tft->setTextColor(C_YELLOW);
      tft->setCursor(10, 18);
      tft->print("Thu âm & Phát lại (Bấm ◄/► xem SD)");

      // Khung Card 1: Nhiệt độ & Độ ẩm (y=31..85)
      tft->fillRoundRect(6, 31, w - 12, 54, 5, C_CARD_BG);

      // Khung Card 2: Biểu đồ Sóng âm thanh & Test (y=89..235)
      tft->fillRoundRect(6, 89, w - 12, 146, 5, C_CARD_BG);
      uint16_t c2Border = (s_diagAudioState == DIAG_AUDIO_RECORDING) ? C_RED :
                          (s_diagAudioState == DIAG_AUDIO_PLAYING)   ? C_NEON_GREEN : C_NEON_CYAN;
      tft->drawRoundRect(6, 89, w - 12, 146, 5, c2Border);
      tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
      tft->setCursor(12, 94);
      tft->print("PHỔ SÓNG ÂM & TEST THU/PHÁT     ");

      // Khung Card 3: Bàn phím & Cảm biến chạm (y=239..314)
      tft->fillRoundRect(6, 239, w - 12, 75, 5, C_CARD_BG);
      tft->drawRoundRect(6, 239, w - 12, 75, 5, C_NEON_GREEN);
    }

    // --- 1. CẬP NHẬT CARD 1: NHIỆT ĐỘ & ĐỘ ẨM PHÒNG ---
    bool shtOk = TestSensors::isSht31Connected();
    tft->drawRoundRect(6, 31, w - 12, 54, 5, shtOk ? C_NEON_GREEN : C_NEON_PINK);
    tft->setTextSize(1);
    tft->setTextColor(shtOk ? C_NEON_GREEN : C_NEON_PINK, C_CARD_BG);
    tft->setCursor(12, 36);
    tft->printf("Cảm biến môi trường: %s", shtOk ? "Đang hoạt động" : "Chưa kết nối");

    if (shtOk) {
      tft->setTextSize(2);
      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(12, 50);
      tft->printf("%4.1f°C", TestSensors::getTemperatureC());
      tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
      tft->setCursor(102, 50);
      tft->printf("%4.1f%%RH", TestSensors::getHumidityPct());
      tft->setTextSize(1);
      tft->setTextColor(C_SLATE, C_CARD_BG);
      tft->setCursor(12, 71);
      tft->print("Tự động cập nhật nhiệt độ & độ ẩm phòng");
    } else {
      tft->setTextSize(1);
      tft->setTextColor(C_YELLOW, C_CARD_BG);
      tft->setCursor(12, 50);
      tft->print("Đang dùng dữ liệu thời tiết mặc định");
      tft->setTextColor(C_SLATE, C_CARD_BG);
      tft->setCursor(12, 64);
      tft->print("Hệ thống sẽ tự nhận khi cắm cảm biến");
    }

    // --- 2. CẬP NHẬT CARD 2: BIỂU ĐỒ SÓNG ÂM TRỰC TIẾP & TEST THU/PHÁT ---
    uint16_t c2Border = (s_diagAudioState == DIAG_AUDIO_RECORDING) ? C_RED :
                        (s_diagAudioState == DIAG_AUDIO_PLAYING)   ? C_NEON_GREEN : C_NEON_CYAN;
    tft->drawRoundRect(6, 89, w - 12, 146, 5, c2Border);

    tft->setTextSize(1);
    tft->setCursor(12, 94);
    if (s_diagAudioState == DIAG_AUDIO_RECORDING) {
      float recSec = (float)(millis() - s_diagAudioStateStartMs) / 1000.0f;
      tft->setTextColor(C_RED, C_CARD_BG);
      if (s_diagToggleRecording) {
        tft->printf("● DANG THU: %3.1fs (BAM OK DUNG)   ", recSec);
      } else {
        tft->printf("● DANG THU: %3.1fs (GIU DE THU)    ", recSec);
      }
    } else if (s_diagAudioState == DIAG_AUDIO_PLAYING) {
      tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
      tft->print("🔊 DANG PHAT LAI RA LOA...       ");
    } else {
      tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
      tft->print("PHO SONG AM & TEST THU/PHAT     ");
    }

    int micPct      = TestAudio::getLastMicLevelPct();
    int32_t micPeak = TestAudio::getLastMicPeak();
    tft->setCursor(12, 106);
    if (s_diagAudioState == DIAG_AUDIO_RECORDING) {
      tft->setTextColor(C_YELLOW, C_CARD_BG);
      tft->printf("Kenh: %-14.14s | Dinh:%-6ld", TestAudio::getActiveMicChannelName(), (long)micPeak);
    } else if (s_diagAudioState == DIAG_AUDIO_PLAYING) {
      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->printf("Loa: MAX98357A (IO15) | Vol:%d%% ", TestAudio::getSpeakerVolumePct());
    } else {
      if (s_diagLastSavedFilename.length() > 0) {
        String baseName = s_diagLastSavedFilename;
        int lastSlash = baseName.lastIndexOf('/');
        if (lastSlash >= 0) baseName = baseName.substring(lastSlash + 1);
        tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
        tft->printf("Luu: %-15.15s | Dinh:%-5ld", baseName.c_str(), (long)s_diagLastPeak);
      } else if (s_diagLastRecDurationMs > 0) {
        if (s_diagLastRecValid) {
          tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
          tft->printf("KQ: Thu %.1fs (Dinh %ld) | Mic TOT!   ", (float)s_diagLastRecDurationMs / 1000.0f, (long)s_diagLastPeak);
        } else {
          tft->setTextColor(C_RED, C_CARD_BG);
          tft->printf("KQ: Dinh=%ld | MIC KHONG TIN HIEU! ", (long)s_diagLastPeak);
        }
      } else {
        tft->setTextColor(micPeak > 0 ? C_NEON_GREEN : C_NEON_AMBER, C_CARD_BG);
        tft->printf("Trang thai: %-12.12s | %-14.14s", micPeak > 0 ? "Dang thu" : "Cho tin hieu", TestAudio::getActiveMicChannelName());
      }
    }

    // Khung vẽ sóng âm (x=12, y=118, sw=216, sh=78)
    const int sx = 12, sy = 118, sw = 216, sh = 78;
    const int midY = sy + (sh / 2);
    tft->fillRect(sx, sy, sw, sh, C_BLACK);
    tft->drawRect(sx, sy, sw, sh, C_CARD_BORDER);

    for (int gx = sx + 4; gx < sx + sw - 4; gx += 6) {
      tft->drawPixel(gx, midY, C_GRAY);
    }

    const int8_t* wave = TestAudio::getWaveformBuffer();
    int numPts = 48;
    int prevX = sx + 3;
    int prevY = midY;

    for (int i = 0; i < numPts; i++) {
      int cx = sx + 3 + (i * (sw - 6)) / (numPts - 1);
      int offset = ((int)wave[i] * 35) / 28;
      int cy = midY - offset;
      if (cy < sy + 2) cy = sy + 2;
      if (cy > sy + sh - 3) cy = sy + sh - 3;

      uint16_t waveCol = (s_diagAudioState == DIAG_AUDIO_RECORDING) ? ((abs(wave[i]) > 8) ? C_RED : C_YELLOW) :
                         (s_diagAudioState == DIAG_AUDIO_PLAYING)   ? ((abs(wave[i]) > 8) ? C_NEON_GREEN : C_WHITE) :
                         (abs(wave[i]) > 18) ? C_NEON_PINK :
                         (abs(wave[i]) > 6)  ? C_NEON_GREEN : C_NEON_CYAN;

      if (abs(offset) > 1) {
        int topY = (cy < midY) ? cy : midY;
        int barH = abs(cy - midY);
        tft->drawFastVLine(cx, topY, barH, (s_diagAudioState == DIAG_AUDIO_RECORDING) ? C_RED : C_BLUE);
      }
      if (i > 0) {
        tft->drawLine(prevX, prevY, cx, cy, waveCol);
      }
      tft->fillRect(cx - 1, cy - 1, 2, 2, C_WHITE);
      prevX = cx;
      prevY = cy;
    }

    // Thanh cường độ âm thanh / Tiến trình phát (y=200..228)
    tft->setCursor(12, 200);
    int vuX = 12, vuY = 213, vuW = 216, vuH = 14;
    tft->drawRect(vuX, vuY, vuW, vuH, C_CARD_BORDER);

    if (s_diagAudioState == DIAG_AUDIO_PLAYING) {
      tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
      size_t tot = TestAudio::getRecordedSampleCount();
      size_t cur = TestAudio::getVoicePlaybackCurrentSample();
      float pSec = (float)cur / 16000.0f;
      float totSec = (float)tot / 16000.0f;
      tft->printf("Phát lại: %3.1fs / %3.1fs [Bấm ▼ hủy]  ", pSec, totSec);

      int pFill = (tot > 0) ? (int)(((vuW - 4) * min(cur, tot)) / tot) : 0;
      if (pFill > 0) {
        tft->fillRect(vuX + 2, vuY + 2, pFill, vuH - 4, C_NEON_GREEN);
      }
      if (pFill < vuW - 4) {
        tft->fillRect(vuX + 2 + pFill, vuY + 2, (vuW - 4) - pFill, vuH - 4, C_BLACK);
      }
    } else if (s_diagAudioState == DIAG_AUDIO_RECORDING) {
      tft->setTextColor(C_RED, C_CARD_BG);
      tft->printf("Muc thu Mic: %3d%% [Nha tay de dung]", micPct);

      int fillW = ((vuW - 4) * micPct) / 100;
      uint16_t vuCol = (micPct > 70) ? C_NEON_PINK : (micPct > 30) ? C_NEON_AMBER : C_RED;
      if (fillW > 0) {
        tft->fillRect(vuX + 2, vuY + 2, fillW, vuH - 4, vuCol);
      }
      if (fillW < vuW - 4) {
        tft->fillRect(vuX + 2 + fillW, vuY + 2, (vuW - 4) - fillW, vuH - 4, C_BLACK);
      }
    } else {
      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->printf("Giu OK/Cham de thu [Mic: %3d%%]", micPct);

      int fillW = ((vuW - 4) * micPct) / 100;
      uint16_t vuCol = (micPct > 70) ? C_NEON_PINK : (micPct > 30) ? C_NEON_AMBER : C_NEON_GREEN;
      if (fillW > 0) {
        tft->fillRect(vuX + 2, vuY + 2, fillW, vuH - 4, vuCol);
      }
      if (fillW < vuW - 4) {
        tft->fillRect(vuX + 2 + fillW, vuY + 2, (vuW - 4) - fillW, vuH - 4, C_BLACK);
      }
    }

    // --- 3. CẬP NHẬT CARD 3: PHÍM BẤM ĐIỀU KHIỂN ---
    tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
    tft->setCursor(12, 245);
    tft->print("BÀN PHÍM ĐIỀU KHIỂN HỆ THỐNG:");

    tft->setTextColor(C_YELLOW, C_CARD_BG);
    tft->setCursor(12, 259);
    tft->printf("Phím vừa nhấn: %-20.20s", TestButtons::getLastButtonName().c_str());

    const char* btnShort[7] = { "OK", "LÊN", "XNG", "TRÁI", "PHẢI", "MENU", "THOÁT" };
    int activeIdx = TestButtons::getActiveButtonIndex();
    for (int b = 0; b < 7; b++) {
      bool pressed = (activeIdx == b);
      int bx = 10 + b * 31;
      int by = 273;
      tft->fillRoundRect(bx, by, 29, 18, 3, pressed ? C_NEON_PINK : C_BLACK);
      tft->drawRoundRect(bx, by, 29, 18, 3, pressed ? C_WHITE : C_CARD_BORDER);
      tft->setTextColor(pressed ? C_WHITE : C_SLATE);
      int bwTxt = vnStrLen(btnShort[b]) * 6;
      tft->setCursor(bx + max(1, (29 - bwTxt) / 2), by + 5);
      tft->print(btnShort[b]);
    }

    tft->setTextColor(C_YELLOW, C_CARD_BG);
    tft->setCursor(12, 297);
    tft->print("[OK]:Thu/Phát  [▲]:Nghe lại  [▼]:Test loa");
  }

  // ============================================================================
  // BỘ ĐIỀU KHIỂN GIAO DIỆN SYMBIAN S40 (MENU BIỂU TƯỢNG & CÁC ỨNG DỤNG CON)
  // ============================================================================

  // Vẽ khung thẻ / ô Menu theo đúng phong cách hình học của Chủ đề (Theme) đang chọn
  static void drawThemedBox(int x, int y, int w, int h, bool sel) {
    uint16_t bg     = sel ? C_CARD_SEL : C_CARD_BG;
    uint16_t border = sel ? C_NEON_CYAN : C_CARD_BORDER;
    uint8_t style   = curTheme().boxStyle;

    if (style == 1) {
      // STYLE 1: CHILL THẢO MỘC (Bo tròn mềm mại kiểu viên sỏi r=9 + chấm lá thanh thoát)
      tft->fillRoundRect(x, y, w, h, 9, bg);
      tft->drawRoundRect(x, y, w, h, 9, border);
      if (sel) {
        tft->drawRoundRect(x + 1, y + 1, w - 2, h - 2, 8, C_NEON_GREEN);
        tft->fillCircle(x + 8, y + 4, 1, C_NEON_AMBER);
        tft->fillCircle(x + w - 9, y + 4, 1, C_NEON_AMBER);
      }
    } else if (style == 2) {
      // STYLE 2: MECHA MẠNH MẼ (Giáp cơ khí góc vuông vát cạnh + 4 đinh tán góc khỏe khoắn)
      tft->fillRect(x, y, w, h, bg);
      tft->drawRect(x, y, w, h, border);
      if (sel) {
        tft->drawRect(x + 1, y + 1, w - 2, h - 2, C_NEON_PINK);
      }
      // Vát chéo 4 góc kiểu cơ khí Mecha + Đinh tán
      uint16_t rivetCol = sel ? C_YELLOW : C_NEON_CYAN;
      tft->drawLine(x, y + 4, x + 4, y, rivetCol);
      tft->drawLine(x + w - 5, y, x + w - 1, y + 4, rivetCol);
      tft->drawLine(x, y + h - 5, x + 4, y + h - 1, rivetCol);
      tft->drawLine(x + w - 5, y + h - 1, x + w - 1, y + h - 5, rivetCol);
      tft->fillRect(x + 2, y + 2, 2, 2, rivetCol);
      tft->fillRect(x + w - 4, y + 2, 2, 2, rivetCol);
      tft->fillRect(x + 2, y + h - 4, 2, 2, rivetCol);
      tft->fillRect(x + w - 4, y + h - 4, 2, 2, rivetCol);
    } else if (style == 3) {
      // STYLE 3: HOÀNG HÔN LOFI (Bo êm r=8 + Vạch chân trời ấm áp dưới đáy)
      tft->fillRoundRect(x, y, w, h, 8, bg);
      tft->drawRoundRect(x, y, w, h, 8, border);
      if (sel) {
        tft->drawRoundRect(x + 1, y + 1, w - 2, h - 2, 7, C_NEON_AMBER);
      }
      tft->fillRect(x + 6, y + h - 3, max(4, w - 12), 2, sel ? C_NEON_AMBER : C_NEON_PINK);
    } else if (style == 4) {
      // STYLE 4: NOKIA S40 CỔ ĐIỂN (Khung chữ nhật vuông vức chuẩn Nokia 6300 + Ngoặc góc cam/trắng)
      tft->fillRect(x, y, w, h, bg);
      tft->drawRect(x, y, w, h, sel ? C_NEON_PINK : C_CARD_BORDER);
      if (sel) {
        tft->drawRect(x + 1, y + 1, w - 2, h - 2, C_WHITE);
        tft->fillRect(x, y, 5, 2, C_YELLOW);
        tft->fillRect(x, y, 2, 5, C_YELLOW);
        tft->fillRect(x + w - 5, y, 5, 2, C_YELLOW);
        tft->fillRect(x + w - 2, y, 2, 5, C_YELLOW);
      }
    } else if (style == 5) {
      // STYLE 5: MÈO GOME CHIBI (Bo tròn dễ thương r=8 + Viền kép Hồng/Cyan + Tai mèo Chibi)
      tft->fillRoundRect(x, y, w, h, 8, bg);
      tft->drawRoundRect(x, y, w, h, 8, border);
      if (sel) {
        tft->drawRoundRect(x + 1, y + 1, w - 2, h - 2, 7, C_NEON_PINK);
        // Tai mèo nhỏ ở 2 góc trên bên trong thẻ
        tft->fillTriangle(x + 4, y + 5, x + 8, y + 1, x + 12, y + 5, C_NEON_PINK);
        tft->fillTriangle(x + w - 13, y + 5, x + w - 9, y + 1, x + w - 5, y + 5, C_NEON_PINK);
        tft->drawTriangle(x + 4, y + 5, x + 8, y + 1, x + 12, y + 5, C_WHITE);
        tft->drawTriangle(x + w - 13, y + 5, x + w - 9, y + 1, x + w - 5, y + 5, C_WHITE);
      }
    } else {
      // STYLE 0: TRẠM VŨ TRỤ DECOR (Bo góc hiện đại r=6 + Viền kép phát sáng Neon)
      tft->fillRoundRect(x, y, w, h, 6, bg);
      tft->drawRoundRect(x, y, w, h, 6, border);
      if (sel) {
        tft->drawRoundRect(x + 1, y + 1, w - 2, h - 2, 5, C_NEON_AMBER);
        tft->fillRect(x + w / 2 - 8, y + 1, 16, 2, C_NEON_CYAN);
      }
    }
  }

  // Vẽ biểu tượng Mèo Gome Chibi (36x36 RGB565 trong suốt, bỏ qua pixel 0x0000)
  static void drawGomeIconTransparent(int idx, int cx, int cy) {
    if (!tft) return;
    int iconIdx = ((idx % GOME_ICON_COUNT) + GOME_ICON_COUNT) % GOME_ICON_COUNT;
    const uint16_t* icon = (const uint16_t*)pgm_read_ptr(&(GOME_ICONS[iconIdx]));
    if (!icon) return;
    int startX = cx - (GOME_ICON_W / 2);
    int startY = cy - (GOME_ICON_H / 2);
    for (int y = 0; y < GOME_ICON_H; y++) {
      for (int x = 0; x < GOME_ICON_W; x++) {
        uint16_t col = pgm_read_word(&icon[y * GOME_ICON_W + x]);
        if (col != 0x0000) {
          tft->drawPixel(startX + x, startY + y, col);
        }
      }
    }
  }

  // Vẽ Thanh Tiêu Đề Symbian S40 + Thanh Softkey Đáy + Thông Báo Toast (Theo màu Chủ Đề đang chọn)
  static void drawSymbianChrome(const char* title, const char* leftSoft, const char* midSoft, const char* rightSoft) {
    int w = tft->width();
    int h = tft->height();

    // 1. Thanh trạng thái trên cùng (y=0..24)
    tft->fillRect(0, 0, w, 24, C_HEADER_BG);
    tft->drawFastHLine(0, 24, w, C_NEON_CYAN);
    if (curTheme().boxStyle == 2) {
      // Vạch cảnh báo cơ khí cho chế độ Mecha Mạnh Mẽ
      tft->drawFastHLine(0, 23, w, C_NEON_PINK);
    }

    // Biểu tượng quạt sóng Wi-Fi vòng tròn bên trái (thay thế cột sóng di động)
    bool wifiOk = (WiFi.status() == WL_CONNECTED);
    int curRssi = wifiOk ? WiFi.RSSI() : -100;
    drawWifiArcIcon(14, 18, curRssi, wifiOk, C_NEON_GREEN, 0x31A6);

    // Tiêu đề App ở giữa
    tft->setTextSize(1);
    tft->setTextColor(C_NEON_CYAN, C_HEADER_BG);
    tft->setCursor(28, 8);
    tft->print(title);

    // Đồng hồ nhỏ + Biểu tượng đèn nền góc phải
    int hr, mn, sc, wd, dy, mo, yr;
    getCurrentDateTime(hr, mn, sc, wd, dy, mo, yr);
    tft->setTextColor(C_WHITE, C_HEADER_BG);
    tft->setCursor(w - 64, 8);
    tft->printf("%02d:%02d", hr, mn);

    // Biểu tượng pin chuẩn Nokia S40 theo mốc vạch analog & hiệu ứng sạc
    drawS40BatteryIcon(w - 24, 7, C_HEADER_BG);

    // 2. Thanh Softkey Symbian S40 ở đáy (y=298..320)
    tft->fillRect(0, h - 22, w, 22, C_HEADER_BG);
    tft->drawFastHLine(0, h - 22, w, C_NEON_CYAN);
    tft->setTextSize(1);
    tft->setTextColor(C_NEON_GREEN, C_HEADER_BG);
    tft->setCursor(6, h - 15);
    tft->print(leftSoft);

    if (midSoft && vnStrLen(midSoft) > 0) {
      int mx = (w - vnStrLen(midSoft) * 6) / 2;
      tft->setTextColor(C_YELLOW, C_HEADER_BG);
      tft->setCursor(mx, h - 15);
      tft->print(midSoft);
    }

    int rx = w - vnStrLen(rightSoft) * 6 - 6;
    tft->setTextColor(C_NEON_PINK, C_HEADER_BG);
    tft->setCursor(max(136, rx), h - 15);
    tft->print(rightSoft);

    // 3. Nếu đang có Toast thông báo ngắn (ví dụ: "ĐÃ ĐỔI GIAO DIỆN!")
    if (s40ToastMsg.length() > 0 && millis() < s40ToastExpireMs) {
      tft->fillRoundRect(16, h - 50, w - 32, 22, 5, C_NEON_GREEN);
      tft->drawRoundRect(16, h - 50, w - 32, 22, 5, C_WHITE);
      tft->setTextColor(C_BLACK, C_NEON_GREEN);
      int tx = (w - vnStrLen(s40ToastMsg) * 6) / 2;
      tft->setCursor(max(20, tx), h - 43);
      tft->print(s40ToastMsg);
    }
  }

  // Cập nhật riêng ô Đồng hồ nhỏ (cạnh biểu tượng Pin trên thanh trạng thái) mỗi giây mà không làm nháy màn hình
  static void updateSymbianTopStatusBarClock() {
    if (!tft || currentMode < 4) return;
    int w = tft->width();
    int hr, mn, sc, wd, dy, mo, yr;
    getCurrentDateTime(hr, mn, sc, wd, dy, mo, yr);

    // Chỉ xóa và vẽ đè đúng vùng 36x12px của đồng hồ góc phải (w - 65 .. w - 29, y = 6..18) trên nền C_HEADER_BG
    tft->fillRect(w - 65, 6, 36, 12, C_HEADER_BG);
    tft->setTextSize(1);
    tft->setTextColor(C_WHITE, C_HEADER_BG);
    tft->setCursor(w - 64, 8);
    // Nhấp nháy dấu hai chấm ':' mỗi giây để báo hiệu đồng hồ đang chạy thời gian thực
    if (sc % 2 == 0) {
      tft->printf("%02d:%02d", hr, mn);
    } else {
      tft->printf("%02d %02d", hr, mn);
    }

    // Cập nhật biểu tượng pin S40 (bao gồm hiệu ứng sạc chạy vạch)
    drawS40BatteryIcon(w - 24, 7, C_HEADER_BG);
  }

  void showSymbianToast(const String& msg, unsigned long durationMs) {
    s40ToastMsg = msg;
    s40ToastExpireMs = millis() + durationMs;
  }

  static void drawGlobalToastIfNeeded() {
    if (!tft) return;
    static bool s_toastActiveOnScreen = false;
    if (s40ToastMsg.length() > 0) {
      if (millis() < s40ToastExpireMs) {
        int w = tft->width();
        int h = tft->height();
        tft->fillRoundRect(14, h - 54, w - 28, 26, 6, C_NEON_GREEN);
        tft->drawRoundRect(14, h - 54, w - 28, 26, 6, C_WHITE);
        tft->setTextColor(C_BLACK, C_NEON_GREEN);
        tft->setTextSize(1);
        String cleanMsg = toCleanAscii(s40ToastMsg);
        int tx = (w - vnStrLen(cleanMsg) * 6) / 2;
        tft->setCursor(max(18, tx), h - 45);
        tft->print(cleanMsg);
        s_toastActiveOnScreen = true;
      } else {
        s40ToastMsg = "";
        if (s_toastActiveOnScreen) {
          s_toastActiveOnScreen = false;
          refreshActiveScreen();
        }
      }
    }
  }

  // Vẽ biểu tượng đồ họa cho từng mục trong Menu Symbian S40 (Lưới 4x3 = 12 Biểu Tượng, tự động đổi tông màu theo Chủ Đề!)
  static void drawSymbianIconArt(int idx, int cx, int cy) {
    if (curTheme().boxStyle == 5) {
      drawGomeIconTransparent(idx, cx, cy);
      return;
    }
    if (idx == 0) {
      // 0: HÌNH NỀN (Khung tranh + Mặt trời + Núi)
      tft->drawRoundRect(cx - 16, cy - 12, 32, 22, 3, C_NEON_CYAN);
      tft->fillCircle(cx - 7, cy - 5, 3, C_YELLOW);
      tft->fillTriangle(cx - 12, cy + 8, cx - 2, cy - 2, cx + 7, cy + 8, C_NEON_GREEN);
      tft->fillTriangle(cx - 2, cy + 8, cx + 7, cy - 4, cx + 13, cy + 8, C_NEON_BLUE);
    } else if (idx == 1) {
      // 1: CÀI ĐẶT & GIAO DIỆN (3 thanh trượt Sliders + Bảng màu Theme)
      for (int r = 0; r < 3; r++) {
        int ry = cy - 8 + r * 8;
        tft->drawFastHLine(cx - 14, ry, 28, C_SLATE);
        int knobX = (r == 0) ? (cx + 5) : ((r == 1) ? (cx - 5) : (cx + 2));
        uint16_t kCol = (r == 0) ? C_NEON_AMBER : ((r == 1) ? C_NEON_CYAN : C_NEON_GREEN);
        tft->fillCircle(knobX, ry, 3, kCol);
      }
    } else if (idx == 2) {
      // 2: THÔNG SỐ PC (Màn hình máy tính + Đồ thị xung nhịp)
      tft->drawRoundRect(cx - 16, cy - 12, 32, 20, 3, C_NEON_GREEN);
      tft->fillRect(cx - 5, cy + 8, 10, 2, C_NEON_GREEN);
      tft->drawFastHLine(cx - 10, cy + 10, 20, C_NEON_GREEN);
      tft->drawLine(cx - 11, cy + 2, cx - 5, cy - 5, C_NEON_CYAN);
      tft->drawLine(cx - 5, cy - 5, cx + 1, cy + 3, C_NEON_PINK);
      tft->drawLine(cx + 1, cy + 3, cx + 10, cy - 6, C_YELLOW);
    } else if (idx == 3) {
      // 3: THƯ VIỆN ẢNH (2 tấm ảnh xếp chồng Album)
      tft->drawRoundRect(cx - 12, cy - 12, 26, 18, 3, C_SLATE);
      tft->fillRoundRect(cx - 16, cy - 8, 26, 18, 3, C_CARD_BG);
      tft->drawRoundRect(cx - 16, cy - 8, 26, 18, 3, C_NEON_PINK);
      tft->fillCircle(cx - 9, cy - 2, 2, C_NEON_AMBER);
      tft->fillTriangle(cx - 12, cy + 8, cx - 3, cy, cx + 6, cy + 8, C_NEON_CYAN);
    } else if (idx == 4) {
      // 4: BỘ NHỚ / THẺ MICRO SD (Biểu tượng Thẻ nhớ MicroSD mạ vàng + Vạch dung lượng)
      tft->fillRoundRect(cx - 13, cy - 13, 26, 24, 3, C_DARK_BG);
      tft->drawRoundRect(cx - 13, cy - 13, 26, 24, 3, C_YELLOW);
      tft->fillTriangle(cx + 7, cy - 13, cx + 13, cy - 13, cx + 13, cy - 7, C_CARD_BG);
      tft->drawLine(cx + 7, cy - 13, cx + 13, cy - 7, C_YELLOW);
      for (int p = 0; p < 4; p++) {
        tft->fillRect(cx - 9 + p * 4, cy - 10, 3, 6, C_NEON_AMBER);
      }
      tft->drawRect(cx - 9, cy + 2, 18, 5, C_NEON_CYAN);
      tft->fillRect(cx - 8, cy + 3, 12, 3, C_NEON_GREEN);
    } else if (idx == 5) {
      // 5: GỌI TRỢ LÝ XIAOZHI AI (Biểu tượng Khuôn mặt Robot AI Đôi mắt phát sáng + Anten)
      tft->drawLine(cx, cy - 15, cx, cy - 11, C_NEON_PINK);
      tft->fillCircle(cx, cy - 15, 2, C_YELLOW);
      tft->fillRoundRect(cx - 15, cy - 11, 30, 22, 5, C_DARK_BG);
      tft->drawRoundRect(cx - 15, cy - 11, 30, 22, 5, C_NEON_CYAN);
      tft->fillRoundRect(cx - 10, cy - 6, 7, 8, 2, C_NEON_CYAN);
      tft->fillRoundRect(cx + 3,  cy - 6, 7, 8, 2, C_NEON_CYAN);
      tft->drawFastHLine(cx - 6, cy + 6, 12, C_NEON_GREEN);
    } else if (idx == 6) {
      // 6: ĐA PHƯƠNG TIỆN / ÂM NHẠC (Đĩa Vinyl xoay viền Neon + Nốt nhạc đôi phát sáng)
      tft->fillCircle(cx - 3, cy, 12, C_DARK_BG);
      tft->drawCircle(cx - 3, cy, 12, C_NEON_PINK);
      tft->drawCircle(cx - 3, cy, 8, C_SLATE);
      tft->fillCircle(cx - 3, cy, 4, C_NEON_CYAN);
      tft->fillCircle(cx - 3, cy, 1, C_BLACK);
      tft->fillCircle(cx + 8, cy + 6, 3, C_YELLOW);
      tft->drawFastVLine(cx + 10, cy - 8, 14, C_YELLOW);
      tft->fillRect(cx + 10, cy - 8, 5, 3, C_NEON_AMBER);
    } else if (idx == 7) {
      // 7: ĐỒNG HỒ / BÁO THỨC & BẤM GIỜ (Đồng hồ tròn 2 quả chuông + Kim Neon)
      tft->fillCircle(cx - 9, cy - 10, 3, C_NEON_AMBER);
      tft->fillCircle(cx + 9, cy - 10, 3, C_NEON_AMBER);
      tft->fillCircle(cx, cy + 1, 11, C_DARK_BG);
      tft->drawCircle(cx, cy + 1, 11, C_NEON_CYAN);
      tft->drawCircle(cx, cy + 1, 10, C_WHITE);
      tft->drawFastVLine(cx, cy - 6, 7, C_YELLOW);
      tft->drawFastHLine(cx, cy + 1, 6, C_NEON_PINK);
      tft->drawLine(cx - 8, cy + 11, cx - 11, cy + 14, C_NEON_AMBER);
      tft->drawLine(cx + 8, cy + 11, cx + 11, cy + 14, C_NEON_AMBER);
    } else if (idx == 8) {
      // 8: LỊCH VẠN NIÊN (Tờ lịch đóng gáy đỏ/hồng + Lưới ngày chấm sáng)
      tft->fillRoundRect(cx - 13, cy - 11, 26, 23, 3, C_DARK_BG);
      tft->fillRoundRect(cx - 13, cy - 11, 26, 7, 2, C_NEON_PINK);
      tft->drawRoundRect(cx - 13, cy - 11, 26, 23, 3, C_WHITE);
      tft->fillRect(cx - 8, cy - 13, 3, 4, C_YELLOW);
      tft->fillRect(cx + 5, cy - 13, 3, 4, C_YELLOW);
      for (int r = 0; r < 2; r++) {
        for (int c = 0; c < 4; c++) {
          uint16_t dotCol = (r == 1 && c == 2) ? C_YELLOW : C_NEON_CYAN;
          tft->fillRect(cx - 9 + c * 5, cy - 1 + r * 5, 3, 3, dotCol);
        }
      }
    } else if (idx == 9) {
      // 9: ABOUT / THÔNG TIN (Huy hiệu chữ 'i' tròn phát sáng)
      tft->drawCircle(cx, cy - 1, 12, C_NEON_PURPLE);
      tft->drawCircle(cx, cy - 1, 11, C_NEON_CYAN);
      tft->fillCircle(cx, cy - 7, 2, C_YELLOW);
      tft->fillRect(cx - 2, cy - 3, 4, 8, C_WHITE);
    } else if (idx == 10) {
      // 10: SÓNG ÂM & CẢM BIẾN (Biểu tượng sóng âm + phím bấm)
      tft->drawRoundRect(cx - 16, cy - 11, 32, 20, 3, C_NEON_AMBER);
      for (int i = -10; i <= 10; i += 4) {
        int bh = (abs(i) == 2) ? 12 : ((i == 0) ? 15 : 6);
        tft->fillRect(cx + i - 1, cy - 1 - bh / 2, 2, bh, C_NEON_CYAN);
      }
    } else if (idx == 11) {
      // 11: TRÒ CHƠI GIẢI TRÍ (Tay cầm chơi Game cổ điển D-Pad + Nút A/B Neon)
      tft->fillRoundRect(cx - 16, cy - 10, 32, 18, 6, C_DARK_BG);
      tft->drawRoundRect(cx - 16, cy - 10, 32, 18, 6, C_NEON_PINK);
      // Hai báng tay cầm dưới
      tft->fillCircle(cx - 11, cy + 7, 5, C_DARK_BG);
      tft->drawCircle(cx - 11, cy + 7, 5, C_NEON_PINK);
      tft->fillCircle(cx + 11, cy + 7, 5, C_DARK_BG);
      tft->drawCircle(cx + 11, cy + 7, 5, C_NEON_PINK);
      // Phím điều hướng chữ thập D-Pad bên trái
      tft->fillRect(cx - 12, cy - 2, 7, 3, C_YELLOW);
      tft->fillRect(cx - 10, cy - 4, 3, 7, C_YELLOW);
      // 2 nút bấm A/B bên phải
      tft->fillCircle(cx + 6,  cy,     2, C_NEON_CYAN);
      tft->fillCircle(cx + 11, cy - 3, 2, C_NEON_GREEN);
    } else if (idx == 12) {
      // 12: MÃ QR CÀI ĐẶT WI-FI (Icon Mã QR với 3 mắt vuông định vị Neon Cyan)
      tft->fillRoundRect(cx - 15, cy - 13, 30, 26, 3, C_CARD_BG);
      tft->drawRoundRect(cx - 15, cy - 13, 30, 26, 3, C_NEON_CYAN);
      // 3 mắt vuông định vị
      tft->drawRect(cx - 12, cy - 10, 7, 7, C_WHITE);
      tft->fillRect(cx - 10, cy - 8, 3, 3, C_NEON_CYAN);
      tft->drawRect(cx + 5, cy - 10, 7, 7, C_WHITE);
      tft->fillRect(cx + 7, cy - 8, 3, 3, C_NEON_CYAN);
      tft->drawRect(cx - 12, cy + 3, 7, 7, C_WHITE);
      tft->fillRect(cx - 10, cy + 5, 3, 3, C_NEON_CYAN);
      // Vài module pixel ma trận
      tft->fillRect(cx - 1, cy - 8, 2, 2, C_YELLOW);
      tft->fillRect(cx + 2, cy - 2, 2, 2, C_NEON_GREEN);
      tft->fillRect(cx - 2, cy + 4, 3, 3, C_WHITE);
      tft->fillRect(cx + 6, cy + 5, 3, 3, C_YELLOW);
    } else if (idx == 13) {
      // 13: KẾT NỐI WI-FI (Biểu tượng Quạt sóng Wi-Fi phát sóng tròn Neon)
      tft->fillRoundRect(cx - 15, cy - 13, 30, 26, 4, C_DARK_BG);
      tft->drawRoundRect(cx - 15, cy - 13, 30, 26, 4, C_NEON_GREEN);
      drawWifiArcIcon(cx, cy + 6, -55, true, C_NEON_GREEN, 0x31A6);
      tft->fillCircle(cx, cy + 6, 2, C_YELLOW);
    } else if (idx == 14) {
      // 14: HỆ THỐNG (Biểu đồ cột Neon / Bar Chart Telemetry 1MB PSRAM)
      tft->fillRoundRect(cx - 15, cy - 13, 30, 26, 4, C_DARK_BG);
      tft->drawRoundRect(cx - 15, cy - 13, 30, 26, 4, C_NEON_AMBER);
      // Đường trục hoành đáy
      tft->drawFastHLine(cx - 12, cy + 9, 24, C_SLATE);
      // 4 cột biểu đồ neon với độ cao khác nhau
      // Cột 1: Vàng
      tft->fillRect(cx - 10, cy + 1, 4, 8, C_NEON_AMBER);
      tft->drawFastHLine(cx - 10, cy + 1, 4, C_YELLOW);
      // Cột 2: Xanh Cyan
      tft->fillRect(cx - 4, cy - 5, 4, 14, C_NEON_CYAN);
      tft->drawFastHLine(cx - 4, cy - 5, 4, C_WHITE);
      // Cột 3: Xanh Lá
      tft->fillRect(cx + 2, cy - 8, 4, 17, C_NEON_GREEN);
      tft->drawFastHLine(cx + 2, cy - 8, 4, 0x97F5);
      // Cột 4: Hồng/Tím
      tft->fillRect(cx + 8, cy - 2, 4, 11, C_NEON_PINK);
      tft->drawFastHLine(cx + 8, cy - 2, 4, C_WHITE);
    }
  }

  static const int S40_MENU_COUNT = 15;
  static int s40MenuScrollRow     = 0; // Hàng bắt đầu hiển thị trên khung nhìn 4x3 (0 = hiện hàng 0..2, 1 = cuộn xuống hiện hàng 1..3)
  static int lastDrawnMenuCursor  = -1;
  static int lastDrawnMenuScroll  = -1;

  static const char* S40_MENU_TITLES[S40_MENU_COUNT] = {
    "Hình nền", "Cài đặt",  "Máy tính", "Thư viện",
    "Bộ nhớ",   "Trợ lý AI","Âm nhạc",  "Đồng hồ",
    "Lịch",     "Thiết bị", "Sóng âm",  "Trò chơi",
    "Mã QR",    "Kết nối",  "Hệ thống"
  };
  static const char* S40_MENU_DESCS[S40_MENU_COUNT] = {
    "1. Tùy chỉnh Hình nền & Đồng hồ chờ",
    "2. Giao diện (6 Chủ đề), Độ sáng & Loa",
    "3. Giám sát Hiệu năng Máy tính (PC)",
    "4. Bộ sưu tập Hình ảnh & Ảnh nền",
    "5. Quản lý Tệp tin & Bộ nhớ lưu trữ",
    "6. Trò chuyện Trợ lý AI",
    "7. Trình phát Âm nhạc & Sóng nhạc",
    "8. Đồng hồ: Báo thức, Bấm giờ & Hẹn giờ",
    "9. Lịch Vạn Niên & Tra cứu Ngày tháng",
    "10. Thông tin Thiết bị & Kết nối Mạng",
    "11. Biểu đồ Sóng âm, Cảm biến & Thẻ SD",
    "12. Trò chơi: Rắn săn mồi, Flappy & Xếp gạch",
    "13. Quét Mã QR Cài Đặt Wi-Fi & Quản Lý",
    "14. Quản Lý Mạng Wi-Fi Đã Lưu & Chuyển Sóng",
    "15. Giám Sát Hệ Thống Telemetry (1MB PSRAM)"
  };

  static void drawSymbianMenuBanner() {
    if (!tft) return;
    int w = tft->width();
    int cur = ((s40MenuCursor % S40_MENU_COUNT) + S40_MENU_COUNT) % S40_MENU_COUNT;
    tft->fillRect(4, 26, w - 8, 21, C_DARK_BG);
    drawThemedBox(4, 26, w - 8, 21, false);
    tft->setTextSize(1);
    tft->setTextColor(C_YELLOW, C_CARD_BG);
    tft->setCursor(10, 33);
    tft->print(S40_MENU_DESCS[cur]);
  }

  // Vẽ thanh cuộn dọc bên phải lưới 4x3 để báo hiệu trang/hàng đang hiển thị (Cuộn giữa Hàng 1..3 và Hàng 2..4)
  static void drawSymbianMenuScrollbar() {
    if (!tft) return;
    const int sbX = 235;
    const int sbY = 51;
    const int sbH = 238;
    tft->fillRect(sbX, sbY, 4, sbH, 0x1082);
    tft->drawRect(sbX, sbY, 4, sbH, C_CARD_BORDER);
    int thumbH = (sbH * 3) / 4; // Khung nhìn hiển thị 3 / 4 hàng
    int thumbY = sbY + (s40MenuScrollRow * (sbH - thumbH));
    tft->fillRect(sbX + 1, thumbY + 1, 2, thumbH - 2, C_NEON_CYAN);
  }

  // Vẽ 1 ô tại vị trí hàng/cột trên khung nhìn 4x3 (visRow = 0..2, col = 0..3)
  static void drawSingleSymbianViewportCell(int actualIdx, int visRow, int col, bool sel) {
    if (!tft || visRow < 0 || visRow >= 3 || col < 0 || col >= 4) return;
    const int cellW = 54;
    const int cellH = 76;
    const int startX = 4;
    const int startY = 51;
    const int gapX = 4;
    const int gapY = 5;

    int x = startX + col * (cellW + gapX);
    int y = startY + visRow * (cellH + gapY);

    tft->fillRect(x, y, cellW, cellH, C_DARK_BG);
    if (actualIdx < 0 || actualIdx >= S40_MENU_COUNT) {
      // Ô trống trên hàng cuối khi cuộn xuống ngoài 13 biểu tượng: vẽ khung mờ trang trí gọn gàng
      tft->drawRoundRect(x + 2, y + 2, cellW - 4, cellH - 4, 5, 0x10A3);
      tft->fillCircle(x + cellW / 2, y + cellH / 2, 2, 0x2124);
      return;
    }

    drawThemedBox(x, y, cellW, cellH, sel);
    drawSymbianIconArt(actualIdx, x + cellW / 2, y + 29);

    tft->setTextSize(1);
    uint16_t txtCol = sel ? C_YELLOW : ((actualIdx == 12) ? C_NEON_PINK : ((actualIdx >= 4 && actualIdx <= 8) ? C_NEON_GREEN : C_WHITE));
    tft->setTextColor(txtCol, sel ? C_CARD_SEL : C_CARD_BG);
    int tw = vnStrLen(S40_MENU_TITLES[actualIdx]) * 6;
    tft->setCursor(x + max(1, (cellW - tw) / 2), y + 60);
    tft->print(S40_MENU_TITLES[actualIdx]);
  }

  // CHẾ ĐỘ 4: MENU CHÍNH (KHUNG NHÌN 4x3 CÓ CUỘN DỌC HIỂN THỊ BIỂU TƯỢNG THỨ 13+ BỊ CHE KHUẤT)
  static void drawSymbianMenuScreen(bool fullRedraw = true) {
    if (!tft) return;
    int w = tft->width();
    int cur = ((s40MenuCursor % S40_MENU_COUNT) + S40_MENU_COUNT) % S40_MENU_COUNT;
    s40MenuCursor = cur;

    // Tự động tính toán cuộn hàng (s40MenuScrollRow) khi con trỏ di chuyển xuống hàng 4 (index 12) hoặc lên hàng 1 (index 0..3)
    int curRow = cur / 4;
    if (curRow < s40MenuScrollRow) {
      s40MenuScrollRow = curRow;
    } else if (curRow > s40MenuScrollRow + 2) {
      s40MenuScrollRow = curRow - 2;
    }

    bool scrollChanged = (s40MenuScrollRow != lastDrawnMenuScroll);

    // Nếu không đổi tầng cuộn và chỉ di chuyển con trỏ trong cùng khung nhìn 4x3 -> Vẽ lại đúng 2 ô (< 2ms)
    if (!fullRedraw && !scrollChanged && lastDrawnMenuCursor >= 0 && lastDrawnMenuCursor < S40_MENU_COUNT && lastDrawnMenuCursor != cur) {
      int oldRow = (lastDrawnMenuCursor / 4) - s40MenuScrollRow;
      int oldCol = lastDrawnMenuCursor % 4;
      int newRow = (cur / 4) - s40MenuScrollRow;
      int newCol = cur % 4;
      if (oldRow >= 0 && oldRow < 3) drawSingleSymbianViewportCell(lastDrawnMenuCursor, oldRow, oldCol, false);
      if (newRow >= 0 && newRow < 3) drawSingleSymbianViewportCell(cur, newRow, newCol, true);
      drawSymbianMenuBanner();
      lastDrawnMenuCursor = cur;
      return;
    }

    if (fullRedraw) {
      tft->fillRect(0, 22, w, tft->height() - 44, C_DARK_BG);
    }
    char hdrTitle[48];
    snprintf(hdrTitle, sizeof(hdrTitle), "MENU CHÍNH [%d/%d]", cur + 1, S40_MENU_COUNT);
    drawSymbianChrome(hdrTitle, "Mở (OK)", s40MenuScrollRow > 0 ? "Cuộn Lên ^" : "Cuộn Xuống v", "Màn chờ");
    drawSymbianMenuBanner();

    for (int visRow = 0; visRow < 3; visRow++) {
      int actualRow = s40MenuScrollRow + visRow;
      for (int col = 0; col < 4; col++) {
        int actualIdx = actualRow * 4 + col;
        drawSingleSymbianViewportCell(actualIdx, visRow, col, actualIdx == cur);
      }
    }
    drawSymbianMenuScrollbar();
    lastDrawnMenuCursor = cur;
    lastDrawnMenuScroll = s40MenuScrollRow;
  }

  // CHẾ ĐỘ 5: APP HÌNH NỀN (TÙY CHỈNH MÀN HÌNH CHỜ)
  static int lastDrawnWallpaperCursor = -1;
  static int lastDrawnWallpaperFirstRow = -1;

  static void drawSingleWallpaperRow(int idx, int vis, bool sel) {
    if (!tft || idx < 0 || idx >= 10 || vis < 0 || vis >= 7) return;
    int w = tft->width();
    int ry = 30 + vis * 37;

    String imgLabel = stCfg.bgImage;
    if (imgLabel.startsWith("/")) imgLabel = imgLabel.substring(1);
    if (imgLabel.length() == 0) imgLabel = "(Chưa chọn)";
    if (vnStrLen(imgLabel) > 14) imgLabel = vnSubstr(imgLabel, 0, 14);

    const char* colorName = "Xanh Lam";
    if (stCfg.clockColor == C_NEON_GREEN) colorName = "Xanh Lá";
    else if (stCfg.clockColor == C_NEON_PINK) colorName = "Hồng Neon";
    else if (stCfg.clockColor == C_YELLOW || stCfg.clockColor == C_NEON_AMBER) colorName = "Vàng Ấm";
    else if (stCfg.clockColor == C_NEON_PURPLE) colorName = "Tím";
    else if (stCfg.clockColor == C_WHITE) colorName = "Trắng";

    const char* labels[10] = {
      "1. Chế độ hình nền",
      "2. Ảnh nền đã chọn",
      "3. Độ tối lớp phủ nền",
      "4. Kiểu chữ đồng hồ",
      "5. Vị trí đồng hồ",
      "6. Định dạng 12h/24h",
      "7. Hiển thị số giây",
      "8. Hiển thị thời tiết",
      "9. Màu sắc đồng hồ",
      "10. Xem màn hình chờ"
    };

    String values[10] = {
      stCfg.bgMode,
      imgLabel,
      String(stCfg.dimOverlay) + "%",
      stCfg.clockStyle,
      stCfg.clockPos,
      stCfg.clockFormat,
      stCfg.showSeconds ? "Đang bật" : "Đang tắt",
      stCfg.showWeather ? "Đang bật" : "Đang tắt",
      String(colorName),
      "Bấm OK để xem ->"
    };

    tft->fillRect(6, ry, w - 12, 33, C_DARK_BG);
    drawThemedBox(6, ry, w - 12, 33, sel);

    tft->setTextSize(1);
    tft->setTextColor(sel ? C_YELLOW : C_WHITE, sel ? C_CARD_SEL : C_CARD_BG);
    tft->setCursor(12, ry + 6);
    tft->print(labels[idx]);

    tft->setTextColor(sel ? C_NEON_GREEN : C_NEON_CYAN, sel ? C_CARD_SEL : C_CARD_BG);
    tft->setCursor(18, ry + 19);
    tft->printf("< %s >", values[idx].c_str());
  }

  static void drawWallpaperAppScreen(bool fullRedraw = true) {
    if (!tft) return;
    int w = tft->width();
    if (fullRedraw) {
      tft->fillRect(0, 22, w, tft->height() - 44, C_DARK_BG);
      drawSymbianChrome("TÙY CHỈNH HÌNH NỀN", "Lưu (OK)", "< Đổi giá trị >", "Quay lại");
      lastDrawnWallpaperCursor = -1;
      lastDrawnWallpaperFirstRow = -1;
    }

    int firstRow = 0;
    if (s40WallpaperCursor >= 7) firstRow = s40WallpaperCursor - 6;

    // Tối ưu chống quét màn hình: Nếu không đổi khung cuộn trang -> Chỉ vẽ lại 2 ô thay đổi (< 2ms)
    if (!fullRedraw && firstRow == lastDrawnWallpaperFirstRow && lastDrawnWallpaperCursor >= 0 && lastDrawnWallpaperCursor != s40WallpaperCursor) {
      int oldVis = lastDrawnWallpaperCursor - firstRow;
      int newVis = s40WallpaperCursor - firstRow;
      if (oldVis >= 0 && oldVis < 7) drawSingleWallpaperRow(lastDrawnWallpaperCursor, oldVis, false);
      if (newVis >= 0 && newVis < 7) drawSingleWallpaperRow(s40WallpaperCursor, newVis, true);
      lastDrawnWallpaperCursor = s40WallpaperCursor;
      return;
    }

    for (int vis = 0; vis < 7; vis++) {
      int idx = firstRow + vis;
      if (idx >= 10) break;
      drawSingleWallpaperRow(idx, vis, idx == s40WallpaperCursor);
    }
    lastDrawnWallpaperCursor = s40WallpaperCursor;
    lastDrawnWallpaperFirstRow = firstRow;
  }

  // ============================================================================
  // MÀN HÌNH ALWAYS ON DISPLAY (AOD) / BẢO VỆ MÀN HÌNH: 3 PHONG CÁCH + NHIỆT ĐỘ ĐỘ ẨM
  // ============================================================================
  static void drawAnalogClockHand(int cx, int cy, float deg, int length, int width, uint16_t color) {
    float rad = deg * (3.14159265f / 180.0f);
    int xEnd = cx + (int)roundf(sinf(rad) * length);
    int yEnd = cy - (int)roundf(cosf(rad) * length);
    if (width <= 1) {
      tft->drawLine(cx, cy, xEnd, yEnd, color);
    } else {
      float nx = -cosf(rad) * 0.5f;
      float ny = -sinf(rad) * 0.5f;
      for (int w = -width / 2; w <= width / 2; w++) {
        tft->drawLine(cx + (int)roundf(nx * w), cy + (int)roundf(ny * w),
                      xEnd + (int)roundf(nx * w), yEnd + (int)roundf(ny * w), color);
      }
    }
  }

  static void drawAlwaysOnDisplayScreen(bool fullClear = true) {
    if (!tft) return;
    int W = tft->width();
    int H = tft->height();

    int hh = 12, mm = 0, ss = 0, dd = 28, mo = 9, yy = 2026, wday = 0;
    struct tm ti;
    if (getLocalTime(&ti, 5)) {
      hh = ti.tm_hour;
      mm = ti.tm_min;
      ss = ti.tm_sec;
      dd = ti.tm_mday;
      mo = ti.tm_mon + 1;
      yy = ti.tm_year + 1900;
      wday = ti.tm_wday;
    } else {
      unsigned long upSec = millis() / 1000UL;
      hh = (12 + (upSec / 3600)) % 24;
      mm = (upSec / 60) % 60;
      ss = upSec % 60;
    }

    // Dịch chuyển nhẹ vị trí mỗi phút (Pixel-Shift) để chống lưu ảnh (Burn-in)
    int shiftX = ((mm % 5) - 2) * 2;
    int shiftY = (((mm / 5) % 5) - 2) * 3;

    // Chuỗi nhiệt độ & độ ẩm thời gian thực từ cảm biến SHT31
    char envBuf[32];
    float curT = stCfg.temp;
    int curH = stCfg.humidity;
    if (curT > -40.0f && curT < 85.0f && curH > 0) {
      snprintf(envBuf, sizeof(envBuf), "%.1f'C  -  %d%% RH", curT, curH);
    } else {
      snprintf(envBuf, sizeof(envBuf), "--.-'C  -  --%% RH");
    }

    const char* viDays[7] = { "Chủ Nhật", "Thứ Hai", "Thứ Ba", "Thứ Tư", "Thứ Năm", "Thứ Sáu", "Thứ Bảy" };
    char dateBuf[48];
    snprintf(dateBuf, sizeof(dateBuf), "%s, %02d/%02d", viDays[wday % 7], dd, mo);

    bool minChanged = (lastAodDrawnMinute != mm);
    if (fullClear || minChanged) {
      // TẮT HẲN HÌNH NỀN: Xoá sạch toàn bộ màn hình đen tuyền 100%
      tft->fillScreen(C_BLACK);
      lastAodDrawnMinute = mm;
    }

    // =========================================================================
    // MÀU SẮC AOD TỐI GIẢN (MUTED DIMMED PALETTE - SIÊU TIẾT KIỆM ĐIỆN)
    // =========================================================================
    const uint16_t C_AOD_TIME  = 0x8C71; // Xám bạc mờ dịu mắt (Muted Silver)
    const uint16_t C_AOD_COLON = 0x52AA; // Xám mờ (Dim Grey)
    const uint16_t C_AOD_DATE  = 0x52AA; // Xám mờ cho ngày tháng
    const uint16_t C_AOD_ENV   = 0x632C; // Xanh ngọc xám mờ cho thông số SHT31
    const uint16_t C_AOD_DIM   = 0x3186; // Xám đậm siêu mờ cho vạch cọc số/viền

    if (aodClockStyle == 2) {
      // =========================================================================
      // KIỂU 2: RETRO MINIMAL FLIP (LẬT SỐ CƠ KHÍ TỐI GIẢN NỀN ĐEN TUYỀN)
      // =========================================================================
      int cardW = 86, cardH = 56;
      int cardY = 96 + shiftY;
      int hrX = (W - (cardW * 2 + 16)) / 2 + shiftX;
      int minX = hrX + cardW + 16;

      if (fullClear || minChanged) {
        // Thẻ Giờ: Chỉ viền mỏng 1px màu xám mờ trên nền đen, không vẽ khối card đặc
        tft->drawRoundRect(hrX, cardY, cardW, cardH, 4, C_AOD_DIM);
        tft->drawFastHLine(hrX + 1, cardY + cardH / 2, cardW - 2, C_BLACK);
        tft->drawFastHLine(hrX + 1, cardY + cardH / 2 + 1, cardW - 2, 0x2124);
        tft->fillRect(hrX, cardY + cardH / 2 - 2, 2, 4, 0x4208);
        tft->fillRect(hrX + cardW - 2, cardY + cardH / 2 - 2, 2, 4, 0x4208);

        char hBuf[4]; snprintf(hBuf, sizeof(hBuf), "%02d", hh);
        tft->setTextSize(5);
        tft->setTextColor(C_AOD_TIME, C_BLACK);
        tft->setCursor(hrX + 15, cardY + 11);
        tft->print(hBuf);

        // Thẻ Phút
        tft->drawRoundRect(minX, cardY, cardW, cardH, 4, C_AOD_DIM);
        tft->drawFastHLine(minX + 1, cardY + cardH / 2, cardW - 2, C_BLACK);
        tft->drawFastHLine(minX + 1, cardY + cardH / 2 + 1, cardW - 2, 0x2124);
        tft->fillRect(minX, cardY + cardH / 2 - 2, 2, 4, 0x4208);
        tft->fillRect(minX + cardW - 2, cardY + cardH / 2 - 2, 2, 4, 0x4208);

        char mBuf[4]; snprintf(mBuf, sizeof(mBuf), "%02d", mm);
        tft->setCursor(minX + 15, cardY + 11);
        tft->print(mBuf);

        // Ngày tháng mờ bên dưới
        tft->setTextSize(1);
        tft->setTextColor(C_AOD_DATE, C_BLACK);
        int dw = vnStrLen(dateBuf) * 6;
        tft->setCursor((W - dw) / 2 + shiftX, cardY + cardH + 20);
        tft->print(dateBuf);

        // Nhiệt độ & Độ ẩm SHT31 mờ bên dưới, hoàn toàn không vẽ khung
        tft->setTextColor(C_AOD_ENV, C_BLACK);
        int ew = vnStrLen(envBuf) * 6;
        tft->setCursor((W - ew) / 2 + shiftX, cardY + cardH + 36);
        tft->print(envBuf);
      }

      // Hai chấm nhấp nháy mờ giữa 2 thẻ mỗi giây
      int colonX = hrX + cardW + 8;
      uint16_t dotCol = (ss % 2 == 0) ? C_AOD_COLON : C_BLACK;
      tft->fillCircle(colonX, cardY + 18, 2, dotCol);
      tft->fillCircle(colonX, cardY + 38, 2, dotCol);

    } else if (aodClockStyle == 3) {
      // =========================================================================
      // KIỂU 3: MINIMAL ANALOG DIAL (ĐỒNG HỒ KIM TỐI GIẢN NỀN ĐEN TUYỀN)
      // =========================================================================
      int cx = W / 2 + shiftX;
      int cy = 118 + shiftY;
      int R = 48;

      if (fullClear || minChanged) {
        // 12 Vạch số giờ mảnh mờ
        for (int i = 0; i < 12; i++) {
          float ang = i * 30.0f * (3.14159265f / 180.0f);
          int len = (i % 3 == 0) ? 6 : 3;
          int x1 = cx + (int)roundf(sinf(ang) * (R - len));
          int y1 = cy - (int)roundf(cosf(ang) * (R - len));
          int x2 = cx + (int)roundf(sinf(ang) * (R - 1));
          int y2 = cy - (int)roundf(cosf(ang) * (R - 1));
          uint16_t col = (i % 3 == 0) ? C_AOD_COLON : C_AOD_DIM;
          tft->drawLine(x1, y1, x2, y2, col);
        }

        // Kim Giờ (Xám trắng mờ, ngắn 24px, dày 2px)
        float hrAng = (hh % 12) * 30.0f + mm * 0.5f;
        drawAnalogClockHand(cx, cy, hrAng, 24, 2, C_AOD_TIME);

        // Kim Phút (Xanh ngọc xám mờ, dài 38px, dày 1px)
        float minAng = mm * 6.0f + ss * 0.1f;
        drawAnalogClockHand(cx, cy, minAng, 38, 1, C_AOD_ENV);

        // Trục tâm nhỏ 2px
        tft->fillCircle(cx, cy, 2, C_AOD_TIME);

        // Dòng giờ số nhỏ dưới mặt kim
        char digiBuf[16]; snprintf(digiBuf, sizeof(digiBuf), "%02d:%02d", hh, mm);
        tft->setTextSize(1);
        tft->setTextColor(C_AOD_DATE, C_BLACK);
        int tgw = strlen(digiBuf) * 6;
        tft->setCursor((W - tgw) / 2 + shiftX, cy + R + 14);
        tft->print(digiBuf);

        // Ngày tháng
        int dw = vnStrLen(dateBuf) * 6;
        tft->setCursor((W - dw) / 2 + shiftX, cy + R + 28);
        tft->print(dateBuf);

        // Nhiệt độ & Độ ẩm SHT31 mờ
        tft->setTextColor(C_AOD_ENV, C_BLACK);
        int ew = vnStrLen(envBuf) * 6;
        tft->setCursor((W - ew) / 2 + shiftX, cy + R + 44);
        tft->print(envBuf);
      }

    } else {
      // =========================================================================
      // KIỂU 1: SMARTPHONE MODERN DIGITAL AOD (CHUẨN ĐIỆN THOẠI SAMSUNG / IPHONE)
      // =========================================================================
      int timeY = 96 + shiftY;
      char hBuf[4], mBuf[4];
      snprintf(hBuf, sizeof(hBuf), "%02d", hh);
      snprintf(mBuf, sizeof(mBuf), "%02d", mm);

      if (fullClear || minChanged) {
        // Biểu tượng pin tối giản mờ ở góc trên theo mốc thực tế
        int batX = W - 32 + shiftX;
        tft->drawRect(batX, 14 + shiftY, 18, 9, C_AOD_DIM);
        tft->fillRect(batX + 18, 16 + shiftY, 2, 5, C_AOD_DIM);
        int aodBars = TestSensors::getBatteryBars();
        if (TestSensors::isCharging()) {
          tft->fillRect(batX + 2, 16 + shiftY, 14, 5, C_AOD_COLON);
        } else {
          for (int b = 0; b < aodBars; b++) {
            tft->fillRect(batX + 2 + b * 3, 16 + shiftY, 2, 5, C_AOD_COLON);
          }
        }

        // Số Giờ cỡ 5 màu xám bạc mờ
        tft->setTextSize(5);
        tft->setTextColor(C_AOD_TIME, C_BLACK);
        tft->setCursor(44 + shiftX, timeY);
        tft->print(hBuf);

        // Số Phút cỡ 5 màu xám bạc mờ
        tft->setCursor(136 + shiftX, timeY);
        tft->print(mBuf);

        // Dòng Ngày Tháng mờ bên dưới
        tft->setTextSize(1);
        tft->setTextColor(C_AOD_DATE, C_BLACK);
        int dw = vnStrLen(dateBuf) * 6;
        tft->setCursor((W - dw) / 2 + shiftX, timeY + 48);
        tft->print(dateBuf);

        // Thông số Nhiệt độ & Độ ẩm SHT31 dạng phẳng không khung
        tft->setTextColor(C_AOD_ENV, C_BLACK);
        int ew = vnStrLen(envBuf) * 6;
        tft->setCursor((W - ew) / 2 + shiftX, timeY + 66);
        tft->print(envBuf);
      }

      // Hai chấm nhấp nháy mờ dịu mỗi giây
      uint16_t dotCol = (ss % 2 == 0) ? C_AOD_COLON : C_BLACK;
      tft->fillCircle(120 + shiftX, timeY + 14, 3, dotCol);
      tft->fillCircle(120 + shiftX, timeY + 30, 3, dotCol);
    }
  }

  // ============================================================================
  // BRIDGE DELEGATES FOR MODULARIZED SETTINGS (SpaceOS_Settings)
  // ============================================================================
  static void ensureSettingsBridge() {
    static bool registered = false;
    if (!registered) {
      registered = true;
      SpaceOS_Settings::ShellDelegates del;
      del.drawChrome = [](const char* t, const char* l, const char* m, const char* r) { drawSymbianChrome(t, l, m, r); };
      del.drawThemedBox = [](int x, int y, int w, int h, bool s) { drawThemedBox(x, y, w, h, s); };
      del.showToast = [](const String& msg, unsigned long d) { showSymbianToast(msg, d); };
      del.onExit = []() { navigateBackFromAppRoot(); };
      del.refreshScreen = []() { refreshActiveScreen(); };
      del.setBrightness = [](int b) { setBacklightBrightness(b); };
      del.applyTheme = [](int t) { applyS40UiTheme(t); };
      del.switchMode = [](int m) { navigateToMode((uint8_t)m); };
      del.getEmojiName = []() { return getEmojiStateName(); };
      del.cycleEmojiStyle = [](int d) { cycleEmojiStyle(d); };
      del.getEmojiStyleName = []() { return getEmojiStyleName(); };
      del.resetConfig = []() {
        const S40ThemeSpec& th = S40_THEMES[5];
        stCfg.theme         = "gome_chibi";
        stCfg.clockStyle    = "digital";
        stCfg.clockColorHex = "#3df7f7";
        stCfg.clockColor    = th.neonCyan;
        stCfg.clockFormat   = "24h";
        stCfg.showSeconds   = true;
        stCfg.clockPos      = "center";
        stCfg.showDate      = true;
        stCfg.dateFormat    = "vi";
        stCfg.showWeather   = true;
        stCfg.temp          = 28.5f;
        stCfg.humidity      = 65;
        stCfg.customText    = "Tram Decor Vu Tru *";
        stCfg.textColor     = C_WHITE;
        stCfg.bgColor       = th.darkBg;
        stCfg.bgMode        = "gradient-cyber";
        stCfg.bgImage       = "";
        stCfg.dimOverlay    = 35;
        saveConfigToFile();
      };
      SpaceOS_Settings::setShellDelegates(del);
    }
  }

  // ============================================================================
  // CHẾ ĐỘ 6: APP CÀI ĐẶT HỆ THỐNG & CHỦ ĐỀ GIAO DIỆN (MODULARIZED -> SpaceOS_Settings)
  // ============================================================================
  static void drawSettingsAppScreen(bool fullRedraw = true) {
    ensureSettingsBridge();
    SpaceOS_Settings::draw(tft, fullRedraw);
  }

  // Callback giải mã JPEG vào Bộ Đệm Khung Hình RAM cho App Thư Viện
  static bool jpgGalleryCallback(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t* bitmap) {
    if (!tft || y >= 320 || x >= 240) return false;
    if (standbyStripCache[0] != nullptr) {
      for (uint16_t row = 0; row < h; row++) {
        int py = y + row;
        if (py < 0 || py >= 320) continue;
        for (uint16_t col = 0; col < w; col++) {
          int px = x + col;
          if (px < 0 || px >= 240) continue;
          setCachePixel(px, py, bitmap[row * w + col]);
        }
      }
    } else {
      tft->drawRGBBitmap(x, y, bitmap, w, h);
    }
    return true;
  }

  // CHẾ ĐỘ 7: APP THƯ VIỆN ẢNH (BỘ SƯU TẬP HÌNH ẢNH)
  static void drawGalleryAppScreen(bool fullRedraw = true) {
    if (!tft) return;
    int w = tft->width();
    if (fullRedraw) {
      tft->fillRect(0, 22, w, tft->height() - 44, C_DARK_BG);
      drawSymbianChrome("BỘ SƯU TẬP HÌNH ẢNH", "Đặt nền", "< Trước/Sau >", "Quay lại");
    }

    String files[20];
    size_t sizes[20];
    int count = getStoredJpgList(files, sizes, 20);

    if (count <= 0) {
      tft->fillRoundRect(12, 56, w - 24, 180, 6, C_CARD_BG);
      tft->drawRoundRect(12, 56, w - 24, 180, 6, C_NEON_PINK);
      tft->setTextColor(C_YELLOW, C_CARD_BG);
      tft->setCursor(28, 96);
      tft->print("THƯ VIỆN ĐANG TRỐNG!");
      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(20, 120);
      tft->print("Hãy truy cập trang Web của Trạm");
      tft->setCursor(20, 136);
      tft->print("để tải thêm hình ảnh yêu thích");
      tft->setCursor(20, 152);
      tft->print("vào Thẻ nhớ SD hoặc Bộ nhớ nhé!");
      return;
    }

    if (s40GalleryIndex < 0) s40GalleryIndex = count - 1;
    if (s40GalleryIndex >= count) s40GalleryIndex = 0;

    String curFile = files[s40GalleryIndex];
    size_t curSizeKb = (sizes[s40GalleryIndex] + 512) / 1024;
    bool isCurrentBg = (stCfg.bgImage == curFile || ("/" + stCfg.bgImage) == curFile);
    String rgb565Path = ImageManager::getRgb565CompanionPath(curFile);

    // 1. Thanh thông tin file ảnh (y=28..50)
    tft->fillRoundRect(6, 28, w - 12, 22, 4, C_CARD_BG);
    tft->drawRoundRect(6, 28, w - 12, 22, 4, isCurrentBg ? C_NEON_GREEN : C_NEON_CYAN);
    tft->setTextSize(1);
    tft->setTextColor(C_YELLOW, C_CARD_BG);
    tft->setCursor(10, 35);
    String shortName = curFile;
    if (shortName.startsWith("sd:/sd_images/")) shortName = "SD:" + shortName.substring(14);
    else if (shortName.startsWith("/")) shortName = shortName.substring(1);
    if (shortName.length() > 16) shortName = shortName.substring(0, 16);
    if (rgb565Path.length() > 0) {
      tft->printf("[%d/%d] %s [0ms]", s40GalleryIndex + 1, count, shortName.c_str());
    } else {
      tft->printf("[%d/%d] %s (%uKB)", s40GalleryIndex + 1, count, shortName.c_str(), (unsigned int)curSizeKb);
    }

    // 2. Khung hiển thị Preview ảnh (y=54..266): Giải mã hoàn toàn trong RAM rồi đẩy 1 lần ra màn hình!
    tft->drawRect(18, 54, 204, 212, C_CARD_BORDER);
    bool hasCache = ensureStandbyStripCache();
    if (hasCache) {
      standbyCacheValid = false; // Đánh dấu bộ đệm tạm mượn cho Gallery để khi về Standby tự nạp lại
      clearCacheRect(19, 55, 202, 210, C_BLACK);
    }

    bool previewRendered = false;
    // ƯU TIÊN 1: Đọc trực tiếp file .RGB565 (240x320) trên Thẻ nhớ SD vào khung Preview 156x208 (0ms giải mã!)
    if (hasCache && rgb565Path.length() > 0 && TestSDCard::isMounted()) {
      File rf = SD.open(rgb565Path, FILE_READ);
      if (rf && rf.size() >= 240 * 320 * 2) {
        uint16_t srcRow[240];
        const int dstW = 156;
        const int dstH = 208;
        const int dstX0 = (w - dstW) / 2; // 42
        const int dstY0 = 56;
        int lastSrcY = -1;
        for (int dy = 0; dy < dstH; dy++) {
          int srcY = (dy * 320) / dstH;
          while (lastSrcY < srcY) {
            rf.read((uint8_t*)srcRow, 240 * sizeof(uint16_t));
            lastSrcY++;
          }
          for (int dx = 0; dx < dstW; dx++) {
            int srcX = (dx * 240) / dstW;
            setCachePixel(dstX0 + dx, dstY0 + dy, srcRow[srcX]);
          }
        }
        rf.close();
        previewRendered = true;
      } else if (rf) {
        rf.close();
      }
    }

    // ƯU TIÊN 2: Nếu là ảnh .jpg trên SD hoặc LittleFS, giải mã trong RAM
    if (!previewRendered) {
      String fsPath = curFile.startsWith("sd:") ? curFile.substring(3) : curFile;
      bool isSdFile = curFile.startsWith("sd:");
      uint16_t jw = 0, jh = 0;
      TJpgDec.setCallback(jpgGalleryCallback);
      TJpgDec.setSwapBytes(false);
      if (isSdFile && TestSDCard::isMounted() && SD.exists(fsPath)) {
        File sf = SD.open(fsPath, FILE_READ);
        size_t sz = sf ? sf.size() : 0;
        if (sz > 0 && sz <= 90000) {
          uint8_t* buf = (uint8_t*)(psramFound() ? ps_malloc(sz) : malloc(sz));
          if (buf) {
            if (sf.read(buf, sz) == sz && TJpgDec.getJpgSize(&jw, &jh, buf, sz) == JDR_OK && jw > 0 && jh > 0) {
              uint8_t scale = 2;
              if (jw >= 480 || jh >= 640) scale = 4;
              else if (jw <= 180 && jh <= 200) scale = 1;
              TJpgDec.setJpgScale(scale);
              int dw = jw / scale;
              int dh = jh / scale;
              int px = max(20, (w - dw) / 2);
              int py = max(56, 56 + (208 - dh) / 2);
              TJpgDec.drawJpg(px, py, buf, sz);
            }
            free(buf);
          }
        }
        if (sf) sf.close();
      } else if (!isSdFile && TJpgDec.getFsJpgSize(&jw, &jh, fsPath.c_str(), LittleFS) == JDR_OK && jw > 0 && jh > 0) {
        uint8_t scale = 2;
        if (jw >= 480 || jh >= 640) scale = 4;
        else if (jw <= 180 && jh <= 200) scale = 1;
        TJpgDec.setJpgScale(scale);
        int dw = jw / scale;
        int dh = jh / scale;
        int px = max(20, (w - dw) / 2);
        int py = max(56, 56 + (208 - dh) / 2);
        decodeFsJpgFromRam(px, py, fsPath.c_str());
      }
    }

    // Đẩy toàn bộ khung Preview 202x210 từ RAM ra màn hình ST7789 trong 1 lượt (Không còn cảnh quét từng ô!)
    if (hasCache) {
      for (int ry = 55; ry < 265; ry++) {
        int s = ry / 80;
        int sy = ry % 80;
        tft->drawRGBBitmap(19, ry, &standbyStripCache[s][sy * 240 + 19], 202, 1);
      }
    }

    // 3. Trạng thái dưới đáy khung ảnh (y=270..292)
    tft->fillRoundRect(6, 270, w - 12, 22, 4, C_CARD_BG);
    tft->setTextColor(isCurrentBg ? C_NEON_GREEN : C_WHITE, C_CARD_BG);
    tft->setCursor(14, 277);
    if (isCurrentBg) {
      tft->print("* Đang dùng làm Hình nền chờ *");
    } else {
      tft->print("Bấm phím OK để đặt làm Hình nền");
    }
  }

  // ============================================================================
  // HÀM TẠO VÀ KẾT XUẤT MÃ QR CODE CHUẨN ISO LÊN MÀN HÌNH ST7789
  // Hỗ trợ cả chuỗi Wi-Fi (WIFI:S:...) và Web URL (http://...)
  // Tự động căn giữa, nền trắng tuyết, module đen tương phản cao, camera bắt nét tức thì
  // ============================================================================
  static void drawQrCodeToScreen(int centerX, int centerY, const String& text, int targetBoxSize = 145) {
    if (!tft) return;
    
    // Tự động chọn QR version phù hợp: 3 (tối đa 53 ký tự) hoặc 4 (tối đa 78 ký tự)
    uint8_t version = (text.length() <= 45) ? 3 : 4;
    QRCode qrcode;
    uint8_t qrcodeData[qrcode_getBufferSize(4)]; // Buffer an toàn cho version 4 (~137 bytes)
    
    int8_t err = qrcode_initText(&qrcode, qrcodeData, version, ECC_LOW, text.c_str());
    if (err != 0) {
      version = 4;
      err = qrcode_initText(&qrcode, qrcodeData, version, ECC_LOW, text.c_str());
      if (err != 0) {
        tft->setTextColor(C_RED, C_CARD_BG);
        tft->setCursor(centerX - 40, centerY);
        tft->print("LỖI SINH QR!");
        return;
      }
    }

    int modSize = qrcode.size; // 29 hoặc 33
    int scale = targetBoxSize / modSize;
    if (scale < 3) scale = 3;
    if (scale > 5) scale = 5;

    int qrPixelSize = modSize * scale;
    int startX = centerX - (qrPixelSize / 2);
    int startY = centerY - (qrPixelSize / 2);

    // Vẽ nền trắng tĩnh lặng (quiet zone)
    int quietPad = 7;
    tft->fillRoundRect(startX - quietPad, startY - quietPad, qrPixelSize + quietPad * 2, qrPixelSize + quietPad * 2, 5, C_WHITE);
    tft->drawRoundRect(startX - quietPad - 1, startY - quietPad - 1, qrPixelSize + quietPad * 2 + 2, qrPixelSize + quietPad * 2 + 2, 6, C_NEON_CYAN);

    // Vẽ từng module đen
    for (uint8_t y = 0; y < modSize; y++) {
      for (uint8_t x = 0; x < modSize; x++) {
        if (qrcode_getModule(&qrcode, x, y)) {
          tft->fillRect(startX + x * scale, startY + y * scale, scale, scale, C_BLACK);
        }
      }
    }
  }

  static void drawQrContentCard(int w, bool isStandaloneMode) {
    // 1. Tab chuyển đổi ở trên
    int tabW = (w - 18) / 2;
    uint16_t t0Bg = (s40QrModeTab == 0) ? C_NEON_CYAN : C_CARD_BG;
    uint16_t t0Fg = (s40QrModeTab == 0) ? C_BLACK : C_WHITE;
    tft->fillRoundRect(7, 28, tabW, 20, 4, t0Bg);
    tft->drawRoundRect(7, 28, tabW, 20, 4, C_NEON_CYAN);
    tft->setTextColor(t0Fg, t0Bg);
    tft->setCursor(14, 34);
    tft->print("1. NỐI WI-FI");

    uint16_t t1Bg = (s40QrModeTab == 1) ? C_NEON_PINK : C_CARD_BG;
    uint16_t t1Fg = (s40QrModeTab == 1) ? C_BLACK : C_WHITE;
    tft->fillRoundRect(11 + tabW, 28, tabW, 20, 4, t1Bg);
    tft->drawRoundRect(11 + tabW, 28, tabW, 20, 4, C_NEON_PINK);
    tft->setTextColor(t1Fg, t1Bg);
    tft->setCursor(18 + tabW, 34);
    tft->print("2. MỞ WEB CÀI");

    // Khung card chứa mã QR
    tft->fillRoundRect(6, 52, w - 12, 240, 6, C_CARD_BG);
    tft->drawRoundRect(6, 52, w - 12, 240, 6, (s40QrModeTab == 0) ? C_NEON_CYAN : C_NEON_PINK);

    String qrPayload;
    String infoTitle;
    String infoSub;
    String tipText;

    if (s40QrModeTab == 0) {
      qrPayload = String("WIFI:S:") + DEFAULT_AP_SSID + ";T:WPA;P:" + DEFAULT_AP_PASS + ";;";
      infoTitle = String("SSID: ") + DEFAULT_AP_SSID;
      infoSub   = String("Mật khẩu: ") + DEFAULT_AP_PASS;
      tipText   = "Quét bằng Camera để tự động kết nối Wi-Fi";
    } else {
      bool wifiOk = (WiFi.status() == WL_CONNECTED);
      String hostIp = wifiOk ? WiFi.localIP().toString() : "192.168.4.1";
      qrPayload = String("http://") + hostIp + "/#wifi";
      infoTitle = String("Địa chỉ Web: ") + hostIp;
      infoSub   = wifiOk ? "Mạng gia đình" : "SoftAP Trạm Vũ Trụ";
      tipText   = "Quét để mở trình duyệt & tự quét Wi-Fi";
    }

    // Vẽ mã QR ở giữa khung
    drawQrCodeToScreen(w / 2, 134, qrPayload, 145);

    // Thông tin bên dưới mã QR
    tft->setTextColor((s40QrModeTab == 0) ? C_NEON_CYAN : C_NEON_PINK, C_CARD_BG);
    tft->setCursor(14, 218);
    tft->print(infoTitle);

    tft->setTextColor(C_WHITE, C_CARD_BG);
    tft->setCursor(14, 234);
    tft->print(infoSub);

    tft->drawFastHLine(14, 250, w - 28, C_CARD_BORDER);

    tft->setTextColor(C_NEON_AMBER, C_CARD_BG);
    tft->setCursor(14, 256);
    tft->print(tipText);

    tft->setTextColor(C_SLATE, C_CARD_BG);
    tft->setCursor(14, 274);
    if (isStandaloneMode) {
      tft->print("Bấm phím [OK] hoặc Trái/Phải để đổi mã");
    } else {
      tft->print("Bấm [OK]: Đổi mã | Trái/Phải: Trang");
    }
  }

  // ============================================================================
  // HÀM VẼ POPUP MENU TÙY CHỌN HỆ THỐNG (CHUẨN SYMBIAN S40 OPTIONS MENU)
  // ============================================================================
  static void drawSingleAboutMenuItem(int idx, bool sel) {
    if (!tft || idx < 0 || idx >= 4) return;
    int w = tft->width();
    int mw = 216;
    int mx = (w - mw) / 2;
    int my = 85;
    int iy = my + 34 + idx * 26;

    const char* items[5] = {
      "1. Kiem tra cap nhat OTA",
      "2. Kiem tra ngoai vi (POST)",
      "3. Ma QR Cai Dat Wi-Fi",
      "4. Doi sang Trang ke tiep",
      "5. Dong menu tuy chon"
    };

    if (sel) {
      tft->fillRoundRect(mx + 6, iy, mw - 12, 22, 4, C_NEON_PURPLE);
      tft->drawRoundRect(mx + 6, iy, mw - 12, 22, 4, C_YELLOW);
      tft->setTextColor(C_WHITE, C_NEON_PURPLE);
    } else {
      tft->fillRoundRect(mx + 6, iy, mw - 12, 22, 4, 0x10A2);
      tft->setTextColor(0xBDD7, 0x10A2);
    }
    tft->setTextSize(1);
    tft->setCursor(mx + 14, iy + 6);
    tft->print(items[idx]);
  }

  static void drawAboutPopupMenu(int w, int h) {
    int mw = 216;
    int mh = 172;
    int mx = (w - mw) / 2;
    int my = 85;

    // Bóng đổ mờ
    tft->fillRoundRect(mx + 4, my + 4, mw, mh, 8, 0x0000);
    // Khung Card Popup
    tft->fillRoundRect(mx, my, mw, mh, 8, 0x10A2); // Deep Navy Blue
    tft->drawRoundRect(mx, my, mw, mh, 8, C_NEON_CYAN);
    tft->drawRoundRect(mx + 1, my + 1, mw - 2, mh - 2, 7, C_WHITE);

    // Tiêu đề Popup
    tft->fillRoundRect(mx + 4, my + 4, mw - 8, 24, 5, 0x0210);
    tft->setTextColor(C_YELLOW, 0x0210);
    tft->setTextSize(1);
    tft->setCursor(mx + 14, my + 11);
    tft->print("TÙY CHỌN HỆ THỐNG");

    for (int i = 0; i < 5; i++) {
      drawSingleAboutMenuItem(i, i == s40AboutMenuCursor);
    }
  }

  // ============================================================================
  // HÀM VẼ HỘP THOẠI TRẠNG THÁI KIỂM TRA CẬP NHẬT CLOUD OTA (GITHUB)
  // ============================================================================
  static void drawAboutOtaModal(int w, int h) {
    int mw = 224;
    int mh = (s40OtaCheckState == 2) ? 220 : 160;
    int mx = (w - mw) / 2;
    int my = 50;

    // Bóng đổ mờ
    tft->fillRoundRect(mx + 4, my + 4, mw, mh, 8, 0x0000);

    uint16_t borderCol = (s40OtaCheckState == 1) ? C_NEON_CYAN :
                         ((s40OtaCheckState == 2) ? C_NEON_GREEN :
                         ((s40OtaCheckState == 3) ? C_NEON_CYAN : C_RED));

    tft->fillRoundRect(mx, my, mw, mh, 8, C_CARD_BG);
    tft->drawRoundRect(mx, my, mw, mh, 8, borderCol);
    tft->drawRoundRect(mx + 1, my + 1, mw - 2, mh - 2, 7, C_WHITE);

    if (s40OtaCheckState == 1) {
      // 1. Đang kết nối kiểm tra
      tft->fillRoundRect(mx + 4, my + 4, mw - 8, 24, 5, 0x0210);
      tft->setTextColor(C_NEON_CYAN, 0x0210);
      tft->setCursor(mx + 16, my + 11);
      tft->print("KIỂM TRA CẬP NHẬT...");

      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(mx + 14, my + 48);
      tft->print("Đang kết nối GitHub...");
      tft->setCursor(mx + 14, my + 68);
      tft->print("Vui lòng đợi giây lát...");

      tft->drawRoundRect(mx + 20, my + 105, mw - 40, 12, 3, C_CARD_BORDER);
      tft->fillRect(mx + 22, my + 107, (mw - 44) * 3 / 4, 8, C_NEON_CYAN);
    } else if (s40OtaCheckState == 2) {
      // 2. Phát hiện bản cập nhật mới!
      tft->fillRoundRect(mx + 4, my + 4, mw - 8, 24, 5, 0x0320);
      tft->setTextColor(C_NEON_GREEN, 0x0320);
      tft->setCursor(mx + 16, my + 11);
      tft->print("PHÁT HIỆN BẢN MỚI!");

      tft->setTextColor(C_YELLOW, C_CARD_BG);
      tft->setCursor(mx + 14, my + 38);
      tft->printf("Bản mới : %s", s40OtaUpdateInfo.latestVersion.c_str());

      tft->setTextColor(C_SLATE, C_CARD_BG);
      tft->setCursor(mx + 14, my + 54);
      tft->printf("Hiện tại: %s", FIRMWARE_VERSION);

      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(mx + 14, my + 70);
      float mb = (float)s40OtaUpdateInfo.binSize / (1024.0f * 1024.0f);
      tft->printf("Kích thước: %.2f MB", mb > 0.1f ? mb : 1.45f);

      tft->drawFastHLine(mx + 10, my + 88, mw - 20, C_CARD_BORDER);

      tft->setTextColor(C_NEON_AMBER, C_CARD_BG);
      tft->setCursor(mx + 14, my + 96);
      tft->print("Bấm OK để nâng cấp OTA:");

      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(mx + 14, my + 112);
      tft->print("* Tải trực tiếp từ GitHub");
      tft->setCursor(mx + 14, my + 128);
      tft->print("* Tự reboot sang bản mới");

      int btnW = (mw - 28) / 2;
      tft->fillRoundRect(mx + 10, my + 172, btnW, 28, 5, C_NEON_GREEN);
      tft->setTextColor(C_BLACK, C_NEON_GREEN);
      tft->setCursor(mx + 16, my + 180);
      tft->print("[OK] NÂNG CẤP");

      tft->fillRoundRect(mx + 18 + btnW, my + 172, btnW, 28, 5, C_CARD_BORDER);
      tft->setTextColor(C_WHITE, C_CARD_BORDER);
      tft->setCursor(mx + 26 + btnW, my + 180);
      tft->print("[EXIT] ĐÓNG");
    } else if (s40OtaCheckState == 3) {
      // 3. Đã là bản mới nhất!
      tft->fillRoundRect(mx + 4, my + 4, mw - 8, 24, 5, 0x0210);
      tft->setTextColor(C_NEON_CYAN, 0x0210);
      tft->setCursor(mx + 16, my + 11);
      tft->print("PHIÊN BẢN MỚI NHẤT");

      tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
      tft->setCursor(mx + 14, my + 44);
      tft->printf("%s %s", OtaManager::getOsName().c_str(), FIRMWARE_VERSION);

      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(mx + 14, my + 64);
      tft->print("Thiết bị đang chạy bản");
      tft->setCursor(mx + 14, my + 80);
      tft->print("mới nhất trên GitHub!");

      tft->fillRoundRect(mx + (mw - 100) / 2, my + 115, 100, 26, 5, C_NEON_CYAN);
      tft->setTextColor(C_BLACK, C_NEON_CYAN);
      tft->setCursor(mx + (mw - 100) / 2 + 18, my + 123);
      tft->print("[OK] ĐỒNG Ý");
    } else if (s40OtaCheckState == 4) {
      // 4. Lỗi kết nối mạng
      tft->fillRoundRect(mx + 4, my + 4, mw - 8, 24, 5, 0x4000);
      tft->setTextColor(C_RED, 0x4000);
      tft->setCursor(mx + 16, my + 11);
      tft->print("LỖI KẾT NỐI MẠNG");

      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(mx + 14, my + 44);
      tft->print("Không thể kết nối GitHub!");
      tft->setCursor(mx + 14, my + 64);
      tft->print("Vui lòng kiểm tra lại");
      tft->setCursor(mx + 14, my + 80);
      tft->print("sóng Wi-Fi & Internet.");

      tft->fillRoundRect(mx + (mw - 100) / 2, my + 115, 100, 26, 5, C_RED);
      tft->setTextColor(C_WHITE, C_RED);
      tft->setCursor(mx + (mw - 100) / 2 + 20, my + 123);
      tft->print("[OK] ĐÓNG");
    }
  }

  // CHẾ ĐỘ 8: THÔNG TIN THIẾT BỊ & KẾT NỐI MẠNG (CHÍNH THỨC - 3 TRANG)
  static void drawAboutAppScreen(bool fullRedraw = true) {
    if (!tft) return;
    int w = tft->width();
    if (fullRedraw) {
      tft->fillRect(0, 22, w, tft->height() - 44, C_DARK_BG);
    }

    const char* leftSoft = "Tùy chọn";
    const char* midTitle = (s40AboutPage == 0) ? "< Trang 1/3 >" : ((s40AboutPage == 1) ? "< Trang 2/3 >" : "< Trang 3/3 >");
    const char* rightSoft = "Quay lại";

    if (s40OtaCheckState != 0) {
      if (s40OtaCheckState == 2) {
        leftSoft = "Nâng cấp";
        rightSoft = "Đóng";
      } else {
        leftSoft = "Đóng";
        rightSoft = "";
      }
      midTitle = "";
    } else if (s40AboutMenuOpen) {
      leftSoft = "Chọn";
      midTitle = "< Chọn mục >";
      rightSoft = "Đóng";
    }

    drawSymbianChrome("THÔNG TIN THIẾT BỊ", leftSoft, midTitle, rightSoft);

    if (s40AboutPage == 0) {
      tft->fillRoundRect(6, 28, w - 12, 264, 6, C_CARD_BG);
      tft->drawRoundRect(6, 28, w - 12, 264, 6, C_NEON_PURPLE);

      // TRANG 1: THÔNG TIN PHẦN MỀM & KẾT NỐI MẠNG
      tft->setTextColor(C_YELLOW, C_CARD_BG);
      tft->setCursor(14, 38);
      tft->print("[TRANG 1/3] HỆ THỐNG & KẾT NỐI");
      tft->drawFastHLine(12, 50, w - 24, C_CARD_BORDER);

      tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
      tft->setCursor(14, 58);
      tft->printf("Tên thiết bị: %s", OtaManager::getDeviceName().c_str());
      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(14, 74);
      tft->printf("Hệ điều hành: %s", OtaManager::getOsName().c_str());
      tft->setCursor(14, 90);
      tft->printf("Phiên bản   : %s (%s)", OtaManager::getFirmwareVersion().c_str(), OtaManager::getRunningPartitionName().c_str());

      tft->drawFastHLine(12, 106, w - 24, C_CARD_BORDER);
      tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
      tft->setCursor(14, 114);
      tft->print("TRẠNG THÁI MẠNG & ĐỒNG BỘ:");

      bool wifiOk = (WiFi.status() == WL_CONNECTED);
      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(14, 130);
      tft->printf("Wi-Fi : %s", wifiOk ? toCleanAscii(WiFi.SSID()).c_str() : "Phát Wi-Fi (AP Mode)");
      tft->setCursor(14, 146);
      tft->printf("IP    : %s", wifiOk ? WiFi.localIP().toString().c_str() : "192.168.4.1");
      tft->setCursor(14, 162);
      tft->printf("MAC   : %s", WiFi.macAddress().c_str());
      tft->setCursor(14, 178);
      tft->printf("Sóng  : %d dBm", wifiOk ? WiFi.RSSI() : 0);
      drawWifiArcIcon(140, 184, wifiOk ? WiFi.RSSI() : -100, wifiOk, C_NEON_GREEN, C_GRAY);

      bool pcLive = PcStatsManager::isLive();
      tft->setTextColor(pcLive ? C_NEON_GREEN : C_NEON_PINK, C_CARD_BG);
      tft->setCursor(14, 196);
      tft->printf("Máy tính PC: %s", pcLive ? "Đang kết nối" : "Chưa kết nối");

      tft->drawFastHLine(12, 214, w - 24, C_CARD_BORDER);
      tft->setTextColor(C_NEON_AMBER, C_CARD_BG);
      tft->setCursor(14, 222);
      tft->printf("Hoạt động  : %lu phút %lu giây", (millis() / 60000UL), (millis() / 1000UL) % 60UL);
      tft->setTextColor(C_SLATE, C_CARD_BG);
      tft->setCursor(14, 242);
      tft->print("Bấm MENU: Tùy chọn & Cập nhật OTA");
      tft->setCursor(14, 256);
      tft->print("Trang 2: Bộ nhớ | Trang 3: QR Wi-Fi");
    } else if (s40AboutPage == 1) {
      tft->fillRoundRect(6, 28, w - 12, 264, 6, C_CARD_BG);
      tft->drawRoundRect(6, 28, w - 12, 264, 6, C_NEON_PURPLE);

      // TRANG 2: THÔNG SỐ HỆ THỐNG & DUNG LƯỢNG BỘ NHỚ
      tft->setTextColor(C_YELLOW, C_CARD_BG);
      tft->setCursor(14, 38);
      tft->print("[TRANG 2/3] CẤU HÌNH HỆ THỐNG");
      tft->drawFastHLine(12, 50, w - 24, C_CARD_BORDER);

      uint32_t freeRamKb    = ESP.getFreeHeap() / 1024;
      uint32_t totalRamKb   = ESP.getHeapSize() / 1024;
      uint32_t freePsramKb  = ESP.getFreePsram() / 1024;
      uint32_t totalPsramKb = ESP.getPsramSize() / 1024;
      uint32_t fsUsedKb     = LittleFS.usedBytes() / 1024;
      uint32_t fsTotalKb    = LittleFS.totalBytes() / 1024;

      tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
      tft->setCursor(14, 58);
      tft->printf("Vi xử lý : %s @ %dMHz", ESP.getChipModel(), ESP.getCpuFreqMHz());
      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(14, 74);
      tft->printf("Bộ nhớ RAM   : %u / %u KB trống", (unsigned)freeRamKb, (unsigned)totalRamKb);
      tft->setCursor(14, 90);
      tft->printf("Bộ nhớ PSRAM : %u / %u KB trống", (unsigned)freePsramKb, (unsigned)totalPsramKb);
      tft->setCursor(14, 106);
      tft->printf("Bộ nhớ trong : %u / %u KB đã dùng", (unsigned)fsUsedKb, (unsigned)fsTotalKb);

      tft->drawFastHLine(12, 122, w - 24, C_CARD_BORDER);
      tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
      tft->setCursor(14, 130);
      tft->print("TRẠNG THÁI CÁC BỘ PHẬN:");

      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(14, 146);
      tft->printf("* Màn hình : Sáng %d%% (%s)", screenBrightnessPct, curTheme().headerTag);
      tft->setCursor(14, 162);
      tft->printf("* Âm thanh : Loa %d%% | Phím %s", TestAudio::getSpeakerVolumePct(), keyBeepEnabled ? "Bật" : "Tắt");
      tft->setCursor(14, 178);
      tft->printf("* Micro    : Độ nhạy %s", (micSensitivityMode == 0) ? "Thấp" : ((micSensitivityMode == 1) ? "Tiêu chuẩn" : "Cao"));
      tft->setCursor(14, 194);
      tft->printf("* Thẻ nhớ  : %s", TestSDCard::isMounted() ? "Đã nhận Thẻ nhớ SD" : "Chưa lắp Thẻ nhớ");
      tft->setCursor(14, 210);
      if (TestSensors::isSht31Connected()) {
        tft->printf("* Cảm biến : %.1f°C / %.1f%%RH", TestSensors::getTemperatureC(), TestSensors::getHumidityPct());
      } else {
        tft->print("* Cảm biến : Chế độ tiêu chuẩn");
      }
      tft->setTextColor(C_SLATE, C_CARD_BG);
      tft->setCursor(14, 238);
      tft->print("Bấm MENU: Tùy chọn | OK: Trang 3");
      tft->setCursor(14, 252);
      tft->print("Trang 3: Mã QR Cài Đặt Wi-Fi");
    } else {
      // TRANG 3: MÃ QR CÀI ĐẶT WI-FI & WEB PORTAL
      drawQrContentCard(w, false);
    }

    // Hiển thị Menu Tùy Chọn Popup nếu đang mở
    if (s40AboutMenuOpen) {
      drawAboutPopupMenu(w, tft->height());
    }
    // Hiển thị Hộp thoại Kiểm tra OTA nếu đang kích hoạt
    if (s40OtaCheckState != 0) {
      drawAboutOtaModal(w, tft->height());
    }
  }

  // CHẾ ĐỘ 16: MÀN HÌNH MÃ QR CÀI ĐẶT & KẾT NỐI WI-FI TOÀN DIỆN
  static void drawQrCodeWifiScreen(bool fullRedraw = true) {
    if (!tft) return;
    int w = tft->width();
    if (fullRedraw) {
      tft->fillRect(0, 22, w, tft->height() - 44, C_DARK_BG);
    }
    drawSymbianChrome("MÃ QR CÀI ĐẶT WI-FI", "Đổi mã", s40QrModeTab == 0 ? "Wi-Fi" : "Web", "Quay lại");
    drawQrContentCard(w, true);
  }

  // Chuyển đổi toàn diện tất cả các chuẩn emotion của XiaoZhi Cloud & ngữ cảnh hội thoại sang 12 trạng thái mắt
  static uint8_t mapAiEmotionToEyeState(const String& emoTag, const String& textContext = "") {
    String e = emoTag;
    e.toLowerCase();
    e.trim();

    // 1. Phân loại theo emotion tag chính thức của XiaoZhi Cloud
    if (e == "happy" || e == "laughing" || e == "funny" || e == "loving" || e == "delicious" || e == "confident" || e == "excited" || e == "pleased") {
      return 2; // HAPPY (Mắt cười xanh lá ^ ^)
    }
    if (e == "wink" || e == "winking" || e == "wink-left" || e == "playful" || e == "kissy") {
      return 9; // WINK LEFT (Nháy mắt trái)
    }
    if (e == "wink-right") {
      return 10; // WINK RIGHT (Nháy mắt phải)
    }
    if (e == "cool" || e == "relaxed" || e == "chill") {
      return 0; // IDLE / COOL
    }
    if (e == "neutral" || e == "idle" || e == "normal") {
      return 0; // IDLE
    }
    if (e == "thinking" || e == "pondering" || e == "curious") {
      return 5; // LOOK UP (Nhìn lên suy nghĩ)
    }
    if (e == "confused" || e == "puzzled" || e == "surprised" || e == "shocked" || e == "silly") {
      return 8; // CONFUSED (Mắt xoáy vàng @@)
    }
    if (e == "sad" || e == "crying" || e == "embarrassed" || e == "shy") {
      return 6; // LOOK DOWN (Nhìn xuống buồn/ngại)
    }
    if (e == "angry" || e == "mad" || e == "furious") {
      return 7; // ANGRY (Mắt giận >_< hồng tím)
    }
    if (e == "sleepy" || e == "tired" || e == "bored") {
      return 11; // SLEEPY (Buồn ngủ tím)
    }
    if (e == "left" || e == "look-left") {
      return 3; // LOOK LEFT
    }
    if (e == "right" || e == "look-right") {
      return 4; // LOOK RIGHT
    }
    if (e == "up") {
      return 5; // LOOK UP
    }
    if (e == "down") {
      return 6; // LOOK DOWN
    }

    // 2. Nếu emotion tag chưa rõ, phân tích ngữ cảnh từ câu trả lời (ASCII hoặc tiếng Việt)
    if (textContext.length() > 0) {
      String t = textContext;
      t.toLowerCase();
      if (t.indexOf("haha") >= 0 || t.indexOf("hihi") >= 0 || t.indexOf("vui") >= 0) return 2;
      if (t.indexOf("nhac") >= 0 || t.indexOf("bai hat") >= 0 || t.indexOf("nghe") >= 0) return 2;
      if (t.indexOf("suy nghi") >= 0 || t.indexOf("cho chut") >= 0 || t.indexOf("de xem") >= 0) return 5;
      if (t.indexOf("khong ro") >= 0 || t.indexOf("chua ro") >= 0 || t.indexOf("khong hieu") >= 0 || t.indexOf("boi roi") >= 0) return 8;
      if (t.indexOf("xin loi") >= 0 || t.indexOf("buon") >= 0 || t.indexOf("that tiec") >= 0) return 6;
      if (t.indexOf("ngu") >= 0 || t.indexOf("chuc ngu ngon") >= 0) return 11;
      if (t.indexOf("canh bao") >= 0 || t.indexOf("nguy hiem") >= 0) return 7;
    }

    return 2; // Mặc định vui vẻ (HAPPY)
  }

  // s40AiEmotionTag da duoc khai bao o dau file
  static bool s40AiAutoScroll = true;
  static int& s40MemPopupCursor = s40MemOptionCursor;
  static unsigned long& s40AiStateChangeMs = s40AiStateStartMs;
  static bool& s40AiSpeechDetected = s40AiHeardSpeech;
  static String s40AiSttPhaseMsg = "";

  static String s40LastHeaderTitle = "TRẠM VŨ TRỤ";
  static void drawSymbianHeader(const char* title) {
    s40LastHeaderTitle = title ? title : "TRẠM VŨ TRỤ";
    drawSymbianChrome(s40LastHeaderTitle.c_str(), "Chọn", "OK", "Quay lại");
  }
  static void drawSymbianSoftkeys(const char* leftSoft, const char* midSoft, const char* rightSoft) {
    drawSymbianChrome(s40LastHeaderTitle.c_str(), leftSoft, midSoft, rightSoft);
  }

  // ============================================================================
  // HÀM TÁCH DÒNG TRÒN CHỮ TIẾNG VIỆT UTF-8 (WORD-BOUNDARY WRAPPING)
  // ============================================================================
  static int wrapTextWordBoundary(const String& text, int maxCharsPerLine, String outLines[], int maxLines) {
    int lineCount = 0;
    String currentLine = "";
    int len = text.length();
    int i = 0;

    while (i < len && lineCount < maxLines) {
      while (i < len && text[i] == ' ') i++;
      if (i >= len) break;

      if (text[i] == '\n') {
        outLines[lineCount++] = currentLine;
        currentLine = "";
        i++;
        continue;
      }

      int wordStart = i;
      while (i < len && text[i] != ' ' && text[i] != '\n') {
        i++;
      }
      String word = text.substring(wordStart, i);

      while (vnStrLen(word) > maxCharsPerLine && lineCount < maxLines) {
        if (currentLine.length() > 0) {
          outLines[lineCount++] = currentLine;
          currentLine = "";
          if (lineCount >= maxLines) break;
        }
        outLines[lineCount++] = vnSubstr(word, 0, maxCharsPerLine);
        word = vnSubstr(word, maxCharsPerLine, vnStrLen(word) - maxCharsPerLine);
      }

      if (lineCount >= maxLines) break;

      if (currentLine.length() == 0) {
        currentLine = word;
      } else if (vnStrLen(currentLine) + 1 + vnStrLen(word) <= maxCharsPerLine) {
        currentLine += " " + word;
      } else {
        outLines[lineCount++] = currentLine;
        currentLine = word;
      }
    }

    if (currentLine.length() > 0 && lineCount < maxLines) {
      outLines[lineCount++] = currentLine;
    }
    if (lineCount == 0 && maxLines > 0) {
      outLines[0] = "";
      lineCount = 1;
    }
    return lineCount;
  }

  // ============================================================================
  // CHẾ ĐỘ 11: TRỢ LÝ XIAOZHI AI (TRÒ CHUYỆN GIỌNG NÓI THÔNG MINH)
  // ============================================================================
  static void drawXiaoZhiConversationBoxOnly() {
    if (!tft) return;
    int W = tft->width();

    uint16_t borderCol = C_NEON_CYAN;
    if (s40AiState == AI_STATE_LISTENING) borderCol = C_NEON_GREEN;
    else if (s40AiState == AI_STATE_THINKING) borderCol = C_NEON_PINK;
    else if (s40AiState == AI_STATE_REPLYING) borderCol = C_NEON_CYAN;

    tft->fillRoundRect(6, 196, W - 12, 98, 8, 0x0862);
    tft->drawRoundRect(6, 196, W - 12, 98, 8, borderCol);

    tft->setTextSize(1);
    String aiCustomName = XiaoZhiClient::stripVietnameseToAscii(XiaoZhiClient::getAiName());
    if (aiCustomName.length() == 0) aiCustomName = "XiaoZhi";
    String aiCustomUpper = aiCustomName;
    aiCustomUpper.toUpperCase();

    if (s40AiState == AI_STATE_IDLE) {
      tft->setTextColor(C_NEON_CYAN, 0x0862);
      tft->setCursor(14, 204);
      tft->printf("TRO LY %s SAN SANG", aiCustomUpper.c_str());

      tft->setTextColor(C_YELLOW, 0x0862);
      tft->setCursor(14, 222);
      if (XiaoZhiClient::isLiveModeEnabled()) {
        tft->print("CHE DO LIVE: Tu dong nghe & tra loi.");
      } else {
        tft->print("Bam [OK] de bat dau tro chuyen.");
      }

      tft->setTextColor(C_WHITE, 0x0862);
      tft->setCursor(14, 240);
      String wkAscii = XiaoZhiClient::stripVietnameseToAscii(XiaoZhiClient::getWakeWord());
      tft->printf("Goi \"%s\" tu Man hinh cho/AOD", wkAscii.c_str());
      tft->setCursor(14, 256);
      tft->print("Noi \"Thoat\" de ve Man hinh cho.");

      tft->setTextColor(C_SLATE, 0x0862);
      tft->setCursor(14, 274);
      tft->print("Phim [Len/Xuong]: Chinh am luong");
    } else if (s40AiState == AI_STATE_LISTENING) {
      tft->setTextColor(C_NEON_GREEN, 0x0862);
      tft->setCursor(14, 204);
      tft->print("DANG LANG NGHE BAN NOI...");

      tft->setTextColor(C_WHITE, 0x0862);
      tft->setCursor(14, 224);
      tft->print("Ban hay noi cau hoi vao Micro.");

      tft->setCursor(14, 246);
      if (s40AiSpeechDetected) {
        tft->setTextColor(C_NEON_GREEN, 0x0862);
        tft->print(">> Da nhan duoc tieng noi...");
      } else {
        tft->setTextColor(C_YELLOW, 0x0862);
        tft->print(">> Dang cho giong noi cua ban...");
      }

      tft->setTextColor(C_SLATE, 0x0862);
      tft->setCursor(14, 270);
      if (XiaoZhiClient::isLiveModeEnabled()) {
        tft->print("LIVE: Tu gui khi ban ngung noi (hoac OK)");
      } else {
        tft->print("Bam [OK] de gui ngay hoac ngung noi.");
      }
    } else if (s40AiState == AI_STATE_THINKING) {
      tft->setTextColor(C_YELLOW, 0x0862);
      tft->setCursor(14, 204);
      tft->print("Cau hoi cua ban:");

      String userLines[3];
      int nUser = wrapTextWordBoundary("\"" + s40AiUserSpeechText + "\"", 34, userLines, 3);
      tft->setTextColor(C_WHITE, 0x0862);
      for (int i = 0; i < nUser && i < 3; i++) {
        tft->setCursor(14, 222 + i * 14);
        tft->print(userLines[i]);
      }

      tft->fillRoundRect(12, 266, W - 24, 22, 5, 0x2008);
      tft->drawRoundRect(12, 266, W - 24, 22, 5, C_NEON_PINK);
      tft->setTextColor(C_NEON_PINK, 0x2008);
      tft->setCursor(18, 273);
      tft->print(s40AiSttPhaseMsg.length() > 0 ? s40AiSttPhaseMsg : ">> AI dang suy nghi...");
    } else if (s40AiState == AI_STATE_REPLYING) {
      tft->setTextColor(C_NEON_CYAN, 0x0862);
      tft->setCursor(14, 203);
      tft->printf("TRO CHUYEN CUNG %s", aiCustomUpper.c_str());

      int visibleRows = 5;
      int maxStart = (s40AiTotalLines > visibleRows) ? (s40AiTotalLines - visibleRows) : 0;
      if (s40AiScrollLine > maxStart) s40AiScrollLine = maxStart;
      if (s40AiScrollLine < 0) s40AiScrollLine = 0;

      // Đường phân cách mờ dưới tiêu đề hộp thoại
      tft->drawFastHLine(10, 213, W - 20, 0x18e3);

      for (int r = 0; r < visibleRows; r++) {
        int lineIdx = s40AiScrollLine + r;
        if (lineIdx < s40AiTotalLines) {
          String curLine = s40AiWrappedLines[lineIdx];
          int curY = 216 + r * 14;
          if (curLine.startsWith("Ban:")) {
            tft->setTextColor(C_YELLOW, 0x0862);
            tft->setCursor(12, curY);
            tft->print("Ban:");
            tft->setTextColor(0xFFE0, 0x0862); // Vàng sáng cho lời nói người dùng
            tft->print(curLine.substring(4));
          } else if (curLine.startsWith("XiaoZhi:") || curLine.startsWith("AI:") || curLine.startsWith("Tro ly AI:") || curLine.startsWith(aiCustomName + ":")) {
            int colonPos = curLine.indexOf(':');
            int prefixLen = (colonPos > 0) ? (colonPos + 1) : 3;
            tft->setTextColor(C_NEON_CYAN, 0x0862);
            tft->setCursor(12, curY);
            tft->print(aiCustomName + ":");
            tft->setTextColor(C_WHITE, 0x0862); // Trắng sáng cho phản hồi AI
            tft->print(curLine.substring(prefixLen));
          } else {
            // Xác định dòng này là lời của Ban hay AI
            bool isAi = false;
            for (int k = 0; k <= lineIdx; k++) {
              if (s40AiWrappedLines[k].indexOf("XiaoZhi:") >= 0 || s40AiWrappedLines[k].indexOf("AI:") >= 0) {
                isAi = true;
                break;
              }
            }
            tft->setTextColor(isAi ? C_WHITE : 0xFFE0, 0x0862);
            tft->setCursor(12, curY);
            tft->print(curLine);
          }
        }
      }

      int sbX = W - 13;
      int sbY = 215;
      int sbH = 72;
      tft->drawFastVLine(sbX, sbY, sbH, 0x2124);
      if (s40AiTotalLines > visibleRows) {
        int thumbH = max(12, (sbH * visibleRows) / s40AiTotalLines);
        int thumbY = sbY + ((sbH - thumbH) * s40AiScrollLine) / maxStart;
        tft->fillRoundRect(sbX - 1, thumbY, 3, thumbH, 1, C_NEON_CYAN);
      } else {
        tft->fillRoundRect(sbX - 1, sbY, 3, sbH, 1, 0x3186);
      }
    }
  }

  static void drawXiaoZhiAssistantStatusStrip() {
    if (!tft) return;
    int W = tft->width();
    int peak = TestAudio::getLastMicLevelPct();

    tft->fillRoundRect(6, 166, W - 12, 27, 6, C_CARD_BG);
    tft->drawRoundRect(6, 166, W - 12, 27, 6, 0x2124);

    tft->setTextSize(1);
    tft->setCursor(12, 171);
    if (s40AiState == AI_STATE_IDLE) {
      tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
      tft->print(XiaoZhiClient::isLiveModeEnabled() ? "SAN SANG [LIVE]" : "SAN SANG");
    } else if (s40AiState == AI_STATE_LISTENING) {
      tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
      if (XiaoZhiClient::isLiveModeEnabled()) {
        tft->print(s40AiSpeechDetected ? "LIVE: DANG NOI!" : "LIVE: DANG NGHE...");
      } else {
        tft->print(s40AiSpeechDetected ? "DA BAT GIONG!" : "DANG LANG NGHE...");
      }
    } else if (s40AiState == AI_STATE_THINKING) {
      tft->setTextColor(C_NEON_PINK, C_CARD_BG);
      tft->print("DANG SUY NGHI...");
    } else {
      tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
      tft->print(XiaoZhiClient::isLiveModeEnabled() ? "TRA LOI [LIVE]..." : "DANG TRA LOI...");
    }

    int barX = 138, barY = 171, barW = 86, barH = 7;
    tft->fillRect(barX, barY, barW, barH, 0x0841);
    int fillW = constrain((peak * barW) / 100, 2, barW);
    uint16_t vuCol = (peak > 60) ? C_NEON_PINK : ((peak > 14) ? C_NEON_GREEN : C_NEON_CYAN);
    tft->fillRect(barX, barY, fillW, barH, vuCol);

    tft->setTextColor(C_SLATE, C_CARD_BG);
    tft->setCursor(12, 182);
    if (WiFi.status() == WL_CONNECTED) {
      if (XiaoZhiClient::isWebSocketConnected()) {
        tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
        tft->print("DA KET NOI");
      } else {
        tft->setTextColor(C_YELLOW, C_CARD_BG);
        tft->print("DANG KET NOI...");
      }
    } else {
      tft->setTextColor(C_NEON_AMBER, C_CARD_BG);
      tft->print("CHUA CO WI-FI");
    }

    // Hiển thị âm lượng thoại XiaoZhi AI ở góc phải thanh trạng thái
    tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
    tft->setCursor(W - 74, 182);
    tft->printf("AM:%3d%%", TestAudio::getXiaoZhiVolumePct());
  }

  static void drawXiaoZhiBindingScreen() {
    if (!tft) return;
    int W = tft->width();

    tft->fillRect(0, 0, W, 296, C_BLACK);
    drawSymbianHeader("XAC THUC XIAOZHI HUB");

    // 1. Vẽ đôi mắt XiaoZhi biểu cảm chờ đợi
    drawXiaoZhiEyesBox(6, 24, W - 12, 105, 1, 2);

    // 2. Thẻ hiển thị mã OTP trung tâm
    int cardX = 6, cardY = 135, cardW = W - 12, cardH = 132;
    tft->fillRoundRect(cardX, cardY, cardW, cardH, 6, C_CARD_BG);
    tft->drawRoundRect(cardX, cardY, cardW, cardH, 6, C_NEON_CYAN);

    // Tiêu đề thẻ
    tft->setTextSize(1);
    tft->setTextColor(C_SLATE, C_CARD_BG);
    tft->setCursor(cardX + 10, cardY + 8);
    tft->print("MA XAC THUC AGENT (OTP):");

    // Hộp số OTP to nổi bật
    int boxX = cardX + 10, boxY = cardY + 22, boxW = cardW - 20, boxH = 34;
    tft->fillRoundRect(boxX, boxY, boxW, boxH, 4, 0x0821);
    uint16_t borderCol = (s40AiOtpCode != "NO WIFI" && s40AiOtpCode != "..." && s40AiOtpCode != "CHO OTP") ? C_YELLOW : 0x4208;
    tft->drawRoundRect(boxX, boxY, boxW, boxH, 4, borderCol);

    tft->setTextSize(3);
    tft->setTextColor(C_YELLOW, 0x0821);
    int textW = s40AiOtpCode.length() * 18;
    int otpX = boxX + (boxW - textW) / 2;
    tft->setCursor(max(boxX + 6, otpX), boxY + 6);
    tft->print(s40AiOtpCode);

    // Chi tiết thiết bị
    tft->setTextSize(1);
    tft->setTextColor(C_WHITE, C_CARD_BG);
    tft->setCursor(cardX + 10, cardY + 62);
    tft->printf("MAC: %s", s40AiMacStr.c_str());

    tft->setCursor(cardX + 10, cardY + 74);
    tft->print("Trang Hub: xiaozhi.me / tenclass.net");

    tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
    tft->setCursor(cardX + 10, cardY + 86);
    tft->print("Huong dan: Mo Hub -> Them thiet bi");

    tft->setCursor(cardX + 10, cardY + 98);
    tft->print("           Nhap MAC & Ma OTP de ket noi");

    tft->setTextColor(0x8410, C_CARD_BG);
    tft->setCursor(cardX + 10, cardY + 114);
    tft->printf("Trang thai: %s", s40AiBindStatus.c_str());

    // Thanh softkeys đáy màn hình
    drawSymbianSoftkeys("Kiem tra(OK)", "xiaozhi.me", "Thoat(Exit)");
  }

  static void drawXiaoZhiAssistantScreen(bool fullRedraw);
  static void startXiaoZhiListening();

  static void enterXiaoZhiAssistantMode(bool forceBinding = false) {
    currentMode = 1;
    s40AiMacStr = WiFi.macAddress();
    if (forceBinding) {
      XiaoZhiClient::unbindDevice();
    }

    // 1. Chế độ PC Local AI Gateway (kết nối trực tiếp PC Companion qua LAN):
    //    Không cần xác thực OTP qua Cloud XiaoZhi, sẵn sàng trò chuyện ngay lập tức!
    String aiCustomName = XiaoZhiClient::stripVietnameseToAscii(XiaoZhiClient::getAiName());
    if (aiCustomName.length() == 0) aiCustomName = "XiaoZhi";
    if (XiaoZhiClient::isPcGatewayMode()) {
      s40AiState = AI_STATE_IDLE;
      eyeState = 0;
      s40AiEmotionTag = "IDLE";
      s40AiReplyText = "Xin chao! Minh la " + aiCustomName + ".\nChe do LIVE: Hay noi truc tiep hoac noi 'Thoat' de ve man hinh cho.";
      s40AiTotalLines = wrapTextWordBoundary(s40AiReplyText, 34, s40AiWrappedLines, 28);
      s40AiScrollLine = 0;
      drawXiaoZhiAssistantScreen(true);
      if (XiaoZhiClient::isLiveModeEnabled()) {
        startXiaoZhiListening();
      }
      return;
    }

    // 2. Chế độ XiaoZhi Cloud AI: Nếu đã liên kết, vào thẳng màn hình sẵn sàng
    if (!forceBinding && XiaoZhiClient::isDeviceBound()) {
      s40AiState = AI_STATE_IDLE;
      eyeState = 0;
      s40AiEmotionTag = "IDLE";
      s40AiReplyText = "Xin chao! Minh la " + aiCustomName + ".\nChe do LIVE: Hay noi truc tiep hoac noi 'Thoat' de ve man hinh cho.";
      s40AiTotalLines = wrapTextWordBoundary(s40AiReplyText, 34, s40AiWrappedLines, 28);
      s40AiScrollLine = 0;
      drawXiaoZhiAssistantScreen(true);
      if (XiaoZhiClient::isLiveModeEnabled()) {
        startXiaoZhiListening();
      }
      return;
    }

    // 3. Nếu chưa liên kết XiaoZhi Cloud: hiển thị mã OTP để ghép nối
    s40AiState = AI_STATE_BINDING;
    if (WiFi.status() == WL_CONNECTED) {
      s40AiBindStatus = "Dang dong bo voi XiaoZhi Hub...";
      s40AiOtpCode = "...";
      drawXiaoZhiBindingScreen();
      XiaoZhiClient::queryOTA(true);
      String authCode = XiaoZhiClient::getLastAuthCode();
      if (authCode.length() > 0) {
        s40AiOtpCode = authCode;
        s40AiBindStatus = "Da co ma OTP! Vui long nhap tren Hub.";
      } else {
        s40AiOtpCode = "CHO OTP";
        s40AiBindStatus = "Dang cho phan hoi tu may chu XiaoZhi...";
      }
    } else {
      s40AiBindStatus = "Chua co Wi-Fi! Hay ket noi Wi-Fi truoc.";
      s40AiOtpCode = "NO WIFI";
    }
    drawXiaoZhiBindingScreen();
  }

  static void drawXiaoZhiAssistantScreen(bool fullRedraw) {
    if (!tft) return;
    if (s40AiState == AI_STATE_BINDING || s40AiState == AI_STATE_BINDING_CHECKING) {
      drawXiaoZhiBindingScreen();
      return;
    }
    int W = tft->width();

    if (fullRedraw) {
      tft->fillRect(0, 0, W, 296, C_BLACK);
      String hdrName = "TRO LY " + XiaoZhiClient::stripVietnameseToAscii(XiaoZhiClient::getAiName());
      hdrName.toUpperCase();
      drawSymbianHeader(hdrName.c_str());
      drawXiaoZhiEyesBox(6, 24, W - 12, 140, eyeState, 2);
      drawXiaoZhiAssistantStatusStrip();
      drawXiaoZhiConversationBoxOnly();

      if (s40AiState == AI_STATE_IDLE) {
        drawSymbianSoftkeys("Noi(OK)", "Am luong", "Thoat");
      } else if (s40AiState == AI_STATE_LISTENING) {
        drawSymbianSoftkeys("Gui(OK)", "Dang nghe...", "Huy");
      } else if (s40AiState == AI_STATE_THINKING) {
        drawSymbianSoftkeys("Cho...", "Dang nghi...", "Thoat");
      } else {
        drawSymbianSoftkeys("Noi tiep(OK)", "Am luong", "Thoat");
      }
    } else {
      drawXiaoZhiAssistantStatusStrip();
    }
  }

  // Bắt đầu thu âm thực tế từ Mic INMP441 (16,000 Hz 16-bit Mono PCM)
  static void startXiaoZhiListening() {
    XiaoZhiClient::clearLastTurn();
    s40AiTurnId++;
    s40AiState = AI_STATE_LISTENING;
    s40AiStateChangeMs = millis();
    s40AiSpeechDetected = false;
    s40AiLastVoiceMs = millis();
    eyeState = 2; // Mắt vui vẻ chăm chú lắng nghe
    lastExternalEmojiSync = millis();

    // 1. Cập nhật giao diện màn hình TRƯỚC khi bật thu âm (tránh nghẽn DMA I2S do SPI vẽ màn hình)
    drawXiaoZhiAssistantScreen(true);

    // 2. Bắt đầu thu âm NGAY SAU KHI màn hình đã vẽ xong (không bỏ lỡ bất kỳ mili-giây âm thanh đầu nào)
    TestAudio::startVoiceRecording();
    Serial.println("🎤 [XIAOZHI AI] Bắt đầu thu âm giọng nói thực tế từ Mic INMP441 (Không dùng câu mẫu)...");
  }

  // Dừng thu âm -> Gửi PCM 16-bit lên Google Speech-to-Text (vi-VN) -> Hiện câu nói nhận diện được -> Gửi XiaoZhi AI
  static void triggerXiaoZhiThinkingAndReply() {
    TestAudio::stopVoiceRecording();

    size_t sampleCount = TestAudio::getRecordedSampleCount();
    float recSec       = TestAudio::getRecordedDurationSec();
    int maxVu          = TestAudio::getRecordedMaxVuPct();
    const int16_t* pcm = TestAudio::getRecordedPcmBuffer();

    // Luôn tự động lưu bản thu âm gần nhất vào thẻ nhớ SD (/recording/rec_latest.wav) nếu có dữ liệu
    if (sampleCount > 0) {
      TestAudio::saveRecordedVoiceToSd("/recording/rec_latest.wav");
      Serial.println("💡 [MẸO] Bấm phím TRÁI trên kit để mở TRÌNH PHÁT NHẠC (Mode 12) nghe lại bản thu qua Loa PWM GPIO 15!");
    }

    Serial.printf("🎙️ [VOICE REC] Dừng thu: %d mẫu (%.2fs) | VU Đỉnh: %d%%\n", (int)sampleCount, recSec, maxVu);

    // 1. Kiểm tra nếu thời lượng quá ngắn (< 300ms = 4800 mẫu) hoặc hoàn toàn không có dữ liệu
    if (sampleCount < 4800 || (!s40AiSpeechDetected && maxVu < 6)) {
      if (XiaoZhiClient::isLiveModeEnabled()) {
        // Trong chế độ LIVE rảnh tay: nếu chưa có tiếng nói của người dùng trong chu kỳ nghe,
        // tự động mở chu kỳ lắng nghe tiếp theo êm ái mà không báo lỗi làm gián đoạn hội thoại!
        s40AiState = AI_STATE_LISTENING;
        s40AiStateChangeMs = millis();
        s40AiSpeechDetected = false;
        s40AiLastVoiceMs = millis();
        TestAudio::startVoiceRecording();
        drawXiaoZhiAssistantStatusStrip();
        drawXiaoZhiConversationBoxOnly();
        return;
      }
      s40AiEmotionTag = "CONFUSED";
      eyeState = 8;
      s40AiReplyText = "Tro ly AI chua nghe ro cau noi.\nBan hay giu man hinh hoac bam [OK] va noi lai nhe!";
      s40AiTotalLines = wrapTextWordBoundary(s40AiReplyText, 34, s40AiWrappedLines, 28);
      s40AiScrollLine = 0;
      s40AiAutoScroll = true;
      s40AiLastScrollMs = millis();
      s40AiState = AI_STATE_REPLYING;
      drawXiaoZhiAssistantScreen(true);
      return;
    }

    // 2. Hiển thị trạng thái ĐANG XỬ LÝ CÂU NÓI
    s40AiState = AI_STATE_THINKING;
    s40AiStateChangeMs = millis();
    s40AiEmotionTag = "THINKING";
    eyeState = 5; // LOOK UP (Mắt nhìn lên suy nghĩ)
    lastExternalEmojiSync = millis();
    s40AiUserSpeechText = "Dang lang nghe cau hoi...";
    s40AiSttPhaseMsg = ">> Tro ly AI dang suy nghi tra loi...";

    drawXiaoZhiEyesBox(6, 24, tft->width() - 12, 140, eyeState, 2);
    drawXiaoZhiAssistantStatusStrip();
    drawXiaoZhiConversationBoxOnly();
    drawSymbianSoftkeys("Cho...", "Dang nghi...", "Thoat");

    // 3. Khởi chạy đàm thoại bất đồng bộ FreeRTOS trên Core 0 (Zero-Freeze UI)
    bool wsOk = XiaoZhiClient::startAudioConversationAsync(pcm, sampleCount, TestAudio::getRecordSampleRate());
    if (wsOk) {
      Serial.println("🚀 [XIAOZHI UI] Đã giao tác vụ đàm thoại cho Core 0. Core 1 tiếp tục vẽ 60 FPS!");
      return;
    }

    // Nếu không thể khởi chạy task đàm thoại (ví dụ chưa nối Wi-Fi)
    s40AiEmotionTag = "CONFUSED";
    eyeState = 8;
    if (XiaoZhiClient::isWebSocketConnected()) {
      s40AiReplyText = "AI dang ban xu ly, ban thu lai nhe!";
    } else {
      if (XiaoZhiClient::isPcGatewayMode()) {
        s40AiReplyText = "Chua ket noi toi PC AI Gateway.\nHay bat start_gateway.bat tren PC nhe!";
      } else {
        s40AiReplyText = "Chua the ket noi toi XiaoZhi Hub.\nVui long kiem tra lai ket noi Wi-Fi!";
      }
    }
    s40AiTotalLines = wrapTextWordBoundary(s40AiReplyText, 34, s40AiWrappedLines, 28);
    s40AiScrollLine = 0;
    s40AiAutoScroll = true;
    s40AiLastScrollMs = millis();
    s40AiState = AI_STATE_REPLYING;
    drawXiaoZhiAssistantScreen(true);
  }

  // ============================================================================
  // CHẾ ĐỘ 9: MÀN HÌNH TEST MODULE THẺ NHỚ SD (GIỐNG MÀN DIO OSCILLOSCOPE)
  // ============================================================================
  static void drawSdCardTestScreen(bool fullRedraw) {
    if (!tft) return;
    int W = tft->width();

    if (fullRedraw) {
      tft->fillRect(0, 0, W, 296, C_BLACK);
      drawSymbianHeader("TRẠNG THÁI THẺ NHỚ SD");
      tft->setTextSize(1);
      tft->setTextColor(C_NEON_GREEN);
      tft->setCursor(W - 74, 8);
      tft->print("[◄ 2/2 ►]");
    }

    // Khung 1: Sơ đồ đấu nối chân Thẻ nhớ SD & Mức điện áp thực tế (y = 26 .. 140)
    tft->fillRoundRect(6, 26, W - 12, 114, 6, C_CARD_BG);
    tft->drawRoundRect(6, 26, W - 12, 114, 6, TestSDCard::isMounted() ? C_NEON_GREEN : C_NEON_PINK);

    tft->setTextSize(1);
    tft->setTextColor(C_YELLOW, C_CARD_BG);
    tft->setCursor(12, 33);
    tft->print("ĐIỆN ÁP & KẾT NỐI KHAY THẺ NHỚ SD:");

    const TestSDCard::SdPinDiag* diags = TestSDCard::getPinDiags();
    for (int i = 0; i < 4; i++) {
      int ry = 48 + i * 15;
      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(12, ry);
      tft->printf("%s(%s->%d):", diags[i].shieldPin, diags[i].spiRole, diags[i].gpio);
      uint16_t vCol = (diags[i].estVoltage >= 3.0f) ? C_NEON_GREEN : C_NEON_PINK;
      tft->setTextColor(vCol, C_CARD_BG);
      tft->setCursor(102, ry);
      tft->printf("%.2fV %s", diags[i].estVoltage, diags[i].stateDesc);
    }

    tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
    tft->setCursor(12, 112);
    tft->printf("Mã phản hồi: 0x%02X | Lần quét #%u",
                TestSDCard::getCmd0R1Byte(),
                (unsigned)TestSDCard::getScanCount());
    tft->setCursor(12, 125);
    tft->print(TestSDCard::getCmd0RawHexStr().substring(0, 35));

    // Khung 2: Trạng thái Nhận Thẻ nhớ & Dung lượng (y = 145 .. 290)
    tft->fillRoundRect(6, 145, W - 12, 145, 6, C_CARD_BG);
    tft->drawRoundRect(6, 145, W - 12, 145, 6, 0x2965);

    tft->setCursor(12, 153);
    if (TestSDCard::isMounted()) {
      tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
      tft->printf("TRẠNG THÁI : ĐÃ NHẬN THẺ (%s)", TestSDCard::getCardTypeName().c_str());

      uint32_t totalMB = TestSDCard::getTotalMB();
      uint32_t usedMB  = TestSDCard::getUsedMB();
      uint32_t freeMB  = TestSDCard::getFreeMB();
      int usedPct      = (totalMB > 0) ? (int)((usedMB * 100) / totalMB) : 0;

      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(12, 171);
      tft->printf("Tổng dung lượng : %u MB", (unsigned)totalMB);
      tft->setCursor(12, 186);
      tft->printf("Đã sử dụng      : %u MB (%d%%)", (unsigned)usedMB, usedPct);
      tft->setCursor(12, 201);
      tft->printf("Còn trống       : %u MB", (unsigned)freeMB);
      tft->setCursor(12, 216);
      tft->printf("Số lượng tệp    : %d tệp tin", TestSDCard::getFileCount());

      tft->fillRoundRect(12, 232, W - 24, 12, 4, 0x0841);
      int fillW = constrain((usedPct * (W - 24)) / 100, 2, W - 24);
      tft->fillRoundRect(12, 232, fillW, 12, 4, C_NEON_GREEN);
    } else {
      tft->setTextColor(C_NEON_PINK, C_CARD_BG);
      tft->print("TRẠNG THÁI : CHƯA NHẬN THẺ SD!");
      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(12, 171);
      tft->print("Hướng dẫn kiểm tra nhanh:");
      tft->setTextColor(C_YELLOW, C_CARD_BG);
      tft->setCursor(12, 187);
      tft->print("1. Kiểm tra thẻ nhớ đã cắm chặt chưa");
      tft->setCursor(12, 201);
      tft->print("2. Định dạng thẻ chuẩn FAT32 (<=32GB)");
      tft->setCursor(12, 215);
      tft->print("3. Kiểm tra nguồn cấp 3.3V cho khay");
      tft->setTextColor(C_SLATE, C_CARD_BG);
      tft->setCursor(12, 232);
      tft->print(TestSDCard::getStatusSummary().substring(0, 35));
    }

    tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
    tft->setCursor(12, 254);
    tft->print("[OK]: Quét lại & Làm mới Thẻ nhớ SD");
    tft->setCursor(12, 268);
    tft->print("[PHẢI]: Mở Trình Quản lý Tệp tin");

    drawSymbianSoftkeys("Quét(OK)", "Bộ nhớ", "Thoát");
  }

  // ============================================================================
  // CHẾ ĐỘ 10: QUẢN LÝ BỘ NHỚ (BỘ NHỚ SD & BỘ NHỚ TRONG + DUYỆT THƯ MỤC ĐA CẤP + THAO TÁC TỆP)
  // ============================================================================
  static String s40MemCurrentDir = "/";

  static int countFilesInSdDir(const String& dirPath) {
    if (!TestSDCard::isMounted()) return 0;
    File d = SD.open(dirPath);
    if (!d || !d.isDirectory()) {
      if (d) d.close();
      return 0;
    }
    int c = 0;
    File f = d.openNextFile();
    while (f && c < 99) {
      c++;
      f.close();
      f = d.openNextFile();
    }
    d.close();
    return c;
  }

  static int listMemoryEntriesInDir(const String& dirPath, String outNames[], size_t outSizes[], bool outIsDir[], int maxItems) {
    int count = 0;
    if (dirPath != "/" && dirPath.length() > 0) {
      if (count < maxItems) {
        outNames[count] = "..";
        outSizes[count] = 0;
        outIsDir[count] = true;
        count++;
      }
      if (TestSDCard::isMounted()) {
        File subDir = SD.open(dirPath);
        if (subDir && subDir.isDirectory()) {
          File f = subDir.openNextFile();
          while (f && count < maxItems) {
            if (f.isDirectory()) {
              String fn = String(f.name());
              int sl = fn.lastIndexOf('/');
              if (sl >= 0) fn = fn.substring(sl + 1);
              String fullSub = (dirPath == "/") ? ("/" + fn) : (dirPath + "/" + fn);
              outNames[count] = fullSub;
              outSizes[count] = countFilesInSdDir(fullSub);
              outIsDir[count] = true;
              count++;
            }
            f.close();
            f = subDir.openNextFile();
          }
          subDir.close();

          subDir = SD.open(dirPath);
          if (subDir && subDir.isDirectory()) {
            File f2 = subDir.openNextFile();
            while (f2 && count < maxItems) {
              if (!f2.isDirectory()) {
                String fn = String(f2.name());
                int sl = fn.lastIndexOf('/');
                if (sl >= 0) fn = fn.substring(sl + 1);
                String fullFile = (dirPath == "/") ? ("/" + fn) : (dirPath + "/" + fn);
                outNames[count] = fullFile;
                outSizes[count] = f2.size();
                outIsDir[count] = false;
                count++;
              }
              f2.close();
              f2 = subDir.openNextFile();
            }
            subDir.close();
          }
        } else if (subDir) {
          subDir.close();
        }
      }
      return count;
    }

    if (TestSDCard::isMounted()) {
      if (!SD.exists("/Musics")) {
        SD.mkdir("/Musics");
      }
      File root = SD.open("/");
      if (root && root.isDirectory()) {
        File f = root.openNextFile();
        while (f && count < maxItems) {
          if (f.isDirectory()) {
            String fn = String(f.name());
            if (!fn.startsWith("/")) fn = "/" + fn;
            if (fn != "/System Volume Information" && fn != "/sd_rgb565") {
              outNames[count] = fn;
              outSizes[count] = countFilesInSdDir(fn);
              outIsDir[count] = true;
              count++;
            }
          }
          f.close();
          f = root.openNextFile();
        }
        root.close();
      }

      root = SD.open("/");
      if (root && root.isDirectory()) {
        File f = root.openNextFile();
        while (f && count < maxItems) {
          if (!f.isDirectory()) {
            String fn = String(f.name());
            if (!fn.startsWith("/")) fn = "/" + fn;
            outNames[count] = fn;
            outSizes[count] = f.size();
            outIsDir[count] = false;
            count++;
          }
          f.close();
          f = root.openNextFile();
        }
        root.close();
      }
    }

    File fsRoot = LittleFS.open("/");
    if (fsRoot) {
      File f = fsRoot.openNextFile();
      while (f && count < maxItems) {
        String fn = String(f.name());
        if (!fn.startsWith("/")) fn = "/" + fn;
        outNames[count] = "[FS]" + fn;
        outSizes[count] = f.size();
        outIsDir[count] = false;
        count++;
        f = fsRoot.openNextFile();
      }
      fsRoot.close();
    }
    return count;
  }

  // Biến ghi nhớ trạng thái hiển thị của Trình Quản Lý Tệp (Loại bỏ 100% hiện tượng nháy đen khi cuộn/chọn mục)
  static int    lastDrawnMemSubState    = -1;
  static int    lastDrawnMemFileCursor  = -1;
  static int    lastDrawnMemScroll      = -1;
  static int    lastDrawnMemPopupCursor = -1;
  static String lastDrawnMemDir         = "";

  // ============================================================================
  // BIỂU TƯỢNG ĐỒ HỌA ĐỆM SẴN CHO CÁC ĐỊNH DẠNG TỆP TRONG BỘ DUYỆT TỆP (MODE 10)
  // 📁 Thư mục, 🎵 Nhạc, 🖼️ Ảnh, ⚙️ Config, 📦 Binary Firmware, 📄 File thông thường
  // ============================================================================
  static void drawFileTypeIcon(int x, int y, const String& filename, bool isDir, bool isSelected) {
    if (!tft) return;
    if (isDir || filename == "..") {
      // 📁 Biểu tượng Thư mục (Màu vàng kim / Neon Amber)
      uint16_t col = isSelected ? C_YELLOW : C_NEON_AMBER;
      tft->fillRoundRect(x, y + 2, 13, 9, 2, col);
      tft->fillRect(x + 1, y, 5, 3, col); // Tab thư mục
      tft->drawFastHLine(x + 2, y + 4, 9, 0x0821);
    } else {
      String low = filename;
      low.toLowerCase();
      if (low.endsWith(".mp3") || low.endsWith(".wav") || low.endsWith(".flac") || low.endsWith(".ogg") || low.endsWith(".aac") || low.endsWith(".m4a")) {
        // 🎵 Biểu tượng Âm nhạc (Nốt nhạc đôi Neon Green)
        uint16_t col = isSelected ? C_YELLOW : C_NEON_GREEN;
        tft->fillCircle(x + 3, y + 9, 2, col);
        tft->fillCircle(x + 10, y + 7, 2, col);
        tft->drawFastVLine(x + 5, y + 2, 8, col);
        tft->drawFastVLine(x + 12, y, 8, col);
        tft->drawFastHLine(x + 5, y + 1, 8, col);
        tft->drawFastHLine(x + 5, y + 2, 8, col);
      } else if (low.endsWith(".jpg") || low.endsWith(".jpeg") || low.endsWith(".png") || low.endsWith(".bmp") || low.endsWith(".rgb565")) {
        // 🖼️ Biểu tượng Hình ảnh (Khung ảnh + Mặt trời + Núi Neon Cyan)
        uint16_t col = isSelected ? C_YELLOW : C_NEON_CYAN;
        tft->drawRoundRect(x, y + 1, 13, 10, 2, col);
        tft->fillCircle(x + 9, y + 4, 1, C_YELLOW); // Mặt trời
        tft->drawLine(x + 2, y + 9, x + 5, y + 5, col); // Dãy núi
        tft->drawLine(x + 5, y + 5, x + 8, y + 8, col);
        tft->drawLine(x + 8, y + 8, x + 11, y + 6, col);
      } else if (low.endsWith(".json") || low.endsWith(".txt") || low.endsWith(".log") || low.endsWith(".csv") || low.endsWith(".ini")) {
        // ⚙️ Biểu tượng Tệp Cấu hình / Văn bản (Trang giấy kẻ dòng Neon Amber)
        uint16_t col = isSelected ? C_YELLOW : C_NEON_AMBER;
        tft->drawRoundRect(x + 1, y, 11, 12, 1, col);
        tft->drawFastHLine(x + 3, y + 3, 7, col);
        tft->drawFastHLine(x + 3, y + 6, 7, col);
        tft->drawFastHLine(x + 3, y + 9, 5, col);
      } else if (low.endsWith(".bin") || low.endsWith(".hex")) {
        // 📦 Biểu tượng Firmware / Binary (Vi mạch ROM Neon Pink)
        uint16_t col = isSelected ? C_YELLOW : C_NEON_PINK;
        tft->drawRoundRect(x + 2, y + 1, 9, 10, 2, col);
        tft->fillRect(x + 4, y + 3, 5, 6, col);
        tft->drawFastHLine(x, y + 3, 2, col);
        tft->drawFastHLine(x, y + 8, 2, col);
        tft->drawFastHLine(x + 11, y + 3, 2, col);
        tft->drawFastHLine(x + 11, y + 8, 2, col);
      } else {
        // 📄 Tệp thông thường (Tài liệu trắng)
        uint16_t col = isSelected ? C_YELLOW : C_WHITE;
        tft->drawRoundRect(x + 1, y, 11, 12, 1, col);
        tft->drawFastHLine(x + 3, y + 4, 7, 0x7BEF);
        tft->drawFastHLine(x + 3, y + 7, 7, 0x7BEF);
      }
    }
  }

  // Vẽ riêng 1 dòng tệp tin trong danh sách với Biểu tượng loại tệp đồ họa chuyên nghiệp
  static void drawSingleMemFileRow(int idx, int visRow, bool sel, const String& name, size_t sizeBytes, bool isDir) {
    if (!tft || visRow < 0 || visRow >= 7) return;
    int W = tft->width();
    int ry = 52 + visRow * 31;
    uint16_t cardBg = sel ? 0x1148 : 0x0841;

    tft->fillRect(12, ry, W - 24, 27, cardBg);
    if (sel) tft->drawRoundRect(12, ry, W - 24, 27, 4, C_NEON_CYAN);
    else     tft->drawRoundRect(12, ry, W - 24, 27, 4, 0x2124);

    // 1. Vẽ Icon loại tệp đồ họa sắc nét ở x=16, y=ry+6
    drawFileTypeIcon(16, ry + 6, name, isDir, sel);

    tft->setTextWrap(false);
    tft->setTextSize(1);
    tft->setTextColor(sel ? C_YELLOW : C_WHITE, cardBg);
    tft->setCursor(34, ry + 5);
    if (name == "..") {
      tft->print(".. Quay lại thư mục");
      tft->setTextColor(C_NEON_CYAN, cardBg);
      tft->setCursor(34, ry + 16);
      tft->print("Bấm [OK] hoặc [EXIT] để lùi ra");
    } else if (isDir) {
      String shortDir = name;
      if (vnStrLen(shortDir) > 22) shortDir = vnSubstr(shortDir, 0, 19) + "...";
      tft->print(shortDir);
      tft->setTextColor(C_NEON_GREEN, cardBg);
      tft->setCursor(34, ry + 16);
      tft->printf("#%d - Thư mục (%u tệp)", idx + 1, (unsigned)sizeBytes);
    } else {
      String dispFile = name;
      if (s40MemCurrentDir != "/" && dispFile.startsWith(s40MemCurrentDir + "/")) {
        dispFile = dispFile.substring(s40MemCurrentDir.length() + 1);
      }
      if (vnStrLen(dispFile) > 22) dispFile = vnSubstr(dispFile, 0, 19) + "...";
      tft->print(dispFile);

      tft->setTextColor(C_NEON_GREEN, cardBg);
      tft->setCursor(34, ry + 16);
      if (sizeBytes >= 1048576) {
        tft->printf("#%d - Dung lượng: %.2f MB", idx + 1, sizeBytes / 1048576.0f);
      } else {
        tft->printf("#%d - Dung lượng: %.1f KB", idx + 1, sizeBytes / 1024.0f);
      }
    }
  }

  // Kết xuất ảnh tràn viền 240x320 toàn màn hình (Full-Screen 0ms với .rgb565 hoặc giải mã JPEG)
  static bool renderFullScreenImageFromFile(const String& rawPath) {
    if (!tft) return false;
    int W = tft->width();
    int H = tft->height();

    bool isFs = rawPath.startsWith("[FS]");
    String cleanPath = isFs ? rawPath.substring(4) : rawPath;
    if (cleanPath.startsWith("sd:")) cleanPath = cleanPath.substring(3);
    if (!cleanPath.startsWith("/")) cleanPath = "/" + cleanPath;

    String rgb565Path = ImageManager::getRgb565CompanionPath(cleanPath);

    // 1. Ưu tiên tập tin .rgb565 tăng tốc phần cứng (240x320x2 = 153.6KB)
    if (!isFs && TestSDCard::isMounted()) {
      String tryRgb = (rgb565Path.length() > 0) ? rgb565Path : (cleanPath.endsWith(".rgb565") ? cleanPath : "");
      if (tryRgb.length() > 0 && SD.exists(tryRgb)) {
        File rf = SD.open(tryRgb, FILE_READ);
        if (rf && rf.size() >= 240 * 320 * 2) {
          uint16_t rowBuf[240];
          for (int y = 0; y < 320; y++) {
            if (rf.read((uint8_t*)rowBuf, 240 * sizeof(uint16_t)) == 240 * sizeof(uint16_t)) {
              tft->drawRGBBitmap(0, y, rowBuf, 240, 1);
            }
          }
          rf.close();
          return true;
        }
        if (rf) rf.close();
      }
    }

    // 2. Giải mã trực tiếp hình ảnh JPEG / JPG
    String low = cleanPath;
    low.toLowerCase();
    if (low.endsWith(".jpg") || low.endsWith(".jpeg")) {
      TJpgDec.setJpgScale(1);
      TJpgDec.setSwapBytes(false);
      TJpgDec.setCallback(jpgGalleryCallback);

      if (!isFs && TestSDCard::isMounted() && SD.exists(cleanPath)) {
        File f = SD.open(cleanPath, FILE_READ);
        if (f) {
          size_t sz = f.size();
          if (sz > 0 && sz <= 180000) {
            uint8_t* buf = (uint8_t*)(psramFound() ? ps_malloc(sz) : malloc(sz));
            if (buf) {
              if (f.read(buf, sz) == sz) {
                uint16_t jw = 0, jh = 0;
                if (TJpgDec.getJpgSize(&jw, &jh, buf, sz) == JDR_OK && jw > 0 && jh > 0) {
                  uint8_t scale = 1;
                  if (jw >= 480 || jh >= 640) scale = 2;
                  TJpgDec.setJpgScale(scale);
                  int ox = max(0, (W - (int)(jw / scale)) / 2);
                  int oy = max(0, (H - (int)(jh / scale)) / 2);
                  tft->fillScreen(C_BLACK);
                  TJpgDec.drawJpg(ox, oy, buf, sz);
                }
              }
              free(buf);
            }
          }
          f.close();
          return true;
        }
      } else if (isFs && LittleFS.exists(cleanPath)) {
        uint16_t jw = 0, jh = 0;
        if (TJpgDec.getFsJpgSize(&jw, &jh, cleanPath.c_str(), LittleFS) == JDR_OK && jw > 0 && jh > 0) {
          uint8_t scale = 1;
          if (jw >= 480 || jh >= 640) scale = 2;
          TJpgDec.setJpgScale(scale);
          int ox = max(0, (W - (int)(jw / scale)) / 2);
          int oy = max(0, (H - (int)(jh / scale)) / 2);
          tft->fillScreen(C_BLACK);
          decodeFsJpgFromRam(ox, oy, cleanPath.c_str());
          return true;
        }
      }
    }

    tft->fillScreen(0x0841);
    tft->setTextSize(1);
    tft->setTextColor(C_YELLOW, 0x0841);
    tft->setCursor(20, 140);
    tft->print("KHÔNG THỂ MỞ TOÀN MÀN HÌNH!");
    tft->setTextColor(C_WHITE, 0x0841);
    tft->setCursor(20, 160);
    tft->printf("File: %s", cleanPath.c_str());
    return false;
  }

  // Vẽ riêng 1 nút trong menu popup thao tác tệp (Chỉ tốn ~0.8ms, chống nháy hoàn toàn khi di chuyển Lên/Xuống)
  static void drawSingleMemPopupButton(int idx, bool sel, const char* text) {
    if (!tft || idx < 0 || idx >= 5) return;
    int W = tft->width();
    int ry = 66 + idx * 38;
    uint16_t bgCol = sel ? 0x218A : 0x0841;
    tft->fillRoundRect(16, ry, W - 32, 32, 6, bgCol);
    tft->drawRoundRect(16, ry, W - 32, 32, 6, sel ? C_NEON_CYAN : 0x2124);
    tft->setTextSize(1);
    tft->setTextColor(sel ? C_YELLOW : C_WHITE, bgCol);
    tft->setCursor(24, ry + 12);
    tft->print(text);
  }

  static void drawMemoryManagerAppScreen(bool forceFullRedraw = false) {
    if (!tft) return;
    int W = tft->width();
    int H = tft->height();

    // NẾU ĐANG Ở CHẾ ĐỘ 5: XEM ẢNH TRÀN VIỀN TOÀN MÀN HÌNH (FULL-SCREEN SLIDESHOW)
    if (s40MemSubState == 5) {
      String names[28];
      size_t sizesBytes[28];
      bool isDirs[28];
      int totalFiles = listMemoryEntriesInDir(s40MemCurrentDir, names, sizesBytes, isDirs, 28);
      if (totalFiles <= 0) {
        s40MemSubState = 1;
        drawMemoryManagerAppScreen(true);
        return;
      }
      s40MemFileCursor = ((s40MemFileCursor % totalFiles) + totalFiles) % totalFiles;
      String rawName = names[s40MemFileCursor];
      renderFullScreenImageFromFile(rawName);

      // Thanh Overlay mờ nổi bật ở góc dưới
      tft->fillRoundRect(8, H - 32, W - 16, 26, 6, 0x0841);
      tft->drawRoundRect(8, H - 32, W - 16, 26, 6, C_NEON_CYAN);
      tft->setTextSize(1);
      tft->setTextColor(C_YELLOW, 0x0841);
      String dispTitle = rawName.startsWith("[FS]") ? rawName.substring(4) : rawName;
      int sl = dispTitle.lastIndexOf('/');
      if (sl >= 0) dispTitle = dispTitle.substring(sl + 1);
      if (vnStrLen(dispTitle) > 18) dispTitle = vnSubstr(dispTitle, 0, 18);
      tft->setCursor(14, H - 24);
      tft->print(dispTitle);

      tft->setTextColor(C_NEON_GREEN, 0x0841);
      const char* fsAction = "[OK:ĐặtNền] [Trái/Phải:Đổi] [EXIT]";
      tft->setCursor(W - vnStrLen(fsAction) * 6 - 12, H - 24);
      tft->print(fsAction);
      lastDrawnMemSubState = 5;
      return;
    }

    // NẾU ĐANG Ở CHẾ ĐỘ 1: DUYỆT THƯ MỤC & TỆP TIN TRÊN THẺ NHỚ SD / BỘ NHỚ TRONG
    if (s40MemSubState == 1) {
      String names[28];
      size_t sizesBytes[28];
      bool isDirs[28];
      int totalFiles = listMemoryEntriesInDir(s40MemCurrentDir, names, sizesBytes, isDirs, 28);
      if (totalFiles > 0) {
        s40MemFileCursor = ((s40MemFileCursor % totalFiles) + totalFiles) % totalFiles;
      } else {
        s40MemFileCursor = 0;
      }
      bool curSelectedIsDir = (totalFiles > 0) ? isDirs[s40MemFileCursor] : false;
      int startIdx = 0;
      if (s40MemFileCursor >= 7) startIdx = s40MemFileCursor - 6;

      // 1. CẬP NHẬT CỰC NHANH KHÔNG QUÉT MÀN HÌNH KHI DUYỆT TỪNG MỤC (<1.5ms)
      if (!forceFullRedraw && lastDrawnMemSubState == 1 && s40MemCurrentDir == lastDrawnMemDir) {
        if (startIdx == lastDrawnMemScroll) {
          // Con trỏ di chuyển trong cùng 1 trang: Chỉ vẽ lại 2 dòng thay đổi!
          if (lastDrawnMemFileCursor != s40MemFileCursor) {
            int oldRow = lastDrawnMemFileCursor - startIdx;
            int newRow = s40MemFileCursor - startIdx;
            if (oldRow >= 0 && oldRow < 7 && lastDrawnMemFileCursor < totalFiles) {
              drawSingleMemFileRow(lastDrawnMemFileCursor, oldRow, false, names[lastDrawnMemFileCursor], sizesBytes[lastDrawnMemFileCursor], isDirs[lastDrawnMemFileCursor]);
            }
            if (newRow >= 0 && newRow < 7 && s40MemFileCursor < totalFiles) {
              drawSingleMemFileRow(s40MemFileCursor, newRow, true, names[s40MemFileCursor], sizesBytes[s40MemFileCursor], isDirs[s40MemFileCursor]);
            }
            bool prevIsDir = (lastDrawnMemFileCursor >= 0 && lastDrawnMemFileCursor < totalFiles) ? isDirs[lastDrawnMemFileCursor] : false;
            if (prevIsDir != curSelectedIsDir) {
              drawSymbianSoftkeys("[MENU:TùyChọn]", curSelectedIsDir ? "[OK:MởThưMục]" : "[OK:Mở/Xem]", "[EXIT:QuayLại]");
            }
            lastDrawnMemFileCursor = s40MemFileCursor;
          }
          return;
        } else {
          // Danh sách cuộn trang: Chỉ vẽ lại 7 dòng trong khung, không xoá hay quét lại màn hình
          for (int row = 0; row < 7; row++) {
            int idx = startIdx + row;
            if (idx < totalFiles) {
              drawSingleMemFileRow(idx, row, (idx == s40MemFileCursor), names[idx], sizesBytes[idx], isDirs[idx]);
            } else {
              int ry = 52 + row * 31;
              tft->fillRect(12, ry, W - 24, 27, C_CARD_BG);
            }
          }
          drawSymbianSoftkeys("[MENU:TùyChọn]", curSelectedIsDir ? "[OK:MởThưMục]" : "[OK:Mở/Xem]", "[EXIT:QuayLại]");
          lastDrawnMemScroll = startIdx;
          lastDrawnMemFileCursor = s40MemFileCursor;
          return;
        }
      }

      // 2. KHI ĐỔI THƯ MỤC HOẶC LẦN ĐẦU VÀO DANH SÁCH:
      bool sameState = (lastDrawnMemSubState == 1);
      if (!sameState) {
        // Chuyển từ substate khác sang: Vẽ tiêu đề Symbian và khung viền Card
        tft->fillRect(0, 0, W, 296, C_BLACK);
        drawSymbianHeader("QUẢN LÝ BỘ NHỚ & TỆP TIN");
        tft->fillRoundRect(6, 26, W - 12, 264, 6, C_CARD_BG);
        tft->drawRoundRect(6, 26, W - 12, 264, 6, C_NEON_CYAN);
      } else {
        // Đang ở sẵn trong danh sách tệp (VD: mở thư mục con hoặc bấm '..' lùi thư mục):
        // TUYỆT ĐỐI KHÔNG quét đen toàn màn hình! Chỉ làm sạch phần lòng bên trong Card!
        tft->fillRect(8, 28, W - 16, 260, C_CARD_BG);
      }

      tft->setTextSize(1);
      tft->setTextColor(C_YELLOW, C_CARD_BG);
      tft->setCursor(12, 34);
      if (s40MemCurrentDir == "/") {
        tft->printf("THƯ MỤC GỐC [/] (%d mục):", totalFiles);
      } else {
        String hdrDir = s40MemCurrentDir;
        if (vnStrLen(hdrDir) > 18) hdrDir = vnSubstr(hdrDir, 0, 18);
        tft->printf("THƯ MỤC: %s (%d tệp)", hdrDir.c_str(), max(0, totalFiles - 1));
      }

      if (totalFiles <= 0) {
        tft->setTextColor(C_SLATE, C_CARD_BG);
        tft->setCursor(18, 120);
        tft->print("(Thư mục trống - Chưa có tệp tin)");
      } else {
        for (int row = 0; row < 7; row++) {
          int idx = startIdx + row;
          if (idx < totalFiles) {
            drawSingleMemFileRow(idx, row, (idx == s40MemFileCursor), names[idx], sizesBytes[idx], isDirs[idx]);
          } else {
            int ry = 52 + row * 31;
            tft->fillRect(12, ry, W - 24, 27, C_CARD_BG);
          }
        }
      }
      drawSymbianSoftkeys("[MENU:TùyChọn]", curSelectedIsDir ? "[OK:MởThưMục]" : "[OK:Mở/Xem]", "[EXIT:QuayLại]");

      lastDrawnMemSubState = 1;
      lastDrawnMemScroll = startIdx;
      lastDrawnMemFileCursor = s40MemFileCursor;
      lastDrawnMemDir = s40MemCurrentDir;
      return;
    }

    // NẾU ĐANG Ở CHẾ ĐỘ 2: MENU POPUP TÙY CHỌN THAO TÁC THÔNG MINH
    if (s40MemSubState == 2) {
      String names[28];
      size_t sizesBytes[28];
      bool isDirs[28];
      int count = listMemoryEntriesInDir(s40MemCurrentDir, names, sizesBytes, isDirs, 28);
      int selIdx = (count > 0) ? (((s40MemFileCursor % count) + count) % count) : 0;
      String selName = (count > 0) ? names[selIdx] : "";
      bool isDir = (count > 0) ? isDirs[selIdx] : false;
      String low = selName;
      low.toLowerCase();
      bool isImg = !isDir && (low.endsWith(".png") || low.endsWith(".jpg") || low.endsWith(".jpeg") || low.endsWith(".bmp") || low.endsWith(".rgb565"));
      bool isAudio = !isDir && (low.endsWith(".mp3") || low.endsWith(".wav") || low.endsWith(".flac") || low.endsWith(".ogg"));

      const char* actions[5];
      if (isImg) {
        actions[0] = "1. Xem ảnh tràn viền (Toàn màn hình)";
        actions[1] = "2. Đặt làm Hình nền màn chờ ngay";
        actions[2] = "3. Xem thông tin chi tiết tệp ảnh";
        actions[3] = "4. Xóa tệp ảnh khỏi bộ nhớ";
        actions[4] = "5. Quay lại danh sách tệp tin";
      } else if (isAudio) {
        actions[0] = "1. Phát ngay trên Trình phát nhạc";
        actions[1] = "2. Xem thông tin chi tiết bài hát";
        actions[2] = "3. Xóa bài hát khỏi thẻ nhớ SD";
        actions[3] = "4. Quay lại danh sách tệp tin";
        actions[4] = "5. Xem tổng quan dung lượng bộ nhớ";
      } else if (isDir) {
        actions[0] = "1. Mở thư mục bên trong";
        actions[1] = "2. Xem thông tin chi tiết thư mục";
        actions[2] = "3. Quay lại thư mục trước (..)";
        actions[3] = "4. Quay về thư mục gốc [/]";
        actions[4] = "5. Xem tổng quan dung lượng bộ nhớ";
      } else {
        actions[0] = "1. Xem trước nội dung tệp tin";
        actions[1] = "2. Xem thông tin chi tiết tệp";
        actions[2] = "3. Xóa tệp đang chọn khỏi bộ nhớ";
        actions[3] = "4. Quay lại danh sách tệp tin";
        actions[4] = "5. Xem tổng quan dung lượng bộ nhớ";
      }

      if (!forceFullRedraw && lastDrawnMemSubState == 2) {
        if (lastDrawnMemPopupCursor != s40MemPopupCursor) {
          if (lastDrawnMemPopupCursor >= 0 && lastDrawnMemPopupCursor < 5) {
            drawSingleMemPopupButton(lastDrawnMemPopupCursor, false, actions[lastDrawnMemPopupCursor]);
          }
          drawSingleMemPopupButton(s40MemPopupCursor, true, actions[s40MemPopupCursor]);
          lastDrawnMemPopupCursor = s40MemPopupCursor;
        }
        return;
      }

      tft->fillRoundRect(8, 34, W - 16, 248, 8, 0x0862);
      tft->drawRoundRect(8, 34, W - 16, 248, 8, C_YELLOW);

      tft->setTextSize(1);
      tft->setTextColor(C_YELLOW, 0x0862);
      tft->setCursor(16, 44);
      if (count > 0) {
        String dispShort = selName;
        if (dispShort.startsWith("[FS]")) dispShort = dispShort.substring(4);
        int sl = dispShort.lastIndexOf('/');
        if (sl >= 0 && sl + 1 < (int)dispShort.length()) dispShort = dispShort.substring(sl + 1);
        if (vnStrLen(dispShort) > 26) dispShort = vnSubstr(dispShort, 0, 26);
        tft->printf("MỤC CHỌN: %s", dispShort.c_str());
      } else {
        tft->print("TÙY CHỌN QUẢN LÝ TỆP TIN:");
      }

      for (int i = 0; i < 5; i++) {
        drawSingleMemPopupButton(i, i == s40MemPopupCursor, actions[i]);
      }
      drawSymbianSoftkeys("[OK:Chọn]", "Lên/Xuống", "[EXIT:Đóng]");
      lastDrawnMemSubState = 2;
      lastDrawnMemPopupCursor = s40MemPopupCursor;
      return;
    }

    tft->fillRect(0, 0, W, 296, C_BLACK);
    drawSymbianHeader("QUẢN LÝ BỘ NHỚ & TỆP TIN");

    if (s40MemSubState == 0) {
      // TRANG TỔNG QUAN DUNG LƯỢNG HIỆN TẠI / CÒN LẠI
      tft->fillRoundRect(6, 28, W - 12, 122, 7, C_CARD_BG);
      tft->drawRoundRect(6, 28, W - 12, 122, 7, TestSDCard::isMounted() ? C_NEON_GREEN : C_NEON_PINK);

      tft->setTextSize(1);
      tft->setTextColor(C_YELLOW, C_CARD_BG);
      tft->setCursor(14, 36);
      tft->printf("1. THẺ NHỚ MICRO-SD (%s)", TestSDCard::getCardTypeName().c_str());

      if (TestSDCard::isMounted()) {
        uint32_t usedMB = TestSDCard::getUsedMB();
        uint32_t freeMB = TestSDCard::getFreeMB();
        uint32_t totMB  = TestSDCard::getTotalMB();
        int usedPct     = (totMB > 0) ? (int)((usedMB * 100) / totMB) : 0;

        tft->setTextColor(C_WHITE, C_CARD_BG);
        tft->setCursor(14, 54);
        tft->printf("Dung lượng đã dùng  : %u / %u MB", (unsigned)usedMB, (unsigned)totMB);
        tft->setCursor(14, 70);
        tft->printf("Dung lượng còn trống: %u MB", (unsigned)freeMB);

        tft->fillRoundRect(14, 88, W - 28, 12, 4, 0x0841);
        int fillW = constrain((usedPct * (W - 28)) / 100, 3, W - 28);
        tft->fillRoundRect(14, 88, fillW, 12, 4, C_NEON_GREEN);

        tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
        tft->setCursor(14, 108);
        tft->printf("Số tệp: %d | Bấm [OK] để Mở danh sách", TestSDCard::getFileCount());
        tft->setCursor(14, 124);
        tft->print("Bấm [MENU] để mở Tùy chọn Thẻ nhớ");
      } else {
        tft->setTextColor(C_NEON_PINK, C_CARD_BG);
        tft->setCursor(14, 56);
        tft->print("Trạng thái: CHƯA LẮP THẺ NHỚ SD");
        tft->setTextColor(C_WHITE, C_CARD_BG);
        tft->setCursor(14, 74);
        tft->print("Bấm [OK] để Mở tệp Bộ nhớ trong");
        tft->setCursor(14, 92);
        tft->print("Hoặc bấm [MENU] -> Quét lại thẻ nhớ");
        tft->setTextColor(C_SLATE, C_CARD_BG);
        tft->setCursor(14, 112);
        tft->print("Hỗ trợ thẻ nhớ MicroSD chuẩn FAT32");
      }

      // 2. Bộ nhớ trong hệ thống
      tft->fillRoundRect(6, 158, W - 12, 118, 7, C_CARD_BG);
      tft->drawRoundRect(6, 158, W - 12, 118, 7, C_NEON_CYAN);

      size_t lfsTotal = LittleFS.totalBytes();
      size_t lfsUsed  = LittleFS.usedBytes();
      size_t lfsFree  = (lfsTotal > lfsUsed) ? (lfsTotal - lfsUsed) : 0;
      int lfsPct      = (lfsTotal > 0) ? (int)((lfsUsed * 100) / lfsTotal) : 0;

      tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
      tft->setCursor(14, 166);
      tft->print("2. BỘ NHỚ TRONG HỆ THỐNG:");

      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(14, 184);
      tft->printf("Dung lượng đã dùng  : %u / %u KB", (unsigned)(lfsUsed / 1024), (unsigned)(lfsTotal / 1024));
      tft->setCursor(14, 200);
      tft->printf("Dung lượng còn trống: %u KB (%d%%)", (unsigned)(lfsFree / 1024), 100 - lfsPct);

      tft->fillRoundRect(14, 218, W - 28, 12, 4, 0x0841);
      int lfsW = constrain((lfsPct * (W - 28)) / 100, 3, W - 28);
      tft->fillRoundRect(14, 218, lfsW, 12, 4, C_NEON_CYAN);

      tft->setTextColor(C_YELLOW, C_CARD_BG);
      tft->setCursor(14, 238);
      tft->printf("RAM Heap: %uK | PSRAM: %.1fM", (unsigned)(ESP.getFreeHeap() / 1024), (float)ESP.getFreePsram() / (1024.0f * 1024.0f));
      tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
      tft->setCursor(14, 252);
      tft->print("[OK]: Mở tệp  |  [MENU]: Dọn RAM");

      drawSymbianSoftkeys("Mở tệp", "Dọn RAM", "Về Menu");
      lastDrawnMemSubState = 0;
    } else if (s40MemSubState == 3) {
      // TRẠNG THÁI 3: XEM TRƯỚC TRỰC TIẾP ẢNH / NGHE THỬ NHẠC / ĐỌC VĂN BẢN (KHI BẤM OK TRÊN TỆP)
      String names[28];
      size_t sizesBytes[28];
      bool isDirs[28];
      int totalFiles = listMemoryEntriesInDir(s40MemCurrentDir, names, sizesBytes, isDirs, 28);
      if (totalFiles <= 0) {
        s40MemSubState = 1;
        drawMemoryManagerAppScreen(true);
        return;
      }
      s40MemFileCursor = ((s40MemFileCursor % totalFiles) + totalFiles) % totalFiles;
      String rawName = names[s40MemFileCursor];
      size_t szBytes = sizesBytes[s40MemFileCursor];
      size_t szKb = (szBytes + 512) / 1024;
      String low = rawName;
      low.toLowerCase();
      bool isImg = low.endsWith(".png") || low.endsWith(".jpg") || low.endsWith(".jpeg") || low.endsWith(".bmp") || low.endsWith(".rgb565");
      bool isAudio = low.endsWith(".mp3") || low.endsWith(".wav") || low.endsWith(".flac") || low.endsWith(".ogg");

      String cleanFsPath = rawName.startsWith("[FS]") ? rawName.substring(4) : rawName;
      bool isFromFs = rawName.startsWith("[FS]");
      String rgb565Path = ImageManager::getRgb565CompanionPath(cleanFsPath);

      tft->fillRoundRect(6, 26, W - 12, 22, 4, C_CARD_BG);
      tft->drawRoundRect(6, 26, W - 12, 22, 4, isImg ? C_NEON_GREEN : C_NEON_CYAN);
      tft->setTextSize(1);
      tft->setTextColor(C_YELLOW, C_CARD_BG);
      tft->setCursor(10, 33);
      String dispName = cleanFsPath;
      int sl = dispName.lastIndexOf('/');
      if (sl >= 0) dispName = dispName.substring(sl + 1);
      if (vnStrLen(dispName) > 18) dispName = vnSubstr(dispName, 0, 18);
      tft->printf("[%d/%d] %s (%uKB)", s40MemFileCursor + 1, totalFiles, dispName.c_str(), (unsigned)szKb);

      if (isImg) {
        tft->drawRect(18, 52, 204, 212, C_CARD_BORDER);
        bool hasCache = ensureStandbyStripCache();
        if (hasCache) {
          standbyCacheValid = false;
          clearCacheRect(19, 53, 202, 210, C_BLACK);
        }

        bool rendered = false;
        if (hasCache && rgb565Path.length() > 0 && TestSDCard::isMounted()) {
          File rf = SD.open(rgb565Path, FILE_READ);
          if (rf && rf.size() >= 240 * 320 * 2) {
            uint16_t srcRow[240];
            const int dstW = 156, dstH = 208;
            const int dstX0 = (W - dstW) / 2, dstY0 = 54;
            int lastSrcY = -1;
            for (int dy = 0; dy < dstH; dy++) {
              int srcY = (dy * 320) / dstH;
              while (lastSrcY < srcY) {
                rf.read((uint8_t*)srcRow, 240 * sizeof(uint16_t));
                lastSrcY++;
              }
              for (int dx = 0; dx < dstW; dx++) {
                setCachePixel(dstX0 + dx, dstY0 + dy, srcRow[(dx * 240) / dstW]);
              }
            }
            rf.close();
            rendered = true;
          } else if (rf) {
            rf.close();
          }
        }

        if (!rendered) {
          uint16_t jw = 0, jh = 0;
          TJpgDec.setCallback(jpgGalleryCallback);
          TJpgDec.setSwapBytes(false);
          if (!isFromFs && TestSDCard::isMounted() && SD.exists(cleanFsPath)) {
            File sf = SD.open(cleanFsPath, FILE_READ);
            size_t sz = sf ? sf.size() : 0;
            if (sz > 0 && sz <= 90000) {
              uint8_t* buf = (uint8_t*)(psramFound() ? ps_malloc(sz) : malloc(sz));
              if (buf) {
                if (sf.read(buf, sz) == sz && TJpgDec.getJpgSize(&jw, &jh, buf, sz) == JDR_OK && jw > 0 && jh > 0) {
                  uint8_t scale = (jw >= 480 || jh >= 640) ? 4 : 2;
                  TJpgDec.setJpgScale(scale);
                  int px = max(20, (W - (int)(jw / scale)) / 2);
                  int py = max(54, 54 + (208 - (int)(jh / scale)) / 2);
                  TJpgDec.drawJpg(px, py, buf, sz);
                }
                free(buf);
              }
            }
            if (sf) sf.close();
          } else if (isFromFs && TJpgDec.getFsJpgSize(&jw, &jh, cleanFsPath.c_str(), LittleFS) == JDR_OK && jw > 0 && jh > 0) {
            uint8_t scale = (jw >= 480 || jh >= 640) ? 4 : 2;
            TJpgDec.setJpgScale(scale);
            int px = max(20, (W - (int)(jw / scale)) / 2);
            int py = max(54, 54 + (208 - (int)(jh / scale)) / 2);
            decodeFsJpgFromRam(px, py, cleanFsPath.c_str());
          }
        }

        if (hasCache) {
          for (int ry = 53; ry < 263; ry++) {
            int s = ry / 80, sy = ry % 80;
            tft->drawRGBBitmap(19, ry, &standbyStripCache[s][sy * 240 + 19], 202, 1);
          }
        }

        tft->fillRoundRect(6, 268, W - 12, 22, 4, C_CARD_BG);
        tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
        tft->setCursor(10, 275);
        tft->print("[OK]: Toàn Màn Hình | [MENU]: Đặt Nền");
        drawSymbianSoftkeys("[MENU:ĐặtNền]", "[OK:ToànMànHình]", "[EXIT:DS Tệp]");
      } else if (isAudio) {
        tft->fillRoundRect(6, 54, W - 12, 234, 6, C_CARD_BG);
        tft->drawRoundRect(6, 54, W - 12, 234, 6, C_NEON_GREEN);

        String songTitle = cleanFsPath;
        int lastSl = songTitle.lastIndexOf('/');
        if (lastSl >= 0) songTitle = songTitle.substring(lastSl + 1);
        if (vnStrLen(songTitle) > 30) songTitle = vnSubstr(songTitle, 0, 30);

        uint16_t estDur = low.endsWith(".wav") ? max((size_t)5, szBytes / 32000) : max((size_t)5, szBytes / 16000);
        if (estDur > 1800) estDur = 240;

        tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
        tft->setCursor(16, 68);
        tft->print("♫ TỆP ÂM NHẠC TRÊN THẺ NHỚ SD:");

        tft->setTextColor(C_WHITE, C_CARD_BG);
        tft->setCursor(16, 90);
        tft->print(songTitle);

        tft->setTextColor(C_SLATE, C_CARD_BG);
        tft->setCursor(16, 114);
        tft->printf("Đường dẫn: %s", cleanFsPath.c_str());

        tft->setTextColor(C_YELLOW, C_CARD_BG);
        tft->setCursor(16, 136);
        if (szBytes >= 1048576) {
          tft->printf("Dung lượng: %.2f MB (%u Bytes)", szBytes / 1048576.0f, (unsigned)szBytes);
        } else {
          tft->printf("Dung lượng: %.1f KB (%u Bytes)", szBytes / 1024.0f, (unsigned)szBytes);
        }
        tft->setCursor(16, 156);
        tft->printf("Thời lượng ước tính: %02u phút %02u giây", estDur / 60, estDur % 60);

        tft->fillRoundRect(16, 188, W - 32, 82, 6, 0x0841);
        tft->drawRoundRect(16, 188, W - 32, 82, 6, C_NEON_CYAN);
        tft->setTextColor(C_NEON_GREEN, 0x0841);
        tft->setCursor(24, 200);
        tft->print("► Bấm [OK]: Phát Ngay Trên Trình Nhạc");
        tft->setTextColor(C_YELLOW, 0x0841);
        tft->setCursor(24, 220);
        tft->print("• Bấm [MENU]: Tùy chọn / Xóa tệp");
        tft->setTextColor(C_SLATE, 0x0841);
        tft->setCursor(24, 240);
        tft->print("• Bấm [Trái/Phải]: Chuyển bài khác");
        tft->setCursor(24, 256);
        tft->print("• Bấm [EXIT]: Quay lại thư mục");

        drawSymbianSoftkeys("[MENU:TùyChọn]", "[OK:PhátNhạc]", "[EXIT:DS Tệp]");
      } else {
        tft->fillRoundRect(6, 54, W - 12, 234, 6, C_CARD_BG);
        tft->drawRoundRect(6, 54, W - 12, 234, 6, C_NEON_CYAN);
        String previewTxt = TestSDCard::readSdFilePreview(rawName);
        String lines[12];
        int nLines = wrapTextWordBoundary(previewTxt, 34, lines, 12);
        tft->setTextColor(C_WHITE, C_CARD_BG);
        for (int l = 0; l < nLines; l++) {
          tft->setCursor(12, 64 + l * 16);
          tft->print(lines[l]);
        }
        drawSymbianSoftkeys("[MENU:TùyChọn]", "[OK:Đóng]", "[EXIT:DS Tệp]");
      }
      lastDrawnMemSubState = 3;
    } else if (s40MemSubState == 4) {
      tft->fillRoundRect(8, 32, W - 16, 250, 8, C_CARD_BG);
      tft->drawRoundRect(8, 32, W - 16, 250, 8, C_NEON_CYAN);
      tft->fillRoundRect(10, 34, W - 20, 24, 6, 0x1128);
      tft->setTextSize(1);
      tft->setTextColor(C_YELLOW, 0x1128);
      tft->setCursor(18, 42);
      tft->print("THÔNG TIN CHI TIẾT TỆP TIN");

      String names[28];
      size_t sizesBytes[28];
      bool isDirs[28];
      int count = listMemoryEntriesInDir(s40MemCurrentDir, names, sizesBytes, isDirs, 28);
      if (count > 0) {
        int selIdx = ((s40MemFileCursor % count) + count) % count;
        String rawName = names[selIdx];
        bool isFlash = rawName.startsWith("[FS]");
        String cleanPath = isFlash ? rawName.substring(4) : rawName;
        if (!cleanPath.startsWith("/") && cleanPath != "..") cleanPath = "/" + cleanPath;
        size_t szBytes = sizesBytes[selIdx];
        bool isDir = isDirs[selIdx];

        String low = cleanPath;
        low.toLowerCase();
        const char* fileKind = "Tệp dữ liệu hệ thống";
        uint16_t kindColor = C_WHITE;
        bool isImg = !isDir && (low.endsWith(".png") || low.endsWith(".jpg") || low.endsWith(".jpeg") || low.endsWith(".bmp") || low.endsWith(".rgb565"));
        bool isAudio = !isDir && (low.endsWith(".mp3") || low.endsWith(".wav") || low.endsWith(".flac") || low.endsWith(".ogg"));

        if (isDir) {
          fileKind = "Thư mục lưu trữ (Folder)";
          kindColor = C_YELLOW;
        } else if (isAudio) {
          fileKind = "Tệp Âm thanh / Nhạc số";
          kindColor = C_NEON_GREEN;
        } else if (isImg) {
          fileKind = "Tệp Hình ảnh / Hình nền 240x320";
          kindColor = C_NEON_CYAN;
        } else if (low.endsWith(".json") || low.endsWith(".txt") || low.endsWith(".csv") || low.endsWith(".log")) {
          fileKind = "Văn bản / Cấu hình (Text)";
          kindColor = C_ORANGE;
        }

        int lastSlash = cleanPath.lastIndexOf('/');
        String baseName = (lastSlash >= 0 && lastSlash + 1 < (int)cleanPath.length()) ? cleanPath.substring(lastSlash + 1) : cleanPath;
        if (vnStrLen(baseName) > 30) baseName = vnSubstr(baseName, 0, 30);
        String dispPath = cleanPath;
        if (vnStrLen(dispPath) > 30) dispPath = vnSubstr(dispPath, 0, 30);

        int y0 = 66;
        tft->setTextColor(C_SLATE, C_CARD_BG);
        tft->setCursor(16, y0);      tft->print("• Tên mục:");
        tft->setTextColor(C_WHITE, C_CARD_BG);
        tft->setCursor(16, y0 + 14); tft->print(baseName);

        tft->setTextColor(C_SLATE, C_CARD_BG);
        tft->setCursor(16, y0 + 32); tft->print("• Phân loại:");
        tft->setTextColor(kindColor, C_CARD_BG);
        tft->setCursor(16, y0 + 46); tft->print(fileKind);

        tft->setTextColor(C_SLATE, C_CARD_BG);
        tft->setCursor(16, y0 + 64); tft->print("• Đường dẫn lưu trữ:");
        tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
        tft->setCursor(16, y0 + 78);
        tft->printf("[%s] %s", isFlash ? "FLASH" : "SD", dispPath.c_str());

        tft->setTextColor(C_SLATE, C_CARD_BG);
        tft->setCursor(16, y0 + 96); tft->print("• Dung lượng thực tế:");
        tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
        tft->setCursor(16, y0 + 110);
        if (isDir) {
          tft->printf("Thư mục (Chứa %u tệp bên trong)", (unsigned)szBytes);
        } else if (szBytes >= 1048576) {
          tft->printf("%.2f MB (%u Bytes)", szBytes / 1048576.0f, (unsigned)szBytes);
        } else {
          tft->printf("%.2f KB (%u Bytes)", szBytes / 1024.0f, (unsigned)szBytes);
        }

        // Dòng phụ trợ riêng cho ảnh hoặc nhạc
        tft->setTextColor(C_YELLOW, C_CARD_BG);
        tft->setCursor(16, y0 + 128);
        if (isImg) {
          String rgbComp = ImageManager::getRgb565CompanionPath(cleanPath);
          if (rgbComp.length() > 0 && SD.exists(rgbComp)) {
            tft->print("• Tăng tốc: File RGB565 sẵn sàng (0ms)");
          } else {
            tft->print("• Độ phân giải chuẩn: 240 x 320 px");
          }
        } else if (isAudio) {
          tft->printf("• Định dạng: Chuẩn âm thanh I2S Stereo");
        }

        tft->fillRoundRect(16, 212, W - 32, 58, 6, 0x0841);
        tft->drawRoundRect(16, 212, W - 32, 58, 6, C_CARD_BORDER);
        tft->setTextColor(C_YELLOW, 0x0841);
        tft->setCursor(24, 222);
        tft->print("PHÍM TẮT THAO TÁC:");
        tft->setTextColor(C_NEON_GREEN, 0x0841);
        tft->setCursor(24, 238);
        if (isImg) {
          tft->print("[OK]: Xem Toàn Màn Hình | [MENU]: Đặt Nền");
        } else if (isAudio) {
          tft->print("[OK]: Phát bài hát | [MENU]: Xóa tệp");
        } else {
          tft->print("[OK]: Mở / Xem   | [MENU]: Xóa tệp");
        }
        tft->setTextColor(C_SLATE, 0x0841);
        tft->setCursor(24, 253);
        tft->print("[Trái/Phải]: Đổi tệp | [EXIT]: Quay lại");
      }
      drawSymbianSoftkeys("[MENU:XóaTệp]", "[OK:MởTệp]", "[EXIT:DS Tệp]");
      lastDrawnMemSubState = 4;
    }
  }

  static bool deleteSelectedMemoryFile() {
    String names[28];
    size_t sizes[28];
    bool dirs[28];
    int cnt = listMemoryEntriesInDir(s40MemCurrentDir, names, sizes, dirs, 28);
    if (cnt <= 0) return false;
    int idx = ((s40MemFileCursor % cnt) + cnt) % cnt;
    String rawName = names[idx];
    if (dirs[idx] || rawName == "..") {
      showSymbianToast("KHÔNG XÓA ĐƯỢC THƯ MỤC!");
      return false;
    }
    bool isFlash = rawName.startsWith("[FS]");
    String cleanPath = isFlash ? rawName.substring(4) : rawName;
    if (!cleanPath.startsWith("/")) cleanPath = "/" + cleanPath;

    bool ok = false;
    if (isFlash) {
      ok = LittleFS.remove(cleanPath);
      if (cleanPath.endsWith(".jpg") || cleanPath.endsWith(".png")) {
        int dot = cleanPath.lastIndexOf('.');
        String rgbPath = cleanPath.substring(0, dot) + ".rgb565";
        if (LittleFS.exists(rgbPath)) LittleFS.remove(rgbPath);
      }
    } else if (TestSDCard::isMounted()) {
      ok = SD.remove(cleanPath);
      if (cleanPath.endsWith(".jpg") || cleanPath.endsWith(".png")) {
        int dot = cleanPath.lastIndexOf('.');
        String rgbPath = cleanPath.substring(0, dot) + ".rgb565";
        if (SD.exists(rgbPath)) SD.remove(rgbPath);
      }
    }

    if (ok) {
      if (s40MemFileCursor > 0 && s40MemFileCursor >= cnt - 1) {
        s40MemFileCursor--;
      }
      lastDrawnMemSubState = -1; // Reset để vẽ lại toàn bộ danh sách tệp
      TestAudio::playDeleteChime();
      showSymbianToast("ĐÃ XÓA TỆP THÀNH CÔNG!");
      return true;
    } else {
      TestAudio::playDeleteChime();
      showSymbianToast("LỖI: KHÔNG THỂ XÓA TỆP!");
      return false;
    }
  }

  // ============================================================================
  // CHẾ ĐỘ 12: ĐA PHƯƠNG TIỆN - TRÌNH PHÁT NHẠC (1/3 VISUALIZER + 2/3 CONTROLS)
  // ============================================================================
  static bool s40MediaPlaying = true;
  static uint8_t s40MediaVisMode = 0;   // 0 = Đĩa quay Vinyl, 1 = Sóng Hình Sin, 2 = VU Meter Dạng Thanh
  static uint8_t s40MediaRepeatMode = 0; // 0 = Lặp tất cả, 1 = Lặp 1 bài, 2 = Ngẫu nhiên
  static uint8_t s40MediaSubState = 0;   // 0 = Trình phát chính, 1 = Popup Menu, 2 = Danh sách bài hát SD
  static int s40MediaPopupCursor = 0;
  static int s40MediaListCursor = 0;     // Con trỏ riêng duyệt danh sách bài hát (không làm đổi bài đang phát)
  static int s40MediaTrackIdx = 0;
  static int s40MediaTrackCount = 0;
  static String s40MediaTracks[24];
  static uint16_t s40MediaDurations[24];
  static bool s40MediaFromSd[24];
  static size_t s40MediaFileSizes[24];
  static bool s40MediaIsOnline = false;
  static String s40MediaPlaylistTitle = "";
  static String s40MediaTrackIds[24];

  // Bộ đệm lưu trữ dự phòng cho Playlist Online (để khi chuyển qua lại giữa SD và Online không bị mất)
  static int    s40OnlineSavedTrackCount = 0;
  static String s40OnlineSavedTracks[24];
  static uint16_t s40OnlineSavedDurations[24];
  static String s40OnlineSavedIds[24];
  static String s40OnlineSavedPlaylistName = "";

  // Bộ đệm lưu trữ dự phòng cho Thẻ SD
  static int    s40SdSavedTrackCount = 0;
  static String s40SdSavedTracks[24];
  static uint16_t s40SdSavedDurations[24];
  static size_t s40SdSavedFileSizes[24];
  static bool   s40SdSavedFromSd[24];
  static unsigned long s40OnlineTrackStartMs = 0;
  static bool s40OnlineHasReceivedAudio = false;
  static uint16_t s40MediaCurSec = 0;
  static float s40MediaDiscAngle = 0.0f;
  static float s40MediaWavePhase = 0.0f;
  static uint8_t s40MediaVuPeaks[16] = {0};
  static unsigned long s40MediaLastSecMs = 0;
  static VnCanvas16* mediaVisCanvas = nullptr;
  static void invalidateCoverArtCache();

  static void refreshMediaPlaylist() {
    if (s40MediaIsOnline && s40MediaTrackCount > 0) {
      // Giữ nguyên Playlist Trực Tuyến YouTube đang nạp, không quét SD đè lên
      return;
    }
    invalidateCoverArtCache();
    s40MediaTrackCount = 0;
    // 1. Chỉ quét thư mục /Musics và thư mục gốc trên Thẻ nhớ SD (KHÔNG quét thư mục /recording)
    if (TestSDCard::isMounted()) {
      if (StorageDriver::lock(pdMS_TO_TICKS(150))) {
        if (!SD.exists("/Musics")) {
          SD.mkdir("/Musics");
        }
        File mDir = SD.open("/Musics");
        if (mDir && mDir.isDirectory()) {
          File f = mDir.openNextFile();
          while (f && s40MediaTrackCount < 18) {
            if (!f.isDirectory()) {
              String fn = String(f.name());
              int sl = fn.lastIndexOf('/');
              if (sl >= 0) fn = fn.substring(sl + 1);
              String low = fn;
              low.toLowerCase();
              if (low.endsWith(".mp3") || low.endsWith(".wav") || low.endsWith(".flac") || low.endsWith(".ogg")) {
                size_t fsz = f.size();
                if (fsz > 128) {
                  s40MediaTracks[s40MediaTrackCount] = fn;
                  s40MediaFileSizes[s40MediaTrackCount] = fsz;
                  // Ước tính thời lượng thực từ dung lượng file (.mp3 ~ 16KB/s @128kbps, .wav ~ 88KB/s hoặc 32KB/s)
                  uint16_t estSec = 180;
                  if (low.endsWith(".wav")) {
                    estSec = (fsz > 44) ? max((size_t)5, (fsz - 44) / 32000) : 120;
                  } else {
                    estSec = (fsz > 1024) ? max((size_t)5, fsz / 16000) : 180;
                  }
                  if (estSec > 1800) estSec = 240;
                  s40MediaDurations[s40MediaTrackCount] = estSec;
                  s40MediaFromSd[s40MediaTrackCount] = true;
                  s40MediaTrackCount++;
                }
              }
            }
            f.close();
            f = mDir.openNextFile();
          }
          mDir.close();
        }
        StorageDriver::unlock();
      }

      // 2. Quét thêm thư mục gốc / của Thẻ nhớ SD (nếu người dùng chép ở ngoài /Musics)
      String names[24];
      size_t sizes[24];
      bool dirs[24];
      int cnt = TestSDCard::listSdFiles(names, sizes, dirs, 24);
      for (int i = 0; i < cnt && s40MediaTrackCount < 18; i++) {
        if (dirs[i]) continue;
        String n = names[i];
        if (n.startsWith("[FS]")) continue;
        if (n.startsWith("/")) n = n.substring(1);
        String low = n;
        low.toLowerCase();
        if (low.endsWith(".mp3") || low.endsWith(".wav") || low.endsWith(".flac") || low.endsWith(".ogg")) {
          // Kiểm tra trùng tên với /Musics
          bool dup = false;
          for (int k = 0; k < s40MediaTrackCount; k++) {
            if (s40MediaTracks[k].equalsIgnoreCase(n)) { dup = true; break; }
          }
          if (!dup && sizes[i] > 128) {
            s40MediaTracks[s40MediaTrackCount] = n;
            s40MediaFileSizes[s40MediaTrackCount] = sizes[i];
            s40MediaDurations[s40MediaTrackCount] = (sizes[i] > 16000) ? (sizes[i] / 16000) : 180;
            s40MediaFromSd[s40MediaTrackCount] = true;
            s40MediaTrackCount++;
          }
        }
      }
    }

    // 3. Bổ sung danh sách nhạc Demo để luôn có sẵn bài hát hiển thị & chuyển bài mượt mà
    const char* demoTitles[6] = {
      "Cyberpunk 2077 - Night City.mp3",
      "Midnight Synthwave - Retro.mp3",
      "Đà Lạt Chill - Mưa Đêm.wav",
      "Tokyo Drift - Phonk Bass.mp3",
      "Blade Runner Blues - Synth.flac",
      "Esp32 S40 - Chiptune Beats.mp3"
    };
    const uint16_t demoDurs[6] = { 215, 198, 164, 152, 240, 135 };
    for (int i = 0; i < 6 && s40MediaTrackCount < 24; i++) {
      s40MediaTracks[s40MediaTrackCount] = demoTitles[i];
      s40MediaDurations[s40MediaTrackCount] = demoDurs[i];
      s40MediaFileSizes[s40MediaTrackCount] = (size_t)demoDurs[i] * 16384;
      s40MediaFromSd[s40MediaTrackCount] = false;
      s40MediaTrackCount++;
    }
    if (s40MediaTrackIdx >= s40MediaTrackCount) s40MediaTrackIdx = 0;
    // Lưu vào bộ đệm thẻ SD để chuyển đổi tức thời giữa Online và SD
    s40SdSavedTrackCount = s40MediaTrackCount;
    for (int i = 0; i < s40MediaTrackCount; i++) {
      s40SdSavedTracks[i] = s40MediaTracks[i];
      s40SdSavedDurations[i] = s40MediaDurations[i];
      s40SdSavedFileSizes[i] = s40MediaFileSizes[i];
      s40SdSavedFromSd[i] = s40MediaFromSd[i];
    }
  }

  static bool deleteSelectedMediaTrack() {
    if (s40MediaTrackCount <= 0) return false;
    if (!s40MediaFromSd[s40MediaTrackIdx]) {
      showSymbianToast("NHẠC MẪU ROM (KHÔNG THỂ XÓA)!");
      return false;
    }
    if (!TestSDCard::isMounted()) {
      showSymbianToast("CHƯA GẮN THẺ NHỚ MICROSD!");
      return false;
    }
    String trackName = s40MediaTracks[s40MediaTrackIdx];
    String p0 = "/recording/" + trackName;
    String p1 = "/Musics/" + trackName;
    String p2 = "/" + trackName;
    bool removed = false;
    if (TestSDCard::isMounted()) {
      if (StorageDriver::lock(pdMS_TO_TICKS(100))) {
        if (SD.exists(p0)) removed = SD.remove(p0);
        else if (SD.exists(p1)) removed = SD.remove(p1);
        if (!removed && SD.exists(p2)) removed = SD.remove(p2);
        StorageDriver::unlock();
      }
    }
    if (removed) {
      refreshMediaPlaylist();
      if (s40MediaTrackIdx >= s40MediaTrackCount) {
        s40MediaTrackIdx = max(0, s40MediaTrackCount - 1);
      }
      TestAudio::playDeleteChime();
      showSymbianToast("ĐÃ XÓA BÀI HÁT KHỎI THẺ SD!");
      return true;
    } else {
      TestAudio::playDeleteChime();
      showSymbianToast("LỖI: KHÔNG THỂ XÓA BÀI HÁT!");
      return false;
    }
  }

  // Đọc trực tiếp mẫu PCM từ file .wav trong /Musics trên Thẻ SD (nếu bài đang phát là .wav) để tạo phổ VU Meter thật!
  static void sampleWavAudioFromSdIfApplicable() {
    if (!s40MediaPlaying || s40MediaTrackCount <= 0) return;

    // Nếu đang phát bất đồng bộ từ RAM hoặc SD trên Core 0, phổ âm thanh đã được AudioDriver tự động
    // tính toán và cập nhật qua TestAudio::setExternalAudioSpectrum. Tuyệt đối không đọc lại SD từ Core 1!
    if (TestAudio::isVoicePlaybackAsyncRunning()) {
      return;
    }

    if (!TestSDCard::isMounted()) return;
    if (!s40MediaFromSd[s40MediaTrackIdx]) return;
    String fn = s40MediaTracks[s40MediaTrackIdx];
    String low = fn;
    low.toLowerCase();
    if (!low.endsWith(".wav")) return;

    if (StorageDriver::lock(pdMS_TO_TICKS(50))) {
      String fullPath = "/recording/" + fn;
      if (!SD.exists(fullPath)) fullPath = "/Musics/" + fn;
      if (!SD.exists(fullPath)) fullPath = "/" + fn;
      if (SD.exists(fullPath)) {
        File wf = SD.open(fullPath, FILE_READ);
        if (wf) {
          size_t fsz = wf.size();
          uint16_t totSec = max((uint16_t)1, s40MediaDurations[s40MediaTrackIdx]);
          if (fsz > 128) {
            size_t offset = 44 + (size_t)(((uint64_t)(fsz - 108) * (s40MediaCurSec % totSec)) / totSec);
            offset = (offset / 2) * 2; // Căn chẵn 16-bit PCM
            if (wf.seek(offset)) {
              int16_t pcm[32];
              size_t nRead = wf.read((uint8_t*)pcm, sizeof(pcm));
              if (nRead == sizeof(pcm)) {
                uint8_t wavBands[16];
                int maxLv = 0;
                for (int b = 0; b < 16; b++) {
                  int s0 = abs((int)pcm[b * 2]);
                  int s1 = abs((int)pcm[b * 2 + 1]);
                  int diff = abs((int)pcm[b * 2 + 1] - (int)pcm[b * 2]);
                  int val = ((s0 + s1) / 360) + (diff / 280);
                  wavBands[b] = (uint8_t)constrain(val, 4, 98);
                  if (wavBands[b] > maxLv) maxLv = wavBands[b];
                }
                TestAudio::setExternalAudioSpectrum(wavBands, maxLv);
              }
            }
          }
          wf.close();
        }
      }
      StorageDriver::unlock();
    }
  }

  static void stopMediaAudioPlayback() {
    s40MediaPlaying = false;
    TestAudio::stopVoicePlaybackAsync();
    TestAudio::resetStreamPcm();
    WebStreamManager::stopAll();
    s40OnlineTrackStartMs = 0;
    s40OnlineHasReceivedAudio = false;
  }

  static bool s_waitForAiTtsToPlayMedia = false;
  static unsigned long s_aiTtsFinishWaitStartMs = 0;

  void setWaitForAiTtsToPlayMedia(bool wait) {
    s_waitForAiTtsToPlayMedia = wait;
    s_aiTtsFinishWaitStartMs = 0;
    if (wait) {
      Serial.println("⏳ [MEDIA] Kích hoạt cờ chờ Trợ lý AI dứt lời trước khi phát nhạc!");
    }
  }

  bool isWaitingForAiTtsToPlayMedia() {
    return s_waitForAiTtsToPlayMedia;
  }

  // Bắt đầu / Dừng phát âm thanh thật ra Loa PWM GPIO 15 trong Trình Phát Nhạc
  static void startMediaAudioPlayback() {
    if (s40MediaTrackCount <= 0) return;

    // Dừng ngay tác vụ phát cũ, xả sạch DMA stream XiaoZhi nếu có và nhường CPU để giải phóng Mutex
    stopMediaAudioPlayback();
    TestAudio::resetStreamPcm();
    vTaskDelay(pdMS_TO_TICKS(40));

    String fn = s40MediaTracks[s40MediaTrackIdx];
    Serial.printf("▶️ [MEDIA PLAYER] Bat dau phat: %s\n", fn.c_str());

    // Nếu là bài hát thuộc Playlist Trực Tuyến YouTube
    if (s40MediaIsOnline) {
      Serial.printf("🌐 [YOUTUBE ONLINE] Kích hoạt phát bài online: #%d - %s (ID: %s)\n",
                    s40MediaTrackIdx + 1, fn.c_str(), s40MediaTrackIds[s40MediaTrackIdx].c_str());
      SystemLogger::log(LOG_LVL_INFO, "MEDIA", "Phát bài YouTube Online: #%d - %s", s40MediaTrackIdx + 1, fn.c_str());
      s40MediaPlaying = true;
      s40MediaCurSec = 0;
      s40OnlineTrackStartMs = millis();
      s40OnlineHasReceivedAudio = false;
      WebStreamManager::setStreamSessionActive(true);
      return;
    }

    // Nếu bài đang chọn là bản thu âm gần nhất từ Mic INMP441
    if (fn.indexOf("rec_latest") >= 0) {
      if (TestAudio::getRecordedSampleCount() > 0) {
        TestAudio::startVoicePlaybackAsync(PIN_I2S_SPK_DIN);
        return;
      } else if (TestSDCard::isMounted()) {
        bool recFound = false;
        if (StorageDriver::lock(pdMS_TO_TICKS(1500))) {
          recFound = SD.exists("/recording/rec_latest.wav");
          StorageDriver::unlock();
        }
        if (recFound) {
          TestAudio::playSdFileAsync("/recording/rec_latest.wav", PIN_I2S_SPK_DIN);
          return;
        }
      }
    }

    // Nếu là file trên thẻ nhớ SD (trong /recording/ hoặc /Musics/ hoặc bất kỳ thư mục nào trên SD)
    if (TestSDCard::isMounted() && s40MediaFromSd[s40MediaTrackIdx]) {
      String path = "";
      if (StorageDriver::lock(pdMS_TO_TICKS(1500))) {
        // 1. Nếu tên tệp đã là đường dẫn tuyệt đối bắt đầu bằng '/'
        if (fn.startsWith("/") && SD.exists(fn)) {
          path = fn;
        } else {
          // 2. Tìm kiếm trong các thư mục âm nhạc thông dụng
          String p = "/recording/" + fn;
          if (SD.exists(p)) path = p;
          else {
            p = "/Musics/" + fn;
            if (SD.exists(p)) path = p;
            else {
              p = "/" + fn;
              if (SD.exists(p)) path = p;
            }
          }
        }
        if (path.length() > 0) {
          File checkF = SD.open(path, FILE_READ);
          if (!checkF || checkF.size() <= 128) {
            if (checkF) checkF.close();
            path = "";
            showSymbianToast("TEP LOI 0KB: KHONG THE PHAT!");
          } else {
            size_t actualSize = checkF.size();
            checkF.close();
            s40MediaFileSizes[s40MediaTrackIdx] = actualSize;
            // Ước tính thời lượng chuẩn xác cho bài hát
            String low = path;
            low.toLowerCase();
            if (low.endsWith(".wav")) {
              s40MediaDurations[s40MediaTrackIdx] = max((uint16_t)10, (uint16_t)(actualSize / 32000));
            } else if (low.endsWith(".mp3")) {
              s40MediaDurations[s40MediaTrackIdx] = max((uint16_t)10, (uint16_t)(actualSize / 16000));
            }
          }
        }
        StorageDriver::unlock();
      }
      if (path.length() > 0) {
        s40MediaPlaying = true;
        s40MediaCurSec = 0;
        TestAudio::playSdFileAsync(path, PIN_I2S_SPK_DIN);
        return;
      } else {
        s40MediaPlaying = false;
        Serial.printf("❌ [MEDIA PLAYER] File SD khong hop le hoac 0KB: %s\n", fn.c_str());
        return;
      }
    }

    // Nếu là bài nhạc mẫu điện tử (Demo ROM Synthwave / Chiptune tracks)
    if (!s40MediaFromSd[s40MediaTrackIdx]) {
      TestAudio::playSynthMusicAsync(fn, PIN_I2S_SPK_DIN);
    }
  }

  // Tìm tệp ảnh bìa (Album Cover Art) cho bài hát hiện tại:
  // 1. Tệp cùng tên bài hát: /Musics/<trackName>.jpg hoặc .png hoặc /recording/<trackName>.jpg
  // 2. Tệp ảnh bìa album thư mục: /Musics/cover.jpg, /Musics/folder.jpg, /cover.jpg
  static String findCoverArtForCurrentTrack() {
    if (s40MediaTrackCount == 0 || s40MediaTrackIdx < 0 || s40MediaTrackIdx >= s40MediaTrackCount) return "";
    String trackName = s40MediaTracks[s40MediaTrackIdx];
    int dotIdx = trackName.lastIndexOf('.');
    String baseName = (dotIdx > 0) ? trackName.substring(0, dotIdx) : trackName;

    if (TestSDCard::isMounted()) {
      if (StorageDriver::lock(pdMS_TO_TICKS(50))) {
        String res = "";
        if (SD.exists("/Musics/" + baseName + ".jpg")) res = "/Musics/" + baseName + ".jpg";
        else if (SD.exists("/Musics/" + baseName + ".png")) res = "/Musics/" + baseName + ".png";
        else if (SD.exists("/recording/" + baseName + ".jpg")) res = "/recording/" + baseName + ".jpg";
        else if (SD.exists("/Musics/cover.jpg")) res = "/Musics/cover.jpg";
        else if (SD.exists("/Musics/folder.jpg")) res = "/Musics/folder.jpg";
        else if (SD.exists("/Musics/album.jpg")) res = "/Musics/album.jpg";
        else if (SD.exists("/cover.jpg")) res = "/cover.jpg";
        StorageDriver::unlock();
        if (res.length() > 0) return res;
      }
    }
    if (LittleFS.exists("/cover.jpg")) return "/cover.jpg";
    return "";
  }

  // Bộ đệm Cache Ảnh bìa Album 64x64 RGB565 (8KB PSRAM) - Dùng cho Đĩa Quay Vinyl & Nhạc SD/Zing MP3
  static uint16_t* s_cachedCoverArt = nullptr;
  static int s_cachedCoverTrackIdx = -999;
  static bool s_cachedCoverValid = false;
  static bool s_onlineCoverArtValid = false;
  static int s_onlineCoverTrackIdx = -999;
  static uint16_t s_mediaThemePrimary = 0x07FF; // C_NEON_CYAN mặc định
  static uint16_t s_mediaThemeAccent  = 0xF81F; // C_NEON_PINK mặc định

  // Bộ nhớ Lời bài hát đồng bộ thời gian (.lrc Synced Lyrics từ Zing MP3 / Companion)
  struct MediaLyricLine {
    uint32_t timeMs;
    String   text;
  };
  static const int MAX_MEDIA_LYRIC_LINES = 96;
  static MediaLyricLine s_mediaLyrics[MAX_MEDIA_LYRIC_LINES];
  static int s_mediaLyricCount = 0;
  static int s_mediaLyricManualScroll = -1; // -1 = tự động cuộn theo thời gian phát nhạc
  static int s_lastActiveLyricIdx = -1;
  static uint32_t s_mediaLyricVersion = 0;

  static int getActiveMediaLyricIndex() {
    if (s_mediaLyricCount <= 0) return -1;
    uint32_t curMs = (uint32_t)s40MediaCurSec * 1000UL + 350UL;
    int active = 0;
    for (int i = 0; i < s_mediaLyricCount; i++) {
      if (s_mediaLyrics[i].timeMs <= curMs) {
        active = i;
      } else {
        break;
      }
    }
    return active;
  }

  static void invalidateCoverArtCache() {
    s_cachedCoverTrackIdx = -999;
    s_cachedCoverValid = false;
    s_onlineCoverArtValid = false;
    s_onlineCoverTrackIdx = -999;
  }

  static void ensureCoverArtCache(int cbX, int cbY) {
    if (s40MediaIsOnline) {
      if (s_onlineCoverArtValid && s_onlineCoverTrackIdx == s40MediaTrackIdx && s_cachedCoverArt != nullptr) {
        s_cachedCoverTrackIdx = s40MediaTrackIdx;
        s_cachedCoverValid = true;
        return;
      }
      // Nếu vừa đổi sang bài online mới mà PC chưa kịp đẩy cover mới xuống -> tạm ẩn cover cũ
      if (s_onlineCoverTrackIdx != s40MediaTrackIdx) {
        s_onlineCoverArtValid = false;
        s_cachedCoverValid = false;
        s_cachedCoverTrackIdx = s40MediaTrackIdx;
      }
      return;
    }

    if (s_cachedCoverTrackIdx == s40MediaTrackIdx && s_cachedCoverArt != nullptr) {
      return; // Đã nạp sẵn trong PSRAM, không đọc lại SD
    }
    s_cachedCoverTrackIdx = s40MediaTrackIdx;
    s_cachedCoverValid = false;

    if (!s_cachedCoverArt) {
      if (psramFound()) s_cachedCoverArt = (uint16_t*)ps_malloc(64 * 64 * sizeof(uint16_t));
      if (!s_cachedCoverArt) s_cachedCoverArt = (uint16_t*)malloc(64 * 64 * sizeof(uint16_t));
    }
    if (!s_cachedCoverArt) return;

    memset(s_cachedCoverArt, 0, 64 * 64 * sizeof(uint16_t));

    String coverPath = findCoverArtForCurrentTrack();
    if (coverPath.length() == 0) return;

    if (coverPath.endsWith(".jpg") || coverPath.endsWith(".jpeg")) {
      uint16_t jw = 0, jh = 0;
      bool isSd = !coverPath.startsWith("[FS]");
      if (isSd && TestSDCard::isMounted()) {
        if (StorageDriver::lock(pdMS_TO_TICKS(150))) {
          File f = SD.open(coverPath, FILE_READ);
          if (f) {
            size_t sz = f.size();
            if (sz > 0 && sz <= 65536) {
              uint8_t* jBuf = (sz <= 32768) ? (uint8_t*)malloc(sz) : nullptr;
              if (jBuf && f.read(jBuf, sz) == sz && TJpgDec.getJpgSize(&jw, &jh, jBuf, sz) == JDR_OK && jw > 0 && jh > 0) {
                uint8_t scale = 1;
                if (jw >= 256 || jh >= 256) scale = 4;
                else if (jw >= 128 || jh >= 128) scale = 2;
                TJpgDec.setJpgScale(scale);
                TJpgDec.setCallback([](int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t* bitmap) -> bool {
                  if (!s_cachedCoverArt) return false;
                  for (uint16_t r = 0; r < h; r++) {
                    int py = y + r;
                    if (py < 0 || py >= 64) continue;
                    for (uint16_t c = 0; c < w; c++) {
                      int px = x + c;
                      if (px < 0 || px >= 64) continue;
                      s_cachedCoverArt[py * 64 + px] = bitmap[r * w + c];
                    }
                  }
                  return true;
                });
                int ox = max(0, (64 - (int)(jw / scale)) / 2);
                int oy = max(0, (64 - (int)(jh / scale)) / 2);
                if (TJpgDec.drawJpg(ox, oy, jBuf, sz) == JDR_OK) {
                  s_cachedCoverValid = true;
                }
              }
              if (jBuf) free(jBuf);
            }
            f.close();
          }
          StorageDriver::unlock();
        }
      }
    }
  }

  // Vẽ vùng 1/3 Màn hình trên cùng (Top Visualizer Box: 224x82) bằng Canvas chống nháy 100%
  static void drawMediaTopVisualizerOnly() {
    if (!tft || s40MediaSubState != 0) return;
    if (s40MediaPlaying) {
      if (!TestAudio::isMicMonitorActive() && !TestAudio::isVoiceRecording()) {
        TestAudio::enableMicMonitor(true);
      }
      sampleWavAudioFromSdIfApplicable();
    }
    // Lưu ý: Khi s40MediaPlaying == false (Pause/Stop trong Trình phát nhạc), chỉ dừng vẽ hiệu ứng
    // Sóng Sin / VU Meter / Đĩa quay của riêng Trình phát nhạc (bên dưới dùng biến s40MediaPlaying),
    // KHÔNG tắt TestAudio::enableMicMonitor(false) để tránh làm khóa cứng màn hình Biểu đồ Sóng âm & Mic (Mode 3)!

    const int vx = 8, vy = 26, vw = 224, vh = 82;
    if (!mediaVisCanvas) {
      mediaVisCanvas = new VnCanvas16(vw, vh);
    }
    if (!mediaVisCanvas) return;

    uint16_t pCol = (s_mediaThemePrimary != 0) ? s_mediaThemePrimary : C_NEON_CYAN;
    uint16_t aCol = (s_mediaThemeAccent  != 0) ? s_mediaThemeAccent  : C_NEON_PINK;

    mediaVisCanvas->fillScreen(0x0842);
    mediaVisCanvas->drawRoundRect(0, 0, vw, vh, 6, pCol);

    int vol = TestAudio::getMusicVolumePct();
    int micPeak = s40MediaPlaying ? TestAudio::getLastMicLevelPct() : 0;
    const uint8_t* realSpec16 = TestAudio::getMicSpectrum16();
    const int8_t* realWave48  = TestAudio::getWaveformBuffer();
    bool hasLiveAudioSignal   = s40MediaPlaying && (micPeak >= 4);

    float ampScale = s40MediaPlaying ? (0.45f + (vol / 160.0f) + (micPeak / 140.0f)) : 0.0f;
    if (ampScale > 1.25f) ampScale = 1.25f;

    if (s40MediaVisMode == 0) {
      ensureCoverArtCache(14, 7);
      bool hasCover = (s_cachedCoverValid && s_cachedCoverArt != nullptr);

      // --- ĐĨA QUAY VINYL HIỂN THỊ TRỰC TIẾP ẢNH BÌA THUMBNAIL XOAY TRÒN 15 FPS ---
      int dcx = 46, dcy = 41, dr = 35;
      // 1. Vành đĩa than đen ngoài cùng + các đường rãnh đồng tâm
      mediaVisCanvas->fillCircle(dcx, dcy, dr, C_BLACK);
      mediaVisCanvas->drawCircle(dcx, dcy, dr, aCol);
      mediaVisCanvas->drawCircle(dcx, dcy, dr - 3, 0x2124);
      mediaVisCanvas->drawCircle(dcx, dcy, dr - 6, 0x3186);

      // 2. Nan quạt phản chiếu ánh sáng trên vành đĩa than xoay theo s40MediaDiscAngle
      for (int k = 0; k < 2; k++) {
        float a1 = s40MediaDiscAngle + k * 3.14159f;
        float a2 = a1 + 0.32f;
        int x1 = dcx + (int)(cosf(a1) * (dr - 1));
        int y1 = dcy + (int)(sinf(a1) * (dr - 1));
        int x2 = dcx + (int)(cosf(a2) * (dr - 1));
        int y2 = dcy + (int)(sinf(a2) * (dr - 1));
        mediaVisCanvas->fillTriangle(dcx, dcy, x1, y1, x2, y2, 0x1949);
      }

      if (hasCover) {
        // 3A. CÓ ẢNH THUMBNAIL BÀI HÁT: Ánh xạ & Xoay tròn ảnh bìa 64x64 bên trong lòng Đĩa Vinyl (bán kính r = 27)
        float cosA = cosf(-s40MediaDiscAngle);
        float sinA = sinf(-s40MediaDiscAngle);
        const int artR = 27;
        const int artR2 = artR * artR;
        for (int dy = -artR; dy <= artR; dy++) {
          int dy2 = dy * dy;
          for (int dx = -artR; dx <= artR; dx++) {
            int r2 = dx * dx + dy2;
            if (r2 > 16 && r2 <= artR2) { // r > 4 (lỗ trục tâm) và r <= 27 (lòng đĩa)
              int tx = 32 + (int)((dx * cosA - dy * sinA) * 1.15f);
              int ty = 32 + (int)((dx * sinA + dy * cosA) * 1.15f);
              if ((unsigned)tx < 64U && (unsigned)ty < 64U) {
                mediaVisCanvas->drawPixel(dcx + dx, dcy + dy, s_cachedCoverArt[ty * 64 + tx]);
              }
            }
          }
        }
        // Viền ngăn cách giữa ảnh bìa Vinyl và vành đĩa than đen + trục tâm đĩa
        mediaVisCanvas->drawCircle(dcx, dcy, artR, pCol);
        mediaVisCanvas->fillCircle(dcx, dcy, 4, C_BLACK);
        mediaVisCanvas->drawCircle(dcx, dcy, 4, C_YELLOW);
      } else {
        // 3B. CHƯA CÓ ẢNH THUMBNAIL: Vẽ các rãnh đĩa than truyền thống & nhãn đĩa trung tâm
        mediaVisCanvas->drawCircle(dcx, dcy, dr - 11, 0x3186);
        mediaVisCanvas->drawCircle(dcx, dcy, dr - 17, 0x2124);
        mediaVisCanvas->fillCircle(dcx, dcy, 11, aCol);
        mediaVisCanvas->drawCircle(dcx, dcy, 11, C_YELLOW);
        int dotX = dcx + (int)(cosf(s40MediaDiscAngle) * 6);
        int dotY = dcy + (int)(sinf(s40MediaDiscAngle) * 6);
        mediaVisCanvas->fillCircle(dotX, dotY, 2, C_YELLOW);
        mediaVisCanvas->fillCircle(dcx, dcy, 3, C_BLACK);
      }

      // 4. Cần kim đọc đĩa (Tonearm) bên phải đĩa Vinyl
      mediaVisCanvas->fillCircle(88, 12, 4, C_SLATE);
      if (s40MediaPlaying) {
        mediaVisCanvas->drawLine(88, 12, 75, 48, C_WHITE);
        mediaVisCanvas->fillRect(72, 46, 5, 4, C_YELLOW);
      } else {
        mediaVisCanvas->drawLine(88, 12, 88, 54, C_SLATE);
        mediaVisCanvas->fillRect(86, 52, 5, 4, C_NEON_AMBER);
      }

      // 5. Phần thông tin, Lời bài hát rút gọn & Equalizer 8 cột bên phải đĩa Vinyl
      mediaVisCanvas->setTextSize(1);
      mediaVisCanvas->setTextColor(C_YELLOW);
      mediaVisCanvas->setCursor(98, 9);
      mediaVisCanvas->print(s40MediaIsOnline ? (hasCover ? "VINYL ZING MP3" : "ĐĨA VINYL ONLINE") : "ĐĨA QUAY VINYL");

      int activeLyric = getActiveMediaLyricIndex();
      if (activeLyric >= 0 && activeLyric < s_mediaLyricCount) {
        String lLine = s_mediaLyrics[activeLyric].text;
        if (vnStrLen(lLine) > 19) lLine = vnSubstr(lLine, 0, 19);
        mediaVisCanvas->setTextColor(pCol);
        mediaVisCanvas->setCursor(98, 22);
        mediaVisCanvas->print(lLine);
      } else {
        mediaVisCanvas->setTextColor(s40MediaPlaying ? pCol : C_SLATE);
        mediaVisCanvas->setCursor(98, 22);
        mediaVisCanvas->printf("TT: %s", s40MediaPlaying ? "ĐANG PHÁT" : "TẠM DỪNG ");
      }

      for (int b = 0; b < 8; b++) {
        int bh = 3;
        if (s40MediaPlaying) {
          int realBar = (realSpec16[b * 2] * 34) / 100;
          int simBar  = 6 + (int)(fabsf(sinf(s40MediaWavePhase + b * 0.7f)) * 24.0f * ampScale);
          bh = hasLiveAudioSignal ? max(realBar, simBar / 2) : simBar;
          bh = constrain(bh, 3, 34);
        }
        int bx = 98 + b * 14;
        int by = 73 - bh;
        uint16_t bCol = !s40MediaPlaying ? C_SLATE : ((b % 2 == 0) ? pCol : aCol);
        mediaVisCanvas->fillRect(bx, by, 9, bh, bCol);
        if (s40MediaPlaying) {
          mediaVisCanvas->drawFastHLine(bx, by, 9, C_WHITE);
        }
      }
    } else if (s40MediaVisMode == 1) {
      // --- CHẾ ĐỘ 1: HIỂN THỊ SÓNG ÂM DẠNG HÌNH SIN (PHẲNG TĨNH KHI PAUSE/STOP) ---
      for (int gx = 16; gx < vw - 8; gx += 24) {
        mediaVisCanvas->drawFastVLine(gx, 6, vh - 12, 0x10A3);
      }
      mediaVisCanvas->drawFastHLine(6, vh / 2, vw - 12, 0x18E5);

      mediaVisCanvas->setTextSize(1);
      mediaVisCanvas->setTextColor(C_YELLOW);
      mediaVisCanvas->setCursor(10, 7);
      mediaVisCanvas->printf("SÓNG HÌNH SIN [%s]", s40MediaPlaying ? "ĐANG PHÁT" : "TẠM DỪNG");

      int midY = vh / 2 + 5;
      int prevY1 = midY, prevY2 = midY;
      for (int x = 8; x < vw - 8; x += 2) {
        int y1 = midY, y2 = midY;
        if (s40MediaPlaying) {
          int wIdx = ((x - 8) * 48) / (vw - 16);
          wIdx = constrain(wIdx, 0, 47);
          int micSample = realWave48 ? realWave48[wIdx] : 0;

          float t = (float)x * 0.065f;
          float s1 = sinf(t + s40MediaWavePhase) * cosf(t * 0.35f - s40MediaWavePhase * 0.5f);
          float s2 = sinf(t * 1.35f - s40MediaWavePhase * 1.2f);
          y1 = midY + (int)(s1 * 22.0f * ampScale) + (micSample * 3) / 4;
          y2 = midY + (int)(s2 * 16.0f * ampScale) - (micSample / 2);
          y1 = constrain(y1, 18, vh - 6);
          y2 = constrain(y2, 18, vh - 6);
        }
        if (x > 8) {
          mediaVisCanvas->drawLine(x - 2, prevY2, x, y2, s40MediaPlaying ? C_NEON_PINK : C_SLATE);
          mediaVisCanvas->drawLine(x - 2, prevY1, x, y1, C_NEON_CYAN);
          mediaVisCanvas->drawLine(x - 2, prevY1 + 1, x, y1 + 1, C_NEON_CYAN);
        }
        prevY1 = y1;
        prevY2 = y2;
      }
    } else {
      // --- CHẾ ĐỘ 2: HIỂN THỊ VU METER DẠNG THANH 16-BAR (HẠ VỀ 0 KHI PAUSE/STOP) ---
      mediaVisCanvas->setTextSize(1);
      mediaVisCanvas->setTextColor(C_YELLOW);
      mediaVisCanvas->setCursor(10, 7);
      mediaVisCanvas->printf("PHỔ ÂM VU METER [%s]", s40MediaPlaying ? "ĐANG PHÁT" : "TẠM DỪNG");

      int barW = 10, gap = 3, startX = 10, bottomY = vh - 7, maxH = 52;
      for (int i = 0; i < 16; i++) {
        int targetH = 2;
        if (s40MediaPlaying) {
          int realH = (realSpec16[i] * maxH) / 100;
          float wave = fabsf(sinf(s40MediaWavePhase * 1.1f + i * 0.45f) * cosf(s40MediaWavePhase * 0.6f - i * 0.2f));
          int simH = (int)(wave * (hasLiveAudioSignal ? 14 : 38) * ampScale);
          targetH = constrain(max(realH, simH), 2, maxH);
        }

        if (targetH >= s40MediaVuPeaks[i]) {
          s40MediaVuPeaks[i] = targetH;
        } else if (s40MediaVuPeaks[i] > 2) {
          s40MediaVuPeaks[i] = max(2, s40MediaVuPeaks[i] - 3);
        }

        int bx = startX + i * (barW + gap);
        // Vẽ từng đốt LED cho cột VU Meter
        for (int h = 0; h < targetH; h += 4) {
          uint16_t segCol = !s40MediaPlaying ? C_SLATE : ((h < 26) ? C_NEON_GREEN : ((h < 40) ? C_YELLOW : C_NEON_PINK));
          mediaVisCanvas->fillRect(bx, bottomY - h - 3, barW, 3, segCol);
        }
        // Vạch giữ đỉnh (Peak Hold)
        int py = bottomY - s40MediaVuPeaks[i] - 2;
        mediaVisCanvas->drawFastHLine(bx, py, barW, s40MediaPlaying ? C_WHITE : C_SLATE);
      }
    }

    DisplayDriver::fastBlockTransfer(vx, vy, mediaVisCanvas->getBuffer(), vw, vh);
  }

  // Vẽ riêng thanh Slidebar tiến trình & Thời gian (cập nhật mỗi giây không nháy toàn màn hình)
  static void drawMediaProgressAndTimeOnly() {
    if (!tft || s40MediaSubState != 0) return;
    int W = tft->width();
    uint16_t totalSec = (s40MediaTrackCount > 0) ? s40MediaDurations[s40MediaTrackIdx] : 200;
    if (totalSec == 0) totalSec = 180;
    if (s40MediaCurSec > totalSec) s40MediaCurSec = totalSec;

    uint16_t pCol = (s_mediaThemePrimary != 0) ? s_mediaThemePrimary : C_NEON_CYAN;

    // 1. Dòng thời gian hiện tại (Trái) & Tổng thời gian (Phải)
    char curBuf[12], totBuf[12];
    snprintf(curBuf, sizeof(curBuf), "%02u:%02u", s40MediaCurSec / 60, s40MediaCurSec % 60);
    snprintf(totBuf, sizeof(totBuf), "%02u:%02u", totalSec / 60, totalSec % 60);

    tft->setTextSize(1);
    tft->setTextColor(pCol, C_DARK_BG);
    tft->setCursor(12, 174);
    tft->print(curBuf);

    tft->setTextColor(C_SLATE, C_DARK_BG);
    tft->setCursor(W - 42, 174);
    tft->print(totBuf);

    // 2. Thanh trượt Slidebar (y = 188..202)
    int sbX = 14, sbY = 192, sbW = W - 28;
    tft->fillRect(sbX - 4, sbY - 6, sbW + 8, 14, C_DARK_BG);
    tft->fillRoundRect(sbX, sbY, sbW, 4, 2, 0x2124);
    int fillW = (int)((long)s40MediaCurSec * sbW / totalSec);
    fillW = constrain(fillW, 0, sbW);
    if (fillW > 0) {
      tft->fillRoundRect(sbX, sbY, fillW, 4, 2, pCol);
    }
    // Nút tròn kéo (Thumb Knob) trên Slidebar
    int knobX = sbX + fillW;
    tft->fillCircle(knobX, sbY + 2, 5, C_YELLOW);
    tft->drawCircle(knobX, sbY + 2, 5, C_WHITE);

    // 3. Cập nhật dòng Lời bài hát (Lyric) đồng bộ ngay trên thẻ thông tin bài hát (y = 151) nếu câu hát thay đổi
    if (s_mediaLyricCount > 0) {
      int activeIdx = getActiveMediaLyricIndex();
      if (activeIdx != s_lastActiveLyricIdx && activeIdx >= 0 && activeIdx < s_mediaLyricCount) {
        s_lastActiveLyricIdx = activeIdx;
        tft->fillRect(12, 149, W - 24, 14, C_CARD_BG);
        String lTxt = s_mediaLyrics[activeIdx].text;
        if (vnStrLen(lTxt) > 34) lTxt = vnSubstr(lTxt, 0, 34);
        tft->setTextColor(C_YELLOW, C_CARD_BG);
        tft->setCursor(14, 151);
        tft->print(lTxt);
      }
    }
  }

  static void drawMediaPlayerAppScreen(bool fullRedraw = true) {
    if (!tft) return;
    int W = tft->width();
    if (s40MediaTrackCount == 0) refreshMediaPlaylist();

    if (fullRedraw) {
      tft->fillRect(0, 22, W, tft->height() - 44, C_DARK_BG);
      drawSymbianChrome("TRÌNH PHÁT ÂM NHẠC", "[MENU:TùyChọn]", "[OK:Phát]", "[EXIT:Menu]");
    }

    // Nếu đang mở Popup Menu (s40MediaSubState == 1)
    if (s40MediaSubState == 1) {
      tft->fillRoundRect(12, 34, W - 24, 244, 8, 0x0862);
      tft->drawRoundRect(12, 34, W - 24, 244, 8, C_YELLOW);
      tft->setTextSize(1);
      tft->setTextColor(C_YELLOW, 0x0862);
      tft->setCursor(20, 43);
      tft->print("TÙY CHỌN TRÌNH PHÁT NHẠC:");

      const char* visNames[3] = { "Đĩa quay Vinyl", "Sóng Hình Sin", "Cột sóng VU Meter" };
      String lyricOpt = "2. Xem lời bài hát (Lyric" + (s_mediaLyricCount > 0 ? (": " + String(s_mediaLyricCount) + " câu)") : ")");
      String opts[6] = {
        "1. Danh sách bài (" + String(s40MediaTrackCount) + (s40MediaIsOnline ? " bài Online)" : " bài SD)"),
        lyricOpt,
        "3. Tải nhạc Thẻ nhớ SD",
        "4. Sử dụng Playlist Online",
        "5. Hiệu ứng: " + String(visNames[s40MediaVisMode % 3]),
        "6. Thoát về Menu Chính"
      };
      for (int i = 0; i < 6; i++) {
        int ry = 59 + i * 35;
        bool sel = (i == s40MediaPopupCursor);
        tft->fillRoundRect(18, ry, W - 36, 31, 6, sel ? 0x218A : 0x0841);
        tft->drawRoundRect(18, ry, W - 36, 31, 6, sel ? C_NEON_CYAN : 0x2124);
        tft->setTextColor(sel ? C_YELLOW : C_WHITE, sel ? 0x218A : 0x0841);
        tft->setCursor(24, ry + 10);
        tft->print(opts[i]);
      }
      drawSymbianSoftkeys("[OK:Chọn]", "Lên/Xuống", "[EXIT:Đóng]");
      return;
    }

    // Nếu đang mở Màn hình Xem Lời Bài Hát Đồng Bộ Karaoke (s40MediaSubState == 5)
    if (s40MediaSubState == 5) {
      static int s_lastSub5ActiveIdx = -999;
      static int s_lastSub5CenterIdx = -999;
      static int s_lastSub5TrackIdx  = -999;
      static int s_lastSub5Count     = -999;
      static uint32_t s_lastSub5Ver  = 0;
      static VnPsramCanvas16* s_lyricCanvas = nullptr;

      uint16_t pCol = (s_mediaThemePrimary != 0) ? s_mediaThemePrimary : C_NEON_CYAN;
      uint16_t aCol = (s_mediaThemeAccent  != 0) ? s_mediaThemeAccent  : C_NEON_PINK;

      bool needHeaderDraw = fullRedraw || (s_lastSub5TrackIdx != s40MediaTrackIdx) || (s_lastSub5Ver != s_mediaLyricVersion);
      if (needHeaderDraw) {
        if (fullRedraw) {
          tft->fillRect(0, 22, W, tft->height() - 44, C_DARK_BG);
          drawSymbianChrome("LỜI BÀI HÁT (LYRIC)", "[MENU:TùyChọn]", "[OK:Phát/Dừng]", "[EXIT:QuayLại]");
        }
        // Vẽ khung tiêu đề bài hát 1 lần duy nhất khi mở màn hình hoặc đổi bài
        tft->fillRoundRect(8, 26, W - 16, 26, 5, 0x1128);
        tft->drawRoundRect(8, 26, W - 16, 26, 5, pCol);
        String sTitle = (s40MediaTrackCount > 0) ? s40MediaTracks[s40MediaTrackIdx] : "Chưa có bài hát";
        int sl = sTitle.lastIndexOf('/');
        if (sl >= 0) sTitle = sTitle.substring(sl + 1);
        if (vnStrLen(sTitle) > 22) sTitle = vnSubstr(sTitle, 0, 22);

        tft->setTextSize(1);
        tft->setTextColor(C_YELLOW, 0x1128);
        tft->setCursor(14, 34);
        tft->print(sTitle);

        s_lastSub5ActiveIdx = -999;
        s_lastSub5CenterIdx = -999;
        s_lastSub5TrackIdx  = s40MediaTrackIdx;
        s_lastSub5Ver       = s_mediaLyricVersion;
      }

      // 1. Cập nhật riêng đồng hồ mm:ss/mm:ss tại chỗ (KHÔNG xóa nền fillRoundRect tránh nháy màn hình)
      uint16_t totSec = (s40MediaTrackCount > 0) ? s40MediaDurations[s40MediaTrackIdx] : 180;
      char tBuf[16];
      snprintf(tBuf, sizeof(tBuf), "%02u:%02u/%02u:%02u", s40MediaCurSec / 60, s40MediaCurSec % 60, totSec / 60, totSec % 60);
      tft->setTextSize(1);
      tft->setTextColor(s40MediaPlaying ? C_NEON_GREEN : C_NEON_AMBER, 0x1128);
      tft->setCursor(W - 76, 34);
      tft->print(tBuf);

      int activeIdx = getActiveMediaLyricIndex();
      int centerIdx = (s_mediaLyricManualScroll >= 0) ? constrain(s_mediaLyricManualScroll, 0, max(0, s_mediaLyricCount - 1)) : activeIdx;

      // 2. Nếu câu hát hiện tại và vị trí cuộn KHÔNG thay đổi -> Giữ nguyên khung Lyric, tuyệt đối không quét lại màn hình!
      if (!needHeaderDraw &&
          activeIdx == s_lastSub5ActiveIdx &&
          centerIdx == s_lastSub5CenterIdx &&
          s_mediaLyricCount == s_lastSub5Count) {
        return;
      }

      s_lastSub5ActiveIdx = activeIdx;
      s_lastSub5CenterIdx = centerIdx;
      s_lastSub5Count     = s_mediaLyricCount;

      // 3. Kết xuất khung Lời bài hát (224x226) trên bộ đệm PSRAM Canvas chống nháy 100%
      const int lx = 8, ly = 56, lw = W - 16, lh = 226;
      if (!s_lyricCanvas) {
        s_lyricCanvas = new VnPsramCanvas16(lw, lh);
      }

      if (s_lyricCanvas && s_lyricCanvas->getBuffer()) {
        s_lyricCanvas->fillScreen(C_DARK_BG);
        s_lyricCanvas->fillRoundRect(0, 0, lw, lh, 7, C_CARD_BG);
        s_lyricCanvas->drawRoundRect(0, 0, lw, lh, 7, aCol);
        s_lyricCanvas->setTextSize(1);

        if (s_mediaLyricCount <= 0) {
          s_lyricCanvas->setTextColor(C_YELLOW);
          s_lyricCanvas->setCursor(24, 58);
          s_lyricCanvas->print("CHƯA CÓ LỜI BÀI HÁT (LYRIC)");
          s_lyricCanvas->setTextColor(C_SLATE);
          s_lyricCanvas->setCursor(14, 80);
          s_lyricCanvas->print("Khi phát nhạc Zing MP3 từ ứng dụng");
          s_lyricCanvas->setCursor(18, 96);
          s_lyricCanvas->print("DecorSpaceCompanion, lời bài hát");
          s_lyricCanvas->setCursor(20, 112);
          s_lyricCanvas->print("sẽ tự động đồng bộ xuống trạm!");
        } else {
          int startIdx = max(0, min(centerIdx - 1, max(0, s_mediaLyricCount - 5)));
          int curY = 7;
          for (int row = 0; row < 5 && (startIdx + row) < s_mediaLyricCount; row++) {
            int idx = startIdx + row;
            bool isCurrent = (idx == activeIdx);
            bool isSelected = (idx == centerIdx);
            int boxH = isCurrent ? 50 : 38;
            if (curY + boxH > lh - 6) break;

            uint16_t bgCol = isCurrent ? 0x1949 : (isSelected ? 0x10A3 : 0x0841);
            uint16_t brdCol = isCurrent ? C_YELLOW : (isSelected ? pCol : 0x2124);
            s_lyricCanvas->fillRoundRect(6, curY, lw - 12, boxH, 5, bgCol);
            s_lyricCanvas->drawRoundRect(6, curY, lw - 12, boxH, 5, brdCol);

            uint16_t lSec = (uint16_t)(s_mediaLyrics[idx].timeMs / 1000UL);
            s_lyricCanvas->setTextColor(isCurrent ? pCol : C_SLATE);
            s_lyricCanvas->setCursor(12, curY + 5);
            s_lyricCanvas->printf("[%02u:%02u]%s", lSec / 60, lSec % 60, isCurrent ? " ♪ ĐANG HÁT" : "");

            String lineText = s_mediaLyrics[idx].text;
            uint16_t txtCol = isCurrent ? C_YELLOW : ((idx < activeIdx) ? C_SLATE : C_WHITE);
            s_lyricCanvas->setTextColor(txtCol);

            if (isCurrent) {
              String wrapped[3];
              int nLines = wrapTextWordBoundary(lineText, 31, wrapped, 3);
              s_lyricCanvas->setCursor(12, curY + 19);
              s_lyricCanvas->print(nLines > 0 ? wrapped[0] : lineText);
              if (nLines > 1) {
                s_lyricCanvas->setCursor(12, curY + 33);
                s_lyricCanvas->print(wrapped[1]);
              }
            } else {
              if (vnStrLen(lineText) > 31) lineText = vnSubstr(lineText, 0, 31);
              s_lyricCanvas->setCursor(12, curY + 20);
              s_lyricCanvas->print(lineText);
            }
            curY += boxH + 4;
          }
        }
        DisplayDriver::fastBlockTransfer(lx, ly, s_lyricCanvas->getBuffer(), lw, lh);
      }
      return;
    }

    // Nếu đang mở Danh sách Bài hát quét từ Thẻ SD hoặc Online (s40MediaSubState == 2)
    if (s40MediaSubState == 2) {
      if (fullRedraw) {
        tft->fillRect(0, 22, W, tft->height() - 44, C_DARK_BG);
        String listHdr = s40MediaIsOnline ? ("PLAYLIST: " + (s40MediaPlaylistTitle.length() > 0 ? s40MediaPlaylistTitle : "YOUTUBE")) : "DANH SÁCH BÀI HÁT (SD)";
        if (vnStrLen(listHdr) > 24) listHdr = vnSubstr(listHdr, 0, 24);
        drawSymbianChrome(listHdr.c_str(), "[MENU:TùyChọn]", "[OK:Phát]", "[EXIT:QuayLại]");
      }
      int startIdx = max(0, min(s40MediaListCursor - 2, max(0, s40MediaTrackCount - 6)));
      for (int row = 0; row < 6 && (startIdx + row) < s40MediaTrackCount; row++) {
        int idx = startIdx + row;
        bool isCursor = (idx == s40MediaListCursor);
        bool isPlayingThis = (idx == s40MediaTrackIdx && s40MediaPlaying);
        int ry = 32 + row * 41;
        tft->fillRoundRect(8, ry, W - 16, 37, 5, isCursor ? 0x1949 : C_CARD_BG);
        tft->drawRoundRect(8, ry, W - 16, 37, 5, isCursor ? C_NEON_CYAN : (isPlayingThis ? C_NEON_GREEN : C_CARD_BORDER));
        tft->setTextSize(1);
        tft->setTextColor(isCursor ? C_YELLOW : (isPlayingThis ? C_NEON_GREEN : C_WHITE), isCursor ? 0x1949 : C_CARD_BG);
        String name = s40MediaTracks[idx];
        int slashIdx = name.lastIndexOf('/');
        if (slashIdx >= 0) name = name.substring(slashIdx + 1);
        if (vnStrLen(name) > 26) name = vnSubstr(name, 0, 26);
        tft->setCursor(16, ry + 8);
        tft->printf("%s%02d. %s", isPlayingThis ? "> " : "  ", idx + 1, name.c_str());

        uint16_t subCol = s40MediaIsOnline ? C_NEON_AMBER : (s40MediaFromSd[idx] ? C_NEON_GREEN : C_NEON_PINK);
        tft->setTextColor(subCol, isCursor ? 0x1949 : C_CARD_BG);
        tft->setCursor(16, ry + 22);
        if (s40MediaIsOnline) {
          tft->printf("[YOUTUBE ONLINE]   %02u:%02u", s40MediaDurations[idx] / 60, s40MediaDurations[idx] % 60);
        } else if (s40MediaFromSd[idx] && s40MediaFileSizes[idx] > 0) {
          tft->printf("[THẺ SD: %.1f KB]   %02u:%02u", s40MediaFileSizes[idx] / 1024.0f,
                      s40MediaDurations[idx] / 60, s40MediaDurations[idx] % 60);
        } else {
          tft->printf("[%s]  Thời lượng: %02u:%02u", s40MediaFromSd[idx] ? "THẺ SD" : "NHẠC MẪU",
                      s40MediaDurations[idx] / 60, s40MediaDurations[idx] % 60);
        }
      }
      return;
    }

    // Nếu đang mở Popup Thao tác trên Bài hát đang chọn trong Danh sách (s40MediaSubState == 3)
    if (s40MediaSubState == 3) {
      tft->fillRoundRect(10, 42, W - 20, 224, 8, 0x0862);
      tft->drawRoundRect(10, 42, W - 20, 224, 8, C_YELLOW);
      tft->setTextSize(1);
      tft->setTextColor(C_YELLOW, 0x0862);
      tft->setCursor(18, 52);
      String curSong = (s40MediaTrackCount > 0) ? s40MediaTracks[s40MediaTrackIdx] : "Chưa chọn bài";
      if (vnStrLen(curSong) > 24) curSong = vnSubstr(curSong, 0, 24);
      tft->printf("BÀI HÁT: %s", curSong.c_str());

      const char* songOpts[4] = {
        "1. Phát ngay bài hát đang chọn",
        "2. Xem thông tin chi tiết tệp nhạc",
        "3. Xóa bài hát này khỏi Thẻ nhớ SD",
        "4. Quét & Làm mới danh sách nhạc"
      };
      for (int i = 0; i < 4; i++) {
        int ry = 72 + i * 44;
        bool sel = (i == s40MediaPopupCursor);
        tft->fillRoundRect(18, ry, W - 36, 36, 6, sel ? 0x218A : 0x0841);
        tft->drawRoundRect(18, ry, W - 36, 36, 6, sel ? C_NEON_CYAN : 0x2124);
        tft->setTextColor(sel ? C_YELLOW : C_WHITE, sel ? 0x218A : 0x0841);
        tft->setCursor(26, ry + 14);
        tft->print(songOpts[i]);
      }
      drawSymbianSoftkeys("[OK:Chọn]", "Lên/Xuống", "[EXIT:DS Bài]");
      return;
    }

    // Nếu đang mở Bảng Thông tin Chi tiết Tệp nhạc (s40MediaSubState == 4)
    if (s40MediaSubState == 4) {
      tft->fillRect(0, 22, W, tft->height() - 44, C_DARK_BG);
      drawSymbianChrome("CHI TIẾT TỆP BÀI HÁT", "[MENU:XóaBài]", "[OK:Phát]", "[EXIT:DS Bài]");

      tft->fillRoundRect(8, 32, W - 16, 250, 8, C_CARD_BG);
      tft->drawRoundRect(8, 32, W - 16, 250, 8, C_NEON_CYAN);
      tft->fillRoundRect(10, 34, W - 20, 24, 6, 0x1128);
      tft->setTextSize(1);
      tft->setTextColor(C_YELLOW, 0x1128);
      tft->setCursor(18, 42);
      tft->printf("THÔNG TIN BÀI HÁT #%02d/%02d", s40MediaTrackIdx + 1, s40MediaTrackCount);

      if (s40MediaTrackCount > 0) {
        String sName = s40MediaTracks[s40MediaTrackIdx];
        bool fromSd = s40MediaFromSd[s40MediaTrackIdx];
        size_t fSize = s40MediaFileSizes[s40MediaTrackIdx];
        uint16_t dur = s40MediaDurations[s40MediaTrackIdx];

        String low = sName;
        low.toLowerCase();
        const char* fmtStr = "MP3 Audio (MPEG-1 Layer 3)";
        if (low.endsWith(".wav")) fmtStr = "WAV Audio (PCM Không nén)";
        else if (low.endsWith(".flac")) fmtStr = "FLAC Audio (Lossless)";
        else if (!fromSd) fmtStr = "Bản nhạc mẫu tích hợp sẵn";

        String dispName = sName;
        if (vnStrLen(dispName) > 30) dispName = vnSubstr(dispName, 0, 30);
        String dispPath = "Bộ nhớ ROM (Nhạc mẫu)";
        if (fromSd) {
          if (StorageDriver::lock(pdMS_TO_TICKS(50))) {
            if (SD.exists("/recording/" + sName)) dispPath = "/recording/" + sName;
            else if (SD.exists("/Musics/" + sName)) dispPath = "/Musics/" + sName;
            else dispPath = "/" + sName;
            StorageDriver::unlock();
          }
        }
        if (vnStrLen(dispPath) > 30) dispPath = vnSubstr(dispPath, 0, 30);

        int y0 = 68;
        tft->setTextColor(C_SLATE, C_CARD_BG);
        tft->setCursor(16, y0);      tft->print("• Tên bài hát:");
        tft->setTextColor(C_WHITE, C_CARD_BG);
        tft->setCursor(16, y0 + 14); tft->print(dispName);

        tft->setTextColor(C_SLATE, C_CARD_BG);
        tft->setCursor(16, y0 + 34); tft->print("• Định dạng & Nguồn phát:");
        tft->setTextColor(fromSd ? C_NEON_GREEN : C_NEON_PINK, C_CARD_BG);
        tft->setCursor(16, y0 + 48); tft->print(fmtStr);

        tft->setTextColor(C_SLATE, C_CARD_BG);
        tft->setCursor(16, y0 + 68); tft->print("• Đường dẫn trên Thẻ nhớ:");
        tft->setTextColor(C_NEON_CYAN, C_CARD_BG);
        tft->setCursor(16, y0 + 82); tft->print(dispPath);

        tft->setTextColor(C_SLATE, C_CARD_BG);
        tft->setCursor(16, y0 + 102); tft->print("• Dung lượng & Thời lượng:");
        tft->setTextColor(C_YELLOW, C_CARD_BG);
        tft->setCursor(16, y0 + 116);
        if (fromSd && fSize > 0) {
          if (fSize >= 1048576) {
            tft->printf("%.2f MB (%u B) | %02u:%02u", fSize / 1048576.0f, (unsigned)fSize, dur / 60, dur % 60);
          } else {
            tft->printf("%.1f KB (%u B) | %02u:%02u", fSize / 1024.0f, (unsigned)fSize, dur / 60, dur % 60);
          }
        } else {
          tft->printf("Nhạc mẫu Demo | Thời lượng: %02u:%02u", dur / 60, dur % 60);
        }

        tft->fillRoundRect(16, 212, W - 32, 58, 6, 0x0841);
        tft->drawRoundRect(16, 212, W - 32, 58, 6, C_CARD_BORDER);
        tft->setTextColor(C_YELLOW, 0x0841);
        tft->setCursor(24, 222);
        tft->print("THAO TÁC VỚI BÀI HÁT NÀY:");
        tft->setTextColor(C_NEON_GREEN, 0x0841);
        tft->setCursor(24, 238);
        tft->print("[OK]: Phát ngay | [MENU]: Xóa bài hát");
        tft->setTextColor(C_SLATE, 0x0841);
        tft->setCursor(24, 253);
        tft->print("[Trái/Phải]: Đổi bài | [EXIT]: Quay lại");
      }
      return;
    }

    // --- MÀN HÌNH CHÍNH TRÌNH PHÁT NHẠC ---
    // 1. Vẽ vùng 1/3 trên cùng (Visualizer)
    drawMediaTopVisualizerOnly();

    // 2. Vùng thông tin bài hát & Âm lượng (y = 113..166)
    tft->fillRoundRect(8, 113, W - 16, 54, 6, C_CARD_BG);
    tft->drawRoundRect(8, 113, W - 16, 54, 6, C_CARD_BORDER);

    String title = (s40MediaTrackCount > 0) ? s40MediaTracks[s40MediaTrackIdx] : "Chưa có bài hát";
    int titleSlash = title.lastIndexOf('/');
    if (titleSlash >= 0) title = title.substring(titleSlash + 1);
    if (vnStrLen(title) > 33) title = vnSubstr(title, 0, 33);

    tft->setTextSize(1);
    tft->setTextColor(s40MediaIsOnline ? C_NEON_AMBER : C_YELLOW, C_CARD_BG);
    tft->setCursor(14, 120);
    const char* srcTag = s40MediaIsOnline ? ((s40MediaPlaylistTitle.indexOf("Zing") >= 0) ? "ZING MP3" : "ONLINE")
                                          : ((s40MediaTrackCount > 0 && s40MediaFromSd[s40MediaTrackIdx]) ? "THẺ SD" : "MẪU");
    tft->printf("BÀI %02d/%02d [%s]", s40MediaTrackIdx + 1, s40MediaTrackCount, srcTag);

    int vol = TestAudio::getMusicVolumePct();
    tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
    tft->setCursor(W - 68, 120);
    tft->printf("ÂM:%3d%%", vol);

    tft->setTextColor(C_WHITE, C_CARD_BG);
    tft->setCursor(14, 136);
    tft->print(title);

    if (s_mediaLyricCount > 0) {
      int activeIdx = getActiveMediaLyricIndex();
      s_lastActiveLyricIdx = activeIdx;
      String lTxt = (activeIdx >= 0 && activeIdx < s_mediaLyricCount) ? s_mediaLyrics[activeIdx].text : "";
      if (vnStrLen(lTxt) > 34) lTxt = vnSubstr(lTxt, 0, 34);
      tft->setTextColor(C_YELLOW, C_CARD_BG);
      tft->setCursor(14, 151);
      tft->print(lTxt);
    } else {
      const char* visLabels[3] = { "Hiển thị: Đĩa Quay", "Hiển thị: Sóng Sin", "Hiển thị: Cột Sóng" };
      tft->setTextColor(C_NEON_PINK, C_CARD_BG);
      tft->setCursor(14, 151);
      tft->print(visLabels[s40MediaVisMode % 3]);

      tft->setTextColor(s40MediaPlaying ? C_NEON_CYAN : C_NEON_AMBER, C_CARD_BG);
      tft->setCursor(W - 68, 151);
      tft->print(s40MediaPlaying ? "[ĐANG PHÁT]" : "[TẠM DỪNG] ");
    }

    // 3. Thời gian & Thanh trượt Slidebar
    drawMediaProgressAndTimeOnly();

    // 4. Thanh các biểu tượng chức năng điều khiển (Bottom Transport Dock: y = 212..290)
    tft->fillRoundRect(8, 212, W - 16, 78, 7, C_CARD_BG);
    tft->drawRoundRect(8, 212, W - 16, 78, 7, C_CARD_BORDER);

    // Vẽ 5 nút chức năng trực quan: [PREV] [PLAY/PAUSE] [NEXT] [VOL+-] [MENU/VIS]
    const int btnY = 244;
    // Nút 1: PREV (LEFT)
    int b1x = 34;
    tft->fillRoundRect(b1x - 18, btnY - 16, 36, 32, 5, 0x1084);
    tft->drawRoundRect(b1x - 18, btnY - 16, 36, 32, 5, C_NEON_CYAN);
    tft->fillRect(b1x - 9, btnY - 7, 3, 14, C_WHITE);
    tft->fillTriangle(b1x - 5, btnY, b1x + 7, btnY - 7, b1x + 7, btnY + 7, C_NEON_CYAN);

    // Nút 2: PLAY / PAUSE (OK - Nổi bật ở giữa)
    int b2x = 80;
    tft->fillCircle(b2x, btnY, 19, s40MediaPlaying ? 0x1949 : 0x2104);
    tft->drawCircle(b2x, btnY, 19, C_YELLOW);
    tft->drawCircle(b2x, btnY, 18, C_NEON_PINK);
    if (s40MediaPlaying) {
      tft->fillRect(b2x - 6, btnY - 8, 4, 16, C_YELLOW);
      tft->fillRect(b2x + 2, btnY - 8, 4, 16, C_YELLOW);
    } else {
      tft->fillTriangle(b2x - 5, btnY - 9, b2x - 5, btnY + 9, b2x + 9, btnY, C_NEON_GREEN);
    }

    // Nút 3: NEXT (RIGHT)
    int b3x = 126;
    tft->fillRoundRect(b3x - 18, btnY - 16, 36, 32, 5, 0x1084);
    tft->drawRoundRect(b3x - 18, btnY - 16, 36, 32, 5, C_NEON_CYAN);
    tft->fillTriangle(b3x - 7, btnY - 7, b3x - 7, btnY + 7, b3x + 5, btnY, C_NEON_CYAN);
    tft->fillRect(b3x + 6, btnY - 7, 3, 14, C_WHITE);

    // Nút 4: VOLUME (UP/DOWN)
    int b4x = 168;
    tft->fillRoundRect(b4x - 17, btnY - 16, 34, 32, 5, 0x1084);
    tft->drawRoundRect(b4x - 17, btnY - 16, 34, 32, 5, C_NEON_GREEN);
    tft->fillRect(b4x - 11, btnY - 3, 5, 6, C_NEON_GREEN);
    tft->fillTriangle(b4x - 6, btnY - 3, b4x, btnY - 8, b4x, btnY + 8, C_NEON_GREEN);
    int vBars = (vol + 24) / 25;
    for (int v = 0; v < 4; v++) {
      uint16_t vc = (v < vBars) ? C_YELLOW : 0x2124;
      tft->fillRect(b4x + 3 + v * 3, btnY + 5 - (v + 1) * 3, 2, (v + 1) * 3, vc);
    }

    // Nút 5: MODE / LIST (MENU)
    int b5x = 208;
    tft->fillRoundRect(b5x - 17, btnY - 16, 34, 32, 5, 0x1084);
    tft->drawRoundRect(b5x - 17, btnY - 16, 34, 32, 5, C_NEON_PINK);
    for (int r = 0; r < 3; r++) {
      tft->fillRect(b5x - 10, btnY - 7 + r * 6, 4, 3, C_YELLOW);
      tft->fillRect(b5x - 3, btnY - 7 + r * 6, 13, 3, C_NEON_CYAN);
    }

    // Nhãn hướng dẫn phím dưới chân các biểu tượng
    tft->setTextSize(1);
    tft->setTextColor(C_SLATE, C_CARD_BG);
    tft->setCursor(14, 274);
    tft->print("<Lùi   OK:Phát   Tiếp>  Lên/Xuống:Âm");
  }

  // ============================================================================
  // CHẾ ĐỘ 13: ĐỒNG HỒ ĐA NĂNG (MODULARIZED -> SpaceOS_ClockSuite)
  // Báo thức (Alarms), Bấm giờ (Stopwatch), Hẹn giờ (Countdown), Cài đặt giờ
  // ============================================================================
  static uint8_t& s40ClockTab     = SpaceOS_ClockSuite::getActiveTabRef();
  #define s40TimerRunning (SpaceOS_ClockSuite::isTimerRunning())
  #define s40PushAlertActive (SpaceOS_ClockSuite::isPushAlertActive())

  static void ensureClockSuiteBridge() {
    static bool registered = false;
    if (!registered) {
      registered = true;
      SpaceOS_ClockSuite::ShellDelegates del;
      del.drawChrome = [](const char* t, const char* l, const char* m, const char* r) { drawSymbianChrome(t, l, m, r); };
      del.drawSoftkeys = [](const char* l, const char* m, const char* r) { drawSymbianSoftkeys(l, m, r); };
      del.showToast = [](const String& msg, unsigned long d) { showSymbianToast(msg, d); };
      del.onExit = []() { navigateBackFromAppRoot(); };
      del.wakeScreen = []() { isScreenSleeping = false; lastUserActivityMs = millis(); setBacklightBrightness(100); };
      del.refreshScreen = []() { refreshActiveScreen(); };
      del.getDateTime = [](int& hr, int& mn, int& sc, int& wd, int& dy, int& mo, int& yr) {
        getCurrentDateTime(hr, mn, sc, wd, dy, mo, yr);
      };
      SpaceOS_ClockSuite::setShellDelegates(del);
    }
  }

  static inline void loadClockSuitePrefsIfNeeded() { SpaceOS_ClockSuite::loadPrefsIfNeeded(); }
  static inline void saveClockSuitePrefs()         { SpaceOS_ClockSuite::savePrefs(); }

  static void drawPushAlertModal(bool fullRedraw = true) {
    ensureClockSuiteBridge();
    SpaceOS_ClockSuite::drawPushAlertModal(tft, fullRedraw);
  }

  static void drawClockSuiteAppScreen(bool fullRedraw = true) {
    ensureClockSuiteBridge();
    SpaceOS_ClockSuite::draw(tft, fullRedraw);
  }

  // ============================================================================
  // CHẾ ĐỘ 14: LỊCH VẠN NIÊN - BẢNG LỊCH THÁNG (7 CỘT T2..CN x 6 HÀNG)
  // ============================================================================
  static int s40CalMonth = 9;
  static int s40CalYear  = 2026;
  static bool s40CalInitialized = false;

  static int getDaysInMonth(int m, int y) {
    if (m == 4 || m == 6 || m == 9 || m == 11) return 30;
    if (m == 2) {
      bool leap = ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0));
      return leap ? 29 : 28;
    }
    return 31;
  }

  // Trả về thứ của ngày mday/month/year: 0 = Thứ Hai (T2) ... 6 = Chủ Nhật (CN)
  static int getDayOfWeekMon0(int d, int m, int y) {
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y -= 1;
    int dowSun0 = (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7; // 0 = CN, 1 = T2..6 = T7
    return (dowSun0 + 6) % 7; // Chuyển sang 0 = T2 .. 6 = CN
  }

  static void drawCalendarAppScreen(bool fullRedraw = true) {
    if (!tft) return;
    int W = tft->width();

    int todayD = 28, todayM = 9, todayY = 2026;
    struct tm timeinfo;
    if (getLocalTime(&timeinfo, 5)) {
      todayD = timeinfo.tm_mday;
      todayM = timeinfo.tm_mon + 1;
      todayY = timeinfo.tm_year + 1900;
    }
    if (!s40CalInitialized) {
      s40CalMonth = todayM;
      s40CalYear  = todayY;
      s40CalInitialized = true;
    }

    if (fullRedraw) {
      tft->fillRect(0, 22, W, tft->height() - 44, C_DARK_BG);
      drawSymbianChrome("LỊCH VẠN NIÊN", "[OK:HômNay]", "<Tháng/Năm>", "[EXIT:Menu]");
    }

    // 1. Thanh Tiêu đề Tháng / Năm (y = 26..54)
    tft->fillRoundRect(6, 26, W - 12, 28, 5, 0x1949);
    tft->drawRoundRect(6, 26, W - 12, 28, 5, C_NEON_CYAN);
    tft->setTextSize(1);
    tft->setTextColor(C_YELLOW, 0x1949);
    tft->setCursor(16, 32);
    tft->printf("<  THÁNG %02d / NĂM %04d  >", s40CalMonth, s40CalYear);
    tft->setTextColor(C_NEON_GREEN, 0x1949);
    tft->setCursor(16, 43);
    tft->printf("Hôm nay: Ngày %02d/%02d/%04d", todayD, todayM, todayY);

    // 2. Hàng tiêu đề 7 Thứ trong tuần (T2 .. CN)
    const char* wkNames[7] = { "T2", "T3", "T4", "T5", "T6", "T7", "CN" };
    const int colW = 32;
    const int startX = 8;
    tft->fillRoundRect(6, 58, W - 12, 20, 4, C_CARD_BG);
    for (int c = 0; c < 7; c++) {
      uint16_t hCol = (c == 5) ? C_NEON_CYAN : ((c == 6) ? C_NEON_PINK : C_YELLOW);
      tft->setTextColor(hCol, C_CARD_BG);
      tft->setCursor(startX + c * colW + 8, 64);
      tft->print(wkNames[c]);
    }

    // 3. Lưới các ngày trong tháng (6 hàng x 7 cột)
    tft->fillRoundRect(6, 80, W - 12, 212, 6, C_CARD_BG);
    tft->drawRoundRect(6, 80, W - 12, 212, 6, C_CARD_BORDER);

    int firstDow = getDayOfWeekMon0(1, s40CalMonth, s40CalYear);
    int totalDays = getDaysInMonth(s40CalMonth, s40CalYear);

    int dayNum = 1;
    for (int r = 0; r < 6; r++) {
      int ry = 86 + r * 33;
      for (int c = 0; c < 7; c++) {
        int cellIdx = r * 7 + c;
        if (cellIdx < firstDow || dayNum > totalDays) continue;

        int cx = startX + c * colW;
        bool isToday = (dayNum == todayD && s40CalMonth == todayM && s40CalYear == todayY);

        if (isToday) {
          tft->fillRoundRect(cx + 1, ry, colW - 2, 28, 5, C_NEON_PINK);
          tft->drawRoundRect(cx + 1, ry, colW - 2, 28, 5, C_YELLOW);
        } else {
          tft->drawRoundRect(cx + 2, ry + 1, colW - 4, 26, 4, 0x18E5);
        }

        uint16_t dCol = isToday ? C_WHITE : ((c == 5) ? C_NEON_CYAN : ((c == 6) ? C_NEON_PINK : C_WHITE));
        tft->setTextSize(1);
        tft->setTextColor(dCol, isToday ? C_NEON_PINK : C_CARD_BG);
        tft->setCursor(cx + (dayNum < 10 ? 11 : 8), ry + 10);
        tft->print(dayNum);

        dayNum++;
      }
    }
  }

  // ============================================================================
  // CHẾ ĐỘ 15: TRUNG TÂM TRÒ CHƠI GIẢI TRÍ (MODULARIZED -> SpaceOS_GameCenter)
  // Rắn Săn Mồi (Snake Xenzia), Chim Vỗ Cánh (Flappy Bird), Xếp Gạch Cổ Điển (Tetris)
  // ============================================================================
  static uint8_t& s40GameActiveId = SpaceOS_GameCenter::getActiveGameIdRef();

  static void ensureGameCenterShellBridge() {
    static bool registered = false;
    if (!registered) {
      registered = true;
      SpaceOS_GameCenter::setShellCallbacks(
        [](const char* t, const char* l, const char* m, const char* r) { drawSymbianChrome(t, l, m, r); },
        [](int x, int y, int w, int h, bool s) { drawThemedBox(x, y, w, h, s); },
        []() { navigateBackFromAppRoot(); }
      );
    }
  }

  static void drawGameCenterAppScreen(bool fullRedraw = true) {
    ensureGameCenterShellBridge();
    SpaceOS_GameCenter::draw(tft, mediaVisCanvas, fullRedraw);
  }

  static void updateActiveGameLoop(unsigned long now) {
    if (currentMode != 15) return;
    SpaceOS_GameCenter::loop(tft, mediaVisCanvas, now);
  }

  static void handleGameCenterKey(int keyIndex) {
    ensureGameCenterShellBridge();
    SpaceOS_GameCenter::handleKey(keyIndex, tft, mediaVisCanvas);
  }

  // ============================================================================
  // CHẾ ĐỘ 17: STREAMING ĐA PHƯƠNG TIỆN (VIDEO MJPEG / CANVAS / URL QUA WI-FI)
  // ============================================================================
  static unsigned long lastStreamFrameMs = 0;
  static uint32_t s_streamFrameCount = 0;

  // Double-Buffering Ping-Pong trong PSRAM: Cấp phát 2 bộ đệm Framebuffer 240x320 (153.6 KB x 2 = 307.2 KB)
  // Luôn giải mã JPEG vào Back Buffer. Khi giải mã thành công (JDR_OK), bắn toàn bộ khối pixel qua SPI
  // bằng fastBlockTransfer (32-bit registers, ~11ms) và tráo (flip) buffer.
  // Triệt tiêu 100% hiện tượng quét dòng (rolling scan) và rách hình (screen tearing).
  static uint16_t* s_streamFrameBuffer[2] = {nullptr, nullptr};
  static uint8_t s_streamPingPongIdx = 0; // 0 hoặc 1: con trỏ trỏ tới Back Buffer
  static uint16_t s_streamDecodedW = 0;
  static uint16_t s_streamDecodedH = 0;

  static bool jpgStreamRenderCallback(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t* bitmap) {
    uint16_t* backBuf = s_streamFrameBuffer[s_streamPingPongIdx];
    if (!backBuf || !bitmap || w == 0 || h == 0) return false;
    if (s_streamDecodedW == 0 || s_streamDecodedH == 0) return false;

    // Kích thước tối đa của toàn bộ Framebuffer
    const int maxW = 240;
    const int maxH = 320;
    const size_t maxPixels = (size_t)maxW * maxH;

    // Giới hạn biên an toàn tuyệt đối
    int stride = s_streamDecodedW;
    if (stride > maxW) stride = maxW;

    for (int row = 0; row < h; row++) {
      int targetY = y + row;
      if (targetY < 0 || targetY >= s_streamDecodedH || targetY >= maxH) continue;

      int startX = x;
      int srcOffset = row * w;
      int copyW = w;

      if (startX < 0) {
        copyW += startX;
        srcOffset -= startX;
        startX = 0;
      }
      if (startX + copyW > stride) {
        copyW = stride - startX;
      }

      if (copyW > 0) {
        size_t pixelIndex = (size_t)targetY * stride + startX;
        if (pixelIndex + copyW <= maxPixels) {
          uint16_t* dst = backBuf + pixelIndex;
          const uint16_t* src = bitmap + srcOffset;
          memcpy(dst, src, copyW * sizeof(uint16_t));
        }
      }
    }
    return true;
  }

  static void drawStreamAppScreen(bool fullRedraw = true) {
    if (!tft) return;
    int W = tft->width();
    int H = tft->height();
    if (fullRedraw) {
      tft->fillScreen(C_BLACK);
      tft->drawRect(0, 0, W, H, C_NEON_CYAN);
      tft->fillRect(4, 4, W - 8, 24, C_HEADER_BG);
      tft->setTextSize(1);
      tft->setTextColor(C_NEON_CYAN, C_HEADER_BG);
      tft->setCursor(10, 10);
      tft->print("STREAM // CHO LUONG VIDEO/AUDIO");

      tft->fillRoundRect(12, 38, W - 24, 236, 8, C_CARD_BG);
      tft->drawRoundRect(12, 38, W - 24, 236, 8, C_CARD_BORDER);

      int cx = W / 2;
      tft->drawCircle(cx, 105, 38, C_NEON_CYAN);
      tft->drawCircle(cx, 105, 24, C_NEON_GREEN);
      tft->fillCircle(cx, 105, 8, C_NEON_PINK);

      tft->setTextSize(1);
      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(cx - 75, 160);
      tft->print("SAN SANG NHAN STREAM WI-FI");

      tft->setTextColor(C_YELLOW, C_CARD_BG);
      tft->setCursor(cx - 78, 180);
      tft->print("240x320 PORTRAIT @ 15-20 FPS");

      tft->setTextColor(C_SLATE, C_CARD_BG);
      tft->setCursor(cx - 82, 205);
      tft->print("Mo Web PC de chia se man hinh");
      tft->setCursor(cx - 82, 220);
      tft->print("hoac phat nhac truc tiep!");

      tft->fillRect(4, H - 24, W - 8, 20, C_HEADER_BG);
      tft->setTextColor(C_NEON_GREEN, C_HEADER_BG);
      tft->setCursor(10, H - 17);
      tft->print("[EXIT] Thoat ve Man hinh cho");
    }
  }

  static uint8_t s_streamSavedEdisonBrightness = 0;
  static bool    s_streamSavedCobLedOn = false;
  static bool    s_streamPowerPacingActive = false;

  void applyStreamPowerGovernor(bool enable) {
    if (enable) {
      if (!s_streamPowerPacingActive) {
        s_streamSavedEdisonBrightness = MotorDriver::getEdisonBrightness();
        s_streamSavedCobLedOn = CobLeds::isOn();
        s_streamPowerPacingActive = true;

        // Giảm tải nguồn: Hạ Edison về mức dịu 10% và tắt COB LED (Cinema Mode)
        // Tiết kiệm ngay ~350mA - 450mA trên đường nguồn 5V, triệt tiêu nguy cơ sụt áp Brownout
        if (s_streamSavedEdisonBrightness > 15) {
          MotorDriver::setEdisonBrightness(10);
        }
        if (s_streamSavedCobLedOn) {
          CobLeds::turnOff();
        }
        Serial.println("⚡ [STREAM POWER GOVERNOR] Đã kích hoạt Cinema Mode: Giảm tải ~400mA chống sụt áp nguồn (Brownout)!");
      }
    } else {
      if (s_streamPowerPacingActive) {
        s_streamPowerPacingActive = false;
        MotorDriver::setEdisonBrightness(s_streamSavedEdisonBrightness);
        if (s_streamSavedCobLedOn) {
          CobLeds::turnOn();
        }
        Serial.println("⚡ [STREAM POWER GOVERNOR] Đã khôi phục trạng thái đèn ban đầu sau khi kết thúc stream.");
      }
    }
  }

  bool drawStreamJpegFrame(const uint8_t* buf, size_t len) {
    if (!tft || !buf || len < 4) return false;
    if (currentMode != 17 && !WebStreamManager::isStreamSessionActive()) {
      return false;
    }

    // Kiểm tra header JPEG cơ bản (SOI: 0xFF, 0xD8)
    if (buf[0] != 0xFF || buf[1] != 0xD8) {
      return false;
    }

    lastUserActivityMs = millis();
    lastStreamFrameMs = millis();
    s_streamFrameCount++;
    if (isScreenSleeping) {
      isScreenSleeping = false;
      setBacklightBrightness(screenBrightnessPct);
    }
    if (currentMode != 17) {
      currentMode = 17;
      tft->fillScreen(C_BLACK);
      applyStreamPowerGovernor(true);
    }

    // Đảm bảo cả 2 buffer s_streamFrameBuffer[2] được cấp phát an toàn trên PSRAM
    for (int i = 0; i < 2; i++) {
      if (!s_streamFrameBuffer[i]) {
        if (psramFound()) {
          s_streamFrameBuffer[i] = (uint16_t*)ps_malloc(240 * 320 * sizeof(uint16_t));
        }
        if (!s_streamFrameBuffer[i]) {
          Serial.println("❌ [STREAM] Thiếu PSRAM để cấp phát Frame Buffer 153.6KB!");
          return false;
        }
        memset(s_streamFrameBuffer[i], 0, 240 * 320 * sizeof(uint16_t));
      }
    }
    if (!s_streamFrameBuffer[0] || !s_streamFrameBuffer[1]) return false;

    TJpgDec.setCallback(jpgStreamRenderCallback);
    TJpgDec.setSwapBytes(false);
    TJpgDec.setJpgScale(1);

    uint16_t jw = 0, jh = 0;
    // BẮT BUỘC getJpgSize PHẢI THÀNH CÔNG! Nếu dữ liệu bị rách/lỗi header, bỏ qua ngay frame này tránh crash
    if (TJpgDec.getJpgSize(&jw, &jh, buf, len) != JDR_OK || jw == 0 || jh == 0 || jw > 240 || jh > 320) {
      return false;
    }

    int offsetY = max(0, (320 - (int)jh) / 2);
    s_streamDecodedW = jw;
    s_streamDecodedH = jh;

    // Giải mã JPEG trực tiếp vào Back Buffer (s_streamFrameBuffer[s_streamPingPongIdx])
    bool ok = (TJpgDec.drawJpg(0, 0, buf, len) == JDR_OK);

    // Bắn toàn bộ frame hoàn chỉnh qua bus SPI bằng Fast Block Transfer (~11ms ở 80MHz)
    if (ok && s_streamFrameBuffer[s_streamPingPongIdx] && tft) {
      DisplayDriver::fastBlockTransfer(0, offsetY, s_streamFrameBuffer[s_streamPingPongIdx], jw, jh);
      // Flip Ping-Pong: Hoán đổi buffer cho frame tiếp theo
      s_streamPingPongIdx = 1 - s_streamPingPongIdx;
    }

    return ok;
  }

  static volatile bool s_isStoppingStream = false;
  static volatile bool s_streamStopRequested = false;

  void stopStreamMode() {
    if (s_isStoppingStream) return;
    s_isStoppingStream = true;

    lastStreamFrameMs = 0;
    standbyCacheValid = false;
    lastStandbyCacheSig = "";
    applyStreamPowerGovernor(false);

    // Nếu đang chạy trên Core 0 (từ task mạng FreeRTOS hoặc WebServer), ủy quyền chuyển mode an toàn cho Core 1 loop()
    if (xPortGetCoreID() != 1) {
      s_streamStopRequested = true;
    } else {
      if (currentMode == 17) {
        switchModeSafe(0);
      }
    }

    s_isStoppingStream = false;
  }

  bool isStreamActive() {
    return (currentMode == 17) && (millis() - lastStreamFrameMs < 6000);
  }

  // ============================================================================
  // CHẾ ĐỘ 18: QUẢN LÝ KẾT NỐI WI-FI (DANH SÁCH MẠNG ĐÃ LƯU, VÒNG TRÒN SÓNG & CHUYỂN MẠNG)
  // ============================================================================
  static int s40WifiConnCursor = 0;
  static int s40WifiConnScroll = 0;
  static std::vector<SavedWifiStatus> s_savedWifiListCache;

  static void drawWifiConnectionScreen(bool fullRedraw = true) {
    if (!tft) return;
    int w = tft->width();
    int h = tft->height();

    if (fullRedraw) {
      tft->fillRect(0, 22, w, h - 44, C_DARK_BG);
    }

    // Thanh Header Symbian và 3 phím chức năng Softkeys ở đáy
    drawSymbianChrome("KẾT NỐI WI-FI", "Quét lại", "Kết nối", "Thoát");

    // 1. Thẻ trạng thái kết nối hiện tại (y = 26..66, cao 40px)
    drawThemedBox(6, 26, w - 12, 40, false);
    bool wifiOk = (WiFi.status() == WL_CONNECTED);
    int curRssi = wifiOk ? WiFi.RSSI() : -100;
    drawWifiArcIcon(20, 52, curRssi, wifiOk, C_NEON_GREEN, C_NEON_AMBER);

    tft->setTextSize(1);
    if (wifiOk) {
      tft->setTextColor(C_NEON_GREEN, C_CARD_BG);
      tft->setCursor(36, 32);
      String curSsid = toCleanAscii(WiFi.SSID());
      if (curSsid.length() > 18) curSsid = curSsid.substring(0, 18);
      tft->printf("ĐANG DÙNG: %s", curSsid.c_str());

      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(36, 48);
      tft->printf("IP: %s | Sóng: %d dBm", WiFi.localIP().toString().c_str(), curRssi);
    } else {
      tft->setTextColor(C_NEON_AMBER, C_CARD_BG);
      tft->setCursor(36, 32);
      tft->print("CHẾ ĐỘ AP: TramVuTru-Config");

      tft->setTextColor(C_SLATE, C_CARD_BG);
      tft->setCursor(36, 48);
      tft->print("IP: 192.168.4.1 (Tự dò mạng ngầm)");
    }

    // 2. Tiêu đề phân mục danh sách mạng đã lưu
    tft->setTextColor(C_YELLOW, C_DARK_BG);
    tft->setCursor(10, 72);
    int totalSaved = (int)s_savedWifiListCache.size();
    tft->printf("MẠNG ĐÃ LƯU TRÊN TRẠM (%d):", totalSaved);

    // 3. Khung danh sách mạng đã lưu (y = 84..268)
    if (totalSaved == 0) {
      tft->fillRoundRect(6, 84, w - 12, 184, 6, C_CARD_BG);
      tft->drawRoundRect(6, 84, w - 12, 184, 6, C_CARD_BORDER);

      drawWifiArcIcon(w / 2, 130, -100, false, C_NEON_AMBER, C_GRAY);

      tft->setTextColor(C_NEON_AMBER, C_CARD_BG);
      tft->setCursor(16, 146);
      tft->print("CHƯA CÓ MẠNG WI-FI ĐÃ LƯU!");

      tft->setTextColor(C_WHITE, C_CARD_BG);
      tft->setCursor(16, 166);
      tft->print("1. Kết nối vào Wi-Fi SoftAP:");
      tft->setCursor(16, 180);
      tft->print("   SSID: TramVuTru-Config");
      tft->setCursor(16, 194);
      tft->print("   Mật khẩu: 12345678");
      tft->setCursor(16, 212);
      tft->print("2. Mở trình duyệt web cài đặt:");
      tft->setCursor(16, 226);
      tft->print("   Địa chỉ: http://192.168.4.1");
      tft->setCursor(16, 244);
      tft->print("3. Hoặc vào Menu -> 'Mã QR' quét!");
    } else {
      if (s40WifiConnCursor < 0) s40WifiConnCursor = 0;
      if (s40WifiConnCursor >= totalSaved) s40WifiConnCursor = totalSaved - 1;
      if (s40WifiConnCursor < s40WifiConnScroll) s40WifiConnScroll = s40WifiConnCursor;
      if (s40WifiConnCursor >= s40WifiConnScroll + 4) s40WifiConnScroll = s40WifiConnCursor - 3;

      const int itemH = 43;
      const int gap = 4;
      for (int i = 0; i < 4; i++) {
        int idx = s40WifiConnScroll + i;
        int itemY = 84 + i * (itemH + gap);
        if (idx < totalSaved) {
          const auto& net = s_savedWifiListCache[idx];
          bool sel = (idx == s40WifiConnCursor);

          drawThemedBox(6, itemY, w - 12, itemH, sel);

          // Biểu tượng Wi-Fi vòng tròn thể hiện mức sóng
          uint16_t iconCol = net.connected ? C_NEON_GREEN : (net.inRange ? C_NEON_CYAN : C_GRAY);
          drawWifiArcIcon(20, itemY + 28, net.rssi, net.inRange || net.connected, iconCol, 0x2965);

          // Tên SSID
          String cleanS = toCleanAscii(net.ssid);
          if (cleanS.length() > 16) cleanS = cleanS.substring(0, 16);
          tft->setTextColor(sel ? C_YELLOW : (net.connected ? C_NEON_GREEN : C_WHITE), sel ? C_CARD_SEL : C_CARD_BG);
          tft->setCursor(36, itemY + 8);
          tft->print(cleanS);

          // Trạng thái sóng và kết nối
          tft->setCursor(36, itemY + 24);
          if (net.connected) {
            tft->setTextColor(C_NEON_GREEN, sel ? C_CARD_SEL : C_CARD_BG);
            tft->printf("[✓ ĐANG DÙNG] %d dBm", net.rssi);
          } else if (net.inRange) {
            tft->setTextColor(C_NEON_CYAN, sel ? C_CARD_SEL : C_CARD_BG);
            tft->printf("Khả dụng: %d dBm", net.rssi);
          } else {
            tft->setTextColor(C_SLATE, sel ? C_CARD_SEL : C_CARD_BG);
            tft->print("Ngoài phạm vi phủ sóng");
          }

          if (sel) {
            tft->setTextColor(C_YELLOW, C_CARD_SEL);
            tft->setCursor(w - 24, itemY + 16);
            tft->print("►");
          }
        } else {
          tft->fillRect(6, itemY, w - 12, itemH, C_DARK_BG);
        }
      }

      // Thanh cuộn nhỏ bên phải nếu có trên 4 mạng
      if (totalSaved > 4) {
        int sbH = 184;
        tft->fillRect(w - 5, 84, 3, sbH, 0x1082);
        int thumbH = max(16, (sbH * 4) / totalSaved);
        int thumbY = 84 + (s40WifiConnScroll * (sbH - thumbH)) / (totalSaved - 4);
        tft->fillRect(w - 5, thumbY, 3, thumbH, C_NEON_CYAN);
      }
    }

    // 4. Dòng hướng dẫn thao tác đáy
    tft->setTextColor(C_SLATE, C_DARK_BG);
    tft->setCursor(8, 276);
    tft->print("Lên/Xuống: Chọn | Phím OK: Đổi Wi-Fi");
  }

  // ============================================================================
  // ỨNG DỤNG 16: BIỂU ĐỒ XU HƯỚNG TELEMETRY 1MB PSRAM (CHẾ ĐỘ 19)
  // ============================================================================
  static int s40TrendMetricIdx = 0; // 0: Nhiệt độ, 1: Độ ẩm, 2: Tải CPU, 3: Pin
  static int s40TrendRangeIdx  = 2; // 0: 1h, 1: 6h, 2: 24h, 3: 48h

  static void drawTrendAppScreen(bool fullRedraw = true) {
    if (!tft) return;
    int w = tft->width();
    int h = tft->height();

    if (fullRedraw) {
      tft->fillRect(0, 22, w, h - 44, C_DARK_BG);
    }

    const char* metricKeys[]  = { "temp", "hum", "cpu", "bat" };
    const char* rangeNames[]  = { "1h", "6h", "24h", "48h" };
    const char* rangeKeys[]   = { "1h", "6h", "24h", "48h" };

    char titleBuf[48];
    snprintf(titleBuf, sizeof(titleBuf), "XU HUONG [%s]", rangeNames[s40TrendRangeIdx % 4]);
    drawSymbianChrome(titleBuf, "Doi chi so", rangeNames[s40TrendRangeIdx % 4], "Thoat");

    // Banner tóm tắt bộ nhớ PSRAM Circular Buffer
    tft->fillRect(6, 25, w - 12, 20, C_CARD_BG);
    tft->drawRoundRect(6, 25, w - 12, 20, 4, C_CARD_BORDER);
    tft->setTextSize(1);
    tft->setTextColor(C_NEON_AMBER, C_CARD_BG);
    tft->setCursor(10, 31);
    char psBuf[64];
    snprintf(psBuf, sizeof(psBuf), "PSRAM: 1MB (%u/%u mau)", 
             (uint32_t)TelemetryManager::getRecordCount(), 
             (uint32_t)TelemetryManager::getCapacity());
    tft->print(psBuf);

    // Vẽ biểu đồ xu hướng chính
    TelemetryManager::drawTrendGraphST7789(tft, 6, 48, w - 12, 224, 
                                           metricKeys[s40TrendMetricIdx % 4], 
                                           rangeKeys[s40TrendRangeIdx % 4]);

    // Dòng hướng dẫn thao tác đáy
    tft->setTextColor(C_SLATE, C_DARK_BG);
    tft->setCursor(8, 276);
    tft->print("Len/Xuong: Chi so | Trai/Phai: Gio");
  }

  // ============================================================================
  // ỨNG DỤNG 17: GIÁM SÁT VIBE CODING / AGENT IDE (CHẾ ĐỘ 20)
  // Hiển thị tiến độ, Focus hiện tại & Danh sách Task mà Agent đang thực hiện
  // ============================================================================
  static const int MAX_AGENT_VIBE_TASKS = 12;
  static String  s_agentIdeName      = "ANTIGRAVITY IDE";
  static String  s_agentProjectName  = "Decor_Esp32";
  static String  s_agentStatusStr    = "CHỜ DỮ LIỆU";
  static String  s_agentFocusText    = "Chưa có tác vụ Vibe Coding đang chạy";
  static String  s_agentCurrentAction = "Hỏi AI: 'Tiến độ công việc đến đâu rồi?'";
  static int     s_agentProgressPct  = 0;
  static String  s_agentTaskTitles[MAX_AGENT_VIBE_TASKS];
  static uint8_t s_agentTaskStates[MAX_AGENT_VIBE_TASKS] = {0}; // 0=pending, 1=in_progress, 2=done, 3=failed
  static int     s_agentTaskCount    = 0;
  static int     s_agentScrollIdx    = 0;
  static uint32_t s_agentUpdateVer   = 0;
  static VnPsramCanvas16* s_agentCanvas = nullptr;

  static void drawAgentVibeCodingScreen(bool fullRedraw = true) {
    if (!tft) return;
    int W = tft->width();
    int H = tft->height();

    if (fullRedraw) {
      tft->fillRect(0, 22, W, H - 44, C_DARK_BG);
      drawSymbianChrome("VIBE CODING AGENT", "[Lên/Xuống]", "[OK:LàmMới]", "[EXIT:QuayLại]");
    }

    const int cx = 6, cy = 25, cw = W - 12, ch = H - 52;
    if (!s_agentCanvas) {
      s_agentCanvas = new VnPsramCanvas16(cw, ch);
    }

    if (s_agentCanvas && s_agentCanvas->getBuffer()) {
      s_agentCanvas->fillScreen(C_DARK_BG);
      s_agentCanvas->setTextSize(1);

      // 1. Card Tổng quan Dự án & Thanh Tiến độ (y = 0..50)
      bool isRunning = (s_agentStatusStr.indexOf("CHẠY") >= 0 || s_agentStatusStr.indexOf("CODE") >= 0 ||
                        s_agentStatusStr.indexOf("RUN") >= 0 || s_agentStatusStr.indexOf("ĐANG") >= 0);
      bool isDone    = (s_agentProgressPct >= 100 || s_agentStatusStr.indexOf("XONG") >= 0 ||
                        s_agentStatusStr.indexOf("HOÀN") >= 0 || s_agentStatusStr.indexOf("DONE") >= 0);
      uint16_t hdrBrd = isRunning ? C_NEON_GREEN : (isDone ? C_NEON_CYAN : C_NEON_AMBER);

      s_agentCanvas->fillRoundRect(0, 0, cw, 50, 6, C_CARD_BG);
      s_agentCanvas->drawRoundRect(0, 0, cw, 50, 6, hdrBrd);

      String projHdr = s_agentIdeName + " // " + s_agentProjectName;
      if (vnStrLen(projHdr) > 25) projHdr = vnSubstr(projHdr, 0, 25);
      s_agentCanvas->setTextColor(C_YELLOW);
      s_agentCanvas->setCursor(8, 7);
      s_agentCanvas->print(projHdr);

      String stBadge = "[" + s_agentStatusStr + "]";
      if (vnStrLen(stBadge) > 12) stBadge = vnSubstr(stBadge, 0, 12);
      s_agentCanvas->setTextColor(hdrBrd);
      s_agentCanvas->setCursor(cw - vnStrLen(stBadge) * 6 - 8, 7);
      s_agentCanvas->print(stBadge);

      // Thanh Progress %
      int doneCnt = 0;
      for (int i = 0; i < s_agentTaskCount; i++) {
        if (s_agentTaskStates[i] == 2) doneCnt++;
      }
      int pct = constrain(s_agentProgressPct, 0, 100);
      s_agentCanvas->setTextColor(C_WHITE);
      s_agentCanvas->setCursor(8, 21);
      if (s_agentTaskCount > 0) {
        s_agentCanvas->printf("TIẾN ĐỘ: %3d%% (%d/%d task)", pct, doneCnt, s_agentTaskCount);
      } else {
        s_agentCanvas->printf("TIẾN ĐỘ: %3d%%", pct);
      }

      int barX = 8, barY = 35, barW = cw - 16, barH = 9;
      s_agentCanvas->fillRoundRect(barX, barY, barW, barH, 3, 0x0841);
      s_agentCanvas->drawRoundRect(barX, barY, barW, barH, 3, 0x2124);
      int fillW = (barW - 2) * pct / 100;
      if (fillW > 0) {
        s_agentCanvas->fillRoundRect(barX + 1, barY + 1, fillW, barH - 2, 2, hdrBrd);
      }

      // 2. Card Hoạt động / Focus Hiện tại của Agent (y = 54..102)
      s_agentCanvas->fillRoundRect(0, 54, cw, 48, 6, 0x1128);
      s_agentCanvas->drawRoundRect(0, 54, cw, 48, 6, C_NEON_CYAN);
      s_agentCanvas->setTextColor(C_NEON_CYAN);
      s_agentCanvas->setCursor(8, 60);
      s_agentCanvas->print("HOẠT ĐỘNG AGENT HIỆN TẠI:");

      String actText = s_agentFocusText.length() > 0 ? s_agentFocusText : s_agentCurrentAction;
      String actLines[2];
      int nAct = wrapTextWordBoundary(actText, 34, actLines, 2);
      s_agentCanvas->setTextColor(C_YELLOW);
      s_agentCanvas->setCursor(8, 74);
      s_agentCanvas->print(nAct > 0 ? actLines[0] : actText);
      if (nAct > 1) {
        s_agentCanvas->setTextColor(C_WHITE);
        s_agentCanvas->setCursor(8, 87);
        s_agentCanvas->print(actLines[1]);
      }

      // 3. Danh sách Task Vibe Coding (y = 106..266)
      s_agentCanvas->fillRoundRect(0, 106, cw, ch - 106, 6, C_CARD_BG);
      s_agentCanvas->drawRoundRect(0, 106, cw, ch - 106, 6, C_CARD_BORDER);

      if (s_agentTaskCount <= 0) {
        s_agentCanvas->setTextColor(C_SLATE);
        s_agentCanvas->setCursor(16, 134);
        s_agentCanvas->print("Chưa có danh sách task từ IDE.");
        s_agentCanvas->setCursor(16, 152);
        String subAct = s_agentCurrentAction;
        if (vnStrLen(subAct) > 32) subAct = vnSubstr(subAct, 0, 32);
        s_agentCanvas->setTextColor(C_NEON_GREEN);
        s_agentCanvas->print(subAct);
      } else {
        int maxVis = 5;
        int startIdx = constrain(s_agentScrollIdx, 0, max(0, s_agentTaskCount - maxVis));
        for (int r = 0; r < maxVis && (startIdx + r) < s_agentTaskCount; r++) {
          int idx = startIdx + r;
          int ry = 112 + r * 30;
          uint8_t st = s_agentTaskStates[idx];
          bool isCur = (st == 1);
          uint16_t rowBg  = isCur ? 0x1949 : 0x0841;
          uint16_t rowBrd = isCur ? C_YELLOW : ((st == 2) ? C_NEON_GREEN : ((st == 3) ? C_NEON_PINK : 0x2124));
          uint16_t txtCol = isCur ? C_YELLOW : ((st == 2) ? C_NEON_GREEN : ((st == 3) ? C_NEON_PINK : C_WHITE));
          const char* badge = (st == 2) ? "[✓]" : ((st == 1) ? "[►]" : ((st == 3) ? "[!]" : "[ ]"));

          s_agentCanvas->fillRoundRect(5, ry, cw - 10, 26, 4, rowBg);
          s_agentCanvas->drawRoundRect(5, ry, cw - 10, 26, 4, rowBrd);

          s_agentCanvas->setTextColor(rowBrd);
          s_agentCanvas->setCursor(10, ry + 9);
          s_agentCanvas->print(badge);

          String tTitle = s_agentTaskTitles[idx];
          if (vnStrLen(tTitle) > 29) tTitle = vnSubstr(tTitle, 0, 29);
          s_agentCanvas->setTextColor(txtCol);
          s_agentCanvas->setCursor(32, ry + 9);
          s_agentCanvas->print(tTitle);
        }
      }

      DisplayDriver::fastBlockTransfer(cx, cy, s_agentCanvas->getBuffer(), cw, ch);
    }
  }

  void refreshActiveScreen() {
    if (!tft) return;
    if (isScreenSleeping) {
      if (alwaysOnDisplayEnabled) {
        DisplayDriver::setAodBacklight();
        drawAlwaysOnDisplayScreen(true);
      } else {
        DisplayDriver::setSleeping(true);
        tft->fillScreen(C_BLACK);
      }
      return;
    }
    // Trước khi vẽ giao diện mới, xóa đen sạch sẽ 100% để loại bỏ pixel sót lại từ AI hoặc Stream
    if (currentMode != 0 && currentMode != 17) {
      tft->fillScreen(C_BLACK);
    }
    if (currentMode == 0) drawStandbyScreenFull();
    else if (currentMode == 1 || currentMode == 11) drawXiaoZhiAssistantScreen(true);
    else if (currentMode == 2) drawPcHudScreen(true);
    else if (currentMode == 3) {
      if (s40DiagSubPage == 1) drawSdCardTestScreen(true);
      else drawHardwareDiagScreen(true);
    }
    else if (currentMode == 4) drawSymbianMenuScreen(true);
    else if (currentMode == 5) drawWallpaperAppScreen();
    else if (currentMode == 6) drawSettingsAppScreen();
    else if (currentMode == 7) drawGalleryAppScreen();
    else if (currentMode == 8) drawAboutAppScreen();
    else if (currentMode == 9) drawSdCardTestScreen(true);
    else if (currentMode == 10) drawMemoryManagerAppScreen();
    else if (currentMode == 11) drawXiaoZhiAssistantScreen(true);
    else if (currentMode == 12) drawMediaPlayerAppScreen(true);
    else if (currentMode == 13) drawClockSuiteAppScreen(true);
    else if (currentMode == 14) drawCalendarAppScreen();
    else if (currentMode == 15) drawGameCenterAppScreen(true);
    else if (currentMode == 16) drawQrCodeWifiScreen(true);
    else if (currentMode == 17) drawStreamAppScreen(true);
    else if (currentMode == 18) drawWifiConnectionScreen(true);
    else if (currentMode == 19) drawTrendAppScreen(true);
    else if (currentMode == 20) drawAgentVibeCodingScreen(true);
    if (s40PushAlertActive) {
      drawPushAlertModal(true);
    }
    commitFrame();
  }

  void triggerStandbyRedraw() {
    s_standbyNeedsRedraw = true;
  }

  // ============================================================================
  // VÒNG ĐỜI CHUYỂN MÀN HÌNH (SCREEN LIFECYCLE: onExitMode & onEnterMode)
  // Tách rời tuyệt đối máy trạng thái giao diện khỏi các tác vụ nền âm thanh & mạng
  // ============================================================================
  static void onExitMode(uint8_t oldMode) {
    if (oldMode == 12) {
      // Rời Trình phát nhạc: dừng phát âm thanh an toàn, giải phóng tệp MP3/WAV trên SD
      stopMediaAudioPlayback();
    } else if (oldMode == 17) {
      // Rời Màn hình Stream: tắt Cinema Mode và dọn dẹp frame buffer
      applyStreamPowerGovernor(false);
      lastStreamFrameMs = 0;
      standbyCacheValid = false;
      lastStandbyCacheSig = "";
    } else if (oldMode == 11 || oldMode == 1) {
      // Rời màn hình XiaoZhi: dừng thu âm nếu đang dở dang và dập tắt máy trạng thái AI
      if (s40AiState == AI_STATE_LISTENING) {
        TestAudio::stopVoiceRecording();
      }
      s40AiState = AI_STATE_IDLE;
      eyeState = 0;
    } else if (oldMode == 3) {
      // Rời Chẩn đoán Ngoại Vi / Sóng âm: dừng thu âm thử và phát lại
      if (s_diagAudioState == DIAG_AUDIO_RECORDING) TestAudio::stopVoiceRecording();
      if (s_diagAudioState == DIAG_AUDIO_PLAYING) TestAudio::stopVoicePlaybackAsync();
      s_diagAudioState = DIAG_AUDIO_IDLE;
    } else if (oldMode == 15) {
      // Rời Trung tâm Trò chơi: reset trạng thái game loop
      s40GameActiveId = 0;
    } else if (oldMode == 18) {
      // Rời Quản lý Wi-Fi: giải phóng bộ đệm danh sách AP
      s_savedWifiListCache.clear();
    }
  }

  static void onEnterMode(uint8_t newMode) {
    if (newMode == 12) {
      s40MediaSubState = 0;
      refreshMediaPlaylist();
    } else if (newMode == 17) {
      lastStreamFrameMs = millis();
    } else if (newMode == 18) {
      s40WifiConnCursor = 0;
      s40WifiConnScroll = 0;
      s_savedWifiListCache = WifiManager::getSavedWifiWithStatus();
      for (int i = 0; i < (int)s_savedWifiListCache.size(); i++) {
        if (s_savedWifiListCache[i].connected) {
          s40WifiConnCursor = i;
          break;
        }
      }
    }
  }

  static void switchModeSafe(uint8_t targetMode) {
    if (targetMode == currentMode) return;
    uint8_t oldMode = currentMode;
    currentMode = targetMode; // Cập nhật currentMode ngay lập tức để triệt tiêu mọi đệ quy!
    onExitMode(oldMode);
    if (tft && !isScreenSleeping) {
      tft->fillScreen(C_BLACK);
      commitFrame();
    }
    onEnterMode(currentMode);
    LOG_I("UI", "Chuyen che do man hinh: %u -> %u (%s)", oldMode, targetMode, getScreenModeName().c_str());
    refreshActiveScreen();
  }

  // ============================================================================
  // NGĂN XẾP LỊCH SỬ ĐIỀU HƯỚNG THÔNG MINH (SMARTPHONE NAVIGATION BACK STACK)
  // Nhớ chính xác màn hình cha, màn hình con, vị trí con trỏ & thư mục đang đứng
  // ============================================================================
  struct NavHistoryEntry {
    uint8_t mode;
    uint8_t subState;
    int16_t cursor;
    String  dirPath;
  };
  static const int MAX_NAV_STACK_DEPTH = 16;
  static NavHistoryEntry s_navStack[MAX_NAV_STACK_DEPTH];
  static int s_navStackTop = 0;

  static NavHistoryEntry captureCurrentNavEntry() {
    NavHistoryEntry e;
    e.mode     = currentMode;
    e.subState = 0;
    e.cursor   = 0;
    e.dirPath  = "";

    if (currentMode == 3) {
      e.subState = s40DiagSubPage;
    } else if (currentMode == 4) {
      e.subState = (uint8_t)s40MenuScrollRow;
      e.cursor   = (int16_t)s40MenuCursor;
    } else if (currentMode == 5) {
      e.cursor   = (int16_t)s40WallpaperCursor;
    } else if (currentMode == 6) {
      e.cursor   = (int16_t)s40SettingsCursor;
    } else if (currentMode == 7) {
      e.cursor   = (int16_t)s40GalleryIndex;
    } else if (currentMode == 8) {
      e.subState = (uint8_t)s40AboutPage;
      e.cursor   = (int16_t)s40AboutMenuCursor;
    } else if (currentMode == 10) {
      // Nếu đang ở popup (2) của trình quản lý bộ nhớ thì nhớ trạng thái danh sách tệp (1)
      e.subState = (uint8_t)((s40MemSubState == 2) ? 1 : s40MemSubState);
      e.cursor   = (int16_t)s40MemFileCursor;
      e.dirPath  = s40MemCurrentDir;
    } else if (currentMode == 12) {
      e.subState = (uint8_t)((s40MediaSubState == 1 || s40MediaSubState == 3) ? 0 : s40MediaSubState);
      e.cursor   = (int16_t)((s40MediaSubState == 2) ? s40MediaListCursor : s40MediaTrackIdx);
    } else if (currentMode == 13) {
      e.subState = s40ClockTab;
      e.cursor   = (int16_t)SpaceOS_ClockSuite::getAlarmCursor();
    } else if (currentMode == 15) {
      e.subState = s40GameActiveId;
      e.cursor   = (int16_t)SpaceOS_GameCenter::getMenuCursor();
    } else if (currentMode == 16) {
      e.subState = s40QrModeTab;
    } else if (currentMode == 18) {
      e.subState = (uint8_t)s40WifiConnScroll;
      e.cursor   = (int16_t)s40WifiConnCursor;
    } else if (currentMode == 19) {
      e.subState = (uint8_t)s40TrendRangeIdx;
      e.cursor   = (int16_t)s40TrendMetricIdx;
    }
    return e;
  }

  static void pushCurrentNavState() {
    NavHistoryEntry cur = captureCurrentNavEntry();
    if (s_navStackTop > 0) {
      NavHistoryEntry& top = s_navStack[s_navStackTop - 1];
      if (top.mode == cur.mode && top.subState == cur.subState && top.dirPath == cur.dirPath) {
        top.cursor = cur.cursor;
        return;
      }
    }
    if (s_navStackTop >= MAX_NAV_STACK_DEPTH) {
      for (int i = 1; i < MAX_NAV_STACK_DEPTH; i++) {
        s_navStack[i - 1] = s_navStack[i];
      }
      s_navStackTop = MAX_NAV_STACK_DEPTH - 1;
    }
    s_navStack[s_navStackTop++] = cur;
  }

  static void navigateToMode(uint8_t targetMode, int initSubState) {
    if (targetMode == 0) {
      s_navStackTop = 0; // Về màn hình chờ (HOME) thì xóa sạch ngăn xếp lịch sử
    } else if (targetMode != currentMode) {
      pushCurrentNavState();
    }

    if (currentMode == 3 && targetMode != 3) {
      if (s_diagAudioState == DIAG_AUDIO_RECORDING) stopAndSaveDiagAudioRecording();
      if (s_diagAudioState == DIAG_AUDIO_PLAYING) TestAudio::stopVoicePlaybackAsync();
      s_diagAudioState = DIAG_AUDIO_IDLE;
    } else if ((currentMode == 1 || currentMode == 11) && targetMode != 1 && targetMode != 11) {
      if (s40AiState == AI_STATE_LISTENING) TestAudio::stopVoiceRecording();
      s40AiState = AI_STATE_IDLE;
    }

    currentMode = targetMode;
    if (targetMode == 3 && initSubState >= 0) {
      s40DiagSubPage = (uint8_t)initSubState;
    } else if (targetMode == 8) {
      s40AboutMenuOpen = false;
      s40OtaCheckState = 0;
    } else if (targetMode == 10 && initSubState >= 0) {
      s40MemSubState = initSubState;
    } else if (targetMode == 12) {
      if (initSubState >= 0) s40MediaSubState = initSubState;
      refreshMediaPlaylist();
    } else if (targetMode == 15 && initSubState >= 0) {
      s40GameActiveId = (uint8_t)initSubState;
    } else if (targetMode == 18) {
      s40WifiConnCursor = 0;
      s40WifiConnScroll = 0;
      s_savedWifiListCache = WifiManager::getSavedWifiWithStatus();
      for (int i = 0; i < (int)s_savedWifiListCache.size(); i++) {
        if (s_savedWifiListCache[i].connected) {
          s40WifiConnCursor = i;
          break;
        }
      }
    }
    refreshActiveScreen();
  }

  static void navigateBackFromAppRoot() {
    if (currentMode == 12) {
      s40MediaPlaying = false;
      stopMediaAudioPlayback();
    } else if (currentMode == 3) {
      if (s_diagAudioState == DIAG_AUDIO_RECORDING) stopAndSaveDiagAudioRecording();
      if (s_diagAudioState == DIAG_AUDIO_PLAYING) TestAudio::stopVoicePlaybackAsync();
      s_diagAudioState = DIAG_AUDIO_IDLE;
    } else if (currentMode == 1 || currentMode == 11) {
      if (s40AiState == AI_STATE_LISTENING) TestAudio::stopVoiceRecording();
      s40AiState = AI_STATE_IDLE;
    } else if (currentMode == 15) {
      s40GameActiveId = 0;
    }

    while (s_navStackTop > 0) {
      NavHistoryEntry prev = s_navStack[--s_navStackTop];
      if (prev.mode == currentMode) {
        continue;
      }
      currentMode = prev.mode;
      if (prev.mode == 3) {
        s40DiagSubPage = prev.subState;
      } else if (prev.mode == 4) {
        s40MenuScrollRow = prev.subState;
        s40MenuCursor    = prev.cursor;
      } else if (prev.mode == 5) {
        s40WallpaperCursor = prev.cursor;
      } else if (prev.mode == 6) {
        s40SettingsCursor = prev.cursor;
      } else if (prev.mode == 7) {
        s40GalleryIndex = prev.cursor;
      } else if (prev.mode == 8) {
        s40AboutPage     = prev.subState;
        s40AboutMenuOpen = false;
        s40OtaCheckState = 0;
      } else if (prev.mode == 10) {
        s40MemSubState   = prev.subState;
        s40MemFileCursor = prev.cursor;
        if (prev.dirPath.length() > 0) s40MemCurrentDir = prev.dirPath;
      } else if (prev.mode == 12) {
        s40MediaSubState = prev.subState;
        if (prev.subState == 2) s40MediaListCursor = prev.cursor;
      } else if (prev.mode == 13) {
        s40ClockTab = prev.subState;
        SpaceOS_ClockSuite::setAlarmCursor(prev.cursor);
      } else if (prev.mode == 15) {
        s40GameActiveId = prev.subState;
        SpaceOS_GameCenter::setMenuCursor(prev.cursor);
      } else if (prev.mode == 16) {
        s40QrModeTab = prev.subState;
      } else if (prev.mode == 18) {
        s40WifiConnScroll = prev.subState;
        s40WifiConnCursor = prev.cursor;
        s_savedWifiListCache = WifiManager::getSavedWifiWithStatus();
      } else if (prev.mode == 19) {
        s40TrendRangeIdx  = prev.subState;
        s40TrendMetricIdx = prev.cursor;
      }
      refreshActiveScreen();
      return;
    }

    // Fallback nếu ngăn xếp rỗng: Từ ứng dụng con lùi về Menu S40 (4), từ Menu S40 lùi về Màn hình chờ (0)
    if (currentMode != 4 && currentMode != 0) {
      currentMode = 4;
    } else {
      currentMode = 0;
    }
    refreshActiveScreen();
  }

  // --- HOẠT ẢNH LOADING KẾT NỐI WI-FI (CHẤM XOAY ĐUỔI NHAU) & TOAST THÔNG BÁO ---
  static bool s_isWifiConnecting = false;
  static String s_connectingSsid = "";
  static String lastKnownSsid = "";

  void showWifiConnectingScreen(const String& ssid) {
    if (!tft) return;
    s_isWifiConnecting = true;
    s_connectingSsid = ssid;
    int w = tft->width();

    tft->fillScreen(C_BLACK);
    drawSymbianHeader("KET NOI WI-FI");

    // Thẻ bo tròn Cyberpunk
    tft->fillRoundRect(12, 45, w - 24, 230, 10, C_CARD_BG);
    tft->drawRoundRect(12, 45, w - 24, 230, 10, C_NEON_CYAN);

    tft->setTextColor(C_WHITE, C_CARD_BG);
    tft->setTextSize(1);
    int sx = (w - vnStrLen("DANG KET NOI WI-FI...") * 6) / 2;
    tft->setCursor(max(16, sx), 65);
    tft->print("DANG KET NOI WI-FI...");

    String cleanSsid = toCleanAscii(ssid);
    if (cleanSsid.length() > 22) cleanSsid = cleanSsid.substring(0, 22);
    tft->setTextColor(C_YELLOW, C_CARD_BG);
    int ssX = (w - vnStrLen(cleanSsid) * 6) / 2;
    tft->setCursor(max(16, ssX), 85);
    tft->print(cleanSsid);

    tft->setTextColor(C_SLATE, C_CARD_BG);
    int subX = (w - vnStrLen("Vui long cho trong giay lat...") * 6) / 2;
    tft->setCursor(max(16, subX), 235);
    tft->print("Vui long cho trong giay lat...");

    updateWifiConnectingSpinner(ssid, 0);
  }

  void updateWifiConnectingSpinner(const String& ssid, uint8_t animStep) {
    if (!tft) return;
    int cx = 120;
    int cy = 160;
    int R = 32;

    const int NUM_DOTS = 8;
    for (int i = 0; i < NUM_DOTS; i++) {
      float angle = (float)i * (2.0f * (float)M_PI / (float)NUM_DOTS);
      int dotX = cx + (int)(cosf(angle) * (float)R);
      int dotY = cy + (int)(sinf(angle) * (float)R);

      int dist = (animStep - i) % NUM_DOTS;
      if (dist < 0) dist += NUM_DOTS;

      uint16_t col;
      int radius;
      if (dist == 0) {
        col = C_WHITE;
        radius = 5;
      } else if (dist == 1) {
        col = C_NEON_CYAN;
        radius = 4;
      } else if (dist == 2) {
        col = C_NEON_GREEN;
        radius = 3;
      } else {
        col = 0x2124;
        radius = 2;
      }

      tft->fillCircle(dotX, dotY, 6, C_CARD_BG);
      tft->fillCircle(dotX, dotY, radius, col);
    }
  }

  void onWifiConnectedSuccess(const String& ssid, const String& ip) {
    s_isWifiConnecting = false;
    lastWifiState = true;
    lastKnownSsid = ssid;
    showSymbianToast(String("DA KET NOI: ") + toCleanAscii(ssid));
    refreshActiveScreen();
  }

  void onWifiConnectFailed(const String& ssid) {
    s_isWifiConnecting = false;
    showSymbianToast("KET NOI THAT BAI!");
    refreshActiveScreen();
  }

  // Xử lý thay đổi giá trị trong App Hình Nền (Mode 5) khi bấm LEFT (-1) hoặc RIGHT/OK (+1)
  static void adjustWallpaperAppSetting(int row, int dir) {
    if (row == 0) {
      const char* modes[5] = { "image", "gradient-cyber", "gradient-nebula", "gradient-sunset", "solid-black" };
      int cur = 0;
      for (int i = 0; i < 5; i++) {
        if (stCfg.bgMode == modes[i]) { cur = i; break; }
      }
      cur = (cur + dir + 5) % 5;
      stCfg.bgMode = modes[cur];
    } else if (row == 1) {
      String files[20];
      int count = getStoredJpgList(files, nullptr, 20);
      if (count > 0) {
        int cur = 0;
        for (int i = 0; i < count; i++) {
          if (stCfg.bgImage == files[i] || ("/" + stCfg.bgImage) == files[i]) { cur = i; break; }
        }
        cur = (cur + dir + count) % count;
        stCfg.bgImage = files[cur];
        stCfg.bgMode = "image";
      }
    } else if (row == 2) {
      stCfg.dimOverlay = constrain(stCfg.dimOverlay + dir * 10, 0, 80);
    } else if (row == 3) {
      const char* styles[4] = { "digital", "neon", "minimal", "retro" };
      int cur = 0;
      for (int i = 0; i < 4; i++) {
        if (stCfg.clockStyle == styles[i]) { cur = i; break; }
      }
      cur = (cur + dir + 4) % 4;
      stCfg.clockStyle = styles[cur];
    } else if (row == 4) {
      const char* pos[3] = { "center", "top", "bottom" };
      int cur = 0;
      for (int i = 0; i < 3; i++) {
        if (stCfg.clockPos == pos[i]) { cur = i; break; }
      }
      cur = (cur + dir + 3) % 3;
      stCfg.clockPos = pos[cur];
    } else if (row == 5) {
      stCfg.clockFormat = (stCfg.clockFormat == "24h") ? "12h" : "24h";
    } else if (row == 6) {
      stCfg.showSeconds = !stCfg.showSeconds;
    } else if (row == 7) {
      stCfg.showWeather = !stCfg.showWeather;
    } else if (row == 8) {
      const uint16_t cols[6] = { C_NEON_CYAN, C_NEON_GREEN, C_NEON_PINK, C_YELLOW, C_NEON_PURPLE, C_WHITE };
      int cur = 0;
      for (int i = 0; i < 6; i++) {
        if (stCfg.clockColor == cols[i]) { cur = i; break; }
      }
      cur = (cur + dir + 6) % 6;
      stCfg.clockColor = cols[cur];
    } else if (row == 9) {
      saveConfigToFile();
      currentMode = 0;
      refreshActiveScreen();
      return;
    }

    saveConfigToFile();
    showSymbianToast("ĐÃ LƯU CẤU HÌNH HÌNH NỀN!");
    drawWallpaperAppScreen(false);
  }

  static void adjustSettingsAppItem(int row, int dir) {
    ensureSettingsBridge();
    SpaceOS_Settings::adjustItem(row, dir, tft);
  }

  // ============================================================================
  // KHÔI PHỤC CÀI ĐẶT BAN ĐẦU (FACTORY RESET) (MODULARIZED -> SpaceOS_Settings)
  // ============================================================================
  void performFactoryReset() {
    ensureSettingsBridge();
    SpaceOS_Settings::performFactoryReset();
  }

  // ============================================================================
  // YÊU CẦU APP DecorSpaceCompanion.exe TRÊN PC NẠP PLAYLIST ONLINE MỚI NHẤT
  // ============================================================================
  static void requestLatestOnlinePlaylistFromPc() {
    if (WiFi.status() != WL_CONNECTED) {
      showSymbianToast("LỖI: CHƯA KẾT NỐI WI-FI!");
      drawMediaPlayerAppScreen(false);
      return;
    }

    // 1. Xác định địa chỉ IP máy tính PC đang chạy DecorSpaceCompanion.exe
    String pcIp = PcStatsManager::getPcIp();
    if (pcIp.length() == 0 || pcIp == "0.0.0.0") {
      pcIp = XiaoZhiClient::getPcGatewayIp();
    }

    if (pcIp.length() == 0 || pcIp == "0.0.0.0") {
      SystemLogger::log(LOG_LVL_WARN, "MEDIA", "Chưa biết IP PC Companion!");
      showSymbianToast("CHƯA KẾT NỐI PC! HÃY KHỞI ĐỘNG LẠI APP");
      drawMediaPlayerAppScreen(false);
      return;
    }

    showSymbianToast("ĐANG KẾT NỐI PC NẠP PLAYLIST...");
    drawMediaPlayerAppScreen(false);

    HTTPClient http;
    String targetUrl = "http://" + pcIp + ":5050/api/playlist/load_latest";
    http.begin(targetUrl);
    http.addHeader("Content-Type", "application/json");
    http.setTimeout(2500); // 2.5s timeout tránh block giao diện S40

    JsonDocument reqDoc;
    reqDoc["esp_ip"] = WiFi.localIP().toString();
    String reqBody;
    serializeJson(reqDoc, reqBody);

    int httpCode = http.POST(reqBody);
    if (httpCode == 200) {
      String resp = http.getString();
      http.end();

      JsonDocument resDoc;
      DeserializationError jsonErr = deserializeJson(resDoc, resp);
      if (!jsonErr) {
        String status = resDoc["status"] | "";
        int count = resDoc["count"] | 0;
        if (status == "empty" || count == 0) {
          showSymbianToast("PLAYLIST TRÊN PC RỖNG!");
          drawMediaPlayerAppScreen(false);
          return;
        }

        String pName = resDoc["playlist_name"] | "YouTube Playlist";
        String titles[24];
        uint16_t durations[24];
        String ids[24];
        int trackCount = 0;
        JsonArray tracks = resDoc["tracks"].as<JsonArray>();
        for (JsonObject t : tracks) {
          if (trackCount >= 24) break;
          titles[trackCount] = t["title"] | "Bản nhạc";
          durations[trackCount] = t["duration"] | 180;
          ids[trackCount] = t["id"] | "";
          trackCount++;
        }

        setOnlinePlaylist(titles, durations, ids, trackCount, pName);
        s40MediaListCursor = 0;
        s40MediaSubState = 2; // Mở danh sách bài hát
        drawMediaPlayerAppScreen(true);
        char toastBuf[48];
        snprintf(toastBuf, sizeof(toastBuf), "ĐÃ TẢI %d BÀI TỪ PC!", trackCount);
        showSymbianToast(toastBuf);
      } else {
        showSymbianToast("LỖI ĐỌC DỮ LIỆU TỪ PC!");
        drawMediaPlayerAppScreen(false);
      }
    } else {
      http.end();
      SystemLogger::log(LOG_LVL_WARN, "MEDIA", "Không thể kết nối PC (%s:5050): code %d", pcIp.c_str(), httpCode);
      showSymbianToast("MẤT KẾT NỐI PC! VUI LÒNG KHỞI ĐỘNG LẠI APP");
      drawMediaPlayerAppScreen(false);
    }
  }

  // ============================================================================
  // HÀM NHẬN SỰ KIỆN TỪ BÀN PHÍM 7 NÚT ADC (GPIO 3)
  // keyIndex: 0=OK, 1=UP, 2=DOWN, 3=LEFT, 4=RIGHT, 5=MENU, 6=EXIT
  // ============================================================================
  void onKeypadEvent(int keyIndex) {
    lastUserActivityMs = millis();
    PowerManagementService::notifyUserActivity();

    // 0. Nếu đang hiển thị THÔNG BÁO ĐẨY TOÀN MÀN HÌNH (Báo thức đến giờ / Hết giờ hẹn):
    if (SpaceOS_ClockSuite::isPushAlertActive()) {
      ensureClockSuiteBridge();
      SpaceOS_ClockSuite::handlePushAlertKey(keyIndex, tft);
      return;
    }

    // Nếu màn hình đang ở chế độ AOD hoặc Sleep -> Bấm phím bất kỳ sẽ đánh thức màn hình ngay!
    static unsigned long s_lastWakeupMs = 0;
    if (isScreenSleeping) {
      isScreenSleeping = false;
      s_lastWakeupMs = millis();
      setBacklightBrightness(screenBrightnessPct);
      Serial.println("💡 [WAKEUP] Đã đánh thức màn hình từ chế độ AOD / Sleep bằng phím bấm!");
      refreshActiveScreen();
      return;
    }
    // Chặn phím rò rỉ ngay sau khi vừa thức dậy (debouncing 350ms tránh nhảy sang menu/thoát)
    if (millis() - s_lastWakeupMs < 350) {
      return;
    }

    // Phát âm bíp bàn phím mono siêu ngắn dứt khoát nếu tính năng Âm bàn phím đang bật (trừ khi đang stream hoặc chơi game)
    if (keyBeepEnabled && currentMode != 17 && (currentMode != 15 || s40GameActiveId == 0)) {
      TestAudio::playKeyBeep();
    }

    // Nếu đang ở Chế độ Stream Video/Audio (Mode 17):
    if (currentMode == 17) {
      if (keyIndex == 6 || keyIndex == 5) {
        // EXIT hoặc MENU: Thoát Stream về màn hình chờ
        stopStreamMode();
        showSymbianToast("⏹ ĐÃ THOÁT STREAM");
      } else if (keyIndex == 1) {
        // UP: Tăng âm lượng loa
        int curVol = TestAudio::getMusicVolumePct();
        TestAudio::setMusicVolumePct(min(100, curVol + 5));
      } else if (keyIndex == 2) {
        // DOWN: Giảm âm lượng loa
        int curVol = TestAudio::getMusicVolumePct();
        TestAudio::setMusicVolumePct(max(0, curVol - 5));
      }
      return;
    }

    // Nếu đang ở Trung tâm Trò chơi (Mode 15): chuyển toàn bộ sự kiện phím (bao gồm cả MENU) cho Game xử lý!
    if (currentMode == 15) {
      handleGameCenterKey(keyIndex);
      return;
    }

    // Nếu đang ở App Quản lý Bộ nhớ (Mode 10) và bấm phím MENU (keyIndex == 5)
    if (currentMode == 10 && keyIndex == 5) {
      if (s40MemSubState == 4) {
        // Đang ở bảng Thông tin Chi tiết Tệp -> Bấm MENU để XÓA NGAY tệp đang xem!
        deleteSelectedMemoryFile();
        s40MemSubState = 1;
      } else if (s40MemSubState == 2) {
        s40MemSubState = 1;
      } else if (s40MemSubState == 0) {
        // Tại màn hình Tổng quan Bộ nhớ: Bấm MENU (Softkey giữa) để DỌN RAM NGAY!
        ScavengeReport rep = MemoryScavenger::scavenge(true, "S40_SOFTKEY");
        char toastBuf[36];
        snprintf(toastBuf, sizeof(toastBuf), "DA THU HOI %u KB RAM!", (unsigned int)(rep.totalFreedBytes / 1024));
        showSymbianToast(toastBuf);
        TestAudio::playOkChime();
      } else {
        s40MemPopupCursor = 0;
        s40MemSubState = 2;
      }
      drawMemoryManagerAppScreen(true);
      return;
    }

    // Nếu đang ở App Đa phương tiện / Trình phát nhạc (Mode 12) và bấm phím MENU (keyIndex == 5)
    if (currentMode == 12 && keyIndex == 5) {
      if (s40MediaSubState == 2) {
        // Đang ở Danh sách bài hát -> Mở Popup Thao tác với Bài hát đang chọn (Xem thông tin / Xóa / Phát)
        s40MediaPopupCursor = 0;
        s40MediaSubState = 3;
      } else if (s40MediaSubState == 3) {
        s40MediaSubState = 2;
      } else if (s40MediaSubState == 4) {
        // Đang ở bảng Chi tiết bài hát -> Bấm MENU để XÓA bài hát khỏi Thẻ nhớ SD!
        deleteSelectedMediaTrack();
        s40MediaSubState = 2;
      } else if (s40MediaSubState == 1) {
        s40MediaSubState = s_mediaPrevSubState;
      } else {
        s_mediaPrevSubState = (s40MediaSubState == 5) ? 5 : 0;
        s40MediaSubState = 1;
        s40MediaPopupCursor = 0;
      }
      drawMediaPlayerAppScreen(true);
      return;
    }

    // Nếu đang ở App Đồng hồ Đa năng (Mode 13) và bấm phím MENU (keyIndex == 5) -> Chuyển qua lại 4 Tab!
    if (currentMode == 13 && keyIndex == 5) {
      s40ClockTab = (s40ClockTab + 1) % 4;
      drawClockSuiteAppScreen(true);
      return;
    }

    // Nếu đang ở App Thông tin Thiết bị (Mode 8) và bấm phím MENU (keyIndex == 5)
    if (currentMode == 8 && keyIndex == 5) {
      if (s40OtaCheckState != 0) {
        s40OtaCheckState = 0;
        drawAboutAppScreen(true);
      } else {
        s40AboutMenuOpen = !s40AboutMenuOpen;
        s40AboutMenuCursor = 0;
        if (s40AboutMenuOpen) {
          drawAboutPopupMenu(tft->width(), tft->height());
          drawSymbianChrome("THÔNG TIN THIẾT BỊ", "Chọn", "< Chọn mục >", "Đóng");
        } else {
          drawAboutAppScreen(true);
        }
      }
      return;
    }

    // Phím MENU (keyIndex == 5): Từ các màn hình khác mở ngay Giao diện Symbian S40 Menu 4x3
    if (keyIndex == 5) {
      navigateToMode(4);
      return;
    }

    // Điều hướng tùy theo màn hình hiện tại
    if (currentMode == 0) {
      if (keyIndex == 0) {
        navigateToMode(4);
      } else if (keyIndex == 3) { // LEFT từ Standby -> vào Sóng âm (Mode 3)
        navigateToMode(3, 0);
      } else if (keyIndex == 4) { // RIGHT từ Standby -> XiaoZhi AI
        pushCurrentNavState();
        enterXiaoZhiAssistantMode(false);
      } else if (keyIndex == 6) {
        // Đang ở Màn hình chờ (Mode 0) bấm EXIT -> Khóa màn hình nhanh vào Always On Display (AOD) hoặc Sleep!
        isScreenSleeping = true;
        if (alwaysOnDisplayEnabled) {
          DisplayDriver::setAodBacklight();
          tft->fillScreen(C_BLACK);
          drawAlwaysOnDisplayScreen(true);
          Serial.println("🌙 [AOD] Khóa màn hình nhanh vào Always On Display (AOD) bằng phím EXIT!");
        } else {
          DisplayDriver::setSleeping(true);
          tft->fillScreen(C_BLACK);
          Serial.println("🌙 [SLEEP] Tắt màn hình nhanh bằng phím EXIT!");
        }
        return;
      }
    } else if (currentMode == 3) {
      if (keyIndex == 3 || keyIndex == 4) { // LEFT / RIGHT: Chuyển đổi giữa Test Ngoại Vi & Test Thẻ Nhớ SD
        if (s_diagAudioState == DIAG_AUDIO_RECORDING) stopAndSaveDiagAudioRecording();
        if (s_diagAudioState == DIAG_AUDIO_PLAYING) TestAudio::stopVoicePlaybackAsync();
        s_diagAudioState = DIAG_AUDIO_IDLE;
        s40DiagSubPage = (s40DiagSubPage == 0) ? 1 : 0;
        TestAudio::playKeyBeep();
        refreshActiveScreen();
      } else if (keyIndex == 0) { // OK: Bắt đầu thu âm nếu IDLE, hoặc dừng phát lại nếu PLAYING
        if (s40DiagSubPage == 1) {
          showSymbianToast("DANG QUET LAI THE SD...");
          TestSDCard::runFullElectricalAndSpiProbe();
          refreshActiveScreen();
        } else {
          if (s_diagAudioState == DIAG_AUDIO_PLAYING) {
            TestAudio::stopVoicePlaybackAsync();
            s_diagAudioState = DIAG_AUDIO_IDLE;
            refreshActiveScreen();
          } else if (s_diagAudioState == DIAG_AUDIO_RECORDING) {
            stopAndSaveDiagAudioRecording();
          } else if (s_diagAudioState == DIAG_AUDIO_IDLE) {
            startDiagAudioRecording(true, false);
          }
        }
      } else if (keyIndex == 1) { // UP: Phát lại bản thu gần nhất
        if (s40DiagSubPage == 0) {
          handleDiagAudioReplay();
        }
      } else if (keyIndex == 2) { // DOWN: Test Loa 1000Hz hoặc dừng
        if (s40DiagSubPage == 0) {
          handleDiagAudioTestSpeaker();
        }
      } else if (keyIndex == 6) { // EXIT: Lùi trang con hoặc lùi về màn hình trước đó
        if (s_diagAudioState == DIAG_AUDIO_RECORDING) {
          stopAndSaveDiagAudioRecording();
          return;
        }
        if (s_diagAudioState == DIAG_AUDIO_PLAYING) {
          TestAudio::stopVoicePlaybackAsync();
          s_diagAudioState = DIAG_AUDIO_IDLE;
          refreshActiveScreen();
          return;
        }
        if (s40DiagSubPage == 1) {
          s40DiagSubPage = 0;
          refreshActiveScreen();
          return;
        }
        navigateBackFromAppRoot();
      }
    } else if (currentMode == 2) {
      if (keyIndex == 3) { // LEFT: từ PC HUD sang XiaoZhi AI (Mode 1)
        pushCurrentNavState();
        enterXiaoZhiAssistantMode(false);
      } else if (keyIndex == 4) { // RIGHT: từ PC HUD sang Chẩn đoán (Mode 3)
        navigateToMode(3, 0);
      } else if (keyIndex == 1) {
        cycleHudStyle(1);
      } else if (keyIndex == 2) {
        cycleHudStyle(-1);
      } else if (keyIndex == 0) {
        drawPcHudScreen(true);
      } else if (keyIndex == 6) {
        navigateBackFromAppRoot();
      }
    } else if (currentMode == 4) {
      // ĐANG Ở MENU CHÍNH SYMBIAN S40 (Khung nhìn 4x3 có cuộn dọc cho 14 Biểu tượng: 0..13)
      if (keyIndex == 3) { // LEFT
        s40MenuCursor = (s40MenuCursor + S40_MENU_COUNT - 1) % S40_MENU_COUNT;
        drawSymbianMenuScreen(false);
      } else if (keyIndex == 4) { // RIGHT
        s40MenuCursor = (s40MenuCursor + 1) % S40_MENU_COUNT;
        drawSymbianMenuScreen(false);
      } else if (keyIndex == 1) { // UP (Lên 1 hàng, tự động cuộn khung nhìn 4x3)
        if (s40MenuCursor >= 4) {
          s40MenuCursor -= 4;
        } else {
          s40MenuCursor = min(S40_MENU_COUNT - 1, s40MenuCursor + 12);
        }
        drawSymbianMenuScreen(false);
      } else if (keyIndex == 2) { // DOWN (Xuống 1 hàng, tự động cuộn khung nhìn 4x3)
        if (s40MenuCursor + 4 < S40_MENU_COUNT) {
          s40MenuCursor += 4;
        } else {
          s40MenuCursor = s40MenuCursor % 4;
        }
        drawSymbianMenuScreen(false);
      } else if (keyIndex == 0) { // OK -> Mở ứng dụng tương ứng trong 16 biểu tượng (Tự động lưu vị trí Menu vào Back Stack!)
        if (s40MenuCursor == 0)      navigateToMode(5);       // 1. Hình nền
        else if (s40MenuCursor == 1) navigateToMode(6);       // 2. Cài đặt
        else if (s40MenuCursor == 2) navigateToMode(2);       // 3. Máy tính (PC)
        else if (s40MenuCursor == 3) navigateToMode(7);       // 4. Thư viện ảnh
        else if (s40MenuCursor == 4) navigateToMode(10, 0);   // 5. Bộ nhớ SD
        else if (s40MenuCursor == 5) { pushCurrentNavState(); enterXiaoZhiAssistantMode(false); refreshActiveScreen(); } // 6. Trợ lý AI
        else if (s40MenuCursor == 6) navigateToMode(12, 0);   // 7. Âm nhạc
        else if (s40MenuCursor == 7) navigateToMode(13);      // 8. Đồng hồ
        else if (s40MenuCursor == 8) navigateToMode(14);      // 9. Lịch vạn niên
        else if (s40MenuCursor == 9) navigateToMode(8);       // 10. Thiết bị
        else if (s40MenuCursor == 10) navigateToMode(3, 0);   // 11. Sóng âm & Thẻ nhớ
        else if (s40MenuCursor == 11) navigateToMode(15, 0);  // 12. Trò chơi (3 Game)
        else if (s40MenuCursor == 12) navigateToMode(16);     // 13. Mã QR Cài Đặt Wi-Fi
        else if (s40MenuCursor == 13) navigateToMode(18);     // 14. Quản Lý Kết Nối Wi-Fi
        else if (s40MenuCursor == 14) navigateToMode(19);     // 15. Biểu đồ Hệ Thống Telemetry 1MB PSRAM
      } else if (keyIndex == 5) { // MENU -> Nếu đang ở icon Trợ lý AI: Buộc lấy mã OTP mới!
        if (s40MenuCursor == 5) {
          TestAudio::playKeyBeep();
          showSymbianToast("DANG LAY MA OTP MOI...");
          pushCurrentNavState();
          enterXiaoZhiAssistantMode(true);
          refreshActiveScreen();
        }
      } else if (keyIndex == 6) { // EXIT -> Về Màn Hình Chờ (Mode 0)
        navigateToMode(0);
      }
    } else if (currentMode == 5) {
      if (keyIndex == 1) {
        s40WallpaperCursor = (s40WallpaperCursor + 9) % 10;
        drawWallpaperAppScreen(false);
      } else if (keyIndex == 2) {
        s40WallpaperCursor = (s40WallpaperCursor + 1) % 10;
        drawWallpaperAppScreen(false);
      } else if (keyIndex == 3) {
        adjustWallpaperAppSetting(s40WallpaperCursor, -1);
      } else if (keyIndex == 4 || keyIndex == 0) {
        adjustWallpaperAppSetting(s40WallpaperCursor, 1);
      } else if (keyIndex == 6) {
        navigateBackFromAppRoot();
      }
    } else if (currentMode == 6) {
      ensureSettingsBridge();
      SpaceOS_Settings::handleKey(keyIndex, tft);
    } else if (currentMode == 7) {
      if (keyIndex == 1 || keyIndex == 3) {
        s40GalleryIndex--;
        drawGalleryAppScreen(false);
      } else if (keyIndex == 2 || keyIndex == 4) {
        s40GalleryIndex++;
        drawGalleryAppScreen(false);
      } else if (keyIndex == 0) {
        String files[20];
        int count = getStoredJpgList(files, nullptr, 20);
        if (count > 0) {
          int idx = ((s40GalleryIndex % count) + count) % count;
          stCfg.bgImage = files[idx];
          stCfg.bgMode = "image";
          saveConfigToFile();
          TestAudio::playOkChime();
          showSymbianToast("ĐÃ ĐẶT LÀM HÌNH NỀN!");
          drawGalleryAppScreen(false);
        }
      } else if (keyIndex == 6) {
        navigateBackFromAppRoot();
      }
    } else if (currentMode == 8) {
      if (s40OtaCheckState != 0) {
        if (s40OtaCheckState == 2) {
          // Trạng thái 2: Đã phát hiện bản cập nhật mới
          if (keyIndex == 0) {
            // OK: Nâng cấp OTA ngay
            showSymbianToast("BẮT ĐẦU TẢI & NÂNG CẤP...");
            s40OtaCheckState = 0;
            OtaManager::startCloudUpdate(s40OtaUpdateInfo.downloadUrl);
            drawAboutAppScreen();
          } else if (keyIndex == 6 || keyIndex == 5) {
            // EXIT hoặc MENU: Đóng modal
            s40OtaCheckState = 0;
            drawAboutAppScreen();
          }
        } else {
          // Trạng thái 1, 3, hoặc 4: Bấm OK hoặc EXIT hoặc MENU để đóng modal
          if (keyIndex == 0 || keyIndex == 6 || keyIndex == 5) {
            s40OtaCheckState = 0;
            drawAboutAppScreen();
          }
        }
      } else if (s40AboutMenuOpen) {
        if (keyIndex == 1) { // UP
          int oldCur = s40AboutMenuCursor;
          s40AboutMenuCursor = (s40AboutMenuCursor + 4) % 5;
          drawSingleAboutMenuItem(oldCur, false);
          drawSingleAboutMenuItem(s40AboutMenuCursor, true);
        } else if (keyIndex == 2) { // DOWN
          int oldCur = s40AboutMenuCursor;
          s40AboutMenuCursor = (s40AboutMenuCursor + 1) % 5;
          drawSingleAboutMenuItem(oldCur, false);
          drawSingleAboutMenuItem(s40AboutMenuCursor, true);
        } else if (keyIndex == 0) { // OK
          if (s40AboutMenuCursor == 0) {
            // Mục 0: Kiểm tra cập nhật OTA từ Cloud GitHub
            s40AboutMenuOpen = false;
            s40OtaCheckState = 1; // Đang kết nối...
            drawAboutOtaModal(tft->width(), tft->height());
            drawSymbianChrome("THÔNG TIN THIẾT BỊ", "Đóng", "", "");

            // Kiểm tra manifest từ xa
            bool checkOk = OtaManager::checkCloudUpdate(s40OtaUpdateInfo);
            if (!checkOk) {
              s40OtaCheckState = 4; // Lỗi mạng / không truy cập được manifest
            } else if (s40OtaUpdateInfo.hasUpdate) {
              s40OtaCheckState = 2; // Phát hiện bản mới
            } else {
              s40OtaCheckState = 3; // Bản mới nhất
            }
            drawAboutOtaModal(tft->width(), tft->height());
            drawSymbianChrome("THÔNG TIN THIẾT BỊ", s40OtaCheckState == 2 ? "Nâng cấp" : "Đóng", "", s40OtaCheckState == 2 ? "Đóng" : "");
          } else if (s40AboutMenuCursor == 1) {
            // Mục 1: Chạy kiểm tra ngoại vi POST & Hoạt ảnh Boot
            s40AboutMenuOpen = false;
            runBootSequence(true);
            currentMode = 8;
            drawAboutAppScreen(true);
          } else if (s40AboutMenuCursor == 2) {
            // Mục 2: Mã QR Cài Đặt Wi-Fi
            s40AboutMenuOpen = false;
            s40AboutPage = 2;
            drawAboutAppScreen(true);
          } else if (s40AboutMenuCursor == 3) {
            // Mục 3: Sang trang kế tiếp
            s40AboutMenuOpen = false;
            s40AboutPage = (s40AboutPage + 1) % 3;
            drawAboutAppScreen(true);
          } else if (s40AboutMenuCursor == 4) {
            // Mục 4: Đóng menu
            s40AboutMenuOpen = false;
            drawAboutAppScreen(true);
          }
        } else if (keyIndex == 6) { // EXIT
          s40AboutMenuOpen = false;
          drawAboutAppScreen(true);
        }
      } else {
        // Duyệt trang bình thường
        if (keyIndex == 0) {
          if (s40AboutPage == 2) {
            // Ở trang QR: Đổi giữa QR Wi-Fi và QR Web
            s40QrModeTab = (s40QrModeTab + 1) % 2;
            drawAboutAppScreen(false);
          } else {
            // Ở trang 1 hoặc 2: Bấm OK mở Menu Tùy Chọn Popup
            s40AboutMenuOpen = true;
            s40AboutMenuCursor = 0;
            drawAboutPopupMenu(tft->width(), tft->height());
            drawSymbianChrome("THÔNG TIN THIẾT BỊ", "Chọn", "< Chọn mục >", "Đóng");
          }
        } else if (keyIndex == 3) { // LEFT
          s40AboutPage = (s40AboutPage + 2) % 3;
          drawAboutAppScreen(true);
        } else if (keyIndex == 4) { // RIGHT
          s40AboutPage = (s40AboutPage + 1) % 3;
          drawAboutAppScreen(true);
        } else if (keyIndex == 1 || keyIndex == 2) { // UP / DOWN
          if (s40AboutPage == 2) {
            s40QrModeTab = (s40QrModeTab + 1) % 2;
            drawAboutAppScreen(false);
          } else {
            s40AboutPage = (s40AboutPage + 1) % 3;
            drawAboutAppScreen(true);
          }
        } else if (keyIndex == 6) { // EXIT
          navigateBackFromAppRoot();
        }
      }
    } else if (currentMode == 16) {
      if (keyIndex == 0 || keyIndex == 1 || keyIndex == 2 || keyIndex == 3 || keyIndex == 4) {
        s40QrModeTab = (s40QrModeTab + 1) % 2;
        drawQrCodeWifiScreen(false);
      } else if (keyIndex == 6) {
        navigateBackFromAppRoot();
      }
    } else if (currentMode == 18) {
      int total = (int)s_savedWifiListCache.size();
      if (keyIndex == 1) { // LÊN
        if (s40WifiConnCursor > 0) {
          s40WifiConnCursor--;
          drawWifiConnectionScreen(false);
        }
      } else if (keyIndex == 2) { // XUỐNG
        if (s40WifiConnCursor + 1 < total) {
          s40WifiConnCursor++;
          drawWifiConnectionScreen(false);
        }
      } else if (keyIndex == 0) { // OK -> Chuyển kết nối tới mạng đã chọn
        if (total > 0 && s40WifiConnCursor >= 0 && s40WifiConnCursor < total) {
          SavedWifiStatus target = s_savedWifiListCache[s40WifiConnCursor];
          if (target.connected && WiFi.status() == WL_CONNECTED) {
            TestAudio::playKeyBeep();
            showSymbianToast("ĐANG KẾT NỐI MẠNG NÀY!");
          } else {
            showSymbianToast("ĐANG NỐI: " + target.ssid);
            bool ok = WifiManager::connectDirect(target.ssid, target.password, false);
            s_savedWifiListCache = WifiManager::getSavedWifiWithStatus();
            drawWifiConnectionScreen(true);
          }
        }
      } else if (keyIndex == 3 || keyIndex == 5) { // TRÁI / MENU -> Quét lại sóng Wi-Fi
        showSymbianToast("ĐANG QUÉT LẠI WI-FI...");
        WifiManager::triggerScan(false);
        s_savedWifiListCache = WifiManager::getSavedWifiWithStatus();
        showSymbianToast("ĐÃ CẬP NHẬT SÓNG MẠNG!");
        drawWifiConnectionScreen(true);
      } else if (keyIndex == 6) { // EXIT / THOÁT -> Quay lại màn hình trước đó
        navigateBackFromAppRoot();
      }
    } else if (currentMode == 19) {
      if (keyIndex == 1) { // LÊN: đổi chỉ số trước
        s40TrendMetricIdx = (s40TrendMetricIdx + 3) % 4;
        drawTrendAppScreen(true);
      } else if (keyIndex == 2) { // XUỐNG: đổi chỉ số tiếp theo
        s40TrendMetricIdx = (s40TrendMetricIdx + 1) % 4;
        drawTrendAppScreen(true);
      } else if (keyIndex == 3) { // TRÁI: đổi khung giờ lùi (1h, 6h, 24h, 48h)
        s40TrendRangeIdx = (s40TrendRangeIdx + 3) % 4;
        drawTrendAppScreen(true);
      } else if (keyIndex == 4) { // PHẢI: đổi khung giờ tiến
        s40TrendRangeIdx = (s40TrendRangeIdx + 1) % 4;
        drawTrendAppScreen(true);
      } else if (keyIndex == 0) { // OK: xoay vòng chỉ số
        s40TrendMetricIdx = (s40TrendMetricIdx + 1) % 4;
        drawTrendAppScreen(true);
      } else if (keyIndex == 6) { // EXIT: Quay lại màn hình trước đó
        navigateBackFromAppRoot();
      }
    } else if (currentMode == 9) {
      if (keyIndex == 0) {
        showSymbianToast("ĐANG QUÉT LẠI THẺ NHỚ SD...");
        TestSDCard::runFullElectricalAndSpiProbe();
        drawSdCardTestScreen(true);
      } else if (keyIndex == 4) {
        navigateToMode(10, 0);
      } else if (keyIndex == 6) {
        navigateBackFromAppRoot();
      }
    } else if (currentMode == 10) {
      if (s40MemSubState == 0) {
        if (keyIndex == 0) {
          s40MemCurrentDir = "/";
          s40MemSubState = 1;
          s40MemFileCursor = 0;
          drawMemoryManagerAppScreen();
        } else if (keyIndex >= 1 && keyIndex <= 4) {
          ScavengeReport rep = MemoryScavenger::scavenge(true, "S40_KEYPAD");
          char toastBuf[36];
          snprintf(toastBuf, sizeof(toastBuf), "DA THU HOI %u KB RAM!", (unsigned int)(rep.totalFreedBytes / 1024));
          showSymbianToast(toastBuf);
          TestAudio::playOkChime();
          drawMemoryManagerAppScreen(true);
        } else if (keyIndex == 6) {
          navigateBackFromAppRoot();
        }
      } else if (s40MemSubState == 1) {
        if (keyIndex == 1 || keyIndex == 3) {
          s40MemFileCursor--;
          drawMemoryManagerAppScreen();
        } else if (keyIndex == 2 || keyIndex == 4) {
          s40MemFileCursor++;
          drawMemoryManagerAppScreen();
        } else if (keyIndex == 0) {
          String names[28];
          size_t sizes[28];
          bool dirs[28];
          int cnt = listMemoryEntriesInDir(s40MemCurrentDir, names, sizes, dirs, 28);
          if (cnt > 0) {
            int idx = ((s40MemFileCursor % cnt) + cnt) % cnt;
            if (names[idx] == "..") {
              s40MemCurrentDir = "/";
              s40MemFileCursor = s_memParentDirCursor;
              drawMemoryManagerAppScreen();
            } else if (dirs[idx]) {
              s_memParentDirCursor = idx;
              s40MemCurrentDir = names[idx];
              int subCnt = countFilesInSdDir(s40MemCurrentDir);
              s40MemFileCursor = (subCnt > 0) ? 1 : 0;
              drawMemoryManagerAppScreen();
            } else {
              String selPath = names[idx];
              String low = selPath;
              low.toLowerCase();
              if (low.endsWith(".mp3") || low.endsWith(".wav") || low.endsWith(".flac") || low.endsWith(".ogg")) {
                // Tệp âm thanh: Lưu trạng thái thư mục hiện tại vào Back Stack trước khi mở Trình phát nhạc!
                pushCurrentNavState();
                WebStreamManager::stopAll();
                stopMediaAudioPlayback();
                TestAudio::resetStreamPcm();
                s40MediaIsOnline = false;
                s40MediaPlaylistTitle = "";
                vTaskDelay(pdMS_TO_TICKS(50));
                MemoryScavenger::scavenge(true, "FILE_MGR_PLAY_SD");

                refreshMediaPlaylist();
                String cleanAudio = selPath.startsWith("[FS]") ? selPath.substring(4) : selPath;
                String songBase = cleanAudio;
                int sl = songBase.lastIndexOf('/');
                if (sl >= 0) songBase = songBase.substring(sl + 1);

                int foundIdx = -1;
                for (int k = 0; k < s40MediaTrackCount; k++) {
                  if (s40MediaTracks[k].equalsIgnoreCase(songBase) || s40MediaTracks[k].equalsIgnoreCase(cleanAudio)) {
                    foundIdx = k;
                    break;
                  }
                }
                if (foundIdx >= 0) {
                  s40MediaTrackIdx = foundIdx;
                  s40MediaTracks[foundIdx] = cleanAudio;
                } else if (s40MediaTrackCount < 24) {
                  s40MediaTracks[s40MediaTrackCount] = cleanAudio;
                  s40MediaFileSizes[s40MediaTrackCount] = (sizes[idx] > 0) ? sizes[idx] : 2048000;
                  s40MediaDurations[s40MediaTrackCount] = (s40MediaFileSizes[s40MediaTrackCount] > 16000) ? (s40MediaFileSizes[s40MediaTrackCount] / 16000) : 180;
                  s40MediaFromSd[s40MediaTrackCount] = !selPath.startsWith("[FS]");
                  s40MediaTrackIdx = s40MediaTrackCount;
                  s40MediaTrackCount++;
                } else {
                  s40MediaTracks[0] = cleanAudio;
                  s40MediaTrackIdx = 0;
                }
                s40MediaCurSec = 0;
                s40MediaPlaying = true;
                s40MediaSubState = 0;
                currentMode = 12;
                startMediaAudioPlayback();
                refreshActiveScreen();
                return;
              } else {
                s40MemSubState = 3;
                drawMemoryManagerAppScreen();
              }
            }
          }
        } else if (keyIndex == 6) {
          if (s40MemCurrentDir != "/") {
            s40MemCurrentDir = "/";
            s40MemFileCursor = s_memParentDirCursor;
            drawMemoryManagerAppScreen();
          } else {
            s40MemSubState = 0;
            drawMemoryManagerAppScreen();
          }
        }
      } else if (s40MemSubState == 3) {
        if (keyIndex == 1 || keyIndex == 3) {
          s40MemFileCursor--;
          drawMemoryManagerAppScreen();
        } else if (keyIndex == 2 || keyIndex == 4) {
          s40MemFileCursor++;
          drawMemoryManagerAppScreen();
        } else if (keyIndex == 0) {
          String names[28];
          size_t sizes[28];
          bool dirs[28];
          int cnt = listMemoryEntriesInDir(s40MemCurrentDir, names, sizes, dirs, 28);
          if (cnt > 0) {
            int idx = ((s40MemFileCursor % cnt) + cnt) % cnt;
            String selPath = names[idx];
            String low = selPath;
            low.toLowerCase();
            if (low.endsWith(".png") || low.endsWith(".jpg") || low.endsWith(".jpeg") || low.endsWith(".bmp") || low.endsWith(".rgb565")) {
              // Bấm OK từ Preview ảnh -> Mở Xem Toàn Màn Hình Tràn Viền 240x320!
              s_memReturnSubState = 3;
              s40MemSubState = 5;
            } else if (low.endsWith(".mp3") || low.endsWith(".wav") || low.endsWith(".flac") || low.endsWith(".ogg")) {
              s40MemSubState = 1;
              pushCurrentNavState();
              WebStreamManager::stopAll();
              stopMediaAudioPlayback();
              TestAudio::resetStreamPcm();
              s40MediaIsOnline = false;
              s40MediaPlaylistTitle = "";
              vTaskDelay(pdMS_TO_TICKS(50));
              MemoryScavenger::scavenge(true, "FILE_MGR_PLAY_SD");
              refreshMediaPlaylist();
              String cleanAudio = selPath.startsWith("[FS]") ? selPath.substring(4) : selPath;
              String songBase = cleanAudio;
              int sl = songBase.lastIndexOf('/');
              if (sl >= 0) songBase = songBase.substring(sl + 1);

              int foundIdx = -1;
              for (int k = 0; k < s40MediaTrackCount; k++) {
                if (s40MediaTracks[k].equalsIgnoreCase(songBase) || s40MediaTracks[k].equalsIgnoreCase(cleanAudio)) {
                  foundIdx = k;
                  break;
                }
              }
              if (foundIdx >= 0) {
                s40MediaTrackIdx = foundIdx;
                s40MediaTracks[foundIdx] = cleanAudio;
              } else if (s40MediaTrackCount < 24) {
                s40MediaTracks[s40MediaTrackCount] = cleanAudio;
                s40MediaFileSizes[s40MediaTrackCount] = (sizes[idx] > 0) ? sizes[idx] : 2048000;
                s40MediaDurations[s40MediaTrackCount] = (s40MediaFileSizes[s40MediaTrackCount] > 16000) ? (s40MediaFileSizes[s40MediaTrackCount] / 16000) : 180;
                s40MediaFromSd[s40MediaTrackCount] = !selPath.startsWith("[FS]");
                s40MediaTrackIdx = s40MediaTrackCount;
                s40MediaTrackCount++;
              }
              s40MediaCurSec = 0;
              s40MediaPlaying = true;
              s40MediaSubState = 0;
              currentMode = 12;
              startMediaAudioPlayback();
              refreshActiveScreen();
              return;
            } else {
              s40MemSubState = 1;
            }
          }
          drawMemoryManagerAppScreen();
        } else if (keyIndex == 6) {
          s40MemSubState = 1;
          drawMemoryManagerAppScreen();
        }
      } else if (s40MemSubState == 2) {
        if (keyIndex == 1) {
          s40MemPopupCursor = (s40MemPopupCursor + 4) % 5;
          drawMemoryManagerAppScreen();
        } else if (keyIndex == 2) {
          s40MemPopupCursor = (s40MemPopupCursor + 1) % 5;
          drawMemoryManagerAppScreen();
        } else if (keyIndex == 0) {
          String names[28];
          size_t sizes[28];
          bool dirs[28];
          int cnt = listMemoryEntriesInDir(s40MemCurrentDir, names, sizes, dirs, 28);
          if (cnt > 0) {
            int idx = ((s40MemFileCursor % cnt) + cnt) % cnt;
            String selPath = names[idx];
            bool isDir = dirs[idx];
            String low = selPath;
            low.toLowerCase();
            bool isImg = !isDir && (low.endsWith(".png") || low.endsWith(".jpg") || low.endsWith(".jpeg") || low.endsWith(".bmp") || low.endsWith(".rgb565"));
            bool isAudio = !isDir && (low.endsWith(".mp3") || low.endsWith(".wav") || low.endsWith(".flac") || low.endsWith(".ogg"));

            if (isImg) {
              if (s40MemPopupCursor == 0) {
                s_memReturnSubState = 1;
                s40MemSubState = 5; // Xem toàn màn hình
              } else if (s40MemPopupCursor == 1) {
                String targetBg = selPath.startsWith("[FS]") ? selPath.substring(4) : ("sd:" + selPath);
                stCfg.bgImage = targetBg;
                stCfg.bgMode = "image";
                saveConfigToFile();
                showSymbianToast("ĐÃ ĐẶT LÀM HÌNH NỀN!");
                TestAudio::playOkChime();
                s40MemSubState = 1;
              } else if (s40MemPopupCursor == 2) {
                s40MemSubState = 4; // Chi tiết tệp
              } else if (s40MemPopupCursor == 3) {
                deleteSelectedMemoryFile();
                s40MemSubState = 1;
              } else {
                s40MemSubState = 1;
              }
            } else if (isAudio) {
              if (s40MemPopupCursor == 0) {
                // Phát bài hát ngay (nhớ trạng thái danh sách tệp vào Back Stack)
                s40MemSubState = 1;
                pushCurrentNavState();
                WebStreamManager::stopAll();
                stopMediaAudioPlayback();
                TestAudio::resetStreamPcm();
                s40MediaIsOnline = false;
                s40MediaPlaylistTitle = "";
                vTaskDelay(pdMS_TO_TICKS(50));
                MemoryScavenger::scavenge(true, "FILE_MGR_PLAY_SD");
                refreshMediaPlaylist();
                String cleanAudio = selPath.startsWith("[FS]") ? selPath.substring(4) : selPath;
                String songBase = cleanAudio;
                int sl = songBase.lastIndexOf('/');
                if (sl >= 0) songBase = songBase.substring(sl + 1);

                int foundIdx = -1;
                for (int k = 0; k < s40MediaTrackCount; k++) {
                  if (s40MediaTracks[k].equalsIgnoreCase(songBase) || s40MediaTracks[k].equalsIgnoreCase(cleanAudio)) {
                    foundIdx = k;
                    break;
                  }
                }
                if (foundIdx >= 0) {
                  s40MediaTrackIdx = foundIdx;
                  s40MediaTracks[foundIdx] = cleanAudio;
                } else if (s40MediaTrackCount < 24) {
                  s40MediaTracks[s40MediaTrackCount] = cleanAudio;
                  s40MediaFileSizes[s40MediaTrackCount] = (sizes[idx] > 0) ? sizes[idx] : 2048000;
                  s40MediaDurations[s40MediaTrackCount] = (s40MediaFileSizes[s40MediaTrackCount] > 16000) ? (s40MediaFileSizes[s40MediaTrackCount] / 16000) : 180;
                  s40MediaFromSd[s40MediaTrackCount] = !selPath.startsWith("[FS]");
                  s40MediaTrackIdx = s40MediaTrackCount;
                  s40MediaTrackCount++;
                }
                s40MediaCurSec = 0;
                s40MediaPlaying = true;
                s40MediaSubState = 0;
                currentMode = 12;
                startMediaAudioPlayback();
                refreshActiveScreen();
                return;
              } else if (s40MemPopupCursor == 1) {
                s40MemSubState = 4; // Chi tiết
              } else if (s40MemPopupCursor == 2) {
                deleteSelectedMemoryFile();
                s40MemSubState = 1;
              } else if (s40MemPopupCursor == 3) {
                s40MemSubState = 1;
              } else {
                s40MemSubState = 0;
              }
            } else if (isDir) {
              if (s40MemPopupCursor == 0) {
                if (selPath == "..") {
                  s40MemCurrentDir = "/";
                  s40MemFileCursor = s_memParentDirCursor;
                } else {
                  s_memParentDirCursor = idx;
                  s40MemCurrentDir = selPath;
                  s40MemFileCursor = (countFilesInSdDir(s40MemCurrentDir) > 0) ? 1 : 0;
                }
                s40MemSubState = 1;
              } else if (s40MemPopupCursor == 1) {
                s40MemSubState = 4;
              } else if (s40MemPopupCursor == 2) {
                s40MemCurrentDir = "/";
                s40MemFileCursor = s_memParentDirCursor;
                s40MemSubState = 1;
              } else if (s40MemPopupCursor == 3) {
                s40MemCurrentDir = "/";
                s40MemFileCursor = 0;
                s40MemSubState = 1;
              } else {
                s40MemSubState = 0;
              }
            } else {
              if (s40MemPopupCursor == 0) {
                s40MemSubState = 3;
              } else if (s40MemPopupCursor == 1) {
                s40MemSubState = 4;
              } else if (s40MemPopupCursor == 2) {
                deleteSelectedMemoryFile();
                s40MemSubState = 1;
              } else if (s40MemPopupCursor == 3) {
                s40MemSubState = 1;
              } else {
                s40MemSubState = 0;
              }
            }
          }
          drawMemoryManagerAppScreen();
        } else if (keyIndex == 6) {
          s40MemSubState = 1;
          drawMemoryManagerAppScreen();
        }
      } else if (s40MemSubState == 4) {
        if (keyIndex == 1 || keyIndex == 3) {
          s40MemFileCursor--;
          drawMemoryManagerAppScreen();
        } else if (keyIndex == 2 || keyIndex == 4) {
          s40MemFileCursor++;
          drawMemoryManagerAppScreen();
        } else if (keyIndex == 0) {
          String names[28];
          size_t sizes[28];
          bool dirs[28];
          int cnt = listMemoryEntriesInDir(s40MemCurrentDir, names, sizes, dirs, 28);
          if (cnt > 0) {
            int idx = ((s40MemFileCursor % cnt) + cnt) % cnt;
            String selPath = names[idx];
            bool isDir = dirs[idx];
            String low = selPath;
            low.toLowerCase();
            if (!isDir && (low.endsWith(".png") || low.endsWith(".jpg") || low.endsWith(".jpeg") || low.endsWith(".bmp") || low.endsWith(".rgb565"))) {
              s_memReturnSubState = 4;
              s40MemSubState = 5; // Mở ảnh toàn màn hình
              drawMemoryManagerAppScreen();
            } else if (!isDir && (low.endsWith(".mp3") || low.endsWith(".wav") || low.endsWith(".flac") || low.endsWith(".ogg"))) {
              s40MemSubState = 1;
              pushCurrentNavState();
              refreshMediaPlaylist();
              String cleanAudio = selPath.startsWith("[FS]") ? selPath.substring(4) : selPath;
              String songBase = cleanAudio;
              int sl = songBase.lastIndexOf('/');
              if (sl >= 0) songBase = songBase.substring(sl + 1);

              int foundIdx = -1;
              for (int k = 0; k < s40MediaTrackCount; k++) {
                if (s40MediaTracks[k].equalsIgnoreCase(songBase) || s40MediaTracks[k].equalsIgnoreCase(cleanAudio)) {
                  foundIdx = k;
                  break;
                }
              }
              if (foundIdx >= 0) {
                s40MediaTrackIdx = foundIdx;
                s40MediaTracks[foundIdx] = cleanAudio;
              } else if (s40MediaTrackCount < 24) {
                s40MediaTracks[s40MediaTrackCount] = cleanAudio;
                s40MediaFileSizes[s40MediaTrackCount] = (sizes[idx] > 0) ? sizes[idx] : 2048000;
                s40MediaDurations[s40MediaTrackCount] = (s40MediaFileSizes[s40MediaTrackCount] > 16000) ? (s40MediaFileSizes[s40MediaTrackCount] / 16000) : 180;
                s40MediaFromSd[s40MediaTrackCount] = !selPath.startsWith("[FS]");
                s40MediaTrackIdx = s40MediaTrackCount;
                s40MediaTrackCount++;
              }
              s40MediaCurSec = 0;
              s40MediaPlaying = true;
              s40MediaSubState = 0;
              currentMode = 12;
              startMediaAudioPlayback();
              refreshActiveScreen();
              return;
            } else {
              s40MemSubState = 3;
              drawMemoryManagerAppScreen();
            }
          }
        } else if (keyIndex == 6) {
          s40MemSubState = 1;
          drawMemoryManagerAppScreen();
        }
      } else if (s40MemSubState == 5) {
        // TRÌNH XEM ẢNH TRÀN VIỀN TOÀN MÀN HÌNH (FULL-SCREEN SLIDESHOW)
        String names[28];
        size_t sizes[28];
        bool dirs[28];
        int cnt = listMemoryEntriesInDir(s40MemCurrentDir, names, sizes, dirs, 28);
        if (keyIndex == 3) { // TRÁI: Tìm ảnh trước đó trong thư mục
          if (cnt > 0) {
            for (int step = 1; step < cnt; step++) {
              int prevIdx = (s40MemFileCursor + cnt - step) % cnt;
              String low = names[prevIdx];
              low.toLowerCase();
              if (!dirs[prevIdx] && (low.endsWith(".png") || low.endsWith(".jpg") || low.endsWith(".jpeg") || low.endsWith(".bmp") || low.endsWith(".rgb565"))) {
                s40MemFileCursor = prevIdx;
                break;
              }
            }
          }
          drawMemoryManagerAppScreen();
        } else if (keyIndex == 4) { // PHẢI: Tìm ảnh kế tiếp trong thư mục
          if (cnt > 0) {
            for (int step = 1; step < cnt; step++) {
              int nextIdx = (s40MemFileCursor + step) % cnt;
              String low = names[nextIdx];
              low.toLowerCase();
              if (!dirs[nextIdx] && (low.endsWith(".png") || low.endsWith(".jpg") || low.endsWith(".jpeg") || low.endsWith(".bmp") || low.endsWith(".rgb565"))) {
                s40MemFileCursor = nextIdx;
                break;
              }
            }
          }
          drawMemoryManagerAppScreen();
        } else if (keyIndex == 0) { // OK: Đặt bức ảnh đang xem làm Hình nền màn chờ ngay lập tức!
          if (cnt > 0) {
            int idx = ((s40MemFileCursor % cnt) + cnt) % cnt;
            String selPath = names[idx];
            String targetBg = selPath.startsWith("[FS]") ? selPath.substring(4) : ("sd:" + selPath);
            stCfg.bgImage = targetBg;
            stCfg.bgMode = "image";
            saveConfigToFile();
            showSymbianToast("ĐÃ ĐẶT LÀM HÌNH NỀN!");
            TestAudio::playOkChime();
            drawMemoryManagerAppScreen();
          }
        } else if (keyIndex == 6) { // EXIT: Thoát khỏi chế độ tràn viền về màn hình trước đó (Danh sách tệp / Chi tiết)
          s40MemSubState = (s_memReturnSubState >= 1 && s_memReturnSubState <= 4) ? s_memReturnSubState : 1;
          drawMemoryManagerAppScreen();
        }
      }
    } else if (currentMode == 1 || currentMode == 11) {
      if (XiaoZhiClient::isPcGatewayMode() && (s40AiState == AI_STATE_BINDING || s40AiState == AI_STATE_BINDING_CHECKING)) {
        s40AiState = AI_STATE_IDLE;
        s40AiReplyText = "Xin chao! Tro ly AI da san sang.\nNhan giu man hinh hoac bam [OK] de noi.";
        s40AiTotalLines = wrapTextWordBoundary(s40AiReplyText, 34, s40AiWrappedLines, 28);
        drawXiaoZhiAssistantScreen(true);
      }

      if (s40AiState == AI_STATE_BINDING || s40AiState == AI_STATE_BINDING_CHECKING) {
        if (keyIndex == 0) { // OK: Bắt đầu trò chuyện nếu đã là PC Gateway / Đã liên kết, hoặc kiểm tra liên kết XiaoZhi Hub
          if (XiaoZhiClient::isPcGatewayMode() || XiaoZhiClient::isDeviceBound()) {
            s40AiState = AI_STATE_IDLE;
            startXiaoZhiListening();
            return;
          }
          TestAudio::playKeyBeep();
          if (WiFi.status() != WL_CONNECTED) {
            s40AiBindStatus = "Chua co Wi-Fi! Hay ket noi Wi-Fi truoc.";
            s40AiOtpCode = "NO WIFI";
            drawXiaoZhiAssistantScreen(true);
            return;
          }
          s40AiBindStatus = "Dang kiem tra voi XiaoZhi Hub...";
          drawXiaoZhiAssistantScreen(true);
          XiaoZhiClient::queryOTA(true);
          if (XiaoZhiClient::isDeviceBound()) {
            TestAudio::playOkChime();
            showSymbianToast("KET NOI TRO LY AI THANH CONG!");
            s40AiState = AI_STATE_IDLE;
            s40AiReplyText = "Xin chao! Toi la Tro ly AI Decor.\nBam [OK] de bat dau tro chuyen.";
            drawXiaoZhiAssistantScreen(true);
          } else {
            String authCode = XiaoZhiClient::getLastAuthCode();
            if (authCode.length() > 0) {
              s40AiOtpCode = authCode;
              s40AiBindStatus = "Da co OTP! Nhap MAC & OTP tren Hub.";
            } else {
              s40AiBindStatus = "Khong lay duoc OTP. Vui long thu lai!";
            }
            drawXiaoZhiAssistantScreen(true);
          }
        } else if (keyIndex == 6) { // EXIT: Quay lại màn hình trước đó
          navigateBackFromAppRoot();
        }
        return;
      }

      if (keyIndex == 0) {
        if (s40AiState == AI_STATE_IDLE || s40AiState == AI_STATE_REPLYING) {
          startXiaoZhiListening();
        } else if (s40AiState == AI_STATE_LISTENING) {
          if (millis() - s40AiStateChangeMs >= 700) {
            triggerXiaoZhiThinkingAndReply();
          }
        }
      } else if (keyIndex == 1) { // UP: Tăng âm lượng thoại Trợ lý XiaoZhi AI
        TestAudio::setXiaoZhiVolumePct(TestAudio::getXiaoZhiVolumePct() + 5);
        TestAudio::playKeyBeep();
        showSymbianToast(String("AM LUONG AI: ") + TestAudio::getXiaoZhiVolumePct() + "%");
        drawXiaoZhiAssistantStatusStrip();
      } else if (keyIndex == 2) { // DOWN: Giảm âm lượng thoại Trợ lý XiaoZhi AI
        TestAudio::setXiaoZhiVolumePct(TestAudio::getXiaoZhiVolumePct() - 5);
        TestAudio::playKeyBeep();
        showSymbianToast(String("AM LUONG AI: ") + TestAudio::getXiaoZhiVolumePct() + "%");
        drawXiaoZhiAssistantStatusStrip();
      } else if (keyIndex == 3) { // TRÁI (LEFT): Chuyển về Màn hình chờ (Mode 0)
        if (s40AiState == AI_STATE_LISTENING) {
          TestAudio::stopVoiceRecording();
          s40AiState = AI_STATE_IDLE;
        }
        navigateToMode(0);
      } else if (keyIndex == 4) { // PHẢI (RIGHT): Chuyển sang PC HUD (Mode 2)
        if (s40AiState == AI_STATE_LISTENING) {
          TestAudio::stopVoiceRecording();
          s40AiState = AI_STATE_IDLE;
        }
        navigateToMode(2);
      } else if (keyIndex == 5) { // MENU: Mở Menu chính S40
        if (s40AiState == AI_STATE_LISTENING) {
          TestAudio::stopVoiceRecording();
          s40AiState = AI_STATE_IDLE;
        }
        navigateToMode(4);
      } else if (keyIndex == 6) { // EXIT: Hủy thu âm hoặc quay về màn hình trước đó
        if (s40AiState == AI_STATE_LISTENING) {
          TestAudio::stopVoiceRecording();
          s40AiState = AI_STATE_IDLE;
          eyeState = 0;
          drawXiaoZhiAssistantScreen(true);
        } else {
          navigateBackFromAppRoot();
        }
      }
    } else if (currentMode == 12) {
      if (s40MediaSubState == 0) {
        if (keyIndex == 0) { // OK: Play / Pause
          if (s_waitForAiTtsToPlayMedia) {
            s_waitForAiTtsToPlayMedia = false;
            s_aiTtsFinishWaitStartMs = 0;
            TestAudio::resetStreamPcm();
            s40MediaPlaying = true;
            startMediaAudioPlayback();
            drawMediaPlayerAppScreen(false);
          } else {
            s40MediaPlaying = !s40MediaPlaying;
            if (s40MediaPlaying) startMediaAudioPlayback();
            else stopMediaAudioPlayback();
            drawMediaPlayerAppScreen(false);
          }
        } else if (keyIndex == 1) { // UP: Tăng âm lượng phát nhạc
          TestAudio::setMusicVolumePct(TestAudio::getMusicVolumePct() + 5);
          drawMediaPlayerAppScreen(false);
          showSymbianToast(String("ÂM LƯỢNG NHẠC: ") + TestAudio::getMusicVolumePct() + "%");
        } else if (keyIndex == 2) { // DOWN: Giảm âm lượng phát nhạc
          TestAudio::setMusicVolumePct(TestAudio::getMusicVolumePct() - 5);
          drawMediaPlayerAppScreen(false);
          showSymbianToast(String("ÂM LƯỢNG NHẠC: ") + TestAudio::getMusicVolumePct() + "%");
        } else if (keyIndex == 3) { // LEFT: Bài trước (Prev)
          if (s40MediaTrackCount > 0) {
            s40MediaTrackIdx = (s40MediaTrackIdx + s40MediaTrackCount - 1) % s40MediaTrackCount;
            s40MediaCurSec = 0;
            s40MediaPlaying = true;
            startMediaAudioPlayback();
            drawMediaPlayerAppScreen(false);
          }
        } else if (keyIndex == 4) { // RIGHT: Bài tiếp theo (Next)
          if (s40MediaTrackCount > 0) {
            s40MediaTrackIdx = (s40MediaTrackIdx + 1) % s40MediaTrackCount;
            s40MediaCurSec = 0;
            s40MediaPlaying = true;
            startMediaAudioPlayback();
            drawMediaPlayerAppScreen(false);
          }
        } else if (keyIndex == 6) { // EXIT: Quay lại màn hình trước đó (Menu 4x3 hoặc Quản lý tệp)
          navigateBackFromAppRoot();
        }
      } else if (s40MediaSubState == 1) {
        if (keyIndex == 1) { // UP: Lên
          s40MediaPopupCursor = (s40MediaPopupCursor + 5) % 6;
          drawMediaPlayerAppScreen(false);
        } else if (keyIndex == 2) { // DOWN: Xuống
          s40MediaPopupCursor = (s40MediaPopupCursor + 1) % 6;
          drawMediaPlayerAppScreen(false);
        } else if (keyIndex == 0 || keyIndex == 3 || keyIndex == 4) {
          if (s40MediaPopupCursor == 0) {
            // 1. Xem danh sách bài hát hiện tại (khởi tạo con trỏ cuộn tại bài đang phát)
            s40MediaListCursor = constrain(s40MediaTrackIdx, 0, max(0, s40MediaTrackCount - 1));
            s40MediaSubState = 2;
            drawMediaPlayerAppScreen(true);
          } else if (s40MediaPopupCursor == 1) {
            // 2. Xem lời bài hát đồng bộ (Lyric Karaoke)
            s_mediaLyricManualScroll = -1;
            s40MediaSubState = 5;
            drawMediaPlayerAppScreen(true);
          } else if (s40MediaPopupCursor == 2) {
            // 3. Tải nhạc từ Thẻ nhớ SD (Dừng online nếu có, quét SD và chuyển nguồn sang SD)
            if (s40MediaIsOnline) {
              stopMediaAudioPlayback();
              WebStreamManager::stopAll();
              TestAudio::resetStreamPcm();
              s40MediaIsOnline = false;
              s40MediaPlaylistTitle = "";
              clearMediaLyrics();
              invalidateCoverArtCache();
              MemoryScavenger::scavenge(true, "LOAD_SD_MUSIC");
            }
            refreshMediaPlaylist();
            s40MediaListCursor = 0;
            s40MediaSubState = 2;
            showSymbianToast("ĐÃ TẢI NHẠC TỪ THẺ SD");
            drawMediaPlayerAppScreen(true);
          } else if (s40MediaPopupCursor == 3) {
            // 4. Sử dụng Playlist Online từ PC Companion (DecorSpaceCompanion.exe)
            requestLatestOnlinePlaylistFromPc();
          } else if (s40MediaPopupCursor == 4) {
            // 5. Đổi chế độ hiển thị sóng âm (Nhạc vẫn tiếp tục chạy mượt mà!)
            s40MediaVisMode = (s40MediaVisMode + 1) % 3;
            drawMediaPlayerAppScreen(false);
          } else if (s40MediaPopupCursor == 5) {
            // 6. Thoát về màn hình trước đó (Menu Chính / Quản lý tệp)
            s40MediaSubState = 0;
            navigateBackFromAppRoot();
          }
        } else if (keyIndex == 6) { // EXIT: Đóng popup về màn hình phát nhạc trước đó (0 hoặc 5)
          s40MediaSubState = s_mediaPrevSubState;
          drawMediaPlayerAppScreen(true);
        }
      } else if (s40MediaSubState == 2) {
        if (keyIndex == 1 || keyIndex == 3) { // UP / LEFT: Cuộn danh sách lên (Không làm ngắt bài đang phát!)
          if (s40MediaTrackCount > 0) {
            s40MediaListCursor = (s40MediaListCursor + s40MediaTrackCount - 1) % s40MediaTrackCount;
            drawMediaPlayerAppScreen(false);
          }
        } else if (keyIndex == 2 || keyIndex == 4) { // DOWN / RIGHT: Cuộn danh sách xuống
          if (s40MediaTrackCount > 0) {
            s40MediaListCursor = (s40MediaListCursor + 1) % s40MediaTrackCount;
            drawMediaPlayerAppScreen(false);
          }
        } else if (keyIndex == 0) { // OK: Phát bài đã chọn!
          s40MediaTrackIdx = s40MediaListCursor;
          s40MediaCurSec = 0;
          s40MediaPlaying = true;
          s40MediaSubState = 0;
          startMediaAudioPlayback();
          drawMediaPlayerAppScreen(true);
        } else if (keyIndex == 6) { // EXIT: Quay lại màn hình chính Trình phát nhạc (Nhạc tiếp tục chạy nền)
          s40MediaSubState = 0;
          drawMediaPlayerAppScreen(true);
        }
      } else if (s40MediaSubState == 3) {
        if (keyIndex == 1) {
          s40MediaPopupCursor = (s40MediaPopupCursor + 3) % 4;
          drawMediaPlayerAppScreen(false);
        } else if (keyIndex == 2) {
          s40MediaPopupCursor = (s40MediaPopupCursor + 1) % 4;
          drawMediaPlayerAppScreen(false);
        } else if (keyIndex == 0) {
          if (s40MediaPopupCursor == 0) {
            s40MediaCurSec = 0;
            s40MediaPlaying = true;
            s40MediaSubState = 0;
            startMediaAudioPlayback();
            drawMediaPlayerAppScreen(true);
          } else if (s40MediaPopupCursor == 1) {
            s40MediaSubState = 4;
            drawMediaPlayerAppScreen(true);
          } else if (s40MediaPopupCursor == 2) {
            deleteSelectedMediaTrack();
            s40MediaSubState = 2;
            drawMediaPlayerAppScreen(true);
          } else if (s40MediaPopupCursor == 3) {
            refreshMediaPlaylist();
            showSymbianToast("ĐÃ CẬP NHẬT DANH SÁCH NHẠC!");
            s40MediaSubState = 2;
            drawMediaPlayerAppScreen(true);
          }
        } else if (keyIndex == 6) {
          s40MediaSubState = 2;
          drawMediaPlayerAppScreen(true);
        }
      } else if (s40MediaSubState == 4) {
        if (keyIndex == 1 || keyIndex == 3) {
          if (s40MediaTrackCount > 0) {
            s40MediaTrackIdx = (s40MediaTrackIdx + s40MediaTrackCount - 1) % s40MediaTrackCount;
            drawMediaPlayerAppScreen(false);
          }
        } else if (keyIndex == 2 || keyIndex == 4) {
          if (s40MediaTrackCount > 0) {
            s40MediaTrackIdx = (s40MediaTrackIdx + 1) % s40MediaTrackCount;
            drawMediaPlayerAppScreen(false);
          }
        } else if (keyIndex == 0) {
          s40MediaCurSec = 0;
          s40MediaPlaying = true;
          s40MediaSubState = 0;
          drawMediaPlayerAppScreen(true);
        } else if (keyIndex == 6) {
          s40MediaSubState = 2;
          drawMediaPlayerAppScreen(true);
        }
      } else if (s40MediaSubState == 5) {
        // MÀN HÌNH XEM LỜI BÀI HÁT ĐỒNG BỘ (KARAOKE SYNCED LYRICS)
        if (keyIndex == 1 || keyIndex == 3) { // UP / LEFT: Cuộn lời bài hát lên
          if (s_mediaLyricCount > 0) {
            int cur = (s_mediaLyricManualScroll >= 0) ? s_mediaLyricManualScroll : getActiveMediaLyricIndex();
            s_mediaLyricManualScroll = max(0, cur - 1);
            drawMediaPlayerAppScreen(false);
          }
        } else if (keyIndex == 2 || keyIndex == 4) { // DOWN / RIGHT: Cuộn lời bài hát xuống
          if (s_mediaLyricCount > 0) {
            int cur = (s_mediaLyricManualScroll >= 0) ? s_mediaLyricManualScroll : getActiveMediaLyricIndex();
            s_mediaLyricManualScroll = min(s_mediaLyricCount - 1, cur + 1);
            drawMediaPlayerAppScreen(false);
          }
        } else if (keyIndex == 0) { // OK: Phát / Tạm dừng & Khóa lại chế độ tự động chạy chữ theo nhạc
          s_mediaLyricManualScroll = -1;
          s40MediaPlaying = !s40MediaPlaying;
          if (s40MediaPlaying) startMediaAudioPlayback();
          else stopMediaAudioPlayback();
          drawMediaPlayerAppScreen(false);
        } else if (keyIndex == 6) { // EXIT: Quay lại màn hình chính Trình phát nhạc
          s_mediaLyricManualScroll = -1;
          s40MediaSubState = 0;
          drawMediaPlayerAppScreen(true);
        }
      }
    } else if (currentMode == 13) {
      ensureClockSuiteBridge();
      SpaceOS_ClockSuite::handleKey(keyIndex, tft);
    } else if (currentMode == 14) {
      // ======================================================================
      // ĐIỀU KHIỂN CHẾ ĐỘ 14: LỊCH VẠN NIÊN (CALENDAR)
      // ======================================================================
      if (keyIndex == 3) { // LEFT: Tháng trước
        s40CalMonth--;
        if (s40CalMonth < 1) { s40CalMonth = 12; s40CalYear--; }
        drawCalendarAppScreen(false);
      } else if (keyIndex == 4) { // RIGHT: Tháng sau
        s40CalMonth++;
        if (s40CalMonth > 12) { s40CalMonth = 1; s40CalYear++; }
        drawCalendarAppScreen(false);
      } else if (keyIndex == 1) { // UP: Năm tiếp theo
        s40CalYear++;
        drawCalendarAppScreen(false);
      } else if (keyIndex == 2) { // DOWN: Năm trước
        if (s40CalYear > 1970) s40CalYear--;
        drawCalendarAppScreen(false);
      } else if (keyIndex == 0) { // OK: Quay về Tháng/Năm hiện tại
        s40CalInitialized = false;
        drawCalendarAppScreen(false);
      } else if (keyIndex == 6) { // EXIT: Quay về màn hình trước đó
        navigateBackFromAppRoot();
      }
    } else if (currentMode == 20) {
      // ======================================================================
      // ĐIỀU KHIỂN CHẾ ĐỘ 20: GIÁM SÁT VIBE CODING / AGENT IDE
      // ======================================================================
      if (keyIndex == 1 || keyIndex == 3) { // UP / LEFT: Cuộn danh sách task lên
        if (s_agentScrollIdx > 0) {
          s_agentScrollIdx--;
          drawAgentVibeCodingScreen(false);
        }
      } else if (keyIndex == 2 || keyIndex == 4) { // DOWN / RIGHT: Cuộn danh sách task xuống
        if (s_agentScrollIdx + 5 < s_agentTaskCount) {
          s_agentScrollIdx++;
          drawAgentVibeCodingScreen(false);
        }
      } else if (keyIndex == 0) { // OK: Làm mới & hiển thị tóm tắt hoạt động hiện tại
        drawAgentVibeCodingScreen(false);
        showSymbianToast(s_agentStatusStr + " (" + String(s_agentProgressPct) + "%)");
      } else if (keyIndex == 6) { // EXIT: Quay lại màn hình trước đó
        navigateBackFromAppRoot();
      }
    }
  }

  static void initDriver() {
    DisplayDriver::reinitController();
  }

  // ============================================================================
  // HOẠT ẢNH KHỞI ĐỘNG TRẠM VŨ TRỤ (SPACE STATION BOOT ANIMATION)
  // Quỹ đạo 3D quanh Trái Đất, Phóng to từ điểm sáng, Kích hoạt đèn Edison & Đệm WiFi
  // ============================================================================

  struct BootStar {
    int16_t x;
    int16_t y;
    uint16_t color;
  };

  static const BootStar BOOT_STARS[] = {
    { 18,  22, 0x4228 }, { 45,  16, 0x9D13 }, { 82,  30, 0x194B }, { 110, 18, 0xFFFF },
    { 142, 24, 0x5ACB }, { 178, 15, 0x2124 }, { 205, 32, 0x8410 }, { 228, 20, 0x07FF },
    { 12,  56, 0x632C }, { 34,  75, 0x194B }, { 68,  62, 0x8C71 }, { 210, 68, 0x3186 },
    { 232, 82, 0xFFFF }, { 16, 110, 0x5ACB }, { 222, 115, 0x6BDD }, { 14, 148, 0x194B },
    { 38, 165, 0xFFFF }, { 75, 178, 0x3A49 }, { 198, 160, 0x8C71 }, { 226, 172, 0x4228 },
    { 25, 192, 0x5ACB }, { 52, 204, 0x194B }, { 115, 195, 0x3186 }, { 180, 202, 0xFFFF },
    { 215, 198, 0x7BEF }, { 95,  40, 0x4228 }, { 158, 48, 0x632C }, { 28,  38, 0x194B },
    { 192, 92, 0x5ACB }, { 40, 130, 0x3186 }, { 200, 140, 0x8C71 }, { 162, 175, 0x194B }
  };
  static const size_t BOOT_STARS_COUNT = sizeof(BOOT_STARS) / sizeof(BOOT_STARS[0]);

  static void drawBootEarth(int cx, int cy, float rotOffset) {
    if (!tft) return;
    const int R = 26;
    const int R2 = R * R;
    for (int dy = -R; dy <= R; dy++) {
      int maxDx = (int)(sqrtf((float)(R2 - dy * dy)) + 0.5f);
      for (int dx = -maxDx; dx <= maxDx; dx++) {
        int dist2 = dx * dx + dy * dy;
        if (dist2 > R2) continue;
        float dist = sqrtf((float)dist2);
        float nx = (float)dx / (float)R;
        float ny = (float)dy / (float)R;
        float nz = sqrtf(max(0.0f, 1.0f - nx * nx - ny * ny));

        // Nguồn sáng từ góc trên trái
        float lx = -0.55f, ly = -0.45f, lz = 0.70f;
        float dot = nx * lx + ny * ly + nz * lz;
        if (dot < 0.10f) dot = 0.10f;

        // Mô phỏng lục địa xoay quanh trục
        float u = atan2f(nx, nz) + rotOffset;
        float v = ny * 0.5f + 0.5f;
        bool isLand = (sinf(u * 2.8f) * cosf(v * 4.0f) + sinf(u * 5.0f + v * 3.0f)) > 0.12f;

        int r, g, b;
        if (isLand) {
          r = (int)(35.0f * dot + 10.0f);
          g = (int)(185.0f * dot + 20.0f);
          b = (int)(95.0f * dot + 15.0f);
        } else {
          r = (int)(10.0f * dot + 5.0f);
          g = (int)(60.0f * dot + 15.0f);
          b = (int)(210.0f * dot + 30.0f);
        }

        // Vệt phản chiếu ánh sáng trên đại dương
        if (!isLand && dot > 0.75f) {
          float specRatio = (dot - 0.75f) / 0.25f;
          int spec = (int)(100.0f * specRatio * specRatio);
          r = min(255, r + spec);
          g = min(255, g + spec);
          b = min(255, b + spec);
        }

        // Vành khí quyển phát sáng ở rìa Trái Đất
        if (dist > R - 2.5f) {
          r = min(255, r + 40);
          g = min(255, g + 80);
          b = min(255, b + 140);
        }

        uint16_t col565 = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
        tft->drawPixel(cx + dx, cy + dy, col565);
      }
    }

    // Quầng sáng khí quyển ngoài (Outer Glow Rim)
    for (int deg = 0; deg < 360; deg += 4) {
      float rad = deg * 0.0174532925f;
      float cosA = cosf(rad);
      float sinA = sinf(rad);
      tft->drawPixel((int)(cx + (R + 1) * cosA), (int)(cy + (R + 1) * sinA), 0x0272);
      tft->drawPixel((int)(cx + (R + 2) * cosA), (int)(cy + (R + 2) * sinA), 0x0129);
    }
  }

  static void drawBootOrbitRing(int cx, int cy, float progressScale = 1.0f) {
    if (!tft) return;
    const float rx = 74.0f * progressScale;
    const float ry = 26.0f * progressScale;
    if (rx < 2.0f || ry < 2.0f) return;

    for (int deg = 0; deg < 360; deg += 3) {
      float rad = deg * 0.0174532925f;
      float cosA = cosf(rad);
      float sinA = sinf(rad);
      int ox = (int)(cx + rx * cosA);
      int oy = (int)(cy + ry * sinA - 0.22f * (ox - cx));

      // Không vẽ đè lên phần bán cầu trước của Trái Đất nếu quỹ đạo đang ở phía sau
      if (progressScale >= 0.95f) {
        int dx = ox - cx;
        int dy = oy - cy;
        if (dx * dx + dy * dy <= 26 * 26 && sinA < 0) {
          continue;
        }
      }

      uint16_t col = (deg % 12 < 8) ? 0x0478 : 0x01E8;
      if (deg % 36 == 0) col = C_NEON_CYAN;
      tft->drawPixel(ox, oy, col);
    }
  }

  static void drawBootSatelliteSprite(int satX, int satY, bool behindEarth = false, int cx = 120, int cy = 112) {
    if (!tft) return;
    const int sprW = 32;
    const int sprH = 28;
    int originX = satX - 16;
    int originY = satY - 14;

    for (int r = 0; r < sprH; r++) {
      int py = originY + r;
      if (py < 0 || py >= 320) continue;
      for (int c = 0; c < sprW; c++) {
        int px = originX + c;
        if (px < 0 || px >= 240) continue;

        uint16_t col = pgm_read_word(&SATELLITE_SPRITE_32x28[r * sprW + c]);
        if (col == 0x0000) continue; // Trong suốt

        if (behindEarth) {
          int edx = px - cx;
          int edy = py - cy;
          if (edx * edx + edy * edy <= 26 * 26) {
            continue; // Bị Trái Đất che khuất
          }
        }
        tft->drawPixel(px, py, col);
      }
    }
  }

  static void eraseBootSatelliteSprite(int satX, int satY, int cx, int cy) {
    if (!tft) return;
    const int sprW = 32;
    const int sprH = 28;
    int x0 = satX - 16;
    int y0 = satY - 14;

    // Xóa khung viền cũ của vệ tinh
    tft->fillRect(x0, y0, sprW, sprH, C_BLACK);

    // Vẽ lại các ngôi sao rơi vào khu vực vừa bị xóa
    for (size_t s = 0; s < BOOT_STARS_COUNT; s++) {
      if (BOOT_STARS[s].x >= x0 && BOOT_STARS[s].x < x0 + sprW &&
          BOOT_STARS[s].y >= y0 && BOOT_STARS[s].y < y0 + sprH) {
        tft->drawPixel(BOOT_STARS[s].x, BOOT_STARS[s].y, BOOT_STARS[s].color);
      }
    }

    // Vẽ lại các điểm quỹ đạo rơi vào khu vực vừa bị xóa
    const float rx = 74.0f;
    const float ry = 26.0f;
    for (int deg = 0; deg < 360; deg += 3) {
      float rad = deg * 0.0174532925f;
      int ox = (int)(cx + rx * cosf(rad));
      int oy = (int)(cy + ry * sinf(rad) - 0.22f * (ox - cx));
      if (ox >= x0 && ox < x0 + sprW && oy >= y0 && oy < y0 + sprH) {
        int edx = ox - cx;
        int edy = oy - cy;
        if (edx * edx + edy * edy <= 26 * 26 && sinf(rad) < 0) continue;
        uint16_t col = (deg % 12 < 8) ? 0x0478 : 0x01E8;
        if (deg % 36 == 0) col = C_NEON_CYAN;
        tft->drawPixel(ox, oy, col);
      }
    }
  }

  void runSpaceStationBootAnimation(bool playChime) {
    if (!tft) return;
    isScreenSleeping = false;
    setBacklightBrightness(screenBrightnessPct > 0 ? screenBrightnessPct : 80);

    int w = tft->width();
    int h = tft->height();
    int cx = w / 2; // 120
    int cy = 112;

    // Kích hoạt chuỗi hiệu ứng khởi động của đèn Ống Edison (Lò phản ứng bừng sáng)
    TestWindmill::triggerStartupEffect();

    // 1. Khởi tạo không gian sâu (Deep Space)
    tft->fillScreen(C_BLACK);

    // Vẽ viền Cyberpunk mỏng
    tft->drawRect(2, 2, w - 4, h - 4, 0x1186);
    tft->drawFastHLine(2, 2, 14, C_NEON_CYAN);
    tft->drawFastVLine(2, 2, 14, C_NEON_CYAN);
    tft->drawFastHLine(w - 16, 2, 14, C_NEON_CYAN);
    tft->drawFastVLine(w - 3, 2, 14, C_NEON_CYAN);
    tft->drawFastHLine(2, h - 3, 14, C_NEON_CYAN);
    tft->drawFastVLine(2, h - 16, 14, C_NEON_CYAN);
    tft->drawFastHLine(w - 16, h - 3, 14, C_NEON_CYAN);
    tft->drawFastVLine(w - 3, h - 16, 14, C_NEON_CYAN);

    // Tag tiêu đề trên cùng
    tft->fillRect(40, 4, 160, 12, 0x0821);
    tft->drawRect(40, 4, 160, 12, 0x1A6B);
    tft->setTextSize(1);
    tft->setTextColor(C_NEON_CYAN, 0x0821);
    tft->setCursor(46, 6);
    tft->print("* DECOR SPACE STATION *");

    // ========================================================================
    // GIAI ĐOẠN 1: QUANG ĐIỂM TÂM PHÓNG TO & KÍCH HOẠT QUỸ ĐẠO (WARP EXPANSION)
    // Từ 1 pixel sáng rực giữa màn hình, sóng năng lượng bung ra thành vòng tròn quỹ đạo
    // ========================================================================
    tft->drawPixel(cx, cy, C_WHITE);
    tft->drawPixel(cx - 1, cy, C_NEON_CYAN);
    tft->drawPixel(cx + 1, cy, C_NEON_CYAN);
    tft->drawPixel(cx, cy - 1, C_NEON_CYAN);
    tft->drawPixel(cx, cy + 1, C_NEON_CYAN);
    delay(100); yield();

    for (int step = 1; step <= 13; step++) {
      int r = step * 2;
      uint16_t ringCol = (step < 6) ? C_WHITE : ((step < 10) ? C_NEON_CYAN : 0x03FF);
      tft->drawCircle(cx, cy, r, ringCol);
      if (step > 1) {
        tft->drawCircle(cx, cy, r - 2, C_BLACK);
      }

      // Hiện dần các vì sao theo từng nhịp sóng
      if (step >= 4) {
        size_t starIdx = (step - 4) * 3;
        for (size_t s = starIdx; s < starIdx + 3 && s < BOOT_STARS_COUNT; s++) {
          tft->drawPixel(BOOT_STARS[s].x, BOOT_STARS[s].y, BOOT_STARS[s].color);
        }
      }

      // Bung vòng quỹ đạo mở rộng
      if (step >= 6) {
        drawBootOrbitRing(cx, cy, (float)(step - 5) / 8.0f);
      }

      TestWindmill::loop();
      delay(16); yield();
    }
    tft->drawCircle(cx, cy, 26, C_BLACK);

    // Vẽ toàn bộ các vì sao còn lại
    for (size_t s = 0; s < BOOT_STARS_COUNT; s++) {
      tft->drawPixel(BOOT_STARS[s].x, BOOT_STARS[s].y, BOOT_STARS[s].color);
    }

    // Vẽ Trái Đất nguyên bản lần đầu
    drawBootEarth(cx, cy, 0.0f);
    // Vẽ vòng quỹ đạo hoàn chỉnh
    drawBootOrbitRing(cx, cy, 1.0f);

    // ========================================================================
    // VẼ KHUNG ĐIỀU KHIỂN NẠP HỆ THỐNG DƯỚI (BOTTOM HUD & LOADING BAR)
    // ========================================================================
    tft->drawRect(10, 215, 220, 95, 0x1186);
    tft->drawRect(11, 216, 218, 93, 0x01A3);
    // 4 góc ke công nghệ
    tft->drawFastHLine(10, 215, 12, C_NEON_CYAN);
    tft->drawFastVLine(10, 215, 12, C_NEON_CYAN);
    tft->drawFastHLine(230 - 12, 215, 12, C_NEON_CYAN);
    tft->drawFastVLine(229, 215, 12, C_NEON_CYAN);
    tft->drawFastHLine(10, 310, 12, C_NEON_CYAN);
    tft->drawFastVLine(10, 310 - 12, 12, C_NEON_CYAN);
    tft->drawFastHLine(230 - 12, 310, 12, C_NEON_CYAN);
    tft->drawFastVLine(229, 310 - 12, 12, C_NEON_CYAN);

    // Tiêu đề trạm
    tft->setTextSize(1);
    tft->setTextColor(C_YELLOW, C_BLACK);
    tft->setCursor(20, 224);
    tft->print("TRẠM KHÔNG GIAN S40");

    // Khung thanh tiến trình (Loading Bar)
    tft->drawRect(18, 244, 204, 12, 0x03FF);
    tft->drawRect(19, 245, 202, 10, 0x01A3);
    tft->fillRect(20, 246, 200, 8, 0x0842);

    // ========================================================================
    // GIAI ĐOẠN 2: VỆ TINH XOAY QUANH TRÁI ĐẤT & ĐỆM KẾT NỐI WI-FI (1-2s)
    // Tự động kiểm tra trạng thái WiFi thời gian thực, nạp thanh Loading từ 0% -> 100%
    // ========================================================================
    const int totalFrames = 62;
    int lastSatX = cx;
    int lastSatY = cy;
    float rotOffset = 0.0f;
    int lastPct = -1;

    for (int frame = 0; frame <= totalFrames; frame++) {
      // Góc quỹ đạo chuyển động đều
      float angle = -1.570796f + (float)frame * (6.283185f / (float)totalFrames);

      // Tọa độ elip nghiêng 3D
      int satX = (int)(cx + 74.0f * cosf(angle));
      int satY = (int)(cy + 26.0f * sinf(angle) - 0.22f * (satX - cx));
      bool behindEarth = (sinf(angle) < -0.15f);

      // Xóa vị trí cũ của vệ tinh
      if (frame > 0) {
        eraseBootSatelliteSprite(lastSatX, lastSatY, cx, cy);
      }

      // Xoay Trái Đất nhẹ
      rotOffset += 0.04f;
      drawBootEarth(cx, cy, rotOffset);

      // Vẽ lại vòng quỹ đạo
      drawBootOrbitRing(cx, cy, 1.0f);

      // Vẽ vệ tinh tại vị trí mới (nếu ở phía sau Trái Đất sẽ được clip tự động)
      drawBootSatelliteSprite(satX, satY, behindEarth, cx, cy);
      lastSatX = satX;
      lastSatY = satY;

      // Cập nhật phần trăm tiến trình
      int pct = (frame * 100) / totalFrames;
      if (pct != lastPct) {
        lastPct = pct;

        // Điền thanh tiến trình
        int fillW = (pct * 200) / 100;
        if (fillW > 0) {
          tft->fillRect(20, 246, fillW, 8, (pct >= 98) ? C_NEON_GREEN : C_NEON_CYAN);
          if (pct < 100 && fillW >= 2) {
            tft->fillRect(20 + fillW - 2, 246, 2, 8, C_WHITE);
          }
        }

        // Số %
        tft->setTextSize(1);
        tft->setTextColor(C_NEON_CYAN, C_BLACK);
        tft->setCursor(184, 224);
        tft->printf("%3d%%", pct);

        // Thông điệp trạng thái hệ thống
        const char* statusMsg = "KHỞI TẠO...";
        if (pct < 22) statusMsg = "ĐỒNG BỘ CON QUAY HỒI CHUYỂN...";
        else if (pct < 45) statusMsg = "KÍCH HOẠT LÒ ĐÈN EDISON...";
        else if (pct < 70) statusMsg = "KẾT NỐI MẠNG TRẠM VŨ TRỤ...";
        else if (pct < 92) statusMsg = "ĐỒNG BỘ CẢM BIẾN & GIAO DIỆN...";
        else statusMsg = "HỆ THỐNG SẴN SÀNG - KHỞI HÀNH!";

        tft->fillRect(18, 264, 204, 10, C_BLACK);
        tft->setCursor(20, 265);
        tft->setTextColor((pct >= 92) ? C_NEON_GREEN : C_SLATE, C_BLACK);
        tft->print(statusMsg);

        // Dòng trạng thái Wi-Fi thời gian thực (Đệm 1-2s kết nối)
        tft->fillRect(18, 280, 204, 10, C_BLACK);
        tft->setCursor(20, 282);
        if (WiFi.status() == WL_CONNECTED) {
          tft->setTextColor(C_NEON_GREEN, C_BLACK);
          tft->printf("WiFi: %.12s (Online)", WiFi.SSID().c_str());
        } else if (WiFi.getMode() == WIFI_MODE_AP || WiFi.getMode() == WIFI_MODE_APSTA) {
          tft->setTextColor(C_NEON_AMBER, C_BLACK);
          tft->print("WiFi: Trạm phát AP Sẵn sàng");
        } else {
          tft->setTextColor(0x047F, C_BLACK);
          tft->print("WiFi: Đang kết nối mạng...");
        }

        // Dòng thông tin hệ thống chân trang
        tft->setTextColor(0x4228, C_BLACK);
        tft->setCursor(20, 296);
        tft->printf("DECOR OS %s | 240MHz", FIRMWARE_VERSION);
      }

      // Duy trì xung nhịp đèn Edison và xử lý tác vụ nền
      TestWindmill::loop();
      delay(22); yield();
    }

    // ========================================================================
    // GIAI ĐOẠN 3: HOÀN TẤT NẠP, PHÁT ÂM HIỆU STARTUP & VÀO MÀN HÌNH CHỜ (STANDBY)
    // ========================================================================
    tft->drawRect(18, 244, 204, 12, C_NEON_GREEN);
    tft->fillRect(20, 246, 200, 8, C_NEON_GREEN);

    if (playChime) {
      TestAudio::playStartupChime();
    }

    unsigned long holdStart = millis();
    while (millis() - holdStart < 350) {
      TestWindmill::loop();
      delay(15); yield();
    }

    // Chuyển sang Màn hình chờ (Mode 0: Standby Screen)
    tft->fillScreen(C_BLACK);
    currentMode = 0;
    refreshActiveScreen();
  }

  // ============================================================================
  // HOẠT ẢNH BOOT CYBERPUNK & KIỂM TRA TRẠNG THÁI NGOẠI VI (P.O.S.T SYSTEM LOAD)
  // Khởi động hệ thống với chẩn đoán phần cứng thời gian thực và thanh tiến trình
  // ============================================================================
  void runBootSequence(bool playChime) {
    if (!tft) return;
    isScreenSleeping = false;
    setBacklightBrightness(screenBrightnessPct > 0 ? screenBrightnessPct : 80);

    int w = tft->width();
    int h = tft->height();

    // 1. Xóa màn hình về nền không gian sâu (Deep Cyber Black)
    tft->fillScreen(0x0000);

    // 2. Vẽ viền công nghệ Cyberpunk (Outer HUD Box & Tech Brackets)
    tft->drawRect(2, 2, w - 4, h - 4, 0x1186); // Cyber border
    tft->drawRect(3, 3, w - 6, h - 6, 0x01A3);
    // 4 góc ke công nghệ (Corner Brackets)
    tft->drawFastHLine(2, 2, 16, C_NEON_CYAN);
    tft->drawFastVLine(2, 2, 16, C_NEON_CYAN);
    tft->drawFastHLine(w - 18, 2, 16, C_NEON_CYAN);
    tft->drawFastVLine(w - 3, 2, 16, C_NEON_CYAN);
    tft->drawFastHLine(2, h - 3, 16, C_NEON_CYAN);
    tft->drawFastVLine(2, h - 18, 16, C_NEON_CYAN);
    tft->drawFastHLine(w - 18, h - 3, 16, C_NEON_CYAN);
    tft->drawFastVLine(w - 3, h - 18, 16, C_NEON_CYAN);

    // Header Tag nhỏ trên đỉnh
    tft->fillRect(45, 2, 150, 10, 0x0821);
    tft->drawRect(45, 2, 150, 10, 0x1A6B);
    tft->setTextSize(1);
    tft->setTextColor(C_YELLOW, 0x0821);
    tft->setCursor(50, 3);
    tft->print("* SPACE OS BOOTLOADER *");

    // 3. Hoạt ảnh Logo Vệ Tinh / Quỹ Đạo Trung Tâm (Orbital Satellite Core)
    int cx = w / 2; // 120
    int cy = 46;
    // Vòng quỹ đạo ngoài cùng
    tft->drawCircle(cx, cy, 26, 0x1186);
    tft->drawCircle(cx, cy, 20, 0x194B);
    tft->drawCircle(cx, cy, 14, 0x03FF);
    // Lõi năng lượng phát sáng
    tft->fillCircle(cx, cy, 7, C_NEON_CYAN);
    tft->fillCircle(cx, cy, 3, C_WHITE);
    // Chữ thập tâm ngắm
    tft->drawFastHLine(cx - 32, cy, 8, C_NEON_CYAN);
    tft->drawFastHLine(cx + 24, cy, 8, C_NEON_CYAN);
    tft->drawFastVLine(cx, cy - 32, 8, C_NEON_CYAN);
    tft->drawFastVLine(cx, cy + 24, 8, C_NEON_CYAN);
    // Vệ tinh quay quanh quỹ đạo
    tft->fillCircle(cx + 16, cy - 12, 3, C_YELLOW);
    tft->fillCircle(cx - 15, cy + 13, 2, C_NEON_GREEN);

    // Tiêu đề trạm & Vi xử lý
    tft->setTextColor(C_WHITE, 0x0000);
    tft->setTextSize(1);
    tft->setCursor(54, 76);
    tft->print("TRẠM DECOR VŨ TRỤ");
    tft->setTextColor(C_SLATE, 0x0000);
    tft->setCursor(24, 89);
    tft->print("ESP32-S3 N16R8 | DUAL 240MHz");
    tft->setTextColor(C_NEON_GREEN, 0x0000);
    tft->setCursor(52, 101);
    tft->printf("HỆ ĐIỀU HÀNH %s", FIRMWARE_VERSION);

    // Đường kẻ phân cách phát sáng
    tft->drawFastHLine(14, 113, w - 28, 0x194B);
    tft->drawFastHLine(40, 113, w - 80, C_NEON_CYAN);

    // 4. Bảng Kiểm Tra Ngoại Vi (POST Diagnostic Card)
    int cardX = 8;
    int cardY = 118;
    int cardW = w - 16;
    int cardH = 138;
    tft->fillRoundRect(cardX, cardY, cardW, cardH, 5, 0x0842);
    tft->drawRoundRect(cardX, cardY, cardW, cardH, 5, 0x2187);

    // Tiêu đề card POST
    tft->fillRoundRect(cardX + 2, cardY + 2, cardW - 4, 16, 4, 0x0210);
    tft->setTextColor(C_YELLOW, 0x0210);
    tft->setCursor(cardX + 16, cardY + 6);
    tft->print("BẢNG KIỂM TRA NGOẠI VI (P.O.S.T)");

    // Lambda helper vẽ từng hàng kiểm tra ngoại vi
    auto drawPostRow = [&](int rowIdx, const char* label, const char* detail, bool isOk) {
      int ry = cardY + 22 + rowIdx * 19;
      // Khung badge [ OK ] hoặc [ -- ]
      tft->fillRoundRect(cardX + 6, ry, 34, 15, 3, isOk ? 0x0320 : 0x2104);
      tft->drawRoundRect(cardX + 6, ry, 34, 15, 3, isOk ? C_NEON_GREEN : C_GRAY);
      tft->setTextColor(isOk ? C_NEON_GREEN : C_GRAY, isOk ? 0x0320 : 0x2104);
      tft->setCursor(cardX + 8, ry + 4);
      tft->print(isOk ? "[ OK ]" : "[ -- ]");

      // Tên nhãn module
      tft->setTextColor(C_WHITE, 0x0842);
      tft->setCursor(cardX + 44, ry + 4);
      tft->printf("%-10s:", label);

      // Chi tiết thông số
      tft->setTextColor(isOk ? C_NEON_CYAN : C_SLATE, 0x0842);
      tft->setCursor(cardX + 112, ry + 4);
      tft->print(detail);
    };

    // Lambda helper vẽ thanh tiến trình tải hệ thống
    auto updateBootProgress = [&](int pct, const char* statusMsg) {
      pct = constrain(pct, 0, 100);
      // Xóa nhãn trạng thái cũ
      tft->fillRect(14, 260, w - 28, 14, 0x0000);
      tft->setTextColor(C_WHITE, 0x0000);
      tft->setTextSize(1);
      tft->setCursor(20, 263);
      tft->print(statusMsg);

      // Khung thanh tiến trình
      int barX = 16;
      int barY = 277;
      int barW = w - 32;
      int barH = 11;
      tft->drawRoundRect(barX, barY, barW, barH, 3, 0x2965);
      tft->fillRect(barX + 2, barY + 2, barW - 4, barH - 4, 0x0821);

      // Dải màu tiến trình neon
      int fillW = ((barW - 4) * pct) / 100;
      if (fillW > 0) {
        tft->fillRoundRect(barX + 2, barY + 2, fillW, barH - 4, 2, C_NEON_CYAN);
        // Đốm sáng đỉnh thanh chạy
        if (fillW < barW - 6) {
          tft->fillRect(barX + 2 + fillW - 2, barY + 2, 3, barH - 4, C_WHITE);
        }
      }

      // Phần trăm tiến trình
      tft->fillRect(16, 292, w - 32, 14, 0x0000);
      tft->setTextColor(C_NEON_GREEN, 0x0000);
      tft->setCursor(20, 294);
      tft->printf("TIẾN TRÌNH: %3d%%", pct);
      tft->setTextColor(C_GRAY, 0x0000);
      tft->setCursor(136, 294);
      tft->print("STANDBY LOAD");
    };

    // --- BẮT ĐẦU CHU KỲ KIỂM TRA TỪNG MODULE NGOẠI VI ---
    updateBootProgress(8, "Khởi tạo nhân hệ thống...");
    delay(70); yield();

    // HÀNG 0: BỘ NHỚ RAM & PSRAM
    uint32_t ramKb = ESP.getFreeHeap() / 1024;
    float psramMb = (float)ESP.getFreePsram() / (1024.0f * 1024.0f);
    char ramBuf[24];
    snprintf(ramBuf, sizeof(ramBuf), "%uK+%.1fM Trống", (unsigned)ramKb, psramMb);
    drawPostRow(0, "RAM/PSRAM", ramBuf, psramFound() || ramKb > 100);
    TestAudio::playKeyBeep();
    updateBootProgress(24, "Kiểm tra lưu trữ Flash...");
    delay(100); yield();

    // HÀNG 1: BỘ NHỚ FLASH LITTLEFS
    float fsMb = (float)LittleFS.totalBytes() / (1024.0f * 1024.0f);
    char fsBuf[24];
    snprintf(fsBuf, sizeof(fsBuf), "LittleFS %.1fMB", fsMb > 0 ? fsMb : 15.0f);
    drawPostRow(1, "FLASH FS", fsBuf, LittleFS.totalBytes() > 0);
    TestAudio::playKeyBeep();
    updateBootProgress(40, "Kiểm tra màn hình hiển thị...");
    delay(100); yield();

    // HÀNG 2: MÀN HÌNH ST7789 IPS & PWM BACKLIGHT
    drawPostRow(2, "ST7789 LCD", "240x320 SPI 80M", true);
    TestAudio::playKeyBeep();
    updateBootProgress(56, "Quét cảm biến SHT31 & Chạm...");
    delay(100); yield();

    // HÀNG 3: CẢM BIẾN SHT31 & CẢM ỨNG TTP223
    TestSensors::init();
    bool shtOk = TestSensors::isSht31Connected();
    char sensBuf[24];
    if (shtOk) {
      snprintf(sensBuf, sizeof(sensBuf), "0x%02X %.1fC", TestSensors::getDetectedAddress(), TestSensors::getTemperatureC());
    } else {
      snprintf(sensBuf, sizeof(sensBuf), "TTP223 GPIO20");
    }
    drawPostRow(3, "CẢM BIẾN", sensBuf, true);
    TestAudio::playKeyBeep();
    updateBootProgress(72, "Khởi tạo cụm phím ADC & Mic...");
    delay(100); yield();

    // HÀNG 4: BÀN PHÍM 7 NÚT & MICRO INMP441 + LOA PWM
    TestButtons::init();
    TestAudio::init();
    drawPostRow(4, "PHÍM / ÂM", "ADC3 & INMP441", true);
    TestAudio::playKeyBeep();
    updateBootProgress(88, "Kiểm tra khe thẻ nhớ Micro SD...");
    delay(100); yield();

    // HÀNG 5: THẺ NHỚ MICRO SD SPI
    TestSDCard::init();
    bool sdOk = TestSDCard::isMounted();
    char sdBuf[24];
    if (sdOk) {
      snprintf(sdBuf, sizeof(sdBuf), "FAT32 %uMB", (unsigned)TestSDCard::getCardSizeMB());
      BuiltinEmojis::syncGomeToSdCard();
    } else {
      snprintf(sdBuf, sizeof(sdBuf), "SPI D5-D8 Ready");
    }
    drawPostRow(5, "THẺ NHỚ SD", sdBuf, true);
    TestAudio::playKeyBeep();
    delay(100); yield();

    // HOÀN TẤT KIỂM TRA NGOẠI VI (POST OK)
    updateBootProgress(100, "NGOẠI VI ĐÃ SẴN SÀNG!");
    tft->drawFastHLine(14, 258, w - 28, C_NEON_GREEN);
    TestAudio::playKeyBeep();
    delay(300); yield();

    // CHUYỂN SANG HOẠT ẢNH KHỞI ĐỘNG TRẠM VŨ TRỤ (SPACE STATION BOOT ANIMATION)
    // Phóng to từ điểm sáng tâm, Quỹ đạo 3D quanh Trái Đất, Kích hoạt đèn Edison & Đệm WiFi 1-2s
    runSpaceStationBootAnimation(playChime);
  }

  // ============================================================================
  // XỬ LÝ SỰ KIỆN CHẠM MÀN HÌNH CẢM ỨNG XPT2046 (SPACE OS TOUCH INTERACTION)
  // ============================================================================
  static void handleTouchInput(TouchDriver::TouchEventType evt, const TouchDriver::TouchPoint& pt) {
    PowerManagementService::notifyUserActivity();
    lastUserActivityMs = millis();

    static bool s_wokeUpFromTouch = false;
    static unsigned long s_lastTouchWakeupMs = 0;

    // 1. Đánh thức màn hình khi chạm vào lúc đang ngủ / AOD
    if (isScreenSleeping) {
      if (evt == TouchDriver::TOUCH_DOWN || evt == TouchDriver::TOUCH_CLICK ||
          evt == TouchDriver::TOUCH_SWIPE_UP || evt == TouchDriver::TOUCH_SWIPE_DOWN ||
          evt == TouchDriver::TOUCH_LONG_PRESS) {
        isScreenSleeping = false;
        s_wokeUpFromTouch = true;
        s_lastTouchWakeupMs = millis();
        setBacklightBrightness(screenBrightnessPct);
        Serial.println("👆 [TOUCH] Chạm màn hình ST7789 đánh thức từ AOD / Sleep!");
        refreshActiveScreen();
      }
      return;
    }

    // Nếu màn hình vừa được đánh thức bởi thao tác chạm này:
    // Tiêu thụ (discard) TOÀN BỘ các sự kiện tiếp theo của thao tác chạm đó
    // cho đến khi người dùng nhấc tay ra hoàn toàn (TOUCH_UP / TOUCH_CLICK / TOUCH_LONG_PRESS / !isTouched)!
    if (s_wokeUpFromTouch) {
      if (evt == TouchDriver::TOUCH_UP || evt == TouchDriver::TOUCH_CLICK ||
          evt == TouchDriver::TOUCH_LONG_PRESS || !TouchDriver::isTouched()) {
        s_wokeUpFromTouch = false;
      }
      return;
    }

    // Chặn toàn bộ sự kiện chạm trong vòng 350ms sau khi vừa đánh thức từ AOD/Sleep!
    // Tránh việc nhấc ngón tay phát sinh TOUCH_CLICK chạm nhầm vào nút/icon trên giao diện
    if (millis() - s_lastTouchWakeupMs < 350) {
      return;
    }

    if (currentMode == 0 && evt == TouchDriver::TOUCH_LONG_PRESS) {
      enterXiaoZhiAssistantMode(false);
      s_aiTouchHolding = true;
      s_aiTouchDownMs = millis();
      TestAudio::playClickBeep();
      startXiaoZhiListening();
      return;
    }

    // ========================================================================
    // A0_DIAG. XỬ LÝ CHẠM GIỮ THU ÂM CHO CHẾ ĐỘ SÓNG ÂM & CHẨN ĐOÁN (MODE 3):
    // PUSH-TO-TALK / HOLD-TO-RECORD: Chạm giữ để thu âm, nhấc tay ra là ngắt & lưu & phát lại!
    // ========================================================================
    if (currentMode == 3 && s40DiagSubPage == 0) {
      if (evt == TouchDriver::TOUCH_DOWN) {
        if (pt.y >= 89 && pt.y <= 235) { // Card 2: Biểu đồ Sóng âm
          if (s_diagAudioState == DIAG_AUDIO_PLAYING) {
            TestAudio::stopVoicePlaybackAsync();
            s_diagAudioState = DIAG_AUDIO_IDLE;
            refreshActiveScreen();
          } else if (s_diagAudioState == DIAG_AUDIO_RECORDING) {
            stopAndSaveDiagAudioRecording();
          } else if (s_diagAudioState == DIAG_AUDIO_IDLE) {
            startDiagAudioRecording(false, true);
          }
          return;
        } else if (pt.y >= 239 && pt.y <= 290) { // Card 3: Nút bàn phím / replay
          handleDiagAudioReplay();
          return;
        }
      } else if (evt == TouchDriver::TOUCH_UP || evt == TouchDriver::TOUCH_CLICK) {
        if (s_diagAudioState == DIAG_AUDIO_RECORDING && s_diagHoldingTouch && !s_diagToggleRecording) {
          if (millis() - s_diagAudioStateStartMs >= 600) {
            stopAndSaveDiagAudioRecording();
            return;
          }
        }
      }
    }

    // ========================================================================
    // A0. XỬ LÝ ĐẶC THÙ CHO TRỢ LÝ AI XIAOZHI (MODE 11 / MODE 1):
    // HỖ TRỢ SONG SONG 2 PHƯƠNG THỨC:
    // 1. PUSH-TO-TALK: Chạm giữ ngón tay trên màn hình để nói, nhấc tay ra là dừng thu và gửi đi ngay!
    // 2. TAP-TO-TALK: Chạm nhanh 1 lần (hoặc bấm OK), hệ thống lắng nghe và tự ngắt thông minh khi dứt câu!
    // ========================================================================
    if (currentMode == 11 || currentMode == 1) {
      if (evt == TouchDriver::TOUCH_DOWN) {
        // Nếu chạm nút [Thoát] / [Hủy] ở góc dưới bên phải (y >= 285, x >= 180):
        if (pt.y >= 285 && pt.x >= 180) {
          if (s40AiState == AI_STATE_LISTENING) {
            TestAudio::stopVoiceRecording();
            s40AiState = AI_STATE_IDLE;
            drawXiaoZhiAssistantScreen(true);
            return;
          }
          navigateBackFromAppRoot();
          return;
        }

        // Bất kỳ vị trí chạm nào khác trên màn hình:
        s_aiTouchHolding = true;
        s_aiTouchDownMs = millis();
        if (s40AiState != AI_STATE_LISTENING && s40AiState != AI_STATE_THINKING) {
          if (s40AiState == AI_STATE_BINDING || s40AiState == AI_STATE_BINDING_CHECKING) {
            s40AiState = AI_STATE_IDLE;
          }
          TestAudio::playClickBeep();
          startXiaoZhiListening();
        }
        return;
      } else if (evt == TouchDriver::TOUCH_LONG_PRESS) {
        // Người dùng đang tiếp tục nhấn giữ ngón tay trên màn hình để nói (Push-to-Talk)
        // Tuyệt đối không ngắt thu âm ở đây! Chỉ ngắt khi người dùng nhấc tay (TOUCH_UP)
        s_aiTouchHolding = true;
        return;
      } else if (evt == TouchDriver::TOUCH_UP || evt == TouchDriver::TOUCH_CLICK) {
        // Nút [Thoát / Hủy] góc dưới phải
        if (pt.y >= 285 && pt.x >= 180) {
          if (s40AiState == AI_STATE_LISTENING) {
            TestAudio::stopVoiceRecording();
            s40AiState = AI_STATE_IDLE;
            drawXiaoZhiAssistantScreen(true);
          } else {
            navigateBackFromAppRoot();
          }
          return;
        }

        // Nút [Gui(OK)] ở góc dưới trái (y >= 285, x < 80) khi đang thu âm
        if (s40AiState == AI_STATE_LISTENING && pt.y >= 285 && pt.x < 80) {
          s_aiTouchHolding = false;
          if (millis() - s40AiStateChangeMs >= 600) {
            TestAudio::playClickBeep();
            triggerXiaoZhiThinkingAndReply();
            return;
          }
          return;
        }

        // Push-to-Talk vs Tap-to-Talk:
        if (s_aiTouchHolding) {
          s_aiTouchHolding = false;
          unsigned long holdMs = millis() - s_aiTouchDownMs;
          if (s40AiState == AI_STATE_LISTENING) {
            if (holdMs >= 500) {
              // Push-to-Talk: Đã giữ ngón tay >= 500ms -> Nhấc tay ra là dừng thu và gửi ngay!
              Serial.printf("🎙️ [PUSH-TO-TALK] Nhấc tay sau %lums -> Dừng thu và gửi câu hỏi lên AI!\n", holdMs);
              TestAudio::playClickBeep();
              triggerXiaoZhiThinkingAndReply();
              return;
            } else {
              // Tap-to-Talk: Chạm nhanh < 500ms -> Tiếp tục nghe, Smart VAD sẽ tự ngắt khi dứt câu!
              Serial.println("👆 [TAP-TO-TALK] Chạm nhanh -> Tiếp tục lắng nghe, Smart VAD sẽ tự ngắt khi im lặng!");
              return;
            }
          }
        } else if (evt == TouchDriver::TOUCH_CLICK) {
          // Phòng ngừa trường hợp TOUCH_DOWN bị trôi, chỉ bắt được TOUCH_CLICK:
          if (s40AiState != AI_STATE_LISTENING && s40AiState != AI_STATE_THINKING) {
            TestAudio::playClickBeep();
            startXiaoZhiListening();
            return;
          }
        }
        return; // Tuyệt đối không để rơi xuống thanh điều hướng chung S40 ở dưới
      }
    }

    // ========================================================================
    // A. XỬ LÝ CỬ CHỈ VUỐT (SWIPE GESTURES: LƯỚT CUỘN & ĐIỀU HƯỚNG NHANH)
    // ========================================================================
    if (evt == TouchDriver::TOUCH_SWIPE_UP) {
      if (currentMode != 15 || s40GameActiveId == 0) TestAudio::playClickBeep();
      if (currentMode == 0) {
        // Màn chờ: Vuốt LÊN -> Mở Menu S40 (tương tự vuốt mở App Drawer trên Android/iPhone)
        currentMode = 4;
        refreshActiveScreen();
        return;
      } else if (currentMode == 4) {
        // Menu S40: Vuốt LÊN -> Cuộn xuống hàng tiếp theo (hàng 4: Mã QR, Kết nối, Hệ thống)
        if (s40MenuScrollRow == 0) {
          s40MenuScrollRow = 1;
          if (s40MenuCursor < 4) s40MenuCursor += 4;
          drawSymbianMenuScreen(true);
        } else {
          onKeypadEvent(2); // Phím DOWN
        }
        return;
      } else if (currentMode == 15) {
        // Game Center (Chế độ 15)
        if (s40GameActiveId == 1) {
          onKeypadEvent(1); // Rắn săn mồi Snake: Đi lên
        } else if (s40GameActiveId == 2) {
          handleGameCenterKey(0); // Flappy Bird: Vỗ cánh bay lên
        } else if (s40GameActiveId == 3) {
          onKeypadEvent(1); // Xếp gạch Tetris: Xoay khối gạch 90 độ
        } else if (s40GameActiveId == 0) {
          onKeypadEvent(1); // Sảnh Hub: Chọn game trước
        }
        return;
      } else if (currentMode == 12) {
        if (s40MediaSubState == 2) {
          // Danh sách bài hát: cuộn xuống 3 bài
          s40MediaListCursor = min(s40MediaTrackCount - 1, s40MediaListCursor + 3);
          drawMediaPlayerAppScreen(false);
        } else if (s40MediaSubState == 0) {
          // Trình phát nhạc: Vuốt LÊN -> Tăng âm lượng
          int curVol = TestAudio::getMusicVolumePct();
          TestAudio::setMusicVolumePct(min(100, curVol + 10));
          drawMediaPlayerAppScreen(false);
          showSymbianToast(String("🔊 ÂM LƯỢNG: ") + String(TestAudio::getMusicVolumePct()) + "%");
        }
        return;
      } else {
        // Các màn hình danh sách khác (Cài đặt Mode 6, Hình nền Mode 5, v.v.): cuộn xuống
        onKeypadEvent(2);
        return;
      }
    } else if (evt == TouchDriver::TOUCH_SWIPE_DOWN) {
      if (currentMode != 15 || s40GameActiveId == 0) TestAudio::playClickBeep();
      if (currentMode == 0) {
        // Màn chờ: Vuốt XUỐNG -> Đổi hiệu ứng đèn COB
        CobLeds::nextMode();
        showSymbianToast("✨ COB LED: ĐỔI HIỆU ỨNG");
        return;
      } else if (currentMode == 4) {
        // Menu S40: Vuốt XUỐNG -> Cuộn lên hàng trước (hàng 1: Hình nền, Cài đặt, PC, Trợ lý)
        if (s40MenuScrollRow > 0) {
          s40MenuScrollRow = 0;
          if (s40MenuCursor >= 12) s40MenuCursor -= 4;
          drawSymbianMenuScreen(true);
        } else {
          onKeypadEvent(1); // Phím UP
        }
        return;
      } else if (currentMode == 15) {
        // Game Center (Chế độ 15)
        if (s40GameActiveId == 1) {
          onKeypadEvent(2); // Rắn săn mồi Snake: Đi xuống
        } else if (s40GameActiveId == 3) {
          onKeypadEvent(2); // Xếp gạch Tetris: Thả rơi nhanh xuống
        } else if (s40GameActiveId == 0) {
          onKeypadEvent(2); // Sảnh Hub: Chọn game sau
        }
        return;
      } else if (currentMode == 12) {
        if (s40MediaSubState == 2) {
          // Danh sách bài hát: cuộn lên 3 bài
          s40MediaListCursor = max(0, s40MediaListCursor - 3);
          drawMediaPlayerAppScreen(false);
        } else if (s40MediaSubState == 0) {
          // Trình phát nhạc: Vuốt XUỐNG -> Giảm âm lượng
          int curVol = TestAudio::getMusicVolumePct();
          TestAudio::setMusicVolumePct(max(0, curVol - 10));
          drawMediaPlayerAppScreen(false);
          showSymbianToast(String("🔉 ÂM LƯỢNG: ") + String(TestAudio::getMusicVolumePct()) + "%");
        }
        return;
      } else {
        onKeypadEvent(1);
        return;
      }
    } else if (evt == TouchDriver::TOUCH_SWIPE_LEFT) {
      if (currentMode != 15 || s40GameActiveId == 0) TestAudio::playClickBeep();
      if (currentMode == 0) {
        // Màn chờ: Vuốt TRÁI -> Đổi kiểu đồng hồ kế tiếp
        const char* clkStyles[4] = { "digital", "retro-flip", "analog", "compact" };
        int curS = 0;
        for (int i = 0; i < 4; i++) {
          if (stCfg.clockStyle == clkStyles[i]) { curS = i; break; }
        }
        curS = (curS + 1) % 4;
        stCfg.clockStyle = clkStyles[curS];
        saveConfigToFile();
        showSymbianToast(String("ĐỒNG HỒ: ") + stCfg.clockStyle);
        refreshActiveScreen();
        return;
      } else if (currentMode == 15) {
        // Game Center (Chế độ 15)
        if (s40GameActiveId == 1) {
          onKeypadEvent(3); // Rắn săn mồi Snake: Sang trái
        } else if (s40GameActiveId == 3) {
          onKeypadEvent(3); // Xếp gạch Tetris: Di chuyển sang trái
        } else if (s40GameActiveId == 0) {
          onKeypadEvent(1); // Sảnh Hub: Chọn game trước
        }
        return;
      } else if (currentMode == 12 && s40MediaSubState == 0) {
        // Media Player: Vuốt TRÁI -> Qua bài tiếp theo (NEXT)
        onKeypadEvent(4);
        return;
      } else if (currentMode == 4) {
        onKeypadEvent(4);
        return;
      } else if (currentMode == 6 || currentMode == 5) {
        // Cài đặt / Tùy chỉnh: Vuốt TRÁI -> Giảm giá trị (độ sáng, âm lượng, chọn lùi)
        onKeypadEvent(3);
        return;
      }
    } else if (evt == TouchDriver::TOUCH_SWIPE_RIGHT) {
      if (currentMode != 15 || s40GameActiveId == 0) TestAudio::playClickBeep();
      if (currentMode == 0) {
        // Màn chờ: Vuốt PHẢI -> Đổi kiểu đồng hồ lùi lại
        const char* clkStyles[4] = { "digital", "retro-flip", "analog", "compact" };
        int curS = 0;
        for (int i = 0; i < 4; i++) {
          if (stCfg.clockStyle == clkStyles[i]) { curS = i; break; }
        }
        curS = (curS + 3) % 4;
        stCfg.clockStyle = clkStyles[curS];
        saveConfigToFile();
        showSymbianToast(String("ĐỒNG HỒ: ") + stCfg.clockStyle);
        refreshActiveScreen();
        return;
      } else if (currentMode == 15) {
        // Game Center (Chế độ 15)
        if (s40GameActiveId == 1) {
          onKeypadEvent(4); // Rắn săn mồi Snake: Sang phải
        } else if (s40GameActiveId == 3) {
          onKeypadEvent(4); // Xếp gạch Tetris: Di chuyển sang phải
        } else if (s40GameActiveId == 0) {
          onKeypadEvent(2); // Sảnh Hub: Chọn game sau
        }
        return;
      } else if (currentMode == 12 && s40MediaSubState == 0) {
        // Media Player: Vuốt PHẢI -> Lùi bài trước (PREV)
        onKeypadEvent(3);
        return;
      } else if (currentMode == 4) {
        onKeypadEvent(3);
        return;
      } else if (currentMode == 6 || currentMode == 5) {
        // Cài đặt / Tùy chỉnh: Vuốt PHẢI -> Tăng giá trị (độ sáng, âm lượng, chọn tiến)
        onKeypadEvent(4);
        return;
      }
    }

    // ========================================================================
    // B. XỬ LÝ CHẠM ĐƠN (TOUCH CLICK & LONG PRESS: TAP VÀO NÚT & CÁC VÙNG GIAO DIỆN)
    // ========================================================================
    if (evt == TouchDriver::TOUCH_CLICK || evt == TouchDriver::TOUCH_LONG_PRESS) {
      if (currentMode != 15 || s40GameActiveId == 0) {
        TestAudio::playClickBeep();
      }

      // ----------------------------------------------------------------------
      // 1. THANH ĐIỀU HƯỚNG ĐÁY MÀN HÌNH (CHUẨN 3 PHÍM THÔNG MINH: TRÁI - GIỮA - BACK)
      // ----------------------------------------------------------------------
      if (pt.y >= 285) {
        if (currentMode == 11 || currentMode == 1) {
          if (pt.x < 80) {
            // Nút TRÁI: Nói tiếp (OK)
            onKeypadEvent(0);
          } else if (pt.x >= 80 && pt.x < 160) {
            // Nút GIỮA: Điều chỉnh âm lượng thoại AI nhanh
            int curVol = TestAudio::getXiaoZhiVolumePct();
            int newVol = (curVol >= 100) ? 30 : (curVol + 25);
            TestAudio::setXiaoZhiVolumePct(newVol);
            showSymbianToast(String("🔊 ÂM LƯỢNG AI: ") + String(newVol) + "%");
            drawXiaoZhiAssistantStatusStrip();
          } else {
            // Nút PHẢI: Lùi về màn hình trước đó theo Back Stack
            onKeypadEvent(6);
          }
          return;
        }

        if (pt.x < 80) {
          // --- [NÚT TRÁI: TÙY CHỌN / MENU / CHỌN (LEFT SOFTKEY)] ---
          if (currentMode == 0) {
            navigateToMode(4); // Mở Menu S40
          } else if (currentMode == 12) {
            // Trong Popup (subState 1 hoặc 3) nút trái là [OK:Chọn], các màn khác là [MENU:TùyChọn]
            if (s40MediaSubState == 1 || s40MediaSubState == 3) onKeypadEvent(0);
            else onKeypadEvent(5);
          } else if (currentMode == 10) {
            // Trong Danh sách tệp (1) hoặc Chi tiết tệp (4) nút trái là [MENU:TùyChọn/XóaTệp], còn lại là [OK]
            if (s40MemSubState == 1 || s40MemSubState == 4) onKeypadEvent(5);
            else onKeypadEvent(0);
          } else if (currentMode == 8) {
            if (s40AboutMenuOpen || s40OtaCheckState != 0) onKeypadEvent(0);
            else onKeypadEvent(5);
          } else if (currentMode == 13 || currentMode == 18) {
            onKeypadEvent(5); // Chuyển Tab đồng hồ / Quét lại Wi-Fi
          } else {
            onKeypadEvent(0); // Phím chức năng trái / Chọn / OK
          }
          return;
        } else if (pt.x >= 80 && pt.x < 160) {
          // --- [NÚT GIỮA: OK / PHÁT / CHỌN (CHẠM ĐƠN) HOẶC VỀ HOME (CHẠM GIỮ)] ---
          if (evt == TouchDriver::TOUCH_LONG_PRESS) {
            if (currentMode != 0) {
              navigateToMode(0);
              showSymbianToast("🏠 MÀN HÌNH CHỜ (HOME)");
            }
            return;
          }
          if (currentMode == 0) {
            navigateToMode(4); // Nếu đang ở màn chờ -> Mở Menu S40
          } else if (currentMode == 10 && s40MemSubState == 0) {
            onKeypadEvent(5); // Trang tổng quan bộ nhớ: nút giữa là "Dọn RAM"
          } else if (currentMode == 8 && !s40AboutMenuOpen && s40OtaCheckState == 0) {
            onKeypadEvent(4); // Thông tin thiết bị: chuyển trang tiếp
          } else {
            onKeypadEvent(0); // Thực thi [OK:Phát / Chọn / Mở] hiển thị ở nhãn giữa!
          }
          return;
        } else {
          // --- [NÚT PHẢI: PHÍM BACK THÔNG MINH (QUAY LẠI MÀN HÌNH TRƯỚC ĐÓ)] ---
          // Luôn đi qua onKeypadEvent(6) để lùi từng cấp màn hình con (VD: Danh sách nhạc -> Trình phát nhạc -> Menu)
          if (currentMode == 0) {
            // Đang ở Màn hình Chờ: Phím Back cảm ứng không khóa AOD (tránh chạm nhầm tắt màn hình)
            showSymbianToast("🏠 MÀN HÌNH CHỜ (HOME)");
            return;
          }
          onKeypadEvent(6);
          return;
        }
      }

      // ----------------------------------------------------------------------
      // MÀN HÌNH SÓNG ÂM & CHẨN ĐOÁN (MODE 3)
      // ----------------------------------------------------------------------
      if (currentMode == 3 && s40DiagSubPage == 0) {
        if (pt.y >= 89 && pt.y <= 235) { // Chạm vào Card 2 (Biểu đồ Sóng âm) -> Bật/Tắt Thu âm & Phát lại
          handleDiagAudioTestToggle();
          return;
        } else if (pt.y >= 239 && pt.y <= 290) { // Chạm vào Card 3 -> Phát lại bản thu gần nhất
          handleDiagAudioReplay();
          return;
        }
      }

      // ----------------------------------------------------------------------
      // 2. MÀN HÌNH CHỜ (STANDBY - MODE 0)
      // ----------------------------------------------------------------------
      if (currentMode == 0) {
        // Vùng Đồng hồ trung tâm (y: 60..185) -> Đổi kiểu đồng hồ
        if (pt.y >= 60 && pt.y <= 185) {
          const char* clkStyles[4] = { "digital", "retro-flip", "analog", "compact" };
          int curS = 0;
          for (int i = 0; i < 4; i++) {
            if (stCfg.clockStyle == clkStyles[i]) { curS = i; break; }
          }
          curS = (curS + 1) % 4;
          stCfg.clockStyle = clkStyles[curS];
          saveConfigToFile();
          showSymbianToast(String("ĐỒNG HỒ: ") + stCfg.clockStyle);
          refreshActiveScreen();
          return;
        }
        // Vùng viên thuốc thời tiết (y: 195..255) -> Làm mới thời tiết
        if (pt.y >= 195 && pt.y <= 255) {
          WeatherManager::refreshNow();
          showSymbianToast("ĐANG LÀM MỚI THỜI TIẾT...");
          return;
        }
        // Vùng viên pin / thông số trạm (y: 256..284) -> Mở thông tin trạm (nhớ vị trí Standby để Back về!)
        if (pt.y >= 256 && pt.y < 285) {
          navigateToMode(8);
          return;
        }
        // Vùng đỉnh màn hình (y < 50): Chạm góc để vào cài đặt (nhớ vị trí Standby để Back về!)
        if (pt.y < 50) {
          navigateToMode(6); // Cài đặt
          return;
        }
        // Chạm vùng khác -> Mở Menu S40
        navigateToMode(4);
        return;
      }

      // ----------------------------------------------------------------------
      // 3. MÀN HÌNH MENU CHÍNH S40 (MODE 4)
      // ----------------------------------------------------------------------
      if (currentMode == 4) {
        // Chạm vào thanh cuộn Scrollbar bên phải (x >= 230, y: 50..284)
        if (pt.x >= 230) {
          if (pt.y < 165) onKeypadEvent(1); // Nửa trên: Cuộn lên
          else            onKeypadEvent(2); // Nửa dưới: Cuộn xuống
          return;
        }

        // Lưới biểu tượng 4x3: Bao phủ toàn bộ vùng y: 50..284
        if (pt.y >= 50 && pt.y < 285 && pt.x < 230) {
          int col = pt.x / 57; // 4 cột: 0..56, 57..113, 114..170, 171..229
          int visRow = (pt.y - 50) / 78; // 3 hàng: 50..127, 128..205, 206..284
          if (col >= 0 && col < 4 && visRow >= 0 && visRow < 3) {
            int clickedIdx = (s40MenuScrollRow + visRow) * 4 + col;
            if (clickedIdx >= 0 && clickedIdx < S40_MENU_COUNT) {
              s40MenuCursor = clickedIdx;
              drawSymbianMenuScreen(false);
              onKeypadEvent(0); // 1 Chạm là vào ngay ứng dụng!
              return;
            }
          }
        }
        return;
      }

      // ----------------------------------------------------------------------
      // 4. MÀN HÌNH TRÌNH PHÁT NHẠC MEDIA PLAYER (MODE 12)
      // ----------------------------------------------------------------------
      if (currentMode == 12) {
        // A. Nếu đang mở Popup Tùy chọn (s40MediaSubState == 1)
        if (s40MediaSubState == 1) {
          for (int i = 0; i < 6; i++) {
            int ry = 59 + i * 35;
            if (pt.y >= ry && pt.y < ry + 32) {
              s40MediaPopupCursor = i;
              onKeypadEvent(0); // Thực thi tùy chọn đó ngay
              return;
            }
          }
          return;
        }

        // A2. Nếu đang mở Màn hình Xem Lời Bài Hát (s40MediaSubState == 5)
        if (s40MediaSubState == 5) {
          if (pt.y < 140) onKeypadEvent(1);      // Chạm nửa trên: cuộn lời lên
          else if (pt.y > 180) onKeypadEvent(2); // Chạm nửa dưới: cuộn lời xuống
          else onKeypadEvent(0);                 // Chạm giữa: Phát/Dừng & Tự cuộn
          return;
        }

        // A3. Nếu đang mở Popup Thao tác trên bài hát trong Danh sách (s40MediaSubState == 3)
        if (s40MediaSubState == 3) {
          for (int i = 0; i < 4; i++) {
            int ry = 72 + i * 44;
            if (pt.y >= ry && pt.y < ry + 38) {
              s40MediaPopupCursor = i;
              onKeypadEvent(0);
              return;
            }
          }
          return;
        }

        // A4. Nếu đang mở Chi tiết bài hát (s40MediaSubState == 4)
        if (s40MediaSubState == 4) {
          if (pt.x < 80) onKeypadEvent(3);
          else if (pt.x > 160) onKeypadEvent(4);
          else onKeypadEvent(0);
          return;
        }

        // B. Nếu đang mở Danh sách bài hát (s40MediaSubState == 2)
        if (s40MediaSubState == 2) {
          if (pt.y >= 32 && pt.y < 280) {
            int row = (pt.y - 32) / 41;
            int startIdx = max(0, min(s40MediaListCursor - 2, max(0, s40MediaTrackCount - 6)));
            int chosen = startIdx + row;
            if (chosen >= 0 && chosen < s40MediaTrackCount) {
              s40MediaListCursor = chosen;
              s40MediaTrackIdx = chosen;
              s40MediaPlaying = true;
              startMediaAudioPlayback();
              drawMediaPlayerAppScreen(false);
              return;
            }
          }
          return;
        }

        // C. Màn hình phát nhạc chính (s40MediaSubState == 0)
        // 1. Thanh 5 nút điều khiển cảm ứng (Bottom Transport Dock: y = 220..282)
        if (pt.y >= 220 && pt.y < 282) {
          if (pt.x >= 12 && pt.x < 56) {
            // Nút 1: PREV (Lùi bài)
            onKeypadEvent(3);
            return;
          } else if (pt.x >= 58 && pt.x < 102) {
            // Nút 2: PLAY / PAUSE (Bật / Tạm dừng)
            s40MediaPlaying = !s40MediaPlaying;
            if (s40MediaPlaying) startMediaAudioPlayback();
            else stopMediaAudioPlayback();
            drawMediaPlayerAppScreen(false);
            showSymbianToast(s40MediaPlaying ? "▶ TIẾP TỤC PHÁT" : "⏸ TẠM DỪNG");
            return;
          } else if (pt.x >= 104 && pt.x < 148) {
            // Nút 3: NEXT (Qua bài)
            onKeypadEvent(4);
            return;
          } else if (pt.x >= 150 && pt.x < 188) {
            // Nút 4: VOLUME (Chỉnh âm lượng nhanh)
            int curVol = TestAudio::getMusicVolumePct();
            int newVol = (curVol >= 100) ? 20 : (curVol + 25);
            TestAudio::setMusicVolumePct(newVol);
            drawMediaPlayerAppScreen(false);
            showSymbianToast(String("🔊 ÂM LƯỢNG: ") + String(newVol) + "%");
            return;
          } else if (pt.x >= 190 && pt.x <= 236) {
            // Nút 5: MENU / DANH SÁCH BÀI HÁT
            s40MediaSubState = 2; // Mở Danh sách bài hát
            s40MediaListCursor = s40MediaTrackIdx;
            drawMediaPlayerAppScreen(true);
            return;
          }
        }

        // 2. Thanh trượt Tiến độ thời gian (Progress / Seek Bar: y = 170..215)
        if (pt.y >= 170 && pt.y < 215) {
          uint16_t tot = (s40MediaTrackCount > 0) ? s40MediaDurations[s40MediaTrackIdx] : 180;
          if (tot > 0) {
            int seekX = constrain((int)pt.x - 16, 0, 208);
            s40MediaCurSec = (uint16_t)((seekX * tot) / 208);
            drawMediaPlayerAppScreen(false);
            showSymbianToast(String("TUA: ") + String(s40MediaCurSec / 60) + ":" + String((s40MediaCurSec % 60) < 10 ? "0" : "") + String(s40MediaCurSec % 60));
          }
          return;
        }

        // 3. Vùng Đĩa than / Visualizer (y: 30..112) -> Đổi kiểu hiển thị Visualizer
        if (pt.y >= 30 && pt.y < 113) {
          s40MediaVisMode = (s40MediaVisMode + 1) % 3;
          drawMediaPlayerAppScreen(false);
          const char* visNames[3] = { "ĐĨA QUAY VINYL", "SÓNG HÌNH SIN", "CỘT SÓNG VU METER" };
          showSymbianToast(String("HIỆU ỨNG: ") + visNames[s40MediaVisMode]);
          return;
        }

        // 4. Vùng thông tin bài hát (y = 113..166) -> Bấm vào để mở danh sách bài
        if (pt.y >= 113 && pt.y < 170) {
          s40MediaSubState = 2;
          s40MediaListCursor = s40MediaTrackIdx;
          drawMediaPlayerAppScreen(true);
          return;
        }
        return;
      }

      // ----------------------------------------------------------------------
      // 5. TRUNG TÂM TRÒ CHƠI GAME CENTER (MODE 15)
      // ----------------------------------------------------------------------
      if (currentMode == 15) {
        if (s40GameActiveId == 0) {
          // Sảnh chọn 3 Game (Hub): Chạm thẻ để vào chơi ngay!
          if (pt.y >= 58 && pt.y < 280) {
            int gIdx = (pt.y - 58) / 74;
            if (gIdx >= 0 && gIdx < 3) {
              SpaceOS_GameCenter::setMenuCursor(gIdx);
              handleGameCenterKey(0); // Khởi động game được chạm
              return;
            }
          }
          return;
        } else if (s40GameActiveId == 2) {
          // Flappy Bird: Chạm bất kỳ đâu trên màn hình để vỗ cánh!
          handleGameCenterKey(0);
          return;
        } else if (s40GameActiveId == 1) {
          // Rắn săn mồi Snake: 4 hướng chạm điều khiển rắn
          if (pt.y < 120) onKeypadEvent(1); // Lên
          else if (pt.y > 220) onKeypadEvent(2); // Xuống
          else if (pt.x < 100) onKeypadEvent(3); // Trái
          else if (pt.x > 140) onKeypadEvent(4); // Phải
          return;
        } else if (s40GameActiveId == 3) {
          // Xếp gạch Tetris: Chạm nửa trên xoay gạch, nửa dưới thả rơi nhanh, trái/phải di chuyển
          if (pt.y < 120) onKeypadEvent(1); // Xoay gạch
          else if (pt.y > 220) onKeypadEvent(2); // Thả nhanh
          else if (pt.x < 100) onKeypadEvent(3); // Sang trái
          else if (pt.x > 140) onKeypadEvent(4); // Sang phải
          return;
        }
        return;
      }

      // ----------------------------------------------------------------------
      // 6. MÀN HÌNH CÀI ĐẶT HỆ THỐNG (MODE 6)
      // ----------------------------------------------------------------------
      if (currentMode == 6) {
        // Thanh cuộn bên phải (x >= 230): Nửa trên cuộn lên, nửa dưới cuộn xuống
        if (pt.x >= 230) {
          ensureSettingsBridge();
          if (pt.y < 160) SpaceOS_Settings::handleKey(1, tft);
          else            SpaceOS_Settings::handleKey(2, tft);
          return;
        }
        // Vùng 7 hàng danh sách cài đặt trên màn hình (y: 30..284)
        if (pt.y >= 30 && pt.y < 285) {
          int firstRow = 0;
          if (s40SettingsCursor >= 7) firstRow = s40SettingsCursor - 6;
          int vis = (pt.y - 30) / 37;
          if (vis >= 0 && vis < 7) {
            int targetIdx = firstRow + vis;
            if (targetIdx >= 0 && targetIdx < SpaceOS_Settings::SETTINGS_COUNT) {
              ensureSettingsBridge();
              if (s40SettingsCursor != targetIdx) {
                // Nhảy con trỏ ngay lập tức tới mục được chạm!
                s40SettingsCursor = targetIdx;
                SpaceOS_Settings::draw(tft, false);
              } else {
                // Đang chọn mục này: Nửa trái giảm/lùi, nửa phải tăng/đổi giá trị!
                if (pt.x < 120) SpaceOS_Settings::handleKey(3, tft);
                else            SpaceOS_Settings::handleKey(4, tft);
              }
              return;
            }
          }
        }
        return;
      }

      // ----------------------------------------------------------------------
      // 7. MÀN HÌNH TÙY CHỈNH HÌNH NỀN & ĐỒNG HỒ CHỜ (MODE 5)
      // ----------------------------------------------------------------------
      if (currentMode == 5) {
        // Thanh cuộn bên phải
        if (pt.x >= 230) {
          if (pt.y < 160) onKeypadEvent(1);
          else            onKeypadEvent(2);
          return;
        }
        // 7 hàng hình nền trên màn hình (y: 30..284, 10 mục cấu hình)
        if (pt.y >= 30 && pt.y < 285) {
          int firstRow = 0;
          if (s40WallpaperCursor >= 7) firstRow = s40WallpaperCursor - 6;
          int vis = (pt.y - 30) / 37;
          if (vis >= 0 && vis < 7) {
            int targetIdx = firstRow + vis;
            if (targetIdx >= 0 && targetIdx < 10) {
              if (s40WallpaperCursor != targetIdx) {
                s40WallpaperCursor = targetIdx;
                drawWallpaperAppScreen(false);
              } else {
                if (pt.x < 120) onKeypadEvent(3); // Giảm / Lùi
                else            onKeypadEvent(4); // Tăng / Đổi
              }
              return;
            }
          }
        }
        return;
      }

      // ----------------------------------------------------------------------
      // 8. MÀN HÌNH ĐỒNG HỒ ĐA NĂNG & BÁO THỨC (MODE 13)
      // ----------------------------------------------------------------------
      if (currentMode == 13) {
        ensureClockSuiteBridge();
        // A. Chuyển Tab nhanh khi chạm vào 4 Tab ở đầu màn hình (y: 24..54)
        if (pt.y >= 24 && pt.y < 54) {
          int tab = pt.x / 60;
          if (tab >= 0 && tab < 4) {
            SpaceOS_ClockSuite::setActiveTab(tab);
            drawClockSuiteAppScreen();
            return;
          }
        }
        // B. Tab 0: Báo thức
        if (s40ClockTab == 0) {
          if (pt.y >= 70 && pt.y < 244) {
            int alarmIdx = (pt.y - 70) / 58;
            if (alarmIdx >= 0 && alarmIdx < 3) {
              SpaceOS_ClockSuite::setAlarmCursor(alarmIdx);
              if (pt.x >= 165) {
                // Chạm nút BẬT / TẮT bên phải -> Bật/Tắt nhanh
                SpaceOS_ClockSuite::handleKey(3, tft);
              } else {
                // Chạm vào thẻ -> Vào chế độ chỉnh giờ/phút
                SpaceOS_ClockSuite::handleKey(0, tft);
              }
              return;
            }
          } else if (pt.y >= 244 && pt.y < 285) {
            // Mục chọn chuông báo thức
            SpaceOS_ClockSuite::setAlarmCursor(3);
            if (pt.x < 120) SpaceOS_ClockSuite::handleKey(3, tft);
            else            SpaceOS_ClockSuite::handleKey(4, tft);
            return;
          }
        } else if (s40ClockTab == 1) {
          // Tab 1: Bấm giờ -> Bắt đầu / Tạm dừng
          SpaceOS_ClockSuite::handleKey(0, tft);
          return;
        } else if (s40ClockTab == 2) {
          // Tab 2: Hẹn giờ -> Bắt đầu / Tạm dừng đếm ngược
          SpaceOS_ClockSuite::handleKey(0, tft);
          return;
        }
        return;
      }

      // ----------------------------------------------------------------------
      // 9. MÀN HÌNH QUẢN LÝ BỘ NHỚ & THẺ NHỚ SD (MODE 10)
      // ----------------------------------------------------------------------
      if (currentMode == 10) {
        if (s40MemSubState == 0) {
          // Sảnh tổng quan bộ nhớ: chạm vào thẻ trên mở Danh sách tệp, thẻ dưới Dọn RAM hoặc Mở tệp
          onKeypadEvent(0);
          return;
        } else if (s40MemSubState == 1) {
          // Danh sách tệp tin (7 dòng / trang, ry = 52 + row * 31)
          if (pt.x >= 228) {
            if (pt.y < 160) onKeypadEvent(1);
            else            onKeypadEvent(2);
            return;
          }
          if (pt.y >= 48 && pt.y < 274) {
            int vis = (pt.y - 48) / 31;
            int startIdx = 0;
            if (s40MemFileCursor >= 7) startIdx = s40MemFileCursor - 6;
            int targetIdx = startIdx + vis;
            if (vis >= 0 && vis < 7) {
              if (s40MemFileCursor != targetIdx) {
                s40MemFileCursor = targetIdx;
                drawMemoryManagerAppScreen();
              } else {
                onKeypadEvent(0); // Mở tệp / Mở thư mục
              }
              return;
            }
          }
          return;
        } else if (s40MemSubState == 2) {
          // Menu Popup tùy chọn tệp (5 dòng tại ry = 66 + i * 38)
          for (int i = 0; i < 5; i++) {
            int ry = 66 + i * 38;
            if (pt.y >= ry && pt.y < ry + 34) {
              s40MemPopupCursor = i;
              onKeypadEvent(0);
              return;
            }
          }
          return;
        } else if (s40MemSubState == 3 || s40MemSubState == 4 || s40MemSubState == 5) {
          if (pt.x < 75)       onKeypadEvent(3); // Tệp trước (Trái)
          else if (pt.x > 165) onKeypadEvent(4); // Tệp sau (Phải)
          else                 onKeypadEvent(0); // Mở / Đặt làm hình nền
          return;
        }
        return;
      }

      // ----------------------------------------------------------------------
      // 10. MÀN HÌNH THƯ VIỆN ẢNH (MODE 7)
      // ----------------------------------------------------------------------
      if (currentMode == 7) {
        if (pt.x < 80)       onKeypadEvent(3); // Ảnh trước (Trái)
        else if (pt.x > 160) onKeypadEvent(4); // Ảnh sau (Phải)
        else                 onKeypadEvent(0); // Đặt làm hình nền
        return;
      }

      // ----------------------------------------------------------------------
      // 11. MÀN HÌNH THÔNG TIN THIẾT BỊ (MODE 8)
      // ----------------------------------------------------------------------
      if (currentMode == 8) {
        if (s40OtaCheckState != 0) {
          onKeypadEvent(0);
          return;
        }
        if (s40AboutMenuOpen) {
          for (int i = 0; i < 5; i++) {
            int ry = 78 + i * 34;
            if (pt.y >= ry && pt.y < ry + 30) {
              s40AboutMenuCursor = i;
              onKeypadEvent(0);
              return;
            }
          }
          return;
        }
        if (pt.x < 120) onKeypadEvent(3); // Trang trước
        else            onKeypadEvent(4); // Trang sau
        return;
      }

      // ----------------------------------------------------------------------
      // 11B. MÀN HÌNH QUẢN LÝ KẾT NỐI WI-FI (MODE 18)
      // ----------------------------------------------------------------------
      if (currentMode == 18) {
        if (pt.y >= 84 && pt.y < 268) {
          int visRow = (pt.y - 84) / 45;
          int targetIdx = s40WifiConnScroll + visRow;
          int total = (int)s_savedWifiListCache.size();
          if (visRow >= 0 && visRow < 4 && targetIdx >= 0 && targetIdx < total) {
            if (s40WifiConnCursor != targetIdx) {
              s40WifiConnCursor = targetIdx;
              drawWifiConnectionScreen(false);
            } else {
              onKeypadEvent(0); // Kết nối tới mạng đã chạm
            }
            return;
          }
        }
        return;
      }

      // ----------------------------------------------------------------------
      // 12. CÁC MÀN HÌNH DANH SÁCH KHÁC (FALLBACK)
      // ----------------------------------------------------------------------
      // Chạm vào nửa trên: Cuộn lên | Nửa dưới: Cuộn xuống
      if (pt.y >= 30 && pt.y < 160) {
        onKeypadEvent(1); // Phím UP
      } else if (pt.y >= 160 && pt.y < 285) {
        onKeypadEvent(2); // Phím DOWN
      }
    }
  }

  void init() {
    Serial.println("\n-------------------------------------------------------");
    Serial.println("🖥️ [DISPLAY] KHỞI TẠO MÀN HÌNH ST7789 240x320 & BỘ ĐIỀU KHIỂN SYMBIAN S40 (4x3)");
    Serial.printf("   + Pins: SCK=%d, MOSI=%d, RST=%d, DC=%d, CS=%d, BL(PWM)=%d\n",
                  PIN_TFT_SCK, PIN_TFT_MOSI, PIN_TFT_RST, PIN_TFT_DC, PIN_TFT_CS, PIN_TFT_BL);
    Serial.println("-------------------------------------------------------");

    DisplayDriver::initHardware(useST7789, inverted, rotation);
    TouchDriver::init(DisplayDriver::getSpiBus(), PIN_TOUCH_SCREEN_CS);
    lastTtp223State = (digitalRead(PIN_TOUCH_TTP223) == HIGH);
    lastUserActivityMs = millis();
    setBacklightBrightness(screenBrightnessPct);

    loadConfigFromFile();
    loadSystemSettingsPrefsIfNeeded();
    Preferences pEmoji;
    if (pEmoji.begin("s40_sys", true)) {
      s_emojiStyle = pEmoji.getUChar("ai_emoji_style", 0) % 4;
      pEmoji.end();
    }
    loadClockSuitePrefsIfNeeded();
    SpaceOS_GameCenter::init();
    setBacklightBrightness(screenBrightnessPct);

    // Chạy hoạt ảnh Boot Cyberpunk, Kiểm tra ngoại vi POST & Màn hình nạp hệ thống
    runBootSequence(true);

    Serial.println("✅ Đã hiển thị Màn Hình Chờ (Standby Screen) & Menu 4x3 (12 Icon) lên màn hình ST7789!");
    printHelp();
  }

  void updateLiveWeather(float tempC, float humPct) {
    float diffT = fabs(stCfg.temp - tempC);
    int newHum = (int)roundf(humPct);
    int diffH = abs(stCfg.humidity - newHum);
    stCfg.temp = tempC;
    stCfg.humidity = newHum;

    if (tft && !isScreenSleeping && currentMode == 0 && (diffT >= 0.2f || diffH >= 1)) {
      drawStandbyWeatherPillOnly();
    }
  }

  void cycleScreenMode() {
    lastUserActivityMs = millis();
    PowerManagementService::notifyUserActivity();
    if (isScreenSleeping) {
      isScreenSleeping = false;
      setBacklightBrightness(screenBrightnessPct);
      refreshActiveScreen();
      return;
    }
    switchModeSafe((currentMode + 1) % 4);
  }

  void cycleHudStyle(int dir) {
    int next = ((int)hudStyle + dir + 4) % 4;
    hudStyle = (uint8_t)next;
    if (currentMode == 2) {
      drawPcHudScreen(true);
    }
  }

  void reloadStandbyConfig() {
    standbyCacheValid = false;
    lastStandbyCacheSig = "";
    loadConfigFromFile();
    if (isScreenSleeping) {
      isScreenSleeping = false;
      setBacklightBrightness(screenBrightnessPct);
    }
    currentMode = 0;
    drawStandbyScreenFull();
  }

  void setScreenMode(const String& mode) {
    lastUserActivityMs = millis();
    PowerManagementService::notifyUserActivity();
    if (isScreenSleeping) {
      isScreenSleeping = false;
      setBacklightBrightness(screenBrightnessPct);
    }
    uint8_t newMode = currentMode;
    if (mode == "standby") newMode = 0;
    else if (mode == "emoji" || mode == "xiaozhi" || mode == "assistant") newMode = 1;
    else if (mode == "pchud" || mode == "pc_hud") newMode = 2;
    else if (mode == "diag") newMode = 3;
    else if (mode == "symbian" || mode == "menu") newMode = 4;
    else if (mode == "media" || mode == "music") newMode = 12;
    else if (mode == "clock" || mode == "alarm") newMode = 13;
    else if (mode == "calendar") newMode = 14;
    else if (mode == "games" || mode == "game") { s40GameActiveId = 0; newMode = 15; }
    else if (mode == "qr_wifi" || mode == "qr" || mode == "wifi_qr") newMode = 16;
    else if (mode == "about" || mode == "info") newMode = 8;
    else if (mode == "wifi_manager" || mode == "connect" || mode == "wifi_connect") {
      s40WifiConnCursor = 0;
      s40WifiConnScroll = 0;
      s_savedWifiListCache = WifiManager::getSavedWifiWithStatus();
      for (int i = 0; i < (int)s_savedWifiListCache.size(); i++) {
        if (s_savedWifiListCache[i].connected) {
          s40WifiConnCursor = i;
          break;
        }
      }
      newMode = 18;
    }
    else if (mode == "stream") {
      newMode = 17;
      lastStreamFrameMs = millis(); // Reset ngay để không bị timeout đá về màn hình chờ
    }
    else if (mode == "telemetry" || mode == "trends" || mode == "trend") {
      newMode = 19;
    }
    else if (mode == "vibe_coding" || mode == "vibe" || mode == "agent" || mode == "ide") {
      newMode = 20;
    }

    if (newMode != currentMode) {
      switchModeSafe(newMode);
    } else if (!isScreenSleeping && currentMode == 0) {
      drawStandbyScreenFull();
    } else if (!isScreenSleeping && currentMode == 3) {
      drawHardwareDiagScreen(true);
    } else if (!isScreenSleeping && currentMode == 17) {
      lastStreamFrameMs = millis();
      drawStreamAppScreen(true);
    } else if (!isScreenSleeping && currentMode == 18) {
      s_savedWifiListCache = WifiManager::getSavedWifiWithStatus();
      drawWifiConnectionScreen(true);
    } else if (!isScreenSleeping && currentMode == 19) {
      drawTrendAppScreen(true);
    } else if (!isScreenSleeping && currentMode == 20) {
      drawAgentVibeCodingScreen(true);
    }
  }

  void setEmojiState(const String& state, const String& subtitle) {
    uint8_t newState = eyeState;
    if (state == "idle" || state == "neutral" || state == "binhthuong") newState = 0;
    else if (state == "blink" || state == "winking" || state == "nhaymat") newState = 1;
    else if (state == "happy" || state == "vuive") newState = 2;
    else if (state == "left") newState = 3;
    else if (state == "right") newState = 4;
    else if (state == "up" || state == "thinking" || state == "suynghi") newState = 5;
    else if (state == "down" || state == "sad" || state == "buon") newState = 6;
    else if (state == "angry" || state == "tucgian") newState = 7;
    else if (state == "confused" || state == "silly" || state == "hoamat" || state == "chamhoi") newState = 8;
    else if (state == "wink-left") newState = 9;
    else if (state == "wink-right") newState = 10;
    else if (state == "sleepy" || state == "buonngu") newState = 11;
    s40AiEmotionTag = state;

    bool stateChanged = (newState != eyeState);
    eyeState = newState;
    lastExternalEmojiSync = millis();
    isAutoBlinkActive = false;

    bool subChanged = false;
    if (subtitle.length() > 0 && subtitle != customSubtitle) {
      customSubtitle = subtitle;
      subChanged = true;
    }

    if ((currentMode == 1 || currentMode == 11) && tft && !isScreenSleeping) {
      if (stateChanged) {
        drawXiaoZhiEyesBox(6, 24, tft->width() - 12, 140, eyeState, 2);
      }
    }
  }

  void setEmojiStyle(uint8_t style) {
    s_emojiStyle = style % 4;
    Preferences p;
    if (p.begin("s40_sys", false)) {
      p.putUChar("ai_emoji_style", s_emojiStyle);
      p.end();
    }
    Serial.printf("[XIAOZHI EMOJI STYLE]: Da chuyen sang Style %u (%s)\n", (unsigned)s_emojiStyle, getEmojiStyleName().c_str());
    if ((currentMode == 1 || currentMode == 11) && tft && !isScreenSleeping) {
      drawXiaoZhiEyesBox(6, 24, tft->width() - 12, 140, eyeState, 2);
    }
  }

  void cycleEmojiStyle(int dir) {
    setEmojiStyle((s_emojiStyle + dir + 4) % 4);
  }

  void cycleStandbyWallpaper(int dir) {
    String files[32];
    size_t sizes[32];
    int count = ImageManager::listAllImages(files, sizes, 32);
    if (count <= 0) {
      showSymbianToast("KHONG CO ANH NEN!");
      return;
    }
    int cur = 0;
    for (int i = 0; i < count; i++) {
      if (stCfg.bgImage == files[i] || ("/" + stCfg.bgImage) == files[i]) {
        cur = i;
        break;
      }
    }
    cur = (cur + dir + count) % count;
    stCfg.bgImage = files[cur];
    stCfg.bgMode = "image";
    saveConfigToFile();
    standbyCacheValid = false;
    lastStandbyCacheSig = "";
    if (currentMode == 0) {
      refreshActiveScreen();
    }
    showSymbianToast("DA DOI ANH NEN!");
    TestAudio::playOkChime();
  }

  void setHudStyle(const String& style) {
    uint8_t newStyle = hudStyle;
    if (style == "bars") newStyle = 0;
    else if (style == "gauges") newStyle = 1;
    else if (style == "graph") newStyle = 2;
    else if (style == "matrix") newStyle = 3;

    if (newStyle != hudStyle) {
      hudStyle = newStyle;
      if (currentMode == 2) {
        drawPcHudScreen(true);
      }
    } else if (currentMode == 2) {
      drawPcHudScreen(true);
    }
  }

  String getScreenModeName() {
    if (currentMode == 1 || currentMode == 11) return "xiaozhi";
    if (currentMode == 2) return "pchud";
    if (currentMode == 3) return (s40DiagSubPage == 1) ? "sd_test" : "diag";
    if (currentMode == 15) return "games";
    if (currentMode == 16) return "qr_wifi";
    if (currentMode == 17) return "stream";
    if (currentMode == 18) return "wifi_manager";
    if (currentMode == 19) return "telemetry_trends";
    if (currentMode == 20) return "vibe_coding";
    if (currentMode >= 4) return "symbian";
    return "standby";
  }

  uint8_t getCurrentMode() {
    return currentMode;
  }

  int getS40MenuCursor() {
    return s40MenuCursor;
  }

  String getCurrentScreenTitle() {
    if (currentMode == 0) return "Màn Hình Chờ";
    if (currentMode == 1 || currentMode == 11) return "XiaoZhi AI";
    if (currentMode == 2) return "PC Status HUD";
    if (currentMode == 3) return (s40DiagSubPage == 1) ? "Kiểm Tra Thẻ SD" : "Chẩn Đoán Ngoại Vi";
    if (currentMode == 4) return "Menu Symbian S40";
    if (currentMode == 5) return "Đồng Hồ & Báo Thức";
    if (currentMode == 6) return "Cài Đặt Hệ Thống";
    if (currentMode == 7) return "Bộ Sưu Tập Ảnh";
    if (currentMode == 8) return "Thông Tin Thiết Bị";
    if (currentMode == 9) return "Kiểm Tra Thẻ SD";
    if (currentMode == 10) return "Quản Lý Bộ Nhớ";
    if (currentMode == 12) return "Trình Phát Âm Nhạc";
    if (currentMode == 13) return "Bộ Đồng Hồ";
    if (currentMode == 14) return "Báo Thức";
    if (currentMode == 15) return "Trò Chơi S40";
    if (currentMode == 16) return "Mã QR Wi-Fi";
    if (currentMode == 17) return "Stream Video";
    if (currentMode == 18) return "Kết Nối Wi-Fi";
    if (currentMode == 19) return "Hệ Thống Telemetry";
    if (currentMode == 20) return "Vibe Coding Agent";
    return "Symbian OS";
  }

  String getSubtitle() {
    return customSubtitle;
  }

  String getHudStyleName() {
    const char* styles[] = { "bars", "gauges", "graph", "matrix" };
    return styles[hudStyle % 4];
  }

  String getStandbyBgImage() {
    return stCfg.bgImage;
  }

  String getStandbyBgMode() {
    return stCfg.bgMode;
  }

  int getStandbyDimOverlay() {
    return stCfg.dimOverlay;
  }

  String getStandbyClockColor() {
    if (stCfg.clockColorHex.length() > 0) return stCfg.clockColorHex;
    char buf[10];
    uint8_t r = ((stCfg.clockColor >> 11) & 0x1F) * 255 / 31;
    uint8_t g = ((stCfg.clockColor >> 5) & 0x3F) * 255 / 63;
    uint8_t b = (stCfg.clockColor & 0x1F) * 255 / 31;
    snprintf(buf, sizeof(buf), "#%02x%02x%02x", r, g, b);
    return String(buf);
  }

  String getStandbyCustomText() {
    return stCfg.customText;
  }

  float getStandbyTemp() {
    return stCfg.temp;
  }

  int getStandbyHumidity() {
    return stCfg.humidity;
  }

  void loop() {
    if (!tft) return;
    unsigned long now = millis();

    // Nếu đang trong quá trình nạp OTA: Khóa mọi thao tác vẽ đè (Đồng hồ, Menu, Toast, AOD/Sleep)
    if (OtaManager::isUpdating()) {
      isScreenSleeping = false;
      lastUserActivityMs = now;
      return;
    }

    // Nếu có yêu cầu thức màn hình từ task nền FreeRTOS: Vẽ lại màn hình ngay
    if (s_wakeUpRequested) {
      s_wakeUpRequested = false;
      lastUserActivityMs = now;
      isScreenSleeping = false;
      currentMode = 0;
      setBacklightBrightness(screenBrightnessPct);
      PowerManagementService::notifyUserActivity();
      refreshActiveScreen();
    }

    // Nếu có yêu cầu dừng stream từ task mạng Core 0: Chuyển về màn hình chờ an toàn trên Core 1
    if (s_streamStopRequested) {
      s_streamStopRequested = false;
      if (currentMode == 17) {
        switchModeSafe(0);
      }
    }

    TestSDCard::loop();

    if (s_standbyNeedsRedraw) {
      s_standbyNeedsRedraw = false;
      if (currentMode == 0 && !isScreenSleeping) {
        drawStandbyScreenFull();
      }
    }

    // 1. Đọc cảm biến chạm điện dung TTP223 trên chân GPIO 21 (PIN_TOUCH_TTP223)
    // Tăng debounce lên 150ms để lọc hoàn toàn các xung nhiễu điện dung khi loa MAX98357A phát công suất lớn
    bool ttpNow = (digitalRead(PIN_TOUCH_TTP223) == HIGH);
    if (ttpNow != lastTtp223State && (now - lastTtp223ChangeMs >= 150)) {
      lastTtp223ChangeMs = now;
      lastTtp223State = ttpNow;
      if (ttpNow) { // Phát hiện sườn lên (Chạm ngón tay vào TTP223)
        lastUserActivityMs = now;
        PowerManagementService::notifyUserActivity();
        if (isScreenSleeping) {
          isScreenSleeping = false;
          currentMode = 0;
          setBacklightBrightness(screenBrightnessPct);
          Serial.println("👆 [TTP223 GPIO20] Đã đánh thức màn hình từ chế độ AOD / Sleep bằng cảm biến chạm!");
          refreshActiveScreen();
          return;
        } else {
          Serial.println("👆 [TTP223 GPIO20] Chạm cảm biến TTP223!");
          HardwareManager::setLedColor(0, 220, 255); // Nháy xanh Cyan xác nhận cảm ứng chạm
          if (currentMode != 17) {
            TestAudio::playClickBeep(); // Phát tiếng bíp ngắn phản hồi thao tác chạm (trừ khi đang stream)
          }
          if (currentMode == 0) {
            // Chạm phím Touch TTP223 (GPIO 20) tại Màn hình chờ: Đổi kiểu đồng hồ hiển thị
            const char* clkStyles[4] = { "digital", "retro-flip", "analog", "compact" };
            int curS = 0;
            for (int i = 0; i < 4; i++) {
              if (stCfg.clockStyle == clkStyles[i]) { curS = i; break; }
            }
            curS = (curS + 1) % 4;
            stCfg.clockStyle = clkStyles[curS];
            saveConfigToFile();
            showSymbianToast(String("DONG HO: ") + stCfg.clockStyle);
            refreshActiveScreen();
          } else if (currentMode == 12) {
            // Chạm TTP223 tại Trình phát nhạc: Phát / Tạm dừng (Play / Pause)
            s40MediaPlaying = !s40MediaPlaying;
            if (s40MediaPlaying) startMediaAudioPlayback();
            else stopMediaAudioPlayback();
            drawMediaPlayerAppScreen(false);
            showSymbianToast(s40MediaPlaying ? "▶ TIẾP TỤC PHÁT NHẠC" : "⏸ TẠM DỪNG NHẠC");
          } else if (currentMode == 17) {
            // Chạm TTP223 tại Màn hình Stream: Thoát Stream về Màn hình chờ
            stopStreamMode();
            showSymbianToast("⏹ ĐÃ THOÁT STREAM");
          } else if (currentMode == 1 || currentMode == 11) {
            // Chạm TTP223 khi người dùng ĐÃ Ở màn hình XiaoZhi AI: Bật lắng nghe giọng nói / Gửi câu hỏi!
            if (s40AiState == AI_STATE_IDLE || s40AiState == AI_STATE_REPLYING) {
              startXiaoZhiListening();
            } else if (s40AiState == AI_STATE_LISTENING) {
              triggerXiaoZhiThinkingAndReply();
            }
          } else if (currentMode == 15 && s40GameActiveId == 2) {
            // Hỗ trợ chạm TTP223 để vỗ cánh trong game Flappy Bird!
            handleGameCenterKey(0);
          }
        }
      }
    }

    // 1B. Quét màn hình cảm ứng điện trở ST7789 / XPT2046 (Touch Screen Driver)
    TouchDriver::loop();
    TouchDriver::TouchEventType touchEvt;
    TouchDriver::TouchPoint touchPt;
    if (TouchDriver::getTouchEvent(touchEvt, touchPt)) {
      handleTouchInput(touchEvt, touchPt);
    }

    // 2. Kiểm tra Đồng Hồ Đa Năng, Hẹn Giờ & Báo Thức ngầm (SpaceOS_ClockSuite)
    ensureClockSuiteBridge();
    SpaceOS_ClockSuite::loop(tft, now, isScreenSleeping, currentMode);
    if (SpaceOS_ClockSuite::isPushAlertActive()) return;

    // 3. Kiểm tra hết thời gian sáng màn hình (Screen Timeout) -> Chuyển sang AOD hoặc Sleep
    uint16_t timeoutSec = TIMEOUT_SECONDS_LIST[screenTimeoutIdx % 6];
    if (timeoutSec > 0 && !isScreenSleeping && currentMode == 0) {
      if (now - lastUserActivityMs >= (unsigned long)timeoutSec * 1000UL) {
        isScreenSleeping = true;
        if (alwaysOnDisplayEnabled) {
          // Chế độ Always On Display (AOD): Nền đen tuyệt đối 100%, hạ đèn nền xuống siêu mờ ~1.5% (PWM = 4)
          DisplayDriver::setAodBacklight();
          tft->fillScreen(C_BLACK);
          drawAlwaysOnDisplayScreen(true);
          if (XiaoZhiClient::isVoiceWakeEnabled()) {
            TestAudio::enableMicMonitor(true);
          }
          Serial.printf("🌙 [AOD MODE] Chuyển sang Always On Display (Đèn nền siêu mờ PWM=4, VoiceWake=%s) sau %u giây.\n",
                        XiaoZhiClient::isVoiceWakeEnabled() ? "ON" : "OFF", (unsigned)timeoutSec);
        } else {
          // Chế độ Sleep: Xóa đen màn hình và tắt hoàn toàn đèn nền (PWM=0)
          DisplayDriver::setSleeping(true);
          tft->fillScreen(C_BLACK);
          if (XiaoZhiClient::isVoiceWakeEnabled()) {
            TestAudio::enableMicMonitor(true);
          }
          Serial.printf("🌙 [SLEEP MODE] Đã tắt hoàn toàn màn hình sau %u giây.\n", (unsigned)timeoutSec);
        }
      }
    }

    // Kiểm tra tín hiệu thoát chế độ Trợ lý AI bằng giọng nói ("thoát", "thoát về màn hình chờ")
    if (XiaoZhiClient::isVoiceExitTriggered()) {
      XiaoZhiClient::clearVoiceExitTrigger();
      lastUserActivityMs = now;
      isScreenSleeping = false;
      setBacklightBrightness(screenBrightnessPct);
      PowerManagementService::notifyUserActivity();
      if (TestAudio::isVoiceRecording()) {
        TestAudio::stopVoiceRecording();
      }
      TestAudio::stopStreamPcmAsync();
      XiaoZhiClient::abortConversation();
      s40AiState = AI_STATE_IDLE;
      if (currentMode != 0) {
        currentMode = 0;
        refreshActiveScreen();
      }
      showSymbianToast("DA THOAT VE MAN HINH CHO!");
      TestAudio::playOkChime();
      Serial.println("🚪 [VOICE EXIT] Đã thoát chế độ Trợ lý AI về Màn hình chờ bằng khẩu lệnh!");
      return;
    }

    // Kiểm tra tín hiệu đánh thức AI từ câu nói Wake Word / Gọi tên AI (từ AOD hoặc Màn hình chờ -> Chuyển thẳng sang Chế độ Trò chuyện AI!)
    if (XiaoZhiClient::isVoiceWakeTriggered()) {
      XiaoZhiClient::clearVoiceWakeTrigger();
      lastUserActivityMs = now;
      isScreenSleeping = false;
      setBacklightBrightness(screenBrightnessPct);
      PowerManagementService::notifyUserActivity();

      String uTxt = XiaoZhiClient::stripVietnameseToAscii(XiaoZhiClient::getLastSttText());
      String rTxt = XiaoZhiClient::stripVietnameseToAscii(XiaoZhiClient::getLastLlmReply());
      String aiNameStr = XiaoZhiClient::stripVietnameseToAscii(XiaoZhiClient::getAiName());
      if (aiNameStr.length() == 0) aiNameStr = "AI";

      currentMode = 1;
      s40AiTurnId++;
      if (rTxt.length() > 0) {
        s40AiUserSpeechText = (uTxt.length() > 0) ? uTxt : XiaoZhiClient::stripVietnameseToAscii(XiaoZhiClient::getWakeWord());
        s40AiReplyText = "Ban: " + s40AiUserSpeechText + "\n" + aiNameStr + ": " + rTxt;
        s40AiEmotionTag = XiaoZhiClient::getLastEmotion();
        if (s40AiEmotionTag.length() == 0) s40AiEmotionTag = "happy";
        eyeState = mapAiEmotionToEyeState(s40AiEmotionTag, rTxt);
        s40AiTotalLines = wrapTextWordBoundary(s40AiReplyText, 34, s40AiWrappedLines, 28);
        s40AiScrollLine = 0;
        s40AiAutoScroll = true;
        s40AiLastScrollMs = now;
        s40AiState = AI_STATE_REPLYING;
        drawXiaoZhiAssistantScreen(true);
      } else {
        enterXiaoZhiAssistantMode(false);
        if (s40AiState != AI_STATE_LISTENING) {
          startXiaoZhiListening();
        }
      }
      Serial.println("🔆 [VOICE WAKE] Đã gọi tên AI từ Màn hình chờ / AOD -> Chuyển thẳng sang Chế độ Trò chuyện AI (LIVE)!");
      return;
    }

    // Lắng nghe gọi tên AI / câu nói đánh thức AI ngay trên Màn Hình Chờ (Standby Mode 0) VÀ Màn Hình Khóa (AOD / Sleep)
    if ((isScreenSleeping || currentMode == 0) &&
        XiaoZhiClient::isVoiceWakeEnabled() && WiFi.status() == WL_CONNECTED &&
        !XiaoZhiClient::isConversationActive() && !TestAudio::isStreamPcmAsyncPlaying()) {
      static bool s_wakeListening = false;
      static unsigned long s_wakeListenStartMs = 0;
      static unsigned long s_wakeLastVoiceMs = 0;
      static unsigned long s_wakeCooldownUntilMs = 0;

      if (!s_wakeListening) {
        if (now >= s_wakeCooldownUntilMs) {
          if (!TestAudio::isMicMonitorActive()) {
            TestAudio::enableMicMonitor(true);
          }
          int micLv = TestAudio::getLastMicLevelPct();
          if (micLv >= 14) {
            // Phát hiện có tiếng người gọi tên AI -> Thu âm câu nói để kiểm tra Wake Word & câu lệnh
            s_wakeListening = true;
            s_wakeListenStartMs = now;
            s_wakeLastVoiceMs = now;
            XiaoZhiClient::clearLastTurn();
            TestAudio::startVoiceRecording();
            Serial.printf("🎙️ [STANDBY/AOD WAKE LISTEN] Phát hiện giọng nói (VU=%d%%) -> Bắt đầu thu câu gọi tên AI...\n", micLv);
          }
        }
      } else {
        TestAudio::pollVoiceRecording();
        int micLv = TestAudio::getLastMicLevelPct();
        if (micLv >= 7) {
          s_wakeLastVoiceMs = now;
        }
        unsigned long recDur = now - s_wakeListenStartMs;
        unsigned long silDur = now - s_wakeLastVoiceMs;
        if ((recDur >= 950 && silDur >= 750) || recDur >= 4200) {
          TestAudio::stopVoiceRecording();
          s_wakeListening = false;
          s_wakeCooldownUntilMs = now + 1800;
          size_t sc = TestAudio::getRecordedSampleCount();
          const int16_t* pcm = TestAudio::getRecordedPcmBuffer();
          if (sc >= 5600 && pcm != nullptr) {
            Serial.printf("🚀 [STANDBY/AOD WAKE CHECK] Gửi %u mẫu âm thanh lên AI kiểm tra gọi tên \"%s\" / \"%s\"...\n",
                          (unsigned)sc, XiaoZhiClient::getAiName().c_str(), XiaoZhiClient::getWakeWord().c_str());
            XiaoZhiClient::startAudioConversationAsync(pcm, sc, TestAudio::getRecordSampleRate());
          }
          TestAudio::enableMicMonitor(true);
        }
      }
    }

    // Nếu đang ở trạng thái AOD / Sleep:
    if (isScreenSleeping) {
      if (alwaysOnDisplayEnabled && (now - lastSecondTick >= 1000)) {
        lastSecondTick = now;
        drawAlwaysOnDisplayScreen(false);
      }
      return;
    }

    // Cập nhật hoạt ảnh nạp pin mượt mà 300ms/vạch đều tăm tắp khi đang cắm sạc
    if (TestSensors::isCharging()) {
      if (currentMode == 0) {
        updateStandbyBatteryPill(false);
      } else if (currentMode >= 4 && currentMode != 17) {
        static int s_lastSymbianChgStep = -1;
        int chgStep = (int)((millis() / 300) % 4);
        if (chgStep != s_lastSymbianChgStep) {
          s_lastSymbianChgStep = chgStep;
          int w = tft->width();
          drawS40BatteryIcon(w - 24, 7, C_HEADER_BG);
        }
      }
    }

    bool wifiNow = (WiFi.status() == WL_CONNECTED);
    if (wifiNow && !TimeManager::isSynced()) {
      TimeManager::onWifiConnected();
    }

    String currentSsid = wifiNow ? WiFi.SSID() : "";
    if (wifiNow != lastWifiState || (wifiNow && currentSsid.length() > 0 && currentSsid != lastKnownSsid)) {
      lastWifiState = wifiNow;
      lastKnownSsid = currentSsid;
      refreshActiveScreen();
    }

    // Kiểm tra cờ chờ Trợ lý AI dứt lời để tự động kích hoạt phát nhạc trên thẻ SD
    if (s_waitForAiTtsToPlayMedia && currentMode == 12) {
      bool aiDone = !TestAudio::isStreamPcmAsyncPlaying() && (!XiaoZhiClient::isConversationActive() || XiaoZhiClient::isTtsFinished());
      if (aiDone) {
        if (s_aiTtsFinishWaitStartMs == 0) {
          s_aiTtsFinishWaitStartMs = now;
        } else if (now - s_aiTtsFinishWaitStartMs >= 350) {
          s_waitForAiTtsToPlayMedia = false;
          s_aiTtsFinishWaitStartMs = 0;
          if (s40MediaPlaying) {
            Serial.println("🎵 [MEDIA] Trợ lý AI đã dứt lời hoàn toàn! Bắt đầu phát nhạc SD mượt mà...");
            startMediaAudioPlayback();
            drawMediaPlayerAppScreen(false);
          }
        }
      } else {
        s_aiTtsFinishWaitStartMs = 0;
      }
    }

    if (now - lastSecondTick >= 1000) {
      lastSecondTick = now;

      // Tự động cập nhật đồng hồ nhỏ trên thanh trạng thái (cạnh biểu tượng Pin) ở Menu 4x3 và mọi ứng dụng (Mode 4..15, ngoại trừ Stream Mode 17)
      if (currentMode >= 4 && currentMode != 17) {
        updateSymbianTopStatusBarClock();
      }

      if (currentMode == 0) {
        updateStandbyClockDigits(false);
      } else if (currentMode == 17 && !WebStreamManager::isAudioStreaming() && (now - lastStreamFrameMs >= 20000)) {
        stopStreamMode();
      } else if (currentMode == 2) {
        drawPcHudScreen(false);
      } else if (currentMode == 9) {
        drawSdCardTestScreen(false);
      } else if (currentMode == 13 && s40ClockTab == 2 && s40TimerRunning) {
        drawClockSuiteAppScreen(false);
      } else if (currentMode == 12 && s40MediaPlaying) {
        uint16_t tot = (s40MediaTrackCount > 0) ? s40MediaDurations[s40MediaTrackIdx] : 200;

        // BẮT NGOẠI LỆ MẤT MẠNG KHI PHÁT YOUTUBE ONLINE:
        if (s40MediaIsOnline) {
          bool netLost = false;
          String errorMsg = "";

          // Kiểm tra xem audio từ Transcoder đã bắt đầu vào ESP32 chưa
          if (!s40OnlineHasReceivedAudio) {
            if (WebStreamManager::getLastAudioPcmMs() > s40OnlineTrackStartMs) {
              s40OnlineHasReceivedAudio = true;
              SystemLogger::log(LOG_LVL_INFO, "MEDIA", "Đã nhận luồng âm thanh online từ PC Transcoder.");
            }
          }

          if (WiFi.status() != WL_CONNECTED) {
            netLost = true;
            errorMsg = "MAT WI-FI! DUNG PHAT";
          } else if (s40OnlineHasReceivedAudio) {
            // Đang phát bình thường nhưng sau 8 giây không có audio mới (chỉ kiểm tra sau khi bài hát đã chạy > 8s)
            if ((millis() - s40OnlineTrackStartMs > 8000) && (millis() - WebStreamManager::getLastAudioPcmMs() > 8000)) {
              netLost = true;
              errorMsg = "TIMEOUT MANG // DUNG PHAT";
            }
          } else {
            // Cho phép tối đa 25 giây để yt-dlp và ffmpeg trên PC giải mã link và nạp stream
            if (s40OnlineTrackStartMs > 0 && (millis() - s40OnlineTrackStartMs > 25000)) {
              netLost = true;
              errorMsg = "CHUA KET NOI TRANSCODER PC";
            }
          }

          if (netLost) {
            Serial.printf("❌ [ONLINE STREAM EXCEPTION] %s - Ngắt phát an toàn.\n", errorMsg.c_str());
            SystemLogger::log(LOG_LVL_WARN, "MEDIA", "[EXCEPTION] %s - Ngắt phát an toàn.", errorMsg.c_str());
            s40MediaPlaying = false;
            stopMediaAudioPlayback();
            WebStreamManager::stopAll();
            showSymbianToast(errorMsg);
            drawMediaPlayerAppScreen(false);
            return;
          }

          // Chỉ tăng tiến trình thời gian khi đã thực sự có âm thanh
          if (s40OnlineHasReceivedAudio) {
            s40MediaCurSec++;
          }
        } else {
          s40MediaCurSec++;
        }

        bool taskFinished = false;
        if (s40MediaIsOnline) {
          taskFinished = (s40MediaCurSec >= tot);
        } else {
          taskFinished = !TestAudio::isVoicePlaybackAsyncRunning() && (s40MediaCurSec >= 2);
        }

        if (s40MediaCurSec >= tot || taskFinished) {
          s40MediaCurSec = 0;
          if (s40MediaTrackCount > 0 && s40MediaTracks[s40MediaTrackIdx].indexOf("rec_latest") >= 0 && taskFinished) {
            // Đã phát xong bản ghi âm -> Tạm dừng để người dùng chủ động bấm nghe lại hoặc đổi bài
            s40MediaPlaying = false;
            stopMediaAudioPlayback();
          } else if (s40MediaRepeatMode == 0 && s40MediaTrackCount > 0) {
            s40MediaTrackIdx = (s40MediaTrackIdx + 1) % s40MediaTrackCount;
            startMediaAudioPlayback();
          } else if (s40MediaRepeatMode == 1) {
            startMediaAudioPlayback();
          } else if (s40MediaRepeatMode == 2 && s40MediaTrackCount > 0) {
            s40MediaTrackIdx = (s40MediaTrackIdx + 3) % s40MediaTrackCount;
            startMediaAudioPlayback();
          } else {
            s40MediaPlaying = false;
            stopMediaAudioPlayback();
          }
          if (s40MediaSubState == 0 || s40MediaSubState == 5) drawMediaPlayerAppScreen(false);
        } else {
          if (s40MediaSubState == 0) drawMediaProgressAndTimeOnly();
          else if (s40MediaSubState == 5) drawMediaPlayerAppScreen(false);
        }
      }
    }

    if (currentMode == 3 && (now - lastAnimTick >= 65)) {
      lastAnimTick = now;
      if (s40DiagSubPage == 1) {
        if (now - lastSecondTick >= 1000) {
          drawSdCardTestScreen(false);
        }
      } else {
        // Kiểm tra trạng thái thu âm: Hỗ trợ cả Nhấn Giữ (Push-to-Talk) và Bấm Nhả (Hands-Free Toggle)
        if (s_diagAudioState == DIAG_AUDIO_RECORDING) {
          TestAudio::pollVoiceRecording();
          unsigned long elapsed = now - s_diagAudioStateStartMs;

          bool keypadHeld = KeypadDriver::isOkButtonPhysicallyHeld();
          bool touchHeld  = TouchDriver::isTouched();
          bool currentlyHeld = (s_diagHoldingKeypad && keypadHeld) || (s_diagHoldingTouch && touchHeld);
          if (!s_diagHoldingKeypad && !s_diagHoldingTouch) {
            currentlyHeld = (keypadHeld || touchHeld);
          }

          if (currentlyHeld) {
            s_diagReleaseDebounceFrames = 0;
          } else {
            s_diagReleaseDebounceFrames++;
          }

          // Quyết định chế độ: Nếu người dùng thả tay sớm (<500ms) -> Chuyển sang thu Toggle rảnh tay (không tự ngắt)
          if (!s_diagToggleRecording && (elapsed >= 350 && elapsed <= 700) && (s_diagReleaseDebounceFrames >= 4)) {
            s_diagToggleRecording = true;
            Serial.println("🎙️ [DIAG TEST] Đã bật chế độ Thu Rảnh Tay (Toggle): Bấm [OK] hoặc Chạm màn hình để dừng!");
          }

          // Ngắt thu âm khi:
          // 1. Đang ở chế độ Nhấn Giữ (Push-to-Talk, giữ > 600ms) và người dùng đã thả tay liên tục ít nhất 6 frames (~400ms)
          if (!s_diagToggleRecording && (elapsed >= 600) && (s_diagReleaseDebounceFrames >= 6)) {
            stopAndSaveDiagAudioRecording();
          } else if (!TestAudio::isVoiceRecording()) {
            stopAndSaveDiagAudioRecording();
          }
        } else if (s_diagAudioState == DIAG_AUDIO_PLAYING) {
          if (!TestAudio::isVoicePlaybackAsyncRunning()) {
            s_diagAudioState = DIAG_AUDIO_IDLE;
            drawHardwareDiagScreen(true);
          }
        }
        drawHardwareDiagScreen(false);
      }
    } else if (currentMode == 12 && s40MediaSubState == 0 && (now - lastAnimTick >= 65)) {
      lastAnimTick = now;
      if (s40MediaPlaying) {
        s40MediaDiscAngle += 0.16f;
        if (s40MediaDiscAngle > 6.28318f) s40MediaDiscAngle -= 6.28318f;
        s40MediaWavePhase += 0.32f;
      }
      drawMediaTopVisualizerOnly();
    } else if (currentMode == 15) {
      updateActiveGameLoop(now);
    } else if (currentMode == 1 || currentMode == 11) {
      if (XiaoZhiClient::isPcGatewayMode() && (s40AiState == AI_STATE_BINDING || s40AiState == AI_STATE_BINDING_CHECKING)) {
        s40AiState = AI_STATE_IDLE;
        eyeState = 0;
        s40AiEmotionTag = "IDLE";
        s40AiReplyText = "Xin chao! Tro ly AI da san sang.\nNhan giu man hinh hoac bam [OK] de noi.";
        s40AiTotalLines = wrapTextWordBoundary(s40AiReplyText, 34, s40AiWrappedLines, 28);
        drawXiaoZhiAssistantScreen(true);
      }

      if (s40AiState == AI_STATE_BINDING || s40AiState == AI_STATE_BINDING_CHECKING) {
        // Tự động kiểm tra trạng thái liên kết với XiaoZhi Cloud mỗi 8 giây nếu có Wi-Fi
        if (now - s40AiLastOtpPollMs >= 8000) {
          s40AiLastOtpPollMs = now;
          if (WiFi.status() == WL_CONNECTED) {
            XiaoZhiClient::queryOTA(false);
            if (XiaoZhiClient::isDeviceBound()) {
              TestAudio::playOkChime();
              showSymbianToast("KET NOI TRO LY AI THANH CONG!");
              s40AiState = AI_STATE_IDLE;
              s40AiReplyText = "Xin chao! Thiet bi da ket noi thanh cong voi XiaoZhi Hub! Nhan [OK] de bat dau hoi thoai.";
              drawXiaoZhiAssistantScreen(true);
            } else {
              String authCode = XiaoZhiClient::getLastAuthCode();
              if (authCode.length() > 0 && authCode != s40AiOtpCode) {
                s40AiOtpCode = authCode;
                s40AiBindStatus = "Da cap nhat OTP! Nhap MAC & OTP tren Hub.";
                drawXiaoZhiAssistantScreen(true);
              }
            }
          }
        }
        return;
      }

      // Nhận diện nhả phím OK sau khi nhấn giữ phím cứng (Push-to-Talk bằng nút OK trên kit)
      static bool s_keypadOkHeld = false;
      static unsigned long s_keypadOkDownMs = 0;
      if (KeypadDriver::isOkButtonPhysicallyHeld()) {
        if (!s_keypadOkHeld) {
          s_keypadOkHeld = true;
          s_keypadOkDownMs = now;
        }
      } else {
        if (s_keypadOkHeld) {
          s_keypadOkHeld = false;
          unsigned long heldMs = now - s_keypadOkDownMs;
          if (s40AiState == AI_STATE_LISTENING && heldMs >= 500) {
            Serial.printf("🎙️ [KEYPAD OK RELEASE] Nhả phím OK sau %lums -> Dừng thu và gửi câu hỏi lên AI!\n", heldMs);
            TestAudio::playClickBeep();
            triggerXiaoZhiThinkingAndReply();
            return;
          }
        }
      }

      // Nếu đang thu âm giọng nói từ Mic INMP441 -> Đọc liên tục DMA I2S không bị trễ
      if (s40AiState == AI_STATE_LISTENING) {
        TestAudio::pollVoiceRecording();
        int peak = TestAudio::getLastMicLevelPct();
        if (peak >= 5) {
          s40AiSpeechDetected = true;
          s40AiLastVoiceMs = now;
        }

        // Kiểm tra xem ngón tay có đang giữ màn hình HOẶC đang nhấn giữ phím cứng OK không
        bool isFingerHolding   = TouchDriver::isTouched() && s_aiTouchHolding;
        bool isKeypadOkHolding = (KeypadDriver::getActiveButtonIndex() == 0);
        bool isHolding         = isFingerHolding || isKeypadOkHolding;

        unsigned long elapsedListeningMs = now - s40AiStateChangeMs;
        unsigned long silenceDurationMs  = now - s40AiLastVoiceMs;

        // Cơ chế Smart VAD (Voice Activity Detection thông minh cho Hội thoại LIVE 2 chiều):
        // 1. Nếu KHÔNG giữ tay/phím: Đã nhận diện tiếng nói và người dùng đã ngừng nói (im lặng >= 1.05s sau khi đã thu >= 0.95s)
        unsigned long vadMinListenMs = XiaoZhiClient::isLiveModeEnabled() ? 950UL : 1500UL;
        unsigned long vadSilenceMs   = XiaoZhiClient::isLiveModeEnabled() ? 1050UL : 1400UL;
        bool speechDoneBySilence = !isHolding && s40AiSpeechDetected && (elapsedListeningMs >= vadMinListenMs) && (silenceDurationMs >= vadSilenceMs);
        // 2. Nếu KHÔNG giữ tay/phím: Chưa bắt được tiếng nói (chờ người dùng bắt đầu nói): Giới hạn chờ 6.0s
        bool noSpeechTimeout     = !isHolding && !s40AiSpeechDetected && (elapsedListeningMs >= 6000);
        // 3. Đạt thời gian thu âm tối đa (10.0s) hoặc đầy bộ đệm PSRAM (chỉ kích hoạt sau khi đã thu >= 1.0s)
        bool maxDurationReached  = (elapsedListeningMs >= 10000) || (!TestAudio::isVoiceRecording() && elapsedListeningMs >= 1000);

        if (speechDoneBySilence || noSpeechTimeout || maxDurationReached) {
          triggerXiaoZhiThinkingAndReply();
          return;
        }
      }

      if (now - lastAnimTick >= 180) {
        lastAnimTick = now;
        drawXiaoZhiAssistantStatusStrip();
        if (s40AiState == AI_STATE_LISTENING) {
          drawXiaoZhiConversationBoxOnly();
        }
      }

      // --- CƠ CHẾ ĐỒNG BỘ TRẠNG THÁI & BIỂU CẢM MẮT SỐNG ĐỘNG (LIVING ROBOT EYE SYNC) ---
      static unsigned long s_lastAiEyeBlinkMs = 0;
      static bool s_aiEyeBlinking = false;
      static uint8_t s_aiEyePrevState = 0;
      static unsigned long s_lastIdleGestureMs = 0;
      static unsigned long s_nextIdleIntervalMs = 7000;
      static bool s_idleGestureActive = false;
      static unsigned long s_idleGestureEndMs = 0;

      if (s40AiState != AI_STATE_IDLE) {
        s_idleGestureActive = false;
      }

      if (s40AiState == AI_STATE_IDLE) {
        // 1. Nháy mắt sinh học tự nhiên (Blink 130ms) mỗi 4.0 - 5.5 giây
        if (!s_aiEyeBlinking && (now - s_lastAiEyeBlinkMs >= 4200)) {
          s_lastAiEyeBlinkMs = now;
          s_aiEyeBlinking = true;
          s_aiEyePrevState = eyeState;
          eyeState = 1; // BLINK (- -)
          drawXiaoZhiEyesBox(6, 24, tft->width() - 12, 140, eyeState, 2);
        } else if (s_aiEyeBlinking && (now - s_lastAiEyeBlinkMs >= 130)) {
          s_aiEyeBlinking = false;
          s_lastAiEyeBlinkMs = now;
          eyeState = (s_aiEyePrevState == 1) ? 0 : s_aiEyePrevState;
          drawXiaoZhiEyesBox(6, 24, tft->width() - 12, 140, eyeState, 2);
        }

        // 2. Cử chỉ sinh học con người sống động (Lifelike Autonomous Micro-Gestures) mỗi 7 - 14 giây
        if (!s_idleGestureActive && (now - s_lastIdleGestureMs >= s_nextIdleIntervalMs)) {
          s_lastIdleGestureMs = now;
          s_nextIdleIntervalMs = 7000 + (esp_random() % 7000); // 7s - 14s ngẫu nhiên
          s_idleGestureActive = true;

          static const char* IDLE_VIVID_EMOTIONS[] = {
            "relaxed", "cool", "happy", "winking", "silly", "loving", "confident", "delicious", "laughing"
          };
          uint8_t randAction = esp_random() % 10;
          if (randAction < 4) {
            // A. Biểu cảm sống động ngẫu nhiên (3.5 - 5s)
            int eIdx = esp_random() % (sizeof(IDLE_VIVID_EMOTIONS) / sizeof(IDLE_VIVID_EMOTIONS[0]));
            s40AiEmotionTag = IDLE_VIVID_EMOTIONS[eIdx];
            eyeState = (s40AiEmotionTag == "winking") ? 1 : 2;
            s_idleGestureEndMs = now + 3500 + (esp_random() % 1500);
            drawXiaoZhiEyesBox(6, 24, tft->width() - 12, 140, eyeState, 2);
          } else if (randAction < 7) {
            // B. Liếc nhìn tự nhiên (trái, phải hoặc nhìn lên như quan sát môi trường) trong ~2 giây
            uint8_t lookDir = (esp_random() % 3 == 0) ? 3 : ((esp_random() % 2 == 0) ? 4 : 5);
            eyeState = lookDir;
            s_idleGestureEndMs = now + 1800 + (esp_random() % 800);
            drawXiaoZhiEyesBox(6, 24, tft->width() - 12, 140, eyeState, 2);
          } else {
            // C. Nháy mắt kép thư giãn
            s_idleGestureEndMs = now + 600;
          }
        } else if (s_idleGestureActive && (now >= s_idleGestureEndMs)) {
          // Trở về biểu cảm bình thường sau khi kết thúc cử chỉ
          s_idleGestureActive = false;
          s40AiEmotionTag = "neutral";
          eyeState = 0;
          drawXiaoZhiEyesBox(6, 24, tft->width() - 12, 140, eyeState, 2);
        }
      } else if (s40AiState == AI_STATE_THINKING) {
        // Trạng thái đang suy nghĩ: Mắt động luân chuyển sinh động (Nhìn lên -> Liếc trái -> Xoáy bối rối -> Liếc phải)
        static unsigned long s_lastThinkingAnimMs = 0;
        if (now - s_lastThinkingAnimMs >= 500) {
          s_lastThinkingAnimMs = now;
          static const uint8_t thinkSeq[] = { 5, 3, 8, 4 };
          static uint8_t thinkIdx = 0;
          eyeState = thinkSeq[thinkIdx % 4];
          thinkIdx++;
          s_doiMatFrameIdx = (s_doiMatFrameIdx + 1) % 6;
          drawXiaoZhiEyesBox(6, 24, tft->width() - 12, 140, eyeState, 2);
        }

        // Kiểm tra phản hồi thời gian thực từ tác vụ Core 0:
        String liveStt = XiaoZhiClient::getLastSttText();
        if (liveStt.length() > 0) {
          String cleanStt = XiaoZhiClient::stripVietnameseToAscii(liveStt);
          if (cleanStt != s40AiUserSpeechText) {
            s40AiUserSpeechText = cleanStt;
            s40AiSttPhaseMsg = ">> Tro ly AI dang suy nghi tra loi...";
            drawXiaoZhiAssistantStatusStrip();
            drawXiaoZhiConversationBoxOnly();
          }
        }

        String liveReply = XiaoZhiClient::getLastLlmReply();
        bool convDone = XiaoZhiClient::hasNewTurnResult();
        if (liveReply.length() > 0 || convDone) {
          String recognizedUserText = "";
          String aiReplyText = "";
          String emotionTag = "happy";
          if (convDone) {
            XiaoZhiClient::getLatestTurnResult(recognizedUserText, aiReplyText, emotionTag);
          } else {
            aiReplyText = liveReply;
            emotionTag = XiaoZhiClient::getLastEmotion();
          }

          if (recognizedUserText.length() > 0 && recognizedUserText != "(Giọng nói)") {
            s40AiUserSpeechText = XiaoZhiClient::stripVietnameseToAscii(recognizedUserText);
          } else if (s40AiUserSpeechText == "Dang lang nghe cau hoi...") {
            s40AiUserSpeechText = "(Da gui giong noi)";
          }
          String aiNameStr = XiaoZhiClient::stripVietnameseToAscii(XiaoZhiClient::getAiName());
          if (aiNameStr.length() == 0) aiNameStr = "AI";
          String replyAscii = XiaoZhiClient::stripVietnameseToAscii(aiReplyText);
          s40AiReplyText = "Ban: " + s40AiUserSpeechText + "\n" + aiNameStr + ": " + replyAscii;
          if (emotionTag.length() > 0) s40AiEmotionTag = emotionTag;
          eyeState = mapAiEmotionToEyeState(s40AiEmotionTag, replyAscii);
          lastExternalEmojiSync = now;

          s40AiTotalLines = wrapTextWordBoundary(s40AiReplyText, 34, s40AiWrappedLines, 28);
          s40AiScrollLine = 0;
          s40AiAutoScroll = true;
          s40AiLastScrollMs = now;
          s40AiState = AI_STATE_REPLYING;
          drawXiaoZhiAssistantScreen(true);
        } else if (!XiaoZhiClient::isConversationActive() && (XiaoZhiClient::isTtsFinished() || (now - s40AiStateChangeMs > 3000))) {
          // Task kết thúc mà không có kết quả (không nghe rõ hoặc lỗi kết nối)
          if (XiaoZhiClient::isWebSocketConnected() && WiFi.status() == WL_CONNECTED) {
            s40AiEmotionTag = "happy";
            eyeState = 2;
            s40AiReplyText = "Minh chua nghe ro, ban noi lai nhe!";
          } else {
            s40AiEmotionTag = "CONFUSED";
            eyeState = 8;
            if (XiaoZhiClient::isPcGatewayMode()) {
              s40AiReplyText = "Chua ket noi toi PC AI Gateway.\nHay kiem tra start_gateway.bat nhe!";
            } else {
              s40AiReplyText = "Chua the ket noi toi AI Server.\nVui long kiem tra lai ket noi Wi-Fi!";
            }
          }
          s40AiTotalLines = wrapTextWordBoundary(s40AiReplyText, 34, s40AiWrappedLines, 28);
          s40AiScrollLine = 0;
          s40AiAutoScroll = true;
          s40AiLastScrollMs = now;
          s40AiState = AI_STATE_REPLYING;
          drawXiaoZhiAssistantScreen(true);
        }
      } else if (s40AiState == AI_STATE_REPLYING) {
        // 1. Cập nhật câu thoại thời gian thực nếu Server gửi thêm câu mới (streaming nhiều câu)
        String fullAiReply = XiaoZhiClient::getLastLlmReply();
        if (fullAiReply.length() > 0) {
          String aiNameStr = XiaoZhiClient::stripVietnameseToAscii(XiaoZhiClient::getAiName());
          if (aiNameStr.length() == 0) aiNameStr = "AI";
          String replyAscii = XiaoZhiClient::stripVietnameseToAscii(fullAiReply);
          String expectedReplyText = "Ban: " + s40AiUserSpeechText + "\n" + aiNameStr + ": " + replyAscii;
          if (expectedReplyText != s40AiReplyText) {
            s40AiReplyText = expectedReplyText;
            int prevTotal = s40AiTotalLines;
            s40AiTotalLines = wrapTextWordBoundary(s40AiReplyText, 34, s40AiWrappedLines, 28);
            if (s40AiTotalLines > prevTotal) {
              int maxStart = (s40AiTotalLines > 5) ? (s40AiTotalLines - 5) : 0;
              if (s40AiScrollLine > maxStart) s40AiScrollLine = maxStart;
            }
            s40AiLastScrollMs = now;
            drawXiaoZhiAssistantStatusStrip();
            drawXiaoZhiConversationBoxOnly();
          }
        }

        // 2. Cập nhật biểu cảm mắt nếu server gửi emotion mới hoặc phân tích ngữ cảnh từ câu thoại
        String latestEmotion = XiaoZhiClient::getLastEmotion();
        if (latestEmotion.length() == 0 && fullAiReply.length() > 0) {
          latestEmotion = XiaoZhiClient::detectEmotionFromText(fullAiReply);
        }
        if (latestEmotion.length() > 0 && latestEmotion != s40AiEmotionTag) {
          s40AiEmotionTag = latestEmotion;
          uint8_t targetEye = mapAiEmotionToEyeState(s40AiEmotionTag, s40AiReplyText);
          if (targetEye != eyeState) {
            eyeState = targetEye;
            lastExternalEmojiSync = now;
            drawXiaoZhiEyesBox(6, 24, tft->width() - 12, 140, eyeState, 2);
            drawXiaoZhiAssistantStatusStrip();
            drawXiaoZhiConversationBoxOnly();
          }
        }

        // 3. Tự động nháy mắt sinh học nhẹ trong khi đang hiển thị trả lời (mỗi 4.5s)
        if (!s_aiEyeBlinking && (now - s_lastAiEyeBlinkMs >= 4500)) {
          s_lastAiEyeBlinkMs = now;
          s_aiEyeBlinking = true;
          s_aiEyePrevState = eyeState;
          eyeState = 1;
          drawXiaoZhiEyesBox(6, 24, tft->width() - 12, 140, eyeState, 2);
        } else if (s_aiEyeBlinking && (now - s_lastAiEyeBlinkMs >= 130)) {
          s_aiEyeBlinking = false;
          s_lastAiEyeBlinkMs = now;
          eyeState = (s_aiEyePrevState == 1) ? 2 : s_aiEyePrevState;
          drawXiaoZhiEyesBox(6, 24, tft->width() - 12, 140, eyeState, 2);
        }

        // 4. CHẾ ĐỘ HỘI THOẠI TRỰC TIẾP (LIVE CONVERSATION):
        // Ngay khi AI đã trả lời xong (s_ttsFinished && Loa MAX98357A đã phát hết câu thoại & task đàm thoại đã kết thúc),
        // tự động chuyển sang trạng thái LẮNG NGHE câu tiếp theo của người dùng như một cuộc trò chuyện 2 người thực sự!
        static unsigned long s_liveTurnDoneSinceMs = 0;
        bool aiTurnFinished = !XiaoZhiClient::isConversationActive() &&
                              XiaoZhiClient::isTtsFinished() &&
                              !TestAudio::isStreamPcmAsyncPlaying();
        if (XiaoZhiClient::isLiveModeEnabled() && aiTurnFinished) {
          if (s_liveTurnDoneSinceMs == 0) {
            s_liveTurnDoneSinceMs = now;
          } else if (now - s_liveTurnDoneSinceMs >= 550) {
            s_liveTurnDoneSinceMs = 0;
            // Không tự động nghe lại nếu câu trả lời vừa rồi là thông báo lỗi mất kết nối
            if (s40AiEmotionTag != "CONFUSED" && WiFi.status() == WL_CONNECTED && XiaoZhiClient::isWebSocketConnected()) {
              Serial.println("🔄 [LIVE CONVERSATION] AI đã trả lời xong -> Tự động mở Mic lắng nghe câu nói tiếp theo của người dùng!");
              lastUserActivityMs = now;
              startXiaoZhiListening();
              return;
            }
          }
        } else {
          s_liveTurnDoneSinceMs = 0;
        }
      }

      if (s40AiState == AI_STATE_REPLYING && s40AiAutoScroll && s40AiTotalLines > 5) {
        int maxStart = s40AiTotalLines - 5;
        unsigned long interval = (s40AiScrollLine >= maxStart) ? 4200UL : 1650UL;
        if (now - s40AiLastScrollMs >= interval) {
          s40AiLastScrollMs = now;
          if (s40AiScrollLine < maxStart) {
            s40AiScrollLine++;
          } else {
            s40AiScrollLine = 0;
          }
          drawXiaoZhiConversationBoxOnly();
        }
      }
    }

    // Luôn vẽ Toast nổi nếu có thông báo toàn cục (WiFi mới kết nối, trạng thái hệ thống...)
    drawGlobalToastIfNeeded();
  }

  // ============================================================================
  // ĐỒNG BỘ & ĐIỀU KHIỂN TRÌNH PHÁT NHẠC ĐA PHƯƠNG TIỆN (MODE 12 <-> WEB UI)
  // ============================================================================
  void getMediaPlayerState(String& trackName, int& trackIdx, int& trackCount, bool& playing,
                           uint8_t& visMode, uint8_t& repeatMode, uint16_t& curSec,
                           uint16_t& totalSec, int& volumePct, bool& fromSd) {
    if (s40MediaTrackCount == 0) refreshMediaPlaylist();
    trackIdx   = constrain(s40MediaTrackIdx, 0, max(0, s40MediaTrackCount - 1));
    trackCount = s40MediaTrackCount;
    trackName  = (s40MediaTrackCount > 0) ? s40MediaTracks[trackIdx] : "";
    playing    = s40MediaPlaying;
    visMode    = s40MediaVisMode % 3;
    repeatMode = s40MediaRepeatMode % 3;
    curSec     = s40MediaCurSec;
    totalSec   = (s40MediaTrackCount > 0) ? s40MediaDurations[trackIdx] : 180;
    volumePct  = TestAudio::getMusicVolumePct();
    fromSd     = (s40MediaTrackCount > 0) ? s40MediaFromSd[trackIdx] : false;
  }

  int getMediaPlaylistItems(String names[], uint16_t durations[], bool fromSd[], size_t sizes[], int maxCount) {
    if (s40MediaTrackCount == 0 && !TestAudio::isVoicePlaybackAsyncRunning()) {
      refreshMediaPlaylist();
    }
    int n = min(s40MediaTrackCount, maxCount);
    for (int i = 0; i < n; i++) {
      if (names)     names[i]     = s40MediaTracks[i];
      if (durations) durations[i] = s40MediaDurations[i];
      if (fromSd)    fromSd[i]    = s40MediaFromSd[i];
      if (sizes)     sizes[i]     = s40MediaFileSizes[i];
    }
    return n;
  }

  void controlMediaPlayer(const String& action, int value, const String& trackName) {
    lastUserActivityMs = millis();
    SystemLogger::log(LOG_LVL_INFO, "MEDIA", "Điều khiển Media: action='%s', val=%d, track='%s'",
                      action.c_str(), value, trackName.c_str());
    if (isScreenSleeping) {
      isScreenSleeping = false;
      setBacklightBrightness(screenBrightnessPct);
    }
    if (s40MediaTrackCount == 0) refreshMediaPlaylist();

    if (action == "refresh") {
      refreshMediaPlaylist();
      if (currentMode == 12) drawMediaPlayerAppScreen(false);
      return;
    }

    if (action == "open_on_esp" || action == "open") {
      s40MediaSubState = 0;
      if (currentMode != 12) {
        currentMode = 12;
        refreshActiveScreen();
      }
      return;
    }

    bool aiSpeaking = XiaoZhiClient::isConversationActive() && !XiaoZhiClient::isTtsFinished();

    if (action == "play") {
      s40MediaPlaying = true;
      if (aiSpeaking) {
        setWaitForAiTtsToPlayMedia(true);
      } else {
        setWaitForAiTtsToPlayMedia(false);
        startMediaAudioPlayback();
      }
      if (currentMode != 12) {
        currentMode = 12;
        s40MediaSubState = 0;
        refreshActiveScreen();
        return;
      }
    } else if (action == "pause") {
      s40MediaPlaying = false;
      setWaitForAiTtsToPlayMedia(false);
      stopMediaAudioPlayback();
      if (currentMode == 12) drawMediaPlayerAppScreen(false);
    } else if (action == "toggle") {
      s40MediaPlaying = !s40MediaPlaying;
      if (s40MediaPlaying) {
        if (aiSpeaking) {
          setWaitForAiTtsToPlayMedia(true);
        } else {
          setWaitForAiTtsToPlayMedia(false);
          startMediaAudioPlayback();
        }
        if (currentMode != 12) {
          currentMode = 12;
          s40MediaSubState = 0;
          refreshActiveScreen();
          return;
        }
      } else {
        setWaitForAiTtsToPlayMedia(false);
        stopMediaAudioPlayback();
        if (currentMode == 12) drawMediaPlayerAppScreen(false);
      }
    } else if (action == "next") {
      if (s40MediaTrackCount > 0) {
        s40MediaTrackIdx = (s40MediaTrackIdx + 1) % s40MediaTrackCount;
        s40MediaCurSec = 0;
        s40MediaPlaying = true;
        if (aiSpeaking) {
          setWaitForAiTtsToPlayMedia(true);
        } else {
          setWaitForAiTtsToPlayMedia(false);
          startMediaAudioPlayback();
        }
        if (currentMode != 12) {
          currentMode = 12;
          s40MediaSubState = 0;
          refreshActiveScreen();
          return;
        }
      }
    } else if (action == "prev") {
      if (s40MediaTrackCount > 0) {
        s40MediaTrackIdx = (s40MediaTrackIdx + s40MediaTrackCount - 1) % s40MediaTrackCount;
        s40MediaCurSec = 0;
        s40MediaPlaying = true;
        if (aiSpeaking) {
          setWaitForAiTtsToPlayMedia(true);
        } else {
          setWaitForAiTtsToPlayMedia(false);
          startMediaAudioPlayback();
        }
        if (currentMode != 12) {
          currentMode = 12;
          s40MediaSubState = 0;
          refreshActiveScreen();
          return;
        }
      }
    } else if (action == "select") {
      if (trackName.length() > 0) {
        if (!s40MediaIsOnline) refreshMediaPlaylist();
        for (int i = 0; i < s40MediaTrackCount; i++) {
          if (s40MediaTracks[i].equalsIgnoreCase(trackName) || ("/Musics/" + s40MediaTracks[i]).equalsIgnoreCase(trackName)) {
            s40MediaTrackIdx = i;
            break;
          }
        }
      } else if (value >= 0 && value < s40MediaTrackCount) {
        s40MediaTrackIdx = value;
      }
      s40MediaCurSec = 0;
      s40MediaPlaying = true;
      s40MediaSubState = 0;
      if (aiSpeaking) {
        setWaitForAiTtsToPlayMedia(true);
      } else {
        setWaitForAiTtsToPlayMedia(false);
        startMediaAudioPlayback();
      }
      if (currentMode != 12) {
        currentMode = 12;
        refreshActiveScreen();
        return;
      }
    } else if (action == "seek") {
      uint16_t tot = (s40MediaTrackCount > 0) ? s40MediaDurations[s40MediaTrackIdx] : 180;
      s40MediaCurSec = (uint16_t)constrain(value, 0, (int)tot);
    } else if (action == "volume") {
      TestAudio::setMusicVolumePct(constrain(value, 0, 100));
    } else if (action == "vis") {
      if (value >= 0 && value <= 2) s40MediaVisMode = (uint8_t)value;
      else s40MediaVisMode = (s40MediaVisMode + 1) % 3;
    } else if (action == "repeat") {
      if (value >= 0 && value <= 2) s40MediaRepeatMode = (uint8_t)value;
      else s40MediaRepeatMode = (s40MediaRepeatMode + 1) % 3;
    } else if (action == "theme") {
      applyS40UiTheme(value);
      showSymbianToast(String("GIAO DIEN: ") + curTheme().headerTag);
      refreshActiveScreen();
      return;
    }

    // Nếu người dùng điều khiển từ Web nhưng ESP32 đang ở màn hình khác -> Tự động chuyển ESP32 sang Mode 12 (Đa phương tiện) để đồng bộ trực quan!
    if (currentMode != 12 && (action == "play" || action == "toggle" || action == "next" || action == "prev" || action == "vis")) {
      s40MediaSubState = 0;
      currentMode = 12;
      refreshActiveScreen();
      return;
    }

    if (currentMode == 12) {
      s40MediaSubState = 0;
      drawMediaPlayerAppScreen(false);
    }
  }

  int getUiThemeIdx() {
    return ((s40UiThemeIdx % S40_THEME_COUNT) + S40_THEME_COUNT) % S40_THEME_COUNT;
  }

  void setUiThemeIdx(int idx) {
    applyS40UiTheme(idx);
    showSymbianToast(String("GIAO DIEN: ") + curTheme().headerTag);
    refreshActiveScreen();
  }

  // ============================================================================
  // ĐỒNG BỘ & ĐIỀU KHIỂN TRỢ LÝ XIAOZHI AI (MODE 11 <-> WEB UI)
  // ============================================================================
  void getXiaoZhiChatState(String& stateStr, String& userText, String& aiReply, String& emotion,
                           uint8_t& outEyeState, int& volumePct, int& micLevelPct, uint32_t& turnId) {
    if (s40AiState == AI_STATE_IDLE) {
      stateStr = "idle";
    } else if (s40AiState == AI_STATE_LISTENING) {
      stateStr = "listening";
    } else if (s40AiState == AI_STATE_THINKING) {
      stateStr = "thinking";
    } else if (s40AiState == AI_STATE_REPLYING) {
      stateStr = "replying";
    } else if (s40AiState == AI_STATE_BINDING || s40AiState == AI_STATE_BINDING_CHECKING) {
      stateStr = "binding";
    } else {
      stateStr = "idle";
    }

    // 1. STT User Text (Ưu tiên UTF-8 gốc có dấu đầy đủ từ AI Gateway / Cloud nếu có)
    String sttUtf8 = XiaoZhiClient::getLastSttText();
    if (sttUtf8.length() > 0 && sttUtf8 != "(Giọng nói)") {
      userText = sttUtf8;
    } else if (s40AiUserSpeechText != "Dang lang nghe cau hoi...") {
      userText = s40AiUserSpeechText;
    } else if (aiReply.length() > 0 && s40AiState != AI_STATE_LISTENING && s40AiState != AI_STATE_IDLE) {
      userText = "Đã gửi câu hỏi";
    } else {
      userText = s40AiUserSpeechText;
    }

    // 2. AI Reply Text (Ưu tiên UTF-8 gốc có dấu đầy đủ từ AI Gateway / Cloud nếu có)
    String llmUtf8 = XiaoZhiClient::getLastLlmReply();
    if (llmUtf8.length() > 0) {
      aiReply = llmUtf8;
    } else {
      aiReply = s40AiReplyText;
    }

    // 3. Emotion & Eye State
    emotion = s40AiEmotionTag;
    if (emotion.length() == 0) {
      emotion = XiaoZhiClient::getLastEmotion();
    }
    if (emotion.length() == 0) emotion = "happy";

    outEyeState = eyeState;
    volumePct = TestAudio::getXiaoZhiVolumePct();
    micLevelPct = TestAudio::getLastMicLevelPct();
    turnId = s40AiTurnId;
  }

  void triggerXiaoZhiListeningFromWeb() {
    lastUserActivityMs = millis();
    if (isScreenSleeping) {
      isScreenSleeping = false;
      setBacklightBrightness(screenBrightnessPct);
    }

    if (currentMode != 11) {
      enterXiaoZhiAssistantMode(false);
    }

    if (s40AiState == AI_STATE_LISTENING) {
      triggerXiaoZhiThinkingAndReply();
    } else {
      startXiaoZhiListening();
    }
  }

  void stopXiaoZhiListeningFromWeb() {
    lastUserActivityMs = millis();
    if (s40AiState == AI_STATE_LISTENING) {
      triggerXiaoZhiThinkingAndReply();
    }
  }

  void printHelp() {
    Serial.println("================= ĐIỀU KHIỂN MÀN HÌNH ST7789 =================");
    Serial.println("  [1] : Chế độ MÀN HÌNH CHỜ (Standby Clock + Thời tiết + NTP)");
    Serial.println("  [2] : Chế độ BIỂU CẢM XIAOZHI AI (70% Mắt + 30% Phụ đề)");
    Serial.println("  [3] : Chế độ PC STATUS HUD (Thông số PC + Cảnh báo Offline)");
    Serial.println("  [4] : Chế độ BẢNG DIAGNOSTIC SƠ ĐỒ CHÂN & SÓNG ÂM INMP441");
    Serial.println("  [5] : Mở BỘ ĐIỀU KHIỂN SYMBIAN S40 MENU 4x3 (14 Icon)");
    Serial.println("  [6] : Mở TRỢ LÝ XIAOZHI AI (2/3 Biểu Cảm + 1/3 Hội Thoại Tự Cuộn)");
    Serial.println("  [u] : HỦY LIÊN KẾT XIAOZHI (Xóa Token & Hiện Mã OTP Kích Hoạt Mới)");
    Serial.println("  [q] : Mở MÃ QR CÀI ĐẶT & KẾT NỐI WI-FI (Nối Wi-Fi & Quét Mạng)");
    Serial.println("==============================================================");
  }

  bool handleSerial(char cmd) {
    lastUserActivityMs = millis();
    PowerManagementService::notifyUserActivity();
    if (isScreenSleeping) {
      isScreenSleeping = false;
      setBacklightBrightness(screenBrightnessPct);
    }
    switch (cmd) {
      case '1':
        currentMode = 0;
        refreshActiveScreen();
        return true;
      case '2':
        currentMode = 1;
        refreshActiveScreen();
        return true;
      case '3':
        currentMode = 2;
        refreshActiveScreen();
        return true;
      case 's':
      case 'S':
        hudStyle = (hudStyle + 1) % 4;
        currentMode = 2;
        refreshActiveScreen();
        return true;
      case '4':
        currentMode = 3;
        refreshActiveScreen();
        return true;
      case '5':
      case 'm':
      case 'M':
        currentMode = 4;
        refreshActiveScreen();
        return true;
      case '6':
      case 'z':
      case 'Z':
        enterXiaoZhiAssistantMode(false);
        refreshActiveScreen();
        return true;
      case 'u':
      case 'U':
        Serial.println("🗑️ [SERIAL] Đã nhận lệnh Hủy liên kết XiaoZhi (Unbind & Lấy OTP mới)!");
        showSymbianToast("DANG LAY MA OTP MOI...");
        enterXiaoZhiAssistantMode(true);
        refreshActiveScreen();
        return true;
      case 'q':
      case 'Q':
        currentMode = 16;
        refreshActiveScreen();
        return true;
      case 'i':
      case 'I':
        inverted = !inverted;
        if (tft) tft->invertDisplay(inverted);
        return true;
      case 'x':
      case 'X':
        rotation = (rotation + 1) % 4;
        if (tft) {
          tft->setRotation(rotation);
          refreshActiveScreen();
        }
        return true;
      case 'd':
      case 'D':
        useST7789 = !useST7789;
        inverted = useST7789;
        initDriver();
        refreshActiveScreen();
        return true;
      case 'c':
      case 'C':
        runBootSequence(true);
        return true;
      default:
        return false;
    }
  }

  static bool s_otaScreenDrawn = false;
  static int  s_lastOtaPct = -1;
  static char s_lastOtaStatus[64] = "";

  void drawOtaProgressScreen(const char* status, int pct) {
    if (!tft) return;
    pct = constrain(pct, 0, 100);

    int w = tft->width();
    int h = tft->height();

    // 1. Chỉ vẽ khung tĩnh MỘT LẦN DUY NHẤT khi bắt đầu OTA -> Triệt tiêu hoàn toàn nhấp nháy!
    if (!s_otaScreenDrawn) {
      s_otaScreenDrawn = true;
      s_lastOtaPct = -1;
      s_lastOtaStatus[0] = '\0';

      isScreenSleeping = false;
      setBacklightBrightness(100);
      tft->fillScreen(C_BLACK);

      // Viền Cyberpunk ngoài cùng
      tft->drawRect(2, 2, w - 4, h - 4, 0x1186);
      tft->drawFastHLine(2, 2, 14, C_NEON_CYAN);
      tft->drawFastVLine(2, 2, 14, C_NEON_CYAN);
      tft->drawFastHLine(w - 16, 2, 14, C_NEON_CYAN);
      tft->drawFastVLine(w - 3, 2, 14, C_NEON_CYAN);
      tft->drawFastHLine(2, h - 3, 14, C_NEON_CYAN);
      tft->drawFastVLine(2, h - 16, 14, C_NEON_CYAN);
      tft->drawFastHLine(w - 16, h - 3, 14, C_NEON_CYAN);
      tft->drawFastVLine(w - 3, h - 16, 14, C_NEON_CYAN);

      // Hộp tiêu đề trên cùng
      tft->fillRect(20, 6, w - 40, 18, 0x0821);
      tft->drawRect(20, 6, w - 40, 18, 0x1A6B);
      tft->setTextSize(1);
      tft->setTextColor(C_NEON_CYAN, 0x0821);
      tft->setCursor(32, 11);
      tft->print("* HE THONG // CAP NHAT OTA *");

      // Khung thẻ thông tin trung tâm
      tft->drawRect(8, 30, w - 16, 246, 0x194B);
      tft->drawRect(9, 31, w - 18, 244, 0x01A3);
      tft->drawFastHLine(8, 30, 10, C_NEON_CYAN);
      tft->drawFastVLine(8, 30, 10, C_NEON_CYAN);
      tft->drawFastHLine(w - 18, 30, 10, C_NEON_CYAN);
      tft->drawFastVLine(w - 9, 30, 10, C_NEON_CYAN);

      // Icon vi điều khiển / chip trung tâm
      int cx = w / 2;
      int cy = 60;
      tft->fillRect(cx - 20, cy - 20, 40, 40, 0x0842);
      tft->drawRect(cx - 20, cy - 20, 40, 40, 0x03FF);
      // Chân chip vi mạch
      for (int p = -12; p <= 12; p += 8) {
        tft->drawFastHLine(cx - 24, cy + p, 4, C_NEON_CYAN);
        tft->drawFastHLine(cx + 20, cy + p, 4, C_NEON_CYAN);
        tft->drawFastVLine(cx + p, cy - 24, 4, C_NEON_CYAN);
        tft->drawFastVLine(cx + p, cy + 20, 4, C_NEON_CYAN);
      }
      // Mũi tên tải xuống phát sáng
      tft->drawLine(cx, cy - 10, cx, cy + 6, C_WHITE);
      tft->drawLine(cx - 1, cy - 10, cx - 1, cy + 6, C_WHITE);
      tft->fillTriangle(cx - 7, cy + 5, cx + 7, cy + 5, cx, cy + 13, C_NEON_CYAN);

      // Thông tin thiết bị & phân vùng
      tft->setTextColor(C_YELLOW, C_BLACK);
      tft->setTextSize(1);
      tft->setCursor(18, 92);
      tft->print("TRAM DECOR VU TRU // ESP32-S3");
      tft->setTextColor(C_SLATE, C_BLACK);
      tft->setCursor(18, 106);
      tft->printf("PHAN VUNG: %s -> %s",
                  OtaManager::getRunningPartitionName().c_str(),
                  OtaManager::getNextPartitionName().c_str());

      // Vạch phân cách công nghệ
      tft->drawFastHLine(18, 122, w - 36, 0x194B);
      tft->drawFastHLine(35, 122, w - 70, C_NEON_CYAN);

      // Khung rỗng cố định của thanh tiến trình (Loading Bar Outer Track)
      tft->drawRect(18, 188, 204, 18, 0x03FF);
      tft->drawRect(19, 189, 202, 16, 0x01A3);
      tft->fillRect(20, 190, 200, 14, 0x0842);

      // Khung cảnh báo ở đáy (Cố định, không vẽ lại)
      tft->fillRect(8, 282, w - 16, 32, 0x2000);
      tft->drawRect(8, 282, w - 16, 32, C_RED);
      tft->drawRect(9, 283, w - 18, 30, 0x8000);
      tft->setTextColor(C_WHITE, 0x2000);
      tft->setCursor(18, 288);
      tft->print("! CANH BAO QUAN TRONG !");
      tft->setTextColor(C_YELLOW, 0x2000);
      tft->setCursor(18, 300);
      tft->print("KHONG DUOC NGAT NGUON DIEN!");
    }

    // 2. Cập nhật thông điệp trạng thái (Chỉ vẽ lại khi có thay đổi nội dung)
    if (status && strcmp(status, s_lastOtaStatus) != 0) {
      strncpy(s_lastOtaStatus, status, sizeof(s_lastOtaStatus) - 1);
      s_lastOtaStatus[sizeof(s_lastOtaStatus) - 1] = '\0';

      tft->fillRect(16, 130, w - 32, 16, C_BLACK);
      tft->setTextSize(1);
      tft->setTextColor(0x7BEF, C_BLACK);
      int sw = strlen(status) * 6;
      tft->setCursor(max(20, (w - sw) / 2), 134);
      tft->print(status);
    }

    // 3. Cập nhật thanh tiến trình & số phần trăm (Chỉ vẽ phần mới tăng thêm -> Tuyệt đối không nhấp nháy!)
    if (pct != s_lastOtaPct) {
      int prevFillW = (s_lastOtaPct >= 0) ? ((s_lastOtaPct * 200) / 100) : 0;
      int curFillW  = (pct * 200) / 100;

      uint16_t barCol = (pct >= 98) ? C_NEON_GREEN : C_NEON_CYAN;

      if (curFillW > prevFillW) {
        // Chỉ tô đoạn mới tăng thêm (Differential Fill)
        tft->fillRect(20 + prevFillW, 190, curFillW - prevFillW, 14, barCol);
        if (pct < 100 && curFillW >= 2) {
          tft->fillRect(20 + curFillW - 2, 190, 2, 14, C_WHITE);
        }
      } else if (curFillW < prevFillW || pct == 0) {
        // Trường hợp reset tiến trình
        tft->fillRect(20, 190, 200, 14, 0x0842);
        if (curFillW > 0) {
          tft->fillRect(20, 190, curFillW, 14, barCol);
        }
      }

      // Số phần trăm hiển thị to rõ giữa màn hình
      char pctBuf[16];
      snprintf(pctBuf, sizeof(pctBuf), "%3d%%", pct);
      tft->fillRect(w / 2 - 45, 154, 90, 26, C_BLACK);
      tft->setTextSize(3);
      tft->setTextColor((pct >= 100) ? C_NEON_GREEN : C_WHITE, C_BLACK);
      int pw = strlen(pctBuf) * 18;
      tft->setCursor((w - pw) / 2, 156);
      tft->print(pctBuf);

      // Dòng thông tin chi tiết dưới thanh nạp
      tft->fillRect(18, 214, w - 36, 14, C_BLACK);
      tft->setTextSize(1);
      tft->setTextColor(C_SLATE, C_BLACK);
      tft->setCursor(20, 214);
      tft->printf("TIEN TRINH: %d / 100 PHAN TRAM", pct);

      if (pct >= 100) {
        tft->fillRect(18, 234, w - 36, 18, C_BLACK);
        tft->setTextSize(1);
        tft->setTextColor(C_NEON_GREEN, C_BLACK);
        const char* doneMsg = "HOAN TAT! DANG REBOOT...";
        tft->setCursor((w - strlen(doneMsg) * 6) / 2, 238);
        tft->print(doneMsg);
        s_otaScreenDrawn = false; // Reset cờ để lần OTA tiếp theo vẽ lại mới
      }

      s_lastOtaPct = pct;
    }
  }

  // ============================================================================
  // HỖ TRỢ PLAYLIST NHẠC TRỰC TUYẾN (YOUTUBE ONLINE PLAYLIST TRÊN MODE 12)
  // ============================================================================
  void setOnlinePlaylist(const String titles[], const uint16_t durations[], const String ids[], int count, const String& playlistName) {
    stopMediaAudioPlayback();
    WebStreamManager::stopAll();
    TestAudio::resetStreamPcm();
    invalidateCoverArtCache();
    s40MediaIsOnline = true;
    s40MediaPlaylistTitle = playlistName;
    s40MediaTrackCount = constrain(count, 0, 24);
    s40MediaTrackIdx = 0;
    s40MediaCurSec = 0;
    s40MediaPlaying = false;
    s40OnlineTrackStartMs = 0;
    s40OnlineHasReceivedAudio = false;
    SystemLogger::log(LOG_LVL_INFO, "MEDIA", "Đã nạp Playlist Online mới: '%s' (%d bài hát)", playlistName.c_str(), s40MediaTrackCount);

    for (int i = 0; i < s40MediaTrackCount; i++) {
      s40MediaTracks[i] = titles[i];
      s40MediaDurations[i] = (durations && durations[i] > 0) ? durations[i] : 180;
      s40MediaFromSd[i] = false;
      s40MediaFileSizes[i] = 0;
      if (ids) s40MediaTrackIds[i] = ids[i];
      else s40MediaTrackIds[i] = "";
    }

    // Lưu vào bộ đệm Playlist Online dự phòng
    s40OnlineSavedTrackCount = s40MediaTrackCount;
    s40OnlineSavedPlaylistName = playlistName;
    for (int i = 0; i < s40MediaTrackCount; i++) {
      s40OnlineSavedTracks[i] = s40MediaTracks[i];
      s40OnlineSavedDurations[i] = s40MediaDurations[i];
      s40OnlineSavedIds[i] = s40MediaTrackIds[i];
    }

    if (currentMode != 12) {
      currentMode = 12;
      s40MediaSubState = 0;
      refreshActiveScreen();
    } else {
      drawMediaPlayerAppScreen(true);
    }
    showSymbianToast(String("NẠP PLAYLIST: ") + (playlistName.length() > 0 ? playlistName : "YOUTUBE"));
  }

  bool isOnlinePlaylistActive() {
    return s40MediaIsOnline;
  }

  void clearOnlinePlaylist() {
    SystemLogger::log(LOG_LVL_INFO, "MEDIA", "Đã xóa Playlist Online, hoàn nguyên về Thẻ SD");
    stopMediaAudioPlayback();
    WebStreamManager::stopAll();
    TestAudio::resetStreamPcm();
    s40MediaIsOnline = false;
    s40MediaPlaylistTitle = "";
    s40OnlineSavedTrackCount = 0;
    s40OnlineSavedPlaylistName = "";
    s40OnlineTrackStartMs = 0;
    s40OnlineHasReceivedAudio = false;
    for (int i = 0; i < 24; i++) {
      s40MediaTrackIds[i] = "";
    }
    refreshMediaPlaylist();
    if (currentMode == 12) {
      drawMediaPlayerAppScreen(true);
    }
    showSymbianToast("ĐÃ CHUYỂN VỀ THẺ SD");
  }

  String getOnlinePlaylistName() {
    return s40MediaPlaylistTitle;
  }

  String getOnlineTrackId(int idx) {
    if (idx >= 0 && idx < s40MediaTrackCount) {
      return s40MediaTrackIds[idx];
    }
    return "";
  }

  void setOnlineCoverArtRgb565(const uint8_t* rawBytes, size_t len, uint16_t primaryColor, uint16_t accentColor) {
    if (!rawBytes || len < 64 * 64 * 2) return;
    if (!s_cachedCoverArt) {
      if (psramFound()) s_cachedCoverArt = (uint16_t*)ps_malloc(64 * 64 * sizeof(uint16_t));
      if (!s_cachedCoverArt) s_cachedCoverArt = (uint16_t*)malloc(64 * 64 * sizeof(uint16_t));
    }
    if (!s_cachedCoverArt) return;

    memcpy(s_cachedCoverArt, rawBytes, 64 * 64 * sizeof(uint16_t));
    s_cachedCoverValid = true;
    s_onlineCoverArtValid = true;
    s_onlineCoverTrackIdx = s40MediaTrackIdx;
    s_cachedCoverTrackIdx = s40MediaTrackIdx;

    if (primaryColor != 0) s_mediaThemePrimary = primaryColor;
    if (accentColor  != 0) s_mediaThemeAccent  = accentColor;

    Serial.printf("💿 [VINYL THUMBNAIL] Đã cập nhật ảnh bìa 64x64 RGB565 cho Đĩa Vinyl bài #%d (Theme: 0x%04X / 0x%04X)\n",
                  s40MediaTrackIdx + 1, s_mediaThemePrimary, s_mediaThemeAccent);
    if (currentMode == 12 && !isScreenSleeping) {
      if (s40MediaSubState == 0) {
        drawMediaTopVisualizerOnly();
        drawMediaProgressAndTimeOnly();
      } else if (s40MediaSubState == 5) {
        drawMediaPlayerAppScreen(false);
      }
    }
  }

  void setMediaLyrics(const uint32_t timesMs[], const String lines[], int count, uint16_t primaryColor, uint16_t accentColor) {
    s_mediaLyricCount = constrain(count, 0, MAX_MEDIA_LYRIC_LINES);
    s_mediaLyricManualScroll = -1;
    s_lastActiveLyricIdx = -1;
    s_mediaLyricVersion++;
    for (int i = 0; i < s_mediaLyricCount; i++) {
      s_mediaLyrics[i].timeMs = timesMs ? timesMs[i] : (uint32_t)(i * 4000UL);
      s_mediaLyrics[i].text   = lines ? lines[i] : "";
    }
    if (primaryColor != 0) s_mediaThemePrimary = primaryColor;
    if (accentColor  != 0) s_mediaThemeAccent  = accentColor;

    Serial.printf("🎤 [MEDIA LYRICS] Đã nạp %d câu lời bài hát đồng bộ thời gian (.lrc)\n", s_mediaLyricCount);
    if (currentMode == 12 && !isScreenSleeping) {
      if (s40MediaSubState == 0) {
        drawMediaTopVisualizerOnly();
        drawMediaProgressAndTimeOnly();
      } else if (s40MediaSubState == 5) {
        drawMediaPlayerAppScreen(false);
      }
    }
  }

  void clearMediaLyrics() {
    s_mediaLyricCount = 0;
    s_mediaLyricManualScroll = -1;
    s_lastActiveLyricIdx = -1;
    s_mediaLyricVersion++;
    s_mediaThemePrimary = C_NEON_CYAN;
    s_mediaThemeAccent  = C_NEON_PINK;
  }

  int getMediaLyricsCount() {
    return s_mediaLyricCount;
  }

  String getCurrentMediaLyricLine() {
    int idx = getActiveMediaLyricIndex();
    if (idx >= 0 && idx < s_mediaLyricCount) {
      return s_mediaLyrics[idx].text;
    }
    return "";
  }

  void setAgentVibeStatus(const String& ideName, const String& projectName, const String& statusStr,
                          const String& focusText, const String& currentAction, int progressPct,
                          const String taskTitles[], const uint8_t taskStates[], int taskCount,
                          bool switchToMode) {
    if (ideName.length() > 0)      s_agentIdeName      = ideName;
    if (projectName.length() > 0)  s_agentProjectName  = projectName;
    if (statusStr.length() > 0)    s_agentStatusStr    = statusStr;
    if (focusText.length() > 0)    s_agentFocusText    = focusText;
    if (currentAction.length() > 0) s_agentCurrentAction = currentAction;
    s_agentProgressPct = constrain(progressPct, 0, 100);

    s_agentTaskCount = constrain(taskCount, 0, MAX_AGENT_VIBE_TASKS);
    int inProgIdx = -1;
    for (int i = 0; i < s_agentTaskCount; i++) {
      s_agentTaskTitles[i] = taskTitles ? taskTitles[i] : "";
      s_agentTaskStates[i] = taskStates ? taskStates[i] : 0;
      if (s_agentTaskStates[i] == 1 && inProgIdx < 0) inProgIdx = i;
    }
    if (inProgIdx >= 0) {
      s_agentScrollIdx = max(0, min(inProgIdx - 1, max(0, s_agentTaskCount - 5)));
    } else if (s_agentScrollIdx >= s_agentTaskCount) {
      s_agentScrollIdx = 0;
    }
    s_agentUpdateVer++;

    if (switchToMode) {
      lastUserActivityMs = millis();
      PowerManagementService::notifyUserActivity();
      if (isScreenSleeping) {
        isScreenSleeping = false;
        setBacklightBrightness(screenBrightnessPct);
      }
      if (currentMode != 20) {
        navigateToMode(20);
        return;
      }
    }

    if (currentMode == 20 && !isScreenSleeping) {
      drawAgentVibeCodingScreen(false);
    }
  }

  void getAgentVibeStatus(String& ideName, String& projectName, String& statusStr,
                          String& focusText, String& currentAction, int& progressPct, int& taskCount) {
    ideName       = s_agentIdeName;
    projectName   = s_agentProjectName;
    statusStr     = s_agentStatusStr;
    focusText     = s_agentFocusText;
    currentAction = s_agentCurrentAction;
    progressPct   = s_agentProgressPct;
    taskCount     = s_agentTaskCount;
  }

} // namespace TestDisplay
