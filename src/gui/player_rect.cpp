#include "player_rect.h"

#include "../gui_interface.h"
#include "control_panel.h"
#include "src/player/ffmpeg/video_player.h"

constexpr uint32_t HUD_LABEL_FONT_SIZE = 20;

class SignalBar : public vecgui::ProgressBar {
    void on_ready() override {
        set_lerp_enabled(true);
        set_label_visibility(false);
    }

    void on_update(double dt) override {
        auto default_theme = get_context()->default_resource->get_default_theme();
        theme_progress = default_theme->progress_bar.fill;

        const double range = max_value - min_value;
        const double ratio = range > 0.0 ? (value - min_value) / range : 0.0;

        if (ratio < 0.25) {
            theme_progress->bg_color = RED;
        } else if (ratio < 0.5) {
            theme_progress->bg_color = YELLOW;
        } else {
            theme_progress->bg_color = GREEN;
        }
    }
};

void PlayerRect::show_red_tip(std::string tip) {
    tip_label_->show_tip(tip, true);
}

void PlayerRect::show_green_tip(std::string tip) {
    tip_label_->show_tip(tip, false);
}

void PlayerRect::on_input(vecgui::InputEvent &event) {
    if (event.type == vecgui::InputEventType::Key) {
        auto key_args = event.args.key;

        if (playing_ && key_args.key == vecgui::KeyCode::F10) {
            if (key_args.pressed) {
                record_button_->trigger();
            }
        }
    }
}

