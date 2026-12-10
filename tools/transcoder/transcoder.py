#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Trạm Chuyển Mã Đa Phương Tiện (PC Transcoder) cho ESP32-S3 Trạm Decor Vũ Trụ
----------------------------------------------------------------------------
Chức năng:
  - Nhận link YouTube, TikTok, Facebook, Twitch hoặc video web / tệp cục bộ.
  - Tự động phân tích stream qua yt-dlp (hỗ trợ JS runtime Node.js).
  - Sử dụng FFmpeg chuyển mã tức thời (Realtime Transcode):
      + Video: MJPEG 240x240 hoặc 240x320 (Chất lượng 70, 15 FPS)
      + Audio: PCM 16-bit Mono 16,000 Hz
  - Stream mượt mà qua mạng cục bộ (LAN) xuống ESP32-S3:
      + Đẩy audio chunk ưu tiên vào Ring Buffer PSRAM (Core 0 I2S MAX98357A)
      + Đẩy video frame vào Core 1 (ST7789 TJpg_Decoder)
  - Cung cấp giao diện Web Control Dashboard hiện đại tại http://localhost:5050
"""

import os
import sys
import time
import json
import socket
import logging
import threading
import subprocess
import re
import urllib.parse
from pathlib import Path
from flask import Flask, request, jsonify, Response, render_template_string


def _win_no_window_kwargs() -> dict:
    """An cua so CMD khi goi ffmpeg/yt-dlp/node trong ban dong goi --noconsole tren Windows."""
    if sys.platform != "win32":
        return {}
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = subprocess.SW_HIDE
    return {
        "creationflags": subprocess.CREATE_NO_WINDOW,
        "startupinfo": si,
    }


def _sync_volume_to_esp32(esp_ip: str, vol: int) -> None:
    """Dong bo am luong loa (0-100%) xuong ESP32 qua /api/media/control khong chan luong chinh."""
    ip = (esp_ip or "").strip()
    if not ip or ip == "0.0.0.0":
        return
    v = max(0, min(100, int(vol)))

    def _push():
        try:
            import urllib.request
            req = urllib.request.Request(
                f"http://{ip}/api/media/control",
                data=json.dumps({"action": "volume", "value": v}).encode("utf-8"),
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            with urllib.request.urlopen(req, timeout=1.8) as resp:
                resp.read()
        except Exception as e:
            logger.debug(f"Khong the dong bo am luong xuong ESP32 ({ip}): {e}")

    threading.Thread(target=_push, daemon=True).start()

# Đảm bảo Windows console in tiếng Việt UTF-8 không bị lỗi charmap
if sys.platform == "win32":
    try:
        sys.stdout.reconfigure(encoding='utf-8')
        sys.stderr.reconfigure(encoding='utf-8')
    except Exception:
        pass

# Cấu hình logging
logging.basicConfig(
    level=logging.INFO,
    format='%(asctime)s [%(levelname)s] %(message)s',
    datefmt='%H:%M:%S'
)
logger = logging.getLogger("Transcoder")

# Đường dẫn thư mục và cấu hình
SCRIPT_DIR = Path(sys.executable).resolve().parent if getattr(sys, 'frozen', False) else Path(__file__).resolve().parent
COMPANION_DIR = SCRIPT_DIR.parent / "companion"
if str(COMPANION_DIR) not in sys.path and COMPANION_DIR.exists():
    sys.path.insert(0, str(COMPANION_DIR))

try:
    from zingmp3_helper import zing_client, push_track_metadata_to_esp32
    HAS_ZING_HELPER = True
except Exception as _ze:
    logger.warning(f"Chưa nạp zingmp3_helper: {_ze}")
    HAS_ZING_HELPER = False
CONFIG_FILE = SCRIPT_DIR / "transcoder_config.json"

def load_config():
    defaults = {
        "esp_ip": "192.168.4.1",
        "fps": 20,
        "quality": 5,           # FFmpeg q:v (2-31, 5 tương đương ~75% quality)
        "resolution": "240x240",# 240x240 hoặc 240x320
        "volume": 100,          # 0 - 100%
        "last_url": ""
    }
    if CONFIG_FILE.exists():
        try:
            with open(CONFIG_FILE, "r", encoding="utf-8") as f:
                data = json.load(f)
                defaults.update(data)
        except Exception as e:
            logger.warning(f"Lỗi đọc config: {e}")
    return defaults

def save_config(cfg):
    try:
        with open(CONFIG_FILE, "w", encoding="utf-8") as f:
            json.dump(cfg, f, indent=2, ensure_ascii=False)
    except Exception as e:
        logger.warning(f"Lỗi ghi config: {e}")

# Tìm kiếm binary FFmpeg và Node.js
def find_ffmpeg():
    # 0. Thử ngay thư mục cạnh file .exe hoặc script
    app_dir = os.path.dirname(sys.executable) if getattr(sys, 'frozen', False) else os.path.dirname(os.path.abspath(__file__))
    local_ffmpeg = os.path.join(app_dir, "ffmpeg.exe")
    if os.path.exists(local_ffmpeg):
        return local_ffmpeg

    # 1. Thử từ imageio_ffmpeg
    try:
        import imageio_ffmpeg
        exe = imageio_ffmpeg.get_ffmpeg_exe()
        if os.path.exists(exe):
            return exe
    except Exception:
        pass

    # 2. Thử đường dẫn mặc định đã tìm thấy trên máy
    known_path = r"C:\Users\admin\AppData\Roaming\Python\Python314\site-packages\imageio_ffmpeg\binaries\ffmpeg-win-x86_64-v7.1.exe"
    if os.path.exists(known_path):
        return known_path

    # 3. Thử lệnh hệ thống
    import shutil
    sys_exe = shutil.which("ffmpeg")
    if sys_exe:
        return sys_exe

    return "ffmpeg"

def find_node():
    default_node = r"C:\Program Files\nodejs\node.exe"
    if os.path.exists(default_node):
        return default_node
    import shutil
    sys_node = shutil.which("node")
    if sys_node:
        return sys_node
    return None

def find_yt_dlp_cmd():
    app_dir = os.path.dirname(sys.executable) if getattr(sys, 'frozen', False) else os.path.dirname(os.path.abspath(__file__))
    local_ytdlp = os.path.join(app_dir, "yt-dlp.exe")
    if os.path.exists(local_ytdlp):
        return [local_ytdlp]

    import shutil
    sys_ytdlp = shutil.which("yt-dlp")
    if sys_ytdlp:
        return [sys_ytdlp]
    default_ytdlp = r"C:\Users\admin\AppData\Roaming\Python\Python314\Scripts\yt-dlp.exe"
    if os.path.exists(default_ytdlp):
        return [default_ytdlp]
    scripts_ytdlp = os.path.join(os.path.dirname(sys.executable), "Scripts", "yt-dlp.exe")
    if os.path.exists(scripts_ytdlp):
        return [scripts_ytdlp]
    return [sys.executable, "-m", "yt_dlp"]

FFMPEG_EXE = find_ffmpeg()
NODE_EXE = find_node()
YT_DLP_CMD = find_yt_dlp_cmd()

logger.info(f"FFmpeg binary: {FFMPEG_EXE}")
logger.info(f"Node.js binary: {NODE_EXE}")
logger.info(f"yt-dlp command: {' '.join(YT_DLP_CMD)}")

def parse_youtube_playlist(url, max_tracks=24):
    """Trích xuất danh sách bài hát trong YouTube Playlist (dạng flat, không tải stream ngay)"""
    url = url.strip()
    if not url:
        raise ValueError("URL playlist rỗng")

    cmd = list(YT_DLP_CMD) + [
        "--flat-playlist",
        "-J",
        "--no-check-certificates",
        "--playlist-end", str(max_tracks),
        url
    ]
    if NODE_EXE:
        cmd[len(YT_DLP_CMD):len(YT_DLP_CMD)] = ["--js-runtimes", f"node:{NODE_EXE}"]

    logger.info(f"Đang đọc danh sách bài hát YouTube Playlist qua yt-dlp: {url}")
    res = subprocess.run(cmd, capture_output=True, text=True, timeout=30, **_win_no_window_kwargs())
    if res.returncode != 0:
        err = res.stderr or res.stdout or ""
        if "The playlist does not exist" in err:
            raise RuntimeError("Danh sách phát không tồn tại hoặc đang ở chế độ Riêng tư (Private). Vui lòng đổi sang Công khai (Public) hoặc Không công khai (Unlisted).")
        raise RuntimeError(f"Lỗi đọc link YouTube: {err[:200]}")

    data = json.loads(res.stdout)
    playlist_title = data.get("title") or "YouTube Playlist"
    entries = data.get("entries")
    if entries is None and data.get("id"):
        entries = [data]
    entries = entries or []

    # Trích xuất ảnh bìa của toàn bộ Playlist (chọn thumbnail nét nhất)
    playlist_thumb = data.get("thumbnail") or ""
    if not playlist_thumb and data.get("thumbnails"):
        playlist_thumb = data["thumbnails"][-1].get("url", "")

    tracks = []
    for idx, entry in enumerate(entries[:max_tracks]):
        vid_id = entry.get("id") or ""
        v_title = entry.get("title") or f"Bài hát {idx + 1}"
        v_duration = int(entry.get("duration") or 180)
        v_url = entry.get("url") or f"https://www.youtube.com/watch?v={vid_id}"
        if not v_url.startswith("http"):
            v_url = f"https://www.youtube.com/watch?v={v_url}"

        # Ảnh thumbnail của từng bài hát
        t_thumb = entry.get("thumbnail") or ""
        if not t_thumb and entry.get("thumbnails"):
            t_thumb = entry["thumbnails"][-1].get("url", "")
        if not t_thumb and vid_id:
            t_thumb = f"https://i.ytimg.com/vi/{vid_id}/hqdefault.jpg"

        mins = v_duration // 60
        secs = v_duration % 60
        dur_str = f"{mins}:{secs:02d}"

        tracks.append({
            "id": vid_id,
            "title": v_title,
            "duration": v_duration,
            "duration_str": dur_str,
            "url": v_url,
            "thumbnail": t_thumb
        })

    # Nếu playlist chưa có ảnh bìa riêng, lấy thumbnail của bài hát đầu tiên làm ảnh bìa
    if not playlist_thumb and tracks:
        playlist_thumb = tracks[0].get("thumbnail", "")

    logger.info(f"Đã trích xuất thành công {len(tracks)} bài hát từ Playlist '{playlist_title}' (Bìa: {'Có' if playlist_thumb else 'Không'})")
    return {
        "playlist_name": playlist_title,
        "playlist_url": url,
        "cover_url": playlist_thumb,
        "total_tracks": len(tracks),
        "tracks": tracks
    }

# ============================================================================
#               LỚP QUẢN LÝ TRANSCODER & STREAM ENGINE
# ============================================================================
class StreamSession:
    def __init__(self):
        self.lock = threading.RLock()
        self.is_running = False
        self.is_paused = False
        self.audio_only = False
        self.current_url = ""
        self.video_title = ""
        self.thumbnail_url = ""
        self.duration = 0
        self.esp_ip = "192.168.1.82"
        self.fps = 15
        self.resolution = "240x240"
        self.volume = 100

        # Tiến trình FFmpeg
        self.proc_video = None
        self.proc_audio = None

        # Tiểu trình stream
        self.thread_video = None
        self.thread_audio = None
        self.thread_sender = None
        self.packet_queue = None

        # Thống kê
        self.video_frames_sent = 0
        self.audio_chunks_sent = 0
        self.audio_bytes_sent = 0
        self.audio_pts = 0.0
        self.audio_read_pts = 0.0
        self.video_read_pts = 0.0
        self.first_audio_ready = False
        self.first_video_ready = False
        self.has_audio = False
        self.has_video = False
        self.video_frames_decoded = 0
        self.video_frames_dropped = 0
        self.start_time = 0
        self.last_frame_jpeg = None
        self.current_live_fps = 0.0
        self.frame_cond = threading.Condition()

    def parse_media_url(self, url, audio_only=False):
        """Phân tích link YouTube hoặc web link để lấy stream direct URLs"""
        url = url.strip()
        if not url:
            raise ValueError("URL rỗng")

        # 1. Nếu là tệp cục bộ có thật trên máy tính
        if os.path.isfile(url):
            return {
                "title": os.path.basename(url),
                "is_local": True,
                "video_url": url if not audio_only else "",
                "audio_url": url,
                "thumbnail": "",
                "duration": 0
            }

        # 1B. Nếu là đường link trực tiếp tới tệp video/âm thanh trên mạng (MP4, M3U8, MKV, MP3, WAV, hoặc CDN Zing MP3 zmdcdn.me)
        clean_url = url.split("?")[0].lower()
        if any(clean_url.endswith(ext) for ext in [".mp4", ".m3u8", ".mkv", ".webm", ".avi", ".mov", ".flv", ".ts", ".mp3", ".wav"]) or "zmdcdn.me/" in clean_url:
            title = url.split("?")[0].split("/")[-1] or ("Audio Stream" if audio_only else "Video Stream")
            logger.info(f"Phát hiện URL luồng tệp trực tiếp: {url}")
            return {
                "title": title,
                "is_local": False,
                "video_url": url if not audio_only else "",
                "audio_url": url,
                "thumbnail": "",
                "duration": 0
            }

        # 1C. Nếu là mã bài hát Zing MP3 ("zingmp3:<encodeId>") hoặc link zingmp3.vn/bai-hat/...
        if url.startswith("zingmp3:") or "zingmp3.vn/" in url:
            song_id = ""
            if url.startswith("zingmp3:"):
                song_id = url.split(":", 1)[1].strip()
            else:
                m_z = re.search(r"/([A-Za-z0-9]{8,14})\.html", url)
                if m_z:
                    song_id = m_z.group(1)
            if song_id and HAS_ZING_HELPER:
                z_stream = zing_client.get_stream_url(song_id)
                z_info = zing_client.get_song_info(song_id)
                if z_stream:
                    logger.info(f"🎵 [ZING MP3] Đã lấy direct stream MP3 cho ID={song_id}: {z_stream[:80]}...")
                    return {
                        "title": z_info.get("title") or f"ZingMP3 {song_id}",
                        "is_local": False,
                        "video_url": "",
                        "audio_url": z_stream,
                        "thumbnail": z_info.get("thumbnail", ""),
                        "duration": z_info.get("duration", 200)
                    }

        # 2. Sử dụng yt-dlp để trích xuất đồng thời Metadata và Direct Stream URLs trong 1 lượt gọi
        title = "Audio Stream" if audio_only else "Video Stream"
        thumbnail = ""
        duration = 0

        fmt = "ba/b" if audio_only else "bv*[height<=480]+ba/b[height<=480]/b"
        cmd_stream = list(YT_DLP_CMD) + [
            "--no-playlist",
            "--no-check-certificates",
            "-f", fmt,
            "--print", "%(title)s",
            "--print", "%(thumbnail)s",
            "--print", "%(duration)s",
            "-g",
            url
        ]
        if NODE_EXE:
            cmd_stream[len(YT_DLP_CMD):len(YT_DLP_CMD)] = ["--js-runtimes", f"node:{NODE_EXE}"]

        logger.info(f"Đang phân tích & trích xuất direct media stream qua yt-dlp (audio_only={audio_only}): {url}")
        res_stream = subprocess.run(cmd_stream, capture_output=True, text=True, timeout=25, **_win_no_window_kwargs())
        if res_stream.returncode != 0:
            # Fallback an toàn (tránh cờ -f best gây cảnh báo/lỗi trên một số phiên bản yt-dlp)
            cmd_fallback = list(YT_DLP_CMD) + ["--no-playlist", "-f", "b/bv*+ba", "--print", "%(title)s", "-g", url]
            res_stream = subprocess.run(cmd_fallback, capture_output=True, text=True, timeout=20, **_win_no_window_kwargs())
            if res_stream.returncode != 0:
                err_msg = res_stream.stderr or res_stream.stdout or "Không rõ lỗi"
                raise RuntimeError(f"yt-dlp không thể trích xuất stream: {err_msg[:200]}")

        lines = [l.strip() for l in res_stream.stdout.splitlines() if l.strip()]
        http_urls = [l for l in lines if l.startswith("http")]
        non_http = [l for l in lines if not l.startswith("http")]

        if len(non_http) >= 1:
            title = non_http[0]
        if len(non_http) >= 2 and non_http[1].isdigit():
            duration = int(non_http[1])

        media_urls = []
        for u in http_urls:
            if any(ext in u.lower() for ext in [".jpg", ".jpeg", ".webp", ".png"]):
                thumbnail = u
            else:
                media_urls.append(u)

        if not media_urls:
            media_urls = http_urls

        if audio_only:
            v_url = ""
            a_url = media_urls[-1] if media_urls else ""
        elif len(media_urls) >= 2:
            v_url = media_urls[0]
            a_url = media_urls[1]
        elif len(media_urls) >= 1:
            v_url = media_urls[0]
            a_url = media_urls[0]
        else:
            raise RuntimeError("yt-dlp không tìm thấy direct media stream nào")

        logger.info(f"Đã trích xuất thành công: Audio URL ({len(a_url)} ký tự), Video URL ({len(v_url)} ký tự)")
        return {
            "title": title,
            "is_local": False,
            "video_url": v_url,
            "audio_url": a_url,
            "thumbnail": thumbnail,
            "duration": duration
        }

    def start(self, url, esp_ip, fps=15, resolution="240x240", volume=100, audio_only=False):
        with self.lock:
            self.stop_locked()

            self.esp_ip = esp_ip
            self.fps = max(1, min(30, int(fps)))
            fps = self.fps
            self.resolution = resolution
            self.volume = max(0, min(100, volume))
            _sync_volume_to_esp32(self.esp_ip, self.volume)
            self.current_url = url
            self.audio_only = audio_only

            # 1. Phân tích link
            media_info = self.parse_media_url(url, audio_only=audio_only)
            self.video_title = media_info["title"]
            self.thumbnail_url = media_info["thumbnail"]
            self.duration = media_info["duration"]

            v_url = media_info["video_url"]
            a_url = media_info["audio_url"]

            logger.info(f"Bắt đầu Transcode & Stream (Audio-only={audio_only}): \"{self.video_title}\" xuống ESP32 ({self.esp_ip})")

            def get_net_opts(u):
                if u.startswith("http://") or u.startswith("https://"):
                    return [
                        "-reconnect", "1", "-reconnect_at_eof", "1", "-reconnect_streamed", "1", "-reconnect_delay_max", "5",
                        "-user_agent", "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/145.0.0.0 Safari/537.36",
                        "-headers", "Sec-Fetch-Mode: navigate\r\n"
                    ]
                return []

            if not audio_only:
                # 2. Xây dựng Video Filter cho FFmpeg
                if resolution == "240x320":
                    vf = "scale=240:320:force_original_aspect_ratio=decrease,pad=240:320:(ow-iw)/2:(oh-ih)/2:black,format=yuvj420p"
                elif resolution == "crop240":
                    vf = "scale=240:240:force_original_aspect_ratio=increase,crop=240:240,format=yuvj420p"
                else:
                    vf = "scale=240:240:force_original_aspect_ratio=decrease,pad=240:240:(ow-iw)/2:(oh-ih)/2:black,format=yuvj420p"

                q_val = "11" if fps > 20 else "9"
                v_cmd = [
                    FFMPEG_EXE, "-hide_banner", "-loglevel", "warning",
                    "-fflags", "nobuffer", "-flags", "low_delay"
                ] + get_net_opts(v_url) + [
                    "-i", v_url,
                    "-an",
                    "-vf", vf,
                    "-r", str(fps),
                    "-q:v", q_val,
                    "-f", "image2pipe", "-vcodec", "mjpeg", "pipe:1"
                ]
                self.proc_video = subprocess.Popen(v_cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=65536, **_win_no_window_kwargs())
                self.has_video = True
            else:
                self.proc_video = None
                self.has_video = False

            # 4. Khởi tạo tiến trình FFmpeg Audio (PCM 16-bit Mono 16000Hz, không dùng -re)
            a_cmd = [
                FFMPEG_EXE, "-hide_banner", "-loglevel", "warning"
            ] + get_net_opts(a_url) + [
                "-i", a_url,
                "-vn",
                "-acodec", "pcm_s16le",
                "-ar", "16000",
                "-ac", "1",
                "-f", "s16le", "pipe:1"
            ]

            self.proc_audio = subprocess.Popen(a_cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=32768, **_win_no_window_kwargs())
            self.has_audio = (self.proc_audio is not None)

            self.is_running = True
            self.is_paused = False
            self.video_frames_sent = 0
            self.audio_chunks_sent = 0
            self.audio_bytes_sent = 0
            self.audio_pts = 0.0
            self.audio_read_pts = 0.0
            self.video_read_pts = 0.0
            self.first_audio_ready = False
            self.first_video_ready = False
            self.video_frames_decoded = 0
            self.video_frames_dropped = 0
            self.start_time = time.time()

            # 5. Kích hoạt chế độ Stream trên ESP32 CHỈ KHI CÓ VIDEO (Mode 17)
            # Khi audio_only (YouTube Music Mode 12), KHÔNG chuyển sang Mode 17 để giữ nguyên giao diện Nokia S40!
            if not audio_only:
                self._notify_esp_stream_mode()

            # 6. Khởi động Hàng đợi Ghép kênh và Worker Threads
            import queue
            self.packet_queue = queue.PriorityQueue(maxsize=120)
            self.thread_audio = threading.Thread(target=self._audio_worker, daemon=True)
            self.thread_audio.start()

            if not audio_only:
                self.thread_video = threading.Thread(target=self._video_worker, daemon=True)
                self.thread_video.start()

            self.thread_sender = threading.Thread(target=self._sender_worker, daemon=True)
            self.thread_sender.start()

            return {
                "status": "ok",
                "title": self.video_title,
                "fps": self.fps if not audio_only else 0,
                "resolution": self.resolution if not audio_only else "audio-only",
                "audio_only": audio_only,
                "esp_ip": self.esp_ip
            }

    def _notify_esp_stream_mode(self):
        """Báo cho ESP32 chuyển màn hình sang chế độ Stream Mode (Mode 17)"""
        try:
            import requests
            requests.post(
                f"http://{self.esp_ip}/api/screen/state",
                json={"mode": "stream"},
                timeout=1.0
            )
        except Exception:
            pass

    def _audio_worker(self):
        """Đọc raw PCM 16kHz từ FFmpeg pipe, gán PTS và nạp vào PriorityQueue (Audio-Paced)"""
        CHUNK_BYTES = 1024 # 512 mẫu 16-bit = 32ms @ 16kHz
        audio_bytes = 0
        seq = 0

        logger.info("Khởi chạy luồng Audio Reader...")
        while self.is_running:
            try:
                # Nếu video reader chưa sẵn sàng, audio chỉ nạp tối đa 1.0 giây
                if self.has_video and not self.first_video_ready:
                    if (audio_bytes / 32000.0) >= 1.0:
                        time.sleep(0.015)
                        continue

                # Pacing: Không để audio đi trước video quá 600ms
                if self.has_video and self.first_video_ready:
                    current_audio_sec = audio_bytes / 32000.0
                    if current_audio_sec > self.video_read_pts + 0.6:
                        time.sleep(0.015)
                        continue

                raw_chunk = self.proc_audio.stdout.read(CHUNK_BYTES)
                if not raw_chunk:
                    err = self.proc_audio.stderr.read().decode('utf-8', errors='ignore') if (self.proc_audio and self.proc_audio.stderr) else ""
                    if err.strip():
                        logger.error(f"FFmpeg Audio lỗi: {err.strip()[:300]}")
                    else:
                        logger.info("Luồng Audio hoàn tất (EOF)")
                    break

                if self.volume != 100:
                    import array
                    samples = array.array('h', raw_chunk)
                    vol_scale = self.volume / 100.0
                    for i in range(len(samples)):
                        samples[i] = int(samples[i] * vol_scale)
                    raw_chunk = samples.tobytes()

                pts_ms = (audio_bytes / 32000.0) * 1000.0
                audio_bytes += len(raw_chunk)
                self.audio_read_pts = audio_bytes / 32000.0
                self.first_audio_ready = True
                seq = (seq + 1) & 0xFFFF

                # Đưa vào priority queue: (pts_ms, seq, type=1, payload)
                while self.is_running:
                    try:
                        self.packet_queue.put((pts_ms, seq, 1, raw_chunk), timeout=0.1)
                        break
                    except Exception:
                        continue

            except Exception as e:
                logger.error(f"Lỗi trong Audio Reader: {e}")
                break
        logger.info("Kết thúc luồng Audio Reader")

    def _video_worker(self):
        """Bóc tách từng frame JPEG từ FFmpeg pipe, gán PTS và nạp vào PriorityQueue (Audio-Paced)"""
        raw_stream = bytearray()
        frame_idx = 0
        target_fps = float(self.fps)
        seq = 10000

        logger.info(f"Khởi chạy luồng Video Reader (MJPEG @ {self.fps} FPS)...")
        while self.is_running:
            try:
                # Nếu audio reader chưa sẵn sàng, video chỉ nạp tối đa 15 frames (~1.0s)
                if self.has_audio and not self.first_audio_ready:
                    if frame_idx >= 15:
                        time.sleep(0.015)
                        continue

                # Pacing: Không để video đi trước audio quá 400ms
                if self.has_audio and self.first_audio_ready:
                    current_video_sec = frame_idx / target_fps
                    if current_video_sec > self.audio_read_pts + 0.4:
                        time.sleep(0.015)
                        continue

                chunk = self.proc_video.stdout.read(8192)
                if not chunk:
                    err = self.proc_video.stderr.read().decode('utf-8', errors='ignore') if (self.proc_video and self.proc_video.stderr) else ""
                    if err.strip():
                        logger.error(f"FFmpeg Video lỗi: {err.strip()[:300]}")
                    else:
                        logger.info("Luồng Video hoàn tất (EOF)")
                    break
                raw_stream.extend(chunk)

                while True:
                    soi = raw_stream.find(b'\xff\xd8')
                    if soi == -1:
                        if len(raw_stream) > 262144:
                            raw_stream.clear()
                        break
                    eoi = raw_stream.find(b'\xff\xd9', soi + 2)
                    if eoi == -1:
                        break

                    frame_bytes = bytes(raw_stream[soi : eoi + 2])
                    del raw_stream[: eoi + 2]

                    pts_ms = (frame_idx / target_fps) * 1000.0
                    frame_idx += 1
                    self.video_read_pts = frame_idx / target_fps
                    self.first_video_ready = True
                    seq = (seq + 1) & 0xFFFF

                    with self.frame_cond:
                        self.last_frame_jpeg = frame_bytes
                        self.frame_cond.notify_all()

                    try:
                        self.packet_queue.put((pts_ms, seq, 2, frame_bytes), timeout=0.05)
                    except Exception:
                        self.video_frames_dropped += 1

            except Exception as e:
                logger.error(f"Lỗi trong Video Reader: {e}")
                break
        logger.info("Kết thúc luồng Video Reader")

    def _sender_worker(self):
        """Ghép kênh phát luồng SSUP qua 1 kết nối TCP duy nhất tới Port 12345 (Burst Prebuffer + Realtime Pacing)"""
        import struct
        import socket
        import queue

        tcp_sock = None
        def connect_sock():
            nonlocal tcp_sock
            if tcp_sock is not None:
                return tcp_sock
            try:
                s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                s.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 65536)
                s.settimeout(2.5)
                s.connect((self.esp_ip, 12345))
                tcp_sock = s
                logger.info(f"⚡ [SSUP UNIFIED] Đã kết nối TCP thành công tới ESP32 (Port 12345): {self.esp_ip}")
                return tcp_sock
            except Exception as e:
                logger.warning(f"Chưa thể kết nối tới {self.esp_ip}:12345 ({e}), đang thử lại...")
                tcp_sock = None
                return None

        for _ in range(15):
            if not self.is_running:
                return
            if connect_sock():
                break
            time.sleep(0.3)

        if not tcp_sock:
            logger.error("❌ Không thể kết nối tới ESP32 sau 15 lần thử. Dừng stream.")
            self.stop()
            return

        # ---------------- GIAI ĐOẠN 0: GỬI LỆNH SYNC/RESET VÀ CHỜ CẢ 2 LUỒNG SẴN SÀNG ----------------
        try:
            # Gửi gói Type 3 (SYNC RESET) để ESP32 xóa sạch hàng đợi cũ
            sync_hdr = struct.pack("!4sBBHII", b"USP1", 3, 0, 0, 0, 0)
            tcp_sock.sendall(sync_hdr)
        except Exception as e:
            logger.warning(f"Không thể gửi Sync packet: {e}")

        # Chờ cả video và audio nạp frame đầu tiên vào queue (hoặc timeout 4s)
        wait_start = time.time()
        while self.is_running:
            v_ok = (not self.has_video) or self.first_video_ready
            a_ok = (not self.has_audio) or self.first_audio_ready
            if v_ok and a_ok:
                break
            if time.time() - wait_start > 4.0:
                break
            time.sleep(0.02)

        # ---------------- GIAI ĐOẠN 1: BURST PREBUFFERING ----------------
        burst_frames = 0
        burst_audio_bytes = 0
        PREBUFFER_TARGET_PTS_MS = 1200.0 # Bơm trước 1.2s cả video và audio

        logger.info(f"🚀 [SSUP] Bắt đầu xả Burst Prebuffer ({PREBUFFER_TARGET_PTS_MS}ms) để nạp đầy PSRAM...")
        last_item_pts = 0.0
        while self.is_running:
            try:
                item = self.packet_queue.get(timeout=0.3)
            except queue.Empty:
                video_alive = (self.proc_video is not None and self.proc_video.poll() is None)
                audio_alive = (self.proc_audio is not None and self.proc_audio.poll() is None)
                if not (video_alive or audio_alive):
                    break
                continue

            pts_ms, seq, pkt_type, payload = item
            last_item_pts = pts_ms
            if pkt_type == 2:
                burst_frames += 1
            elif pkt_type == 1:
                burst_audio_bytes += len(payload)
                self.audio_pts = pts_ms / 1000.0

            hdr = struct.pack("!4sBBHII", b"USP1", pkt_type, 0, seq & 0xFFFF, int(pts_ms) & 0xFFFFFFFF, len(payload))
            try:
                tcp_sock.sendall(hdr + payload)
            except Exception as e:
                logger.error(f"Lỗi gửi socket trong giai đoạn prebuffer: {e}")
                tcp_sock = None
                break

            if pkt_type == 2:
                self.video_frames_sent += 1
            elif pkt_type == 1:
                self.audio_chunks_sent += 1
                self.audio_bytes_sent += len(payload)

            if pts_ms >= PREBUFFER_TARGET_PTS_MS:
                break

        logger.info(f"✅ [SSUP] Xong Burst Prebuffer! ({burst_frames} frames, {burst_audio_bytes} bytes). Bắt đầu Realtime Pacing!")

        # ---------------- GIAI ĐOẠN 2: REALTIME PACING ----------------
        start_wall_time = time.time()
        start_pts_ms = last_item_pts
        fps_frame_count = 0
        fps_timer = time.time()

        while self.is_running:
            if self.is_paused:
                time.sleep(0.05)
                start_wall_time = time.time() - ((last_item_pts - start_pts_ms) / 1000.0)
                continue

            try:
                item = self.packet_queue.get(timeout=0.2)
            except queue.Empty:
                video_done = (self.proc_video is None) or (self.proc_video.poll() is not None)
                audio_done = (self.proc_audio is None) or (self.proc_audio.poll() is not None)
                if video_done and audio_done:
                    logger.info("Toàn bộ tiến trình FFmpeg đã hoàn tất và hàng đợi đã rỗng.")
                    break
                continue

            pts_ms, seq, pkt_type, payload = item
            last_item_pts = pts_ms

            now = time.time()
            elapsed_ms = (now - start_wall_time) * 1000.0
            target_rel_pts = pts_ms - start_pts_ms

            if target_rel_pts > elapsed_ms:
                delay_sec = (target_rel_pts - elapsed_ms) / 1000.0
                if delay_sec > 0.001:
                    time.sleep(min(delay_sec, 0.05))

            hdr = struct.pack("!4sBBHII", b"USP1", pkt_type, 0, seq & 0xFFFF, int(pts_ms) & 0xFFFFFFFF, len(payload))

            sent = False
            for retry in range(2):
                if not tcp_sock:
                    tcp_sock = connect_sock()
                    if tcp_sock:
                        try:
                            re_sync = struct.pack("!4sBBHII", b"USP1", 3, 0, 0, int(pts_ms) & 0xFFFFFFFF, 0)
                            tcp_sock.sendall(re_sync)
                            start_wall_time = time.time()
                            start_pts_ms = pts_ms
                        except Exception:
                            pass
                if tcp_sock:
                    try:
                        tcp_sock.sendall(hdr + payload)
                        sent = True
                        break
                    except Exception as err:
                        logger.warning(f"Lỗi gửi TCP SSUP ({err}), đóng socket để kết nối lại...")
                        try:
                            tcp_sock.shutdown(socket.SHUT_RDWR)
                        except Exception:
                            pass
                        try:
                            tcp_sock.close()
                        except Exception:
                            pass
                        tcp_sock = None
                        time.sleep(0.1)

            if not sent:
                if pkt_type == 2:
                    self.video_frames_dropped += 1
            else:
                if pkt_type == 2:
                    self.video_frames_sent += 1
                    fps_frame_count += 1
                elif pkt_type == 1:
                    self.audio_chunks_sent += 1
                    self.audio_bytes_sent += len(payload)
                    self.audio_pts = pts_ms / 1000.0

            if time.time() - fps_timer >= 1.0:
                self.current_live_fps = round(fps_frame_count / (time.time() - fps_timer), 1)
                fps_frame_count = 0
                fps_timer = time.time()

        if tcp_sock:
            try:
                end_hdr = struct.pack("!4sBBHII", b"USP1", 4, 0, 0, 0, 0)
                tcp_sock.sendall(end_hdr)
                time.sleep(0.1)
                tcp_sock.close()
            except Exception:
                pass

        logger.info("Kết thúc luồng Sender Worker SSUP")
        if self.is_running:
            self.stop()

    def pause(self):
        with self.lock:
            self.is_paused = not self.is_paused
            return {"status": "ok", "paused": self.is_paused}

    def set_volume(self, vol, esp_ip=None):
        self.volume = max(0, min(100, int(vol)))
        cfg = load_config()
        cfg["volume"] = self.volume
        save_config(cfg)
        target_ip = (esp_ip or self.esp_ip or cfg.get("esp_ip") or "").strip()
        if target_ip:
            _sync_volume_to_esp32(target_ip, self.volume)
        return {"status": "ok", "volume": self.volume}

    def stop_locked(self):
        self.is_running = False
        self.is_paused = False
        with self.frame_cond:
            self.last_frame_jpeg = None
            self.frame_cond.notify_all()

        if self.proc_video:
            try:
                self.proc_video.kill()
            except Exception:
                pass
            self.proc_video = None

        if self.proc_audio:
            try:
                self.proc_audio.kill()
            except Exception:
                pass
            self.proc_audio = None

        if self.packet_queue:
            try:
                while not self.packet_queue.empty():
                    self.packet_queue.get_nowait()
            except Exception:
                pass

        # Chờ các worker kết thúc gửi gói mạng đang dở trước khi gửi tín hiệu STOP
        time.sleep(0.08)

        # Báo cho ESP32 dừng stream
        try:
            import requests
            target = self.esp_ip if (self.esp_ip and self.esp_ip != "127.0.0.1") else "192.168.1.82"
            requests.post(f"http://{target}/api/stream/stop", timeout=1.0)
        except Exception:
            pass

    def stop(self):
        with self.lock:
            self.stop_locked()
            logger.info("Đã dừng toàn bộ luồng Transcoder.")
            return {"status": "ok", "stopped": True}

    def get_status(self):
        elapsed = int(time.time() - self.start_time) if (self.is_running and self.start_time > 0) else 0
        mins = elapsed // 60
        secs = elapsed % 60
        return {
            "running": self.is_running,
            "paused": self.is_paused,
            "audio_only": getattr(self, "audio_only", False),
            "title": self.video_title,
            "url": self.current_url,
            "esp_ip": self.esp_ip,
            "fps": self.fps,
            "live_fps": self.current_live_fps,
            "resolution": self.resolution,
            "volume": self.volume,
            "frames_sent": self.video_frames_sent,
            "video_dropped": self.video_frames_dropped,
            "audio_pts": round(self.audio_pts, 2),
            "video_pts": round(self.video_frames_sent / float(self.fps), 2) if self.fps > 0 else 0,
            "audio_kb_sent": round(self.audio_bytes_sent / 1024, 1),
            "elapsed_str": f"{mins:02d}:{secs:02d}",
            "has_preview": self.last_frame_jpeg is not None
        }

# Khởi tạo phiên làm việc duy nhất
session = StreamSession()

# ============================================================================
#               LỚP QUẢN LÝ YOUTUBE PLAYLIST & MODE 12 AUDIO-ONLY
# ============================================================================
class PlaylistManager:
    def __init__(self, stream_session):
        self.session = stream_session
        self.lock = threading.RLock()
        self.state = "idle"  # idle, buffering, playing
        self.playlist_name = ""
        self.playlist_url = ""
        self.cover_url = ""
        self.tracks = []
        self.current_index = -1
        self.is_playing = False
        self.esp_ip = "192.168.1.82"
        self.sync_thread = None
        self.sync_running = False

        app_dir = os.path.dirname(sys.executable) if getattr(sys, 'frozen', False) else os.path.dirname(os.path.abspath(__file__))
        self.playlists_dir = os.path.join(app_dir, "playlists")
        os.makedirs(self.playlists_dir, exist_ok=True)
        self.cache_file = os.path.join(app_dir, "playlist_cache.json")
        self._load_cached_playlist()
        if not self.sync_running:
            self.sync_running = True
            self.sync_thread = threading.Thread(target=self._sync_worker, daemon=True)
            self.sync_thread.start()

    def _load_cached_playlist(self):
        try:
            if os.path.exists(self.cache_file):
                with open(self.cache_file, "r", encoding="utf-8") as f:
                    c = json.load(f)
                    self.playlist_name = c.get("playlist_name", "")
                    self.playlist_url = c.get("playlist_url", "")
                    self.cover_url = c.get("cover_url", "")
                    self.tracks = c.get("tracks", [])
                    self.esp_ip = c.get("esp_ip", "192.168.1.82")
                    if self.tracks:
                        for t in self.tracks:
                            if not t.get("thumbnail") and t.get("id"):
                                t["thumbnail"] = f"https://i.ytimg.com/vi/{t['id']}/hqdefault.jpg"
                            if not t.get("duration_str") and t.get("duration"):
                                mins = int(t["duration"]) // 60
                                secs = int(t["duration"]) % 60
                                t["duration_str"] = f"{mins}:{secs:02d}"
                        if not self.cover_url and self.tracks:
                            self.cover_url = self.tracks[0].get("thumbnail", "")

                        self.current_index = 0
                        logger.info(f"📂 Đã tự động nạp Playlist từ cache: '{self.playlist_name}' ({len(self.tracks)} bài hát)")
                        if not self.sync_running:
                            self.sync_running = True
                            self.sync_thread = threading.Thread(target=self._sync_worker, daemon=True)
                            self.sync_thread.start()
        except Exception as e:
            logger.warning(f"Không thể đọc playlist_cache.json: {e}")

    def _save_cached_playlist(self):
        try:
            with open(self.cache_file, "w", encoding="utf-8") as f:
                json.dump({
                    "playlist_name": self.playlist_name,
                    "playlist_url": self.playlist_url,
                    "cover_url": self.cover_url,
                    "tracks": self.tracks,
                    "esp_ip": self.esp_ip
                }, f, ensure_ascii=False, indent=2)
        except Exception as e:
            logger.warning(f"Không thể ghi playlist_cache.json: {e}")

    def save_to_json(self, filename=None, custom_name=None):
        with self.lock:
            if not self.tracks:
                raise ValueError("Danh sách bài hát rỗng, không thể lưu")

            p_name = custom_name.strip() if custom_name else (self.playlist_name or "YouTube_Playlist")
            if not filename:
                safe_name = re.sub(r'[\\/*?:"<>|\s]+', '_', p_name).strip('_')
                if not safe_name:
                    safe_name = f"playlist_{int(time.time())}"
                filename = f"{safe_name}.json"
            elif not filename.lower().endswith(".json"):
                filename = f"{filename}.json"

            file_path = os.path.join(self.playlists_dir, filename)

            cover = self.cover_url or (self.tracks[0].get("thumbnail", "") if self.tracks else "")
            saved_time = time.strftime("%Y-%m-%d %H:%M:%S")
            payload = {
                "playlist_name": p_name,
                "playlist_url": self.playlist_url or "",
                "cover_url": cover,
                "saved_at": saved_time,
                "total_tracks": len(self.tracks),
                "tracks": self.tracks
            }

            with open(file_path, "w", encoding="utf-8") as f:
                json.dump(payload, f, ensure_ascii=False, indent=2)

            logger.info(f"💾 Đã lưu Playlist vào tệp JSON: {file_path} (Tên: '{p_name}', {len(self.tracks)} bài, Bìa: {'Có' if cover else 'Không'})")

            return {
                "status": "ok",
                "filename": filename,
                "file_path": file_path,
                "playlist_name": p_name,
                "cover_url": cover,
                "total_tracks": len(self.tracks),
                "saved_at": saved_time
            }

    def list_saved_playlists(self):
        results = []
        if not os.path.exists(self.playlists_dir):
            return results
        for fn in os.listdir(self.playlists_dir):
            if fn.lower().endswith(".json"):
                fpath = os.path.join(self.playlists_dir, fn)
                try:
                    with open(fpath, "r", encoding="utf-8") as f:
                        data = json.load(f)
                    p_name = data.get("playlist_name") or fn[:-5]
                    cover = data.get("cover_url") or ""
                    tracks = data.get("tracks") or []
                    if not cover and tracks:
                        cover = tracks[0].get("thumbnail", "")
                    results.append({
                        "filename": fn,
                        "playlist_name": p_name,
                        "playlist_url": data.get("playlist_url", ""),
                        "cover_url": cover,
                        "total_tracks": len(tracks),
                        "saved_at": data.get("saved_at", time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(os.path.getmtime(fpath)))),
                        "file_size": os.path.getsize(fpath)
                    })
                except Exception as e:
                    logger.warning(f"Lỗi đọc file playlist {fn}: {e}")
        results.sort(key=lambda x: x.get("saved_at", ""), reverse=True)
        return results

    def load_from_json(self, filename, esp_ip=None):
        with self.lock:
            target_fn = os.path.basename(filename)
            fpath = os.path.join(self.playlists_dir, target_fn)
            if not os.path.exists(fpath):
                raise FileNotFoundError(f"Không tìm thấy file playlist: {target_fn}")

            with open(fpath, "r", encoding="utf-8") as f:
                data = json.load(f)

            return self._apply_playlist_data(data, esp_ip)

    def import_from_json_data(self, data, esp_ip=None, save_copy=True):
        with self.lock:
            if not isinstance(data, dict) or "tracks" not in data:
                raise ValueError("Dữ liệu JSON không hợp lệ, thiếu danh sách tracks")

            p_name = data.get("playlist_name", "Imported Playlist")
            if save_copy:
                safe_name = re.sub(r'[\\/*?:"<>|\s]+', '_', p_name).strip('_') or f"imported_{int(time.time())}"
                fpath = os.path.join(self.playlists_dir, f"{safe_name}.json")
                with open(fpath, "w", encoding="utf-8") as f:
                    json.dump(data, f, ensure_ascii=False, indent=2)

            return self._apply_playlist_data(data, esp_ip)

    def _apply_playlist_data(self, data, esp_ip=None):
        self.stop()
        if esp_ip:
            self.esp_ip = esp_ip.strip()

        if self.esp_ip:
            try:
                import requests
                requests.post(f"http://{self.esp_ip}/api/stream/stop", timeout=1.0)
                requests.post(f"http://{self.esp_ip}/api/media/playlist/clear", timeout=1.5)
            except Exception:
                pass

        self.playlist_name = data.get("playlist_name") or "YouTube Playlist"
        self.playlist_url = data.get("playlist_url") or ""
        self.cover_url = data.get("cover_url") or ""
        self.tracks = data.get("tracks") or []
        self.current_index = -1

        for t in self.tracks:
            if not t.get("thumbnail") and t.get("id"):
                t["thumbnail"] = f"https://i.ytimg.com/vi/{t['id']}/hqdefault.jpg"
            if not t.get("duration_str") and t.get("duration"):
                mins = int(t["duration"]) // 60
                secs = int(t["duration"]) % 60
                t["duration_str"] = f"{mins}:{secs:02d}"

        if not self.cover_url and self.tracks:
            self.cover_url = self.tracks[0].get("thumbnail", "")

        self._save_cached_playlist()

        if self.esp_ip:
            try:
                import requests
                payload = {
                    "playlist_name": self.playlist_name,
                    "tracks": [
                        {"title": t["title"], "duration": t["duration"], "id": t.get("id", "")}
                        for t in self.tracks
                    ]
                }
                requests.post(f"http://{self.esp_ip}/api/media/playlist/set", json=payload, timeout=4.0)
                requests.post(f"http://{self.esp_ip}/api/screen/state", json={"mode": "music"}, timeout=1.5)
            except Exception as e:
                logger.warning(f"Không thể gửi playlist tới ESP32 ({self.esp_ip}): {e}")

        if not self.sync_running:
            self.sync_running = True
            self.sync_thread = threading.Thread(target=self._sync_worker, daemon=True)
            self.sync_thread.start()

        logger.info(f"⚡ [PLAYLIST NẠP NHANH] Đã nạp thành công '{self.playlist_name}' ({len(self.tracks)} bài hát) từ file JSON trong 0.05s!")
        return {
            "status": "ok",
            "playlist_name": self.playlist_name,
            "cover_url": self.cover_url,
            "playlist_url": self.playlist_url,
            "count": len(self.tracks),
            "tracks": self.tracks
        }

    def delete_saved_playlist(self, filename):
        target_fn = os.path.basename(filename)
        fpath = os.path.join(self.playlists_dir, target_fn)
        if os.path.exists(fpath):
            os.remove(fpath)
            logger.info(f"🗑️ Đã xóa file playlist: {target_fn}")
            return {"status": "ok", "deleted": target_fn}
        return {"status": "error", "error": "Tệp không tồn tại"}

    def load_playlist(self, url, esp_ip):
        with self.lock:
            self.stop()
            self.esp_ip = esp_ip

            # Dừng dứt điểm stream cũ và xóa sạch playlist cũ trên ESP32 trước khi nạp mới
            try:
                import requests
                requests.post(f"http://{self.esp_ip}/api/stream/stop", timeout=1.0)
                requests.post(f"http://{self.esp_ip}/api/media/playlist/clear", timeout=1.5)
            except Exception:
                pass

            p_data = parse_youtube_playlist(url, max_tracks=24)
            self.playlist_name = p_data["playlist_name"]
            self.playlist_url = p_data.get("playlist_url", url)
            self.cover_url = p_data.get("cover_url", "")
            self.tracks = p_data["tracks"]
            self.current_index = -1  # Đặt -1 để bất kỳ bài nào được chọn (kể cả bài #0) đều kích hoạt phát mới

            self._save_cached_playlist()

            # Tự động lưu 1 bản vào thư mục playlists/ để người dùng có thể tái sử dụng ngay lập tức!
            try:
                self.save_to_json()
            except Exception as e:
                logger.warning(f"Không thể tự động lưu playlist: {e}")

            # Đẩy danh sách bài hát sang ESP32
            try:
                import requests
                payload = {
                    "playlist_name": self.playlist_name,
                    "tracks": [
                        {"title": t["title"], "duration": t["duration"], "id": t["id"]}
                        for t in self.tracks
                    ]
                }
                requests.post(f"http://{self.esp_ip}/api/media/playlist/set", json=payload, timeout=4.0)
                # Đảm bảo chuyển màn hình trạm sang Mode 12 (Trình phát nhạc Nokia S40)
                requests.post(f"http://{self.esp_ip}/api/screen/state", json={"mode": "music"}, timeout=1.5)
            except Exception as e:
                logger.warning(f"Không thể gửi playlist tới ESP32 ({self.esp_ip}): {e}")

            if not self.sync_running:
                self.sync_running = True
                self.sync_thread = threading.Thread(target=self._sync_worker, daemon=True)
                self.sync_thread.start()

            return {
                "status": "ok",
                "playlist_name": self.playlist_name,
                "cover_url": self.cover_url,
                "playlist_url": self.playlist_url,
                "count": len(self.tracks),
                "tracks": self.tracks
            }

    def play_track(self, index):
        with self.lock:
            if not self.tracks or index < 0 or index >= len(self.tracks):
                return {"status": "error", "error": "Chỉ số bài hát không hợp lệ"}

            self.current_index = index
            track = self.tracks[index]
            self.state = "buffering"
            self.is_playing = True

            # Nếu là bài hát Zing MP3: lấy fresh direct MP3 stream URL (tránh hết hạn token CDN)
            play_url = track.get("url", "")
            if (track.get("source") == "zingmp3" or play_url.startswith("zingmp3:")) and HAS_ZING_HELPER:
                z_id = track.get("id") or (play_url.split(":", 1)[1] if ":" in play_url else "")
                if z_id:
                    fresh_url = zing_client.get_stream_url(z_id)
                    if fresh_url:
                        play_url = fresh_url
                        track["stream_url"] = fresh_url
                    else:
                        # Fallback qua yt-dlp ytsearch nếu bài hát bị giới hạn VIP trên Zing
                        q_fb = f"ytsearch1:{track.get('title', '')} official audio"
                        play_url = q_fb

            logger.info(f"🎵 Bắt đầu nạp & phát bài online #{index+1}/{len(self.tracks)}: \"{track['title']}\" ({play_url})")

            # Đảm bảo ESP32 đã có danh sách Online Playlist này (nếu vừa reboot hoặc mất trạng thái online)
            try:
                import requests
                st_res = requests.get(f"http://{self.esp_ip}/api/media/status", timeout=1.0)
                if st_res.status_code == 200:
                    st_json = st_res.json()
                    if not st_json.get("is_online", False):
                        logger.info("📡 ESP32 chưa có Online Playlist (vừa khởi động lại), tự động đồng bộ danh sách bài hát...")
                        payload = {
                            "playlist_name": self.playlist_name,
                            "tracks": [
                                {"title": t["title"], "duration": t["duration"], "id": t["id"]}
                                for t in self.tracks
                            ]
                        }
                        requests.post(f"http://{self.esp_ip}/api/media/playlist/set", json=payload, timeout=3.0)
                        requests.post(f"http://{self.esp_ip}/api/screen/state", json={"mode": "music"}, timeout=1.0)
            except Exception as e:
                logger.warning(f"Không thể kiểm tra/đồng bộ playlist tới ESP32: {e}")

            # Báo ESP32 chọn bài này trên giao diện S40 và bật phát
            try:
                import requests
                requests.post(f"http://{self.esp_ip}/api/media/control", json={"action": "select", "index": index, "value": index}, timeout=2.0)
                requests.post(f"http://{self.esp_ip}/api/media/control", json={"action": "play"}, timeout=1.5)
            except Exception:
                pass

            # Đẩy đồng bộ Thumbnail 64x64 RGB565 (cho đĩa Vinyl xoay), Theme màu chủ đạo và Lời bài hát (.lrc) xuống Trạm ESP32
            if HAS_ZING_HELPER and self.esp_ip:
                threading.Thread(
                    target=push_track_metadata_to_esp32,
                    args=(self.esp_ip, track, zing_client),
                    daemon=True
                ).start()

            cfg = load_config()
            # Bắt đầu stream Audio-Only (không truyền video, không chuyển Mode 17)
            res = self.session.start(
                url=play_url,
                esp_ip=self.esp_ip,
                fps=15,
                resolution="240x240",
                volume=cfg.get("volume", 100),
                audio_only=True
            )
            self.state = "playing"

            return {
                "status": "ok",
                "index": index,
                "track": track
            }

    def search_and_play_zing(self, query, esp_ip=None, limit=12):
        """Tìm kiếm bài hát trên Zing MP3, nạp danh sách phát kèm Thumbnail Vinyl + Lyric xuống Trạm ESP32 và phát ngay bài đầu tiên."""
        with self.lock:
            if not HAS_ZING_HELPER:
                return {"status": "error", "error": "Module zingmp3_helper chưa sẵn sàng"}
            q = (query or "").strip()
            if not q:
                return {"status": "error", "error": "Vui lòng nhập tên bài hát hoặc ca sĩ cần tìm trên Zing MP3"}

            if esp_ip:
                self.esp_ip = esp_ip.strip()

            found = zing_client.search_songs(q, limit=limit)
            if not found:
                return {"status": "error", "error": f"Không tìm thấy bài hát nào trên Zing MP3 cho từ khóa: {q}"}

            tracks = []
            for item in found:
                s_id = item.get("id", "")
                tracks.append({
                    "id": s_id,
                    "title": item.get("title", "Bài hát Zing MP3"),
                    "raw_title": item.get("raw_title", ""),
                    "artist": item.get("artist", ""),
                    "duration": int(item.get("duration") or 200),
                    "duration_str": item.get("duration_str", "3:20"),
                    "url": f"zingmp3:{s_id}",
                    "thumbnail": item.get("thumbnail", ""),
                    "source": "zingmp3"
                })

            p_data = {
                "playlist_name": f"Zing MP3: {tracks[0]['raw_title'] or q}",
                "playlist_url": f"https://zingmp3.vn/tim-kiem/tat-ca?q={urllib.parse.quote(q)}",
                "cover_url": tracks[0].get("thumbnail", ""),
                "tracks": tracks
            }
            self._apply_playlist_data(p_data, self.esp_ip)
            try:
                self.save_to_json(custom_name=p_data["playlist_name"])
            except Exception:
                pass

            play_res = self.play_track(0)
            return {
                "status": "ok",
                "playlist_name": self.playlist_name,
                "count": len(tracks),
                "current_track": tracks[0],
                "tracks": tracks,
                "play_result": play_res
            }

    def next_track(self):
        with self.lock:
            if not self.tracks:
                return {"status": "error", "error": "Chưa nạp playlist"}
            next_idx = (self.current_index + 1) % len(self.tracks)
            return self.play_track(next_idx)

    def prev_track(self):
        with self.lock:
            if not self.tracks:
                return {"status": "error", "error": "Chưa nạp playlist"}
            prev_idx = (self.current_index - 1 + len(self.tracks)) % len(self.tracks)
            return self.play_track(prev_idx)

    def stop(self):
        with self.lock:
            self.state = "idle"
            self.is_playing = False
            self.session.stop()
            try:
                import requests
                requests.post(f"http://{self.esp_ip}/api/media/control", json={"action": "stop"}, timeout=1.0)
            except Exception:
                pass
            return {"status": "ok", "stopped": True}

    def _sync_worker(self):
        """Đồng bộ 2 chiều giữa ESP32 (Mode 12) và PC Transcoder"""
        import requests
        while self.sync_running:
            time.sleep(0.5)
            if not self.tracks or not self.esp_ip:
                continue

            # Nếu phiên Video Stream (Mode 17) đang chạy, không cho PlaylistManager can thiệp
            if self.session.is_running and not self.session.audio_only:
                continue

            try:
                # 1. Phát hiện bài đã phát xong (chỉ khi đang ở trạng thái playing và đã gửi audio)
                if getattr(self, "state", "") == "playing" and not self.session.is_running and self.session.audio_bytes_sent > 32000:
                    logger.info("🎵 Bài hát online hiện tại đã kết thúc. Tự động chuyển bài tiếp theo...")
                    self.next_track()
                    continue

                res = requests.get(f"http://{self.esp_ip}/api/media/status", timeout=1.5)
                if res.status_code == 200:
                    st = res.json()
                    is_online = st.get("is_online", False)
                    is_esp_playing = st.get("playing", False)
                    esp_idx = st.get("track_idx", -1)
                    esp_mode = st.get("current_mode", 12)

                    # Nếu người dùng đã bấm EXIT trên trạm để thoát Trình phát nhạc (Mode 12)
                    # Lập tức ngắt luồng stream và đóng socket trên PC để giải phóng CPU, RAM, băng thông
                    if esp_mode != 12:
                        if self.session.is_running or getattr(self, "state", "") == "playing":
                            logger.info(f"⏹️ Người dùng đã thoát Trình phát nhạc trên trạm (Chuyển sang Mode {esp_mode}). PC dừng stream và giải phóng toàn bộ tài nguyên!")
                            self.stop()
                        continue

                    # Nếu ESP32 đã chuyển sang Thẻ nhớ SD (Offline / is_online == False)
                    # PC BẮT BUỘC DỪNG NGAY STREAM ONLINE ĐỂ KHÔNG BƠM ÂM THANH XUỐNG ESP32 NỮA!
                    if not is_online:
                        if self.session.is_running or getattr(self, "state", "") == "playing":
                            logger.info("⏹️ ESP32 đã chuyển sang phát nhạc Thẻ nhớ SD (Offline). PC Transcoder dừng stream ngay lập tức!")
                            self.stop()
                        continue

                    if is_online:
                        if is_esp_playing:
                            # Nếu ESP32 đang yêu cầu phát nhưng PC chưa chạy stream và không ở trạng thái đang đệm
                            if not self.session.is_running and getattr(self, "state", "") != "buffering":
                                logger.info(f"▶️ ESP32 kích hoạt phát bài online #{esp_idx+1}. PC bắt đầu nạp stream...")
                                self.play_track(esp_idx if (0 <= esp_idx < len(self.tracks)) else 0)
                            # Hoặc nếu người dùng chuyển bài trên ESP32
                            elif esp_idx >= 0 and esp_idx < len(self.tracks) and esp_idx != self.current_index and getattr(self, "state", "") != "buffering":
                                logger.info(f"🔄 ESP32 chuyển sang bài #{esp_idx+1}. PC bắt đầu stream bài mới...")
                                self.play_track(esp_idx)
                        else:
                            # Nếu ESP32 bấm Pause/Stop mà PC đang phát
                            # CHỈ ngắt nếu bài hát đã phát ổn định ít nhất 6 giây và đã gửi > 64KB audio
                            # để tránh race condition trong lúc bài hát đang khởi động
                            if self.session.is_running and getattr(self, "state", "") == "playing":
                                stream_uptime = time.time() - getattr(self.session, "start_time", 0)
                                bytes_sent = getattr(self.session, "audio_bytes_sent", 0)
                                if stream_uptime > 6.0 and bytes_sent > 64000:
                                    logger.info("⏸️ ESP32 đã tạm dừng phát nhạc (bấm Pause/Stop trên trạm). PC dừng stream...")
                                    self.stop()
            except Exception:
                pass

playlist_mgr = PlaylistManager(session)

# ============================================================================
#                      GIAO DIỆN WEB CONTROL DASHBOARD
# ============================================================================
app = Flask(__name__)

HTML_DASHBOARD = """
<!DOCTYPE html>
<html lang="vi">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0">
  <title>Trạm Chuyển Mã Transcoder // ESP32-S3 Decor</title>
  <style>
    :root {
      --bg: #090d16;
      --card: #131b2e;
      --card-border: #1e293b;
      --primary: #06b6d4;
      --accent: #10b981;
      --pink: #ec4899;
      --amber: #f59e0b;
      --text: #f8fafc;
      --subtext: #94a3b8;
    }
    * { box-sizing: border-box; margin: 0; padding: 0; font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, Helvetica, Arial, sans-serif; }
    body { background-color: var(--bg); color: var(--text); padding: 20px; display: flex; justify-content: center; }
    .container { width: 100%; max-width: 860px; }
    header { display: flex; justify-content: space-between; align-items: center; padding-bottom: 16px; border-bottom: 1px solid var(--card-border); margin-bottom: 20px; }
    h1 { font-size: 1.35rem; color: var(--primary); display: flex; align-items: center; gap: 8px; }
    .badge { background: rgba(6,182,212,0.15); border: 1px solid var(--primary); color: var(--primary); font-size: 0.75rem; padding: 3px 8px; border-radius: 12px; }
    .card { background: var(--card); border: 1px solid var(--card-border); border-radius: 12px; padding: 18px; margin-bottom: 18px; box-shadow: 0 4px 20px rgba(0,0,0,0.3); }
    .card-title { font-size: 0.95rem; font-weight: 600; color: var(--primary); margin-bottom: 14px; display: flex; align-items: center; gap: 6px; }
    .form-group { margin-bottom: 14px; }
    label { display: block; font-size: 0.8rem; color: var(--subtext); margin-bottom: 6px; }
    input[type="text"], select { width: 100%; padding: 10px 12px; background: #0b1120; border: 1px solid var(--card-border); border-radius: 8px; color: #fff; font-size: 0.9rem; outline: none; transition: border-color 0.2s; }
    input[type="text"]:focus, select:focus { border-color: var(--primary); }
    .row { display: flex; gap: 12px; }
    .col { flex: 1; }
    .btn { background: var(--primary); color: #000; border: none; font-weight: 600; padding: 10px 16px; border-radius: 8px; cursor: pointer; display: inline-flex; align-items: center; justify-content: center; gap: 6px; transition: 0.2s; font-size: 0.88rem; }
    .btn:hover { filter: brightness(1.15); transform: translateY(-1px); }
    .btn-danger { background: #ef4444; color: #fff; }
    .btn-warning { background: var(--amber); color: #000; }
    .btn-outline { background: transparent; border: 1px solid var(--card-border); color: var(--text); }
    .btn-outline:hover { border-color: var(--primary); color: var(--primary); }
    .preview-box { display: flex; gap: 20px; align-items: center; }
    .screen-mock { width: 240px; height: 240px; background: #000; border: 3px solid #334155; border-radius: 10px; overflow: hidden; display: flex; align-items: center; justify-content: center; box-shadow: 0 0 15px rgba(6,182,212,0.2); position: relative; }
    .screen-mock img { width: 100%; height: 100%; object-fit: contain; }
    .screen-overlay { position: absolute; bottom: 4px; left: 4px; background: rgba(0,0,0,0.7); font-size: 0.68rem; padding: 2px 6px; border-radius: 4px; color: var(--primary); }
    .stats-grid { flex: 1; display: grid; grid-template-columns: repeat(2, 1fr); gap: 10px; }
    .stat-card { background: #0b1120; padding: 10px 12px; border-radius: 8px; border: 1px solid rgba(255,255,255,0.04); }
    .stat-label { font-size: 0.7rem; color: var(--subtext); }
    .stat-val { font-size: 1.1rem; font-weight: 600; color: #fff; margin-top: 2px; }
    .quick-chips { display: flex; flex-wrap: wrap; gap: 6px; margin-top: 8px; }
    .chip { background: #0b1120; border: 1px solid var(--card-border); padding: 5px 10px; border-radius: 6px; font-size: 0.75rem; color: var(--subtext); cursor: pointer; transition: 0.15s; }
    .chip:hover { border-color: var(--primary); color: #fff; }
    .live-dot { display: inline-block; width: 8px; height: 8px; border-radius: 50%; background: #64748b; margin-right: 6px; }
    .live-dot.active { background: var(--accent); box-shadow: 0 0 8px var(--accent); }
  </style>
</head>
<body>
  <div class="container">
    <header>
      <h1>📡 Trạm Chuyển Mã Transcoder <span class="badge">ESP32-S3 Decor</span></h1>
      <div id="live-indicator"><span class="live-dot" id="dot"></span><span id="dot-text">IDLE</span></div>
    </header>

    <!-- Thẻ nhập URL & Kết nối -->
    <div class="card">
      <div class="card-title">🔗 Nạp Link YouTube / Video Web</div>
      <div class="form-group">
        <label>Đường link Video (YouTube, TikTok, Facebook, MP4, HLS, hoặc đường dẫn tệp trên PC):</label>
        <input type="text" id="url" placeholder="https://www.youtube.com/watch?v=... hoặc C:/video.mp4">
        <div class="quick-chips">
          <span class="chip" onclick="setUrl('https://www.youtube.com/watch?v=jfKfPfyJRdk')">🎵 Lofi Girl Livestream</span>
          <span class="chip" onclick="setUrl('https://www.youtube.com/watch?v=5qap5aO4i9A')">🎶 Lofi Hip Hop Beats</span>
          <span class="chip" onclick="setUrl('https://www.youtube.com/watch?v=dQw4w9WgXcQ')">🕺 Never Gonna Give You Up</span>
          <span class="chip" onclick="setUrl('https://commondatastorage.googleapis.com/gtv-videos-bucket/sample/BigBuckBunny.mp4')">🐰 Big Buck Bunny (MP4)</span>
        </div>
      </div>

      <div class="row">
        <div class="col">
          <label>Địa chỉ IP ESP32:</label>
          <input type="text" id="esp_ip" value="{{ cfg.esp_ip or '192.168.1.82' }}" placeholder="192.168.1.xxx hoặc 192.168.4.1">
        </div>
        <div class="col">
          <label>Độ phân giải & Tỉ lệ:</label>
          <select id="resolution">
            <option value="240x240" selected>240x240 (Vuông - Tối ưu nhất)</option>
            <option value="240x320">240x320 (Toàn màn hình dọc ST7789)</option>
            <option value="crop240">240x240 (Crop tâm tràn viền)</option>
          </select>
        </div>
        <div class="col">
          <label>Tốc độ khung hình (FPS):</label>
          <select id="fps">
            <option value="12">12 FPS (Mạng yếu)</option>
            <option value="15" selected>15 FPS (Chuẩn mượt mà & ổn định)</option>
            <option value="20">20 FPS (Cao)</option>
            <option value="24">24 FPS (Rất mượt)</option>
            <option value="30">30 FPS (Tối đa)</option>
          </select>
        </div>
      </div>

      <div class="row" style="margin-top: 14px;">
        <button class="btn" style="flex:2" onclick="startStream()">▶ BẮT ĐẦU CHUYỂN MÃ & STREAM (FFmpeg)</button>
        <button class="btn btn-warning" onclick="togglePause()">⏸ TẠM DỪNG</button>
        <button class="btn btn-danger" onclick="stopStream()">⏹ DỪNG HẲN</button>
      </div>

      <!-- Phương thức 2: Bắt Luồng Tab YouTube Trực Tiếp Trên Trình Duyệt Localhost -->
      <div style="background: rgba(6,182,212,0.06); border: 1px dashed rgba(6,182,212,0.4); border-radius: 8px; padding: 12px; margin-top: 14px;">
        <div style="display:flex; justify-content:space-between; align-items:center; margin-bottom: 6px;">
          <span style="font-size: 0.84rem; font-weight: 600; color: var(--primary);">🖥️ Phát Bằng Chia Sẻ Tab Trực Tiếp (Không Bị Chặn HTTP)</span>
          <span style="font-size: 0.72rem; color: var(--accent); background: rgba(16,185,129,0.15); padding: 2px 6px; border-radius: 4px;">Localhost Secure Context</span>
        </div>
        <p style="font-size: 0.75rem; color: var(--subtext); margin-bottom: 8px; line-height: 1.4;">
          Vì trang này chạy trên <strong>localhost:5050</strong> nên Cốc Cốc / Chrome cho phép bắt toàn bộ video và âm thanh của Tab YouTube mà không cần băm file. Bấm nút dưới và chọn Tab YouTube đang phát để truyền ngay xuống ESP32:
        </p>
        <div class="row">
          <button class="btn" style="flex:2; background: linear-gradient(135deg, #0284c7, #06b6d4); color: #fff;" onclick="startBrowserTabShare()">
            ▶ CHỌN TAB YOUTUBE ĐỂ PHÁT XUỐNG ESP32
          </button>
          <button class="btn btn-danger" onclick="stopBrowserTabShare()">
            ⏹ DỪNG CHIA SẺ TAB
          </button>
        </div>
      </div>
    </div>

    <!-- Thẻ Phát Nhạc Zing MP3 & YouTube Online (Mode 12 Audio-Only) -->
    <div class="card" style="border: 1px solid rgba(245, 158, 11, 0.35);">
      <div class="card-title" style="color: var(--amber);">
        🎵 Trình Phát Nhạc Trực Tuyến Zing MP3 & YouTube (Đĩa Vinyl & Lyric Mode 12)
      </div>
      <p style="font-size: 0.78rem; color: var(--subtext); margin-bottom: 12px; line-height: 1.4;">
        Nhập <strong>Tên bài hát / Ca sĩ (Zing MP3)</strong> hoặc link YouTube Playlist. DecorSpaceCompanion sẽ tự động lấy nhạc, cắt ảnh bìa bài hát vào <strong>Đĩa than Vinyl đang xoay</strong>, trích xuất màu chủ đạo và đồng bộ <strong>Lời bài hát (Lyric Karaoke)</strong> xuống Trạm Decor!
      </p>
      <div class="form-group">
        <label>Tìm bài hát Zing MP3 hoặc dán link YouTube Playlist:</label>
        <div style="display:flex; gap:8px;">
          <input type="text" id="playlist_url" placeholder="Nhập tên bài hát (VD: Nơi Này Có Anh, Lạc Trôi...) hoặc link YouTube/ZingMP3">
          <button id="btn-load-playlist" class="btn btn-warning" style="white-space:nowrap;" onclick="loadPlaylist()">🎵 Tìm & Phát Lên Trạm</button>
        </div>
        <div id="pl-load-msg" style="margin-top:6px; font-size:0.75rem; color:#94a3b8; min-height: 16px;"></div>
        <div class="quick-chips">
          <span class="chip" onclick="setPlaylistUrl('Nơi Này Có Anh Sơn Tùng M-TP')">💿 Zing MP3: Nơi Này Có Anh</span>
          <span class="chip" onclick="setPlaylistUrl('Đợi Chờ Là Hạnh Phúc')">💿 Zing MP3: Đợi Chờ Là Hạnh Phúc</span>
          <span class="chip" onclick="setPlaylistUrl('Chúng Ta Của Hiện Tại')">💿 Zing MP3: Chúng Ta Của Hiện Tại</span>
          <span class="chip" onclick="setPlaylistUrl('https://www.youtube.com/playlist?list=PL4fGSIFgk533K29Wwt9o-j6f0b4oHwT7V')">🎶 Chill Lofi Beats (YT)</span>
        </div>
      </div>

      <!-- Khối điều khiển Playlist -->
      <div id="playlist-box" style="display:none; margin-top: 14px; background: #0b1120; border-radius: 8px; padding: 12px; border: 1px solid var(--card-border);">
        <div style="display:flex; gap:12px; align-items:center; margin-bottom: 12px; background: rgba(255,255,255,0.02); padding: 10px; border-radius: 8px; border: 1px solid rgba(255,255,255,0.05);">
          <img id="pl-cover" src="data:image/svg+xml;utf8,<svg xmlns='http://www.w3.org/2000/svg' width='64' height='64'><rect width='64' height='64' fill='%231e293b'/><text x='50%' y='54%' font-size='24' text-anchor='middle' fill='%23f59e0b'>🎵</text></svg>" 
               style="width:68px; height:68px; border-radius:8px; object-fit:cover; border:1px solid rgba(245,158,11,0.4); box-shadow:0 4px 10px rgba(0,0,0,0.5); flex-shrink:0;">
          <div style="flex:1; overflow:hidden;">
            <div style="font-weight:700; font-size:1.0rem; color:var(--amber); white-space:nowrap; overflow:hidden; text-overflow:ellipsis;" id="pl-title">YouTube Playlist</div>
            <div style="display:flex; gap:8px; align-items:center; margin-top:4px; flex-wrap:wrap;">
              <span style="font-size:0.75rem; color:var(--subtext);" id="pl-count">0 bài hát</span>
              <span id="pl-saved-badge" style="font-size:0.68rem; padding:1px 6px; border-radius:4px; background:rgba(16,185,129,0.15); color:#10b981; display:none;">Đã lưu JSON</span>
            </div>
            <div id="pl-action-msg" style="font-size:0.72rem; color:#10b981; margin-top:3px; min-height:15px;"></div>
          </div>
          <div style="display:flex; flex-direction:column; gap:6px;">
            <button class="btn btn-warning" style="padding:5px 10px; font-size:0.75rem; white-space:nowrap;" onclick="saveCurrentPlaylist()">💾 Lưu Playlist (.json)</button>
            <button class="btn btn-outline" style="padding:5px 10px; font-size:0.75rem; white-space:nowrap;" onclick="exportCurrentPlaylist()">📥 Tải Tệp JSON</button>
          </div>
        </div>
        
        <div class="row" style="margin-bottom: 12px;">
          <button class="btn btn-outline" onclick="prevTrack()">⏮ Bài Trước</button>
          <button class="btn btn-warning" style="flex:1;" onclick="togglePlayTrack()">▶ / ⏸ Phát / Dừng</button>
          <button class="btn btn-outline" onclick="nextTrack()">⏭ Bài Sau</button>
          <button class="btn btn-danger" onclick="stopPlaylist()">⏹ Dừng Playlist</button>
        </div>

        <div id="track-list" style="max-height: 240px; overflow-y: auto; border: 1px solid #1e293b; border-radius: 6px;">
          <!-- Các bài hát được nạp động -->
        </div>
      </div>

      <!-- Thư Viện Playlist JSON Đã Lưu -->
      <div style="margin-top: 14px; background: rgba(30, 41, 59, 0.3); border-radius: 8px; padding: 12px; border: 1px solid #1e293b;">
        <div style="display:flex; justify-content:space-between; align-items:center; margin-bottom: 8px;">
          <div style="font-size:0.84rem; font-weight:600; color:#e2e8f0; display:flex; align-items:center; gap:6px;">
            📁 Thư Viện Playlist JSON Đã Lưu (<span id="saved-pl-count">0</span>)
          </div>
          <div style="display:flex; gap:6px;">
            <button class="btn btn-outline" style="padding:4px 8px; font-size:0.72rem;" onclick="document.getElementById('import-file-input').click()">📤 Nhập File JSON</button>
            <input type="file" id="import-file-input" accept=".json" style="display:none;" onchange="importPlaylistFromFile(event)">
            <button class="btn btn-outline" style="padding:4px 8px; font-size:0.72rem;" onclick="fetchSavedPlaylists()">🔄 Làm mới</button>
          </div>
        </div>
        <div id="saved-playlists-list" style="display:grid; grid-template-columns: repeat(auto-fill, minmax(260px, 1fr)); gap:8px; max-height: 200px; overflow-y: auto; padding-right:2px;">
          <div style="color:#64748b; font-size:0.78rem; padding:8px;">Chưa có playlist JSON nào được lưu</div>
        </div>
      </div>
    </div>

    <!-- Thẻ Giám sát thời gian thực (Live Monitor) -->
    <div class="card">
      <div class="card-title">🖥️ Màn Hình ST7789 Trực Tiếp & Thống Kê</div>
      <div class="preview-box">
        <div class="screen-mock">
          <img id="preview-img" src="/api/preview.jpg" alt="Live Screen">
          <div class="screen-overlay" id="overlay-res">240x240 // 15 FPS</div>
        </div>
        <div class="stats-grid">
          <div class="stat-card">
            <div class="stat-label">TIÊU ĐỀ VIDEO</div>
            <div class="stat-val" style="font-size: 0.85rem; white-space: nowrap; overflow: hidden; text-overflow: ellipsis;" id="stat-title">--</div>
          </div>
          <div class="stat-card">
            <div class="stat-label">THỜI GIAN STREAM</div>
            <div class="stat-val" id="stat-time">00:00</div>
          </div>
          <div class="stat-card">
            <div class="stat-label">FPS THỰC TẾ</div>
            <div class="stat-val" style="color: var(--accent)" id="stat-fps">0.0 FPS</div>
          </div>
          <div class="stat-card">
            <div class="stat-label">KHUNG HÌNH ĐÃ GỬI</div>
            <div class="stat-val" id="stat-frames">0 frames</div>
          </div>
          <div class="stat-card">
            <div class="stat-label">LUỒNG HỢP NHẤT SSUP (TCP Port 12345)</div>
            <div class="stat-val" style="color: var(--primary)" id="stat-audio">0 KB</div>
          </div>
          <div class="stat-card">
            <div class="stat-label">ĐÍCH ĐẾN</div>
            <div class="stat-val" style="font-size: 0.88rem" id="stat-ip">--</div>
          </div>
        </div>
      </div>

      <!-- Thanh trượt âm lượng -->
      <div style="margin-top: 16px;">
        <div style="display: flex; justify-content: space-between; font-size: 0.8rem; margin-bottom: 4px;">
          <span style="color: var(--subtext)">Âm lượng Stream xuống Loa MAX98357A</span>
          <span id="vol-val" style="font-weight: 600; color: var(--primary)">100%</span>
        </div>
        <input type="range" min="0" max="100" value="100" id="vol" style="width: 100%" oninput="changeVolume(this.value)">
      </div>
    </div>

    <!-- Thẻ Nhật Ký Hoạt Động Trực Tiếp (Live Station Logs) -->
    <div class="card" style="border: 1px solid rgba(56, 189, 248, 0.35);">
      <div class="card-title" style="display:flex; justify-content:space-between; align-items:center;">
        <span>📜 Nhật Ký Hoạt Động Trực Tiếp Trạm Decor (Live Station Logs)</span>
        <div style="display:flex; gap:8px;">
          <button class="btn btn-outline" style="padding:4px 8px; font-size:0.7rem;" onclick="clearStationLogView()">🗑️ Xóa Màn Hình</button>
          <button class="btn btn-outline" style="padding:4px 8px; font-size:0.7rem;" onclick="fetchStationLogs()">🔄 Làm Mới</button>
        </div>
      </div>
      <div id="station-log-box" style="background:#030712; border:1px solid #1e293b; border-radius:8px; padding:10px; height:220px; overflow-y:auto; font-family:monospace; font-size:0.75rem; color:#cbd5e1; line-height:1.45; white-space:pre-wrap;">
        <span style="color:#64748b;">Đang kết nối tới trạm để đọc log...</span>
      </div>
    </div>
  </div>

  <script>
    function setUrl(u) {
      document.getElementById('url').value = u;
    }

    async function startStream() {
      const url = document.getElementById('url').value.trim();
      const esp_ip = document.getElementById('esp_ip').value.trim();
      const resolution = document.getElementById('resolution').value;
      const fps = parseInt(document.getElementById('fps').value);
      const volume = parseInt(document.getElementById('vol').value);

      if (!url) return alert("Vui lòng nhập link YouTube hoặc link video!");
      if (!esp_ip) return alert("Vui lòng nhập địa chỉ IP của ESP32!");

      document.getElementById('stat-title').innerText = "Đang kết nối & tải stream...";

      try {
        const res = await fetch('/api/start', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ url, esp_ip, resolution, fps, volume })
        });
        const data = await res.json();
        if (data.status === 'ok') {
          document.getElementById('stat-title').innerText = data.title;
        } else {
          alert("Lỗi: " + (data.error || "Không thể khởi động"));
        }
      } catch (err) {
        alert("Lỗi kết nối tới Trạm Transcoder: " + err);
      }
    }

    async function togglePause() {
      await fetch('/api/pause', { method: 'POST' });
    }

    async function stopStream() {
      try {
        await fetch('/api/stop', { method: 'POST' });
      } catch(e) {}
      const esp_ip = (document.getElementById('esp_ip') ? document.getElementById('esp_ip').value.trim() : '') || '192.168.1.82';
      try {
        await fetch('http://' + esp_ip + '/api/stream/stop', { method: 'POST', mode: 'no-cors' });
      } catch(e) {}
    }

    async function changeVolume(val) {
      document.getElementById('vol-val').innerText = val + '%';
      const esp_ip = (document.getElementById('esp_ip') ? document.getElementById('esp_ip').value.trim() : '') || '';
      await fetch('/api/volume', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ volume: parseInt(val), esp_ip })
      });
    }

    // Vòng lặp cập nhật trạng thái & Live Preview mỗi 500ms
    setInterval(async () => {
      try {
        const res = await fetch('/api/status');
        const st = await res.json();

        const dot = document.getElementById('dot');
        const dotText = document.getElementById('dot-text');

        if (st.running) {
          dot.classList.add('active');
          dotText.innerText = st.paused ? 'PAUSED' : 'STREAMING';
          dotText.style.color = '#10b981';
          document.getElementById('stat-title').innerText = st.title || 'Đang stream...';
          document.getElementById('stat-time').innerText = st.elapsed_str;
          document.getElementById('stat-fps').innerText = st.live_fps + ' FPS';
          document.getElementById('stat-frames').innerText = st.frames_sent + ' frames';
          document.getElementById('stat-audio').innerText = st.audio_kb_sent + ' KB (UDP)';
          document.getElementById('stat-ip').innerText = st.esp_ip;

          // Cập nhật live preview mượt mà 15 FPS qua MJPEG stream
          const pImg = document.getElementById('preview-img');
          if (pImg && pImg.dataset.streaming !== 'true') {
            pImg.src = '/api/stream.mjpg';
            pImg.dataset.streaming = 'true';
          }
        } else {
          dot.classList.remove('active');
          dotText.innerText = 'IDLE';
          dotText.style.color = '#64748b';

          const pImg = document.getElementById('preview-img');
          if (pImg && pImg.dataset.streaming === 'true') {
            pImg.src = '/api/preview.jpg';
            pImg.dataset.streaming = 'false';
          }
        }
      } catch (e) {}
    }, 500);

    let s_tabStream = null;
    let s_tabInterval = null;
    let s_tabAudioCtx = null;
    let s_tabCanvas = null;
    let s_tabVideo = null;

    async function startBrowserTabShare() {
      const esp_ip = document.getElementById('esp_ip').value.trim() || '192.168.1.82';
      try {
        s_tabStream = await navigator.mediaDevices.getDisplayMedia({
          video: {
            displaySurface: "browser",
            frameRate: { ideal: 15, max: 15 },
            width: { ideal: 240, max: 480 },
            height: { ideal: 240, max: 480 }
          },
          audio: true
        });
      } catch (err) {
        return alert("Chưa chọn tab chia sẻ: " + err.message);
      }

      // Thông báo ESP32 chuyển sang chế độ Stream
      fetch('http://' + esp_ip + '/api/screen/state', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ mode: 'stream' })
      }).catch(()=>{});

      if (!s_tabCanvas) {
        s_tabCanvas = document.createElement('canvas');
        s_tabCanvas.width = 240;
        s_tabCanvas.height = 240;
      }
      const ctx = s_tabCanvas.getContext('2d');

      if (!s_tabVideo) {
        s_tabVideo = document.createElement('video');
        s_tabVideo.playsInline = true;
        s_tabVideo.autoplay = true;
        s_tabVideo.muted = true;
      }
      s_tabVideo.srcObject = s_tabStream;
      await s_tabVideo.play();

      document.getElementById('stat-title').innerText = "Đang chia sẻ Tab YouTube trực tiếp...";
      const dot = document.getElementById('dot');
      const dotText = document.getElementById('dot-text');
      dot.classList.add('active');
      dotText.innerText = 'TAB STREAM';
      dotText.style.color = '#00e5ff';

      // Video Pump (15 FPS)
      const targetInterval = 1000 / 15;
      let isSendingFrame = false;
      let sentFrames = 0;

      s_tabInterval = setInterval(() => {
        if (isSendingFrame || !s_tabVideo.videoWidth) return;
        ctx.drawImage(s_tabVideo, 0, 0, 240, 240);
        s_tabCanvas.toBlob(blob => {
          if (!blob) return;
          isSendingFrame = true;
          const fd = new FormData();
          fd.append('f', blob, 'frame.jpg');
          fetch('http://' + esp_ip + '/api/stream/video_frame', { method: 'POST', body: fd })
            .then(res => {
              if (res.ok) {
                sentFrames++;
                document.getElementById('stat-frames').innerText = sentFrames + ' frames';
              }
            })
            .catch(()=>{})
            .finally(() => { isSendingFrame = false; });
        }, 'image/jpeg', 0.5);
      }, targetInterval);

      // Audio Capture từ Display Media Stream
      const audioTracks = s_tabStream.getAudioTracks();
      if (audioTracks && audioTracks.length > 0) {
        s_tabAudioCtx = new (window.AudioContext || window.webkitAudioContext)();
        const srcNode = s_tabAudioCtx.createMediaStreamSource(s_tabStream);
        const procNode = s_tabAudioCtx.createScriptProcessor(2048, 1, 1);
        srcNode.connect(procNode);
        procNode.connect(s_tabAudioCtx.destination);

        let audioBuf = [];
        const ratio = 16000 / s_tabAudioCtx.sampleRate;
        let isSendingAudio = false;
        let audioBytesSent = 0;

        procNode.onaudioprocess = (e) => {
          const chData = e.inputBuffer.getChannelData(0);
          for (let i = 0; i < chData.length; i += (1 / ratio)) {
            const idx = Math.floor(i);
            if (idx < chData.length) {
              let s = Math.max(-1, Math.min(1, chData[idx]));
              audioBuf.push(Math.round(s < 0 ? s * 32768 : s * 32767));
            }
          }
          if (!isSendingAudio && audioBuf.length >= 1024) {
            isSendingAudio = true;
            const toSend = audioBuf.splice(0, 1024);
            const int16 = new Int16Array(toSend);
            // Gửi qua API Relay UDP của Transcoder trên localhost để chuyển tiếp tức thì qua UDP port 12345 tới ESP32
            fetch('/api/relay_audio?esp_ip=' + esp_ip, { method: 'POST', body: int16.buffer })
              .then(res => {
                if (res.ok) {
                  audioBytesSent += int16.byteLength;
                  document.getElementById('stat-audio').innerText = Math.round(audioBytesSent / 1024) + ' KB (UDP)';
                } else {
                  throw new Error('Relay HTTP ' + res.status);
                }
              })
              .catch(() => {
                // Fallback nếu chạy trực tiếp không qua Flask: gửi HTTP POST tới ESP32
                const blob = new Blob([int16.buffer], { type: 'application/octet-stream' });
                const fd = new FormData();
                fd.append('a', blob, 'audio.pcm');
                fetch('http://' + esp_ip + '/api/stream/audio_pcm', { method: 'POST', body: fd })
                  .then(r => {
                    if (r.ok) {
                      audioBytesSent += int16.byteLength;
                      document.getElementById('stat-audio').innerText = Math.round(audioBytesSent / 1024) + ' KB (HTTP)';
                    }
                  })
                  .catch(() => {});
              })
              .finally(() => { isSendingAudio = false; });
          }
        };
      }

      s_tabStream.getVideoTracks()[0].onended = () => {
        stopBrowserTabShare();
      };
    }

    function stopBrowserTabShare() {
      if (s_tabInterval) { clearInterval(s_tabInterval); s_tabInterval = null; }
      if (s_tabStream) { s_tabStream.getTracks().forEach(t => t.stop()); s_tabStream = null; }
      if (s_tabAudioCtx) { s_tabAudioCtx.close(); s_tabAudioCtx = null; }
      const esp_ip = document.getElementById('esp_ip').value.trim() || '192.168.1.82';
      fetch('http://' + esp_ip + '/api/stream/stop', { method: 'POST' }).catch(()=>{});
      const dot = document.getElementById('dot');
      const dotText = document.getElementById('dot-text');
      dot.classList.remove('active');
      dotText.innerText = 'IDLE';
      dotText.style.color = '#64748b';
    }

    // ==========================================
    // CÁC HÀM ĐIỀU KHIỂN YOUTUBE ONLINE PLAYLIST
    // ==========================================
    function setPlaylistUrl(u) {
      document.getElementById('playlist_url').value = u;
    }

    async function loadPlaylist() {
      const url = document.getElementById('playlist_url').value.trim();
      const esp_ip = document.getElementById('esp_ip').value.trim() || '192.168.1.82';
      const msg = document.getElementById('pl-load-msg');
      if (!url) {
        if (msg) { msg.style.color = "#ef4444"; msg.innerText = "❌ Vui lòng nhập link YouTube Playlist!"; }
        return alert("Vui lòng nhập link YouTube Playlist!");
      }

      const btn = document.getElementById('btn-load-playlist') || (typeof event !== 'undefined' ? event.target : null);
      const oldTxt = btn ? btn.innerText : "📥 Nạp Playlist Vào Trạm";
      if (btn) { btn.innerText = "⏳ Đang tải..."; btn.disabled = true; }
      if (msg) {
        msg.style.color = "#f59e0b";
        msg.innerText = "⏳ Đang phân tích YouTube Playlist bằng yt-dlp... Vui lòng đợi trong giây lát (khoảng 3-6 giây).";
      }

      try {
        const res = await fetch('/api/playlist/load', {
          method: 'POST',
          headers: {'Content-Type': 'application/json'},
          body: JSON.stringify({ url, esp_ip })
        });
        const data = await res.json();
        if (data.status === 'ok') {
          renderPlaylistUI(data);
          if (msg) {
            msg.style.color = "#10b981";
            msg.innerText = `✅ Đã nạp thành công ${data.count} bài hát từ '${data.playlist_name || 'Playlist'}' vào Trạm! Bấm Play trên trạm hoặc web để phát.`;
          }
        } else {
          if (msg) {
            msg.style.color = "#ef4444";
            msg.innerText = "❌ Lỗi: " + (data.error || "Không rõ");
          }
          alert("Lỗi tải playlist: " + (data.error || "Không rõ"));
        }
      } catch (err) {
        if (msg) {
          msg.style.color = "#ef4444";
          msg.innerText = "❌ Lỗi kết nối tới Transcoder: " + err;
        }
        alert("Lỗi kết nối tới Transcoder: " + err);
      } finally {
        if (btn) { btn.innerText = oldTxt; btn.disabled = false; }
      }
    }

    function renderPlaylistUI(pl) {
      const box = document.getElementById('playlist-box');
      box.style.display = 'block';
      document.getElementById('pl-title').innerText = pl.playlist_name || 'YouTube Playlist';
      document.getElementById('pl-count').innerText = (pl.tracks ? pl.tracks.length : 0) + ' bài hát';

      const coverImg = document.getElementById('pl-cover');
      if (coverImg) {
        if (pl.cover_url) {
          coverImg.src = pl.cover_url;
        } else if (pl.tracks && pl.tracks.length > 0 && pl.tracks[0].thumbnail) {
          coverImg.src = pl.tracks[0].thumbnail;
        }
      }

      const listDiv = document.getElementById('track-list');
      listDiv.innerHTML = '';
      (pl.tracks || []).forEach((t, idx) => {
        const row = document.createElement('div');
        row.id = 'track-row-' + idx;
        row.style.display = 'flex';
        row.style.justifyContent = 'space-between';
        row.style.alignItems = 'center';
        row.style.padding = '6px 10px';
        row.style.borderBottom = '1px solid #1e293b';
        row.style.cursor = 'pointer';
        row.style.fontSize = '0.82rem';
        row.onmouseover = () => { row.style.background = 'rgba(245,158,11,0.1)'; };
        row.onmouseout = () => { 
          if (row.dataset.active !== 'true') row.style.background = 'transparent'; 
        };
        row.onclick = () => { playTrackIndex(idx); };

        const mins = Math.floor(t.duration / 60);
        const secs = t.duration % 60;
        const durStr = t.duration_str || `${mins}:${secs < 10 ? '0' : ''}${secs}`;
        const thumbHtml = t.thumbnail ? `<img src="${t.thumbnail}" style="width:38px; height:26px; border-radius:3px; object-fit:cover; flex-shrink:0;" onerror="this.style.display='none'">` : '';

        row.innerHTML = `
          <div style="display:flex; align-items:center; gap:8px; overflow:hidden; text-overflow:ellipsis; white-space:nowrap; max-width:80%;">
            <span style="color:var(--amber); font-weight:600; min-width:22px; font-size:0.75rem;">#${idx+1}</span>
            ${thumbHtml}
            <span style="color:#fff;" title="${t.title}">${t.title}</span>
          </div>
          <div style="display:flex; align-items:center; gap:8px;">
            <span style="color:var(--subtext); font-size:0.75rem;">${durStr}</span>
            <button class="btn btn-warning" style="padding:4px 8px; font-size:0.7rem;" onclick="event.stopPropagation(); playTrackIndex(${idx})">▶</button>
          </div>
        `;
        listDiv.appendChild(row);
      });
    }

    async function saveCurrentPlaylist() {
      const msg = document.getElementById('pl-action-msg');
      try {
        const res = await fetch('/api/playlist/save', {
          method: 'POST',
          headers: {'Content-Type': 'application/json'},
          body: JSON.stringify({})
        });
        const data = await res.json();
        if (data.status === 'ok') {
          if (msg) {
            msg.style.color = '#10b981';
            msg.innerText = `✅ Đã lưu vào file '${data.filename}'`;
            setTimeout(() => { if (msg) msg.innerText = ''; }, 4000);
          }
          const badge = document.getElementById('pl-saved-badge');
          if (badge) badge.style.display = 'inline-block';
          fetchSavedPlaylists();
        } else {
          alert('Lỗi lưu playlist: ' + (data.error || ''));
        }
      } catch (e) {
        alert('Lỗi kết nối: ' + e);
      }
    }

    function exportCurrentPlaylist() {
      window.open('/api/playlist/export', '_blank');
    }

    function exportSavedPlaylist(filename) {
      window.open('/api/playlist/export?filename=' + encodeURIComponent(filename), '_blank');
    }

    async function fetchSavedPlaylists() {
      try {
        const res = await fetch('/api/playlist/saved');
        const data = await res.json();
        const container = document.getElementById('saved-playlists-list');
        const countSpan = document.getElementById('saved-pl-count');
        if (countSpan) countSpan.innerText = (data.playlists || []).length;
        if (!container) return;

        if (!data.playlists || data.playlists.length === 0) {
          container.innerHTML = '<div style="color:#64748b; font-size:0.78rem; padding:8px;">Chưa có playlist JSON nào được lưu</div>';
          return;
        }

        container.innerHTML = '';
        data.playlists.forEach(pl => {
          const card = document.createElement('div');
          card.style.background = '#0b1120';
          card.style.border = '1px solid #1e293b';
          card.style.borderRadius = '6px';
          card.style.padding = '8px';
          card.style.display = 'flex';
          card.style.gap = '8px';
          card.style.alignItems = 'center';
          card.style.justifyContent = 'space-between';

          const thumb = pl.cover_url || 'data:image/svg+xml;utf8,<svg xmlns="http://www.w3.org/2000/svg" width="48" height="48"><rect width="48" height="48" fill="%231e293b"/><text x="50%" y="54%" font-size="18" text-anchor="middle" fill="%23f59e0b">🎵</text></svg>';

          card.innerHTML = `
            <div style="display:flex; gap:8px; align-items:center; overflow:hidden; flex:1;">
              <img src="${thumb}" style="width:44px; height:44px; border-radius:5px; object-fit:cover; flex-shrink:0; border:1px solid #334155;">
              <div style="overflow:hidden;">
                <div style="font-weight:600; font-size:0.8rem; color:#f8fafc; white-space:nowrap; overflow:hidden; text-overflow:ellipsis;" title="${pl.playlist_name}">${pl.playlist_name}</div>
                <div style="font-size:0.7rem; color:var(--subtext);">${pl.total_tracks} bài • ${pl.saved_at.split(' ')[0]}</div>
              </div>
            </div>
            <div style="display:flex; gap:4px; flex-shrink:0;">
              <button class="btn btn-warning" style="padding:4px 8px; font-size:0.7rem;" title="Nạp và phát ngay xuống Trạm ESP32" onclick="loadSavedPlaylist('${pl.filename}')">▶</button>
              <button class="btn btn-outline" style="padding:4px 6px; font-size:0.7rem;" title="Tải file JSON về máy" onclick="exportSavedPlaylist('${pl.filename}')">📥</button>
              <button class="btn btn-danger" style="padding:4px 6px; font-size:0.7rem;" title="Xóa playlist này" onclick="deleteSavedPlaylist('${pl.filename}')">🗑️</button>
            </div>
          `;
          container.appendChild(card);
        });
      } catch (e) {}
    }

    async function loadSavedPlaylist(filename) {
      const esp_ip = (document.getElementById('esp_ip') ? document.getElementById('esp_ip').value.trim() : '') || '192.168.1.82';
      const msg = document.getElementById('pl-load-msg');
      if (msg) {
        msg.style.color = '#f59e0b';
        msg.innerText = `⏳ Đang nạp nhanh playlist từ '${filename}' xuống Trạm...`;
      }
      try {
        const res = await fetch('/api/playlist/load_saved', {
          method: 'POST',
          headers: {'Content-Type': 'application/json'},
          body: JSON.stringify({ filename, esp_ip })
        });
        const data = await res.json();
        if (data.status === 'ok') {
          renderPlaylistUI(data);
          if (msg) {
            msg.style.color = '#10b981';
            msg.innerText = `⚡ Đã nạp thành công ${data.count} bài hát từ '${data.playlist_name}' trong 0.05s!`;
          }
          const badge = document.getElementById('pl-saved-badge');
          if (badge) badge.style.display = 'inline-block';
        } else {
          alert('Lỗi nạp playlist: ' + (data.error || ''));
        }
      } catch (e) {
        alert('Lỗi kết nối: ' + e);
      }
    }

    async function deleteSavedPlaylist(filename) {
      if (!confirm(`Bạn có chắc muốn xóa playlist đã lưu '${filename}' không?`)) return;
      try {
        const res = await fetch('/api/playlist/delete_saved', {
          method: 'POST',
          headers: {'Content-Type': 'application/json'},
          body: JSON.stringify({ filename })
        });
        const data = await res.json();
        if (data.status === 'ok') {
          fetchSavedPlaylists();
        } else {
          alert('Lỗi xóa: ' + (data.error || ''));
        }
      } catch (e) {
        alert('Lỗi: ' + e);
      }
    }

    async function importPlaylistFromFile(ev) {
      const file = ev.target.files[0];
      if (!file) return;
      const esp_ip = (document.getElementById('esp_ip') ? document.getElementById('esp_ip').value.trim() : '') || '192.168.1.82';
      const fd = new FormData();
      fd.append('file', file);
      fd.append('esp_ip', esp_ip);

      const msg = document.getElementById('pl-load-msg');
      if (msg) {
        msg.style.color = '#f59e0b';
        msg.innerText = `⏳ Đang nhập playlist từ tệp '${file.name}'...`;
      }

      try {
        const res = await fetch('/api/playlist/import', {
          method: 'POST',
          body: fd
        });
        const data = await res.json();
        if (data.status === 'ok') {
          renderPlaylistUI(data);
          if (msg) {
            msg.style.color = '#10b981';
            msg.innerText = `✅ Đã nhập thành công ${data.count} bài hát từ file '${file.name}'!`;
          }
          fetchSavedPlaylists();
        } else {
          alert('Lỗi nhập file: ' + (data.error || ''));
        }
      } catch (e) {
        alert('Lỗi kết nối: ' + e);
      } finally {
        ev.target.value = '';
      }
    }

    async function playTrackIndex(idx) {
      try {
        const res = await fetch('/api/playlist/play', {
          method: 'POST',
          headers: {'Content-Type': 'application/json'},
          body: JSON.stringify({ index: idx })
        });
        const data = await res.json();
        if (data.status === 'ok') {
          highlightActiveTrack(idx);
        } else {
          alert("Lỗi phát bài: " + (data.error || ""));
        }
      } catch (err) {
        alert("Lỗi: " + err);
      }
    }

    function highlightActiveTrack(idx) {
      const rows = document.querySelectorAll('#track-list > div');
      rows.forEach((r, i) => {
        if (i === idx) {
          r.dataset.active = 'true';
          r.style.background = 'rgba(245,158,11,0.25)';
          r.style.borderLeft = '3px solid var(--amber)';
        } else {
          r.dataset.active = 'false';
          r.style.background = 'transparent';
          r.style.borderLeft = 'none';
        }
      });
    }

    async function nextTrack() {
      const res = await fetch('/api/playlist/next', { method: 'POST' });
      const data = await res.json();
      if (data.status === 'ok') highlightActiveTrack(data.index);
    }

    async function prevTrack() {
      const res = await fetch('/api/playlist/prev', { method: 'POST' });
      const data = await res.json();
      if (data.status === 'ok') highlightActiveTrack(data.index);
    }

    async function stopPlaylist() {
      await fetch('/api/playlist/stop', { method: 'POST' });
      highlightActiveTrack(-1);
    }

    async function togglePlayTrack() {
      await fetch('/api/pause', { method: 'POST' });
    }

    async function fetchStationLogs() {
      const esp_ip = (document.getElementById('esp_ip') ? document.getElementById('esp_ip').value.trim() : '') || '192.168.1.82';
      try {
        const res = await fetch('http://' + esp_ip + '/api/logs?limit=80&format=text');
        if (res.ok) {
          const txt = await res.text();
          const box = document.getElementById('station-log-box');
          if (box) {
            const lines = txt.split(String.fromCharCode(10));
            let html = '';
            for (let l of lines) {
              if (!l) continue;
              let col = '#94a3b8';
              if (l.includes('[ERROR]') || l.includes('❌') || l.includes('Error')) col = '#f87171';
              else if (l.includes('[WARN]') || l.includes('⚠️') || l.includes('Warning')) col = '#fbbf24';
              else if (l.includes('[INFO]') || l.includes('✅') || l.includes('🎵')) col = '#38bdf8';
              const esc = l.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
              html += `<div style="color:${col};">${esc}</div>`;
            }
            box.innerHTML = html || '<div style="color:#64748b;">Chưa có log mới</div>';
            box.scrollTop = box.scrollHeight;
          }
        }
      } catch(e) {}
    }
    setInterval(fetchStationLogs, 2000);

    function clearStationLogView() {
      const box = document.getElementById('station-log-box');
      if (box) box.innerHTML = '<div style="color:#64748b;">Đã xóa màn hình log</div>';
    }

    // Tự động khôi phục danh sách Playlist đã lưu trong bộ đệm khi mở trang Web
    window.addEventListener('DOMContentLoaded', () => {
      fetchSavedPlaylists();
      fetch('/api/playlist/info')
        .then(r => r.json())
        .then(data => {
          if (data && data.tracks && data.tracks.length > 0) {
            renderPlaylistUI(data);
            if (data.current_index >= 0) highlightActiveTrack(data.current_index);
            const msg = document.getElementById('pl-load-msg');
            if (msg) {
              msg.style.color = "#10b981";
              msg.innerText = `📂 Đã khôi phục ${data.count} bài hát từ '${data.playlist_name || 'Playlist'}'`;
            }
          }
        }).catch(() => {});
    });
  </script>
</body>
</html>
"""

def _make_cors_headers():
    origin = request.headers.get("Origin") or "*"
    req_hdrs = request.headers.get("Access-Control-Request-Headers", "Content-Type, Authorization, *")
    return {
        "Access-Control-Allow-Origin": origin,
        "Access-Control-Allow-Methods": "GET, POST, OPTIONS, PUT, DELETE",
        "Access-Control-Allow-Headers": req_hdrs,
        "Access-Control-Allow-Private-Network": "true",
        "Access-Control-Allow-Credentials": "true",
        "Access-Control-Max-Age": "86400"
    }

@app.after_request
def add_cors_headers(response):
    for k, v in _make_cors_headers().items():
        response.headers[k] = v
    return response

@app.route("/<path:dummy>", methods=["OPTIONS"])
@app.route("/", methods=["OPTIONS"])
def api_options(dummy=""):
    resp = Response("", status=204)
    for k, v in _make_cors_headers().items():
        resp.headers[k] = v
    return resp

@app.route("/")
def index():
    cfg = load_config()
    return render_template_string(HTML_DASHBOARD, cfg=cfg)

@app.route("/favicon.ico")
def favicon():
    return Response("", status=204)

@app.route("/api/status", methods=["GET"])
def api_status():
    return jsonify(session.get_status())

@app.route("/api/preview.jpg", methods=["GET"])
def api_preview():
    if session.last_frame_jpeg:
        return Response(session.last_frame_jpeg, mimetype="image/jpeg")
    # Trả về 1 ảnh đen rỗng nếu chưa có frame
    empty_jpeg = b'\xff\xd8\xff\xe0\x00\x10JFIF\x00\x01\x01\x01\x00H\x00H\x00\x00\xff\xdb\x00C\x00\x08\x06\x06\x07\x06\x05\x08\x07\x07\x07\t\t\x08\n\x0c\x14\r\x0c\x0b\x0b\x0c\x19\x12\x13\x0f\x14\x1d\x1a\x1f\x1e\x1d\x1a\x1c\x1c $.\' \",#\x1c\x1c(7),01444\x1f\'9=82<.342\xff\xc0\x00\x0b\x08\x00\x10\x00\x10\x01\x01\x11\x00\xff\xc4\x00\x1f\x00\x00\x01\x05\x01\x01\x01\x01\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x01\x02\x03\x04\x05\x06\x07\x08\t\n\x0b\xff\xda\x00\x08\x01\x01\x00\x00?\x00\xbf\x00\xff\xd9'
    return Response(empty_jpeg, mimetype="image/jpeg")

@app.route("/api/stream.mjpg", methods=["GET"])
def api_stream_mjpg():
    """Live MJPEG preview stream thời gian thực (15 FPS) cho Web Dashboard"""
    def generate():
        last_sent = None
        while session.is_running:
            with session.frame_cond:
                if session.last_frame_jpeg is last_sent and session.is_running:
                    session.frame_cond.wait(timeout=0.25)
                frame = session.last_frame_jpeg
            if frame and frame is not last_sent:
                last_sent = frame
                yield (b'--frame\r\n'
                       b'Content-Type: image/jpeg\r\n'
                       b'Content-Length: ' + str(len(frame)).encode('ascii') + b'\r\n\r\n' +
                       frame + b'\r\n')
            elif not session.is_running:
                break
    return Response(generate(), mimetype='multipart/x-mixed-replace; boundary=frame')

@app.route("/api/start", methods=["POST", "OPTIONS"])
def api_start():
    if request.method == "OPTIONS":
        return "", 204
    data = request.get_json() or {}
    url = data.get("url", "").strip()
    esp_ip = data.get("esp_ip", "192.168.4.1").strip()
    fps = int(data.get("fps", 15))
    resolution = data.get("resolution", "240x240")
    volume = int(data.get("volume", 100))

    if not url:
        return jsonify({"status": "error", "error": "Thiếu URL video"}), 400

    cfg = load_config()
    cfg["esp_ip"] = esp_ip
    cfg["fps"] = fps
    cfg["resolution"] = resolution
    cfg["last_url"] = url
    cfg["volume"] = volume
    save_config(cfg)

    # 1. Dừng Playlist Manager ngay lập tức để không xung đột đồng bộ với Video Stream
    playlist_mgr.stop()

    try:
        res = session.start(url, esp_ip, fps, resolution, volume)
        return jsonify(res)
    except Exception as e:
        logger.error(f"Lỗi khởi động stream: {e}", exc_info=True)
        return jsonify({"status": "error", "error": str(e)}), 500

@app.route("/api/pause", methods=["POST", "OPTIONS"])
def api_pause():
    if request.method == "OPTIONS":
        return "", 204
    return jsonify(session.pause())

@app.route("/api/stop", methods=["POST", "OPTIONS"])
def api_stop():
    if request.method == "OPTIONS":
        return "", 204
    playlist_mgr.stop()
    res = session.stop()
    try:
        import requests
        cfg = load_config()
        esp_ip = cfg.get("esp_ip", session.esp_ip)
        requests.post(f"http://{esp_ip}/api/stream/stop", timeout=0.8)
    except Exception:
        pass
    return jsonify(res)

@app.route("/api/playlist/load", methods=["POST", "OPTIONS"])
def api_playlist_load():
    if request.method == "OPTIONS":
        return "", 204
    data = request.get_json() or {}
    url = data.get("url", "").strip()
    esp_ip = data.get("esp_ip", session.esp_ip).strip()
    if not url:
        return jsonify({"status": "error", "error": "Thiếu URL playlist hoặc tên bài hát"}), 400
    try:
        # Nếu người dùng nhập tên bài hát hoặc link Zing MP3 -> Tự động tìm & phát từ Zing MP3
        if not url.startswith("http") or "zingmp3.vn" in url:
            q = url
            if "zingmp3.vn" in url and "q=" in url:
                q = urllib.parse.unquote(url.split("q=", 1)[1].split("&")[0])
            res = playlist_mgr.search_and_play_zing(q, esp_ip)
            return jsonify(res)
        res = playlist_mgr.load_playlist(url, esp_ip)
        return jsonify(res)
    except Exception as e:
        logger.error(f"Lỗi tải playlist: {e}", exc_info=True)
        return jsonify({"status": "error", "error": str(e)}), 500


@app.route("/api/zing/search_play", methods=["POST", "GET", "OPTIONS"])
def api_zing_search_play():
    if request.method == "OPTIONS":
        return "", 204
    data = (request.get_json(silent=True) or {}) if request.method == "POST" else {}
    query = (data.get("query") or request.args.get("query") or data.get("q") or request.args.get("q") or "").strip()
    esp_ip = (data.get("esp_ip") or request.args.get("esp_ip") or session.esp_ip).strip()
    limit = int(data.get("limit") or request.args.get("limit") or 12)
    if not query:
        return jsonify({"status": "error", "error": "Thiếu tên bài hát/ca sĩ (query)"}), 400
    try:
        res = playlist_mgr.search_and_play_zing(query, esp_ip=esp_ip, limit=limit)
        return jsonify(res)
    except Exception as e:
        logger.error(f"Lỗi api_zing_search_play: {e}", exc_info=True)
        return jsonify({"status": "error", "error": str(e)}), 500


@app.route("/api/zing/lyrics", methods=["GET", "POST", "OPTIONS"])
def api_zing_lyrics():
    if request.method == "OPTIONS":
        return "", 204
    idx = playlist_mgr.current_index
    if 0 <= idx < len(playlist_mgr.tracks):
        t = playlist_mgr.tracks[idx]
        if HAS_ZING_HELPER and not t.get("lyrics"):
            t["lyrics"] = zing_client.get_synced_lyrics(
                song_id=t.get("id", "") if t.get("source") == "zingmp3" else "",
                title=t.get("raw_title") or t.get("title", ""),
                artist=t.get("artist", "")
            )
        return jsonify({
            "status": "ok",
            "title": t.get("title", ""),
            "lines": t.get("lyrics") or []
        })
    return jsonify({"status": "empty", "lines": []})

@app.route("/api/playlist/play", methods=["POST", "OPTIONS"])
def api_playlist_play():
    if request.method == "OPTIONS":
        return "", 204
    data = request.get_json() or {}
    index = int(data.get("index", 0))
    res = playlist_mgr.play_track(index)
    return jsonify(res)

@app.route("/api/playlist/next", methods=["POST", "OPTIONS"])
def api_playlist_next():
    if request.method == "OPTIONS":
        return "", 204
    return jsonify(playlist_mgr.next_track())

@app.route("/api/playlist/prev", methods=["POST", "OPTIONS"])
def api_playlist_prev():
    if request.method == "OPTIONS":
        return "", 204
    return jsonify(playlist_mgr.prev_track())

@app.route("/api/playlist/stop", methods=["POST", "OPTIONS"])
def api_playlist_stop():
    if request.method == "OPTIONS":
        return "", 204
    return jsonify(playlist_mgr.stop())

@app.route("/api/playlist/info", methods=["GET"])
def api_playlist_info():
    return jsonify({
        "playlist_name": playlist_mgr.playlist_name,
        "playlist_url": playlist_mgr.playlist_url,
        "cover_url": playlist_mgr.cover_url,
        "current_index": playlist_mgr.current_index,
        "is_playing": playlist_mgr.is_playing,
        "count": len(playlist_mgr.tracks),
        "tracks": playlist_mgr.tracks
    })

@app.route("/api/playlist/save", methods=["POST", "OPTIONS"])
def api_playlist_save():
    if request.method == "OPTIONS":
        return "", 204
    data = request.get_json() or {}
    filename = data.get("filename")
    custom_name = data.get("name")
    try:
        res = playlist_mgr.save_to_json(filename=filename, custom_name=custom_name)
        return jsonify(res)
    except Exception as e:
        return jsonify({"status": "error", "error": str(e)}), 400

@app.route("/api/playlist/saved", methods=["GET", "OPTIONS"])
def api_playlist_saved():
    if request.method == "OPTIONS":
        return "", 204
    items = playlist_mgr.list_saved_playlists()
    return jsonify({"status": "ok", "playlists": items, "count": len(items)})

@app.route("/api/playlist/load_saved", methods=["POST", "OPTIONS"])
def api_playlist_load_saved():
    if request.method == "OPTIONS":
        return "", 204
    data = request.get_json() or {}
    filename = data.get("filename", "").strip()
    esp_ip = data.get("esp_ip", session.esp_ip).strip()
    if not filename:
        return jsonify({"status": "error", "error": "Thiếu tên file playlist"}), 400
    try:
        res = playlist_mgr.load_from_json(filename, esp_ip)
        return jsonify(res)
    except Exception as e:
        logger.error(f"Lỗi nạp playlist từ file {filename}: {e}")
        return jsonify({"status": "error", "error": str(e)}), 500

@app.route("/api/playlist/load_latest", methods=["POST", "GET", "OPTIONS"])
def api_playlist_load_latest():
    if request.method == "OPTIONS":
        return "", 204

    esp_ip = ""
    if request.is_json and request.get_json():
        esp_ip = (request.get_json().get("esp_ip") or "").strip()
    if not esp_ip:
        esp_ip = (request.args.get("esp_ip") or "").strip()
    if not esp_ip:
        esp_ip = request.remote_addr or session.esp_ip

    logger.info(f"📡 Trạm Decor ESP32 ({esp_ip}) yêu cầu nạp Playlist Online mới nhất từ PC Companion...")

    # 1. Tìm trong danh sách playlist đã lưu trong thư mục playlists/ (sắp xếp giảm dần theo thời gian)
    saved_items = playlist_mgr.list_saved_playlists()
    data = None
    loaded_name = ""

    if saved_items:
        latest = saved_items[0]
        filename = latest.get("filename", "")
        target_fn = os.path.basename(filename)
        fpath = os.path.join(playlist_mgr.playlists_dir, target_fn)
        if os.path.exists(fpath):
            try:
                with open(fpath, "r", encoding="utf-8") as f:
                    data = json.load(f)
                loaded_name = data.get("playlist_name") or latest.get("playlist_name", "YouTube Playlist")
                logger.info(f"📂 Đã nạp playlist mới nhất từ nhật ký PC: '{filename}' ('{loaded_name}', {len(data.get('tracks', []))} bài)")
            except Exception as e:
                logger.error(f"Lỗi đọc file nhật ký {fpath}: {e}")

    # 2. Nếu chưa có file lưu, kiểm tra bộ nhớ tạm / cache hiện tại
    if (not data or not data.get("tracks")) and playlist_mgr.tracks:
        data = {
            "playlist_name": playlist_mgr.playlist_name or "YouTube Playlist",
            "tracks": playlist_mgr.tracks
        }
        loaded_name = playlist_mgr.playlist_name or "YouTube Playlist"
        logger.info(f"📂 Sử dụng playlist từ bộ nhớ tạm ({len(playlist_mgr.tracks)} bài)")

    # 3. Nếu cả 2 đều rỗng -> báo trống cho trạm
    if not data or not data.get("tracks"):
        logger.warning("⚠️ Nhật ký playlist trên PC hoàn toàn trống!")
        return jsonify({
            "status": "empty",
            "count": 0,
            "message": "Nhật ký playlist trên PC trống, chưa có danh sách nào được lưu"
        })

    # Cập nhật trạng thái playlist_mgr trên PC trong background để đồng bộ phát khi trạm chọn bài
    def _async_apply():
        try:
            time.sleep(0.1) # Nhường cho ESP32 nhận xong response HTTP 200 trước, tránh deadlock
            playlist_mgr._apply_playlist_data(data, esp_ip)
        except Exception as err:
            logger.error(f"Lỗi đồng bộ ngầm playlist: {err}")

    threading.Thread(target=_async_apply, daemon=True).start()

    # Trả về ngay danh sách bài hát cho ESP32 nạp và hiển thị tức thì
    tracks_list = [
        {"title": t.get("title", ""), "duration": t.get("duration", 180), "id": t.get("id", "")}
        for t in data.get("tracks", [])[:24]
    ]
    return jsonify({
        "status": "ok",
        "playlist_name": loaded_name,
        "count": len(tracks_list),
        "tracks": tracks_list
    })


@app.route("/api/playlist/delete_saved", methods=["POST", "OPTIONS"])
def api_playlist_delete_saved():
    if request.method == "OPTIONS":
        return "", 204
    data = request.get_json() or {}
    filename = data.get("filename", "").strip()
    if not filename:
        return jsonify({"status": "error", "error": "Thiếu tên file"}), 400
    res = playlist_mgr.delete_saved_playlist(filename)
    return jsonify(res)

@app.route("/api/playlist/export", methods=["GET"])
def api_playlist_export():
    import urllib.parse
    filename = request.args.get("filename", "").strip()
    if filename:
        target_fn = os.path.basename(filename)
        fpath = os.path.join(playlist_mgr.playlists_dir, target_fn)
        if not os.path.exists(fpath):
            return jsonify({"status": "error", "error": "Không tìm thấy file"}), 404
        with open(fpath, "r", encoding="utf-8") as f:
            content = f.read()
        out_fn = target_fn
    else:
        cover = playlist_mgr.cover_url or (playlist_mgr.tracks[0].get("thumbnail", "") if playlist_mgr.tracks else "")
        payload = {
            "playlist_name": playlist_mgr.playlist_name or "YouTube_Playlist",
            "playlist_url": playlist_mgr.playlist_url or "",
            "cover_url": cover,
            "saved_at": time.strftime("%Y-%m-%d %H:%M:%S"),
            "total_tracks": len(playlist_mgr.tracks),
            "tracks": playlist_mgr.tracks
        }
        content = json.dumps(payload, ensure_ascii=False, indent=2)
        safe_name = re.sub(r'[\\/*?:"<>|\s]+', '_', playlist_mgr.playlist_name or "playlist").strip('_')
        out_fn = f"{safe_name}.json"

    resp = Response(content, mimetype="application/json")
    resp.headers["Content-Disposition"] = f"attachment; filename*=UTF-8''{urllib.parse.quote(out_fn)}"
    return resp

@app.route("/api/playlist/import", methods=["POST", "OPTIONS"])
def api_playlist_import():
    if request.method == "OPTIONS":
        return "", 204
    esp_ip = request.form.get("esp_ip", session.esp_ip).strip()
    if "file" in request.files:
        file = request.files["file"]
        try:
            content = file.read().decode("utf-8")
            data = json.loads(content)
            res = playlist_mgr.import_from_json_data(data, esp_ip)
            return jsonify(res)
        except Exception as e:
            return jsonify({"status": "error", "error": f"Lỗi đọc file JSON: {e}"}), 400
    else:
        data = request.get_json() or {}
        try:
            res = playlist_mgr.import_from_json_data(data, esp_ip)
            return jsonify(res)
        except Exception as e:
            return jsonify({"status": "error", "error": str(e)}), 400

@app.route("/api/volume", methods=["POST", "OPTIONS"])
def api_volume():
    if request.method == "OPTIONS":
        return "", 204
    data = request.get_json() or {}
    vol = data.get("volume", 100)
    esp_ip = (data.get("esp_ip") or "").strip()
    return jsonify(session.set_volume(vol, esp_ip=esp_ip))

@app.route("/api/relay_audio", methods=["POST", "OPTIONS"])
def api_relay_audio():
    if request.method == "OPTIONS":
        return "", 204
    esp_ip = request.args.get("esp_ip", session.esp_ip)
    if not esp_ip:
        return jsonify({"status": "error", "error": "Thiếu IP ESP32"}), 400
    data = request.get_data()
    if data:
        try:
            import socket
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            sock.sendto(data, (esp_ip, 12345))
            sock.close()
            return jsonify({"status": "ok", "bytes": len(data)})
        except Exception as e:
            return jsonify({"status": "error", "error": str(e)}), 500
    return jsonify({"status": "empty"})

# ============================================================================
#                      HÀM KHỞI CHẠY CHÍNH (CLI & SERVER)
# ============================================================================
def main():
    import argparse
    parser = argparse.ArgumentParser(description="Trạm Chuyển Mã Transcoder cho ESP32-S3")
    parser.add_argument("url", nargs="?", default="", help="Đường link YouTube / Video cần stream ngay lập tức")
    parser.add_argument("--esp", default="", help="Địa chỉ IP của ESP32 (ví dụ: 192.168.1.15 hoặc 192.168.4.1)")
    parser.add_argument("--port", type=int, default=5050, help="Cổng Web Dashboard (mặc định: 5050)")
    parser.add_argument("--fps", type=int, default=15, help="Tốc độ khung hình (10-20 FPS)")
    parser.add_argument("--res", default="240x240", choices=["240x240", "240x320", "crop240"], help="Độ phân giải")
    args = parser.parse_args()

    cfg = load_config()
    esp_ip = args.esp if args.esp else cfg.get("esp_ip", "192.168.4.1")

    # Nếu truyền URL trực tiếp qua CLI
    if args.url:
        logger.info(f"Khởi động stream trực tiếp từ tham số CLI: {args.url}")
        session.start(args.url, esp_ip, args.fps, args.res, cfg.get("volume", 100))

    logger.info("="*65)
    logger.info("  🚀 TRẠM CHUYỂN MÃ (TRANSCODER) ESP32-S3 ĐÃ SẴN SÀNG")
    logger.info(f"  🌐 Mở Bảng Điều Khiển Web tại: http://localhost:{args.port}")
    logger.info(f"  📡 Đích đến ESP32 mặc định    : http://{esp_ip}")
    logger.info("="*65)

    # Chạy Web Server Flask (host='0.0.0.0' để điện thoại cùng Wi-Fi cũng truy cập được)
    app.run(host="0.0.0.0", port=args.port, debug=False, threaded=True)

if __name__ == "__main__":
    main()
