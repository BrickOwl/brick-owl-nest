// Copyright (C) 2004-2026 Robert Griebl
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QFrame>
#include <QIcon>
#include <QImage>

#include <QCoro/QCoroTask>

#include "bricklink/global.h"

QT_FORWARD_DECLARE_CLASS(QAction)
QT_FORWARD_DECLARE_CLASS(QLabel)
QT_FORWARD_DECLARE_CLASS(QToolButton)
QT_FORWARD_DECLARE_CLASS(QMenu)


class PictureWidget : public QFrame
{
    Q_OBJECT

public:
    PictureWidget(QWidget *parent = nullptr);
    ~PictureWidget() override;

    void setItemAndColor(const BrickLink::Item *item, const BrickLink::Color *color = nullptr);

protected slots:
    void showImage();
    void languageChange();
    void paletteChange();

protected:
    void changeEvent(QEvent *e) override;
    bool event(QEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;

private:
    void updateButtons();

    QCoro::Task<> saveImage(QImage img);

    const BrickLink::Item * m_item = nullptr;
    const BrickLink::Color *m_color = nullptr;
    BrickLink::PictureRef m_pic;
    QLabel *w_text = nullptr;
    QLabel *w_image = nullptr;
    QImage m_image;
    QToolButton *w_reload = nullptr;
    QToolButton *w_showOnBrickOwl = nullptr;
    QMenu *m_contextMenu = nullptr;
    QSize m_currentImageSize;

    QAction *m_copyImage;
    QAction *m_saveImageAs;
    QAction *m_showOnBrickOwl;
};
