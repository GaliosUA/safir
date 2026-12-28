/*
 * core/anki/safir_anki.c
 *
 * AnkiConnect cards and requests (see include/safir_anki.h), byte for byte the output of
 * vnreader's anki.cpp: html() escaping, escape_into() JSON strings, split_senses() numbering.
 */
#include "safir_anki.h"
#include "safir_dict.h" /* SAFIR_POS_* bits for the definition header */

#include <stdio.h>
#include <string.h>

typedef struct {
    char *p;
    size_t cap, len;
    bool full;
} Buf;

static void buf_init(Buf *b, char *p, size_t cap) {
    b->p = p;
    b->cap = cap;
    b->len = 0;
    b->full = cap == 0;
    if (cap) p[0] = '\0';
}

static void put_n(Buf *b, const char *s, size_t n) {
    if (b->full) return;
    if (b->len + n + 1 > b->cap) {
        b->full = true;
        return;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = '\0';
}

static void put(Buf *b, const char *s) { put_n(b, s, strlen(s)); }

/* vnreader html(): & < > " escaped, newline -> <br>. */
static void put_html_n(Buf *b, const char *s, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        switch (s[i]) {
        case '&': put(b, "&amp;"); break;
        case '<': put(b, "&lt;"); break;
        case '>': put(b, "&gt;"); break;
        case '"': put(b, "&quot;"); break;
        case '\n': put(b, "<br>"); break;
        default: put_n(b, &s[i], 1);
        }
    }
}

static void put_html(Buf *b, const char *s) { put_html_n(b, s, strlen(s)); }

static size_t utf8_enc(uint32_t cp, char out[4]) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static void put_html_cps(Buf *b, const uint32_t *cps, size_t from, size_t to) {
    char u[4];
    for (size_t i = from; i < to; ++i) {
        const size_t n = utf8_enc(cps[i], u);
        put_html_n(b, u, n);
    }
}

/* vnreader escape_into(): a JSON string; " and \ escaped, control characters -> space. */
static void put_json(Buf *b, const char *s) {
    put(b, "\"");
    for (; *s; ++s) {
        if (*s == '"' || *s == '\\') {
            put(b, "\\");
            put_n(b, s, 1);
        } else if ((unsigned char)*s < 0x20) {
            put(b, " ");
        } else {
            put_n(b, s, 1);
        }
    }
    put(b, "\"");
}

static void field(Buf *b, const char *name, const char *value) {
    put_json(b, name);
    put(b, ":");
    put_json(b, value);
}

void safir_anki_settings_default(SafirAnkiSettings *s) {
    memset(s, 0, sizeof(*s));
    snprintf(s->deck, sizeof(s->deck), "Safir");
    snprintf(s->model, sizeof(s->model), "Basic");
    snprintf(s->front, sizeof(s->front), "Front");
    snprintf(s->back, sizeof(s->back), "Back");
    s->audio = true;
    s->check_duplicates = true;
}

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

static bool is_json_object(const char *s, size_t n); /* defined below */

/* Length of a leading "N) " (vnreader strip_number), or 0. */
static size_t number_prefix(const char *s, size_t n) {
    size_t j = 0;
    while (j < n && is_digit(s[j])) ++j;
    return (j > 0 && j + 1 < n && s[j] == ')' && s[j + 1] == ' ') ? j + 2 : 0;
}

bool safir_anki_card(const char *headword, const char *reading, const char *gloss, const uint32_t *line,
                     size_t line_len, size_t start, size_t matched, const char *source, char *front,
                     size_t front_cap, char *back, size_t back_cap) {
    Buf f, b;
    buf_init(&f, front, front_cap);
    buf_init(&b, back, back_cap);
    put_html(&f, headword ? headword : "");
    if (reading && reading[0] && strcmp(reading, headword ? headword : "") != 0) {
        put_html(&b, reading);
        put(&b, "<br>");
    }

    /* Senses: the glossary is split before every " N) " (vnreader senses()). */
    const char *g = gloss ? gloss : "";
    const size_t gn = strlen(g);
    size_t cuts[64], nc = 0, begin = 0;
    cuts[nc++] = 0;
    for (size_t i = 1; i + 2 < gn && nc < 63; ++i) {
        if (g[i - 1] != ' ' || !(g[i] >= '1' && g[i] <= '9')) continue;
        size_t j = i;
        while (j < gn && is_digit(g[j])) ++j;
        if (j + 1 < gn && g[j] == ')' && g[j + 1] == ' ') cuts[nc++] = i;
    }
    for (size_t k = 0; k < nc; ++k) {
        begin = cuts[k];
        size_t end = k + 1 < nc ? cuts[k + 1] - 1 : gn; /* the space before " N) " is dropped */
        const size_t skip = number_prefix(g + begin, end - begin);
        if (nc > 1) {
            char num[16];
            snprintf(num, sizeof(num), "%u. ", (unsigned)(k + 1));
            put(&b, num);
        }
        /* "; " between glosses -> " | " (vnreader senses()) */
        const char *t = g + begin + skip, *te = g + end;
        while (t < te) {
            const char *semi = t;
            while (semi + 1 < te && !(semi[0] == ';' && semi[1] == ' ')) ++semi;
            if (semi + 1 >= te) {
                put_html_n(&b, t, (size_t)(te - t));
                break;
            }
            put_html_n(&b, t, (size_t)(semi - t));
            put(&b, " | ");
            t = semi + 2;
        }
        put(&b, "<br>");
    }

    if (line && line_len > 0 && start < line_len) {
        size_t end = start + (matched > 0 ? matched : 1);
        if (end > line_len) end = line_len;
        put(&b, "<br>");
        put_html_cps(&b, line, 0, start);
        put(&b, "<b>");
        put_html_cps(&b, line, start, end);
        put(&b, "</b>");
        put_html_cps(&b, line, end, line_len);
    }
    if (source && source[0]) {
        put(&b, "<br><small>");
        put_html(&b, source);
        put(&b, "</small>");
    }
    return !f.full && !b.full;
}

