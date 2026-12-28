// A title shared into a room (ShareData.h): what's let through, cleaned, and what's turned away.
#include "ShareData.h"

#include <cstdio>

static int failures = 0;

static void expect(bool ok, const char *what)
{
    if (ok)
        return;
    ++failures;
    std::printf("FAIL %s\n", what);
}

static QJsonObject movie()
{
    return {{"kind", "movie"}, {"id", 10378}, {"season", -1}, {"episode", -1}, {"hash", QString(40, 'a')},
            {"info", QString(40, 'b')}, {"name", "Big Buck Bunny.mkv"}, {"title", "Big Buck Bunny"}, {"size", 276134947}};
}

static QJsonObject with(QJsonObject o, const char *key, const QJsonValue &v)
{
    o.insert(QLatin1String(key), v);
    return o;
}

int main()
{
    const QVariantMap m = ShareData::clean(movie());
    expect(m.value("kind") == "movie" && m.value("id").toLongLong() == 10378 && m.value("info") == QString(40, 'b')
               && m.value("size").toLongLong() == 276134947,
           "a movie comes through");
    QJsonObject ep = movie();
    ep.insert("kind", "tv");
    ep.insert("season", 1);
    ep.insert("episode", 2);
    expect(!ShareData::clean(ep).isEmpty(), "an episode comes through");

    expect(ShareData::clean(with(movie(), "kind", "channel")).isEmpty(), "only movies and series");
    expect(ShareData::clean(with(movie(), "id", 0)).isEmpty() && ShareData::clean(with(movie(), "id", 1.5)).isEmpty()
               && ShareData::clean(with(movie(), "id", "10378")).isEmpty(),
           "a TMDB ID is a positive whole number");
    expect(ShareData::clean(with(movie(), "season", 1)).isEmpty(), "a movie has no season");
    expect(ShareData::clean(with(ep, "episode", -1)).isEmpty(), "an episode has one");
    expect(ShareData::clean(with(movie(), "info", "magnet:?xt=urn:btih:" + QString(40, 'b'))).isEmpty(),
           "a magnet (a URL) instead of an ID is turned away");
    expect(ShareData::clean(with(movie(), "info", QString(40, 'B'))).isEmpty()
               && ShareData::clean(with(movie(), "hash", "../../etc/passwd")).isEmpty(),
           "IDs are 40 lower-case hex digits");
    expect(ShareData::clean(with(movie(), "size", 0)).isEmpty() && ShareData::clean(with(movie(), "size", 1e18)).isEmpty(),
           "a size that's no file's");
    expect(ShareData::clean(with(movie(), "name", "")).isEmpty()
               && ShareData::clean(with(movie(), "name", QString::fromUtf16(u"‮​"))).isEmpty(),
           "a name with nothing to show");
    const QVariantMap rtl = ShareData::clean(with(movie(), "name", QString::fromUtf16(u"evil‮gpj.exe") + QString(400, 'x')));
    expect(!rtl.value("name").toString().contains(QChar(0x202E)) && rtl.value("name").toString().size() <= ShareData::MaxText,
           "the name is cleaned like chat, and capped");
    expect(!ShareData::clean(with(movie(), "path", "/Users/a/Movies/x.mkv")).contains("path"), "nothing extra is kept");
    expect(ShareData::clean(with(movie(), "year", 2008)).value("year").toInt() == 2008 && ShareData::clean(movie()).value("year").toInt() == 0
               && ShareData::clean(with(movie(), "year", "2008; rm")).value("year").toInt() == 0
               && !ShareData::clean(with(movie(), "year", 99999)).isEmpty(),
           "a year if it's one, else none (it never turns an offer away)");

    std::printf(failures ? "share: %d failed\n" : "share: ok\n", failures);
    return failures ? 1 : 0;
}
