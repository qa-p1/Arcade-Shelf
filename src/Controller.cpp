#include "Controller.h"
#include "ArcadeSound.h"
#include "ArcadeInstall.h"
#include "ArcadePaths.h"
#include "core/ShelfSearch.h"
#include <QQuickWindow>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QCoreApplication>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QPointer>
#include <QSaveFile>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QScreen>
#include <QJsonDocument>
#include <QDropEvent>
#include <QDragEnterEvent>
#include <QCryptographicHash>
#include <QFileDialog>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QJSValue>
#include <thread>

namespace Shelf {
namespace {
// A text content's words: inline, or in the file a large one is handed over as.
QString contentText(const QJsonObject &content)
{
    if (content.contains("path")) {
        QFile file(content["path"].toString());
        if (file.open(QIODevice::ReadOnly) && file.size() <= 16 * 1024 * 1024) return QString::fromUtf8(file.readAll());
    }
    return content["text"].toString();
}
} // namespace
Controller::Controller(QString root, bool background, QObject *parent)
    : QObject(parent), m_service(new Service(root, nullptr, background)), m_peers(this), m_desktop(this), m_backdrop(this), m_fullscreen(this), m_root(std::move(root)), m_visible(!background)
{
    m_service->moveToThread(&m_thread);
    connect(&m_hotkeyRecorder, &ArcadeLink::Hotkeys::Recorder::heldChanged, this, &Controller::hotkeyHeldChanged);
    connect(&m_hotkeyRecorder, &ArcadeLink::Hotkeys::Recorder::chordRecorded, this, &Controller::hotkeyRecorded);
    connect(&m_hotkeyRecorder, &ArcadeLink::Hotkeys::Recorder::invalidChord, this, &Controller::hotkeyInvalid);
    connect(&m_hotkeyRecorder, &ArcadeLink::Hotkeys::Recorder::cancelled, this, &Controller::hotkeyCancelled);
    connect(&m_hotkeyRecorder, &ArcadeLink::Hotkeys::Recorder::cleared, this, &Controller::hotkeyCleared);
    connect(&m_thread, &QThread::finished, m_service, &QObject::deleteLater);
    connect(&m_backdrop, &Backdrop::changed, this, &Controller::changed);
    // The sound player starts with the first sound; its startup quiet counts from launch.
    m_soundClock.start();
    m_sounds.setStarter([this] {
        return new ArcadeLink::ArcadeSound(AppId, ArcadeLink::Locations::discover(), ArcadeLink::systemSoundOutput(AppId), -m_soundClock.elapsed(),
                                           ArcadeLink::readOsSoundGates, this);
    });
    connect(&m_desktop, &Desktop::dragFinished, this, [this](int action) {
        m_sounds.draggedOut(!m_droppedInside && action != int(Qt::IgnoreAction));
        m_droppedInside = false;
    });
    connect(m_service, &Service::snapshot, this, [this](QJsonArray collections, QJsonArray content, QString active, QJsonObject settings, bool undo, qint64 ownedContentBytes) {
        const bool first = !m_snapshotReceived;
        m_snapshotReceived = true;
        const QString previousShortcut = shortcut();
        const bool previousAlwaysOnTop = alwaysOnTop();
        const QString oldActive = m_active;
        const bool contentsChanged = m_items != content || m_active != active;
        const bool collectionsChanged = m_shelves != collections;
        m_sounds.itemsChanged(int(m_items.size()), int(content.size()), oldActive == active);
        m_shelves = collections;
        m_items = content;
        m_active = active;
        m_settings = settings;
        // The welcome is the empty first collection: it has done its job once something is collected.
        if (m_settings.value("welcomeSeen") == QJsonValue(false) && !content.isEmpty())
            QTimer::singleShot(0, this, &Controller::dismissIntro);
        m_undoAvailable = undo;
        m_ownedContentBytes = ownedContentBytes;
        // An earlier worker snapshot must not roll back an edit that is still
        // queued. Send per-key patches so intervening edits cannot overwrite
        // other preferences when acknowledgements arrive asynchronously.
        for (auto it = m_pendingSettings.begin(); it != m_pendingSettings.end(); ++it)
            m_settings[it.key()] = it.value();
        m_sounds.apply(m_settings["sound"].toObject());
        if (oldActive != active) {
            m_selected.clear();
            m_anchor.clear();
        }
        QSet<QString> existing;
        for (auto v : m_items) existing.insert(v.toObject()["id"].toString());
        m_selected.intersect(existing);
        if (contentsChanged) {
            m_itemsCacheValid = false;
            ++m_selectionRevision;
            if (!m_selected.isEmpty()) prepareSelection();
            emit itemsChanged();
        }
        if (collectionsChanged) emit shelvesChanged();
        m_peers.setEnabled(linkEnabled());
        const auto peerSettings = m_settings["peers"].toObject();
        for (auto it = peerSettings.begin(); it != peerSettings.end(); ++it) m_peers.setPeerEnabled(it.key(), it.value().toBool(true));
        if (first) m_dock = settings["dockEdge"].toString();
        // At start always (a cleared shortcut says "No global shortcut", not "Not registered yet").
        if (first || (previousShortcut != shortcut() && m_appliedShortcut != shortcut())) {
            m_desktop.configureShortcut(shortcut(), ArcadeLink::executablePath());
            m_appliedShortcut = shortcut();
        }
        if (first) m_trayHost.start(linkEnabled());
        else m_trayHost.setLinkEnabled(linkEnabled());
        if (first) applyWindowPreferences();
        else if (previousAlwaysOnTop != alwaysOnTop() && m_window) m_desktop.setAlwaysOnTop(m_window, alwaysOnTop() && !m_settingsOpen);
        emit changed();
    });
    connect(m_service, &Service::settingsSaved, this, [this](QJsonObject changes) {
        for (auto it = changes.begin(); it != changes.end(); ++it)
            if (m_pendingSettings.value(it.key()) == it.value()) m_pendingSettings.remove(it.key());
    });
    connect(m_service, &Service::feedback, this, [this](QString message, bool reveal) {
        feedback(message);
        if (reveal) {
            m_visible = true;
            updateFullscreenPolicy();
            emit changed();
            emit pulse();
        } // No requestActivate on noninteractive add.
    });
    connect(m_service, &Service::showRequested, this, [this](QString, bool settings) { if (settings) showSettings(); else show(); });
    connect(m_service, &Service::toggleRequested, this, &Controller::toggle);
    connect(m_service, &Service::hideRequested, this, &Controller::collapse);
    connect(m_service, &Service::newCollectionRequested, this, &Controller::newCollectionFromTray);
    connect(m_service, &Service::shortcutRequested, this, [this](QString accelerator) {
        m_desktop.rebindShortcut(accelerator, ArcadeLink::executablePath(),
                                 [this, accelerator](QJsonObject result, ArcadeLink::Error error) {
                                     if (!error.isError()) m_appliedShortcut = accelerator;
                                     QMetaObject::invokeMethod(m_service, [this, result, error] { m_service->completeShortcutBinding(result, error); });
                                 });
    });
    connect(&m_trayHost, &ArcadeLink::ArcadeTrayHost::stateChanged, this, [this](QString state) {
        QMetaObject::invokeMethod(m_service, [this, state] { m_service->setTrayState(state); });
    });
    connect(m_service, &Service::pickRequested, this, [this](bool multiple, QStringList types) { m_picking = true; setNativeDragHover(false); m_pickMultiple = multiple; m_pickTypes = types; m_itemsCacheValid = false; clearSelection(); emit itemsChanged(); show(); });
    connect(m_service, &Service::pickEnded, this, [this] { m_picking = false; m_pickTypes.clear(); m_itemsCacheValid = false; clearSelection(); emit itemsChanged(); collapse(); });
    connect(m_service, &Service::quitRequested, qApp, &QCoreApplication::quit);
    connect(m_service, &Service::fatalError, this, [](QString error) { qCritical("Shelf startup failed: %s", qPrintable(error)); QCoreApplication::exit(1); });
    connect(&m_peers, &PeerHub::registryChanged, this, &Controller::changed);
    connect(&m_peers, &PeerHub::busyChanged, this, &Controller::changed);
    connect(&m_peers, &PeerHub::progress, this, [this](double fraction, QString message) { m_progress = fraction; feedback(message); });
    connect(&m_peers, &PeerHub::finished, this, [this](QJsonObject result, ArcadeLink::Error error) {
        m_progress = -1;
        QMetaObject::invokeMethod(m_service, [this] { m_service->release(); });
        if (error.isError()) {
            feedback(error.userMessage("Arcade app"));
            return;
        }
        const QJsonArray outputs = result["outputs"].toArray();
        QJsonArray imports;
        for (auto v : outputs) {
            const auto o = v.toObject();
            const auto type = o["type"].toString();
            if (type.startsWith("file/") || type == "folder/reference" || type.startsWith("text/")) imports << o;
            else if (type.startsWith("structured/") && type != "structured/region" && type != "structured/pipelines") {
                const auto data = o["data"];
                m_analysis = {{"title", type == "structured/file-info" ? "File inspection" : "Analysis results"}, {"message", result["message"]}, {"formatted", QString::fromUtf8(QJsonDocument(data.isArray() ? QJsonDocument(data.toArray()) : QJsonDocument(data.toObject())).toJson(QJsonDocument::Indented))}};
            }
        }
        if (!imports.isEmpty()) QMetaObject::invokeMethod(m_service, [this, imports] { m_service->add(imports); });
        if (!result["message"].toString().isEmpty()) feedback(result["message"].toString());
        else if (imports.isEmpty()) feedback("Action completed.");
        emit changed();
    });
    connect(&m_desktop, &Desktop::activated, this, [this] {
        QMetaObject::invokeMethod(m_service, [this] { m_service->shortcutUsed(); });
        if (!m_expanded) m_firstFrameClock.start();
        toggle();
    });
    connect(m_service, &Service::searchRunRequested, this, [this](QJsonObject item, QString action) {
        if (action == QLatin1String(Search::OpenAction)) openObject(item);
        else if (action == QLatin1String(Search::CopyAction)) copyIds({item.value("id").toString()}, "content");
    });
    connect(&m_desktop, &Desktop::shortcutStatusChanged, this, &Controller::changed);
    connect(&m_fullscreen, &FullscreenGuard::changed, this, &Controller::changed);
    connect(&m_desktop, &Desktop::errorOccurred, this, &Controller::feedback);
    connect(&m_desktop, &Desktop::compositorChanged, this, &Controller::changed);
    connect(&m_desktop, &Desktop::geometryObserved, this, [this](QRect actual, QString screen) {
        auto geometry = m_settings["geometry"].toObject();
        geometry["x"] = actual.x();
        geometry["y"] = actual.y();
        geometry["screen"] = screen;
        geometry["frameWidth"] = actual.width();
        geometry["frameHeight"] = actual.height();
        if (m_expanded) {
            geometry["width"] = actual.width();
            geometry["height"] = actual.height();
        }
        saveSetting("geometry", geometry);
    });
    connect(&m_desktop, &Desktop::moveFinished, this, [this](QRect actual, QString screenName) {
        if (!m_window || !actual.isValid()) return;
        auto geometry = m_settings["geometry"].toObject();
        geometry["x"] = actual.x();
        geometry["y"] = actual.y();
        geometry["screen"] = screenName;
        geometry["frameWidth"] = actual.width();
        geometry["frameHeight"] = actual.height();
        if (m_expanded) {
            geometry["width"] = actual.width();
            geometry["height"] = actual.height();
        }
        saveSetting("geometry", geometry);
        const QString edge = Desktop::nearestEdge(actual, m_desktop.availableGeometry(screenName));
        if (!edge.isEmpty()) dock(edge);
    });
}
Controller::~Controller()
{
    m_trayHost.stop();
    m_peers.cancel();
    if (m_thread.isRunning()) {
        QMetaObject::invokeMethod(m_service, &Service::stop, Qt::BlockingQueuedConnection);
        m_thread.quit();
        m_thread.wait();
    }
}
void Controller::start()
{
    m_thread.start();
    QMetaObject::invokeMethod(m_service, &Service::start);
    m_peers.start();
    // The login entry from before 0.4 (arcade.shelf) moves to dev.arcade.Shelf.
    if (!m_desktop.migrateLoginEntry(ArcadeLink::executablePath()))
        qWarning("Couldn't move the login entry to its new name: %s", qPrintable(m_desktop.lastError()));
}
void Controller::attachWindow(QWindow *window)
{
    if (m_window) m_window->removeEventFilter(this);
    m_window = window;
    m_backdrop.attachWindow(window);
    m_fullscreen.attachWindow(window);
    updateFullscreenPolicy();
    if (!window) return;
    window->installEventFilter(this);
    disconnect(m_frameConnection);
    if (auto *quick = qobject_cast<QQuickWindow *>(window))
        m_frameConnection = connect(quick, &QQuickWindow::frameSwapped, this, [this] {
            if (!m_firstFrameClock.isValid() || !m_expanded) return;
            Service::recordFirstFrame(int(m_firstFrameClock.elapsed()));
            m_firstFrameClock.invalidate(); }, Qt::DirectConnection);
    m_desktop.setAlwaysOnTop(window, alwaysOnTop() && !m_settingsOpen);
    if (!m_settings.isEmpty()) applyWindowPreferences();
}
QRect Controller::settingsGeometry(int width, int height) const
{
    QScreen *screen = m_window && m_window->screen() ? m_window->screen() : QGuiApplication::primaryScreen();
    const QRect usable = screen ? screen->availableGeometry() : QRect(0, 0, 1280, 800);
    const QSize clamped(qMin(qMax(width, 320), usable.width()), qMin(qMax(height, 240), usable.height()));
    return QRect(usable.x() + (usable.width() - clamped.width()) / 2,
                 usable.y() + (usable.height() - clamped.height()) / 2,
                 clamped.width(), clamped.height());
}
void Controller::applyWindowPreferences()
{
    if (!m_window) return;
    const auto g = m_settings["geometry"].toObject();
    m_window->setProperty("panelWidth", qBound(440, g["width"].toInt(640), 2000));
    m_window->setProperty("panelHeight", qBound(350, g["height"].toInt(490), 1600));
    m_desktop.setAlwaysOnTop(m_window, alwaysOnTop() && !m_settingsOpen);
    m_backdrop.setEnabled(backdropEnabled());
    alignWindow(true);
}
QVariantMap Controller::preferences() const
{
    auto preferences = m_settings.toVariantMap();
    const auto locations = ArcadeLink::Locations::discover();
    preferences["dataPath"] = m_root;
    preferences["registryPath"] = locations.registry;
    preferences["runtimePath"] = locations.runtime;
    preferences["handoffPath"] = locations.handoff;
    preferences["version"] = Version;
    preferences["startAtLogin"] = m_startAtLogin;
    preferences["license"] = "MIT · Qt under LGPLv3 (dynamic linking)";
    return preferences;
}
bool Controller::eventFilter(QObject *watched, QEvent *event)
{
    if (watched != m_window || m_picking) return QObject::eventFilter(watched, event);
    // Hover/drag edge reveals stay noninteractive. A deliberate press promotes
    // the panel before normal QML dispatch, preserving the same click's action.
    if (event->type() == QEvent::MouseButtonPress && m_expanded && !m_focusPanel) show();
    // A file can grow, shrink or go away while the panel stays open: coming
    // back to it shows its size and availability now, as opening it does.
    if (event->type() == QEvent::WindowActivate && m_expanded) QMetaObject::invokeMethod(m_service, &Service::refresh);
    if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove) {
        auto *drag = static_cast<QDragMoveEvent *>(event);
        if (event->type() == QEvent::DragEnter && !drag->mimeData()->hasFormat("application/x-arcade-shelf-items")) m_sounds.dragEntered();
        const bool image = drag->mimeData()->hasImage() && !drag->mimeData()->hasUrls();
        setNativeDragHover(image);
        if (image) {
            drag->acceptProposedAction();
            return true;
        }
    } else if (event->type() == QEvent::DragLeave) {
        setNativeDragHover(false);
    } else if (event->type() == QEvent::Drop) {
        setNativeDragHover(false);
        auto *drop = static_cast<QDropEvent *>(event);
        const auto *mime = drop->mimeData();
        if (mime->hasFormat("application/x-arcade-shelf-items")) {
            const auto marker = QJsonDocument::fromJson(mime->data("application/x-arcade-shelf-items")).object();
            const QString profile = QString::fromLatin1(QCryptographicHash::hash(m_root.toUtf8(), QCryptographicHash::Sha256).toHex());
            if (marker["profile"].toString() == profile) {
                m_droppedInside = true;
                QString before;
                QVariant beforeValue;
                QMetaObject::invokeMethod(m_window, "itemBeforeAt", Q_RETURN_ARG(QVariant, beforeValue), Q_ARG(QVariant, drop->position().x()), Q_ARG(QVariant, drop->position().y()));
                before = beforeValue.toString();
                QStringList moving, order;
                for (auto id : marker["ids"].toArray())
                    if (!item(id.toString()).isEmpty()) moving << id.toString();
                for (auto v : m_items)
                    if (!moving.contains(v.toObject()["id"].toString())) order << v.toObject()["id"].toString();
                if (!moving.contains(before)) {
                    int index = order.indexOf(before);
                    if (index < 0) index = order.size();
                    for (const auto &id : moving) order.insert(index++, id);
                    const auto active = m_active;
                    QMetaObject::invokeMethod(m_service, [this, active, order] { m_service->reorder(active, order); });
                    m_sounds.stacked();
                }
                drop->setDropAction(Qt::CopyAction);
                drop->accept();
                return true;
            }
        }
        if (mime->hasImage() && !mime->hasUrls()) {
            stageImage(qvariant_cast<QImage>(mime->imageData()));
            drop->acceptProposedAction();
            return true;
        }
    }
    return QObject::eventFilter(watched, event);
}
QString Controller::activeName() const
{
    for (auto v : m_shelves)
        if (v.toObject()["id"] == m_active) return v.toObject()["name"].toString();
    return "Quick Shelf";
}
bool Controller::eligible(const QJsonObject &o) const
{
    if (!m_picking) return true;
    // A missing original can't be handed to the app that asked.
    if (!o["available"].toBool(true)) return false;
    if (m_pickTypes.isEmpty()) return true;
    const QJsonObject content{{"type", o["type"]}};
    for (const auto &pattern : m_pickTypes)
        if (ArcadeLink::contentMatches(pattern, content)) return true;
    return false;
}
QVariantList Controller::items() const
{
    if (m_itemsCacheValid) return m_itemsCache;
    m_itemsCache.clear();
    m_itemsCache.reserve(m_items.size());
    // The shared ranking orders a filter's matches (an alias first); no filter keeps the shelf's own order.
    for (const int index : Search::filter(m_items, m_filter)) {
        auto o = m_items.at(index).toObject();
        if (!eligible(o)) continue;
        if ((o["type"] == "file/image" || o["type"] == "file/svg") && o["available"].toBool()) o["thumbnail"] = "image://thumb/" + QString::fromLatin1(QUrl::toPercentEncoding(o["path"].toString())) + "?v=" + QString::number(o["modified"].toInteger());
        m_itemsCache << o.toVariantMap();
    }
    m_itemsCacheValid = true;
    return m_itemsCache;
}
QJsonObject Controller::item(QString id) const
{
    for (auto v : m_items)
        if (v.toObject()["id"] == id) return v.toObject();
    return {};
}
QStringList Controller::selectedIds() const
{
    QStringList ids;
    for (auto v : m_items)
        if (m_selected.contains(v.toObject()["id"].toString())) ids << v.toObject()["id"].toString();
    return ids;
}
QJsonArray Controller::cachedContents() const
{
    QJsonArray result, paths;
    QString kind;
    qint64 total = 0;
    for (auto v : m_items) {
        auto o = v.toObject();
        if (!m_selected.contains(o["id"].toString())) continue;
        const QString type = o["type"].toString() == "text/rich" ? QStringLiteral("text/plain") : o["type"].toString();
        if (type.startsWith("file/")) {
            paths << o["path"];
            if (kind.isEmpty()) kind = type;
            else if (kind != type) kind = "file/any";
            total += o["size"].toInteger();
        } else if (type == "folder/reference") result << QJsonObject{{"type", type}, {"path", o["path"]}};
        else {
            QJsonObject c{{"type", type}, {"size", o["size"]}};
            if (o["size"].toInteger() > 256 * 1024) c["path"] = o["path"];
            else c["text"] = o["text"];
            if (type == "text/rich") c["html"] = o["html"];
            result << c;
        }
    }
    if (paths.size() == 1) result.prepend(QJsonObject{{"type", kind}, {"path", paths[0]}, {"size", total}});
    else if (!paths.isEmpty()) result.prepend(QJsonObject{{"type", kind + "[]"}, {"paths", paths}, {"size", total}});
    return result;
}
QVariantList Controller::offers() const { return m_peers.offers(cachedContents()).toVariantList(); }
QVariantList Controller::peers() const
{
    QVariantList rows;
    QSet<QString> known;
    // Names and what each app does with Shelf come from the shared app list, so an app added to it later shows up too.
    const auto catalog = ArcadeLink::Catalog::load(ArcadeLink::Locations::discover());
    for (auto v : m_peers.manifests()) {
        auto o = v.toObject();
        if (o["id"] == AppId) continue;
        const QString id = o["id"].toString();
        known.insert(id);
        rows << QVariantMap{{"id", id}, {"name", o["name"].toString()}, {"about", catalog.pair(AppId, id)}, {"version", o["version"].toString()}, {"installed", true}, {"running", o["running"].toBool()}, {"enabled", m_settings["peers"].toObject()[id].toBool(true)}, {"linkEnabled", o["settings"].toObject()["linkEnabled"].toBool(true)}};
    }
    for (const auto &id : catalog.appIds() + QStringList{ArcadeLink::Ids::Tools})
        if (id != AppId && !known.contains(id)) {
            known.insert(id);
            rows << QVariantMap{{"id", id}, {"name", catalog.name(id)}, {"about", catalog.pair(AppId, id)}, {"installed", false}, {"enabled", true}, {"linkEnabled", false}};
        }
    return rows;
}
QString Controller::shortcutWarning() const
{
    const QString normalized = ArcadeLink::normalizeAccelerator(shortcut());
    for (auto v : m_peers.manifests()) {
        auto app = v.toObject();
        if (app["id"] == AppId) continue;
        for (auto s : app["shortcuts"].toArray())
            if (!normalized.isEmpty() && ArcadeLink::normalizeAccelerator(s.toObject()["accelerator"].toString()) == normalized) return "Used by " + app["name"].toString();
    }
    return {};
}
void Controller::saveSetting(QString key, QJsonValue value)
{
    if (m_settings[key] == value) return;
    m_settings[key] = value;
    m_pendingSettings[key] = value;
    if (key == "sound") m_sounds.apply(value.toObject());
    const QJsonObject patch{{key, value}};
    QMetaObject::invokeMethod(m_service, [this, patch] { m_service->saveSettings(patch); });
    emit changed();
}
void Controller::feedback(QString message)
{
    m_message = std::move(message);
    emit changed();
    // "Copied" shows for 1.5 s as in every Arcade app (STANDARD §8.1), other
    // notes for 5 s; an error stays until the next message.
    if (m_message.isEmpty() || m_message.startsWith(QStringLiteral("Couldn't"))) return;
    const QString shown = m_message;
    QTimer::singleShot(shown.startsWith(QStringLiteral("Copied")) ? 1500 : 5000, this, [this, shown] {
        if (m_message != shown) return;
        m_message.clear();
        emit changed();
    });
}
void Controller::setFilter(QString value)
{
    if (m_filter == value) return;
    m_filter = std::move(value);
    m_itemsCacheValid = false;
    emit itemsChanged();
    emit changed();
}
void Controller::setTheme(QString value)
{
    if (QStringList{"system", "dark", "light"}.contains(value)) saveSetting("theme", value);
}
void Controller::setShortcut(QString value)
{
    if (value.size() > 100) return;
    m_pendingShortcut.clear();
    m_pendingConflict = {};
    saveSetting("shortcut", value);
    // The user chose it (a conflict was shown first): register it, and keep what the desktop says in the status.
    m_desktop.configureShortcut(value, ArcadeLink::executablePath());
    m_appliedShortcut = value;
    emit changed();
}
void Controller::proposeShortcut(QString value)
{
    const QString canonical = ArcadeLink::normalizeAccelerator(value);
    if (canonical.isEmpty()) return;
    QList<QJsonObject> manifests;
    for (const auto v : m_peers.manifests()) manifests << v.toObject();
    QStringList own;
    // Our own saved chord is not a conflict, unless a peer holds it too (then offer to take it back).
    if (!m_appliedShortcut.isEmpty() && shortcutWarning().isEmpty()) own << m_appliedShortcut;
    const auto conflict = ArcadeLink::Hotkeys::check(manifests, AppId, canonical, own);
    // Saved as recorded (Ctrl+Alt+J); the canonical form is only for the comparison.
    if (!conflict.isConflict()) {
        setShortcut(value);
        return;
    }
    m_pendingShortcut = value;
    m_pendingConflict = conflict;
    emit changed();
}
void Controller::overwriteShortcut()
{
    if (m_pendingShortcut.isEmpty() || !m_pendingConflict.canOverwrite()) return;
    const auto taken = m_pendingConflict;
    const QString value = m_pendingShortcut;
    setShortcut(value);
    if (taken.kind != ArcadeLink::Hotkeys::ConflictKind::Arcade) return;
    // The peer gives the chord up off the UI thread; the save above met it still holding the chord, so register again.
    QPointer<Controller> self(this);
    std::thread([self, taken, value] {
        const bool released = ArcadeLink::Hotkeys::releaseFromPeer(ArcadeLink::Locations::discover(), AppId,
                                                                   QCoreApplication::applicationVersion(), taken.appId, taken.shortcutId);
        QMetaObject::invokeMethod(qApp, [self, released, value, taken] {
            if (!self) return;
            if (released && self->shortcut() == value) self->m_desktop.configureShortcut(value, ArcadeLink::executablePath());
            // False covers a closed peer and one too old to clear a shortcut (Link 1.4); both keep the chord.
            else if (!released) self->feedback(taken.appName + " didn't give up " + value + ". Change it in " + taken.appName + ", or choose another.");
        });
    }).detach();
}
void Controller::dismissShortcutConflict()
{
    m_pendingShortcut.clear();
    m_pendingConflict = {};
    emit changed();
}
void Controller::setExpanded(bool value)
{
    if (value) show();
    else collapse();
}
// Settings is its own window: opening or closing it leaves the panel alone,
// except dropping the panel's always-on-top flag while Settings is open so the
// panel never covers its own Settings window.
void Controller::setSettingsOpen(bool value)
{
    if (m_settingsOpen == value) return;
    m_settingsOpen = value;
    if (value) refreshStartAtLogin();
    if (m_window) m_desktop.setAlwaysOnTop(m_window, alwaysOnTop() && !m_settingsOpen);
    emit changed();
}
void Controller::setLinkEnabled(bool value)
{
    saveSetting("linkEnabled", value);
    m_peers.setEnabled(value);
}
void Controller::setAlwaysOnTop(bool value)
{
    saveSetting("alwaysOnTop", value);
    if (m_window) m_desktop.setAlwaysOnTop(m_window, value && !m_settingsOpen);
}
void Controller::setReducedMotion(bool value) { saveSetting("reducedMotion", value); }
void Controller::setBackdropEnabled(bool value)
{
    saveSetting("backdrop", value);
    m_backdrop.setEnabled(value);
}
void Controller::setHoverPeek(bool value) { saveSetting("hoverPeek", value); }
void Controller::toggle()
{
    if (m_expanded) collapse();
    else show();
}
void Controller::alignWindow(bool restore)
{
    // QML must apply the new panel/tab size before the native adapter aligns
    // it. In particular, expanding a right/bottom tab must grow inward.
    QTimer::singleShot(0, this, [this, restore] {
        if (!m_window) return;
        const QVariant width = m_window->property("targetWidth"), height = m_window->property("targetHeight");
        Desktop::Placement placement;
        placement.size = width.isValid() && height.isValid() ? QSize(width.toInt(), height.toInt()) : m_window->size();
        placement.edge = m_dock;
        placement.tab = !m_dock.isEmpty() && !m_expanded;
        placement.restore = restore;
        const auto g = m_settings["geometry"].toObject();
        // The saved frame is whatever Shelf last showed (capsule, tab or panel).
        if (restore && g.contains("x"))
            placement.saved = QRect(g["x"].toInt(), g["y"].toInt(), g["frameWidth"].toInt(m_window->width()), g["frameHeight"].toInt(m_window->height()));
        placement.screen = g["screen"].toString();
        m_desktop.arrange(m_window, placement);
    });
}
void Controller::setNativeDragHover(bool hovering)
{
    if (m_nativeDragHover == hovering) return;
    m_nativeDragHover = hovering;
    emit nativeDragHoverChanged();
}
void Controller::updateFullscreenPolicy()
{
    m_fullscreen.setCollapsed(!m_expanded);
    m_fullscreen.setRequestedVisible(m_visible);
}
void Controller::show()
{
    const bool opening = !m_expanded;
    m_visible = true;
    m_expanded = true;
    m_service->setPanelOpen(true);
    m_focusPanel = true;
    updateFullscreenPolicy();
    emit changed();
    // QWindow::show() on a mapped Wayland window sends unset_maximized, which
    // Hyprland answers by maximizing it. QML already maps it from `visible`.
    if (m_window) {
        if (!m_window->isVisible()) m_window->show();
        m_window->raise();
        m_window->requestActivate();
    }
    if (opening) {
        alignWindow();
        m_sounds.shown();
    }
    QMetaObject::invokeMethod(m_service, &Service::refresh);
}
void Controller::peek()
{
    if (m_expanded || m_dock.isEmpty() || m_picking) return;
    m_visible = true;
    m_expanded = true;
    m_service->setPanelOpen(true);
    m_focusPanel = false;
    updateFullscreenPolicy();
    emit changed();
    if (m_window && !m_window->isVisible()) m_window->show();
    alignWindow();
    QMetaObject::invokeMethod(m_service, &Service::refresh);
}
void Controller::collapse()
{
    if (m_picking) {
        cancelPick();
        return;
    }
    const bool closing = m_expanded;
    m_expanded = false;
    m_service->setPanelOpen(false);
    m_focusPanel = false;
    updateFullscreenPolicy();
    emit changed();
    if (closing) alignWindow();
}
void Controller::acceptDrop(QVariant urls, QString text, QString html)
{
    QJsonArray inputs;
    if (urls.metaType() == QMetaType::fromType<QJSValue>()) urls = urls.value<QJSValue>().toVariant();
    for (auto v : urls.toList()) {
        while (v.metaType() == QMetaType::fromType<QVariant>()) v = v.value<QVariant>();
        if (v.metaType() == QMetaType::fromType<QJSValue>()) v = v.value<QJSValue>().toVariant();
        const QUrl url(v.toUrl());
        if (url.isLocalFile()) inputs << ArcadeLink::fileContent(QDir::toNativeSeparators(url.toLocalFile()));
        else if (url.isValid() && (url.scheme() == "https" || url.scheme() == "http")) inputs << ArcadeLink::textContent("text/url", url.toString());
    }
    if (inputs.isEmpty() && !text.isEmpty()) {
        const QUrl url(text.trimmed());
        QString type = !html.isEmpty() ? "text/rich" : ((url.isValid() && (url.scheme() == "http" || url.scheme() == "https") && !text.contains('\n')) ? "text/url" : "text/plain");
        QJsonObject c = ArcadeLink::textContent(type, text);
        if (!html.isEmpty()) c["html"] = html;
        inputs << c;
    }
    if (inputs.isEmpty()) {
        feedback("Couldn't collect this. Shelf keeps files, folders, images, text and links.");
        return;
    }
    m_sounds.dropStarted();
    QMetaObject::invokeMethod(m_service, [this, inputs] {
        QJsonArray normalized;
        QStringList generated;
        for (auto v : inputs) {
            auto o = v.toObject();
            const auto bytes = o["text"].toString().toUtf8();
            if (o["type"].toString().startsWith("text/") && bytes.size() + o["html"].toString().toUtf8().size() > 256 * 1024) {
                if (bytes.size() > 16 * 1024 * 1024) {
                    m_service->add({});
                    return;
                }
                const QString dir = ArcadeLink::Locations::discover().handoff + "/" + QUuid::createUuid().toString(QUuid::Id128);
                if (!ArcadeLink::ensurePrivateDir(dir)) continue;
                const QString path = dir + "/text.txt";
                QSaveFile file(path);
                if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFile::ReadOwner | QFile::WriteOwner) || file.write(bytes) != bytes.size() || !file.commit()) {
                    QDir().rmdir(dir);
                    continue;
                }
                o.remove("text");
                o["path"] = path;
                o["owner"] = AppId;
                generated << path;
            }
            normalized << o;
        }
        m_service->add(normalized);
        for (const auto &path : generated) {
            QFile::remove(path);
            QDir().rmdir(QFileInfo(path).absolutePath());
        }
    });
}
void Controller::stageImage(QImage image)
{
    if (image.isNull() || image.sizeInBytes() > m_settings["quotaBytes"].toInteger(512 * 1024 * 1024)) {
        feedback("Couldn't keep this image. It is larger than the storage limit in Settings.");
        return;
    }
    m_sounds.dropStarted();
    QMetaObject::invokeMethod(m_service, [this, image] {
        const QString dir = ArcadeLink::Locations::discover().handoff + "/" + QUuid::createUuid().toString(QUuid::Id128);
        if (!ArcadeLink::ensurePrivateDir(dir)) {
            emit m_service->feedback("Couldn't save this image.", false);
            return;
        }
        const QString path = dir + "/image.png";
        if (!image.save(path, "PNG")) {
            QDir().rmdir(dir);
            emit m_service->feedback("Couldn't save this image.", false);
            return;
        }
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
        auto input = ArcadeLink::fileContent(path);
        input["owner"] = AppId;
        m_service->add({input});
        QFile::remove(path);
        QDir().rmdir(dir);
    });
}
void Controller::paste()
{
    const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
    if (mime->hasUrls()) {
        QVariantList urls;
        for (auto url : mime->urls()) urls << url;
        acceptDrop(urls, {}, {});
    } else if (mime->hasImage()) {
        stageImage(qvariant_cast<QImage>(mime->imageData()));
    } else acceptDrop({}, mime->text(), mime->html());
}
void Controller::select(QString id, bool additive, bool range)
{
    if (item(id).isEmpty() || !eligible(item(id))) return;
    if (m_picking && !m_pickMultiple) {
        m_selected = {id};
    } else if (range && !m_anchor.isEmpty()) {
        auto visibleItems = items();
        int a = -1, b = -1;
        for (int i = 0; i < visibleItems.size(); ++i) {
            auto key = visibleItems[i].toMap()["id"].toString();
            if (key == m_anchor) a = i;
            if (key == id) b = i;
        }
        if (!additive) m_selected.clear();
        if (a >= 0 && b >= 0)
            for (int i = qMin(a, b); i <= qMax(a, b); ++i) m_selected.insert(visibleItems[i].toMap()["id"].toString());
    } else {
        if (!additive) m_selected.clear();
        if (additive && m_selected.contains(id)) m_selected.remove(id);
        else m_selected.insert(id);
        m_anchor = id;
    }
    ++m_selectionRevision;
    prepareSelection();
    emit changed();
}
void Controller::prepareSelection()
{
    m_dragContent = {};
    m_dragRevision = -1;
    const auto ids = selectedIds();
    const auto revision = m_selectionRevision;
    QPointer<Controller> guard(this);
    QMetaObject::invokeMethod(m_service, [this, ids, revision, guard] {
        m_service->selectedContents(ids, [guard, revision](QJsonArray content, ArcadeLink::Error error) {
            if (!guard) return;
            QMetaObject::invokeMethod(guard, [guard, revision, content, error] { if (guard && revision == guard->m_selectionRevision && !error.isError()) { guard->m_dragContent = content; guard->m_dragRevision = revision; } });
        });
    });
}
void Controller::selectAll()
{
    if (m_picking && !m_pickMultiple) return;
    m_selected.clear();
    for (auto v : items()) m_selected.insert(v.toMap()["id"].toString());
    ++m_selectionRevision;
    prepareSelection();
    emit changed();
}
void Controller::clearSelection()
{
    m_selected.clear();
    m_dragContent = {};
    m_dragRevision = -1;
    ++m_selectionRevision;
    emit changed();
}
void Controller::removeSelected()
{
    if (m_picking) return;
    auto ids = selectedIds();
    m_sounds.removed(int(ids.size()), int(m_items.size()));
    QMetaObject::invokeMethod(m_service, [this, ids] { m_service->remove(ids); });
    clearSelection();
}
void Controller::undo() { QMetaObject::invokeMethod(m_service, &Service::undo); }
void Controller::openItem(QString id)
{
    const auto o = item(id);
    if (o.isEmpty()) return;
    recordUse({id});
    openObject(o);
}
void Controller::openObject(const QJsonObject &o)
{
    if (!o["available"].toBool(true)) {
        feedback("Couldn't open this item. Its original was moved or deleted.");
        return;
    }
    const QString type = o["type"].toString();
    if (type == "text/url") QDesktopServices::openUrl(QUrl(o["text"].toString()));
    else if (type.startsWith("text/")) showText(o["id"].toString(), o["name"].toString());
    else if (!o["path"].toString().isEmpty()) m_desktop.open(o["path"].toString());
}
// Text has no app of its own to open: the panel shows all of it (a tile holds only its first lines).
void Controller::showText(const QString &id, const QString &name)
{
    QPointer<Controller> guard(this);
    QMetaObject::invokeMethod(m_service, [this, id, name, guard] {
        m_service->selectedContents({id}, [guard, name](QJsonArray content, ArcadeLink::Error error) {
            if (!guard) return;
            QMetaObject::invokeMethod(guard, [guard, name, content, error] {
                if (!guard) return;
                if (error.isError() || content.isEmpty()) {
                    guard->feedback(error.isError() ? error.userMessage("Arcade Shelf") : QStringLiteral("Couldn't open this item."));
                    return;
                }
                guard->m_analysis = {{"title", name.isEmpty() ? QStringLiteral("Text") : name}, {"formatted", contentText(content.first().toObject())}, {"prose", true}};
                guard->show();
                emit guard->changed();
            });
        });
    });
}
void Controller::revealItem(QString id)
{
    auto path = item(id)["path"].toString();
    if (!path.isEmpty()) m_desktop.reveal(path);
}
void Controller::recordUse(const QStringList &ids)
{
    if (ids.isEmpty()) return;
    QMetaObject::invokeMethod(m_service, [this, ids] { m_service->recordUse(ids); });
}
QString Controller::aliasOf(QString id) const { return item(id).value("alias").toString(); }
void Controller::setAlias(QString id, QString alias)
{
    QMetaObject::invokeMethod(m_service, [this, id, alias] { m_service->setAlias(id, alias); });
}
void Controller::dismissIntro()
{
    saveSetting("welcomeSeen", true);
    // The card's own version, not Shelf's: a release without a new card must not bring the old one back.
    saveSetting("whatsNewSeen", whatsNew());
}
void Controller::clearLearned()
{
    QMetaObject::invokeMethod(m_service, [this] { m_service->clearLearned(); });
}
void Controller::copySelected(QString mode)
{
    const auto ids = selectedIds();
    recordUse(ids);
    copyIds(ids, mode);
}
void Controller::copyIds(const QStringList &ids, QString mode)
{
    QPointer<Controller> guard(this);
    QMetaObject::invokeMethod(m_service, [this, ids, mode, guard] {
        m_service->selectedContents(ids, [guard, mode](QJsonArray content, ArcadeLink::Error error) {
            if (!guard) return;
            QMetaObject::invokeMethod(guard, [guard, mode, content, error] {
                if (!guard) return;
                if (error.isError()) {
                    guard->feedback(error.userMessage("Arcade Shelf"));
                    return;
                }
                auto *mime = new QMimeData;
                QList<QUrl> urls;
                QStringList text;
                QString html;
                for (auto v : content) {
                    auto o = v.toObject();
                    const QString type = o["type"].toString();
                    if (type.startsWith("file/") || type == "folder/reference") {
                        if (o.contains("path")) urls << QUrl::fromLocalFile(o["path"].toString());
                        for (auto p : o["paths"].toArray()) urls << QUrl::fromLocalFile(p.toString());
                    } else {
                        text << contentText(o);
                        html += o["html"].toString();
                    }
                }
                if (mode == "paths") {
                    for (auto url : urls) text << QDir::toNativeSeparators(url.toLocalFile());
                } else if (mode == "content" && !urls.isEmpty()) mime->setUrls(urls);
                if (!text.isEmpty()) mime->setText(text.join('\n'));
                if (!html.isEmpty() && mode != "paths") mime->setHtml(html);
                QGuiApplication::clipboard()->setMimeData(mime);
                // The shared feedback (STANDARD §8.1): "Copied", or "Copied 3 paths" / "Copied 3 items".
                const qsizetype n = mode == "paths" ? urls.size() : content.size();
                guard->feedback(n > 1 ? QStringLiteral("Copied %1 %2").arg(n).arg(mode == "paths" ? "paths" : "items") : QStringLiteral("Copied"));
            });
        });
    });
}
void Controller::dragSelected()
{
    // Native drag must begin synchronously within the originating pointer gesture.
    // References and bounded inline text are already cached; no IPC or file read here.
    if (!m_window || m_selected.isEmpty()) return;
    auto contents = cachedContents();
    bool needsPrepared = false;
    for (auto v : m_items)
        if (m_selected.contains(v.toObject()["id"].toString()) && (v.toObject()["type"].toString().startsWith("text/") || v.toObject()["owned"].toBool())) needsPrepared = true;
    if (needsPrepared) {
        if (m_dragRevision != m_selectionRevision) {
            feedback("Preparing selected content. Try again.");
            return;
        }
        contents = m_dragContent;
    }
    recordUse(selectedIds());
    m_droppedInside = false;
    contents << QJsonObject{{"type", "structured/shelf-reorder"}, {"data", QJsonObject{{"profile", QString::fromLatin1(QCryptographicHash::hash(m_root.toUtf8(), QCryptographicHash::Sha256).toHex())}, {"ids", QJsonArray::fromStringList(selectedIds())}}}};
    m_desktop.startDrag(m_window, contents);
}
void Controller::reorderItem(QString id, QString before)
{
    QStringList ids;
    for (auto v : m_items)
        if (v.toObject()["id"] != id) ids << v.toObject()["id"].toString();
    auto at = ids.indexOf(before);
    ids.insert(at < 0 ? ids.size() : at, id);
    auto active = m_active;
    QMetaObject::invokeMethod(m_service, [this, active, ids] { m_service->reorder(active, ids); });
    m_sounds.stacked();
}
void Controller::createShelf(QString name, bool temporary)
{
    QMetaObject::invokeMethod(m_service, [this, name, temporary] { m_service->createShelf(name, temporary); });
}
void Controller::renameShelf(QString id, QString name)
{
    QMetaObject::invokeMethod(m_service, [this, id, name] { m_service->renameShelf(id, name); });
}
void Controller::deleteShelf(QString id)
{
    QMetaObject::invokeMethod(m_service, [this, id] { m_service->deleteShelf(id); });
}
void Controller::switchShelf(QString id)
{
    m_filter.clear();
    clearSelection();
    QMetaObject::invokeMethod(m_service, [this, id] { m_service->switchShelf(id); });
}
void Controller::pinShelf(QString id, bool pin)
{
    QMetaObject::invokeMethod(m_service, [this, id, pin] { m_service->pinShelf(id, pin); });
}
void Controller::moveShelf(QString id, int delta)
{
    QStringList ids;
    for (auto v : m_shelves) ids << v.toObject()["id"].toString();
    int a = ids.indexOf(id);
    if (a < 0) return;
    int b = qBound(0, a + delta, int(ids.size()) - 1);
    ids.move(a, b);
    QMetaObject::invokeMethod(m_service, [this, ids] { m_service->reorderShelves(ids); });
}
void Controller::peerCall(QString app, QString action, QJsonArray inputs, QJsonObject options)
{
    if (busy()) {
        feedback("An action is already running.");
        return;
    }
    m_progress = -1;
    m_peers.invoke(app, action, inputs, options);
    emit changed();
}
void Controller::runPeer(QString app, QString action)
{
    QJsonObject chosen;
    for (auto v : m_peers.offers(cachedContents()))
        if (v.toObject()["app"] == app && v.toObject()["action"] == action) {
            chosen = v.toObject();
            break;
        }
    if (chosen.isEmpty() || !chosen["enabled"].toBool(true)) {
        feedback(chosen["reason"].toString("This action is unavailable."));
        return;
    }
    const auto ids = selectedIds();
    const auto options = chosen["options"].toObject();
    QPointer<Controller> guard(this);
    QMetaObject::invokeMethod(m_service, [this, ids, guard, app, action, options] {
        m_service->retain(ids);
        m_service->selectedContents(ids, [guard, app, action, options](QJsonArray inputs, ArcadeLink::Error error) {
            if (!guard) return;
            QMetaObject::invokeMethod(guard, [guard, app, action, options, inputs, error] { if (!guard) return; if (error.isError()) { guard->feedback(error.userMessage("Arcade Shelf")); QMetaObject::invokeMethod(guard->m_service,&Service::release); } else guard->peerCall(app,action,inputs,options); });
        });
    });
}
void Controller::runSource(QString app, QString action)
{
    if (app == "arcade.wheel" && action == "wheel.add_action") {
        peerCall(app, action, {QJsonObject{{"type", "structured/arcade-action"}, {"data", QJsonObject{{"app", AppId}, {"action", "shelf.show"}, {"version", 1}, {"title", "Show " + activeName()}, {"options", QJsonObject{{"shelf", m_active}}}, {"input", "none"}}}}}, {});
        return;
    }
    for (auto v : m_peers.sources())
        if (v.toObject()["app"] == app && v.toObject()["action"] == action) {
            peerCall(app, action, {}, v.toObject()["options"].toObject());
            return;
        }
    feedback("This action is unavailable.");
}
void Controller::cancelJob() { m_peers.cancel(); }
void Controller::confirmPick()
{
    auto ids = selectedIds();
    QMetaObject::invokeMethod(m_service, [this, ids] { m_service->completePick(ids); });
}
void Controller::cancelPick() { QMetaObject::invokeMethod(m_service, &Service::cancelPick); }
void Controller::showSettings()
{
    setSettingsOpen(true);
    emit settingsRaiseRequested();
}
void Controller::showAbout()
{
    showSettings();
    emit settingsPageRequested(5);
}
void Controller::newCollectionFromTray()
{
    show();
    emit newCollectionRequested();
}
QString Controller::channel() const
{
    static const QString cached = [] {
        QJsonObject receipt; // a missing receipt reads as empty: not installed
        if (!ArcadeLink::ReceiptStore::discover().read(AppId, &receipt)) return QString();
        return receipt.value(QStringLiteral("channel")).toString();
    }();
    return cached;
}
void Controller::openLogsFolder()
{
    QDir().mkpath(logsPath());
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(logsPath())))
        feedback(QStringLiteral("Couldn't open the logs folder. It is %1.").arg(QDir::toNativeSeparators(logsPath())));
}
void Controller::openUserGuide()
{
    QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/qa-p1/Arcade-Shelf/blob/main/docs/user/index.md")));
}
void Controller::openLicences()
{
    // The packaged copy (Windows/Linux share/, macOS Resources/), else the notices online.
    const QString app = QCoreApplication::applicationDirPath();
    for (const QString &folder : {app + QStringLiteral("/share/arcade-shelf/licenses"), app + QStringLiteral("/../share/arcade-shelf/licenses"), app + QStringLiteral("/../Resources/licenses")}) {
        if (QFileInfo(folder).isDir()) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(QDir(folder).absolutePath()));
            return;
        }
    }
    QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/qa-p1/Arcade-Shelf/blob/main/THIRD_PARTY_NOTICES.md")));
}
void Controller::copyDiagnostics()
{
    auto header = ArcadeLink::DiagnosticsHeader::create(AppId, Version, channel().isEmpty() ? QStringLiteral("not installed") : channel());
    header.linkEnabled = linkEnabled();
    header.peersFrom(ArcadeLink::Locations::discover());
    QString text = header.render();
    text += QStringLiteral("Window: %1, %2\n").arg(m_expanded ? QStringLiteral("panel") : m_dock.isEmpty() ? QStringLiteral("capsule")
                                                                                                           : QStringLiteral("docked ") + m_dock,
                                                   m_window ? QGuiApplication::platformName() : QStringLiteral("none"));
    text += QStringLiteral("Backdrop: %1\n").arg(m_backdrop.status());
    text += QStringLiteral("Shortcut: %1\n").arg(platformStatus());
    text += QStringLiteral("Collections: %1, owned content %2 bytes\n").arg(m_shelves.size()).arg(m_ownedContentBytes);
    QGuiApplication::clipboard()->setText(text);
    feedback(QStringLiteral("Copied"));
}
void Controller::restart() { QMetaObject::invokeMethod(m_service, &Service::restartResident); }
void Controller::exportPortableSettings()
{
    const QString path = QFileDialog::getSaveFileName(nullptr, QStringLiteral("Export Arcade Shelf backup"),
                                                      QDir::homePath() + QStringLiteral("/Arcade-Shelf-backup.arcade-shelf"),
                                                      QStringLiteral("Arcade Shelf backup (*.arcade-shelf)"));
    if (path.isEmpty()) return;

    bool includeOwned = false;
    if (m_ownedContentBytes > 0) {
        QMessageBox prompt(QMessageBox::Question, QStringLiteral("Include owned content?"),
                           QStringLiteral("Shelf currently stores %1 of owned content. Include a copy in this backup?\n\n"
                                          "Without it, collections and preferences are exported while owned items are left out. "
                                          "Referenced original files are never copied.")
                               .arg(QLocale().formattedDataSize(m_ownedContentBytes, 1, QLocale::DataSizeSIFormat)),
                           QMessageBox::NoButton);
        auto *metadataOnly = prompt.addButton(QStringLiteral("Metadata only"), QMessageBox::ActionRole);
        auto *includeButton = prompt.addButton(QStringLiteral("Include owned content"), QMessageBox::AcceptRole);
        prompt.addButton(QMessageBox::Cancel);
        prompt.setDefaultButton(metadataOnly);
        prompt.exec();
        if (prompt.clickedButton() != metadataOnly && prompt.clickedButton() != includeButton) return;
        includeOwned = prompt.clickedButton() == includeButton;
    }
    QMetaObject::invokeMethod(m_service, [this, path, includeOwned] { m_service->exportPortableSettings(path, includeOwned); }, Qt::QueuedConnection);
}
void Controller::importPortableSettings()
{
    const QString path = QFileDialog::getOpenFileName(nullptr, QStringLiteral("Import Arcade Shelf backup"),
                                                      QDir::homePath(), QStringLiteral("Arcade Shelf backup (*.arcade-shelf);;All files (*)"));
    if (path.isEmpty()) return;
    QMessageBox confirm(QMessageBox::Warning, QStringLiteral("Replace Shelf data?"),
                        QStringLiteral("This backup replaces your current collections and portable preferences. Existing Shelf-owned content is removed after a successful restore. Referenced original files are never deleted."),
                        QMessageBox::NoButton);
    auto *replace = confirm.addButton(QStringLiteral("Replace current data"), QMessageBox::DestructiveRole);
    confirm.addButton(QMessageBox::Cancel);
    confirm.setDefaultButton(QMessageBox::Cancel);
    confirm.exec();
    if (confirm.clickedButton() != replace) return;
    QMetaObject::invokeMethod(m_service, [this, path] { m_service->importPortableSettings(path); }, Qt::QueuedConnection);
}
void Controller::nativeMove()
{
    if (!m_window) return;
    if (!m_dock.isEmpty()) {
        m_dock.clear();
        saveSetting("dockEdge", QString());
        emit changed();
        // Let the compositor own the ensuing gesture. A deferred restore here
        // would reposition the surface while its native move is in progress.
    }
    m_desktop.move(m_window);
}
void Controller::nativeResize(int edges)
{
    if (m_window) m_desktop.resize(m_window, edges);
}
void Controller::dock(QString edge)
{
    if (!QStringList{"", "left", "right", "top", "bottom"}.contains(edge)) return;
    m_dock = edge;
    saveSetting("dockEdge", edge);
    emit changed();
    alignWindow();
}
void Controller::saveGeometry(int x, int y, int w, int h)
{
    if (!m_snapshotReceived) return;
    QJsonObject geometry{{"x", x}, {"y", y}, {"width", m_expanded ? w : m_settings["geometry"].toObject()["width"].toInt(640)}, {"height", m_expanded ? h : m_settings["geometry"].toObject()["height"].toInt(490)}};
    if (m_window && m_window->screen()) geometry["screen"] = m_window->screen()->name();
    if (QGuiApplication::platformName() != "wayland") saveSetting("geometry", geometry);
    else {
        auto saved = m_settings["geometry"].toObject();
        saved["width"] = geometry["width"];
        saved["height"] = geometry["height"];
        saveSetting("geometry", saved);
    }
    if (m_window) m_desktop.captureGeometry(m_window);
}
QVariantMap Controller::restoreGeometry() const
{
    auto o = m_settings["geometry"].toObject();
    if (!o.contains("width")) o["width"] = 620;
    if (!o.contains("height")) o["height"] = 480;
    o["dockEdge"] = m_dock;
    return o.toVariantMap();
}
void Controller::setPeerEnabled(QString id, bool enabled)
{
    auto p = m_settings["peers"].toObject();
    p[id] = enabled;
    saveSetting("peers", p);
    m_peers.setPeerEnabled(id, enabled);
}
void Controller::getPeer(QString id)
{
    const auto toolsPolicy = m_settings["peers"].toObject()["arcade.tools"].toBool(true);
    if (linkEnabled() && toolsPolicy) {
        for (auto v : m_peers.manifests()) {
            const auto app = v.toObject();
            if (app["id"] != "arcade.tools") continue;
            for (auto a : app["actions"].toArray())
                if (a.toObject()["id"] == "tools.install" && ArcadeLink::actionUsable(app, a.toObject())) {
                    peerCall("arcade.tools", "tools.install", {ArcadeLink::textContent("text/plain", id)}, {{"app", id}});
                    return;
                }
        }
    }
    QDesktopServices::openUrl(QUrl(ArcadeLink::releasesUrl(id)));
}
void Controller::setRetention(int days)
{
    if (days >= 0 && days <= 3650) saveSetting("retentionDays", days);
}
// Size settings use decimal MB (STANDARD §8.1); the setting itself is bytes.
void Controller::setQuota(int mb)
{
    if (mb >= 1 && mb <= 4000) saveSetting("quotaBytes", qint64(mb) * 1024 * 1024);
}
void Controller::setSound(QString key, QVariant value)
{
    saveSetting("sound", ShelfSounds::withChoice(m_settings["sound"].toObject(), key, value));
}
void Controller::setStartAtLogin(bool value)
{
    if (m_desktop.setStartAtLogin(value, ArcadeLink::executablePath())) {
        m_startAtLogin = value;
        saveSetting("startAtLogin", value);
        emit changed();
    } else {
        refreshStartAtLogin();
        feedback(m_desktop.lastError());
    }
}
// The login entry, not the saved preference: Tools and the installer set it
// without touching Shelf's settings, and the desktop can switch it off.
void Controller::refreshStartAtLogin() { m_startAtLogin = m_desktop.startAtLogin(); }
} // namespace Shelf
