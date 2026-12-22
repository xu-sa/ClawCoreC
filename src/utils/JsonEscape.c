#include <ccoreUtils.h>

unsigned int claw_json_escape_len(const char* src)
{
    if (!src) return 0;
    unsigned int n = 0;
    for (const unsigned char* p = (const unsigned char*)src; *p; p++) {
        unsigned char c = *p;
        if (c == '"' || c == '\\' || c == '\b' || c == '\f' ||
            c == '\n' || c == '\r' || c == '\t') n += 2;
        else if (c < 0x20) n += 6;
        else n += 1;
    }
    return n;
}

/* Escape src into dst as a JSON string value body (without surrounding quotes).
 * dst must have room for claw_json_escape_len(src) + 1 bytes (NUL included);
 * returns dst on success, or NULL when src/dst is NULL or dst_size is too small. */
char* claw_json_escape(const char* src, char* dst, unsigned int dst_size)
{
    static const char hex[] = "0123456789abcdef";
    if (!src || !dst || dst_size == 0) return NULL;
    unsigned int need = claw_json_escape_len(src);
    if (need + 1 > dst_size) return NULL;
    char* w = dst;
    for (const unsigned char* p = (const unsigned char*)src; *p; p++) {
        unsigned char c = *p;
        switch (c) {
        case '"':  *w++ = '\\'; *w++ = '"';  break;
        case '\\': *w++ = '\\'; *w++ = '\\'; break;
        case '\b': *w++ = '\\'; *w++ = 'b';  break;
        case '\f': *w++ = '\\'; *w++ = 'f';  break;
        case '\n': *w++ = '\\'; *w++ = 'n';  break;
        case '\r': *w++ = '\\'; *w++ = 'r';  break;
        case '\t': *w++ = '\\'; *w++ = 't';  break;
        default:
            if (c < 0x20) {
                *w++ = '\\'; *w++ = 'u'; *w++ = '0'; *w++ = '0';
                *w++ = hex[c >> 4]; *w++ = hex[c & 0x0F];
            } else {
                *w++ = (char)c;
            }
            break;
        }
    }
    *w = '\0';
    return dst;
}

