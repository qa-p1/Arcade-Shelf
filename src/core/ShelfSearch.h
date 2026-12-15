#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>

// Shelf as a search provider (Link 1.4, SPEC §4.5, "one front door"): Find can list Shelf's items beside its files.
// Pure functions over Store rows, so they are tested without a window or a socket. Shelf stays the owner of every
// row: search.run looks the item up again in the store and never trusts the caller's copy.
namespace Shelf::Search {

inline constexpr int DefaultLimit = 8;
inline constexpr int MaxLimit = 20;
// A snippet's title in a peer's list is one short line, never the whole text.
inline constexpr int TitleChars = 80;

// The manifest's `search` field: live, titled "Shelf", rows of kind shelf-item.
QJsonObject providerManifest();

// What a tile and a search row call an item (ui/Tiles.js title()): a snippet's first line, a link's page title or
// its site, a file's name.
QString itemTitle(const QJsonObject &item);
// What kind of thing it is, and the collection it is on ("PNG · Quick Shelf").
QString itemSubtitle(const QJsonObject &item);

// One SearchItem for a Store row (with its "alias", "frecency" and "shelfName" if any).
QJsonObject searchItem(const QJsonObject &item);

// Rows matching `query`, best first (the shared ranking: alias, title, word, keyword, then frecency), at most `limit`
// (clamped to 1..20). An empty query matches nothing: Shelf never lists its items to a caller that typed nothing.
QJsonArray query(const QJsonArray &items, const QString &query, int limit = DefaultLimit);

// The panel's own filter: indices into `items` of the rows the filter keeps, best first. A row matches when the
// filter is in its name, text or path or equals its alias; matches the ranking places come first in its order, the
// rest keep their shelf order after them. An empty filter keeps every row in shelf order.
QList<int> filter(const QJsonArray &items, const QString &filter);

// search.run's action ids.
inline constexpr char OpenAction[] = "open";
inline constexpr char CopyAction[] = "copy";
inline constexpr char RemoveAction[] = "remove";
bool knownAction(const QString &action);

} // namespace Shelf::Search
