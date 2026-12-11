#include "movement_ui.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "lvgl.h"

LV_FONT_DECLARE(movement_font_16);
LV_FONT_DECLARE(movement_font_24);

#define INK (s_palette->ink)
#define MUTED (s_palette->muted)
#define ACCENT (s_palette->accent)
#define BAR_MUTED (s_palette->bar_muted)
#define ROSE (s_palette->rose)
#define CONTRACTION (s_palette->contraction)
#define LILAC (s_palette->lilac)
#define PAPER (s_palette->paper)
#define SHEET (s_palette->sheet)
#define GRID (s_palette->grid)
#define REFERENCE_LINE (s_palette->reference_line)

typedef struct {
    uint32_t ink, muted, accent, bar_muted, rose, paper, sheet, grid, reference_line;
    uint32_t contraction, lilac;
} movement_palette_t;

static const movement_palette_t pink_palette = {
    .ink = 0x382334, .muted = 0x715664, .accent = 0xA23858, .bar_muted = 0xC9778C,
    .rose = 0xF8E1E4, .paper = 0xFFF6F1, .sheet = 0xFFFDFC, .grid = 0xEBD5D9,
    .reference_line = 0x2E7458,
    .contraction = 0x6340A2, .lilac = 0xEFE6F7,
};

static const movement_palette_t dark_palette = {
    .ink = 0xFFF2F7, .muted = 0xC6ABB9, .accent = 0xFF9FBE, .bar_muted = 0xC46F93,
    .rose = 0x422735, .paper = 0x18121A, .sheet = 0x29202B, .grid = 0x513949,
    .reference_line = 0x8BD7AD,
    .contraction = 0xC7AEFC, .lilac = 0x3A2B4E,
};

static const movement_palette_t *s_palette = &pink_palette;

static lv_obj_t *s_background;
static lv_obj_t *s_foreground;
// A full chart can show one bar and one marker per bin.
// The 24-hour chart can show both series in every slot alongside both reference guides.
static lv_obj_t *s_boxes[2 * MOVEMENT_HOURS_PER_DAY + 32];
static lv_obj_t *s_labels[MOVEMENT_HEART_HISTORY_ROWS * 4 + 9];
static lv_obj_t *s_heart_trend_lines[MOVEMENT_HEART_TREND_POINTS / 2];
static lv_obj_t *s_heart_wave_lines[2];
static lv_point_precise_t s_heart_trend_points[MOVEMENT_HEART_TREND_POINTS];
static lv_point_precise_t s_heart_wave_points[2][MOVEMENT_HEART_WAVEFORM_POINTS];
static lv_obj_t *s_contraction_line;
static lv_obj_t *s_forecast_plot;
enum { HOUR_OUTLINE_POINTS = 6 };
static lv_point_precise_t s_hour_outline_points[MOVEMENT_HOURS_PER_DAY * HOUR_OUTLINE_POINTS];
static unsigned s_hour_outline_count;
static lv_point_precise_t s_contraction_points[MOVEMENT_HOURS_PER_DAY];
static unsigned s_box_count, s_label_count;
static movement_page_t s_last_page = (movement_page_t)-1;
static const char back_hint[] = "长按返回";

static void plain(lv_obj_t *obj)
{
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
}

