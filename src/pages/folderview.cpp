#include "pages/folderview.h"

#include "format.h"
#include "platform.h"

#include <QAction>
#include <QColor>
#include <QDateTime>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMimeDatabase>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSortFilterProxyModel>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace {

enum Roles {
    SortRole = Qt::UserRole + 1,
    PathRole,
    IsFolderRole,
    ReadableRole,
    SizeRole,
    ShareRole,
};

enum Columns { COL_NAME, COL_SHARE, COL_SIZE, COL_MODIFIED };

class ShareDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRectF bar = option.rect.adjusted(4, 5, -4, -5);
        QPainterPath path;
        path.addRoundedRect(bar, 3, 3);
        QColor background = option.palette.color(QPalette::Mid);
        background.setAlpha(60);
        painter->fillPath(path, background);
        const int share = index.data(ShareRole).toInt();
        if (share > 0) {
            QRectF fill = bar;
            fill.setWidth(bar.width() * share / 100.0);
            painter->save();
            painter->setClipPath(path);
            painter->fillRect(fill, option.palette.color(QPalette::Highlight));
            painter->restore();
        }
        painter->restore();
    }
};

} // namespace

FolderView::FolderView(QWidget *parent, std::function<void(bool)> leave)
    : QWidget(parent)
    , leave_(std::move(leave))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(10);

    auto *header = new QWidget;
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(10);
    backButton_ = new QToolButton;
    backButton_->setIcon(sl::themedIcon(QStringLiteral("go-previous"), QStyle::SP_ArrowLeft));
    backButton_->setToolTip(sl::translate("Back to the overview"));
    backButton_->setAutoRaise(true);
    headerLayout->addWidget(backButton_, 0);

    crumbsScroll_ = new QScrollArea;
    crumbsScroll_->setFrameShape(QFrame::NoFrame);
    crumbsScroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    crumbsScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    crumbsScroll_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    crumbsWidget_ = new QWidget;
    crumbsLayout_ = new QHBoxLayout(crumbsWidget_);
    crumbsLayout_->setContentsMargins(0, 0, 0, 0);
    crumbsLayout_->setSpacing(0);
    crumbsScroll_->setWidget(crumbsWidget_);
    crumbsScroll_->setWidgetResizable(true);
    crumbsScroll_->setFixedHeight(32);
    headerLayout->addWidget(crumbsScroll_, 1);

    spinner_ = new QProgressBar;
    spinner_->setRange(0, 0);
    spinner_->setTextVisible(false);
    spinner_->setFixedSize(70, 6);
    spinner_->setVisible(false);
    headerLayout->addWidget(spinner_, 0);

    refreshButton_ = new QToolButton;
    refreshButton_->setIcon(sl::themedIcon(QStringLiteral("view-refresh"), QStyle::SP_BrowserReload));
    refreshButton_->setToolTip(sl::translate("Measure again"));
    refreshButton_->setAutoRaise(true);
    headerLayout->addWidget(refreshButton_, 0);
    layout->addWidget(header, 0);

    model_ = new QStandardItemModel(this);
    model_->setHorizontalHeaderLabels(
        {sl::translate("Name"), sl::translate("Share"), sl::translate("Size"), sl::translate("Modified")});

    proxy_ = new QSortFilterProxyModel(this);
    proxy_->setSortRole(SortRole);
    proxy_->setDynamicSortFilter(true);
    proxy_->setSourceModel(model_);

    view_ = new QTreeView;
    view_->setModel(proxy_);
    view_->setRootIsDecorated(false);
    view_->setSortingEnabled(true);
    view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    view_->setSelectionBehavior(QAbstractItemView::SelectRows);
    // Rows are read-only. Otherwise the default DoubleClicked edit trigger
    // opens an inline editor instead of emitting activated() to enter folders.
    view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view_->setTextElideMode(Qt::ElideMiddle);
    view_->setUniformRowHeights(true);
    view_->setContextMenuPolicy(Qt::CustomContextMenu);
    view_->header()->setStretchLastSection(false);
    view_->header()->setSectionResizeMode(COL_NAME, QHeaderView::Stretch);
    view_->header()->setSectionResizeMode(COL_SHARE, QHeaderView::Interactive);
    view_->header()->setSectionResizeMode(COL_SIZE, QHeaderView::Interactive);
    view_->header()->setSectionResizeMode(COL_MODIFIED, QHeaderView::Interactive);
    view_->header()->resizeSection(COL_SHARE, 130);
    view_->header()->resizeSection(COL_SIZE, 90);
    view_->header()->resizeSection(COL_MODIFIED, 100);
    view_->setItemDelegateForColumn(COL_SHARE, new ShareDelegate(this));
    view_->sortByColumn(COL_SIZE, Qt::DescendingOrder);
    layout->addWidget(view_, 1);

    note_ = new QLabel;
    note_->setWordWrap(true);
    note_->setStyleSheet(QStringLiteral("color: palette(mid);"));
    note_->setVisible(false);
    layout->addWidget(note_, 0);

    auto *bar = new QWidget;
    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(0, 0, 0, 0);
    barLayout->setSpacing(10);
    summary_ = new QLabel;
    summary_->setStyleSheet(QStringLiteral("color: palette(mid);"));
    barLayout->addWidget(summary_, 1);
    showButton_ = new QPushButton(sl::translate("Show in File Manager"));
    showButton_->setEnabled(false);
    barLayout->addWidget(showButton_, 0);
    trashButton_ = new QPushButton(sl::translate("Move to Trash"));
    trashButton_->setEnabled(false);
    barLayout->addWidget(trashButton_, 0);
    layout->addWidget(bar, 0);

    connect(backButton_, &QToolButton::clicked, this, &FolderView::goBack);
    connect(refreshButton_, &QToolButton::clicked, this, [this] { open(path_); });
    connect(view_, &QTreeView::activated, this, &FolderView::activate);
    connect(view_, &QTreeView::customContextMenuRequested, this, &FolderView::showContextMenu);
    connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this] { updateSummary(); });
    connect(trashButton_, &QPushButton::clicked, this, &FolderView::trash);
    connect(showButton_, &QPushButton::clicked, this, &FolderView::showInFileManager);

    view_->installEventFilter(this);
    view_->viewport()->installEventFilter(this);
}

