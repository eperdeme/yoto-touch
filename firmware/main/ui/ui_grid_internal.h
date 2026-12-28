#pragma once
// Shared layout constants, helpers, and cross-module entry points for the
// split Material 3 shell: ui_grid.cpp, ui_home.cpp, ui_library.cpp, ui_browse.cpp.

#include <string>
#include "lvgl.h"
#include "board/board.h"

namespace ui_shell {

static constexpr int kNavRailW = 96;
static constexpr int kContentX = kNavRailW;                       // 96
static constexpr int kContentW = BOARD_LCD_H_RES - kNavRailW;     // 928
static constexpr int kBotDockH = 76;
static constexpr int kContentH = BOARD_LCD_V_RES - kBotDockH;     // 524

enum NavTab {
    kTabHome = 0,
    kTabLibrary = 1,
    kTabSeries = 2,
    kTabAuthors = 3,
};

int  active_tab();
void select_series_and_open(int seriesIdx);

// Shared cover rendering helpers (ui_grid.cpp)
void apply_placeholder_tile(lv_obj_t *img, const char *id);
void bind_cover_scaled(lv_obj_t *img, const std::string &cardId, int targetPx);
void rebind_cover_if_missing(lv_obj_t *img, const std::string &cardId, int targetPx);

// Home view (ui_home.cpp)
void home_create(lv_obj_t *scr);
void home_set_visible(bool visible);
void home_refresh();
void home_apply_theme();
void home_update_active_borders();
void home_on_covers_ready();
void home_touch_lru_covers();
void home_detach_cover_dsc(const lv_image_dsc_t *dsc);

// Library view & bottom pagination controls (ui_library.cpp)
void library_create(lv_obj_t *scr, lv_obj_t *botDock);
void library_set_visible(bool visible);
void library_apply_theme();
void library_render();
void library_load_page(int page, int navDir);
void library_go_to_page(int target, int navDir);
void library_update_filter_buttons();
void library_update_active_borders();
void library_on_page_covers_ready(int page);
void library_on_covers_ready();
void library_detach_cover_dsc(const lv_image_dsc_t *dsc);
bool library_is_loading();
bool library_has_pending_page();
void library_clear_pending_page();
void library_hide_rail_bubble();

// Series & Authors split browse view (ui_browse.cpp)
void browse_create(lv_obj_t *scr);
void browse_set_visible(bool visible);
void browse_set_selected(int idx);
void browse_refresh();
void browse_apply_theme();
void browse_on_covers_ready();
void browse_touch_lru_covers();
void browse_detach_cover_dsc(const lv_image_dsc_t *dsc);

}  // namespace ui_shell
