"""Exercise the actual lite downloader with tiny files and a simulated HTTP transport.

Run: python tests/lite_download_test.py [compiler ...] (defaults to cc).
"""
import hashlib
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
source = (root / "chat/lite.inc").read_text(encoding="utf-8")


def section(start, end):
    return source[source.index(start):source.index(end)]


code = r'''
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include "sha256.h"
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define mkdir(p, m) _mkdir(p)
#define ftruncate(f, n) _chsize_s(f, n)
#define lseek _lseeki64
#endif
#define GARLIC_DIR "build/lite_download_test"
#define GARLIC_MODELS GARLIC_DIR "/models"
#define GARLIC_DOWNLOAD GARLIC_DIR "/Download"
static int calls, short_response, bad_response;
static void say(const char* fmt, ...) { (void)fmt; }
static void draw_download(float p, const char* a, const char* b, const char* c, const char* d) {
    (void)p; (void)a; (void)b; (void)c; (void)d;
}
static void present(void) {}
static void* read_all(const char* path, size_t* n) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    char* b = calloc(1, 32);
    *n = fread(b, 1, 31, f);
    fclose(f);
    return b;
}
static void put(const char* path, const char* data) {
    FILE* f = fopen(path, "wb");
    if (!f) abort();
    fwrite(data, 1, strlen(data), f);
    fclose(f);
}
static int http_download(const char* url, const char* path, uint64_t from,
                         int (*progress)(void*, uint64_t, uint64_t), void* user, char* err, size_t errn) {
    (void)url; (void)progress; (void)user; (void)err; (void)errn;
    calls++;
    const char* data = bad_response ? "xxx" : "def";
    FILE* f = fopen(path, from ? "ab" : "wb");
    if (!f) abort();
    fwrite(data + from, 1, (short_response ? 2 : 3) - from, f);
    fclose(f);
    return 0;
}
'''
code += section("static int64_t file_size(", "static int64_t disk_free(")
code += section("static int lite_have(", "static void models_base(")
code += section("typedef struct {\n    char name[64]", "static void jstr(")
code += section("typedef struct {\n    double t0", "static void fmt_gb(")
code += "static int lite_progress(void* u, uint64_t h, uint64_t t) { return 0; }\n"
code += section("static int read_int_file(", "// At start: the missing weights downloaded")
http_source = (root / "chat/net_http.c").read_text(encoding="utf-8")
code += http_source[http_source.index("static void header_value("):
                    http_source.index('// Adds each "Name: value')]
