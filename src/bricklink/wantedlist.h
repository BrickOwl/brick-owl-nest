// Copyright (C) 2004-2026 Robert Griebl
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QtCore/QPointer>
#include <QtCore/QUrl>
#include <QCoro/QCoroTask>

#include <QtCore/QObject>
#include <QtCore/QMetaType>
#include <QtCore/QDateTime>
#include <QtCore/QAbstractTableModel>
#include <QtQml/qqmlregistration.h>

#include "lot.h"
#include "global.h"

QT_FORWARD_DECLARE_CLASS(QSaveFile)

class TransferJob;

class QJsonObject;

namespace BrickLink {

class WantedListPrivate;


class WantedList : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("")
    Q_PROPERTY(int id READ id NOTIFY idChanged FINAL)
    Q_PROPERTY(QString name READ name NOTIFY nameChanged FINAL)
    Q_PROPERTY(QString description READ description NOTIFY descriptionChanged FINAL)
    Q_PROPERTY(int itemCount READ itemCount NOTIFY itemCountChanged FINAL)
    Q_PROPERTY(int itemLeftCount READ itemLeftCount NOTIFY itemLeftCountChanged FINAL)
    Q_PROPERTY(int lotCount READ lotCount NOTIFY lotCountChanged FINAL)
    Q_PROPERTY(double filled READ filled NOTIFY filledChanged FINAL)
    Q_PROPERTY(LotList lots READ lots NOTIFY lotsChanged FINAL)

public:
    WantedList();
    ~WantedList() override;
    Q_DISABLE_COPY_MOVE(WantedList)

    int id() const;
    QString name() const;
    QString description() const;
    int itemCount() const;
    int itemLeftCount() const;
    int lotCount() const;
    double filled() const;
    const LotList &lots() const;

    void setId(int id);
    void setName(const QString &name);
    void setDescription(const QString &description);
    void setItemCount(int i);
    void setItemLeftCount(int i);
    void setLotCount(int i);
    void setFilled(double f);
    void setLots(LotList &&lots);
    QUrl url() const;           // the wishlist's page on Brick Owl
    void setUrl(const QUrl &url);

signals:
    void idChanged(int id);
    void nameChanged(const QString &name);
    void descriptionChanged(const QString &description);
    void itemCountChanged(int i);
    void itemLeftCountChanged(int i);
    void lotCountChanged(int i);
    void filledChanged(double f);
    void lotsChanged(const BrickLink::LotList &lots);

private:
    std::unique_ptr<WantedListPrivate> d;
};


class WantedLists : public QAbstractTableModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("")
    Q_PROPERTY(BrickLink::UpdateStatus updateStatus READ updateStatus NOTIFY updateStatusChanged FINAL)
    Q_PROPERTY(QDateTime lastUpdated READ lastUpdated NOTIFY lastUpdatedChanged FINAL)
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged FINAL)

public:
    enum Column {
        Name = 0,
        Description,
        ItemCount,
        ItemLeftCount,
        LotCount,
        Filled,
        Total,

        ColumnCount,
    };

    enum Role {
        WantedListPointerRole = Qt::UserRole + 1,
        WantedListSortRole,
    };

    QDateTime lastUpdated() const { return m_lastUpdated; }
    BrickLink::UpdateStatus updateStatus() const  { return m_updateStatus; }

    Q_INVOKABLE void startUpdate();
    Q_INVOKABLE void cancelUpdate();

    Q_INVOKABLE void startFetchLots(BrickLink::WantedList *wantedList);

    Q_INVOKABLE BrickLink::WantedList *wantedList(int index) const;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;

    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orient, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

signals:
    void updateStarted();
    void updateProgress(int received, int total);
    void updateFinished(bool success, const QString &message);
    void fetchLotsFinished(BrickLink::WantedList *wantedList, bool success, const QString &message);
    void updateStatusChanged(BrickLink::UpdateStatus updateStatus);
    void lastUpdatedChanged(const QDateTime &lastUpdated);
    void countChanged(int count);

private:
    WantedLists(Core *core);
    static Lot *lotFromJson(const QJsonObject &json);
    void setWantedLists(const QVector<WantedList *> &wantedLists);
    QCoro::Task<> downloadLists();
    QCoro::Task<> fetchLots(QPointer<WantedList> wantedList);
    void emitDataChanged(int row, int col);
    void setLastUpdated(const QDateTime &lastUpdated);
    void setUpdateStatus(UpdateStatus updateStatus);

    Core *m_core;
    UpdateStatus m_updateStatus = UpdateStatus::UpdateFailed;
    uint m_updateSerial = 0;
    QDateTime m_lastUpdated;
    QVector<WantedList *> m_wantedLists;
    mutable QHash<QString, QIcon> m_flags;

    friend class Core;
};



// Adds lots to a Brick Owl wishlist, creating the wishlist first if needed: one lot per item and
// color, with the lot's quantity as the minimum quantity, its price as the maximum price, its
// condition as the minimum condition and its remarks as the note.
class WishlistUpload : public QObject
{
    Q_OBJECT

public:
    // wishlistId 0 means: create a new wishlist with this name
    WishlistUpload(int wishlistId, const QString &name, const LotList &lots, QObject *parent = nullptr);

    int addedCount() const         { return m_added; }
    QStringList errors() const     { return m_errors; }

    void start();
    void cancel();

signals:
    void progress(int done, int total);
    void finished(bool success, const QString &message);

private:
    QCoro::Task<> run();

    int m_wishlistId;
    QString m_name;
    LotList m_lots;
    int m_added = 0;
    QStringList m_errors;
    bool m_cancelled = false;
};

} // namespace BrickLink

Q_DECLARE_METATYPE(BrickLink::WantedList *)
Q_DECLARE_METATYPE(const BrickLink::WantedList *)
