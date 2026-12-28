import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import Cinevale

// Settings → VOA (build feature "voa", Indexers.h): your Prowlarr's or Jackett's address and API key, and the indexers
// it has.
// SettingsPage loads this by name.
ColumnLayout {
    id: panel
    spacing: 8
    property string message: ""
    property string manager: Indexers.manager // the one picked here; saved by Connect
    readonly property bool jackett: manager === "jackett"
    readonly property string managerName: jackett ? "Jackett" : "Prowlarr"

    Label { text: qsTr("Indexer manager"); color: Theme.textSecondary }
    RowLayout {
        spacing: 8
        FlatButton {
            objectName: "prowlarrButton"
            text: "Prowlarr"
            accent: !panel.jackett
            onClicked: { panel.manager = "prowlarr"; panel.message = "" }
        }
        FlatButton {
            objectName: "jackettButton"
            text: "Jackett"
            accent: panel.jackett
            onClicked: { panel.manager = "jackett"; panel.message = "" }
        }
    }
    Label {
        visible: panel.jackett && Features.usenet
        Layout.fillWidth: true
        text: qsTr("Jackett has torrent indexers only: for Usenet, use Prowlarr.")
        color: Theme.textTertiary
        font.pixelSize: Theme.fontSmall
        wrapMode: Text.Wrap
    }
    Label { text: qsTr("%1 address").arg(panel.managerName); color: Theme.textSecondary; Layout.topMargin: 8 }
    UnderlineField {
        id: urlField
        Layout.fillWidth: true
        text: panel.manager === Indexers.manager ? Indexers.prowlarrUrl : ""
        placeholderText: panel.jackett ? "http://localhost:9117" : "http://localhost:9696"
    }
    Label { text: qsTr("API key"); color: Theme.textSecondary }
    UnderlineField {
        id: keyField
        Layout.fillWidth: true
        echoMode: TextInput.Password
        inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
        placeholderText: Indexers.configured && panel.manager === Indexers.manager ? "••••••••••••••••"
                         : panel.jackett ? qsTr("From the top of Jackett's page") : qsTr("From Prowlarr's Settings → General")
        onAccepted: connectButton.clicked()
    }
    RowLayout {
        spacing: 12
        FlatButton {
            id: connectButton
            text: qsTr("Connect")
            accent: true
            onClicked: {
                panel.message = Indexers.setup(urlField.text, keyField.text, panel.manager)
                keyField.text = ""
            }
        }
        Label {
            Layout.fillWidth: true
            text: panel.message !== "" ? panel.message : !Indexers.configured ? qsTr("Cinevale comes with no indexers: it searches the ones in your %1.").arg(panel.managerName)
                : Indexers.problem !== "" ? Indexers.problem : (Indexers.list.length === 1 ? qsTr("Connected: 1 indexer.") : qsTr("Connected: %1 indexers.").arg(Indexers.list.length))
            color: panel.message !== "" || (Indexers.configured && Indexers.problem !== "") ? Theme.danger : Theme.textTertiary
            font.pixelSize: Theme.fontSmall
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
        }
    }
    Loader { // build feature "usenet": its client's settings, loaded by name only in builds that have it
        active: Features.usenet
        Layout.fillWidth: true
        source: active ? "VoaUsenetSettings.qml" : ""
    }
    Label { text: qsTr("Library folders"); color: Theme.textSecondary; Layout.topMargin: 16 }
    Repeater {
        model: [["movie", qsTr("Movies")], ["tv", qsTr("Series")]]
        delegate: RowLayout {
            required property var modelData
            Layout.fillWidth: true
            spacing: 12
            Label { text: modelData[1]; color: Theme.textPrimary; Layout.preferredWidth: 70 }
            Label {
                Layout.fillWidth: true
                readonly property string folder: modelData[0] === "movie" ? Indexers.moviesFolder : Indexers.seriesFolder
                text: folder !== "" ? folder : qsTr("Not set: downloads stay where they are")
                textFormat: Text.PlainText
                elide: Text.ElideMiddle
                color: folder !== "" ? Theme.textPrimary : Theme.textTertiary
            }
            FlatButton {
                objectName: "voaFolder:" + modelData[0]
                text: qsTr("Choose…")
                onClicked: { folderDialog.kind = modelData[0]; folderDialog.open() }
            }
        }
    }
    Label {
        Layout.fillWidth: true
        text: qsTr("Finished downloads go here, named like Movies/Title (Year)/Title (Year) WEBDL-1080p.mkv, and linked to their title so Play works. A hardlink where the disk allows, so seeding goes on with no extra space; a copy where it doesn't. The download client must be on this computer: VOA can't import from one elsewhere.")
        color: Theme.textTertiary
        font.pixelSize: Theme.fontSmall
        wrapMode: Text.Wrap
    }
    FolderDialog {
        id: folderDialog
        property string kind: "movie"
        title: kind === "movie" ? qsTr("Choose your Movies folder") : qsTr("Choose your Series folder")
        onAccepted: panel.message = Indexers.setFolder(kind, selectedFolder) // "" when saved
    }

    VoaProfilesEditor { Layout.fillWidth: true }

    Label { text: qsTr("Indexers"); color: Theme.textSecondary; Layout.topMargin: 16; visible: Indexers.list.length > 0 }
    Repeater {
        model: Indexers.list
        delegate: Label {
            required property var modelData
            Layout.fillWidth: true
            text: modelData.name + "  ·  " + (modelData.protocol === "usenet" ? "Usenet" : qsTr("Torrents"))
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSmall
        }
    }
}
