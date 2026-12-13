#include "Controller.h"
#include "HideRelease.h"
#include "Identity.h"
#include "Startup.h"
#include "ThumbnailProvider.h"
#include "arcade_trim.h"
#include "arcade_unpacked.h"
#include "platform/AppInstaller.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QJsonDocument>
#include <QFileInfo>
#include <QLockFile>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QQuickStyle>
#include <QSystemTrayIcon>
#include <QMenu>
#include <QProcess>
#include <QThread>
#include <QTextStream>
#include <QTimer>
#include <QSvgRenderer>
#include <QPainter>
#include <QImageReader>
#include <QSGRendererInterface>
#include <QElapsedTimer>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QAbstractNativeEventFilter>
#include <functional>
#include <QtQml/QQmlExtensionPlugin>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <malloc.h>
#include <windows.h>
#endif

// The Arcade design kit, compiled in as a static QML module.
Q_IMPORT_QML_PLUGIN(ArcadePlugin)

namespace {
// How long after start the event loop has settled (Link, the tray, the first
// surface) and the pages startup touched can go back.
constexpr int StartupTrimMs = 3000;

// Gives freed heap and clean file pages back to the system (W0, RT-5): after
// startup and after the panel has been closed for a moment.
void releaseFreedHeap()
{
#if defined(__GLIBC__)
    arcade_trim();
#elif defined(Q_OS_WIN)
    _heapmin();
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
#endif
}

#ifdef Q_OS_WIN
// The taskbar's own theme (it can differ from the apps' theme).
bool windowsLightTaskbar()
{
    QSettings personalize(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize"),
                          QSettings::NativeFormat);
    return personalize.value(QStringLiteral("SystemUsesLightTheme"), 0).toInt() != 0;
}

class TaskbarThemeWatcher final : public QAbstractNativeEventFilter {
public:
    explicit TaskbarThemeWatcher(std::function<void()> changed) : m_changed(std::move(changed)), m_light(windowsLightTaskbar()) {}
    bool nativeEventFilter(const QByteArray &, void *message, qintptr *) override
    {
        const auto *msg = static_cast<const MSG *>(message);
        if (msg && msg->message == WM_SETTINGCHANGE && msg->lParam && lstrcmpiW(reinterpret_cast<LPCWSTR>(msg->lParam), L"ImmersiveColorSet") == 0) {
            const bool light = windowsLightTaskbar();
            if (light != m_light) {
                m_light = light;
                m_changed();
            }
        }
        return false;
    }

private:
    std::function<void()> m_changed;
    bool m_light;
};
#endif

// Asks the Shelf that owns `root` to quit and waits for it. True when none runs there.
bool quitResident(const QString &root, QString *message)
{
    QLockFile lock(root + "/instance.lock");
    lock.setStaleLockTime(0);
    if (lock.tryLock()) return true;
    ArcadeLink::Error error;
    auto client = ArcadeLink::Client::connect(ArcadeLink::Locations::under(root + "/instance"),
                                              Shelf::AppId, Shelf::AppId, Shelf::Version, 1000, &error);
    if (!client || !client->call("app.quit", {}, &error, 3000).toObject()["quitting"].toBool()) {
        if (message) *message = error.isError() ? error.userMessage("Arcade Shelf") : QStringLiteral("Shelf is busy; finish the current action first.");
        return false;
    }
    QElapsedTimer deadline;
    deadline.start();
    while (deadline.elapsed() < 3000) {
        if (lock.tryLock()) return true;
        QThread::msleep(25);
    }
    if (message) *message = QStringLiteral("The running Shelf instance did not stop.");
    return false;
}

// The tray icon: Shelf's glyph, monochrome (STANDARD §8). White on the
// usual dark Linux panels and dark Windows taskbars, dark on a light Windows
// taskbar; on macOS a black template image the menu bar tints for its appearance.
QIcon trayIcon()
{
    QFile file(QStringLiteral(":/qt/qml/ArcadeShelf/assets/glyph.svg"));
    if (!file.open(QIODevice::ReadOnly)) return {};
#ifdef Q_OS_MACOS
    const QByteArray ink = "#000000";
#elif defined(Q_OS_WIN)
    const QByteArray ink = windowsLightTaskbar() ? "#111111" : "#ffffff";
#else
    const QByteArray ink = "#ffffff";
#endif
    QSvgRenderer renderer(file.readAll().replace("currentColor", ink));
    QIcon icon;
    for (const int size : {16, 22, 24, 32, 48, 64}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        {
            QPainter painter(&pixmap);
            painter.setRenderHint(QPainter::Antialiasing);
            renderer.render(&painter);
        }
        icon.addPixmap(pixmap);
    }
#ifdef Q_OS_MACOS
    icon.setIsMask(true);
#endif
    return icon;
}

ArcadeApp::InstallSpec installSpec()
{
    ArcadeApp::InstallSpec spec;
    // Before 0.4 the launcher was arcade.shelf.desktop (and, earlier, the
    // io.github.qa_p1 id); Link replaces those it owns.
    spec.app = {Shelf::AppId, "Arcade Shelf", "Arcade-Shelf.AppImage", Shelf::OsId, "arcade-shelf", {"--background"}, {"arcade.shelf", "io.github.qa_p1.ArcadeShelf"}, Shelf::OsId};
    spec.version = Shelf::Version;
    spec.bundleName = "Arcade Shelf.app";
    spec.stateDir = Shelf::dataRoot();
    spec.dataFolders = {Shelf::dataRoot()};
    spec.writeIcons = [](const QString &directory) {
        QList<ArcadeLink::ArcadeInstall::Icon> icons;
        const QString source = QStringLiteral(":/qt/qml/ArcadeShelf/assets/icon.svg");
        const QString svg = directory + "/arcade-shelf.svg";
        if (!QFile::copy(source, svg)) return icons;
        icons.append({svg, 0});
        QSvgRenderer renderer(source);
        if (!renderer.isValid()) return QList<ArcadeLink::ArcadeInstall::Icon>{};
        for (const int pixels : {16, 24, 32, 48, 64, 128, 256, 512}) {
            QImage image(pixels, pixels, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            {
                QPainter painter(&image);
                renderer.render(&painter);
            }
            const QString path = directory + "/arcade-shelf-" + QString::number(pixels) + ".png";
            if (!image.save(path)) return QList<ArcadeLink::ArcadeInstall::Icon>{};
            icons.append({path, pixels});
        }
        return icons;
    };
    spec.quitRunning = [](QString *message) { return quitResident(Shelf::dataRoot(), message); };
    spec.tagline = QStringLiteral("A floating workspace for desktop content.");
    spec.keywords = QStringLiteral("shelf;collect;drop;drag;files;links;clipboard;workspace;");
    spec.category = QStringLiteral("FileTools");
    return spec;
}
} // namespace

int main(int argc, char **argv)
{
    ArcadeLink::onStartup();
    QStringList arguments;
    for (int i = 1; i < argc; ++i) arguments << QString::fromLocal8Bit(argv[i]);
    // U1: a start that keeps Shelf resident runs from the AppImage's unpacked
    // copy, so no FUSE helper stays resident and pages come from the real disk.
    // The launcher hands over and exits 0; $APPIMAGE still names the installed
    // file. One-shot commands never keep a process, so they stay on the mount.
    if (Shelf::startsResident(arguments)) {
        const int code = arcade_relaunch_unpacked(Shelf::AppId.toUtf8().constData(), Shelf::Version.toUtf8().constData(), 0, argv);
        if (code >= 0) return code;
    }
    // The X11 window class is the application name: the OS identifier, as
    // the desktop entry's StartupWMClass says (STANDARD §10).
    QCoreApplication::setOrganizationName("arcade");
#ifdef Q_OS_WIN
    // Windows has no window class to match; Qt's own cache goes to
    // %LOCALAPPDATA%\arcade\Shelf, next to every other Arcade app's folder.
    QCoreApplication::setApplicationName(QStringLiteral("Shelf"));
#else
    QCoreApplication::setApplicationName(Shelf::OsId);
#endif
    QCoreApplication::setApplicationVersion(Shelf::Version);
    // Cheap CLI paths do not connect to a compositor, create directories, or register anything.
    if (arguments.contains("--version") || arguments.contains("--arcade-manifest")) {
        QCoreApplication app(argc, argv);
        if (arguments.contains("--version")) QTextStream(stdout) << "Arcade Shelf " << Shelf::Version << '\n';
        else QTextStream(stdout) << QJsonDocument(Shelf::manifest()).toJson(QJsonDocument::Indented);
        return 0;
    }
    if (arguments.contains("--arcade-invoke")) {
        QTextStream(stderr) << "Shelf uses resident background handling; --arcade-invoke is not supported.\n";
        return 2;
    }
    const bool headless = ArcadeApp::isHeadlessIntegrationCommand(arguments) || arguments.contains("--silent") || arguments.contains("--quit") || arguments.contains("--status") || arguments.contains("--hide") || arguments.contains("--restart") || arguments.contains("--help") || arguments.contains("-h");
    // When a resident is already holding instance.lock, forwarding commands
    // (--add, --show, --toggle, --settings) only need QCoreApplication and IPC.
    // Only treat an existing lock with LockFailedError as an active resident;
    // a missing data directory makes tryLock() fail with UnknownError.
    bool residentProbe = false;
    if (!headless && !arguments.contains("--wait-for-exit")) {
        const QString lockPath = Shelf::dataRoot() + QStringLiteral("/instance.lock");
        if (QFileInfo::exists(lockPath)) {
            QLockFile probeLock(lockPath);
            probeLock.setStaleLockTime(0);
            if (!probeLock.tryLock(0) && probeLock.error() == QLockFile::LockFailedError) residentProbe = true;
        }
    }
    std::unique_ptr<QCoreApplication> application;
    if (headless || residentProbe) application = std::make_unique<QCoreApplication>(argc, argv);
    else application = std::make_unique<QApplication>(argc, argv);
    auto &app = *application;
    QCommandLineParser parser;
    parser.setApplicationDescription("A floating workspace for desktop content.");
    const QCommandLineOption helpOption = parser.addHelpOption();
    const QCommandLineOption versionOption = parser.addVersionOption();
    parser.addOption(QCommandLineOption("background", "Start without showing a window (as at login)."));
    parser.addOption(QCommandLineOption("settings", "Open Settings."));
    parser.addOption(QCommandLineOption("show", "Open the panel."));
    parser.addOption(QCommandLineOption("hide", "Close the panel to its capsule."));
    parser.addOption(QCommandLineOption("toggle", "Open or close the panel."));
    parser.addOption(QCommandLineOption("quit", "Quit the running Arcade Shelf."));
    parser.addOption(QCommandLineOption("status", "Print one line of JSON: running, version, Link state."));
    parser.addOption(QCommandLineOption("wait-for-exit", "Wait for an old resident before restarting.", "pid"));
    parser.addOption(QCommandLineOption("restart", "Restart the running Arcade Shelf instance."));
    parser.addOption(QCommandLineOption("install", "Install this package."));
    parser.addOption(QCommandLineOption("uninstall", "Uninstall this app."));
    parser.addOption(QCommandLineOption("repair", "Repair this installation's integration."));
    parser.addOption(QCommandLineOption("integration-status", "Print installation integration status as JSON."));
    parser.addOption(QCommandLineOption("silent", "Suppress installer UI."));
    parser.addOption(QCommandLineOption("no-launch", "Do not launch the app after installation."));
    parser.addOption(QCommandLineOption("channel", "Select the installation channel.", "channel"));
    parser.addOption(QCommandLineOption("remove-data", "Remove app data while uninstalling."));
    parser.addOption(QCommandLineOption("add", "Stage a local file or folder.", "path"));
    // Not process(): it exits 1 on an unknown option. A usage error exits 2 with the usage, as every Arcade app's
    // command line does (Link conformance CLI-2).
    if (!parser.parse(app.arguments())) {
        QTextStream(stderr) << "arcade-shelf: " << parser.errorText() << "\n\n"
                            << parser.helpText();
        return 2;
    }
    if (parser.isSet(helpOption) || parser.isSet(QStringLiteral("help-all"))) parser.showHelp(0);
    if (parser.isSet(versionOption)) parser.showVersion();
    const QStringList installActions{"install", "uninstall", "repair", "integration-status"};
    int installActionCount = 0;
    for (const auto &action : installActions)
        if (parser.isSet(action)) ++installActionCount;
    const auto invalidCli = [&](const QString &message) {
        QTextStream(stderr) << "arcade-shelf: " << message << '\n';
        return 2;
    };
    if (installActionCount > 1) return invalidCli("choose only one of --install, --uninstall, --repair, or --integration-status.");
    if (parser.isSet("silent") && !parser.isSet("install") && !parser.isSet("uninstall")) return invalidCli("--silent requires --install or --uninstall.");
    if (parser.isSet("no-launch") && !parser.isSet("install")) return invalidCli("--no-launch requires --install.");
    if (parser.isSet("remove-data") && !parser.isSet("uninstall")) return invalidCli("--remove-data requires --uninstall.");
    if (parser.isSet("channel") && (!parser.isSet("install") || !QStringList{"stable", "nightly"}.contains(parser.value("channel"))))
        return invalidCli("--channel requires --install and a value of stable or nightly.");
    if (installActionCount) return ArcadeApp::runIntegrationCommand(installSpec(), arguments);
    // Say what is wrong with the path itself, not "can't open this kind of content" (SH-1, SH-2), before
    // contacting or starting a resident. QTextStream, not qCritical: a Windows GUI-subsystem build sends
    // qCritical to the debugger, not to the stderr the caller captured.
    if (parser.isSet("add")) {
        const QFileInfo added(parser.value("add"));
        if (!added.exists()) {
            QTextStream(stderr) << "arcade-shelf: "
                                << (added.isSymLink() ? QStringLiteral("%1 points to something that no longer exists.").arg(QDir::toNativeSeparators(added.filePath()))
                                                      : QStringLiteral("No such file or folder: %1").arg(QDir::toNativeSeparators(added.filePath())))
                                << '\n';
            return 1;
        }
    }
    if (!headless && !residentProbe && ArcadeApp::offerInstall(installSpec(), arguments)) return 0;
    // A real start moves the folder from before 0.4 (STANDARD §10). An older
    // Shelf still running there is asked to quit first, so nothing writes to
    // it mid-copy. --status and --quit only look.
    QStringList migrationNotes;
    if (!headless && !residentProbe && !Shelf::legacyDataRoots().isEmpty()) {
        for (const QString &legacy : Shelf::legacyDataRoots()) {
            QString message;
            if (!quitResident(legacy, &message)) migrationNotes << message;
        }
        const QString kept = Shelf::migrateDataRoot();
        if (!kept.isEmpty()) migrationNotes << kept;
    }
    const QString root = Shelf::dataRoot();
    if (!ArcadeLink::ensurePrivateDir(root)) {
        qCritical("Shelf data directory is unsafe or unavailable.");
        return 1;
    }
    QLockFile lock(root + "/instance.lock");
    lock.setStaleLockTime(0);
    bool locked = lock.tryLock(0);
    if (!locked && parser.isSet("wait-for-exit")) {
        for (int attempt = 0; attempt < 60 && !locked; ++attempt) {
            QThread::msleep(50);
            locked = lock.tryLock(0);
        }
        if (!locked) {
            qCritical("The previous instance did not stop.");
            return 1;
        }
    }
    ArcadeLink::Error error;
    std::unique_ptr<ArcadeLink::Client> client;
    if (!locked) {
        // A concurrent first launch may not have created its private endpoint yet.
        for (int attempt = 0; attempt < 30 && !client; ++attempt) {
            client = ArcadeLink::Client::connect(ArcadeLink::Locations::under(root + "/instance"), Shelf::AppId, Shelf::AppId, Shelf::Version, 100, &error);
            if (!client) QThread::msleep(50);
        }
        // No endpoint but the lock is held: the resident is quitting (a launch
        // right after Quit). Wait for it to let go, then start as usual.
        for (int attempt = 0; !client && attempt < 100 && !locked; ++attempt) {
            QThread::msleep(50);
            locked = lock.tryLock(0);
        }
        if (!client && !locked) {
            qCritical("Couldn't contact the resident Shelf instance: %s", qPrintable(error.userMessage("Arcade Shelf")));
            return 1;
        }
    }
    if (client) {
        if (parser.isSet("quit")) client->call("app.quit", {}, &error, 1000);
        else if (parser.isSet("status")) {
            QJsonObject status = client->call("app.status", {}, &error, 1000).toObject();
            const QJsonValue extra = client->call("invoke", {{"action", "internal.status"}, {"inputs", QJsonArray{}}}, &error, 2000);
            const QJsonObject details = extra.toObject().contains("result") ? extra.toObject()["result"].toObject() : extra.toObject();
            status.insert("running", true);
            status.insert("link", details["link"]);
            QTextStream(stdout) << QJsonDocument(status).toJson(QJsonDocument::Compact) << '\n';
        } else if (parser.isSet("hide")) client->call("invoke", {{"action", "internal.hide"}, {"inputs", QJsonArray{}}}, &error, 5000);
        else if (parser.isSet("restart")) {
            client->restart({}, &error);
        } else if (parser.isSet("background")) return 0;
        else if (parser.isSet("settings") || parser.isSet("toggle") || parser.isSet("add")) {
            const QString action = parser.isSet("settings") ? "internal.settings" : parser.isSet("toggle") ? "internal.toggle"
                                                                                                           : "internal.add";
            QJsonArray inputs;
            if (parser.isSet("add")) inputs << ArcadeLink::fileContent(QDir::toNativeSeparators(QFileInfo(parser.value("add")).absoluteFilePath()));
            client->call("invoke", {{"action", action}, {"inputs", inputs}}, &error, 5000);
        } else client->call("app.activate", {}, &error, 1000);
        if (error.isError()) {
            QTextStream(stderr) << "arcade-shelf: " << error.userMessage("Arcade Shelf") << '\n';
            return 1;
        }
        return 0;
    }
    if (headless) {
        if (parser.isSet("status")) {
            QTextStream(stdout) << QJsonDocument(QJsonObject{{"running", false}, {"version", Shelf::Version}}).toJson(QJsonDocument::Compact) << '\n';
            return 3;
        }
        return 0;
    }
    if (residentProbe) {
        // The resident exited between the fast probe and lock acquisition; relaunch with QApplication.
        lock.unlock();
        return QProcess::startDetached(QCoreApplication::applicationFilePath(), arguments) ? 0 : 1;
    }
    // An installed copy from before 0.4: its launcher and login entry move to dev.arcade.Shelf.
    ArcadeApp::migrateIntegration(installSpec());
    // Started at login or by Tools, stderr often goes to /dev/null: keep
    // Qt's warnings in the log folder the manifest advertises instead.
    ArcadeLink::captureStderr(root + "/logs", "arcade-shelf");
    for (const QString &note : std::as_const(migrationNotes)) qWarning("%s", qPrintable(note));
    auto *gui = qobject_cast<QApplication *>(&app);
    QImageReader::setAllocationLimit(64);
    gui->setQuitOnLastWindowClosed(false);
    // Wayland app_id; the X11 window class comes from the application name.
    gui->setDesktopFileName(Shelf::OsId);
    QQuickStyle::setStyle("Basic");

    Shelf::Controller controller(root, parser.isSet("background"));
    // A stopped app must accept Link requests promptly, even while QML imports.
    // A foreground launch still starts integration after creating its first surface.
    if (parser.isSet("background")) controller.start();
#ifdef Q_OS_LINUX
    // Shelf draws a small capsule and panel without shader effects. Qt's
    // software renderer does that without loading the GL driver, which
    // roughly doubled Shelf's idle memory (127 against 65 MiB PSS). It also
    // avoids aborting on hosts whose GL driver cannot start. QSG_RHI_BACKEND
    // or QT_QUICK_BACKEND still choose another backend.
    if (qEnvironmentVariableIsEmpty("QT_QUICK_BACKEND") && qEnvironmentVariableIsEmpty("QSG_RHI_BACKEND"))
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
#endif
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{QStringLiteral("shelf"), QVariant::fromValue(&controller)}});
    auto *thumbnails = new Shelf::ThumbnailProvider;
    engine.addImageProvider("thumb", thumbnails);
    QObject::connect(&controller, &Shelf::Controller::changed, &engine, [thumbnails, &controller] {
        const auto preferences = controller.preferences();
        if (preferences.contains("thumbnailQuotaBytes"))
            thumbnails->setCacheLimitBytes(preferences.value("thumbnailQuotaBytes").toLongLong());
    });
    // The panel stays closed for a moment: give back the decoded thumbnails
    // (SH1; they decode again on reopen) and freed heap and code pages (W0). A
    // reopen before then cancels it; nothing runs while the panel is open.
    Shelf::HideRelease hideRelease;
    QObject::connect(&hideRelease, &Shelf::HideRelease::released, thumbnails, [thumbnails] {
        thumbnails->clearCache();
        releaseFreedHeap();
    });
    QObject::connect(&controller, &Shelf::Controller::changed, &hideRelease, [&controller, &hideRelease] {
        hideRelease.setOpen(controller.settingsOpen() || (controller.expanded() && controller.visible()));
    });
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("ArcadeShelf", "Main");
    if (engine.rootObjects().isEmpty()) return 1;
    // Inter at 13 px (the kit's body size) for every window, Qt Widgets dialogs
    // included. The kit's Fonts singleton has already loaded it from the
    // resources; loading it again here would hold a second copy.
    if (auto *fonts = engine.singletonInstance<QObject *>("Arcade", "Fonts")) {
        QFont font(fonts->property("sans").toString());
        font.setPixelSize(13);
        gui->setFont(font);
    }
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    controller.attachWindow(window);
    gui->setWindowIcon(QIcon(QStringLiteral(":/qt/qml/ArcadeShelf/assets/icon.svg")));
    QSystemTrayIcon tray(trayIcon());
