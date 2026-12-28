import QtQuick
import Qt.labs.platform as Platform
import Cinevale

// The tray (menu bar) icon (build feature "tray"): Cinevale runs on with the window closed, and this is where it's
// controlled from then. What runs in the background (downloads, VOA and Usenet, a TV, a room) shows a status line and
// its action; the shortcuts open the window on a page; Quit ends the app. Main.qml loads this by name.
Item {
    id: tray
    objectName: "tray" // DevHooks: tray, tray=<item>
    required property var app // Main.qml's window
    property bool notify: true // Settings → Tray

    readonly property var torrents: Features.downloads ? Downloads.items : []
    readonly property var downloading: torrents.filter((t) => ["downloading", "metadata", "queued", "checking"].includes(t.state))
    readonly property var seeding: torrents.filter((t) => t.state === "seeding")
    readonly property var paused: torrents.filter((t) => t.state === "paused")
    readonly property var imports: Features.voa ? Indexers.imports : []
    readonly property var room: app.p2p && app.p2p.state === "inRoom" ? app.p2p : null
    readonly property bool casting: Features.cast && CastSession.casting

    function size(bytes) {
        return bytes >= 1e9 ? (bytes / 1e9).toFixed(1) + " GB" : bytes >= 1e6 ? (bytes / 1e6).toFixed(1) + " MB" : Math.round(bytes / 1e3) + " KB"
    }
    readonly property string downloadsLine: {
        if (Features.downloads && Downloads.problem !== "") return qsTr("Downloads: %1").arg(Downloads.problem)
        const parts = []
        if (downloading.length) parts.push(qsTr("%n downloading", "", downloading.length) + " · "
                                           + size(downloading.reduce((sum, t) => sum + t.down, 0)) + "/s")
        if (seeding.length) parts.push(qsTr("%n seeding", "", seeding.length))
        if (paused.length) parts.push(qsTr("%n paused", "", paused.length))
        return parts.length ? parts.join(" · ") : qsTr("No downloads")
    }
    readonly property string usenetLine: {
        if (!Features.usenet) return ""
        if (Indexers.usenetProblem !== "") return qsTr("Usenet: %1").arg(Indexers.usenetProblem)
        const n = imports.filter((g) => g.protocol === "usenet" && g.state === "downloading").length
        return n ? qsTr("Usenet: %n downloading", "", n) : ""
    }
    readonly property string voaLine: {
        if (!Features.voa) return ""
        if (!Indexers.configured) return qsTr("VOA: connect Prowlarr or Jackett in Settings")
        if (Indexers.problem !== "") return qsTr("VOA: %1").arg(Indexers.problem)
        const importing = imports.filter((g) => g.state === "importing").length
        return qsTr("VOA: %1").arg(importing ? qsTr("importing %1").arg(importing) : Indexers.automation || qsTr("waiting for the first check"))
    }

    function open(section) {
        app.showAgain()
        app.openSection(section)
    }
    function pauseAll() { for (const t of downloading.concat(seeding)) Downloads.pause(t.id) }
    function resumeAll() { for (const t of paused) Downloads.resume(t.id) }

    // For DevHooks: the menu as it is now, and pressing one of its items by its text.
    function entries() {
        return menu.items.filter((i) => i.visible).map((i) => i.separator ? "-" : (i.enabled ? "" : "(") + i.text + (i.enabled ? "" : ")"))
    }
    function trigger(text) {
        const item = menu.items.find((i) => i.visible && i.enabled && !i.separator && i.text === text)
        if (item) item.triggered()
        return item !== undefined
    }

    // Notifications: the first close, a finished download, a title VOA imported.
    property var lastStates: ({})
    property var lastImports: ({})
    property bool hintShown: false
    signal hintSeen() // Main.qml keeps it in config.ini, so it's shown once
    Connections {
        target: tray.app
        function onBackgrounded() {
            if (!tray.hintShown) {
                tray.hintShown = true
                tray.hintSeen()
                icon.showMessage(qsTr("Cinevale is still running"),
                                 qsTr("Downloads and the rest go on. Quit from this icon to stop them."))
            }
        }
    }
    onTorrentsChanged: {
        const states = {}
        for (const t of torrents) {
            states[t.id] = t.state
            const before = lastStates[t.id]
            if (notify && before !== undefined && ["downloading", "metadata", "checking"].includes(before) && (t.state === "seeding" || t.state === "done"))
                icon.showMessage(qsTr("Downloaded"), t.name)
        }
        lastStates = states
    }
    onImportsChanged: {
        const seen = {}
        for (const g of imports) {
            const key = g.release + "|" + g.season + "|" + g.episode
            seen[key] = g.state
            if (notify && lastImports[key] !== undefined && lastImports[key] !== "imported" && g.state === "imported")
                icon.showMessage(qsTr("Added to your library"), g.title + (g.kind === "tv" && g.season > 0
                    ? (g.episode > 0 ? " S%1E%2".arg(String(g.season).padStart(2, "0")).arg(String(g.episode).padStart(2, "0"))
                                     : " " + qsTr("season %1").arg(g.season)) : ""))
        }
        lastImports = seen
    }

    Platform.SystemTrayIcon {
        id: icon
        visible: true
        icon.source: Qt.resolvedUrl("../../assets/images/logo.svg")
        icon.mask: true // macOS draws it in the menu bar's own colour
        tooltip: "Cinevale"
        // Windows and Linux: a click shows the window (macOS opens the menu on a click).
        onActivated: (reason) => { if (reason === Platform.SystemTrayIcon.Trigger && Qt.platform.os !== "osx") tray.app.showAgain() }

        menu: Platform.Menu {
            id: menu
            Platform.MenuItem {
                // visibility, not visible: after a start in the tray (main.cpp) visible's first change went unseen
                readonly property bool shown: tray.app.visibility !== Window.Hidden
                text: shown ? qsTr("Hide Cinevale") : qsTr("Open Cinevale")
                onTriggered: shown ? tray.app.close() : tray.app.showAgain()
            }
            Platform.MenuSeparator {}

            Platform.MenuItem { visible: Features.downloads; enabled: false; text: tray.downloadsLine }
            Platform.MenuItem {
                visible: Features.downloads && (tray.downloading.length + tray.seeding.length > 0 || tray.paused.length > 0)
                text: tray.downloading.length + tray.seeding.length > 0 ? qsTr("Pause all downloads") : qsTr("Resume all downloads")
                onTriggered: tray.downloading.length + tray.seeding.length > 0 ? tray.pauseAll() : tray.resumeAll()
            }
            Platform.MenuItem { visible: tray.usenetLine !== ""; enabled: false; text: tray.usenetLine }
            Platform.MenuItem { visible: Features.voa; enabled: false; text: tray.voaLine }
            Platform.MenuItem {
                visible: tray.casting
                enabled: false
                text: tray.casting ? qsTr("Playing on %1").arg(CastSession.deviceName) : ""
            }
            Platform.MenuItem { visible: tray.casting; text: qsTr("Stop playing on the TV"); onTriggered: CastSession.stop() }
            Platform.MenuItem {
                visible: tray.room !== null
                enabled: false
                text: tray.room ? qsTr("In a room · %n here", "", tray.room.peers.length + 1) : "" // peers: the others
            }
            Platform.MenuItem { visible: tray.room !== null; text: qsTr("Leave the room"); onTriggered: tray.app.p2p.leave() }
            Platform.MenuSeparator { visible: Features.downloads || Features.voa || tray.casting || tray.room !== null }

            Platform.MenuItem { visible: Features.downloads; text: qsTr("Downloads"); onTriggered: tray.open("downloads") }
            Platform.MenuItem { visible: Features.requests; text: qsTr("Requests"); onTriggered: tray.open("requests") }
            Platform.MenuItem { visible: Features.voa; text: qsTr("VOA"); onTriggered: tray.open("voa") }
            Platform.MenuItem { text: qsTr("Settings…"); onTriggered: { tray.app.showAgain(); tray.app.openSettings("tray") } }
            Platform.MenuSeparator {}
            Platform.MenuItem { text: qsTr("Quit Cinevale"); onTriggered: Qt.quit() }
        }
    }
}
