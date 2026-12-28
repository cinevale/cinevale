#pragma once

// Hooks (build feature "hooks", -DCINEVALE_HOOKS=ON; make test always has it, normal builds never): the app driven
// without anyone at it, for tests and agents. Two ways in:
//
// The hooks socket, while the app runs: see listen() below and skills/hooks/SKILL.md. Commands as for CINEVALE_STEPS
// (state, key=, click=, ...), one per line, each answered with one line.
//
// Environment variables, read at start:
// CINEVALE_GRAB=<file.png>      save the window after 3 s (or CINEVALE_GRAB_MS), then quit
// CINEVALE_OPEN=<video>         open it once the first frame is drawn (and play it, outside a room with no script)
// CINEVALE_CREATE=<codefile>    create a room (CINEVALE_MEDIA=host|all|free, default host), write its code to
//                               the file, and allow every join request
// CINEVALE_JOIN=<codefile>      wait for the file, then join the room in it
// CINEVALE_SCRIPT=<steps>       e.g. "2:play,15:pause,20:seek=100,30:rate=1.5,32:aspect=4:3,45:quit": seconds after the first peer
//                               connects (or after start, outside a room); steps go through PlayerControl like clicks
//                               (also video=<link>, channel=<id>#<stream>, quality=, crop=, sync); prints "media" lines
// CINEVALE_OPEN_VIDEO=<link>    open a web video link in the room's player (MpvPlayer::loadVideo), like CINEVALE_OPEN
// CINEVALE_OPEN_LINK=<link>     open a link the way the link field does (PlayerControl::openVideo)
// CINEVALE_SECTION=<name>       start on that nav section (discover, movies, series, iptv, favorites, available, requests,
//                               downloads)
// CINEVALE_SETTINGS_TAB=<tab>   start with Settings open on that tab (playback, downloads, voa...), to look at it:
//                               it changes no setting, and hooks still can't click there
// CINEVALE_CATEGORY=<id>        and pick that category there (a TMDB genre id, or an iptv-org category like news)
// CINEVALE_TITLE=movie/<id>     open that title page in the library (tv/<id> for a series)
// CINEVALE_SCROLL=<s>[:<px>]    then scroll that title page down (400 px by default), that long after start
// CINEVALE_TRAILER=<video id>  open the trailer player on it (TrailerPlayer.qml), once the first frame is drawn
// CINEVALE_PLAY_CHANNEL=<id>    play that IPTV channel's default stream (in a room: for the room, like the IPTV page),
//                               CINEVALE_PLAY_CHANNEL_MS after start (default 1000)
// CINEVALE_WATCH_TRAILER=<s>    press the open title page's Watch trailer that many seconds after start
// CINEVALE_STEPS=<steps>        e.g. "8:key=Right,9:key=Enter,12:click=headerArrow,21:shot=/tmp/a.png": seconds after
//                               start, each a command as act() takes them; prints a "step ..." line for each, and one
//                               each time the player opens something or fails
// CINEVALE_CAST_DEVICE=<TV>[;<TV>]  list TVs for casting without asking the network (tests: tests/cast_fake_tv.py):
//                               <host>:<port>:<name> for a Cast device, a DLNA renderer's description link for one of those
// CINEVALE_TRACE=1              mute, and print "trace <epoch ms> <position> <paused>" every 250 ms to stderr
// Also (BareRuntime.h, MpvPlayer.cpp): CINEVALE_BARE, CINEVALE_P2P_DIR and CINEVALE_RESOLVER_DIR pick the Bare runtime and
// code, and the resolver also takes the local test server's links.

#include "AppHome.h"
#include "Features.h"
#include "MpvPlayer.h"
#include "PlayerControl.h"
#ifdef CINEVALE_LIBRARY
#include "Favorites.h"
#endif
#ifdef CINEVALE_IPTV
#include "IptvClient.h"
#endif
#ifdef CINEVALE_AVAILABLE
#include "MediaLinks.h"
#endif
#ifdef CINEVALE_CAST
#include "CastSession.h"
#endif
#ifdef CINEVALE_DOWNLOADS
#include "Downloads.h"
#endif
#if defined(CINEVALE_AVAILABLE) && defined(CINEVALE_DOWNLOADS)
#include "Sharing.h"
#include <QClipboard>
#include <QGuiApplication>
#endif
#ifdef CINEVALE_VOA
#include "Indexers.h"
#endif
#ifdef CINEVALE_ROOMS
#include "P2PBridge.h"
#endif

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMouseEvent>
#include <QPointer>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QQmlApplicationEngine>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QTimer>
#include <cstdio>
#include <functional>
#include <memory>

