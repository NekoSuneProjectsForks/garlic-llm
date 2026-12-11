// Attachments (attach.h): files and images as text for the model.
#include "attach.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "sha256.h"

#define SINFL_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../third_party/sdefl/sinfl.h"
#pragma GCC diagnostic pop

AttachVision attach_vision;

// ---- base64 -----------------------------------------------------------------------------------------------------------

static int b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

int b64_decode(const char* s, size_t n, uint8_t** out, size_t* out_n) {
    uint8_t* o = malloc(n / 4 * 3 + 4);
    if (!o) return -1;
    size_t k = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '=') break;
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
        int v = b64_val(c);
        if (v < 0) {
            free(o);
            return -1;
        }
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            o[k++] = (uint8_t)(acc >> bits);
        }
    }
    *out = o;
    *out_n = k;
    return 0;
}

void b64_encode(const uint8_t* p, size_t n, Sb* out) {
    static const char al[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char q[4];
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
        q[0] = al[v >> 18], q[1] = al[v >> 12 & 63];
        q[2] = i + 1 < n ? al[v >> 6 & 63] : '=';
        q[3] = i + 2 < n ? al[v & 63] : '=';
        sb_add(out, q, 4);
    }
}

// ---- kinds ------------------------------------------------------------------------------------------------------------

static int ends_with(const char* name, const char* ext) {
    size_t a = strlen(name), b = strlen(ext);
    return a >= b && !strcasecmp(name + a - b, ext);
}

