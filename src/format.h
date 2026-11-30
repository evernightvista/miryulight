#pragma once

#include <QColor>
#include <QString>
#include <QVariant>

// Formatting helpers shared by every page.
QString formatDecimal(double value);
QString formatSize(qint64 size);
QString formatValue(const QString &kind, const QVariant &value);

// Converts "#RRGGBB" into a QColor.
QColor rgbColor(const QString &hex);
