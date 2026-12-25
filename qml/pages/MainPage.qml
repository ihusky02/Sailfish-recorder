/*
 * FishRecord — Main Page
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick 2.0
import Sailfish.Silica 1.0

Page {
    id: mainPage
    allowedOrientations: Orientation.All

    function audioLabel(mode) {
        if (mode === "none") return appWindow.tr("Bez dźwięku", "No audio")
        if (mode === "system") return appWindow.tr("Dźwięk systemowy", "System audio")
        if (mode === "mic") return appWindow.tr("Mikrofon", "Microphone")
        if (mode === "both") return appWindow.tr("System + Mikrofon", "System + Mic")
        return mode
    }

    SilicaListView {
        id: listView
        anchors.fill: parent
        model: appWindow.recordings

        PullDownMenu {
            MenuItem {
                text: appWindow.tr("Ustawienia", "Settings")
                onClicked: pageStack.push(Qt.resolvedUrl("SettingsPage.qml"))
            }
            MenuItem {
                text: appWindow.tr("Odśwież", "Refresh")
                onClicked: appWindow.syncAll()
            }
        }

        header: Column {
            width: listView.width
            spacing: Theme.paddingMedium

            PageHeader {
                title: appWindow.tr("Nagrywanie ekranu", "Screen Recorder")
            }

            // Daemon warning if user service is stopped
            Rectangle {
                visible: !appWindow.daemonAvailable
                width: parent.width - Theme.horizontalPageMargin * 2
                height: daemonWarnLabel.height + Theme.paddingMedium * 2
                anchors.horizontalCenter: parent.horizontalCenter
                radius: Theme.paddingSmall
                color: Theme.rgba("#ff3b4a", 0.18)
                border.color: Theme.rgba("#ff3b4a", 0.6)
                border.width: 1

                Label {
                    id: daemonWarnLabel
                    anchors.centerIn: parent
                    width: parent.width - Theme.paddingLarge
                    wrapMode: Text.Wrap
                    font.pixelSize: Theme.fontSizeSmall
                    color: Theme.primaryColor
                    text: appWindow.tr(
                        "Usługa w tle fishrecord-daemon nie działa. Uruchom ją poleceniem:\nsystemctl --user start fishrecord-daemon",
                        "Background service fishrecord-daemon is not running. Start it with:\nsystemctl --user start fishrecord-daemon"
                    )
                }
            }

            // Hero Record Control
            Item {
                width: parent.width
                height: Theme.itemSizeHuge * 1.9

                Rectangle {
                    id: outerRing
                    width: Theme.itemSizeHuge * 1.35
                    height: width
                    radius: width / 2
                    anchors.centerIn: parent
                    color: Theme.rgba(appWindow.isRecording ? "#ff3b4a" : Theme.highlightBackgroundColor,
                                      recordMouse.pressed ? 0.30 : 0.14)
                    border.width: 4
                    border.color: appWindow.isRecording ? "#ff3b4a" : Theme.highlightColor

                    Rectangle {
                        id: innerShape
                        anchors.centerIn: parent
                        width: appWindow.recState === "recording" ? parent.width * 0.38 : parent.width * 0.56
                        height: width
                        radius: appWindow.recState === "recording" ? Theme.paddingSmall : width / 2
                        color: appWindow.recState === "stopping" ? Theme.secondaryColor : "#e62e3d"

                        Behavior on width { NumberAnimation { duration: 180 } }
                        Behavior on radius { NumberAnimation { duration: 180 } }

                        SequentialAnimation on opacity {
                            running: appWindow.recState === "recording"
                            loops: Animation.Infinite
                            NumberAnimation { to: 0.55; duration: 700 }
                            NumberAnimation { to: 1.0; duration: 700 }
                            onRunningChanged: if (!running) innerShape.opacity = 1.0
                        }
                    }

                    Label {
                        visible: appWindow.recState === "countdown"
                        anchors.centerIn: parent
                        font.pixelSize: Theme.fontSizeHuge * 1.3
                        font.bold: true
                        color: "white"
                        text: appWindow.countdownSeconds
                    }

                    MouseArea {
                        id: recordMouse
                        anchors.fill: parent
                        enabled: appWindow.daemonAvailable && appWindow.recState !== "stopping"
                        onClicked: appWindow.toggleRecording()
                    }
                }
            }

            // Status & Timer
            Label {
                width: parent.width - Theme.horizontalPageMargin * 2
                anchors.horizontalCenter: parent.horizontalCenter
                horizontalAlignment: Text.AlignHCenter
                font.pixelSize: appWindow.recState === "recording" ? Theme.fontSizeHuge : Theme.fontSizeLarge
                color: appWindow.isRecording ? "#ff5260" : Theme.primaryColor
                text: {
                    if (appWindow.recState === "countdown")
                        return appWindow.tr("Rozpoczynanie za ", "Starting in ") + appWindow.countdownSeconds + " s"
                    if (appWindow.recState === "recording")
                        return appWindow.formatTimer(appWindow.elapsedSeconds)
                    if (appWindow.recState === "stopping")
                        return appWindow.tr("Zapisywanie nagrania...", "Saving recording...")
                    return appWindow.tr("Dotknij, aby rozpocząć", "Tap to start recording")
                }
            }

            Label {
                width: parent.width - Theme.horizontalPageMargin * 2
                anchors.horizontalCenter: parent.horizontalCenter
                horizontalAlignment: Text.AlignHCenter
                font.pixelSize: Theme.fontSizeExtraSmall
                color: Theme.secondaryColor
                wrapMode: Text.Wrap
                text: appWindow.settings.resolution + " • "
                      + appWindow.settings.fps + " FPS • "
                      + appWindow.settings.bitrateMbps + " Mbps • "
                      + audioLabel(appWindow.settings.audioMode)
            }

            Label {
                visible: appWindow.lastError.length > 0
                width: parent.width - Theme.horizontalPageMargin * 2
                anchors.horizontalCenter: parent.horizontalCenter
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeExtraSmall
                color: "#ff6670"
                text: appWindow.lastError
            }

            // Quick Audio Mode Switcher
            ComboBox {
                width: parent.width
                enabled: appWindow.recState === "idle"
                label: appWindow.tr("Źródło dźwięku", "Audio source")
                currentIndex: {
                    var modes = ["none", "system", "mic", "both"]
                    var idx = modes.indexOf(appWindow.settings.audioMode)
                    return idx >= 0 ? idx : 1
                }
                menu: ContextMenu {
                    MenuItem {
                        text: appWindow.tr("Bez dźwięku", "No audio")
                        onClicked: appWindow.updateSetting("audioMode", "none")
                    }
                    MenuItem {
                        text: appWindow.tr("Dźwięk systemowy", "System audio")
                        onClicked: appWindow.updateSetting("audioMode", "system")
                    }
                    MenuItem {
                        text: appWindow.tr("Mikrofon", "Microphone")
                        onClicked: appWindow.updateSetting("audioMode", "mic")
                    }
                    MenuItem {
                        text: appWindow.tr("System + Mikrofon", "System + Microphone")
                        onClicked: appWindow.updateSetting("audioMode", "both")
                    }
                }
            }

            SectionHeader {
                text: appWindow.tr("Ostatnie nagrania", "Recent recordings")
            }
        }

        delegate: ListItem {
            id: recItem
            width: listView.width
            contentHeight: Theme.itemSizeMedium

            onClicked: Qt.openUrlExternally("file://" + modelData.path)

            menu: ContextMenu {
                MenuItem {
                    text: appWindow.tr("Odtwórz", "Play")
                    onClicked: Qt.openUrlExternally("file://" + modelData.path)
                }
                MenuItem {
                    text: appWindow.tr("Usuń", "Delete")
                    onClicked: {
                        var path = modelData.path
                        recItem.remorseAction(appWindow.tr("Usuwanie nagrania", "Deleting recording"), function() {
                            appWindow.deleteRecording(path)
                        })
                    }
                }
            }

            Row {
                anchors {
                    left: parent.left
                    right: parent.right
                    verticalCenter: parent.verticalCenter
                    leftMargin: Theme.horizontalPageMargin
                    rightMargin: Theme.horizontalPageMargin
                }
                spacing: Theme.paddingMedium

                Image {
                    width: Theme.iconSizeMedium
                    height: Theme.iconSizeMedium
                    anchors.verticalCenter: parent.verticalCenter
                    source: "image://theme/icon-m-video?" + (recItem.highlighted ? Theme.highlightColor : Theme.primaryColor)
                }

                Column {
                    width: parent.width - Theme.iconSizeMedium - Theme.paddingMedium
                    anchors.verticalCenter: parent.verticalCenter

                    Label {
                        width: parent.width
                        truncationMode: TruncationMode.Fade
                        color: recItem.highlighted ? Theme.highlightColor : Theme.primaryColor
                        text: modelData.name
                    }

                    Label {
                        width: parent.width
                        font.pixelSize: Theme.fontSizeExtraSmall
                        color: recItem.highlighted ? Theme.secondaryHighlightColor : Theme.secondaryColor
                        text: (modelData.duration > 0 ? appWindow.formatTimer(modelData.duration) + " • " : "")
                              + appWindow.formatBytes(modelData.size)
                    }
                }
            }
        }

        ViewPlaceholder {
            enabled: listView.count === 0
            text: appWindow.tr("Brak nagrań", "No recordings yet")
            hintText: appWindow.tr(
                "Rozpocznij nagrywanie powyżej lub z Szybkich ustawień (Top Menu)",
                "Start a recording above or from Quick Settings (Top Menu)"
            )
            verticalOffset: Theme.itemSizeHuge * 1.4
        }

        VerticalScrollDecorator {}
    }
}
