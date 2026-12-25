// Copyright (C) 2004-2026 Robert Griebl
// SPDX-License-Identifier: GPL-3.0-only

#include <array>

#include <QCoreApplication>
#include <QFile>
#include <QSaveFile>
#include <QFileInfo>
#include <QDir>
#include <QPainter>
#include <QDebug>
#include <QThread>
#include <QUrlQuery>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRunnable>
#include <QMetaObject>
#include <QMetaEnum>

#include "utility/appstatistics.h"
#include "utility/utility.h"
#include "utility/exception.h"
#include "utility/transfer.h"

#include "bricklink/category.h"
#include "bricklink/color.h"
#include "bricklink/core.h"
#if !defined(BS_BACKEND)
#  include "bricklink/liveinventories.h"
#endif
#include "bricklink/item.h"
#include "bricklink/itemtype.h"
#include "bricklink/lot.h"
#if !defined(BS_BACKEND)
#  include "bricklink/global.h"
#  include "bricklink/picture.h"
#  include "bricklink/priceguide.h"
#  include "bricklink/order.h"
#  include "bricklink/store.h"
#  include "bricklink/wantedlist.h"
#endif

using namespace std::chrono_literals;

Q_LOGGING_CATEGORY(LogResolver, "resolver")
Q_LOGGING_CATEGORY(LogCache, "cache")
Q_LOGGING_CATEGORY(LogSql, "sql")


