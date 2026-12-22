#include "pixelfont.h"
#include "manual_canvas.h"

#include <string.h>

const pix_glyph_t *pixfont_lookup(uint32_t cp)
{
    int lo = 0, hi = (int)PIX_GLYPH_COUNT - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const uint32_t c = PIX_GLYPHS[mid].cp;
        if (c == cp) return &PIX_GLYPHS[mid];
        if (c < cp) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

static uint32_t utf8_next(const char **pp)
{
    const unsigned char *p = (const unsigned char *)*pp;
    uint32_t cp = *p++;
    if (cp >= 0xF0) {
        cp = (uint32_t)(cp & 0x07) << 18 | (uint32_t)(p[0] & 0x3F) << 12 |
             (uint32_t)(p[1] & 0x3F) << 6 | (uint32_t)(p[2] & 0x3F);
        p += 3;
    } else if (cp >= 0xE0) {
        cp = (uint32_t)(cp & 0x0F) << 12 | (uint32_t)(p[0] & 0x3F) << 6 |
             (uint32_t)(p[1] & 0x3F);
        p += 2;
    } else if (cp >= 0xC0) {
        cp = (uint32_t)(cp & 0x1F) << 6 | (uint32_t)(p[0] & 0x3F);
        p += 1;
    }
    *pp = (const char *)p;
    return cp;
}

static int pix_k(int32_t em)
{
    int k = (em + 6) / 12;      /* 四舍五入到 12 的倍数，最少 1 像素 */
    return k < 1 ? 1 : k;
}

int32_t pixfont_text_width(const char *s, int32_t em, int32_t gap)
{
    int k = pix_k(em);
    int32_t w = 0;
    const char *p = s ? s : "";
    while (*p) {
        const uint32_t cp = utf8_next(&p);
        if (cp == '\n') continue;
        const pix_glyph_t *g = pixfont_lookup(cp);
        if (g) w += (int32_t)g->adv * k + gap;
        else   w += 12 * k + gap;
    }
    return w;
}

/* 沿中线绘制：以汉字/数字的墨迹中心（设计 row 8.5）对齐 mid_y。 */
int32_t pixfont_text_midline(const manual_canvas_t *c, int32_t x, int32_t mid_y,
                             const char *s, int32_t em, uint8_t color)
{
    const int k = pix_k(em);
    const int32_t vtop = mid_y - (17 * k) / 2;   /* 设计 row 0 对应的屏幕 y */
    const char *p = s ? s : "";
    while (*p) {
        const uint32_t cp = utf8_next(&p);
        if (cp == '\n') continue;
        const pix_glyph_t *g = pixfont_lookup(cp);
        if (!g) { x += 12 * k; continue; }
        for (uint8_t row = 0; row < g->h; row++) {
            const uint16_t bits = PIX_ROWS[g->off + row];
            if (!bits) continue;
            for (uint8_t col = 0; col < g->w; col++) {
                if (!(bits & (uint16_t)(1u << (15 - col)))) continue;
                const int32_t sx = x + (g->x0 + col) * k;
                const int32_t sy = vtop + (g->y0 + row) * k;
                manual_canvas_rect_fill(c, sx, sy, k, k, color);
            }
        }
        x += (int32_t)g->adv * k + 2;
    }
    return x;
}
