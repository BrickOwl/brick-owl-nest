// Copyright (C) 2004-2026 Robert Griebl
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QtCore/QObject>
#include <QtCore/QDateTime>
#include <QtCore/QJsonDocument>
#include <QtCore/QSet>
#include <QtCore/QStringList>
#include <QtCore/QUrlQuery>
#include <functional>
#include <optional>
#include <vector>
#include <QtQml/qqmlregistration.h>
#include <QCoro/QCoroTask>

#include "global.h"
#include "lot.h"

class QJsonObject;


namespace BrickLink {

class Store : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("")
    Q_PROPERTY(bool valid READ isValid NOTIFY isValidChanged FINAL)
    Q_PROPERTY(BrickLink::UpdateStatus updateStatus READ updateStatus NOTIFY updateStatusChanged FINAL)
    Q_PROPERTY(QDateTime lastUpdated READ lastUpdated NOTIFY lastUpdatedChanged FINAL)
    Q_PROPERTY(QString currencyCode READ currencyCode NOTIFY currencyCodeChanged FINAL)
    Q_PROPERTY(int lotCount READ lotCount NOTIFY lotCountChanged FINAL)

public:
    ~Store() override;
    Q_DISABLE_COPY_MOVE(Store)

    bool isValid() const          { return m_valid; }
    QDateTime lastUpdated() const { return m_lastUpdated; }
    BrickLink::UpdateStatus updateStatus() const  { return m_updateStatus; }
    int lotCount() const          { return int(m_lots.count()); }
    const LotList &lots() const   { return m_lots; }
    QString currencyCode() const  { return m_currencyCode; }

    Q_INVOKABLE bool startUpdate();
    Q_INVOKABLE void cancelUpdate();

    QString storeName() const     { return m_storeName; }

    // Converts a lot of Brick Owl's inventory/list into a Lot: unknown items become incomplete lots
    static Lot *lotFromJson(const QJsonObject &json);

signals:
    void updateStarted();
    void updateProgress(int received, int total);
    void updateFinished(bool success, const QString &message);
    void isValidChanged(bool valid);
    void updateStatusChanged(BrickLink::UpdateStatus updateStatus);
    void lastUpdatedChanged(const QDateTime &lastUpdated);
    void currencyCodeChanged(const QString &currencyCode);
    void lotCountChanged(int lotCount);

private:
    Store(Core *core);
    void setUpdateStatus(UpdateStatus updateStatus);
    void setLastUpdated(const QDateTime &lastUpdated);
    QCoro::Task<> download();

    Core *m_core;
    bool m_valid = false;
    UpdateStatus m_updateStatus = UpdateStatus::UpdateFailed;
    uint m_updateSerial = 0; // to ignore a download that was cancelled
    LotList m_lots;
    QDateTime m_lastUpdated;
    QString m_currencyCode;
    QString m_storeName;

    friend class Core;
};


// Uploads the changes of a document to the Brick Owl store: lots without a lot id are
// created, all others are updated with the fields that differ from their difference-mode
// base values. Nothing is ever deleted: a quantity of 0 marks a lot as sold out on Brick Owl.
class StoreUpdate : public QObject
{
    Q_OBJECT

public:
    struct Change {
        enum Kind { Create, Update };
        Kind kind;
        Lot *lot;              // the document's lot
        QUrlQuery arguments;   // for inventory/create or inventory/update
        QUrlQuery extraArguments; // for a newly created lot: everything inventory/create can't set
        QStringList fields;    // the names of the changed fields, for the summary

        // Brick Owl carries out only one request per key: sending a change again with the same key
        // is safe, but only if the arguments are the same as well
        QByteArray idempotencyKey;

        // the results
        bool done = false;     // completely
        uint newLotId = 0;
        QString error;
        // The connection failed, and we don't know if the store was changed or not. Only set if
        // it would be wrong to simply upload the change again with another key.
        bool unknown = false;
        // what the store has now: only set if something was changed there
        std::optional<Lot> uploaded;
    };

    // Returns the changes for the given lots. Lots that cannot be uploaded are listed in problems.
    static std::vector<Change> changes(const LotList &lots,
                                       const std::function<const Lot *(const Lot *)> &differenceBaseLot,
                                       QStringList *problems);

    // knownLotIds are the lot ids that already belong to a lot in the document
    StoreUpdate(std::vector<Change> &&changes, const QString &currencyCode,
                const QSet<uint> &knownLotIds = { }, QObject *parent = nullptr);

    const std::vector<Change> &results() const { return m_changes; }

    void start();
    // Nothing new is sent after this, but the requests that are already running still finish: do
    // not delete this object or use the results before the finished signal
    void cancel();

signals:
    void progress(int done, int total);
    void finished(bool success, const QString &message);

private:
    QCoro::Task<> run();
    QCoro::Task<> worker();
    QCoro::Task<> apply(Change &change);
    QCoro::Task<> applyExtra(Change &change);
    QCoro::Task<> findCreatedLots();
    QCoro::Task<QJsonDocument> post(QString endpoint, QUrlQuery arguments, QByteArray idempotencyKey);

    std::vector<Change> m_changes;
    QString m_currencyCode;
    QSet<uint> m_knownLotIds;
    std::vector<size_t> m_createdWithoutId; // indexes into m_changes
    size_t m_next = 0;
    int m_done = 0;
    bool m_cancelled = false;

    static constexpr int MaxParallelRequests = 4;
};

} // namespace BrickLink
