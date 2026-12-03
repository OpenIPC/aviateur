#pragma once

#include <vecgui/app.h>

class TipLabel : public vecgui::MarginContainer {
public:
    float display_time = 1.5;
    float fade_time = 0.5;

    std::shared_ptr<vecgui::Timer> display_timer;
    std::shared_ptr<vecgui::Timer> fade_timer;

    void on_ready() override;

    void on_update(double dt) override;

    void set_font_size(uint32_t font_size);

    void show_tip(const std::string& tip, bool is_error = false);

private:
    void apply_style();

    std::shared_ptr<vecgui::Panel> indicator_;
    std::shared_ptr<vecgui::Label> text_label_;
    uint32_t font_size_ = 20;
    bool is_error_ = false;
};
