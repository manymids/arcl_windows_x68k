#include "mcp_server.h"

#include "mcp_json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* One request per line (newline-delimited JSON-RPC). Lines are read into a
 * growing buffer, so a long request is never split; anything above this
 * cap is answered with -32700 and skipped. */
#define MCP_LINE_CAP (64u * 1024u * 1024u)

/* Generously sized for arcl_screenshot's PNG (worst case is the
 * 480,000-pixel cap in arcl_l0.c) and arcl_input_macro's collected step
 * replies. Heap-allocated per call. */
#define MCP_RESULT_MAX (3 * 1024 * 1024)

#define MCP_MAX_EXTRA_CONTENT 32

static const char *const SUPPORTED_PROTOCOLS[] = { "2025-06-18", "2025-03-26", "2024-11-05" };

typedef struct {
    char type[16];
    char mime[32];
    char *data;
} extra_content_t;

static extra_content_t g_extra[MCP_MAX_EXTRA_CONTENT];
static size_t g_extra_count;

static void clear_extra_content(void)
{
    size_t i;
    for (i = 0; i < g_extra_count; i++)
        free(g_extra[i].data);
    g_extra_count = 0;
}

int mcp_server_attach_content(const char *type, const char *mime_type, const char *base64_data)
{
    extra_content_t *c;
    size_t n;
    if (!type || !mime_type || !base64_data || g_extra_count >= MCP_MAX_EXTRA_CONTENT)
        return 0;
    c = &g_extra[g_extra_count];
    n = strlen(base64_data);
    c->data = (char *)malloc(n + 1);
    if (!c->data)
        return 0;
    memcpy(c->data, base64_data, n + 1);
    snprintf(c->type, sizeof(c->type), "%s", type);
    snprintf(c->mime, sizeof(c->mime), "%s", mime_type);
    g_extra_count++;
    return 1;
}

static void send_result(FILE *output, const char *id, const char *result)
{
    fprintf(output, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":%s}\n", id, result);
    fflush(output);
}

static void send_error(FILE *output, const char *id, int code, const char *message)
{
    char quoted[1024];
    mcp_json_write_quoted(message, quoted, sizeof(quoted));
    fprintf(output, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":%d,\"message\":%s}}\n",
            id ? id : "null", code, quoted);
    fflush(output);
}

static int layers_from_name(const char *name, unsigned *layer)
{
    if (strcmp(name, "l0") == 0) *layer = MCP_LAYER_L0;
    else if (strcmp(name, "l1") == 0) *layer = MCP_LAYER_L1;
    else if (strcmp(name, "l2") == 0) *layer = MCP_LAYER_L2;
    else if (strcmp(name, "l3") == 0) *layer = MCP_LAYER_L3;
    else if (strcmp(name, "l4") == 0) *layer = MCP_LAYER_L4;
    else if (strcmp(name, "control") == 0) *layer = 0; /* 12.13: always on */
    else return 0;
    return 1;
}

int mcp_server_parse_layers(const char *text, unsigned *out_layers)
{
    char copy[64];
    char *token;
    char *comma;
    unsigned layers = 0;
    int any = 0;

    if (!out_layers)
        return 0;
    if (!text || !*text)
    {
        *out_layers = MCP_LAYER_L0 | MCP_LAYER_L1;
        return 1;
    }
    if (strcmp(text, "all") == 0)
    {
        *out_layers = MCP_LAYER_L0 | MCP_LAYER_L1 | MCP_LAYER_L2 | MCP_LAYER_L3 | MCP_LAYER_L4;
        return 1;
    }
    if (strlen(text) >= sizeof(copy))
        return 0;
    strcpy(copy, text);
    token = copy;
    for (;;)
    {
        unsigned layer;
        comma = strchr(token, ',');
        if (comma)
            *comma = '\0';
        if (!*token || !layers_from_name(token, &layer) || (layers & layer))
            return 0;
        layers |= layer;
        any = 1;
        if (!comma)
            break;
        token = comma + 1;
    }
    if (!any)
        return 0;
    *out_layers = layers;
    return 1;
}

const mcp_tool_definition_t *mcp_server_find_tool(const mcp_server_config_t *config, const char *name)
{
    size_t i;
    if (!config || !name)
        return NULL;
    for (i = 0; i < config->tool_count; i++)
    {
        const mcp_tool_definition_t *tool = &config->tools[i];
        if (strcmp(tool->name, name) != 0)
            continue;
        if (tool->layer_mask && !(tool->layer_mask & config->enabled_layers))
            return NULL;
        return tool;
    }
    return NULL;
}

