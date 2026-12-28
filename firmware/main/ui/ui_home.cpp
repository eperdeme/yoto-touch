// ui_home.cpp — Editorial Home view: Favourites / Jump Back In shelf and
// Favourite Series stacked-card shelf.
#include "ui_grid_internal.h"
#include "ui_internal.h"
#include "ui_theme.h"

#include <algorithm>
#include <string>
#include <vector>

#include "lvgl.h"

#include "app/app_state.h"
#include "app/config.h"
#include "net/net_task.h"

namespace ui_shell {

namespace {

static const int kHomeSlots = 4;

lv_obj_t *s_homeView = nullptr;
lv_obj_t *s_homeTitle = nullptr;
lv_obj_t *s_homeRecentHdr = nullptr;
lv_obj_t *s_homeShelfToggleBtn = nullptr;
lv_obj_t *s_homeShelfToggleLbl = nullptr;
lv_obj_t *s_homeRecentWrap[kHomeSlots] = {};
lv_obj_t *s_homeRecentFrame[kHomeSlots] = {};
lv_obj_t *s_homeRecentImg[kHomeSlots] = {};
lv_obj_t *s_homeRecentFavBadge[kHomeSlots] = {};
lv_obj_t *s_homeRecentLbl[kHomeSlots] = {};
std::string s_homeRecentIds[kHomeSlots];
bool s_homePreferFavorites = true;

lv_obj_t *s_homeSeriesHdr = nullptr;
lv_obj_t *s_homeSeeAllBtn = nullptr;
lv_obj_t *s_homeSeeAllLbl = nullptr;
lv_obj_t *s_homeSeriesWrap[kHomeSlots] = {};
lv_obj_t *s_homeSeriesBackImg[kHomeSlots] = {};
lv_obj_t *s_homeSeriesFrontImg[kHomeSlots] = {};
lv_obj_t *s_homeSeriesTitle[kHomeSlots] = {};
lv_obj_t *s_homeSeriesSub[kHomeSlots] = {};
std::string s_homeSeriesNames[kHomeSlots];
std::string s_homeSeriesFrontIds[kHomeSlots];
std::string s_homeSeriesBackIds[kHomeSlots];
bool s_homeRow2IsCards = false;

void requestHomeCovers() {
    std::vector<std::string> wanted;
    wanted.reserve(kHomeSlots * 3 + 1);
    for (int i = 0; i < kHomeSlots; i++) {
        if (!s_homeRecentIds[i].empty())      wanted.push_back(s_homeRecentIds[i]);
        if (!s_homeSeriesFrontIds[i].empty()) wanted.push_back(s_homeSeriesFrontIds[i]);
        if (!s_homeSeriesBackIds[i].empty())  wanted.push_back(s_homeSeriesBackIds[i]);
    }
    if (!g_app.nowPlayingId.empty()) {
        wanted.push_back(g_app.nowPlayingId);
    }
    net_fetch_covers(wanted);
}

}  // namespace

void home_create(lv_obj_t *scr) {
    const auto &p = theme::current();

    s_homeView = lv_obj_create(scr);
    lv_obj_set_size(s_homeView, kContentW, kContentH);
    lv_obj_set_pos(s_homeView, kContentX, 0);
    lv_obj_set_style_bg_opa(s_homeView, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_homeView, 0, 0);
    lv_obj_set_style_pad_all(s_homeView, 0, 0);
    lv_obj_set_scrollable(s_homeView, false);

    s_homeTitle = lv_label_create(s_homeView);
    lv_label_set_text(s_homeTitle, "Home");
    lv_obj_set_pos(s_homeTitle, 20, 14);
    lv_obj_set_style_text_font(s_homeTitle, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_homeTitle, lv_color_hex(p.textPrimary), 0);

    s_homeRecentHdr = lv_label_create(s_homeView);
    lv_label_set_text(s_homeRecentHdr, "Jump Back In");
    lv_obj_set_pos(s_homeRecentHdr, 20, 56);
    lv_obj_set_style_text_font(s_homeRecentHdr, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_homeRecentHdr, lv_color_hex(theme::kTextMuted), 0);

    s_homeShelfToggleBtn = lv_button_create(s_homeView);
    lv_obj_set_size(s_homeShelfToggleBtn, 150, 30);
    lv_obj_set_pos(s_homeShelfToggleBtn, 180, 50);
    lv_obj_set_style_bg_color(s_homeShelfToggleBtn, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_radius(s_homeShelfToggleBtn, 15, 0);
    lv_obj_set_style_shadow_width(s_homeShelfToggleBtn, 0, 0);
    lv_obj_set_hidden(s_homeShelfToggleBtn, true);
    lv_obj_add_event_cb(s_homeShelfToggleBtn, [](lv_event_t *) {
        s_homePreferFavorites = !s_homePreferFavorites;
        home_refresh();
    }, LV_EVENT_CLICKED, nullptr);
    s_homeShelfToggleLbl = lv_label_create(s_homeShelfToggleBtn);
    lv_label_set_text(s_homeShelfToggleLbl, "Show Recent");
    lv_obj_set_style_text_font(s_homeShelfToggleLbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_homeShelfToggleLbl, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(s_homeShelfToggleLbl);

    for (int i = 0; i < kHomeSlots; i++) {
        lv_obj_t *wrap = lv_obj_create(s_homeView);
        lv_obj_set_size(wrap, 204, 206);
        lv_obj_set_pos(wrap, 20 + i * 224, 84);
        lv_obj_set_style_bg_opa(wrap, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(wrap, 0, 0);
        lv_obj_set_style_pad_all(wrap, 0, 0);
        lv_obj_set_scrollable(wrap, false);
        lv_obj_set_clickable(wrap, true);
        lv_obj_set_hidden(wrap, true);
        lv_obj_set_user_data(wrap, (void *)(intptr_t)i);

        lv_obj_t *frame = lv_obj_create(wrap);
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

        lv_obj_t *fav = lv_label_create(wrap);
        lv_label_set_text(fav, LV_SYMBOL_OK);
        lv_obj_set_style_bg_color(fav, lv_color_hex(theme::kAccentAmber), 0);
        lv_obj_set_style_bg_opa(fav, LV_OPA_COVER, 0);
        lv_obj_set_style_text_color(fav, lv_color_white(), 0);
        lv_obj_set_style_text_font(fav, &lv_font_montserrat_12, 0);
        lv_obj_set_style_pad_hor(fav, 6, 0);
        lv_obj_set_style_pad_ver(fav, 3, 0);
        lv_obj_set_style_radius(fav, 10, 0);
        lv_obj_align_to(fav, frame, LV_ALIGN_TOP_LEFT, 8, 8);
        lv_obj_set_hidden(fav, true);
        lv_obj_set_clickable(fav, false);

        lv_obj_t *lbl = lv_label_create(wrap);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_size(lbl, 196, 36);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(theme::kTextPrimary), 0);
        lv_obj_align(lbl, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_clickable(lbl, false);

        lv_obj_add_event_cb(wrap, [](lv_event_t *e) {
            int idx = (int)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx >= 0 && idx < kHomeSlots && !s_homeRecentIds[idx].empty()) {
                std::string cid = s_homeRecentIds[idx];
                ui_detail_open(cid, app_state_title_for_id(cid));
            }
        }, LV_EVENT_CLICKED, nullptr);
        lv_obj_add_event_cb(wrap, [](lv_event_t *e) {
            int idx = (int)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx >= 0 && idx < kHomeSlots && !s_homeRecentIds[idx].empty()) {
                ui_play_card_now(s_homeRecentIds[idx]);
            }
        }, LV_EVENT_LONG_PRESSED, nullptr);

        s_homeRecentWrap[i]     = wrap;
        s_homeRecentFrame[i]    = frame;
        s_homeRecentImg[i]      = img;
        s_homeRecentFavBadge[i] = fav;
        s_homeRecentLbl[i]      = lbl;
    }

    s_homeSeriesHdr = lv_label_create(s_homeView);
    lv_label_set_text(s_homeSeriesHdr, "Favourite Series");
    lv_obj_set_pos(s_homeSeriesHdr, 20, 302);
    lv_obj_set_style_text_font(s_homeSeriesHdr, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_homeSeriesHdr, lv_color_hex(theme::kTextMuted), 0);

    s_homeSeeAllBtn = lv_button_create(s_homeView);
    lv_obj_set_size(s_homeSeeAllBtn, 108, 30);
    lv_obj_set_pos(s_homeSeeAllBtn, 800, 296);
    lv_obj_set_style_bg_color(s_homeSeeAllBtn, lv_color_hex(p.bgElevated), 0);
    lv_obj_set_style_radius(s_homeSeeAllBtn, 15, 0);
    lv_obj_set_style_shadow_width(s_homeSeeAllBtn, 0, 0);
    lv_obj_add_event_cb(s_homeSeeAllBtn, [](lv_event_t *) {
        ui_grid_show_tab(s_homeRow2IsCards ? kTabLibrary : kTabSeries);
    }, LV_EVENT_CLICKED, nullptr);
    s_homeSeeAllLbl = lv_label_create(s_homeSeeAllBtn);
    lv_label_set_text(s_homeSeeAllLbl, "See All  " LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(s_homeSeeAllLbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_homeSeeAllLbl, lv_color_hex(p.textPrimary), 0);
    lv_obj_center(s_homeSeeAllLbl);

    for (int i = 0; i < kHomeSlots; i++) {
        lv_obj_t *card = lv_obj_create(s_homeView);
        lv_obj_set_size(card, 204, 178);
        lv_obj_set_pos(card, 20 + i * 224, 332);
        lv_obj_set_style_bg_color(card, lv_color_hex(theme::kBgCard), 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_border_color(card, lv_color_hex(theme::kBorderMuted), 0);
        lv_obj_set_style_border_color(card, lv_color_hex(theme::kAccentPurple), LV_STATE_PRESSED);
        lv_obj_set_style_radius(card, 16, 0);
        lv_obj_set_style_pad_all(card, 0, 0);
        lv_obj_set_scrollable(card, false);
        lv_obj_set_clickable(card, true);
        lv_obj_set_hidden(card, true);
        lv_obj_set_user_data(card, (void *)(intptr_t)i);

        lv_obj_t *backImg = lv_image_create(card);
        lv_obj_set_size(backImg, 92, 92);
        lv_obj_set_pos(backImg, 66, 12);
        lv_obj_set_style_radius(backImg, 10, 0);
        lv_obj_set_style_clip_corner(backImg, true, 0);
        lv_obj_set_style_opa(backImg, LV_OPA_80, 0);
        lv_obj_set_clickable(backImg, false);

        lv_obj_t *frontImg = lv_image_create(card);
        lv_obj_set_size(frontImg, 104, 104);
        lv_obj_set_pos(frontImg, 44, 16);
        lv_obj_set_style_bg_color(frontImg, lv_color_hex(theme::kBgElevated), 0);
        lv_obj_set_style_bg_opa(frontImg, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(frontImg, 12, 0);
        lv_obj_set_style_clip_corner(frontImg, true, 0);
        lv_obj_set_clickable(frontImg, false);

        lv_obj_t *title = lv_label_create(card);
        lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
        lv_obj_set_width(title, 184);
        lv_obj_set_height(title, lv_font_get_line_height(&lv_font_montserrat_14));
        lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(title, lv_color_white(), 0);
        lv_obj_align(title, LV_ALIGN_BOTTOM_MID, 0, -24);
        lv_obj_set_clickable(title, false);

        lv_obj_t *sub = lv_label_create(card);
        lv_label_set_long_mode(sub, LV_LABEL_LONG_DOT);
        lv_obj_set_width(sub, 184);
        lv_obj_set_height(sub, lv_font_get_line_height(&lv_font_montserrat_12));
        lv_obj_set_style_text_align(sub, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(sub, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(sub, lv_color_hex(theme::kTextMuted), 0);
        lv_obj_align(sub, LV_ALIGN_BOTTOM_MID, 0, -6);
        lv_obj_set_clickable(sub, false);

        lv_obj_add_event_cb(card, [](lv_event_t *e) {
            int idx = (int)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx < 0 || idx >= kHomeSlots || s_homeSeriesNames[idx].empty()) return;
            if (s_homeRow2IsCards) {
                std::string cid = s_homeSeriesNames[idx];
                ui_detail_open(cid, app_state_title_for_id(cid));
            } else {
                select_series_and_open(idx);
            }
        }, LV_EVENT_CLICKED, nullptr);

        s_homeSeriesWrap[i]     = card;
        s_homeSeriesBackImg[i]  = backImg;
        s_homeSeriesFrontImg[i] = frontImg;
        s_homeSeriesTitle[i]    = title;
        s_homeSeriesSub[i]      = sub;
    }
}

void home_set_visible(bool visible) {
    if (s_homeView) lv_obj_set_hidden(s_homeView, !visible);
}

void home_update_active_borders() {
    const auto &p = theme::current();
    for (int i = 0; i < kHomeSlots; i++) {
        if (!s_homeRecentFrame[i]) continue;
        bool playing = !g_app.nowPlayingId.empty() && s_homeRecentIds[i] == g_app.nowPlayingId;
        lv_obj_set_style_border_color(
            s_homeRecentFrame[i], lv_color_hex(playing ? p.accentPlay : p.bgCanvas), 0);
        lv_obj_set_style_border_opa(s_homeRecentFrame[i], playing ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }
}

void home_refresh() {
    if (!s_homeView) return;

    std::vector<const CardMeta *> favPicks;
    for (const std::string &id : g_app.favoriteCardIds) {
        const CardMeta *c = app_state_find_card(id);
        if (c) favPicks.push_back(c);
        if ((int)favPicks.size() >= kHomeSlots) break;
    }

    const bool hasFavorites = !favPicks.empty();
    const bool showingFavorites = hasFavorites && s_homePreferFavorites;

    if (s_homeShelfToggleBtn && s_homeShelfToggleLbl) {
        lv_obj_set_hidden(s_homeShelfToggleBtn, !hasFavorites);
        lv_label_set_text(s_homeShelfToggleLbl,
                          showingFavorites ? "Show Recent" : "Show Favourites");
    }

    std::vector<const CardMeta *> picks;
    bool hadRecent = false;
    if (showingFavorites) {
        picks = favPicks;
    } else {
        for (const std::string &id : g_app.recentCardIds) {
            const CardMeta *c = app_state_find_card(id);
            if (c) picks.push_back(c);
            if ((int)picks.size() >= kHomeSlots) break;
        }
        hadRecent = !picks.empty();
        for (const CardMeta &c : g_app.libraryCards) {
            if ((int)picks.size() >= kHomeSlots) break;
            bool already = false;
            for (const CardMeta *p : picks) {
                if (p->id == c.id) { already = true; break; }
            }
            if (!already && !c.lastPlayedAt.empty()) {
                picks.push_back(&c);
                hadRecent = true;
            }
        }
    }
    for (const CardMeta &c : g_app.libraryCards) {
        if ((int)picks.size() >= kHomeSlots) break;
        bool already = false;
        for (const CardMeta *p : picks) {
            if (p->id == c.id) { already = true; break; }
        }
        if (!already) picks.push_back(&c);
    }

    if (s_homeRecentHdr) {
        if (showingFavorites) {
            lv_label_set_text(s_homeRecentHdr, "Favourites");
        } else {
            lv_label_set_text(s_homeRecentHdr, hadRecent ? "Jump Back In" : "Quick Picks");
        }
    }

    for (int i = 0; i < kHomeSlots; i++) {
        if (!s_homeRecentWrap[i]) continue;
        if (i < (int)picks.size()) {
            const CardMeta *c = picks[i];
            s_homeRecentIds[i] = c->id;
            lv_label_set_text(s_homeRecentLbl[i], c->title.c_str());
            bind_cover_scaled(s_homeRecentImg[i], c->id, THUMB_SIZE);
            if (s_homeRecentFavBadge[i]) {
                lv_obj_set_hidden(s_homeRecentFavBadge[i], !app_state_is_favorite(c->id));
            }
            lv_obj_set_hidden(s_homeRecentWrap[i], false);
        } else {
            s_homeRecentIds[i].clear();
            if (s_homeRecentImg[i]) lv_image_set_src(s_homeRecentImg[i], nullptr);
            if (s_homeRecentFavBadge[i]) lv_obj_set_hidden(s_homeRecentFavBadge[i], true);
            lv_obj_set_hidden(s_homeRecentWrap[i], true);
        }
    }

    auto seriesList = app_state_build_series(true);
    s_homeRow2IsCards = seriesList.empty();

    if (!seriesList.empty()) {
        if (s_homeSeriesHdr) lv_label_set_text(s_homeSeriesHdr, "Favourite Series");
        if (s_homeSeeAllBtn) lv_obj_set_hidden(s_homeSeeAllBtn, false);
        for (int i = 0; i < kHomeSlots; i++) {
            if (!s_homeSeriesWrap[i]) continue;
            if (i < (int)seriesList.size()) {
                const SeriesDetail &sd = seriesList[i];
                s_homeSeriesNames[i] = sd.name;
                lv_label_set_text(s_homeSeriesTitle[i], sd.name.c_str());
                lv_label_set_text_fmt(s_homeSeriesSub[i], "%d %s",
                                      sd.count, sd.count == 1 ? "book" : "books");
                if (!sd.cards.empty()) {
                    s_homeSeriesFrontIds[i] = sd.cards[0].id;
                    bind_cover_scaled(s_homeSeriesFrontImg[i], sd.cards[0].id, 104);
                } else {
                    s_homeSeriesFrontIds[i].clear();
                }
                if (sd.cards.size() > 1) {
                    s_homeSeriesBackIds[i] = sd.cards[1].id;
                    bind_cover_scaled(s_homeSeriesBackImg[i], sd.cards[1].id, 92);
                    lv_obj_set_hidden(s_homeSeriesBackImg[i], false);
                } else {
                    s_homeSeriesBackIds[i].clear();
                    if (s_homeSeriesBackImg[i]) lv_image_set_src(s_homeSeriesBackImg[i], nullptr);
                    lv_obj_set_hidden(s_homeSeriesBackImg[i], true);
                }
                lv_obj_set_hidden(s_homeSeriesWrap[i], false);
            } else {
                s_homeSeriesNames[i].clear();
                s_homeSeriesFrontIds[i].clear();
                s_homeSeriesBackIds[i].clear();
                if (s_homeSeriesFrontImg[i]) lv_image_set_src(s_homeSeriesFrontImg[i], nullptr);
                if (s_homeSeriesBackImg[i])  lv_image_set_src(s_homeSeriesBackImg[i], nullptr);
                lv_obj_set_hidden(s_homeSeriesWrap[i], true);
            }
        }
    } else {
        if (s_homeSeriesHdr) lv_label_set_text(s_homeSeriesHdr, "More in Library");
        if (s_homeSeeAllBtn) lv_obj_set_hidden(s_homeSeeAllBtn, g_app.libraryCards.empty());
        int offset = std::min((int)g_app.libraryCards.size(), kHomeSlots);
        for (int i = 0; i < kHomeSlots; i++) {
            if (!s_homeSeriesWrap[i]) continue;
            int idx = offset + i;
            if (idx < (int)g_app.libraryCards.size()) {
                const CardMeta &c = g_app.libraryCards[idx];
                s_homeSeriesNames[i] = c.id;
                s_homeSeriesFrontIds[i] = c.id;
                s_homeSeriesBackIds[i].clear();
                lv_label_set_text(s_homeSeriesTitle[i], c.title.c_str());
                lv_label_set_text(s_homeSeriesSub[i], c.author.empty() ? "Yoto Card" : c.author.c_str());
                bind_cover_scaled(s_homeSeriesFrontImg[i], c.id, 104);
                if (s_homeSeriesBackImg[i]) lv_image_set_src(s_homeSeriesBackImg[i], nullptr);
                lv_obj_set_hidden(s_homeSeriesBackImg[i], true);
                lv_obj_set_hidden(s_homeSeriesWrap[i], false);
            } else {
                s_homeSeriesNames[i].clear();
                s_homeSeriesFrontIds[i].clear();
                s_homeSeriesBackIds[i].clear();
                if (s_homeSeriesFrontImg[i]) lv_image_set_src(s_homeSeriesFrontImg[i], nullptr);
                if (s_homeSeriesBackImg[i])  lv_image_set_src(s_homeSeriesBackImg[i], nullptr);
                lv_obj_set_hidden(s_homeSeriesWrap[i], true);
            }
        }
    }

    home_update_active_borders();
    if (active_tab() == kTabHome) {
        requestHomeCovers();
    }
}

void home_apply_theme() {
    const auto &p = theme::current();
    if (s_homeTitle)     lv_obj_set_style_text_color(s_homeTitle, lv_color_hex(p.textPrimary), 0);
    if (s_homeRecentHdr) lv_obj_set_style_text_color(s_homeRecentHdr, lv_color_hex(p.textMuted), 0);
    if (s_homeShelfToggleBtn) lv_obj_set_style_bg_color(s_homeShelfToggleBtn, lv_color_hex(p.bgElevated), 0);
    if (s_homeShelfToggleLbl) lv_obj_set_style_text_color(s_homeShelfToggleLbl, lv_color_hex(p.textPrimary), 0);
    if (s_homeSeriesHdr) lv_obj_set_style_text_color(s_homeSeriesHdr, lv_color_hex(p.textMuted), 0);
    if (s_homeSeeAllBtn) lv_obj_set_style_bg_color(s_homeSeeAllBtn, lv_color_hex(p.bgElevated), 0);
    if (s_homeSeeAllLbl) lv_obj_set_style_text_color(s_homeSeeAllLbl, lv_color_hex(p.textPrimary), 0);
    for (int i = 0; i < kHomeSlots; i++) {
        if (s_homeRecentImg[i]) lv_obj_set_style_bg_color(s_homeRecentImg[i], lv_color_hex(p.bgElevated), 0);
        if (s_homeRecentLbl[i]) lv_obj_set_style_text_color(s_homeRecentLbl[i], lv_color_hex(p.textPrimary), 0);
        if (s_homeSeriesWrap[i]) {
            lv_obj_set_style_bg_color(s_homeSeriesWrap[i], lv_color_hex(p.bgCard), 0);
            lv_obj_set_style_border_color(s_homeSeriesWrap[i], lv_color_hex(p.borderMuted), 0);
            lv_obj_set_style_border_color(s_homeSeriesWrap[i], lv_color_hex(p.accentSecondary), LV_STATE_PRESSED);
        }
        if (s_homeSeriesFrontImg[i]) lv_obj_set_style_bg_color(s_homeSeriesFrontImg[i], lv_color_hex(p.bgElevated), 0);
        if (s_homeSeriesTitle[i])    lv_obj_set_style_text_color(s_homeSeriesTitle[i], lv_color_hex(p.textPrimary), 0);
        if (s_homeSeriesSub[i])      lv_obj_set_style_text_color(s_homeSeriesSub[i], lv_color_hex(p.textMuted), 0);
    }
    home_update_active_borders();
}

void home_on_covers_ready() {
    for (int i = 0; i < kHomeSlots; i++) {
        rebind_cover_if_missing(s_homeRecentImg[i], s_homeRecentIds[i], THUMB_SIZE);
        rebind_cover_if_missing(s_homeSeriesFrontImg[i], s_homeSeriesFrontIds[i], 104);
        rebind_cover_if_missing(s_homeSeriesBackImg[i], s_homeSeriesBackIds[i], 92);
    }
}

void home_touch_lru_covers() {
    for (int i = 0; i < kHomeSlots; i++) {
        if (!s_homeRecentIds[i].empty())      cover_cache_get_dsc(s_homeRecentIds[i]);
        if (!s_homeSeriesFrontIds[i].empty()) cover_cache_get_dsc(s_homeSeriesFrontIds[i]);
        if (!s_homeSeriesBackIds[i].empty())  cover_cache_get_dsc(s_homeSeriesBackIds[i]);
    }
}

void home_detach_cover_dsc(const lv_image_dsc_t *dsc) {
    auto detachIfMatch = [&](lv_obj_t *img) {
        if (img && lv_image_get_src(img) == dsc) {
            lv_image_set_src(img, nullptr);
        }
    };
    for (int i = 0; i < kHomeSlots; i++) {
        detachIfMatch(s_homeRecentImg[i]);
        detachIfMatch(s_homeSeriesBackImg[i]);
        detachIfMatch(s_homeSeriesFrontImg[i]);
    }
}

}  // namespace ui_shell
