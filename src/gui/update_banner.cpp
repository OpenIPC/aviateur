#include "update_banner.h"

#include <vecgui/resources/default_resource.h>

#include "../gui_interface.h"

void UpdateBanner::on_ready() {
    MarginContainer::on_ready();

    set_mouse_filter(vecgui::MouseFilter::Ignore);
    set_margin({0, 14, 0, 0});

    card_ = std::make_shared<vecgui::MarginContainer>();
    card_->set_margin({16, 8, 12, 8});
    card_->set_mouse_filter(vecgui::MouseFilter::Stop);
    add_child(card_);

    auto hbox = std::make_shared<vecgui::HBoxContainer>();
    hbox->set_separation(12);
    card_->add_child(hbox);

    indicator_ = std::make_shared<vecgui::Panel>();
    indicator_->set_custom_minimum_size({10, 10});
    indicator_->set_container_sizing_v(vecgui::ContainerSizingFlag::ShrinkCenter);
    hbox->add_child(indicator_);

    text_label_ = std::make_shared<vecgui::Label>();
    text_label_->set_font_size(16);
    text_label_->set_container_sizing_v(vecgui::ContainerSizingFlag::ShrinkCenter);
    hbox->add_child(text_label_);

    auto context = get_context();

    open_button_ = std::make_shared<vecgui::Button>();
    open_button_->set_text(context->translation_server->get_translation("view release"));
    open_button_->set_container_sizing_v(vecgui::ContainerSizingFlag::ShrinkCenter);
    hbox->add_child(open_button_);

    open_button_->on_triggered.connect([this] {
        if (!release_url_.empty()) {
            open_url(release_url_);
        }
    });

    close_button_ = std::make_shared<vecgui::Button>();
    close_button_->set_text("×");
    close_button_->set_flat(true);
    close_button_->set_custom_minimum_size({32, 0});
    close_button_->set_container_sizing_v(vecgui::ContainerSizingFlag::ShrinkCenter);
    hbox->add_child(close_button_);

    close_button_->on_triggered.connect([this] { set_visibility(false); });

    apply_style();
    set_visibility(false);
}

void UpdateBanner::on_update(double dt) {
    if (visible_) {
        apply_style();
    }
}

void UpdateBanner::apply_style() {
    auto context = get_context();
    if (!context || !card_) {
        return;
    }

    auto default_theme = context->default_resource->get_default_theme();
    vecgui::StyleBox box = default_theme->popup_menu.background;
    box.corner_radius = 12.0f;
    card_->theme_override_bg = box;

    if (indicator_) {
        vecgui::StyleBox dot_box;
        dot_box.bg_color = GREEN;
        dot_box.border_width = 0.0f;
        dot_box.corner_radius = 5.0f;
        indicator_->theme_override_bg_ = dot_box;
    }
}

void UpdateBanner::show_update(const std::string& version, const std::string& release_url) {
    latest_version_ = version;
    release_url_ = release_url;

    auto context = get_context();
    if (context && text_label_) {
        text_label_->set_text(context->translation_server->get_translation("new version available") + latest_version_);
    }
    if (context && open_button_) {
        open_button_->set_text(context->translation_server->get_translation("view release"));
    }

    apply_style();
    set_visibility(true);
}