/* ---- inputSchema type check ------------------------------------------ */

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
        p++;
    return p;
}

static int type_name_matches(const char *type_name, int value_type)
{
    if (strcmp(type_name, "integer") == 0) return value_type == MCP_JSON_INTEGER;
    if (strcmp(type_name, "number") == 0) return value_type == MCP_JSON_INTEGER || value_type == MCP_JSON_NUMBER;
    if (strcmp(type_name, "string") == 0) return value_type == MCP_JSON_STRING;
    if (strcmp(type_name, "boolean") == 0) return value_type == MCP_JSON_BOOL;
    if (strcmp(type_name, "object") == 0) return value_type == MCP_JSON_OBJECT;
    if (strcmp(type_name, "array") == 0) return value_type == MCP_JSON_ARRAY;
    if (strcmp(type_name, "null") == 0) return value_type == MCP_JSON_NULL;
    return 1; /* unknown type keyword: do not reject */
}

/* `property_schema` is one entry of "properties". 1 when value matches its
 * "type" (a string or an array of strings), or when it has no "type". */
static int value_matches_schema(const char *property_schema, const char *value)
{
    const char *type = mcp_json_find(property_schema, "type");
    int vt = mcp_json_value_type(value);
    char name[32];

    if (!type)
        return 1;
    if (*type == '"')
    {
        if (!mcp_json_get_string(property_schema, "type", name, sizeof(name)))
            return 1;
        return type_name_matches(name, vt);
    }
    if (*type == '[')
    {
        const char *cursor = type;
        const char *elem;
        size_t len;
        int r;
        while ((r = mcp_json_array_next(&cursor, &elem, &len)) == 1)
        {
            if (len >= 2 && len - 2 < sizeof(name) && *elem == '"')
            {
                memcpy(name, elem + 1, len - 2);
                name[len - 2] = '\0';
                if (type_name_matches(name, vt))
                    return 1;
            }
        }
        return 0;
    }
    return 1;
}

static const char *json_type_label(int t)
{
    switch (t)
    {
    case MCP_JSON_OBJECT: return "an object";
    case MCP_JSON_ARRAY: return "an array";
    case MCP_JSON_STRING: return "a string";
    case MCP_JSON_INTEGER: return "an integer";
    case MCP_JSON_NUMBER: return "a non-integer number";
    case MCP_JSON_BOOL: return "a boolean";
    case MCP_JSON_NULL: return "null";
    default: return "invalid";
    }
}

int mcp_server_validate_arguments(const mcp_tool_definition_t *tool, const char *arguments_json,
                                  char *error_message, size_t error_size)
{
    const char *schema = tool ? tool->input_schema_json : NULL;
    const char *props;
    const char *p;
    int closed = 0;

    if (!arguments_json || mcp_json_value_type(arguments_json) != MCP_JSON_OBJECT)
    {
        snprintf(error_message, error_size, "Invalid params: arguments must be an object");
        return 0;
    }
    if (!schema)
        return 1;
    props = mcp_json_find(schema, "properties");
    {
        const char *ap = mcp_json_find(schema, "additionalProperties");
        closed = ap && strncmp(ap, "false", 5) == 0;
    }

    p = skip_ws(skip_ws(arguments_json) + 1);
    if (*p == '}')
        return 1;
    for (;;)
    {
        const char *key_start = skip_ws(p);
        const char *key_end = mcp_json_skip_value(key_start);
        const char *value;
        char key[96];
        const char *prop_schema;
        size_t klen;

        if (!key_end || *key_start != '"')
            return 0;
        klen = (size_t)(key_end - key_start) - 2;
        if (klen >= sizeof(key))
            klen = sizeof(key) - 1;
        memcpy(key, key_start + 1, klen);
        key[klen] = '\0';
        p = skip_ws(key_end);
        if (*p++ != ':')
            return 0;
        value = skip_ws(p);
        prop_schema = props ? mcp_json_find(props, key) : NULL;
        if (!prop_schema)
        {
            if (closed)
            {
                snprintf(error_message, error_size, "Invalid params: %s takes no argument '%s'", tool->name, key);
                return 0;
            }
        }
        else if (!value_matches_schema(prop_schema, value))
        {
            char want[64];
            if (!mcp_json_get_string(prop_schema, "type", want, sizeof(want)))
                snprintf(want, sizeof(want), "another type");
            snprintf(error_message, error_size, "Invalid params: argument '%s' of %s must be %s, not %s",
                     key, tool->name, want, json_type_label(mcp_json_value_type(value)));
            return 0;
        }
        p = mcp_json_skip_value(value);
        if (!p)
            return 0;
        p = skip_ws(p);
        if (*p == ',')
        {
            p++;
            continue;
        }
        return 1;
    }
}

