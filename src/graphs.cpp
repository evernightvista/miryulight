#include "graphs.h"

#include "format.h"
#include "nvml.h"
#include "platform.h"
#include "proc.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace {

constexpr double MINIMUM_RATE = 100000.0;
constexpr double MINIMUM_SPEED = 1000.0;
constexpr double IDLE_RATE = 1000.0;

qint64 nowMicroseconds()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

class Swatch : public QWidget
{
public:
    explicit Swatch(const QColor &color, bool accent = false, QWidget *parent = nullptr)
        : QWidget(parent)
        , color_(color)
        , accent_(accent)
    {
        setFixedSize(20, 12);
        if (accent_) {
            // Re-paint periodically so runtime accent-color changes are reflected.
            auto *timer = new QTimer(this);
            timer->setInterval(1000);
            connect(timer, &QTimer::timeout, this, QOverload<>::of(&QWidget::update));
            timer->start();
        }
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor c = accent_ ? sl::accentColor() : color_;
        painter.setPen(QPen(c, 3, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(0, height() / 2, width(), height() / 2);
    }

private:
    QColor color_;
    bool accent_;
};

QColor withAlpha(const QColor &color, double alpha)
{
    QColor result = color;
    result.setAlphaF(alpha);
    return result;
}

QString temperatureLabel(const QString &kind)
{
    if (kind == QLatin1String("cpu")) {
        return sl::translate("CPU");
    }
    if (kind == QLatin1String("gpu")) {
        return sl::translate("GPU");
    }
    return sl::translate("Disk");
}

QColor temperatureColor(const QString &kind)
{
    if (kind == QLatin1String("cpu")) {
        return QColor(QStringLiteral("#3373D9"));
    }
    if (kind == QLatin1String("gpu")) {
        return QColor(QStringLiteral("#9959BF"));
    }
    return QColor(QStringLiteral("#E6801A"));
}

QStringList temperatureKinds()
{
    return {QStringLiteral("cpu"), QStringLiteral("gpu"), QStringLiteral("disk")};
}

} // namespace

QVector<GraphSeries> overallSeries()
{
    return {{sl::translate("CPU"), QColor(QStringLiteral("#3373D9")), true},
            {sl::translate("GPU"), QColor(QStringLiteral("#9959BF"))},
            {sl::translate("Memory"), QColor(QStringLiteral("#D94040"))},
            {sl::translate("Swap"), QColor(QStringLiteral("#1A8C52"))}};
}

QVector<GraphSeries> networkSeries()
{
    return {{sl::translate("Received"), QColor(QStringLiteral("#3373D9")), true},
            {sl::translate("Sent"), QColor(QStringLiteral("#E6801A"))}};
}

QVector<GraphSeries> diskSeries()
{
    return {{sl::translate("Read"), QColor(QStringLiteral("#3373D9")), true},
            {sl::translate("Written"), QColor(QStringLiteral("#E6801A"))}};
}

QColor seriesColor(const GraphSeries &series)
{
    return series.accent ? sl::accentColor() : series.color;
}

QString formatRate(double rate)
{
    if (rate < IDLE_RATE) {
        return sl::translate("< 1 kB/s");
    }
    QString text = formatSize(static_cast<qint64>(rate));
    text.remove(QRegularExpression(QStringLiteral("[.,]0(?=\\D|$)")));
    return sl::translate("%1/s").arg(text);
}

double niceMaximum(double peak, double minimum)
{
    double step = minimum;
    for (;;) {
        for (double factor : {1.0, 2.0, 5.0}) {
            if (peak <= step * factor) {
                return step * factor;
            }
        }
        step *= 10.0;
    }
}

void setLegendText(QLabel *label, const QString &text, const QString &widest)
{
    label->setText(text);
    const QFontMetrics metrics(label->font());
    int width = 0;
    if (!text.isEmpty()) {
        width = std::max(width, metrics.horizontalAdvance(text));
    }
    if (!widest.isEmpty()) {
        width = std::max(width, metrics.horizontalAdvance(widest));
    }
    if (width > label->minimumWidth()) {
        label->setMinimumWidth(width);
    }
}

QWidget *buildLegend(int columns, int spacing, const QVector<LegendEntry> &entries,
                     QVector<QLabel *> *labels)
{
    auto *legend = new QWidget;
    auto *grid = new QGridLayout(legend);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(spacing);
    grid->setVerticalSpacing(4);
    for (int index = 0; index < entries.size(); ++index) {
        const LegendEntry &entry = entries.at(index);
        auto *row = new QWidget;
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(8);
        layout->addWidget(new Swatch(entry.color, entry.accent));
        auto *label = new QLabel(entry.text);
        label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        layout->addWidget(label);
        layout->addStretch(1);
        grid->addWidget(row, index / columns, index % columns);
        if (labels != nullptr) {
            labels->append(label);
        }
    }
    return legend;
}

Graph::Graph(const QVector<GraphSeries> &seriesValue, QWidget *parent)
    : QWidget(parent)
    , series(seriesValue)
{
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    setMinimumHeight(80);
    currentUsage = QVector<std::optional<double>>(series.size());
    recordAfter = nowMicroseconds() + 3000000;
    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, [this] { update(); });
    timer_->start(40);
}