namespace BrickLink {

QString Core::boid(const Item *item, const Color *color)
{
    if (!item)
        return { };
    QString id = QString::fromLatin1(item->id());
    if (color && color->id() && item->itemType() && item->itemType()->hasColors())
        id = id + u'-' + QString::number(color->id());
    return id;
}

QUrl Core::urlForBrickOwlItem(const Item *item, const Color *color)
{
    if (!item)
        return { };
    // Brick Owl's documented link format for a BOID
    return QUrl(u"https://www.brickowl.com/boid/"_qs + boid(item, color));
}

const QImage Core::noImage(const QSize &s) const
{
    uint key = uint(s.width() << 16) | uint(s.height());
    QImage img = m_noImageCache.value(key);

    if (img.isNull()) {
        img = m_noImageIcon.pixmap(s).toImage();
        m_noImageCache.insert(key, img);
    }
    return img;
}



QString Core::dataPath() const
{
    return m_datadir;
}

void Core::retrieve(TransferJob *job, bool highPriority)
{
    m_transfer->retrieve(job, highPriority);
}


Core *Core::s_inst = nullptr;

Core *Core::create(const QString &dataDir, quint64 physicalMem)
{
    if (!s_inst) {
        QString test = dataDir;

        if (!test.isEmpty()) {
            QFileInfo fi(test);

            if (!fi.exists()) {
                QDir(test).mkpath(u"."_qs);
                fi.refresh();
            }
            if (!fi.exists() || !fi.isDir() || !fi.isReadable() || !fi.isWritable())
                test.clear();
        }

        if (test.isEmpty())
            throw Exception(tr("Data directory \'%1\' is not both read- and writable.")).arg(dataDir);

        s_inst = new Core(dataDir, physicalMem);
    }
    return s_inst;
}



#if !defined(BS_BACKEND)
LiveInventories *Core::liveInventories() const
{
    if (!m_liveInventories)
        m_liveInventories = std::make_unique<LiveInventories>();
    return m_liveInventories.get();
}
#endif

Core::Core(const QString &datadir, quint64 physicalMem)
    : m_datadir(QDir::cleanPath(QDir(datadir).absolutePath()) + u'/')
    , m_noImageIcon(QIcon::fromTheme(u"image-missing-large"_qs))
    , m_transfer(new Transfer(this))
    , m_database(new Database(this))
#if !defined(BS_BACKEND)
    , m_store(new Store(this))
    , m_orders(new Orders(this))
    , m_wantedLists(new WantedLists(this))
    , m_priceGuideCache(new PriceGuideCache(this))
    , m_pictureCache(new PictureCache(this, physicalMem))
#endif
{
#if defined(BS_BACKEND)
    Q_UNUSED(physicalMem)
#endif
    m_transferStatId = AppStatistics::inst()->addSource(u"HTTP requests"_qs);

    //TODO: See if we cannot make this cancellation a bit more robust.
    //      Right now, cancelTransfers() is fully async. We could potentially detect when all
    //      TransferJobs are handled, but the disk-load runnables are very tricky with their
    //      cross-thread invokeMethod().
    //      Right now, we are cancelling before the download even starts, which should give us
    //      plenty of iterations through the event loop to handle all the cancelled jobs.

    connect(m_database.get(), &Database::databaseAboutToBeReset,
            this, [this]() {
        cancelTransfers();
#if !defined(BS_BACKEND)
        m_priceGuideCache->clearCache();
        m_pictureCache->clearCache();
#endif
    });


    connect(m_transfer, &Transfer::finished,
            this, &Core::transferFinished);
    connect(m_transfer, &Transfer::overallProgress,
            this, [this](int p, int t) {
        AppStatistics::inst()->update(m_transferStatId, t - p);
        emit transferProgress(p, t);
    });

}

Core::~Core()
{
    cancelTransfers();

#if !defined(BS_BACKEND)
    m_priceGuideCache->clearCache();
    m_pictureCache->clearCache();
    // their destructors stop and join the load/save threads, which still
    // access core() and the database
    m_priceGuideCache.reset();
    m_pictureCache.reset();
    m_liveInventories.reset();
#endif
    s_inst = nullptr;
}

void Core::setUpdateIntervals(const QMap<QByteArray, int> &intervals)
{
    m_database->setUpdateInterval(intervals["Database"]);
#if !defined(BS_BACKEND)
    m_pictureCache->setUpdateInterval(intervals["Picture"]);
#endif
}

QString Core::countryIdFromName(const QString &name) const
{
    // BrickLink doesn't use the standard ISO country names...
    static const std::array brickLinkCountries = {
        "AF Afghanistan",
        "AL Albania",
        "DZ Algeria",
        "AD Andorra",
        "AO Angola",
        "AI Anguilla",
        "AG Antigua and Barbuda",
        "AR Argentina",
        "AM Armenia",
        "AW Aruba",
        "AU Australia",
        "AT Austria",
        "AZ Azerbaijan",
        "BS Bahamas",
        "BH Bahrain",
        "BD Bangladesh",
        "BB Barbados",
        "BY Belarus",
        "BE Belgium",
        "BZ Belize",
        "BJ Benin",
        "BM Bermuda",
        "BT Bhutan",
        "BO Bolivia",
        "BA Bosnia and Herzegovina",
        "BW Botswana",
        "BR Brazil",
        "IO British Indian Ocean Territory",
        "BN Brunei",
        "BG Bulgaria",
        "BF Burkina Faso",
        "BI Burundi",
        "KH Cambodia",
        "CM Cameroon",
        "CA Canada",
        "CV Cape Verde",
        "BQ Caribbean Netherlands",
        "KY Cayman Islands",
        "CF Central African Republic",
        "TD Chad",
        "CL Chile",
        "CN China",
        "CO Colombia",
        "KM Comoros",
        "CG Congo",
        "CD Congo (DRC)",
        "CK Cook Islands",
        "CR Costa Rica",
        "CI Cote D\'Ivoire",
        "HR Croatia",
        "CW Curacao",
        "CY Cyprus",
        "CZ Czech Republic",
        "DK Denmark",
        "DJ Djibouti",
        "DM Dominica",
        "DO Dominican Republic",
        "TL East Timor",
        "EC Ecuador",
        "EG Egypt",
        "SV El Salvador",
        "GQ Equatorial Guinea",
        "ER Eritrea",
        "EE Estonia",
        "ET Ethiopia",
        "FK Falkland Islands (Islas Malvinas)",
        "FO Faroe Islands",
        "FJ Fiji",
        "FI Finland",
        "FR France",
        "PF French Polynesia",
        "GA Gabon",
        "GM Gambia",
        "GE Georgia",
        "DE Germany",
        "GH Ghana",
        "GI Gibraltar",
        "GR Greece",
        "GL Greenland",
        "GD Grenada",
        "GT Guatemala",
        "GN Guinea",
        "GW Guinea-Bissau",
        "GY Guyana",
        "HT Haiti",
        "HN Honduras",
        "HK Hong Kong",
        "HU Hungary",
        "IS Iceland",
        "IN India",
        "ID Indonesia",
        "IQ Iraq",
        "IE Ireland",
        "IL Israel",
        "IT Italy",
        "JM Jamaica",
        "JP Japan",
        "JO Jordan",
        "KZ Kazakhstan",
        "KE Kenya",
        "KI Kiribati",
        "KW Kuwait",
        "KG Kyrgyzstan",
        "LA Laos",
        "LV Latvia",
        "LB Lebanon",
        "LS Lesotho",
        "LR Liberia",
        "LI Liechtenstein",
        "LT Lithuania",
        "LU Luxembourg",
        "LY Lybia",
        "MO Macau",
        "MK Macedonia",
        "MG Madagascar",
        "MW Malawi",
        "MY Malaysia",
        "MV Maldives",
        "ML Mali",
        "MT Malta",
        "MH Marshall Islands",
        "MR Mauritania",
        "MU Mauritius",
        "YT Mayotte",
        "MX Mexico",
        "FM Micronesia",
        "MD Moldova",
        "MC Monaco",
        "MN Mongolia",
        "ME Montenegro",
        "MS Montserrat",
        "MA Morocco",
        "MZ Mozambique",
        "MM Myanmar",
        "NA Namibia",
        "NR Nauru",
        "NP Nepal",
        "NL Netherlands",
        "NC New Caledonia",
        "NZ New Zealand",
        "NI Nicaragua",
        "NE Niger",
        "NU Niue",
        "NF Norfolk Island",
        "NO Norway",
        "OM Oman",
        "PK Pakistan",
        "PW Palau",
        "PA Panama",
        "PG Papua new Guinea",
        "PY Paraguay",
        "PE Peru",
        "PH Philippines",
        "PN Pitcairn Islands",
        "PL Poland",
        "PT Portugal",
        "QA Qatar",
        "RO Romania",
        "RU Russia",
        "RW Rwanda",
        "WS Samoa",
        "SM San Marino",
        "ST Sao Tome and Principe",
        "SA Saudi Arabia",
        "SN Senegal",
        "RS Serbia",
        "SC Seychelles",
        "SL Sierra Leone",
        "SG Singapore",
        "SX Sint Maarten",
        "SK Slovakia",
        "SI Slovenia",
        "SB Solomon Islands",
        "SO Somalia",
        "ZA South Africa",
        "GS South Georgia",
        "KR South Korea",
        "ES Spain",
        "LK Sri Lanka",
        "SH St. Helena",
        "KN St. Kitts and Nevis",
        "LC St. Lucia",
        "PM St. Pierre and Miquelon",
        "VC St. Vincent and the Grenadines",
        "SD Sudan",
        "SR Suriname",
        "SJ Svalbard and Jan Mayen",
        "SZ Swaziland",
        "SE Sweden",
        "CH Switzerland",
        "TW Taiwan",
        "TJ Tajikistan",
        "TZ Tanzania",
        "TH Thailand",
        "TG Togo",
        "TO Tonga",
        "TT Trinidad and Tobago",
        "TN Tunisia",
        "TR Turkey",
        "TM Turkmenistan",
        "TC Turks and Caicos Islands",
        "TV Tuvalu",
        "UG Uganda",
        "UA Ukraine",
        "AE United Arab Emirates",
        "UK United Kingdom",
        "UY Uruguay",
        "US USA",
        "UZ Uzbekistan",
        "VU Vanuatu",
        "VA Vatican City State",
        "VE Venezuela",
        "VN Vietnam",
        "VG Virgin Islands (British)",
        "WF Wallis and Futuna",
        "YE Yemen",
        "ZM Zambia",
        "ZW Zimbabwe",
    };

    if (!name.isEmpty()) {
        for (const auto &country : brickLinkCountries) {
            QString countryStr = QString::fromLatin1(country);
            if (countryStr.mid(3) == name)
                return countryStr.left(2);
        }
    }
    return { };
}

QString Core::itemHtmlDescription(const Item *item, const Color *color, const QColor &highlight) const
{
    if (item) {
        QString typeStr;
        QString colorStr;
        QString pccStr;
        QString altIdStr;

        if (const ItemType *itt = item->itemType()) {
            typeStr = uR"(<i><font color=")" + Utility::textColor(highlight).name()
                      + uR"(" style="background-color: )" + highlight.name() + uR"(;">&nbsp;)"
                      + itt->name() + uR"(&nbsp;</font></i>&nbsp;&nbsp;)";
        }

