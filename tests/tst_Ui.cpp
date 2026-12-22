#include "Controller.h"
#include "ThumbnailProvider.h"
#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QImage>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMimeData>
#include <QPointer>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QScreen>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTest>
#include <QThread>
#include <QWheelEvent>
#include <functional>
#include <memory>
#include <QtQml/QQmlExtensionPlugin>

Q_IMPORT_QML_PLUGIN(ArcadePlugin)

using namespace Shelf;

class UiTest : public QObject {
    Q_OBJECT
private:
    QTemporaryDir m_suite;
    std::unique_ptr<QTemporaryDir> m_profile;
    std::unique_ptr<Controller> m_controller;
    std::unique_ptr<QQmlApplicationEngine> m_engine;
    QQuickWindow *m_window = nullptr;
    QByteArray m_oldHome, m_oldShelfHome;

    QString writeFile(QString name, QByteArray contents = "original content")
    {
        const QString path = m_profile->path() + "/" + name;
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly)) return {};
        if (f.write(contents) != contents.size()) return {};
        return path;
    }
    QPoint point(QQuickItem *item, QPointF offset)
    {
        return item->mapToScene(offset).toPoint();
    }
    QQuickItem *find(QString name)
    {
        if (auto *item = m_window->findChild<QQuickItem *>(name)) return item;
        // Repeater/GridView delegates and popup overlays have visual parents
        // that differ from their QObject owner. Search the actual scene too.
        std::function<QQuickItem *(QQuickItem *)> visit = [&](QQuickItem *parent) -> QQuickItem * {
            if (parent->objectName() == name) return parent;
            for (auto *child : parent->childItems())
                if (auto *item = visit(child)) return item;
            return nullptr;
        };
        return visit(m_window->contentItem());
    }
    void settle()
    {
        QVERIFY(QTest::qWaitForWindowExposed(m_window));
        QSignalSpy frames(m_window, &QQuickWindow::frameSwapped);
        // update(), not requestUpdate(): Qt's software render loop presents
        // (and emits frameSwapped) only for a frame something asked for. A
        // bare requestUpdate on an idle scene renders without presenting, so
        // the wait depended on some other change landing within 2 s (macOS
        // CI found the panel idle once collapsed tiles stopped churning).
        // Asked again on every poll: one request can be coalesced away while the window is still settling
        // its size (the collapsed capsule on macOS).
        QTRY_VERIFY_WITH_TIMEOUT((m_window->update(), !frames.isEmpty()), 2000);
    }
    void clickItem(int index, Qt::KeyboardModifiers modifiers = {})
    {
        settle();
        auto *grid = find("shelfGrid");
        QVERIFY(grid);
        const int columns = qMax(2, int(grid->width() / grid->property("cellWidth").toReal()));
        QTest::mouseClick(m_window, Qt::LeftButton, modifiers,
                          point(grid, QPointF((index % columns) * grid->property("cellWidth").toReal() + 40, (index / columns) * 152 + 40)));
    }
    // Visible item showing exactly this text, including popup menus, which
    // live in the window's overlay rather than under contentItem.
    QQuickItem *findText(QString text)
    {
        std::function<QQuickItem *(QQuickItem *)> visit = [&](QQuickItem *parent) -> QQuickItem * {
            if (parent->isVisible() && parent->property("text").toString() == text && parent->width() > 0) return parent;
            for (auto *child : parent->childItems())
                if (auto *item = visit(child)) return item;
            return nullptr;
        };
        auto *root = m_window->contentItem();
        while (root->parentItem()) root = root->parentItem();
        return visit(root);
    }
    // Settings is its own top-level window while it is open.
    QQuickWindow *settingsWindow()
    {
        for (auto *window : QGuiApplication::topLevelWindows())
            if (window->objectName() == "settingsWindow" && window->isVisible()) return qobject_cast<QQuickWindow *>(window);
        return nullptr;
    }
    QQuickItem *findIn(QQuickWindow *window, QString name, QString text = {})
    {
        std::function<QQuickItem *(QQuickItem *)> visit = [&](QQuickItem *parent) -> QQuickItem * {
            const bool match = name.isEmpty() ? parent->isVisible() && parent->property("text").toString() == text && parent->width() > 0
                                              : parent->objectName() == name;
            if (match) return parent;
            for (auto *child : parent->childItems())
                if (auto *item = visit(child)) return item;
            return nullptr;
        };
        auto *root = window->contentItem();
        while (root->parentItem()) root = root->parentItem();
        return visit(root);
    }
    void clickIn(QQuickWindow *window, QQuickItem *item, QPointF at = {-1, -1})
    {
        if (at.x() < 0) at = QPointF(item->width() / 2, item->height() / 2);
        QTest::mouseClick(window, Qt::LeftButton, {}, item->mapToScene(at).toPoint());
    }
    void clickText(QString text)
    {
        QQuickItem *item = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((item = findText(text)) && item->isEnabled(), 3000);
        // Let the menu's open transition finish before clicking.
        QTest::qWait(200);
        QTest::mouseClick(m_window, Qt::LeftButton, {}, point(item, QPointF(item->width() / 2, item->height() / 2)));
    }
    void captureWindow(QQuickWindow *window, QString name)
    {
        const QString dir = qEnvironmentVariable("ARCADE_SHELF_CAPTURE_DIR");
        if (dir.isEmpty()) return;
        QVERIFY(QDir().mkpath(dir));
        QTest::qWait(300);
        const QImage image = window->grabWindow();
        QVERIFY2(!image.isNull(), "The window did not produce a rendered image");
        QVERIFY(image.save(dir + "/" + name + ".png"));
    }
    void capture(QString name)
    {
        const QString dir = qEnvironmentVariable("ARCADE_SHELF_CAPTURE_DIR");
        if (dir.isEmpty()) return;
        QVERIFY(QDir().mkpath(dir));
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->property("pulsing").toBool(), 1500);
        QTest::mouseMove(m_window, QPoint(m_window->width() / 2, 20));
        QTest::qWait(250);
        const QImage image = m_window->grabWindow();
        QVERIFY2(!image.isNull(), "The window did not produce a rendered image");
        QVERIFY(image.save(dir + "/" + name + ".png"));
    }

