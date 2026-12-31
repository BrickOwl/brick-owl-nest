// Copyright (C) 2004-2026 Robert Griebl
// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only


#include <QtCore/QFile>
#include <QtCore/QThread>
#include <QtNetwork/QNetworkInformation>

#include "bricklink/picture.h"
#include "bricklink/picture_p.h"
#include "bricklink/item.h"
#include "bricklink/core.h"
#include "bricklink/database.h"
#include "utility/appstatistics.h"
#include "utility/transfer.h"

using namespace std::chrono_literals;


namespace BrickLink {

Picture::Picture(Private, const Item *item, const Color *color)
    : m_item(item)
    , m_color(color)
    , m_generation(Database::generation())
{ }

bool Picture::isStale() const
{
    return (m_generation != Database::generation());
}

const Item *Picture::item() const
{
    return isStale() ? nullptr : m_item;
}

const Color *Picture::color() const
{
    return isStale() ? nullptr : m_color;
}

Picture::~Picture()
{
    // No cancelUpdate() here: while a transfer job is running, its user data owns a reference to
    // this picture, so we could not be destroyed at all.
    Q_ASSERT(!m_transferJob);
}

// A picture can be handed out to a worker thread, which may end up dropping the last reference to
// it. Destroying a QObject outside of its own thread is not allowed, so hop over if needed.
static void deletePicture(Picture *pic)
{
    if (pic->thread() == QThread::currentThread())
        delete pic;
    else
        pic->deleteLater();
}

const QImage Picture::image() const
{
    return m_image;
}

int Picture::cost() const
{
    if (m_image.isNull())
        return 1;
    else
        return int(m_image.sizeInBytes() / 1024);
}

void Picture::setIsValid(bool valid)
{
    if (valid != m_valid) {
        m_valid = valid;
        emit isValidChanged(valid);
    }
}

void Picture::setUpdateStatus(UpdateStatus status)
{
    if (status != m_updateStatus) {
        m_updateStatus = status;
        emit updateStatusChanged(status);
    }
}

void Picture::setLastUpdated(const QDateTime &dt)
{
    if (dt != m_lastUpdated) {
        m_lastUpdated = dt;
        emit lastUpdatedChanged(dt);
    }
}

void Picture::setImage(const QImage &newImage)
{
    if (newImage != m_image) {
        m_image = newImage;
        emit imageChanged(m_image);
    }
}

///////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////


PictureCache::PictureCache(Core *core, quint64 physicalMem)
    : QObject(core)
    , d(new PictureCachePrivate)
{
    d->q = this;
    d->m_core = core;

    d->m_cacheStatId = AppStatistics::inst()->addSource(u"Pictures in memory cache"_qs);

    // The max. pic cache size is at least 500MB. On 64bit systems, this gets expanded to a quarter
    // of the physical memory, but it is capped at 4GB
    quint64 picCacheMem = 500'000'000ULL; // more than that and Win32 runs out of memory

    if (physicalMem && (Q_PROCESSOR_WORDSIZE >= 8))
        picCacheMem = std::clamp(physicalMem / 4, picCacheMem, picCacheMem * 8);
    d->m_cache.setMaxCost(int(picCacheMem / 1024)); // each pic has the cost of memory used in KB

    qInfo().noquote() << "Picture cache:"
                      << QByteArray::number(double(picCacheMem) / 1'000'000'000ULL, 'f', 1) << "GB";

    // pictures are not stored on disk anymore: remove the picture database of older versions
    for (const auto *suffix : { "", "-wal", "-shm" })
        QFile::remove(core->dataPath() + u"picture_cache.sqlite" + QLatin1StringView(suffix));

    connect(core, &Core::transferFinished,
            this, [this](TransferJob *job) {
        if (job) {
            if (auto pic = job->userData("picture").value<PictureRef>())
                d->transferJobFinished(job, pic);
        }
    });
}

PictureCache::~PictureCache()
{
    delete d;
}

void PictureCache::setUpdateInterval(int interval)
{
    // pictures are never stored on disk, so they are always up to date
    Q_UNUSED(interval)
}

void PictureCache::clearCache()
{
    // Pictures that are still in use by a widget simply outlive the cache entry
    d->m_cache.clear();

    AppStatistics::inst()->update(d->m_cacheStatId, d->m_cache.size());
}

QPair<int, int> PictureCache::cacheStats() const
{
    return qMakePair(d->m_cache.totalCost(), d->m_cache.maxCost());
}

PictureRef PictureCache::cachedPicture(const Item *item, const Color *color)
{
    if (!item)
        return { };

    if (!color)
        color = item->defaultColor();
    if (!color)
        color = d->m_core->color(0);

    PictureRef pic = d->m_cache[PictureCachePrivate::cacheKey(item, color)];
    return (pic && !pic->isStale()) ? pic : PictureRef { };
}

PictureRef PictureCache::picture(const Item *item, const Color *color, bool highPriority)
{
    if (!item)
        return { };

    if (!color)
        color = item->defaultColor();
    if (!color)
        color = d->m_core->color(0);

    auto key = PictureCachePrivate::cacheKey(item, color);
    PictureRef pic = d->m_cache[key];

    // A picture that survived a database update is inert (see Picture::isStale()) and would keep its
    // key occupied forever, as insert() never replaces an existing entry.
    if (pic && pic->isStale()) {
        d->m_cache.remove(key);
        pic.reset();
    }

    if (!pic) {
        PictureRef newPic { new Picture(Picture::Private { }, item, color), &deletePicture };
        pic = d->m_cache.insert(key, std::move(newPic), 1 /* start with roughly 1KB cost */);
        AppStatistics::inst()->update(d->m_cacheStatId, d->m_cache.size());
        updatePicture(pic, highPriority);
    } else if ((pic->updateStatus() == UpdateStatus::UpdateFailed)
               && (pic->lastUpdated().secsTo(QDateTime::currentDateTime()) > 60)) {
        // the download failed (e.g. no network): retry, but don't do that on every repaint
        updatePicture(pic, highPriority);
    } else if (highPriority && (pic->updateStatus() == UpdateStatus::Updating) && pic->m_transferJob) {
        pic->m_transferJob->reprioritize(true);
    }
    return pic;
}

void PictureCache::updatePicture(const PictureRef &pic, bool highPriority)
{
    // a stale picture has no item anymore, so there is nothing left to download
    if (!pic || !pic->item() || (pic->m_updateStatus == UpdateStatus::Updating))
        return;

    const QStringList urls = PictureCachePrivate::imageUrls(pic.get());
    if (urls.isEmpty()) {
        // Brick Owl has no picture for this item in this color
        pic->setImage({ });
        pic->setIsValid(false);
        pic->setUpdateStatus(UpdateStatus::Ok);
        emit pictureUpdated(pic);
        return;
    }

    pic->setLastUpdated(QDateTime::currentDateTime());

    if (QNetworkInformation::instance()
        && QNetworkInformation::instance()->supports(QNetworkInformation::Feature::Reachability)
        && (QNetworkInformation::instance()->reachability() != QNetworkInformation::Reachability::Online)) {
        pic->setUpdateStatus(UpdateStatus::UpdateFailed);
        emit pictureUpdated(pic);
        return;
    }

    pic->setUpdateStatus(UpdateStatus::Updating);
    pic->m_fallbackUrl = urls.value(1);
    d->download(pic, urls.constFirst(), highPriority);
}

void PictureCache::cancelPictureUpdate(const PictureRef &pic)
{
    if (pic && pic->m_transferJob)
        pic->m_transferJob->abort();
}

void PictureCache::cancelAllPictureUpdates()
{
    const auto keys = d->m_cache.keys();
    for (const auto &key : keys)
        cancelPictureUpdate(d->m_cache.object(key));
}




quint32 PictureCachePrivate::cacheKey(const Item *item, const Color *color)
{
    // 11 bit color-index | 21 bit item-index
    return (quint32(color ? (color->index() + 1) : 0) << 21)
            | (quint32(item ? (item->index() + 1) : 0));
}

QStringList PictureCachePrivate::imageUrls(const Picture *pic)
{
    const Item *item = pic->item();
    const Color *color = pic->color();
    if (!item)
        return { };

    const auto *img = core()->database()->itemImage(item->index(), color ? color->index() : 0);
    if (!img)
        return { };

    const QString medium = img->mediumUrl();
    if (img->mediumExtension == Database::ItemImage::FullUrl)
        return { medium };

    // Brick Owl also has a "large" (about 300px) version, under the medium image's file name.
    // Use it if it exists, as the medium one (about 135px) looks blurry in the info panel.
    QString large = medium;
    large.replace(u"/medium/"_qs, u"/large/"_qs);
    return { large, medium };
}

bool PictureCachePrivate::imageFromData(QImage &img, const QByteArray &data)
{
    bool valid = false;
    try {
        // optimize loading when a lot of QImageIO plugins are available
        // (e.g. when building against Qt from a Linux distro)
        if (data.isEmpty()) // there is no image
            valid = true;
        else if (data.startsWith("RIFF") && (data.mid(8, 4) == "WEBP"))
            valid = img.loadFromData(data, "WEBP");
        else if (data.startsWith("\x89\x50\x4E\x47\x0D\x0A\x1A\x0A"))
            valid = img.loadFromData(data, "PNG");
        else if (data.startsWith("GIF8"))
            valid = img.loadFromData(data, "GIF");
        else if (data.startsWith("\xFF\xD8\xFF"))
            valid = img.loadFromData(data, "JPG");
        if (!valid)
            valid = img.loadFromData(data);
    } catch (const std::bad_alloc &) {
        img = { };
        valid = false;
    }
    return valid;
}

void PictureCachePrivate::download(const PictureRef &pic, const QString &url, bool highPriority)
{
    pic->m_transferJob = TransferJob::get(url);
    // the job owns a reference, so the picture cannot go away while it is being downloaded
    pic->m_transferJob->setUserData("picture", QVariant::fromValue(pic));
    m_core->retrieve(pic->m_transferJob, highPriority);
}

void PictureCachePrivate::transferJobFinished(TransferJob *j, const PictureRef &pic)
{
    Q_ASSERT(pic && (j == pic->m_transferJob));
    pic->m_transferJob = nullptr;

    QImage img;
    if (j->isCompleted() && imageFromData(img, j->data()) && !img.isNull()) {
        pic->m_fallbackUrl.clear();
        pic->setImage(img);
        pic->setIsValid(true);
        pic->setUpdateStatus(UpdateStatus::Ok);
        m_cache.setObjectCost(cacheKey(pic->item(), pic->color()), pic->cost());

    } else if ((j->responseCode() == 404) && !pic->m_fallbackUrl.isEmpty() && !pic->isStale()) {
        // no large image: try the medium one
        const QString url = std::exchange(pic->m_fallbackUrl, { });
        download(pic, url, false);
        return; // still updating

    } else if (j->responseCode() == 404) {
        // the image does not exist (anymore): don't retry
        pic->setIsValid(false);
        pic->setUpdateStatus(UpdateStatus::Ok);

    } else {
        pic->m_fallbackUrl.clear();
        pic->setLastUpdated(QDateTime::currentDateTime());
        pic->setUpdateStatus(UpdateStatus::UpdateFailed);
    }

    emit q->pictureUpdated(pic);
    // no release needed: the job's user data owned the reference
}

} // namespace BrickLink
