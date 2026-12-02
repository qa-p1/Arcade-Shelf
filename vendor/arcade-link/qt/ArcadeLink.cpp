// Arcade Link for Qt. See ArcadeLink.h and SPEC.md.
#include "ArcadeLink.h"
#include "ArcadeAccelerator.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMutex>
#include <QProcess>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <cmath>
#include <functional>
#include <tuple>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <io.h>
#include <windows.h>
#endif

namespace ArcadeLink {

QList<int> supportedProtocols() { return {1}; }

QStringList Ids::apps() { return {Box, Lens, Look, Wheel, Clipboard, Shelf, Find}; }

QString appName(const QString &id)
{
    if (id == Ids::Box) return QStringLiteral("Arcade Box");
    if (id == Ids::Lens) return QStringLiteral("Arcade Lens");
    if (id == Ids::Look) return QStringLiteral("Arcade Look");
    if (id == Ids::Wheel) return QStringLiteral("Arcade Wheel");
    if (id == Ids::Clipboard) return QStringLiteral("Arcade Clipboard");
    if (id == Ids::Tools) return QStringLiteral("Arcade Tools");
    if (id == Ids::Shelf) return QStringLiteral("Arcade Shelf");
    if (id == Ids::Find) return QStringLiteral("Arcade Find");
    return id;
}

QString appPitch(const QString &id)
{
    if (id == Ids::Box) return QStringLiteral("File, media, text, web and system tasks in one searchable desktop tool.");
    if (id == Ids::Lens) return QStringLiteral("Select anything on screen and act on it.");
    if (id == Ids::Look) return QStringLiteral("Press Space, see anything.");
    if (id == Ids::Wheel) return QStringLiteral("A radial launcher for the desktop. Hold a key, flick toward an action, release.");
    if (id == Ids::Clipboard) return QStringLiteral("An encrypted copy history, synced across your own devices.");
    if (id == Ids::Tools) return QStringLiteral("The optional home for the Arcade apps.");
    if (id == Ids::Shelf) return QStringLiteral("A floating workspace for desktop content.");
    if (id == Ids::Find) return QStringLiteral("Press a shortcut, type, and any file or folder shows up.");
    return {};
}

QString osIdentifier(const QString &id)
{
    const QString name = appName(id);
    return name.startsWith(QStringLiteral("Arcade ")) ? QStringLiteral("dev.arcade.") + name.mid(7) : QString();
}

QString peerDescription(const QString &app, const QString &peer)
{
    static const QHash<QString, QString> pairs{
        {QStringLiteral("arcade.find>arcade.box"), QStringLiteral("Run tools on files from your search.")},
        {QStringLiteral("arcade.find>arcade.lens"), QStringLiteral("Search for files from a screen selection.")},
        {QStringLiteral("arcade.find>arcade.look"), QStringLiteral("Preview files from your search.")},
        {QStringLiteral("arcade.find>arcade.wheel"), QStringLiteral("Open a file search from the wheel.")},
        {QStringLiteral("arcade.find>arcade.clipboard"), QStringLiteral("Send search results to your copy history.")},
        {QStringLiteral("arcade.find>arcade.shelf"), QStringLiteral("Keep search results on a shelf.")},
        {QStringLiteral("arcade.find>arcade.tools"), QStringLiteral("Manage Find's updates and shortcuts.")},
        {QStringLiteral("arcade.lens>arcade.box"), QStringLiteral("Run Box tools and pipelines on a selection.")},
        {QStringLiteral("arcade.lens>arcade.look"), QStringLiteral("Preview a selection in Look.")},
        {QStringLiteral("arcade.lens>arcade.clipboard"), QStringLiteral("Send a selection to your copy history.")},
        {QStringLiteral("arcade.lens>arcade.shelf"), QStringLiteral("Keep a selection on a shelf.")},
        {QStringLiteral("arcade.lens>arcade.find"), QStringLiteral("Search your files for selected text.")},
        {QStringLiteral("arcade.lens>arcade.wheel"), QStringLiteral("Add a selected link or file to the wheel.")},
        {QStringLiteral("arcade.lens>arcade.tools"), QStringLiteral("Manage Lens's updates and shortcuts.")},
    };
    return pairs.value(app + QLatin1Char('>') + peer, appPitch(peer));
}

QString releasesUrl(const QString &id)
{
    if (id == Ids::Box) return QStringLiteral("https://github.com/qa-p1/Arcade-box/releases");
    if (id == Ids::Lens) return QStringLiteral("https://github.com/qa-p1/Arcade-lens/releases");
    if (id == Ids::Look) return QStringLiteral("https://github.com/qa-p1/arcade-look/releases");
    if (id == Ids::Wheel) return QStringLiteral("https://github.com/qa-p1/Arcade-wheel/releases");
    if (id == Ids::Clipboard) return QStringLiteral("https://github.com/qa-p1/Arcade-clipboard/releases");
    if (id == Ids::Shelf) return QStringLiteral("https://github.com/qa-p1/Arcade-Shelf/releases");
    if (id == Ids::Find) return QStringLiteral("https://github.com/qa-p1/Arcade-Find/releases");
    return QStringLiteral("https://github.com/qa-p1/Arcade-tools/releases");
}

// ---- Locations --------------------------------------------------------------

static QString envDir(const char *name)
{
    const QString v = qEnvironmentVariable(name);
    return !v.isEmpty() && QDir::isAbsolutePath(v) ? v : QString();
}

static QString homeDir() { return QDir::homePath(); }

Locations Locations::under(const QString &root)
{
    const QDir d(root);
    return {d.filePath(QStringLiteral("apps")), d.filePath(QStringLiteral("run")), d.filePath(QStringLiteral("handoff"))};
}

Locations Locations::discover()
{
    const QString home = qEnvironmentVariable("ARCADE_HOME");
    if (!home.isEmpty()) return under(home);
    Locations l;
#if defined(Q_OS_WIN)
    QString local = envDir("LOCALAPPDATA");
    if (local.isEmpty()) local = QDir(homeDir()).filePath(QStringLiteral("AppData/Local"));
    const QDir base(QDir(local).filePath(QStringLiteral("Arcade")));
    l.registry = base.filePath(QStringLiteral("apps"));
    l.runtime = base.filePath(QStringLiteral("run"));
    l.handoff = base.filePath(QStringLiteral("handoff"));
#elif defined(Q_OS_MACOS)
    l.registry = QDir(homeDir()).filePath(QStringLiteral("Library/Application Support/Arcade/apps"));
    l.runtime = QDir(QDir::tempPath()).filePath(QStringLiteral("arcade"));
    l.handoff = QDir(homeDir()).filePath(QStringLiteral("Library/Caches/Arcade/handoff"));
#else
    QString data = envDir("XDG_DATA_HOME");
    if (data.isEmpty()) data = QDir(homeDir()).filePath(QStringLiteral(".local/share"));
    QString cache = envDir("XDG_CACHE_HOME");
    if (cache.isEmpty()) cache = QDir(homeDir()).filePath(QStringLiteral(".cache"));
    const QString runtime = envDir("XDG_RUNTIME_DIR");
    l.registry = QDir(data).filePath(QStringLiteral("arcade/apps"));
    l.runtime = runtime.isEmpty() ? QDir(cache).filePath(QStringLiteral("arcade/run")) : QDir(runtime).filePath(QStringLiteral("arcade"));
    l.handoff = QDir(cache).filePath(QStringLiteral("arcade/handoff"));
#endif
    return l;
}

QString Locations::manifestPath(const QString &appId) const { return QDir(registry).filePath(appId + QStringLiteral(".json")); }
QString Locations::endpointPath(const QString &appId) const { return QDir(runtime).filePath(appId + QStringLiteral(".endpoint")); }

static QString besideRegistry(const QString &registry, const QString &name)
{
    QDir dir(registry);
    return dir.cdUp() ? dir.filePath(name) : QDir(registry).filePath(QStringLiteral("../") + name);
}

QString Locations::catalogPath() const { return besideRegistry(registry, QStringLiteral("catalog.json")); }

QString Locations::offerPrefsPath() const { return besideRegistry(registry, QStringLiteral("offers.json")); }

// ---- Catalog ----------------------------------------------------------------

static bool validCatalogApp(const QJsonValue &v)
{
    if (!v.isObject()) return false;
    const QJsonObject o = v.toObject();
    const QString id = o.value(QStringLiteral("id")).toString();
    if (!o.value(QStringLiteral("id")).isString() || !id.startsWith(QStringLiteral("arcade.")) || id.size() <= 7) return false;
    for (const char *key : {"name", "tagline", "repo"})
        if (o.contains(QLatin1String(key)) && !o.value(QLatin1String(key)).isString()) return false;
    if (o.contains(QStringLiteral("pairs"))) {
        if (!o.value(QStringLiteral("pairs")).isObject()) return false;
        for (const auto &p : o.value(QStringLiteral("pairs")).toObject())
            if (!p.isString()) return false;
    }
    return true;
}

Catalog Catalog::parse(const QByteArray &json, bool *ok)
{
    Catalog c;
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &err);
    const bool valid = err.error == QJsonParseError::NoError && doc.isObject() && doc.object().value(QStringLiteral("apps")).isArray();
    if (ok) *ok = valid;
    if (!valid) return c;
    for (const auto &v : doc.object().value(QStringLiteral("apps")).toArray())
        if (validCatalogApp(v)) c.apps << v.toObject();
    // Arcade Tools has its own entry beside the apps.
    if (validCatalogApp(doc.object().value(QStringLiteral("tools")))) c.apps << doc.object().value(QStringLiteral("tools")).toObject();
    c.rules = doc.object().value(QStringLiteral("rules")).toObject();
    return c;
}

Catalog Catalog::load(const Locations &locations)
{
    static QMutex mutex;
    static QString cachedPath;
    static QDateTime cachedTime;
    static Catalog cached;
    const QString path = locations.catalogPath();
    const QFileInfo info(path);
    const QDateTime modified = info.exists() ? info.lastModified() : QDateTime();
    QMutexLocker lock(&mutex);
    if (cachedPath == path && modified.isValid() && cachedTime == modified) return cached;
    QFile f(path);
    Catalog c;
    if (f.open(QIODevice::ReadOnly)) c = parse(f.readAll());
    cachedPath = path;
    cachedTime = modified;
    cached = c;
    return c;
}

QJsonObject Catalog::app(const QString &id) const
{
    for (const auto &a : apps)
        if (a.value(QStringLiteral("id")).toString() == id) return a;
    return {};
}

QString Catalog::name(const QString &id) const
{
    const QString n = app(id).value(QStringLiteral("name")).toString();
    return n.isEmpty() ? appName(id) : n;
}

QString Catalog::tagline(const QString &id) const
{
    const QString t = app(id).value(QStringLiteral("tagline")).toString();
    return t.isEmpty() ? appPitch(id) : t;
}

QString Catalog::pair(const QString &appId, const QString &peer) const
{
    const QString own = app(appId).value(QStringLiteral("pairs")).toObject().value(peer).toString();
    if (!own.isEmpty()) return own;
    const QString compiled = peerDescription(appId, peer);
    return compiled.isEmpty() || compiled == appPitch(peer) ? tagline(peer) : compiled;
}

