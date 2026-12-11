// Tools for the chat on the console: the MCP servers' tools (mcp.h) and the vision service (vision.h). Included by
// main.c before the conversation code.
//
// The tools go into the system prompt in Qwen3.5's own form (api_system_tools, as the API writes a client's tools),
// so their text is read once and its state kept like the instructions'. When a reply calls tools (<tool_call>, special
// tokens the screen does not show), the calls are run when the reply ends, each one shown as a note, and their results
// go back to the model as the next user turn (<tool_response>), as Qwen's chat template writes them; the model then
// goes on answering. Up to TOOL_ROUNDS rounds per question.
//
// The servers are connected by a thread of their own at start-up (a server that does not answer takes up to a
// minute): the chat works meanwhile, without tools, and gets them with its next conversation once they are listed.
#include <sys/stat.h>

#include "attach.h"
#include "mcp.h"
#include "net_http.h"
#include "vision.h"

#define TOOL_CALL (IM_START + 13)        // <tool_call>     (the same as api_run.inc's)
#define TOOL_CALL_END (IM_START + 14)    // </tool_call>
#define TOOL_ROUNDS 8                    // tool rounds after one question at most
#define TOOL_SHOWN 280                   // bytes of a tool's result shown in its note

static int api_encode_text(uint32_t* ids, int n, int max, const char* text);   // (api_run.inc)
static void start_turn_ex(const char* model_text, const char* shown, int tool_turn);

static volatile int tools_state;     // 0: not started, 1: connecting, 2: done
static int tools_round;              // tool rounds since the user's question
static int tools_in_call;            // inside a <tool_call> of the reply being written
static Sb tools_reply;               // the reply's calls, as text (api_parse_tool_calls reads them)
static JNode* tools_pool;            // mcp_tools_json parsed, for api_system_tools / api_parse_tool_calls
static ChatRequest tools_req;
static OrbisPthread tools_th;
static char tools_note[256];         // a line for Settings: what the last connection did
static OrbisPthreadMutex tools_mu;   // the MCP servers are used by the main loop, the API's thread and the start-up's

#define TOOLS_SETTINGS "/data/garlic/tools.txt"   // "mcp 0|1" and "insecure 0|1" lines