namespace DevHooks {

// One command, from CINEVALE_STEPS or the hooks socket: "name" or "name=argument". Answers exactly once, through
// reply(ok, text); a click answers when its release is done (about 0.4 s later).
using Reply = std::function<void(bool ok, const QString &text)>;

// An item by its objectName: the object tree first, then the visual tree (list delegates, e.g. IPTV tiles, hang off
// that only), the first visible one.
inline QQuickItem *findItem(QObject *root, QQuickWindow *window, const QString &name)
{
    auto *item = root->findChild<QQuickItem *>(name);
    std::function<QQuickItem *(QQuickItem *)> visual = [&](QQuickItem *at) -> QQuickItem * {
        for (QQuickItem *c : at->childItems()) {
            if (c->objectName() == name && c->isVisible())
                return c;
            if (QQuickItem *found = visual(c))
                return found;
        }
        return nullptr;
    };
    if ((!item || !item->isVisible()) && window)
        if (QQuickItem *found = visual(window->contentItem()))
            item = found;
    return item;
}

inline QString focusOf(QQuickWindow *window)
{
    QQuickItem *focus = window ? window->activeFocusItem() : nullptr;
    if (!focus)
        return QStringLiteral("none");
    const QString type = QString::fromLatin1(focus->metaObject()->className()).section(QLatin1Char('_'), 0, 0);
    return focus->objectName().isEmpty() ? type : type + QLatin1Char('#') + focus->objectName();
}

inline void act(QObject *root, const QString &what, const Reply &reply)
{
    auto *window = qobject_cast<QQuickWindow *>(root);
    auto *player = root->findChild<MpvPlayer *>();
    auto *sync = root->findChild<PlayerControl *>(); // a SyncController in builds with rooms
    QObject *view = root->findChild<QObject *>(QStringLiteral("playerView"));
    const QString name = what.section(QLatin1Char('='), 0, 0).trimmed();
    const QString arg = what.section(QLatin1Char('='), 1);
    const auto mode = [root] { return root->property("playerMode").toString(); };

    // Commands for a part this build doesn't have: say so, rather than "unknown".
    static const QHash<QString, bool> inBuild{
        {QStringLiteral("section"), BuildFeatures::Library}, {QStringLiteral("search"), BuildFeatures::Library},
        {QStringLiteral("category"), BuildFeatures::Library}, {QStringLiteral("favorite"), BuildFeatures::Library},
        {QStringLiteral("favorites"), BuildFeatures::Library}, {QStringLiteral("title"), BuildFeatures::Movies},
        {QStringLiteral("trailer"), BuildFeatures::Movies}, {QStringLiteral("channel"), BuildFeatures::Iptv},
        {QStringLiteral("channels"), BuildFeatures::Iptv}, {QStringLiteral("country"), BuildFeatures::Iptv},
        {QStringLiteral("showall"), BuildFeatures::Iptv}, {QStringLiteral("room"), BuildFeatures::Rooms},
        {QStringLiteral("peers"), BuildFeatures::Rooms}, {QStringLiteral("link"), BuildFeatures::Movies && BuildFeatures::Available},
        {QStringLiteral("links"), BuildFeatures::Available}, {QStringLiteral("cast"), BuildFeatures::Cast},
        {QStringLiteral("torrent"), BuildFeatures::Downloads}, {QStringLiteral("torrents"), BuildFeatures::Downloads},
        {QStringLiteral("voa"), BuildFeatures::Voa}, {QStringLiteral("releases"), BuildFeatures::Voa}, {QStringLiteral("indexers"), BuildFeatures::Voa},
        {QStringLiteral("imports"), BuildFeatures::Voa}, {QStringLiteral("tray"), BuildFeatures::Tray},
        {QStringLiteral("share"), BuildFeatures::Available && BuildFeatures::Downloads}};
    if (!inBuild.value(name, true))
        return reply(false, QStringLiteral("%1: not in this build").arg(name));

    // Settings are the user's: while they're open, nothing that types, clicks or changes things (switches included).
    static const QStringList readOnly{QStringLiteral("state"), QStringLiteral("tracks"), QStringLiteral("favorites"), QStringLiteral("links"),
                                      QStringLiteral("channels"), QStringLiteral("peers"), QStringLiteral("shot"), QStringLiteral("live"), QStringLiteral("torrents"), QStringLiteral("releases"), QStringLiteral("indexers"), QStringLiteral("imports"),
                                      QStringLiteral("quit")};
    if (root->property("showSettings").toBool() && !readOnly.contains(name) && !(name == QLatin1String("tray") && arg.isEmpty()))
        return reply(false, QStringLiteral("%1: Settings are open, and they're only for the user; close them first").arg(name));

    if (name == QLatin1String("state")) { // where things stand, as one JSON line
        QObject *search = root->findChild<QObject *>(QStringLiteral("searchField"));
        QJsonObject s{{"section", root->property("section").toString()}, {"playerMode", mode()}, {"focus", focusOf(window)},
                      {"roomOpen", root->property("roomOpen").toBool()}, {"fullscreen", root->property("fullscreen").toBool()},
                      {"settingsOpen", root->property("showSettings").toBool()}, {"visible", window && window->isVisible()},

                      {"search", search ? search->property("text").toString() : QString()},
                      {"category", root->property("categories").toMap().value(root->property("section").toString()).toString()}};
        if (player)
            s.insert("player", QJsonObject{{"loaded", player->loaded()}, {"opening", player->opening()}, {"paused", player->paused()},
                                           {"name", player->fileName()}, {"channel", player->channelId()}, {"stream", player->channelStream()},
                                           {"live", player->live()}, {"position", player->position()}, {"duration", player->duration()},
                                           {"video", player->videoWidth() > 0 ? QStringLiteral("%1x%2").arg(player->videoWidth()).arg(player->videoHeight()) : QString()},
                                           {"quality", player->quality()}, {"volume", player->volume()}, {"muted", player->muted()},
                                           {"rate", sync ? sync->rate() : 1.0}, {"aspect", player->aspect()}, {"crop", player->crop()},
                                           {"liveBack", player->liveBack()}, {"liveAhead", player->liveAhead()},
                                           {"recording", player->recording()}, {"buffering", player->buffering()},
                                           {"error", player->error()}});
#ifdef CINEVALE_ROOMS
        if (auto *p2p = root->findChild<P2PBridge *>())
            s.insert("room", QJsonObject{{"state", p2p->state()}, {"code", p2p->code()}, {"host", p2p->isHost()}, {"peers", p2p->peerCount()}, {"open", p2p->property("invitesOpen").toBool()},
                                         {"requests", QJsonArray::fromVariantList(p2p->requests())},
                                         {"me", p2p->myId()}, {"casting", QJsonArray::fromStringList(p2p->castingIds())}});
#endif
#ifdef CINEVALE_IPTV
        if (QObject *iptv = root->findChild<QObject *>(QStringLiteral("iptvScreen")))
            s.insert("iptv", QJsonObject{{"country", IptvClient::instance()->country()}, {"showAll", iptv->property("showAll").toBool()}});
#endif
        reply(true, QString::fromUtf8(QJsonDocument(s).toJson(QJsonDocument::Compact)));
    } else if (name == QLatin1String("click")) { // the mouse over an item (hover first), then a click at a hand's pace
        QQuickItem *item = findItem(root, window, arg);
        if (!item || !window)
            return reply(false, QStringLiteral("click %1: no such item").arg(arg));
        // In a dialog still fading in, the press would land on the dimmed background and close it, as a user's
        // click outside does: say so, and let the caller try again once it's open.
        QPointer<QObject> dialog; // its dialog, if any: whether it's still open after the click is in the answer
        for (QQuickItem *a = item; a; a = a->parentItem())
            if (a->inherits("QQuickPopupItem")) {
                dialog = a->parent();
                const QVariant opened = dialog ? dialog->property("opened") : QVariant();
                if (opened.isValid() && !opened.toBool())
                    return reply(false, QStringLiteral("click %1: its dialog is still opening; try again").arg(arg));
                break;
            }
        const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
        for (const QPointF &p : {at - QPointF(item->width(), -item->height()), at}) { // around it first: hover-only items appear
            QMouseEvent move(QEvent::MouseMove, p, p, window->mapToGlobal(p), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &move);
            QCoreApplication::processEvents();
        }
        const bool hovered = item->property("hovered").toBool();
        QPointer<QQuickItem> target(item);
        QTimer::singleShot(300, window, [root, window, target, dialog, at0 = at, hovered, arg, reply, mode] {
            // Where it is now: a list that changed meanwhile (a TV found again) moves its rows, and a press at the old
            // spot would land on whatever is there instead.
            const QPointF at = target ? target->mapToScene(QPointF(target->width() / 2, target->height() / 2)) : at0;
            if (at != at0) {
                QMouseEvent move(QEvent::MouseMove, at, at, window->mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(window, &move);
            }
            QMouseEvent press(QEvent::MouseButtonPress, at, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &press);
            const bool pressed = target && target->property("pressed").toBool();
            QString grabbed; // who took the press: tells a click that landed from one that something else ate
            for (auto *p = qobject_cast<QQuickItem *>(press.exclusiveGrabber(press.points().first())); p; p = p->parentItem())
                grabbed += QString::fromLatin1(p->metaObject()->className()).section(QLatin1Char('_'), 0, 0)
                           + (p->objectName().isEmpty() ? QString() : QLatin1Char('#') + p->objectName()) + QStringLiteral(" < ");
            QTimer::singleShot(120, window, [root, window, target, dialog, at, hovered, pressed, grabbed, arg, reply, mode] {
                const bool stillPressed = target && target->property("pressed").toBool(); // false: something took the press away
                QMouseEvent release(QEvent::MouseButtonRelease, at, at, window->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(window, &release);
                const QString after = !dialog ? QString()
                                              : QStringLiteral("; still pressed at release %1, dialog open after %2")
                                                    .arg(stillPressed).arg(dialog->property("opened").toBool());
                reply(true, QStringLiteral("click %1 (hovered %2, pressed %3) -> player: %4, room: %5; press went to: %6%7")
                                .arg(arg).arg(hovered).arg(pressed).arg(mode()).arg(root->property("roomOpen").toBool())
                                .arg(grabbed.isEmpty() ? QStringLiteral("nothing") : grabbed, after));
            });
        });
    } else if (name == QLatin1String("drag")) { // press in an item's middle, move 200 px left, release
        QQuickItem *item = findItem(root, window, arg);
        if (!item || !window)
            return reply(false, QStringLiteral("drag %1: no such item").arg(arg));
        const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
        const auto send = [window](QEvent::Type type, QPointF p, Qt::MouseButton b, Qt::MouseButtons bs) {
            QMouseEvent e(type, p, p, window->mapToGlobal(p), b, bs, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &e);
        };
        send(QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton);
        send(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 10; ++i)
            send(QEvent::MouseMove, at - QPointF(20 * i, 0), Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, at - QPointF(200, 0), Qt::LeftButton, Qt::NoButton);
        reply(true, QStringLiteral("drag %1 -> player: %2").arg(arg, mode()));
    } else if (name == QLatin1String("type")) { // letters typed one by one, where the focus is
        for (const QChar c : arg) {
            QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, QString(c)), release(QEvent::KeyRelease, 0, Qt::NoModifier, QString(c));
            QCoreApplication::sendEvent(window, &press);
            QCoreApplication::sendEvent(window, &release);
        }
        reply(true, QStringLiteral("type %1 (focus: %2)").arg(arg, focusOf(window)));
    } else if (name == QLatin1String("key")) {
        if (arg == QLatin1String("Escape")) { // as the Esc shortcut does
            QMetaObject::invokeMethod(root, "back");
            return reply(true, QStringLiteral("back (player: %1)").arg(mode()));
        }
        static const QHash<QString, int> keys{{"Left", Qt::Key_Left}, {"Right", Qt::Key_Right}, {"Up", Qt::Key_Up},
                                              {"Down", Qt::Key_Down}, {"Enter", Qt::Key_Return}, {"I", Qt::Key_I},
                                              {"Space", Qt::Key_Space}, {"F", Qt::Key_F}, {"M", Qt::Key_M}, {"R", Qt::Key_R},
                                              {"Tab", Qt::Key_Tab}};
        if (!keys.contains(arg))
            return reply(false, QStringLiteral("key %1: not one of %2").arg(arg, QStringList(keys.keys()).join(QLatin1Char(' '))));
        if (window) { // a user types into the front window; ours may have opened behind another app
            window->raise();
            window->requestActivate();
        }
        QKeyEvent press(QEvent::KeyPress, keys.value(arg), Qt::NoModifier), release(QEvent::KeyRelease, keys.value(arg), Qt::NoModifier);
        QCoreApplication::sendEvent(window, &press);
        QCoreApplication::sendEvent(window, &release);
        reply(true, QStringLiteral("key %1 (focus: %2, player: %3)").arg(arg, focusOf(window), mode()));
    } else if (name == QLatin1String("open") && sync) { // as if pasted in the link field
        sync->openVideo(arg);
        reply(true, QStringLiteral("open %1").arg(arg));
    } else if (name == QLatin1String("section")) { // a tab in the header (discover, movies, series, iptv, favorites, ...)
        QMetaObject::invokeMethod(root, "openSection", QVariant(arg));
        reply(true, QStringLiteral("section %1").arg(root->property("section").toString()));
    } else if (name == QLatin1String("title")) { // movie/<id> or tv/<id>: its page in the library
        QObject *library = root->findChild<QObject *>(QStringLiteral("library"));
        if (!library || !arg.contains(QLatin1Char('/')))
            return reply(false, QStringLiteral("title %1: give movie/<id> or tv/<id>").arg(arg));
        QMetaObject::invokeMethod(library, "openTitle", QVariant(arg.section('/', 0, 0)), QVariant(arg.section('/', 1).toInt()));
        reply(true, QStringLiteral("title %1").arg(arg));
#ifdef CINEVALE_IPTV
    } else if (name == QLatin1String("channel") && view) { // an IPTV channel's default stream, once the list is in
        IptvClient::instance()->load();
        auto *poll = new QTimer(root);
        QObject::connect(poll, &QTimer::timeout, root, [root, view, arg, poll, reply] {
            const QString status = IptvClient::instance()->status();
            if (status != QLatin1String("ready") && status != QLatin1String("error"))
                return;
            poll->deleteLater();
            if (status == QLatin1String("error"))
                return reply(false, QStringLiteral("channel %1: the channel list couldn't be loaded").arg(arg));
            QMetaObject::invokeMethod(view, "playChannel", QVariant(arg), QVariant(IptvClient::instance()->bestStream(arg)));
            root->setProperty("showPlayer", true);
            reply(true, QStringLiteral("channel %1 (opening)").arg(arg));
        });
        poll->start(200);
#endif
    } else if (name == QLatin1String("stream") && view && player) { // switch the open channel's stream, as its menu does
        QMetaObject::invokeMethod(view, "playChannel", QVariant(player->channelId()), QVariant(arg.toInt()));
        reply(true, QStringLiteral("stream %1").arg(arg));
    } else if ((name == QLatin1String("live") || name == QLatin1String("golive")) && view && player) { // the LIVE mark; or click it
        if (name == QLatin1String("golive"))
            QMetaObject::invokeMethod(view, "goLive");
        reply(true, QStringLiteral("%1: pos %2 dur %3 paused %4 | behind %5 atLive %6").arg(name).arg(player->position(), 0, 'f', 1)
                        .arg(player->duration(), 0, 'f', 1).arg(player->paused()).arg(view->property("behindLive").toDouble(), 0, 'f', 1)
                        .arg(view->property("atLive").toBool()));
    } else if (name == QLatin1String("player")) { // the full player, as picking something to watch opens it
        root->setProperty("showPlayer", true);
        reply(true, QStringLiteral("player"));
    } else if (name == QLatin1String("shot")) {
        const bool saved = window && !arg.isEmpty() && window->grabWindow().save(arg);
        reply(saved, QStringLiteral("shot %1 %2").arg(arg, saved ? QStringLiteral("saved") : QStringLiteral("failed")));
    } else if (name == QLatin1String("quit")) {
        reply(true, QStringLiteral("quit"));
        QTimer::singleShot(0, qApp, &QCoreApplication::quit);
    } else if (name == QLatin1String("close")) { // as the window's close button: the app may ask first (casting)
        reply(window != nullptr, QStringLiteral("close"));
        if (window)
            QTimer::singleShot(0, window, &QWindow::close);
    } else if (name == QLatin1String("tray")) { // the tray's menu as it is now ("(...)" for a status line), or press an item by its text
        QObject *tray = root->findChild<QObject *>(QStringLiteral("tray"));
        QVariant out;
        if (!tray)
            return reply(false, QStringLiteral("tray: not loaded"));
        if (arg.isEmpty()) {
            QMetaObject::invokeMethod(tray, "entries", Q_RETURN_ARG(QVariant, out));
            return reply(true, QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(out.toStringList())).toJson(QJsonDocument::Compact)));
        }
        QMetaObject::invokeMethod(tray, "trigger", Q_RETURN_ARG(QVariant, out), QVariant(arg));
        reply(out.toBool(), out.toBool() ? QStringLiteral("tray %1").arg(arg) : QStringLiteral("tray: no item \"%1\" (tray lists them)").arg(arg));
    } else if (name == QLatin1String("play") && sync) { // playback, through the room's controller as the buttons go
        sync->play();
        reply(true, QStringLiteral("play"));
    } else if (name == QLatin1String("pause") && sync) {
        sync->pause();
        reply(true, QStringLiteral("pause"));
    } else if (name == QLatin1String("toggle") && sync) {
        sync->playing() ? sync->pause() : sync->play();
        reply(true, sync->playing() ? QStringLiteral("playing") : QStringLiteral("paused"));
    } else if ((name == QLatin1String("seek") || name == QLatin1String("skip")) && sync && player) { // seconds; skip: from here
        if (view && view->property("live").toBool()) { // as on screen: live TV skips within its minute, seeks no further
            if (name == QLatin1String("seek"))
                return reply(false, QStringLiteral("seek: live TV can't seek; skip=<±s> moves within its last minute, golive jumps to live"));
            QMetaObject::invokeMethod(view, "skip", Q_ARG(QVariant, arg.toDouble()));
            return reply(true, QStringLiteral("skip %1 (live: within its last minute)").arg(arg));
        }
        const double to = name == QLatin1String("skip") ? player->position() + arg.toDouble() : arg.toDouble();
        sync->seek(qBound(0.0, to, player->duration() > 0 ? player->duration() : qMax(0.0, to))); // max never below min
        reply(true, QStringLiteral("seek %1").arg(to, 0, 'f', 1));
    } else if (name == QLatin1String("record") && player) { // on, off, or a toggle
        const bool on = arg == QLatin1String("on") || (arg.isEmpty() && !player->recording());
        if (!on)
            return player->stopRecording(), reply(true, QStringLiteral("not recording"));
        if (const QString why = player->startRecording(); !why.isEmpty())
            return reply(false, QStringLiteral("record: ") + why);
        reply(true, QStringLiteral("recording"));
    } else if (name == QLatin1String("rate") && sync) {
        sync->setRate(arg.toDouble());
        reply(true, QStringLiteral("rate %1").arg(arg));
    } else if (name == QLatin1String("volume") && player) { // 0-100
        player->setVolume(arg.toDouble());
        reply(true, QStringLiteral("volume %1").arg(player->volume()));
    } else if (name == QLatin1String("mute") && player) { // on, off, or toggle with nothing
        player->setMuted(arg.isEmpty() ? !player->muted() : arg == QLatin1String("on"));
        reply(true, player->muted() ? QStringLiteral("muted") : QStringLiteral("unmuted"));
    } else if ((name == QLatin1String("aspect") || name == QLatin1String("crop")) && player) { // e.g. 16:9, or "" for the source's
        name == QLatin1String("aspect") ? player->setAspect(arg) : player->setCrop(arg);
        reply(true, QStringLiteral("%1 %2").arg(name, arg.isEmpty() ? QStringLiteral("off") : arg));
    } else if (name == QLatin1String("fill") && player) {
        player->setFill(arg != QLatin1String("off"));
        reply(true, QStringLiteral("fill %1").arg(arg != QLatin1String("off") ? QStringLiteral("on") : QStringLiteral("off")));
    } else if (name == QLatin1String("quality") && player) { // a web video's height, e.g. 720
        player->setQuality(arg.toInt());
        reply(true, QStringLiteral("quality %1").arg(arg));
    } else if (name == QLatin1String("tracks") && player) { // audio and subtitle tracks: [{ id, type, label, selected }]
        reply(true, QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(player->tracks())).toJson(QJsonDocument::Compact)));
    } else if ((name == QLatin1String("audio") || name == QLatin1String("sub")) && player) { // a track's id; sub=0 turns them off
        player->setTrack(name, arg.toInt());
        reply(true, QStringLiteral("%1 %2").arg(name, arg));
    } else if (name == QLatin1String("subfile") && player) { // a subtitle file from this computer
        player->addSubtitle(QUrl::fromLocalFile(arg));
        reply(true, QStringLiteral("subfile %1").arg(arg));
    } else if (name == QLatin1String("file") && player) { // a video from this computer, as the Open dialog does
        if (!QFileInfo(arg).isFile())
            return reply(false, QStringLiteral("file %1: no such file").arg(arg));
        player->load(QUrl::fromLocalFile(arg));
        root->setProperty("showPlayer", true);
        reply(true, QStringLiteral("file %1 (opening)").arg(arg));
    } else if (name == QLatin1String("stop") && player) { // close what plays, as the small player's x
        player->stop();
        reply(true, QStringLiteral("stopped"));
    } else if (name == QLatin1String("fullscreen")) { // on, off, or toggle with nothing
        root->setProperty("fullscreen", arg.isEmpty() ? !root->property("fullscreen").toBool() : arg == QLatin1String("on"));
        reply(true, QStringLiteral("fullscreen %1").arg(root->property("fullscreen").toBool()));
    } else if (name == QLatin1String("size") && window) { // the window's size, e.g. 1024x640 (no longer maximised)
        const int w = arg.section(QLatin1Char('x'), 0, 0).toInt(), h = arg.section(QLatin1Char('x'), 1).toInt();
        if (w < 200 || h < 200)
            return reply(false, QStringLiteral("size: give <width>x<height>, e.g. 1024x640"));
        window->showNormal();
        window->resize(w, h);
        reply(true, QStringLiteral("size %1x%2 at %3,%4").arg(window->width()).arg(window->height()).arg(window->x()).arg(window->y()));
    } else if (name == QLatin1String("back")) { // as Esc: out of full screen, the player, a title page...
        QMetaObject::invokeMethod(root, "back");
        reply(true, QStringLiteral("back (player: %1, section: %2)").arg(mode(), root->property("section").toString()));
    } else if (name == QLatin1String("search")) { // the header's search, for the current section ("" clears it)
        QObject *field = root->findChild<QObject *>(QStringLiteral("searchField"));
        if (!field)
            return reply(false, QStringLiteral("search: not in this build"));
        root->setProperty("showPlayer", false);
        field->setProperty("text", arg);
        reply(true, QStringLiteral("search \"%1\" in %2").arg(arg, root->property("section").toString()));
    } else if (name == QLatin1String("category")) { // the header's category: a TMDB genre id, an iptv-org category, "" for all
        QMetaObject::invokeMethod(root, "setCategory", QVariant(arg));
        reply(true, QStringLiteral("category %1").arg(arg.isEmpty() ? QStringLiteral("all") : arg));
    } else if (name == QLatin1String("trailer")) { // the open title page's Watch trailer
        QObject *page = root->findChild<QObject *>(QStringLiteral("titlePage"));
        if (!page)
            return reply(false, QStringLiteral("trailer: no title page open"));
        QMetaObject::invokeMethod(page, "watchTrailer");
        reply(true, QStringLiteral("trailer"));
#ifdef CINEVALE_LIBRARY
    } else if (name == QLatin1String("favorite")) { // star or unstar: movie/<id>, tv/<id>, channel/<id>; alone: what's showing
        auto *favorites = qmlEngine(root) ? qmlEngine(root)->singletonInstance<Favorites *>("Cinevale", "Favorites") : nullptr;
        if (!favorites)
            return reply(false, QStringLiteral("favorite: not in this build"));
        QString kind = arg.section('/', 0, 0), id = arg.section('/', 1);
        QObject *page = root->findChild<QObject *>(QStringLiteral("titlePage"));
        if (arg.isEmpty() && player && !player->channelId().isEmpty() && mode() == QLatin1String("full")) {
            kind = QStringLiteral("channel");
            id = player->channelId();
        } else if (arg.isEmpty() && page) {
            kind = page->property("mediaType").toString();
            id = QString::number(page->property("tmdbId").toInt());
        }
        if (kind.isEmpty() || id.isEmpty())
            return reply(false, QStringLiteral("favorite: give movie/<id>, tv/<id> or channel/<id>, or open one"));
        QVariantMap info; // what the Favourites page shows of it, as the star buttons save it
#ifdef CINEVALE_IPTV
        if (kind == QLatin1String("channel"))
            info = IptvClient::instance()->channel(id);
        else
#endif
        if (page && page->property("tmdbId").toInt() == id.toInt())
            info = page->property("details").toMap();
        favorites->toggle(kind, id, info);
        reply(true, QStringLiteral("favorite %1/%2 %3").arg(kind, id, favorites->has(kind, id) ? QStringLiteral("added") : QStringLiteral("removed")));
#ifdef CINEVALE_AVAILABLE
    } else if (name == QLatin1String("link") || name == QLatin1String("links")) {
        auto *links = qmlEngine(root) ? qmlEngine(root)->singletonInstance<MediaLinks *>("Cinevale", "MediaLinks") : nullptr;
        if (!links)
            return reply(false, QStringLiteral("%1: not in this build").arg(name));
        if (name == QLatin1String("links")) // linked titles, newest first
            return reply(true, QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(links->titles())).toJson(QJsonDocument::Compact)));
        // link=<path>: a file (a series' episode read from its name) or a series' folder, to the open title page, as
        // its link button does
        QObject *page = nullptr; // the one showing: pages under it stay in the stack
        for (QObject *p : root->findChildren<QObject *>(QStringLiteral("titlePage")))
            if (p->property("visible").toBool())
                page = p;
        if (!page || page->property("details").isNull())
            return reply(false, QStringLiteral("link: open a title page first"));
        const QString kind = page->property("mediaType").toString();
        const int id = page->property("tmdbId").toInt();
        const QVariantMap info = page->property("details").toMap();
        if (QFileInfo(arg).isDir()) {
            if (kind != QLatin1String("tv"))
                return reply(false, QStringLiteral("link: a folder is for a series"));
            const QVariantMap r = links->linkFolder(id, QUrl::fromLocalFile(arg), info);
            return reply(true, QStringLiteral("link %1 linked, %2 unmatched").arg(r.value("linked").toInt()).arg(r.value("unmatched").toInt()));
        }
        const QString error = links->link(kind, id, QUrl::fromLocalFile(arg), info);
        reply(error.isEmpty(), error.isEmpty() ? QStringLiteral("link %1/%2").arg(kind).arg(id) : QStringLiteral("link: ") + error);
