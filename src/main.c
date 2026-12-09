/* main.c - TurVJ entry point: start-up, the frame loop, shutdown.
 *
 * Each frame: read the pad (and keyboard), let the UI act on the buttons,
 * render the composition once (gfx/engine.c), draw it to the show output and
 * draw the panel UI (app/ui.c). The composition is autosaved to
 * ~/TurVJ/session.turvj when it changed, and loaded from there at start.
 *
 * Buttons are described in app/ui.h. Menu+Start quits.
 * Keyboard (development): arrows, Enter = A, Backspace = B, X, Y, Q/W = L1/R1,
 * A/S = L2/R2, Space = Start, Tab = Select, M = Menu, Esc = quit.
 *
 * Options:
 *   --clips DIR      folder with clips (default: /mnt/games/TurVJ/clips if it
 *                    exists, else ~/TurVJ/clips)
 *   --shaders DIR    built-in shader folder (default: /opt/turvj/shaders, or
 *                    ./shaders when started from the source tree); the user's
 *                    own shaders in ~/TurVJ/shaders override it by file name
 *   --res WxH        internal render size (default 960x540)
 *   --comp FILE      load this composition instead of the saved session, and
 *                    do not autosave (format: src/core/comp_io.h)
 *   --trigger L,C    trigger layer L column C (1-based) at start; repeatable
 *   --press KEYS     tests: press these pad buttons, one every 5 frames from
 *                    frame 10 on: u d l r (cross), a b x y, L R (L1, R1);
 *                    A = let go of a (a key of the beat slicer stays down
 *                    until then), . = wait
 *   --windowed       ordinary window instead of fullscreen
 *   --frames N       quit after N frames (tests)
 *   --dump PREFIX    on exit write PREFIX-ui.ppm and PREFIX-show.ppm
 *   --profile        print where the frame time goes, once per second
 *   --novsync        do not wait for the display (benchmarking)
 *   --no-web         do not start the web interface (port 8090, docs/WEB.md)
 *   --osc PORT       listen for Open Sound Control on this UDP port
 *                    (docs/OSC.md); off unless given
 *   --ui-every N     with a show output, redraw the panel only every N-th frame
 *                    (default 3 = 20 Hz at 60 fps; the show gets every frame)
 */
#include "app/app.h"
#include "app/midi.h"
#include "app/osc.h"
#include "app/ui.h"
#include "app/web.h"
#include "core/padmap.h"
#include "gfx/draw.h"
#include "gfx/gl.h"
#include "gfx/textgen.h"
#include "gfx/vidtex.h"

#include <SDL2/SDL.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define MAX_TRIGGERS 16
#define AUTOSAVE_PERIOD_S 5.0
#define WEB_PORT 8090

