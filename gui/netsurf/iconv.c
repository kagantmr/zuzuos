/**
 * @file
 * @brief A small iconv for NetSurf: UTF-8, US-ASCII, ISO-8859-1, Windows-1252 and UTF-16.
 */

#include <errno.h>
#include <iconv.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef enum {
    ENC_UTF8,
    ENC_ASCII,
    ENC_LATIN1,
    ENC_CP1252,
    ENC_UTF16BE,
    ENC_UTF16LE,
} Enc;

typedef struct {
    Enc from;
    Enc to;
    int translit;
    int ignore;
} Conv;

static const uint16_t k_cp1252_hi[32] = {
    0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD, 0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
    0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178,
};

static int Lookup(const char *name, Enc *enc, int *translit, int *ignore)
{
    char base[32];
    size_t n = strcspn(name, "/");
    if (n >= sizeof(base))
        return -1;
    memcpy(base, name, n);
    base[n] = '\0';
    if (translit && strstr(name, "//TRANSLIT"))
        *translit = 1;
    if (ignore && strstr(name, "//IGNORE"))
        *ignore = 1;

    static const struct {
        const char *name;
        Enc enc;
    } k_names[] = {
        {"UTF-8", ENC_UTF8},          {"UTF8", ENC_UTF8},
        {"US-ASCII", ENC_ASCII},      {"ASCII", ENC_ASCII},
        {"ANSI_X3.4-1968", ENC_ASCII}, {"ISO-8859-1", ENC_LATIN1},
        {"ISO8859-1", ENC_LATIN1},    {"LATIN1", ENC_LATIN1},
        {"WINDOWS-1252", ENC_CP1252}, {"CP1252", ENC_CP1252},
        {"UTF-16", ENC_UTF16BE},      {"UTF-16BE", ENC_UTF16BE},
        {"UTF-16LE", ENC_UTF16LE},
    };
    for (size_t i = 0; i < sizeof(k_names) / sizeof(k_names[0]); i++) {
        if (strcasecmp(base, k_names[i].name) == 0) {
            *enc = k_names[i].enc;
            return 0;
        }
    }
    return -1;
}

iconv_t iconv_open(const char *tocode, const char *fromcode)
{
    Conv c = {0};
    if (Lookup(tocode, &c.to, &c.translit, &c.ignore) != 0 ||
        Lookup(fromcode, &c.from, NULL, NULL) != 0) {
        errno = EINVAL;
        return (iconv_t)-1;
    }
    Conv *p = malloc(sizeof(*p));
    if (!p) {
        errno = ENOMEM;
        return (iconv_t)-1;
    }
    *p = c;
    return (iconv_t)p;
}

int iconv_close(iconv_t cd)
{
    free(cd);
    return 0;
}

/* Returns bytes consumed, 0 for an incomplete sequence, -1 for an invalid one. */
static int Decode(Enc enc, const unsigned char *s, size_t len, uint32_t *cp)
{
    switch (enc) {
    case ENC_ASCII:
        if (s[0] >= 0x80)
            return -1;
        *cp = s[0];
        return 1;
    case ENC_LATIN1:
        *cp = s[0];
        return 1;
    case ENC_CP1252:
        *cp = (s[0] >= 0x80 && s[0] < 0xA0) ? k_cp1252_hi[s[0] - 0x80] : s[0];
        return 1;
    case ENC_UTF16BE:
    case ENC_UTF16LE: {
        if (len < 2)
            return 0;
        uint32_t u = enc == ENC_UTF16BE ? (uint32_t)((s[0] << 8) | s[1])
                                        : (uint32_t)((s[1] << 8) | s[0]);
        if (u < 0xD800 || u > 0xDFFF) {
            *cp = u;
            return 2;
        }
        if (u > 0xDBFF)
            return -1;
        if (len < 4)
            return 0;
        uint32_t l = enc == ENC_UTF16BE ? (uint32_t)((s[2] << 8) | s[3])
                                        : (uint32_t)((s[3] << 8) | s[2]);
        if (l < 0xDC00 || l > 0xDFFF)
            return -1;
        *cp = 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00);
        return 4;
    }
    case ENC_UTF8:
    default: {
        unsigned char c = s[0];
        int n;
        uint32_t v;
        if (c < 0x80) {
            *cp = c;
            return 1;
        } else if ((c & 0xE0) == 0xC0) {
            n = 2;
            v = c & 0x1F;
        } else if ((c & 0xF0) == 0xE0) {
            n = 3;
            v = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            n = 4;
            v = c & 0x07;
        } else {
            return -1;
        }
        if (len < (size_t)n)
            return 0;
        for (int i = 1; i < n; i++) {
            if ((s[i] & 0xC0) != 0x80)
                return -1;
            v = (v << 6) | (s[i] & 0x3F);
        }
        *cp = v;
        return n;
    }
    }
}

