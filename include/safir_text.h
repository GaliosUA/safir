#ifndef SAFIR_TEXT_H
#define SAFIR_TEXT_H

#include <stddef.h>
#include "safir_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Writes a recognized line as null-terminated UTF-8. Stops at a whole character when
 * max_buf is reached. Returns the number of bytes written (without the terminator).
 */
size_t safir_text_line_to_utf8(const SafirTextLine *line, char *out_buf, size_t max_buf);

/**
 * Joins adjacent OCR lines that look like a wrapped continuation of the same text.
 * Mutates `res` in place (may reduce line_count). This preserves per-char codepoints
 * and screen boxes, so lookup/segmentation can see words that were split across a
 * visual line break. Conservative: only joins when the boundary looks like a wrap
 * (no sentence-ending punctuation, not a hiragana/katakana boundary, spatially
 * adjacent, and combined chars fit).
 */
void safir_join_wrapped_lines(SafirOcrResult *res);

#ifdef __cplusplus
}
#endif

#endif /* SAFIR_TEXT_H */
