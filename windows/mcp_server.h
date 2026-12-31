#ifndef PX68K_MCP_SERVER_H
#define PX68K_MCP_SERVER_H

#include <stddef.h>
#include <stdio.h>

enum {
    MCP_LAYER_L0 = 1u << 0,
    MCP_LAYER_L1 = 1u << 1,
    MCP_LAYER_L2 = 1u << 2,
    MCP_LAYER_L3 = 1u << 3,
    MCP_LAYER_L4 = 1u << 4
};

typedef struct {
    const char *name;
    const char *description;
    const char *input_schema_json;
    unsigned layer_mask; /* 0 = Control: always on */
} mcp_tool_definition_t;

/* A tool handler. Returns 1 on success with the payload JSON object in
 * result_json, or 0 on failure with "<code>: <message>" in error_message
 * (see mcp_json_set_error_code; a message without a code counts as
 * bad_argument). On failure result_json may hold a partial payload object
 * (arcl_input_macro's progress report); the server adds "error" to it. */
typedef int (*mcp_tool_call_fn)(const char *name, const char *request_json, void *userdata,
                                char *result_json, size_t result_size,
                                char *error_message, size_t error_size);

/* Fills the 12.2 common fields for replies that lack them (every error
 * reply, and any success payload a handler wrote without them). */
typedef void (*mcp_status_fn)(void *userdata, char *machine, size_t machine_size,
                              unsigned long long *frame, int *running);

typedef struct {
    unsigned enabled_layers;
    const mcp_tool_definition_t *tools;
    size_t tool_count;
    mcp_tool_call_fn call_tool;
    mcp_status_fn status;
    void *userdata;
    const char *server_name;    /* serverInfo.name */
    const char *server_version; /* serverInfo.version */
    const char *instructions;   /* initialize's instructions (OTA summary + machine id) */
} mcp_server_config_t;

/* Parse l0,l1,... (control is accepted and ignored: it is always on) or
 * all. NULL or "" selects the default l0,l1. */
int mcp_server_parse_layers(const char *text, unsigned *out_layers);

/* The tool called `name` if it is in the list and its layer is enabled,
 * else NULL (12.1: an unexposed tool is the same as an unknown one). */
const mcp_tool_definition_t *mcp_server_find_tool(const mcp_server_config_t *config, const char *name);

/* Checks `arguments_json` (an object) against the tool's inputSchema: every
 * argument must be a declared property (unless additionalProperties is not
 * false) and match its "type". Ranges and enums are left to the handler
 * (bad_argument). Returns 1 when fine, else 0 with a message. */
int mcp_server_validate_arguments(const mcp_tool_definition_t *tool, const char *arguments_json,
                                  char *error_message, size_t error_size);

/* Adds an extra content block (MCP "image" or "audio") to the reply of the
 * tools/call being handled; `base64_data` is copied. Handlers call this
 * instead of putting base64 into the payload (12.8). Returns 0 on OOM or
 * when too many blocks are pending. */
int mcp_server_attach_content(const char *type, const char *mime_type, const char *base64_data);

/* Serve newline-delimited JSON-RPC 2.0 MCP messages until stdin closes. */
int mcp_server_run(FILE *input, FILE *output, const mcp_server_config_t *config);

#endif /* PX68K_MCP_SERVER_H */
