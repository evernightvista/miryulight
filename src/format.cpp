#include "format.h"

#include "platform.h"

#include <QDateTime>
#include <QLocale>

#include <cmath>

QString formatDecimal(double value)
{
    const double rounded = std::round(value * 10.0) / 10.0;
    if (rounded >= 10.0) {
        return QString::number(qRound64(value));
    }
    return QString::number(rounded, 'f', 1);
}

QString formatSize(qint64 size)
{
    if (size < 1000) {
        return sl::translateN("%1 byte", "%1 bytes", static_cast<qulonglong>(size))
            .arg(size);
    }
    double value = static_cast<double>(size);
    static const char *units[] = {"kB", "MB", "GB", "TB", "PB"};
    constexpr int unitCount = 5;
    int unit = 0;
    for (; unit < unitCount; ++unit) {
        value /= 1000.0;
        const double rounded = std::round(value * 10.0) / 10.0;
        if (rounded < 1000.0 || unit == unitCount - 1) {
            break;
        }
    }
    return formatDecimal(value) + QChar(0x00a0) + QString::fromLatin1(units[unit]);
}

QString formatValue(const QString &kind, const QVariant &value)
{
    if (kind == QLatin1String("text")) {
        return value.toString();
    }
    if (kind == QLatin1String("number")) {
        return QString::number(value.toLongLong());
    }
    if (kind == QLatin1String("percent")) {
        return formatDecimal(value.toDouble()) + QLatin1Char('%');
    }
    if (kind == QLatin1String("size")) {
        return formatSize(value.toLongLong());
    }
    if (kind == QLatin1String("gpu")) {
        const double number = value.toDouble();
        if (number >= 0.05) {
            return formatDecimal(number) + QLatin1Char('%');
        }
        return QString();
    }
    if (kind == QLatin1String("rate")) {
        const double number = value.toDouble();
        if (number <= 0) {
            return QString();
        }
        return sl::translate("%1/s").arg(formatSize(static_cast<qint64>(number)));
    }
    if (kind == QLatin1String("total")) {
        const qint64 number = value.toLongLong();
        if (number <= 0) {
            return QString();
        }
        return formatSize(number);
    }
    if (kind == QLatin1String("priority")) {
        const int nice = value.toInt();
        if (nice < -7) {
            return sl::translate("Very High");
        }
        if (nice < -2) {
            return sl::translate("High");
        }
        if (nice < 3) {
            return sl::translate("Normal");
        }
        if (nice < 7) {
            return sl::translate("Low");
        }
        return sl::translate("Very Low");
    }
    if (kind == QLatin1String("duration")) {
        const qint64 total = value.toLongLong();
        const qint64 hours = total / 3600;
        const qint64 remainder = total % 3600;
        return QStringLiteral("%1:%2:%3")
            .arg(hours)
            .arg(remainder / 60, 2, 10, QLatin1Char('0'))
            .arg(remainder % 60, 2, 10, QLatin1Char('0'));
    }
    if (kind == QLatin1String("time")) {
        const qint64 started = value.toLongLong();
        if (started <= 0) {
            return QString();
        }
        const QDateTime then = QDateTime::fromSecsSinceEpoch(started);
        const QDateTime now = QDateTime::currentDateTime();
        const qint64 dayThen = then.date().toJulianDay();
        const qint64 dayNow = now.date().toJulianDay();
        if (dayThen == dayNow) {
            return sl::translate("Today, %1").arg(then.toString(QStringLiteral("HH:mm")));
        }
        if (dayThen == dayNow - 1) {
            return sl::translate("Yesterday, %1").arg(then.toString(QStringLiteral("HH:mm")));
        }
        return QLocale().toString(then, QLocale::ShortFormat) + QLatin1Char(' ')
            + then.toString(QStringLiteral("HH:mm"));
    }
    if (kind == QLatin1String("state")) {
        const QString state = value.toString();
        if (state == QLatin1String("R")) {
            return sl::translate("Running");
        }
        if (state == QLatin1String("S")) {
            return sl::translate("Sleeping");
        }
        if (state == QLatin1String("D")) {
            return sl::translate("Disk Sleep");
        }
        if (state == QLatin1String("T")) {
            return sl::translate("Stopped");
        }
        if (state == QLatin1String("t")) {
            return sl::translate("Tracing Stop");
        }
        if (state == QLatin1String("Z")) {
            return sl::translate("Zombie");
        }
        if (state == QLatin1String("X")) {
            return sl::translate("Dead");
        }
        if (state == QLatin1String("I")) {
            return sl::translateC("process state", "Idle");
        }
        return state;
    }
    return value.toString();
}

QColor rgbColor(const QString &hex)
{
    QColor color(hex);
    if (!color.isValid()) {
        return QColor(Qt::gray);
    }
    return color;
}
