#include "settings_tab.h"

#include <vecgui/resources/default_resource.h>
#include <vecgui/resources/theme.h>

#include <filesystem>

#include "update_checker.h"

void SettingsContainer::on_ready() {
    set_margin_all(8);

    auto top_container = std::make_shared<vecgui::VBoxContainer>();
    top_container->set_separation(8);
    add_child(top_container);

    const int button_height = 48;

    auto grid = std::make_shared<vecgui::GridContainer>();
    grid->set_separation(8);
    grid->set_column_limit(3);
    top_container->add_child(grid);

    auto context = get_context();

    {
        auto hbox_container = std::make_shared<vecgui::HBoxContainer>();
        hbox_container->set_separation(8);
        hbox_container->set_custom_minimum_size({0, button_height});
        grid->add_child(hbox_container);

        auto label = std::make_shared<vecgui::Label>();
        label->set_text(context->translation_server->get_translation("lang"));
        hbox_container->add_child(label);

        auto lang_menu_button = std::make_shared<vecgui::OptionButton>();

        lang_menu_button->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        hbox_container->add_child(lang_menu_button);

        if (GuiInterface::Instance().locale_ == "en") {
            lang_menu_button->set_text("English");
        } else if (GuiInterface::Instance().locale_ == "zh") {
            lang_menu_button->set_text("中文");
        } else if (GuiInterface::Instance().locale_ == "ru") {
            lang_menu_button->set_text("Русский");
        }

        auto menu = lang_menu_button->get_popup_menu().lock();

        menu->create_item("English");
        menu->create_item("中文");
        menu->create_item("Русский");

        auto callback = [context](const uint32_t item_index) {
            if (item_index == 1) {
                GuiInterface::Instance().set_locale("zh");
            } else if (item_index == 2) {
                GuiInterface::Instance().set_locale("ru");
            } else {
                GuiInterface::Instance().set_locale("en");
            }

            GuiInterface::Instance().ShowTip(context->translation_server->get_translation("restart app to take effect"),
                                             false);
        };
        lang_menu_button->on_item_selected.connect(callback);
    }

    {
        fullscreen_button_ = std::make_shared<vecgui::CheckButton>();
        fullscreen_button_->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        grid->add_child(fullscreen_button_);
        fullscreen_button_->set_text(context->translation_server->get_translation("fullscreen") + " (F11)");

        auto on_fullscreen_toggled = [context](bool toggled) {
            context->render_context->get_window_builder()->set_fullscreen(toggled);
        };
        fullscreen_button_->on_toggled.connect(on_fullscreen_toggled);
    }

    {
        auto dark_mode_btn = std::make_shared<vecgui::CheckButton>();
        dark_mode_btn->set_text(context->translation_server->get_translation("dark mode"));
        dark_mode_btn->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        grid->add_child(dark_mode_btn);
        dark_mode_btn->set_toggled_no_signal(GuiInterface::Instance().dark_mode_);
        auto callback = [context](const bool toggled) {
            GuiInterface::Instance().dark_mode_ = toggled;
            const auto theme = toggled ? vecgui::Theme::modern_dark() : vecgui::Theme::modern_light();
            context->default_resource->set_default_theme(theme);
        };
        dark_mode_btn->on_toggled.connect(callback);
    }

    {
        auto hbox_container = std::make_shared<vecgui::HBoxContainer>();
        hbox_container->set_custom_minimum_size({0, button_height});
        hbox_container->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        grid->add_child(hbox_container);

        auto label = std::make_shared<vecgui::Label>();
        label->set_text(context->translation_server->get_translation("render backend"));
        label->set_container_sizing_v(vecgui::ContainerSizingFlag::ShrinkCenter);
        hbox_container->add_child(label);

        auto vbox_container2 = std::make_shared<vecgui::VBoxContainer>();
        vbox_container2->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        hbox_container->add_child(vbox_container2);

        render_btn_group = std::make_shared<vecgui::ToggleButtonGroup>();

#ifndef __APPLE__
        {
            auto gl_btn = std::make_shared<vecgui::RadioButton>();
            gl_btn->set_text("OpenGL");
            vbox_container2->add_child(gl_btn);
            gl_btn->set_toggled_no_signal(!GuiInterface::Instance().use_vulkan_);
            auto callback = [](bool toggled) { GuiInterface::Instance().use_vulkan_ = toggled; };
            gl_btn->on_toggled.connect(callback);
            gl_btn->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);

            render_btn_group->add_button(gl_btn);
        }
        {
            auto vk_btn = std::make_shared<vecgui::RadioButton>();
            vk_btn->set_text("Vulkan");
            vk_btn->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            vbox_container2->add_child(vk_btn);
            vk_btn->set_toggled_no_signal(GuiInterface::Instance().use_vulkan_);
            auto callback = [context](bool toggled) {
                GuiInterface::Instance().use_vulkan_ = toggled;
                GuiInterface::Instance().ShowTip(
                    context->translation_server->get_translation("restart app to take effect"),
                    false);
            };
            vk_btn->on_toggled.connect(callback);
            render_btn_group->add_button(vk_btn);
        }
#else
        {
            auto metal_btn = std::make_shared<vecgui::RadioButton>();
            metal_btn->set_text("Metal");
            metal_btn->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
            metal_btn->set_container_sizing_v(vecgui::ContainerSizingFlag::Fill);
            vbox_container2->add_child(metal_btn);
            metal_btn->set_toggled_no_signal(true);
            render_btn_group->add_button(metal_btn);
        }
#endif
    }

    {
        auto open_appdata_button = std::make_shared<vecgui::Button>();
        open_appdata_button->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        grid->add_child(open_appdata_button);
        open_appdata_button->set_text(context->translation_server->get_translation("config folder"));

        auto callback = [] { open_explorer(GuiInterface::GetAppDataDir()); };
        open_appdata_button->on_triggered.connect(callback);
    }

    {
        auto auto_check_update_btn = std::make_shared<vecgui::CheckButton>();
        auto_check_update_btn->set_text(context->translation_server->get_translation("auto check update"));
        auto_check_update_btn->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        grid->add_child(auto_check_update_btn);
        auto_check_update_btn->set_toggled_no_signal(GuiInterface::Instance().auto_check_update_);
        auto callback = [](const bool toggled) { GuiInterface::Instance().auto_check_update_ = toggled; };
        auto_check_update_btn->on_toggled.connect(callback);
    }

