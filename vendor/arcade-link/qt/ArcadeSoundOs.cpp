// OS sound settings and outputs for ArcadeSound: the twin of
// crates/arcade-link/src/sound/{os,output}. Nothing is linked at build time on
// Linux (GIO, libcanberra and libpulse-simple load at run time).
#include "ArcadeSound.h"
#include "ArcadePaths.h"

#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QtEndian>

#include <cmath>
#include <thread>

#if defined(Q_OS_LINUX)
#include <QLibrary>
#elif defined(Q_OS_WIN)
#include <windows.h>
#include <mmsystem.h>
#include <shellapi.h>
#elif defined(Q_OS_MACOS)
#include <AudioToolbox/AudioServices.h>
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace ArcadeLink {

namespace {

[[maybe_unused]] QByteArray scaled(const QByteArray &wav, double gain)
{
    QByteArray out = wav;
    const double g = std::clamp(gain, 0.0, 1.0);
    char *s = out.data() + 44;
    const qsizetype n = (out.size() - 44) / 2;
    for (qsizetype i = 0; i < n; ++i) {
        const qint16 v = qFromLittleEndian<qint16>(s + 2 * i);
        qToLittleEndian<qint16>(qint16(std::lround(double(v) * g)), s + 2 * i);
    }
    return out;
}

[[maybe_unused]] QString cached(const QString &appId, const QString &file, const std::function<QByteArray()> &bytes)
{
    const QString dir = appDirs(appId).cache + QStringLiteral("/sounds");
    const QString path = dir + QLatin1Char('/') + file;
    if (QFile::exists(path)) return path;
    QDir().mkpath(dir);
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return {};
    f.write(bytes());
    return f.commit() ? path : QString();
}

struct Silent : SoundOutput {
    void play(const QString &, const QByteArray &, double) override {}
};

#if defined(Q_OS_LINUX)
template <typename F> F sym(QLibrary &lib, const char *name) { return reinterpret_cast<F>(lib.resolve(name)); }

bool gsetting(const char *schema, const char *key, bool *out)
{
    using SourceDefault = void *(*)();
    using Lookup = void *(*)(void *, const char *, int);
    using HasKey = int (*)(void *, const char *);
    using Unref = void (*)(void *);
    using New = void *(*)(const char *);
    using GetBool = int (*)(void *, const char *);
    static QLibrary gio(QStringLiteral("gio-2.0"), 0);
    static QLibrary gobject(QStringLiteral("gobject-2.0"), 0);
    if (!gio.isLoaded() && !gio.load()) return false;
    if (!gobject.isLoaded() && !gobject.load()) return false;
    auto sourceDefault = sym<SourceDefault>(gio, "g_settings_schema_source_get_default");
    auto lookup = sym<Lookup>(gio, "g_settings_schema_source_lookup");
    auto hasKey = sym<HasKey>(gio, "g_settings_schema_has_key");
    auto schemaUnref = sym<Unref>(gio, "g_settings_schema_unref");
    auto settingsNew = sym<New>(gio, "g_settings_new");
    auto getBool = sym<GetBool>(gio, "g_settings_get_boolean");
    auto objectUnref = sym<Unref>(gobject, "g_object_unref");
    if (!sourceDefault || !lookup || !hasKey || !schemaUnref || !settingsNew || !getBool || !objectUnref) return false;
    void *source = sourceDefault();
    if (!source) return false;
    void *s = lookup(source, schema, 1);
    if (!s) return false;
    const bool has = hasKey(s, key) != 0;
    schemaUnref(s);
    if (!has) return false;
    void *settings = settingsNew(schema);
    if (!settings) return false;
    *out = getBool(settings, key) != 0;
    objectUnref(settings);
    return true;
}

struct Canberra : SoundOutput {
    using CtxCreate = int (*)(void **);
    using CtxDestroy = int (*)(void *);
    using CtxChangeProps = int (*)(void *, void *);
    using PlayFull = int (*)(void *, quint32, void *, void *, void *);
    using PropCreate = int (*)(void **);
    using PropDestroy = int (*)(void *);
    using PropSets = int (*)(void *, const char *, const char *);
    QLibrary lib{QStringLiteral("canberra"), 0};
    CtxCreate create = nullptr;
    CtxDestroy destroy = nullptr;
    CtxChangeProps changeProps = nullptr;
    PlayFull playFull = nullptr;
    PropCreate propCreate = nullptr;
    PropDestroy propDestroy = nullptr;
    PropSets propSets = nullptr;
    void *ctx = nullptr;
    QString appId;

    bool load()
    {
        if (!lib.load()) return false;
        create = sym<CtxCreate>(lib, "ca_context_create");
        destroy = sym<CtxDestroy>(lib, "ca_context_destroy");
        changeProps = sym<CtxChangeProps>(lib, "ca_context_change_props_full");
        playFull = sym<PlayFull>(lib, "ca_context_play_full");
        propCreate = sym<PropCreate>(lib, "ca_proplist_create");
        propDestroy = sym<PropDestroy>(lib, "ca_proplist_destroy");
        propSets = sym<PropSets>(lib, "ca_proplist_sets");
        return create && destroy && changeProps && playFull && propCreate && propDestroy && propSets;
    }
    void *props(std::initializer_list<std::pair<const char *, QByteArray>> pairs)
    {
        void *p = nullptr;
        if (propCreate(&p) != 0 || !p) return nullptr;
        for (const auto &[k, v] : pairs) propSets(p, k, v.constData());
        return p;
    }
    void play(const QString &clip, const QByteArray &wav, double gain) override
    {
        const QString path = cached(appId, clip + QStringLiteral(".wav"), [&] { return wav; });
        if (path.isEmpty()) return;
        if (!ctx) {
            if (create(&ctx) != 0 || !ctx) { ctx = nullptr; return; }
            if (void *p = props({{"application.name", appId.toUtf8()}, {"application.id", appId.toUtf8()}})) {
                changeProps(ctx, p);
                propDestroy(p);
            }
        }
        const QByteArray db = QByteArray::number(20.0 * std::log10(std::clamp(gain, 0.001, 1.0)), 'f', 2);
        if (void *p = props({{"media.role", "event"}, {"media.filename", QFile::encodeName(path)}, {"canberra.volume", db}})) {
            playFull(ctx, 0, p, nullptr, nullptr);
            propDestroy(p);
        }
    }
    void idle() override
    {
        if (ctx) destroy(ctx);
        ctx = nullptr;
    }
    ~Canberra() override { idle(); }
};

struct Pulse : SoundOutput {
    struct Spec { int format; quint32 rate; quint8 channels; };
    using New = void *(*)(const char *, const char *, int, const char *, const char *, const Spec *, const void *, const void *, int *);
    using Write = int (*)(void *, const void *, size_t, int *);
    using Drain = int (*)(void *, int *);
    using Free = void (*)(void *);
    QLibrary lib{QStringLiteral("pulse-simple"), 0};
    New pnew = nullptr;
    Write pwrite = nullptr;
    Drain pdrain = nullptr;
    Free pfree = nullptr;
    QByteArray appId;
    bool load()
    {
        if (!lib.load()) return false;
        pnew = sym<New>(lib, "pa_simple_new");
        pwrite = sym<Write>(lib, "pa_simple_write");
        pdrain = sym<Drain>(lib, "pa_simple_drain");
        pfree = sym<Free>(lib, "pa_simple_free");
        return pnew && pwrite && pdrain && pfree;
    }
    void play(const QString &, const QByteArray &wav, double gain) override
    {
        const QByteArray pcm = scaled(wav, gain).mid(44);
        // One short thread per clip so clips overlap; the burst rule caps them at four.
        std::thread([pcm, n = pnew, w = pwrite, d = pdrain, f = pfree, name = appId] {
            const Spec spec{3 /* S16LE */, 48000, 1};
            int err = 0;
            void *s = n(nullptr, name.constData(), 1, nullptr, "event", &spec, nullptr, nullptr, &err);
            if (!s) return;
            if (w(s, pcm.constData(), size_t(pcm.size()), &err) == 0) d(s, &err);
            f(s);
        }).detach();
    }
};
#endif

#if defined(Q_OS_WIN)
QString regDefault(const QString &subkey)
{
    DWORD size = 0;
    const std::wstring key = subkey.toStdWString();
    const DWORD flags = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ;
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), nullptr, flags, nullptr, nullptr, &size) != ERROR_SUCCESS || size == 0)
        return QString();
    std::wstring buf(size / sizeof(wchar_t) + 1, L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), nullptr, flags, nullptr, buf.data(), &size) != ERROR_SUCCESS)
        return QString();
    return QString::fromWCharArray(buf.c_str());
}

