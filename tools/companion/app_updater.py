#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
App Updater - Kiem tra va tu dong/thu cong cap nhat DecorSpaceCompanion.exe tu GitHub Releases.
"""

import json
import logging
import os
import re
import subprocess
import sys
import tempfile
import urllib.request

from config import APP_VERSION, GITHUB_REPO

logger = logging.getLogger("AppUpdater")


def parse_version_tuple(ver_str: str) -> tuple[int, ...]:
    nums = re.findall(r"\d+", str(ver_str or ""))
    if not nums:
        return (0,)
    return tuple(int(n) for n in nums[:4])


def is_version_newer(latest_ver: str, current_ver: str = APP_VERSION) -> bool:
    a = parse_version_tuple(latest_ver)
    b = parse_version_tuple(current_ver)
    max_len = max(len(a), len(b))
    a = a + (0,) * (max_len - len(a))
    b = b + (0,) * (max_len - len(b))
    return a > b


def check_github_app_update(timeout: float = 8.0) -> dict:
    """Kiem tra phien ban moi nhat cua DecorSpaceCompanion.exe tren GitHub Releases."""
    api_url = f"https://api.github.com/repos/{GITHUB_REPO}/releases/latest"
    result = {
        "has_update": False,
        "current_version": APP_VERSION,
        "latest_version": APP_VERSION,
        "download_url": "",
        "asset_size": 0,
        "changelog": "",
        "release_url": f"https://github.com/{GITHUB_REPO}/releases",
        "error": "",
    }
    try:
        req = urllib.request.Request(
            api_url,
            headers={
                "Accept": "application/vnd.github+json",
                "User-Agent": "DecorSpaceCompanion-Updater/1.0",
            },
        )
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            data = json.loads(resp.read().decode("utf-8"))

        tag = (data.get("tag_name") or "").strip()
        result["latest_version"] = tag or APP_VERSION
        result["release_url"] = data.get("html_url") or result["release_url"]
        result["changelog"] = (data.get("body") or "").strip()

        for asset in data.get("assets", []):
            name = (asset.get("name") or "").lower()
            if name == "decorspacecompanion.exe" or name.endswith(".exe"):
                result["download_url"] = asset.get("browser_download_url") or ""
                result["asset_size"] = int(asset.get("size") or 0)
                break

        if tag and is_version_newer(tag, APP_VERSION) and result["download_url"]:
            result["has_update"] = True

    except Exception as e:
        result["error"] = str(e)
        logger.debug(f"Kiem tra cap nhat GitHub that bai: {e}")

    return result


def download_and_apply_app_update(download_url: str, progress_cb=None, on_before_restart=None) -> tuple[bool, str]:
    """Tai ban .exe moi tu GitHub va thay the file hien tai an toan."""
    if not download_url:
        return False, "Không tìm thấy đường dẫn tải tệp DecorSpaceCompanion.exe trên Release."

    if not getattr(sys, "frozen", False):
        return False, "Đang chạy từ mã nguồn Python (.py). Vui lòng dùng `git pull` hoặc chạy bản đóng gói .exe."

    exe_path = os.path.abspath(sys.executable)
    exe_dir = os.path.dirname(exe_path)
    new_exe_path = os.path.join(exe_dir, "DecorSpaceCompanion_new.exe")

    try:
        req = urllib.request.Request(
            download_url,
            headers={"User-Agent": "DecorSpaceCompanion-Updater/1.0"},
        )
        with urllib.request.urlopen(req, timeout=60) as resp:
            total = int(resp.headers.get("Content-Length") or 0)
            downloaded = 0
            with open(new_exe_path, "wb") as f:
                while True:
                    chunk = resp.read(65536)
                    if not chunk:
                        break
                    f.write(chunk)
                    downloaded += len(chunk)
                    if progress_cb and total > 0:
                        progress_cb(min(99, int(downloaded * 100 / total)))

        if os.path.getsize(new_exe_path) < 1024 * 1024:
            try:
                os.remove(new_exe_path)
            except Exception:
                pass
            return False, "Tệp tải về không hợp lệ (kích thước quá nhỏ)."

        if progress_cb:
            progress_cb(100)

        # Tao script .bat an de doi PID hien tai thoat -> ghi de .exe -> khoi dong lai
        pid = os.getpid()
        bat_path = os.path.join(tempfile.gettempdir(), "decor_companion_self_update.bat")
        bat_content = (
            "@echo off\r\n"
            "setlocal\r\n"
            f":waitloop\r\n"
            f"tasklist /FI \"PID eq {pid}\" 2>NUL | find /I \"{pid}\" >NUL\r\n"
            "if not errorlevel 1 (\r\n"
            "  timeout /t 1 /nobreak >NUL\r\n"
            "  goto waitloop\r\n"
            ")\r\n"
            "timeout /t 1 /nobreak >NUL\r\n"
            f"move /Y \"{new_exe_path}\" \"{exe_path}\" >NUL 2>&1\r\n"
            f"start \"\" \"{exe_path}\"\r\n"
            "del \"%~f0\" >NUL 2>&1\r\n"
        )
        with open(bat_path, "w", encoding="utf-8") as bf:
            bf.write(bat_content)

        si = subprocess.STARTUPINFO()
        si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        si.wShowWindow = subprocess.SW_HIDE
        subprocess.Popen(
            ["cmd.exe", "/c", bat_path],
            creationflags=subprocess.CREATE_NO_WINDOW,
            startupinfo=si,
            close_fds=True,
        )

        if on_before_restart:
            try:
                on_before_restart()
            except Exception:
                pass

        os._exit(0)
        return True, "Đang khởi động lại ứng dụng..."

    except Exception as e:
        logger.error(f"Lỗi tải/cập nhật DecorSpaceCompanion: {e}")
        return False, f"Lỗi cập nhật: {e}"
