// Copyright (C) 2004-2026 Robert Griebl
// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#include <QtCore/QFile>
#include <QtCore/QMap>
#include <QtGui/QIcon>

#if !defined(BS_BACKEND)
#  include "common/currency.h"
#endif
#include "utility/appstatistics.h"
#include "utility/cache.h"
#include "bricklink/priceguide.h"
#include "bricklink/core.h"
#include "bricklink/database.h"
#include "bricklink/item.h"
#include "bricklink/color.h"


namespace BrickLink {

PriceGuide::PriceGuide(Private, const Item *item, const Color *color, VatType vatType)
    : m_item(item)
    , m_color(color)
    , m_generation(Database::generation())
    , m_vatType(vatType)
{ }

bool PriceGuide::isStale() const
{
    return (m_generation != Database::generation());
}

const Item *PriceGuide::item() const
{
    return isStale() ? nullptr : m_item;
}

const Color *PriceGuide::color() const
{
    return isStale() ? nullptr : m_color;
}

PriceGuide::~PriceGuide()
{
    // No cancelUpdate() here: while an update is queued or running, the retriever owns a reference
    // to this price guide, so we could not be destroyed at all.
}

void PriceGuide::setIsValid(bool valid)
{
    if (valid != m_valid) {
        m_valid = valid;
        emit isValidChanged(valid);
    }
}

void PriceGuide::setUpdateStatus(UpdateStatus status)
{
    if (status != m_updateStatus) {
        m_updateStatus = status;
        emit updateStatusChanged(status);
    }
}

void PriceGuide::setLastUpdated(const QDateTime &dt)
{
    if (dt != m_lastUpdated) {
        m_lastUpdated = dt;
        emit lastUpdatedChanged(dt);
    }
}

double PriceGuide::price(Time t, Condition c, Price p) const
{
    // Brick Owl's prices are in GBP, but prices are handled in USD everywhere else
    double gbpToUsd = 0;
#if !defined(BS_BACKEND)
    const double gbpRate = Currency::inst()->rate(u"GBP"_qs);
    if (gbpRate > 0)
        gbpToUsd = 1 / gbpRate;
#endif
    return m_data.gbpPrices[int(t)][int(c)][int(p)] * gbpToUsd;
}


///////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////


class PriceGuideCachePrivate
{
public:
    Cache<quint64, PriceGuide> m_cache;
    Core *m_core;
    QMap<QString, VatType> m_vatType;  // key: retrieverId()
    int m_cacheStatId = -1;

