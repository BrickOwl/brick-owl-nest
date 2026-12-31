// Copyright (C) 2004-2026 Robert Griebl
// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only


#include <QBuffer>
#include <QSaveFile>
#include <QDirIterator>
#include <QCoreApplication>
#include <QUrlQuery>
#include <QRegularExpression>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonObject>
#include <QJsonArray>
#include <QQmlEngine>
#include <QPointer>

#include "bricklink/wantedlist.h"
#include "bricklink/brickowlapi.h"
#include "bricklink/core.h"
#include "bricklink/store.h"
#include "bricklink/io.h"

#include "utility/exception.h"
#include "utility/transfer.h"


namespace BrickLink {

class WantedListPrivate
{
public:
    WantedListPrivate() = default;
    ~WantedListPrivate() { qDeleteAll(m_lots); }
    Q_DISABLE_COPY_MOVE(WantedListPrivate)

private:
    int       m_id = -1;
    QString   m_name;
    QString   m_description;
    int       m_itemCount = 0;
    int       m_itemLeftCount = 0;
    int       m_lotCount = 0;
    double    m_filled = 0.;
    QUrl      m_url;

    LotList   m_lots;

    friend class WantedList;
};


WantedList::WantedList()
    : QObject()
    , d(new WantedListPrivate)
{ }

WantedList::~WantedList()
{ /* needed to use std::unique_ptr on d */ }

const LotList &WantedList::lots() const
{
    return d->m_lots;
}

int WantedList::id() const
{
    return d->m_id;
}

QString WantedList::name() const
{
    return d->m_name;
}

QString WantedList::description() const
{
    return d->m_description;
}

double WantedList::filled() const
{
    return d->m_filled;
}

int WantedList::itemLeftCount() const
{
    return d->m_itemLeftCount;
}

int WantedList::itemCount() const
{
    return d->m_itemCount;
}

int WantedList::lotCount() const
{
    return d->m_lotCount;
}

void WantedList::setId(int id)
{
    if (d->m_id != id) {
        d->m_id = id;
        emit idChanged(id);
    }
}

void WantedList::setName(const QString &name)
{
    if (d->m_name != name) {
        d->m_name = name;
        emit nameChanged(name);
    }
}

void WantedList::setDescription(const QString &description)
{
    if (d->m_description != description) {
        d->m_description = description;
        emit descriptionChanged(description);
    }
}

void WantedList::setFilled(double f)
{
    if (!qFuzzyCompare(d->m_filled, f)) {
        d->m_filled = f;
        emit filledChanged(f);
    }
}

void WantedList::setItemLeftCount(int i)
{
    if (d->m_itemLeftCount != i) {
        d->m_itemLeftCount = i;
        emit itemLeftCountChanged(i);
    }
}

void WantedList::setItemCount(int i)
{
    if (d->m_itemCount != i) {
        d->m_itemCount = i;
        emit itemCountChanged(i);
    }
}

void WantedList::setLotCount(int i)
{
    if (d->m_lotCount != i) {
        d->m_lotCount = i;
        emit lotCountChanged(i);
    }
}

QUrl WantedList::url() const
{
    return d->m_url;
}

void WantedList::setUrl(const QUrl &url)
{
    d->m_url = url;
}

void WantedList::setLots(LotList &&lots)
{
    if (d->m_lots != lots) {
        qDeleteAll(d->m_lots);
        d->m_lots = lots;
        lots.clear();
        emit lotsChanged(d->m_lots);
    }
}



WantedLists::WantedLists(Core *core)
    : QAbstractTableModel(core)
    , m_core(core)
{
    connect(core->database(), &BrickLink::Database::databaseAboutToBeReset,
            this, [this]() {
        beginResetModel();
        qDeleteAll(m_wantedLists);
        m_wantedLists.clear();
        endResetModel();
        emit countChanged(rowCount());
    });
}

Lot *WantedLists::lotFromJson(const QJsonObject &json)
{
    // a wishlist lot looks a lot like a store lot: qty is the minimum quantity, price the
    // maximum price and con/full_con the minimum condition
    QJsonObject o = json;
    o[u"personal_note"] = json.value(u"note");
    o.remove(u"public_note");
    const QString fullCon = json.value(u"full_con").toString();
    if (fullCon.isEmpty())
        o[u"full_con"] = (json.value(u"con").toString() == u"used") ? u"useda"_qs : u"new"_qs; // any used
    return Store::lotFromJson(o);
}

void WantedLists::setWantedLists(const QVector<WantedList *> &wantedLists)
{
    beginResetModel();
    qDeleteAll(m_wantedLists);
    m_wantedLists.clear();
    m_wantedLists.reserve(wantedLists.size());
    for (auto *wantedList : wantedLists) {
        int row = int(m_wantedLists.count());
        m_wantedLists.append(wantedList);
        wantedList->setParent(this); // needed to prevent QML from taking ownership
        QQmlEngine::setObjectOwnership(wantedList, QQmlEngine::CppOwnership);

        connect(wantedList, &WantedList::nameChanged, this, [this, row]() { emitDataChanged(row, Name); });
        connect(wantedList, &WantedList::descriptionChanged, this, [this, row]() { emitDataChanged(row, Description); });
        connect(wantedList, &WantedList::filledChanged, this, [this, row]() { emitDataChanged(row, Filled); });
        connect(wantedList, &WantedList::itemCountChanged, this, [this, row]() { emitDataChanged(row, ItemCount); });
        connect(wantedList, &WantedList::lotCountChanged, this, [this, row]() { emitDataChanged(row, LotCount); });
        connect(wantedList, &WantedList::itemLeftCountChanged, this, [this, row]() { emitDataChanged(row, ItemLeftCount); });
    }
    endResetModel();
    emit countChanged(rowCount());
}

QCoro::Task<> WantedLists::downloadLists()
{
    QPointer<WantedLists> that(this);
    const uint serial = ++m_updateSerial;
    emit updateStarted();
    emit updateProgress(0, 0);

    bool success = true;
    QString message;
    QVector<WantedList *> wantedLists;
    try {
        const QString endpoint = u"wishlist/lists"_qs;
        const QJsonDocument json = co_await BrickOwlApi::inst()->get(endpoint);
        if (!that)
            co_return;
        const QJsonArray lists = json.array();
        for (const QJsonValue &v : lists) {
            const QJsonObject o = v.toObject();
            const int id = o.value(u"wishlist_id").toVariant().toInt();
            if (!id)
                continue;
            auto *wantedList = new WantedList;
            wantedList->setId(id);
            wantedList->setName(o.value(u"name").toString());
            wantedList->setDescription(o.value(u"description").toString());
            const int items = o.value(u"item_count").toVariant().toInt();
            wantedList->setItemCount(items);
            wantedList->setItemLeftCount(items); // Brick Owl doesn't track this
            wantedList->setLotCount(o.value(u"lot_count").toVariant().toInt());
            // the URL has the user name HTML-escaped
            QString url = o.value(u"url").toString();
            url.replace(u"&#039;"_qs, u"'"_qs).replace(u"&amp;"_qs, u"&"_qs);
            wantedList->setUrl(QUrl(url));
            wantedLists << wantedList;
        }
    } catch (const Exception &e) {
        success = false;
        message = tr("Failed to download your Brick Owl wishlists") + u": " + e.errorString();
    }
    if (!that || (serial != m_updateSerial)) { // gone or cancelled
        qDeleteAll(wantedLists);
        co_return;
    }
    if (success)
        setWantedLists(wantedLists);
    setLastUpdated(QDateTime::currentDateTime());
    setUpdateStatus(success ? UpdateStatus::Ok : UpdateStatus::UpdateFailed);
    emit updateFinished(success, message);
}

QCoro::Task<> WantedLists::fetchLots(QPointer<WantedList> wantedList)
{
    QPointer<WantedLists> that(this);
    bool success = true;
    QString message;
    LotList lots;
    try {
        QUrlQuery query;
        query.addQueryItem(u"wishlist_id"_qs, QString::number(wantedList->id()));
        const QString endpoint = u"wishlist/lots"_qs;
        const QJsonDocument json = co_await BrickOwlApi::inst()->get(endpoint, query);
        const QJsonArray array = json.array();
        for (const QJsonValue &v : array)
            lots << lotFromJson(v.toObject());
    } catch (const Exception &e) {
        success = false;
        message = tr("Failed to import the wishlist") + u": " + e.errorString();
    }
    if (!that || !wantedList) {
        qDeleteAll(lots);
        co_return;
    }
    if (success)
        wantedList->setLots(std::move(lots));
    emit fetchLotsFinished(wantedList, success, message);
}


void WantedLists::emitDataChanged(int row, int col)
{
    QModelIndex from = index(row, col < 0 ? 0 : col);
    QModelIndex to = index(row, col < 0 ? columnCount() - 1 : col);
    emit dataChanged(from, to);
}

void WantedLists::setLastUpdated(const QDateTime &lastUpdated)
{
    if (lastUpdated != m_lastUpdated) {
        m_lastUpdated = lastUpdated;
        emit lastUpdatedChanged(lastUpdated);
    }
}

void WantedLists::setUpdateStatus(UpdateStatus updateStatus)
{
    if (updateStatus != m_updateStatus) {
        m_updateStatus = updateStatus;
        emit updateStatusChanged(updateStatus);
    }
}


void WantedLists::startUpdate()
{
    if (updateStatus() == UpdateStatus::Updating)
        return;
    setUpdateStatus(UpdateStatus::Updating);
    downloadLists();
}

void WantedLists::cancelUpdate()
{
    if (m_updateStatus == UpdateStatus::Updating) {
        ++m_updateSerial; // the result of the running request is ignored
        setUpdateStatus(UpdateStatus::UpdateFailed);
        emit updateFinished(false, tr("Cancelled."));
    }
}

WantedList *WantedLists::wantedList(int index) const
{
    return m_wantedLists.value(index);
}

void WantedLists::startFetchLots(WantedList *wantedList)
{
    if (wantedList)
        fetchLots(wantedList);
}

int WantedLists::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_wantedLists.count());
}

