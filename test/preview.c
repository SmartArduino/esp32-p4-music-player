// Headless LVGL test. Only the player task is replaced, every widget and
// pointer callback comes from main/ui.c. Writes the screenshots under docs/.
#include "app.h"
#include "cover.h"
#include "net.h"
#include "lvgl.h"

#include <math.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t pixels[SCREEN_WIDTH * SCREEN_HEIGHT] __attribute__((aligned(64)));
static view_t view = {.track = -1, .volume = 60, .busy = true};
static lv_point_t pointer;
static bool pressed;
static unsigned frames;
static struct { command_t cmd; int value; } log_[64];
static int logged;

static const char *const names[] = {
    "01 夏夜的风", "02 海边来信", "03 Paper Planes (Demo)", "04 雨后的城市", "05 慢慢走",
    "06 Northern Lights", "07 小巷深处", "08 再見舊時光", "09 星のうた", "10 回家的路",
    "11 Late Night Radio", "12 山那边", "13 第十三首很长很长很长很长很长很长的歌名用来测试省略",
};
static const char lyrics[] =
    "[ti:夏夜的风]\n[00:00.00]（前奏）\n[00:08.00]晚风吹过旧操场\n[00:13.50]蝉鸣落在屋檐上\n"
    "[00:19.00]你说夏天很漫长\n[00:24.50]长得像一首歌一样\n[00:30.00]我们沿着河岸走\n"
    "[00:35.50]把心事都讲给星光\n[00:41.00]夏夜的风 轻轻地唱\n[00:46.50]唱到天亮\n[00:52.00]也不肯散场\n";

static void check(bool ok, const char *why)
{
    if (!ok) {
        fprintf(stderr, "Preview failed: %s\n", why);
        exit(EXIT_FAILURE);
    }
}

// Stand-in album art, drawn here so the screenshots contain no real artwork.
static void demo_cover(void)
{
    enum { W = 600, H = 400 };
    static uint16_t art[W * H];
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            double dx = x - 380, dy = y - 150, d = sqrt(dx * dx + dy * dy);
            int r = 250 - y / 3, g = 130 + y / 8 - x / 12, b = 90 + y / 3;
            if (d < 70) { r = 255; g = 236; b = 190; }                         // sun
            else if (y > 250 + 18 * sin(x / 40.0)) { r = 28; g = 52 + (y - 250) / 6; b = 92; }   // sea
            if (r > 255) r = 255;
            if (g < 0) g = 0;
            if (b > 255) b = 255;
            art[y * W + x] = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
        }
    }
    cover_fit(art, W, H, view.cover, COVER_SIZE);
    // The crop is the centre square: its corners come from columns 100 and 499.
    check(view.cover[0] == art[100] && view.cover[COVER_SIZE * COVER_SIZE - 1] == art[W * H - 101], "cover crop");
    view.has_cover = true;
}

static void load(int index)
{
    view.seekable = true;
    lrc_free(&view.lrc);
    view.track = index;
    view.state = PLAYING;
    view.position_ms = 0;
    view.duration_ms = 215000;
    snprintf(view.title, sizeof(view.title), "%s", view.lib.tracks[index].name + 3);
    snprintf(view.artist, sizeof(view.artist), "%s", index % 2 ? "未知歌手" : "示例乐队");
    snprintf(view.detail, sizeof(view.detail), "MP3  44.1 kHz  320 kbps");
    view.has_cover = false;
    if (index == 0) {
        demo_cover();
        check(lrc_parse((const uint8_t *)lyrics, sizeof(lyrics) - 1, &view.lrc), "lyrics");
    }
    view.session++;
}

static const station_t demo_stations[] = {
    {"Radio Paradise", "http://example.com/1"}, {"Radio Swiss Jazz", "http://example.com/2"},
    {"\xE5\x8F\xA4\xE5\x85\xB8\xE9\x9F\xB3\xE4\xB9\x90", "http://example.com/3"},
};

static void select_source(source_t source)
{
    static const char *const routes[SRC_COUNT] = {
        "TF 卡  →  板载喇叭", "网络电台  →  板载喇叭", "隔空播放  →  板载喇叭", "Spotify  →  其他设备", "iPhone  →  手机或耳机",
    };
    static const char *const hints[SRC_COUNT] = {
        "", "", "在 iPhone、iPad 或 Mac 的隔空播放列表里\n选择“P4 Music”",
        "未登录 Spotify\n在浏览器打开 http://192.168.1.57/ 完成登录", "在 iPhone 的 设置 → 蓝牙 里连接“P4 Music”",
    };
    lrc_free(&view.lrc);
    view.source = source;
    view.track = -1;
    view.state = STOPPED;
    view.has_cover = false;
    view.seekable = false;
    view.position_ms = view.duration_ms = 0;
    snprintf(view.route, sizeof(view.route), "%s", routes[source]);
    snprintf(view.hint, sizeof(view.hint), "%s", hints[source]);
    view.stations = demo_stations;
    view.station_count = 3;
    view.session++;
    view.revision++;
}

