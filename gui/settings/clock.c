#include "settings.h"

#include <time/time.h>
#include <util/tz.h>
#include <zgfx/zz_widgets.h>

static lv_obj_t *g_time;
static lv_obj_t *g_date;

static void Show(lv_timer_t *timer)
{
    (void)timer;
    static const char *const kDays[] = {"Sunday",   "Monday", "Tuesday", "Wednesday",
                                        "Thursday", "Friday", "Saturday"};
    static const char *const kMonths[] = {"January",   "February", "March",    "April",
                                          "May",       "June",     "July",     "August",
                                          "September", "October",  "November", "December"};
    int64_t now_us;
    if (!ReadTime(&now_us)) {
        lv_label_set_text(g_time, "--:--");
        lv_label_set_text(g_date, "The time has not been synchronized with the network yet.");
        return;
    }
    TimeZone zone;
    TzRule rule;
    int64_t now = now_us / 1000000;
    if (ReadTimeZone(&zone) && ParseTzRule(zone.rule, &rule))
        now += GetTzOffset(&rule, now, NULL);
    DateTime t;
    UnixToDateTime(now, &t);
    lv_label_set_text_fmt(g_time, "%02u:%02u", (unsigned)t.hour, (unsigned)t.min);
    lv_label_set_text_fmt(g_date, "%s, %u %s %d", kDays[t.wday], (unsigned)t.day,
                          kMonths[t.mon - 1], (int)t.year);
}

void BuildClock(lv_obj_t *page)
{
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(page, 10, 0);
    lv_obj_t *now = CreateZzGroup(page, "Now");
    lv_obj_set_width(now, LV_PCT(100));
    g_time = lv_label_create(now);
    lv_obj_set_style_text_font(g_time, &lv_font_montserrat_28, 0);
    g_date = lv_label_create(now);
    lv_obj_t *zone = CreateZzGroup(page, "Time zone");
    lv_obj_set_width(zone, LV_PCT(100));
    CreateZzZonePicker(zone);
    Show(NULL);
    lv_timer_create(Show, 1000, NULL);
}
