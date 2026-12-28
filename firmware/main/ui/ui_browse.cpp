// ui_browse.cpp — Inline Series & Authors split browse view.
#include "ui_grid_internal.h"
#include "ui_internal.h"
#include "ui_theme.h"

#include <algorithm>
#include <string>
#include <vector>

#include "lvgl.h"

#include "app/app_state.h"
#include "net/net_task.h"

namespace ui_shell {

namespace {

lv_obj_t *s_browseView = nullptr;
lv_obj_t *s_browseLeftList = nullptr;
lv_obj_t *s_browseRightTitle = nullptr;
lv_obj_t *s_browseRightFilterBtn = nullptr;
lv_obj_t *s_browseRightGrid = nullptr;
int       s_browseSelectedIdx = 0;
std::vector<SeriesDetail> s_browseSeries;
std::vector<AuthorInfo>   s_browseAuthors;
std::vector<std::string>  s_browseLeftCardIds;
std::vector<std::string>  s_browseGridCardIds;
std::vector<lv_obj_t *>   s_browseLeftImgs;
std::vector<lv_obj_t *>   s_browseRightImgs;

void requestBrowseCovers() {
    std::vector<std::string> wanted;
    wanted.reserve(s_browseGridCardIds.size() + s_browseLeftCardIds.size() + 1);
    for (const std::string &id : s_browseGridCardIds) {
        if (!id.empty()) wanted.push_back(id);
    }
    int n = (int)s_browseLeftCardIds.size();
    if (n > 0) {
        int center = std::max(0, std::min(s_browseSelectedIdx, n - 1));
        if (!s_browseLeftCardIds[center].empty()) {
            wanted.push_back(s_browseLeftCardIds[center]);
        }
        for (int d = 1; center - d >= 0 || center + d < n; d++) {
            if (center - d >= 0 && !s_browseLeftCardIds[center - d].empty()) {
                wanted.push_back(s_browseLeftCardIds[center - d]);
            }
            if (center + d < n && !s_browseLeftCardIds[center + d].empty()) {
                wanted.push_back(s_browseLeftCardIds[center + d]);
            }
        }
    }
    if (!g_app.nowPlayingId.empty()) {
        wanted.push_back(g_app.nowPlayingId);
    }
    net_fetch_covers(wanted);
}

void populateBrowseRightPane() {
    if (!s_browseRightGrid) return;
    s_browseRightImgs.clear();
    s_browseGridCardIds.clear();
    lv_obj_clean(s_browseRightGrid);

    int tab = active_tab();
    bool authorsMode = (tab == kTabAuthors);
    std::vector<const CardMeta *> cards;
    std::string heading;
    if (!authorsMode) {
        if (s_browseSelectedIdx >= 0 && s_browseSelectedIdx < (int)s_browseSeries.size()) {
            const auto &s = s_browseSeries[s_browseSelectedIdx];
            heading = s.name + "  (" + std::to_string(s.count) + ")";
            cards = app_state_cards_in_series(s.name);
        }
    } else {
        if (s_browseSelectedIdx >= 0 && s_browseSelectedIdx < (int)s_browseAuthors.size()) {
            const auto &a = s_browseAuthors[s_browseSelectedIdx];
            heading = a.name + "  (" + std::to_string(a.count) + ")";
            cards = app_state_cards_by_author(a.name);
        }
    }

    if (s_browseRightTitle) {
        lv_label_set_text(s_browseRightTitle, heading.empty() ? "Select a collection" : heading.c_str());
    }
    if (s_browseRightFilterBtn) {
        lv_obj_set_hidden(s_browseRightFilterBtn, cards.empty());
    }
    if (cards.empty()) {
        if (tab == kTabSeries || tab == kTabAuthors) {
            requestBrowseCovers();
        }
        return;
    }

    s_browseGridCardIds.reserve(cards.size());
    s_browseRightImgs.reserve(cards.size());
    for (size_t i = 0; i < cards.size(); i++) {
        const CardMeta *cm = cards[i];
        s_browseGridCardIds.push_back(cm->id);

        lv_obj_t *tile = lv_obj_create(s_browseRightGrid);
        lv_obj_set_size(tile, 188, 202);
        lv_obj_set_style_bg_opa(tile, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(tile, 0, 0);
        lv_obj_set_style_pad_all(tile, 2, 0);
        lv_obj_set_scrollable(tile, false);
        lv_obj_set_clickable(tile, true);
        lv_obj_set_gesture_bubble(tile, true);
        lv_obj_set_user_data(tile, (void *)(intptr_t)i);

        lv_obj_t *img = lv_image_create(tile);
        lv_obj_set_size(img, 144, 144);
        lv_obj_set_style_radius(img, 12, 0);
        lv_obj_set_style_clip_corner(img, true, 0);
        lv_obj_align(img, LV_ALIGN_TOP_MID, 0, 4);
        bind_cover_scaled(img, cm->id, 144);
        s_browseRightImgs.push_back(img);

        if (cm->sequenceNumber > 0) {
            lv_obj_t *badge = lv_label_create(tile);
            lv_label_set_text_fmt(badge, "#%d", cm->sequenceNumber);
            lv_obj_set_style_bg_color(badge, lv_color_hex(theme::kAccentGreen), 0);
            lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
            lv_obj_set_style_text_color(badge, lv_color_white(), 0);
            lv_obj_set_style_text_font(badge, &lv_font_montserrat_12, 0);
            lv_obj_set_style_pad_hor(badge, 6, 0);
            lv_obj_set_style_pad_ver(badge, 2, 0);
            lv_obj_set_style_radius(badge, 8, 0);
            lv_obj_align_to(badge, img, LV_ALIGN_TOP_RIGHT, -4, 4);
        }

        lv_obj_t *lbl = lv_label_create(tile);
        lv_label_set_text(lbl, cm->title.c_str());
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_size(lbl, 180, 38);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(theme::current().textPrimary), 0);
        lv_obj_align(lbl, LV_ALIGN_BOTTOM_MID, 0, -2);

        lv_obj_add_event_cb(tile, [](lv_event_t *e) {
            size_t idx = (size_t)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx < s_browseGridCardIds.size()) {
                std::string cid = s_browseGridCardIds[idx];
                std::string t = app_state_title_for_id(cid);
                ui_detail_open(cid, t);
            }
        }, LV_EVENT_CLICKED, nullptr);

        lv_obj_add_event_cb(tile, [](lv_event_t *e) {
            size_t idx = (size_t)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx < s_browseGridCardIds.size()) {
                ui_play_card_now(s_browseGridCardIds[idx]);
            }
        }, LV_EVENT_LONG_PRESSED, nullptr);
    }