void Graph::setAnimated(bool animated)
{
    if (timer_ == nullptr) {
        return;
    }
    if (animated && !timer_->isActive()) {
        timer_->start(40);
    } else if (!animated) {
        timer_->stop();
    }
}

void Graph::setSeries(const QVector<GraphSeries> &value)
{
    series = value;
    currentUsage = QVector<std::optional<double>>(series.size());
}

void Graph::addSample(const QVector<std::optional<double>> &values)
{
    const qint64 now = nowMicroseconds();
    currentUsage = values;
    if (now >= recordAfter) {
        samples.append(qMakePair(now, values));
    }
    while (samples.size() > 2 && samples.at(1).first < now - 60000000) {
        samples.removeFirst();
    }
    update();
}

void Graph::setFixedSamples(const QVector<QPair<qint64, QVector<std::optional<double>>>> &values)
{
    samples = values;
    update();
}

double Graph::largestSample() const
{
    double largest = 0;
    for (const auto &sample : samples) {
        for (const auto &value : sample.second) {
            if (value && *value > largest) {
                largest = *value;
            }
        }
    }
    return largest;
}

double Graph::axisMaximum() const
{
    return 100.0;
}

QString Graph::formatTick(double value) const
{
    return QStringLiteral("%1%").arg(qRound(value));
}

QString Graph::formatAge(int seconds) const
{
    if (seconds == 60) {
        return sl::translate("1 min");
    }
    return sl::translate("%1 secs").arg(seconds);
}

double Graph::timeToX(double ageSeconds, double width) const
{
    return width * (1.0 - ageSeconds / span_);
}

