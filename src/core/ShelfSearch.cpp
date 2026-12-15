#include "ShelfSearch.h"

#include "Rank.h"
#include <QFileInfo>
#include <QLocale>
#include <QUrl>

namespace Shelf::Search {
namespace {
QString firstLine(const QString &text)
{
    for (const auto &line : text.split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        if (!trimmed.isEmpty()) return trimmed;
    }
    return {};
}

bool isText(const QString &type) { return type == u"text/plain" || type == u"text/rich"; }

bool hasOwnName(const QJsonObject &item)
{
    const QString name = item.value(QStringLiteral("name")).toString().trimmed();
    const QString text = item.value(QStringLiteral("text")).toString();
    return !name.isEmpty() && name != text.trimmed() && name != firstLine(text);
}

QString host(const QString &text)
{
    const QUrl url(text.trimmed());
    QString h = url.host();
    if (h.startsWith(QStringLiteral("www."), Qt::CaseInsensitive)) h = h.mid(4);
    return h;
}

QString shortLine(QString line)
{
    if (line.size() <= TitleChars) return line;
    return line.left(TitleChars - 1).trimmed() + QChar(0x2026);
}

QString kindLabel(const QJsonObject &item)
{
    const QString type = item.value(QStringLiteral("type")).toString();
    if (type == u"folder/reference") return QStringLiteral("Folder");
    if (type == u"text/url") return QStringLiteral("Link");
    if (type == u"text/rich") return QStringLiteral("Rich text");
    if (type.startsWith(QStringLiteral("text/"))) return QStringLiteral("Text");
    const QString suffix = QFileInfo(item.value(QStringLiteral("name")).toString()).suffix();
    if (!suffix.isEmpty() && suffix.size() <= 5) return suffix.toUpper();
    return QStringLiteral("File");
}

Rank::Candidate candidate(const QJsonObject &item)
{
    Rank::Candidate c;
    c.title = itemTitle(item);
    const QString name = item.value(QStringLiteral("name")).toString();
    if (!name.isEmpty() && name != c.title) c.keywords << name;
    const QString type = item.value(QStringLiteral("type")).toString();
    if (type == u"text/url") c.keywords << host(item.value(QStringLiteral("text")).toString());
    else if (!item.value(QStringLiteral("path")).toString().isEmpty()) c.keywords << QFileInfo(item.value(QStringLiteral("path")).toString()).fileName();
    const QString alias = item.value(QStringLiteral("alias")).toString();
    if (!alias.isEmpty()) c.aliases << alias;
    c.frecency = item.value(QStringLiteral("frecency")).toDouble(0);
    return c;
}
} // namespace

QJsonObject providerManifest()
{
    return {{QStringLiteral("mode"), QStringLiteral("live")}, {QStringLiteral("title"), QStringLiteral("Shelf")}, {QStringLiteral("kinds"), QJsonArray{QStringLiteral("shelf-item")}}};
}

QString itemTitle(const QJsonObject &item)
{
    const QString type = item.value(QStringLiteral("type")).toString();
    const QString text = item.value(QStringLiteral("text")).toString();
    if (isText(type)) return shortLine(hasOwnName(item) ? item.value(QStringLiteral("name")).toString() : (firstLine(text).isEmpty() ? QStringLiteral("Text") : firstLine(text)));
    if (type == u"text/url") {
        if (hasOwnName(item)) return shortLine(item.value(QStringLiteral("name")).toString());
        const QString h = host(text);
        return shortLine(!h.isEmpty() ? h : (!firstLine(text).isEmpty() ? firstLine(text) : QStringLiteral("Link")));
    }
    const QString name = item.value(QStringLiteral("name")).toString();
    return shortLine(!name.isEmpty() ? name : QFileInfo(item.value(QStringLiteral("path")).toString()).fileName());
}

QString itemSubtitle(const QJsonObject &item)
{
    QString kind = item.value(QStringLiteral("available")).toBool(true) ? kindLabel(item) : QStringLiteral("Original unavailable");
    const QString shelf = item.value(QStringLiteral("shelfName")).toString();
    return shelf.isEmpty() ? kind : kind + QStringLiteral(" · ") + shelf;
}

bool knownAction(const QString &action) { return action == QLatin1String(OpenAction) || action == QLatin1String(CopyAction) || action == QLatin1String(RemoveAction); }

QJsonObject searchItem(const QJsonObject &item)
{
    const QString type = item.value(QStringLiteral("type")).toString();
    const QString path = item.value(QStringLiteral("path")).toString();
    const bool owned = item.value(QStringLiteral("owned")).toBool();
    QJsonObject row{{QStringLiteral("id"), item.value(QStringLiteral("id")).toString()},
                    {QStringLiteral("title"), itemTitle(item)},
                    {QStringLiteral("subtitle"), itemSubtitle(item)},
                    {QStringLiteral("kind"), QStringLiteral("shelf-item")}};
    const Rank::Candidate c = candidate(item);
    if (!c.keywords.isEmpty()) row.insert(QStringLiteral("keywords"), QJsonArray::fromStringList(c.keywords));
    if (!c.aliases.isEmpty()) row.insert(QStringLiteral("aliases"), QJsonArray::fromStringList(c.aliases));
    // A file that lives elsewhere is the same file Find lists: one row for both. Shelf's own copies are not.
    if (!owned && !path.isEmpty() && (type.startsWith(QStringLiteral("file/")) || type == u"folder/reference"))
        row.insert(QStringLiteral("mergeKey"), QStringLiteral("file:") + QFileInfo(path).absoluteFilePath());
    // Frecency (each use adds 1, halving every 14 days) as the provider's 0-100 score.
    row.insert(QStringLiteral("score"), qBound(0, int(c.frecency * 10.0 + 0.5), 100));
    const bool available = item.value(QStringLiteral("available")).toBool(true);
    QJsonArray actions;
    if (available)
        actions.append(QJsonObject{{QStringLiteral("id"), QLatin1String(OpenAction)}, {QStringLiteral("title"), QStringLiteral("Open")}, {QStringLiteral("default"), true}, {QStringLiteral("effects"), QJsonArray{QStringLiteral("opens-ui")}}});
    actions.append(QJsonObject{{QStringLiteral("id"), QLatin1String(CopyAction)}, {QStringLiteral("title"), QStringLiteral("Copy")}, {QStringLiteral("effects"), QJsonArray{QStringLiteral("clipboard")}}});
    // Takes the item off the shelf only; a file it points to stays where it is.
    actions.append(QJsonObject{{QStringLiteral("id"), QLatin1String(RemoveAction)}, {QStringLiteral("title"), QStringLiteral("Remove from Shelf")}, {QStringLiteral("effects"), QJsonArray{QStringLiteral("persists")}}});
    if (!available) {
        QJsonObject copy = actions.at(0).toObject();
        copy.insert(QStringLiteral("default"), true);
        actions.replace(0, copy);
    }
    row.insert(QStringLiteral("actions"), actions);
    return row;
}

QJsonArray query(const QJsonArray &items, const QString &text, int limit)
{
    QJsonArray result;
    if (Rank::normalize(text).isEmpty()) return result;
    limit = qBound(1, limit, MaxLimit);
    QList<Rank::Candidate> candidates;
    candidates.reserve(items.size());
    for (const auto &v : items) candidates.append(candidate(v.toObject()));
    for (const int index : Rank::order(text, candidates)) {
        result.append(searchItem(items.at(index).toObject()));
        if (result.size() >= limit) break;
    }
    return result;
}

QList<int> filter(const QJsonArray &items, const QString &text)
{
    QList<int> kept;
    const QString needle = text.trimmed();
    if (needle.isEmpty()) {
        for (int i = 0; i < items.size(); ++i) kept.append(i);
        return kept;
    }
    const QString normalized = Rank::normalize(needle);
    QList<int> matching;
    QList<Rank::Candidate> candidates;
    for (int i = 0; i < items.size(); ++i) {
        const QJsonObject o = items.at(i).toObject();
        const bool contains = o.value(QStringLiteral("name")).toString().contains(needle, Qt::CaseInsensitive) ||
                              o.value(QStringLiteral("text")).toString().contains(needle, Qt::CaseInsensitive) ||
                              o.value(QStringLiteral("path")).toString().contains(needle, Qt::CaseInsensitive) ||
                              Rank::normalize(o.value(QStringLiteral("alias")).toString()) == normalized;
        if (!contains) continue;
        matching.append(i);
        candidates.append(candidate(o));
    }
    QList<bool> placed(matching.size(), false);
    for (const int at : Rank::order(needle, candidates)) {
        kept.append(matching.at(at));
        placed[at] = true;
    }
    for (int at = 0; at < matching.size(); ++at)
        if (!placed.at(at)) kept.append(matching.at(at));
    return kept;
}

} // namespace Shelf::Search
