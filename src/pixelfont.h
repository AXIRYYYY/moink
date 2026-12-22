/* 像素字库（fusion-12px）：每个字 12px 栅格内的 1bpp 位图 + 步进/偏移。
   由 tools/gen_pixelfont.py 生成。绘制时按 em = 12*k 放大 k 倍（像素块）。 */
#ifndef MOINK_PIXELFONT_H
#define MOINK_PIXELFONT_H

#include <stdint.h>

typedef struct {
    uint32_t cp;
    uint16_t off;      /* 在 PIX_ROWS 中的起始行 */
    uint8_t  adv;      /* 步进（设计像素，1x） */
    uint8_t  w, h;     /* 位图宽高（设计像素，1x） */
    int8_t   x0, y0;   /* 相对文字原点(左/顶)的偏移（设计像素） */
} pix_glyph_t;

extern const uint16_t PIX_ROWS[];
extern const pix_glyph_t PIX_GLYPHS[];
extern const unsigned PIX_GLYPH_COUNT;

const pix_glyph_t *pixfont_lookup(uint32_t cp);

#include "manual_canvas.h"

/* 文本宽度（em 向上取到 12 的倍数，gap 固定传 2）。 */
int32_t pixfont_text_width(const char *s, int32_t em, int32_t gap);
/* 按中线绘制像素文本，返回结束 x。 */
int32_t pixfont_text_midline(const manual_canvas_t *c, int32_t x, int32_t mid_y,
                             const char *s, int32_t em, uint8_t color);

#endif
