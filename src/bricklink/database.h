// Copyright (C) 2004-2026 Robert Griebl
// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <chrono>

#include <QObject>
#include <QDateTime>
#include <QMutex>
#include <QPointer>
#include <QUrl>
#include <QtQml/qqmlregistration.h>
#include <QCoro/QCoroTask>
#include <QJsonObject>

#include "bricklink/global.h"
#include "bricklink/color.h"
#include "bricklink/category.h"
#include "bricklink/item.h"
#include "bricklink/itemtype.h"
#include "bricklink/changelogentry.h"
#include "bricklink/partcolorcode.h"
#include "bricklink/relationship.h"
#include "utility/memoryresource.h"


class QNetworkAccessManager;
class QNetworkReply;

namespace BrickLink {

class Database : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("")
    Q_PROPERTY(bool valid READ isValid NOTIFY validChanged FINAL)
    Q_PROPERTY(BrickLink::UpdateStatus updateStatus READ updateStatus NOTIFY updateStatusChanged FINAL)
    Q_PROPERTY(QDateTime lastUpdated READ lastUpdated NOTIFY lastUpdatedChanged FINAL)

public:
    ~Database() override;

    enum class Version {
        Invalid,
        V1,  // deprecated
        V2,  // deprecated
        V3,  // deprecated
        V4,  // 2021.5.1
        V5,  // 2022.1.1
        V6,  // 2022.2.1
        V7,  // 2022.6.1 (not released)
        V8,  // 2022.9.1
        V9,  // 2023.3.1
        V10, // 2023.11.1
        V11, // 2024.1.2
        V12, // 2024.3.1
        V13, // Brick Owl Nest: Brick Owl catalog (BOIDs, Brick Owl colors, image paths)
        V14, // Brick Owl Nest: quantity-weighted average prices

        // BrickStore's BrickLink databases (V12 and older) cannot be used by Brick Owl Nest, and
        // the app only reads the catalog version it was built for
        OldestStillSupported = V14,

        Latest = V14
    };

    // The Brick Owl image for an item in a specific color (or the colorless item, if the
    // color is index 0). Brick Owl's image URLs are <imageBaseUrl>/small/<name>.<ext> and
    // <imageBaseUrl>/medium/<name>.<ext>: only the name and the two extensions are stored.
    struct ItemImage {
        enum Extension : quint8 { Jpg, Jpeg, Png, Gif, Webp, FullUrl = 0xff };
        static Extension extensionFromString(QStringView ext);
        static QString extensionToString(Extension ext);

        quint32 itemIndex = 0;
        quint16 colorIndex = 0;
        Extension smallExtension = Jpg;
        Extension mediumExtension = Jpg;
        PooledArray<char16_t> name; // the full small image URL, if the extensions are FullUrl

        QString smallUrl() const;
        QString mediumUrl() const;

        std::strong_ordering operator<=>(const ItemImage &other) const
        {
            if (auto c = itemIndex <=> other.itemIndex; c != 0)
                return c;
            return colorIndex <=> other.colorIndex;
        }
    };
    static QString imageBaseUrl();
    const ItemImage *itemImage(uint itemIndex, uint colorIndex) const;

    // IDs of other catalogs, to read files that use those (e.g. BrickLink XML or LDraw models).
    // An external item ID is stored as <kind><lower-case id>, kind being one of ExternalIdKind.
    // Rebrickable ids are only in databases built since the Rebrickable export was added.
    enum ExternalIdKind : char { BrickLinkItemId = 'B', DesignId = 'D', RebrickableId = 'R' };
    std::vector<uint> itemIndexesForExternalId(ExternalIdKind kind, QByteArrayView id) const;
    // the other way round: the item's ids of that kind (lower-case), sorted
    QByteArrayList externalIdsForItem(uint itemIndex, ExternalIdKind kind) const;
    int colorIndexForBrickLinkId(uint brickLinkColorId) const;

