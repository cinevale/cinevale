import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import OpenRave

// Settings → Extensions (build feature "extensions", Extensions.h): what's in the folder, each with its own switch; new
// ones start off. SettingsPage loads this by name, so shared QML never names the Extensions singleton (audit QML-4).
ColumnLayout {
    id: panel
    spacing: 8

    RowLayout {
        Layout.fillWidth: true
        Label { Layout.fillWidth: true; text: qsTr("Extensions"); color: Theme.textSecondary }
        FlatButton { text: qsTr("Open folder"); onClicked: Qt.openUrlExternally(Extensions.folder) }
        FlatButton { text: qsTr("Reload"); onClicked: Extensions.rescan() }
    }
    Label {
        Layout.fillWidth: true
        text: Extensions.list.length === 0
              ? qsTr("None yet. Each extension is a folder with an extension.json and its mpv scripts (.lua or .js).")
              : qsTr("Extensions run code inside the player: turn on only those you trust. They load as the next video opens; one turned off stays until you restart.")
        color: Theme.textTertiary
        font.pixelSize: Theme.fontSmall
        wrapMode: Text.Wrap
    }
    Repeater {
        model: Extensions.list
        delegate: ColumnLayout {
            id: ext
            required property var modelData
            Layout.fillWidth: true
            Layout.topMargin: 8
            spacing: 2
            SettingSwitch {
                Layout.fillWidth: true
                enabled: ext.modelData.error === ""
                text: ext.modelData.name + (ext.modelData.version ? "  " + ext.modelData.version : "")
                checked: ext.modelData.enabled && ext.modelData.error === ""
                onToggled: Extensions.setEnabled(ext.modelData.id, checked)
            }
            Label {
                Layout.fillWidth: true
                visible: text !== ""
                text: ext.modelData.error !== "" ? qsTr("Can't load: %1").arg(ext.modelData.error)
                      : [ext.modelData.description,
                         ext.modelData.hosts.length ? qsTr("Plays links from %1, just for you.").arg(ext.modelData.hosts.join(", ")) : "",
                         ext.modelData.controlsPlayback && Features.rooms
                           ? qsTr("Controls playback: not loaded for videos opened as a room member without control.") : ""]
                        .filter(s => s !== "").join(" ")
                color: ext.modelData.error !== "" ? Theme.danger : Theme.textTertiary
                font.pixelSize: Theme.fontSmall
                wrapMode: Text.Wrap
                textFormat: Text.PlainText // from the extension's own manifest
            }
            Loader { // ExtensionLoader.qml: its own settings panel (UI extensions), while it's on
                Layout.fillWidth: true
                Layout.topMargin: 4
                Component.onCompleted: setSource("ExtensionLoader.qml", { ext: ext.modelData, file: ext.modelData.ui.settings })
            }
        }
    }
}