static void load(int index);

void app_submit(command_t cmd, int value)
{
    if (cmd == CMD_PLAY && view.source == SRC_RADIO) {
        log_[logged].cmd = cmd;
        log_[logged++].value = value;
        view.track = value;
        view.state = PLAYING;
        view.duration_ms = 0;
        view.position_ms = 83000;
        snprintf(view.title, sizeof(view.title), "Ascent");
        snprintf(view.artist, sizeof(view.artist), "GoGo Penguin");
        snprintf(view.detail, sizeof(view.detail), "MP3  44.1 kHz  128 kbps");
        view.session++;
        return;
    }
    check(logged < 64, "too many commands");
    log_[logged].cmd = cmd;
    log_[logged++].value = value;
    int count = view.lib.count;
    switch (cmd) {
    case CMD_PLAY: load(value); break;
    case CMD_TOGGLE: view.state = view.state == PLAYING ? PAUSED : PLAYING; break;
    case CMD_NEXT: load((view.track + 1) % count); break;
    case CMD_PREV: load((view.track + count - 1) % count); break;
    case CMD_SEEK: view.position_ms = (uint32_t)value; break;
    case CMD_VOLUME: view.volume = value; break;
    case CMD_MODE: view.mode = (view.mode + 1) % MODE_COUNT; break;
    case CMD_RESCAN: view.revision++; break;
    case CMD_SOURCE: select_source((source_t)value); break;
    }
}

// The radio module is not part of this build: the settings sheet sees a
// board that is online and finds two networks.
static bool joined;
bool net_ready(void) { return true; }
bool net_connected(void) { return true; }
const char *net_ip(void) { return "192.168.1.57"; }
const char *net_ssid(void) { return "Home-5G"; }
bool net_scan_begin(void) { return true; }
int net_scan_result(net_ap_t *out, int max)
{
    static const net_ap_t found[] = {{"Home-5G", -48, 149, true}, {"Home", -55, 6, true}, {"\xE5\xAE\xA2\xE5\x8E\x85", -70, 11, false}};
    check(max >= 3, "room for networks");
    memcpy(out, found, sizeof(found));
    return 3;
}
void net_join(const char *ssid, const char *password) { joined = !strcmp(ssid, "Home") && !password[0]; }
void ams_forget(void) {}

static bool sent(command_t cmd)
{
    return logged && log_[logged - 1].cmd == cmd;
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *buffer)
{
    check(area->x1 == 0 && area->y1 == 0 && area->x2 == SCREEN_WIDTH - 1 && area->y2 == SCREEN_HEIGHT - 1 &&
          buffer == (uint8_t *)pixels, "expected a full RGB565 frame");
    ++frames;
    lv_display_flush_ready(display);
}

static void input(lv_indev_t *dev, lv_indev_data_t *data)
{
    (void)dev;
    data->point = pointer;
    data->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void advance(int ms)
{
    for (int i = 0; i < ms; i += 10) {
        lv_tick_inc(10);
        lv_timer_handler();
    }
}

static lv_obj_t *find_label(lv_obj_t *obj, const char *text)
{
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return NULL;
    if (lv_obj_check_type(obj, &lv_label_class) && !strcmp(lv_label_get_text(obj), text)) return obj;
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) {
        lv_obj_t *match = find_label(lv_obj_get_child(obj, i), text);
        if (match) return match;
    }
    return NULL;
}

// The settings sheet lies on the top layer, above the screen.
static lv_obj_t *find(const char *text)
{
    lv_obj_t *label = find_label(lv_layer_top(), text);
    return label ? label : find_label(lv_screen_active(), text);
}

static bool visible(const char *text)
{
    return find(text) != NULL;
}

static void tap_at(int x, int y)
{
    pointer.x = x;
    pointer.y = y;
    pressed = true;
    advance(80);
    pressed = false;
    advance(260);
}