QString Catalog::releasesUrl(const QString &id) const
{
    const QString repo = app(id).value(QStringLiteral("repo")).toString();
    if (repo.split(QLatin1Char('/'), Qt::SkipEmptyParts).size() == 2)
        return QStringLiteral("https://github.com/%1/releases").arg(repo);
    return ArcadeLink::releasesUrl(id);
}

QStringList Catalog::appIds() const
{
    QStringList listed;
    for (const auto &a : apps) {
        const QString id = a.value(QStringLiteral("id")).toString();
        if (id != Ids::Tools) listed << id;
    }
    if (listed.isEmpty()) return Ids::apps();
    QStringList out;
    for (const QString &id : Ids::apps())
        if (listed.contains(id)) out << id;
    for (const QString &id : listed)
        if (!Ids::apps().contains(id)) out << id;
    return out;
}

bool writeSharedCatalog(const Locations &locations, const QByteArray &json, bool *changed, QString *error)
{
    if (changed) *changed = false;
    bool ok = false;
    if (Catalog::parse(json, &ok).apps.isEmpty()) {
        if (error) *error = ok ? QStringLiteral("catalog lists no apps") : QStringLiteral("not a catalog");
        return false;
    }
    const QString path = locations.catalogPath();
    QFile old(path);
    if (old.open(QIODevice::ReadOnly) && old.readAll() == json) return true;
    old.close();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(json) != json.size() || !f.commit()) {
        if (error) *error = f.errorString();
        return false;
    }
    if (changed) *changed = true;
    return true;
}

QString currentPlatform()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("macos");
#else
    return QStringLiteral("linux");
#endif
}

bool ensurePrivateDir(const QString &dir)
{
    if (!QDir().mkpath(dir)) return false;
#ifdef Q_OS_UNIX
    struct stat st {};
    const QByteArray path = QFile::encodeName(dir);
    if (lstat(path.constData(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid()) return false;
    if ((st.st_mode & 0777) != 0700 && chmod(path.constData(), 0700) != 0) return false;
#endif
    return true;
}

// ---- AppImage start --------------------------------------------------------

static bool inAppImageMount(QString entry)
{
    while (entry.endsWith(QLatin1Char('/'))) entry.chop(1);
    QString dir = qEnvironmentVariable("APPDIR");
    while (dir.endsWith(QLatin1Char('/'))) dir.chop(1);
    if (!dir.isEmpty() && (entry == dir || entry.startsWith(dir + QLatin1Char('/')))) return true;
    for (const auto &part : entry.split(QLatin1Char('/')))
        if (part.startsWith(QStringLiteral(".mount_"))) return true;
    return false;
}

// Sets FD_CLOEXEC on each descriptor above stdio whose target `select`s.
static void setCloseOnExec(const std::function<bool(const QString &)> &select)
{
#ifdef Q_OS_LINUX
    const QDir fds(QStringLiteral("/proc/self/fd"));
    for (const auto &name : fds.entryList(QDir::AllEntries | QDir::System | QDir::NoDotAndDotDot)) {
        bool ok = false;
        const int fd = name.toInt(&ok);
        if (!ok || fd <= 2) continue;
        char target[4096];
        const QByteArray link = QFile::encodeName(fds.filePath(name));
        const ssize_t length = readlink(link.constData(), target, sizeof target);
        if (length <= 0 || !select(QFile::decodeName(QByteArray(target, int(length))))) continue;
        const int flags = fcntl(fd, F_GETFD);
        if (flags >= 0 && !(flags & FD_CLOEXEC)) fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
    }
#else
    Q_UNUSED(select)
#endif
}

void releaseMountHandles()
{
    setCloseOnExec(inAppImageMount);
}

void detachFromImage(QProcess &process)
{
#ifdef Q_OS_LINUX
    // Closes every descriptor above stdio in the child before exec.
    process.setUnixProcessParameters(QProcess::UnixProcessFlag::CloseFileDescriptors);
#else
    Q_UNUSED(process)
#endif
}

void onStartup()
{
    releaseMountHandles();
    const QString owd = qEnvironmentVariable("OWD");
    if (!owd.isEmpty() && inAppImageMount(QDir::currentPath())) QDir::setCurrent(owd);
}

// ---- Logs ------------------------------------------------------------------

bool stderrGoesNowhere()
{
#if defined(Q_OS_UNIX)
    struct stat err {}, null {};
    if (fstat(2, &err) != 0) return true; // closed
    return S_ISCHR(err.st_mode) && stat("/dev/null", &null) == 0 && null.st_rdev == err.st_rdev;
#elif defined(Q_OS_WIN)
    const HANDLE handle = GetStdHandle(STD_ERROR_HANDLE);
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE) return true;
    // NUL is a character device that, unlike a console, has no console mode.
    DWORD mode = 0;
    return GetFileType(handle) == FILE_TYPE_CHAR && !GetConsoleMode(handle, &mode);
#else
    return false;
#endif
}

QString captureStderr(const QString &dir, const QString &name)
{
    return stderrGoesNowhere() ? captureStderrTo(dir, name) : QString();
}

QString captureStderrTo(const QString &dir, const QString &name)
{
    if (!QDir().mkpath(dir)) return {};
    const QString path = QDir(dir).filePath(name + QStringLiteral(".log"));
    if (QFileInfo(path).size() > 1024 * 1024) {
        const QString older = path + QStringLiteral(".1");
        QFile::remove(older);
        QFile::rename(path, older);
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) return {};
    file.write(QStringLiteral("--- %1 started (pid %2) ---\n").arg(name).arg(QCoreApplication::applicationPid()).toUtf8());
    file.flush();
#if defined(Q_OS_UNIX)
    if (dup2(file.handle(), 2) < 0) return {};
#elif defined(Q_OS_WIN)
    // The CRT's stderr and the process handle, both onto the log; the
    // duplicated descriptor must outlive the process's use of stderr.
    const int fd = _dup(file.handle());
    if (fd < 0 || _dup2(fd, 2) != 0) return {};
    SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(2)));
#else
    return {};
#endif
    return path;
}

// ---- Errors ----------------------------------------------------------------

QJsonObject Error::toJson() const
{
    QJsonObject o{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}};
    if (!reason.isEmpty()) o.insert(QStringLiteral("reason"), reason);
    if (limit >= 0) o.insert(QStringLiteral("limit"), limit);
    return o;
}

static const QStringList &knownCodes()
{
    static const QStringList codes{
        QStringLiteral("not_installed"), QStringLiteral("not_running"), QStringLiteral("launch_failed"), QStringLiteral("timeout"),
        QStringLiteral("unsupported_input"), QStringLiteral("unavailable"), QStringLiteral("too_large"), QStringLiteral("denied"),
        QStringLiteral("busy"), QStringLiteral("cancelled"), QStringLiteral("version_mismatch"), QStringLiteral("unsupported"), QStringLiteral("internal")};
    return codes;
}

Error Error::fromJson(const QJsonObject &o)
{
    Error e;
    e.code = o.value(QStringLiteral("code")).toString();
    if (!knownCodes().contains(e.code)) e.code = QStringLiteral("internal");
    e.message = o.value(QStringLiteral("message")).toString();
    e.reason = o.value(QStringLiteral("reason")).toString();
    e.limit = o.contains(QStringLiteral("limit")) ? o.value(QStringLiteral("limit")).toInteger(-1) : -1;
    return e;
}

Error Error::make(const QString &code, const QString &message, const QString &reason, qint64 limit)
{
    Error e;
    e.code = code;
    e.message = message;
    e.reason = reason;
    e.limit = limit;
    return e;
}

bool Error::isUnsupported() const
{
    return code == u"unsupported" || (code == u"internal" && (reason == u"unsupported_method" || message.startsWith(u"unknown method")));
}

QString Error::userMessage(const QString &app) const { return standardMessage(code, app, reason, limit); }

QString formatLimit(qint64 bytes)
{
    constexpr qint64 MiB = 1024 * 1024;
    if (bytes >= MiB && bytes % MiB == 0) return QStringLiteral("%1 MB").arg(bytes / MiB);
    if (bytes >= MiB) return QStringLiteral("%1 MB").arg(double(bytes) / double(MiB), 0, 'f', 1);
    if (bytes >= 1024) return QStringLiteral("%1 KB").arg(bytes / 1024);
    return QStringLiteral("%1 bytes").arg(bytes);
}

static QString sentence(QString r)
{
    r = r.trimmed();
    while (r.endsWith(QLatin1Char('.'))) r.chop(1);
    return r + QLatin1Char('.');
}

QString standardMessage(const QString &codeIn, const QString &app, const QString &reasonIn, qint64 limit)
{
    const QString code = knownCodes().contains(codeIn) ? codeIn : QStringLiteral("internal");
    const QString reason = reasonIn.trimmed();
    if (codeIn == u"unsupported" || (code == u"internal" && reason == u"unsupported_method"))
        return QStringLiteral("%1 doesn't support this method.").arg(app);
    if (code == u"not_installed") return QStringLiteral("%1 isn't installed.").arg(app);
    if (code == u"not_running") return QStringLiteral("%1 isn't running.").arg(app);
    if (code == u"launch_failed") return QStringLiteral("%1 didn't start.").arg(app);
    if (code == u"timeout") return QStringLiteral("%1 didn't respond in time.").arg(app);
    if (code == u"unsupported_input") return QStringLiteral("%1 can't open this kind of content.").arg(app);
    if (code == u"unavailable")
        return reason.isEmpty() ? QStringLiteral("%1 can't do this right now.").arg(app)
                                : QStringLiteral("%1 can't do this yet: %2").arg(app, sentence(reason));
    if (code == u"too_large") {
        const QString l = limit >= 0 ? QStringLiteral(" (limit %1)").arg(formatLimit(limit)) : QString();
        return app == u"Arcade Clipboard" ? QStringLiteral("Too large to send to your devices%1.").arg(l)
                                          : QStringLiteral("Too large for %1%2.").arg(app, l);
    }
    if (code == u"denied") {
        if (reason == u"private_mode") return QStringLiteral("%1 is in Private mode.").arg(app);
        if (reason == u"secret") return QStringLiteral("Not sent: this looks like a password or key.");
        if (reason == u"user_cancelled") return QStringLiteral("Cancelled.");
        if (reason == u"disabled") return QStringLiteral("%1 has connections to other Arcade apps turned off.").arg(app);
        return QStringLiteral("%1 declined this request.").arg(app);
    }
    if (code == u"busy") return QStringLiteral("%1 is busy. Try again when its current job finishes.").arg(app);
    if (code == u"cancelled") return QStringLiteral("Cancelled.");
    if (code == u"version_mismatch") return QStringLiteral("%1 needs an update to work with this app.").arg(app);
    return reason.isEmpty() ? QStringLiteral("%1 ran into a problem.").arg(app)
                            : QStringLiteral("%1 ran into a problem: %2").arg(app, sentence(reason));
}

// ---- Content ---------------------------------------------------------------

static QString baseType(const QString &t) { return t.endsWith(QStringLiteral("[]")) ? t.chopped(2) : t; }

