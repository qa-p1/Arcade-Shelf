#pragma once
// Shelf's sounds (Arcade Link SPEC §8.8): the wooden tray set. The controller
// reports what happened; this picks the event and plays it through Link's
// ArcadeSound, which applies every rule (off, volume, OS sound settings, bursts).

#include <QElapsedTimer>
#include <QJsonObject>
#include <QVariant>

#include <functional>

namespace ArcadeLink {
class ArcadeSound;
}

class ShelfSounds {
public:
    void setPlayer(ArcadeLink::ArcadeSound *player) { m_player = player; }
    // Starts the player on the first sound, so a Shelf that never makes one never loads
    // the sound system (Shelf is resident and keeps its idle memory small).
    void setStarter(std::function<ArcadeLink::ArcadeSound *()> starter) { m_starter = std::move(starter); }
    // The "sound" setting: enabled, volume and frequent follow all Arcade apps until set.
    void apply(const QJsonObject &sound);
    // The "sound" setting with one choice changed: enabled and frequent take a bool, volume
    // 0 to 100. "same", or anything else, removes the choice so it follows the suite again.
    static QJsonObject withChoice(QJsonObject sound, const QString &key, const QVariant &value);

    void shown();
    // Something from another app is dragged over Shelf.
    void dragEntered();
    // A drop was handed to the store; the sound waits until its items arrive.
    void dropStarted();
    // How long a drop waits for its items before it is forgotten (copying large files takes a while).
    void setDropWait(qint64 ms) { m_dropWaitMs = ms; }
    // A snapshot arrived: the item count of the shown collection before and after, and
    // whether it is still the same collection. An unchanged one keeps the drop waiting.
    void itemsChanged(int before, int after, bool sameCollection);
    // Items dropped onto other items (reordered by drag).
    void stacked();
    // The user removed `count` of the collection's `total` items.
    void removed(int count, int total);
    // A drag out of Shelf ended; accepted when another app took it.
    void draggedOut(bool accepted);

private:
    void play(const QString &eventId);

    ArcadeLink::ArcadeSound *m_player = nullptr;
    std::function<ArcadeLink::ArcadeSound *()> m_starter;
    QJsonObject m_setting;
    QElapsedTimer m_drop;
    qint64 m_dropWaitMs = 10000;
};
