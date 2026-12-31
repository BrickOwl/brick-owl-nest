// Copyright (C) 2004-2026 Robert Griebl
// SPDX-License-Identifier: GPL-3.0-only

#include <QLabel>
#include <QPalette>
#include <QMenu>
#include <QLayout>
#include <QVector>
#include <QApplication>
#include <QAction>
#include <QDesktopServices>
#include <QHelpEvent>
#include <QToolButton>
#include <QStyle>
#include <QClipboard>

#include "bricklink/color.h"
#include "bricklink/core.h"
#include "bricklink/delegate.h"
#include "bricklink/item.h"
#include "bricklink/picture.h"
#include "common/application.h"
#include "common/config.h"
#include "common/eventfilter.h"
#include "common/uihelpers.h"
#include "picturewidget.h"


PictureWidget::PictureWidget(QWidget *parent)
    : QFrame(parent)
{
    setBackgroundRole(QPalette::Base);
    setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Minimum);
    setAutoFillBackground(true);

    w_text = new QLabel(this);
    w_text->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
    w_text->setWordWrap(true);
    w_text->setTextInteractionFlags(Qt::TextSelectableByMouse);
    w_text->setContextMenuPolicy(Qt::DefaultContextMenu);

    new EventFilter(w_text, { QEvent::ContextMenu }, [this](QObject *, QEvent *) {
        w_text->setContextMenuPolicy(w_text->hasSelectedText() ? Qt::DefaultContextMenu
                                                               : Qt::NoContextMenu);
        return EventFilter::ContinueEventProcessing;
    });

    w_image = new QLabel(this);
    w_image->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
    w_image->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    w_image->setMinimumSize(2 * BrickLink::core()->standardPictureSize());
    w_image->setAutoFillBackground(true);
    w_image->setWordWrap(true);

    auto layout = new QVBoxLayout(this);
    layout->addWidget(w_text);
    layout->addWidget(w_image, 10);
    layout->setContentsMargins(2, 6, 2, 2);

    w_reload = new QToolButton(this);
    w_reload->setIcon(QIcon::fromTheme(u"view-refresh"_qs));
    w_reload->setProperty("iconScaling", true);
    w_reload->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::MinimumExpanding);
    connect(w_reload, &QToolButton::clicked,
            this, [this]() {
        if (m_pic) {
            BrickLink::core()->pictureCache()->updatePicture(m_pic, true);
            m_currentImageSize = { };
            showImage();
        }
    });

    m_showOnBrickOwl = new QAction(QIcon::fromTheme(u"bricklink-catalog"_qs), { }, this);
    connect(m_showOnBrickOwl, &QAction::triggered, this, [this]() {
        Application::openUrl(BrickLink::Core::urlForBrickOwlItem(m_item, m_color));
    });

    // the item's Brick Owl page is a button of its own, not only in the context menu
    w_showOnBrickOwl = new QToolButton(this);
    w_showOnBrickOwl->setDefaultAction(m_showOnBrickOwl);
    w_showOnBrickOwl->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    w_showOnBrickOwl->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Fixed);

    auto buttonLayout = new QHBoxLayout();
    buttonLayout->setContentsMargins(0, 0, 0, 0);
    buttonLayout->addWidget(w_showOnBrickOwl, 1);
    buttonLayout->addWidget(w_reload);
    layout->addLayout(buttonLayout);

    m_copyImage = new QAction(QIcon::fromTheme(u"edit-copy"_qs), { }, this);
    connect(m_copyImage, &QAction::triggered, this, [this]() {
        if (!m_image.isNull()) // never replace the clipboard's contents with nothing
            QGuiApplication::clipboard()->setImage(m_image);
    });

    m_saveImageAs = new QAction(QIcon::fromTheme(u"document-save"_qs), { }, this);
    connect(m_saveImageAs, &QAction::triggered, this, [this]() {
        if (!m_image.isNull())
            saveImage(m_image);
    });

    connect(BrickLink::core()->pictureCache(), &BrickLink::PictureCache::pictureUpdated,
            this, [this](const BrickLink::PictureRef &pic) {
        if (pic == m_pic) {
            if (pic->isValid())
                m_image = pic->image();
            m_currentImageSize = { };
            showImage();
        }
    });

    new EventFilter(w_image, { QEvent::Resize, QEvent::Show }, [this](QObject *, QEvent *) {
        showImage();
        return EventFilter::ContinueEventProcessing;
    });

    paletteChange();
    languageChange();
}

void PictureWidget::languageChange()
{
    w_reload->setToolTip(tr("Update"));
    m_copyImage->setText(tr("Copy Image"));
    m_saveImageAs->setText(tr("Save Image as..."));
    m_showOnBrickOwl->setText(tr("View on Brick Owl"));
}

