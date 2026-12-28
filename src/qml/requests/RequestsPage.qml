import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Cinevale

// The library's Requests section (build feature "requests", with "voa"): what was requested from title pages, newest
// first, each with where it is (looking for it, downloading, waiting for its release, available), Open in VOA and
// Cancel. LibraryView loads this by name.
Item {
    id: page
    readonly property var items: Indexers.requests // read once per change, not once per row
    objectName: "requestsPage"
    readonly property bool hasHero: false
    property real sidePadding: 48
    property real topInset: 0
    property var cancelling: null // the request the confirm dialog is about

    function stateText(r) {
        switch (r.state) {
        case "available": return qsTr("Available")
        case "downloading": return qsTr("Downloading, %1%").arg(Math.floor((r.progress ?? 0) * 100))
        case "waiting": return r.kind === "tv" ? qsTr("Waiting for new episodes") : qsTr("Waiting for its release")
        default: return Indexers.configured ? qsTr("Looking for it") : qsTr("Connect Prowlarr or Jackett in Settings → VOA to find it")
        }
    }

    ColumnLayout {
        anchors { fill: parent; topMargin: page.topInset + 24; leftMargin: page.sidePadding; rightMargin: page.sidePadding }
        spacing: 16

        Label {
            text: qsTr("Requests")
            color: Theme.textPrimary
            font.pixelSize: Theme.fontTitle
            font.weight: Font.DemiBold
        }

        EmptyState {
            visible: page.items.length === 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            title: qsTr("No requests yet")
            text: qsTr("Press the + on a movie's or series' page: it's found and downloaded, or waited for until it's out.")
        }

        ListView {
            id: list
            objectName: "requestsList"
            visible: page.items.length > 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 12
            model: page.items
            delegate: Rectangle {
                id: row
                required property var modelData
                readonly property string name: modelData.title ?? modelData.name ?? ""
                readonly property string year: (modelData.release_date ?? modelData.first_air_date ?? "").slice(0, 4)
                width: ListView.view.width
                height: 96
                radius: Theme.radiusTile
                color: Theme.surface
                RowLayout {
                    anchors { fill: parent; margins: 12 }
                    spacing: 16
                    RoundImage {
                        Layout.preferredWidth: 128
                        Layout.preferredHeight: 72
                        source: row.modelData.backdrop_path ? "image://art/title/w300" + row.modelData.backdrop_path : ""
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 4
                        Label {
                            Layout.fillWidth: true
                            text: row.name + (row.year !== "" ? " (" + row.year + ")" : "")
                            color: Theme.textPrimary
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                            textFormat: Text.PlainText
                        }
                        Label {
                            objectName: "requestState:" + row.modelData.id
                            Layout.fillWidth: true
                            text: (row.modelData.kind === "tv" ? qsTr("Series") : qsTr("Movie")) + "  ·  " + page.stateText(row.modelData)
                            color: row.modelData.state === "available" ? Theme.accent : Theme.textSecondary
                            elide: Text.ElideRight
                        }
                    }
                    FlatButton {
                        objectName: "requestOpen:" + row.modelData.id
                        text: qsTr("Open in VOA")
                        onClicked: app.openVoa(row.modelData.kind, row.modelData.id)
                    }
                    FlatButton {
                        objectName: "requestCancel:" + row.modelData.id
                        text: qsTr("Cancel")
                        onClicked: { page.cancelling = row.modelData; confirm.open() }
                    }
                }
            }
        }
    }

    ThemedDialog {
        id: confirm
        objectName: "requestCancelDialog"
        width: Math.min(420, page.width - 32)
        title: qsTr("Cancel this request?")
        onVisibleChanged: if (!visible) page.cancelling = null
        ColumnLayout {
            anchors.fill: parent
            spacing: 20
            Label {
                Layout.fillWidth: true
                text: page.cancelling ? qsTr("%1 comes off VOA's list: it isn't looked for or downloaded any more. Files already downloaded stay.")
                                        .arg(page.cancelling.title ?? page.cancelling.name ?? "") : ""
                textFormat: Text.PlainText
                color: Theme.textSecondary
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                FlatButton { Layout.fillWidth: true; text: qsTr("Keep it"); onClicked: confirm.close() }
                FlatButton {
                    objectName: "requestCancelConfirm"
                    Layout.fillWidth: true
                    accent: true
                    text: qsTr("Cancel request")
                    onClicked: {
                        Indexers.cancelRequest(page.cancelling.kind, page.cancelling.id)
                        confirm.close()
                    }
                }
            }
        }
    }
    onVisibleChanged: if (!visible) confirm.close() // the dialog goes with its page (AGENTS.md section 12)
}
