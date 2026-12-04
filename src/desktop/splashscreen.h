// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QElapsedTimer>
#include <QObject>

QT_FORWARD_DECLARE_CLASS(QQuickView)


// The start-up splash: blue waves and the owl, shown while the app loads. It is a Qt Quick
// window whose animations run on the render thread, so it keeps moving while the main
// thread is busy loading the catalog and building the main window.
class SplashScreen : public QObject
{
    Q_OBJECT

public:
    explicit SplashScreen(QObject *parent = nullptr);
    ~SplashScreen() override;

    // the splash stays up at least this long, so it doesn't just flash past
    static constexpr int minimumDurationMs = 2000;

    // shows the splash, returning once its first frame is on screen
    void show();
    // waits out the rest of the minimum duration, then fades the splash out and deletes it
    void finish();

private:
    QQuickView *m_view = nullptr;
    QElapsedTimer m_shown;
};
