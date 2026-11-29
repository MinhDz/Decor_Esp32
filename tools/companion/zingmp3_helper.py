#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Trạm Decor ESP32 - Zing MP3 Music, Thumbnail Vinyl RGB565 & Synced Lyrics Client
Xử lý toàn bộ tác vụ nặng trên PC (DecorSpaceCompanion):
  1. Tìm kiếm bài hát / playlist trên Zing MP3 (kèm chữ ký HMAC-SHA512 v2 API & fallback).
  2. Lấy link stream .mp3 trực tiếp, thông tin bài hát, ca sĩ, thời lượng.
  3. Tải ảnh bìa (thumbnail), trích xuất 2 mã màu chủ đạo RGB565 và chuyển đổi sang mảng 64x64 RGB565 (8192 bytes)
     để hiển thị trực tiếp lên lòng Đĩa Than Vinyl xoay trên màn hình ST7789.
  4. Lấy lời bài hát đồng bộ thời gian (.lrc / word-by-word sentences từ Zing MP3 & LRCLIB)
     và chuẩn hóa thành mảng [time_ms, text] đẩy xuống ESP32.
"""

import io
import re
import time
import json
import hmac
import struct
import hashlib
import logging
import urllib.parse
import urllib.request
from typing import Optional
import requests

logger = logging.getLogger("ZingMp3Helper")

ZING_API_KEY = "X5BM3w8N7MKozC0B85o4KMlzLZKhV00y"
ZING_SECRET = b"acOrvUS15XRW2o9JksiK1KgQ6Vbds8ZW"
ZING_VERSION = "1.10.21"
ZING_BASE_URL = "https://zingmp3.vn"


def _sha256_hex(text: str) -> str:
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def _hmac512_hex(text: str, secret: bytes) -> str:
    return hmac.new(secret, text.encode("utf-8"), hashlib.sha512).hexdigest()


class ZingMp3Client:
    def __init__(self):
        self.session = requests.Session()
        self.session.headers.update({
            "User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36",
            "Referer": "https://zingmp3.vn/",
        })
        self._cookie_initialized = False

    def _ensure_cookies(self):
        if not self._cookie_initialized:
            try:
                self.session.get(ZING_BASE_URL, timeout=5)
                self._cookie_initialized = True
            except Exception as e:
                logger.warning(f"Không thể khởi tạo cookie zingmp3.vn: {e}")

    def _call_v2_api(self, path: str, params: dict) -> dict:
        self._ensure_cookies()
        ctime = str(int(time.time()))
        full_params = dict(params)
        full_params["ctime"] = ctime
        full_params["version"] = ZING_VERSION

        # Zing MP3 chỉ đưa ctime, id, type, page, count, version vào chuỗi ký
        sign_keys = ["ctime", "id", "type", "page", "count", "version"]
        msg_parts = []
        for k in sorted(sign_keys):
            if k in full_params and full_params[k] is not None and str(full_params[k]) != "":
                msg_parts.append(f"{k}={full_params[k]}")
        msg = "".join(msg_parts)
        sig = _hmac512_hex(path + _sha256_hex(msg), ZING_SECRET)

        full_params["sig"] = sig
        full_params["apiKey"] = ZING_API_KEY

        r = self.session.get(f"{ZING_BASE_URL}{path}", params=full_params, timeout=8)
        return r.json()

    def search_songs(self, query: str, limit: int = 10) -> list[dict]:
        """Tìm kiếm danh sách bài hát trên Zing MP3 theo tên bài hát / ca sĩ."""
        q = (query or "").strip()
        if not q:
            return []

        tracks = []

        # 1. Ưu tiên gọi Zing MP3 v2 search/multi để lấy encodeId mới + thumbnail độ phân giải cao
        try:
            data = self._call_v2_api("/api/v2/search/multi", {"q": q})
            if data.get("err") == 0 and isinstance(data.get("data"), dict):
                items = data["data"].get("songs") or []
                top = data["data"].get("top")
                if isinstance(top, dict) and top.get("objectType") == "song":
                    top_id = top.get("encodeId")
                    if top_id and not any(x.get("encodeId") == top_id for x in items):
                        items.insert(0, top)

                for item in items:
                    # streamingStatus == 1 là bài miễn phí (2 là VIP)
                    s_id = item.get("encodeId") or ""
                    if not s_id:
                        continue
                    title = (item.get("title") or "").strip()
                    artists = (item.get("artistsNames") or "").strip()
                    dur = int(item.get("duration") or 200)
                    thumb = item.get("thumbnailM") or item.get("thumbnail") or ""
                    is_vip = (int(item.get("streamingStatus") or 1) == 2)
                    tracks.append({
                        "id": s_id,
                        "title": f"{title} - {artists}" if artists else title,
                        "raw_title": title,
                        "artist": artists,
                        "duration": dur,
                        "duration_str": f"{dur // 60}:{dur % 60:02d}",
                        "thumbnail": thumb,
                        "is_vip": is_vip,
                        "source": "zingmp3"
                    })
                    if len(tracks) >= limit:
                        break
        except Exception as e:
            logger.warning(f"Lỗi tìm kiếm Zing v2 search/multi: {e}")

        # 2. Fallback sang ac.mp3.zing.vn nếu v2 chưa trả kết quả
        if not tracks:
            try:
                ac_url = f"http://ac.mp3.zing.vn/complete?type=artist,song,key,code&num={limit}&query={urllib.parse.quote(q)}"
                r = self.session.get(ac_url, timeout=6)
                ac_data = r.json()
                for block in ac_data.get("data", []):
                    for s in block.get("song", []):
                        s_id = s.get("id") or ""
                        if not s_id:
                            continue
                        title = (s.get("name") or "").strip()
                        artist = (s.get("artist") or "").strip()
                        dur = int(s.get("duration") or 200)
                        thumb_rel = s.get("thumb") or ""
                        thumb = f"https://photo-resize-zmp3.zmdcdn.me/w240_r1x1_jpeg/{thumb_rel}" if thumb_rel and not thumb_rel.startswith("http") else thumb_rel
                        tracks.append({
                            "id": s_id,
                            "title": f"{title} - {artist}" if artist else title,
                            "raw_title": title,
                            "artist": artist,
                            "duration": dur,
                            "duration_str": f"{dur // 60}:{dur % 60:02d}",
                            "thumbnail": thumb,
                            "is_vip": (str(s.get("streamingStatus", "1")) == "2"),
                            "source": "zingmp3"
                        })
                        if len(tracks) >= limit:
                            break
            except Exception as e:
                logger.warning(f"Lỗi fallback ac.mp3.zing.vn: {e}")

        # Ưu tiên đưa các bài không phải VIP lên đầu
        tracks.sort(key=lambda x: 1 if x.get("is_vip") else 0)
        return tracks[:limit]

    def get_song_info(self, song_id: str) -> dict:
        """Lấy chi tiết bài hát (tên, ca sĩ, thumbnail, thời lượng) từ encodeId."""
        try:
            res = self._call_v2_api("/api/v2/song/get/info", {"id": song_id})
            if res.get("err") == 0 and isinstance(res.get("data"), dict):
                d = res["data"]
                title = (d.get("title") or "").strip()
                artist = (d.get("artistsNames") or "").strip()
                dur = int(d.get("duration") or 200)
                thumb = d.get("thumbnailM") or d.get("thumbnail") or ""
                return {
                    "id": song_id,
                    "title": f"{title} - {artist}" if artist else title,
                    "raw_title": title,
                    "artist": artist,
                    "duration": dur,
                    "duration_str": f"{dur // 60}:{dur % 60:02d}",
                    "thumbnail": thumb,
                    "source": "zingmp3"
                }
        except Exception as e:
            logger.warning(f"Lỗi get_song_info({song_id}): {e}")
        return {}

    def get_stream_url(self, song_id: str, fallback_query: str = "") -> str:
        """Lấy direct MP3 stream URL (128kbps / 320kbps) từ Zing MP3."""
        try:
            res = self._call_v2_api("/api/v2/song/get/streaming", {"id": song_id})
            if res.get("err") == 0 and isinstance(res.get("data"), dict):
                d = res["data"]
                for q_key in ("320", "128"):
                    u = d.get(q_key)
                    if isinstance(u, str) and u.startswith("http"):
                        return u
        except Exception as e:
            logger.warning(f"Lỗi get_stream_url({song_id}): {e}")
        return ""

    def get_synced_lyrics(self, song_id: str = "", title: str = "", artist: str = "", max_lines: int = 120) -> list[dict]:
        """
        Lấy lời bài hát đồng bộ thời gian thực [{'t': ms, 'txt': '...'}] từ:
        1. Zing MP3 API v2 (/api/v2/lyric/get/lyric): sentences hoặc file .lrc
        2. Fallback LRCLIB (https://lrclib.net/api/search) cho bài hát tiếng Việt / quốc tế.
        """
        lines = []

        # 1. Thử lấy từ Zing MP3 API v2
        if song_id:
            try:
                res = self._call_v2_api("/api/v2/lyric/get/lyric", {"id": song_id})
                if res.get("err") == 0 and isinstance(res.get("data"), dict):
                    d = res["data"]
                    # 1A. Mảng sentences có timestamp từng từ
                    sentences = d.get("sentences")
                    if isinstance(sentences, list) and sentences:
                        for s in sentences:
                            words = s.get("words") or []
                            if not words:
                                continue
                            start_ms = int(words[0].get("startTime") or 0)
                            txt = " ".join(str(w.get("data") or "").strip() for w in words if w.get("data")).strip()
                            if txt:
                                lines.append({"t": start_ms, "txt": txt})
                    # 1B. Hoặc file .lrc
                    if not lines and d.get("file"):
                        r_lrc = self.session.get(d["file"], timeout=6)
                        if r_lrc.status_code == 200:
                            lines = parse_lrc_text(r_lrc.text)
            except Exception as e:
                logger.warning(f"Lỗi lấy lyric từ Zing MP3 ({song_id}): {e}")

        # 2. Fallback sang LRCLIB nếu bài hát trên Zing chưa có lyric
        if not lines and (title or artist):
            q_str = f"{title} {artist}".strip()
            # Nếu title đã có " - ", có thể tách ra
            if not artist and " - " in title:
                q_str = title.replace(" - ", " ").strip()
            try:
                url = f"https://lrclib.net/api/search?q={urllib.parse.quote(q_str)}"
                r = self.session.get(url, timeout=6)
                if r.status_code == 200:
                    arr = r.json()
                    if isinstance(arr, list):
                        for item in arr:
                            synced = item.get("syncedLyrics")
                            if synced:
                                lines = parse_lrc_text(synced)
                                if lines:
                                    break
                        if not lines:
                            for item in arr:
                                plain = item.get("plainLyrics")
                                if plain:
                                    raw_l = [l.strip() for l in plain.splitlines() if l.strip()]
                                    for idx, l in enumerate(raw_l):
                                        lines.append({"t": idx * 4000, "txt": l})
                                    break
            except Exception as e:
                logger.warning(f"Lỗi lấy lyric từ LRCLIB ({q_str}): {e}")

        return lines[:max_lines]


def parse_lrc_text(lrc_content: str) -> list[dict]:
    """Phân tích định dạng file .lrc chuẩn thành danh sách [{'t': ms, 'txt': '...'}]."""
    if not lrc_content:
        return []
    result = []
    pattern = re.compile(r"\[(\d{1,2}):(\d{2})(?:[.:](\d{1,3}))?\](.*)")
    for raw_line in lrc_content.splitlines():
        line = raw_line.strip()
        m = pattern.match(line)
        if not m:
            continue
        mins = int(m.group(1))
        secs = int(m.group(2))
        frac = m.group(3) or "0"
        if len(frac) == 1:
            ms_part = int(frac) * 100
        elif len(frac) == 2:
            ms_part = int(frac) * 10
        else:
            ms_part = int(frac[:3])
        total_ms = (mins * 60 + secs) * 1000 + ms_part
        txt = m.group(4).strip()
        # Bỏ qua các dòng metadata đầu bài nếu rỗng
        if txt:
            result.append({"t": total_ms, "txt": txt})
    result.sort(key=lambda x: x["t"])
    return result


def rgb888_to_rgb565(r: int, g: int, b: int) -> int:
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | ((b & 0xF8) >> 3)


def convert_thumbnail_to_rgb565_and_palette(image_url: str, size: int = 64) -> tuple[bytes, int, int]:
    """
    Tải ảnh thumbnail từ URL, resize/crop vuông 64x64 bằng Pillow,
    trả về:
      - raw_rgb565_bytes: 64*64*2 = 8192 bytes (Little-Endian uint16_t tương thích ESP32)
      - primary_rgb565: Mã màu chủ đạo 1 (tươi/sáng để làm viền Vinyl & thanh tiến trình)
      - accent_rgb565: Mã màu chủ đạo 2 (đồng bộ visualizer)
    """
    from PIL import Image, ImageEnhance

    r = requests.get(image_url, timeout=8, headers={"User-Agent": "Mozilla/5.0"})
    r.raise_for_status()

    img = Image.open(io.BytesIO(r.content)).convert("RGB")
    w, h = img.size
    if w != h:
        m = min(w, h)
        left = (w - m) // 2
        top = (h - m) // 2
        img = img.crop((left, top, left + m, top + m))

    img64 = img.resize((size, size), Image.Resampling.LANCZOS)
    img64 = ImageEnhance.Contrast(img64).enhance(1.12)
    img64 = ImageEnhance.Color(img64).enhance(1.18)

    # Trích xuất 2 màu chủ đạo rực rỡ nhất từ ảnh thumbnail
    small = img64.resize((16, 16), Image.Resampling.BILINEAR)
    pixels = list(small.getdata())
    vibrant_pixels = []
    for pr, pg, pb in pixels:
        mx = max(pr, pg, pb)
        mn = min(pr, pg, pb)
        sat = (mx - mn)
        lum = (pr * 299 + pg * 587 + pb * 114) // 1000
        if 45 <= lum <= 235 and sat >= 35:
            vibrant_pixels.append((sat, pr, pg, pb))

    primary_565 = 0x07FF  # Neon Cyan mặc định
    accent_565 = 0xF81F   # Neon Pink mặc định
    if vibrant_pixels:
        vibrant_pixels.sort(reverse=True)
        _, r1, g1, b1 = vibrant_pixels[0]
        # Tăng nhẹ độ sáng cho màn hình TFT nền tối
        r1 = min(255, int(r1 * 1.15) + 15)
        g1 = min(255, int(g1 * 1.15) + 15)
        b1 = min(255, int(b1 * 1.15) + 15)
        primary_565 = rgb888_to_rgb565(r1, g1, b1)

        mid_idx = len(vibrant_pixels) // 2
        _, r2, g2, b2 = vibrant_pixels[mid_idx]
        r2 = min(255, int(r2 * 1.15) + 15)
        g2 = min(255, int(g2 * 1.15) + 15)
        b2 = min(255, int(b2 * 1.15) + 15)
        accent_565 = rgb888_to_rgb565(r2, g2, b2)

    # Đóng gói mảng 64x64 uint16_t (Little-Endian '<H' cho ESP32 Xtensa)
    raw_buf = bytearray(size * size * 2)
    idx = 0
    for pr, pg, pb in img64.getdata():
        c565 = rgb888_to_rgb565(pr, pg, pb)
        struct.pack_into("<H", raw_buf, idx, c565)
        idx += 2

    return (bytes(raw_buf), primary_565, accent_565)


def push_track_metadata_to_esp32(esp_ip: str, track: dict, zing_client: Optional[ZingMp3Client] = None):
    """
    Đẩy đồng bộ Thumbnail 64x64 RGB565 (cho đĩa Vinyl xoay), màu chủ đạo (Theme động)
    và Lời bài hát đồng bộ thời gian (.lrc) xuống Trạm Decor ESP32.
    """
    if not esp_ip or not track:
        return
    client = zing_client or ZingMp3Client()
    thumb_url = (track.get("thumbnail") or "").strip()
    song_id = (track.get("id") or "").strip()
    raw_title = (track.get("raw_title") or track.get("title") or "").strip()
    artist = (track.get("artist") or "").strip()

    primary_565 = 0x07FF
    accent_565 = 0xF81F

    # 1. Tải & chuyển đổi Thumbnail sang 64x64 RGB565 đẩy xuống /api/media/cover_raw
    if thumb_url:
        try:
            raw_rgb565, primary_565, accent_565 = convert_thumbnail_to_rgb565_and_palette(thumb_url, 64)
            requests.post(
                f"http://{esp_ip}/api/media/cover_raw?c1={primary_565}&c2={accent_565}",
                files={"cover": ("cover.bin", raw_rgb565, "application/octet-stream")},
                timeout=3.5
            )
            logger.info(f"💿 [VINYL THUMBNAIL] Đã đẩy ảnh bìa 64x64 RGB565 ({len(raw_rgb565)}B) xuống Đĩa Vinyl ESP32!")
        except Exception as e:
            logger.warning(f"Không thể đẩy thumbnail RGB565 xuống ESP32: {e}")

    # 2. Lấy lời bài hát (.lrc) từ Zing MP3 / LRCLIB và đẩy xuống /api/media/lyrics
    try:
        lyrics = track.get("lyrics")
        if not lyrics:
            is_zing = (track.get("source") == "zingmp3") or (len(song_id) == 8 and song_id.startswith("Z"))
            lyrics = client.get_synced_lyrics(
                song_id=song_id if is_zing else "",
                title=raw_title,
                artist=artist,
                max_lines=100
            )
            track["lyrics"] = lyrics

        payload = {
            "title": track.get("title", ""),
            "primary_color": primary_565,
            "accent_color": accent_565,
            "lines": lyrics or []
        }
        requests.post(
            f"http://{esp_ip}/api/media/lyrics",
            json=payload,
            timeout=3.0
        )
        logger.info(f"🎤 [SYNCED LYRICS] Đã đẩy {len(lyrics or [])} câu lời bài hát đồng bộ xuống Trạm ESP32!")
    except Exception as e:
        logger.warning(f"Không thể đẩy lời bài hát xuống ESP32: {e}")


# Singleton tiện dụng
zing_client = ZingMp3Client()
