/*
 * core/layout/safir_region_suggest.c
 *
 * Textbox guess from one full-screen scan (see include/safir_region_suggest.h).
 */
#include "safir_region_suggest.h"
#include <string.h>

#define SCREEN_W 1280
#define SCREEN_H 720
#define MIN_LINE_H 14   /* smaller is furigana or UI noise */
#define MAX_LINE_H 110  /* larger is a title or logo */
#define MIN_JP_CHARS 4  /* a group with less is not dialogue */
#define MIN_BOX_H 48

typedef struct {
    int x0, y0, x1, y1;
    int jp;
} Line;

static bool is_jp(uint32_t cp) {
    return (cp >= 0x3040 && cp <= 0x30FF) || (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF);
}

static int imax(int a, int b) { return a > b ? a : b; }
static int imin(int a, int b) { return a < b ? a : b; }

/* Does b (below a) continue a's block? */
static bool joins(const Line *first, const Line *a, const Line *b) {
    const int ha = a->y1 - a->y0, hb = b->y1 - b->y0;
    const int gap = b->y0 - a->y1;
    if (gap > imax(ha, hb)) return false;
    if (ha > 2 * hb || hb > 2 * ha) return false;
    const bool overlap = b->x0 < a->x1 && a->x0 < b->x1;
    const int dx = b->x0 - first->x0;
    return overlap || (dx < 0 ? -dx : dx) <= SCREEN_W / 24;
}

/* Does b (right-to-left next after a) continue a's column block? Columns are in
 * reading order (rightmost first): b sits left of a, widths are glyph sizes. */
static bool joins_tate(const Line *first, const Line *a, const Line *b) {
    const int wa = a->x1 - a->x0, wb = b->x1 - b->x0;
    const int gap = a->x0 - b->x1;
    if (gap > imax(wa, wb)) return false;
    if (wa > 2 * wb || wb > 2 * wa) return false;
    const bool overlap = b->y0 < a->y1 && a->y0 < b->y1;
    const int dy = b->y0 - first->y0;
    return overlap || (dy < 0 ? -dy : dy) <= SCREEN_H / 24;
}

/* Tategaki transpose of safir_region_suggest below: columns instead of lines,
 * sorted by right edge descending; the box keeps the first column's right edge
 * (reading starts there) and opens toward the left edge of the screen. */
static bool region_suggest_tate(const SafirOcrResult *res, SafirRect *out) {
    Line cols[SAFIR_MAX_LINES_PER_BOX];
    int n = 0;
    for (unsigned l = 0; l < res->line_count && l < SAFIR_MAX_LINES_PER_BOX; ++l) {
        const SafirTextLine *t = &res->lines[l];
        if (t->char_count == 0) continue;
        Line ln = { SCREEN_W, SCREEN_H, 0, 0, 0 };
        for (unsigned k = 0; k < t->char_count; ++k) {
            const SafirRect *b = &t->chars[k].screen_box;
            ln.x0 = imin(ln.x0, b->x);
            ln.y0 = imin(ln.y0, b->y);
            ln.x1 = imax(ln.x1, b->x + b->w);
            ln.y1 = imax(ln.y1, b->y + b->h);
            if (is_jp(t->chars[k].codepoint)) ln.jp++;
        }
        const int w = ln.x1 - ln.x0, h = ln.y1 - ln.y0;
        if (w < MIN_LINE_H || w > MAX_LINE_H || h < w || ln.y1 <= ln.y0) continue;
        /* insertion by right edge, descending (reading order) */
        int i = n++;
        while (i > 0 && cols[i - 1].x1 < ln.x1) {
            cols[i] = cols[i - 1];
            --i;
        }
        cols[i] = ln;
    }
    if (n == 0) return false;

    int best_start = -1, best_end = -1, best_jp = 0;
    for (int s = 0; s < n;) {
        int e = s + 1, jp = cols[s].jp;
        while (e < n && joins_tate(&cols[s], &cols[e - 1], &cols[e])) jp += cols[e++].jp;
        if (jp > best_jp) {
            best_jp = jp;
            best_start = s;
            best_end = e;
        }
        s = e;
    }
    if (best_start < 0 || best_jp < MIN_JP_CHARS) return false;

    /* Median column width and column pitch of the group. */
    int ws[SAFIR_MAX_LINES_PER_BOX], m = 0;
    for (int i = best_start; i < best_end; ++i) {
        int w = cols[i].x1 - cols[i].x0, j = m++;
        while (j > 0 && ws[j - 1] > w) { ws[j] = ws[j - 1]; --j; }
        ws[j] = w;
    }
    const int med = ws[m / 2];
    const int count = best_end - best_start;
    int pitch = med * 3 / 2;
    if (count >= 2) pitch = (cols[best_start].x1 - cols[best_end - 1].x1) / (count - 1);
    if (pitch < med) pitch = med;

    int y0 = SCREEN_H, y1 = 0;
    for (int i = best_start; i < best_end; ++i) {
        y0 = imin(y0, cols[i].y0);
        y1 = imax(y1, cols[i].y1);
    }
    /* First column at the right: pad right by half a glyph, later columns run
     * further left than this one, so keep the right edge and open the left side
     * to near the screen edge; keep the top edge and open downward likewise. */
    int x1 = cols[best_start].x1 + med / 2;
    int x0 = cols[best_end - 1].x0 - med / 2;
    if (count < 3) x0 -= (3 - count) * pitch; /* room for a longer message than this one */
    y0 = imax(0, y0 - med);
    y1 = imax(y1 + med, SCREEN_H - imin(y0, 96));
    x0 = imax(0, x0);
    x1 = imin(SCREEN_W, x1);
    y1 = imin(SCREEN_H, y1);
    if (x1 - x0 < MIN_BOX_H) x0 = imax(0, x1 - MIN_BOX_H);
    x0 &= ~1;
    y0 &= ~1;
    out->x = (uint16_t)x0;
    out->y = (uint16_t)y0;
    out->w = (uint16_t)((x1 - x0) & ~1);
    out->h = (uint16_t)((y1 - y0) & ~1);
    return out->w > 0 && out->h > 0;
}

