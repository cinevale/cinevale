import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Cinevale

// Settings → Tray (build feature "tray"): starting at login, in the tray or not, notifications, and a room's sound
// with the window closed. SettingsPage loads this by name; the values live on Main.qml's window, saved in config.ini.
ColumnLayout {
    id: panel
    spacing: 8
    readonly property var app: Window.window // Main.qml

    component Note: Label { Layout.fillWidth: true; color: Theme.textTertiary; font.pixelSize: Theme.fontSmall; wrapMode: Text.Wrap }

    Note { text: qsTr("Closing the window keeps Cinevale running in the tray (the menu bar on macOS). Quit from the tray icon, or with Ctrl+Q.") }
    SettingSwitch {
        objectName: "trayLogin"
        Layout.fillWidth: true
        Layout.topMargin: 8
        text: qsTr("Start Cinevale when you log in")
        checked: Autostart.enabled
        onToggled: Autostart.enabled = checked
    }
    SettingSwitch {
        objectName: "trayStartHidden"
        Layout.fillWidth: true
        enabled: Autostart.enabled
        text: qsTr("When it starts at login, stay in the tray")
        checked: panel.app.trayStartHidden
        onToggled: panel.app.trayStartHidden = checked
    }
    SettingSwitch {
        objectName: "trayNotify"
        Layout.fillWidth: true
        text: qsTr("Notify me when a download finishes or VOA adds a title")
        checked: panel.app.trayNotify
        onToggled: panel.app.trayNotify = checked
    }
    SettingSwitch {
        objectName: "trayMuteRoom"
        visible: Features.rooms
        Layout.fillWidth: true
        text: qsTr("Mute a room's video while the window is closed")
        checked: panel.app.trayMuteRoom
        onToggled: panel.app.trayMuteRoom = checked
    }
    Note {
        visible: Features.rooms
        text: qsTr("In a room, closing the window keeps you in it and in step with everyone; the sound comes back when the window does.")
    }
}
