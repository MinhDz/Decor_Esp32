#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Agent Decision Helper - Hang doi yeu cau xac nhan / chon lua chon cho Agent (Antigravity / VS Code / Vibe Coding)
Cho phep:
  1. Agent / IDE / Tray UI gui yeu cau can xac nhan (OK / Reject) hoac nhieu lua chon (Option 1, 2, ...).
  2. Tram Decor ESP32 phat thong bao bang giong noi (TTS) + tu dong mo mic Live nghe lenh.
  3. Nguoi dung noi "ok", "dong y", "reject", "tu choi", "chon 1", "<ten lua chon>" de xac nhan ranh tay.
"""

import json
import logging
import re
import threading
import time
import unicodedata
import urllib.request
import uuid

logger = logging.getLogger("AgentDecisionHelper")

_LOCK = threading.Lock()
_REQUESTS = {}
_ORDER = []
_MAX_HISTORY = 50


def _strip_accents(text: str) -> str:
    if not text:
        return ""
    s = unicodedata.normalize("NFD", str(text))
    s = "".join(ch for ch in s if unicodedata.category(ch) != "Mn")
    s = s.replace("đ", "d").replace("Đ", "D")
    return s


def _normalize_text(text: str) -> str:
    s = _strip_accents(text).lower().strip()
    s = re.sub(r"[.,!?;:\"'`~()\[\]{}]+", " ", s)
    s = re.sub(r"\s+", " ", s).strip()
    return s


def _serialize_request(req: dict) -> dict:
    return {
        "id": req["id"],
        "title": req["title"],
        "description": req["description"],
        "kind": req["kind"],
        "options": list(req["options"]),
        "source": req["source"],
        "task_id": req.get("task_id", ""),
        "status": req["status"],
        "decision": req["decision"],
        "selected_index": req["selected_index"],
        "resolved_by": req.get("resolved_by", ""),
        "created_at": req["created_at"],
        "resolved_at": req.get("resolved_at", 0.0),
    }


def create_agent_request(
    title: str,
    description: str = "",
    kind: str = "auto",
    options=None,
    source: str = "Antigravity IDE",
    task_id: str = "",
) -> dict:
    """Tao mot yeu cau xac nhan hoac chon lua chon moi tu Agent."""
    clean_title = (title or "").strip() or "Yeu cau xac nhan tu Agent"
    clean_desc = (description or "").strip()
    clean_opts = []
    if isinstance(options, (list, tuple)):
        for opt in options:
            o = str(opt or "").strip()
            if o:
                clean_opts.append(o)
    elif isinstance(options, str) and options.strip():
        for part in re.split(r"[\r\n;|]+", options):
            o = part.strip()
            if o:
                clean_opts.append(o)

    req_kind = (kind or "auto").strip().lower()
    if req_kind == "auto":
        req_kind = "choice" if len(clean_opts) > 0 else "confirm"
    elif req_kind not in ("confirm", "choice"):
        req_kind = "choice" if len(clean_opts) > 0 else "confirm"

    req_id = f"req_{uuid.uuid4().hex[:6]}"
    ev = threading.Event()
    item = {
        "id": req_id,
        "title": clean_title,
        "description": clean_desc,
        "kind": req_kind,
        "options": clean_opts,
        "source": (source or "Antigravity IDE").strip(),
        "task_id": str(task_id or "").strip(),
        "status": "pending",
        "decision": "",
        "selected_index": -1,
        "resolved_by": "",
        "created_at": time.time(),
        "resolved_at": 0.0,
        "_event": ev,
    }

    with _LOCK:
        _REQUESTS[req_id] = item
        _ORDER.insert(0, req_id)
        while len(_ORDER) > _MAX_HISTORY:
            old_id = _ORDER.pop()
            _REQUESTS.pop(old_id, None)

    logger.info(f"📋 [AGENT REQUEST] Tao {req_id} ({req_kind}): {clean_title} | options={clean_opts}")
    return _serialize_request(item)


def get_request_by_id(request_id: str) -> dict | None:
    with _LOCK:
        req = _REQUESTS.get(request_id)
        return _serialize_request(req) if req else None


def get_active_pending_request() -> dict | None:
    """Lay yeu cau pending moi nhat."""
    with _LOCK:
        for rid in _ORDER:
            req = _REQUESTS.get(rid)
            if req and req.get("status") == "pending":
                return _serialize_request(req)
    return None


def list_agent_requests(include_resolved: bool = True, limit: int = 15) -> list[dict]:
    with _LOCK:
        out = []
        for rid in _ORDER:
            req = _REQUESTS.get(rid)
            if not req:
                continue
            if not include_resolved and req.get("status") != "pending":
                continue
            out.append(_serialize_request(req))
            if len(out) >= limit:
                break
        return out


def wait_for_request_resolution(request_id: str, timeout: float = 120.0) -> dict | None:
    with _LOCK:
        req = _REQUESTS.get(request_id)
        if not req:
            return None
        ev = req["_event"]
        if req["status"] != "pending":
            return _serialize_request(req)

    ev.wait(timeout=max(0.5, float(timeout)))
    with _LOCK:
        req = _REQUESTS.get(request_id)
        return _serialize_request(req) if req else None


def _match_option_index(decision_norm: str, options: list[str]) -> int:
    if not options:
        return -1

    # 1. Khop theo so thu tu (1, 2, 3...)
    m = re.search(r"\b(\d+)\b", decision_norm)
    if m:
        idx = int(m.group(1)) - 1
        if 0 <= idx < len(options):
            return idx

    word_nums = {
        "mot": 0, "nhat": 0, "dau tien": 0, "thu nhat": 0, "so mot": 0, "lua chon mot": 0, "phuong an mot": 0,
        "hai": 1, "nhi": 1, "thu hai": 1, "so hai": 1, "lua chon hai": 1, "phuong an hai": 1,
        "ba": 2, "thu ba": 2, "so ba": 2, "lua chon ba": 2, "phuong an ba": 2,
        "bon": 3, "tu": 3, "thu tu": 3, "so bon": 3, "lua chon bon": 3, "phuong an bon": 3,
        "nam": 4, "thu nam": 4, "so nam": 4,
        "cuoi": len(options) - 1, "cuoi cung": len(options) - 1,
    }
    for kw, idx in word_nums.items():
        if idx < len(options) and re.search(rf"\b{re.escape(kw)}\b", decision_norm):
            return idx

    # 2. Khop truc tiep hoac theo tu khoa trong ten lua chon
    best_idx = -1
    best_score = 0
    for idx, opt in enumerate(options):
        opt_norm = _normalize_text(opt)
        if not opt_norm:
            continue
        if opt_norm == decision_norm or opt_norm in decision_norm or decision_norm in opt_norm:
            return idx
        opt_words = {w for w in opt_norm.split() if len(w) >= 2}
        dec_words = {w for w in decision_norm.split() if len(w) >= 2}
        overlap = len(opt_words & dec_words)
        if overlap > best_score:
            best_score = overlap
            best_idx = idx

    return best_idx if best_score > 0 else -1


def resolve_agent_request(
    decision: str,
    request_id: str = "",
    selected_index: int = -1,
    resolved_by: str = "voice",
) -> dict:
    """Chot quyet dinh (ok / reject / chon lua chon) cho yeu cau Agent dang cho."""
    with _LOCK:
        target = None
        if request_id and request_id in _REQUESTS:
            target = _REQUESTS[request_id]
        else:
            for rid in _ORDER:
                cand = _REQUESTS.get(rid)
                if cand and cand.get("status") == "pending":
                    target = cand
                    break

        if not target:
            return {
                "status": "error",
                "success": False,
                "message": "Hiện không có yêu cầu nào từ Agent đang chờ xác nhận.",
            }

        raw_dec = str(decision or "").strip()
        dec_norm = _normalize_text(raw_dec)
        options = target.get("options", [])

        ok_words = {
            "ok", "okay", "oke", "yes", "approve", "approved", "confirm", "accept",
            "dong y", "chap nhan", "duyet", "xac nhan", "tiep tuc", "cho phep", "chay di", "lam di", "duoc",
        }
        reject_words = {
            "reject", "rejected", "no", "deny", "denied", "cancel", "abort", "skip",
            "tu choi", "khong", "khong dong y", "huy", "huy bo", "bo qua", "dung lai", "thoi",
        }

        chosen_idx = -1
        if isinstance(selected_index, int) and 0 <= selected_index < len(options):
            chosen_idx = selected_index

        if dec_norm in reject_words or any(re.search(rf"\b{re.escape(w)}\b", dec_norm) for w in ("reject", "tu choi", "huy bo", "khong dong y")):
            target["status"] = "rejected"
            target["decision"] = "reject"
            target["selected_index"] = -1
            human_msg = f"Đã từ chối (Reject) yêu cầu: {target['title']}."
        elif options and (chosen_idx >= 0 or _match_option_index(dec_norm, options) >= 0):
            if chosen_idx < 0:
                chosen_idx = _match_option_index(dec_norm, options)
            target["status"] = "selected"
            target["selected_index"] = chosen_idx
            target["decision"] = options[chosen_idx]
            human_msg = f"Đã chọn phương án {chosen_idx + 1}: {options[chosen_idx]} cho yêu cầu {target['title']}."
        elif dec_norm in ok_words or any(re.search(rf"\b{re.escape(w)}\b", dec_norm) for w in ("ok", "okay", "dong y", "duyet", "xac nhan", "chap nhan")):
            target["status"] = "approved"
            if options:
                # Neu la choice ma nguoi dung noi OK -> mac dinh chon phuong an 1
                target["selected_index"] = 0
                target["decision"] = options[0]
                human_msg = f"Đã xác nhận OK (chọn phương án 1: {options[0]}) cho yêu cầu {target['title']}."
            else:
                target["decision"] = "ok"
                target["selected_index"] = -1
                human_msg = f"Đã xác nhận OK cho yêu cầu: {target['title']}."
        else:
            return {
                "status": "ambiguous",
                "success": False,
                "request": _serialize_request(target),
                "message": (
                    f"Chưa rõ lựa chọn '{raw_dec}' cho yêu cầu '{target['title']}'. "
                    + (f"Các lựa chọn gồm: {', '.join(f'{i+1}. {o}' for i, o in enumerate(options))}." if options else "Hãy nói OK hoặc Reject.")
                ),
            }

        target["resolved_by"] = resolved_by
        target["resolved_at"] = time.time()
        target["_event"].set()
        res = _serialize_request(target)

    logger.info(f"✅ [AGENT DECISION] {res['id']} -> {res['status']} ({res['decision']}) via {resolved_by}")
    return {
        "status": "ok",
        "success": True,
        "request": res,
        "message": human_msg,
    }


def match_fast_voice_decision(user_text: str) -> dict | None:
    """Khop nhanh lenh giong noi ngan (ok, reject, chon 1...) khi dang co yeu cau Agent cho xac nhan."""
    pending = get_active_pending_request()
    if not pending:
        return None
    norm = _normalize_text(user_text)
    if not norm:
        return None

    # Chi bat nhanh voi cac cau lenh xac nhan/chon lua ro rang de tranh bat nham hoi thoai binh thuong
    direct_tokens = {
        "ok", "okay", "oke", "yes", "dong y", "duyet", "xac nhan", "chap nhan",
        "reject", "tu choi", "huy", "huy bo", "khong dong y", "bo qua",
    }
    words = norm.split()
    is_short_confirm = norm in direct_tokens or (len(words) <= 5 and any(w in norm for w in ("ok", "reject", "dong y", "tu choi", "duyet", "chon", "phuong an", "lua chon")))
    if not is_short_confirm and pending.get("options"):
        # Kiem tra xem co khop truc tiep ten mot lua chon khong
        if _match_option_index(norm, pending["options"]) >= 0 and len(words) <= 6:
            is_short_confirm = True

    if not is_short_confirm:
        return None

    res = resolve_agent_request(user_text, request_id=pending["id"], resolved_by="voice_fast")
    if res.get("success"):
        return res
    return None


def build_announcement_text(req: dict) -> str:
    """Tao cau thong bao tu nhien de Tram Decor doc len loa cho nguoi dung."""
    title = (req.get("title") or "Tác vụ từ Agent").strip()
    desc = (req.get("description") or "").strip()
    options = req.get("options") or []

    parts = [f"Thông báo từ Agent: {title}."]
    if desc:
        parts.append(desc if desc.endswith((".", "!", "?")) else f"{desc}.")

    if options:
        parts.append(f"Tác vụ này có {len(options)} lựa chọn:")
        for i, opt in enumerate(options, 1):
            parts.append(f"Lựa chọn {i}: {opt}.")
        parts.append("Bạn hãy nói số thứ tự hoặc tên lựa chọn, hoặc nói Reject để từ chối nhé.")
    else:
        parts.append("Tác vụ này cần bạn xác nhận. Hãy nói OK để đồng ý, hoặc Reject để từ chối.")

    return " ".join(parts)


def build_pending_prompt_context() -> str:
    """Tao ngu canh tiem vao system prompt cua Gemini khi co yeu cau Agent dang cho."""
    pending = get_active_pending_request()
    if not pending:
        return ""

    opts = pending.get("options") or []
    opt_text = ""
    if opts:
        opt_lines = "\n".join(f"  {i}. {o}" for i, o in enumerate(opts, 1))
        opt_text = f"\n- Danh sách lựa chọn:\n{opt_lines}"
    else:
        opt_text = "\n- Hình thức: Xác nhận Đồng ý (OK) hoặc Từ chối (Reject)."

    return (
        "\n[YÊU CẦU AGENT ĐANG CHỜ XÁC NHẬN TỪ NGƯỜI DÙNG]\n"
        f"- ID: {pending['id']}\n"
        f"- Tiêu đề: {pending['title']}\n"
        f"- Chi tiết: {pending.get('description') or 'Không có'}\n"
        f"{opt_text}\n"
        "Nếu người dùng nói 'ok', 'đồng ý', 'duyệt', 'reject', 'từ chối', 'hủy', hoặc chọn một trong các lựa chọn trên "
        "(ví dụ: 'chọn 1', 'phương án 2', hoặc đọc tên lựa chọn), BẮT BUỘC gọi công cụ MCP `pc.agent.resolve_decision` "
        f"với `request_id`: \"{pending['id']}\" và `decision` tương ứng, sau đó xác nhận ngắn gọn kết quả cho người dùng.\n"
    )


def push_pending_to_station_mode20(esp32_ip: str, req: dict, show_on_station: bool = False) -> None:
    """Dong bo trang thai xac nhan / lua chon cua Agent len Mode 20 cua Tram Decor."""
    ip = (esp32_ip or "").strip()
    if not ip or ip == "0.0.0.0":
        return

    status_map = {
        "pending": "CHỜ XÁC NHẬN",
        "approved": "ĐÃ XÁC NHẬN OK",
        "rejected": "ĐÃ TỪ CHỐI",
        "selected": "ĐÃ CHỌN PHƯƠNG ÁN",
    }
    st_label = status_map.get(req.get("status", "pending"), "CHỜ XÁC NHẬN")
    opts = req.get("options") or []
    tasks = []
    if opts:
        for i, o in enumerate(opts, 1):
            is_done = (req.get("status") == "selected" and req.get("selected_index") == i - 1)
            tasks.append({"title": f"{i}. {o}", "status": "done" if is_done else "in_progress"})
    else:
        t_st = "done" if req.get("status") in ("approved", "rejected") else "in_progress"
        tasks.append({"title": f"Xac nhan: {req.get('title', '')}", "status": t_st})

    payload = {
        "ide": req.get("source") or "ANTIGRAVITY IDE",
        "project": req.get("title", "Agent Request")[:32],
        "status": st_label,
        "focus": req.get("description") or req.get("title") or "",
        "action": "Nói OK / Reject / Chọn lựa chọn" if req.get("status") == "pending" else f"Kết quả: {req.get('decision', '')}",
        "progress": 100 if req.get("status") != "pending" else 50,
        "show": bool(show_on_station),
        "tasks": tasks[:10],
    }
    try:
        r = urllib.request.Request(
            f"http://{ip}/api/agent/status",
            data=json.dumps(payload).encode("utf-8"),
            headers={"Content-Type": "application/json"},
            method="POST",
        )
        with urllib.request.urlopen(r, timeout=2.0) as resp:
            resp.read()
    except Exception as e:
        logger.debug(f"Khong the day trang thai Agent decision len ESP32 ({ip}): {e}")
