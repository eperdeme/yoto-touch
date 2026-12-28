// ui_library.cpp — Library view: filter chips (incl. Favs), frameless 5x2
// grid, A-Z scrubber rail with drag callout, pagination dots, swipe gestures,
// and sort cycling.
#include "ui_grid_internal.h"
#include "ui_internal.h"
#include "ui_theme.h"

#include <algorithm>
#include <string>

#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl.h"

#include "app/app_state.h"
#include "app/config.h"
#include "net/net_task.h"

static const char *TAG = "ui_library";

namespace ui_shell {

namespace {

static constexpr int kLibHdrH = 58;
static constexpr int kAzRailW = 44;
static constexpr int kGridW   = 880;
static constexpr int kGridH   = 460;

lv_obj_t *s_libraryView = nullptr;

// Filter chips
lv_obj_t *s_allBtn = nullptr;
lv_obj_t *s_allLbl = nullptr;
lv_obj_t *s_recentBtn = nullptr;
lv_obj_t *s_recentLbl = nullptr;
lv_obj_t *s_newBtn = nullptr;
lv_obj_t *s_newLbl = nullptr;
lv_obj_t *s_creativeBtn = nullptr;
lv_obj_t *s_creativeLbl = nullptr;
lv_obj_t *s_purchasedBtn = nullptr;
lv_obj_t *s_purchasedLbl = nullptr;
lv_obj_t *s_podcastsBtn = nullptr;
lv_obj_t *s_podcastsLbl = nullptr;
lv_obj_t *s_favsBtn = nullptr;
lv_obj_t *s_favsLbl = nullptr;
lv_obj_t *s_filterChip = nullptr;
lv_obj_t *s_filterChipLbl = nullptr;

// Grid & slots
lv_obj_t *s_grid = nullptr;
lv_obj_t *s_emptyBox = nullptr;
lv_obj_t *s_emptyLbl = nullptr;
lv_obj_t *s_showAllBtn = nullptr;
lv_obj_t *s_slotFrame[PAGE_SIZE] = {};
lv_obj_t *s_slotImg[PAGE_SIZE] = {};
lv_obj_t *s_slotBadge[PAGE_SIZE] = {};
lv_obj_t *s_slotLbl[PAGE_SIZE] = {};
std::string s_slotId[PAGE_SIZE];

// A-Z rail
lv_obj_t *s_rail = nullptr;
lv_obj_t *s_railLetters[26] = {};
lv_obj_t *s_railBubble = nullptr;
lv_obj_t *s_railBubbleLbl = nullptr;
char s_lastRailLetter = 0;

// Bottom dock pagination controls
lv_obj_t *s_libBotControls = nullptr;
lv_obj_t *s_prevBtn = nullptr;
lv_obj_t *s_prevLbl = nullptr;
lv_obj_t *s_nextBtn = nullptr;
lv_obj_t *s_nextLbl = nullptr;
lv_obj_t *s_sortBtn = nullptr;
lv_obj_t *s_sortLbl = nullptr;
lv_obj_t *s_pageDotsRow = nullptr;

// Loading & pagination guard
bool     s_loading = false;
uint64_t s_loadingStartMs = 0;
int      s_pendingPage = -1;
int      s_lastNavDir = 1;

void gridAnimX(void *obj, int32_t v) {
    lv_obj_set_style_translate_x((lv_obj_t *)obj, v, 0);
}

void animateGridIn(int dir) {
    if (!s_grid) return;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_grid);
    lv_anim_set_exec_cb(&a, gridAnimX);
    lv_anim_set_values(&a, dir * 56, 0);
    lv_anim_set_duration(&a, 150);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

void resetBtnColorCb(lv_timer_t *t) {
    lv_obj_t *b = (lv_obj_t *)lv_timer_get_user_data(t);
    if (b) lv_obj_set_style_bg_color(b, lv_color_hex(theme::current().bgElevated), 0);
    lv_timer_delete(t);
}

void flashBtn(lv_obj_t *b) {
    if (!b) return;
    lv_obj_set_style_bg_color(b, lv_color_hex(theme::current().accentPrimary), 0);
    lv_timer_t *t = lv_timer_create(resetBtnColorCb, 160, b);
    lv_timer_set_repeat_count(t, 1);
}

char sortEntryLetter(const CardMeta &c) {
    if (g_app.currentSort == "author") {
        return !c.author.empty() ? app_state_jump_letter(c.author) : '#';
    }
    if (g_app.currentSort == "series" && !c.series.empty()) {
        return app_state_jump_letter(c.series);
    }
    return app_state_jump_letter(c.title);
}

bool isRailEnabledForView() {
    return g_app.currentSource != "recent" &&
           g_app.currentSource != "favorites" &&
           g_app.currentSource != "new" &&
           g_app.currentSeries.empty();
}

void updateRailAppearance() {
    if (!s_rail) return;
    const auto &p = theme::current();
    bool enabled = isRailEnabledForView();
    lv_obj_set_hidden(s_rail, !enabled);
    if (!enabled) return;

    bool present[26] = {};
    for (size_t i = 0; i < g_app.visibleCardIdx.size(); i++) {
        const CardMeta *c = app_state_visible_card((int)i);
        if (!c) continue;
        char ch = sortEntryLetter(*c);
        if (ch >= 'A' && ch <= 'Z') present[ch - 'A'] = true;
    }
    for (int i = 0; i < 26; i++) {
        if (!s_railLetters[i]) continue;
        lv_obj_set_style_text_color(
            s_railLetters[i],
            lv_color_hex(present[i] ? p.textPrimary : p.textDim), 0);
    }
}

void updatePaginationWidgets() {
    const auto &p = theme::current();
    int maxP = app_state_max_page();
    bool hasPrev = g_app.currentPage > 0;
    bool hasNext = g_app.currentPage + 1 < maxP;
    if (s_prevBtn) {
        lv_obj_set_style_opa(s_prevBtn, hasPrev ? LV_OPA_COVER : LV_OPA_40, 0);
        lv_obj_set_clickable(s_prevBtn, hasPrev);
    }
    if (s_nextBtn) {
        lv_obj_set_style_opa(s_nextBtn, hasNext ? LV_OPA_COVER : LV_OPA_40, 0);
        lv_obj_set_clickable(s_nextBtn, hasNext);
    }

    if (!s_pageDotsRow) return;
    lv_obj_clean(s_pageDotsRow);
    if (maxP <= 7) {
        for (int i = 0; i < maxP; i++) {
            bool active = (i == g_app.currentPage);
            lv_obj_t *dot = lv_obj_create(s_pageDotsRow);
            lv_obj_set_size(dot, active ? 22 : 8, 8);
            lv_obj_set_style_radius(dot, 4, 0);
            lv_obj_set_style_border_width(dot, 0, 0);
            lv_obj_set_style_pad_all(dot, 0, 0);
            lv_obj_set_style_bg_color(
                dot, lv_color_hex(active ? p.accentPrimary : p.borderMuted), 0);
            lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
            lv_obj_set_scrollable(dot, false);
            lv_obj_set_clickable(dot, false);
        }
    } else {
        lv_obj_t *lbl = lv_label_create(s_pageDotsRow);
        lv_label_set_text_fmt(lbl, "%d / %d", g_app.currentPage + 1, maxP);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(p.textMuted), 0);
    }
}

void toggleSource(const char *src) {
    std::string next = (src && src[0]) ? src : "";
    g_app.currentSource = (g_app.currentSource == next) ? "" : next;
    g_app.currentAuthor.clear();
    g_app.currentSeries.clear();
    ui_grid_show_tab(kTabLibrary);
    ui_grid_apply_view(0);
}

void onAllFilterClick(lv_event_t *) {
    g_app.currentSource.clear();
    g_app.currentAuthor.clear();
    g_app.currentSeries.clear();
    ui_grid_show_tab(kTabLibrary);
    ui_grid_apply_view(0);
}

void onPrevClick(lv_event_t *) {
    flashBtn(s_prevBtn);
    int cur = (s_pendingPage >= 0) ? s_pendingPage : g_app.currentPage;
    if (cur <= 0) return;
    library_go_to_page(cur - 1, -1);
}

void onNextClick(lv_event_t *) {
    flashBtn(s_nextBtn);
    int total = app_state_max_page();
    int cur = (s_pendingPage >= 0) ? s_pendingPage : g_app.currentPage;
    if (cur + 1 >= total) return;
    library_go_to_page(cur + 1, 1);
}

void onGridGesture(lv_event_t *) {
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    if (dir == LV_DIR_LEFT) {
        onNextClick(nullptr);
    } else if (dir == LV_DIR_RIGHT) {
        onPrevClick(nullptr);
    }
}

void jumpToLetter(char want) {
    if (g_app.visibleCardIdx.empty() || !isRailEnabledForView()) return;
    int target = -1;
    bool desc = (g_app.currentSort == "title_desc");
    for (int i = 0; i < (int)g_app.visibleCardIdx.size(); i++) {
        const CardMeta *c = app_state_visible_card(i);
        if (!c) continue;
        char ch = sortEntryLetter(*c);
        if ((!desc && ch >= want) || (desc && ch <= want && ch >= 'A')) {
            target = i;
            break;
        }
    }
    if (target < 0) target = (int)g_app.visibleCardIdx.size() - 1;
    int page = target / PAGE_SIZE;
    int dir = (page >= g_app.currentPage) ? 1 : -1;
    if (page != g_app.currentPage) {
        library_go_to_page(page, dir);
    }
}

void showRailBubble(char letter, int yCenter) {
    if (!s_railBubble || !s_railBubbleLbl) return;
    char s[2] = { letter, 0 };
    lv_label_set_text(s_railBubbleLbl, s);
    int clampedY = std::max(kLibHdrH + 6, std::min(kContentH - 78, yCenter - 36));
    lv_obj_set_pos(s_railBubble, BOARD_LCD_H_RES - kAzRailW - 82, clampedY);
    lv_obj_set_hidden(s_railBubble, false);
}

void onRailTouch(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_lastRailLetter = 0;
        if (s_railBubble) lv_obj_set_hidden(s_railBubble, true);
        return;
    }
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    int relY = std::max(0, std::min(kGridH - 1, (int)pt.y - kLibHdrH));
    int idx = std::max(0, std::min(25, (relY * 26) / kGridH));
    char letter = (char)('A' + idx);
    showRailBubble(letter, (int)pt.y);
    if (letter != s_lastRailLetter) {
        s_lastRailLetter = letter;
        jumpToLetter(letter);
    }
}