size_t safir_anki_add_note_request2(const SafirAnkiSettings *s, const char *front, const char *back, char *out,
                                    size_t cap, bool create_deck) {
    Buf r;
    buf_init(&r, out, cap);
    if (create_deck) {
        put(&r, "{\"action\":\"multi\",\"version\":6,");
        if (s->key[0]) {
            field(&r, "key", s->key);
            put(&r, ",");
        }
        put(&r, "\"params\":{\"actions\":[{\"action\":\"createDeck\",\"version\":6,\"params\":{");
        field(&r, "deck", s->deck);
        put(&r, "}},{\"action\":\"addNote\",\"version\":6,\"params\":{\"note\":{");
    } else {
        put(&r, "{\"action\":\"addNote\",\"version\":6,");
        if (s->key[0]) {
            field(&r, "key", s->key);
            put(&r, ",");
        }
        put(&r, "\"params\":{\"note\":{");
    }
    field(&r, "deckName", s->deck);
    put(&r, ",");
    field(&r, "modelName", s->model);
    put(&r, ",\"fields\":{");
    field(&r, s->front, front);
    put(&r, ",");
    field(&r, s->back, back);
    put(&r, "},\"options\":{\"allowDuplicate\":false,\"duplicateScope\":\"deck\"},\"tags\":[\"safir\"]}");
    put(&r, create_deck ? "}}]}}" : "}}");
    return r.full ? 0 : r.len;
}

size_t safir_anki_add_note_request(const SafirAnkiSettings *s, const char *front, const char *back, char *out,
                                   size_t cap) {
    return safir_anki_add_note_request2(s, front, back, out, cap, true);
}

/* Duplicate probe: canAddNotes with ONLY the first field (the expression for Kiku, the
 * front field otherwise), so Anki's own duplicate criteria apply to the expression
 * alone. 0 when the request does not fit. */
size_t safir_anki_can_add_request(const SafirAnkiSettings *s, const char *first_field, const char *first_value,
                                  char *out, size_t cap) {
    Buf r;
    buf_init(&r, out, cap);
    put(&r, "{\"action\":\"canAddNotes\",\"version\":6,");
    if (s->key[0]) {
        field(&r, "key", s->key);
        put(&r, ",");
    }
    put(&r, "\"params\":{\"notes\":[{\"deckName\":");
    put_json(&r, s->deck);
    put(&r, ",\"modelName\":");
    put_json(&r, s->model);
    put(&r, ",\"fields\":{");
    field(&r, first_field, first_value);
    /* options+tags are load-bearing: AnkiconnectAndroid's NoteRequest parser NPEs
     * without them (verified live: minimal note -> error -> fail-open -> dupe sent). */
    put(&r, "},\"options\":{\"allowDuplicate\":false,\"duplicateScope\":\"deck\"},\"tags\":[\"safir\"]}]}}");
    return r.full ? 0 : r.len;
}

/* canAddNotes reply for one note: 1 = would add, 0 = anki says duplicate, -1 = unknown
 * (non-200, error present, or unparseable: callers fail open and send anyway). */
int safir_anki_parse_can_add(int status, const char *body, size_t len) {
    if (status != 200 || !body || !is_json_object(body, len)) return -1;
    for (size_t i = 0; i + 7 <= len; ++i) {
        if (memcmp(body + i, "\"error\"", 7) != 0) continue;
        size_t j = i + 7;
        while (j < len && (body[j] == ' ' || body[j] == ':')) ++j;
        if (j + 4 <= len && memcmp(body + j, "null", 4) != 0) return -1; /* an error string is present */
        break;
    }
    const char *res = NULL;
    for (size_t i = 0; i + 8 <= len; ++i)
        if (memcmp(body + i, "\"result\"", 8) == 0) { res = body + i + 8; break; }
    if (!res) return -1;
    const size_t left = len - (size_t)(res - body);
    for (size_t i = 0; i + 4 <= left; ++i) {
        if (memcmp(res + i, "true", 4) == 0) return 1;
        if (memcmp(res + i, "fals", 4) == 0) return 0;
    }
    return -1;
}

const char *safir_anki_version_request(void) { return "{\"action\":\"version\",\"version\":6}"; }

size_t safir_anki_http_post(const char *host, uint16_t port, const char *body, char *out, size_t cap) {
    const size_t n = strlen(body);
    const int w = snprintf(out, cap,
                           "POST / HTTP/1.1\r\nHost: %s:%u\r\nContent-Type: application/json\r\n"
                           "Content-Length: %u\r\nConnection: close\r\n\r\n",
                           host, (unsigned)port, (unsigned)n);
    if (w < 0 || (size_t)w + n + 1 > cap) return 0;
    memcpy(out + w, body, n + 1);
    return (size_t)w + n;
}

int safir_anki_http_status(const char *resp, size_t len, const char **body, size_t *body_len) {
    if (body) *body = resp + len;
    if (body_len) *body_len = 0;
    if (len < 12 || memcmp(resp, "HTTP/1.", 7) != 0) return 0;
    const char *sp = memchr(resp, ' ', len);
    if (!sp || (size_t)(sp - resp) + 4 > len) return 0;
    int code = 0;
    for (int i = 1; i <= 3; ++i) {
        if (!is_digit(sp[i])) return 0;
        code = code * 10 + (sp[i] - '0');
    }
    for (size_t i = 0; i + 3 < len; ++i) {
        if (resp[i] == '\r' && resp[i + 1] == '\n' && resp[i + 2] == '\r' && resp[i + 3] == '\n') {
            if (body) *body = resp + i + 4;
            if (body_len) *body_len = len - (i + 4);
            break;
        }
    }
    return code;
}