void Graph::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const double maximum = std::max(0.000001, axisMaximum());
    const QRectF allocation = rect();
    const QFontMetrics metrics(font());
    const int labelHeight = metrics.height();

    QVector<int> ages;
    for (int step = divisions_; step >= 0; --step) {
        ages.append(span_ * step / divisions_);
    }
    double timeLabelWidth = 0;
    for (int i = 0; i < ages.size() - 1; ++i) {
        timeLabelWidth = std::max<double>(timeLabelWidth, metrics.horizontalAdvance(formatAge(ages.at(i))));
    }
    const double topMargin = labelHeight / 2.0 + 4;
    const double height = std::max(1.0, allocation.height() - topMargin - labelHeight - 16);

    int steps = tickOptions_.isEmpty() ? 2 : tickOptions_.last();
    for (int option : tickOptions_) {
        if (height / option >= 2.0 * labelHeight) {
            steps = option;
            break;
        }
    }
    QVector<double> ticks;
    double axisWidth = 0;
    for (int step = 0; step <= steps; ++step) {
        const double tick = maximum * step / steps;
        ticks.append(tick);
        axisWidth = std::max<double>(axisWidth, metrics.horizontalAdvance(formatTick(tick)));
    }

    GraphAlignment *align = alignment;
    GraphAlignment local;
    if (align == nullptr) {
        local.graphs.append(this);
        align = &local;
    }
    if (timeLabelWidth > align->timeLabelWidth || axisWidth > align->axisWidth) {
        align->timeLabelWidth = std::max(timeLabelWidth, align->timeLabelWidth);
        align->axisWidth = std::max(axisWidth, align->axisWidth);
        for (Graph *graph : align->graphs) {
            if (graph != this) {
                graph->update();
            }
        }
    }
    const double leftMargin = align->timeLabelWidth / 2.0 + 4;
    const double rightMargin = align->axisWidth + 16;
    plotMargins_ = qMakePair(qRound(leftMargin), qRound(rightMargin));
    const double width = std::max(1.0, allocation.width() - leftMargin - rightMargin);

    const QColor color = palette().color(QPalette::WindowText);
    painter.save();
    painter.translate(leftMargin, topMargin);

    QLinearGradient background(0, 0, 0, height);
    background.setColorAt(0, withAlpha(color, 0.04));
    background.setColorAt(1, withAlpha(color, 0.0));
    painter.fillRect(QRectF(0, 0, width, height), background);

    painter.setPen(QPen(withAlpha(color, 0.12), 1));
    for (double tick : ticks) {
        const double y = height * (1.0 - tick / maximum);
        painter.drawLine(QPointF(0, y), QPointF(width, y));
        if (tick == 0) {
            continue;
        }
        painter.setPen(color);
        painter.drawText(QRectF(width + 8, y - labelHeight / 2.0, rightMargin, labelHeight),
                         Qt::AlignLeft | Qt::AlignVCenter, formatTick(tick));
        painter.setPen(QPen(withAlpha(color, 0.12), 1));
    }

    for (int seconds : ages) {
        const double x = timeToX(seconds, width);
        painter.setPen(QPen(withAlpha(color, 0.12), 1));
        painter.drawLine(QPointF(x, 0), QPointF(x, height));
        if (seconds == 0) {
            continue;
        }
        const QString label = formatAge(seconds);
        const double labelWidth = metrics.horizontalAdvance(label);
        painter.setPen(color);
        painter.drawText(QRectF(x - labelWidth / 2.0, height + 8, labelWidth + 4, labelHeight),
                         Qt::AlignHCenter | Qt::AlignTop, label);
    }

    const qint64 now = nowMicroseconds();
    painter.save();
    painter.setClipRect(QRectF(0, 0, width, height));
    QVector<QPair<QPolygonF, QColor>> outlines;
    painter.setRenderHint(QPainter::Antialiasing);
    for (int index = 0; index < series.size(); ++index) {
        const QColor color = seriesColor(series.at(index));
        if (samples.isEmpty()) {
            break;
        }
        if (holdToNow_ && samples.last().second.value(index) == std::nullopt) {
            continue;
        }
        QVector<QVector<QPointF>> runs;
        runs.append(QVector<QPointF>());
        for (const auto &sample : samples) {
            const auto &value = sample.second.value(index);
            if (!value) {
                if (!runs.last().isEmpty()) {
                    runs.append(QVector<QPointF>());
                }
                continue;
            }
            runs.last().append(QPointF(timeToX((now - sample.first) / 1000000.0, width),
                                       height * (1.0 - std::min(*value, maximum) / maximum)));
        }
        if (holdToNow_ && !runs.last().isEmpty()) {
            runs.last().append(QPointF(width, runs.last().last().y()));
        }
        for (const QVector<QPointF> &points : runs) {
            if (points.isEmpty()) {
                continue;
            }
            QPolygonF fill;
            fill.append(QPointF(points.first().x(), height));
            for (const QPointF &point : points) {
                fill.append(point);
            }
            fill.append(QPointF(points.last().x(), height));
            QLinearGradient gradient(0, 0, 0, height);
            gradient.setColorAt(0, withAlpha(color, 0.20));
            gradient.setColorAt(1, withAlpha(color, 0.03));
            painter.setBrush(gradient);
            painter.setPen(Qt::NoPen);
            painter.drawPolygon(fill);
            QPolygonF line;
            for (const QPointF &point : points) {
                line.append(point);
            }
            outlines.append(qMakePair(line, color));
        }
    }
    for (const auto &outline : outlines) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(outline.second, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        if (outline.first.size() == 1) {
            painter.drawLine(outline.first.first(), outline.first.first());
        } else {
            painter.drawPolyline(outline.first);
        }
    }
    painter.restore();
    painter.restore();
}

