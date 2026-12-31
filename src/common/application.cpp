// Copyright (C) 2004-2026 Robert Griebl
// SPDX-License-Identifier: GPL-3.0-only

#include <QtCore/QFileInfo>
#include <QtCore/QEvent>
#include <QtCore/QTranslator>
#include <QtCore/QSysInfo>
#include <QtCore/QStringBuilder>
#include <QtCore/QTimer>
#include <QtCore/QDirIterator>
#include <QtCore/QLoggingCategory>
#include <QtCore/QMutexLocker>
#include <QtCore/QStandardPaths>
#include <QtNetwork/QNetworkProxyFactory>
#include <QtGui/QGuiApplication>
#include <QtGui/QFont>
#include <QtGui/QPalette>
#include <QtGui/QFileOpenEvent>
#include <QtGui/QPixmapCache>
#include <QtGui/QImageReader>
#include <QtGui/QImageWriter>
#include <QtGui/QDesktopServices>
#include <QtGui/QWindow>
#include <QtNetwork/QSslSocket>
#include <QtNetwork/QNetworkInformation>
#include <QtQml/QQmlApplicationEngine>
#include <QtQml/QQmlExtensionPlugin>
#include <QtSvg>  // because deployment sometimes just forgets to include this lib otherwise
#if defined(BS_MOBILE)
#  include <QtQuickControls2Impl/private/qquickiconimage_p.h>
#endif

#include <QCoro/QCoroSignal>
#include <memory>

#include "bricklink/brickowlapi.h"
#include "bricklink/core.h"
#include "bricklink/store.h"
#include "bricklink/wantedlist.h"
#include "common/actionmanager.h"
#include "common/application.h"
#include "common/checkforupdates.h"
#include "common/config.h"
#include "common/document.h"
#include "common/documentio.h"
#include "common/documentlist.h"
#include "common/onlinestate.h"
#include "common/recentfiles.h"
#include "common/uihelpers.h"
#include "common/qmlapi.h"
#include "common/currency.h"
#include "common/eventfilter.h"
#include "utility/appstatistics.h"
#include "utility/exception.h"
#include "common/systeminfo.h"
#include "utility/transfer.h"
#include "utility/utility.h"
#include "common/undo.h"
#include "common/sentryinterface.h"
#include "scanner/core.h"
#include "version.h"

#if defined(Q_OS_ANDROID)
#  include <dlfcn.h>
#  include <cstdlib>
#endif

#if defined(Q_OS_UNIX) || defined(Q_CC_MINGW)
#  define HAS_CXXABI 1
#  include <cxxabi.h>
#endif
#if defined(Q_OS_MACOS)
extern bool macDecodeNSException();
#endif

using namespace std::chrono_literals;

Q_LOGGING_CATEGORY(LogQml, "qml")


Application *Application::s_inst = nullptr;
std::unique_ptr<SentryInterface> Application::s_sentryInterface;


Application::Application(int &argc, char **argv)
    : QObject()
{
    Q_UNUSED(argc)
    Q_UNUSED(argv)

#if (defined(Q_OS_MACOS) || defined(Q_OS_IOS)) && (QT_VERSION < QT_VERSION_CHECK(6, 5, 2))
    // the System locale on macOS is ~1000 times slower than the built-in ones for toString()
    QString sysLocaleName = QLocale::system().name();
    QLocale::setDefault(QLocale(sysLocaleName));
    qInfo() << "Enabled workaround for slow macOS system locale. System:" << sysLocaleName << ", mapped to:" << QLocale().name();
#endif

    s_inst = this;

    QCoreApplication::setApplicationName(u"" BRICKSTORE_NAME ""_qs);
    QCoreApplication::setApplicationVersion(u"" BRICKSTORE_VERSION ""_qs);
    QGuiApplication::setApplicationDisplayName(QCoreApplication::applicationName());

//    QDirIterator dit(u":/"_qs, QDirIterator::Subdirectories);
//    while (dit.hasNext())
//        qWarning() << dit.next();
}

