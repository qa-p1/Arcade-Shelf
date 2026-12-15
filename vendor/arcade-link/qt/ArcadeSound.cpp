// The Qt twin of crates/arcade-link/src/sound (gate, prefs, player).
#include "ArcadeSound.h"

#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>
#include <QDir>
#include <QFileInfo>

#include <cmath>

static void initArcadeSoundResources() { Q_INIT_RESOURCE(arcade_sounds); }

namespace ArcadeLink {

namespace {
struct Table {
    SoundRules rules;
    QHash<QString, SoundEvent> events;
};

const Table &table()
{
    static const Table t = [] {
        initArcadeSoundResources();
        Table out;
        QFile f(QStringLiteral(":/arcade-sounds/sound-events.json"));
        if (!f.open(QIODevice::ReadOnly)) return out;
        const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
        const QJsonObject r = root.value(QStringLiteral("rules")).toObject();
        auto ms = [&](const char *k, qint64 d) { return r.value(QLatin1String(k)).toInteger(d); };
        out.rules.dedupeMs = ms("dedupe_ms", 60);
        out.rules.repeatWindowMs = ms("repeat_window_ms", 2000);
        out.rules.startupQuietMs = ms("startup_quiet_ms", 1500);
        out.rules.burstWindowMs = ms("burst_window_ms", 100);
        out.rules.burstMax = int(ms("burst_max", 4));
        out.rules.repeatStep = r.value(QStringLiteral("repeat_step")).toDouble(0.15);
        out.rules.repeatFloor = r.value(QStringLiteral("repeat_floor")).toDouble(0.3);
        out.rules.frequentGain = r.value(QStringLiteral("frequent_gain")).toDouble(0.6);
        const QJsonObject evs = root.value(QStringLiteral("events")).toObject();
        for (auto it = evs.begin(); it != evs.end(); ++it) {
            const QJsonObject o = it.value().toObject();
            SoundEvent e;
            e.id = it.key();
            e.clip = o.value(QStringLiteral("clip")).toString();
            e.label = o.value(QStringLiteral("label")).toString();
            const QString level = o.value(QStringLiteral("level")).toString();
            e.level = level == QLatin1String("frequent") ? SoundLevel::Frequent
                    : level == QLatin1String("hero")     ? SoundLevel::Hero
                                                         : SoundLevel::Normal;
            e.minIntervalMs = o.value(QStringLiteral("min_interval_ms")).toInteger(0);
            e.offscreen = o.value(QStringLiteral("offscreen")).toBool(false);
            for (const QJsonValue &v : o.value(QStringLiteral("variants")).toArray()) e.variants << v.toString();
            out.events.insert(e.id, e);
        }
        return out;
    }();
    return t;
}
} // namespace

const QHash<QString, SoundEvent> &soundEvents() { return table().events; }
const SoundRules &soundRules() { return table().rules; }

QByteArray soundClip(const QString &name)
{
    static QHash<QString, QByteArray> cache;
    initArcadeSoundResources();
    auto it = cache.constFind(name);
    if (it != cache.constEnd()) return *it;
    QFile f(QStringLiteral(":/arcade-sounds/") + name + QStringLiteral(".wav"));
    const QByteArray b = f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    if (!b.isEmpty()) cache.insert(name, b);
    return b;
}

std::optional<double> SoundGate::decide(const SoundEvent &event, qint64 now, const SoundEnv &env)
{
    const SoundRules &r = soundRules();
    if (!env.enabled || !env.osUiSounds || env.volume <= 0) return std::nullopt;
    if (event.level == SoundLevel::Frequent && (!env.frequent || !env.osInputFeedback)) return std::nullopt;
    if (event.offscreen && env.dnd) return std::nullopt;
    if (now - m_started < r.startupQuietMs) return std::nullopt;
    const auto prev = m_last.constFind(event.id);
    const bool hasPrev = prev != m_last.constEnd();
    if (hasPrev) {
        const qint64 since = now - prev->at;
        if (since < r.dedupeMs || (event.minIntervalMs > 0 && since < event.minIntervalMs)) return std::nullopt;
    }
    while (!m_recent.isEmpty() && now - m_recent.first() >= r.burstWindowMs) m_recent.removeFirst();
    if (m_recent.size() >= r.burstMax) return std::nullopt;
    const int repeats = hasPrev && now - prev->at < r.repeatWindowMs ? prev->repeats + 1 : 0;
    m_last.insert(event.id, Last{now, repeats});
    m_recent.append(now);
    const double decay = std::max(std::pow(1.0 - r.repeatStep, repeats), r.repeatFloor);
    const double level = event.level == SoundLevel::Frequent ? r.frequentGain : 1.0;
    return double(std::min(env.volume, 100)) / 100.0 * level * decay;
}

SoundSuitePrefs SoundSuitePrefs::load(const QString &path)
{
    SoundSuitePrefs p;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return p;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) return p;
    QJsonObject o = doc.object();
    auto take = [&](const char *k) { const QJsonValue v = o.value(QLatin1String(k)); o.remove(QLatin1String(k)); return v; };
    const QJsonValue en = take("enabled"), vol = take("volume"), fr = take("frequent"), sc = take("schema");
    if (en.isBool()) p.enabled = en.toBool();
    if (vol.isDouble() && vol.toDouble() >= 0) p.volume = std::min(100, int(vol.toDouble()));
    if (fr.isBool()) p.frequent = fr.toBool();
    if (sc.isDouble()) p.schema = std::max(1, int(sc.toDouble()));
    p.extra = o;
    return p;
}

