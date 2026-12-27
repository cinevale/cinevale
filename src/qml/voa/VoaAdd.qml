import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import OpenRave

// Adding to VOA: a movie or series found on TMDB by name, or the ones already in the library folder (scan).
ThemedDialog {
    id: dialog
    required property Item voa
    property string kind: "movie"
    property var found: [] // TMDB's answers
    property bool looked: false // TMDB answered the text as it is: "nothing found" rather than "looking"
    signal scan()
    title: qsTr("Add to VOA")
    width: Math.min(560, (parent ? parent.width : 600) - 48)
    standardButtons: Dialog.Close
    onAboutToShow: { kind = voa.kind; field.text = ""; found = []; field.forceActiveFocus() }

    Timer { // TMDB, once typing pauses
        id: findDelay
        interval: 400
        onTriggered: {
            const text = field.text.trim(), k = dialog.kind
            if (text === "") { dialog.found = []; return }
            TmdbClient.get(k === "movie" ? "search/movie" : "search/tv", { query: text }, 24, (data) => {
                if (field.text.trim() !== text || dialog.kind !== k) return
                dialog.found = (data?.results ?? []).slice(0, 8)
                dialog.looked = true
            })
        }
    }

    ColumnLayout {
        anchors { left: parent.left; right: parent.right }
        spacing: 10
        RowLayout {
            spacing: 6
            Repeater {
                model: [["movie", qsTr("Movie")], ["tv", qsTr("Series")]]
                delegate: FlatButton {
                    required property var modelData
                    objectName: "voaAddKind:" + modelData[0]
                    text: modelData[1]
                    accent: dialog.kind === modelData[0]
                    leftPadding: 16
                    rightPadding: 16
                    onClicked: { dialog.kind = modelData[0]; dialog.found = []; dialog.looked = false; findDelay.restart() }
                }
            }
        }
        UnderlineField {
            id: field
            objectName: "voaAddField"
            Layout.fillWidth: true
            placeholderText: dialog.kind === "movie" ? qsTr("Find a movie on TMDB") : qsTr("Find a series on TMDB")
            onTextChanged: { dialog.looked = false; findDelay.restart() }
        }
        Repeater { // what TMDB found
            model: dialog.found
            delegate: ItemDelegate {
                id: row
                required property var modelData
                readonly property bool added: Indexers.titles.length >= 0 && Indexers.has(dialog.kind, String(modelData.id))
                Layout.fillWidth: true
                objectName: "voaFound:" + modelData.id
                enabled: !added
                contentItem: RowLayout {
                    Label {
                        Layout.fillWidth: true
                        text: dialog.voa.nameOf(row.modelData) + (dialog.voa.year(row.modelData) ? " (" + dialog.voa.year(row.modelData) + ")" : "")
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: Theme.textPrimary
                    }
                    Label { visible: row.added; text: qsTr("On VOA"); color: Theme.textTertiary; font.pixelSize: Theme.fontSmall }
                }
                background: Rectangle { color: row.hovered ? Theme.controlHover : Theme.control; radius: Theme.radiusButton }
                onClicked: {
                    Indexers.add(dialog.kind, String(modelData.id), modelData)
                    field.text = ""
                    dialog.found = []
                }
            }
        }
        Label {
            Layout.fillWidth: true
            visible: field.text.trim() !== "" && dialog.found.length === 0
            text: dialog.looked ? qsTr("Nothing found on TMDB. Check the spelling.") : qsTr("Looking…")
            color: Theme.textTertiary
            wrapMode: Text.Wrap
        }
        // An existing library: its folder walked and matched to TMDB (VoaScan.qml); files stay where they are.
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            readonly property string folder: dialog.kind === "movie" ? Indexers.moviesFolder : Indexers.seriesFolder
            Label {
                Layout.fillWidth: true
                text: parent.folder !== "" ? qsTr("Already have some in your folder?") : qsTr("Set a folder in Settings → VOA to import what's already there.")
                color: Theme.textTertiary
                font.pixelSize: Theme.fontSmall
                wrapMode: Text.Wrap
            }
            FlatButton {
                objectName: "voaScan"
                visible: parent.folder !== ""
                text: dialog.kind === "movie" ? qsTr("Import existing movies") : qsTr("Import existing series")
                leftPadding: 16
                rightPadding: 16
                onClicked: { dialog.voa.tab = dialog.kind; dialog.close(); dialog.scan() }
            }
        }
    }
}
