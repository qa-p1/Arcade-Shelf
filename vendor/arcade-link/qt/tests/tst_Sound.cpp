// The Qt twin of Link's sound module: same vectors, same rules.
#include "ArcadeSound.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

using namespace ArcadeLink;

namespace {
struct Recorder : SoundOutput {
    QList<QPair<QString, double>> *log;
    explicit Recorder(QList<QPair<QString, double>> *l) : log(l) {}
    void play(const QString &clip, const QByteArray &, double gain) override { log->append({clip, gain}); }
};
}

class SoundTest : public QObject {
    Q_OBJECT
private slots:
    void vectors()
    {
        QFile f(QStringLiteral(ARCADE_LINK_VECTORS "/sound.json"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonArray cases = QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("cases")).toArray();
        QVERIFY(cases.size() >= 15);
        for (const QJsonValue &cv : cases) {
            const QJsonObject c = cv.toObject();
            const QString name = c.value(QStringLiteral("name")).toString();
            const QJsonObject e = c.value(QStringLiteral("env")).toObject();
            SoundEnv env;
            env.enabled = e.value(QStringLiteral("enabled")).toBool();
            env.volume = e.value(QStringLiteral("volume")).toInt();
            env.frequent = e.value(QStringLiteral("frequent")).toBool();
            env.osUiSounds = e.value(QStringLiteral("os_ui_sounds")).toBool();
            env.osInputFeedback = e.value(QStringLiteral("os_input_feedback")).toBool();
            env.dnd = e.value(QStringLiteral("dnd")).toBool();
            SoundGate gate(0);
            const QJsonArray steps = c.value(QStringLiteral("steps")).toArray();
            const QJsonArray expect = c.value(QStringLiteral("expect")).toArray();
            QCOMPARE(steps.size(), expect.size());
            for (int i = 0; i < steps.size(); ++i) {
                const QJsonObject s = steps.at(i).toObject();
                const auto it = soundEvents().constFind(s.value(QStringLiteral("event")).toString());
                std::optional<double> got;
                if (it != soundEvents().constEnd())
                    got = gate.decide(*it, s.value(QStringLiteral("at_ms")).toInteger(), env);
                const QJsonValue want = expect.at(i);
                if (want.isNull())
                    QVERIFY2(!got, qPrintable(name + QStringLiteral(" step ") + QString::number(i)));
                else {
                    QVERIFY2(got.has_value(), qPrintable(name + QStringLiteral(" step ") + QString::number(i)));
                    QVERIFY2(qAbs(*got - want.toDouble()) < 0.0005, qPrintable(name + QStringLiteral(" got ") + QString::number(*got)));
                }
            }
        }
    }

    void table_matches_rust()
    {
        QCOMPARE(soundEvents().size(), 52);
        QCOMPARE(soundEvents().value(QStringLiteral("shelf.drop")).clip, QStringLiteral("wood-drop"));
        QCOMPARE(soundEvents().value(QStringLiteral("wheel.hover")).variants.size(), 6);
        QVERIFY(!soundClip(QStringLiteral("paired")).isEmpty());
    }

    void unknown_event_ignored()
    {
        QTemporaryDir dir;
        QList<QPair<QString, double>> log;
        ArcadeSound s(QStringLiteral("arcade.wheel"), Locations::under(dir.path()), std::make_unique<Recorder>(&log), -5000,
                      [] { return OsSoundGates{}; });
        s.play(QStringLiteral("wheel.boom"));
        s.play(QStringLiteral("wheel.select"));
        s.playVariant(QStringLiteral("wheel.hover"), 3);
        s.playVariant(QStringLiteral("wheel.hover"), 9);
        QCOMPARE(log.size(), 2);
        QCOMPARE(log.at(0).first, QStringLiteral("select"));
        QVERIFY(qAbs(log.at(0).second - 0.6) < 1e-6);
        QCOMPARE(log.at(1).first, QStringLiteral("tick-3"));
    }

    void override_and_suite_switch()
    {
        QTemporaryDir dir;
        const Locations loc = Locations::under(dir.path());
        QList<QPair<QString, double>> log;
        ArcadeSound s(QStringLiteral("arcade.find"), loc, std::make_unique<Recorder>(&log), -5000, [] { return OsSoundGates{}; });
        s.setOverride(false, std::nullopt, std::nullopt);
        s.play(QStringLiteral("find.open"));
        QVERIFY(log.isEmpty());
        s.setOverride(std::nullopt, 100, std::nullopt);
        s.play(QStringLiteral("find.launch"));
        QCOMPARE(log.size(), 1);
        QCOMPARE(log.at(0).second, 1.0);

        SoundSuitePrefs off;
        off.enabled = false;
        QVERIFY(off.save(loc.soundPrefsPath()));
        ArcadeSound s2(QStringLiteral("arcade.find"), loc, std::make_unique<Recorder>(&log), -5000, [] { return OsSoundGates{}; });
        s2.play(QStringLiteral("find.close"));
        QCOMPARE(log.size(), 1);
    }

    void os_gates_and_startup_window()
    {
        QTemporaryDir dir;
        QList<QPair<QString, double>> log;
        ArcadeSound quiet(QStringLiteral("arcade.find"), Locations::under(dir.path()), std::make_unique<Recorder>(&log), -1,
                          [] { return OsSoundGates{}; });
        quiet.play(QStringLiteral("find.open"));
        ArcadeSound muted(QStringLiteral("arcade.find"), Locations::under(dir.path()), std::make_unique<Recorder>(&log), -5000,
                          [] { OsSoundGates g; g.uiSounds = false; return g; });
        muted.play(QStringLiteral("find.open"));
        QVERIFY(log.isEmpty());
    }

    void prefs_defaults_when_missing()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("sound.json"));
        SoundSuitePrefs p = SoundSuitePrefs::load(path);
        QCOMPARE(p.enabled, true);
        QCOMPARE(p.volume, 60);
        QCOMPARE(p.frequent, true);
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(R"({"schema": 3, "volume": 300, "spatial": {"x": 1}})");
        f.close();
        p = SoundSuitePrefs::load(path);
        QCOMPARE(p.volume, 100);
        p.volume = 40;
        QVERIFY(p.save(path));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        QCOMPARE(o.value(QStringLiteral("spatial")).toObject().value(QStringLiteral("x")).toInt(), 1);
        QCOMPARE(o.value(QStringLiteral("volume")).toInt(), 40);
        f.close();
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("{broken");
        f.close();
        QCOMPARE(SoundSuitePrefs::load(path).volume, 60);
    }

    void os_reading_never_crashes()
    {
        const OsSoundGates g = readOsSoundGates();
        Q_UNUSED(g);
        QVERIFY(!systemSoundBackend().isEmpty());
    }
};

QTEST_GUILESS_MAIN(SoundTest)
#include "tst_Sound.moc"
