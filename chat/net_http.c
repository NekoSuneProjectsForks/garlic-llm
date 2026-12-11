// HTTP and HTTPS client (net_http.h) on libSceHttp, as the SDK's samples and homebrew stores use it: one network
// pool, one SSL context, one HTTP context and one template, made the first time. Redirects (GitHub's release files go
// to another host) are followed by the library itself.
#include "net_http.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <stdbool.h>
#include <orbis/Http.h>
#include <orbis/Net.h>
#include <orbis/Ssl.h>
#include <orbis/Sysmodule.h>
#include <orbis/libkernel.h>

#include "ui.h"   // say

#define HTTP_UA "GarlicLLM (PlayStation 4)"   // (GitHub's API refuses requests without one)
#define HTTP_RESPONSE_HEADER_MAX (32 * 1024)   // GitHub's release redirects exceed the library's default limit

// HTTPS options (Sony's SCE_HTTPS_FLAG_*): turned off together when http_insecure is 1
#define HTTPS_SERVER_VERIFY 0x01
#define HTTPS_CN_CHECK 0x04
#define HTTPS_NOT_AFTER_CHECK 0x08
#define HTTPS_NOT_BEFORE_CHECK 0x10
#define HTTPS_KNOWN_CA_CHECK 0x20
#define HTTPS_ALL_CHECKS (HTTPS_SERVER_VERIFY | HTTPS_CN_CHECK | HTTPS_NOT_AFTER_CHECK | HTTPS_NOT_BEFORE_CHECK | \
                          HTTPS_KNOWN_CA_CHECK)

int http_insecure;
static int ready = -1;   // -1 not tried, 0 ready, 1 failed
static int ctx_http, tmpl_secure, tmpl_insecure;
static OrbisPthreadMutex mu;

int http_init(void) {
    if (ready >= 0) return ready ? -1 : 0;
    ready = 1;
    static const uint32_t mods[] = {ORBIS_SYSMODULE_INTERNAL_NET, ORBIS_SYSMODULE_INTERNAL_SSL,
                                    ORBIS_SYSMODULE_INTERNAL_HTTP};
    for (int i = 0; i < 3; i++) {
        int r = (int)sceSysmoduleLoadModuleInternal(mods[i]);
        if (r < 0) {
            say("http: system module 0x%08X did not load (0x%08X)", (unsigned)mods[i], (unsigned)r);
            return -1;
        }
    }
    sceNetInit();   // (also done by the API: a second call is harmless)
    int net = sceNetPoolCreate("garlic_http", 64 * 1024, 0);
    if (net < 0) {
        say("http: sceNetPoolCreate 0x%08X", (unsigned)net);
        return -1;
    }
    int ssl = sceSslInit(384 * 1024);
    if (ssl < 0) {
        say("http: sceSslInit 0x%08X", (unsigned)ssl);
        return -1;
    }
    ctx_http = sceHttpInit(net, ssl, 512 * 1024);
    if (ctx_http < 0) {
        say("http: sceHttpInit 0x%08X", (unsigned)ctx_http);
        return -1;
    }
    tmpl_secure = sceHttpCreateTemplate(ctx_http, HTTP_UA, ORBIS_HTTP_VERSION_1_1, 1);
    tmpl_insecure = sceHttpCreateTemplate(ctx_http, HTTP_UA, ORBIS_HTTP_VERSION_1_1, 1);
    if (tmpl_secure < 0 || tmpl_insecure < 0) {
        say("http: sceHttpCreateTemplate 0x%08X 0x%08X", (unsigned)tmpl_secure, (unsigned)tmpl_insecure);
        return -1;
    }
    sceHttpSetResponseHeaderMaxSize(tmpl_secure, HTTP_RESPONSE_HEADER_MAX);
    sceHttpSetResponseHeaderMaxSize(tmpl_insecure, HTTP_RESPONSE_HEADER_MAX);
    sceHttpsDisableOption(tmpl_insecure, HTTPS_ALL_CHECKS);
    scePthreadMutexInit(&mu, NULL, "garlic_http");
    ready = 0;
    say("http: ready (%s)", HTTP_UA);
    return 0;
}

void http_resp_free(HttpResp* r) {
    sb_free(&r->body);
    memset(r, 0, sizeof(*r));
}

