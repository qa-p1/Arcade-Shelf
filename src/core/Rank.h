#pragma once
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QtGlobal>

// The shared Arcade ranking (Link 1.4, SPEC §5.7): one order for every list a user types into, so the same words find
// the same thing first in Shelf, Find and Box. A match falls into a tier (the user's alias, the title exactly, the
// title's start, a word's start, a keyword, anywhere in the title); inside a tier, what the user picks more often and
// more recently (frecency) comes first.
//
// This mirrors ArcadeLink::Rank and ArcadeLink::FirstFrameStats from Link 1.4 line for line. Shelf vendors Link 1.3.5
// until 1.4 is released; once the vendored copy has them, these become aliases of Link's.
namespace Shelf::Rank {

inline constexpr double DefaultHalfLifeDays = 14.0;
inline constexpr int MaxEntries = 512;
inline constexpr double MaxScore = 100.0;

// Lower case, trimmed, inner whitespace collapsed.
QString normalize(const QString &text);

struct Candidate {
    QString title;
    QStringList keywords;
    QStringList aliases;  // the user's
    int score = 0;        // a provider's own, 0-100
    double frecency = 0;  // Frecency::value
};

// "alias", "title", "prefix", "word", "keyword", "contains", "all" (empty query), or empty: no match.
QString tier(const QString &query, const Candidate &candidate);
// Indices of the matching candidates, best first: tier, then frecency, score, normalized title, input order.
QList<int> order(const QString &query, const QList<Candidate> &candidates);

// Local, per profile, never synced: each pick adds 1, the total halves every half-life, at most MaxScore per key and
// MaxEntries keys. Times are Unix seconds.
class Frecency {
public:
    explicit Frecency(double halfLifeDays = DefaultHalfLifeDays);
    void record(const QString &key, qint64 now);
    double value(const QString &key, qint64 now) const;
    void remove(const QString &key) { m_entries.remove(key); }
    void clear() { m_entries.clear(); }
    int size() const { return int(m_entries.size()); }
    QStringList keys() const { return m_entries.keys(); }
    double halfLifeDays() const { return m_halfLifeSecs / 86400.0; }
    QJsonObject toJson() const;                        // {schema, halfLifeDays, entries:{key:{score,last}}}
    static Frecency fromJson(const QJsonObject &json); // malformed entries dropped

private:
    struct Use {
        double score = 0;
        qint64 last = 0;
    };
    double decay(double score, qint64 from, qint64 to) const;
    void forgetLeast(qint64 now);
    double m_halfLifeSecs;
    QHash<QString, Use> m_entries;
};

} // namespace Shelf::Rank

namespace Shelf {
// PERF-3 (Link 1.4): shortcut to first painted frame over the last 20 shows, for app.status's status.firstFrameMs.
class FirstFrameStats {
public:
    static constexpr int BudgetMs = 100;
    static constexpr int Window = 20;
    void record(int ms);
    int last() const { return m_samples.isEmpty() ? -1 : m_samples.last(); } // -1: none yet
    int p95() const;                                                         // nearest rank; -1: none yet
    int samples() const { return int(m_samples.size()); }
    QJsonObject toJson() const; // {last, p95, samples}; last and p95 are null before the first show

private:
    QList<int> m_samples;
};
} // namespace Shelf
