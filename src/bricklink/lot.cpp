// Copyright (C) 2004-2026 Robert Griebl
// SPDX-License-Identifier: GPL-3.0-only

#include <memory>
#include <QRegularExpression>
#include <QtCore/QCoreApplication>
#include <QtCore/QHash>

#include "bricklink/core.h"
#include "bricklink/lot.h"


namespace BrickLink {

Lot::Lot(const Item *item, const Color *color)
    : m_item(item)
    , m_color(color)
{ }

Lot::Lot(const Lot &copy)
{
    *this = copy;
}

Lot &Lot::operator=(const Lot &copy)
{
    if (this == &copy)
        return *this;

    m_item                = copy.m_item;
    m_color               = copy.m_color;

    m_incomplete.reset(copy.m_incomplete ? new Incomplete(*copy.m_incomplete.get())
                                         : nullptr);

    m_status              = copy.m_status;
    m_condition           = copy.m_condition;
    m_scondition          = copy.m_scondition;
    m_retain              = copy.m_retain;
    m_stockroom           = copy.m_stockroom;
    m_alternate           = copy.m_alternate;
    m_alt_id              = copy.m_alt_id;
    m_cpart               = copy.m_cpart;
    m_lot_id              = copy.m_lot_id;
    m_reserved            = copy.m_reserved;
    m_comments            = copy.m_comments;
    m_remarks             = copy.m_remarks;
    m_quantity            = copy.m_quantity;
    m_bulk_quantity       = copy.m_bulk_quantity;
    m_tier_quantity[0]    = copy.m_tier_quantity[0];
    m_tier_quantity[1]    = copy.m_tier_quantity[1];
    m_tier_quantity[2]    = copy.m_tier_quantity[2];
    m_sale                = copy.m_sale;
    m_price               = copy.m_price;
    m_cost                = copy.m_cost;
    m_tier_price[0]       = copy.m_tier_price[0];
    m_tier_price[1]       = copy.m_tier_price[1];
    m_tier_price[2]       = copy.m_tier_price[2];
    m_weight              = copy.m_weight;
    m_markerText          = copy.m_markerText;
    m_markerColor         = copy.m_markerColor;
    m_dateAdded           = copy.m_dateAdded;
    m_dateLastSold        = copy.m_dateLastSold;

    return *this;
}

void Lot::setItem(const Item *i)
{
    m_item = i;

    if (m_item && m_color && m_incomplete)
        m_incomplete.reset();
}

void Lot::setColor(const Color *c)
{
    m_color = c;

    if (m_item && m_color && m_incomplete)
        m_incomplete.reset();
}

bool Lot::operator==(const Lot &cmp) const
{
    return (!m_incomplete && !cmp.m_incomplete)
            && (m_item             == cmp.m_item)
            && (m_color            == cmp.m_color)
            && (m_status           == cmp.m_status)
            && (m_condition        == cmp.m_condition)
            && (m_scondition       == cmp.m_scondition)
            && (m_retain           == cmp.m_retain)
            && (m_stockroom        == cmp.m_stockroom)
            && (m_lot_id           == cmp.m_lot_id)
            && (m_reserved         == cmp.m_reserved)
            && (m_comments         == cmp.m_comments)
            && (m_remarks          == cmp.m_remarks)
            && (m_quantity         == cmp.m_quantity)
            && (m_bulk_quantity    == cmp.m_bulk_quantity)
            && (m_tier_quantity[0] == cmp.m_tier_quantity[0])
            && (m_tier_quantity[1] == cmp.m_tier_quantity[1])
            && (m_tier_quantity[2] == cmp.m_tier_quantity[2])
            && (m_sale             == cmp.m_sale)
            && qFuzzyCompare(m_price,         cmp.m_price)
            && qFuzzyCompare(m_cost,          cmp.m_cost)
            && qFuzzyCompare(m_tier_price[0], cmp.m_tier_price[0])
            && qFuzzyCompare(m_tier_price[1], cmp.m_tier_price[1])
            && qFuzzyCompare(m_tier_price[2], cmp.m_tier_price[2])
            && qFuzzyCompare(m_weight,        cmp.m_weight)
            && (m_markerText       == cmp.m_markerText)
            && (m_markerColor      == cmp.m_markerColor)
            && (m_dateAdded        == cmp.m_dateAdded)
            && (m_dateLastSold     == cmp.m_dateLastSold);
}

void Lot::save(QDataStream &ds) const
{
    ds << QByteArray("II") << qint32(5)
       << itemId()
       << (itemType() ? itemType()->id() : ItemType::InvalidId)
       << (color() ? color()->id() : Color::InvalidId)
       << qint8(m_status) << qint8(m_condition) << qint8(m_scondition) << qint8(m_retain ? 1 : 0)
       << qint8(m_stockroom) << m_lot_id << m_reserved << m_comments << m_remarks
       << m_quantity << m_bulk_quantity
       << m_tier_quantity[0] << m_tier_quantity[1] << m_tier_quantity[2]
       << m_sale << m_price << m_cost
       << m_tier_price[0] << m_tier_price[1] << m_tier_price[2]
       << m_weight
       << m_markerText << m_markerColor
       << m_dateAdded << m_dateLastSold;
}

Lot *Lot::restore(QDataStream &ds, uint startChangelogAt)
{
    std::unique_ptr<Lot> lot;

    QByteArray tag;
    qint32 version { };
    ds >> tag >> version;
    if ((ds.status() != QDataStream::Ok) || (tag != "II") || (version != 5))
        return nullptr;

    QByteArray itemId;
    uint colorId = 0;
    char itemTypeId = 0;

    ds >> itemId >> itemTypeId >> colorId;

    if (ds.status() != QDataStream::Ok)
        return nullptr;

    if (startChangelogAt) {
        const QByteArray itemTypeAndId = itemTypeId + itemId;
        QByteArray newId = core()->applyItemChangeLog(itemTypeAndId, startChangelogAt, { });
        if (newId != itemTypeAndId) {
            itemTypeId = newId.at(0);
            itemId = newId.mid(1);
        }
        colorId = core()->applyColorChangeLog(colorId, startChangelogAt, { });
    }

    auto item = core()->item(itemTypeId, itemId);
    auto color = core()->color(colorId);

    lot = std::make_unique<Lot>(item, color);
    if (!item || !color) {
        auto *inc = new Incomplete;
        if (!item) {
            inc->m_item_id = itemId;
            inc->m_itemtype_id = itemTypeId;
        }
        if (!color) {
            inc->m_color_id = colorId;
            inc->m_color_name = u"BL #"_qs + QString::number(colorId);
        }
        lot->setIncomplete(inc);
    }

    // alternate, cpart and altid are left out on purpose!

    qint8 status = 0, cond = 0, scond = 0, retain = 0, stockroom = 0;
    ds >> status >> cond >> scond >> retain >> stockroom
        >> lot->m_lot_id >> lot->m_reserved >> lot->m_comments >> lot->m_remarks
        >> lot->m_quantity >> lot->m_bulk_quantity
        >> lot->m_tier_quantity[0] >> lot->m_tier_quantity[1] >> lot->m_tier_quantity[2]
        >> lot->m_sale >> lot->m_price >> lot->m_cost
        >> lot->m_tier_price[0] >> lot->m_tier_price[1] >> lot->m_tier_price[2]
        >> lot->m_weight >> lot->m_markerText >> lot->m_markerColor
        >> lot->m_dateAdded >> lot->m_dateLastSold;

    if (ds.status() != QDataStream::Ok)
        return nullptr;

    lot->m_status = static_cast<Status>(status);
    lot->m_condition = static_cast<Condition>(cond);
    lot->m_scondition = static_cast<SubCondition>(scond);
    lot->m_retain = (retain);
    lot->m_stockroom = static_cast<Stockroom>(stockroom);

    return lot.release();
}


// Which Brick Owl conditions are allowed for which item type, from catalog/condition_list.
// The item types are Brick Owl Nest's type letters (see BrickOwlImport::typeInfos()).
QVector<SubCondition> validSubConditions(const ItemType *itemType, Condition condition)
{
    using SC = SubCondition;
    static const QVector<SC> usedGrades = { SC::LikeNew, SC::Good, SC::Acceptable };
    const char t = itemType ? itemType->id() : 'P';
    const bool isNew = (condition == Condition::New);

    switch (t) {
    case 'S': // sets
        return isNew ? QVector<SC> { SC::Sealed, SC::Complete, SC::Incomplete }
                     : QVector<SC> { SC::Complete, SC::Incomplete };
    case 'G': // gear can be anything
        return isNew ? QVector<SC> { SC::None, SC::Sealed, SC::Complete, SC::Incomplete }
                     : QVector<SC> { SC::Complete, SC::Incomplete, SC::LikeNew, SC::Good, SC::Acceptable };
    case 'O': // packaging is never new
        return isNew ? QVector<SC> { }
                     : QVector<SC> { SC::Incomplete, SC::LikeNew, SC::Good, SC::Acceptable };
    default:  // parts, minifigures, stickers, instructions, minibuilds
        return isNew ? QVector<SC> { SC::None } : usedGrades;
    }
}

bool isValidCondition(const ItemType *itemType, Condition condition, SubCondition subCondition)
{
    return validSubConditions(itemType, condition).contains(subCondition);
}

static SubCondition s_defaultUsedGrade = SubCondition::Good;

SubCondition defaultUsedGrade()
{
    return s_defaultUsedGrade;
}

void setDefaultUsedGrade(SubCondition grade)
{
    if ((grade == SubCondition::LikeNew) || (grade == SubCondition::Good)
            || (grade == SubCondition::Acceptable)) {
        s_defaultUsedGrade = grade;
    }
}

SubCondition defaultSubCondition(const ItemType *itemType, Condition condition)
{
    const auto valid = validSubConditions(itemType, condition);
    if (valid.isEmpty() || valid.contains(SubCondition::None))
        return SubCondition::None;
    if ((condition == Condition::Used) && valid.contains(s_defaultUsedGrade))
        return s_defaultUsedGrade;
    return valid.constFirst();
}

QByteArray brickOwlCondition(Condition condition, SubCondition subCondition)
{
    const bool isNew = (condition == Condition::New);
    switch (subCondition) {
    case SubCondition::None:       return isNew ? "new" : "";
    case SubCondition::Sealed:     return isNew ? "news" : "";
    case SubCondition::Complete:   return isNew ? "newc" : "usedc";
    case SubCondition::Incomplete: return isNew ? "newi" : "usedi";
    case SubCondition::LikeNew:    return isNew ? "" : "usedn";
    case SubCondition::Good:       return isNew ? "" : "usedg";
    case SubCondition::Acceptable: return isNew ? "" : "useda";
    default:                       return "";
    }
}

bool fromBrickOwlCondition(QByteArrayView code, Condition *condition, SubCondition *subCondition)
{
    static const QHash<QByteArray, std::pair<Condition, SubCondition>> codes = {
        { "new",   { Condition::New,  SubCondition::None } },
        { "news",  { Condition::New,  SubCondition::Sealed } },
        { "newc",  { Condition::New,  SubCondition::Complete } },
        { "newi",  { Condition::New,  SubCondition::Incomplete } },
        { "usedc", { Condition::Used, SubCondition::Complete } },
        { "usedi", { Condition::Used, SubCondition::Incomplete } },
        { "usedn", { Condition::Used, SubCondition::LikeNew } },
        { "usedg", { Condition::Used, SubCondition::Good } },
        { "useda", { Condition::Used, SubCondition::Acceptable } },
    };
    auto it = codes.constFind(code.toByteArray());
    if (it == codes.cend())
        return false;
    if (condition)
        *condition = it->first;
    if (subCondition)
        *subCondition = it->second;
    return true;
}

QString subConditionName(SubCondition subCondition)
{
    switch (subCondition) {
    case SubCondition::Sealed:     return QCoreApplication::translate("BrickLink", "Sealed");
    case SubCondition::Complete:   return QCoreApplication::translate("BrickLink", "Complete");
    case SubCondition::Incomplete: return QCoreApplication::translate("BrickLink", "Incomplete");
    case SubCondition::LikeNew:    return QCoreApplication::translate("BrickLink", "Like New");
    case SubCondition::Good:       return QCoreApplication::translate("BrickLink", "Good");
    case SubCondition::Acceptable: return QCoreApplication::translate("BrickLink", "Acceptable");
    default:                       return { };
    }
}

} // namespace BrickLink
