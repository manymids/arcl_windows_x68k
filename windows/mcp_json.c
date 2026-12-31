#include "mcp_json.h"

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MCP_JSON_MAX_DEPTH 64

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
        p++;
    return p;
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* p at '"'. Returns a pointer past the closing quote, or NULL. Checks the
 * escapes (RFC 8259 7) and rejects raw control characters. */
static const char *skip_string(const char *p)
{
    if (*p != '"')
        return NULL;
    p++;
    while (*p)
    {
        unsigned char c = (unsigned char)*p;
        if (c == '"')
            return p + 1;
        if (c < 0x20)
            return NULL;
        if (c == '\\')
        {
            p++;
            switch (*p)
            {
            case '"': case '\\': case '/': case 'b': case 'f': case 'n': case 'r': case 't':
                p++;
                break;
            case 'u':
                if (hex_digit(p[1]) < 0 || hex_digit(p[2]) < 0 || hex_digit(p[3]) < 0 || hex_digit(p[4]) < 0)
                    return NULL;
                p += 5;
                break;
            default:
                return NULL;
            }
            continue;
        }
        p++;
    }
    return NULL;
}

/* p at the first character of a number. Returns past it or NULL; sets
 * *integral to 1 when it has neither a fraction nor an exponent. */
static const char *skip_number(const char *p, int *integral)
{
    int is_int = 1;
    if (*p == '-')
        p++;
    if (*p == '0')
        p++;
    else if (*p >= '1' && *p <= '9')
    {
        while (isdigit((unsigned char)*p))
            p++;
    }
    else
        return NULL;
    if (*p == '.')
    {
        p++;
        if (!isdigit((unsigned char)*p))
            return NULL;
        while (isdigit((unsigned char)*p))
            p++;
        is_int = 0;
    }
    if (*p == 'e' || *p == 'E')
    {
        p++;
        if (*p == '+' || *p == '-')
            p++;
        if (!isdigit((unsigned char)*p))
            return NULL;
        while (isdigit((unsigned char)*p))
            p++;
        is_int = 0;
    }
    if (integral)
        *integral = is_int;
    return p;
}

static const char *skip_value_depth(const char *p, int depth)
{
    p = skip_ws(p);
    if (depth > MCP_JSON_MAX_DEPTH)
        return NULL;
    switch (*p)
    {
    case '"':
        return skip_string(p);
    case '{':
        p = skip_ws(p + 1);
        if (*p == '}')
            return p + 1;
        for (;;)
        {
            p = skip_string(skip_ws(p));
            if (!p)
                return NULL;
            p = skip_ws(p);
            if (*p++ != ':')
                return NULL;
            p = skip_value_depth(p, depth + 1);
            if (!p)
                return NULL;
            p = skip_ws(p);
            if (*p == ',')
            {
                p++;
                continue;
            }
            if (*p == '}')
                return p + 1;
            return NULL;
        }
    case '[':
        p = skip_ws(p + 1);
        if (*p == ']')
            return p + 1;
        for (;;)
        {
            p = skip_value_depth(p, depth + 1);
            if (!p)
                return NULL;
            p = skip_ws(p);
            if (*p == ',')
            {
                p++;
                continue;
            }
            if (*p == ']')
                return p + 1;
            return NULL;
        }
    case 't':
        return strncmp(p, "true", 4) == 0 ? p + 4 : NULL;
    case 'f':
        return strncmp(p, "false", 5) == 0 ? p + 5 : NULL;
    case 'n':
        return strncmp(p, "null", 4) == 0 ? p + 4 : NULL;
    default:
        if (*p == '-' || isdigit((unsigned char)*p))
            return skip_number(p, NULL);
        return NULL;
    }
}

const char *mcp_json_skip_value(const char *p)
{
    if (!p)
        return NULL;
    return skip_value_depth(p, 0);
}

int mcp_json_validate(const char *text)
{
    const char *end = mcp_json_skip_value(text);
    return end && *skip_ws(end) == '\0';
}

int mcp_json_value_type(const char *p)
{
    int integral = 0;
    const char *end;
    if (!p)
        return MCP_JSON_INVALID;
    p = skip_ws(p);
    switch (*p)
    {
    case '{': return MCP_JSON_OBJECT;
    case '[': return MCP_JSON_ARRAY;
    case '"': return MCP_JSON_STRING;
    case 't': case 'f': return MCP_JSON_BOOL;
    case 'n': return MCP_JSON_NULL;
    default: break;
    }
    end = skip_number(p, &integral);
    if (!end)
        return MCP_JSON_INVALID;
    if (integral)
        return MCP_JSON_INTEGER;
    {
        /* 5.0 and 1e3 are integers too (JSON Schema "integer"). */
        double d = strtod(p, NULL);
        if (isfinite(d) && floor(d) == d)
            return MCP_JSON_INTEGER;
    }
    return MCP_JSON_NUMBER;
}

