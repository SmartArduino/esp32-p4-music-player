// Portrait 480 x 854 touch interface: a page to pick the source and what to
// play, a now-playing page, and a settings sheet for Wi-Fi.
#include "app.h"
#include "ams.h"
#include "font_cn.h"
#include "net.h"

#include "lvgl.h"

#include <stdio.h>
#include <string.h>

#define BG      lv_color_hex(0x0E1116)
#define PANEL   lv_color_hex(0x1A1F29)
#define LINE    lv_color_hex(0x2A3140)
#define TEXT    lv_color_hex(0xF2F4F8)
#define DIM     lv_color_hex(0x8C95A6)
#define ACCENT  lv_color_hex(0x35D6A0)

enum { LYRIC_ROWS = 3, FULL_ROWS = 7, MAX_APS = 24 };

static view_t *view;
static lv_obj_t *library_page, *playing_page;
static lv_obj_t *table, *count_label, *empty_box, *empty_label, *mini_bar, *mini_title, *mini_play;
static lv_obj_t *cover_box, *cover_image, *cover_note, *full_box, *full_rows[FULL_ROWS];
static lv_obj_t *title_label, *artist_label, *lyric_rows[LYRIC_ROWS], *detail_label;
static lv_obj_t *seek, *elapsed_label, *total_label, *play_label, *mode_label, *volume_slider, *volume_label;
static lv_image_dsc_t cover_dsc;
static uint32_t shown_session = UINT32_MAX, shown_revision = UINT32_MAX;
static int shown_track = -2, shown_line = -2, shown_state = -1, shown_mode = -1;
static lv_obj_t *page_title, *tabs[SRC_COUNT], *rescan_button, *empty_rescan, *route_label, *mode_button;
static lv_obj_t *sheet, *sheet_status, *sheet_list, *sheet_password, *sheet_note;
static net_ap_t aps[MAX_APS];
static int ap_count, ap_chosen;
static bool scanning;
static int shown_source = -1;
static bool seeking, lyrics_open;

static void set_flag(lv_obj_t *o, lv_obj_flag_t flag, bool on)
{
    if (on) lv_obj_add_flag(o, flag);
    else lv_obj_remove_flag(o, flag);
}

static void set_state(lv_obj_t *o, lv_state_t state, bool on)
{
    if (on) lv_obj_add_state(o, state);
    else lv_obj_remove_state(o, state);
}

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, int x, int y, int w,
                      lv_text_align_t align, lv_label_long_mode_t mode)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_align(l, align, 0);
    lv_label_set_long_mode(l, mode);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_width(l, w);
    lv_label_set_text(l, "");
    return l;
}

static lv_obj_t *button(lv_obj_t *parent, const char *label, const lv_font_t *font, int x, int y, int w, int h,
                        lv_event_cb_t cb, lv_obj_t **label_out)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, h / 2, 0);
    lv_obj_set_style_bg_color(b, PANEL, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, LINE, LV_STATE_PRESSED);
    lv_obj_set_ext_click_area(b, 8);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, TEXT, 0);
    lv_label_set_text(l, label);
    lv_obj_center(l);
    if (label_out) *label_out = l;
    return b;
}

static void format_time(char *buf, size_t len, uint32_t ms)
{
    snprintf(buf, len, "%u:%02u", (unsigned)(ms / 60000), (unsigned)(ms / 1000 % 60));
}

static void show_page(bool playing)
{
    set_flag(playing_page, LV_OBJ_FLAG_HIDDEN, !playing);
    set_flag(library_page, LV_OBJ_FLAG_HIDDEN, playing);
}

static void show_lyrics(bool open)
{
    lyrics_open = open;
    set_flag(full_box, LV_OBJ_FLAG_HIDDEN, !open);
    set_flag(cover_box, LV_OBJ_FLAG_HIDDEN, open);
    for (int i = 0; i < LYRIC_ROWS; i++) set_flag(lyric_rows[i], LV_OBJ_FLAG_HIDDEN, open);
    shown_line = -2;
}

// The list holds tracks or radio stations, depending on the source.
static int list_count(void)
{
    return view->source == SRC_LOCAL ? view->lib.count : view->source == SRC_RADIO ? view->station_count : 0;
}

