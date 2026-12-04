// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QUrlQuery>
#include <QCoro/QCoroSignal>

#include "bricklink/brickowlapi.h"
#include "bricklink/core.h"
#include "bricklink/database.h"
#include "bricklink/liveinventories.h"
#include "utility/exception.h"

using namespace std::chrono_literals;


namespace BrickLink {

static constexpr int cacheDays = 30;

LiveInventories::LiveInventories(QObject *parent)
    : QObject(parent)
{
    // the item and color indexes are only valid for one database
    connect(core()->database(), &Database::databaseReset, this, &LiveInventories::clear);
}

bool LiveInventories::supportsItemType(char itemTypeId)
{
    // sets, minifigures, minibuilds and gear can have an inventory on Brick Owl
    return (itemTypeId == 'S') || (itemTypeId == 'M') || (itemTypeId == 'N') || (itemTypeId == 'G');
}

bool LiveInventories::mayHaveInventory(const Item *item) const
{
    if (!item || !supportsItemType(item->itemTypeId()))
        return false;
    auto it = m_inventories.constFind(item->index());
    return (it == m_inventories.cend()) || !it->empty();
}

bool LiveInventories::isLoaded(const Item *item) const
{
    return item && m_inventories.contains(item->index());
}

bool LiveInventories::isLoading(const Item *item) const
{
    return item && m_loading.contains(item->index());
}

std::span<const Item::ConsistsOf, std::dynamic_extent> LiveInventories::inventory(const Item *item) const
{
    if (item) {
        auto it = m_inventories.constFind(item->index());
        if (it != m_inventories.cend())
            return { it->data(), it->size() };
    }
    return { };
}

void LiveInventories::clear()
{
    m_inventories.clear();
}

QString LiveInventories::cacheFileName(const Item *item) const
{
    return core()->dataPath() + u"inventories/" + QString::fromLatin1(item->id()) + u".json";
}

bool LiveInventories::loadFromCache(const Item *item)
{
    QFile f(cacheFileName(item));
    if (!f.exists())
        return false;
    if (QFileInfo(f).lastModified().daysTo(QDateTime::currentDateTime()) > cacheDays)
        return false;
    if (!f.open(QIODevice::ReadOnly))
        return false;
    try {
        parse(item, f.readAll());
        return true;
    } catch (const Exception &e) {
        qWarning() << "Ignoring the cached inventory of" << item->id() << ":" << e.errorString();
        return false;
    }
}

QCoro::Task<bool> LiveInventories::load(const Item *item, bool withSubInventories)
{
    if (!item || !supportsItemType(item->itemTypeId()))
        co_return false;

    const uint index = item->index();
    const quint32 generation = Database::generation();

    if (!isLoaded(item) && !loadFromCache(item)) {
        if (m_loading.contains(index)) {
            // somebody else is already downloading it
            while (!isLoaded(item) && m_loading.contains(index))
                co_await qCoro(this, &LiveInventories::inventoryLoaded, 30s);
        } else {
            m_loading.insert(index);
            QByteArray data;
            try {
                QUrlQuery query;
                query.addQueryItem(u"boid"_qs, QString::fromLatin1(item->id()));
                const QString endpoint = u"catalog/inventory"_qs;
                const QJsonDocument json = co_await BrickOwlApi::inst()->get(endpoint, query);
                data = json.toJson(QJsonDocument::Compact);
            } catch (...) {
                m_loading.remove(index);
                throw;
            }
            m_loading.remove(index);

            // the database may have been updated while we were waiting
            if (generation != Database::generation())
                co_return false;

            parse(item, data);

            const QString fileName = cacheFileName(item);
            QDir().mkpath(QFileInfo(fileName).absolutePath());
            QFile f(fileName);
            if (f.open(QIODevice::WriteOnly))
                f.write(data);
        }
    }
    emit inventoryLoaded(item);

    if (withSubInventories) {
        // minifigures and sets in a set: needed to part those out as well
        const auto inv = inventory(item);
        const std::vector<Item::ConsistsOf> copy(inv.begin(), inv.end());
        for (const auto &co : copy) {
            const Item *subItem = co.item();
            if (subItem && (subItem != item) && supportsItemType(subItem->itemTypeId())
                    && !isLoaded(subItem)) {
                co_await load(subItem, false);
                if (generation != Database::generation())
                    co_return false;
            }
        }
    }
    co_return mayHaveInventory(item);
}

void LiveInventories::parse(const Item *item, const QByteArray &data)
{
    QJsonParseError err;
    const QJsonObject json = QJsonDocument::fromJson(data, &err).object();
    if (err.error != QJsonParseError::NoError)
        throw Exception("invalid JSON: %1").arg(err.errorString());

    static const std::string allTypes = "GIKMNOPS";

    std::vector<Item::ConsistsOf> result;
    QHash<int, uint> altIds; // Brick Owl alt_link -> our alternate id (6 bits)
    int unknownItems = 0;

    const QJsonArray lines = json.value(u"inventory").toArray();
    for (const QJsonValue &lineValue : lines) {
        const QJsonObject line = lineValue.toObject();
        const QByteArray boid = line.value(u"boid").toVariant().toString().toLatin1();
        const qsizetype dash = boid.lastIndexOf('-');
        const QByteArray itemId = (dash > 0) ? boid.left(dash) : boid;
        const uint colorId = (dash > 0) ? boid.mid(dash + 1).toUInt() : 0;

        const Item *partItem = core()->item(allTypes, itemId);
        const Color *color = core()->color(colorId);
        if (!partItem || !color) {
            ++unknownItems;
            continue;
        }

        const int quantity = line.value(u"quantity").toVariant().toInt();
        const int extraQuantity = line.value(u"extra_quantity").toVariant().toInt();
        const int altLink = line.value(u"alt_link").toVariant().toInt();

        // items with the same, non-zero alt_link are alternatives to each other: the first
        // one is the regular item, all the others are its alternates
        bool isAlternate = false;
        uint altId = 0;
        if (altLink) {
            auto it = altIds.constFind(altLink);
            if (it == altIds.cend()) {
                altId = uint(std::min(altIds.size() + 1, qsizetype(63)));
                altIds.insert(altLink, altId);
            } else {
                altId = *it;
                isAlternate = true;
            }
        }

        auto add = [&](int qty, bool extra) {
            if (qty <= 0)
                return;
            Item::ConsistsOf co;
            co.m_quantity = quint64(std::min(qty, 4095));
            co.m_itemIndex = partItem->index();
            co.m_colorIndex = color->index();
            co.m_extra = extra ? 1 : 0;
            co.m_isalt = isAlternate ? 1 : 0;
            co.m_altid = altId;
            co.m_cpart = 0;
            co.m_reserved = 0;
            result.push_back(co);
        };
        add(quantity, false);
        add(extraQuantity, true);
    }

    if (unknownItems) {
        qWarning() << "The inventory of" << item->id() << "has" << unknownItems
                   << "items that are not in the catalog database";
    }
    m_inventories.insert(item->index(), std::move(result));
}

} // namespace BrickLink

#include "moc_liveinventories.cpp"
