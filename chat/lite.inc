// The lite package and updates (main.c includes this after settings.inc).
//
// Models. A lite package has no weights inside (build_chat.py without --full): at start, before the model loads, the
// files this program needs are looked for in the package (/app0/models), GARLIC_MODELS and /data, as the engine does. If any is
// missing, the app offers to download them: MODELS_BASE/manifest.json lists each file with its size, SHA-256 and the
// parts it is split into (GitHub release files hold up to 2 GiB; .github/workflows/models.yml makes them from the
// official packages). Each part is staged in GARLIC_DOWNLOAD, checked against its sum, and the download goes on
// from where it stopped if the app closes (the count of checked parts is in <file>.dl.ok). Once whole, the file
// is checked against the whole-file SHA-256 before moving into GARLIC_MODELS. A mirror on the local network can be named in
// MODELS_URL_FILE, one line with its base URL.
//
// Updates. GitHub's API says which release of GARLIC_REPO is the latest; when it is newer than this program a note
// says so on the chat screen, and Settings > Updates downloads its lite package (the one for this app: 9B, 27B or the
// one with both) and installs it with the console's own installer (BGFT, as homebrew stores do). The models stay in
// /data, so an update is only the app (about 50 MB).

#include <sys/statfs.h>

#include "sha256.h"

#ifndef GARLIC_REPO
#define GARLIC_REPO "NekoSuneProjectsForks/garlic-llm"
#endif
#define MODELS_TAG "models-1.22"   // the release that holds the weights' parts (the weights of 1.22)
#define MODELS_BASE "https://github.com/" GARLIC_REPO "/releases/download/" MODELS_TAG
#define MODELS_URL_FILE GARLIC_DIR "/models_url.txt"
#define UPDATE_FILE GARLIC_DIR "/update.txt"   // "check 0": no check at start-up
#define UPDATE_PKG "/data/pkg/Garlic-LLM-update.pkg"

// ---- models --------------------------------------------------------------------------------------------------------

#if defined(GARLIC_27B)
static const char* const LITE_FILES[] = {"bonsai-2.5-27b-t1.bin", "parakeet-v3-q4i.bin", "nemotron-3.5-asr-q4i.bin"};
#elif defined(GARLIC_4B)
static const char* const LITE_FILES[] = {"qwen3.5-4b-q4i.bin", "parakeet-v3-q4i.bin", "nemotron-3.5-asr-q4i.bin",
                                         "chatterbox-t3.bin", "chatterbox-s3gen-mf.bin"};
#else
static const char* const LITE_FILES[] = {"qwen3.5-9b-q4s.bin", "qwen3.5-9b-mtp.bin", "parakeet-v3-q4i.bin",
                                         "nemotron-3.5-asr-q4i.bin", "chatterbox-t3.bin", "chatterbox-s3gen-mf.bin"};
#endif
#define N_LITE_FILES ((int)(sizeof(LITE_FILES) / sizeof(LITE_FILES[0])))

static int64_t file_size(const char* path) {
    struct stat st;
    return stat(path, &st) ? -1 : (int64_t)st.st_size;
}

static int64_t disk_free(const char* dir) {
    struct statfs s;
    if (statfs(dir, &s) || !s.f_bsize) return -1;
    return (int64_t)s.f_bavail * (int64_t)s.f_bsize;
}

// Whether a weights file is where the engine looks (engine.c weights_locate: the package, GARLIC_MODELS, /data)
static int lite_have(const char* name) {
    const char* const dirs[] = {"/app0/models", GARLIC_MODELS, "/data"};
    for (int i = 0; i < 3; i++) {
        char p[160];
        snprintf(p, sizeof(p), "%s/%s", dirs[i], name);
        if (file_size(p) > 0) {
            say("lite: using installed model %s", p);
            return 1;
        }
    }
    return 0;
}

static void models_base(char* out, size_t cap) {
    snprintf(out, cap, "%s", MODELS_BASE);
    size_t n = 0;
    char* f = (char*)read_all(MODELS_URL_FILE, &n);
    if (f && n) {
        size_t k = 0;
        while (k < n && k < cap - 1 && f[k] != '\n' && f[k] != '\r' && f[k] != ' ') k++;
        if (k > 8) {
            memcpy(out, f, k);
            out[k] = 0;
            while (k && out[k - 1] == '/') out[--k] = 0;
        }
    }
    free(f);
}

