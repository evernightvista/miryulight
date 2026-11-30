#include "pages/storagepage.h"

#include "format.h"
#include "pages/folderview.h"

#include <QComboBox>
#include <QDir>
#include <QEnterEvent>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>

#include <sys/stat.h>

#include <algorithm>

namespace {

const char *FOLDER_COLORS[] = {"#4E79A7", "#F28E2B", "#59A14F", "#B07AA1", "#E15759", "#76B7B2",
                               "#EDC948", "#9C755F", "#FF9DA7", "#6B6ECF", "#8CA252", "#7B4173"};
constexpr int FOLDER_COLOR_COUNT = 12;
constexpr int FOLDERS_SHOWN = 8;

} // namespace

class ShareBar : public QWidget
{
public:
    explicit ShareBar(int height, QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setFixedHeight(height);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setParts(const QVector<QPair<double, QColor>> &parts)
    {
        parts_ = parts;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const double height = this->height();
        const double width = this->width();
        const double radius = std::min(4.0, height / 2.0);
        QPainterPath path;
        path.addRoundedRect(QRectF(0, 0, width, height), radius, radius);
        painter.fillPath(path, QColor(128, 128, 128, 26));
        painter.save();
        painter.setClipPath(path);
        double x = 0;
        for (const auto &part : parts_) {
            const double amount = std::max(0.0, part.first) * width;
            if (amount >= 0.5) {
                painter.fillRect(QRectF(x, 0, std::max(0.0, amount - 1), height), part.second);
            }
            x += amount;
        }
        painter.restore();
    }

private:
    QVector<QPair<double, QColor>> parts_;
};

class ChunkRow : public QWidget
{
public:
    ChunkRow(const QIcon &icon, const QString &name, ShareBar *bar, const QString &amount,
             std::function<void()> clicked, QWidget *parent = nullptr)
        : QWidget(parent)
        , clicked_(std::move(clicked))
    {
        setObjectName(QStringLiteral("chunkRow"));
        setAttribute(Qt::WA_Hover);
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(8, 8, 8, 8);
        layout->setSpacing(12);
        auto *iconLabel = new QLabel;
        iconLabel->setPixmap(icon.pixmap(20, 20));
        layout->addWidget(iconLabel, 0);
        auto *nameLabel = new QLabel(name);
        layout->addWidget(nameLabel, 1);
        bar->setFixedWidth(150);
        layout->addWidget(bar, 0);
        auto *amountLabel = new QLabel(amount);
        amountLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        amountLabel->setMinimumWidth(80);
        layout->addWidget(amountLabel, 0);
    }

protected:
    void enterEvent(QEnterEvent *) override
    {
        hovered_ = true;
        update();
    }

    void leaveEvent(QEvent *) override
    {
        hovered_ = false;
        update();
    }

    void paintEvent(QPaintEvent *) override
    {
        if (!hovered_) {
            return;
        }
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QColor background = sl::accentColor();
        background.setAlphaF(0.10);
        painter.setPen(Qt::NoPen);
        painter.setBrush(background);
        painter.drawRoundedRect(rect(), 6, 6);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && clicked_) {
            clicked_();
        }
    }

private:
    bool hovered_ = false;
    std::function<void()> clicked_;
};