CpuGraph::CpuGraph()
    : Graph(overallSeries())
{
    memory_ = readMemoryUsage();
    previous_ = readCpuTimes();
    tickOptions_ = {5, 2, 1};
    currentUsage = {0.0, std::nullopt, 0.0, 0.0};
}

void CpuGraph::refresh()
{
    const CpuTimes current = readCpuTimes();
    const qint64 difference = current.total - previous_.total;
    const double usage = difference == 0 ? 0.0
                                         : 100.0 * (1.0 - static_cast<double>(current.idle - previous_.idle) / difference);
    previous_ = current;
    memory_ = readMemoryUsage();
    memoryUsage = memory_;

    QVector<QPair<double, QString>> readings;
    const QDir drm(QStringLiteral("/sys/class/drm"));
    for (const QString &card : drm.entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name)) {
        if (!card.startsWith(QLatin1String("card"))) {
            continue;
        }
        bool isCard = false;
        card.mid(4).toInt(&isCard);
        if (!isCard) {
            continue;
        }
        const QString path = QFileInfo(QStringLiteral("/sys/class/drm/%1/device").arg(card)).canonicalFilePath();
        const QString driver =
            QFileInfo(QFileInfo(QStringLiteral("%1/driver").arg(path)).canonicalFilePath()).fileName();
        if (driver == QLatin1String("amdgpu")) {
            QString text;
            if (!readText(QStringLiteral("%1/gpu_busy_percent").arg(path), &text)) {
                continue;
            }
            bool ok = false;
            const double value = text.toDouble(&ok);
            if (ok && value >= 0 && value <= 100) {
                readings.append(qMakePair(value, gpuName(path)));
            }
        } else if (driver == QLatin1String("i915")) {
            QString text;
            if (!readText(QStringLiteral("/sys/class/drm/%1/power/rc6_residency_ms").arg(card), &text)) {
                continue;
            }
            bool ok = false;
            const qint64 residency = text.toLongLong(&ok);
            if (!ok) {
                continue;
            }
            const double now = nowMicroseconds() / 1000000.0;
            const auto previous = previousGpuRc6_.value(card);
            previousGpuRc6_.insert(card, qMakePair(now, residency));
            if (previous.first <= 0) {
                continue;
            }
            const double elapsed = (now - previous.first) * 1000.0;
            const qint64 sleep = residency - previous.second;
            if (elapsed > 0 && sleep >= 0 && sleep <= elapsed) {
                readings.append(qMakePair(100.0 * (elapsed - sleep) / elapsed, gpuName(path)));
            }
        }
    }
    if (Nvml *nvml = Nvml::instance()) {
        const QVector<QPair<double, QString>> nvmlReadings = nvml->usage();
        for (const auto &reading : nvmlReadings) {
            readings.append(reading);
        }
    }
    if (readings.isEmpty()) {
        gpuUsage = qMakePair(-1.0, QString());
    } else {
        QPair<double, QString> best = readings.first();
        for (const auto &reading : readings) {
            if (reading.first > best.first) {
                best = reading;
            }
        }
        gpuUsage = best;
    }

    const double memoryPercent =
        memory_.total > 0 ? 100.0 * memory_.used / memory_.total : 0.0;
    const double swapPercent =
        memory_.swapTotal > 0 ? 100.0 * memory_.swapUsed / memory_.swapTotal : 0.0;
    QVector<std::optional<double>> values;
    values.append(std::max(0.0, std::min(100.0, usage)));
    if (gpuUsage.first >= 0) {
        values.append(std::optional<double>(gpuUsage.first));
    } else {
        values.append(std::nullopt);
    }
    values.append(memoryPercent);
    values.append(swapPercent);
    addSample(values);
}

CoreGraph::CoreGraph()
{
    previousCores_ = readCoreTimes();
    coreNames_ = previousCores_.keys();
    std::sort(coreNames_.begin(), coreNames_.end(), [](const QString &a, const QString &b) {
        return a.mid(3).toInt() < b.mid(3).toInt();
    });
    QVector<GraphSeries> value;
    for (int index = 0; index < coreNames_.size(); ++index) {
        value.append({QStringLiteral("CPU%1").arg(coreNames_.at(index).mid(3).toInt() + 1),
                      QColor::fromHsvF(std::fmod(index * 0.61803398875, 1.0), 0.65, 0.75)});
    }
    setSeries(value);
    tickOptions_ = {5, 2, 1};
}