void Application::init()
{
    new EventFilter(qApp, { QEvent::FileOpen }, [this](QObject *, QEvent *e) {
        auto foe = static_cast<QFileOpenEvent *>(e);
        QUrl url = foe->url();

        if (m_canEmitOpenDocuments) {
            if (url.isLocalFile())
                emit openDocument(url.toLocalFile());
            else if (url.isValid()) // e.g. Android content:// urls
                emit openDocument(url.toString());
            else if (!foe->file().isEmpty())
                emit openDocument(foe->file());
        } else {
            m_queuedDocuments.append(url);
        }
        return EventFilter::StopEventProcessing;
    });
    new EventFilter(qApp, { QEvent::LanguageChange }, [this](QObject *, QEvent *) {
        emit languageChanged();
        return EventFilter::ContinueEventProcessing;
    });

    setupTerminateHandler();
    setupLogging();
    setupSentry();

    QNetworkProxyFactory::setUseSystemConfiguration(true);

    // the Brick Owl API terms require a User-Agent that is unique to the tool
    Transfer::setDefaultUserAgent(u"BrickOwlNest/" + QCoreApplication::applicationVersion()
                                  + u" (" + QSysInfo::prettyProductName() + u')');

#if defined(Q_CC_MSVC)
    // std::set_terminate is a per-thread setting on Windows
    Transfer::setInitFunction([]() { Application::setupTerminateHandler(); });
#endif

    // initialize config & resource
    (void) Config::inst()->upgrade(BRICKSTORE_MAJOR, BRICKSTORE_MINOR, BRICKSTORE_PATCH);
    checkSentryConsent();

    // the key from the settings, or else from the BRICKOWL_API_KEY environment variable (e.g.
    // for automated tests, like the catalog builder)
    static const auto apiKey = []() {
        QString key = Config::inst()->brickOwlApiKey();
        if (key.isEmpty())
            key = qEnvironmentVariable("BRICKOWL_API_KEY");
        return key;
    };
    BrickLink::BrickOwlApi::inst()->setApiKey(apiKey());

    BrickLink::setDefaultUsedGrade(BrickLink::SubCondition(Config::inst()->defaultUsedGrade()));
    connect(Config::inst(), &Config::defaultUsedGradeChanged, this, [](int grade) {
        BrickLink::setDefaultUsedGrade(BrickLink::SubCondition(grade));
    });
    connect(Config::inst(), &Config::brickOwlApiKeyChanged, BrickLink::BrickOwlApi::inst(), []() {
        BrickLink::BrickOwlApi::inst()->setApiKey(apiKey());
    });

    QIcon::setThemeSearchPaths(QStringList { u":/assets/icons"_qs } + QIcon::themeSearchPaths());
    QIcon::setFallbackThemeName(QIcon::themeName());

    (void) OnlineState::inst();
    (void) Currency::inst();
    (void) SystemInfo::inst();
    (void) RecentFiles::inst();
    (void) CheckForUpdates::inst();
    (void) AppStatistics::inst();

    CheckForUpdates::Mode updateMode = CheckForUpdates::Mode::NotifyBeforeUpdate;
#if defined(BS_MOBILE)
    bool sideLoaded = false;
#  if defined(Q_OS_ANDROID)
    sideLoaded = Utility::Android::isSideLoaded();
    qInfo() << "Android app is side-loaded:" << sideLoaded;
#  endif
    if (!sideLoaded)
        updateMode = CheckForUpdates::Mode::NotifyAfterUpdate;
#elif defined(Q_OS_WINDOWS)
    bool packaged = Utility::Windows::isPackaged();
    qInfo() << "Windows app is MSIX packaged:" << packaged;
    if (packaged)
        updateMode = CheckForUpdates::Mode::NotifyAfterUpdate;
#endif
    CheckForUpdates::inst()->initialize(gitHubUrl(), updateMode);

    connect(RecentFiles::inst(), &RecentFiles::openDocument,
            this, &Application::openDocument);
    connect(this, &Application::openDocument,
            this, &Document::load);

    updateTranslations();
    connect(Config::inst(), &Config::languageChanged,
            Application::inst(), &Application::updateTranslations);

    // sanity check - we might run into endless update loops later on if one of these is missing
    const auto readFmts = QImageReader::supportedImageFormats();
    const auto writeFmts = QImageWriter::supportedImageFormats();
    if (!readFmts.contains("png") || !readFmts.contains("jpg") || !readFmts.contains("gif")
            || !readFmts.contains("webp") || !writeFmts.contains("webp")) {
        m_startupErrors << tr("Your installation is broken: image format plugins are missing!");
    }

    try {
        initBrickLink();
    } catch (const Exception &e) {
        m_startupErrors << tr("Could not initialize the Brick Owl catalog:") + u' ' + e.errorString();
    }

    if (QGuiApplication::queryKeyboardModifiers() & Qt::ShiftModifier) {
        // clean start:
        //  - remove the database
        //  - clear the last open documents
        //  - clear the auto-saves
        BrickLink::Database::remove();
        Document::processAutosaves(Document::AutosaveAction::Delete);
        Config::inst()->remove(u"MainWindow/LastSessionDocuments"_qs);
    }

    try {
        BrickLink::core()->database()->read();
        // hack to make sure the PriceGuideCache gets the API key
        emit BrickLink::core()->database()->updateFinished(true, { });
    } catch (const Exception &e) {
        // this is not a critical error and expected on the first run, but log it anyway
        qWarning() << "Could not load the local catalog:" << e.errorString();
    }


    m_undoGroup = new UndoGroup(this);

    auto *am = ActionManager::inst();
    connect(this, &Application::languageChanged,
            am, &ActionManager::retranslate);
    am->retranslate();

    qInfo() << "Network:";
    qInfo() << "  TLS backend:" << QSslSocket::activeBackend();
    qInfo() << "  Reachability backend:" << (QNetworkInformation::instance()
                                             ? QNetworkInformation::instance()->backendName()
                                            : u"(none)"_qs);

    qInfo() << "UI:";
    qInfo() << "  Device pixel ratio:" << qApp->devicePixelRatio()
            << "/" << QGuiApplication::highDpiScaleFactorRoundingPolicy();
    const auto screenSize = QGuiApplication::primaryScreen()->size();
    const auto screenMMSize = QGuiApplication::primaryScreen()->physicalSize();
    qInfo() << "  Screen size in pix:" << screenSize.width() << "x" << screenSize.height();
    qInfo() << "  Screen size in mm :" << screenMMSize.width() << "x" << screenMMSize.height();

    setupQml();
}