int WantedLists::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant WantedLists::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || (index.row() < 0) || (index.row() >= m_wantedLists.size()))
        return { };

    WantedList *wantedList = m_wantedLists.at(index.row());
    int col = index.column();

    if (role == Qt::DisplayRole) {
        switch (col) {
        case Name:          return wantedList->name();
        case Description:   return wantedList->description();
        case ItemLeftCount: return QLocale::system().toString(wantedList->itemLeftCount());
        case ItemCount:     return QLocale::system().toString(wantedList->itemCount());
        case LotCount:      return QLocale::system().toString(wantedList->lotCount());
        case Filled:        return QLocale::system().toString(int(wantedList->filled() * 100)).append(u'%');
        }
    } else if (role == Qt::TextAlignmentRole) {
        return int(Qt::AlignVCenter) | Qt::AlignLeft;
    } else if (role == WantedListPointerRole) {
        return QVariant::fromValue(wantedList);
    } else if (role == WantedListSortRole) {
        switch (col) {
        case Name:          return wantedList->name();
        case Description:   return wantedList->description();
        case ItemLeftCount: return wantedList->itemLeftCount();
        case ItemCount:     return wantedList->itemCount();
        case LotCount:      return wantedList->lotCount();
        case Filled:        return QString::number(int(wantedList->filled() * 100)).append(u'%');
        }
    } else if (role == NameRole) {
        return wantedList->name();
    }

    return { };
}