// The value of a response header (case-insensitive name) into out, "" if absent
static void header_value(const char* hdr, size_t n, const char* name, char* out, size_t cap) {
    out[0] = 0;
    size_t k = strlen(name);
    const char* end = hdr + n;
    for (const char* l = hdr; l && l < end;) {
        const char* e = memchr(l, '\n', (size_t)(end - l));
        const char* le = e ? e : end;
        if ((size_t)(le - l) > k && l[k] == ':' && !strncasecmp(l, name, k)) {
            const char* v = l + k + 1;
            while (v < le && (*v == ' ' || *v == '\t')) v++;
            const char* ve = le;
            while (ve > v && (ve[-1] == '\r' || ve[-1] == ' ')) ve--;
            size_t m = (size_t)(ve - v) < cap - 1 ? (size_t)(ve - v) : cap - 1;
            memcpy(out, v, m);
            out[m] = 0;
            return;
        }
        l = e ? e + 1 : NULL;
    }
}

// Adds each "Name: value\r\n" line of headers to the request
static void add_headers(int req, const char* headers) {
    for (const char* l = headers; l && *l;) {
        const char* e = strstr(l, "\r\n");
        size_t len = e ? (size_t)(e - l) : strlen(l);
        const char* colon = memchr(l, ':', len);
        if (colon && colon > l) {
            char name[96], value[1024];
            size_t nn = (size_t)(colon - l) < sizeof(name) - 1 ? (size_t)(colon - l) : sizeof(name) - 1;
            memcpy(name, l, nn);
            name[nn] = 0;
            const char* v = colon + 1;
            while (v < l + len && *v == ' ') v++;
            size_t vn = (size_t)(l + len - v) < sizeof(value) - 1 ? (size_t)(l + len - v) : sizeof(value) - 1;
            memcpy(value, v, vn);
            value[vn] = 0;
            sceHttpAddRequestHeader(req, name, value, 0);   // (0: overwrite)
        }
        l = e ? e + 2 : NULL;
    }
}

// A connection and a request for url; *conn and *req are -1 when it fails
static int open_req(const char* method, const char* url, uint64_t blen, int timeout_s, int* conn, int* req) {
    *conn = *req = -1;
    int tmpl = http_insecure ? tmpl_insecure : tmpl_secure;
    sceHttpSetConnectTimeOut(tmpl, (uint32_t)timeout_s * 1000000u);
    sceHttpSetSendTimeOut(tmpl, (uint32_t)timeout_s * 1000000u);
    sceHttpSetResolveTimeOut(tmpl, (uint32_t)timeout_s * 1000000u);
    sceHttpSetRecvTimeOut(tmpl, (uint32_t)timeout_s * 1000000u);
    *conn = sceHttpCreateConnectionWithURL(tmpl, url, 1);
    if (*conn < 0) return *conn;
    int m = !strcmp(method, "POST") ? ORBIS_METHOD_POST : !strcmp(method, "DELETE") ? ORBIS_METHOD_DELETE
            : !strcmp(method, "HEAD") ? ORBIS_METHOD_HEAD : ORBIS_METHOD_GET;
    *req = sceHttpCreateRequestWithURL(*conn, m, url, blen);
    return *req < 0 ? *req : 0;
}

static void close_req(int conn, int req) {
    if (req >= 0) sceHttpDeleteRequest(req);
    if (conn >= 0) sceHttpDeleteConnection(conn);
}

int http_request(const char* method, const char* url, const char* headers, const char* body, size_t blen,
                 size_t max_body, int timeout_s, HttpResp* out) {
    memset(out, 0, sizeof(*out));
    sb_init(&out->body);
    if (http_init()) {
        out->status = -1;
        return -1;
    }
    scePthreadMutexLock(&mu);
    int conn, req, r = open_req(method, url, body ? blen : 0, timeout_s, &conn, &req);
    if (r >= 0) {
        add_headers(req, headers);
        r = sceHttpSendRequest(req, body, body ? blen : 0);
    }
    if (r >= 0) r = sceHttpGetStatusCode(req, &out->status);
    if (r >= 0) {
        char* hdr = NULL;
        size_t hn = 0;
        if (sceHttpGetAllResponseHeaders(req, &hdr, &hn) >= 0 && hdr) {
            header_value(hdr, hn, "Content-Type", out->ctype, sizeof(out->ctype));
            header_value(hdr, hn, "Mcp-Session-Id", out->session, sizeof(out->session));
        }
        static char buf[64 * 1024];
        for (;;) {
            int n = sceHttpReadData(req, buf, sizeof(buf));
            if (n < 0) {
                r = n;
                break;
            }
            if (n == 0) break;
            size_t room = max_body > out->body.n ? max_body - out->body.n : 0;
            if ((size_t)n > room) out->body_cut = 1;
            sb_add(&out->body, buf, (size_t)n < room ? (size_t)n : room);
            if (out->body_cut) break;
        }
    }
    close_req(conn, req);
    scePthreadMutexUnlock(&mu);
    if (r < 0) {
        say("http: %s %.200s failed (0x%08X)%s", method, url, (unsigned)r,
            ((unsigned)r & 0xFFFFF000u) == 0x80435000u && !http_insecure ? " (an HTTPS error? Settings can turn the certificate check off)"
                                                         : "");
        out->status = r;
        return -1;
    }
    if (!out->body.p) sb_add(&out->body, "", 0);
    return 0;
}

