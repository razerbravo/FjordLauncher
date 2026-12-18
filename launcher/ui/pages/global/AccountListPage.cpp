// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (c) 2022 Jamie Mansfield <jmansfield@cadixdev.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * This file incorporates work covered by the following copyright and
 * permission notice:
 *
 *      Copyright 2013-2021 MultiMC Contributors
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *          http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 */

#include "AccountListPage.h"
#include "ui/dialogs/skins/SkinManageDialog.h"
#include "ui_AccountListPage.h"

#include <QInputDialog>
#include <QItemSelectionModel>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <optional>

#include <QDebug>

#include "ui/dialogs/AuthlibInjectorLoginDialog.h"
#include "ui/dialogs/ChooseOfflineNameDialog.h"
#include "ui/dialogs/CustomMessageBox.h"
#include "ui/dialogs/MSALoginDialog.h"

#include "ui/dialogs/ProgressDialog.h"

#include "Application.h"
#include "GetAuthlibInjectorApiLocation.h"
#include "net/NetJob.h"
#include "net/Request.h"

namespace {
struct MicrosoftServerInfo {
    QString authlibInjectorUrl;  //!< API root of the server
    QString microsoftServerUrl;  //!< base URL of its Microsoft-style sign-in
    QString metadata;            //!< the metadata JSON, base64 encoded like AuthlibInjectorMetadataStep stores it
};

QString normalizeServerUrl(QString url)
{
    url = url.trimmed();
    if (!url.contains("://")) {
        url.prepend("https://");
    }
    while (url.endsWith('/')) {
        url.chop(1);
    }
    return url;
}

/*!
 * Finds the API root of an authlib-injector server and works out where its Microsoft-style sign-in would be.
 * Nothing secret is sent: the user signs in on the server's website afterwards. On failure, \a error says why.
 */
std::optional<MicrosoftServerInfo> discoverMicrosoftServer(QWidget* parent, const QString& enteredUrl, QString& error)
{
    // 1. The entered address may only point at the API root with the X-Authlib-Injector-API-Location header.
    auto locationJob = NetJob::Ptr(new NetJob("Get authlib-injector API root", APPLICATION->network()));
    locationJob->setAskRetry(false);
    locationJob->setAutoRetryLimit(0);
    auto [locationRequest, locationHeader] = makeGetAuthlibInjectorApiLocationRequest(QUrl(enteredUrl));
    locationJob->addNetAction(locationRequest);
    {
        ProgressDialog dialog(parent);
        if (dialog.execWithTask(locationJob.get()) != QDialog::Accepted) {
            error = locationRequest->errorString();
            return std::nullopt;
        }
    }
    QUrl apiRoot{ enteredUrl };
    if (!locationHeader->isEmpty()) {
        apiRoot = apiRoot.resolved(QUrl(*locationHeader));
    }
    QString apiRootString = QString::fromUtf8(apiRoot.toEncoded(QUrl::FullyEncoded));
    while (apiRootString.endsWith('/')) {
        apiRootString.chop(1);
    }

    // 2. The metadata is stored with the account, and proves that this is an authlib-injector server.
    auto metadataJob = NetJob::Ptr(new NetJob("Get authlib-injector metadata", APPLICATION->network()));
    metadataJob->setAskRetry(false);
    metadataJob->setAutoRetryLimit(0);
    auto [metadataRequest, metadataBody] = Net::Request::makeByteArray(QUrl(apiRootString));
    metadataJob->addNetAction(metadataRequest);
    {
        ProgressDialog dialog(parent);
        if (dialog.execWithTask(metadataJob.get()) != QDialog::Accepted) {
            error = metadataRequest->errorString();
            return std::nullopt;
        }
    }
    const auto document = QJsonDocument::fromJson(*metadataBody);
    if (!document.isObject()) {
        error = QObject::tr("The server did not answer with authlib-injector metadata.");
        return std::nullopt;
    }
    // Nothing in the metadata says whether the server offers Microsoft-style sign-in. By convention its endpoints are under
    // /microsoft on the server's origin; a server without it answers the first request of the login with a 404.
    const QUrl apiRootUrl(apiRootString);
    const QString microsoftUrl = apiRootUrl.scheme() + "://" + apiRootUrl.authority(QUrl::FullyEncoded) + "/microsoft";
    return MicrosoftServerInfo{ apiRootString, microsoftUrl, QString::fromLatin1(metadataBody->toBase64()) };
}
}  // namespace

