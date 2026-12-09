/* app.h - the state shared by the frame loop (main.c) and the panel UI (ui.c).
 *
 * One tv_app exists for the life of the program. The composition (deck) is the
 * single source of truth: the UI, MIDI and command-line options change it
 * through core/control.h or core/deck.h, the engine renders it.
 */
#ifndef TV_APP_H
#define TV_APP_H

#include "../core/control.h"
#include "../core/cues.h"
#include "../core/deck.h"
#include "../core/outframe.h"
#include "../core/outmode.h"
#include "../core/tempo.h"
#include "../core/warp.h"
#include "../gfx/engine.h"
#include "../gfx/shaderlib.h"
#include "outputs.h"

struct tv_midi;
struct tv_osc;
struct tv_web;

typedef struct {
    tv_outputs out;
    tv_shaderlib lib;
    tv_engine *engine;
    tv_deck deck;
    tv_tempo tempo;
    tv_control ctl;
    tv_cues cues; /* the programmed show; saved with the composition */
    char clip_dir[512];
    char session_path[600]; /* where the composition is autosaved */
    char shows_dir[600];    /* where named shows are kept, one file each */
    /* The show the composition was loaded from or last saved as; "" = none yet.
     * The session file remembers it across restarts. */
    char show_name[TV_NAME_LEN];
    /* Corner pin of the projector output. It belongs to the place and the
     * projector, not to a show, so it has its own file. */
    tv_warp warp;
    char warp_path[600]; /* "" = not kept */
    int warp_edit;       /* corner being moved on the panel (0..3), -1 = none: the output then shows a guide grid */
    /* Crop and mask of the show output (core/outframe.h); like the corner pin
     * they belong to the place, so they have their own file. */
    tv_outframe frame;
    char frame_path[600]; /* "" = not kept */
    int frame_edit;       /* edge being moved on the panel (0..TV_OUTFRAME_EDGES-1), -1 = none */
    /* The video mode the operator wants on the show output; out_w = 0 leaves
     * the choice to the system. Like the corner pin it has its own file. */
    int out_w, out_h;
    float out_hz;
    char outmode_path[600];  /* "" = not kept */
    char outmode_text[2048]; /* the file: one line per monitor (core/outmode.h) */
    int outmode_changed;     /* the mode was just changed: the frame loop reopens the show window shortly */
    char message[160];       /* shown in the UI until message_until */
    double message_until;
    double freeze_start;
    double fps, cpu_ms, gpu_ms;
    struct tv_midi *midi; /* NULL = running without MIDI */
    struct tv_osc *osc;   /* NULL = running without OSC input */
    struct tv_web *web;   /* NULL = running without the web interface */
    int web_port;
} tv_app;

/* Shows a short notice in the UI for a few seconds (and logs it). */
void tv_app_notify(tv_app *a, double now, const char *text);

/* Call after any tv_control_apply(): keeps engine time consistent when freeze
 * was toggled (clips resume where they stopped). */
void tv_app_after_control(tv_app *a, double now);

/* Writes the composition and the cue list to session_path (atomically: temp file + rename) if
 * it differs from what was last written. force = 1 writes regardless.
 * Returns 1 if a file was written, 0 if nothing changed, -1 on error. */
int tv_app_save(tv_app *a, int force);

/* Loads the composition and the cue list from `path`. Returns 0, or -1 (deck left empty). */
int tv_app_load(tv_app *a, const char *path, double now);

/* Reads the corner pin from warp_path; a missing or damaged file leaves the
 * output straight. */
void tv_app_warp_load(tv_app *a);

/* Writes the corner pin to warp_path. Returns 0, or -1. */
int tv_app_warp_save(tv_app *a);

/* Reads the crop and mask from frame_path; a missing or damaged file leaves
 * the output whole. */
void tv_app_frame_load(tv_app *a);

/* Writes the crop and mask to frame_path. Returns 0, or -1. */
int tv_app_frame_save(tv_app *a);

/* ---- video mode of the show output (core/outmode.h) ----------------------
 * Done through the wlr-randr program, which talks to the compositor. */

/* Reads the wanted modes from outmode_path (one line per monitor); a missing
 * file, or no line for the monitor, means "leave it to the system". */
void tv_app_outmode_load(tv_app *a);

/* The modes the show display offers. 0 if there is no show display or
 * wlr-randr cannot be run. */
int tv_app_outmode_list(tv_app *a, tv_outmode *modes, int max);

/* Puts the show display into the wanted mode, if one is wanted and the display
 * is not in it already. Call when the display appears. Returns 1 if the mode
 * was changed, 0 if there was nothing to do, -1 if the display has no mode of
 * the wanted size or wlr-randr failed. */
int tv_app_outmode_apply(tv_app *a);

/* Makes w x h at hz the wanted mode of the monitor that is the show output
 * now (w = 0: back to the display's own favourite and no forcing), writes the
 * file and applies it. Other monitors keep their settings. Returns 0, or -1. */
int tv_app_outmode_set(tv_app *a, int w, int h, float hz);

/* ---- shows ---------------------------------------------------------------
 * A show is a composition with its cue list, saved under a name in shows_dir
 * (<name>.turvj, the same text format as the session file). Working on a show
 * changes only the autosaved session; the show's file changes when it is
 * saved, so a prepared show survives a night of improvising on top of it. */
#define TV_SHOWS_MAX 64

/* Makes `raw` a usable show name in out[TV_NAME_LEN]: characters a file name
 * cannot hold become '_', spaces at the ends go, at most 40 bytes stay.
 * Returns 0, or -1 if nothing usable is left. */
int tv_app_show_name(const char *raw, char *out);

/* Saves the composition and cue list as show `name` (replacing a show of that
 * name) and makes it the current show. Returns 0, or -1. */
int tv_app_show_save(tv_app *a, const char *name);

/* Replaces the composition and cue list with show `name`. What is on air fades
 * out over the layers' transition times; blackout and freeze stay as they are.
 * On failure (-1) nothing changes. */
int tv_app_show_load(tv_app *a, const char *name, double now);

/* Replaces the composition with an empty one; no current show afterwards. */
void tv_app_show_new(tv_app *a, double now);

/* Deletes show `name`. Returns 0, or -1. */
int tv_app_show_delete(tv_app *a, const char *name);

/* Lists the saved shows by name, sorted; returns how many (at most max). */
int tv_app_show_list(const tv_app *a, char names[][TV_NAME_LEN], int max);

#endif