static QPair<QString, QString> splitHint(const QString &accept)
{
    const int i = accept.indexOf(QStringLiteral(";hint="));
    if (i < 0) return {accept.trimmed(), {}};
    return {accept.left(i).trimmed(), accept.mid(i + 6).trimmed()};
}

QString parentType(const QString &kind)
{
    static const QHash<QString, QString> parents{
        {QStringLiteral("file/csv"), QStringLiteral("file/spreadsheet")},
        {QStringLiteral("file/json"), QStringLiteral("file/code")},
        {QStringLiteral("file/html"), QStringLiteral("file/code")},
        {QStringLiteral("file/svg"), QStringLiteral("file/image")},
        {QStringLiteral("file/ebook"), QStringLiteral("file/document")},
        {QStringLiteral("file/markdown"), QStringLiteral("file/text")},
        {QStringLiteral("text/markdown"), QStringLiteral("text/plain")},
    };
    const QString parent = parents.value(baseType(kind));
    if (parent.isEmpty()) return {};
    return kind.endsWith(QStringLiteral("[]")) ? parent + QStringLiteral("[]") : parent;
}

QStringList ancestorTypes(const QString &kind)
{
    QStringList out;
    for (QString k = parentType(kind); !k.isEmpty(); k = parentType(k)) out << k;
    return out;
}

bool isKind(const QString &kind, const QString &of) { return kind == of || ancestorTypes(kind).contains(of); }

bool typeMatches(const QString &acceptIn, const QString &offered)
{
    const QString accept = splitHint(acceptIn).first;
    if (accept == u"*" || accept == offered) return true;
    const bool offeredArray = offered.endsWith(QStringLiteral("[]"));
    const bool acceptArray = accept.endsWith(QStringLiteral("[]"));
    if (offeredArray && !acceptArray) return false;
    const QString a = baseType(accept), o = baseType(offered);
    if (a == o) return true;
    const QString af = a.section(QLatin1Char('/'), 0, 0), of = o.section(QLatin1Char('/'), 0, 0);
    if (af != of) return false;
    const QString as = a.section(QLatin1Char('/'), 1), os = o.section(QLatin1Char('/'), 1);
    if (af == u"text") return as == u"*" || (as == u"plain" && (os == u"url" || os == u"rich" || os == u"markdown"));
    if (af == u"file") return as == u"*" || as == u"any" || ancestorTypes(o).contains(a);
    if (af == u"structured" || af == u"screen") return as == u"*";
    return false;
}

bool contentMatches(const QString &accept, const QJsonObject &content)
{
    const QString hint = splitHint(accept).second;
    if (!typeMatches(accept, content.value(QStringLiteral("type")).toString())) return false;
    return hint.isEmpty() || content.value(QStringLiteral("hints")).toArray().contains(hint);
}

bool acceptsContent(const QJsonArray &accepts, const QJsonObject &content)
{
    for (const auto &a : accepts)
        if (contentMatches(a.toString(), content)) return true;
    return false;
}

bool acceptsType(const QJsonArray &accepts, const QString &offered)
{
    for (const auto &a : accepts)
        if (typeMatches(a.toString(), offered)) return true;
    return false;
}

QString typeFor(const QJsonArray &accepts, const QString &offered)
{
    // A pattern names `t` when it is `t` (or its array form), or a wildcard that takes it.
    const auto named = [&accepts](const QString &t) {
        for (const auto &v : accepts) {
            const QString a = splitHint(v.toString()).first;
            const QString sub = baseType(a).section(QLatin1Char('/'), 1);
            if (a == u"*" || ((baseType(a) == baseType(t) || sub == u"*" || sub == u"any") && typeMatches(a, t))) return true;
        }
        return false;
    };
    if (named(offered)) return offered;
    for (const QString &t : ancestorTypes(offered))
        if (named(t)) return t;
    return offered;
}

QJsonObject adaptInputs(const QJsonObject &request, const QJsonArray &accepts)
{
    QJsonArray inputs = request.value(QStringLiteral("inputs")).toArray();
    bool changed = false;
    for (qsizetype i = 0; i < inputs.size(); ++i) {
        QJsonObject c = inputs.at(i).toObject();
        const QString t = c.value(QStringLiteral("type")).toString();
        const QString sent = typeFor(accepts, t);
        if (sent == t) continue;
        c.insert(QStringLiteral("type"), sent);
        inputs.replace(i, c);
        changed = true;
    }
    if (!changed) return request;
    QJsonObject out = request;
    out.insert(QStringLiteral("inputs"), inputs);
    return out;
}

QString fileKindForPath(const QString &path)
{
    static const QHash<QString, QString> kinds = [] {
        QHash<QString, QString> h;
        const auto add = [&h](const char *kind, std::initializer_list<const char *> exts) {
            for (const char *e : exts) h.insert(QString::fromLatin1(e), QString::fromLatin1(kind));
        };
        add("svg", {"svg", "svgz"});
        add("csv", {"csv", "tsv"});
        add("json", {"json", "jsonl", "ndjson", "geojson"});
        add("html", {"html", "htm", "xhtml"});
        add("markdown", {"md", "markdown", "mdown", "mkd"});
        add("ebook", {"epub", "mobi", "azw3", "fb2", "djvu"});
        add("subtitle", {"srt", "vtt", "ass", "ssa", "sub", "sbv", "lrc"});
        add("image", {"png", "jpg", "jpeg", "jpe", "jfif", "gif", "webp", "bmp", "tif", "tiff", "heic", "heif", "avif", "ico",
                      "jxl", "tga", "qoi", "psd", "raw", "cr2", "nef", "dng", "arw", "exr", "hdr"});
        add("video", {"mp4", "mkv", "mov", "webm", "avi", "m4v", "wmv", "flv", "mpg", "mpeg", "3gp", "ogv"});
        add("audio", {"mp3", "wav", "flac", "ogg", "oga", "opus", "m4a", "aac", "wma", "aiff", "aif", "alac", "mid", "midi"});
        add("pdf", {"pdf"});
        add("document", {"doc", "docx", "odt", "rtf", "pages"});
        add("spreadsheet", {"xls", "xlsx", "ods", "numbers"});
        add("presentation", {"ppt", "pptx", "odp", "key"});
        add("archive", {"zip", "tar", "gz", "tgz", "bz2", "xz", "7z", "rar", "zst", "lz", "lzma", "cab", "iso"});
        add("text", {"txt", "log", "ini", "cfg", "conf", "nfo"});
        add("code", {"rs", "c", "h", "cpp", "hpp", "cc", "py", "js", "mjs", "ts", "tsx", "jsx", "java", "kt", "go", "rb", "php",
                     "swift", "cs", "sh", "bash", "zsh", "fish", "ps1", "yaml", "yml", "toml", "xml",
                     "css", "scss", "sql", "lua", "dart", "qml", "vue", "svelte"});
        add("font", {"ttf", "otf", "woff", "woff2", "ttc"});
        add("model", {"obj", "stl", "gltf", "glb", "fbx", "3mf", "dae", "ply"});
        return h;
    }();
    const QString name = QFileInfo(path).fileName();
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    if (dot <= 0) return QStringLiteral("any");
    return kinds.value(name.mid(dot + 1).toLower(), QStringLiteral("any"));
}

QJsonObject fileContent(const QString &path)
{
    const QFileInfo info(path);
    QJsonObject c{{QStringLiteral("path"), info.absoluteFilePath()}};
    if (info.isDir()) {
        c.insert(QStringLiteral("type"), QStringLiteral("folder/reference"));
    } else {
        c.insert(QStringLiteral("type"), QStringLiteral("file/") + fileKindForPath(path));
        if (info.isFile()) c.insert(QStringLiteral("size"), info.size());
    }
    return c;
}

QJsonObject textContent(const QString &type, const QString &text, const QStringList &hints)
{
    QJsonObject c{{QStringLiteral("type"), type}, {QStringLiteral("text"), text}};
    if (!hints.isEmpty()) c.insert(QStringLiteral("hints"), QJsonArray::fromStringList(hints));
    return c;
}

// ---- Wire ------------------------------------------------------------------

Kind classify(const QByteArray &lineIn, QJsonObject *out)
{
    if (lineIn.size() > MaxLineBytes) return Kind::Invalid;
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(lineIn.trimmed(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return Kind::Invalid;
    const QJsonObject o = doc.object();
    const QJsonValue v = o.value(QStringLiteral("v"));
    if (!v.isDouble() || v.toInteger(0) < 1) return Kind::Invalid;
    const bool hasId = o.contains(QStringLiteral("id")) && !o.value(QStringLiteral("id")).isNull();
    const bool hasMethod = o.contains(QStringLiteral("method"));
    const bool hasResult = o.contains(QStringLiteral("result"));
    const bool hasError = o.contains(QStringLiteral("error"));
    Kind kind;
    if (hasMethod) {
        if (hasResult || hasError || o.value(QStringLiteral("method")).toString().isEmpty()) return Kind::Invalid;
        kind = hasId ? Kind::Request : Kind::Notification;
    } else {
        if (!hasId || hasResult == hasError) return Kind::Invalid;
        kind = Kind::Response;
    }
    if (out) *out = o;
    return kind;
}

int negotiate(const QList<int> &client, const QList<int> &server)
{
    int best = -1;
    for (int v : client)
        if (server.contains(v) && v > best) best = v;
    return best;
}

static QByteArray line(const QJsonObject &o) { return QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n'; }

QByteArray requestLine(qint64 id, const QString &method, const QJsonObject &params)
{
    return line({{QStringLiteral("v"), ProtocolVersion}, {QStringLiteral("id"), id}, {QStringLiteral("method"), method}, {QStringLiteral("params"), params}});
}

QByteArray notificationLine(const QString &method, const QJsonObject &params)
{
    return line({{QStringLiteral("v"), ProtocolVersion}, {QStringLiteral("method"), method}, {QStringLiteral("params"), params}});
}

QByteArray responseLine(qint64 id, const QJsonValue &result)
{
    return line({{QStringLiteral("v"), ProtocolVersion}, {QStringLiteral("id"), id}, {QStringLiteral("result"), result}});
}

QByteArray errorLine(qint64 id, const Error &error)
{
    return line({{QStringLiteral("v"), ProtocolVersion}, {QStringLiteral("id"), id}, {QStringLiteral("error"), error.toJson()}});
}

QString normalizeAccelerator(const QString &accelerator)
{
    QStringList parts;
    for (QString p : accelerator.split(QLatin1Char('+'))) {
        p = p.trimmed().toLower();
        if (p.isEmpty()) continue;
        if (p == u"control" || p == u"ctl") p = QStringLiteral("ctrl");
        else if (p == u"option" || p == u"opt") p = QStringLiteral("alt");
        else if (p == u"command" || p == u"cmd" || p == u"super" || p == u"meta" || p == u"win" || p == u"logo") p = QStringLiteral("super");
        parts << p;
    }
    if (parts.isEmpty()) return {};
    const QString key = parts.takeLast();
    parts.sort();
    parts << key;
    return parts.join(QLatin1Char('+'));
}

QString newToken()
{
    quint32 words[8];
    QRandomGenerator::system()->fillRange(words);
    return QByteArray(reinterpret_cast<const char *>(words), sizeof(words)).toHex();
}

// ---- Manifests and registry ------------------------------------------------

bool parseManifest(const QByteArray &json, QJsonObject *out, QString *error)
{
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error) *error = err.errorString();
        return false;
    }
    const QJsonObject o = doc.object();
    if (!o.value(QStringLiteral("schema")).isDouble() || o.value(QStringLiteral("schema")).toInteger(0) < 1) {
        if (error) *error = QStringLiteral("manifest schema must be 1 or later");
        return false;
    }
    if (o.value(QStringLiteral("id")).toString().isEmpty()) {
        if (error) *error = QStringLiteral("manifest has no id");
        return false;
    }
    if (out) *out = o;
    return true;
}

QString nowRfc3339() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODate); }