#endif
#ifdef CINEVALE_VOA
    } else if (name == QLatin1String("voa") || name == QLatin1String("releases") || name == QLatin1String("indexers")
               || name == QLatin1String("imports")) {
        auto *voa = qmlEngine(root) ? qmlEngine(root)->singletonInstance<Indexers *>("Cinevale", "Indexers") : nullptr;
        if (!voa)
            return reply(false, QStringLiteral("%1: not in this build").arg(name));
        if (name == QLatin1String("indexers")) // the manager's indexers as VOA sees them (setup is Settings', so not here)
            return reply(true, QString::fromUtf8(QJsonDocument(QJsonObject{
                {"configured", voa->configured()}, {"manager", voa->manager()}, {"problem", voa->problem()},
                {"list", QJsonArray::fromVariantList(voa->list())}, {"automation", voa->automation()},
#ifdef CINEVALE_USENET
                {"usenet", voa->usenetClient()}, {"usenetProblem", voa->usenetProblem()},
#endif
                {"titles", QJsonArray::fromVariantList(voa->titles())}}).toJson(QJsonDocument::Compact)));
        if (name == QLatin1String("imports")) // what was grabbed and how its import went, newest first
            return reply(true, QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(voa->imports())).toJson(QJsonDocument::Compact)));
        if (name == QLatin1String("releases")) // the last search: still waiting on, failed, and the releases best first
            return reply(true, QString::fromUtf8(QJsonDocument(QJsonObject{
                {"pending", voa->pending()}, {"failures", QJsonArray::fromStringList(voa->failures())},
                {"results", QJsonArray::fromVariantList(voa->results())}}).toJson(QJsonDocument::Compact)));
        // voa=movie:<tmdb id>|<imdb id>|<title>|<year>[|<alias>;<alias>...],
        // voa=episode:<tmdb id>|<tvdb id>|<title>|<season>|<episode or -1>[|<alias>;...], voa=grab:<key>
        const QString verb = arg.section(QLatin1Char(':'), 0, 0);
        const QStringList a = arg.section(QLatin1Char(':'), 1).split(QLatin1Char('|'));
        if (verb == QLatin1String("movie") && (a.size() == 4 || a.size() == 5))
            voa->searchMovie(a[0].toInt(), a[1], a[2], a[3].toInt(), a.value(4).split(QLatin1Char(';'), Qt::SkipEmptyParts));
        else if (verb == QLatin1String("episode") && (a.size() == 5 || a.size() == 6))
            voa->searchEpisode(a[0].toInt(), a[1].toInt(), a[2], a[3].toInt(), a[4].toInt(),
                               a.value(5).split(QLatin1Char(';'), Qt::SkipEmptyParts));
        else if (verb == QLatin1String("rss"))
            return voa->rssSync(), reply(true, QStringLiteral("voa rss"));
        else if (verb == QLatin1String("availability") && a.size() == 1) // availability:<tmdb id>: a movie's, and whether reached
            return reply(true, voa->availabilityOf(a[0]) + (voa->released(a[0]) ? QStringLiteral(" released") : QStringLiteral(" waiting")));
        else if (verb == QLatin1String("availability") && a.size() == 2) // availability:<tmdb id>|announced|cinemas|released
            return voa->setAvailability(a[0], a[1]), reply(true, QStringLiteral("voa availability"));
        else if (verb == QLatin1String("episodes") && a.size() == 1) // episodes:<tmdb id>: which of a series' it wants
            return reply(true, voa->episodesOf(a[0]));
        else if (verb == QLatin1String("episodes") && a.size() == 2) // episodes:<tmdb id>|all|latest|future
            return voa->setEpisodes(a[0], a[1]), reply(true, QStringLiteral("voa episodes"));