    // Brick Owl's price guide for an item in a color (color index 0 for the colorless parent
    // item), as of the database build. Brick Owl only has prices for parts, minifigures and
    // sets. All prices are in GBP, stored as thousandths of a pound, exactly as Brick Owl
    // sends them.
    struct PriceGuideEntry {
        quint32 itemIndex = 0;
        quint16 colorIndex = 0;
        // [Condition]: only for Time::Current, Brick Owl has no sold quantities
        quint32 quantities[2] = { };
        quint32 lots[2] = { };
        // [Time][Condition][min, average, max, quantity-weighted average]
        quint32 milliGbp[2][2][4] = { };

        std::strong_ordering operator<=>(const PriceGuideEntry &other) const
        {
            if (auto c = itemIndex <=> other.itemIndex; c != 0)
                return c;
            return colorIndex <=> other.colorIndex;
        }
        bool operator==(const PriceGuideEntry &other) const
        {
            return (itemIndex == other.itemIndex) && (colorIndex == other.colorIndex);
        }
    };
    const PriceGuideEntry *priceGuideEntry(uint itemIndex, uint colorIndex) const;
    bool hasPriceGuides() const { return !m_priceGuides.empty(); }

    void setUpdateInterval(int interval);

    Q_INVOKABLE bool isUpdateNeeded() const;

    bool isValid() const          { return m_valid; }

    // Set when Brick Owl only offers a catalog that this version of the app can't read: the user
    // has to update the app. The message and the update link come from the server, if it sends any.
    bool isAppUpdateRequired() const  { return m_appUpdateRequired; }
    QString appUpdateMessage() const;
    QUrl appUpdateUrl() const         { return m_appUpdateUrl; }

    // Bumped every time the item/color tables are swapped out, which is when every raw Item and
    // Color pointer handed out so far goes stale. Static, so that objects holding such pointers can
    // check it without needing a way back to the Core instance - there is only ever one Database.
    static quint32 generation();
    QDateTime lastUpdated() const { return m_lastUpdated; }
    BrickLink::UpdateStatus updateStatus() const  { return m_updateStatus; }

    // the name of the plain database file the catalog builder writes
    static QString defaultDatabaseName(Version version = Version::Latest);
    // the app's own copy of the catalog database, as downloaded (see databasecrypto.h)
    static QString localDatabaseFileName();

    bool startUpdate();
    bool startUpdate(bool force);
    void cancelUpdate();
    // Asks Brick Owl about the catalog without downloading or loading anything, so it never
    // disturbs open documents. It only notices if the app needs updating; a newer catalog is
    // downloaded at the next start or the next update. Errors are only logged.
    QCoro::Task<> checkIn();
    bool wasCheckedWithin(std::chrono::seconds time) const;

    // reads the app's own copy by default, but also a plain database file
    void read(const QString &fileName = { });

    static void remove();

signals:
    void updateStarted();
    void updateProgress(int received, int total);
    void updateFinished(bool success, const QString &message);
    void updateStatusChanged(BrickLink::UpdateStatus updateStatus);
    void lastUpdatedChanged(const QDateTime &lastUpdated);
    void validChanged(bool valid);
    void appUpdateRequiredChanged(bool required);
    void databaseAboutToBeReset();
    void databaseReset();

private:
    Database(QObject *parent = nullptr);
    void setUpdateStatus(UpdateStatus updateStatus);
    void setAppUpdateRequired(const QString &message, const QUrl &url);
    void clearAppUpdateRequired();
    QCoro::Task<> update(bool force);
    QCoro::Task<QJsonObject> requestInfo();
    void readFromData(const QByteArray &data, const QString &sourceName);
    static QByteArray decryptDatabase(const QByteArray &encrypted, const QByteArray &key);
    QString dumpDatabaseInformation(const QString &title, bool itemTypeInfo, bool apiQuirksInfo) const;

    void clear();

    bool m_valid = false;
    BrickLink::UpdateStatus m_updateStatus = BrickLink::UpdateStatus::UpdateFailed;
    int m_updateInterval = 0;
    QDateTime m_lastUpdated;
    QNetworkAccessManager *m_nam = nullptr;
    QPointer<QNetworkReply> m_reply;
    bool m_updating = false;
    bool m_updateCanceled = false;
    bool m_appUpdateRequired = false;
    QString m_appUpdateMessage;
    QUrl m_appUpdateUrl;