bool writeManifest(const Locations &locations, QJsonObject manifest, QString *error)
{
    const QString path = locations.manifestPath(manifest.value(QStringLiteral("id")).toString());
    {
        // Closed before QSaveFile replaces it: Windows can't rename over an open file.
        QFile existing(path);
        if (existing.open(QIODevice::ReadOnly)) {
            QJsonObject old;
            if (parseManifest(existing.readAll(), &old)) {
                old.remove(QStringLiteral("writtenAt"));
                QJsonObject cmp = manifest;
                cmp.remove(QStringLiteral("writtenAt"));
                if (old == cmp) return false;
            }
        }
    }
    manifest.insert(QStringLiteral("writtenAt"), nowRfc3339());
    QDir().mkpath(locations.registry);
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(manifest).toJson(QJsonDocument::Indented)) < 0 || !f.commit()) {
        if (error) *error = f.errorString();
        return false;
    }
    return true;
}

QString executablePath()
{
    const QString exe = QCoreApplication::applicationFilePath();
#ifdef Q_OS_LINUX
    // Only when this binary runs from that AppImage's mount: a process started
    // by some other AppImage inherits APPIMAGE and APPDIR too.
    const QString appImage = qEnvironmentVariable("APPIMAGE");
    const QString appDir = qEnvironmentVariable("APPDIR");
    if (!appImage.isEmpty() && !appDir.isEmpty() && exe.startsWith(QDir(appDir).absolutePath() + QLatin1Char('/'))) return appImage;
#endif
    return exe;
}

static bool onThisPlatform(const QJsonObject &action)
{
    const QJsonArray p = action.value(QStringLiteral("platforms")).toArray();
    return p.isEmpty() || p.contains(currentPlatform());
}

bool actionUsable(const QJsonObject &manifest, const QJsonObject &action)
{
    const bool enabled = manifest.value(QStringLiteral("settings")).toObject().value(QStringLiteral("linkEnabled")).toBool(true);
    return enabled && action.value(QStringLiteral("available")).toBool(true) && onThisPlatform(action);
}

QStringList actionSurfaces(const QJsonObject &action)
{
    QStringList named;
    const QJsonValue own = action.value(QStringLiteral("surfaces"));
    if (own.isArray()) {
        for (const auto &v : own.toArray()) {
            if (!v.isString()) {
                named.clear();
                break;
            }
            named << v.toString();
        }
    }
    if (!named.isEmpty()) return named;
    QStringList out;
    const auto add = [&out](const char *s) {
        const QString surface = QString::fromLatin1(s);
        if (!out.contains(surface)) out << surface;
    };
    for (const auto &v : action.value(QStringLiteral("accepts")).toArray()) {
        const QString t = baseType(splitHint(v.toString()).first);
        if (t == u"folder/reference") {
            add("folder-menu");
        } else if (t == u"text/url") {
            add("browser-link");
            add("browser-page");
        } else if (t == u"*") {
            add("file-menu");
            add("browser-selection");
        } else if (t.startsWith(QStringLiteral("text/"))) {
            add("browser-selection");
        } else if (t.startsWith(QStringLiteral("file/"))) {
            add("file-menu");
            add("browser-download");
            const auto browser = [&t](const QString &kind) { return typeMatches(t, kind) || typeMatches(kind, t); };
            if (browser(QStringLiteral("file/image"))) add("browser-image");
            if (browser(QStringLiteral("file/video"))) add("browser-video");
            if (browser(QStringLiteral("file/audio"))) add("browser-audio");
            if (browser(QStringLiteral("file/pdf"))) add("browser-pdf");
        } else if (t.startsWith(QStringLiteral("screen/"))) {
            add("screen");
        }
    }
    add("palette");
    return out;
}

bool actionIsOneClick(const QJsonObject &action)
{
    if (action.value(QStringLiteral("oneClick")).toBool(false) != true || action.value(QStringLiteral("interactive")).toBool())
        return false;
    static const QStringList blocked{QStringLiteral("overwrites-files"), QStringLiteral("deletes-files"),
                                     QStringLiteral("uploads-content"), QStringLiteral("executes-commands")};
    for (const auto &e : action.value(QStringLiteral("effects")).toArray())
        if (blocked.contains(e.toString())) return false;
    return true;
}

int actionRankFor(const QJsonObject &action, const QString &kind)
{
    // Like Rust's u8: every value a whole number from 0 to 255, or the whole map reads as absent.
    const QJsonValue rankValue = action.value(QStringLiteral("rank"));
    QJsonObject rank = rankValue.isObject() ? rankValue.toObject() : QJsonObject{};
    for (auto it = rank.begin(); it != rank.end(); ++it) {
        const double r = it.value().toDouble(-1);
        if (!it.value().isDouble() || r < 0 || r > 255 || r != std::floor(r)) {
            rank = {};
            break;
        }
    }
    if (rank.isEmpty()) return acceptsType(action.value(QStringLiteral("featuredFor")).toArray(), kind) ? 60 : 0;
    int best = 0;
    for (auto it = rank.begin(); it != rank.end(); ++it)
        if (typeMatches(it.key(), kind)) best = std::max(best, std::min(100, it.value().toInt()));
    return best;
}

// ---- Offers ------------------------------------------------------------------

QString offerInputType(const QJsonArray &items)
{
    if (items.isEmpty()) return {};
    const QString first = items.first().toObject().value(QStringLiteral("type")).toString();
    if (items.size() == 1) return first;
    for (const auto &i : items) {
        const QString t = i.toObject().value(QStringLiteral("type")).toString();
        if (!t.startsWith(QStringLiteral("file/")) || t.endsWith(QStringLiteral("[]"))) return {};
    }
    QString common = QStringLiteral("file/any");
    for (const QString &t : QStringList{first} + ancestorTypes(first)) {
        bool all = true;
        for (const auto &i : items)
            all = all && isKind(i.toObject().value(QStringLiteral("type")).toString(), t);
        if (all) {
            common = t;
            break;
        }
    }
    return common + QStringLiteral("[]");
}

static QString offerRef(const QJsonObject &o)
{
    return o.value(QStringLiteral("app")).toString() + QLatin1Char('/') + o.value(QStringLiteral("action")).toString();
}

static QStringList stringList(const QJsonValue &v)
{
    QStringList out;
    for (const auto &x : v.toArray()) out << x.toString();
    return out;
}

QList<QJsonObject> offers(const QJsonArray &items, const QString &surface, const QList<QJsonObject> &cards,
                          const QJsonObject &rules, const QJsonObject &prefs)
{
    const QString offered = offerInputType(items);
    if (items.size() > 1 && offered.isEmpty()) return {};
    const QString kind = baseType(offered); // ranks are per kind: three images rank like one
    const QStringList hidden = stringList(rules.value(QStringLiteral("hide"))) + stringList(prefs.value(QStringLiteral("hidden")));
    const QStringList pinned = stringList(prefs.value(QStringLiteral("pinned")));
    const QJsonObject rename = rules.value(QStringLiteral("rename")).toObject();
    const QJsonObject boost = rules.value(QStringLiteral("boost")).toObject();
    const QJsonObject jobs = rules.value(QStringLiteral("jobs")).toObject();
    QList<QJsonObject> out;
    QStringList refs;
    for (const QJsonObject &card : cards) {
        if (!card.value(QStringLiteral("settings")).toObject().value(QStringLiteral("linkEnabled")).toBool(true)) continue;
        const QString app = card.value(QStringLiteral("id")).toString();
        for (const auto &av : card.value(QStringLiteral("actions")).toArray()) {
            const QJsonObject action = av.toObject();
            if (!onThisPlatform(action)) continue;
            const QString id = action.value(QStringLiteral("id")).toString();
            const QString ref = app + QLatin1Char('/') + id;
            if (hidden.contains(ref) || refs.contains(ref)) continue;
            if (!surface.isEmpty() && !actionSurfaces(action).contains(surface)) continue;
            const QJsonArray accepts = action.value(QStringLiteral("accepts")).toArray();
            bool takes = false;
            if (items.isEmpty()) {
                takes = accepts.isEmpty();
            } else if (items.size() == 1) {
                const QJsonObject item = items.first().toObject();
                QJsonObject c{{QStringLiteral("type"), item.value(QStringLiteral("type"))}};
                if (item.contains(QStringLiteral("hints"))) c.insert(QStringLiteral("hints"), item.value(QStringLiteral("hints")));
                takes = acceptsContent(accepts, c);
            } else {
                takes = acceptsType(accepts, offered);
            }
            if (!takes) continue;
            int rank = actionRankFor(action, kind);
            bool boosted = false;
            int best = 0;
            const QJsonObject b = boost.value(ref).toObject();
            for (auto it = b.begin(); it != b.end(); ++it) {
                if (!typeMatches(it.key(), kind)) continue;
                best = boosted ? std::max(best, it.value().toInt()) : it.value().toInt();
                boosted = true;
            }
            rank += best;
            QJsonObject o{{QStringLiteral("app"), app},
                          {QStringLiteral("action"), id},
                          {QStringLiteral("title"), rename.value(ref).toString(action.value(QStringLiteral("title")).toString())},
                          {QStringLiteral("rank"), rank},
                          {QStringLiteral("enabled"), true}};
            if (action.value(QStringLiteral("group")).isString()) o.insert(QStringLiteral("group"), action.value(QStringLiteral("group")));
            const QString job = jobs.value(ref).toString(action.value(QStringLiteral("job")).toString());
            if (!job.isEmpty()) o.insert(QStringLiteral("job"), job);
            if (pinned.contains(ref)) o.insert(QStringLiteral("pinned"), true);
            if (actionIsOneClick(action)) o.insert(QStringLiteral("oneClick"), true);
            const QJsonValue maxItems = action.value(QStringLiteral("maxItems"));
            const QJsonValue maxBytes = action.value(QStringLiteral("maxBytes"));
            bool tooBig = false;
            if (maxBytes.isDouble())
                for (const auto &i : items) {
                    const QJsonValue size = i.toObject().value(QStringLiteral("size"));
                    tooBig = tooBig || (size.isDouble() && size.toInteger() > maxBytes.toInteger());
                }
            if (!action.value(QStringLiteral("available")).toBool(true)) {
                // Never a broken entry (SPEC §1): an unavailable action shows only as "install what it needs".
                const QJsonArray needs = action.value(QStringLiteral("requires")).toArray();
                if (needs.isEmpty() || !needs.first().isString()) continue;
                o.insert(QStringLiteral("enabled"), false);
                o.insert(QStringLiteral("install"), needs.first());
                if (action.value(QStringLiteral("reason")).isString()) o.insert(QStringLiteral("reason"), action.value(QStringLiteral("reason")));
            } else if (maxItems.isDouble() && maxItems.toDouble() >= 0 && items.size() > maxItems.toInteger()) {
                const qint64 max = maxItems.toInteger();
                o.insert(QStringLiteral("enabled"), false);
                o.insert(QStringLiteral("reason"), QStringLiteral("Takes at most %1 %2").arg(max).arg(max == 1 ? QStringLiteral("item") : QStringLiteral("items")));
            } else if (tooBig) {
                o.insert(QStringLiteral("enabled"), false);
                o.insert(QStringLiteral("reason"), QStringLiteral("Takes files up to %1").arg(formatLimit(maxBytes.toInteger())));
            }
            out << o;
            refs << ref;
        }
    }
    // Two apps doing one job: both show until the user picks a default; then the default leads, the rest are "other".
    const QJsonObject defaults = prefs.value(QStringLiteral("defaults")).toObject();
    QStringList seenJobs;
    for (const QJsonObject &o : std::as_const(out)) {
        const QString job = o.value(QStringLiteral("job")).toString();
        if (job.isEmpty() || seenJobs.contains(job)) continue;
        seenJobs << job;
        QStringList apps, members;
        for (const QJsonObject &m : std::as_const(out))
            if (m.value(QStringLiteral("job")).toString() == job) {
                apps << m.value(QStringLiteral("app")).toString();
                members << offerRef(m);
            }
        apps.removeDuplicates();
        if (apps.size() < 2) continue;
        const QString chosen = members.contains(defaults.value(job).toString()) ? defaults.value(job).toString() : QString();
        for (QJsonObject &m : out) {
            if (m.value(QStringLiteral("job")).toString() != job) continue;
            if (chosen.isEmpty()) {
                m.insert(QStringLiteral("choose"), true);
            } else if (offerRef(m) == chosen) {
                m.insert(QStringLiteral("preferred"), true);
            } else {
                m.insert(QStringLiteral("other"), true);
            }
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const QJsonObject &a, const QJsonObject &b) {
        const auto key = [](const QJsonObject &o) {
            return std::make_tuple(!o.value(QStringLiteral("pinned")).toBool(), !o.value(QStringLiteral("enabled")).toBool(),
                                   o.value(QStringLiteral("other")).toBool(), -o.value(QStringLiteral("rank")).toInt(),
                                   o.value(QStringLiteral("title")).toString().toLower(), o.value(QStringLiteral("app")).toString(),
                                   o.value(QStringLiteral("action")).toString());
        };
        return key(a) < key(b);
    });
    return out;
}

