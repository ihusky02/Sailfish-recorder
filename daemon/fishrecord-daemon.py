#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""FishRecord — Native Sailfish OS Screen & Audio Recording Daemon.

Exposes org.fishrecord.Daemon on the user session D-Bus so the Quick Settings
(Top Menu) toggle, the Sailfish Silica app, and Cover actions all control the
same background recording session seamlessly.
"""

from __future__ import annotations

import json
import locale
import os
import re
import shutil
import signal
import subprocess
import threading
import time
from datetime import datetime
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

import dbus
import dbus.mainloop.glib
import dbus.service
from gi.repository import GLib

BUS_NAME = "org.fishrecord.Daemon"
OBJ_PATH = "/org/fishrecord/Daemon"
IFACE_NAME = "org.fishrecord.Daemon"

CAPTURE_BIN = "/usr/local/bin/fishrecord-capture"
CONFIG_DIR = Path.home() / ".config" / "harbour-fishrecord"
CACHE_DIR = Path.home() / ".cache" / "harbour-fishrecord"
SETTINGS_FILE = CONFIG_DIR / "settings.json"
VIDEOS_DIR = Path.home() / "Videos" / "FishRecord"

DEFAULT_SETTINGS: Dict[str, Any] = {
    "resolution": "720p",     # native | 1080p | 720p | 540p
    "fps": 30,                # 24 | 30 | 60
    "bitrateMbps": 8,         # 4 | 8 | 12 | 16
    "audioMode": "system",    # none | system | mic | both
    "encoderMode": "auto",    # auto | hardware | software
    "countdown": 3,           # 0 | 3 | 5
    "notifications": True,
}


def _is_polish() -> bool:
    for env_key in ("LC_ALL", "LC_MESSAGES", "LANG"):
        val = os.environ.get(env_key, "")
        if val:
            return val.lower().startswith("pl")
    try:
        loc = locale.getdefaultlocale()[0] or ""
        if loc.lower().startswith("pl"):
            return True
    except Exception:
        pass
    try:
        lc = Path("/etc/locale.conf")
        if lc.is_file() and "pl_" in lc.read_text(encoding="utf-8", errors="ignore").lower():
            return True
    except OSError:
        pass
    return False


def _tr(pl: str, en: str) -> str:
    return pl if _is_polish() else en


def _ensure_wayland_env() -> Dict[str, str]:
    env = os.environ.copy()
    uid = os.getuid()
    runtime_dir = env.get("XDG_RUNTIME_DIR") or f"/run/user/{uid}"
    env["XDG_RUNTIME_DIR"] = runtime_dir
    if os.path.exists("/run/display/wayland-0"):
        env["WAYLAND_DISPLAY"] = "../../display/wayland-0"
    elif not env.get("WAYLAND_DISPLAY"):
        env["WAYLAND_DISPLAY"] = "wayland-0"
    if not env.get("PULSE_SERVER"):
        pulse_sock = f"{runtime_dir}/pulse/native"
        if os.path.exists(pulse_sock):
            env["PULSE_SERVER"] = f"unix:{pulse_sock}"
    return env


def _align_down(val: int, align: int) -> int:
    res = (val // align) * align
    return max(align, res)


def _compute_dimensions(src_w: int, src_h: int, preset: str, align: int = 16) -> Tuple[int, int]:
    max_h_map = {
        "native": 0,
        "1080p": 1920,
        "720p": 1280,
        "540p": 960,
    }
    max_h = max_h_map.get(preset, 1280)
    if max_h <= 0 or src_h <= max_h:
        return _align_down(src_w, align), _align_down(src_h, align)
    scale = max_h / float(src_h)
    out_w = _align_down(int(round(src_w * scale)), 16)
    out_h = _align_down(max_h, 16)
    return max(64, out_w), max(64, out_h)


def _detect_pulse_sources(env: Dict[str, str]) -> Tuple[Optional[str], Optional[str]]:
    """Return (system_monitor_source, mic_source) from PulseAudio."""
    monitor: Optional[str] = None
    mic: Optional[str] = None

    if not shutil.which("pactl"):
        return "sink.primary_output.monitor", "default"

    try:
        info = subprocess.run(
            ["pactl", "info"],
            capture_output=True,
            text=True,
            timeout=3,
            env=env,
        )
        if info.returncode == 0:
            for line in info.stdout.splitlines():
                if line.startswith("Default Sink:"):
                    sink = line.split(":", 1)[1].strip()
                    if sink and sink != "@DEFAULT_SINK@":
                        monitor = f"{sink}.monitor"
                elif line.startswith("Default Source:"):
                    src = line.split(":", 1)[1].strip()
                    if src and not src.endswith(".monitor"):
                        mic = src
    except Exception:
        pass

    try:
        lst = subprocess.run(
            ["pactl", "list", "sources", "short"],
            capture_output=True,
            text=True,
            timeout=3,
            env=env,
        )
        if lst.returncode == 0:
            sources: List[str] = []
            for line in lst.stdout.splitlines():
                parts = line.split()
                if len(parts) >= 2:
                    sources.append(parts[1])
            if monitor and monitor not in sources:
                monitor = None
            if not monitor:
                for cand in sources:
                    if cand.endswith(".monitor") and "primary" in cand:
                        monitor = cand
                        break
                if not monitor:
                    for cand in sources:
                        if cand.endswith(".monitor") and "null" not in cand:
                            monitor = cand
                            break
                if not monitor:
                    for cand in sources:
                        if cand.endswith(".monitor"):
                            monitor = cand
                            break
            if mic and mic not in sources:
                mic = None
            if not mic:
                for cand in sources:
                    if not cand.endswith(".monitor"):
                        mic = cand
                        break
    except Exception:
        pass

    return monitor, (mic or "default")


def _detect_ffmpeg_video_encoder() -> Optional[str]:
    if not shutil.which("ffmpeg"):
        return None
    try:
        out = subprocess.run(
            ["ffmpeg", "-hide_banner", "-encoders"],
            capture_output=True,
            text=True,
            timeout=4,
        )
        text = out.stdout + "\n" + out.stderr
        for enc in ("libx264", "libopenh264", "mpeg4", "libvpx"):
            if re.search(rf"\b{enc}\b", text):
                return enc
    except Exception:
        pass
    return None


def _detect_ffmpeg_audio_encoder() -> str:
    if not shutil.which("ffmpeg"):
        return "aac"
    try:
        out = subprocess.run(
            ["ffmpeg", "-hide_banner", "-encoders"],
            capture_output=True,
            text=True,
            timeout=4,
        )
        text = out.stdout + "\n" + out.stderr
        for enc in ("aac", "libfdk_aac", "libopus", "libmp3lame"):
            if re.search(rf"\b{enc}\b", text):
                return enc
    except Exception:
        pass
    return "aac"


def _has_gst_element(name: str) -> bool:
    if not shutil.which("gst-inspect-1.0"):
        return False
    try:
        r = subprocess.run(
            ["gst-inspect-1.0", name],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=3,
        )
        return r.returncode == 0
    except Exception:
        return False


def _probe_video_duration(path: Path) -> int:
    if shutil.which("ffprobe"):
        try:
            r = subprocess.run(
                [
                    "ffprobe",
                    "-v", "error",
                    "-show_entries", "format=duration",
                    "-of", "default=noprint_wrappers=1:nokey=1",
                    str(path),
                ],
                capture_output=True,
                text=True,
                timeout=2,
            )
            if r.returncode == 0 and r.stdout.strip():
                return max(0, int(round(float(r.stdout.strip()))))
        except Exception:
            pass
    return 0


class FishRecordDaemon(dbus.service.Object):
    def __init__(self, bus: dbus.SessionBus):
        bus_name = dbus.service.BusName(BUS_NAME, bus)
        super().__init__(bus_name, OBJ_PATH)
        self.bus = bus
        self.lock = threading.RLock()

        self.settings = self._load_settings()
        self.state = "idle"  # idle | countdown | recording | stopping
        self.countdown_remaining = 0
        self.start_monotonic = 0.0
        self.current_output: Optional[Path] = None
        self.encoder_used = ""
        self.last_error = ""
        self.screen_width = 0
        self.screen_height = 0
        self.has_droidmedia = False

        self.capture_proc: Optional[subprocess.Popen] = None
        self.audio_procs: List[subprocess.Popen] = []
        self.mux_proc: Optional[subprocess.Popen] = None
        self.monitor_thread: Optional[threading.Thread] = None
        self.countdown_timer_id: Optional[int] = None
        self.elapsed_timer_id: Optional[int] = None
        self.notif_id: int = 0
        self.stop_requested = False

        VIDEOS_DIR.mkdir(parents=True, exist_ok=True)
        self._probe_capture(force=False)

    # ---- Settings Persistence ----

    def _load_settings(self) -> Dict[str, Any]:
        cfg = dict(DEFAULT_SETTINGS)
        try:
            if SETTINGS_FILE.is_file():
                raw = json.loads(SETTINGS_FILE.read_text(encoding="utf-8"))
                if isinstance(raw, dict):
                    cfg.update(raw)
        except Exception:
            pass
        return cfg

    def _save_settings(self) -> None:
        try:
            CONFIG_DIR.mkdir(parents=True, exist_ok=True)
            SETTINGS_FILE.write_text(
                json.dumps(self.settings, indent=2, sort_keys=True),
                encoding="utf-8",
            )
        except OSError:
            pass

    # ---- Lipstick Notifications ----

    def _send_notification(
        self,
        summary: str,
        body: str,
        replaces_id: int = 0,
        transient: bool = True,
        urgency: int = 1,
    ) -> int:
        if not self.settings.get("notifications", True):
            return replaces_id
        try:
            obj = self.bus.get_object(
                "org.freedesktop.Notifications",
                "/org/freedesktop/Notifications",
            )
            iface = dbus.Interface(obj, "org.freedesktop.Notifications")
            hints: Dict[str, Any] = {
                "category": dbus.String("x-nemo.device"),
                "urgency": dbus.Byte(urgency),
                "x-nemo-preview-summary": dbus.String(summary),
                "x-nemo-preview-body": dbus.String(body),
                "x-nemo-feedback": dbus.String(""),
            }
            if transient:
                hints["transient"] = dbus.Boolean(True)
            nid = iface.Notify(
                "FishRecord",
                dbus.UInt32(replaces_id),
                "harbour-fishrecord",
                summary,
                body,
                dbus.Array([], signature="s"),
                hints,
                dbus.Int32(3000 if transient else 0),
            )
            return int(nid)
        except Exception:
            return replaces_id

    def _close_notification(self, nid: int) -> None:
        if not nid:
            return
        try:
            obj = self.bus.get_object(
                "org.freedesktop.Notifications",
                "/org/freedesktop/Notifications",
            )
            iface = dbus.Interface(obj, "org.freedesktop.Notifications")
            iface.CloseNotification(dbus.UInt32(nid))
        except Exception:
            pass

    # ---- Probe ----

    def _probe_capture(self, force: bool = True) -> Dict[str, Any]:
        if not force and self.screen_width > 0 and self.screen_height > 0:
            return {
                "ok": True,
                "width": self.screen_width,
                "height": self.screen_height,
                "droidmedia": self.has_droidmedia,
            }
        if not os.path.isfile(CAPTURE_BIN):
            return {"ok": False, "error": f"{CAPTURE_BIN} not installed"}
        try:
            env = _ensure_wayland_env()
            r = subprocess.run(
                [CAPTURE_BIN, "--probe"],
                capture_output=True,
                text=True,
                timeout=4,
                env=env,
            )
            if r.returncode == 0 and r.stdout.strip():
                data = json.loads(r.stdout.strip())
                self.screen_width = int(data.get("width", 0))
                self.screen_height = int(data.get("height", 0))
                self.has_droidmedia = bool(data.get("droidmedia", False))
                return {"ok": True, **data}
            return {
                "ok": False,
                "error": (r.stderr or r.stdout or f"exit {r.returncode}").strip(),
            }
        except Exception as exc:
            return {"ok": False, "error": str(exc)}

    # ---- State Helpers ----

    def _elapsed_seconds(self) -> int:
        if self.state == "recording" and self.start_monotonic > 0:
            return max(0, int(time.monotonic() - self.start_monotonic))
        return 0

    def _emit_state(self) -> None:
        is_active = self.state in ("countdown", "recording")
        elapsed = self._elapsed_seconds()
        self.stateChanged(
            dbus.Boolean(is_active),
            dbus.String(self.state),
            dbus.Int32(elapsed),
            dbus.Int32(self.countdown_remaining),
            dbus.String(self.last_error),
        )

    def _emit_state_idle(self) -> bool:
        self._emit_state()
        return False

    def _start_elapsed_ticker(self) -> None:
        self._stop_elapsed_ticker()
        self.elapsed_timer_id = GLib.timeout_add_seconds(1, self._on_elapsed_tick)

    def _stop_elapsed_ticker(self) -> None:
        if self.elapsed_timer_id is not None:
            GLib.source_remove(self.elapsed_timer_id)
            self.elapsed_timer_id = None

    def _on_elapsed_tick(self) -> bool:
        with self.lock:
            if self.state != "recording":
                self.elapsed_timer_id = None
                return False
            self._emit_state()
            return True

    # ---- Pipeline Builders ----

    def _spawn_audio_pipes(
        self, audio_mode: str, env: Dict[str, str]
    ) -> Tuple[List[subprocess.Popen], List[int], List[str], List[str]]:
        """Spawn parec helper(s) connected via os.pipe() for ffmpeg.

        Sailfish OS's stock ffmpeg is built without `-f pulse`, whereas `parec`
        streams continuous 48 kHz stereo s16le PCM cleanly from both system
        `.monitor` sinks and microphones.

        Returns (audio_procs, pass_fds, ffmpeg_input_args, ffmpeg_map_codec_args).
        """
        if audio_mode == "none" or not shutil.which("parec"):
            return [], [], [], ["-an"]

        mon, mic = _detect_pulse_sources(env)
        acodec = _detect_ffmpeg_audio_encoder()
        a_enc = ["-c:a", acodec, "-b:a", "128k", "-ar", "48000", "-ac", "2"]

        sources: List[str] = []
        if audio_mode == "system" and mon:
            sources = [mon]
        elif audio_mode == "mic" and mic:
            sources = [mic]
        elif audio_mode == "both" and mon and mic:
            sources = [mon, mic]
        elif mon:
            sources = [mon]
        else:
            return [], [], [], ["-an"]

        procs: List[subprocess.Popen] = []
        read_fds: List[int] = []
        in_args: List[str] = []

        for src in sources:
            r_fd, w_fd = os.pipe()
            p = subprocess.Popen(
                [
                    "parec",
                    "-d", src,
                    "--rate=48000",
                    "--channels=2",
                    "--format=s16le",
                    "--raw",
                    "--latency-msec=40",
                ],
                stdout=w_fd,
                stderr=subprocess.DEVNULL,
                env=env,
            )
            os.close(w_fd)
            procs.append(p)
            read_fds.append(r_fd)
            in_args.extend([
                "-thread_queue_size", "1024",
                "-f", "s16le",
                "-ar", "48000",
                "-ac", "2",
                "-i", f"pipe:{r_fd}",
            ])

        if len(sources) == 2:
            map_args = [
                "-filter_complex",
                "[1:a][2:a]amix=inputs=2:duration=shortest:dropout_transition=2[aout]",
                "-map", "0:v:0",
                "-map", "[aout]",
                *a_enc,
            ]
        else:
            map_args = ["-map", "0:v:0", "-map", "1:a:0", *a_enc]

        return procs, read_fds, in_args, map_args

    def _launch_pipeline(self, mode: str, output_path: Path) -> Tuple[bool, str]:
        """Launch capture + mux/encode pipeline. mode is 'hardware' or 'software'."""
        env = _ensure_wayland_env()
        fps = int(self.settings.get("fps", 30))
        fps = max(10, min(60, fps))
        bitrate_bps = int(self.settings.get("bitrateMbps", 8)) * 1_000_000
        preset = str(self.settings.get("resolution", "720p"))
        audio_mode = str(self.settings.get("audioMode", "system"))

        align = 16 if mode == "hardware" else 2
        out_w, out_h = _compute_dimensions(self.screen_width, self.screen_height, preset, align=align)

        has_ffmpeg = shutil.which("ffmpeg") is not None

        audio_procs: List[subprocess.Popen] = []
        audio_fds: List[int] = []

        if mode == "hardware":
            cap_cmd = [
                CAPTURE_BIN,
                "--fps", str(fps),
                "--width", str(out_w),
                "--height", str(out_h),
                "--bitrate", str(bitrate_bps),
                "--codec", "droid-h264",
            ]
            if has_ffmpeg:
                audio_procs, audio_fds, a_in, a_map = self._spawn_audio_pipes(audio_mode, env)
                mux_cmd = [
                    "ffmpeg", "-y", "-hide_banner", "-loglevel", "warning",
                    "-fflags", "+genpts",
                    "-f", "h264", "-r", str(fps), "-i", "pipe:0",
                    *a_in,
                    "-c:v", "copy",
                    *a_map,
                    "-shortest",
                    "-movflags", "+faststart",
                    str(output_path),
                ]
                encoder_label = "droidmedia H.264 (HW) + ffmpeg"
            elif shutil.which("gst-launch-1.0") and _has_gst_element("h264parse") and _has_gst_element("mp4mux"):
                mux_cmd = [
                    "gst-launch-1.0", "-e",
                    "fdsrc", "fd=0",
                    "!", "h264parse",
                    "!", f"video/x-h264,framerate={fps}/1",
                    "!", "mp4mux", "faststart=true",
                    "!", "filesink", f"location={output_path}",
                ]
                encoder_label = "droidmedia H.264 (HW) + GStreamer"
            else:
                return False, "Neither ffmpeg nor gst-launch-1.0 (mp4mux) found"
        else:
            cap_cmd = [
                CAPTURE_BIN,
                "--fps", str(fps),
                "--width", str(out_w),
                "--height", str(out_h),
                "--pixfmt", "i420",
                "--codec", "raw",
            ]
            ff_venc = _detect_ffmpeg_video_encoder() if has_ffmpeg else None
            if has_ffmpeg and ff_venc:
                audio_procs, audio_fds, a_in, a_map = self._spawn_audio_pipes(audio_mode, env)
                if ff_venc == "libx264":
                    v_enc = [
                        "-c:v", "libx264",
                        "-preset", "ultrafast",
                        "-tune", "zerolatency",
                        "-pix_fmt", "yuv420p",
                        "-b:v", str(bitrate_bps),
                    ]
                elif ff_venc == "libopenh264":
                    v_enc = [
                        "-c:v", "libopenh264",
                        "-pix_fmt", "yuv420p",
                        "-b:v", str(bitrate_bps),
                    ]
                elif ff_venc == "mpeg4":
                    v_enc = [
                        "-c:v", "mpeg4",
                        "-vtag", "mp4v",
                        "-bf", "0",
                        "-g", str(fps * 2),
                        "-pix_fmt", "yuv420p",
                        "-b:v", str(bitrate_bps),
                    ]
                else:
                    v_enc = [
                        "-c:v", ff_venc,
                        "-pix_fmt", "yuv420p",
                        "-b:v", str(bitrate_bps),
                    ]
                mux_cmd = [
                    "ffmpeg", "-y", "-hide_banner", "-loglevel", "warning",
                    "-f", "rawvideo", "-pix_fmt", "yuv420p",
                    "-s", f"{out_w}x{out_h}", "-r", str(fps), "-i", "pipe:0",
                    *a_in,
                    *v_enc,
                    *a_map,
                    "-shortest",
                    "-movflags", "+faststart",
                    str(output_path),
                ]
                encoder_label = f"ffmpeg ({ff_venc})"
            elif shutil.which("gst-launch-1.0") and _has_gst_element("rawvideoparse") and _has_gst_element("mp4mux"):
                gst_enc = None
                for cand in ("x264enc", "openh264enc", "avenc_mpeg4"):
                    if _has_gst_element(cand):
                        gst_enc = cand
                        break
                if not gst_enc:
                    return False, "No software video encoder found (install ffmpeg-tools)"
                enc_args = [gst_enc]
                if gst_enc == "x264enc":
                    enc_args += ["speed-preset=ultrafast", "tune=zerolatency", f"bitrate={bitrate_bps // 1000}"]
                mux_cmd = [
                    "gst-launch-1.0", "-e",
                    "fdsrc", "fd=0",
                    "!", "rawvideoparse", "format=i420", f"width={out_w}", f"height={out_h}", f"framerate={fps}/1",
                    "!", *enc_args,
                    "!", "mp4mux", "faststart=true",
                    "!", "filesink", f"location={output_path}",
                ]
                encoder_label = f"GStreamer ({gst_enc})"
            else:
                return False, "No video encoder found (install ffmpeg-tools)"

        CACHE_DIR.mkdir(parents=True, exist_ok=True)
        cap_log_path = CACHE_DIR / "capture.log"
        mux_log_path = CACHE_DIR / "mux.log"
        cap_log_f = open(cap_log_path, "wb")
        mux_log_f = open(mux_log_path, "wb")

        cap_proc = subprocess.Popen(
            cap_cmd,
            stdout=subprocess.PIPE,
            stderr=cap_log_f,
            env=env,
        )
        mux_proc = subprocess.Popen(
            mux_cmd,
            stdin=cap_proc.stdout,
            stdout=subprocess.DEVNULL,
            stderr=mux_log_f,
            pass_fds=tuple(audio_fds),
            env=env,
        )
        cap_log_f.close()
        mux_log_f.close()
        for fd in audio_fds:
            os.close(fd)
        # Allow cap_proc to receive SIGPIPE if mux_proc dies
        if cap_proc.stdout is not None:
            cap_proc.stdout.close()

        # Wait briefly to verify capture engine initialized cleanly
        deadline = time.monotonic() + 1.5
        while time.monotonic() < deadline:
            if cap_proc.poll() is not None:
                cap_err = cap_log_path.read_text(encoding="utf-8", errors="ignore").strip()
                mux_proc.terminate()
                for ap in audio_procs:
                    ap.terminate()
                try:
                    mux_proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    mux_proc.kill()
                return False, cap_err or f"capture exited with {cap_proc.returncode}"
            if mux_proc.poll() is not None:
                mux_err = mux_log_path.read_text(encoding="utf-8", errors="ignore").strip()
                cap_proc.terminate()
                for ap in audio_procs:
                    ap.terminate()
                try:
                    cap_proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    cap_proc.kill()
                return False, mux_err or f"encoder exited with {mux_proc.returncode}"
            time.sleep(0.1)

        self.capture_proc = cap_proc
        self.audio_procs = audio_procs
        self.mux_proc = mux_proc
        self.encoder_used = encoder_label
        return True, ""

    def _begin_recording_now(self) -> None:
        with self.lock:
            self.countdown_timer_id = None
            self.countdown_remaining = 0
            self.last_error = ""
            self.stop_requested = False

            probe = self._probe_capture(force=True)
            if not probe.get("ok"):
                self.state = "idle"
                self.last_error = probe.get("error", "Lipstick probe failed")
                self._emit_state()
                self._send_notification(
                    _tr("Błąd nagrywania ekranu", "Screen recording error"),
                    self.last_error,
                    transient=True,
                )
                return

            VIDEOS_DIR.mkdir(parents=True, exist_ok=True)
            stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
            output_path = VIDEOS_DIR / f"FishRecord_{stamp}.mp4"
            self.current_output = output_path

            enc_pref = str(self.settings.get("encoderMode", "auto"))
            try_order: List[str] = []
            if enc_pref == "hardware":
                try_order = ["hardware", "software"]
            else:
                # Default fast & reliable native Lipstick -> FFmpeg/GStreamer path
                # (avoids Android 13 HAL binder timeouts on libmediandk-restricted ports)
                try_order = ["software"]

            started = False
            last_err = ""
            for mode in try_order:
                ok, err = self._launch_pipeline(mode, output_path)
                if ok:
                    started = True
                    break
                last_err = err
                try:
                    if output_path.exists():
                        output_path.unlink()
                except OSError:
                    pass

            if not started:
                self.state = "idle"
                self.current_output = None
                self.last_error = last_err or "Failed to start recording pipeline"
                self._emit_state()
                self._send_notification(
                    _tr("Błąd nagrywania ekranu", "Screen recording error"),
                    self.last_error[:160],
                    transient=True,
                )
                return

            self.state = "recording"
            self.start_monotonic = time.monotonic()
            self._emit_state()
            self._start_elapsed_ticker()
            self.notif_id = self._send_notification(
                _tr("Nagrywanie ekranu aktywne", "Screen recording active"),
                _tr("Zatrzymaj z Szybkich ustawień lub aplikacji FishRecord",
                    "Stop from Quick Settings or FishRecord"),
                replaces_id=self.notif_id,
                transient=False,
            )

            self.monitor_thread = threading.Thread(
                target=self._watch_processes,
                args=(self.capture_proc, list(self.audio_procs), self.mux_proc, output_path),
                daemon=True,
            )
            self.monitor_thread.start()

    def _watch_processes(
        self,
        cap_proc: Optional[subprocess.Popen],
        audio_procs: List[subprocess.Popen],
        mux_proc: Optional[subprocess.Popen],
        output_path: Path,
    ) -> None:
        if cap_proc is not None:
            cap_proc.wait()
        for ap in audio_procs:
            if ap.poll() is None:
                try:
                    ap.send_signal(signal.SIGTERM)
                except OSError:
                    pass
        for ap in audio_procs:
            try:
                ap.wait(timeout=2.0)
            except subprocess.TimeoutExpired:
                ap.kill()
        if mux_proc is not None:
            # Give muxer a brief moment to flush on video+audio EOF, then gently SIGINT
            try:
                mux_proc.wait(timeout=3.0)
            except subprocess.TimeoutExpired:
                mux_proc.send_signal(signal.SIGINT)
                try:
                    mux_proc.wait(timeout=6.0)
                except subprocess.TimeoutExpired:
                    mux_proc.terminate()
                    try:
                        mux_proc.wait(timeout=3.0)
                    except subprocess.TimeoutExpired:
                        mux_proc.kill()

        mux_err = ""
        mux_log_path = CACHE_DIR / "mux.log"
        if mux_log_path.is_file():
            try:
                mux_err = mux_log_path.read_text(encoding="utf-8", errors="ignore").strip()
            except Exception:
                pass

        duration = self._elapsed_seconds()
        size_bytes = 0
        if output_path.is_file():
            size_bytes = output_path.stat().st_size

        with self.lock:
            was_requested = self.stop_requested
            self.capture_proc = None
            self.audio_procs = []
            self.mux_proc = None
            self.state = "idle"
            self.start_monotonic = 0.0
            self.stop_requested = False
            if size_bytes < 1024:
                self.last_error = mux_err or _tr("Plik wyjściowy jest pusty", "Output file is empty")
                try:
                    if output_path.exists():
                        output_path.unlink()
                except OSError:
                    pass
            elif not was_requested and mux_err:
                self.last_error = mux_err[:200]

            nid = self.notif_id
            self.notif_id = 0

        GLib.idle_add(self._on_recording_completed_main, str(output_path), duration, size_bytes, nid)

    def _on_recording_completed_main(
        self, path_str: str, duration: int, size_bytes: int, old_nid: int
    ) -> bool:
        self._stop_elapsed_ticker()
        self._close_notification(old_nid)
        self._emit_state()

        if size_bytes >= 1024:
            # Trigger Tracker indexing if available so Gallery picks it up right away
            for cmd in (["tracker3", "index", "-f", path_str], ["tracker", "index", "-f", path_str]):
                if shutil.which(cmd[0]):
                    try:
                        subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                    except Exception:
                        pass
                    break

            mb = size_bytes / (1024.0 * 1024.0)
            self.recordingFinished(
                dbus.String(path_str),
                dbus.Int32(duration),
                dbus.Int32(size_bytes),
            )
            self._send_notification(
                _tr("Nagranie zapisane", "Recording saved"),
                f"{Path(path_str).name} ({mb:.1f} MB)",
                transient=True,
            )
        else:
            self._send_notification(
                _tr("Nagrywanie nie powiodło się", "Recording failed"),
                self.last_error[:160] or _tr("Brak danych wideo", "No video data captured"),
                transient=True,
            )
        return False

    def _on_countdown_tick(self) -> bool:
        with self.lock:
            if self.state != "countdown":
                self.countdown_timer_id = None
                return False
            self.countdown_remaining -= 1
            if self.countdown_remaining <= 0:
                self.countdown_timer_id = None
                self._close_notification(self.notif_id)
                self.notif_id = 0
                self._begin_recording_now()
                return False
            self._emit_state()
            self.notif_id = self._send_notification(
                _tr("Nagrywanie ekranu...", "Screen recording..."),
                _tr(f"Start za {self.countdown_remaining} s", f"Starting in {self.countdown_remaining}s"),
                replaces_id=self.notif_id,
                transient=True,
            )
            return True

    # ---- D-Bus Methods (no type annotations: Python 3.8 dbus-python uses inspect.getargspec) ----

    @dbus.service.method(IFACE_NAME, in_signature="", out_signature="b")
    def start(self):
        with self.lock:
            if self.state != "idle":
                return False
            self.last_error = ""
            cd = int(self.settings.get("countdown", 3))
            if cd > 0:
                self.state = "countdown"
                self.countdown_remaining = cd
                self._emit_state()
                self.notif_id = self._send_notification(
                    _tr("Nagrywanie ekranu...", "Screen recording..."),
                    _tr(f"Start za {cd} s", f"Starting in {cd}s"),
                    replaces_id=self.notif_id,
                    transient=True,
                )
                self.countdown_timer_id = GLib.timeout_add_seconds(1, self._on_countdown_tick)
            else:
                self._begin_recording_now()
            return True

    @dbus.service.method(IFACE_NAME, in_signature="", out_signature="s")
    def stop(self):
        with self.lock:
            if self.state == "countdown":
                if self.countdown_timer_id is not None:
                    GLib.source_remove(self.countdown_timer_id)
                    self.countdown_timer_id = None
                self.countdown_remaining = 0
                self.state = "idle"
                self._close_notification(self.notif_id)
                self.notif_id = 0
                self._emit_state()
                return ""

            if self.state != "recording":
                return ""

            self.state = "stopping"
            self.stop_requested = True
            self._stop_elapsed_ticker()
            self._emit_state()

            out_str = str(self.current_output) if self.current_output else ""
            if self.capture_proc is not None and self.capture_proc.poll() is None:
                try:
                    self.capture_proc.send_signal(signal.SIGTERM)
                except OSError:
                    pass
            for ap in self.audio_procs:
                if ap.poll() is None:
                    try:
                        ap.send_signal(signal.SIGTERM)
                    except OSError:
                        pass
            return out_str

    @dbus.service.method(IFACE_NAME, in_signature="", out_signature="b")
    def toggle(self):
        with self.lock:
            if self.state == "idle":
                return self.start()
            self.stop()
            return True

    @dbus.service.method(IFACE_NAME, in_signature="", out_signature="")
    def refresh(self):
        self._emit_state()

    @dbus.service.method(IFACE_NAME, in_signature="", out_signature="s")
    def getState(self):
        with self.lock:
            payload = {
                "state": self.state,
                "recording": self.state in ("countdown", "recording"),
                "countdown": self.countdown_remaining,
                "elapsed": self._elapsed_seconds(),
                "outputPath": str(self.current_output) if self.current_output else "",
                "encoderUsed": self.encoder_used,
                "lastError": self.last_error,
                "screenWidth": self.screen_width,
                "screenHeight": self.screen_height,
                "hasDroidmedia": self.has_droidmedia,
            }
            return json.dumps(payload)

    @dbus.service.method(IFACE_NAME, in_signature="", out_signature="s")
    def getSettings(self):
        with self.lock:
            return json.dumps(self.settings)

    @dbus.service.method(IFACE_NAME, in_signature="s", out_signature="b")
    def setSettings(self, settings_json):
        try:
            updates = json.loads(str(settings_json))
            if not isinstance(updates, dict):
                return False
        except Exception:
            return False

        with self.lock:
            for key in DEFAULT_SETTINGS:
                if key in updates:
                    self.settings[key] = updates[key]
            self._save_settings()
            self.settingsChanged(dbus.String(json.dumps(self.settings)))
            return True

    @dbus.service.method(IFACE_NAME, in_signature="", out_signature="s")
    def listRecordings(self):
        VIDEOS_DIR.mkdir(parents=True, exist_ok=True)
        items: List[Dict[str, Any]] = []
        try:
            files = sorted(
                (p for p in VIDEOS_DIR.iterdir() if p.is_file() and p.suffix.lower() in (".mp4", ".mkv")),
                key=lambda p: p.stat().st_mtime,
                reverse=True,
            )
            for p in files[:50]:
                st = p.stat()
                items.append(
                    {
                        "name": p.name,
                        "path": str(p),
                        "size": st.st_size,
                        "mtime": int(st.st_mtime),
                        "duration": _probe_video_duration(p),
                    }
                )
        except OSError:
            pass
        return json.dumps(items)

    @dbus.service.method(IFACE_NAME, in_signature="s", out_signature="b")
    def deleteRecording(self, path_str):
        try:
            target = Path(str(path_str)).resolve()
            base = VIDEOS_DIR.resolve()
            if target.parent != base:
                return False
            if target.is_file():
                target.unlink()
                return True
        except OSError:
            pass
        return False

    @dbus.service.method(IFACE_NAME, in_signature="", out_signature="s")
    def probeCapabilities(self):
        env = _ensure_wayland_env()
        probe = self._probe_capture(force=True)
        mon, mic = _detect_pulse_sources(env)
        return json.dumps(
            {
                "capture": probe,
                "ffmpeg": shutil.which("ffmpeg") is not None,
                "ffmpegVideoEncoder": _detect_ffmpeg_video_encoder(),
                "gstreamer": shutil.which("gst-launch-1.0") is not None,
                "pulseMonitor": mon,
                "pulseMic": mic,
            }
        )

    # ---- D-Bus Signals ----

    @dbus.service.signal(IFACE_NAME, signature="bsiis")
    def stateChanged(self, recording, state, elapsed, countdown, last_error):
        pass

    @dbus.service.signal(IFACE_NAME, signature="sii")
    def recordingFinished(self, path, duration, size_bytes):
        pass

    @dbus.service.signal(IFACE_NAME, signature="s")
    def settingsChanged(self, settings_json):
        pass


def main() -> None:
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    bus = dbus.SessionBus()
    daemon = FishRecordDaemon(bus)

    loop = GLib.MainLoop()

    def _shutdown(*_args: Any) -> None:
        daemon.stop()
        GLib.timeout_add(300, loop.quit)

    signal.signal(signal.SIGINT, _shutdown)
    signal.signal(signal.SIGTERM, _shutdown)
    loop.run()


if __name__ == "__main__":
    main()
