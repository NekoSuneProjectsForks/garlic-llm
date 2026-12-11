// The vision service (vision.h): one chat.completions request per image.
#include "vision.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mcp.h"   // mcp_post: the same transport (tests replace it)
#include "ui.h"    // say

VisionConfig vision_cfg;
int vision_ready;

#define VISION_PROMPT                                                                                              \
    "Describe this image for someone who cannot see it, so that they can answer questions about it. Transcribe "   \
    "every piece of text in it exactly (code, messages, numbers, labels), keeping its layout where it matters. "    \
    "Then describe what it shows: the scene, people, objects, colours, charts and their values, user interface "    \
    "elements. Be precise and complete; do not guess what you cannot see."

static void get_str(const JNode* pool, int obj, const char* key, char* out, size_t cap) {
    int v = json_get(pool, obj, key);
    if (v < 0 || pool[v].type != J_STR) return;
    Sb s;
    sb_init(&s);
    json_str_sb(pool, v, &s);
    if (s.p) snprintf(out, cap, "%s", s.p);
    sb_free(&s);
}

int vision_load(const char* json, size_t n, char* err, size_t errn) {
    memset(&vision_cfg, 0, sizeof(vision_cfg));
    vision_ready = 0;
    snprintf(vision_cfg.prompt, sizeof(vision_cfg.prompt), "%s", VISION_PROMPT);
    vision_cfg.max_tokens = 1024;
    int root;
    JNode* pool = json_parse_grow(json, n, 64, &root);
    if (!pool || pool[root].type != J_OBJ) {
        free(pool);
        snprintf(err, errn, "%s is not a JSON object", VISION_CONFIG);
        return -1;
    }
    get_str(pool, root, "url", vision_cfg.url, sizeof(vision_cfg.url));
    get_str(pool, root, "model", vision_cfg.model, sizeof(vision_cfg.model));
    get_str(pool, root, "api_key", vision_cfg.key, sizeof(vision_cfg.key));
    if (!vision_cfg.key[0]) get_str(pool, root, "key", vision_cfg.key, sizeof(vision_cfg.key));
    get_str(pool, root, "prompt", vision_cfg.prompt, sizeof(vision_cfg.prompt));
    int mt = json_get(pool, root, "max_tokens");
    if (mt >= 0 && pool[mt].type == J_NUM && pool[mt].num >= 64) vision_cfg.max_tokens = (int)pool[mt].num;
    free(pool);
    size_t ul = strlen(vision_cfg.url);
    while (ul && vision_cfg.url[ul - 1] == '/') vision_cfg.url[--ul] = 0;
    if (ul && !strstr(vision_cfg.url, "/chat/completions"))   // (a base URL, as clients take it: ".../v1")
        snprintf(vision_cfg.url + ul, sizeof(vision_cfg.url) - ul, "%s", "/chat/completions");
    if (!vision_cfg.url[0]) {
        snprintf(err, errn, "%s has no \"url\"", VISION_CONFIG);
        return -1;
    }
    vision_ready = 1;
    return 0;
}

void vision_body(const char* url, size_t n, Sb* body) {
    sb_str(body, "{\"model\":");
    sb_json_str(body, vision_cfg.model, strlen(vision_cfg.model));
    sb_str(body, ",\"max_tokens\":");
    sb_int(body, vision_cfg.max_tokens);
    sb_str(body, ",\"temperature\":0.2,\"stream\":false,\"messages\":[{\"role\":\"user\",\"content\":[{\"type\":\"text\","
                 "\"text\":");
    sb_json_str(body, vision_cfg.prompt, strlen(vision_cfg.prompt));
    sb_str(body, "},{\"type\":\"image_url\",\"image_url\":{\"url\":");
    sb_json_str(body, url, n);
    sb_str(body, "}}]}]}");
}

int vision_describe(const char* url, size_t n, const char* name, Sb* out) {
    if (!vision_ready) {
        sb_str(out, "no vision service is set up");
        return -1;
    }
    Sb body, hdr;
    sb_init(&body);
    sb_init(&hdr);
    vision_body(url, n, &body);
    sb_str(&hdr, "Content-Type: application/json\r\n");
    if (vision_cfg.key[0]) {
        sb_str(&hdr, "Authorization: Bearer ");
        sb_str(&hdr, vision_cfg.key);
        sb_str(&hdr, "\r\n");
    }
    HttpResp r;
    memset(&r, 0, sizeof(r));
    int ret = -1;
    if (body.oom || hdr.oom) {
        sb_str(out, "out of memory");
        goto done;
    }
    say("vision: %s (%zu bytes) to %s, model %s", name ? name : "image", n, vision_cfg.url,
        vision_cfg.model[0] ? vision_cfg.model : "(default)");
    if (mcp_post("POST", vision_cfg.url, hdr.p, body.p, body.n, 1 << 20, 180, &r)) {
        sb_str(out, "the vision service could not be reached");
        goto done;
    }
    int root;
    JNode* pool = r.body.p ? json_parse_grow(r.body.p, r.body.n, 256, &root) : NULL;
    if (r.status != 200 || !pool) {
        char m[200];
        snprintf(m, sizeof(m), "the vision service answered HTTP %d", r.status);
        sb_str(out, m);
        int e = pool ? json_get(pool, root, "error") : -1;
        char msg[160] = "";
        if (e >= 0) get_str(pool, e, "message", msg, sizeof(msg));
        if (msg[0]) {
            sb_str(out, ": ");
            sb_str(out, msg);
        }
        free(pool);
        goto done;
    }
    int ch = json_get(pool, root, "choices");
    int c0 = ch >= 0 && pool[ch].type == J_ARR ? pool[ch].first : -1;
    int msg = json_get(pool, c0, "message"), content = json_get(pool, msg, "content");
    if (content >= 0 && pool[content].type == J_STR) {
        json_str_sb(pool, content, out);
        api_drop_think(out, NULL);   // (a reasoning model's <think> block is not part of the description)
        api_trim(out);
        ret = out->n ? 0 : -1;
        say("vision: %zu bytes of description", out->n);
    } else {
        sb_str(out, "the vision service's answer had no text");
    }
    free(pool);
done:
    http_resp_free(&r);
    sb_free(&body);
    sb_free(&hdr);
    return ret;
}