void Application::afterInit()
{
    if (m_quitAfterInit) {
        // we cannot call quit directly, since there is no event loop to quit from...
        QMetaObject::invokeMethod(this, &QCoreApplication::quit, Qt::QueuedConnection);
        return;
    }
    if (!m_startupErrors.isEmpty()) {
        QCoro::waitFor(UIHelpers::critical(m_startupErrors.join(u"\n\n")));

        // we cannot call quit directly, since there is no event loop to quit from...
        QMetaObject::invokeMethod(this, &QCoreApplication::quit, Qt::QueuedConnection);
        return;
    }
    if (!m_startupMessages.isEmpty()) {
        QCoro::waitFor(UIHelpers::information(m_startupMessages.join(u"\n\n")));
    }

    ActionManager::ActionTable applicationActionTable = {
        { "document_new", [](bool) { Document::create(); } },
        { "document_open", [](bool) { Document::load(); } },
        { "document_import_bl_xml", [](bool) { DocumentIO::importBrickLinkXML(); } },
        { "document_import_ldraw_model", [](bool) { DocumentIO::importLDrawModel(); } },
        { "document_import_bl_store_inv", [this](bool) -> QCoro::Task<> {
              if (!co_await checkBrickOwlApiKey())
                  co_return;

              auto store = BrickLink::core()->store();
              if (store->updateStatus() == BrickLink::UpdateStatus::Updating)
                  co_return;  // no caching right now

              bool success = co_await UIHelpers::progressDialog(tr("Import Brick Owl Store"),
                                                                tr("Downloading your Brick Owl store inventory"),
                                                                store,
                                                                &BrickLink::Store::updateProgress,
                                                                &BrickLink::Store::updateFinished,
                                                                &BrickLink::Store::startUpdate,
                                                                &BrickLink::Store::cancelUpdate);

              if (success && store->isValid())
                  DocumentIO::importBrickLinkStore(store);
          } },
        { "view_show_input_errors", [](bool b) {
              Config::inst()->setShowInputErrors(b);
              ActionManager::inst()->qAction("view_goto_next_input_error")->setEnabled(b);
          } },
        { "view_show_diff_indicators", [](bool b) {
              Config::inst()->setShowDifferenceIndicators(b);
              ActionManager::inst()->qAction("view_goto_next_diff")->setEnabled(b);
          } },
        { "configure", [this](bool) { emit showSettings(); } },
        { "developer_console", [this](bool) { emit showDeveloperConsole(); } },
        { "help_reportbug", [](bool) {
              QString url = u"https://" + Application::inst()->gitHubUrl() + u"/issues/new?template=bug_report.md";
              openUrl(url);
          } },
        { "update_app", [this](bool) -> QCoro::Task<> {
              const QUrl url = BrickLink::core()->database()->appUpdateUrl();
              if (url.isEmpty())
                  co_await showAppUpdateRequired();
              else
                  openUrl(url);
          } },
        { "help_brickowl", [](bool) {
              openUrl(QUrl(u"https://www.brickowl.com"_qs));
          } },
        { "help_releasenotes", [](bool) {
              QString url = u"https://" + Application::inst()->gitHubUrl() + u"/releases";
              openUrl(url);
          } },
    };

    ActionManager::inst()->connectActionTable(applicationActionTable);

    connect(DocumentList::inst(), &DocumentList::documentCreated,
            this, [this](Document *document) {
        m_undoGroup->addStack(document->model()->undoStack());
    });

    connect(Currency::inst(), &Currency::updateRatesFailed,
            this, [](const QString &errorString) {
        UIHelpers::toast(errorString);
    });

    auto *currencyUpdateTimer = new QTimer(this);
    currencyUpdateTimer->start(4h);
    currencyUpdateTimer->callOnTimeout(Currency::inst(),
                                       []() { Currency::inst()->updateRates(true /*silent*/); });

    Scanner::Core::inst();

    // Check in with Brick Owl once a day while the app is open, even if it runs for days: the
    // server counts how many people use the app, and can tell old versions to update. This never
    // downloads or loads a catalog, so it can't disturb the documents that are open.
    auto *catalogCheckTimer = new QTimer(this);
    catalogCheckTimer->start(24h);
    catalogCheckTimer->callOnTimeout(this, []() {
        if (OnlineState::inst()->isOnline())
            BrickLink::core()->database()->checkIn();
    });

    auto delayedInit = [this]() {
        // Brick Owl only allows a few of these requests per day: starting the app often must not
        // use them all up, because without any left a missing catalog can't be downloaded
        const auto *db = BrickLink::core()->database();
        if ((!db->isValid() || (db->isUpdateNeeded() && !db->wasCheckedWithin(4h)))
                && OnlineState::inst()->isOnline()) {
            if (!QCoro::waitFor(updateDatabase())) {
                if (!BrickLink::core()->database()->isValid())
                    QCoro::waitFor(UIHelpers::warning(tr("Could not load the Brick Owl catalog files.<br /><br />The program is not functional without these files.")));
            }
        } else if (db->isValid() && !db->wasCheckedWithin(20h) && OnlineState::inst()->isOnline()) {
            // the catalog isn't due for an update: just check in
            BrickLink::core()->database()->checkIn();
        }
        if (BrickLink::core()->database()->isValid()) {
            openQueuedDocuments();
            QMetaObject::invokeMethod(this, [this]() { restoreLastSession(); }, Qt::QueuedConnection);
        }

        Currency::inst()->updateRates();
    };

    if (OnlineState::inst()->isOnline()) {
        delayedInit();
    } else {
        qInfo() << "Delaying initialization until online";
        QMetaObject::invokeMethod(this, [this, delayedInit]() {
                if (OnlineState::inst()->isOnline()) {
                    delayedInit();
                } else {
                    qInfo() << "Delaying initialization even more until online";
                    QTimer::singleShot(100ms, this, delayedInit);
                }
            }, Qt::QueuedConnection);
    }
}