typedef struct {
    char name[64], sha[65];
    uint64_t size;
} LitePart;
typedef struct {
    char name[64], sha[65];
    uint64_t size;
    int n_parts;
    LitePart parts[16];
} LiteFile;

static void jstr(const JNode* pool, int obj, const char* key, char* out, size_t cap) {
    out[0] = 0;
    int v = json_get(pool, obj, key);
    if (v < 0 || pool[v].type != J_STR) return;
    Sb s;
    sb_init(&s);
    json_str_sb(pool, v, &s);
    if (s.p) snprintf(out, cap, "%s", s.p);
    sb_free(&s);
}

static uint64_t jnum(const JNode* pool, int obj, const char* key) {
    int v = json_get(pool, obj, key);
    return v >= 0 && pool[v].type == J_NUM && pool[v].num > 0 ? (uint64_t)pool[v].num : 0;
}

// The manifest's entry for a file
static int manifest_file(const JNode* pool, int root, const char* name, LiteFile* f) {
    int files = json_get(pool, root, "files");
    for (int e = files >= 0 && pool[files].type == J_ARR ? pool[files].first : -1; e >= 0; e = pool[e].next) {
        jstr(pool, e, "name", f->name, sizeof(f->name));
        if (strcmp(f->name, name)) continue;
        jstr(pool, e, "sha256", f->sha, sizeof(f->sha));
        f->size = jnum(pool, e, "size");
        f->n_parts = 0;
        int parts = json_get(pool, e, "parts");
        for (int p = parts >= 0 && pool[parts].type == J_ARR ? pool[parts].first : -1; p >= 0 && f->n_parts < 16;
             p = pool[p].next) {
            LitePart* lp = &f->parts[f->n_parts++];
            jstr(pool, p, "name", lp->name, sizeof(lp->name));
            jstr(pool, p, "sha256", lp->sha, sizeof(lp->sha));
            lp->size = jnum(pool, p, "size");
        }
        if (!f->n_parts) {   // (a file in one piece: itself)
            snprintf(f->parts[0].name, sizeof(f->parts[0].name), "%s", f->name);
            memcpy(f->parts[0].sha, f->sha, sizeof(f->sha));
            f->parts[0].size = f->size;
            f->n_parts = 1;
        }
        return 0;
    }
    return -1;
}

typedef struct {
    double t0, last_draw;
    uint64_t done_before, total_all, at_start;
    const char* title;
    char what[160];
    int cancelled;
    uint32_t prev;
} LiteProgress;

static void fmt_gb(char* out, size_t cap, uint64_t b) {
    if (b >= (1ull << 30)) snprintf(out, cap, "%.2f GB", b / 1073741824.0);
    else snprintf(out, cap, "%.0f MB", b / 1048576.0);
}

// The download screen, at most 5 times a second; Circle stops
static int lite_progress(void* user, uint64_t have, uint64_t total) {
    (void)total;
    LiteProgress* p = user;
    double t = now();
    uint32_t b = read_buttons(), pressed = b & ~p->prev;
    p->prev = b;
    if (pressed & ORBIS_PAD_BUTTON_CIRCLE) {
        p->cancelled = 1;
        return 1;
    }
    if (t - p->last_draw < 0.2) return 0;
    p->last_draw = t;
    uint64_t done = p->done_before + have;
    if (p->at_start == ~0ull || p->at_start > done) p->at_start = done, p->t0 = t;
    char a[32], c[32], l1[200], l2[200];
    fmt_gb(a, sizeof(a), done);
    fmt_gb(c, sizeof(c), p->total_all);
    double secs = t - p->t0, rate = secs > 1 && done > p->at_start ? (done - p->at_start) / secs : 0;
    snprintf(l1, sizeof(l1), "%s  -  %s of %s", p->what, a, c);
    if (rate > 0) {
        double left = (p->total_all - done) / rate;
        snprintf(l2, sizeof(l2), "%.1f MB/s  -  about %d min left", rate / 1048576.0, (int)(left / 60) + 1);
    } else {
        snprintf(l2, sizeof(l2), "Connecting...");
    }
    draw_download(p->total_all ? (float)((double)done / p->total_all) : 0.0f, p->title, l1, l2,
                  "Circle: stop (the download goes on from here next time)");
    present();
    return 0;
}

