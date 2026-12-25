// Copyright (C) 2004-2026 Robert Griebl
// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QScopeGuard>
#include <QtCore/QUrlQuery>
#include <QtCore/QUuid>
#include <QCoro/QCoroTimer>

#include "utility/exception.h"
#include "bricklink/brickowlapi.h"
#include "bricklink/core.h"
#include "bricklink/store.h"

using namespace std::chrono_literals;


namespace BrickLink {

Store::Store(Core *core)
    : QObject(core)
    , m_core(core)
{ }

Store::~Store()
{
    qDeleteAll(m_lots);
}

void Store::setUpdateStatus(UpdateStatus updateStatus)
{
    if (updateStatus != m_updateStatus) {
        m_updateStatus = updateStatus;
        emit updateStatusChanged(updateStatus);
    }
}

void Store::setLastUpdated(const QDateTime &lastUpdated)
{
    if (lastUpdated != m_lastUpdated) {
        m_lastUpdated = lastUpdated;
        emit lastUpdatedChanged(lastUpdated);
    }
}

bool Store::startUpdate()
{
    if (updateStatus() == UpdateStatus::Updating)
        return false;
    setUpdateStatus(UpdateStatus::Updating);
    download();
    return true;
}

void Store::cancelUpdate()
{
    if (m_updateStatus == UpdateStatus::Updating) {
        // the request itself cannot be aborted, but its result will be ignored
        ++m_updateSerial;
        setUpdateStatus(UpdateStatus::UpdateFailed);
        emit updateFinished(false, tr("Cancelled."));
    }
}

QCoro::Task<> Store::download()
{
    const uint serial = ++m_updateSerial;
    emit updateStarted();
    emit updateProgress(0, 0);

    bool success = false;
    QString message;
    LotList lots;
    BrickOwlApi::UserDetails user;

    try {
        user = co_await BrickOwlApi::inst()->userDetails();
        if (!user.hasStore)
            throw Exception(tr("The Brick Owl account %1 has no store.").arg(user.username));

        QUrlQuery query;
        query.addQueryItem(u"active_only"_qs, u"0"_qs); // including the lots that are not for sale
        const QString endpoint = u"inventory/list"_qs;
        const QJsonDocument json = co_await BrickOwlApi::inst()->get(endpoint, query);
        if (!json.isArray())
            throw Exception(tr("Brick Owl returned an invalid store inventory."));

        const QJsonArray array = json.array();
        lots.reserve(array.size());
        for (const QJsonValue &v : array) {
            // Brick Owl keeps sold out lots (quantity 0, not for sale): leave those out
            const QJsonObject o = v.toObject();
            if (o.value(u"qty").toVariant().toInt() > 0)
                lots.append(lotFromJson(o));
        }
        success = true;
    } catch (const Exception &e) {
        message = tr("Failed to download the store inventory") + u":<br><br>" + e.errorString();
    }

    if (serial != m_updateSerial) { // cancelled
        qDeleteAll(lots);
        co_return;
    }

    if (success) {
        qDeleteAll(m_lots);
        m_lots = lots;
        m_storeName = user.storeName;
        if (user.storeCurrencyCode != m_currencyCode) {
            m_currencyCode = user.storeCurrencyCode;
            emit currencyCodeChanged(m_currencyCode);
        }
        emit lotCountChanged(int(m_lots.size()));
    }
    if (success != m_valid) {
        m_valid = success;
        emit isValidChanged(success);
    }
    setUpdateStatus(success ? UpdateStatus::Ok : UpdateStatus::UpdateFailed);
    setLastUpdated(QDateTime::currentDateTime());
    emit updateFinished(success, message);
}

Lot *Store::lotFromJson(const QJsonObject &json)
{
    auto string = [&json](QStringView key) { return json.value(key).toVariant().toString(); };
    auto number = [&json](QStringView key) { return json.value(key).toVariant().toDouble(); };

    static const QHash<QString, char> typeIds = {
        { u"Part"_qs, 'P' }, { u"Set"_qs, 'S' }, { u"Minifigure"_qs, 'M' }, { u"Gear"_qs, 'G' },
        { u"Sticker"_qs, 'K' }, { u"Minibuild"_qs, 'N' }, { u"Instructions"_qs, 'I' },
        { u"Packaging"_qs, 'O' },
    };
    const char typeId = typeIds.value(string(u"type"), 'P');

    // the BOID of a colored item is <item>-<color>
    const QByteArray boid = string(u"boid").toLatin1();
    const qsizetype dash = boid.lastIndexOf('-');
    const QByteArray itemId = (dash > 0) ? boid.left(dash) : boid;
    const uint colorId = (dash > 0) ? boid.mid(dash + 1).toUInt() : 0;

    const Item *item = core()->item(typeId, itemId);
    const Color *color = core()->color(colorId);

    auto *lot = new Lot(item, color);
    if (!item || !color) {
        // not in our catalog (yet): keep it, so it isn't lost when the store is updated
        auto *inc = new Incomplete;
        inc->m_item_id = itemId;
        inc->m_itemtype_id = typeId;
        inc->m_color_id = colorId;
        inc->m_itemtype_name = string(u"type");
        lot->setIncomplete(inc);
    }

    lot->setLotId(string(u"lot_id").toUInt());
    lot->setQuantity(int(number(u"qty")));
    // "price" already has the sale percentage applied, "base_price" is the lot's actual price
    lot->setPrice(json.contains(u"base_price") ? number(u"base_price") : number(u"price"));
    lot->setSale(int(number(u"sale_percent")));
    lot->setBulkQuantity(std::max(1, int(number(u"bulk_qty"))));
    lot->setCost(number(u"my_cost"));
    lot->setComments(string(u"public_note"));
    lot->setRemarks(string(u"personal_note"));
    lot->setReserved(string(u"reserve_uid"));
    // BrickStore's stockroom is BrickLink's way of saying "not for sale"
    lot->setStockroom((string(u"for_sale") == u"0") ? Stockroom::A : Stockroom::None);

    Condition cond = Condition::New;
    SubCondition subCond = SubCondition::None;
    QByteArray code = string(u"full_con").toLatin1();
    if (code.isEmpty())
        code = string(u"con").toLatin1();
    if (fromBrickOwlCondition(code, &cond, &subCond)) {
        lot->setCondition(cond);
        lot->setSubCondition(subCond);
    }

    // tier prices are a list of [qty, price] pairs (a {qty, price} object or a "q1:p1,q2:p2"
    // string are accepted as well)
    const QJsonValue tiers = json.value(u"tier_price");
    int tier = 0;
    auto addTier = [&](int qty, double price) {
        if ((tier < 3) && (qty > 0) && (price > 0)) {
            lot->setTierQuantity(tier, qty);
            lot->setTierPrice(tier, price);
            ++tier;
        }
    };
    if (tiers.isArray()) {
        const QJsonArray tierArray = tiers.toArray();
        for (const QJsonValue &t : tierArray) {
            if (t.isArray()) {
                const QJsonArray pair = t.toArray();
                addTier(pair.at(0).toVariant().toInt(), pair.at(1).toVariant().toDouble());
            } else {
                const QJsonObject o = t.toObject();
                addTier(o.value(u"qty").toVariant().toInt(), o.value(u"price").toVariant().toDouble());
            }
        }
    } else if (tiers.isString()) {
        const QStringList list = tiers.toString().split(u',', Qt::SkipEmptyParts);
        for (const QString &t : list)
            addTier(t.section(u':', 0, 0).toInt(), t.section(u':', 1, 1).toDouble());
    }
    return lot;
}


///////////////////////////////////////////////////////////////////////


static QString priceString(double price)
{
    return QString::number(price, 'f', 3);
}

static QString tierPriceString(const Lot *lot)
{
    QStringList tiers;
    for (int i = 0; i < 3; ++i) {
        if ((lot->tierQuantity(i) > 0) && (lot->tierPrice(i) > 0))
            tiers << (QString::number(lot->tierQuantity(i)) + u':' + priceString(lot->tierPrice(i)));
    }
    return tiers.isEmpty() ? u"remove"_qs : tiers.join(u',');
}

std::vector<StoreUpdate::Change> StoreUpdate::changes(const LotList &lots,
                                                      const std::function<const Lot *(const Lot *)> &differenceBaseLot,
                                                      QStringList *problems)
{
    std::vector<Change> result;

    // if two lots have the same id, there is no way to know which of them is the right one
    QHash<uint, int> lotIdCount;
    for (const Lot *lot : lots) {
        if (lot->lotId() && (lot->status() != Status::Exclude))
            ++lotIdCount[lot->lotId()];
    }

    auto problem = [problems](const Lot *lot, const QString &text) {
        if (problems) {
            QString name = lot->item() ? QString::fromLatin1(lot->itemId()) : u"?"_qs;
            if (lot->color() && lot->color()->id())
                name = name + u' ' + lot->color()->name();
            *problems << (name + u": " + text);
        }
    };

    for (Lot *lot : lots) {
        if (lot->status() == Status::Exclude)
            continue;
        if (lot->isIncomplete()) {
            problem(lot, tr("this item is not in the catalog"));
            continue;
        }
        if (!isValidCondition(lot->itemType(), lot->condition(), lot->subCondition())) {
            QString cond = (lot->condition() == Condition::New) ? tr("New") : tr("Used");
            if (lot->subCondition() != SubCondition::None)
                cond = cond + u" (" + subConditionName(lot->subCondition()) + u')';
            problem(lot, tr("Brick Owl doesn't allow the condition %1 for this item").arg(cond));
            continue;
        }
        const Lot *base = differenceBaseLot ? differenceBaseLot(lot) : nullptr;

        Change change;
        change.lot = lot;
        QUrlQuery &args = change.arguments;

        if (!lot->lotId()) {
            // a new lot
            if (lot->quantity() <= 0)
                continue;
            if (lot->price() <= 0) {
                problem(lot, tr("a new lot needs a price"));
                continue;
            }
            change.kind = Change::Create;
            args.addQueryItem(u"boid"_qs, QString::fromLatin1(lot->item()->id()));
            if (lot->item()->itemType()->hasColors() && lot->color() && lot->color()->id())
                args.addQueryItem(u"color_id"_qs, QString::number(lot->color()->id()));
            args.addQueryItem(u"quantity"_qs, QString::number(lot->quantity()));
            args.addQueryItem(u"price"_qs, priceString(lot->price()));
            args.addQueryItem(u"condition"_qs, QString::fromLatin1(brickOwlCondition(lot->condition(), lot->subCondition())));

            QUrlQuery &extra = change.extraArguments;
            if (lot->sale())
                extra.addQueryItem(u"sale_percent"_qs, QString::number(std::clamp(lot->sale(), -95, 95)));
            if (lot->bulkQuantity() > 1)
                extra.addQueryItem(u"bulk_qty"_qs, QString::number(lot->bulkQuantity()));
            if (lot->cost() > 0)
                extra.addQueryItem(u"my_cost"_qs, priceString(lot->cost()));
            if (!lot->comments().isEmpty())
                extra.addQueryItem(u"public_note"_qs, lot->comments());
            if (!lot->remarks().isEmpty())
                extra.addQueryItem(u"personal_note"_qs, lot->remarks());
            if (lot->stockroom() != Stockroom::None)
                extra.addQueryItem(u"for_sale"_qs, u"0"_qs);
            if (lot->tierQuantity(0) > 0)
                extra.addQueryItem(u"tier_price"_qs, tierPriceString(lot));
            change.fields << tr("new lot");
            result.push_back(std::move(change));
            continue;
        }

        if (lotIdCount.value(lot->lotId()) > 1) {
            problem(lot, tr("the lot id %1 is used more than once").arg(lot->lotId()));
            continue;
        }
        if (!base)
            continue;

        change.kind = Change::Update;
        if ((base->item() != lot->item()) || (base->color() != lot->color())) {
            problem(lot, tr("the item or color of an existing lot cannot be changed: add a new lot instead"));
            continue;
        }
        // the document can have negative quantities, the store can't
        const int storeQuantity = std::max(0, base->quantity());
        const int newQuantity = std::max(0, lot->quantity());
        if (storeQuantity != newQuantity) {
            // relative, so that sales in the meantime are not overwritten
            if (!newQuantity)
                args.addQueryItem(u"absolute_quantity"_qs, u"0"_qs);
            else
                args.addQueryItem(u"relative_quantity"_qs, QString::number(newQuantity - storeQuantity));
            change.fields << tr("quantity");
        }
        if (!qFuzzyCompare(base->price(), lot->price())) {
            if (lot->price() <= 0) {
                problem(lot, tr("the price has to be more than 0"));
                continue;
            }
            args.addQueryItem(u"price"_qs, priceString(lot->price()));
            change.fields << tr("price");
        }
        if ((base->condition() != lot->condition()) || (base->subCondition() != lot->subCondition())) {
            args.addQueryItem(u"condition"_qs, QString::fromLatin1(brickOwlCondition(lot->condition(), lot->subCondition())));
            change.fields << tr("condition");
        }
        if (base->sale() != lot->sale()) {
            args.addQueryItem(u"sale_percent"_qs, QString::number(std::clamp(lot->sale(), -95, 95)));
            change.fields << tr("sale");
        }
        if (base->bulkQuantity() != lot->bulkQuantity()) {
            args.addQueryItem(u"bulk_qty"_qs, QString::number(lot->bulkQuantity()));
            change.fields << tr("bulk");
        }
        if (!qFuzzyCompare(1 + base->cost(), 1 + lot->cost())) {
            args.addQueryItem(u"my_cost"_qs, priceString(lot->cost()));
            change.fields << tr("cost");
        }
        if (base->comments() != lot->comments()) {
            args.addQueryItem(u"public_note"_qs, lot->comments());
            change.fields << tr("public note");
        }
        if (base->remarks() != lot->remarks()) {
            args.addQueryItem(u"personal_note"_qs, lot->remarks());
            change.fields << tr("personal note");
        }
        if ((base->stockroom() == Stockroom::None) != (lot->stockroom() == Stockroom::None)) {
            args.addQueryItem(u"for_sale"_qs, (lot->stockroom() == Stockroom::None) ? u"1"_qs : u"0"_qs);
            change.fields << tr("for sale");
        }
        if (tierPriceString(base) != tierPriceString(lot)) {
            args.addQueryItem(u"tier_price"_qs, tierPriceString(lot));
            change.fields << tr("tier prices");
        }
        if (args.isEmpty())
            continue;
        args.addQueryItem(u"lot_id"_qs, QString::number(lot->lotId()));
        result.push_back(std::move(change));
    }
    return result;
}

StoreUpdate::StoreUpdate(std::vector<Change> &&changes, const QString &currencyCode,
                         const QSet<uint> &knownLotIds, QObject *parent)
    : QObject(parent)
    , m_changes(std::move(changes))
    , m_currencyCode(currencyCode)
    , m_knownLotIds(knownLotIds)
{
    for (auto &c : m_changes) {
        if (c.idempotencyKey.isEmpty())
            c.idempotencyKey = QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
    }
}

void StoreUpdate::start()
{
    run();
}

void StoreUpdate::cancel()
{
    // the requests that are already running will still finish
    m_cancelled = true;
}

QCoro::Task<> StoreUpdate::run()
{
    QPointer<StoreUpdate> that(this);
    emit progress(0, int(m_changes.size()));

    // the document's prices have to be in the store's currency
    try {
        const auto user = co_await BrickOwlApi::inst()->userDetails();
        if (!that)
            co_return;
        if (!user.hasStore)
            throw Exception(tr("The Brick Owl account %1 has no store.").arg(user.username));
        if (user.storeCurrencyCode != m_currencyCode) {
            throw Exception(tr("The document's currency is %1, but your store uses %2. Please change the document's currency first.")
                            .arg(m_currencyCode, user.storeCurrencyCode));
        }
    } catch (const Exception &e) {
        if (that)
            emit finished(false, e.errorString());
        co_return;
    }

    std::vector<QCoro::Task<>> workers;
    for (int i = 0; i < MaxParallelRequests; ++i)
        workers.push_back(worker());
    for (auto &w : workers)
        co_await w;
    if (!that)
        co_return;
    if (!m_createdWithoutId.empty()) {
        co_await findCreatedLots();
        if (!that)
            co_return;
    }

    int failed = 0;
    int notDone = 0;
    for (const auto &c : m_changes) {
        if (!c.error.isEmpty())
            ++failed;
        else if (!c.done)
            ++notDone;
    }
    QString message;
    if (failed)
        message = tr("%n change(s) failed.", nullptr, failed);
    if (notDone)
        message = message + u' ' + tr("%n change(s) were cancelled.", nullptr, notDone);
    emit finished(!failed && !notDone, message.trimmed());
}

QCoro::Task<> StoreUpdate::worker()
{
    QPointer<StoreUpdate> that(this);
    while (that && !m_cancelled && (m_next < m_changes.size())) {
        Change &change = m_changes[m_next++];
        co_await apply(change);
        if (!that)
            co_return;
        emit progress(++m_done, int(m_changes.size()));
    }
}

// Sends a request until it is certain that Brick Owl carried it out, or refused it.
// Throws a BrickOwlApiException with maybeDone set, if this could not be found out.
QCoro::Task<QJsonDocument> StoreUpdate::post(QString endpoint, QUrlQuery arguments, QByteArray idempotencyKey)
{
    static constexpr std::chrono::seconds retryDelays[] = { 2s, 5s, 15s };

    bool maybeDone = false;
    int alreadyDone = 0;
    for (size_t attempt = 0; ; ++attempt) {
        std::optional<BrickOwlApiException> error; // co_await is not allowed inside a catch handler
        try {
            co_return co_await BrickOwlApi::inst()->post(endpoint, arguments, { }, idempotencyKey);
        } catch (const BrickOwlApiException &e) {
            error.emplace(e);
        }

        if (error->httpStatus() == 409) {
            // An earlier request with this key was already received, but its answer got lost. Ask
            // twice: the first one could still be running, and the key is free again if it fails.
            maybeDone = true;
            if (++alreadyDone >= 2)
                co_return error->answer();
        } else if (error->maybeDone()) {
            maybeDone = true;
        } else if (error->httpStatus() == 429) {
            attempt = std::size(retryDelays); // it already waited long enough
        } else if (error->httpStatus()) {
            throw BrickOwlApiException(error->errorString(), error->httpStatus(), maybeDone, { }); // refused
        }

        // when cancelled, it's still worth it to ask for the result of a request once more
        if ((attempt >= std::size(retryDelays)) || (m_cancelled && (!maybeDone || attempt)))
            throw BrickOwlApiException(error->errorString(), error->httpStatus(), maybeDone, { });
        co_await QCoro::sleepFor(retryDelays[attempt]);
    }
}

QCoro::Task<> StoreUpdate::apply(Change &change)
{
    const bool isCreate = (change.kind == Change::Create);
    try {
        const QString endpoint = isCreate ? u"inventory/create"_qs : u"inventory/update"_qs;
        const QJsonDocument json = co_await post(endpoint, change.arguments, change.idempotencyKey);
        if (isCreate) {
            change.newLotId = json.object().value(u"lot_id").toVariant().toUInt();
            if (change.newLotId)
                co_await applyExtra(change);
            else
                m_createdWithoutId.push_back(size_t(&change - m_changes.data()));
        } else {
            change.uploaded = *change.lot;
            change.done = true;
        }
    } catch (const BrickOwlApiException &e) {
        change.error = e.errorString();
        // all the other fields are absolute values, so these can be uploaded again at any time
        change.unknown = e.maybeDone()
                && (isCreate || change.arguments.hasQueryItem(u"relative_quantity"_qs));
        if (change.unknown)
            change.error = tr("the connection failed, so it is not known if this change was made (%1)").arg(change.error);
    } catch (const Exception &e) {
        change.error = e.errorString();
    }
}

// sets the fields of a newly created lot that inventory/create doesn't support
QCoro::Task<> StoreUpdate::applyExtra(Change &change)
{
    Lot uploaded = *change.lot;
    uploaded.setLotId(change.newLotId);

    try {
        if (!change.extraArguments.isEmpty()) {
            QUrlQuery args = change.extraArguments;
            args.addQueryItem(u"lot_id"_qs, QString::number(change.newLotId));
            const QString endpoint = u"inventory/update"_qs;
            const QByteArray key = QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
            co_await post(endpoint, args, key);
        }
        change.done = true;
    } catch (const Exception &e) {
        // the lot exists, but without these fields: they are uploaded as changes the next time
        change.error = tr("the new lot was created, but not all of its details were saved: %1").arg(e.errorString());
        uploaded.setSale(0);
        uploaded.setBulkQuantity(1);
        uploaded.setCost(0);
        uploaded.setComments({ });
        uploaded.setRemarks({ });
        uploaded.setStockroom(Stockroom::None);
        for (int i = 0; i < 3; ++i) {
            uploaded.setTierQuantity(i, 0);
            uploaded.setTierPrice(i, 0);
        }
    }
    change.uploaded = uploaded;
}

// These lots were created, but the answers with their lot ids got lost: look them up in the store
QCoro::Task<> StoreUpdate::findCreatedLots()
{
    QString error;
    LotList storeLots;
    const auto cleanup = qScopeGuard([&storeLots]() { qDeleteAll(storeLots); });
    try {
        QUrlQuery query;
        query.addQueryItem(u"active_only"_qs, u"0"_qs);
        const QString endpoint = u"inventory/list"_qs;
        const QJsonDocument json = co_await BrickOwlApi::inst()->get(endpoint, query);
        const QJsonArray array = json.array();
        for (const QJsonValue &v : array)
            storeLots << Store::lotFromJson(v.toObject());
    } catch (const Exception &e) {
        error = e.errorString();
    }

    QSet<uint> usedIds = m_knownLotIds;
    for (const auto &c : m_changes)
        usedIds.insert(c.newLotId);

    for (const size_t index : m_createdWithoutId) {
        Change &change = m_changes[index];
        const Lot *lot = change.lot;
        QVector<uint> found;
        for (const Lot *sl : std::as_const(storeLots)) {
            if (!usedIds.contains(sl->lotId()) && (sl->item() == lot->item())
                    && ((sl->color() == lot->color()) || !lot->itemType()->hasColors())
                    && (sl->condition() == lot->condition()) && (sl->subCondition() == lot->subCondition())
                    && (sl->quantity() == lot->quantity())
                    && (priceString(sl->price()) == priceString(lot->price()))) {
                found << sl->lotId();
            }
        }
        if (found.size() == 1) { // only if there is no doubt
            change.newLotId = found.constFirst();
            usedIds.insert(change.newLotId);
            co_await applyExtra(change);
        } else {
            change.unknown = true;
            change.error = tr("the new lot was created, but its lot id is not known: please import your store again");
            if (!error.isEmpty())
                change.error = change.error + u" (" + error + u')';
        }
    }
}

} // namespace BrickLink

#include "moc_store.cpp"