int Application::exec()
{
    return QGuiApplication::exec();
}

QCoro::Task<> Application::restoreLastSession()
{
    bool autosavesRestored = false;
    int restorable = Document::restorableAutosaves();
    if (restorable > 0) {
        bool b = (co_await UIHelpers::question(tr("It seems like Brick Owl Nest crashed while %n document(s) had unsaved modifications.", nullptr, restorable)
                                               + u"<br><br>" + tr("Should these documents be restored from their last available auto-save state?"),
                                               UIHelpers::Yes | UIHelpers::No, UIHelpers::Yes, tr("Restore Documents"))
                  == UIHelpers::Yes);

        int restoredCount = Document::processAutosaves(b ? Document::AutosaveAction::Restore
                                                         : Document::AutosaveAction::Delete);
        autosavesRestored = (restoredCount > 0);
    }

    if (!autosavesRestored) {
        if (Config::inst()->restoreLastSession()) {
            const auto files = Config::inst()->value(u"MainWindow/LastSessionDocuments"_qs).toStringList();
            for (const auto &file : files)
                Document::load(file);
        }
    }
}

void Application::mimeClipboardClear()
{
    QGuiApplication::clipboard()->clear();
#if defined(BS_MOBILE)
    m_clipboardMimeData.reset();
#endif
}

const QMimeData *Application::mimeClipboardGet() const
{
#if defined(BS_MOBILE)
    return m_clipboardMimeData.get();
#else
    return QGuiApplication::clipboard()->mimeData();
#endif
}

void Application::mimeClipboardSet(QMimeData *data)
{
#if defined(BS_MOBILE)
    mimeClipboardClear();
    if (!data)
        return;
    if (data->hasText())
        QGuiApplication::clipboard()->setText(data->text());
    m_clipboardMimeData.reset(data);
#else
    QGuiApplication::clipboard()->setMimeData(data);
#endif
}

QCoro::Task<bool> Application::closeAllDocuments()
{
    const auto docs = DocumentList::inst()->documents();

    for (const auto doc : docs) {
        if (doc->model()->isModified()) {
            // bring a View of the doc to the front, preferably in the active ViewPane

            emit doc->requestActivation();
        }
        if (!co_await doc->requestClose())
            co_return false;
    }
    co_return true;
}

Application::~Application()
{
    delete CheckForUpdates::inst();
    delete BrickLink::core();
    // the cache worker threads report into AppStatistics while draining their queues, and inst()
    // would recreate the singleton from the wrong thread: destroy it after everything using it
    delete AppStatistics::inst();
    delete SystemInfo::inst();
    delete Currency::inst();
//    delete DocumentList::inst();
    delete Config::inst();

    if (m_defaultMessageHandler)
        qInstallMessageHandler(m_defaultMessageHandler);

    s_inst = nullptr;

#if defined(Q_OS_ANDROID)
    // ~QGuiApplication destroys QPlatformMediaIntegration, whose Android backend blocks in
    // QtCameraAvailabilityListener.cleanup() on a job posted to the UI thread. If Android started
    // the teardown, that thread is parked in terminateQtNativeApplication() waiting for us to exit,
    // so both sides wait forever and Android kills the app with an ANR (Sentry BRICKSTORE-322).
    // Skipping the teardown costs nothing: it only frees memory and destroys the platform plugin in
    // a process that is being killed either way, and main() has already joined the global thread
    // pool. _Exit() and not exit(), because the scene graph render thread is still running.
    // Gate this on QT_VERSION once the Qt-side fix has landed.
    shutdownSentry();
    std::_Exit(0);
#endif

    delete m_app;

    shutdownSentry();
}

QString Application::buildNumber() const
{
    return u"" BRICKSTORE_BUILD_NUMBER ""_qs;
}

QString Application::applicationUrl() const
{
    return u"" BRICKSTORE_URL ""_qs;
}

QString Application::gitHubUrl() const
{
    return u"" BRICKSTORE_GITHUB_URL ""_qs;
}

