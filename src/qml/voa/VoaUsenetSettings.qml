import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import OpenRave

// Settings → VOA → Usenet client (build feature "usenet", VoaUsenet.cpp): the user's SABnzbd or NZBGet on this
// computer. VoaSettings loads this by name.
ColumnLayout {
    id: usenetPanel
    spacing: 8
    property string message: ""

    Label { text: qsTr("Usenet client"); color: Theme.textSecondary; Layout.topMargin: 16 }
    Label {
        Layout.fillWidth: true
        text: qsTr("Usenet releases go to your own SABnzbd or NZBGet on this computer, and VOA imports what they finish.")
        color: Theme.textTertiary; font.pixelSize: Theme.fontSmall; wrapMode: Text.Wrap
    }
    RowLayout {
        id: usenet
        spacing: 8
        property string client: Indexers.usenetClient
        Repeater {
            model: [["", qsTr("None")], ["sabnzbd", "SABnzbd"], ["nzbget", "NZBGet"]]
            delegate: FlatButton {
                required property var modelData
                objectName: "usenetClient:" + modelData[0]
                text: modelData[1]
                accent: usenet.client === modelData[0]
                onClicked: {
                    usenet.client = modelData[0]
                    if (modelData[0] === "") usenetPanel.message = Indexers.setupUsenet("", "", "", "")
                }
            }
        }
    }
    ColumnLayout {
        visible: usenet.client !== ""
        Layout.fillWidth: true
        spacing: 8
        UnderlineField {
            id: usenetUrl
            Layout.fillWidth: true
            text: Indexers.usenetUrl
            placeholderText: usenet.client === "nzbget" ? "http://localhost:6789" : "http://localhost:8080"
        }
        UnderlineField {
            id: usenetUser
            visible: usenet.client === "nzbget"
            Layout.fillWidth: true
            text: Indexers.usenetUser
            placeholderText: qsTr("User name")
        }
        UnderlineField {
            id: usenetSecret
            Layout.fillWidth: true
            echoMode: TextInput.Password
            inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
            placeholderText: Indexers.usenetClient === usenet.client && Indexers.usenetClient !== "" ? "••••••••••••••••"
                           : usenet.client === "nzbget" ? qsTr("Password") : qsTr("API key, from SABnzbd's Config → General")
            onAccepted: usenetSave.clicked()
        }
        RowLayout {
            spacing: 12
            FlatButton {
                id: usenetSave
                text: qsTr("Connect")
                accent: true
                onClicked: {
                    usenetPanel.message = Indexers.setupUsenet(usenet.client, usenetUrl.text, usenetUser.text, usenetSecret.text)
                    usenetSecret.text = ""
                }
            }
            Label {
                Layout.fillWidth: true
                text: usenetPanel.message !== "" ? usenetPanel.message : Indexers.usenetClient === "" ? ""
                    : Indexers.usenetProblem !== "" ? Indexers.usenetProblem : qsTr("Usenet releases go to %1.").arg(Indexers.usenetClient === "nzbget" ? "NZBGet" : "SABnzbd")
                color: usenetPanel.message !== "" || Indexers.usenetProblem !== "" ? Theme.danger : Theme.textTertiary
                font.pixelSize: Theme.fontSmall
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
            }
        }
    }
}