QVariant WantedLists::headerData(int section, Qt::Orientation orient, int role) const
{
    if (orient == Qt::Horizontal) {
        if (role == Qt::DisplayRole) {
            switch (section) {
            case Name:          return tr("Name");
            case Description:   return tr("Description");
            case ItemCount:     return tr("Items");
            case ItemLeftCount: return tr("Items left");
            case LotCount:      return tr("Lots");
            case Filled:        return tr("Filled");
            }
        } else if (role == Qt::TextAlignmentRole) {
            return (section == Total) ? Qt::AlignRight : Qt::AlignLeft;
        }
    }
    return { };
}

QHash<int, QByteArray> WantedLists::roleNames() const
{
    static const QHash<int, QByteArray> roles = {
        { Qt::DisplayRole, "display" },
        { Qt::TextAlignmentRole, "textAlignment" },
        { Qt::DecorationRole, "decoration" },
        { Qt::BackgroundRole, "background" },
        { WantedListPointerRole, "wantedList" },
        { NameRole, "name" },
    };
    return roles;
}

WishlistUpload::WishlistUpload(int wishlistId, const QString &name, const LotList &lots, QObject *parent)
    : QObject(parent)
    , m_wishlistId(wishlistId)
    , m_name(name)
    , m_lots(lots)
{ }

