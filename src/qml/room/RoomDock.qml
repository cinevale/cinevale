import QtQuick
import Cinevale

// Rooms (build feature "rooms"): the P2P bridge, the room's chat and its panel in the window's dock. Main.qml loads
// this only in builds with rooms, so the others have none of it.
Item {
    id: dock
    property string username: ""
    property bool open: false // the dock is showing: notes go to the panel, not to a toast
    property real sidePadding: 24 // gap after the drag handle (RoomPanel)
    readonly property alias bridge: p2p
    signal notice(string message, bool isError) // for the window's toast, while the panel is closed
    function focusInput() { panel.focusInput() }

    P2PBridge {
        id: p2p
        username: dock.username
        // Requests wait in the room panel (p2p.requests); with the panel closed, a short note says so.
        onJoinRequest: (id, label) => { if (!dock.open) dock.notice(qsTr("%1 wants to join. Open the room to answer.").arg(label), false) }
        // kind: "me" (right bubble), "peer" (left bubble) or "system" (dim centered notice)
        onChatReceived: (from, text) => chatModel.append({ kind: "peer", who: from, body: text })
        // A title a member shared: its card (RoomPanel), the offer kept as JSON in the body
        onShareReceived: (from, offer) => chatModel.append({ kind: "share", who: from, body: JSON.stringify(offer) })
        onShareSent: (offer) => chatModel.append({ kind: "system", who: "", body: qsTr("You shared %1").arg(offer.title || offer.name) })
        onPeerJoined: (label) => chatModel.append({ kind: "system", who: "", body: qsTr("%1 connected").arg(label) })
        onPeerLeft: (label) => chatModel.append({ kind: "system", who: "", body: qsTr("%1 disconnected").arg(label) })
        // Errors show in the room panel. With it closed, a toast: the panel never opens by itself, since another
        // member can cause an error, and opening it would move the keys someone is typing into the chat.
        onErrorOccurred: (message) => {
            panel.error = message
            if (!dock.open) dock.notice(message, true)
        }
        onStateChanged: if (state === "idle") chatModel.clear() // left the room
    }

    Connections { // an offer taken without VOA: its file linked once downloaded (Sharing.h), said in the room
        target: Features.available && Features.downloads ? Sharing : null
        function onLinked(title, error) {
            chatModel.append({ kind: "system", who: "", body: error === "" ? qsTr("%1 is in your collection now").arg(title) : error })
        }
    }

    ListModel {
        id: chatModel
        readonly property int limit: 500 // oldest lines go, so a long or flooded room can't grow without end
        onCountChanged: if (count > limit) Qt.callLater(() => { if (count > limit) remove(0, count - limit) })
    }

    RoomPanel {
        id: panel
        anchors.fill: parent
        bridge: p2p
        messages: chatModel
        sidePadding: dock.sidePadding
    }
}
