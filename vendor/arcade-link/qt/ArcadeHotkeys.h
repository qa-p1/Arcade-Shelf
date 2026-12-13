// Picking and checking global shortcuts (Link 1.4, SPEC §8.5 "Recording and conflicts").
// Mirrors crates/arcade-link/src/hotkeys.rs for the Qt apps (Arcade Shelf, Arcade Wheel).
#pragma once

#include "ArcadeAccelerator.h"
#include "ArcadeLink.h"

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <functional>
#include <memory>

namespace ArcadeLink::Hotkeys {

// This build's platform.
Accelerator::Platform platform();

// Who already has a chord.
enum class ConflictKind {
    None,
    // Another Arcade app publishes it in its manifest.
    Arcade,
    // The OS uses it (system sheet). `held`: the OS also refuses to hand it out.
    System,
    // Some other program holds it right now (the OS refused it; Windows can't say which program).
    Held,
};

struct Conflict {
    ConflictKind kind = ConflictKind::None;
    QString appId;      // Arcade
    QString appName;    // Arcade
    QString shortcutId; // Arcade
    QString action;     // System
    bool held = false;  // System
    // One sentence for under the recorder.
    QString message;

    bool isConflict() const { return kind != ConflictKind::None; }
    // A conflict the app was given as plain text (e.g. Hyprland binds).
    static Conflict other(const QString &message);
    // Whether this app can still get the chord: from a peer (it gives it up), or over a system
    // shortcut the OS doesn't hold. A chord the OS refuses can't be overwritten.
    bool canOverwrite() const;
    // The overwrite button's label ("Take it from <App>" or "Use anyway").
    QString overwriteLabel() const;
    // Convenience representation for QML bindings:
    // {conflict, kind, message, canOverwrite, overwriteLabel, appId, appName, shortcutId, action, held}.
    QVariantMap toVariantMap() const;

    bool operator==(const Conflict &other) const = default;
};

// Whether the OS would give this process `accelerator` now.
enum class Probe {
    Free,
    // Another program (or the OS) holds it.
    Held,
    // This platform can't tell (macOS, Linux) or the chord can't be a native hotkey.
    Unknown,
};

// The bundled OS shortcut sheet (Windows or macOS); empty object on Linux.
QJsonObject systemSheet(Accelerator::Platform os);

// What the OS does with `accelerator`, from the bundled system sheet.
QString systemAction(const QString &accelerator);
QString systemActionOn(const QString &accelerator, Accelerator::Platform os);

// Asks the OS. On Windows this briefly registers the chord on the calling thread; a chord this
// process already holds reads as Probe::Held, so check() skips the app's own bindings.
Probe probe(const QString &accelerator);

// The conflict to show for `accelerator`, or Conflict{None} when it's free.
// Check order: (1) an Arcade peer's shortcut in manifests, (2) the OS system sheet,
// (3) held by another program (RegisterHotKey probe on Windows).
// `own` lists the chords this process holds now (they are never conflicts with itself).
Conflict check(const QList<QJsonObject> &manifests, const QString &me,
               const QString &accelerator, const QStringList &own = {});
Conflict check(const Registry *registry, const QString &me,
               const QString &accelerator, const QStringList &own = {});
// Parameterized check for platform/probe tests.
Conflict checkWith(const QList<QJsonObject> &manifests, const QString &me,
                   const QString &accelerator, const QStringList &own,
                   Accelerator::Platform os,
                   const std::function<Probe(const QString &)> &probeFn);

// "Take it": asks a running peer to clear its binding (`app.shortcuts.set` with an empty
// accelerator, Link 1.4). Blocking (800 ms connect timeout): call from a worker thread only.
// Returns false when the peer isn't running or doesn't support clearing.
bool releaseFromPeer(const Locations &locations, const QString &myId,
                     const QString &myVersion, const QString &appId,
                     const QString &shortcutId);

// Brings this process's main visible window to the front and gives it the keyboard, after a global
// shortcut opened it on Windows. A no-op elsewhere; returns whether a window was raised.
bool bringToFront();

// Why a chord can't be a global shortcut, or empty when usable: plain typing keys need a modifier
// other than Shift (Shift+A would type a capital A nowhere else).
QString unusable(const QString &accelerator);
QString unusableOn(const QString &accelerator, Accelerator::Platform os);

// Windows virtual-key conversion for canonical chords (available on all platforms for testing).
struct WindowsNative {
    quint32 modifiers = 0; // MOD_ALT=1, MOD_CONTROL=2, MOD_SHIFT=4, MOD_WIN=8
    quint32 vk = 0;
    bool valid = false;
};
QString windowsKeyName(quint32 vk, bool extended = false);
quint32 windowsVkOf(const QString &key);
WindowsNative windowsNative(const QString &accelerator);

// Short-lived Windows low-level keyboard hook recorder (active only while recording).
// On Windows, sees the next chord before the system and other apps' hotkeys do, so Win combos,
// Print Screen and chords another program already holds can be picked. Swallows what it records
// only while this process is in front, and stops on the first chord, Escape, Clear, focus loss
// or stop(). On other platforms start() returns false and the UI toolkit's key events are used.
class Recorder : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    Q_PROPERTY(QString held READ held NOTIFY heldChanged)
public:
    explicit Recorder(QObject *parent = nullptr);
    ~Recorder() override;

    Q_INVOKABLE bool start();
    Q_INVOKABLE void stop();
    bool active() const { return m_active; }
    QString held() const { return m_held; }

signals:
    void activeChanged();
    void heldChanged();
    void chordRecorded(const QString &accelerator);
    void invalidChord(const QString &reason);
    void cancelled();
    void cleared();

private:
    friend class RecorderAccess;
    void setHeld(const QString &held);
    struct Impl;
    std::unique_ptr<Impl> d;
    bool m_active = false;
    QString m_held;
};

} // namespace ArcadeLink::Hotkeys