#ifdef CINEVALE_REQUESTS
        else if (verb == QLatin1String("requests")) // what was requested, newest first, each with its state and progress
            return reply(true, QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(voa->requests())).toJson(QJsonDocument::Compact)));
        else if (verb == QLatin1String("request") && (a.size() == 4 || a.size() == 5)) // request:<kind>|<tmdb>|<title>|<year>[|all|latest|future]
            return voa->request(a[0], a[1], {{a[0] == QLatin1String("movie") ? "title" : "name", a[2]},
                                             {a[0] == QLatin1String("movie") ? "release_date" : "first_air_date", a[3] + QStringLiteral("-01-01")}},
                                a.value(4, QStringLiteral("all"))),
                   reply(true, QStringLiteral("voa requested"));
        else if (verb == QLatin1String("unrequest") && a.size() == 2) // unrequest:<kind>|<tmdb>: cancel it
            return voa->cancelRequest(a[0], a[1]), reply(true, QStringLiteral("voa unrequested"));
#endif
        else if (verb == QLatin1String("seasons") && a.size() == 1) // seasons:<tmdb id>: a series' seasons and episodes, switches, status
            return reply(true, QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(voa->seasonsOf(a[0]))).toJson(QJsonDocument::Compact)));
        else if (verb == QLatin1String("season") && a.size() == 3) // season:<tmdb id>|<season>|on|off
            return voa->setSeasonMonitored(a[0], a[1].toInt(), a[2] == QLatin1String("on")), reply(true, QStringLiteral("voa season"));
        else if (verb == QLatin1String("episodeon") && a.size() == 4) // episodeon:<tmdb id>|<season>|<episode>|on|off
            return voa->setEpisodeMonitored(a[0], a[1].toInt(), a[2].toInt(), a[3] == QLatin1String("on")), reply(true, QStringLiteral("voa episode"));
        else if (verb == QLatin1String("files") && a.size() == 2) // files:<kind>|<tmdb id>: its files with quality and size
            return reply(true, QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(voa->filesOf(a[0], a[1]))).toJson(QJsonDocument::Compact)));
        else if (verb == QLatin1String("history") && a.size() == 2) // history:<kind>|<tmdb id>: its grabs and imports, newest first
            return reply(true, QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(voa->historyOf(a[0], a[1]))).toJson(QJsonDocument::Compact)));
        else if (verb == QLatin1String("unblock") && a.size() == 1) // unblock:<release>
            return voa->unblock(a[0]), reply(true, QStringLiteral("voa unblocked"));
        else if (verb == QLatin1String("overview")) // every title's card status: monitored, waiting, quality, have, aired
            return reply(true, QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(voa->overview())).toJson(QJsonDocument::Compact)));
        else if (verb == QLatin1String("wanted")) // what's missing or below its cutoff, across the library
            return reply(true, QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(voa->wanted())).toJson(QJsonDocument::Compact)));
        else if (verb == QLatin1String("calendar")) // what airs or comes out in the next 30 days (prepareCalendar first)
            return voa->prepareCalendar(), reply(true, QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(voa->calendar(30))).toJson(QJsonDocument::Compact)));
        else if (verb == QLatin1String("searchall")) // search every monitored title missing something, 20 s apart
            return voa->searchAllMissing(), reply(true, QStringLiteral("voa searching all (%1 left)").arg(voa->searchAllLeft()));
        else if (verb == QLatin1String("backlog")) // one backlog step: the title searched longest ago
            return voa->backlogStep(), reply(true, QStringLiteral("voa backlog"));
        else if (verb == QLatin1String("add") && a.size() == 4) // add:<kind>|<tmdb id>|<title>|<year>, as the page's add field does
            return voa->add(a[0], a[1], {{a[0] == QLatin1String("movie") ? "title" : "name", a[2]},
                                         {a[0] == QLatin1String("movie") ? "release_date" : "first_air_date", a[3] + QStringLiteral("-01-01")}}),
                   reply(true, QStringLiteral("voa added"));
        else if (verb == QLatin1String("monitor") && a.size() == 3) // monitor:<kind>|<tmdb id>|on|off
            return voa->setMonitored(a[0], a[1], a[2] == QLatin1String("on")), reply(true, QStringLiteral("voa monitor"));
        else if (verb == QLatin1String("anime") && a.size() == 1) // anime:<tmdb id>: is that series anime (guessed or set)
            return reply(true, voa->isAnime(a[0]) ? QStringLiteral("anime") : QStringLiteral("not anime"));
        else if (verb == QLatin1String("anime") && a.size() == 2) // anime:<tmdb id>|on|off
            return voa->setAnime(a[0], a[1] == QLatin1String("on")), reply(true, QStringLiteral("voa anime"));
        else if (verb == QLatin1String("names") && a.size() == 3) // names:<kind>|<tmdb id>|<name>;<name>: other names releases use
            return voa->setOtherNames(a[0], a[1], QString(a[2]).replace(QLatin1Char(';'), QLatin1Char('\n'))), reply(true, QStringLiteral("voa names"));
        else if (verb == QLatin1String("missing") && a.size() == 2) // missing:<kind>|<tmdb id>: search for what it wants now
            return voa->searchMissing(a[0], a[1]), reply(true, QStringLiteral("voa missing"));
        else if (verb == QLatin1String("scan") && a.size() == 1) // the library folder, as the page's scan reads it
            return reply(true, QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(voa->scan(a[0]))).toJson(QJsonDocument::Compact)));
        else if (verb == QLatin1String("grab") && a.size() == 1) {
            const QString error = voa->grab(a[0]);
            return reply(error.isEmpty(), error.isEmpty() ? QStringLiteral("voa grabbing") : QStringLiteral("voa: ") + error);
        } else
            return reply(false, QStringLiteral("voa: movie:<tmdb>|<imdb>|<title>|<year>, episode:<tmdb>|<tvdb>|<title>|<season>|<episode>, or grab:<key>"));
        reply(true, QStringLiteral("voa searching"));