        if (color && color->id()) {
            QColor c = color->color();
            colorStr = uR"(<b><font color=")" + Utility::textColor(c).name()
                       + uR"(" style="background-color: )" + c.name() + uR"(;">&nbsp;)"
                       + color->name() + uR"(&nbsp;</font></b>&nbsp;&nbsp;)";

        }
        if (item) {
            if (item->hasAlternateIds()) {
                altIdStr = uR"(<br><b>[)"_qs
                           + QString::fromLatin1(item->alternateIds()).replace(u' ', u", "_qs)
                           + uR"(]</b>)"_qs;
            }

            QVector<std::tuple<uint, const Color *>> pccToColor;

            const uint colorIndex = color ? color->index() : 0;
            const auto pccs = item->pccs();
            for (const auto &pcc : pccs) {
                if (!color || (pcc.m_colorIndex == colorIndex))
                    pccToColor.push_back(std::make_tuple(pcc.pcc(), pcc.color()));
            }

            if (!color && (pccToColor.size() > 5)) {
                pccStr = uR"(<br><i>%1 PCCs</i>)"_qs.arg(pccToColor.size());
            } else if (!pccToColor.isEmpty()) {
                pccStr = uR"(<br><i>PCC:&nbsp;)" + std::accumulate(pccToColor.cbegin(), pccToColor.cend(), QString { },
                                                                   [color](const QString &s, const std::tuple<uint, const Color *> &t) {
                             QString colorStr = u"%1"_qs;
                             if (!color) {
                                 const auto *pccColor = std::get<1>(t);
                                 if (pccColor) {
                                     QColor c = pccColor->color();
                                     colorStr = uR"(<font color=")" + Utility::textColor(c).name()
                                                + uR"(" style="background-color: )" + c.name() + uR"(;">&nbsp;)"
                                                + u"%1" + uR"(&nbsp;</font>)";
                                 }
                             }
                             return QString { s +  (s.isEmpty() ? u"" : u", ") + colorStr.arg(std::get<0>(t)) };
                         })
                         + uR"(</i>)";
            }
        }

        return u"<b>" + QLatin1String(item->id()) + u"</b>&nbsp; "
               + typeStr + colorStr + item->name() + altIdStr + pccStr;
    } else {
        return { };
    }
}

