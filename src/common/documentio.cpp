// Copyright (C) 2004-2026 Robert Griebl
// SPDX-License-Identifier: GPL-3.0-only

#include <memory>

#include <QtGui/QGuiApplication>
#include <QtGui/QCursor>
#include <QFileInfo>
#include <QDir>
#include <QStringView>
#include <QTemporaryFile>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <QStringConverter>
#include <QDebug>

#include "utility/exception.h"
#include "utility/utility.h"
#include "utility/stopwatch.h"
#include "utility/csvtokenizer.h"
#include "minizip/minizip.h"
#include "bricklink/core.h"
#include "bricklink/io.h"
#include "bricklink/order.h"
#include "bricklink/store.h"
#include "bricklink/wantedlist.h"

#include "common/document.h"
#include "common/documentmodel.h"
#include "common/documentio.h"
#include "common/uihelpers.h"


QList<QPair<QString, QStringList>> DocumentIO::nameFiltersForBrickLinkXML()
{
    return { { u"BrickLink XML"_qs, {  u"xml"_qs } } };
}

QList<QPair<QString, QStringList>> DocumentIO::nameFiltersForBrickStoreXML()
{
    return { { tr("BrickStore Files"), { u"bsx"_qs } } };
}

QList<QPair<QString, QStringList>> DocumentIO::nameFiltersForNest()
{
    return { { tr("Brick Owl Nest Files"), { u"nest"_qs } } };
}

QList<QPair<QString, QStringList>> DocumentIO::nameFiltersForCsv()
{
    return { { tr("CSV Files"), { u"csv"_qs } } };
}

QList<QPair<QString, QStringList>> DocumentIO::nameFiltersForLDraw()
{
    return {
        { tr("All Models"), { u"dat"_qs, u"ldr"_qs, u"mpd"_qs, u"io"_qs } },
        { tr("LDraw Models"), { u"dat"_qs, u"ldr"_qs, u"mpd"_qs } },
        { tr("BrickLink Studio Models"), { u"io"_qs } }
    };
}

Document *DocumentIO::importBrickLinkStore(BrickLink::Store *store)
{
    Q_ASSERT(store);

    BrickLink::IO::ParseResult pr;
    const auto lots = store->lots();
    for (const auto *lot : lots)
        pr.addLot(new Lot(*lot));
    pr.setCurrencyCode(store->currencyCode());

    auto *document = Document::create(new DocumentModel(std::move(pr)));
    document->setTitle(tr("Store %1").arg(QLocale().toString(store->lastUpdated(), QLocale::ShortFormat)));
    document->setThumbnail(u"bricklink-store"_qs);
    return document;
}

Document *DocumentIO::importBrickLinkOrder(BrickLink::Order *order)
{
    Q_ASSERT(order);

    BrickLink::IO::ParseResult pr;
    const auto lots = order->loadLots();
    for (auto *lot : lots)
        pr.addLot(std::move(lot));
    pr.setCurrencyCode(order->currencyCode());

    auto *document = Document::create(new DocumentModel(std::move(pr)));
    document->setOrder(order);
    document->setTitle(tr("Order %1 (%2)").arg(order->id(), order->otherParty()));
    document->setThumbnail(u"view-financial-list"_qs);
    return document;
}

Document *DocumentIO::importBrickLinkWantedList(BrickLink::WantedList *wantedList)
{
    Q_ASSERT(wantedList);

    BrickLink::IO::ParseResult pr;
    const auto &lots = wantedList->lots();
    for (const auto *lot : lots)
        pr.addLot(new Lot(*lot));

    auto *document = Document::create(new DocumentModel(std::move(pr)));
    QString name = wantedList->name().isEmpty() ? QString::number(wantedList->id())
                                                : wantedList->name();
    document->setTitle(tr("Wishlist %1").arg(name));
    document->setThumbnail(u"love-amarok"_qs);
    return document;
}

QCoro::Task<Document *> DocumentIO::importBrickLinkXML(QString fileName)
{
    QString fn = fileName;
    if (fn.isEmpty()) {
        if (auto f = co_await UIHelpers::getOpenFileName(DocumentIO::nameFiltersForBrickLinkXML(),
                                                         tr("Import File"))) {
            fn = *f;
        }
    }
    if (fn.isEmpty())
        co_return nullptr;

    QString error;
    try {
        co_return loadBrickLinkXML(fn);
    } catch (const Exception &e) {
        error = e.errorString(); // co_await is not allowed inside a catch handler
    }
    co_await UIHelpers::warning(error);
    co_return nullptr;
}

Document *DocumentIO::loadBrickLinkXML(const QString &fileName)
{
    QFile f(fileName);
    if (!f.open(QIODevice::ReadOnly))
        throw Exception(tr("Could not open file %1 for reading.").arg(CMB_BOLD(fileName)));

    try {
        auto result = BrickLink::IO::fromBrickLinkXML(f.readAll(),
                                                      BrickLink::IO::Hint::PlainOrWanted,
                                                      f.fileTime(QFile::FileModificationTime));
        auto *document = Document::create(new DocumentModel(std::move(result))); // Document owns the items now
        document->setTitle(tr("Import of %1").arg(QFileInfo(fileName).fileName()));
        return document;

    } catch (const Exception &e) {
        throw Exception(tr("Could not parse the XML data.") + u"<br><br>" + e.errorString());
    }
}

Document *DocumentIO::loadCSV(const QString &fileName, const QList<CsvImport::Field> &mapping,
                              QChar delimiter, QChar quote,
                              std::optional<QStringConverter::Encoding> encoding,
                              const CsvImport::Options &options)
{
    QFile f(fileName);
    if (!f.open(QIODevice::ReadOnly))
        throw Exception(tr("Could not open file %1 for reading.").arg(CMB_BOLD(fileName)));

    try {
        const QByteArray bytes = f.readAll();
        // "Automatic": honour a BOM, otherwise fall back to UTF-8 (Qt cannot reliably
        // detect legacy 8-bit code pages, so let the caller override for those).
        const auto enc = encoding.value_or(QStringConverter::encodingForData(bytes)
                                               .value_or(QStringConverter::Utf8));
        const QString text = QStringDecoder(enc).decode(bytes);

        const CsvTokenizer::ParseResult tokens = CsvTokenizer::tokenize(text, delimiter, quote);

        CsvImport::Options opts = options;
        opts.creationTime = f.fileTime(QFile::FileModificationTime);
        auto result = CsvImport::toLots(tokens.rows, mapping, opts);
        if (!opts.currencyCode.isEmpty())
            result.setCurrencyCode(opts.currencyCode);

        auto *document = Document::create(new DocumentModel(std::move(result))); // Document owns the items now
        document->setTitle(tr("Import of %1").arg(QFileInfo(fileName).fileName()));
        return document;

    } catch (const Exception &e) {
        throw Exception(tr("Could not parse the CSV data.") + u"<br><br>" + e.errorString());
    }
}

