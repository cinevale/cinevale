import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import OpenRave

// The round Request button (build feature "requests", with "voa"), on title pages, the Discover hero and poster cards.
// Not requested yet: a press requests it, a series after asking which episodes. Requested: it shows where the request
// is (looking for it, downloading with its progress, waiting for its release, available) and a press opens it in VOA.
IconButton {
    id: button
    property string kind: "movie" // "movie" or "tv"
    property string tmdbId: ""
    property var details: null // the TMDB map on show: its title, dates and pictures are kept with the request
    readonly property string name: details ? (details.title ?? details.name ?? "") : ""
    readonly property var status: Indexers.requests.length >= 0 ? Indexers.requestStatus(kind, tmdbId) : ({})
    readonly property string phase: status.state ?? "" // "" not requested, requested, downloading, waiting, available
    readonly property int percent: Math.floor((status.progress ?? 0) * 100)

    objectName: "requestButton" // DevHooks: click=requestButton
    visible: kind === "movie" || kind === "tv"
    icon.source: phase === "" ? "../../assets/icons/plus.svg" // Phosphor "plus", "magnifying-glass", "clock", "check"
               : phase === "requested" ? "../../assets/icons/magnifying-glass.svg"
               : phase === "waiting" ? "../../assets/icons/clock.svg"
               : phase === "available" ? "../../assets/icons/check.svg" : ""
    icon.color: phase === "available" ? Theme.accent : Theme.textPrimary
    Accessible.name: phase === "" ? qsTr("Request")
                   : phase === "requested" ? qsTr("Requested: looking for it")
                   : phase === "downloading" ? qsTr("Downloading, %1%").arg(percent)
                   : phase === "waiting" ? (kind === "tv" ? qsTr("Requested: waiting for new episodes") : qsTr("Requested: waiting for its release"))
                   : qsTr("Available")
    ToolTip.visible: hovered
    ToolTip.text: phase === "" && !Indexers.configured ? qsTr("Request (connect Prowlarr or Jackett in Settings → VOA to find it)")
                : phase === "" ? Accessible.name : Accessible.name + " · " + qsTr("open in VOA")
    ToolTip.delay: 500

    Label { // downloading: how far, in the icon's place
        visible: button.phase === "downloading"
        anchors.centerIn: parent
        width: parent.width
        horizontalAlignment: Text.AlignHCenter
        text: button.percent + "%"
        color: Theme.textPrimary
        font.pixelSize: 11
        font.weight: Font.DemiBold
    }

    onClicked: {
        if (phase !== "") app.openVoa(kind, tmdbId)
        else if (kind === "tv") picker.open()
        else Indexers.request(kind, tmdbId, details ?? {})
    }

    ThemedDialog { // a series: which of its episodes
        id: picker
        objectName: "requestPicker"
        width: 420
        title: qsTr("Request %1").arg(button.name)
        ColumnLayout {
            anchors.fill: parent
            spacing: 10
            Label {
                Layout.fillWidth: true
                text: qsTr("Which episodes should be found and downloaded?")
                color: Theme.textSecondary
                wrapMode: Text.Wrap
            }
            Repeater {
                model: [["all", qsTr("All seasons"), qsTr("Every episode, aired and to come")],
                        ["latest", qsTr("Latest season on"), qsTr("Its latest season and every season after it")],
                        ["future", qsTr("Future episodes"), qsTr("Only episodes that air from today on")]]
                delegate: FlatButton {
                    required property var modelData
                    objectName: "requestEpisodes:" + modelData[0] // DevHooks: click=requestEpisodes:latest
                    Layout.fillWidth: true
                    text: modelData[1]
                    accent: modelData[0] === "all"
                    ToolTip.visible: hovered
                    ToolTip.text: modelData[2]
                    onClicked: {
                        Indexers.request(button.kind, button.tmdbId, button.details ?? {}, modelData[0])
                        picker.close()
                    }
                }
            }
            FlatButton { Layout.fillWidth: true; text: qsTr("Cancel"); onClicked: picker.close() }
        }
    }
}