/* The values of every "error" key, in order: string (decoded into errs[k]) or null (""). */
static size_t error_values(const char *s, size_t n, char errs[][160], bool is_null[], size_t max) {
    size_t k = 0;
    for (size_t i = 0; i + 7 <= n && k < max; ++i) {
        if (memcmp(s + i, "\"error\"", 7) != 0) continue;
        size_t j = i + 7;
        while (j < n && (s[j] == ' ' || s[j] == ':')) ++j;
        errs[k][0] = '\0';
        is_null[k] = true;
        if (j < n && s[j] == '"') {
            size_t o = 0;
            for (++j; j < n && s[j] != '"'; ++j) {
                char c = s[j];
                if (c == '\\' && j + 1 < n) c = s[++j];
                if (o + 1 < 160) errs[k][o++] = c;
            }
            errs[k][o] = '\0';
            is_null[k] = o == 0;
        }
        ++k;
        i = j;
    }
    return k;
}

static bool is_json_object(const char *s, size_t n) {
    size_t a = 0;
    while (a < n && (s[a] == ' ' || s[a] == '\r' || s[a] == '\n' || s[a] == '\t')) ++a;
    while (n > a && (s[n - 1] == ' ' || s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == '\t')) --n;
    return n > a + 1 && s[a] == '{' && s[n - 1] == '}';
}

const char *safir_anki_reply_message(int status, const char *body, size_t len, char *msg, size_t cap) {
    if (status == 0) {
        snprintf(msg, cap, "Anki not reachable (is it open?)");
        return msg;
    }
    if (status != 200 || !is_json_object(body, len)) {
        snprintf(msg, cap, "Anki: HTTP %d", status);
        return msg;
    }
    /* multi reply: {"result":[{..createDeck..,"error":x},{..addNote..,"error":y}],"error":z}.
     * The top-level error is the last one, the addNote error the one before it. */
    static char errs[8][160];
    static bool nul[8];
    const size_t k = error_values(body, len, errs, nul, 8);
    const char *error = "";
    if (k >= 1 && !nul[k - 1]) error = errs[k - 1];
    else if (k >= 2 && !nul[k - 2]) error = errs[k - 2];
    if (!error[0]) snprintf(msg, cap, "Added to Anki");
    else if (strstr(error, "duplicate")) snprintf(msg, cap, "Already in Anki");
    else snprintf(msg, cap, "Anki: %s", error);
    return msg;
}

int safir_anki_version_of(int status, const char *body, size_t len) {
    if (status != 200 || !is_json_object(body, len)) return -1;
    for (size_t i = 0; i + 8 <= len; ++i) {
        if (memcmp(body + i, "\"result\"", 8) != 0) continue;
        size_t j = i + 8;
        while (j < len && (body[j] == ' ' || body[j] == ':')) ++j;
        if (j < len && is_digit(body[j])) {
            int v = 0;
            while (j < len && is_digit(body[j])) v = v * 10 + (body[j++] - '0');
            return v;
        }
        break;
    }
    static char errs[2][160];
    static bool nul[2];
    const size_t k = error_values(body, len, errs, nul, 2);
    return (k >= 1 && !nul[k - 1]) ? -2 : -1;
}