private:
    // Starts the controller and the window on the current profile.
    void launch()
    {
        m_controller = std::make_unique<Controller>(m_profile->path() + "/shelf", false);
        m_engine = std::make_unique<QQmlApplicationEngine>();
        m_engine->setInitialProperties({{QStringLiteral("shelf"), QVariant::fromValue(m_controller.get())}});
        m_engine->addImageProvider("thumb", new ThumbnailProvider);
        m_engine->loadFromModule("ShelfUITest", "Main");
        QVERIFY(!m_engine->rootObjects().isEmpty());
        m_window = qobject_cast<QQuickWindow *>(m_engine->rootObjects().first());
        QVERIFY(m_window);
        m_controller->attachWindow(m_window);
        m_controller->start();
        QTRY_COMPARE_WITH_TIMEOUT(m_controller->shelves().size(), 1, 5000);
        QTRY_COMPARE(m_controller->activeShelf(), QString("quick"));
        QTRY_VERIFY(m_window->isVisible());
        settle();
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_suite.isValid());
        m_oldHome = qgetenv("ARCADE_HOME");
        m_oldShelfHome = qgetenv("ARCADE_SHELF_HOME");
        QQuickStyle::setStyle("Basic");
        qputenv("ARCADE_HOME", (m_suite.path() + "/arcade").toUtf8());
    }
    void init()
    {
        m_profile = std::make_unique<QTemporaryDir>();
        QVERIFY(m_profile->isValid());
        qputenv("ARCADE_SHELF_HOME", (m_profile->path() + "/shelf").toUtf8());
        {
            Store seed(m_profile->path() + "/shelf");
            QVERIFY(seed.open());
            auto settings = seed.settings();
            settings["shortcut"] = ""; // No binding unless a case explicitly tests shortcut settings.
            settings["theme"] = "dark";
            QVERIFY(seed.saveSettings(settings));
        }
        launch();
    }
    void cleanup()
    {
        if (m_controller) m_controller->attachWindow(nullptr);
        m_engine.reset();
        m_controller.reset();
        m_window = nullptr;
        m_profile.reset();
    }
    void cleanupTestCase()
    {
        if (m_oldHome.isEmpty()) qunsetenv("ARCADE_HOME");
        else qputenv("ARCADE_HOME", m_oldHome);
        if (m_oldShelfHome.isEmpty()) qunsetenv("ARCADE_SHELF_HOME");
        else qputenv("ARCADE_SHELF_HOME", m_oldShelfHome);
    }
    void capsulePointerAndExpandedKeyboard()
    {
        QCOMPARE(m_controller->expanded(), false);
        QTRY_VERIFY(m_window->width() < 300);
        auto *capsule = find("capsule");
        QVERIFY(capsule);
        QTest::mouseClick(m_window, Qt::LeftButton, {}, point(capsule, QPointF(85, 30)));
        QTRY_VERIFY(m_controller->expanded());
        QTRY_VERIFY(m_window->width() >= 440);
        QTest::keyClick(m_window, Qt::Key_Escape);
        QTRY_VERIFY(!m_controller->expanded());
        QTRY_VERIFY(m_window->width() < 300);
    }
    void withoutACompositorTheSurfaceFillsTheWindow()
    {
        settle();
        auto *surface = find("surface");
        QVERIFY(surface);
        QTRY_VERIFY(m_window->width() < 300);
        if (QGuiApplication::platformName() == "xcb" && !m_controller->composited()) {
            // Xvfb runs no compositing manager, like openbox or i3 alone: nothing is see-through there, and the
            // rounded capsule sat in a black box. The surface fills the window, square, with no shadow margin.
            QCOMPARE(surface->property("radius").toReal(), 0.0);
            QCOMPARE(surface->x(), 0.0);
            QCOMPARE(surface->width(), qreal(m_window->width()));
            QCOMPARE(surface->height(), qreal(m_window->height()));
        } else if (m_controller->compositorRadius() < 0) {
            // Composited: the rounded capsule with its shadow inside the window's margin, as before.
            QVERIFY(surface->property("radius").toReal() > 0);
            QVERIFY(surface->width() < m_window->width());
        }
    }
    void nativeMimeDropSelectionRemoveAndUndo()
    {
        const QString a = writeFile("brief.txt"), b = writeFile("notes.md");
        QVERIFY(!a.isEmpty());
        QVERIFY(!b.isEmpty());
        m_controller->show();
        QTRY_VERIFY(m_window->width() >= 440);
        settle();
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(a), QUrl::fromLocalFile(b)});
        QDragEnterEvent enter(QPoint(85, 180), Qt::CopyAction, &mime, Qt::LeftButton, {});
        QApplication::sendEvent(m_window, &enter);
        QVERIFY(enter.isAccepted());
        QDropEvent drop(QPointF(85, 180), Qt::CopyAction, &mime, Qt::LeftButton, {});
        QApplication::sendEvent(m_window, &drop);
        QVERIFY(drop.isAccepted());
        QTRY_COMPARE(m_controller->count(), 2);
        settle();
        const QString first = m_controller->items()[0].toMap()["id"].toString();
        const QString second = m_controller->items()[1].toMap()["id"].toString();
        QPointer<QObject> delegate = find("tile-" + first);
        QVERIFY(delegate);
        clickItem(0);
        QVERIFY(m_controller->selected(first));
        QCoreApplication::processEvents();
        QVERIFY2(delegate, "Selection destroyed the pressed tile delegate before a drag could start");
        clickItem(1, Qt::ControlModifier);
        QVERIFY(m_controller->selected(first));
        QVERIFY(m_controller->selected(second));
        QTest::keyClick(m_window, Qt::Key_Delete);
        QTRY_COMPARE(m_controller->count(), 0);
        QVERIFY(QFile::exists(a));
        QVERIFY(QFile::exists(b));
        m_controller->acceptDrop(QVariantList{QUrl::fromLocalFile(a), QUrl::fromLocalFile(b)}, "", "");
        QTRY_COMPARE(m_controller->count(), 2);
        QVERIFY(m_controller->undoAvailable());
        QTest::keyClick(m_window, Qt::Key_Z, Qt::ControlModifier);
        QTRY_COMPARE(m_controller->count(), 0);
        QVERIFY(QFile::exists(a));
        QVERIFY(QFile::exists(b));
    }
    // A text item has no app to open it: Open shows all of it, also when Arcade Find asks.
    void openingATextItemShowsAllOfIt()
    {
        QString text = "First line of the note\n";
        while (text.size() < 5000) text += "more of the note\n"; // longer than a tile's preview keeps
        m_controller->show();
        m_controller->acceptDrop({}, text, "");
        QTRY_COMPARE(m_controller->count(), 1);
        QVERIFY(m_controller->analysisResult().isEmpty());
        m_controller->openItem(m_controller->items()[0].toMap()["id"].toString());
        QTRY_VERIFY(!m_controller->analysisResult().isEmpty());
        QCOMPARE(m_controller->analysisResult()["title"].toString(), QString("First line of the note"));
        QCOMPARE(m_controller->analysisResult()["formatted"].toString(), text);
        QTRY_VERIFY(findText("Done"));
        capture("text-item");
        clickText("Done");
        QTRY_VERIFY(m_controller->analysisResult().isEmpty());
    }
    void anEditedPictureGetsANewThumbnail()
    {
        const QString path = m_profile->path() + "/picture.png";
        QImage image(32, 32, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(path));
        m_controller->show();
        m_controller->acceptDrop(QVariantList{QUrl::fromLocalFile(path)}, "", "");
        QTRY_COMPARE(m_controller->count(), 1);
        const auto source = [&] { return m_controller->items()[0].toMap()["thumbnail"].toString(); };
        const QString before = source();
        QVERIFY(before.startsWith("image://thumb/"));
        image.fill(Qt::blue);
        QVERIFY(image.save(path));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.setFileTime(QDateTime::currentDateTime().addSecs(60), QFileDevice::FileModificationTime));
        file.close();
        m_controller->collapse();
        m_controller->show(); // opening Shelf looks at its files again
        QTRY_VERIFY(source() != before);
    }
    // One "Got it" ends both cards, and the What's new card of a release stays gone in the releases after it.
    void introCardsGoForGoodOnceDismissed()
    {
        const auto open = [&]() -> QQuickWindow * {
            m_controller->showSettings();
            QQuickWindow *settings = nullptr;
            [&] { QTRY_VERIFY((settings = settingsWindow())); }();
            if (settings && !QTest::qWaitForWindowExposed(settings)) return nullptr;
            return settings;
        };
        const auto shown = [&](QQuickWindow *settings, const char *card) {
            auto *item = settings->findChild<QQuickItem *>(QString::fromLatin1(card));
            return item && item->isVisible();
        };
        QQuickWindow *settings = open();
        QVERIFY(settings);
        QVERIFY(shown(settings, "welcomeCard"));
        QVERIFY(!shown(settings, "whatsNewCard"));
        clickIn(settings, findIn(settings, "", "Got it"));
        QTRY_VERIFY(!shown(settings, "welcomeCard"));
        QVERIFY(!shown(settings, "whatsNewCard"));
    }
    void everyOtherArcadeAppIsListed()
    {
        QStringList ids;
        for (const auto &peer : m_controller->peers()) {
            ids << peer.toMap()["id"].toString();
            QVERIFY2(!peer.toMap()["about"].toString().isEmpty(), qPrintable(ids.last()));
        }
        for (const char *id : {"arcade.look", "arcade.lens", "arcade.box", "arcade.wheel", "arcade.clipboard", "arcade.find", "arcade.control", "arcade.tools"})
            QVERIFY2(ids.contains(id), id);
        QVERIFY(!ids.contains("arcade.shelf"));
    }
    void keyboardFilterAndPreferences()
    {
        m_controller->acceptDrop({}, "A private note", "");
        QTRY_COMPARE(m_controller->count(), 1);
        m_controller->show();
        QTRY_VERIFY(m_window->width() >= 440);
        clickItem(0);
        QTest::keyClick(m_window, Qt::Key_A, Qt::ControlModifier);
        QVERIFY(m_controller->selected(m_controller->items()[0].toMap()["id"].toString()));
        QTest::keyClick(m_window, Qt::Key_F, Qt::ControlModifier);
        QTRY_VERIFY(find("filterField")->hasActiveFocus());
        for (char key : QByteArray("no match")) QTest::keyClick(m_window, key);
        QTRY_COMPARE(m_controller->items().size(), 0);
        QTest::keyClick(m_window, Qt::Key_Escape);
        QTRY_COMPARE(m_controller->items().size(), 1);
        // Settings is its own window: opening and closing it leaves the panel as it was.
        m_controller->showSettings();
        QTRY_VERIFY(m_controller->settingsOpen());
        QQuickWindow *settings = nullptr;
        QTRY_VERIFY((settings = settingsWindow()));
        QVERIFY(QTest::qWaitForWindowExposed(settings));
        QVERIFY(m_controller->expanded());
        QCOMPARE(settings->title(), QString("Settings — Arcade Shelf"));
        QVERIFY(settings->width() >= 720 && settings->height() >= 520);
        QQuickItem *light = nullptr;
        QTRY_VERIFY((light = findIn(settings, {}, "Light")));
        clickIn(settings, light);
        QTRY_COMPARE(m_controller->theme(), QString("light"));
        auto *reduce = findIn(settings, "reducedMotionToggle");
        QVERIFY(reduce);
        clickIn(settings, reduce);
        QTRY_VERIFY(m_controller->reducedMotion());
        QTest::keyClick(settings, Qt::Key_Escape);
        QTRY_VERIFY(!m_controller->settingsOpen());
        QTRY_VERIFY(!settingsWindow());
        QVERIFY(m_controller->expanded());
    }
    void shortcutRecorderSurvivesIncomingAddsAndCommits()
    {
        m_controller->showSettings();
        QQuickWindow *settings = nullptr;
        QTRY_VERIFY((settings = settingsWindow()));
        QVERIFY(QTest::qWaitForWindowExposed(settings));
        auto *shortcuts = findIn(settings, "nav-1");
        QVERIFY(shortcuts);
        clickIn(settings, shortcuts);
        QQuickItem *recorder = nullptr;
        QTRY_VERIFY((recorder = findIn(settings, "shortcutRecorder")) && recorder->isVisible());
        clickIn(settings, recorder, QPointF(40, 16));
        QTRY_VERIFY(recorder->property("recording").toBool());
        // An item arriving while the recorder listens must not end the recording.
        m_controller->acceptDrop({}, "Arrived while configuring the shortcut", "");
        QTRY_COMPARE(m_controller->count(), 1);
        QCoreApplication::processEvents();
        QVERIFY(recorder->property("recording").toBool());
        QCOMPARE(m_controller->shortcut(), QString());
        // The physical Control key: Qt reports it as MetaModifier on macOS
        // (ControlModifier is Command there, which records as Super).
#ifdef Q_OS_MACOS
        const Qt::KeyboardModifier control = Qt::MetaModifier;
#else
        const Qt::KeyboardModifier control = Qt::ControlModifier;
#endif
        QTest::keyClick(settings, Qt::Key_J, control | Qt::AltModifier);
        QTRY_COMPARE(m_controller->shortcut(), QString("Ctrl+Alt+J"));
        QVERIFY(!recorder->property("recording").toBool());
        m_controller->attachWindow(nullptr);
        m_engine.reset();
        m_controller.reset();
        m_window = nullptr;
        Store recovered(m_profile->path() + "/shelf");
        QVERIFY(recovered.open());
        QCOMPARE(recovered.settings()["shortcut"].toString(), QString("Ctrl+Alt+J"));
        QCOMPARE(recovered.items("quick").size(), 1);
    }
    void rapidPreferenceEditsSurviveWorkerSnapshots()
    {
        // All writes race queued imports/refreshes, then are verified through
        // a fresh SQLite connection after the resident has fully stopped.
        for (int index = 0; index < 12; ++index) {
            m_controller->acceptDrop({}, QStringLiteral("Concurrent preference item %1").arg(index), "");
            m_controller->setTheme(index % 2 ? "light" : "dark");
            m_controller->setReducedMotion(index % 2);
            m_controller->setRetention(30 + index);
            m_controller->setQuota(128 + index);
            m_controller->setPeerEnabled("arcade.look", index % 2);
            m_controller->show();
        }
        QTRY_COMPARE(m_controller->count(), 12);
        QTRY_COMPARE(m_controller->theme(), QString("light"));
        QTRY_VERIFY(m_controller->reducedMotion());
        m_controller->attachWindow(nullptr);
        m_engine.reset();
        m_controller.reset();
        m_window = nullptr;
        Store recovered(m_profile->path() + "/shelf");
        QVERIFY(recovered.open());
        const auto settings = recovered.settings();
        QCOMPARE(settings["theme"].toString(), QString("light"));
        QVERIFY(settings["reducedMotion"].toBool());
        QCOMPARE(settings["retentionDays"].toInt(), 41);
        QCOMPARE(settings["quotaBytes"].toInteger(), qint64(139) * 1024 * 1024); // SH-4: MiB
        QVERIFY(settings["peers"].toObject()["arcade.look"].toBool());
        QCOMPARE(recovered.items("quick").size(), 12);
    }
    void dockedPanelsExpandInwardAndRestoreEveryEdge()
    {
        if (QGuiApplication::platformName() == "wayland") QSKIP("Ordinary Wayland geometry is compositor managed; run native compositor validation separately.");
        const QStringList edges = {"left", "right", "top", "bottom"};
        for (const auto &edge : edges) {
            m_controller->collapse();
            m_controller->dock(edge);
            settle();
            QTRY_COMPARE(m_controller->dockEdge(), edge);
            const bool vertical = edge == "left" || edge == "right";
            QTRY_COMPARE(m_window->width(), vertical ? 30 : 92);
            QTRY_COMPARE(m_window->height(), vertical ? 92 : 30);
            const QRect available = m_window->screen()->availableGeometry();
            auto aligned = [&] {
                const auto geometry = m_window->geometry();
                if (edge == "left") return geometry.left() == available.left();
                if (edge == "right") return geometry.right() == available.right();
                if (edge == "top") return geometry.top() == available.top();
                return geometry.bottom() == available.bottom();
            };
            QTRY_VERIFY(aligned());
            m_controller->show();
            settle();
            QVERIFY(m_controller->focusPanel());
            QCOMPARE(m_controller->dockEdge(), QString());
            QTRY_VERIFY(available.contains(m_window->geometry()));
            QTest::keyClick(m_window, Qt::Key_Escape);
            QTRY_VERIFY(!m_controller->expanded());
            QTRY_COMPARE(m_controller->dockEdge(), edge);
            QTRY_COMPARE(m_window->width(), vertical ? 30 : 92);
            QTRY_COMPARE(m_window->height(), vertical ? 92 : 30);
            QTRY_VERIFY(aligned());
        }
        m_controller->dock("");
        settle();
        QTRY_COMPARE(m_controller->dockEdge(), QString());
        QTRY_COMPARE(m_window->width(), 216);
        QTRY_COMPARE(m_window->height(), 76);
    }
    void edgeHoverPeekCancelsAndPromotesTheSameClick()
    {
        m_controller->acceptDrop({}, "Select this after hovering", "");
        QTRY_COMPARE(m_controller->count(), 1);
        m_controller->dock("left");
        settle();
        QTest::mouseMove(m_window, QPoint(m_window->width() / 2, m_window->height() / 2));
        QTest::qWait(100);
        QVERIFY(!m_controller->expanded());
        QTest::mouseMove(m_window, QPoint(-20, -20));
        QTest::qWait(240);
        QVERIFY(!m_controller->expanded());
        QTest::mouseMove(m_window, QPoint(m_window->width() / 2, m_window->height() / 2));
        QTRY_VERIFY_WITH_TIMEOUT(m_controller->expanded(), 1200);
        QVERIFY(!m_controller->focusPanel());
        QVERIFY(m_window->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
        clickItem(0);
        QTRY_VERIFY(m_controller->focusPanel());
        QVERIFY(m_controller->selected(m_controller->items()[0].toMap()["id"].toString()));
        QVERIFY(!m_window->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
        m_controller->collapse();
        settle();
        QTest::mouseMove(m_window, QPoint(-20, -20));
        // Hover delivery is synchronized with a frame. Give the real leave
        // a frame before re-entering, rather than coalescing both positions.
        settle();
        QTest::mouseMove(m_window, QPoint(m_window->width() / 2, m_window->height() / 2));
        QTRY_VERIFY_WITH_TIMEOUT(m_controller->expanded(), 1200);
        // SH-8: a hover-opened panel stays open after the pointer leaves.
        QTest::mouseMove(m_window, QPoint(-20, -20));
        QTest::qWait(800);
        QVERIFY(m_controller->expanded());
        m_controller->collapse();
        QCOMPARE(m_controller->dockEdge(), QString("left"));
    }
    void nativeDragHoverPeeksWithoutTakingFocus()
    {
        const QString path = writeFile("hover.txt");
        QVERIFY(!path.isEmpty());
        m_controller->dock("left");
        settle();
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(path)});
        QDragEnterEvent enter(QPoint(19, 55), Qt::CopyAction, &mime, Qt::LeftButton, {});
        QApplication::sendEvent(m_window, &enter);
        QVERIFY(enter.isAccepted());
        QTRY_VERIFY_WITH_TIMEOUT(m_controller->expanded(), 1200);
        QVERIFY(!m_controller->focusPanel());
        QVERIFY(m_window->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
        QDragLeaveEvent leave;
        QApplication::sendEvent(m_window, &leave);
        // Not (-20,-20): the previous case ends there, and Qt drops a mouse
        // move to the position it already has, so no hover exit would arrive.
        QTest::mouseMove(m_window, QPoint(-24, -24));
        // SH-8: a drag that peeked the panel and left does not collapse it.
        QTest::qWait(800);
        QVERIFY(m_controller->expanded());
        m_controller->collapse();
        QCOMPARE(m_controller->dockEdge(), QString("left"));
    }
    void rawImageDragHoverPeeksAndImportsWithoutTakingFocus()
    {
        m_controller->dock("left");
        settle();
        QImage image(12, 10, QImage::Format_ARGB32);
        image.fill(QColor("#bdadfc"));
        QMimeData mime;
        mime.setImageData(image);
        QDragEnterEvent enter(QPoint(19, 55), Qt::CopyAction, &mime, Qt::LeftButton, {});
        QApplication::sendEvent(m_window, &enter);
        QVERIFY(enter.isAccepted());
        QVERIFY(m_controller->nativeDragHover());
        QTRY_VERIFY_WITH_TIMEOUT(m_controller->expanded(), 1200);
        QVERIFY(!m_controller->focusPanel());
        QVERIFY(m_window->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
        QDropEvent drop(QPointF(40, 180), Qt::CopyAction, &mime, Qt::LeftButton, {});
        QApplication::sendEvent(m_window, &drop);
        QVERIFY(drop.isAccepted());
        QVERIFY(!m_controller->nativeDragHover());
        QTRY_COMPARE(m_controller->count(), 1);
        const auto imported = m_controller->items().first().toMap();
        QVERIFY(imported["owned"].toBool());
        QVERIFY(QFile::exists(imported["path"].toString()));
        const QImage recovered(imported["path"].toString());
        QCOMPARE(recovered.size(), image.size());
        QCOMPARE(recovered.pixelColor(3, 3), image.pixelColor(3, 3));
        QVERIFY(!m_controller->focusPanel());
    }
    void noninteractiveAddsPreserveAnotherFullscreenWindowsFocus()
    {
        QQuickWindow other;
        other.setTitle("Fullscreen focus probe");
        other.setColor(Qt::black);
        other.showFullScreen();
        other.requestActivate();
        QTRY_COMPARE(QGuiApplication::focusWindow(), static_cast<QWindow *>(&other));
        QVERIFY(m_window->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
        m_controller->acceptDrop({}, "Added while another window is fullscreen", "");
        QTRY_COMPARE(m_controller->count(), 1);
        settle();
        QCOMPARE(QGuiApplication::focusWindow(), static_cast<QWindow *>(&other));
        QVERIFY(!m_controller->expanded());
        QVERIFY(!m_controller->focusPanel());
    }
    void collectionPersistence()
    {
        m_controller->createShelf("Reference", false);
        QTRY_COMPARE(m_controller->shelves().size(), 2);
        QTRY_COMPARE(m_controller->activeName(), QString("Reference"));
        const QString id = m_controller->activeShelf();
        m_controller->acceptDrop({}, "Kept across launches", "");
        QTRY_COMPARE(m_controller->count(), 1);
        m_controller->renameShelf(id, "Project reference");
        QTRY_COMPARE(m_controller->activeName(), QString("Project reference"));
        m_controller->pinShelf(id, true);
        m_controller->switchShelf("quick");
        QTRY_COMPARE(m_controller->activeShelf(), QString("quick"));
        QCOMPARE(m_controller->count(), 0);
        m_controller->switchShelf(id);
        QTRY_COMPARE(m_controller->count(), 1);
        m_controller->attachWindow(nullptr);
        m_engine.reset();
        m_controller.reset();
        m_window = nullptr;
        Store recovered(m_profile->path() + "/shelf");
        QVERIFY(recovered.open());
        QCOMPARE(recovered.items(id).size(), 1);
        bool found = false;
        for (const auto &value : recovered.shelves())
            if (value.toObject()["id"] == id) {
                QCOMPARE(value.toObject()["name"].toString(), QString("Project reference"));
                QVERIFY(value.toObject()["pinned"].toBool());
                found = true;
            }
        QVERIFY(found);
    }
    // A large collection stays responsive (STATUS: visible datasets beyond the core's 10,000-reference test). The
    // budgets are generous on purpose (software rendering on a shared runner): they catch work that grows with the
    // square of the collection, not jitter.
    void aLargeCollectionStaysResponsive()
    {
        m_controller->attachWindow(nullptr);
        m_engine.reset();
        m_controller.reset();
        m_window = nullptr;
        constexpr int total = 5000;
        {
            Store seed(m_profile->path() + "/shelf");
            QVERIFY(seed.open());
            for (int batch = 0; batch < total / 1000; ++batch) {
                QJsonArray paths;
                for (int i = 0; i < 1000; ++i) {
                    const auto path = m_profile->path() + "/files/item-" + QString::number(batch * 1000 + i) + ".txt";
                    QDir().mkpath(QFileInfo(path).absolutePath());
                    QFile f(path);
                    QVERIFY(f.open(QIODevice::WriteOnly) && f.write("x") == 1);
                    paths.append(path);
                }
                QCOMPARE(seed.add({QJsonObject{{"type", "file/text[]"}, {"paths", paths}}}).addedIds.size(), 1000);
            }
        }
        QElapsedTimer timer;
        timer.start();
        launch();
        QTRY_COMPARE_WITH_TIMEOUT(m_controller->count(), total, 30000);
        const auto loaded = timer.elapsed();
        m_controller->setExpanded(true);
        settle();
        timer.restart();
        m_controller->setFilter("item-4999");
        QCOMPARE(m_controller->items().size(), 1);
        settle();
        const auto filtered = timer.elapsed();
        m_controller->setFilter("");
        settle();
        timer.restart();
        m_controller->selectAll();
        QTRY_COMPARE_WITH_TIMEOUT(m_controller->selectedCount(), total, 10000);
        (void)m_controller->offers();
        settle();
        const auto selected = timer.elapsed();
        qInfo("5,000 items: loaded in %lld ms, filtered in %lld ms, all selected with offers in %lld ms", loaded, filtered, selected);
        QVERIFY2(loaded < 15000, qPrintable(QString::number(loaded)));
        QVERIFY2(filtered < 3000, qPrintable(QString::number(filtered)));
        QVERIFY2(selected < 5000, qPrintable(QString::number(selected)));
    }
    QString tileText(QString function, QVariantMap item)
    {
        QString result;
        if (!QMetaObject::invokeMethod(m_window, function.toUtf8().constData(), Q_RETURN_ARG(QString, result), Q_ARG(QVariant, item)))
            return QStringLiteral("<invoke failed>");
        return result;
    }
    // A tile names its item once: the first line, the site or the file name
    // as the title, and what kind of thing it is and how big under it.
    void tilesNameTheirItemOnceAndSayWhatItIs()
    {
        m_controller->acceptDrop({}, "A place to keep things while working.\n\nDrop anything here.", "");
        QTRY_COMPARE(m_controller->count(), 1);
        m_controller->acceptDrop({}, "https://www.example.com/docs/start", "");
        QTRY_COMPARE(m_controller->count(), 2);
        m_controller->show();
        settle();
        QString textId, linkId;
        for (const auto &v : m_controller->items()) {
            const auto o = v.toMap();
            if (o["type"].toString() == "text/plain") textId = o["id"].toString();
            if (o["type"].toString() == "text/url") linkId = o["id"].toString();
        }
        QVERIFY(!textId.isEmpty());
        QVERIFY(!linkId.isEmpty());
        QQuickItem *title = nullptr;
        QTRY_VERIFY((title = find("tileTitle-" + textId)));
        auto *subtitle = find("tileSubtitle-" + textId);
        QVERIFY(subtitle);
        QCOMPARE(title->property("text").toString(), QString("A place to keep things while working."));
        QCOMPARE(subtitle->property("text").toString(), QString("Text · 58 B"));
        QCOMPARE(find("previewText-" + textId)->property("text").toString(), QString("Drop anything here."));
        QCOMPARE(find("tileTitle-" + linkId)->property("text").toString(), QString("example.com"));
        QCOMPARE(find("tileSubtitle-" + linkId)->property("text").toString(), QString("Link · /docs/start"));

        QCOMPARE(tileText("subtitleFor", {{"type", "file/image"}, {"name", "shot.png"}, {"size", 340000}}), QString("PNG · 340 kB"));
        QCOMPARE(tileText("subtitleFor", {{"type", "file/pdf"}, {"name", "report"}, {"size", 2400000}}), QString("PDF · 2.4 MB"));
        QCOMPARE(tileText("subtitleFor", {{"type", "folder/reference"}, {"name", "src"}}), QString("Folder"));
        QCOMPARE(tileText("titleFor", {{"type", "text/url"}, {"name", "Arcade Shelf"}, {"text", "https://github.com/qa-p1"}}), QString("Arcade Shelf"));
        QCOMPARE(tileText("subtitleFor", {{"type", "text/url"}, {"name", "Arcade Shelf"}, {"text", "https://github.com/qa-p1"}}), QString("Link · github.com"));
        QCOMPARE(tileText("titleFor", {{"type", "text/plain"}, {"name", ""}, {"text", "\n  Hello  \nworld"}}), QString("Hello"));
    }
    // The grid follows the collection with small edits: a drop, a removal or
    // a move keeps every other tile (and its thumbnail) where it is, so only
    // the tiles that changed animate. With reduced motion the result is the same.
    void tilesFollowEditsWithoutRebuildingTheGrid()
    {
        const QString a = writeFile("alpha.txt"), b = writeFile("beta.txt"), c = writeFile("gamma.txt");
        m_controller->acceptDrop(QVariantList{QUrl::fromLocalFile(a), QUrl::fromLocalFile(b)}, "", "");
        QTRY_COMPARE(m_controller->count(), 2);
        m_controller->show();
        settle();
        const auto ids = [this] {
            QStringList result;
            for (const auto &v : m_controller->items()) result << v.toMap()["id"].toString();
            return result;
        };
        const auto shown = [this] {
            QStringList result;
            auto *model = m_window->findChild<QObject *>("tileModel");
            if (!model) return result;
            const int n = model->property("count").toInt();
            for (int i = 0; i < n; i++) {
                QJSValue row;
                QMetaObject::invokeMethod(model, "get", Q_RETURN_ARG(QJSValue, row), Q_ARG(int, i));
                result << row.property("key").toString();
            }
            return result;
        };
        QTRY_COMPARE(shown(), ids());
        const QStringList before = ids();
        QPointer<QQuickItem> first = find("tile-" + before[0]);
        QPointer<QQuickItem> second = find("tile-" + before[1]);
        QVERIFY(first);
        QVERIFY(second);
        m_controller->acceptDrop(QVariantList{QUrl::fromLocalFile(c)}, "", "");
        QTRY_COMPARE(m_controller->count(), 3);
        QTRY_COMPARE(shown(), ids());
        QVERIFY2(first && second, "Adding an item rebuilt the tiles that were already there");
        const QString moved = ids()[2];
        m_controller->reorderItem(moved, ids()[0]);
        QTRY_COMPARE(ids()[0], moved);
        QTRY_COMPARE(shown(), ids());
        QVERIFY2(first && second, "Moving an item rebuilt the other tiles");
        m_controller->select(before[0], false, false);
        m_controller->removeSelected();
        QTRY_COMPARE(m_controller->count(), 2);
        QTRY_COMPARE(shown(), ids());
        QVERIFY(second);
        // Every tile ends fully shown once the motion settles.
        QTest::qWait(400);
        for (const auto &id : ids()) {
            auto *tile = find("tile-" + id);
            QVERIFY(tile);
            QCOMPARE(tile->opacity(), 1.0);
            QCOMPARE(tile->scale(), 1.0);
        }
        // A filter starts the grid over, without motion.
        m_controller->setFilter("gamma");
        QTRY_COMPARE(shown(), ids());
        QCOMPARE(shown().size(), 1);
        m_controller->setFilter("");
        QTRY_COMPARE(shown(), ids());
        // Reduced motion: the same edits, no transitions.
        m_controller->setReducedMotion(true);
        QTRY_VERIFY(m_controller->reducedMotion());
        const QString d = writeFile("delta.txt");
        m_controller->acceptDrop(QVariantList{QUrl::fromLocalFile(d)}, "", "");
        QTRY_COMPARE(m_controller->count(), 3);
        QTRY_COMPARE(shown(), ids());
        QString addedId;
        for (const auto &v : m_controller->items())
            if (v.toMap()["name"].toString() == "delta.txt") addedId = v.toMap()["id"].toString();
        auto *added = find("tile-" + addedId);
        QVERIFY(added);
        QCOMPARE(added->opacity(), 1.0);
        // Closing the panel releases the tiles.
        m_controller->collapse();
        QTRY_COMPARE(shown().size(), 0);
    }
    void untrustedMarkupStaysLiteralWithoutImageRequests()
    {
        QTcpServer receiver;
        QVERIFY(receiver.listen(QHostAddress::LocalHost, 0));
        QSignalSpy requests(&receiver, &QTcpServer::newConnection);
        const QString url = QStringLiteral("http://127.0.0.1:%1/probe.png").arg(receiver.serverPort());
        const QString markup = QStringLiteral("<img src=\"%1\"><b>Keep this literal</b>").arg(url);
        const QString name = QStringLiteral("<img src=\"%1\">").arg(url);
        m_controller->renameShelf("quick", name);
        QTRY_COMPARE(m_controller->activeName(), name);
        m_controller->acceptDrop({}, markup, "");
        QTRY_COMPARE(m_controller->count(), 1);
        m_controller->show();
        settle();
        const QString id = m_controller->items()[0].toMap()["id"].toString();
        auto *preview = find("previewText-" + id);
        QVERIFY(preview);
        QVERIFY(preview->isVisible());
        QCOMPARE(preview->property("text").toString(), markup);
        QTest::qWait(400);
        QCOMPARE(requests.count(), 0);
        // The collection name also appears in the capsule and its success
        // tooltip. Hover through the tooltip delay to exercise that surface.
        m_controller->collapse();
        settle();
        QTest::mouseMove(m_window, QPoint(m_window->width() / 2, m_window->height() / 2));
        QTest::qWait(700);
        QCOMPARE(requests.count(), 0);
    }
    void pickerReturnsExplicitFilteredSelectionAndCancels()
    {
        m_controller->acceptDrop({}, "Only chosen", "");
        QTRY_COMPARE(m_controller->count(), 1);
        const QString path = writeFile("private.txt");
        QVERIFY(!path.isEmpty());
        m_controller->acceptDrop(QVariantList{QUrl::fromLocalFile(path)}, "", "");
        QTRY_COMPARE(m_controller->count(), 2);
        QJsonObject result;
        ArcadeLink::Error error;
        auto *thread = QThread::create([&] {
            auto client = ArcadeLink::Client::connect(ArcadeLink::Locations::discover(), AppId, "arcade.test", "1", 1000, &error);
            if (client) client->invoke({{"action", "shelf.pick"}, {"version", 1}, {"inputs", QJsonArray{}}, {"options", QJsonObject{{"multiple", true}, {"types", QJsonArray{"text/plain"}}}}}, &result, &error);
        });
        thread->start();
        QTRY_VERIFY_WITH_TIMEOUT(m_controller->picking(), 5000);
        QTRY_COMPARE(m_controller->items().size(), 1);
        QVERIFY(!find("pickerConfirm")->isEnabled());
        clickItem(0);
        auto *confirm = find("pickerConfirm");
        QVERIFY(confirm);
        QVERIFY(confirm->isEnabled());
        QTest::mouseClick(m_window, Qt::LeftButton, {}, point(confirm, QPointF(confirm->width() / 2, confirm->height() / 2)));
        QTRY_VERIFY_WITH_TIMEOUT(thread->isFinished(), 5000);
        delete thread;
        QVERIFY2(!error.isError(), qPrintable(error.message));
        QCOMPARE(result["outputs"].toArray().size(), 1);
        QCOMPARE(result["outputs"].toArray()[0].toObject()["text"].toString(), QString("Only chosen"));
        QTRY_VERIFY(!m_controller->picking());
        thread = QThread::create([&] {
            auto client = ArcadeLink::Client::connect(ArcadeLink::Locations::discover(), AppId, "arcade.test", "1", 1000, &error);
            if (client) client->invoke({{"action", "shelf.pick"}, {"inputs", QJsonArray{}}, {"options", QJsonObject{}}}, &result, &error);
        });
        thread->start();
        QTRY_VERIFY_WITH_TIMEOUT(m_controller->picking(), 5000);
        QTest::keyClick(m_window, Qt::Key_Escape);
        QTRY_VERIFY_WITH_TIMEOUT(thread->isFinished(), 5000);
        delete thread;
        QCOMPARE(error.code, QString("denied"));
        QCOMPARE(error.reason, QString("user_cancelled"));
        // N12: once its original is gone, the file is no longer offered.
        QVERIFY(QFile::remove(path));
        thread = QThread::create([&] {
            auto client = ArcadeLink::Client::connect(ArcadeLink::Locations::discover(), AppId, "arcade.test", "1", 1000, &error);
            if (client) client->invoke({{"action", "shelf.pick"}, {"inputs", QJsonArray{}}, {"options", QJsonObject{}}}, &result, &error);
        });
        thread->start();
        QTRY_VERIFY_WITH_TIMEOUT(m_controller->picking(), 5000);
        QTRY_COMPARE(m_controller->items().size(), 1);
        QCOMPARE(m_controller->items().first().toMap()["text"].toString(), QString("Only chosen"));
        QTest::keyClick(m_window, Qt::Key_Escape);
        QTRY_VERIFY_WITH_TIMEOUT(thread->isFinished(), 5000);
        delete thread;
    }
    // Shelf's own menu, not only the request it builds: pick an item, open
    // Actions, click Find's entry, and check what a Find-shaped peer
    // (Find's real manifest) receives and what lands back on the shelf.
    void actionsMenuDrivesFind()
    {
        const auto locations = ArcadeLink::Locations::discover();
        QFile fixture(QStringLiteral(SHELF_FIXTURES "/arcade.find.manifest.json"));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        auto manifest = QJsonDocument::fromJson(fixture.readAll()).object();
        manifest.insert("executable", QCoreApplication::applicationFilePath());
        const QString match = writeFile("invoice-2024.pdf", "pdf");
        QList<QJsonObject> received;
        ArcadeLink::Server find("arcade.find", "0.1.0", locations);
        find.describe = [manifest] { return manifest.value("actions").toArray(); };
        find.invoke = [&](const QJsonObject &request, const ArcadeLink::Responder &responder) {
            received.append(request);
            if (request.value("action").toString() == "find.search")
                responder.done({{"outputs", QJsonArray{QJsonObject{{"type", "file/pdf"}, {"path", match}, {"size", 3}}}},
                                {"message", "Found 1 file."}});
            else responder.done({{"message", "Arcade Find is showing it."}});
        };
        QVERIFY(find.start());
        QVERIFY(ArcadeLink::writeManifest(locations, manifest));
        const auto stopFind = qScopeGuard([&] { find.stop(); QFile::remove(locations.manifestPath("arcade.find")); });

        const QString brief = writeFile("brief.pdf", "pdf");
        m_controller->acceptDrop(QVariantList{QUrl::fromLocalFile(brief)}, "", "");
        QTRY_COMPARE(m_controller->count(), 1);
        m_controller->show();
        QTRY_VERIFY(m_window->width() >= 440);
        clickItem(0);
        QTRY_VERIFY_WITH_TIMEOUT(!m_controller->offers().isEmpty(), 5000);
        clickText("Actions");
        clickText("Search in Find");
        QTRY_COMPARE_WITH_TIMEOUT(received.size(), 1, 5000);
        const auto show = received.first();
        QCOMPARE(show.value("action").toString(), QString("find.show"));
        QCOMPARE(show.value("version").toInt(), 1);
        const auto inputs = show.value("inputs").toArray();
        QCOMPARE(inputs.size(), 1);
        QCOMPARE(inputs.first().toObject().value("path").toString(), brief);
        QVERIFY(inputs.first().toObject().value("type").toString().startsWith("file/"));
        QCOMPARE(show.value("context").toObject().value("source").toString(), QString("arcade.shelf"));
        QTRY_COMPARE(m_controller->message(), QString("Arcade Find is showing it."));

        // A text note offers "Find matching files"; the matches come back by reference.
        m_controller->removeSelected();
        QTRY_COMPARE(m_controller->count(), 0);
        m_controller->acceptDrop({}, "invoice 2024", "");
        QTRY_COMPARE(m_controller->count(), 1);
        clickItem(0);
        clickText("Actions");
        clickText("Find matching files");
        QTRY_COMPARE_WITH_TIMEOUT(received.size(), 2, 5000);
        QCOMPARE(received.last().value("action").toString(), QString("find.search"));
        QCOMPARE(received.last().value("inputs").toArray().first().toObject().value("text").toString(), QString("invoice 2024"));
        QTRY_VERIFY2_WITH_TIMEOUT(m_controller->count() == 2, qPrintable(m_controller->message()), 5000);
        QVERIFY(QFile::exists(match));
    }
    void installPromptFitsItsContentAndReportsChoices()
    {
        QQmlApplicationEngine engine;
        const QVariantList options{QVariantMap{{"label", "Start at login"}, {"checked", true}},
                                   QVariantMap{{"label", "Remove the downloaded file"}, {"checked", false}}};
        engine.setInitialProperties({{"heading", "Install Arcade Shelf?"},
                                     {"paragraphs", QStringList{"This adds Arcade Shelf to the app launcher and your apps folder."}},
                                     {"options", options},
                                     {"buttons", QStringList{"Install", "Just run it"}}});
        engine.loadFromModule("ShelfUITest", "InstallPrompt");
        QCOMPARE(engine.rootObjects().size(), 1);
        auto *prompt = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(prompt);
        QVERIFY(QTest::qWaitForWindowExposed(prompt));
        // The window grows to its content (heading, text, two options, buttons).
        QTRY_VERIFY_WITH_TIMEOUT(prompt->height() > 180, 2000);
        QCOMPARE(prompt->minimumHeight(), prompt->height());
        QCOMPARE(prompt->maximumHeight(), prompt->height());
        auto *button = findIn(prompt, "installButton-0", {});
        QVERIFY(button);
        QVERIFY(button->mapToScene(QPointF(0, button->height())).y() <= prompt->height());
        captureWindow(prompt, "install-prompt");
        QQuickItem *option = findIn(prompt, "installOption-1", {});
        QVERIFY(option);
        clickIn(prompt, option);
        QTRY_COMPARE(prompt->property("checks").toList(), (QVariantList{true, true}));
        QSignalSpy finished(prompt, SIGNAL(finished()));
        clickIn(prompt, findIn(prompt, "installButton-1", {}));
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(prompt->property("clicked").toInt(), 1);
    }
    void renderedViews()
    {
        const QString brief = writeFile("Design brief.md", "# Arcade Shelf\nA floating workspace.");
        const QString assets = m_profile->path() + "/Brand assets";
        QVERIFY(QDir().mkdir(assets));
        m_controller->acceptDrop(QVariantList{QUrl::fromLocalFile(brief), QUrl::fromLocalFile(assets)}, "", "");
        QTRY_COMPARE(m_controller->count(), 2);
        m_controller->acceptDrop({}, "A place to keep what matters while you continue working.", "");
        QTRY_COMPARE(m_controller->count(), 3);
        m_controller->acceptDrop({}, "https://github.com/qa-p1", "");
        QTRY_COMPARE(m_controller->count(), 4);
        m_controller->show();
        QTRY_VERIFY(m_window->width() >= 440);
        clickItem(0);
        QVERIFY(m_controller->selected(m_controller->items()[0].toMap()["id"].toString()));
        capture("expanded");
        m_controller->setTheme("light");
        capture("expanded-light");
        m_controller->setTheme("dark");
        m_controller->collapse();
        QTRY_VERIFY(m_window->width() < 300);
        capture("capsule");
        m_controller->setTheme("light");
        capture("capsule-light");
        m_controller->dock("right");
        QTRY_COMPARE(m_window->width(), 30);
        capture("docked-light");
        m_controller->dock("");
        m_controller->showSettings();
        QQuickWindow *settings = nullptr;
        QTRY_VERIFY((settings = settingsWindow()));
        QVERIFY(QTest::qWaitForWindowExposed(settings));
        captureWindow(settings, "settings-light");
        m_controller->setTheme("dark");
        captureWindow(settings, "settings-dark");
        for (int page : {1, 2, 4, 5}) {
            clickIn(settings, findIn(settings, QStringLiteral("nav-%1").arg(page)));
            captureWindow(settings, QStringLiteral("settings-dark-%1").arg(page));
        }
    }
};

QTEST_MAIN(UiTest)
#include "tst_Ui.moc"
