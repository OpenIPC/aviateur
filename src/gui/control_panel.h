#pragma once

#include <vecgui/app.h>
#include <optional>

#include <map>

#include "../gui_interface.h"

class ControlPanel : public vecgui::Container {
public:
    std::shared_ptr<vecgui::MenuButton> dongle_menu_button_;
    std::shared_ptr<vecgui::MenuButton> channel_button_;
    std::shared_ptr<vecgui::MenuButton> channel_width_button_;
    std::shared_ptr<vecgui::Button> refresh_dongle_button_;

    std::shared_ptr<vecgui::Label> tx_pwr_label_;
    std::shared_ptr<vecgui::Slider> tx_pwr_slider_;

    std::optional<std::string> dongle_name_;

    uint32_t channel = 0;
    uint32_t channelWidthMode = 0;
    uint32_t link_id = DEFAULT_LINK_ID;
    std::string keyPath;

    std::shared_ptr<vecgui::TextEdit> link_id_edit_;
    std::shared_ptr<vecgui::Button> default_link_id_button_;

    std::shared_ptr<vecgui::CollapseContainer> forward_con;
    std::shared_ptr<vecgui::TextEdit> forward_port_edit;

    std::shared_ptr<vecgui::Button> play_button_;
    std::shared_ptr<vecgui::GridContainer> channel_grid_;

    std::shared_ptr<vecgui::Button> apfpv_play_button_;
    std::shared_ptr<vecgui::Panel> apfpv_item_mask_;
    std::shared_ptr<vecgui::TextEdit> apfpv_port_edit_;
    std::shared_ptr<vecgui::MenuButton> apfpv_codec_button_;
    std::shared_ptr<vecgui::TextEdit> apfpv_drone_address_edit_;
    std::shared_ptr<vecgui::TextEdit> apfpv_user_edit_;
    std::shared_ptr<vecgui::TextEdit> apfpv_password_edit_;
    /// Fires once after start to warn when no packets arrived.
    std::shared_ptr<vecgui::Timer> apfpv_no_packet_timer_;

    /// Covers the drone settings while APFPV is stopped.
    std::shared_ptr<vecgui::Panel> drone_settings_mask_;
    std::shared_ptr<vecgui::Label> drone_settings_status_label_;
    /// One edit per key in DRONE_SETTING_KEYS, same order.
    std::vector<std::shared_ptr<vecgui::TextEdit>> drone_setting_edits_;
    /// Values as last read from the drone, keyed by dotted key. Save sends only keys whose text differs.
    std::map<std::string, nlohmann::json> drone_settings_loaded_;
    std::shared_ptr<vecgui::Button> drone_settings_save_button_;
    /// Asks before saving keys that cut video.
    std::shared_ptr<vecgui::VBoxContainer> drone_settings_confirm_box_;
    nlohmann::json pending_drone_changes_;

    std::shared_ptr<vecgui::Button> play_port_button_;
    std::shared_ptr<vecgui::TextEdit> local_listener_port_edit_;
    std::shared_ptr<vecgui::VBoxContainer> udp_blockable_container_;
    std::string local_listener_codec;

    std::shared_ptr<vecgui::TabContainer> tab_container_;
    std::shared_ptr<vecgui::MarginContainer> video_tab_;

    std::vector<DeviceId> devices_;

    void update_dongle_list(const std::shared_ptr<vecgui::MenuButton>& menu_button, std::string& dongle_name);

    void update_start_button_looking(std::shared_ptr<vecgui::Button> play_button, bool start_status) const;

    void update_adapter_start_button_looking(bool start_status) const;

    void update_apfpv_start_button_looking(bool start_status) const;

    void show_drone_settings(const nlohmann::json& config);

    /// Changed keys as a nested object. Empty when nothing changed.
    nlohmann::json collect_drone_setting_changes(bool& cuts_video) const;

    void on_ready() override;

    void on_input(vecgui::InputEvent& event) override;
};
