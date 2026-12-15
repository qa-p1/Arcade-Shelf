#include "ArcadeHotkeys.h"
#include "ArcadeShortcuts.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaObject>
#include <QPointer>

#include <iterator>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <future>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>
#include <windows.h>
#endif

namespace ArcadeLink::Hotkeys {

class RecorderAccess {
public:
    static void setHeld(Recorder *r, const QString &held) { r->setHeld(held); }
};

} // namespace ArcadeLink::Hotkeys

namespace ArcadeLink::Hotkeys {

namespace {

#include "ArcadeSystemSheets.inc"

QByteArray joinSheetParts(const char *const *parts, size_t count)
{
    QByteArray out;
    for (size_t i = 0; i < count; ++i) out.append(parts[i]);
    return out;
}

QString shortName(const QString &name)
{
    static const QString prefix = QStringLiteral("Arcade ");
    return name.startsWith(prefix) ? name.mid(prefix.size()) : name;
}

QString osName(Accelerator::Platform os)
{
    switch (os) {
    case Accelerator::Platform::Windows: return QStringLiteral("Windows");
    case Accelerator::Platform::Macos: return QStringLiteral("macOS");
    case Accelerator::Platform::Linux: return QStringLiteral("Your desktop");
    }
    return QStringLiteral("Your desktop");
}

QString osKey(Accelerator::Platform os)
{
    switch (os) {
    case Accelerator::Platform::Windows: return QStringLiteral("windows");
    case Accelerator::Platform::Macos: return QStringLiteral("macos");
    case Accelerator::Platform::Linux: return QStringLiteral("linux");
    }
    return QStringLiteral("linux");
}

bool sameChord(const QString &a, const QString &b)
{
    QString err;
    const bool hit = Accelerator::conflicts(a, b, &err);
    if (err.isEmpty()) return hit;
    return a.compare(b, Qt::CaseInsensitive) == 0;
}

constexpr quint32 kModAlt = 1;
constexpr quint32 kModControl = 2;
constexpr quint32 kModShift = 4;
constexpr quint32 kModWin = 8;

#ifdef Q_OS_WIN
constexpr quint8 kCtrlBit = 1;
constexpr quint8 kAltBit = 2;
constexpr quint8 kShiftBit = 4;
constexpr quint8 kSuperBit = 8;

struct RawKeyboard {
    std::vector<RAWINPUTDEVICE> devices;

    void suspend()
    {
        devices.clear();
        UINT count = 0;
        const UINT size = static_cast<UINT>(sizeof(RAWINPUTDEVICE));
        GetRegisteredRawInputDevices(nullptr, &count, size);
        if (count == 0) return;
        std::vector<RAWINPUTDEVICE> all(count);
        const UINT got = GetRegisteredRawInputDevices(all.data(), &count, size);
        if (got == static_cast<UINT>(-1)) return;
        all.resize(got);
        std::vector<RAWINPUTDEVICE> keyboards;
        std::vector<RAWINPUTDEVICE> removals;
        for (const auto &dev : all) {
            if (dev.usUsagePage == 1 && (dev.usUsage == 6 || dev.usUsage == 7)) {
                keyboards.push_back(dev);
                RAWINPUTDEVICE rem = dev;
                rem.dwFlags = RIDEV_REMOVE;
                rem.hwndTarget = nullptr;
                removals.push_back(rem);
            }
        }
        if (!removals.empty() &&
            RegisterRawInputDevices(removals.data(), static_cast<UINT>(removals.size()), size)) {
            devices = std::move(keyboards);
        }
    }

