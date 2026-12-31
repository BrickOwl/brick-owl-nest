// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#include <QEventLoop>
#include <QGuiApplication>
#include <QPropertyAnimation>
#include <QQuickItem>
#include <QQuickView>
#include <QScreen>
#include <QTimer>

#if defined(Q_OS_WINDOWS)
#  include <qt_windows.h>
#  include <dwmapi.h>
#endif

#include "splashscreen.h"


SplashScreen::SplashScreen(QObject *parent)
    : QObject(parent)
{ }

SplashScreen::~SplashScreen()
{
    if (m_view) {
        // The animators run on the render thread, which may still be animating the shader
        // while the view is being deleted, crashing in QQuickShaderEffect::updateUniformValue():
        // stop them, and stop rendering, before deleting anything
        if (auto *root = m_view->rootObject()) {
            const auto objects = root->findChildren<QObject *>();
            for (auto *o : objects) {
                if (o->inherits("QQuickAbstractAnimation"))
                    o->setProperty("running", false);
            }
        }
        m_view->hide();
        delete m_view;
    }
}

void SplashScreen::show()
{
    m_view = new QQuickView;
    m_view->setFlags(Qt::SplashScreen | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    m_view->setColor(QColor(0x25, 0xC8, 0xFF)); // the brickowl.com header blue
    m_view->setResizeMode(QQuickView::SizeRootObjectToView);
    m_view->setSource(QUrl(u"qrc:/splash/Splash.qml"_qs));
    if (m_view->status() != QQuickView::Ready) {
        qWarning() << "The splash screen could not be loaded:" << m_view->errors();
        delete m_view;
        m_view = nullptr;
        return;
    }

    const QSize size(560, 340);
    m_view->resize(size);
    if (auto *screen = QGuiApplication::primaryScreen())
        m_view->setPosition(screen->availableGeometry().center() - QPoint(size.width() / 2, size.height() / 2));

#if defined(Q_OS_WINDOWS)
    // square corners: stop Windows 11 from rounding them
    const DWORD doNotRound = 1; // DWMWCP_DONOTROUND
    DwmSetWindowAttribute(HWND(m_view->winId()), 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */,
                          &doNotRound, sizeof(doNotRound));
#endif

    m_view->show();
    m_shown.start();

    // wait for the first frame, so the splash is really up before the main thread gets busy
    QEventLoop loop;
    connect(m_view, &QQuickWindow::frameSwapped, &loop, &QEventLoop::quit);
    QTimer::singleShot(1000, &loop, &QEventLoop::quit);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
}

void SplashScreen::finish()
{
    if (!m_view) {
        deleteLater();
        return;
    }

    const auto remaining = minimumDurationMs - m_shown.elapsed();
    if (remaining > 0) {
        QEventLoop loop;
        QTimer::singleShot(int(remaining), &loop, &QEventLoop::quit);
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    }

    auto *fade = new QPropertyAnimation(m_view, "opacity", this);
    fade->setDuration(300);
    fade->setStartValue(1.0);
    fade->setEndValue(0.0);
    fade->setEasingCurve(QEasingCurve::OutCubic);
    connect(fade, &QPropertyAnimation::finished, this, &QObject::deleteLater);
    fade->start(QAbstractAnimation::DeleteWhenStopped);
}

#include "moc_splashscreen.cpp"
