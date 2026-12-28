import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Cinevale

// One of VOA's titles on its grid: a tall poster with a thin status bar along its foot, then its name, year and status.
AbstractButton {
    id: card
    required property var item // an Indexers.titles entry
    property var status: ({ text: "", color: Theme.textTertiary, fill: 0 }) // VoaPage.statusOf
    readonly property string name: item.title || item.name || ""
    readonly property string year: (item.release_date || item.first_air_date || "").slice(0, 4)

    objectName: "voaTitle:" + item.id
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    Accessible.name: name
    Keys.onReturnPressed: clicked()
    Keys.onEnterPressed: clicked()

    contentItem: ColumnLayout {
        spacing: 0
        Item { // the poster, 2:3
            Layout.fillWidth: true
            Layout.preferredHeight: width * 1.5
            scale: card.hovered || card.visualFocus ? 1.03 : 1
            Behavior on scale { NumberAnimation { duration: Theme.duration; easing.type: Theme.easing } }
            Rectangle { // the placeholder, until (or without) a poster
                anchors.fill: parent
                radius: Theme.radiusTile
                color: Theme.surface
                Label {
                    anchors { fill: parent; margins: 12 }
                    visible: poster.status !== Image.Ready
                    text: card.name
                    color: Theme.textTertiary
                    font.weight: Font.DemiBold
                    wrapMode: Text.Wrap
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    textFormat: Text.PlainText
                }
            }
            RoundImage {
                id: poster
                anchors.fill: parent
                source: card.item.poster_path ? "image://art/title/w342" + card.item.poster_path : ""
            }
            Rectangle { // the status bar: how much of it is here
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: 6 }
                height: 4
                radius: 2
                color: Qt.rgba(0, 0, 0, 0.6)
                Rectangle {
                    width: parent.width * Math.max(0, Math.min(1, card.status.fill))
                    height: parent.height
                    radius: 2
                    color: card.status.color
                }
            }
            Rectangle { // hover and keyboard focus ring
                anchors.fill: parent
                radius: Theme.radiusTile
                color: "transparent"
                border.width: 2
                border.color: Theme.focusRing
                opacity: card.hovered || card.visualFocus ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: Theme.duration } }
            }
        }
        Label {
            Layout.fillWidth: true
            Layout.topMargin: 8
            text: card.name
            color: Theme.textPrimary
            font.weight: Font.DemiBold
            elide: Text.ElideRight
            textFormat: Text.PlainText
        }
        Label {
            Layout.fillWidth: true
            text: [card.year, card.status.text].filter((s) => s !== "").join("  ·  ")
            color: card.status.color
            font.pixelSize: Theme.fontSmall
            elide: Text.ElideRight
            textFormat: Text.PlainText
        }
    }
}