void CoreGraph::refresh()
{
    const QHash<QString, CpuTimes> current = readCoreTimes();
    QVector<std::optional<double>> values;
    for (const QString &name : coreNames_) {
        if (!current.contains(name) || !previousCores_.contains(name)) {
            values.append(std::nullopt);
            continue;
        }
        const CpuTimes now = current.value(name);
        const CpuTimes before = previousCores_.value(name);
        const qint64 delta = now.total - before.total;
        values.append(delta > 0
                          ? std::optional<double>(
                                std::max(0.0, std::min(100.0, 100.0 * (1.0 - static_cast<double>(now.idle - before.idle) / delta))))
                          : std::optional<double>(0.0));
    }
    previousCores_ = current;
    addSample(values);
}

RateGraph::RateGraph(const QVector<GraphSeries> &seriesValue, std::function<QVector<qint64>()> readCounters,
                     QWidget *parent)
    : Graph(seriesValue, parent)
    , readCounters_(std::move(readCounters))
{
    totals_ = readCounters_();
    previousTime_ = nowMicroseconds();
}

void RateGraph::refresh()
{
    const qint64 now = nowMicroseconds();
    const QVector<qint64> totals = readCounters_();
    const double seconds = std::max(0.000001, (now - previousTime_) / 1000000.0);
    QVector<std::optional<double>> rates;
    for (int index = 0; index < totals.size() && index < totals_.size(); ++index) {
        double rate = std::max<qint64>(0, totals.at(index) - totals_.at(index)) / seconds;
        if (rate < IDLE_RATE) {
            rate = 0;
        }
        rates.append(rate);
    }
    totals_ = totals;
    previousTime_ = now;
    addSample(rates);
}

double RateGraph::axisMaximum() const
{
    return niceMaximum(largestSample(), MINIMUM_RATE);
}

QString RateGraph::formatTick(double value) const
{
    return formatRate(value);
}

NetworkGraph::NetworkGraph()
    : RateGraph(networkSeries(), [] {
        qint64 received = 0;
        qint64 sent = 0;
        readNetworkBytes(received, sent);
        return QVector<qint64>{received, sent};
    })
{
}

DiskGraph::DiskGraph()
    : RateGraph(diskSeries(), [] {
        qint64 read = 0;
        qint64 written = 0;
        readDiskBytes(read, written);
        return QVector<qint64>{read, written};
    })
{
}

TemperatureGraph::TemperatureGraph()
{
    const auto chips = temperatureChips();
    for (const QString &kind : temperatureKinds()) {
        sensors_.insert(kind, {});
    }
    const QStringList directories = QDir(QStringLiteral("/sys/class/hwmon")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &chip : directories) {
        const QString directory = QStringLiteral("/sys/class/hwmon/") + chip;
        QString name;
        if (!readText(directory + QLatin1String("/name"), &name)) {
            continue;
        }
        const QStringList all = QDir(directory).entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name);
        QStringList inputs;
        QHash<QString, QString> labels;
        for (const QString &file : all) {
            if (file.startsWith(QLatin1String("temp")) && file.endsWith(QLatin1String("_input"))) {
                inputs.append(file);
                QString label;
                readText(directory + QLatin1Char('/') + file.left(file.size() - 5) + QLatin1String("label"), &label);
                labels.insert(file, label);
            }
        }
        if (inputs.isEmpty()) {
            continue;
        }
        for (const QString &kind : temperatureKinds()) {
            const auto kindChips = chips.value(kind);
            if (!kindChips.contains(name)) {
                continue;
            }
            QString chosen = inputs.first();
            for (const QString &label : kindChips.value(name)) {
                bool found = false;
                for (const QString &file : inputs) {
                    if (labels.value(file) == label) {
                        chosen = file;
                        found = true;
                        break;
                    }
                }
                if (found) {
                    break;
                }
            }
            sensors_[kind].append(directory + QLatin1Char('/') + chosen);
        }
    }

    nvml_ = sensors_.value(QStringLiteral("gpu")).isEmpty() ? Nvml::instance() : nullptr;
    QVector<GraphSeries> value;
    QVector<std::optional<double>> usage;
    for (const QString &kind : temperatureKinds()) {
        const auto reading = currentTemperature(kind);
        if (reading) {
            kinds_.append(kind);
            GraphSeries s{temperatureLabel(kind), temperatureColor(kind)};
            s.accent = (kind == QLatin1String("cpu"));
            value.append(s);
            usage.append(reading);
        }
    }
    setSeries(value);
    currentUsage = usage;
}