QCoro::Task<Document *> DocumentIO::importLDrawModel(QString fileName)
{
    QString fn = fileName;
    if (fn.isEmpty()) {
        if (auto f = co_await UIHelpers::getOpenFileName(DocumentIO::nameFiltersForLDraw(),
                                                         tr("Import File"))) {
            fn = *f;
        }
    }
    if (fn.isEmpty())
        co_return nullptr;

    QString error;
    try {
        co_return loadLDrawModel(fn);
    } catch (const Exception &e) {
        error = e.errorString(); // co_await is not allowed inside a catch handler
    }
    co_await UIHelpers::warning(tr("Failed to import the LDraw/Studio model %1")
                                .arg(QFileInfo(fn).fileName()) + u":<br><br>" + error);
    co_return nullptr;
}

Document *DocumentIO::loadLDrawModel(const QString &fileName)
{
    std::unique_ptr<QFile> f;
    bool isStudio = fileName.endsWith(u".io");

    if (isStudio) {
        stopwatch unpack("unpack/decrypt studio zip");

        // this is a zip file - unpack the encrypted model2.ldr (pw: soho0909)

        f = std::make_unique<QTemporaryFile>();

        if (!f->open(QIODevice::ReadWrite))
            throw Exception(f.get(), tr("Could not create a temporary file to unpack the Studio model"));

        try {
            MiniZip::unzip(fileName, f.get(), "model2.ldr", "soho0909");
            f->close();
        } catch (const Exception &e) {
            throw Exception(tr("Could not open the Studio ZIP container") + u": " + e.errorString());
        }
    } else {
        f = std::make_unique<QFile>(fileName);
    }

    if (!f->open(QIODevice::ReadOnly))
        throw Exception(f.get(), tr("Could not open LDraw file for reading"));

    auto restoreCursor = qScopeGuard(QGuiApplication::restoreOverrideCursor);
    QGuiApplication::setOverrideCursor(QCursor(Qt::WaitCursor));

    BrickLink::IO::ParseResult pr;

    if (!DocumentIO::parseLDrawModel(f.get(), isStudio, pr) || !pr.hasLots())
        throw Exception(tr("Could not parse the LDraw data"));

    auto *document = Document::create(new DocumentModel(std::move(pr))); // Document owns the items now
    document->setTitle(tr("Import of %1").arg(QFileInfo(fileName).fileName()));
    return document;
}

bool DocumentIO::parseLDrawModel(QFile *f, bool isStudio, BrickLink::IO::ParseResult &pr)
{
    QVector<QString> recursion_detection;
    QHash<QString, QVector<Lot *>> subCache;
    QVector<Lot *> ldrawLots;

    {
        stopwatch parse("parse ldraw model");

        if (!parseLDrawModelInternal(f, isStudio, QString(), ldrawLots, subCache, recursion_detection))
            return false;
    }
    {
        stopwatch consolidate("removing duplicates");
        // remove duplicate lot pointers that get added due to sub-module caching
        for (int i = 0; i < ldrawLots.count(); ++i) {
            if (auto *lot = ldrawLots[i]) {
                for (int j = i + 1; j < ldrawLots.count(); ++j) {
                    if (auto *&otherLot = ldrawLots[j]) {
                        if (lot == otherLot) {
                            lot->setQuantity(lot->quantity() + 1);
                            otherLot = nullptr;
                        }
                    }
                }
            }
        }
    }
    {
        stopwatch consolidate("consolidate ldraw model");
        // consolidate everything
        for (int i = 0; i < ldrawLots.count(); ++i) {
            if (auto *lot = ldrawLots[i]) {
                if (lot->isIncomplete())
                    pr.incInvalidLotCount();

                for (int j = i + 1; j < ldrawLots.count(); ++j) {
                    if (auto *&otherLot = ldrawLots[j]) {
                        bool mergeable = false;

                        if (!lot->isIncomplete() && !otherLot->isIncomplete()) {
                            // item AND color are non-null and match
                            mergeable = (lot->item() == otherLot->item())
                                        && (lot->color() == otherLot->color());

                        } else if (lot->isIncomplete() && otherLot->isIncomplete()) {
                            // either item AND color are null on both, or one is non-null and matches
                            if ((lot->item() == otherLot->item()) && (lot->color() == otherLot->color()))
                                mergeable = (*lot->isIncomplete() == *otherLot->isIncomplete());
                        }

                        if (mergeable) {
                            lot->setQuantity(lot->quantity() + otherLot->quantity());
                            delete otherLot;
                            otherLot = nullptr;
                        }
                    }
                }
                pr.addLot(std::move(lot));
            }
        }
    }
    return true;
}

bool DocumentIO::parseLDrawModelInternal(QFile *f, bool isStudio, const QString &modelName,
                                         QVector<Lot *> &lots,
                                         QHash<QString, QVector<Lot *>> &subCache,
                                         QVector<QString> &recursionDetection)
{
    auto it = subCache.constFind(modelName);
    if (it != subCache.cend()) {
        lots = it.value();
        return true;
    }

    if (recursionDetection.contains(modelName))
        return false;
    recursionDetection.append(modelName);

    QStringList searchpath;
    bool is_mpd = false;
    int current_mpd_index = -1;
    QString current_mpd_model;
    bool is_mpd_model_found = false;

    searchpath.append(QFileInfo(*f).dir().absolutePath());

    if (f->isOpen()) {
        QTextStream in(f);
        QString line;

        while (!(line = in.readLine()).isNull()) {
            if (line.isEmpty())
                continue;

            if (line.at(0) == u'0') {
                const auto split = QStringView{line}.split(u' ', Qt::SkipEmptyParts);
                auto strPosition = [line](QStringView sv) { return sv.constData() - line.constData(); };

                if ((split.count() >= 3) && (split.at(1) == u"FILE")) {
                    is_mpd = true;
                    current_mpd_model = line.mid(strPosition(split.at(2))).toLower();
                    current_mpd_index++;

                    if (is_mpd_model_found)
                        break;

                    if ((current_mpd_model == modelName.toLower()) || (modelName.isEmpty() && (current_mpd_index == 0)))
                        is_mpd_model_found = true;

                    if (f->isSequential())
                        return false; // we need to seek!
                }

            } else if (line.at(0) == u'1') {
                if (is_mpd && !is_mpd_model_found)
                    continue;
                const auto split = QStringView{line}.split(u' ', Qt::SkipEmptyParts);
                auto strPosition = [line](QStringView sv) { return sv.constData() - line.constData(); };

                if (split.count() >= 15) {
                    uint colid = split.at(1).toUInt();
                    QString partname = line.mid(strPosition(split.at(14))).toLower();

                    QString partid = partname;
                    partid.truncate(partid.lastIndexOf(u'.'));

                    // LDraw part names are mostly the same as BrickLink's, else LEGO design ids
                    const BrickLink::Item *itemp = BrickLink::core()->itemFromBrickLinkId('P', partid.toLatin1());
                    if (!itemp)
                        itemp = BrickLink::core()->itemFromDesignId(partid.toLatin1());

                    if (!itemp && !partname.endsWith(u".dat")) {
                        bool got_subfile = false;
                        QVector<Lot *> subLots;

                        if (is_mpd) {
                            qint64 oldpos = f->pos();
                            f->seek(0);

                            got_subfile = parseLDrawModelInternal(f, isStudio, partname, subLots, subCache, recursionDetection);

                            f->seek(oldpos);
                        }

                        if (!got_subfile) {
                            for (const auto &path : std::as_const(searchpath)) {
                                QFile subf(path + u'/' + partname);

                                if (subf.open(QIODevice::ReadOnly)) {

                                    (void) parseLDrawModelInternal(&subf, isStudio, partname, subLots, subCache, recursionDetection);

                                    got_subfile = true;
                                    break;
                                }
                            }
                        }
                        if (got_subfile) {
                            subCache.insert(partname, subLots);
                            lots.append(subLots);
                            continue;
                        }
                    }

                    // Studio uses BrickLink color ids
                    const BrickLink::Color *colp = isStudio ? BrickLink::core()->colorFromBrickLinkId(colid)
                                                            : BrickLink::core()->colorFromLDrawId(int(colid));

                    if (colp && (colp->id() == BrickLink::Color::InvalidId)) // LDraw-only color
                        colp = nullptr;

                    auto *lot = new Lot(itemp, colp);
                    lot->setQuantity(1);

                    if (!colp || !itemp) {
                        auto *inc = new BrickLink::Incomplete;

                        if (!itemp) {
                            // never to be mistaken for a Brick Owl id
                            inc->m_item_id = "LDraw:" + partid.toLatin1();
                            inc->m_itemtype_id = 'P';
                            inc->m_itemtype_name = u"Part"_qs;
                        }
                        if (!colp) {
                            if (isStudio)
                                inc->m_color_name = u"BrickLink #"_qs + QString::number(colid);
                            else
                                inc->m_color_name = u"LDraw #"_qs + QString::number(colid);
                        }
                        lot->setIncomplete(inc);
                    }
                    lots.append(lot);
                }
            }
        }
    }

    recursionDetection.removeLast();

    return is_mpd ? is_mpd_model_found : true;
}


