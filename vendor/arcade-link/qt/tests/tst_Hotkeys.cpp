#include "ArcadeHotkeys.h"
#include "ArcadeAccelerator.h"
#include "ArcadeLink.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#ifndef ARCADE_LINK_VECTORS
#define ARCADE_LINK_VECTORS "spec/vectors"
#endif
#ifndef ARCADE_LINK_DATA
#define ARCADE_LINK_DATA "crates/arcade-link/data"
#endif

using namespace ArcadeLink;
using namespace ArcadeLink::Hotkeys;

static QJsonObject loadJson(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) qFatal("cannot open %s", qPrintable(path));
    return QJsonDocument::fromJson(f.readAll()).object();
}

class HotkeysTest : public QObject {
    Q_OBJECT
private slots:
    void bundledSystemSheetsMatchSourceData()
    {
        const QString dataDir = QStringLiteral(ARCADE_LINK_DATA);
        const QJsonObject winFile = loadJson(dataDir + QStringLiteral("/windows-system.json"));
        const QJsonObject macFile = loadJson(dataDir + QStringLiteral("/macos-system.json"));
        QCOMPARE(systemSheet(Accelerator::Platform::Windows), winFile);
        QCOMPARE(systemSheet(Accelerator::Platform::Macos), macFile);
        QVERIFY(systemSheet(Accelerator::Platform::Linux).isEmpty());
    }

    void systemSheetsLoadAndMatch()
    {
        QCOMPARE(systemActionOn(QStringLiteral("Super+E"), Accelerator::Platform::Windows),
                 QStringLiteral("Open File Explorer"));
        QVERIFY(systemActionOn(QStringLiteral("Ctrl+Alt+Shift+L"), Accelerator::Platform::Windows).isEmpty());
        QVERIFY(!systemActionOn(QStringLiteral("Super+Space"), Accelerator::Platform::Macos).isEmpty());
        QVERIFY(systemActionOn(QStringLiteral("Super+E"), Accelerator::Platform::Linux).isEmpty());
    }

    void unusableChords()
    {
        QVERIFY(!unusable(QStringLiteral("Shift+A")).isEmpty());
        QVERIFY(!unusable(QStringLiteral("A")).isEmpty());
        QVERIFY(!unusable(QStringLiteral("Ctrl")).isEmpty());
        QVERIFY(!unusable(QStringLiteral("Ctrl+K Ctrl+S")).isEmpty());
        QVERIFY(!unusable(QStringLiteral("Ctrl+MouseLeft")).isEmpty());
        QVERIFY(unusable(QStringLiteral("F8")).isEmpty());
        QVERIFY(unusable(QStringLiteral("Shift+F8")).isEmpty());
        QVERIFY(unusable(QStringLiteral("Print")).isEmpty());
        QVERIFY(unusable(QStringLiteral("Super+Slash")).isEmpty());
        QVERIFY(unusable(QStringLiteral("Ctrl+Alt+BracketLeft")).isEmpty());
        QVERIFY(unusable(QStringLiteral("VolumeMute")).isEmpty());
        QVERIFY(unusable(QStringLiteral("Code200")).isEmpty());

        QCOMPARE(unusableOn(QStringLiteral("A"), Accelerator::Platform::Windows),
                 QStringLiteral("Include Ctrl, Alt or Win, or use a function key."));
        QCOMPARE(unusableOn(QStringLiteral("A"), Accelerator::Platform::Macos),
                 QStringLiteral("Include Control, Option or Command, or use a function key."));
        QCOMPARE(unusableOn(QStringLiteral("A"), Accelerator::Platform::Linux),
                 QStringLiteral("Include Ctrl, Alt or Super, or use a function key."));
    }

    void windowsNamesRoundTrip()
    {
        const QStringList keys{
            QStringLiteral("A"), QStringLiteral("Z"), QStringLiteral("0"), QStringLiteral("9"),
            QStringLiteral("F1"), QStringLiteral("F24"), QStringLiteral("Space"), QStringLiteral("Slash"),
            QStringLiteral("BracketLeft"), QStringLiteral("Print"), QStringLiteral("Pause"),
            QStringLiteral("Numpad3"), QStringLiteral("NumpadAdd"), QStringLiteral("Menu"),
            QStringLiteral("Code200"),
        };
        for (const QString &key : keys) {
            const quint32 vk = windowsVkOf(key);
            QVERIFY2(vk != 0, qPrintable(key));
            QCOMPARE(windowsKeyName(vk, false), key);
        }
        QCOMPARE(windowsKeyName(0x0D, true), QStringLiteral("NumpadEnter"));
        QCOMPARE(windowsKeyName(0x0D, false), QStringLiteral("Enter"));

        const WindowsNative lens = windowsNative(QStringLiteral("Ctrl+Alt+Shift+L"));
        QVERIFY(lens.valid);
        QCOMPARE(lens.modifiers, quint32(2 | 1 | 4));
        QCOMPARE(lens.vk, quint32(0x4C));

        const WindowsNative slash = windowsNative(QStringLiteral("Super+Slash"));
        QVERIFY(slash.valid);
        QCOMPARE(slash.modifiers, quint32(8));
        QCOMPARE(slash.vk, quint32(0xBF));

        QVERIFY(!windowsNative(QStringLiteral("Ctrl+K Ctrl+S")).valid);
    }