StoragePage::StoragePage(sl::Settings *settings, QWidget *parent)
    : QWidget(parent)
    , settings_(settings)
{
    home_ = QDir::homePath();

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    stack_ = new QStackedWidget;
    layout->addWidget(stack_);

    auto *scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    overview_ = new QWidget;
    auto *page = new QVBoxLayout(overview_);
    page->setContentsMargins(10, 10, 10, 10);
    page->setSpacing(12);
    scroll->setWidget(overview_);
    stack_->addWidget(scroll);

    auto *top = new QWidget;
    auto *topLayout = new QHBoxLayout(top);
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(12);
    driveCombo_ = new QComboBox;
    topLayout->addWidget(driveCombo_, 0);
    spinner_ = new QProgressBar;
    spinner_->setRange(0, 0);
    spinner_->setTextVisible(false);
    spinner_->setFixedSize(80, 6);
    spinner_->setVisible(false);
    topLayout->addWidget(spinner_, 0);
    status_ = new QLabel;
    status_->setStyleSheet(QStringLiteral("color: palette(mid);"));
    topLayout->addWidget(status_, 1);
    refreshButton_ = new QToolButton;
    refreshButton_->setIcon(sl::themedIcon(QStringLiteral("view-refresh"), QStyle::SP_BrowserReload));
    refreshButton_->setToolTip(sl::translate("Measure again"));
    refreshButton_->setAutoRaise(true);
    topLayout->addWidget(refreshButton_, 0);
    page->addWidget(top, 0);

    auto *numbers = new QWidget;
    auto *numbersLayout = new QHBoxLayout(numbers);
    numbersLayout->setContentsMargins(0, 0, 0, 0);
    usedLabel_ = new QLabel;
    usedLabel_->setTextFormat(Qt::RichText);
    numbersLayout->addWidget(usedLabel_, 1);
    freeLabel_ = new QLabel;
    freeLabel_->setStyleSheet(QStringLiteral("color: palette(mid);"));
    numbersLayout->addWidget(freeLabel_, 0);
    page->addWidget(numbers, 0);

    bar_ = new ShareBar(22);
    page->addWidget(bar_, 0);

    auto *listWidget = new QWidget;
    listLayout_ = new QVBoxLayout(listWidget);
    listLayout_->setContentsMargins(0, 0, 0, 0);
    listLayout_->setSpacing(0);
    page->addWidget(listWidget, 0);

    auto *bottom = new QWidget;
    auto *bottomLayout = new QHBoxLayout(bottom);
    bottomLayout->setContentsMargins(0, 0, 0, 0);
    bottomLayout->setSpacing(12);
    auto *cleanupWidget = new QWidget;
    cleanupLayout_ = new QHBoxLayout(cleanupWidget);
    cleanupLayout_->setContentsMargins(0, 0, 0, 0);
    cleanupLayout_->setSpacing(12);
    bottomLayout->addWidget(cleanupWidget, 0);
    bottomLayout->addStretch(1);
    auto *exploreWidget = new QWidget;
    exploreLayout_ = new QHBoxLayout(exploreWidget);
    exploreLayout_->setContentsMargins(0, 0, 0, 0);
    exploreLayout_->setSpacing(12);
    bottomLayout->addWidget(exploreWidget, 0);
    page->addWidget(bottom, 0);

    note_ = new QLabel;
    note_->setWordWrap(true);
    note_->setStyleSheet(QStringLiteral("color: palette(mid);"));
    note_->setVisible(false);
    page->addWidget(note_, 0);
    page->addStretch(1);

    explorer_ = new FolderView(this, [this](bool changed) { leaveExplorer(changed); });
    stack_->addWidget(explorer_);

    connect(driveCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &StoragePage::onDriveChanged);
    connect(refreshButton_, &QToolButton::clicked, this, [this] { measure(true); });

    measurer_ = new Measurer(this);
    connect(measurer_, &Measurer::measured, this, &StoragePage::onMeasured);
}

StoragePage::~StoragePage()
{
    qDeleteAll(chunks_);
    qDeleteAll(rootChunks_);
    qDeleteAll(retired_);
    for (RootScan *scan : rootScans_) {
        if (scan->scanner != nullptr) {
            scan->scanner->stop();
            scan->scanner->deleteLater();
        }
        delete scan;
    }
}