bool SoundSuitePrefs::save(const QString &path) const
{
    QJsonObject o = extra;
    o.insert(QStringLiteral("schema"), schema);
    o.insert(QStringLiteral("enabled"), enabled);
    o.insert(QStringLiteral("volume"), std::clamp(volume, 0, 100));
    o.insert(QStringLiteral("frequent"), frequent);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
    return f.commit();
}

ArcadeSound *ArcadeSound::start(const QString &appId, const Locations &locations, QObject *parent)
{
    return new ArcadeSound(appId, locations, systemSoundOutput(appId), 0, readOsSoundGates, parent);
}

ArcadeSound::ArcadeSound(const QString &appId, const Locations &locations, std::unique_ptr<SoundOutput> output,
                         qint64 startedMs, std::function<OsSoundGates()> os, QObject *parent)
    : QObject(parent), m_appId(appId), m_locations(locations), m_output(std::move(output)), m_os(std::move(os)),
      m_gate(startedMs)
{
    m_clock.start();
    m_idle.setSingleShot(true);
    m_idle.setInterval(30000);
    // Release the audio connection after 30 s of silence (RT-6).
    connect(&m_idle, &QTimer::timeout, this, [this] { if (m_output) m_output->idle(); });
}

ArcadeSound::~ArcadeSound()
{
    if (m_output) m_output->idle();
}

void ArcadeSound::setOverride(std::optional<bool> enabled, std::optional<int> volume, std::optional<bool> frequent)
{
    m_enabled = enabled;
    m_volume = volume;
    m_frequent = frequent;
}

void ArcadeSound::play(const QString &eventId)
{
    const auto it = soundEvents().constFind(eventId);
    if (it == soundEvents().constEnd()) return;
    playClip(eventId, it->clip, now());
}

void ArcadeSound::playVariant(const QString &eventId, int index)
{
    const auto it = soundEvents().constFind(eventId);
    if (it == soundEvents().constEnd()) return;
    if (it->variants.isEmpty()) return playClip(eventId, it->clip, now());
    if (index < 0 || index >= it->variants.size()) return;
    playClip(eventId, it->variants.at(index), now());
}

void ArcadeSound::playClip(const QString &eventId, const QString &clip, qint64 t)
{
    if (m_readAt < 0 || t - m_readAt >= 2000) {
        m_suite = SoundSuitePrefs::load(m_locations.soundPrefsPath());
        m_osGates = m_os ? m_os() : OsSoundGates{};
        m_readAt = t;
    }
    SoundEnv env;
    env.enabled = m_enabled.value_or(m_suite.enabled);
    env.volume = std::clamp(m_volume.value_or(m_suite.volume), 0, 100);
    env.frequent = m_frequent.value_or(m_suite.frequent);
    env.osUiSounds = m_osGates.uiSounds;
    env.osInputFeedback = m_osGates.inputFeedback;
    env.dnd = m_osGates.dnd;
    const std::optional<double> gain = m_gate.decide(soundEvents().value(eventId), t, env);
    if (!gain || !m_output) return;
    const QByteArray wav = soundClip(clip);
    if (wav.isEmpty()) return;
    m_output->playEvent(m_appId, eventId, clip, wav, *gain);
    m_idle.start();
}

} // namespace ArcadeLink