static void tools_settings_save(void) {
    char s[64];
    int n = snprintf(s, sizeof(s), "mcp %d\ninsecure %d\n", mcp_enabled, http_insecure);
    mkdir("/data/garlic", 0777);
    int f = open(TOOLS_SETTINGS, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (f >= 0) {
        if (write(f, s, (size_t)n) != n) say("tools: %s not written whole", TOOLS_SETTINGS);
        close(f);
    }
}

static void tools_settings_load(void) {
    size_t n = 0;
    char* s = (char*)read_all(TOOLS_SETTINGS, &n);
    if (!s) return;
    char b[128] = {0};
    memcpy(b, s, n < sizeof(b) - 1 ? n : sizeof(b) - 1);
    free(s);
    int a;
    char* l = strstr(b, "mcp ");
    if (l && sscanf(l, "mcp %d", &a) == 1) mcp_enabled = a != 0;
    l = strstr(b, "insecure ");
    if (l && sscanf(l, "insecure %d", &a) == 1) http_insecure = a != 0;
}

// Whether the chat's prompt has the tools now
static int tools_active(void) {
    return mcp_enabled && tools_state == 2 && mcp_n_tools > 0 && tools_pool && tools_req.n_tools > 0 && eng.qwen35;
}

// The configuration files read again and the servers connected (the thread's work, or Settings' "Connect again")
static void tools_connect(void) {
    char err[200];
    size_t n = 0;
    free(tools_pool);
    tools_pool = NULL;
    memset(&tools_req, 0, sizeof(tools_req));
    char* cfg = (char*)read_all(MCP_CONFIG, &n);
    if (!cfg) {
        mcp_reset();
        snprintf(tools_note, sizeof(tools_note), "No MCP servers: put them in %s", MCP_CONFIG);
        say("tools: no %s", MCP_CONFIG);
        return;
    }
    int ns = mcp_load_config(cfg, n, err, sizeof(err));
    free(cfg);
    if (ns < 0) {
        snprintf(tools_note, sizeof(tools_note), "%s", err);
        say("tools: %s", err);
        return;
    }
    int nt = mcp_connect_all();
    int up = 0;
    for (int i = 0; i < mcp_n_servers; i++) up += mcp_servers[i].ok;
    snprintf(tools_note, sizeof(tools_note), "%d of %d MCP servers connected, %d tools", up, mcp_n_servers, nt);
    say("tools: %s", tools_note);
    if (nt > 0 && !mcp_tools_json.oom) {
        int root;
        tools_pool = json_parse_grow(mcp_tools_json.p, mcp_tools_json.n, 1024, &root);
        if (tools_pool) {
            tools_req.root = root;
            tools_req.tools = json_get(tools_pool, root, "tools");
            tools_req.n_tools = tools_req.tools >= 0 ? tools_pool[tools_req.tools].count : 0;
            tools_req.tool_choice = TOOL_AUTO;
            tools_req.parallel_tool_calls = 1;
            tools_req.messages = -1;
        }
    }
}

static void tools_vision_load(void) {
    size_t n = 0;
    char err[200];
    char* cfg = (char*)read_all(VISION_CONFIG, &n);
    attach_vision = NULL;
    if (!cfg) {
        say("tools: no vision service (%s)", VISION_CONFIG);
        return;
    }
    if (vision_load(cfg, n, err, sizeof(err)) == 0) {
        attach_vision = vision_describe;
        say("tools: vision service %s, model %s", vision_cfg.url, vision_cfg.model[0] ? vision_cfg.model : "(default)");
    } else {
        say("tools: %s", err);
    }
    free(cfg);
}

static void* tools_main(void* arg) {
    (void)arg;
    scePthreadMutexLock(&tools_mu);
    tools_connect();
    scePthreadMutexUnlock(&tools_mu);
    __sync_synchronize();
    tools_state = 2;
    return NULL;
}

// Start-up: the settings, the vision service and (on a thread) the MCP servers
static int tools_api(const char* method, const char* path, const char* body, size_t n, Sb* out);

static void tools_boot(void) {
    scePthreadMutexInit(&tools_mu, NULL, "garlic_mcp");
    api_garlic_hook = tools_api;
    tools_settings_load();
    attach_install();
    tools_vision_load();
    size_t n = 0;
    char* cfg = (char*)read_all(MCP_CONFIG, &n);
    free(cfg);
    if (!cfg) {   // (nothing to connect: no thread, no network)
        snprintf(tools_note, sizeof(tools_note), "No MCP servers: put them in %s", MCP_CONFIG);
        tools_state = 2;
        return;
    }
    tools_state = 1;
    if (scePthreadCreate(&tools_th, NULL, tools_main, NULL, "garlic_mcp")) {
        say("tools: no thread; connecting now");
        tools_main(NULL);
    }
}

// The system message with the tools (and the instructions after them) for system_ids
static void tools_system(const char* own, Sb* out) { api_system_tools(tools_pool, &tools_req, own, out); }

// A token of the reply: 1 if it belongs to a tool call (kept apart, not shown), 0 if it is the reply's text
static int tools_token(uint32_t token, const uint8_t* bytes, int nb) {
    if (!tools_active()) return 0;
    if (token == TOOL_CALL) {
        tools_in_call = 1;
        sb_str(&tools_reply, "<tool_call>");
        return 1;
    }
    if (token == TOOL_CALL_END) {
        tools_in_call = 0;
        sb_str(&tools_reply, "</tool_call>");
        return 1;
    }
    if (tools_in_call && nb > 0) sb_add(&tools_reply, (const char*)bytes, (size_t)nb);
    return tools_in_call;
}

static void note_add(const char* s) {
    Msg* m = msg_new(MSG_NOTE);
    if (m) msg_append(m, s, strlen(s));
}

// After a reply: its tool calls run, and the model goes on with their results. Returns 1 if a new turn started.
static int tools_after_reply(int ended_by_model) {
    tools_in_call = 0;
    if (!tools_reply.n) return 0;
    ApiToolCall calls[API_MAX_TOOL_CALLS];
    int nc = api_parse_tool_calls(tools_pool, &tools_req, tools_reply.p, tools_reply.n, NULL, calls, API_MAX_TOOL_CALLS);
    tools_reply.n = 0;
    if (nc <= 0 || !ended_by_model) {
        api_free_tool_calls(calls, nc > 0 ? nc : 0);
        return 0;
    }
    if (++tools_round > TOOL_ROUNDS) {
        note_add("Tools: too many rounds for one question; stopped here.");
        api_free_tool_calls(calls, nc);
        return 0;
    }
    Sb results;
    sb_init(&results);
    for (int i = 0; i < nc; i++) {
        char line[512];
        snprintf(line, sizeof(line), "\xF0\x9F\x94\xA7 %s %.300s", calls[i].name,
                 calls[i].arguments.p ? calls[i].arguments.p : "{}");
        note_add(line);
        show_chat();
        Sb out;
        sb_init(&out);
        double t0 = now();
        scePthreadMutexLock(&tools_mu);
        int r = mcp_call(calls[i].name, calls[i].arguments.p, calls[i].arguments.n, &out);
        scePthreadMutexUnlock(&tools_mu);
        say("tools: %s -> %s, %zu bytes in %.1f s", calls[i].name, r == 0 ? "ok" : r == 1 ? "tool error" : "failed",
            out.n, now() - t0);
        snprintf(line, sizeof(line), "%s %.*s%s", r == 0 ? "\xE2\x86\xB3" : "\xE2\x9A\xA0", TOOL_SHOWN,
                 out.p ? out.p : "", out.n > TOOL_SHOWN ? "\xE2\x80\xA6" : "");
        note_add(line);
        show_chat();
        sb_str(&results, "\n<tool_response>\n");
        if (r < 0) sb_str(&results, "Error: ");
        attach_safe_text(&results, out.p ? out.p : "", out.n);   // (a result that holds the tags stays inside)
        sb_str(&results, "\n</tool_response>");
        sb_free(&out);
    }
    api_free_tool_calls(calls, nc);
    if (results.oom) {
        sb_free(&results);
        return 0;
    }
    start_turn_ex(results.p, NULL, 1);
    sb_free(&results);
    return 1;
}

// The API's /garlic/mcp/ endpoints (api.h api_garlic_hook), on the API server's thread: the web chat (and any client)
// lists the console's MCP tools and has them run here, so a browser needs no route to the MCP servers.
//   GET  /garlic/mcp/tools  {"tools":[OpenAI's tools]}  (empty while connecting, or with the tools off in Settings)
//   POST /garlic/mcp/call   {"name":"...","arguments":{...} or "{...}"}  ->  {"content":"...","is_error":false}
static int tools_api(const char* method, const char* path, const char* body, size_t n, Sb* out) {
    if (!strcmp(method, "GET") && !strcmp(path, "/garlic/mcp/tools")) {
        scePthreadMutexLock(&tools_mu);
        if (mcp_enabled && tools_state == 2 && mcp_n_tools > 0 && mcp_tools_json.p) sb_add(out, mcp_tools_json.p, mcp_tools_json.n);
        else sb_str(out, "{\"tools\":[]}");
        scePthreadMutexUnlock(&tools_mu);
        return 200;
    }
    if (!strcmp(method, "POST") && !strcmp(path, "/garlic/mcp/call")) {
        int root;
        JNode* pool = body && n ? json_parse_grow(body, n, 256, &root) : NULL;
        int nm = pool ? json_get(pool, root, "name") : -1, args = pool ? json_get(pool, root, "arguments") : -1;
        if (nm < 0 || pool[nm].type != J_STR) {
            free(pool);
            api_json_error(out, "The body needs \"name\" (and \"arguments\").", "invalid_request_error", NULL);
            return 400;
        }
        Sb name, a, res;
        sb_init(&name), sb_init(&a), sb_init(&res);
        json_str_sb(pool, nm, &name);
        if (args >= 0 && pool[args].type == J_STR) json_str_sb(pool, args, &a);   // (as OpenAI's tool_calls give them)
        else if (args >= 0 && pool[args].type == J_OBJ) json_write(pool, args, &a);
        free(pool);
        int r = -1;
        if (!mcp_enabled || tools_state != 2) {
            sb_str(&res, "The console's MCP tools are off or still connecting.");
        } else {
            scePthreadMutexLock(&tools_mu);
            r = mcp_call(name.p ? name.p : "", a.p, a.n, &res);
            scePthreadMutexUnlock(&tools_mu);
        }
        say("api: MCP tool %s for a client: %s", name.p ? name.p : "?", r == 0 ? "ok" : r == 1 ? "tool error" : "failed");
        sb_str(out, "{\"content\":");
        sb_json_str(out, res.p ? res.p : "", res.n);
        sb_str(out, r == 0 ? ",\"is_error\":false}" : ",\"is_error\":true}");
        sb_free(&name), sb_free(&a), sb_free(&res);
        return 200;
    }
    return 0;
}
