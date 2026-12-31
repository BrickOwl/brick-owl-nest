// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QtCore/QByteArray>


namespace BrickLink::DatabaseCrypto {

// Reading the catalog database file. Each database build comes with its own key, which the Brick
// Owl API hands out to Brick Owl users (nest/nest_database_info).
//
// File format:
//   8 bytes   magic "BONESTDB"
//   1 byte    format version (1)
//   3 bytes   reserved (0)
//   24 bytes  nonce
//   16 bytes  tag
//   ...       the LZMA (.lzma "alone" format) compressed catalog database

// The catalog builder (the nest-builder repository) writes these files.

constexpr char Magic[8] = { 'B', 'O', 'N', 'E', 'S', 'T', 'D', 'B' };
constexpr quint8 FormatVersion = 1;
constexpr qsizetype HeaderSize = 12;  // magic, version, reserved
constexpr qsizetype NonceSize = 24;
constexpr qsizetype MacSize = 16;
constexpr qsizetype Overhead = HeaderSize + NonceSize + MacSize;
constexpr qsizetype KeySize = 32;

bool isEncrypted(const QByteArray &data);
// throws an Exception if the key is wrong or the file is damaged
QByteArray decrypt(const QByteArray &data, const QByteArray &key);

} // namespace BrickLink::DatabaseCrypto