///////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////




Document *DocumentIO::parseBsxInventory(QFile *in)
{
    //stopwatch loadBsxWatch("Load BSX");

    Q_ASSERT(in);
    QXmlStreamReader xml(in);
    BsxContents bsx;
    QDateTime creationTime = in->fileTime(QFile::FileModificationTime);
    uint startAtChangelogId = 0;

    try {
        bsx.setCurrencyCode(u"$$$"_qs);  // flag as legacy currency

        bool foundRoot = false;
        QString rootTagName;
        bool foundInventory = false;

        auto parseGuiState = [&]() {
            while (xml.readNextStartElement()) {
                const auto tag = xml.name();
                bool isColumnLayout = (tag == u"ColumnLayout");
                bool isSortFilter = (tag == u"SortFilterState");

                if (isColumnLayout || isSortFilter) {
                    bool compressed = (xml.attributes().value(u"Compressed"_qs).toInt() == 1);
                    auto ba = QByteArray::fromBase64(xml.readElementText().toLatin1());
                    if (compressed)
                        ba = qUncompress(ba);

                    if (!ba.isEmpty()) {
                        if (isColumnLayout)
                            bsx.guiColumnLayout = ba;
                        if (isSortFilter)
                            bsx.guiSortFilterState = ba;
                    }
                }
            }
        };

        auto parseInventory = [&]() {
            QVariant legacyOrigPrice, legacyOrigQty;
            bool hasBaseValues = false;
            QXmlStreamAttributes baseValues;

            const QHash<QStringView, std::function<void(Lot *, const QString &value)>> tagHash {
            { u"ItemID",       [](auto *lot, auto &v) { lot->isIncomplete()->m_item_id = v.toLatin1(); } },
            { u"ColorID",      [](auto *lot, auto &v) { lot->isIncomplete()->m_color_id = v.toUInt(); } },
            { u"CategoryID",   [](auto *lot, auto &v) { lot->isIncomplete()->m_category_id = v.toUInt(); } },
            { u"ItemTypeID",   [](auto *lot, auto &v) { lot->isIncomplete()->m_itemtype_id = BrickLink::ItemType::idFromFirstCharInString(v); } },
            { u"ItemName",     [](auto *lot, auto &v) { lot->isIncomplete()->m_item_name = v; } },
            { u"ColorName",    [](auto *lot, auto &v) { lot->isIncomplete()->m_color_name = v; } },
            { u"CategoryName", [](auto *lot, auto &v) { lot->isIncomplete()->m_category_name = v; } },
            { u"ItemTypeName", [](auto *lot, auto &v) { lot->isIncomplete()->m_itemtype_name = v; } },
            { u"Price",        [](auto *lot, auto &v) { lot->setPrice(Utility::fixFinite(v.toDouble())); } },
            { u"Bulk",         [](auto *lot, auto &v) { lot->setBulkQuantity(v.toInt()); } },
            { u"Qty",          [](auto *lot, auto &v) { lot->setQuantity(v.toInt()); } },
            { u"Sale",         [](auto *lot, auto &v) { lot->setSale(v.toInt()); } },
            { u"Comments",     [](auto *lot, auto &v) { lot->setComments(v); } },
            { u"Remarks",      [](auto *lot, auto &v) { lot->setRemarks(v); } },
            { u"TQ1",          [](auto *lot, auto &v) { lot->setTierQuantity(0, v.toInt()); } },
            { u"TQ2",          [](auto *lot, auto &v) { lot->setTierQuantity(1, v.toInt()); } },
            { u"TQ3",          [](auto *lot, auto &v) { lot->setTierQuantity(2, v.toInt()); } },
            { u"TP1",          [](auto *lot, auto &v) { lot->setTierPrice(0, Utility::fixFinite(v.toDouble())); } },
            { u"TP2",          [](auto *lot, auto &v) { lot->setTierPrice(1, Utility::fixFinite(v.toDouble())); } },
            { u"TP3",          [](auto *lot, auto &v) { lot->setTierPrice(2, Utility::fixFinite(v.toDouble())); } },
            // LotID is ignored: a BrickLink lot id would be mistaken for a Brick Owl one
            { u"Retain",       [](auto *lot, auto &v) { lot->setRetain(v.isEmpty() || (v == u"Y")); } },
            { u"Reserved",     [](auto *lot, auto &v) { lot->setReserved(v); } },
            { u"TotalWeight",  [](auto *lot, auto &v) { lot->setTotalWeight(Utility::fixFinite(v.toDouble())); } },
            { u"Cost",         [](auto *lot, auto &v) { lot->setCost(Utility::fixFinite(v.toDouble())); } },
            { u"Condition",    [](auto *lot, auto &v) {
                lot->setCondition(v == u"N" ? BrickLink::Condition::New
                                            : BrickLink::Condition::Used); } },
            { u"SubCondition", [](auto *lot, auto &v) {
                // 'M' for sealed is an historic artifact. BL called this 'MISB' back in the day
                // L, G and A are the Brick Owl used grades: Like New, Good and Acceptable
                lot->setSubCondition(v == u"C" ? BrickLink::SubCondition::Complete :
                                     v == u"I" ? BrickLink::SubCondition::Incomplete :
                                     v == u"M" ? BrickLink::SubCondition::Sealed :
                                     v == u"L" ? BrickLink::SubCondition::LikeNew :
                                     v == u"G" ? BrickLink::SubCondition::Good :
                                     v == u"A" ? BrickLink::SubCondition::Acceptable
                                               : BrickLink::SubCondition::None); } },
            { u"Status",       [](auto *lot, auto &v) {
                lot->setStatus(v == u"X" ? BrickLink::Status::Exclude :
                               v == u"I" ? BrickLink::Status::Include :
                               v == u"E" ? BrickLink::Status::Extra
                                         : BrickLink::Status::Include); } },
            { u"Stockroom",    [](auto *lot, auto &v) {
                lot->setStockroom(v == u"A" || v.isEmpty() ? BrickLink::Stockroom::A :
                                  v == u"B" ? BrickLink::Stockroom::B :
                                  v == u"C" ? BrickLink::Stockroom::C
                                            : BrickLink::Stockroom::None); } },
            { u"MarkerText",   [](auto *lot, auto &v) { lot->setMarkerText(v); } },
            { u"MarkerColor",  [](auto *lot, auto &v) { lot->setMarkerColor(QColor(v)); } },
            { u"DateAdded",    [](auto *lot, auto &v) {
                if (!v.isEmpty())
                    lot->setDateAdded(QDateTime::fromString(v, Qt::ISODate)); } },
            { u"DateLastSold", [](auto *lot, auto &v) {
                if (!v.isEmpty())
                    lot->setDateLastSold(QDateTime::fromString(v, Qt::ISODate)); } },
            { u"OrigPrice",    [&legacyOrigPrice](auto *lot, auto &v) {
                Q_UNUSED(lot)
                legacyOrigPrice.setValue(Utility::fixFinite(v.toDouble()));
            } },
            { u"OrigQty",      [&legacyOrigQty](auto *lot, auto &v) {
                Q_UNUSED(lot)
                legacyOrigQty.setValue(v.toInt());
            } }, };

            while (xml.readNextStartElement()) {
                if (xml.name() != u"Item")
                    throw Exception("Expected Item element, but got: %1").arg(xml.name());

                // owned here until handed over to bsx below, so a parse exception in between
                // doesn't leak it
                auto lot = std::make_unique<Lot>();
                lot->setIncomplete(new BrickLink::Incomplete);
                lot->isIncomplete()->m_color_id = 0; // if there is no ColorID
                baseValues.clear();

                while (xml.readNextStartElement()) {
                    auto tag = xml.name();

                    if (tag != u"DifferenceBaseValues") {
                        auto it = tagHash.find(tag);
                        if (it != tagHash.end())
                            (*it)(lot.get(), xml.readElementText());
                        else
                            xml.skipCurrentElement();
                    } else {
                        hasBaseValues = true;
                        baseValues = xml.attributes();
                        xml.skipCurrentElement();
                    }
                }

                // BrickStore's BSX files have BrickLink ids
                const BrickLink::Incomplete brickLinkIncomplete = *lot->isIncomplete();
                BrickLink::core()->translateBrickLinkIds(lot->isIncomplete());
                BrickLink::Incomplete lotIncomplete = *lot->isIncomplete();

                switch (BrickLink::core()->resolveIncomplete(lot.get(), startAtChangelogId, creationTime)) {
                case BrickLink::Core::ResolveResult::Fail: bsx.incInvalidLotCount(); break;
                case BrickLink::Core::ResolveResult::ChangeLog: bsx.incFixedLotCount(); break;
                default: break;
                }
                // BrickLink has no grades for used items, but Brick Owl needs one
                if (lot->itemType() && !BrickLink::isValidCondition(lot->itemType(), lot->condition(), lot->subCondition()))
                    lot->setSubCondition(BrickLink::defaultSubCondition(lot->itemType(), lot->condition()));

                // convert the legacy OrigQty / OrigPrice fields
                if (!hasBaseValues && (legacyOrigPrice.isValid() || legacyOrigQty.isValid())) {
                    if (legacyOrigQty.isValid())
                        baseValues.append(u"Qty"_qs, QString::number(legacyOrigQty.toInt()));
                    if (!legacyOrigPrice.isNull())
                        baseValues.append(u"Price"_qs, QString::number(legacyOrigPrice.toDouble(), 'f', 3));
                }

                Lot base = *lot;
                if (!baseValues.isEmpty()) {
                    base.setIncomplete(new BrickLink::Incomplete(brickLinkIncomplete));

                    for (const auto &attr : std::as_const(baseValues)) {
                        auto it = tagHash.find(attr.name());
                        if (it != tagHash.end()) {
                            (*it)(&base, attr.value().toString());
                        }
                    }
                    BrickLink::core()->translateBrickLinkIds(base.isIncomplete());

                    if (lot->item() && lot->color() && (*base.isIncomplete() == lotIncomplete)) {
                        // skip doing the same resolve a second time
                        base.setIncomplete(nullptr);
                    } else {
                        BrickLink::core()->resolveIncomplete(&base, startAtChangelogId, creationTime);
                    }
                }
                if (base.itemType() && !BrickLink::isValidCondition(base.itemType(), base.condition(), base.subCondition()))
                    base.setSubCondition(BrickLink::defaultSubCondition(base.itemType(), base.condition()));
                bsx.addToDifferenceModeBase(lot.get(), base);

                bsx.addLot(lot.release());
            }
        };


        // #################### XML PARSING STARTS HERE #####################

        // In an ideal world, BrickStock wouldn't have changed the root tag.
        // DTDs are not required anymore, but if there is a DTD, it has to be correct

        static const QVector<QString> knownTypes { u"BrickStoreXML"_qs, u"BrickStockXML"_qs };

        while (true) {
            switch (xml.readNext()) {
            case QXmlStreamReader::DTD: {
                auto dtd = xml.text().toString().trimmed();

                if (!dtd.startsWith(u"<!DOCTYPE ")
                        || !dtd.endsWith(u">")
                        || !knownTypes.contains(dtd.mid(10).chopped(1))) {
                    throw Exception("Expected BrickStoreXML as DOCTYPE, but got: %1").arg(dtd);
                }
                break;
            }
            case QXmlStreamReader::StartElement:
                if (!foundRoot) { // check the root element
                    if (!knownTypes.contains(xml.name().toString()))
                        throw Exception("Expected BrickStoreXML as root element, but got: %1").arg(xml.name());
                    foundRoot = true;
                    rootTagName = xml.name().toString();
                } else {
                    if (xml.name() == u"Inventory") {
                        foundInventory = true;
                        bsx.setCurrencyCode(xml.attributes().value(u"Currency"_qs).toString());
                        startAtChangelogId = xml.attributes().value(u"BrickLinkChangelogId"_qs).toUInt();
                        parseInventory();
                    } else if ((xml.name() == u"GuiState")
                                && (xml.attributes().value(u"Application"_qs) == u"BrickStore")
                                && (xml.attributes().value(u"Version"_qs).toInt() == 2)) {
                        parseGuiState();
                    } else {
                        xml.skipCurrentElement();
                    }
                }
                break;

            case QXmlStreamReader::EndElement:
                if ((xml.name() == rootTagName) && foundRoot && foundInventory) {
                    // Exiting here instead of in "EndDocument" lets us skip trailing garbage in
                    // the XML file that would otherwise prevent the file from being loaded

                    auto model = std::make_unique<DocumentModel>(std::move(bsx), (bsx.fixedLotCount() != 0) /*forceModified*/);
                    if (!bsx.guiSortFilterState.isEmpty())
                        model->restoreSortFilterState(bsx.guiSortFilterState);
                    return Document::create(model.release(), bsx.guiColumnLayout);
                }
                break;

            case QXmlStreamReader::Invalid: {
                throw Exception(xml.errorString());
            }

            case QXmlStreamReader::EndDocument: {
                if (!foundRoot || !foundInventory)
                    throw Exception("Not a valid BrickStoreXML file");
                break;
            }
            default:
                break;
            }
        }
    } catch (const Exception &e) {
        throw Exception("XML parse error at line %1, column %2: %3")
                .arg(xml.lineNumber()).arg(xml.columnNumber()).arg(e.errorString());
    }
}


