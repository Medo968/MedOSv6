#ifndef MEDOS_MCP_SERVER_H
#define MEDOS_MCP_SERVER_H

#include "esp_http_server.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * MedOS v6 — Lightweight MCP (Model Context Protocol) Server over Wi-Fi HTTP
 * Exposes robot/ESP32 tools to any AI agent using JSON-RPC 2.0 on POST /mcp
 * (zero static heap overhead; uses existing X-API-Key authentication).
 */
esp_err_t mcp_handler_tools_get(httpd_req_t *req);
esp_err_t mcp_handler_rpc_post(httpd_req_t *req);

#ifdef __cplusplus
}
#endif

#endif /* MEDOS_MCP_SERVER_H */