size_t safir_anki_list_request(const SafirAnkiSettings *s, const char *action, const char *model, char *out,
                               size_t cap) {
    Buf r;
    buf_init(&r, out, cap);
    put(&r, "{");
    field(&r, "action", action);
    put(&r, ",\"version\":6");
    if (s && s->key[0]) {
        put(&r, ",");
        field(&r, "key", s->key);
    }
    if (model) {
        put(&r, ",\"params\":{");
        field(&r, "modelName", model);
        put(&r, "}");
    }
    put(&r, "}");
    return r.full ? 0 : r.len;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Four hex digits at s (n bytes left), or -1. */
static long hex4(const char *s, size_t n) {
    if (n < 4) return -1;
    long v = 0;
    for (int i = 0; i < 4; ++i) {
        const int h = hex_val(s[i]);
        if (h < 0) return -1;
        v = v * 16 + h;
    }
    return v;
}

int safir_anki_parse_names(int status, const char *body, size_t len, char (*names)[64], int max) {
    if (status != 200 || !body) return -1;
    static const char kKey[] = "\"result\"";
    const char *p = NULL;
    for (size_t i = 0; i + sizeof(kKey) - 1 <= len; ++i)
        if (memcmp(body + i, kKey, sizeof(kKey) - 1) == 0) { p = body + i + sizeof(kKey) - 1; break; }
    if (!p) return -1;
    const char *end = body + len;
    while (p < end && (*p == ' ' || *p == ':' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    if (p >= end || *p != '[') return -1; /* null: an error reply */
    ++p;
    int count = 0;
    for (;;) {
        while (p < end && (*p == ' ' || *p == ',' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
        if (p >= end) return -1;
        if (*p == ']') return count;
        if (*p != '"') return -1;
        ++p;
        char tmp[64];
        size_t k = 0;
        bool fits = true;
        while (p < end && *p != '"') {
            char enc[4];
            size_t m = 1;
            enc[0] = *p;
            if (*p == '\\') {
                if (p + 1 >= end) return -1;
                const char e = p[1];
                p += 2;
                switch (e) {
                case 'n': enc[0] = '\n'; break;
                case 't': enc[0] = '\t'; break;
                case 'r': enc[0] = '\r'; break;
                case 'b': enc[0] = '\b'; break;
                case 'f': enc[0] = '\f'; break;
                case 'u': {
                    long cp = hex4(p, (size_t)(end - p));
                    if (cp < 0) return -1;
                    p += 4;
                    if (cp >= 0xD800 && cp < 0xDC00 && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                        const long lo = hex4(p + 2, (size_t)(end - p - 2));
                        if (lo >= 0xDC00 && lo < 0xE000) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            p += 6;
                        }
                    }
                    m = utf8_enc((uint32_t)cp, enc);
                    break;
                }
                default: enc[0] = e; break; /* quote, backslash, slash */
                }
            } else {
                ++p;
            }
            if (k + m < sizeof(tmp)) {
                memcpy(tmp + k, enc, m);
                k += m;
            } else {
                fits = false; /* longer than a name slot: left out, never cut */
            }
        }
        if (p >= end) return -1;
        ++p; /* closing quote */
        tmp[k] = '\0';
        if (fits && count < max) memcpy(names[count++], tmp, k + 1);
    }
}

/* ---- Kiku fields, furigana distribution, pitch, audio helpers -------------------- */

bool safir_anki_sentence_html(const uint32_t *line, size_t line_len, size_t start, size_t matched, char *out,
                              size_t cap) {
    Buf b;
    buf_init(&b, out, cap);
    if (line && line_len > 0 && start < line_len) {
        size_t end = start + (matched > 0 ? matched : 1);
        if (end > line_len) end = line_len;
        put_html_cps(&b, line, 0, start);
        put(&b, "<b>");
        put_html_cps(&b, line, start, end);
        put(&b, "</b>");
        put_html_cps(&b, line, end, line_len);
    }
    return !b.full;
}

static size_t u8_decode_all(const char *s, uint32_t *out, size_t max) {
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t cp;
        size_t len;
        if (*p < 0x80) { cp = *p; len = 1; }
        else if ((*p & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) { cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F); len = 2; }
        else if ((*p & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
            cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); len = 3;
        } else if ((*p & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
            cp = ((p[0] & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F); len = 4;
        } else return 0;
        if (n >= max) return 0;
        out[n++] = cp;
        p += len;
    }
    return n;
}

static bool is_kana_cp(uint32_t cp) {
    return (cp >= 0x3041 && cp <= 0x3096) || (cp >= 0x30A1 && cp <= 0x30FF);
}

/* Unvoiced<->voiced kana pairs (rendaku): an okurigana kana in the headword may be
 * voiced in the reading (or the reverse), which exact matching would reject. */
static bool kana_matches(uint32_t a, uint32_t b) {
    static const uint32_t pairs[][2] = {
        { 0x304D, 0x304E }, { 0x304F, 0x3050 }, { 0x3051, 0x3052 }, { 0x3053, 0x3054 },
        { 0x3055, 0x3056 }, { 0x3057, 0x3058 }, { 0x3059, 0x305A }, { 0x3061, 0x3062 },
        { 0x3064, 0x3065 }, { 0x305F, 0x3060 }, { 0x3066, 0x3067 }, { 0x3068, 0x3069 },
        { 0x306F, 0x3070 }, { 0x3072, 0x3073 }, { 0x3075, 0x3076 }, { 0x3078, 0x3079 },
        { 0x307B, 0x307C },
        { 0x30AD, 0x30AE }, { 0x30AF, 0x30B0 }, { 0x30B1, 0x30B2 }, { 0x30B3, 0x30B4 },
        { 0x30B5, 0x30B6 }, { 0x30B7, 0x30B8 }, { 0x30B9, 0x30BA }, { 0x30C1, 0x30C2 },
        { 0x30C4, 0x30C5 }, { 0x30BF, 0x30C0 }, { 0x30C6, 0x30C7 }, { 0x30C8, 0x30C9 },
        { 0x30CF, 0x30D0 }, { 0x30D2, 0x30D3 }, { 0x30D5, 0x30D6 }, { 0x30D8, 0x30D9 },
        { 0x30DB, 0x30DC },
    };
    if (a == b) return true;
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
        if ((a == pairs[i][0] && b == pairs[i][1]) || (a == pairs[i][1] && b == pairs[i][0])) return true;
    return false;
}

/* Distributed furigana: align the headword's kana runs with the reading (they must match
 * exactly), and give each kanji group the reading chunk between its kana anchors
 * ("空きっ腹" + "すきっぱら" -> "空[す]きっ腹[きっぱら]"). Succeeds only on a UNIQUE
 * alignment (dp counts are capped at 2); ambiguity or no alignment returns false and the
 * caller falls back to the whole-word bracket form. Called only from the Anki worker. */
static bool furigana_distributed(const uint32_t *hw, size_t hn, const uint32_t *rd, size_t rn, char *out,
                                 size_t cap) {
    static uint8_t dp[65][65]; /* alignments of hw[i..] with rd[j..], capped at 2 */
    memset(dp, 0, sizeof(dp));
    dp[hn][rn] = 1;
    for (size_t ii = hn; ii-- > 0;) {
        const size_t i = ii;
        size_t run = 1; /* length of the non-kana run at i (valid when hw[i] is not kana) */
        if (!is_kana_cp(hw[i])) {
            run = 0;
            while (i + run < hn && !is_kana_cp(hw[i + run])) run++;
        }
        for (size_t jj = rn + 1; jj-- > 0;) {
            const size_t j = jj;
            if (is_kana_cp(hw[i])) {
                dp[i][j] = (j < rn && kana_matches(hw[i], rd[j])) ? dp[i + 1][j + 1] : 0;
            } else {
                unsigned total = 0;
                for (size_t k = 1; j + k <= rn; ++k) {
                    total += dp[i + run][j + k];
                    if (total >= 2) break;
                }
                dp[i][j] = (uint8_t)(total > 2 ? 2 : total);
            }
        }
    }
    if (dp[0][0] != 1) return false; /* no alignment, or an ambiguous one: never guess */
    Buf b;
    buf_init(&b, out, cap);
    size_t i = 0, j = 0;
    while (i < hn) {
        if (is_kana_cp(hw[i])) {
            put_html_cps(&b, hw, i, i + 1);
            i++;
            j++;
        } else {
            size_t run = 0;
            while (i + run < hn && !is_kana_cp(hw[i + run])) run++;
            size_t k = 0;
            while (j + k < rn && dp[i + run][j + k + 1] == 0) k++;
            if (j + k >= rn) return false; /* unreachable on a dp[0][0]==1 path */
            k++; /* the chunk length that leads onward */
            /* A space before a kanji group that follows hiragana makes the ruby align over
             * the kanji in Kiku ("きっ 腹[ぱら]", "お 告[つ]げ"). The bracket carries only the
             * kanji group's own reading chunk; preceding kana stays bare outside it. */
            if (i > 0 && is_kana_cp(hw[i - 1])) put(&b, " ");
            put_html_cps(&b, hw, i, i + run);
            put(&b, "[");
            put_html_cps(&b, rd, j, j + k);
            put(&b, "]");
            i += run;
            j += k;
        }
    }
    if (b.full) { out[0] = '\0'; return false; }
    return b.len > 0;
}

/* Yomitan/Kiku furigana-plain. Distributed form first ("空[す]きっ腹[きっぱら]"), whole-word
 * bracket form as the fallback when no unique distribution alignment exists
 * ("食べる[たべる]"), bare headword when it is already kana. False only on
 * empty/undecodable input, so the field is omitted rather than guessed. */
bool safir_anki_furigana_plain(const char *headword, const char *reading, char *out, size_t cap) {
    uint32_t hw[64], rd[64];
    if (!headword || !reading || !out || cap == 0) return false;
    out[0] = '\0';
    const size_t hn = u8_decode_all(headword, hw, 64);
    const size_t rn = u8_decode_all(reading, rd, 64);
    if (hn == 0 || rn == 0) return false;
    if (hn == rn && memcmp(hw, rd, hn * sizeof(uint32_t)) == 0) {
        Buf b;
        buf_init(&b, out, cap);
        put_html(&b, headword);
        if (b.full) { out[0] = '\0'; return false; }
        return b.len > 0;
    }
    if (furigana_distributed(hw, hn, rd, rn, out, cap)) return true;
    out[0] = '\0';
    Buf b;
    buf_init(&b, out, cap);
    put_html(&b, headword);
    put(&b, "[");
    put_html(&b, reading);
    put(&b, "]");
    if (b.full) { out[0] = '\0'; return false; }
    return b.len > 0;
}

static int mora_count_of(const char *reading) {
    uint32_t rd[128];
    const size_t rn = u8_decode_all(reading ? reading : "", rd, 128);
    int n = 0;
    for (size_t i = 0; i < rn; ++i) {
        const uint32_t cp = rd[i];
        const bool small = (cp >= 0x3041 && cp <= 0x3096 && (cp == 0x3041 || cp == 0x3043 || cp == 0x3045 ||
                                                              cp == 0x3047 || cp == 0x3049 || cp == 0x3083 ||
                                                              cp == 0x3085 || cp == 0x3087 || cp == 0x308E)) ||
                           (cp >= 0x30A1 && cp <= 0x30F6 && (cp == 0x30A1 || cp == 0x30A3 || cp == 0x30A5 ||
                                                              cp == 0x30A7 || cp == 0x30A9 || cp == 0x30E3 ||
                                                              cp == 0x30E5 || cp == 0x30E7 || cp == 0x30EE)) ||
                           cp == 0x30FC; /* ー extends the previous mora */
        if (!small) ++n;
    }
    return n;
}

void safir_anki_pitch_fields(uint16_t pitch_mask, const char *reading, char *pos_out, size_t pos_cap, char *cat_out,
                             size_t cat_cap) {
    if (pos_cap) pos_out[0] = '\0';
    if (cat_cap) cat_out[0] = '\0';
    if (!pitch_mask) return;
    const int moras = mora_count_of(reading);
    size_t pl = 0, cl = 0;
    for (int p = 0; p < 16; ++p) {
        if (!(pitch_mask & (uint16_t)(1u << p))) continue;
        const char *cat = p == 0 ? "heiban" : p == 1 ? "atamadaka" : (moras > 0 && p == moras) ? "odaka" : "nakadaka";
        if (pos_cap) {
            /* Yomitan's PitchPosition HTML: one bracketed span group per position. */
            const int w = snprintf(pos_out + pl, pl < pos_cap ? pos_cap - pl : 0,
                                   "<span style=\"display:inline;\"><span>[</span><span>%d</span><span>]</span></span>", p);
            if (w > 0) pl += (size_t)w;
            if (pl >= pos_cap) pl = pos_cap - 1;
        }
        if (cat_cap) {
            const int w = snprintf(cat_out + cl, cl < cat_cap ? cat_cap - cl : 0, "%s%s", cl ? "," : "", cat);
            if (w > 0) cl += (size_t)w;
            if (cl >= cat_cap) cl = cat_cap - 1;
        }
    }
}

void safir_anki_url_encode(const char *s, char *out, size_t cap) {
    static const char hexd[] = "0123456789ABCDEF";
    size_t n = 0;
    if (!out || cap == 0) return;
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; ++p) {
        const unsigned char c = *p;
        const bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                           c == '-' || c == '_' || c == '.' || c == '~';
        if (plain) {
            if (n + 1 >= cap) break;
            out[n++] = (char)c;
        } else {
            if (n + 2 >= cap) break;
            out[n++] = '%';
            out[n++] = hexd[c >> 4];
            out[n++] = hexd[c & 15];
        }
    }
    out[n] = '\0';
}

size_t safir_anki_base64(const uint8_t *data, size_t len, char *out, size_t cap) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (!data || !out || cap == 0) return 0;
    const size_t need = ((len + 2) / 3) * 4;
    if (need + 1 > cap) return 0;
    size_t o = 0;
    for (size_t i = 0; i < len; i += 3) {
        const size_t rem = len - i;
        const uint32_t v = ((uint32_t)data[i] << 16) | (rem > 1 ? ((uint32_t)data[i + 1] << 8) : 0) |
                           (rem > 2 ? (uint32_t)data[i + 2] : 0);
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = rem > 1 ? tbl[(v >> 6) & 63] : '=';
        out[o++] = rem > 2 ? tbl[v & 63] : '=';
    }
    out[o] = '\0';
    return o;
}

/* One fields entry from plain text, HTML-escaped for the card body. */
static void field_html(Buf *b, const char *name, const char *value, bool first) {
    if (!first) put(b, ",");
    put_json(b, name);
    put(b, ":\"");
    put_html(b, value);
    put(b, "\"");
}

/* Streaming JSON-string writers for generated definition HTML: structural literals escape
 * only " and \; gloss text additionally HTML-escapes & < > (quote as &quot;). */
static void put_json_lit(Buf *b, const char *s) {
    for (; *s; ++s) {
        if (*s == '"' || *s == '\\') put(b, "\\");
        put_n(b, s, 1);
    }
}

static void put_json_html_text(Buf *b, const char *s, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        switch (s[i]) {
        case '&': put(b, "&amp;"); break;
        case '<': put(b, "&lt;"); break;
        case '>': put(b, "&gt;"); break;
        case '"': put(b, "&quot;"); break;
        case '\\': put(b, "\\\\"); break;
        case '\n': put(b, "<br>"); break;
        default:
            if ((unsigned char)s[i] < 0x20) put(b, " ");
            else put_n(b, &s[i], 1);
            break;
        }
    }
}

/* The pack's plain gloss ("1) a; b 2) c") as Yomitan/Jitendex-style HTML: one entry per
 * sense, POS abbreviation from the entry's pos_mask in the <i> header. Kiku's CSS classes
 * (yomitan-glossary) come from the desktop dictionary format. */
static void put_gloss_html(Buf *b, const char *gloss, uint16_t pos_mask, const char *dict_name, const char *dict_lang) {
    static const struct { uint16_t bit; const char *abbr; } kPos[] = {
        { SAFIR_POS_NOUN, "n" },       { SAFIR_POS_VERB_ICHIDAN, "v1" }, { SAFIR_POS_VERB_GODAN, "v5" },
        { SAFIR_POS_VERB_SURU, "vs" }, { SAFIR_POS_VERB_KURU, "vk" },    { SAFIR_POS_ADJ_I, "adj-i" },
        { SAFIR_POS_ADJ_NA, "adj-na" },{ SAFIR_POS_ADVERB, "adv" },      { SAFIR_POS_PREFIX, "pref" },
        { SAFIR_POS_SUFFIX, "suf" },   { SAFIR_POS_PARTICLE, "prt" },
    };
    const char *g = gloss ? gloss : "";
    const size_t gn = strlen(g);
    size_t cuts[64], nc = 0;
    cuts[nc++] = 0;
    for (size_t i = 1; i + 2 < gn && nc < 63; ++i) {
        if (g[i - 1] != ' ' || !(g[i] >= '1' && g[i] <= '9')) continue;
        size_t j = i;
        while (j < gn && is_digit(g[j])) ++j;
        if (j + 1 < gn && g[j] == ')' && g[j + 1] == ' ') cuts[nc++] = i;
    }
    put_json_lit(b, "<div style=\"text-align: left;\" class=\"yomitan-glossary\"><ol>");
    for (size_t k = 0; k < nc; ++k) {
        const size_t begin = cuts[k];
        const size_t end = k + 1 < nc ? cuts[k + 1] - 1 : gn;
        const size_t skip = number_prefix(g + begin, end - begin);
        const char *t = g + begin + skip, *te = g + end;
        put_json_lit(b, "<li data-dictionary=\"");
        put_json_lit(b, (dict_name && dict_name[0]) ? dict_name : "JMdict");
        put_json_lit(b, "\"><i>(");
        bool firstpos = true;
        for (size_t pi = 0; pi < sizeof(kPos) / sizeof(kPos[0]); ++pi) {
            if (!(pos_mask & kPos[pi].bit)) continue;
            if (!firstpos) put_json_lit(b, ", ");
            put_json_lit(b, kPos[pi].abbr);
            firstpos = false;
        }
        if (!firstpos) put_json_lit(b, ", ");
        put_json_lit(b, (dict_name && dict_name[0]) ? dict_name : "JMdict");
        put_json_lit(b, ")</i> <span><ul data-sc-content=\"glossary\" lang=\"");
        put_json_lit(b, (dict_lang && dict_lang[0]) ? dict_lang : "en");
        put_json_lit(b, "\" style=\"list-style-type: circle;\">");
        while (t < te) {
            const char *semi = t;
            while (semi + 1 < te && !(semi[0] == ';' && semi[1] == ' ')) ++semi;
            put_json_lit(b, "<li>");
            put_json_html_text(b, t, (size_t)(semi + 1 < te ? semi : te) - (size_t)t);
            put_json_lit(b, "</li>");
            if (semi + 1 >= te) break;
            t = semi + 2;
        }
        put_json_lit(b, "</ul></span></li>");
    }
    put_json_lit(b, "</ol></div>");
}

static void field_gloss_html(Buf *b, const char *name, const char *gloss, uint16_t pos_mask, bool first,
                             const char *dict_name, const char *dict_lang) {
    if (!first) put(b, ",");
    put_json(b, name);
    put(b, ":\"");
    put_gloss_html(b, gloss, pos_mask, dict_name, dict_lang);
    put(b, "\"");
}

size_t safir_anki_add_note_kiku_request2(const SafirAnkiSettings *s, const SafirAnkiKikuFields *f, char *out,
                                         size_t cap, bool create_deck) {
    Buf r;
    buf_init(&r, out, cap);
    if (create_deck) {
        put(&r, "{\"action\":\"multi\",\"version\":6,");
        if (s->key[0]) {
            field(&r, "key", s->key);
            put(&r, ",");
        }
        put(&r, "\"params\":{\"actions\":[{\"action\":\"createDeck\",\"version\":6,\"params\":{");
        field(&r, "deck", s->deck);
        put(&r, "}},{\"action\":\"addNote\",\"version\":6,\"params\":{\"note\":{");
    } else {
        put(&r, "{\"action\":\"addNote\",\"version\":6,");
        if (s->key[0]) {
            field(&r, "key", s->key);
            put(&r, ",");
        }
        put(&r, "\"params\":{\"note\":{");
    }
    field(&r, "deckName", s->deck);
    put(&r, ",");
    field(&r, "modelName", s->model);
    put(&r, ",\"fields\":{");
    bool first = true;
    char fur[768];
    const bool have_fur = safir_anki_furigana_plain(f->expression ? f->expression : "",
                                                    f->reading ? f->reading : "", fur, sizeof(fur));
    if (f->expression && f->expression[0]) { field_html(&r, "Expression", f->expression, first); first = false; }
    if (have_fur) { field_html(&r, "ExpressionFurigana", fur, first); first = false; }
    if (f->reading && f->reading[0]) { field_html(&r, "ExpressionReading", f->reading, first); first = false; }
    if (f->audio_filename && f->audio_filename[0]) {
        char snd[160];
        snprintf(snd, sizeof(snd), "[sound:%s]", f->audio_filename);
        if (!first) put(&r, ",");
        field(&r, "ExpressionAudio", snd);
        first = false;
    }
    /* SelectionText stays empty by design (the user's Kiku profile does not use it). */
    if (f->definition && f->definition[0]) { field_gloss_html(&r, "MainDefinition", f->definition, f->pos_mask, first, f->dict_name, f->dict_lang); first = false; }
    if (f->sentence_html && f->sentence_html[0]) {
        if (!first) put(&r, ",");
        field(&r, "Sentence", f->sentence_html);
        first = false;
    }
    /* No Glossary field: with a single dictionary it would duplicate MainDefinition
       byte for byte (Yomitan's Glossary is the multi-dictionary superset). */
    if (f->pitch_position && f->pitch_position[0]) {
        if (!first) put(&r, ",");
        field(&r, "PitchPosition", f->pitch_position);
        first = false;
    }
    if (f->pitch_categories && f->pitch_categories[0]) {
        if (!first) put(&r, ",");
        field(&r, "PitchCategories", f->pitch_categories);
        first = false;
    }
    if (f->frequency && f->frequency[0]) {
        char freq_html[128];
        snprintf(freq_html, sizeof(freq_html), "<ul style=\"text-align: left;\"><li>Jiten: %s</li></ul>", f->frequency);
        if (!first) put(&r, ",");
        field(&r, "Frequency", freq_html);
        first = false;
    }
    if (f->freq_sort && f->freq_sort[0]) {
        if (!first) put(&r, ",");
        field(&r, "FreqSort", f->freq_sort);
        first = false;
    }
    if (f->misc_info && f->misc_info[0]) { field_html(&r, "MiscInfo", f->misc_info, first); first = false; }
    put(&r, "},\"options\":{\"allowDuplicate\":false,\"duplicateScope\":\"deck\"},\"tags\":[\"safir\"]}");
    put(&r, create_deck ? "}}]}}" : "}}");
    return r.full ? 0 : r.len;
}

size_t safir_anki_add_note_kiku_request(const SafirAnkiSettings *s, const SafirAnkiKikuFields *f, char *out,
                                        size_t cap) {
    return safir_anki_add_note_kiku_request2(s, f, out, cap, true);
}

size_t safir_anki_localaudio_request(const char *host, uint16_t port, const char *term, const char *reading,
                                     const char *key, char *out, size_t cap) {
    char te[512], re[512], ke[192];
    safir_anki_url_encode(term ? term : "", te, sizeof(te));
    safir_anki_url_encode(reading ? reading : "", re, sizeof(re));
    const int w = snprintf(out, cap, "GET /localaudio/get/?term=%s&reading=%s%s%s HTTP/1.1\r\nHost: %s:%u\r\nConnection: close\r\n\r\n",
                           te, re, key && key[0] ? "&key=" : "",
                           key && key[0] ? (safir_anki_url_encode(key, ke, sizeof(ke)), ke) : "", host,
                           (unsigned)port);
    return w < 0 || (size_t)w >= cap ? 0 : (size_t)w;
}

size_t safir_anki_store_media_request(const SafirAnkiSettings *s, const char *filename, const char *b64,
                                      size_t b64_len, char *out, size_t cap) {
    Buf r;
    buf_init(&r, out, cap);
    put(&r, "{\"action\":\"storeMediaFile\",\"version\":6");
    if (s && s->key[0]) {
        put(&r, ",");
        field(&r, "key", s->key);
    }
    put(&r, ",\"params\":{");
    field(&r, "filename", filename ? filename : "");
    put(&r, ",\"data\":\"");
    put_n(&r, b64, b64_len);
    put(&r, "\"}}");
    return r.full ? 0 : r.len;
}

bool safir_anki_parse_result_string(int status, const char *body, size_t len, char *out, size_t cap) {
    if (status != 200 || !body || !out || cap == 0) return false;
    out[0] = '\0';
    static const char kKey[] = "\"result\"";
    const char *p = NULL;
    for (size_t i = 0; i + sizeof(kKey) - 1 <= len; ++i)
        if (memcmp(body + i, kKey, sizeof(kKey) - 1) == 0) { p = body + i + sizeof(kKey) - 1; break; }
    if (!p) return false;
    const char *end = body + len;
    while (p < end && (*p == ' ' || *p == ':' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    if (p >= end || *p != '"') return false;
    ++p;
    size_t k = 0;
    while (p < end && *p != '"') {
        char enc[4];
        size_t m = 1;
        enc[0] = *p;
        if (*p == '\\') {
            if (p + 1 >= end) return false;
            const char e = p[1];
            p += 2;
            switch (e) {
            case 'n': enc[0] = '\n'; break;
            case 't': enc[0] = '\t'; break;
            case 'r': enc[0] = '\r'; break;
            case 'b': enc[0] = '\b'; break;
            case 'f': enc[0] = '\f'; break;
            case 'u': {
                const long cp = hex4(p, (size_t)(end - p));
                if (cp < 0) return false;
                p += 4;
                m = utf8_enc((uint32_t)cp, enc);
                break;
            }
            default: enc[0] = e; break;
            }
        } else {
            ++p;
        }
        if (k + m < cap) {
            memcpy(out + k, enc, m);
            k += m;
        }
    }
    if (p >= end) return false;
    out[k] = '\0';
    return k > 0;
}

bool safir_anki_parse_note_id(int status, const char *body, size_t len, char *out, size_t cap) {
    if (status != 200 || !body || !out || cap < 2) return false;
    out[0] = '\0';
    static const char kKey[] = "\"result\"";
    const char *p = NULL;
    for (size_t i = 0; i + sizeof(kKey) - 1 <= len; ++i)
        if (memcmp(body + i, kKey, sizeof(kKey) - 1) == 0) { p = body + i + sizeof(kKey) - 1; break; }
    if (!p) return false;
    const char *end = body + len;
    while (p < end && (*p == ' ' || *p == ':' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    if (p >= end || *p == 'n') return false; /* null/error */
    /* Multi result: [null, 1234567890] -> take the last integer token. */
    const char *scan = p;
    const char *last = NULL;
    size_t last_len = 0;
    if (*scan == '[') {
        while (scan < end && *scan != ']') {
            if ((*scan >= '0' && *scan <= '9') || (*scan == '-' && scan + 1 < end && scan[1] >= '0' && scan[1] <= '9')) {
                const char *s = scan;
                if (*scan == '-') scan++;
                while (scan < end && *scan >= '0' && *scan <= '9') scan++;
                last = s;
                last_len = (size_t)(scan - s);
            } else {
                scan++;
            }
        }
    } else {
        if (*p == '"') p++;
        if ((*p >= '0' && *p <= '9') || (*p == '-' && p + 1 < end && p[1] >= '0' && p[1] <= '9')) {
            last = p;
            const char *s = p;
            if (*s == '-') s++;
            while (s < end && *s >= '0' && *s <= '9') s++;
            last_len = (size_t)(s - p);
        }
    }
    if (!last || last_len == 0 || last_len >= cap) return false;
    memcpy(out, last, last_len);
    out[last_len] = '\0';
    return true;
}

size_t safir_anki_update_note_field_request(const SafirAnkiSettings *s, const char *note_id,
                                            const char *field_name, const char *value, char *out, size_t cap) {
    Buf r;
    buf_init(&r, out, cap);
    put(&r, "{\"action\":\"updateNoteFields\",\"version\":6");
    if (s && s->key[0]) {
        put(&r, ",");
        field(&r, "key", s->key);
    }
    put(&r, ",\"params\":{\"note\":{\"id\":");
    /* note_id is a decimal string (or quoted). AnkiConnect accepts number. */
    if (note_id && note_id[0] >= '0' && note_id[0] <= '9')
        put(&r, note_id);
    else
        put_json(&r, note_id ? note_id : "");
    put(&r, ",\"fields\":{");
    field(&r, field_name ? field_name : "", value ? value : "");
    put(&r, "}}}}");
    return r.full ? 0 : r.len;
}

/* Decodes the JSON string value following a `"key"` token ("key" searches from the start;
 * the value's opening quote is located by skipping the key, colon and whitespace). Shared
 * by the result/audio-url parsers. Returns bytes written, or -1. */
static int json_string_after(const char *body, size_t len, const char *key, char *out, size_t cap) {
    const size_t klen = strlen(key);
    const char *p = NULL;
    for (size_t i = 0; i + klen <= len; ++i)
        if (memcmp(body + i, key, klen) == 0) { p = body + i + klen; break; }
    if (!p) return -1;
    const char *end = body + len;
    while (p < end && (*p == ' ' || *p == ':' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    if (p >= end || *p != '"') return -1;
    ++p;
    size_t k = 0;
    while (p < end && *p != '"') {
        char enc[4];
        size_t m = 1;
        enc[0] = *p;
        if (*p == '\\') {
            if (p + 1 >= end) return -1;
            const char e = p[1];
            p += 2;
            switch (e) {
            case 'n': enc[0] = '\n'; break;
            case 't': enc[0] = '\t'; break;
            case 'r': enc[0] = '\r'; break;
            case 'b': enc[0] = '\b'; break;
            case 'f': enc[0] = '\f'; break;
            case 'u': {
                const long cp = hex4(p, (size_t)(end - p));
                if (cp < 0) return -1;
                p += 4;
                m = utf8_enc((uint32_t)cp, enc);
                break;
            }
            default: enc[0] = e; break;
            }
        } else {
            ++p;
        }
        if (k + m < cap) {
            memcpy(out + k, enc, m);
            k += m;
        }
    }
    if (p >= end) return -1;
    out[k] = '\0';
    return (int)k;
}

bool safir_anki_parse_first_audio_url(int status, const char *body, size_t len, char *out, size_t cap) {
    if (status != 200 || !body || !out || cap == 0) return false;
    out[0] = '\0';
    return json_string_after(body, len, "\"url\"", out, cap) > 0;
}

bool safir_anki_rewrite_audio_url(const char *url, const char *host, uint16_t port, char *out, size_t cap) {
    if (!url || !host || !out || cap == 0) return false;
    out[0] = '\0';
    const char *path = NULL;
    if (url[0] == '/') {
        path = url;
    } else {
        const char *sep = strstr(url, "://");
        if (!sep) return false;
        path = strchr(sep + 3, '/');
        if (!path) return false;
    }
    const int w = snprintf(out, cap, "http://%s:%u%s", host, (unsigned)port, path);
    return w > 0 && (size_t)w < cap;
}
