#pragma once

#include <vecgui/app.h>

#include <string>

class UpdateBanner : public vecgui::MarginContainer {
public:
    void on_ready() override;

    void on_update(double dt) override;

    void show_update(const std::string& version, const std::string& release_url);

private:
    void apply_style();

    std::shared_ptr<vecgui::MarginContainer> card_;
    std::shared_ptr<vecgui::Panel> indicator_;
    std::shared_ptr<vecgui::Label> text_label_;
    std::shared_ptr<vecgui::Button> open_button_;
    std::shared_ptr<vecgui::Button> close_button_;

    std::string latest_version_;
    std::string release_url_;
};