bool regExists(const QString &subkey)
{
    DWORD size = 0;
    const std::wstring key = subkey.toStdWString();
    return RegGetValueW(HKEY_CURRENT_USER, key.c_str(), nullptr, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, nullptr, &size)
        == ERROR_SUCCESS;
}

struct PlaySoundOutput : SoundOutput {
    QByteArray current;   // read by PlaySound until the next call
    void play(const QString &, const QByteArray &wav, double gain) override
    {
        QByteArray buf = scaled(wav, gain);
        PlaySoundW(reinterpret_cast<LPCWSTR>(buf.constData()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
        current = buf;
    }
    void playEvent(const QString &appId, const QString &eventId, const QString &clip, const QByteArray &wav, double gain) override
    {
        const QString key = QStringLiteral("AppEvents\\Schemes\\Apps\\%1\\%2\\.Current").arg(appId, eventId);
        if (!regExists(key)) return play(clip, wav, gain);
        const QString file = regDefault(key).trimmed();
        if (file.isEmpty()) return;   // the user chose no sound
        PlaySoundW(reinterpret_cast<LPCWSTR>(file.utf16()), nullptr, SND_FILENAME | SND_ASYNC | SND_NODEFAULT);
    }
    void idle() override
    {
        PlaySoundW(nullptr, nullptr, 0);
        current.clear();
    }
};
#endif

#if defined(Q_OS_MACOS)
struct SystemSounds : SoundOutput {
    QString appId;
    QHash<QString, SystemSoundID> ids;
    void play(const QString &clip, const QByteArray &wav, double gain) override
    {
        const int step = int(std::lround(std::clamp(gain, 0.0, 1.0) * 20.0));
        if (step == 0) return;
        const QString key = clip + QLatin1Char('-') + QString::number(step * 5).rightJustified(3, QLatin1Char('0'));
        if (!ids.contains(key)) {
            const QString path = cached(appId, key + QStringLiteral(".wav"), [&] { return scaled(wav, step / 20.0); });
            if (path.isEmpty()) return;
            const QByteArray p = QFile::encodeName(path);
            CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8 *>(p.constData()), p.size(), false);
            if (!url) return;
            SystemSoundID id = 0;
            const OSStatus st = AudioServicesCreateSystemSoundID(url, &id);
            CFRelease(url);
            if (st != noErr) return;
            ids.insert(key, id);
        }
        AudioServicesPlaySystemSound(ids.value(key));
    }
    void idle() override
    {
        for (SystemSoundID id : std::as_const(ids)) AudioServicesDisposeSystemSoundID(id);
        ids.clear();
    }
};
#endif

} // namespace