    void restore()
    {
        if (devices.empty()) return;
        RegisterRawInputDevices(devices.data(), static_cast<UINT>(devices.size()),
                                static_cast<UINT>(sizeof(RAWINPUTDEVICE)));
        devices.clear();
    }
};

std::optional<quint8> modifierBit(quint32 vk)
{
    switch (vk) {
    case 0x11:
    case 0xA2:
    case 0xA3: return kCtrlBit;
    case 0x12:
    case 0xA4:
    case 0xA5: return kAltBit;
    case 0x10:
    case 0xA0:
    case 0xA1: return kShiftBit;
    case 0x5B:
    case 0x5C: return kSuperBit;
    default: return std::nullopt;
    }
}

QString modsText(quint8 mods)
{
    QStringList parts;
    if (mods & kCtrlBit) parts << QStringLiteral("Ctrl");
    if (mods & kAltBit) parts << QStringLiteral("Alt");
    if (mods & kShiftBit) parts << QStringLiteral("Shift");
    if (mods & kSuperBit) parts << QStringLiteral("Super");
    return parts.join(QLatin1Char('+'));
}

bool foregroundIsOurs()
{
    HWND hwnd = GetForegroundWindow();
    DWORD pid = 0;
    return hwnd != nullptr && GetWindowThreadProcessId(hwnd, &pid) != 0 &&
           pid == GetCurrentProcessId();
}

bool focusWindow(HWND hwnd)
{
    HWND fg = GetForegroundWindow();
    if (fg == hwnd) return true;
    const DWORD current = GetCurrentThreadId();
    const DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const bool attached = fgThread != 0 && fgThread != current && AttachThreadInput(fgThread, current, TRUE) != 0;
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    if (attached) AttachThreadInput(fgThread, current, FALSE);
    return GetForegroundWindow() == hwnd;
}

BOOL CALLBACK findMainWindow(HWND hwnd, LPARAM lparam)
{
    auto *found = reinterpret_cast<HWND *>(lparam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    RECT r{};
    GetWindowRect(hwnd, &r);
    // Skip the 1-18 px helper windows tray icons and toolkits keep.
    if (pid == GetCurrentProcessId() && IsWindowVisible(hwnd) && (r.right - r.left) > 64 && (r.bottom - r.top) > 64) {
        *found = hwnd;
        return FALSE;
    }
    return TRUE;
}

struct HookState {
    QPointer<Recorder> target;
    HHOOK hook = nullptr;
    DWORD threadId = 0;
    quint8 mods = 0;
    // A chord was sent: keep swallowing until every modifier is up, then stop.
    bool done = false;
};

std::mutex g_hookMutex;
std::optional<HookState> g_hookState;

enum class PendingEvent { None, Held, Chord, Invalid, Cancel, Clear };

LRESULT CALLBACK hookProc(int code, WPARAM wparam, LPARAM lparam)
{
    if (code >= 0 && lparam != 0) {
        const auto *info = reinterpret_cast<const KBDLLHOOKSTRUCT *>(lparam);
        const quint32 vk = info->vkCode;
        const bool extended = (info->flags & LLKHF_EXTENDED) != 0;
        const bool down = wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN;

        bool swallow = false;
        PendingEvent eventKind = PendingEvent::None;
        QString payload;
        QPointer<Recorder> target;
        DWORD quitThread = 0;

        {
            std::lock_guard<std::mutex> lock(g_hookMutex);
            if (g_hookState) {
                HookState &st = *g_hookState;
                target = st.target;
                if (!st.done && !foregroundIsOurs()) {
                    // The user switched away (Alt+Tab, a click elsewhere): never eat another app's keys.
                    eventKind = PendingEvent::Cancel;
                    st.done = true;
                    quitThread = st.threadId;
                    swallow = false;
                } else if (const auto bit = modifierBit(vk)) {
                    if (down) st.mods |= *bit;
                    else st.mods &= static_cast<quint8>(~(*bit));
                    if (st.done) {
                        if (st.mods == 0) quitThread = st.threadId;
                    } else {
                        eventKind = PendingEvent::Held;
                        payload = modsText(st.mods);
                    }
                    swallow = true;
                } else if (st.done) {
                    swallow = !down || st.mods != 0;
                } else if (!down) {
                    swallow = true;
                } else {
                    bool finished = true;
                    if (vk == VK_ESCAPE && st.mods == 0) {
                        eventKind = PendingEvent::Cancel;
                    } else if ((vk == VK_BACK || vk == VK_DELETE) && st.mods == 0) {
                        eventKind = PendingEvent::Clear;
                    } else {
                        const QString key = windowsKeyName(vk, extended);
                        if (key.isEmpty()) {
                            eventKind = PendingEvent::Invalid;
                            payload = QStringLiteral("That key can't be a shortcut. Choose another.");
                            finished = false;
                        } else {
                            const QString mods = modsText(st.mods);
                            const QString raw = mods.isEmpty() ? key : (mods + QLatin1Char('+') + key);
                            const QString canonical = Accelerator::normalize(raw);
                            if (canonical.isEmpty()) {
                                eventKind = PendingEvent::Invalid;
                                payload = QStringLiteral("That key can't be a shortcut. Choose another.");
                                finished = false;
                            } else {
                                const QString why = unusable(canonical);
                                if (!why.isEmpty()) {
                                    eventKind = PendingEvent::Invalid;
                                    payload = why;
                                    finished = false;
                                } else {
                                    eventKind = PendingEvent::Chord;
                                    payload = canonical;
                                }
                            }
                        }
                    }
                    if (finished) {
                        st.done = true;
                        if (st.mods == 0) quitThread = st.threadId;
                    }
                    swallow = true;
                }
            }
        }

        if (quitThread != 0) PostThreadMessageW(quitThread, WM_QUIT, 0, 0);

        if (eventKind != PendingEvent::None && target) {
            QMetaObject::invokeMethod(
                target,
                [target, eventKind, payload] {
                    if (!target || !target->active()) return;
                    switch (eventKind) {
                    case PendingEvent::Held:
                        RecorderAccess::setHeld(target, payload);
                        break;
                    case PendingEvent::Chord:
                        target->stop();
                        emit target->chordRecorded(payload);
                        break;
                    case PendingEvent::Invalid:
                        RecorderAccess::setHeld(target, QString());
                        emit target->invalidChord(payload);
                        break;
                    case PendingEvent::Cancel:
                        target->stop();
                        emit target->cancelled();
                        break;
                    case PendingEvent::Clear:
                        target->stop();
                        emit target->cleared();
                        break;
                    case PendingEvent::None: break;
                    }
                },
                Qt::QueuedConnection);
        }

        if (swallow) return 1;
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}
#endif

} // namespace

Accelerator::Platform platform()
{
#if defined(Q_OS_MACOS)
    return Accelerator::Platform::Macos;
#elif defined(Q_OS_WIN)
    return Accelerator::Platform::Windows;
#else
    return Accelerator::Platform::Linux;
#endif
}

Conflict Conflict::other(const QString &message)
{
    Conflict c;
    c.kind = ConflictKind::System;
    c.held = false;
    c.message = message;
    return c;
}

bool Conflict::canOverwrite() const
{
    switch (kind) {
    case ConflictKind::Arcade: return true;
    case ConflictKind::System: return !held;
    case ConflictKind::Held:
    case ConflictKind::None: return false;
    }
    return false;
}

QString Conflict::overwriteLabel() const
{
    if (kind == ConflictKind::Arcade)
        return QStringLiteral("Take it from %1").arg(shortName(appName));
    return QStringLiteral("Use anyway");
}

QVariantMap Conflict::toVariantMap() const
{
    QString kindStr;
    switch (kind) {
    case ConflictKind::None: kindStr = QStringLiteral("none"); break;
    case ConflictKind::Arcade: kindStr = QStringLiteral("arcade"); break;
    case ConflictKind::System: kindStr = QStringLiteral("system"); break;
    case ConflictKind::Held: kindStr = QStringLiteral("held"); break;
    }
    return {
        {QStringLiteral("conflict"), isConflict()},
        {QStringLiteral("kind"), kindStr},
        {QStringLiteral("message"), message},
        {QStringLiteral("canOverwrite"), canOverwrite()},
        {QStringLiteral("overwriteLabel"), overwriteLabel()},
        {QStringLiteral("appId"), appId},
        {QStringLiteral("appName"), appName},
        {QStringLiteral("shortcutId"), shortcutId},
        {QStringLiteral("action"), action},
        {QStringLiteral("held"), held},
    };
}

QJsonObject systemSheet(Accelerator::Platform os)
{
    if (os == Accelerator::Platform::Windows) {
        static const QJsonObject sheet = QJsonDocument::fromJson(
                                             joinSheetParts(kWindowsSystemSheetParts, std::size(kWindowsSystemSheetParts)))
                                             .object();
        return sheet;
    }
    if (os == Accelerator::Platform::Macos) {
        static const QJsonObject sheet = QJsonDocument::fromJson(
                                             joinSheetParts(kMacosSystemSheetParts, std::size(kMacosSystemSheetParts)))
                                             .object();
        return sheet;
    }
    return {};
}

QString systemAction(const QString &accelerator)
{
    return systemActionOn(accelerator, platform());
}

QString systemActionOn(const QString &accelerator, Accelerator::Platform os)
{
    const QJsonObject sheet = systemSheet(os);
    if (sheet.isEmpty()) return {};
    const QString osNameKey = osKey(os);
    for (const QJsonValue &groupValue : sheet.value(QStringLiteral("groups")).toArray()) {
        const QJsonObject group = groupValue.toObject();
        for (const QJsonValue &shortcutValue : group.value(QStringLiteral("shortcuts")).toArray()) {
            const QJsonObject shortcut = shortcutValue.toObject();
            for (const QString &key : Shortcuts::effective(shortcut, osNameKey)) {
                if (Accelerator::conflicts(key, accelerator))
                    return shortcut.value(QStringLiteral("title")).toString();
            }
        }
    }
    return {};
}

QString windowsKeyName(quint32 vk, bool extended)
{
    if ((vk >= 0x41 && vk <= 0x5A) || (vk >= 0x30 && vk <= 0x39))
        return QString(QChar(static_cast<char16_t>(vk)));
    if (vk >= 0x70 && vk <= 0x87)
        return QStringLiteral("F%1").arg(vk - 0x6F);
    if (vk >= 0x60 && vk <= 0x69)
        return QStringLiteral("Numpad%1").arg(vk - 0x60);
    switch (vk) {
    case 0x0D: return extended ? QStringLiteral("NumpadEnter") : QStringLiteral("Enter");
    case 0x20: return QStringLiteral("Space");
    case 0x09: return QStringLiteral("Tab");
    case 0x1B: return QStringLiteral("Escape");
    case 0x08: return QStringLiteral("Backspace");
    case 0x2E: return QStringLiteral("Delete");
    case 0x2D: return QStringLiteral("Insert");
    case 0x24: return QStringLiteral("Home");
    case 0x23: return QStringLiteral("End");
    case 0x21: return QStringLiteral("PageUp");
    case 0x22: return QStringLiteral("PageDown");
    case 0x26: return QStringLiteral("Up");
    case 0x28: return QStringLiteral("Down");
    case 0x25: return QStringLiteral("Left");
    case 0x27: return QStringLiteral("Right");
    case 0xBD: return QStringLiteral("Minus");
    case 0xBB: return QStringLiteral("Equal");
    case 0xDB: return QStringLiteral("BracketLeft");
    case 0xDD: return QStringLiteral("BracketRight");
    case 0xDC:
    case 0xE2: return QStringLiteral("Backslash");
    case 0xBA: return QStringLiteral("Semicolon");
    case 0xDE: return QStringLiteral("Quote");
    case 0xC0: return QStringLiteral("Backquote");
    case 0xBC: return QStringLiteral("Comma");
    case 0xBE: return QStringLiteral("Period");
    case 0xBF: return QStringLiteral("Slash");
    case 0x2C: return QStringLiteral("Print");
    case 0x13: return QStringLiteral("Pause");
    case 0x91: return QStringLiteral("ScrollLock");
    case 0x14: return QStringLiteral("CapsLock");
    case 0x90: return QStringLiteral("NumLock");
    case 0x5D: return QStringLiteral("Menu");
    case 0x6B: return QStringLiteral("NumpadAdd");
    case 0x6D: return QStringLiteral("NumpadSubtract");
    case 0x6A: return QStringLiteral("NumpadMultiply");
    case 0x6F: return QStringLiteral("NumpadDivide");
    case 0x6E: return QStringLiteral("NumpadDecimal");
    case 0xAF: return QStringLiteral("VolumeUp");
    case 0xAE: return QStringLiteral("VolumeDown");
    case 0xAD: return QStringLiteral("VolumeMute");
    case 0xB3: return QStringLiteral("MediaPlayPause");
    case 0xB0: return QStringLiteral("MediaNext");
    case 0xB1: return QStringLiteral("MediaPrevious");
    case 0xB2: return QStringLiteral("MediaStop");
    case 0x00:
    case 0xFF: return {};
    default: return QStringLiteral("Code%1").arg(vk);
    }
}

quint32 windowsVkOf(const QString &key)
{
    if (key.size() == 1) {
        const char16_t c = key.at(0).unicode();
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return static_cast<quint32>(c);
    }
    if (key.startsWith(QLatin1Char('F')) && key.size() > 1) {
        bool ok = false;
        const quint32 n = key.mid(1).toUInt(&ok);
        if (ok && n >= 1 && n <= 24) return 0x6F + n;
    }
    if (key.startsWith(QStringLiteral("Numpad")) && key.size() == 7) {
        const char16_t c = key.at(6).unicode();
        if (c >= '0' && c <= '9') return 0x60 + static_cast<quint32>(c - '0');
    }
    if (key.startsWith(QStringLiteral("Code")) && key.size() > 4) {
        bool ok = false;
        const quint32 n = key.mid(4).toUInt(&ok);
        if (ok && n >= 1 && n < 0xFF) return n;
    }
    const bool extended = key == u"NumpadEnter";
    for (quint32 vk = 1; vk < 0xFF; ++vk) {
        if ((vk >= 0x41 && vk <= 0x5A) || (vk >= 0x30 && vk <= 0x39)) continue;
        if (windowsKeyName(vk, extended) == key) return vk;
    }
    return 0;
}

WindowsNative windowsNative(const QString &accelerator)
{
    const QString canonical = Accelerator::normalize(accelerator);
    if (canonical.isEmpty() || canonical.contains(QLatin1Char(' '))) return {};
    const QStringList parts = canonical.split(QLatin1Char('+'));
    if (parts.isEmpty()) return {};
    quint32 mods = 0;
    for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
        const QString &m = parts.at(i);
        if (m == u"Ctrl") mods |= kModControl;
        else if (m == u"Alt") mods |= kModAlt;
        else if (m == u"Shift") mods |= kModShift;
        else if (m == u"Super") mods |= kModWin;
        else return {};
    }
    const quint32 vk = windowsVkOf(parts.last());
    if (vk == 0) return {};
    return {mods, vk, true};
}

Probe probe(const QString &accelerator)
{
#ifdef Q_OS_WIN
    const WindowsNative n = windowsNative(accelerator);
    if (!n.valid) return Probe::Unknown;
    constexpr int kProbeId = 0xA7C0;
    if (RegisterHotKey(nullptr, kProbeId, n.modifiers | MOD_NOREPEAT, n.vk)) {
        UnregisterHotKey(nullptr, kProbeId);
        return Probe::Free;
    }
    return Probe::Held;
#else
    Q_UNUSED(accelerator)
    return Probe::Unknown;
#endif
}

Conflict checkWith(const QList<QJsonObject> &manifests, const QString &me,
                   const QString &accelerator, const QStringList &own,
                   Accelerator::Platform os,
                   const std::function<Probe(const QString &)> &probeFn)
{
    if (accelerator.trimmed().isEmpty()) return {};
    const QString displayed = Accelerator::display(accelerator, os);
    const QString shown = displayed.isEmpty() ? accelerator : displayed;

    for (const QJsonObject &peer : manifests) {
        const QString peerId = peer.value(QStringLiteral("id")).toString();
        if (peerId.isEmpty() || peerId == me) continue;
        const QString peerName = peer.value(QStringLiteral("name")).toString(appName(peerId));
        for (const QJsonValue &sv : peer.value(QStringLiteral("shortcuts")).toArray()) {
            const QJsonObject s = sv.toObject();
            const QString acc = s.value(QStringLiteral("accelerator")).toString();
            if (!acc.isEmpty() && sameChord(acc, accelerator)) {
                Conflict c;
                c.kind = ConflictKind::Arcade;
                c.appId = peerId;
                c.appName = peerName;
                c.shortcutId = s.value(QStringLiteral("id")).toString();
                c.message = QStringLiteral("%1 already uses %2.").arg(peerName, shown);
                return c;
            }
        }
    }

    bool mine = false;
    for (const QString &o : own) {
        if (!o.trimmed().isEmpty() && sameChord(o, accelerator)) {
            mine = true;
            break;
        }
    }
    const bool held = !mine && probeFn && (probeFn(accelerator) == Probe::Held);

    const QString action = systemActionOn(accelerator, os);
    if (!action.isEmpty()) {
        Conflict c;
        c.kind = ConflictKind::System;
        c.action = action;
        c.held = held;
        if (held) {
            c.message = QStringLiteral("%1 uses %2 for \u201C%3\u201D and doesn't let other apps take it.")
                            .arg(osName(os), shown, action);
        } else {
            c.message = QStringLiteral("%1 uses %2 for \u201C%3\u201D. Using it here replaces that everywhere.")
                            .arg(osName(os), shown, action);
        }
        return c;
    }

    if (held) {
        Conflict c;
        c.kind = ConflictKind::Held;
        c.message = QStringLiteral("Another program already uses %1. Change it there, or choose another shortcut.")
                        .arg(shown);
        return c;
    }

    return {};
}

Conflict check(const QList<QJsonObject> &manifests, const QString &me,
               const QString &accelerator, const QStringList &own)
{
    return checkWith(manifests, me, accelerator, own, platform(), probe);
}

Conflict check(const Registry *registry, const QString &me,
               const QString &accelerator, const QStringList &own)
{
    return checkWith(registry ? registry->apps() : QList<QJsonObject>{}, me, accelerator, own, platform(), probe);
}

bool releaseFromPeer(const Locations &locations, const QString &myId,
                     const QString &myVersion, const QString &appId,
                     const QString &shortcutId)
{
    Error error;
    auto client = Client::connect(locations, appId, myId, myVersion, 800, &error);
    if (!client) return false;
    // Any answer but an error is a release: applied and via say how a binding goes live, and a
    // clear binds nothing (a peer that binds by hand here answers manual, yet has let go).
    client->shortcutsSet(shortcutId, QString(), &error);
    return !error.isError();
}

bool bringToFront()
{
#ifdef Q_OS_WIN
    HWND hwnd = nullptr;
    EnumWindows(findMainWindow, reinterpret_cast<LPARAM>(&hwnd));
    if (!hwnd) return false;
    constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW;
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, flags);
    SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, flags);
    if (focusWindow(hwnd)) return true;
    // A locked foreground (ForegroundLockTimeout) refuses a process that didn't just get input. One empty mouse
    // event (no movement, no button) is input of ours, and the second try is allowed. Nothing else sees it.
    INPUT nudge{};
    nudge.type = INPUT_MOUSE;
    SendInput(1, &nudge, static_cast<int>(sizeof(INPUT)));
    return focusWindow(hwnd);
#else
    return false;
#endif
}