const char *mcp_json_find(const char *json, const char *key)
{
    const char *p;
    size_t key_len;

    if (!json || !key)
        return NULL;
    key_len = strlen(key);
    p = skip_ws(json);
    if (*p != '{')
        return NULL;
    p = skip_ws(p + 1);
    if (*p == '}')
        return NULL;
    for (;;)
    {
        const char *key_start = skip_ws(p);
        const char *key_end = skip_string(key_start);
        const char *value;
        if (!key_end)
            return NULL;
        p = skip_ws(key_end);
        if (*p++ != ':')
            return NULL;
        value = skip_ws(p);
        /* Keys are compared byte for byte; an escaped key ("\u0061") is not
         * unescaped, which no ARCL argument name needs. */
        if ((size_t)(key_end - key_start) == key_len + 2 &&
            memcmp(key_start + 1, key, key_len) == 0)
            return value;
        p = mcp_json_skip_value(value);
        if (!p)
            return NULL;
        p = skip_ws(p);
        if (*p == ',')
        {
            p++;
            continue;
        }
        return NULL;
    }
}

int mcp_json_has_key(const char *json, const char *key)
{
    return mcp_json_find(json, key) != NULL;
}

static int parse_hex4(const char *p, unsigned *out_value)
{
    unsigned v = 0;
    int i;
    for (i = 0; i < 4; i++)
    {
        int d = hex_digit(p[i]);
        if (d < 0)
            return 0;
        v = (v << 4) | (unsigned)d;
    }
    *out_value = v;
    return 1;
}

static int append_utf8(char *out, size_t *used, size_t out_size, unsigned cp)
{
    unsigned char bytes[4];
    size_t n;

    if (cp <= 0x7F)
    {
        bytes[0] = (unsigned char)cp;
        n = 1;
    }
    else if (cp <= 0x7FF)
    {
        bytes[0] = (unsigned char)(0xC0 | (cp >> 6));
        bytes[1] = (unsigned char)(0x80 | (cp & 0x3F));
        n = 2;
    }
    else if (cp <= 0xFFFF)
    {
        bytes[0] = (unsigned char)(0xE0 | (cp >> 12));
        bytes[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        bytes[2] = (unsigned char)(0x80 | (cp & 0x3F));
        n = 3;
    }
    else
    {
        bytes[0] = (unsigned char)(0xF0 | (cp >> 18));
        bytes[1] = (unsigned char)(0x80 | ((cp >> 12) & 0x3F));
        bytes[2] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        bytes[3] = (unsigned char)(0x80 | (cp & 0x3F));
        n = 4;
    }
    if (*used + n >= out_size) /* leave room for the caller's trailing NUL */
        return 0;
    memcpy(out + *used, bytes, n);
    *used += n;
    return 1;
}

static int read_json_string(const char *p, char *out, size_t out_size)
{
    size_t used = 0;

    if (!p || *p++ != '"' || out_size == 0)
        return 0;
    while (*p && *p != '"')
    {
        char ch;
        if (*p == '\\')
        {
            p++;
            if (!*p)
                return 0;
            switch (*p)
            {
            case '"': case '\\': case '/': ch = *p; p++; break;
            case 'b': ch = '\b'; p++; break;
            case 'f': ch = '\f'; p++; break;
            case 'n': ch = '\n'; p++; break;
            case 'r': ch = '\r'; p++; break;
            case 't': ch = '\t'; p++; break;
            case 'u':
            {
                unsigned cp, lo;
                p++;
                if (!parse_hex4(p, &cp))
                    return 0;
                p += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF)
                {
                    if (p[0] != '\\' || p[1] != 'u' || !parse_hex4(p + 2, &lo))
                        return 0;
                    if (lo < 0xDC00 || lo > 0xDFFF)
                        return 0;
                    cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                    p += 6;
                }
                else if (cp >= 0xDC00 && cp <= 0xDFFF)
                    return 0;
                if (!append_utf8(out, &used, out_size, cp))
                    return 0;
                continue;
            }
            default: return 0;
            }
        }
        else
            ch = *p++;
        if (used + 1 >= out_size)
            return 0;
        out[used++] = ch;
    }
    if (*p != '"')
        return 0;
    out[used] = '\0';
    return 1;
}

