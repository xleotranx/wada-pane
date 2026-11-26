#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>
#include <bcrypt.h>

#include "snap_storage.h"
#include "wada_iface.h"
#include "wada_instance.h"
#include "wada_store_sqlite.h"

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

struct snap_storage {
    CRITICAL_SECTION cs;
    char data_dir[512];
    char db_path[640];
    wada_instance *lock;
    const wada_store_ops *ops;
    wada_store *store;
};

static wada_slice slice_from_str(const char *s) {
    wada_slice sl = { (const uint8_t *)s, s ? strlen(s) : 0 };
    return sl;
}

/* ---- Dynamic string builder for JSON serialization ---- */

typedef struct strbuf {
    char *data;
    size_t len;
    size_t cap;
    bool oom;
} strbuf;

static void sb_init(strbuf *b) {
    memset(b, 0, sizeof *b);
}

static void sb_free(strbuf *b) {
    free(b->data);
    memset(b, 0, sizeof *b);
}

static bool sb_reserve(strbuf *b, size_t extra) {
    if (b->oom) return false;
    if (b->len + extra + 1 <= b->cap) return true;
    size_t ncap = b->cap ? b->cap * 2 : 512;
    while (ncap < b->len + extra + 1) ncap *= 2;
    char *nd = (char *)realloc(b->data, ncap);
    if (!nd) { b->oom = true; return false; }
    b->data = nd;
    b->cap = ncap;
    return true;
}

static void sb_puts(strbuf *b, const char *s) {
    size_t n = strlen(s);
    if (!sb_reserve(b, n)) return;
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void sb_putc(strbuf *b, char c) {
    if (!sb_reserve(b, 1)) return;
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
}

static void sb_printf(strbuf *b, const char *fmt, ...) {
    char tmp[128];
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n <= 0) {
        va_end(ap2);
        return;
    }
    if ((size_t)n < sizeof tmp) {
        va_end(ap2);
        sb_puts(b, tmp);
        return;
    }
    if (sb_reserve(b, (size_t)n)) {
        vsnprintf(b->data + b->len, (size_t)n + 1, fmt, ap2);
        b->len += (size_t)n;
        b->data[b->len] = '\0';
    }
    va_end(ap2);
}

static void sb_json_str(strbuf *b, const char *s) {
    sb_putc(b, '"');
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            switch (*p) {
                case '"':  sb_puts(b, "\\\""); break;
                case '\\': sb_puts(b, "\\\\"); break;
                case '\b': sb_puts(b, "\\b"); break;
                case '\f': sb_puts(b, "\\f"); break;
                case '\n': sb_puts(b, "\\n"); break;
                case '\r': sb_puts(b, "\\r"); break;
                case '\t': sb_puts(b, "\\t"); break;
                default:
                    if (*p < 0x20) {
                        sb_printf(b, "\\u%04x", (unsigned)*p);
                    } else {
                        sb_putc(b, (char)*p);
                    }
                    break;
            }
        }
    }
    sb_putc(b, '"');
}

/* ---- Minimal strict JSON AST parser (pure C99) ---- */

typedef enum jtype {
    J_NULL = 0, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ
} jtype;

typedef struct jval jval;

typedef struct jpair {
    char *key;
    jval *val;
} jpair;

struct jval {
    jtype type;
    bool bval;
    double nval;
    char *sval;
    jval **items;
    jpair *pairs;
    int count;
    int cap;
};

static void jval_free(jval *v) {
    if (!v) return;
    if (v->type == J_STR) {
        free(v->sval);
    } else if (v->type == J_ARR) {
        for (int i = 0; i < v->count; i++) jval_free(v->items[i]);
        free(v->items);
    } else if (v->type == J_OBJ) {
        for (int i = 0; i < v->count; i++) {
            free(v->pairs[i].key);
            jval_free(v->pairs[i].val);
        }
        free(v->pairs);
    }
    free(v);
}

static const jval *jobj_get(const jval *obj, const char *key) {
    if (!obj || obj->type != J_OBJ || !key) return NULL;
    for (int i = 0; i < obj->count; i++) {
        if (strcmp(obj->pairs[i].key, key) == 0) return obj->pairs[i].val;
    }
    return NULL;
}

typedef struct jparser {
    const char *p;
    const char *end;
    int depth;
} jparser;

static void jp_ws(jparser *jp) {
    while (jp->p < jp->end && (*jp->p == ' ' || *jp->p == '\t' || *jp->p == '\r' || *jp->p == '\n')) {
        jp->p++;
    }
}

