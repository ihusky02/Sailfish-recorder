# Sailfish-recorder

A native screen and audio recorder for **Sailfish OS 4/5** with a built-in **Quick Settings (Top Menu)** toggle, Silica UI, and Active Cover controls.

## Features

- **Quick Settings (Top Menu) Toggle:** Start and stop screen recording with a single tap from anywhere in Sailfish OS. Shows a live countdown and `REC MM:SS` timer right on the Quick Settings tile with an active red indicator icon.
- **Direct Lipstick Wayland Capture (No VNC Overhead):** Uses a lightweight native C capture engine (`fishrecord-capture`) talking directly to the Lipstick compositor via the `lipstick_recorder_manager` Wayland protocol, handling `y_inverted` readback, downscaling, RGBA-to-YUV conversion, and steady constant-framerate (CFR) pacing.
- **System & Microphone Audio Recording (PulseAudio):** Capture internal system audio (including Android / Waydroid apps via the active PulseAudio `.monitor` sink), microphone input, both mixed together, or video-only.
- **Clean MP4 Output Ready for Gallery:** Encodes and muxes MP4 files (`+faststart`) into `~/Videos/FishRecord/` and notifies Tracker so recordings appear immediately in the native Sailfish Gallery app.
- **Native Silica App & Active Cover:** Configurable resolution (`Native`, `1080p`, `720p`, `540p`), frame rate (`24` / `30` / `60 FPS`), video bitrate (`4`–`16 Mbps`), countdown (`0` / `3` / `5 s`), device diagnostics, and a built-in list of recent recordings (tap to play, press-and-hold to delete).
- **Automatic UI Localization:** Automatically renders in English or Polish based on your Sailfish OS system locale.

---

## Architecture

```text
Quick Settings (Top Menu)        Silica App & Active Cover
  EnableSwitch.qml                 MainPage.qml / CoverPage.qml
          \                                    /
           +---- D-Bus (org.fishrecord.Daemon) +
                             |
                  fishrecord-daemon.py
                 (systemd --user service)
                  /          |          \
  fishrecord-capture (C)   parec       ffmpeg / GStreamer
  setgid 'privileged'    PulseAudio    MP4 (+faststart)
  lipstick_recorder      (.monitor/    -> ~/Videos/FishRecord
                          mic PCM)
```

---

## Requirements

- A device running **Sailfish OS 4 or 5** (tested on Fairphone 5 with Sailfish OS 5.0.0.72 Tampella `aarch64`).
- **Developer Mode** enabled (**Settings → Developer tools**), with **Remote connection** enabled if installing from a PC.
- Internet access on the phone during installation so the installer can automatically fetch any missing packages (`gcc`, `make`, `wayland-devel`, `ffmpeg-tools`, `libsailfishapp-launcher`, `python3-dbus`, `python3-gobject`).

---

## How to Install

### Option A — From a PC over USB or Wi-Fi SSH (Recommended)

1. Clone this repository on your computer:
   ```bash
   git clone https://github.com/ihusky02/Sailfish-recorder.git
   cd Sailfish-recorder
   chmod +x install.sh
   ```
2. Run the installer, passing your phone's IP address (`192.168.2.15` for USB Developer Mode, or your phone's Wi-Fi IP):
   ```bash
   ./install.sh 192.168.2.15
   ```
   *(Optional)* Add `--restart-lipstick` to immediately reload Lipstick so the new Quick Settings toggle appears right away:
   ```bash
   ./install.sh 192.168.2.15 --restart-lipstick
   ```

### Option B — Directly on the Sailfish OS Device

Copy the repository onto your phone, open Terminal, and run:

```bash
cd Sailfish-recorder
chmod +x install.sh
devel-su ./install.sh --local
```

### Enabling the Quick Settings (Top Menu) Icon

The installer automatically registers the toggle in `dconf` (`/desktop/lipstick-jolla-home/topmenu_shortcuts`). If the icon does not appear immediately when you swipe down from the top edge:

- Open **Settings → Top Menu** and verify that **Screen record** (*Nagrywanie ekranu*) is enabled, **or**
- Restart Lipstick once (`systemctl --user restart lipstick`) or reboot the device.

---

## How to Uninstall

Run on the device (or over SSH as `root`):

```bash
devel-su ./uninstall.sh
```

Existing recordings saved in `~/Videos/FishRecord/` are preserved.

---

## Troubleshooting & Diagnostics

- **Verify Lipstick screen capture access:**
  ```bash
  /usr/local/bin/fishrecord-capture --probe
  ```
  It should output JSON with your screen resolution (e.g. `{"width":1224,"height":2700,...}`).
- **Check capture binary privileges** (Lipstick requires primary GID `privileged` via `SO_PEERCRED`):
  ```bash
  ls -l /usr/local/bin/fishrecord-capture
  # Expected: -rwxr-sr-x ... root privileged
  ```
- **Check background daemon status & logs:**
  ```bash
  systemctl --user status fishrecord-daemon.service
  cat ~/.cache/harbour-fishrecord/capture.log
  cat ~/.cache/harbour-fishrecord/mux.log
  ```

---

## License

- Original Sailfish-recorder source code, scripts, QML UI, and icons: **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)** — see [`LICENSE`](LICENSE).
- Wayland protocol definition [`protocol/lipstick-recorder.xml`](protocol/lipstick-recorder.xml): **MIT License** (Copyright (C) 2014 Jolla Ltd.).
