// Copyright (C) 2004-2026 Robert Griebl
// SPDX-License-Identifier: GPL-3.0-only

#include <QtCore/QBuffer>
#include <QtCore/QXmlStreamReader>
#include <QtCore/QXmlStreamWriter>
#include <QtCore/QTimeZone>

#include "utility/utility.h"
#include "utility/exception.h"
#include "bricklink/core.h"
#include "bricklink/io.h"


static QDateTime parseESTDateTimeString(const QString &v)
{
    if (v.isEmpty())
        return { };

    //TOO SLOW: QDateTime::fromString(v + u" EST", u"M/d/yyyy h:mm:ss AP t"));
    //TOO SLOW: { QDate::fromString(v, u"M/d/yyyy"), QTime(0, 0), est };

    QStringList sl = QString(v).replace(u'/', u' ').replace(u':', u' ').split(u' ');
    if (sl.size() == 7) {
#if QT_CONFIG(timezone)
        static const QTimeZone est("EST");
#else
        static const QTimeZone est = QTimeZone::fromSecondsAheadOfUtc(-5 * 3600);
#endif

        int h = sl.at(3).toInt() % 12;
        if (sl.at(6) == u"PM")
            h += 12;
        return { { sl.at(2).toInt(), sl.at(0).toInt(), sl.at(1).toInt() },
                { h, sl.at(4).toInt(), sl.at(5).toInt() }, est };
    } else if (sl.size() == 3) {
        return { { sl.at(2).toInt(), sl.at(0).toInt(), sl.at(1).toInt() },
                { 0, 0, 0 }, Qt::UTC };
    } else {
        return { };
    }
}

// '<' and '>' are double escaped, but '&' isn't
static QString unescapeLtGt(const QString &str, bool enabled = true)
{
    if (enabled)
        return QString(str).replace(u"&lt;"_qs, u"<"_qs).replace(u"&gt;"_qs, u">"_qs);
    return str;
}