QString unusableOn(const QString &accelerator, Accelerator::Platform os)
{
    const QString canonical = Accelerator::normalize(accelerator);
    if (canonical.isEmpty()) return {};
    if (canonical.contains(QLatin1Char(' ')))
        return QStringLiteral("Global shortcuts can't be key sequences. Choose one combination.");
    const QStringList parts = canonical.split(QLatin1Char('+'));
    if (parts.isEmpty()) return {};
    const QString &key = parts.last();
    if (key == u"Ctrl" || key == u"Alt" || key == u"Shift" || key == u"Super")
        return QStringLiteral("Add a key to the modifiers.");
    static const QStringList standaloneKeys{
        QStringLiteral("Print"),
        QStringLiteral("Pause"),
        QStringLiteral("ScrollLock"),
        QStringLiteral("Insert"),
        QStringLiteral("Menu"),
        QStringLiteral("VolumeUp"),
        QStringLiteral("VolumeDown"),
        QStringLiteral("VolumeMute"),
        QStringLiteral("MicMute"),
        QStringLiteral("MediaPlayPause"),
        QStringLiteral("MediaNext"),
        QStringLiteral("MediaPrevious"),
        QStringLiteral("MediaStop"),
    };
    bool isFKey = false;
    if (key.startsWith(QLatin1Char('F')) && key.size() > 1) {
        bool ok = false;
        const uint n = key.mid(1).toUInt(&ok);
        isFKey = ok && n <= 255;
    }
    const bool standalone = isFKey || standaloneKeys.contains(key) || key.startsWith(QStringLiteral("Code"));
    bool strong = false;
    for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
        if (parts.at(i) != u"Shift") {
            strong = true;
            break;
        }
    }
    if (!standalone && !strong) {
        switch (os) {
        case Accelerator::Platform::Macos:
            return QStringLiteral("Include Control, Option or Command, or use a function key.");
        case Accelerator::Platform::Windows:
            return QStringLiteral("Include Ctrl, Alt or Win, or use a function key.");
        case Accelerator::Platform::Linux:
            return QStringLiteral("Include Ctrl, Alt or Super, or use a function key.");
        }
    }
    if (key.startsWith(QStringLiteral("Mouse")) || key.startsWith(QStringLiteral("Wheel")))
        return QStringLiteral("Mouse buttons can't be global shortcuts here. Choose a key.");
    return {};
}

