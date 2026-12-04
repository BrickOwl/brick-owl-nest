// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include "bricklink/brickowlapi.h"
#include "common/config.h"
#include "utility/exception.h"
#include "apikeydialog.h"


ApiKeyDialog::ApiKeyDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Welcome to Brick Owl Nest"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);

    auto *logo = new QLabel(this);
    logo->setPixmap(QIcon(u":/assets/generated-app-icons/brickstore.png"_qs).pixmap(96, 96));
    logo->setAlignment(Qt::AlignCenter);

    auto *title = new QLabel(tr("Welcome to Brick Owl Nest"), this);
    QFont titleFont = title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() * 1.6);
    titleFont.setBold(true);
    title->setFont(titleFont);
    title->setAlignment(Qt::AlignCenter);

    auto *text = new QLabel(this);
    text->setWordWrap(true);
    text->setTextFormat(Qt::RichText);
    text->setOpenExternalLinks(true);
    text->setText(tr("To get started, Brick Owl Nest needs your Brick Owl API key.")
                  + u"<br><br>"_qs
                  + tr("Go to %1, create a key, copy it and paste it here:")
                        .arg(u"<a href=\"https://www.brickowl.com/user/api_keys\">"
                             "brickowl.com/user/api_keys</a>"_qs));

    m_key = new QLineEdit(this);
    m_key->setPlaceholderText(tr("Your Brick Owl API key"));
    m_key->setMinimumWidth(m_key->fontMetrics().averageCharWidth() * 48);
    auto *pasteAction = m_key->addAction(QIcon::fromTheme(u"edit-paste"_qs), QLineEdit::TrailingPosition);
    pasteAction->setToolTip(tr("Paste"));
    connect(pasteAction, &QAction::triggered, this, [this]() {
        m_key->setText(QGuiApplication::clipboard()->text().trimmed());
    });

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setMinimumHeight(m_status->fontMetrics().lineSpacing() * 2);
    m_status->setAlignment(Qt::AlignLeft | Qt::AlignTop);

    auto *buttons = new QDialogButtonBox(this);
    m_continue = buttons->addButton(tr("Continue"), QDialogButtonBox::AcceptRole);
    m_continue->setEnabled(false);
    m_continue->setAutoDefault(false); // only the default button once the key works
    buttons->addButton(tr("Quit"), QDialogButtonBox::RejectRole);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(layout->spacing() * 2);
    layout->addWidget(logo);
    layout->addWidget(title);
    layout->addWidget(text);
    layout->addWidget(m_key);
    layout->addWidget(m_status);
    layout->addWidget(buttons);
    layout->setSizeConstraint(QLayout::SetFixedSize);

    // check the key with Brick Owl, shortly after it was changed
    m_checkTimer = new QTimer(this);
    m_checkTimer->setSingleShot(true);
    m_checkTimer->setInterval(700);
    connect(m_checkTimer, &QTimer::timeout, this, [this]() {
        checkKey(m_key->text().trimmed());
    });
    connect(m_key, &QLineEdit::textChanged, this, [this]() {
        ++m_checkSerial;
        m_validKey.clear();
        m_continue->setEnabled(false);
        m_continue->setDefault(false);
        m_status->clear();
        m_checkTimer->start();
    });

    m_key->setText(Config::inst()->brickOwlApiKey());
    m_key->setFocus();
}

void ApiKeyDialog::accept()
{
    if (m_validKey.isEmpty() || (m_validKey != m_key->text().trimmed()))
        return;
    Config::inst()->setBrickOwlApiKey(m_validKey);
    QDialog::accept();
}

QCoro::Task<> ApiKeyDialog::checkKey(QString apiKey)
{
    const uint serial = ++m_checkSerial;

    if (apiKey.isEmpty()) {
        m_status->clear();
        co_return;
    }
    m_status->setText(tr("Checking the API key..."));

    QPointer<ApiKeyDialog> that(this);
    bool valid = false;
    QString text;
    try {
        const auto user = co_await BrickLink::BrickOwlApi::inst()->userDetails(apiKey);
        valid = true;
        text = u"✅ "_qs + tr("This key belongs to the Brick Owl user %1.").arg(user.username.toHtmlEscaped());
        if (!user.hasStore)
            text = text + u"<br>"_qs + tr("This account has no store, so it cannot be used for a store inventory or store orders.");
    } catch (const Exception &e) {
        text = u"❌ "_qs + tr("This API key does not work: %1").arg(e.errorString().toHtmlEscaped());
    }
    // the dialog may be gone, or the key changed while we were waiting
    if (!that || (serial != m_checkSerial))
        co_return;
    m_status->setText(text);
    if (valid) {
        m_validKey = apiKey;
        m_continue->setEnabled(true);
        m_continue->setDefault(true);
    }
}

#include "moc_apikeydialog.cpp"
