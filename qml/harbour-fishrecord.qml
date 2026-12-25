/*
 * FishRecord — Native Sailfish OS Screen & Audio Recorder
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick 2.0
import Sailfish.Silica 1.0
import Nemo.DBus 2.0
import "pages"
import "cover"

ApplicationWindow {
    id: appWindow

    readonly property bool isPolish: Qt.locale().name.slice(0, 2).toLowerCase() === "pl"

    property string recState: "idle"
    property bool isRecording: false
    property int elapsedSeconds: 0
    property int countdownSeconds: 0
    property string lastError: ""
    property string encoderUsed: ""
    property int screenWidth: 0
    property int screenHeight: 0
    property bool hasDroidmedia: false
    property bool daemonAvailable: false

    property var settings: ({
        "resolution": "720p",
        "fps": 30,
        "bitrateMbps": 8,
        "audioMode": "system",
        "encoderMode": "auto",
        "countdown": 3,
        "notifications": true
    })

    property var recordings: []
    property var capabilities: null

    function tr(pl, en) {
        return isPolish ? pl : en
    }

    function formatTimer(sec) {
        var total = Math.max(0, sec | 0)
        var h = Math.floor(total / 3600)
        var m = Math.floor((total % 3600) / 60)
        var s = total % 60
        var mm = (m < 10 ? "0" : "") + m
        var ss = (s < 10 ? "0" : "") + s
        return h > 0 ? (h + ":" + mm + ":" + ss) : (mm + ":" + ss)
    }

    function formatBytes(bytes) {
        if (bytes < 1024) return bytes + " B"
        if (bytes < 1024 * 1024) return (bytes / 1024).toFixed(1) + " KB"
        return (bytes / (1024 * 1024)).toFixed(1) + " MB"
    }

    function syncAll() {
        daemonBus.typedCall("getState", [], function(res) {
            daemonAvailable = true
            try {
                var st = JSON.parse(res)
                recState = st.state || "idle"
                isRecording = !!st.recording
                elapsedSeconds = st.elapsed || 0
                countdownSeconds = st.countdown || 0
                lastError = st.lastError || ""
                encoderUsed = st.encoderUsed || ""
                screenWidth = st.screenWidth || 0
                screenHeight = st.screenHeight || 0
                hasDroidmedia = !!st.hasDroidmedia
            } catch (e) {}
        }, function(err) {
            daemonAvailable = false
        })

        daemonBus.typedCall("getSettings", [], function(res) {
            try {
                settings = JSON.parse(res)
            } catch (e) {}
        })

        refreshRecordings()
    }

    function refreshRecordings() {
        daemonBus.typedCall("listRecordings", [], function(res) {
            try {
                recordings = JSON.parse(res)
            } catch (e) {
                recordings = []
            }
        })
    }

    function probeCapabilities() {
        daemonBus.typedCall("probeCapabilities", [], function(res) {
            try {
                capabilities = JSON.parse(res)
            } catch (e) {}
        })
    }

    function updateSetting(key, value) {
        var next = {}
        for (var k in settings) {
            next[k] = settings[k]
        }
        next[key] = value
        settings = next
        daemonBus.typedCall("setSettings", [{ "type": "s", "value": JSON.stringify(next) }])
    }

    function toggleRecording() {
        lastError = ""
        daemonBus.call("toggle", [])
    }

    function deleteRecording(path, callback) {
        daemonBus.typedCall("deleteRecording", [{ "type": "s", "value": path }], function(ok) {
            refreshRecordings()
            if (callback) callback(ok)
        })
    }

    DBusInterface {
        id: daemonBus

        bus: DBus.SessionBus
        service: "org.fishrecord.Daemon"
        path: "/org/fishrecord/Daemon"
        iface: "org.fishrecord.Daemon"

        signalsEnabled: true

        function stateChanged(recording, state, elapsed, countdown, err) {
            appWindow.daemonAvailable = true
            appWindow.isRecording = recording
            appWindow.recState = state
            appWindow.elapsedSeconds = elapsed
            appWindow.countdownSeconds = countdown
            appWindow.lastError = err
        }

        function recordingFinished(path, duration, sizeBytes) {
            appWindow.refreshRecordings()
        }

        function settingsChanged(settingsJson) {
            try {
                appWindow.settings = JSON.parse(settingsJson)
            } catch (e) {}
        }
    }

    Component.onCompleted: syncAll()

    onApplicationActiveChanged: {
        if (applicationActive) {
            syncAll()
        }
    }

    initialPage: Component { MainPage {} }
    cover: Component { CoverPage {} }
    allowedOrientations: defaultAllowedOrientations
}