#endif
#if defined(CINEVALE_AVAILABLE) && defined(CINEVALE_DOWNLOADS)
    } else if (name == QLatin1String("share")) {
        // share=offer:<kind>|<tmdb>|<season>|<episode> (Sharing::offerFor: what the link menu shares or copies),
        // copy:<the same> (the magnet, read back from the clipboard), room:<the same>|<title> (shared to the room, as
        // the link menu's Share to the room does), download:<offer JSON> (an offer taken without VOA), grab:<offer JSON>
        // (taken through VOA, in builds with it): as the room's offer card does
        auto *sharing = qmlEngine(root) ? qmlEngine(root)->singletonInstance<Sharing *>("Cinevale", "Sharing") : nullptr;
        if (!sharing)
            return reply(false, QStringLiteral("share: not in this build"));
        const QString verb = arg.section(QLatin1Char(':'), 0, 0), rest = arg.section(QLatin1Char(':'), 1);
        if (verb == QLatin1String("offer") || verb == QLatin1String("copy") || verb == QLatin1String("room")) {
            const QStringList a = rest.split(QLatin1Char('|'));
            if (a.size() != (verb == QLatin1String("room") ? 5 : 4))
                return reply(false, QStringLiteral("share: %1:<kind>|<tmdb>|<season>|<episode>%2").arg(verb, verb == QLatin1String("room") ? QStringLiteral("|<title>") : QString()));
            QVariantMap offer = sharing->offerFor(a[0], a[1].toInt(), a[2].toInt(), a[3].toInt());
            if (verb == QLatin1String("room")) {
                QObject *room = root->property("p2p").value<QObject *>();
                if (!room)
                    return reply(false, QStringLiteral("share: no rooms in this build"));
                if (offer.isEmpty())
                    return reply(false, QStringLiteral("share: nothing to share (no torrent behind that title's files)"));
                offer.insert("title", a[4]);
                QString why;
                QMetaObject::invokeMethod(room, "share", Q_RETURN_ARG(QString, why), Q_ARG(QVariantMap, offer));
                return reply(why.isEmpty(), why.isEmpty() ? QStringLiteral("shared with the room") : QStringLiteral("share: ") + why);
            }
            if (verb == QLatin1String("offer"))
                return reply(true, QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(offer)).toJson(QJsonDocument::Compact)));
            if (offer.isEmpty())
                return reply(false, QStringLiteral("share: nothing to copy (no torrent behind that title's files)"));
            const QString error = sharing->copyMagnet(offer);
            return reply(error.isEmpty(), error.isEmpty() ? QGuiApplication::clipboard()->text() : QStringLiteral("share: ") + error);
        }
        const QVariantMap offer = QJsonDocument::fromJson(rest.toUtf8()).object().toVariantMap();
        if (verb == QLatin1String("download")) {
            const QString error = sharing->download(offer);
            return reply(error.isEmpty(), error.isEmpty() ? QStringLiteral("share downloading") : QStringLiteral("share: ") + error);
        }