const Category *Core::category(uint id) const
{
    auto it = std::lower_bound(categories().cbegin(), categories().cend(), id);
    if ((it != categories().cend()) && (*it == id))
        return &(*it);
    return nullptr;
}

const Color *Core::color(uint id) const
{
    auto it = std::lower_bound(colors().cbegin(), colors().cend(), id);
    if ((it != colors().cend()) && (*it == id))
        return &(*it);
    return nullptr;
}

const Color *Core::colorFromName(const QString &name) const
{
    if (name.isEmpty())
        return nullptr;

    auto it = std::find_if(colors().cbegin(), colors().cend(), [name](const auto &color) {
        return !color.name().compare(name, Qt::CaseInsensitive);
    });
    if (it != colors().cend())
        return &(*it);
    return nullptr;
}


const Color *Core::colorFromLDrawId(int ldrawId) const
{
    auto it = std::find_if(colors().cbegin(), colors().cend(), [ldrawId](const auto &color) {
        return (color.ldrawId() == ldrawId);
    });
    if (it != colors().cend())
        return &(*it);

    const auto &extraColors = m_database->m_ldrawExtraColors;

    it = std::find_if(extraColors.cbegin(), extraColors.cend(), [ldrawId](const auto &color) {
        return (color.ldrawId() == ldrawId);
    });
    if (it != extraColors.cend())
        return &(*it);

    return nullptr;
}


const ItemType *Core::itemType(char id) const
{
    auto it = std::lower_bound(itemTypes().cbegin(), itemTypes().cend(), id);
    if ((it != itemTypes().cend()) && (*it == id))
        return &(*it);
    return nullptr;
}

const Item *Core::item(char tid, const QByteArray &id) const
{
    auto needle = std::make_pair(tid, id);
    auto it = std::lower_bound(items().cbegin(), items().cend(), needle);
    if ((it != items().cend()) && (*it == needle))
        return &(*it);
    return nullptr;
}

