/*
 * include/safir_anki.h
 *
 * Anki mining through AnkiConnect (the Anki add-on that takes JSON over HTTP, port 8765), the
 * same cards and requests as vnreader's runtime/src/anki.cpp, on fixed buffers. One button adds
 * the word in the popup as a Basic note: Front = the word, Back = reading, numbered senses, the
 * line it came from with the word in bold, and the game. The deck is made if missing; a word
 * already in the deck is not added twice. Pure C: the socket side is switch/anki_net.c.
 */
#ifndef SAFIR_ANKI_H
#define SAFIR_ANKI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SAFIR_ANKI_PORT 8765

typedef struct {
    char host[48];  /* "192.168.1.20"; empty: not set up */
    char deck[64];
    char model[32];
    char front[32], back[32]; /* field names (they differ in a localised Anki) */
    char key[64];             /* AnkiConnect's apiKey, when it has one */
    bool audio;               /* fetch word audio from the server's local-audio endpoint */
    bool check_duplicates;    /* probe canAddNotes (expression only) before sending/audio */
} SafirAnkiSettings;

void safir_anki_settings_default(SafirAnkiSettings *s);

/* The card's two fields (HTML). `line` is the whole recognized line, `start`/`matched` the
 * word's place in it. False when a field does not fit (it is then cut, still valid). */
bool safir_anki_card(const char *headword, const char *reading, const char *gloss, const uint32_t *line,
                     size_t line_len, size_t start, size_t matched, const char *source, char *front,
                     size_t front_cap, char *back, size_t back_cap);

/* The request body: createDeck then addNote, in one "multi" call. 0 when it does not fit. */
size_t safir_anki_add_note_request(const SafirAnkiSettings *s, const char *front, const char *back, char *out,
                                   size_t cap);
/* Same, with the createDeck action omitted (plain addNote) when create_deck is false:
 * AnkiconnectAndroid rejects createDeck as unsupported, and its addNote creates the
 * deck when needed (or the deck must exist). */
size_t safir_anki_add_note_request2(const SafirAnkiSettings *s, const char *front, const char *back, char *out,
                                    size_t cap, bool create_deck);

/* {"action":"version","version":6}: the probe for the PC finder. */
const char *safir_anki_version_request(void);

/* A full HTTP/1.1 POST of `body` to host:port. 0 when it does not fit. */
size_t safir_anki_http_post(const char *host, uint16_t port, const char *body, char *out, size_t cap);

/* Status code of an HTTP reply (0: not HTTP) and where its body starts. */
int safir_anki_http_status(const char *resp, size_t len, const char **body, size_t *body_len);

/* What to tell the reader about an addNote reply ("Added to Anki", "Already in Anki", ...).
 * status 0 = no connection. */
const char *safir_anki_reply_message(int status, const char *body, size_t len, char *msg, size_t cap);

/* AnkiConnect's version from a version reply; -2 when it answered with an error (needs a key),
 * -1 when it is not AnkiConnect. */
int safir_anki_version_of(int status, const char *body, size_t len);

/* {"action":<action>,"version":6[,"key"][,"params":{"modelName":<model>}]}: deckNames,
 * modelNames (model NULL) or modelFieldNames (model set). 0 when it does not fit. */
size_t safir_anki_list_request(const SafirAnkiSettings *s, const char *action, const char *model, char *out,
                               size_t cap);

/* The strings of a reply's "result" array (JSON escapes decoded to UTF-8), up to max; names
 * of 64 bytes or more are left out. -1 when the reply is not a list (error, not HTTP 200). */
int safir_anki_parse_names(int status, const char *body, size_t len, char (*names)[64], int max);

/* ---- Kiku note type (youyoumu/kiku, Lapis-compatible fields) ----------------------- */
/* All strings are plain text except sentence_html, which is HTML with the matched word
 * already bolded (safir_anki_sentence_html). Empty/NULL fields are omitted from the note. */
typedef struct {
    const char *expression;     /* headword */
    const char *reading;        /* kana reading (may equal expression) */
    const char *definition;     /* gloss text (MainDefinition; the Glossary field stays empty:
                                   with one dictionary it would be a byte-for-byte copy) */
    const char *sentence_html;  /* line with the word in <b> (Sentence) */
    const char *pitch_position; /* "0", "2", ... (PitchPosition) */
    const char *pitch_categories; /* "heiban", "odaka", ... (PitchCategories) */
    const char *frequency;      /* frequency display value (Frequency) */
    const char *freq_sort;      /* numeric rank (FreqSort) */
    const char *misc_info;      /* game/title tag (MiscInfo) */
    const char *audio_filename; /* stored media name for [sound:...] in ExpressionAudio, or NULL */
    uint16_t pos_mask;          /* SAFIR_POS_* bits, for the <i>(pos, JMdict)</i> in definitions */
    const char *dict_name;      /* dictionary shown in the definition header (NULL/empty: "JMdict") */
    const char *dict_lang;      /* gloss language for the header's lang attribute (NULL/empty: "en") */
} SafirAnkiKikuFields;

