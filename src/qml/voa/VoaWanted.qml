import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import OpenRave

// Wanted: what monitored titles still miss, then what's below its profile's cutoff (VoaPage.wantedList, Indexers.wanted).
Item {
    id: wanted
    objectName: "voaWanted"
    required property Item voa
    // Missing first, then cutoff unmet; a header row before each group.
    readonly property var rows: {
        const list = voa.wantedList, out = []
        for (const why of ["missing", "cutoff"]) {
            const group = list.filter((w) => w.why === why)
            if (group.length === 0) continue
            out.push({ header: why, n: group.length })
            for (const w of group) out.push(w)
        }
        return out
    }

    ColumnLayout {
        anchors.fill: parent
        visible: wanted.rows.length > 0
        spacing: 8
        RowLayout {
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                text: wanted.voa.count(wanted.voa.wantedList.length, qsTr("1 item wanted"), qsTr("%1 items wanted"))
                color: Theme.textTertiary
            }
            FlatButton {
                objectName: "voaWantedSearchAll"
                text: Indexers.searchAllLeft > 0 ? qsTr("Searching, %1 left").arg(Indexers.searchAllLeft) : qsTr("Search all")
                accent: true
                enabled: Indexers.configured && Indexers.searchAllLeft === 0
                onClicked: Indexers.searchAllMissing()
            }
        }
        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 4
            model: wanted.rows
            ScrollBar.vertical: ScrollBar {}
            delegate: Loader {
                id: cell
                required property var modelData
                required property int index
                width: list.width
                sourceComponent: cell.modelData.header ? header : row
                Component {
                    id: header
                    Label {
                        topPadding: cell.index > 0 ? 16 : 4
                        bottomPadding: 4
                        text: (cell.modelData.header === "missing" ? qsTr("Missing") : qsTr("Cutoff unmet")) + "  ·  " + cell.modelData.n
                        color: Theme.textSecondary
                        font.weight: Font.DemiBold
                    }
                }
                Component {
                    id: row
                    ItemDelegate {
                        id: item
                        objectName: "voaWantedRow:" + cell.modelData.kind + ":" + cell.modelData.id + ":" + cell.modelData.season + ":" + cell.modelData.episode
                        hoverEnabled: true
                        onClicked: wanted.voa.openById(cell.modelData.kind, cell.modelData.id)
                        background: Rectangle { radius: Theme.radiusTile; color: item.hovered ? Theme.controlHover : Theme.surface }
                        contentItem: RowLayout {
                            spacing: 12
                            Label {
                                Layout.fillWidth: true
                                text: cell.modelData.title + (cell.modelData.year ? " (" + cell.modelData.year + ")" : "")
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: Theme.textPrimary
                            }
                            Label {
                                visible: cell.modelData.kind === "tv"
                                text: wanted.voa.episodeCode(cell.modelData.season, cell.modelData.episode)
                                color: Theme.textSecondary
                            }
                            Label {
                                visible: cell.modelData.why === "cutoff"
                                text: qsTr("has %1").arg(cell.modelData.quality)
                                color: Theme.olive500
                                font.pixelSize: Theme.fontSmall
                                textFormat: Text.PlainText
                            }
                            FlatButton {
                                objectName: "voaWantedSearch:" + cell.modelData.kind + ":" + cell.modelData.id
                                text: qsTr("Search")
                                leftPadding: 14
                                rightPadding: 14
                                enabled: Indexers.configured
                                onClicked: Indexers.searchMissing(cell.modelData.kind, cell.modelData.id)
                            }
                        }
                    }
                }
            }
        }
    }
    EmptyState {
        anchors.fill: parent
        visible: wanted.rows.length === 0
        title: qsTr("Nothing missing")
        text: qsTr("Every monitored title has what it wants. New episodes and releases show up here when they're due.")
    }
}