QString Application::gitHubPagesUrl() const
{
    const QStringList sections = QString::fromLatin1(BRICKSTORE_GITHUB_URL).split(u'/');
    Q_ASSERT(sections.count() == 3);
    return sections[1] + u".github.io/" + sections[2];
}

void Application::openUrl(const QUrl &url)
{
    // decouple from the UI, necessary on iOS
    QMetaObject::invokeMethod(qApp, [=]() { QDesktopServices::openUrl(url); }, Qt::QueuedConnection);
}

QCoro::Task<bool> Application::checkBrickOwlApiKey()
{
    if (BrickLink::BrickOwlApi::inst()->hasApiKey())
        co_return true;

    if (co_await UIHelpers::question(tr("Brick Owl Nest needs your Brick Owl API key for this.<br /><br />Do you want to change the settings now?")
                                     ) == UIHelpers::Yes) {
        emit showSettings(u"bricklink"_qs);
    }
    co_return false;
}

QCoro::Task<bool> Application::updateDatabase()
{
    if (BrickLink::core()->database()->updateStatus() == BrickLink::UpdateStatus::Updating)
        co_return false;

    //TODO: block UI here

    QStringList files = DocumentList::inst()->allFiles();

    if (co_await closeAllDocuments()) {
        if (DocumentList::inst()->count())
            co_await qCoro(DocumentList::inst(), &DocumentList::lastDocumentClosed);

        if (DocumentList::inst()->count())
            co_return false;

        bool success = co_await UIHelpers::progressDialog(tr("Update Database"),
                                                          tr("Updating the Brick Owl catalog"),
                                                          BrickLink::core()->database(),
                                                          &BrickLink::Database::updateProgress,
                                                          &BrickLink::Database::updateFinished,
                                                          qOverload<>(&BrickLink::Database::startUpdate),
                                                          &BrickLink::Database::cancelUpdate);
        for (const auto &file : std::as_const(files))
            Document::load(file);

        if (BrickLink::core()->database()->isAppUpdateRequired())
            co_await showAppUpdateRequired();

        co_return success;
    }
    co_return false;
}

QCoro::Task<> Application::showAppUpdateRequired()
{
    const auto *db = BrickLink::core()->database();
    if (!db->isAppUpdateRequired())
        co_return;

    QString text = u"<b>" + tr("Brick Owl Nest needs to be updated") + u"</b><br><br>"
            + db->appUpdateMessage().toHtmlEscaped();
    const QUrl url = db->appUpdateUrl();

    if (url.isEmpty()) {
        co_await UIHelpers::information(text);
    } else {
        text += u"<br><br>" + tr("Do you want to open the update page now?");
        if (co_await UIHelpers::question(text, UIHelpers::Yes | UIHelpers::No, UIHelpers::Yes)
                == UIHelpers::Yes) {
            openUrl(url);
        }
    }
}

UndoGroup *Application::undoGroup()
{
    return m_undoGroup;
}

QQmlApplicationEngine *Application::qmlEngine()
{
    return m_engine;
}

QWindow *Application::mainWindow()
{
    return m_mainWindow.get();
}

void Application::setMainWindow(QWindow *newWindow)
{
    if (m_mainWindow != newWindow) {
        m_mainWindow = newWindow;
        emit mainWindowChanged(newWindow);
    }
}

void Application::raise()
{
    if (m_mainWindow) {
        if (m_mainWindow->windowState() == Qt::WindowMinimized)
            m_mainWindow->setWindowStates(m_mainWindow->windowStates() & ~Qt::WindowMinimized);
        m_mainWindow->raise();
        if (!m_mainWindow->isActive())
            m_mainWindow->requestActivate();
    }
}

void Application::setupTerminateHandler()
{
    std::set_terminate([]() {
        char buffer [1024];

        std::exception_ptr e = std::current_exception();

        if (e) {
            const char *typeName = nullptr;
#if defined(HAS_CXXABI) && !defined(Q_OS_WASM)
            static size_t demangleBufferSize = 768;
            static char *demangleBuffer = static_cast<char *>(malloc(demangleBufferSize));

            if (auto type = abi::__cxa_current_exception_type()) {
                typeName = type->name();
                if (typeName) {
                    int status = 0;
                    demangleBuffer = abi::__cxa_demangle(typeName, demangleBuffer, &demangleBufferSize, &status);
                    if (status == 0 && *demangleBuffer)
                        typeName = demangleBuffer;
                }
            }
#endif
#if defined(Q_OS_MACOS)
            if (typeName && (strcmp(typeName, "NSException") == 0)) {
                // we cannot get the reason from the C++ side, so have to get it via Obj-C
                macDecodeNSException();
                abort();
            }
#endif
            try {
                std::rethrow_exception(e);
            } catch (const std::exception &exc) {
                snprintf(buffer, sizeof(buffer), "uncaught exception of type %s (%s)", typeName ? typeName : typeid(exc).name(), exc.what());
            } catch (const std::exception *exc) {
                snprintf(buffer, sizeof(buffer), "uncaught exception of type %s (%s)", typeName ? typeName : typeid(exc).name(), exc->what());
            } catch (const char *exc) {
                snprintf(buffer, sizeof(buffer), "uncaught exception of type 'const char *' (%s)", exc);
            } catch (...) {
                snprintf(buffer, sizeof(buffer), "uncaught exception of type %s", typeName ? typeName : "<unknown type>");
            }
        } else {
            snprintf(buffer, sizeof(buffer), "terminate was called although no exception was thrown");
        }
        qWarning().noquote() << buffer;
        abort();
    });
}