void PlayerRect::on_ready() {
    auto onRtpStream = [this](std::string sdp_file) {
        play_mutex_.lock();
        play_url_ = sdp_file;
        play_mutex_.unlock();
    };
    GuiInterface::Instance().on_rtp_stream.connect(onRtpStream);

    auto context = get_context();

    if (auto pending_update = GuiInterface::Instance().ConsumePendingUpdateResult()) {
        if (pending_update->result.success) {
            if (pending_update->result.has_update) {
                GuiInterface::Instance().PutLog(LogLevel::Info,
                                                "New release available: {} ({})",
                                                pending_update->result.latest_version,
                                                pending_update->result.release_url);
                update_banner_->show_update(pending_update->result.latest_version, pending_update->result.release_url);
            } else if (pending_update->manual_check) {
                show_green_tip(context->translation_server->get_translation("up to date"));
            }
        } else {
            GuiInterface::Instance().PutLog(LogLevel::Warn,
                                            "Update check failed: {}",
                                            pending_update->result.error_message);
            if (pending_update->manual_check) {
                show_red_tip(context->translation_server->get_translation("update check failed"));
            }
        }
    }

    auto show_hide_button = std::make_shared<vecgui::Button>();
    add_child(show_hide_button);
    show_hide_button->set_anchor_flag(vecgui::AnchorFlag::FullRect);
    show_hide_button->set_text("");
    show_hide_button->set_flat(true);
    show_hide_button->set_focus_mode(vecgui::FocusMode::None);

    auto control_panel = std::make_shared<ControlPanel>();
    control_panel->set_anchor_flag(vecgui::AnchorFlag::Center);
    control_panel->set_custom_minimum_size({640, 400});
    add_child(control_panel);

    std::weak_ptr control_panel_weak = control_panel;

    auto on_wifi_stopped = [control_panel_weak, this] {
        if (!control_panel_weak.expired()) {
            stop_playing();
            control_panel_weak.lock()->update_adapter_start_button_looking(true);
        }
    };
    GuiInterface::Instance().on_wifi_stopped.connect(on_wifi_stopped);

    auto on_control_panel_triggered = [control_panel_weak]() {
        bool visible = false;
        if (!control_panel_weak.expired()) {
            visible = control_panel_weak.lock()->get_visibility();
        }
        control_panel_weak.lock()->set_visibility(!visible);
    };
    show_hide_button->on_triggered.connect(on_control_panel_triggered);

    const int button_height = 48;

    auto video_tab = std::make_shared<vecgui::MarginContainer>();
    video_tab->set_margin_all(8);

    auto video_tab_grid = std::make_shared<vecgui::GridContainer>();
    video_tab_grid->set_column_limit(3);
    video_tab->add_child(video_tab_grid);
    control_panel->video_tab_ = video_tab;

    logo_ = std::make_shared<vecgui::VectorImage>(context, vecgui::get_asset_dir("openipc-logo-white.svg"));
    texture = logo_;

    render_image_ = std::make_shared<vecgui::RenderImage>(context, vecgui::Vec2I{1920, 1080});

    set_stretch_mode(StretchMode::KeepAspectCentered);

    tip_label_ = std::make_shared<TipLabel>();
    tip_label_->set_anchor_flag(vecgui::AnchorFlag::Center);
    tip_label_->set_visibility(false);
    tip_label_->set_font_size(HUD_LABEL_FONT_SIZE);
    add_child(tip_label_);

    hud_container_ = std::make_shared<vecgui::VBoxContainer>();
    hud_container_->set_anchor_flag(vecgui::AnchorFlag::BottomWide);
    hud_container_->set_visibility(false);
    hud_container_->set_separation(2);
    add_child(hud_container_);

    {
        auto lq_container = std::make_shared<vecgui::HBoxContainer>();
        hud_container_->add_child(lq_container);
        lq_container->set_separation(2);

        for (int j = 0; j < ANTENNA_COUNT; j++) {
            auto bar = std::make_shared<SignalBar>();
            bar->set_value(1500);
            bar->set_min_value(1000);
            bar->set_max_value(2000);
            bar->set_custom_minimum_size({0, 8});
            bar->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            if (j == 0) {
                bar->set_fill_mode(vecgui::ProgressBar::FillMode::RightToLeft);
            } else {
                bar->set_fill_mode(vecgui::ProgressBar::FillMode::LeftToRight);
            }

            link_score_bars_.push_back(bar);
            lq_container->add_child(bar);
        }
    }

    // Adapt to windows' rounded corners
    hud_margin_container_ = std::make_shared<vecgui::MarginContainer>();
    hud_margin_container_->set_margin({16, 0, 16, 0});
    hud_container_->add_child(hud_margin_container_);

    auto label_container_ = std::make_shared<vecgui::HBoxContainer>();
    label_container_->set_separation(16);
    hud_margin_container_->add_child(label_container_);

    {
        video_info_label_ = std::make_shared<vecgui::Label>();
        label_container_->add_child(video_info_label_);
        video_info_label_->set_text("");
        video_info_label_->set_font_size(HUD_LABEL_FONT_SIZE);
        video_info_label_->set_visibility(false);

        auto on_decoder_ready = [this](uint32_t width, uint32_t height, float fps, std::string decoder_name) {
            std::stringstream ss;
            ss << width << "x" << height << "@" << int(round(fps));
            video_info_label_->set_text(ss.str());
            video_info_label_->set_visibility(true);

            decoder_label_->set_text(get_context()->translation_server->get_translation("decoder") + ": " +
                                     decoder_name);
            decoder_label_->set_font_size(HUD_LABEL_FONT_SIZE);
            decoder_label_->set_visibility(true);
        };
        GuiInterface::Instance().on_decoder_ready.connect(on_decoder_ready);
    }

    bitrate_label_ = std::make_shared<vecgui::Label>();
    label_container_->add_child(bitrate_label_);
    bitrate_label_->set_font_size(HUD_LABEL_FONT_SIZE);
    bitrate_label_->set_visibility(false);

    render_fps_label_ = std::make_shared<vecgui::Label>();
    label_container_->add_child(render_fps_label_);
    render_fps_label_->set_font_size(HUD_LABEL_FONT_SIZE);

    decoder_label_ = std::make_shared<vecgui::Label>();
    label_container_->add_child(decoder_label_);
    decoder_label_->set_font_size(HUD_LABEL_FONT_SIZE);
    decoder_label_->set_visibility(false);

    pl_label_ = std::make_shared<vecgui::Label>();
    label_container_->add_child(pl_label_);
    pl_label_->set_font_size(HUD_LABEL_FONT_SIZE);
    fec_label_ = std::make_shared<vecgui::Label>();
    label_container_->add_child(fec_label_);
    fec_label_->set_font_size(HUD_LABEL_FONT_SIZE);
    jitter_label_ = std::make_shared<vecgui::Label>();
    label_container_->add_child(jitter_label_);
    jitter_label_->set_font_size(HUD_LABEL_FONT_SIZE);

    rx_status_update_timer = std::make_shared<vecgui::Timer>();
    add_child(rx_status_update_timer);

    auto callback = [this] {
        const auto link = GuiInterface::Instance().GetActiveLink();

        if (link) {
            auto link_score = link->get_link_score();

            if (!link_score_bars_.empty()) {
                link_score_bars_[0]->set_fill_mode(link_score.size() == 1
                                                       ? vecgui::ProgressBar::FillMode::CenterToSide
                                                       : vecgui::ProgressBar::FillMode::RightToLeft);
            }

            for (size_t j = 0; j != link_score_bars_.size(); ++j) {
                link_score_bars_[j]->set_visibility(j < link_score.size());
                if (j < link_score.size()) {
                    link_score_bars_[j]->set_value(link_score[j]);
                }
            }

            pl_label_->set_visibility(true);
            pl_label_->set_text(get_context()->translation_server->get_translation("packet loss") + ": " +
                                std::to_string(link->get_packet_loss()));

            const auto jitter_ms = link->get_jitter_ms();
            jitter_label_->set_visibility(jitter_ms.has_value());
            if (jitter_ms.has_value()) {
                jitter_label_->set_text(get_context()->translation_server->get_translation("jitter") + ": " +
                                        std::format("{:.1f}", *jitter_ms) + " ms");
            }

            // FEC level comes from the wfb-ng adaptive link only.
            fec_label_->set_visibility(GuiInterface::Instance().link_ && GuiInterface::Instance().alink_enabled_);
            fec_label_->set_text("FEC: " + std::to_string(GuiInterface::Instance().drone_fec_level_));
        } else {
            pl_label_->set_visibility(false);
            fec_label_->set_visibility(false);
            jitter_label_->set_visibility(false);
        }

        rx_status_update_timer->start_timer(0.1);
    };
    rx_status_update_timer->on_timeout.connect(callback);
    rx_status_update_timer->start_timer(0.1);

    record_indicator_ = std::make_shared<vecgui::MarginContainer>();
    record_indicator_->set_anchor_flag(vecgui::AnchorFlag::TopRight);
    record_indicator_->set_margin({0, 16, 16, 0});
    record_indicator_->set_mouse_filter(vecgui::MouseFilter::Ignore);
    record_indicator_->set_visibility(false);
    add_child(record_indicator_);

    {
        record_badge_card_ = std::make_shared<vecgui::MarginContainer>();
        record_badge_card_->set_margin({12, 6, 14, 6});
        record_badge_card_->set_mouse_filter(vecgui::MouseFilter::Ignore);
        record_indicator_->add_child(record_badge_card_);

        auto hbox = std::make_shared<vecgui::HBoxContainer>();
        hbox->set_separation(8);
        hbox->set_mouse_filter(vecgui::MouseFilter::Ignore);
        record_badge_card_->add_child(hbox);

        record_dot_ = std::make_shared<vecgui::Panel>();
        record_dot_->set_custom_minimum_size({10, 10});
        record_dot_->set_container_sizing_v(vecgui::ContainerSizingFlag::ShrinkCenter);
        record_dot_->set_mouse_filter(vecgui::MouseFilter::Ignore);
        hbox->add_child(record_dot_);

        record_status_label_ = std::make_shared<vecgui::Label>();
        record_status_label_->set_text("00:00");
        record_status_label_->set_font_size(16);
        record_status_label_->set_container_sizing_v(vecgui::ContainerSizingFlag::ShrinkCenter);
        record_status_label_->set_mouse_filter(vecgui::MouseFilter::Ignore);
        hbox->add_child(record_status_label_);
    }

    auto capture_button = std::make_shared<vecgui::Button>();
    capture_button->set_custom_minimum_size({0, button_height});
    capture_button->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
    video_tab_grid->add_child(capture_button);
    capture_button->set_text(context->translation_server->get_translation("capture frame"));
    auto icon = std::make_shared<vecgui::VectorImage>(context, vecgui::get_asset_dir("CaptureImage.svg"));
    capture_button->set_icon_normal(icon);
    capture_button->set_icon_tint_mode(vecgui::Button::IconTintMode::FollowAccent);
    auto capture_callback = [this, context] {
        std::string output_file;
        if (player_) {
            output_file = player_->capture_jpeg();
        }

        if (output_file.empty()) {
            show_red_tip(context->translation_server->get_translation("capture fail"));
        } else {
            show_green_tip(context->translation_server->get_translation("frame saved") + output_file);
        }
    };
    capture_button->on_triggered.connect(capture_callback);

    record_button_ = std::make_shared<vecgui::Button>();
    record_button_->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
    video_tab_grid->add_child(record_button_);
    auto icon2 = std::make_shared<vecgui::VectorImage>(context, vecgui::get_asset_dir("RecordVideo.svg"));
    record_button_->set_icon_normal(icon2);
    record_button_->set_icon_tint_mode(vecgui::Button::IconTintMode::FollowAccent);
    record_button_->set_text(context->translation_server->get_translation("record mp4") + " (F10)");

    auto record_button_raw = record_button_.get();
    auto record_callback = [record_button_raw, this, context] {
        if (!is_recording) {
            if (player_) {
                is_recording = player_->start_mp4_recording();
            }

            if (is_recording) {
                record_button_raw->set_text(context->translation_server->get_translation("stop recording") + " (F10)");

                record_start_time = std::chrono::steady_clock::now();

                record_status_label_->set_text("00:00");
                record_indicator_->set_visibility(true);
            } else {
                record_indicator_->set_visibility(false);
                show_red_tip(context->translation_server->get_translation("record fail"));
            }
        } else {
            is_recording = false;

            auto output_file = player_->stop_mp4_recording();

            record_button_raw->set_text(context->translation_server->get_translation("record mp4") + " (F10)");
            record_indicator_->set_visibility(false);

            if (output_file.empty()) {
                show_red_tip(context->translation_server->get_translation("save record fail"));
            } else {
                show_green_tip(context->translation_server->get_translation("video saved") + output_file);
            }
        }
    };
    record_button_->on_triggered.connect(record_callback);

    {
        auto open_capture_folder_button = std::make_shared<vecgui::Button>();

        open_capture_folder_button->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        video_tab_grid->add_child(open_capture_folder_button);
        open_capture_folder_button->set_text(context->translation_server->get_translation("capture folder"));

        auto callback = [] { open_explorer(GuiInterface::GetCaptureDir()); };
        open_capture_folder_button->on_triggered.connect(callback);
    }

    {
        auto sw_button = std::make_shared<vecgui::CheckButton>();
        sw_button->set_custom_minimum_size({0, button_height});
        sw_button->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        sw_button->set_text(context->translation_server->get_translation("force sw decoding"));
        video_tab_grid->add_child(sw_button);

        auto callback = [this](bool toggled) {
            force_software_decoding = toggled;
            if (playing_) {
                player_->stop();
                player_->play(play_url_, force_software_decoding);
            }
        };
        sw_button->on_toggled.connect(callback);
    }

    {
        auto mute_button = std::make_shared<vecgui::CheckButton>();
        mute_button->set_custom_minimum_size({0, button_height});
        mute_button->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        mute_button->set_text(context->translation_server->get_translation("mute"));
        video_tab_grid->add_child(mute_button);

        auto callback = [this](bool toggled) {
            is_muted_ = toggled;
            if (player_) {
                player_->set_muted(toggled);
            }
        };
        mute_button->on_toggled.connect(callback);
    }

    {
        auto auto_record_button = std::make_shared<vecgui::CheckButton>();
        auto_record_button->set_custom_minimum_size({0, button_height});
        auto_record_button->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        auto_record_button->set_text(context->translation_server->get_translation("auto record"));
        auto_record_button->set_tooltip_text(context->translation_server->get_translation("auto record tip"));
        auto_record_button->set_toggled_no_signal(GuiInterface::Instance().auto_record_);
        video_tab_grid->add_child(auto_record_button);

        auto callback = [this](bool toggled) {
            GuiInterface::Instance().auto_record_ = toggled;
            if (toggled && playing_ && player_ && player_->video_width() > 0 && player_->video_height() > 0) {
                auto_record_started_for_stream_ = true;
            } else if (!toggled) {
                auto_record_started_for_stream_ = false;
            }
        };
        auto_record_button->on_toggled.connect(callback);
    }

    auto onBitrateUpdate = [this](uint64_t bitrate) {
        auto context = this->get_context();
        std::string text = context->translation_server->get_translation("bitrate") + ": ";
        if (bitrate > 1024 * 1024) {
            text += std::format("{:.1f}", bitrate / 1024.0 / 1024.0) + " Mbps";
        } else if (bitrate > 1024) {
            text += std::format("{:.1f}", bitrate / 1024.0) + " Kbps";
        } else {
            text += std::format("{:d}", bitrate) + " bps";
        }
        bitrate_label_->set_text(text);
        bitrate_label_->show();
    };
    GuiInterface::Instance().on_bitrate_update.connect(onBitrateUpdate);

    auto onTipUpdate = [this](std::string msg, bool bad_news) {
        auto context = this->get_context();
        auto translated_msg = context->translation_server->get_translation(msg);

        if (bad_news) {
            show_red_tip(translated_msg);
        } else {
            show_green_tip(translated_msg);
        }
    };
    GuiInterface::Instance().on_tip.connect(onTipUpdate);

    auto onUrlStreamShouldStop = [this] { stop_playing(); };
    GuiInterface::Instance().on_url_stream_should_stop.connect(onUrlStreamShouldStop);

    update_banner_ = std::make_shared<UpdateBanner>();
    update_banner_->set_anchor_flag(vecgui::AnchorFlag::CenterTop);
    add_child(update_banner_);

    if (GuiInterface::Instance().auto_check_update_) {
        GuiInterface::Instance().CheckForUpdatesAsync(false);
    }
}

