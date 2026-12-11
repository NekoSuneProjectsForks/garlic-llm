// Attaching a file on the console (the touch pad on the chat screen): a list of folders and files, from
// GARLIC_DIR/files (/data/GarlicLLM/files: put files there over FTP), USB drives and /data; the file chosen is read as attach.c does
// (text, code, PDF, Word; an image is described by the vision service), then the keyboard asks the question that goes
// with it. Included by main.c after the keyboard.

#include <dirent.h>

#define PICK_MAX 256
#define PICK_FILE_MAX (24u << 20)   // a larger file is not read (the console's memory)
#define FILES_DIR GARLIC_DIR "/files"

typedef struct {
    char name[128];
    int dir;
    long long size;
} PickEntry;

static int pick_cmp(const void* a, const void* b) {
    const PickEntry *x = a, *y = b;
    if (x->dir != y->dir) return y->dir - x->dir;   // (folders first)
    return strcasecmp(x->name, y->name);
}

static int pick_list(const char* dir, PickEntry* e, int max) {
    DIR* d = opendir(dir);
    if (!d) return -1;
    int n = 0;
    for (struct dirent* de; (de = readdir(d)) && n < max;) {
        if (de->d_name[0] == '.') continue;
        char p[512];
        snprintf(p, sizeof(p), "%s/%s", dir, de->d_name);
        struct stat st;
        if (stat(p, &st)) continue;
        snprintf(e[n].name, sizeof(e[n].name), "%s", de->d_name);
        e[n].dir = S_ISDIR(st.st_mode);
        e[n].size = (long long)st.st_size;
        n++;
    }
    closedir(d);
    qsort(e, (size_t)n, sizeof(PickEntry), pick_cmp);
    return n;
}

// A file chosen into path (1), or nothing (0: Circle at the top)
static int pick_file(char* path, size_t cap) {
    static PickEntry ents[PICK_MAX];
    static char labels[PICK_MAX + 1][160];
    const char* items[PICK_MAX + 1];
    static const char* const ROOTS[] = {FILES_DIR, "/mnt/usb0", "/mnt/usb1", "/data"};
    mkdir(GARLIC_DIR, 0777);
    mkdir(FILES_DIR, 0777);
    char cur[400] = "";   // "": the list of places
    show_chat();
    ui_backdrop_save();
    for (;;) {
        int n = 0, root = !cur[0];
        if (root) {
            for (int i = 0; i < 4; i++) {
                struct stat st;
                if (stat(ROOTS[i], &st) || !S_ISDIR(st.st_mode)) continue;
                snprintf(ents[n].name, sizeof(ents[n].name), "%s", ROOTS[i]);
                ents[n].dir = 1;
                snprintf(labels[n], sizeof(labels[n]), "%s%s", ROOTS[i],
                         i == 0 ? "  (your files)" : i < 3 ? "  (USB drive)" : "");
                items[n] = labels[n];
                n++;
            }
        } else {
            snprintf(labels[0], sizeof(labels[0]), "..  (back)");
            items[0] = labels[0];
            int k = pick_list(cur, ents + 1, PICK_MAX - 1);
            if (k < 0) k = 0;
            ents[0].dir = 1;
            snprintf(ents[0].name, sizeof(ents[0].name), "..");
            n = k + 1;
            for (int i = 1; i < n; i++) {
                if (ents[i].dir) snprintf(labels[i], sizeof(labels[i]), "%.120s/", ents[i].name);
                else if (ents[i].size >= 1 << 20)
                    snprintf(labels[i], sizeof(labels[i]), "%.120s   %.1f MB", ents[i].name, ents[i].size / 1048576.0);
                else snprintf(labels[i], sizeof(labels[i]), "%.120s   %lld KB", ents[i].name, (ents[i].size + 1023) / 1024);
                items[i] = labels[i];
            }
        }
        if (n == 0) return 0;
        char title[440];
        snprintf(title, sizeof(title), "Attach a file  -  %s", root ? "choose a place" : cur);
        SetPad pad;
        setpad_reset(&pad);
        int f = 0, chosen = -1;
        for (;;) {
            uint32_t p = setpad_read(&pad);
            if (p & ORBIS_PAD_BUTTON_UP) f = f > 0 ? f - 1 : 0;
            if (p & ORBIS_PAD_BUTTON_DOWN) f = f < n - 1 ? f + 1 : n - 1;
            if (p & ORBIS_PAD_BUTTON_CROSS) {
                chosen = f;
                break;
            }
            if (p & ORBIS_PAD_BUTTON_CIRCLE) break;
            draw_settings_menu(title, items, n, f, -1);
            present();
        }
        if (chosen < 0) {   // Circle: up a folder, or out
            if (root) return 0;
            int at_root = 0;
            for (int i = 0; i < 4; i++) at_root |= !strcmp(cur, ROOTS[i]);
            char* sl = strrchr(cur, '/');
            if (at_root || !sl || sl == cur) cur[0] = 0;
            else *sl = 0;
            continue;
        }
        if (root) {
            snprintf(cur, sizeof(cur), "%s", ents[chosen].name);
            continue;
        }
        if (chosen == 0) {   // ".."
            int at_root = 0;
            for (int i = 0; i < 4; i++) at_root |= !strcmp(cur, ROOTS[i]);
            char* sl = strrchr(cur, '/');
            if (at_root || !sl || sl == cur) cur[0] = 0;
            else *sl = 0;
            continue;
        }
        char p[600];
        snprintf(p, sizeof(p), "%s/%s", cur, ents[chosen].name);
        if (ents[chosen].dir) {
            if (strlen(p) < sizeof(cur)) snprintf(cur, sizeof(cur), "%s", p);
            continue;
        }
        snprintf(path, cap, "%s", p);
        return 1;
    }
}

