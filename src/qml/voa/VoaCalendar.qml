import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import OpenRave

// Calendar: what airs or comes out in the next 30 days (Indexers.calendar), by day.
Item {
    id: cal
    objectName: "voaCalendar"
    required property Item voa
    property bool shown: false // the tab is showing: read again while it is
    property var days: [] // a header row before each day's titles
    function load() {
        const out = []
        let last = ""
        const today = new Date(), tomorrow = new Date()
        tomorrow.setDate(today.getDate() + 1)
        const iso = (d) => d.getFullYear() + "-" + String(d.getMonth() + 1).padStart(2, "0") + "-" + String(d.getDate()).padStart(2, "0")
        for (const c of Indexers.calendar(30)) {
            if (c.date !== last) {
                last = c.date
                out.push({ header: c.date === iso(today) ? qsTr("Today") : c.date === iso(tomorrow) ? qsTr("Tomorrow")
                                   : new Date(c.date + "T00:00:00").toLocaleDateString(Qt.locale(), "dddd d MMMM") })
            }
            out.push(c)
        }
        if (JSON.stringify(out) !== JSON.stringify(days)) days = out // kept as is when nothing changed
    }
    onShownChanged: if (shown) { Indexers.prepareCalendar(); load() }
    Connections {
        target: cal.shown ? Indexers : null
        function onMonitorChanged() { reload.restart() } // a title's dates came in
        function onTitlesChanged() { reload.restart() }
    }
    Timer { id: reload; interval: 0; onTriggered: cal.load() }

    ListView {
        id: list
        anchors.fill: parent
        visible: cal.days.length > 0
        clip: true
        spacing: 4
        model: cal.days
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
                    text: cell.modelData.header
                    color: Theme.textSecondary
                    font.weight: Font.DemiBold
                    textFormat: Text.PlainText
                }
            }
            Component {
                id: row
                ItemDelegate {
                    id: item
                    objectName: "voaCalendarRow:" + cell.modelData.kind + ":" + cell.modelData.id
                    hoverEnabled: true
                    onClicked: cal.voa.openById(cell.modelData.kind, cell.modelData.id)
                    background: Rectangle { radius: Theme.radiusTile; color: item.hovered ? Theme.controlHover : Theme.surface }
                    contentItem: RowLayout {
                        spacing: 12
                        Label {
                            Layout.preferredWidth: Math.min(implicitWidth, item.width * 0.45)
                            text: cell.modelData.title
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            color: Theme.textPrimary
                            font.weight: Font.DemiBold
                        }
                        Label {
                            Layout.fillWidth: true
                            text: cell.modelData.kind === "tv"
                                  ? cal.voa.episodeCode(cell.modelData.season, cell.modelData.episode) + (cell.modelData.name ? "  ·  " + cell.modelData.name : "")
                                  : cell.modelData.release === "cinemas" ? qsTr("In cinemas") : qsTr("Out at home")
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            color: Theme.textTertiary
                        }
                    }
                }
            }
        }
    }
    EmptyState {
        anchors.fill: parent
        visible: cal.days.length === 0
        title: qsTr("Nothing coming up")
        text: qsTr("Nothing on VOA airs or comes out in the next 30 days.")
    }
}