int mcp_json_get_string(const char *json, const char *key, char *out, size_t out_size)
{
    return read_json_string(mcp_json_find(json, key), out, out_size);
}

int mcp_json_get_string_any(const char *json, const char *key, char *out, size_t out_size)
{
    return mcp_json_get_string(json, key, out, out_size);
}

int mcp_json_get_long_any(const char *json, const char *key, long *out)
{
    const char *value = mcp_json_find(json, key);
    double d;

    if (!value || !out || mcp_json_value_type(value) != MCP_JSON_INTEGER)
        return 0;
    d = strtod(value, NULL);
    if (d >= (double)LONG_MAX)
        *out = LONG_MAX;
    else if (d <= (double)LONG_MIN)
        *out = LONG_MIN;
    else
        *out = (long)d;
    return 1;
}

int mcp_json_get_bool_any(const char *json, const char *key, int *out)
{
    const char *value = mcp_json_find(json, key);
    if (!value || !out)
        return 0;
    if (strncmp(value, "true", 4) == 0) { *out = 1; return 1; }
    if (strncmp(value, "false", 5) == 0) { *out = 0; return 1; }
    return 0;
}

int mcp_json_get_id(const char *json, char *out, size_t out_size)
{
    const char *start = mcp_json_find(json, "id");
    const char *end;
    size_t len;
    int type;

    if (!start || out_size == 0)
        return 0;
    type = mcp_json_value_type(start);
    if (type != MCP_JSON_STRING && type != MCP_JSON_INTEGER && type != MCP_JSON_NUMBER && type != MCP_JSON_NULL)
        return 0;
    end = mcp_json_skip_value(start);
    if (!end || end == start)
        return 0;
    len = (size_t)(end - start);
    if (len >= out_size)
        return 0;
    memcpy(out, start, len);
    out[len] = '\0';
    return 1;
}

static size_t quoted_len(const unsigned char *p)
{
    size_t n = 2;
    for (; *p; p++)
    {
        if (*p == '"' || *p == '\\' || *p == '\b' || *p == '\f' || *p == '\n' || *p == '\r' || *p == '\t')
            n += 2;
        else if (*p < 0x20)
            n += 6;
        else
            n++;
    }
    return n;
}

void mcp_json_write_quoted(const char *text, char *out, size_t out_size)
{
    size_t used = 0;
    const unsigned char *p = (const unsigned char *)text;

    if (out_size == 0)
        return;
    out[used++] = '"';
    while (*p && used + 7 < out_size)
    {
        const char *escape = NULL;
        switch (*p)
        {
        case '"': escape = "\\\""; break;
        case '\\': escape = "\\\\"; break;
        case '\b': escape = "\\b"; break;
        case '\f': escape = "\\f"; break;
        case '\n': escape = "\\n"; break;
        case '\r': escape = "\\r"; break;
        case '\t': escape = "\\t"; break;
        default: break;
        }
        if (escape)
        {
            size_t len = strlen(escape);
            memcpy(out + used, escape, len);
            used += len;
        }
        else if (*p < 0x20)
            used += (size_t)snprintf(out + used, out_size - used, "\\u%04x", *p);
        else
            out[used++] = (char)*p;
        p++;
    }
    if (used + 2 <= out_size)
        out[used++] = '"';
    out[used < out_size ? used : out_size - 1] = '\0';
}

char *mcp_json_quote_alloc(const char *text)
{
    size_t cap = quoted_len((const unsigned char *)text) + 8;
    char *out = (char *)malloc(cap);
    if (out)
        mcp_json_write_quoted(text, out, cap);
    return out;
}

