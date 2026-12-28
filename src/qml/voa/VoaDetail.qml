import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Window
import Cinevale

// One of VOA's titles: its backdrop and poster, how VOA handles it (monitored, profile, when to grab, which episodes),
// its files, a series' seasons and episodes, a search of the indexers by hand, and its history.
Flickable {
    id: detail
    required property Item voa
    required property var title // an Indexers.titles entry
    property real sidePadding: 48
    signal back()

    readonly property string kind: title.kind
    readonly property string tid: String(title.id)
    property var details: null // its TMDB details (seasons, external IDs, alternative titles)
    property int season: 1 // the season the search below is for
    property var episodeNames: ({}) // that season's, by number, for file names
    property string profile: ""
    property bool monitored: false
    property bool anime: false // a series numbered straight through (guessed from TMDB, or set)
    property string availability: "" // a movie's minimum availability: announced, cinemas or released
    property bool released: true // and whether it has reached it (its release dates once in)
    property string episodes: "" // a series': all, latest or future
    property var files: []
    property var history: []
    property var seasons: [] // Indexers.seasonsOf, newest first

    contentHeight: column.implicitHeight + 48
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: ScrollBar {}

    function load() {
        if (kind === "") return // the page is closing
        details = null
        profile = Indexers.profileOf(kind, tid)
        monitored = Indexers.monitored(kind, tid)
        namesField.text = Indexers.otherNames(kind, tid).split("\n").join(", ")
        anime = kind === "tv" && Indexers.isAnime(tid)
        availability = kind === "movie" ? Indexers.availabilityOf(tid) : ""
        episodes = kind === "tv" ? Indexers.episodesOf(tid) : ""
        released = kind !== "movie" || Indexers.released(tid)
        if (kind === "tv") Indexers.prepareSeries(tid)
        else Indexers.prepareMovie(tid)
        readLists()
        const k = kind, id = tid
        TmdbClient.get((k === "movie" ? "movie/" : "tv/") + id, { append_to_response: "external_ids,alternative_titles" }, 24, (data) => {
            if (detail.kind !== k || detail.tid !== id) return // another title meanwhile
            detail.details = data
            const s = (data?.seasons ?? []).filter((x) => x.season_number > 0)
            detail.season = s.length > 0 ? s[s.length - 1].season_number : 1 // the newest, as the seasons list
            detail.loadSeason()
        })
        contentY = 0
    }
    function readLists() {
        if (kind === "") return
        const same = (a, b) => JSON.stringify(a) === JSON.stringify(b) // replaced only when changed: rows stay put
        const f = Indexers.filesOf(kind, tid), h = Indexers.historyOf(kind, tid), s = kind === "tv" ? Indexers.seasonsOf(tid) : []
        if (!same(f, files)) files = f
        if (!same(h, history)) history = h
        if (!same(s, seasons)) seasons = s
    }
    Component.onCompleted: load()
    onTitleChanged: load()
    Timer { id: readLater; interval: 0; onTriggered: detail.readLists() } // a burst of changes reads once
    Connections {
        target: Indexers
        function onImportsChanged() { readLater.restart() }
        function onMonitorChanged() { // a title's TMDB data came in (a series' anime guess, a movie's dates), or something was set
            if (detail.kind === "tv") { detail.anime = Indexers.isAnime(detail.tid); detail.episodes = Indexers.episodesOf(detail.tid) }
            else detail.released = Indexers.released(detail.tid)
            detail.monitored = Indexers.monitored(detail.kind, detail.tid)
            readLater.restart()
        }
    }

    onSeasonChanged: loadSeason()
    function loadSeason() {
        episodeNames = ({})
        if (kind !== "tv") return
        const id = tid, s = season
        TmdbClient.get("tv/" + id + "/season/" + s, {}, 24, (data) => {
            if (detail.tid !== id || detail.season !== s) return
            const names = {}
            for (const e of data?.episodes ?? []) names[String(e.episode_number)] = e.name
            detail.episodeNames = names
        })
    }
    // Other names it goes by, which count as a match: the user's, then TMDB's original and alternative titles.
    function allAliases() {
        const alt = details?.alternative_titles
        const tmdb = [details?.original_title, details?.original_name].concat((alt?.titles ?? alt?.results ?? []).map((a) => a.title))
        return Indexers.otherNames(kind, tid).split("\n").filter((n) => n !== "").concat(tmdb.filter((t) => !!t))
    }
    function searchMovie() {
        Indexers.searchMovie(Number(tid), details?.imdb_id ?? details?.external_ids?.imdb_id ?? "", voa.nameOf(title),
                             Number(voa.year(title)) || 0, allAliases())
        showSearch()
    }
    function searchEpisode(s, episode) { // episode -1: the whole season, as packs
        season = s
        Indexers.searchEpisode(Number(tid), details?.external_ids?.tvdb_id ?? 0, voa.nameOf(title), s, episode, allAliases())
        showSearch()
    }
    function showSearch() { contentY = Math.max(0, Math.min(searchSection.y + column.y, contentHeight - height)) }
    function size(bytes) { return bytes >= 1e9 ? (bytes / 1e9).toFixed(1) + " GB" : Math.max(1, Math.round(bytes / 1e6)) + " MB" }

    ColumnLayout {
        id: column
        width: detail.width
        spacing: 32

        // The header: backdrop, poster, name and facts
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(330, Math.min(detail.height * 0.45, detail.width * 0.3))
            Image {
                anchors.fill: parent
                readonly property string path: detail.title.backdrop_path || detail.details?.backdrop_path || ""
                source: path ? "image://art/title/w1280" + path : ""
                sourceSize.width: Math.ceil(parent.width * Screen.devicePixelRatio)
                fillMode: Image.PreserveAspectCrop
                verticalAlignment: Image.AlignTop
                asynchronous: true
                opacity: status === Image.Ready ? 0.45 : 0
                Behavior on opacity { NumberAnimation { duration: Theme.duration } }
            }
            Rectangle {
                anchors.fill: parent
                gradient: Gradient {
                    GradientStop { position: 0; color: Qt.rgba(0, 0, 0, 0.4) }
                    GradientStop { position: 0.5; color: "transparent" }
                    GradientStop { position: 1; color: Theme.page }
                }
            }
            RowLayout {
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: detail.sidePadding; rightMargin: detail.sidePadding }
                spacing: 28
                Item {
                    Layout.preferredWidth: 180
                    Layout.preferredHeight: 270
                    Layout.alignment: Qt.AlignBottom
                    Rectangle {
                        anchors.fill: parent
                        radius: Theme.radiusTile
                        color: Theme.surface
                        Label {
                            anchors { fill: parent; margins: 12 }
                            visible: poster.status !== Image.Ready
                            text: detail.voa.nameOf(detail.title)
                            color: Theme.textTertiary
                            font.weight: Font.DemiBold
                            wrapMode: Text.Wrap
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            textFormat: Text.PlainText
                        }
                    }
                    RoundImage {
                        id: poster
                        anchors.fill: parent
                        readonly property string path: detail.title.poster_path || detail.details?.poster_path || ""
                        source: path ? "image://art/title/w342" + path : ""
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignBottom
                    spacing: 10
                    Label {
                        Layout.fillWidth: true
                        text: detail.voa.nameOf(detail.title) + (detail.voa.year(detail.title) ? " (" + detail.voa.year(detail.title) + ")" : "")
                        color: Theme.textPrimary
                        font.pixelSize: 36
                        font.weight: Font.DemiBold
                        wrapMode: Text.Wrap
                        maximumLineCount: 2
                        elide: Text.ElideRight
                        textFormat: Text.PlainText
                    }
                    Label {
                        Layout.fillWidth: true
                        readonly property var st: detail.voa.statusOf(detail.title)
                        text: [detail.kind === "tv" ? qsTr("Series") : qsTr("Movie"),
                               detail.kind === "movie" && detail.details?.runtime > 0 ? qsTr("%1 min").arg(detail.details.runtime) : "",
                               detail.kind === "tv" && detail.details ? detail.voa.count(detail.details.number_of_seasons ?? 0, qsTr("1 season"), qsTr("%1 seasons")) : "",
                               (detail.details?.genres ?? []).map((g) => g.name).join(", "),
                               st.text].filter((s) => s !== "").join("  ·  ")
                        color: Theme.gray300
                        elide: Text.ElideRight
                        textFormat: Text.PlainText
                    }
                    Label {
                        Layout.fillWidth: true
                        Layout.maximumWidth: 760
                        visible: text !== ""
                        text: detail.title.overview || detail.details?.overview || ""
                        color: Theme.textTertiary
                        wrapMode: Text.Wrap
                        maximumLineCount: 3
                        elide: Text.ElideRight
                        textFormat: Text.PlainText
                    }
                }
            }
        }

        // How VOA handles it
        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: detail.sidePadding
            Layout.rightMargin: detail.sidePadding
            spacing: 12
            RowLayout {
                Layout.fillWidth: true
                spacing: 16
                SettingSwitch {
                    objectName: "voaMonitored"
                    text: qsTr("Monitored")
                    checked: detail.monitored
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Grabbed and upgraded by itself")
                    onToggled: { Indexers.setMonitored(detail.kind, detail.tid, checked); detail.monitored = checked }
                }
                SettingSwitch {
                    visible: detail.kind === "tv"
                    objectName: "voaAnime"
                    text: qsTr("Anime")
                    checked: detail.anime
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Numbered straight through (episode 12, not S01E12): searched that way too")
                    onToggled: { Indexers.setAnime(detail.tid, checked); detail.anime = checked }
                }
                FlatButton {
                    objectName: "voaSearchMissing"
                    text: qsTr("Search now")
                    icon.source: "../../assets/icons/magnifying-glass.svg"
                    enabled: Indexers.configured
                    leftPadding: 16
                    rightPadding: 16
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Look for what it still wants and grab the best")
                    onClicked: Indexers.searchMissing(detail.kind, detail.tid)
                }
                Label {
                    Layout.fillWidth: true
                    text: Indexers.automation
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSmall
                    elide: Text.ElideRight
                    textFormat: Text.PlainText
                }
                FlatButton {
                    objectName: "voaRemove:" + detail.tid
                    text: qsTr("Remove")
                    icon.source: "../../assets/icons/trash.svg"
                    leftPadding: 16
                    rightPadding: 16
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Take it off VOA's list; its files stay where they are")
                    onClicked: { Indexers.remove(detail.kind, detail.tid); detail.back() }
                }
            }
            Flow { // its quality profile (Settings → VOA has them)
                Layout.fillWidth: true
                spacing: 6
                Label { text: qsTr("Profile"); color: Theme.textTertiary; width: 90; height: 32; verticalAlignment: Text.AlignVCenter }
                Repeater {
                    model: Indexers.profiles
                    delegate: FlatButton {
                        required property var modelData
                        objectName: "voaProfile:" + modelData.name
                        text: modelData.name
                        accent: detail.profile === modelData.name
                        leftPadding: 12
                        rightPadding: 12
                        onClicked: { Indexers.setProfile(detail.kind, detail.tid, modelData.name); detail.profile = modelData.name }
                    }
                }
            }
            Flow { // which of a series' episodes it wants
                visible: detail.kind === "tv"
                Layout.fillWidth: true
                spacing: 6
                Label { text: qsTr("Monitor"); color: Theme.textTertiary; width: 90; height: 32; verticalAlignment: Text.AlignVCenter }
                Repeater {
                    model: [["all", qsTr("All seasons")], ["latest", qsTr("Latest season on")], ["future", qsTr("Future episodes")]]
                    delegate: FlatButton {
                        required property var modelData
                        objectName: "voaEpisodes:" + modelData[0]
                        text: modelData[1]
                        accent: detail.episodes === modelData[0]
                        leftPadding: 12
                        rightPadding: 12
                        ToolTip.visible: hovered
                        ToolTip.text: modelData[0] === "latest" ? qsTr("Its latest season and every season after it")
                                    : modelData[0] === "future" ? qsTr("Only episodes that air from today on") : qsTr("Every episode, aired and to come")
                        onClicked: { Indexers.setEpisodes(detail.tid, modelData[0]); detail.episodes = modelData[0] }
                    }
                }
            }
            Flow { // a movie's minimum availability: when VOA may grab it
                visible: detail.kind === "movie"
                Layout.fillWidth: true
                spacing: 6
                Label { text: qsTr("Grab from"); color: Theme.textTertiary; width: 90; height: 32; verticalAlignment: Text.AlignVCenter }
                Repeater {
                    model: [["announced", qsTr("Announced")], ["cinemas", qsTr("In cinemas")], ["released", qsTr("Released")]]
                    delegate: FlatButton {
                        required property var modelData
                        objectName: "voaAvailability:" + modelData[0]
                        text: modelData[1]
                        accent: detail.availability === modelData[0]
                        leftPadding: 12
                        rightPadding: 12
                        ToolTip.visible: hovered
                        ToolTip.text: modelData[0] === "released" ? qsTr("Once it's out to watch at home: no cinema recordings")
                                    : modelData[0] === "cinemas" ? qsTr("From its first day in cinemas") : qsTr("Any time, even before it's out")
                        onClicked: {
                            Indexers.setAvailability(detail.tid, modelData[0])
                            detail.availability = modelData[0]
                            detail.released = Indexers.released(detail.tid)
                        }
                    }
                }
                Label {
                    visible: !detail.released && detail.monitored
                    objectName: "voaWaitingRelease"
                    text: qsTr("Waiting for its release")
                    color: Theme.textSecondary
                    height: 32
                    verticalAlignment: Text.AlignVCenter
                    leftPadding: 6
                }
            }
            UnderlineField { // names releases use that TMDB doesn't know
                id: namesField
                objectName: "voaOtherNames"
                Layout.fillWidth: true
                Layout.maximumWidth: 760
                placeholderText: qsTr("Other names releases use, comma-separated (e.g. a fansub group's romanized title)")
                onEditingFinished: Indexers.setOtherNames(detail.kind, detail.tid, text.split(",").map((n) => n.trim()).join("\n"))
            }
        }

        // A series' seasons and episodes
        Section {
            visible: detail.kind === "tv"
            title: qsTr("Seasons")
            VoaSeasons {
                Layout.fillWidth: true
                detail: detail
            }
        }

        // Files
        Section {
            title: qsTr("Files")
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4
                Label {
                    visible: detail.files.length === 0
                    text: qsTr("No files yet.")
                    color: Theme.textTertiary
                }
                Repeater {
                    model: detail.files
                    delegate: Rectangle {
                        id: fileRow
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true
                        implicitHeight: 52
                        radius: Theme.radiusTile
                        color: Theme.surface
                        RowLayout {
                            anchors { fill: parent; leftMargin: 14; rightMargin: 8 }
                            spacing: 12
                            Label {
                                visible: fileRow.modelData.season > 0
                                text: detail.voa.episodeCode(fileRow.modelData.season, fileRow.modelData.episode)
                                color: Theme.textSecondary
                            }
                            Label {
                                Layout.fillWidth: true
                                text: fileRow.modelData.name
                                color: fileRow.modelData.missing ? Theme.textTertiary : Theme.textPrimary
                                elide: Text.ElideMiddle
                                textFormat: Text.PlainText
                            }
                            Label {
                                text: fileRow.modelData.missing ? qsTr("Missing from disk")
                                      : [fileRow.modelData.quality, fileRow.modelData.size > 0 ? detail.size(fileRow.modelData.size) : ""].filter((s) => s !== "").join("  ·  ")
                                color: fileRow.modelData.missing ? Theme.danger : Theme.textTertiary
                                font.pixelSize: Theme.fontSmall
                            }
                            IconButton {
                                objectName: "voaPlay:" + fileRow.index
                                enabled: !fileRow.modelData.missing
                                icon.source: "../../assets/icons/play.svg"
                                Accessible.name: qsTr("Play")
                                ToolTip.visible: hovered
                                ToolTip.text: Accessible.name
                                onClicked: app.playFile(fileRow.modelData.url)
                            }
                            IconButton {
                                objectName: "voaShowFile:" + fileRow.index
                                icon.source: "../../assets/icons/folder-open.svg"
                                Accessible.name: qsTr("Show in folder")
                                ToolTip.visible: hovered
                                ToolTip.text: Accessible.name
                                onClicked: Qt.openUrlExternally(String(fileRow.modelData.url).replace(/\/[^\/]*$/, "/"))
                            }
                        }
                    }
                }
            }
        }

        // Searching the indexers by hand
        Section {
            id: searchSection
            title: qsTr("Search the indexers")
            FlatButton {
                visible: detail.kind === "movie"
                objectName: "voaSearchMovie"
                text: qsTr("Search indexers")
                accent: true
                enabled: Indexers.configured && detail.details !== null
                onClicked: detail.searchMovie()
            }
            Flow { // a series: a season, then its pack or one of its episodes
                visible: detail.kind === "tv"
                Layout.fillWidth: true
                spacing: 6
                Repeater {
                    model: (detail.details?.seasons ?? []).filter((s) => s.season_number > 0)
                    delegate: FlatButton {
                        required property var modelData
                        objectName: "voaSeason:" + modelData.season_number
                        text: qsTr("Season %1").arg(modelData.season_number)
                        accent: detail.season === modelData.season_number
                        leftPadding: 14
                        rightPadding: 14
                        onClicked: detail.season = modelData.season_number
                    }
                }
            }
            Flow {
                visible: detail.kind === "tv" && detail.details !== null
                Layout.fillWidth: true
                spacing: 6
                FlatButton {
                    objectName: "voaSearchSeason"
                    text: qsTr("Whole season")
                    accent: true
                    enabled: Indexers.configured
                    onClicked: detail.searchEpisode(detail.season, -1)
                }
                Repeater {
                    model: (detail.details?.seasons ?? []).find((s) => s.season_number === detail.season)?.episode_count ?? 0
                    delegate: FlatButton {
                        required property int index
                        objectName: "voaSearchEpisode:" + (index + 1)
                        text: qsTr("E%1").arg(index + 1)
                        leftPadding: 12
                        rightPadding: 12
                        enabled: Indexers.configured
                        onClicked: detail.searchEpisode(detail.season, index + 1)
                    }
                }
            }
            ReleaseList {
                Layout.fillWidth: true
                // Its own scrolling list, a window's height at most: a search can bring a thousand releases.
                Layout.preferredHeight: Indexers.results.length > 0 ? Math.min(Math.max(320, detail.height - 120), 88 * Indexers.results.length + 80) : implicitHeight
                context: ({ episodeNames: detail.episodeNames, year: Number(detail.voa.year(detail.title)) || 0 })
            }
        }

        // History
        Section {
            title: qsTr("History")
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4
                Label {
                    visible: detail.history.length === 0
                    text: qsTr("Nothing grabbed yet.")
                    color: Theme.textTertiary
                }
                Repeater {
                    model: detail.history
                    delegate: Rectangle {
                        id: historyRow
                        required property var modelData
                        required property int index
                        readonly property var states: ({ downloading: qsTr("Downloading"), importing: qsTr("Importing"),
                                                         imported: qsTr("Imported"), failed: qsTr("Failed"), grabbed: qsTr("Grabbed") })
                        Layout.fillWidth: true
                        implicitHeight: historyText.implicitHeight + 20
                        radius: Theme.radiusTile
                        color: Theme.surface
                        RowLayout {
                            anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; leftMargin: 14; rightMargin: 8 }
                            spacing: 12
                            ColumnLayout {
                                id: historyText
                                Layout.fillWidth: true
                                spacing: 2
                                Label {
                                    Layout.fillWidth: true
                                    text: historyRow.modelData.release
                                    color: Theme.textPrimary
                                    elide: Text.ElideMiddle
                                    textFormat: Text.PlainText
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: [historyRow.states[historyRow.modelData.state] ?? historyRow.modelData.state,
                                           historyRow.modelData.season > 0 ? (historyRow.modelData.episode > 0
                                               ? detail.voa.episodeCode(historyRow.modelData.season, historyRow.modelData.episode)
                                               : qsTr("Season %1").arg(historyRow.modelData.season)) : "",
                                           historyRow.modelData.quality ?? "",
                                           historyRow.modelData.blocked ? qsTr("blocked") : "",
                                           new Date(historyRow.modelData.added).toLocaleString(Qt.locale(), Locale.ShortFormat),
                                           historyRow.modelData.message ?? ""].filter((s) => s !== "").join("  ·  ")
                                    color: historyRow.modelData.state === "failed" ? Theme.danger : historyRow.modelData.state === "imported" ? Theme.accent : Theme.textTertiary
                                    font.pixelSize: Theme.fontSmall
                                    wrapMode: Text.Wrap
                                    maximumLineCount: 3
                                    elide: Text.ElideRight
                                    textFormat: Text.PlainText
                                }
                            }
                            FlatButton {
                                visible: historyRow.modelData.blocked
                                objectName: "voaUnblock:" + historyRow.index
                                text: qsTr("Unblock")
                                leftPadding: 14
                                rightPadding: 14
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("Let VOA grab this release again")
                                onClicked: Indexers.unblock(historyRow.modelData.release)
                            }
                        }
                    }
                }
            }
        }
    }

    // A titled part of the page.
    component Section: ColumnLayout {
        property alias title: heading.text
        Layout.fillWidth: true
        Layout.leftMargin: detail.sidePadding
        Layout.rightMargin: detail.sidePadding
        spacing: 12
        Label {
            id: heading
            color: Theme.textPrimary
            font.pixelSize: 18
            font.weight: Font.DemiBold
        }
    }
}