    void overwriteRules()
    {
        Conflict peer;
        peer.kind = ConflictKind::Arcade;
        peer.appId = QStringLiteral("arcade.find");
        peer.appName = QStringLiteral("Arcade Find");
        peer.shortcutId = QStringLiteral("main");
        QVERIFY(peer.isConflict());
        QVERIFY(peer.canOverwrite());
        QCOMPARE(peer.overwriteLabel(), QStringLiteral("Take it from Find"));

        Conflict held;
        held.kind = ConflictKind::Held;
        QVERIFY(held.isConflict());
        QVERIFY(!held.canOverwrite());

        Conflict sysHeld;
        sysHeld.kind = ConflictKind::System;
        sysHeld.action = QStringLiteral("Lock");
        sysHeld.held = true;
        QVERIFY(!sysHeld.canOverwrite());

        Conflict sysSoft;
        sysSoft.kind = ConflictKind::System;
        sysSoft.action = QStringLiteral("Copy");
        sysSoft.held = false;
        QVERIFY(sysSoft.canOverwrite());
        QCOMPARE(sysSoft.overwriteLabel(), QStringLiteral("Use anyway"));

        const Conflict other = Conflict::other(QStringLiteral("Bound in Hyprland"));
        QVERIFY(other.isConflict());
        QVERIFY(other.canOverwrite());
        QCOMPARE(other.overwriteLabel(), QStringLiteral("Use anyway"));
        QCOMPARE(other.message, QStringLiteral("Bound in Hyprland"));
    }