void StoragePage::refresh()
{
    const QString chosen = drive_ ? drive_->mount : QString();
    drives_ = listDrives();
    driveCombo_->blockSignals(true);
    driveCombo_->clear();
    for (const Drive &drive : drives_) {
        driveCombo_->addItem(QStringLiteral("%1 (%2)").arg(drive.name, formatSize(drive.total)), drive.mount);
    }
    driveCombo_->setVisible(drives_.size() > 1);
    int index = -1;
    for (int i = 0; i < drives_.size(); ++i) {
        if (drives_.at(i).mount == chosen) {
            index = i;
            break;
        }
    }
    if (index < 0 && !drives_.isEmpty()) {
        index = 0;
    }
    driveCombo_->setCurrentIndex(index);
    driveCombo_->blockSignals(false);
    if (index >= 0) {
        drive_ = drives_.at(index);
        showDrive();
    } else {
        drive_.reset();
    }
    if (!measuredOnce_) {
        measuredOnce_ = true;
        measure();
    }
}

void StoragePage::onDriveChanged(int index)
{
    if (index < 0 || index >= drives_.size()) {
        return;
    }
    drive_ = drives_.at(index);
    showDrive();
}

void StoragePage::measure(bool force)
{
    if (force) {
        for (RootScan *scan : rootScans_) {
            if (scan->scanner != nullptr) {
                scan->scanner->stop();
                scan->scanner->deleteLater();
            }
            delete scan;
        }
        rootScans_.clear();
        qDeleteAll(rootChunks_);
        rootChunks_.clear();
        measurer_->stop();
        delete measurer_;
        measurer_ = new Measurer(this);
        connect(measurer_, &Measurer::measured, this, &StoragePage::onMeasured);
        sizes_.clear();
        measuring_.clear();
    }

    retired_ += chunks_;
    chunks_.clear();
    // Keep the previous chunks alive until the rows that reference them are gone.
    QTimer::singleShot(0, this, [this] {
        qDeleteAll(retired_);
        retired_.clear();
    });
    QStringList taken;
    const QVector<std::function<Chunk *()>> factories = {
        [] { return static_cast<Chunk *>(new Steam); },
        [] { return static_cast<Chunk *>(new Flatpak); },
        [] { return static_cast<Chunk *>(new Trash); },
        [] { return static_cast<Chunk *>(new Cache); },
        [] { return static_cast<Chunk *>(new Snapshots); },
        [] { return static_cast<Chunk *>(new Personal); },
        [] { return static_cast<Chunk *>(new SystemCache); },
        [] { return static_cast<Chunk *>(new Logs); },
        [] { return static_cast<Chunk *>(new Swap); },
        [] { return static_cast<Chunk *>(new TempFiles); },
        [] { return static_cast<Chunk *>(new Hidden); },
    };
    for (const auto &factory : factories) {
        Chunk *chunk = factory();
        const QStringList found = chunk->detect(taken);
        for (const QString &path : found) {
            taken.append(path);
        }
        chunk->paths = existing(found);
        chunks_.append(chunk);
    }

    QStringList paths;
    for (Chunk *chunk : chunks_) {
        paths += chunk->paths;
    }
    if (QFileInfo(home_).isDir()) {
        paths.append(home_);
    }
    for (const QString &path : QStringList(paths)) {
        const QFileInfo info(path);
        if (info.isFile() && !info.isDir()) {
            struct stat stats;
            if (::lstat(QFile::encodeName(path).constData(), &stats) == 0) {
                sizes_.insert(path, static_cast<qint64>(stats.st_blocks) * 512);
            }
        }
    }
    measuring_.clear();
    QStringList toMeasure;
    for (const QString &path : paths) {
        if (!sizes_.contains(path)) {
            measuring_.insert(path);
            toMeasure.append(path);
        }
    }
    std::sort(toMeasure.begin(), toMeasure.end());
    measurer_->measure(toMeasure);
    showDrive();
}

void StoragePage::onMeasured(const QString &path, qint64 size)
{
    measuring_.remove(path);
    if (size >= 0) {
        sizes_.insert(path, size);
    }
    showDrive();
}