void WishlistUpload::start()
{
    run();
}

void WishlistUpload::cancel()
{
    m_cancelled = true;
}

QCoro::Task<> WishlistUpload::run()
{
    QPointer<WishlistUpload> that(this);
    auto *api = BrickOwlApi::inst();
    const int total = int(m_lots.size());
    emit progress(0, total);

    try {
        if (!m_wishlistId) {
            QUrlQuery args;
            args.addQueryItem(u"name"_qs, m_name);
            args.addQueryItem(u"public"_qs, u"0"_qs);
            const QString endpoint = u"wishlist/create_list"_qs;
            const QJsonDocument json = co_await api->post(endpoint, args);
            if (!that)
                co_return;
            m_wishlistId = json.object().value(u"wishlist_id").toVariant().toInt();
            if (!m_wishlistId)
                throw Exception(tr("Brick Owl did not return an id for the new wishlist."));
        }
    } catch (const Exception &e) {
        emit finished(false, tr("Could not create the wishlist") + u": " + e.errorString());
        co_return;
    }

    const QString wishlistId = QString::number(m_wishlistId);
    int done = 0;
    for (const Lot *lot : std::as_const(m_lots)) {
        if (m_cancelled)
            break;
        QString name = QString::fromLatin1(lot->itemId());
        if (lot->color() && lot->color()->id())
            name = name + u' ' + lot->color()->name();
        try {
            if (!lot->item() || lot->isIncomplete())
                throw Exception(tr("this item is not in the catalog"));

            QUrlQuery args;
            args.addQueryItem(u"wishlist_id"_qs, wishlistId);
            args.addQueryItem(u"boid"_qs, QString::fromLatin1(lot->item()->id()));
            if (lot->item()->itemType()->hasColors() && lot->color() && lot->color()->id())
                args.addQueryItem(u"color_id"_qs, QString::number(lot->color()->id()));
            const QString createEndpoint = u"wishlist/create_lot"_qs;
            const QJsonDocument json = co_await api->post(createEndpoint, args);
            if (!that)
                co_return;
            const QString lotId = json.object().value(u"lot_id").toVariant().toString();
            if (lotId.isEmpty())
                throw Exception(tr("Brick Owl did not return an id for the new wishlist lot."));

            QUrlQuery update;
            update.addQueryItem(u"wishlist_id"_qs, wishlistId);
            update.addQueryItem(u"lot_id"_qs, lotId);
            update.addQueryItem(u"minimum_quantity"_qs, QString::number(std::max(1, lot->quantity())));
            if (lot->price() > 0)
                update.addQueryItem(u"maximum_price"_qs, QString::number(lot->price(), 'f', 3));
            if (!lot->remarks().isEmpty())
                update.addQueryItem(u"note"_qs, lot->remarks());
            const QByteArray cond = brickOwlCondition(lot->condition(), lot->subCondition());
            update.addQueryItem(u"minimum_condition"_qs, cond.isEmpty()
                                ? ((lot->condition() == Condition::New) ? u"new"_qs : u"useda"_qs)
                                : QString::fromLatin1(cond));
            const QString updateEndpoint = u"wishlist/update"_qs;
            co_await api->post(updateEndpoint, update);
            if (!that)
                co_return;
            ++m_added;
        } catch (const Exception &e) {
            m_errors << (name + u": " + e.errorString());
        }
        emit progress(++done, total);
    }

    QString message;
    if (!m_errors.isEmpty())
        message = tr("%n lot(s) could not be added.", nullptr, int(m_errors.size()));
    if (m_cancelled)
        message = QString(message + u' ' + tr("Cancelled.")).trimmed();
    emit finished(m_errors.isEmpty() && !m_cancelled, message);
}

} // namespace BrickLink

#include "moc_wantedlist.cpp"
