/* Unit tests for the portable MCP transport (mcp_json.c, mcp_server.c):
 * JSON parsing scoped to the right nesting level, argument type checks
 * (-32602), unreadable lines (-32700, server keeps going), the 12.1 error
 * envelope with the 12.2 common fields, and image blocks. No emulator, no
 * SDL, no Windows API: build with `make -C windows/tests` (gcc or MinGW). */
#include "mcp_json.h"
#include "mcp_server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;
static int g_checks;

#define CHECK(cond) do { g_checks++; if (!(cond)) { g_failures++; \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

/* ---- mcp_json ---------------------------------------------------------- */

static void test_validate(void)
{
    CHECK(mcp_json_validate("{}"));
    CHECK(mcp_json_validate(" {\"a\":[1,2,{\"b\":null}],\"c\":\"x\\u00e9\\n\"} "));
    CHECK(mcp_json_validate("-0.5e+3"));
    CHECK(!mcp_json_validate("{\"a\":}"));
    CHECK(!mcp_json_validate("{\"a\":1,}"));
    CHECK(!mcp_json_validate("{\"a\":01}"));
    CHECK(!mcp_json_validate("{\"a\":\"\\x\"}"));
    CHECK(!mcp_json_validate("{\"a\":1} x"));
    CHECK(!mcp_json_validate("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":"));
    CHECK(!mcp_json_validate("{\"a\":\"tab\there\"}")); /* raw control character */
    CHECK(!mcp_json_validate(""));
}

static void test_top_level_lookup(void)
{
    const char *j = "{\"opts\":{\"frames\":9,\"name\":\"evil\"},\"list\":[{\"frames\":7}],\"frames\":5}";
    long v = 0;
    char s[32];
    CHECK(mcp_json_get_long_any(j, "frames", &v) && v == 5);
    CHECK(!mcp_json_get_string_any(j, "name", s, sizeof(s)));
    CHECK(mcp_json_has_key(j, "opts"));
    CHECK(!mcp_json_has_key(j, "missing"));
    /* a key text inside a string value is not a key */
    CHECK(!mcp_json_has_key("{\"a\":\"\\\"frames\\\":1\"}", "frames"));
}

static void test_numbers(void)
{
    long v = 0;
    CHECK(mcp_json_get_long_any("{\"n\":5.0}", "n", &v) && v == 5);
    CHECK(mcp_json_get_long_any("{\"n\":1e2}", "n", &v) && v == 100);
    CHECK(mcp_json_get_long_any("{\"n\":-3}", "n", &v) && v == -3);
    CHECK(!mcp_json_get_long_any("{\"n\":5.5}", "n", &v));
    CHECK(!mcp_json_get_long_any("{\"n\":\"5\"}", "n", &v));
    CHECK(!mcp_json_get_long_any("{\"n\":true}", "n", &v));
    CHECK(mcp_json_get_long_any("{\"n\":99999999999999999999}", "n", &v) && v > 2000000000L);
    CHECK(mcp_json_value_type("5") == MCP_JSON_INTEGER);
    CHECK(mcp_json_value_type("5.25") == MCP_JSON_NUMBER);
}

static void test_addresses(void)
{
    uint32_t a = 0;
    CHECK(mcp_json_get_hex_or_int_any("{\"address\":4096}", "address", &a) == 1 && a == 4096);
    CHECK(mcp_json_get_hex_or_int_any("{\"address\":\"0x1000\"}", "address", &a) == 1 && a == 0x1000);
    CHECK(mcp_json_get_hex_or_int_any("{\"address\":\"0XE80000\"}", "address", &a) == 1 && a == 0xE80000);
    CHECK(mcp_json_get_hex_or_int_any("{\"address\":\"$e80000\"}", "address", &a) == 1 && a == 0xE80000);
    CHECK(mcp_json_get_hex_or_int_any("{\"address\":\"1000h\"}", "address", &a) == 1 && a == 0x1000);
    CHECK(mcp_json_get_hex_or_int_any("{\"address\":\"FFFFFFFFh\"}", "address", &a) == 1 && a == 0xFFFFFFFFu);
    CHECK(mcp_json_get_hex_or_int_any("{\"address\":4294967295}", "address", &a) == 1 && a == 0xFFFFFFFFu);
    CHECK(mcp_json_get_hex_or_int_any("{\"address\":\"1000\"}", "address", &a) == -1);  /* bare string */
    CHECK(mcp_json_get_hex_or_int_any("{\"address\":\"E80000\"}", "address", &a) == -1);
    CHECK(mcp_json_get_hex_or_int_any("{\"address\":\"0x\"}", "address", &a) == -1);
    CHECK(mcp_json_get_hex_or_int_any("{\"address\":\"0x1G\"}", "address", &a) == -1);
    CHECK(mcp_json_get_hex_or_int_any("{\"address\":\"0x100000000\"}", "address", &a) == -1);
    CHECK(mcp_json_get_hex_or_int_any("{\"address\":-1}", "address", &a) == -1);
    CHECK(mcp_json_get_hex_or_int_any("{\"address\":4294967296}", "address", &a) == -1);
    CHECK(mcp_json_get_hex_or_int_any("{\"address\":true}", "address", &a) == -1);
    CHECK(mcp_json_get_hex_or_int_any("{}", "address", &a) == 0);
}

static void test_strings_and_errors(void)
{
    char s[16];
    char code[32];
    char err[128];
    const char *msg;
    char *q;
    CHECK(mcp_json_get_string("{\"s\":\"a\\u00e9\\\"\"}", "s", s, sizeof(s)) && strcmp(s, "a\xc3\xa9\"") == 0);
    CHECK(!mcp_json_get_string("{\"s\":\"0123456789abcdefXYZ\"}", "s", s, sizeof(s))); /* too long */
    q = mcp_json_quote_alloc("a\"b\n\x01");
    CHECK(q && strcmp(q, "\"a\\\"b\\n\\u0001\"") == 0);
    free(q);
    mcp_json_set_error_code(err, sizeof(err), "not_found", "no such slot");
    msg = mcp_json_split_error(err, code, sizeof(code), "bad_argument");
    CHECK(strcmp(code, "not_found") == 0 && strcmp(msg, "no such slot") == 0);
    msg = mcp_json_split_error("frames must be 1..36000", code, sizeof(code), "bad_argument");
    CHECK(strcmp(code, "bad_argument") == 0 && strcmp(msg, "frames must be 1..36000") == 0);
    msg = mcp_json_split_error("weird: thing", code, sizeof(code), "bad_argument");
    CHECK(strcmp(code, "bad_argument") == 0 && strcmp(msg, "weird: thing") == 0);
}

static void test_array_iteration(void)
{
    const char *json = "{\"steps\":[ {\"a\":[1,2]} , 3 ,\"x\" ]}";
    const char *cur = mcp_json_find(json, "steps");
    const char *e;
    size_t len;
    int n = 0;
    while (mcp_json_array_next(&cur, &e, &len) == 1)
        n++;
    CHECK(n == 3);
    cur = "[]";
    CHECK(mcp_json_array_next(&cur, &e, &len) == 0);
}

/* ---- mcp_server end to end ------------------------------------------- */

static const mcp_tool_definition_t TOOLS[] = {
    { "t_run", "Common (arcl) test.",
      "{\"type\":\"object\",\"properties\":{\"frames\":{\"type\":\"integer\"},\"name\":{\"type\":\"string\"},"
      "\"address\":{\"type\":[\"integer\",\"string\"]},\"slot\":{}},\"additionalProperties\":false}", 0 },
    { "t_fail", "Common (arcl) test.", "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}", 0 },
    { "t_partial", "Common (arcl) test.", "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}", 0 },
    { "t_image", "Common (arcl) test.", "{\"type\":\"object\",\"properties\":{}}", 0 },
    { "t_hidden", "Common (arcl) test.", "{\"type\":\"object\",\"properties\":{}}", MCP_LAYER_L3 },
};

static int stub_call(const char *name, const char *args, void *ud, char *result, size_t rsize,
                     char *err, size_t esize)
{
    (void)ud;
    if (strcmp(name, "t_run") == 0)
    {
        long frames = 1;
        mcp_json_get_long_any(args, "frames", &frames);
        snprintf(result, rsize, "{\"tool\":\"%s\",\"frames_used\":%ld}", name, frames);
        return 1;
    }
    if (strcmp(name, "t_fail") == 0)
    {
        mcp_json_set_error_code(err, esize, "not_found", "nothing there");
        return 0;
    }
    if (strcmp(name, "t_partial") == 0)
    {
        snprintf(result, rsize, "{\"steps_completed\":1,\"state\":\"paused\"}");
        mcp_json_set_error(err, esize, "frames must be positive");
        return 0;
    }
    if (strcmp(name, "t_image") == 0)
    {
        mcp_server_attach_content("image", "image/png", "iVBORw0KGgo=");
        snprintf(result, rsize, "{\"width\":1}");
        return 1;
    }
    return 0;
}

static void stub_status(void *ud, char *machine, size_t msize, unsigned long long *frame, int *running)
{
    (void)ud;
    snprintf(machine, msize, "testmachine");
    *frame = 42;
    *running = 0;
}

/* Runs the server over `input` and returns its whole output (malloc'd). */
static char *serve(const char *input)
{
    FILE *in = tmpfile(), *out = tmpfile();
    mcp_server_config_t cfg;
    long n;
    char *buf;
    memset(&cfg, 0, sizeof(cfg));
    cfg.enabled_layers = MCP_LAYER_L0;
    cfg.tools = TOOLS;
    cfg.tool_count = sizeof(TOOLS) / sizeof(TOOLS[0]);
    cfg.call_tool = stub_call;
    cfg.status = stub_status;
    cfg.server_name = "test-server";
    cfg.server_version = "9.9";
    cfg.instructions = "machine testmachine";
    fputs(input, in);
    rewind(in);
    mcp_server_run(in, out, &cfg);
    n = ftell(out);
    rewind(out);
    buf = (char *)calloc(1, (size_t)n + 1);
    if (fread(buf, 1, (size_t)n, out) != (size_t)n)
        buf[0] = '\0';
    fclose(in);
    fclose(out);
    return buf;
}

/* Line `index` (0-based) of `text`, copied into a static buffer. */
static const char *line_at(const char *text, int index)
{
    static char line[8192];
    const char *p = text;
    size_t len;
    while (index-- > 0 && p)
    {
        p = strchr(p, '\n');
        if (p) p++;
    }
    if (!p || !*p)
        return "";
    len = strcspn(p, "\n");
    if (len >= sizeof(line)) len = sizeof(line) - 1;
    memcpy(line, p, len);
    line[len] = '\0';
    return line;
}

static void test_server(void)
{
    char *out = serve(
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2024-11-05\"}}\n"
        "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"arguments\":{\"name\":\"evil\",\"frames\":3},\"name\":\"t_run\"}}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":"
        "\n"
        "\r\n"
        "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"t_run\",\"arguments\":{\"frames\":\"5\"}}}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/call\",\"params\":{\"name\":\"no_such\"}}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"tools/call\",\"params\":{\"name\":\"t_hidden\"}}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"t_fail\"}}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"tools/call\",\"params\":{\"name\":\"t_partial\"}}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"tools/call\",\"params\":{\"name\":\"t_image\"}}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":10,\"method\":\"tools/call\",\"params\":{\"name\":\"t_run\",\"arguments\":{\"bogus\":1}}}\n"
        "[{\"jsonrpc\":\"2.0\",\"id\":11,\"method\":\"ping\"}]\n"
        "{\"jsonrpc\":\"2.0\",\"id\":\"s\",\"method\":\"ping\"}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":12,\"method\":\"nope\"}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":13,\"method\":\"tools/call\",\"params\":{\"name\":\"t_run\",\"arguments\":{\"frames\":2.0,\"address\":\"$10\",\"slot\":3}}}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":14,\"method\":\"tools/call\",\"params\":{\"name\":\"t_run\",\"arguments\":[]}}\n"
        "{\"jsonrpc\":\"2.0\",\"id\":15,\"method\":\"tools/list\"}\n");
    const char *l;

    l = line_at(out, 0);
    CHECK(strstr(l, "\"id\":1,") && strstr(l, "\"protocolVersion\":\"2024-11-05\"") && strstr(l, "test-server"));
    /* no reply to the notification: line 1 answers id 2 */
    l = line_at(out, 1);
    /* arguments came before params.name and hold their own "name": the
     * call still goes to t_run (params.name), with the arguments as given */
    CHECK(strstr(l, "\"id\":2,") && strstr(l, "\"isError\":true") == NULL);
    CHECK(strstr(l, "\"structuredContent\":{\"tool\":\"t_run\",\"frames_used\":3"));
    l = line_at(out, 2);
    CHECK(strstr(l, "\"id\":null") && strstr(l, "-32700"));
    l = line_at(out, 3);
    CHECK(strstr(l, "\"id\":4,") && strstr(l, "-32602")); /* "5" is a string */
    l = line_at(out, 4);
    CHECK(strstr(l, "\"id\":5,") && strstr(l, "-32602")); /* unknown tool */
    l = line_at(out, 5);
    CHECK(strstr(l, "\"id\":6,") && strstr(l, "-32602")); /* layer not enabled */
    l = line_at(out, 6);
    CHECK(strstr(l, "\"id\":7,") && strstr(l, "\"isError\":true") &&
          strstr(l, "\"structuredContent\":{\"error\":{\"code\":\"not_found\",\"message\":\"nothing there\"},"
                    "\"machine\":\"testmachine\",\"frame\":42,\"state\":\"paused\",\"running\":false}"));
    l = line_at(out, 7);
    CHECK(strstr(l, "\"id\":8,") &&
          strstr(l, "\"structuredContent\":{\"steps_completed\":1,\"state\":\"paused\",\"error\":{\"code\":\"bad_argument\","
                    "\"message\":\"frames must be positive\"},\"machine\":\"testmachine\",\"frame\":42,\"running\":false}"));
    l = line_at(out, 8);
    CHECK(strstr(l, "\"id\":9,") && strstr(l, "{\"type\":\"image\",\"mimeType\":\"image/png\",\"data\":\"iVBORw0KGgo=\"}") &&
          strstr(l, "\"structuredContent\":{\"width\":1,\"machine\":\"testmachine\",\"frame\":42,\"state\":\"paused\",\"running\":false}"));
    l = line_at(out, 9);
    CHECK(strstr(l, "\"id\":10,") && strstr(l, "-32602"));
    l = line_at(out, 10);
    CHECK(strstr(l, "\"id\":null") && strstr(l, "-32600")); /* batch */
    l = line_at(out, 11);
    CHECK(strcmp(l, "{\"jsonrpc\":\"2.0\",\"id\":\"s\",\"result\":{}}") == 0);
    l = line_at(out, 12);
    CHECK(strstr(l, "\"id\":12,") && strstr(l, "-32601"));
    l = line_at(out, 13);
    CHECK(strstr(l, "\"id\":13,") && strstr(l, "\"frames_used\":2"));
    l = line_at(out, 14);
    CHECK(strstr(l, "\"id\":14,") && strstr(l, "-32602"));
    l = line_at(out, 15);
    CHECK(strstr(l, "\"id\":15,") && strstr(l, "\"t_run\"") && !strstr(l, "t_hidden"));
    {
        /* every line the server wrote is valid JSON */
        int i;
        for (i = 0; i <= 15; i++)
            CHECK(mcp_json_validate(line_at(out, i)));
        CHECK(line_at(out, 16)[0] == '\0');
    }
    free(out);
}

static void test_layers(void)
{
    unsigned l = 0;
    CHECK(mcp_server_parse_layers("control,l0,l2", &l) && l == (MCP_LAYER_L0 | MCP_LAYER_L2));
    CHECK(mcp_server_parse_layers("all", &l) && l == 0x1f);
    CHECK(!mcp_server_parse_layers("l0,l0", &l));
    CHECK(!mcp_server_parse_layers("l9", &l));
}

int main(void)
{
    test_validate();
    test_top_level_lookup();
    test_numbers();
    test_addresses();
    test_strings_and_errors();
    test_array_iteration();
    test_server();
    test_layers();
    printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
