import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import OpenRave

// A scan of the library folder: each folder matched to TMDB's first answer, sure when the title and year agree; sure
// matches can be added together. Files stay where they are (Indexers.linkExisting).
ColumnLayout {
    id: scan
    required property Item voa
    property string kind: "movie" // what was scanned
    property var scanned: [] // [{ entry, match, sure, added }]
    property bool looked: false // the scan is in: "nothing found" rather than "still looking"
    spacing: 8

    function start() {
        kind = voa.kind
        looked = false
        scanned = []
        Indexers.scanLater(kind) // the folder is walked off the GUI thread: answered in onScanned below
    }
    Connections {
        target: Indexers
        function onScanned(k, entries) {
            if (!scan.voa.scanning || k !== scan.kind)
                return // closed, or another scan meanwhile
            scan.match(k, entries)
        }
    }
    function match(k, entries) {
        const rows = []
        if (entries.length === 0) { looked = true; return }
        let left = entries.length
        entries.forEach((entry, i) => {
            const query = k === "movie" ? { query: entry.title, year: entry.year || undefined } : { query: entry.title, first_air_date_year: entry.year || undefined }
            TmdbClient.get(k === "movie" ? "search/movie" : "search/tv", query, 24, (data) => {
                const m = data?.results?.[0] ?? null
                const year = m ? Number(scan.voa.year(m)) : 0
                rows[i] = { entry: entry, match: m, added: false,
                            sure: !!m && Indexers.sameTitle(scan.voa.nameOf(m), entry.title) && (!entry.year || Math.abs(year - entry.year) <= 1) }
                if (--left === 0 && scan.kind === k) { scan.scanned = rows; scan.looked = true }
            })
        })
    }
    function add(i) {
        const r = scanned[i]
        Indexers.linkExisting(kind, String(r.match.id), r.match, r.entry.files)
        const copy = scanned.slice()
        copy[i] = Object.assign({}, r, { added: true })
        scanned = copy
    }

    RowLayout {
        Layout.fillWidth: true
        Label {
            Layout.fillWidth: true
            text: scan.scanned.length > 0 ? qsTr("Found %1 in your folder").arg(scan.scanned.length)
                  : scan.looked ? qsTr("Nothing in your folder VOA could read as a title.") : qsTr("Looking…")
            color: Theme.textPrimary
            font.pixelSize: Theme.fontTitle
            font.weight: Font.DemiBold
            wrapMode: Text.Wrap
        }
        FlatButton {
            objectName: "voaAddSure"
            text: qsTr("Add the %1 sure matches").arg(scan.scanned.filter((r) => r.sure && !r.added).length)
            accent: true
            visible: scan.scanned.some((r) => r.sure && !r.added)
            onClicked: scan.scanned.forEach((r, i) => { if (r.sure && !r.added) scan.add(i) })
        }
        FlatButton { objectName: "voaScanClose"; text: qsTr("Close"); onClicked: scan.voa.scanning = false }
    }
    Label {
        Layout.fillWidth: true
        visible: scan.scanned.length > 0 // nothing found: nothing to check
        text: qsTr("Matched by name and year on TMDB. Check the ones marked “not sure” before adding them; files stay where they are.")
        color: Theme.textTertiary
        font.pixelSize: Theme.fontSmall
        wrapMode: Text.Wrap
    }
    ListView {
        id: scanList
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        spacing: 6
        model: scan.scanned.length
        ScrollBar.vertical: ScrollBar {}
        delegate: Rectangle {
            id: scanRow
            required property int index
            readonly property var r: scan.scanned[index] ?? ({ entry: {}, match: null })
            width: scanList.width
            height: 56
            radius: Theme.radiusTile
            color: Theme.surface
            RowLayout {
                anchors { fill: parent; leftMargin: 14; rightMargin: 10 }
                spacing: 12
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Label {
                        Layout.fillWidth: true
                        text: scanRow.r.entry.path ? scanRow.r.entry.path.split("/").pop() : ""
                        textFormat: Text.PlainText
                        elide: Text.ElideMiddle
                        color: Theme.textPrimary
                    }
                    Label {
                        Layout.fillWidth: true
                        text: !scanRow.r.match ? qsTr("No match on TMDB")
                            : "→ " + scan.voa.nameOf(scanRow.r.match) + (scan.voa.year(scanRow.r.match) ? " (" + scan.voa.year(scanRow.r.match) + ")" : "")
                              + (scanRow.r.sure ? "" : "  ·  " + qsTr("not sure"))
                              + "  ·  " + scan.voa.count(scanRow.r.entry.files?.length ?? 0, qsTr("1 file"), qsTr("%1 files"))
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: scanRow.r.sure ? Theme.textTertiary : Theme.danger
                        font.pixelSize: Theme.fontSmall
                    }
                }
                FlatButton {
                    objectName: "voaAddScanned:" + scanRow.index
                    text: scanRow.r.added ? qsTr("Added") : qsTr("Add")
                    enabled: !!scanRow.r.match && !scanRow.r.added
                    onClicked: scan.add(scanRow.index)
                }
            }
        }
    }
}