int http_download(const char* url, const char* path, uint64_t from, HttpProgress progress, void* user, char* err,
                  size_t errn) {
    err[0] = 0;
    if (http_init()) {
        snprintf(err, errn, "the network library did not start");
        return -1;
    }
    scePthreadMutexLock(&mu);
    int conn, req, r = open_req("GET", url, 0, 60, &conn, &req), status = 0, ret = -1, fd = -1;
    uint64_t have = from, total = 0;
    if (r >= 0 && from) {
        char range[64];
        snprintf(range, sizeof(range), "bytes=%llu-", (unsigned long long)from);
        sceHttpAddRequestHeader(req, "Range", range, 0);
    }
    if (r >= 0) r = sceHttpSendRequest(req, NULL, 0);
    if (r >= 0) r = sceHttpGetStatusCode(req, &status);
    if (r < 0) {
        snprintf(err, errn, "request failed (0x%08X)", (unsigned)r);
        goto done;
    }
    if (status != 200 && status != 206) {
        snprintf(err, errn, "the server answered %d", status);
        goto done;
    }
    if (status == 206) {
        // Never append a different range to an existing part: it would only fail the checksum much later.
        char* hdr = NULL;
        size_t hn = 0;
        char range[128] = "";
        unsigned long long start = 0, end = 0, size = 0;
        if (sceHttpGetAllResponseHeaders(req, &hdr, &hn) >= 0 && hdr)
            header_value(hdr, hn, "Content-Range", range, sizeof(range));
        if (sscanf(range, "bytes %llu-%llu/%llu", &start, &end, &size) != 3 ||
            start != from || end < start || end >= size) {
            snprintf(err, errn, "server returned an invalid resume range (%.100s); partial file kept", range);
            goto done;
        }
        total = size;
    }
    if (status == 200) {
        if (from) say("http: server ignored resume at %llu bytes; restarting %.200s", (unsigned long long)from, url);
        have = 0;   // (the server sends the whole file: it starts again)
    }
    {
        int res = 0;
        size_t len = 0;
        if (!total && sceHttpGetResponseContentLength(req, &res, &len) >= 0 && res == ORBIS_HTTP_CONTENTLEN_EXIST)
            total = have + len;
    }
    fd = open(path, O_WRONLY | O_CREAT, 0666);
    if (fd < 0 || ftruncate(fd, (off_t)have) || lseek(fd, (off_t)have, SEEK_SET) < 0) {
        snprintf(err, errn, "cannot write %s", path);
        goto done;
    }
    static char buf[256 * 1024];
    size_t fill = 0;
    if (progress && progress(user, have, total)) {
        ret = 1;
        goto done;
    }
    for (;;) {
        int n = sceHttpReadData(req, buf + fill, (uint32_t)(sizeof(buf) - fill));
        if (n < 0) {
            snprintf(err, errn, "the download broke off (0x%08X)", (unsigned)n);
            break;
        }
        fill += (size_t)n;
        if (fill == sizeof(buf) || (n == 0 && fill)) {
            if (write(fd, buf, fill) != (ssize_t)fill) {
                snprintf(err, errn, "the disk is full, or %s cannot be written", path);
                break;
            }
            have += fill;
            fill = 0;
            if (progress && progress(user, have, total)) {
                ret = 1;
                break;
            }
        }
        if (n == 0) {
            ret = total && have != total ? -1 : 0;
            if (ret) snprintf(err, errn, "the download ended early (%llu of %llu bytes)", (unsigned long long)have,
                              (unsigned long long)total);
            break;
        }
    }
done:
    if (fd >= 0) close(fd);
    close_req(conn, req);
    scePthreadMutexUnlock(&mu);
    if (ret < 0) say("http: download of %.200s: %s", url, err);
    return ret;
}
