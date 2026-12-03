#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Trạm Decor ESP32 - Vibe Coding & IDE Agent Progress Monitor
Đọc trạng thái thực tế của Agent đang vibe coding trong Antigravity IDE hoặc VS Code:
  1. Quét thư mục ~/.gemini/antigravity/brain/<conv_id>/.system_generated/logs/transcript.jsonl
     để trích xuất yêu cầu hiện tại, danh sách task (update_steps), hoạt động hiện tại (update_focus),
     tool đang chạy (edit_file, write_file, run_command...) và tiến độ % hoàn thành.
  2. Quét tiêu đề cửa sổ Windows (Antigravity / Visual Studio Code) + trạng thái Git của workspace
     để nhận diện tên dự án và tệp đang sửa đổi.
  3. Đẩy dữ liệu có cấu trúc lên Trạm Decor ESP32 (POST /api/agent/status) để hiển thị trực quan trên Mode 20.
"""

import os
import re
import json
import time
import glob
import ctypes
import logging
import subprocess
import urllib.request
from pathlib import Path

logger = logging.getLogger("VibeCodingHelper")


def _get_active_ide_windows() -> list[dict]:
    """Quét các cửa sổ Antigravity / VS Code đang mở trên Windows để lấy tên dự án & tệp đang mở."""
    results = []
    if os.name != "nt":
        return results
    try:
        user32 = ctypes.windll.user32
        EnumWindowsProc = ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int))

        def foreach_window(hwnd, lParam):
            if user32.IsWindowVisible(hwnd):
                length = user32.GetWindowTextLengthW(hwnd)
                if length > 0:
                    buf = ctypes.create_unicode_buffer(length + 1)
                    user32.GetWindowTextW(hwnd, buf, length + 1)
                    title = buf.value.strip()
                    low = title.lower()
                    if "antigravity" in low or "visual studio code" in low or "cursor" in low:
                        ide = "ANTIGRAVITY IDE" if "antigravity" in low else ("VS CODE" if "visual studio code" in low else "CURSOR IDE")
                        parts = [p.strip() for p in title.split(" - ") if p.strip()]
                        project = ""
                        active_file = ""
                        if len(parts) >= 3:
                            active_file = parts[0]
                            project = parts[1]
                        elif len(parts) == 2:
                            project = parts[0]
                        results.append({
                            "ide": ide,
                            "title": title,
                            "project": project,
                            "active_file": active_file,
                        })
            return True

        user32.EnumWindows(EnumWindowsProc(foreach_window), 0)
    except Exception as e:
        logger.debug(f"Không thể quét cửa sổ IDE: {e}")
    return results


def _find_latest_antigravity_transcript() -> tuple[str, str, float]:
    """Tìm tệp transcript.jsonl được cập nhật gần nhất trong ~/.gemini/antigravity/brain/."""
    brain_dir = Path.home() / ".gemini" / "antigravity" / "brain"
    if not brain_dir.exists():
        return ("", "", 0.0)

    best_path = ""
    best_conv = ""
    best_mtime = 0.0

    try:
        for entry in brain_dir.iterdir():
            if not entry.is_dir() or entry.name.startswith("temp"):
                continue
            t_path = entry / ".system_generated" / "logs" / "transcript.jsonl"
            if t_path.exists():
                mt = t_path.stat().st_mtime
                if mt > best_mtime:
                    best_mtime = mt
                    best_path = str(t_path)
                    best_conv = entry.name
    except Exception as e:
        logger.warning(f"Lỗi quét thư mục brain: {e}")

    return (best_path, best_conv, best_mtime)


def _describe_tool_call(tool_name: str, args: dict) -> str:
    """Chuyển tên tool kỹ thuật thành mô tả hoạt động ngắn gọn dễ hiểu."""
    if not isinstance(args, dict):
        args = {}
    t = (tool_name or "").strip()
    if t in ("edit_file", "write_file", "replace_file_content", "multi_replace_file_content"):
        p = args.get("Path") or args.get("TargetFile") or args.get("path") or ""
        fn = os.path.basename(p) if p else "mã nguồn"
        return f"Đang sửa tệp {fn}"
    if t in ("read_file", "view_file"):
        p = args.get("Path") or args.get("AbsolutePath") or args.get("path") or ""
        fn = os.path.basename(p) if p else "tệp"
        return f"Đang đọc {fn}"
    if t in ("run_command", "run_in_terminal"):
        summary = args.get("toolSummary") or args.get("CommandLine") or ""
        if summary:
            return f"Đang chạy: {str(summary)[:36]}"
        return "Đang chạy lệnh kiểm tra/build"
    if t == "update_focus":
        return str(args.get("focus") or "Đang xử lý tác vụ")
    if t == "update_steps":
        return "Đang cập nhật danh sách task"
    if t == "invoke_subagent":
        role = args.get("Role") or "Subagent"
        return f"Đang chạy {role}"
    return f"Đang chạy {t}" if t else "Đang xử lý"


def _parse_antigravity_transcript(transcript_path: str, mtime: float) -> dict:
    """Phân tích transcript.jsonl để lấy danh sách task, focus hiện tại và hoạt động mới nhất."""
    data = {
        "tasks": [],
        "focus": "",
        "last_user_request": "",
        "current_action": "",
        "recent_files": [],
        "is_active": False,
        "last_update_age_sec": int(max(0, time.time() - mtime)) if mtime else 9999,
        "last_model_reply": "",
    }
    if not transcript_path or not os.path.exists(transcript_path):
        return data

    try:
        # Đọc 250 dòng cuối để lấy nhanh trạng thái hiện tại
        with open(transcript_path, "r", encoding="utf-8", errors="replace") as f:
            lines = f.readlines()[-250:]

        last_status = "DONE"
        last_type = ""
        recent_files = []

        for raw in lines:
            raw = raw.strip()
            if not raw:
                continue
            try:
                obj = json.loads(raw)
            except Exception:
                continue

            last_status = obj.get("status", last_status)
            last_type = obj.get("type", last_type)
            otype = obj.get("type", "")

            if otype == "USER_INPUT":
                c = obj.get("content", "")
                m = re.search(r"<USER_REQUEST>\s*(.*?)\s*</USER_REQUEST>", c, re.DOTALL)
                req_txt = (m.group(1) if m else c).strip()
                if req_txt:
                    data["last_user_request"] = req_txt[:180]
                    # Nếu là yêu cầu mới hơn, reset danh sách task tạm nếu chưa có update_steps mới
            elif otype == "PLANNER_RESPONSE":
                if obj.get("content"):
                    data["last_model_reply"] = str(obj.get("content"))[:200]
                for tc in obj.get("tool_calls", []) or []:
                    tname = tc.get("name", "")
                    targs = tc.get("arguments", {})
                    if isinstance(targs, str):
                        try:
                            targs = json.loads(targs)
                        except Exception:
                            targs = {}
                    if not isinstance(targs, dict):
                        targs = {}

                    if tname == "update_steps" and isinstance(targs.get("steps"), list):
                        parsed_steps = []
                        for s in targs["steps"]:
                            if isinstance(s, dict) and s.get("title"):
                                parsed_steps.append({
                                    "title": str(s["title"]).strip(),
                                    "status": str(s.get("status", "pending")).lower()
                                })
                        if parsed_steps:
                            data["tasks"] = parsed_steps
                    elif tname == "update_focus" and targs.get("focus"):
                        data["focus"] = str(targs["focus"]).strip()
                    else:
                        act = _describe_tool_call(tname, targs)
                        if act:
                            data["current_action"] = act
                        fp = targs.get("Path") or targs.get("TargetFile") or ""
                        if fp:
                            bn = os.path.basename(fp)
                            if bn and bn not in recent_files:
                                recent_files.append(bn)

        data["recent_files"] = recent_files[-5:]
        # Nếu file transcript vừa được ghi trong vòng 25 giây gần đây hoặc bước cuối vẫn đang RUNNING
        data["is_active"] = (data["last_update_age_sec"] <= 25) or (last_status == "RUNNING")
    except Exception as e:
        logger.warning(f"Lỗi phân tích transcript.jsonl: {e}")

    return data


def _get_git_changes(workspace_dir: str) -> list[str]:
    """Lấy danh sách file vừa sửa đổi trong git workspace (hỗ trợ cả VS Code & Antigravity)."""
    if not workspace_dir or not os.path.exists(workspace_dir):
        return []
    try:
        flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
        proc = subprocess.run(
            ["git", "status", "--short"],
            cwd=workspace_dir,
            capture_output=True,
            text=True,
            timeout=3,
            creationflags=flags
        )
        if proc.returncode == 0 and proc.stdout:
            lines = [ln.strip() for ln in proc.stdout.splitlines() if ln.strip()]
            return lines[:8]
    except Exception:
        pass
    return []


def collect_vibe_coding_status(project_hint: str = "") -> dict:
    """
    Tổng hợp toàn diện trạng thái Vibe Coding từ Antigravity IDE / VS Code.
    Trả về dict chuẩn hóa gồm ide, project, status, focus, action, progress, tasks, summary.
    """
    windows = _get_active_ide_windows()
    ide_name = "ANTIGRAVITY IDE"
    project_name = project_hint.strip() if project_hint else ""
    active_file = ""

    if windows:
        # Ưu tiên cửa sổ Antigravity IDE, sau đó đến VS Code / Cursor
        chosen = windows[0]
        for w in windows:
            if w["ide"] == "ANTIGRAVITY IDE":
                chosen = w
                break
        ide_name = chosen["ide"]
        if not project_name and chosen.get("project"):
            project_name = chosen["project"]
        active_file = chosen.get("active_file", "")

    if not project_name:
        project_name = "Decor_Esp32"

    transcript_path, conv_id, mtime = _find_latest_antigravity_transcript()
    parsed = _parse_antigravity_transcript(transcript_path, mtime)

    tasks = parsed.get("tasks", [])
    focus = parsed.get("focus", "")
    current_action = parsed.get("current_action", "")
    is_active = parsed.get("is_active", False)
    age_sec = parsed.get("last_update_age_sec", 9999)

    # Nếu chưa có tasks từ update_steps, tổng hợp từ git status của workspace hiện tại
    workspace_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
    git_changes = _get_git_changes(workspace_dir)
    if not tasks and git_changes:
        for ch in git_changes[:6]:
            tasks.append({"title": ch, "status": "in_progress" if is_active else "done"})

    done_cnt = sum(1 for t in tasks if t.get("status") == "done")
    in_prog_cnt = sum(1 for t in tasks if t.get("status") == "in_progress")
    total_cnt = len(tasks)

    if total_cnt > 0:
        progress_pct = int(((done_cnt + 0.5 * in_prog_cnt) * 100) / total_cnt)
        if done_cnt == total_cnt:
            progress_pct = 100
    else:
        progress_pct = 50 if is_active else (100 if age_sec < 300 else 0)

    if is_active:
        status_str = "ĐANG CODE"
    elif total_cnt > 0 and done_cnt == total_cnt:
        status_str = "HOÀN TẤT"
    elif age_sec < 600:
        status_str = "TẠM DỪNG"
    else:
        status_str = "CHỜ LỆNH"

    if not focus:
        if current_action:
            focus = current_action
        elif active_file:
            focus = f"Đang mở {active_file}"
        elif parsed.get("last_user_request"):
            focus = parsed["last_user_request"][:64]
        else:
            focus = "Đang theo dõi phiên làm việc IDE"

    if not current_action:
        current_action = f"Tệp gần đây: {', '.join(parsed.get('recent_files', []))}" if parsed.get("recent_files") else focus

    # Tạo câu tóm tắt tiếng Việt tự nhiên cho Trợ lý AI đọc lên
    if total_cnt > 0:
        active_titles = [t["title"] for t in tasks if t.get("status") == "in_progress"]
        pending_titles = [t["title"] for t in tasks if t.get("status") == "pending"]
        summary = (
            f"Dự án {project_name} trên {ide_name} đang ở trạng thái {status_str}, "
            f"đạt tiến độ {progress_pct}% ({done_cnt}/{total_cnt} task hoàn thành). "
        )
        if active_titles:
            summary += f"Agent đang thực hiện: {active_titles[0]}. "
        elif focus:
            summary += f"Hoạt động hiện tại: {focus}. "
        if pending_titles:
            summary += f"Còn {len(pending_titles)} task chờ xử lý ({pending_titles[0]})."
    else:
        summary = (
            f"Dự án {project_name} trên {ide_name} đang ở trạng thái {status_str}. "
            f"Hoạt động gần nhất ({age_sec} giây trước): {focus}."
        )
        if git_changes:
            summary += f" Có {len(git_changes)} tệp vừa thay đổi trong workspace."

    return {
        "status": "ok",
        "success": True,
        "ide": ide_name,
        "project": project_name,
        "agent_status": status_str,
        "focus": focus,
        "action": current_action,
        "progress": progress_pct,
        "done_count": done_cnt,
        "total_count": total_cnt,
        "tasks": tasks[:12],
        "recent_files": parsed.get("recent_files", []),
        "git_changes": git_changes,
        "last_user_request": parsed.get("last_user_request", ""),
        "conversation_id": conv_id,
        "is_active": is_active,
        "message": summary,
    }


def push_vibe_status_to_esp32(esp32_ip: str, status_data: dict = None, show_on_station: bool = True) -> dict:
    """Đẩy trạng thái Vibe Coding sang Trạm Decor ESP32 (Mode 20)."""
    ip = (esp32_ip or "").strip()
    if not ip or ip == "0.0.0.0":
        return {"status": "error", "success": False, "message": "Chưa có IP Trạm Decor ESP32."}

    info = status_data or collect_vibe_coding_status()
    payload = {
        "ide": info.get("ide", "ANTIGRAVITY IDE"),
        "project": info.get("project", "Decor_Esp32"),
        "status": info.get("agent_status", "ĐANG CODE"),
        "focus": info.get("focus", ""),
        "action": info.get("action", ""),
        "progress": int(info.get("progress", 0)),
        "show": bool(show_on_station),
        "tasks": info.get("tasks", [])[:12],
    }
    try:
        req = urllib.request.Request(
            f"http://{ip}/api/agent/status",
            data=json.dumps(payload).encode("utf-8"),
            headers={"Content-Type": "application/json"},
            method="POST"
        )
        with urllib.request.urlopen(req, timeout=2.5) as resp:
            resp.read()
        return info
    except Exception as e:
        logger.debug(f"Không thể đẩy Vibe Coding status xuống ESP32 ({ip}): {e}")
        return info
