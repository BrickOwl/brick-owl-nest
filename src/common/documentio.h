// Copyright (C) 2004-2026 Robert Griebl
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QCoreApplication>
#include <QStringConverter>
#include <optional>
#include "bricklink/global.h"
#include "bricklink/io.h"
#include "bricklink/lot.h"
#include "common/csvimport.h"

#include <QCoro/QCoroTask>

QT_FORWARD_DECLARE_CLASS(QFile)
QT_FORWARD_DECLARE_CLASS(QIODevice)

class Document;
class DocumentModel;
class View;

using BrickLink::Lot;
using BrickLink::LotList;

class DocumentIO
{
    Q_DECLARE_TR_FUNCTIONS(DocumentIO)

public:
    static QList<QPair<QString, QStringList>> nameFiltersForBrickLinkXML();
    static QList<QPair<QString, QStringList>> nameFiltersForBrickStoreXML();
    static QList<QPair<QString, QStringList>> nameFiltersForNest();
    static QList<QPair<QString, QStringList>> nameFiltersForLDraw();
    static QList<QPair<QString, QStringList>> nameFiltersForCsv();

    // A CSV file for spreadsheets, one lot per row. The CSV import recognizes its columns, so it
    // can be read back in.
    static QByteArray createCsvExport(const LotList &lots, const QString &currencyCode);

    // A Rebrickable part list (Part, Color, Quantity). Rebrickable lists only hold parts, with
    // Rebrickable's part and color ids: lots that are not parts, or have no id Rebrickable can
    // know, are left out and counted in skipped.
    struct RebrickableExport {
        QByteArray csv;
        int partCount = 0;  // rows written
        int skipped = 0;    // lots left out
    };
    static RebrickableExport createRebrickableExport(const LotList &lots);

    class BsxContents : public BrickLink::IO::ParseResult
    {
    public:
        BsxContents() = default;
        BsxContents(const LotList &lots) : ParseResult(lots) { }
        BsxContents(const BsxContents &);  // no copy, but allow RVO

        QByteArray guiColumnLayout;
        QByteArray guiSortFilterState;
    };

    static Document *importBrickLinkStore(BrickLink::Store *store);
    static Document *importBrickLinkOrder(BrickLink::Order *order);
    static Document *importBrickLinkWantedList(BrickLink::WantedList *wantedList);

    static QCoro::Task<Document *> importBrickLinkXML(QString fileName = { });
    static QCoro::Task<Document *> importLDrawModel(QString fileName = { });

    // The dialog-free cores of the importers above: these throw an Exception on
    // failure instead of showing a warning dialog.
    static Document *loadBrickLinkXML(const QString &fileName);
    static Document *loadLDrawModel(const QString &fileName);
    static Document *loadCSV(const QString &fileName, const QList<CsvImport::Field> &mapping,
                            QChar delimiter = u',', QChar quote = u'"',
                            std::optional<QStringConverter::Encoding> encoding = { },
                            const CsvImport::Options &options = { });

    static Document *parseBsxInventory(QFile *in);
    // Brick Owl Nest's own file format: a CSV file with Brick Owl ids (see documentio.cpp)
    static Document *parseNestFile(QFile *in);
    static bool createNestFile(QIODevice *out, const Document *doc);
    static bool createBsxInventory(QIODevice *out, const Document *doc);

private:
    static bool parseLDrawModel(QFile *f, bool isStudio, BrickLink::IO::ParseResult &pr);
    static bool parseLDrawModelInternal(QFile *f, bool isStudio, const QString &modelName,
                                        QVector<Lot *> &lots,
                                        QHash<QString, QVector<Lot *> > &subCache,
                                        QVector<QString> &recursionDetection);


};