const Item *Core::itemFromBrickLinkId(char brickLinkItemTypeId, const QByteArray &brickLinkId) const
{
    const auto indexes = database()->itemIndexesForExternalId(Database::BrickLinkItemId, brickLinkId);
    if (indexes.empty())
        return nullptr;

    // BrickLink's types that we don't have: books and catalogs are gear for Brick Owl
    char typeId = brickLinkItemTypeId;
    if ((typeId == 'B') || (typeId == 'C'))
        typeId = 'G';

    // prefer an item of the same type (e.g. set 6020-1 vs. its instructions 6020-1)
    const Item *fallback = nullptr;
    for (uint index : indexes) {
        if (index >= items().size())
            continue;
        const Item *item = &items()[index];
        if (item->itemTypeId() == typeId)
            return item;
        // stickers and minibuilds are parts and sets on BrickLink
        if (!fallback || ((typeId == 'P') && (item->itemTypeId() == 'K'))
                || ((typeId == 'S') && (item->itemTypeId() == 'N'))) {
            fallback = item;
        }
    }
    return fallback;
}

const Item *Core::itemFromDesignId(const QByteArray &designId) const
{
    // Printed and stickered variants share the design id of the plain part: prefer parts, and
    // of those the one with the shortest name, which is the plain one
    const auto indexes = database()->itemIndexesForExternalId(Database::DesignId, designId);
    const Item *best = nullptr;
    for (uint index : indexes) {
        if (index >= items().size())
            continue;
        const Item *item = &items()[index];
        if (!best) {
            best = item;
            continue;
        }
        const bool isPart = (item->itemTypeId() == 'P');
        const bool bestIsPart = (best->itemTypeId() == 'P');
        if ((isPart && !bestIsPart)
                || ((isPart == bestIsPart) && (item->name().size() < best->name().size()))) {
            best = item;
        }
    }
    return best;
}

const Color *Core::colorFromBrickLinkId(uint brickLinkColorId) const
{
    const int index = database()->colorIndexForBrickLinkId(brickLinkColorId);
    return (index >= 0) ? &colors()[uint(index)] : nullptr;
}

void Core::translateBrickLinkIds(Incomplete *inc) const
{
    if (!inc)
        return;

    if (!inc->m_item_id.isEmpty()) {
        char typeId = inc->m_itemtype_id;
        if (!inc->m_itemtype_name.isEmpty())
            typeId = inc->m_itemtype_name.at(0).toUpper().toLatin1();

        if (const Item *item = itemFromBrickLinkId(typeId, inc->m_item_id)) {
            inc->m_item_id = item->id();
            inc->m_itemtype_id = item->itemTypeId();
            inc->m_itemtype_name.clear();
        } else if (!inc->m_item_id.startsWith("BL:")) {
            inc->m_item_id.prepend("BL:");
        }
    }
    if (inc->m_color_id != Color::InvalidId) {
        if (const Color *color = colorFromBrickLinkId(inc->m_color_id)) {
            inc->m_color_id = color->id();
        } else {
            // there is no "BL:" for numbers: rely on the name instead
            if (inc->m_color_name.isEmpty())
                inc->m_color_name = u"BrickLink #"_qs + QString::number(inc->m_color_id);
            inc->m_color_id = Color::InvalidId;
        }
    }
}

const Item *Core::item(const std::string &tids, const QByteArray &id) const
{
    for (const char &tid : tids) {
        auto needle = std::make_pair(tid, id);
        auto it = std::lower_bound(items().cbegin(), items().cend(), needle);
        if ((it != items().cend()) && (*it == needle))
            return &(*it);
    }
    return nullptr;
}

std::tuple<const Item *, const Color *> Core::partColorCode(uint id) const
{
    for (const auto &item : items()) {
        if (const auto *color = item.hasPCC(id))
            return std::make_tuple(&item, color);
    }
    return { nullptr, nullptr };
}

const Relationship *Core::relationship(uint id) const
{
    auto it = std::lower_bound(relationships().cbegin(), relationships().cend(), id);
    if ((it != relationships().cend()) && (it->id() == id))
        return &(*it);
    return nullptr;
}

const RelationshipMatch *Core::relationshipMatch(uint id) const
{
    auto it = std::lower_bound(relationshipMatches().cbegin(), relationshipMatches().cend(), id);
    if ((it != relationshipMatches().cend()) && (it->id() == id))
        return &(*it);
    return nullptr;
}