const char* attach_image_mime(const uint8_t* p, size_t n) {
    if (n >= 8 && !memcmp(p, "\x89PNG\r\n\x1a\n", 8)) return "image/png";
    if (n >= 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF) return "image/jpeg";
    if (n >= 6 && (!memcmp(p, "GIF87a", 6) || !memcmp(p, "GIF89a", 6))) return "image/gif";
    if (n >= 12 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WEBP", 4)) return "image/webp";
    if (n >= 26 && p[0] == 'B' && p[1] == 'M') return "image/bmp";
    if (n >= 4 && (!memcmp(p, "II*\0", 4) || !memcmp(p, "MM\0*", 4))) return "image/tiff";
    if (n >= 12 && !memcmp(p + 4, "ftyp", 4) &&
        (!memcmp(p + 8, "heic", 4) || !memcmp(p + 8, "heix", 4) || !memcmp(p + 8, "mif1", 4) || !memcmp(p + 8, "avif", 4)))
        return !memcmp(p + 8, "avif", 4) ? "image/avif" : "image/heic";
    if (n >= 4 && !memcmp(p, "\0\0\1\0", 4)) return "image/x-icon";
    return NULL;
}

// Valid UTF-8 with no NUL and few control characters (a BOM is allowed)
static int looks_text(const uint8_t* p, size_t n) {
    size_t ctrl = 0, i = 0;
    if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) i = 3;
    while (i < n) {
        uint8_t c = p[i];
        if (c == 0) return 0;
        if (c < 0x80) {
            if (c < 0x20 && c != '\n' && c != '\r' && c != '\t' && c != '\f' && c != 0x1b) ctrl++;
            i++;
            continue;
        }
        int need = (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
        if (need < 0) return 0;
        if (i + (size_t)need >= n) break;   // (a character cut at the end: still text)
        for (int k = 1; k <= need; k++)
            if ((p[i + k] & 0xC0) != 0x80) return 0;
        i += (size_t)need + 1;
    }
    return ctrl * 50 <= n;
}

static int utf16_bom(const uint8_t* p, size_t n) {
    return n >= 2 && ((p[0] == 0xFF && p[1] == 0xFE) || (p[0] == 0xFE && p[1] == 0xFF));
}

int attach_kind(const char* name, const uint8_t* p, size_t n) {
    if (attach_image_mime(p, n)) return ATT_IMAGE;
    if (n >= 5 && !memcmp(p, "%PDF-", 5)) return ATT_PDF;
    if (n >= 4 && !memcmp(p, "PK\3\4", 4) && (ends_with(name, ".docx") || ends_with(name, ".pptx"))) return ATT_DOCX;
    if (looks_text(p, n) || utf16_bom(p, n)) return ATT_TEXT;
    if (ends_with(name, ".svg")) return ATT_TEXT;
    return ATT_BINARY;
}

// ---- writing an attachment ----------------------------------------------------------------------------------------

// The name, without the characters that would end the tag early
static void put_name(Sb* out, const char* name) {
    for (const char* c = name && name[0] ? name : "attachment"; *c; c++) {
        char ch = *c == '"' || *c == '<' || *c == '>' || *c == '\n' || *c == '\r' ? '_' : *c;
        sb_add(out, &ch, 1);
    }
}

// Text into out, with the model's own tool tags broken (a file that holds "<tool_call>" must not read as a call) and
// cut at ATTACH_TEXT_MAX on a character's edge
void attach_safe_text(Sb* out, const char* p, size_t n) {
    size_t cut = n > ATTACH_TEXT_MAX ? ATTACH_TEXT_MAX : n;
    while (cut < n && cut > 0 && ((unsigned char)p[cut] & 0xC0) == 0x80) cut--;
    static const char* const tags[] = {"<tool_call>", "</tool_call>", "<tool_response>", "</tool_response>"};
    size_t i = 0, from = 0;
    while (i < cut) {
        if (p[i] == '<') {
            for (int t = 0; t < 4; t++) {
                size_t k = strlen(tags[t]);
                if (i + k <= cut && !memcmp(p + i, tags[t], k)) {
                    sb_add(out, p + from, i - from + 1);   // up to and with the '<'
                    sb_str(out, "\xE2\x81\xA0");            // WORD JOINER: the tag no longer reads as the special token
                    from = i + 1;
                    break;
                }
            }
        }
        i++;
    }
    sb_add(out, p + from, cut - from);
    if (cut < n) {
        char note[96];
        snprintf(note, sizeof(note), "\n[... the rest, %zu more bytes, was cut]", n - cut);
        sb_str(out, note);
    }
}

static void open_tag(Sb* out, const char* name, const char* type) {
    sb_str(out, "<file name=\"");
    put_name(out, name);
    sb_str(out, "\"");
    if (type) {
        sb_str(out, " type=\"");
        sb_str(out, type);
        sb_str(out, "\"");
    }
    sb_str(out, ">\n");
}

// UTF-16 (with its BOM) as UTF-8
static void utf16_text(const uint8_t* p, size_t n, Sb* out) {
    int be = p[0] == 0xFE;
    for (size_t i = 2; i + 1 < n; i += 2) {
        uint32_t c = be ? (uint32_t)p[i] << 8 | p[i + 1] : (uint32_t)p[i + 1] << 8 | p[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
            uint32_t d = be ? (uint32_t)p[i + 2] << 8 | p[i + 3] : (uint32_t)p[i + 3] << 8 | p[i + 2];
            if (d >= 0xDC00 && d < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00), i += 2;
        }
        char b[4];
        int k = c < 0x80 ? (b[0] = (char)c, 1)
                : c < 0x800 ? (b[0] = (char)(0xC0 | c >> 6), b[1] = (char)(0x80 | (c & 63)), 2)
                : c < 0x10000 ? (b[0] = (char)(0xE0 | c >> 12), b[1] = (char)(0x80 | (c >> 6 & 63)),
                                 b[2] = (char)(0x80 | (c & 63)), 3)
                              : (b[0] = (char)(0xF0 | c >> 18), b[1] = (char)(0x80 | (c >> 12 & 63)),
                                 b[2] = (char)(0x80 | (c >> 6 & 63)), b[3] = (char)(0x80 | (c & 63)), 4);
        sb_add(out, b, (size_t)k);
    }
}

int attach_file(const char* name, const uint8_t* p, size_t n, Sb* out) {
    int kind = attach_kind(name ? name : "", p, n);
    if (kind == ATT_IMAGE) {
        Sb url;
        sb_init(&url);
        sb_str(&url, "data:");
        sb_str(&url, attach_image_mime(p, n));
        sb_str(&url, ";base64,");
        b64_encode(p, n, &url);
        if (url.oom) {
            open_tag(out, name, "image");
            sb_str(out, "(The image is too large for the console's memory.)\n</file>");
        } else {
            attach_image_url(name, url.p, url.n, out);
        }
        sb_free(&url);
        return kind;
    }
    if (kind == ATT_PDF || kind == ATT_DOCX) {
        Sb text;
        sb_init(&text);
        int r = kind == ATT_PDF ? attach_pdf_text(p, n, &text) : attach_docx_text(p, n, &text);
        open_tag(out, name, kind == ATT_PDF ? "pdf" : "document");
        if (r == 0 && text.n) attach_safe_text(out, text.p, text.n);
        else sb_str(out, kind == ATT_PDF ? "(No text could be read from this PDF: it may be scanned pages, which are "
                                           "images.)"
                                         : "(No text could be read from this document.)");
        sb_str(out, "\n</file>");
        sb_free(&text);
        return kind;
    }
    if (kind == ATT_TEXT) {
        open_tag(out, name, NULL);
        if (utf16_bom(p, n)) {
            Sb t;
            sb_init(&t);
            utf16_text(p, n, &t);
            attach_safe_text(out, t.p ? t.p : "", t.n);
            sb_free(&t);
        } else {
            size_t skip = n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF ? 3 : 0;
            attach_safe_text(out, (const char*)p + skip, n - skip);
        }
        sb_str(out, "\n</file>");
        return kind;
    }
    char note[160];
    open_tag(out, name, "binary");
    snprintf(note, sizeof(note), "(A binary file of %zu bytes: its contents cannot be read as text.)\n</file>", n);
    sb_str(out, note);
    return kind;
}

// The last few descriptions, by the image's sum: the API reads a request's messages twice (which one is the
// question, then the prompt), and a client sends the whole conversation again with every message
#define VCACHE 8
static struct {
    char sum[65];
    char* text;
    int ok;
} vcache[VCACHE];
static int vcache_next;

void attach_image_url(const char* name, const char* url, size_t n, Sb* out) {
    uint8_t d[32];
    char sum[65];
    Sha256 s;
    sha256_init(&s);
    sha256_update(&s, url, n);
    sha256_final(&s, d);
    sha256_hex(d, sum);
    open_tag(out, name, "image");
    for (int i = 0; i < VCACHE; i++) {
        if (vcache[i].text && !strcmp(vcache[i].sum, sum)) {
            if (vcache[i].ok) sb_str(out, "Description of the image (by the vision model, as the user cannot be asked "
                                          "what it shows):\n");
            sb_str(out, vcache[i].text);
            sb_str(out, "\n</file>");
            return;
        }
    }
    Sb desc;
    sb_init(&desc);
    int ok = 0;
    if (!attach_vision) {
        sb_str(&desc, "(An image. No vision service is set up on the console (Settings > Tools), so its contents "
                      "cannot be seen: tell the user so if the question depends on it.)");
    } else if (attach_vision(url, n, name, &desc) == 0 && desc.n) {
        ok = 1;
    } else {
        Sb why;
        sb_init(&why);
        sb_str(&why, "(An image that could not be described: ");
        if (desc.p && desc.n) sb_add(&why, desc.p, desc.n);
        else sb_str(&why, "the vision service did not answer");
        sb_str(&why, ". Tell the user so if the question depends on it.)");
        sb_free(&desc);
        desc = why;
    }
    if (ok) sb_str(out, "Description of the image (by the vision model, as the user cannot be asked what it shows):\n");
    attach_safe_text(out, desc.p ? desc.p : "", desc.n);
    sb_str(out, "\n</file>");
    if (!desc.oom && desc.p) {   // (a failure is kept too: the same request reads the message twice)
        free(vcache[vcache_next].text);
        vcache[vcache_next].text = strdup(desc.p);
        vcache[vcache_next].ok = ok;
        memcpy(vcache[vcache_next].sum, sum, sizeof(sum));
        vcache_next = (vcache_next + 1) % VCACHE;
    }
    sb_free(&desc);
}

// ---- API content parts --------------------------------------------------------------------------------------------

static int str_of(const JNode* pool, int obj, const char* key, Sb* out) {
    int v = obj >= 0 ? json_get(pool, obj, key) : -1;
    if (v < 0 || pool[v].type != J_STR) return -1;
    json_str_sb(pool, v, out);
    return 0;
}

static int type_is(const JNode* pool, int part, const char* t) {
    int v = json_get(pool, part, "type");
    return v >= 0 && pool[v].type == J_STR && pool[v].slen == strlen(t) && !memcmp(pool[v].s, t, pool[v].slen);
}

// A file's data (a data: URL or bare base64) decoded and given to attach_file
static int part_file_data(const char* name, Sb* data, Sb* out) {
    const char* b = data->p;
    size_t n = data->n;
    if (n > 5 && !strncmp(b, "data:", 5)) {
        const char* comma = memchr(b, ',', n);
        if (!comma) return -1;
        int is_b64 = (size_t)(comma - b) >= 7 && !memcmp(comma - 7, ";base64", 7);
        n -= (size_t)(comma + 1 - b);
        b = comma + 1;
        if (!is_b64) {   // (a plain data: URL: the text as it is)
            attach_file(name, (const uint8_t*)b, n, out);
            return 0;
        }
    }
    uint8_t* raw;
    size_t rn;
    if (b64_decode(b, n, &raw, &rn)) return -1;
    attach_file(name, raw, rn, out);
    free(raw);
    return 0;
}

int attach_part(const JNode* pool, int part, Sb* out) {
    Sb a, b;
    sb_init(&a);
    sb_init(&b);
    int r = 0;
    if (type_is(pool, part, "image_url") || type_is(pool, part, "input_image")) {
        int iu = json_get(pool, part, "image_url");
        if (iu >= 0 && pool[iu].type == J_OBJ) str_of(pool, iu, "url", &a);   // chat.completions: {url, detail}
        else str_of(pool, part, "image_url", &a);                              // responses: a string
        if (a.n) attach_image_url("image", a.p, a.n, out);
        else r = -1;
    } else if (type_is(pool, part, "file") || type_is(pool, part, "input_file")) {
        int f = json_get(pool, part, "file");
        int o = f >= 0 && pool[f].type == J_OBJ ? f : part;
        str_of(pool, o, "filename", &b);
        if (str_of(pool, o, "file_data", &a) == 0 && a.n) {
            if (part_file_data(b.n ? b.p : "file", &a, out)) {
                open_tag(out, b.n ? b.p : "file", "binary");
                sb_str(out, "(The file's data could not be decoded.)\n</file>");
            }
        } else {
            open_tag(out, b.n ? b.p : "file", NULL);
            sb_str(out, "(The file was sent by reference only, which this console cannot fetch: send its contents as "
                        "file_data.)\n</file>");
        }
    } else if (type_is(pool, part, "input_audio")) {
        sb_str(out, "(An audio clip, which the API does not hear: hold Square on the console to dictate instead.)");
    } else {
        r = -1;
    }
    sb_free(&a);
    sb_free(&b);
    return r;
}

void attach_install(void) { api_part_hook = attach_part; }

// ---- PDF ------------------------------------------------------------------------------------------------------------

static const uint8_t* find_mem(const uint8_t* p, const uint8_t* e, const char* s) {
    size_t k = strlen(s);
    for (; p + k <= e; p++)
        if (*p == (uint8_t)s[0] && !memcmp(p, s, k)) return p;
    return NULL;
}

// zlib data (a FlateDecode stream) into a buffer that grows; NULL if it does not inflate
static uint8_t* inflate_any(const uint8_t* in, size_t n, size_t* out_n) {
    if (n < 3) return NULL;
    uint8_t* pad = malloc(n + 16);   // (the decoder reads a few bytes past its input)
    if (!pad) return NULL;
    memcpy(pad, in, n);
    memset(pad + n, 0, 16);
    size_t cap = n * 4 + 4096;
    uint8_t* out = NULL;
    for (int tries = 0; tries < 6; tries++, cap *= 4) {
        if (cap > (64u << 20)) break;
        uint8_t* o = realloc(out, cap);
        if (!o) break;
        out = o;
        int r = sinflate(out, (int)cap, pad + 2, (int)n - 2);   // (after the 2-byte zlib header)
        if (r >= 0) {
            free(pad);
            *out_n = (size_t)r;
            return out;
        }
        if (r != -2) break;
    }
    free(pad);
    free(out);
    return NULL;
}

// A PDF string "( ... )" starting at p (after the '('): its bytes into out; returns the position after it
static const uint8_t* pdf_string(const uint8_t* p, const uint8_t* e, Sb* out) {
    int depth = 1;
    while (p < e) {
        uint8_t c = *p++;
        if (c == '\\' && p < e) {
            uint8_t d = *p++;
            char ch = d == 'n' ? '\n' : d == 'r' ? '\r' : d == 't' ? '\t' : d == 'b' ? '\b' : d == 'f' ? '\f' : (char)d;
            if (d >= '0' && d <= '7') {
                int v = d - '0';
                for (int k = 0; k < 2 && p < e && *p >= '0' && *p <= '7'; k++) v = v * 8 + (*p++ - '0');
                ch = (char)v;
            }
            if (d == '\r' || d == '\n') continue;
            sb_add(out, &ch, 1);
            continue;
        }
        if (c == '(') depth++;
        if (c == ')' && --depth == 0) break;
        sb_add(out, (const char*)&c, 1);
    }
    return p;
}

// Latin-1 bytes of a PDF string (the usual simple fonts) as UTF-8; a UTF-16 string (FE FF) too
static void pdf_put(Sb* out, const uint8_t* s, size_t n) {
    if (n >= 2 && s[0] == 0xFE && s[1] == 0xFF) {
        utf16_text(s, n, out);
        return;
    }
    for (size_t i = 0; i < n; i++) {
        uint8_t c = s[i];
        if (c < 0x80) {
            if (c >= 0x20 || c == '\n' || c == '\t') sb_add(out, (const char*)&c, 1);
        } else {
            char b[2] = {(char)(0xC0 | c >> 6), (char)(0x80 | (c & 63))};
            sb_add(out, b, 2);
        }
    }
}

// The text operators of one content stream (BT ... ET: Tj, TJ, ', " and the moves that start a new line)
static void pdf_content(const uint8_t* p, const uint8_t* e, Sb* out) {
    Sb str;
    sb_init(&str);
    double last_num = 0, prev_num = 0;
    int in_array = 0;
    while (p < e) {
        uint8_t c = *p;
        if (c == '(') {
            str.n = 0;
            p = pdf_string(p + 1, e, &str);
            if (in_array) pdf_put(out, (const uint8_t*)str.p, str.n);
            continue;
        }
        if (c == '[') in_array = 1, str.n = 0;
        else if (c == ']') in_array = 0;
        else if (c == '%') {   // a comment
            while (p < e && *p != '\n' && *p != '\r') p++;
            continue;
        } else if ((c >= '0' && c <= '9') || c == '-' || c == '.') {
            char num[32];
            int k = 0;
            while (p < e && k < 31 && ((*p >= '0' && *p <= '9') || *p == '-' || *p == '.')) num[k++] = (char)*p++;
            num[k] = 0;
            prev_num = last_num;
            last_num = atof(num);
            if (in_array && last_num < -180) sb_add(out, " ", 1);   // (a wide gap inside TJ: a space)
            continue;
        } else if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '\'' || c == '"' || c == '*') {
            char op[4] = {0};
            int k = 0;
            while (p < e && k < 3 && ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '*' || *p == '\'' ||
                                      *p == '"'))
                op[k++] = (char)*p++;
            if (!strcmp(op, "Tj") || !strcmp(op, "'") || !strcmp(op, "\"")) {
                if (op[0] != 'T') sb_add(out, "\n", 1);
                pdf_put(out, (const uint8_t*)str.p, str.n);
            } else if (!strcmp(op, "T*") || !strcmp(op, "ET")) {
                sb_add(out, "\n", 1);
            } else if ((!strcmp(op, "Td") || !strcmp(op, "TD")) && last_num != 0) {
                sb_add(out, "\n", 1);
            } else if ((!strcmp(op, "Td") || !strcmp(op, "TD")) && prev_num > 0) {
                sb_add(out, " ", 1);
            }
            continue;
        }
        p++;
    }
    sb_free(&str);
}

