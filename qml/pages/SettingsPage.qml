/*
 * FishRecord — Settings & Diagnostics Page
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick 2.0
import Sailfish.Silica 1.0

Page {
    id: settingsPage
    allowedOrientations: Orientation.All

    Component.onCompleted: appWindow.probeCapabilities()

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: col.height + Theme.paddingLarge * 2

        Column {
            id: col
            width: parent.width
            spacing: Theme.paddingSmall

            PageHeader {
                title: appWindow.tr("Ustawienia nagrywania", "Recording Settings")
            }

            SectionHeader {
                text: appWindow.tr("Wideo", "Video")
            }

            ComboBox {
                width: parent.width
                label: appWindow.tr("Rozdzielczość", "Resolution")
                currentIndex: {
                    var vals = ["native", "1080p", "720p", "540p"]
                    var idx = vals.indexOf(appWindow.settings.resolution)
                    return idx >= 0 ? idx : 2
                }
                menu: ContextMenu {
                    MenuItem {
                        text: appWindow.tr("Natywna (pełna)", "Native (full)")
                        onClicked: appWindow.updateSetting("resolution", "native")
                    }
                    MenuItem {
                        text: "1080p"
                        onClicked: appWindow.updateSetting("resolution", "1080p")
                    }
                    MenuItem {
                        text: appWindow.tr("720p (zalecane)", "720p (recommended)")
                        onClicked: appWindow.updateSetting("resolution", "720p")
                    }
                    MenuItem {
                        text: appWindow.tr("540p (lekka)", "540p (lightweight)")
                        onClicked: appWindow.updateSetting("resolution", "540p")
                    }
                }
            }

            ComboBox {
                width: parent.width
                label: appWindow.tr("Klatki na sekundę", "Frame rate")
                currentIndex: {
                    var vals = [24, 30, 60]
                    var idx = vals.indexOf(appWindow.settings.fps)
                    return idx >= 0 ? idx : 1
                }
                menu: ContextMenu {
                    MenuItem {
                        text: "24 FPS"
                        onClicked: appWindow.updateSetting("fps", 24)
                    }
                    MenuItem {
                        text: "30 FPS"
                        onClicked: appWindow.updateSetting("fps", 30)
                    }
                    MenuItem {
                        text: "60 FPS"
                        onClicked: appWindow.updateSetting("fps", 60)
                    }
                }
            }

            ComboBox {
                width: parent.width
                label: appWindow.tr("Bitrate wideo", "Video bitrate")
                currentIndex: {
                    var vals = [4, 8, 12, 16]
                    var idx = vals.indexOf(appWindow.settings.bitrateMbps)
                    return idx >= 0 ? idx : 1
                }
                menu: ContextMenu {
                    MenuItem { text: "4 Mbps"; onClicked: appWindow.updateSetting("bitrateMbps", 4) }
                    MenuItem { text: "8 Mbps"; onClicked: appWindow.updateSetting("bitrateMbps", 8) }
                    MenuItem { text: "12 Mbps"; onClicked: appWindow.updateSetting("bitrateMbps", 12) }
                    MenuItem { text: "16 Mbps"; onClicked: appWindow.updateSetting("bitrateMbps", 16) }
                }
            }

            ComboBox {
                width: parent.width
                label: appWindow.tr("Enkoder", "Encoder")
                currentIndex: {
                    var vals = ["auto", "hardware", "software"]
                    var idx = vals.indexOf(appWindow.settings.encoderMode)
                    return idx >= 0 ? idx : 0
                }
                menu: ContextMenu {
                    MenuItem {
                        text: appWindow.tr("Automatyczny (HW → SW)", "Automatic (HW → SW)")
                        onClicked: appWindow.updateSetting("encoderMode", "auto")
                    }
                    MenuItem {
                        text: appWindow.tr("Sprzętowy (droidmedia H.264)", "Hardware (droidmedia H.264)")
                        onClicked: appWindow.updateSetting("encoderMode", "hardware")
                    }
                    MenuItem {
                        text: appWindow.tr("Programowy (FFmpeg / GStreamer)", "Software (FFmpeg / GStreamer)")
                        onClicked: appWindow.updateSetting("encoderMode", "software")
                    }
                }
            }

            SectionHeader {
                text: appWindow.tr("Zachowanie", "Behavior")
            }

            ComboBox {
                width: parent.width
                label: appWindow.tr("Odliczanie przed startem", "Start countdown")
                currentIndex: {
                    var vals = [0, 3, 5]
                    var idx = vals.indexOf(appWindow.settings.countdown)
                    return idx >= 0 ? idx : 1
                }
                menu: ContextMenu {
                    MenuItem {
                        text: appWindow.tr("Brak (natychmiast)", "None (immediate)")
                        onClicked: appWindow.updateSetting("countdown", 0)
                    }
                    MenuItem {
                        text: appWindow.tr("3 sekundy", "3 seconds")
                        onClicked: appWindow.updateSetting("countdown", 3)
                    }
                    MenuItem {
                        text: appWindow.tr("5 sekund", "5 seconds")
                        onClicked: appWindow.updateSetting("countdown", 5)
                    }
                }
            }

            TextSwitch {
                text: appWindow.tr("Powiadomienia systemowe", "System notifications")
                description: appWindow.tr(
                    "Pokazuj powiadomienie o starcie i zapisaniu nagrania",
                    "Show notification when recording starts and finishes"
                )
                checked: !!appWindow.settings.notifications
                onClicked: appWindow.updateSetting("notifications", checked)
            }

            SectionHeader {
                text: appWindow.tr("Diagnostyka urządzenia", "Device Diagnostics")
            }

            DetailItem {
                label: appWindow.tr("Ekran Lipstick", "Lipstick display")
                value: appWindow.capabilities && appWindow.capabilities.capture && appWindow.capabilities.capture.ok
                       ? (appWindow.capabilities.capture.width + " × " + appWindow.capabilities.capture.height)
                       : (appWindow.capabilities && appWindow.capabilities.capture
                          ? (appWindow.capabilities.capture.error || "Error")
                          : "...")
            }

            DetailItem {
                label: "droidmedia (HW H.264)"
                value: appWindow.capabilities && appWindow.capabilities.capture
                       ? (appWindow.capabilities.capture.droidmedia
                          ? appWindow.tr("Dostępny", "Available")
                          : appWindow.tr("Niedostępny", "Unavailable"))
                       : "..."
            }

            DetailItem {
                label: "FFmpeg"
                value: appWindow.capabilities
                       ? (appWindow.capabilities.ffmpeg
                          ? ("OK (" + (appWindow.capabilities.ffmpegVideoEncoder || "copy") + ")")
                          : appWindow.tr("Brak (zainstaluj ffmpeg-tools)", "Missing (install ffmpeg-tools)"))
                       : "..."
            }

            DetailItem {
                label: appWindow.tr("Monitor audio", "Audio monitor")
                value: appWindow.capabilities
                       ? (appWindow.capabilities.pulseMonitor || appWindow.tr("Brak", "None"))
                       : "..."
            }

            DetailItem {
                label: appWindow.tr("Katalog nagrań", "Output folder")
                value: "~/Videos/FishRecord"
            }
        }

        VerticalScrollDecorator {}
    }
}