OsSoundGates readOsSoundGates()
{
    OsSoundGates g;
#if defined(Q_OS_LINUX)
    // input-feedback-sounds is not read: it ships false (see the Rust module's note).
    bool v = true;
    if (gsetting("org.gnome.desktop.sound", "event-sounds", &v)) g.uiSounds = g.inputFeedback = v;
    if (gsetting("org.gnome.desktop.notifications", "show-banners", &v)) g.dnd = !v;
#elif defined(Q_OS_WIN)
    g.uiSounds = g.inputFeedback = regDefault(QStringLiteral("AppEvents\\Schemes")).compare(QLatin1String(".None"), Qt::CaseInsensitive) != 0;
    QUERY_USER_NOTIFICATION_STATE state{};
    if (SHQueryUserNotificationState(&state) == S_OK)
        g.dnd = state == QUNS_BUSY || state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE || state == QUNS_QUIET_TIME;
#elif defined(Q_OS_MACOS)
    CFPreferencesAppSynchronize(kCFPreferencesAnyApplication);
    Boolean valid = false;
    const CFIndex v = CFPreferencesGetAppIntegerValue(CFSTR("com.apple.sound.uiaudio.enabled"), kCFPreferencesAnyApplication, &valid);
    if (valid && v == 0) g.uiSounds = g.inputFeedback = false;
#endif
    return g;
}

std::unique_ptr<SoundOutput> systemSoundOutput(const QString &appId)
{
#if defined(Q_OS_LINUX)
    auto c = std::make_unique<Canberra>();
    c->appId = appId;
    if (c->load()) return c;
    auto p = std::make_unique<Pulse>();
    p->appId = appId.toUtf8();
    if (p->load()) return p;
#elif defined(Q_OS_WIN)
    Q_UNUSED(appId);
    return std::make_unique<PlaySoundOutput>();
#elif defined(Q_OS_MACOS)
    auto s = std::make_unique<SystemSounds>();
    s->appId = appId;
    return s;
#else
    Q_UNUSED(appId);
#endif
    return std::make_unique<Silent>();
}

QString systemSoundBackend()
{
#if defined(Q_OS_LINUX)
    if (Canberra().load()) return QStringLiteral("canberra");
    if (Pulse().load()) return QStringLiteral("pulse");
    return QStringLiteral("silent");
#elif defined(Q_OS_WIN)
    return QStringLiteral("playsound");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("system-sounds");
#else
    return QStringLiteral("silent");
#endif
}

} // namespace ArcadeLink
