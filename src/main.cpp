#include "mainwindow.h"
#include "platform.h"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIcon>

namespace {

bool hasLocaleCatalog(const QString &dir)
{
    QDir top(dir);
    if (!top.exists()) {
        return false;
    }
    const QStringList languages = top.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &language : languages) {
        if (QFile::exists(dir + QLatin1Char('/') + language + QStringLiteral("/LC_MESSAGES/miryulight.mo"))) {
            return true;
        }
    }
    return false;
}

// When the package is properly installed the compiled-in locale directory
// already contains the catalog and there is nothing to do. When running from a
// build tree or a relocated install, expose the data root holding the catalog
// so KI18n (KF6) finds it via XDG_DATA_DIRS; the Qt fallback points gettext at
// the directory directly in platform_qt.cpp.
void prepareRuntimeLocale()
{
    if (hasLocaleCatalog(QString::fromUtf8(MIRYULIGHT_LOCALEDIR))) {
        return;
    }
    const QString appDir =
        QFileInfo(QFile::symLinkTarget(QStringLiteral("/proc/self/exe"))).absolutePath();
    const QStringList candidates = {appDir + QStringLiteral("/locale"),
                                     appDir + QStringLiteral("/../share/locale"),
                                     appDir + QStringLiteral("/share/locale")};
    for (const QString &dir : candidates) {
        if (!hasLocaleCatalog(dir)) {
            continue;
        }
        const QString dataRoot = QFileInfo(dir).dir().absolutePath();
        QByteArray xdg = qgetenv("XDG_DATA_DIRS");
        bool already = false;
        for (const QByteArray &part : xdg.split(':')) {
            if (part == dataRoot.toUtf8()) {
                already = true;
                break;
            }
        }
        if (!already) {
            if (!xdg.isEmpty()) {
                xdg.prepend(':');
            }
            xdg.prepend(dataRoot.toUtf8());
            qputenv("XDG_DATA_DIRS", xdg);
        }
        return;
    }
}

} // namespace

class MiryuLightService : public QObject
{
    Q_OBJECT
public:
    void setWindow(MainWindow *window)
    {
        window_ = window;
        if (pending_) {
            pending_ = false;
            window_->activateFromLauncher(pendingPage_, pendingToken_);
        }
    }

    void activate(const QString &page, const QString &activationToken)
    {
        if (window_ != nullptr) {
            window_->activateFromLauncher(page, activationToken);
        } else {
            // The service name is published before MainWindow is built so a
            // simultaneous launcher never needs to construct another window.
            pending_ = true;
            pendingPage_ = page;
            pendingToken_ = activationToken;
        }
    }

private:
    MainWindow *window_ = nullptr;
    bool pending_ = false;
    QString pendingPage_;
    QString pendingToken_;
};

class MiryuLightAdaptor : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.miryugaming.miryulight")
public:
    explicit MiryuLightAdaptor(MiryuLightService *service)
        : QDBusAbstractAdaptor(service)
        , service_(service)
    {
    }

public slots:
    void ShowPage(const QString &page, const QString &activationToken)
    {
        service_->activate(page, activationToken);
    }

private:
    MiryuLightService *service_ = nullptr;
};

int main(int argc, char *argv[])
{
    prepareRuntimeLocale();
    sl::setupTranslations();

    QApplication application(argc, argv);
    QApplication::setApplicationName(QStringLiteral("miryulight"));
    QApplication::setOrganizationName(QStringLiteral("miryugaming"));
    QApplication::setDesktopFileName(QStringLiteral("org.miryugaming.miryulight"));
    sl::setupApplication();
    sl::applyDesktopAppearance();
    application.setWindowIcon(sl::themedIcon(QStringLiteral("miryulight"), QStyle::SP_ComputerIcon));

    QCommandLineParser parser;
    parser.setApplicationDescription(sl::translate("Monitor system resources and processes"));
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption pageOption(QStringLiteral("page"),
                                  sl::translate("Open this page on startup."),
                                  QStringLiteral("page"));
    parser.addOption(pageOption);
    parser.process(application);

    const QString requestedPage = parser.isSet(pageOption) ? parser.value(pageOption) : QString();
    const QString dbusName = QStringLiteral("org.miryugaming.miryulight");
    const QString dbusPath = QStringLiteral("/org/miryugaming/miryulight");
    QDBusConnection bus = QDBusConnection::sessionBus();
    MiryuLightService service;
    bool ownsService = false;
    if (bus.isConnected()) {
        new MiryuLightAdaptor(&service);
        bus.registerObject(dbusPath, &service, QDBusConnection::ExportAdaptors);
        ownsService = bus.registerService(dbusName);
        if (!ownsService) {
            QByteArray token = qgetenv("XDG_ACTIVATION_TOKEN");
            if (token.isEmpty()) {
                token = qgetenv("DESKTOP_STARTUP_ID");
            }
            QDBusInterface running(dbusName, dbusPath, dbusName, bus);
            if (running.isValid()) {
                const QDBusMessage reply = running.call(QStringLiteral("ShowPage"), requestedPage,
                                                        QString::fromUtf8(token));
                if (reply.type() != QDBusMessage::ErrorMessage) {
                    return 0;
                }
            }
            // The previous instance may have exited between registration and
            // the call. Take over the name instead of abandoning this launch.
            ownsService = bus.registerService(dbusName);
        }
    }

    MainWindow window;
    if (!requestedPage.isEmpty()) {
        window.showPage(requestedPage);
    }
    window.show();
    service.setWindow(&window);
    const int result = application.exec();
    if (ownsService) {
        bus.unregisterObject(dbusPath);
        bus.unregisterService(dbusName);
    }
    return result;
}

#include "main.moc"
