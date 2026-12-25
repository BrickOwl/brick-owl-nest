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

#include "utility/exception.h"

class QNetworkAccessManager;

namespace BrickLink {

// A minimal client for the Brick Owl API (https://www.brickowl.com/api_docs), using the
// user's own API key. Every call throws an Exception if it fails.
//
// A POST request can have an idempotency key: Brick Owl carries out only one request per key, and
// answers all the later ones with HTTP 409. So it is safe to send such a request again, if its
// answer got lost.
//
// All requests share one rate limiter, so that the app as a whole stays below the API's
// limit of 600 requests per minute, however many requests run in parallel. A request
// that is refused with HTTP 429 anyway is retried a few times, after a growing pause.
class BrickOwlApiException : public Exception
{
public:
    BrickOwlApiException(const QString &message, int httpStatus, bool maybeDone, const QJsonDocument &answer)
        : Exception(message), m_httpStatus(httpStatus), m_maybeDone(maybeDone), m_answer(answer)
    { }

    int httpStatus() const        { return m_httpStatus; } // 0, if there was no answer
    // true, if Brick Owl could have carried out the request, even though it failed for us
    bool maybeDone() const        { return m_maybeDone; }
    QJsonDocument answer() const  { return m_answer; }

private:
    int m_httpStatus;
    bool m_maybeDone;
    QJsonDocument m_answer;
};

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
    QCoro::Task<QJsonDocument> post(QString endpoint, QUrlQuery arguments, QString apiKey = { },
                                    QByteArray idempotencyKey = { });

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
    QCoro::Task<QJsonDocument> request(bool isPost, QString endpoint, QUrlQuery query, QString apiKey,
                                       QByteArray idempotencyKey = { });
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
