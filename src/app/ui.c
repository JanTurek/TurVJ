/* ui.c - see ui.h. */
#include "ui.h"

#include "../core/nav.h"
#include "../core/osc_map.h"
#include "../gfx/draw.h"
#include "../video/camera.h"
#include "../video/thumb.h"
#include "midi.h"
#include "web.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Colours, 0xRRGGBBAA. */
#define C_PANEL 0x1f2329ff
#define C_CELL 0x2a2f37ff
#define C_TEXT 0xe6e8ebff
#define C_DIM 0x8a9099ff
#define C_ACCENT 0x35c2a1ff /* playing / on */
#define C_SOURCE 0xc9b8ffff /* generators */
#define C_WARN 0xffb347ff
#define C_BAD 0xff5a5aff
#define C_CURSOR 0xffffffff
#define C_BAR 0x3d7fb8ff
#define C_BLACK 0x000000ff

/* Layout (pixels, 640x480 panel). */
#define HEADER_H 22.0f
#define TOP_Y 24.0f
#define PREVIEW_W 192.0f
#define PREVIEW_H 108.0f
#define LAYERS_Y 138.0f
#define LAYER_H 58.0f
#define STRIP_X 6.0f
#define STRIP_W 144.0f
#define SLOTS_X 154.0f
#define SLOT_PITCH 60.0f
#define SLOT_W 58.0f
#define COLROW_Y (LAYERS_Y + LAYER_H * TV_LAYERS)
#define COLROW_H 18.0f
#define INSPECT_Y (COLROW_Y + COLROW_H + 2.0f)
#define FOOTER_H 20.0f

#define THUMB_W 64
#define THUMB_H 36
#define MAX_THUMBS 256 /* 2.3 MB of textures; when full, the one unused longest goes */
#define MAX_ITEMS 1024
#define MAX_DIRS 64 /* folders shown in one list */
#define DIR_LEN 32  /* one folder name */
#define CAT_LEN 72  /* a path of folder names: "video/news" */
#define BROWSER_ROWS 16
#define SLOTS_SHOWN 8     /* columns of the grid the panel has room for */
#define SHOW_ROWS 12      /* rows of the show menu */
#define SHOW_FIXED 6      /* its rows above the list of shows: save, save as, new, corner pin, video mode, crop */
#define C_SIDE 0x7a5fb8ff /* the crossfader and the layers it moves */
#define CONFIRM_A 1
#define CONFIRM_X 2

enum {
    MODE_GRID = 0,
    MODE_PARAMS,
    MODE_BROWSER,
    MODE_TEXT,
    MODE_SHOWS,
    MODE_NAME,
    MODE_WARP,
    MODE_OUTMODE,
    MODE_FRAME
};
enum { TARGET_SLOT = 0, TARGET_LAYER_FX, TARGET_MASTER_FX };

typedef struct {
    tv_slot_kind kind; /* EMPTY = the "nothing" entry */
    char file[TV_NAME_LEN];
    char label[TV_NAME_LEN];
    char cat[CAT_LEN]; /* the folder it is listed in, as a path ("video/news"); "" = the top list */
} item;

typedef struct {
    char name[TV_NAME_LEN];
    GLuint tex;    /* 0 = no picture (tried and failed, or a generator) */
    unsigned used; /* thumb_clock when it was last asked for */
} thumb;

struct tv_ui {
    tv_app *app;
    tv_nav nav;
    int mode;
    int param_sel;
    int xy_move; /* parameter editor: the D-pad moves the selected X/Y pair */
    /* content browser */
    item items[MAX_ITEMS]; /* everything that can be chosen, sorted by kind, category, label */
    int n_items, b_sel;    /* b_sel = row of the list on screen */
    /* The list on screen: the folders and items directly in the folder b_path. */
    char b_path[CAT_LEN];           /* "" = the top list */
    int rows[MAX_ITEMS + MAX_DIRS]; /* >= 0: index into items; < 0: folder -(k + 1) of dirs */
    int n_rows;
    char dirs[MAX_DIRS][DIR_LEN];
    int dir_count[MAX_DIRS]; /* items in the folder, at any depth */
    int n_dirs;
    char last_cat[3][CAT_LEN]; /* per target: the category last taken from */
    int b_target, b_layer, b_index;
    int menu_combo;               /* another button was pressed while Menu was held */
    int slice_held;               /* 1 + the note key of the beat slicer that A is holding down, 0 = none */
    int kb_row, kb_col, kb_layer; /* text keyboard: cursor, and bit 0 capitals, bit 1 accents */
    int col_first;                /* first column shown: the grid scrolls sideways */
    GLuint preview;               /* this frame's picture of the generator being edited, 0 = show the output */
    /* show menu */
    char shows[TV_SHOWS_MAX][TV_NAME_LEN];
    int n_shows, s_sel;
    int s_confirm;                 /* a second press is awaited: CONFIRM_A, CONFIRM_X, or 0 */
    char name_buf[TV_NAME_LEN];    /* the name being typed for "save as" */
    int warp_coarse;               /* corner pin: big steps */
    tv_outmode om[TV_OUTMODE_MAX]; /* video modes of the show display, read when the list opens */
    int n_om, om_sel;              /* om_sel 0 = "leave it to the system", i + 1 = om[i] */
    int thumb_budget;              /* clip thumbnails that may still be loaded this frame */
    /* thumbnails of clips, loaded on first use */
    thumb thumbs[MAX_THUMBS];
    int n_thumbs;
    unsigned thumb_clock; /* counts the requests for thumbnails */
};

tv_ui *tv_ui_create(tv_app *app)
{
    tv_ui *ui = calloc(1, sizeof *ui);
    if (ui) {
        ui->app = app;
        tv_nav_init(&ui->nav);
    }
    return ui;
}

void tv_ui_destroy(tv_ui *ui)
{
    if (!ui) {
        return;
    }
    for (int i = 0; i < ui->n_thumbs; i++) {
        if (ui->thumbs[i].tex) {
            glDeleteTextures(1, &ui->thumbs[i].tex);
        }
    }
    free(ui);
}

/* ---- helpers -------------------------------------------------------- */

/* Copies src into dst, cut at a UTF-8 character boundary so that it fits
 * max_w pixels in the given font. */
static void fit_text(tv_font font, const char *src, float max_w, char *dst, size_t cap)
{
    snprintf(dst, cap, "%s", src);
    size_t n = strlen(dst);
    while (n > 0 && tv_draw_text_width(font, dst) > max_w) {
        n--;
        while (n > 0 && ((unsigned char)dst[n] & 0xC0) == 0x80) {
            n--; /* do not cut inside a multi-byte character */
        }
        dst[n] = 0;
    }
}

static void text_fit(tv_font font, float x, float y, float max_w, const char *s, uint32_t col)
{
    char buf[128];
    fit_text(font, s, max_w, buf, sizeof buf);
    tv_draw_text(font, x, y, buf, col);
}

static void cursor_frame(float x, float y, float w, float h)
{
    tv_draw_frame(x - 1, y - 1, w + 2, h + 2, 2, C_CURSOR);
}

/* A horizontal value bar with a label inside. */
static void bar(float x, float y, float w, float h, float value, uint32_t col, const char *label, int focused)
{
    tv_draw_rect(x, y, w, h, C_CELL);
    if (value > 0.0f) {
        tv_draw_rect(x, y, w * (value > 1.0f ? 1.0f : value), h, col);
    }
    if (label) {
        text_fit(TV_FONT_SMALL, x + 3, y + (h - 15) * 0.5f, w - 6, label, C_TEXT);
    }
    if (focused) {
        cursor_frame(x, y, w, h);
    }
}

/* Display name of a shader file: its @name, or the file name if unknown. */
static const char *shader_label(const tv_ui *ui, tv_shader_type type, const char *file)
{
    int idx = tv_shaderlib_find(&ui->app->lib, type, file);
    return idx >= 0 ? ui->app->lib.items[idx].meta.name : file;
}

static const char *slot_label(const tv_ui *ui, const tv_slot *s)
{
    if (s->kind == TV_SLOT_CLIP && tv_camera_is_name(s->name)) {
        static char label[24]; /* frame loop only */
        snprintf(label, sizeof label, "Camera %.4s", s->name + strlen(TV_CAMERA_PREFIX));
        return label;
    }
    if (s->kind == TV_SLOT_SOURCE && s->text[0]) {
        return s->text; /* a text generator: what it says tells more than its name */
    }
    if (s->kind == TV_SLOT_CLIP && strchr(s->name, '/')) {
        /* A clip in a folder: the label is short, so it shows the file's name,
         * and without the start that the browser groups such clips by
         * ("video/news_apollo11_1.mov" -> "apollo11_1.mov"). */
        const char *file = strrchr(s->name, '/') + 1;
        const char *rest = strchr(file, '_');
        return rest && strlen(rest + 1) >= 3 ? rest + 1 : file;
    }
    return s->kind == TV_SLOT_SOURCE ? shader_label(ui, TV_SHADER_SOURCE, s->name) : s->name;
}

/* The thumbnail texture of a clip, loading it on first request: the .jpg the
 * converter wrote next to the clip, else the clip's own first frame. */
