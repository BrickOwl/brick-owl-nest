// Copyright (C) 2004-2026 Robert Griebl
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QCoro/QCoroTask>

#include <QDialog>
#include <QDateTime>

#include "ui_importwantedlistdialog.h"

class Transfer;
class TransferJob;
class WantedListModel;


class ImportWantedListDialog : public QDialog, private Ui::ImportWantedListDialog
{
    Q_OBJECT
public:
    ImportWantedListDialog(QWidget *parent = nullptr);
    ~ImportWantedListDialog() override;

    QCoro::Task<> updateWantedLists();

protected:
    void changeEvent(QEvent *e) override;
    void showEvent(QShowEvent *) override;
    void closeEvent(QCloseEvent *) override;
    void keyPressEvent(QKeyEvent *e) override;
    void languageChange();

protected slots:
    void checkSelected();
    void updateStatusLabel();

    void importWantedLists(const QModelIndexList &rows);
    void showWantedListsOnBrickLink();

private:
    QPushButton *w_import;
    QPushButton *w_showOnBrickLink;
    QDateTime m_lastUpdated;
    QString m_updateMessage;
};