QJsonObject loadOfferPrefs(const Locations &locations)
{
    QFile f(locations.offerPrefsPath());
    if (!f.open(QIODevice::ReadOnly)) return {};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    return doc.isObject() ? doc.object() : QJsonObject{};
}

bool saveOfferPrefs(const Locations &locations, const QJsonObject &prefs)
{
    const QString path = locations.offerPrefsPath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    const QByteArray json = QJsonDocument(prefs).toJson(QJsonDocument::Indented);
    return f.open(QIODevice::WriteOnly) && f.write(json) == json.size() && f.commit();
}

bool actionOffered(const QJsonObject &manifest, const QJsonObject &action, const QJsonObject &content)
{
    return actionUsable(manifest, action) && acceptsContent(action.value(QStringLiteral("accepts")).toArray(), content);
}

Registry::Registry(const Locations &locations, QObject *parent) : QObject(parent), m_locations(locations) {}

bool Registry::refresh()
{
    QHash<QString, Entry> seen;
    const QDir dir(m_locations.registry);
    for (const QFileInfo &info : dir.entryInfoList({QStringLiteral("*.json")}, QDir::Files)) {
        const QString path = info.absoluteFilePath();
        const qint64 mtime = info.lastModified().toMSecsSinceEpoch();
        auto it = m_entries.constFind(path);
        if (it != m_entries.constEnd() && it->mtime == mtime && it->size == info.size()) {
            seen.insert(path, *it);
            continue;
        }
        Entry e;
        e.mtime = mtime;
        e.size = info.size();
        QFile f(path);
        if (f.open(QIODevice::ReadOnly)) e.valid = parseManifest(f.readAll(), &e.manifest);
        seen.insert(path, e);
    }
    QList<QJsonObject> apps;
    for (const Entry &e : std::as_const(seen)) {
        if (!e.valid) continue;
        const QString exe = e.manifest.value(QStringLiteral("executable")).toString();
        if (exe.isEmpty() || !QFileInfo(exe).isFile()) continue;
        apps << e.manifest;
    }
    std::sort(apps.begin(), apps.end(), [](const QJsonObject &a, const QJsonObject &b) {
        return a.value(QStringLiteral("id")).toString() < b.value(QStringLiteral("id")).toString();
    });
    m_entries = seen;
    const bool changed = apps != m_apps;
    m_apps = apps;
    return changed;
}

void Registry::watch()
{
    if (m_watcher) return;
    QDir().mkpath(m_locations.registry);
    ensurePrivateDir(m_locations.runtime);
    m_watcher = new QFileSystemWatcher(this);
    m_watcher->addPath(m_locations.registry);
    m_watcher->addPath(m_locations.runtime);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString &path) {
        const bool appsChanged = refresh();
        // Endpoints appearing or disappearing change "running" state too.
        if (appsChanged || path == m_locations.runtime || path == m_locations.registry) emit changed();
    });
}

QJsonObject Registry::app(const QString &id) const
{
    for (const auto &m : m_apps)
        if (m.value(QStringLiteral("id")).toString() == id) return m;
    return {};
}

QString Registry::shortcutOwner(const QString &me, const QString &accelerator) const
{
    const QString want = normalizeAccelerator(accelerator);
    if (want.isEmpty()) return {};
    for (const auto &m : m_apps) {
        if (m.value(QStringLiteral("id")).toString() == me) continue;
        for (const auto &s : m.value(QStringLiteral("shortcuts")).toArray())
            if (normalizeAccelerator(s.toObject().value(QStringLiteral("accelerator")).toString()) == want)
                return m.value(QStringLiteral("name")).toString();
    }
    return {};
}

// ---- Endpoint --------------------------------------------------------------

bool Endpoint::read(const Locations &locations, const QString &appId, Endpoint *out)
{
    QFile f(locations.endpointPath(appId));
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (o.value(QStringLiteral("address")).toString().isEmpty()) return false;
    Endpoint e;
    for (const auto &v : o.value(QStringLiteral("protocol")).toArray()) e.protocol << v.toInt();
    e.transport = o.value(QStringLiteral("transport")).toString();
    e.address = o.value(QStringLiteral("address")).toString();
    e.pid = o.value(QStringLiteral("pid")).toInteger();
    e.startedAt = o.value(QStringLiteral("startedAt")).toString();
    e.token = o.value(QStringLiteral("token")).toString();
    if (out) *out = e;
    return true;
}

bool Endpoint::write(const Locations &locations, const QString &appId) const
{
    if (!ensurePrivateDir(locations.runtime)) return false;
    QJsonArray proto;
    for (int p : protocol) proto << p;
    const QJsonObject o{{QStringLiteral("protocol"), proto}, {QStringLiteral("transport"), transport},
                        {QStringLiteral("address"), address}, {QStringLiteral("pid"), pid},
                        {QStringLiteral("startedAt"), startedAt}, {QStringLiteral("token"), token}};
    QSaveFile f(locations.endpointPath(appId));
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
    return f.commit();
}

static QString shortHash(const QString &s)
{
    quint64 h = 0xcbf29ce484222325ULL;
    for (const char c : s.toUtf8()) {
        h ^= quint8(c);
        h *= 0x100000001b3ULL;
    }
    return QStringLiteral("%1").arg(h & 0xffffffffffffULL, 12, 16, QLatin1Char('0'));
}

QString socketAddress(const Locations &locations, const QString &appId)
{
#ifdef Q_OS_WIN
    const QString hash = shortHash(qEnvironmentVariable("USERNAME") + QLatin1Char('|') + locations.runtime);
    return QStringLiteral("\\\\.\\pipe\\arcade-%1-%2").arg(hash, appId);
#else
    const QString path = QDir(locations.runtime).filePath(appId + QStringLiteral(".sock"));
    if (path.toUtf8().size() <= 100) return path;
    // A hashed name in a private arcade-<uid>/ under the first of
    // XDG_RUNTIME_DIR, TMPDIR and /tmp that keeps the path short (SPEC §4.1).
    const QString name = shortHash(locations.runtime + QLatin1Char('|') + appId) + QStringLiteral(".sock");
    QStringList bases;
    for (const char *variable : {"XDG_RUNTIME_DIR", "TMPDIR"}) {
        const QString value = qEnvironmentVariable(variable);
        if (!value.isEmpty() && QDir::isAbsolutePath(value)) bases.append(value);
    }
    bases.append(QStringLiteral("/tmp"));
    for (const QString &base : bases) {
        const QString dir = QDir(base).filePath(QStringLiteral("arcade-%1").arg(geteuid()));
        const QString candidate = QDir(dir).filePath(name);
        if (candidate.toUtf8().size() > 100) continue;
        // Another local user may have created it first: never listen in a folder
        // that is not ours and private (same rule as the Rust transport).
        return ensurePrivateDir(dir) ? candidate : QString();
    }
    return QString();
#endif
}

// ---- Server ----------------------------------------------------------------

struct Responder::State {
    QPointer<Server> server;
    QPointer<QLocalSocket> socket;
    qint64 requestId = 0;
    QString peerId;
    QString jobId;
    std::shared_ptr<std::atomic_bool> cancel;
    bool answered = false;
    bool finished = false;
    std::function<void()> onDone;
    ~State()
    {
        if (!answered && socket) socket->write(errorLine(requestId, Error::make(QStringLiteral("internal"), QStringLiteral("no answer"))));
        else if (!jobId.isEmpty() && !finished) {
            if (socket)
                socket->write(notificationLine(QStringLiteral("job.done"),
                    {{QStringLiteral("job"), jobId}, {QStringLiteral("status"), QStringLiteral("error")},
                     {QStringLiteral("outputs"), QJsonArray()},
                     {QStringLiteral("error"), Error::make(QStringLiteral("internal"), QStringLiteral("the job ended without a result")).toJson()}}));
            if (server) server->m_jobs.remove(jobId);
        }
    }
};

void Responder::done(const QJsonObject &result) const
{
    if (!d || d->answered) return;
    d->answered = true;
    if (d->socket) d->socket->write(responseLine(d->requestId, result));
    if (d->onDone) d->onDone();
}

void Responder::fail(const Error &error) const
{
    if (!d || d->answered) return;
    d->answered = true;
    if (d->socket) d->socket->write(errorLine(d->requestId, error));
}

