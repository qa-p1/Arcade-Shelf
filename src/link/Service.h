#pragma once
#include "Identity.h"
#include "core/Store.h"
#include "ArcadeLink.h"
#include <QSet>
#include <QObject>
#include <QTimer>
#include <atomic>
#include <optional>

namespace Shelf {
inline const QString Version = QStringLiteral(SHELF_VERSION);
QJsonArray publicActions();
QJsonArray trayMenu();
QJsonObject manifest(bool enabled = true, QString shortcut = QStringLiteral("Ctrl+Alt+S"));
QString dataRoot();
// The folders Shelf used before 0.4 that still exist (none under ARCADE_SHELF_HOME).
QStringList legacyDataRoots();
// Copies, verifies, then removes the pre-0.4 folder through Link. Returns
// why a folder was kept, or an empty string. Safe to run on every start.
QString migrateDataRoot();

// This object, both servers, and SQLite stay on one dedicated event-loop thread.
class Service : public QObject {
    Q_OBJECT
public:
    explicit Service(QString root, QObject *parent = nullptr, bool background = true);
    ~Service() override;
    // The panel's state, for --status and restart (SH-7): set from the UI thread.
    void setPanelOpen(bool open) { m_panelOpen.store(open); }
    void start();
    void stop();
    void refresh();
    void add(QJsonArray inputs, QJsonObject options = {});
    // What an item.added event says about the items just added: their files, else a link or text.
    static QJsonObject addedEvent(Store &store, const QStringList &ids);
    void remove(QStringList ids);
    void undo();
    void reorder(QString shelf, QStringList ids);
    void switchShelf(QString id);
    void createShelf(QString name, bool temporary);
    void renameShelf(QString id, QString name);
    void deleteShelf(QString id);
    void pinShelf(QString id, bool pin);
    void reorderShelves(QStringList ids);
    void saveSettings(QJsonObject settings);
    void exportPortableSettings(QString path, bool includeOwned);
    void importPortableSettings(QString path);
    void completeShortcutBinding(QJsonObject result, ArcadeLink::Error error = {});
    void setTrayState(QString state);
    void restartResident();
    void completePick(QStringList ids);
    void cancelPick();
    void selectedContents(QStringList ids, std::function<void(QJsonArray, ArcadeLink::Error)> callback);
    void retain(QStringList ids);
    void release();
    // Link 1.4 ranking: one more use of each item (opened, copied, dragged out), an item's alias, forgetting both.
    void recordUse(QStringList ids);
    void setAlias(QString id, QString alias);
    void clearLearned();
    // The shortcut that shows Shelf fired (Link 1.4 app.event shortcut.used, for Tools' tour).
    void shortcutUsed();
    // PERF-3: shortcut to first painted frame, recorded on the UI thread and read by status on this one.
    static void recordFirstFrame(int ms);
    static QJsonObject firstFrameJson();
    // search.query's answer for `params` ({query, limit}), over every collection.
    QJsonObject searchQuery(const QJsonObject &params);
signals:
    void snapshot(QJsonArray shelves, QJsonArray items, QString active, QJsonObject settings,
                  bool undoAvailable, qint64 ownedContentBytes);
    void settingsSaved(QJsonObject changes);
    void feedback(QString message, bool pulse);
    void showRequested(QString shelf, bool settings);
    void toggleRequested();
    void hideRequested();
    void newCollectionRequested();
    void shortcutRequested(QString accelerator);
    void pickRequested(bool multiple, QStringList types);
    void pickEnded();
    void quitRequested();
    void fatalError(QString error);
    // search.run asked to open or copy an item; the UI thread owns the desktop and the clipboard.
    void searchRunRequested(QJsonObject item, QString action);

private:
    void invoke(const QJsonObject &req, const ArcadeLink::Responder &r);
    void searchRun(const QJsonObject &params, const ArcadeLink::Responder &r);
    void publish();
    void configureLifecycle(ArcadeLink::Server &server);
    bool busy() const;
    bool target(QString id);
    void finishAdd(const AddResult &result, bool reveal);
    void announceAdded(const QStringList &ids);
    // One-deep undo, scoped to the collection it happened in. A removal is only hidden until its undo window ends.
    void commitRemoval();
    void clearUndo();
    void removeNow(QStringList ids);
    QString m_root;
    std::unique_ptr<Store> m_store;
    std::unique_ptr<ArcadeLink::Server> m_server, m_control;
    std::optional<ArcadeLink::Responder> m_picker;
    std::optional<ArcadeLink::Responder> m_shortcutResponder;
    QString m_requestedShortcut, m_trayState = QStringLiteral("own"), m_installMethod;
    QTimer m_pickTimer;
    // Items the user removed that the store still holds: the removal can be undone, or a running action uses them.
    QSet<QString> hiddenIds() const;
    QJsonArray visible(const QJsonArray &items) const;
    QStringList m_pickTypes, m_undo, m_retained, m_deferredRemoval, m_pendingRemoval;
    QString m_undoShelf;
    QTimer m_removalTimer;
    bool m_multiple = false;
    std::atomic<bool> m_panelOpen{false};
};
} // namespace Shelf
