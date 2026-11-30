#include "pages/steamview.h"

#include "disk.h"
#include "format.h"
#include "pages/storagepage.h"
#include "platform.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLocale>
#include <QPalette>
#include <QProgressBar>
#include <QRegularExpression>
#include <QSortFilterProxyModel>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>

namespace {

enum Roles {
    SortRole = Qt::UserRole + 1,
    KeyRole,
    SizeRole,
    PlayedRole,
    ToolRole,
    LeftoversRole,
};

const char *STEAM_FOLDERS[] = {"Steam Controller Configs", "Steamworks Shared"};
const char *TOOL_NAMES[] = {"Proton", "Steam Linux Runtime", "Steamworks Common Redistributables"};
const char *EXTRAS[] = {"compatdata", "shadercache", "workshop/content", "downloading"};
const QString LEFTOVERS = QStringLiteral("leftovers");

QString vdfValue(const QString &text, const QString &key)
{
    const QRegularExpression pattern(QStringLiteral("\"%1\"\\s+\"([^\"]*)\"").arg(QRegularExpression::escape(key)));
    const QRegularExpressionMatch match = pattern.match(text);
    return match.hasMatch() ? match.captured(1) : QString();
}

} // namespace

QStringList steamFolders()
{
    const QString home = QDir::homePath();
    const QString data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    QStringList roots;
    for (const QString &candidate : {data + QLatin1String("/Steam"), home + QLatin1String("/.steam/root"),
                                     home + QLatin1String("/.steam/steam")}) {
        const QString root = QFileInfo(candidate).canonicalFilePath();
        if (!root.isEmpty() && QFileInfo(root).isDir() && !roots.contains(root)) {
            roots.append(root);
        }
    }
    QStringList folders = roots;
    for (const QString &root : roots) {
        QFile file(root + QLatin1String("/steamapps/libraryfolders.vdf"));
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            continue;
        }
        const QString text = QString::fromUtf8(file.readAll());
        static const QRegularExpression pathPattern(QStringLiteral("\"path\"\\s+\"([^\"]+)\""));
        QRegularExpressionMatchIterator it = pathPattern.globalMatch(text);
        while (it.hasNext()) {
            const QString library = QFileInfo(it.next().captured(1)).canonicalFilePath();
            if (!library.isEmpty() && QFileInfo(library).isDir() && !folders.contains(library)) {
                folders.append(library);
            }
        }
    }
    return folders;
}

SteamView::SteamView(StoragePage *page, std::function<void()> leave)
    : ChunkView(page)
    , leave_(std::move(leave))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(10);

    auto *header = new QWidget;
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(10);
    auto *back = new QToolButton;
    back->setIcon(sl::themedIcon(QStringLiteral("go-previous"), QStyle::SP_ArrowLeft));
    back->setToolTip(sl::translate("Back"));
    back->setAutoRaise(true);
    headerLayout->addWidget(back, 0);
    auto *title = new QLabel(sl::translate("Steam games"));
    QFont font = title->font();
    font.setBold(true);
    title->setFont(font);
    headerLayout->addWidget(title, 1);
    spinner_ = new QProgressBar;
    spinner_->setRange(0, 0);
    spinner_->setTextVisible(false);
    spinner_->setFixedSize(70, 6);
    spinner_->setVisible(false);
    headerLayout->addWidget(spinner_, 0);
    auto *refresh = new QToolButton;
    refresh->setIcon(sl::themedIcon(QStringLiteral("view-refresh"), QStyle::SP_BrowserReload));
    refresh->setToolTip(sl::translate("Measure again"));
    refresh->setAutoRaise(true);
    headerLayout->addWidget(refresh, 0);
    layout->addWidget(header, 0);

    model_ = new QStandardItemModel(this);
    model_->setHorizontalHeaderLabels(
        {sl::translate("Name"), sl::translate("Drive"), sl::translate("Size"), sl::translate("Last played")});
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
    view_->setTextElideMode(Qt::ElideRight);
    view_->setUniformRowHeights(true);
    view_->header()->setStretchLastSection(false);
    view_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    view_->header()->setSectionResizeMode(1, QHeaderView::Interactive);
    view_->header()->setSectionResizeMode(2, QHeaderView::Interactive);
    view_->header()->setSectionResizeMode(3, QHeaderView::Interactive);
    view_->header()->resizeSection(1, 100);
    view_->header()->resizeSection(2, 90);
    view_->header()->resizeSection(3, 110);
    view_->sortByColumn(2, Qt::DescendingOrder);
    layout->addWidget(view_, 1);

    auto *bar = new QWidget;
    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(0, 0, 0, 0);
    summary_ = new QLabel;
    summary_->setStyleSheet(QStringLiteral("color: palette(mid);"));
    barLayout->addWidget(summary_, 1);
    layout->addWidget(bar, 0);

    connect(back, &QToolButton::clicked, this, &SteamView::goBack);
    connect(refresh, &QToolButton::clicked, this, &SteamView::load);
    connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this] { updateSummary(); });
}

