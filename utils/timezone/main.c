/**
 * @file
 * @brief timezone: show, list, set or load the system time zone.
 */

#include <stdio.h>
#include <string.h>
#include <time/time.h>
#include <util/tz.h>
#include <zuzu/zuzu.h>

/** @brief Zones by name, "<name> <rule>" per line; written by scripts/gen_zones.py. */
#define ZONES_PATH "/system/time/zones"
/** @brief Holds the name of the zone to use at boot. */
#define SETTING_PATH "/settings/timezone"

static int Usage(void)
{
    printf("usage: timezone [list [<text>] | set <name> | load]\n");
    return 2;
}

/** @brief Cuts a line at its end. */
static void Chomp(char *s) { s[strcspn(s, "\r\n")] = '\0'; }

/** @brief Prints the zone in use, with its offset from UTC now if the clock is set. */
static int Show(void)
{
    TimeZone zone;
    if (!ReadTimeZone(&zone)) {
        printf("timezone: timesvc is not running\n");
        return 1;
    }
    TzRule rule;
    int64_t us;
    if (!ReadTime(&us) || !ParseTzRule(zone.rule, &rule)) {
        printf("%s\n", zone.name);
        return 0;
    }
    const char *abbr;
    int32_t off = GetTzOffset(&rule, us / 1000000, &abbr);
    uint32_t mins = (uint32_t)(off < 0 ? -off : off) / 60u;
    printf("%s (%s, UTC%c%02u:%02u)\n", zone.name, abbr, off < 0 ? '-' : '+',
           (unsigned)(mins / 60u), (unsigned)(mins % 60u));
    return 0;
}

/**
 * @brief Goes through the zone file: prints the names containing @p text, or finds one zone.
 *
 * @param[in]  text Part of a name to print, or the whole name to find.
 * @param[out] out  Receives the zone called @p text, or NULL to print.
 * @return Matches, or -1 if the file cannot be read.
 */
static int Scan(const char *text, TimeZone *out)
{
    FILE *f = fopen(ZONES_PATH, "r");
    if (!f) {
        printf("timezone: cannot read %s\n", ZONES_PATH);
        return -1;
    }
    int found = 0;
    char line[TIME_ZONE_NAME_MAX + TIME_ZONE_RULE_MAX + 2];
    while (fgets(line, sizeof(line), f)) {
        Chomp(line);
        char *rule = strchr(line, ' ');
        if (line[0] == '#' || !rule)
            continue;
        *rule++ = '\0';
        if (!out) {
            if (strstr(line, text)) {
                printf("%s\n", line);
                found++;
            }
        } else if (strcmp(line, text) == 0 && strlen(line) < sizeof(out->name) &&
                   strlen(rule) < sizeof(out->rule)) {
            memset(out, 0, sizeof(*out));
            strcpy(out->name, line);
            strcpy(out->rule, rule);
            found = 1;
            break;
        }
    }
    fclose(f);
    return found;
}

/** @brief Finds a zone by name and makes it the system's. */
static int Apply(const char *name)
{
    TimeZone zone;
    int found = Scan(name, &zone);
    if (found <= 0) {
        if (found == 0)
            printf("timezone: no zone called %s; try: timezone list\n", name);
        return 1;
    }
    Err rc = SetTimeZone(&zone);
    if (rc != ZUZU_OK) {
        printf("timezone: %s\n", rc == ERR_NOENT ? "timesvc is not running" : StrToError(rc));
        return 1;
    }
    return 0;
}

/** @brief Applies the saved zone; without one the system stays on UTC. */
static int Load(void)
{
    char name[TIME_ZONE_NAME_MAX];
    FILE *f = fopen(SETTING_PATH, "r");
    if (!f)
        return 0;
    char *got = fgets(name, sizeof(name), f);
    fclose(f);
    if (!got)
        return 0;
    Chomp(name);
    return name[0] ? Apply(name) : 0;
}

/** @brief Applies a zone and keeps it for the next boot. */
static int Set(const char *name)
{
    int rc = Apply(name);
    if (rc != 0)
        return rc;
    FILE *f = fopen(SETTING_PATH, "w");
    bool ok = f && fprintf(f, "%s\n", name) > 0;
    if (f && fclose(f) != 0)
        ok = false;
    if (!ok) {
        printf("timezone: not saved to %s\n", SETTING_PATH);
        return 1;
    }
    return Show();
}

int main(int argc, char **argv)
{
    if (argc == 1)
        return Show();
    if (strcmp(argv[1], "list") == 0 && argc <= 3)
        return Scan(argc == 3 ? argv[2] : "", NULL) > 0 ? 0 : 1;
    if (strcmp(argv[1], "set") == 0 && argc == 3)
        return Set(argv[2]);
    if (strcmp(argv[1], "load") == 0 && argc == 2)
        return Load();
    return Usage();
}