static jval *jp_parse_val(jparser *jp);

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static void sb_append_utf8(strbuf *b, uint32_t cp) {
    if (cp < 0x80) {
        sb_putc(b, (char)cp);
    } else if (cp < 0x800) {
        sb_putc(b, (char)(0xC0 | (cp >> 6)));
        sb_putc(b, (char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        sb_putc(b, (char)(0xE0 | (cp >> 12)));
        sb_putc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
        sb_putc(b, (char)(0x80 | (cp & 0x3F)));
    } else {
        sb_putc(b, (char)(0xF0 | (cp >> 18)));
        sb_putc(b, (char)(0x80 | ((cp >> 12) & 0x3F)));
        sb_putc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
        sb_putc(b, (char)(0x80 | (cp & 0x3F)));
    }
}

static char *jp_parse_string_raw(jparser *jp) {
    if (jp->p >= jp->end || *jp->p != '"') return NULL;
    jp->p++;
    strbuf sb;
    sb_init(&sb);
    sb_reserve(&sb, 16);
    while (jp->p < jp->end) {
        char c = *jp->p++;
        if (c == '"') {
            if (!sb.data) {
                char *empty = (char *)calloc(1, 1);
                return empty;
            }
            return sb.data;
        }
        if ((unsigned char)c < 0x20) { sb_free(&sb); return NULL; }
        if (c == '\\') {
            if (jp->p >= jp->end) { sb_free(&sb); return NULL; }
            char e = *jp->p++;
            switch (e) {
                case '"':  sb_putc(&sb, '"'); break;
                case '\\': sb_putc(&sb, '\\'); break;
                case '/':  sb_putc(&sb, '/'); break;
                case 'b':  sb_putc(&sb, '\b'); break;
                case 'f':  sb_putc(&sb, '\f'); break;
                case 'n':  sb_putc(&sb, '\n'); break;
                case 'r':  sb_putc(&sb, '\r'); break;
                case 't':  sb_putc(&sb, '\t'); break;
                case 'u': {
                    if (jp->end - jp->p < 4) { sb_free(&sb); return NULL; }
                    uint32_t u = 0;
                    for (int i = 0; i < 4; i++) {
                        int hv = hex_val(jp->p[i]);
                        if (hv < 0) { sb_free(&sb); return NULL; }
                        u = (u << 4) | (uint32_t)hv;
                    }
                    jp->p += 4;
                    if (u >= 0xD800 && u <= 0xDBFF && jp->end - jp->p >= 6 &&
                        jp->p[0] == '\\' && jp->p[1] == 'u') {
                        uint32_t lo = 0;
                        bool ok = true;
                        for (int i = 0; i < 4; i++) {
                            int hv = hex_val(jp->p[2 + i]);
                            if (hv < 0) { ok = false; break; }
                            lo = (lo << 4) | (uint32_t)hv;
                        }
                        if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                            jp->p += 6;
                            u = 0x10000 + (((u - 0xD800) << 10) | (lo - 0xDC00));
                        }
                    }
                    sb_append_utf8(&sb, u);
                    break;
                }
                default:
                    sb_free(&sb);
                    return NULL;
            }
        } else {
            sb_putc(&sb, c);
        }
        if (sb.oom) { sb_free(&sb); return NULL; }
    }
    sb_free(&sb);
    return NULL;
}

static jval *jp_parse_val(jparser *jp) {
    jp_ws(jp);
    if (jp->p >= jp->end || jp->depth > 32) return NULL;
    char c = *jp->p;

    if (c == '"') {
        char *s = jp_parse_string_raw(jp);
        if (!s) return NULL;
        jval *v = (jval *)calloc(1, sizeof *v);
        if (!v) { free(s); return NULL; }
        v->type = J_STR;
        v->sval = s;
        return v;
    }
    if (c == '{') {
        jp->p++;
        jp->depth++;
        jval *v = (jval *)calloc(1, sizeof *v);
        if (!v) return NULL;
        v->type = J_OBJ;
        jp_ws(jp);
        if (jp->p < jp->end && *jp->p == '}') {
            jp->p++;
            jp->depth--;
            return v;
        }
        for (;;) {
            jp_ws(jp);
            char *key = jp_parse_string_raw(jp);
            if (!key) { jval_free(v); return NULL; }
            jp_ws(jp);
            if (jp->p >= jp->end || *jp->p != ':') { free(key); jval_free(v); return NULL; }
            jp->p++;
            jval *val = jp_parse_val(jp);
            if (!val) { free(key); jval_free(v); return NULL; }
            if (v->count >= v->cap) {
                int ncap = v->cap ? v->cap * 2 : 8;
                jpair *np = (jpair *)realloc(v->pairs, (size_t)ncap * sizeof(jpair));
                if (!np) { free(key); jval_free(val); jval_free(v); return NULL; }
                v->pairs = np;
                v->cap = ncap;
            }
            v->pairs[v->count].key = key;
            v->pairs[v->count].val = val;
            v->count++;
            jp_ws(jp);
            if (jp->p < jp->end && *jp->p == ',') { jp->p++; continue; }
            if (jp->p < jp->end && *jp->p == '}') { jp->p++; break; }
            jval_free(v);
            return NULL;
        }
        jp->depth--;
        return v;
    }
    if (c == '[') {
        jp->p++;
        jp->depth++;
        jval *v = (jval *)calloc(1, sizeof *v);
        if (!v) return NULL;
        v->type = J_ARR;
        jp_ws(jp);
        if (jp->p < jp->end && *jp->p == ']') {
            jp->p++;
            jp->depth--;
            return v;
        }
        for (;;) {
            jval *item = jp_parse_val(jp);
            if (!item) { jval_free(v); return NULL; }
            if (v->count >= v->cap) {
                int ncap = v->cap ? v->cap * 2 : 8;
                jval **ni = (jval **)realloc(v->items, (size_t)ncap * sizeof(jval *));
                if (!ni) { jval_free(item); jval_free(v); return NULL; }
                v->items = ni;
                v->cap = ncap;
            }
            v->items[v->count++] = item;
            jp_ws(jp);
            if (jp->p < jp->end && *jp->p == ',') { jp->p++; continue; }
            if (jp->p < jp->end && *jp->p == ']') { jp->p++; break; }
            jval_free(v);
            return NULL;
        }
        jp->depth--;
        return v;
    }
    if (c == 't' && jp->end - jp->p >= 4 && memcmp(jp->p, "true", 4) == 0) {
        jp->p += 4;
        jval *v = (jval *)calloc(1, sizeof *v);
        if (!v) return NULL;
        v->type = J_BOOL;
        v->bval = true;
        return v;
    }
    if (c == 'f' && jp->end - jp->p >= 5 && memcmp(jp->p, "false", 5) == 0) {
        jp->p += 5;
        jval *v = (jval *)calloc(1, sizeof *v);
        if (!v) return NULL;
        v->type = J_BOOL;
        v->bval = false;
        return v;
    }
    if (c == 'n' && jp->end - jp->p >= 4 && memcmp(jp->p, "null", 4) == 0) {
        jp->p += 4;
        jval *v = (jval *)calloc(1, sizeof *v);
        if (!v) return NULL;
        v->type = J_NULL;
        return v;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        char buf[64];
        const char *start = jp->p;
        if (*jp->p == '-') jp->p++;
        while (jp->p < jp->end && isdigit((unsigned char)*jp->p)) jp->p++;
        if (jp->p < jp->end && *jp->p == '.') {
            jp->p++;
            while (jp->p < jp->end && isdigit((unsigned char)*jp->p)) jp->p++;
        }
        if (jp->p < jp->end && (*jp->p == 'e' || *jp->p == 'E')) {
            jp->p++;
            if (jp->p < jp->end && (*jp->p == '+' || *jp->p == '-')) jp->p++;
            while (jp->p < jp->end && isdigit((unsigned char)*jp->p)) jp->p++;
        }
        size_t n = (size_t)(jp->p - start);
        if (n == 0 || n >= sizeof buf) return NULL;
        memcpy(buf, start, n);
        buf[n] = '\0';
        char *ep = NULL;
        double d = strtod(buf, &ep);
        if (ep != buf + n || !isfinite(d)) return NULL;
        jval *v = (jval *)calloc(1, sizeof *v);
        if (!v) return NULL;
        v->type = J_NUM;
        v->nval = d;
        return v;
    }
    return NULL;
}

static jval *parse_json_bytes(const uint8_t *p, size_t n, wada_err *err) {
    if (!p || n == 0) {
        wada_err_set(err, WADA_ERR_INVALID, "empty JSON payload");
        return NULL;
    }
    jparser jp = { (const char *)p, (const char *)p + n, 0 };
    jval *v = jp_parse_val(&jp);
    if (!v) {
        wada_err_set(err, WADA_ERR_INVALID, "JSON parse failed");
        return NULL;
    }
    jp_ws(&jp);
    if (jp.p != jp.end) {
        jval_free(v);
        wada_err_set(err, WADA_ERR_INVALID, "trailing characters after JSON");
        return NULL;
    }
    return v;
}

/* ---- Helpers ---- */

static bool generate_salt_hex(char out[65]) {
    uint8_t bytes[32];
    if (BCryptGenRandom(NULL, bytes, (ULONG)sizeof bytes, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        uint64_t t = GetTickCount64() ^ ((uint64_t)GetCurrentProcessId() << 32);
        for (int i = 0; i < 32; i++) {
            t = t * 6364136223846793005ULL + 1442695040888963407ULL;
            bytes[i] = (uint8_t)(t >> 56);
        }
    }
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hex[(bytes[i] >> 4) & 0xf];
        out[i * 2 + 1] = hex[bytes[i] & 0xf];
    }
    out[64] = '\0';
    return true;
}

bool snap_storage_resolve_dir(char *out, size_t cap, wada_err *err) {
    if (!out || cap == 0) {
        wada_err_set(err, WADA_ERR_INVALID, "resolve_dir: invalid buffer");
        return false;
    }
    const wchar_t *env_dir = _wgetenv(L"WADA_SNAP_DATA_DIR");
    if (env_dir && env_dir[0]) {
        if (WideCharToMultiByte(CP_UTF8, 0, env_dir, -1, out, (int)cap, NULL, NULL) > 0 && out[0]) {
            return true;
        }
    }
    PWSTR local_app = NULL;
    if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_LocalAppData, 0, NULL, &local_app)) && local_app) {
        char base[440] = {0};
        WideCharToMultiByte(CP_UTF8, 0, local_app, -1, base, (int)sizeof base, NULL, NULL);
        CoTaskMemFree(local_app);
        if (base[0]) {
            snprintf(out, cap, "%s\\Wada Snap", base);
            return true;
        }
    }
    const wchar_t *fallback = _wgetenv(L"LOCALAPPDATA");
    if (fallback && fallback[0]) {
        char base[440] = {0};
        if (WideCharToMultiByte(CP_UTF8, 0, fallback, -1, base, (int)sizeof base, NULL, NULL) > 0 && base[0]) {
            snprintf(out, cap, "%s\\Wada Snap", base);
            return true;
        }
    }
    wada_err_set(err, WADA_ERR_IO, "cannot resolve LocalAppData directory");
    return false;
}

