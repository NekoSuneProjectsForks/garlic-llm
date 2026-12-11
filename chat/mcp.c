// MCP client (mcp.h): JSON-RPC 2.0 over Streamable HTTP.
#include "mcp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ui.h"   // say

McpServer mcp_servers[MCP_MAX_SERVERS];
int mcp_n_servers;
McpTool mcp_tools[MCP_MAX_TOOLS];
int mcp_n_tools;
Sb mcp_tools_json;
int mcp_enabled = 1;
McpPost mcp_post = http_request;
static int next_id = 1;

#define MCP_BODY_MAX (4u << 20)   // the most of an answer that is read (a tool's result may be long)

void mcp_reset(void) {
    memset(mcp_servers, 0, sizeof(mcp_servers));
    memset(mcp_tools, 0, sizeof(mcp_tools));
    mcp_n_servers = mcp_n_tools = 0;
    sb_free(&mcp_tools_json);
    sb_init(&mcp_tools_json);
}

// A string member into a fixed buffer ("" if absent)
static void get_str(const JNode* pool, int obj, const char* key, char* out, size_t cap) {
    out[0] = 0;
    int v = json_get(pool, obj, key);
    if (v < 0 || pool[v].type != J_STR) return;
    Sb s;
    sb_init(&s);
    json_str_sb(pool, v, &s);
    if (s.p) snprintf(out, cap, "%s", s.p);
    sb_free(&s);
}

int mcp_load_config(const char* json, size_t n, char* err, size_t errn) {
    mcp_reset();
    int root;
    JNode* pool = json_parse_grow(json, n, 256, &root);
    if (!pool) {
        snprintf(err, errn, "%s is not valid JSON", MCP_CONFIG);
        return -1;
    }
    int list = json_get(pool, root, "mcpServers");
    if (list < 0) list = json_get(pool, root, "servers");   // (VS Code's name for the same list)
    if (list < 0 || pool[list].type != J_OBJ) {
        free(pool);
        snprintf(err, errn, "%s has no \"mcpServers\" object", MCP_CONFIG);
        return -1;
    }
    for (int s = pool[list].first; s >= 0 && mcp_n_servers < MCP_MAX_SERVERS; s = pool[s].next) {
        if (pool[s].type != J_OBJ) continue;
        McpServer* m = &mcp_servers[mcp_n_servers++];
        size_t k = pool[s].klen < sizeof(m->name) - 1 ? pool[s].klen : sizeof(m->name) - 1;
        memcpy(m->name, pool[s].key, k);
        m->name[k] = 0;
        get_str(pool, s, "url", m->url, sizeof(m->url));
        if (!m->url[0]) get_str(pool, s, "serverUrl", m->url, sizeof(m->url));   // (Windsurf's name)
        int dis = json_get(pool, s, "disabled");
        m->enabled = !(dis >= 0 && pool[dis].type == J_BOOL && pool[dis].b);
        int en = json_get(pool, s, "enabled");
        if (en >= 0 && pool[en].type == J_BOOL && !pool[en].b) m->enabled = 0;
        int h = json_get(pool, s, "headers");
        if (h >= 0 && pool[h].type == J_OBJ) {
            size_t used = 0;
            for (int e = pool[h].first; e >= 0; e = pool[e].next) {
                if (pool[e].type != J_STR) continue;
                Sb v;
                sb_init(&v);
                json_str_sb(pool, e, &v);
                int w = snprintf(m->headers + used, sizeof(m->headers) - used, "%.*s: %s\r\n", (int)pool[e].klen,
                                 pool[e].key, v.p ? v.p : "");
                sb_free(&v);
                if (w < 0 || used + (size_t)w >= sizeof(m->headers)) break;
                used += (size_t)w;
            }
        }
        if (!m->url[0]) {
            int cmd = json_get(pool, s, "command");
            snprintf(m->error, sizeof(m->error), "%s",
                     cmd >= 0 ? "a local (stdio) server: serve it over HTTP with a bridge such as supergateway, and "
                                "give its \"url\""
                              : "no \"url\"");
            m->enabled = 0;
        } else if (strncmp(m->url, "http://", 7) && strncmp(m->url, "https://", 8)) {
            snprintf(m->error, sizeof(m->error), "the url must start with http:// or https://");
            m->enabled = 0;
        }
    }
    free(pool);
    return mcp_n_servers;
}

