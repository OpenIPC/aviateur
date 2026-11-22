#include "control_panel.h"

#include <vecgui/resources/default_resource.h>
#include <optional>

#include "settings_tab.h"

namespace {

/// Majestic keys shown in the drone settings panel.
constexpr std::array DRONE_SETTING_KEYS{"video0.codec",
                                        "video0.size",
                                        "video0.fps",
                                        "video0.bitrate",
                                        "video0.gopSize",
                                        "video0.rcMode",
                                        "isp.exposure",
                                        "outgoing.server"};

/// Changing these keys cuts the video stream.
constexpr std::array VIDEO_CUTTING_KEYS{"outgoing.server", "video0.codec", "video0.size"};

nlohmann::json::json_pointer to_json_pointer(const std::string &dotted_key) {
    std::string pointer = "/" + dotted_key;
    std::ranges::replace(pointer, '.', '/');
    return nlohmann::json::json_pointer(pointer);
}

std::string setting_to_text(const nlohmann::json &value) {
    if (value.is_string()) {
        return value.get<std::string>();
    }
    if (value.is_null()) {
        return "";
    }
    return value.dump();
}

/// Keeps string keys as strings. Otherwise sends numbers and booleans typed, and anything else as a string.
nlohmann::json text_to_setting(const std::string &text, const nlohmann::json &loaded) {
    if (loaded.is_string()) {
        return text;
    }
    auto parsed = nlohmann::json::parse(text, nullptr, false);
    if (parsed.is_number() || parsed.is_boolean()) {
        return parsed;
    }
    return text;
}

} // namespace

void ControlPanel::update_dongle_list(const std::shared_ptr<vecgui::MenuButton> &menu_button,
                                      std::string &dongle_name) {
    auto menu = menu_button->get_popup_menu().lock();

    devices_ = GuiInterface::GetDeviceList();

    menu->clear_items();

    bool previous_device_exists = false;
    for (const auto &d : devices_) {
        if (d.matches_saved_name(dongle_name)) {
            previous_device_exists = true;
            // Upgrade a legacy id-only name to the current display name.
            dongle_name = d.display_name;
        }
        menu->create_item(d.display_name);
    }

    if (!previous_device_exists) {
        dongle_name = "";
    }
}

void ControlPanel::update_start_button_looking(std::shared_ptr<vecgui::Button> play_button, bool start_status) const {
    play_button->theme_override_normal = vecgui::StyleBox();
    play_button->theme_override_pressed = vecgui::StyleBox();
    play_button->theme_override_hovered = vecgui::StyleBox();

    auto context = get_context();

    if (!start_status) {
        play_button->theme_override_normal.value().bg_color = RED;
        play_button->theme_override_pressed.value().bg_color = RED;
        play_button->theme_override_hovered.value().bg_color = RED.apply_value(1.1);
        play_button->set_text(context->translation_server->get_translation("stop") + " (F5)");
    } else {
        play_button->theme_override_normal.value().bg_color = GREEN;
        play_button->theme_override_pressed.value().bg_color = GREEN;
        play_button->theme_override_hovered.value().bg_color = GREEN.apply_value(1.1);
        play_button->set_text(context->translation_server->get_translation("start") + " (F5)");
    }
}

void ControlPanel::update_adapter_start_button_looking(bool start_status) const {
    update_start_button_looking(play_button_, start_status);
}

void ControlPanel::update_apfpv_start_button_looking(bool start_status) const {
    apfpv_play_button_->theme_override_normal = vecgui::StyleBox();
    apfpv_play_button_->theme_override_pressed = vecgui::StyleBox();

    auto context = get_context();

    if (!start_status) {
        apfpv_play_button_->theme_override_normal.value().bg_color = RED;
        apfpv_play_button_->theme_override_pressed.value().bg_color = RED;
        apfpv_play_button_->set_text(context->translation_server->get_translation("stop") + " (F5)");
        apfpv_item_mask_->show();
    } else {
        apfpv_play_button_->theme_override_normal.value().bg_color = GREEN;
        apfpv_play_button_->theme_override_pressed.value().bg_color = GREEN;
        apfpv_play_button_->set_text(context->translation_server->get_translation("start") + " (F5)");
        apfpv_item_mask_->hide();
    }
}

void ControlPanel::show_drone_settings(const nlohmann::json &config) {
    drone_settings_loaded_.clear();
    for (size_t i = 0; i < DRONE_SETTING_KEYS.size(); i++) {
        const std::string key = DRONE_SETTING_KEYS[i];
        auto pointer = to_json_pointer(key);
        nlohmann::json value;
        if (config.contains(pointer)) {
            value = config[pointer];
        }
        drone_settings_loaded_[key] = value;
        drone_setting_edits_[i]->set_text(setting_to_text(value));
    }
}

