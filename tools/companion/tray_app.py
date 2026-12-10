#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Trạm Decor ESP32 - System Tray Companion Application
Biểu tượng khay hệ thống (System Tray Icon) với Menu điều khiển nhanh,
tự động cập nhật trạng thái kết nối trạm và hỗ trợ tùy chọn khởi động cùng Windows.
"""

import os
import sys
import time
import logging
import webbrowser
import threading
from PIL import Image, ImageDraw
import pystray
from pystray import MenuItem as item, Menu

logger = logging.getLogger("TrayApp")

def create_station_icon(online=True):
    """Tạo biểu tượng trạm vũ trụ vector sắc nét cho khay hệ thống."""
    size = 64
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)

    # Vòng tròn nền trạm (Xanh vũ trụ sâu)
    draw.ellipse((4, 4, 60, 60), fill=(24, 24, 37, 255), outline=(69, 71, 90, 255), width=2)

    # Cánh đĩa anten / Trạm không gian
    draw.arc((12, 14, 52, 54), start=200, end=340, fill=(137, 180, 250, 255), width=4)
    draw.line((32, 28, 32, 46), fill=(180, 190, 254, 255), width=3)
    draw.line((24, 46, 40, 46), fill=(180, 190, 254, 255), width=3)

    # Đèn LED chỉ báo trạng thái ở góc dưới bên phải
    led_color = (166, 227, 161, 255) if online else (243, 139, 168, 255)
    draw.ellipse((44, 44, 58, 58), fill=led_color, outline=(255, 255, 255, 255), width=2)

    return img

class SystemTrayApp:
    def __init__(self, cfg_manager, telemetry_worker, transcoder_worker, ai_gateway_worker, settings_dialog):
        self.cfg_manager = cfg_manager
        self.telemetry = telemetry_worker
        self.transcoder = transcoder_worker
        self.ai_gateway = ai_gateway_worker
        self.settings_dialog = settings_dialog
        self.icon = None
        self._running = False

    def _on_open_transcoder(self, icon, item):
        cfg = self.cfg_manager.load_config()
        port = cfg.get("transcoder_port", 5050)
        webbrowser.open(f"http://localhost:{port}")

    def _on_open_esp_web(self, icon, item):
        cfg = self.cfg_manager.load_config()
        ip = cfg.get("esp32_ip", "192.168.1.82")
        webbrowser.open(f"http://{ip}")

    def _on_toggle_monitor(self, icon, item):
        cfg = self.cfg_manager.load_config()
        new_val = not cfg.get("monitor_enabled", True)
        cfg["monitor_enabled"] = new_val
        self.cfg_manager.save_config(cfg)
        self.telemetry.set_enabled(new_val)
        logger.info(f"Đã chuyển trạng thái PC Monitor: {new_val}")

    def _on_toggle_transcoder(self, icon, item):
        cfg = self.cfg_manager.load_config()
        new_val = not cfg.get("transcoder_enabled", True)
        cfg["transcoder_enabled"] = new_val
        self.cfg_manager.save_config(cfg)
        if new_val:
            self.transcoder.start()
        else:
            self.transcoder.stop()
        logger.info(f"Đã chuyển trạng thái Transcoder: {new_val}")

    def _on_toggle_ai_gateway(self, icon, item):
        cfg = self.cfg_manager.load_config()
        new_val = not cfg.get("ai_gateway_enabled", True)
        cfg["ai_gateway_enabled"] = new_val
        self.cfg_manager.save_config(cfg)
        if new_val:
            self.ai_gateway.start()
        else:
            self.ai_gateway.stop()
        logger.info(f"Đã chuyển trạng thái AI Gateway: {new_val}")

    def _on_trigger_news_broadcast(self, icon, item):
        if not self.ai_gateway.is_running():
            self.ai_gateway.start()
            time.sleep(1.0)
        self.ai_gateway.trigger_news_broadcast(limit=4)
        if self.icon:
            self.icon.notify("Đang tổng hợp và phát thanh bản tin thời sự VnExpress lên loa trạm!", "Trạm Decor Vũ Trụ")

    def _on_open_agent_decision_dialog(self, icon, item):
        def _show():
            import json
            import urllib.request
            import tkinter as tk
            from tkinter import messagebox

            win = tk.Tk()
            win.title("Yêu cầu Agent - Xác nhận / Lựa chọn (Rảnh tay)")
            win.geometry("460x390")
            win.configure(bg="#181825")
            win.attributes("-topmost", True)

            tk.Label(win, text="Tiêu đề Task / Yêu cầu cần xác nhận:", bg="#181825", fg="#cdd6f4", font=("Segoe UI", 10, "bold")).pack(anchor="w", padx=14, pady=(12, 4))
            title_ent = tk.Entry(win, bg="#313244", fg="#cdd6f4", insertbackground="#cdd6f4", font=("Segoe UI", 10))
            title_ent.pack(fill="x", padx=14)
            title_ent.insert(0, "Cài đặt gói thư viện hoặc chạy kiểm thử")

            tk.Label(win, text="Mô tả chi tiết (tùy chọn):", bg="#181825", fg="#a6adc8", font=("Segoe UI", 9)).pack(anchor="w", padx=14, pady=(10, 4))
            desc_ent = tk.Entry(win, bg="#313244", fg="#cdd6f4", insertbackground="#cdd6f4", font=("Segoe UI", 9))
            desc_ent.pack(fill="x", padx=14)

            tk.Label(win, text="Các lựa chọn (mỗi dòng 1 lựa chọn, để trống nếu chỉ cần OK / Reject):", bg="#181825", fg="#a6adc8", font=("Segoe UI", 9)).pack(anchor="w", padx=14, pady=(10, 4))
            opts_txt = tk.Text(win, height=6, bg="#313244", fg="#cdd6f4", insertbackground="#cdd6f4", font=("Segoe UI", 9))
            opts_txt.pack(fill="both", expand=True, padx=14)

            wake_var = tk.BooleanVar(value=True)
            tk.Checkbutton(win, text="Tự động đánh thức trạm & mở Mic nghe lệnh (OK / Reject / Chọn)", variable=wake_var, bg="#181825", fg="#a6e3a1", selectcolor="#313244", activebackground="#181825", font=("Segoe UI", 9)).pack(anchor="w", padx=14, pady=(8, 4))

            def _submit():
                t = title_ent.get().strip()
                if not t:
                    messagebox.showwarning("Thiếu tiêu đề", "Vui lòng nhập tiêu đề yêu cầu!", parent=win)
                    return
                d = desc_ent.get().strip()
                raw_opts = [line.strip() for line in opts_txt.get("1.0", "end").splitlines() if line.strip()]
                if not self.ai_gateway.is_running():
                    self.ai_gateway.start()
                    time.sleep(1.0)
                cfg = self.cfg_manager.load_config() or {}
                port = cfg.get("ai_gateway_port", 8765)
                payload = {
                    "title": t,
                    "description": d,
                    "options": raw_opts,
                    "announce": True,
                    "wake": bool(wake_var.get()),
                    "show_mode20": False,
                }
                try:
                    req = urllib.request.Request(
                        f"http://127.0.0.1:{port}/api/agent/request",
                        data=json.dumps(payload).encode("utf-8"),
                        headers={"Content-Type": "application/json"},
                        method="POST",
                    )
                    with urllib.request.urlopen(req, timeout=5) as resp:
                        res = json.loads(resp.read().decode("utf-8"))
                    if self.icon:
                        self.icon.notify(f"Đã phát thông báo Agent lên loa trạm: {t}", "Trạm Decor Vũ Trụ")
                    win.destroy()
                except Exception as e:
                    messagebox.showerror("Lỗi gửi yêu cầu", str(e), parent=win)

            btn_frame = tk.Frame(win, bg="#181825")
            btn_frame.pack(fill="x", padx=14, pady=12)
            tk.Button(btn_frame, text="📢 Gửi & Phát loa Trạm", command=_submit, bg="#89b4fa", fg="#11111b", font=("Segoe UI", 10, "bold"), relief="flat", padx=14, pady=6).pack(side="right")
            tk.Button(btn_frame, text="Đóng", command=win.destroy, bg="#45475a", fg="#cdd6f4", font=("Segoe UI", 9), relief="flat", padx=12, pady=6).pack(side="right", padx=(0, 8))
            win.mainloop()

        threading.Thread(target=_show, daemon=True).start()

    def _on_toggle_autostart(self, icon, item):
        cfg = self.cfg_manager.load_config()
        new_val = not cfg.get("autostart", True)
        cfg["autostart"] = new_val
        self.cfg_manager.save_config(cfg)
        self.cfg_manager.set_windows_autostart(new_val)
        logger.info(f"Đã chuyển tùy chọn Khởi động cùng Windows: {new_val}")

    def _on_open_settings(self, icon, item):
        self.settings_dialog.show()

    def _on_restart_services(self, icon, item):
        cfg = self.cfg_manager.load_config()
        ip = cfg.get("esp32_ip", "192.168.1.82")
        port = cfg.get("transcoder_port", 5050)
        ai_port = cfg.get("ai_gateway_port", 8765)
        self.telemetry.set_ip(ip)
        self.telemetry.set_interval(cfg.get("monitor_interval", 1.2))
        self.telemetry.set_enabled(cfg.get("monitor_enabled", True))
        
        self.transcoder.restart(port=port, esp_ip=ip)
        if cfg.get("ai_gateway_enabled", True):
            self.ai_gateway.restart(port=ai_port)
        else:
            self.ai_gateway.stop()

        if self.icon:
            self.icon.notify("Đã khởi động lại toàn bộ dịch vụ!", "Trạm Decor Vũ Trụ")

    def _on_exit(self, icon, item):
        logger.info("Người dùng yêu cầu thoát ứng dụng.")
        self._running = False
        self.telemetry.stop()
        self.transcoder.stop()
        self.ai_gateway.stop()
        if self.icon:
            self.icon.stop()
        self.settings_dialog.close_completely()

    def _build_menu(self):
        cfg = self.cfg_manager.load_config()
        ip = cfg.get("esp32_ip", "192.168.1.82")
        is_online = self.telemetry.is_station_online
        status_text = f"🛰️ Trạm: {ip} [{'🟢 Online' if is_online else '🔴 Offline'}]"

        return Menu(
            item(status_text, self._on_open_settings),
            Menu.SEPARATOR,
            item("🎵 Bảng Điều Khiển Âm Nhạc & Stream (Port 5050)", self._on_open_transcoder),
            item("🖥️ Mở Trang Web Trạm ESP32", self._on_open_esp_web),
            item("📰 Đọc Tin Thời Sự VnExpress (Loa Trạm)", self._on_trigger_news_broadcast),
            item("🤖 Gửi Yêu Cầu Agent (Xác nhận / Lựa chọn)...", self._on_open_agent_decision_dialog),
            Menu.SEPARATOR,
            item(
                "☑️ Gửi thông số PC (PC HUD)",
                self._on_toggle_monitor,
                checked=lambda it: self.cfg_manager.load_config().get("monitor_enabled", True)
            ),
            item(
                "☑️ Web Transcoder Engine (Port 5050)",
                self._on_toggle_transcoder,
                checked=lambda it: self.transcoder.is_running()
            ),
            item(
                "☑️ Trợ Lý AI Gateway (Port 8765)",
                self._on_toggle_ai_gateway,
                checked=lambda it: self.ai_gateway.is_running()
            ),
            item(
                "☑️ Khởi động cùng Windows",
                self._on_toggle_autostart,
                checked=lambda it: self.cfg_manager.is_windows_autostart_enabled()
            ),
            item(
                "☑️ Tự động cập nhật App từ GitHub",
                self._on_toggle_auto_update,
                checked=lambda it: self.cfg_manager.load_config().get("auto_update_app", False)
            ),
            Menu.SEPARATOR,
            item("⚙️ Cài đặt & Cấu hình...", self._on_open_settings),
            item("ℹ️ Giới thiệu & Cập nhật (About)...", self._on_open_about_dialog),
            item("🔄 Khởi động lại dịch vụ", self._on_restart_services),
            item("❌ Thoát ứng dụng", self._on_exit)
        )

    def _status_updater(self):
        """Vòng lặp ngầm cập nhật trạng thái online/offline và tooltip."""
        last_online = None
        while self._running:
            try:
                curr_online = self.telemetry.is_station_online
                cfg = self.cfg_manager.load_config()
                ip = cfg.get("esp32_ip", "192.168.1.82")

                if self.icon:
                    tooltip = f"Trạm Decor Vũ Trụ - {ip} ({'🟢 Online' if curr_online else '🔴 Offline'})"
                    if curr_online and self.telemetry.last_metrics:
                        cpu_u = self.telemetry.last_metrics.get("cpu", {}).get("usage", 0)
                        ram_u = self.telemetry.last_metrics.get("ram", {}).get("usage", 0)
                        tooltip += f"\nCPU: {cpu_u}% | RAM: {ram_u}%"
                    self.icon.title = tooltip[:120]

                    if curr_online != last_online:
                        self.icon.icon = create_station_icon(online=curr_online)
                        self.icon.menu = self._build_menu()
                        last_online = curr_online
            except Exception as e:
                logger.debug(f"Status update tick error: {e}")
            time.sleep(2.0)

    def start(self):
        """Khởi động System Tray Icon ở chế độ chạy nền không chặn (run_detached)."""
        self._running = True
        self.icon = pystray.Icon(
            "DecorSpaceCompanion",
            create_station_icon(online=False),
            "Trạm Decor Vũ Trụ - Đang kết nối...",
            menu=self._build_menu()
        )

        # Chạy thread cập nhật trạng thái khay
        threading.Thread(target=self._status_updater, name="TrayStatusUpdater", daemon=True).start()
        # Chạy thread kiểm tra bản cập nhật App từ GitHub Releases
        threading.Thread(target=self._app_update_loop, name="AppUpdateChecker", daemon=True).start()

        # Hiển thị thông báo chào mừng
        cfg = self.cfg_manager.load_config()
        if cfg.get("notify_on_startup", True):
            def send_welcome():
                time.sleep(1.0)
                if self.icon:
                    ip = cfg.get("esp32_ip", "192.168.1.82")
                    self.icon.notify(
                        f"Dịch vụ Trạm Decor Vũ Trụ đang chạy ngầm.\nĐích đến: {ip}",
                        "Decor Space Companion"
                    )
            threading.Thread(target=send_welcome, daemon=True).start()

        logger.info("System Tray App đang chạy (run_detached)...")
        self.icon.run_detached()

    def _on_toggle_auto_update(self, icon, item):
        cfg = self.cfg_manager.load_config()
        new_val = not cfg.get("auto_update_app", False)
        cfg["auto_update_app"] = new_val
        self.cfg_manager.save_config(cfg)
        logger.info(f"Đã chuyển chế độ Tự động cập nhật App từ GitHub: {new_val}")
        if self.icon:
            mode_txt = "TỰ ĐỘNG cập nhật khi có bản mới trên GitHub" if new_val else "THỦ CÔNG (chỉ nhắc nhở Toast)"
            self.icon.notify(f"Đã bật chế độ: {mode_txt}", "Decor Space Companion")

    def _app_update_loop(self):
        """Kiểm tra bản cập nhật mới của DecorSpaceCompanion từ GitHub Releases."""
        from app_updater import check_github_app_update, download_and_apply_app_update
        time.sleep(8.0)
        while self._running:
            try:
                info = check_github_app_update(timeout=8.0)
                if info.get("has_update"):
                    latest_ver = info.get("latest_version", "")
                    dl_url = info.get("download_url", "")
                    cfg = self.cfg_manager.load_config()
                    auto_upd = bool(cfg.get("auto_update_app", False))

                    if auto_upd and getattr(sys, "frozen", False):
                        logger.info(f"🔄 [AUTO UPDATE] Phát hiện bản mới {latest_ver}, đang tự động cập nhật...")
                        if self.icon:
                            self.icon.notify(
                                f"Đang tự động tải bản cập nhật {latest_ver} từ GitHub...",
                                "Decor Space Companion"
                            )
                        def _cleanup_before_restart():
                            self._running = False
                            self.telemetry.stop()
                            self.transcoder.stop()
                            self.ai_gateway.stop()
                            if self.icon:
                                self.icon.stop()
                        download_and_apply_app_update(dl_url, on_before_restart=_cleanup_before_restart)
                    else:
                        if cfg.get("last_notified_app_version") != latest_ver:
                            cfg["last_notified_app_version"] = latest_ver
                            self.cfg_manager.save_config(cfg)
                            if self.icon:
                                self.icon.notify(
                                    f"Đã có bản cập nhật mới {latest_ver} trên GitHub!\nMở 'Giới thiệu & Cập nhật (About)' để nâng cấp.",
                                    "Cập nhật Decor Space Companion"
                                )
            except Exception as e:
                logger.debug(f"App update loop error: {e}")
            # Kiểm tra lại mỗi 4 giờ
            for _ in range(1440):
                if not self._running:
                    break
                time.sleep(10.0)

    def _on_open_about_dialog(self, icon, item):
        def _show_about():
            import tkinter as tk
            from tkinter import ttk, messagebox
            from config import APP_VERSION, GITHUB_REPO
            from app_updater import check_github_app_update, download_and_apply_app_update

            win = tk.Tk()
            win.title("Giới thiệu & Cập nhật - Decor Space Companion")
            win.geometry("500x480")
            win.configure(bg="#181825")
            win.attributes("-topmost", True)

            # Header
            hdr = tk.Frame(win, bg="#1e1e2e", pady=12, padx=16)
            hdr.pack(fill="x")
            tk.Label(hdr, text="🚀 Decor Space Station Companion", bg="#1e1e2e", fg="#89b4fa", font=("Segoe UI", 13, "bold")).pack(anchor="w")
            tk.Label(hdr, text=f"Phiên bản hiện tại: {APP_VERSION}  |  Repo: github.com/{GITHUB_REPO}", bg="#1e1e2e", fg="#a6e3a1", font=("Segoe UI", 9, "bold")).pack(anchor="w", pady=(2, 0))

            # Intro Card
            intro = tk.Frame(win, bg="#181825", padx=16, pady=8)
            intro.pack(fill="x")
            tk.Label(
                intro,
                text=(
                    "Ứng dụng đồng hành trên PC cho Trạm Decor Vũ Trụ (ESP32-S3):\n"
                    "• PC HUD Telemetry: Gửi thông số CPU/RAM/GPU theo thời gian thực.\n"
                    "• Web Transcoder (Port 5050): Stream YouTube/Video & Zing MP3 15–30 FPS.\n"
                    "• AI Gateway 2.0 (Port 8765): Trợ lý AI giọng nói, MCP & Xác nhận Agent rảnh tay."
                ),
                justify="left",
                bg="#181825",
                fg="#cdd6f4",
                font=("Segoe UI", 9),
            ).pack(anchor="w")

            # Update Mode Selection
            cfg = self.cfg_manager.load_config()
            mode_frame = tk.LabelFrame(win, text=" Chế độ cập nhật ứng dụng từ GitHub ", bg="#181825", fg="#89b4fa", font=("Segoe UI", 9, "bold"), padx=12, pady=8)
            mode_frame.pack(fill="x", padx=16, pady=(4, 8))

            auto_var = tk.BooleanVar(value=bool(cfg.get("auto_update_app", False)))

            def _save_mode():
                c = self.cfg_manager.load_config()
                c["auto_update_app"] = bool(auto_var.get())
                self.cfg_manager.save_config(c)

            tk.Radiobutton(
                mode_frame, text="Thủ công (Chỉ hiện thông báo Toast nhắc nhở khi có bản mới)",
                variable=auto_var, value=False, command=_save_mode,
                bg="#181825", fg="#cdd6f4", selectcolor="#313244", activebackground="#181825", font=("Segoe UI", 9)
            ).pack(anchor="w")
            tk.Radiobutton(
                mode_frame, text="Tự động tải & cập nhật ngay khi có bản Release mới trên GitHub",
                variable=auto_var, value=True, command=_save_mode,
                bg="#181825", fg="#a6e3a1", selectcolor="#313244", activebackground="#181825", font=("Segoe UI", 9)
            ).pack(anchor="w", pady=(2, 0))

            # Update Status + Changelog
            status_lbl = tk.Label(win, text="Nhấn 'Kiểm tra cập nhật' để kiểm tra phiên bản mới trên GitHub...", bg="#181825", fg="#f9e2af", font=("Segoe UI", 9, "bold"), wraplength=460, justify="left")
            status_lbl.pack(anchor="w", padx=16, pady=(4, 4))

            log_box = tk.Text(win, height=7, bg="#1e1e2e", fg="#cdd6f4", font=("Segoe UI", 8), relief="flat", padx=8, pady=6)
            log_box.pack(fill="both", expand=True, padx=16)
            log_box.insert("1.0", "Sẵn sàng kiểm tra GitHub Releases...")
            log_box.config(state="disabled")

            prog = ttk.Progressbar(win, mode="determinate", maximum=100)
            prog.pack(fill="x", padx=16, pady=(8, 4))

            state = {"info": None}

            btn_row = tk.Frame(win, bg="#181825", padx=16, pady=10)
            btn_row.pack(fill="x")

            btn_update = tk.Button(btn_row, text="⬇️ Tải & Cập nhật ngay", state="disabled", bg="#a6e3a1", fg="#11111b", font=("Segoe UI", 9, "bold"), relief="flat", padx=12, pady=6)
            btn_check = tk.Button(btn_row, text="🔍 Kiểm tra cập nhật", bg="#89b4fa", fg="#11111b", font=("Segoe UI", 9, "bold"), relief="flat", padx=12, pady=6)

            def _do_check():
                btn_check.config(state="disabled")
                status_lbl.config(text="Đang kết nối GitHub Releases...", fg="#89b4fa")

                def _worker():
                    info = check_github_app_update(timeout=8.0)
                    state["info"] = info

                    def _ui():
                        btn_check.config(state="normal")
                        if info.get("error"):
                            status_lbl.config(text=f"⚠️ Không thể kiểm tra GitHub: {info['error']}", fg="#f38ba8")
                            return
                        latest = info.get("latest_version", APP_VERSION)
                        chg = info.get("changelog") or "Không có mô tả thay đổi."
                        log_box.config(state="normal")
                        log_box.delete("1.0", "end")
                        log_box.insert("1.0", chg)
                        log_box.config(state="disabled")
                        if info.get("has_update"):
                            sz_mb = round(info.get("asset_size", 0) / (1024 * 1024), 1)
                            status_lbl.config(text=f"🎉 Có bản mới {latest} ({sz_mb} MB)! Bạn có thể cập nhật ngay.", fg="#a6e3a1")
                            btn_update.config(state="normal")
                        else:
                            status_lbl.config(text=f"✅ Bạn đang dùng phiên bản mới nhất ({APP_VERSION}).", fg="#a6e3a1")
                            btn_update.config(state="disabled")

                    win.after(0, _ui)

                threading.Thread(target=_worker, daemon=True).start()

            def _do_update():
                info = state.get("info") or {}
                dl_url = info.get("download_url")
                if not dl_url:
                    return
                btn_update.config(state="disabled")
                btn_check.config(state="disabled")
                status_lbl.config(text="⬇️ Đang tải bản cập nhật từ GitHub...", fg="#89b4fa")

                def _worker():
                    def _prog(pct):
                        win.after(0, lambda p=pct: (prog.configure(value=p), status_lbl.config(text=f"⬇️ Đang tải bản cập nhật... {p}%")))

                    def _cleanup():
                        self._running = False
                        self.telemetry.stop()
                        self.transcoder.stop()
                        self.ai_gateway.stop()
                        if self.icon:
                            self.icon.stop()

                    ok, msg = download_and_apply_app_update(dl_url, progress_cb=_prog, on_before_restart=_cleanup)
                    if not ok:
                        win.after(0, lambda: (
                            status_lbl.config(text=f"❌ {msg}", fg="#f38ba8"),
                            btn_check.config(state="normal"),
                            btn_update.config(state="normal"),
                            messagebox.showwarning("Cập nhật", msg, parent=win)
                        ))

                threading.Thread(target=_worker, daemon=True).start()

            btn_check.config(command=_do_check)
            btn_update.config(command=_do_update)

            btn_check.pack(side="left")
            btn_update.pack(side="left", padx=(8, 0))
            tk.Button(btn_row, text="🌐 Mở GitHub", command=lambda: webbrowser.open(f"https://github.com/{GITHUB_REPO}/releases"), bg="#313244", fg="#cdd6f4", font=("Segoe UI", 9), relief="flat", padx=10, pady=6).pack(side="right", padx=(8, 0))
            tk.Button(btn_row, text="Đóng", command=win.destroy, bg="#45475a", fg="#cdd6f4", font=("Segoe UI", 9), relief="flat", padx=10, pady=6).pack(side="right")

            win.after(200, _do_check)
            win.mainloop()

        threading.Thread(target=_show_about, daemon=True).start()

    def run(self):
        """Khởi động System Tray Icon ở chế độ chặn (fallback)."""
        self.start()
