// Copyright (C) 2004-2026 Robert Griebl
// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#include <memory>
#include <array>

#include <QBuffer>
#include <QSaveFile>
#include <QDirIterator>
#include <QCoreApplication>
#include <QUrlQuery>
#include <QRegularExpression>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QXmlStreamReader>
#include <QQmlEngine>
#include <QtSql/QSqlError>
#include <QtSql/QSqlQueryModel>
#include <QtCore/QLoggingCategory>
#include <QtCore/QJsonValue>

#include "bricklink/core.h"
#include "bricklink/store.h"
#include "bricklink/brickowlapi.h"
#include "bricklink/io.h"
#include "bricklink/order.h"
#include "bricklink/order_p.h"

#include "common/config.h"
#include "common/currency.h"
#include "utility/exception.h"
#include "utility/stopwatch.h"
#include "utility/transfer.h"
#include "utility/utility.h"

Q_DECLARE_LOGGING_CATEGORY(LogCache)
Q_DECLARE_LOGGING_CATEGORY(LogSql)


namespace BrickLink {


/*! \qmltype Order
    \inqmlmodule BrickLink
    \ingroup qml-api
    \brief This type holds the information about a BrickLink order.
*/
/*! \qmlproperty string Order::id
    \readonly
    The order id.
*/
/*! \qmlproperty enumeration Order::type
    \readonly
    The type of order. The possible values are:
    \value BrickLink.OrderType.Received  A received order.
    \value BrickLink.OrderType.Placed    A placed order.
*/
/*! \qmlproperty date Order::date
    \readonly
    The date when the order was placed.
*/
/*! \qmlproperty date Order::lastUpdated
    \readonly
    The date when the order was last updated.
*/
/*! \qmlproperty string Order::otherParty
    \readonly
    The user-name of the other party (either buyer or seller, depending on the type).
*/
/*! \qmlproperty real Order::shipping
    \readonly
*/
/*! \qmlproperty real Order::insurance
    \readonly
*/
/*! \qmlproperty real Order::additionalCharges1
    \readonly
*/
/*! \qmlproperty real Order::additionalCharges2
    \readonly
*/
/*! \qmlproperty real Order::credit
    \readonly
*/
/*! \qmlproperty real Order::creditCoupon
    \readonly
*/
/*! \qmlproperty real Order::orderTotal
    \readonly
*/
/*! \qmlproperty real Order::usSalesTax
    \readonly
*/
/*! \qmlproperty real Order::grandTotal
    \readonly
*/
/*! \qmlproperty real Order::vatChargeSeller
    \readonly
*/
/*! \qmlproperty real Order::vatChargeBrickLink
    \readonly
*/
/*! \qmlproperty string Order::currencyCode
    \readonly
*/
/*! \qmlproperty string Order::paymentCurrencyCode
    \readonly
*/
/*! \qmlproperty int Order::itemCount
    \readonly
    The number of items in this order.
*/
/*! \qmlproperty int Order::lotCount
    \readonly
    The number of lots in this order.
*/
/*! \qmlproperty enumeration Order::status
    \readonly
    The status of the order. Can be one of:
    \value BrickLink.OrderStatus.Unknown
    \value BrickLink.OrderStatus.Pending
    \value BrickLink.OrderStatus.Updated
    \value BrickLink.OrderStatus.Processing
    \value BrickLink.OrderStatus.Ready
    \value BrickLink.OrderStatus.Paid
    \value BrickLink.OrderStatus.Packed
    \value BrickLink.OrderStatus.Shipped
    \value BrickLink.OrderStatus.Received
    \value BrickLink.OrderStatus.Completed
    \value BrickLink.OrderStatus.OCR
    \value BrickLink.OrderStatus.NPB
    \value BrickLink.OrderStatus.NPX
    \value BrickLink.OrderStatus.NRS
    \value BrickLink.OrderStatus.NSS
    \value BrickLink.OrderStatus.Cancelled
*/
/*! \qmlproperty string Order::paymentType
    \readonly
*/
/*! \qmlproperty string Order::trackingNumber
    \readonly
*/
/*! \qmlproperty string Order::address
    \readonly
    The full address of the otherParty.
*/
/*! \qmlproperty string Order::phone
    \readonly
    The phone number of the otherParty.
*/
/*! \qmlproperty string Order::countryCode
    \readonly
    The 2-letter country code of the otherParty.
*/

Order::Order(const QString &id, OrderType type)
    : QObject()
    , d(new OrderPrivate)
{
    d->m_id = id;
    d->m_type = type;
}

Order::~Order()
{ /* needed to use std::unique_ptr on d */ }

LotList Order::loadLots() const
{
    if (auto orders = qobject_cast<Orders *>(parent())) {
        try {
            return orders->loadOrderLots(this);
        } catch (const Exception &e) {
            qWarning() << "Order::loadLots() failed:" << e.errorString();
            return { };
        }
    } else {
        qWarning() << "Order::loadLots() is not possible: wrong parent";
        return { };
    }
}

Order::Order()
    : Order({ }, OrderType::Received)
{ }


QString Order::id() const
{
    return d->m_id;
}

OrderType Order::type() const
{
    return d->m_type;
}

QDate Order::date() const
{
    return d->m_date.date();
}

QDate Order::lastUpdated() const
{
    return d->m_lastUpdate.date();
}

QString Order::otherParty() const
{
    return d->m_otherParty;
}

double Order::shipping() const
{
    return d->m_shipping;
}

double Order::insurance() const
{
    return d->m_insurance;
}

double Order::additionalCharges1() const
{
    return d->m_addCharges1;
}

double Order::additionalCharges2() const
{
    return d->m_addCharges2;
}

double Order::credit() const
{
    return d->m_credit;
}

double Order::creditCoupon() const
{
    return d->m_creditCoupon;
}

double Order::orderTotal() const
{
    return d->m_orderTotal;
}

double Order::usSalesTax() const
{
    return d->m_usSalesTax;
}

double Order::grandTotal() const
{
    return d->m_grandTotal;
}

double Order::vatChargeSeller() const
{
    return d->m_vatChargeSeller;
}

double Order::vatChargeBrickLink() const
{
    return d->m_vatChargeBrickLink;
}

QString Order::currencyCode() const
{
    return d->m_currencyCode;
}

QString Order::paymentCurrencyCode() const
{
    return d->m_paymentCurrencyCode;
}

int Order::lotCount() const
{
    return d->m_lotCount;
}

int Order::itemCount() const
{
    return d->m_itemCount;
}

double Order::cost() const
{
    return d->m_cost;
}

OrderStatus Order::status() const
{
    return d->m_status;
}

QString Order::paymentType() const
{
    return d->m_paymentType;
}

QString Order::remarks() const
{
    return d->m_remarks;
}

QString Order::trackingNumber() const
{
    return d->m_trackingNumber;
}

QString Order::paymentStatus() const
{
    return d->m_paymentStatus;
}

QDate Order::paymentLastUpdated() const
{
    return d->m_paymentLastUpdate.date();
}

QString Order::address() const
{
    return d->m_address;
}

QString Order::phone() const
{
    return d->m_phone;
}

QString Order::countryCode() const
{
    return d->m_countryCode;
}

void Order::setId(const QString &id)
{
    if (d->m_id != id) {
        d->m_id = id;
        emit idChanged(id);
    }
}

void Order::setType(OrderType type)
{
    if (d->m_type != type) {
        d->m_type = type;
        emit typeChanged(type);
    }
}

void Order::setDate(const QDate &dt)
{
    if (d->m_date.date() != dt) {
        d->m_date.setDate(dt);
        emit dateChanged(dt);
    }
}

void Order::setLastUpdated(const QDate &dt)
{
    if (d->m_lastUpdate.date() != dt) {
        d->m_lastUpdate.setDate(dt);
        emit lastUpdatedChanged(dt);
    }
}

void Order::setOtherParty(const QString &str)
{
    if (d->m_otherParty != str) {
        d->m_otherParty = str;
        emit otherPartyChanged(str);
    }
}

void Order::setShipping(double m)
{
    if (!qFuzzyCompare(d->m_shipping, m)) {
        d->m_shipping = m;
        emit shippingChanged(m);
    }
}

void Order::setInsurance(double m)
{
    if (!qFuzzyCompare(d->m_insurance, m)) {
        d->m_insurance = m;
        emit insuranceChanged(m);
    }
}

void Order::setAdditionalCharges1(double m)
{
    if (!qFuzzyCompare(d->m_addCharges1, m)) {
        d->m_addCharges1 = m;
        emit additionalCharges1Changed(m);
    }
}

void Order::setAdditionalCharges2(double m)
{
    if (!qFuzzyCompare(d->m_addCharges2, m)) {
        d->m_addCharges2 = m;
        emit additionalCharges2Changed(m);
    }
}

void Order::setCredit(double m)
{
    if (!qFuzzyCompare(d->m_credit, m)) {
        d->m_credit = m;
        emit creditChanged(m);
    }
}

void Order::setCreditCoupon(double m)
{
    if (!qFuzzyCompare(d->m_creditCoupon, m)) {
        d->m_creditCoupon = m;
        emit creditCouponChanged(m);
    }
}

void Order::setOrderTotal(double m)
{
    if (!qFuzzyCompare(d->m_orderTotal, m)) {
        d->m_orderTotal = m;
        emit orderTotalChanged(m);
    }
}

void Order::setUsSalesTax(double m)
{
    if (!qFuzzyCompare(d->m_usSalesTax, m)) {
        d->m_usSalesTax = m;
        emit usSalesTaxChanged(m);
    }
}

void Order::setGrandTotal(double m)
{
    if (!qFuzzyCompare(d->m_grandTotal, m)) {
        d->m_grandTotal = m;
        emit grandTotalChanged(m);
    }
}

void Order::setVatChargeSeller(double m)
{
    if (!qFuzzyCompare(d->m_vatChargeSeller, m)) {
        d->m_vatChargeSeller = m;
        emit vatChargeSellerChanged(m);
    }
}

void Order::setVatChargeBrickLink(double m)
{
    if (!qFuzzyCompare(d->m_vatChargeBrickLink, m)) {
        d->m_vatChargeBrickLink = m;
        emit vatChargeBrickLinkChanged(m);
    }
}

void Order::setCurrencyCode(const QString &str)
{
    if (d->m_currencyCode != str) {
        d->m_currencyCode = str;
        emit currencyCodeChanged(str);
    }
}

void Order::setPaymentCurrencyCode(const QString &str)
{
    if (d->m_paymentCurrencyCode != str) {
        d->m_paymentCurrencyCode = str;
        emit paymentCurrencyCodeChanged(str);
    }
}

void Order::setItemCount(int i)
{
    if (d->m_itemCount != i) {
        d->m_itemCount = i;
        emit itemCountChanged(i);
    }
}

void Order::setCost(double c)
{
    if (!qFuzzyCompare(d->m_cost, c)) {
        d->m_cost = c;
        emit costChanged(c);
    }
}

void Order::setLotCount(int i)
{
    if (d->m_lotCount != i) {
        d->m_lotCount = i;
        emit lotCountChanged(i);
    }
}

void Order::setStatus(OrderStatus status)
{
    if (d->m_status != status) {
        d->m_status = status;
        emit statusChanged(status);
    }
}

void Order::setPaymentType(const QString &str)
{
    if (d->m_paymentType != str) {
        d->m_paymentType = str;
        emit paymentTypeChanged(str);
    }
}

void Order::setRemarks(const QString &str)
{
    if (d->m_remarks != str) {
        d->m_remarks = str;
        emit remarksChanged(str);
    }
}

void Order::setTrackingNumber(const QString &str)
{
    if (d->m_trackingNumber != str) {
        d->m_trackingNumber = str;
        emit trackingNumberChanged(str);
    }
}

void Order::setPaymentStatus(const QString &str)
{
    if (d->m_paymentStatus != str) {
        d->m_paymentStatus = str;
        emit paymentStatusChanged(str);
    }
}

void Order::setPaymentLastUpdated(const QDate &dt)
{
    if (d->m_paymentLastUpdate.date() != dt) {
        d->m_paymentLastUpdate.setDate(dt);
        emit paymentLastUpdatedChanged(dt);
    }
}

void Order::setAddress(const QString &str)
{
    if (d->m_address != str) {
        d->m_address = str;
        emit addressChanged(str);
    }
}

void Order::setPhone(const QString &str)
{
    if (d->m_phone != str) {
        d->m_phone = str;
        emit phoneChanged(str);
    }
}

void Order::setCountryCode(const QString &str)
{
    if (d->m_countryCode != str) {
        d->m_countryCode = str;
        emit countryCodeChanged(str);
    }
}




static const std::pair<OrderStatus, const char *> orderStatus[] = {
    { OrderStatus::Unknown,    QT_TRANSLATE_NOOP("Orders", "Unknown")    },
    { OrderStatus::Pending,    QT_TRANSLATE_NOOP("Orders", "Pending")    },
    { OrderStatus::Updated,    QT_TRANSLATE_NOOP("Orders", "Updated")    },
    { OrderStatus::Processing, QT_TRANSLATE_NOOP("Orders", "Processing") },
    { OrderStatus::Ready,      QT_TRANSLATE_NOOP("Orders", "Ready")      },
    { OrderStatus::Paid,       QT_TRANSLATE_NOOP("Orders", "Paid")       },
    { OrderStatus::Packed,     QT_TRANSLATE_NOOP("Orders", "Packed")     },
    { OrderStatus::Shipped,    QT_TRANSLATE_NOOP("Orders", "Shipped")    },
    { OrderStatus::Received,   QT_TRANSLATE_NOOP("Orders", "Received")   },
    { OrderStatus::Completed,  QT_TRANSLATE_NOOP("Orders", "Completed")  },
    { OrderStatus::OCR,        QT_TRANSLATE_NOOP("Orders", "OCR")        },
    { OrderStatus::NPB,        QT_TRANSLATE_NOOP("Orders", "NPB")        },
    { OrderStatus::NPX,        QT_TRANSLATE_NOOP("Orders", "NPX")        },
    { OrderStatus::NRS,        QT_TRANSLATE_NOOP("Orders", "NRS")        },
    { OrderStatus::NSS,        QT_TRANSLATE_NOOP("Orders", "NSS")        },
    { OrderStatus::Cancelled,  QT_TRANSLATE_NOOP("Orders", "Cancelled")  },
    { OrderStatus::PaymentSubmitted, QT_TRANSLATE_NOOP("Orders", "Payment Submitted") },
    { OrderStatus::PaymentReceived,  QT_TRANSLATE_NOOP("Orders", "Payment Received")  },
    { OrderStatus::Processed,        QT_TRANSLATE_NOOP("Orders", "Processed")         },
    { OrderStatus::OnHold,           QT_TRANSLATE_NOOP("Orders", "On Hold")           },
};

OrderStatus Order::statusFromString(const QString &s)
{
    const QByteArray bs = s.toLatin1();
    for (const auto &os : orderStatus) {
        if (bs == os.second)
            return os.first;
    }
    return OrderStatus::Unknown;
}

QString Order::statusAsString(bool translated) const
{
    for (const auto &os : orderStatus) {
        if (d->m_status == os.first) {
            return translated ? QCoreApplication::translate("Orders", os.second)
                              : QString::fromLatin1(os.second);
        }
    }
    return { };
}


Orders::Orders(Core *core)
    : QAbstractTableModel(core)
    , d(new OrdersPrivate)
{
    d->m_core = core;

    reloadOrdersFromDatabase();
}

void Orders::reloadOrdersFromDatabase()
{
    // Brick Owl orders only: BrickStore's BrickLink order cache is not used
    QString dbName = d->m_core->dataPath() + u"brickowl_orders.sqlite"_qs;

    beginResetModel();
    qDeleteAll(d->m_orders);
    d->m_orders.clear();
    d->m_lastUpdated = { };
    endResetModel();

    emit countChanged(0);

    if (d->m_db.isOpen())
        d->m_db.close();

    d->m_db = QSqlDatabase::addDatabase(u"QSQLITE"_qs, u"OrderCache"_qs);
    d->m_db.setDatabaseName(dbName);

    // try to start from scratch, if the DB open fails
    if (!d->m_db.open() &&
        !(QFile::exists(dbName) && QFile::remove(dbName) && d->m_db.open())) {
        qCWarning(LogSql) << "Failed to open the orders database:" << d->m_db.lastError().text();
    }

    // MSVC2022 has a size limit on the literal operator"" _qs, so we have to use QStringLiteral

    if (d->m_db.isOpen()) {
        QSqlQuery createStatusQuery(d->m_db);
        if (!createStatusQuery.exec(QStringLiteral(
                "CREATE TABLE IF NOT EXISTS status ("
                "id INTEGER NOT NULL PRIMARY KEY, "  // 0
                "updated INTEGER "                   // msecsSinceEpoch
                ") WITHOUT ROWID;"))) {
            qCWarning(LogSql) << "Failed to create the 'status' table in the orders database:"
                              << createStatusQuery.lastError().text();
            d->m_db.close();
        }

        QSqlQuery createOrdersQuery(d->m_db);
        if (!createOrdersQuery.exec(QStringLiteral(
                "CREATE TABLE IF NOT EXISTS orders ("
                "id TEXT NOT NULL PRIMARY KEY,"
                "type INTEGER NOT NULL,"          // OrderType
                "otherParty TEXT NOT NULL,"
                "date INTEGER NOT NULL,"          // Julian day
                "lastUpdated INTEGER NOT NULL,"   // Julian day
                "shipping REAL,"
                "insurance REAL,"
                "additionalCharges1 REAL,"
                "additionalCharges2 REAL,"
                "credit REAL,"
                "creditCoupon REAL,"
                "orderTotal REAL,"
                "usSalesTax REAL,"
                "vatChargeBrickLink REAL,"
                "currencyCode TEXT,"
                "grandTotal REAL,"
                "paymentCurrencyCode TEXT,"
                "lotCount INTEGER NOT NULL,"
                "itemCount INTEGER NOT NULL,"
                "cost REAL,"
                "status INTEGER NOT NULL,"      // OrderStatus
                "paymentType TEXT,"
                "remarks TEXT,"
                "trackingNumber TEXT,"
                "paymentStatus TEXT,"
                "paymentLastUpdated INTEGER,"   // Julian day
                "vatChargeSeller REAL,"
                "countryCode TEXT,"
                "address TEXT,"
                "phone TEXT,"
                "orderDataFormat INTEGER," // enum OrderDataFormat
                "orderData BLOB NOT NULL"
                ") WITHOUT ROWID;"))) {
            qCWarning(LogSql) << "Failed to create the 'orders' table in the orders database:"
                              << createOrdersQuery.lastError().text();
            d->m_db.close();
        }

        d->m_loadOrdersQuery = QSqlQuery(d->m_db);
        if (!d->m_loadOrdersQuery.prepare(QStringLiteral(
                "SELECT id,type,otherParty,date,lastUpdated,shipping,insurance,additionalCharges1,additionalCharges2,credit,creditCoupon,orderTotal,usSalesTax,vatChargeBrickLink,currencyCode,grandTotal,paymentCurrencyCode,lotCount,itemCount,cost,status,paymentType,remarks,trackingNumber,paymentStatus,paymentLastUpdated,vatChargeSeller,countryCode,address,phone"
                " FROM orders;"))) {
            qCWarning(LogSql) << "Failed to prepare load orders query for the orders database:" << d->m_loadOrdersQuery.lastError().text();
        }

        d->m_loadXmlQuery = QSqlQuery(d->m_db);
        if (!d->m_loadXmlQuery.prepare(QStringLiteral(
                "SELECT orderDataFormat,orderData"
                " FROM orders WHERE id=:id;"))) {
            qCWarning(LogSql) << "Failed to prepare load xml query for the orders database:" << d->m_loadXmlQuery.lastError().text();
        }

        d->m_saveOrderQuery = QSqlQuery(d->m_db);
        if (!d->m_saveOrderQuery.prepare(QStringLiteral(
                "INSERT INTO orders(id,type,otherParty,date,lastUpdated,shipping,insurance,additionalCharges1,additionalCharges2,credit,creditCoupon,orderTotal,usSalesTax,vatChargeBrickLink,currencyCode,grandTotal,paymentCurrencyCode,lotCount,itemCount,cost,status,paymentType,remarks,trackingNumber,paymentStatus,paymentLastUpdated,vatChargeSeller,countryCode,address,phone,orderDataFormat,orderData)"
                " VALUES(:id,:type,:otherParty,:date,:lastUpdated,:shipping,:insurance,:additionalCharges1,:additionalCharges2,:credit,:creditCoupon,:orderTotal,:usSalesTax,:vatChargeBrickLink,:currencyCode,:grandTotal,:paymentCurrencyCode,:lotCount,:itemCount,:cost,:status,:paymentType,:remarks,:trackingNumber,:paymentStatus,:paymentLastUpdated,:vatChargeSeller,:countryCode,:address,:phone,:orderDataFormat,:orderData)"
                " ON CONFLICT(id) DO UPDATE"
                " SET type=excluded.type,otherParty=excluded.otherParty,date=excluded.date,lastUpdated=excluded.lastUpdated,shipping=excluded.shipping,insurance=excluded.insurance,additionalCharges1=excluded.additionalCharges1,additionalCharges2=excluded.additionalCharges2,credit=excluded.credit,creditCoupon=excluded.creditCoupon,orderTotal=excluded.orderTotal,usSalesTax=excluded.usSalesTax,vatChargeBrickLink=excluded.vatChargeBrickLink,currencyCode=excluded.currencyCode,grandTotal=excluded.grandTotal,paymentCurrencyCode=excluded.paymentCurrencyCode,lotCount=excluded.lotCount,itemCount=excluded.itemCount,cost=excluded.cost,status=excluded.status,paymentType=excluded.paymentType,remarks=excluded.remarks,trackingNumber=excluded.trackingNumber,paymentStatus=excluded.paymentStatus,paymentLastUpdated=excluded.paymentLastUpdated,vatChargeSeller=excluded.vatChargeSeller,countryCode=excluded.countryCode,address=excluded.address,phone=excluded.phone,orderDataFormat=excluded.orderDataFormat,orderData=excluded.orderData;"))) {
            qCWarning(LogSql) << "Failed to prepare save order query for the orders database:" << d->m_saveOrderQuery.lastError().text();
        }

        d->m_saveUpdatedQuery = QSqlQuery(d->m_db);
        if (!d->m_saveUpdatedQuery.prepare(QStringLiteral(
                "INSERT INTO status (id,updated) VALUES(0,:updated)"
                " ON CONFLICT(id) DO UPDATE"
                " SET updated=excluded.updated;"))) {
            qCWarning(LogSql) << "Failed to prepare save update query for the orders database:" << d->m_saveUpdatedQuery.lastError().text();
        }
    }

    QDateTime lastUpdated;

    if (d->m_db.isOpen()) {
        static constexpr int DBVersion = 1;

        {
            QSqlQuery jnlQuery(u"PRAGMA journal_mode = wal;"_qs, d->m_db);
            if (jnlQuery.lastError().isValid())
                qCWarning(LogSql) << "Failed to set journaling mode to 'wal' on the orders database:"
                                  << jnlQuery.lastError();
        }
        {
            QSqlQuery uvQuery(u"PRAGMA user_version;"_qs, d->m_db);
            uvQuery.next();
            auto userVersion = uvQuery.value(0).toInt();
            if (userVersion == 0) // brand new file, bump version
                QSqlQuery(u"PRAGMA user_version=%1;"_qs.arg(DBVersion), d->m_db);
        }
        {
            QSqlQuery updatedQuery(u"SELECT updated FROM status WHERE id=0;"_qs, d->m_db);
            if (updatedQuery.next())
                lastUpdated = QDateTime::fromMSecsSinceEpoch(updatedQuery.value(0).toLongLong());
        }

        // DB schema upgrade code goes here...
    }

    setUpdateStatus(lastUpdated.isValid() ? UpdateStatus::Ok : UpdateStatus::UpdateFailed);
    setLastUpdated(lastUpdated);

    if (d->m_loadOrdersQuery.exec()) {
        stopwatch sw("Loading orders");

        auto readValue = [this](const QString &field) {
            QVariant v = d->m_loadOrdersQuery.value(field);
            if (!v.isValid()) {
                qCWarning(LogSql) << "Loading order field" << field << "failed:"
                                  << d->m_loadOrdersQuery.lastError().text();
            }
            return v;
        };

        while (d->m_loadOrdersQuery.next()) {
            auto order = std::make_unique<Order>();
            order->d->m_id = readValue(u"id"_qs).toString();
            order->d->m_type = OrderType(readValue(u"type"_qs).toInt());
            order->d->m_otherParty = readValue(u"otherParty"_qs).toString();
            order->d->m_date = QDate::fromJulianDay(readValue(u"date"_qs).toLongLong()).startOfDay();
            order->d->m_lastUpdate = QDate::fromJulianDay(readValue(u"lastUpdated"_qs).toLongLong()).startOfDay();
            order->d->m_shipping = readValue(u"shipping"_qs).toDouble();
            order->d->m_insurance = readValue(u"insurance"_qs).toDouble();
            order->d->m_addCharges1 = readValue(u"additionalCharges1"_qs).toDouble();
            order->d->m_addCharges2 = readValue(u"additionalCharges2"_qs).toDouble();
            order->d->m_credit = readValue(u"credit"_qs).toDouble();
            order->d->m_creditCoupon = readValue(u"creditCoupon"_qs).toDouble();
            order->d->m_orderTotal = readValue(u"orderTotal"_qs).toDouble();
            order->d->m_usSalesTax = readValue(u"usSalesTax"_qs).toDouble();
            order->d->m_vatChargeBrickLink = readValue(u"vatChargeBrickLink"_qs).toDouble();
            order->d->m_currencyCode = readValue(u"currencyCode"_qs).toString();
            order->d->m_grandTotal = readValue(u"grandTotal"_qs).toDouble();
            order->d->m_paymentCurrencyCode = readValue(u"paymentCurrencyCode"_qs).toString();
            order->d->m_lotCount = readValue(u"lotCount"_qs).toInt();
            order->d->m_itemCount = readValue(u"itemCount"_qs).toInt();
            order->d->m_cost = readValue(u"cost"_qs).toDouble();
            order->d->m_status = OrderStatus(readValue(u"status"_qs).toInt());
            order->d->m_paymentType = readValue(u"paymentType"_qs).toString();
            order->d->m_remarks = readValue(u"remarks"_qs).toString();
            order->d->m_trackingNumber = readValue(u"trackingNumber"_qs).toString();
            order->d->m_paymentStatus = readValue(u"paymentStatus"_qs).toString();
            order->d->m_paymentLastUpdate = QDate::fromJulianDay(readValue(u"paymentLastUpdated"_qs).toLongLong()).startOfDay();
            order->d->m_vatChargeSeller = readValue(u"vatChargeSeller"_qs).toDouble();
            order->d->m_countryCode = readValue(u"countryCode"_qs).toString();
            order->d->m_address = readValue(u"address"_qs).toString();
            order->d->m_phone = readValue(u"phone"_qs).toString();

            appendOrderToModel(std::move(order));
        }
    } else {
        qCWarning(LogSql) << "Failed to read orders from database:" << d->m_loadOrdersQuery.lastError().text();
    }
    d->m_loadOrdersQuery.finish();
}

void Orders::updateOrder(std::unique_ptr<Order> newOrder)
{
    for (Order *order : std::as_const(d->m_orders)) {
        if (order->id() != newOrder->id())
            continue;

        Q_ASSERT(order->type() == newOrder->type());
        Q_ASSERT(order->date() == newOrder->date());

        order->setLastUpdated(newOrder->lastUpdated());
        order->setOtherParty(newOrder->otherParty());
        order->setShipping(newOrder->shipping());
        order->setInsurance(newOrder->insurance());
        order->setAdditionalCharges1(newOrder->additionalCharges1());
        order->setAdditionalCharges2(newOrder->additionalCharges2());
        order->setCredit(newOrder->credit());
        order->setCreditCoupon(newOrder->creditCoupon());
        order->setOrderTotal(newOrder->orderTotal());
        order->setUsSalesTax(newOrder->usSalesTax());
        order->setVatChargeBrickLink(newOrder->vatChargeBrickLink());
        order->setCurrencyCode(newOrder->currencyCode());
        order->setGrandTotal(newOrder->grandTotal());
        order->setPaymentCurrencyCode(newOrder->paymentCurrencyCode());
        order->setLotCount(newOrder->lotCount());
        order->setItemCount(newOrder->itemCount());
        order->setCost(newOrder->cost());
        order->setStatus(newOrder->status());
        order->setPaymentType(newOrder->paymentType());
        order->setRemarks(newOrder->remarks());
        order->setTrackingNumber(newOrder->trackingNumber());
        order->setPaymentStatus(newOrder->paymentStatus());
        order->setPaymentLastUpdated(newOrder->paymentLastUpdated());
        order->setVatChargeSeller(newOrder->vatChargeSeller());
        order->setCountryCode(newOrder->countryCode());
        order->setAddress(newOrder->address());
        order->setPhone(newOrder->phone());

        newOrder.reset();
        return;
    }
    appendOrderToModel(std::move(newOrder));  // not found -> add it
}

void Orders::appendOrderToModel(std::unique_ptr<Order> order)
{
    Order *o = order.release();
    o->setParent(this); // needed to prevent QML from taking ownership

    int row = int(d->m_orders.count());
    beginInsertRows({ }, row, row);

    connect(o, &Order::idChanged, this, [this, row]() { emitDataChanged(row, OrderId); });
    connect(o, &Order::otherPartyChanged, this, [this, row]() { emitDataChanged(row, OtherParty); });
    connect(o, &Order::dateChanged, this, [this, row]() { emitDataChanged(row, Date); });
    connect(o, &Order::typeChanged, this, [this, row]() { emitDataChanged(row, Type); });
    connect(o, &Order::statusChanged, this, [this, row]() { emitDataChanged(row, Status); });
    connect(o, &Order::itemCountChanged, this, [this, row]() { emitDataChanged(row, ItemCount); });
    connect(o, &Order::lotCountChanged, this, [this, row]() { emitDataChanged(row, LotCount); });
    connect(o, &Order::grandTotalChanged, this, [this, row]() { emitDataChanged(row, Total); });
    connect(o, &Order::addressChanged, this, [this, row]() { emitDataChanged(row, -1); });

    d->m_orders.append(o);

    endInsertRows();
    emit countChanged(int(d->m_orders.size()));
}

void Orders::setLastUpdated(const QDateTime &lastUpdated)
{
    if (lastUpdated != d->m_lastUpdated) {
        d->m_lastUpdated = lastUpdated;
        emit lastUpdatedChanged(lastUpdated);
    }
}

void Orders::setUpdateStatus(UpdateStatus updateStatus)
{
    if (updateStatus != d->m_updateStatus) {
        d->m_updateStatus = updateStatus;
        emit updateStatusChanged(updateStatus);
    }
}

void Orders::emitDataChanged(int row, int col)
{
    QModelIndex from = index(row, col < 0 ? 0 : col);
    QModelIndex to = index(row, col < 0 ? columnCount() - 1 : col);
    emit dataChanged(from, to);
}

Orders::~Orders()
{ /* needed to use std::unique_ptr on d */ }

QDateTime Orders::lastUpdated() const
{
    return d->m_lastUpdated;
}

UpdateStatus Orders::updateStatus() const
{
    return d->m_updateStatus;
}

void Orders::startUpdate(const QString &id)
{
    startUpdateInternal({ }, { }, id);
}

void Orders::startUpdate(int lastNDays)
{
    QDate today = QDate::currentDate();
    QDate fromDate = today.addDays(-lastNDays);

    startUpdateInternal(fromDate, today, { });
}

void Orders::startUpdate(const QDate &fromDate, const QDate &toDate)
{
    startUpdateInternal(fromDate, toDate, { });
}

void Orders::startUpdateInternal(const QDate &fromDate, const QDate &toDate,
                                 const QString &orderId)
{
    if (updateStatus() == UpdateStatus::Updating)
        return;
    setUpdateStatus(UpdateStatus::Updating);
    download(fromDate, toDate, orderId);
}

void Orders::cancelUpdate()
{
    if (d->m_updateStatus == UpdateStatus::Updating) {
        // running requests cannot be aborted, but no new ones are started
        d->m_cancelled = true;
    }
}

static OrderStatus statusFromBrickOwl(int statusId)
{
    switch (statusId) {
    case 0: return OrderStatus::Pending;
    case 1: return OrderStatus::PaymentSubmitted;
    case 2: return OrderStatus::PaymentReceived;
    case 3: return OrderStatus::Processing;
    case 4: return OrderStatus::Processed;
    case 5: return OrderStatus::Shipped;
    case 6: return OrderStatus::Received;
    case 7: return OrderStatus::OnHold;
    case 8: return OrderStatus::Cancelled;
    default: return OrderStatus::Unknown;
    }
}

static OrderStatus statusFromBrickOwl(const QJsonObject &json)
{
    // order/list and order/view have the numeric status_id, but only for store orders
    if (json.contains(u"status_id"))
        return statusFromBrickOwl(json.value(u"status_id").toVariant().toInt());
    static const QHash<QString, int> names = {
        { u"Pending"_qs, 0 }, { u"Payment Submitted"_qs, 1 }, { u"Payment Received"_qs, 2 },
        { u"Processing"_qs, 3 }, { u"Processed"_qs, 4 }, { u"Shipped"_qs, 5 },
        { u"Received"_qs, 6 }, { u"On Hold"_qs, 7 }, { u"Cancelled"_qs, 8 },
    };
    return statusFromBrickOwl(names.value(json.value(u"status").toString(), -1));
}

std::unique_ptr<Order> Orders::orderFromJson(OrderType type, const QJsonObject &view)
{
    auto string = [&view](QStringView key) { return view.value(key).toVariant().toString().trimmed(); };
    auto number = [&view](QStringView key) { return view.value(key).toVariant().toDouble(); };
    auto dateTime = [&view](QStringView key) {
        const qint64 t = view.value(key).toVariant().toLongLong();
        return t ? QDateTime::fromSecsSinceEpoch(t) : QDateTime { };
    };

    auto order = std::make_unique<Order>();
    auto *od = order->d.get();
    od->m_id = string(u"order_id");
    od->m_type = type;
    if (type == OrderType::Received) {
        od->m_otherParty = string(u"customer_username");
        if (od->m_otherParty.isEmpty())
            od->m_otherParty = string(u"buyer_name");
    } else {
        od->m_otherParty = string(u"store_name");
    }
    od->m_date = dateTime(u"order_time");
    od->m_lastUpdate = dateTime(u"updated_time");
    if (!od->m_lastUpdate.isValid())
        od->m_lastUpdate = od->m_date;
    od->m_shipping = number(u"ship_total");
    od->m_addCharges1 = number(u"eu_duty");
    od->m_credit = number(u"refund_total");
    od->m_creditCoupon = number(u"coupon_discount");
    od->m_orderTotal = number(u"sub_total");
    od->m_vatChargeSeller = number(u"tax_amount");
    od->m_currencyCode = string(u"base_currency");
    od->m_grandTotal = number(u"base_order_total");
    od->m_paymentCurrencyCode = string(u"payment_currency");
    od->m_lotCount = int(number(u"total_lots"));
    od->m_itemCount = int(number(u"total_quantity"));
    od->m_cost = number(u"my_cost_total");
    od->m_status = statusFromBrickOwl(view);
    od->m_paymentType = string(u"payment_method_type");
    od->m_remarks = string(u"buyer_note");
    od->m_trackingNumber = string(u"tracking_number");
    od->m_paymentStatus = string(u"status");
    od->m_countryCode = string(u"ship_country_code");
    od->m_phone = string(u"ship_phone");

    QStringList address;
    const QString name = QString(string(u"ship_first_name") + u' ' + string(u"ship_last_name")).trimmed();
    for (const QString &line : { name, string(u"ship_street_1"), string(u"ship_street_2"),
                                 string(u"ship_city"), string(u"ship_region"),
                                 string(u"ship_post_code"), string(u"ship_country") }) {
        if (!line.isEmpty())
            address << line;
    }
    od->m_address = address.join(u'\n');
    return order;
}

QCoro::Task<> Orders::download(QDate fromDate, QDate toDate, QString orderId)
{
    QPointer<Orders> that(this);
    d->m_cancelled = false;
    emit updateStarted();
    emit updateProgress(0, 0);

    bool success = true;
    QString message;

    try {
        auto *api = BrickOwlApi::inst();

        // what needs to be downloaded: (type, order id) of new or changed orders
        std::vector<std::pair<OrderType, QString>> todo;

        // the user id is needed for the URLs of the orders you placed
        const auto user = co_await api->userDetails();
        if (!that)
            co_return;
        if (!user.uid.isEmpty())
            Config::inst()->setValue(u"BrickOwl/UserId"_qs, user.uid);

        if (!orderId.isEmpty()) {
            // a single order: received, if it is one of our store's orders
            int row = indexOfOrder(orderId);
            todo.emplace_back((row >= 0) ? d->m_orders.at(row)->type()
                                         : (user.hasStore ? OrderType::Received : OrderType::Placed),
                              orderId);
        } else {
            const qint64 toTime = toDate.isValid() ? toDate.endOfDay().toSecsSinceEpoch()
                                                   : std::numeric_limits<qint64>::max();
            for (const auto type : { OrderType::Received, OrderType::Placed }) {
                for (int offset = 0; ; ) {
                    QUrlQuery query;
                    query.addQueryItem(u"list_type"_qs, (type == OrderType::Received) ? u"store"_qs
                                                                                      : u"customer"_qs);
                    if (fromDate.isValid())
                        query.addQueryItem(u"order_time"_qs, QString::number(fromDate.startOfDay().toSecsSinceEpoch()));
                    query.addQueryItem(u"limit"_qs, QString::number(MaxOrdersPerList));
                    query.addQueryItem(u"offset"_qs, QString::number(offset));

                    const QString endpoint = u"order/list"_qs;
                    const QJsonDocument json = co_await api->get(endpoint, query);
                    if (!that)
                        co_return;
                    const QJsonArray list = json.array();

                    for (const QJsonValue &v : list) {
                        const QJsonObject o = v.toObject();
                        const QString id = o.value(u"order_id").toVariant().toString();
                        if (id.isEmpty() || (o.value(u"order_date").toVariant().toLongLong() > toTime))
                            continue;

                        // skip the orders we already have, unless they have changed
                        int row = indexOfOrder(id);
                        if (row >= 0) {
                            const Order *cached = d->m_orders.at(row);
                            if ((cached->status() == statusFromBrickOwl(o))
                                    && (cached->itemCount() == o.value(u"total_quantity").toVariant().toInt())
                                    && (cached->lotCount() == o.value(u"total_lots").toVariant().toInt())) {
                                continue;
                            }
                        }
                        todo.emplace_back(type, id);
                    }
                    if (list.size() < MaxOrdersPerList)
                        break;
                    offset += int(list.size());
                }
            }
        }

        int done = 0;
        emit updateProgress(done, int(todo.size()));

        for (const auto &[type, id] : todo) {
            if (d->m_cancelled)
                throw Exception(tr("Cancelled."));

            QUrlQuery query;
            query.addQueryItem(u"order_id"_qs, id);
            const QString viewEndpoint = u"order/view"_qs;
            const QJsonDocument view = co_await api->get(viewEndpoint, query);
            if (!that)
                co_return;
            const QString itemsEndpoint = u"order/items"_qs;
            const QJsonDocument items = co_await api->get(itemsEndpoint, query);
            if (!that)
                co_return;

            auto order = orderFromJson(type, view.object());
            if (order->id().isEmpty() || !order->date().isValid())
                throw Exception(tr("Brick Owl returned an invalid order %1.").arg(id));

            QJsonObject data;
            data[u"view"] = view.object();
            data[u"items"] = items.array();
            saveOrder(order.get(), QJsonDocument(data).toJson(QJsonDocument::Compact));
            updateOrder(std::move(order));

            emit updateProgress(++done, int(todo.size()));
        }
    } catch (const Exception &e) {
        success = false;
        message = tr("Failed to download the orders") + u": " + e.errorString();
    }
    if (!that)
        co_return;

    setUpdateStatus(success ? UpdateStatus::Ok : UpdateStatus::UpdateFailed);
    if (success) {
        d->m_lastUpdated = QDateTime::currentDateTime();
        d->m_saveUpdatedQuery.bindValue(u":updated"_qs, d->m_lastUpdated.toMSecsSinceEpoch());
        if (!d->m_saveUpdatedQuery.exec()) {
            qCWarning(LogSql) << "Failed to write 'updated' field to order database:"
                              << d->m_saveUpdatedQuery.lastError().text();
        }
        d->m_saveUpdatedQuery.finish();
        emit lastUpdatedChanged(d->m_lastUpdated);
    }
    emit updateFinished(success, message);
}

QUrl Orders::urlForOrder(const Order *order)
{
    if (!order)
        return { };
    if (order->type() == OrderType::Received)
        return QUrl(u"https://www.brickowl.com/mystore/orders/outstanding/"_qs + order->id());

    // the Brick Owl user id is remembered whenever the orders are downloaded
    const QString userId = Config::inst()->value(u"BrickOwl/UserId"_qs).toString();
    if (userId.isEmpty())
        return { };
    return QUrl(u"https://www.brickowl.com/user/"_qs + userId + u"/orders/"_qs + order->id());
}

void Orders::saveOrder(const Order *order, const QByteArray &json)
{
    auto &q = d->m_saveOrderQuery;
    q.bindValue(u":id"_qs, order->id());
    q.bindValue(u":type"_qs, int(order->type()));
    q.bindValue(u":otherParty"_qs, order->otherParty());
    q.bindValue(u":date"_qs, order->date().toJulianDay());
    q.bindValue(u":lastUpdated"_qs, order->lastUpdated().toJulianDay());
    q.bindValue(u":shipping"_qs, order->shipping());
    q.bindValue(u":insurance"_qs, order->insurance());
    q.bindValue(u":additionalCharges1"_qs, order->additionalCharges1());
    q.bindValue(u":additionalCharges2"_qs, order->additionalCharges2());
    q.bindValue(u":credit"_qs, order->credit());
    q.bindValue(u":creditCoupon"_qs, order->creditCoupon());
    q.bindValue(u":orderTotal"_qs, order->orderTotal());
    q.bindValue(u":usSalesTax"_qs, order->usSalesTax());
    q.bindValue(u":vatChargeBrickLink"_qs, order->vatChargeBrickLink());
    q.bindValue(u":currencyCode"_qs, order->currencyCode());
    q.bindValue(u":grandTotal"_qs, order->grandTotal());
    q.bindValue(u":paymentCurrencyCode"_qs, order->paymentCurrencyCode());
    q.bindValue(u":lotCount"_qs, order->lotCount());
    q.bindValue(u":itemCount"_qs, order->itemCount());
    q.bindValue(u":cost"_qs, order->cost());
    q.bindValue(u":status"_qs, int(order->status()));
    q.bindValue(u":paymentType"_qs, order->paymentType());
    q.bindValue(u":remarks"_qs, order->remarks());
    q.bindValue(u":trackingNumber"_qs, order->trackingNumber());
    q.bindValue(u":paymentStatus"_qs, order->paymentStatus());
    q.bindValue(u":paymentLastUpdated"_qs, order->paymentLastUpdated().toJulianDay());
    q.bindValue(u":vatChargeSeller"_qs, order->vatChargeSeller());
    q.bindValue(u":countryCode"_qs, order->countryCode());
    q.bindValue(u":address"_qs, order->address());
    q.bindValue(u":phone"_qs, order->phone());
    q.bindValue(u":orderDataFormat"_qs, int(OrdersPrivate::Format_CompressedBrickOwlJSON));
    q.bindValue(u":orderData"_qs, qCompress(json));

    if (!q.exec())
        throw Exception("Failed to save order to database: %1").arg(q.lastError().text());
    q.finish();
}

LotList Orders::loadOrderLots(const Order *order) const
{
    d->m_loadXmlQuery.bindValue(u":id"_qs, order->id());

    auto finishGuard = qScopeGuard([this]() { d->m_loadXmlQuery.finish(); });

    d->m_loadXmlQuery.exec();
    if (!d->m_loadXmlQuery.next())
        throw Exception("could not find order %1 in database").arg(order->id());

    auto format = OrdersPrivate::OrderDataFormat(d->m_loadXmlQuery.value(u"orderDataFormat"_qs).toInt());
    auto data = d->m_loadXmlQuery.value(u"orderData"_qs).toByteArray();

    if (format != OrdersPrivate::Format_CompressedBrickOwlJSON)
        throw Exception("unknown data format (%1) for order").arg(int(format));

    QJsonParseError err;
    const QJsonObject json = QJsonDocument::fromJson(qUncompress(data), &err).object();
    if (err.error != QJsonParseError::NoError)
        throw Exception("invalid order data: %1").arg(err.errorString());

    LotList lots;
    const QJsonArray items = json.value(u"items").toArray();
    for (const QJsonValue &v : items) {
        // an order item looks a lot like a store lot, just with different quantities
        QJsonObject o = v.toObject();
        const int qty = o.value(u"ordered_quantity").toVariant().toInt()
                        - o.value(u"refunded_quantity").toVariant().toInt();
        o[u"qty"] = qty;
        Lot *lot = Store::lotFromJson(o);
        // The lines of an order are not the lots of your store: with the lot id, changing a
        // quantity in the order's document would change the quantity in your store
        lot->setLotId(0);
        lot->setReserved({ });
        lots.append(lot);
    }
    return lots;
}

Order *Orders::order(int index) const
{
    return d->m_orders.value(index);
}

int Orders::indexOfOrder(const QString &orderId) const
{
    for (int i = 0; i < d->m_orders.count(); ++i) {
        if (d->m_orders.at(i)->id() == orderId)
            return i;
    }
    return -1;
}

int Orders::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(d->m_orders.count());
}