FolderView::~FolderView()
{
    stop();
}

void FolderView::start(const QString &path, bool showHidden, const QHash<QString, qint64> &excluded)
{
    showHidden_ = showHidden;
    excluded_.clear();
    for (auto it = excluded.constBegin(); it != excluded.constEnd(); ++it) {
        const QString real = QFileInfo(it.key()).canonicalFilePath();
        excluded_.insert(real.isEmpty() ? it.key() : real, it.value());
    }
    changed_ = false;
    open(path);
}

void FolderView::open(const QString &path)
{
    QString normalized = path;
    while (normalized.size() > 1 && normalized.endsWith(QLatin1Char('/'))) {
        normalized.chop(1);
    }
    path_ = normalized;
    pinned_ = true;
    if (scanner_ != nullptr) {
        scanner_->stop();
        scanner_->deleteLater();
        scanner_ = nullptr;
    }
    model_->removeRows(0, model_->rowCount());
    total_ = 0;
    note_->setVisible(false);
    spinner_->setVisible(true);
    buildCrumbs();
    updateSummary();
    scanner_ = new FolderScanner(path_, this);
    connect(scanner_, &FolderScanner::entriesReady, this, &FolderView::onEntries);
    connect(scanner_, &FolderScanner::done, this, &FolderView::onDone);
    scanner_->start();
}

void FolderView::stop()
{
    if (scanner_ != nullptr) {
        scanner_->stop();
    }
}

void FolderView::goBack()
{
    stop();
    if (leave_) {
        leave_(changed_);
    }
}

