#pragma once
#include <QSet>
#include <QString>

#include "ArcadeLink.h"
#include "core/Rank.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QStringList>

namespace Shelf {

// A file type Shelf keeps: every file kind Arcade Link names (Link SPEC §5.1, with the 1.1 refinements such as
// file/svg and file/markdown) and file/any.
inline bool isFileType(const QString &type)
{
    static const QSet<QString> kinds{QStringLiteral("image"), QStringLiteral("svg"), QStringLiteral("video"), QStringLiteral("audio"),
                                     QStringLiteral("pdf"), QStringLiteral("document"), QStringLiteral("ebook"), QStringLiteral("spreadsheet"),
                                     QStringLiteral("csv"), QStringLiteral("presentation"), QStringLiteral("archive"), QStringLiteral("text"),
                                     QStringLiteral("markdown"), QStringLiteral("code"), QStringLiteral("json"), QStringLiteral("html"),
                                     QStringLiteral("subtitle"), QStringLiteral("font"), QStringLiteral("model"), QStringLiteral("any")};
    return type.startsWith(QStringLiteral("file/")) && kinds.contains(type.mid(5));
}

struct AddResult {
    QJsonObject result;
    ArcadeLink::Error error;
    QStringList addedIds;
};

// Thread-confined. Construct, use, and destroy a Store on the same worker.
class Store {
public:
    explicit Store(QString root);
    ~Store();
    Store(const Store &) = delete;
    Store &operator=(const Store &) = delete;

    bool open(QString *error = nullptr);
    QString root() const { return m_root; }
    QJsonArray shelves();
    QJsonArray items(QString shelfId);
    QJsonObject item(const QString &id);
    QString activeShelf();
    bool setActiveShelf(QString id);
    AddResult add(QJsonArray inputs, QJsonObject options = {});
    bool remove(QStringList ids);
    bool reorder(QString shelfId, QStringList ids);
    QString createShelf(QString name, bool temporary = false);
    bool renameShelf(QString id, QString name);
    bool deleteShelf(QString id);
    bool pinShelf(QString id, bool pin);
    bool reorderShelves(QStringList ids);
    QJsonObject settings();
    // What a text is called in the list: the name it came with, or its first line that isn't blank.
    static QString textName(const QString &given, const QString &text);
    bool saveSettings(QJsonObject settings);
    qint64 portableOwnedBytes();
    bool exportPortable(const QString &path, bool includeOwned, qint64 *includedBytes = nullptr,
                        int *omittedItems = nullptr, QString *error = nullptr);
    bool importPortable(const QString &path, int *importedItems = nullptr, QString *error = nullptr);
    QJsonArray exportItems(QStringList ids, QStringList types = {}, bool multiple = true,
                           ArcadeLink::Error *error = nullptr);
    bool cleanup();
    // The shortcut a new install starts with: Option+Command+S on macOS (Link 1.4 family), else Ctrl+Alt+S. An install
    // from before keeps whatever it had (no saved shortcut there still means Ctrl+Alt+S).
    static QString defaultShortcut();
    static inline const QString PreviousDefaultShortcut = QStringLiteral("Ctrl+Alt+S");
    qint64 ownedBytes();

    // What Shelf learns from use (Link 1.4 ranking), kept on this machine only: never exported, synced or shared.
    // An alias is the user's own word for an item ({itemId: alias}); typing it finds that item first.
    QJsonObject aliases();
    // Sets (or, empty, clears) an item's alias. False for an unknown item or an alias that isn't one short line.
    // An alias moves: giving it to a second item takes it from the first.
    bool setAlias(const QString &id, const QString &alias);
    Rank::Frecency frecency();
    // One more use of an item now (opened, copied, dragged out or picked from a search). False for an unknown item.
    bool recordUse(const QString &id, qint64 nowSecs);
    // Forgets every alias and use (Settings > Privacy).
    bool clearLearned();
    // Every item of every collection with its collection's name, for searches across collections.
    QJsonArray allItems();

private:
    QString m_root;
    QString m_connection;
    QSqlDatabase m_db;
    QHash<QString, QString> m_handoffs;
    qint64 m_handoffBytes = 0;
    QString m_canonicalRoot;
    QString m_canonicalObjects;
    quint64 m_rootDevice = 0, m_rootInode = 0;
    quint64 m_objectsDevice = 0, m_objectsInode = 0;
    bool m_boundariesRecorded = false;
    bool exec(const QString &sql);
    void pruneLearned();
    bool hasShelf(const QString &id);
    bool removeOwnedPath(const QString &path);
    bool privateOwnedDirectory(const QString &path);
    bool ownedStorageSafe() const;
    bool ownedObjectSafe(const QString &path) const;
    QString textHandoff(const QString &id, const QByteArray &bytes, ArcadeLink::Error *error);
    QString fileHandoff(const QString &id, const QString &path, qint64 size, ArcadeLink::Error *error);
    QString writeHandoff(const QString &key, const QString &name, const QByteArray &bytes,
                         const QString &source, qint64 size, ArcadeLink::Error *error);
};

} // namespace Shelf