    if (tab == kTabSeries || tab == kTabAuthors) {
        requestBrowseCovers();
    }
}

void refreshBrowseLeftHighlight() {
    if (!s_browseLeftList) return;
    const auto &p = theme::current();
    bool authorsMode = (active_tab() == kTabAuthors);
    uint32_t cnt = lv_obj_get_child_count(s_browseLeftList);
    for (uint32_t i = 0; i < cnt; i++) {
        lv_obj_t *row = lv_obj_get_child(s_browseLeftList, (int32_t)i);
        if (!row) continue;
        bool sel = ((int)i == s_browseSelectedIdx);
        lv_obj_set_style_bg_color(
            row, lv_color_hex(sel ? (authorsMode ? p.accentPrimary : p.accentSecondary)
                                  : p.bgCard),
            0);
        lv_obj_t *nl = lv_obj_get_child(row, 1);
        if (nl) {
            lv_obj_set_style_text_color(
                nl, sel ? lv_color_white() : lv_color_hex(p.textPrimary), 0);
        }
    }
}

}  // namespace

void browse_create(lv_obj_t *scr) {
    s_browseView = lv_obj_create(scr);
    lv_obj_set_size(s_browseView, kContentW, kContentH);
    lv_obj_set_pos(s_browseView, kContentX, 0);
    lv_obj_set_style_bg_opa(s_browseView, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_browseView, 0, 0);
    lv_obj_set_style_pad_all(s_browseView, 0, 0);
    lv_obj_set_scrollable(s_browseView, false);
    lv_obj_set_hidden(s_browseView, true);

    s_browseLeftList = lv_obj_create(s_browseView);
    lv_obj_set_size(s_browseLeftList, 296, kContentH);
    lv_obj_set_pos(s_browseLeftList, 0, 0);
    lv_obj_set_style_bg_color(s_browseLeftList, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_bg_opa(s_browseLeftList, LV_OPA_60, 0);
    lv_obj_set_style_border_width(s_browseLeftList, 1, 0);
    lv_obj_set_style_border_side(s_browseLeftList, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_border_color(s_browseLeftList, lv_color_hex(theme::kBorderMuted), 0);
    lv_obj_set_style_radius(s_browseLeftList, 0, 0);
    lv_obj_set_style_pad_all(s_browseLeftList, 12, 0);
    lv_obj_set_style_pad_row(s_browseLeftList, 8, 0);
    lv_obj_set_flex_flow(s_browseLeftList, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_gesture_bubble(s_browseLeftList, true);

    lv_obj_t *rightPane = lv_obj_create(s_browseView);
    lv_obj_set_size(rightPane, kContentW - 296, kContentH);
    lv_obj_set_pos(rightPane, 296, 0);
    lv_obj_set_style_bg_opa(rightPane, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(rightPane, 0, 0);
    lv_obj_set_style_pad_all(rightPane, 0, 0);
    lv_obj_set_scrollable(rightPane, false);

    lv_obj_t *subHdr = lv_obj_create(rightPane);
    lv_obj_set_size(subHdr, kContentW - 296, 56);
    lv_obj_set_pos(subHdr, 0, 0);
    lv_obj_set_style_bg_opa(subHdr, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(subHdr, 0, 0);
    lv_obj_set_style_pad_hor(subHdr, 18, 0);
    lv_obj_set_scrollable(subHdr, false);

    s_browseRightTitle = lv_label_create(subHdr);
    lv_label_set_text(s_browseRightTitle, "");
    lv_label_set_long_mode(s_browseRightTitle, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_browseRightTitle, 344);
    lv_obj_set_height(s_browseRightTitle, lv_font_get_line_height(&lv_font_montserrat_20));
    lv_obj_set_style_text_font(s_browseRightTitle, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_browseRightTitle, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_align(s_browseRightTitle, LV_ALIGN_LEFT_MID, 0, 0);

    s_browseRightFilterBtn = lv_button_create(subHdr);
    lv_obj_set_size(s_browseRightFilterBtn, 126, 38);
    lv_obj_set_style_bg_color(s_browseRightFilterBtn, lv_color_hex(theme::kAccentBlue), 0);
    lv_obj_set_style_radius(s_browseRightFilterBtn, 19, 0);
    lv_obj_set_style_shadow_width(s_browseRightFilterBtn, 0, 0);
    lv_obj_align(s_browseRightFilterBtn, LV_ALIGN_RIGHT_MID, -124, 0);
    lv_obj_t *fbl = lv_label_create(s_browseRightFilterBtn);
    lv_label_set_text(fbl, "Filter Grid");
    lv_obj_set_style_text_font(fbl, &lv_font_montserrat_14, 0);
    lv_obj_center(fbl);
    lv_obj_add_event_cb(s_browseRightFilterBtn, [](lv_event_t *) {
        bool authorsMode = (active_tab() == kTabAuthors);
        if (!authorsMode) {
            if (s_browseSelectedIdx >= 0 && s_browseSelectedIdx < (int)s_browseSeries.size()) {
                g_app.currentSeries = s_browseSeries[s_browseSelectedIdx].name;
                g_app.currentAuthor.clear();
                g_app.currentSource.clear();
            }
        } else {
            if (s_browseSelectedIdx >= 0 && s_browseSelectedIdx < (int)s_browseAuthors.size()) {
                g_app.currentAuthor = s_browseAuthors[s_browseSelectedIdx].name;
                g_app.currentSeries.clear();
                g_app.currentSource.clear();
            }
        }
        ui_grid_show_tab(kTabLibrary);
        ui_grid_apply_view(0);
    }, LV_EVENT_CLICKED, nullptr);

    s_browseRightGrid = lv_obj_create(rightPane);
    lv_obj_set_size(s_browseRightGrid, kContentW - 296, kContentH - 56);
    lv_obj_set_pos(s_browseRightGrid, 0, 56);
    lv_obj_set_style_bg_opa(s_browseRightGrid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_browseRightGrid, 0, 0);
    lv_obj_set_style_pad_all(s_browseRightGrid, 16, 0);
    lv_obj_set_style_pad_column(s_browseRightGrid, 14, 0);
    lv_obj_set_style_pad_row(s_browseRightGrid, 14, 0);
    lv_obj_set_flex_flow(s_browseRightGrid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_gesture_bubble(s_browseRightGrid, true);
}

void browse_set_visible(bool visible) {
    if (s_browseView) lv_obj_set_hidden(s_browseView, !visible);
}

void browse_set_selected(int idx) {
    s_browseSelectedIdx = idx;
}

void browse_refresh() {
    if (!s_browseLeftList) return;
    const auto &p = theme::current();
    s_browseLeftImgs.clear();
    s_browseLeftCardIds.clear();
    lv_obj_clean(s_browseLeftList);

    bool authorsMode = (active_tab() == kTabAuthors);

    auto addLeftRow = [&](size_t idx, const std::string &title, int count, const std::string &thumbId) {
        lv_obj_t *b = lv_button_create(s_browseLeftList);
        lv_obj_set_size(b, LV_PCT(100), 60);
        lv_obj_set_style_bg_color(b, lv_color_hex(p.bgCard), 0);
        lv_obj_set_style_radius(b, 12, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_pad_all(b, 8, 0);
        lv_obj_set_user_data(b, (void *)(intptr_t)idx);

        lv_obj_t *thumb = lv_image_create(b);
        lv_obj_set_size(thumb, 44, 44);
        lv_obj_set_style_radius(thumb, 8, 0);
        lv_obj_set_style_clip_corner(thumb, true, 0);
        lv_obj_align(thumb, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_set_clickable(thumb, false);
        bind_cover_scaled(thumb, thumbId, 44);
        s_browseLeftCardIds.push_back(thumbId);
        s_browseLeftImgs.push_back(thumb);

        lv_obj_t *nl = lv_label_create(b);
        lv_label_set_text(nl, title.c_str());
        lv_label_set_long_mode(nl, LV_LABEL_LONG_DOT);
        lv_obj_set_width(nl, 198);
        lv_obj_set_style_max_height(nl, 2 * lv_font_get_line_height(&lv_font_montserrat_14), 0);
        lv_obj_set_style_text_font(nl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(nl, lv_color_hex(p.textPrimary), 0);
        lv_obj_align(nl, LV_ALIGN_LEFT_MID, 54, 0);
        lv_obj_set_clickable(nl, false);

        lv_obj_t *badge = lv_label_create(b);
        lv_label_set_text_fmt(badge, "%d", count);
        lv_obj_set_style_bg_color(badge, lv_color_hex(theme::kAccentGreen), 0);
        lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
        lv_obj_set_style_text_color(badge, lv_color_white(), 0);
        lv_obj_set_style_text_font(badge, &lv_font_montserrat_12, 0);
        lv_obj_set_style_pad_hor(badge, 5, 0);
        lv_obj_set_style_pad_ver(badge, 1, 0);
        lv_obj_set_style_radius(badge, 7, 0);
        lv_obj_set_style_min_width(badge, 18, 0);
        lv_obj_set_style_text_align(badge, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align_to(badge, thumb, LV_ALIGN_BOTTOM_RIGHT, 6, 4);
        lv_obj_set_clickable(badge, false);

        lv_obj_add_event_cb(b, [](lv_event_t *e) {
            s_browseSelectedIdx = (int)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            refreshBrowseLeftHighlight();
            populateBrowseRightPane();
        }, LV_EVENT_CLICKED, nullptr);
    };

    if (!authorsMode) {
        s_browseSeries = app_state_build_series(true);
        if (s_browseSeries.empty()) {
            lv_obj_t *l = lv_label_create(s_browseLeftList);
            lv_label_set_text(l, "No series detected");
            lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
            lv_obj_set_style_text_color(l, lv_color_hex(theme::kTextMuted), 0);
            lv_obj_set_style_pad_all(l, 12, 0);
            populateBrowseRightPane();
            return;
        }
        if (s_browseSelectedIdx < 0 || s_browseSelectedIdx >= (int)s_browseSeries.size()) {
            s_browseSelectedIdx = 0;
        }
        for (size_t i = 0; i < s_browseSeries.size(); i++) {
            std::string tid = !s_browseSeries[i].cards.empty() ? s_browseSeries[i].cards[0].id : "";
            addLeftRow(i, s_browseSeries[i].name, s_browseSeries[i].count, tid);
        }
    } else {
        s_browseAuthors = app_state_build_authors();
        if (s_browseAuthors.empty()) {
            lv_obj_t *l = lv_label_create(s_browseLeftList);
            lv_label_set_text(l, "No authors found");
            lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
            lv_obj_set_style_text_color(l, lv_color_hex(theme::kTextMuted), 0);
            lv_obj_set_style_pad_all(l, 12, 0);
            populateBrowseRightPane();
            return;
        }
        if (s_browseSelectedIdx < 0 || s_browseSelectedIdx >= (int)s_browseAuthors.size()) {
            s_browseSelectedIdx = 0;
        }
        for (size_t i = 0; i < s_browseAuthors.size(); i++) {
            auto acards = app_state_cards_by_author(s_browseAuthors[i].name);
            std::string tid = !acards.empty() ? acards[0]->id : "";
            addLeftRow(i, s_browseAuthors[i].name, s_browseAuthors[i].count, tid);
        }
    }

    refreshBrowseLeftHighlight();
    populateBrowseRightPane();
}

void browse_apply_theme() {
    const auto &p = theme::current();
    if (s_browseLeftList) {
        lv_obj_set_style_bg_color(s_browseLeftList, lv_color_hex(p.bgBar), 0);
        lv_obj_set_style_border_color(s_browseLeftList, lv_color_hex(p.borderMuted), 0);
    }
    if (s_browseRightTitle) lv_obj_set_style_text_color(s_browseRightTitle, lv_color_hex(p.textPrimary), 0);
    if (s_browseRightFilterBtn) lv_obj_set_style_bg_color(s_browseRightFilterBtn, lv_color_hex(p.accentPrimary), 0);
    browse_refresh();
}

void browse_on_covers_ready() {
    size_t leftCount = std::min(s_browseLeftImgs.size(), s_browseLeftCardIds.size());
    for (size_t i = 0; i < leftCount; i++) {
        rebind_cover_if_missing(s_browseLeftImgs[i], s_browseLeftCardIds[i], 44);
    }
    size_t rightCount = std::min(s_browseRightImgs.size(), s_browseGridCardIds.size());
    for (size_t i = 0; i < rightCount; i++) {
        rebind_cover_if_missing(s_browseRightImgs[i], s_browseGridCardIds[i], 144);
    }
}

void browse_touch_lru_covers() {
    for (const std::string &id : s_browseGridCardIds) {
        if (!id.empty()) cover_cache_get_dsc(id);
    }
    for (const std::string &id : s_browseLeftCardIds) {
        if (!id.empty()) cover_cache_get_dsc(id);
    }
}

void browse_detach_cover_dsc(const lv_image_dsc_t *dsc) {
    auto detachIfMatch = [&](lv_obj_t *img) {
        if (img && lv_image_get_src(img) == dsc) {
            lv_image_set_src(img, nullptr);
        }
    };
    for (lv_obj_t *img : s_browseLeftImgs) detachIfMatch(img);
    for (lv_obj_t *img : s_browseRightImgs) detachIfMatch(img);
}

}  // namespace ui_shell