void Application::openQueuedDocuments()
{
    m_canEmitOpenDocuments = true;

    for (const auto &f : std::as_const(m_queuedDocuments))
        QCoreApplication::postEvent(qApp, new QFileOpenEvent(f), Qt::LowEventPriority);
    m_queuedDocuments.clear();
}

void Application::updateTranslations()
{
    QString language = Config::inst()->language();
    if (language.isEmpty())
        return;

    QString i18n = u":/translations"_qs;

    static bool once = false; // always load English
    if (!once) {
        auto transQt = new QTranslator(this);
        if (transQt->load(u"qtbase_en"_qs, i18n))
            QCoreApplication::installTranslator(transQt);

        auto transBrickStore = new QTranslator(this);
        if (transBrickStore->load(u"brickstore_en"_qs, i18n))
            QCoreApplication::installTranslator(transBrickStore);
        once = true;
    }

    m_trans_qt = std::make_unique<QTranslator>();
    m_trans_brickstore = std::make_unique<QTranslator>();

    if (language != u"en") {
        if (m_trans_qt->load(u"qtbase_"_qs + language, i18n))
            QCoreApplication::installTranslator(m_trans_qt.get());
    }
    if ((language != u"en") || (!m_translationOverride.isEmpty())) {
        QString translationFile = u"brickstore_"_qs + language;
        QString translationDir = i18n;

        QFileInfo qm(m_translationOverride);
        if (qm.isReadable()) {
            translationFile = qm.fileName();
            translationDir = qm.absolutePath();
        }

        if (m_trans_brickstore->load(translationFile, translationDir))
            QCoreApplication::installTranslator(m_trans_brickstore.get());
    }
}