#ifdef CINEVALE_VOA
        if (verb == QLatin1String("grab")) {
            auto *voa = qmlEngine(root)->singletonInstance<Indexers *>("Cinevale", "Indexers");
            const QString error = voa ? voa->grabShared(offer) : QStringLiteral("VOA isn't there");
            return reply(error.isEmpty(), error.isEmpty() ? QStringLiteral("share grabbed") : QStringLiteral("share: ") + error);
        }
#endif
        return reply(false, QStringLiteral("share: offer:, copy:, download: or grab:"));
#endif
#ifdef CINEVALE_DOWNLOADS
    } else if (name == QLatin1String("torrents") || name == QLatin1String("torrent")) {
        auto *downloads = qmlEngine(root) ? qmlEngine(root)->singletonInstance<Downloads *>("Cinevale", "Downloads") : nullptr;
        if (!downloads)
            return reply(false, QStringLiteral("%1: not in this build").arg(name));
        if (name == QLatin1String("torrents")) // the queue, newest first, with the client and its problem if any
            return reply(true, QString::fromUtf8(QJsonDocument(QJsonObject{
                {"client", downloads->client()}, {"problem", downloads->problem()},
                {"items", QJsonArray::fromVariantList(downloads->items())}}).toJson(QJsonDocument::Compact)));
        // torrent=add:<magnet or .torrent path>, pause:<id>, resume:<id>, remove:<id>[:delete], stream:<id>|<file size>
        // (that file opened in the player while it downloads, as a room member's player opens the host's title)
        const QString verb = arg.section(QLatin1Char(':'), 0, 0), rest = arg.section(QLatin1Char(':'), 1);
        if (verb == QLatin1String("add")) {
            const QString error = downloads->add(rest);
            return reply(error.isEmpty(), error.isEmpty() ? QStringLiteral("torrent added") : QStringLiteral("torrent: ") + error);
        }
        if (verb == QLatin1String("stream")) {
            if (!player)
                return reply(false, QStringLiteral("torrent: no player"));
            const QVariantMap stream = downloads->stream(rest.section(QLatin1Char('|'), 0, 0), rest.section(QLatin1Char('|'), 1).toLongLong());
            if (stream.contains("error"))
                return reply(false, QStringLiteral("torrent: %1%2").arg(stream.value("error").toString(),
                                                                      stream.value("later").toBool() ? QStringLiteral(" (later)") : QString()));
            player->load(QUrl(stream.value("url").toString()));
            root->setProperty("showPlayer", true);
            return reply(true, QStringLiteral("torrent streaming %1").arg(stream.value("name").toString()));
        }
        const QString id = rest.section(QLatin1Char(':'), 0, 0);
        if (verb == QLatin1String("pause"))
            downloads->pause(id);
        else if (verb == QLatin1String("resume"))
            downloads->resume(id);
        else if (verb == QLatin1String("remove"))
            downloads->remove(id, rest.section(QLatin1Char(':'), 1) == QLatin1String("delete"));
        else
            return reply(false, QStringLiteral("torrent: add:, pause:, resume:, remove: or stream:"));
        reply(true, QStringLiteral("torrent %1 %2").arg(verb, id));
#endif
    } else if (name == QLatin1String("favorites")) { // what's starred, newest first
        auto *favorites = qmlEngine(root) ? qmlEngine(root)->singletonInstance<Favorites *>("Cinevale", "Favorites") : nullptr;
        if (!favorites)
            return reply(false, QStringLiteral("favorites: not in this build"));
        reply(true, QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(favorites->items())).toJson(QJsonDocument::Compact)));
#endif
#ifdef CINEVALE_IPTV
    } else if (name == QLatin1String("channels")) { // IPTV channels anywhere whose name has this text (at most 50)
        IptvClient::instance()->load(); // once per run; an empty answer must mean none, not "not loaded yet"
        if (IptvClient::instance()->status() != QLatin1String("ready"))
            return reply(false, QStringLiteral("channels: the channel list is still loading (%1); ask again in a moment")
                                    .arg(IptvClient::instance()->status()));
        reply(true, QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(IptvClient::instance()->find(arg, true, 50))).toJson(QJsonDocument::Compact)));
    } else if (name == QLatin1String("country")) { // the IPTV screen's country, e.g. IN
        IptvClient::instance()->setCountry(arg.toUpper());
        reply(true, QStringLiteral("country %1").arg(IptvClient::instance()->country()));
    } else if (name == QLatin1String("showall")) { // the IPTV screen's "Show all channels": on or off
        QObject *iptv = root->findChild<QObject *>(QStringLiteral("iptvScreen"));
        if (!iptv)
            return reply(false, QStringLiteral("showall: open the IPTV tab first"));
        iptv->setProperty("showAll", arg != QLatin1String("off"));
        reply(true, QStringLiteral("showall %1").arg(iptv->property("showAll").toBool()));
#endif
#ifdef CINEVALE_ROOMS
    } else if (name == QLatin1String("room") || name == QLatin1String("peers")) {
        auto *p2p = root->findChild<P2PBridge *>();
        if (!p2p)
            return reply(false, QStringLiteral("%1: no rooms in this build").arg(name));
        if (name == QLatin1String("peers")) // who's in the room: [{ id, name, ... }]
            return reply(true, QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(p2p->peers())).toJson(QJsonDocument::Compact)));
        // As the room panel does: room=create[:host|all|free], join:<code>, leave, chat:<text>, approve:<id>, deny:<id>,
        // kick:<id>, host:<id>, end, newcode, close, sync, panel:on|off
        const QString verb = arg.section(':', 0, 0), rest = arg.section(':', 1);
        if (verb == QLatin1String("create")) p2p->create(true, rest.isEmpty() ? QStringLiteral("host") : rest);
        else if (verb == QLatin1String("join")) p2p->join(rest);
        else if (verb == QLatin1String("leave")) p2p->leave();
        else if (verb == QLatin1String("chat")) p2p->sendChat(rest);
        else if (verb == QLatin1String("approve") || verb == QLatin1String("deny")) p2p->approve(rest, verb == QLatin1String("approve"));
        else if (verb == QLatin1String("kick")) p2p->kick(rest);
        else if (verb == QLatin1String("host")) p2p->makeHost(rest);
        else if (verb == QLatin1String("end")) p2p->endRoom();
        else if (verb == QLatin1String("newcode")) p2p->newCode();
        else if (verb == QLatin1String("close")) p2p->closeInvites();
        else if (verb == QLatin1String("sync") && sync) sync->syncToHost();
        else if (verb == QLatin1String("panel")) root->setProperty("roomOpen", rest != QLatin1String("off"));
        else return reply(false, QStringLiteral("room=%1: create[:host|all|free], join:<code>, leave, chat:<text>, approve:<id>, deny:<id>, kick:<id>, host:<id>, end, newcode, close, sync, panel:on|off").arg(verb));
        reply(true, QStringLiteral("room %1 (state: %2)").arg(verb, p2p->state()));