QString Responder::startJob() const
{
    if (!d || d->answered || !d->server) return {};
    d->answered = true;
    d->jobId = QStringLiteral("j-%1").arg(++d->server->m_nextJob);
    d->cancel = std::make_shared<std::atomic_bool>(false);
    d->server->m_jobs.insert(d->jobId, d->cancel);
    if (d->socket) {
        d->server->m_socketJobs[d->socket.data()] << d->jobId;
        d->socket->write(responseLine(d->requestId, QJsonObject{{QStringLiteral("job"), d->jobId}}));
    }
    return d->jobId;
}

void Responder::progress(double fraction, const QString &message) const
{
    if (!d || d->jobId.isEmpty() || d->finished || !d->socket) return;
    QJsonObject p{{QStringLiteral("job"), d->jobId}, {QStringLiteral("message"), message}};
    if (fraction >= 0) p.insert(QStringLiteral("fraction"), qBound(0.0, fraction, 1.0));
    d->socket->write(notificationLine(QStringLiteral("job.progress"), p));
}

void Responder::finish(const QJsonObject &result) const
{
    if (!d || d->jobId.isEmpty() || d->finished) return;
    d->finished = true;
    QJsonObject p = result;
    p.insert(QStringLiteral("job"), d->jobId);
    if (d->cancel && d->cancel->load()) {
        p = {{QStringLiteral("job"), d->jobId}, {QStringLiteral("status"), QStringLiteral("cancelled")}, {QStringLiteral("outputs"), QJsonArray()},
             {QStringLiteral("error"), Error::make(QStringLiteral("cancelled"), QStringLiteral("cancelled")).toJson()}};
    } else {
        p.insert(QStringLiteral("status"), QStringLiteral("success"));
        if (!p.contains(QStringLiteral("outputs"))) p.insert(QStringLiteral("outputs"), QJsonArray());
    }
    if (d->socket) d->socket->write(notificationLine(QStringLiteral("job.done"), p));
    if (d->server) d->server->m_jobs.remove(d->jobId);
}

void Responder::finishError(const Error &error) const
{
    if (!d || d->jobId.isEmpty() || d->finished) return;
    d->finished = true;
    const QString status = error.code == u"cancelled" || (d->cancel && d->cancel->load()) ? QStringLiteral("cancelled") : QStringLiteral("error");
    const QJsonObject p{{QStringLiteral("job"), d->jobId}, {QStringLiteral("status"), status}, {QStringLiteral("outputs"), QJsonArray()},
                        {QStringLiteral("message"), error.message}, {QStringLiteral("error"), error.toJson()}};
    if (d->socket) d->socket->write(notificationLine(QStringLiteral("job.done"), p));
    if (d->server) d->server->m_jobs.remove(d->jobId);
}

bool Responder::cancelled() const { return d && d->cancel && d->cancel->load(); }
QString Responder::peerId() const { return d ? d->peerId : QString(); }

Server::Server(const QString &appId, const QString &version, const Locations &locations, QObject *parent)
    : QObject(parent), m_appId(appId), m_version(version), m_locations(locations)
{
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&m_server, &QLocalServer::newConnection, this, &Server::onConnection);
}

Server::~Server() { stop(); }

bool Server::start(QString *error)
{
    if (m_server.isListening()) return true;
    if (!ensurePrivateDir(m_locations.runtime)) {
        if (error) *error = QStringLiteral("cannot create the private runtime directory %1").arg(m_locations.runtime);
        return false;
    }
    {
        Error e;
        if (Client::connect(m_locations, m_appId, m_appId, m_version, HelloTimeoutMs, &e)) {
            if (error) *error = QStringLiteral("%1 is already serving the Link").arg(m_appId);
            return false;
        }
    }
    const QString address = socketAddress(m_locations, m_appId);
    if (address.isEmpty()) {
        if (error) *error = QStringLiteral("the socket folder in /tmp is not private to this user");
        return false;
    }
    QLocalServer::removeServer(address); // a dead process may leave its socket behind
    if (!m_server.listen(address)) {
        if (error) *error = m_server.errorString();
        return false;
    }
    m_token = newToken();
    Endpoint ep;
    ep.protocol = supportedProtocols();
#ifdef Q_OS_WIN
    ep.transport = QStringLiteral("pipe");
#else
    ep.transport = QStringLiteral("unix");
#endif
    ep.address = m_server.fullServerName();
    ep.pid = QCoreApplication::applicationPid();
    ep.startedAt = nowRfc3339();
    ep.token = m_token;
    if (!ep.write(m_locations, m_appId)) {
        m_server.close();
        if (error) *error = QStringLiteral("cannot write the endpoint file");
        return false;
    }
    return true;
}

void Server::stop()
{
    if (!m_server.isListening()) return;
    Endpoint ep;
    if (Endpoint::read(m_locations, m_appId, &ep) && ep.token == m_token) QFile::remove(m_locations.endpointPath(m_appId));
    for (auto &flag : m_jobs) flag->store(true);
    m_server.close();
    const auto sockets = m_authed.keys();
    for (QLocalSocket *s : sockets) {
        // QLocalServer owns the sockets. Its member destructor runs after our
        // maps are destroyed, so no socket callback may still capture this.
        s->disconnect(this);
        s->abort();
        s->deleteLater();
    }
    m_socketJobs.clear();
    m_authed.clear();
    m_topics.clear();
}

QStringList Server::methods() const
{
    QStringList out;
    if (settings) out << QStringLiteral("app.settings");
    if (restart) out << QStringLiteral("app.restart");
    if (menu) out << QStringLiteral("app.menu");
    if (menuInvoke) out << QStringLiteral("app.menu.invoke");
    if (shortcutsSet) out << QStringLiteral("app.shortcuts.set");
    if (settingsExport) out << QStringLiteral("app.settings.export");
    if (settingsImport) out << QStringLiteral("app.settings.import");
    return out;
}

void Server::notifyMenuChanged()
{
    const auto n = notificationLine(QStringLiteral("app.changed"), {{QStringLiteral("app"), m_appId}, {QStringLiteral("menu"), true}});
    for (auto it = m_topics.cbegin(); it != m_topics.cend(); ++it)
        if (it.value().contains(QStringLiteral("app.changed")) || it.value().contains(QStringLiteral("*"))) it.key()->write(n);
}

void Server::publishEvent(const QString &event, const QJsonObject &data)
{
    const QByteArray n = notificationLine(QStringLiteral("app.event"), {{QStringLiteral("app"), m_appId}, {QStringLiteral("event"), event}, {QStringLiteral("data"), data}});
    for (auto it = m_topics.cbegin(); it != m_topics.cend(); ++it)
        if (it.value().contains(QStringLiteral("app.event")) || it.value().contains(QStringLiteral("*"))) it.key()->write(n);
}

void Server::notifyChanged()
{
    const QByteArray n = notificationLine(QStringLiteral("app.changed"), {{QStringLiteral("app"), m_appId}});
    for (auto it = m_topics.cbegin(); it != m_topics.cend(); ++it)
        if (it.value().contains(QStringLiteral("app.changed")) || it.value().contains(QStringLiteral("*"))) it.key()->write(n);
}