bool DocumentIO::createBsxInventory(QIODevice *out, const Document *doc)
{
    if (!out)
        return false;

    QXmlStreamWriter xml(out);
    xml.setAutoFormatting(true);
    xml.setAutoFormattingIndent(1);
    xml.writeStartDocument();

    // We don't write a DOCTYPE anymore, because RelaxNG wants the schema independent from
    // the actual XML file. As a side effect, BSX files can now be opened directly in Excel.

    xml.writeStartElement(u"BrickStoreXML"_qs);
    xml.writeStartElement(u"Inventory"_qs);
    xml.writeAttribute(u"Currency"_qs, doc->model()->currencyCode());
    xml.writeAttribute(u"BrickLinkChangelogId"_qs, QString::number(BrickLink::core()->latestChangelogId()));

    const Lot *lot = nullptr;
    const Lot *base = nullptr;
    QXmlStreamAttributes baseValues;

    enum CreateFlags {
        Required = 0,           // needs to be serialized
        Optional = 1,           // only needs to be serialized if different from the default value
        Constant = 2,           // does not need a 'base' attribute to track changes
        SkipBaseIfDefault = 4,  // does not need a 'base' attribute if it's the default value
        EmptyElement = 8        // if serialized, write an empty element only (no text)
    };

    auto create = [&](QStringView tagName, auto getter, auto stringify,
            int flags = CreateFlags::Required, const QVariant &def = { }) {

        auto v = (lot->*getter)();
        const QString t = tagName.toString();
        const bool emptyElement = (flags & EmptyElement);
        const bool optional = (flags & Optional);
        const bool constant = (flags & Constant);
        const bool skipBaseIfDefault = (flags & SkipBaseIfDefault);

        if (!optional || (QVariant::fromValue(v) != def)) {
            if (emptyElement)
                xml.writeEmptyElement(t);
            else
                xml.writeTextElement(t, stringify(v));
        }
        if (!constant && base) {
            auto bv = (base->*getter)();
            QVariant vbv = QVariant::fromValue(bv);
            if (QVariant::fromValue(v) != vbv) {
                if (!(skipBaseIfDefault && (vbv == def)))
                    baseValues.append(t, stringify(bv));
            }
        }
    };
    static auto asString   = [](const QString &s)      { return s; };
    static auto asCurrency = [](double d)              { return QString::number(Utility::fixFinite(d), 'f', 3); };
    static auto asInt      = [](auto i)                { return QString::number(i); };
    static auto asDateTime = [](const QDateTime &dt)   { return dt.toString(Qt::ISODate); };

    const auto lots = doc->model()->lots();
    const auto diffModeBase = doc->model()->differenceBase();
    for (const auto *loopLot : lots) {
        lot = loopLot;
        auto &baseRef = diffModeBase[lot];
        base = &baseRef;
        baseValues.clear();

        xml.writeStartElement(u"Item"_qs);

        // vvv Required Fields (part 1)
        create(u"ItemID",       &Lot::itemId,       [](auto l1s) {
                return QString::fromLatin1(l1s); }, Required | SkipBaseIfDefault);
        create(u"ItemTypeID",   &Lot::itemTypeId,   [](auto c) {
            QChar qc = QLatin1Char(c);
            return qc.isPrint() ? QString(qc) : QString();
            }, Required | SkipBaseIfDefault);
        create(u"ColorID",      &Lot::colorId,      asInt, Required | SkipBaseIfDefault);

        // vvv Redundancy Fields

        // this extra information is useful, if the e.g.the color- or item-id
        // are no longer available after a database update
        create(u"ItemName",     &Lot::itemName,     asString, Required | Constant);
        create(u"ItemTypeName", &Lot::itemTypeName, asString, Required | Constant);
        create(u"ColorName",    &Lot::colorName,    asString, Required | Constant);
        create(u"CategoryID",   &Lot::categoryId,   asInt,    Required | Constant);
        create(u"CategoryName", &Lot::categoryName, asString, Required | Constant);

        // vvv Required Fields (part 2)

        create(u"Status", &Lot::status, [](auto st) {
            switch (st) {
            default                        :
            case BrickLink::Status::Exclude: return u"X"_qs;
            case BrickLink::Status::Include: return u"I"_qs;
            case BrickLink::Status::Extra  : return u"E"_qs;
            }
        });

        create(u"Qty",       &Lot::quantity,     asInt);
        create(u"Price",     &Lot::price,        asCurrency);
        create(u"Condition", &Lot::condition, [](auto c) {
            return (c == BrickLink::Condition::New) ? u"N"_qs : u"U"_qs; });

        // vvv Optional Fields (part 2)

        create(u"SubCondition", &Lot::subCondition,
                [](auto sc) {
            // 'M' for sealed is an historic artifact. BL called this 'MISB' back in the day
            switch (sc) {
            case BrickLink::SubCondition::Incomplete: return u"I"_qs;
            case BrickLink::SubCondition::Complete  : return u"C"_qs;
            case BrickLink::SubCondition::Sealed    : return u"M"_qs;
            case BrickLink::SubCondition::LikeNew   : return u"L"_qs;
            case BrickLink::SubCondition::Good      : return u"G"_qs;
            case BrickLink::SubCondition::Acceptable: return u"A"_qs;
            default                                 : return u"N"_qs;
            }
        }, Optional, QVariant::fromValue(BrickLink::SubCondition::None));

        create(u"Bulk",      &Lot::bulkQuantity,  asInt,      Optional, 1);
        create(u"Sale",      &Lot::sale,          asInt,      Optional, 0);
        create(u"Cost",      &Lot::cost,          asCurrency, Optional, 0);
        create(u"Comments",  &Lot::comments,      asString,   Optional, QString());
        create(u"Remarks",   &Lot::remarks,       asString,   Optional, QString());
        create(u"Reserved",  &Lot::reserved,      asString,   Optional, QString());
        create(u"LotID",     &Lot::lotId,         asInt,      Optional, 0);
        create(u"TQ1",       &Lot::tierQuantity0, asInt,      Optional, 0);
        create(u"TP1",       &Lot::tierPrice0,    asCurrency, Optional, 0);
        create(u"TQ2",       &Lot::tierQuantity1, asInt,      Optional, 0);
        create(u"TP2",       &Lot::tierPrice1,    asCurrency, Optional, 0);
        create(u"TQ3",       &Lot::tierQuantity2, asInt,      Optional, 0);
        create(u"TP3",       &Lot::tierPrice2,    asCurrency, Optional, 0);

        create(u"Retain", &Lot::retain, [](bool b) {
            return b ? u"Y"_qs : u"N"_qs; }, Optional | EmptyElement, false);

        create(u"Stockroom", &Lot::stockroom, [](auto st) {
            switch (st) {
            case BrickLink::Stockroom::A: return u"A"_qs;
            case BrickLink::Stockroom::B: return u"B"_qs;
            case BrickLink::Stockroom::C: return u"C"_qs;
            default                     : return u"N"_qs;
            }
        }, Optional, QVariant::fromValue(BrickLink::Stockroom::None));

        if (lot->hasCustomWeight()) {
            create(u"TotalWeight", &Lot::totalWeight, [](double d) {
                return QString::number(Utility::fixFinite(d), 'f', 4); }, Required);
        }
        if (!lot->markerText().isEmpty())
            create(u"MarkerText", &Lot::markerText, asString, Constant);
        if (lot->markerColor().isValid())
            create(u"MarkerColor", &Lot::markerColor, [](QColor c) { return c.name(); }, Constant);

        if (lot->dateAdded().isValid())
            create(u"DateAdded", &Lot::dateAdded, asDateTime, Constant);
        if (lot->dateLastSold().isValid())
            create(u"DateLastSold", &Lot::dateLastSold, asDateTime, Constant);

        if (base && !baseValues.isEmpty()) {
            xml.writeStartElement(u"DifferenceBaseValues"_qs);
            xml.writeAttributes(baseValues);
            xml.writeEndElement(); // DifferenceBaseValues
        }
        xml.writeEndElement(); // Item
    }

    xml.writeEndElement(); // Inventory

    xml.writeStartElement(u"GuiState"_qs);
    xml.writeAttribute(u"Application"_qs, u"BrickStore"_qs);
    xml.writeAttribute(u"Version"_qs, QString::number(2));
    QByteArray columnLayout = doc->saveColumnsState();
    if (!columnLayout.isEmpty()) {
        xml.writeStartElement(u"ColumnLayout"_qs);
        xml.writeAttribute(u"Compressed"_qs, u"1"_qs);
        xml.writeCDATA(QString::fromLatin1(qCompress(columnLayout).toBase64()));
        xml.writeEndElement(); // ColumnLayout
    }
    QByteArray sortFilterState = doc->model()->saveSortFilterState();
    if (!sortFilterState.isEmpty()) {
        xml.writeStartElement(u"SortFilterState"_qs);
        xml.writeAttribute(u"Compressed"_qs, u"1"_qs);
        xml.writeCDATA(QString::fromLatin1(qCompress(sortFilterState).toBase64()));
        xml.writeEndElement(); // SortFilterState
    }
    xml.writeEndElement(); // GuiState

    xml.writeEndElement(); // BrickStoreXML
    xml.writeEndDocument();
    return !xml.hasError();
}