#endif
#ifdef CINEVALE_CAST
    } else if (name == QLatin1String("cast")) { // cast: the TVs found so far (searching starts, and keeps on)
        auto *cast = qmlEngine(root) ? qmlEngine(root)->singletonInstance<CastSession *>("Cinevale", "CastSession") : nullptr;
        if (!cast)
            return reply(false, QStringLiteral("cast: not in this build"));
        cast->setSearching(true);
        // cast: the TVs; cast=to:<id> use one; cast=file:<path> play a file on it; cast=play|pause|stop|state;
        // cast=seek:<s>; cast=volume:<0-100>. file: takes |start=<s>, |audio=<stream>, |subs=<file> or |subs=#<stream>
        const QString verb = arg.section(QLatin1Char(':'), 0, 0), rest = arg.section(QLatin1Char(':'), 1);
        if (arg.isEmpty())
            return reply(true, QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(cast->devices())).toJson(QJsonDocument::Compact)));
        if (verb == QLatin1String("to")) { if (!cast->start(rest)) return reply(false, QStringLiteral("cast: no TV with that id (cast lists them)")); }
        else if (verb == QLatin1String("file")) { // file:<path>[|start=<s>][|audio=<stream>][|subs=<file>|subs=#<stream>]
            const QStringList parts = rest.split(QLatin1Char('|'));
            double start = 0;
            int audio = -1, subStream = -1;
            QString subFile;
            for (const QString &o : parts.mid(1)) {
                const QString k = o.section(QLatin1Char('='), 0, 0), v = o.section(QLatin1Char('='), 1);
                if (k == QLatin1String("start")) start = v.toDouble();
                else if (k == QLatin1String("audio")) audio = v.toInt();
                else if (k == QLatin1String("subs") && v.startsWith(QLatin1Char('#'))) subStream = v.mid(1).toInt();
                else if (k == QLatin1String("subs")) subFile = v;
            }
            if (const QString why = cast->playFile(parts[0], QFileInfo(parts[0]).completeBaseName(), start, audio, subFile, subStream); !why.isEmpty())
                return reply(false, QStringLiteral("cast: ") + why);
        }
        else if (verb == QLatin1String("play")) cast->play();
        else if (verb == QLatin1String("pause")) cast->pause();
        else if (verb == QLatin1String("seek")) cast->seek(rest.toDouble());
        else if (verb == QLatin1String("volume")) cast->setVolume(rest.toDouble());
        else if (verb == QLatin1String("stop")) cast->stop();
        else if (verb != QLatin1String("state")) return reply(false, QStringLiteral("cast=%1: to:<id>, file:<path>, play, pause, seek:<s>, volume:<0-100>, stop, state").arg(verb));
        reply(true, QString::fromUtf8(QJsonDocument(QJsonObject{{"device", cast->deviceName()}, {"state", cast->state()}, {"error", cast->error()}, {"note", cast->note()},
            {"position", cast->position()}, {"duration", cast->duration()}, {"volume", cast->volume()}}).toJson(QJsonDocument::Compact)));
#endif
    } else {
        reply(false, QStringLiteral("unknown command \"%1\". Reading: state, tracks, favorites, channels=<text>, peers, live, shot=<png>. "
                                    "Input: key=, click=, drag=, type=. Playing: open=, file=, channel=, stream=, play, pause, toggle, "
                                    "seek=, skip=, rate=, volume=, mute, audio=, sub=, subfile=, quality=, aspect=, crop=, fill=, golive, "
                                    "stop, fullscreen, size=WxH, player. Library: section=, search=, category=, title=, trailer, favorite[=kind/id], "
                                    "back, country=, showall=. Rooms: room=... Also tray[=<item>], close (as the window's button), quit").arg(name));
    }
}

// The hooks socket: a local socket (not the network) that only this user can open, named cinevale-hooks-<pid>. Its full
// name and a random token are in <home>/hooks.json (only this user can read it) while the app runs. A client sends the
// token as its first line, then one command per line (as act() takes them); each gets one line back, "ok ..." or
// "error ...". skills/hooks/SKILL.md (the cinevale:hooks skill) says how to be such a client.
inline void listen(QObject *root)
{
    auto *server = new QLocalServer(root);
    server->setSocketOptions(QLocalServer::UserAccessOption);
    const QString serverName = QStringLiteral("cinevale-hooks-%1").arg(QCoreApplication::applicationPid());
    const QString file = AppHome::path() + QStringLiteral("/hooks.json");
    auto token = std::make_shared<QByteArray>();

    const auto start = [server, serverName, file, token] {
        if (server->isListening())
            return;
        QLocalServer::removeServer(serverName); // a socket file left by a crashed run with this pid
        if (!server->listen(serverName)) {
            qWarning("hooks: couldn't listen: %s", qPrintable(server->errorString()));
            return;
        }
        QByteArray secret(16, Qt::Uninitialized); // a new token each time: one seen before is no use now
        QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(secret.data()), secret.size() / 4);
        *token = secret.toHex();
        QSaveFile out(file);
        if (!AppHome::ensure() || !out.open(QIODevice::WriteOnly)
            || out.write(QJsonDocument(QJsonObject{{"socket", server->fullServerName()}, {"token", QString::fromLatin1(*token)},
                                                   {"pid", QCoreApplication::applicationPid()}}).toJson()) < 0
            || !out.commit()) {
            qWarning("hooks: couldn't write %s", qPrintable(file));
            server->close();
            return;
        }
        QFile::setPermissions(file, QFile::ReadOwner | QFile::WriteOwner);
        std::fprintf(stderr, "hooks: listening on %s (token in %s)\n", qPrintable(server->fullServerName()), qPrintable(file));
    };
    const auto stop = [server, file, token] {
        if (!server->isListening())
            return;
        server->close();
        token->clear();
        for (QLocalSocket *socket : server->findChildren<QLocalSocket *>()) // whoever is connected goes too
            socket->disconnectFromServer();
        QFile::remove(file);
        std::fprintf(stderr, "hooks: off (Settings)\n");
    };
    // Settings' "Allow hooks" (Main.qml hooksAllowed), which no hook can change. shortcut: checked twice a second
    // rather than through its change signal (this header has no moc for a slot); fine for a switch flipped by hand.
    const auto follow = [root, start, stop] { root->property("hooksAllowed").toBool() ? start() : stop(); };
    follow();
    auto *watch = new QTimer(server);
    QObject::connect(watch, &QTimer::timeout, server, follow);
    watch->start(500);
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, server, [file, server] {
        if (server->isListening())
            QFile::remove(file);
    });

    QObject::connect(server, &QLocalServer::newConnection, server, [root, server, token] {
        while (QLocalSocket *socket = server->nextPendingConnection()) {
            QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            auto authed = std::make_shared<bool>(false);
            QObject::connect(socket, &QLocalSocket::readyRead, socket, [root, socket, token, authed] {
                if (!socket->canReadLine() && socket->bytesAvailable() > 64 * 1024) // a line this long isn't a command
                    return socket->disconnectFromServer();
                while (socket->canReadLine()) {
                    const QByteArray line = socket->readLine().trimmed();
                    if (!*authed) {
                        if (token->isEmpty() || line != *token) {
                            socket->write("error bad token\n");
                            return socket->disconnectFromServer();
                        }
                        *authed = true;
                        socket->write("ok ready\n");
                        continue;
                    }
                    if (line.isEmpty())
                        continue;
                    QPointer<QLocalSocket> to(socket);
                    act(root, QString::fromUtf8(line), [to](bool ok, const QString &text) {
                        if (to)
                            to->write((ok ? "ok " : "error ") + text.toUtf8().replace('\n', ' ') + '\n');
                    });
                }
            });
        }
    });
}

