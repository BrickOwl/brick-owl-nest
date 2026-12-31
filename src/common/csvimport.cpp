// Copyright (C) 2004-2026 Robert Griebl
// SPDX-License-Identifier: GPL-3.0-only

#include <cmath>
#include <limits>
#include <memory>

#include "csvimport.h"

#include "bricklink/core.h"
#include "bricklink/item.h"
#include "bricklink/color.h"
#include "bricklink/lot.h"
#include "bricklink/itemtype.h"
#include "utility/utility.h"

#include <QCoreApplication>
#include <QRegularExpression>

using namespace Qt::StringLiterals;

namespace CsvImport {

static QString cleanNumber(const QString &s)
{
    // remove spaces, currency symbols, percent signs and the Swiss thousands separators
    QString result;
    result.reserve(s.size());
    for (const QChar c : s) {
        if (!c.isSpace() && (c.category() != QChar::Symbol_Currency)
                && (c != u'%') && (c != u'\'') && (c != u'\u2019')) {
            result.append(c);
        }
    }
    return result;
}

// Which character is the decimal separator in these cells? The system's locale alone is no help:
// most files come from web sites and not from this computer, and mistaking the point in 0.050 for
// a thousands separator makes that price 1000 times too high.
static QChar detectDecimalPoint(const QStringList &cells, const QLocale &locale)
{
    int points = 0;
    int commas = 0;
    bool hasAmbiguousPoint = false;

    for (const QString &cell : cells) {
        const QString s = cleanNumber(cell);
        const qsizetype lastPoint = s.lastIndexOf(u'.');
        const qsizetype lastComma = s.lastIndexOf(u',');
        if ((lastPoint < 0) && (lastComma < 0))
            continue;

        if ((lastPoint >= 0) && (lastComma >= 0)) { // 1,234.50 or 1.234,50
            ++((lastPoint > lastComma) ? points : commas);
            continue;
        }
        const bool isPoint = (lastPoint >= 0);
        const qsizetype pos = isPoint ? lastPoint : lastComma;
        if (s.count(s.at(pos)) > 1) { // 1.234.567
            ++(isPoint ? commas : points);
        } else if (((s.size() - pos - 1) != 3) || (pos == 0) || s.startsWith(u'0') || (pos > 3)) {
            ++(isPoint ? points : commas);
        } else if (isPoint) { // 1.250
            hasAmbiguousPoint = true;
        }
    }
    if (points != commas)
        return (points > commas) ? u'.' : u',';
    // prices are often written with 3 decimals, but hardly ever as a list of only whole thousands
    if (hasAmbiguousPoint)
        return u'.';
    return (locale.decimalPoint() == u",") ? u',' : u'.';
}

static double toDouble(const QString &cell, QChar decimalPoint)
{
    static const QRegularExpression groupedPoint(u"^[+-]?[1-9]\\d{0,2}(,\\d{2,3})*,\\d{3}(\\.\\d*)?$"_qs);
    static const QRegularExpression groupedComma(u"^[+-]?[1-9]\\d{0,2}(\\.\\d{2,3})*\\.\\d{3}(,\\d*)?$"_qs);

    const bool isPoint = (decimalPoint == u'.');
    QString s = cleanNumber(cell);
    if ((isPoint ? groupedPoint : groupedComma).match(s).hasMatch())
        s.remove(isPoint ? u',' : u'.');
    s.replace(u',', u'.'); // a 0.050 is still a 0.05, even if the rest of the file uses commas
    return Utility::fixFinite(s.toDouble());
}

static int toInt(const QString &cell, QChar decimalPoint)
{
    const double d = toDouble(cell, decimalPoint);
    return (std::abs(d) < double(std::numeric_limits<int>::max())) ? qRound(d) : 0;
}

BrickLink::IO::ParseResult toLots(const QList<QStringList> &rows, const QList<Field> &mapping,
                                  const Options &options)
{
    using namespace BrickLink;
    IO::ParseResult pr;

    QChar decimalPoint = (options.locale.decimalPoint() == u",") ? u',' : u'.';
    if (options.detectDecimalPoint) {
        QStringList cells;
        for (qsizetype r = (options.firstRowIsHeader ? 1 : 0); r < rows.size(); ++r) {
            const QStringList &row = rows.at(r);
            for (qsizetype c = 0; c < row.size() && c < mapping.size(); ++c) {
                if ((mapping.at(c) == Field::Price) || (mapping.at(c) == Field::Cost))
                    cells << row.at(c);
            }
        }
        decimalPoint = detectDecimalPoint(cells, options.locale);
    }

    for (qsizetype r = (options.firstRowIsHeader ? 1 : 0); r < rows.size(); ++r) {
        const QStringList &row = rows.at(r);

        auto lot = std::make_unique<Lot>();
        auto inc = std::make_unique<Incomplete>();
        inc->m_category_id = 0;
        inc->m_itemtype_id = ItemType::idFromFirstCharInString(QString(QChar::fromLatin1(options.defaultItemType)));

        bool hasIdentity = false;   // did this row name an item at all?
        QString unknownPcc;

        for (qsizetype c = 0; c < row.size() && c < mapping.size(); ++c) {
            const Field field = mapping.at(c);
            if (field == Field::Ignore)
                continue;
            const QString cell = row.at(c).trimmed();
            if (cell.isEmpty())
                continue;

            switch (field) {
            case Field::ItemId:
                inc->m_item_id = cell.toLatin1();
                hasIdentity = true;
                break;
            case Field::ItemType:
                inc->m_itemtype_id = ItemType::idFromFirstCharInString(cell);
                break;
            case Field::ColorId: {
                bool ok = false;
                if (const uint id = cell.toUInt(&ok); ok)
                    inc->m_color_id = id;
                else if (inc->m_color_name.isEmpty())
                    inc->m_color_name = cell;
                break;
            }
            case Field::ColorName:
                inc->m_color_name = cell;
                break;
            case Field::Pcc: {
                const auto [item, color] = core()->partColorCode(cell.toUInt());
                if (item && color) {
                    inc->m_item_id = item->id();
                    inc->m_color_id = color->id();
                    inc->m_itemtype_id = ItemType::idFromFirstCharInString(u"P"_qs);
                } else {
                    unknownPcc = cell;
                }
                hasIdentity = true;
                break;
            }
            case Field::Condition: {
                Condition cond = cell.startsWith(u'N', Qt::CaseInsensitive) ? Condition::New
                                                                            : Condition::Used;
                SubCondition subCond = SubCondition::None;
                fromBrickOwlCondition(cell.toLower().toLatin1(), &cond, &subCond); // e.g. "usedg"
                lot->setCondition(cond);
                lot->setSubCondition(subCond);
                break;
            }
            case Field::Quantity: lot->setQuantity(toInt(cell, decimalPoint)); break;
            case Field::Bulk:     lot->setBulkQuantity(toInt(cell, decimalPoint)); break;
            case Field::Sale:     lot->setSale(toInt(cell, decimalPoint)); break;
            case Field::Price:    lot->setPrice(toDouble(cell, decimalPoint)); break;
            case Field::Cost:     lot->setCost(toDouble(cell, decimalPoint)); break;
            case Field::Comments: lot->setComments(cell); break;
            case Field::Remarks:  lot->setRemarks(cell); break;
            case Field::Ignore:   break;
            }
        }

        if (!hasIdentity)
            continue;

        if (inc->m_item_id.isEmpty() && !unknownPcc.isEmpty())
            inc->m_item_id = "LEGO:" + unknownPcc.toLatin1(); // not in the catalog

        if (inc->m_color_id == Color::InvalidId) {
            static const QStringList noColor = {
                u"-"_qs, u"n/a"_qs, u"none"_qs, u"no color"_qs, u"no colour"_qs,
                u"not applicable"_qs, u"(not applicable)"_qs, u"[no color/any color]"_qs,
            };
            if (inc->m_color_name.isEmpty() || noColor.contains(inc->m_color_name.toLower()))
                inc->m_color_id = 0;
            else if (const Color *col = core()->colorFromName(inc->m_color_name))
                inc->m_color_id = col->id();
            // else: the lot is flagged as invalid, instead of silently losing the color
        }

        lot->setIncomplete(inc.release());

        auto resolved = core()->resolveIncomplete(lot.get(), 0, options.creationTime);
        // sets, minifigures etc. have no color, no matter what the file says
        if ((resolved == Core::ResolveResult::Fail) && lot->item() && !lot->color()
                && !lot->itemType()->hasColors()) {
            if (const Color *col = core()->color(0)) {
                lot->setColor(col);
                resolved = Core::ResolveResult::Direct;
            }
        }
        // the file might not have a grade, but Brick Owl needs one for used items
        if (lot->itemType() && !isValidCondition(lot->itemType(), lot->condition(), lot->subCondition()))
            lot->setSubCondition(defaultSubCondition(lot->itemType(), lot->condition()));

        switch (resolved) {
        case Core::ResolveResult::Fail:      pr.incInvalidLotCount(); break;
        case Core::ResolveResult::ChangeLog: pr.incFixedLotCount(); break;
        case Core::ResolveResult::Direct:    break;
        }
        pr.addLot(lot.release());
    }
    return pr;
}

QString displayName(Field field)
{
    switch (field) {
    case Field::Ignore:    return QCoreApplication::translate("CsvImport", "(ignore)");
    case Field::ItemId:    return QCoreApplication::translate("CsvImport", "Item Id");
    case Field::ItemType:  return QCoreApplication::translate("CsvImport", "Item Type");
    case Field::ColorId:   return QCoreApplication::translate("CsvImport", "Color Id");
    case Field::ColorName: return QCoreApplication::translate("CsvImport", "Color Name");
    case Field::Pcc:       return QCoreApplication::translate("CsvImport", "LEGO Element Id (PCC)");
    case Field::Condition: return QCoreApplication::translate("CsvImport", "Condition");
    case Field::Quantity:  return QCoreApplication::translate("CsvImport", "Quantity");
    case Field::Price:     return QCoreApplication::translate("CsvImport", "Price");
    case Field::Cost:      return QCoreApplication::translate("CsvImport", "Cost");
    case Field::Bulk:      return QCoreApplication::translate("CsvImport", "Bulk Quantity");
    case Field::Sale:      return QCoreApplication::translate("CsvImport", "Sale Percent");
    case Field::Comments:  return QCoreApplication::translate("CsvImport", "Comments");
    case Field::Remarks:   return QCoreApplication::translate("CsvImport", "Remarks");
    }
    return { };
}

QList<Field> allFields()
{
    return { Field::Ignore, Field::ItemId, Field::ItemType, Field::ColorId, Field::ColorName,
             Field::Pcc, Field::Condition, Field::Quantity, Field::Price, Field::Cost,
             Field::Bulk, Field::Sale, Field::Comments, Field::Remarks };
}

} // namespace CsvImport