///////////////////////////////////////////////////////////////////////
// Brick Owl Nest files (.nest)
//
// A plain CSV file (UTF-8 with a BOM, comma separated, RFC 4180 quoting), one lot per row, with
// Brick Owl ids. The first row has the column names, so the columns may be in any order, and
// unknown columns are ignored. The base_* columns are the difference-mode base values, i.e. the
// values that were last downloaded from or uploaded to the Brick Owl store.

namespace {

static const QStringList nestLotColumns = {
    u"item_type"_qs, u"item_id"_qs, u"color_id"_qs, u"item_name"_qs, u"color_name"_qs,
    u"condition"_qs, u"quantity"_qs, u"price"_qs, u"sale_percent"_qs, u"bulk_quantity"_qs,
    u"cost"_qs, u"public_note"_qs, u"personal_note"_qs, u"for_sale"_qs, u"tier_prices"_qs,
    u"lot_id"_qs, u"status"_qs, u"marker_text"_qs, u"marker_color"_qs, u"reserved"_qs,
    u"currency"_qs, u"retain"_qs, u"stockroom"_qs, u"weight"_qs, u"date_added"_qs,
    u"date_last_sold"_qs,
};
// the fields that are compared when updating a Brick Owl store
static const QStringList nestBaseColumns = {
    u"item_type"_qs, u"item_id"_qs, u"color_id"_qs,
    u"condition"_qs, u"quantity"_qs, u"price"_qs, u"sale_percent"_qs, u"bulk_quantity"_qs,
    u"cost"_qs, u"public_note"_qs, u"personal_note"_qs, u"for_sale"_qs, u"tier_prices"_qs,
};

QString nestValue(const Lot *lot, const QString &column, const QString &currencyCode)
{
    auto price = [](double p) { return QString::number(Utility::fixFinite(p), 'f', 3); };

    if (column == u"item_type") {
        if (lot->itemType())
            return QString(QLatin1Char(lot->itemType()->id()));
        if (const auto *inc = lot->isIncomplete(); inc && (inc->m_itemtype_id != BrickLink::ItemType::InvalidId))
            return QString(QLatin1Char(inc->m_itemtype_id));
        return { };
    }
    if (column == u"item_id")
        return QString::fromLatin1(lot->itemId());
    if (column == u"color_id")
        return (lot->colorId() != BrickLink::Color::InvalidId) ? QString::number(lot->colorId()) : QString();
    if (column == u"item_name")
        return lot->itemName();
    if (column == u"color_name")
        return lot->colorName();
    if (column == u"condition") {
        const auto code = BrickLink::brickOwlCondition(lot->condition(), lot->subCondition());
        if (!code.isEmpty())
            return QString::fromLatin1(code);
        // not a combination that Brick Owl knows, but new and used must not be mixed up
        return (lot->condition() == BrickLink::Condition::New) ? u"new"_qs : u"used"_qs;
    }
    if (column == u"quantity")
        return QString::number(lot->quantity());
    if (column == u"price")
        return price(lot->price());
    if (column == u"sale_percent")
        return QString::number(lot->sale());
    if (column == u"bulk_quantity")
        return QString::number(lot->bulkQuantity());
    if (column == u"cost")
        return price(lot->cost());
    if (column == u"public_note")
        return lot->comments();
    if (column == u"personal_note")
        return lot->remarks();
    if (column == u"for_sale")
        return (lot->stockroom() == BrickLink::Stockroom::None) ? u"1"_qs : u"0"_qs;
    if (column == u"tier_prices") {
        QStringList tiers;
        for (int i = 0; i < 3; ++i) {
            if (lot->tierQuantity(i) > 0)
                tiers << (QString::number(lot->tierQuantity(i)) + u':' + price(lot->tierPrice(i)));
        }
        return tiers.join(u',');
    }
    if (column == u"lot_id")
        return lot->lotId() ? QString::number(lot->lotId()) : QString();
    if (column == u"status") {
        switch (lot->status()) {
        case BrickLink::Status::Exclude: return u"exclude"_qs;
        case BrickLink::Status::Extra  : return u"extra"_qs;
        default                        : return u"include"_qs;
        }
    }
    if (column == u"marker_text")
        return lot->markerText();
    if (column == u"marker_color")
        return lot->markerColor().isValid() ? lot->markerColor().name() : QString();
    if (column == u"reserved")
        return lot->reserved();
    if (column == u"currency")
        return currencyCode;
    if (column == u"retain")
        return lot->retain() ? u"1"_qs : u"0"_qs;
    if (column == u"stockroom") {
        switch (lot->stockroom()) {
        case BrickLink::Stockroom::A: return u"A"_qs;
        case BrickLink::Stockroom::B: return u"B"_qs;
        case BrickLink::Stockroom::C: return u"C"_qs;
        default                     : return { };
        }
    }
    if (column == u"weight") // only if it was changed, else it comes from the catalog
        return lot->hasCustomWeight() ? QString::number(lot->weight(), 'g', 10) : QString();
    if (column == u"date_added")
        return lot->dateAdded().isValid() ? lot->dateAdded().toString(Qt::ISODateWithMs) : QString();
    if (column == u"date_last_sold")
        return lot->dateLastSold().isValid() ? lot->dateLastSold().toString(Qt::ISODateWithMs) : QString();
    return { };
}

void setNestValue(Lot *lot, const QString &column, const QString &v)
{
    if (column == u"condition") {
        BrickLink::Condition cond = BrickLink::Condition::New;
        BrickLink::SubCondition subCond = BrickLink::SubCondition::None;
        const QByteArray code = v.trimmed().toLower().toLatin1();
        // Used without a grade was saved as an empty condition by older versions. The grade is
        // set in fixNestCondition(), because that needs the item type
        if (!BrickLink::fromBrickOwlCondition(code, &cond, &subCond) && !code.startsWith('n'))
            cond = BrickLink::Condition::Used;
        lot->setCondition(cond);
        lot->setSubCondition(subCond);
    } else if (column == u"quantity") {
        lot->setQuantity(v.toInt());
    } else if (column == u"price") {
        lot->setPrice(Utility::fixFinite(v.toDouble()));
    } else if (column == u"sale_percent") {
        lot->setSale(v.toInt());
    } else if (column == u"bulk_quantity") {
        lot->setBulkQuantity(v.toInt());
    } else if (column == u"cost") {
        lot->setCost(Utility::fixFinite(v.toDouble()));
    } else if (column == u"public_note") {
        lot->setComments(v);
    } else if (column == u"personal_note") {
        lot->setRemarks(v);
    } else if (column == u"for_sale") {
        if (v.trimmed() != u"0")
            lot->setStockroom(BrickLink::Stockroom::None);
        else if (lot->stockroom() == BrickLink::Stockroom::None)
            lot->setStockroom(BrickLink::Stockroom::A);
    } else if (column == u"stockroom") {
        // for_sale comes first and decides if the lot is in a stockroom, this is just which one
        if (lot->stockroom() != BrickLink::Stockroom::None) {
            const QString s = v.trimmed().toUpper();
            lot->setStockroom((s == u"B") ? BrickLink::Stockroom::B
                                          : (s == u"C") ? BrickLink::Stockroom::C
                                                        : BrickLink::Stockroom::A);
        }
    } else if (column == u"retain") {
        lot->setRetain(v.trimmed() == u"1");
    } else if (column == u"weight") {
        lot->setWeight(Utility::fixFinite(v.toDouble()));
    } else if (column == u"date_added") {
        lot->setDateAdded(QDateTime::fromString(v.trimmed(), Qt::ISODateWithMs));
    } else if (column == u"date_last_sold") {
        lot->setDateLastSold(QDateTime::fromString(v.trimmed(), Qt::ISODateWithMs));
    } else if (column == u"tier_prices") {
        for (int i = 0; i < 3; ++i) {
            lot->setTierQuantity(i, 0);
            lot->setTierPrice(i, 0);
        }
        const QStringList tiers = v.split(u',', Qt::SkipEmptyParts);
        for (int i = 0; i < std::min(3, int(tiers.size())); ++i) {
            lot->setTierQuantity(i, tiers.at(i).section(u':', 0, 0).toInt());
            lot->setTierPrice(i, Utility::fixFinite(tiers.at(i).section(u':', 1, 1).toDouble()));
        }
    } else if (column == u"lot_id") {
        lot->setLotId(v.toUInt());
    } else if (column == u"status") {
        lot->setStatus((v == u"exclude") ? BrickLink::Status::Exclude
                                         : (v == u"extra") ? BrickLink::Status::Extra
                                                           : BrickLink::Status::Include);
    } else if (column == u"marker_text") {
        lot->setMarkerText(v);
    } else if (column == u"marker_color") {
        lot->setMarkerColor(v.isEmpty() ? QColor() : QColor(v));
    } else if (column == u"reserved") {
        lot->setReserved(v);
    }
}

void fixNestCondition(Lot *lot)
{
    if (lot->itemType() && (lot->condition() == BrickLink::Condition::Used)
            && (lot->subCondition() == BrickLink::SubCondition::None)) {
        lot->setSubCondition(BrickLink::defaultSubCondition(lot->itemType(), lot->condition()));
    }
}

QString csvField(const QString &s)
{
    if (!s.contains(u',') && !s.contains(u'"') && !s.contains(u'\n') && !s.contains(u'\r')
            && (s.trimmed() == s)) {
        return s;
    }
    QString q = s;
    q.replace(u'"', u"\"\""_qs);
    return u'"' + q + u'"';
}

} // namespace