inline void run(QQmlApplicationEngine &engine)
{
    const auto roots = engine.rootObjects();
    if (roots.isEmpty())
        return;
    QObject *root = roots.first();
    auto *player = root->findChild<MpvPlayer *>();
    auto *sync = root->findChild<PlayerControl *>();
    if (!player || !sync)
        return;
#ifdef CINEVALE_ROOMS
    auto *p2p = root->findChild<P2PBridge *>();
    if (!p2p)
        return;
#endif
    const auto env = [](const char *name) { return qEnvironmentVariable(name); };
    listen(root);

    if (const QString grab = env("CINEVALE_GRAB"); !grab.isEmpty()) {
        const int after = env("CINEVALE_GRAB_MS").toInt();
        QTimer::singleShot(after > 0 ? after : 3000, root, [root, grab] {
            auto *window = qobject_cast<QQuickWindow *>(root);
            QCoreApplication::exit(window && window->grabWindow().save(grab) ? 0 : 1);
        });
    }

    const QString createFile = env("CINEVALE_CREATE"), joinFile = env("CINEVALE_JOIN"), script = env("CINEVALE_SCRIPT");
    const bool inRoom = !createFile.isEmpty() || !joinFile.isEmpty();

    if (const QString section = env("CINEVALE_SECTION"); !section.isEmpty())
        root->setProperty("section", section);
    if (const QString tab = env("CINEVALE_SETTINGS_TAB"); !tab.isEmpty()) {
        root->setProperty("showSettings", true);
        if (QObject *settings = root->findChild<QObject *>(QStringLiteral("settingsPage")))
            settings->setProperty("tab", tab);
    }
    if (const QString category = env("CINEVALE_CATEGORY"); !category.isEmpty()) // for the section above
        root->setProperty("categories", QVariantMap{{root->property("section").toString(), category}});

    if (const QString title = env("CINEVALE_TITLE"); !title.isEmpty()) {
        QObject *library = root->findChild<QObject *>(QStringLiteral("library"));
        if (library)
            QTimer::singleShot(500, library, [library, title] {
                QMetaObject::invokeMethod(library, "openTitle", QVariant(title.section('/', 0, 0)), QVariant(title.section('/', 1).toInt()));
            });
        const QString scroll = env("CINEVALE_SCROLL");
        const double px = scroll.section(':', 1, 1).toDouble();
        if (const double at = scroll.section(':', 0, 0).toDouble(); at > 0 && library)
            QTimer::singleShot(int(at * 1000), library, [library, px] {
                if (QObject *page = library->findChild<QObject *>(QStringLiteral("titlePage")))
                    page->setProperty("contentY", page->property("contentY").toDouble() + (px > 0 ? px : 400));
            });
    }

#ifdef CINEVALE_IPTV
    if (const QString channel = env("CINEVALE_PLAY_CHANNEL"); !channel.isEmpty()) {
        // Once the channel list is in (and CINEVALE_PLAY_CHANNEL_MS has passed): its default stream, as Enter would.
        const int after = env("CINEVALE_PLAY_CHANNEL_MS").isEmpty() ? 1000 : env("CINEVALE_PLAY_CHANNEL_MS").toInt();
        QTimer::singleShot(after, root, [root, channel] {
            IptvClient::instance()->load();
            auto *poll = new QTimer(root);
            QObject::connect(poll, &QTimer::timeout, root, [root, channel, poll] {
                if (IptvClient::instance()->status() != QLatin1String("ready"))
                    return;
                poll->deleteLater();
                if (QObject *view = root->findChild<QObject *>(QStringLiteral("playerView")))
                    QMetaObject::invokeMethod(view, "playChannel", QVariant(channel), QVariant(IptvClient::instance()->bestStream(channel)));
                root->setProperty("showPlayer", true);
            });
            poll->start(200);
        });
    }
#endif

    if (const QString after = env("CINEVALE_WATCH_TRAILER"); !after.isEmpty()) {
        QTimer::singleShot(after.toInt() * 1000, root, [root] {
            if (QObject *page = root->findChild<QObject *>(QStringLiteral("titlePage")))
                QMetaObject::invokeMethod(page, "watchTrailer");
        });
    }

    if (const QString id = env("CINEVALE_TRAILER"); !id.isEmpty()) {
        if (QObject *trailer = root->findChild<QObject *>(QStringLiteral("trailer")))
            QTimer::singleShot(500, trailer, [trailer, id] {
                QMetaObject::invokeMethod(trailer, "play", QVariant(id), QVariant(QStringLiteral("Trailer")), QVariant());
            });
    }

    if (const QString link = env("CINEVALE_OPEN_VIDEO"); !link.isEmpty())
        QTimer::singleShot(500, player, [player, link] { player->loadVideo(link); });

    if (const QString link = env("CINEVALE_OPEN_LINK"); !link.isEmpty())
        QTimer::singleShot(500, sync, [sync, link] { sync->openVideo(link); });

    if (const QString open = env("CINEVALE_OPEN"); !open.isEmpty()) {
        // After the first frame: mpv's video output needs the player's renderer, made when it is first drawn.
        QTimer::singleShot(500, player, [player, open] { player->load(QUrl::fromLocalFile(open)); });
        if (!inRoom && script.isEmpty())
            QTimer::singleShot(1500, sync, [sync] { sync->play(); });
    }

#ifdef CINEVALE_ROOMS
    if (!createFile.isEmpty()) {
        const QString media = env("CINEVALE_MEDIA");
        QTimer::singleShot(500, p2p, [p2p, media] { p2p->create(true, media.isEmpty() ? QStringLiteral("host") : media); });
        QObject::connect(p2p, &P2PBridge::joinRequest, p2p, [p2p](const QString &id) { p2p->approve(id, true); });
        QObject::connect(p2p, &P2PBridge::stateChanged, p2p, [p2p, createFile] {
            QFile f(createFile);
            if (!p2p->code().isEmpty() && !f.exists() && f.open(QIODevice::WriteOnly))
                f.write(p2p->code().toUtf8());
        });
    }

    if (!joinFile.isEmpty()) {
        auto *poll = new QTimer(p2p);
        QObject::connect(poll, &QTimer::timeout, p2p, [p2p, joinFile, poll] {
            QFile f(joinFile);
            if (!f.open(QIODevice::ReadOnly))
                return;
            poll->stop();
            p2p->join(QString::fromUtf8(f.readAll()).trimmed());
        });
        poll->start(200);
    }
#endif

    if (!script.isEmpty()) {
        auto start = [script, sync] {
            for (const QString &step : script.split(',')) {
                const double when = step.section(':', 0, 0).toDouble();
                const QString what = step.section(':', 1, -1); // the rest, which may hold a ':' itself (aspect=4:3)
                QTimer::singleShot(int(when * 1000), sync, [sync, what] {
                    std::fprintf(stderr, "step %lld %s\n", QDateTime::currentMSecsSinceEpoch(), qPrintable(what));
                    const QString name = what.section('=', 0, 0);
                    const QString text = what.section('=', 1);
                    const double arg = text.toDouble();
                    if (name == QLatin1String("quit")) QCoreApplication::quit();
                    else if (name == QLatin1String("play")) sync->play();
                    else if (name == QLatin1String("pause")) sync->pause();
                    else if (name == QLatin1String("seek")) sync->seek(arg);
                    else if (name == QLatin1String("rate")) sync->setRate(arg);
                    else if (name == QLatin1String("sync")) sync->syncToHost();
                    else if (name == QLatin1String("video")) sync->openVideo(text);
                    else if (name == QLatin1String("channel")) sync->openChannel(text.section('#', 0, 0), text.section('#', 1).toInt()); // id#stream
                    else if (name == QLatin1String("quality")) sync->player()->setQuality(text.toInt());
                    else if (name == QLatin1String("aspect")) sync->player()->setAspect(text);
                    else if (name == QLatin1String("crop")) sync->player()->setCrop(text);
                });
            }
        };
        QObject::connect(sync->player(), &MpvPlayer::loadedChanged, sync, [sync] { // what opened: the room tests check it
            if (sync->player()->loaded())
                std::fprintf(stderr, "media %lld %s %d\n", QDateTime::currentMSecsSinceEpoch(),
                             qPrintable(sync->player()->channelId()), sync->player()->channelStream());
        });
#ifdef CINEVALE_ROOMS
        if (inRoom) { // from the first peer on, so the steps happen with someone watching
            auto *started = new QObject(p2p);
            QObject::connect(p2p, &P2PBridge::peersChanged, started, [p2p, started, start] {
                if (p2p->peerCount() == 0)
                    return;
                start();
                delete started; // disconnects this
            });
        } else
#endif
        {
            start();
        }
    }

    if (const QString steps = env("CINEVALE_STEPS"); !steps.isEmpty()) {
        for (const QString &step : steps.split(QLatin1Char(','))) {
            const int at = int(step.section(QLatin1Char(':'), 0, 0).toDouble() * 1000);
            const QString what = step.section(QLatin1Char(':'), 1);
            QTimer::singleShot(at, root, [root, what] {
                act(root, what, [](bool ok, const QString &text) {
                    std::printf("step %s%s\n", ok ? "" : "error ", qPrintable(text));
                    std::fflush(stdout);
                });
            });
        }
        QObject::connect(player, &MpvPlayer::loadedChanged, root, [player] {
            if (player->loaded())
                std::printf("step playing \"%s\" live=%d channel=%s\n", qPrintable(player->fileName()), player->live(), qPrintable(player->channelId()));
            std::fflush(stdout);
        });
        QObject::connect(player, &MpvPlayer::errorChanged, root, [player] {
            if (!player->error().isEmpty())
                std::printf("step error %s\n", qPrintable(player->error()));
            std::fflush(stdout);
        });
    }

    if (env("CINEVALE_TRACE") == QLatin1String("1")) {
        player->setMuted(true);
        auto *trace = new QTimer(player);
        QObject::connect(trace, &QTimer::timeout, player, [player] {
            std::fprintf(stderr, "trace %lld %.3f %d\n", QDateTime::currentMSecsSinceEpoch(), player->position(), int(player->paused()));
        });
        trace->start(250);
    }
}

} // namespace DevHooks
