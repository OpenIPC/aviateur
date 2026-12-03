#include "tip_label.h"

#include <vecgui/resources/default_resource.h>

#include "../gui_interface.h"

void TipLabel::on_ready() {
    MarginContainer::on_ready();

    set_mouse_filter(vecgui::MouseFilter::Ignore);
    set_margin({16, 10, 20, 10});

    auto hbox = std::make_shared<vecgui::HBoxContainer>();
    hbox->set_separation(10);
    hbox->set_mouse_filter(vecgui::MouseFilter::Ignore);
    add_child(hbox);

    indicator_ = std::make_shared<vecgui::Panel>();
    indicator_->set_custom_minimum_size({10, 10});
    indicator_->set_container_sizing_v(vecgui::ContainerSizingFlag::ShrinkCenter);
    indicator_->set_mouse_filter(vecgui::MouseFilter::Ignore);
    hbox->add_child(indicator_);

    text_label_ = std::make_shared<vecgui::Label>();
    text_label_->set_font_size(font_size_);
    text_label_->set_container_sizing_v(vecgui::ContainerSizingFlag::ShrinkCenter);
    text_label_->set_mouse_filter(vecgui::MouseFilter::Ignore);
    hbox->add_child(text_label_);

    apply_style();

    display_timer = std::make_shared<vecgui::Timer>();
    fade_timer = std::make_shared<vecgui::Timer>();

    add_child(display_timer);
    add_child(fade_timer);

    auto callback = [this] { fade_timer->start_timer(fade_time); };
    display_timer->on_timeout.connect(callback);

    auto callback2 = [this] { set_visibility(false); };
    fade_timer->on_timeout.connect(callback2);
}

void TipLabel::on_update(double dt) {
    if (visible_) {
        apply_style();
    }

    if (!fade_timer->is_stopped()) {
        opacity_ = fade_timer->get_remaining_time() / fade_time;
    }
}

void TipLabel::set_font_size(uint32_t font_size) {
    font_size_ = font_size;
    if (text_label_) {
        text_label_->set_font_size(font_size_);
    }
}

void TipLabel::apply_style() {
    auto context = get_context();
    if (!context) {
        return;
    }

    auto default_theme = context->default_resource->get_default_theme();
    vecgui::StyleBox box = default_theme->popup_menu.background;
    box.corner_radius = 12.0f;
    theme_override_bg = box;

    if (indicator_) {
        vecgui::StyleBox dot_box;
        dot_box.bg_color = is_error_ ? RED : GREEN;
        dot_box.border_width = 0.0f;
        dot_box.corner_radius = 5.0f;
        indicator_->theme_override_bg_ = dot_box;
    }
}

void TipLabel::show_tip(const std::string& tip, bool is_error) {
    if (!display_timer->is_stopped()) {
        display_timer->stop();
    }
    if (!fade_timer->is_stopped()) {
        fade_timer->stop();
    }
    is_error_ = is_error;
    apply_style();
    text_label_->set_text(tip);
    set_visibility(true);
    opacity_ = 1;
    display_timer->start_timer(display_time);
}
