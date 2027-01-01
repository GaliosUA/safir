#include "safir_text.h"

#include <string.h>

static size_t codepoint_to_utf8(uint32_t cp, char *out) {
    if (cp <= 0x7F) {
        out[0] = (char)cp;
        return 1;
    } else if (cp <= 0x7FF) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    } else if (cp <= 0xFFFF) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    } else if (cp <= 0x10FFFF) {
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (char)(0x80 | (cp & 0x3F));
        return 4;
    }
    return 0;
}

size_t safir_text_line_to_utf8(const SafirTextLine *line, char *out_buf, size_t max_buf) {
    if (!line || !out_buf || max_buf == 0) return 0;
    size_t out_idx = 0;
    for (uint16_t i = 0; i < line->char_count; ++i) {
        char buf[4];
        size_t n = codepoint_to_utf8(line->chars[i].codepoint, buf);
        if (out_idx + n >= max_buf) break;
        for (size_t b = 0; b < n; ++b) out_buf[out_idx++] = buf[b];
    }
    out_buf[out_idx] = '\0';
    return out_idx;
}

static bool is_space_cp(uint32_t cp) {
    return cp == ' ' || cp == '\t' || cp == 0x3000; /* ASCII / ideographic space */
}

static bool is_closer_cp(uint32_t cp) {
    return cp == 0x300D /* 」 */ || cp == 0x300F /* 』 */ || cp == 0xFF09 /* ） */ ||
           cp == 0x3011 /* 】 */ || cp == 0x300B /* 》 */ || cp == 0x3009 /* 〉 */ ||
           cp == '"' || cp == '\'' || cp == 0x201D /* ” */ || cp == 0x2019 /* ’ */;
}

static bool is_sentence_terminal_cp(uint32_t cp) {
    return cp == 0x3002 /* 。 */ || cp == 0xFF01 /* ！ */ || cp == 0xFF1F /* ？ */ ||
           cp == '!' || cp == '?' || cp == 0x2026 /* … */ || cp == 0x2025 /* ‥ */ ||
           cp == 0xFF0E /* ． */;
}

static bool is_hiragana_cp(uint32_t cp) {
    return cp >= 0x3041 && cp <= 0x309F;
}

static bool is_katakana_cp(uint32_t cp) {
    return (cp >= 0x30A1 && cp <= 0x30FF) || (cp >= 0x31F0 && cp <= 0x31FF) ||
           (cp >= 0xFF66 && cp <= 0xFF9D);
}

/* Hiragana and katakana almost never split one word across a visual line
 * break; such a boundary is usually a new word/term (e.g. "...である" /
 * "シュバルツバース"). Reject joins in either direction. */
static bool line_crosses_kana_script(const SafirTextLine *cur, const SafirTextLine *next) {
    if (!cur || !next) return false;
    int i = (int)cur->char_count - 1;
    while (i >= 0 && is_space_cp(cur->chars[i].codepoint)) i--;
    int j = 0;
    while (j < (int)next->char_count && is_space_cp(next->chars[j].codepoint)) j++;
    if (i < 0 || j >= (int)next->char_count) return false;
    uint32_t tail = cur->chars[i].codepoint;
    uint32_t head = next->chars[j].codepoint;
    return (is_hiragana_cp(tail) && is_katakana_cp(head)) ||
           (is_katakana_cp(tail) && is_hiragana_cp(head));
}

/* Last non-space char, skipping trailing closers so "です。」" counts as terminal. */
static bool line_ends_sentence(const SafirTextLine *line) {
    if (!line || line->char_count == 0) return false;
    int i = (int)line->char_count - 1;
    while (i >= 0 && is_space_cp(line->chars[i].codepoint)) i--;
    /* skip closing brackets/quotes */
    int j = i;
    while (j >= 0 && is_closer_cp(line->chars[j].codepoint)) j--;
    if (j >= 0 && is_sentence_terminal_cp(line->chars[j].codepoint)) return true;
    /* A bare closer at end (no terminal before it) is ambiguous; don't treat as sentence end. */
    (void)i;
    return false;
}

static bool line_has_boxes(const SafirTextLine *line) {
    if (!line) return false;
    for (uint16_t i = 0; i < line->char_count; ++i) {
        if (line->chars[i].screen_box.w > 0 && line->chars[i].screen_box.h > 0) return true;
    }
    return false;
}

