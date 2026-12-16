#pragma once
// UI sounds for Qt apps: the Qt twin of Link's `sound` module (SPEC §8.8, SND-1..3).
// Same clips, same event table (spec/sound-events.json), same rules, checked
// against the same vectors (spec/vectors/sound.json). No Qt Multimedia: clips
// play through the OS event-sound path, as in the Rust module.

#include "ArcadeLink.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>

namespace ArcadeLink {

enum class SoundLevel { Normal, Frequent, Hero };

struct SoundEvent {
    QString id, clip, label;
    SoundLevel level = SoundLevel::Normal;
    qint64 minIntervalMs = 0;   // 0: none
    bool offscreen = false;
    QStringList variants;
};

struct SoundRules {
    qint64 dedupeMs = 60, repeatWindowMs = 2000, startupQuietMs = 1500, burstWindowMs = 100;
    double repeatStep = 0.15, repeatFloor = 0.3, frequentGain = 0.6;
    int burstMax = 4;
};

// Every event, from the embedded spec/sound-events.json.
const QHash<QString, SoundEvent> &soundEvents();
const SoundRules &soundRules();
// The embedded clip (a whole WAV file), or empty.
QByteArray soundClip(const QString &name);

struct SoundEnv {
    bool enabled = true;
    int volume = 60;
    bool frequent = true;
    bool osUiSounds = true, osInputFeedback = true, dnd = false;
};

// Decides whether a sound plays and at what gain. Times are milliseconds on one clock.
class SoundGate {
public:
    explicit SoundGate(qint64 startedMs) : m_started(startedMs) {}
    std::optional<double> decide(const SoundEvent &event, qint64 nowMs, const SoundEnv &env);

private:
    struct Last { qint64 at; int repeats; };
    qint64 m_started;
    QHash<QString, Last> m_last;
    QList<qint64> m_recent;
};

// sound.json beside the registry. Unknown fields survive a save (FS-2); writes are atomic (FS-3).
struct SoundSuitePrefs {
    int schema = 1;
    bool enabled = true;
    int volume = 60;
    bool frequent = true;
    QJsonObject extra;
    static SoundSuitePrefs load(const QString &path);
    bool save(const QString &path) const;
};

struct OsSoundGates {
    bool uiSounds = true, inputFeedback = true, dnd = false;
};
OsSoundGates readOsSoundGates();
// "canberra", "pulse", "playsound", "system-sounds" or "silent".
QString systemSoundBackend();

class SoundOutput {
public:
    virtual ~SoundOutput() = default;
    virtual void play(const QString &clip, const QByteArray &wav, double gain) = 0;
    virtual void playEvent(const QString &appId, const QString &eventId, const QString &clip, const QByteArray &wav, double gain)
    {
        Q_UNUSED(appId);
        Q_UNUSED(eventId);
        play(clip, wav, gain);
    }
    virtual void idle() {}
};
std::unique_ptr<SoundOutput> systemSoundOutput(const QString &appId);

class ArcadeSound : public QObject {
    Q_OBJECT
public:
    // The player for appId, playing through the system output. The caller owns it.
    static ArcadeSound *start(const QString &appId, const Locations &locations, QObject *parent = nullptr);
    // For tests: startedMs is relative to now (e.g. -5000 is five seconds ago).
    ArcadeSound(const QString &appId, const Locations &locations, std::unique_ptr<SoundOutput> output, qint64 startedMs,
                std::function<OsSoundGates()> os, QObject *parent = nullptr);
    ~ArcadeSound() override;

    Q_INVOKABLE void play(const QString &eventId);
    // Variant `index` (wheel.hover pitch per slice, control.toggle off/on).
    Q_INVOKABLE void playVariant(const QString &eventId, int index);
    // The app's own settings (key `sound` in its settings file); nullopt follows the suite.
    void setOverride(std::optional<bool> enabled, std::optional<int> volume, std::optional<bool> frequent);
    QString appId() const { return m_appId; }

private:
    void playClip(const QString &eventId, const QString &clip, qint64 now);
    qint64 now() const { return m_clock.elapsed() + m_offset; }

    QString m_appId;
    Locations m_locations;
    std::unique_ptr<SoundOutput> m_output;
    std::function<OsSoundGates()> m_os;
    QElapsedTimer m_clock;
    qint64 m_offset = 0;
    SoundGate m_gate;
    std::optional<bool> m_enabled, m_frequent;
    std::optional<int> m_volume;
    SoundSuitePrefs m_suite;
    OsSoundGates m_osGates;
    qint64 m_readAt = -1;
    QTimer m_idle;
};

} // namespace ArcadeLink