    static quint64 cacheKey(const Item *item, const Color *color, VatType vatType)
    {
        // 24 bit reserved | 8 bit vat-type | 11 bit color-index | 21 bit item-index
        return (quint64(quint8(vatType)) << 32)
               | (quint64(color ? (color->index() + 1) : 0) << 21)
               | (quint64(item ? (item->index() + 1) : 0));
    }
};


PriceGuideCache::PriceGuideCache(Core *core)
    : QObject(core)
    , d(new PriceGuideCachePrivate)
{
    d->m_core = core;
    d->m_cacheStatId = AppStatistics::inst()->addSource(u"Price-guides in memory cache"_qs);
    d->m_cache.setMaxCost(5000); // each price guide has a cost of 1

    // the price guides used to be downloaded one by one and cached on disk: that cache is not
    // needed anymore
    const QString oldCache = core->dataPath() + u"priceguide_cache.sqlite"_qs;
    for (const auto &suffix : { u""_qs, u"-wal"_qs, u"-shm"_qs }) {
        if (QFile::exists(oldCache + suffix))
            QFile::remove(oldCache + suffix);
    }
}

PriceGuideCache::~PriceGuideCache()
{
    delete d;
}

void PriceGuideCache::clearCache()
{
    // Price guides that are still in use simply outlive the cache entry now
    d->m_cache.clear();
    AppStatistics::inst()->update(d->m_cacheStatId, d->m_cache.size());
}

QPair<int, int> PriceGuideCache::cacheStats() const
{
    return qMakePair(d->m_cache.totalCost(), d->m_cache.maxCost());
}

PriceGuideRef PriceGuideCache::priceGuide(const Item *item, const Color *color, bool highPriority)
{
    return priceGuide(item, color, currentVatType(), highPriority);
}

PriceGuideRef PriceGuideCache::priceGuide(const Item *item, const Color *color, VatType vatType,
                                          bool /*highPriority*/)
{
    if (!item || !color || !supportedVatTypes().contains(vatType))
        return { };

    auto key = PriceGuideCachePrivate::cacheKey(item, color, vatType);
    PriceGuideRef pg = d->m_cache[key];

    // see PictureCache::picture()
    if (pg && pg->isStale()) {
        d->m_cache.remove(key);
        pg.reset();
    }

    if (!pg) {
        PriceGuideRef newPg { new PriceGuide(PriceGuide::Private { }, item, color, vatType) };
        fill(newPg.get());
        pg = d->m_cache.insert(key, std::move(newPg));
        AppStatistics::inst()->update(d->m_cacheStatId, d->m_cache.size());
    }
    return pg;
}

void PriceGuideCache::updatePriceGuide(const PriceGuideRef &pg, bool /*highPriority*/)
{
    // a stale price guide has no item anymore, so there is nothing left to read
    if (!pg || !pg->item())
        return;

    fill(pg.get());
    emit priceGuideUpdated(pg);
}

void PriceGuideCache::fill(PriceGuide *pg) const
{
    const Database *db = d->m_core->database();
    const Database::PriceGuideEntry *entry = (pg->item() && pg->color())
            ? db->priceGuideEntry(pg->item()->index(), pg->color()->index()) : nullptr;

    PriceGuide::Data data;
    if (entry) {
        static constexpr Price prices[3] = { Price::Lowest, Price::Average, Price::Highest };

        for (int c = 0; c < int(Condition::Count); ++c) {
            const int cur = int(Time::Current);
            data.quantities[cur][c] = int(std::min(entry->quantities[c], quint32(INT_MAX)));
            data.lots[cur][c] = int(std::min(entry->lots[c], quint32(INT_MAX)));

            for (int t = 0; t < int(Time::Count); ++t) {
                for (int p = 0; p < 3; ++p)
                    data.gbpPrices[t][c][int(prices[p])] = entry->milliGbp[t][c][p] / 1000.;
                // Brick Owl has no quantity-weighted average
                data.gbpPrices[t][c][int(Price::WAverage)] = 0;
            }
        }
    }
    pg->m_data = data;
    pg->setLastUpdated(entry ? db->lastUpdated() : QDateTime { });
    pg->setIsValid(entry);
    pg->setUpdateStatus(UpdateStatus::Ok);
}

QString PriceGuideCache::retrieverName() const
{
    return u"Brick Owl"_qs;
}

QString PriceGuideCache::retrieverId() const
{
    return u"O"_qs;
}

QVector<VatType> PriceGuideCache::supportedVatTypes() const
{
    // Brick Owl's prices come without any VAT information
    return { VatType::Excluded };
}

bool PriceGuideCache::setCurrentVatType(VatType vatType)
{
    bool changed = supportedVatTypes().contains(vatType);
    if (changed) {
        d->m_vatType[retrieverId()] = vatType;
        emit currentVatTypeChanged(vatType);
    }
    return changed;
}

VatType PriceGuideCache::currentVatType() const
{
    return d->m_vatType.value(retrieverId(), VatType::Excluded);
}

QIcon PriceGuideCache::iconForVatType(VatType vatType)
{
    switch (vatType) {
    case VatType::Excluded: return QIcon::fromTheme(u"vat-excluded"_qs);
    case VatType::EU      : return QIcon::fromTheme(u"vat-included-eu"_qs);
    case VatType::UK      : return QIcon::fromTheme(u"vat-included-uk"_qs);
    case VatType::Norway  : return QIcon::fromTheme(u"vat-included-no"_qs);
    case VatType::Included:
    default               : return QIcon::fromTheme(u"vat-included"_qs);
    }
}

QString PriceGuideCache::descriptionForVatType(VatType vatType)
{
    QString inc = tr("VAT is included");
    QString exc = tr("VAT is excluded");

    switch (vatType) {
    case VatType::Excluded: return exc;
    case VatType::EU      : return inc + u" (" + tr("for the EU") + u")";
    case VatType::UK      : return inc + u" (" + tr("for the UK") + u")";
    case VatType::Norway  : return inc + u" (" + tr("for Norway") + u")";
    case VatType::Included:
    default               : return inc;
    }
}


} // namespace BrickLink