// Touch pad on the chat screen: a file, then the question about it
static void attach_and_ask(void) {
    char path[600];
    if (!pick_file(path, sizeof(path))) return;
    const char* name = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
    int64_t size = file_size(path);
    if (size < 0 || (uint64_t)size > PICK_FILE_MAX) {
        toast_raw(size < 0 ? "That file cannot be read." : "That file is too large to attach (24 MB at most).");
        return;
    }
    size_t n = 0;
    uint8_t* data = read_all(path, &n);
    if (!data && size > 0) {
        toast_raw("That file cannot be read.");
        return;
    }
    int kind = attach_kind(name, data ? data : (const uint8_t*)"", n);
    draw_download(-1, kind == ATT_IMAGE ? "Looking at the image" : "Reading the file", name,
                  kind == ATT_IMAGE ? (attach_vision ? "The vision service is describing it..." : NULL) : NULL, NULL);
    present();
    Sb att;
    sb_init(&att);
    attach_file(name, data ? data : (const uint8_t*)"", n, &att);
    free(data);
    say("attach: %s, %lld bytes, kind %d -> %zu bytes for the model", path, (long long)size, kind, att.n);
    if (att.oom) {
        sb_free(&att);
        toast_raw("Not enough memory for that file.");
        return;
    }
    static char question[2048];
    question[0] = 0;
    if (!keyboard(question, 1500, 0)) {   // (the keyboard closed without sending: nothing is sent)
        sb_free(&att);
        return;
    }
    Sb model, shown;
    sb_init(&model);
    sb_init(&shown);
    sb_str(&model, question[0] ? question : "Here is a file.");
    sb_str(&model, "\n\n");
    sb_add(&model, att.p, att.n);
    sb_str(&shown, "\xF0\x9F\x93\x8E ");   // a paper clip
    sb_str(&shown, name);
    if (question[0]) {
        sb_str(&shown, "\n");
        sb_str(&shown, question);
    }
    if (!model.oom && !shown.oom) start_turn_ex(model.p, shown.p, 0);
    sb_free(&att);
    sb_free(&model);
    sb_free(&shown);
}