/* createDeck + addNote (Kiku fields) in one multi request. ExpressionFurigana is computed
 * from expression+reading by safir_anki_furigana_plain and omitted when it cannot be
 * aligned exactly. 0 when the request does not fit. */
size_t safir_anki_add_note_kiku_request(const SafirAnkiSettings *s, const SafirAnkiKikuFields *f, char *out,
                                        size_t cap);
/* Same with create_deck=false for plain addNote (see safir_anki_add_note_request2). */
size_t safir_anki_add_note_kiku_request2(const SafirAnkiSettings *s, const SafirAnkiKikuFields *f, char *out,
                                         size_t cap, bool create_deck);

/* Duplicate probe (canAddNotes with only the first field: the expression for Kiku, the
 * front field otherwise). 0 when the request does not fit. */
size_t safir_anki_can_add_request(const SafirAnkiSettings *s, const char *first_field, const char *first_value,
                                  char *out, size_t cap);
/* Its reply for one note: 1 = would add, 0 = duplicate, -1 = unknown (fail open). */
int safir_anki_parse_can_add(int status, const char *body, size_t len);

/* The recognized line as HTML with the matched word bolded (the Sentence field). */
bool safir_anki_sentence_html(const uint32_t *line, size_t line_len, size_t start, size_t matched, char *out,
                              size_t cap);

/* Furigana-plain for Kiku: distributed form when the reading aligns uniquely with the
 * headword's kana ("空きっ腹" + "すきっぱら" -> "空[す]きっ 腹[ぱら]", with a space before a
 * kanji group that follows hiragana so the ruby aligns, and preceding kana kept outside
 * the bracket: "お告げ" -> "お 告[つ]げ"),
 * else the whole-word bracket form ("食べる[たべる]"). A word already written in kana
 * (headword == reading) carries no brackets. False (out left empty) only on
 * empty/undecodable input. */
bool safir_anki_furigana_plain(const char *headword, const char *reading, char *out, size_t cap);

/* Pitch mask (bit n = accent position n, 0 = heiban) -> Yomitan's PitchPosition HTML
 * (<span style="display:inline;"><span>[</span><span>N</span><span>]</span></span> per
 * position) and category words ("heiban", "atamadaka", "nakadaka", "odaka").
 * Both empty when mask is 0. */
void safir_anki_pitch_fields(uint16_t pitch_mask, const char *reading, char *pos_out, size_t pos_cap, char *cat_out,
                             size_t cat_cap);

/* Percent-encode for a URL query value (unreserved bytes pass through). */
void safir_anki_url_encode(const char *s, char *out, size_t cap);

/* Standard base64 with padding. Bytes written (without NUL), or 0 when it does not fit. */
size_t safir_anki_base64(const uint8_t *data, size_t len, char *out, size_t cap);

/* GET /localaudio/get/?term=..&reading=..[&key=..] request (AnkiconnectAndroid local audio,
 * backed by its imported android.db). 0 when it does not fit. */
size_t safir_anki_localaudio_request(const char *host, uint16_t port, const char *term, const char *reading,
                                     const char *key, char *out, size_t cap);

/* storeMediaFile request body for already-base64-encoded bytes. 0 when it does not fit. */
size_t safir_anki_store_media_request(const SafirAnkiSettings *s, const char *filename, const char *b64,
                                      size_t b64_len, char *out, size_t cap);

/* A reply whose "result" is a single string, decoded into out. False otherwise. */
bool safir_anki_parse_result_string(int status, const char *body, size_t len, char *out, size_t cap);

/* The note id from an addNote reply (plain result number/string, or the last number in a
 * multi-action result array). Written as a decimal string. False when absent/error. */
bool safir_anki_parse_note_id(int status, const char *body, size_t len, char *out, size_t cap);

/* updateNoteFields request setting one field (e.g. ExpressionAudio -> "[sound:x.mp3]").
 * 0 when it does not fit. */
size_t safir_anki_update_note_field_request(const SafirAnkiSettings *s, const char *note_id,
                                            const char *field_name, const char *value, char *out, size_t cap);

/* The first "url" string of a local-audio sources reply ({"audioSources":[{"url":...}]}),
 * JSON escapes decoded. False when the list is empty or malformed. */
bool safir_anki_parse_first_audio_url(int status, const char *body, size_t len, char *out, size_t cap);

/* Rewrites an audio file URL's authority (the server generates localhost URLs) to the
 * given host:port; a leading-slash relative URL gets the scheme and authority prepended.
 * False when no path can be found or it does not fit. */
bool safir_anki_rewrite_audio_url(const char *url, const char *host, uint16_t port, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* SAFIR_ANKI_H */
