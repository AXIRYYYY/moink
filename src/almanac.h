#ifndef MOINK_ALMANAC_H
#define MOINK_ALMANAC_H

#include <stdbool.h>
#include <stdint.h>

/* 离线农历 / 二十四节气 / 节日小工具（R1.4.4，综合看板底部用）。
   数据表覆盖 2025-2074 年，超出范围时 lunar 查询返回 month=0。 */

typedef struct {
    int month;           /* 农历月 1-12；0 = 表外年份查不到 */
    int day;             /* 农历日 1-30 */
    bool leap;           /* 是否闰月 */
    int lunar_year;      /* 农历年（公历年份） */
    const char *jieqi;   /* 当天是节气时给名字，如「大雪」，否则空串 */
} almanac_lunar_t;

void almanac_lunar(int y, int m, int d, almanac_lunar_t *out);
const char *almanac_month_name(int month);
const char *almanac_day_name(int day);

/* 当天是什么节日（公历/农历/母亲节等），没有返回空串。 */
const char *almanac_festival(int y, int m, int d, const almanac_lunar_t *l);

/* 从今天起往后找下一个节气 / 节日（今天算 0 天）。最多找 370 天。 */
bool almanac_next_term(int y, int m, int d, const char **name, int *days);
bool almanac_next_festival(int y, int m, int d, const char **name, int *days);

int almanac_weekday(int y, int m, int d);   /* 0 = 周日 */

#endif
