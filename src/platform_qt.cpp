#include "platform.h"

#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QPalette>
#include <QPushButton>
#include <QElapsedTimer>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleFactory>

#include <libintl.h>

#include <clocale>

namespace sl {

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

const char *localeDirectory()
{
    static QByteArray chosen;
    if (!chosen.isEmpty()) {
        return chosen.constData();
    }
    const QByteArray override = qgetenv("MIRYULIGHT_LOCALEDIR");
    if (!override.isEmpty()) {
        chosen = override;
        return chosen.constData();
    }
    const QString compiled = QString::fromUtf8(MIRYULIGHT_LOCALEDIR);
    if (hasLocaleCatalog(compiled)) {
        chosen = compiled.toUtf8();
        return chosen.constData();
    }
    // Fall back to a catalog shipped next to the executable so the UI stays
    // translated when run from a build tree or a relocated install.
    const QString appDir =
        QFileInfo(QFile::symLinkTarget(QStringLiteral("/proc/self/exe"))).absolutePath();
    const QStringList candidates = {appDir + QStringLiteral("/locale"),
                                     appDir + QStringLiteral("/../share/locale"),
                                     appDir + QStringLiteral("/share/locale")};
    for (const QString &dir : candidates) {
        if (hasLocaleCatalog(dir)) {
            chosen = QDir(dir).absolutePath().toUtf8();
            return chosen.constData();
        }
    }
    chosen = compiled.toUtf8();
    return chosen.constData();
}

} // namespace

void setupTranslations()
{
    // gnome's gettext catalogs are the ones the po/ folder builds, so use them
    // directly instead of the Qt .qm format.
    std::setlocale(LC_ALL, "");
    bindtextdomain("miryulight", localeDirectory());
    bind_textdomain_codeset("miryulight", "UTF-8");
    textdomain("miryulight");
}

namespace {

QString plasmaConfigPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
        + QStringLiteral("/kdeglobals");
}

// kdeglobals stores colors as "R,G,B[,A]"; QSettings may hand that back as a
// string list. Accept names and #rrggbb too.
QColor parseColor(const QVariant &value)
{
    QStringList parts = value.toStringList();
    if (parts.size() == 1) {
        parts = parts.first().split(QLatin1Char(','));
    }
    if (parts.size() >= 3) {
        bool ok = false;
        const int red = parts.at(0).trimmed().toInt(&ok);
        if (!ok) {
            return QColor();
        }
        const int green = parts.at(1).trimmed().toInt();
        const int blue = parts.at(2).trimmed().toInt();
        const int alpha = parts.size() > 3 ? parts.at(3).trimmed().toInt() : 255;
        return QColor(red, green, blue, alpha);
    }
    return QColor(value.toString().trimmed());
}

} // namespace

void setupApplication()
{
    QApplication::setApplicationDisplayName(QStringLiteral("MiryuLight"));
    QApplication::setApplicationVersion(QStringLiteral(MIRYULIGHT_VERSION));
}

void applyDesktopAppearance()
{
    const QString path = plasmaConfigPath();
    if (!QFile::exists(path)) {
        return;
    }
    QSettings config(path, QSettings::IniFormat);

    // Plasma stores the application style in kdeglobals. Applying it here makes
    // the application use Breeze (or a custom style such as Kvantum) even when
    // the Plasma platform theme plugin is not loaded.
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
    static QColor cached;
    static QElapsedTimer lastRead;
    if (lastRead.isValid() && lastRead.elapsed() < 500) {
        return cached.isValid() ? cached : fallback;
    }
    lastRead.start();
    const QString path = plasmaConfigPath();
    if (QFile::exists(path)) {
        QSettings config(path, QSettings::IniFormat);
        const QColor accent = parseColor(config.value(QStringLiteral("AccentColor")));
        if (accent.isValid()) {
            cached = accent;
            return accent;
        }
    }
    const QColor highlight = QApplication::palette().color(QPalette::Highlight);
    cached = highlight.isValid() ? highlight : fallback;
    return cached;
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
    return QString::fromUtf8(dgettext("miryulight", text));
}

QString translateC(const char *context, const char *text)
{
    const QByteArray key = QByteArray(context) + '\x04' + QByteArray(text);
    const char *translated = dgettext("miryulight", key.constData());
    // gettext returns the lookup key itself when there is no translation.
    if (QByteArray(translated) == key) {
        return QString::fromUtf8(text);
    }
    return QString::fromUtf8(translated);
}

QString translateN(const char *singular, const char *plural, qulonglong n)
{
    return QString::fromUtf8(ngettext(singular, plural, static_cast<unsigned long>(n)));
}

struct Settings::Impl {
    QSettings settings;
    Impl()
        : settings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
                        + QStringLiteral("/miryulightrc"),
                    QSettings::IniFormat)
    {
        QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));
    }
};

Settings::Settings()
    : d(new Impl)
{
}

Settings::~Settings()
{
    d->settings.sync();
    delete d;
}

static QString settingsKey(const QString &group, const QString &key)
{
    return group + QLatin1Char('/') + key;
}

QString Settings::string(const QString &group, const QString &key, const QString &def) const
{
    return d->settings.value(settingsKey(group, key), def).toString();
}

bool Settings::boolean(const QString &group, const QString &key, bool def) const
{
    return d->settings.value(settingsKey(group, key), def).toBool();
}

QStringList Settings::stringList(const QString &group, const QString &key, const QStringList &def) const
{
    return d->settings.value(settingsKey(group, key), def).toStringList();
}

void Settings::setString(const QString &group, const QString &key, const QString &value)
{
    d->settings.setValue(settingsKey(group, key), value);
}

void Settings::setBoolean(const QString &group, const QString &key, bool value)
{
    d->settings.setValue(settingsKey(group, key), value);
}

void Settings::setStringList(const QString &group, const QString &key, const QStringList &value)
{
    d->settings.setValue(settingsKey(group, key), value);
}

void Settings::sync()
{
    d->settings.sync();
}

int askYesNo(QWidget *parent, const QString &text, const QString &title,
             const QString &yesLabel, const QString &noLabel, bool warning)
{
    QMessageBox box(warning ? QMessageBox::Warning : QMessageBox::Question,
                    title, text, QMessageBox::NoButton, parent);
    QPushButton *yes = box.addButton(yesLabel, QMessageBox::AcceptRole);
    box.addButton(noLabel, QMessageBox::RejectRole);
    box.setDefaultButton(yes);
    box.exec();
    return box.clickedButton() == yes ? 1 : 0;
}

void showError(QWidget *parent, const QString &text, const QString &title)
{
    QMessageBox::critical(parent, title, text);
}

void showWarning(QWidget *parent, const QString &text, const QString &title)
{
    QMessageBox::warning(parent, title, text);
}

void showAbout(QWidget *parent)
{
    QMessageBox::about(parent, QStringLiteral("About MiryuLight"), aboutHtml());
}

} // namespace sl
