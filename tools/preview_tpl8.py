#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""综合看板 tpl=8（render_daily_board）的离线预览图生成器。

为什么要有这个脚本：
    设备端 tpl=8 的绘制逻辑在 src/ui.c 的 render_daily_board() 里，用像素字库
    （src/pixelfont.c）+ 天气图标（src/manual_canvas.c）画到 552x768 的逻辑画布上。
    设计稿（design_drafts/*.png）是早期草图，和现在代码画出来的样子差别很大，
    不能当 README 演示图。这个脚本把 C 代码逐行照抄成 Python：
      - 字形数据：直接从 src/pixelfont.c 解析 PIX_ROWS / PIX_GLYPHS（不手抄）
      - 农历/节气/节日：从 src/almanac_data.h 解析数据表，逻辑照抄 src/almanac.c
      - 画布原语（直线/矩形/圆角矩形/天气图标）：照抄 src/manual_canvas.c
      - 版面坐标：照抄 src/ui.c 的 render_daily_board()
    输出一张和真机像素一致的 PNG，供 README 展示（示例数据，不含任何隐私）。

用法：
    python tools/preview_tpl8.py [输出路径]
    默认输出 docs/images/preview-tpl8-daily.png
"""
import bisect
import math
import os
import re
import sys
from datetime import date, timedelta

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

# ---------------------------------------------------------------- 颜色（与 4 色墨水屏一致）
# 取自官方预览图的实测像素色（docs/images/preview-weather-cards.png）
BLACK, WHITE, YELLOW, RED = 0, 1, 2, 3
INK = BLACK
PAPER = WHITE
YEL = YELLOW
RGB = {
    BLACK: (17, 17, 17),
    WHITE: (255, 255, 255),
    YELLOW: (255, 212, 0),
    RED: (226, 35, 26),
}

CANVAS_W, CANVAS_H = 552, 768


def cdiv(a, b):
    """C 语言的整数除法（向 0 截断）；Python 的 // 对负数是向下取整，两者不同。"""
    q = abs(a) // abs(b)
    return -q if (a < 0) != (b < 0) else q


# ---------------------------------------------------------------- 画布（照抄 manual_canvas.c）
class Canvas:
    def __init__(self, w, h):
        self.w = w
        self.h = h
        self.px = [bytearray([WHITE]) * w for _ in range(h)]

    def pixel(self, x, y, color):
        if 0 <= x < self.w and 0 <= y < self.h:
            self.px[y][x] = color

    def rect_fill(self, x, y, width, height, color):
        if width <= 0 or height <= 0:
            return
        x0 = max(0, x)
        y0 = max(0, y)
        x1 = min(self.w, x + width)
        y1 = min(self.h, y + height)
        if x1 <= x0 or y1 <= y0:
            return
        fill = bytes([color]) * (x1 - x0)
        for yy in range(y0, y1):
            self.px[yy][x0:x1] = fill

    def line(self, x0, y0, x1, y1, color):
        dx = x1 - x0 if x1 >= x0 else x0 - x1
        sx = 1 if x0 < x1 else -1
        dy = y0 - y1 if y1 >= y0 else y1 - y0
        sy = 1 if y0 < y1 else -1
        err = dx + dy
        while True:
            self.pixel(x0, y0, color)
            if x0 == x1 and y0 == y1:
                break
            twice = 2 * err
            if twice >= dy:
                err += dy
                x0 += sx
            if twice <= dx:
                err += dx
                y0 += sy

    def round_rect_fill(self, x, y, w, h, r, color):
        if w <= 0 or h <= 0:
            return
        r = min(r, w // 2, h // 2)
        if r <= 0:
            self.rect_fill(x, y, w, h, color)
            return
        for row in range(h):
            inset = 0
            if row < r:
                dy = r - row
                inset = r - int(math.sqrt(r * r - dy * dy))
            elif row >= h - r:
                dy = row - (h - r - 1)
                inset = r - int(math.sqrt(r * r - dy * dy))
            self.rect_fill(x + inset, y + row, w - 2 * inset, 1, color)

    def round_rect(self, x, y, w, h, r, thick, color):
        if w <= 0 or h <= 0 or thick <= 0:
            return
        r = min(r, w // 2, h // 2)
        for row in range(h):
            inset = 0
            if row < r:
                dy = r - row
                inset = r - int(math.sqrt(r * r - dy * dy))
            elif row >= h - r:
                dy = row - (h - r - 1)
                inset = r - int(math.sqrt(r * r - dy * dy))
            for t in range(thick):
                self.pixel(x + inset + t, y + row, color)
                self.pixel(x + w - 1 - inset - t, y + row, color)
            if row < thick or row >= h - thick:
                self.rect_fill(x + inset, y + row, w - 2 * inset, 1, color)


# ---------------------------------------------------------------- 像素字库（解析 pixelfont.c）
def load_pixelfont(path):
    txt = open(path, encoding="utf-8").read()
    m = re.search(r"const uint16_t PIX_ROWS\[\]\s*=\s*\{(.*?)\};", txt, re.S)
    rows = [int(v, 16) for v in re.findall(r"0x[0-9A-Fa-f]+", m.group(1))]
    m = re.search(r"const pix_glyph_t PIX_GLYPHS\[\]\s*=\s*\{(.*?)\};", txt, re.S)
    glyphs = {}
    pat = re.compile(
        r"\{\s*0x([0-9A-Fa-f]+)\s*,\s*(-?\d+)\s*,\s*(-?\d+)\s*,\s*(-?\d+)\s*,"
        r"\s*(-?\d+)\s*,\s*(-?\d+)\s*,\s*(-?\d+)\s*\}"
    )
    for g in pat.finditer(m.group(1)):
        cp = int(g.group(1), 16)
        glyphs[cp] = tuple(int(g.group(i)) for i in range(2, 8))  # off, adv, w, h, x0, y0
    return rows, glyphs


PIX_ROWS, PIX_GLYPHS = load_pixelfont(os.path.join(ROOT, "src", "pixelfont.c"))


def pix_k(em):
    k = (em + 6) // 12
    return k if k >= 1 else 1


def pix_width(s, em, gap=2):
    k = pix_k(em)
    w = 0
    for ch in s:
        if ch == "\n":
            continue
        g = PIX_GLYPHS.get(ord(ch))
        w += (g[1] * k + gap) if g else (12 * k + gap)
    return w


def pix_text(c, x, mid_y, s, em, color):
    """照抄 pixelfont_text_midline()：以中线 mid_y 对齐画像素字。"""
    k = pix_k(em)
    vtop = mid_y - (17 * k) // 2
    for ch in s:
        if ch == "\n":
            continue
        g = PIX_GLYPHS.get(ord(ch))
        if not g:
            x += 12 * k
            continue
        off, adv, w, h, x0, y0 = g
        for row in range(h):
            bits = PIX_ROWS[off + row]
            if not bits:
                continue
            for col in range(w):
                if bits & (1 << (15 - col)):
                    c.rect_fill(x + (x0 + col) * k, vtop + (y0 + row) * k, k, k, color)
        x += adv * k + 2


def px_w(s, em):
    return pix_width(s, em, 2)


def px_mid(c, x, mid_y, s, em, col):
    pix_text(c, x, mid_y, s, em, col)


def px_right(c, right, mid_y, s, em, col):
    px_mid(c, right - px_w(s, em), mid_y, s, em, col)


def px_center(c, cx, mid_y, s, em, col):
    px_mid(c, cx - px_w(s, em) // 2, mid_y, s, em, col)


def px_fit(s, em, maxw):
    while em > 24 and px_w(s, em) > maxw:
        em -= 12
    return em


# ---------------------------------------------------------------- 天气图标（照抄 manual_canvas.c）
UNKNOWN, CLEAR, PARTLY_CLOUDY, OVERCAST, RAIN, THUNDER, SNOW, HAZE = range(8)


def icon_disc(c, x, y, radius, ink):
    half_width = radius
    for row in range(radius + 1):
        while half_width * half_width + row * row > radius * radius:
            half_width -= 1
        c.rect_fill(x - half_width, y + row, half_width * 2 + 1, 1, ink)
        if row != 0:
            c.rect_fill(x - half_width, y - row, half_width * 2 + 1, 1, ink)


def icon_thick(c, x0, y0, x1, y1, thickness, ink):
    if thickness < 1:
        thickness = 1
    half = cdiv(thickness, 2)
    for oy in range(-half, half + 1):
        for ox in range(-half, half + 1):
            c.line(x0 + ox, y0 + oy, x1 + ox, y1 + oy, ink)


def icon_sun(c, cx, cy, radius):
    rays = [(0, -10), (7, -7), (10, 0), (7, 7), (0, 10), (-7, 7), (-10, 0), (-7, -7)]
    for rx, ry in rays:
        inner = radius + radius // 4 + 2
        outer = radius + radius // 2 + 6
        icon_thick(c, cx + cdiv(rx * inner, 10), cy + cdiv(ry * inner, 10),
                   cx + cdiv(rx * outer, 10), cy + cdiv(ry * outer, 10), 3, BLACK)
    icon_disc(c, cx, cy, radius + 2, BLACK)
    icon_disc(c, cx, cy, radius, YELLOW)
    icon_disc(c, cx - radius // 3, cy - radius // 3, radius // 4 + 1, WHITE)


def icon_cloud_paint(c, cx, cy, w, h, fill, ink):
    rl = cdiv(w * 19, 100)
    rm = cdiv(w * 23, 100)
    rr = cdiv(w * 17, 100)
    lx = cx - cdiv(w * 24, 100)
    rx = cx + cdiv(w * 26, 100)
    by = cy + h // 2
    mx = cx
    my = cy - h // 2 + rm
    for p in range(2):
        t = 0 if p == 0 else 3
        c2 = ink if p == 0 else fill
        icon_disc(c, lx, by - rl, rl - t, c2)
        icon_disc(c, mx, my, rm - t, c2)
        icon_disc(c, rx, by - rr, rr - t, c2)
        c.rect_fill(lx + t, by - rl + t, cdiv(w * 50, 100) - t * 2, rl - t * 2, c2)


def icon_cloud(c, cx, cy, w, h):
    icon_cloud_paint(c, cx, cy, w, h, WHITE, BLACK)


def icon_cloud_solid(c, cx, cy, w, h):
    icon_cloud_paint(c, cx, cy, w, h, BLACK, BLACK)


def weather_glyph(c, cx, cy, s, cond):
    """照抄 manual_canvas_weather_glyph()。"""
    cw = cdiv(s * 78, 100)
    ch = cdiv(s * 46, 100)
    if cond == CLEAR:
        icon_sun(c, cx, cy, cdiv(s * 28, 100))
    elif cond == PARTLY_CLOUDY:
        icon_sun(c, cx + cdiv(s * 16, 100), cy - cdiv(s * 22, 100), cdiv(s * 18, 100))
        icon_cloud(c, cx - cdiv(s * 6, 100), cy + cdiv(s * 16, 100), cdiv(s * 76, 100), cdiv(s * 44, 100))
    elif cond == OVERCAST:
        icon_cloud_solid(c, cx - cdiv(s * 15, 100), cy - cdiv(s * 23, 100), cdiv(s * 58, 100), cdiv(s * 33, 100))
        icon_cloud(c, cx + cdiv(s * 5, 100), cy + cdiv(s * 5, 100), cw, ch)
    elif cond == RAIN:
        icon_cloud(c, cx, cy - cdiv(s * 15, 100), cw, ch)
        for i in range(3):
            dx = cx + cdiv((i - 1) * s * 17, 100)
            top = cy + cdiv(s * 20, 100) + cdiv((i & 1) * s * 3, 100)
            icon_thick(c, dx + cdiv(s * 2, 100), top, dx - cdiv(s * 3, 100),
                       top + cdiv(s * 12, 100), 5, RED)
            icon_disc(c, dx + cdiv(s * 2, 100), top, 3, RED)
    elif cond == THUNDER:
        icon_cloud_solid(c, cx, cy - cdiv(s * 18, 100), cw, ch)
        a = (cx + cdiv(s * 10, 100), cy + cdiv(s * 8, 100))
        b = (cx - cdiv(s * 6, 100), cy + cdiv(s * 36, 100))
        icon_thick(c, a[0], a[1], b[0], b[1], 13, BLACK)
        icon_thick(c, a[0], a[1], b[0], b[1], 8, YELLOW)
        a = (cx + cdiv(s * 2, 100), cy + cdiv(s * 28, 100))
        b = (cx - cdiv(s * 12, 100), cy + cdiv(s * 54, 100))
        icon_thick(c, a[0], a[1], b[0], b[1], 13, BLACK)
        icon_thick(c, a[0], a[1], b[0], b[1], 8, YELLOW)
    elif cond == SNOW:
        icon_cloud(c, cx, cy - cdiv(s * 15, 100), cw, ch)
        for i in range(3):
            dx = cx + cdiv((i - 1) * s * 17, 100)
            dy = cy + cdiv(s * 28, 100) + cdiv((i & 1) * s * 4, 100)
            r = cdiv(s * 6, 100) + 2
            icon_thick(c, dx - r, dy, dx + r, dy, 3, BLACK)
            icon_thick(c, dx - cdiv(r * 2, 3), dy - cdiv(r * 2, 3), dx + cdiv(r * 2, 3), dy + cdiv(r * 2, 3), 3, BLACK)
            icon_thick(c, dx - cdiv(r * 2, 3), dy + cdiv(r * 2, 3), dx + cdiv(r * 2, 3), dy - cdiv(r * 2, 3), 3, BLACK)
            icon_disc(c, dx, dy, cdiv(s * 3, 100) + 1, RED)
    elif cond == HAZE:
        icon_cloud(c, cx, cy - cdiv(s * 20, 100), cdiv(s * 66, 100), cdiv(s * 38, 100))
        for i in range(3):
            y = cy + cdiv(s * 14, 100) + i * cdiv(s * 11, 100)
            x = cx - cdiv(s * 30, 100) + i * cdiv(s * 4, 100)
            ink = RED if i == 1 else BLACK
            c.rect_fill(x, y, cdiv(s * 46, 100), 3, ink)
            c.rect_fill(x + cdiv(s * 16, 100), y + 4, cdiv(s * 30, 100), 2, ink)
    else:
        icon_cloud(c, cx, cy - cdiv(s * 8, 100), cw, ch)
        for i in range(3):
            icon_disc(c, cx + cdiv((i - 1) * s * 10, 100), cy + cdiv(s * 34, 100), 2, BLACK)


# ---------------------------------------------------------------- 农历（照抄 almanac.c / 解析数据表）
def _load_almanac():
    txt = open(os.path.join(ROOT, "src", "almanac_data.h"), encoding="utf-8").read()
    m = re.search(r"CAL_LUNAR_MONTHS\[\]\s*=\s*\{(.*?)\};", txt, re.S)
    months = []
    for g in re.finditer(r"\{\s*(-?\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\}", m.group(1)):
        months.append((int(g.group(1)), int(g.group(2)), int(g.group(3))))
    epoch_day = int(re.search(r"#define CAL_EPOCH_DAY\s+(-?\d+)", txt).group(1))
    first_year = int(re.search(r"#define CAL_FIRST_YEAR\s+(-?\d+)", txt).group(1))
    last_year = int(re.search(r"#define CAL_LAST_YEAR\s+(-?\d+)", txt).group(1))
    m = re.search(r"CAL_TERM_NAMES\[24\]\s*=\s*\{(.*?)\};", txt, re.S)
    term_names = re.findall(r'"([^"]*)"', m.group(1))
    m = re.search(r"CAL_TERM_DAYS\[50\]\[24\]\s*=\s*\{(.*?)\};", txt, re.S)
    term_days = []
    for line in m.group(1).splitlines():
        nums = [int(v) for v in re.findall(r"\d+", line)]
        if len(nums) == 24:
            term_days.append(nums)
    return months, epoch_day, first_year, last_year, term_names, term_days


LUNAR_MONTHS, CAL_EPOCH, CAL_FIRST, CAL_LAST, TERM_NAMES, TERM_DAYS = _load_almanac()
LUNAR_MONTH = ["", "正月", "二月", "三月", "四月", "五月", "六月",
               "七月", "八月", "九月", "十月", "冬月", "腊月"]
LUNAR_DAY = ["", "初一", "初二", "初三", "初四", "初五", "初六", "初七", "初八", "初九", "初十",
             "十一", "十二", "十三", "十四", "十五", "十六", "十七", "十八", "十九", "二十",
             "廿一", "廿二", "廿三", "廿四", "廿五", "廿六", "廿七", "廿八", "廿九", "三十"]
_LUNAR_STARTS = [m[0] for m in LUNAR_MONTHS]


def day_number(y, m, d):
    y -= 1 if m <= 2 else 0
    era = (y if y >= 0 else y - 399) // 400
    yoe = y - era * 400
    doy = (153 * (m + (-3 if m > 2 else 9)) + 2) // 5 + d - 1
    doe = yoe * 365 + yoe // 4 - yoe // 100 + doy
    return era * 146097 + doe - 719468


def civil_from(z):
    z += 719468
    era = (z if z >= 0 else z - 146096) // 146097
    doe = z - era * 146097
    yoe = (doe - doe // 1460 + doe // 36524 - doe // 146096) // 365
    doy = doe - (365 * yoe + yoe // 4 - yoe // 100)
    mp = (5 * doy + 2) // 153
    d = doy - (153 * mp + 2) // 5 + 1
    m = mp + 3 if mp < 10 else mp - 9
    y = yoe + era * 400 + (1 if m <= 2 else 0)
    return y, m, d


def almanac_weekday(y, m, d):
    return ((day_number(y, m, d) % 7) + 11) % 7


def almanac_lunar(y, m, d):
    k = day_number(y, m, d) - CAL_EPOCH
    at = bisect.bisect_right(_LUNAR_STARTS, k) - 1
    out = {"month": 0, "leap": False, "day": 0, "lunar_year": 0, "jieqi": ""}
    if at < 0 or y > CAL_LAST:
        return out
    start, month, year = LUNAR_MONTHS[at]
    out["month"] = month & 0x7F
    out["leap"] = bool(month & 0x80)
    out["day"] = k - start + 1
    out["lunar_year"] = 2000 + year
    if CAL_FIRST <= y <= CAL_LAST:
        row = TERM_DAYS[y - CAL_FIRST]
        if row[(m - 1) * 2] == d:
            out["jieqi"] = TERM_NAMES[(m - 1) * 2]
        elif row[(m - 1) * 2 + 1] == d:
            out["jieqi"] = TERM_NAMES[(m - 1) * 2 + 1]
    return out


LUNAR_F = [(1, 1, "春节"), (1, 15, "元宵节"), (2, 2, "龙抬头"), (5, 5, "端午节"), (7, 7, "七夕节"),
           (7, 15, "中元节"), (8, 15, "中秋节"), (9, 9, "重阳节"), (10, 1, "寒衣节"),
           (12, 8, "腊八节"), (12, 30, "除夕")]
SOLAR_F = [(1, 1, "元旦"), (2, 14, "情人节"), (3, 8, "妇女节"), (3, 12, "植树节"), (4, 1, "愚人节"),
           (5, 1, "劳动节"), (5, 4, "青年节"), (6, 1, "儿童节"), (7, 1, "建党节"), (8, 1, "建军节"),
           (9, 10, "教师节"), (10, 1, "国庆节"), (11, 1, "万圣节"), (12, 24, "平安夜"), (12, 25, "圣诞节")]


def almanac_festival(y, m, d, l):
    if not l["leap"]:
        for lm, ld, name in LUNAR_F:
            if lm == l["month"] and ld == l["day"]:
                return name
        if l["month"] == 12 and l["day"] == 29:
            ny, nm, nd = civil_from(day_number(y, m, d) + 1)
            n = almanac_lunar(ny, nm, nd)
            if n["month"] == 1 and n["day"] == 1 and not n["leap"]:
                return "除夕"
    wd = almanac_weekday(y, m, d)
    if m == 5 and wd == 0 and 8 <= d <= 14:
        return "母亲节"
    if m == 6 and wd == 0 and 15 <= d <= 21:
        return "父亲节"
    if m == 11 and wd == 4 and 22 <= d <= 28:
        return "感恩节"
    for sm, sd, name in SOLAR_F:
        if sm == m and sd == d:
            return name
    if l["jieqi"] == "清明":
        return "清明节"
    return ""


def almanac_next_term(y, m, d):
    base = day_number(y, m, d)
    for i in range(370):
        yy, mm, dd = civil_from(base + i)
        l = almanac_lunar(yy, mm, dd)
        if l["jieqi"]:
            return l["jieqi"], i
    return None, None


def almanac_next_festival(y, m, d):
    base = day_number(y, m, d)
    for i in range(370):
        yy, mm, dd = civil_from(base + i)
        l = almanac_lunar(yy, mm, dd)
        f = almanac_festival(yy, mm, dd, l)
        if f:
            return f, i
    return None, None


# ---------------------------------------------------------------- 文案辅助（照抄 ui.c）
WEEKDAY_CN = ["一", "二", "三", "四", "五", "六", "日"]
WEEKDAY_FULL = ["星期一", "星期二", "星期三", "星期四", "星期五", "星期六", "星期日"]


def condition_cn(cond):
    return {CLEAR: "晴", PARTLY_CLOUDY: "多云", OVERCAST: "阴", RAIN: "雨",
            THUNDER: "雷阵雨", SNOW: "雪", HAZE: "雾"}.get(cond, "未知")


def umbrella_advice(cond):
    if cond in (RAIN, THUNDER):
        return "带伞"
    if cond == SNOW:
        return "防滑"
    return ""


def dress_advice(t10):
    t = cdiv(t10, 10)
    if t >= 28:
        return "短袖"
    if t >= 22:
        return "薄长袖"
    if t >= 16:
        return "薄外套"
    if t >= 8:
        return "夹克"
    if t >= 0:
        return "厚外套"
    return "羽绒服"


def temp_int(c10):
    return cdiv(c10 + 5, 10) if c10 >= 0 else -cdiv(-c10 + 5, 10)


def wind_dir_cn(deg):
    dirs = ["北风", "东北风", "东风", "东南风", "南风", "西南风", "西风", "西北风"]
    return dirs[((deg + 225) % 360) // 45]


def beaufort_from_kmh(kmh):
    lim = [1, 6, 12, 20, 29, 39, 50, 62, 75, 89, 103, 118]
    b = 0
    while b < 12 and kmh >= lim[b]:
        b += 1
    return b


def draw_rule(c, x, y, w):
    c.rect_fill(x, y, w, 2, INK)


# ---------------------------------------------------------------- 综合看板（照抄 render_daily_board）
def render_daily_board(c, now, w, wifi_online=True):
    """now: datetime；w: 天气样例字典（字段含义见 src/weather_client.h）。"""
    L, R = 16, c.w - 16
    wx = w["valid"]
    tvalid = True

    # 页眉：左「墨印 + 地点」，中间「M月D日 星期X」，右「更新 HH:MM」
    px_mid(c, L, 29, "墨印", 24, INK)
    city = w["city"]
    if city:
        px_mid(c, L + 58, 29, " " + city, 24, INK)
    line = "更新 %02d:%02d" % (now.hour, now.minute)
    px_right(c, R, 29, line, 24, INK)
    wd = now.weekday()  # 0=周一
    line = "%d月%d日 %s" % (now.month, now.day, WEEKDAY_FULL[wd])
    px_center(c, c.w // 2, 29, line, px_fit(line, 24, 220), INK)
    draw_rule(c, L, 46, c.w - 32)

    # 黄块 + 日期
    day = str(now.day)
    c.round_rect_fill(L, 56, 144, 112, 14, YEL)
    c.round_rect(L, 56, 144, 112, 14, 3, INK)
    px_center(c, L + 72, 112, day, 96, INK)

    # 大温度（最右）+ 天气图标/描述（左）
    if wx:
        tbuf = "%d°" % temp_int(w["temperature_c10"])
        temp_w = px_w(tbuf, 132)
        px_mid(c, R - temp_w, 104, tbuf, 132, INK)
    else:
        temp_w = px_w("--", 108)
        px_mid(c, R - temp_w, 100, "--", 108, INK)

    weather_glyph(c, 230, 86, 80, w["condition"] if wx else UNKNOWN)
    cn = condition_cn(w["condition"]) if wx else "等待更新"
    umb = umbrella_advice(w["condition"]) if wx else ""
    line = (cn + "·" + umb) if umb else cn
    maxw = (R - temp_w) - 176 - 8
    px_mid(c, 176, 148, line, px_fit(line, 48, maxw), RED)

    # 明细行 1：体感 / 湿度 / 风
    if wx:
        if w["feels_like_c10"] <= -999:
            line = "体感-- 湿度%d%%" % w["humidity"]
        else:
            line = "体感%d° 湿度%d%%" % (temp_int(w["feels_like_c10"]), w["humidity"])
        if w["wind_valid"]:
            line += " %s%d级" % (wind_dir_cn(w["wind_dir_deg"]), beaufort_from_kmh(w["wind_kmh"]))
    else:
        line = "体感-- 湿度--"
    px_mid(c, L, 188, line, px_fit(line, 36, R - L), INK)

    # 明细行 2：降水概率 / 穿衣 / 空气质量
    if wx:
        line = "降水%d%% %s" % (w["today_pop"], dress_advice(w["temperature_c10"]))
        if w["aqi_valid"]:
            line += " 空气%d" % w["aqi"]
        else:
            line += " 空气--"
    else:
        line = "降水-- 穿衣-- 空气--"
    px_mid(c, L, 226, line, px_fit(line, 36, R - L), INK)
    draw_rule(c, L, 248, c.w - 32)

    # 分时天气：8 段
    colw = (R - L) // 8
    for i in range(8):
        cx = L + colw * i + colw // 2
        hl = "现在" if i == 0 else "%d时" % ((now.hour + i * 3) % 24)
        px_center(c, cx, 267, hl, px_fit(hl, 24, colw - 4), INK)
        if i < w["hourly_count"]:
            line = "%d°" % temp_int(w["hourly_temp_c10"][i])
            px_center(c, cx, 312, line, px_fit(line, 48, colw - 4), INK)
            v = "%d%%" % w["hourly_pop"][i]
            px_center(c, cx, 359, v, px_fit(v, 36, colw - 4), RED)
        else:
            px_center(c, cx, 312, "--", 48, INK)
    draw_rule(c, L, 382, c.w - 32)

    # 未来 3 天
    colw = (R - L) // 3
    labels = ["明天", "后天", "大后天"]
    for i in range(3):
        cx = L + colw * i + colw // 2
        if i < 2:
            have = w["fc_valid"]
            hi, lo = w["fc_hi_c10"][i], w["fc_lo_c10"][i]
            cond, pop = w["fc_cond"][i], w["fc_pop"][i]
        else:
            have = w["day3_valid"]
            hi, lo = w["day3_hi_c10"], w["day3_lo_c10"]
            cond, pop = w["day3_cond"], w["day3_pop"]
        px_center(c, cx, 411, labels[i], px_fit(labels[i], 36, colw - 8), INK)
        if have:
            weather_glyph(c, cx, 458, 72, cond)
            line = "%d~%d°" % (temp_int(hi), temp_int(lo))
            px_center(c, cx, 516, line, px_fit(line, 48, colw - 8), INK)
            line = "%s %d%%" % (condition_cn(cond), pop)
            px_center(c, cx, 561, line, px_fit(line, 36, colw - 8), INK)
        else:
            px_center(c, cx, 516, "--", 48, INK)
    draw_rule(c, L, 582, c.w - 32)

    # 一周条
    x0, x1 = 16, c.w - 16
    cell = (x1 - x0) // 7
    monday = now - timedelta(days=wd)
    for i in range(7):
        dd = monday + timedelta(days=i)
        cx = x0 + i * cell + cell // 2
        col = RED if i >= 5 else INK
        px_center(c, cx, 601, WEEKDAY_CN[i], 24, col)
        digits = str(dd.day)
        nw = px_w(digits, 36)
        if i == wd:
            c.round_rect_fill(cx - nw // 2 - 12, 644 - 22, nw + 24, 48, 14, YEL)
        px_center(c, cx, 644, digits, 36, INK)

    # 底部：农历 / 节气倒计时 / 节日倒计时 + 日出日落 / 周数 + 在线
    yy, mo, dd = now.year, now.month, now.day
    lu = almanac_lunar(yy, mo, dd)
    if lu["month"] > 0:
        line = "农历" + LUNAR_MONTH[lu["month"]] + LUNAR_DAY[lu["day"]]
        if lu["jieqi"]:
            line += " " + lu["jieqi"] + "今日"
        else:
            tn, td = almanac_next_term(yy, mo, dd)
            if tn:
                line += " %s%d天" % (tn, td)
    else:
        line = "农历--"
    px_mid(c, L, 681, line, px_fit(line, 36, R - L), INK)

    fname = almanac_festival(yy, mo, dd, lu)
    if fname:
        line = "今天" + fname
    else:
        fn, fd = almanac_next_festival(yy, mo, dd)
        line = ("%s%d天" % (fn, fd)) if fn else ""
    if w["sun_valid"]:
        v = "日出%02d:%02d日落%02d:%02d" % (w["sunrise_h"], w["sunrise_m"], w["sunset_h"], w["sunset_m"])
    else:
        v = "日出--:--日落--:--"
    if line:
        line += v
        px_mid(c, L, 719, line, px_fit(line, 36, R - L), INK)
    else:
        px_mid(c, L, 719, v, px_fit(v, 36, R - L), INK)

    yday0 = (now.date() - date(yy, 1, 1)).days
    week = (yday0 - wd + 10) // 7
    px_mid(c, L + 16, 748, "第%d周" % week, 24, INK)
    px_right(c, R - 16, 748, "在线" if wifi_online else "未连接", 24, INK if wifi_online else RED)


# ---------------------------------------------------------------- 示例数据（通用样本，不含隐私）
SAMPLE_WEATHER = {
    "valid": True,
    "city": "北京",
    "temperature_c10": 60,        # 6°
    "feels_like_c10": 30,         # 体感 3°
    "humidity": 62,
    "condition": RAIN,            # 雨（红字 + 带伞）
    "today_pop": 70,              # 降水 70%
    "wind_valid": True,
    "wind_kmh": 16,               # 3 级
    "wind_dir_deg": 180,          # 东北风
    "aqi_valid": True,
    "aqi": 45,
    "hourly_count": 8,
    "hourly_temp_c10": [60, 70, 80, 90, 80, 70, 60, 50],
    "hourly_pop": [60, 50, 40, 30, 20, 10, 10, 0],
    "fc_valid": True,
    "fc_hi_c10": [90, 100],
    "fc_lo_c10": [10, 20],
    "fc_cond": [PARTLY_CLOUDY, CLEAR],
    "fc_pop": [10, 0],
    "day3_valid": True,
    "day3_hi_c10": 80,
    "day3_lo_c10": 0,
    "day3_cond": OVERCAST,
    "day3_pop": 30,
    "sun_valid": True,
    "sunrise_h": 7, "sunrise_m": 12,
    "sunset_h": 16, "sunset_m": 55,
}


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "docs", "images", "preview-tpl8-daily.png")
    from datetime import datetime
    now = datetime(2026, 12, 25, 9, 41)  # 固定示例时刻（星期五）
    c = Canvas(CANVAS_W, CANVAS_H)
    render_daily_board(c, now, SAMPLE_WEATHER)
    img = Image.new("RGB", (CANVAS_W, CANVAS_H))
    img.putdata([RGB[col] for row in c.px for col in row])
    img.save(out)
    print("wrote", out, img.size)


if __name__ == "__main__":
    main()