namespace BrickLink {

IO::ParseResult IO::fromBrickLinkXML(const QByteArray &data, Hint hint, const QDateTime &creationTime)
{
    //stopwatch loadXMLWatch("Load XML");

    const bool doubleEscapedComments = core()->isApiQuirkActive(ApiQuirk::InventoryCommentsAreDoubleEscaped);
    const bool doubleEscapedRemarks = core()->isApiQuirkActive(ApiQuirk::InventoryRemarksAreDoubleEscaped);
    // The remove(',') on QTY is a workaround for the broken Order XML generator: the QTY
    // field is generated with thousands-separators enabled (e.g. 1,752 instead of 1752)
    const bool qtyHasComma = (hint == Hint::Order) && core()->isApiQuirkActive(ApiQuirk::OrderQtyHasComma);

    ParseResult pr;
    QXmlStreamReader xml(data);
    QString rootName = u"INVENTORY"_qs;
    if (hint == Hint::Order)
        rootName = u"ORDER"_qs;

    QHash<QStringView, std::function<void(ParseResult &pr, const QString &value)>> rootTagHash;

    QHash<QStringView, std::function<void(Lot *, const QString &value)>> itemTagHash {
    { u"ITEMID",       [](auto *lot, auto &v) { lot->isIncomplete()->m_item_id = v.toLatin1(); } },
    { u"COLOR",        [](auto *lot, auto &v) { lot->isIncomplete()->m_color_id = v.toUInt(); } },
    { u"CATEGORY",     [](auto *lot, auto &v) { lot->isIncomplete()->m_category_id = v.toUInt(); } },
    { u"ITEMTYPE",     [](auto *lot, auto &v) { lot->isIncomplete()->m_itemtype_id = ItemType::idFromFirstCharInString(v); } },
    { u"MAXPRICE",     [=](auto *lot, auto &v) { if (int(hint) & int(Hint::Wanted)) lot->setPrice(Utility::fixFinite(v.toDouble())); } },
    { u"PRICE",        [](auto *lot, auto &v) { lot->setPrice(Utility::fixFinite(v.toDouble())); } },
    { u"BULK",         [](auto *lot, auto &v) { lot->setBulkQuantity(v.toInt()); } },
    { u"MINQTY",       [=](auto *lot, auto &v) { if (int(hint) & int(Hint::Wanted)) lot->setQuantity(QString(v).remove(u',').toInt()); } },
    { u"QTY",          [=](auto *lot, auto &v) { lot->setQuantity(qtyHasComma ? QString(v).remove(u',').toInt() : v.toInt()); } },
    { u"SALE",         [](auto *lot, auto &v) { lot->setSale(v.toInt()); } },
    { u"DESCRIPTION",  [=](auto *lot, auto &v) { lot->setComments(doubleEscapedComments ? unescapeLtGt(v) : v); } },
    { u"REMARKS",      [=](auto *lot, auto &v) { lot->setRemarks(doubleEscapedRemarks ? unescapeLtGt(v) : v); } },
    { u"TQ1",          [](auto *lot, auto &v) { lot->setTierQuantity(0, v.toInt()); } },
    { u"TQ2",          [](auto *lot, auto &v) { lot->setTierQuantity(1, v.toInt()); } },
    { u"TQ3",          [](auto *lot, auto &v) { lot->setTierQuantity(2, v.toInt()); } },
    { u"TP1",          [](auto *lot, auto &v) { lot->setTierPrice(0, Utility::fixFinite(v.toDouble())); } },
    { u"TP2",          [](auto *lot, auto &v) { lot->setTierPrice(1, Utility::fixFinite(v.toDouble())); } },
    { u"TP3",          [](auto *lot, auto &v) { lot->setTierPrice(2, Utility::fixFinite(v.toDouble())); } },
    // LOTID is ignored: a BrickLink lot id would be mistaken for a Brick Owl one
    { u"RETAIN",       [](auto *lot, auto &v) { lot->setRetain(v == u"Y"); } },
    { u"BUYERUSERNAME",[](auto *lot, auto &v) { lot->setReserved(v); } },
    { u"MYWEIGHT",     [](auto *lot, auto &v) { lot->setWeight(Utility::fixFinite(v.toDouble())); } },
    { u"MYCOST",       [](auto *lot, auto &v) { lot->setCost(Utility::fixFinite(v.toDouble())); } },
    { u"CONDITION",    [](auto *lot, auto &v) {
        lot->setCondition(v == u"N" ? Condition::New
                                    : Condition::Used); } },
    { u"SUBCONDITION", [](auto *lot, auto &v) {
        // 'M' for sealed is an historic artifact. BL called this 'MISB' back in the day
        lot->setSubCondition(v == u"C" ? SubCondition::Complete :
                             v == u"I" ? SubCondition::Incomplete :
                             v == u"M" ? SubCondition::Sealed : // legacy
                             v == u"S" ? SubCondition::Sealed
                                       : SubCondition::None); } },
    { u"STOCKROOM",    [](auto *lot, auto &v) {
        if ((v == u"Y") && (lot->stockroom() == Stockroom::None))
            lot->setStockroom(Stockroom::A); } },
    { u"STOCKROOMID",  [](auto *lot, auto &v) {
        lot->setStockroom(v == u"A" || v.isEmpty() ? Stockroom::A :
                          v == u"B" ? Stockroom::B :
                          v == u"C" ? Stockroom::C
                                    : Stockroom::None); } },
    { u"BASECURRENCYCODE", [&pr](auto *, auto &v) {
        if (!v.isEmpty()) {
            if (pr.currencyCode().isEmpty())
                pr.setCurrencyCode(v);
            else if (pr.currencyCode() != v)
                throw Exception("Multiple currencies in one XML file are not supported.");
        } } },
    };
    if (hint == Hint::Order) {
        itemTagHash.insert(u"ORDERBATCH", [](auto *lot, auto &v) { lot->setMarkerText(v); });
    }
    if (hint == Hint::Store) {
        // Both dates are in EST local time and follow DST.
        // QDateTime::fromString is slow, especially with time zones.
        // So we run a hand-crafted parser and convert to UTC right away.

        itemTagHash.insert(u"DATEADDED", [](auto *lot, auto &v) {
            // For whatever reason this is missing the time when added via the HTML or XML
            // interfaces, but has a time field, when added via the REST API
            lot->setDateAdded(parseESTDateTimeString(v));
        });
        itemTagHash.insert(u"DATELASTSOLD", [](auto *lot, auto &v) {
            lot->setDateLastSold(parseESTDateTimeString(v));
        });
    }

    try {
        bool foundRoot = false;

        while (true) {
            switch (xml.readNext()) {
            case QXmlStreamReader::StartElement: {
                auto tagName = xml.name();
                if (!foundRoot) { // check the root element
                    if (tagName.toString() != rootName)
                        throw Exception("Expected %1 as root element, but got: %2").arg(rootName).arg(tagName);
                    foundRoot = true;
                } else if (tagName == u"ITEM") {
                    auto *lot = new Lot();
                    auto inc = new Incomplete;
                    inc->m_color_id = 0;
                    inc->m_category_id = 0;
                    lot->setIncomplete(inc);

                    while (xml.readNextStartElement()) {
                        auto it = itemTagHash.find(xml.name());
                        if (it != itemTagHash.end())
                            (*it)(lot, xml.readElementText());
                        else
                            xml.skipCurrentElement();
                    }

                    // BrickLink XML files have BrickLink ids
                    core()->translateBrickLinkIds(lot->isIncomplete());

                    switch (core()->resolveIncomplete(lot, 0, creationTime)) {
                    case Core::ResolveResult::Fail: pr.incInvalidLotCount(); break;
                    case Core::ResolveResult::ChangeLog: pr.incFixedLotCount(); break;
                    default: break;
                    }
                    // BrickLink has no grades for used items, but Brick Owl needs one
                    if (lot->itemType() && !isValidCondition(lot->itemType(), lot->condition(), lot->subCondition()))
                        lot->setSubCondition(defaultSubCondition(lot->itemType(), lot->condition()));

                    pr.addLot(std::move(lot));
                } else {
                    auto it = rootTagHash.find(xml.name());
                    if (it != rootTagHash.end())
                        (*it)(pr, xml.readElementText());
                    else
                        xml.skipCurrentElement();
                }
                break;
            }
            case QXmlStreamReader::Invalid:
                throw Exception(xml.errorString());

            case QXmlStreamReader::EndDocument:
                if (!foundRoot)
                    throw Exception("Not a valid BrickLink XML file");

                if (pr.currencyCode().isEmpty())
                    pr.setCurrencyCode(u"USD"_qs);

                return pr;

            default:
                break;
            }
        }
    } catch (const Exception &e) {
        qsizetype pos = xml.characterOffset();
        QString context = QString::fromUtf8(data);
        auto lpos = context.lastIndexOf(u'\n', pos ? pos - 1 : 0) + 1;
        auto rpos = context.indexOf(u'\n', pos);
        context = context.mid(lpos, rpos == -1 ? context.size() : rpos - lpos);
        auto contextPos = pos - lpos - 1;

        QString msg = u"XML parse error at line %1, column %2: %3"_qs
                          .arg(xml.lineNumber()).arg(xml.columnNumber()).arg(e.errorString());

        qDebug().noquote().nospace() << msg << "\n\n  " << context << "\n  "
                                     << QString(contextPos, u' ') << u'^';

        throw Exception(msg.toHtmlEscaped() + u"<br><br><tt>"
                        + context.left(contextPos).toHtmlEscaped()
                        + u"<span style=\"background-color: " + QColor(Qt::red).name() + u"\">"
                        + context.mid(contextPos, 1).toHtmlEscaped()
                        + u"</span>"
                        + context.mid(contextPos + 1).toHtmlEscaped()
                        + u"</tt>");
    }
}

IO::ParseResult::ParseResult(const LotList &lots)
    : m_lots(lots)
    , m_ownLots(false)
{ }

IO::ParseResult::ParseResult(ParseResult &&pr) noexcept
    : m_lots(std::move(pr.m_lots))
    , m_currencyCode(std::move(pr.m_currencyCode))
    , m_ownLots(pr.m_ownLots)
    , m_invalidLotCount(pr.m_invalidLotCount)
    , m_fixedLotCount(pr.m_fixedLotCount)
    , m_differenceModeBase(std::move(pr.m_differenceModeBase))
{ }

IO::ParseResult::~ParseResult()
{
    if (m_ownLots)
        qDeleteAll(m_lots);
}

LotList IO::ParseResult::takeLots()
{
    Q_ASSERT(m_ownLots);
    m_ownLots = false;
    LotList result;
    std::swap(result, m_lots);
    return result;
}

void IO::ParseResult::addLot(Lot * &&lot)
{
    Q_ASSERT(m_ownLots);
    m_lots << lot;
}

void IO::ParseResult::addToDifferenceModeBase(const Lot *lot, const Lot &base)
{
    m_differenceModeBase.insert(lot, base);
}

static void fromPartInventoryInternal(IO::ParseResult &pr, const Item *item, const Color *color,
                                      int quantity, Condition condition, Status extraParts,
                                      PartOutTraits partOutTraits, Status status)
{
    const auto &parts = item->consistsOf();

    if (partOutTraits.testFlag(PartOutTrait::Instructions)) {
        if (const auto *instructions = core()->item('I', item->id())) {
            auto *lot = new Lot(instructions, core()->color(0));
            lot->setQuantity(quantity);
            lot->setCondition(condition);
            lot->setSubCondition(defaultSubCondition(lot->itemType(), condition));
            lot->setStatus(status);

            pr.addLot(std::move(lot));
        }
    }
    if (partOutTraits.testFlag(PartOutTrait::OriginalBox)) {
        if (const auto *originalBox = core()->item('O', item->id())) {
            auto *lot = new Lot(originalBox, core()->color(0));
            lot->setQuantity(quantity);
            lot->setCondition(condition);
            lot->setSubCondition(defaultSubCondition(lot->itemType(), condition));
            lot->setStatus(status);

            pr.addLot(std::move(lot));
        }
    }

    for (const Item::ConsistsOf &part : parts) {
        const Item *partItem = part.item();
        const Color *partColor = part.color();

        if (!partItem)
            continue;

        if ((!partOutTraits.testFlag(PartOutTrait::Alternates) && part.isAlternate())
                || (!partOutTraits.testFlag(PartOutTrait::CounterParts) && part.isCounterPart())) {
            continue;
        }

        if (color && color->id() && partItem->itemType()->hasColors()
                && partColor && (partColor->id() == 0)) {
            partColor = color;
        }

        const auto itemTypeId = part.item()->itemTypeId();
        if ((partOutTraits.testFlag(PartOutTrait::SetsInSet) && (itemTypeId == 'S'))
                || (partOutTraits.testFlag(PartOutTrait::Minifigs) && (itemTypeId == 'M'))) {
            fromPartInventoryInternal(pr, part.item(), part.color(), quantity * part.quantity(),
                                      condition, extraParts, partOutTraits, status);
            continue;
        }

        if (part.isExtra() && (extraParts == Status::Exclude))
            continue;

        bool addAsExtra = part.isExtra() && (extraParts == Status::Extra);

        bool found = false;
        for (auto *lot : pr.lots()) {
            if (partItem == lot->item() && (partColor == lot->color())
                    && (part.isAlternate() == lot->alternate())
                    && (part.alternateId() == lot->alternateId())
                    && (part.isCounterPart() == lot->counterPart())
                    && (addAsExtra == (lot->status() == Status::Extra))) {
                lot->setQuantity(lot->quantity() + quantity * part.quantity());
                found = true;
                break;
            }
        }
        if (!found) {
            Lot *lot = new Lot(partItem, partColor);
            lot->setQuantity(part.quantity() * quantity);
            bool isStickered = part.isCounterPart() && partItem->name().contains(u"(Sticker");
            lot->setCondition(isStickered ? Condition::Used : condition);
            // Brick Owl needs a grade for used parts: Good, unless the user changes it
            lot->setSubCondition(defaultSubCondition(partItem->itemType(), lot->condition()));
            if (addAsExtra)
                lot->setStatus(Status::Extra);
            else
                lot->setStatus(status);
            lot->setAlternate(part.isAlternate());
            lot->setAlternateId(part.alternateId());
            lot->setCounterPart(part.isCounterPart());

            pr.addLot(std::move(lot));
        }
    }
}

IO::ParseResult IO::fromPartInventory(const Item *item, const Color *color, int quantity,
                                      Condition condition, Status extraParts,
                                      PartOutTraits partOutTraits, Status status)
{
    ParseResult pr;
    fromPartInventoryInternal(pr, item, color, quantity, condition, extraParts, partOutTraits, status);
    return pr;
}

} // namespace BrickLink
