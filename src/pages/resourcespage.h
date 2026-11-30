#pragma once

#include "graphs.h"
#include "platform.h"

#include <QLabel>
#include <QScrollArea>
#include <QVector>

class QVBoxLayout;

class ResourcesPage : public QScrollArea
{
    Q_OBJECT
public:
    explicit ResourcesPage(sl::Settings *settings, QWidget *parent = nullptr);

    void refresh();
    void initializeSensors();
    void stop();
    void setActive(bool active);

private:
    QWidget *makeSection(const QString &key, const QString &title, Graph *graph, QWidget *legend, bool expanded);
    QWidget *makeRateLegend(const QVector<GraphSeries> &series,
                            const QVector<QPair<QString, QString>> &names,
                            QVector<QPair<QLabel *, QLabel *>> *labels);
    void showRates(RateGraph *graph, const QVector<QPair<QLabel *, QLabel *>> &labels);
    void saveExpanded(const QString &key, bool expanded);

    sl::Settings *settings_;
    CpuGraph *cpuGraph_ = nullptr;
    CoreGraph *coreGraph_ = nullptr;
    NetworkGraph *networkGraph_ = nullptr;
    DiskGraph *diskGraph_ = nullptr;
    TemperatureGraph *temperatureGraph_ = nullptr;
    FanGraph *fanGraph_ = nullptr;
    QVector<Graph *> graphs_;
    GraphAlignment alignment_;

    QVector<QLabel *> legendLabels_;
    QVector<QLabel *> coreLabels_;
    QVector<QLabel *> temperatureLabels_;
    QVector<QLabel *> fanLabels_;
    QVector<QPair<QLabel *, QLabel *>> networkLabels_;
    QVector<QPair<QLabel *, QLabel *>> diskLabels_;
    QStringList expanded_;
    QVBoxLayout *pageLayout_ = nullptr;
    bool sensorsInitialized_ = false;
    bool active_ = false;
};