int attach_pdf_text(const uint8_t* p, size_t n, Sb* out) {
    const uint8_t* e = p + n;
    size_t start = out->n;
    for (const uint8_t* s = find_mem(p, e, "stream"); s && out->n - start < ATTACH_TEXT_MAX;
         s = find_mem(s + 6, e, "stream")) {
        if (s >= p + 3 && !memcmp(s - 3, "end", 3)) continue;   // (endstream)
        const uint8_t* d = s + 6;
        if (d < e && *d == '\r') d++;
        if (d < e && *d == '\n') d++;
        const uint8_t* end = find_mem(d, e, "endstream");
        if (!end) break;
        const uint8_t* dict = s - 600 > p ? s - 600 : p;   // the stream's dictionary, just before it
        const uint8_t* dl = NULL;
        for (const uint8_t* q = find_mem(dict, s, "<<"); q; q = find_mem(q + 2, s, "<<")) dl = q;
        int flate = dl && find_mem(dl, s, "/FlateDecode") != NULL;
        int other = dl && (find_mem(dl, s, "/DCTDecode") || find_mem(dl, s, "/JPXDecode") || find_mem(dl, s, "/Image") ||
                           find_mem(dl, s, "/LZWDecode") || find_mem(dl, s, "/CCITTFax"));
        if (!other) {
            size_t dn = 0;
            uint8_t* dec = flate ? inflate_any(d, (size_t)(end - d), &dn) : NULL;
            const uint8_t* c = flate ? dec : d;
            size_t cn = flate ? dn : (size_t)(end - d);
            if (c && find_mem(c, c + cn, "BT") && (find_mem(c, c + cn, "Tj") || find_mem(c, c + cn, "TJ"))) {
                Sb t;
                sb_init(&t);
                pdf_content(c, c + cn, &t);
                size_t printable = 0;   // (a font with its own codes gives noise: such a stream is left out)
                for (size_t i = 0; i < t.n; i++) printable += (unsigned char)t.p[i] >= 0x20 || t.p[i] == '\n';
                if (t.n && printable * 10 >= t.n * 9) sb_add(out, t.p, t.n);
                sb_free(&t);
            }
            free(dec);
        }
        s = end;
    }
    // (lines of nothing but spaces and repeated blank lines go)
    size_t w = start;
    int nl = 2;
    for (size_t i = start; i < out->n; i++) {
        char c = out->p[i];
        if (c == '\n') {
            while (w > start && out->p[w - 1] == ' ') w--;
            if (++nl > 2) continue;
        } else if (c == ' ' && nl) {
            continue;
        } else {
            nl = 0;
        }
        out->p[w++] = c;
    }
    out->n = w;
    if (out->p) out->p[w] = 0;
    return out->n > start ? 0 : -1;
}