QPair<QHash<QString, qint64>, std::optional<qint64>> StoragePage::attributed() const
{
    QHash<QString, qint64> shown;
    qint64 underHome = 0;
    if (!drive_) {
        return {shown, std::nullopt};
    }
    const QVector<Mount> mounts = readMounts();
    for (Chunk *chunk : chunks_) {
        qint64 total = 0;
        for (const QString &path : chunk->paths) {
            const auto size = sizes_.constFind(path);
            const auto chunkDrive = driveForPath(path, mounts);
            if (size != sizes_.constEnd() && chunkDrive && chunkDrive->mount == drive_->mount) {
                total += size.value();
                if (path.startsWith(home_ + QLatin1Char('/'))) {
                    underHome += size.value();
                }
            }
        }
        if (total > 0) {
            shown.insert(chunk->key, total);
        }
    }
    const auto homeDrive = driveForPath(home_, mounts);
    std::optional<qint64> homeOther;
    const auto homeTotal = sizes_.constFind(home_);
    if (homeTotal != sizes_.constEnd() && homeDrive && homeDrive->mount == drive_->mount) {
        homeOther = std::max<qint64>(0, homeTotal.value() - underHome);
    }
    return {shown, homeOther};
}

std::optional<Drive> StoragePage::driveForPath(const QString &path, const QVector<Mount> &mounts) const
{
    QString real = QFileInfo(path).canonicalFilePath();
    if (real.isEmpty()) {
        real = path;
    }
    // A path belongs to the drive with the longest mount point that starts it.
    const Drive *best = nullptr;
    for (const Drive &drive : drives_) {
        const QString prefix = drive.mount.endsWith(QLatin1Char('/')) ? drive.mount
                                                                     : drive.mount + QLatin1Char('/');
        if (real == drive.mount || real.startsWith(prefix)) {
            if (best == nullptr || drive.mount.size() > best->mount.size()) {
                best = &drive;
            }
        }
    }
    if (best != nullptr) {
        return *best;
    }
    const Mount *mount = mountOf(path, mounts);
    if (mount == nullptr) {
        return std::nullopt;
    }
    for (const Drive &drive : drives_) {
        if (drive.device == mount->device) {
            return drive;
        }
    }
    return std::nullopt;
}

QStringList StoragePage::pathsHere(Chunk *chunk) const
{
    if (!drive_) {
        return {};
    }
    const QVector<Mount> mounts = readMounts();
    QStringList here;
    for (const QString &path : chunk->paths) {
        const auto chunkDrive = driveForPath(path, mounts);
        if (chunkDrive && chunkDrive->mount == drive_->mount) {
            here.append(path);
        }
    }
    return here;
}

QVector<QPair<Chunk *, qint64>> StoragePage::driveFolders(const Drive &drive, const QStringList &taken,
                                                          bool *scanning)
{
    RootScan *scan = rootScans_.value(drive.mount);
    if (scan == nullptr) {
        scan = new RootScan;
        auto *scanner = new FolderScanner(drive.mount, this);
        scan->scanner = scanner;
        rootScans_.insert(drive.mount, scan);
        connect(scanner, &FolderScanner::entriesReady, this,
                [this, scan](const QVector<FolderEntry> &entries) { onRootEntries(scan, entries); });
        connect(scanner, &FolderScanner::done, this,
                [this, scan](qint64 total) { onRootDone(scan, total); });
        scanner->start();
    }

    QVector<FolderEntry> biggest;
    for (const FolderEntry &entry : scan->entries) {
        if (entry.size <= 0) {
            continue;
        }
        QString real = QFileInfo(entry.path).canonicalFilePath();
        if (real.isEmpty()) {
            real = entry.path;
        }
        bool skip = false;
        for (const QString &path : taken) {
            if (real == path || real.startsWith(path + QLatin1Char('/'))
                || path.startsWith(real + QLatin1Char('/'))) {
                skip = true;
                break;
            }
        }
        if (!skip) {
            biggest.append(entry);
        }
    }
    std::sort(biggest.begin(), biggest.end(),
              [](const FolderEntry &a, const FolderEntry &b) { return a.size > b.size; });
    if (biggest.size() > FOLDERS_SHOWN) {
        biggest.resize(FOLDERS_SHOWN);
    }
    QVector<QPair<Chunk *, qint64>> entries;
    for (const FolderEntry &entry : biggest) {
        auto *folder = new Folder(entry.path, entry.name, entry.isFolder);
        rootChunks_.append(folder);
        entries.append(qMakePair(static_cast<Chunk *>(folder), entry.size));
    }
    *scanning = !scan->done;
    return entries;
}

