/* 天气数据类型。
 *
 * manual_canvas 的天气图标只需要 weather_condition_t 这一个枚举，这里只保留
 * 最小定义，实际取数逻辑在 netdata.c（走 wttr.in，免 Key）。
 */
#ifndef MOINK_WEATHER_CLIENT_H
#define MOINK_WEATHER_CLIENT_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    WEATHER_UNKNOWN = 0,
    WEATHER_CLEAR,
    WEATHER_PARTLY_CLOUDY,
    WEATHER_OVERCAST,
    WEATHER_RAIN,
    WEATHER_THUNDER,
    WEATHER_SNOW,
    WEATHER_HAZE,
} weather_condition_t;

typedef struct {
    int16_t temperature_c10;      /* 温度 ×10，例如 215 = 21.5℃ */
    int16_t feels_like_c10;       /* 体感温度 ×10；-1000 = 未知 */
    uint8_t humidity;             /* 相对湿度 0..100 */
    weather_condition_t condition;
    char    city[32];             /* 观测点名称（用户填的城市，Open-Meteo） */
    char    summary[24];          /* 天气摘要（英文，来自 WMO 码映射） */
    /* 明/后两日预报（Open-Meteo daily；取不到保持 -1000/UNKNOWN/false）。
       [0]=明日 [1]=后日；温度取当日最高。 */
    int16_t fc_hi_c10[2];
    weather_condition_t fc_cond[2];
    bool    fc_valid;

    /* ---- 综合看板「每日」模板（R1.4.4）扩展字段 ----
       全部来自 Open-Meteo（含 aliyun 之外的兜底）。取不到时 *_valid=false，
       界面画占位符（--），不编造数据。 */
    int16_t today_hi_c10;         /* 今日最高温 ×10 */
    int16_t today_lo_c10;         /* 今日最低温 ×10 */
    uint8_t today_pop;            /* 今日降水概率 % */
    int16_t fc_lo_c10[2];         /* 明日/后日最低温 ×10 */
    uint8_t fc_pop[2];            /* 明日/后日降水概率 % */
    int16_t day3_hi_c10;          /* 大后天最高温 ×10 */
    int16_t day3_lo_c10;          /* 大后天最低温 ×10 */
    uint8_t day3_pop;             /* 大后天降水概率 % */
    weather_condition_t day3_cond;
    bool    day3_valid;
    int16_t hourly_temp_c10[8];   /* 现在起每 3 小时一段，共 8 段 */
    uint8_t hourly_pop[8];        /* 各段降水概率 % */
    uint8_t hourly_count;         /* 有效段数，0 = 没取到分时 */
    bool    sun_valid;
    uint8_t sunrise_h, sunrise_m;
    uint8_t sunset_h, sunset_m;
    bool    wind_valid;
    uint16_t wind_kmh;
    uint16_t wind_dir_deg;
    bool    aqi_valid;
    int16_t aqi;                  /* Open-Meteo us_aqi（美国 AQI） */

    uint64_t updated_unix;        /* 取到数据的时间 */
    bool    valid;
} weather_data_t;

#endif /* MOINK_WEATHER_CLIENT_H */
