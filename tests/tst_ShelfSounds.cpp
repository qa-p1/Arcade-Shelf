// Shelf's wooden tray sounds (SOUND-SPEC §4, plan Task 12), recorded through Link's ArcadeSound.
#include "core/ShelfSounds.h"

#include <ArcadeSound.h>
#include <QTemporaryDir>
#include <QTest>

using namespace ArcadeLink;

namespace {
struct Record : SoundOutput {
    QStringList *clips;
    QList<double> *gains;
    Record(QStringList *c, QList<double> *g) : clips(c), gains(g) {}
    void play(const QString &clip, const QByteArray &, double gain) override
    {
        clips->append(clip);
        gains->append(gain);
    }
};
} // namespace

class TestShelfSounds : public QObject {
    Q_OBJECT
    QTemporaryDir dir;
    QStringList clips;
    QList<double> gains;
    std::unique_ptr<ArcadeSound> player;
    ShelfSounds sounds;

    void gap() { QTest::qWait(70); }

private slots:
    void init()
    {
        clips.clear();
        gains.clear();
        player = std::make_unique<ArcadeSound>(QStringLiteral("arcade.shelf"), Locations::under(dir.path()), std::make_unique<Record>(&clips, &gains),
                                               -5000, [] { return OsSoundGates{}; });
        sounds = ShelfSounds{};
        sounds.setPlayer(player.get());
    }

    void drop_group_remove()
    {
        sounds.shown();
        gap();
        sounds.dragEntered();
        gap();
        sounds.dropStarted();
        QVERIFY2(clips.size() == 2, "the drop sound waits for the items");
        sounds.itemsChanged(2, 3, true);
        gap();
        sounds.stacked();
        gap();
        sounds.removed(1, 3);
        QCOMPARE(clips, (QStringList{"wood-show", "wood-wake", "wood-drop", "wood-stack", "wood-lift"}));
    }

    void a_refresh_before_the_items_arrive_keeps_waiting()
    {
        sounds.dropStarted();
        sounds.itemsChanged(2, 2, true); // a refresh queued before the add
        sounds.itemsChanged(2, 3, true);
        QCOMPARE(clips, (QStringList{"wood-drop"}));
    }

    void a_drop_that_never_lands_is_forgotten()
    {
        sounds.setDropWait(50);
        sounds.dropStarted();
        QTest::qWait(80);
        sounds.itemsChanged(2, 3, true); // another app adding later isn't this drop
        QVERIFY(clips.isEmpty());
    }

    void growth_without_a_drop_is_silent()
    {
        sounds.itemsChanged(0, 4, true);
        sounds.dropStarted();
        sounds.itemsChanged(4, 1, false); // switched collection
        QVERIFY(clips.isEmpty());
    }

    void drag_out()
    {
        sounds.draggedOut(false);
        QVERIFY(clips.isEmpty());
        sounds.draggedOut(true);
        QCOMPARE(clips, (QStringList{"wood-out"}));
    }

    void clear()
    {
        sounds.removed(3, 3);
        QCOMPARE(clips, (QStringList{"wood-clear"}));
        gap();
        sounds.removed(0, 3);
        QCOMPARE(clips.size(), 1);
    }

    void starts_on_the_first_sound_only()
    {
        ShelfSounds lazy;
        int starts = 0;
        lazy.setStarter([&] {
            ++starts;
            return player.get();
        });
        lazy.apply(QJsonObject{{"volume", 30}});
        lazy.dropStarted();
        lazy.itemsChanged(1, 1, true);
        lazy.draggedOut(false);
        lazy.removed(0, 2);
        QCOMPARE(starts, 0);
        lazy.shown();
        gap();
        lazy.dragEntered();
        QCOMPARE(starts, 1);
        QCOMPARE(clips, (QStringList{"wood-show", "wood-wake"}));
        QVERIFY2(qAbs(gains.first() - 0.3) < 0.05, "the setting set before the start still applies");
    }

    void settings_keep_only_valid_choices()
    {
        QJsonObject sound;
        sound = ShelfSounds::withChoice(sound, "enabled", false);
        sound = ShelfSounds::withChoice(sound, "volume", 75);
        sound = ShelfSounds::withChoice(sound, "frequent", true);
        QCOMPARE(sound, (QJsonObject{{"enabled", false}, {"volume", 75}, {"frequent", true}}));
        QCOMPARE(ShelfSounds::withChoice(sound, "volume", 250)["volume"].toInt(), 100);
        QVERIFY(!ShelfSounds::withChoice(sound, "enabled", "same").contains("enabled"));
        QVERIFY(!ShelfSounds::withChoice(sound, "volume", "loud").contains("volume"));
        QVERIFY(!ShelfSounds::withChoice(sound, "frequent", QVariant()).contains("frequent"));
        QCOMPARE(ShelfSounds::withChoice(sound, "pitch", true), sound);
    }

    void own_settings_override_the_suite()
    {
        sounds.apply(QJsonObject{{"enabled", false}});
        sounds.shown();
        QVERIFY(clips.isEmpty());
        sounds.apply(QJsonObject{{"volume", 30}});
        sounds.shown();
        QCOMPARE(clips, (QStringList{"wood-show"}));
        QVERIFY2(qAbs(gains.first() - 0.3) < 0.05, qPrintable(QString::number(gains.first())));
    }
};

QTEST_GUILESS_MAIN(TestShelfSounds)
#include "tst_ShelfSounds.moc"