nlohmann::json ControlPanel::collect_drone_setting_changes(bool &cuts_video) const {
    cuts_video = false;
    nlohmann::json changes = nlohmann::json::object();
    for (size_t i = 0; i < DRONE_SETTING_KEYS.size(); i++) {
        const std::string key = DRONE_SETTING_KEYS[i];
        const auto text = drone_setting_edits_[i]->get_text();
        const auto &loaded = drone_settings_loaded_.at(key);
        // An empty field would delete the key on the drone. Leave it alone instead.
        if (text.empty() || text == setting_to_text(loaded)) {
            continue;
        }
        changes[to_json_pointer(key)] = text_to_setting(text, loaded);
        if (std::ranges::find(VIDEO_CUTTING_KEYS, key) != VIDEO_CUTTING_KEYS.end()) {
            cuts_video = true;
        }
    }
    return changes;
}

void ControlPanel::on_ready() {
    auto &ini = GuiInterface::Instance().ini_;
    dongle_name_ = ini[CONFIG_WIFI][WIFI_DEVICE];
    channel = std::stoi(ini[CONFIG_WIFI][WIFI_CHANNEL]);
    channelWidthMode = std::stoi(ini[CONFIG_WIFI][WIFI_CHANNEL_WIDTH_MODE]);
    link_id = std::stoul(ini[CONFIG_WIFI][WIFI_LINK_ID]);
    GuiInterface::Instance().link_id_ = link_id;
    keyPath = ini[CONFIG_WIFI][WIFI_GS_KEY];

    const int tab_button_width = 128;
    const int button_height = 48;

    tab_container_ = std::make_shared<vecgui::TabContainer>();
    tab_container_->set_tab_width(tab_button_width);
    tab_container_->set_tab_height(button_height);
    tab_container_->set_tab_alignment(vecgui::TabAlignment::Center);
    tab_container_->theme_override_tab_bg = vecgui::StyleBox::from_empty();
    add_child(tab_container_);

    // Channel tab
    {
        auto margin_container = std::make_shared<vecgui::MarginContainer>();
        margin_container->set_margin_all(8);
        margin_container->name = get_context()->translation_server->get_translation("channel");
        tab_container_->add_child(margin_container);

        auto top_vbox = std::make_shared<vecgui::VBoxContainer>();
        top_vbox->set_separation(8);
        margin_container->add_child(top_vbox);

        auto masked_container = std::make_shared<vecgui::Container>();
        top_vbox->add_child(masked_container);

        channel_grid_ = std::make_shared<vecgui::GridContainer>();
        channel_grid_->set_column_limit(2);
        channel_grid_->set_separation(8);
        channel_grid_->set_container_sizing_v(vecgui::ContainerSizingFlag::ShrinkStart);
        masked_container->add_child(channel_grid_);

        {
            auto hbox_container = std::make_shared<vecgui::HBoxContainer>();
            hbox_container->set_custom_minimum_size({0, button_height});
            hbox_container->set_separation(8);
            hbox_container->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            channel_grid_->add_child(hbox_container);

            auto label = std::make_shared<vecgui::Label>();
            label->set_text(get_context()->translation_server->get_translation("device"));
            hbox_container->add_child(label);

            dongle_menu_button_ = std::make_shared<vecgui::MenuButton>();
            dongle_menu_button_->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            hbox_container->add_child(dongle_menu_button_);

            // Do this before setting dongle button text.
            update_dongle_list(dongle_menu_button_, dongle_name_.value());
            dongle_menu_button_->set_text(dongle_name_.value());

            auto callback = [this](uint32_t) {
                dongle_name_ = dongle_menu_button_->get_selected_item_text();
                GuiInterface::Instance().ini_[CONFIG_WIFI][WIFI_DEVICE] = *dongle_name_;
            };
            dongle_menu_button_->on_item_selected.connect(callback);

            refresh_dongle_button_ = std::make_shared<vecgui::Button>();
            auto icon =
                std::make_shared<vecgui::VectorImage>(get_context(), vecgui::get_asset_dir("Refresh.svg"), true);
            refresh_dongle_button_->set_icon_normal(icon);
            refresh_dongle_button_->set_text("");
            refresh_dongle_button_->set_custom_minimum_size({button_height, button_height});
            hbox_container->add_child(refresh_dongle_button_);

            auto callback2 = [this] { update_dongle_list(dongle_menu_button_, dongle_name_.value()); };
            refresh_dongle_button_->on_triggered.connect(callback2);
        }

        {
            auto hbox_container = std::make_shared<vecgui::HBoxContainer>();
            hbox_container->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            hbox_container->set_custom_minimum_size({0, button_height});
            channel_grid_->add_child(hbox_container);

            auto label = std::make_shared<vecgui::Label>();
            label->set_text(get_context()->translation_server->get_translation("channel"));
            hbox_container->add_child(label);

            channel_button_ = std::make_shared<vecgui::MenuButton>();
            channel_button_->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            hbox_container->add_child(channel_button_);

            {
                auto channel_menu = channel_button_->get_popup_menu();

                auto callback = [this](uint32_t) {
                    const auto meta = channel_button_->get_selected_item_meta();
                    channel = std::stoi(meta);
                    GuiInterface::Instance().ini_[CONFIG_WIFI][WIFI_CHANNEL] = meta;
                };
                channel_button_->on_item_selected.connect(callback);

                uint32_t selected = 0;
                for (const auto &pair : CHANNELS) {
                    channel_menu.lock()->create_item(pair.second);
                    int item_index = channel_menu.lock()->get_item_count() - 1;
                    channel_menu.lock()->set_item_meta(item_index, std::to_string(pair.first));
                    if (channel == pair.first) {
                        selected = item_index;
                    }
                }

                channel_button_->select_item(selected);
            }
        }

        {
            auto hbox_container = std::make_shared<vecgui::HBoxContainer>();
            hbox_container->set_custom_minimum_size({0, button_height});
            channel_grid_->add_child(hbox_container);

            auto label = std::make_shared<vecgui::Label>();
            label->set_text(get_context()->translation_server->get_translation("channel width"));
            hbox_container->add_child(label);

            channel_width_button_ = std::make_shared<vecgui::MenuButton>();
            channel_width_button_->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            hbox_container->add_child(channel_width_button_);

            {
                auto channel_width_menu = channel_width_button_->get_popup_menu();

                auto callback = [this](uint32_t) {
                    auto selected = channel_width_button_->get_selected_item_index();
                    if (selected.has_value()) {
                        channelWidthMode = selected.value();

                        GuiInterface::Instance().ini_[CONFIG_WIFI][WIFI_CHANNEL_WIDTH_MODE] =
                            std::to_string(channelWidthMode);
                    }
                };
                channel_width_button_->on_item_selected.connect(callback);

                uint32_t selected = 0;
                for (auto width : CHANNEL_WIDTHS) {
                    channel_width_menu.lock()->create_item(width);
                    int current_index = channel_width_menu.lock()->get_item_count() - 1;
                    if (channelWidthMode == current_index) {
                        selected = current_index;
                    }
                }
                channel_width_button_->select_item(selected);
            }
        }

        {
            auto hbox_container = std::make_shared<vecgui::HBoxContainer>();
            hbox_container->set_custom_minimum_size({0, button_height});
            hbox_container->set_separation(8);
            hbox_container->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            channel_grid_->add_child(hbox_container);

            auto label = std::make_shared<vecgui::Label>();
            label->set_text(get_context()->translation_server->get_translation("link id"));
            hbox_container->add_child(label);

            link_id_edit_ = std::make_shared<vecgui::TextEdit>();
            link_id_edit_->set_single_line(true);
            link_id_edit_->set_custom_minimum_size({0, button_height});
            link_id_edit_->set_numbers_only(true);
            link_id_edit_->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            link_id_edit_->set_text(std::to_string(link_id));
            hbox_container->add_child(link_id_edit_);

            default_link_id_button_ = std::make_shared<vecgui::Button>();
            default_link_id_button_->set_custom_minimum_size({button_height, button_height});
            default_link_id_button_->set_text(get_context()->translation_server->get_translation("reset"));
            hbox_container->add_child(default_link_id_button_);

            auto callback = [this] {
                link_id = DEFAULT_LINK_ID;
                const auto id_string = std::to_string(DEFAULT_LINK_ID);
                link_id_edit_->set_text(id_string);
                GuiInterface::Instance().link_id_ = link_id;
                GuiInterface::Instance().ini_[CONFIG_WIFI][WIFI_LINK_ID] = id_string;
            };
            default_link_id_button_->on_triggered.connect(callback);
        }

        {
            auto hbox_container = std::make_shared<vecgui::HBoxContainer>();
            hbox_container->set_custom_minimum_size({0, button_height});
            channel_grid_->add_child(hbox_container);

            auto label = std::make_shared<vecgui::Label>();
            label->set_text(get_context()->translation_server->get_translation("key"));
            hbox_container->add_child(label);

            auto text_edit = std::make_shared<vecgui::TextEdit>();
            text_edit->set_editable(false);
            text_edit->set_single_line(true);
            if (keyPath.empty()) {
                text_edit->set_text(get_context()->translation_server->get_translation("default"));
            } else {
                text_edit->set_text(std::filesystem::path(keyPath).filename().string());
            }
            text_edit->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            hbox_container->add_child(text_edit);

            auto file_dialog = std::make_shared<vecgui::FileDialog>();
            add_child(file_dialog);

            if (!keyPath.empty()) {
                auto defaultKeyPath = std::filesystem::absolute(keyPath).string();
                file_dialog->set_default_path(defaultKeyPath);
            }

            auto select_button = std::make_shared<vecgui::Button>();
            select_button->set_custom_minimum_size({button_height, button_height});
            select_button->set_text(get_context()->translation_server->get_translation("open"));

            std::weak_ptr file_dialog_weak = file_dialog;
            std::weak_ptr text_edit_weak = text_edit;
            auto callback = [this, file_dialog_weak, text_edit_weak] {
                auto path = file_dialog_weak.lock()->open();
                if (path.has_value()) {
                    std::filesystem::path p(path.value());
                    text_edit_weak.lock()->set_text(p.filename().string());
                    keyPath = path.value();
                    GuiInterface::Instance().ini_[CONFIG_WIFI][WIFI_GS_KEY] = keyPath;
                }
            };
            select_button->on_triggered.connect(callback);
            hbox_container->add_child(select_button);
        }

        {
            forward_con = std::make_shared<vecgui::CollapseContainer>(vecgui::CollapseButtonType::Check);
            forward_con->set_custom_minimum_size({0, button_height});
            forward_con->set_title(get_context()->translation_server->get_translation("forward"));
            forward_con->set_collapse(true);
            forward_con->set_highlight_color(vecgui::ColorU(147, 115, 165));
            channel_grid_->add_child(forward_con);

            auto vbox_container = std::make_shared<vecgui::VBoxContainer>();
            forward_con->add_child(vbox_container);

            auto hbox_container = std::make_shared<vecgui::HBoxContainer>();
            hbox_container->set_separation(8);
            vbox_container->add_child(hbox_container);

            auto label = std::make_shared<vecgui::Label>();
            label->set_text(get_context()->translation_server->get_translation("target port"));
            hbox_container->add_child(label);

            forward_port_edit = std::make_shared<vecgui::TextEdit>();
            forward_port_edit->set_single_line(true);
            forward_port_edit->set_custom_minimum_size({0, 32});
            forward_port_edit->set_numbers_only(true);
            forward_port_edit->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            forward_port_edit->set_text("");
            hbox_container->add_child(forward_port_edit);

            auto forward_tip = std::make_shared<vecgui::Label>();
            forward_tip->set_text(get_context()->translation_server->get_translation("forward tip"));
            forward_tip->set_font_size(16);
            forward_tip->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            vbox_container->add_child(forward_tip);
        }

        {
            auto alink_con = std::make_shared<vecgui::CollapseContainer>(vecgui::CollapseButtonType::Check);
            alink_con->set_title(get_context()->translation_server->get_translation("alink"));
            alink_con->set_collapse(false);
            // alink_con->set_color(vecgui::ColorU(210, 137, 94));
            top_vbox->add_child(alink_con);

            auto callback2 = [](bool collapsed) { GuiInterface::EnableAlink(!collapsed); };
            alink_con->on_collapsed.connect(callback2);

            auto vbox_container2 = std::make_shared<vecgui::VBoxContainer>();
            alink_con->add_child(vbox_container2);

            auto hbox_container = std::make_shared<vecgui::HBoxContainer>();
            hbox_container->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            vbox_container2->add_child(hbox_container);

            auto label = std::make_shared<vecgui::Label>();
            label->set_text(get_context()->translation_server->get_translation("tx power"));
            hbox_container->add_child(label);

            tx_pwr_label_ = std::make_shared<vecgui::Label>();
            tx_pwr_label_->set_custom_minimum_size({64, 0});
            hbox_container->add_child(tx_pwr_label_);

            tx_pwr_slider_ = std::make_shared<vecgui::Slider>();
            tx_pwr_slider_->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            tx_pwr_slider_->set_integer_mode(true);
            tx_pwr_slider_->set_range(1, 40);
            hbox_container->add_child(tx_pwr_slider_);

            auto callback = [this](float new_value) {
                GuiInterface::SetAlinkTxPower(new_value);
                tx_pwr_label_->set_text(std::to_string(int(round(new_value))) + " mW");
            };
            tx_pwr_slider_->on_value_changed.connect(callback);

            auto alink_tip = std::make_shared<vecgui::Label>();
            alink_tip->set_text(get_context()->translation_server->get_translation("alink tip"));
            alink_tip->set_font_size(16);
            alink_tip->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            vbox_container2->add_child(alink_tip);

            // Set UI according to config
            {
                bool enabled = GuiInterface::Instance().ini_[CONFIG_WIFI][WIFI_ALINK_ENABLED] == "true";
                GuiInterface::EnableAlink(enabled);
                alink_con->set_collapse(!enabled);

                std::string tx_power = GuiInterface::Instance().ini_[CONFIG_WIFI][WIFI_ALINK_TX_POWER];
                tx_pwr_slider_->set_value(std::stoi(tx_power));
            }
        }

        {
            play_button_ = std::make_shared<vecgui::Button>();
            play_button_->set_custom_minimum_size({0, 48});
            play_button_->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            update_start_button_looking(play_button_, true);

            auto callback1 = [this] {
                bool start =
                    play_button_->get_text() == get_context()->translation_server->get_translation("start") + " (F5)";

                GuiInterface::Instance().link_.reset();

                if (start) {
                    bool started_successfully = true;

                    if (dongle_name_.has_value()) {
                        // Check if the device is available.
                        std::optional<DeviceId> target_device_id;
                        for (auto &d : devices_) {
                            if (d.matches_saved_name(*dongle_name_)) {
                                target_device_id = d;
                                break;
                            }
                        }

                        if (target_device_id.has_value()) {
                            std::optional<std::string> forward_port;
                            if (!forward_con->get_collapse()) {
                                if (forward_port_edit->get_text().empty()) {
                                    GuiInterface::Instance().ShowTip("Invalid port for RTP forwarding", true);
                                    started_successfully = false;
                                } else {
                                    forward_port = forward_port_edit->get_text();
                                }
                            }

                            if (!link_id_edit_->get_text().empty()) {
                                link_id = std::stoul(link_id_edit_->get_text());
                                GuiInterface::Instance().link_id_ = link_id;
                                GuiInterface::Instance().ini_[CONFIG_WIFI][WIFI_LINK_ID] = link_id_edit_->get_text();
                            } else {
                                GuiInterface::Instance().ShowTip("Invalid link ID", true);
                                started_successfully = false;
                            }

                            bool res = GuiInterface::Start(target_device_id.value(),
                                                           channel,
                                                           channelWidthMode,
                                                           keyPath,
                                                           forward_port);

                            if (!res) {
                                GuiInterface::Instance().ShowTip("Device failed to start", true);
                                started_successfully = false;
                            }
                        } else {
                            GuiInterface::Instance().ShowTip("Null device", true);
                            started_successfully = false;
                        }
                    }

                    if (!started_successfully) {
                        start = false;
                        GuiInterface::Stop();
                    }
                } else {
                    GuiInterface::Stop();
                }

                update_start_button_looking(play_button_, !start);
                channel_grid_->set_input_enabled(!start);
            };
            play_button_->on_triggered.connect(callback1);
            play_button_->set_container_sizing_v(vecgui::ContainerSizingFlag::ShrinkEnd);
            top_vbox->add_child(play_button_);
        }
    }

    // APFPV tab
    {
        auto &apfpv_ini = GuiInterface::Instance().ini_[CONFIG_APFPV];

        auto margin_container = std::make_shared<vecgui::MarginContainer>();
        margin_container->set_margin_all(8);
        margin_container->name = get_context()->translation_server->get_translation("apfpv");
        tab_container_->add_child(margin_container);

        auto top_vbox = std::make_shared<vecgui::VBoxContainer>();
        top_vbox->set_separation(8);
        margin_container->add_child(top_vbox);

        auto masked_container = std::make_shared<vecgui::Container>();
        top_vbox->add_child(masked_container);

        auto grid = std::make_shared<vecgui::GridContainer>();
        grid->set_column_limit(2);
        grid->set_separation(8);
        grid->container_sizing.flag_v = vecgui::ContainerSizingFlag::ShrinkStart;
        masked_container->add_child(grid);

        apfpv_item_mask_ = std::make_shared<vecgui::Panel>();
        vecgui::StyleBox new_theme;
        new_theme.bg_color = vecgui::ColorU(0, 0, 0, 150);
        new_theme.border_width = 0;
        new_theme.corner_radius = 0;
        new_theme.border_color = vecgui::ColorU(0, 0, 0);
        apfpv_item_mask_->theme_override_bg_ = new_theme;
        masked_container->add_child(apfpv_item_mask_);
        apfpv_item_mask_->hide();

        auto add_text_field = [this, &grid, button_height](const std::string &tag, const std::string &value) {
            auto hbox_container = std::make_shared<vecgui::HBoxContainer>();
            hbox_container->set_custom_minimum_size({0, button_height});
            hbox_container->set_separation(8);
            hbox_container->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
            grid->add_child(hbox_container);

            auto label = std::make_shared<vecgui::Label>();
            label->set_text(get_context()->translation_server->get_translation(tag));
            hbox_container->add_child(label);

            auto edit = std::make_shared<vecgui::TextEdit>();
            edit->set_custom_minimum_size({0, button_height});
            edit->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
            edit->set_text(value);
            hbox_container->add_child(edit);
            return edit;
        };

        apfpv_port_edit_ = add_text_field("port", apfpv_ini[APFPV_PORT]);
        apfpv_port_edit_->set_numbers_only(true);

        {
            auto hbox_container = std::make_shared<vecgui::HBoxContainer>();
            hbox_container->set_custom_minimum_size({0, button_height});
            hbox_container->set_separation(8);
            hbox_container->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
            grid->add_child(hbox_container);

            auto label = std::make_shared<vecgui::Label>();
            label->set_text(get_context()->translation_server->get_translation("codec"));
            hbox_container->add_child(label);

            apfpv_codec_button_ = std::make_shared<vecgui::MenuButton>();
            apfpv_codec_button_->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
            hbox_container->add_child(apfpv_codec_button_);

            auto menu = apfpv_codec_button_->get_popup_menu().lock();
            uint32_t selected = 0;
            for (auto codec : APFPV_CODECS) {
                menu->create_item(codec);
                if (apfpv_ini[APFPV_CODEC] == codec) {
                    selected = menu->get_item_count() - 1;
                }
            }
            apfpv_codec_button_->select_item(selected);

            auto callback = [this](uint32_t) {
                GuiInterface::Instance().ini_[CONFIG_APFPV][APFPV_CODEC] =
                    apfpv_codec_button_->get_selected_item_text();
            };
            apfpv_codec_button_->on_item_selected.connect(callback);
        }

        apfpv_drone_address_edit_ = add_text_field("drone address", apfpv_ini[APFPV_DRONE_ADDRESS]);
        apfpv_user_edit_ = add_text_field("majestic user", apfpv_ini[APFPV_MAJESTIC_USER]);
        apfpv_password_edit_ = add_text_field("majestic password", apfpv_ini[APFPV_MAJESTIC_PASSWORD]);

        apfpv_no_packet_timer_ = std::make_shared<vecgui::Timer>();
        add_child(apfpv_no_packet_timer_);
        auto no_packet_callback = [] {
            if (GuiInterface::Instance().apfpv_link_ && GuiInterface::Instance().GetRtpPktCount() == 0) {
                GuiInterface::Instance().ShowTip("apfpv no packets", true);
            }
        };
        apfpv_no_packet_timer_->on_timeout.connect(no_packet_callback);

        // Drone settings
        {
            auto scroll_container = std::make_shared<vecgui::ScrollContainer>();
            scroll_container->enable_hscroll(false);
            scroll_container->container_sizing.flag_v = vecgui::ContainerSizingFlag::Fill;
            top_vbox->add_child(scroll_container);

            auto masked_settings = std::make_shared<vecgui::Container>();
            masked_settings->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
            scroll_container->add_child(masked_settings);

            auto vbox = std::make_shared<vecgui::VBoxContainer>();
            vbox->set_separation(8);
            masked_settings->add_child(vbox);

            auto title_label = std::make_shared<vecgui::Label>();
            title_label->set_text(get_context()->translation_server->get_translation("drone settings"));
            vbox->add_child(title_label);

            drone_settings_status_label_ = std::make_shared<vecgui::Label>();
            drone_settings_status_label_->set_text("");
            drone_settings_status_label_->set_word_wrap(true);
            drone_settings_status_label_->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
            vbox->add_child(drone_settings_status_label_);

            auto settings_grid = std::make_shared<vecgui::GridContainer>();
            settings_grid->set_column_limit(2);
            settings_grid->set_separation(8);
            settings_grid->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
            vbox->add_child(settings_grid);

            for (auto key : DRONE_SETTING_KEYS) {
                auto hbox_container = std::make_shared<vecgui::HBoxContainer>();
                hbox_container->set_custom_minimum_size({0, button_height});
                hbox_container->set_separation(8);
                hbox_container->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
                settings_grid->add_child(hbox_container);

                auto label = std::make_shared<vecgui::Label>();
                label->set_text(key);
                hbox_container->add_child(label);

                auto edit = std::make_shared<vecgui::TextEdit>();
                edit->set_custom_minimum_size({0, button_height});
                edit->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
                hbox_container->add_child(edit);

                drone_setting_edits_.push_back(edit);
                drone_settings_loaded_[key] = nullptr;
            }

            drone_settings_save_button_ = std::make_shared<vecgui::Button>();
            drone_settings_save_button_->set_custom_minimum_size({0, button_height});
            drone_settings_save_button_->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
            drone_settings_save_button_->set_text(get_context()->translation_server->get_translation("save"));
            vbox->add_child(drone_settings_save_button_);

            drone_settings_confirm_box_ = std::make_shared<vecgui::VBoxContainer>();
            drone_settings_confirm_box_->set_separation(8);
            drone_settings_confirm_box_->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
            drone_settings_confirm_box_->hide();
            vbox->add_child(drone_settings_confirm_box_);

            auto warning_label = std::make_shared<vecgui::Label>();
            warning_label->set_word_wrap(true);
            warning_label->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
            warning_label->set_text(get_context()->translation_server->get_translation("drone settings cut video"));
            drone_settings_confirm_box_->add_child(warning_label);

            auto confirm_hbox = std::make_shared<vecgui::HBoxContainer>();
            confirm_hbox->set_separation(8);
            confirm_hbox->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
            drone_settings_confirm_box_->add_child(confirm_hbox);

            auto confirm_button = std::make_shared<vecgui::Button>();
            confirm_button->set_custom_minimum_size({0, button_height});
            confirm_button->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
            confirm_button->set_text(get_context()->translation_server->get_translation("save anyway"));
            confirm_button->theme_override_normal = vecgui::StyleBox();
            confirm_button->theme_override_normal.value().bg_color = RED;
            confirm_hbox->add_child(confirm_button);

            auto cancel_button = std::make_shared<vecgui::Button>();
            cancel_button->set_custom_minimum_size({0, button_height});
            cancel_button->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
            cancel_button->set_text(get_context()->translation_server->get_translation("cancel"));
            confirm_hbox->add_child(cancel_button);

            auto write_changes = [this](const nlohmann::json &changes) {
                drone_settings_status_label_->set_text(get_context()->translation_server->get_translation("saving"));
                GuiInterface::MajesticWriteConfig(changes);
            };

            auto save_callback = [this, write_changes] {
                bool cuts_video = false;
                auto changes = collect_drone_setting_changes(cuts_video);
                if (changes.empty()) {
                    GuiInterface::Instance().ShowTip("drone settings unchanged", false);
                    return;
                }
                if (cuts_video) {
                    pending_drone_changes_ = changes;
                    drone_settings_save_button_->hide();
                    drone_settings_confirm_box_->show();
                    return;
                }
                write_changes(changes);
            };
            drone_settings_save_button_->on_triggered.connect(save_callback);

            auto confirm_callback = [this, write_changes] {
                drone_settings_confirm_box_->hide();
                drone_settings_save_button_->show();
                write_changes(pending_drone_changes_);
            };
            confirm_button->on_triggered.connect(confirm_callback);

            auto cancel_callback = [this] {
                drone_settings_confirm_box_->hide();
                drone_settings_save_button_->show();
            };
            cancel_button->on_triggered.connect(cancel_callback);

            drone_settings_mask_ = std::make_shared<vecgui::Panel>();
            drone_settings_mask_->theme_override_bg_ = new_theme;
            masked_settings->add_child(drone_settings_mask_);

            auto on_config = [this](bool ok, std::string error, nlohmann::json config) {
                auto translation_server = get_context()->translation_server;
                if (!ok) {
                    drone_settings_status_label_->set_text(
                        translation_server->get_translation("drone settings read failed") + ": " + error);
                    return;
                }
                show_drone_settings(config);
                drone_settings_status_label_->set_text(translation_server->get_translation("drone settings loaded"));
            };
            GuiInterface::Instance().on_majestic_config.connect(on_config);

            auto on_write = [this](bool ok, std::string error, std::vector<std::string> mismatched_keys) {
                auto translation_server = get_context()->translation_server;
                if (!ok) {
                    std::string text = translation_server->get_translation("drone settings save failed") + ": " + error;
                    for (const auto &key : mismatched_keys) {
                        text += " " + key;
                    }
                    drone_settings_status_label_->set_text(text);
                    GuiInterface::Instance().ShowTip("drone settings save failed", true);
                } else {
                    drone_settings_status_label_->set_text(translation_server->get_translation("drone settings saved"));
                    GuiInterface::Instance().ShowTip("drone settings saved", false);
                }
                // Refresh the baseline so the next save compares against what the drone holds.
                GuiInterface::MajesticReadConfig();
            };
            GuiInterface::Instance().on_majestic_write.connect(on_write);
        }

        {
            apfpv_play_button_ = std::make_shared<vecgui::Button>();
            apfpv_play_button_->set_custom_minimum_size({0, 48});
            apfpv_play_button_->container_sizing.flag_h = vecgui::ContainerSizingFlag::Fill;
            update_apfpv_start_button_looking(true);

            auto callback = [this] {
                bool start = apfpv_play_button_->get_text() ==
                             get_context()->translation_server->get_translation("start") + " (F5)";

                if (start) {
                    auto &ini = GuiInterface::Instance().ini_[CONFIG_APFPV];
                    ini[APFPV_PORT] = apfpv_port_edit_->get_text();
                    ini[APFPV_DRONE_ADDRESS] = apfpv_drone_address_edit_->get_text();
                    ini[APFPV_MAJESTIC_USER] = apfpv_user_edit_->get_text();
                    ini[APFPV_MAJESTIC_PASSWORD] = apfpv_password_edit_->get_text();

                    if (ini[APFPV_PORT].empty()) {
                        GuiInterface::Instance().ShowTip("Invalid port", true);
                        start = false;
                    } else if (!GuiInterface::StartApfpv(
                                   std::stoi(ini[APFPV_PORT]), ini[APFPV_CODEC], ini[APFPV_DRONE_ADDRESS])) {
                        GuiInterface::Instance().ShowTip("Failed to bind UDP port " + ini[APFPV_PORT], true);
                        start = false;
                    } else {
                        GuiInterface::MajesticConnect(ini[APFPV_DRONE_ADDRESS],
                                                      ini[APFPV_MAJESTIC_USER],
                                                      ini[APFPV_MAJESTIC_PASSWORD]);
                        drone_settings_status_label_->set_text(
                            get_context()->translation_server->get_translation("loading"));
                        drone_settings_mask_->hide();
                        GuiInterface::MajesticReadConfig();
                        apfpv_no_packet_timer_->start_timer(3);
                    }
                } else {
                    apfpv_no_packet_timer_->stop();
                    GuiInterface::StopApfpv();
                    drone_settings_confirm_box_->hide();
                    drone_settings_save_button_->show();
                    drone_settings_mask_->show();
                }

                update_apfpv_start_button_looking(!start);
            };
            apfpv_play_button_->on_triggered.connect(callback);
            top_vbox->add_child(apfpv_play_button_);
        }
    }

    // Video tab
    {
        video_tab_->name = get_context()->translation_server->get_translation("video");
        tab_container_->add_child(video_tab_);
    }

#ifndef NDEBUG
    // Test tab
    {
        auto margin_container = std::make_shared<vecgui::MarginContainer>();
        margin_container->set_margin_all(8);
        margin_container->name = get_context()->translation_server->get_translation("local test");
        tab_container_->add_child(margin_container);

        auto grid = std::make_shared<vecgui::GridContainer>();
        grid->set_separation(8);
        margin_container->add_child(grid);

        auto con = std::make_shared<vecgui::Container>();
        con->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        grid->add_child(con);

        udp_blockable_container_ = std::make_shared<vecgui::VBoxContainer>();
        con->add_child(udp_blockable_container_);

        auto hbox_container = std::make_shared<vecgui::HBoxContainer>();
        udp_blockable_container_->add_child(hbox_container);

        auto label = std::make_shared<vecgui::Label>();
        label->set_text(get_context()->translation_server->get_translation("port"));
        hbox_container->add_child(label);

        local_listener_port_edit_ = std::make_shared<vecgui::TextEdit>();
        local_listener_port_edit_->set_single_line(true);
        local_listener_port_edit_->set_editable(true);
        local_listener_port_edit_->set_numbers_only(true);
        local_listener_port_edit_->set_text(GuiInterface::Instance().ini_[CONFIG_LOCALHOST][CONFIG_LOCALHOST_PORT]);
        local_listener_port_edit_->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        hbox_container->add_child(local_listener_port_edit_);

        {
            auto hbox_container = std::make_shared<vecgui::HBoxContainer>();
            hbox_container->set_separation(8);
            udp_blockable_container_->add_child(hbox_container);

            auto label = std::make_shared<vecgui::Label>();
            label->set_text(get_context()->translation_server->get_translation("codec"));
            hbox_container->add_child(label);

            auto codec_menu_button = std::make_shared<vecgui::MenuButton>();
            codec_menu_button->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            codec_menu_button->set_text(GuiInterface::Instance().rtp_codec_);
            hbox_container->add_child(codec_menu_button);

            auto menu = codec_menu_button->get_popup_menu().lock();

            menu->create_item("H264");
            menu->create_item("H265");

            auto callback = [this](uint32_t item_index) {
                if (item_index == 0) {
                    GuiInterface::Instance().rtp_codec_ = "H264";
                }
                if (item_index == 1) {
                    GuiInterface::Instance().rtp_codec_ = "H265";
                }
            };
            codec_menu_button->on_item_selected.connect(callback);

            if (GuiInterface::Instance().rtp_codec_ == "H264") {
                codec_menu_button->select_item(0);
            } else {
                codec_menu_button->select_item(1);
            }
        }

        {
            play_port_button_ = std::make_shared<vecgui::Button>();
            play_port_button_->set_custom_minimum_size({0, 48});
            play_port_button_->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            update_start_button_looking(play_port_button_, true);

            auto callback1 = [this] {
                bool start = play_port_button_->get_text() ==
                             get_context()->translation_server->get_translation("start") + " (F5)";

                if (start) {
                    std::string port = local_listener_port_edit_->get_text();

                    GuiInterface::Instance().NotifyRtpStream(96,
                                                             0,
                                                             std::stoi(port),
                                                             GuiInterface::Instance().rtp_codec_);

                    GuiInterface::Instance().ini_[CONFIG_LOCALHOST][CONFIG_LOCALHOST_PORT] = port;
                } else {
                    GuiInterface::Instance().EmitUrlStreamShouldStop();
                }

                update_start_button_looking(play_port_button_, !start);
                udp_blockable_container_->set_input_enabled(!start);
            };

            play_port_button_->on_triggered.connect(callback1);
            grid->add_child(play_port_button_);
        }
    }
#endif

    // Settings tab
    {
        auto margin_container = std::make_shared<SettingsContainer>();
        margin_container->name = get_context()->translation_server->get_translation("settings");
        tab_container_->add_child(margin_container);
    }
}

void ControlPanel::on_input(vecgui::InputEvent &event) {
    if (event.type == vecgui::InputEventType::Key) {
        auto key_args = event.args.key;

        if (key_args.key == vecgui::KeyCode::F5) {
            if (key_args.pressed) {
                if (tab_container_->get_current_tab().has_value()) {
                    // Tab order: channel, APFPV, video, local test (debug builds only), settings.
                    const auto tab = tab_container_->get_current_tab().value();
                    if (tab == 0) {
                        play_button_->trigger();
                    } else if (tab == 1) {
                        apfpv_play_button_->trigger();
                    } else if (tab == 3 && play_port_button_) {
                        play_port_button_->trigger();
                    }
                }
            }
        }
    }
}
