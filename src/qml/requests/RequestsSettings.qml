import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import OpenRave

// Settings → VOA, for requests (build feature "requests"): the quality profile a request gets, for movies and for
// series. Changed for one title later on its VOA page. SettingsPage loads this by name.
ColumnLayout {
    id: panel
    spacing: 12
    property string problem: "" // why the last choice couldn't be saved
    property int revision: 0 // bumped after a save, so the buttons read the profile again

    Label {
        Layout.topMargin: 12
        text: qsTr("Requests")
        color: Theme.textPrimary
        font.weight: Font.DemiBold
    }
    Label {
        Layout.fillWidth: true
        text: qsTr("The quality profile a movie or series gets when you request it from its page.")
        color: Theme.textSecondary
        wrapMode: Text.Wrap
    }
    Repeater {
        model: [["movie", qsTr("Movies")], ["tv", qsTr("Series")]]
        delegate: Flow {
            id: row
            required property var modelData
            readonly property string chosen: panel.revision >= 0 ? Indexers.requestProfile(modelData[0]) : ""
            Layout.fillWidth: true
            spacing: 6
            Label { text: row.modelData[1]; width: 72; height: 32; color: Theme.textTertiary; verticalAlignment: Text.AlignVCenter }
            Repeater {
                model: Indexers.profiles
                delegate: FlatButton {
                    required property var modelData
                    objectName: "requestProfile:" + row.modelData[0] + ":" + modelData.name
                    text: modelData.name
                    accent: row.chosen === modelData.name
                    leftPadding: 12
                    rightPadding: 12
                    onClicked: {
                        panel.problem = Indexers.setRequestProfile(row.modelData[0], modelData.name)
                        panel.revision++
                    }
                }
            }
        }
    }
    Label {
        Layout.fillWidth: true
        visible: panel.problem !== ""
        text: panel.problem
        color: Theme.danger
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
    }
}