static bool ensure_dir_recursive(const char *path, wada_err *err) {
    WCHAR wpath[1024] = {0};
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024) <= 0) {
        wada_err_set(err, WADA_ERR_IO, "invalid data directory path");
        return false;
    }
    int rc = SHCreateDirectoryExW(NULL, wpath, NULL);
    if (rc == ERROR_SUCCESS || rc == ERROR_ALREADY_EXISTS || rc == ERROR_FILE_EXISTS) {
        return true;
    }
    wada_err_set(err, WADA_ERR_IO, "cannot create data directory (error %d)", rc);
    return false;
}

/* ---- Domain JSON codecs (100% compatible with macOS schema) ---- */

static void encode_layout_json(strbuf *b, const snap_layout *l) {
    sb_puts(b, "{\"version\":");
    sb_printf(b, "%d", SNAP_RECORD_VERSION);
    sb_puts(b, ",\"id\":");
    sb_json_str(b, l->id);
    sb_puts(b, ",\"name\":");
    sb_json_str(b, l->name);
    sb_puts(b, ",\"zones\":[");
    for (int i = 0; i < l->zone_count; i++) {
        const snap_zone *z = &l->zones[i];
        if (i > 0) sb_putc(b, ',');
        sb_puts(b, "{\"id\":");
        sb_json_str(b, z->id);
        sb_printf(b, ",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}", z->x, z->y, z->w, z->h);
    }
    sb_puts(b, "]}");
}

static bool jnum_to_int(const jval *v, int *out) {
    if (!v || v->type != J_NUM || !isfinite(v->nval)) return false;
    if (v->nval < (double)INT_MIN || v->nval > (double)INT_MAX) return false;
    if (out) *out = (int)v->nval;
    return true;
}

static wada_status decode_layout_jval(const jval *obj, bool require_version,
                                      snap_layout *out, bool *out_unknown_ver, wada_err *err) {
    if (!obj || obj->type != J_OBJ) {
        return wada_err_set(err, WADA_ERR_INVALID, "layout record is not a JSON object");
    }
    if (require_version) {
        const jval *ver = jobj_get(obj, "version");
        int iv = 0;
        if (!jnum_to_int(ver, &iv)) {
            return wada_err_set(err, WADA_ERR_INVALID, "layout missing version");
        }
        if (iv > SNAP_RECORD_VERSION) {
            if (out_unknown_ver) *out_unknown_ver = true;
            return wada_err_set(err, WADA_ERR_UNSUPPORTED, "layout version %d is newer than supported (%d)",
                                iv, SNAP_RECORD_VERSION);
        }
        if (iv < 1) {
            return wada_err_set(err, WADA_ERR_INVALID, "layout version %d invalid", iv);
        }
    }
    const jval *lid = jobj_get(obj, "id");
    const jval *name = jobj_get(obj, "name");
    const jval *zones = jobj_get(obj, "zones");
    if (!lid || lid->type != J_STR || !name || name->type != J_STR || !zones || zones->type != J_ARR) {
        return wada_err_set(err, WADA_ERR_INVALID, "layout missing id, name, or zones");
    }
    if (strlen(lid->sval) >= SNAP_MAX_ID_BYTES) {
        return wada_err_set(err, WADA_ERR_INVALID, "layout id exceeds limit");
    }
    if (strlen(name->sval) >= SNAP_MAX_NAME_BYTES) {
        return wada_err_set(err, WADA_ERR_INVALID, "layout name exceeds 128 bytes");
    }
    if (zones->count <= 0 || zones->count > SNAP_MAX_ZONES) {
        return wada_err_set(err, WADA_ERR_INVALID, "layout zone count %d out of bounds", zones->count);
    }

    memset(out, 0, sizeof *out);
    snprintf(out->id, sizeof out->id, "%s", lid->sval);
    snprintf(out->name, sizeof out->name, "%s", name->sval);
    out->builtin = false;
    out->zone_count = zones->count;

    for (int i = 0; i < zones->count; i++) {
        const jval *zd = zones->items[i];
        if (!zd || zd->type != J_OBJ) {
            return wada_err_set(err, WADA_ERR_INVALID, "zone %d is not an object", i);
        }
        const jval *zid = jobj_get(zd, "id");
        const jval *zx = jobj_get(zd, "x");
        const jval *zy = jobj_get(zd, "y");
        const jval *zw = jobj_get(zd, "w");
        const jval *zh = jobj_get(zd, "h");
        int ix = 0, iy = 0, iw = 0, ih = 0;
        if (!zid || zid->type != J_STR ||
            !jnum_to_int(zx, &ix) || !jnum_to_int(zy, &iy) ||
            !jnum_to_int(zw, &iw) || !jnum_to_int(zh, &ih)) {
            return wada_err_set(err, WADA_ERR_INVALID, "zone %d has invalid fields", i);
        }
        snprintf(out->zones[i].id, sizeof out->zones[i].id, "%s", zid->sval);
        out->zones[i].x = ix;
        out->zones[i].y = iy;
        out->zones[i].w = iw;
        out->zones[i].h = ih;
    }
    return snap_layout_validate(out, err);
}

static void encode_tray_json(strbuf *b, const snap_tray_config *cfg) {
    sb_puts(b, "{\"version\":");
    sb_printf(b, "%d", SNAP_RECORD_VERSION);
    sb_puts(b, ",\"stacks\":[");
    for (int s = 0; s < cfg->stack_count; s++) {
        if (s > 0) sb_putc(b, ',');
        sb_putc(b, '[');
        for (int k = 0; k < cfg->stacks[s].count; k++) {
            if (k > 0) sb_putc(b, ',');
            sb_json_str(b, cfg->stacks[s].layout_ids[k]);
        }
        sb_putc(b, ']');
    }
    sb_printf(b, "],\"visible_stacks\":%d,\"vertical_fraction\":%.6g,\"gap_px\":%.6g,\"dwell_ms\":%d}",
              cfg->visible_stacks, cfg->vertical_fraction, cfg->gap_px, cfg->dwell_ms);
}