static void on_table(lv_event_t *e)
{
    uint32_t row, col;
    (void)e;
    lv_table_get_selected_cell(table, &row, &col);
    if (row == LV_TABLE_CELL_NONE || (int)row >= list_count()) return;
    app_submit(CMD_PLAY, (int)row);
    show_page(true);
}

// Paints the row of the loaded track in the accent colour.
static void on_table_draw(lv_event_t *e)
{
    lv_draw_task_t *task = lv_event_get_draw_task(e);
    lv_draw_dsc_base_t *base = lv_draw_task_get_draw_dsc(task);
    if (base->part != LV_PART_ITEMS || (int)base->id1 != view->track || !list_count()) return;
    lv_draw_label_dsc_t *label = lv_draw_task_get_label_dsc(task);
    if (label) label->color = ACCENT;
}

static void on_rescan(lv_event_t *e) { (void)e; app_submit(CMD_RESCAN, 0); }
static void on_open_playing(lv_event_t *e) { (void)e; if (view->track >= 0) show_page(true); }
static void on_open_library(lv_event_t *e) { (void)e; show_page(false); }
static void on_toggle(lv_event_t *e) { (void)e; app_submit(CMD_TOGGLE, 0); }
static void on_next(lv_event_t *e) { (void)e; app_submit(CMD_NEXT, 0); }
static void on_prev(lv_event_t *e) { (void)e; app_submit(CMD_PREV, 0); }
static void on_mode(lv_event_t *e) { (void)e; app_submit(CMD_MODE, 0); }
static void on_cover(lv_event_t *e) { (void)e; show_lyrics(!lyrics_open); }
static void on_tab(lv_event_t *e) { app_submit(CMD_SOURCE, (int)(intptr_t)lv_event_get_user_data(e)); }

// ---- settings sheet: Wi-Fi

static void sheet_close(lv_event_t *e)
{
    (void)e;
    if (sheet) lv_obj_delete_async(sheet);
    sheet = sheet_list = sheet_password = sheet_status = sheet_note = NULL;
    scanning = false;
}

static void sheet_join(lv_event_t *e)
{
    (void)e;
    net_join(aps[ap_chosen].ssid, sheet_password ? lv_textarea_get_text(sheet_password) : "");
    sheet_close(NULL);
}