static double now_s(void)
{
    return (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency();
}

static int dir_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static tv_button key_to_button(SDL_Keycode k)
{
    switch (k) {
    case SDLK_UP:
        return TV_BTN_UP;
    case SDLK_DOWN:
        return TV_BTN_DOWN;
    case SDLK_LEFT:
        return TV_BTN_LEFT;
    case SDLK_RIGHT:
        return TV_BTN_RIGHT;
    case SDLK_RETURN:
        return TV_BTN_A;
    case SDLK_BACKSPACE:
        return TV_BTN_B;
    case SDLK_x:
        return TV_BTN_X;
    case SDLK_y:
        return TV_BTN_Y;
    case SDLK_q:
        return TV_BTN_L1;
    case SDLK_w:
        return TV_BTN_R1;
    case SDLK_a:
        return TV_BTN_L2;
    case SDLK_s:
        return TV_BTN_R2;
    case SDLK_SPACE:
        return TV_BTN_START;
    case SDLK_TAB:
        return TV_BTN_SELECT;
    case SDLK_m:
        return TV_BTN_MENU;
    default:
        return TV_BTN_NONE;
    }
}

static int cmp_names(const void *a, const void *b)
{
    return strcasecmp((const char *)a, (const char *)b);
}

/* First start without a saved session: fill the grid so there is something
 * to play at once - clips on layer 1, generators on the layers above. */
static void starter_composition(tv_app *a)
{
    static char names[64][TV_NAME_LEN];
    int n = 0;
    DIR *d = opendir(a->clip_dir);
    struct dirent *e;
    while (d && (e = readdir(d)) && n < 64) {
        const char *dot = strrchr(e->d_name, '.');
        if (e->d_name[0] != '.' && dot &&
            (!strcasecmp(dot, ".mov") || !strcasecmp(dot, ".mp4") || !strcasecmp(dot, ".mkv")) &&
            strlen(e->d_name) < TV_NAME_LEN) {
            snprintf(names[n++], TV_NAME_LEN, "%s", e->d_name);
        }
    }
    if (d) {
        closedir(d);
    }
    qsort(names, (size_t)n, sizeof names[0], cmp_names);
    for (int c = 0; c < a->deck.columns && c < n; c++) {
        tv_deck_set_slot(&a->deck, 0, c, TV_SLOT_CLIP, names[c]);
    }
    int layer = 1, col = 0;
    for (int i = 0; i < a->lib.count && layer < TV_LAYERS; i++) {
        const tv_shader *s = &a->lib.items[i];
        if (s->meta.type != TV_SHADER_SOURCE || !s->prog) {
            continue;
        }
        tv_deck_set_slot(&a->deck, layer, col, TV_SLOT_SOURCE, s->file);
        if (++col == a->deck.columns) {
            col = 0;
            layer++;
        }
    }
    for (int l = 1; l < TV_LAYERS; l++) {
        a->deck.layers[l].blend = TV_BLEND_SCREEN; /* generators mix over the clips */
    }
}

/* The show output with a corner pin, a crop and a mask: the quad's corners go
 * where the operator put them, and passing w lets the GPU interpolate in
 * perspective. `crop` says which part of the picture the quad shows, `mask`
 * which part of the quad is not black (core/outframe.h). `guide` draws a grid
 * and marks the corner (`corner`) or the edge (`mark`, a rectangle) being
 * moved, for lining the picture up. */
static const char *const PIN_VS = "#version 300 es\n"
                                  "layout(location=0) in vec2 a_pos;\n"
                                  "uniform mat3 h;\n"
                                  "out vec2 uv;\n"
                                  "void main(){ uv = a_pos*0.5+0.5; vec3 p = h*vec3(uv,1.0);\n"
                                  "  gl_Position = vec4(2.0*p.xy - p.z, 0.0, p.z); }\n";
static const char *const PIN_FS =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 uv; out vec4 o;\n"
    "uniform sampler2D t0; uniform float gain; uniform float guide; uniform vec2 corner;\n"
    "uniform vec4 crop; uniform vec4 mask; uniform vec4 mark;\n"
    "void main(){ vec3 c = texture(t0, crop.xy + uv*crop.zw).rgb * gain;\n"
    "  if (guide > 0.5) {\n"
    "    vec2 g = uv*8.0; vec2 d = abs(fract(g + 0.5) - 0.5) / max(fwidth(g), vec2(1e-5));\n"
    "    c = mix(c*0.5, vec3(1.0), 1.0 - clamp(min(d.x, d.y) - 0.5, 0.0, 1.0));\n"
    "    if (distance(uv, corner) < 0.06) { c = vec3(1.0, 0.25, 0.2); }\n"
    "    if (uv.x >= mark.x && uv.y >= mark.y && uv.x <= mark.z && uv.y <= mark.w) { c = vec3(1.0, 0.25, 0.2); }\n"
    "  }\n"
    "  if (uv.x < mask.x || uv.y < mask.y || uv.x > mask.z || uv.y > mask.w) { c = vec3(0.0); }\n"
    "  o = vec4(c, 1.0); }\n";

typedef struct {
    GLuint prog;
    GLint gain, h, guide, corner, crop, mask, mark;
} pin_program;

/* Draws the composition to the show window, letterboxed, at the master level;
 * black during a blackout. With a corner pin, a crop or a mask (or while one
 * is being set) the picture goes through `pin`, otherwise through the plain
 * program. */
static void present_show(tv_app *a, GLuint prog, GLint u_gain, const pin_program *pin)
{
    tv_outputs *o = &a->out;
    int cw = tv_engine_width(a->engine), ch = tv_engine_height(a->engine);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, o->show_w, o->show_h);
    glDisable(GL_BLEND);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    int framing = a->frame_edit >= 0;
    int editing = a->warp_edit >= 0 || framing;
    if ((a->deck.blackout || a->deck.master <= 0.0f) && !editing) {
        return;
    }
    float sa = (float)o->show_w / (float)o->show_h, ca = (float)cw / (float)ch;
    int vw = o->show_w, vh = o->show_h;
    if (sa > ca) {
        vw = (int)((float)o->show_h * ca + 0.5f);
    } else {
        vh = (int)((float)o->show_w / ca + 0.5f);
    }
    glViewport((o->show_w - vw) / 2, (o->show_h - vh) / 2, vw, vh);
    float h[9];
    if (pin->prog && (editing || !tv_warp_is_identity(&a->warp) || !tv_outframe_is_identity(&a->frame)) &&
        tv_warp_matrix(&a->warp, h) == 0) {
        static const float cu[4] = {0, 1, 1, 0}, cv[4] = {0, 0, 1, 1}; /* the corners in the picture */
        int pinning = a->warp_edit >= 0;
        float crop[4], mask[4], mark[4] = {-9.0f, -9.0f, -9.0f, -9.0f};
        tv_outframe_rects(&a->frame, crop, mask);
        if (framing) {
            /* a bar along the edge being moved, just inside the mask so that it is always seen */
            const float th = 0.012f;
            int edge = a->frame_edit & 3;
            mark[0] = edge == TV_EDGE_RIGHT ? mask[2] - th : mask[0];
            mark[1] = edge == TV_EDGE_TOP ? mask[3] - th : mask[1];
            mark[2] = edge == TV_EDGE_LEFT ? mask[0] + th : mask[2];
            mark[3] = edge == TV_EDGE_BOTTOM ? mask[1] + th : mask[3];
        }
        glUseProgram(pin->prog);
        glUniformMatrix3fv(pin->h, 1, GL_TRUE, h); /* row-major */
        glUniform1f(pin->gain, a->deck.blackout ? 0.0f : a->deck.master);
        glUniform1f(pin->guide, editing ? 1.0f : 0.0f);
        glUniform2f(pin->corner, pinning ? cu[a->warp_edit & 3] : -9.0f, pinning ? cv[a->warp_edit & 3] : -9.0f);
        glUniform4fv(pin->crop, 1, crop);
        glUniform4fv(pin->mask, 1, mask);
        glUniform4fv(pin->mark, 1, mark);
    } else {
        glUseProgram(prog);
        glUniform1f(u_gain, a->deck.blackout ? 0.0f : a->deck.master);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tv_engine_texture(a->engine));
    tv_gl_quad_draw();
}