int mcp_json_parse_address_value(const char *value, uint32_t *out)
{
    int type;
    if (!value)
        return 0;
    type = mcp_json_value_type(value);
    if (type == MCP_JSON_INTEGER)
    {
        double d = strtod(value, NULL);
        if (d < 0.0 || d > 4294967295.0)
            return -1;
        *out = (uint32_t)d;
        return 1;
    }
    if (type == MCP_JSON_STRING)
    {
        char buf[40];
        const char *digits;
        size_t len;
        unsigned long long v = 0;
        size_t i;
        if (!read_json_string(value, buf, sizeof(buf)))
            return -1;
        len = strlen(buf);
        if (len > 2 && buf[0] == '0' && (buf[1] == 'x' || buf[1] == 'X'))
        {
            digits = buf + 2;
            len -= 2;
        }
        else if (len > 1 && buf[0] == '$')
        {
            digits = buf + 1;
            len -= 1;
        }
        else if (len > 1 && (buf[len - 1] == 'h' || buf[len - 1] == 'H'))
        {
            digits = buf;
            len -= 1;
        }
        else
            return -1; /* 12.4: a bare string is neither decimal nor hex */
        if (len == 0 || len > 8)
            return -1;
        for (i = 0; i < len; i++)
        {
            int d = hex_digit(digits[i]);
            if (d < 0)
                return -1;
            v = (v << 4) | (unsigned)d;
        }
        *out = (uint32_t)v;
        return 1;
    }
    return -1;
}

int mcp_json_get_hex_or_int_any(const char *json, const char *key, uint32_t *out)
{
    const char *value = mcp_json_find(json, key);
    if (!value)
        return 0;
    return mcp_json_parse_address_value(value, out);
}

void mcp_json_set_error(char *out, size_t out_size, const char *message)
{
    if (out_size)
    {
        strncpy(out, message, out_size - 1);
        out[out_size - 1] = '\0';
    }
}

static const char *const KNOWN_ERROR_CODES[] = {
    "bad_argument", "unknown_key", "layer_disabled", "limit_exceeded", "unsupported",
    "not_found", "path_denied", "busy", "internal"
};

void mcp_json_set_error_code(char *out, size_t out_size, const char *code, const char *message)
{
    if (out_size)
        snprintf(out, out_size, "%s: %s", code, message);
}

const char *mcp_json_split_error(const char *text, char *code, size_t code_size, const char *default_code)
{
    size_t i;
    if (!text)
        text = "";
    for (i = 0; i < sizeof(KNOWN_ERROR_CODES) / sizeof(KNOWN_ERROR_CODES[0]); i++)
    {
        size_t n = strlen(KNOWN_ERROR_CODES[i]);
        if (strncmp(text, KNOWN_ERROR_CODES[i], n) == 0 && text[n] == ':' && text[n + 1] == ' ')
        {
            if (code_size)
                snprintf(code, code_size, "%s", KNOWN_ERROR_CODES[i]);
            return text + n + 2;
        }
    }
    if (code_size)
        snprintf(code, code_size, "%s", default_code);
    return text;
}

void mcp_json_appendf(char *buf, size_t buf_size, size_t *used, const char *fmt, ...)
{
    va_list ap;
    int n;

    if (!buf || !used || *used >= buf_size)
        return;
    va_start(ap, fmt);
    n = vsnprintf(buf + *used, buf_size - *used, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if ((size_t)n >= buf_size - *used)
        *used = buf_size;
    else
        *used += (size_t)n;
}

int mcp_json_extract_object(const char *json, const char *key, char *out, size_t out_size)
{
    const char *start = mcp_json_find(json, key);
    const char *end;
    size_t len;

    if (!start || *start != '{' || out_size == 0)
        return 0;
    end = mcp_json_skip_value(start);
    if (!end)
        return 0;
    len = (size_t)(end - start);
    if (len >= out_size)
        return 0;
    memcpy(out, start, len);
    out[len] = '\0';
    return 1;
}

char *mcp_json_dup_value(const char *json, const char *key)
{
    const char *start = mcp_json_find(json, key);
    const char *end;
    char *out;
    size_t len;

    if (!start)
        return NULL;
    end = mcp_json_skip_value(start);
    if (!end)
        return NULL;
    len = (size_t)(end - start);
    out = (char *)malloc(len + 1);
    if (!out)
        return NULL;
    memcpy(out, start, len);
    out[len] = '\0';
    return out;
}

int mcp_json_array_next(const char **cursor, const char **elem, size_t *elem_len)
{
    const char *p = skip_ws(*cursor);
    const char *end;

    if (*p == '[')
    {
        p = skip_ws(p + 1);
        if (*p == ']')
        {
            *cursor = p + 1;
            return 0;
        }
    }
    else if (*p == ',')
        p = skip_ws(p + 1);
    else if (*p == ']')
    {
        *cursor = p + 1;
        return 0;
    }
    else
        return -1;
    end = mcp_json_skip_value(p);
    if (!end)
        return -1;
    *elem = p;
    *elem_len = (size_t)(end - p);
    *cursor = end;
    return 1;
}