/* ---- replies ---------------------------------------------------------- */

/* Returns a malloc'd copy of `payload` (a JSON object) with the 12.2 common
 * fields added where missing, and `error_object` (if any) added as "error"
 * when the payload has none. NULL on OOM. */
static char *finish_payload(const mcp_server_config_t *config, const char *payload, const char *error_object)
{
    char machine[32] = "unknown";
    unsigned long long frame = 0;
    int running = 0;
    char state_text[16];
    const char *base = payload;
    const char *close;
    size_t base_len, cap, used;
    char *out;
    int empty;

    if (!base || !*base || mcp_json_value_type(base) != MCP_JSON_OBJECT || !mcp_json_validate(base))
        base = "{}";
    if (config->status)
        config->status(config->userdata, machine, sizeof(machine), &frame, &running);
    if (mcp_json_get_string(base, "state", state_text, sizeof(state_text)))
        running = strcmp(state_text, "running") == 0;

    base_len = strlen(base);
    close = base + base_len;
    while (close > base && close[-1] != '}')
        close--;
    if (close == base)
        return NULL;
    close--; /* at the final '}' */
    {
        const char *q = base + 1;
        q = skip_ws(q);
        empty = (q == close);
    }

    cap = base_len + (error_object ? strlen(error_object) : 0) + 256;
    out = (char *)malloc(cap);
    if (!out)
        return NULL;
    used = (size_t)(close - base);
    memcpy(out, base, used);
    out[used] = '\0';
#define ADD_FIELD(...) do { \
        if (!empty) mcp_json_appendf(out, cap, &used, ","); \
        mcp_json_appendf(out, cap, &used, __VA_ARGS__); \
        empty = 0; } while (0)
    if (error_object && !mcp_json_has_key(base, "error"))
        ADD_FIELD("\"error\":%s", error_object);
    if (!mcp_json_has_key(base, "machine"))
        ADD_FIELD("\"machine\":\"%s\"", machine);
    if (!mcp_json_has_key(base, "frame"))
        ADD_FIELD("\"frame\":%llu", frame);
    if (!mcp_json_has_key(base, "state"))
        ADD_FIELD("\"state\":\"%s\"", running ? "running" : "paused");
    if (!mcp_json_has_key(base, "running"))
        ADD_FIELD("\"running\":%s", running ? "true" : "false");
#undef ADD_FIELD
    mcp_json_appendf(out, cap, &used, "}");
    return out;
}

static void send_tool_payload(FILE *output, const char *id, const char *payload, int is_error)
{
    char *text = mcp_json_quote_alloc(payload);
    size_t i;
    if (!text)
    {
        send_error(output, id, -32603, "Internal error: out of memory");
        return;
    }
    fprintf(output, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"content\":[", id);
    for (i = 0; i < g_extra_count; i++)
        fprintf(output, "{\"type\":\"%s\",\"mimeType\":\"%s\",\"data\":\"%s\"},",
                g_extra[i].type, g_extra[i].mime, g_extra[i].data);
    fprintf(output, "{\"type\":\"text\",\"text\":%s}],%s\"structuredContent\":%s}}\n",
            text, is_error ? "\"isError\":true," : "", payload);
    fflush(output);
    free(text);
}

