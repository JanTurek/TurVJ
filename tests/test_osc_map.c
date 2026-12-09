/* Tests for core/osc_map.c: the automatic addresses, the registry, the OSC
 * packet decoder and applying messages to a composition. */
#include "core/osc_map.h"
#include "t.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int near(float a, float b)
{
    return fabsf(a - b) < 1e-4f;
}

/* --- building OSC packets by hand --------------------------------------- */

static void put32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

static void put_f(unsigned char *p, float f)
{
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    p[0] = (unsigned char)(u >> 24);
    p[1] = (unsigned char)(u >> 16);
    p[2] = (unsigned char)(u >> 8);
    p[3] = (unsigned char)u;
}

/* Appends one OSC string: the bytes, a NUL, padded to a multiple of 4. This
 * is the format OSC over UDP uses - there is no length prefix. */
static unsigned char *put_str(unsigned char *p, const char *s)
{
    size_t n = strlen(s);
    memcpy(p, s, n);
    p[n] = 0;
    size_t adv = (n + 1 + 3) & ~(size_t)3;
    memset(p + n + 1, 0, adv - n - 1);
    return p + adv;
}

/* A plain message as it goes on the wire: address, type tags, then the raw
 * argument bytes. No size prefix anywhere. Returns the packet length. */
static int msg_packet(unsigned char *buf, const char *addr, const char *tags, const unsigned char *args,
                      size_t args_len)
{
    unsigned char *q = put_str(buf, addr);
    if (tags && *tags) {
        q = put_str(q, tags);
    }
    if (args_len > 0) {
        memcpy(q, args, args_len); /* the argument bytes follow the type tag */
    }
    return (int)((size_t)(q - buf) + args_len);
}

/* A bundle around already-built packets, as it goes on the wire (OSC 1.0):
 * "#bundle\0" + int64 time tag + for each packet int32(size) + size bytes.
 * The size is the byte length of the element's contents only. */
static int bundle_packet(unsigned char *buf, const unsigned char *inner[], const size_t lens[], int n)
{
    memcpy(buf, "#bundle", 7);
    buf[7] = 0;
    memset(buf + 8, 0, 8); /* time tag: zero (8 bytes) */
    unsigned char *q = buf + 16;
    for (int i = 0; i < n; i++) {
        put32(q, (uint32_t)lens[i]);
        memcpy(q + 4, inner[i], lens[i]);
        q += 4 + lens[i];
    }
    return (int)((size_t)(q - buf));
}

