/*
 * FishRecord — Quick Settings (Top Menu) Toggle
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick 2.0
import Sailfish.Silica 1.0
import com.jolla.settings 1.0
import com.jolla.settings.system 1.0
import Nemo.DBus 2.0

SettingsToggle {
    id: root

    readonly property bool isPolish: Qt.locale().name.slice(0, 2).toLowerCase() === "pl"
    property string recState: "idle"
    property int elapsedSeconds: 0
    property int countdownSeconds: 0

    function formatTimer(sec) {
        var m = Math.floor(sec / 60)
        var s = sec % 60
        return (m < 10 ? "0" : "") + m + ":" + (s < 10 ? "0" : "") + s
    }

    name: {
        if (recState === "countdown") {
            return (isPolish ? "Start za " : "Start in ") + countdownSeconds + "s"
        }
        if (recState === "recording") {
            return "REC " + formatTimer(elapsedSeconds)
        }
        if (recState === "stopping") {
            return isPolish ? "Zapisywanie..." : "Saving..."
        }
        return isPolish ? "Nagrywanie" : "Screen record"
    }

    icon.source: (recState === "recording" || recState === "countdown")
                 ? "/usr/share/harbour-fishrecord/icons/icon-m-fishrecord-active.png"
                 : "/usr/share/harbour-fishrecord/icons/icon-m-fishrecord.png"

    available: true
    busy: recState === "stopping"
    checked: recState === "recording" || recState === "countdown"

    onToggled: {
        busy = true
        busyResetTimer.restart()
        recorderBus.call("toggle", [])
    }

    Timer {
        id: busyResetTimer
        interval: 2500
        repeat: false
        onTriggered: {
            if (root.recState !== "stopping") {
                root.busy = false
            }
        }
    }

    DBusInterface {
        id: recorderBus

        bus: DBus.SessionBus
        service: "org.fishrecord.Daemon"
        path: "/org/fishrecord/Daemon"
        iface: "org.fishrecord.Daemon"

        signalsEnabled: true

        function stateChanged(recording, state, elapsed, countdown, lastError) {
            root.recState = state
            root.elapsedSeconds = elapsed
            root.countdownSeconds = countdown
            root.checked = recording
            root.busy = (state === "stopping")
            if (state !== "stopping") {
                busyResetTimer.stop()
            }
        }
    }

    Component.onCompleted: recorderBus.call("refresh", [])

    onVisibleChanged: {
        if (visible) {
            recorderBus.call("refresh", [])
        }
    }
}