static wada_status decode_tray_jval(const jval *obj, bool require_version,
                                    snap_tray_config *out, bool *out_unknown_ver, wada_err *err) {
    if (!obj || obj->type != J_OBJ) {
        return wada_err_set(err, WADA_ERR_INVALID, "tray record is not a JSON object");
    }
    if (require_version) {
        const jval *ver = jobj_get(obj, "version");
        int iv = 0;
        if (!jnum_to_int(ver, &iv)) {
            return wada_err_set(err, WADA_ERR_INVALID, "tray missing version");
        }
        if (iv > SNAP_RECORD_VERSION) {
            if (out_unknown_ver) *out_unknown_ver = true;
            return wada_err_set(err, WADA_ERR_UNSUPPORTED, "tray version %d is newer than supported (%d)",
                                iv, SNAP_RECORD_VERSION);
        }
        if (iv < 1) return wada_err_set(err, WADA_ERR_INVALID, "tray version invalid");
    }
    const jval *stacks = jobj_get(obj, "stacks");
    if (!stacks || stacks->type != J_ARR || stacks->count > SNAP_MAX_STACKS) {
        return wada_err_set(err, WADA_ERR_INVALID, "tray stacks invalid");
    }

    snap_tray_config_init_defaults(out);
    out->stack_count = stacks->count;
    for (int s = 0; s < stacks->count; s++) {
        const jval *ids = stacks->items[s];
        if (!ids || ids->type != J_ARR || ids->count == 0 || ids->count > SNAP_MAX_STACK_ITEMS) {
            return wada_err_set(err, WADA_ERR_INVALID, "tray stack %d invalid", s);
        }
        out->stacks[s].count = ids->count;
        for (int k = 0; k < ids->count; k++) {
            const jval *lid = ids->items[k];
            if (!lid || lid->type != J_STR || !lid->sval[0]) {
                return wada_err_set(err, WADA_ERR_INVALID, "tray stack %d item %d invalid", s, k);
            }
            snprintf(out->stacks[s].layout_ids[k], SNAP_MAX_ID_BYTES, "%s", lid->sval);
        }
    }

    const jval *vs = jobj_get(obj, "visible_stacks");
    int tmp_i = 0;
    if (jnum_to_int(vs, &tmp_i)) out->visible_stacks = tmp_i;
    const jval *vf = jobj_get(obj, "vertical_fraction");
    if (vf && vf->type == J_NUM && isfinite(vf->nval)) out->vertical_fraction = vf->nval;
    const jval *gp = jobj_get(obj, "gap_px");
    if (gp && gp->type == J_NUM && isfinite(gp->nval)) out->gap_px = gp->nval;
    const jval *dm = jobj_get(obj, "dwell_ms");
    if (jnum_to_int(dm, &tmp_i)) out->dwell_ms = tmp_i;
    return WADA_OK;
}

static void encode_group_json(strbuf *b, const snap_group *g) {
    sb_puts(b, "{\"version\":");
    sb_printf(b, "%d", SNAP_RECORD_VERSION);
    sb_puts(b, ",\"id\":");
    sb_json_str(b, g->id);
    sb_puts(b, ",\"name\":");
    sb_json_str(b, g->name);
    sb_puts(b, ",\"windows\":[");
    for (int i = 0; i < g->window_count; i++) {
        const snap_group_entry *e = &g->windows[i];
        if (i > 0) sb_putc(b, ',');
        sb_puts(b, "{\"bundle_id\":"); sb_json_str(b, e->bundle_id);
        sb_puts(b, ",\"role\":"); sb_json_str(b, e->role);
        sb_puts(b, ",\"ax_identifier\":"); sb_json_str(b, e->ax_identifier);
        sb_puts(b, ",\"title_hash\":"); sb_json_str(b, e->title_hash);
        sb_printf(b, ",\"norm_frame\":{\"x\":%.6g,\"y\":%.6g,\"w\":%.6g,\"h\":%.6g}",
                  e->norm_frame.x, e->norm_frame.y, e->norm_frame.w, e->norm_frame.h);
        sb_puts(b, ",\"display_descriptor\":"); sb_json_str(b, e->display_descriptor);
        sb_printf(b, ",\"display_id\":%u", e->display_id);
        sb_puts(b, ",\"app_name\":"); sb_json_str(b, e->app_name);
        sb_puts(b, ",\"app_path\":"); sb_json_str(b, e->app_path);
        sb_puts(b, ",\"launch_args\":"); sb_json_str(b, e->launch_args);
        sb_printf(b, ",\"launch_if_missing\":%s}", e->launch_if_missing ? "true" : "false");
    }
    sb_puts(b, "]}");
}

static wada_status decode_group_jval(const jval *obj, snap_group *out,
                                     bool *out_unknown_ver, wada_err *err) {
    if (!obj || obj->type != J_OBJ) {
        return wada_err_set(err, WADA_ERR_INVALID, "group record is not an object");
    }
    const jval *ver = jobj_get(obj, "version");
    int iv = 0;
    if (!jnum_to_int(ver, &iv)) {
        return wada_err_set(err, WADA_ERR_INVALID, "group missing version");
    }
    if (iv > SNAP_RECORD_VERSION) {
        if (out_unknown_ver) *out_unknown_ver = true;
        return wada_err_set(err, WADA_ERR_UNSUPPORTED, "group version %d newer than supported", iv);
    }
    if (iv < 1) {
        return wada_err_set(err, WADA_ERR_INVALID, "group version %d invalid", iv);
    }
    const jval *gid = jobj_get(obj, "id");
    const jval *name = jobj_get(obj, "name");
    const jval *wins = jobj_get(obj, "windows");
    if (!gid || gid->type != J_STR || !gid->sval[0] ||
        !name || name->type != J_STR || !name->sval[0] ||
        !wins || wins->type != J_ARR || wins->count > SNAP_MAX_GROUP_WINDOWS) {
        return wada_err_set(err, WADA_ERR_INVALID, "group fields invalid");
    }

    memset(out, 0, sizeof *out);
    snprintf(out->id, sizeof out->id, "%s", gid->sval);
    snprintf(out->name, sizeof out->name, "%s", name->sval);
    out->window_count = wins->count;
    for (int i = 0; i < wins->count; i++) {
        const jval *wd = wins->items[i];
        if (!wd || wd->type != J_OBJ) {
            return wada_err_set(err, WADA_ERR_INVALID, "group window %d is not an object", i);
        }
        snap_group_entry *e = &out->windows[i];
        e->launch_if_missing = true;
        const jval *f;
        if ((f = jobj_get(wd, "bundle_id")) && f->type == J_STR) snprintf(e->bundle_id, sizeof e->bundle_id, "%s", f->sval);
        if ((f = jobj_get(wd, "role")) && f->type == J_STR) snprintf(e->role, sizeof e->role, "%s", f->sval);
        if ((f = jobj_get(wd, "ax_identifier")) && f->type == J_STR) snprintf(e->ax_identifier, sizeof e->ax_identifier, "%s", f->sval);
        if ((f = jobj_get(wd, "title_hash")) && f->type == J_STR) snprintf(e->title_hash, sizeof e->title_hash, "%s", f->sval);
        if ((f = jobj_get(wd, "display_descriptor")) && f->type == J_STR) snprintf(e->display_descriptor, sizeof e->display_descriptor, "%s", f->sval);
        if ((f = jobj_get(wd, "display_id")) && f->type == J_NUM &&
            isfinite(f->nval) && f->nval >= 0.0 && f->nval <= (double)UINT32_MAX) {
            e->display_id = (uint32_t)f->nval;
        }
        if ((f = jobj_get(wd, "app_name")) && f->type == J_STR) snprintf(e->app_name, sizeof e->app_name, "%s", f->sval);
        if ((f = jobj_get(wd, "app_path")) && f->type == J_STR) snprintf(e->app_path, sizeof e->app_path, "%s", f->sval);
        if ((f = jobj_get(wd, "launch_args")) && f->type == J_STR) snprintf(e->launch_args, sizeof e->launch_args, "%s", f->sval);
        if ((f = jobj_get(wd, "launch_if_missing")) && f->type == J_BOOL) e->launch_if_missing = f->bval;
        const jval *nf = jobj_get(wd, "norm_frame");
        if (nf && nf->type == J_OBJ) {
            if ((f = jobj_get(nf, "x")) && f->type == J_NUM && isfinite(f->nval)) e->norm_frame.x = f->nval;
            if ((f = jobj_get(nf, "y")) && f->type == J_NUM && isfinite(f->nval)) e->norm_frame.y = f->nval;
            if ((f = jobj_get(nf, "w")) && f->type == J_NUM && isfinite(f->nval)) e->norm_frame.w = f->nval;
            if ((f = jobj_get(nf, "h")) && f->type == J_NUM && isfinite(f->nval)) e->norm_frame.h = f->nval;
        }
    }
    return WADA_OK;
}