/* Returns bytes written, 0 if out of room, -1 if the target cannot hold the code point. */
static int Encode(Enc enc, uint32_t cp, unsigned char *d, size_t room)
{
    switch (enc) {
    case ENC_ASCII:
        if (cp >= 0x80)
            return -1;
        if (room < 1)
            return 0;
        d[0] = (unsigned char)cp;
        return 1;
    case ENC_LATIN1:
        if (cp >= 0x100)
            return -1;
        if (room < 1)
            return 0;
        d[0] = (unsigned char)cp;
        return 1;
    case ENC_CP1252:
        if (cp >= 0x80 && cp < 0xA0)
            return -1;
        if (cp >= 0x100) {
            int i;
            for (i = 0; i < 32 && k_cp1252_hi[i] != cp; i++)
                ;
            if (i == 32 || cp == 0xFFFD)
                return -1;
            cp = 0x80 + (uint32_t)i;
        }
        if (room < 1)
            return 0;
        d[0] = (unsigned char)cp;
        return 1;
    case ENC_UTF16BE:
    case ENC_UTF16LE: {
        uint16_t u[2];
        int n = 1;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            u[0] = (uint16_t)(0xD800 + (cp >> 10));
            u[1] = (uint16_t)(0xDC00 + (cp & 0x3FF));
            n = 2;
        } else {
            u[0] = (uint16_t)cp;
        }
        if (room < (size_t)(2 * n))
            return 0;
        for (int i = 0; i < n; i++) {
            d[2 * i] = (unsigned char)(enc == ENC_UTF16BE ? u[i] >> 8 : u[i]);
            d[(2 * i) + 1] = (unsigned char)(enc == ENC_UTF16BE ? u[i] : u[i] >> 8);
        }
        return 2 * n;
    }
    case ENC_UTF8:
    default:
        if (cp < 0x80) {
            if (room < 1)
                return 0;
            d[0] = (unsigned char)cp;
            return 1;
        } else if (cp < 0x800) {
            if (room < 2)
                return 0;
            d[0] = (unsigned char)(0xC0 | (cp >> 6));
            d[1] = (unsigned char)(0x80 | (cp & 0x3F));
            return 2;
        } else if (cp < 0x10000) {
            if (room < 3)
                return 0;
            d[0] = (unsigned char)(0xE0 | (cp >> 12));
            d[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
            d[2] = (unsigned char)(0x80 | (cp & 0x3F));
            return 3;
        }
        if (room < 4)
            return 0;
        d[0] = (unsigned char)(0xF0 | (cp >> 18));
        d[1] = (unsigned char)(0x80 | ((cp >> 12) & 0x3F));
        d[2] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        d[3] = (unsigned char)(0x80 | (cp & 0x3F));
        return 4;
    }
}

size_t iconv(iconv_t cd, char **__restrict inbuf, size_t *__restrict inleft,
             char **__restrict outbuf, size_t *__restrict outleft)
{
    Conv *c = (Conv *)cd;
    if (!inbuf || !*inbuf)
        return 0;
    size_t lossy = 0;
    while (*inleft > 0) {
        uint32_t cp;
        int used = Decode(c->from, (const unsigned char *)*inbuf, *inleft, &cp);
        if (used == 0) {
            errno = EINVAL;
            return (size_t)-1;
        }
        if (used < 0) {
            if (!c->ignore) {
                errno = EILSEQ;
                return (size_t)-1;
            }
            *inbuf += 1;
            *inleft -= 1;
            continue;
        }
        int put = Encode(c->to, cp, (unsigned char *)*outbuf, *outleft);
        int dropped = 0;
        if (put < 0) {
            if (c->translit) {
                put = Encode(c->to, '?', (unsigned char *)*outbuf, *outleft);
            } else if (c->ignore) {
                put = 0;
                dropped = 1;
            } else {
                errno = EILSEQ;
                return (size_t)-1;
            }
            lossy++;
        }
        if (put == 0 && !dropped) {
            errno = E2BIG;
            return (size_t)-1;
        }
        *inbuf += used;
        *inleft -= (size_t)used;
        *outbuf += put;
        *outleft -= (size_t)put;
    }
    return lossy;
}
