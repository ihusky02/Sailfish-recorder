/*
 * FishRecord — Active Cover Page
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick 2.0
import Sailfish.Silica 1.0

CoverBackground {
    id: cover

    Column {
        anchors.centerIn: parent
        width: parent.width - Theme.paddingLarge * 2
        spacing: Theme.paddingMedium

        Rectangle {
            width: Theme.iconSizeLarge
            height: Theme.iconSizeLarge
            radius: width / 2
            anchors.horizontalCenter: parent.horizontalCenter
            color: "transparent"
            border.width: 3
            border.color: appWindow.isRecording ? "#ff3b4a" : Theme.primaryColor

            Rectangle {
                anchors.centerIn: parent
                width: appWindow.recState === "recording" ? parent.width * 0.42 : parent.width * 0.56
                height: width
                radius: appWindow.recState === "recording" ? 6 : width / 2
                color: appWindow.isRecording ? "#ff3b4a" : Theme.highlightColor
            }
        }

        Label {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            font.pixelSize: Theme.fontSizeLarge
            color: appWindow.isRecording ? "#ff5260" : Theme.primaryColor
            text: {
                if (appWindow.recState === "countdown")
                    return appWindow.countdownSeconds + " s"
                if (appWindow.recState === "recording")
                    return appWindow.formatTimer(appWindow.elapsedSeconds)
                if (appWindow.recState === "stopping")
                    return appWindow.tr("Zapis...", "Saving...")
                return "FishRecord"
            }
        }

        Label {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            font.pixelSize: Theme.fontSizeExtraSmall
            color: Theme.secondaryColor
            text: {
                if (appWindow.recState === "recording")
                    return appWindow.tr("Nagrywanie", "Recording")
                if (appWindow.recState === "countdown")
                    return appWindow.tr("Odliczanie", "Countdown")
                return appWindow.settings.resolution + " • " + appWindow.settings.fps + " FPS"
            }
        }
    }

    CoverActionList {
        CoverAction {
            iconSource: appWindow.isRecording
                        ? "image://theme/icon-cover-pause"
                        : "image://theme/icon-cover-play"
            onTriggered: appWindow.toggleRecording()
        }
    }
}
