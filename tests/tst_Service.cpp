#include "link/Service.h"
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QJsonDocument>
#include <QtTest>

using namespace Shelf;
using namespace ArcadeLink;
class ServiceTest : public QObject {
    Q_OBJECT
    template <class F>
    void worker(F f)
    {
        auto *thread = QThread::create(f);
        thread->start();
        QTRY_VERIFY_WITH_TIMEOUT(thread->isFinished(), 10000);
        delete thread;
    }
private slots:
    void contract()
    {
        auto m = manifest();
        QVERIFY(!m["launch"].toObject().contains("invoke"));
        QCOMPARE(m["launch"].toObject()["background"].toArray(), QJsonArray{"--background"});
        auto add = publicActions()[0].toObject();
        QCOMPARE(add["effects"].toArray(), QJsonArray{"persists"});
        QVERIFY(!add["interactive"].toBool());
        QVERIFY(manifest(false)["actions"].toArray().isEmpty());
        QCOMPARE(m["menu"].toArray(), trayMenu());
        QCOMPARE(m["docs"].toObject()["version"].toString(), Version);
        QVERIFY(QDir::isAbsolutePath(m["logs"].toString()));
        QVERIFY((QStringList{"dev", "manual", "appimage", "macos-bundle", "windows-installer"}.contains(m["install"].toString())));
        QCOMPARE(manifest(true, "ctrl + alt + s")["shortcuts"].toArray().first().toObject()["accelerator"].toString(), QString("Ctrl+Alt+S"));
        // SPEC 8.5: a cleared shortcut is still listed, with an empty accelerator.
        const QJsonArray cleared = manifest(true, "")["shortcuts"].toArray();
        QCOMPARE(cleared.size(), 1);
        QCOMPARE(cleared.first().toObject()["id"].toString(), QString("show-shelf"));
        QVERIFY(cleared.first().toObject()["accelerator"].toString().isEmpty());
    }
    // Box's Flows start on item.added: the files just added, else a link or text.
    void addedEventCarriesFilesThenLinkOrText()
    {
        QTemporaryDir d;
        QVERIFY(d.isValid());
        Store store(d.path() + "/store");
        QString error;
        QVERIFY2(store.open(&error), qPrintable(error));
        QFile f(d.path() + "/a.txt");
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("hello");
        f.close();
        const auto files = store.add(QJsonArray{ArcadeLink::fileContent(f.fileName()), ArcadeLink::textContent("text/plain", "note")});
        QVERIFY2(!files.error.isError(), qPrintable(files.error.message));
        const auto event = Service::addedEvent(store, files.addedIds);
        QCOMPARE(event["files"].toArray(), QJsonArray{f.fileName()});
        QCOMPARE(event["text"].toString(), QString("note"));
        const auto link = store.add(QJsonArray{ArcadeLink::textContent("text/url", "https://example.com/")});
        QCOMPARE(Service::addedEvent(store, link.addedIds), (QJsonObject{{"url", "https://example.com/"}}));
        QVERIFY(Service::addedEvent(store, {}).isEmpty());
        QCOMPARE(manifest()["events"].toArray().first().toObject()["id"].toString(), QString("item.added"));
    }
    // Link 1.4: Shelf is a live search provider while connections are on, and shelf.add is the suite's keep job.
    void searchProviderOverTheWire()
    {
        QCOMPARE(manifest()["search"].toObject()["mode"].toString(), QString("live"));
        QVERIFY(!manifest(false).contains("search"));
        QCOMPARE(publicActions()[0].toObject()["job"].toString(), QString("item.keep"));
        QVERIFY(manifest()["events"].toArray().contains(QJsonObject{{"id", "shortcut.used"}, {"title", "Arcade Shelf shortcut pressed"}}));
        QTemporaryDir root;
        QVERIFY(root.isValid());
        qputenv("ARCADE_HOME", (root.path() + "/link").toUtf8());
        qputenv("ARCADE_DEV_BUILD", "1");
        Service service(root.path() + "/shelf");
        service.start();
        service.add(QJsonArray{ArcadeLink::textContent("text/plain", "Quarterly numbers\nall of them"),
                               ArcadeLink::textContent("text/url", "https://example.com/report")});
        QSignalSpy runs(&service, &Service::searchRunRequested);
        QJsonArray found, none;
        QJsonObject status;
        Error queryError, runError, missingError, actionError;
        worker([&] {
            auto client = Client::connect(Locations::discover(), AppId, "arcade.find", "1", 1000, &queryError);
            if (!client) return;
            found = client->searchQuery("quarterly", "arcade.find", 8, 2000, &queryError);
            none = client->searchQuery("", "arcade.find", 8, 2000, &queryError);
            if (!found.isEmpty()) {
                client->searchRun(found.first().toObject()["id"].toString(), "copy", "arcade.find", &runError);
                client->searchRun(found.first().toObject()["id"].toString(), "explode", "arcade.find", &actionError);
            }
            client->searchRun(QString("no-such-item"), "open", "arcade.find", &missingError);
            status = client->call("app.status", {}, &queryError).toObject();
        });
        QVERIFY2(!queryError.isError(), qPrintable(queryError.message));
        QCOMPARE(found.size(), 1);
        QCOMPARE(found.first().toObject()["title"].toString(), QString("Quarterly numbers"));
        QCOMPARE(found.first().toObject()["kind"].toString(), QString("shelf-item"));
        QVERIFY(none.isEmpty());
        QVERIFY2(!runError.isError(), qPrintable(runError.message));
        QTRY_COMPARE(runs.size(), 1);
        QCOMPARE(runs.first().at(1).toString(), QString("copy"));
        QVERIFY(missingError.isNotFound());
        QVERIFY(actionError.isNotFound());
        QVERIFY(status["status"].toObject().contains("firstFrameMs"));
        service.stop();
    }
    void hubMethodsAndPortableHandoff()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        qputenv("ARCADE_HOME", (root.path() + "/link").toUtf8());
        qputenv("ARCADE_DEV_BUILD", "1");
        Service service(root.path() + "/shelf");
        service.start();
        QSignalSpy opened(&service, &Service::showRequested);
        QSignalSpy created(&service, &Service::newCollectionRequested);
        connect(&service, &Service::shortcutRequested, &service, [&service](QString) {
            service.completeShortcutBinding({{"applied", false}, {"via", "manual"}, {"hint", "Isolated test."}});
        });
        service.setTrayState("hosted");
        QJsonObject description, status, rebound, imported;
        QJsonArray menu, exported;
        Error error;
        worker([&] {
            auto client = Client::connect(Locations::discover(), AppId, "arcade.tools", "1", 1000, &error);
            if (!client) return;
            description = client->describe(&error);
            if (error.isError()) return;
            status = client->call("app.status", {}, &error).toObject();
            if (error.isError()) return;
            client->settings(&error);
            if (error.isError()) return;
            menu = client->menu(&error);
            if (error.isError()) return;
            client->menuInvoke("new-shelf", &error);
            if (error.isError()) return;
            rebound = client->shortcutsSet("show-shelf", "control+alt+t", &error);
        });
        QVERIFY2(!error.isError(), qPrintable(error.message));
        for (const auto &name : {"app.settings", "app.restart", "app.menu", "app.menu.invoke", "app.shortcuts.set", "app.settings.export", "app.settings.import"})
            QVERIFY(description["methods"].toArray().contains(QString::fromLatin1(name)));
        QCOMPARE(status["status"].toObject()["tray"].toString(), QString("hosted"));
        QCOMPARE(menu, trayMenu());
        QCOMPARE(opened.size(), 1);
        QVERIFY(opened.first()[1].toBool());
        QCOMPARE(created.size(), 1);
        QCOMPARE(rebound["via"].toString(), QString("manual"));
        Store view(root.path() + "/shelf");
        QVERIFY(view.open());
        QCOMPARE(view.settings()["shortcut"].toString(), QString("Ctrl+Alt+T"));
        QFile published(Locations::discover().manifestPath(AppId));
        QVERIFY(published.open(QIODevice::ReadOnly));
        const auto currentManifest = QJsonDocument::fromJson(published.readAll()).object();
        QCOMPARE(currentManifest["install"].toString(), QString("dev"));
        QCOMPARE(currentManifest["menu"].toArray(), trayMenu());
        QCOMPARE(currentManifest["shortcuts"].toArray().first().toObject()["accelerator"].toString(), QString("Ctrl+Alt+T"));
        QFile original(root.path() + "/original.txt");
        QVERIFY(original.open(QIODevice::WriteOnly));
        original.write("keep");
        original.close();
        service.add({fileContent(original.fileName()), textContent("text/plain", "owned content is opt-in")});
        service.saveSettings({{"theme", "dark"}});
        worker([&] { auto client = Client::connect(Locations::discover(), AppId, "arcade.tools", "1", 1000, &error); if (client) exported = client->settingsExport(&error); });
        QVERIFY2(!error.isError(), qPrintable(error.message));
        QCOMPARE(exported.size(), 1);
        const auto output = exported.first().toObject();
        QCOMPARE(output["type"].toString(), QString("file/any"));
        QVERIFY(output["path"].toString().startsWith(Locations::discover().handoff + "/"));
        QVERIFY(QFileInfo::exists(output["path"].toString()));
        service.saveSettings({{"theme", "light"}});
        service.add({textContent("text/plain", "replace me")});
        worker([&] { auto client = Client::connect(Locations::discover(), AppId, "arcade.tools", "1", 1000, &error); if (client) imported = client->settingsImport(exported, &error); });
        QVERIFY2(!error.isError(), qPrintable(error.message));
        QVERIFY(imported["imported"].toBool());
        QVERIFY(!imported["restartRequired"].toBool());
        QCOMPARE(view.settings()["theme"].toString(), QString("dark"));
        QCOMPARE(view.items("quick").size(), 1);
        QVERIFY(original.exists());
        QVERIFY(!QDir(root.path() + "/shelf/backups").entryList({"*.sqlite3"}, QDir::Files).isEmpty());
        worker([&] {
            auto client = Client::connect(Locations::discover(), AppId, "arcade.tools", "1", 1000, &error);
            if (client) client->settingsImport({QJsonObject{{"type", "file/any"}, {"path", original.fileName()}}}, &error);
        });
        QCOMPARE(error.code, QString("denied"));
        worker([&] { auto client = Client::connect(Locations::discover(), AppId, "arcade.tools", "1", 1000, &error); if (client) client->menuInvoke("unknown", &error); });
        QCOMPARE(error.code, QString("denied"));
        worker([&] { auto client = Client::connect(Locations::discover(), AppId, "arcade.tools", "1", 1000, &error); if (client) client->shortcutsSet("unknown", "Ctrl+Alt+T", &error); });
        QCOMPARE(error.code, QString("denied"));
        service.retain({"active"});
        worker([&] { auto client = Client::connect(Locations::discover(), AppId, "arcade.tools", "1", 1000, &error); if (client) client->restart({}, &error); });
        QCOMPARE(error.code, QString("busy"));
        service.release();
        service.setTrayState("own");
        worker([&] { auto client = Client::connect(Locations::discover(), AppId, "arcade.tools", "1", 1000, &error); if (client) status = client->call("app.status", {}, &error).toObject(); });
        QVERIFY(!error.isError());
        QCOMPARE(status["status"].toObject()["tray"].toString(), QString("own"));
        service.stop();
        qunsetenv("ARCADE_HOME");
        qunsetenv("ARCADE_DEV_BUILD");
    }
    void removalCanBeUndoneOnlyInItsOwnCollection()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        qputenv("ARCADE_HOME", (root.path() + "/link").toUtf8());
        qputenv("ARCADE_DEV_BUILD", "1");
        Service service(root.path() + "/shelf");
        service.start();
        QSignalSpy snapshots(&service, &Service::snapshot);
        const auto last = [&] { return snapshots.last(); };
        const auto ids = [&] {
            QStringList out;
            for (const auto &v : last().at(1).toJsonArray()) out << v.toObject()["id"].toString();
            return out;
        };
        const auto text = [](const QString &t) { return QJsonObject{{"type", "text/plain"}, {"text", t}}; };
        service.add({text("one"), text("two")}, {});
        QTRY_VERIFY(!snapshots.isEmpty());
        QStringList before = ids();
        QCOMPARE(before.size(), 2);
        // Removing hides the items and offers undo.
        service.remove({before.first()});
        QCOMPARE(ids().size(), 1);
        QVERIFY(last().at(4).toBool());
        // Another collection has nothing to undo, and Undo there does nothing.
        service.createShelf("Work", false);
        QVERIFY(!last().at(4).toBool());
        service.undo();
        QCOMPARE(ids().size(), 0);
        service.switchShelf("quick");
        QCOMPARE(ids().size(), 1);
        QVERIFY(last().at(4).toBool());
        // Undo brings the item back at its place.
        service.undo();
        QCOMPARE(ids(), before);
        QVERIFY(!last().at(4).toBool());
        // A second removal commits the first for good.
        service.remove({before.first()});
        service.remove({before.last()});
        QCOMPARE(ids().size(), 0);
        service.undo();
        QCOMPARE(ids(), QStringList{before.last()});
        Store view(root.path() + "/shelf");
        QVERIFY(view.open());
        QCOMPARE(view.items("quick").size(), 1);
    }
    // Until its undo ends a removed item is still in the store; nothing else may show it.
    void aRemovedItemIsGoneEverywhereWhileItCanBeUndone()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        qputenv("ARCADE_HOME", (root.path() + "/link").toUtf8());
        qputenv("ARCADE_DEV_BUILD", "1");
        Service service(root.path() + "/shelf");
        service.start();
        QSignalSpy snapshots(&service, &Service::snapshot);
        service.add({textContent("text/plain", "harbour one"), textContent("text/plain", "harbour two")});
        QTRY_VERIFY(!snapshots.isEmpty());
        const auto id = [&](int i) { return snapshots.last().at(1).toJsonArray().at(i).toObject()["id"].toString(); };
        const auto count = [&] { return snapshots.last().at(0).toJsonArray().first().toObject()["count"].toInt(); };
        const auto found = [&] { return service.searchQuery({{"query", "harbour"}})["items"].toArray().size(); };
        QCOMPARE(count(), 2);
        QCOMPARE(found(), 2);
        const QString first = id(0), second = id(1);
        service.remove({first});
        QCOMPARE(count(), 1);
        QCOMPARE(found(), 1);
        service.undo();
        QCOMPARE(count(), 2);
        QCOMPARE(found(), 2);
        // An action still holds the item: it stays hidden while the action runs, and is gone after it.
        service.retain({first});
        service.remove({first});
        service.add({textContent("text/plain", "another")});
        QCOMPARE(count(), 2);
        QCOMPARE(id(0), second);
        QCOMPARE(found(), 1);
        service.reorder("quick", {id(1), second});
        QCOMPARE(id(1), second);
        service.release();
        QCOMPARE(count(), 2);
        service.stop();
        qunsetenv("ARCADE_HOME");
        qunsetenv("ARCADE_DEV_BUILD");
    }
    void quittingRightAfterARemovalKeepsIt()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        qputenv("ARCADE_HOME", (root.path() + "/link").toUtf8());
        qputenv("ARCADE_DEV_BUILD", "1");
        Service service(root.path() + "/shelf");
        service.start();
        QSignalSpy snapshots(&service, &Service::snapshot);
        service.add({textContent("text/plain", "removed"), textContent("text/plain", "kept")});
        QTRY_VERIFY(!snapshots.isEmpty());
        service.remove({snapshots.last().at(1).toJsonArray().first().toObject()["id"].toString()});
        service.stop();
        Store view(root.path() + "/shelf");
        QVERIFY(view.open());
        QCOMPARE(view.items("quick").size(), 1);
        QCOMPARE(view.items("quick").first().toObject()["text"].toString(), QString("kept"));
        qunsetenv("ARCADE_HOME");
        qunsetenv("ARCADE_DEV_BUILD");
    }
    void restoreMayTurnOffLinkAfterReply()
    {
        QTemporaryDir root;
        qputenv("ARCADE_HOME", (root.path() + "/link").toUtf8());
        const QString handoff = Locations::discover().handoff;
        QVERIFY(ensurePrivateDir(handoff));
        Store source(root.path() + "/source");
        QVERIFY(source.open());
        QVERIFY(source.saveSettings({{"linkEnabled", false}}));
        const QString backup = handoff + "/disabled.arcade-shelf";
        QString message;
        QVERIFY2(source.exportPortable(backup, false, nullptr, nullptr, &message), qPrintable(message));
        Service service(root.path() + "/shelf");
        service.start();
        Error error;
        QJsonObject result;
        worker([&] { auto client = Client::connect(Locations::discover(), AppId, "arcade.tools", "1", 1000, &error); if (client) result = client->settingsImport({QJsonObject{{"type", "file/any"}, {"path", backup}}}, &error); });
        QVERIFY2(!error.isError(), qPrintable(error.message));
        QVERIFY(result["imported"].toBool());
        QTRY_VERIFY(!QFile::exists(Locations::discover().endpointPath(AppId)));
        QVERIFY(QFile::exists(Locations::under(root.path() + "/shelf/instance").endpointPath(AppId)));
        service.stop();
        qunsetenv("ARCADE_HOME");
    }
    void realEndpointPersistenceAndPartialSuccess()
    {
        QTemporaryDir root;
        qputenv("ARCADE_HOME", (root.path() + "/link").toUtf8());
        Service service(root.path() + "/shelf");
        service.start();
        QSignalSpy feedback(&service, &Service::feedback);
        QFile file(root.path() + "/a.txt");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("original");
        file.close();
        QDir().mkdir(root.path() + "/folder");
        QJsonObject result;
        Error error;
        worker([&] {
            auto c = Client::connect(Locations::discover(), AppId, "arcade.find", "0.1", 1000, &error);
            if (!c) return;
            c->invoke({{"action", "shelf.add"}, {"version", 1}, {"inputs", QJsonArray{QJsonObject{{"type", "file/any[]"}, {"paths", QJsonArray{file.fileName(), root.path() + "/missing"}}}, QJsonObject{{"type", "folder/reference"}, {"path", root.path() + "/folder"}}}}, {"options", QJsonObject{}}}, &result, &error);
        });
        QVERIFY2(!error.isError(), qPrintable(error.message));
        QCOMPARE(result["data"].toObject()["added"].toArray().size(), 2);
        QCOMPARE(result["data"].toObject()["skipped"].toArray().size(), 1);
        QVERIFY(!feedback.isEmpty());
        QVERIFY(feedback.last()[1].toBool());
        service.stop();
        Store recovered(root.path() + "/shelf");
        QVERIFY(recovered.open());
        QCOMPARE(recovered.items("quick").size(), 2);
        QVERIFY(file.exists());
        qunsetenv("ARCADE_HOME");
    }
    void explicitPickerAndCancellation()
    {
        QTemporaryDir root;
        qputenv("ARCADE_HOME", (root.path() + "/link").toUtf8());
        Service service(root.path() + "/shelf");
        service.start();
        service.add({textContent("text/plain", "private one"), textContent("text/plain", "private two")});
        Store view(root.path() + "/shelf");
        QVERIFY(view.open());
        const QString id = view.items("quick")[0].toObject()["id"].toString();
        connect(&service, &Service::pickRequested, &service, [&](bool multiple, QStringList) { QVERIFY(multiple); service.completePick({id}); });
        QJsonObject result;
        Error error;
        worker([&] { auto c = Client::connect(Locations::discover(),AppId,"arcade.test","1",1000,&error); if(c) c->invoke({{"action","shelf.pick"},{"inputs",QJsonArray{}},{"options",QJsonObject{{"multiple",true},{"types",QJsonArray{"text/plain"}}}}},&result,&error); });
        QVERIFY2(!error.isError(), qPrintable(error.message));
        QCOMPARE(result["outputs"].toArray().size(), 1);
        QCOMPARE(result["outputs"].toArray()[0].toObject()["text"].toString(), "private one");
        disconnect(&service, &Service::pickRequested, &service, nullptr);
        connect(&service, &Service::pickRequested, &service, [&](bool, QStringList) { service.cancelPick(); });
        worker([&] { auto c = Client::connect(Locations::discover(),AppId,"arcade.test","1",1000,&error); if(c) c->invoke({{"action","shelf.pick"},{"inputs",QJsonArray{}},{"options",QJsonObject{}}},&result,&error); });
        QCOMPARE(error.code, "denied");
        QCOMPARE(error.reason, "user_cancelled");
        service.stop();
        qunsetenv("ARCADE_HOME");
    }
    void disabledKeepsPrivateLifecycle()
    {
        QTemporaryDir root;
        qputenv("ARCADE_HOME", (root.path() + "/link").toUtf8());
        Service service(root.path() + "/shelf");
        service.start();
        service.saveSettings({{"linkEnabled", false}});
        QVERIFY(!QFile::exists(Locations::discover().endpointPath(AppId)));
        QFile manifestFile(Locations::discover().manifestPath(AppId));
        QVERIFY(manifestFile.open(QIODevice::ReadOnly));
        auto m = QJsonDocument::fromJson(manifestFile.readAll()).object();
        QVERIFY(m["actions"].toArray().isEmpty());
        QSignalSpy activation(&service, &Service::showRequested);
        Error error;
        worker([&] { auto c = Client::connect(Locations::under(root.path()+"/shelf/instance"),AppId,AppId,"1",1000,&error); if(c) c->call("app.activate",{},&error); });
        QVERIFY(!error.isError());
        QCOMPARE(activation.size(), 1);
        service.stop();
        qunsetenv("ARCADE_HOME");
    }
};
QTEST_GUILESS_MAIN(ServiceTest)
#include "tst_Service.moc"
