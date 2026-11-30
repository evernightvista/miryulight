#include "platform.h"

#include <KAboutData>
#include <KConfig>
#include <KConfigGroup>
#include <KGuiItem>
#include <KLocalizedString>
#include <KMessageBox>
#include <KSharedConfig>

#include <QApplication>
#include <QColor>
#include <QElapsedTimer>
#include <QFile>
#include <QIcon>
#include <QPalette>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleFactory>

#ifdef MIRYULIGHT_HAVE_COLORSCHEME
#include <KColorSchemeManager>
#endif

namespace sl {

void setupTranslations()
{
    KLocalizedString::setApplicationDomain("miryulight");
}

void setupApplication()
{
    KAboutData about(QStringLiteral("miryulight"),
                     QStringLiteral("MiryuLight"),
                     QStringLiteral(MIRYULIGHT_VERSION),
                     translate("Monitor system resources and processes"),
                     KAboutLicense::GPL_V3,
                     QStringLiteral("© 2026 MiryuGaming contributors"));
    about.setDesktopFileName(QStringLiteral("org.miryugaming.miryulight"));
    about.setHomepage(QStringLiteral("https://github.com/miryugaming/miryulight"));
    KAboutData::setApplicationData(about);

#ifdef MIRYULIGHT_HAVE_COLORSCHEME
    // Install the system color scheme (including Plasma 6 accent-color tinting)
    // as the application palette, matching other native Plasma applications.
    new KColorSchemeManager(QCoreApplication::instance());
#endif
}

void applyDesktopAppearance()
{
    const QString path = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + QStringLiteral("/kdeglobals");
    if (!QFile::exists(path)) {
        return;
    }
    QSettings config(path, QSettings::IniFormat);

    // KColorSchemeManager only installs the palette; the widget style and icon
    // theme come from the Plasma platform theme. Apply them explicitly so the
    // window chrome, buttons and icons match Plasma 6 in every launch context.
    const QString widgetStyle = config.value(QStringLiteral("KDE/widgetStyle")).toString();
    if (!widgetStyle.isEmpty()
        && widgetStyle.compare(QApplication::style()->objectName(), Qt::CaseInsensitive) != 0) {
        if (QStyle *style = QStyleFactory::create(widgetStyle)) {
            QApplication::setStyle(style);
        }
    }

    const QString iconTheme = config.value(QStringLiteral("Icons/Theme")).toString();
    if (!iconTheme.isEmpty() && iconTheme != QIcon::themeName()) {
        QIcon::setThemeName(iconTheme);
    }
    if (QIcon::fallbackThemeName().isEmpty()) {
        QIcon::setFallbackThemeName(QStringLiteral("hicolor"));
    }
}

QColor accentColor()
{
    static const QColor fallback(51, 115, 217);
    static KSharedConfigPtr config = KSharedConfig::openConfig(QStringLiteral("kdeglobals"));
    static QElapsedTimer lastReparse;
    if (!lastReparse.isValid()) {
        lastReparse.start();
    } else if (lastReparse.elapsed() > 500) {
        // KSharedConfig caches and does not auto-reload on file change, so
        // re-read kdeglobals from disk (throttled) to pick up accent-color
        // changes made in System Settings while the app is running.
        config->reparseConfiguration();
        lastReparse.restart();
    }
    const QColor accent = config->group(QStringLiteral("General")).readEntry("AccentColor", QColor());
    if (accent.isValid()) {
        return accent;
    }
    const QColor highlight = QApplication::palette().color(QPalette::Highlight);
    return highlight.isValid() ? highlight : fallback;
}

QString popupMenuStyleSheet()
{
    const QColor accent = accentColor();
    const QString selectedText =
        accent.lightness() > 140 ? QStringLiteral("#232629") : QStringLiteral("#ffffff");
    return QStringLiteral(
               "QMenu { background-color: palette(base); border: 1px solid palette(mid);"
               " border-radius: 12px; padding: 6px; }"
               "QMenu::item { padding: 10px 18px; margin: 2px 4px; border-radius: 10px;"
               " color: palette(text); }"
               "QMenu::item:selected { background-color: %1; color: %2; }"
               "QMenu::item:disabled { color: palette(mid); }"
               "QMenu::separator { height: 1px; background: palette(mid); margin: 6px 14px; }")
        .arg(accent.name(), selectedText);
}

QString translate(const char *text)
{
    return i18n(text);
}

QString translateC(const char *context, const char *text)
{
    return i18nc(context, text);
}

QString translateN(const char *singular, const char *plural, qulonglong n)
{
    return i18np(singular, plural, n);
}

struct Settings::Impl {
    KConfig config;
    Impl()
        : config(QStringLiteral("miryulightrc"))
    {
    }
};

Settings::Settings()
    : d(new Impl)
{
}

Settings::~Settings()
{
    d->config.sync();
    delete d;
}

QString Settings::string(const QString &group, const QString &key, const QString &def) const
{
    return d->config.group(group).readEntry(key, def);
}

bool Settings::boolean(const QString &group, const QString &key, bool def) const
{
    return d->config.group(group).readEntry(key, def);
}

QStringList Settings::stringList(const QString &group, const QString &key, const QStringList &def) const
{
    return d->config.group(group).readEntry(key, def);
}

void Settings::setString(const QString &group, const QString &key, const QString &value)
{
    d->config.group(group).writeEntry(key, value);
}

void Settings::setBoolean(const QString &group, const QString &key, bool value)
{
    d->config.group(group).writeEntry(key, value);
}

void Settings::setStringList(const QString &group, const QString &key, const QStringList &value)
{
    d->config.group(group).writeEntry(key, value);
}

void Settings::sync()
{
    d->config.sync();
}

int askYesNo(QWidget *parent, const QString &text, const QString &title,
             const QString &yesLabel, const QString &noLabel, bool warning)
{
    const int answer = warning
        ? KMessageBox::warningYesNo(parent, text, title, KGuiItem(yesLabel), KGuiItem(noLabel))
        : KMessageBox::questionYesNo(parent, text, title, KGuiItem(yesLabel), KGuiItem(noLabel));
    return answer == KMessageBox::Yes ? 1 : 0;
}

void showError(QWidget *parent, const QString &text, const QString &title)
{
    KMessageBox::error(parent, text, title);
}

void showWarning(QWidget *parent, const QString &text, const QString &title)
{
    KMessageBox::information(parent, text, title);
}

void showAbout(QWidget *parent)
{
    KMessageBox::about(parent, aboutHtml(), QStringLiteral("About MiryuLight"));
}

} // namespace sl