// Sockets are 0600 in a 0700 folder; this is the second check. Windows
// pipes created with UserAccessOption admit only the owner already.
static bool peerIsSameUser(QLocalSocket *socket)
{
#if defined(Q_OS_LINUX)
    struct ucred cred {};
    socklen_t len = sizeof cred;
    return getsockopt(int(socket->socketDescriptor()), SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0 && cred.uid == geteuid();
#elif defined(Q_OS_UNIX)
    uid_t uid = 0;
    gid_t gid = 0;
    return getpeereid(int(socket->socketDescriptor()), &uid, &gid) == 0 && uid == geteuid();
#else
    Q_UNUSED(socket);
    return true;
#endif
}

void Server::onConnection()
{
    while (QLocalSocket *socket = m_server.nextPendingConnection()) {
        if (!peerIsSameUser(socket)) {
            socket->abort();
            socket->deleteLater();
            continue;
        }
        m_authed.insert(socket, false);
        connect(socket, &QLocalSocket::readyRead, this, [this, socket] { onReadable(socket); });
        connect(socket, &QLocalSocket::disconnected, this, [this, socket] {
            for (const QString &job : m_socketJobs.value(socket))
                if (auto flag = m_jobs.value(job)) flag->store(true); // nobody is left to receive it
            m_socketJobs.remove(socket);
            m_authed.remove(socket);
            m_topics.remove(socket);
            socket->deleteLater();
        });
        // A connection that never says hello is dropped (a one-off timer
        // per connection, not an idle cost).
        QTimer::singleShot(2000, socket, [this, socket] {
            if (!m_authed.value(socket, true)) socket->disconnectFromServer();
        });
        if (socket->bytesAvailable()) onReadable(socket);
    }
}

void Server::onReadable(QLocalSocket *socket)
{
    while (socket->canReadLine()) {
        const QByteArray raw = socket->readLine(MaxLineBytes + 1);
        if (raw.trimmed().isEmpty()) continue;
        QJsonObject m;
        if (classify(raw, &m) != Kind::Request) continue;
        handle(socket, m);
    }
    if (socket->bytesAvailable() > MaxLineBytes) socket->disconnectFromServer();
}

void Server::handle(QLocalSocket *socket, const QJsonObject &m)
{
    const qint64 id = m.value(QStringLiteral("id")).toInteger();
    const QString method = m.value(QStringLiteral("method")).toString();
    const QJsonObject params = m.value(QStringLiteral("params")).toObject();
    if (!m_authed.value(socket)) {
        if (method != u"hello" || params.value(QStringLiteral("token")).toString() != m_token || m_token.isEmpty()) {
            socket->write(errorLine(id, Error::make(QStringLiteral("denied"), QStringLiteral("denied"), QStringLiteral("token"))));
            socket->flush();
            socket->disconnectFromServer();
            return;
        }
        QList<int> theirs;
        for (const auto &v : params.value(QStringLiteral("protocol")).toArray()) theirs << v.toInt();
        // A hello without `protocol` comes from a legacy peer, which speaks 1.
        if (!params.contains(QStringLiteral("protocol"))) theirs << 1;
        const int version = negotiate(theirs, supportedProtocols());
        if (version < 0) {
            socket->write(errorLine(id, Error::make(QStringLiteral("version_mismatch"), QStringLiteral("no common protocol version"))));
            socket->flush();
            socket->disconnectFromServer();
            return;
        }
        m_authed[socket] = true;
        socket->setProperty("arcadePeer", params.value(QStringLiteral("client")).toObject().value(QStringLiteral("id")).toString());
        socket->write(responseLine(id, QJsonObject{{QStringLiteral("server"), QJsonObject{{QStringLiteral("id"), m_appId}, {QStringLiteral("version"), m_version}}},
                                                   {QStringLiteral("protocol"), version}}));
        return;
    }
    if (method == u"describe") {
        socket->write(responseLine(id, QJsonObject{{QStringLiteral("actions"), describe ? describe() : QJsonArray()}, {QStringLiteral("methods"), QJsonArray::fromStringList(methods())}}));
    } else if (method == u"invoke") {
        Responder r;
        r.d = std::make_shared<Responder::State>();
        r.d->server = this;
        r.d->socket = socket;
        r.d->requestId = id;
        r.d->peerId = socket->property("arcadePeer").toString();
        if (invoke) invoke(params, r);
        else r.fail(Error::make(QStringLiteral("unavailable"), QStringLiteral("no actions"), QStringLiteral("no actions")));
    } else if (method == u"job.cancel") {
        const auto flag = m_jobs.value(params.value(QStringLiteral("job")).toString());
        if (flag) flag->store(true);
        socket->write(responseLine(id, QJsonObject{{QStringLiteral("cancelled"), bool(flag)}}));
    } else if (method == u"subscribe") {
        QStringList topics;
        for (const auto &t : params.value(QStringLiteral("topics")).toArray()) topics << t.toString();
        m_topics.insert(socket, topics);
        socket->write(responseLine(id, QJsonObject{{QStringLiteral("topics"), QJsonArray::fromStringList(topics)}}));
    } else if (method == u"unsubscribe") {
        QStringList topics = m_topics.value(socket);
        for (const auto &t : params.value(QStringLiteral("topics")).toArray()) topics.removeAll(t.toString());
        m_topics.insert(socket, topics);
        socket->write(responseLine(id, QJsonObject{{QStringLiteral("topics"), QJsonArray::fromStringList(topics)}}));
    } else if (method == u"app.status") {
        QJsonObject details = status ? status() : QJsonObject();
        if (trayState) details.insert(QStringLiteral("tray"), trayState());
        socket->write(responseLine(id, QJsonObject{{QStringLiteral("id"), m_appId}, {QStringLiteral("version"), m_version},
                                                   {QStringLiteral("pid"), QCoreApplication::applicationPid()},
                                                   {QStringLiteral("protocol"), ProtocolVersion}, {QStringLiteral("busy"), busy()},
                                                   {QStringLiteral("jobs"), m_jobs.size()},
                                                   {QStringLiteral("status"), details}}));
    } else if (method == u"app.activate") {
        if (activate && activate()) socket->write(responseLine(id, QJsonObject{{QStringLiteral("activated"), true}}));
        else socket->write(errorLine(id, Error::make(QStringLiteral("unavailable"), QStringLiteral("cannot activate"), QStringLiteral("this app has no window to show"))));
    } else if (method == u"app.quit") {
        if (busy() && !params.value(QStringLiteral("force")).toBool()) {
            socket->write(errorLine(id, Error::make(QStringLiteral("busy"), QStringLiteral("jobs are running"))));
        } else {
            socket->write(responseLine(id, QJsonObject{{QStringLiteral("quitting"), true}}));
            socket->flush();
            if (quit) QTimer::singleShot(0, this, [this] { quit(); });
        }
    } else if (method == u"app.restart" && restart) {
        const QString mode = params.value(QStringLiteral("mode")).toString(QStringLiteral("normal"));
        Error error;
        if ((params.contains(QStringLiteral("mode")) && !params.value(QStringLiteral("mode")).isString()) ||
            (mode != u"normal" && mode != u"force"))
            error = Error::make(QStringLiteral("denied"), QStringLiteral("invalid_mode"), QStringLiteral("invalid_mode"));
        else if (busy() && mode != u"force") error = Error::make(QStringLiteral("busy"), QStringLiteral("jobs are running"));
        else if (restartReady) error = restartReady(mode);
        if (error.isError()) socket->write(errorLine(id, error));
        else {
            socket->write(responseLine(id, QJsonObject{{QStringLiteral("restarting"), true}}));
            socket->flush();
            QTimer::singleShot(0, this, [this, mode] { if (restart) restart(mode); });
        }
    } else {
        MethodHandler handler;
        if (method == u"app.settings") handler = settings;
        else if (method == u"app.menu") handler = menu;
        else if (method == u"app.menu.invoke") handler = menuInvoke;
        else if (method == u"app.shortcuts.set") handler = shortcutsSet;
        else if (method == u"app.settings.export") handler = settingsExport;
        else if (method == u"app.settings.import") handler = settingsImport;
        if (!handler) {
            socket->write(errorLine(id, Error::make(QStringLiteral("unsupported"), QStringLiteral("unknown method %1").arg(method), QStringLiteral("unsupported_method"))));
            return;
        }
        const auto deny = [&](const QString &reason) {
            socket->write(errorLine(id, Error::make(QStringLiteral("denied"), reason, reason)));
        };
        QJsonObject validated = params;
        if (method == u"app.menu.invoke" && params.value(QStringLiteral("id")).toString().isEmpty()) {
            deny(QStringLiteral("invalid_params"));
            return;
        }
        if (method == u"app.shortcuts.set") {
            const auto accelerator = params.value(QStringLiteral("accelerator")).toString();
            if (accelerator.isEmpty()) {
                deny(QStringLiteral("invalid_params"));
                return;
            }
            const auto normalized = Accelerator::normalize(accelerator);
            if (normalized.isEmpty()) {
                deny(QStringLiteral("invalid_accelerator"));
                return;
            }
            if (params.value(QStringLiteral("id")).toString().isEmpty()) {
                deny(QStringLiteral("invalid_params"));
                return;
            }
            validated.insert(QStringLiteral("accelerator"), normalized);
        }
        if (method == u"app.settings.import") {
            bool valid = params.value(QStringLiteral("inputs")).isArray() &&
                         !params.value(QStringLiteral("inputs")).toArray().isEmpty();
            for (const auto &input : params.value(QStringLiteral("inputs")).toArray()) {
                const auto file = input.toObject();
                valid &= input.isObject() && file.value(QStringLiteral("type")) == QJsonValue(QStringLiteral("file/any")) &&
                         file.value(QStringLiteral("path")).isString();
                for (const auto &key : {QStringLiteral("text"), QStringLiteral("html"), QStringLiteral("owner"), QStringLiteral("name")})
                    valid &= !file.contains(key) || file.value(key).isNull() || file.value(key).isString();
                for (const auto &key : {QStringLiteral("paths"), QStringLiteral("hints")}) {
                    if (file.contains(key)) {
                        valid &= file.value(key).isArray();
                        for (const auto &value : file.value(key).toArray()) valid &= value.isString();
                    }
                }
                const auto size = file.value(QStringLiteral("size"));
                if (!size.isUndefined() && !size.isNull())
                    valid &= size.isDouble() && size.toDouble(-1) >= 0 &&
                             size.toDouble() < 18446744073709551616.0 && std::floor(size.toDouble()) == size.toDouble();
            }
            if (!valid) {
                deny(QStringLiteral("invalid_inputs"));
                return;
            }
        }
        Responder r;
        r.d = std::make_shared<Responder::State>();
        r.d->server = this;
        r.d->socket = socket;
        r.d->requestId = id;
        r.d->peerId = socket->property("arcadePeer").toString();
        if (method == u"app.menu.invoke") r.d->onDone = [server = QPointer<Server>(this)] { if (server) server->notifyMenuChanged(); };
        handler(validated, r);
    }
}

// ---- Client ----------------------------------------------------------------

QJsonObject Client::describe(Error *error) { return call(QStringLiteral("describe"), {}, error).toObject(); }
bool Client::settings(Error *error) { return call(QStringLiteral("app.settings"), {}, error).toObject().value(QStringLiteral("opened")).toBool(); }
bool Client::restart(const QString &mode, Error *error)
{
    QJsonObject p;
    if (!mode.isEmpty()) p.insert(QStringLiteral("mode"), mode);
    return call(QStringLiteral("app.restart"), p, error).toObject().value(QStringLiteral("restarting")).toBool();
}
QJsonArray Client::menu(Error *error) { return call(QStringLiteral("app.menu"), {}, error).toObject().value(QStringLiteral("items")).toArray(); }
bool Client::menuInvoke(const QString &id, Error *error)
{
    return call(QStringLiteral("app.menu.invoke"), {{QStringLiteral("id"), id}}, error).toObject().value(QStringLiteral("done")).toBool();
}
QJsonObject Client::shortcutsSet(const QString &id, const QString &accelerator, Error *error)
{
    return call(QStringLiteral("app.shortcuts.set"), {{QStringLiteral("id"), id}, {QStringLiteral("accelerator"), accelerator}}, error).toObject();
}
QJsonArray Client::settingsExport(Error *error) { return call(QStringLiteral("app.settings.export"), {}, error).toObject().value(QStringLiteral("outputs")).toArray(); }
QJsonObject Client::settingsImport(const QJsonArray &inputs, Error *error)
{
    return call(QStringLiteral("app.settings.import"), {{QStringLiteral("inputs"), inputs}}, error).toObject();
}
bool Client::subscribe(const QStringList &topics, Error *error)
{
    Error local;
    call(QStringLiteral("subscribe"), {{QStringLiteral("topics"), QJsonArray::fromStringList(topics)}}, &local);
    if (error) *error = local;
    return !local.isError();
}
bool Client::nextNotification(QJsonObject *out, Error *error, int timeoutMs)
{
    if (!m_notifications.isEmpty()) { if (out) *out = m_notifications.takeFirst(); return true; }
    QJsonObject message;
    if (!readMessage(&message, timeoutMs, error)) return false;
    if (!message.contains(QStringLiteral("id")) && message.contains(QStringLiteral("method"))) {
        if (out) *out = message;
        return true;
    }
    if (error) *error = Error::make(QStringLiteral("internal"), QStringLiteral("expected a notification"));
    return false;
}



Client::~Client() = default;

std::unique_ptr<Client> Client::connect(const Locations &locations, const QString &appId, const QString &myId,
                                        const QString &myVersion, int timeoutMs, Error *error)
{
    const auto notRunning = [&] {
        if (error) *error = Error::make(QStringLiteral("not_running"), QStringLiteral("%1 is not running").arg(appId));
        return nullptr;
    };
    Endpoint ep;
    if (!Endpoint::read(locations, appId, &ep)) return notRunning();
    std::unique_ptr<Client> c(new Client);
    c->m_socket = std::make_unique<QLocalSocket>();
    c->m_socket->connectToServer(ep.address);
    if (!c->m_socket->waitForConnected(timeoutMs)) return notRunning();
    QJsonArray proto;
    for (int p : supportedProtocols()) proto << p;
    Error e;
    const QJsonValue r = c->call(QStringLiteral("hello"),
        {{QStringLiteral("token"), ep.token}, {QStringLiteral("client"), QJsonObject{{QStringLiteral("id"), myId}, {QStringLiteral("version"), myVersion}}},
         {QStringLiteral("protocol"), proto}}, &e, timeoutMs);
    if (e.isError()) {
        if (e.code == u"internal") return notRunning();
        if (error) *error = e;
        return nullptr;
    }
    const QJsonObject server = r.toObject().value(QStringLiteral("server")).toObject();
    c->m_serverId = server.value(QStringLiteral("id")).toString();
    c->m_serverVersion = server.value(QStringLiteral("version")).toString();
    if (!supportedProtocols().contains(r.toObject().value(QStringLiteral("protocol")).toInt())) {
        if (error) *error = Error::make(QStringLiteral("version_mismatch"), QStringLiteral("no common protocol version"));
        return nullptr;
    }
    return c;
}

bool Client::readMessage(QJsonObject *out, int timeoutMs, Error *error)
{
    QElapsedTimer t;
    t.start();
    for (;;) {
        const qsizetype nl = m_buffer.indexOf('\n');
        if (nl >= 0) {
            const QByteArray raw = m_buffer.left(nl + 1);
            m_buffer.remove(0, nl + 1);
            if (raw.trimmed().isEmpty()) continue;
            if (classify(raw, out) == Kind::Invalid) continue;
            return true;
        }
        if (m_buffer.size() > MaxLineBytes) {
            if (error) *error = Error::make(QStringLiteral("too_large"), QStringLiteral("message too large"), {}, MaxLineBytes);
            return false;
        }
        const int left = timeoutMs < 0 ? -1 : int(qMax<qint64>(0, timeoutMs - t.elapsed()));
        if (m_socket->bytesAvailable() == 0 && !m_socket->waitForReadyRead(left)) {
            if (m_socket->state() != QLocalSocket::ConnectedState) {
                if (error) *error = Error::make(QStringLiteral("internal"), QStringLiteral("connection closed"));
            } else if (error) {
                *error = Error::make(QStringLiteral("timeout"), QStringLiteral("no answer in time"));
            }
            return false;
        }
        m_buffer += m_socket->readAll();
    }
}

QJsonValue Client::call(const QString &method, const QJsonObject &params, Error *error, int timeoutMs)
{
    if (error) *error = {};
    const qint64 id = ++m_nextId;
    m_socket->write(requestLine(id, method, params));
    m_socket->waitForBytesWritten(timeoutMs);
    QElapsedTimer t;
    t.start();
    for (;;) {
        QJsonObject m;
        const int left = int(qMax<qint64>(0, timeoutMs - t.elapsed()));
        if (!readMessage(&m, left, error)) return {};
        if (m.contains(QStringLiteral("method"))) {
            if (!m.contains(QStringLiteral("id"))) m_notifications << m;
            continue;
        }
        if (m.value(QStringLiteral("id")).toInteger() != id) continue;
        if (m.contains(QStringLiteral("error"))) {
            if (error) *error = Error::fromJson(m.value(QStringLiteral("error")).toObject());
            return {};
        }
        return m.value(QStringLiteral("result"));
    }
}

bool Client::invoke(const QJsonObject &request, QJsonObject *result, Error *error,
                    const std::function<void(double, const QString &)> &progress, const std::atomic_bool *cancel)
{
    Error e;
    const QJsonObject r = call(QStringLiteral("invoke"), request, &e).toObject();
    if (e.isError()) {
        if (error) *error = e;
        return false;
    }
    const QString job = r.value(QStringLiteral("job")).toString();
    if (job.isEmpty()) {
        if (result) *result = r;
        return true;
    }
    bool cancelSent = false;
    for (;;) {
        if (cancel && cancel->load() && !cancelSent) {
            cancelSent = true;
            m_socket->write(requestLine(++m_nextId, QStringLiteral("job.cancel"), {{QStringLiteral("job"), job}}));
            m_socket->waitForBytesWritten(1000);
        }
        QJsonObject m;
        if (!m_notifications.isEmpty()) {
            m = m_notifications.takeFirst();
        } else {
            Error re;
            // While a cancel flag is supplied, wake every 100 ms to check it.
            if (!readMessage(&m, cancel ? 100 : -1, &re)) {
                if (re.code == u"timeout") continue;
                if (error) *error = Error::make(QStringLiteral("not_running"), QStringLiteral("%1 stopped while working").arg(m_serverId));
                return false;
            }
        }
        const QJsonObject p = m.value(QStringLiteral("params")).toObject();
        if (p.value(QStringLiteral("job")).toString() != job) continue;
        const QString method = m.value(QStringLiteral("method")).toString();
        if (method == u"job.progress") {
            if (progress) progress(p.contains(QStringLiteral("fraction")) ? p.value(QStringLiteral("fraction")).toDouble() : -1.0,
                                   p.value(QStringLiteral("message")).toString());
        } else if (method == u"job.done") {
            const QString status = p.value(QStringLiteral("status")).toString();
            if (status == u"success") {
                if (result) *result = p;
                return true;
            }
            if (error) {
                *error = p.contains(QStringLiteral("error")) ? Error::fromJson(p.value(QStringLiteral("error")).toObject())
                                                             : Error::make(status == u"cancelled" ? QStringLiteral("cancelled") : QStringLiteral("internal"),
                                                                           p.value(QStringLiteral("message")).toString());
            }
            return false;
        }
    }
}

static QJsonObject findAction(const QJsonObject &manifest, const QJsonObject &request)
{
    const QString action = request.value(QStringLiteral("action")).toString();
    const QString preset = request.value(QStringLiteral("preset")).toString();
    QJsonObject plain;
    for (const auto &v : manifest.value(QStringLiteral("actions")).toArray()) {
        const QJsonObject a = v.toObject();
        const QString id = a.value(QStringLiteral("id")).toString();
        if (!preset.isEmpty() && id == action + QLatin1Char('#') + preset) return a;
        if (id == action) plain = a;
    }
    return plain;
}

static bool runOneShot(const QJsonObject &manifest, const QJsonObject &request, QJsonObject *result, Error *error,
                       const std::function<void(double, const QString &)> &progress, const std::atomic_bool *cancel)
{
    QStringList args;
    for (const auto &a : manifest.value(QStringLiteral("launch")).toObject().value(QStringLiteral("invoke")).toArray()) args << a.toString();
    releaseMountHandles();
    QProcess p;
    p.setProcessChannelMode(QProcess::SeparateChannels);
    p.setStandardErrorFile(QProcess::nullDevice());
    detachFromImage(p);
    p.start(manifest.value(QStringLiteral("executable")).toString(), args);
    if (!p.waitForStarted(LaunchTimeoutMs)) {
        if (error) *error = Error::make(QStringLiteral("launch_failed"), p.errorString());
        return false;
    }
    p.write(requestLine(1, QStringLiteral("invoke"), request));
    p.closeWriteChannel();
    QByteArray buffer;
    for (;;) {
        if (cancel && cancel->load()) {
            p.kill();
            p.waitForFinished(1000);
            if (error) *error = Error::make(QStringLiteral("cancelled"), QStringLiteral("cancelled"));
            return false;
        }
        const bool more = p.waitForReadyRead(100);
        buffer += p.readAllStandardOutput();
        qsizetype nl;
        while ((nl = buffer.indexOf('\n')) >= 0) {
            const QByteArray raw = buffer.left(nl + 1);
            buffer.remove(0, nl + 1);
            QJsonObject m;
            const Kind k = classify(raw, &m);
            if (k == Kind::Response) {
                p.waitForFinished(1000);
                if (m.contains(QStringLiteral("error"))) {
                    if (error) *error = Error::fromJson(m.value(QStringLiteral("error")).toObject());
                    return false;
                }
                if (result) *result = m.value(QStringLiteral("result")).toObject();
                return true;
            }
            if (k == Kind::Notification && m.value(QStringLiteral("method")).toString() == u"job.progress" && progress) {
                const QJsonObject pr = m.value(QStringLiteral("params")).toObject();
                progress(pr.contains(QStringLiteral("fraction")) ? pr.value(QStringLiteral("fraction")).toDouble() : -1.0,
                         pr.value(QStringLiteral("message")).toString());
            }
        }
        if (!more && p.state() == QProcess::NotRunning) {
            if (error) *error = Error::make(QStringLiteral("internal"), QStringLiteral("one-shot process ended without a result"));
            return false;
        }
    }
}

bool invokeAction(const Locations &locations, const QString &myId, const QString &myVersion, const QJsonObject &manifest,
                  const QJsonObject &request, QJsonObject *result, Error *error,
                  const std::function<void(double, const QString &)> &progress, const std::atomic_bool *cancel,
                  const std::function<void()> &onLaunching)
{
    const QString appId = manifest.value(QStringLiteral("id")).toString();
    const QString name = manifest.value(QStringLiteral("name")).toString();
    if (!manifest.value(QStringLiteral("settings")).toObject().value(QStringLiteral("linkEnabled")).toBool(true)) {
        if (error) *error = Error::make(QStringLiteral("denied"), QStringLiteral("link disabled"), QStringLiteral("disabled"));
        return false;
    }
    const QJsonObject action = findAction(manifest, request);
    if (action.isEmpty()) {
        if (error) *error = Error::make(QStringLiteral("unavailable"), QStringLiteral("no such action"));
        return false;
    }
    if (!action.value(QStringLiteral("available")).toBool(true)) {
        const QString reason = action.value(QStringLiteral("reason")).toString();
        if (error) *error = Error::make(QStringLiteral("unavailable"), reason, reason);
        return false;
    }
    // Send each input as a type the target's card names (a `.csv` goes to an older app as `file/spreadsheet`).
    const QJsonObject adapted = adaptInputs(request, action.value(QStringLiteral("accepts")).toArray());
    if (auto c = Client::connect(locations, appId, myId, myVersion)) return c->invoke(adapted, result, error, progress, cancel);
    const QJsonValue invokeArgs = manifest.value(QStringLiteral("launch")).toObject().value(QStringLiteral("invoke"));
    if (!action.value(QStringLiteral("interactive")).toBool() && invokeArgs.isArray())
        return runOneShot(manifest, adapted, result, error, progress, cancel);
    const QString exe = manifest.value(QStringLiteral("executable")).toString();
    if (!QFileInfo(exe).isFile()) {
        if (error) *error = Error::make(QStringLiteral("not_installed"), QStringLiteral("%1 is not installed").arg(name));
        return false;
    }
    if (onLaunching) onLaunching();
    QStringList args;
    for (const auto &a : manifest.value(QStringLiteral("launch")).toObject().value(QStringLiteral("background")).toArray()) args << a.toString();
    releaseMountHandles();
    QProcess launch;
    launch.setProgram(exe);
    launch.setArguments(args);
    detachFromImage(launch);
    if (!launch.startDetached()) {
        if (error) *error = Error::make(QStringLiteral("launch_failed"), QStringLiteral("could not start %1").arg(name));
        return false;
    }
    QElapsedTimer t;
    t.start();
    // A bounded wait during a user-initiated launch (not idle polling).
    while (t.elapsed() < LaunchTimeoutMs) {
        if (auto c = Client::connect(locations, appId, myId, myVersion)) return c->invoke(adapted, result, error, progress, cancel);
        QThread::msleep(20);
    }
    if (error) *error = Error::make(QStringLiteral("launch_failed"), QStringLiteral("%1 did not start in time").arg(name));
    return false;
}

QString appState(const Locations &locations, const Registry &registry, const QString &appId, const QString &myId, QString *version)
{
    const QJsonObject m = registry.app(appId);
    if (m.isEmpty()) return QStringLiteral("NotInstalled");
    if (version) *version = m.value(QStringLiteral("version")).toString();
    if (auto c = Client::connect(locations, appId, myId, {})) {
        if (version && !c->serverVersion().isEmpty()) *version = c->serverVersion();
        return QStringLiteral("Running");
    }
    return QStringLiteral("Installed");
}

} // namespace ArcadeLink