// A question on the download screen until Cross (1) or Circle (0)
static int lite_ask(const char* title, const char* l1, const char* l2, const char* buttons) {
    uint32_t prev = read_buttons();
    for (;;) {
        uint32_t b = read_buttons(), pressed = b & ~prev;
        prev = b;
        if (pressed & ORBIS_PAD_BUTTON_CROSS) return 1;
        if (pressed & ORBIS_PAD_BUTTON_CIRCLE) return 0;
        draw_download(-1, title, l1, l2, buttons);
        present();
    }
}

static int read_int_file(const char* path) {
    size_t n = 0;
    char* f = (char*)read_all(path, &n);
    int v = 0;
    if (f && n) {
        char b[16] = {0};
        memcpy(b, f, n < 15 ? n : 15);
        v = atoi(b);
    }
    free(f);
    return v;
}

static void write_int_file(const char* path, int v) {
    char b[16];
    int n = snprintf(b, sizeof(b), "%d", v);
    int f = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (f >= 0) {
        if (write(f, b, (size_t)n) != n) say("lite: %s not written", path);
        close(f);
    }
}

// Bring an older build's download state into Download without mixing two separate attempts.
static int lite_migrate_download(const char* name, char* err, size_t errn) {
    const char* const suffix[] = {".dl", ".dl.ok", ".dl.part"};
    char src[3][200], dst[3][200];
    int moved[3] = {0};
    for (int i = 0; i < 3; i++) {
        snprintf(src[i], sizeof(src[i]), GARLIC_MODELS "/%s%s", name, suffix[i]);
        snprintf(dst[i], sizeof(dst[i]), GARLIC_DOWNLOAD "/%s%s", name, suffix[i]);
        if (file_size(dst[i]) >= 0) return 0;   // the new staging folder already has this attempt
    }
    for (int i = 0; i < 3; i++) {
        if (file_size(src[i]) < 0) continue;
        if (rename(src[i], dst[i])) {
            for (int j = i - 1; j >= 0; j--)
                if (moved[j] && rename(dst[j], src[j])) say("lite: could not restore %s", src[j]);
            snprintf(err, errn, "Cannot move the existing download of %s into " GARLIC_DOWNLOAD, name);
            return -1;
        }
        moved[i] = 1;
    }
    return 0;
}