/* ---- Open / Close ---- */

snap_storage *snap_storage_open(const char *data_dir_override, wada_err *err) {
    char dir[512];
    if (data_dir_override && data_dir_override[0]) {
        snprintf(dir, sizeof dir, "%s", data_dir_override);
    } else if (!snap_storage_resolve_dir(dir, sizeof dir, err)) {
        return NULL;
    }

    if (!ensure_dir_recursive(dir, err)) return NULL;

    wada_instance *lock = wada_instance_acquire(dir, err);
    if (!lock) return NULL;

    const wada_store_ops *ops = wada_store_sqlite();
    if (!wada_ops_ok(&ops->hdr, WADA_STORE_OPS_SIZE, WADA_STORE_ABI)) {
        wada_instance_release(lock);
        wada_err_set(err, WADA_ERR_ABI, "store provider ABI mismatch");
        return NULL;
    }

    char db_path[640];
    snprintf(db_path, sizeof db_path, "%s\\wada.db", dir);

    wada_store *store = NULL;
    if (ops->open(db_path, &store, err) != WADA_OK) {
        wada_instance_release(lock);
        return NULL;
    }

    snap_storage *st = (snap_storage *)calloc(1, sizeof *st);
    if (!st) {
        ops->close(store);
        wada_instance_release(lock);
        wada_err_set(err, WADA_ERR_NOMEM, "snap_storage_open");
        return NULL;
    }
    InitializeCriticalSection(&st->cs);
    snprintf(st->data_dir, sizeof st->data_dir, "%s", dir);
    snprintf(st->db_path, sizeof st->db_path, "%s", db_path);
    st->lock = lock;
    st->ops = ops;
    st->store = store;
    return st;
}

void snap_storage_close(snap_storage *st) {
    if (!st) return;
    EnterCriticalSection(&st->cs);
    if (st->store) {
        st->ops->close(st->store);
        st->store = NULL;
    }
    LeaveCriticalSection(&st->cs);
    DeleteCriticalSection(&st->cs);
    if (st->lock) {
        wada_instance_release(st->lock);
        st->lock = NULL;
    }
    free(st);
}

/* ---- Load Snapshot ---- */

static bool read_setting_str_in_txn(const wada_store_ops *ops, wada_txn *txn,
                                    const char *key, char *out, size_t cap) {
    if (out && cap) out[0] = '\0';
    wada_slice val = {0};
    if (ops->get(txn, slice_from_str(key), &val, NULL) != WADA_OK) return false;
    size_t n = val.n < cap - 1 ? val.n : cap - 1;
    memcpy(out, val.p, n);
    out[n] = '\0';
    return true;
}

static int read_setting_int_in_txn(const wada_store_ops *ops, wada_txn *txn,
                                   const char *key, int fallback) {
    char buf[32];
    if (!read_setting_str_in_txn(ops, txn, key, buf, sizeof buf) || !buf[0]) {
        return fallback;
    }
    return atoi(buf);
}

wada_status snap_storage_load_snapshot(snap_storage *st, snap_storage_snapshot *out, wada_err *err) {
    if (!st || !out) return wada_err_set(err, WADA_ERR_INVALID, "load_snapshot args");

    EnterCriticalSection(&st->cs);
    memset(out, 0, sizeof *out);
    snap_layout_set_init_defaults(&out->layouts);
    snap_tray_config_init_defaults(&out->tray);

    out->schema_version = st->ops->schema_version(st->store);
    const char *bk = st->ops->last_backup(st->store);
    if (bk) snprintf(out->last_backup, sizeof out->last_backup, "%s", bk);

    wada_txn *txn = NULL;
    wada_status result = st->ops->begin(st->store, WADA_STORE_READ, &txn, err);
    if (result != WADA_OK) {
        LeaveCriticalSection(&st->cs);
        return result;
    }

    out->prefs.paused = read_setting_int_in_txn(st->ops, txn, "settings/snap/paused", 0) != 0;
    out->prefs.hotkeys_enabled = read_setting_int_in_txn(st->ops, txn, "settings/snap/hotkeys", 1) != 0;
    out->prefs.onboarded = read_setting_int_in_txn(st->ops, txn, "settings/snap/onboarded", 0) != 0;
    char theme_buf[32] = {0};
    if (read_setting_str_in_txn(st->ops, txn, "settings/snap/theme", theme_buf, sizeof theme_buf)) {
        out->prefs.light_theme = (strcmp(theme_buf, "light") == 0);
    }
    if (!read_setting_str_in_txn(st->ops, txn, "settings/snap/lang", out->prefs.lang, sizeof out->prefs.lang) ||
        !out->prefs.lang[0]) {
        snprintf(out->prefs.lang, sizeof out->prefs.lang, "en");
    }

    bool has_salt = false;
    wada_slice salt_val = {0};
    if (st->ops->get(txn, slice_from_str("snap/local/group-salt"), &salt_val, NULL) == WADA_OK &&
        salt_val.n == 64) {
        memcpy(out->group_salt, salt_val.p, 64);
        out->group_salt[64] = '\0';
        has_salt = true;
    }

    /* 1. Custom layouts */
    wada_iter *it = NULL;
    if (st->ops->list(txn, slice_from_str("snap/layout/"), &it, err) == WADA_OK) {
        wada_slice k = {0}, v = {0};
        while (st->ops->next(it, &k, &v, NULL) == WADA_OK) {
            wada_err rec_err;
            wada_err_clear(&rec_err);
            jval *obj = parse_json_bytes(v.p, v.n, &rec_err);
            bool unknown_ver = false;
            snap_layout lay;
            wada_status dst = decode_layout_jval(obj, true, &lay, &unknown_ver, &rec_err);
            jval_free(obj);
            if (unknown_ver) {
                out->incompatible_version = true;
                snprintf(out->diagnostic, sizeof out->diagnostic, "%s", wada_err_msg(&rec_err));
            } else if (dst == WADA_OK) {
                snap_layout_set_upsert(&out->layouts, &lay, NULL);
            }
        }
        st->ops->iter_close(it);
    }

    /* 2. Tray config */
    wada_slice tray_val = {0};
    if (st->ops->get(txn, slice_from_str("snap/tray/config"), &tray_val, NULL) == WADA_OK) {
        wada_err rec_err;
        wada_err_clear(&rec_err);
        jval *obj = parse_json_bytes(tray_val.p, tray_val.n, &rec_err);
        bool unknown_ver = false;
        snap_tray_config loaded_tray;
        wada_status dst = decode_tray_jval(obj, true, &loaded_tray, &unknown_ver, &rec_err);
        jval_free(obj);
        if (unknown_ver) {
            out->incompatible_version = true;
            snprintf(out->diagnostic, sizeof out->diagnostic, "%s", wada_err_msg(&rec_err));
        } else if (dst == WADA_OK) {
            if (snap_tray_config_validate(&loaded_tray, &out->layouts, NULL) == WADA_OK) {
                out->tray = loaded_tray;
            } else {
                int out_s = 0;
                for (int s = 0; s < loaded_tray.stack_count; s++) {
                    int out_k = 0;
                    for (int k = 0; k < loaded_tray.stacks[s].count; k++) {
                        if (snap_layout_find(&out->layouts, loaded_tray.stacks[s].layout_ids[k]) >= 0) {
                            if (out_k != k) {
                                snprintf(loaded_tray.stacks[s].layout_ids[out_k], SNAP_MAX_ID_BYTES,
                                         "%s", loaded_tray.stacks[s].layout_ids[k]);
                            }
                            out_k++;
                        }
                    }
                    loaded_tray.stacks[s].count = out_k;
                    if (out_k > 0) {
                        if (out_s != s) loaded_tray.stacks[out_s] = loaded_tray.stacks[s];
                        out_s++;
                    }
                }
                loaded_tray.stack_count = out_s;
                if (loaded_tray.stack_count > 0 &&
                    snap_tray_config_validate(&loaded_tray, &out->layouts, NULL) == WADA_OK) {
                    out->tray = loaded_tray;
                }
            }
        }
    }

    /* 3. Window groups */
    wada_iter *git = NULL;
    if (st->ops->list(txn, slice_from_str("snap/group/"), &git, err) == WADA_OK) {
        wada_slice k = {0}, v = {0};
        while (st->ops->next(git, &k, &v, NULL) == WADA_OK) {
            if (out->groups.count >= SNAP_MAX_GROUPS) break;
            wada_err rec_err;
            wada_err_clear(&rec_err);
            jval *obj = parse_json_bytes(v.p, v.n, &rec_err);
            bool unknown_ver = false;
            snap_group *dst_grp = &out->groups.items[out->groups.count];
            wada_status dst = decode_group_jval(obj, dst_grp, &unknown_ver, &rec_err);
            jval_free(obj);
            if (unknown_ver) {
                memset(dst_grp, 0, sizeof *dst_grp);
                out->incompatible_version = true;
                snprintf(out->diagnostic, sizeof out->diagnostic, "%s", wada_err_msg(&rec_err));
            } else if (dst == WADA_OK) {
                out->groups.count++;
            } else {
                memset(dst_grp, 0, sizeof *dst_grp);
            }
        }
        st->ops->iter_close(git);
    }

    st->ops->rollback(txn);

    if (!has_salt) {
        generate_salt_hex(out->group_salt);
        wada_txn *wtxn = NULL;
        wada_status wrc = st->ops->begin(st->store, WADA_STORE_WRITE, &wtxn, err);
        if (wrc != WADA_OK) {
            LeaveCriticalSection(&st->cs);
            return WADA_ERR_IO;
        }
        wrc = st->ops->put(wtxn, slice_from_str("snap/local/group-salt"),
                           slice_from_str(out->group_salt), err);
        if (wrc != WADA_OK) {
            st->ops->rollback(wtxn);
            LeaveCriticalSection(&st->cs);
            return WADA_ERR_IO;
        }
        if (st->ops->commit(wtxn, err) != WADA_OK) {
            LeaveCriticalSection(&st->cs);
            return WADA_ERR_IO;
        }
    }

    if (out->incompatible_version) {
        out->prefs.paused = true;
    }
    LeaveCriticalSection(&st->cs);
    return WADA_OK;
}