char* mcp_pick_message(const char* body, size_t n, const char* ctype, int id, size_t* out_n) {
    int sse = ctype && strstr(ctype, "text/event-stream");
    if (!sse) {   // (one JSON message, or a batch: the one with the id)
        size_t i = 0;
        while (i < n && (body[i] == ' ' || body[i] == '\n' || body[i] == '\r' || body[i] == '\t')) i++;
        sse = i + 5 <= n && (!strncmp(body + i, "data:", 5) || !strncmp(body + i, "event:", 6));
        if (!sse) {
            char* c = malloc(n + 1);
            if (!c) return NULL;
            memcpy(c, body, n);
            c[n] = 0;
            *out_n = n;
            return c;
        }
    }
    // Server-sent events: each event's data lines joined; the event whose message has our id (or the last one)
    const char* e = body + n;
    char* best = NULL;
    size_t best_n = 0;
    Sb ev;
    sb_init(&ev);
    for (const char* l = body; l <= e;) {
        const char* nl = memchr(l, '\n', (size_t)(e - l));
        const char* le = nl ? nl : e;
        size_t len = (size_t)(le - l);
        if (len && l[len - 1] == '\r') len--;
        if (len >= 5 && !strncmp(l, "data:", 5)) {
            const char* d = l + 5;
            size_t dn = len - 5;
            if (dn && *d == ' ') d++, dn--;
            if (ev.n) sb_add(&ev, "\n", 1);
            sb_add(&ev, d, dn);
        }
        if ((len == 0 || !nl) && ev.n) {   // the event ends
            int root;
            JNode* pool = json_parse_grow(ev.p, ev.n, 64, &root);
            if (pool) {
                int idn = json_get(pool, root, "id");
                int match = idn >= 0 && pool[idn].type == J_NUM && (int)pool[idn].num == id;
                int has_result = json_get(pool, root, "result") >= 0 || json_get(pool, root, "error") >= 0;
                if (match || (has_result && !best)) {
                    free(best);
                    best = malloc(ev.n + 1);
                    if (best) {
                        memcpy(best, ev.p, ev.n);
                        best[ev.n] = 0;
                        best_n = ev.n;
                    }
                }
                free(pool);
                if (match) break;
            }
            ev.n = 0;
        }
        if (!nl) break;
        l = nl + 1;
    }
    sb_free(&ev);
    *out_n = best_n;
    return best;
}

// One JSON-RPC request (id > 0) or notification (id 0) to server m. The answer's message goes to *msg (malloc'd)
// for a request. Returns the HTTP status, or -1 (m->error says why).
static int rpc(McpServer* m, int id, const char* method, const char* params, char** msg, size_t* msg_n) {
    Sb body, hdr;
    sb_init(&body);
    sb_init(&hdr);
    sb_str(&body, "{\"jsonrpc\":\"2.0\",");
    if (id) {
        sb_str(&body, "\"id\":");
        sb_int(&body, id);
        sb_str(&body, ",");
    }
    sb_str(&body, "\"method\":");
    sb_json_str(&body, method, strlen(method));
    if (params) {
        sb_str(&body, ",\"params\":");
        sb_str(&body, params);
    }
    sb_str(&body, "}");
    sb_str(&hdr, "Content-Type: application/json\r\nAccept: application/json, text/event-stream\r\n");
    sb_str(&hdr, "MCP-Protocol-Version: ");
    sb_str(&hdr, m->version[0] ? m->version : MCP_PROTOCOL);
    sb_str(&hdr, "\r\n");
    if (m->session[0]) {
        sb_str(&hdr, "Mcp-Session-Id: ");
        sb_str(&hdr, m->session);
        sb_str(&hdr, "\r\n");
    }
    sb_str(&hdr, m->headers);
    HttpResp r;
    memset(&r, 0, sizeof(r));
    int ok = body.oom || hdr.oom ? -1 : mcp_post("POST", m->url, hdr.p, body.p, body.n, MCP_BODY_MAX, 60, &r);
    sb_free(&body);
    sb_free(&hdr);
    if (ok) {
        snprintf(m->error, sizeof(m->error), "cannot reach %.140s (0x%08X)", m->url, (unsigned)r.status);
        http_resp_free(&r);
        return -1;
    }
    if (r.session[0]) snprintf(m->session, sizeof(m->session), "%s", r.session);
    int status = r.status;
    if (msg) {
        *msg = NULL;
        if (status >= 200 && status < 300 && r.body.p)
            *msg = mcp_pick_message(r.body.p, r.body.n, r.ctype, id, msg_n);
        if (status >= 300)
            snprintf(m->error, sizeof(m->error), "%s answered HTTP %d%s%.80s", method, status, r.body.n ? ": " : "",
                     r.body.p ? r.body.p : "");
        else if (!*msg)
            snprintf(m->error, sizeof(m->error), "%s: no JSON-RPC answer", method);
    }
    http_resp_free(&r);
    return status;
}