void StoragePage::showDrive()
{
    if (!drive_) {
        return;
    }
    const Drive drive = *drive_;
    usedLabel_->setText(QStringLiteral("<b>%1</b> %2")
                            .arg(formatSize(drive.used).toHtmlEscaped(),
                                 sl::translate("used of %1").arg(formatSize(drive.total)).toHtmlEscaped()));
    freeLabel_->setText(sl::translate("%1 free").arg(formatSize(drive.free)));
    const qint64 reserved = std::max<qint64>(0, drive.total - drive.used - drive.free);
    freeLabel_->setToolTip(
        reserved > 0 ? sl::translate("%1 are kept by the file system for the system and can't be used.")
                           .arg(formatSize(reserved))
                     : QString());

    const auto attributedValues = attributed();
    const QHash<QString, qint64> shown = attributedValues.first;
    const std::optional<qint64> homeOther = attributedValues.second;
    QVector<QPair<Chunk *, qint64>> entries;
    for (Chunk *chunk : chunks_) {
        const auto size = shown.constFind(chunk->key);
        if (size != shown.constEnd()) {
            entries.append(qMakePair(chunk, size.value()));
        }
    }
    if (homeOther && *homeOther > 0) {
        for (Chunk *chunk : chunks_) {
            if (chunk->key == QLatin1String("hidden")) {
                entries.append(qMakePair(chunk, *homeOther));
                break;
            }
        }
    }
    std::sort(entries.begin(), entries.end(),
              [](const QPair<Chunk *, qint64> &a, const QPair<Chunk *, qint64> &b) {
                  return a.second > b.second;
              });

    const auto homeDrive = driveForPath(home_, readMounts());
    bool scanning = false;
    if (!homeDrive || homeDrive->mount != drive.mount) {
        QStringList taken;
        for (Chunk *chunk : chunks_) {
            for (const QString &path : chunk->paths) {
                taken.append(QFileInfo(path).canonicalFilePath());
            }
        }
        // Replace the root chunks from the previous pass, now that their rows are about to be rebuilt.
        qDeleteAll(rootChunks_);
        rootChunks_.clear();
        const QVector<QPair<Chunk *, qint64>> extra = driveFolders(drive, taken, &scanning);
        entries += extra;
        std::sort(entries.begin(), entries.end(),
                  [](const QPair<Chunk *, qint64> &a, const QPair<Chunk *, qint64> &b) {
                      return a.second > b.second;
                  });
    }

    QVector<QPair<Chunk *, qint64>> filtered;
    for (const auto &entry : entries) {
        if (entry.first->displaySize(entry.second, pathsHere(entry.first))) {
            filtered.append(entry);
        }
    }
    entries = filtered;

    for (int index = 0; index < entries.size(); ++index) {
        entries[index].first->color = QString::fromLatin1(FOLDER_COLORS[index % FOLDER_COLOR_COUNT]);
    }
    const qint64 known = [&entries] {
        qint64 total = 0;
        for (const auto &entry : entries) {
            total += entry.second;
        }
        return total;
    }();
    const bool busy = !measuring_.isEmpty() || scanning;
    std::optional<qint64> rest;
    if (!busy) {
        rest = std::max<qint64>(0, drive.used - known);
    }

    QVector<QPair<double, QColor>> parts;
    for (const auto &entry : entries) {
        parts.append(qMakePair(static_cast<double>(entry.second) / drive.total, rgbColor(entry.first->color)));
    }
    if (rest && *rest > 0) {
        parts.append(qMakePair(static_cast<double>(*rest) / drive.total, rgbColor(otherChunk_.color)));
    }
    bar_->setParts(parts);

    QVector<QPair<Chunk *, qint64>> listed = entries;
    if (rest && *rest > 0) {
        listed.append(qMakePair(static_cast<Chunk *>(&otherChunk_), *rest));
        std::sort(listed.begin(), listed.end(),
                  [](const QPair<Chunk *, qint64> &a, const QPair<Chunk *, qint64> &b) {
                      return a.second > b.second;
                  });
        QVector<QPair<Chunk *, qint64>> keep;
        for (const auto &entry : listed) {
            if (entry.first->displaySize(entry.second, pathsHere(entry.first))) {
                keep.append(entry);
            }
        }
        listed = keep;
    }
    for (Chunk *chunk : chunks_) {
        if (!chunk->alwaysListed) {
            continue;
        }
        bool already = false;
        for (const auto &entry : listed) {
            if (entry.first->key == chunk->key) {
                already = true;
                break;
            }
        }
        if (already) {
            continue;
        }
        const bool hasPathsOrHome = !pathsHere(chunk).isEmpty()
            || (homeDrive && homeDrive->mount == drive.mount);
        if (hasPathsOrHome) {
            listed.append(qMakePair(chunk, shown.value(chunk->key, 0)));
        }
    }

    showList(listed, drive);
    showExploreButtons(drive, readMounts());
    showCleanup();

    spinner_->setVisible(busy);
    status_->setText(busy ? sl::translate("Measuring…") : QString());
    if (entries.isEmpty() && !busy) {
        note_->setText(sl::translate("There is nothing on this drive."));
    } else {
        note_->setText(QString());
    }
    note_->setVisible(!note_->text().isEmpty());
}

