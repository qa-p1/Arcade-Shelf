// Arcade Link for Qt (C++20, Qt 6.8+): the same protocol as the Rust crate,
// for Arcade Wheel and Shelf. See SPEC.md. Passes spec/vectors/ (qt/tests).
//
// Vendor qt/ with tools/vendor_qt.py; pin the commit and file checksums.
//
// Threading: Server and Registry live on the thread that creates them and are
// driven by its event loop (no extra threads, no timers while idle).
// Client and invokeAction() block: call them from a worker thread only.
#pragma once

#include <QFileSystemWatcher>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QLocalServer>
#include <QLocalSocket>
#include <QObject>
#include <QPointer>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>

class QProcess;

namespace ArcadeLink {

inline constexpr int ProtocolVersion = 1;
inline constexpr qsizetype MaxLineBytes = 1024 * 1024;
inline constexpr int HelloTimeoutMs = 150;
inline constexpr int LaunchTimeoutMs = 3000;
inline constexpr int SpinnerDelayMs = 150;
QList<int> supportedProtocols();

namespace Ids {
inline const QString Box = QStringLiteral("arcade.box");
inline const QString Lens = QStringLiteral("arcade.lens");
inline const QString Look = QStringLiteral("arcade.look");
inline const QString Wheel = QStringLiteral("arcade.wheel");
inline const QString Clipboard = QStringLiteral("arcade.clipboard");
inline const QString Tools = QStringLiteral("arcade.tools");
inline const QString Shelf = QStringLiteral("arcade.shelf");
inline const QString Find = QStringLiteral("arcade.find");
inline const QString Control = QStringLiteral("arcade.control");
QStringList apps();
}

QString appName(const QString &id);
QString appPitch(const QString &id);
QString releasesUrl(const QString &id);
// What `app` and `peer` do together (compiled; Catalog::pair reads the shared list first).
QString peerDescription(const QString &app, const QString &peer);
// The app's OS identifier (STANDARD.md §10), e.g. dev.arcade.Box; empty for an unknown id.
QString osIdentifier(const QString &id);

// ---- Locations (SPEC §2) ---------------------------------------------------

struct Locations {
    QString registry;
    QString runtime;
    QString handoff;
    static Locations discover();               // honors ARCADE_HOME
    static Locations under(const QString &root);
    QString manifestPath(const QString &appId) const;
    QString endpointPath(const QString &appId) const;
    // The shared app list, next to the registry folder (never inside it).
    QString catalogPath() const;
    // The user's choices about offers (offers.json), next to the registry folder.
    QString offerPrefsPath() const;
    // The suite sound switch, volume and frequent toggle (sound.json), next to the registry folder.
    QString soundPrefsPath() const;
};

// The shared app list (SPEC §3.1), from Arcade-catalog's catalog.json, kept by Arcade Tools at
// Locations::catalogPath(). Every lookup falls back to the compiled value, so each app still works alone.
struct Catalog {
    QList<QJsonObject> apps;
    // Entries with the wrong shape, or an id that isn't arcade.<name>, are skipped; no `apps` array → *ok false.
    static Catalog parse(const QByteArray &json, bool *ok = nullptr);
    static Catalog load(const Locations &locations); // re-read only when the file changes
    QJsonObject app(const QString &id) const;
    QString name(const QString &id) const;
    QString tagline(const QString &id) const;
    QString pair(const QString &app, const QString &peer) const;
    QString releasesUrl(const QString &id) const;
    QStringList appIds() const; // known apps still listed (usual order), then new ones (catalog order); no Tools
    QJsonObject rules;          // corrections to offers (SPEC §5.5); empty when absent
};
// Tools: store a downloaded catalog. Refuses text that isn't a catalog with an app. Returns false on error.
bool writeSharedCatalog(const Locations &locations, const QByteArray &json, bool *changed = nullptr, QString *error = nullptr);

QString currentPlatform();                     // "linux", "windows", "macos"
bool ensurePrivateDir(const QString &dir);     // mkpath + 0700 on Unix

// ---- AppImage start (Rust: childenv::on_startup) ---------------------------
// onStartup: call it first thing in main(). The type-2 runtime gives the app
// an open handle on its mount (fd 1023) that isn't close-on-exec;
// releaseMountHandles makes handles on $APPDIR or any .mount_* directory
// close-on-exec. It also leaves the $APPDIR/usr working directory
// linuxdeploy's AppRun picks for $OWD, so relative command-line paths work.
// The runtime's keep-alive pipe stays inheritable on purpose, so a helper
// started from this app's own image keeps it mounted after the app quits.
// detachFromImage(process) makes a program from anywhere else (the installed
// copy, another Arcade app, a restart through the AppImage file) inherit
// nothing above stdio, so it can't keep this image mounted; the launch
// helpers and ArcadeInstall::reexec apply it.
void onStartup();
void releaseMountHandles();
void detachFromImage(QProcess &process);

// ---- Logs (Rust: logs::capture_stderr) --------------------------------------
// Started from the launcher, at login or by Tools, an app's stderr (and so
// Qt's warnings) often goes to /dev/null, or to NUL or nowhere on Windows.
// captureStderr sends it to
// <dir>/<name>.log instead, keeping one older <name>.log.1 once the log passes
// 1 MiB. A terminal, file, pipe or the journal keeps receiving it. Returns the
// log's path, or an empty string when stderr was left alone or on failure.
bool stderrGoesNowhere();
QString captureStderr(const QString &dir, const QString &name);
QString captureStderrTo(const QString &dir, const QString &name); // no check

// ---- Errors (SPEC §6) ------------------------------------------------------

struct Error {
    QString code;                              // empty: no error
    QString message;
    QString reason;
    qint64 limit = -1;
    bool isError() const { return !code.isEmpty(); }
    // Optional v1 methods may be absent on old servers.
    bool isUnsupported() const;
    // Link 1.4: search.run named an item (or action) the provider no longer has (code not_found).
    bool isNotFound() const;
    QJsonObject toJson() const;
    static Error fromJson(const QJsonObject &o);
    static Error make(const QString &code, const QString &message, const QString &reason = {}, qint64 limit = -1);
    QString userMessage(const QString &appName) const;
};

QString formatLimit(qint64 bytes);
QString standardMessage(const QString &code, const QString &app, const QString &reason = {}, qint64 limit = -1);

// ---- Content (SPEC §5) -----------------------------------------------------

// A refined type's broader type (SPEC §5.1: file/csv → file/spreadsheet), or empty.
QString parentType(const QString &kind);
QStringList ancestorTypes(const QString &kind);
bool isKind(const QString &kind, const QString &of);
// The type to send `offered` as to an action accepting `accepts`: itself if named, else the closest named parent.
QString typeFor(const QJsonArray &accepts, const QString &offered);
QJsonObject adaptInputs(const QJsonObject &request, const QJsonArray &accepts);
bool typeMatches(const QString &accept, const QString &offered);
bool contentMatches(const QString &accept, const QJsonObject &content);
bool acceptsContent(const QJsonArray &accepts, const QJsonObject &content);
bool acceptsType(const QJsonArray &accepts, const QString &offered);
QString fileKindForPath(const QString &path);
QJsonObject fileContent(const QString &path);  // file/<kind> or folder/reference
QJsonObject textContent(const QString &type, const QString &text, const QStringList &hints = {});

// ---- Wire (SPEC §4) --------------------------------------------------------

enum class Kind { Request, Notification, Response, Invalid };
// Parses and validates one line; `out` receives the object when valid.
Kind classify(const QByteArray &line, QJsonObject *out = nullptr);
int negotiate(const QList<int> &client, const QList<int> &server); // -1: none
QByteArray requestLine(qint64 id, const QString &method, const QJsonObject &params);
QByteArray notificationLine(const QString &method, const QJsonObject &params);
QByteArray responseLine(qint64 id, const QJsonValue &result);
QByteArray errorLine(qint64 id, const Error &error);

QString normalizeAccelerator(const QString &accelerator);
QString newToken();                            // 32 random bytes, hex

// ---- Manifests and registry (SPEC §3) --------------------------------------

// Validates schema >= 1 and a non-empty id; unknown fields are kept and ignored.
bool parseManifest(const QByteArray &json, QJsonObject *out, QString *error = nullptr);
// Atomic, only if changed (ignoring writtenAt). Returns true if rewritten.
bool writeManifest(const Locations &locations, QJsonObject manifest, QString *error = nullptr);
QString executablePath();                      // $APPIMAGE or the running binary
// Shown for this content: link enabled, available, on this OS, accepts it.
bool actionOffered(const QJsonObject &manifest, const QJsonObject &action, const QJsonObject &content);
bool actionUsable(const QJsonObject &manifest, const QJsonObject &action);

// "What can I do with this?" (SPEC §5.5), the same rules as Rust's offers module (spec/vectors/offers.json).
// Items are {type, size?, hints?}. Offers are {app, action, title, group?, rank, enabled, reason?, install?, job?,
// preferred?, other?, choose?, pinned?, oneClick?} (absent booleans are false).
QString offerInputType(const QJsonArray &items); // empty: nothing selected, or no shared type
QList<QJsonObject> offers(const QJsonArray &items, const QString &surface, const QList<QJsonObject> &cards,
                          const QJsonObject &rules, const QJsonObject &prefs);
QJsonObject loadOfferPrefs(const Locations &locations); // {} when missing or malformed
bool saveOfferPrefs(const Locations &locations, const QJsonObject &prefs);
// Link 1.1 (SPEC §3). A malformed field reads as absent, as in Rust.
// Where the action is offered: its `surfaces`, else derived from `accepts` (always with "palette").
QStringList actionSurfaces(const QJsonObject &action);
// Marked oneClick, not interactive, and no overwriting, deleting, uploading or command effect.
bool actionIsOneClick(const QJsonObject &action);
// 0–100: the highest `rank` whose pattern takes `kind`; without `rank`, 60 when `featuredFor` takes it.
int actionRankFor(const QJsonObject &action, const QString &kind);

class Registry : public QObject {
    Q_OBJECT
public:
    explicit Registry(const Locations &locations, QObject *parent = nullptr);
    // Re-reads changed manifests (by mtime). Returns whether apps changed.
    bool refresh();
    // Watches the registry and runtime directories with QFileSystemWatcher.
    void watch();
    QList<QJsonObject> apps() const { return m_apps; }  // executable exists
    QJsonObject app(const QString &id) const;
    // "Used by Arcade Box" for an accelerator another app already uses.
    QString shortcutOwner(const QString &me, const QString &accelerator) const;
    const Locations &locations() const { return m_locations; }

signals:
    void changed();                            // apps or running state changed

private:
    struct Entry { qint64 mtime = 0; qint64 size = 0; QJsonObject manifest; bool valid = false; };
    Locations m_locations;
    QHash<QString, Entry> m_entries;
    QList<QJsonObject> m_apps;
    QFileSystemWatcher *m_watcher = nullptr;
};

// ---- Endpoint (SPEC §4.1) --------------------------------------------------

struct Endpoint {
    QList<int> protocol;
    QString transport;
    QString address;
    qint64 pid = 0;
    QString startedAt;
    QString token;
    static bool read(const Locations &locations, const QString &appId, Endpoint *out);
    bool write(const Locations &locations, const QString &appId) const;
};
QString socketAddress(const Locations &locations, const QString &appId);
QString nowRfc3339();

// ---- Search providers and ranking (Link 1.4, SPEC §4.5 and §5.7) -----------
// The same rules as Rust's search and rank modules, pinned by spec/vectors/search.json and rank.json.

namespace Search {
inline constexpr int DefaultLimit = 8;
inline constexpr int MaxLimit = 20;
inline constexpr int ProviderBudgetMs = 80;  // a live provider answers search.query within this
inline constexpr int CallerBudgetMs = 120;   // callers give up after this and never wait to paint
inline constexpr int SnapshotMaxItems = 2000;
inline constexpr qsizetype SnapshotMaxBytes = 512 * 1024;
inline constexpr int SnapshotSchema = 1;

// One SearchItem read leniently, as canonical JSON (absent optional fields left out); {} when it must be dropped
// (no id, title or kind, or no action with an id and title). A malformed optional field reads as absent.
QJsonObject parseItem(const QJsonValue &value);
QJsonArray parseItems(const QJsonValue &value);         // malformed items dropped
QJsonObject defaultAction(const QJsonObject &item);      // the `default` action, else the first
// The manifest `search` field ({mode, title, kinds?}), or {} when absent or malformed.
QJsonObject parseProvider(const QJsonValue &value);
QString providerProblem(const QJsonValue &value);         // empty when well formed
int effectiveLimit(const QJsonValue &limit);              // default 8, clamped to 1..20
// search.run parameters as the provider's handler sees them: {item: "<id>", action, context:{source, interactive,
// reason}}; {} when the item id or action is missing (the server answers denied invalid_params).
QJsonObject runRequest(const QJsonObject &params);
// Rows {app, item} merged by item.mergeKey: [{app, item, others:[{app, item:"<id>", action:{...}}]}]. The owner is the
// higher score (missing counts 0; a tie keeps the earlier row); rows without a mergeKey never merge.
QList<QJsonObject> merge(const QList<QJsonObject> &rows);

// Snapshots: <registry>/../search/<arcade-id>.json, written atomically and only when the items changed.
QString snapshotDir(const Locations &locations);
QString snapshotPath(const Locations &locations, const QString &app);
// The document text for `items` cut to the caps (2000 items, 512 KB).
QByteArray snapshotDocument(const QString &app, const QJsonArray &items, const QString &writtenAt);
bool writeSnapshot(const Locations &locations, const QString &app, const QJsonArray &items, bool *changed = nullptr,
                   QString *error = nullptr);
bool removeSnapshot(const Locations &locations, const QString &app);
// {schema, app, writtenAt, items} or {} when missing, too large, malformed or written for another app.
QJsonObject readSnapshot(const Locations &locations, const QString &app);
QJsonObject parseSnapshot(const QByteArray &json);
} // namespace Search

namespace Rank {
inline constexpr double DefaultHalfLifeDays = 14.0;
inline constexpr int MaxEntries = 512;
inline constexpr double MaxScore = 100.0;

// Lower case, trimmed, inner whitespace collapsed.
QString normalize(const QString &text);
struct Candidate {
    QString title;
    QStringList keywords;
    QStringList aliases;   // the user's and the provider's
    int score = 0;         // the provider's, 0-100
    double frecency = 0;   // Frecency::value
};
// "alias", "title", "prefix", "word", "keyword", "contains", "all" (empty query), or empty: no match.
QString tier(const QString &query, const Candidate &candidate);
// Indices of the matching candidates, best first: tier, then frecency, score, normalized title, input order.
QList<int> order(const QString &query, const QList<Candidate> &candidates);
QString peerKey(const QString &app, const QString &id); // "<app>/<id>"

// Local, per profile, never synced: each pick adds 1, the total halves every half-life, at most MaxScore per key
// and MaxEntries keys. Times are Unix seconds.
class Frecency {
public:
    explicit Frecency(double halfLifeDays = DefaultHalfLifeDays);
    void record(const QString &key, qint64 now);
    double value(const QString &key, qint64 now) const;
    void remove(const QString &key) { m_entries.remove(key); }
    void clear() { m_entries.clear(); }
    int size() const { return int(m_entries.size()); }
    double halfLifeDays() const { return m_halfLifeSecs / 86400.0; }
    QJsonObject toJson() const;                       // {schema, halfLifeDays, entries:{key:{score,last}}}
    static Frecency fromJson(const QJsonObject &json); // malformed entries dropped

private:
    struct Use { double score = 0; qint64 last = 0; };
    double decay(double score, qint64 from, qint64 to) const;
    void forgetLeast(qint64 now);
    double m_halfLifeSecs;
    QHash<QString, Use> m_entries;
};
} // namespace Rank

// PERF-3 (Link 1.4): shortcut to first painted frame over the last 20 shows, for status.firstFrameMs.
class FirstFrameStats {
public:
    static constexpr int BudgetMs = 100;
    static constexpr int Window = 20;
    void record(int ms);
    int last() const { return m_samples.isEmpty() ? -1 : m_samples.last(); }  // -1: none yet
    int p95() const;                                                          // nearest rank; -1: none yet
    int samples() const { return int(m_samples.size()); }
    QJsonObject toJson() const;  // {last, p95, samples}; last and p95 are null before the first show

private:
    QList<int> m_samples;
};

// ---- Server ----------------------------------------------------------------

class Server;

// One invoke's answer: done()/fail() once, or startJob() then progress()
// and finish()/finishError(). Copies share state; safe to keep and answer later.
class Responder {
public:
    void done(const QJsonObject &result) const;
    void fail(const Error &error) const;
    QString startJob() const;
    void progress(double fraction, const QString &message) const;
    void finish(const QJsonObject &result) const;
    void finishError(const Error &error) const;
    bool cancelled() const;
    QString peerId() const;

private:
    friend class Server;
    struct State;
    std::shared_ptr<State> d;
};

class Server : public QObject {
    Q_OBJECT
public:
    Server(const QString &appId, const QString &version, const Locations &locations, QObject *parent = nullptr);
    ~Server() override;

