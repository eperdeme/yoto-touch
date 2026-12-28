#pragma once
// Internal coordination between ui.cpp, ui_grid.cpp, ui_detail.cpp, ui_modals.cpp.
// All functions must be called ONLY on the LVGL UI thread (Core 1).

#include <cstdint>
#include <string>
#include <vector>
#include "lvgl.h"
#include "net/net_task.h"
#include "net/yoto_api.h"

// Grid & bars (ui_grid.cpp)
void ui_grid_create(lv_obj_t *scr);
void ui_grid_show_tab(int tab);  // 0 = Home, 1 = Library, 2 = Series, 3 = Authors
void ui_grid_refresh_home();
void ui_grid_apply_theme();
void ui_grid_render();
void ui_grid_apply_view(int targetPage);
void ui_grid_load_page(int page, int navDir);
void ui_grid_go_to_page(int target, int navDir);
void ui_grid_update_filter_buttons();
void ui_grid_update_now_playing();
void ui_grid_set_status(const char *text);
void ui_grid_detach_cover_dsc(const lv_image_dsc_t *dsc);
void ui_grid_on_page_covers_ready(int page);
void ui_grid_on_covers_ready(bool batchDone = true);
bool ui_grid_is_loading();
bool ui_grid_has_pending_page();

// Play, persistence & toast helpers (ui.cpp)
void ui_play_card_now(const std::string &cardId, const std::string &chapterKey = "");
void ui_note_local_playback_action();
void ui_show_toast(const std::string &msg, bool isError = false);
void ui_schedule_save_ui();
void ui_eval_bedtime_for_hour(int hour);
bool ui_is_bedtime_override_active();

// Overlays & splash (ui.cpp)
void ui_show_setup_overlay();
void ui_hide_setup_overlay();
void ui_show_auth_overlay(const std::string &userCode, const std::string &uri);
void ui_hide_auth_overlay();
void ui_hide_boot_splash();
void ui_set_boot_splash_text(const char *text);

// Card detail view (ui_detail.cpp)
void ui_detail_open(const std::string &cardId, const std::string &title);
bool ui_detail_is_open_for(const std::string &cardId);
void ui_detail_on_metadata(const std::string &cardId, const YotoCardDetail &detail);
void ui_detail_on_cover(const std::string &cardId, uint8_t *rgb565, bool ok);

// Modals (ui_modals.cpp)
void ui_modals_open_player();
void ui_modals_on_devices(const std::vector<YotoDevice> &devs);
void ui_modals_on_device_state(const YotoDeviceState &state);
void ui_modals_open_browse(bool startOnAuthors = false);
void ui_modals_open_settings();
void ui_modals_open_dev();
void ui_modals_open_ota();
void ui_modals_on_ota_status(const NetOtaStatus &st);
void ui_modals_on_covers_ready();
void ui_modals_detach_cover_dsc(const lv_image_dsc_t *dsc);