void onSortCycle(lv_event_t *) {
    if (g_app.currentSort == "title")           g_app.currentSort = "title_desc";
    else if (g_app.currentSort == "title_desc") g_app.currentSort = "author";
    else if (g_app.currentSort == "author")     g_app.currentSort = "series";
    else                                        g_app.currentSort = "title";
    ui_schedule_save_ui();
    ui_grid_apply_view(0);
}

lv_obj_t *makeFilterChip(lv_obj_t *parent, const char *text,
                         lv_event_cb_t cb, lv_obj_t **outLbl = nullptr,
                         void *userData = nullptr) {
    const auto &p = theme::current();
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 38);
    lv_obj_set_style_bg_color(b, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_radius(b, 19, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_hor(b, 14, 0);
    lv_obj_set_style_pad_ver(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, userData);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(l);
    if (outLbl) *outLbl = l;
    return b;
}

}  // namespace

void library_create(lv_obj_t *scr, lv_obj_t *botDock) {
    const auto &p = theme::current();

    s_libraryView = lv_obj_create(scr);
    lv_obj_set_size(s_libraryView, kContentW, kContentH);
    lv_obj_set_pos(s_libraryView, kContentX, 0);
    lv_obj_set_style_bg_opa(s_libraryView, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_libraryView, 0, 0);
    lv_obj_set_style_pad_all(s_libraryView, 0, 0);
    lv_obj_set_scrollable(s_libraryView, false);
    lv_obj_set_hidden(s_libraryView, true);

    lv_obj_t *chipBar = lv_obj_create(s_libraryView);
    lv_obj_set_size(chipBar, 770, 44);
    lv_obj_set_pos(chipBar, 16, 10);
    lv_obj_set_style_bg_opa(chipBar, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(chipBar, 0, 0);
    lv_obj_set_style_pad_all(chipBar, 0, 0);
    lv_obj_set_style_pad_column(chipBar, 8, 0);
    lv_obj_set_flex_flow(chipBar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(chipBar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scroll_dir(chipBar, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(chipBar, LV_SCROLLBAR_MODE_OFF);

    s_allBtn       = makeFilterChip(chipBar, "All", onAllFilterClick, &s_allLbl);
    s_recentBtn    = makeFilterChip(chipBar, LV_SYMBOL_PLAY " Recent", [](lv_event_t *) { toggleSource("recent"); }, &s_recentLbl);
    s_newBtn       = makeFilterChip(chipBar, LV_SYMBOL_PLUS " New", [](lv_event_t *) { toggleSource("new"); }, &s_newLbl);
    s_creativeBtn  = makeFilterChip(chipBar, LV_SYMBOL_EDIT " Creative", [](lv_event_t *) { toggleSource("creative"); }, &s_creativeLbl);
    s_purchasedBtn = makeFilterChip(chipBar, "Purchased", [](lv_event_t *) { toggleSource("purchased"); }, &s_purchasedLbl);
    s_podcastsBtn  = makeFilterChip(chipBar, LV_SYMBOL_AUDIO " Podcasts", [](lv_event_t *) { toggleSource("podcasts"); }, &s_podcastsLbl);
    s_favsBtn      = makeFilterChip(chipBar, LV_SYMBOL_OK " Favs", [](lv_event_t *) { toggleSource("favorites"); }, &s_favsLbl);

    s_filterChip = lv_button_create(chipBar);
    lv_obj_set_size(s_filterChip, LV_SIZE_CONTENT, 38);
    lv_obj_set_style_max_width(s_filterChip, 190, 0);
    lv_obj_set_style_bg_color(s_filterChip, lv_color_hex(theme::kAccentPurple), 0);
    lv_obj_set_style_radius(s_filterChip, 19, 0);
    lv_obj_set_style_border_width(s_filterChip, 0, 0);
    lv_obj_set_style_shadow_width(s_filterChip, 0, 0);
    lv_obj_set_style_pad_hor(s_filterChip, 14, 0);
    lv_obj_set_style_pad_ver(s_filterChip, 0, 0);
    lv_obj_set_hidden(s_filterChip, true);
    lv_obj_add_event_cb(s_filterChip, [](lv_event_t *) {
        g_app.currentAuthor.clear();
        g_app.currentSeries.clear();
        ui_grid_apply_view(0);
    }, LV_EVENT_CLICKED, nullptr);
    s_filterChipLbl = lv_label_create(s_filterChip);
    lv_label_set_long_mode(s_filterChipLbl, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(s_filterChipLbl, 162, 0);
    lv_obj_set_style_text_font(s_filterChipLbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_filterChipLbl, lv_color_white(), 0);
    lv_obj_center(s_filterChipLbl);

    // Frameless 5x2 Grid (880 x 460)
    s_grid = lv_obj_create(s_libraryView);
    lv_obj_set_size(s_grid, kGridW, kGridH);
    lv_obj_set_pos(s_grid, 2, kLibHdrH);
    lv_obj_set_style_bg_opa(s_grid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_grid, 0, 0);
    lv_obj_set_style_pad_all(s_grid, 0, 0);
    lv_obj_set_scrollable(s_grid, false);
    lv_obj_set_gesture_bubble(s_grid, false);
    lv_obj_add_event_cb(s_grid, onGridGesture, LV_EVENT_GESTURE, nullptr);

    const int cellW = kGridW / GRID_COLS;  // 176
    const int cellH = kGridH / GRID_ROWS;  // 230

    for (int i = 0; i < PAGE_SIZE; i++) {
        int col = i % GRID_COLS;
        int row = i / GRID_COLS;

        lv_obj_t *cont = lv_obj_create(s_grid);
        lv_obj_set_size(cont, cellW - 4, cellH - 8);  // 172 x 222
        lv_obj_set_pos(cont, col * cellW + 2, row * cellH + 4);
        lv_obj_set_style_bg_opa(cont, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(cont, 0, 0);
        lv_obj_set_style_pad_all(cont, 0, 0);
        lv_obj_set_scrollable(cont, false);
        lv_obj_set_clickable(cont, true);
        lv_obj_set_gesture_bubble(cont, true);
        lv_obj_set_hidden(cont, true);

        lv_obj_t *frame = lv_obj_create(cont);
        lv_obj_set_size(frame, 166, 166);
        lv_obj_align(frame, LV_ALIGN_TOP_MID, 0, 0);
        lv_obj_set_style_bg_opa(frame, LV_OPA_TRANSP, 0);
        lv_obj_set_style_radius(frame, 16, 0);
        lv_obj_set_style_border_width(frame, 3, 0);
        lv_obj_set_style_border_opa(frame, LV_OPA_TRANSP, 0);
        lv_obj_set_style_pad_all(frame, 0, 0);
        lv_obj_set_scrollable(frame, false);
        lv_obj_set_clickable(frame, false);

        lv_obj_t *img = lv_image_create(frame);
        lv_obj_set_size(img, THUMB_SIZE, THUMB_SIZE);
        lv_obj_set_style_bg_color(img, lv_color_hex(theme::kBgElevated), 0);
        lv_obj_set_style_bg_opa(img, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(img, 13, 0);
        lv_obj_set_style_clip_corner(img, true, 0);
        lv_obj_center(img);
        lv_obj_set_clickable(img, false);

        lv_obj_t *lbl = lv_label_create(cont);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_size(lbl, 164, 38);
        lv_obj_set_style_text_color(lbl, lv_color_hex(theme::kTextPrimary), 0);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_line_space(lbl, 1, 0);
        lv_obj_align(lbl, LV_ALIGN_BOTTOM_MID, 0, -2);
        lv_obj_set_clickable(lbl, false);

        lv_obj_t *badge = lv_label_create(cont);
        lv_label_set_text(badge, "#1");
        lv_obj_set_style_bg_color(badge, lv_color_hex(theme::kAccentGreen), 0);
        lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
        lv_obj_set_style_text_color(badge, lv_color_white(), 0);
        lv_obj_set_style_text_font(badge, &lv_font_montserrat_12, 0);
        lv_obj_set_style_pad_hor(badge, 7, 0);
        lv_obj_set_style_pad_ver(badge, 3, 0);
        lv_obj_set_style_radius(badge, 8, 0);
        lv_obj_align_to(badge, frame, LV_ALIGN_TOP_RIGHT, -6, 6);
        lv_obj_set_hidden(badge, true);

        s_slotFrame[i] = frame;
        s_slotImg[i]   = img;
        s_slotLbl[i]   = lbl;
        s_slotBadge[i] = badge;

        lv_obj_add_event_cb(cont, [](lv_event_t *e) {
            lv_obj_t *obj = (lv_obj_t *)lv_event_get_target(e);
            int idx = -1;
            for (int k = 0; k < PAGE_SIZE; k++) {
                if (lv_obj_get_child(s_grid, k) == obj) { idx = k; break; }
            }
            if (idx >= 0 && !s_slotId[idx].empty()) {
                std::string title = app_state_title_for_id(s_slotId[idx]);
                ui_detail_open(s_slotId[idx], title);
            }
        }, LV_EVENT_CLICKED, nullptr);

        lv_obj_add_event_cb(cont, [](lv_event_t *e) {
            lv_obj_t *obj = (lv_obj_t *)lv_event_get_target(e);
            int idx = -1;
            for (int k = 0; k < PAGE_SIZE; k++) {
                if (lv_obj_get_child(s_grid, k) == obj) { idx = k; break; }
            }
            if (idx >= 0 && !s_slotId[idx].empty()) {
                ui_play_card_now(s_slotId[idx]);
                ui_grid_set_status("Playing");
            }
        }, LV_EVENT_LONG_PRESSED, nullptr);
    }

    s_emptyBox = lv_obj_create(s_grid);
    lv_obj_set_size(s_emptyBox, 460, 180);
    lv_obj_center(s_emptyBox);
    lv_obj_set_style_bg_color(s_emptyBox, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_bg_opa(s_emptyBox, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_emptyBox, lv_color_hex(theme::kBorderMuted), 0);
    lv_obj_set_style_border_width(s_emptyBox, 1, 0);
    lv_obj_set_style_radius(s_emptyBox, 18, 0);
    lv_obj_set_scrollable(s_emptyBox, false);
    lv_obj_set_gesture_bubble(s_emptyBox, true);
    lv_obj_set_hidden(s_emptyBox, true);

    s_emptyLbl = lv_label_create(s_emptyBox);
    lv_label_set_text(s_emptyLbl, "No matching cards");
    lv_obj_set_width(s_emptyLbl, 420);
    lv_obj_set_style_text_align(s_emptyLbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_emptyLbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_emptyLbl, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_align(s_emptyLbl, LV_ALIGN_TOP_MID, 0, 22);

    s_showAllBtn = lv_button_create(s_emptyBox);
    lv_obj_set_size(s_showAllBtn, 200, 52);
    lv_obj_set_style_bg_color(s_showAllBtn, lv_color_hex(p.accentPrimary), 0);
    lv_obj_set_style_radius(s_showAllBtn, 26, 0);
    lv_obj_set_style_shadow_width(s_showAllBtn, 0, 0);
    lv_obj_align(s_showAllBtn, LV_ALIGN_BOTTOM_MID, 0, -18);
    lv_obj_add_event_cb(s_showAllBtn, onAllFilterClick, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *sal = lv_label_create(s_showAllBtn);
    lv_label_set_text(sal, "Show All Cards");
    lv_obj_set_style_text_font(sal, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(sal, lv_color_white(), 0);
    lv_obj_center(sal);

    // A-Z Scrubber Rail (44 x 460 at right edge of Library view)
    s_rail = lv_obj_create(s_libraryView);
    lv_obj_set_size(s_rail, kAzRailW, kGridH);
    lv_obj_set_pos(s_rail, kContentW - kAzRailW, kLibHdrH);
    lv_obj_set_style_bg_opa(s_rail, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_rail, 0, 0);
    lv_obj_set_style_radius(s_rail, 0, 0);
    lv_obj_set_style_pad_all(s_rail, 0, 0);
    lv_obj_set_scrollable(s_rail, false);
    lv_obj_set_clickable(s_rail, true);
    lv_obj_add_event_cb(s_rail, onRailTouch, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(s_rail, onRailTouch, LV_EVENT_PRESSING, nullptr);
    lv_obj_add_event_cb(s_rail, onRailTouch, LV_EVENT_RELEASED, nullptr);
    lv_obj_add_event_cb(s_rail, onRailTouch, LV_EVENT_PRESS_LOST, nullptr);

    for (int i = 0; i < 26; i++) {
        lv_obj_t *ll = lv_label_create(s_rail);
        char s[2] = { (char)('A' + i), 0 };
        lv_label_set_text(ll, s);
        lv_obj_set_style_text_color(ll, lv_color_hex(theme::kTextMuted), 0);
        lv_obj_set_style_text_font(ll, &lv_font_montserrat_12, 0);
        lv_obj_set_size(ll, kAzRailW, 17);
        lv_obj_set_pos(ll, 0, 2 + (i * (kGridH - 6)) / 26);
        lv_obj_set_style_text_align(ll, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_clickable(ll, false);
        s_railLetters[i] = ll;
    }

    s_railBubble = lv_obj_create(scr);
    lv_obj_set_size(s_railBubble, 72, 72);
    lv_obj_set_style_bg_color(s_railBubble, lv_color_hex(theme::kAccentBlue), 0);
    lv_obj_set_style_bg_opa(s_railBubble, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_railBubble, 36, 0);
    lv_obj_set_style_border_width(s_railBubble, 2, 0);
    lv_obj_set_style_border_color(s_railBubble, lv_color_hex(0x93C5FD), 0);
    lv_obj_set_scrollable(s_railBubble, false);
    lv_obj_set_clickable(s_railBubble, false);
    lv_obj_set_hidden(s_railBubble, true);
    s_railBubbleLbl = lv_label_create(s_railBubble);
    lv_label_set_text(s_railBubbleLbl, "A");
    lv_obj_set_style_text_font(s_railBubbleLbl, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(s_railBubbleLbl, lv_color_white(), 0);
    lv_obj_center(s_railBubbleLbl);

    // Bottom dock pagination controls
    s_libBotControls = lv_obj_create(botDock);
    lv_obj_set_size(s_libBotControls, 356, kBotDockH);
    lv_obj_set_pos(s_libBotControls, 0, 0);
    lv_obj_set_style_bg_opa(s_libBotControls, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_libBotControls, 0, 0);
    lv_obj_set_style_pad_all(s_libBotControls, 0, 0);
    lv_obj_set_scrollable(s_libBotControls, false);
    lv_obj_set_hidden(s_libBotControls, true);

    s_sortBtn = lv_button_create(s_libBotControls);
    lv_obj_set_size(s_sortBtn, 112, 44);
    lv_obj_set_pos(s_sortBtn, 14, 16);
    lv_obj_set_style_bg_color(s_sortBtn, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_radius(s_sortBtn, 22, 0);
    lv_obj_set_style_border_width(s_sortBtn, 1, 0);
    lv_obj_set_style_border_color(s_sortBtn, lv_color_hex(p.borderMuted), 0);
    lv_obj_set_style_shadow_width(s_sortBtn, 0, 0);
    lv_obj_add_event_cb(s_sortBtn, onSortCycle, LV_EVENT_CLICKED, nullptr);
    s_sortLbl = lv_label_create(s_sortBtn);
    lv_label_set_text(s_sortLbl, "Sort: A-Z");
    lv_obj_set_style_text_font(s_sortLbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_sortLbl, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(s_sortLbl);

    auto mkStepBtn = [&](const char *txt, int x, lv_event_cb_t cb, lv_obj_t **outLbl) {
        lv_obj_t *b = lv_button_create(s_libBotControls);
        lv_obj_set_size(b, 40, 44);
        lv_obj_set_pos(b, x, 16);
        lv_obj_set_style_bg_color(b, lv_color_hex(p.bgElevated), 0);
        lv_obj_set_style_radius(b, 22, 0);
        lv_obj_set_style_border_width(b, 0, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, txt);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(p.textPrimary), 0);
        lv_obj_center(l);
        if (outLbl) *outLbl = l;
        return b;
    };
    s_prevBtn = mkStepBtn(LV_SYMBOL_LEFT, 130, onPrevClick, &s_prevLbl);

    s_pageDotsRow = lv_obj_create(s_libBotControls);
    lv_obj_set_size(s_pageDotsRow, 122, 44);
    lv_obj_set_pos(s_pageDotsRow, 172, 16);
    lv_obj_set_style_bg_opa(s_pageDotsRow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_pageDotsRow, 0, 0);
    lv_obj_set_style_pad_all(s_pageDotsRow, 0, 0);
    lv_obj_set_style_pad_column(s_pageDotsRow, 8, 0);
    lv_obj_set_flex_flow(s_pageDotsRow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_pageDotsRow, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(s_pageDotsRow, false);

    s_nextBtn = mkStepBtn(LV_SYMBOL_RIGHT, 296, onNextClick, &s_nextLbl);
}

void library_set_visible(bool visible) {
    if (s_libraryView)    lv_obj_set_hidden(s_libraryView, !visible);
    if (s_libBotControls) lv_obj_set_hidden(s_libBotControls, !visible);
}

void library_hide_rail_bubble() {
    if (s_railBubble) lv_obj_set_hidden(s_railBubble, true);
}

void library_update_active_borders() {
    const auto &p = theme::current();
    for (int i = 0; i < PAGE_SIZE; i++) {
        if (!s_slotFrame[i]) continue;
        bool playing = !g_app.nowPlayingId.empty() && s_slotId[i] == g_app.nowPlayingId;
        lv_obj_set_style_border_color(
            s_slotFrame[i], lv_color_hex(playing ? p.accentPlay : p.bgCanvas), 0);
        lv_obj_set_style_border_opa(s_slotFrame[i], playing ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }
}

void library_render() {
    if (!s_grid) return;

    int keepStart = std::max(0, (g_app.currentPage - 1) * PAGE_SIZE);
    int keepEnd   = std::min((int)g_app.visibleCardIdx.size(), (g_app.currentPage + 2) * PAGE_SIZE);
    cover_cache_evict(keepStart, keepEnd, ui_grid_detach_cover_dsc);

    int start = g_app.currentPage * PAGE_SIZE;
    int end   = std::min((int)g_app.visibleCardIdx.size(), start + PAGE_SIZE);
    bool showSeqBadge = !g_app.currentSeries.empty() || g_app.currentSort == "series";

    for (int i = 0; i < PAGE_SIZE; i++) {
        lv_obj_t *cont = lv_obj_get_child(s_grid, i);
        if (!cont) continue;

        if (i < end - start) {
            const CardMeta *cm = app_state_visible_card(start + i);
            if (!cm) continue;
            s_slotId[i] = cm->id;

            lv_label_set_text(s_slotLbl[i], cm->title.c_str());
            if (s_slotBadge[i]) {
                if (cm->sequenceNumber > 0 && showSeqBadge) {
                    lv_label_set_text_fmt(s_slotBadge[i], "#%d", cm->sequenceNumber);
                    lv_obj_set_hidden(s_slotBadge[i], false);
                } else {
                    lv_obj_set_hidden(s_slotBadge[i], true);
                }
            }

            const lv_image_dsc_t *dsc = cover_cache_get_dsc(cm->id);
            if (dsc) {
                lv_image_set_src(s_slotImg[i], dsc);
                lv_obj_invalidate(s_slotImg[i]);
            } else {
                lv_image_set_src(s_slotImg[i], nullptr);
                apply_placeholder_tile(s_slotImg[i], cm->id.c_str());
            }
            lv_obj_set_hidden(cont, false);
        } else {
            lv_obj_set_hidden(cont, true);
            if (s_slotImg[i]) lv_image_set_src(s_slotImg[i], nullptr);
            s_slotId[i].clear();
        }
    }

    library_update_active_borders();
    updatePaginationWidgets();
    updateRailAppearance();

    if (s_emptyBox) {
        bool empty = g_app.visibleCardIdx.empty() && !g_app.libraryCards.empty();
        lv_obj_set_hidden(s_emptyBox, !empty);
        if (empty && s_emptyLbl) {
            if (!g_app.currentSeries.empty()) {
                lv_label_set_text_fmt(s_emptyLbl, "No cards found in \"%s\"", g_app.currentSeries.c_str());
            } else if (!g_app.currentAuthor.empty()) {
                lv_label_set_text_fmt(s_emptyLbl, "No cards found by %s", g_app.currentAuthor.c_str());
            } else if (g_app.currentSource == "favorites") {
                lv_label_set_text(s_emptyLbl, "No favourites yet.\nTap Favourite on any card.");
            } else if (g_app.currentSource == "podcasts") {
                lv_label_set_text(s_emptyLbl, "No podcast cards in this library");
            } else if (g_app.currentSource == "creative") {
                lv_label_set_text(s_emptyLbl, "No Make-Your-Own cards found");
            } else {
                lv_label_set_text(s_emptyLbl, "No matching cards");
            }
        }
    }
}

void library_load_page(int page, int navDir) {
    s_loading = true;
    s_loadingStartMs = (uint64_t)(esp_timer_get_time() / 1000ULL);
    s_lastNavDir = navDir;
    app_state_set_current_page(page);
    s_pendingPage = -1;
    ui_schedule_save_ui();

    library_render();
    if (active_tab() == kTabLibrary) animateGridIn(navDir);

    if (g_app.visibleCardIdx.empty()) {
        if (g_app.currentSource == "recent")         ui_grid_set_status("No recent plays");
        else if (g_app.currentSource == "favorites") ui_grid_set_status("No favourites");
        else if (g_app.currentSource == "new")       ui_grid_set_status("No dated cards");
        else if (g_app.currentSource == "podcasts")  ui_grid_set_status("No podcasts");
        else                                         ui_grid_set_status("No cards");
        s_loading = false;
        return;
    }

    int start = g_app.currentPage * PAGE_SIZE;
    int count = std::min((int)g_app.visibleCardIdx.size() - start, PAGE_SIZE);
    bool allReady = true;
    for (int i = 0; i < count; i++) {
        const CardMeta *c = app_state_visible_card(start + i);
        if (c && !cover_cache_has(c->id) && !cover_cache_is_no_cover(c->id)) {
            allReady = false;
            break;
        }
    }

    if (allReady) {
        ui_grid_set_status("Ready");
        s_loading = false;
    } else {
        ui_grid_set_status("Loading covers...");
        net_fetch_page(g_app.currentPage);
    }
}

void library_go_to_page(int target, int navDir) {
    int maxP = app_state_max_page();
    target = std::max(0, std::min(target, maxP - 1));
    if (library_is_loading()) {
        s_pendingPage = target;
        s_lastNavDir = navDir;
        app_state_set_current_page(target);
        library_render();
        if (active_tab() == kTabLibrary) animateGridIn(navDir);
        ui_grid_set_status("Loading...");
    } else {
        library_load_page(target, navDir);
    }
}

void library_update_filter_buttons() {
    const auto &p = theme::current();
    auto styleBtn = [&](lv_obj_t *b, lv_obj_t *lbl, bool active, uint32_t activeCol) {
        if (b) lv_obj_set_style_bg_color(b, lv_color_hex(active ? activeCol : p.bgElevated), 0);
        if (lbl) lv_obj_set_style_text_color(
            lbl, active ? lv_color_white() : lv_color_hex(p.textPrimary), 0);
    };

    bool isAll = g_app.currentSource.empty() && g_app.currentAuthor.empty() && g_app.currentSeries.empty();
    styleBtn(s_allBtn,       s_allLbl,       isAll,                               p.accentPrimary);
    styleBtn(s_recentBtn,    s_recentLbl,    g_app.currentSource == "recent",     p.accentSecondary);
    styleBtn(s_newBtn,       s_newLbl,       g_app.currentSource == "new",        theme::kAccentAmber);
    styleBtn(s_creativeBtn,  s_creativeLbl,  g_app.currentSource == "creative",   p.accentPlay);
    styleBtn(s_purchasedBtn, s_purchasedLbl, g_app.currentSource == "purchased",  p.accentPrimary);
    styleBtn(s_podcastsBtn,  s_podcastsLbl,  g_app.currentSource == "podcasts",   theme::kAccentAmber);
    styleBtn(s_favsBtn,      s_favsLbl,      g_app.currentSource == "favorites",  theme::kAccentAmber);

    bool browsingFilter = !g_app.currentSeries.empty() || !g_app.currentAuthor.empty();
    if (s_filterChip && s_filterChipLbl) {
        lv_obj_set_style_bg_color(s_filterChip, lv_color_hex(p.accentSecondary), 0);
        if (browsingFilter) {
            std::string txt = !g_app.currentSeries.empty() ? g_app.currentSeries : g_app.currentAuthor;
            txt += "  " LV_SYMBOL_CLOSE;
            lv_label_set_text(s_filterChipLbl, txt.c_str());
            lv_obj_set_hidden(s_filterChip, false);
        } else {
            lv_obj_set_hidden(s_filterChip, true);
        }
    }

    if (s_sortBtn && s_sortLbl) {
        bool sortFixed = (g_app.currentSource == "recent" || g_app.currentSource == "favorites" ||
                          g_app.currentSource == "new" || !g_app.currentSeries.empty());
        const char *label = "Sort: A-Z";
        if (g_app.currentSource == "recent")         label = "Recent";
        else if (g_app.currentSource == "favorites") label = "Pinned";
        else if (g_app.currentSource == "new")       label = "Newest";
        else if (!g_app.currentSeries.empty())       label = "Order: #";
        else if (g_app.currentSort == "title_desc")  label = "Sort: Z-A";
        else if (g_app.currentSort == "author")      label = "Sort: Author";
        else if (g_app.currentSort == "series")      label = "Sort: Series";
        lv_label_set_text(s_sortLbl, label);
        lv_obj_set_clickable(s_sortBtn, !sortFixed);
        lv_obj_set_style_opa(s_sortBtn, sortFixed ? LV_OPA_50 : LV_OPA_COVER, 0);
    }
}

void library_apply_theme() {
    const auto &p = theme::current();
    for (int i = 0; i < PAGE_SIZE; i++) {
        if (s_slotImg[i]) lv_obj_set_style_bg_color(s_slotImg[i], lv_color_hex(p.bgElevated), 0);
        if (s_slotLbl[i]) lv_obj_set_style_text_color(s_slotLbl[i], lv_color_hex(p.textPrimary), 0);
    }
    if (s_emptyBox) {
        lv_obj_set_style_bg_color(s_emptyBox, lv_color_hex(p.bgBar), 0);
        lv_obj_set_style_border_color(s_emptyBox, lv_color_hex(p.borderMuted), 0);
    }
    if (s_emptyLbl)   lv_obj_set_style_text_color(s_emptyLbl, lv_color_hex(p.textPrimary), 0);
    if (s_showAllBtn) lv_obj_set_style_bg_color(s_showAllBtn, lv_color_hex(p.accentPrimary), 0);
    if (s_railBubble) {
        lv_obj_set_style_bg_color(s_railBubble, lv_color_hex(p.accentPrimary), 0);
        lv_obj_set_style_border_color(s_railBubble, lv_color_hex(p.accentPrimary), 0);
    }
    if (s_sortBtn) {
        lv_obj_set_style_bg_color(s_sortBtn, lv_color_hex(p.bgElevated), 0);
        lv_obj_set_style_border_color(s_sortBtn, lv_color_hex(p.borderMuted), 0);
    }
    if (s_sortLbl)  lv_obj_set_style_text_color(s_sortLbl, lv_color_hex(p.textPrimary), 0);
    if (s_prevBtn)  lv_obj_set_style_bg_color(s_prevBtn, lv_color_hex(p.bgElevated), 0);
    if (s_prevLbl)  lv_obj_set_style_text_color(s_prevLbl, lv_color_hex(p.textPrimary), 0);
    if (s_nextBtn)  lv_obj_set_style_bg_color(s_nextBtn, lv_color_hex(p.bgElevated), 0);
    if (s_nextLbl)  lv_obj_set_style_text_color(s_nextLbl, lv_color_hex(p.textPrimary), 0);

    library_update_filter_buttons();
    library_update_active_borders();
    updatePaginationWidgets();
    updateRailAppearance();
}

void library_on_covers_ready() {
    for (int i = 0; i < PAGE_SIZE; i++) {
        if (!s_slotImg[i] || s_slotId[i].empty() || lv_image_get_src(s_slotImg[i]) != nullptr) {
            continue;
        }
        const lv_image_dsc_t *dsc = cover_cache_get_dsc(s_slotId[i]);
        if (dsc) {
            lv_image_cache_drop(dsc);
            lv_image_set_src(s_slotImg[i], dsc);
            lv_obj_invalidate(s_slotImg[i]);
        }
    }
}

void library_on_page_covers_ready(int page) {
    s_loading = false;
    if (page == g_app.currentPage) {
        int start = page * PAGE_SIZE;
        int count = std::min((int)g_app.visibleCardIdx.size() - start, PAGE_SIZE);
        for (int i = 0; i < count; i++) {
            const CardMeta *c = app_state_visible_card(start + i);
            if (!c || !s_slotImg[i] || s_slotId[i] != c->id) continue;
            const lv_image_dsc_t *dsc = cover_cache_get_dsc(c->id);
            if (dsc) {
                lv_image_cache_drop(dsc);
                lv_image_set_src(s_slotImg[i], nullptr);
                lv_image_set_src(s_slotImg[i], dsc);
                lv_obj_invalidate(s_slotImg[i]);
            }
        }
        ui_grid_set_status("Ready");
        ui_grid_update_now_playing();
    }
    ui_grid_on_covers_ready(false);
    if (s_pendingPage >= 0) {
        int next = s_pendingPage;
        s_pendingPage = -1;
        library_load_page(next, s_lastNavDir);
    }
}

void library_detach_cover_dsc(const lv_image_dsc_t *dsc) {
    for (int i = 0; i < PAGE_SIZE; i++) {
        if (s_slotImg[i] && lv_image_get_src(s_slotImg[i]) == dsc) {
            lv_image_set_src(s_slotImg[i], nullptr);
        }
    }
}

bool library_is_loading() {
    if (s_loading) {
        uint64_t now = (uint64_t)(esp_timer_get_time() / 1000ULL);
        if (now > s_loadingStartMs + 15000ULL) {
            ESP_LOGW(TAG, "cover load timed out; clearing loading guard");
            s_loading = false;
        }
    }
    return s_loading;
}

bool library_has_pending_page() {
    return s_pendingPage >= 0;
}

void library_clear_pending_page() {
    s_pendingPage = -1;
}

}  // namespace ui_shell