bool safir_region_suggest(const SafirOcrResult *res, SafirRect *out) {
    if (!res || !out) return false;
    if (res->text_direction == SAFIR_TEXT_TATE) return region_suggest_tate(res, out);
    Line lines[SAFIR_MAX_LINES_PER_BOX];
    int n = 0;
    for (unsigned l = 0; l < res->line_count && l < SAFIR_MAX_LINES_PER_BOX; ++l) {
        const SafirTextLine *t = &res->lines[l];
        if (t->char_count == 0) continue;
        Line ln = { SCREEN_W, SCREEN_H, 0, 0, 0 };
        for (unsigned k = 0; k < t->char_count; ++k) {
            const SafirRect *b = &t->chars[k].screen_box;
            ln.x0 = imin(ln.x0, b->x);
            ln.y0 = imin(ln.y0, b->y);
            ln.x1 = imax(ln.x1, b->x + b->w);
            ln.y1 = imax(ln.y1, b->y + b->h);
            if (is_jp(t->chars[k].codepoint)) ln.jp++;
        }
        const int h = ln.y1 - ln.y0;
        if (h < MIN_LINE_H || h > MAX_LINE_H || ln.x1 <= ln.x0) continue;
        /* insertion by top edge */
        int i = n++;
        while (i > 0 && lines[i - 1].y0 > ln.y0) {
            lines[i] = lines[i - 1];
            --i;
        }
        lines[i] = ln;
    }
    if (n == 0) return false;

    int best_start = -1, best_end = -1, best_jp = 0;
    for (int s = 0; s < n;) {
        int e = s + 1, jp = lines[s].jp;
        while (e < n && joins(&lines[s], &lines[e - 1], &lines[e])) jp += lines[e++].jp;
        if (jp > best_jp) {
            best_jp = jp;
            best_start = s;
            best_end = e;
        }
        s = e;
    }
    if (best_start < 0 || best_jp < MIN_JP_CHARS) return false;

    /* Median line height and line pitch of the group. */
    int hs[SAFIR_MAX_LINES_PER_BOX], m = 0;
    for (int i = best_start; i < best_end; ++i) {
        int h = lines[i].y1 - lines[i].y0, j = m++;
        while (j > 0 && hs[j - 1] > h) { hs[j] = hs[j - 1]; --j; }
        hs[j] = h;
    }
    const int med = hs[m / 2];
    const int count = best_end - best_start;
    int pitch = med * 3 / 2;
    if (count >= 2) pitch = (lines[best_end - 1].y0 - lines[best_start].y0) / (count - 1);
    if (pitch < med) pitch = med;

    int x0 = SCREEN_W, x1 = 0;
    for (int i = best_start; i < best_end; ++i) {
        x0 = imin(x0, lines[i].x0);
        x1 = imax(x1, lines[i].x1);
    }
    int y0 = lines[best_start].y0 - med / 2;
    int y1 = lines[best_end - 1].y1 + med / 2;
    if (count < 3) y1 += (3 - count) * pitch; /* room for a longer message than this one */
    /* Later messages run further right than this one (the left edge is where every line
     * starts): keep the left edge, open the right side to near the screen edge. */
    x0 = imax(0, x0 - med);
    x1 = imax(x1 + med, SCREEN_W - imin(x0, 96));
    y0 = imax(0, y0);
    x1 = imin(SCREEN_W, x1);
    y1 = imin(SCREEN_H, y1);
    if (y1 - y0 < MIN_BOX_H) y0 = imax(0, y1 - MIN_BOX_H);
    x0 &= ~1;
    y0 &= ~1;
    out->x = (uint16_t)x0;
    out->y = (uint16_t)y0;
    out->w = (uint16_t)((x1 - x0) & ~1);
    out->h = (uint16_t)((y1 - y0) & ~1);
    return out->w > 0 && out->h > 0;
}
