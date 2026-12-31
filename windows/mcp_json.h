#ifndef PX68K_MCP_JSON_H
#define PX68K_MCP_JSON_H

#include <stddef.h>
#include <stdint.h>

/* Small JSON helpers for the JSON-RPC envelope and the tool arguments.
 *
 * Every lookup below is scoped to the TOP LEVEL of the JSON object it is
 * given: a key nested inside a child object or array is never returned
 * (arcl_common_spec.md 12.1). The MCP server hands each tool handler only
 * the `params.arguments` object, so "top level" there means "an argument".
 * The *_any names are kept for the existing call sites; they no longer look
 * anywhere in the text. They parse JSON strings correctly and do not emit
 * any output themselves. */

/* JSON value kinds, as returned by mcp_json_value_type(). */
enum {
    MCP_JSON_INVALID = 0,
    MCP_JSON_OBJECT,
    MCP_JSON_ARRAY,
    MCP_JSON_STRING,
    MCP_JSON_INTEGER, /* a number with an integral value (5, -3, 5.0, 1e3) */
    MCP_JSON_NUMBER,  /* any other number (5.5) */
    MCP_JSON_BOOL,
    MCP_JSON_NULL
};

/* Returns a pointer just past the JSON value starting at p (leading
 * whitespace allowed), or NULL if it is not valid JSON (RFC 8259 grammar:
 * strings with valid escapes, numbers, literals, nesting up to 64 levels). */
const char *mcp_json_skip_value(const char *p);
/* 1 if `text` is exactly one valid JSON value surrounded by optional
 * whitespace, else 0. */
int mcp_json_validate(const char *text);
/* Kind of the value starting at p (leading whitespace allowed). */
int mcp_json_value_type(const char *p);

/* Pointer to the value of top-level `key` in object `json`, or NULL when
 * the key is absent or `json` is not an object. */
const char *mcp_json_find(const char *json, const char *key);
int mcp_json_has_key(const char *json, const char *key);

int mcp_json_get_string(const char *json, const char *key, char *out, size_t out_size);
int mcp_json_get_string_any(const char *json, const char *key, char *out, size_t out_size);
/* Integral numbers only (5, 5.0, 1e2). Values beyond the range of long are
 * saturated, so a range check in the caller rejects them. Returns 0 when
 * the key is absent or not an integral number. */
int mcp_json_get_long_any(const char *json, const char *key, long *out);
int mcp_json_get_bool_any(const char *json, const char *key, int *out);
int mcp_json_get_id(const char *json, char *out, size_t out_size);
void mcp_json_write_quoted(const char *text, char *out, size_t out_size);
/* Like mcp_json_write_quoted, but allocates (caller frees). NULL on OOM. */
char *mcp_json_quote_alloc(const char *text);

/* arcl_common_spec.md 12.4: an address/register value is a JSON integer, or
 * a hex string with a 0x/0X/$ prefix or an h/H suffix. A string with
 * neither ("1000") is rejected, never read as decimal. Returns 1 on
 * success, 0 when the key is absent, -1 when it is present but not a valid
 * address (wrong type, bare string, negative, above 0xffffffff). */
int mcp_json_get_hex_or_int_any(const char *json, const char *key, uint32_t *out);
/* Same rules, applied to the value that starts at `value`. */
int mcp_json_parse_address_value(const char *value, uint32_t *out);

/* Copies `message` into `out` (truncating to fit), for tool handlers'
 * error_message out-parameter. Shared by every tool module. */
void mcp_json_set_error(char *out, size_t out_size, const char *message);
/* Same, but prefixes a 12.1 error code ("bad_argument", "not_found", ...)
 * as "<code>: <message>"; the MCP server splits it back out. A message
 * without a known code prefix is reported as bad_argument. */
void mcp_json_set_error_code(char *out, size_t out_size, const char *code, const char *message);
/* Splits "<code>: <message>". Writes the code (or `default_code` when the
 * text has no known code prefix) and returns a pointer to the message. */
const char *mcp_json_split_error(const char *text, char *code, size_t code_size, const char *default_code);

/* Appends printf-style output at buf[*used], advancing *used by however
 * many bytes were actually written. If the formatted text wouldn't fit,
 * *used is clamped to buf_size instead of overshooting it. Once *used ==
 * buf_size, further calls are no-ops. */
void mcp_json_appendf(char *buf, size_t buf_size, size_t *used, const char *fmt, ...);

/* Copies the top-level `key`'s value, if it is a JSON object, into `out`
 * (braces included). Returns 0 if the key is missing, its value isn't an
 * object, or it doesn't fit. */
int mcp_json_extract_object(const char *json, const char *key, char *out, size_t out_size);
/* Allocated copy of the top-level `key`'s raw value (any type). NULL when
 * absent or on OOM. */
char *mcp_json_dup_value(const char *json, const char *key);

/* Iterates the elements of the JSON array that starts at *cursor (pass the
 * pointer to '[' the first time). On each call returns 1 and sets *elem /
 * *elem_len to the next element's raw text; returns 0 at the end of the
 * array, -1 on malformed input. */
int mcp_json_array_next(const char **cursor, const char **elem, size_t *elem_len);

#endif /* PX68K_MCP_JSON_H */