    std::function<QJsonArray()> describe;
    std::function<void(const QJsonObject &request, const Responder &responder)> invoke;
    std::function<QJsonObject()> status;
    std::function<bool()> activate;
    std::function<bool()> quit;

    // Optional methods are advertised only when their callback is assigned.
    // Callbacks run on the Server's event-loop thread; queue slow work to a
    // worker and queue the Responder answer back to this thread.
    using MethodHandler = std::function<void(const QJsonObject &, const Responder &)>;
    MethodHandler settings, menu, menuInvoke, shortcutsSet, settingsExport, settingsImport;
    // Link 1.4 search provider (SPEC §4.5). searchQuery gets {query, limit (effective), context:{source}} and
    // answers {items:[SearchItem]}; the server drops malformed items and keeps at most the limit. searchRun gets
    // Search::runRequest's shape (the item's id only: look it up again) and answers {done:true} or an
    // InvokeResult, or fails with code not_found for an unknown item or action.
    MethodHandler searchQuery, searchRun;
    // restartReady validates before the acknowledgement; restart runs after
    // it is flushed. The app owns successor launch and waiting for this PID.
    std::function<Error(const QString &mode)> restartReady;
    std::function<void(const QString &mode)> restart;
    std::function<QString()> trayState;         // ArcadeTrayHost::state(), if used
    QStringList methods() const;

