#pragma once

#include "platform.h"

#include <QFutureWatcher>
#include <QHash>
#include <QPair>
#include <QStringList>
#include <QWidget>

class HistoryGraph;
class QComboBox;
class QDBusInterface;
class QLabel;
class QProgressBar;
class QTimer;
class QToolButton;

struct DeviceInfo;

class PowerMonitor : public QObject
{
    Q_OBJECT
public:
    explicit PowerMonitor(QObject *parent = nullptr);

    QStringList devices() const { return devices_; }
    void refresh();

signals:
    void devicesChanged();

private slots:
    void onDeviceListChanged();

private:
    static QStringList readDevices();
    void scanFinished();

    QStringList devices_;
    QTimer *scanTimer_ = nullptr;
    QFutureWatcher<QStringList> *watcher_ = nullptr;
};

class BatteryPage : public QWidget
{
    Q_OBJECT
public:
    explicit BatteryPage(sl::Settings *settings, QWidget *parent = nullptr);

    void refresh();
    bool hasDevices() const { return !devices_.isEmpty(); }

signals:
    void devicesChanged();

private:
    void setDevices(const QStringList &devices);
    void updateRows();
    void updateDetails();
    void loadHistory();
    void onHistoryChoiceChanged();
    DeviceInfo readDevice(const QString &path) const;
    void showRow(const QString &name, const QString &text);
    QString formatNumber(double value, const QString &unit) const;

    sl::Settings *settings_;
    PowerMonitor *monitor_ = nullptr;
    QStringList devices_;
    QString devicePath_;

    QComboBox *deviceCombo_ = nullptr;
    QComboBox *kindCombo_ = nullptr;
    QComboBox *spanCombo_ = nullptr;
    QLabel *iconLabel_ = nullptr;
    QLabel *nameLabel_ = nullptr;
    QLabel *percentageLabel_ = nullptr;
    QLabel *statusLabel_ = nullptr;
    QLabel *noHistory_ = nullptr;
    QProgressBar *level_ = nullptr;
    HistoryGraph *graph_ = nullptr;
    QToolButton *detailsButton_ = nullptr;
    QHash<QString, QPair<QLabel *, QLabel *>> rows_;
    QHash<QString, QDBusInterface *> interfaces_;
    qint64 historyLoaded_ = 0;
};
