#pragma once

#include <vecgui/app.h>
#include <optional>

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
    /// Fires once after start to warn when no packets arrived.
    std::shared_ptr<vecgui::Timer> apfpv_no_packet_timer_;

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

    /// Presses `play_button` if it currently shows "stop". Modes share one player, so only one may run.
    void stop_if_running(const std::shared_ptr<vecgui::Button> &play_button) const;

    void on_ready() override;

    void on_input(vecgui::InputEvent& event) override;
};