    // Binds the endpoint. False (with `error`) if a live instance answers or binding fails.
    bool start(QString *error = nullptr);
    void stop();
    bool listening() const { return m_server.isListening(); }
    bool busy() const { return !m_jobs.isEmpty(); }
    void notifyChanged();
    void notifyMenuChanged();
    // Something happened here that another app may act on (SPEC §4.3 app.event): Box's Flows start on these.
    // List each event in the manifest's "events" so it can be chosen.
    void publishEvent(const QString &event, const QJsonObject &data);
    // Link 1.4: one of this app's own global shortcuts fired (app.event "shortcut.used", data.text = its id).
    void publishShortcutUsed(const QString &shortcutId);

private:
    void onConnection();
    void onReadable(QLocalSocket *socket);
    void handle(QLocalSocket *socket, const QJsonObject &message);
    friend class Responder;
    QString m_appId, m_version, m_token;
    Locations m_locations;
    QLocalServer m_server;
    QHash<QLocalSocket *, bool> m_authed;
    QHash<QLocalSocket *, QStringList> m_topics;
    QHash<QString, std::shared_ptr<std::atomic_bool>> m_jobs;
    QHash<QLocalSocket *, QStringList> m_socketJobs;
    qint64 m_nextJob = 0;
};

// ---- Client (blocking; worker threads only) --------------------------------

class Client {
public:
    ~Client();
    static std::unique_ptr<Client> connect(const Locations &locations, const QString &appId, const QString &myId,
                                           const QString &myVersion, int timeoutMs = HelloTimeoutMs, Error *error = nullptr);
    QJsonValue call(const QString &method, const QJsonObject &params, Error *error, int timeoutMs = 30000);
    bool invoke(const QJsonObject &request, QJsonObject *result, Error *error,
                const std::function<void(double, const QString &)> &progress = {},
                const std::atomic_bool *cancel = nullptr);
    QJsonObject describe(Error *error = nullptr);
    bool settings(Error *error = nullptr);
    bool restart(const QString &mode = {}, Error *error = nullptr);
    QJsonArray menu(Error *error = nullptr);
    bool menuInvoke(const QString &id, Error *error = nullptr);
    QJsonObject shortcutsSet(const QString &id, const QString &accelerator, Error *error = nullptr);
    QJsonArray settingsExport(Error *error = nullptr);
    QJsonObject settingsImport(const QJsonArray &inputs, Error *error = nullptr);
    // Link 1.4: a live provider's rows (malformed ones dropped), waiting at most budgetMs. limit < 0: the default.
    QJsonArray searchQuery(const QString &query, const QString &source, int limit = -1,
                           int budgetMs = Search::CallerBudgetMs, Error *error = nullptr);
    // Link 1.4: runs a picked row's action; `item` is the item as received (or its id).
    QJsonObject searchRun(const QJsonValue &item, const QString &action, const QString &source, Error *error = nullptr);
    // Optional subscriptions, read on a worker thread; no polling timer.
    bool subscribe(const QStringList &topics, Error *error = nullptr);
    bool nextNotification(QJsonObject *message, Error *error, int timeoutMs = -1);
    QString serverId() const { return m_serverId; }
    QString serverVersion() const { return m_serverVersion; }

private:
    Client() = default;
    bool readMessage(QJsonObject *out, int timeoutMs, Error *error);
    std::unique_ptr<QLocalSocket> m_socket;
    QByteArray m_buffer;
    qint64 m_nextId = 0;
    QString m_serverId, m_serverVersion;
    QList<QJsonObject> m_notifications;
};

// Lifecycle (SPEC §7): running instance, else one-shot for headless actions,
// else launch in the background and wait. `onLaunching` runs before a launch.
bool invokeAction(const Locations &locations, const QString &myId, const QString &myVersion,
                  const QJsonObject &manifest, const QJsonObject &request, QJsonObject *result, Error *error,
                  const std::function<void(double, const QString &)> &progress = {},
                  const std::atomic_bool *cancel = nullptr, const std::function<void()> &onLaunching = {});
// "Running", "Installed" or "NotInstalled"; `version` receives the running/installed version.
QString appState(const Locations &locations, const Registry &registry, const QString &appId,
                 const QString &myId, QString *version = nullptr);

} // namespace ArcadeLink
