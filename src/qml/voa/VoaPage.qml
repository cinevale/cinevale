import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import Cinevale

// VOA's section (build feature "voa", Indexers.h): your movies and series as a poster grid, what's still wanted, and
// what's coming; a title opens its own page (VoaDetail.qml) with its files, seasons, history and indexer search.
// LibraryView loads this by name.
Item {
    id: page
    objectName: "voaPage"
    readonly property bool hasHero: false
    property real sidePadding: 48
    property real topInset: 0
    property string tab: "movie" // "movie", "tv", "wanted" or "calendar"
    readonly property string kind: tab === "tv" ? "tv" : "movie" // what Add and the folder scan are for
    property var selected: null // the title whose page is open; null shows the tabs
    property string sortBy: "title" // "title", "year" or "added"
    property string filter: "all" // "all", "monitored", "missing", "downloaded" or "waiting"
    property bool scanning: false // the folder scan's results are showing instead of the grid

    // Read once per change, never per card (AGENTS.md section 9): the grid's statuses and the Wanted list.
    property var overview: ({})
    property var wantedList: []
    property var wantedBy: ({}) // "kind/id" -> { missing, cutoff, quality }
    function refresh() {
        if (!visible) { stale = true; return } // hidden: done once it shows again
        stale = false
        // Replaced only when it changed (AGENTS.md section 12): the grid and lists keep their delegates otherwise.
        const o = Indexers.overview()
        if (JSON.stringify(o) !== JSON.stringify(overview)) overview = o
        const list = Indexers.wanted(), by = {}
        if (JSON.stringify(list) === JSON.stringify(wantedList)) return
        for (const w of list) {
            const key = w.kind + "/" + w.id
            const b = by[key] ?? (by[key] = { missing: 0, cutoff: 0, quality: "" })
            if (w.why === "missing") b.missing++
            else { b.cutoff++; b.quality = w.quality }
        }
        wantedBy = by
        wantedList = list
    }
    property bool stale: true
    Timer { id: refreshLater; interval: 0; onTriggered: page.refresh() } // a burst of changes (TMDB loads) refreshes once
    Connections {
        target: Indexers
        function onTitlesChanged() {
            refreshLater.restart()
            page.takeSelection()
            if (page.selected && !Indexers.has(page.selected.kind, String(page.selected.id))) page.selected = null // removed
        }
        function onImportsChanged() { refreshLater.restart() }
        function onMonitorChanged() { refreshLater.restart() }
    }
    property bool prepared: false
    function shownNow() {
        if (stale) refresh()
        if (!prepared) { prepared = true; Indexers.prepareCalendar() } // dates and episodes for statuses: cached 12 h
    }
    onVisibleChanged: {
        if (!visible) { addPopup.close(); return } // a dialog closes with its page (AGENTS.md section 12)
        shownNow()
    }
    Component.onCompleted: { if (visible) shownNow(); takeSelection() }

    function year(t) { return (t.release_date || t.first_air_date || "").slice(0, 4) }
    function nameOf(t) { return t.title || t.name || "" }
    function count(n, one, many) { return n === 1 ? one : many.arg(n) }
    function episodeCode(s, e) { return "S" + String(s).padStart(2, "0") + "E" + String(e).padStart(2, "0") }

    // A card's status line: { state: complete | partial | downloading | missing | waiting | unmonitored, text, color,
    // fill (0..1) }. Downloading: a grab is on its way and nothing is here yet (not "missing": it's being fetched).
    function statusOf(t) {
        const key = t.kind + "/" + t.id
        const o = overview[key] ?? { monitored: true, have: 0 }
        const w = wantedBy[key]
        if (o.monitored === false)
            return { state: "unmonitored", text: qsTr("Unmonitored"), color: Theme.textTertiary, fill: o.have > 0 ? 1 : 0 }
        if (t.kind === "movie") {
            if (o.have > 0)
                return { state: w && w.cutoff > 0 ? "partial" : "complete", text: "✓ " + (o.quality || qsTr("Unknown")),
                         color: w && w.cutoff > 0 ? Theme.olive500 : Theme.accent, fill: 1 }
            if (o.downloading) return { state: "downloading", text: qsTr("Downloading"), color: Theme.accent, fill: 0 }
            if (o.waiting) return { state: "waiting", text: qsTr("Waiting"), color: Theme.gray300, fill: 0 }
            return { state: "missing", text: qsTr("Missing"), color: Theme.textTertiary, fill: 0 }
        }
        if (o.aired === undefined || o.aired < 0) // its episodes aren't in yet
            return o.have > 0 ? { state: "partial", text: count(o.have, qsTr("1 episode"), qsTr("%1 episodes")), color: Theme.olive500, fill: 0.5 }
                              : { state: "unknown", text: "", color: Theme.textTertiary, fill: 0 }
        if (o.aired === 0) return { state: "waiting", text: qsTr("Waiting"), color: Theme.gray300, fill: 0 }
        if (o.have >= o.aired) // all here; olive while some are below the profile's cutoff
            return { state: "complete", text: qsTr("%1/%2 episodes").arg(o.have).arg(o.aired), color: w && w.cutoff > 0 ? Theme.olive500 : Theme.accent, fill: 1 }
        if (o.have > 0) return { state: "partial", text: qsTr("%1/%2 episodes").arg(o.have).arg(o.aired), color: Theme.olive500, fill: o.have / o.aired }
        if (o.downloading) return { state: "downloading", text: qsTr("Downloading"), color: Theme.accent, fill: 0 }
        return { state: "missing", text: qsTr("Missing"), color: Theme.textTertiary, fill: 0 }
    }
    readonly property var shown: {
        const k = tab, f = filter, by = sortBy
        if (k !== "movie" && k !== "tv") return []
        const list = Indexers.titles.filter((t) => {
            if (t.kind !== k) return false
            if (f === "all") return true
            const s = page.statusOf(t)
            if (f === "monitored") return s.state !== "unmonitored"
            if (f === "missing") return s.state === "missing" || (s.state === "partial" && t.kind === "tv")
            if (f === "downloaded") return (page.overview[t.kind + "/" + t.id]?.have ?? 0) > 0
            return s.state === "waiting"
        })
        if (by === "title") list.sort((a, b) => page.nameOf(a).localeCompare(page.nameOf(b)))
        else if (by === "year") list.sort((a, b) => page.year(b).localeCompare(page.year(a)))
        else list.sort((a, b) => (b.added ?? 0) - (a.added ?? 0))
        return list
    }

    // Asked from elsewhere (a request's button or row, app.openVoa): that title's page.
    function takeSelection() {
        const want = app.voaSelect
        if (!want) return
        const t = Indexers.titles.find((x) => x.kind === want.kind && String(x.id) === want.id)
        if (!t) return // not on the list (yet): left for when it is
        app.voaSelect = null
        open(t)
    }
    Connections {
        target: app
        function onVoaSelectChanged() { page.takeSelection() }
    }
    function open(t) {
        addPopup.close()
        scanning = false
        tab = t.kind
        selected = t
    }
    // Esc and Back (LibraryView.back): a title's page or a folder scan goes back to the tabs.
    function goBack() {
        if (selected !== null) { selected = null; return true }
        if (scanning) { scanning = false; return true }
        return false
    }
    function openById(kind, id) {
        const t = Indexers.titles.find((x) => x.kind === kind && String(x.id) === String(id))
        if (t) open(t)
    }

    // The tabs: header, toolbar, and one of grid, Wanted, Calendar or a folder scan.
    ColumnLayout {
        visible: page.selected === null
        anchors { fill: parent; topMargin: page.topInset + 24; leftMargin: page.sidePadding; rightMargin: page.sidePadding; bottomMargin: 24 }
        spacing: 16

        RowLayout {
            Layout.fillWidth: true
            spacing: 16
            Label { text: qsTr("VOA"); color: Theme.textPrimary; font.pixelSize: Theme.fontTitle; font.weight: Font.DemiBold }
            Repeater {
                model: [["movie", qsTr("Movies")], ["tv", qsTr("Series")], ["wanted", qsTr("Wanted")], ["calendar", qsTr("Calendar")]]
                delegate: FlatButton {
                    required property var modelData
                    objectName: "voaTab:" + modelData[0]
                    text: modelData[1]
                    accent: page.tab === modelData[0]
                    leftPadding: 16
                    rightPadding: 16
                    onClicked: { page.tab = modelData[0]; page.scanning = false }
                }
            }
            Item { Layout.fillWidth: true }
            FlatButton {
                objectName: "voaAdd"
                text: qsTr("Add")
                icon.source: "../../assets/icons/plus.svg"
                accent: true
                leftPadding: 16
                rightPadding: 16
                onClicked: addPopup.open()
            }
            FlatButton {
                objectName: "voaSearchAll"
                text: Indexers.searchAllLeft > 0 ? qsTr("Searching, %1 left").arg(Indexers.searchAllLeft) : qsTr("Search all missing")
                enabled: Indexers.configured && Indexers.searchAllLeft === 0
                leftPadding: 16
                rightPadding: 16
                onClicked: Indexers.searchAllMissing()
            }
            FlatButton {
                objectName: "voaRss"
                text: qsTr("RSS now")
                enabled: Indexers.configured
                leftPadding: 16
                rightPadding: 16
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Check the indexers' newest releases for anything wanted (done every 15 minutes anyway)")
                onClicked: Indexers.rssSync()
            }
        }

        Label {
            Layout.fillWidth: true
            visible: text !== ""
            text: !Indexers.configured ? qsTr("Connect your Prowlarr or Jackett in Settings → VOA to search its indexers.") : Indexers.problem
            color: Theme.danger
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
        }

        // Sort and filter (the grid's), and what the automation did last
        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            visible: (page.tab === "movie" || page.tab === "tv") && !page.scanning
            Label { text: qsTr("Sort"); color: Theme.textTertiary; rightPadding: 4 }
            Repeater {
                model: [["title", qsTr("Title")], ["year", qsTr("Year")], ["added", qsTr("Added")]]
                delegate: Chip {
                    required property var modelData
                    objectName: "voaSort:" + modelData[0]
                    text: modelData[1]
                    on: page.sortBy === modelData[0]
                    onClicked: page.sortBy = modelData[0]
                }
            }
            Label { text: qsTr("Show"); color: Theme.textTertiary; leftPadding: 16; rightPadding: 4 }
            Repeater {
                model: [["all", qsTr("All")], ["monitored", qsTr("Monitored")], ["missing", qsTr("Missing")],
                        ["downloaded", qsTr("Downloaded")], ["waiting", qsTr("Waiting")]]
                delegate: Chip {
                    required property var modelData
                    objectName: "voaFilter:" + modelData[0]
                    text: modelData[1]
                    on: page.filter === modelData[0]
                    onClicked: page.filter = modelData[0]
                }
            }
            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignRight
                text: Indexers.automation
                color: Theme.textTertiary
                font.pixelSize: Theme.fontSmall
                elide: Text.ElideRight
                textFormat: Text.PlainText
            }
        }

        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: page.scanning ? 3 : page.tab === "wanted" ? 1 : page.tab === "calendar" ? 2 : 0

            Item { // the poster grid
                GridView {
                    id: grid
                    anchors.fill: parent
                    visible: page.shown.length > 0
                    clip: true
                    // As many 160-220 px columns as fit, filling the width.
                    readonly property int columns: Math.max(1, Math.floor((width + 16) / 196))
                    cellWidth: Math.floor(width / columns)
                    cellHeight: (cellWidth - 16) * 1.5 + 72
                    model: page.shown
                    keyNavigationEnabled: true
                    ScrollBar.vertical: ScrollBar {}
                    delegate: Item {
                        required property var modelData
                        width: grid.cellWidth
                        height: grid.cellHeight
                        VoaTitleCard {
                            anchors { fill: parent; rightMargin: 16; bottomMargin: 16 }
                            item: parent.modelData
                            status: page.statusOf(parent.modelData)
                            onClicked: page.open(parent.modelData)
                        }
                    }
                }
                EmptyState {
                    anchors.fill: parent
                    visible: page.shown.length === 0
                    title: page.filter !== "all" ? qsTr("Nothing matches") : page.tab === "movie" ? qsTr("No movies yet") : qsTr("No series yet")
                    text: page.filter !== "all" ? qsTr("Try another filter.") : qsTr("Add one from TMDB, or import the ones already in your folder.")
                    action: page.filter !== "all" ? qsTr("Show all") : qsTr("Add")
                    onTriggered: page.filter !== "all" ? (page.filter = "all") : addPopup.open()
                }
            }
            VoaWanted { voa: page }
            VoaCalendar { voa: page; shown: page.visible && page.tab === "calendar" && !page.scanning }
            VoaScan { id: scanView; voa: page }
        }
    }

    // A title's page
    Loader {
        anchors { fill: parent; topMargin: page.topInset }
        active: page.selected !== null
        sourceComponent: VoaDetail {
            voa: page
            title: page.selected ?? ({ kind: "", id: "" }) // briefly, as the page closes
            sidePadding: page.sidePadding
            onBack: page.selected = null
        }
    }

    // Back to the grid: over the title's page, staying put as it scrolls.
    Rectangle {
        visible: page.selected !== null
        x: page.sidePadding - 4
        y: page.topInset + 12
        width: back.width + 8
        height: width
        radius: width / 2
        color: Qt.rgba(Theme.page.r, Theme.page.g, Theme.page.b, 0.7)
        IconButton {
            id: back
            objectName: "voaBack"
            anchors.centerIn: parent
            large: true
            icon.source: "../../assets/icons/arrow-left.svg"
            Accessible.name: qsTr("Back")
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Back (Esc)")
            onClicked: page.selected = null
        }
    }

    VoaAdd {
        id: addPopup
        voa: page
        onScan: { page.scanning = true; scanView.start() }
    }

    // A small toggle for sort and filter.
    component Chip: AbstractButton {
        id: chip
        property bool on: false
        hoverEnabled: true
        leftPadding: 10
        rightPadding: 10
        topPadding: 4
        bottomPadding: 4
        contentItem: Label {
            text: chip.text
            color: chip.on ? Theme.onAccent : Theme.textSecondary
            font.pixelSize: Theme.fontSmall
            font.weight: chip.on ? Font.DemiBold : Font.Normal
        }
        background: Rectangle {
            implicitHeight: 26
            radius: height / 2
            color: chip.on ? Theme.accent : chip.hovered ? Theme.controlHover : Theme.control
            border.width: chip.visualFocus ? 2 : 0
            border.color: Theme.focusRing
        }
    }
}