// One file: its parts after the ones already checked. Each part is downloaded into Download/<file>.dl.part (from where it
// stopped), checked, then appended to <file>.dl. pr->done_before: the bytes of the files before this one. Returns 0,
// 1 if stopped, -1 on an error (err).
static int lite_get_file(const char* base, const LiteFile* f, LiteProgress* pr, char* err, size_t errn) {
    if (lite_have(f->name)) return 0;   // recheck before downloading; another file may have finished since the prompt
    char tmp[160], okf[168], part[168], dst[160];
    mkdir(GARLIC_DIR, 0777);
    mkdir(GARLIC_MODELS, 0777);
    mkdir(GARLIC_DOWNLOAD, 0777);
    if (lite_migrate_download(f->name, err, errn)) return -1;
    snprintf(tmp, sizeof(tmp), GARLIC_DOWNLOAD "/%s.dl", f->name);
    snprintf(okf, sizeof(okf), "%s.ok", tmp);
    snprintf(part, sizeof(part), "%s.part", tmp);
    snprintf(dst, sizeof(dst), GARLIC_MODELS "/%s", f->name);
    int checked = read_int_file(okf);
    if (checked < 0 || checked > f->n_parts) checked = 0;
    uint64_t off = 0;
    for (int i = 0; i < checked && i < f->n_parts; i++) off += f->parts[i].size;
    if (file_size(tmp) < (int64_t)off) checked = 0, off = 0;   // (the file and its count disagree: from the start)
    // A close or crash may leave complete parts in .dl before their checkpoint was saved. Verify and reuse
    // those bytes before truncating anything or making another download request.
    int64_t cached = file_size(tmp);
    while (checked < f->n_parts && cached >= 0) {
        const LitePart* p = &f->parts[checked];
        if (!p->size || !p->sha[0] || (uint64_t)cached < off + p->size) break;
        char sum[65];
        draw_download(-1, "Checking downloaded models", f->name, NULL, NULL);
        present();
        if (sha256_file(tmp, off, p->size, sum, NULL, NULL)) {
            snprintf(err, errn, "Cannot read %s for verification; downloaded bytes kept for retry", tmp);
            return -1;
        }
        if (strcmp(sum, p->sha)) break;
        off += p->size;
        checked++;
        write_int_file(okf, checked);
        say("lite: recovered %s from disk", p->name);
    }
    uint64_t before = pr->done_before;
    for (int i = checked; i < f->n_parts; i++) {
        const LitePart* p = &f->parts[i];
        char url[700];
        if (!strncmp(p->name, "http", 4)) snprintf(url, sizeof(url), "%s", p->name);
        else snprintf(url, sizeof(url), "%s/%s", base, p->name);
        int fd = open(tmp, O_WRONLY | O_CREAT, 0666);   // (the checked parts only: anything after them goes)
        if (fd < 0 || ftruncate(fd, (off_t)off)) {
            if (fd >= 0) close(fd);
            snprintf(err, errn, "cannot write %s", tmp);
            return -1;
        }
        close(fd);
        for (int attempt = 0;; attempt++) {
            int64_t ph = file_size(part);
            uint64_t from = ph > 0 && (uint64_t)ph <= p->size ? (uint64_t)ph : 0;
            pr->done_before = before + off;
            snprintf(pr->what, sizeof(pr->what), "%s", p->name);
            int r = from < p->size ? http_download(url, part, from, lite_progress, pr, err, errn) : 0;
            pr->done_before = before;
            if (r) return r;
            int64_t received = file_size(part);
            if (received < 0 || (uint64_t)received < p->size) {
                // A response without Content-Length can end early without an HTTP error. Keep the partial
                // file for the next Range request instead of deleting it as a checksum failure.
                snprintf(err, errn, "%s part %d ended early (%lld of %llu bytes); retry to resume",
                         f->name, i, (long long)received, (unsigned long long)p->size);
                say("lite: %s", err);
                return -1;
            }
            char sum[65] = "";
            if (!p->sha[0]) break;
            draw_download(-1, "Checking", f->name, NULL, NULL);
            present();
            if (sha256_file(part, 0, p->size, sum, NULL, NULL)) {
                snprintf(err, errn, "Cannot read %s for verification; downloaded bytes kept for retry", part);
                say("lite: %s", err);
                return -1;
            }
            if (!strcmp(sum, p->sha) && file_size(part) == (int64_t)p->size)
                break;
            say("lite: %s (%s): checksum mismatch; expected %s, got %s", f->name, p->name, p->sha, sum);
            unlink(part);
            if (attempt) {
                snprintf(err, errn, "%s: %s failed checksum verification twice; check the download source",
                         f->name, p->name);
                return -1;
            }
        }
        int in = open(part, O_RDONLY), out = open(tmp, O_WRONLY);   // the part onto the file
        int ok = in >= 0 && out >= 0 && lseek(out, (off_t)off, SEEK_SET) == (off_t)off;
        static uint8_t buf[1 << 20];
        ssize_t k = 0;
        uint64_t copied = 0;
        while (ok && (k = read(in, buf, sizeof(buf))) > 0) {
            ok = write(out, buf, (size_t)k) == k;
            if (ok) copied += (uint64_t)k;
        }
        if (k < 0 || copied != p->size) ok = 0;
        if (in >= 0) close(in);
        if (out >= 0) close(out);
        if (!ok) {
            snprintf(err, errn, "cannot write %s: is the disk full?", tmp);
            return -1;
        }
        off += p->size;
        write_int_file(okf, i + 1);
        unlink(part);
    }
    if ((uint64_t)file_size(tmp) != f->size) {
        snprintf(err, errn, "%s has %lld bytes instead of %llu", f->name, (long long)file_size(tmp),
                 (unsigned long long)f->size);
        return -1;
    }
    char sum[65];
    draw_download(-1, "Verifying the complete model", f->name, NULL, NULL);
    present();
    if (!f->sha[0] || sha256_file(tmp, 0, f->size, sum, NULL, NULL)) {
        snprintf(err, errn, "Cannot verify the complete %s; download kept in " GARLIC_DOWNLOAD, f->name);
        return -1;
    }
    if (strcmp(sum, f->sha)) {
        say("lite: %s: full checksum mismatch; expected %s, got %s", f->name, f->sha, sum);
        snprintf(err, errn, "%s failed its complete-file checksum; download kept in " GARLIC_DOWNLOAD, f->name);
        return -1;
    }
    if (rename(tmp, dst)) {
        snprintf(err, errn, "cannot move %s into place", f->name);
        return -1;
    }
    unlink(okf);
    say("lite: %s ready (%llu bytes)", f->name, (unsigned long long)f->size);
    return 0;
}