int main(void)
{
    static tv_osc_map m;
    char addr[TV_OSC_ADDR_LEN];

    /* --- address generation --------------------------------------------- */
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_OPACITY, 2, 0) && !strcmp(addr, "/layer/2/opacity"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_TRIGGER, 3, 31) && !strcmp(addr, "/layer/3/slot/31"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_TRIGGER_COLUMN, 7, 0) && !strcmp(addr, "/column/7"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_FX_TOGGLE, -1, 1) && !strcmp(addr, "/master/fx/1"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_FX_TOGGLE, 0, 0) && !strcmp(addr, "/layer/0/fx/0"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_BLEND_STEP, 1, -1) && !strcmp(addr, "/layer/1/blend/prev"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_XITION_STEP, 1, 1) && !strcmp(addr, "/layer/1/xition/next"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_SIDE, 0, TV_XFADE_B) && !strcmp(addr, "/layer/0/side/b"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_SELECT_LAYER, 2, 0) && !strcmp(addr, "/layer/2/select"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_SLICE_LAYER, 3, 0) && !strcmp(addr, "/layer/3/slicelayer"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_CLEAR_LAYER, 0, 0) && !strcmp(addr, "/layer/0/clear"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_BYPASS, 1, 0) && !strcmp(addr, "/layer/1/bypass"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_BLACKOUT, 0, 0) && !strcmp(addr, "/blackout"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_FREEZE, 0, 0) && !strcmp(addr, "/freeze"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_TAP, 0, 0) && !strcmp(addr, "/tap"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_ACCENT, 0, 0) && !strcmp(addr, "/accent"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_BPM_RESET, 0, 0) && !strcmp(addr, "/bpmreset"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_SLICE, 5, 0) && !strcmp(addr, "/slice/32"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_SLICE, 0, 0) && !strcmp(addr, "/slice/1"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_MASTER, 0, 0) && !strcmp(addr, "/master/opacity"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_CROSSFADE, 0, 0) && !strcmp(addr, "/master/crossfade"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_TRANSITION, 2, 0) && !strcmp(addr, "/layer/2/transition"));
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_PARAM, 6, 0) && !strcmp(addr, "/param/6"));
    /* out of range and unknown kinds get no address */
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_OPACITY, 4, 0) == 0);
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_TRIGGER, 0, TV_COLUMNS) == 0);
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_SLICE, 6, 0) == 0);
    CHECK(tv_osc_address_gen(addr, sizeof addr, TV_CTL_NONE, 0, 0) == 0);
    CHECK(tv_osc_address_gen(addr, 5, TV_CTL_TRIGGER, 0, 0) == 0); /* does not fit */

    /* --- the registry: every control declared automatically -------------- */
    tv_osc_map_init(&m);
    CHECK(m.count == 0);
    tv_osc_declare_all(&m);
    int expect = TV_LAYERS * (TV_COLUMNS + 14) /* slots, clear, bypass, select, slicelayer, 2 fx,
                                                 blend/xition/side steps, opacity, transition */
                 + TV_COLUMNS                  /* column triggers */
                 + TV_MASTER_FX                /* master effects */
                 + 2                           /* master opacity and crossfader */
                 + 5                           /* blackout, freeze, tap, accent, bpmreset */
                 + TV_SLICE_STEPS              /* the slicer's notes */
                 + TV_FX_PARAMS;               /* the parameters */
    CHECK(m.count == expect);
    CHECK(m.count <= TV_OSC_MAX_ADDRESSES);
    /* declaring twice does not duplicate */
    tv_osc_declare_all(&m);
    CHECK(m.count == expect);

    CHECK(tv_osc_lookup(&m, "/layer/0/opacity") >= 0);
    CHECK(tv_osc_lookup(&m, "/master/fx/1") >= 0);
    CHECK(tv_osc_lookup(&m, "/slice/32") >= 0);
    CHECK(tv_osc_lookup(&m, "/layer/3/slot/31") >= 0);
    CHECK(tv_osc_lookup(&m, "/param/7") >= 0);
    CHECK(tv_osc_lookup(&m, "/nope") == -1);
    CHECK(tv_osc_lookup(&m, "/LAYER/0/OPACITY") == -1); /* exact, case sensitive */
    CHECK(tv_osc_lookup(&m, "") == -1);

    tv_ctl ctl = {TV_CTL_FX_TOGGLE, -1, 1};
    const char *a = tv_osc_address_of(&m, &ctl);
    CHECK(a && !strcmp(a, "/master/fx/1"));
    ctl.kind = TV_CTL_OPACITY;
    ctl.a = 3;
    a = tv_osc_address_of(&m, &ctl);
    CHECK(a && !strcmp(a, "/layer/3/opacity"));
    ctl.a = 9; /* never declared */
    CHECK(tv_osc_address_of(&m, &ctl) == NULL);

    /* --- variable types defined by the control surface ------------------- */
    CHECK(tv_osc_val_type_of(TV_CTL_OPACITY) == TV_OSC_VAL_FLOAT);
    CHECK(tv_osc_val_type_of(TV_CTL_TRANSITION) == TV_OSC_VAL_FLOAT);
    CHECK(tv_osc_val_type_of(TV_CTL_MASTER) == TV_OSC_VAL_FLOAT);
    CHECK(tv_osc_val_type_of(TV_CTL_CROSSFADE) == TV_OSC_VAL_FLOAT);
    CHECK(tv_osc_val_type_of(TV_CTL_PARAM) == TV_OSC_VAL_FLOAT);
    CHECK(tv_osc_val_type_of(TV_CTL_TRIGGER) == TV_OSC_VAL_BOOL);
    CHECK(tv_osc_val_type_of(TV_CTL_BLACKOUT) == TV_OSC_VAL_BOOL);
    CHECK(tv_osc_val_type_of(TV_CTL_SLICE) == TV_OSC_VAL_BOOL);
    CHECK(m.items[tv_osc_lookup(&m, "/layer/0/opacity")].val_type == TV_OSC_VAL_FLOAT);
    CHECK(m.items[tv_osc_lookup(&m, "/layer/0/slot/0")].val_type == TV_OSC_VAL_BOOL);

    char desc[TV_OSC_ADDR_LEN + 32];
    CHECK(tv_osc_type_label(desc, sizeof desc, TV_OSC_VAL_BOOL, 0, 0) && !strcmp(desc, "Bool"));
    CHECK(tv_osc_type_label(desc, sizeof desc, TV_OSC_VAL_FLOAT, 0, 0) && !strcmp(desc, "Float 0.0 - 1.0"));
    CHECK(tv_osc_type_label(desc, sizeof desc, TV_OSC_VAL_INT, 0, 9) && !strcmp(desc, "Int 0 - 9"));
    tv_ctl c_fader = {TV_CTL_OPACITY, 0, 0};
    tv_ctl c_btn = {TV_CTL_TRIGGER, 1, 2};
    tv_ctl c_param = {TV_CTL_PARAM, 3, 0};
    tv_ctl c_bad = {TV_CTL_NONE, 0, 0};
    CHECK(tv_osc_describe(desc, sizeof desc, c_fader) && !strcmp(desc, "/layer/0/opacity (Float 0.0 - 1.0)"));
    CHECK(tv_osc_describe(desc, sizeof desc, c_btn) && !strcmp(desc, "/layer/1/slot/2 (Bool)"));
    CHECK(tv_osc_describe(desc, sizeof desc, c_param) && !strcmp(desc, "/param/3 (Float 0.0 - 1.0)"));
    CHECK(tv_osc_describe(desc, sizeof desc, c_bad) == 0);
    CHECK(tv_osc_describe(desc, 10, c_fader) == 0); /* does not fit */
    CHECK(tv_osc_describe_param(desc, sizeof desc, TV_OSC_PARAM_MASTER_FX, 1, 0, 2) &&
          !strcmp(desc, "/master/fx/1/param/2 (Float 0.0 - 1.0)"));
    CHECK(tv_osc_describe_param(desc, sizeof desc, TV_OSC_PARAM_LAYER_FX, 2, 1, 3) &&
          !strcmp(desc, "/layer/2/fx/1/param/3 (Float 0.0 - 1.0)"));
    CHECK(tv_osc_describe_param(desc, sizeof desc, TV_OSC_PARAM_SLOT, 1, 5, 0) &&
          !strcmp(desc, "/layer/1/slot/5/param/0 (Float 0.0 - 1.0)"));
    CHECK(tv_osc_describe_param(desc, sizeof desc, TV_OSC_PARAM_FOCUS, 0, 0, 4) &&
          !strcmp(desc, "/param/4 (Float 0.0 - 1.0)"));
    CHECK(tv_osc_describe_param(desc, sizeof desc, TV_OSC_PARAM_MASTER_FX, TV_MASTER_FX, 0, 0) == 0);
    CHECK(tv_osc_describe_param(desc, sizeof desc, TV_OSC_PARAM_LAYER_FX, 0, 0, TV_FX_PARAMS) == 0);

    /* --- applying text commands to a composition ------------------------- */
    static tv_deck d;
    tv_tempo t;
    tv_control c;
    tv_deck_init(&d);
    tv_tempo_init(&t, 0.0);
    tv_control_init(&c, &d, &t);
    tv_deck_set_slot(&d, 0, 0, TV_SLOT_CLIP, "a.mov");
    tv_deck_set_slot(&d, 1, 2, TV_SLOT_CLIP, "b.mov");
    snprintf(d.layers[0].fx[0].name, sizeof d.layers[0].fx[0].name, "grain.frag");

    CHECK(tv_osc_map_apply_text(&m, "/layer/0/opacity 0.25\n", &c, 0.0) == 1);
    CHECK(near(d.layers[0].opacity, 0.25f));
    /* negative and >1 continuous numbers clamp to 0..1 */
    CHECK(tv_osc_map_apply_text(&m, "/layer/0/opacity -0.5\n", &c, 0.0) == 1);
    CHECK(near(d.layers[0].opacity, 0.0f));
    CHECK(tv_osc_map_apply_text(&m, "/layer/0/opacity 1.5\n", &c, 0.0) == 1);
    CHECK(near(d.layers[0].opacity, 1.0f));
    /* comma separated, and a comment and blank lines around it */
    CHECK(tv_osc_map_apply_text(&m, "# set the crossfader\n\n/master/crossfade,0.75\r\n", &c, 0.0) == 1);
    CHECK(near(d.crossfade, 0.75f));
    /* a trigger with no number presses; the slot plays */
    CHECK(tv_osc_map_apply_text(&m, "/layer/0/slot/0\n", &c, 1.0) == 1);
    CHECK(d.layers[0].active == 0);
    /* a toggle takes an absolute 0/1 (>0 on, <=0 off) and does nothing if
     * already in that state; sending no number flips it once */
    CHECK(tv_osc_map_apply_text(&m, "/blackout 1\n", &c, 1.0) == 1 && d.blackout == 1);
    CHECK(tv_osc_map_apply_text(&m, "/blackout 1\n", &c, 1.0) == 0 && d.blackout == 1);
    CHECK(tv_osc_map_apply_text(&m, "/blackout 2\n", &c, 1.0) == 0 && d.blackout == 1);
    CHECK(tv_osc_map_apply_text(&m, "/blackout 0\n", &c, 1.0) == 1 && d.blackout == 0);
    CHECK(tv_osc_map_apply_text(&m, "/blackout -1\n", &c, 1.0) == 0 && d.blackout == 0);
    CHECK(tv_osc_map_apply_text(&m, "/blackout\n", &c, 1.0) == 1 && d.blackout == 1);
    CHECK(tv_osc_map_apply_text(&m, "/blackout\n", &c, 1.0) == 1 && d.blackout == 0);
    /* /accent: 1 = accents on (accents_off == 0), 0 = accents off */
    CHECK(tv_osc_map_apply_text(&m, "/accent 1\n", &c, 1.0) == 0 && c.accents_off == 0);
    CHECK(tv_osc_map_apply_text(&m, "/accent 0\n", &c, 1.0) == 1 && c.accents_off == 1);
    CHECK(tv_osc_map_apply_text(&m, "/accent 0\n", &c, 1.0) == 0 && c.accents_off == 1);
    CHECK(tv_osc_map_apply_text(&m, "/accent 1\n", &c, 1.0) == 1 && c.accents_off == 0);
    /* a continuous control with no number changes nothing */
    float op = d.layers[1].opacity;
    CHECK(tv_osc_map_apply_text(&m, "/layer/1/opacity\n", &c, 1.0) == 0);
    CHECK(near(d.layers[1].opacity, op));
    /* unknown and out-of-vocabulary addresses are skipped */
    CHECK(tv_osc_map_apply_text(&m, "/nope 1\n/layer/9/opacity 0.5\n", &c, 1.0) == 0);
    /* the slicer's notes by their divisor */
    CHECK(tv_osc_map_apply_text(&m, "/slice/16 1\n", &c, 1.0) == 1 && d.slice == 16);
    CHECK(tv_osc_map_apply_text(&m, "/slice/16 0\n", &c, 1.0) == 1 && d.slice == 0);
    /* select the layer, then its parameters reach its effect */
    CHECK(tv_osc_map_apply_text(&m, "/layer/0/select 1\n/param/3 0.5\n", &c, 1.0) == 2);
    CHECK(c.selected_layer == 0 && near(d.layers[0].fx[0].params[3], 0.5f));
    /* direct nested parameter addresses: master fx, layer fx, and generator slots */
    CHECK(tv_osc_map_apply_text(&m, "/master/fx/0/param/1 0.25\n", &c, 1.0) == 0); /* no effect yet */
    snprintf(d.master_fx[0].name, sizeof d.master_fx[0].name, "edges.frag");
    snprintf(d.master_fx[1].name, sizeof d.master_fx[1].name, "haze.frag");
    CHECK(tv_osc_map_apply_text(&m, "/master/fx/0/param/1 0.25\n/master/fx/1/param/1 0.75\n", &c, 1.0) == 2);
    CHECK(near(d.master_fx[0].params[1], 0.25f) && near(d.master_fx[1].params[1], 0.75f));
    snprintf(d.layers[0].fx[1].name, sizeof d.layers[0].fx[1].name, "blur.frag");
    CHECK(tv_osc_map_apply_text(&m, "/layer/0/fx/0/param/2 0.3\n/layer/0/fx/1/param/2 0.8\n", &c, 1.0) == 2);
    CHECK(near(d.layers[0].fx[0].params[2], 0.3f) && near(d.layers[0].fx[1].params[2], 0.8f));
    tv_deck_set_slot(&d, 2, 3, TV_SLOT_SOURCE, "plasma.frag");
    CHECK(tv_osc_map_apply_text(&m, "/layer/2/slot/3/param/4 0.6\n", &c, 1.0) == 1);
    CHECK(near(d.layers[2].slots[3].params[4], 0.6f));
    CHECK(tv_osc_map_apply_text(&m, "/layer/0/slot/0/param/0 0.5\n", &c, 1.0) == 0); /* clip, not source */
    CHECK(tv_osc_map_apply_text(&m, "/master/fx/0/param/1 -0.5\n", &c, 1.0) == 1 &&
          near(d.master_fx[0].params[1], 0.0f));
    CHECK(tv_osc_map_apply_text(&m, "/master/fx/0/param/1 1.5\n", &c, 1.0) == 1 &&
          near(d.master_fx[0].params[1], 1.0f));
    CHECK(tv_osc_map_apply_text(&m, "/master/fx/0/param/1\n", &c, 1.0) == 0);      /* missing value */
    CHECK(tv_osc_map_apply_text(&m, "/master/fx/00/param/1 0.5\n", &c, 1.0) == 0); /* non-canonical index */
    CHECK(tv_osc_map_apply_text(&m, "/master/fx/9/param/1 0.5\n", &c, 1.0) == 0);  /* out of range */
    /* transition time: 0..1 maps to 0..5 s */
    CHECK(tv_osc_map_apply_text(&m, "/layer/1/transition 0.5\n", &c, 1.0) == 1);
    CHECK(near(d.layers[1].transition, 2.5f));
    /* side, blend and xition steps */
    CHECK(tv_osc_map_apply_text(&m, "/layer/0/side/a 1\n", &c, 1.0) == 1 && d.layers[0].side == TV_XFADE_A);
    tv_blend b0 = d.layers[0].blend;
    tv_xition x0 = d.layers[0].xition;
    CHECK(tv_osc_map_apply_text(&m, "/layer/0/blend/next 1\n", &c, 1.0) == 1 && d.layers[0].blend != b0);
    CHECK(tv_osc_map_apply_text(&m, "/layer/0/xition/prev 1\n", &c, 1.0) == 1 && d.layers[0].xition != x0);
    /* a whole column triggers what it has */
    CHECK(tv_osc_map_apply_text(&m, "/column/2 1\n", &c, 2.0) == 1);
    CHECK(d.layers[1].active == 2);
    /* clear stops the layer that plays */
    CHECK(tv_osc_map_apply_text(&m, "/layer/1/clear 1\n", &c, 3.0) == 1);
    /* bpmreset puts the tempo back to 120 */
    tv_deck_set_bpm(&d, 90.0f);
    CHECK(tv_osc_map_apply_text(&m, "/bpmreset\n", &c, 4.0) == 1 && near(d.bpm, 120.0f));

    /* --- decoding OSC packets -------------------------------------------- */
    unsigned char buf[512];
    tv_osc_msg msgs[TV_OSC_MAX_MSGS];

    /* a float message */
    unsigned char args[4];
    put_f(args, 0.5f);
    int n = msg_packet(buf, "/layer/1/opacity", ",f", args, sizeof args);
    CHECK(tv_osc_decode(buf, n, msgs, TV_OSC_MAX_MSGS) == 1);
    CHECK(!strcmp(msgs[0].addr, "/layer/1/opacity") && msgs[0].nvals == 1 && near(msgs[0].vals[0], 0.5f));
    CHECK(tv_osc_map_apply(&m, &msgs[0], &c, 5.0) == 1 && near(d.layers[1].opacity, 0.5f));

    /* an int message: freeze takes an absolute 0/1, so 2 clamps to 1 and on */
    put32(args, 2);
    n = msg_packet(buf, "/freeze", ",i", args, 4);
    CHECK(tv_osc_decode(buf, n, msgs, TV_OSC_MAX_MSGS) == 1 && near(msgs[0].vals[0], 2.0f));
    CHECK(tv_osc_map_apply(&m, &msgs[0], &c, 5.0) == 1 && d.freeze == 1);

    /* OSC Bool type tags (,T and ,F) switch a toggle on and off */
    n = msg_packet(buf, "/blackout", ",T", NULL, 0);
    CHECK(tv_osc_decode(buf, n, msgs, TV_OSC_MAX_MSGS) == 1 && near(msgs[0].vals[0], 1.0f));
    CHECK(tv_osc_map_apply(&m, &msgs[0], &c, 5.0) == 1 && d.blackout == 1);
    n = msg_packet(buf, "/blackout", ",F", NULL, 0);
    CHECK(tv_osc_decode(buf, n, msgs, TV_OSC_MAX_MSGS) == 1 && near(msgs[0].vals[0], 0.0f));
    CHECK(tv_osc_map_apply(&m, &msgs[0], &c, 5.0) == 1 && d.blackout == 0);

    /* a message with no type tag at all: a button press */
    n = msg_packet(buf, "/accent", NULL, NULL, 0);
    CHECK(tv_osc_decode(buf, n, msgs, TV_OSC_MAX_MSGS) == 1 && msgs[0].nvals == 0);
    CHECK(!strcmp(msgs[0].addr, "/accent"));
    CHECK(tv_osc_map_apply(&m, &msgs[0], &c, 5.0) == 1 && c.accents_off == 1);

    /* strings and blobs are skipped, numbers kept; a blob's bytes are padded
     * to 4, so what follows it is still read */
    unsigned char mixed[64] = {0};
    put_f(mixed, 0.25f);
    unsigned char *q = put_str(mixed + 4, "hello");
    put32(q, 2); /* a blob of two bytes */
    memcpy(q + 4, "\x01\x02", 2);
    q += 8; /* the size plus the two bytes, padded to 4 */
    put_f(q, 0.5f);
    n = msg_packet(buf, "/layer/2/opacity", ",fsbf", mixed, (size_t)(q + 4 - mixed));
    CHECK(tv_osc_decode(buf, n, msgs, TV_OSC_MAX_MSGS) == 1);
    CHECK(msgs[0].nvals == 2 && near(msgs[0].vals[0], 0.25f) && near(msgs[0].vals[1], 0.5f));

    /* a bundle with two messages comes out in order */
    unsigned char inner1[64], inner2[64];
    put_f(args, 0.75f);
    int p1 = msg_packet(inner1, "/master/opacity", ",f", args, 4);
    int p2 = msg_packet(inner2, "/layer/3/bypass", NULL, NULL, 0);

    const unsigned char *inners[2] = {inner1, inner2};
    size_t lens[2] = {(size_t)p1, (size_t)p2}; /* full wire packets */
    n = bundle_packet(buf, inners, lens, 2);
    CHECK(tv_osc_decode(buf, n, msgs, TV_OSC_MAX_MSGS) == 2);
    CHECK(!strcmp(msgs[0].addr, "/master/opacity") && near(msgs[0].vals[0], 0.75f));
    CHECK(!strcmp(msgs[1].addr, "/layer/3/bypass"));
    CHECK(tv_osc_map_apply(&m, &msgs[0], &c, 6.0) == 1 && near(d.master, 0.75f));
    CHECK(tv_osc_map_apply(&m, &msgs[1], &c, 6.0) == 1 && d.layers[3].bypass == 1);

    /* a bundle with one message inside another comes out in order */
    unsigned char inner3[64];
    put_f(args, 0.25f);
    int p3 = msg_packet(inner3, "/layer/1/opacity", ",f", args, 4);
    unsigned char outer[128];
    const unsigned char *in2[1] = {inner3};
    size_t l2[1] = {(size_t)p3};
    int nb = bundle_packet(outer, in2, l2, 1);
    const unsigned char *in1[1] = {outer};
    size_t l1[1] = {(size_t)nb};
    n = bundle_packet(buf, in1, l1, 1);
    CHECK(tv_osc_decode(buf, n, msgs, TV_OSC_MAX_MSGS) == 1);
    CHECK(!strcmp(msgs[0].addr, "/layer/1/opacity") && near(msgs[0].vals[0], 0.25f));

    /* exact wire bytes from a real OSC 1.0 sender:
     * 1) button press "/blackout\0\0\0" (12 bytes) */
    static const unsigned char bo[] = {'/', 'b', 'l', 'a', 'c', 'k', 'o', 'u', 't', 0, 0, 0};
    CHECK(tv_osc_decode(bo, sizeof bo, msgs, TV_OSC_MAX_MSGS) == 1);
    CHECK(!strcmp(msgs[0].addr, "/blackout") && msgs[0].nvals == 0);

    /* 2) float message "/layer/0/opacity" (16 chars -> 4 NULs) + ",f\0\0" + 0.5f */
    static const unsigned char wire_f[] = {'/', 'l', 'a', 'y', 'e', 'r', '/', '0', '/', 'o', 'p',  'a',  'c',  'i',
                                           't', 'y', 0,   0,   0,   0,   ',', 'f', 0,   0,   0x3f, 0x00, 0x00, 0x00};
    CHECK(tv_osc_decode(wire_f, sizeof wire_f, msgs, TV_OSC_MAX_MSGS) == 1);
    CHECK(!strcmp(msgs[0].addr, "/layer/0/opacity") && msgs[0].nvals == 1 && near(msgs[0].vals[0], 0.5f));

    /* 3) real OSC 1.0 bundle: element sizes are content lengths ONLY (12 and 28) */
    static const unsigned char wire_bundle[] = {
        '#', 'b', 'u', 'n', 'd', 'l', 'e', 0,   0,    0,    0,    0,   0,   0,   0,   1,  /* time tag: immediately */
        0,   0,   0,   12,                                                                /* element 0 length = 12 */
        '/', 'b', 'l', 'a', 'c', 'k', 'o', 'u', 't',  0,    0,    0,   0,   0,   0,   28, /* element 1 length = 28 */
        '/', 'l', 'a', 'y', 'e', 'r', '/', '0', '/',  'o',  'p',  'a', 'c', 'i', 't', 'y',
        0,   0,   0,   0,   ',', 'f', 0,   0,   0x3f, 0x00, 0x00, 0x00};
    CHECK(tv_osc_decode(wire_bundle, sizeof wire_bundle, msgs, TV_OSC_MAX_MSGS) == 2);
    CHECK(!strcmp(msgs[0].addr, "/blackout") && msgs[0].nvals == 0);
    CHECK(!strcmp(msgs[1].addr, "/layer/0/opacity") && msgs[1].nvals == 1 && near(msgs[1].vals[0], 0.5f));

    /* NaN argument is ignored when applied */
    unsigned char nan_args[4] = {0x7f, 0xc0, 0x00, 0x00};
    n = msg_packet(buf, "/layer/0/opacity", ",f", nan_args, 4);
    CHECK(tv_osc_decode(buf, n, msgs, TV_OSC_MAX_MSGS) == 1);
    float op_before = d.layers[0].opacity;
    CHECK(tv_osc_map_apply(&m, &msgs[0], &c, 6.0) == 0 && near(d.layers[0].opacity, op_before));

    /* empty nested bundle before a valid message does not corrupt output */
    unsigned char empty_bundle[16];
    memcpy(empty_bundle, "#bundle", 7);
    empty_bundle[7] = 0;
    memset(empty_bundle + 8, 0, 8); /* a bundle that holds no message */
    const unsigned char *mixed_b[2] = {empty_bundle, bo};
    size_t mixed_bl[2] = {sizeof empty_bundle, sizeof bo};
    n = bundle_packet(buf, mixed_b, mixed_bl, 2);
    CHECK(tv_osc_decode(buf, n, msgs, TV_OSC_MAX_MSGS) == 1);
    CHECK(!strcmp(msgs[0].addr, "/blackout") && msgs[0].nvals == 0);

    /* damaged packets decode to nothing */
    CHECK(tv_osc_decode(buf, 2, msgs, TV_OSC_MAX_MSGS) == 0); /* too short for a string */
    CHECK(tv_osc_decode(buf, -1, msgs, TV_OSC_MAX_MSGS) == 0);
    unsigned char no_nul[8] = {'/', 'a', 'b', 'c', 'd', 'e', 'f', 'g'}; /* no NUL: not a string */
    CHECK(tv_osc_decode(no_nul, sizeof no_nul, msgs, TV_OSC_MAX_MSGS) == 0);
    unsigned char no_slash[12] = {'b', 'l', 'a', 'c', 'k', 'o', 'u', 't', 0, 0, 0, 0}; /* not an OSC address */
    CHECK(tv_osc_decode(no_slash, sizeof no_slash, msgs, TV_OSC_MAX_MSGS) == 0);
    unsigned char bad_tag[32];
    int tn = msg_packet(bad_tag, "/blackout", ",x", NULL, 0); /* an unknown type tag */
    CHECK(tv_osc_decode(bad_tag, tn, msgs, TV_OSC_MAX_MSGS) == 0);
    unsigned char cut_arg[32];
    int cn = msg_packet(cut_arg, "/layer/0/opacity", ",f", NULL, 0); /* says float, none follows */
    CHECK(tv_osc_decode(cut_arg, cn, msgs, TV_OSC_MAX_MSGS) == 0);
    unsigned char huge_blob_args[4] = {0x7f, 0xff, 0xff, 0xff}; /* INT_MAX blob size */
    int hn = msg_packet(buf, "/blackout", ",b", huge_blob_args, 4);
    CHECK(tv_osc_decode(buf, hn, msgs, TV_OSC_MAX_MSGS) == 0);
    CHECK(tv_osc_decode(empty_bundle, sizeof empty_bundle, msgs, TV_OSC_MAX_MSGS) == 0);
    /* bundle with 2 trailing garbage bytes does not read past the end */
    unsigned char trail_bundle[18];
    memcpy(trail_bundle, empty_bundle, sizeof empty_bundle);
    trail_bundle[16] = 0;
    trail_bundle[17] = 1;
    CHECK(tv_osc_decode(trail_bundle, sizeof trail_bundle, msgs, TV_OSC_MAX_MSGS) == 0);

    T_DONE();
}
