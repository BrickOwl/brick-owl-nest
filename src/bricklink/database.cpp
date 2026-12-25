// Copyright (C) 2004-2026 Robert Griebl
// SPDX-License-Identifier: GPL-3.0-only

#include <cstdio>
#include <cstdlib>

#include <QFile>
#include <QBuffer>
#include <QSaveFile>
#include <QFileInfo>
#include <QDir>
#include <QDirIterator>
#include <QDebug>
#include <QScopeGuard>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrlQuery>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QCoro/QCoroNetworkReply>

#include "utility/stopwatch.h"
#include "utility/chunkreader.h"
#include "utility/credentialsmanager.h"
#include "utility/exception.h"
#include "utility/transfer.h"

#include "bricklink/core.h"
#include "bricklink/database.h"
#include "bricklink/databasecrypto.h"
#if !defined(BS_BACKEND)
#  include "common/config.h"
#endif
#if !defined(BS_BACKEND)
#  include "bricklink/brickowlapi.h"
#  include "version.h"
#endif

#include "lzma/bs_lzma.h"


namespace BrickLink {

static quint32 s_generation = 0;

quint32 Database::generation()
{
    return s_generation;
}

Database::Database(QObject *parent)
    : QObject(parent)
{ }

Database::~Database()
{
    clear();
}

void Database::setUpdateInterval(int interval)
{
    m_updateInterval = interval;
}

QString Database::appUpdateMessage() const
{
    if (!m_appUpdateMessage.isEmpty())
        return m_appUpdateMessage;
    return tr("Brick Owl has changed the catalog format, and this version of Brick Owl Nest "
              "can't read the new catalog. Please update Brick Owl Nest to get the latest "
              "catalog. Until then you can keep working with the catalog you have.");
}

void Database::setAppUpdateRequired(const QString &message, const QUrl &url)
{
    m_appUpdateMessage = message;
    m_appUpdateUrl = url;
    if (!m_appUpdateRequired) {
        m_appUpdateRequired = true;
        emit appUpdateRequiredChanged(true);
    }
}

void Database::clearAppUpdateRequired()
{
    if (m_appUpdateRequired) {
        m_appUpdateRequired = false;
        m_appUpdateMessage.clear();
        m_appUpdateUrl.clear();
        emit appUpdateRequiredChanged(false);
    }
}

bool Database::isUpdateNeeded() const
{
    return (m_updateInterval > 0)
            && (!m_valid || (m_lastUpdated.secsTo(QDateTime::currentDateTime()) > m_updateInterval));
}

bool Database::wasCheckedWithin(std::chrono::seconds time) const
{
#if defined(BS_BACKEND)
    Q_UNUSED(time)
    return false;
#else
    const auto last = Config::inst()->value(u"BrickOwl/LastCatalogCheck"_qs).toDateTime();
    const qint64 age = last.isValid() ? last.secsTo(QDateTime::currentDateTimeUtc()) : -1;
    return (age >= 0) && (age < time.count());
#endif
}

QString Database::defaultDatabaseName(Version version)
{
    return u"database-v" + QString::number(int(version));
}

void Database::setUpdateStatus(UpdateStatus updateStatus)
{
    if (updateStatus != m_updateStatus) {
        m_updateStatus = updateStatus;
        emit updateStatusChanged(updateStatus);
    }
}

void Database::clear()
{
    // same as in read(): every Item and Color pointer handed out so far dangles from here on. This
    // matters on shutdown, where the cache worker threads still run while the database goes away.
    ++s_generation;

    m_colors.clear();
    m_ldrawExtraColors.clear();
    m_itemTypes.clear();
    m_categories.clear();
    m_items.clear();
    m_itemChangelog.clear();
    m_colorChangelog.clear();
    m_itemImages.clear();
    m_externalItemIds.clear();
    m_externalIdsByItem.clear();
    m_brickLinkColorIds.clear();
    m_priceGuides.clear();
    m_pool.reset();
}

bool Database::startUpdate()
{
    return startUpdate(false);
}

bool Database::startUpdate(bool force)
{
#if defined(BS_BACKEND)
    Q_UNUSED(force)
    return false;
#else
    if (m_updating || (updateStatus() == UpdateStatus::Updating))
        return false;

    m_updating = true;
    m_updateCanceled = false;
    setUpdateStatus(UpdateStatus::Updating);
    emit databaseAboutToBeReset();

    update(force); // runs on its own: the result is reported via updateFinished()
    return true;
#endif
}

QCoro::Task<QJsonObject> Database::requestInfo()
{
#if defined(BS_BACKEND)
    co_return { };
#else
    // The database is only available to Brick Owl users: the info, with the key and the
    // download url, comes from the Brick Owl API.
    // The app says which catalog version it can read, which platform it runs on and its own
    // version, so the server can tell old apps that they need updating (when the catalog format
    // changes, or when a build has to be retired).
    QUrlQuery query;
    query.addQueryItem(u"version"_qs, QString::number(int(Version::Latest)));
#if defined(Q_OS_WINDOWS)
    query.addQueryItem(u"platform"_qs, u"windows"_qs);
#elif defined(Q_OS_MACOS)
    query.addQueryItem(u"platform"_qs, u"mac"_qs);
#elif defined(Q_OS_LINUX)
    query.addQueryItem(u"platform"_qs, u"linux"_qs);
#endif
    // all 4 parts, as in the MSIX package version
    query.addQueryItem(u"app_version"_qs, u"" BRICKSTORE_VERSION ".0"_qs);

    const QJsonDocument infoDoc = co_await BrickOwlApi::inst()->get(u"nest/nest_database_info"_qs, query);
    const QJsonObject info = infoDoc.object();

    const int version = info.value(u"version").toInt();
    if ((version > int(Version::Latest)) || info.value(u"update_required").toBool()) {
        // only https links to a web page or links into the Microsoft Store are opened
        QUrl updateUrl(info.value(u"update_url").toString());
        if (!updateUrl.isValid()
                || ((updateUrl.scheme() != u"https") && (updateUrl.scheme() != u"ms-windows-store"))) {
            updateUrl.clear();
        }
        setAppUpdateRequired(info.value(u"message").toString().trimmed(), updateUrl);
        Config::inst()->remove(u"BrickOwl/LastCatalogCheck"_qs); // ask again on the next start
    } else {
        clearAppUpdateRequired();
        Config::inst()->setValue(u"BrickOwl/LastCatalogCheck"_qs, QDateTime::currentDateTimeUtc());
    }
    co_return info;
#endif
}

QCoro::Task<> Database::checkIn()
{
#if !defined(BS_BACKEND)
    if (m_updating)
        co_return;
    try {
        co_await requestInfo();
    } catch (const Exception &e) {
        qWarning().noquote() << "Catalog check failed:" << e.errorString();
    }
#endif
    co_return;
}

QCoro::Task<> Database::update(bool force)
{
#if defined(BS_BACKEND)
    Q_UNUSED(force)
    co_return;
#else
    emit updateStarted();

    bool success = false;
    bool upToDate = false;
    bool appUpdateRequired = false;
    QString error;

    try {
        const QJsonObject info = co_await requestInfo();
        if (isAppUpdateRequired()) {
            appUpdateRequired = true;
            throw Exception(appUpdateMessage());
        }

        const int version = info.value(u"version").toInt();
        if (version != int(Version::Latest))
            throw Exception(tr("Brick Owl offers an incompatible catalog (version %1).").arg(version));

        QByteArray key = QByteArray::fromBase64(info.value(u"key").toString().toLatin1());
        const QByteArray sha512 = QByteArray::fromHex(info.value(u"sha512").toString().toLatin1());
        const qint64 size = info.value(u"size").toInteger();
        const QUrl url(info.value(u"url").toString());

        if ((key.size() != DatabaseCrypto::KeySize) || (sha512.size() != 64) || (size <= 0)
                || !url.isValid() || (url.scheme() != u"https")) {
            throw Exception(tr("Brick Owl sent invalid catalog information."));
        }

        const QString localFile = localDatabaseFileName();
        const QString hashFile = localFile + u".sha512";
        QByteArray localSha512;
        if (QFile f(hashFile); f.open(QIODevice::ReadOnly))
            localSha512 = QByteArray::fromHex(f.readAll().trimmed());

        if (!force && m_valid && QFile::exists(localFile) && (localSha512 == sha512)) {
            upToDate = true;
        } else {
            QNetworkRequest req(url);
            req.setHeader(QNetworkRequest::UserAgentHeader, Transfer::defaultUserAgent());
            req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::NoLessSafeRedirectPolicy);
            req.setTransferTimeout(5 * 60 * 1000);
            // The url is either the Brick Owl API or a signed download link of a storage service,
            // which must not see the API key (and would refuse an extra Authorization header)
            const QString host = url.host().toLower();
            if ((host == u"brickowl.com") || host.endsWith(u".brickowl.com"))
                req.setRawHeader("Authorization", "Bearer " + BrickOwlApi::inst()->apiKey().toUtf8());

            if (!m_nam)
                m_nam = new QNetworkAccessManager(this);
            QNetworkReply *rawReply = m_nam->get(req);
            m_reply = rawReply;
            connect(rawReply, &QNetworkReply::downloadProgress,
                    this, [this, size](qint64 received, qint64 total) {
                if (total <= 0)
                    total = size;
                emit updateProgress(int(received / 1024), int(total / 1024));
            });
            std::unique_ptr<QNetworkReply> reply(co_await rawReply);
            m_reply = nullptr;

            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (m_updateCanceled)
                throw Exception(tr("Canceled."));
            if ((reply->error() != QNetworkReply::NoError) || (status != 200))
                throw Exception(tr("The download failed: %1").arg(reply->errorString()));

            const QByteArray encrypted = reply->readAll();
            if ((encrypted.size() != size)
                    || (QCryptographicHash::hash(encrypted, QCryptographicHash::Sha512) != sha512)) {
                throw Exception(tr("The downloaded catalog is incomplete or damaged."));
            }

            // only keep what can actually be loaded
            readFromData(decryptDatabase(encrypted, key), url.toString(QUrl::RemoveQuery));

            QSaveFile f(localFile);
            if (!f.open(QIODevice::WriteOnly) || (f.write(encrypted) != encrypted.size()) || !f.commit())
                throw Exception(&f, "could not save the catalog");
            CredentialsManager::save(u"BrickOwlNest"_qs, u"Nest-Database-Key"_qs, key.toBase64());
            if (QFile hf(hashFile); hf.open(QIODevice::WriteOnly | QIODevice::Truncate))
                hf.write(sha512.toHex());
        }
        key.fill('\0');
        success = true;
        clearAppUpdateRequired();
    } catch (const Exception &e) {
        error = e.errorString();
    }