// At start: the missing weights downloaded, if the user wants. Returns when they are all there, or when the user
// chose to go on without them (the engine then says which file it could not find).
static void lite_ensure_models(void) {
    int missing = 0;
    for (int i = 0; i < N_LITE_FILES; i++) missing += !lite_have(LITE_FILES[i]);
    if (!missing) return;
    say("lite: %d of %d model files missing; offering the download", missing, N_LITE_FILES);
    char base[512];
    models_base(base, sizeof(base));
    for (;;) {
        draw_download(-1, "Getting ready", "Reading the list of model files...", base, NULL);
        present();
        char url[600], err[300] = "";
        snprintf(url, sizeof(url), "%s/manifest.json", base);
        HttpResp hr;
        int root = -1;
        JNode* pool = NULL;
        if (http_request("GET", url, NULL, NULL, 0, 1 << 20, 30, &hr) == 0 && hr.status == 200 && hr.body.p)
            pool = json_parse_grow(hr.body.p, hr.body.n, 256, &root);
        else
            snprintf(err, sizeof(err), "Could not read %s (%d)", url, hr.status);
        http_resp_free(&hr);
        if (!pool && !err[0]) snprintf(err, sizeof(err), "The list of model files is not valid JSON");
        LiteFile* need = pool ? calloc(N_LITE_FILES, sizeof(LiteFile)) : NULL;
        int n_need = 0;
        uint64_t total = 0;
        for (int i = 0; pool && need && i < N_LITE_FILES; i++) {
            if (lite_have(LITE_FILES[i])) continue;
            if (manifest_file(pool, root, LITE_FILES[i], &need[n_need])) {
                snprintf(err, sizeof(err), "The list of model files has no %s", LITE_FILES[i]);
                break;
            }
            total += need[n_need].size;
            n_need++;
        }
        free(pool);
        if (err[0]) {
            free(need);
            say("lite: %s", err);
            if (!lite_ask("Models could not be downloaded", err,
                          "Check the network (or the mirror in " MODELS_URL_FILE "), then try again.",
                          "Cross: try again    Circle: start without them"))
                return;
            continue;
        }
        int64_t free_b = disk_free("/data");
        char sz[32], fr[32], l1[200], l2[200];
        fmt_gb(sz, sizeof(sz), total);
        fmt_gb(fr, sizeof(fr), free_b > 0 ? (uint64_t)free_b : 0);
        snprintf(l1, sizeof(l1), "This app needs its models: %d file%s, %s (%s free on the console).", n_need,
                 n_need == 1 ? "" : "s", sz, fr);
        snprintf(l2, sizeof(l2), "From %.80s", base);
        if (free_b >= 0 && (uint64_t)free_b < total + (256ull << 20)) {
            free(need);
            lite_ask("Not enough free space", l1, "Free some space on the console, then open the app again.",
                     "Cross or Circle: start without them");
            return;
        }
        if (!lite_ask("Download the models?", l1, l2, "Cross: download    Circle: start without them")) {
            free(need);
            return;
        }
        LiteProgress pr;
        memset(&pr, 0, sizeof(pr));
        pr.t0 = now();
        pr.total_all = total;
        pr.title = "Downloading the models";
        pr.prev = read_buttons();
        int r = 0;
        pr.at_start = ~0ull;   // (set at the first progress: the bytes already there do not count for the speed)
        for (int i = 0; i < n_need && r == 0; i++) {
            r = lite_get_file(base, &need[i], &pr, err, sizeof(err));
            pr.done_before += need[i].size;
        }
        free(need);
        if (r == 0) {
            say("lite: all model files are there");
            return;
        }
        if (r == 1) say("lite: the download was stopped");
        if (!lite_ask(r == 1 ? "Download stopped" : "The download failed", r == 1 ? "It goes on from here next time." : err,
                      NULL, "Cross: go on now    Circle: start without them"))
            return;
    }
}

// ---- updates -------------------------------------------------------------------------------------------------------

static volatile int upd_state;   // 0: not checked, 1: checking, 2: checked, 3: failed
static int upd_newer, upd_announced, upd_at_start = 1;
static char upd_tag[32], upd_url[600], upd_sha[65], upd_err[200];
static uint64_t upd_size;
static OrbisPthread upd_th;