bool DocumentIO::createNestFile(QIODevice *out, const Document *doc)
{
    const QString ccode = doc->model()->currencyCode();

    QStringList header = nestLotColumns;
    for (const QString &c : nestBaseColumns)
        header << (u"base_" + c);

    QString csv;
    csv.append(header.join(u','));
    csv.append(u"\r\n");

    const auto lots = doc->model()->sortLotList(doc->model()->lots());
    for (const Lot *lot : lots) {
        const Lot *base = doc->model()->differenceBaseLot(lot);
        if (!base)
            base = lot;
        QStringList row;
        for (const QString &c : nestLotColumns)
            row << csvField(nestValue(lot, c, ccode));
        for (const QString &c : nestBaseColumns)
            row << csvField(nestValue(base, c, ccode));
        csv.append(row.join(u','));
        csv.append(u"\r\n");
    }
    // the BOM makes Excel read the file as UTF-8
    const QByteArray data = "\xEF\xBB\xBF" + csv.toUtf8();
    return out->write(data) == data.size();
}

QByteArray DocumentIO::createCsvExport(const LotList &lots, const QString &currencyCode)
{
    // The headers are what CsvImportDialog::guessMapping() maps back to the right fields;
    // "Description" and "Grade" are for people only, and are ignored by the import.
    const QStringList header = {
        u"Item Type"_qs, u"Item ID"_qs, u"Description"_qs, u"Color ID"_qs, u"Color Name"_qs,
        u"Condition"_qs, u"Grade"_qs, u"Quantity"_qs, u"Price (%1)"_qs.arg(currencyCode),
        u"Cost (%1)"_qs.arg(currencyCode), u"Bulk"_qs, u"Sale %"_qs, u"Comments"_qs,
        u"Remarks"_qs,
    };
    auto price = [](double p) { return QString::number(Utility::fixFinite(p), 'f', 3); };
    auto grade = [](BrickLink::SubCondition sc) -> QString {
        switch (sc) {
        case BrickLink::SubCondition::LikeNew:    return u"Like New"_qs;
        case BrickLink::SubCondition::Good:       return u"Good"_qs;
        case BrickLink::SubCondition::Acceptable: return u"Acceptable"_qs;
        case BrickLink::SubCondition::Complete:   return u"Complete"_qs;
        case BrickLink::SubCondition::Incomplete: return u"Incomplete"_qs;
        case BrickLink::SubCondition::Sealed:     return u"Sealed"_qs;
        default:                                  return { };
        }
    };

    QString csv = header.join(u',') + u"\r\n";
    for (const Lot *lot : lots) {
        const QStringList row = {
            lot->itemType() ? QString(QLatin1Char(lot->itemType()->id())) : QString(),
            QString::fromLatin1(lot->itemId()),
            lot->itemName(),
            lot->color() ? QString::number(lot->color()->id()) : QString(),
            lot->colorName(),
            (lot->condition() == BrickLink::Condition::New) ? u"New"_qs : u"Used"_qs,
            grade(lot->subCondition()),
            QString::number(lot->quantity()),
            price(lot->price()),
            price(lot->cost()),
            QString::number(lot->bulkQuantity()),
            QString::number(lot->sale()),
            lot->comments(),
            lot->remarks(),
        };
        QStringList fields;
        for (const QString &f : row)
            fields << csvField(f);
        csv.append(fields.join(u',') + u"\r\n");
    }
    // the BOM makes Excel read the file as UTF-8
    return "\xEF\xBB\xBF" + csv.toUtf8();
}