static void handle_tools_call(FILE *output, const char *id, const char *line, const mcp_server_config_t *config)
{
    const char *params = mcp_json_find(line, "params");
    const char *args_value;
    char tool_name[256];
    char message[1024];
    const mcp_tool_definition_t *tool;
    char *args = NULL;
    char *result = NULL;
    char error[1024];
    char *payload = NULL;
    int ok;

    if (!params || mcp_json_value_type(params) != MCP_JSON_OBJECT)
    {
        send_error(output, id, -32602, "Invalid params: params must be an object");
        return;
    }
    if (!mcp_json_get_string(params, "name", tool_name, sizeof(tool_name)))
    {
        send_error(output, id, -32602, "Invalid params: params.name must be a tool name string");
        return;
    }
    tool = mcp_server_find_tool(config, tool_name);
    if (!tool)
    {
        snprintf(message, sizeof(message), "Unknown tool: %s (not offered in this session; see tools/list)", tool_name);
        send_error(output, id, -32602, message);
        return;
    }
    args_value = mcp_json_find(params, "arguments");
    if (args_value && mcp_json_value_type(args_value) == MCP_JSON_NULL)
        args_value = NULL;
    if (args_value)
    {
        if (mcp_json_value_type(args_value) != MCP_JSON_OBJECT)
        {
            send_error(output, id, -32602, "Invalid params: arguments must be an object");
            return;
        }
        args = mcp_json_dup_value(params, "arguments");
    }
    else
    {
        args = (char *)malloc(3);
        if (args)
            strcpy(args, "{}");
    }
    result = (char *)malloc(MCP_RESULT_MAX);
    if (!args || !result)
    {
        free(args);
        free(result);
        send_error(output, id, -32603, "Internal error: out of memory");
        return;
    }
    if (!mcp_server_validate_arguments(tool, args, message, sizeof(message)))
    {
        free(args);
        free(result);
        send_error(output, id, -32602, message);
        return;
    }

    clear_extra_content();
    result[0] = '\0';
    error[0] = '\0';
    ok = config->call_tool && config->call_tool(tool_name, args, config->userdata,
                                                result, MCP_RESULT_MAX, error, sizeof(error));
    if (ok)
    {
        if (!mcp_json_validate(result) || mcp_json_value_type(result) != MCP_JSON_OBJECT)
        {
            /* A handler bug (e.g. a truncated payload) must not put invalid
             * JSON on the wire. */
            ok = 0;
            result[0] = '\0';
            mcp_json_set_error_code(error, sizeof(error), "internal", "the tool produced an invalid reply");
        }
        else
            payload = finish_payload(config, result, NULL);
    }
    if (!ok)
    {
        char code[32];
        const char *msg = mcp_json_split_error(error[0] ? error : "internal: tool call failed",
                                               code, sizeof(code), "bad_argument");
        char *quoted = mcp_json_quote_alloc(msg);
        char *err_obj = quoted ? (char *)malloc(strlen(quoted) + 64) : NULL;
        if (err_obj)
            sprintf(err_obj, "{\"code\":\"%s\",\"message\":%s}", code, quoted);
        if (result[0] && (!mcp_json_validate(result) || mcp_json_value_type(result) != MCP_JSON_OBJECT))
            result[0] = '\0';
        payload = err_obj ? finish_payload(config, result, err_obj) : NULL;
        free(quoted);
        free(err_obj);
    }
    if (payload)
        send_tool_payload(output, id, payload, !ok);
    else
        send_error(output, id, -32603, "Internal error: out of memory");
    clear_extra_content();
    free(payload);
    free(args);
    free(result);
}

static void send_initialize(FILE *output, const char *id, const char *line, const mcp_server_config_t *config)
{
    const char *params = mcp_json_find(line, "params");
    char requested[64];
    const char *version = SUPPORTED_PROTOCOLS[0];
    char name[128], ver[64];
    char *instructions;
    size_t i;

    if (params && mcp_json_get_string(params, "protocolVersion", requested, sizeof(requested)))
        for (i = 0; i < sizeof(SUPPORTED_PROTOCOLS) / sizeof(SUPPORTED_PROTOCOLS[0]); i++)
            if (strcmp(requested, SUPPORTED_PROTOCOLS[i]) == 0)
                version = SUPPORTED_PROTOCOLS[i];
    mcp_json_write_quoted(config->server_name ? config->server_name : "arcl", name, sizeof(name));
    mcp_json_write_quoted(config->server_version ? config->server_version : "0", ver, sizeof(ver));
    instructions = mcp_json_quote_alloc(config->instructions ? config->instructions : "");
    if (!instructions)
    {
        send_error(output, id, -32603, "Internal error: out of memory");
        return;
    }
    fprintf(output,
            "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"protocolVersion\":\"%s\","
            "\"capabilities\":{\"tools\":{\"listChanged\":false}},"
            "\"serverInfo\":{\"name\":%s,\"version\":%s},\"instructions\":%s}}\n",
            id, version, name, ver, instructions);
    fflush(output);
    free(instructions);
}