// "v1.23", "1.23.4" -> a number that orders them (major * 1e6 + minor * 1e3 + patch)
static long version_num(const char* v) {
    while (*v && (*v < '0' || *v > '9')) v++;
    long a = 0, b = 0, c = 0;
    sscanf(v, "%ld.%ld.%ld", &a, &b, &c);
    return a * 1000000 + b * 1000 + c;
}

// This app's package on the releases page
static const char* upd_asset(void) {
#if defined(GARLIC_27B)
    return dual ? "Garlic-LLM-lite.pkg" : "Garlic-LLM-27B-lite.pkg";
#else
    return dual ? "Garlic-LLM-lite.pkg" : "Garlic-LLM-9B-lite.pkg";
#endif
}

static void update_check(void) {
    upd_state = 1;
    upd_newer = 0;
    HttpResp r;
    if (http_request("GET", "https://api.github.com/repos/" GARLIC_REPO "/releases/latest",
                     "Accept: application/vnd.github+json\r\n", NULL, 0, 2 << 20, 30, &r) ||
        r.status != 200 || !r.body.p) {
        snprintf(upd_err, sizeof(upd_err), "GitHub answered %d", r.status);
        http_resp_free(&r);
        upd_state = 3;
        say("update: check failed (%s)", upd_err);
        return;
    }
    int root;
    JNode* pool = json_parse_grow(r.body.p, r.body.n, 1024, &root);
    http_resp_free(&r);
    if (!pool) {
        snprintf(upd_err, sizeof(upd_err), "GitHub's answer was not JSON");
        upd_state = 3;
        return;
    }
    jstr(pool, root, "tag_name", upd_tag, sizeof(upd_tag));
    upd_url[0] = upd_sha[0] = 0;
    int assets = json_get(pool, root, "assets");
    for (int a = assets >= 0 && pool[assets].type == J_ARR ? pool[assets].first : -1; a >= 0; a = pool[a].next) {
        char name[96], digest[80];
        jstr(pool, a, "name", name, sizeof(name));
        if (strcmp(name, upd_asset())) continue;
        jstr(pool, a, "browser_download_url", upd_url, sizeof(upd_url));
        jstr(pool, a, "digest", digest, sizeof(digest));   // "sha256:..." (GitHub adds it to new uploads)
        if (!strncmp(digest, "sha256:", 7)) snprintf(upd_sha, sizeof(upd_sha), "%s", digest + 7);
        upd_size = jnum(pool, a, "size");
    }
    free(pool);
    upd_newer = upd_url[0] && version_num(upd_tag) > version_num(GARLIC_VERSION);
    say("update: latest release %s%s; this app %s%s", upd_tag[0] ? upd_tag : "(none)",
        upd_url[0] ? "" : " (without this app's package)", GARLIC_VERSION, upd_newer ? ": an update" : "");
    upd_state = 2;
}

static void* upd_main(void* arg) {
    (void)arg;
    update_check();
    return NULL;
}

// At start (once the app is ready): the check on a thread of its own, unless Settings turned it off
static void update_boot(void) {
    size_t n = 0;
    char* f = (char*)read_all(UPDATE_FILE, &n);
    if (f && n >= 7 && !strncmp(f, "check 0", 7)) upd_at_start = 0;
    free(f);
    if (!upd_at_start) return;
    if (scePthreadCreate(&upd_th, NULL, upd_main, NULL, "garlic_update")) say("update: no thread for the check");
}

// The main loop, between turns: a note once a newer version is known
static void update_announce(void) {
    if (upd_state != 2 || !upd_newer || upd_announced || generating) return;
    upd_announced = 1;
    char line[200];
    snprintf(line, sizeof(line), "Garlic LLM %s is available (this is %s). OPTIONS > Updates installs it.", upd_tag,
             GARLIC_VERSION);
    Msg* m = msg_new(MSG_NOTE);
    if (m) msg_append(m, line, strlen(line));
}

