#pragma once
#include "link/Service.h"
#include "link/PeerHub.h"
#include "platform/Desktop.h"
#include "platform/Backdrop.h"
#include "platform/FullscreenGuard.h"
#include "core/ShelfSounds.h"
#include "ArcadeTrayHost.h"
#include "ArcadeHotkeys.h"
#include <QDir>
#include <QObject>
#include <QtQml/qqmlregistration.h>
#include <QSet>
#include <QThread>
#include <QVariantList>
#include <QWindow>
#include <QElapsedTimer>

namespace Shelf {
// The QML root receives the one instance as `required property ShelfController shelf`.
class Controller : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(ShelfController)
    QML_UNCREATABLE("Created by main.cpp")
    Q_PROPERTY(QVariantList items READ items NOTIFY itemsChanged)
    Q_PROPERTY(QVariantList shelves READ shelves NOTIFY shelvesChanged)
    Q_PROPERTY(QVariantList offers READ offers NOTIFY changed)
    Q_PROPERTY(QVariantList sources READ sources NOTIFY changed)
    Q_PROPERTY(QVariantList peers READ peers NOTIFY changed)
    Q_PROPERTY(QString whatsNew READ whatsNew CONSTANT)
    Q_PROPERTY(QVariantMap preferences READ preferences NOTIFY changed)
    Q_PROPERTY(QVariantMap analysisResult READ analysisResult NOTIFY changed)
    // The platform backdrop behind the surface (Backdrop stays out of QML).
    Q_PROPERTY(bool backdropActive READ backdropActive NOTIFY changed)
    Q_PROPERTY(bool backdropSupported READ backdropSupported CONSTANT)
    Q_PROPERTY(QString activeShelf READ activeShelf NOTIFY changed)
    Q_PROPERTY(QString activeName READ activeName NOTIFY changed)
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(QString theme READ theme WRITE setTheme NOTIFY changed)
    Q_PROPERTY(QString shortcut READ shortcut WRITE setShortcut NOTIFY changed)
    Q_PROPERTY(QString defaultShortcut READ defaultShortcut CONSTANT)
    Q_PROPERTY(QString shortcutWarning READ shortcutWarning NOTIFY changed)
    // The conflict for a chord just recorded (Link 1.4, SPEC 8.5): Hotkeys::Conflict::toVariantMap(), or empty.
    Q_PROPERTY(QVariantMap shortcutConflict READ shortcutConflict NOTIFY changed)
    // Windows: a low-level-hook recorder (Win combinations, chords other programs hold). Elsewhere
    // startHotkeyRecording() returns false and QML's key events are used.
    Q_PROPERTY(QString hotkeyHeld READ hotkeyHeld NOTIFY hotkeyHeldChanged)
    Q_PROPERTY(QString platformStatus READ platformStatus NOTIFY changed)
    Q_PROPERTY(QString dockEdge READ dockEdge NOTIFY changed)
    // The remembered edge, also while the panel is open (empty when floating).
    Q_PROPERTY(QString dockedTo READ dockedTo NOTIFY changed)
    Q_PROPERTY(int compositorRadius READ compositorRadius NOTIFY changed)
    Q_PROPERTY(bool composited READ composited NOTIFY changed)
    Q_PROPERTY(int count READ count NOTIFY itemsChanged)
    Q_PROPERTY(int selectedCount READ selectedCount NOTIFY changed)
    Q_PROPERTY(int selectionRevision READ selectionRevision NOTIFY changed)
    Q_PROPERTY(bool expanded READ expanded WRITE setExpanded NOTIFY changed)
    Q_PROPERTY(bool focusPanel READ focusPanel NOTIFY changed)
    Q_PROPERTY(bool nativeDragHover READ nativeDragHover NOTIFY nativeDragHoverChanged)
    Q_PROPERTY(bool visible READ visible NOTIFY changed)
    Q_PROPERTY(bool settingsOpen READ settingsOpen WRITE setSettingsOpen NOTIFY changed)
    Q_PROPERTY(bool picking READ picking NOTIFY changed)
    Q_PROPERTY(bool pickMultiple READ pickMultiple NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool linkEnabled READ linkEnabled WRITE setLinkEnabled NOTIFY changed)
    Q_PROPERTY(bool alwaysOnTop READ alwaysOnTop WRITE setAlwaysOnTop NOTIFY changed)
    Q_PROPERTY(bool reducedMotion READ reducedMotion WRITE setReducedMotion NOTIFY changed)
    Q_PROPERTY(bool backdropEnabled READ backdropEnabled WRITE setBackdropEnabled NOTIFY changed)
    Q_PROPERTY(bool hoverPeek READ hoverPeek WRITE setHoverPeek NOTIFY changed)
    Q_PROPERTY(bool undoAvailable READ undoAvailable NOTIFY changed)
    Q_PROPERTY(qint64 ownedContentBytes READ ownedContentBytes NOTIFY changed)
    Q_PROPERTY(double progress READ progress NOTIFY changed)
    // The install channel from the receipt ("stable", "nightly"); empty when
    // this copy is not installed.
    Q_PROPERTY(QString channel READ channel CONSTANT)
    Q_PROPERTY(QString logsPath READ logsPath CONSTANT)
public:
    explicit Controller(QString root, bool background, QObject *parent = nullptr);
    ~Controller() override;
    void start();
    void attachWindow(QWindow *window);
    QVariantList items() const;
    QVariantList shelves() const { return m_shelves.toVariantList(); }
    QVariantList offers() const;
    QVariantList sources() const { return m_peers.sources().toVariantList(); }
    QVariantList peers() const;
    QVariantMap preferences() const;
    bool backdropActive() const { return m_backdrop.active(); }
    bool backdropSupported() const { return Backdrop::supported(); }
    Q_INVOKABLE QRect settingsGeometry(int width, int height) const;
    Q_INVOKABLE void setBackdropRegion(const QRectF &region, qreal radius) { m_backdrop.setRegion(region, radius); }
    Q_INVOKABLE void setBackdropDark(bool dark) { m_backdrop.setDark(dark); }
    QVariantMap analysisResult() const { return m_analysis.toVariantMap(); }
    QString activeShelf() const { return m_active; }
    QString activeName() const;
    QString filter() const { return m_filter; }
    QString message() const { return m_message; }
    QString theme() const { return m_settings["theme"].toString("system"); }
    QString defaultShortcut() const { return Store::defaultShortcut(); }
    QString shortcut() const { return m_settings["shortcut"].toString(Store::PreviousDefaultShortcut); }
    QString shortcutWarning() const;
    QVariantMap shortcutConflict() const { return m_pendingConflict.isConflict() ? m_pendingConflict.toVariantMap() : QVariantMap{}; }
    QString hotkeyHeld() const { return m_hotkeyRecorder.held(); }
    Q_INVOKABLE bool startHotkeyRecording() { return m_hotkeyRecorder.start(); }
    Q_INVOKABLE void stopHotkeyRecording() { m_hotkeyRecorder.stop(); }
    // A recorded chord: saved when it is free, otherwise held until overwriteShortcut() or dismissShortcutConflict().
    Q_INVOKABLE void proposeShortcut(QString value);
    // "Take it from <App>" (the peer clears its binding, then Shelf registers the chord again) or "Use anyway".
    Q_INVOKABLE void overwriteShortcut();
    Q_INVOKABLE void dismissShortcutConflict();
    QString platformStatus() const { return m_desktop.shortcutStatus(); }
    // Preserve the user's edge while the panel is open; only the compact tab
    // exposes it to QML. Closing the panel returns to the same edge.
    QString dockEdge() const { return m_expanded ? QString() : m_dock; }
    QString dockedTo() const { return m_dock; }
    // When the compositor rounds and blurs Shelf's whole window itself, the
    // surface fills the window and matches its corners.
    int compositorRadius() const { return m_desktop.compositorRadius(); }
    bool composited() const { return m_desktop.composited(); }
    int count() const { return m_items.size(); }
    int selectedCount() const { return int(m_selected.size()); }
    int selectionRevision() const { return m_selectionRevision; }
    bool expanded() const { return m_expanded; }
    bool focusPanel() const { return m_focusPanel; }
    bool visible() const { return m_visible && !m_fullscreen.suppressed(); }
    bool nativeDragHover() const { return m_nativeDragHover; }
    bool settingsOpen() const { return m_settingsOpen; }
    bool picking() const { return m_picking; }
    bool pickMultiple() const { return m_pickMultiple; }
    bool busy() const { return m_peers.busy(); }
    bool linkEnabled() const { return m_settings["linkEnabled"].toBool(true); }
    bool alwaysOnTop() const { return m_settings["alwaysOnTop"].toBool(false); }
    bool reducedMotion() const { return m_settings["reducedMotion"].toBool(false); }
    // The platform blur behind the capsule and panel (where the desktop offers one).
    bool backdropEnabled() const { return m_settings["backdrop"].toBool(true); }
    // Hovering the docked tab peeks the panel without taking keyboard focus.
    bool hoverPeek() const { return m_settings["hoverPeek"].toBool(true); }
    bool undoAvailable() const { return m_undoAvailable; }
    qint64 ownedContentBytes() const { return m_ownedContentBytes; }
    double progress() const { return m_progress; }
    void setFilter(QString value);
    void setTheme(QString value);
    void setShortcut(QString value);
    void setExpanded(bool value);
    void setSettingsOpen(bool value);
    void setLinkEnabled(bool value);
    void setAlwaysOnTop(bool value);
    void setReducedMotion(bool value);
    void setBackdropEnabled(bool value);
    void setHoverPeek(bool value);
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void show();
    Q_INVOKABLE void peek();
    Q_INVOKABLE void collapse();
    Q_INVOKABLE void acceptDrop(QVariant urls, QString text, QString html);
    Q_INVOKABLE void paste();
    Q_INVOKABLE void select(QString id, bool additive, bool range = false);
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE bool selected(QString id) const { return m_selected.contains(id); }
    Q_INVOKABLE void removeSelected();
    Q_INVOKABLE void undo();
    Q_INVOKABLE void openItem(QString id);
    Q_INVOKABLE void revealItem(QString id);
    Q_INVOKABLE void copySelected(QString mode = "content");
    // The user's own word for an item (Link 1.4): typing it in the filter or in Find finds that item first.
    Q_INVOKABLE QString aliasOf(QString id) const;
    Q_INVOKABLE void setAlias(QString id, QString alias);
    Q_INVOKABLE void clearLearned();
    // The welcome and What's new cards go once dismissed.
    Q_INVOKABLE void dismissIntro();
    // The release the What's new card in ui/SettingsWindow.qml describes; change the two together.
    static QString whatsNew() { return QStringLiteral("1.5"); }
    Q_INVOKABLE void dragSelected();
    Q_INVOKABLE void reorderItem(QString id, QString beforeId);
    Q_INVOKABLE void createShelf(QString name, bool temporary = false);
    Q_INVOKABLE void renameShelf(QString id, QString name);
    Q_INVOKABLE void deleteShelf(QString id);
    Q_INVOKABLE void switchShelf(QString id);
    Q_INVOKABLE void pinShelf(QString id, bool pin);
    Q_INVOKABLE void moveShelf(QString id, int delta);
    Q_INVOKABLE void runPeer(QString app, QString action);
    Q_INVOKABLE void runSource(QString app, QString action);
    Q_INVOKABLE void cancelJob();
    Q_INVOKABLE void dismissAnalysis()
    {
        m_analysis = {};
        emit changed();
    }
    Q_INVOKABLE void confirmPick();
    Q_INVOKABLE void cancelPick();
    Q_INVOKABLE void showSettings();
    // Settings on its About page (the tray's Troubleshooting > About Arcade Shelf).
    Q_INVOKABLE void showAbout();
    Q_INVOKABLE void newCollectionFromTray();
    Q_INVOKABLE void restart();
    Q_INVOKABLE void openLogsFolder();
    Q_INVOKABLE void openUserGuide();
    Q_INVOKABLE void openLicences();
    Q_INVOKABLE void copyDiagnostics();
    QString channel() const;
    QString logsPath() const { return QDir::toNativeSeparators(QDir::cleanPath(m_root + QStringLiteral("/logs"))); }
    ArcadeLink::ArcadeTrayHost *trayHost() { return &m_trayHost; }
    Q_INVOKABLE void exportPortableSettings();
    Q_INVOKABLE void importPortableSettings();
    Q_INVOKABLE void nativeMove();
    Q_INVOKABLE void nativeResize(int edges);
    Q_INVOKABLE void dock(QString edge);
    Q_INVOKABLE void saveGeometry(int x, int y, int w, int h);
    Q_INVOKABLE QVariantMap restoreGeometry() const;
    Q_INVOKABLE void setPeerEnabled(QString id, bool enabled);
    Q_INVOKABLE void getPeer(QString id);
    Q_INVOKABLE void setRetention(int days);
    Q_INVOKABLE void setQuota(int mb);
    // One choice of the "sound" setting; "same" follows all Arcade apps again.
    Q_INVOKABLE void setSound(QString key, QVariant value);
    Q_INVOKABLE void setStartAtLogin(bool value);
signals:
    void changed();
    void hotkeyHeldChanged();
    void hotkeyRecorded(QString sequence);
    void hotkeyInvalid(QString reason);
    void hotkeyCancelled();
    void hotkeyCleared();
    void itemsChanged();
    void shelvesChanged();
    void pulse();
    void nativeDragHoverChanged();
    void newCollectionRequested();
    // Bring an already open Settings window to the front.
    void settingsRaiseRequested();
    void settingsPageRequested(int page);

private:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void openObject(const QJsonObject &item);
    void showText(const QString &id, const QString &name);
    void copyIds(const QStringList &ids, QString mode);
    void recordUse(const QStringList &ids);
    void stageImage(QImage image);
    void prepareSelection();
    void saveSetting(QString key, QJsonValue value);
    void applyWindowPreferences();
    void alignWindow(bool restore = false);
    void setNativeDragHover(bool hovering);
    void updateFullscreenPolicy();
    void feedback(QString message);
    QStringList selectedIds() const;
    QJsonArray cachedContents() const;
    QJsonObject item(QString id) const;
    void peerCall(QString app, QString action, QJsonArray inputs, QJsonObject options);
    bool eligible(const QJsonObject &item) const;
    void refreshStartAtLogin();
    QThread m_thread;
    Service *m_service;
    PeerHub m_peers;
    Desktop m_desktop;
    Backdrop m_backdrop;
    FullscreenGuard m_fullscreen;
    QWindow *m_window = nullptr;
    QString m_root, m_active, m_filter, m_message, m_anchor, m_dock;
    QJsonArray m_items, m_shelves;
    // PERF-3: from the shortcut to the panel's first painted frame.
    QElapsedTimer m_firstFrameClock;
    QMetaObject::Connection m_frameConnection;
    // Qt Quick reference sequences can call the getter for every indexed read.
    // Keep the converted, filtered list shared until its actual inputs change.
    mutable QVariantList m_itemsCache;
    mutable bool m_itemsCacheValid = false;
    QJsonArray m_dragContent;
    QJsonObject m_settings, m_pendingSettings, m_analysis;
    qint64 m_ownedContentBytes = 0;
    ArcadeLink::ArcadeTrayHost m_trayHost{ArcadeLink::Locations::discover(), AppId, this};
    QString m_appliedShortcut;
    QString m_pendingShortcut;
    ArcadeLink::Hotkeys::Conflict m_pendingConflict;
    ArcadeLink::Hotkeys::Recorder m_hotkeyRecorder;
    QSet<QString> m_selected;
    QStringList m_pickTypes;
    bool m_startAtLogin = false;
    bool m_expanded = false, m_focusPanel = false, m_visible = true, m_settingsOpen = false, m_picking = false, m_pickMultiple = false, m_undoAvailable = false;
    bool m_nativeDragHover = false, m_snapshotReceived = false;
    // Sounds (Link SPEC §8.8). m_droppedInside: the drag Shelf started ended on Shelf itself.
    ShelfSounds m_sounds;
    QElapsedTimer m_soundClock;
    bool m_droppedInside = false;
    int m_selectionRevision = 0;
    int m_dragRevision = -1;
    double m_progress = -1;
};
} // namespace Shelf
