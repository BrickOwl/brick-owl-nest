// Copyright (C) 2004-2026 Robert Griebl
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QCoro/QCoroTask>
#include <QDialog>

#include "ui_settingsdialog.h"

QT_FORWARD_DECLARE_CLASS(QHttp)
QT_FORWARD_DECLARE_CLASS(QBuffer)
QT_FORWARD_DECLARE_CLASS(QSortFilterProxyModel)
class ActionModel;
class ToolBarModel;
class ShortcutModel;


class QLabel;
class QTimer;

class SettingsDialog : public QDialog, private Ui::SettingsDialog
{
    Q_OBJECT
public:
    SettingsDialog(const QString &goto_page, QWidget *parent = nullptr);

public slots:
    void accept() override;

protected:
    void resizeEvent(QResizeEvent *e) override;

protected slots:
    void selectDocDir(int index);
    void resetUpdateIntervals();
    void currenciesUpdated();
    void currentCurrencyChanged(const QString &);

protected:
    void load();
    void save();


private:
    QCoro::Task<> checkBrickOwlApiKey(QString apiKey);

    QComboBox *m_boUsedGrade = nullptr;
    QLabel *m_boApiKeyStatus = nullptr;
    QTimer *m_boApiKeyCheckTimer = nullptr;
    uint m_boApiKeyCheckSerial = 0;
    QString m_preferedCurrency;
    ActionModel *m_tb_model;
    ToolBarModel *m_tb_actions;
    QSortFilterProxyModel *m_tb_proxymodel;
    ShortcutModel *m_sc_model;
    QSortFilterProxyModel *m_sc_proxymodel;
};