// The JSON-RPC error's message, if the answer is one
static int rpc_error(const JNode* pool, int root, char* out, size_t cap) {
    int e = json_get(pool, root, "error");
    if (e < 0) return 0;
    char msg[160];
    get_str(pool, e, "message", msg, sizeof(msg));
    snprintf(out, cap, "%s", msg[0] ? msg : "error");
    return 1;
}

static int mcp_initialize(McpServer* m) {
    m->session[0] = m->version[0] = 0;
    char* msg;
    size_t mn = 0;
    int st = rpc(m, next_id++, "initialize",
                 "{\"protocolVersion\":\"" MCP_PROTOCOL "\",\"capabilities\":{},"
                 "\"clientInfo\":{\"name\":\"Garlic LLM\",\"title\":\"Garlic LLM (PS4)\",\"version\":\"1.22\"}}",
                 &msg, &mn);
    if (st < 200 || st >= 300 || !msg) {
        free(msg);
        return -1;
    }
    int root, ok = -1;
    JNode* pool = json_parse_grow(msg, mn, 256, &root);
    if (pool && !rpc_error(pool, root, m->error, sizeof(m->error))) {
        int res = json_get(pool, root, "result");
        get_str(pool, res, "protocolVersion", m->version, sizeof(m->version));
        ok = res >= 0 ? 0 : -1;
        if (ok) snprintf(m->error, sizeof(m->error), "initialize: no result");
    }
    free(pool);
    free(msg);
    if (ok) return -1;
    rpc(m, 0, "notifications/initialized", NULL, NULL, NULL);
    return 0;
}

// The tool's name the model will see: the server's own, unless another server already has it
static void tool_name(const McpServer* m, const char* tool, char* out, size_t cap) {
    for (int i = 0; i < mcp_n_tools; i++) {
        if (!strcmp(mcp_tools[i].name, tool)) {
            snprintf(out, cap, "%s__%s", m->name, tool);
            for (char* c = out; *c; c++)
                if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '_' ||
                      *c == '-'))
                    *c = '_';
            return;
        }
    }
    snprintf(out, cap, "%s", tool);
}

static int list_tools(McpServer* m, int index) {
    char cursor[256] = "";
    for (int page = 0; page < 20; page++) {
        char params[320];
        if (cursor[0]) snprintf(params, sizeof(params), "{\"cursor\":\"%s\"}", cursor);
        else snprintf(params, sizeof(params), "{}");
        char* msg;
        size_t mn = 0;
        int st = rpc(m, next_id++, "tools/list", params, &msg, &mn);
        if (st < 200 || st >= 300 || !msg) {
            free(msg);
            return -1;
        }
        int root;
        JNode* pool = json_parse_grow(msg, mn, 1024, &root);
        if (!pool || rpc_error(pool, root, m->error, sizeof(m->error))) {
            if (!pool) snprintf(m->error, sizeof(m->error), "tools/list: not JSON");
            free(pool);
            free(msg);
            return -1;
        }
        int res = json_get(pool, root, "result"), tools = json_get(pool, res, "tools");
        for (int t = tools >= 0 && pool[tools].type == J_ARR ? pool[tools].first : -1; t >= 0 && mcp_n_tools < MCP_MAX_TOOLS;
             t = pool[t].next) {
            char own[128];
            get_str(pool, t, "name", own, sizeof(own));
            if (!own[0]) continue;
            McpTool* tl = &mcp_tools[mcp_n_tools];
            tl->server = index;
            snprintf(tl->tool, sizeof(tl->tool), "%s", own);
            tool_name(m, own, tl->name, sizeof(tl->name));
            Sb* j = &mcp_tools_json;
            sb_str(j, mcp_n_tools ? ",\n" : "");
            sb_str(j, "{\"type\":\"function\",\"function\":{\"name\":");
            sb_json_str(j, tl->name, strlen(tl->name));
            int d = json_get(pool, t, "description");
            if (d >= 0 && pool[d].type == J_STR) {
                sb_str(j, ",\"description\":");
                json_write(pool, d, j);
            }
            int schema = json_get(pool, t, "inputSchema");
            sb_str(j, ",\"parameters\":");
            if (schema >= 0 && pool[schema].type == J_OBJ) json_write(pool, schema, j);
            else sb_str(j, "{\"type\":\"object\",\"properties\":{}}");
            sb_str(j, "}}");
            mcp_n_tools++;
            m->n_tools++;
        }
        get_str(pool, res, "nextCursor", cursor, sizeof(cursor));
        free(pool);
        free(msg);
        if (!cursor[0] || strchr(cursor, '"') || strchr(cursor, '\\')) break;
    }
    return 0;
}

