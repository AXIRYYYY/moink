#include "almanac.h"
#include "almanac_data.h"

#include <string.h>

static const char *const LUNAR_MONTH[13] = {
    "", "正月", "二月", "三月", "四月", "五月", "六月",
    "七月", "八月", "九月", "十月", "冬月", "腊月"
};
static const char *const LUNAR_DAY[31] = {
    "", "初一", "初二", "初三", "初四", "初五", "初六", "初七", "初八", "初九", "初十",
    "十一", "十二", "十三", "十四", "十五", "十六", "十七", "十八", "十九", "二十",
    "廿一", "廿二", "廿三", "廿四", "廿五", "廿六", "廿七", "廿八", "廿九", "三十"
};

/* 公历日 → 距 1970-01-01 的天数（Howard Hinnant 的 civil-from-days 逆算法）。 */
static long day_number(int y, int m, int d)
{
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void civil_from(long z, int *y, int *m, int *d)
{
    z += 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    long doe = z - era * 146097;
    long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yoe + era * 400 + (*m <= 2));
}

int almanac_weekday(int y, int m, int d)
{
    return (int)(((day_number(y, m, d) % 7) + 11) % 7);  /* 0 = 周日 */
}

const char *almanac_month_name(int month)
{
    return (month >= 1 && month <= 12) ? LUNAR_MONTH[month] : "";
}

const char *almanac_day_name(int day)
{
    return (day >= 1 && day <= 30) ? LUNAR_DAY[day] : "";
}

void almanac_lunar(int y, int m, int d, almanac_lunar_t *out)
{
    memset(out, 0, sizeof(*out));
    out->jieqi = "";
    const long k = day_number(y, m, d) - CAL_EPOCH_DAY;
    int lo = 0, hi = CAL_LUNAR_MONTH_COUNT - 1, at = -1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (CAL_LUNAR_MONTHS[mid].start <= k) { at = mid; lo = mid + 1; }
        else hi = mid - 1;
    }
    if (at < 0 || y > CAL_LAST_YEAR) return;
    const struct CalLunarMonth *e = &CAL_LUNAR_MONTHS[at];
    out->month = e->month & 0x7F;
    out->leap = (e->month & 0x80) != 0;
    out->day = (int)(k - e->start + 1);
    out->lunar_year = 2000 + e->year;
    if (y >= CAL_FIRST_YEAR && y <= CAL_LAST_YEAR) {
        const uint8_t *row = CAL_TERM_DAYS[y - CAL_FIRST_YEAR];
        if (row[(m - 1) * 2] == d) out->jieqi = CAL_TERM_NAMES[(m - 1) * 2];
        else if (row[(m - 1) * 2 + 1] == d) out->jieqi = CAL_TERM_NAMES[(m - 1) * 2 + 1];
    }
}

const char *almanac_festival(int y, int m, int d, const almanac_lunar_t *l)
{
    static const struct { int m, d; const char *name; } LUNAR_F[] = {
        {1, 1, "春节"}, {1, 15, "元宵节"}, {2, 2, "龙抬头"}, {5, 5, "端午节"}, {7, 7, "七夕节"},
        {7, 15, "中元节"}, {8, 15, "中秋节"}, {9, 9, "重阳节"}, {10, 1, "寒衣节"},
        {12, 8, "腊八节"}, {12, 30, "除夕"}
    };
    static const struct { int m, d; const char *name; } SOLAR_F[] = {
        {1, 1, "元旦"}, {2, 14, "情人节"}, {3, 8, "妇女节"}, {3, 12, "植树节"}, {4, 1, "愚人节"},
        {5, 1, "劳动节"}, {5, 4, "青年节"}, {6, 1, "儿童节"}, {7, 1, "建党节"}, {8, 1, "建军节"},
        {9, 10, "教师节"}, {10, 1, "国庆节"}, {11, 1, "万圣节"}, {12, 24, "平安夜"}, {12, 25, "圣诞节"}
    };
    if (!l->leap) {
        for (size_t i = 0; i < sizeof(LUNAR_F) / sizeof(LUNAR_F[0]); i++)
            if (LUNAR_F[i].m == l->month && LUNAR_F[i].d == l->day) return LUNAR_F[i].name;
        if (l->month == 12 && l->day == 29) {  /* 腊月只有 29 天时，除夕在廿九 */
            int ny, nm, nd;
            civil_from(day_number(y, m, d) + 1, &ny, &nm, &nd);
            almanac_lunar_t n;
            almanac_lunar(ny, nm, nd, &n);
            if (n.month == 1 && n.day == 1 && !n.leap) return "除夕";
        }
    }
    const int wd = almanac_weekday(y, m, d);
    if (m == 5 && wd == 0 && d >= 8 && d <= 14) return "母亲节";
    if (m == 6 && wd == 0 && d >= 15 && d <= 21) return "父亲节";
    if (m == 11 && wd == 4 && d >= 22 && d <= 28) return "感恩节";
    for (size_t i = 0; i < sizeof(SOLAR_F) / sizeof(SOLAR_F[0]); i++)
        if (SOLAR_F[i].m == m && SOLAR_F[i].d == d) return SOLAR_F[i].name;
    if (strcmp(l->jieqi, "清明") == 0) return "清明节";
    return "";
}

bool almanac_next_term(int y, int m, int d, const char **name, int *days)
{
    const long base = day_number(y, m, d);
    for (int i = 0; i < 370; i++) {
        int yy, mm, dd;
        civil_from(base + i, &yy, &mm, &dd);
        almanac_lunar_t l;
        almanac_lunar(yy, mm, dd, &l);
        if (l.jieqi && l.jieqi[0]) {
            if (name) *name = l.jieqi;
            if (days) *days = i;
            return true;
        }
    }
    return false;
}

bool almanac_next_festival(int y, int m, int d, const char **name, int *days)
{
    const long base = day_number(y, m, d);
    for (int i = 0; i < 370; i++) {
        int yy, mm, dd;
        civil_from(base + i, &yy, &mm, &dd);
        almanac_lunar_t l;
        almanac_lunar(yy, mm, dd, &l);
        const char *f = almanac_festival(yy, mm, dd, &l);
        if (f && f[0]) {
            if (name) *name = f;
            if (days) *days = i;
            return true;
        }
    }
    return false;
}