void Core::cancelTransfers()
{
#if !defined(BS_BACKEND)
    m_pictureCache->cancelAllPictureUpdates();
#endif

    if (m_transfer)
        m_transfer->abortAllJobs();
}

QByteArray Core::applyItemChangeLog(QByteArray itemTypeAndId, uint startAtChangelogId, const QDate &creationDate)
{
    uint changelogId = startAtChangelogId;
    bool foundChangelogEntry;

    constexpr bool dbg = false;
    //bool dbg = itemTypeAndId.startsWith("P72206");

    do {
        foundChangelogEntry = false;
        auto [lit, uit] = std::equal_range(itemChangelog().cbegin(), itemChangelog().cend(), itemTypeAndId);

        if (dbg)
            qDebug(LogResolver) << "SEARCH:" << itemTypeAndId << "has" << std::distance(lit, uit) << "changes";

        // apply strictly from older to newer, starting at 'startAtChangelogId' or 'creationTime'
        // in order to avoid infinite loops
        for (auto it = lit; it != uit; ++it) {
            if (dbg)
                qDebug(LogResolver) << "CHANGE:" << it->toItemTypeAndId() << it->id() << changelogId << it->date() << creationDate;

            if (changelogId) {
                if (it->id() <= changelogId)
                    continue;
                changelogId = it->id();
            } else {
                if (it->date() <= creationDate)
                    continue;
                changelogId = it->id();
            }
            qCInfo(LogResolver).noquote() << "item:" << itemTypeAndId << "->" << it->toItemTypeAndId();

            itemTypeAndId = it->toItemTypeAndId();
            foundChangelogEntry = true;
            break;
        }
    } while (foundChangelogEntry);

    return itemTypeAndId;
}

uint Core::applyColorChangeLog(uint colorId, uint startAtChangelogId, const QDate &creationDate)
{
    uint changelogId = startAtChangelogId;
    bool foundChangelogEntry;

    do {
        foundChangelogEntry = false;
        auto [lit, uit] = std::equal_range(colorChangelog().cbegin(), colorChangelog().cend(), colorId);

        // apply strictly from older to newer, starting at 'startAtChangelogId' or 'creationTime'
        // in order to avoid infinite loops
        for (auto it = lit; it != uit; ++it) {
            if (changelogId) {
                if (it->id() <= changelogId)
                    continue;
                changelogId = it->id();
            } else {
                if (it->date() <= creationDate)
                    continue;
                changelogId = it->id();
            }
            qCInfo(LogResolver) << "color:" << colorId << "->" << it->toColorId();

            colorId = it->toColorId();
            foundChangelogEntry = true;
            break;
        }
    } while (foundChangelogEntry);

    return colorId;
}