static GLuint clip_thumb(tv_ui *ui, const char *name)
{
    if (tv_camera_is_name(name)) {
        return 0; /* a camera has no still picture, and must not be opened for one */
    }
    ui->thumb_clock++;
    int oldest = 0;
    for (int i = 0; i < ui->n_thumbs; i++) {
        if (!strcmp(ui->thumbs[i].name, name)) {
            ui->thumbs[i].used = ui->thumb_clock;
            return ui->thumbs[i].tex;
        }
        if (ui->thumb_clock - ui->thumbs[i].used > ui->thumb_clock - ui->thumbs[oldest].used) {
            oldest = i;
        }
    }
    if (ui->thumb_budget <= 0) {
        return 0; /* enough loading for this frame: a later frame asks again */
    }
    ui->thumb_budget--;
    thumb *t;
    if (ui->n_thumbs < MAX_THUMBS) {
        t = &ui->thumbs[ui->n_thumbs++];
    } else {
        /* Full: the picture not asked for the longest makes room. A show has
         * more slots than the grid shows at once, and the browser lists
         * hundreds of clips, so "loaded once, kept for good" ran out. */
        t = &ui->thumbs[oldest];
        if (t->tex) {
            glDeleteTextures(1, &t->tex);
        }
    }
    snprintf(t->name, sizeof t->name, "%s", name);
    t->tex = 0;
    t->used = ui->thumb_clock;
    static uint8_t px[THUMB_W * THUMB_H * 4];
    char path[700], base[TV_NAME_LEN];
    snprintf(base, sizeof base, "%s", name);
    char *dot = strrchr(base, '.');
    if (dot) {
        *dot = 0;
    }
    snprintf(path, sizeof path, "%s/%s.jpg", ui->app->clip_dir, base);
    int ok = tv_thumb_load(path, THUMB_W, THUMB_H, px) == 0;
    if (!ok) {
        snprintf(path, sizeof path, "%s/%s", ui->app->clip_dir, name);
        ok = tv_thumb_load(path, THUMB_W, THUMB_H, px) == 0;
    }
    if (ok) {
        glGenTextures(1, &t->tex);
        glBindTexture(GL_TEXTURE_2D, t->tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, THUMB_W, THUMB_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    return t->tex;
}

/* What the parameter editor addresses for the current cursor position: an
 * effect if the cursor is on an effect cell, else the generator in the slot
 * under the cursor, else whatever tv_control_focus() picks for the layer.
 * Returns the stored values and the shader, or NULL. */
static float *focus(tv_ui *ui, const tv_shader **shader)
{
    tv_app *a = ui->app;
    tv_deck *d = &a->deck;
    const char *name = NULL;
    float *params = NULL;
    tv_shader_type type = TV_SHADER_EFFECT;
    int layer = tv_nav_layer(&ui->nav);
    if (tv_nav_is_master(&ui->nav)) {
        int i = ui->nav.cell - TV_MASTER_FX1;
        if (i >= 0 && i < TV_MASTER_FX && d->master_fx[i].name[0]) {
            name = d->master_fx[i].name;
            params = d->master_fx[i].params;
        }
    } else if (layer >= 0) {
        int strip = tv_nav_strip(&ui->nav), col = tv_nav_column(&ui->nav);
        tv_layer *l = &d->layers[layer];
        if (strip == TV_STRIP_FX1 || strip == TV_STRIP_FX2) {
            tv_fx *f = &l->fx[strip - TV_STRIP_FX1];
            if (f->name[0]) {
                name = f->name;
                params = f->params;
            }
        } else if (col >= 0 && l->slots[col].kind == TV_SLOT_SOURCE) {
            name = l->slots[col].name;
            params = l->slots[col].params;
            type = TV_SHADER_SOURCE;
        } else {
            int is_fx = 0;
            params = tv_control_focus(d, layer, &is_fx, &name);
            type = is_fx ? TV_SHADER_EFFECT : TV_SHADER_SOURCE;
        }
    }
    if (!params || !name) {
        return NULL;
    }
    int idx = tv_shaderlib_find(&a->lib, type, name);
    if (idx < 0) {
        return NULL;
    }
    *shader = &a->lib.items[idx];
    return params;
}

/* Keeps the cursor and the scrolled window in step with the grid's width
 * (the web page can change it too), and tells the MIDI controller which eight
 * columns its pads stand for: the ones on screen. */
static void sync_columns(tv_ui *ui)
{
    tv_app *a = ui->app;
    int columns = a->deck.columns;
    tv_nav_set_columns(&ui->nav, columns);
    int col = tv_nav_is_add(&ui->nav) ? columns : tv_nav_column(&ui->nav);
    if (col >= 0) {
        if (col < ui->col_first) {
            ui->col_first = col;
        } else if (col >= ui->col_first + SLOTS_SHOWN) {
            ui->col_first = col - SLOTS_SHOWN + 1;
        }
    }
    int last = (tv_nav_is_add(&ui->nav) ? columns + 1 : columns) - SLOTS_SHOWN;
    if (ui->col_first > last) {
        ui->col_first = last;
    }
    if (ui->col_first < 0) {
        ui->col_first = 0;
    }
    a->ctl.column_offset = ui->col_first;
}

/* The generator whose parameters or text are being edited while it is not on
 * air: the one worth a preview. Returns 1 and its place, else 0. */
static int preview_slot(const tv_ui *ui, int *layer_out, int *col_out)
{
    const tv_deck *d = &ui->app->deck;
    int layer = tv_nav_layer(&ui->nav), col = tv_nav_column(&ui->nav);
    if ((ui->mode != MODE_PARAMS && ui->mode != MODE_TEXT) || layer < 0 || col < 0 || col >= d->columns) {
        return 0;
    }
    if (d->layers[layer].slots[col].kind != TV_SLOT_SOURCE || d->layers[layer].active == col) {
        return 0;
    }
    *layer_out = layer;
    *col_out = col;
    return 1;
}

/* ---- content browser ------------------------------------------------- */

static int has_video_ext(const char *name)
{
    static const char *const exts[] = {".mov", ".mp4", ".mkv", ".avi", ".m4v", ".webm"};
    const char *dot = strrchr(name, '.');
    if (!dot) {
        return 0;
    }
    for (size_t i = 0; i < sizeof exts / sizeof exts[0]; i++) {
        if (strcasecmp(dot, exts[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

static int cmp_items(const void *a, const void *b)
{
    const item *x = a, *y = b;
    if (x->kind != y->kind) {
        return (int)x->kind - (int)y->kind; /* nothing, clips, generators */
    }
    int c = strcasecmp(x->cat, y->cat);
    return c ? c : strcasecmp(x->label, y->label);
}

static void add_item(tv_ui *ui, tv_slot_kind kind, const char *file, const char *label, const char *cat)
{
    if (ui->n_items >= MAX_ITEMS) {
        return;
    }
    item *it = &ui->items[ui->n_items++];
    it->kind = kind;
    snprintf(it->file, sizeof it->file, "%s", file);
    snprintf(it->label, sizeof it->label, "%s", label);
    snprintf(it->cat, sizeof it->cat, "%s", cat);
}

/* If `cat` is the folder `path` or lies inside it, returns the rest of it
 * ("" for the folder itself, "news" for "video/news" in "video"); else NULL. */
static const char *inside(const char *cat, const char *path)
{
    size_t n = strlen(path);
    if (n == 0) {
        return cat;
    }
    if (strncmp(cat, path, n) != 0 || (cat[n] != 0 && cat[n] != '/')) {
        return NULL;
    }
    return cat[n] ? cat + n + 1 : cat + n;
}

/* Fills the list on screen for the folder b_path: the "nothing" entry (top
 * list only), then the folders in it, then the items directly in it. */
static void build_rows(tv_ui *ui)
{
    ui->n_rows = ui->n_dirs = 0;
    for (int pass = 0; pass < 3; pass++) {
        for (int i = 0; i < ui->n_items; i++) {
            const item *it = &ui->items[i];
            const char *rest = inside(it->cat, ui->b_path);
            if (!rest) {
                continue;
            }
            if (rest[0] == 0) {
                if ((pass == 0) == (it->kind == TV_SLOT_EMPTY) && pass != 1) {
                    ui->rows[ui->n_rows++] = i;
                }
                continue;
            }
            if (pass != 1) {
                continue;
            }
            char name[DIR_LEN];
            snprintf(name, sizeof name, "%.*s", (int)strcspn(rest, "/"), rest);
            int k = 0;
            while (k < ui->n_dirs && strcmp(ui->dirs[k], name) != 0) {
                k++;
            }
            if (k == ui->n_dirs) {
                if (ui->n_dirs >= MAX_DIRS) {
                    continue;
                }
                snprintf(ui->dirs[ui->n_dirs++], DIR_LEN, "%s", name);
                ui->dir_count[k] = 0;
                ui->rows[ui->n_rows++] = -(k + 1);
            }
            ui->dir_count[k]++;
        }
    }
    if (ui->b_sel >= ui->n_rows) {
        ui->b_sel = ui->n_rows > 0 ? ui->n_rows - 1 : 0;
    }
}

/* The item in a row of the list, or NULL if the row is a folder. */
static const item *browser_item(const tv_ui *ui, int row)
{
    return row >= 0 && row < ui->n_rows && ui->rows[row] >= 0 ? &ui->items[ui->rows[row]] : NULL;
}

/* Index into dirs of the folder in a row, or -1 if the row is an item. */
static int browser_dir(const tv_ui *ui, int row)
{
    return row >= 0 && row < ui->n_rows && ui->rows[row] < 0 ? -ui->rows[row] - 1 : -1;
}

/* Clips of one folder. `sub` is "" for the clip folder itself, else the name
 * of a folder inside it; its clips are named "sub/file" and listed in it.
 * A folder with more clips than fit on one page is divided further by the start
 * of the clips' names, up to the first "_": "news_apollo11_1.mov" is listed in
 * "news" inside the folder, if at least two clips start that way. */
static void add_clips(tv_ui *ui, const char *sub)
{
    char path[700];
    int from = ui->n_items;
    snprintf(path, sizeof path, "%s%s%s", ui->app->clip_dir, sub[0] ? "/" : "", sub);
    DIR *d = opendir(path);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        char file[CAT_LEN + 300];
        snprintf(file, sizeof file, "%s%s%s", sub, sub[0] ? "/" : "", e->d_name);
        if (e->d_name[0] != '.' && has_video_ext(e->d_name) && strlen(file) < TV_NAME_LEN) {
            add_item(ui, TV_SLOT_CLIP, file, e->d_name, sub[0] ? sub : "Clips");
        }
    }
    if (d) {
        closedir(d);
    }
    int to = ui->n_items;
    if (to - from <= BROWSER_ROWS) {
        return;
    }
    for (int i = from; i < to; i++) {
        item *it = &ui->items[i];
        const char *us = strchr(it->label, '_');
        size_t len = us ? (size_t)(us - it->label) : 0;
        int shared = 0;
        for (int k = from; k < to && len > 0 && len < DIR_LEN && !shared; k++) {
            shared = k != i && !strncasecmp(ui->items[k].label, it->label, len + 1);
        }
        if (shared) {
            snprintf(it->cat, sizeof it->cat, "%s%s%.*s", sub, sub[0] ? "/" : "", (int)len, it->label);
        }
    }
}

/* Shaders are grouped by the start of their file name. */
static const char *shader_cat(const char *file, int effect)
{
    if (!strncmp(file, "retro_", 6)) {
        return effect ? "Retro effects" : "Retro";
    }
    if (!strncmp(file, "map_", 4)) {
        return "Mapping";
    }
    return effect ? "Effects" : "Generators";
}

static void open_browser(tv_ui *ui, int target, int layer, int index)
{
    tv_app *a = ui->app;
    const char *current = "";
    ui->n_items = 0;
    ui->b_target = target;
    ui->b_layer = layer;
    ui->b_index = index;
    if (target == TARGET_SLOT) {
        add_item(ui, TV_SLOT_EMPTY, "", "(empty slot)", "");
        add_clips(ui, "");
        DIR *d = opendir(a->clip_dir);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (e->d_name[0] != '.' && e->d_type == DT_DIR && strlen(e->d_name) < DIR_LEN) {
                add_clips(ui, e->d_name);
            }
        }
        if (d) {
            closedir(d);
        }
        tv_camera cams[TV_CAMERA_MAX];
        int n_cams = tv_camera_list(cams, TV_CAMERA_MAX);
        for (int i = 0; i < n_cams; i++) {
            char label[64];
            snprintf(label, sizeof label, "Camera: %.50s", cams[i].label);
            add_item(ui, TV_SLOT_CLIP, cams[i].name, label, "Cameras");
        }
        for (int i = 0; i < a->lib.count; i++) {
            const tv_shader *s = &a->lib.items[i];
            if (s->meta.type == TV_SHADER_SOURCE && !s->missing) {
                add_item(ui, TV_SLOT_SOURCE, s->file, s->meta.name, shader_cat(s->file, 0));
            }
        }
        current = a->deck.layers[layer].slots[index].name;
    } else {
        add_item(ui, TV_SLOT_EMPTY, "", "(no effect)", "");
        for (int i = 0; i < a->lib.count; i++) {
            const tv_shader *s = &a->lib.items[i];
            if (s->meta.type == TV_SHADER_EFFECT && !s->missing) {
                add_item(ui, TV_SLOT_SOURCE, s->file, s->meta.name, shader_cat(s->file, 1));
            }
        }
        current = target == TARGET_MASTER_FX ? a->deck.master_fx[index].name : a->deck.layers[layer].fx[index].name;
    }
    qsort(ui->items, (size_t)ui->n_items, sizeof ui->items[0], cmp_items);
    if (ui->n_items <= BROWSER_ROWS) {
        for (int i = 0; i < ui->n_items; i++) {
            ui->items[i].cat[0] = 0; /* everything fits on one page: no folders */
        }
    }
    /* Open where the slot's present content is; with an empty slot, in the
     * folder last taken from; otherwise at the top list. */
    const char *want = ui->last_cat[target];
    for (int i = 0; i < ui->n_items; i++) {
        if (current[0] && !strcmp(ui->items[i].file, current)) {
            want = ui->items[i].cat;
        }
    }
    snprintf(ui->b_path, sizeof ui->b_path, "%s", want);
    ui->b_sel = 0;
    build_rows(ui);
    if (ui->n_rows == 0) {
        ui->b_path[0] = 0; /* that folder is gone */
        build_rows(ui);
    }
    for (int r = 0; r < ui->n_rows && current[0]; r++) {
        const item *it = browser_item(ui, r);
        if (it && !strcmp(it->file, current)) {
            ui->b_sel = r;
        }
    }
    ui->mode = MODE_BROWSER;
}

static void browser_take(tv_ui *ui, double now)
{
    tv_app *a = ui->app;
    tv_deck *d = &a->deck;
    const item *it = browser_item(ui, ui->b_sel);
    if (!it) {
        return;
    }
    memmove(ui->last_cat[ui->b_target], it->cat, CAT_LEN);
    if (ui->b_target == TARGET_SLOT) {
        tv_layer *l = &d->layers[ui->b_layer];
        int was_active = l->active == ui->b_index;
        tv_deck_set_slot(d, ui->b_layer, ui->b_index, it->kind, it->file);
        if (was_active) {
            /* The slot on air was replaced: play the new content, or stop. */
            if (it->kind == TV_SLOT_EMPTY) {
                tv_deck_clear_layer(d, ui->b_layer, now);
            } else {
                tv_deck_trigger(d, ui->b_layer, ui->b_index, now);
            }
        }
    } else {
        tv_fx *f =
            ui->b_target == TARGET_MASTER_FX ? &d->master_fx[ui->b_index] : &d->layers[ui->b_layer].fx[ui->b_index];
        snprintf(f->name, sizeof f->name, "%s", it->file);
        f->enabled = it->kind != TV_SLOT_EMPTY;
        for (int i = 0; i < TV_FX_PARAMS; i++) {
            f->params[i] = TV_PARAM_DEFAULT;
        }
    }
    ui->mode = MODE_GRID;
}

/* ---- buttons ---------------------------------------------------------- */

static void apply(tv_ui *ui, tv_ctl_kind kind, int a, int b, float value, double now)
{
    tv_ctl c = {kind, a, b};
    tv_control_apply(&ui->app->ctl, &c, value, now);
    tv_app_after_control(ui->app, now);
}

static float clamp01(float v)
{
    return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
}

/* L1/R1 in the grid: change the value the cursor is on. */
static void adjust(tv_ui *ui, int dir, double now)
{
    tv_deck *d = &ui->app->deck;
    int layer = tv_nav_layer(&ui->nav);
    float step = 0.04f * (float)dir;
    if (tv_nav_is_master(&ui->nav) || tv_nav_is_columns(&ui->nav)) {
        if (ui->nav.cell == TV_MASTER_CROSSFADE && tv_nav_is_master(&ui->nav)) {
            apply(ui, TV_CTL_CROSSFADE, 0, 0, clamp01(d->crossfade + step), now);
        } else {
            apply(ui, TV_CTL_MASTER, 0, 0, clamp01(d->master + step), now);
        }
        return;
    }
    if (layer < 0) {
        return;
    }
    int strip = tv_nav_strip(&ui->nav);
    if (strip == TV_STRIP_BLEND) {
        apply(ui, TV_CTL_BLEND_STEP, layer, dir, 1.0f, now);
    } else if (strip == TV_STRIP_TRANSITION) {
        tv_deck_set_transition(d, layer, d->layers[layer].transition + 0.1f * (float)dir);
    } else {
        apply(ui, TV_CTL_OPACITY, layer, 0, clamp01(d->layers[layer].opacity + step), now);
    }
}

/* Menu+Y: bind the next MIDI note or controller to what the cursor is on. */
static void midi_learn(tv_ui *ui, double now)
{
    tv_app *a = ui->app;
    tv_ctl c = {TV_CTL_NONE, 0, 0};
    int layer = tv_nav_layer(&ui->nav), col = tv_nav_column(&ui->nav), strip = tv_nav_strip(&ui->nav);
    if (ui->mode == MODE_PARAMS) {
        c.kind = TV_CTL_PARAM;
        c.a = ui->param_sel;
    } else if (tv_nav_is_columns(&ui->nav)) {
        if (col >= 0) { /* not the "+" cell */
            c.kind = TV_CTL_TRIGGER_COLUMN;
            c.a = col - ui->col_first; /* a pad stands for a column on screen, see sync_columns() */
        }
    } else if (tv_nav_slice_step(&ui->nav) >= 0) {
        c.kind = TV_CTL_SLICE; /* a pad then works like the key: held = on */
        c.a = tv_nav_slice_step(&ui->nav);
    } else if (tv_nav_slice_layer(&ui->nav) >= 0) {
        c.kind = TV_CTL_SLICE_LAYER;
        c.a = tv_nav_slice_layer(&ui->nav);
    } else if (tv_nav_is_master(&ui->nav)) {
        if (ui->nav.cell == TV_MASTER_LEVEL) {
            c.kind = TV_CTL_MASTER;
        } else if (ui->nav.cell == TV_MASTER_CROSSFADE) {
            c.kind = TV_CTL_CROSSFADE;
        } else {
            c.kind = TV_CTL_FX_TOGGLE;
            c.a = -1;
            c.b = ui->nav.cell - TV_MASTER_FX1;
        }
    } else if (col >= 0) {
        c.kind = TV_CTL_TRIGGER;
        c.a = layer;
        c.b = col - ui->col_first;
    } else if (strip == TV_STRIP_OPACITY) {
        c.kind = TV_CTL_OPACITY;
        c.a = layer;
    } else if (strip == TV_STRIP_BLEND) {
        c.kind = TV_CTL_BLEND_STEP;
        c.a = layer;
        c.b = 1;
    } else if (strip == TV_STRIP_FX1 || strip == TV_STRIP_FX2) {
        c.kind = TV_CTL_FX_TOGGLE;
        c.a = layer;
        c.b = strip - TV_STRIP_FX1;
    } else if (strip == TV_STRIP_TRANSITION) {
        c.kind = TV_CTL_TRANSITION;
        c.a = layer;
    }
    if (c.kind == TV_CTL_NONE) {
        if (!a->midi) {
            tv_app_notify(a, now, "MIDI not available");
        }
        return;
    }
    char osc_desc[TV_OSC_ADDR_LEN + 32];
    int has_osc = 0;
    if (ui->mode == MODE_PARAMS) {
        if (tv_nav_is_master(&ui->nav) && ui->nav.cell >= TV_MASTER_FX1 &&
            ui->nav.cell - TV_MASTER_FX1 < TV_MASTER_FX) {
            has_osc = tv_osc_describe_param(osc_desc, sizeof osc_desc, TV_OSC_PARAM_MASTER_FX,
                                            ui->nav.cell - TV_MASTER_FX1, 0, ui->param_sel) > 0;
        } else if (layer >= 0 && (strip == TV_STRIP_FX1 || strip == TV_STRIP_FX2)) {
            has_osc = tv_osc_describe_param(osc_desc, sizeof osc_desc, TV_OSC_PARAM_LAYER_FX, layer,
                                            strip - TV_STRIP_FX1, ui->param_sel) > 0;
        } else if (layer >= 0 && col >= 0 && a->deck.layers[layer].slots[col].kind == TV_SLOT_SOURCE) {
            has_osc =
                tv_osc_describe_param(osc_desc, sizeof osc_desc, TV_OSC_PARAM_SLOT, layer, col, ui->param_sel) > 0;
        } else if (layer >= 0) {
            const tv_layer *l = &a->deck.layers[layer];
            if (l->active >= 0 && l->slots[l->active].kind == TV_SLOT_SOURCE) {
                has_osc = tv_osc_describe_param(osc_desc, sizeof osc_desc, TV_OSC_PARAM_SLOT, layer, l->active,
                                                ui->param_sel) > 0;
            } else {
                for (int fi = 0; fi < TV_LAYER_FX; fi++) {
                    if (l->fx[fi].name[0]) {
                        has_osc = tv_osc_describe_param(osc_desc, sizeof osc_desc, TV_OSC_PARAM_LAYER_FX, layer, fi,
                                                        ui->param_sel) > 0;
                        break;
                    }
                }
            }
            if (!has_osc) {
                has_osc = tv_osc_describe_param(osc_desc, sizeof osc_desc, TV_OSC_PARAM_FOCUS, 0, 0, ui->param_sel) > 0;
            }
        }
    } else {
        /* OSC addresses use the real column index, not the screen-relative MIDI offset. */
        tv_ctl osc_c = c;
        if (osc_c.kind == TV_CTL_TRIGGER_COLUMN) {
            osc_c.a = col;
        } else if (osc_c.kind == TV_CTL_TRIGGER) {
            osc_c.b = col;
        }
        has_osc = tv_osc_describe(osc_desc, sizeof osc_desc, osc_c) > 0;
    }
    char msg[160];
    if (!a->midi) {
        if (has_osc) {
            snprintf(msg, sizeof msg, "OSC %s", osc_desc);
            tv_app_notify(a, now, msg);
        } else {
            tv_app_notify(a, now, "MIDI not available");
        }
    } else {
        tv_midi_learn(a->midi, c);
        if (has_osc) {
            snprintf(msg, sizeof msg, "MIDI learn | %s", osc_desc);
            tv_app_notify(a, now, msg);
        } else {
            tv_app_notify(a, now, "MIDI learn: move a control or hit a pad");
        }
    }
}

static void open_shows(tv_ui *ui)
{
    ui->n_shows = tv_app_show_list(ui->app, ui->shows, TV_SHOWS_MAX);
    ui->s_sel = ui->app->show_name[0] ? 0 : 1; /* "save", or "save as" for a show without a name */
    ui->s_confirm = 0;
    ui->mode = MODE_SHOWS;
}

static void grid_button(tv_ui *ui, tv_button b, int menu, double now)
{
    tv_app *a = ui->app;
    tv_deck *d = &a->deck;
    if (ui->slice_held && (b == TV_BTN_LEFT || b == TV_BTN_RIGHT) && tv_nav_slice_step(&ui->nav) >= 0) {
        /* A is down on a note key: the cross plays the keys next to it. The
         * held note moves along with the cursor, without a gap. */
        tv_nav_move(&ui->nav, b == TV_BTN_LEFT ? -1 : 1, 0);
        ui->slice_held = tv_nav_slice_step(&ui->nav) + 1;
        apply(ui, TV_CTL_SLICE, ui->slice_held - 1, 0, 1.0f, now);
        return;
    }
    int layer = tv_nav_layer(&ui->nav), col = tv_nav_column(&ui->nav), strip = tv_nav_strip(&ui->nav);
    switch (b) {
    case TV_BTN_UP:
        tv_nav_move(&ui->nav, 0, -1);
        break;
    case TV_BTN_DOWN:
        tv_nav_move(&ui->nav, 0, 1);
        break;
    case TV_BTN_LEFT:
        tv_nav_move(&ui->nav, -1, 0);
        break;
    case TV_BTN_RIGHT:
        tv_nav_move(&ui->nav, 1, 0);
        break;
    case TV_BTN_A:
        if (menu) {
            open_shows(ui);
        } else if (tv_nav_is_add(&ui->nav)) {
            if (tv_deck_add_column(d) < 0) {
                tv_app_notify(a, now, "Can't add more columns");
            } else {
                /* stay on the "+" cell, which moved one to the right */
                tv_nav_set_columns(&ui->nav, d->columns);
                ui->nav.cell = d->columns < TV_COLUMNS ? d->columns : d->columns - 1;
            }
        } else if (tv_nav_is_columns(&ui->nav)) {
            apply(ui, TV_CTL_TRIGGER_COLUMN, col, 0, 1.0f, now);
        } else if (tv_nav_slice_step(&ui->nav) >= 0) {
            /* a piano key: on until A is let go (tv_ui_release) */
            ui->slice_held = tv_nav_slice_step(&ui->nav) + 1;
            apply(ui, TV_CTL_SLICE, ui->slice_held - 1, 0, 1.0f, now);
        } else if (tv_nav_slice_layer(&ui->nav) >= 0) {
            apply(ui, TV_CTL_SLICE_LAYER, tv_nav_slice_layer(&ui->nav), 0, 1.0f, now);
        } else if (tv_nav_is_master(&ui->nav)) {
            if (ui->nav.cell == TV_MASTER_CROSSFADE) {
                apply(ui, TV_CTL_CROSSFADE, 0, 0, 0.5f, now);
            } else if (ui->nav.cell >= TV_MASTER_FX1) {
                int i = ui->nav.cell - TV_MASTER_FX1;
                if (d->master_fx[i].name[0]) {
                    apply(ui, TV_CTL_FX_TOGGLE, -1, i, 1.0f, now);
                } else {
                    open_browser(ui, TARGET_MASTER_FX, 0, i);
                }
            }
        } else if (col >= 0) {
            if (d->layers[layer].slots[col].kind == TV_SLOT_EMPTY) {
                open_browser(ui, TARGET_SLOT, layer, col);
            } else {
                apply(ui, TV_CTL_TRIGGER, layer, col, 1.0f, now);
            }
        } else if (strip == TV_STRIP_OPACITY) {
            apply(ui, TV_CTL_BYPASS, layer, 0, 1.0f, now);
        } else if (strip == TV_STRIP_BLEND) {
            apply(ui, TV_CTL_BLEND_STEP, layer, 1, 1.0f, now);
        } else if (strip == TV_STRIP_FX1 || strip == TV_STRIP_FX2) {
            int i = strip - TV_STRIP_FX1;
            if (d->layers[layer].fx[i].name[0]) {
                apply(ui, TV_CTL_FX_TOGGLE, layer, i, 1.0f, now);
            } else {
                open_browser(ui, TARGET_LAYER_FX, layer, i);
            }
        } else if (strip == TV_STRIP_TRANSITION) {
            /* step through useful crossfade times */
            static const float steps[] = {0.0f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f};
            float t = d->layers[layer].transition;
            float next = steps[0];
            for (size_t i = 0; i < sizeof steps / sizeof steps[0]; i++) {
                if (steps[i] > t + 0.01f) {
                    next = steps[i];
                    break;
                }
            }
            tv_deck_set_transition(d, layer, next);
        }
        break;
    case TV_BTN_B:
        if (menu) {
            for (int i = 0; i < TV_LAYERS; i++) {
                apply(ui, TV_CTL_CLEAR_LAYER, i, 0, 1.0f, now);
            }
        } else if (layer >= 0) {
            apply(ui, TV_CTL_CLEAR_LAYER, layer, 0, 1.0f, now);
        } else if (tv_nav_is_columns(&ui->nav)) {
            if (tv_deck_remove_column(d)) {
                tv_nav_set_columns(&ui->nav, d->columns);
            } else {
                tv_app_notify(
                    a, now, d->columns <= TV_COLUMNS_MIN ? "Minimum is eight columns" : "Last column is not empty");
            }
        }
        break;
    case TV_BTN_X:
        if (menu) {
            apply(ui, TV_CTL_TAP, 0, 0, 1.0f, now);
        } else if (col >= 0 && layer >= 0) {
            open_browser(ui, TARGET_SLOT, layer, col);
        } else if (strip == TV_STRIP_FX1 || strip == TV_STRIP_FX2) {
            open_browser(ui, TARGET_LAYER_FX, layer, strip - TV_STRIP_FX1);
        } else if (strip == TV_STRIP_TRANSITION) {
            char msg[96];
            apply(ui, TV_CTL_XITION_STEP, layer, 1, 1.0f, now);
            snprintf(msg, sizeof msg, "Layer transition: %s", tv_xition_name(d->layers[layer].xition));
            tv_app_notify(a, now, msg);
        } else if (strip == TV_STRIP_OPACITY) {
            /* which side of the crossfader the layer is on: none, A, B. The
             * control toggles between the named side and none. */
            tv_xfade_side side = d->layers[layer].side;
            apply(ui, TV_CTL_SIDE, layer, side == TV_XFADE_NONE ? TV_XFADE_A : TV_XFADE_B, 1.0f, now);
            side = d->layers[layer].side;
            tv_app_notify(a, now,
                          side == TV_XFADE_A   ? "Layer is on crossfader side A"
                          : side == TV_XFADE_B ? "Layer is on crossfader side B"
                                               : "Layer is off the crossfader");
        } else if (tv_nav_is_master(&ui->nav) && ui->nav.cell >= TV_MASTER_FX1) {
            open_browser(ui, TARGET_MASTER_FX, 0, ui->nav.cell - TV_MASTER_FX1);
        }
        break;
    case TV_BTN_Y: {
        const tv_shader *s = NULL;
        if (menu) {
            midi_learn(ui, now);
        } else if (focus(ui, &s) && s->meta.n_params > 0) {
            ui->mode = MODE_PARAMS;
            ui->xy_move = 0;
            if (ui->param_sel >= s->meta.n_params) {
                ui->param_sel = 0;
            }
        } else {
            tv_app_notify(a, now, "No parameters here");
        }
        break;
    }
    case TV_BTN_L1:
        adjust(ui, -1, now);
        break;
    case TV_BTN_R1:
        adjust(ui, 1, now);
        break;
    case TV_BTN_L2:
        if (layer >= 0) {
            apply(ui, TV_CTL_BLEND_STEP, layer, -1, 1.0f, now);
        }
        break;
    case TV_BTN_R2:
        if (layer >= 0) {
            apply(ui, TV_CTL_BLEND_STEP, layer, 1, 1.0f, now);
        }
        break;
    default:
        break;
    }
}

static tv_slot *text_slot(tv_ui *ui, int *layer_out, int *col_out);

/* Two parameters in a row whose names differ only in a final x and y (ctrx,
 * ctry) are one point: the editor shows them on one line and moves them with
 * the D-pad. Returns 1 if parameters i and i+1 are such a pair. */
static int xy_pair(const tv_shader_meta *m, int i)
{
    if (i < 0 || i + 1 >= m->n_params) {
        return 0;
    }
    const char *x = m->params[i].name, *y = m->params[i + 1].name;
    size_t n = strlen(x);
    return n > 1 && strlen(y) == n && x[n - 1] == 'x' && y[n - 1] == 'y' && strncmp(x, y, n - 1) == 0;
}

static float param_norm(const tv_shader_param *sp, float stored)
{
    return stored < 0.0f ? tv_shader_param_normalised(sp, sp->def) : stored;
}

/* The D-pad moves the point; up is up on the output. */
static void xy_move_button(tv_ui *ui, tv_button b, const tv_shader *s, float *p)
{
    int i = ui->param_sel;
    float step = 1.0f / 64.0f;
    switch (b) {
    case TV_BTN_LEFT:
        p[i] = clamp01(param_norm(&s->meta.params[i], p[i]) - step);
        break;
    case TV_BTN_RIGHT:
        p[i] = clamp01(param_norm(&s->meta.params[i], p[i]) + step);
        break;
    case TV_BTN_DOWN:
        p[i + 1] = clamp01(param_norm(&s->meta.params[i + 1], p[i + 1]) - step);
        break;
    case TV_BTN_UP:
        p[i + 1] = clamp01(param_norm(&s->meta.params[i + 1], p[i + 1]) + step);
        break;
    case TV_BTN_X:
        p[i] = TV_PARAM_DEFAULT;
        p[i + 1] = TV_PARAM_DEFAULT;
        break;
    case TV_BTN_A:
    case TV_BTN_B:
    case TV_BTN_Y:
        ui->xy_move = 0;
        break;
    default:
        break;
    }
}

static void params_button(tv_ui *ui, tv_button b, int menu, double now)
{
    if (menu && b == TV_BTN_Y) {
        midi_learn(ui, now); /* learn the selected parameter */
        return;
    }
    const tv_shader *s = NULL;
    float *p = focus(ui, &s);
    if (!p || s->meta.n_params == 0) {
        ui->mode = MODE_GRID;
        return;
    }
    if (ui->param_sel >= s->meta.n_params) {
        ui->param_sel = s->meta.n_params - 1;
    }
    if (xy_pair(&s->meta, ui->param_sel - 1)) {
        ui->param_sel--; /* the Y of a pair is not a row of its own */
    }
    int pair = xy_pair(&s->meta, ui->param_sel);
    if (ui->xy_move && pair) {
        xy_move_button(ui, b, s, p);
        return;
    }
    ui->xy_move = 0;
    const tv_shader_param *sp = &s->meta.params[ui->param_sel];
    float cur = param_norm(sp, p[ui->param_sel]);
    switch (b) {
    case TV_BTN_UP:
        if (ui->param_sel > 0) {
            ui->param_sel -= xy_pair(&s->meta, ui->param_sel - 2) ? 2 : 1;
        }
        break;
    case TV_BTN_DOWN:
        if (ui->param_sel + (pair ? 2 : 1) < s->meta.n_params) {
            ui->param_sel += pair ? 2 : 1;
        }
        break;
    case TV_BTN_LEFT:
    case TV_BTN_L1:
        p[ui->param_sel] = clamp01(cur - 1.0f / 64.0f);
        break;
    case TV_BTN_RIGHT:
    case TV_BTN_R1:
        p[ui->param_sel] = clamp01(cur + 1.0f / 64.0f);
        break;
    case TV_BTN_L2:
        p[ui->param_sel] = clamp01(cur - 1.0f / 8.0f);
        break;
    case TV_BTN_R2:
        p[ui->param_sel] = clamp01(cur + 1.0f / 8.0f);
        break;
    case TV_BTN_A:
        if (pair) {
            ui->xy_move = 1;
        } else {
            p[ui->param_sel] = TV_PARAM_DEFAULT;
        }
        break;
    case TV_BTN_X:
        if (text_slot(ui, NULL, NULL)) {
            ui->mode = MODE_TEXT;
        }
        break;
    case TV_BTN_B:
    case TV_BTN_Y:
        ui->mode = MODE_GRID;
        break;
    default:
        break;
    }
}

/* ---- the keyboard for text generators ---------------------------------- */

/* Handtop's own on-screen keyboard belongs to its input daemon, which is
 * paused while TurVJ reads the pad directly; so the panel has its own.
 * Four layers of KB_ROWS x KB_COLS keys: small, capital (L1), and the same
 * two with the accented letters (R1). */
#define KB_COLS 11
#define KB_ROWS 4
static const char *const KB_KEYS[4][KB_ROWS * KB_COLS] = {
    {
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "q", "w", "e", "r", "t", "z", "u", "i", "o", "p", "|",
        "a", "s", "d", "f", "g", "h", "j", "k", "l", "!", "?", "y", "x", "c", "v", "b", "n", "m", ",", ".", ":", "'",
    },
    {
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "_", "Q", "W", "E", "R", "T", "Z", "U", "I", "O", "P", "|",
        "A", "S", "D", "F", "G", "H", "J", "K", "L", "!", "?", "Y", "X", "C", "V", "B", "N", "M", ";", "/", "+", "*",
    },
    {
        "ě", "š", "č", "ř", "ž", "ý", "á", "í",  "é", "ú", "ů", "ď", "ť", "ň", "ó", "ä", "ö", "ü", "ô", "ľ", "ĺ", "ŕ",
        "&", "@", "#", "%", "(", ")", "=", "\"", "<", ">", "~", "ß", "ñ", "ç", "ø", "å", "æ", "ł", "đ", "ő", "ű", "°",
    },
    {
        "Ě", "Š", "Č", "Ř", "Ž", "Ý", "Á", "Í",  "É", "Ú", "Ů", "Ď", "Ť", "Ň", "Ó", "Ä", "Ö", "Ü", "Ô", "Ľ", "Ĺ", "Ŕ",
        "&", "@", "#", "%", "(", ")", "=", "\"", "<", ">", "~", "§", "Ñ", "Ç", "Ø", "Å", "Æ", "Ł", "Đ", "Ő", "Ű", "×",
    },
};

/* The slot under the cursor if it holds a text generator, else NULL. */
static tv_slot *text_slot(tv_ui *ui, int *layer_out, int *col_out)
{
    tv_app *a = ui->app;
    int layer = tv_nav_layer(&ui->nav), col = tv_nav_column(&ui->nav);
    if (layer < 0 || col < 0) {
        return NULL;
    }
    tv_slot *s = &a->deck.layers[layer].slots[col];
    int idx = s->kind == TV_SLOT_SOURCE ? tv_shaderlib_find(&a->lib, TV_SHADER_SOURCE, s->name) : -1;
    if (idx < 0 || !a->lib.items[idx].meta.text) {
        return NULL;
    }
    if (layer_out) {
        *layer_out = layer;
        *col_out = col;
    }
    return s;
}

/* One button on the keyboard, editing buf (a string of at most cap - 1
 * bytes). Returns 1 when Y said the text is finished. */
static int kb_button(tv_ui *ui, tv_button b, char *buf, size_t cap, double now)
{
    size_t n = strlen(buf);
    const char *key = KB_KEYS[ui->kb_layer][ui->kb_row * KB_COLS + ui->kb_col];
    switch (b) {
    case TV_BTN_UP:
        ui->kb_row = (ui->kb_row + KB_ROWS - 1) % KB_ROWS;
        break;
    case TV_BTN_DOWN:
        ui->kb_row = (ui->kb_row + 1) % KB_ROWS;
        break;
    case TV_BTN_LEFT:
        ui->kb_col = (ui->kb_col + KB_COLS - 1) % KB_COLS;
        break;
    case TV_BTN_RIGHT:
        ui->kb_col = (ui->kb_col + 1) % KB_COLS;
        break;
    case TV_BTN_A:
    case TV_BTN_X:
        if (b == TV_BTN_X) {
            key = " ";
        }
        if (n + strlen(key) < cap) {
            memcpy(buf + n, key, strlen(key) + 1);
        } else {
            tv_app_notify(ui->app, now, "Text is full");
        }
        break;
    case TV_BTN_B:
        /* one character back: its continuation bytes, then its first byte */
        while (n > 0 && ((unsigned char)buf[n - 1] & 0xC0) == 0x80) {
            n--;
        }
        if (n > 0) {
            n--;
        }
        buf[n] = 0;
        break;
    case TV_BTN_L1:
        ui->kb_layer ^= 1;
        break;
    case TV_BTN_R1:
        ui->kb_layer ^= 2;
        break;
    case TV_BTN_Y:
        return 1;
    default:
        break;
    }
    return 0;
}

static void text_button(tv_ui *ui, tv_button b, double now)
{
    int layer = 0, col = 0;
    tv_slot *s = text_slot(ui, &layer, &col);
    if (!s) {
        ui->mode = MODE_GRID;
        return;
    }
    char buf[TV_TEXT_LEN];
    snprintf(buf, sizeof buf, "%s", s->text);
    if (kb_button(ui, b, buf, sizeof buf, now)) {
        ui->mode = MODE_GRID;
    } else if (strcmp(buf, s->text) != 0) {
        tv_deck_set_text(&ui->app->deck, layer, col, buf);
    }
}

/* Typing the name for "save as": Y saves, an empty name goes back. */
static void name_button(tv_ui *ui, tv_button b, double now)
{
    tv_app *a = ui->app;
    /* at most 40 bytes, as tv_app_show_name() keeps */
    if (!kb_button(ui, b, ui->name_buf, 41, now)) {
        return;
    }
    char clean[TV_NAME_LEN];
    if (tv_app_show_name(ui->name_buf, clean) != 0) {
        ui->mode = MODE_SHOWS;
        return;
    }
    char msg[120];
    int r = tv_app_show_save(a, clean);
    snprintf(msg, sizeof msg, r < 0 ? "Can't save show \"%s\"" : "Show \"%s\" saved", clean);
    tv_app_notify(a, now, msg);
    ui->mode = MODE_GRID;
}

/* ---- the show menu ------------------------------------------------------ */

static void shows_button(tv_ui *ui, tv_button b, double now)
{
    tv_app *a = ui->app;
    int rows = SHOW_FIXED + ui->n_shows;
    const char *show = ui->s_sel >= SHOW_FIXED ? ui->shows[ui->s_sel - SHOW_FIXED] : NULL;
    /* the second press of a button that asked "sure?" */
    int again = (b == TV_BTN_A && ui->s_confirm == CONFIRM_A) || (b == TV_BTN_X && ui->s_confirm == CONFIRM_X);
    char msg[160];
    ui->s_confirm = 0;
    switch (b) {
    case TV_BTN_UP:
        ui->s_sel = (ui->s_sel + rows - 1) % rows;
        break;
    case TV_BTN_DOWN:
        ui->s_sel = (ui->s_sel + 1) % rows;
        break;
    case TV_BTN_A:
        if (ui->s_sel == 0 && a->show_name[0]) {
            int r = tv_app_show_save(a, a->show_name);
            snprintf(msg, sizeof msg, r < 0 ? "Can't save show \"%s\"" : "Show \"%s\" saved", a->show_name);
            tv_app_notify(a, now, msg);
            ui->mode = MODE_GRID;
        } else if (ui->s_sel <= 1) {
            if (ui->n_shows >= TV_SHOWS_MAX) {
                tv_app_notify(a, now, "Show list is full, delete one");
            } else {
                ui->name_buf[0] = 0;
                ui->mode = MODE_NAME;
            }
        } else if (ui->s_sel == 3) {
            a->warp_edit = 0;
            ui->mode = MODE_WARP;
        } else if (ui->s_sel == 5) {
            a->frame_edit = 0;
            ui->mode = MODE_FRAME;
        } else if (ui->s_sel == 4) {
            ui->n_om = tv_app_outmode_list(a, ui->om, TV_OUTMODE_MAX);
            if (ui->n_om == 0) {
                tv_app_notify(a, now, a->out.show ? "Can't read output modes" : "No output connected");
            } else {
                int i = tv_outmode_pick(ui->om, ui->n_om, a->out_w, a->out_h, a->out_hz);
                ui->om_sel = a->out_w > 0 && i >= 0 ? i + 1 : 0;
                ui->mode = MODE_OUTMODE;
            }
        } else if (!again) {
            /* what is on air goes away: ask once more */
            ui->s_confirm = CONFIRM_A;
        } else if (ui->s_sel == 2) {
            tv_app_show_new(a, now);
            tv_app_notify(a, now, "New empty show");
            ui->mode = MODE_GRID;
        } else {
            int r = tv_app_show_load(a, show, now);
            snprintf(msg, sizeof msg, r < 0 ? "Can't load show \"%s\"" : "Show \"%s\" loaded", show);
            tv_app_notify(a, now, msg);
            if (r == 0) {
                ui->mode = MODE_GRID;
            }
        }
        break;
    case TV_BTN_X:
        if (!show) {
            break;
        }
        if (!again) {
            ui->s_confirm = CONFIRM_X;
        } else {
            int r = tv_app_show_delete(a, show);
            snprintf(msg, sizeof msg, r < 0 ? "Can't delete show \"%s\"" : "Show \"%s\" deleted", show);
            tv_app_notify(a, now, msg);
            ui->n_shows = tv_app_show_list(a, ui->shows, TV_SHOWS_MAX);
            if (ui->s_sel >= SHOW_FIXED + ui->n_shows) {
                ui->s_sel = SHOW_FIXED + ui->n_shows - 1;
            }
        }
        break;
    case TV_BTN_B:
    case TV_BTN_Y:
        ui->mode = MODE_GRID;
        break;
    default:
        break;
    }
}

static void draw_shows(tv_ui *ui)
{
    tv_app *a = ui->app;
    float x = 120, y = 60, w = 400, row = 22;
    float h = (float)SHOW_ROWS * row + 54;
    int rows = SHOW_FIXED + ui->n_shows;
    char buf[160];
    tv_draw_rect(x - 4, y - 4, w + 8, h + 8, 0x000000cc);
    tv_draw_rect(x, y, w, h, C_PANEL);
    tv_draw_frame(x, y, w, h, 1, C_DIM);
    tv_draw_text(TV_FONT_BOLD, x + 8, y + 4, "Shows and output", C_ACCENT);
    int first = ui->s_sel - SHOW_ROWS / 2;
    if (first > rows - SHOW_ROWS) {
        first = rows - SHOW_ROWS;
    }
    if (first < 0) {
        first = 0;
    }
    for (int i = first; i < rows && i < first + SHOW_ROWS; i++) {
        float ry = y + 28 + (float)(i - first) * row;
        uint32_t col = C_TEXT;
        if (i == 0) {
            if (a->show_name[0]) {
                snprintf(buf, sizeof buf, "Save \"%s\"", a->show_name);
            } else {
                snprintf(buf, sizeof buf, "Save (show has no name yet)");
            }
        } else if (i == 1) {
            snprintf(buf, sizeof buf, "Save as new show…");
        } else if (i == 2) {
            snprintf(buf, sizeof buf, "New empty show");
        } else if (i == 3) {
            snprintf(buf, sizeof buf, "Output mapping (corner pin)%s",
                     tv_warp_is_identity(&a->warp) ? "" : " (set)");
        } else if (i == 4) {
            if (a->out_w > 0) {
                snprintf(buf, sizeof buf, "Output resolution: forced %dx%d %.0f Hz", a->out_w, a->out_h,
                         (double)a->out_hz);
            } else {
                snprintf(buf, sizeof buf, "Output resolution: system default");
            }
        } else if (i == 5) {
            snprintf(buf, sizeof buf, "Output crop and mask%s",
                     tv_outframe_is_identity(&a->frame) ? "" : " (set)");
        } else {
            const char *name = ui->shows[i - SHOW_FIXED];
            snprintf(buf, sizeof buf, "%s", name);
            col = !strcmp(name, a->show_name) ? C_ACCENT : C_SOURCE;
        }
        if (i == ui->s_sel) {
            tv_draw_rect(x + 2, ry, w - 4, row, 0x2d4f6bff);
        }
        text_fit(TV_FONT_NORMAL, x + 10, ry + 1, w - 20, buf, col);
    }
    const char *note = "Work in progress autosaves; the show changes only when saved.";
    uint32_t note_col = C_DIM;
    if (ui->s_confirm == CONFIRM_A) {
        note = "What is playing goes dark. A again = confirm.";
        note_col = C_WARN;
    } else if (ui->s_confirm == CONFIRM_X) {
        note = "X again = delete show for good.";
        note_col = C_BAD;
    }
    text_fit(TV_FONT_SMALL, x + 10, y + h - 20, w - 20, note, note_col);
}

/* ---- video mode of the output -------------------------------------------- */

static void outmode_button(tv_ui *ui, tv_button b, double now)
{
    tv_app *a = ui->app;
    int rows = ui->n_om + 1;
    char msg[120];
    switch (b) {
    case TV_BTN_UP:
        ui->om_sel = (ui->om_sel + rows - 1) % rows;
        break;
    case TV_BTN_DOWN:
        ui->om_sel = (ui->om_sel + 1) % rows;
        break;
    case TV_BTN_A:
        if (ui->om_sel == 0) {
            snprintf(msg, sizeof msg,
                     tv_app_outmode_set(a, 0, 0, 0.0f) < 0 ? "Can't set output resolution"
                                                           : "Output resolution left to system");
        } else {
            const tv_outmode *m = &ui->om[ui->om_sel - 1];
            snprintf(msg, sizeof msg,
                     tv_app_outmode_set(a, m->w, m->h, m->hz) < 0 ? "Can't set %dx%d %.0f Hz"
                                                                  : "Output forced to %dx%d %.0f Hz",
                     m->w, m->h, (double)m->hz);
        }
        tv_app_notify(a, now, msg);
        ui->mode = MODE_SHOWS;
        break;
    case TV_BTN_B:
    case TV_BTN_Y:
        ui->mode = MODE_SHOWS;
        break;
    default:
        break;
    }
}

static void draw_outmode(tv_ui *ui)
{
    tv_app *a = ui->app;
    float x = 120, y = 60, w = 400, row = 22;
    float h = (float)SHOW_ROWS * row + 54;
    int rows = ui->n_om + 1;
    char buf[120];
    tv_draw_rect(x - 4, y - 4, w + 8, h + 8, 0x000000cc);
    tv_draw_rect(x, y, w, h, C_PANEL);
    tv_draw_frame(x, y, w, h, 1, C_DIM);
    tv_draw_text(TV_FONT_BOLD, x + 8, y + 4, "Output resolution", C_ACCENT);
    int first = ui->om_sel - SHOW_ROWS / 2;
    if (first > rows - SHOW_ROWS) {
        first = rows - SHOW_ROWS;
    }
    if (first < 0) {
        first = 0;
    }
    for (int i = first; i < rows && i < first + SHOW_ROWS; i++) {
        float ry = y + 28 + (float)(i - first) * row;
        uint32_t col = C_TEXT;
        if (i == 0) {
            snprintf(buf, sizeof buf, "System default (don't force)");
            col = a->out_w > 0 ? C_TEXT : C_ACCENT;
        } else {
            const tv_outmode *m = &ui->om[i - 1];
            int wanted = a->out_w == m->w && a->out_h == m->h && fabsf(a->out_hz - m->hz) < 0.6f;
            snprintf(buf, sizeof buf, "%d x %d   %.2f Hz%s%s", m->w, m->h, (double)m->hz, m->current ? "   (now)" : "",
                     m->preferred ? "   (display preferred)" : "");
            col = wanted ? C_ACCENT : C_TEXT;
        }
        if (i == ui->om_sel) {
            tv_draw_rect(x + 2, ry, w - 4, row, 0x2d4f6bff);
        }
        text_fit(TV_FONT_NORMAL, x + 10, ry + 1, w - 20, buf, col);
    }
    text_fit(TV_FONT_SMALL, x + 10, y + h - 20, w - 20,
             "Forced resolution is set on every output connect. The picture drops out briefly.", C_DIM);
}

/* ---- corner pin of the output ------------------------------------------- */

static const char *const WARP_CORNER[4] = {"bottom left", "bottom right", "top right", "top left"};

static void warp_button(tv_ui *ui, tv_button b, double now)
{
    tv_app *a = ui->app;
    tv_warp before = a->warp;
    float step = ui->warp_coarse ? 0.02f : 0.0025f, h[9];
    int c = a->warp_edit < 0 ? 0 : a->warp_edit;
    int again = b == TV_BTN_X && ui->s_confirm == CONFIRM_X;
    ui->s_confirm = 0;
    switch (b) {
    case TV_BTN_UP:
        tv_warp_move(&a->warp, c, 0.0f, step);
        break;
    case TV_BTN_DOWN:
        tv_warp_move(&a->warp, c, 0.0f, -step);
        break;
    case TV_BTN_LEFT:
        tv_warp_move(&a->warp, c, -step, 0.0f);
        break;
    case TV_BTN_RIGHT:
        tv_warp_move(&a->warp, c, step, 0.0f);
        break;
    case TV_BTN_L1:
        a->warp_edit = (c + 3) % 4;
        break;
    case TV_BTN_R1:
        a->warp_edit = (c + 1) % 4;
        break;
    case TV_BTN_Y:
        ui->warp_coarse = !ui->warp_coarse;
        break;
    case TV_BTN_A: {
        /* this corner back to where the straight picture has it */
        tv_warp straight;
        tv_warp_init(&straight);
        a->warp.x[c] = straight.x[c];
        a->warp.y[c] = straight.y[c];
        break;
    }
    case TV_BTN_X:
        if (again) {
            tv_warp_init(&a->warp);
        } else {
            ui->s_confirm = CONFIRM_X;
        }
        break;
    case TV_BTN_B:
        a->warp_edit = -1;
        ui->mode = MODE_GRID;
        tv_app_notify(a, now, tv_app_warp_save(a) < 0 ? "Can't save mapping" : "Output mapping saved");
        return;
    default:
        break;
    }
    /* a shape that cannot be drawn (folded over, or a corner pushed past its
     * neighbour) is refused */
    if (tv_warp_matrix(&a->warp, h) != 0) {
        a->warp = before;
        tv_app_notify(a, now, "Picture can't be folded like that");
    }
}

static void draw_warp(tv_ui *ui)
{
    const tv_app *a = ui->app;
    const tv_warp *w = &a->warp;
    float x = 120, y = 150, bw = 400, bh = 250;
    char buf[160];
    int c = a->warp_edit < 0 ? 0 : a->warp_edit;
    tv_draw_rect(x - 4, y - 4, bw + 8, bh + 8, 0x000000cc);
    tv_draw_rect(x, y, bw, bh, C_PANEL);
    tv_draw_frame(x, y, bw, bh, 1, C_DIM);
    tv_draw_text(TV_FONT_BOLD, x + 8, y + 4, "Output mapping", C_ACCENT);
    snprintf(buf, sizeof buf, "Corner: %s    step: %s", WARP_CORNER[c], ui->warp_coarse ? "coarse" : "fine");
    tv_draw_text(TV_FONT_NORMAL, x + 10, y + 30, buf, C_TEXT);
    /* the screen (dim) and where the picture's corners are on it */
    float sx = x + 110, sy = y + 70, sw = 180, sh = 101;
    tv_draw_frame(sx, sy, sw, sh, 1, C_DIM);
    for (int i = 0; i < 4; i++) {
        float px = sx + w->x[i] * sw, py = sy + (1.0f - w->y[i]) * sh; /* the panel's y grows downwards */
        tv_draw_rect(px - 4, py - 4, 8, 8, i == c ? C_BAD : C_ACCENT);
    }
    snprintf(buf, sizeof buf, "x %.3f   y %.3f", (double)w->x[c], (double)w->y[c]);
    tv_draw_text(TV_FONT_SMALL, x + 10, y + bh - 44, buf, C_DIM);
    const char *note = "Output shows a grid; the red dot is the corner you move.";
    uint32_t note_col = C_DIM;
    if (ui->s_confirm == CONFIRM_X) {
        note = "X again = reset all corners (straight picture).";
        note_col = C_WARN;
    }
    text_fit(TV_FONT_SMALL, x + 10, y + bh - 22, bw - 20, note, note_col);
}

/* ---- crop and mask of the output ----------------------------------------- */

static const char *const FRAME_EDGE[4] = {"left", "right", "bottom", "top"};

static void frame_button(tv_ui *ui, tv_button b, double now)
{
    tv_app *a = ui->app;
    float step = ui->warp_coarse ? 0.02f : 0.0025f;
    int e = a->frame_edit < 0 ? 0 : a->frame_edit;
    int edge = e & 3;
    float amount = tv_outframe_get(&a->frame, e);
    int again = b == TV_BTN_X && ui->s_confirm == CONFIRM_X;
    ui->s_confirm = 0;
    /* The D-pad moves the edge the way it points on the screen: the left edge
     * goes right to cut more, the top edge goes down, and so on. */
    switch (b) {
    case TV_BTN_RIGHT:
        if (edge == TV_EDGE_LEFT || edge == TV_EDGE_RIGHT) {
            tv_outframe_set(&a->frame, e, amount + (edge == TV_EDGE_LEFT ? step : -step));
        }
        break;
    case TV_BTN_LEFT:
        if (edge == TV_EDGE_LEFT || edge == TV_EDGE_RIGHT) {
            tv_outframe_set(&a->frame, e, amount + (edge == TV_EDGE_LEFT ? -step : step));
        }
        break;
    case TV_BTN_UP:
        if (edge == TV_EDGE_BOTTOM || edge == TV_EDGE_TOP) {
            tv_outframe_set(&a->frame, e, amount + (edge == TV_EDGE_BOTTOM ? step : -step));
        }
        break;
    case TV_BTN_DOWN:
        if (edge == TV_EDGE_BOTTOM || edge == TV_EDGE_TOP) {
            tv_outframe_set(&a->frame, e, amount + (edge == TV_EDGE_BOTTOM ? -step : step));
        }
        break;
    case TV_BTN_L1:
        a->frame_edit = (e + TV_OUTFRAME_EDGES - 1) % TV_OUTFRAME_EDGES;
        break;
    case TV_BTN_R1:
        a->frame_edit = (e + 1) % TV_OUTFRAME_EDGES;
        break;
    case TV_BTN_Y:
        ui->warp_coarse = !ui->warp_coarse;
        break;
    case TV_BTN_A:
        tv_outframe_set(&a->frame, e, 0.0f); /* this edge back to the whole picture */
        break;
    case TV_BTN_X:
        if (again) {
            tv_outframe_init(&a->frame);
        } else {
            ui->s_confirm = CONFIRM_X;
        }
        break;
    case TV_BTN_B:
        a->frame_edit = -1;
        ui->mode = MODE_GRID;
        tv_app_notify(a, now,
                      tv_app_frame_save(a) < 0 ? "Can't save crop and mask" : "Output crop and mask saved");
        return;
    default:
        break;
    }
}

static void draw_frame_editor(tv_ui *ui)
{
    const tv_app *a = ui->app;
    const tv_outframe *f = &a->frame;
    float x = 120, y = 130, bw = 400, bh = 290;
    char buf[160];
    int e = a->frame_edit < 0 ? 0 : a->frame_edit;
    tv_draw_rect(x - 4, y - 4, bw + 8, bh + 8, 0x000000cc);
    tv_draw_rect(x, y, bw, bh, C_PANEL);
    tv_draw_frame(x, y, bw, bh, 1, C_DIM);
    tv_draw_text(TV_FONT_BOLD, x + 8, y + 4, "Output crop and mask", C_ACCENT);
    snprintf(buf, sizeof buf, "%s %s    step: %s", e < 4 ? "Crop" : "Mask", FRAME_EDGE[e & 3],
             ui->warp_coarse ? "coarse" : "fine");
    tv_draw_text(TV_FONT_NORMAL, x + 10, y + 30, buf, C_TEXT);
    /* the output (dim frame), what the mask leaves of it (lighter) and, inside
     * that, how much of the picture the crop keeps (accent frame) */
    float sx = x + 110, sy = y + 62, sw = 180, sh = 101;
    float crop[4], mask[4];
    tv_outframe_rects(f, crop, mask);
    tv_draw_rect(sx, sy, sw, sh, 0x000000ff);
    tv_draw_rect(sx + mask[0] * sw, sy + (1.0f - mask[3]) * sh, (mask[2] - mask[0]) * sw, (mask[3] - mask[1]) * sh,
                 0x2a3a4aff);
    tv_draw_frame(sx, sy, sw, sh, 1, C_DIM);
    tv_draw_frame(sx + crop[0] * sw, sy + (1.0f - crop[1] - crop[3]) * sh, crop[2] * sw, crop[3] * sh, 1,
                  e < 4 ? C_BAD : C_ACCENT);
    for (int i = 0; i < TV_OUTFRAME_EDGES; i++) {
        float tx = x + 10 + (float)(i & 3) * 97, ty = y + 176 + (float)(i >> 2) * 36;
        if (i == e) {
            tv_draw_rect(tx - 4, ty - 2, 93, 34, 0x2d4f6bff);
        }
        snprintf(buf, sizeof buf, "%s %s", i < 4 ? "crop" : "mask", FRAME_EDGE[i & 3]);
        tv_draw_text(TV_FONT_SMALL, tx, ty, buf, C_DIM);
        snprintf(buf, sizeof buf, "%.1f %%", (double)tv_outframe_get(f, i) * 100.0);
        tv_draw_text(TV_FONT_NORMAL, tx, ty + 13, buf, i == e ? C_TEXT : C_DIM);
    }
    const char *note = "Crop enlarges the rest of the picture, mask blacks out the edge. Output shows a grid.";
    uint32_t note_col = C_DIM;
    if (ui->s_confirm == CONFIRM_X) {
        note = "X again = reset all (full picture, no mask).";
        note_col = C_WARN;
    }
    text_fit(TV_FONT_SMALL, x + 10, y + bh - 22, bw - 20, note, note_col);
}

static void draw_keyboard(tv_ui *ui, const char *title, const char *text)
{
    float x = 14, y = 150, w = 612, h = 304, kw = 54, kh = 50;
    tv_draw_rect(x - 4, y - 4, w + 8, h + 8, 0x000000cc);
    tv_draw_rect(x, y, w, h, C_PANEL);
    tv_draw_frame(x, y, w, h, 1, C_DIM);
    tv_draw_text(TV_FONT_SMALL, x + 8, y + 4, title, C_ACCENT);
    /* The end of the text is what is being typed: show the tail that fits. */
    char line[TV_TEXT_LEN + 4];
    snprintf(line, sizeof line, "%s_", text);
    const char *tail = line;
    while (*tail && tv_draw_text_width(TV_FONT_BIG, tail) > w - 24) {
        tail++;
        while (((unsigned char)*tail & 0xC0) == 0x80) {
            tail++;
        }
    }
    tv_draw_rect(x + 6, y + 22, w - 12, 38, C_BLACK);
    tv_draw_text(TV_FONT_BIG, x + 12, y + 26, tail, C_TEXT);
    for (int i = 0; i < KB_ROWS * KB_COLS; i++) {
        float kx = x + 9 + (float)(i % KB_COLS) * kw, ky = y + 70 + (float)(i / KB_COLS) * (kh + 6);
        const char *key = KB_KEYS[ui->kb_layer][i];
        int sel = i == ui->kb_row * KB_COLS + ui->kb_col;
        tv_draw_rect(kx, ky, kw - 4, kh, sel ? C_BAR : C_CELL);
        tv_draw_text(TV_FONT_BIG, kx + (kw - 4 - tv_draw_text_width(TV_FONT_BIG, key)) / 2, ky + 10, key,
                     sel ? C_CURSOR : C_TEXT);
        if (sel) {
            tv_draw_frame(kx, ky, kw - 4, kh, 2, C_CURSOR);
        }
    }
}

/* Into the folder in the selected row; or, with leave = 1, out of the open
 * folder, landing on its row in the list above. */
static void browser_step(tv_ui *ui, int leave)
{
    char name[CAT_LEN] = "";
    if (leave) {
        char *slash = strrchr(ui->b_path, '/');
        snprintf(name, sizeof name, "%s", slash ? slash + 1 : ui->b_path);
        *(slash ? slash : ui->b_path) = 0;
    } else {
        size_t n = strlen(ui->b_path);
        snprintf(ui->b_path + n, sizeof ui->b_path - n, "%s%s", n ? "/" : "", ui->dirs[browser_dir(ui, ui->b_sel)]);
    }
    ui->b_sel = 0;
    build_rows(ui);
    for (int r = 0; r < ui->n_rows && leave; r++) {
        int k = browser_dir(ui, r);
        if (k >= 0 && !strcmp(ui->dirs[k], name)) {
            ui->b_sel = r;
        }
    }
}

static void browser_button(tv_ui *ui, tv_button b, double now)
{
    int rows = ui->n_rows;
    switch (b) {
    case TV_BTN_UP:
        if (ui->b_sel > 0) {
            ui->b_sel--;
        }
        break;
    case TV_BTN_DOWN:
        if (ui->b_sel < rows - 1) {
            ui->b_sel++;
        }
        break;
    case TV_BTN_LEFT:
    case TV_BTN_L1:
        ui->b_sel = ui->b_sel > BROWSER_ROWS ? ui->b_sel - BROWSER_ROWS : 0;
        break;
    case TV_BTN_RIGHT:
    case TV_BTN_R1:
        ui->b_sel = ui->b_sel + BROWSER_ROWS < rows ? ui->b_sel + BROWSER_ROWS : rows - 1;
        break;
    case TV_BTN_A:
        if (browser_item(ui, ui->b_sel)) {
            browser_take(ui, now);
        } else if (browser_dir(ui, ui->b_sel) >= 0) {
            browser_step(ui, 0);
        }
        break;
    case TV_BTN_B:
        if (ui->b_path[0]) {
            browser_step(ui, 1);
        } else {
            ui->mode = MODE_GRID;
        }
        break;
    case TV_BTN_X:
        ui->mode = MODE_GRID;
        break;
    default:
        break;
    }
}

void tv_ui_button(tv_ui *ui, tv_button b, const tv_pad_state *pad, double now)
{
    int menu = tv_pad_held(pad, TV_BTN_MENU);
    if (b == TV_BTN_MENU) {
        ui->menu_combo = 0;
    } else if (menu) {
        ui->menu_combo = 1;
    }
    if (b == TV_BTN_SELECT && menu) {
        apply(ui, TV_CTL_BPM_RESET, 0, 0, 1.0f, now);
        tv_app_notify(ui->app, now, "Tempo 120 BPM");
        return;
    }
    /* Panic buttons work in every mode. */
    if (b == TV_BTN_START && !menu) {
        apply(ui, TV_CTL_BLACKOUT, 0, 0, 1.0f, now);
        return;
    }
    if (b == TV_BTN_SELECT) {
        apply(ui, TV_CTL_FREEZE, 0, 0, 1.0f, now);
        return;
    }
    if (ui->mode == MODE_BROWSER) {
        browser_button(ui, b, now);
        if (ui->mode == MODE_GRID && b == TV_BTN_A && text_slot(ui, NULL, NULL)) {
            ui->mode = MODE_TEXT; /* a text generator was just put in: write its text */
        }
    } else if (ui->mode == MODE_TEXT) {
        text_button(ui, b, now);
    } else if (ui->mode == MODE_NAME) {
        name_button(ui, b, now);
    } else if (ui->mode == MODE_SHOWS) {
        shows_button(ui, b, now);
    } else if (ui->mode == MODE_WARP) {
        warp_button(ui, b, now);
    } else if (ui->mode == MODE_FRAME) {
        frame_button(ui, b, now);
    } else if (ui->mode == MODE_OUTMODE) {
        outmode_button(ui, b, now);
    } else if (ui->mode == MODE_PARAMS) {
        params_button(ui, b, menu, now);
    } else {
        grid_button(ui, b, menu, now);
    }
    sync_columns(ui);
    /* The MIDI parameter faders follow the cursor's layer. */
    if (tv_nav_layer(&ui->nav) >= 0) {
        ui->app->ctl.selected_layer = tv_nav_layer(&ui->nav);
    }
}

/* ---- drawing ---------------------------------------------------------- */

static void draw_header(tv_ui *ui, double now)
{
    tv_app *a = ui->app;
    const tv_outputs *o = &a->out;
    char buf[200];
    tv_draw_rect(0, 0, (float)o->ui_w, HEADER_H, C_PANEL);
    tv_draw_text(TV_FONT_BOLD, 6, 1, "TurVJ", C_ACCENT);
    if (o->show) {
        snprintf(buf, sizeof buf, "HDMI %dx%d", o->show_w, o->show_h);
        tv_draw_text(TV_FONT_SMALL, 62, 4, buf, C_TEXT);
    } else {
        tv_draw_text(TV_FONT_SMALL, 62, 4, "HDMI not connected", C_WARN);
    }
    snprintf(buf, sizeof buf, "%.1f BPM", a->tempo.bpm);
    /* the BPM text flashes on the beat; dim and steady while accents are off */
    double beat = tv_tempo_beat(&a->tempo, now);
    tv_draw_text(TV_FONT_SMALL, 190, 4, buf,
                 a->ctl.accents_off                 ? C_DIM
                 : beat - (double)(long)beat < 0.15 ? C_ACCENT
                                                    : C_TEXT);
    if (a->web) {
        snprintf(buf, sizeof buf, "web :%d PIN %s", a->web_port, tv_web_pin(a->web));
        tv_draw_text(TV_FONT_SMALL, 262, 4, buf, a->cues.running ? C_ACCENT : C_DIM);
    }
    snprintf(buf, sizeof buf, "%.0f fps  CPU %.1f  GPU %.1f ms", a->fps, a->cpu_ms, a->gpu_ms);
    tv_draw_text(TV_FONT_SMALL, (float)o->ui_w - tv_draw_text_width(TV_FONT_SMALL, buf) - 6, 4, buf,
                 a->fps > 0 && a->fps < 40 ? C_WARN : C_DIM);
}

static void draw_fx_cell(tv_ui *ui, float x, float y, float w, float h, const tv_fx *f, int focused)
{
    tv_draw_rect(x, y, w, h, f->name[0] && f->enabled ? C_ACCENT : C_CELL);
    if (f->name[0]) {
        text_fit(TV_FONT_SMALL, x + 3, y + (h - 15) * 0.5f, w - 6, shader_label(ui, TV_SHADER_EFFECT, f->name),
                 f->enabled ? C_BLACK : C_DIM);
    } else {
        tv_draw_text(TV_FONT_SMALL, x + 3, y + (h - 15) * 0.5f, "fx", 0x555b66ff);
    }
    if (focused) {
        cursor_frame(x, y, w, h);
    }
}

static void draw_top(tv_ui *ui, double now)
{
    tv_app *a = ui->app;
    const tv_deck *d = &a->deck;
    char buf[160];
    int on_master = tv_nav_is_master(&ui->nav) && ui->mode != MODE_BROWSER && ui->mode != MODE_SHOWS;
    if (ui->preview) {
        /* the generator being edited, which is not on air */
        tv_draw_frame(4, TOP_Y - 2, PREVIEW_W + 4, PREVIEW_H + 4, 2, C_SOURCE);
        tv_draw_texture(ui->preview, 6, TOP_Y, PREVIEW_W, PREVIEW_H, 0);
        tv_draw_rect(6, TOP_Y, 58, 16, 0x000000b0);
        tv_draw_text(TV_FONT_SMALL, 9, TOP_Y, "PREVIEW", C_SOURCE);
    } else {
        /* the composition as the engine made it (before master/blackout) */
        tv_draw_frame(5, TOP_Y - 1, PREVIEW_W + 2, PREVIEW_H + 2, 1, d->blackout ? C_BAD : C_DIM);
        tv_draw_texture(tv_engine_texture(a->engine), 6, TOP_Y, PREVIEW_W, PREVIEW_H, 0);
    }

    /* Right of the preview, top to bottom: master level and crossfader,
     * master effects, the beat slicer (which layers, then the note keys), and
     * one line of status. */
    float x = 206, w = 428;
    snprintf(buf, sizeof buf, "MASTER %d %%", (int)(d->master * 100.0f + 0.5f));
    bar(x, TOP_Y, w * 0.5f - 2, 18, d->master, C_BAR, buf, on_master && ui->nav.cell == TV_MASTER_LEVEL);
    snprintf(buf, sizeof buf, "A %s B",
             d->crossfade < 0.49f   ? "\xE2\x86\x90"
             : d->crossfade > 0.51f ? "\xE2\x86\x92"
                                    : "=");
    bar(x + w * 0.5f + 2, TOP_Y, w * 0.5f - 2, 18, d->crossfade, C_SIDE, buf,
        on_master && ui->nav.cell == TV_MASTER_CROSSFADE);
    tv_draw_text(TV_FONT_SMALL, x, TOP_Y + 23, "Master fx", C_DIM);
    draw_fx_cell(ui, x + 70, TOP_Y + 21, 172, 18, &d->master_fx[0], on_master && ui->nav.cell == TV_MASTER_FX1);
    draw_fx_cell(ui, x + 246, TOP_Y + 21, 172, 18, &d->master_fx[1], on_master && ui->nav.cell == TV_MASTER_FX2);

    /* The beat slicer: a toggle per layer, and under them the notes. A note is
     * lit while it is held, from the panel or from anywhere else. */
    int in_grid = ui->mode != MODE_BROWSER && ui->mode != MODE_SHOWS;
    int on_layers = in_grid ? tv_nav_slice_layer(&ui->nav) : -1, on_step = in_grid ? tv_nav_slice_step(&ui->nav) : -1;
    float y = TOP_Y + 42;
    tv_draw_text(TV_FONT_SMALL, x, y + 2, "Slicer", d->slice ? C_ACCENT : C_DIM);
    for (int i = 0; i < TV_LAYERS; i++) {
        float bx = x + 70 + (float)i * 43;
        int covered = d->slice_layers >> i & 1;
        snprintf(buf, sizeof buf, "V%d", i + 1);
        tv_draw_rect(bx, y, 40, 18, covered ? C_BAR : C_CELL);
        tv_draw_text(TV_FONT_SMALL, bx + 20 - tv_draw_text_width(TV_FONT_SMALL, buf) * 0.5f, y + 2, buf,
                     covered ? C_TEXT : C_DIM);
        if (on_layers == i) {
            cursor_frame(bx, y, 40, 18);
        }
    }
    /* the rest of that line: what is switched on, else the show's name */
    if (d->blackout) {
        tv_draw_rect(x + 246, y, 96, 18, C_BAD);
        tv_draw_text(TV_FONT_BOLD, x + 251, y - 1, "BLACKOUT", C_BLACK);
    }
    if (d->freeze) {
        tv_draw_rect(x + 346, y, 72, 18, C_WARN);
        tv_draw_text(TV_FONT_BOLD, x + 352, y - 1, "FREEZE", C_BLACK);
    }
    if (!d->blackout && !d->freeze && a->show_name[0]) {
        char name[TV_NAME_LEN + 8];
        snprintf(buf, sizeof buf, "Show: %s", a->show_name);
        fit_text(TV_FONT_SMALL, buf, 180, name, sizeof name);
        tv_draw_text(TV_FONT_SMALL, x + w - tv_draw_text_width(TV_FONT_SMALL, name), y + 2, name, C_TEXT);
    }
    y = TOP_Y + 63;
    for (int i = 0; i < TV_SLICE_STEPS; i++) {
        float bx = x + (float)i * 71.8f;
        int held = d->slice == tv_slice_div(i);
        snprintf(buf, sizeof buf, "1/%d", tv_slice_div(i));
        tv_draw_rect(bx, y, 69, 22, held ? C_ACCENT : C_CELL);
        tv_draw_text(TV_FONT_NORMAL, bx + 34.5f - tv_draw_text_width(TV_FONT_NORMAL, buf) * 0.5f, y + 2, buf,
                     held ? C_BLACK : C_TEXT);
        if (on_step == i) {
            cursor_frame(bx, y, 69, 22);
        }
    }

    /* The status line: a message while there is one; else the MIDI device
     * and the count of broken shaders. */
    y = TOP_Y + 89;
    if (a->message[0] && now < a->message_until) {
        text_fit(TV_FONT_NORMAL, x, y, w, a->message, C_WARN);
        return;
    }
    if (tv_midi_device_count(a->midi) > 0) {
        snprintf(buf, sizeof buf, "MIDI %.18s", tv_midi_device_name(a->midi));
        tv_draw_text(TV_FONT_SMALL, x, y + 2, buf, C_ACCENT);
    }
    int bad = tv_shaderlib_error_count(&a->lib);
    if (bad) {
        snprintf(buf, sizeof buf, "shader errors: %d", bad);
        tv_draw_text(TV_FONT_SMALL, x + 194, y + 2, buf, C_BAD);
    }
}

static void draw_layer(tv_ui *ui, int layer, float y, double now)
{
    tv_app *a = ui->app;
    const tv_deck *d = &a->deck;
    const tv_layer *l = &d->layers[layer];
    char buf[160];
    int here = tv_nav_layer(&ui->nav) == layer && ui->mode != MODE_BROWSER && ui->mode != MODE_SHOWS;
    int strip = here ? tv_nav_strip(&ui->nav) : -1, col = here ? tv_nav_column(&ui->nav) : -1;
    float h = LAYER_H - 2;
    /* a layer the crossfader moves says so: its side, and the crossfader's colour */
    const char *side = l->side == TV_XFADE_A ? "A " : l->side == TV_XFADE_B ? "B " : "";

    tv_draw_rect(STRIP_X, y, STRIP_W, h, here ? 0x262b33ff : C_PANEL);
    snprintf(buf, sizeof buf, "V%d", layer + 1);
    tv_draw_text(TV_FONT_BOLD, STRIP_X + 3, y + 1, buf, l->bypass ? C_BAD : C_TEXT);
    if (l->bypass) {
        snprintf(buf, sizeof buf, "%sbypass", side);
    } else {
        snprintf(buf, sizeof buf, "%s%d %%", side, (int)(l->opacity * 100.0f + 0.5f));
    }
    bar(STRIP_X + 30, y + 2, 74, 16, l->bypass ? 0.0f : l->opacity, side[0] ? C_SIDE : C_BAR, buf,
        strip == TV_STRIP_OPACITY);
    snprintf(buf, sizeof buf, "%.1fs", (double)l->transition);
    tv_draw_rect(STRIP_X + 108, y + 2, 34, 16, C_CELL);
    /* a layer with a transition other than the plain crossfade shows its time in colour */
    tv_draw_text(TV_FONT_SMALL, STRIP_X + 111, y + 2, buf, l->xition != TV_XITION_FADE ? C_ACCENT : C_DIM);
    if (strip == TV_STRIP_TRANSITION) {
        cursor_frame(STRIP_X + 108, y + 2, 34, 16);
    }
    tv_draw_rect(STRIP_X + 2, y + 21, 50, 16, C_CELL);
    text_fit(TV_FONT_SMALL, STRIP_X + 4, y + 21, 46, tv_blend_name(l->blend), C_TEXT);
    if (strip == TV_STRIP_BLEND) {
        cursor_frame(STRIP_X + 2, y + 21, 50, 16);
    }
    draw_fx_cell(ui, STRIP_X + 55, y + 21, 42, 16, &l->fx[0], strip == TV_STRIP_FX1);
    draw_fx_cell(ui, STRIP_X + 100, y + 21, 42, 16, &l->fx[1], strip == TV_STRIP_FX2);

    tv_layer_status st;
    tv_engine_layer_status(a->engine, layer, &st);
    if (st.error[0]) {
        text_fit(TV_FONT_SMALL, STRIP_X + 3, y + 39, STRIP_W - 6, st.error, C_BAD);
    } else if (st.playing) {
        snprintf(buf, sizeof buf, "%s %dx%d%s", st.codec, st.width, st.height,
                 st.is_clip ? (st.gpu_decoded ? " GPU" : " CPU") : "");
        text_fit(TV_FONT_SMALL, STRIP_X + 3, y + 39, STRIP_W - 6, buf, st.is_clip && !st.gpu_decoded ? C_WARN : C_DIM);
    } else if (l->side != TV_XFADE_NONE) {
        tv_draw_text(TV_FONT_SMALL, STRIP_X + 3, y + 39, l->side == TV_XFADE_A ? "side A" : "side B", C_DIM);
    }

    for (int c = ui->col_first; c < d->columns && c < ui->col_first + SLOTS_SHOWN; c++) {
        const tv_slot *s = &l->slots[c];
        float x = SLOTS_X + (float)(c - ui->col_first) * SLOT_PITCH;
        int playing = l->active == c, fading = l->previous == c && !playing;
        tv_draw_rect(x, y, SLOT_W, h, s->kind == TV_SLOT_EMPTY ? 0x1a1d22ff : C_CELL);
        if (s->kind == TV_SLOT_CLIP) {
            GLuint t = clip_thumb(ui, s->name);
            if (t) {
                tv_draw_texture(t, x + 1, y + 1, SLOT_W - 2, 32, 1);
            }
        } else if (s->kind == TV_SLOT_SOURCE) {
            GLuint t = tv_engine_shader_thumb(a->engine, tv_shaderlib_find(&a->lib, TV_SHADER_SOURCE, s->name));
            if (t) {
                tv_draw_texture(t, x + 1, y + 1, SLOT_W - 2, 32, 0);
            } else { /* not rendered yet, or the shader is missing */
                tv_draw_rect(x + 1, y + 1, SLOT_W - 2, 32, 0x3a3158ff);
                tv_draw_text(TV_FONT_BOLD, x + 13, y + 7, "GEN", C_SOURCE);
            }
        }
        if (s->kind != TV_SLOT_EMPTY) {
            text_fit(TV_FONT_SMALL, x + 2, y + 35, SLOT_W - 4, slot_label(ui, s),
                     playing                     ? C_ACCENT
                     : s->kind == TV_SLOT_SOURCE ? C_SOURCE
                                                 : C_TEXT);
        }
        if (playing) {
            tv_draw_frame(x, y, SLOT_W, h, 2, C_ACCENT);
            /* crossfade progress along the bottom edge */
            float t = tv_deck_transition_progress(d, layer, now);
            if (t < 1.0f) {
                tv_draw_rect(x, y + h - 3, SLOT_W * t, 3, C_WARN);
            }
        } else if (fading) {
            tv_draw_frame(x, y, SLOT_W, h, 1, C_WARN);
        }
        if (col == c) {
            cursor_frame(x, y, SLOT_W, h);
        }
    }
}

static void draw_columns(tv_ui *ui)
{
    char buf[48];
    const tv_deck *d = &ui->app->deck;
    int here = tv_nav_is_columns(&ui->nav) && ui->mode != MODE_BROWSER && ui->mode != MODE_SHOWS;
    int end = ui->col_first + SLOTS_SHOWN; /* one past the last cell on screen */
    if (d->columns > SLOTS_SHOWN) {
        /* the grid is wider than the panel: say which part is on screen */
        snprintf(buf, sizeof buf, "%s %d-%d of %d %s", ui->col_first > 0 ? "\xE2\x86\x90" : " ", ui->col_first + 1,
                 end < d->columns ? end : d->columns, d->columns, end < d->columns ? "\xE2\x86\x92" : " ");
        tv_draw_text(TV_FONT_SMALL, STRIP_X + 3, COLROW_Y + 1, buf, C_WARN);
    } else {
        tv_draw_text(TV_FONT_SMALL, STRIP_X + 3, COLROW_Y + 1, "Whole column \xE2\x86\x92", C_DIM);
    }
    for (int c = ui->col_first; c < end; c++) {
        float x = SLOTS_X + (float)(c - ui->col_first) * SLOT_PITCH;
        if (c > d->columns || (c == d->columns && d->columns >= TV_COLUMNS)) {
            break;
        }
        tv_draw_rect(x, COLROW_Y, SLOT_W, COLROW_H - 2, C_PANEL);
        if (c == d->columns) {
            tv_draw_text(TV_FONT_BOLD, x + 23, COLROW_Y - 3, "+", C_ACCENT);
        } else {
            snprintf(buf, sizeof buf, "%d", c + 1);
            tv_draw_text(TV_FONT_SMALL, x + 25, COLROW_Y, buf, C_TEXT);
        }
        if (here && ui->nav.cell == c) {
            cursor_frame(x, COLROW_Y, SLOT_W, COLROW_H - 2);
        }
    }
}

static void draw_inspector(tv_ui *ui)
{
    tv_app *a = ui->app;
    const tv_shader *s = NULL;
    float *p = focus(ui, &s);
    char buf[160];
    float y = INSPECT_Y, w = (float)a->out.ui_w - 12;
    tv_draw_rect(6, y, w, (float)a->out.ui_h - FOOTER_H - y - 2, ui->mode == MODE_PARAMS ? 0x262b33ff : C_PANEL);
    if (!p) {
        tv_draw_text(TV_FONT_SMALL, 12, y + 4, "Parameters: select a generator or effect and press Y", C_DIM);
        return;
    }
    snprintf(buf, sizeof buf, "%s%s", s->meta.name,
             s->error[0] ? "  (file error, last working version running)" : "");
    text_fit(TV_FONT_BOLD, 12, y + 1, w - 12, buf,
             s->error[0]                        ? C_BAD
             : s->meta.type == TV_SHADER_SOURCE ? C_SOURCE
                                                : C_ACCENT);
    if (s->meta.n_params == 0) {
        tv_draw_text(TV_FONT_SMALL, 12, y + 22, "no parameters", C_DIM);
        return;
    }
    /* two columns of four rows; an X/Y pair shares one row */
    for (int i = 0, row = 0; i < s->meta.n_params; i++, row++) {
        const tv_shader_param *sp = &s->meta.params[i];
        float norm = param_norm(sp, p[i]);
        float px = 12 + (float)(row / 4) * 312, py = y + 21 + (float)(row % 4) * 16;
        int sel = ui->mode == MODE_PARAMS && ui->param_sel == i;
        if (xy_pair(&s->meta, i)) {
            const tv_shader_param *sy = &s->meta.params[i + 1];
            float ny = param_norm(sy, p[i + 1]);
            int moving = sel && ui->xy_move;
            char label[40];
            snprintf(label, sizeof label, "%s", sp->label);
            size_t n = strlen(label);
            if (n > 2 && label[n - 2] == ' ' && label[n - 1] == 'X') {
                label[n - 2] = '\0'; /* "Center X" and "Center Y" are one "Center" */
            }
            text_fit(TV_FONT_SMALL, px, py, 108, label, moving ? C_WARN : sel ? C_CURSOR : C_TEXT);
            /* a small picture of the frame with the point in it */
            tv_draw_rect(px + 112, py + 1, 26, 13, C_CELL);
            tv_draw_rect(px + 112 + 24 * norm, py + 1 + 11 * (1.0f - ny), 2, 2,
                         moving ? C_WARN
                         : sel  ? C_ACCENT
                                : C_TEXT);
            snprintf(buf, sizeof buf, "X %.2f   Y %.2f", (double)tv_shader_param_value(sp, norm),
                     (double)tv_shader_param_value(sy, ny));
            tv_draw_text(TV_FONT_SMALL, px + 144, py, buf, p[i] < 0.0f && p[i + 1] < 0.0f ? C_DIM : C_TEXT);
            if (sel) {
                tv_draw_frame(px + 111, py, 28, 15, 1, moving ? C_WARN : C_CURSOR);
            }
            i++;
            continue;
        }
        text_fit(TV_FONT_SMALL, px, py, 108, sp->label, sel ? C_CURSOR : C_TEXT);
        tv_draw_rect(px + 112, py + 2, 140, 11, C_CELL);
        tv_draw_rect(px + 112, py + 2, 140 * norm, 11, sel ? C_ACCENT : C_BAR);
        snprintf(buf, sizeof buf, "%.2f", (double)tv_shader_param_value(sp, norm));
        tv_draw_text(TV_FONT_SMALL, px + 256, py, buf, p[i] < 0.0f ? C_DIM : C_TEXT);
        if (sel) {
            tv_draw_frame(px + 111, py + 1, 142, 13, 1, C_CURSOR);
        }
    }
}

static void draw_browser(tv_ui *ui)
{
    tv_app *a = ui->app;
    float x = 120, y = 40, w = 400, row = 22;
    float h = (float)BROWSER_ROWS * row + 30;
    tv_draw_rect(x - 4, y - 4, w + 8, h + 8, 0x000000cc);
    tv_draw_rect(x, y, w, h, C_PANEL);
    tv_draw_frame(x, y, w, h, 1, C_DIM);
    char title[160];
    snprintf(title, sizeof title, "%s%s%s",
             ui->b_target == TARGET_SLOT        ? "Slot content"
             : ui->b_target == TARGET_MASTER_FX ? "Master effect"
                                                : "Layer effect",
             ui->b_path[0] ? "  /  " : "", ui->b_path);
    text_fit(TV_FONT_BOLD, x + 8, y + 4, w - 16, title, C_ACCENT);
    int rows = ui->n_rows;
    int first = ui->b_sel - BROWSER_ROWS / 2;
    if (first > rows - BROWSER_ROWS) {
        first = rows - BROWSER_ROWS;
    }
    if (first < 0) {
        first = 0;
    }
    for (int i = first; i < rows && i < first + BROWSER_ROWS; i++) {
        const item *it = browser_item(ui, i);
        float ry = y + 28 + (float)(i - first) * row;
        if (i == ui->b_sel) {
            tv_draw_rect(x + 2, ry, w - 4, row, 0x2d4f6bff);
        }
        if (!it) {
            /* a folder: its name and how many items it holds */
            char count[16];
            int k = browser_dir(ui, i);
            snprintf(count, sizeof count, "%d  >", ui->dir_count[k]);
            text_fit(TV_FONT_BOLD, x + 10, ry + 1, w - 90, ui->dirs[k], C_TEXT);
            tv_draw_text(TV_FONT_SMALL, x + w - 60, ry + 3, count, C_DIM);
            continue;
        }
        uint32_t col = it->kind == TV_SLOT_EMPTY                                   ? C_DIM
                       : ui->b_target == TARGET_SLOT && it->kind == TV_SLOT_SOURCE ? C_SOURCE
                                                                                   : C_TEXT;
        text_fit(TV_FONT_NORMAL, x + 10, ry + 1, w - 20, it->label, col);
    }
    if (ui->n_items <= 1 && ui->b_target == TARGET_SLOT) {
        text_fit(TV_FONT_SMALL, x + 10, y + h - 20, w - 20, a->clip_dir, C_WARN);
    }
    /* Picture of the highlighted item, in the top right corner of the list. */
    if (browser_item(ui, ui->b_sel)) {
        const item *it = browser_item(ui, ui->b_sel);
        GLuint t = 0;
        int flip = 0;
        if (ui->b_target != TARGET_SLOT) {
            t = tv_engine_shader_thumb(a->engine, tv_shaderlib_find(&a->lib, TV_SHADER_EFFECT, it->file));
        } else if (it->kind == TV_SLOT_SOURCE) {
            t = tv_engine_shader_thumb(a->engine, tv_shaderlib_find(&a->lib, TV_SHADER_SOURCE, it->file));
        } else if (it->kind == TV_SLOT_CLIP) {
            t = clip_thumb(ui, it->file);
            flip = 1;
        }
        if (t) {
            float tw = 128, th = 72, tx = x + w - tw - 6, ty = y + 30;
            tv_draw_rect(tx - 2, ty - 2, tw + 4, th + 4, 0x000000ff);
            tv_draw_texture(t, tx, ty, tw, th, flip);
            tv_draw_frame(tx - 2, ty - 2, tw + 4, th + 4, 1, C_DIM);
        }
    }
}

void tv_ui_release(tv_ui *ui, tv_button b, double now)
{
    if (b == TV_BTN_A && ui->slice_held) {
        apply(ui, TV_CTL_SLICE, ui->slice_held - 1, 0, 0.0f, now);
        /* Letting go of a key on the panel ends the slicer whatever note is in
         * force: the way out if a pad or a web page that held one went away. */
        ui->app->deck.slice = 0;
        ui->slice_held = 0;
    }
    if (b == TV_BTN_MENU && !ui->menu_combo) {
        apply(ui, TV_CTL_ACCENT, 0, 0, 1.0f, now);
        tv_app_notify(ui->app, now, ui->app->ctl.accents_off ? "Accents off" : "Accents on");
    }
    if (b == TV_BTN_MENU) {
        ui->menu_combo = 1; /* a release without a press (start-up) must not toggle */
    }
}

void tv_ui_draw(tv_ui *ui, double now)
{
    tv_app *a = ui->app;
    const tv_outputs *o = &a->out;
    int p_layer = 0, p_col = 0;
    ui->thumb_budget = 1;
    sync_columns(ui);
    /* Rendered before the panel is bound: it draws into a target of its own. */
    ui->preview = preview_slot(ui, &p_layer, &p_col)
                      ? tv_engine_preview(a->engine, &a->deck, p_layer, p_col, now, tv_tempo_beat(&a->tempo, now))
                      : 0;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    tv_draw_begin(o->ui_w, o->ui_h);
    /* Clear instead of drawing a background quad: a tile-based GPU then does
     * not have to reload the previous frame. Background = 0x14161a. */
    glClearColor(0x14 / 255.0f, 0x16 / 255.0f, 0x1a / 255.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    draw_header(ui, now);
    draw_top(ui, now);
    for (int row = 0; row < TV_LAYERS; row++) {
        draw_layer(ui, TV_LAYERS - 1 - row, LAYERS_Y + (float)row * LAYER_H, now); /* top layer first */
    }
    draw_columns(ui);
    draw_inspector(ui);

    const char *hint = "A play  B stop  X content  Y params  L1/R1 value  L2/R2 blend  Menu+A shows  Menu+X tap";
    if (ui->mode == MODE_GRID && tv_nav_slice_step(&ui->nav) >= 0) {
        hint = "Beat slicer: hold A = loops a slice the note's length; ←→ while held changes note";
    } else if (ui->mode == MODE_GRID && tv_nav_slice_layer(&ui->nav) >= 0) {
        hint = "A: should beat slicer affect this layer?   Start blackout   Select freeze";
    } else if (ui->mode == MODE_GRID && tv_nav_is_columns(&ui->nav)) {
        hint = "A trigger column, on + add column  B remove last empty column  Menu+A shows";
    } else if (ui->mode == MODE_GRID && tv_nav_strip(&ui->nav) == TV_STRIP_TRANSITION) {
        static char xhint[160]; /* frame loop only */
        snprintf(xhint, sizeof xhint, "A / L1 / R1 duration   X transition: %s",
                 tv_xition_name(a->deck.layers[tv_nav_layer(&ui->nav)].xition));
        hint = xhint;
    } else if (ui->mode == MODE_GRID && tv_nav_strip(&ui->nav) == TV_STRIP_OPACITY) {
        hint = "A bypass  X crossfader side (none, A, B)  L1/R1 opacity  L2/R2 blend  B stop";
    } else if (ui->mode == MODE_SHOWS) {
        hint = "\xE2\x86\x91\xE2\x86\x93 select  A do it (load: twice)  X twice = delete show  B back";
    } else if (ui->mode == MODE_OUTMODE) {
        hint = "\xE2\x86\x91\xE2\x86\x93 select  A set and remember  B back";
    } else if (ui->mode == MODE_WARP) {
        hint = "L1/R1 corner  \xE2\x86\x90\xE2\x86\x91\xE2\x86\x93\xE2\x86\x92 move  Y fine/coarse  A reset corner  "
               "X twice = reset all  B done";
    } else if (ui->mode == MODE_FRAME) {
        hint =
            "L1/R1 edge  \xE2\x86\x90\xE2\x86\x91\xE2\x86\x93\xE2\x86\x92 move edge  Y fine/coarse  A reset edge  "
            "X twice = reset all  B done";
    } else if (ui->mode == MODE_NAME) {
        hint = "A char  B delete  X space  L1 caps  R1 accents  Y save (empty name = back)";
    } else if (ui->mode == MODE_TEXT) {
        hint = "A char  B delete  X space  L1 caps  R1 accents  Y done";
    } else if (ui->mode == MODE_PARAMS && ui->xy_move) {
        hint = "\xE2\x86\x90\xE2\x86\x92\xE2\x86\x91\xE2\x86\x93 move in picture  X default  A / B done";
    } else if (ui->mode == MODE_PARAMS) {
        hint =
            text_slot(ui, NULL, NULL)
                ? "\xE2\x86\x91\xE2\x86\x93 param  \xE2\x86\x90\xE2\x86\x92 value  A default  X type text  B back"
                : "\xE2\x86\x91\xE2\x86\x93 param  \xE2\x86\x90\xE2\x86\x92 value  L2/R2 big step  A default (center: "
                  "D-pad moves)  B "
                  "back";
    } else if (ui->mode == MODE_BROWSER) {
        hint = "\xE2\x86\x91\xE2\x86\x93 select  \xE2\x86\x90\xE2\x86\x92 page  A take / open  B back  X close";
    }
    tv_draw_rect(0, (float)o->ui_h - FOOTER_H, (float)o->ui_w, FOOTER_H, C_PANEL);
    text_fit(TV_FONT_SMALL, 6, (float)o->ui_h - FOOTER_H + 2, (float)o->ui_w - 12, hint, C_DIM);
    if (ui->mode == MODE_BROWSER) {
        draw_browser(ui);
    } else if (ui->mode == MODE_SHOWS) {
        draw_shows(ui);
    } else if (ui->mode == MODE_WARP) {
        draw_warp(ui);
    } else if (ui->mode == MODE_FRAME) {
        draw_frame_editor(ui);
    } else if (ui->mode == MODE_OUTMODE) {
        draw_outmode(ui);
    } else if (ui->mode == MODE_NAME) {
        draw_keyboard(ui, "Show name", ui->name_buf);
    } else if (ui->mode == MODE_TEXT) {
        const tv_slot *s = text_slot(ui, NULL, NULL);
        if (s) {
            draw_keyboard(ui, "Text (char | = new line)", s->text);
        } else {
            ui->mode = MODE_GRID;
        }
    }
    tv_draw_end();
}
