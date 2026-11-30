#pragma once

#include <QColor>
#include <QHash>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include "proc.h"

#include <functional>
#include <optional>

struct GraphSeries {
    QString name;
    QColor color;
    // When true the color is ignored and the system accent color is resolved
    // at paint time so runtime accent changes are picked up automatically.
    bool accent = false;
};

struct LegendEntry {
    QColor color;
    QString text;
    bool accent = false;
};

struct GraphAlignment {
    double axisWidth = 0;
    double timeLabelWidth = 0;
    QVector<class Graph *> graphs;
};

QVector<GraphSeries> overallSeries();
QVector<GraphSeries> networkSeries();
QVector<GraphSeries> diskSeries();

// Resolves the effective color for a series: the system accent color for
// accent-marked series, otherwise the stored color.
QColor seriesColor(const GraphSeries &series);

QString formatRate(double rate);
double niceMaximum(double peak, double minimum);
void setLegendText(class QLabel *label, const QString &text, const QString &widest = QString());
QWidget *buildLegend(int columns, int spacing, const QVector<LegendEntry> &entries,
                     QVector<class QLabel *> *labels);

class Graph : public QWidget
{
    Q_OBJECT
public:
    explicit Graph(const QVector<GraphSeries> &series = {}, QWidget *parent = nullptr);

    void setSeries(const QVector<GraphSeries> &series);
    void addSample(const QVector<std::optional<double>> &values);
    virtual void refresh() {}

    QVector<GraphSeries> series;
    QVector<std::optional<double>> currentUsage;
    QVector<QPair<qint64, QVector<std::optional<double>>>> samples;
    qint64 recordAfter = 0;
    GraphAlignment *alignment = nullptr;

    QPair<int, int> plotMargins() const { return plotMargins_; }
    double largestSample() const;

    void setSpan(int seconds) { span_ = seconds; }
    void setDivisions(int divisions) { divisions_ = divisions; }
    void setTickOptions(const QVector<int> &options) { tickOptions_ = options; }
    void setHoldToNow(bool hold) { holdToNow_ = hold; }
    void setFixedSamples(const QVector<QPair<qint64, QVector<std::optional<double>>>> &values);
    void setAnimated(bool animated);

protected:
    void paintEvent(QPaintEvent *event) override;

    virtual double axisMaximum() const;
    virtual QString formatTick(double value) const;
    virtual QString formatAge(int seconds) const;
    double timeToX(double ageSeconds, double width) const;

    int span_ = 60;
    int divisions_ = 6;
    bool holdToNow_ = true;
    QVector<int> tickOptions_ = {2, 1};
    QPair<int, int> plotMargins_ = {0, 0};
    class QTimer *timer_ = nullptr;
};

class CpuGraph : public Graph
{
    Q_OBJECT
public:
    CpuGraph();
    void refresh() override;

    struct MemoryUsage memoryUsage;
    QPair<double, QString> gpuUsage{-1.0, QString()};

private:
    struct MemoryUsage memory_;
    struct CpuTimes previous_;
    QHash<QString, QPair<double, qint64>> previousGpuRc6_;
};

class CoreGraph : public Graph
{
    Q_OBJECT
public:
    CoreGraph();
    void refresh() override;

private:
    QHash<QString, struct CpuTimes> previousCores_;
    QStringList coreNames_;
};

class RateGraph : public Graph
{
    Q_OBJECT
public:
    RateGraph(const QVector<GraphSeries> &series, std::function<QVector<qint64>()> readCounters,
              QWidget *parent = nullptr);
    void refresh() override;
    QVector<qint64> totals() const { return totals_; }

protected:
    double axisMaximum() const override;
    QString formatTick(double value) const override;

private:
    std::function<QVector<qint64>()> readCounters_;
    QVector<qint64> totals_;
    qint64 previousTime_ = 0;
};

class NetworkGraph : public RateGraph
{
public:
    NetworkGraph();
};

class DiskGraph : public RateGraph
{
public:
    DiskGraph();
};

class TemperatureGraph : public Graph
{
    Q_OBJECT
public:
    TemperatureGraph();
    bool available() const;
    void refresh() override;

protected:
    QString formatTick(double value) const override;

private:
    QHash<QString, QStringList> sensors_;
    QStringList kinds_;
    class Nvml *nvml_ = nullptr;
    std::optional<double> currentTemperature(const QString &kind) const;
};

class FanGraph : public Graph
{
    Q_OBJECT
public:
    FanGraph();
    bool available() const;
    void refresh() override;

protected:
    double axisMaximum() const override;
    QString formatTick(double value) const override;

private:
    QVector<QPair<QString, QString>> fans_;
    QVector<QPair<QString, std::optional<int>>> nvmlFans_;
    class Nvml *nvml_ = nullptr;
    QVector<std::optional<int>> currentSpeeds() const;
};
