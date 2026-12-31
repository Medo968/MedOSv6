/**
 * MedOS v6 — MCP Tool Registry (Ring 0)
 * Shared by web_ide/mcp_server.c, ring2_medo, and ring2_medomax.
 * Read-only built-ins (sys_info, read_memory_usage, pin_read) default ON;
 * mutating/control built-ins default OFF unless MEDOS_MCP_ALLOW_MUTATING_DEFAULT=1
 * or explicitly toggled on via mcp_toggle(). Custom script tools default ON.
 */

#include "mcp_registry.h"
#include <string.h>

static bool             s_inited = false;
static mcp_tool_entry_t s_tools[MCP_MAX_TOOLS];

#ifndef MEDOS_MCP_ALLOW_MUTATING_DEFAULT
#define MEDOS_MCP_ALLOW_MUTATING_DEFAULT 0
#endif

static void add_builtin(const char *name, const char *desc, bool default_enabled) {
    for (int i = 0; i < MCP_MAX_TOOLS; i++) {
        if (!s_tools[i].used) {
            s_tools[i].used = true;
            s_tools[i].enabled = default_enabled;
            s_tools[i].is_builtin = true;
            strncpy(s_tools[i].name, name, MCP_TOOL_NAME_LEN - 1);
            s_tools[i].name[MCP_TOOL_NAME_LEN - 1] = '\0';
            strncpy(s_tools[i].desc, desc, MCP_TOOL_DESC_LEN - 1);
            s_tools[i].desc[MCP_TOOL_DESC_LEN - 1] = '\0';
            s_tools[i].code[0] = '\0';
            return;
        }
    }
}

void mcp_reg_init(void) {
    if (s_inited) return;
    memset(s_tools, 0, sizeof(s_tools));
    /* Safe read-only built-ins default ON; mutating/control built-ins default OFF
     * unless MEDOS_MCP_ALLOW_MUTATING_DEFAULT=1 or toggled on via mcp_toggle(). */
    bool mut = (MEDOS_MCP_ALLOW_MUTATING_DEFAULT != 0);
    add_builtin("sys_info",          "Get CPU, DRAM, SRAM, PSRAM, ext_ram, storage, and flash stats", true);
    add_builtin("read_memory_usage", "Return compact RAM/DRAM/SRAM/PSRAM usage summary", true);
    add_builtin("pin_read",          "Read digital value from an ESP32 GPIO", true);
    add_builtin("exec_code",         "Run Medo DSL (.medo) code on the ESP32", mut);
    add_builtin("pin_write",         "Write digital value (0 or 1) to an ESP32 GPIO", mut);
    add_builtin("robot_stop",        "Stop L298N robot motors (pins 27,26,25,33,14,12 LOW)", mut);
    add_builtin("mesh_trigger",      "Trigger an event on a MedoMesh peer/worker", mut);
    add_builtin("mesh_job",          "Submit a math/vision job to a worker (dst=0 least-loaded)", mut);
    s_inited = true;
}

int mcp_reg_add(const char *name, const char *desc, const char *code) {
    mcp_reg_init();
    if (!name || !name[0] || !code) return -1;
    int free_idx = -1;
    for (int i = 0; i < MCP_MAX_TOOLS; i++) {
        if (s_tools[i].used && strcmp(s_tools[i].name, name) == 0) {
            if (s_tools[i].is_builtin) return -1; /* don't overwrite built-in */
            strncpy(s_tools[i].desc, desc ? desc : "", MCP_TOOL_DESC_LEN - 1);
            s_tools[i].desc[MCP_TOOL_DESC_LEN - 1] = '\0';
            strncpy(s_tools[i].code, code, MCP_TOOL_CODE_LEN - 1);
            s_tools[i].code[MCP_TOOL_CODE_LEN - 1] = '\0';
            s_tools[i].enabled = true;
            return 0;
        }
        if (!s_tools[i].used && free_idx < 0) free_idx = i;
    }
    if (free_idx < 0) return -1;
    s_tools[free_idx].used = true;
    s_tools[free_idx].enabled = true; /* default ON */
    s_tools[free_idx].is_builtin = false;
    strncpy(s_tools[free_idx].name, name, MCP_TOOL_NAME_LEN - 1);
    s_tools[free_idx].name[MCP_TOOL_NAME_LEN - 1] = '\0';
    strncpy(s_tools[free_idx].desc, desc ? desc : "", MCP_TOOL_DESC_LEN - 1);
    s_tools[free_idx].desc[MCP_TOOL_DESC_LEN - 1] = '\0';
    strncpy(s_tools[free_idx].code, code, MCP_TOOL_CODE_LEN - 1);
    s_tools[free_idx].code[MCP_TOOL_CODE_LEN - 1] = '\0';
    return 0;
}

int mcp_reg_set_enabled(const char *name, bool enabled) {
    mcp_reg_init();
    if (!name || !name[0]) return -1;
    for (int i = 0; i < MCP_MAX_TOOLS; i++) {
        if (s_tools[i].used && strcmp(s_tools[i].name, name) == 0) {
            s_tools[i].enabled = enabled;
            return 0;
        }
    }
    return -1;
}

bool mcp_reg_is_enabled(const char *name) {
    mcp_reg_init();
    if (!name || !name[0]) return false;
    for (int i = 0; i < MCP_MAX_TOOLS; i++) {
        if (s_tools[i].used && strcmp(s_tools[i].name, name) == 0) {
            return s_tools[i].enabled;
        }
    }
    return false;
}

int mcp_reg_count(void) {
    mcp_reg_init();
    return MCP_MAX_TOOLS;
}

const mcp_tool_entry_t *mcp_reg_get(int idx) {
    mcp_reg_init();
    if (idx < 0 || idx >= MCP_MAX_TOOLS || !s_tools[idx].used) return NULL;
    return &s_tools[idx];
}

const mcp_tool_entry_t *mcp_reg_find(const char *name) {
    mcp_reg_init();
    if (!name || !name[0]) return NULL;
    for (int i = 0; i < MCP_MAX_TOOLS; i++) {
        if (s_tools[i].used && strcmp(s_tools[i].name, name) == 0) {
            return &s_tools[i];
        }
    }
    return NULL;
}
