#ifndef MEDOS_MCP_REGISTRY_H
#define MEDOS_MCP_REGISTRY_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MCP_MAX_TOOLS        16
#define MCP_TOOL_NAME_LEN    24
#define MCP_TOOL_DESC_LEN    64
#define MCP_TOOL_CODE_LEN    128

typedef struct {
    bool used;
    bool enabled;   /* Default ON (true) for all built-in and custom tools */
    bool is_builtin;
    char name[MCP_TOOL_NAME_LEN];
    char desc[MCP_TOOL_DESC_LEN];
    char code[MCP_TOOL_CODE_LEN]; /* Medo DSL snippet for custom dev-script tools */
} mcp_tool_entry_t;

void mcp_reg_init(void);
int  mcp_reg_add(const char *name, const char *desc, const char *code);
int  mcp_reg_set_enabled(const char *name, bool enabled);
bool mcp_reg_is_enabled(const char *name);
int  mcp_reg_count(void);
const mcp_tool_entry_t *mcp_reg_get(int idx);
const mcp_tool_entry_t *mcp_reg_find(const char *name);

#ifdef __cplusplus
}
#endif

#endif /* MEDOS_MCP_REGISTRY_H */