    m_updating = false;
    if (upToDate)
        emit updateFinished(true, tr("Already up-to-date."));
    else if (appUpdateRequired)
        emit updateFinished(false, { }); // the app shows its own dialog, with a link to the update
    else if (success)
        emit updateFinished(true, { });
    else
        emit updateFinished(false, tr("Could not load the new database") + u":\n" + error);
    setUpdateStatus(success ? UpdateStatus::Ok : UpdateStatus::UpdateFailed);
    emit databaseReset();
#endif
}

void Database::cancelUpdate()
{
    if (m_reply) {
        m_updateCanceled = true;
        m_reply->abort();
    }
}

QString Database::localDatabaseFileName()
{
    return core()->dataPath() + u"nest_database-v" + QString::number(int(Version::Latest)) + u".enc";
}

QByteArray Database::decryptDatabase(const QByteArray &encrypted, const QByteArray &key)
{
    const QByteArray compressed = DatabaseCrypto::decrypt(encrypted, key);

    QByteArray plain;
    QBuffer out(&plain);
    LZMA::DecompressFilter lzma(&out); // opens the buffer itself
    if (!lzma.open(QIODevice::WriteOnly) || (lzma.write(compressed) != compressed.size()))
        throw Exception("could not decompress the database: %1").arg(lzma.errorString());
    lzma.close();
    return plain;
}

