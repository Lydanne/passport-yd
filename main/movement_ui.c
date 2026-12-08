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
static lv_obj_t *s_boxes[2 * MOVEMENT_HOURS_PER_DAY + 25];
static lv_obj_t *s_labels[30];
static lv_obj_t *s_contraction_line;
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
    lv_obj_set_pos(*slot, x, y);
    lv_obj_set_size(*slot, w, h);
    lv_obj_set_style_radius(*slot, radius, 0);
    lv_obj_set_style_bg_color(*slot, lv_color_hex(color), 0);
    lv_obj_remove_flag(*slot, LV_OBJ_FLAG_HIDDEN);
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
    lv_obj_set_pos(*slot, x, y);
    lv_obj_set_width(*slot, width);
    lv_obj_set_style_text_font(*slot, font, 0);
    lv_obj_set_style_text_letter_space(*slot, font == &lv_font_montserrat_12 ? -1 : 0, 0);
    lv_obj_set_style_text_color(*slot, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(*slot, alignment, 0);
    if (strcmp(lv_label_get_text(*slot), text) != 0) {
        lv_label_set_text(*slot, text);
    }
    lv_obj_remove_flag(*slot, LV_OBJ_FLAG_HIDDEN);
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
    box(x, 81, 101, 135, 9, kind == MOVEMENT_FETAL ? ROSE : LILAC);
    CENTER(x, 89, 101, color, "%s", record_names[kind]);

    char number[sizeof("4294967295")] = "--";
    if (view->store_ready || view->has_latest) {
        snprintf(number, sizeof(number), "%u", view->home.today[kind]);
    }
    const lv_font_t *digits = view->home.today[kind] < 100 ? &lv_font_montserrat_48 : &movement_font_24;
    metric_value(x, digits == &lv_font_montserrat_48 ? 110 : 124, 101, number, "次", digits, INK);

    unsigned wait = view->record_wait_seconds[kind];
    if (wait) {
        CENTER(x, 166, 101, color, "%u秒后可记", wait);
    } else {
        CENTER(x, 166, 101, INK, "%s", kind == MOVEMENT_FETAL ? "上键记录" : "下键记录");
    }
    if (view->home.has_latest[kind]) {
        movement_record_t record = view->home.latest[kind];
        movement_date_t last = movement_date_decode(record.stamp);
        if (record.flags & MOVEMENT_RECORD_STRONG) {
            CENTER(x, 191, 101, color, "%02d:%02d 较强", last.hour, last.minute);
        } else {
            CENTER(x, 191, 101, MUTED, "最近 %02d:%02d", last.hour, last.minute);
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

    box(16, 225, 208, 27, 7, SHEET);
    LEFT(20, 228, 66, MUTED, "近60分钟");
    CENTER(86, 228, 70, ACCENT, "胎动%u", view->home.recent_hour[MOVEMENT_FETAL]);
    CENTER(156, 228, 68, CONTRACTION, "宫缩%u", view->home.recent_hour[MOVEMENT_CONTRACTION]);
    const char *message = status(view);
    CENTER(16, 266, 208, message ? ACCENT : MUTED, "%s", message ? message : "长按上/下键标记较强");
    CENTER(16, 289, 208, INK, "长按 OK 打开菜单");
}

static void tab(int x, int y, int width, const char *title, bool selected)
{
    box(x, y, width, 23, 6, selected ? ROSE : SHEET);
    CENTER(x, y + 1, width, selected ? ACCENT : MUTED, "%s", title);
}

static void totals(const movement_stats_t *stats)
{
    box(16, 81, 208, 25, 7, SHEET);
    CENTER(16, 83, 104, ACCENT, "胎动 %u 次", stats->total[MOVEMENT_FETAL]);
    box(120, 86, 1, 15, 0, GRID);
    CENTER(121, 83, 103, CONTRACTION, "宫缩 %u 次", stats->total[MOVEMENT_CONTRACTION]);
}

enum { CHART_LEFT = 32, CHART_RIGHT = 222, CHART_TOP = 132, CHART_BOTTOM = 208 };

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
    label(x - 15, 211, 30, LV_TEXT_ALIGN_CENTER, &lv_font_montserrat_12, MUTED, "%s", label_text);
}

static void chart_axes(const movement_view_t *view, bool weekly, unsigned bins, unsigned maximum)
{
    int width = CHART_RIGHT - CHART_LEFT;
    for (unsigned tick = 0; tick <= 3; ++tick) {
        unsigned value = tick * maximum / 3;
        int y = chart_y(value, maximum);
        box(CHART_LEFT, y, width, 1, 0, tick ? GRID : MUTED);
        label(4, y - 7, 24, LV_TEXT_ALIGN_RIGHT, &lv_font_montserrat_12, MUTED, "%u", value);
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
                box(x - 9, 211, 18, 15, 4, ROSE);
            }
            axis_label(x, text);
        }
        return;
    }

    unsigned ticks = view->recent_chart ? 3 : 4;
    for (unsigned i = 0; i <= ticks; ++i) {
        int x = CHART_LEFT + (int)i * width / (int)ticks;
        if (i && i < ticks) {
            box(x, CHART_TOP, 1, CHART_BOTTOM - CHART_TOP, 0, GRID);
        }
        if (view->recent_chart) {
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

static void combined_chart(const movement_view_t *view, bool weekly)
{
    const movement_stats_t *stats = &view->stats;
    unsigned bins = weekly ? (unsigned)(view->week_end - view->week_start + 1) :
                    view->recent_chart ? MOVEMENT_RECENT_BINS : MOVEMENT_HOURS_PER_DAY;
    unsigned reference = weekly ? view->settings.daily_reference :
                         view->recent_chart ? 0 : view->settings.hourly_reference;
    unsigned maximum = reference;
    for (unsigned kind = 0; kind < MOVEMENT_KIND_COUNT; ++kind) {
        for (unsigned i = 0; i < bins; ++i) {
            if (stats->bins[kind][i] > maximum) {
                maximum = stats->bins[kind][i];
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
    if (!weekly && !view->recent_chart) {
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
        s_contraction_points[i] = (lv_point_precise_t){x, chart_y(contraction, maximum)};
        if ((fetal || contraction) && i >= points) {
            points = i + 1;
        }
    }
    if (stats->total[MOVEMENT_CONTRACTION]) {
        draw_contraction_line(points);
    }
}

static void draw_today(const movement_view_t *view)
{
    heading("今日统计", view->battery);
    if (view->selected_day < 0) {
        CENTER(16, 125, 208, MUTED, "校时后查看今日统计");
        footer(NULL);
        return;
    }
    date_line(view->selected_day);
    tab(109, 52, 40, "全天", !view->recent_chart);
    tab(151, 52, 73, "近60分钟", view->recent_chart);
    totals(&view->stats);
    combined_chart(view, false);

    box(16, 230, 101, 45, 7, ROSE);
    box(123, 230, 101, 45, 7, LILAC);
    CENTER(16, 230, 101, INK, "胎动峰值");
    CENTER(123, 230, 101, INK, "最近宫缩间隔");
    char peak[sizeof("4294967295")], interval[sizeof("4294967295")] = "--";
    snprintf(peak, sizeof(peak), "%u", view->stats.fetal_peak);
    metric_value(16, 248, 101, peak, view->recent_chart ? "次/10分" : "次/小时", &movement_font_24, ACCENT);
    const char *unit = "";
    if (view->stats.has_interval) {
        uint32_t seconds = view->stats.contraction_interval;
        unit = seconds < 60 ? "秒" : "分钟";
        snprintf(interval, sizeof(interval), "%u", (unsigned)(seconds < 60 ? seconds : seconds / 60));
    }
    metric_value(123, 248, 101, interval, unit, &movement_font_24, CONTRACTION);
    CENTER(16, 280, 208, INK, "上下切换 · OK 明细");
    CENTER(16, 298, 208, MUTED, "长按 OK 返回");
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
    totals(&view->stats);
    combined_chart(view, true);

    movement_date_t date = movement_date_decode(movement_day_range(view->selected_day).start);
    unsigned selected = view->selected_day - view->week_start;
    box(16, 238, 208, 30, 7, SHEET);
    LEFT(22, 243, 55, INK, "%02d/%02d", date.month, date.day);
    CENTER(77, 243, 73, ACCENT, "胎动%u", view->stats.bins[MOVEMENT_FETAL][selected]);
    CENTER(150, 243, 74, CONTRACTION, "宫缩%u", view->stats.bins[MOVEMENT_CONTRACTION][selected]);
    CENTER(16, 277, 208, INK, "上下选日 · OK 明细");
    CENTER(16, 297, 208, MUTED, "长按上/下键翻周");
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
        CENTER(18, status_y, 204, ACCENT, "已导入 %u 笔", view->backup_count);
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
        CENTER(18, status_y, 204, ACCENT, view->phone_clock ? "校时失败" : "备份操作失败");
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
        box(16, y + 26, 208, 1, 0, GRID);
        if ((int)(record.stamp / MOVEMENT_DAY) == view->selected_day) {
            LEFT(18, y + 2, 66, INK, "%02d:%02d:%02d", date.hour, date.minute, date.second);
        } else {
            int time_y = y + 2 + (movement_font_16.line_height - lv_font_montserrat_12.line_height) / 2;
            label(18, time_y, 66, LV_TEXT_ALIGN_LEFT, &lv_font_montserrat_12, INK,
                  "%02d/%02d %02d:%02d", date.month, date.day, date.hour, date.minute);
        }
        LEFT(87, y + 2, 34, kind_color(kind), "%s", record_names[kind]);
        LEFT(121, y + 2, 69, MUTED, "第%u次", history->ordinal[i]);
        if (record.flags & MOVEMENT_RECORD_STRONG) {
            RIGHT(191, y + 2, 33, MUTED, "较强");
        }
    }
    footer("上下翻页 · OK 筛选");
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
        [MOVEMENT_MENU_SETTINGS] = "设置",
    };
    heading("菜单", view->battery);
    for (int item = 0; item < MOVEMENT_MENU_ITEM_COUNT; ++item) {
        int y = 70 + 34 * item;
        bool selected = view->menu_item == (movement_menu_item_t)item;
        box(16, y, 208, 31, 7, selected ? ROSE : SHEET);
        LEFT(27, y + 5, 182, selected ? ACCENT : INK, "%s", options[item]);
    }
    const char *message = status(view);
    if (message) {
        CENTER(16, 244, 208, ACCENT, "%s", message);
    }
    footer("上下选择 · OK 确认");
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
        [MOVEMENT_SETTING_CLEAR] = "清空记录",
    };
    enum { row_top = 58, row_step = 24, row_height = 22 };
    const movement_settings_editor_t *editor = &view->setting_editor;
    char volume[5], brightness[5];
    char hourly[sizeof("65535 次")], daily[sizeof("65535 次")];
    snprintf(volume, sizeof(volume), "%u%%", (unsigned)view->settings.volume);
    snprintf(brightness, sizeof(brightness), "%u%%", (unsigned)view->settings.brightness);
    snprintf(hourly, sizeof(hourly), "%u 次", (unsigned)view->settings.hourly_reference);
    snprintf(daily, sizeof(daily), "%u 次", (unsigned)view->settings.daily_reference);
    const char *values[] = {
        [MOVEMENT_SETTING_CLOCK] = ">",
        [MOVEMENT_SETTING_THEME] = view->settings.theme == MOVEMENT_THEME_DARK ? "暗黑" : "粉亮",
        [MOVEMENT_SETTING_VOLUME] = view->settings.volume ? volume : "静音",
        [MOVEMENT_SETTING_BRIGHTNESS] = brightness,
        [MOVEMENT_SETTING_RECORD_GUARD] = view->settings.record_guard_disabled ? "关闭" : "1 分钟",
        [MOVEMENT_SETTING_HOURLY_REFERENCE] = view->settings.hourly_reference ? hourly : "关闭",
        [MOVEMENT_SETTING_DAILY_REFERENCE] = view->settings.daily_reference ? daily : "关闭",
        [MOVEMENT_SETTING_CLEAR] = "",
    };
    heading("设置", view->battery);
    for (unsigned field = 0; field < sizeof(names) / sizeof(names[0]); ++field) {
        bool selected = editor->field == (movement_setting_field_t)field;
        editable_value_row(row_top + row_step * (int)field, row_height, names[field], values[field],
                           selected, selected && editor->editing);
    }

    const char *message = status(view);
    CENTER(16, 255, 208, message ? ACCENT : MUTED, "%s", message ? message : "更改自动保存");
    box(16, 279, 208, 1, 0, GRID);
    const char *hint = editor->editing ? "上下调整 · OK 完成" : "上下选择 · OK 操作";
    if (editor->editing &&
        (editor->field == MOVEMENT_SETTING_HOURLY_REFERENCE || editor->field == MOVEMENT_SETTING_DAILY_REFERENCE)) {
        hint = "上下±1 长按±10 · OK 完成";
    }
    bottom_hint(284, hint, INK);
}

static void draw_clear_records(const movement_view_t *view)
{
    heading("清空记录", view->battery);
    box(16, 88, 208, 84, 10, ROSE);
    if (view->clear == MOVEMENT_CLEAR_RUNNING) {
        CENTER(18, 111, 204, ACCENT, "正在清空 %u 笔记录", view->clear_count);
        return;
    }

    CENTER(18, 101, 204, INK, "清空全部 %u 笔记录？", view->clear_count);
    CENTER(18, 135, 204, ACCENT, "删除后无法撤销");
    bool cancel_selected = view->clear == MOVEMENT_CLEAR_CANCEL;
    box(16, 185, 208, 34, 8, cancel_selected ? INK : SHEET);
    CENTER(18, 192, 204, cancel_selected ? SHEET : INK, "取消");
    box(16, 226, 208, 34, 8, cancel_selected ? SHEET : ROSE);
    CENTER(18, 233, 204, cancel_selected ? MUTED : ACCENT, "确认清空");
    footer("上下选择 中键确认");
}

static void draw_clock(const movement_view_t *view)
{
    enum { row_top = 86, row_step = 30, row_height = 26 };
    static const char *const fields[] = {"年", "月", "日", "小时", "分钟"};
    const movement_clock_editor_t *editor = &view->clock_editor;
    const movement_date_t *date = &editor->date;
    int values[] = {date->year, date->month, date->day, date->hour, date->minute};
    heading("校准时间", view->battery);
    LEFT(18, 58, 204, MUTED, "请对照当前本地时间");
    for (unsigned i = 0; i < sizeof(values) / sizeof(*values); ++i) {
        char value[12];
        snprintf(value, sizeof(value), "%02d", values[i]);
        bool selected = (unsigned)editor->field == i;
        editable_value_row(row_top + row_step * (int)i, row_height, fields[i], value,
                           selected, selected && editor->editing);
    }
    int save_y = row_top + row_step * MOVEMENT_CONFIRM_TIME;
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

static void draw_undo(const movement_view_t *view)
{
    heading("撤销记录", view->battery);
    movement_date_t date = movement_date_decode(view->latest.stamp);
    movement_kind_t kind = movement_record_kind(view->latest);
    uint32_t color = kind_color(kind);
    box(16, 83, 208, 131, 12, kind == MOVEMENT_FETAL ? ROSE : LILAC);
    CENTER(18, 96, 204, INK, "删除最近记录？");
    CENTER(18, 124, 204, color, "%s%s", record_names[kind],
           view->latest.flags & MOVEMENT_RECORD_STRONG ? " · 较强" : "");
    CENTER(18, 152, 204, INK, "%04d-%02d-%02d", date.year, date.month, date.day);
    CENTER(18, 180, 204, INK, "%02d:%02d:%02d", date.hour, date.minute, date.second);
    action("中键确认撤销", view->store_ready, true);
}

void movement_ui_draw(const movement_view_t *view)
{
    const movement_palette_t *palette = view->settings.theme == MOVEMENT_THEME_DARK ? &dark_palette : &pink_palette;
    if (s_palette != palette) {
        s_palette = palette;
        lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(PAPER), 0);
    }
    if (s_last_page != view->page) {
        lv_obj_clean(s_background);
        lv_obj_clean(s_foreground);
        memset(s_boxes, 0, sizeof(s_boxes));
        memset(s_labels, 0, sizeof(s_labels));
        s_contraction_line = NULL;
        s_last_page = view->page;
    }
    s_box_count = s_label_count = 0;
    if (s_contraction_line) {
        lv_obj_add_flag(s_contraction_line, LV_OBJ_FLAG_HIDDEN);
    }
    switch (view->page) {
    case MOVEMENT_HOME: draw_home(view); break;
    case MOVEMENT_WEEK: draw_week(view); break;
    case MOVEMENT_TODAY: draw_today(view); break;
    case MOVEMENT_TIMES: draw_times(view); break;
    case MOVEMENT_MENU: draw_menu(view); break;
    case MOVEMENT_SETTINGS: draw_settings(view); break;
    case MOVEMENT_CLEAR_RECORDS: draw_clear_records(view); break;
    case MOVEMENT_CLOCK: draw_clock(view); break;
    case MOVEMENT_UNDO: draw_undo(view); break;
    case MOVEMENT_BACKUP: draw_backup(view); break;
    }
    for (unsigned i = s_box_count; i < sizeof(s_boxes) / sizeof(*s_boxes) && s_boxes[i]; ++i) {
        lv_obj_add_flag(s_boxes[i], LV_OBJ_FLAG_HIDDEN);
    }
    for (unsigned i = s_label_count; i < sizeof(s_labels) / sizeof(*s_labels) && s_labels[i]; ++i) {
        lv_obj_add_flag(s_labels[i], LV_OBJ_FLAG_HIDDEN);
    }
}
