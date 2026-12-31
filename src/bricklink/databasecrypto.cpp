// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#include "monocypher/monocypher.h"
#include "bricklink/databasecrypto.h"
#include "utility/exception.h"


namespace BrickLink::DatabaseCrypto {

static const uint8_t *u8(const QByteArray &ba)
{
    return reinterpret_cast<const uint8_t *>(ba.constData());
}

bool isEncrypted(const QByteArray &data)
{
    return data.startsWith(QByteArrayView(Magic, sizeof(Magic)));
}

QByteArray decrypt(const QByteArray &data, const QByteArray &key)
{
    if (key.size() != KeySize)
        throw Exception("invalid database key");
    if ((data.size() < Overhead) || !isEncrypted(data))
        throw Exception("not a catalog database file");
    if (quint8(data.at(sizeof(Magic))) != FormatVersion)
        throw Exception("unsupported catalog database format %1").arg(int(quint8(data.at(sizeof(Magic)))));

    const auto *base = u8(data);
    QByteArray plainText(data.size() - Overhead, Qt::Uninitialized);
    const int failed = crypto_aead_unlock(reinterpret_cast<uint8_t *>(plainText.data()),
                                          base + HeaderSize + NonceSize, u8(key), base + HeaderSize,
                                          base, size_t(HeaderSize),
                                          base + Overhead, size_t(plainText.size()));
    if (failed)
        throw Exception("the catalog database could not be read: the key does not match, or the file is damaged");
    return plainText;
}

} // namespace BrickLink::DatabaseCrypto