void SteamView::goBack()
{
    stop();
    if (leave_) {
        leave_();
    }
}

QItemSelectionModel *SteamView::selectionModel() const
{
    return view_->selectionModel();
}

QStringList SteamView::selectedKeys() const
{
    QStringList keys;
    const QModelIndexList rows = view_->selectionModel()->selectedRows(0);
    for (const QModelIndex &index : rows) {
        keys.append(index.data(KeyRole).toString());
    }
    return keys;
}

void SteamView::load()
{
    if (measurer_ != nullptr) {
        measurer_->stop();
        measurer_->deleteLater();
        measurer_ = nullptr;
    }
    const QStringList selected = selectedKeys();

    QStringList libraries = steamFolders();
    QVector<Game> games;
    QStringList leftovers;
    for (const QString &library : libraries) {
        const QString steamapps = library + QLatin1String("/steamapps");
        if (!QFileInfo(steamapps).isDir()) {
            continue;
        }
        QSet<QString> knownIds;
        QSet<QString> knownDirs;
        const QFileInfoList manifestFiles =
            QDir(steamapps).entryInfoList({QStringLiteral("appmanifest_*.acf")}, QDir::Files, QDir::Name);
        for (const QFileInfo &manifest : manifestFiles) {
            QFile file(manifest.absoluteFilePath());
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                continue;
            }
            const QString text = QString::fromUtf8(file.readAll());
            const QString appid = vdfValue(text, QStringLiteral("appid"));
            if (appid.isEmpty()) {
                continue;
            }
            knownIds.insert(appid);
            const QString installdir = vdfValue(text, QStringLiteral("installdir"));
            knownDirs.insert(installdir);
            Game game;
            game.key = appid;
            game.library = library;
            QString name = vdfValue(text, QStringLiteral("name"));
            if (name.isEmpty()) {
                name = installdir;
            }
            if (name.isEmpty()) {
                name = appid;
            }
            game.name = name;
            game.size = vdfValue(text, QStringLiteral("SizeOnDisk")).toLongLong();
            game.played = vdfValue(text, QStringLiteral("LastPlayed")).toLongLong();
            for (const char *tool : TOOL_NAMES) {
                if (name.startsWith(QString::fromLatin1(tool))) {
                    game.tool = true;
                    break;
                }
            }
            for (const char *extra : EXTRAS) {
                const QString path = steamapps + QLatin1Char('/') + QString::fromLatin1(extra) + QLatin1Char('/')
                    + appid;
                if (QFileInfo(path).isDir()) {
                    game.extras.append(path);
                }
            }
            games.append(game);
        }

        const QString common = steamapps + QLatin1String("/common");
        if (QFileInfo(common).isDir()) {
            const QFileInfoList entries = QDir(common).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
            for (const QFileInfo &entry : entries) {
                bool steamFolder = false;
                for (const char *name : STEAM_FOLDERS) {
                    if (entry.fileName() == QString::fromLatin1(name)) {
                        steamFolder = true;
                        break;
                    }
                }
                if (!steamFolder && !knownDirs.contains(entry.fileName())) {
                    leftovers.append(entry.absoluteFilePath());
                }
            }
        }
        for (const char *extra : EXTRAS) {
            const QString folder = steamapps + QLatin1Char('/') + QString::fromLatin1(extra);
            if (!QFileInfo(folder).isDir()) {
                continue;
            }
            const QFileInfoList entries = QDir(folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)
                .isEmpty()
                ? QFileInfoList()
                : QDir(folder).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
            for (const QFileInfo &entry : entries) {
                if (!entry.fileName().isEmpty() && entry.fileName().toLongLong() > 0
                    && !knownIds.contains(entry.fileName())) {
                    leftovers.append(entry.absoluteFilePath());
                }
            }
        }
    }

    QHash<QString, QString> driveNames;
    for (const Drive &drive : listDrives()) {
        driveNames.insert(drive.device, drive.name);
    }
    const QVector<Mount> mounts = readMounts();
    auto driveName = [&driveNames, &mounts](const QString &path) {
        const Mount *mount = mountOf(path, mounts);
        if (mount != nullptr && driveNames.contains(mount->device)) {
            return driveNames.value(mount->device);
        }
        return QFileInfo(path).fileName();
    };

    games_ = games;
    gameByKey_.clear();
    parts_.clear();
    owners_.clear();
    rowItems_.clear();
    pending_.clear();

    for (const Game &game : games_) {
        gameByKey_.insert(game.key, game);
        parts_[game.key].insert(QStringLiteral("game"), game.size);
        for (const QString &path : game.extras) {
            owners_.insert(path, game.key);
            pending_.insert(path);
        }
    }
    if (!leftovers.isEmpty()) {
        Game leftoversGame;
        leftoversGame.key = LEFTOVERS;
        leftoversGame.name = sl::translate("Left over from removed games");
        leftoversGame.leftovers = true;
        games_.append(leftoversGame);
        gameByKey_.insert(LEFTOVERS, leftoversGame);
        parts_[LEFTOVERS] = {};
        for (const QString &path : leftovers) {
            owners_.insert(path, LEFTOVERS);
            pending_.insert(path);
        }
    }

    model_->removeRows(0, model_->rowCount());
    for (const Game &game : games_) {
        auto *name = new QStandardItem(game.name);
        name->setData(game.key, KeyRole);
        name->setData(game.name, SortRole);
        name->setData(game.size, SizeRole);
        name->setData(game.played, PlayedRole);
        name->setData(game.tool, ToolRole);
        name->setData(game.leftovers, LeftoversRole);
        const bool special = game.tool || game.leftovers;
        QFont font = name->font();
        font.setItalic(special);
        name->setFont(font);
        if (special) {
            name->setForeground(palette().color(QPalette::Disabled, QPalette::Text));
        }
        auto *drive = new QStandardItem(driveName(game.library));
        drive->setData(driveName(game.library), SortRole);
        auto *size = new QStandardItem(formatSize(game.size));
        size->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        size->setData(game.size, SortRole);
        size->setData(game.size, SizeRole);
        auto *played = new QStandardItem;
        if (special) {
            played->setText(QString());
        } else if (game.played > 0) {
            played->setText(QLocale().toString(QDateTime::fromSecsSinceEpoch(game.played).date(),
                                               QLocale::ShortFormat));
        } else {
            played->setText(sl::translate("Never"));
        }
        played->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        played->setData(game.played, SortRole);
        model_->appendRow({name, drive, size, played});
        rowItems_.insert(game.key, qMakePair(name, size));
    }

    for (const QString &key : selected) {
        const auto items = rowItems_.constFind(key);
        if (items != rowItems_.constEnd()) {
            const QModelIndex source = items.value().first->index();
            const QModelIndex mapped = proxy_->mapFromSource(source);
            if (mapped.isValid()) {
                view_->selectionModel()->select(mapped,
                                                QItemSelectionModel::Select | QItemSelectionModel::Rows);
            }
        }
    }

    measurer_ = new Measurer(this);
    connect(measurer_, &Measurer::measured, this, &SteamView::onMeasured);
    const QStringList paths = pending_.values();
    QStringList ordered = paths;
    std::sort(ordered.begin(), ordered.end());
    spinner_->setVisible(!ordered.isEmpty());
    measurer_->measure(ordered);
    updateSummary();
}