void StoragePage::showList(const QVector<QPair<Chunk *, qint64>> &entries, const Drive &drive)
{
    Q_UNUSED(drive);
    while (QLayoutItem *item = listLayout_->takeAt(0)) {
        if (item->widget() != nullptr) {
            item->widget()->deleteLater();
        }
        delete item;
    }
    qint64 biggest = 1;
    for (const auto &entry : entries) {
        biggest = std::max(biggest, entry.second);
    }
    for (const auto &entry : entries) {
        Chunk *chunk = entry.first;
        const auto display = chunk->displaySize(entry.second, pathsHere(chunk));
        if (!display) {
            continue;
        }
        auto *bar = new ShareBar(8);
        bar->setParts({qMakePair(static_cast<double>(entry.second) / biggest, rgbColor(chunk->color))});
        QIcon icon = QIcon::fromTheme(chunk->icon,
                                      sl::themedIcon(QStringLiteral("folder"), QStyle::SP_DirIcon));
        auto *row = new ChunkRow(icon, chunk->name, bar, *display, [this, chunk] { chunk->click(this); });
        listLayout_->addWidget(row);
    }
    listLayout_->parentWidget()->setVisible(!entries.isEmpty());
}

void StoragePage::showCleanup()
{
    while (QLayoutItem *item = cleanupLayout_->takeAt(0)) {
        if (item->widget() != nullptr) {
            item->widget()->deleteLater();
        }
        delete item;
    }
    for (Chunk *chunk : chunks_) {
        const QStringList paths = pathsHere(chunk);
        qint64 total = 0;
        for (const QString &path : paths) {
            total += sizes_.value(path, 0);
        }
        const auto cleanup = chunk->cleanupAction(total, paths);
        if (!cleanup) {
            continue;
        }
        auto *button = new QPushButton(cleanup->label);
        connect(button, &QPushButton::clicked, this, [this, chunk, action = *cleanup] {
            const QString text = action.question + QLatin1String("\n\n") + action.warning;
            if (sl::askYesNo(this, text, action.label, action.button, sl::translate("Cancel"), true)) {
                clean(chunk, action);
            }
        });
        cleanupLayout_->addWidget(button);
    }
}

