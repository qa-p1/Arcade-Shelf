#include "Service.h"
#include "core/Rank.h"
#include "core/ShelfSearch.h"
#include "platform/AppInstaller.h"
#include "ArcadeAccelerator.h"
#include "ArcadePaths.h"
#include <QCoreApplication>
#include <QDir>
#include <QLocale>
#include <QStandardPaths>
#include <QProcess>
#include <QFileInfo>
#include <QMetaMethod>
#include <QDateTime>
#include <QMutex>

namespace Shelf {
QJsonArray publicActions()
{
    const auto action = [](QString id, QString title, QString verb, QJsonArray accepts, QJsonArray produces, QString effect, bool interactive) {
        return QJsonObject{{"id", id}, {"version", 1}, {"title", title}, {"verb", verb}, {"accepts", accepts}, {"produces", produces}, {"effects", QJsonArray{effect}}, {"interactive", interactive}, {"privacy", "local"}};
    };
    // Link 1.1: "Add to Shelf" takes anything a menu or the browser extension can hand over (every file kind, folders,
    // text, links, rich text), runs straight from a menu, and sits below what the item is for. Show and Pick open
    // Shelf itself, so they are offered in searchable lists only.
    auto add = action("shelf.add", "Add to Shelf", "add", {"file/*", "file/*[]", "folder/reference", "text/plain", "text/url", "text/rich"}, {}, "persists", false);
    add.insert("oneClick", true);
    add.insert("output", "none");
    add.insert("rank", QJsonObject{{"*", 15}});
    add.insert("keywords", QJsonArray{"keep", "save for later", "collect", "stash"});
    // The suite's "keep this for later" (Link 1.4 result card: Send to Shelf is its default target).
    add.insert("job", "item.keep");
    auto show = action("shelf.show", "Show Shelf", "show", {}, {}, "opens-ui", true);
    show.insert("surfaces", QJsonArray{"palette"});
    auto pick = action("shelf.pick", "Pick from Shelf", "pick", {}, {"file/*[]", "folder/reference", "text/plain", "text/url"}, "opens-ui", true);
    pick.insert("surfaces", QJsonArray{"palette"});
    return {add, show, pick};
}
QJsonArray trayMenu()
{
    return {QJsonObject{{"id", "new-shelf"}, {"title", "New shelf…"}, {"kind", "action"}, {"enabled", true}, {"effects", QJsonArray{"opens-ui"}}},
            QJsonObject{{"id", "show-shelf"}, {"title", "Show shelf"}, {"kind", "action"}, {"enabled", true}, {"effects", QJsonArray{"opens-ui"}}}};
}
QJsonObject manifest(bool enabled, QString shortcut)
{
    QJsonArray shortcuts;
    const QString canonical = ArcadeLink::Accelerator::normalize(shortcut);
    // SPEC 8.5: a cleared shortcut stays listed with an empty accelerator, so Control and the recorders see it as free.
    shortcuts.append(QJsonObject{{"id", "show-shelf"}, {"accelerator", canonical}});
    QJsonObject document{{"schema", 1}, {"id", AppId}, {"name", "Arcade Shelf"}, {"version", Version}, {"link", QJsonObject{{"protocol", QJsonArray{1}}}}, {"executable", ArcadeLink::executablePath()}, {"launch", QJsonObject{{"background", QJsonArray{"--background"}}}}, {"shortcuts", shortcuts}, {"settings", QJsonObject{{"linkEnabled", enabled}}}, {"actions", enabled ? publicActions() : QJsonArray{}}, {"menu", trayMenu()}, {"logs", QDir::toNativeSeparators(QDir::cleanPath(dataRoot() + QStringLiteral("/logs")))}, {"docs", QJsonObject{{"version", Version}}}, {"events", QJsonArray{QJsonObject{{"id", "item.added"}, {"title", "Something is added to Shelf"}}, QJsonObject{{"id", "shortcut.used"}, {"title", "Arcade Shelf shortcut pressed"}}}}, {"install", ArcadeApp::installMethod(AppId)}};
    // Link 1.4: Find can list Shelf's items beside its files while connections are on.
    if (enabled) document.insert("search", Search::providerManifest());
    return document;
}
QString dataRoot()
{
    const QString override = qEnvironmentVariable("ARCADE_SHELF_HOME");
    if (!override.isEmpty()) return QDir(override).absolutePath();
    // Link's layout: ~/.local/share/arcade/shelf, Arcade\Shelf on Windows,
    // Application Support/Arcade/Shelf on macOS.
    const QString current = ArcadeLink::appDirs(AppId).data;
    // Until the folder from before 0.4 has moved (or if moving it failed),
    // keep using it, so Shelf never starts with an empty collection.
    if (!QFileInfo::exists(current + QStringLiteral("/shelf.sqlite3")))
        for (const auto &legacy : ArcadeLink::legacyDirs(AppId))
            if (legacy.kind == u"data" && QFileInfo::exists(legacy.path + QStringLiteral("/shelf.sqlite3"))) return legacy.path;
    return current;
}

QStringList legacyDataRoots()
{
    QStringList roots;
    if (!qEnvironmentVariable("ARCADE_SHELF_HOME").isEmpty()) return roots;
    for (const auto &legacy : ArcadeLink::legacyDirs(AppId))
        if (legacy.kind == u"data" && QFileInfo(legacy.path).isDir()) roots << legacy.path;
    return roots;
}

QString migrateDataRoot()
{
    if (legacyDataRoots().isEmpty()) return {};
    const auto report = ArcadeLink::migrateAppDirs(AppId);
    if (report.kept.isEmpty()) return {};
    QStringList reasons;
    for (const auto &[path, reason] : report.kept) reasons << path + QStringLiteral(": ") + reason;
    return QStringLiteral("Couldn't move Shelf's items to the new folder. The originals were kept. ") + reasons.join(QStringLiteral("; "));
}
Service::Service(QString root, QObject *parent, bool background) : QObject(parent), m_root(std::move(root)), m_panelOpen(!background)
{
    m_pickTimer.setParent(this);
    m_pickTimer.setInterval(100);
    connect(&m_pickTimer, &QTimer::timeout, this, [this] {
        if (m_picker && m_picker->cancelled()) {
            m_picker->finishError(ArcadeLink::Error::make("cancelled", "Cancelled."));
            m_picker.reset();
            m_pickTimer.stop();
            emit pickEnded();
        }
    });
    m_removalTimer.setParent(this);
    m_removalTimer.setSingleShot(true);
    m_removalTimer.setInterval(30000);
    connect(&m_removalTimer, &QTimer::timeout, this, [this] {
        clearUndo();
        refresh();
    });
}
Service::~Service() { commitRemoval(); }
void Service::start()
{
    m_store = std::make_unique<Store>(m_root);
    QString error;
    if (!m_store->open(&error)) {
        emit fatalError(error);
        return;
    }
    m_installMethod = ArcadeApp::installMethod(AppId);
    const auto controlLocations = ArcadeLink::Locations::under(m_root + "/instance");
    m_control = std::make_unique<ArcadeLink::Server>(AppId, Version, controlLocations);
    configureLifecycle(*m_control);
    m_control->invoke = [this](const QJsonObject &req, const ArcadeLink::Responder &r) {
        const QString action = req["action"].toString();
        if (action == "internal.settings") {
            emit showRequested({}, true);
            r.done({{"message", "Showing settings"}});
        } else if (action == "internal.toggle") {
            emit toggleRequested();
            r.done({});
        } else if (action == "internal.hide") {
            emit hideRequested();
            r.done({});
        } else if (action == "internal.status") {
            r.done({{"link", QJsonObject{{"enabled", m_store->settings()["linkEnabled"].toBool(true)}, {"listening", m_server != nullptr}}}});
        } else if (action == "internal.add") {
            commitRemoval();
            const auto result = m_store->add(req["inputs"].toArray());
            if (result.error.isError()) r.fail(result.error);
            else {
                finishAdd(result, true);
                r.done(result.result);
            }
        } else r.fail(ArcadeLink::Error::make("unsupported_input", "Unknown lifecycle command"));
    };
    if (!m_control->start(&error)) {
        emit fatalError(error);
        return;
    }
    publish();
    refresh();
}
void Service::stop()
{
    // No undo after this: a removal still waiting for one is kept, or the items would be back next time.
    m_retained.clear();
    commitRemoval();
    if (m_store) m_store->remove(std::exchange(m_deferredRemoval, {}));
    cancelPick();
    if (m_shortcutResponder) m_shortcutResponder->fail(ArcadeLink::Error::make("unavailable", "Shelf is stopping."));
    m_shortcutResponder.reset();
    m_server.reset();
    m_control.reset();
    m_store.reset();
}
void Service::publish()
{
    const QJsonObject settings = m_store->settings();
    const bool enabled = settings["linkEnabled"].toBool(true);
    QString error;
    auto currentManifest = manifest(enabled, settings["shortcut"].toString(Store::PreviousDefaultShortcut));
    currentManifest.insert("install", m_installMethod);
    currentManifest.insert("logs", m_root + "/logs");
    ArcadeLink::writeManifest(ArcadeLink::Locations::discover(), currentManifest, &error);
    if (!error.isEmpty()) emit feedback(error, false);
    if (!enabled) {
        cancelPick();
        m_server.reset();
        return;
    }
    if (!m_server) {
        m_server = std::make_unique<ArcadeLink::Server>(AppId, Version, ArcadeLink::Locations::discover());
        m_server->describe = [] { return publicActions(); };
        m_server->invoke = [this](const auto &req, const auto &r) { invoke(req, r); };
        m_server->searchQuery = [this](const QJsonObject &params, const ArcadeLink::Responder &r) { r.done(searchQuery(params)); };
        m_server->searchRun = [this](const QJsonObject &params, const ArcadeLink::Responder &r) { searchRun(params, r); };
        configureLifecycle(*m_server);
        if (!m_server->start(&error)) {
            emit feedback(error, false);
            m_server.reset();
        }
    } else m_server->notifyChanged();
}
bool Service::busy() const
{
    return m_picker.has_value() || m_shortcutResponder.has_value() || !m_retained.isEmpty();
}
void Service::configureLifecycle(ArcadeLink::Server &server)
{
    server.activate = [this] { emit showRequested({}, false); return true; };
    server.quit = [this] { emit quitRequested(); return true; };
    server.status = [this] {
        return QJsonObject{{"mode", m_panelOpen.load() ? "foreground" : "background"},
                           {"shelf", m_store->activeShelf()},
                           {"items", visible(m_store->items(m_store->activeShelf())).size()},
                           {"busy", busy()},
                           {"firstFrameMs", firstFrameJson()}};
    };
    server.trayState = [this] { return m_trayState; };
    server.settings = [this](const auto &, const auto &r) {
        emit showRequested({}, true);
        r.done({{"opened", true}});
    };
    server.restartReady = [this](const QString &mode) {
        if (busy() && mode != "force") return ArcadeLink::Error::make("busy", "Wait for the active Shelf action before restarting.");
        // The successor comes back the way this one is now: panel open or not (SH-7).
        const QStringList args{m_panelOpen.load() ? "--show" : "--background", "--wait-for-exit", QString::number(QCoreApplication::applicationPid())};
        // The replacement runs from a new mount; it mustn't keep this one alive.
        QProcess replacement;
        replacement.setProgram(ArcadeLink::executablePath());
        replacement.setArguments(args);
        ArcadeLink::detachFromImage(replacement);
        if (!replacement.startDetached())
            return ArcadeLink::Error::make("internal", "Couldn't start the replacement Shelf process.");
        return ArcadeLink::Error{};
    };
    server.restart = [this](const QString &) { emit quitRequested(); };
    server.menu = [](const auto &, const auto &r) { r.done({{"items", trayMenu()}}); };
    server.menuInvoke = [this](const QJsonObject &params, const auto &r) {
        const QString id = params["id"].toString();
        if (id == "new-shelf") emit newCollectionRequested();
        else if (id == "show-shelf") emit showRequested({}, false);
        else {
            r.fail(ArcadeLink::Error::make("denied", "Unknown Shelf menu item."));
            return;
        }
        r.done({{"done", true}});
    };
    server.shortcutsSet = [this](const QJsonObject &params, const auto &r) {
        if (params["id"].toString() != "show-shelf") {
            r.fail(ArcadeLink::Error::make("denied", "Unknown global shortcut."));
            return;
        }
        if (m_shortcutResponder) {
            r.fail(ArcadeLink::Error::make("busy", "Another shortcut change is in progress."));
            return;
        }
        if (!isSignalConnected(QMetaMethod::fromSignal(&Service::shortcutRequested))) {
            r.fail(ArcadeLink::Error::make("unavailable", "The shortcut adapter is unavailable."));
            return;
        }
        ArcadeLink::Registry registry(ArcadeLink::Locations::discover());
        registry.refresh();
        const QString owner = registry.shortcutOwner(AppId, params["accelerator"].toString());
        if (!owner.isEmpty()) {
            r.fail(ArcadeLink::Error::make("denied", owner));
            return;
        }
        m_requestedShortcut = params["accelerator"].toString();
        m_shortcutResponder = r;
        emit shortcutRequested(m_requestedShortcut);
    };
    server.settingsExport = [this](const auto &, const auto &r) {
        const QString directory = ArcadeLink::Locations::discover().handoff + "/" + ArcadeLink::newToken();
        const QString path = directory + "/Arcade-Shelf.arcade-shelf";
        QString error;
        if (!ArcadeLink::ensurePrivateDir(directory) || !m_store->exportPortable(path, false, nullptr, nullptr, &error)) {
            QDir(directory).removeRecursively();
            r.fail(ArcadeLink::Error::make("internal", error.isEmpty() ? "Couldn't export Shelf settings." : error));
            return;
        }
        r.done({{"outputs", QJsonArray{QJsonObject{{"type", "file/any"}, {"path", path}, {"owner", AppId}}}}});
    };
    server.settingsImport = [this](const QJsonObject &params, const auto &r) {
        if (busy()) {
            r.fail(ArcadeLink::Error::make("busy", "Wait for the active Shelf action before restoring."));
            return;
        }
        const QJsonArray inputs = params["inputs"].toArray();
        if (inputs.size() != 1) {
            r.fail(ArcadeLink::Error::make("denied", "Supply one Shelf backup file."));
            return;
        }
        const QString path = inputs.first().toObject()["path"].toString();
        const QString handoff = QFileInfo(ArcadeLink::Locations::discover().handoff).canonicalFilePath();
        const QFileInfo file(path);
        if (!QDir::isAbsolutePath(path) || file.isSymLink() || handoff.isEmpty() || !file.canonicalFilePath().startsWith(handoff + "/")) {
            r.fail(ArcadeLink::Error::make("denied", "Import files must be inside the private Arcade handoff directory."));
            return;
        }
        QString error;
        int imported = 0;
        commitRemoval();
        if (!m_store->importPortable(path, &imported, &error)) {
            r.fail(ArcadeLink::Error::make("denied", error));
            return;
        }
        clearUndo();
        refresh();
        r.done({{"imported", true}, {"restartRequired", false}, {"items", imported}});
        // Link's Responder queues the reply; stopping the public server aborts
        // its sockets. Give this one reply a bounded flush grace when restore
        // disables Link, then tear the endpoint down. There is no idle timer.
        QTimer::singleShot(m_store->settings()["linkEnabled"].toBool(true) ? 0 : 50, this, &Service::publish);
    };
}
void Service::completeShortcutBinding(QJsonObject result, ArcadeLink::Error error)
{
    if (!m_shortcutResponder) return;
    if (!error.isError() && !m_store->saveSettings({{"shortcut", m_requestedShortcut}}))
        error = ArcadeLink::Error::make("internal", "Couldn't save the global shortcut.");
    const auto responder = *m_shortcutResponder;
    m_shortcutResponder.reset();
    if (error.isError()) responder.fail(error);
    else {
        publish();
        refresh();
        responder.done(result);
    }
}
void Service::setTrayState(QString state)
{
    if (state != "own" && state != "hosted" && state != "none") return;
    if (m_trayState == state) return;
    m_trayState = std::move(state);
    if (m_control) m_control->notifyChanged();
    if (m_server) m_server->notifyChanged();
}
void Service::restartResident()
{
    if (!m_control) return;
    const auto error = m_control->restartReady("normal");
    if (error.isError()) emit feedback(error.userMessage("Arcade Shelf"), false);
    else m_control->restart("normal");
}
bool Service::target(QString id)
{
    if (id.isEmpty()) return true;
    for (const auto &value : m_store->shelves()) {
        const auto shelf = value.toObject();
        if (shelf["id"] == id || shelf["name"] == id) return m_store->setActiveShelf(shelf["id"].toString());
    }
    return false;
}
void Service::invoke(const QJsonObject &req, const ArcadeLink::Responder &r)
{
    if (!m_store->settings()["linkEnabled"].toBool(true)) {
        r.fail(ArcadeLink::Error::make("denied", "Connections disabled", "disabled"));
        return;
    }
    if (req.contains("version") && (!req["version"].isDouble() || req["version"].toInt() != 1)) {
        r.fail(ArcadeLink::Error::make("version_mismatch", "Unsupported action version"));
        return;
    }
    const QString action = req["action"].toString();
    if (!req["inputs"].isArray() || (req.contains("options") && !req["options"].isObject())) {
        r.fail(ArcadeLink::Error::make("unsupported_input", "Malformed action inputs or options"));
        return;
    }
    const QJsonArray inputs = req["inputs"].toArray();
    const QJsonObject options = req["options"].toObject();
    if (action == "shelf.add") {
        if ((options.contains("shelf") && !options["shelf"].isString()) || (options.contains("reveal") && !options["reveal"].isBool())) {
            r.fail(ArcadeLink::Error::make("unsupported_input", "Invalid add options"));
            return;
        }
        commitRemoval();
        const AddResult result = m_store->add(inputs, options);
        if (result.error.isError()) r.fail(result.error);
        else {
            finishAdd(result, options["reveal"].toBool(true));
            r.done(result.result);
        }
    } else if (action == "shelf.show") {
        if (!inputs.isEmpty() || (options.contains("shelf") && !options["shelf"].isString()) || !target(options["shelf"].toString())) {
            r.fail(ArcadeLink::Error::make("unsupported_input", "Unknown shelf or unexpected input"));
            return;
        }
        refresh();
        emit showRequested(m_store->activeShelf(), false);
        r.done({{"message", "Showing Arcade Shelf"}});
    } else if (action == "shelf.pick") {
        if (m_picker) {
            r.fail(ArcadeLink::Error::make("busy", "A picker is already open"));
            return;
        }
        if (!inputs.isEmpty() || (options.contains("multiple") && !options["multiple"].isBool()) || (options.contains("types") && !options["types"].isArray())) {
            r.fail(ArcadeLink::Error::make("unsupported_input", "Invalid picker options"));
            return;
        }
        m_pickTypes.clear();
        for (const auto &v : options["types"].toArray()) {
            if (!v.isString() || v.toString().isEmpty()) {
                r.fail(ArcadeLink::Error::make("unsupported_input", "Invalid picker type filter"));
                return;
            }
            m_pickTypes << v.toString();
        }
        m_multiple = options["multiple"].toBool(false);
        m_picker = r;
        r.startJob();
        m_pickTimer.start();
        refresh(); // current availability: a missing original is not offered
        emit pickRequested(m_multiple, m_pickTypes);
    } else r.fail(ArcadeLink::Error::make("unsupported_input", "Unknown Shelf action"));
}
QSet<QString> Service::hiddenIds() const
{
    QSet<QString> ids(m_pendingRemoval.begin(), m_pendingRemoval.end());
    for (const auto &id : m_deferredRemoval) ids.insert(id);
    return ids;
}
QJsonArray Service::visible(const QJsonArray &items) const
{
    const auto hidden = hiddenIds();
    if (hidden.isEmpty()) return items;
    QJsonArray shown;
    for (const auto &item : items)
        if (!hidden.contains(item.toObject().value(QStringLiteral("id")).toString())) shown.append(item);
    return shown;
}
void Service::refresh()
{
    if (!m_store) return;
    const QString active = m_store->activeShelf();
    const QJsonArray items = visible(m_store->items(active));
    QJsonArray shelves = m_store->shelves();
    for (const auto &id : hiddenIds()) {
        const QString shelf = m_store->item(id).value(QStringLiteral("shelf")).toString();
        for (auto entry : shelves) {
            auto counted = entry.toObject();
            if (shelf.isEmpty() || counted.value(QStringLiteral("id")).toString() != shelf) continue;
            counted.insert(QStringLiteral("count"), counted.value(QStringLiteral("count")).toInt() - 1);
            entry = counted;
        }
    }
    emit snapshot(shelves, items, active, m_store->settings(), !m_undo.isEmpty() && m_undoShelf == active, m_store->portableOwnedBytes());
}
// An undone removal never touched the store; a finished one is applied here, before anything else changes the
// store (an add would otherwise find the hidden items still there), and its undo ends with it.
void Service::commitRemoval()
{
    m_removalTimer.stop();
    if (m_pendingRemoval.isEmpty()) return;
    const auto ids = std::exchange(m_pendingRemoval, {});
    m_undo.clear();
    m_undoShelf.clear();
    if (m_store) removeNow(ids);
}
void Service::clearUndo()
{
    commitRemoval();
    m_undo.clear();
    m_undoShelf.clear();
}
void Service::finishAdd(const AddResult &result, bool reveal)
{
    if (!result.addedIds.isEmpty()) {
        clearUndo();
        m_undo = result.addedIds;
        m_undoShelf = result.result.value(QStringLiteral("data")).toObject().value(QStringLiteral("shelf")).toObject().value(QStringLiteral("id")).toString();
    }
    refresh();
    announceAdded(result.addedIds);
    emit feedback(result.result["message"].toString(), reveal);
}
QJsonObject Service::addedEvent(Store &store, const QStringList &ids)
{
    QJsonArray files;
    QString url, text;
    for (const auto &id : ids) {
        const QJsonObject item = store.item(id);
        const QString path = item.value(QStringLiteral("path")).toString();
        const QString type = item.value(QStringLiteral("type")).toString();
        if (!path.isEmpty()) files << path;
        else if (type == QStringLiteral("text/url") && url.isEmpty()) url = item.value(QStringLiteral("text")).toString();
        else if (text.isEmpty()) text = item.value(QStringLiteral("text")).toString();
    }
    QJsonObject data;
    if (!files.isEmpty()) data.insert(QStringLiteral("files"), files);
    if (!url.isEmpty()) data.insert(QStringLiteral("url"), url);
    if (!text.isEmpty()) data.insert(QStringLiteral("text"), text);
    return data;
}
void Service::announceAdded(const QStringList &ids)
{
    // Box's Flows can start when something lands on the Shelf. Only apps that asked to hear it get it.
    if (!m_server || ids.isEmpty()) return;
    const QJsonObject data = addedEvent(*m_store, ids);
    if (!data.isEmpty()) m_server->publishEvent(QStringLiteral("item.added"), data);
}
void Service::add(QJsonArray inputs, QJsonObject options)
{
    commitRemoval();
    auto result = m_store->add(inputs, options);
    if (result.error.isError()) emit feedback(result.error.userMessage("Arcade Shelf"), false);
    else finishAdd(result, options["reveal"].toBool(true));
}
void Service::removeNow(QStringList ids)
{
    QStringList safe;
    for (const auto &id : ids) {
        if (m_retained.contains(id)) m_deferredRemoval << id;
        else safe << id;
    }
    if (!m_store->remove(safe)) emit feedback("Couldn't remove the selected items.", false);
}
void Service::remove(QStringList ids)
{
    clearUndo();
    if (ids.isEmpty()) return;
    m_pendingRemoval = ids;
    m_undo = ids;
    m_undoShelf = m_store->activeShelf();
    m_removalTimer.start();
    refresh();
    emit feedback(ids.size() == 1 ? QStringLiteral("Removed 1 item. Undo to bring it back.") : QStringLiteral("Removed %1 items. Undo to bring them back.").arg(ids.size()), false);
}
void Service::undo()
{
    if (m_undo.isEmpty() || m_undoShelf != m_store->activeShelf()) return;
    if (!m_pendingRemoval.isEmpty()) {
        m_removalTimer.stop();
        m_pendingRemoval.clear();
        m_undo.clear();
        m_undoShelf.clear();
        refresh();
        emit feedback("Removal undone.", false);
        return;
    }
    auto ids = std::exchange(m_undo, {});
    m_undoShelf.clear();
    removeNow(ids);
    refresh();
    emit feedback("Last addition undone.", false);
}
void Service::reorder(QString shelf, QStringList ids)
{
    commitRemoval();
    // A removed item an action still uses isn't in the caller's list; it goes last until it is gone.
    for (const auto &id : m_deferredRemoval)
        if (!ids.contains(id) && m_store->item(id).value(QStringLiteral("shelf")).toString() == shelf) ids << id;
    if (!m_store->reorder(shelf, ids)) emit feedback("Couldn't reorder items.", false);
    refresh();
}
void Service::switchShelf(QString id)
{
    if (!target(id)) emit feedback("That shelf is unavailable.", false);
    refresh();
}
void Service::createShelf(QString name, bool temporary)
{
    auto id = m_store->createShelf(name, temporary);
    if (id.isEmpty()) emit feedback("Couldn't create shelf.", false);
    else m_store->setActiveShelf(id);
    refresh();
}
void Service::renameShelf(QString id, QString name)
{
    if (!m_store->renameShelf(id, name)) emit feedback("Couldn't rename shelf.", false);
    refresh();
}
void Service::deleteShelf(QString id)
{
    if (!m_retained.isEmpty()) {
        emit feedback("Wait for the active action before deleting a shelf.", false);
        return;
    }
    if (!m_store->deleteShelf(id)) emit feedback("Couldn't delete Quick Shelf. It's the collection new items go to.", false);
    clearUndo();
    refresh();
}
void Service::pinShelf(QString id, bool pin)
{
    m_store->pinShelf(id, pin);
    refresh();
}
void Service::reorderShelves(QStringList ids)
{
    m_store->reorderShelves(ids);
    refresh();
}
void Service::saveSettings(QJsonObject settings)
{
    if (!m_store->saveSettings(settings)) emit feedback("Couldn't save preferences.", false);
    // Acknowledge the submitted patch before the committed snapshot. The GUI
    // can then stop overlaying its pending values, including failed writes.
    emit settingsSaved(settings);
    publish();
    refresh();
}
void Service::exportPortableSettings(QString path, bool includeOwned)
{
    qint64 includedBytes = 0;
    int omittedItems = 0;
    QString error;
    // What was just removed doesn't belong in a backup made after it.
    commitRemoval();
    refresh();
    if (!m_store || !m_store->exportPortable(path, includeOwned, &includedBytes, &omittedItems, &error)) {
        emit feedback(error.isEmpty() ? QStringLiteral("Couldn't export the Shelf backup.") : error, false);
        return;
    }
    QString message = QStringLiteral("Shelf backup exported.");
    if (!includeOwned && omittedItems > 0)
        message += omittedItems == 1 ? QStringLiteral(" 1 item Shelf keeps itself was left out.") : QStringLiteral(" %1 items Shelf keeps itself were left out.").arg(omittedItems);
    else if (includeOwned)
        message += QStringLiteral(" %1 of owned content included.").arg(QLocale().formattedDataSize(includedBytes, 1, QLocale::DataSizeSIFormat));
    emit feedback(message, false);
}
void Service::importPortableSettings(QString path)
{
    if (busy()) {
        emit feedback("Wait for the active Shelf action before restoring.", false);
        return;
    }
    int importedItems = 0;
    QString error;
    commitRemoval();
    if (!m_store || !m_store->importPortable(path, &importedItems, &error)) {
        emit feedback(error.isEmpty() ? QStringLiteral("Couldn't import the Shelf backup.") : error, false);
        return;
    }
    clearUndo();
    publish();
    refresh();
    emit feedback(importedItems == 1 ? QStringLiteral("Shelf backup restored, with 1 item.") : QStringLiteral("Shelf backup restored, with %1 items.").arg(importedItems), false);
}
void Service::completePick(QStringList ids)
{
    if (!m_picker) return;
    ArcadeLink::Error error;
    auto outputs = m_store->exportItems(ids, m_pickTypes, m_multiple, &error);
    if (error.code == "unavailable") {
        emit feedback("The original is unavailable.", false);
        return;
    }
    if (error.isError()) {
        emit feedback(error.userMessage("Arcade Shelf"), false);
        return;
    }
    if (outputs.isEmpty()) {
        emit feedback("Select an item to continue.", false);
        return;
    }
    m_picker->finish({{"outputs", outputs}, {"message", QString("Picked %1 item%2").arg(ids.size()).arg(ids.size() == 1 ? "" : "s")}});
    m_picker.reset();
    m_pickTimer.stop();
    emit pickEnded();
}
void Service::cancelPick()
{
    if (!m_picker) return;
    m_picker->finishError(ArcadeLink::Error::make("denied", "Cancelled.", "user_cancelled"));
    m_picker.reset();
    m_pickTimer.stop();
    emit pickEnded();
}
void Service::selectedContents(QStringList ids, std::function<void(QJsonArray, ArcadeLink::Error)> callback)
{
    ArcadeLink::Error error;
    auto items = m_store->exportItems(ids, {}, true, &error);
    callback(items, error);
}
void Service::retain(QStringList ids) { m_retained = std::move(ids); }
void Service::release()
{
    m_retained.clear();
    // Already hidden, and their undo is over: just finish the removal.
    const auto ids = std::exchange(m_deferredRemoval, {});
    if (ids.isEmpty()) return;
    if (!m_store->remove(ids)) emit feedback("Couldn't remove the selected items.", false);
    refresh();
}
namespace {
QMutex firstFrameMutex;
FirstFrameStats firstFrames;
} // namespace
void Service::recordFirstFrame(int ms)
{
    QMutexLocker lock(&firstFrameMutex);
    firstFrames.record(ms);
}
QJsonObject Service::firstFrameJson()
{
    QMutexLocker lock(&firstFrameMutex);
    return firstFrames.toJson();
}
void Service::recordUse(QStringList ids)
{
    if (!m_store) return;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    for (const auto &id : ids) m_store->recordUse(id, now);
}
void Service::setAlias(QString id, QString alias)
{
    if (!m_store) return;
    if (!m_store->setAlias(id, alias)) emit feedback(QStringLiteral("Couldn't save that alias. Use one short line."), false);
    refresh();
}
void Service::clearLearned()
{
    if (!m_store) return;
    m_store->clearLearned();
    refresh();
    emit feedback(QStringLiteral("Aliases and usage cleared"), false);
}
void Service::shortcutUsed()
{
    if (m_server) m_server->publishShortcutUsed(QStringLiteral("show-shelf"));
}
QJsonObject Service::searchQuery(const QJsonObject &params)
{
    if (!m_store || !m_store->settings()["linkEnabled"].toBool(true)) return {{"items", QJsonArray{}}};
    const int limit = ArcadeLink::Search::effectiveLimit(params.value(QStringLiteral("limit")));
    return {{"items", Search::query(visible(m_store->allItems()), params.value(QStringLiteral("query")).toString(), limit)}};
}
void Service::searchRun(const QJsonObject &params, const ArcadeLink::Responder &r)
{
    if (!m_store || !m_store->settings()["linkEnabled"].toBool(true)) {
        r.fail(ArcadeLink::Error::make("denied", "Connections disabled", "disabled"));
        return;
    }
    const QString id = params.value(QStringLiteral("item")).toString();
    const QString action = params.value(QStringLiteral("action")).toString();
    // The caller's copy of the row is never trusted: the item is looked up again here.
    QJsonObject item;
    for (const auto &v : visible(m_store->allItems()))
        if (v.toObject().value(QStringLiteral("id")).toString() == id) item = v.toObject();
    if (item.isEmpty()) {
        r.fail(ArcadeLink::Error::make("internal", "That item is no longer on Shelf", "not_found"));
        return;
    }
    if (!Search::knownAction(action)) {
        r.fail(ArcadeLink::Error::make("internal", "Arcade Shelf has no such action", "not_found"));
        return;
    }
    m_store->recordUse(id, QDateTime::currentSecsSinceEpoch());
    if (action == QLatin1String(Search::RemoveAction)) {
        remove({id});
        r.done({{"done", true}});
        return;
    }
    if (action == QLatin1String(Search::OpenAction) && !item.value(QStringLiteral("available")).toBool(true)) {
        r.fail(ArcadeLink::Error::make("unavailable", "Couldn't open this item. Its original was moved or deleted."));
        return;
    }
    emit searchRunRequested(item, action);
    r.done({{"done", true}});
}
} // namespace Shelf
