import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Cinevale

// Settings → Sandbox (build feature "sandbox"): what the sandbox does on this computer, Strict mode, and the opt-out.
// SettingsPage loads this by name; the values live in config.ini's [sandbox] (SandboxStatus).
ColumnLayout {
    id: panel
    spacing: 8

    component Note: Label { Layout.fillWidth: true; color: Theme.textTertiary; font.pixelSize: Theme.fontSmall; wrapMode: Text.Wrap }

    Component.onCompleted: SandboxStatus.check()

    Note {
        text: qsTr("Media files are opened in a separate, locked-down helper with no network and no access to your files, so a "
                   + "file made to attack the player can't reach your data. For now it covers casting files and cutting recordings; "
                   + "the player itself comes next.")
    }
    Label {
        objectName: "sandboxStatus"
        Layout.fillWidth: true
        Layout.topMargin: 8
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
        color: SandboxStatus.checking ? Theme.textTertiary : SandboxStatus.sandboxed ? Theme.textPrimary : Theme.danger
        text: SandboxStatus.checking ? qsTr("Checking the sandbox on this computer…")
            : SandboxStatus.sandboxed ? qsTr("Sandboxed: %1").arg(SandboxStatus.status)
            : qsTr("Not sandboxed: %1").arg(SandboxStatus.status)
    }
    Note {
        visible: SandboxStatus.windows
        text: qsTr("The Windows sandbox hasn't been checked on Windows yet.")
    }
    SettingSwitch {
        objectName: "sandboxStrict"
        Layout.fillWidth: true
        Layout.topMargin: 8
        text: qsTr("Strict: software decoding only")
        checked: SandboxStatus.strict
        onToggled: SandboxStatus.strict = checked
    }
    Note {
        text: qsTr("Keeps the graphics card out of the helper too, closing off driver bugs, at the cost of more CPU (heavy for 4K). "
                   + "Converting video for a TV then needs a software encoder.")
    }
    SettingSwitch {
        objectName: "sandboxAllowUnsandboxed"
        Layout.fillWidth: true
        Layout.topMargin: 8
        text: qsTr("Allow opening media without the sandbox")
        checked: SandboxStatus.allowUnsandboxed
        onToggled: SandboxStatus.allowUnsandboxed = checked
    }
    Note {
        text: qsTr("A risk: only for a computer where the sandbox can't work. Media is then opened with Cinevale's full access to your files.")
    }
    Label {
        Layout.fillWidth: true
        visible: SandboxStatus.error !== ""
        text: SandboxStatus.error
        color: Theme.danger
        wrapMode: Text.Wrap
    }
}
