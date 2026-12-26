#pragma once

#include <vecgui/app.h>

#include "../player/video_player.h"
#include "tip_label.h"
#include "update_banner.h"

class SignalBar;
class GstDecoder;

class PlayerRect final : public vecgui::TextureRect {
public:
    std::shared_ptr<VideoPlayer> player_;

    // Latest SDP/URL received from the stream signal (guarded by play_mutex_).
    std::string play_url_;
    // SDP/URL currently used by the active player instance; compared with play_url_ to detect codec/PT changes.
    std::string active_play_url_;
    std::mutex play_mutex_;

    bool playing_ = false;

    bool force_software_decoding = false;
    bool is_muted_ = false;

    std::shared_ptr<vecgui::VectorImage> logo_;
    std::shared_ptr<vecgui::RenderImage> render_image_;

    std::shared_ptr<TipLabel> tip_label_;

    std::shared_ptr<UpdateBanner> update_banner_;

    bool is_recording = false;
    bool auto_record_started_for_stream_ = false;
    std::chrono::time_point<std::chrono::steady_clock> auto_record_ready_since_{};
    std::chrono::time_point<std::chrono::steady_clock> next_auto_record_retry_time_{};

    std::chrono::time_point<std::chrono::steady_clock> record_start_time;

    std::shared_ptr<vecgui::Timer> rx_status_update_timer;

    std::shared_ptr<vecgui::MarginContainer> hud_margin_container_;
    std::shared_ptr<vecgui::VBoxContainer> hud_container_;

    std::shared_ptr<vecgui::MarginContainer> record_indicator_;
    std::shared_ptr<vecgui::MarginContainer> record_badge_card_;
    std::shared_ptr<vecgui::Panel> record_dot_;
    std::shared_ptr<vecgui::Label> record_status_label_;

    std::shared_ptr<vecgui::Label> bitrate_label_;

    std::shared_ptr<vecgui::Label> decoder_label_;

    std::shared_ptr<vecgui::Label> pl_label_;

    std::shared_ptr<vecgui::Label> fec_label_;

    std::shared_ptr<vecgui::Label> jitter_label_;

    std::vector<std::shared_ptr<SignalBar>> link_score_bars_;

    std::shared_ptr<vecgui::Label> video_info_label_;

    std::shared_ptr<vecgui::Label> render_fps_label_;

    std::shared_ptr<vecgui::Button> video_stabilization_button_;
    std::shared_ptr<vecgui::Button> low_light_enhancement_button_;

    // std::shared_ptr<vecgui::Button> control_panel_button_;

    std::shared_ptr<vecgui::Button> record_button_;

    // Record when the signal had been lost.
    std::chrono::time_point<std::chrono::steady_clock> signal_lost_time_;

    void show_red_tip(std::string tip);

    void show_green_tip(std::string tip);

    void on_input(vecgui::InputEvent &event) override;

    void on_ready() override;

    void on_update(double dt) override;

    void on_draw() override;

    void start_playing(const std::string &url);

    void stop_playing();
};
