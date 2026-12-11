// MCP (Model Context Protocol) client: the tools of MCP servers on the network, for the chat on the console, the web
// chat and API clients (GET /garlic/mcp/tools, POST /garlic/mcp/call). Servers speak the Streamable HTTP transport
// (one URL, JSON-RPC in POST requests, answers as JSON or server-sent events). A server that only runs as a local
// program (stdio) needs a bridge on a PC or a Raspberry Pi, such as supergateway or mcp-proxy, which serves it over
// HTTP. The servers are listed in MCP_CONFIG, in the same "mcpServers" form as Claude Desktop's and Cursor's files.
// No console calls here (the HTTP requests go through mcp_post): tests/attach_test.c runs it on a PC.
#ifndef CHAT_MCP_H
#define CHAT_MCP_H

#include <stddef.h>

#include "api_proto.h"
#include "net_http.h"
#include "paths.h"

#define MCP_CONFIG GARLIC_DIR "/mcp.json"
#define MCP_MAX_SERVERS 8
#define MCP_MAX_TOOLS 64
#define MCP_PROTOCOL "2025-06-18"

typedef struct {
    char name[48];          // its key in the configuration
    char url[512];
    char headers[1024];     // its own header lines ("Authorization: Bearer ...\r\n")
    int enabled;            // not "disabled": true
    int ok;                 // connected and its tools listed
    int n_tools;
    char session[192];      // Mcp-Session-Id, when the server gives one
    char error[200];        // why it is not ok, for Settings and the log
    char version[16];       // the protocol version it answered with
} McpServer;

typedef struct {
    int server;
    char name[128];         // the name the model calls it by (the server's own, or "<server>__<tool>" when two clash)
    char tool[128];         // the server's name for it
} McpTool;

extern McpServer mcp_servers[MCP_MAX_SERVERS];
extern int mcp_n_servers;
extern McpTool mcp_tools[MCP_MAX_TOOLS];
extern int mcp_n_tools;
extern Sb mcp_tools_json;   // {"tools":[{"type":"function","function":{...}}, ...]}, OpenAI's form
extern int mcp_enabled;     // Settings: the console's chat uses the tools

// The transport: http_request by default; tests put their own.
typedef int (*McpPost)(const char* method, const char* url, const char* headers, const char* body, size_t blen,
                       size_t max_body, int timeout_s, HttpResp* out);
extern McpPost mcp_post;

// Reads the configuration (JSON text). Returns the number of servers, or -1 with the reason in err.
int mcp_load_config(const char* json, size_t n, char* err, size_t errn);
// Connects to every enabled server and lists its tools (mcp_tools, mcp_tools_json). Returns how many tools.
int mcp_connect_all(void);
// Calls a tool by the name the model used, with its arguments as a JSON object. The result's text goes to out.
// Returns 0, 1 if the tool reported an error (out says it), or -1 if the call itself failed (out says why).
int mcp_call(const char* name, const char* args_json, size_t args_n, Sb* out);
// Forgets the servers and tools (before loading the configuration again).
void mcp_reset(void);

// The text of an MCP answer: the JSON-RPC message with id `id` from a JSON body or from server-sent events. Returns
// a malloc'd copy of that message's JSON, or NULL.
char* mcp_pick_message(const char* body, size_t n, const char* ctype, int id, size_t* out_n);

#endif