static void sheet_pick(lv_event_t *e)
{
    ap_chosen = (int)(intptr_t)lv_event_get_user_data(e);
    if (!aps[ap_chosen].secure) {
        sheet_password = NULL;
        sheet_join(NULL);
        return;
    }
    lv_obj_add_flag(sheet_list, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(sheet_note, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text_fmt(sheet_status, "输入“%s”的密码", aps[ap_chosen].ssid);
    sheet_password = lv_textarea_create(sheet);
    lv_textarea_set_one_line(sheet_password, true);
    lv_textarea_set_max_length(sheet_password, 63);
    lv_obj_set_pos(sheet_password, 16, 130);
    lv_obj_set_width(sheet_password, 448);
    lv_obj_set_style_text_font(sheet_password, &lv_font_montserrat_20, 0);
    lv_obj_t *join = button(sheet, "连接", &font_cn_20, 340, 196, 124, 52, sheet_join, NULL);
    lv_obj_set_style_bg_color(join, ACCENT, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(join, 0), BG, 0);
    lv_obj_t *keyboard = lv_keyboard_create(sheet);
    lv_obj_set_size(keyboard, SCREEN_WIDTH, 330);
    lv_keyboard_set_textarea(keyboard, sheet_password);
    lv_obj_add_event_cb(keyboard, sheet_join, LV_EVENT_READY, NULL);
}

// Called from the refresh timer while the sheet is open.
static void sheet_refresh(void)
{
    if (!sheet || sheet_password) return;
    if (!net_ready()) lv_label_set_text(sheet_status, "无线模块没有启动");
    else if (net_connected()) lv_label_set_text_fmt(sheet_status, "已连接 %s\n地址 %s", net_ssid(), net_ip());
    else if (net_ssid()[0]) lv_label_set_text_fmt(sheet_status, "正在连接 %s…", net_ssid());
    else lv_label_set_text(sheet_status, "还没有选择 Wi-Fi");
    if (net_connected()) lv_label_set_text_fmt(sheet_note, "登录 Spotify：用手机或电脑的浏览器打开\nhttp://%s/", net_ip());
    else lv_label_set_text(sheet_note, "");
    if (!scanning) return;
    int count = net_scan_result(aps, MAX_APS);
    if (count < 0) return;                      // still searching
    scanning = false;
    ap_count = count;
    lv_obj_clean(sheet_list);
    for (int i = 0; i < count; i++) {
        char row[64];
        snprintf(row, sizeof(row), "%.32s   %s", aps[i].ssid, aps[i].channel > 14 ? "5G" : "2.4G");
        lv_obj_t *b = lv_list_add_button(sheet_list, aps[i].secure ? LV_SYMBOL_WIFI : LV_SYMBOL_EYE_OPEN, row);
        lv_obj_set_style_bg_color(b, BG, 0);
        lv_obj_set_style_text_color(b, TEXT, 0);
        lv_obj_set_style_border_color(b, LINE, 0);
        lv_obj_set_style_pad_ver(b, 16, 0);
        lv_obj_add_event_cb(b, sheet_pick, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    if (!count) lv_list_add_text(sheet_list, "没有找到网络");
}

static void on_forget(lv_event_t *e)
{
    (void)e;
    ams_forget();
    sheet_close(NULL);
}

static void on_settings(lv_event_t *e)
{
    (void)e;
    if (sheet) return;
    sheet = box(lv_layer_top(), 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_style_bg_color(sheet, BG, 0);
    lv_obj_set_style_bg_opa(sheet, LV_OPA_COVER, 0);
    lv_obj_add_flag(sheet, LV_OBJ_FLAG_CLICKABLE);      // do not let taps fall through
    lv_obj_t *title = text(sheet, &font_cn_28, TEXT, 24, 22, 200, LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_CLIP);
    lv_label_set_text(title, "设置");
    button(sheet, LV_SYMBOL_CLOSE, &lv_font_montserrat_20, 408, 16, 48, 48, sheet_close, NULL);
    sheet_status = text(sheet, &font_cn_20, TEXT, 24, 76, 432, LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(sheet_status, 6, 0);
    sheet_list = lv_list_create(sheet);
    lv_obj_set_pos(sheet_list, 0, 140);
    lv_obj_set_size(sheet_list, SCREEN_WIDTH, 520);
    lv_obj_set_style_bg_color(sheet_list, BG, 0);
    lv_obj_set_style_border_width(sheet_list, 0, 0);
    lv_obj_set_style_radius(sheet_list, 0, 0);
    lv_obj_set_style_text_font(sheet_list, &font_cn_20, 0);
    lv_obj_set_style_text_color(sheet_list, DIM, 0);
    lv_list_add_text(sheet_list, net_ready() ? "正在搜索 2.4G 和 5G 网络…" : "");
    sheet_note = text(sheet, &font_cn_20, DIM, 24, 676, 432, LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(sheet_note, 6, 0);
    button(sheet, "忘记已配对的 iPhone", &font_cn_20, 24, 778, 260, 52, on_forget, NULL);
    scanning = net_ready() && net_scan_begin();
    sheet_refresh();
}

static void on_seek(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        seeking = true;
    } else if (code == LV_EVENT_VALUE_CHANGED && seeking) {
        char buf[16];
        format_time(buf, sizeof(buf), (uint32_t)lv_slider_get_value(seek));
        lv_label_set_text(elapsed_label, buf);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (seeking && code == LV_EVENT_RELEASED) app_submit(CMD_SEEK, lv_slider_get_value(seek));
        seeking = false;
    }
}

static void on_volume(lv_event_t *e)
{
    (void)e;
    int v = lv_slider_get_value(volume_slider);
    lv_label_set_text_fmt(volume_label, "%d", v);
    app_submit(CMD_VOLUME, v);
}

static void style_slider(lv_obj_t *s)
{
    lv_obj_set_style_bg_color(s, LINE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, TEXT, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 5, LV_PART_KNOB);
    lv_obj_set_ext_click_area(s, 18);
}

static void build_library(lv_obj_t *screen)
{
    library_page = box(screen, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
    page_title = text(library_page, &font_cn_28, TEXT, 24, 22, 140, LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_CLIP);
    count_label = text(library_page, &font_cn_20, DIM, 166, 30, 170, LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_CLIP);
    rescan_button = button(library_page, LV_SYMBOL_REFRESH, &lv_font_montserrat_20, 348, 16, 48, 48, on_rescan, NULL);
    button(library_page, LV_SYMBOL_SETTINGS, &lv_font_montserrat_20, 408, 16, 48, 48, on_settings, NULL);

    // One tab per source. The last two only show and control music that
    // plays on another device.
    static const char *const names[SRC_COUNT] = {"本地", "电台", "隔空", "Spotify", "iPhone"};
    for (int i = 0; i < SRC_COUNT; i++) {
        tabs[i] = button(library_page, names[i], &font_cn_20, 10 + i * 93, 80, 88, 44, on_tab, NULL);
        lv_obj_remove_event_cb(tabs[i], on_tab);
        lv_obj_add_event_cb(tabs[i], on_tab, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_set_style_bg_color(tabs[i], ACCENT, LV_STATE_CHECKED);
        lv_obj_set_style_text_color(lv_obj_get_child(tabs[i], 0), BG, LV_STATE_CHECKED);
        lv_obj_set_ext_click_area(tabs[i], 2);
    }

    table = lv_table_create(library_page);
    lv_obj_set_pos(table, 0, 138);
    lv_obj_set_size(table, SCREEN_WIDTH, SCREEN_HEIGHT - 138 - 84);
    lv_table_set_column_count(table, 1);
    lv_table_set_column_width(table, 0, SCREEN_WIDTH);
    lv_obj_set_style_bg_color(table, BG, 0);
    lv_obj_set_style_border_width(table, 0, 0);
    lv_obj_set_style_radius(table, 0, 0);
    lv_obj_set_style_pad_all(table, 0, 0);
    lv_obj_set_style_bg_color(table, BG, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(table, PANEL, LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(table, TEXT, LV_PART_ITEMS);
    lv_obj_set_style_text_font(table, &font_cn_20, LV_PART_ITEMS);
    lv_obj_set_style_border_color(table, LINE, LV_PART_ITEMS);
    lv_obj_set_style_border_side(table, LV_BORDER_SIDE_BOTTOM, LV_PART_ITEMS);
    lv_obj_set_style_border_width(table, 1, LV_PART_ITEMS);
    lv_obj_set_style_pad_ver(table, 17, LV_PART_ITEMS);
    lv_obj_set_style_pad_hor(table, 24, LV_PART_ITEMS);
    lv_obj_set_style_max_height(table, 60, LV_PART_ITEMS);        // one line per track
    lv_obj_add_flag(table, LV_OBJ_FLAG_SEND_DRAW_TASK_EVENTS);
    lv_obj_add_event_cb(table, on_table, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(table, on_table_draw, LV_EVENT_DRAW_TASK_ADDED, NULL);

    empty_box = box(library_page, 40, 280, 400, 260);
    empty_label = text(empty_box, &font_cn_20, DIM, 0, 0, 400, LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(empty_label, 10, 0);
    empty_rescan = button(empty_box, "重新扫描", &font_cn_20, 120, 190, 160, 52, on_rescan, NULL);

    mini_bar = box(library_page, 0, SCREEN_HEIGHT - 84, SCREEN_WIDTH, 84);
    lv_obj_set_style_bg_color(mini_bar, PANEL, 0);
    lv_obj_set_style_bg_opa(mini_bar, LV_OPA_COVER, 0);
    lv_obj_add_flag(mini_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(mini_bar, on_open_playing, LV_EVENT_CLICKED, NULL);
    lv_obj_t *note = text(mini_bar, &lv_font_montserrat_20, ACCENT, 24, 30, 30, LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_CLIP);
    lv_label_set_text(note, LV_SYMBOL_AUDIO);
    mini_title = text(mini_bar, &font_cn_20, TEXT, 62, 30, 316, LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_DOT);
    lv_obj_set_height(mini_title, 26);
    lv_obj_t *b = button(mini_bar, LV_SYMBOL_PLAY, &lv_font_montserrat_20, 400, 14, 56, 56, on_toggle, &mini_play);
    lv_obj_set_style_bg_color(b, LINE, 0);
}

static void build_playing(lv_obj_t *screen)
{
    playing_page = box(screen, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
    button(playing_page, LV_SYMBOL_LIST, &lv_font_montserrat_20, 20, 16, 48, 48, on_open_library, NULL);
    // Always say where the sound comes from and where it goes.
    route_label = text(playing_page, &font_cn_20, DIM, 76, 28, 310, LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_DOT);
    lv_obj_set_height(route_label, 26);
    mode_button = button(playing_page, "", &font_cn_20, 392, 16, 68, 48, on_mode, &mode_label);

    cover_box = box(playing_page, 100, 92, COVER_SIZE, COVER_SIZE);
    lv_obj_set_style_radius(cover_box, 20, 0);
    lv_obj_set_style_clip_corner(cover_box, true, 0);
    lv_obj_set_style_bg_color(cover_box, lv_color_hex(0x1F3A44), 0);
    lv_obj_set_style_bg_grad_color(cover_box, lv_color_hex(0x35405C), 0);
    lv_obj_set_style_bg_grad_dir(cover_box, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(cover_box, LV_OPA_COVER, 0);
    lv_obj_add_flag(cover_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(cover_box, on_cover, LV_EVENT_CLICKED, NULL);
    cover_note = lv_label_create(cover_box);
    lv_obj_set_style_text_font(cover_note, &lv_font_montserrat_36, 0);
    lv_obj_set_style_text_color(cover_note, lv_color_hex(0x7FA7B0), 0);
    lv_label_set_text(cover_note, LV_SYMBOL_AUDIO);
    lv_obj_center(cover_note);
    cover_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    cover_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    cover_dsc.header.w = cover_dsc.header.h = COVER_SIZE;
    cover_dsc.header.stride = COVER_SIZE * 2;
    cover_dsc.data = (const uint8_t *)view->cover;
    cover_dsc.data_size = sizeof(view->cover);
    cover_image = lv_image_create(cover_box);
    lv_image_set_src(cover_image, &cover_dsc);
    lv_obj_add_flag(cover_image, LV_OBJ_FLAG_HIDDEN);

    full_box = box(playing_page, 20, 84, 440, 300);
    lv_obj_add_flag(full_box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(full_box, on_cover, LV_EVENT_CLICKED, NULL);
    for (int i = 0; i < FULL_ROWS; i++) {
        full_rows[i] = text(full_box, &font_cn_20, DIM, 0, 14 + i * 41, 440, LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_DOT);
        lv_obj_set_height(full_rows[i], 26);
    }
    lv_obj_set_style_text_color(full_rows[FULL_ROWS / 2], ACCENT, 0);

    title_label = text(playing_page, &font_cn_28, TEXT, 32, 394, 416, LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_SCROLL_CIRCULAR);
    artist_label = text(playing_page, &font_cn_20, DIM, 32, 436, 416, LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_DOT);
    lv_obj_set_height(artist_label, 26);
    for (int i = 0; i < LYRIC_ROWS; i++) {
        lyric_rows[i] = text(playing_page, &font_cn_20, i == 1 ? ACCENT : DIM, 32, 484 + i * 36, 416,
                             LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_DOT);
        lv_obj_set_height(lyric_rows[i], 26);
    }

    seek = lv_slider_create(playing_page);
    lv_obj_set_pos(seek, 36, 618);
    lv_obj_set_size(seek, 408, 8);
    style_slider(seek);
    lv_obj_add_event_cb(seek, on_seek, LV_EVENT_ALL, NULL);
    elapsed_label = text(playing_page, &lv_font_montserrat_16, DIM, 32, 640, 80, LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_CLIP);
    total_label = text(playing_page, &lv_font_montserrat_16, DIM, 368, 640, 80, LV_TEXT_ALIGN_RIGHT, LV_LABEL_LONG_CLIP);
    detail_label = text(playing_page, &font_cn_20, DIM, 96, 636, 288, LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_DOT);
    lv_obj_set_height(detail_label, 26);

    button(playing_page, LV_SYMBOL_PREV, &lv_font_montserrat_28, 72, 692, 72, 72, on_prev, NULL);
    lv_obj_t *play = button(playing_page, LV_SYMBOL_PLAY, &lv_font_montserrat_36, 192, 680, 96, 96, on_toggle, &play_label);
    lv_obj_set_style_bg_color(play, ACCENT, 0);
    lv_obj_set_style_bg_color(play, lv_color_hex(0x2AAE82), LV_STATE_PRESSED);
    lv_obj_set_style_text_color(play_label, BG, 0);
    button(playing_page, LV_SYMBOL_NEXT, &lv_font_montserrat_28, 336, 692, 72, 72, on_next, NULL);

    lv_obj_t *icon = text(playing_page, &lv_font_montserrat_20, DIM, 36, 802, 30, LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_CLIP);
    lv_label_set_text(icon, LV_SYMBOL_VOLUME_MAX);
    volume_slider = lv_slider_create(playing_page);
    lv_obj_set_pos(volume_slider, 80, 810);
    lv_obj_set_size(volume_slider, 316, 8);
    lv_slider_set_range(volume_slider, 0, 100);
    style_slider(volume_slider);
    lv_obj_add_event_cb(volume_slider, on_volume, LV_EVENT_VALUE_CHANGED, NULL);
    volume_label = text(playing_page, &lv_font_montserrat_16, DIM, 404, 804, 44, LV_TEXT_ALIGN_RIGHT, LV_LABEL_LONG_CLIP);
}

static void refresh_library(void)
{
    static const char *const titles[SRC_COUNT] = {"音乐库", "网络电台", "隔空播放", "Spotify", "iPhone"};
    static const char *const idle[SRC_COUNT] = {
        "没有找到音乐\n把 MP3 或 WAV 文件放进 TF 卡的 Music 文件夹",
        "没有电台",
        "等待隔空播放",
        "正在读取 Spotify…",
        "正在等待 iPhone…",
    };
    const library_t *lib = &view->lib;
    source_t source = view->source;
    shown_revision = view->revision;
    shown_source = source;
    lv_label_set_text(page_title, titles[source]);
    for (int i = 0; i < SRC_COUNT; i++) set_state(tabs[i], LV_STATE_CHECKED, i == (int)source);
    set_flag(rescan_button, LV_OBJ_FLAG_HIDDEN, source != SRC_LOCAL);
    set_flag(empty_rescan, LV_OBJ_FLAG_HIDDEN, source != SRC_LOCAL);
    set_flag(mode_button, LV_OBJ_FLAG_HIDDEN, source != SRC_LOCAL);

    int count = list_count();
    bool list = count > 0 && !view->hint[0] && (source == SRC_RADIO || (view->card && !view->busy));
    set_flag(table, LV_OBJ_FLAG_HIDDEN, !list);
    set_flag(empty_box, LV_OBJ_FLAG_HIDDEN, list);
    lv_table_set_row_count(table, list ? (uint32_t)count : 0);
    for (int i = 0; list && i < count; i++) {
        lv_table_set_cell_value(table, (uint32_t)i, 0, source == SRC_RADIO ? view->stations[i].name : lib->tracks[i].name);
    }
    if (list) {
        if (source == SRC_RADIO) lv_label_set_text_fmt(count_label, "%d 个", count);
        else lv_label_set_text_fmt(count_label, lib->truncated ? "前 %d 首" : "%d 首", count);
        lv_obj_scroll_to_y(table, 0, LV_ANIM_OFF);
        return;
    }
    lv_label_set_text(count_label, "");
    if (view->hint[0]) lv_label_set_text(empty_label, view->hint);
    else if (source != SRC_LOCAL) lv_label_set_text(empty_label, view->track >= 0 ? "正在播放\n点下方回到播放页" : idle[source]);
    else lv_label_set_text(empty_label, view->busy ? "正在扫描 TF 卡…" : view->message[0] ? view->message : idle[SRC_LOCAL]);
}

static const char *lyric_at(int line)
{
    return line >= 0 && line < view->lrc.count ? view->lrc.lines[line].text : "";
}

static void refresh_lyrics(void)
{
    int line = view->lrc.count ? lrc_find(&view->lrc, view->position_ms) : -1;
    if (line == shown_line) return;
    shown_line = line;
    if (!view->lrc.count) {
        for (int i = 0; i < LYRIC_ROWS; i++) lv_label_set_text(lyric_rows[i], "");
        for (int i = 0; i < FULL_ROWS; i++) lv_label_set_text(full_rows[i], i == FULL_ROWS / 2 ? "没有歌词" : "");
        return;
    }
    for (int i = 0; i < LYRIC_ROWS; i++) lv_label_set_text(lyric_rows[i], lyric_at(line + i - 1));
    for (int i = 0; i < FULL_ROWS; i++) lv_label_set_text(full_rows[i], lyric_at(line + i - FULL_ROWS / 2));
}

static void refresh(lv_timer_t *timer)
{
    char buf[16];
    (void)timer;
    sheet_refresh();
    if (view->revision != shown_revision || (int)view->source != shown_source) refresh_library();
    if (strcmp(lv_label_get_text(route_label), view->route)) lv_label_set_text(route_label, view->route);

    if (view->session != shown_session || view->track != shown_track) {
        shown_session = view->session;
        shown_track = view->track;
        shown_line = -2;
        bool loaded = view->track >= 0;
        lv_label_set_text(title_label, loaded ? view->title : "未在播放");
        lv_label_set_text(artist_label, loaded ? view->artist : "");
        // A track that could not be played is reported where the title would be.
        lv_label_set_text(mini_title, loaded ? view->title : view->card && view->message[0] ? view->message : "未在播放");
        // A remote source may have something to say while a track is shown.
        lv_label_set_text(detail_label, !loaded ? "" : view->hint[0] ? view->hint : view->detail);
        lv_slider_set_range(seek, 0, view->duration_ms ? (int32_t)view->duration_ms : 1);
        set_state(seek, LV_STATE_DISABLED, !view->seekable);
        // Sources without a list say what they are waiting for on the first page.
        if (view->source != SRC_LOCAL && view->source != SRC_RADIO) refresh_library();
        format_time(buf, sizeof(buf), view->duration_ms);
        lv_label_set_text(total_label, view->duration_ms ? buf : "--:--");
        set_flag(cover_image, LV_OBJ_FLAG_HIDDEN, !view->has_cover);
        set_flag(cover_note, LV_OBJ_FLAG_HIDDEN, view->has_cover);
        lv_image_cache_drop(&cover_dsc);
        lv_obj_invalidate(cover_image);
        lv_obj_invalidate(table);
        if (!loaded) show_page(false);
    }
    if ((int)view->state != shown_state) {
        shown_state = view->state;
        const char *symbol = view->state == PLAYING ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY;
        lv_label_set_text(play_label, symbol);
        lv_label_set_text(mini_play, symbol);
    }
    if ((int)view->mode != shown_mode) {
        static const char *const names[MODE_COUNT] = {"顺序", "单曲", "随机"};
        shown_mode = view->mode;
        lv_label_set_text(mode_label, names[view->mode]);
    }
    if (!seeking) {
        lv_slider_set_value(seek, (int32_t)view->position_ms, LV_ANIM_OFF);
        format_time(buf, sizeof(buf), view->position_ms);
        lv_label_set_text(elapsed_label, buf);
    }
    if (!lv_obj_has_state(volume_slider, LV_STATE_PRESSED) && lv_slider_get_value(volume_slider) != view->volume) {
        lv_slider_set_value(volume_slider, view->volume, LV_ANIM_OFF);
        lv_label_set_text_fmt(volume_label, "%d", view->volume);
    }
    refresh_lyrics();
}

void ui_start(view_t *v)
{
    view = v;
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, BG, 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    build_library(screen);
    build_playing(screen);
    show_page(false);
    lv_label_set_text_fmt(volume_label, "%d", view->volume);
    lv_slider_set_value(volume_slider, view->volume, LV_ANIM_OFF);
    lv_timer_create(refresh, 100, NULL);
    refresh(NULL);
}