void StoragePage::clean(Chunk *chunk, const CleanupAction &action)
{
    const QStringList paths = chunk->paths;
    auto *watcher = new QFutureWatcher<int>(this);
    connect(watcher, &QFutureWatcher<int>::finished, this, [this, paths, watcher] {
        const int failures = watcher->result();
        watcher->deleteLater();
        for (const QString &path : paths) {
            sizes_.remove(path);
            measuring_.insert(path);
        }
        measurer_->measure(paths);
        showDrive();
        if (failures > 0) {
            sl::showWarning(this, sl::translate("Some files could not be deleted"),
                            sl::translate("Cleanup"));
        }
    });
    watcher->setFuture(QtConcurrent::run(action.action));
}

void StoragePage::showExploreButtons(const Drive &drive, const QVector<Mount> &mounts)
{
    while (QLayoutItem *item = exploreLayout_->takeAt(0)) {
        if (item->widget() != nullptr) {
            item->widget()->deleteLater();
        }
        delete item;
    }
    const auto homeDrive = driveForPath(home_, mounts);
    QVector<QPair<QString, QString>> entries;
    if (homeDrive && homeDrive->mount == drive.mount) {
        entries.append(qMakePair(sl::translate("Explore Home Folder…"), home_));
    }
    if (entries.isEmpty() || QFileInfo(drive.mount).canonicalFilePath() != QFileInfo(home_).canonicalFilePath()) {
        entries.append(qMakePair(drive.mount == QLatin1String("/") ? sl::translate("Explore File System…")
                                                                  : sl::translate("Explore Folders…"),
                                 drive.mount));
    }
    for (const auto &entry : entries) {
        auto *button = new QPushButton(entry.first);
        const QString path = entry.second;
        connect(button, &QPushButton::clicked, this, [this, path] { openFolder(path); });
        exploreLayout_->addWidget(button);
    }
}

void StoragePage::openFolder(const QString &path, bool showHidden, const QHash<QString, qint64> &excluded)
{
    explorer_->start(path, showHidden, excluded);
    stack_->setCurrentWidget(explorer_);
}

void StoragePage::leaveExplorer(bool changed)
{
    stack_->setCurrentIndex(0);
    if (changed) {
        measure(true);
    }
}

void StoragePage::showView(Chunk *chunk)
{
    ChunkView *view = views_.value(chunk->key);
    if (view == nullptr) {
        view = chunk->createView(this, [this] { leaveView(); });
        if (view == nullptr) {
            return;
        }
        views_.insert(chunk->key, view);
        stack_->addWidget(view);
    }
    view->load();
    stack_->setCurrentWidget(view);
}

void StoragePage::leaveView()
{
    stack_->setCurrentIndex(0);
}

void StoragePage::browse(Chunk *chunk, bool showHidden, const QStringList &excludePaths)
{
    QString folder = chunk->root;
    const QStringList here = pathsHere(chunk);
    if (folder.isEmpty() && !here.isEmpty()) {
        qint64 biggest = -1;
        for (const QString &path : here) {
            const qint64 size = sizes_.value(path, 0);
            if (size > biggest) {
                biggest = size;
                folder = path;
            }
        }
    }
    if (!folder.isEmpty()) {
        QHash<QString, qint64> excluded;
        for (const QString &path : existing(excludePaths)) {
            excluded.insert(path, sizes_.value(path, -1));
        }
        openFolder(folder, showHidden, excluded);
    }
}

void StoragePage::onRootEntries(RootScan *scan, const QVector<FolderEntry> &entries)
{
    scan->entries += entries;
    showDrive();
}

void StoragePage::onRootDone(RootScan *scan, qint64 total)
{
    Q_UNUSED(total);
    scan->done = true;
    showDrive();
}

void StoragePage::stop()
{
    measurer_->stop();
    for (RootScan *scan : rootScans_) {
        if (scan->scanner != nullptr) {
            scan->scanner->stop();
        }
    }
    explorer_->stop();
    for (ChunkView *view : views_) {
        view->stop();
    }
}