static void tap(const char *text)
{
    lv_obj_t *label = find(text);
    check(label != NULL, text);
    lv_area_t area;
    lv_obj_get_coords(label, &area);
    tap_at((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2);
}

static void save(const char *path)
{
    static uint8_t rgb[SCREEN_WIDTH * SCREEN_HEIGHT * 3];
    static unsigned previous;
    lv_obj_invalidate(lv_screen_active());
    advance(40);
    check(frames > previous, "screen did not redraw");
    previous = frames;
    for (int i = 0; i < SCREEN_WIDTH * SCREEN_HEIGHT; ++i) {
        const uint16_t v = pixels[i];
        rgb[3 * i] = (uint8_t)((v >> 11) * 255 / 31);
        rgb[3 * i + 1] = (uint8_t)(((v >> 5) & 63) * 255 / 63);
        rgb[3 * i + 2] = (uint8_t)((v & 31) * 255 / 31);
    }
    png_image image = {.version = PNG_IMAGE_VERSION, .width = SCREEN_WIDTH, .height = SCREEN_HEIGHT,
                       .format = PNG_FORMAT_RGB};
    check(png_image_write_to_file(&image, path, 0, rgb, 0, NULL), image.message);
    png_image_free(&image);
    puts(path);
}

static void fill_library(void)
{
    int count = (int)(sizeof(names) / sizeof(*names));
    view.lib.tracks = calloc((size_t)count, sizeof(track_t));
    check(view.lib.tracks != NULL, "memory");
    for (int i = 0; i < count; i++) {
        snprintf(view.lib.tracks[i].name, LIBRARY_NAME, "%s", names[i]);
        snprintf(view.lib.tracks[i].path, LIBRARY_PATH, "/sdcard/Music/%s.mp3", names[i]);
    }
    view.lib.count = count;
    view.card = true;
    view.busy = false;
    view.revision++;
}

int main(void)
{
    lv_init();
    lv_display_t *display = lv_display_create(SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, pixels, NULL, sizeof(pixels), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(display, flush);
    lv_indev_t *dev = lv_indev_create();
    lv_indev_set_type(dev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(dev, input);
    snprintf(view.route, sizeof(view.route), "TF 卡  →  板载喇叭");
    ui_start(&view);
    advance(240);
    check(visible("正在扫描 TF 卡…"), "scanning notice");

    // No card: the reason and a way to retry, no list.
    view.busy = false;
    snprintf(view.message, sizeof(view.message), "没有检测到 TF 卡\n插入 FAT32 格式的卡后重新扫描");
    view.revision++;
    advance(240);
    check(visible(view.message) && visible("未在播放"), "no-card notice");
    save("docs/no-card.png");
    tap("重新扫描");
    check(sent(CMD_RESCAN), "rescan");
    tap(LV_SYMBOL_PLAY);                       // nothing loaded, the player decides what to do
    check(sent(CMD_TOGGLE), "toggle without a track");
    view.state = STOPPED;

    view.message[0] = 0;
    fill_library();
    advance(240);
    check(visible("13 首") && !visible("重新扫描"), "library list");
    tap_at(240, 138 + 2 * 59 + 30);             // third row
    check(sent(CMD_PLAY) && log_[logged - 1].value == 2, "row tap plays that track");
    check(visible("Paper Planes (Demo)") && visible("TF 卡  →  板载喇叭") && visible(LV_SYMBOL_PAUSE), "playing page");
    check(visible("--:--") == false && visible("3:35"), "duration");
    tap(LV_SYMBOL_PREV);
    tap(LV_SYMBOL_PREV);
    check(sent(CMD_PREV) && view.track == 0 && visible("夏夜的风") && visible("示例乐队"), "previous track");

    view.position_ms = 20000;
    advance(240);
    check(visible("你说夏天很漫长") && visible("蝉鸣落在屋檐上") && visible("长得像一首歌一样") && visible("0:20"), "lyric window");
    save("docs/playing.png");

    tap(LV_SYMBOL_PAUSE);
    check(sent(CMD_TOGGLE) && view.state == PAUSED && visible(LV_SYMBOL_PLAY), "pause");
    tap(LV_SYMBOL_PLAY);
    check(view.state == PLAYING, "resume");
    tap("顺序");
    check(sent(CMD_MODE) && visible("单曲"), "play mode");
    tap("单曲");
    tap("随机");
    check(visible("顺序"), "play mode wraps");

    tap_at(240, 622);                          // middle of the progress bar
    check(sent(CMD_SEEK) && abs(log_[logged - 1].value - 107500) < 3000, "seek to the middle");
    advance(240);
    check(visible("也不肯散场"), "lyrics follow a seek");
    view.position_ms = 36000;
    tap_at(238, 814);                          // volume slider at 50 %
    check(sent(CMD_VOLUME) && abs(view.volume - 50) <= 2, "volume");

    tap_at(240, 230);                          // the cover opens the full lyrics
    check(visible("把心事都讲给星光") && visible("你说夏天很漫长") && visible("也不肯散场"), "full lyrics");
    save("docs/lyrics.png");
    tap_at(240, 230);
    check(!visible("你说夏天很漫长") && visible("把心事都讲给星光"), "back to the cover");

    tap(LV_SYMBOL_NEXT);
    check(sent(CMD_NEXT) && view.track == 1 && visible("海边来信") && visible("未知歌手"), "next track");
    tap_at(240, 230);
    check(visible("没有歌词"), "no lyrics notice");
    tap_at(240, 230);
    tap(LV_SYMBOL_PREV);

    tap(LV_SYMBOL_LIST);
    check(visible("13 首") && visible("夏夜的风"), "library with the mini player");
    save("docs/library.png");
    tap("夏夜的风");                            // the mini player returns to the playing page
    check(visible("TF 卡  →  板载喇叭"), "mini player opens the playing page");

    // Internet radio: a list of stations, no seeking in a live stream.
    tap(LV_SYMBOL_LIST);
    tap("电台");
    check(sent(CMD_SOURCE) && view.source == SRC_RADIO && visible("网络电台") && visible("3 个"), "radio tab");
    check(!visible(LV_SYMBOL_REFRESH), "no rescan button for stations");
    save("docs/stations.png");
    tap_at(240, 138 + 30);
    check(sent(CMD_PLAY) && visible("GoGo Penguin") && visible("网络电台  →  板载喇叭"), "station plays");
    check(visible("--:--") && visible("1:23") && !visible("顺序"), "live stream has no length and no play mode");
    logged = 0;
    tap_at(240, 622);
    check(!sent(CMD_SEEK), "no seeking in a live stream");
    save("docs/radio.png");

    // AirPlay waits for a sender and says how to find the speaker.
    tap(LV_SYMBOL_LIST);
    tap("隔空");
    check(view.source == SRC_AIRPLAY && visible("隔空播放") && visible(view.hint), "airplay hint");

    // Spotify: signed out first, then a track playing on another device.
    tap("Spotify");
    check(view.source == SRC_SPOTIFY && visible(view.hint), "spotify sign-in hint");
    view.hint[0] = 0;
    view.track = 0;
    view.state = PLAYING;
    view.seekable = true;
    view.duration_ms = 252000;
    view.position_ms = 20000;
    snprintf(view.title, sizeof(view.title), "夏夜的风");
    snprintf(view.artist, sizeof(view.artist), "示例乐队");
    snprintf(view.route, sizeof(view.route), "Spotify  →  客厅音箱");
    view.detail[0] = 0;
    check(lrc_parse((const uint8_t *)lyrics, sizeof(lyrics) - 1, &view.lrc), "lyrics");
    demo_cover();
    view.session++;
    advance(240);
    check(visible("正在播放\n点下方回到播放页"), "remote track on the first page");
    tap("夏夜的风");
    check(visible("Spotify  →  客厅音箱") && visible("4:12") && visible("你说夏天很漫长"), "spotify playing page");
    save("docs/spotify.png");
    tap(LV_SYMBOL_NEXT);
    check(sent(CMD_NEXT), "remote next");
    tap(LV_SYMBOL_LIST);
    tap("iPhone");
    check(view.source == SRC_IPHONE && visible(view.hint), "iphone hint");

    // Settings: pick a network, type its password.
    tap(LV_SYMBOL_SETTINGS);
    advance(240);
    check(visible("设置") && visible("已连接 Home-5G\n地址 192.168.1.57"), "settings sheet");
    save("docs/settings.png");
    tap_at(240, 140 + 61 + 30);                // second network
    advance(240);
    check(visible("输入“Home”的密码"), "password prompt");
    tap("连接");
    advance(240);
    check(joined && !visible("设置"), "joins the chosen network");

    tap("本地");
    check(view.source == SRC_LOCAL && visible("13 首"), "back to the card");
    load(0);
    advance(240);

    // A file that cannot be played: back to the list, with the reason.
    view.track = -1;
    view.state = STOPPED;
    snprintf(view.message, sizeof(view.message), "无法播放 05：不是 WAV 文件");
    view.session++;
    advance(240);
    check(visible("13 首") && visible(view.message), "playback error notice");

    // Card pulled out while playing.
    lrc_free(&view.lrc);
    free(view.lib.tracks);
    memset(&view.lib, 0, sizeof(view.lib));
    view.card = false;
    view.track = -1;
    view.state = STOPPED;
    snprintf(view.message, sizeof(view.message), "读取 TF 卡失败\n检查卡是否插好，然后重新扫描");
    view.session++;
    view.revision++;
    advance(240);
    check(visible(view.message) && visible("重新扫描") && visible("未在播放") && !visible("13 首"), "card removed");
    puts("LVGL pointer tests passed");
    lv_deinit();
    return 0;
}
