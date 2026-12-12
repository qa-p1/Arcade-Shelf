#include "Rank.h"

#include <QJsonValue>
#include <algorithm>
#include <cmath>

namespace Shelf::Rank {

QString normalize(const QString &text) { return text.simplified().toLower(); }

namespace {
const QStringList &tierNames()
{
    static const QStringList names{QStringLiteral("alias"), QStringLiteral("title"), QStringLiteral("prefix"), QStringLiteral("word"),
                                   QStringLiteral("keyword"), QStringLiteral("contains"), QStringLiteral("all")};
    return names;
}

// The query starts a word of the title: at its start, or after a character that isn't a letter or digit.
bool wordPrefix(const QString &title, const QString &q)
{
    for (qsizetype i = title.indexOf(q); i >= 0; i = title.indexOf(q, i + 1))
        if (i == 0 || !title.at(i - 1).isLetterOrNumber()) return true;
    return false;
}

int tierIndex(const QString &q, const Candidate &c)
{
    if (q.isEmpty()) return 6;
    for (const QString &a : c.aliases)
        if (normalize(a) == q) return 0;
    const QString title = normalize(c.title);
    if (title == q) return 1;
    if (title.startsWith(q)) return 2;
    if (wordPrefix(title, q)) return 3;
    for (const QStringList *list : {&c.keywords, &c.aliases})
        for (const QString &k : *list)
            if (normalize(k).startsWith(q)) return 4;
    if (title.contains(q)) return 5;
    return -1;
}
} // namespace

QString tier(const QString &query, const Candidate &candidate)
{
    const int t = tierIndex(normalize(query), candidate);
    return t < 0 ? QString() : tierNames().at(t);
}

QList<int> order(const QString &query, const QList<Candidate> &candidates)
{
    const QString q = normalize(query);
    struct Hit {
        int tier;
        int index;
        QString title;
    };
    QList<Hit> hits;
    for (int i = 0; i < candidates.size(); ++i) {
        const int t = tierIndex(q, candidates.at(i));
        if (t >= 0) hits.append(Hit{t, i, normalize(candidates.at(i).title)});
    }
    std::stable_sort(hits.begin(), hits.end(), [&](const Hit &a, const Hit &b) {
        if (a.tier != b.tier) return a.tier < b.tier;
        const Candidate &ca = candidates.at(a.index), &cb = candidates.at(b.index);
        if (ca.frecency != cb.frecency) return ca.frecency > cb.frecency;
        if (ca.score != cb.score) return ca.score > cb.score;
        if (a.title != b.title) return a.title < b.title;
        return a.index < b.index;
    });
    QList<int> out;
    out.reserve(hits.size());
    for (const Hit &h : hits) out.append(h.index);
    return out;
}

Frecency::Frecency(double halfLifeDays)
    : m_halfLifeSecs((std::isfinite(halfLifeDays) ? qMax(halfLifeDays, 1.0 / 24.0) : DefaultHalfLifeDays) * 86400.0)
{
}

double Frecency::decay(double score, qint64 from, qint64 to) const
{
    const double age = to > from ? double(to - from) : 0.0;
    return score * std::pow(0.5, age / m_halfLifeSecs);
}

void Frecency::record(const QString &key, qint64 now)
{
    auto it = m_entries.find(key);
    if (it == m_entries.end()) {
        m_entries.insert(key, Use{1.0, now});
    } else {
        it->score = qMin(decay(it->score, it->last, now) + 1.0, MaxScore);
        it->last = qMax(it->last, now);
    }
    if (m_entries.size() > MaxEntries) forgetLeast(now);
}

void Frecency::forgetLeast(qint64 now)
{
    while (m_entries.size() > MaxEntries) {
        QString least;
        double lowest = 0;
        bool first = true;
        for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it) {
            const double v = decay(it->score, it->last, now);
            if (first || v < lowest || (v == lowest && it.key() > least)) {
                least = it.key();
                lowest = v;
                first = false;
            }
        }
        m_entries.remove(least);
    }
}

double Frecency::value(const QString &key, qint64 now) const
{
    const auto it = m_entries.constFind(key);
    return it == m_entries.cend() ? 0.0 : decay(it->score, it->last, now);
}

QJsonObject Frecency::toJson() const
{
    QJsonObject entries;
    for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it)
        entries.insert(it.key(), QJsonObject{{QStringLiteral("score"), it->score}, {QStringLiteral("last"), it->last}});
    return QJsonObject{{QStringLiteral("schema"), 1}, {QStringLiteral("halfLifeDays"), halfLifeDays()}, {QStringLiteral("entries"), entries}};
}

Frecency Frecency::fromJson(const QJsonObject &json)
{
    const double days = json.value(QStringLiteral("halfLifeDays")).toDouble(DefaultHalfLifeDays);
    Frecency f(days > 0 ? days : DefaultHalfLifeDays);
    const QJsonObject entries = json.value(QStringLiteral("entries")).toObject();
    qint64 newest = 0;
    for (auto it = entries.constBegin(); it != entries.constEnd(); ++it) {
        const QJsonObject e = it.value().toObject();
        const double score = e.value(QStringLiteral("score")).toDouble(-1);
        const QJsonValue last = e.value(QStringLiteral("last"));
        if (!std::isfinite(score) || score <= 0 || !last.isDouble() || last.toDouble() < 0) continue;
        f.m_entries.insert(it.key(), Use{qMin(score, MaxScore), qint64(last.toDouble())});
        newest = qMax(newest, qint64(last.toDouble()));
    }
    if (f.m_entries.size() > MaxEntries) f.forgetLeast(newest);
    return f;
}

} // namespace Shelf::Rank

namespace Shelf {
void FirstFrameStats::record(int ms)
{
    if (m_samples.size() >= Window) m_samples.removeFirst();
    m_samples.append(qMax(0, ms));
}

int FirstFrameStats::p95() const
{
    if (m_samples.isEmpty()) return -1;
    QList<int> sorted = m_samples;
    std::sort(sorted.begin(), sorted.end());
    const qsizetype rank = qMax<qsizetype>(1, (sorted.size() * 95 + 99) / 100);
    return sorted.at(rank - 1);
}

QJsonObject FirstFrameStats::toJson() const
{
    return QJsonObject{{QStringLiteral("last"), m_samples.isEmpty() ? QJsonValue() : QJsonValue(last())},
                       {QStringLiteral("p95"), m_samples.isEmpty() ? QJsonValue() : QJsonValue(p95())},
                       {QStringLiteral("samples"), samples()}};
}
} // namespace Shelf