#ifdef Q_OS_WIN
    // The taskbar can switch between light and dark while Shelf runs: Windows
    // broadcasts WM_SETTINGCHANGE "ImmersiveColorSet" to top-level windows.
    TaskbarThemeWatcher taskbarTheme([&tray] { tray.setIcon(trayIcon()); });
    gui->installNativeEventFilter(&taskbarTheme);
#endif
    QMenu menu;
    // STANDARD §5.1 tray order; left click opens Shelf, right click shows this menu.
    // Link 1.4 (SPEC §8.3): Open, Settings, Shelf's own item, then Restart and About under Troubleshooting.
    menu.addAction("Open Arcade Shelf", &controller, &Shelf::Controller::show);
    menu.addAction("Settings", &controller, &Shelf::Controller::showSettings);
    menu.addAction("Collect from clipboard", &controller, [&controller] { controller.show(); controller.paste(); });
    QMenu *troubleshooting = menu.addMenu("Troubleshooting");
    troubleshooting->addAction("Restart Arcade Shelf", &controller, &Shelf::Controller::restart);
    troubleshooting->addAction("About Arcade Shelf", &controller, &Shelf::Controller::showAbout);
    menu.addSeparator();
    menu.addAction("Quit Arcade Shelf", &app, &QCoreApplication::quit);
    tray.setContextMenu(&menu);
    QObject::connect(&tray, &QSystemTrayIcon::activated, &controller, [&](QSystemTrayIcon::ActivationReason reason) { if (reason == QSystemTrayIcon::Trigger) controller.show(); });
    auto *trayHost = controller.trayHost();
    QObject::connect(trayHost, &ArcadeLink::ArcadeTrayHost::startupReady, &tray, [&tray](const QString &state) {
        tray.setVisible(state == "own");
    });
    QObject::connect(trayHost, &ArcadeLink::ArcadeTrayHost::stateChanged, &tray, [&tray, trayHost](const QString &state) {
        if (trayHost->ready()) tray.setVisible(state == "own");
    });
    if (trayHost->ready()) tray.setVisible(trayHost->state() == "own");
    // Quitting while Tools hosts the tray must not flash Shelf's own icon.
    QObject::connect(&app, &QCoreApplication::aboutToQuit, trayHost, [trayHost] { trayHost->finish(); });
    // Off the initial QML creation path; background endpoint remains promptly available.
    QTimer::singleShot(0, &controller, [&] {
        if (!parser.isSet("background")) controller.start();
        if (parser.isSet("settings")) controller.showSettings();
        else if (parser.isSet("show") || parser.isSet("toggle")) controller.show();
        if (parser.isSet("add")) controller.acceptDrop(QVariantList{QUrl::fromLocalFile(QFileInfo(parser.value("add")).absoluteFilePath())}, {}, {});
    });
    // Startup touched far more pages than an idle resident keeps (W0).
    QTimer::singleShot(StartupTrimMs, &app, releaseFreedHeap);
    return app.exec();
}