void FolderView::buildCrumbs()
{
    while (QLayoutItem *item = crumbsLayout_->takeAt(0)) {
        if (item->widget() != nullptr) {
            item->widget()->deleteLater();
        }
        delete item;
    }
    const QString home = QDir::homePath();
    QVector<QPair<QString, QString>> parts;
    if (path_ == home || path_.startsWith(home + QLatin1Char('/'))) {
        parts.append(qMakePair(sl::translate("Home"), home));
        QString built = home;
        const QStringList names = path_.mid(home.size()).split(QLatin1Char('/'), Qt::SkipEmptyParts);
        for (const QString &name : names) {
            built += QLatin1Char('/') + name;
            parts.append(qMakePair(name, built));
        }
    } else {
        parts.append(qMakePair(sl::translate("File System"), QStringLiteral("/")));
        QString built;
        const QStringList names = path_.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        for (const QString &name : names) {
            built += QLatin1Char('/') + name;
            parts.append(qMakePair(name, built));
        }
    }
    for (const auto &part : parts) {
        auto *button = new QPushButton(part.first);
        button->setFlat(true);
        button->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        // Breeze pads flat push buttons out to a wide minimum (about 80px), so
        // short segments such as "var" end up as pills far wider than their
        // label. Size each segment to its text so the hover highlight hugs it.
        const int textWidth = crumbsWidget_->fontMetrics().horizontalAdvance(part.first);
        button->setFixedWidth(textWidth + 20);
        const QString path = part.second;
        connect(button, &QPushButton::clicked, this, [this, path] { open(path); });
        crumbsLayout_->addWidget(button);
        // FolderView is already visible when start() builds these dynamically.
        button->show();
    }
    crumbsLayout_->addStretch(1);
    QTimer::singleShot(0, this, [this] {
        QScrollBar *bar = crumbsScroll_->horizontalScrollBar();
        bar->setValue(bar->maximum());
    });
}

QIcon FolderView::iconFor(const FolderEntry &entry)
{
    if (entry.isFolder) {
        return sl::themedIcon(QStringLiteral("folder"), QStyle::SP_DirIcon);
    }
    QString key = QFileInfo(entry.name).suffix().toLower();
    if (key.isEmpty()) {
        key = entry.name;
    }
    const auto known = icons_.constFind(key);
    if (known != icons_.constEnd()) {
        return known.value();
    }
    QMimeDatabase database;
    const QString iconName =
        database.mimeTypeForFile(entry.path, QMimeDatabase::MatchExtension).iconName();
    QIcon icon = QIcon::fromTheme(iconName, sl::themedIcon(QStringLiteral("text-x-generic"), QStyle::SP_FileIcon));
    icons_.insert(key, icon);
    return icon;
}

void FolderView::onEntries(const QVector<FolderEntry> &entries)
{
    for (const FolderEntry &entry : entries) {
        if (entry.name.startsWith(QLatin1Char('.')) && !showHidden_) {
            continue;
        }
        qint64 size = entry.size;
        if (!excluded_.isEmpty()) {
            QString real = QFileInfo(entry.path).canonicalFilePath();
            if (real.isEmpty()) {
                real = entry.path;
            }
            bool skip = false;
            for (auto it = excluded_.constBegin(); it != excluded_.constEnd(); ++it) {
                if (real == it.key() || real.startsWith(it.key() + QLatin1Char('/'))) {
                    skip = true;
                    break;
                }
            }
            if (skip) {
                continue;
            }
            qint64 held = 0;
            for (auto it = excluded_.constBegin(); it != excluded_.constEnd(); ++it) {
                if (it.key().startsWith(real + QLatin1Char('/'))) {
                    held += std::max<qint64>(0, it.value());
                }
            }
            if (held > 0 && size > 0) {
                size = std::max<qint64>(0, size - held);
                if (size < 1024 * 1024) {
                    continue;
                }
            }
        }

        const bool readable = entry.readable;
        auto *name = new QStandardItem(entry.name);
        name->setIcon(iconFor(entry));
        name->setData(entry.name, SortRole);
        name->setData(entry.path, PathRole);
        name->setData(entry.isFolder, IsFolderRole);
        name->setData(readable, ReadableRole);
        name->setData(size, SizeRole);
        name->setToolTip(entry.path);
        QFont font = name->font();
        font.setItalic(!readable);
        name->setFont(font);
        auto *share = new QStandardItem;
        share->setData(0, ShareRole);
        share->setData(0, SortRole);
        auto *sizeItem = new QStandardItem;
        if (size >= 0) {
            sizeItem->setText(formatSize(size));
        } else {
            sizeItem->setText(sl::translate("Can't be read"));
            sizeItem->setForeground(palette().color(QPalette::Disabled, QPalette::Text));
            sizeItem->setFont(font);
        }
        sizeItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        sizeItem->setData(size, SortRole);
        auto *modified = new QStandardItem;
        if (entry.modified > 0) {
            const QDateTime date = QDateTime::fromSecsSinceEpoch(entry.modified);
            modified->setText(QLocale().toString(date.date(), QLocale::ShortFormat));
        }
        modified->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        modified->setData(entry.modified, SortRole);
        if (!readable) {
            modified->setForeground(palette().color(QPalette::Disabled, QPalette::Text));
        }
        model_->appendRow({name, share, sizeItem, modified});
        total_ += std::max<qint64>(0, size);
    }
    updateShares();
    updateSummary();
    if (pinned_) {
        view_->scrollToTop();
    }
}