static void line_bbox(const SafirTextLine *line, int *x0, int *y0, int *x1, int *y1, int *avg_h, int *avg_w) {
    int lx0 = 0x7fff, ly0 = 0x7fff, lx1 = -1, ly1 = -1;
    int sum_h = 0, sum_w = 0, n = 0;
    for (uint16_t i = 0; i < line->char_count; ++i) {
        const SafirRect *b = &line->chars[i].screen_box;
        if (b->w == 0 || b->h == 0) continue;
        int bx0 = (int)b->x;
        int by0 = (int)b->y;
        int bx1 = bx0 + (int)b->w;
        int by1 = by0 + (int)b->h;
        if (bx0 < lx0) lx0 = bx0;
        if (by0 < ly0) ly0 = by0;
        if (bx1 > lx1) lx1 = bx1;
        if (by1 > ly1) ly1 = by1;
        sum_h += (int)b->h;
        sum_w += (int)b->w;
        n++;
    }
    if (n == 0) { lx0 = ly0 = 0; lx1 = ly1 = -1; }
    *x0 = lx0; *y0 = ly0; *x1 = lx1; *y1 = ly1;
    *avg_h = n ? (sum_h / n) : 0;
    *avg_w = n ? (sum_w / n) : 0;
}

static bool lines_spatially_adjacent(const SafirTextLine *cur, const SafirTextLine *next, uint8_t text_direction) {
    if (!line_has_boxes(cur) || !line_has_boxes(next)) {
        /* No geometry: allow join based on punctuation/length only. */
        return true;
    }
    int cx0, cy0, cx1, cy1, ch, cw;
    int nx0, ny0, nx1, ny1, nh, nw;
    line_bbox(cur, &cx0, &cy0, &cx1, &cy1, &ch, &cw);
    line_bbox(next, &nx0, &ny0, &nx1, &ny1, &nh, &nw);
    if (cx1 < cx0 || nx1 < nx0) return true;

    int avg_h = (ch + nh) / 2;
    int avg_w = (cw + nw) / 2;
    if (avg_h <= 0) avg_h = 16;
    if (avg_w <= 0) avg_w = 16;

    if (text_direction == SAFIR_TEXT_TATE) {
        /* Columns in reading order: current is right, next is left. */
        int gap_x = cx0 - nx1;
        if (gap_x < -(avg_w * 2) || gap_x > avg_w * 3) return false;
        int overlap_y = (cy1 < ny1 ? cy1 : ny1) - (cy0 > ny0 ? cy0 : ny0);
        int min_h = (cy1 - cy0 < ny1 - ny0) ? (cy1 - cy0) : (ny1 - ny0);
        if (min_h > 0 && overlap_y < min_h / 4) return false;
        return true;
    }

    /* Yoko: next line below current. */
    int gap_y = ny0 - cy1;
    if (gap_y < -(avg_h / 3) || gap_y > avg_h * 2) return false;
    int overlap_x = (cx1 < nx1 ? cx1 : nx1) - (cx0 > nx0 ? cx0 : nx0);
    int min_w = (cx1 - cx0 < nx1 - nx0) ? (cx1 - cx0) : (nx1 - nx0);
    if (min_w > 0 && overlap_x < min_w / 4) return false;
    return true;
}

static bool should_join_lines(const SafirTextLine *cur, const SafirTextLine *next, uint8_t text_direction) {
    if (!cur || !next) return false;
    if (cur->char_count == 0 || next->char_count == 0) return false;
    if ((unsigned)cur->char_count + (unsigned)next->char_count > SAFIR_MAX_CHARS_PER_LINE) return false;
    if (line_ends_sentence(cur)) return false;
    if (line_crosses_kana_script(cur, next)) return false;
    if (!lines_spatially_adjacent(cur, next, text_direction)) return false;
    return true;
}

void safir_join_wrapped_lines(SafirOcrResult *res) {
    if (!res || res->line_count < 2) return;
    uint16_t i = 0;
    while (i + 1 < res->line_count) {
        SafirTextLine *cur = &res->lines[i];
        SafirTextLine *next = &res->lines[i + 1];
        if (!should_join_lines(cur, next, res->text_direction)) {
            i++;
            continue;
        }
        /* Append next chars onto cur (preserve per-char boxes/confidence). */
        uint16_t ncopy = next->char_count;
        if ((unsigned)cur->char_count + (unsigned)ncopy > SAFIR_MAX_CHARS_PER_LINE) {
            ncopy = (uint16_t)(SAFIR_MAX_CHARS_PER_LINE - cur->char_count);
        }
        if (ncopy == 0) { i++; continue; }
        memcpy(&cur->chars[cur->char_count], &next->chars[0], (size_t)ncopy * sizeof(SafirCharBox));
        cur->char_count = (uint16_t)(cur->char_count + ncopy);
        /* dhash is no longer representative; clear it (cache won't match a joined line anyway). */
        cur->dhash = 0;

        /* Remove next line by shifting remaining lines down. */
        for (uint16_t j = i + 1; j + 1 < res->line_count; ++j) {
            res->lines[j] = res->lines[j + 1];
        }
        /* Clear the now-unused last slot. */
        memset(&res->lines[res->line_count - 1], 0, sizeof(SafirTextLine));
        res->line_count--;
        /* Do not increment i: the merged line may join with the following line too. */
    }
    /* Result dhash covers the whole set; it was already computed by OCR. Leave as-is/cached flag unchanged. */
}