    void checkOrderAndMessages()
    {
        const QList<QJsonObject> manifests{
            QJsonObject{
                {QStringLiteral("schema"), 1},
                {QStringLiteral("id"), QStringLiteral("arcade.find")},
                {QStringLiteral("name"), QStringLiteral("Arcade Find")},
                {QStringLiteral("shortcuts"), QJsonArray{
                    QJsonObject{{QStringLiteral("id"), QStringLiteral("show")}, {QStringLiteral("accelerator"), QStringLiteral("Ctrl+Alt+F")}},
                    QJsonObject{{QStringLiteral("id"), QStringLiteral("explorer")}, {QStringLiteral("accelerator"), QStringLiteral("Super+E")}},
                }},
            },
            QJsonObject{
                {QStringLiteral("schema"), 1},
                {QStringLiteral("id"), QStringLiteral("arcade.shelf")},
                {QStringLiteral("name"), QStringLiteral("Arcade Shelf")},
                {QStringLiteral("shortcuts"), QJsonArray{
                    QJsonObject{{QStringLiteral("id"), QStringLiteral("show-shelf")}, {QStringLiteral("accelerator"), QStringLiteral("Ctrl+Alt+S")}},
                }},
            },
        };

        const auto alwaysHeld = [](const QString &) { return Probe::Held; };
        const auto alwaysFree = [](const QString &) { return Probe::Free; };

        // (1) Peer conflict wins over system sheet and OS probe.
        const Conflict c1 = checkWith(manifests, QStringLiteral("arcade.shelf"),
                                      QStringLiteral("alt+control+f"), {}, Accelerator::Platform::Windows, alwaysHeld);
        QCOMPARE(c1.kind, ConflictKind::Arcade);
        QCOMPARE(c1.appId, QStringLiteral("arcade.find"));
        QCOMPARE(c1.shortcutId, QStringLiteral("show"));
        QCOMPARE(c1.message, QStringLiteral("Arcade Find already uses Ctrl+Alt+F."));
        QVERIFY(c1.canOverwrite());
        QCOMPARE(c1.overwriteLabel(), QStringLiteral("Take it from Find"));

        // Peer wins over system sheet too (Super+E is also Open File Explorer).
        const Conflict c1b = checkWith(manifests, QStringLiteral("arcade.shelf"),
                                       QStringLiteral("Win+E"), {}, Accelerator::Platform::Windows, alwaysHeld);
        QCOMPARE(c1b.kind, ConflictKind::Arcade);
        QCOMPARE(c1b.appId, QStringLiteral("arcade.find"));
        QCOMPARE(c1b.message, QStringLiteral("Arcade Find already uses Win+E."));

        // (2) System sheet: held vs unheld.
        const Conflict c2Soft = checkWith({}, QStringLiteral("arcade.shelf"),
                                          QStringLiteral("Super+E"), {}, Accelerator::Platform::Windows, alwaysFree);
        QCOMPARE(c2Soft.kind, ConflictKind::System);
        QVERIFY(!c2Soft.held);
        QVERIFY(c2Soft.canOverwrite());
        QCOMPARE(c2Soft.overwriteLabel(), QStringLiteral("Use anyway"));
        QCOMPARE(c2Soft.message,
                 QStringLiteral("Windows uses Win+E for \u201COpen File Explorer\u201D. Using it here replaces that everywhere."));

        const Conflict c2Hard = checkWith({}, QStringLiteral("arcade.shelf"),
                                          QStringLiteral("Super+L"), {}, Accelerator::Platform::Windows, alwaysHeld);
        QCOMPARE(c2Hard.kind, ConflictKind::System);
        QVERIFY(c2Hard.held);
        QVERIFY(!c2Hard.canOverwrite());
        QCOMPARE(c2Hard.message,
                 QStringLiteral("Windows uses Win+L for \u201CLock the PC\u201D and doesn't let other apps take it."));

        // (3) Held by another program.
        const Conflict c3 = checkWith(manifests, QStringLiteral("arcade.shelf"),
                                      QStringLiteral("Ctrl+Alt+K"), {}, Accelerator::Platform::Windows, alwaysHeld);
        QCOMPARE(c3.kind, ConflictKind::Held);
        QVERIFY(!c3.canOverwrite());
        QCOMPARE(c3.message,
                 QStringLiteral("Another program already uses Ctrl+Alt+K. Change it there, or choose another shortcut."));

        // Own current binding is skipped for probe and never conflicts with itself.
        const Conflict self = checkWith(manifests, QStringLiteral("arcade.shelf"),
                                        QStringLiteral("Ctrl+Alt+S"), {QStringLiteral("Ctrl+Alt+S")},
                                        Accelerator::Platform::Windows, alwaysHeld);
        QVERIFY(!self.isConflict());

        // Empty accelerator is never a conflict.
        QVERIFY(!checkWith(manifests, QStringLiteral("arcade.shelf"), QString(), {},
                           Accelerator::Platform::Windows, alwaysHeld).isConflict());

        // Conformance accelerator equivalence vectors in peer matching.
        const QJsonObject vec = loadJson(QStringLiteral(ARCADE_LINK_VECTORS "/accelerators.json"));
        for (const QJsonValue &pairVal : vec.value(QStringLiteral("same")).toArray()) {
            const QJsonArray pair = pairVal.toArray();
            const QString a = pair.at(0).toString();
            const QString b = pair.at(1).toString();
            const QList<QJsonObject> peerList{
                QJsonObject{
                    {QStringLiteral("schema"), 1},
                    {QStringLiteral("id"), QStringLiteral("arcade.find")},
                    {QStringLiteral("name"), QStringLiteral("Arcade Find")},
                    {QStringLiteral("shortcuts"), QJsonArray{
                        QJsonObject{{QStringLiteral("id"), QStringLiteral("s")}, {QStringLiteral("accelerator"), a}},
                    }},
                },
            };
            const Conflict hit = checkWith(peerList, QStringLiteral("arcade.shelf"), b, {},
                                           Accelerator::Platform::Linux, alwaysFree);
            QVERIFY2(hit.kind == ConflictKind::Arcade, qPrintable(a + QStringLiteral(" vs ") + b));
        }
    }

