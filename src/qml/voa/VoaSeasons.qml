import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Cinevale

// A series' seasons, newest first (Indexers.seasonsOf): each monitored or not, how many of its aired episodes are
// here, a search for its pack, and, opened, its episodes with their status, switch and search.
ColumnLayout {
    id: seasons
    required property Item detail
    property var expanded: ({}) // season -> opened; kept here since the rows are made anew on every change
    spacing: 6

    function statusText(e) {
        return e.status === "downloaded" ? "✓ " + (e.quality || qsTr("Unknown")) : e.status === "downloading" ? qsTr("Downloading")
             : e.status === "missing" ? qsTr("Missing") : qsTr("Not aired")
    }

    Label {
        visible: seasons.detail.seasons.length === 0
        text: qsTr("Loading its seasons from TMDB…")
        color: Theme.textTertiary
    }
    Repeater {
        model: seasons.detail.seasons
        delegate: ColumnLayout {
            id: seasonItem
            required property var modelData
            readonly property int number: modelData.season
            readonly property bool open: seasons.expanded[number] === true
            Layout.fillWidth: true
            spacing: 2

            ItemDelegate {
                id: seasonRow
                objectName: "voaSeasonRow:" + seasonItem.number
                Layout.fillWidth: true
                hoverEnabled: true
                Accessible.name: seasonItem.number === 0 ? qsTr("Specials") : qsTr("Season %1").arg(seasonItem.number)
                onClicked: {
                    const copy = Object.assign({}, seasons.expanded)
                    copy[seasonItem.number] = !seasonItem.open
                    seasons.expanded = copy
                }
                background: Rectangle { radius: Theme.radiusTile; color: seasonRow.hovered ? Theme.controlHover : Theme.surface }
                contentItem: RowLayout {
                    spacing: 14
                    Label {
                        text: seasonItem.open ? "▾" : "▸"
                        color: Theme.textTertiary
                    }
                    Label {
                        Layout.preferredWidth: 110
                        text: seasonRow.Accessible.name
                        color: Theme.textPrimary
                        font.weight: Font.DemiBold
                    }
                    SettingSwitch {
                        objectName: "voaSeasonMonitor:" + seasonItem.number
                        checked: seasonItem.modelData.monitored !== "off"
                        Accessible.name: qsTr("Monitored")
                        ToolTip.visible: hovered
                        ToolTip.text: seasonItem.modelData.monitored === "partly" ? qsTr("Some of its episodes are monitored") : qsTr("Monitored")
                        onToggled: Indexers.setSeasonMonitored(seasons.detail.tid, seasonItem.number, checked)
                    }
                    Label {
                        Layout.preferredWidth: 50
                        text: seasonItem.modelData.monitored === "partly" ? qsTr("Partly") : ""
                        color: Theme.olive500
                        font.pixelSize: Theme.fontSmall
                    }
                    Label {
                        Layout.preferredWidth: 60
                        horizontalAlignment: Text.AlignRight
                        text: seasonItem.modelData.have + "/" + seasonItem.modelData.aired
                        color: Theme.textSecondary
                    }
                    Rectangle { // have of aired
                        Layout.fillWidth: true
                        Layout.maximumWidth: 260
                        implicitHeight: 6
                        radius: 3
                        color: Theme.control
                        Rectangle {
                            readonly property real part: seasonItem.modelData.aired > 0 ? Math.min(1, seasonItem.modelData.have / seasonItem.modelData.aired) : 0
                            width: parent.width * part
                            height: parent.height
                            radius: 3
                            color: part >= 1 ? Theme.accent : Theme.olive500
                        }
                    }
                    Item { Layout.fillWidth: true }
                    FlatButton {
                        objectName: "voaSeasonSearch:" + seasonItem.number
                        text: qsTr("Search season")
                        leftPadding: 14
                        rightPadding: 14
                        enabled: Indexers.configured && seasonItem.modelData.aired > 0
                        onClicked: seasons.detail.searchEpisode(seasonItem.number, -1)
                    }
                }
            }
            Repeater { // its episodes, once opened
                model: seasonItem.open ? seasonItem.modelData.episodes : []
                delegate: Rectangle {
                    id: episodeRow
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.leftMargin: 28
                    implicitHeight: 44
                    radius: Theme.radiusButton
                    color: "transparent"
                    border.width: 1
                    border.color: Theme.control
                    RowLayout {
                        anchors { fill: parent; leftMargin: 14; rightMargin: 8 }
                        spacing: 14
                        Label {
                            Layout.preferredWidth: 36
                            text: String(episodeRow.modelData.episode)
                            color: Theme.textSecondary
                        }
                        Label {
                            Layout.fillWidth: true
                            text: episodeRow.modelData.name || qsTr("Episode %1").arg(episodeRow.modelData.episode)
                            color: Theme.textPrimary
                            elide: Text.ElideRight
                            textFormat: Text.PlainText
                        }
                        Label {
                            Layout.preferredWidth: 110
                            text: episodeRow.modelData.aired ? new Date(episodeRow.modelData.aired + "T00:00:00").toLocaleDateString(Qt.locale(), Locale.ShortFormat) : qsTr("No date")
                            color: Theme.textTertiary
                            font.pixelSize: Theme.fontSmall
                        }
                        Label {
                            Layout.preferredWidth: 130
                            text: seasons.statusText(episodeRow.modelData)
                            color: episodeRow.modelData.status === "downloaded" ? Theme.accent : episodeRow.modelData.status === "downloading" ? Theme.olive500
                                 : episodeRow.modelData.status === "missing" && episodeRow.modelData.monitored ? Theme.danger : Theme.textTertiary
                            font.pixelSize: Theme.fontSmall
                            elide: Text.ElideRight
                        }
                        SettingSwitch {
                            objectName: "voaEpisodeMonitor:" + seasonItem.number + ":" + episodeRow.modelData.episode
                            checked: episodeRow.modelData.monitored
                            Accessible.name: qsTr("Monitored")
                            onToggled: Indexers.setEpisodeMonitored(seasons.detail.tid, seasonItem.number, episodeRow.modelData.episode, checked)
                        }
                        IconButton {
                            objectName: "voaEpisodeSearch:" + seasonItem.number + ":" + episodeRow.modelData.episode
                            opacity: episodeRow.modelData.status !== "unaired" ? 1 : 0
                            enabled: Indexers.configured && episodeRow.modelData.status !== "unaired"
                            icon.source: "../../assets/icons/magnifying-glass.svg"
                            Accessible.name: qsTr("Search for this episode")
                            ToolTip.visible: hovered
                            ToolTip.text: Accessible.name
                            onClicked: seasons.detail.searchEpisode(seasonItem.number, episodeRow.modelData.episode)
                        }
                    }
                }
            }
        }
    }
}