void movement_ui_init(void)
{
    lv_obj_t *screen = lv_screen_active();
    plain(screen);
    lv_obj_set_style_bg_color(screen, lv_color_hex(PAPER), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    s_background = lv_obj_create(screen);
    s_foreground = lv_obj_create(screen);
    plain(s_background);
    plain(s_foreground);
    lv_obj_set_size(s_background, LV_PCT(100), LV_PCT(100));
    lv_obj_set_size(s_foreground, LV_PCT(100), LV_PCT(100));
}

static void box(int x, int y, int w, int h, int radius, uint32_t color)
{
    LV_ASSERT(s_box_count < sizeof(s_boxes) / sizeof(*s_boxes));
    lv_obj_t **slot = &s_boxes[s_box_count++];
    if (!*slot) {
        *slot = lv_obj_create(s_background);
        plain(*slot);
        lv_obj_set_style_bg_opa(*slot, LV_OPA_COVER, 0);
    }
    lv_obj_t *obj = *slot;
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    // Reapplying an identical style schedules a repaint of the object.
    if (lv_obj_get_style_radius(obj, LV_PART_MAIN) != radius) {
        lv_obj_set_style_radius(obj, radius, 0);
    }
    lv_color_t background = lv_color_hex(color);
    if (!lv_color_eq(lv_obj_get_style_bg_color(obj, LV_PART_MAIN), background)) {
        lv_obj_set_style_bg_color(obj, background, 0);
    }
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static void label(int x, int y, int width, lv_text_align_t alignment, const lv_font_t *font,
                  uint32_t color, const char *format, ...) __attribute__((format(printf, 7, 8)));

static void label(int x, int y, int width, lv_text_align_t alignment, const lv_font_t *font,
                  uint32_t color, const char *format, ...)
{
    char text[96];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);

    LV_ASSERT(s_label_count < sizeof(s_labels) / sizeof(*s_labels));
    lv_obj_t **slot = &s_labels[s_label_count++];
    if (!*slot) {
        *slot = lv_label_create(s_foreground);
        plain(*slot);
        lv_label_set_long_mode(*slot, LV_LABEL_LONG_CLIP);
    }
    lv_obj_t *obj = *slot;
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_width(obj, width);
    if (lv_obj_get_style_text_font(obj, LV_PART_MAIN) != font) {
        lv_obj_set_style_text_font(obj, font, 0);
    }
    int letter_space = font == &lv_font_montserrat_12 ? -1 : 0;
    if (lv_obj_get_style_text_letter_space(obj, LV_PART_MAIN) != letter_space) {
        lv_obj_set_style_text_letter_space(obj, letter_space, 0);
    }
    lv_color_t foreground = lv_color_hex(color);
    if (!lv_color_eq(lv_obj_get_style_text_color(obj, LV_PART_MAIN), foreground)) {
        lv_obj_set_style_text_color(obj, foreground, 0);
    }
    if (lv_obj_get_style_text_align(obj, LV_PART_MAIN) != alignment) {
        lv_obj_set_style_text_align(obj, alignment, 0);
    }
    if (strcmp(lv_label_get_text(obj), text) != 0) {
        lv_label_set_text(obj, text);
    }
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

#define LEFT(x, y, w, color, ...) label(x, y, w, LV_TEXT_ALIGN_LEFT, &movement_font_16, color, __VA_ARGS__)
#define CENTER(x, y, w, color, ...) label(x, y, w, LV_TEXT_ALIGN_CENTER, &movement_font_16, color, __VA_ARGS__)
#define RIGHT(x, y, w, color, ...) label(x, y, w, LV_TEXT_ALIGN_RIGHT, &movement_font_16, color, __VA_ARGS__)

static void bottom_hint(int y, const char *hint, uint32_t color)
{
    enum { width = 204 };
    if (!hint) {
        CENTER(18, y, width, color, "%s", back_hint);
        return;
    }

    char combined[96];
    int length = snprintf(combined, sizeof(combined), "%s %s", hint, back_hint);
    if (length >= 0 && (size_t)length < sizeof(combined)) {
        lv_point_t size;
        lv_text_get_size(&size, combined, &movement_font_16, 0, 0, INT32_MAX, LV_TEXT_FLAG_NONE);
        if (size.x <= width) {
            hint = combined;
        }
    }
    CENTER(18, y, width, color, "%s", hint);
}

static void footer(const char *hint)
{
    box(18, 268, 204, 1, 0, GRID);
    bottom_hint(275, hint, hint ? INK : MUTED);
}

static void action(const char *title, bool enabled, bool can_return)
{
    box(16, 250, 208, 36, 9, enabled ? INK : GRID);
    uint32_t color = enabled ? SHEET : MUTED;
    if (can_return) {
        bottom_hint(257, title, color);
    } else {
        CENTER(18, 257, 204, color, "%s", title);
    }
}

static void date_line(int day)
{
    movement_date_t date = movement_date_decode((uint32_t)day * MOVEMENT_DAY);
    LEFT(16, 54, 96, MUTED, "%d月%d日", date.month, date.day);
}

static const char *status(const movement_view_t *view)
{
    if (!view->buttons_ready) {
        return "按键不可用";
    }
    if (!view->store_ready) {
        return "存储异常，请重启";
    }
    switch (view->notice) {
    case MOVEMENT_NOTICE_SAVED: return "已记录";
    case MOVEMENT_NOTICE_UNDONE: return "已撤销";
    case MOVEMENT_NOTICE_CLOCK_SET: return "时间已确认";
    case MOVEMENT_NOTICE_NO_RECORD: return "暂无记录";
    case MOVEMENT_NOTICE_INPUT_LOST: return "操作过快，请重试";
    case MOVEMENT_NOTICE_SETTINGS_SAVED: return "设置已保存";
    case MOVEMENT_NOTICE_SETTINGS_SAVE_FAILED: return "设置保存失败";
    case MOVEMENT_NOTICE_CLEARED: return "记录已清空";
    case MOVEMENT_NOTICE_RECORD_TOO_SOON: return "一分钟内已记录";
    case MOVEMENT_NOTICE_RECORD_CHANGED: return "记录时间已修改";
    case MOVEMENT_NOTICE_RECORD_DELETED: return "记录已删除";
    case MOVEMENT_NOTICE_EVENT_STARTED: return "已开始计时";
    case MOVEMENT_NOTICE_NONE: return NULL;
    }
    return NULL;
}

static void draw_battery(int battery)
{
    enum {
        badge_x = 145, badge_y = 15, badge_width = 79, badge_height = 28,
        body_width = 16, body_height = 10, tip_width = 2, tip_height = 4, gap = 6,
    };
    const bool available = battery >= 0 && battery <= 100;
    char readout[sizeof("100%")] = "--";
    if (available) {
        snprintf(readout, sizeof(readout), "%d%%", battery);
    }

    const lv_font_t *font = &movement_font_16;
    lv_point_t text_size;
    lv_text_get_size(&text_size, readout, font, 0, 0, INT32_MAX, LV_TEXT_FLAG_NONE);
    const int icon_width = body_width + tip_width;
    const int icon_x = badge_x + (badge_width - icon_width - gap - text_size.x + 1) / 2;
    const int icon_y = badge_y + (badge_height - body_height) / 2;

    // Center the visible glyphs. The digits and percent sign share vertical metrics.
    lv_font_glyph_dsc_t glyph = {0};
    lv_font_get_glyph_dsc(font, &glyph, available ? '0' : '-', 0);
    const int ink_top = font->line_height - font->base_line - glyph.box_h - glyph.ofs_y;
    const int text_y = badge_y + (badge_height - glyph.box_h) / 2 - ink_top;

    box(badge_x, badge_y, badge_width, badge_height, badge_height / 2, SHEET);
    box(icon_x, icon_y, body_width, body_height, 2, MUTED);
    box(icon_x + body_width, icon_y + (body_height - tip_height) / 2,
        tip_width, tip_height, 1, MUTED);
    box(icon_x + 1, icon_y + 1, body_width - 2, body_height - 2, 1, SHEET);
    if (available && battery > 0) {
        const int fill_width = (battery * (body_width - 4) + 99) / 100;
        box(icon_x + 2, icon_y + 2, fill_width, body_height - 4, 1, ACCENT);
    }
    label(icon_x + icon_width + gap, text_y, text_size.x, LV_TEXT_ALIGN_LEFT, font,
          available ? INK : MUTED, "%s", readout);
}

static void heading(const char *title, int battery)
{
    box(16, 14, 23, 3, 1, ACCENT);
    label(16, 22, 123, LV_TEXT_ALIGN_LEFT, &movement_font_24, INK, "%s", title);
    draw_battery(battery);
}

static const char *const record_names[MOVEMENT_KIND_COUNT] = {"胎动", "宫缩"};

static uint32_t kind_color(movement_kind_t kind)
{
    return kind == MOVEMENT_CONTRACTION ? CONTRACTION : ACCENT;
}

static void format_duration(char *text, size_t size, uint32_t seconds, bool limited)
{
    if (seconds < 60) {
        snprintf(text, size, "%u秒", (unsigned)seconds);
    } else if (seconds < MOVEMENT_HOUR) {
        snprintf(text, size, "%u:%02u", (unsigned)(seconds / 60), (unsigned)(seconds % 60));
    } else {
        snprintf(text, size, "%u:%02u:%02u%s", (unsigned)(seconds / MOVEMENT_HOUR),
                 (unsigned)(seconds % MOVEMENT_HOUR / 60), (unsigned)(seconds % 60), limited ? "+" : "");
    }
}

static int text_width(const char *text, const lv_font_t *font)
{
    lv_point_t size;
    lv_text_get_size(&size, text, font, 0, 0, INT32_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

static void metric_value(int x, int y, int width, const char *number, const char *unit,
                         const lv_font_t *font, uint32_t color)
{
    int unit_width = text_width(unit, &movement_font_16);
    int gap = unit_width ? 3 : 0;
    int number_width = text_width(number, font);
    if (number_width + gap + unit_width > width) {
        font = &movement_font_16;
        number_width = text_width(number, font);
    }
    int left = x + (width - number_width - gap - unit_width) / 2;
    label(left, y, number_width + 1, LV_TEXT_ALIGN_LEFT, font, color, "%s", number);
    if (unit_width) {
        int unit_y = y + font->line_height - font->base_line -
                     movement_font_16.line_height + movement_font_16.base_line;
        LEFT(left + number_width + gap, unit_y, unit_width + 1, MUTED, "%s", unit);
    }
}

static void home_clock_setup(const movement_view_t *view)
{
    box(16, 77, 208, 115, 12, ROSE);
    label(29, 101, 180, LV_TEXT_ALIGN_LEFT, &movement_font_24, ACCENT, "设备时间待确认");
    LEFT(29, 141, 180, MUTED, "校时后可记录");
    CENTER(16, 219, 208, INK, "按 OK 手动校时");
    CENTER(16, 247, 208, INK, "长按上键 手机校时");
    const char *message = status(view);
    if (message) {
        CENTER(16, 282, 208, ACCENT, "%s", message);
    }
}

static void draw_home_tile(const movement_view_t *view, movement_kind_t kind, int x)
{
    uint32_t color = kind_color(kind);
    box(x, 81, 101, 140, 9, kind == MOVEMENT_FETAL ? ROSE : LILAC);
    CENTER(x, 89, 101, color, "%s", record_names[kind]);

    char number[sizeof("4294967295")] = "--";
    if (view->store_ready || view->has_latest) {
        snprintf(number, sizeof(number), "%u", view->home.today[kind]);
    }
    const lv_font_t *digits = view->home.today[kind] < 100 ? &lv_font_montserrat_48 : &movement_font_24;
    metric_value(x, digits == &lv_font_montserrat_48 ? 110 : 124, 101, number, "次", digits, INK);

    if (view->timing[kind]) {
        char elapsed[20];
        format_duration(elapsed, sizeof(elapsed), view->elapsed_seconds[kind], false);
        CENTER(x, 166, 101, color, "%s", elapsed);
        CENTER(x, 191, 101, INK, "长按结束");
        return;
    }
    unsigned wait = view->record_wait_seconds[kind];
    if (wait) {
        CENTER(x, 166, 101, color, "%u秒后可开始", wait);
    } else {
        CENTER(x, 166, 101, INK, "%s", kind == MOVEMENT_FETAL ? "上键开始" : "下键开始");
    }
    if (view->home.has_latest[kind]) {
        movement_record_t record = view->home.latest[kind];
        movement_date_t last = movement_date_decode(record.stamp);
        if (record.stamp / MOVEMENT_DAY == view->now / MOVEMENT_DAY) {
            label(x, 185, 101, LV_TEXT_ALIGN_CENTER, &lv_font_montserrat_14, INK,
                  "%02d:%02d:%02d", last.hour, last.minute, last.second);
        } else {
            label(x, 185, 101, LV_TEXT_ALIGN_CENTER, &lv_font_montserrat_12, INK,
                  "%02d/%02d %02d:%02d:%02d", last.month, last.day, last.hour, last.minute, last.second);
        }
        if (movement_record_is_heart(record)) {
            CENTER(x, 201, 101, color, "最近自动");
        } else if (movement_record_is_timed(record)) {
            char elapsed[20];
            uint16_t seconds = movement_record_duration(record);
            format_duration(elapsed, sizeof(elapsed), seconds, seconds == MOVEMENT_DURATION_LIMIT);
            CENTER(x, 201, 101, color, "%s", elapsed);
        } else if (record.flags & MOVEMENT_RECORD_STRONG) {
            CENTER(x, 201, 101, color, "较强");
        }
    } else {
        CENTER(x, 191, 101, MUTED, "暂无记录");
    }
}

static void draw_home(const movement_view_t *view)
{
    heading("孕记", view->battery);
    if (!view->clock_ready) {
        home_clock_setup(view);
        return;
    }

    movement_date_t date = movement_date_decode(view->now);
    int clock_y = 48;
    int date_y = clock_y + movement_font_24.line_height - movement_font_24.base_line -
                 movement_font_16.line_height + movement_font_16.base_line;
    LEFT(16, date_y, 114, MUTED, "%d月%d日", date.month, date.day);
    label(137, clock_y, 87, LV_TEXT_ALIGN_RIGHT, &movement_font_24, INK,
          "%02d:%02d", date.hour, date.minute);
    draw_home_tile(view, MOVEMENT_FETAL, 16);
    draw_home_tile(view, MOVEMENT_CONTRACTION, 123);

    box(16, 226, 208, 44, 7, SHEET);
    LEFT(20, 227, 66, MUTED, "近60分钟");
    CENTER(86, 227, 70, ACCENT, "胎动%u", view->home.recent_hour[MOVEMENT_FETAL]);
    CENTER(156, 227, 68, CONTRACTION, "宫缩%u", view->home.recent_hour[MOVEMENT_CONTRACTION]);
    LEFT(20, 248, 66, MUTED, "昨日");
    CENTER(86, 248, 70, ACCENT, "胎动%u", view->home.yesterday[MOVEMENT_FETAL]);
    CENTER(156, 248, 68, CONTRACTION, "宫缩%u", view->home.yesterday[MOVEMENT_CONTRACTION]);
    const char *message = status(view);
    CENTER(16, 274, 208, message ? ACCENT : MUTED, "%s", message ? message : "短按开始 · 长按结束");
    CENTER(16, 296, 208, INK, "长按 OK 打开菜单");
}

static void tab(int x, int y, int width, const char *title, bool selected)
{
    box(x, y, width, 23, 6, selected ? ROSE : SHEET);
    CENTER(x, y + 1, width, selected ? ACCENT : MUTED, "%s", title);
}

static void totals(const movement_stats_t *stats, unsigned daily_reference)
{
    box(16, 81, 208, 25, 7, SHEET);
    unsigned fetal = stats->total[MOVEMENT_FETAL];
    if (daily_reference) {
        CENTER(16, 81, 104, ACCENT, "胎动%u/%u", fetal, daily_reference);
        box(25, 101, 86, 2, 1, GRID);
        unsigned progress = fetal >= daily_reference ? 86 : 86 * fetal / daily_reference;
        if (progress) {
            box(25, 101, progress, 2, 1, REFERENCE_LINE);
        }
    } else {
        CENTER(16, 83, 104, ACCENT, "胎动 %u 次", fetal);
    }
    box(120, 86, 1, 15, 0, GRID);
    CENTER(121, 83, 103, CONTRACTION, "宫缩 %u 次", stats->total[MOVEMENT_CONTRACTION]);
}

enum { CHART_LEFT = 32, CHART_RIGHT = 222, CHART_TOP = 132, CHART_BOTTOM = 191, CHART_TICK_Y = CHART_BOTTOM + 3 };

static int chart_y(unsigned count, unsigned maximum)
{
    unsigned height = count * (CHART_BOTTOM - CHART_TOP) / maximum;
    return CHART_BOTTOM - (int)(count && !height ? 1 : height);
}

static void chart_legend(unsigned reference, bool weekly)
{
    box(22, 115, 7, 10, 2, BAR_MUTED);
    LEFT(34, 109, 42, INK, "胎动");
    box(80, 119, 15, 2, 1, CONTRACTION);
    box(85, 116, 6, 6, 3, CONTRACTION);
    LEFT(102, 109, 42, INK, "宫缩");
    if (reference) {
        RIGHT(144, 109, 80, REFERENCE_LINE, weekly ? "日参考%u" : "时参考%u", reference);
    }
}

static void axis_label(int x, const char *label_text)
{
    label(x - 15, CHART_TICK_Y, 30, LV_TEXT_ALIGN_CENTER, &lv_font_montserrat_12, MUTED, "%s", label_text);
}

static void chart_axes(const movement_view_t *view, bool weekly, unsigned bins, unsigned maximum)
{
    int width = CHART_RIGHT - CHART_LEFT;
    for (unsigned tick = 0; tick <= 3; ++tick) {
        unsigned value = tick * maximum / 3;
        int y = chart_y(value, maximum);
        box(CHART_LEFT, y, width, 1, 0, tick ? GRID : MUTED);
        label(0, y - 7, CHART_LEFT - 2, LV_TEXT_ALIGN_RIGHT, &lv_font_montserrat_12, MUTED, "%u", value);
    }
    box(CHART_LEFT, CHART_TOP, 1, CHART_BOTTOM - CHART_TOP, 0, MUTED);

    char text[16];
    if (weekly) {
        for (unsigned i = 0; i < bins; ++i) {
            int day = view->week_start + (int)i;
            movement_date_t date = movement_date_decode(movement_day_range(day).start);
            snprintf(text, sizeof(text), "%02u", (unsigned)date.day);
            int x = CHART_LEFT + (int)(2 * i + 1) * width / (int)(2 * bins);
            if (day == view->selected_day) {
                box(x - 9, CHART_TICK_Y, 18, 15, 4, ROSE);
            }
            axis_label(x, text);
        }
        return;
    }

    bool recent = view->page == MOVEMENT_TODAY && view->recent_chart;
    unsigned ticks = recent ? 3 : 4;
    for (unsigned i = 0; i <= ticks; ++i) {
        int x = CHART_LEFT + (int)i * width / (int)ticks;
        if (i && i < ticks) {
            box(x, CHART_TOP, 1, CHART_BOTTOM - CHART_TOP, 0, GRID);
        }
        if (recent) {
            uint32_t span = view->chart_range.end - view->chart_range.start - 1;
            uint32_t stamp = view->chart_range.start + span * i / ticks;
            snprintf(text, sizeof(text), "%02u:%02u", (unsigned)(stamp % MOVEMENT_DAY / MOVEMENT_HOUR),
                     (unsigned)(stamp % MOVEMENT_HOUR / 60));
        } else {
            snprintf(text, sizeof(text), "%02u", i * 6);
        }
        axis_label(x, text);
    }
}

static void draw_contraction_line(unsigned points)
{
    if (points < 2) {
        return;
    }
    if (!s_contraction_line) {
        s_contraction_line = lv_line_create(s_foreground);
        plain(s_contraction_line);
        lv_obj_set_pos(s_contraction_line, 0, 0);
        lv_obj_set_size(s_contraction_line, 240, 320);
        lv_obj_set_style_line_width(s_contraction_line, 2, 0);
    }
    lv_obj_set_style_line_color(s_contraction_line, lv_color_hex(CONTRACTION), 0);
    lv_line_set_points(s_contraction_line, s_contraction_points, points);
    lv_obj_remove_flag(s_contraction_line, LV_OBJ_FLAG_HIDDEN);
}

static void add_hour_outline(int x, int top, int width, int bottom)
{
    lv_point_precise_t *points = &s_hour_outline_points[s_hour_outline_count];
    int right = x + width - 1;
    points[0] = (lv_point_precise_t){x, top};
    points[1] = (lv_point_precise_t){right, top};
    points[2] = (lv_point_precise_t){right, bottom};
    points[3] = (lv_point_precise_t){x, bottom};
    points[4] = points[0];
    // Separate columns while drawing all their outlines in one task.
    points[5] = (lv_point_precise_t){LV_DRAW_LINE_POINT_NONE, LV_DRAW_LINE_POINT_NONE};
    s_hour_outline_count += HOUR_OUTLINE_POINTS;
}

static void draw_hour_outlines(lv_event_t *event)
{
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = lv_color_hex(MUTED);
    line.dash_width = 3;
    line.dash_gap = 3;
    line.points = s_hour_outline_points;
    line.point_cnt = s_hour_outline_count;
    lv_draw_line(lv_event_get_layer(event), &line);
}

static void combined_chart(const movement_view_t *view, bool weekly)
{
    const movement_stats_t *stats = &view->stats;
    bool recent = view->page == MOVEMENT_TODAY && view->recent_chart;
    unsigned bins = weekly ? (unsigned)(view->week_end - view->week_start + 1) :
                    recent ? MOVEMENT_RECENT_BINS : MOVEMENT_HOURS_PER_DAY;
    unsigned reference = weekly ? view->settings.daily_reference :
                         recent ? 0 : view->settings.hourly_reference;
    unsigned maximum = reference;
    for (unsigned kind = 0; kind < MOVEMENT_KIND_COUNT; ++kind) {
        for (unsigned i = 0; i < bins; ++i) {
            if (stats->bins[kind][i] > maximum) {
                maximum = stats->bins[kind][i];
            }
        }
    }
    bool forecast = view->page == MOVEMENT_TODAY && !recent;
    if (forecast) {
        for (unsigned i = 0; i < bins; ++i) {
            unsigned rounded = (view->hourly_forecast.mean_tenths[i] + 9) / 10;
            if (rounded > maximum) {
                maximum = rounded;
            }
        }
    }
    unsigned step = maximum ? (maximum + 2) / 3 : 1;
    if (step >= 5) {
        step = ((step + 4) / 5) * 5;
    }
    maximum = step * 3;

    chart_legend(reference, weekly);
    chart_axes(view, weekly, bins, maximum);
    if (reference) {
        box(CHART_LEFT, chart_y(reference, maximum), CHART_RIGHT - CHART_LEFT, 1, 0, REFERENCE_LINE);
    }
    unsigned points = bins;
    if (forecast) {
        points = view->now % MOVEMENT_DAY / MOVEMENT_HOUR + 1;
    }
    int width = CHART_RIGHT - CHART_LEFT;
    int bar_width = width / (int)bins - 3;
    if (bar_width > 16) {
        bar_width = 16;
    }
    for (unsigned i = 0; i < bins; ++i) {
        int x = CHART_LEFT + (int)(2 * i + 1) * width / (int)(2 * bins);
        unsigned fetal = stats->bins[MOVEMENT_FETAL][i];
        unsigned contraction = stats->bins[MOVEMENT_CONTRACTION][i];
        if (fetal) {
            int y = chart_y(fetal, maximum);
            int height = y < CHART_BOTTOM ? CHART_BOTTOM - y : 1;
            box(x - bar_width / 2, CHART_BOTTOM - height, bar_width, height, 1, BAR_MUTED);
        }
        if (contraction) {
            int y = chart_y(contraction, maximum);
            box(x - 2, y - 2, 5, 5, 3, CONTRACTION);
        }
        unsigned expected = forecast ? view->hourly_forecast.mean_tenths[i] : 0;
        if (expected) {
            unsigned height = expected * (CHART_BOTTOM - CHART_TOP) / (10 * maximum);
            add_hour_outline(x - bar_width / 2 - 1, CHART_BOTTOM - (int)(height > 1 ? height : 2),
                             bar_width + 2, CHART_BOTTOM - 1);
        }
        s_contraction_points[i] = (lv_point_precise_t){x, chart_y(contraction, maximum)};
        if ((fetal || contraction) && i >= points) {
            points = i + 1;
        }
    }
    if (s_hour_outline_count) {
        if (!s_forecast_plot) {
            s_forecast_plot = lv_obj_create(s_background);
            plain(s_forecast_plot);
            lv_obj_set_size(s_forecast_plot, 240, 320);
            lv_obj_add_event_cb(s_forecast_plot, draw_hour_outlines, LV_EVENT_DRAW_MAIN, NULL);
        }
        lv_obj_remove_flag(s_forecast_plot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(s_forecast_plot);
    }
    if (stats->total[MOVEMENT_CONTRACTION]) {
        draw_contraction_line(points);
    }
}

static void draw_record_span(const movement_stats_t *stats, movement_kind_t kind, int y)
{
    LEFT(18, y, 76, kind_color(kind), "%s首末", record_names[kind]);
    if (!stats->total[kind]) {
        RIGHT(95, y, 125, MUTED, "--");
        return;
    }
    movement_date_t first = movement_date_decode(stats->first[kind]);
    movement_date_t last = movement_date_decode(stats->last[kind]);
    label(94, y + 3, 126, LV_TEXT_ALIGN_RIGHT, &lv_font_montserrat_12, INK,
          "%02d:%02d:%02d - %02d:%02d:%02d",
          first.hour, first.minute, first.second, last.hour, last.minute, last.second);
}

static void draw_duration_means(const movement_stats_t *stats, int y)
{
    LEFT(16, y, 34, MUTED, "平均");
    for (movement_kind_t kind = MOVEMENT_FETAL; kind < MOVEMENT_KIND_COUNT; ++kind) {
        char text[20] = "--";
        movement_duration_stats_t duration = stats->duration[kind];
        if (duration.count) {
            unsigned mean = movement_duration_mean_tenths(duration);
            if (mean < 600 && mean % 10) {
                snprintf(text, sizeof(text), "%u.%u秒", mean / 10, mean % 10);
            } else {
                format_duration(text, sizeof(text), (mean + 5) / 10, false);
            }
        }
        CENTER(52 + kind * 86, y, 86, kind_color(kind), "%s%s", record_names[kind], text);
    }
}

static void draw_day(const movement_view_t *view)
{
    bool today = view->page == MOVEMENT_TODAY;
    bool recent = today && view->recent_chart;
    heading(today ? "今日统计" : "时段分布", view->battery);
    if (view->selected_day < 0) {
        CENTER(16, 125, 208, MUTED, "校时后查看今日统计");
        footer(NULL);
        return;
    }
    date_line(view->selected_day);
    if (today) {
        tab(109, 52, 40, "全天", !recent);
        tab(151, 52, 73, "近60分钟", recent);
    }
    totals(&view->stats, recent ? 0 : view->settings.daily_reference);
    combined_chart(view, false);

    box(16, 208, 112, 21, 5, ROSE);
    box(130, 208, 94, 21, 5, LILAC);
    if (!view->stats.fetal_peak) {
        CENTER(16, 208, 112, ACCENT, "胎动峰值 --");
    } else if (recent) {
        CENTER(16, 208, 112, ACCENT, "峰%u次/10分", view->stats.fetal_peak);
    } else {
        CENTER(16, 208, 112, ACCENT, "%02u时峰值%u", view->stats.fetal_peak_bin, view->stats.fetal_peak);
    }
    if (view->stats.has_interval) {
        uint32_t seconds = view->stats.contraction_interval;
        CENTER(130, 208, 94, CONTRACTION, "间隔%u%s", (unsigned)(seconds < 60 ? seconds : seconds / 60),
               seconds < 60 ? "秒" : "分");
    } else {
        CENTER(130, 208, 94, CONTRACTION, "间隔 --");
    }
    draw_record_span(&view->stats, MOVEMENT_FETAL, 228);
    draw_record_span(&view->stats, MOVEMENT_CONTRACTION, 246);
    draw_duration_means(&view->stats, 264);
    CENTER(16, 282, 208, INK, "%s", today ? "上下切换 · OK 明细" : "上下跳日 · OK 明细");
    if (today && !recent && view->forecast_hour >= 0 && view->hourly_forecast.mean_tenths[view->forecast_hour]) {
        unsigned count = view->hourly_forecast.mean_tenths[view->forecast_hour];
        CENTER(16, 298, 208, MUTED, "%02d时预测%u.%u次 长按选时", view->forecast_hour, count / 10, count % 10);
    } else {
        CENTER(16, 298, 208, MUTED, "长按 OK 返回");
    }
}

static void draw_week(const movement_view_t *view)
{
    heading("七日趋势", view->battery);
    if (view->selected_day < 0) {
        CENTER(16, 125, 208, MUTED, "暂无记录");
        footer(NULL);
        return;
    }

    movement_date_t first = movement_date_decode(view->chart_range.start);
    movement_date_t last = movement_date_decode(view->chart_range.end - 1);
    LEFT(16, 54, 208, MUTED, "%d月%d日–%d月%d日", first.month, first.day, last.month, last.day);
    totals(&view->stats, 0);
    combined_chart(view, true);

    movement_date_t date = movement_date_decode(movement_day_range(view->selected_day).start);
    unsigned selected = view->selected_day - view->week_start;
    box(16, 211, 208, 21, 6, SHEET);
    LEFT(22, 211, 55, INK, "%02d/%02d", date.month, date.day);
    CENTER(77, 211, 73, ACCENT, "胎动%u", view->stats.bins[MOVEMENT_FETAL][selected]);
    CENTER(150, 211, 74, CONTRACTION, "宫缩%u", view->stats.bins[MOVEMENT_CONTRACTION][selected]);
    unsigned days = 0;
    for (int i = 0; i <= view->week_end - view->week_start; ++i) {
        days += view->stats.bins[MOVEMENT_FETAL][i] || view->stats.bins[MOVEMENT_CONTRACTION][i];
    }
    unsigned fetal_mean = (10 * view->stats.total[MOVEMENT_FETAL] + MOVEMENT_WEEK_DAYS / 2) / MOVEMENT_WEEK_DAYS;
    unsigned contraction_mean = (10 * view->stats.total[MOVEMENT_CONTRACTION] + MOVEMENT_WEEK_DAYS / 2) / MOVEMENT_WEEK_DAYS;
    CENTER(16, 232, 208, INK, "日均 胎%u.%u · 缩%u.%u", fetal_mean / 10, fetal_mean % 10,
           contraction_mean / 10, contraction_mean % 10);
    CENTER(16, 250, 208, MUTED, "有记录 %u 天", days);
    draw_duration_means(&view->stats, 270);
    CENTER(16, 295, 208, INK, "上下选日 长按翻周 OK分布");
}

static void draw_backup(const movement_view_t *view)
{
    heading(view->phone_clock ? "手机校时" : "数据管理", view->battery);
    bool show_connection = view->backup_ssid[0] && view->backup != MOVEMENT_BACKUP_CLOSING;
    if (show_connection) {
        box(16, 79, 208, 99, 10, ROSE);
        LEFT(27, 87, 186, MUTED, "热点名称");
        LEFT(27, 110, 186, INK, "%s", view->backup_ssid);
        LEFT(27, 141, 186, MUTED, "连接无需密码");
        LEFT(18, 189, 204, MUTED, "网页未弹出时打开");
        LEFT(18, 212, 204, INK, "http://" MOVEMENT_TRANSFER_HOST);
    }
    int status_y = show_connection ? 239 : 108;
    switch (view->backup) {
    case MOVEMENT_BACKUP_ONLINE:
        if (view->phone_clock) {
            if (view->backup_seconds) {
                LEFT(18, 239, 204, MUTED, "热点剩余 %u 秒", view->backup_seconds);
            } else {
                LEFT(18, 239, 204, MUTED, "正在结束传输");
            }
        }
        footer(view->phone_clock ? "中键手动校时" : NULL);
        return;
    case MOVEMENT_BACKUP_CONFIRM:
        CENTER(18, status_y, 204, MUTED, "请在手机网页确认");
        break;
    case MOVEMENT_BACKUP_SAVED:
        CENTER(18, status_y, 204, ACCENT, "已合并 %u 笔", view->backup_count);
        break;
    case MOVEMENT_BACKUP_CLOSING:
        CENTER(18, 108, 204, MUTED, "正在关闭热点");
        return;
    case MOVEMENT_BACKUP_SAVING:
        CENTER(18, status_y, 204, MUTED, "正在保存记录");
        break;
    case MOVEMENT_BACKUP_SENT:
        CENTER(18, status_y, 204, ACCENT, "备份已发送");
        break;
    case MOVEMENT_BACKUP_NO_CHANGES:
        CENTER(18, status_y, 204, MUTED, "没有新的记录");
        break;
    case MOVEMENT_BACKUP_FULL:
        CENTER(18, status_y, 204, ACCENT, "空间不足，未导入");
        break;
    case MOVEMENT_BACKUP_FAILED:
        CENTER(18, status_y, 204, ACCENT, !view->store_ready ? "存储异常，请重启" :
               (view->phone_clock ? "校时失败" : "备份操作失败"));
        break;
    case MOVEMENT_BACKUP_CANCELLED:
        break;
    }
    footer(NULL);
}

static void draw_times(const movement_view_t *view)
{
    heading("记录明细", view->battery);
    if (view->selected_day >= 0) {
        movement_date_t date = movement_date_decode(movement_day_range(view->selected_day).start);
        LEFT(16, 65, 91, MUTED, "%d月%d日", date.month, date.day);
    }
    const movement_history_t *history = &view->history;
    tab(109, 63, 37, "全部", view->filter == MOVEMENT_FILTER_ALL);
    tab(148, 63, 37, "胎动", view->filter == MOVEMENT_FILTER_FETAL);
    tab(187, 63, 37, "宫缩", view->filter == MOVEMENT_FILTER_CONTRACTION);
    if (!history->count) {
        CENTER(16, 132, 208, MUTED, "%s", view->store_ready ? "暂无记录" : "存储异常，请重启");
    }
    for (unsigned i = 0; i < history->count; ++i) {
        movement_record_t record = history->records[i];
        movement_kind_t kind = movement_record_kind(record);
        movement_date_t date = movement_date_decode(record.stamp);
        int y = 99 + 31 * (int)i;
        if (view->history_selected == (int)(history->page * MOVEMENT_HISTORY_ROWS + i)) {
            box(16, y - 1, 208, 26, 6, kind == MOVEMENT_FETAL ? ROSE : LILAC);
        }
        box(16, y + 26, 208, 1, 0, GRID);
        int time_y = y + 2 + (movement_font_16.line_height - lv_font_montserrat_12.line_height) / 2;
        if ((int)(record.stamp / MOVEMENT_DAY) == view->selected_day) {
            label(18, time_y, 55, LV_TEXT_ALIGN_LEFT, &lv_font_montserrat_12, INK,
                  "%02d:%02d:%02d", date.hour, date.minute, date.second);
        } else {
            label(18, time_y, 55, LV_TEXT_ALIGN_LEFT, &lv_font_montserrat_12, INK,
                  "%02d/%02d %02d:%02d", date.month, date.day, date.hour, date.minute);
        }
        unsigned bpm = movement_record_heart(record).automatic_bpm;
        LEFT(75, y + 2, 34, kind_color(kind), "%s", bpm ? "自动" : record_names[kind]);
        LEFT(109, y + 2, 69, MUTED, "第%u次", history->ordinal[i]);
        if (bpm) {
            label(178, time_y, 46, LV_TEXT_ALIGN_RIGHT, &lv_font_montserrat_12, ACCENT, "%u BPM", bpm);
        } else if (movement_record_is_timed(record)) {
            char elapsed[20];
            uint16_t seconds = movement_record_duration(record);
            format_duration(elapsed, sizeof(elapsed), seconds, seconds == MOVEMENT_DURATION_LIMIT);
            if (seconds < 60) {
                RIGHT(187, y + 2, 37, MUTED, "%s", elapsed);
            } else {
                label(178, time_y, 46, LV_TEXT_ALIGN_RIGHT, &lv_font_montserrat_12, MUTED, "%s", elapsed);
            }
        } else if (record.flags & MOVEMENT_RECORD_STRONG) {
            RIGHT(191, y + 2, 33, MUTED, "较强");
        }
    }
    const char *message = status(view);
    footer(message ? message : view->history_selected < 0 ? "下键选记录 · OK 筛选" : "上下选择 · OK 操作");
    unsigned pages = (history->total + MOVEMENT_HISTORY_ROWS - 1) / MOVEMENT_HISTORY_ROWS;
    if (pages > 1) {
        CENTER(16, 296, 208, MUTED, "%u/%u 页", history->page + 1, pages);
    }
}

static void draw_menu(const movement_view_t *view)
{
    static const char *const options[MOVEMENT_MENU_ITEM_COUNT] = {
        [MOVEMENT_MENU_UNDO] = "撤销上次记录",
        [MOVEMENT_MENU_TODAY] = "今日统计",
        [MOVEMENT_MENU_WEEK] = "7日趋势",
        [MOVEMENT_MENU_BACKUP] = "数据管理",
        [MOVEMENT_MENU_HEART_CHECK] = "胎心监测（实验）",
        [MOVEMENT_MENU_SETTINGS] = "设置",
    };
    heading("菜单", view->battery);
    for (int item = 0; item < MOVEMENT_MENU_ITEM_COUNT; ++item) {
        int y = 64 + 30 * item;
        bool selected = view->menu_item == (movement_menu_item_t)item;
        box(16, y, 208, 28, 7, selected ? ROSE : SHEET);
        LEFT(27, y + 4, 182, selected ? ACCENT : INK, "%s", options[item]);
    }
    const char *message = status(view);
    if (message) {
        CENTER(16, 244, 208, ACCENT, "%s", message);
    }
    footer("上下选择 · OK 确认");
}

static void draw_heart_guide(const movement_view_t *view)
{
    heading("胎心监测", view->battery);
    LEFT(18, 62, 204, ACCENT, "实验功能 仅供研究");
    box(16, 94, 208, 110, 9, SHEET);
    CENTER(24, 107, 192, MUTED, "在安静环境下");
    CENTER(24, 130, 192, INK, "将设备的麦克风一侧");
    label(24, 156, 192, LV_TEXT_ALIGN_CENTER, &movement_font_24, INK, "贴紧腹部");
    action("按 OK 进入", true, false);
    bottom_hint(298, NULL, MUTED);
}

static const char *heart_status(const movement_view_t *view)
{
    if (view->heart == MOVEMENT_HEART_MOVEMENT_SAVE_FAILED) {
        return "保存失败";
    }
    if (view->heart == MOVEMENT_HEART_CLEAR_FAILED) {
        return "清空失败";
    }
    if (view->heart == MOVEMENT_HEART_CLEARED) {
        return "已清空监测记录";
    }
    if (!view->store_ready) {
        return "存储异常";
    }
    if (view->heart == MOVEMENT_HEART_STORAGE_FULL) {
        return "空间不足";
    }
    if (!view->clock_ready) {
        return "待校时";
    }
    if (view->heart_paused) {
        return "已暂停";
    }
    switch (view->heart) {
    case MOVEMENT_HEART_LISTENING: return "监测中";
    case MOVEMENT_HEART_SAVED: return "已保存估计";
    case MOVEMENT_HEART_MIC_ERROR: return "麦克风异常";
    case MOVEMENT_HEART_STOPPED: return "已停止";
    case MOVEMENT_HEART_FINISHED: return "监测已结束";
    case MOVEMENT_HEART_READY: return "待采样";
    case MOVEMENT_HEART_LOW_SIGNAL: return "本分钟无效";
    case MOVEMENT_HEART_CLEARED:
    case MOVEMENT_HEART_CLEAR_FAILED:
    case MOVEMENT_HEART_MOVEMENT_SAVED:
    case MOVEMENT_HEART_MOVEMENT_SAVE_FAILED:
    case MOVEMENT_HEART_STORAGE_FULL: break;
    }
    return "";
}

static void draw_heart_check(const movement_view_t *view)
{
    enum { status_y = 64, meter_y = status_y + 35 };
    const movement_heart_diagnostics_t *meter = &view->heart_diagnostics;
    bool monitoring = movement_heart_running(view);
    heading("胎心监测", view->battery);

    box(16, status_y, 208, 31, 9, ROSE);
    if (view->heart == MOVEMENT_HEART_MOVEMENT_SAVED) {
        LEFT(26, status_y + 5, 117, ACCENT, "已保存 %u 次", view->heart_movement_saved);
    } else if (view->heart == MOVEMENT_HEART_SAVED && view->heart_total) {
        LEFT(26, status_y + 5, 117, ACCENT, "已记录第%u次", view->heart_total);
    } else {
        LEFT(26, status_y + 5, 117, ACCENT, "%s", heart_status(view));
    }
    unsigned remaining = view->heart_seconds_left;
    if (!remaining && view->heart == MOVEMENT_HEART_READY) {
        remaining = MOVEMENT_HEART_SESSION_MINUTES * 60;
    }
    label(144, status_y, 70, LV_TEXT_ALIGN_RIGHT, &movement_font_24, INK,
          "%02u:%02u", remaining / 60, remaining % 60);

    if (monitoring) {
        box(16, meter_y, 208, 60, 9, SHEET);
        if (meter->seconds) {
            LEFT(26, meter_y, 104, meter->clipped_samples ? ACCENT : INK, "峰值 %u", (unsigned)meter->input_peak);
            LEFT(132, meter_y, 86, INK, "频带 %u", (unsigned)meter->band_mean);
        } else {
            LEFT(26, meter_y, 104, MUTED, "峰值 --");
            LEFT(132, meter_y, 86, MUTED, "频带 --");
        }
        if (meter->candidate_bpm) {
            LEFT(26, meter_y + 20, 104, INK, "候选 %u BPM", (unsigned)meter->candidate_bpm);
        } else {
            LEFT(26, meter_y + 20, 104, MUTED, "候选 --");
        }
        unsigned required = meter->stable_bpm && meter->agreeing_windows == MOVEMENT_HEART_REQUIRED_CLEAR_WINDOWS
            ? MOVEMENT_HEART_REQUIRED_CLEAR_WINDOWS : MOVEMENT_HEART_REQUIRED_WINDOWS;
        LEFT(132, meter_y + 20, 86, INK, "稳定 %u/%u", (unsigned)meter->agreeing_windows, required);
        LEFT(26, meter_y + 40, 104, meter->clipped_samples ? ACCENT : MUTED, "削波 %u", (unsigned)meter->clipped_samples);
        if (meter->inferred_beats) {
            LEFT(132, meter_y + 40, 86, INK, "补拍 %u", (unsigned)meter->inferred_beats);
        } else {
            LEFT(132, meter_y + 40, 86, INK, "双音 %u/%u", (unsigned)meter->paired_windows,
                 (unsigned)MOVEMENT_HEART_REQUIRED_PAIRS);
        }
    }

    const char *start = monitoring ? "暂停监测" : (view->heart_paused ? "继续监测" :
                        (view->clock_ready ? "开始监测" : "校准设备时间"));
    const char *const names[] = {[MOVEMENT_HEART_START] = start, [MOVEMENT_HEART_STOP] = "停止监测",
                                 [MOVEMENT_HEART_SHOW_TREND] = "胎心趋势",
                                 [MOVEMENT_HEART_SHOW_WAVEFORM] = "信号波形",
                                 [MOVEMENT_HEART_SAVE_MOVEMENT] = "保存自动胎动",
                                 [MOVEMENT_HEART_SHOW_SETTINGS] = "胎心设置"};
    int y = monitoring ? meter_y + 63 : status_y + 47;
    for (int i = 0; i < MOVEMENT_HEART_ACTION_COUNT; ++i) {
        if (!movement_heart_action_visible(view, i)) {
            continue;
        }
        bool enabled = view->store_ready || i == MOVEMENT_HEART_STOP ||
                       (i == MOVEMENT_HEART_START && monitoring) ||
                       i == MOVEMENT_HEART_SHOW_TREND || i == MOVEMENT_HEART_SHOW_WAVEFORM;
        if (i == MOVEMENT_HEART_SAVE_MOVEMENT && !view->heart_pending) {
            enabled = false;
        }
        bool selected = i == (int)view->heart_selected;
        box(16, y, 208, 22, 7, selected && enabled ? INK : SHEET);
        uint32_t color = enabled ? (selected ? SHEET : INK) : MUTED;
        LEFT(26, y + 1, 187, color, "%s", names[i]);
        if (i == MOVEMENT_HEART_SHOW_TREND) {
            RIGHT(112, y + 1, 102, color, "%u 次", view->heart_total);
        } else if (i == MOVEMENT_HEART_SHOW_WAVEFORM) {
            RIGHT(112, y + 1, 102, color, "%u 次", meter->analyzed_windows);
        } else if (i == MOVEMENT_HEART_SAVE_MOVEMENT) {
            RIGHT(112, y + 1, 102, color, "%u 次", view->heart_pending);
        }
        y += monitoring ? 23 : 25;
    }
    bottom_hint(298, "上下选择 中键执行", INK);
}

static void heart_history_footer(const movement_view_t *view, unsigned rows)
{
    bool pages = view->heart_total > rows;
    bool preview = view->page == MOVEMENT_HEART_REVIEW;
    bool trend = view->page == MOVEMENT_HEART_TREND;
    if (pages) {
        CENTER(18, 246, 204, MUTED, preview || trend ? "第 %u / %u 页 上下翻页" : "第 %u / %u 页",
               view->heart_offset / rows + 1, (view->heart_total + rows - 1) / rows);
    }
    if (preview) {
        if (view->heart_saving) {
            CENTER(18, 275, 204, ACCENT, "保存中");
        } else {
            footer("中键确认保存");
        }
    } else if (trend) {
        footer("中键胎心记录");
    } else {
        footer(pages ? "上下键翻页" : NULL);
    }
}

static const char *heart_record_status(movement_heart_record_t record)
{
    if (record.suspected_movement) {
        return "胎动";
    }
    switch (record.heart_quality) {
    case MOVEMENT_HEART_QUALITY_MEASURED: return "整拍";
    case MOVEMENT_HEART_QUALITY_INFERRED: return "补拍";
    case MOVEMENT_HEART_QUALITY_MISSING: return "无效";
    case MOVEMENT_HEART_QUALITY_ESTIMATED: return "预估";
    case MOVEMENT_HEART_QUALITY_UNSPECIFIED: return "--";
    }
    return "--";
}

static void draw_heart_history(const movement_view_t *view)
{
    bool preview = view->page == MOVEMENT_HEART_REVIEW;
    heading(preview ? "胎动预览" : "胎心记录", view->battery);
    LEFT(18, 62, 204, MUTED, preview ? "待保存 %u 次" : "实验估计  共 %u 次", view->heart_total);
    if (view->heart_count) {
        LEFT(20, 83, 36, MUTED, "次数");
        LEFT(57, 83, 93, MUTED, "记录时间");
        RIGHT(150, 83, 35, MUTED, "BPM");
        CENTER(188, 83, 32, MUTED, "状态");
    }
    for (unsigned i = 0; i < view->heart_count; ++i) {
        movement_record_t record = view->heart_history[i];
        movement_date_t time = movement_date_decode(record.stamp);
        movement_heart_record_t heart = movement_record_heart(record);
        unsigned ordinal = view->heart_total - view->heart_offset - i;
        int y = 105 + 23 * (int)i;
        box(16, y, 208, 22, 5, i % 2 ? ROSE : SHEET);
        label(20, y + 4, 36, LV_TEXT_ALIGN_LEFT, &lv_font_montserrat_12, INK, "#%u", ordinal);
        label(57, y + 4, 99, LV_TEXT_ALIGN_LEFT, &lv_font_montserrat_12, INK,
              "%02d-%02d-%02d %02d:%02d:%02d", time.year % 100, time.month, time.day,
              time.hour, time.minute, time.second);
        if (heart.automatic_bpm) {
            RIGHT(156, y + 1, 29, ACCENT, "%u", (unsigned)heart.automatic_bpm);
        } else {
            RIGHT(156, y + 1, 29, MUTED, "--");
        }
        if (heart.suspected_movement) {
            box(186, y + 1, 36, 20, 5, ACCENT);
        }
        bool highlight_quality = heart.heart_quality == MOVEMENT_HEART_QUALITY_INFERRED ||
                                 heart.heart_quality == MOVEMENT_HEART_QUALITY_ESTIMATED;
        uint32_t status_color = heart.suspected_movement ? SHEET : (highlight_quality ? ACCENT : MUTED);
        CENTER(188, y + 1, 32, status_color, "%s", heart_record_status(heart));
    }
    if (!view->heart_count) {
        CENTER(18, 148, 204, MUTED, "%s", preview ? "暂无待保存胎动" : "暂无胎心记录");
    }
    heart_history_footer(view, MOVEMENT_HEART_HISTORY_ROWS);
}

static void draw_heart_trend_lines(unsigned count)
{
    unsigned first = 0, used = 0;
    for (unsigned end = 0; end <= count; ++end) {
        if (end < count && s_heart_trend_points[end].y >= 0) {
            continue;
        }
        if (end >= first + 2) {
            lv_obj_t **line = &s_heart_trend_lines[used++];
            if (!*line) {
                *line = lv_line_create(s_background);
                plain(*line);
                lv_obj_set_size(*line, 240, 231);
                lv_obj_set_style_line_width(*line, 2, 0);
            }
            lv_obj_set_style_line_color(*line, lv_color_hex(ACCENT), 0);
            lv_line_set_points(*line, s_heart_trend_points + first, end - first);
            lv_obj_remove_flag(*line, LV_OBJ_FLAG_HIDDEN);
        }
        first = end + 1;
    }
    for (; used < sizeof(s_heart_trend_lines) / sizeof(*s_heart_trend_lines) && s_heart_trend_lines[used]; ++used) {
        lv_obj_add_flag(s_heart_trend_lines[used], LV_OBJ_FLAG_HIDDEN);
    }
}

static void draw_heart_trend(const movement_view_t *view)
{
    enum { left = 56, right = 207, top = 105, bottom = 202 };
    heading("胎心趋势", view->battery);
    LEFT(18, 62, 109, ACCENT, "估计 BPM");
    box(127, 69, 8, 8, 4, INK);
    LEFT(141, 62, 81, MUTED, "疑似胎动");
    unsigned count = view->heart_count;
    if (!count) {
        draw_heart_trend_lines(0);
        CENTER(18, 148, 204, MUTED, "暂无胎心记录");
        footer("中键胎心记录");
        return;
    }

    unsigned minimum = MOVEMENT_HEART_MAX_BPM, maximum = 0;
    for (unsigned i = 0; i < count; ++i) {
        unsigned bpm = movement_record_heart(view->heart_history[i]).automatic_bpm;
        if (bpm) {
            minimum = bpm < minimum ? bpm : minimum;
            maximum = bpm > maximum ? bpm : maximum;
        }
    }
    box(16, 87, 208, 151, 9, SHEET);
    if (maximum) {
        // Round outward to keep both the highest and lowest sample inside the plot.
        unsigned low = (minimum - 1) / 10 * 10;
        unsigned high = (maximum + 10) / 10 * 10;
        int middle = top + (bottom - top + 1) / 2;
        box(left, top, right - left + 1, 1, 0, GRID);
        box(left, middle, right - left + 1, 1, 0, GRID);
        box(left, bottom, right - left + 1, 1, 0, GRID);
        RIGHT(19, top - 10, 31, MUTED, "%u", high);
        RIGHT(19, middle - 10, 31, MUTED, "%u", (high + low) / 2);
        RIGHT(19, bottom - 10, 31, MUTED, "%u", low);
        for (unsigned i = 0; i < count; ++i) {
            movement_heart_record_t entry = movement_record_heart(view->heart_history[count - 1 - i]);
            if (!entry.automatic_bpm) {
                // Keep the minute's place on the x-axis and break the line at its missing value.
                s_heart_trend_points[i].y = -1;
                continue;
            }
            int x = count == 1 ? (left + right) / 2 : left + (right - left) * i / (count - 1);
            int y = bottom - (bottom - top) * (entry.automatic_bpm - low) / (high - low);
            s_heart_trend_points[i] = (lv_point_precise_t){x, y};
            int radius = entry.suspected_movement ? 4 : 2;
            box(x - radius, y - radius, 2 * radius + 1, 2 * radius + 1, radius + 1,
                entry.suspected_movement ? INK : ACCENT);
        }
        draw_heart_trend_lines(count);
    } else {
        draw_heart_trend_lines(0);
        CENTER(18, 146, 204, MUTED, "本页胎心记录均无效");
    }
    if (count > 1) {
        LEFT(left - 7, 212, 68, MUTED, "#%u", view->heart_total - view->heart_offset - count + 1);
        RIGHT(right - 62, 212, 68, MUTED, "#%u", view->heart_total - view->heart_offset);
    } else {
        CENTER(90, 212, 82, MUTED, "#%u", view->heart_total - view->heart_offset);
    }
    heart_history_footer(view, MOVEMENT_HEART_TREND_POINTS);
}

static void draw_wave_band(const movement_heart_waveform_t *waveform, bool low_band, int y,
                           bool waveform_changed)
{
    enum { left = 26, right = 214, plot_height = 50, point_count = MOVEMENT_HEART_WAVEFORM_POINTS };
    unsigned count = waveform->count;
    unsigned peak = 0;
    lv_point_precise_t *points = s_heart_wave_points[low_band];
    for (unsigned i = 0; i < count; ++i) {
        unsigned level = low_band ? waveform->points[i].low_band : waveform->points[i].heart_band;
        peak = level > peak ? level : peak;
    }

    int bottom = y + 82;
    box(16, y, 208, 93, 9, SHEET);
    LEFT(left, y + 4, 104, INK, "%s", low_band ? "低频波动" : "心音强度");
    RIGHT(132, y + 4, 82, MUTED, "峰值 %u", peak);
    box(left, bottom - plot_height / 2, right - left + 1, 1, 0, GRID);
    box(left, bottom, right - left + 1, 1, 0, GRID);

    lv_obj_t **line = &s_heart_wave_lines[low_band];
    bool redraw_line = waveform_changed || !*line;
    if (!*line) {
        *line = lv_line_create(s_background);
        plain(*line);
        lv_obj_set_pos(*line, left, bottom - plot_height);
        lv_obj_set_size(*line, right - left + 1, plot_height + 1);
        lv_obj_set_style_line_width(*line, 1, 0);
    }
    if (redraw_line) {
        unsigned scale = peak > 32 ? peak : 32;
        for (unsigned i = 0; i < count; ++i) {
            unsigned level = low_band ? waveform->points[i].low_band : waveform->points[i].heart_band;
            points[i].x = (right - left) * (point_count - count + i) / (point_count - 1);
            points[i].y = plot_height - plot_height * level / scale;
        }
        lv_line_set_points(*line, points, count);
    }
    lv_color_t color = lv_color_hex(low_band ? REFERENCE_LINE : ACCENT);
    if (!lv_color_eq(lv_obj_get_style_line_color(*line, LV_PART_MAIN), color)) {
        lv_obj_set_style_line_color(*line, color, 0);
    }
    lv_obj_remove_flag(*line, LV_OBJ_FLAG_HIDDEN);
}

static void draw_heart_waveform(const movement_view_t *view)
{
    static uint32_t last_revision;
    bool waveform_changed = view->heart_waveform_revision != last_revision;
    last_revision = view->heart_waveform_revision;
    heading("信号波形", view->battery);
    LEFT(18, 62, 90, ACCENT, "最近 %u 秒", MOVEMENT_HEART_WAVEFORM_SECONDS);
    if (view->heart_capturing && view->heart_diagnostics.stable_bpm) {
        RIGHT(112, 62, 110, INK, "%u BPM", (unsigned)view->heart_diagnostics.stable_bpm);
    } else {
        RIGHT(112, 62, 110, MUTED, "%s", heart_status(view));
    }
    if (!view->heart_waveform.count) {
        for (unsigned band = 0; band < 2; ++band) {
            if (s_heart_wave_lines[band]) {
                lv_obj_add_flag(s_heart_wave_lines[band], LV_OBJ_FLAG_HIDDEN);
            }
        }
        CENTER(18, 142, 204, MUTED, "暂无采样");
    } else {
        draw_wave_band(&view->heart_waveform, false, 85, waveform_changed);
        draw_wave_band(&view->heart_waveform, true, 181, waveform_changed);
        LEFT(26, 274, 57, MUTED, "-%u 秒", MOVEMENT_HEART_WAVEFORM_SECONDS);
        CENTER(84, 274, 72, MUTED, "-%u 秒", MOVEMENT_HEART_WAVEFORM_SECONDS / 2);
        RIGHT(158, 274, 56, MUTED, "0 秒");
    }
    CENTER(18, 298, 204, INK, "长按 OK 返回");
}

static void editable_value_row(int y, int height, const char *name, const char *value, bool selected, bool editing)
{
    int text_y = y + (height - movement_font_16.line_height) / 2;
    box(16, y, 208, height, 8, selected ? ROSE : SHEET);
    if (editing) {
        box(139, text_y, 76, 21, 5, INK);
    }
    LEFT(28, text_y, 106, selected ? ACCENT : INK, "%s", name);
    RIGHT(144, text_y, 65, editing ? SHEET : (selected ? ACCENT : MUTED), "%s", value);
}

static void draw_settings(const movement_view_t *view)
{
    static const char *const names[] = {
        [MOVEMENT_SETTING_CLOCK] = "校时",
        [MOVEMENT_SETTING_THEME] = "主题",
        [MOVEMENT_SETTING_VOLUME] = "记录提示音",
        [MOVEMENT_SETTING_BRIGHTNESS] = "屏幕亮度",
        [MOVEMENT_SETTING_RECORD_GUARD] = "防误记录",
        [MOVEMENT_SETTING_HOURLY_REFERENCE] = "每小时参考",
        [MOVEMENT_SETTING_DAILY_REFERENCE] = "每日参考",
        [MOVEMENT_SETTING_SAVE] = "保存设置",
        [MOVEMENT_SETTING_CLEAR] = "清空记录",
    };
    enum { row_top = 55, row_step = 23, row_height = 22 };
    const movement_settings_editor_t *editor = &view->setting_editor;
    const movement_settings_t *draft = &view->settings_draft;
    char volume[5], brightness[5];
    char hourly[sizeof("65535 次")], daily[sizeof("65535 次")];
    snprintf(volume, sizeof(volume), "%u%%", (unsigned)draft->volume);
    snprintf(brightness, sizeof(brightness), "%u%%", (unsigned)draft->brightness);
    snprintf(hourly, sizeof(hourly), "%u 次", (unsigned)draft->hourly_reference);
    snprintf(daily, sizeof(daily), "%u 次", (unsigned)draft->daily_reference);
    const char *values[] = {
        [MOVEMENT_SETTING_CLOCK] = ">",
        [MOVEMENT_SETTING_THEME] = draft->theme == MOVEMENT_THEME_DARK ? "暗黑" : "粉亮",
        [MOVEMENT_SETTING_VOLUME] = draft->volume ? volume : "静音",
        [MOVEMENT_SETTING_BRIGHTNESS] = brightness,
        [MOVEMENT_SETTING_RECORD_GUARD] = draft->record_guard_disabled ? "关闭" : "1 分钟",
        [MOVEMENT_SETTING_HOURLY_REFERENCE] = draft->hourly_reference ? hourly : "关闭",
        [MOVEMENT_SETTING_DAILY_REFERENCE] = draft->daily_reference ? daily : "关闭",
        [MOVEMENT_SETTING_SAVE] = ">",
        [MOVEMENT_SETTING_CLEAR] = "",
    };
    heading("设置", view->battery);
    for (unsigned field = 0; field < sizeof(names) / sizeof(names[0]); ++field) {
        bool selected = editor->field == (movement_setting_field_t)field;
        editable_value_row(row_top + row_step * (int)field, row_height, names[field], values[field],
                           selected, selected && editor->editing);
    }

    const char *message = status(view);
    CENTER(16, 263, 208, message ? ACCENT : MUTED, "%s", message ? message : "长按返回可取消");
    box(16, 284, 208, 1, 0, GRID);
    const char *hint = editor->editing ? "上下调整 · OK 完成" : "上下选择 · OK 操作";
    if (editor->editing &&
        (editor->field == MOVEMENT_SETTING_HOURLY_REFERENCE || editor->field == MOVEMENT_SETTING_DAILY_REFERENCE)) {
        hint = "上下±1 长按±10 · OK 完成";
    }
    bottom_hint(290, hint, INK);
}

static void settings_save_row(int y, int height, bool selected)
{
    box(16, y, 208, height, 8, selected ? INK : SHEET);
    CENTER(18, y + (height - movement_font_16.line_height) / 2, 204, selected ? SHEET : MUTED, "保存设置");
}

static void settings_clear_row(int y, int height, bool selected)
{
    box(16, y, 208, height, 8, selected ? ROSE : SHEET);
    CENTER(18, y + (height - movement_font_16.line_height) / 2, 204, selected ? ACCENT : MUTED, "清空记录");
}

static void draw_heart_settings(const movement_view_t *view)
{
    enum { row_height = 34 };
    const movement_settings_editor_t *editor = &view->setting_editor;
    bool rate_selected = editor->field == MOVEMENT_SETTING_HEART_ANALYSIS_RATE;
    bool threshold_selected = editor->field == MOVEMENT_SETTING_HEART_MOVEMENT_MIN_BPM;
    bool coverage_selected = editor->field == MOVEMENT_SETTING_HEART_MIN_COVERAGE;
    bool ready_to_save = editor->field == MOVEMENT_SETTING_HEART_SAVE;
    bool ready_to_clear = editor->field == MOVEMENT_SETTING_HEART_CLEAR;
    char rate[sizeof("255 次")], threshold[sizeof("255")], coverage[sizeof("255 秒")];
    snprintf(rate, sizeof(rate), "%u 次", (unsigned)view->settings_draft.heart_analysis_rate);
    snprintf(threshold, sizeof(threshold), "%u", (unsigned)view->settings_draft.heart_movement_min_bpm);
    snprintf(coverage, sizeof(coverage), "%u 秒", (unsigned)view->settings_draft.heart_min_coverage_seconds);
    heading("胎心设置", view->battery);
    editable_value_row(74, row_height, "每秒分析次数", rate, rate_selected, rate_selected && editor->editing);
    editable_value_row(112, row_height, "胎动最低 BPM", view->settings_draft.heart_movement_min_bpm ? threshold : "关闭",
                       threshold_selected, threshold_selected && editor->editing);
    editable_value_row(150, row_height, "可信节拍时长", coverage, coverage_selected, coverage_selected && editor->editing);
    settings_save_row(198, row_height, ready_to_save);
    settings_clear_row(236, row_height, ready_to_clear);

    const char *hint = "上下选择 中键进入";
    if (!view->store_ready) {
        hint = view->heart == MOVEMENT_HEART_CLEAR_FAILED ? "清空失败" : status(view);
    } else if (editor->editing) {
        hint = threshold_selected || coverage_selected ? "上下±1 长按±10 中键确认" : "上下调整 中键确认";
    } else if (ready_to_save) {
        hint = view->notice == MOVEMENT_NOTICE_SETTINGS_SAVE_FAILED ? "保存失败，按中键重试" : "上下选择 中键保存";
    } else if (ready_to_clear && view->notice == MOVEMENT_NOTICE_CLEARED) {
        hint = "已清空监测记录";
    }
    footer(hint);
}

static void draw_confirmation_choices(bool cancel_selected, const char *cancel, const char *confirm)
{
    box(16, 185, 208, 34, 8, cancel_selected ? INK : SHEET);
    CENTER(18, 192, 204, cancel_selected ? SHEET : INK, "%s", cancel);
    box(16, 226, 208, 34, 8, cancel_selected ? SHEET : ROSE);
    CENTER(18, 233, 204, cancel_selected ? MUTED : ACCENT, "%s", confirm);
    footer("上下选择 中键确认");
}

static void draw_heart_exit(const movement_view_t *view)
{
    heading("胎心监测", view->battery);
    box(16, 88, 208, 84, 10, ROSE);
    if (view->heart_exit == MOVEMENT_HEART_EXIT_CLEARING) {
        CENTER(18, 111, 204, ACCENT, "正在清空监测数据");
        return;
    }
    if (view->heart_exit == MOVEMENT_HEART_EXIT_FAILED) {
        CENTER(18, 101, 204, ACCENT, "清空失败");
        CENTER(18, 135, 204, MUTED, "监测已停止");
        footer("中键返回");
        return;
    }
    CENTER(18, 101, 204, INK, "退出将清空监测数据");
    CENTER(18, 135, 204, MUTED, "记录明细将保留");
    draw_confirmation_choices(view->heart_exit == MOVEMENT_HEART_EXIT_CANCEL, "继续监测", "清空并退出");
}

static void draw_clear_records(const movement_view_t *view)
{
    bool heart = view->page == MOVEMENT_HEART_CLEAR;
    heading("清空记录", view->battery);
    box(16, 88, 208, 84, 10, ROSE);
    if (view->clear == MOVEMENT_CLEAR_RUNNING) {
        if (heart) {
            CENTER(18, 111, 204, ACCENT, "正在清空监测数据");
        } else {
            CENTER(18, 111, 204, ACCENT, "正在清空 %u 笔记录", view->clear_count);
        }
        return;
    }

    if (heart) {
        CENTER(18, 101, 204, INK, "清空胎心监测数据？");
        CENTER(18, 135, 204, ACCENT, "保留记录明细");
    } else {
        CENTER(18, 101, 204, INK, "清空全部 %u 笔记录？", view->clear_count);
        CENTER(18, 135, 204, ACCENT, "删除后无法撤销");
    }
    draw_confirmation_choices(view->clear == MOVEMENT_CLEAR_CANCEL, "取消", "确认清空");
}

static void draw_clock(const movement_view_t *view)
{
    enum { row_height = 26 };
    static const char *const fields[] = {"年", "月", "日", "小时", "分钟", "秒"};
    const movement_clock_editor_t *editor = &view->clock_editor;
    const movement_date_t *date = &editor->date;
    int values[] = {date->year, date->month, date->day, date->hour, date->minute, date->second};
    unsigned field_count = editor->show_seconds ? MOVEMENT_CONFIRM_TIME : MOVEMENT_SECONDS;
    int row_top = editor->show_seconds ? 64 : 86;
    int row_step = editor->show_seconds ? 28 : 30;
    heading(editor->show_seconds ? (movement_record_is_timed(view->selected_record) ? "修改开始" : "修改时间") :
            "校准时间", view->battery);
    if (view->record_saving) {
        CENTER(18, 142, 204, ACCENT, "保存中");
        return;
    }
    if (!editor->show_seconds) {
        LEFT(18, 58, 204, MUTED, "请对照当前本地时间");
    }
    for (unsigned i = 0; i < field_count; ++i) {
        char value[12];
        snprintf(value, sizeof(value), "%02d", values[i]);
        bool selected = (unsigned)editor->field == i;
        editable_value_row(row_top + row_step * (int)i, row_height, fields[i], value,
                           selected, selected && editor->editing);
    }
    int save_y = row_top + row_step * (int)field_count;
    bool ready_to_save = editor->field == MOVEMENT_CONFIRM_TIME;
    box(16, save_y, 208, row_height, 8, ready_to_save ? INK : SHEET);
    CENTER(18, save_y + 3, 204, ready_to_save ? SHEET : MUTED, "保存时间");

    const char *hint = "上下选择 中键进入";
    if (editor->editing) {
        hint = "上下调整 中键确认";
    } else if (ready_to_save) {
        hint = "上下选择 中键保存";
    }
    footer(hint);
}

static void draw_timed_record(movement_record_t record, int y)
{
    char elapsed[20];
    uint16_t seconds = movement_record_duration(record);
    bool limited = seconds == MOVEMENT_DURATION_LIMIT;
    format_duration(elapsed, sizeof(elapsed), seconds, limited);
    movement_kind_t kind = movement_record_kind(record);
    CENTER(18, y, 204, kind_color(kind), "%s · 时长 %s", record_names[kind], elapsed);
    movement_date_t start = movement_date_decode(record.stamp);
    CENTER(18, y + 25, 204, INK, "开始 %04d-%02d-%02d %02d:%02d:%02d",
           start.year, start.month, start.day, start.hour, start.minute, start.second);
    if (limited) {
        CENTER(18, y + 50, 204, MUTED, "结束 --");
    } else {
        movement_date_t end = movement_date_decode(record.stamp + seconds);
        CENTER(18, y + 50, 204, INK, "结束 %04d-%02d-%02d %02d:%02d:%02d",
               end.year, end.month, end.day, end.hour, end.minute, end.second);
    }
}

static void draw_detail_options(const movement_view_t *view)
{
    bool deleting = view->page == MOVEMENT_RECORD_DELETE;
    heading(deleting ? "删除记录" : "记录操作", view->battery);
    if (view->record_saving) {
        CENTER(18, 142, 204, ACCENT, "保存中");
        return;
    }
    movement_record_t record = view->selected_record;
    movement_date_t time = movement_date_decode(record.stamp);
    unsigned bpm = movement_record_heart(record).automatic_bpm;
    box(16, 72, 208, 91, 9, SHEET);
    if (movement_record_is_timed(record)) {
        draw_timed_record(record, 80);
    } else {
        CENTER(18, 81, 204, INK, "%04d-%02d-%02d %02d:%02d:%02d",
               time.year, time.month, time.day, time.hour, time.minute, time.second);
        if (bpm) {
            CENTER(18, 116, 204, ACCENT, "自动估计 %u BPM", bpm);
        } else {
            CENTER(18, 116, 204, kind_color(movement_record_kind(record)), "%s%s",
                   record_names[movement_record_kind(record)], record.flags & MOVEMENT_RECORD_STRONG ? " · 较强" : "");
        }
    }
    if (deleting) {
        draw_confirmation_choices(view->clear == MOVEMENT_CLEAR_CANCEL, "取消", "确认删除");
    } else {
        draw_confirmation_choices(!view->record_delete_selected,
                                  movement_record_is_timed(record) ? "修改开始" : "修改时间", "删除记录");
    }
}

static void draw_undo(const movement_view_t *view)
{
    heading("撤销记录", view->battery);
    movement_date_t date = movement_date_decode(view->latest.stamp);
    movement_kind_t kind = movement_record_kind(view->latest);
    uint32_t color = kind_color(kind);
    box(16, 83, 208, 131, 12, kind == MOVEMENT_FETAL ? ROSE : LILAC);
    CENTER(18, 96, 204, INK, "删除最近记录？");
    if (movement_record_is_timed(view->latest)) {
        draw_timed_record(view->latest, 124);
        action("中键确认撤销", view->store_ready, true);
        return;
    }
    if (movement_record_is_heart(view->latest)) {
        CENTER(18, 124, 204, color, "自动估计 %u BPM", (unsigned)movement_record_heart(view->latest).automatic_bpm);
    } else {
        CENTER(18, 124, 204, color, "%s%s", record_names[kind],
               view->latest.flags & MOVEMENT_RECORD_STRONG ? " · 较强" : "");
    }
    CENTER(18, 152, 204, INK, "%04d-%02d-%02d", date.year, date.month, date.day);
    CENTER(18, 180, 204, INK, "%02d:%02d:%02d", date.hour, date.minute, date.second);
    action("中键确认撤销", view->store_ready, true);
}

void movement_ui_draw(const movement_view_t *view)
{
    const movement_palette_t *palette = movement_display_settings(view)->theme == MOVEMENT_THEME_DARK ?
                                        &dark_palette : &pink_palette;
    if (s_palette != palette) {
        s_palette = palette;
        lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(PAPER), 0);
    }
    if (s_last_page != view->page) {
        lv_obj_clean(s_background);
        lv_obj_clean(s_foreground);
        memset(s_boxes, 0, sizeof(s_boxes));
        memset(s_labels, 0, sizeof(s_labels));
        memset(s_heart_trend_lines, 0, sizeof(s_heart_trend_lines));
        memset(s_heart_wave_lines, 0, sizeof(s_heart_wave_lines));
        s_contraction_line = NULL;
        s_forecast_plot = NULL;
        s_last_page = view->page;
    }
    s_box_count = s_label_count = 0;
    s_hour_outline_count = 0;
    if (s_forecast_plot) {
        lv_obj_add_flag(s_forecast_plot, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_contraction_line) {
        lv_obj_add_flag(s_contraction_line, LV_OBJ_FLAG_HIDDEN);
    }
    switch (view->page) {
    case MOVEMENT_HOME: draw_home(view); break;
    case MOVEMENT_WEEK: draw_week(view); break;
    case MOVEMENT_TODAY:
    case MOVEMENT_DAY_CHART: draw_day(view); break;
    case MOVEMENT_TIMES: draw_times(view); break;
    case MOVEMENT_MENU: draw_menu(view); break;
    case MOVEMENT_SETTINGS: draw_settings(view); break;
    case MOVEMENT_CLEAR_RECORDS:
    case MOVEMENT_HEART_CLEAR: draw_clear_records(view); break;
    case MOVEMENT_CLOCK:
    case MOVEMENT_RECORD_TIME: draw_clock(view); break;
    case MOVEMENT_RECORD_ACTIONS:
    case MOVEMENT_RECORD_DELETE: draw_detail_options(view); break;
    case MOVEMENT_UNDO: draw_undo(view); break;
    case MOVEMENT_BACKUP: draw_backup(view); break;
    case MOVEMENT_HEART_GUIDE: draw_heart_guide(view); break;
    case MOVEMENT_HEART_CHECK: draw_heart_check(view); break;
    case MOVEMENT_HEART_HISTORY:
    case MOVEMENT_HEART_REVIEW: draw_heart_history(view); break;
    case MOVEMENT_HEART_TREND: draw_heart_trend(view); break;
    case MOVEMENT_HEART_WAVEFORM: draw_heart_waveform(view); break;
    case MOVEMENT_HEART_EXIT: draw_heart_exit(view); break;
    case MOVEMENT_HEART_SETTINGS: draw_heart_settings(view); break;
    }
    for (unsigned i = s_box_count; i < sizeof(s_boxes) / sizeof(*s_boxes) && s_boxes[i]; ++i) {
        lv_obj_add_flag(s_boxes[i], LV_OBJ_FLAG_HIDDEN);
    }
    for (unsigned i = s_label_count; i < sizeof(s_labels) / sizeof(*s_labels) && s_labels[i]; ++i) {
        lv_obj_add_flag(s_labels[i], LV_OBJ_FLAG_HIDDEN);
    }
}