    std::unique_ptr<MemoryResource>  m_pool;
    std::vector<Color>               m_colors;
    std::vector<Color>               m_ldrawExtraColors;
    std::vector<Category>            m_categories;
    std::vector<ItemType>            m_itemTypes;
    std::vector<Item>                m_items;
    std::vector<ItemChangeLogEntry>  m_itemChangelog;
    std::vector<ColorChangeLogEntry> m_colorChangelog;
    std::vector<Relationship>        m_relationships;
    std::vector<RelationshipMatch>   m_relationshipMatches;
    QHash<QByteArray, QString>       m_apiKeys;
    QSet<ApiQuirk>                   m_apiQuirks;
    std::vector<ItemImage>           m_itemImages;
    std::vector<std::pair<QByteArray, quint32>> m_externalItemIds;  // sorted by key
    // item index -> index into m_externalItemIds, sorted by item; built on first use
    mutable std::vector<std::pair<quint32, quint32>> m_externalIdsByItem;
    mutable QMutex m_externalIdsByItemLock; // the document columns are sorted in parallel
    std::vector<std::pair<quint32, quint16>> m_brickLinkColorIds;   // sorted BL id -> color index
    std::vector<PriceGuideEntry>     m_priceGuides;                 // sorted by item and color

    uint m_latestChangelogId = 0;

    friend class Core;
    friend class BrickOwlImport;

    // IO

    static void readColorFromDatabase(Color &col, QDataStream &dataStream, MemoryResource *pool);
    static void readCategoryFromDatabase(Category &cat, QDataStream &dataStream, MemoryResource *pool);
    static void readItemTypeFromDatabase(ItemType &itt, QDataStream &dataStream, MemoryResource *pool);
    static void readItemFromDatabase(Item &item, QDataStream &dataStream, MemoryResource *pool);
    static void readItemChangeLogFromDatabase(ItemChangeLogEntry &e, QDataStream &dataStream, MemoryResource *pool);
    static void readColorChangeLogFromDatabase(ColorChangeLogEntry &e, QDataStream &dataStream, MemoryResource *pool);
    static void readRelationshipFromDatabase(Relationship &e, QDataStream &dataStream, MemoryResource *pool);
    static void readRelationshipMatchFromDatabase(RelationshipMatch &e, QDataStream &dataStream, MemoryResource *pool);
    static void readApiKeyFromDatabase(QByteArray &id, QString &key, QDataStream &dataStream, MemoryResource *pool);

#if defined(BS_BACKEND)
    // Writing the database is only done by the catalog builder (the nest-builder repository),
    // which also implements these.
public:
    void write(const QString &fileName, Version version) const;
private:
    void writeColorToDatabase(const Color &color, QDataStream &dataStream, Version v) const;
    void writeCategoryToDatabase(const Category &category, QDataStream &dataStream, Version v) const;
    void writeItemTypeToDatabase(const ItemType &itemType, QDataStream &dataStream, Version v) const;
    void writeItemToDatabase(const Item &item, QDataStream &dataStream, Version v) const;
    void writePCCToDatabase(const PartColorCode &pcc, QDataStream &dataStream, Version v) const;
    void writeItemChangeLogToDatabase(const ItemChangeLogEntry &e, QDataStream &dataStream, Version v) const;
    void writeColorChangeLogToDatabase(const ColorChangeLogEntry &e, QDataStream &dataStream, Version v) const;
    void writeRelationshipToDatabase(const Relationship &e, QDataStream &dataStream, Version v) const;
    void writeRelationshipMatchToDatabase(const RelationshipMatch &e, QDataStream &dataStream, Version v) const;
    void writeApiKeyToDatabase(const QByteArray &id, const QString &key, QDataStream &dataStream, Version v) const;
#endif

    static void checkIndexConsistency(const std::vector<Item> &items,
                                      const std::vector<RelationshipMatch> &relationshipMatches,
                                      size_t colorCount, size_t categoryCount,
                                      size_t itemTypeCount, const QString &fileName);

};

} // namespace BrickLink