// ---- the console's installer (BGFT; the structures as homebrew stores declare them) --------------------------------
struct bgft_init_params {
    void* heap;
    size_t heap_size;
};
struct bgft_download_param {
    int user_id;
    int entitlement_type;
    const char* id;
    const char* content_url;
    const char* content_ex_url;
    const char* content_name;
    const char* icon_path;
    const char* sku_id;
    int option;
    const char* playgo_scenario_id;
    const char* release_date;
    const char* package_type;
    const char* package_sub_type;
    unsigned long package_size;
};
struct bgft_download_param_ex {
    struct bgft_download_param param;
    unsigned int slot;
};
struct bgft_task_progress {
    unsigned int bits;
    int error_result;
    unsigned long length;
    unsigned long transferred;
    unsigned long length_total;
    unsigned long transferred_total;
    unsigned int num_index;
    unsigned int num_total;
    unsigned int rest_sec;
    unsigned int rest_sec_total;
    int preparing_percent;
    int local_copy_percent;
};
int sceBgftServiceInit(struct bgft_init_params* params);
int sceBgftServiceIntDownloadRegisterTaskByStorageEx(struct bgft_download_param_ex* params, int* task_id);
int sceBgftServiceDownloadStartTask(int task_id);
int sceBgftServiceDownloadGetProgress(int task_id, struct bgft_task_progress* progress);
int sceAppInstUtilInitialize(void);

// The package at path handed to the console's installer. Returns 0 once installing, or the error code.
static int install_pkg(const char* path) {
    static int ready;
    if (!ready) {
        int r = (int)sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_BGFT);
        if (r >= 0) r = (int)sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_APP_INST_UTIL);
        if (r < 0) return r;
        r = sceAppInstUtilInitialize();
        if (r) say("update: sceAppInstUtilInitialize 0x%08X", (unsigned)r);
        static struct bgft_init_params ip;
        ip.heap_size = 1 << 20;
        ip.heap = calloc(1, ip.heap_size);
        r = ip.heap ? sceBgftServiceInit(&ip) : -1;
        if (r) {
            say("update: sceBgftServiceInit 0x%08X", (unsigned)r);
            return r;
        }
        ready = 1;
    }
    struct bgft_download_param_ex dp;
    memset(&dp, 0, sizeof(dp));
    dp.param.entitlement_type = 5;
    dp.param.id = "";
    dp.param.content_url = path;
    dp.param.content_name = "Garlic LLM";
    dp.param.icon_path = "/app0/sce_sys/icon0.png";
    dp.param.playgo_scenario_id = "0";
    dp.param.option = 0;   // (visible: the console's Notifications show the installation)
    dp.slot = 0;
    int task = -1, r = sceBgftServiceIntDownloadRegisterTaskByStorageEx(&dp, &task);
    say("update: installer task %d (0x%08X)", task, (unsigned)r);
    if (r) return r;
    r = sceBgftServiceDownloadStartTask(task);
    say("update: installer started (0x%08X)", (unsigned)r);
    return r;
}

// Settings > Updates: the new package downloaded, checked and installed
static void update_install(void) {
    char err[300] = "";
    mkdir("/data/pkg", 0777);
    LiteProgress pr;
    memset(&pr, 0, sizeof(pr));
    pr.t0 = now();
    pr.total_all = upd_size;
    pr.title = "Downloading the update";
    snprintf(pr.what, sizeof(pr.what), "Garlic LLM %s", upd_tag);
    pr.prev = read_buttons();
    int r = http_download(upd_url, UPDATE_PKG, 0, lite_progress, &pr, err, sizeof(err));
    if (r == 0 && upd_sha[0]) {
        char sum[65];
        draw_download(1.0f, "Checking the update", NULL, NULL, NULL);
        present();
        if (sha256_file(UPDATE_PKG, 0, (uint64_t)file_size(UPDATE_PKG), sum, NULL, NULL) || strcmp(sum, upd_sha)) {
            snprintf(err, sizeof(err), "The downloaded package is damaged (its checksum does not match)");
            unlink(UPDATE_PKG);
            r = -1;
        }
    }
    if (r) {
        lite_ask(r == 1 ? "Update stopped" : "The update failed", r == 1 ? "Nothing was installed." : err, NULL,
                 "Cross or Circle: back");
        return;
    }
    int ir = install_pkg(UPDATE_PKG);
    if (ir == 0) {
        lite_ask("Installing the update",
                 "The console is installing it: see its progress in Notifications.",
                 "Close Garlic LLM if the console asks, then open it again.", "Cross or Circle: back");
    } else {
        char l1[200];
        snprintf(l1, sizeof(l1), "The console's installer said 0x%08X.", (unsigned)ir);
        lite_ask("Install it by hand", l1,
                 "The package is " UPDATE_PKG ": install it from Debug Settings > Package Installer.",
                 "Cross or Circle: back");
    }
}