QVariantMap Application::about() const
{
    QString header = uR"(<p style="line-height: 150%;">)"_qs
            + uR"(<span style="font-size: large"><b>)" BRICKSTORE_NAME "</b></span><br>"
            + u"<b>" + tr("Version %1 (build: %2)").arg(BRICKSTORE_VERSION u"", BRICKSTORE_BUILD_NUMBER u"")
            + u"</b><br>"
            + tr("Copyright &copy; %1").arg(BRICKSTORE_COPYRIGHT u"") + u"<br>"
            + tr("Visit %1").arg(uR"(<a href="https://)" BRICKSTORE_URL R"(">)" BRICKSTORE_URL R"(</a>)")
            + u"<br>" + uR"(<a href="https://www.brickowl.com/help/privacy">)" + tr("Privacy policy") + u"</a>"
            + u"</p>";

    auto gplLink = uR"(<a href="https://www.gnu.org/licenses/gpl-3.0.html">GNU GPL version 3</a>)";
    auto sourceLink = uR"(<a href="https://)" u"" BRICKSTORE_GITHUB_URL uR"(">GitHub</a>)";
    auto trademarkLink = uR"(<a href="https://www.brickowl.com">www.brickowl.com</a>)";

    auto upstreamLink = uR"(<a href="https://)" u"" BRICKSTORE_UPSTREAM_GITHUB_URL uR"(">BrickStore</a>)";
    auto gpl = tr("%1 is free software licensed under the %2.").arg(u"" BRICKSTORE_NAME ""_qs, gplLink);
    auto upstream = tr("It is based on %1 by Robert Griebl.").arg(upstreamLink);
    auto source = tr("The source code is available on %1.").arg(sourceLink);
    auto trademark = tr("All catalog data is provided by %1. LEGO is a trademark of the LEGO Group, which does not sponsor, authorize or endorse this software. All other trademarks are the property of their respective owners.").arg(trademarkLink);
    QString license = u"<b>" + tr("License") + uR"(</b><div style="margin-left: 10px"><p>)"
            + gpl + u"<br>" + upstream + u"<br>" + source + u"</p><p>" + trademark + u"</p></div>";

    QString translators;
    const QString transRow = uR"(<tr><td>%1</td><td width="2em">&nbsp;</td><td>%2 <a href="mailto:%3">%4</a></td></tr>)"_qs;
    const auto translations = Config::inst()->translations();
    for (const Config::Translation &trans : translations) {
        if ((trans.language != u"en") && !trans.author.isEmpty()) {
            QString langname = trans.localName;
            translators = translators + transRow.arg(langname, trans.author, trans.authorEmail, trans.authorEmail);
        }
    }
    translators = u"<b>" + tr("Translators") + uR"(</b><div style="margin-left: 10px">)"
            + uR"(<p><table border="0">)" + translators + uR"(</p></table>)" + u"</div>";

    return QVariantMap {
        { u"header"_qs, header },
        { u"license"_qs, license },
        { u"translators"_qs, translators },
    };
}

void Application::setupSentry()
{
    const char *dsn = BRICKSTORE_SENTRY_DSN;
    const char *release = "brick-owl-nest@" BRICKSTORE_BUILD_NUMBER;
    constexpr bool debug = false;
    constexpr bool userConsentRequired = true;

    s_sentryInterface = std::make_unique<SentryInterface>(dsn, release);
    s_sentryInterface->setDebug(debug);
    s_sentryInterface->setUserConsentRequired(userConsentRequired);
    // builds made on GitHub have a build number, local ones are "custom"
    s_sentryInterface->setEnvironment(qstrcmp(BRICKSTORE_BUILD_NUMBER, "custom") == 0
                                      ? "development" : "production");

    if (s_sentryInterface->init()) {
        auto sysInfo = SystemInfo::inst()->asMap();
        for (auto it = sysInfo.cbegin(); it != sysInfo.cend(); ++it) {
            if (!it.key().startsWith(u"os.") || (it.key() == u"os.productname"))
                s_sentryInterface->setTag(it.key().toUtf8(), it.value().toString().toUtf8());
        }
        s_sentryInterface->setTag("language", Config::inst()->language().toUtf8());
    }
}

void Application::shutdownSentry()
{
    if (s_sentryInterface)
        s_sentryInterface->close();
}

void Application::checkSentryConsent()
{
    auto check = []() {
        if (!s_sentryInterface)
            return;

        switch (Config::inst()->sentryConsent()) {
        case Config::SentryConsent::Unknown:
            s_sentryInterface->userConsentReset();
            break;
        case Config::SentryConsent::Given:
            s_sentryInterface->userConsentGive();
            break;
        case Config::SentryConsent::Revoked:
            s_sentryInterface->userConsentRevoke();
            break;
        }
    };
    connect(Config::inst(), &Config::sentryConsentChanged, check);
    check();
}

void Application::addSentryBreadcrumb(QtMsgType msgType, const QMessageLogContext &msgCtx, const QString &msg)
{
    // Log messages can contain file names (and with them the user's name), items from the user's
    // documents, or answers from servers: a crash report only gets the place in the source code
    // that logged a message, but never its text.
    Q_UNUSED(msg)
    if (s_sentryInterface) {
        const QByteArray path(msgCtx.file);
        const QString file = QString::fromLatin1(path.mid(std::max(path.lastIndexOf('/'), path.lastIndexOf('\\')) + 1));
        s_sentryInterface->addBreadcrumb(msgType, msgCtx, file.isEmpty()
                                         ? u"(log message)"_qs
                                         : file + u':' + QString::number(msgCtx.line));
    }
}

void Application::setupLogging()
{
    qSetMessagePattern(u"%{if-category}%{category}: %{endif}%{message}%{if-warning} (at %{file}, %{line})%{endif}"_qs);

    m_defaultLoggingFilter = QLoggingCategory::installFilter([](QLoggingCategory *lc) {
        if (qstrcmp(lc->categoryName(), "qt.qml.typeregistration") == 0) {
            // suppress the "value types have to be lower case" typeregistration warnings
            lc->setEnabled(QtWarningMsg, false);
        } else if (qstrcmp(lc->categoryName(), "qt.gui.imageio") == 0) {
            // suppress the "incorrect color profile" messages from libpng
            lc->setEnabled(QtInfoMsg, false);
        } else if (s_inst && s_inst->m_defaultLoggingFilter) {
            s_inst->m_defaultLoggingFilter(lc);
        }
    });

    auto messageHandler = [](QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
    {
#if defined(Q_OS_IOS)
        // suppress this annoying uncategorized warning
        if ((type == QtWarningMsg) && msg.startsWith(u"stale focus object"))
            return;
#endif
        if (!s_inst)
            return;

        if (s_inst && s_inst->m_defaultMessageHandler)
            (*s_inst->m_defaultMessageHandler)(type, ctx, msg);

        addSentryBreadcrumb(type, ctx, msg);

        try {
            // we may not be in the main thread here, but even if we are, we could be recursing

            QMutexLocker locker(&s_inst->m_loggingMutex);
            s_inst->m_loggingMessages.emplace_back(type, QString::fromLatin1(ctx.category),
                                                   QString::fromLatin1(ctx.file), ctx.line, msg);
            locker.unlock();

            if (s_inst->m_uiMessageHandler) {
                // can't start a timer from another thread
                QMetaObject::invokeMethod(s_inst, []() {
                    if (s_inst && !s_inst->m_loggingTimer.isActive())
                        s_inst->m_loggingTimer.start();
                }, Qt::QueuedConnection);
            }
        } catch (const std::bad_alloc &) {
            // swallow bad-allocs and hope for sentry to log something useful
        }
    };

    s_inst->m_loggingTimer.setInterval(100ms);
    s_inst->m_loggingTimer.setSingleShot(true);

    connect(&s_inst->m_loggingTimer, &QTimer::timeout, s_inst, []() {
        if (!s_inst->m_uiMessageHandler)
            return;

        QMutexLocker locker(&s_inst->m_loggingMutex);
        if (s_inst->m_loggingMessages.isEmpty())
            return;
        auto messages = s_inst->m_loggingMessages.mid(0, 100); // don't overload the UI
        s_inst->m_loggingMessages.remove(0, messages.size());
        bool restartTimer = !s_inst->m_loggingMessages.isEmpty();
        locker.unlock();

        for (const auto &lm : std::as_const(messages))
            s_inst->m_uiMessageHandler(lm);

        if (restartTimer)
            s_inst->m_loggingTimer.start();

    });

    m_defaultMessageHandler = qInstallMessageHandler(messageHandler);
}

void Application::setUILoggingHandler(UIMessageHandler callback)
{
    m_uiMessageHandler = callback;
}

void Application::setIconTheme(Theme theme)
{
    QPixmapCache::clear();
    QIcon::setThemeName(theme == DarkTheme ? u"brickstore-breeze-dark"_qs : u"brickstore-breeze"_qs);

#if defined(BS_MOBILE)
    // we need to delay this, because we are called during the construction of the QML root item
    QMetaObject::invokeMethod(this, [this]() {
        auto roots = m_engine->rootObjects();
        if (!roots.isEmpty()) {
            QObject *root = roots.constFirst();

            // force all icons to update by re-setting the name
            const auto icons = root->findChildren<QQuickIconImage *>();
            for (const auto &icon : icons) {
                QString name = icon->name();
                icon->setName(u"foo"_qs);
                icon->setName(name);
            }
        }
    }, Qt::QueuedConnection);
#endif
}


bool Application::initBrickLink()
{
    BrickLink::Core *bl = BrickLink::create(Config::inst()->cacheDir(),
                                            SystemInfo::inst()->physicalMemory());

    BrickLink::core()->setUpdateIntervals(Config::inst()->updateIntervals());
    connect(Config::inst(), &Config::updateIntervalsChanged,
            BrickLink::core(), &BrickLink::Core::setUpdateIntervals);

    QString lastRetrieverId = Config::inst()->value(u"BrickLink/VAT/LastRetrieverId"_qs).toString();
    QString retrieverId = BrickLink::core()->priceGuideCache()->retrieverId();
    int vatType = Config::inst()->value(u"BrickLink/VAT/"_qs + retrieverId,
                                        int(BrickLink::VatType::Excluded)).toInt();
    BrickLink::core()->priceGuideCache()->setCurrentVatType(static_cast<BrickLink::VatType>(vatType));

    connect(BrickLink::core()->priceGuideCache(), &BrickLink::PriceGuideCache::currentVatTypeChanged,
            this, [](BrickLink::VatType vatType) {
        QString retrieverId = BrickLink::core()->priceGuideCache()->retrieverId();
        Config::inst()->setValue(u"BrickLink/VAT/"_qs + retrieverId, int(vatType));
    });

    if (!lastRetrieverId.isEmpty() && (retrieverId != lastRetrieverId)) {
        Config::inst()->setValue(u"BrickLink/VAT/LastRetrieverId"_qs, retrieverId);

        m_startupMessages << tr("The price-guide download mechanism changed. Please make sure "
                                "your VAT setup is still correct on the Brick Owl page in the "
                                "Settings dialog.");
    }

    connect(BrickLink::core()->wantedLists(), &BrickLink::WantedLists::fetchLotsFinished,
            this, [](BrickLink::WantedList *wanted, bool success, const QString &message) {
        Q_ASSERT(wanted);

        if (!success) {
            UIHelpers::warning(message);
        } else {
            DocumentIO::importBrickLinkWantedList(wanted);

            if (!message.isEmpty())
                UIHelpers::information(message);
        }
    });

    return bl;
}

void Application::setupQml()
{
    // add all relevant QML modules here
    extern void qml_register_types_BrickLink(); qml_register_types_BrickLink();
    extern void qml_register_types_BrickStore(); qml_register_types_BrickStore();
    extern void qml_register_types_Scanner(); qml_register_types_Scanner();

    m_engine = new QQmlApplicationEngine(this);
    redirectQmlEngineWarnings(LogQml());

    connect(BrickLink::core()->database(), &BrickLink::Database::databaseAboutToBeReset,
            m_engine, &QQmlEngine::collectGarbage);

    connect(this, &Application::languageChanged,
            m_engine, &QQmlEngine::retranslate);

    m_engine->setBaseUrl(QUrl(u"qrc:/"_qs));
    m_engine->addImportPath(u"qrc:/"_qs);

    // we need to call this early for the QmlDocumentList to be in sync
    QmlBrickStore::create(m_engine, m_engine);
}

void Application::redirectQmlEngineWarnings(const QLoggingCategory &cat)
{
    m_engine->setOutputWarningsToStandardError(false);

    QObject::connect(m_engine, &QQmlEngine::warnings,
                     qApp, [&cat](const QList<QQmlError> &list) {
        for (auto &err : list) {
            if (!cat.isEnabled(err.messageType()))
                continue;

            QByteArray func;
            if (err.object())
                func = err.object()->objectName().toLocal8Bit();
            QByteArray file;
            if (err.url().scheme() == u"file"_qs)
                file = err.url().toLocalFile().toLocal8Bit();
            else
                file = err.url().toDisplayString().toLocal8Bit();

            qt_message_output(err.messageType(),
                              { file.constData(), err.line(), func, cat.categoryName() },
                              err.description());
        }
    });
}

#include "moc_application.cpp"