void PlayerRect::on_update(double dt) {
    std::string pending_url;
    {
        std::lock_guard lock(play_mutex_);
        pending_url = play_url_;
    }

    if (!playing_) {
        if (!pending_url.empty()) {
            start_playing(pending_url);
        }
    } else if (!pending_url.empty() && pending_url != active_play_url_) {
        GuiInterface::Instance().PutLog(LogLevel::Info, "Stream SDP changed, restarting player");
        if (is_recording) {
            record_button_->trigger();
        }
        if (player_) {
            player_->stop();
        }
        start_playing(pending_url);
    }

    auto context = get_context();

    if (auto pending_update = GuiInterface::Instance().ConsumePendingUpdateResult()) {
        if (pending_update->result.success) {
            if (pending_update->result.has_update) {
                GuiInterface::Instance().PutLog(LogLevel::Info,
                                                "New release available: {} ({})",
                                                pending_update->result.latest_version,
                                                pending_update->result.release_url);
                update_banner_->show_update(pending_update->result.latest_version, pending_update->result.release_url);
            } else if (pending_update->manual_check) {
                show_green_tip(context->translation_server->get_translation("up to date"));
            }
        } else {
            GuiInterface::Instance().PutLog(LogLevel::Warn,
                                            "Update check failed: {}",
                                            pending_update->result.error_message);
            if (pending_update->manual_check) {
                show_red_tip(context->translation_server->get_translation("update check failed"));
            }
        }
    }

    if (player_) {
        player_->update(dt);

        // Dynamic resolution adaptation: Resize render image if video dimensions changed
        if (playing_ && player_->video_width() > 0 && player_->video_height() > 0) {
            auto current_size = render_image_->get_size();
            if (current_size.x != player_->video_width() || current_size.y != player_->video_height()) {
                GuiInterface::Instance().PutLog(LogLevel::Info,
                                                "Resizing render image to {}x{}",
                                                player_->video_width(),
                                                player_->video_height());
                render_image_ = std::make_shared<vecgui::RenderImage>(
                    context,
                    Pathfinder::Vec2I{player_->video_width(), player_->video_height()});
                texture = render_image_;
            }
        }

        if (playing_ && GuiInterface::Instance().auto_record_ && !is_recording && !auto_record_started_for_stream_ &&
            player_->video_width() > 0 && player_->video_height() > 0 && player_->can_record()) {
            const auto now = std::chrono::steady_clock::now();
            if (auto_record_ready_since_ == std::chrono::time_point<std::chrono::steady_clock>{}) {
                auto_record_ready_since_ = now;
            }
            const bool waited_long_enough = (now - auto_record_ready_since_) >= std::chrono::milliseconds(1500);
            if ((player_->has_video_extradata() || waited_long_enough) && now >= next_auto_record_retry_time_) {
                record_button_->trigger();
                if (is_recording) {
                    auto_record_started_for_stream_ = true;
                } else {
                    next_auto_record_retry_time_ = now + std::chrono::seconds(1);
                }
            }
        } else if (!playing_ || !player_->can_record()) {
            auto_record_ready_since_ = {};
        }
    }

    render_fps_label_->set_text(context->translation_server->get_translation("render fps") + ": " +
                                std::to_string(context->engine->get_fps_int()));

    if (is_recording) {
        std::chrono::duration<double> duration = std::chrono::steady_clock::now() - record_start_time;

        int total_seconds = static_cast<int>(duration.count());
        int hours = total_seconds / 3600;
        int minutes = (total_seconds % 3600) / 60;
        int seconds = total_seconds % 60;

        std::string text;
        if (hours > 0) {
            text = std::format("{}:{:02}:{:02}", hours, minutes, seconds);
        } else {
            text = std::format("{:02}:{:02}", minutes, seconds);
        }

        record_status_label_->set_text(text);

        // Translucent pill background matching theme, with a gently pulsing red dot.
        if (record_badge_card_) {
            vecgui::StyleBox box;
            box.bg_color = GuiInterface::Instance().dark_mode_ ? vecgui::ColorU(27, 27, 27, 175)
                                                               : vecgui::ColorU(228, 228, 228, 175);
            box.border_width = 0.0f;
            box.corner_radius = 16.0f;
            record_badge_card_->theme_override_bg = box;
        }
        if (record_dot_) {
            const double pulse = 0.5 + 0.5 * std::cos(duration.count() * 4.0);
            const uint8_t alpha = static_cast<uint8_t>(90 + pulse * 165);
            vecgui::StyleBox dot_box;
            dot_box.bg_color = vecgui::ColorU(255, 69, 58, alpha);
            dot_box.border_width = 0.0f;
            dot_box.corner_radius = 5.0f;
            record_dot_->theme_override_bg_ = dot_box;
        }
    }

    {
        if (hud_margin_container_) {
            vecgui::StyleBox box;
            box.bg_color = GuiInterface::Instance().dark_mode_ ? vecgui::ColorU(27, 27, 27, 150)
                                                               : vecgui::ColorU(228, 228, 228, 150);
            box.border_width = 0;
            box.corner_radius = 0;
            hud_margin_container_->theme_override_bg = box;
        }
    }
}

