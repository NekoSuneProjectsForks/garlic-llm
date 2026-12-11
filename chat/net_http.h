// HTTP and HTTPS client on the console's own library (libSceHttp with libSceSsl): the MCP servers, the vision
// service, the model downloads of the lite package and the update check (net_http.c). Blocking calls, made from the
// main thread or one worker at a time (a mutex keeps them in turn).
#ifndef CHAT_NET_HTTP_H
#define CHAT_NET_HTTP_H

#include <stddef.h>
#include <stdint.h>

#include "api_proto.h"   // Sb

typedef struct {
    int status;            // the HTTP status, or a negative error (the library's code, logged)
    Sb body;               // the body (up to the max given; body_cut says if more came)
    int body_cut;
    char ctype[96];        // Content-Type
    char session[192];     // Mcp-Session-Id (MCP's Streamable HTTP), "" if none
} HttpResp;

// Loads the network, SSL and HTTP modules once. Returns 0, or -1 (logged).
int http_init(void);
// 1: HTTPS without checking the server's certificate (Settings; for a console whose certificates are too old).
extern int http_insecure;

// One request. headers: extra lines "Name: value\r\n" (or NULL). body may be NULL. The response body is read up to
// max_body bytes. Returns 0 when a response came (out->status says which), or -1 (out->status < 0). Free with
// http_resp_free.
int http_request(const char* method, const char* url, const char* headers, const char* body, size_t blen,
                 size_t max_body, int timeout_s, HttpResp* out);
void http_resp_free(HttpResp* r);

// Downloads url into path, appending from byte `from` (a Range request; the file is cut to `from` first). progress is
// called now and then with the bytes in the file and the total (0 if unknown); a nonzero return stops the download.
// Returns 0 when the whole file came, 1 if progress stopped it, -1 on an error (err says it).
typedef int (*HttpProgress)(void* user, uint64_t have, uint64_t total);
int http_download(const char* url, const char* path, uint64_t from, HttpProgress progress, void* user, char* err,
                  size_t errn);

#endif