static void send_tools_list(FILE *output, const char *id, const mcp_server_config_t *config)
{
    size_t i;
    int first = 1;
    fputs("{\"jsonrpc\":\"2.0\",\"id\":", output);
    fputs(id, output);
    fputs(",\"result\":{\"tools\":[", output);
    for (i = 0; i < config->tool_count; i++)
    {
        const mcp_tool_definition_t *tool = &config->tools[i];
        char *name, *description;
        if (tool->layer_mask && !(tool->layer_mask & config->enabled_layers))
            continue;
        name = mcp_json_quote_alloc(tool->name);
        description = mcp_json_quote_alloc(tool->description);
        if (name && description)
        {
            fprintf(output, "%s{\"name\":%s,\"description\":%s,\"inputSchema\":%s}",
                    first ? "" : ",", name, description, tool->input_schema_json);
            first = 0;
        }
        free(name);
        free(description);
    }
    fputs("]}}\n", output);
    fflush(output);
}

/* Reads one line (without its newline) into *buf, growing it. Returns -1 at
 * EOF with nothing read, 0 for a line, 1 for a line longer than the cap
 * (its content is dropped). */
static int read_line(FILE *input, char **buf, size_t *cap)
{
    size_t len = 0;
    int too_long = 0;
    int c;

    while ((c = fgetc(input)) != EOF)
    {
        if (c == '\n')
            break;
        if (too_long)
            continue;
        if (len + 1 >= *cap)
        {
            size_t ncap = *cap ? *cap * 2 : 65536;
            char *nb;
            if (ncap > MCP_LINE_CAP + 1)
                ncap = MCP_LINE_CAP + 1;
            if (len + 1 >= ncap)
            {
                too_long = 1;
                continue;
            }
            nb = (char *)realloc(*buf, ncap);
            if (!nb)
            {
                too_long = 1;
                continue;
            }
            *buf = nb;
            *cap = ncap;
        }
        (*buf)[len++] = (char)c;
    }
    if (c == EOF && len == 0 && !too_long)
        return -1;
    if (*buf)
    {
        while (len > 0 && ((*buf)[len - 1] == '\r'))
            len--;
        (*buf)[len] = '\0';
    }
    return too_long ? 1 : 0;
}

int mcp_server_run(FILE *input, FILE *output, const mcp_server_config_t *config)
{
    char *line = NULL;
    size_t cap = 0;
    char method[128];
    char id[256];
    int r;

    if (!input || !output || !config)
        return 1;
    while ((r = read_line(input, &line, &cap)) >= 0)
    {
        int has_id;
        const char *p;
        if (r == 1)
        {
            send_error(output, NULL, -32700, "Parse error: line too long");
            continue;
        }
        if (!line)
            continue;
        p = skip_ws(line);
        if (!*p)
            continue; /* blank line */
        /* 12.1: an unreadable line gets -32700 with id null, and the server
         * keeps reading. */
        if (!mcp_json_validate(line))
        {
            send_error(output, NULL, -32700, "Parse error: the line is not valid JSON");
            continue;
        }
        if (mcp_json_value_type(line) != MCP_JSON_OBJECT)
        {
            send_error(output, NULL, -32600, "Invalid Request: expected one JSON-RPC object per line (batches are not supported)");
            continue;
        }
        has_id = mcp_json_has_key(line, "id");
        if (has_id && !mcp_json_get_id(line, id, sizeof(id)))
        {
            send_error(output, NULL, -32600, "Invalid Request: id must be a string or a number");
            continue;
        }
        if (!mcp_json_get_string(line, "method", method, sizeof(method)))
        {
            /* A response from the client (result/error) needs no reply. */
            if (mcp_json_has_key(line, "result") || mcp_json_has_key(line, "error"))
                continue;
            send_error(output, has_id ? id : NULL, -32600, "Invalid Request: method must be a string");
            continue;
        }
        if (!has_id)
            continue; /* notifications (notifications/initialized, .../cancelled, ...) get no reply */
        if (strcmp(method, "initialize") == 0)
            send_initialize(output, id, line, config);
        else if (strcmp(method, "tools/list") == 0)
            send_tools_list(output, id, config);
        else if (strcmp(method, "tools/call") == 0)
            handle_tools_call(output, id, line, config);
        else if (strcmp(method, "ping") == 0)
            send_result(output, id, "{}");
        else
            send_error(output, id, -32601, "Method not found");
    }
    free(line);
    return ferror(input) ? 1 : 0;
}