QString unusable(const QString &accelerator)
{
    return unusableOn(accelerator, platform());
}

// ---- Recorder ---------------------------------------------------------------

struct Recorder::Impl {
#ifdef Q_OS_WIN
    std::thread thread;
    DWORD threadId = 0;
    RawKeyboard rawKeyboard;
#endif
};

Recorder::Recorder(QObject *parent) : QObject(parent), d(std::make_unique<Impl>()) {}

Recorder::~Recorder()
{
    stop();
}

void Recorder::setHeld(const QString &held)
{
    if (m_held == held) return;
    m_held = held;
    emit heldChanged();
}

bool Recorder::start()
{
#ifdef Q_OS_WIN
    if (m_active) return true;
    {
        std::lock_guard<std::mutex> lock(g_hookMutex);
        if (g_hookState.has_value()) return false;
    }
    std::promise<DWORD> readyPromise;
    std::future<DWORD> readyFuture = readyPromise.get_future();
    QPointer<Recorder> self(this);
    d->thread = std::thread([ready = std::move(readyPromise), self]() mutable {
        MSG msg{};
        // Guarantee the thread's message queue exists before PostThreadMessageW can run.
        PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
        const DWORD tid = GetCurrentThreadId();
        HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, hookProc, GetModuleHandleW(nullptr), 0);
        if (!hook) {
            ready.set_value(0);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(g_hookMutex);
            g_hookState = HookState{self, hook, tid, 0, false};
        }
        ready.set_value(tid);
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        }
        HHOOK toUnhook = hook;
        {
            std::lock_guard<std::mutex> lock(g_hookMutex);
            if (g_hookState && g_hookState->threadId == tid) {
                toUnhook = g_hookState->hook;
                g_hookState.reset();
            }
        }
        UnhookWindowsHookEx(toUnhook);
    });
    const DWORD tid = readyFuture.get();
    if (tid == 0) {
        if (d->thread.joinable()) d->thread.join();
        return false;
    }
    d->threadId = tid;
    d->rawKeyboard.suspend();
    m_held.clear();
    m_active = true;
    emit heldChanged();
    emit activeChanged();
    return true;
#else
    return false;
#endif
}

void Recorder::stop()
{
#ifdef Q_OS_WIN
    const bool wasActive = m_active;
    const bool hadHeld = !m_held.isEmpty();
    m_active = false;
    m_held.clear();
    if (d->threadId != 0) {
        PostThreadMessageW(d->threadId, WM_QUIT, 0, 0);
        d->threadId = 0;
    }
    if (d->thread.joinable()) d->thread.join();
    d->rawKeyboard.restore();
    if (hadHeld) emit heldChanged();
    if (wasActive) emit activeChanged();
#else
    if (m_active) {
        m_active = false;
        emit activeChanged();
    }
    if (!m_held.isEmpty()) {
        m_held.clear();
        emit heldChanged();
    }
#endif
}

} // namespace ArcadeLink::Hotkeys