static int ClawJsonHexVal(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int ClawJsonHex4(const char* p, unsigned int* out)
{
    unsigned int v = 0;
    for (int i = 0; i < 4; i++) {
        int h = ClawJsonHexVal(p[i]);
        if (h < 0) return 0;
        v = (v << 4) | (unsigned int)h;
    }
    *out = v;
    return 1;
}

static char* ClawJsonUtf8(char* q, unsigned int cp)
{
    if (cp <= 0x7F) {
        *q++ = (char)cp;
    } else if (cp <= 0x7FF) {
        *q++ = (char)(0xC0 | (cp >> 6));
        *q++ = (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0xFFFF) {
        *q++ = (char)(0xE0 | (cp >> 12));
        *q++ = (char)(0x80 | ((cp >> 6) & 0x3F));
        *q++ = (char)(0x80 | (cp & 0x3F));
    } else {
        *q++ = (char)(0xF0 | (cp >> 18));
        *q++ = (char)(0x80 | ((cp >> 12) & 0x3F));
        *q++ = (char)(0x80 | ((cp >> 6) & 0x3F));
        *q++ = (char)(0x80 | (cp & 0x3F));
    }
    return q;
}

/* Decode JSON escape sequences in place:
 *   \"  \\  \/  \b  \f  \n  \r  \t  \uXXXX (including UTF-16 surrogate pairs)
 * The result is never longer than the input, so read/write pointers can share
 * the original buffer. Returns src. */
char* claw_json_unescape(char* src)
{
    if (!src) return NULL;
    char* r = src;
    char* w = src;
    while (*r) {
        if (*r != '\\') {
            *w++ = *r++;
            continue;
        }
        r++; /* skip backslash */
        if (*r == '\0') {
            *w++ = '\\';
            break;
        }
        switch (*r) {
        case '"':  *w++ = '"';  r++; break;
        case '\\': *w++ = '\\'; r++; break;
        case '/':  *w++ = '/';  r++; break;
        case 'b':  *w++ = '\b'; r++; break;
        case 'f':  *w++ = '\f'; r++; break;
        case 'n':  *w++ = '\n'; r++; break;
        case 'r':  *w++ = '\r'; r++; break;
        case 't':  *w++ = '\t'; r++; break;
        case 'u': {
            unsigned int cp = 0;
            if (ClawJsonHex4(r + 1, &cp)) {
                r += 5;
                /* Combine a UTF-16 surrogate pair when present. */
                if (cp >= 0xD800 && cp <= 0xDBFF && r[0] == '\\' && r[1] == 'u') {
                    unsigned int lo = 0;
                    if (ClawJsonHex4(r + 2, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        r += 6;
                    }
                }
                if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD;
                w = ClawJsonUtf8(w, cp);
            } else {
                /* Invalid \u escape: keep the 'u' literally. */
                *w++ = 'u';
                r++;
            }
            break;
        }
        default:
            /* Unknown escape: keep the escaped character literally. */
            *w++ = *r++;
            break;
        }
    }
    *w = '\0';
    return src;
}

/* ------------------------------------------------------------------
 * UTF-8 helpers
 *
 * Tool output is often bounded by a byte budget. If the cut lands inside
 * a multi-byte UTF-8 character, the resulting JSON carries an invalid byte
 * sequence and the API rejects the request. These helpers make such text
 * valid UTF-8 before it is stored in the context pool / returned to callers.
 * ------------------------------------------------------------------ */

/* Byte length of a valid UTF-8 sequence at p, or 0 when invalid. */
static int ClawUtf8SeqLen(const unsigned char* p)
{
    unsigned char c = p[0];
    if (c < 0x80) return 1;
    if (c >= 0xC2 && c <= 0xDF) {
        if ((p[1] & 0xC0) != 0x80) return 0;
        return 2;
    }
    if (c >= 0xE0 && c <= 0xEF) {
        if ((p[1] & 0xC0) != 0x80) return 0;
        if (c == 0xE0 && p[1] < 0xA0) return 0;        /* overlong */
        if (c == 0xED && p[1] >= 0xA0) return 0;       /* surrogate */
        if ((p[2] & 0xC0) != 0x80) return 0;
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4) {
        if ((p[1] & 0xC0) != 0x80) return 0;
        if (c == 0xF0 && p[1] < 0x90) return 0;        /* overlong */
        if (c == 0xF4 && p[1] >= 0x90) return 0;       /* > U+10FFFF */
        if ((p[2] & 0xC0) != 0x80) return 0;
        if ((p[3] & 0xC0) != 0x80) return 0;
        return 4;
    }
    return 0;
}

static int ClawUtf8LeadLen(unsigned char c)
{
    if (c >= 0xC2 && c <= 0xDF) return 2;
    if (c >= 0xE0 && c <= 0xEF) return 3;
    if (c >= 0xF0 && c <= 0xF4) return 4;
    return 0;
}

/* Make s valid UTF-8 in place: drop an incomplete sequence at the end of the
 * string and replace other invalid bytes with '?'. Returns s. */
char* claw_utf8_sanitize(char* s)
{
    if (!s) return NULL;
    unsigned char* r = (unsigned char*)s;
    unsigned char* w = (unsigned char*)s;
    while (*r) {
        if (*r < 0x80) {
            *w++ = *r++;
            continue;
        }
        int len = ClawUtf8SeqLen(r);
        if (len > 0) {
            for (int i = 0; i < len; i++) *w++ = *r++;
            continue;
        }
        int want = ClawUtf8LeadLen(*r);
        if (want > 0) {
            int have = 1;
            while (have < want && r[have] != '\0' && (r[have] & 0xC0) == 0x80) have++;
            if (have < want && r[have] == '\0') {
                /* Incomplete sequence at end of string: drop it. */
                r += have;
                break;
            }
        }
        /* Invalid byte in the middle: replace with '?' and keep going. */
        *w++ = '?';
        r++;
    }
    *w = '\0';
    return s;
}

/* Length of the longest prefix of s (<= max_bytes) that ends on a UTF-8
 * character boundary. Never splits a multi-byte character. */
unsigned int claw_utf8_valid_len(const char* s, unsigned int max_bytes)
{
    if (!s || max_bytes == 0) return 0;
    const unsigned char* p = (const unsigned char*)s;
    unsigned int used = 0;
    while (*p && used < max_bytes) {
        int len = ClawUtf8SeqLen(p);
        if (len <= 0) len = 1;
        if ((unsigned int)len > max_bytes - used) break;
        used += (unsigned int)len;
        p += len;
    }
    return used;
}
