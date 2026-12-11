// Host tests for the attachments (chat/attach.c), SHA-256 (chat/sha256.c), the MCP client (chat/mcp.c) and the
// vision service's client (chat/vision.c), with a stand-in for the network.
// Build and run (third_party/sdefl as for the app):
//   gcc -std=gnu99 -Wall -g -fsanitize=address,undefined -I chat tests/attach_test.c chat/attach.c chat/sha256.c
//       chat/mcp.c chat/vision.c chat/api_proto.c -o build/attach_test && build/attach_test
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "attach.h"
#include "mcp.h"
#include "sha256.h"
#include "vision.h"

#define SDEFL_IMPLEMENTATION
#include "../third_party/sdefl/sdefl.h"

static int fails, checks;
#define CHECK(c)                                                              \
    do {                                                                      \
        checks++;                                                             \
        if (!(c)) {                                                           \
            fails++;                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);               \
        }                                                                     \
    } while (0)

// (the app's log: printed by the tests)
void say(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    printf("  say: ");
    vprintf(fmt, a);
    printf("\n");
    va_end(a);
}
// (net_http.c is the console's; the tests give mcp_post their own)
int http_request(const char* method, const char* url, const char* headers, const char* body, size_t blen,
                 size_t max_body, int timeout_s, HttpResp* out) {
    (void)method, (void)url, (void)headers, (void)body, (void)blen, (void)max_body, (void)timeout_s;
    memset(out, 0, sizeof(*out));
    out->status = -1;
    return -1;
}
void http_resp_free(HttpResp* r) {
    sb_free(&r->body);
    memset(r, 0, sizeof(*r));
}