/* ---- Mutations ---- */

wada_status snap_storage_save_prefs(snap_storage *st, const snap_prefs *prefs, wada_err *err) {
    if (!st || !prefs) return wada_err_set(err, WADA_ERR_INVALID, "save_prefs args");
    EnterCriticalSection(&st->cs);
    wada_txn *txn = NULL;
    wada_status rc = st->ops->begin(st->store, WADA_STORE_WRITE, &txn, err);
    if (rc == WADA_OK) {
        const char *paused_s = prefs->paused ? "1" : "0";
        const char *hotkeys_s = prefs->hotkeys_enabled ? "1" : "0";
        const char *onboarded_s = prefs->onboarded ? "1" : "0";
        const char *theme_s = prefs->light_theme ? "light" : "dark";
        const char *lang_s = prefs->lang[0] ? prefs->lang : "en";

        rc = st->ops->put(txn, slice_from_str("settings/snap/paused"), slice_from_str(paused_s), err);
        if (rc == WADA_OK) rc = st->ops->put(txn, slice_from_str("settings/snap/hotkeys"), slice_from_str(hotkeys_s), err);
        if (rc == WADA_OK) rc = st->ops->put(txn, slice_from_str("settings/snap/onboarded"), slice_from_str(onboarded_s), err);
        if (rc == WADA_OK) rc = st->ops->put(txn, slice_from_str("settings/snap/theme"), slice_from_str(theme_s), err);
        if (rc == WADA_OK) rc = st->ops->put(txn, slice_from_str("settings/snap/lang"), slice_from_str(lang_s), err);
        if (rc == WADA_OK) rc = st->ops->commit(txn, err);
        else st->ops->rollback(txn);
    }
    LeaveCriticalSection(&st->cs);
    return rc;
}

wada_status snap_storage_save_layout(snap_storage *st, const snap_layout *layout, wada_err *err) {
    return snap_storage_save_layout_and_tray(st, layout, NULL, err);
}

wada_status snap_storage_save_layout_and_tray(snap_storage *st, const snap_layout *layout,
                                              const snap_tray_config *updated_tray, wada_err *err) {
    if (!st || !layout) return wada_err_set(err, WADA_ERR_INVALID, "save_layout args");
    if (layout->builtin) return wada_err_set(err, WADA_ERR_INVALID, "built-in layouts are not persisted");
    wada_status vst = snap_layout_validate(layout, err);
    if (vst != WADA_OK) return vst;

    strbuf lb, tb;
    sb_init(&lb);
    sb_init(&tb);
    encode_layout_json(&lb, layout);
    if (updated_tray) encode_tray_json(&tb, updated_tray);
    if (lb.oom || tb.oom) {
        sb_free(&lb); sb_free(&tb);
        return wada_err_set(err, WADA_ERR_NOMEM, "save_layout json");
    }

    char key[128];
    snprintf(key, sizeof key, "snap/layout/%s", layout->id);

    EnterCriticalSection(&st->cs);
    wada_txn *txn = NULL;
    wada_status rc = st->ops->begin(st->store, WADA_STORE_WRITE, &txn, err);
    if (rc == WADA_OK) {
        wada_slice ls = { (const uint8_t *)lb.data, lb.len };
        rc = st->ops->put(txn, slice_from_str(key), ls, err);
        if (rc == WADA_OK && updated_tray) {
            wada_slice ts = { (const uint8_t *)tb.data, tb.len };
            rc = st->ops->put(txn, slice_from_str("snap/tray/config"), ts, err);
        }
        if (rc == WADA_OK) rc = st->ops->commit(txn, err);
        else st->ops->rollback(txn);
    }
    LeaveCriticalSection(&st->cs);
    sb_free(&lb);
    sb_free(&tb);
    return rc;
}

wada_status snap_storage_delete_layout(snap_storage *st, const char *layout_id,
                                       const snap_tray_config *updated_tray, wada_err *err) {
    if (!st || !layout_id || !layout_id[0]) return wada_err_set(err, WADA_ERR_INVALID, "delete_layout args");
    if (strcmp(layout_id, SNAP_BUILTIN_FILL_ID) == 0 || strcmp(layout_id, SNAP_BUILTIN_SPLIT_ID) == 0) {
        return wada_err_set(err, WADA_ERR_INVALID, "cannot delete built-in layout");
    }

    strbuf tb;
    sb_init(&tb);
    if (updated_tray) {
        encode_tray_json(&tb, updated_tray);
        if (tb.oom) { sb_free(&tb); return wada_err_set(err, WADA_ERR_NOMEM, "delete_layout json"); }
    }
    char key[128];
    snprintf(key, sizeof key, "snap/layout/%s", layout_id);

    EnterCriticalSection(&st->cs);
    wada_txn *txn = NULL;
    wada_status rc = st->ops->begin(st->store, WADA_STORE_WRITE, &txn, err);
    if (rc == WADA_OK) {
        rc = st->ops->del(txn, slice_from_str(key), err);
        if (rc == WADA_OK && updated_tray) {
            wada_slice ts = { (const uint8_t *)tb.data, tb.len };
            rc = st->ops->put(txn, slice_from_str("snap/tray/config"), ts, err);
        }
        if (rc == WADA_OK) rc = st->ops->commit(txn, err);
        else st->ops->rollback(txn);
    }
    LeaveCriticalSection(&st->cs);
    sb_free(&tb);
    return rc;
}

