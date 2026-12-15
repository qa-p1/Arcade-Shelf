#include "core/ShelfSounds.h"

#include <ArcadeSound.h>

#include <optional>

namespace {
std::optional<bool> flag(const QJsonObject &sound, const char *key)
{
    const auto value = sound.value(QLatin1String(key));
    return value.isBool() ? std::optional<bool>(value.toBool()) : std::nullopt;
}
} // namespace

void ShelfSounds::apply(const QJsonObject &sound)
{
    m_setting = sound;
    if (!m_player) return;
    const auto volume = sound.value(QStringLiteral("volume"));
    m_player->setOverride(flag(sound, "enabled"), volume.isDouble() ? std::optional<int>(qBound(0, volume.toInt(), 100)) : std::nullopt,
                          flag(sound, "frequent"));
}

QJsonObject ShelfSounds::withChoice(QJsonObject sound, const QString &key, const QVariant &value)
{
    if (key == QLatin1String("enabled") || key == QLatin1String("frequent")) {
        if (value.metaType().id() == QMetaType::Bool) sound[key] = value.toBool();
        else sound.remove(key);
    } else if (key == QLatin1String("volume")) {
        bool number = false;
        const int volume = value.metaType().id() == QMetaType::QString ? 0 : value.toInt(&number);
        if (number) sound[key] = qBound(0, volume, 100);
        else sound.remove(key);
    }
    return sound;
}

void ShelfSounds::play(const QString &eventId)
{
    if (!m_player && m_starter) {
        m_player = m_starter();
        m_starter = nullptr;
        apply(m_setting);
    }
    if (m_player) m_player->play(eventId);
}

void ShelfSounds::shown()
{
    play(QStringLiteral("shelf.show"));
}

void ShelfSounds::dragEntered()
{
    play(QStringLiteral("shelf.hover"));
}

void ShelfSounds::dropStarted() { m_drop.start(); }

void ShelfSounds::itemsChanged(int before, int after, bool sameCollection)
{
    if (!m_drop.isValid()) return;
    if (m_drop.elapsed() > m_dropWaitMs) {
        m_drop.invalidate();
        return;
    }
    if (sameCollection && after == before) return;
    // The first change after a drop answers it; a switch or a shrink ends it silently.
    m_drop.invalidate();
    if (sameCollection && after > before) play(QStringLiteral("shelf.drop"));
}

void ShelfSounds::stacked()
{
    play(QStringLiteral("shelf.group"));
}

void ShelfSounds::removed(int count, int total)
{
    if (count <= 0) return;
    play(count >= total ? QStringLiteral("shelf.clear") : QStringLiteral("shelf.remove"));
}

void ShelfSounds::draggedOut(bool accepted)
{
    if (accepted) play(QStringLiteral("shelf.out"));
}