// ---- Word and PowerPoint (.docx, .pptx: zip files of XML) -----------------------------------------------------------

static uint32_t rd16(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t rd32(const uint8_t* p) { return rd16(p) | rd16(p + 2) << 16; }

// One zip entry's data, inflated; NULL if absent or not readable
static uint8_t* zip_entry(const uint8_t* z, size_t n, uint32_t cd_off, size_t* out_n) {
    if (cd_off + 46 > n || rd32(z + cd_off) != 0x02014b50) return NULL;
    const uint8_t* c = z + cd_off;
    uint32_t method = rd16(c + 10), csize = rd32(c + 20), usize = rd32(c + 24), loff = rd32(c + 42);
    if ((size_t)loff + 30 > n || rd32(z + loff) != 0x04034b50) return NULL;
    size_t data = (size_t)loff + 30 + rd16(z + loff + 26) + rd16(z + loff + 28);
    if (data + csize > n || usize > (64u << 20)) return NULL;
    uint8_t* out = malloc((size_t)usize + 1);
    if (!out) return NULL;
    if (method == 0 && csize == usize) {
        memcpy(out, z + data, usize);
    } else if (method == 8) {
        uint8_t* pad = malloc((size_t)csize + 16);
        int r = -1;
        if (pad) {
            memcpy(pad, z + data, csize);
            memset(pad + csize, 0, 16);
            r = sinflate(out, (int)usize, pad, (int)csize);
            free(pad);
        }
        if (r != (int)usize) {
            free(out);
            return NULL;
        }
    } else {
        free(out);
        return NULL;
    }
    out[usize] = 0;
    *out_n = usize;
    return out;
}

// The text of WordprocessingML / DrawingML: <w:t> or <a:t> runs, a line per paragraph (<w:p>, <a:p>)
static void ooxml_text(const char* x, size_t n, Sb* out) {
    const char* e = x + n;
    int in_t = 0;
    for (const char* p = x; p < e;) {
        if (*p == '<') {
            const char* gt = memchr(p, '>', (size_t)(e - p));
            if (!gt) break;
            int close = p[1] == '/';
            const char* nm = p + 1 + close;
            size_t nl = 0;
            while (nm + nl < gt && nm[nl] != ' ' && nm[nl] != '/' && nm[nl] != '>') nl++;
            int is_t = nl == 3 && (nm[0] == 'w' || nm[0] == 'a') && nm[1] == ':' && nm[2] == 't';
            int is_p = nl == 3 && (nm[0] == 'w' || nm[0] == 'a') && nm[1] == ':' && nm[2] == 'p';
            if (is_t) in_t = !close && gt[-1] != '/';
            if (is_p && close) sb_add(out, "\n", 1);
            if (!close && nl == 5 && !memcmp(nm, "w:tab", 5)) sb_add(out, "\t", 1);
            if (!close && ((nl == 4 && !memcmp(nm, "w:br", 4)) || (nl == 4 && !memcmp(nm, "a:br", 4))))
                sb_add(out, "\n", 1);
            p = gt + 1;
            continue;
        }
        const char* lt = memchr(p, '<', (size_t)(e - p));
        const char* te = lt ? lt : e;
        if (in_t) {   // the run's text, its entities decoded
            for (const char* q = p; q < te; q++) {
                if (*q != '&') {
                    sb_add(out, q, 1);
                    continue;
                }
                const char* sc = memchr(q, ';', (size_t)(te - q));
                if (!sc || sc - q > 10) {
                    sb_add(out, q, 1);
                    continue;
                }
                size_t k = (size_t)(sc - q - 1);
                const char* ent = q + 1;
                if (k == 3 && !memcmp(ent, "amp", 3)) sb_add(out, "&", 1);
                else if (k == 2 && !memcmp(ent, "lt", 2)) sb_add(out, "<", 1);
                else if (k == 2 && !memcmp(ent, "gt", 2)) sb_add(out, ">", 1);
                else if (k == 4 && !memcmp(ent, "quot", 4)) sb_add(out, "\"", 1);
                else if (k == 4 && !memcmp(ent, "apos", 4)) sb_add(out, "'", 1);
                else if (k >= 2 && ent[0] == '#') {
                    unsigned long cp = ent[1] == 'x' ? strtoul(ent + 2, NULL, 16) : strtoul(ent + 1, NULL, 10);
                    char b[4];
                    int bl = cp < 0x80 ? (b[0] = (char)cp, 1)
                             : cp < 0x800 ? (b[0] = (char)(0xC0 | cp >> 6), b[1] = (char)(0x80 | (cp & 63)), 2)
                                          : (b[0] = (char)(0xE0 | cp >> 12), b[1] = (char)(0x80 | (cp >> 6 & 63)),
                                             b[2] = (char)(0x80 | (cp & 63)), 3);
                    sb_add(out, b, (size_t)bl);
                }
                q = sc;
            }
        }
        p = te;
    }
}

int attach_docx_text(const uint8_t* z, size_t n, Sb* out) {
    if (n < 22) return -1;
    size_t eocd = 0;   // the end of central directory record, within the last 64 KiB
    for (size_t i = n - 22;; i--) {
        if (rd32(z + i) == 0x06054b50) {
            eocd = i + 1;
            break;
        }
        if (i == 0 || n - i > 65557) break;
    }
    if (!eocd) return -1;
    const uint8_t* ed = z + eocd - 1;
    uint32_t entries = rd16(ed + 10), cd = rd32(ed + 16);
    size_t start = out->n;
    // Word: word/document.xml; PowerPoint: ppt/slides/slide1.xml, slide2.xml... in their number's order
    for (int slide = 0; slide <= 999; slide++) {
        char want[48];
        if (slide == 0) snprintf(want, sizeof(want), "word/document.xml");
        else snprintf(want, sizeof(want), "ppt/slides/slide%d.xml", slide);
        int found = 0;
        uint32_t off = cd;
        for (uint32_t k = 0; k < entries && (size_t)off + 46 <= n && rd32(z + off) == 0x02014b50; k++) {
            uint32_t nl = rd16(z + off + 28);
            if (nl == strlen(want) && (size_t)off + 46 + nl <= n && !memcmp(z + off + 46, want, nl)) {
                size_t xn = 0;
                uint8_t* x = zip_entry(z, n, off, &xn);
                if (x) {
                    if (slide) {
                        char h[32];
                        snprintf(h, sizeof(h), "%s[Slide %d]\n", out->n > start ? "\n" : "", slide);
                        sb_str(out, h);
                    }
                    ooxml_text((const char*)x, xn, out);
                    free(x);
                    found = 1;
                }
                break;
            }
            off += 46 + nl + rd16(z + off + 30) + rd16(z + off + 32);
        }
        if (!found && slide > 0) break;
    }
    return out->n > start ? 0 : -1;
}