wada_status snap_storage_save_tray(snap_storage *st, const snap_tray_config *tray, wada_err *err) {
    if (!st || !tray) return wada_err_set(err, WADA_ERR_INVALID, "save_tray args");
    strbuf tb;
    sb_init(&tb);
    encode_tray_json(&tb, tray);
    if (tb.oom) { sb_free(&tb); return wada_err_set(err, WADA_ERR_NOMEM, "save_tray json"); }

    EnterCriticalSection(&st->cs);
    wada_txn *txn = NULL;
    wada_status rc = st->ops->begin(st->store, WADA_STORE_WRITE, &txn, err);
    if (rc == WADA_OK) {
        wada_slice ts = { (const uint8_t *)tb.data, tb.len };
        rc = st->ops->put(txn, slice_from_str("snap/tray/config"), ts, err);
        if (rc == WADA_OK) rc = st->ops->commit(txn, err);
        else st->ops->rollback(txn);
    }
    LeaveCriticalSection(&st->cs);
    sb_free(&tb);
    return rc;
}

wada_status snap_storage_save_group(snap_storage *st, const snap_group *group, wada_err *err) {
    if (!st || !group || !group->id[0] || !group->name[0]) {
        return wada_err_set(err, WADA_ERR_INVALID, "save_group args");
    }
    strbuf gb;
    sb_init(&gb);
    encode_group_json(&gb, group);
    if (gb.oom) { sb_free(&gb); return wada_err_set(err, WADA_ERR_NOMEM, "save_group json"); }

    char key[128];
    snprintf(key, sizeof key, "snap/group/%s", group->id);

    EnterCriticalSection(&st->cs);
    wada_txn *txn = NULL;
    wada_status rc = st->ops->begin(st->store, WADA_STORE_WRITE, &txn, err);
    if (rc == WADA_OK) {
        wada_slice gs = { (const uint8_t *)gb.data, gb.len };
        rc = st->ops->put(txn, slice_from_str(key), gs, err);
        if (rc == WADA_OK) rc = st->ops->commit(txn, err);
        else st->ops->rollback(txn);
    }
    LeaveCriticalSection(&st->cs);
    sb_free(&gb);
    return rc;
}

wada_status snap_storage_delete_group(snap_storage *st, const char *group_id, wada_err *err) {
    if (!st || !group_id || !group_id[0]) return wada_err_set(err, WADA_ERR_INVALID, "delete_group args");
    char key[128];
    snprintf(key, sizeof key, "snap/group/%s", group_id);

    EnterCriticalSection(&st->cs);
    wada_txn *txn = NULL;
    wada_status rc = st->ops->begin(st->store, WADA_STORE_WRITE, &txn, err);
    if (rc == WADA_OK) {
        rc = st->ops->del(txn, slice_from_str(key), err);
        if (rc == WADA_OK) rc = st->ops->commit(txn, err);
        else st->ops->rollback(txn);
    }
    LeaveCriticalSection(&st->cs);
    return rc;
}

/* ---- Bounded JSON Config Import / Export ---- */

static wada_status parse_interchange_file(const char *path,
                                          snap_layout_set *out_layouts,
                                          snap_tray_config *out_tray,
                                          int *out_custom_count,
                                          wada_err *err) {
    if (!path || !path[0]) return wada_err_set(err, WADA_ERR_INVALID, "empty path");
    WCHAR wpath[1024] = {0};
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024) <= 0) {
        return wada_err_set(err, WADA_ERR_IO, "invalid config path");
    }
    HANDLE h = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return wada_err_set(err, WADA_ERR_IO, "cannot open config file");
    }
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || (uint64_t)sz.QuadPart > SNAP_CONFIG_MAX_BYTES) {
        CloseHandle(h);
        return wada_err_set(err, WADA_ERR_INVALID, "config file size out of bounds");
    }
    size_t len = (size_t)sz.QuadPart;
    uint8_t *buf = (uint8_t *)malloc(len + 1);
    if (!buf) { CloseHandle(h); return wada_err_set(err, WADA_ERR_NOMEM, "read config"); }
    DWORD read_n = 0;
    BOOL ok = ReadFile(h, buf, (DWORD)len, &read_n, NULL);
    CloseHandle(h);
    if (!ok || read_n != (DWORD)len) {
        free(buf);
        return wada_err_set(err, WADA_ERR_IO, "cannot read config file");
    }
    buf[len] = 0;

    jval *root = parse_json_bytes(buf, len, err);
    free(buf);
    if (!root) return WADA_ERR_INVALID;
    if (root->type != J_OBJ) {
        jval_free(root);
        return wada_err_set(err, WADA_ERR_INVALID, "config root must be a JSON object");
    }

    const jval *fmt = jobj_get(root, "format");
    const jval *ver = jobj_get(root, "version");
    if (!fmt || fmt->type != J_STR || strcmp(fmt->sval, SNAP_CONFIG_FORMAT_ID) != 0) {
        jval_free(root);
        return wada_err_set(err, WADA_ERR_INVALID, "unrecognized config format identifier");
    }
    if (!ver || ver->type != J_NUM || (int)ver->nval != SNAP_CONFIG_FORMAT_VERSION) {
        int iv = (ver && ver->type == J_NUM) ? (int)ver->nval : -1;
        jval_free(root);
        return wada_err_set(err, WADA_ERR_UNSUPPORTED, "unsupported config version %d (expected %d)",
                            iv, SNAP_CONFIG_FORMAT_VERSION);
    }

    const jval *layouts_arr = jobj_get(root, "layouts");
    const jval *tray_obj = jobj_get(root, "tray");
    if (!layouts_arr || layouts_arr->type != J_ARR || !tray_obj || tray_obj->type != J_OBJ) {
        jval_free(root);
        return wada_err_set(err, WADA_ERR_INVALID, "config missing layouts array or tray object");
    }
    if (layouts_arr->count > SNAP_MAX_LAYOUTS - 2) {
        int c = layouts_arr->count;
        jval_free(root);
        return wada_err_set(err, WADA_ERR_INVALID, "too many custom layouts (%d)", c);
    }

    snap_layout_set_init_defaults(out_layouts);
    for (int i = 0; i < layouts_arr->count; i++) {
        snap_layout lay;
        wada_status st = decode_layout_jval(layouts_arr->items[i], false, &lay, NULL, err);
        if (st != WADA_OK) { jval_free(root); return st; }
        if (snap_layout_find(out_layouts, lay.id) >= 0) {
            jval_free(root);
            return wada_err_set(err, WADA_ERR_EXISTS, "duplicate or built-in layout id: %s", lay.id);
        }
        st = snap_layout_set_upsert(out_layouts, &lay, err);
        if (st != WADA_OK) { jval_free(root); return st; }
    }

    wada_status tst = decode_tray_jval(tray_obj, false, out_tray, NULL, err);
    if (tst != WADA_OK) { jval_free(root); return tst; }
    tst = snap_tray_config_validate(out_tray, out_layouts, err);
    if (tst != WADA_OK) { jval_free(root); return tst; }

    if (out_custom_count) *out_custom_count = layouts_arr->count;
    jval_free(root);
    return WADA_OK;
}