void FolderView::onDone(qint64 total)
{
    spinner_->setVisible(false);
    if (total >= 0 && showHidden_ && excluded_.isEmpty()) {
        total_ = std::max(total_, total);
    }
    updateShares();
    view_->viewport()->update();
    updateSummary();
    if (pinned_) {
        view_->scrollToTop();
    }

    bool unreadable = false;
    for (int row = 0; row < model_->rowCount(); ++row) {
        if (!model_->item(row, COL_NAME)->data(ReadableRole).toBool()) {
            unreadable = true;
            break;
        }
    }
    if (model_->rowCount() == 0) {
        note_->setText(sl::translate("There is nothing in this folder."));
        note_->setVisible(true);
    } else if (unreadable) {
        note_->setText(sl::translate("Folders you can't read are left out of the sizes."));
        note_->setVisible(true);
    } else {
        note_->setVisible(false);
    }
}

void FolderView::updateShares()
{
    for (int row = 0; row < model_->rowCount(); ++row) {
        QStandardItem *name = model_->item(row, COL_NAME);
        QStandardItem *share = model_->item(row, COL_SHARE);
        const qint64 size = name->data(SizeRole).toLongLong();
        const int percent = (total_ > 0 && size > 0)
            ? std::min(100, static_cast<int>(100 * size / total_))
            : 0;
        share->setData(percent, ShareRole);
        share->setData(percent, SortRole);
    }
}

QStringList FolderView::selectedPaths() const
{
    QStringList paths;
    QModelIndexList rows = view_->selectionModel()->selectedRows(COL_NAME);
    std::sort(rows.begin(), rows.end(), [](const QModelIndex &a, const QModelIndex &b) {
        return a.row() < b.row();
    });
    for (const QModelIndex &index : rows) {
        paths.append(index.data(PathRole).toString());
    }
    return paths;
}

qint64 FolderView::selectedSize() const
{
    qint64 size = 0;
    const QModelIndexList rows = view_->selectionModel()->selectedRows(COL_NAME);
    for (const QModelIndex &index : rows) {
        size += std::max<qint64>(0, index.data(SizeRole).toLongLong());
    }
    return size;
}

void FolderView::updateSummary()
{
    const QModelIndexList rows = view_->selectionModel()->selectedRows(COL_NAME);
    if (!rows.isEmpty()) {
        summary_->setText(sl::translateN("%1 selected, %2", "%1 selected, %2", rows.size())
                              .arg(rows.size())
                              .arg(formatSize(selectedSize())));
        showButton_->setEnabled(rows.size() == 1);
        trashButton_->setEnabled(true);
    } else {
        summary_->setText(sl::translateN("%1 item, %2", "%1 items, %2", model_->rowCount())
                              .arg(model_->rowCount())
                              .arg(formatSize(total_)));
        showButton_->setEnabled(false);
        trashButton_->setEnabled(false);
    }
}

void FolderView::trash()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty()) {
        return;
    }
    const QString question = paths.size() == 1
        ? sl::translate("Move \"%1\" to the trash?").arg(QFileInfo(paths.first()).fileName())
        : sl::translateN("Move %1 item to the trash?", "Move %1 items to the trash?", paths.size())
              .arg(paths.size());
    const QString warning = sl::translate("%1 will be freed when the trash is emptied.")
                                .arg(formatSize(selectedSize()));
    if (sl::askYesNo(this, question + QLatin1String("\n\n") + warning, sl::translate("Move to Trash"),
                     sl::translate("Move to Trash"), sl::translate("Cancel"), true)) {
        removePaths(paths, [](const QStringList &values) { return ::moveToTrash(values); },
                    sl::translate("Could not move it to the trash"));
    }
}

