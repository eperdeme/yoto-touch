// ui_detail.cpp — Full-screen 1024x600 per-card detail "book page" with
// 320x320 glowing cover, scrollable description, metadata chips, and big PLAY CTA.
#include "ui_internal.h"
#include "ui_theme.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "esp_heap_caps.h"
#include "lvgl.h"

#include "app/app_state.h"
#include "app/config.h"
#include "board/board.h"
#include "net/net_task.h"

static lv_obj_t *s_detail = nullptr;
static std::string s_cardId;
static std::string s_seriesName;
static lv_timer_t *s_fetchTimer = nullptr;

static lv_obj_t *s_coverImg = nullptr;
static uint8_t  *s_coverPixels = nullptr;
static lv_image_dsc_t s_coverDsc = {};

static lv_obj_t *s_authorLbl = nullptr;
static lv_obj_t *s_chipsRow = nullptr;
static lv_obj_t *s_tabsRow = nullptr;
static lv_obj_t *s_tabAboutBtn = nullptr;
static lv_obj_t *s_tabChaptersBtn = nullptr;
static lv_obj_t *s_tabChaptersLbl = nullptr;
static lv_obj_t *s_descBox = nullptr;
static lv_obj_t *s_descLbl = nullptr;
static lv_obj_t *s_chaptersBox = nullptr;
static lv_obj_t *s_seriesBtn = nullptr;
static lv_obj_t *s_playerTargetLbl = nullptr;
static lv_obj_t *s_prevSeriesBtn = nullptr;
static lv_obj_t *s_nextSeriesBtn = nullptr;

static std::string s_prevSeriesId;
static std::string s_nextSeriesId;
static std::vector<YotoChapter> s_chapters;
static bool s_showChaptersTab = false;

static void clearDetailCover() {
    if (s_coverImg) lv_image_set_src(s_coverImg, nullptr);
    if (s_coverPixels) {
        lv_image_cache_drop(&s_coverDsc);
        heap_caps_free(s_coverPixels);
        s_coverPixels = nullptr;
    }
    memset(&s_coverDsc, 0, sizeof(s_coverDsc));
}

static void dismissDetail() {
    if (s_fetchTimer) {
        lv_timer_delete(s_fetchTimer);
        s_fetchTimer = nullptr;
    }
    clearDetailCover();
    if (s_detail) {
        lv_obj_delete_async(s_detail);
        s_detail = nullptr;
    }
    s_coverImg = nullptr;
    s_authorLbl = nullptr;
    s_chipsRow = nullptr;
    s_tabsRow = nullptr;
    s_tabAboutBtn = nullptr;
    s_tabChaptersBtn = nullptr;
    s_tabChaptersLbl = nullptr;
    s_descBox = nullptr;
    s_descLbl = nullptr;
    s_chaptersBox = nullptr;
    s_seriesBtn = nullptr;
    s_playerTargetLbl = nullptr;
    s_prevSeriesBtn = nullptr;
    s_nextSeriesBtn = nullptr;
    s_cardId.clear();
    s_seriesName.clear();
    s_prevSeriesId.clear();
    s_nextSeriesId.clear();
    s_chapters.clear();
    s_showChaptersTab = false;
}

static void updateContentTabs() {
    if (s_tabAboutBtn && s_tabChaptersBtn) {
        lv_obj_set_style_bg_color(
            s_tabAboutBtn,
            lv_color_hex(!s_showChaptersTab ? theme::kAccentBlue : theme::kBgElevated), 0);
        lv_obj_set_style_bg_color(
            s_tabChaptersBtn,
            lv_color_hex(s_showChaptersTab ? theme::kAccentBlue : theme::kBgElevated), 0);
    }
    if (s_descBox)     lv_obj_set_hidden(s_descBox, s_showChaptersTab);
    if (s_chaptersBox) lv_obj_set_hidden(s_chaptersBox, !s_showChaptersTab);
}