DocumentIO::RebrickableExport DocumentIO::createRebrickableExport(const LotList &lots)
{
    using BrickLink::Database;
    const Database *db = BrickLink::core()->database();

    RebrickableExport result;
    // Rebrickable merges a part that appears more than once anyway: add the quantities up
    // here, in the order the lots come in
    QList<QPair<QString, int>> keys;
    QHash<QPair<QString, int>, int> quantities;

    for (const Lot *lot : lots) {
        const BrickLink::Item *item = lot->item();
        const BrickLink::Color *color = lot->color();
        if (!item || !color || !item->itemType() || (item->itemType()->id() != 'P')
                || (lot->quantity() <= 0)) {
            ++result.skipped;
            continue;
        }
        // Rebrickable's own id if Brick Owl knows it, else the BrickLink number or the LEGO
        // design id: Rebrickable's part numbers are the same as those for most parts
        QByteArray partId;
        for (auto kind : { Database::RebrickableId, Database::BrickLinkItemId, Database::DesignId }) {
            const auto ids = db->externalIdsForItem(item->index(), kind);
            if (!ids.isEmpty()) {
                partId = ids.constFirst();
                break;
            }
        }
        // Rebrickable's color ids are the LDraw color codes, and 9999 for "no color"
        int colorId = color->ldrawId();
        if ((colorId < 0) && (color->id() == 0))
            colorId = 9999;
        if (partId.isEmpty() || (colorId < 0)) {
            ++result.skipped;
            continue;
        }
        const QPair<QString, int> key { QString::fromLatin1(partId), colorId };
        if (!quantities.contains(key))
            keys << key;
        quantities[key] += lot->quantity();
    }

    QString csv = u"Part,Color,Quantity\r\n"_qs;
    for (const auto &key : std::as_const(keys)) {
        csv.append(csvField(key.first) + u',' + QString::number(key.second) + u','
                   + QString::number(quantities.value(key)) + u"\r\n");
    }
    result.csv = csv.toUtf8();
    result.partCount = int(keys.size());
    return result;
}