void Database::read(const QString &fileName)
{
    QString path = fileName;
    if (path.isEmpty()) {
        path = localDatabaseFileName();
#if !defined(BS_BACKEND)
        // older versions kept the catalog database in an older file format
        const QString oldPlainCopy = core()->dataPath() + defaultDatabaseName();
        QFile::remove(oldPlainCopy);
        QFile::remove(oldPlainCopy + u".etag");
#endif
    }

    QFile f(path);
    if (!f.open(QFile::ReadOnly))
        throw Exception(&f, "could not open database for reading");
    QByteArray data = f.readAll();
    f.close();

    if (DatabaseCrypto::isEncrypted(data)) {
        QByteArray key = QByteArray::fromBase64(CredentialsManager::load(u"BrickOwlNest"_qs,
                                                                         u"Nest-Database-Key"_qs));
        if (key.isEmpty())
            throw Exception("the key of the database is missing");
        data = decryptDatabase(data, key);
        key.fill('\0');
    }
    readFromData(data, path);
}

void Database::readFromData(const QByteArray &data, const QString &sourceName)
{
    try {
        auto *sw = new stopwatch("Loading database");

        QByteArray ba = data;
        QBuffer buf(&ba);
        buf.open(QIODevice::ReadOnly);
        ChunkReader cr(&buf, QDataStream::LittleEndian);
        QDataStream &ds = cr.dataStream();

        ds.startTransaction();
        cr.startChunk();

        if (cr.chunkId() != ChunkId("BSDB"))
            throw Exception("invalid database format - wrong magic (%1)").arg(sourceName);

        if (cr.chunkVersion() != int(Version::Latest)) {
            throw Exception("invalid database version: expected %1, but got %2")
                .arg(int(Version::Latest)).arg(cr.chunkVersion());
        }

        bool gotColors = false, gotCategories = false, gotItemTypes = false, gotItems = false;
        bool gotChangeLog = false, gotRelationships = false, gotRelationshipMatches = false;
        bool gotApiKeys = false, gotApiQuirks = false;

        auto check = [&ds, &sourceName]() {
            if (ds.status() != QDataStream::Ok)
                throw Exception("failed to read from database (%1) at position %2")
                    .arg(sourceName).arg(ds.device()->pos());
        };

        auto sizeCheck = [&sourceName, &buf](uint s, uint max) {
            if (s > max)
                throw Exception("failed to read from database (%1) at position %2: size value %L3 is larger than expected maximum %L4")
                    .arg(sourceName).arg(buf.pos()).arg(s).arg(max);
        };

        // This is the new pool. We need to keep the old alive till the scope end
        std::unique_ptr<MemoryResource> pool(new DatabaseMonotonicMemoryResource(1024*1024));

        QDateTime                        generationDate;
        std::vector<Color>               colors;
        std::vector<Color>               ldrawExtraColors;
        std::vector<Category>            categories;
        std::vector<ItemType>            itemTypes;
        std::vector<Item>                items;
        std::vector<ItemChangeLogEntry>  itemChangelog;
        std::vector<ColorChangeLogEntry> colorChangelog;
        std::vector<Relationship>        relationships;
        std::vector<RelationshipMatch>   relationshipMatches;
        uint                             latestChangelogId = 0;
        QHash<QByteArray, QString>       apiKeys;
        QSet<ApiQuirk>                   apiQuirks;
        std::vector<ItemImage>           itemImages;
        std::vector<std::pair<QByteArray, quint32>> externalItemIds;
        std::vector<std::pair<quint32, quint16>> brickLinkColorIds;
        std::vector<PriceGuideEntry>     priceGuides;

        while (cr.startChunk()) {
            switch (cr.chunkIdAndVersion()) {
            case ChunkIdAndVersion("DATE", 1): {
                ds >> generationDate;
                break;
            }
            case ChunkIdAndVersion("COL ", 1): {
                quint32 colc = 0;
                ds >> colc;
                check();
                sizeCheck(colc, 1'000);

                colors.resize(colc);
                for (quint32 i = 0; i < colc; ++i) {
                    readColorFromDatabase(colors[i], ds, pool.get());
                    check();
                }
                gotColors = true;
                break;
            }
            case ChunkIdAndVersion("LCOL", 1): { // optional, can be missing or empty
                quint32 colc = 0;
                ds >> colc;
                check();
                sizeCheck(colc, 1'000);

                ldrawExtraColors.resize(colc);
                for (quint32 i = 0; i < colc; ++i) {
                    readColorFromDatabase(ldrawExtraColors[i], ds, pool.get());
                    check();
                }
                break;
            }
            case ChunkIdAndVersion("CAT ", 1): {
                quint32 catc = 0;
                ds >> catc;
                check();
                sizeCheck(catc, 10'000);

                categories.resize(catc);
                for (quint32 i = 0; i < catc; ++i) {
                    readCategoryFromDatabase(categories[i], ds, pool.get());
                    check();
                }
                gotCategories = true;
                break;
            }
            case ChunkIdAndVersion("TYPE", 1): {
                quint32 ittc = 0;
                ds >> ittc;
                check();
                sizeCheck(ittc, 20);

                itemTypes.resize(ittc);
                for (quint32 i = 0; i < ittc; ++i) {
                    readItemTypeFromDatabase(itemTypes[i], ds, pool.get());
                    check();
                }
                gotItemTypes = true;
                break;
            }
            case ChunkIdAndVersion("ITEM", 1): {
                quint32 itc = 0;
                ds >> itc;
                check();
                sizeCheck(itc, 1'000'000);

                items.resize(itc);
                for (quint32 i = 0; i < itc; ++i) {
                    readItemFromDatabase(items[i], ds, pool.get());
                    check();
                }
                gotItems = true;
                break;
            }
            case ChunkIdAndVersion("CHGL", 2): {
                quint32 clid = 0, clic = 0, clcc = 0;
                ds >> clid >> clic >> clcc;
                check();
                sizeCheck(clic, 1'000'000);
                sizeCheck(clcc, 1'000);

                itemChangelog.resize(clic);
                for (quint32 i = 0; i < clic; ++i) {
                    readItemChangeLogFromDatabase(itemChangelog[i], ds, pool.get());
                    check();
                }
                colorChangelog.resize(clcc);
                for (quint32 i = 0; i < clcc; ++i) {
                    readColorChangeLogFromDatabase(colorChangelog[i], ds, pool.get());
                    check();
                }
                latestChangelogId = clid;
                gotChangeLog = true;
                break;
            }
            case ChunkIdAndVersion("REL ", 1): {
                quint32 relc = 0;
                ds >> relc;
                check();
                sizeCheck(relc, 1'000);

                relationships.resize(relc);
                for (quint32 i = 0; i < relc; ++i) {
                    readRelationshipFromDatabase(relationships[i], ds, pool.get());
                    check();
                }
                gotRelationships = true;
                break;
            }
            case ChunkIdAndVersion("RELM", 1): {
                quint32 matchc = 0;
                ds >> matchc;
                check();
                sizeCheck(matchc, 1'000'000);

                relationshipMatches.resize(matchc);
                for (quint32 i = 0; i < matchc; ++i) {
                    readRelationshipMatchFromDatabase(relationshipMatches[i], ds, pool.get());
                    check();
                }
                gotRelationshipMatches = true;
                break;
            }
            case ChunkIdAndVersion("AKEY", 1): {
                quint32 akeyc = 0;
                ds >> akeyc;
                check();
                sizeCheck(akeyc, 100);

                for (quint32 i = 0; i < akeyc; ++i) {
                    QByteArray id;
                    QString key;
                    readApiKeyFromDatabase(id, key, ds, pool.get());
                    check();
                    apiKeys.insert(id, key);
                }
                gotApiKeys = true;
                break;
            }
            case ChunkIdAndVersion("BOIM", 1): { // Brick Owl image paths
                quint32 imgc = 0;
                ds >> imgc;
                check();
                sizeCheck(imgc, 4'000'000);

                itemImages.resize(imgc);
                for (quint32 i = 0; i < imgc; ++i) {
                    ItemImage &img = itemImages[i];
                    quint8 smallExt, mediumExt;
                    ds >> img.itemIndex >> img.colorIndex >> smallExt >> mediumExt
                        >> img.name.deserialize(pool.get());
                    img.smallExtension = ItemImage::Extension(smallExt);
                    img.mediumExtension = ItemImage::Extension(mediumExt);
                    check();
                }
                break;
            }
            case ChunkIdAndVersion("BOXI", 1): { // external item ids: BrickLink and design ids
                quint32 count = 0;
                ds >> count;
                check();
                sizeCheck(count, 10'000'000);
                externalItemIds.resize(count);
                for (auto &[key, index] : externalItemIds) {
                    ds >> key >> index;
                    check();
                }
                break;
            }
            case ChunkIdAndVersion("BOXC", 1): { // BrickLink color ids
                quint32 count = 0;
                ds >> count;
                check();
                sizeCheck(count, 10'000);
                brickLinkColorIds.resize(count);
                for (auto &[blId, index] : brickLinkColorIds) {
                    ds >> blId >> index;
                    check();
                }
                break;
            }
            case ChunkIdAndVersion("BOPG", 2): { // optional: Brick Owl's price guides
                quint32 count = 0;
                ds >> count;
                check();
                sizeCheck(count, 10'000'000);
                priceGuides.resize(count);
                for (auto &pg : priceGuides) {
                    ds >> pg.itemIndex >> pg.colorIndex;
                    for (int c = 0; c < 2; ++c)
                        ds >> pg.quantities[c] >> pg.lots[c];
                    for (int t = 0; t < 2; ++t) {
                        for (int c = 0; c < 2; ++c) {
                            for (int p = 0; p < 4; ++p)
                                ds >> pg.milliGbp[t][c][p];
                        }
                    }
                    check();
                }
                break;
            }
            case ChunkIdAndVersion("QIRK", 1): {
                quint32 qkeyc = 0;
                ds >> qkeyc;
                check();
                sizeCheck(qkeyc, 100);

                for (quint32 i = 0; i < qkeyc; ++i) {
                    quint32 quirk;
                    ds >> quirk;
                    check();
                    apiQuirks.insert(static_cast<BrickLink::ApiQuirk>(quirk));
                }
                gotApiQuirks = true;
                break;
            }
            default: {
                cr.skipChunk();
                check();
                break;
            }
            }
            cr.endChunk();
        }
        cr.endChunk();
        ds.commitTransaction();

        delete sw;

        if (!gotColors || !gotCategories || !gotItemTypes || !gotItems || !gotChangeLog
            || !gotRelationships || !gotRelationshipMatches || !gotApiKeys) {
            throw Exception("not all required data chunks were found in the database (%1)")
                .arg(sourceName);
        }

        // The chunks above are validated for size, but the cross-reference indices that items and
        // matches hold into the other collections are not
        checkIndexConsistency(items, relationshipMatches, colors.size(), categories.size(),
                              itemTypes.size(), sourceName);

        // every Item and Color pointer handed out so far dangles from here on
        ++s_generation;

        m_colors = std::move(colors);
        m_ldrawExtraColors = std::move(ldrawExtraColors);
        m_categories = std::move(categories);
        m_itemTypes = std::move(itemTypes);
        m_items = std::move(items);
        m_itemChangelog = std::move(itemChangelog);
        m_colorChangelog = std::move(colorChangelog);
        m_relationships = std::move(relationships);
        m_relationshipMatches = std::move(relationshipMatches);
        m_latestChangelogId = latestChangelogId;
        m_apiKeys = apiKeys;
        m_itemImages = std::move(itemImages);
        m_externalItemIds = std::move(externalItemIds);
        m_externalIdsByItem.clear();
        m_brickLinkColorIds = std::move(brickLinkColorIds);
        // lookups depend on the order, and the item and color indexes on the database
        std::erase_if(priceGuides, [&](const PriceGuideEntry &pg) {
            return (pg.itemIndex >= m_items.size()) || (pg.colorIndex >= m_colors.size());
        });
        if (!std::is_sorted(priceGuides.cbegin(), priceGuides.cend()))
            std::sort(priceGuides.begin(), priceGuides.end());
        m_priceGuides = std::move(priceGuides);
        const auto oldQuirks = m_apiQuirks;
        m_apiQuirks = gotApiQuirks ? apiQuirks.intersect(Core::knownApiQuirks())
                                   : Core::knownApiQuirks();

        m_pool.swap(pool);

        Color::s_colorImageCache.clear();

        if (generationDate != m_lastUpdated) {
            m_lastUpdated = generationDate;
            emit lastUpdatedChanged(generationDate);
        }
        if (!m_valid) {
            m_valid = true;
            emit validChanged(m_valid);
        }

        bool itemTypeInfo = false;
#if defined(QT_DEBUG)
        itemTypeInfo = true;
#endif
        bool apiQuirksInfo = (m_apiQuirks != oldQuirks);

        qInfo().noquote() << dumpDatabaseInformation(u"Loaded database from " + sourceName,
                                                     itemTypeInfo, apiQuirksInfo);
    } catch (const Exception &e) {
        if (m_valid) {
            m_valid = false;
            emit validChanged(m_valid);
        }
        qWarning() << "Loading database failed:" << e.errorString();
        throw;
    }
}

QString Database::dumpDatabaseInformation(const QString &title, bool itemTypeInfo, bool apiQuirksInfo) const
{
    QVector<std::pair<QString, QString>> log = {
        { u"Generated at"_qs, m_lastUpdated.toString(u"dd MMM yyyy HH:mm:ss t") },
        { u"Changelog Id"_qs, QString::number(m_latestChangelogId).rightJustified(10) },
        { u"  Items"_qs,      QString::number(m_itemChangelog.size()).rightJustified(10) },
        { u"  Colors"_qs,     QString::number(m_colorChangelog.size()).rightJustified(10) },
        { u"Relationships"_qs,QString::number(m_relationships.size()).rightJustified(10) },
        { u"  Matches"_qs,    QString::number(m_relationshipMatches.size()).rightJustified(10) },
        { u"Item Types"_qs,   QString::number(m_itemTypes.size()).rightJustified(10) },
        { u"Categories"_qs,   QString::number(m_categories.size()).rightJustified(10) },
        { u"Colors"_qs,       QString::number(m_colors.size()).rightJustified(10) },
        { u"LDraw Colors"_qs, QString::number(m_ldrawExtraColors.size()).rightJustified(10) },
        { u"Items"_qs,        QString::number(m_items.size()).rightJustified(10) },
        { u"Price Guides"_qs, QString::number(m_priceGuides.size()).rightJustified(10) },
    };

    if (itemTypeInfo) {
        std::vector<int> itemCount(m_itemTypes.size());
        for (const auto &item : std::as_const(m_items))
            ++itemCount[item.m_itemTypeIndex];
        for (size_t i = 0; i < m_itemTypes.size(); ++i) {
            log.append({ u"  "_qs + m_itemTypes.at(i).name(),
                        QString::number(itemCount.at(i)).rightJustified(10) });
        }
    }

    QString out = title;
    qsizetype leftSize = 0;
    for (const auto &logPair : std::as_const(log))
        leftSize = std::max(leftSize, logPair.first.length());
    for (const auto &logPair : std::as_const(log))
        out = out + u"\n  " + logPair.first.leftJustified(leftSize) + u": " + logPair.second;

    if (apiQuirksInfo) {
        QStringList output;
        output.reserve(m_apiQuirks.size());
        for (auto apiQuirk : std::as_const(m_apiQuirks))
            output << Core::apiQuirkDescription(apiQuirk);
        output.sort();
        if (output.isEmpty())
            output << u"(None)"_qs;
        out = out + u"\n\nCurrently active BrickLink API quirks:\n  " + output.join(u"\n  ");
    }
    return out;
}


QString Database::imageBaseUrl()
{
    return u"https://img.brickowl.com/files/image_cache/"_qs;
}

Database::ItemImage::Extension Database::ItemImage::extensionFromString(QStringView ext)
{
    if (ext == u"jpg")  return Jpg;
    if (ext == u"jpeg") return Jpeg;
    if (ext == u"png")  return Png;
    if (ext == u"gif")  return Gif;
    if (ext == u"webp") return Webp;
    return FullUrl;
}

QString Database::ItemImage::extensionToString(Extension ext)
{
    switch (ext) {
    case Jpg:  return u"jpg"_qs;
    case Jpeg: return u"jpeg"_qs;
    case Png:  return u"png"_qs;
    case Gif:  return u"gif"_qs;
    case Webp: return u"webp"_qs;
    default:   return { };
    }
}

QString Database::ItemImage::smallUrl() const
{
    if (smallExtension == FullUrl)
        return name.asQString();
    return imageBaseUrl() + u"small/" + name.asQString() + u'.' + extensionToString(smallExtension);
}

QString Database::ItemImage::mediumUrl() const
{
    if (mediumExtension == FullUrl)
        return name.asQString();
    return imageBaseUrl() + u"medium/" + name.asQString() + u'.' + extensionToString(mediumExtension);
}

const Database::ItemImage *Database::itemImage(uint itemIndex, uint colorIndex) const
{
    ItemImage key;
    key.itemIndex = itemIndex;
    key.colorIndex = quint16(colorIndex);
    auto it = std::lower_bound(m_itemImages.cbegin(), m_itemImages.cend(), key);
    if ((it != m_itemImages.cend()) && (it->itemIndex == itemIndex) && (it->colorIndex == colorIndex))
        return &(*it);
    return nullptr;
}

std::vector<uint> Database::itemIndexesForExternalId(ExternalIdKind kind, QByteArrayView id) const
{
    const QByteArray key = char(kind) + id.toByteArray().toLower();
    auto range = std::equal_range(m_externalItemIds.cbegin(), m_externalItemIds.cend(),
                                  std::pair<QByteArray, quint32> { key, 0 },
                                  [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<uint> result;
    for (auto it = range.first; it != range.second; ++it)
        result.push_back(it->second);
    return result;
}

const Database::PriceGuideEntry *Database::priceGuideEntry(uint itemIndex, uint colorIndex) const
{
    PriceGuideEntry key;
    key.itemIndex = itemIndex;
    key.colorIndex = quint16(colorIndex);
    auto it = std::lower_bound(m_priceGuides.cbegin(), m_priceGuides.cend(), key);
    if ((it != m_priceGuides.cend()) && (*it == key))
        return &(*it);
    return nullptr;
}

QByteArrayList Database::externalIdsForItem(uint itemIndex, ExternalIdKind kind) const
{
    {
        QMutexLocker locker(&m_externalIdsByItemLock);
        if (m_externalIdsByItem.empty() && !m_externalItemIds.empty()) {
            m_externalIdsByItem.reserve(m_externalItemIds.size());
            for (quint32 i = 0; i < quint32(m_externalItemIds.size()); ++i)
                m_externalIdsByItem.emplace_back(m_externalItemIds[i].second, i);
            std::sort(m_externalIdsByItem.begin(), m_externalIdsByItem.end());
        }
    }
    auto range = std::equal_range(m_externalIdsByItem.cbegin(), m_externalIdsByItem.cend(),
                                  std::pair<quint32, quint32> { itemIndex, 0 },
                                  [](const auto &a, const auto &b) { return a.first < b.first; });
    QByteArrayList result;
    for (auto it = range.first; it != range.second; ++it) {
        const QByteArray &key = m_externalItemIds[it->second].first;
        if (!key.isEmpty() && (key.at(0) == char(kind)))
            result << key.mid(1);
    }
    std::sort(result.begin(), result.end());
    return result;
}

int Database::colorIndexForBrickLinkId(uint brickLinkColorId) const
{
    auto it = std::lower_bound(m_brickLinkColorIds.cbegin(), m_brickLinkColorIds.cend(),
                               std::pair<quint32, quint16> { brickLinkColorId, 0 },
                               [](const auto &a, const auto &b) { return a.first < b.first; });
    if ((it != m_brickLinkColorIds.cend()) && (it->first == brickLinkColorId))
        return it->second;
    return -1;
}

void Database::remove()
{
    QString dbDir = core()->dataPath();
    QString dbNameFilter = defaultDatabaseName(Version::Invalid);
    dbNameFilter[dbNameFilter.length() - 1] = u'*';

    QDirIterator dit(dbDir, { dbNameFilter, u"nest_database-v*"_qs }, QDir::Files);
    while (dit.hasNext())
        QFile::remove(dit.next());
}


///////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////


void Database::readColorFromDatabase(Color &col, QDataStream &dataStream, MemoryResource *pool)
{
    quint32 flags;

    dataStream >> col.m_id >> col.m_name.deserialize(pool) >> col.m_ldraw_id >> col.m_color
        >> flags >> col.m_popularity >> col.m_year_from >> col.m_year_to;
    col.m_type = static_cast<ColorType>(flags);

    dataStream >> col.m_ldraw_color >> col.m_ldraw_edge_color >> col.m_luminance
            >> col.m_particleMinSize >> col.m_particleMaxSize >> col.m_particleColor
            >> col.m_particleFraction >> col.m_particleVFraction;
}


void Database::readCategoryFromDatabase(Category &cat, QDataStream &dataStream, MemoryResource *pool)
{
    dataStream >> cat.m_id >> cat.m_name.deserialize(pool) >> cat.m_year_from >> cat.m_year_to
        >> cat.m_year_recency >> cat.m_has_inventories;
}


void Database::readItemTypeFromDatabase(ItemType &itt, QDataStream &dataStream, MemoryResource *pool)
{
    quint8 flags = 0;
    dataStream >> reinterpret_cast<qint8 &>(itt.m_id) >> itt.m_name.deserialize(pool) >> flags
        >> itt.m_categoryIndexes.deserialize(pool);

    itt.m_has_inventories   = flags & 0x01;
    itt.m_has_colors        = flags & 0x02;
    itt.m_has_weight        = flags & 0x04;
    itt.m_has_subconditions = flags & 0x10;
}


void Database::readItemFromDatabase(Item &item, QDataStream &dataStream, MemoryResource *pool)
{
    quint16 itemTypeIndex;
    quint16 defaultColorIndex;

    dataStream
        >> item.m_id.deserialize(pool)
        >> item.m_name.deserialize(pool)
        >> itemTypeIndex
        >> defaultColorIndex
        >> item.m_year_from
        >> item.m_year_to
        >> item.m_weight;

    item.m_itemTypeIndex = itemTypeIndex;
    item.m_defaultColorIndex = defaultColorIndex;

    dataStream >> item.m_appears_in.deserialize(pool);
    dataStream >> item.m_consists_of.deserialize(pool);
    dataStream >> item.m_knownColorIndexes.deserialize(pool);
    dataStream >> item.m_categoryIndexes.deserialize(pool);
    dataStream >> item.m_relationshipMatchIds.deserialize(pool);
    dataStream >> item.m_dimensions.deserialize(pool);
    dataStream >> item.m_pccs.deserialize(pool);
    dataStream >> item.m_alternateIds.deserialize(pool);
}

/*! Validates that all the cross-reference indices the items and matches hold into the other
    collections are within bounds. Throws an Exception on the first out-of-range index, so a
    corrupt download is rejected instead of causing an out-of-bounds access later on.
*/
void Database::checkIndexConsistency(const std::vector<Item> &items,
                                     const std::vector<RelationshipMatch> &relationshipMatches,
                                     size_t colorCount, size_t categoryCount,
                                     size_t itemTypeCount, const QString &fileName)
{
    // 0xf / 0xfff are the "none" sentinels for the item-type and default-color bitfields
    // (see Item::itemType() / Item::defaultColor()); all other indices must be in range.
    auto indexCheck = [&fileName](quint64 index, size_t count, const char *what) {
        if (index >= count) {
            throw Exception("invalid database (%1): %2 index %L3 is out of range (%L4)")
                .arg(fileName).arg(QLatin1String(what)).arg(index).arg(count);
        }
    };

    for (const Item &item : items) {
        if (item.m_itemTypeIndex != 0xf)
            indexCheck(item.m_itemTypeIndex, itemTypeCount, "item-type");
        if (item.m_defaultColorIndex != 0xfff)
            indexCheck(item.m_defaultColorIndex, colorCount, "default-color");

        for (const quint16 ci : item.m_categoryIndexes)
            indexCheck(ci, categoryCount, "category");
        for (const quint16 ci : item.m_knownColorIndexes)
            indexCheck(ci, colorCount, "known-color");

        for (const Item::ConsistsOf &co : item.m_consists_of) {
            indexCheck(co.m_itemIndex, items.size(), "consists-of item");
            indexCheck(co.m_colorIndex, colorCount, "consists-of color");
        }
        for (const Item::PCC &pcc : item.m_pccs)
            indexCheck(pcc.m_colorIndex, colorCount, "PCC color");

        // m_appears_in is a two-level structure (see Item::appearsIn()): a color-header record
        // (m_colorBits) followed by m_colorSize item records (m_itemBits). Validate the indices
        // and that the nested sizes stay within the array.
        const auto begin = item.m_appears_in.cbegin();
        const auto end = item.m_appears_in.cend();
        for (auto it = begin; it != end; ) {
            indexCheck(it->m_colorBits.m_colorIndex, colorCount, "appears-in color");
            const quint32 vectorSize = it->m_colorBits.m_colorSize;
            ++it;
            if (vectorSize > quint32(end - it)) {
                throw Exception("invalid database (%1): appears-in record size %L2 exceeds the array")
                    .arg(fileName).arg(vectorSize);
            }
            for (quint32 i = 0; i < vectorSize; ++i, ++it)
                indexCheck(it->m_itemBits.m_itemIndex, items.size(), "appears-in item");
        }
    }

    // m_relationshipMatchIds holds match ids (resolved via the bounds-safe Core::relationshipMatch()),
    // not array indices - but a match's own m_itemIndexes do index into the items vector.
    for (const RelationshipMatch &match : relationshipMatches) {
        for (const uint idx : match.m_itemIndexes)
            indexCheck(idx, items.size(), "relationship-match item");
    }
}

void Database::readItemChangeLogFromDatabase(ItemChangeLogEntry &e, QDataStream &dataStream, MemoryResource *pool)
{
    dataStream >> e.m_id >> e.m_julianDay >> e.m_fromTypeAndId.deserialize(pool)
        >> e.m_toTypeAndId.deserialize(pool);
}

void Database::readColorChangeLogFromDatabase(ColorChangeLogEntry &e, QDataStream &dataStream, MemoryResource *)
{
    dataStream >> e.m_id >> e.m_julianDay >> e.m_fromColorId >> e.m_toColorId;
}

void Database::readRelationshipFromDatabase(Relationship &e, QDataStream &dataStream, MemoryResource *pool)
{
    dataStream >> e.m_id >> e.m_name.deserialize(pool) >> e.m_count;
}

void Database::readRelationshipMatchFromDatabase(RelationshipMatch &match, QDataStream &dataStream, MemoryResource *pool)
{
    dataStream >> match.m_id >> match.m_relationshipId >> match.m_itemIndexes.deserialize(pool);
}

// This is minimal protection, but it's still better than storing the keys in plain text.
static QByteArray scramble(const QByteArray &array, Database::Version v)
{
    auto xorByteArray = [](const QByteArray &data, const QByteArray &key) -> QByteArray
    {
        QByteArray result;
        result.resize(data.size());
        for (int i = 0; i < data.size(); ++i)
            result[i] = data[i] ^ key[i % key.size()];
        return result;
    };

    // cache the scramble keys for faster DB reloading
    static QHash<Database::Version, QByteArray> scrambleKeys;
    QByteArray scrambleKey = scrambleKeys.value(v);
    if (scrambleKey.isEmpty()) {
        scrambleKey = "DBv" + QByteArray::number(int(v));
        scrambleKey = QCryptographicHash::hash(scrambleKey, QCryptographicHash::Blake2s_128);
        scrambleKeys.insert(v, scrambleKey);
    }
    return xorByteArray(array, scrambleKey);
}

void Database::readApiKeyFromDatabase(QByteArray &id, QString &key, QDataStream &dataStream,  MemoryResource *)
{
    QByteArray idScrambled, keyScrambled;
    dataStream >> idScrambled >> keyScrambled;

    id = scramble(idScrambled, Version::Latest);
    key = QString::fromUtf8(scramble(keyScrambled, Version::Latest));
}

} // namespace BrickLink

//#include "moc_database.cpp" // QTBUG-98845