static void populateChaptersList() {
    if (!s_chaptersBox) return;
    lv_obj_clean(s_chaptersBox);
    for (size_t i = 0; i < s_chapters.size(); i++) {
        const YotoChapter &ch = s_chapters[i];
        lv_obj_t *row = lv_button_create(s_chaptersBox);
        lv_obj_set_size(row, LV_PCT(100), 46);
        lv_obj_set_style_bg_color(row, lv_color_hex(theme::kBgElevated), 0);
        lv_obj_set_style_radius(row, 10, 0);
        lv_obj_set_style_shadow_width(row, 0, 0);
        lv_obj_set_style_pad_hor(row, 14, 0);
        lv_obj_set_user_data(row, (void *)(intptr_t)i);
        lv_obj_add_event_cb(row, [](lv_event_t *e) {
            size_t idx = (size_t)(intptr_t)lv_obj_get_user_data((lv_obj_t *)lv_event_get_target(e));
            if (idx < s_chapters.size() && !s_cardId.empty()) {
                std::string cid = s_cardId;
                std::string ckey = s_chapters[idx].key;
                dismissDetail();
                ui_play_card_now(cid, ckey);
            }
        }, LV_EVENT_CLICKED, nullptr);

        char dur[24] = "";
        theme::format_duration(ch.duration, dur, sizeof(dur));

        lv_obj_t *tl = lv_label_create(row);
        lv_label_set_text_fmt(tl, LV_SYMBOL_PLAY "  %u. %s", (unsigned)(i + 1), ch.title.c_str());
        lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT);
        lv_obj_set_width(tl, dur[0] ? 400 : 480);
        lv_obj_set_style_text_font(tl, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(tl, lv_color_hex(theme::kTextPrimary), 0);
        lv_obj_align(tl, LV_ALIGN_LEFT_MID, 0, 0);

        if (dur[0]) {
            lv_obj_t *dl = lv_label_create(row);
            lv_label_set_text(dl, dur);
            lv_obj_set_style_text_font(dl, &lv_font_montserrat_14, 0);
            lv_obj_set_style_text_color(dl, lv_color_hex(theme::kTextMuted), 0);
            lv_obj_align(dl, LV_ALIGN_RIGHT_MID, 0, 0);
        }
    }
}

static void refreshSeriesNavButtons(const std::string &seriesName) {
    s_prevSeriesId.clear();
    s_nextSeriesId.clear();
    if (!s_prevSeriesBtn || !s_nextSeriesBtn) return;

    auto cards = app_state_cards_in_series(seriesName);
    if (cards.size() < 2) {
        lv_obj_set_hidden(s_prevSeriesBtn, true);
        lv_obj_set_hidden(s_nextSeriesBtn, true);
        return;
    }

    int pos = -1;
    for (int i = 0; i < (int)cards.size(); i++) {
        if (cards[i]->id == s_cardId) { pos = i; break; }
    }
    if (pos < 0) {
        lv_obj_set_hidden(s_prevSeriesBtn, true);
        lv_obj_set_hidden(s_nextSeriesBtn, true);
        return;
    }

    if (pos > 0) {
        const CardMeta *prev = cards[pos - 1];
        s_prevSeriesId = prev->id;
        lv_obj_t *l = lv_obj_get_child(s_prevSeriesBtn, 0);
        if (l) {
            if (prev->sequenceNumber > 0) lv_label_set_text_fmt(l, LV_SYMBOL_LEFT "  Book #%d", prev->sequenceNumber);
            else                          lv_label_set_text(l, LV_SYMBOL_LEFT "  Prev Book");
        }
        lv_obj_set_hidden(s_prevSeriesBtn, false);
    } else {
        lv_obj_set_hidden(s_prevSeriesBtn, true);
    }

    if (pos + 1 < (int)cards.size()) {
        const CardMeta *nxt = cards[pos + 1];
        s_nextSeriesId = nxt->id;
        lv_obj_t *l = lv_obj_get_child(s_nextSeriesBtn, 0);
        if (l) {
            if (nxt->sequenceNumber > 0) lv_label_set_text_fmt(l, "Book #%d  " LV_SYMBOL_RIGHT, nxt->sequenceNumber);
            else                         lv_label_set_text(l, "Next Book  " LV_SYMBOL_RIGHT);
        }
        lv_obj_set_hidden(s_nextSeriesBtn, false);
    } else {
        lv_obj_set_hidden(s_nextSeriesBtn, true);
    }
}