std::optional<double> TemperatureGraph::currentTemperature(const QString &kind) const
{
    std::optional<double> value = readTemperature(sensors_.value(kind));
    if (!value && kind == QLatin1String("gpu") && nvml_ != nullptr) {
        value = nvml_->temperature();
    }
    return value;
}

bool TemperatureGraph::available() const
{
    for (const auto &value : currentUsage) {
        if (value) {
            return true;
        }
    }
    return false;
}

void TemperatureGraph::refresh()
{
    QVector<std::optional<double>> usage;
    for (const QString &kind : kinds_) {
        usage.append(currentTemperature(kind));
    }
    addSample(usage);
}

QString TemperatureGraph::formatTick(double value) const
{
    return sl::translate("%1 °C").arg(qRound(value));
}

FanGraph::FanGraph()
{
    QStringList directories = QDir(QStringLiteral("/sys/class/hwmon")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name);
    std::sort(directories.begin(), directories.end(), [](const QString &a, const QString &b) {
        return a.mid(5).toInt() < b.mid(5).toInt();
    });
    for (const QString &chip : directories) {
        const QString directory = QStringLiteral("/sys/class/hwmon/") + chip;
        const QStringList all = QDir(directory).entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name);
        QStringList inputs;
        for (const QString &file : all) {
            if (file.startsWith(QLatin1String("fan")) && file.endsWith(QLatin1String("_input"))) {
                inputs.append(file);
            }
        }
        for (const QString &file : inputs) {
            QString label;
            readText(directory + QLatin1Char('/') + file.left(file.size() - 5) + QLatin1String("label"), &label);
            if (label.isEmpty()) {
                label = sl::translate("Fan %1").arg(fans_.size() + 1);
            }
            fans_.append(qMakePair(label, directory + QLatin1Char('/') + file));
        }
    }
    nvml_ = Nvml::instance();
    nvmlFans_ = nvml_ != nullptr ? nvml_->fans() : QVector<QPair<QString, std::optional<int>>>();
    QVector<GraphSeries> value;
    int index = 0;
    for (const auto &fan : fans_) {
        value.append({fan.first, QColor::fromHsvF(std::fmod(index * 0.61803398875 + 0.55, 1.0), 0.65, 0.75)});
        ++index;
    }
    for (const auto &fan : nvmlFans_) {
        value.append({fan.first, QColor::fromHsvF(std::fmod(index * 0.61803398875 + 0.55, 1.0), 0.65, 0.75)});
        ++index;
    }
    setSeries(value);
    QVector<std::optional<double>> usage;
    for (const auto &speed : currentSpeeds()) {
        if (speed) {
            usage.append(std::optional<double>(*speed));
        } else {
            usage.append(std::nullopt);
        }
    }
    currentUsage = usage;
}

QVector<std::optional<int>> FanGraph::currentSpeeds() const
{
    QVector<std::optional<int>> speeds = readFans(fans_);
    if (nvml_ != nullptr) {
        speeds += nvml_->fanSpeeds();
    }
    while (speeds.size() > series.size()) {
        speeds.removeLast();
    }
    while (speeds.size() < series.size()) {
        speeds.append(std::nullopt);
    }
    return speeds;
}

bool FanGraph::available() const
{
    return !fans_.isEmpty() || !nvmlFans_.isEmpty();
}

void FanGraph::refresh()
{
    const QVector<std::optional<int>> speeds = currentSpeeds();
    QVector<std::optional<double>> values;
    for (const auto &speed : speeds) {
        if (speed) {
            values.append(std::optional<double>(*speed));
        } else {
            values.append(std::nullopt);
        }
    }
    addSample(values);
}

double FanGraph::axisMaximum() const
{
    return niceMaximum(largestSample(), MINIMUM_SPEED);
}

QString FanGraph::formatTick(double value) const
{
    return sl::translate("%1 RPM").arg(qRound(value));
}
