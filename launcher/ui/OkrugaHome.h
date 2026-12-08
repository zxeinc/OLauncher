// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QWidget>
#include <functional>
#include <memory>

class OkrugaHome final : public QWidget {
   public:
    explicit OkrugaHome(QWidget* parent);
    ~OkrugaHome() override;

    std::function<void(const QPoint&)> openAccounts;
    std::function<void()> openSettings;
    std::function<void()> openProfiles;
    void updateAccount();
    void updateTheme();

   protected:
    void changeEvent(QEvent* event) override;

   private:
    struct State;
    std::unique_ptr<State> state;
};