AccountListPage::AccountListPage(QWidget* parent) : QMainWindow(parent), ui(new Ui::AccountListPage)
{
    ui->setupUi(this);
    ui->listView->setEmptyString(
        tr("Welcome!\n"
           "If you're new here, you can select the \"Add Offline\" button to play without an account."));
    ui->listView->setEmptyMode(VersionListView::String);
    ui->listView->setContextMenuPolicy(Qt::CustomContextMenu);

    m_accounts = APPLICATION->accounts();

    ui->listView->setModel(m_accounts);
    ui->listView->header()->setSectionResizeMode(AccountList::VListColumns::ProfileNameColumn, QHeaderView::Stretch);
    ui->listView->header()->setSectionResizeMode(AccountList::VListColumns::NameColumn, QHeaderView::Stretch);
    ui->listView->header()->setSectionResizeMode(AccountList::VListColumns::TypeColumn, QHeaderView::ResizeToContents);
    ui->listView->header()->setSectionResizeMode(AccountList::VListColumns::StatusColumn, QHeaderView::ResizeToContents);
    ui->listView->header()->setSectionResizeMode(AccountList::VListColumns::AuthServerColumn, QHeaderView::ResizeToContents);
    ui->listView->setSelectionMode(QAbstractItemView::SingleSelection);

    // Expand the account column

    QItemSelectionModel* selectionModel = ui->listView->selectionModel();

    connect(selectionModel, &QItemSelectionModel::selectionChanged, this,
            [this]([[maybe_unused]] const QItemSelection& sel, [[maybe_unused]] const QItemSelection& dsel) { updateButtonStates(); });
    connect(ui->listView, &VersionListView::customContextMenuRequested, this, &AccountListPage::ShowContextMenu);
    connect(ui->listView, &VersionListView::activated, this,
            [this](const QModelIndex& index) { m_accounts->setDefaultAccount(m_accounts->at(index.row())); });

    connect(m_accounts, &AccountList::listChanged, this, &AccountListPage::listChanged);
    connect(m_accounts, &AccountList::listActivityChanged, this, &AccountListPage::listChanged);
    connect(m_accounts, &AccountList::defaultAccountChanged, this, &AccountListPage::listChanged);

    updateButtonStates();

    // Xbox authentication won't work without a client identifier, so disable the button if it is missing
    if (~APPLICATION->capabilities() & Application::SupportsMSA) {
        ui->actionAddMicrosoft->setVisible(false);
        ui->actionAddMicrosoft->setToolTip(tr("No Microsoft Authentication client ID was set."));
    }
}

AccountListPage::~AccountListPage()
{
    delete ui;
}

void AccountListPage::retranslate()
{
    ui->retranslateUi(this);
}

void AccountListPage::ShowContextMenu(const QPoint& pos)
{
    auto menu = ui->toolBar->createContextMenu(this, tr("Context menu"));
    menu->exec(ui->listView->mapToGlobal(pos));
    delete menu;
}

void AccountListPage::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::LanguageChange) {
        ui->retranslateUi(this);
    }
    QMainWindow::changeEvent(event);
}

QMenu* AccountListPage::createPopupMenu()
{
    QMenu* filteredMenu = QMainWindow::createPopupMenu();
    filteredMenu->removeAction(ui->toolBar->toggleViewAction());
    return filteredMenu;
}

void AccountListPage::listChanged()
{
    updateButtonStates();
}

void AccountListPage::on_actionAddAuthlibInjector_triggered()
{
    MinecraftAccountPtr account = AuthlibInjectorLoginDialog::newAccount(
        this, tr("Please enter your username (sometimes an email address), password, and the URL of your API server."
                 "<br>"
                 "See <a href=\"https://github.com/unmojang/FjordLauncher/blob/develop/doc/alternative-auth-servers.md\">this page</a> in "
                 "the Fjord Launcher repository for a list of common API servers."
                 "<br><br>"
                 "<b>Caution!</b> Your username and password will be sent to the authentication server you specify!"));

    if (account) {
        m_accounts->addAccount(account);
        if (m_accounts->count() == 1) {
            m_accounts->setDefaultAccount(account);
        }
    }
}

void AccountListPage::on_actionAddMicrosoft_triggered()
{
    auto account = MSALoginDialog::newAccount(this);
    if (account) {
        m_accounts->addAccount(account);
        if (m_accounts->count() == 1) {
            m_accounts->setDefaultAccount(account);
        }
    }
}

void AccountListPage::on_actionAddMicrosoftServer_triggered()
{
    bool ok = false;
    const QString entered = QInputDialog::getText(
        this, tr("Add Microsoft-style account"),
        tr("Enter the URL of your authentication server.\n\n"
           "You will get a code to enter on the server's website, where you sign in. "
           "No password is typed into the launcher."),
        QLineEdit::Normal, QString(), &ok);
    if (!ok || entered.trimmed().isEmpty()) {
        return;
    }

    QString error;
    const auto info = discoverMicrosoftServer(this, normalizeServerUrl(entered), error);
    if (!info) {
        QMessageBox::warning(this, tr("Error"), tr("Could not set up an account on this server:\n\n%1").arg(error));
        return;
    }

    auto account = MSALoginDialog::newAccount(
        this, MinecraftAccount::createFromMicrosoftServer(info->authlibInjectorUrl, info->microsoftServerUrl, info->metadata));
    if (account) {
        m_accounts->addAccount(account);
        if (m_accounts->count() == 1) {
            m_accounts->setDefaultAccount(account);
        }
    }
}