void PictureWidget::paletteChange()
{
    if (w_image) {
        auto pal = w_image->palette();
        pal.setColor(w_image->backgroundRole(), Qt::white);
        w_image->setPalette(pal);
    }
}

PictureWidget::~PictureWidget() = default;

void PictureWidget::setItemAndColor(const BrickLink::Item *item, const BrickLink::Color *color)
{
    if ((item == m_item) && (color == m_color))
        return;

    m_item = item;
    m_color = color;
    m_image = { };
    m_currentImageSize = { };

    m_pic = item ? BrickLink::core()->pictureCache()->picture(item, color, true)
                 : BrickLink::PictureRef { };
    if (m_pic && m_pic->isValid())
        m_image = m_pic->image();

    QString s = BrickLink::core()->itemHtmlDescription(m_item, m_color,
                                                       palette().color(QPalette::Highlight));
    w_text->setText(u"<center>" + s + u"</center>");
    w_image->setPixmap({ });
    m_currentImageSize = { }; // showImage() caches the pixmap's size: clearing one clears both
    w_reload->setEnabled(m_item);
    m_showOnBrickOwl->setEnabled(m_item);

    showImage();
}

QCoro::Task<> PictureWidget::saveImage(QImage img)
{
    if (img.isNull())
        co_return;

    QString suggestion;
    if (m_item) {
        suggestion = QString::fromLatin1(m_item->id());
        if (m_color)
            suggestion = suggestion + u' ' + m_color->name();
    }

    // the filter list cannot be a braced-init-list in the co_await expression: gcc 13 ICEs on
    // braced-init temporaries in a co_await operand (build_special_member_call, cp/call.cc)
    const QList<QPair<QString, QStringList>> filters = { { tr("PNG Image"), { u"png"_qs } } };

    const auto fileName = co_await UIHelpers::getSaveFileName(
                { }, filters, tr("Save Image"), suggestion);
    if (!fileName)
        co_return;

    QString fn = *fileName;
    if (fn.right(4) != u".png")
        fn = fn + u".png";
    if (!img.save(fn, "PNG"))
        co_await UIHelpers::warning(tr("Failed to save the image to %1.").arg(fn));
}

void PictureWidget::showImage()
{
    if (m_pic && ((m_pic->updateStatus() == BrickLink::UpdateStatus::Updating) ||
                  (m_pic->updateStatus() == BrickLink::UpdateStatus::Loading))) {
        w_image->setText(u"<center><i>" + tr("Please wait... updating") + u"</i></center>");
    } else if (m_pic && w_image->isVisible()) {
        bool hasImage = !m_image.isNull();
        QPixmap p;
        QSize pSize;
        QSize displaySize = w_image->contentsRect().size();

        if (hasImage) {
            if (displaySize == m_currentImageSize)
                return;

            pSize = m_image.size();
        } else {
            pSize = 4 * BrickLink::core()->standardPictureSize();
        }
        m_currentImageSize = hasImage ? displaySize : QSize { };

        QSize sz = pSize.scaled(displaySize, Qt::KeepAspectRatio).boundedTo(pSize * 2);

        if (hasImage) {
            auto dpr = devicePixelRatioF();
            QImage img = m_image.scaled(sz * dpr, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            p = QPixmap::fromImage(std::move(img));
            p.setDevicePixelRatio(dpr);
        } else {
            p = QPixmap::fromImage(BrickLink::core()->noImage(sz));
        }
        w_image->setPixmap(p);

    } else {
        w_image->setText({ });
    }
}

void PictureWidget::changeEvent(QEvent *e)
{
    if (e->type() == QEvent::LanguageChange)
        languageChange();
    else if (e->type() == QEvent::PaletteChange)
        paletteChange();
    QFrame::changeEvent(e);
}

bool PictureWidget::event(QEvent *e)
{
    if (m_item && e && e->type() == QEvent::ToolTip) {
        return BrickLink::ToolTip::inst()->show(m_item, m_color, nullptr,
                                                static_cast<QHelpEvent *>(e)->globalPos(), this);
    }
    return QFrame::event(e);
}

void PictureWidget::contextMenuEvent(QContextMenuEvent *e)
{
    if (m_item) {
        if (!m_contextMenu) {
            m_contextMenu = new QMenu(this);
            m_contextMenu->addAction(m_showOnBrickOwl);
            m_contextMenu->addSeparator();
            m_contextMenu->addAction(m_copyImage);
            m_contextMenu->addAction(m_saveImageAs);
        }
        m_contextMenu->popup(e->globalPos());
    }
    e->accept();
}

#include "moc_picturewidget.cpp"