Document *DocumentIO::parseNestFile(QFile *in)
{
    Q_ASSERT(in);
    QByteArray data = in->readAll();
    if (data.startsWith("\xEF\xBB\xBF"))
        data = data.mid(3);
    const QString text = QString::fromUtf8(data);

    const auto csv = CsvTokenizer::tokenize(text);
    if (csv.rows.isEmpty())
        throw Exception(tr("This is not a Brick Owl Nest file."));

    QHash<QString, int> columns;
    const QStringList header = csv.rows.constFirst();
    for (int i = 0; i < header.size(); ++i)
        columns.insert(header.at(i).trimmed().toLower(), i);
    if (!columns.contains(u"item_id"_qs) || !columns.contains(u"item_type"_qs))
        throw Exception(tr("This is not a Brick Owl Nest file: the item_type and item_id columns are missing."));

    BsxContents contents;
    QString currencyCode;

    for (qsizetype r = 1; r < csv.rows.size(); ++r) {
        const QStringList &row = csv.rows.at(r);
        auto value = [&](const QString &column) {
            const int i = columns.value(column, -1);
            return ((i >= 0) && (i < row.size())) ? row.at(i) : QString();
        };
        if ((row.size() == 1) && row.constFirst().trimmed().isEmpty())
            continue; // an empty line

        // Brick Owl ids: no translation needed
        auto identity = [&](const QString &prefix) {
            auto inc = std::make_unique<BrickLink::Incomplete>();
            inc->m_item_id = value(prefix + u"item_id").trimmed().toLatin1();
            const QString type = value(prefix + u"item_type").trimmed();
            if (!type.isEmpty())
                inc->m_itemtype_id = type.at(0).toUpper().toLatin1();
            bool colorOk = false;
            const uint colorId = value(prefix + u"color_id").trimmed().toUInt(&colorOk);
            if (colorOk)
                inc->m_color_id = colorId;
            return inc;
        };

        auto lot = std::make_unique<Lot>();
        auto inc = identity({ });
        const BrickLink::Incomplete lotIdentity = *inc;
        inc->m_item_name = value(u"item_name"_qs);
        inc->m_color_name = value(u"color_name"_qs);
        // without an id, a color name is a color that Brick Owl doesn't know
        if ((inc->m_color_id == BrickLink::Color::InvalidId) && inc->m_color_name.isEmpty())
            inc->m_color_id = 0;
        lot->setIncomplete(inc.release());

        for (const QString &c : nestLotColumns) {
            if (columns.contains(c))
                setNestValue(lot.get(), c, value(c));
        }
        if (currencyCode.isEmpty())
            currencyCode = value(u"currency"_qs).trimmed();

        switch (BrickLink::core()->resolveIncomplete(lot.get(), 0, { })) {
        case BrickLink::Core::ResolveResult::Fail: contents.incInvalidLotCount(); break;
        default: break;
        }

        Lot base = *lot;
        if (!value(u"base_item_id"_qs).trimmed().isEmpty()) { // older files don't have this
            auto baseInc = identity(u"base_"_qs);
            if (*baseInc != lotIdentity) {
                // the item or color was changed since the last upload
                if (baseInc->m_color_id == BrickLink::Color::InvalidId)
                    baseInc->m_color_id = 0;
                base.setItem(nullptr);
                base.setColor(nullptr);
                base.setIncomplete(baseInc.release());
                BrickLink::core()->resolveIncomplete(&base, 0, { });
            }
        }
        for (const QString &c : nestBaseColumns) {
            const QString baseColumn = u"base_" + c;
            if (columns.contains(baseColumn))
                setNestValue(&base, c, value(baseColumn));
        }
        fixNestCondition(lot.get());
        fixNestCondition(&base);
        contents.addToDifferenceModeBase(lot.get(), base);
        contents.addLot(lot.release());
    }
    if (!currencyCode.isEmpty())
        contents.setCurrencyCode(currencyCode);

    auto model = std::make_unique<DocumentModel>(std::move(contents));
    return Document::create(model.release());
}
