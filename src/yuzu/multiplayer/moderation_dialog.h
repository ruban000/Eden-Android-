// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>

#include <QDialog>
#include <QStringList>

import network;

namespace Ui {
class ModerationDialog;
}

class QStandardItemModel;

class ModerationDialog : public QDialog {
    Q_OBJECT

public:
    explicit ModerationDialog(QWidget* parent = nullptr);
    ~ModerationDialog();

signals:
    void StatusMessageReceived(const Network::StatusMessageEntry&);
    void BanListReceived(const QStringList &names, const QStringList &ips);

private:
    void LoadBanList();
    void PopulateBanList(const QStringList &names, const QStringList &ips);
    void SendUnbanRequest(const QString& subject);
    void OnStatusMessageReceived(const Network::StatusMessageEntry& status_message);

    std::unique_ptr<Ui::ModerationDialog> ui;
    QStandardItemModel* model;
    Network::RoomMember::CallbackHandle<Network::StatusMessageEntry> callback_handle_status_message;
    Network::RoomMember::CallbackHandle<Network::Room::BanList> callback_handle_ban_list;
};
