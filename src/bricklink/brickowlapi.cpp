// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#include <algorithm>
#include <iterator>

#include <QtCore/QDebug>
#include <QtCore/QJsonObject>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
#include <QCoro/QCoroNetworkReply>
#include <QCoro/QCoroTimer>

#include "bricklink/brickowlapi.h"
#include "utility/exception.h"
#include "utility/transfer.h"

using namespace std::chrono_literals;


namespace BrickLink {

BrickOwlApi *BrickOwlApi::s_inst = nullptr;

BrickOwlApi *BrickOwlApi::inst()
{
    if (!s_inst)
        s_inst = new BrickOwlApi();
    return s_inst;
}

BrickOwlApi::BrickOwlApi()
    : m_nam(new QNetworkAccessManager(this))
{
    m_clock.start();
}

QCoro::Task<> BrickOwlApi::waitForRateLimit()
{
    // A sliding window: never more than RequestsPerMinute requests in any 60 seconds, which
    // also keeps every fixed minute the server may count by below the limit. All callers
    // run on the same thread, so checking and recording a slot cannot race.
    static constexpr qint64 windowMs = 60 * 1000;
    for (;;) {
        const qint64 now = m_clock.elapsed();
        while (!m_requestTimes.empty() && ((now - m_requestTimes.front()) >= windowMs))
            m_requestTimes.pop_front();
        if (m_requestTimes.size() < size_t(RequestsPerMinute)) {
            m_requestTimes.push_back(now);
            co_return;
        }
        // wait until the oldest request leaves the window, then check again: another
        // waiting request may have taken that slot in the meantime
        const qint64 waitMs = m_requestTimes.front() + windowMs - now + 10;
        co_await QCoro::sleepFor(std::chrono::milliseconds(waitMs));
    }
}

BrickOwlApi::~BrickOwlApi()
{
    s_inst = nullptr;
}

QString BrickOwlApi::apiKey() const
{
    return m_apiKey;
}

void BrickOwlApi::setApiKey(const QString &apiKey)
{
    if (apiKey != m_apiKey) {
        m_apiKey = apiKey;
        emit apiKeyChanged(apiKey);
    }
}

bool BrickOwlApi::hasApiKey() const
{
    return !m_apiKey.isEmpty();
}

QCoro::Task<QJsonDocument> BrickOwlApi::get(QString endpoint, QUrlQuery query, QString apiKey)
{
    co_return co_await request(false, std::move(endpoint), std::move(query), std::move(apiKey));
}

QCoro::Task<QJsonDocument> BrickOwlApi::post(QString endpoint, QUrlQuery arguments, QString apiKey,
                                             QByteArray idempotencyKey)
{
    co_return co_await request(true, std::move(endpoint), std::move(arguments), std::move(apiKey),
                               std::move(idempotencyKey));
}

QCoro::Task<QJsonDocument> BrickOwlApi::request(bool isPost, QString endpoint, QUrlQuery query,
                                                QString apiKey, QByteArray idempotencyKey)
{
    if (apiKey.isEmpty())
        apiKey = m_apiKey;
    if (apiKey.isEmpty())
        throw Exception(tr("No Brick Owl API key: please add yours in the Settings dialog."));

    QUrl url(u"https://api.brickowl.com/v1/"_qs + endpoint);
    if (!isPost)
        url.setQuery(query);

    QNetworkRequest req(url);
    // the Brick Owl API terms require a User-Agent that is unique to the tool
    req.setHeader(QNetworkRequest::UserAgentHeader, Transfer::defaultUserAgent());
    req.setRawHeader("Authorization", "Bearer " + apiKey.toUtf8());
    if (!idempotencyKey.isEmpty())
        req.setRawHeader("Idempotency-Key", idempotencyKey);
    req.setTransferTimeout(int(std::chrono::milliseconds(60s).count()));

    // On HTTP 429 the request was refused, not carried out, so it is safe to send it again,
    // even a POST. The API does not say how long to wait (no Retry-After), so the pauses grow
    // until they cover a whole minute. If it is refused even then, the request has probably
    // used up its daily quota, and waiting longer would not help.
    static constexpr std::chrono::seconds retryDelays[] = { 15s, 30s, 60s };

    for (size_t attempt = 0; ; ++attempt) {
        co_await waitForRateLimit();

        QNetworkReply *rawReply = nullptr;
        if (isPost) {
            req.setHeader(QNetworkRequest::ContentTypeHeader, u"application/x-www-form-urlencoded"_qs);
            // '+' would be decoded as a space: encode it, like all other special characters
            const QByteArray body = query.query(QUrl::FullyEncoded).toUtf8().replace('+', "%2B");
            rawReply = co_await m_nam->post(req, body);
        } else {
            rawReply = co_await m_nam->get(req);
        }
        std::unique_ptr<QNetworkReply> reply(rawReply);
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

        if (status == 429) {
            // Some endpoints (like nest/nest_database_info) send Retry-After when their daily
            // quota is used up: then it is the time until the quota resets. Retrying earlier would
            // only use up more of the next day's quota, so only short waits are retried.
            bool hasRetryAfter = false;
            const int retryAfter = reply->rawHeader("Retry-After").trimmed().toInt(&hasRetryAfter);
            if (hasRetryAfter && (retryAfter > 60)) {
                const int hours = (retryAfter + 3599) / 3600;
                throw BrickOwlApiException(tr("Brick Owl's daily limit for the API request %1 is used up. "
                                              "Please try again in %n hour(s).", nullptr, hours).arg(endpoint),
                                           status, false, { });
            }
            if (hasRetryAfter && (attempt < std::size(retryDelays))) {
                qInfo().noquote() << "Brick Owl API rate limit reached for" << endpoint
                                  << "- trying again in" << std::max(retryAfter, 1) << "seconds";
                co_await QCoro::sleepFor(std::chrono::seconds(std::max(retryAfter, 1)));
                continue;
            }
            if (!hasRetryAfter && (attempt < std::size(retryDelays))) {
                qInfo().noquote() << "Brick Owl API rate limit reached for" << endpoint
                                  << "- trying again in" << retryDelays[attempt].count() << "seconds";
                co_await QCoro::sleepFor(retryDelays[attempt]);
                continue;
            }
            throw BrickOwlApiException(tr("Brick Owl refused the API request %1 because of its rate limit, "
                                          "even after waiting. If this keeps happening, today's quota for "
                                          "this request may be used up: it is reset once a day.").arg(endpoint),
                                       status, false, { });
        }

        const QByteArray data = reply->readAll();

        QJsonParseError err;
        const auto json = QJsonDocument::fromJson(data, &err);

        if ((reply->error() != QNetworkReply::NoError) || (status != 200)) {
            // the API reports errors as {"error":"..."} or {"error":{"status":"..."}}
            QString msg;
            const auto errorValue = json.object().value(u"error");
            if (errorValue.isString())
                msg = errorValue.toString();
            else if (errorValue.isObject())
                msg = errorValue.toObject().value(u"status").toString();
            // a short plain text answer is shown as it is, but not an HTML error page
            if (msg.isEmpty() && (err.error != QJsonParseError::NoError)) {
                const QString text = QString::fromUtf8(data).trimmed();
                const QString contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString();
                if (!text.isEmpty() && (text.size() <= 300) && !text.startsWith(u'<')
                        && (contentType.isEmpty() || contentType.startsWith(u"text/plain"))) {
                    msg = text;
                }
            }
            if (msg.isEmpty())
                msg = reply->errorString();

            // refused requests (4xx) or failed connections never changed anything
            const bool maybeDone = ((status < 400) || (status >= 500))
                    && (reply->error() != QNetworkReply::ConnectionRefusedError)
                    && (reply->error() != QNetworkReply::HostNotFoundError)
                    && (reply->error() != QNetworkReply::SslHandshakeFailedError);
            throw BrickOwlApiException(tr("Brick Owl API request %1 failed: %2").arg(endpoint, msg),
                                       status, maybeDone, json);
        }
        if (err.error != QJsonParseError::NoError)
            throw BrickOwlApiException(tr("Brick Owl API request %1 returned invalid data: %2").arg(endpoint, err.errorString()),
                                       status, true, { });

        co_return json;
    }
}

QCoro::Task<BrickOwlApi::UserDetails> BrickOwlApi::userDetails(QString apiKey)
{
    const QString endpoint = u"user/details"_qs;
    const QUrlQuery noQuery;
    const QJsonDocument json = co_await get(endpoint, noQuery, apiKey);
    const QJsonObject o = json.object();

    UserDetails ud;
    ud.username = o.value(u"username").toString();
    ud.uid = o.value(u"uid").toVariant().toString();
    ud.hasStore = o.value(u"has_store").toBool();
    const QJsonObject store = o.value(u"store_details").toObject();
    ud.storeName = store.value(u"name").toString();
    ud.storeCurrencyCode = store.value(u"base_currency").toString();
    ud.storeUrl = store.value(u"url").toString();
    co_return ud;
}

} // namespace BrickLink

#include "moc_brickowlapi.cpp"