int Orders::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant Orders::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || (index.row() < 0) || (index.row() >= d->m_orders.size()))
        return { };

    Order *order = d->m_orders.at(index.row());
    int col = index.column();

    if (role == Qt::DisplayRole) {
        switch (col) {
        case Date: return QLocale::system().toString(order->date(), QLocale::ShortFormat);
        case Type: return (order->type() == OrderType::Received)
                    ? tr("Received") : tr("Placed");
        case Status: return order->statusAsString(true);
        case OrderId: return order->id();
        case OtherParty: {
            auto firstline = order->address().indexOf(u'\n');
            if (firstline > 0) {
                return u"%2 (%1)"_qs.arg(order->address().left(firstline), order->otherParty());
            }
            return order->otherParty();
        }
        case ItemCount: return QLocale::system().toString(order->itemCount());
        case LotCount: return QLocale::system().toString(order->lotCount());
        case Total: return Currency::toDisplayString(order->grandTotal(), order->currencyCode(), 2);
        }
    } else if (role == Qt::DecorationRole) {
        switch (col) {
        case OtherParty: {
            QIcon flag;
            QString cc = order->countryCode();
            flag = d->m_flags.value(cc);
            if (flag.isNull()) {
                flag.addFile(u":/assets/flags/" + cc, { }, QIcon::Normal);
                flag.addFile(u":/assets/flags/" + cc, { }, QIcon::Selected);
                d->m_flags.insert(cc, flag);
            }
            return flag;
        }
        }
    } else if (role == Qt::TextAlignmentRole) {
        return int(Qt::AlignVCenter) | int((col == Total) ? Qt::AlignRight : Qt::AlignLeft);
    } else if (role == Qt::BackgroundRole) {
        if (col == Type) {
            QColor c((order->type() == OrderType::Received) ? Qt::green : Qt::blue);
            c.setAlphaF(0.1f);
            return c;
        } else if (col == Status) {
            QColor c = QColor::fromHslF(float(order->status()) / float(OrderStatus::Count),
                                        .5f, .5f, .5f);
            return c;
        }
    } else if (role == Qt::ToolTipRole) {
        QString tt = data(index, Qt::DisplayRole).toString();

        if (!order->address().isEmpty())
            tt = tt + u"\n\n" + order->address();
        return Utility::safeRichText(tt);
    } else if (role == OrderPointerRole) {
        return QVariant::fromValue(order);
    } else if (role == OrderSortRole) {
        switch (col) {
        case Date:       return order->date();
        case Type:       return int(order->type());
        case Status:     return order->statusAsString(true);
        case OrderId:    return order->id();
        case OtherParty: return order->otherParty();
        case ItemCount:  return order->itemCount();
        case LotCount:   return order->lotCount();
        case Total:      return order->grandTotal();
        }
    } else if (role == DateRole) {
        return order->date();
    } else if (role == TypeRole) {
        return QVariant::fromValue(order->type());
    }

    return { };
}

QVariant Orders::headerData(int section, Qt::Orientation orient, int role) const
{
    if (orient == Qt::Horizontal) {
        if (role == Qt::DisplayRole) {
            switch (section) {
            case Date:       return tr("Date");
            case Type:       return tr("Type");
            case Status:     return tr("Status");
            case OrderId:    return tr("Order ID");
            case OtherParty: return tr("Buyer/Seller");
            case ItemCount:  return tr("Items");
            case LotCount:   return tr("Lots");
            case Total:      return tr("Total");
            }
        } else if (role == Qt::TextAlignmentRole) {
            return (section == Total) ? Qt::AlignRight : Qt::AlignLeft;
        }
    }
    return { };
}

QHash<int, QByteArray> Orders::roleNames() const
{
    static const QHash<int, QByteArray> roles = {
        { Qt::DisplayRole, "display" },
        { Qt::TextAlignmentRole, "textAlignment" },
        { Qt::DecorationRole, "decoration" },
        { Qt::BackgroundRole, "background" },
        { OrderPointerRole, "order" },
        { DateRole, "date" },
        { TypeRole, "type" },
    };
    return roles;
}

} // namespace BrickLink

#include "moc_order.cpp"