static void addChip(lv_obj_t *row, const char *icon, const char *text, uint32_t bg) {
    lv_obj_t *chip = lv_obj_create(row);
    lv_obj_set_size(chip, LV_SIZE_CONTENT, 38);
    lv_obj_set_style_bg_color(chip, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(chip, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(chip, 19, 0);
    lv_obj_set_style_border_width(chip, 0, 0);
    lv_obj_set_style_pad_hor(chip, 14, 0);
    lv_obj_set_style_pad_ver(chip, 4, 0);
    lv_obj_set_scrollable(chip, false);

    lv_obj_t *l = lv_label_create(chip);
    std::string txt = std::string(icon) + "  " + text;
    lv_label_set_text(l, txt.c_str());
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
    lv_obj_center(l);
}

static void populateChips(const std::string &series, int seqNum, int duration,
                          int chapters, const std::string &genre,
                          const CardMeta *known) {
    if (!s_chipsRow) return;
    lv_obj_clean(s_chipsRow);

    if (!series.empty()) {
        char buf[96];
        if (seqNum > 0) snprintf(buf, sizeof(buf), "%s #%d", series.c_str(), seqNum);
        else            snprintf(buf, sizeof(buf), "%s", series.c_str());
        addChip(s_chipsRow, LV_SYMBOL_LIST, buf, theme::kAccentPurple);
    }
    if (duration > 0) {
        char buf[32];
        theme::format_duration(duration, buf, sizeof(buf));
        addChip(s_chipsRow, LV_SYMBOL_AUDIO, buf, theme::kAccentBlue);
    }
    if (chapters > 0) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%d ch", chapters);
        addChip(s_chipsRow, LV_SYMBOL_DIRECTORY, buf, 0x2F3B4E);
    }
    if (!genre.empty()) {
        addChip(s_chipsRow, LV_SYMBOL_LIST, genre.c_str(), 0x2F3B4E);
    } else if (known) {
        if (app_state_is_podcast(*known)) {
            addChip(s_chipsRow, LV_SYMBOL_AUDIO, "Podcast", theme::kAccentAmber);
        } else if (app_state_is_creative(*known)) {
            addChip(s_chipsRow, LV_SYMBOL_EDIT, "Creative", theme::kAccentGreen);
        }
    }
}

bool ui_detail_is_open_for(const std::string &cardId) {
    return s_detail != nullptr && s_cardId == cardId;
}

void ui_detail_on_cover(const std::string &cardId, uint8_t *rgb565, bool ok) {
    if (!ok || !rgb565 || !ui_detail_is_open_for(cardId)) {
        if (rgb565) heap_caps_free(rgb565);
        return;
    }

    clearDetailCover();
    s_coverPixels = rgb565;
    memset(&s_coverDsc, 0, sizeof(s_coverDsc));
    s_coverDsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_coverDsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_coverDsc.header.w = DETAIL_COVER_SIZE;
    s_coverDsc.header.h = DETAIL_COVER_SIZE;
    s_coverDsc.header.stride = DETAIL_COVER_SIZE * 2;
    s_coverDsc.data_size = DETAIL_COVER_BYTES;
    s_coverDsc.data = s_coverPixels;

    if (s_coverImg) {
        lv_image_cache_drop(&s_coverDsc);
        lv_image_set_src(s_coverImg, &s_coverDsc);
        lv_image_set_scale(s_coverImg, 256);
        lv_obj_center(s_coverImg);
        lv_obj_invalidate(s_coverImg);
    }
}

void ui_detail_on_metadata(const std::string &cardId, const YotoCardDetail &detail) {
    if (!ui_detail_is_open_for(cardId)) return;

    const CardMeta *known = app_state_find_card(cardId);
    std::string author = !detail.author.empty() ? detail.author : (known ? known->author : "");
    if (s_authorLbl) {
        if (!author.empty()) {
            std::string line = std::string(LV_SYMBOL_EDIT "  by ") + author;
            if (!detail.narrator.empty() && detail.narrator != author) {
                line += "  |  Read by " + detail.narrator;
            }
            lv_label_set_text(s_authorLbl, line.c_str());
        } else {
            lv_label_set_text(s_authorLbl, LV_SYMBOL_AUDIO "  Yoto Audio Card");
        }
    }

    std::string series = !detail.series.empty() ? detail.series : (known ? known->series : "");
    int seqNum = (detail.sequenceNumber > 0) ? detail.sequenceNumber : (known ? known->sequenceNumber : -1);
    int dur    = (detail.duration > 0) ? detail.duration : (known ? known->duration : 0);
    populateChips(series, seqNum, dur, detail.chapterCount, detail.genre, known);

    if (!series.empty()) {
        s_seriesName = series;
        if (s_seriesBtn) {
            lv_obj_set_hidden(s_seriesBtn, app_state_series_count(series) < 2);
        }
        refreshSeriesNavButtons(series);
    }

    s_chapters = detail.chapters;
    if (s_tabsRow && s_tabChaptersLbl) {
        if (s_chapters.size() > 1) {
            lv_label_set_text_fmt(s_tabChaptersLbl, "Chapters (%u)", (unsigned)s_chapters.size());
            populateChaptersList();
            lv_obj_set_hidden(s_tabsRow, false);
        } else {
            lv_obj_set_hidden(s_tabsRow, true);
            s_showChaptersTab = false;
        }
        updateContentTabs();
    }

    if (s_descLbl) {
        lv_label_set_text(s_descLbl, !detail.description.empty()
                                         ? detail.description.c_str()
                                         : "Tap PLAY to start listening.");
    }
}

static void fetchTimerCb(lv_timer_t *t) {
    s_fetchTimer = nullptr;
    lv_timer_delete(t);
    if (!s_detail || s_cardId.empty()) return;
    net_fetch_detail(s_cardId);
    net_fetch_detail_cover(s_cardId);
}

void ui_detail_open(const std::string &cardId, const std::string &title) {
    if (s_detail) return;
    s_cardId = cardId;
    s_seriesName.clear();

    const CardMeta *known = app_state_find_card(cardId);
    uint16_t hue = theme::hue_for_id(cardId.c_str());
    lv_color_t accent = lv_color_hsv_to_rgb(hue, 70, 95);
    lv_color_t bgTop  = lv_color_hsv_to_rgb(hue, 38, 16);

    s_detail = lv_obj_create(lv_screen_active());
    lv_obj_set_size(s_detail, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_align(s_detail, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(s_detail, bgTop, 0);
    lv_obj_set_style_bg_opa(s_detail, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_detail, 0, 0);
    lv_obj_set_style_radius(s_detail, 0, 0);
    lv_obj_set_style_pad_all(s_detail, 0, 0);
    lv_obj_set_scrollable(s_detail, false);
    lv_obj_set_gesture_bubble(s_detail, false);
    lv_obj_add_event_cb(s_detail, [](lv_event_t *) {
        lv_indev_t *indev = lv_indev_active();
        if (indev && lv_indev_get_gesture_dir(indev) == LV_DIR_RIGHT) {
            dismissDetail();
        }
    }, LV_EVENT_GESTURE, nullptr);

    // Back button
    lv_obj_t *backBtn = lv_button_create(s_detail);
    lv_obj_set_size(backBtn, 136, 54);
    lv_obj_align(backBtn, LV_ALIGN_TOP_LEFT, 24, 20);
    lv_obj_set_style_bg_color(backBtn, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_radius(backBtn, 27, 0);
    lv_obj_set_style_border_width(backBtn, 1, 0);
    lv_obj_set_style_border_color(backBtn, lv_color_hex(theme::kBorderMuted), 0);
    lv_obj_set_style_border_color(backBtn, lv_color_hex(theme::kAccentBlue), LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(backBtn, 0, 0);
    lv_obj_add_event_cb(backBtn, [](lv_event_t *) { dismissDetail(); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *backLbl = lv_label_create(backBtn);
    lv_label_set_text(backLbl, LV_SYMBOL_LEFT "  Back");
    lv_obj_set_style_text_font(backLbl, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(backLbl, lv_color_white(), 0);
    lv_obj_center(backLbl);

    // Left: 320x320 framed cover + target player pill + series Prev/Next
    lv_obj_t *coverWrap = lv_obj_create(s_detail);
    lv_obj_set_size(coverWrap, DETAIL_COVER_SIZE + 24, DETAIL_COVER_SIZE + 24);
    lv_obj_align(coverWrap, LV_ALIGN_TOP_LEFT, 46, 86);
    lv_obj_set_style_bg_color(coverWrap, lv_color_hex(theme::kBgCard), 0);
    lv_obj_set_style_bg_opa(coverWrap, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(coverWrap, 3, 0);
    lv_obj_set_style_border_color(coverWrap, accent, 0);
    lv_obj_set_style_radius(coverWrap, 18, 0);
    lv_obj_set_style_pad_all(coverWrap, 0, 0);
    lv_obj_set_scrollable(coverWrap, false);
    lv_obj_set_gesture_bubble(coverWrap, true);

    s_coverImg = lv_image_create(coverWrap);
    lv_obj_set_size(s_coverImg, DETAIL_COVER_SIZE, DETAIL_COVER_SIZE);
    lv_obj_set_style_radius(s_coverImg, 12, 0);
    lv_obj_set_style_clip_corner(s_coverImg, true, 0);
    const lv_image_dsc_t *thumbDsc = cover_cache_get_dsc(cardId);
    if (thumbDsc) {
        lv_image_set_src(s_coverImg, thumbDsc);
        lv_image_set_scale(s_coverImg, 256 * DETAIL_COVER_SIZE / THUMB_SIZE);
    }
    lv_obj_center(s_coverImg);

    lv_obj_t *playerBtn = lv_button_create(s_detail);
    lv_obj_set_size(playerBtn, DETAIL_COVER_SIZE + 24, 40);
    lv_obj_align(playerBtn, LV_ALIGN_TOP_LEFT, 46, 442);
    lv_obj_set_style_bg_color(playerBtn, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_radius(playerBtn, 20, 0);
    lv_obj_set_style_border_width(playerBtn, 1, 0);
    lv_obj_set_style_border_color(playerBtn, lv_color_hex(theme::kBorderMuted), 0);
    lv_obj_set_style_shadow_width(playerBtn, 0, 0);
    lv_obj_add_event_cb(playerBtn, [](lv_event_t *) { ui_modals_open_player(); }, LV_EVENT_CLICKED, nullptr);
    s_playerTargetLbl = lv_label_create(playerBtn);
    std::string dev = yotoGetDeviceName();
    lv_label_set_text_fmt(s_playerTargetLbl, LV_SYMBOL_AUDIO "  Play on: %s",
                          dev.empty() ? "Select player" : dev.c_str());
    lv_label_set_long_mode(s_playerTargetLbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_playerTargetLbl, DETAIL_COVER_SIZE - 8);
    lv_obj_set_style_text_align(s_playerTargetLbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_playerTargetLbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_playerTargetLbl, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_center(s_playerTargetLbl);

    auto mkSeriesNavBtn = [&](int x, lv_event_cb_t cb) {
        lv_obj_t *b = lv_button_create(s_detail);
        lv_obj_set_size(b, 166, 48);
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, x, 496);
        lv_obj_set_style_bg_color(b, lv_color_hex(theme::kBgElevated), 0);
        lv_obj_set_style_radius(b, 14, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_hidden(b, true);
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(theme::kTextPrimary), 0);
        lv_obj_center(l);
        return b;
    };
    s_prevSeriesBtn = mkSeriesNavBtn(46, [](lv_event_t *) {
        std::string nextId = s_prevSeriesId;
        if (!nextId.empty()) {
            std::string t = app_state_title_for_id(nextId);
            dismissDetail();
            ui_detail_open(nextId, t);
        }
    });
    s_nextSeriesBtn = mkSeriesNavBtn(46 + 178, [](lv_event_t *) {
        std::string nextId = s_nextSeriesId;
        if (!nextId.empty()) {
            std::string t = app_state_title_for_id(nextId);
            dismissDetail();
            ui_detail_open(nextId, t);
        }
    });

    // Right column
    lv_obj_t *right = lv_obj_create(s_detail);
    lv_obj_set_size(right, 548, 496);
    lv_obj_align(right, LV_ALIGN_RIGHT_MID, -40, 14);
    lv_obj_set_style_bg_opa(right, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(right, 0, 0);
    lv_obj_set_style_pad_all(right, 0, 0);
    lv_obj_set_scrollable(right, false);
    lv_obj_set_gesture_bubble(right, true);

    lv_obj_t *titleLbl = lv_label_create(right);
    lv_label_set_text(titleLbl, !title.empty() ? title.c_str() : (known ? known->title.c_str() : ""));
    lv_label_set_long_mode(titleLbl, LV_LABEL_LONG_DOT);
    lv_obj_set_size(titleLbl, 548, 68);
    lv_obj_set_style_text_color(titleLbl, lv_color_white(), 0);
    lv_obj_set_style_text_font(titleLbl, &lv_font_montserrat_28, 0);
    lv_obj_align(titleLbl, LV_ALIGN_TOP_LEFT, 0, 0);

    s_authorLbl = lv_label_create(right);
    if (known && !known->author.empty()) {
        lv_label_set_text_fmt(s_authorLbl, LV_SYMBOL_EDIT "  by %s", known->author.c_str());
    } else {
        lv_label_set_text(s_authorLbl, LV_SYMBOL_EDIT "  ...");
    }
    lv_label_set_long_mode(s_authorLbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_authorLbl, 548);
    lv_obj_set_style_text_color(s_authorLbl, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_set_style_text_font(s_authorLbl, &lv_font_montserrat_18, 0);
    lv_obj_align(s_authorLbl, LV_ALIGN_TOP_LEFT, 0, 72);

    s_chipsRow = lv_obj_create(right);
    lv_obj_set_size(s_chipsRow, 548, 46);
    lv_obj_align(s_chipsRow, LV_ALIGN_TOP_LEFT, 0, 102);
    lv_obj_set_style_bg_opa(s_chipsRow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_chipsRow, 0, 0);
    lv_obj_set_style_pad_all(s_chipsRow, 0, 0);
    lv_obj_set_style_pad_column(s_chipsRow, 10, 0);
    lv_obj_set_style_pad_row(s_chipsRow, 6, 0);
    lv_obj_set_flex_flow(s_chipsRow, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(s_chipsRow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_scrollable(s_chipsRow, false);

    if (known) {
        populateChips(known->series, known->sequenceNumber, known->duration, 0, "", known);
    }

    // Segmented tab row (About | Chapters) when card has multiple chapters
    s_tabsRow = lv_obj_create(right);
    lv_obj_set_size(s_tabsRow, 548, 38);
    lv_obj_align(s_tabsRow, LV_ALIGN_TOP_LEFT, 0, 154);
    lv_obj_set_style_bg_opa(s_tabsRow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_tabsRow, 0, 0);
    lv_obj_set_style_pad_all(s_tabsRow, 0, 0);
    lv_obj_set_style_pad_column(s_tabsRow, 10, 0);
    lv_obj_set_flex_flow(s_tabsRow, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(s_tabsRow, false);
    lv_obj_set_hidden(s_tabsRow, true);

    auto mkDetailTab = [&](const char *lbl, int w, bool chaptersTab, lv_obj_t **outLbl) {
        lv_obj_t *b = lv_button_create(s_tabsRow);
        lv_obj_set_size(b, w, 36);
        lv_obj_set_style_radius(b, 18, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, lbl);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
        lv_obj_center(l);
        if (outLbl) *outLbl = l;
        lv_obj_add_event_cb(b, [](lv_event_t *e) {
            s_showChaptersTab = (lv_event_get_user_data(e) != nullptr);
            updateContentTabs();
        }, LV_EVENT_CLICKED, chaptersTab ? (void *)1 : nullptr);
        return b;
    };
    s_tabAboutBtn    = mkDetailTab("About", 116, false, nullptr);
    s_tabChaptersBtn = mkDetailTab("Chapters", 160, true, &s_tabChaptersLbl);

    // Scrollable description box
    s_descBox = lv_obj_create(right);
    lv_obj_set_size(s_descBox, 548, 204);
    lv_obj_align(s_descBox, LV_ALIGN_TOP_LEFT, 0, 200);
    lv_obj_set_style_bg_color(s_descBox, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_bg_opa(s_descBox, LV_OPA_50, 0);
    lv_obj_set_style_border_width(s_descBox, 0, 0);
    lv_obj_set_style_radius(s_descBox, 14, 0);
    lv_obj_set_style_pad_all(s_descBox, 14, 0);
    lv_obj_set_gesture_bubble(s_descBox, true);

    s_descLbl = lv_label_create(s_descBox);
    lv_label_set_text(s_descLbl, "Loading story details...");
    lv_label_set_long_mode(s_descLbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_descLbl, 512);
    lv_obj_set_style_text_color(s_descLbl, lv_color_hex(theme::kTextPrimary), 0);
    lv_obj_set_style_text_font(s_descLbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_line_space(s_descLbl, 5, 0);
    lv_obj_align(s_descLbl, LV_ALIGN_TOP_LEFT, 0, 0);

    // Scrollable chapter list box (shares area with s_descBox)
    s_chaptersBox = lv_obj_create(right);
    lv_obj_set_size(s_chaptersBox, 548, 204);
    lv_obj_align(s_chaptersBox, LV_ALIGN_TOP_LEFT, 0, 200);
    lv_obj_set_style_bg_color(s_chaptersBox, lv_color_hex(theme::kBgBar), 0);
    lv_obj_set_style_bg_opa(s_chaptersBox, LV_OPA_50, 0);
    lv_obj_set_style_border_width(s_chaptersBox, 0, 0);
    lv_obj_set_style_radius(s_chaptersBox, 14, 0);
    lv_obj_set_style_pad_all(s_chaptersBox, 10, 0);
    lv_obj_set_style_pad_row(s_chaptersBox, 6, 0);
    lv_obj_set_flex_flow(s_chaptersBox, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_gesture_bubble(s_chaptersBox, true);
    lv_obj_set_hidden(s_chaptersBox, true);

    // PLAY CTA button
    lv_obj_t *playBtn = lv_button_create(right);
    lv_obj_set_size(playBtn, 240, 72);
    lv_obj_align(playBtn, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(playBtn, lv_color_hex(theme::kAccentGreen), 0);
    lv_obj_set_style_radius(playBtn, 36, 0);
    lv_obj_set_style_shadow_width(playBtn, 0, 0);
    lv_obj_add_event_cb(playBtn, [](lv_event_t *) {
        if (s_cardId.empty()) return;
        std::string id = s_cardId;
        dismissDetail();
        ui_play_card_now(id);
    }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *playLbl = lv_label_create(playBtn);
    lv_label_set_text(playLbl, LV_SYMBOL_PLAY "  PLAY");
    lv_obj_set_style_text_font(playLbl, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(playLbl, lv_color_white(), 0);
    lv_obj_center(playLbl);

    // Series filter button
    s_seriesBtn = lv_button_create(right);
    lv_obj_set_size(s_seriesBtn, 210, 72);
    lv_obj_align(s_seriesBtn, LV_ALIGN_BOTTOM_RIGHT, -260, 0);
    lv_obj_set_style_bg_color(s_seriesBtn, lv_color_hex(theme::kAccentPurple), 0);
    lv_obj_set_style_radius(s_seriesBtn, 36, 0);
    lv_obj_set_style_shadow_width(s_seriesBtn, 0, 0);
    lv_obj_add_event_cb(s_seriesBtn, [](lv_event_t *) {
        if (!s_seriesName.empty()) {
            g_app.currentSeries = s_seriesName;
            g_app.currentAuthor.clear();
            g_app.currentSource.clear();
            dismissDetail();
            ui_grid_apply_view(0);
        } else {
            dismissDetail();
            ui_modals_open_browse(false);
        }
    }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *serLbl = lv_label_create(s_seriesBtn);
    lv_label_set_text(serLbl, LV_SYMBOL_LIST "  Series");
    lv_obj_set_style_text_font(serLbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(serLbl, lv_color_white(), 0);
    lv_obj_center(serLbl);

    if (known && !known->series.empty()) {
        s_seriesName = known->series;
        lv_obj_set_hidden(s_seriesBtn, app_state_series_count(known->series) < 2);
        refreshSeriesNavButtons(known->series);
    } else {
        lv_obj_set_hidden(s_seriesBtn, true);
    }

    s_fetchTimer = lv_timer_create(fetchTimerCb, 20, nullptr);
    lv_timer_set_repeat_count(s_fetchTimer, 1);
}