static void test_sha_b64(void) {
    uint8_t d[32];
    char hex[65];
    Sha256 s;
    sha256_init(&s);
    sha256_update(&s, "abc", 3);
    sha256_final(&s, d);
    sha256_hex(d, hex);
    CHECK(!strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    sha256_init(&s);   // (a message over one block, fed in odd pieces)
    const char* m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    for (size_t i = 0; i < strlen(m); i += 7) sha256_update(&s, m + i, strlen(m) - i < 7 ? strlen(m) - i : 7);
    sha256_final(&s, d);
    sha256_hex(d, hex);
    CHECK(!strcmp(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    Sb e;
    sb_init(&e);
    b64_encode((const uint8_t*)"Garlic!", 7, &e);
    CHECK(!strcmp(e.p, "R2FybGljIQ=="));
    uint8_t* raw;
    size_t rn;
    CHECK(b64_decode(e.p, e.n, &raw, &rn) == 0 && rn == 7 && !memcmp(raw, "Garlic!", 7));
    free(raw);
    CHECK(b64_decode("R2Fy\nbGlj", 9, &raw, &rn) == 0 && rn == 6 && !memcmp(raw, "Garlic", 6));
    free(raw);
    CHECK(b64_decode("R2F*", 4, &raw, &rn) == -1);
    sb_free(&e);
}

static void test_text_files(void) {
    Sb o;
    sb_init(&o);
    const char* py = "def f():\n    return \"<tool_call>\"  # ünïcode\n";
    CHECK(attach_file("main.py", (const uint8_t*)py, strlen(py), &o) == ATT_TEXT);
    CHECK(!strncmp(o.p, "<file name=\"main.py\">\ndef f():", 30));
    CHECK(strstr(o.p, "<tool_call>") == NULL);           // (the tag is broken...)
    CHECK(strstr(o.p, "<\xE2\x81\xA0tool_call>") != NULL);   // (...by a word joiner)
    CHECK(strstr(o.p, "ünïcode") != NULL);
    CHECK(o.n > 8 && !strcmp(o.p + o.n - 8, "\n</file>"));
    o.n = 0;
    const uint8_t bin[] = {0x7f, 'E', 'L', 'F', 0, 1, 2, 3};
    CHECK(attach_file("a.out", bin, sizeof(bin), &o) == ATT_BINARY);
    CHECK(strstr(o.p, "type=\"binary\"") && strstr(o.p, "8 bytes"));
    o.n = 0;
    const uint8_t u16[] = {0xFF, 0xFE, 'h', 0, 'i', 0, 0xAC, 0x20};   // "hi€" in UTF-16LE
    CHECK(attach_file("w.txt", u16, sizeof(u16), &o) == ATT_TEXT);
    CHECK(strstr(o.p, "hi\xE2\x82\xAC") != NULL);
    o.n = 0;
    const char* evil = "x\"><file name=\"y";   // (a name that would close the tag)
    attach_file(evil, (const uint8_t*)"a", 1, &o);
    CHECK(!strncmp(o.p, "<file name=\"x__", 15));
    o.n = 0;
    char* big = malloc(ATTACH_TEXT_MAX + 100);
    memset(big, 'a', ATTACH_TEXT_MAX + 100);
    attach_file("big.log", (const uint8_t*)big, ATTACH_TEXT_MAX + 100, &o);
    CHECK(strstr(o.p, "100 more bytes, was cut") != NULL);
    free(big);
    CHECK(attach_kind("x.png", (const uint8_t*)"\x89PNG\r\n\x1a\n....", 12) == ATT_IMAGE);
    CHECK(attach_kind("x.jpg", (const uint8_t*)"\xFF\xD8\xFF\xE0", 4) == ATT_IMAGE);
    CHECK(attach_kind("x", (const uint8_t*)"RIFF\0\0\0\0WEBPVP8 ", 16) == ATT_IMAGE);
    sb_free(&o);
}

// A PDF with one compressed content stream and one plain one
static void test_pdf(void) {
    const char* content = "BT /F1 12 Tf 72 712 Td (Hello, PS4!) Tj 0 -14 Td [(Gar) -40 (lic) -300 (LLM)] TJ ET";
    static struct sdefl sd;
    int cn = (int)strlen(content);
    uint8_t* z = malloc((size_t)sdefl_bound(cn) + 16);
    int zn = zsdeflate(&sd, z, content, cn, 5);
    Sb pdf;
    sb_init(&pdf);
    sb_str(&pdf, "%PDF-1.4\n1 0 obj << /Length ");
    sb_int(&pdf, zn);
    sb_str(&pdf, " /Filter /FlateDecode >>\nstream\n");
    sb_add(&pdf, (const char*)z, (size_t)zn);
    sb_str(&pdf, "\nendstream\nendobj\n2 0 obj << /Length 40 >>\nstream\nBT (Second \\(page\\)) Tj ET\nendstream\n"
                 "endobj\n%%EOF\n");
    Sb o;
    sb_init(&o);
    CHECK(attach_file("doc.pdf", (const uint8_t*)pdf.p, pdf.n, &o) == ATT_PDF);
    CHECK(strstr(o.p, "type=\"pdf\"") != NULL);
    CHECK(strstr(o.p, "Hello, PS4!") != NULL);
    CHECK(strstr(o.p, "Garlic LLM") != NULL);
    CHECK(strstr(o.p, "Second (page)") != NULL);
    printf("  pdf text: %s\n", o.p);
    sb_free(&o);
    sb_free(&pdf);
    free(z);
}

static void zip_put16(Sb* s, unsigned v) {
    char b[2] = {(char)v, (char)(v >> 8)};
    sb_add(s, b, 2);
}
static void zip_put32(Sb* s, unsigned v) {
    zip_put16(s, v & 0xFFFF);
    zip_put16(s, v >> 16);
}

// A zip with the given entries, deflated (as Word writes them)
static void make_zip(Sb* z, const char* const* names, const char* const* datas, int n) {
    Sb cd;
    sb_init(&cd);
    static struct sdefl sd;
    for (int i = 0; i < n; i++) {
        int dn = (int)strlen(datas[i]);
        uint8_t* c = malloc((size_t)sdefl_bound(dn) + 16);
        int cn = sdeflate(&sd, c, datas[i], dn, 5);
        unsigned off = (unsigned)z->n, nl = (unsigned)strlen(names[i]);
        zip_put32(z, 0x04034b50), zip_put16(z, 20), zip_put16(z, 0), zip_put16(z, 8), zip_put32(z, 0);
        zip_put32(z, 0), zip_put32(z, (unsigned)cn), zip_put32(z, (unsigned)dn), zip_put16(z, nl), zip_put16(z, 0);
        sb_add(z, names[i], nl);
        sb_add(z, (const char*)c, (size_t)cn);
        zip_put32(&cd, 0x02014b50), zip_put16(&cd, 20), zip_put16(&cd, 20), zip_put16(&cd, 0), zip_put16(&cd, 8);
        zip_put32(&cd, 0), zip_put32(&cd, 0), zip_put32(&cd, (unsigned)cn), zip_put32(&cd, (unsigned)dn);
        zip_put16(&cd, nl), zip_put16(&cd, 0), zip_put16(&cd, 0), zip_put16(&cd, 0), zip_put16(&cd, 0);
        zip_put32(&cd, 0), zip_put32(&cd, off);
        sb_add(&cd, names[i], nl);
        free(c);
    }
    unsigned cdo = (unsigned)z->n;
    sb_add(z, cd.p, cd.n);
    zip_put32(z, 0x06054b50), zip_put16(z, 0), zip_put16(z, 0), zip_put16(z, (unsigned)n), zip_put16(z, (unsigned)n);
    zip_put32(z, (unsigned)cd.n), zip_put32(z, cdo), zip_put16(z, 0);
    sb_free(&cd);
}

static void test_docx(void) {
    const char* names[] = {"[Content_Types].xml", "word/document.xml"};
    const char* datas[] = {"<Types/>", "<w:document><w:body><w:p><w:r><w:t>Fish &amp; chips</w:t></w:r><w:r><w:tab/>"
                                       "<w:t xml:space=\"preserve\"> for &#163;5</w:t></w:r></w:p><w:p><w:r><w:t>Line "
                                       "two</w:t></w:r></w:p></w:body></w:document>"};
    Sb z, o;
    sb_init(&z);
    sb_init(&o);
    make_zip(&z, names, datas, 2);
    CHECK(attach_file("menu.docx", (const uint8_t*)z.p, z.n, &o) == ATT_DOCX);
    CHECK(strstr(o.p, "Fish & chips\t for \xC2\xA3" "5\nLine two\n") != NULL);
    printf("  docx text: %s\n", o.p);
    z.n = 0, o.n = 0;
    const char* pn[] = {"ppt/slides/slide2.xml", "ppt/slides/slide1.xml"};
    const char* pd[] = {"<p:sld><a:p><a:r><a:t>Second</a:t></a:r></a:p></p:sld>",
                        "<p:sld><a:p><a:r><a:t>First</a:t></a:r></a:p></p:sld>"};
    make_zip(&z, pn, pd, 2);
    CHECK(attach_file("deck.pptx", (const uint8_t*)z.p, z.n, &o) == ATT_DOCX);
    CHECK(strstr(o.p, "[Slide 1]\nFirst\n\n[Slide 2]\nSecond") != NULL);
    sb_free(&z);
    sb_free(&o);
}

// ---- a stand-in network -----------------------------------------------------------------------------------------
static const char* fake_ctype;
static const char* fake_body;
static int fake_status = 200;
static char fake_seen[4096];
static char fake_hdr[1024];
static int fake_calls;

static int fake_post(const char* method, const char* url, const char* headers, const char* body, size_t blen,
                     size_t max_body, int timeout_s, HttpResp* out) {
    (void)method, (void)url, (void)max_body, (void)timeout_s;
    fake_calls++;
    snprintf(fake_seen, sizeof(fake_seen), "%.*s", (int)blen, body ? body : "");
    snprintf(fake_hdr, sizeof(fake_hdr), "%s", headers ? headers : "");
    memset(out, 0, sizeof(*out));
    sb_init(&out->body);
    out->status = fake_status;
    snprintf(out->ctype, sizeof(out->ctype), "%s", fake_ctype ? fake_ctype : "application/json");
    // the answer: the canned one, its "ID" replaced by the request's id
    const char* idp = strstr(fake_seen, "\"id\":");
    int id = idp ? atoi(idp + 5) : 0;
    char idtxt[16];
    snprintf(idtxt, sizeof(idtxt), "%d", id);
    for (const char* p = fake_body ? fake_body : ""; *p; p++) {
        if (!strncmp(p, "ID", 2)) {
            sb_str(&out->body, idtxt);
            p++;
        } else {
            sb_add(&out->body, p, 1);
        }
    }
    if (strstr(fake_seen, "\"initialize\"")) snprintf(out->session, sizeof(out->session), "sess-42");
    return 0;
}

static void test_mcp(void) {
    char err[200];
    const char* cfg = "{\"mcpServers\":{\"home\":{\"url\":\"http://192.168.1.20:8808/mcp\",\"headers\":{\"Authorization\":"
                      "\"Bearer s3cret\"}},\"files\":{\"command\":\"npx\",\"args\":[\"x\"]},\"off\":{\"url\":\"http://h/"
                      "mcp\",\"disabled\":true}}}";
    CHECK(mcp_load_config(cfg, strlen(cfg), err, sizeof(err)) == 3);
    CHECK(mcp_servers[0].enabled && !strcmp(mcp_servers[0].headers, "Authorization: Bearer s3cret\r\n"));
    CHECK(!mcp_servers[1].enabled && strstr(mcp_servers[1].error, "supergateway"));
    CHECK(!mcp_servers[2].enabled);
    CHECK(mcp_load_config("{}", 2, err, sizeof(err)) == -1);
    mcp_load_config(cfg, strlen(cfg), err, sizeof(err));

    // SSE answers: a notification first, then the answer
    const char* sse = "event: message\ndata: {\"jsonrpc\":\"2.0\",\"method\":\"notifications/progress\"}\n\n"
                      "event: message\ndata: {\"jsonrpc\":\"2.0\",\"id\":7,\"result\":{\"ok\":1}}\n\n";
    size_t mn;
    char* m = mcp_pick_message(sse, strlen(sse), "text/event-stream", 7, &mn);
    CHECK(m && strstr(m, "\"ok\":1"));
    free(m);

    mcp_post = fake_post;
    fake_ctype = "text/event-stream";
    // one canned answer serves initialize, the notification and tools/list (the parts each one reads)
    fake_body = "data: {\"jsonrpc\":\"2.0\",\"id\":ID,\"result\":{\"protocolVersion\":\"2025-06-18\",\"tools\":["
                "{\"name\":\"get_weather\",\"description\":\"Weather in a city\",\"inputSchema\":{\"type\":\"object\","
                "\"properties\":{\"city\":{\"type\":\"string\"}},\"required\":[\"city\"]}},"
                "{\"name\":\"lights\",\"inputSchema\":{\"type\":\"object\"}}]}}\n\n";
    CHECK(mcp_connect_all() == 2);
    CHECK(mcp_servers[0].ok && !strcmp(mcp_servers[0].session, "sess-42"));
    CHECK(strstr(fake_hdr, "Mcp-Session-Id: sess-42") && strstr(fake_hdr, "Authorization: Bearer s3cret"));
    CHECK(strstr(mcp_tools_json.p, "\"name\":\"get_weather\",\"description\":\"Weather in a city\"") != NULL);
    CHECK(strstr(mcp_tools_json.p, "\"required\":[\"city\"]") != NULL);
    int root;
    JNode* pool = json_parse_grow(mcp_tools_json.p, mcp_tools_json.n, 64, &root);
    CHECK(pool != NULL);   // (valid JSON)
    // the console's chat reads a reply's call against these tools as the API does (tools.inc)
    ChatRequest req;
    memset(&req, 0, sizeof(req));
    req.root = root, req.tools = json_get(pool, root, "tools"), req.n_tools = pool[req.tools].count;
    req.tool_choice = TOOL_AUTO, req.parallel_tool_calls = 1, req.messages = -1;
    CHECK(req.n_tools == 2);
    Sb sys;
    sb_init(&sys);
    api_system_tools(pool, &req, "Be brief.", &sys);
    CHECK(strstr(sys.p, "<tools>\n{\"type\": \"function\"") && strstr(sys.p, "Be brief."));
    const char* reply = "<tool_call>\n<function=get_weather>\n<parameter=city>\nLondon\n</parameter>\n</function>\n</tool_call>";
    ApiToolCall calls[4];
    int nc = api_parse_tool_calls(pool, &req, reply, strlen(reply), NULL, calls, 4);
    CHECK(nc == 1 && !strcmp(calls[0].name, "get_weather") && !strcmp(calls[0].arguments.p, "{\"city\":\"London\"}"));
    if (nc > 0) api_free_tool_calls(calls, nc);
    sb_free(&sys);
    free(pool);

    fake_ctype = "application/json";
    fake_body = "{\"jsonrpc\":\"2.0\",\"id\":ID,\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"Sunny, 21\\u00b0C\"}],"
                "\"isError\":false}}";
    Sb out;
    sb_init(&out);
    CHECK(mcp_call("get_weather", "{\"city\":\"London\"}", 17, &out) == 0);
    CHECK(!strcmp(out.p, "Sunny, 21\xC2\xB0" "C"));
    CHECK(strstr(fake_seen, "\"name\":\"get_weather\",\"arguments\":{\"city\":\"London\"}") != NULL);
    out.n = 0;
    fake_body = "{\"jsonrpc\":\"2.0\",\"id\":ID,\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"no such city\"}],"
                "\"isError\":true}}";
    CHECK(mcp_call("get_weather", "{}", 2, &out) == 1 && !strcmp(out.p, "no such city"));
    out.n = 0;
    CHECK(mcp_call("nope", "{}", 2, &out) == -1);
    out.n = 0;
    fake_body = "{\"jsonrpc\":\"2.0\",\"id\":ID,\"error\":{\"code\":-32602,\"message\":\"bad arguments\"}}";
    CHECK(mcp_call("lights", NULL, 0, &out) == -1 && !strcmp(out.p, "bad arguments"));
    sb_free(&out);
}

static void test_vision_and_parts(void) {
    char err[200];
    const char* cfg = "{\"url\":\"http://pi:11434/v1/\",\"model\":\"qwen2.5vl:7b\"}";
    CHECK(vision_load(cfg, strlen(cfg), err, sizeof(err)) == 0);
    CHECK(!strcmp(vision_cfg.url, "http://pi:11434/v1/chat/completions"));
    fake_ctype = "application/json";
    fake_body = "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"<think>hm</think>A cat on a PS4.\"}}]}";
    attach_vision = vision_describe;
    attach_install();
    const char* req = "{\"messages\":[{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\"What is this?\"},"
                      "{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/png;base64,iVBORw0KGgo=\"}},"
                      "{\"type\":\"file\",\"file\":{\"filename\":\"notes.md\",\"file_data\":\"data:text/markdown;base64,"
                      "IyBIZWxsbw==\"}}]}]}";
    int root;
    JNode* pool = json_parse_grow(req, strlen(req), 64, &root);
    int msgs = json_get(pool, root, "messages");
    char role[16];
    Sb o;
    sb_init(&o);
    int calls0 = fake_calls;
    CHECK(api_message(pool, pool[msgs].first, role, sizeof(role), &o) == 0);
    printf("  message: %s\n", o.p);
    CHECK(strstr(o.p, "What is this?\n\n<file name=\"image\" type=\"image\">") != NULL);
    CHECK(strstr(o.p, "A cat on a PS4.") != NULL && strstr(o.p, "<think>") == NULL);
    CHECK(strstr(o.p, "</file>\n\n<file name=\"notes.md\">\n# Hello\n</file>") != NULL);
    CHECK(strstr(fake_seen, "\"model\":\"qwen2.5vl:7b\"") && strstr(fake_seen, "data:image/png;base64,iVBORw0KGgo="));
    o.n = 0;
    CHECK(api_message(pool, pool[msgs].first, role, sizeof(role), &o) == 0);   // (read again: from the cache)
    CHECK(fake_calls == calls0 + 1);
    sb_free(&o);
    free(pool);
}

int main(void) {
    test_sha_b64();
    test_text_files();
    test_pdf();
    test_docx();
    test_mcp();
    test_vision_and_parts();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