wada_status snap_storage_preview_import(const char *path, snap_import_preview *out, wada_err *err) {
    if (!out) return wada_err_set(err, WADA_ERR_INVALID, "preview_import args");
    memset(out, 0, sizeof *out);
    snap_layout_set *layouts = (snap_layout_set *)calloc(1, sizeof *layouts);
    if (!layouts) return wada_err_set(err, WADA_ERR_NOMEM, "preview_import");
    snap_tray_config tray;
    int custom_count = 0;
    wada_status rc = parse_interchange_file(path, layouts, &tray, &custom_count, err);
    free(layouts);
    if (rc != WADA_OK) return rc;
    out->custom_layout_count = custom_count;
    out->stack_count = tray.stack_count;
    snprintf(out->summary, sizeof out->summary, "%d custom layouts, %d tray stacks",
             custom_count, tray.stack_count);
    return WADA_OK;
}

wada_status snap_storage_export_config(snap_storage *st, const char *path, wada_err *err) {
    if (!st || !path || !path[0]) return wada_err_set(err, WADA_ERR_INVALID, "export_config args");
    snap_storage_snapshot *snap = (snap_storage_snapshot *)calloc(1, sizeof *snap);
    if (!snap) return wada_err_set(err, WADA_ERR_NOMEM, "export_config");
    wada_status rc = snap_storage_load_snapshot(st, snap, err);
    if (rc != WADA_OK) { free(snap); return rc; }

    strbuf doc;
    sb_init(&doc);
    sb_puts(&doc, "{\n  \"format\": ");
    sb_json_str(&doc, SNAP_CONFIG_FORMAT_ID);
    sb_printf(&doc, ",\n  \"version\": %d,\n  \"layouts\": [", SNAP_CONFIG_FORMAT_VERSION);
    int emitted = 0;
    for (int i = 0; i < snap->layouts.count; i++) {
        if (!snap->layouts.items[i].builtin) {
            if (emitted++ > 0) sb_putc(&doc, ',');
            sb_puts(&doc, "\n    ");
            encode_layout_json(&doc, &snap->layouts.items[i]);
        }
    }
    sb_puts(&doc, "\n  ],\n  \"tray\": ");
    encode_tray_json(&doc, &snap->tray);
    sb_puts(&doc, "\n}\n");
    free(snap);
    if (doc.oom) { sb_free(&doc); return wada_err_set(err, WADA_ERR_NOMEM, "export json"); }

    WCHAR wpath[1024] = {0};
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024) <= 0) {
        sb_free(&doc);
        return wada_err_set(err, WADA_ERR_IO, "invalid export path");
    }
    WCHAR wtmp[1088] = {0};
    swprintf(wtmp, 1088, L"%ls.tmp.%lu", wpath, (unsigned long)GetCurrentProcessId());
    HANDLE h = CreateFileW(wtmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        sb_free(&doc);
        return wada_err_set(err, WADA_ERR_IO, "cannot create export file");
    }
    DWORD written = 0;
    DWORD expected = (DWORD)doc.len;
    BOOL ok = WriteFile(h, doc.data, expected, &written, NULL);
    if (ok && written == expected) {
        FlushFileBuffers(h);
    }
    CloseHandle(h);
    sb_free(&doc);
    if (!ok || written != expected) {
        DeleteFileW(wtmp);
        return wada_err_set(err, WADA_ERR_IO, "export write failed");
    }
    if (!MoveFileExW(wtmp, wpath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(wtmp);
        return wada_err_set(err, WADA_ERR_IO, "export commit failed");
    }
    return WADA_OK;
}

wada_status snap_storage_import_config(snap_storage *st, const char *path, wada_err *err) {
    if (!st || !path || !path[0]) return wada_err_set(err, WADA_ERR_INVALID, "import_config args");

    snap_layout_set *new_layouts = (snap_layout_set *)calloc(1, sizeof *new_layouts);
    if (!new_layouts) return wada_err_set(err, WADA_ERR_NOMEM, "import_config");
    snap_tray_config new_tray;
    int custom_count = 0;
    wada_status vrc = parse_interchange_file(path, new_layouts, &new_tray, &custom_count, err);
    if (vrc != WADA_OK) { free(new_layouts); return vrc; }

    EnterCriticalSection(&st->cs);
    wada_txn *txn = NULL;
    wada_status rc = st->ops->begin(st->store, WADA_STORE_WRITE, &txn, err);
    if (rc != WADA_OK) {
        LeaveCriticalSection(&st->cs);
        free(new_layouts);
        return rc;
    }

    char old_keys[SNAP_MAX_LAYOUTS][128];
    int old_count = 0;
    wada_iter *it = NULL;
    if (st->ops->list(txn, slice_from_str("snap/layout/"), &it, err) == WADA_OK) {
        wada_slice k = {0}, v = {0};
        while (st->ops->next(it, &k, &v, NULL) == WADA_OK && old_count < SNAP_MAX_LAYOUTS) {
            size_t n = k.n < sizeof(old_keys[0]) - 1 ? k.n : sizeof(old_keys[0]) - 1;
            memcpy(old_keys[old_count], k.p, n);
            old_keys[old_count][n] = '\0';
            old_count++;
        }
        st->ops->iter_close(it);
    }

    for (int i = 0; i < old_count; i++) {
        rc = st->ops->del(txn, slice_from_str(old_keys[i]), err);
        if (rc != WADA_OK) { st->ops->rollback(txn); LeaveCriticalSection(&st->cs); free(new_layouts); return rc; }
    }

    for (int i = 0; i < new_layouts->count; i++) {
        if (new_layouts->items[i].builtin) continue;
        strbuf lb;
        sb_init(&lb);
        encode_layout_json(&lb, &new_layouts->items[i]);
        char key[128];
        snprintf(key, sizeof key, "snap/layout/%s", new_layouts->items[i].id);
        wada_slice ls = { (const uint8_t *)lb.data, lb.len };
        rc = lb.oom ? WADA_ERR_NOMEM : st->ops->put(txn, slice_from_str(key), ls, err);
        sb_free(&lb);
        if (rc != WADA_OK) { st->ops->rollback(txn); LeaveCriticalSection(&st->cs); free(new_layouts); return rc; }
    }

    strbuf tb;
    sb_init(&tb);
    encode_tray_json(&tb, &new_tray);
    wada_slice ts = { (const uint8_t *)tb.data, tb.len };
    rc = tb.oom ? WADA_ERR_NOMEM : st->ops->put(txn, slice_from_str("snap/tray/config"), ts, err);
    sb_free(&tb);
    if (rc != WADA_OK) { st->ops->rollback(txn); LeaveCriticalSection(&st->cs); free(new_layouts); return rc; }

    rc = st->ops->commit(txn, err);
    LeaveCriticalSection(&st->cs);
    free(new_layouts);
    return rc;
}

wada_status snap_storage_doctor_probe(uint32_t *out_schema_version, wada_err *err) {
    const wada_store_ops *ops = wada_store_sqlite();
    if (!wada_ops_ok(&ops->hdr, WADA_STORE_OPS_SIZE, WADA_STORE_ABI)) {
        return wada_err_set(err, WADA_ERR_ABI, "SQLite store ABI mismatch");
    }
    wada_store *tmp = NULL;
    wada_status rc = ops->open(":memory:", &tmp, err);
    if (rc != WADA_OK) return rc;
    if (out_schema_version) *out_schema_version = ops->schema_version(tmp);

    wada_txn *txn = NULL;
    rc = ops->begin(tmp, WADA_STORE_WRITE, &txn, err);
    if (rc == WADA_OK) {
        rc = ops->put(txn, slice_from_str("probe/k"), slice_from_str("ok"), err);
        if (rc == WADA_OK) rc = ops->commit(txn, err);
        else ops->rollback(txn);
    }
    ops->close(tmp);
    return rc;
}
