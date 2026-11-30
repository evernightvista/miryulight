#pragma once

#include <QApplication>
#include <QColor>
#include <QHBoxLayout>
#include <QIcon>
#include <QPushButton>
#include <QString>
#include <QStringList>
#include <QStyle>
#include <QToolButton>
#include <QWidget>

namespace sl {

// Translation helpers. The KF6 backend uses KI18n, the Qt fallback is a no-op.
void setupTranslations();
void setupApplication();

// Adopt the Plasma widget style and icon theme recorded in kdeglobals so the
// application matches the rest of the KDE Plasma 6 desktop even when the Plasma
// platform theme is not loaded.
void applyDesktopAppearance();

// Style for popup menus: rounded corners, generous item padding and an
// accent-colored rounded selection, matching the Plasma look.
QString popupMenuStyleSheet();

// Load a theme icon with a guaranteed fallback. Some icon names used by the
// GTK original (for example "pan-down") do not exist in Breeze, which would
// otherwise render as a broken "image-missing" placeholder.
inline QIcon themedIcon(const QString &name, QStyle::StandardPixmap fallback)
{
    const QIcon icon = QIcon::fromTheme(name);
    if (!icon.isNull() || QCoreApplication::instance() == nullptr) {
        return icon;
    }
    return QApplication::style()->standardIcon(fallback);
}

// The system accent color (Plasma 6 accent color). Always returns a valid
// color: the configured accent, otherwise the palette highlight, otherwise a
// sensible blue. Re-read on every call so runtime changes are picked up.
QColor accentColor();

QString translate(const char *text);
QString translateC(const char *context, const char *text);
QString translateN(const char *singular, const char *plural, qulonglong n);

inline QString aboutHtml()
{
    return QStringLiteral(
               "<h3>%1</h3>"
               "<p>%2</p>"
               "<p>%3<br>%4</p>"
               "<p><a href=\"https://github.com/miryugaming/miryulight\">"
               "https://github.com/miryugaming/miryulight</a></p>")
        .arg(QStringLiteral("MiryuLight"),
             translate("Monitor system resources and processes"),
             translate("Version %1").arg(QStringLiteral(MIRYULIGHT_VERSION)),
             translate("Licensed under the GNU General Public License, version 3 or later."));
}

// Join an action button and its drop-down into one segmented control, like the
// GTK "linked" box the original application uses: a single shared border, only
// the outer corners rounded, no gap between the two halves.
inline QWidget *linkedButtons(QPushButton *primary, QToolButton *menu, QWidget *parent = nullptr)
{
    auto *container = new QWidget(parent);
    container->setObjectName(QStringLiteral("splitButtons"));
    auto *layout = new QHBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    primary->setObjectName(QStringLiteral("splitPrimary"));
    menu->setObjectName(QStringLiteral("splitMenu"));
    primary->setFixedHeight(32);
    menu->setFixedSize(34, 32);
    layout->addWidget(primary, 1);
    layout->addWidget(menu, 0);

    const QColor accent = accentColor();
    container->setStyleSheet(
        QStringLiteral(
            "QPushButton#splitPrimary {"
            " background-color: palette(button); color: palette(button-text);"
            " border: 1px solid palette(mid); border-right: none;"
            " border-top-left-radius: 16px; border-bottom-left-radius: 16px;"
            " border-top-right-radius: 0; border-bottom-right-radius: 0;"
            " padding: 0 16px; }"
            "QPushButton#splitPrimary:hover { background-color: rgba(%1, %2, %3, 0.10); }"
            "QPushButton#splitPrimary:pressed { background-color: rgba(%1, %2, %3, 0.20); }"
            "QPushButton#splitPrimary:disabled { color: palette(mid); }"
            "QToolButton#splitMenu {"
            " background-color: palette(button); color: palette(button-text);"
            " border: 1px solid palette(mid);"
            " border-top-right-radius: 16px; border-bottom-right-radius: 16px;"
            " border-top-left-radius: 0; border-bottom-left-radius: 0;"
            " padding: 0; }"
            "QToolButton#splitMenu::menu-indicator { image: none; width: 0; height: 0; }"
            "QToolButton#splitMenu:hover { background-color: rgba(%1, %2, %3, 0.10); }"
            "QToolButton#splitMenu:pressed { background-color: rgba(%1, %2, %3, 0.20); }"
            "QToolButton#splitMenu:disabled { color: palette(mid); }")
            .arg(accent.red())
            .arg(accent.green())
            .arg(accent.blue()));
    primary->style()->unpolish(primary);
    primary->style()->polish(primary);
    menu->style()->unpolish(menu);
    menu->style()->polish(menu);
    return container;
}

// Small persisted settings abstraction. The KF6 backend uses KConfig and the
// fallback uses an INI file through QSettings.
class Settings
{
public:
    Settings();
    ~Settings();
    Settings(const Settings &) = delete;
    Settings &operator=(const Settings &) = delete;

    QString string(const QString &group, const QString &key, const QString &def = QString()) const;
    bool boolean(const QString &group, const QString &key, bool def = false) const;
    QStringList stringList(const QString &group, const QString &key,
                           const QStringList &def = QStringList()) const;

    void setString(const QString &group, const QString &key, const QString &value);
    void setBoolean(const QString &group, const QString &key, bool value);
    void setStringList(const QString &group, const QString &key, const QStringList &value);
    void sync();

private:
    struct Impl;
    Impl *d;
};

// Modal dialogs. Returns 1 for the accept/yes button, 0 otherwise.
// Pass warning=true for destructive actions: the dialog then uses the warning
// icon instead of the question mark.
int askYesNo(QWidget *parent, const QString &text, const QString &title,
             const QString &yesLabel, const QString &noLabel, bool warning = false);
void showError(QWidget *parent, const QString &text, const QString &title);
void showWarning(QWidget *parent, const QString &text, const QString &title);
void showAbout(QWidget *parent);

} // namespace sl
