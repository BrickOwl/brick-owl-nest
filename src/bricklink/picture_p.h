// Copyright (C) 2004-2026 Robert Griebl
// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QStringList>

#include "utility/cache.h"
#include "global.h"
#include "picture.h"

class TransferJob;


namespace BrickLink {

class PictureCachePrivate
{
public:
    Cache<quint32, Picture> m_cache;
    Core *m_core;
    PictureCache *q;
    int m_cacheStatId = -1;

    static quint32 cacheKey(const Item *item, const Color *color);
    static bool imageFromData(QImage &img, const QByteArray &data);
    static QStringList imageUrls(const Picture *pic);

    void download(const PictureRef &pic, const QString &url, bool highPriority);
    void transferJobFinished(TransferJob *j, const PictureRef &pic);
};

} // namespace BrickLink