void FolderView::confirmDelete()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty()) {
        return;
    }
    const QString question = paths.size() == 1
        ? sl::translate("Permanently delete \"%1\"?").arg(QFileInfo(paths.first()).fileName())
        : sl::translateN("Permanently delete %1 item?", "Permanently delete %1 items?", paths.size())
              .arg(paths.size());
    const QString warning =
        sl::translate("%1 will be freed. This can't be undone.").arg(formatSize(selectedSize()));
    if (sl::askYesNo(this, question + QLatin1String("\n\n") + warning, sl::translate("Delete"),
                     sl::translate("Delete"), sl::translate("Cancel"), true)) {
        removePaths(paths, [](const QStringList &values) { return ::deletePaths(values); },
                    sl::translate("Could not delete it"));
    }
}

void FolderView::removePaths(const QStringList &paths,
                             const std::function<QVector<DeleteFailure>(const QStringList &)> &action,
                             const QString &errorTitle)
{
    const QVector<DeleteFailure> failures = action(paths);
    QStringList failed;
    for (const DeleteFailure &failure : failures) {
        failed.append(failure.path);
    }
    for (int row = model_->rowCount() - 1; row >= 0; --row) {
        QStandardItem *name = model_->item(row, COL_NAME);
        const QString path = name->data(PathRole).toString();
        if (!paths.contains(path) || failed.contains(path)) {
            continue;
        }
        total_ = std::max<qint64>(0, total_ - std::max<qint64>(0, name->data(SizeRole).toLongLong()));
        model_->removeRow(row);
        changed_ = true;
    }
    updateShares();
    updateSummary();
    if (!failures.isEmpty()) {
        QStringList details;
        for (const DeleteFailure &failure : failures) {
            details.append(QFileInfo(failure.path).fileName() + QStringLiteral(": ") + failure.message);
        }
        sl::showError(this, details.join(QLatin1Char('\n')), errorTitle);
    }
}

void FolderView::showInFileManager()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty()) {
        return;
    }
    QStringList uris;
    for (const QString &path : paths) {
        uris.append(QUrl::fromLocalFile(path).toString());
    }
    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("/org/freedesktop/FileManager1"),
        QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("ShowItems"));
    call << uris << QString();
    const QDBusMessage reply = QDBusConnection::sessionBus().call(call, QDBus::Block, 5000);
    if (reply.type() != QDBusMessage::ReplyMessage) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(paths.first()).absolutePath()));
    }
}

void FolderView::showContextMenu(const QPoint &position)
{
    const QModelIndex index = view_->indexAt(position);
    if (index.isValid() && !view_->selectionModel()->isSelected(index)) {
        view_->setCurrentIndex(index);
    }
    QMenu menu(this);
    QAction *trashAction = menu.addAction(sl::translate("Move to Trash"));
    QAction *deleteAction = menu.addAction(sl::translate("Delete"));
    QAction *chosen = menu.exec(view_->viewport()->mapToGlobal(position));
    if (chosen == trashAction) {
        trash();
    } else if (chosen == deleteAction) {
        confirmDelete();
    }
}

void FolderView::activate(const QModelIndex &index)
{
    if (!index.isValid()) {
        return;
    }
    const QModelIndex source = proxy_->mapToSource(index);
    QStandardItem *name = model_->item(source.row(), COL_NAME);
    if (name->data(IsFolderRole).toBool() && name->data(ReadableRole).toBool()) {
        open(name->data(PathRole).toString());
    }
}

bool FolderView::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == view_ || watched == view_->viewport()) {
        if (event->type() == QEvent::Wheel || event->type() == QEvent::MouseButtonPress) {
            pinned_ = false;
        }
    }
    if (watched == view_ && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Backspace && path_ != QLatin1String("/") && !path_.isEmpty()) {
            const QString parent = QFileInfo(path_).absolutePath();
            if (!parent.isEmpty()) {
                open(parent);
            }
            return true;
        }
        if (key->key() == Qt::Key_Delete && trashButton_->isEnabled()) {
            if (key->modifiers() & Qt::ShiftModifier) {
                confirmDelete();
            } else {
                trash();
            }
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
