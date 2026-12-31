/**
 * @file tz.c
 * @brief POSIX TZ rules and calendar dates.
 */

#include <stddef.h>
#include <util/tz.h>

/** @brief Seconds in a day. */
#define DAY_SECS 86400
/** @brief Local time of a change when the rule does not give one: 02:00. */
#define DEFAULT_CHANGE_SECS 7200
/** @brief Largest hour in an offset from UTC. */
#define OFFSET_HOURS_MAX 24
/** @brief Largest hour in the time of a change; RFC 8536 allows a week either way. */
#define CHANGE_HOURS_MAX 167

/** @brief Whether @p c is a letter. */
static bool IsLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

/** @brief Whether @p c is a decimal digit. */
static bool IsDigit(char c) { return c >= '0' && c <= '9'; }

/** @brief Whether @p y is a leap year. */
static bool IsLeapYear(int64_t y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

/** @brief Days from 1970-01-01 to a date in the proleptic Gregorian calendar. */
static int64_t DaysFromCivil(int64_t y, int32_t m, int32_t d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

/** @brief Weekday, 0 for Sunday, of a day counted from 1970-01-01. */
static int32_t WeekdayOf(int64_t days) { return (int32_t)(((days + 4) % 7 + 7) % 7); }

/** @brief Reads a number from @p min to @p max and moves past it. */
static bool ParseNumber(const char **p, int32_t min, int32_t max, int32_t *out)
{
    if (!IsDigit(**p))
        return false;
    int32_t v = 0;
    while (IsDigit(**p)) {
        v = v * 10 + (**p - '0');
        if (v > max)
            return false;
        (*p)++;
    }
    *out = v;
    return v >= min;
}

/** @brief Reads "[+-]hh[:mm[:ss]]" as seconds and moves past it. */
static bool ParseTime(const char **p, int32_t max_hours, int32_t *out)
{
    int32_t sign = 1;
    if (**p == '+' || **p == '-')
        sign = *(*p)++ == '-' ? -1 : 1;
    int32_t h, m = 0, s = 0;
    if (!ParseNumber(p, 0, max_hours, &h))
        return false;
    if (**p == ':') {
        (*p)++;
        if (!ParseNumber(p, 0, 59, &m))
            return false;
        if (**p == ':') {
            (*p)++;
            if (!ParseNumber(p, 0, 59, &s))
                return false;
        }
    }
    *out = sign * (h * 3600 + m * 60 + s);
    return true;
}

/** @brief Reads an abbreviation, letters or anything alphanumeric in <>, and moves past it. */
static bool ParseAbbr(const char **p, char out[TZ_ABBR_MAX])
{
    bool quoted = **p == '<';
    if (quoted)
        (*p)++;
    size_t n = 0;
    while (IsLetter(**p) || (quoted && (IsDigit(**p) || **p == '+' || **p == '-'))) {
        if (n + 1 >= TZ_ABBR_MAX)
            return false;
        out[n++] = *(*p)++;
    }
    out[n] = '\0';
    if (quoted && *(*p)++ != '>')
        return false;
    return n >= 3;
}

/** @brief Reads ",day[/time]" and moves past it. */
static bool ParseChange(const char **p, TzChange *out)
{
    if (*(*p)++ != ',')
        return false;
    if (**p == 'M') {
        (*p)++;
        out->kind = TZ_DAY_MONTH_WEEK;
        if (!ParseNumber(p, 1, 12, &out->month) || *(*p)++ != '.' ||
            !ParseNumber(p, 1, 5, &out->week) || *(*p)++ != '.' ||
            !ParseNumber(p, 0, 6, &out->wday))
            return false;
    } else if (**p == 'J') {
        (*p)++;
        out->kind = TZ_DAY_JULIAN;
        if (!ParseNumber(p, 1, 365, &out->day))
            return false;
    } else {
        out->kind = TZ_DAY_ZERO;
        if (!ParseNumber(p, 0, 365, &out->day))
            return false;
    }
    out->secs = DEFAULT_CHANGE_SECS;
    if (**p == '/') {
        (*p)++;
        return ParseTime(p, CHANGE_HOURS_MAX, &out->secs);
    }
    return true;
}

bool ParseTzRule(const char *text, TzRule *out)
{
    TzRule r = {0};
    const char *p = text;
    int32_t west;
    if (!ParseAbbr(&p, r.std_abbr) || !ParseTime(&p, OFFSET_HOURS_MAX, &west))
        return false;
    r.std_offset = -west; /* POSIX counts offsets west of Greenwich */
    if (*p) {
        r.has_dst = true;
        r.dst_offset = r.std_offset + 3600;
        if (!ParseAbbr(&p, r.dst_abbr))
            return false;
        if (*p != ',') {
            if (!ParseTime(&p, OFFSET_HOURS_MAX, &west))
                return false;
            r.dst_offset = -west;
        }
        if (!ParseChange(&p, &r.start) || !ParseChange(&p, &r.end) || *p)
            return false;
    }
    *out = r;
    return true;
}

/** @brief Local time of a change in a year, in seconds since 1970 on the clock before it. */
static int64_t ChangeIn(const TzChange *c, int64_t year)
{
    int64_t days;
    if (c->kind == TZ_DAY_MONTH_WEEK) {
        int64_t first = DaysFromCivil(year, c->month, 1);
        int64_t next =
            c->month == 12 ? DaysFromCivil(year + 1, 1, 1) : DaysFromCivil(year, c->month + 1, 1);
        days = first + (c->wday - WeekdayOf(first) + 7) % 7 + (c->week - 1) * 7;
        if (days >= next)
            days -= 7;
    } else {
        days = DaysFromCivil(year, 1, 1) + c->day;
        if (c->kind == TZ_DAY_JULIAN && !(IsLeapYear(year) && c->day >= 60))
            days--;
    }
    return days * DAY_SECS + c->secs;
}

int32_t GetTzOffset(const TzRule *rule, int64_t unix_s, const char **abbr)
{
    bool dst = false;
    if (rule->has_dst) {
        DateTime now;
        UnixToDateTime(unix_s + rule->std_offset, &now);
        int64_t start = ChangeIn(&rule->start, now.year) - rule->std_offset;
        int64_t end = ChangeIn(&rule->end, now.year) - rule->dst_offset;
        /* South of the equator daylight saving runs over the new year. */
        dst = start < end ? unix_s >= start && unix_s < end : unix_s >= start || unix_s < end;
    }
    if (abbr)
        *abbr = dst ? rule->dst_abbr : rule->std_abbr;
    return dst ? rule->dst_offset : rule->std_offset;
}

void UnixToDateTime(int64_t secs, DateTime *out)
{
    int64_t days = secs / DAY_SECS;
    int32_t rem = (int32_t)(secs % DAY_SECS);
    if (rem < 0) {
        rem += DAY_SECS;
        days--;
    }
    out->hour = (uint32_t)rem / 3600u;
    out->min = (uint32_t)rem / 60u % 60u;
    out->sec = (uint32_t)rem % 60u;
    out->wday = (uint32_t)WeekdayOf(days);

    days += 719468;
    int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    int64_t doe = days - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    out->day = (uint32_t)(doy - (153 * mp + 2) / 5 + 1);
    out->mon = (uint32_t)(mp < 10 ? mp + 3 : mp - 9);
    out->year = (int32_t)(yoe + era * 400 + (out->mon <= 2));
}