void PlayerRect::on_draw() {
    if (!playing_) {
        return;
    }
    if (player_) {
        auto render_image = (vecgui::RenderImage *)texture.get();
        player_->render(render_image->get_texture());
    }
}

template <class DstType, class SrcType>
bool IsType(const SrcType *src) {
    return dynamic_cast<const DstType *>(src) != nullptr;
}

void PlayerRect::start_playing(const std::string &url) {
    if (playing_) {
        return;
    }

    playing_ = true;
    active_play_url_ = url;
    auto_record_started_for_stream_ = false;
    auto_record_ready_since_ = {};
    next_auto_record_retry_time_ = {};

    auto render_context = get_context()->render_context;

    if (!player_) {
        GuiInterface::Instance().PutLog(LogLevel::Info, "Creating video player");
        player_ = std::make_shared<VideoPlayerFfmpeg>(render_context->get_device(), render_context->get_queue());
    }

    player_->set_muted(is_muted_);
    player_->play(url, force_software_decoding);

    texture = render_image_;

    hud_container_->set_visibility(true);
}

void PlayerRect::stop_playing() {
    playing_ = false;
    auto_record_started_for_stream_ = false;
    auto_record_ready_since_ = {};
    next_auto_record_retry_time_ = {};

    play_mutex_.lock();
    play_url_ = "";
    play_mutex_.unlock();
    active_play_url_.clear();

    for (const auto &bar : link_score_bars_) {
        bar->set_value(0);
    }

    if (is_recording) {
        record_button_->trigger();
    }

    // Fix crash in WfbReceiver destructor.
    if (player_) {
        player_->stop();
    }

    texture = logo_;
    hud_container_->set_visibility(false);
}