Core::ResolveResult Core::resolveIncomplete(Lot *lot, uint startAtChangelogId, const QDateTime &creationTime)
{
    // How to apply changelog entries:
    //  * if startAtChangelogId > 0, use it
    //  * else if creationTime is valid, use that
    //  * else do not apply the changelog at all

    Incomplete *inc = lot->isIncomplete();
    if (!inc)
        return ResolveResult::Direct;

    QByteArray itemTypeAndId = inc->m_itemtype_id + inc->m_item_id;
    if (!inc->m_itemtype_name.isEmpty())
        itemTypeAndId[0] = inc->m_itemtype_name.at(0).toUpper().toLatin1();
    QByteArray resolvedItemTypeAndId = itemTypeAndId;

    uint colorId = inc->m_color_id;
    uint resolvedColorId = colorId;

    bool tryToResolveItem = (itemTypeAndId.size() > 1) && itemTypeAndId.at(0);
    bool tryToResolveColor = (colorId != Color::InvalidId) || !inc->m_color_name.isEmpty();

    if (startAtChangelogId || creationTime.isValid()) {
        if (tryToResolveItem)
            resolvedItemTypeAndId = applyItemChangeLog(itemTypeAndId, startAtChangelogId, creationTime.date());
        if (tryToResolveColor)
            resolvedColorId = applyColorChangeLog(colorId, startAtChangelogId, creationTime.date());
    }

    const Item *item = nullptr;
    const Color *color = nullptr;

    if (tryToResolveItem && (resolvedItemTypeAndId.size() > 1))
        item = core()->item(resolvedItemTypeAndId.at(0), resolvedItemTypeAndId.mid(1));
    if (tryToResolveColor)
        color = core()->color(resolvedColorId);

    // try to find by name instead
    if (tryToResolveItem && !item && !inc->m_item_name.isEmpty()) {
        for (const Item &checkItem : core()->items()) {
            if (checkItem.name() == inc->m_item_name) {
                item = &checkItem;
                resolvedItemTypeAndId = item->itemTypeAndId();
                qCInfo(LogResolver).noquote() << "item:" << itemTypeAndId << "->"
                                              << resolvedItemTypeAndId << "[via name match]";
                break;
            }
        }
    }
    if (tryToResolveColor && !color && !inc->m_color_name.isEmpty()) {
        for (const Color &checkColor : core()->colors()) {
            if (checkColor.name() == inc->m_color_name) {
                color = &checkColor;
                resolvedColorId = color->id();
                qCInfo(LogResolver) << "color:" << colorId << "->" << resolvedColorId
                                    << "[via name match]";
                break;
            }
        }
    }

    // try to find by case insensitive id instead
    if (tryToResolveItem && !item && !inc->m_item_id.isLower()) {
        QByteArray checkLowerId = itemTypeAndId.mid(1).toLower();
        char checkType = itemTypeAndId.at(0);

        for (const Item &checkItem : core()->items()) {
            if ((checkItem.itemTypeId() == checkType) && (checkItem.id().toLower() == checkLowerId)) {
                item = &checkItem;
                resolvedItemTypeAndId = item->itemTypeAndId();
                qCInfo(LogResolver).noquote() << "item:" << itemTypeAndId << "->" << resolvedItemTypeAndId << "[via case insensitive id match]";
                break;
            }
        }
    }

    if (item)
        lot->setItem(item);
    if (color)
        lot->setColor(color);

    if ((tryToResolveItem && !lot->item()) || (tryToResolveColor && !lot->color())) {
        if (tryToResolveItem && !lot->item()) {
            qCWarning(LogResolver).noquote() << "item:" << inc->m_item_id << "/" << inc->m_item_name << "[failed]";
        } else {
            inc->m_item_id.clear();
            inc->m_item_name.clear();
            inc->m_itemtype_id = ItemType::InvalidId;
            inc->m_itemtype_name.clear();
            inc->m_category_id = Category::InvalidId;
            inc->m_category_name.clear();
        }
        if (tryToResolveColor && !lot->color()) {
            qCWarning(LogResolver) << "color:" << inc->m_color_id << "[failed]";
        } else {
            inc->m_color_id = Color::InvalidId;
            inc->m_color_name.clear();
        }
        return ResolveResult::Fail;

    } else if ((resolvedItemTypeAndId != itemTypeAndId) || (resolvedColorId != colorId)) {
        lot->setIncomplete(nullptr);
        return ResolveResult::ChangeLog;
    } else {
        lot->setIncomplete(nullptr);
        return ResolveResult::Direct;
    }
}

const QSet<ApiQuirk> Core::knownApiQuirks()
{
    static const QSet<ApiQuirk> known {
        ApiQuirk::OrderQtyHasComma,
        ApiQuirk::OrderXmlHasUnescapedFields,
        ApiQuirk::InventoryCommentsAreDoubleEscaped,
        ApiQuirk::InventoryRemarksAreDoubleEscaped,
//        ApiQuirk::PasswordLimitedTo15Characters,
        ApiQuirk::CatalogDownloadEntitiesAreDoubleEscaped,
    };
    return known;
}

QString Core::apiQuirkDescription(ApiQuirk apiQuirk)
{
    QMetaEnum me = BrickLink::staticMetaObject.enumerator(BrickLink::staticMetaObject.indexOfEnumerator("ApiQuirk"));
    return QString::fromLatin1(me.valueToKey(static_cast<int>(apiQuirk)));
}

bool Core::isApiQuirkActive(ApiQuirk apiQuirk)
{
    return m_database->m_apiQuirks.contains(apiQuirk);
}

QSet<ApiQuirk> Core::activeApiQuirks() const
{
    return m_database->m_apiQuirks;
}

void Core::setActiveApiQuirks(const QSet<ApiQuirk> &apiQuirks)
{
    m_database->m_apiQuirks = apiQuirks;
}

QSize Core::standardPictureSize() const
{
    return QSize { 80, 60 };
}

} // namespace BrickLink

#include "moc_core.cpp"