#ifdef _WIN32
    // {
    //     auto open_crash_dumps_button = std::make_shared<vecgui::Button>();
    //
    //     open_crash_dumps_button->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
    //     grid->add_child(open_crash_dumps_button);
    //     open_crash_dumps_button->set_text(context->translation_server->get_translation("crash dump folder"));
    //
    //     auto callback = [] {
    //         auto dir = GuiInterface::GetAppDataDir();
    //         auto path = std::filesystem::path(dir).parent_path().parent_path().parent_path();
    //         auto appdata_local = path.string() + "\\Local";
    //         auto dumps_dir = appdata_local + "\\CrashDumps";
    //         open_explorer(dumps_dir);
    //     };
    //     open_crash_dumps_button->on_triggered.connect(callback);
    // }
#endif

    auto about_container = std::make_shared<vecgui::HBoxContainer>();
    about_container->set_separation(8);
    about_container->set_custom_minimum_size({0, button_height});
    about_container->set_container_sizing_v(vecgui::ContainerSizingFlag::ShrinkEnd);
    top_container->add_child(about_container);

    {
        auto version_label = std::make_shared<vecgui::Label>();
        version_label->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        about_container->add_child(version_label);
        version_label->set_text(context->translation_server->get_translation("version") +
                                std::string(AVIATEUR_VERSION_NUM));
    }

    {
        auto check_update_button = std::make_shared<vecgui::Button>();
        check_update_button->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        about_container->add_child(check_update_button);
        check_update_button->set_text(context->translation_server->get_translation("check update"));

        auto callback = [context] {
            GuiInterface::Instance().ShowTip(context->translation_server->get_translation("checking update"), false);
            GuiInterface::Instance().CheckForUpdatesAsync(true);
        };
        check_update_button->on_triggered.connect(callback);
    }

    {
        auto button = std::make_shared<vecgui::Button>();
        button->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        about_container->add_child(button);
        auto icon = std::make_shared<vecgui::VectorImage>(context, vecgui::get_asset_dir("icon-github.svg"));
        button->set_icon_normal(icon);
        button->set_icon_tint_mode(vecgui::Button::IconTintMode::FollowText);
        button->set_text("GitHub");

        auto callback = [] { open_url(AVIATEUR_REPO_URL); };
        button->on_triggered.connect(callback);
    }

    {
        auto exit_button = std::make_shared<vecgui::Button>();

        exit_button->set_container_sizing_h(vecgui::ContainerSizingFlag::Fill);
        about_container->add_child(exit_button);
        exit_button->set_text(context->translation_server->get_translation("exit"));

        auto callback = [this] { get_tree()->quit(); };
        exit_button->on_triggered.connect(callback);
    }
}

void SettingsContainer::on_input(vecgui::InputEvent& event) {
    if (event.type == vecgui::InputEventType::Key) {
        auto key_args = event.args.key;

        if (key_args.key == vecgui::KeyCode::F11) {
            if (key_args.pressed) {
                fullscreen_button_->set_toggled(!fullscreen_button_->get_toggled());
            }
        }
    }
}
