#include "pages/resourcespage.h"

#include "format.h"
#include "platform.h"

#include <QFont>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QPainter>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <functional>

namespace {

class LineSwatch : public QWidget
{
public:
    explicit LineSwatch(const QColor &color, bool accent = false, QWidget *parent = nullptr)
        : QWidget(parent)
        , color_(color)
        , accent_(accent)
    {
        setFixedSize(20, 12);
        if (accent_) {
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

class GraphSection : public QWidget
{
public:
    GraphSection(const QString &title, QWidget *content, bool expanded,
                 std::function<void(bool)> changed, QWidget *parent = nullptr)
        : QWidget(parent)
        , content_(content)
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 8, 0, 0);
        layout->setSpacing(8);

        toggle_ = new QToolButton;
        toggle_->setText(title);
        toggle_->setCheckable(true);
        toggle_->setChecked(expanded);
        toggle_->setAutoRaise(true);
        toggle_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        toggle_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        QFont font = toggle_->font();
        font.setBold(true);
        toggle_->setFont(font);
        toggle_->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
        toggle_->setStyleSheet(QStringLiteral("QToolButton { text-align: left; }"));
        layout->addWidget(toggle_);

        layout->addWidget(content_);
        content_->setVisible(expanded);

        connect(toggle_, &QToolButton::toggled, this, [this, changed](bool checked) {
            toggle_->setArrowType(checked ? Qt::DownArrow : Qt::RightArrow);
            content_->setVisible(checked);
            if (changed) {
                changed(checked);
            }
        });
    }

private:
    QToolButton *toggle_ = nullptr;
    QWidget *content_ = nullptr;
};

} // namespace

ResourcesPage::ResourcesPage(sl::Settings *settings, QWidget *parent)
    : QScrollArea(parent)
    , settings_(settings)
{
    setFrameShape(QFrame::NoFrame);
    setWidgetResizable(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    cpuGraph_ = new CpuGraph;
    coreGraph_ = new CoreGraph;
    networkGraph_ = new NetworkGraph;
    diskGraph_ = new DiskGraph;

    graphs_ = {cpuGraph_, coreGraph_, networkGraph_, diskGraph_};
    for (Graph *graph : graphs_) {
        graph->alignment = &alignment_;
        alignment_.graphs.append(graph);
    }
    for (Graph *graph : graphs_) {
        if (graph != cpuGraph_) {
            graph->recordAfter = cpuGraph_->recordAfter;
        }
    }

    expanded_ = settings_->stringList(QStringLiteral("Resources"), QStringLiteral("expanded-graphs"),
                                      {QStringLiteral("overall"), QStringLiteral("cores"),
                                       QStringLiteral("network"), QStringLiteral("disk"),
                                       QStringLiteral("temperature"), QStringLiteral("fans")});

    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    pageLayout_ = layout;
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    {
        QVector<LegendEntry> entries;
        for (const GraphSeries &series : overallSeries()) {
            entries.append(LegendEntry{series.color, sl::translate("Collecting data…"), series.accent});
        }
        QWidget *legend = buildLegend(2, 24, entries, &legendLabels_);
        layout->addWidget(makeSection(QStringLiteral("overall"), sl::translate("Overall usage"), cpuGraph_,
                                      legend, expanded_.contains(QStringLiteral("overall"))));
    }
    {
        QVector<LegendEntry> entries;
        for (const GraphSeries &series : coreGraph_->series) {
            entries.append(LegendEntry{series.color, QStringLiteral("%1: —").arg(series.name), series.accent});
        }
        QWidget *legend = buildLegend(8, 16, entries, &coreLabels_);
        layout->addWidget(makeSection(QStringLiteral("cores"), sl::translate("CPU cores"), coreGraph_, legend,
                                      expanded_.contains(QStringLiteral("cores"))));
    }
    {
        QWidget *legend = makeRateLegend(networkSeries(),
                                         {{sl::translate("Receiving"), sl::translate("Total Received")},
                                          {sl::translate("Sending"), sl::translate("Total Sent")}},
                                         &networkLabels_);
        layout->addWidget(makeSection(QStringLiteral("network"), sl::translate("Network"), networkGraph_, legend,
                                      expanded_.contains(QStringLiteral("network"))));
    }
    {
        QWidget *legend = makeRateLegend(diskSeries(),
                                         {{sl::translate("Reading"), sl::translate("Total Read")},
                                          {sl::translate("Writing"), sl::translate("Total Written")}},
                                         &diskLabels_);
        layout->addWidget(makeSection(QStringLiteral("disk"), sl::translate("Disk"), diskGraph_, legend,
                                      expanded_.contains(QStringLiteral("disk"))));
    }
    layout->addStretch(1);
    setWidget(page);
}

void ResourcesPage::initializeSensors()
{
    if (sensorsInitialized_) {
        return;
    }
    sensorsInitialized_ = true;
    auto addGraph = [this](Graph *graph) {
        graph->alignment = &alignment_;
        alignment_.graphs.append(graph);
        graph->recordAfter = cpuGraph_->recordAfter;
        graph->setAnimated(active_);
        graphs_.append(graph);
    };

    // Sensor drivers and NVML can take seconds to answer on real hardware.
    // Probe them only after the basic window has reached the screen.
    temperatureGraph_ = new TemperatureGraph;
    if (temperatureGraph_->available()) {
        addGraph(temperatureGraph_);
        QVector<LegendEntry> entries;
        for (const GraphSeries &series : temperatureGraph_->series) {
            entries.append(LegendEntry{series.color, sl::translate("Collecting data…"), series.accent});
        }
        QWidget *legend = buildLegend(temperatureGraph_->series.size(), 24, entries, &temperatureLabels_);
        pageLayout_->insertWidget(pageLayout_->count() - 1,
                                  makeSection(QStringLiteral("temperature"), sl::translate("Temperature"),
                                              temperatureGraph_, legend,
                                              expanded_.contains(QStringLiteral("temperature"))));
    } else {
        delete temperatureGraph_;
        temperatureGraph_ = nullptr;
    }

    fanGraph_ = new FanGraph;
    if (fanGraph_->available()) {
        addGraph(fanGraph_);
        QVector<LegendEntry> entries;
        for (const GraphSeries &series : fanGraph_->series) {
            entries.append(LegendEntry{series.color, sl::translate("Collecting data…"), series.accent});
        }
        QWidget *legend = buildLegend(3, 24, entries, &fanLabels_);
        pageLayout_->insertWidget(pageLayout_->count() - 1,
                                  makeSection(QStringLiteral("fans"), sl::translate("Fan Speed"), fanGraph_, legend,
                                              expanded_.contains(QStringLiteral("fans"))));
    } else {
        delete fanGraph_;
        fanGraph_ = nullptr;
    }
}

QWidget *ResourcesPage::makeSection(const QString &key, const QString &title, Graph *graph, QWidget *legend,
                                    bool expanded)
{
    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    layout->addWidget(graph);
    layout->addWidget(legend);
    return new GraphSection(title, content, expanded,
                            [this, key](bool state) { saveExpanded(key, state); });
}

QWidget *ResourcesPage::makeRateLegend(const QVector<GraphSeries> &series,
                                       const QVector<QPair<QString, QString>> &names,
                                       QVector<QPair<QLabel *, QLabel *>> *labels)
{
    auto *legend = new QWidget;
    auto *grid = new QGridLayout(legend);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(24);
    grid->setVerticalSpacing(2);
    for (int index = 0; index < series.size() && index < names.size(); ++index) {
        auto *entry = new QWidget;
        auto *entryLayout = new QGridLayout(entry);
        entryLayout->setContentsMargins(0, 0, 0, 0);
        entryLayout->setHorizontalSpacing(12);
        entryLayout->setVerticalSpacing(2);
        entryLayout->addWidget(new LineSwatch(series.at(index).color, series.at(index).accent), 0, 0, 2, 1);
        entryLayout->addWidget(new QLabel(names.at(index).first), 0, 1);
        auto *rate = new QLabel;
        rate->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        entryLayout->addWidget(rate, 0, 2);
        entryLayout->addWidget(new QLabel(names.at(index).second), 1, 1);
        auto *total = new QLabel;
        total->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        entryLayout->addWidget(total, 1, 2);
        grid->addWidget(entry, index / 2, index % 2);
        if (labels != nullptr) {
            labels->append(qMakePair(rate, total));
        }
    }
    return legend;
}

void ResourcesPage::saveExpanded(const QString &key, bool expanded)
{
    QStringList list = settings_->stringList(QStringLiteral("Resources"), QStringLiteral("expanded-graphs"),
                                             {QStringLiteral("overall"), QStringLiteral("cores"),
                                              QStringLiteral("network"), QStringLiteral("disk"),
                                              QStringLiteral("temperature"), QStringLiteral("fans")});
    list.removeAll(key);
    if (expanded) {
        list.append(key);
    }
    settings_->setStringList(QStringLiteral("Resources"), QStringLiteral("expanded-graphs"), list);
}

void ResourcesPage::showRates(RateGraph *graph, const QVector<QPair<QLabel *, QLabel *>> &labels)
{
    const QVector<qint64> totals = graph->totals();
    for (int index = 0; index < labels.size() && index < graph->currentUsage.size(); ++index) {
        const double rate = graph->currentUsage.at(index).value_or(0);
        setLegendText(labels.at(index).first, formatRate(rate), formatRate(999900000));
        const qint64 total = index < totals.size() ? totals.at(index) : 0;
        setLegendText(labels.at(index).second, formatSize(total), formatSize(999900000000LL));
    }
}

void ResourcesPage::refresh()
{
    for (Graph *graph : graphs_) {
        graph->refresh();
    }

    QString widestCore;
    for (const GraphSeries &series : coreGraph_->series) {
        if (series.name.size() > widestCore.size()) {
            widestCore = series.name;
        }
    }
    for (int index = 0; index < coreLabels_.size() && index < coreGraph_->series.size(); ++index) {
        const QString name = coreGraph_->series.at(index).name;
        std::optional<double> value;
        if (index < coreGraph_->currentUsage.size()) {
            value = coreGraph_->currentUsage.at(index);
        }
        const QString text = value ? QStringLiteral("%1: %2%").arg(name).arg(qRound(*value))
                                   : QStringLiteral("%1: %2").arg(name, sl::translate("Offline"));
        setLegendText(coreLabels_.at(index), text, QStringLiteral("%1: 100%").arg(widestCore));
    }

    if (legendLabels_.size() >= 4 && cpuGraph_->currentUsage.size() >= 4) {
        const auto cpu = cpuGraph_->currentUsage.at(0).value_or(0);
        setLegendText(legendLabels_.at(0), QStringLiteral("%1: %2%").arg(sl::translate("CPU")).arg(qRound(cpu)),
                      QStringLiteral("%1: 100%").arg(sl::translate("CPU")));

        const auto gpu = cpuGraph_->currentUsage.at(1);
        if (gpu) {
            const QString gpuName = cpuGraph_->gpuUsage.second;
            setLegendText(legendLabels_.at(1),
                          QStringLiteral("%1: %2% (%3)").arg(sl::translate("GPU")).arg(qRound(*gpu)).arg(gpuName),
                          QStringLiteral("%1: 100% (%2)").arg(sl::translate("GPU"), gpuName));
        } else {
            setLegendText(legendLabels_.at(1),
                          QStringLiteral("%1: %2").arg(sl::translate("GPU"),
                                                       sl::translate("Usage unavailable from driver")));
        }

        const auto &memory = cpuGraph_->memoryUsage;
        const auto memoryPercent = cpuGraph_->currentUsage.at(2).value_or(0);
        setLegendText(legendLabels_.at(2),
                      QStringLiteral("%1: %2% (%3 / %4)")
                          .arg(sl::translate("Memory"))
                          .arg(qRound(memoryPercent))
                          .arg(formatSize(memory.used), formatSize(memory.total)),
                      QStringLiteral("%1: 100% (%2 / %3)")
                          .arg(sl::translate("Memory"), formatSize(memory.total), formatSize(memory.total)));
        if (memory.swapTotal > 0) {
            const auto swapPercent = cpuGraph_->currentUsage.at(3).value_or(0);
            setLegendText(legendLabels_.at(3),
                          QStringLiteral("%1: %2% (%3 / %4)")
                              .arg(sl::translate("Swap"))
                              .arg(qRound(swapPercent))
                              .arg(formatSize(memory.swapUsed), formatSize(memory.swapTotal)),
                          QStringLiteral("%1: 100% (%2 / %3)")
                              .arg(sl::translate("Swap"), formatSize(memory.swapTotal),
                                   formatSize(memory.swapTotal)));
        } else {
            setLegendText(legendLabels_.at(3),
                          QStringLiteral("%1: %2").arg(sl::translate("Swap"), sl::translate("Not configured")));
        }
    }

    for (int index = 0; index < temperatureLabels_.size() && index < temperatureGraph_->series.size(); ++index) {
        const QString name = temperatureGraph_->series.at(index).name;
        std::optional<double> value;
        if (index < temperatureGraph_->currentUsage.size()) {
            value = temperatureGraph_->currentUsage.at(index);
        }
        const QString text = value ? QStringLiteral("%1: %2 °C").arg(name).arg(qRound(*value))
                                   : QStringLiteral("%1: %2").arg(name, sl::translate("Unavailable"));
        setLegendText(temperatureLabels_.at(index), text,
                      QStringLiteral("%1: 100 °C").arg(name));
    }

    if (!fanLabels_.isEmpty()) {
        QString widest;
        for (const GraphSeries &series : fanGraph_->series) {
            if (series.name.size() > widest.size()) {
                widest = series.name;
            }
        }
        for (int index = 0; index < fanLabels_.size() && index < fanGraph_->series.size(); ++index) {
            const QString name = fanGraph_->series.at(index).name;
            std::optional<double> speed;
            if (index < fanGraph_->currentUsage.size()) {
                speed = fanGraph_->currentUsage.at(index);
            }
            const QString text = speed ? QStringLiteral("%1: %2 RPM").arg(name).arg(qRound(*speed))
                                       : QStringLiteral("%1: %2").arg(name, sl::translate("Unavailable"));
            setLegendText(fanLabels_.at(index), text, QStringLiteral("%1: 9999 RPM").arg(widest));
        }
    }

    showRates(networkGraph_, networkLabels_);
    showRates(diskGraph_, diskLabels_);
}

void ResourcesPage::setActive(bool active)
{
    active_ = active;
    for (Graph *graph : graphs_) {
        graph->setAnimated(active);
    }
}

void ResourcesPage::stop()
{
    setActive(false);
}