void SteamView::onMeasured(const QString &path, qint64 size)
{
    const QString key = owners_.value(path);
    pending_.remove(path);
    if (!key.isEmpty() && size >= 0) {
        parts_[key].insert(path, size);
        updateRow(key);
    }
    if (pending_.isEmpty()) {
        spinner_->setVisible(false);
        if (parts_.contains(LEFTOVERS)) {
            qint64 total = 0;
            for (auto value : parts_.value(LEFTOVERS)) {
                total += value;
            }
            if (total == 0) {
                for (int row = 0; row < model_->rowCount(); ++row) {
                    if (model_->item(row, 0)->data(KeyRole).toString() == LEFTOVERS) {
                        model_->removeRow(row);
                        rowItems_.remove(LEFTOVERS);
                        for (int i = 0; i < games_.size(); ++i) {
                            if (games_.at(i).key == LEFTOVERS) {
                                games_.removeAt(i);
                                break;
                            }
                        }
                        break;
                    }
                }
            }
        }
    }
    updateSummary();
}

void SteamView::updateRow(const QString &key)
{
    const auto items = rowItems_.constFind(key);
    if (items == rowItems_.constEnd()) {
        return;
    }
    qint64 total = 0;
    for (auto value : parts_.value(key)) {
        total += value;
    }
    items.value().second->setText(formatSize(total));
    items.value().second->setData(total, SortRole);
    items.value().second->setData(total, SizeRole);
    for (Game &game : games_) {
        if (game.key == key) {
            game.size = total;
            break;
        }
    }
}

void SteamView::updateSummary()
{
    const QModelIndexList rows = view_->selectionModel()->selectedRows(0);
    if (!rows.isEmpty()) {
        qint64 size = 0;
        for (const QModelIndex &index : rows) {
            size += index.data(SizeRole).toLongLong();
        }
        summary_->setText(sl::translateN("%1 selected, %2", "%1 selected, %2", rows.size())
                              .arg(rows.size())
                              .arg(formatSize(size)));
        return;
    }
    int count = 0;
    qint64 size = 0;
    for (int row = 0; row < model_->rowCount(); ++row) {
        QStandardItem *name = model_->item(row, 0);
        if (!name->data(ToolRole).toBool() && !name->data(LeftoversRole).toBool()) {
            ++count;
        }
        size += name->data(SizeRole).toLongLong();
    }
    summary_->setText(sl::translateN("%1 game, %2", "%1 games, %2", count).arg(count).arg(formatSize(size)));
}

void SteamView::stop()
{
    if (measurer_ != nullptr) {
        measurer_->stop();
    }
}

ChunkView *Steam::createView(StoragePage *page, std::function<void()> leave)
{
    return new SteamView(page, std::move(leave));
}