code += r'''
static const char* response_headers;
static int sceHttpGetAllResponseHeaders(int req, char** hdr, size_t* n) {
    (void)req; *hdr = (char*)response_headers; *n = strlen(response_headers); return 0;
}
static int check_range(const char* headers, uint64_t from) {
    int status = 206, req = 0; uint64_t total = 0; char err[300]; size_t errn = sizeof(err);
    response_headers = headers;
'''
range_start = http_source.index("    if (status == 206) {")
code += http_source[range_start:http_source.index("    if (status == 200) {", range_start)]
code += "    return total == 6 ? 0 : -1;\ndone:\n    return -1;\n}\n"
code += r'''
#define TMP GARLIC_DOWNLOAD "/test.bin.dl"
#define OLD GARLIC_MODELS "/test.bin.dl"
#define PART TMP ".part"
#define DST GARLIC_MODELS "/test.bin"
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)
static void reset(void) {
    unlink(TMP); unlink(TMP ".ok"); unlink(PART); unlink(DST);
    unlink(OLD); unlink(OLD ".ok"); unlink(OLD ".part");
    calls = short_response = bad_response = 0;
}
int main(void) {
#ifdef _WIN32
    _set_fmode(_O_BINARY);
#endif
    mkdir("build", 0777); mkdir(GARLIC_DIR, 0777); mkdir(GARLIC_MODELS, 0777); mkdir(GARLIC_DOWNLOAD, 0777);
    LiteFile f = {0}; LiteProgress pr = {0}; char err[300];
    strcpy(f.name, "test.bin"); f.size = 6; f.n_parts = 2;
    f.parts[0].size = f.parts[1].size = 3;
    strcpy(f.parts[0].name, "test.bin.part0"); strcpy(f.parts[1].name, "test.bin.part1");
    strcpy(f.parts[0].sha, "@ABC@"); strcpy(f.parts[1].sha, "@DEF@");
    strcpy(f.sha, "@WHOLE@");
    reset(); put(DST, "abcdef");
    CHECK(lite_get_file("http://test", &f, &pr, err, sizeof(err)) == 0);
    CHECK(calls == 0 && file_size(DST) == 6);
    reset(); put(TMP, "abcdef");
    CHECK(lite_get_file("http://test", &f, &pr, err, sizeof(err)) == 0);
    CHECK(calls == 0 && file_size(DST) == 6);
    reset(); put(TMP, "abc"); put(PART, "def");
    CHECK(lite_get_file("http://test", &f, &pr, err, sizeof(err)) == 0);
    CHECK(calls == 0 && file_size(DST) == 6);
    reset(); put(TMP, "abc"); short_response = 1;
    CHECK(lite_get_file("http://test", &f, &pr, err, sizeof(err)) == -1);
    CHECK(file_size(PART) == 2 && file_size(TMP) == 3);
    short_response = 0;
    CHECK(lite_get_file("http://test", &f, &pr, err, sizeof(err)) == 0);
    CHECK(calls == 2 && file_size(DST) == 6);
    reset(); put(TMP, "abc"); bad_response = 1;
    CHECK(lite_get_file("http://test", &f, &pr, err, sizeof(err)) == -1);
    CHECK(calls == 2 && file_size(TMP) == 3 && file_size(DST) == -1);
    CHECK(strstr(err, "failed checksum verification twice") != NULL);
    // Old builds' partial downloads move to Download and keep all verified bytes.
    reset(); put(OLD, "abc"); put(OLD ".ok", "1"); put(OLD ".part", "de");
    CHECK(lite_get_file("http://test", &f, &pr, err, sizeof(err)) == 0);
    CHECK(calls == 1 && file_size(DST) == 6 && file_size(OLD) == -1 && file_size(OLD ".part") == -1);
    // The complete-file checksum must pass before anything appears in models.
    reset(); put(TMP, "abcdef"); f.sha[0] = '0';
    CHECK(lite_get_file("http://test", &f, &pr, err, sizeof(err)) == -1);
    CHECK(calls == 0 && file_size(TMP) == 6 && file_size(DST) == -1);
    strcpy(f.sha, "@WHOLE@");
    CHECK(lite_get_file("http://test", &f, &pr, err, sizeof(err)) == 0);
    CHECK(calls == 0 && file_size(TMP) == -1 && file_size(DST) == 6);
    // Existing staged progress takes priority over an older download in models.
    reset(); put(TMP, "abcdef"); put(OLD, "xxx");
    CHECK(lite_get_file("http://test", &f, &pr, err, sizeof(err)) == 0);
    CHECK(calls == 0 && file_size(DST) == 6 && file_size(OLD) == 3);
    CHECK(check_range("Content-Range: bytes 3-5/6\r\n", 3) == 0);
    CHECK(check_range("Content-Range: bytes 0-5/6\r\n", 3) == -1);
    CHECK(check_range("Content-Range: bytes 3-6/6\r\n", 3) == -1);
    CHECK(check_range("Content-Range: bytes 5-3/6\r\n", 5) == -1);
    CHECK(check_range("Content-Type: application/octet-stream\r\n", 3) == -1);
    reset(); puts("lite downloader: 8 staging/recovery/installation scenarios and resume range checks passed");
    return 0;
}
'''
code = code.replace("@ABC@", hashlib.sha256(b"abc").hexdigest())
code = code.replace("@DEF@", hashlib.sha256(b"def").hexdigest())
code = code.replace("@WHOLE@", hashlib.sha256(b"abcdef").hexdigest())
out = root / "build"
out.mkdir(exist_ok=True)
harness = out / "lite_download_test.c"
harness.write_text(code, encoding="utf-8")
exe = out / ("lite_download_test_runner.exe" if sys.platform == "win32" else "lite_download_test_runner")
subprocess.run([*(sys.argv[1:] or ["cc"]), "-std=gnu99", "-I", str(root / "chat"),
                str(harness), str(root / "chat/sha256.c"), "-o", str(exe)], check=True, cwd=root)
subprocess.run([str(exe)], check=True, cwd=root)