static void dump_ppm(const char *path, int w, int h)
{
    uint8_t *px = malloc((size_t)w * (size_t)h * 4);
    if (!px) {
        return;
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        for (int y = h - 1; y >= 0; y--) {
            for (int x = 0; x < w; x++) {
                fwrite(px + ((size_t)y * (size_t)w + (size_t)x) * 4, 1, 3, f);
            }
        }
        fclose(f);
    }
    free(px);
}

int main(int argc, char **argv)
{
    static tv_app a; /* large: keep it off the stack */
    const char *press = NULL;
    int windowed = 0, max_frames = 0, rw = 960, rh = 540, profile = 0, novsync = 0, ui_every = 3, no_web = 0;
    int osc_port = 0; /* 0 = not asked for: OSC stays off */
    int triggers[MAX_TRIGGERS][2], n_triggers = 0;
    const char *dump = NULL, *comp_file = NULL, *shader_dir = NULL;
    const char *home = getenv("HOME");
    if (!home) {
        home = ".";
    }
    /* Clips live in a folder of their own on the games card (the user's
     * choice, 2026-12-02); the home folder is the fallback when that card is
     * not in the handheld. */
    if (dir_exists("/mnt/games/TurVJ/clips")) {
        snprintf(a.clip_dir, sizeof a.clip_dir, "/mnt/games/TurVJ/clips");
    } else {
        snprintf(a.clip_dir, sizeof a.clip_dir, "%s/TurVJ/clips", home);
    }
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--clips") && i + 1 < argc) {
            snprintf(a.clip_dir, sizeof a.clip_dir, "%s", argv[++i]);
        } else if (!strcmp(argv[i], "--shaders") && i + 1 < argc) {
            shader_dir = argv[++i];
        } else if (!strcmp(argv[i], "--comp") && i + 1 < argc) {
            comp_file = argv[++i];
        } else if (!strcmp(argv[i], "--trigger") && i + 1 < argc) {
            int l, c;
            if (sscanf(argv[++i], "%d,%d", &l, &c) != 2 || n_triggers >= MAX_TRIGGERS) {
                fprintf(stderr, "turvj: --trigger wants LAYER,COLUMN (1-based), at most %d times\n", MAX_TRIGGERS);
                return 2;
            }
            triggers[n_triggers][0] = l - 1;
            triggers[n_triggers++][1] = c - 1;
        } else if (!strcmp(argv[i], "--res") && i + 1 < argc) {
            if (sscanf(argv[++i], "%dx%d", &rw, &rh) != 2 || rw < 160 || rh < 90 || rw > 1920 || rh > 1080) {
                fprintf(stderr, "turvj: --res wants WxH between 160x90 and 1920x1080\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--windowed")) {
            windowed = 1;
        } else if (!strcmp(argv[i], "--frames") && i + 1 < argc) {
            max_frames = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--press") && i + 1 < argc) {
            press = argv[++i];
        } else if (!strcmp(argv[i], "--ui-every") && i + 1 < argc) {
            ui_every = atoi(argv[++i]);
            if (ui_every < 1) {
                ui_every = 1;
            }
        } else if (!strcmp(argv[i], "--no-web")) {
            no_web = 1;
        } else if (!strcmp(argv[i], "--osc") && i + 1 < argc) {
            osc_port = atoi(argv[++i]);
            if (osc_port < 1 || osc_port > 65535) {
                fprintf(stderr, "turvj: --osc wants a port from 1 to 65535\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--novsync")) {
            novsync = 1;
        } else if (!strcmp(argv[i], "--profile")) {
            profile = 1;
        } else if (!strcmp(argv[i], "--dump") && i + 1 < argc) {
            dump = argv[++i];
        } else {
            fprintf(stderr, "turvj: unknown option %s\n", argv[i]);
            return 2;
        }
    }

    /* Work around a Mesa/Panfrost fault (Mesa 25.0.7, Mali-G31): with the
     * default tiled texture layout, uploading some textures while others exist
     * makes GPU jobs fault (500 ms stalls, "Unhandled Page fault" in dmesg) and
     * deleting them crashes inside the driver. Reproduced with a 100-line
     * program without TurVJ; software-decoded 960x540 clips hit it every time.
     * Linear layout avoids it and measured the same speed (docs/DESIGN.md 2.6).
     * Set before the GL context exists; an explicit setting wins. */
    setenv("PAN_MESA_DEBUG", "linear", 0);

    /* No audio subsystem: TurVJ makes no sound, and an idle 44.1 kHz stream
     * would force small PipeWire buffers on the other apps of the handheld. */
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_EVENTS) != 0) {
        fprintf(stderr, "turvj: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    char err[600];
    if (tv_outputs_init(&a.out, windowed, err, sizeof err) != 0) {
        fprintf(stderr, "turvj: %s\n", err);
        return 1;
    }
    a.out.no_vsync = novsync;
    SDL_ShowCursor(SDL_DISABLE);
    fprintf(stderr, "turvj: %s, %s\n", (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION));

    double t_start = now_s();
    tv_gl_quad_init();
    if (tv_vidtex_init(err, sizeof err) != 0) {
        tv_app_notify(&a, t_start, err);
    }
    if (tv_draw_init("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                     "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", err, sizeof err) != 0) {
        fprintf(stderr, "turvj: %s\n", err);
        return 1;
    }

    if (tv_textgen_init("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", err, sizeof err) != 0) {
        tv_app_notify(&a, t_start, err); /* text generators stay empty; the rest works */
    }

    char user_shaders[600];
    snprintf(user_shaders, sizeof user_shaders, "%s/TurVJ/shaders", home);
    if (!shader_dir) {
        shader_dir = dir_exists("shaders/sources") ? "shaders" : "/opt/turvj/shaders";
    }
    const char *dirs[2] = {shader_dir, user_shaders};
    tv_shaderlib_init(&a.lib, dirs, 2);
    fprintf(stderr, "turvj: %d shaders from %s and %s, %d with errors\n", a.lib.count, shader_dir, user_shaders,
            tv_shaderlib_error_count(&a.lib));

    a.engine = tv_engine_create(rw, rh, a.clip_dir, &a.lib, err, sizeof err);
    if (!a.engine) {
        fprintf(stderr, "turvj: %s\n", err);
        return 1;
    }
    GLuint present_prog = tv_gl_program(TV_GL_FULLSCREEN_VS,
                                        "#version 300 es\nprecision mediump float;\nin vec2 uv; out vec4 o;\n"
                                        "uniform sampler2D t0; uniform float gain;\n"
                                        "void main(){ o = vec4(texture(t0, uv).rgb * gain, 1.0); }\n",
                                        err, sizeof err);
    if (!present_prog) {
        fprintf(stderr, "turvj: present shader: %s\n", err);
        return 1;
    }
    GLint present_gain = glGetUniformLocation(present_prog, "gain");
    /* Without this program the output simply stays straight. */
    pin_program pin = {tv_gl_program(PIN_VS, PIN_FS, err, sizeof err), -1, -1, -1, -1, -1, -1, -1};
    if (!pin.prog) {
        fprintf(stderr, "turvj: corner pin shader: %s\n", err);
    } else {
        pin.gain = glGetUniformLocation(pin.prog, "gain");
        pin.h = glGetUniformLocation(pin.prog, "h");
        pin.guide = glGetUniformLocation(pin.prog, "guide");
        pin.corner = glGetUniformLocation(pin.prog, "corner");
        pin.crop = glGetUniformLocation(pin.prog, "crop");
        pin.mask = glGetUniformLocation(pin.prog, "mask");
        pin.mark = glGetUniformLocation(pin.prog, "mark");
    }

    tv_deck_init(&a.deck);
    tv_tempo_init(&a.tempo, t_start);
    tv_control_init(&a.ctl, &a.deck, &a.tempo);
    tv_cues_init(&a.cues);
    snprintf(a.shows_dir, sizeof a.shows_dir, "%s/TurVJ/shows", home);
    snprintf(a.warp_path, sizeof a.warp_path, "%s/TurVJ/output.warp", home);
    a.warp_edit = -1;
    tv_app_warp_load(&a);
    snprintf(a.frame_path, sizeof a.frame_path, "%s/TurVJ/output.frame", home);
    a.frame_edit = -1;
    tv_app_frame_load(&a);
    snprintf(a.outmode_path, sizeof a.outmode_path, "%s/TurVJ/output.mode", home);
    tv_app_outmode_load(&a);
    if (tv_app_outmode_apply(&a) < 0) {
        tv_app_notify(&a, t_start, "Output can't force the resolution, left as is");
    }
    if (comp_file) {
        if (tv_app_load(&a, comp_file, t_start) != 0) {
            tv_app_notify(&a, t_start, "Cannot load the composition");
        }
    } else {
        snprintf(a.session_path, sizeof a.session_path, "%s/TurVJ/session.turvj", home);
        if (tv_app_load(&a, a.session_path, t_start) != 0) {
            starter_composition(&a);
        }
    }
    for (int i = 0; i < n_triggers; i++) {
        if (!tv_deck_trigger(&a.deck, triggers[i][0], triggers[i][1], t_start)) {
            fprintf(stderr, "turvj: --trigger %d,%d: empty slot\n", triggers[i][0] + 1, triggers[i][1] + 1);
        }
    }

    char midi_map[600];
    snprintf(midi_map, sizeof midi_map, "%s/TurVJ/midi.map", home);
    a.midi = tv_midi_open(midi_map);

    if (osc_port > 0) {
        a.osc = tv_osc_open(osc_port);
    }

    if (!no_web) {
        a.web_port = WEB_PORT;
        /* ~/TurVJ/web.pin: the owner's own PIN (4 to 8 digits), the same on every run */
        char pin_file[600];
        snprintf(pin_file, sizeof pin_file, "%s/TurVJ/web.pin", home);
        a.web = tv_web_start(WEB_PORT, dir_exists("web") ? "web" : "/opt/turvj/web", a.clip_dir, pin_file);
    }

    tv_ui *ui = tv_ui_create(&a);
    if (!ui) {
        fprintf(stderr, "turvj: out of memory\n");
        return 1;
    }
    SDL_Joystick *joy = SDL_NumJoysticks() > 0 ? SDL_JoystickOpen(0) : NULL;
    fprintf(stderr, "turvj: pad: %s\n", joy ? SDL_JoystickName(joy) : "none (keyboard only)");
    tv_pad_state pad;
    tv_pad_init(&pad);

    int quit = 0, frames = 0, stat_frames = 0;
    double stat_t = now_s(), cpu_acc = 0, last_save = now_s();
    double prof[5] = {0};        /* events, composition, UI, UI swap, show present+swap */
    double reopen_show_at = 0.0; /* after a change of the output's video mode */
    double reopen_ui_at = 0.0;   /* after a display came or went */
    while (!quit) {
        double t_frame = now_s();
        SDL_Event ev;
        if (a.outmode_changed) {
            /* the compositor needs a moment; a window made for the old mode can keep the old size */
            a.outmode_changed = 0;
            reopen_show_at = t_frame + 1.5;
        }
        if (reopen_show_at > 0.0 && t_frame >= reopen_show_at) {
            reopen_show_at = 0.0;
            tv_outputs_reopen_show(&a.out);
            reopen_ui_at = t_frame + 1.0;
        }
        if (reopen_ui_at > 0.0 && t_frame >= reopen_ui_at) {
            reopen_ui_at = 0.0;
            tv_outputs_reopen_ui(&a.out);
        }
        while (SDL_PollEvent(&ev)) {
            if (tv_outputs_handle_event(&a.out, &ev)) {
                /* a display that has just been plugged in gets the forced mode */
                if (a.out.show && tv_app_outmode_apply(&a) < 0) {
                    tv_app_notify(&a, now_s(), "Output can't force the resolution, left as is");
                }
                /* the compositor may minimize the panel window while the outputs
                 * are being laid out anew: replace it once that has settled */
                reopen_ui_at = now_s() + 2.5;
            }
            tv_button b = TV_BTN_NONE;
            int down = 0;
            if (ev.type == SDL_QUIT) {
                quit = 1;
            } else if (ev.type == SDL_JOYBUTTONDOWN || ev.type == SDL_JOYBUTTONUP) {
                b = tv_padmap_from_joy(ev.jbutton.button);
                down = ev.type == SDL_JOYBUTTONDOWN;
            } else if ((ev.type == SDL_KEYDOWN && !ev.key.repeat) || ev.type == SDL_KEYUP) {
                if (ev.key.keysym.sym == SDLK_ESCAPE) {
                    quit = 1;
                }
                b = key_to_button(ev.key.keysym.sym);
                down = ev.type == SDL_KEYDOWN;
            } else if (ev.type == SDL_JOYDEVICEADDED && !joy) {
                joy = SDL_JoystickOpen(ev.jdevice.which);
            } else if (ev.type == SDL_JOYDEVICEREMOVED && joy && ev.jdevice.which == SDL_JoystickInstanceID(joy)) {
                /* forget it, so a pad plugged in again is taken; no button stays held */
                SDL_JoystickClose(joy);
                joy = NULL;
                tv_pad_init(&pad);
                tv_ui_release(ui, TV_BTN_A, t_frame); /* a held key of the beat slicer would never be let go */
            }
            if (b != TV_BTN_NONE) {
                tv_pad_set(&pad, b, down, SDL_GetTicks());
                if (down) {
                    if ((b == TV_BTN_START && tv_pad_held(&pad, TV_BTN_MENU)) ||
                        (b == TV_BTN_MENU && tv_pad_held(&pad, TV_BTN_START))) {
                        quit = 1; /* Menu+Start, like the other apps on the handheld */
                    } else {
                        tv_ui_button(ui, b, &pad, t_frame);
                    }
                } else {
                    tv_ui_release(ui, b, t_frame);
                }
            }
        }
        if (press && *press && frames >= 10 && frames % 5 == 0) {
            static const char keys[] = "udlraLRbxy";
            static const tv_button btns[] = {TV_BTN_UP, TV_BTN_DOWN, TV_BTN_LEFT, TV_BTN_RIGHT, TV_BTN_A,
                                             TV_BTN_L1, TV_BTN_R1,   TV_BTN_B,    TV_BTN_X,     TV_BTN_Y};
            char key = *press++;
            const char *k = strchr(keys, key);
            if (key == 'A') {
                tv_ui_release(ui, TV_BTN_A, t_frame);
            } else if (k) {
                tv_ui_button(ui, btns[k - keys], &pad, t_frame);
            }
        }
        tv_button rep = tv_pad_repeat(&pad, SDL_GetTicks());
        if (rep != TV_BTN_NONE) {
            tv_ui_button(ui, rep, &pad, t_frame);
        }

        tv_midi_poll(a.midi, &a, t_frame);
        tv_osc_poll(a.osc, &a, t_frame);
        tv_web_poll(a.web, &a, t_frame);
        /* The programmed show: move on when the cue on air has run its time. */
        int cue = tv_cues_tick(&a.cues, t_frame, a.tempo.bpm);
        if (cue >= 0) {
            tv_cues_apply(&a.cues, cue, &a.deck, t_frame);
        }

        double t_ev = now_s();
        tv_outputs_bind_ui(&a.out); /* any window works for off-screen rendering */
        tv_shaderlib_poll(&a.lib, t_ev);
        tv_engine_thumbs_poll(a.engine, 1); /* one per frame: no visible hitch at start or on a reload */
        if (!a.deck.freeze) {
            tv_engine_render(a.engine, &a.deck, t_ev, tv_control_shader_beat(&a.ctl, t_ev));
        }
        double t_comp = now_s();

        /* GPU time: every 30th frame wait for the GPU to finish the composition
         * and time it. Doing it every frame would cost throughput. */
        if (frames % 30 == 0) {
            double t0 = now_s();
            glFinish();
            a.gpu_ms = (now_s() - t0) * 1000.0;
        }

        /* The panel is a control surface, not the show: while a show output
         * exists it is redrawn at a fraction of the frame rate, which gives
         * its GPU time back to the composition. Without a show output the
         * panel paces the loop and is drawn every frame. */
        int last = max_frames && frames + 1 >= max_frames;
        int ui_now = !a.out.show || frames % ui_every == 0 || last;
        if (ui_now) {
            tv_ui_draw(ui, t_ev);
        }
        if (last && dump) {
            char path[600];
            snprintf(path, sizeof path, "%s-ui.ppm", dump);
            dump_ppm(path, a.out.ui_w, a.out.ui_h);
            /* The show picture: the composition 1:1 at the master level. */
            tv_gl_target shot;
            if (tv_gl_target_create(&shot, tv_engine_width(a.engine), tv_engine_height(a.engine)) == 0) {
                glBindFramebuffer(GL_FRAMEBUFFER, shot.fbo);
                glViewport(0, 0, shot.width, shot.height);
                glDisable(GL_BLEND);
                glUseProgram(present_prog);
                glUniform1f(present_gain, a.deck.blackout ? 0.0f : a.deck.master);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, tv_engine_texture(a.engine));
                tv_gl_quad_draw();
                snprintf(path, sizeof path, "%s-show.ppm", dump);
                dump_ppm(path, shot.width, shot.height);
                tv_gl_target_destroy(&shot);
            }
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        }
        double t_submit = now_s();
        if (ui_now) {
            tv_outputs_swap_ui(&a.out);
        }
        double t_swap = now_s();
        if (tv_outputs_bind_show(&a.out)) {
            present_show(&a, present_prog, present_gain, &pin);
            tv_outputs_swap_show(&a.out);
        }
        cpu_acc += t_submit - t_frame;
        prof[0] += t_ev - t_frame;
        prof[1] += t_comp - t_ev;
        prof[2] += t_submit - t_comp;
        prof[3] += t_swap - t_submit;
        prof[4] += now_s() - t_swap;

        frames++;
        stat_frames++;
        double t = now_s();
        if (t - stat_t >= 1.0) {
            a.fps = stat_frames / (t - stat_t);
            a.cpu_ms = cpu_acc / stat_frames * 1000.0;
            if (profile) {
                double k = 1000.0 / stat_frames;
                fprintf(stderr,
                        "turvj: %.1f fps | events %.2f comp %.2f ui %.2f ui-swap %.2f show %.2f ms | gpu %.2f\n", a.fps,
                        prof[0] * k, prof[1] * k, prof[2] * k, prof[3] * k, prof[4] * k, a.gpu_ms);
            }
            memset(prof, 0, sizeof prof);
            stat_frames = 0;
            cpu_acc = 0;
            stat_t = t;
        }
        if (t - last_save >= AUTOSAVE_PERIOD_S) {
            last_save = t;
            if (tv_app_save(&a, 0) < 0) {
                tv_app_notify(&a, t, "Autosave failed");
            }
        }
        if (max_frames && frames >= max_frames) {
            quit = 1;
        }
    }

    tv_app_save(&a, 0);
    tv_web_stop(a.web);
    tv_osc_close(a.osc);
    tv_midi_close(a.midi);
    tv_ui_destroy(ui);
    tv_engine_destroy(a.engine);
    tv_outputs_destroy(&a.out);
    if (joy) {
        SDL_JoystickClose(joy);
    }
    SDL_Quit();
    return 0;
}