void AccountListPage::on_actionAddOffline_triggered()
{
    ChooseOfflineNameDialog dialog(tr("Please enter your desired username to add your offline account."), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    if (const MinecraftAccountPtr account = MinecraftAccount::createOffline(dialog.getUsername())) {
        account->login()->start();  // The task will complete here.
        m_accounts->addAccount(account);
        if (m_accounts->count() == 1) {
            m_accounts->setDefaultAccount(account);
        }
    }
}

void AccountListPage::on_actionRemove_triggered()
{
    auto response = CustomMessageBox::selectable(this, tr("Remove account?"), tr("Do you really want to delete this account?"),
                                                 QMessageBox::Question, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                        ->exec();
    if (response != QMessageBox::Yes) {
        return;
    }
    QModelIndexList selection = ui->listView->selectionModel()->selectedIndexes();
    if (selection.size() > 0) {
        QModelIndex selected = selection.first();
        m_accounts->removeAccount(selected);
    }
}

void AccountListPage::on_actionRefresh_triggered()
{
    QModelIndexList selection = ui->listView->selectionModel()->selectedIndexes();
    if (selection.size() > 0) {
        QModelIndex selected = selection.first();
        MinecraftAccountPtr account = selected.data(AccountList::PointerRole).value<MinecraftAccountPtr>();
        m_accounts->requestRefresh(account->internalId());
    }
}

void AccountListPage::on_actionSetDefault_triggered()
{
    QModelIndexList selection = ui->listView->selectionModel()->selectedIndexes();
    if (selection.size() > 0) {
        QModelIndex selected = selection.first();
        MinecraftAccountPtr account = selected.data(AccountList::PointerRole).value<MinecraftAccountPtr>();
        m_accounts->setDefaultAccount(account);
    }
}

void AccountListPage::on_actionNoDefault_triggered()
{
    m_accounts->setDefaultAccount(nullptr);
}

void AccountListPage::updateButtonStates()
{
    // If there is no selection, disable buttons that require something selected.
    QModelIndexList selection = ui->listView->selectionModel()->selectedIndexes();
    bool hasSelection = !selection.empty();
    bool accountIsReady = false;
    bool accountIsOnline = false;
    bool accountCanUploadSkins = false;
    bool accountCanMoveUp = false;
    bool accountCanMoveDown = false;
    if (hasSelection) {
        QModelIndex selected = selection.first();
        MinecraftAccountPtr account = selected.data(AccountList::PointerRole).value<MinecraftAccountPtr>();
        accountIsReady = !account->isActive();
        accountIsOnline = account->accountType() != AccountType::Offline;

        accountCanMoveUp = selected.row() > 0;
        int indexOfLast = m_accounts->count() - 1;
        accountCanMoveDown = selected.row() < indexOfLast;

        accountCanUploadSkins = account->canUploadSkins();
    }
    ui->actionRemove->setEnabled(accountIsReady);
    ui->actionSetDefault->setEnabled(accountIsReady);
    ui->actionManageSkins->setEnabled(accountIsReady && accountIsOnline && accountCanUploadSkins);
    ui->actionRefresh->setEnabled(accountIsReady && accountIsOnline);

    if (m_accounts->defaultAccount().get() == nullptr) {
        ui->actionNoDefault->setEnabled(false);
        ui->actionNoDefault->setChecked(true);
    } else {
        ui->actionNoDefault->setEnabled(true);
        ui->actionNoDefault->setChecked(false);
    }
    ui->actionMoveUp->setEnabled(accountCanMoveUp);
    ui->actionMoveDown->setEnabled(accountCanMoveDown);
    ui->listView->resizeColumnToContents(3);
}

void AccountListPage::on_actionManageSkins_triggered()
{
    QModelIndexList selection = ui->listView->selectionModel()->selectedIndexes();
    if (selection.size() > 0) {
        QModelIndex selected = selection.first();
        MinecraftAccountPtr account = selected.data(AccountList::PointerRole).value<MinecraftAccountPtr>();
        SkinManageDialog dialog(this, account);
        dialog.exec();
    }
}

void AccountListPage::on_actionMoveUp_triggered()
{
    QModelIndexList selection = ui->listView->selectionModel()->selectedIndexes();
    if (selection.size() > 0) {
        QModelIndex selected = selection.first();
        m_accounts->moveAccount(selected, -1);
    }
}

void AccountListPage::on_actionMoveDown_triggered()
{
    QModelIndexList selection = ui->listView->selectionModel()->selectedIndexes();
    if (selection.size() > 0) {
        QModelIndex selected = selection.first();
        m_accounts->moveAccount(selected, 1);
    }
}
