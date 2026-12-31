// Copyright (C) 2026 Brick Owl Ltd
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QDialog>

#include <QCoro/QCoroTask>

QT_FORWARD_DECLARE_CLASS(QLabel)
QT_FORWARD_DECLARE_CLASS(QLineEdit)
QT_FORWARD_DECLARE_CLASS(QPushButton)
QT_FORWARD_DECLARE_CLASS(QTimer)


// Asks for the Brick Owl API key on the first start: the app cannot be used without it.
// Continue is only possible with a key that Brick Owl accepts, which is then saved.
class ApiKeyDialog : public QDialog
{
    Q_OBJECT
public:
    explicit ApiKeyDialog(QWidget *parent = nullptr);

    void accept() override;

private:
    QCoro::Task<> checkKey(QString apiKey);

    QLineEdit *m_key;
    QLabel *m_status;
    QPushButton *m_continue;
    QTimer *m_checkTimer;
    uint m_checkSerial = 0;
    QString m_validKey;
};
