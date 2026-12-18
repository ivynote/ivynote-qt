#include "core/i18n.h"
#include "storage/secrets.h"
#include "ui/icons.h"
#include "ui/mainwindow.h"
#include "ui/settingsdialog.h"
#include "ui/theme.h"
#include "vault/vaults.h"

#include <QApplication>
#include <QDir>
#include <QCryptographicHash>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QMessageBox>
#include <QStandardPaths>
#include <QTimer>
#include <sodium.h>

namespace {

// Per user and data folder, so two accounts on one machine never meet.
QString instanceServerName() {
    const QByteArray key = QCryptographicHash::hash(vaults::dataRoot().toUtf8(), QCryptographicHash::Sha256).toHex().left(16);
    return QStringLiteral("ivynote-") + QString::fromLatin1(key);
}

// Asks the running instance to bring its window forward (it may be hidden in
// the tray). True if it answered.
bool activateRunningInstance() {
    QLocalSocket socket;
    socket.connectToServer(instanceServerName());
    if (!socket.waitForConnected(1000)) return false;
    socket.write("show\n");
    if (!socket.waitForBytesWritten(1000)) return false;
    // Wait for the acknowledgement so the message is not lost when we exit.
    return socket.waitForReadyRead(2000) && socket.readAll().startsWith("ok");
}

} // namespace

int main(int argc, char *argv[]) {
#ifdef Q_OS_LINUX
    // KDE/GNOME Wayland sessions leave QT_IM_MODULE unset so Qt uses the
    // Wayland text-input protocol. When the app runs on xcb instead (X11, or
    // XWayland via QT_QPA_PLATFORM=xcb) Qt then falls back to "compose" and
    // never reaches fcitx/ibus. Infer the IM from XMODIFIERS; "wayland" stays
    // first so native Wayland still prefers text-input.
    if (!qEnvironmentVariableIsSet("QT_IM_MODULE") && !qEnvironmentVariableIsSet("QT_IM_MODULES")) {
        const QByteArray xmod = qgetenv("XMODIFIERS");
        const char *im = xmod.contains("fcitx") ? "fcitx" : xmod.contains("ibus") ? "ibus" : nullptr;
        if (im) qputenv("QT_IM_MODULES", QByteArray("wayland;") + im);
    }
#endif
    QApplication::setOrganizationName(QStringLiteral("Ivynote"));
    QApplication::setOrganizationDomain(QStringLiteral("ivynote.app"));
    QApplication::setApplicationName(QStringLiteral("Ivynote"));
    QApplication::setApplicationVersion(QStringLiteral(IVY_VERSION));
    QApplication::setDesktopFileName(QStringLiteral("app.ivynote.Ivynote"));
    QApplication app(argc, argv);
#ifndef Q_OS_MACOS
    app.setWindowIcon(icons::appIcon());
#endif

    if (sodium_init() < 0) {
        QMessageBox::critical(nullptr, QStringLiteral("Ivynote"), QStringLiteral("libsodium failed to initialize."));
        return 1;
    }
    // Development aids: keep secrets out of the system keychain, and save a
    // screenshot of the window after a moment, then quit.
    if (qEnvironmentVariableIsSet("IVY_SECRETS_IN_FILE")) secrets::setFallbackOnly(true);
    i18n::setLang(i18n::Lang(Prefs::instance()->lang()));
    Theme::setReducedMotion(Prefs::instance()->reduceMotion());
    Theme::instance()->setMode(Theme::Mode(Prefs::instance()->theme()));

    // One instance at a time: two engines on one vault would race each other.
    QDir().mkpath(vaults::dataRoot());
    QLockFile lock(vaults::dataRoot() + QStringLiteral("/ivynote.lock"));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(200)) {
        if (activateRunningInstance()) return 0;
        QMessageBox::information(nullptr, T("常青笔记"), T("常青笔记已经在运行。"));
        return 0;
    }
    vaults::migrateLegacyData();

    // The window may close to the tray; the app quits explicitly (Quit action,
    // tray menu, or closing the window when the tray is off or missing).
    app.setQuitOnLastWindowClosed(false);

    MainWindow w;
    // A second launch brings this window forward instead of just failing.
    QLocalServer instanceServer;
    instanceServer.setSocketOptions(QLocalServer::UserAccessOption);
    QLocalServer::removeServer(instanceServerName()); // stale socket of a crashed run; we hold the lock
    if (instanceServer.listen(instanceServerName())) {
        QObject::connect(&instanceServer, &QLocalServer::newConnection, &w, [&instanceServer, &w] {
            while (QLocalSocket *socket = instanceServer.nextPendingConnection()) {
                QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QLocalSocket::readyRead, &w, [socket, &w] {
                    if (!socket->canReadLine()) return;
                    if (socket->readLine().trimmed() == "show") w.showAndRaise();
                    socket->write("ok\n");
                    socket->flush();
                    socket->disconnectFromServer();
                });
                // Drop clients that connect and say nothing.
                QTimer::singleShot(5000, socket, [socket] { socket->abort(); });
            }
        });
    }
    w.show();
    w.start();

    if (const QString shot = qEnvironmentVariable("IVY_SCREENSHOT"); !shot.isEmpty()) {
        const int delay = qEnvironmentVariableIntValue("IVY_SCREENSHOT_DELAY");
        QTimer::singleShot(delay > 0 ? delay : 2500, &app, [&w, shot] {
            w.grab().save(shot);
            QApplication::quit();
        });
    }
    return app.exec();
}