    void checkWithRegistryReadsManifests()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const Locations loc = Locations::under(dir.path());
        const QString fakeExe = dir.filePath(QStringLiteral("find.bin"));
        {
            QFile f(fakeExe);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("x");
        }
        const QJsonObject manifest{
            {QStringLiteral("schema"), 1},
            {QStringLiteral("id"), QStringLiteral("arcade.find")},
            {QStringLiteral("name"), QStringLiteral("Arcade Find")},
            {QStringLiteral("version"), QStringLiteral("1.4.0")},
            {QStringLiteral("executable"), fakeExe},
            {QStringLiteral("shortcuts"), QJsonArray{
                QJsonObject{{QStringLiteral("id"), QStringLiteral("show")}, {QStringLiteral("accelerator"), QStringLiteral("Ctrl+Alt+F")}},
            }},
        };
        QString err;
        QVERIFY2(writeManifest(loc, manifest, &err), qPrintable(err));
        Registry reg(loc);
        reg.refresh();
        const Conflict c = check(&reg, QStringLiteral("arcade.shelf"), QStringLiteral("Ctrl+Alt+F"));
        QCOMPARE(c.kind, ConflictKind::Arcade);
        QCOMPARE(c.appId, QStringLiteral("arcade.find"));
        QCOMPARE(c.shortcutId, QStringLiteral("show"));
    }

    void releaseFromPeerClearsOverLink()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const Locations loc = Locations::under(dir.path());

        QString receivedId;
        QString receivedAccel = QStringLiteral("UNSET");
        QString answer = QStringLiteral("native");

        Server server(QStringLiteral("arcade.find"), QStringLiteral("1.4.0"), loc);
        server.shortcutsSet = [&](const QJsonObject &params, const Responder &r) {
            receivedId = params.value(QStringLiteral("id")).toString();
            receivedAccel = params.value(QStringLiteral("accelerator")).toString();
            if (answer == QStringLiteral("error")) {
                r.fail(Error{QStringLiteral("unavailable"), QStringLiteral("can't clear"), {}, -1});
                return;
            }
            // Wayland without Hyprland answers manual (applied false): a clear has still let go.
            r.done(QJsonObject{{QStringLiteral("applied"), answer == QStringLiteral("native")}, {QStringLiteral("via"), answer}});
        };
        QString startErr;
        QVERIFY2(server.start(&startErr), qPrintable(startErr));

        const auto runOnWorker = [&](const QString &appId, const QString &shortcutId) {
            bool result = false;
            QEventLoop loop;
            auto *worker = QThread::create([&] {
                result = releaseFromPeer(loc, QStringLiteral("arcade.shelf"), QStringLiteral("1.4.0"), appId, shortcutId);
            });
            QObject::connect(worker, &QThread::finished, &loop, &QEventLoop::quit);
            worker->start();
            loop.exec();
            worker->wait();
            delete worker;
            return result;
        };

        QVERIFY(runOnWorker(QStringLiteral("arcade.find"), QStringLiteral("show")));
        QCOMPARE(receivedId, QStringLiteral("show"));
        QCOMPARE(receivedAccel, QString());

        answer = QStringLiteral("manual");
        QVERIFY(runOnWorker(QStringLiteral("arcade.find"), QStringLiteral("show")));

        answer = QStringLiteral("error");
        QVERIFY(!runOnWorker(QStringLiteral("arcade.find"), QStringLiteral("show")));

        // Peer not running returns false.
        QVERIFY(!runOnWorker(QStringLiteral("arcade.missing"), QStringLiteral("show")));

        server.stop();
    }

    void nativeProbeAndRecorderLifecycle()
    {
#ifdef Q_OS_WIN
        // Pick an unused F-key combo so the test doesn't collide with desktop apps.
        const QString chord = QStringLiteral("Ctrl+Alt+Shift+F19");
        const WindowsNative n = windowsNative(chord);
        QVERIFY(n.valid);
        QCOMPARE(probe(chord), Probe::Free);
        constexpr int kTestId = 0xA7C1;
        QVERIFY(RegisterHotKey(nullptr, kTestId, n.modifiers | MOD_NOREPEAT, n.vk));
        QCOMPARE(probe(chord), Probe::Held);
        QVERIFY(UnregisterHotKey(nullptr, kTestId));
        QCOMPARE(probe(chord), Probe::Free);

        Recorder r1;
        Recorder r2;
        QVERIFY(!r1.active());
        QVERIFY(r1.start());
        QVERIFY(r1.active());
        // Only one hook recording may run at a time.
        QVERIFY(!r2.start());
        QVERIFY(!r2.active());
        r1.stop();
        QVERIFY(!r1.active());
        // After stop, another recorder can start cleanly.
        QVERIFY(r2.start());
        QVERIFY(r2.active());
        r2.stop();
        QVERIFY(!r2.active());
#else
        QCOMPARE(probe(QStringLiteral("Ctrl+Alt+S")), Probe::Unknown);
        Recorder r;
        QVERIFY(!r.start());
        QVERIFY(!r.active());
#endif
    }
};

QTEST_GUILESS_MAIN(HotkeysTest)
#include "tst_Hotkeys.moc"