int mcp_connect_all(void) {
    mcp_n_tools = 0;
    sb_free(&mcp_tools_json);
    sb_init(&mcp_tools_json);
    sb_str(&mcp_tools_json, "{\"tools\":[");
    for (int i = 0; i < mcp_n_servers; i++) {
        McpServer* m = &mcp_servers[i];
        m->ok = m->n_tools = 0;
        if (!m->enabled) continue;
        m->error[0] = 0;
        if (mcp_initialize(m) == 0 && list_tools(m, i) == 0) {
            m->ok = 1;
            say("mcp: %s (%s): %d tools, protocol %s%s", m->name, m->url, m->n_tools, m->version[0] ? m->version : "?",
                m->session[0] ? ", with a session" : "");
        } else {
            say("mcp: %s (%s): %s", m->name, m->url, m->error);
        }
    }
    sb_str(&mcp_tools_json, "]}");
    return mcp_n_tools;
}

// The text of a tools/call result: its content items (text, a resource's text; an image or audio named only), or its
// structured content as JSON
static void result_text(const JNode* pool, int res, Sb* out) {
    int c = json_get(pool, res, "content");
    size_t start = out->n;
    for (int it = c >= 0 && pool[c].type == J_ARR ? pool[c].first : -1; it >= 0; it = pool[it].next) {
        char type[24];
        get_str(pool, it, "type", type, sizeof(type));
        if (out->n > start) sb_str(out, "\n");
        int t = json_get(pool, it, "text");
        if (!strcmp(type, "text") && t >= 0 && pool[t].type == J_STR) {
            json_str_sb(pool, t, out);
        } else if (!strcmp(type, "resource")) {
            int r = json_get(pool, it, "resource"), rt = json_get(pool, r, "text");
            if (rt >= 0 && pool[rt].type == J_STR) json_str_sb(pool, rt, out);
            else sb_str(out, "[a binary resource]");
        } else if (!strcmp(type, "resource_link")) {
            char uri[256];
            get_str(pool, it, "uri", uri, sizeof(uri));
            sb_str(out, "[resource: ");
            sb_str(out, uri);
            sb_str(out, "]");
        } else if (!strcmp(type, "image") || !strcmp(type, "audio")) {
            sb_str(out, !strcmp(type, "image") ? "[an image]" : "[an audio clip]");
        }
    }
    if (out->n == start) {
        int sc = json_get(pool, res, "structuredContent");
        if (sc >= 0) json_write(pool, sc, out);
    }
    if (out->n == start) sb_str(out, "(no output)");
}

int mcp_call(const char* name, const char* args_json, size_t args_n, Sb* out) {
    int t = -1;
    for (int i = 0; i < mcp_n_tools; i++)
        if (!strcmp(mcp_tools[i].name, name)) t = i;
    if (t < 0) {
        sb_str(out, "There is no tool named ");
        sb_str(out, name);
        sb_str(out, ".");
        return -1;
    }
    McpServer* m = &mcp_servers[mcp_tools[t].server];
    Sb params;
    sb_init(&params);
    sb_str(&params, "{\"name\":");
    sb_json_str(&params, mcp_tools[t].tool, strlen(mcp_tools[t].tool));
    sb_str(&params, ",\"arguments\":");
    if (args_json && args_n) sb_add(&params, args_json, args_n);
    else sb_str(&params, "{}");
    sb_str(&params, "}");
    int ret = -1;
    for (int attempt = 0; attempt < 2 && !params.oom; attempt++) {
        char* msg = NULL;
        size_t mn = 0;
        int st = rpc(m, next_id++, "tools/call", params.p, &msg, &mn);
        if (st == 404 && m->session[0] && attempt == 0) {   // (the server forgot the session: a new one, once)
            free(msg);
            say("mcp: %s: the session expired, connecting again", m->name);
            if (mcp_initialize(m) == 0) continue;
            break;
        }
        if (!msg) {
            sb_str(out, m->error);
            free(msg);
            break;
        }
        int root;
        JNode* pool = json_parse_grow(msg, mn, 1024, &root);
        char err[200];
        if (!pool) {
            sb_str(out, "The tool's answer was not valid JSON.");
        } else if (rpc_error(pool, root, err, sizeof(err))) {
            sb_str(out, err);
        } else {
            int res = json_get(pool, root, "result");
            int ie = json_get(pool, res, "isError");
            result_text(pool, res, out);
            ret = ie >= 0 && pool[ie].type == J_BOOL && pool[ie].b ? 1 : 0;
        }
        free(pool);
        free(msg);
        break;
    }
    sb_free(&params);
    return ret;
}
