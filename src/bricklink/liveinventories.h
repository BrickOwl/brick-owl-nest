// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <span>
#include <vector>
#include <QtCore/QHash>
#include <QtCore/QObject>
#include <QtCore/QSet>
#include <QCoro/QCoroTask>

#include "bricklink/item.h"

namespace BrickLink {

// The Brick Owl catalog database has no inventories (part-outs): they are downloaded from
// the Brick Owl API (catalog/inventory) when they are needed, using the user's own API key.
// Downloaded inventories are cached on disk for 30 days, as they hardly ever change.
//
// Item::hasInventory() is true for all items of a type that may have an inventory, until
// the download shows that there is none. Item::consistsOf() is empty until load() is done.

class LiveInventories : public QObject
{
    Q_OBJECT

public:
    explicit LiveInventories(QObject *parent = nullptr);

    static bool supportsItemType(char itemTypeId);

    bool mayHaveInventory(const Item *item) const;
    bool isLoaded(const Item *item) const;
    bool isLoading(const Item *item) const;
    std::span<const Item::ConsistsOf, std::dynamic_extent> inventory(const Item *item) const;

    // Makes sure that the inventory is loaded, including the inventories of minifigures and
    // sets inside of it. Returns whether the item has an inventory; throws if the download fails.
    QCoro::Task<bool> load(const Item *item, bool withSubInventories = true);

    void clear();

signals:
    void inventoryLoaded(const BrickLink::Item *item);

private:
    QString cacheFileName(const Item *item) const;
    bool loadFromCache(const Item *item);
    void parse(const Item *item, const QByteArray &json);

    // item index -> inventory (an empty inventory means: the item has none)
    QHash<uint, std::vector<Item::ConsistsOf>> m_inventories;
    QSet<uint> m_loading;
};

} // namespace BrickLink
