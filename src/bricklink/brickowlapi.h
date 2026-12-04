// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <deque>

#include <QtCore/QElapsedTimer>
#include <QtCore/QObject>
#include <QtCore/QJsonDocument>
#include <QtCore/QString>
#include <QtCore/QUrlQuery>
#include <QCoro/QCoroTask>

class QNetworkAccessManager;

namespace BrickLink {

// A minimal client for the Brick Owl API (https://www.brickowl.com/api_docs), using the
// user's own API key. Every call throws an Exception if it fails.
//
// All requests share one rate limiter, so that the app as a whole stays below the API's
// limit of 600 requests per minute, however many requests run in parallel. A request
// that is refused with HTTP 429 anyway is retried a few times, after a growing pause.
class BrickOwlApi : public QObject
{
    Q_OBJECT

public:
    static BrickOwlApi *inst();
    ~BrickOwlApi() override;

    QString apiKey() const;
    void setApiKey(const QString &apiKey);
    bool hasApiKey() const;

    // GET https://api.brickowl.com/v1/<endpoint>, with the user's key (or the given one)
    QCoro::Task<QJsonDocument> get(QString endpoint, QUrlQuery query = { }, QString apiKey = { });
    // POST https://api.brickowl.com/v1/<endpoint>, with the arguments form-encoded
    QCoro::Task<QJsonDocument> post(QString endpoint, QUrlQuery arguments, QString apiKey = { });

    struct UserDetails {
        QString username;
        QString uid;
        bool hasStore = false;
        QString storeName;
        QString storeCurrencyCode; // the store's base currency, e.g. "GBP"
        QString storeUrl;          // e.g. "https://name.brickowl.com"
    };
    // validates an API key: throws if it is not valid
    QCoro::Task<UserDetails> userDetails(QString apiKey = { });

signals:
    void apiKeyChanged(const QString &apiKey);

private:
    BrickOwlApi();
    QCoro::Task<QJsonDocument> request(bool isPost, QString endpoint, QUrlQuery query, QString apiKey);
    // returns once one more request fits into the last minute's budget
    QCoro::Task<> waitForRateLimit();
    static BrickOwlApi *s_inst;

    QString m_apiKey;
    QNetworkAccessManager *m_nam;

    // The API allows 600 requests per minute for most endpoints. This keeps a margin, for
    // the user's other tools on the same account.
    static constexpr int RequestsPerMinute = 500;
    QElapsedTimer m_clock;
    std::deque<qint64> m_requestTimes; // m_clock times of the requests in the last minute
};

} // namespace BrickLink
