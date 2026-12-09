/* osc_map.c - see osc_map.h. */
#include "osc_map.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void tv_osc_map_init(tv_osc_map *m)
{
    memset(m, 0, sizeof *m);
}

/* Writes a formatted address; returns its length, or 0 if it does not fit. */
static size_t gen(char *out, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(out, cap, fmt, ap);
    va_end(ap);
    return w > 0 && (size_t)w < cap ? (size_t)w : 0;
}

size_t tv_osc_address_gen(char *out, size_t cap, tv_ctl_kind kind, int a, int b)
{
    if (!out || cap == 0) {
        return 0;
    }
    switch (kind) {
    case TV_CTL_TRIGGER:
        return a >= 0 && a < TV_LAYERS && b >= 0 && b < TV_COLUMNS ? gen(out, cap, "/layer/%d/slot/%d", a, b) : 0;
    case TV_CTL_TRIGGER_COLUMN:
        return a >= 0 && a < TV_COLUMNS ? gen(out, cap, "/column/%d", a) : 0;
    case TV_CTL_CLEAR_LAYER:
        return a >= 0 && a < TV_LAYERS ? gen(out, cap, "/layer/%d/clear", a) : 0;
    case TV_CTL_BYPASS:
        return a >= 0 && a < TV_LAYERS ? gen(out, cap, "/layer/%d/bypass", a) : 0;
    case TV_CTL_FX_TOGGLE:
        if (a == -1) {
            return b >= 0 && b < TV_MASTER_FX ? gen(out, cap, "/master/fx/%d", b) : 0;
        }
        return a >= 0 && a < TV_LAYERS && b >= 0 && b < TV_LAYER_FX ? gen(out, cap, "/layer/%d/fx/%d", a, b) : 0;
    case TV_CTL_BLEND_STEP:
        if (a < 0 || a >= TV_LAYERS) {
            return 0;
        }
        return gen(out, cap, "/layer/%d/blend/%s", a, b > 0 ? "next" : "prev");
    case TV_CTL_XITION_STEP:
        if (a < 0 || a >= TV_LAYERS) {
            return 0;
        }
        return gen(out, cap, "/layer/%d/xition/%s", a, b > 0 ? "next" : "prev");
    case TV_CTL_SIDE:
        if (a < 0 || a >= TV_LAYERS || (b != TV_XFADE_A && b != TV_XFADE_B)) {
            return 0;
        }
        return gen(out, cap, "/layer/%d/side/%s", a, b == TV_XFADE_A ? "a" : "b");
    case TV_CTL_SELECT_LAYER:
        return a >= 0 && a < TV_LAYERS ? gen(out, cap, "/layer/%d/select", a) : 0;
    case TV_CTL_SLICE_LAYER:
        return a >= 0 && a < TV_LAYERS ? gen(out, cap, "/layer/%d/slicelayer", a) : 0;
    case TV_CTL_BLACKOUT:
        return gen(out, cap, "/blackout");
    case TV_CTL_FREEZE:
        return gen(out, cap, "/freeze");
    case TV_CTL_TAP:
        return gen(out, cap, "/tap");
    case TV_CTL_ACCENT:
        return gen(out, cap, "/accent");
    case TV_CTL_BPM_RESET:
        return gen(out, cap, "/bpmreset");
    case TV_CTL_SLICE: {
        int div = tv_slice_div(a);
        return div ? gen(out, cap, "/slice/%d", div) : 0;
    }
    case TV_CTL_OPACITY:
        return a >= 0 && a < TV_LAYERS ? gen(out, cap, "/layer/%d/opacity", a) : 0;
    case TV_CTL_MASTER:
        return gen(out, cap, "/master/opacity");
    case TV_CTL_CROSSFADE:
        return gen(out, cap, "/master/crossfade");
    case TV_CTL_TRANSITION:
        return a >= 0 && a < TV_LAYERS ? gen(out, cap, "/layer/%d/transition", a) : 0;
    case TV_CTL_PARAM:
        return a >= 0 && a < TV_FX_PARAMS ? gen(out, cap, "/param/%d", a) : 0;
    default:
        return 0;
    }
}

tv_osc_val_type tv_osc_val_type_of(tv_ctl_kind kind)
{
    return tv_ctl_is_continuous(kind) ? TV_OSC_VAL_FLOAT : TV_OSC_VAL_BOOL;
}

size_t tv_osc_type_label(char *out, size_t cap, tv_osc_val_type type, int min, int max)
{
    if (!out || cap == 0) {
        return 0;
    }
    switch (type) {
    case TV_OSC_VAL_FLOAT:
        return gen(out, cap, "Float 0.0 - 1.0");
    case TV_OSC_VAL_INT:
        return gen(out, cap, "Int %d - %d", min, max);
    case TV_OSC_VAL_BOOL:
    default:
        return gen(out, cap, "Bool");
    }
}

size_t tv_osc_describe(char *out, size_t cap, tv_ctl ctl)
{
    char addr[TV_OSC_ADDR_LEN];
    char label[32];
    if (!out || cap == 0 || !tv_osc_address_gen(addr, sizeof addr, ctl.kind, ctl.a, ctl.b)) {
        return 0;
    }
    tv_osc_val_type type = tv_osc_val_type_of(ctl.kind);
    if (!tv_osc_type_label(label, sizeof label, type, 0, 0)) {
        return 0;
    }
    return gen(out, cap, "%s (%s)", addr, label);
}

size_t tv_osc_describe_param(char *out, size_t cap, tv_osc_param_target target, int a, int b, int param)
{
    char addr[TV_OSC_ADDR_LEN];
    char label[32];
    size_t n = 0;
    if (!out || cap == 0 || param < 0 || param >= TV_FX_PARAMS) {
        return 0;
    }
    switch (target) {
    case TV_OSC_PARAM_MASTER_FX:
        n = a >= 0 && a < TV_MASTER_FX ? gen(addr, sizeof addr, "/master/fx/%d/param/%d", a, param) : 0;
        break;
    case TV_OSC_PARAM_LAYER_FX:
        n = a >= 0 && a < TV_LAYERS && b >= 0 && b < TV_LAYER_FX
                ? gen(addr, sizeof addr, "/layer/%d/fx/%d/param/%d", a, b, param)
                : 0;
        break;
    case TV_OSC_PARAM_SLOT:
        n = a >= 0 && a < TV_LAYERS && b >= 0 && b < TV_COLUMNS
                ? gen(addr, sizeof addr, "/layer/%d/slot/%d/param/%d", a, b, param)
                : 0;
        break;
    case TV_OSC_PARAM_FOCUS:
        n = gen(addr, sizeof addr, "/param/%d", param);
        break;
    default:
        return 0;
    }
    if (!n || !tv_osc_type_label(label, sizeof label, TV_OSC_VAL_FLOAT, 0, 0)) {
        return 0;
    }
    return gen(out, cap, "%s (%s)", addr, label);
}

int tv_osc_declare(tv_osc_map *m, tv_ctl ctl)
{
    char addr[TV_OSC_ADDR_LEN];
    if (!tv_osc_address_gen(addr, sizeof addr, ctl.kind, ctl.a, ctl.b)) {
        return -1;
    }
    tv_osc_val_type type = tv_osc_val_type_of(ctl.kind);
    for (int i = 0; i < m->count; i++) {
        if (strcmp(m->items[i].addr, addr) == 0) {
            m->items[i].ctl = ctl; /* declared again: the address is the same */
            m->items[i].val_type = type;
            m->items[i].int_min = 0;
            m->items[i].int_max = 0;
            return i;
        }
    }
    if (m->count >= TV_OSC_MAX_ADDRESSES) {
        return -1;
    }
    tv_osc_entry *e = &m->items[m->count++];
    snprintf(e->addr, sizeof e->addr, "%s", addr);
    e->ctl = ctl;
    e->val_type = type;
    e->int_min = 0;
    e->int_max = 0;
    return m->count - 1;
}

static void decl(tv_osc_map *m, tv_ctl_kind kind, int a, int b)
{
    tv_ctl ctl = {kind, a, b};
    tv_osc_declare(m, ctl);
}

void tv_osc_declare_all(tv_osc_map *m)
{
    for (int layer = 0; layer < TV_LAYERS; layer++) {
        for (int col = 0; col < TV_COLUMNS; col++) {
            decl(m, TV_CTL_TRIGGER, layer, col);
        }
        decl(m, TV_CTL_CLEAR_LAYER, layer, 0);
        decl(m, TV_CTL_BYPASS, layer, 0);
        for (int f = 0; f < TV_LAYER_FX; f++) {
            decl(m, TV_CTL_FX_TOGGLE, layer, f);
        }
        decl(m, TV_CTL_BLEND_STEP, layer, 1);
        decl(m, TV_CTL_BLEND_STEP, layer, -1);
        decl(m, TV_CTL_XITION_STEP, layer, 1);
        decl(m, TV_CTL_XITION_STEP, layer, -1);
        decl(m, TV_CTL_SIDE, layer, TV_XFADE_A);
        decl(m, TV_CTL_SIDE, layer, TV_XFADE_B);
        decl(m, TV_CTL_SELECT_LAYER, layer, 0);
        decl(m, TV_CTL_SLICE_LAYER, layer, 0);
        decl(m, TV_CTL_OPACITY, layer, 0);
        decl(m, TV_CTL_TRANSITION, layer, 0);
    }
    for (int col = 0; col < TV_COLUMNS; col++) {
        decl(m, TV_CTL_TRIGGER_COLUMN, col, 0);
    }
    for (int f = 0; f < TV_MASTER_FX; f++) {
        decl(m, TV_CTL_FX_TOGGLE, -1, f);
    }
    decl(m, TV_CTL_MASTER, 0, 0);
    decl(m, TV_CTL_CROSSFADE, 0, 0);
    decl(m, TV_CTL_BLACKOUT, 0, 0);
    decl(m, TV_CTL_FREEZE, 0, 0);
    decl(m, TV_CTL_TAP, 0, 0);
    decl(m, TV_CTL_ACCENT, 0, 0);
    decl(m, TV_CTL_BPM_RESET, 0, 0);
    for (int step = 0; step < TV_SLICE_STEPS; step++) {
        decl(m, TV_CTL_SLICE, step, 0);
    }
    for (int p = 0; p < TV_FX_PARAMS; p++) {
        decl(m, TV_CTL_PARAM, p, 0);
    }
}

const char *tv_osc_address_of(const tv_osc_map *m, const tv_ctl *ctl)
{
    char addr[TV_OSC_ADDR_LEN];
    if (!tv_osc_address_gen(addr, sizeof addr, ctl->kind, ctl->a, ctl->b)) {
        return NULL;
    }
    int i = tv_osc_lookup(m, addr);
    return i >= 0 ? m->items[i].addr : NULL;
}

int tv_osc_lookup(const tv_osc_map *m, const char *addr)
{
    if (!addr || !*addr) {
        return -1;
    }
    for (int i = 0; i < m->count; i++) {
        if (strcmp(m->items[i].addr, addr) == 0) {
            return i;
        }
    }
    return -1;
}

/* --- decoding one OSC packet ------------------------------------------- */

static int be32(const unsigned char *p)
{
    return (int)(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3]);
}

static uint64_t be64(const unsigned char *p)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) {
        v = (v << 8) | p[i];
    }
    return v;
}

static float be_float(const unsigned char *p)
{
    uint32_t u = (uint32_t)be32(p);
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

static double be_double(const unsigned char *p)
{
    uint64_t u = be64(p);
    double d;
    memcpy(&d, &u, sizeof d);
    return d;
}

/* Reads one OSC string at p: bytes up to a NUL, padded to a multiple of 4.
 * This is the format OSC over UDP actually uses - there is no length prefix.
 * On success returns the pointer past it and, if text is not NULL, copies the
 * string NUL-terminated (truncated to cap-1). */
static const unsigned char *read_str(const unsigned char *p, const unsigned char *end, char *text, size_t cap, int *ok)
{
    *ok = 0;
    if (p >= end) {
        return NULL;
    }
    const unsigned char *nul = memchr(p, 0, (size_t)(end - p));
    if (!nul) {
        return NULL; /* the string is not NUL-terminated inside the packet */
    }
    size_t n = (size_t)(nul - p);
    size_t adv = (n + 1 + 3) & ~(size_t)3; /* the bytes plus their NUL, padded to 4 */
    if ((size_t)(end - p) < adv) {
        return NULL;
    }
    if (text && cap > 0) {
        size_t k = n < cap - 1 ? n : cap - 1;
        memcpy(text, p, k);
        text[k] = 0;
    }
    *ok = 1;
    return p + adv;
}

/* Decodes one packet: a plain message, or a bundle whose messages are
 * unwrapped in order (nested bundles too, to a depth of 4). A packet is what
 * OSC over UDP puts on the wire: it starts with the address (or "#bundle"),
 * strings are NUL-terminated and padded to 4 bytes, and there is no size
 * prefix anywhere. Returns how many messages were written to out, or 0 if the
 * packet is damaged or holds no message. */
static int decode_packet(const unsigned char *p, const unsigned char *end, tv_osc_msg *out, int max, int depth)
{
    if (!p || p >= end || max <= 0) {
        return 0;
    }
    const unsigned char *body = p;
    const unsigned char *bend = end;
    if (end - body >= 8 && memcmp(body, "#bundle", 7) == 0 && body[7] == 0) {
        if (depth >= 4 || bend - body < 16) {
            return 0; /* the 8-byte time tag is missing */
        }
        const unsigned char *q = body + 16; /* past "#bundle\0" and the time tag */
        int got = 0;
        while (bend - q >= 4 && got < max) {
            int k = be32(q); /* byte length of this element's contents (OSC 1.0) */
            if (k <= 0 || (size_t)k > (size_t)(bend - q - 4)) {
                break; /* damaged: stop where the packet stops making sense */
            }
            int r = decode_packet(q + 4, q + 4 + (size_t)k, out + got, max - got, depth + 1);
            if (r > 0) {
                got += r;
            }
            q += 4 + (size_t)k;
        }
        return got;
    }
    tv_osc_msg *m = &out[0];
    m->nvals = 0;
    int ok = 0;
    const unsigned char *q = read_str(body, bend, m->addr, sizeof m->addr, &ok);
    if (!ok || m->addr[0] != '/') {
        return 0; /* no OSC address, or not NUL-terminated */
    }
    /* The type tag string is optional: a message with no arguments (a button
     * press sent as just an address) has none. A tag that is there but
     * damaged makes the whole message damaged. */
    char tags[TV_OSC_MAX_ARGS + 2];
    if (q < bend) {
        int ok2 = 0;
        const unsigned char *q2 = read_str(q, bend, tags, sizeof tags, &ok2);
        if (!ok2 || tags[0] != ',') {
            return 0;
        }
        q = q2;
        for (char *t = tags + 1; *t && m->nvals < TV_OSC_MAX_ARGS; t++) {
            if (*t == 'i') {
                if (bend - q < 4) {
                    return 0; /* the argument is cut */
                }
                m->vals[m->nvals++] = (float)be32(q);
                q += 4;
            } else if (*t == 'f') {
                if (bend - q < 4) {
                    return 0; /* the argument is cut */
                }
                m->vals[m->nvals++] = be_float(q);
                q += 4;
            } else if (*t == 'd') {
                if (bend - q < 8) {
                    return 0; /* the argument is cut */
                }
                m->vals[m->nvals++] = (float)be_double(q);
                q += 8;
            } else if (*t == 'T' || *t == 'F') {
                m->vals[m->nvals++] = *t == 'T' ? 1.0f : 0.0f;
            } else if (*t == 's') {
                int ok3 = 0;
                q = read_str(q, bend, NULL, 0, &ok3);
                if (!ok3) {
                    return 0; /* the string is cut */
                }
            } else if (*t == 'b') {
                if (bend - q < 4) {
                    return 0; /* the blob size is cut */
                }
                int k = be32(q);
                if (k < 0) {
                    return 0; /* negative blob size */
                }
                size_t padded = ((size_t)k + 3) & ~(size_t)3; /* blob bytes, padded to 4 */
                if (padded > (size_t)(bend - q - 4)) {
                    return 0; /* the blob is cut */
                }
                q += 4 + padded;
            } else if (*t == 'N' || *t == 'I') {
                /* nothing / undefined: no value */
            } else {
                return 0; /* an unknown type tag: the message is damaged */
            }
        }
    }
    return 1;
}

int tv_osc_decode(const unsigned char *buf, int len, tv_osc_msg *out, int max)
{
    if (!buf || len <= 0 || !out || max <= 0) {
        return 0;
    }
    int k = decode_packet((const unsigned char *)buf, (const unsigned char *)buf + len, out, max, 0);
    return k > 0 ? k : 0;
}

/* The current state of a toggle control: 1 on, 0 off, -1 if it cannot be
 * read. Used to make an absolute 0/1 message a no-op when the toggle is
 * already in that state, so sending 1 twice does not flip it back. */
static int tv_osc_toggle_state(const tv_control *c, const tv_ctl *ctl)
{
    const tv_deck *d = c->deck;
    if (!d) {
        return -1;
    }
    switch (ctl->kind) {
    case TV_CTL_BYPASS:
        return ctl->a >= 0 && ctl->a < TV_LAYERS ? d->layers[ctl->a].bypass : -1;
    case TV_CTL_FX_TOGGLE: {
        const tv_fx *f = NULL;
        if (ctl->a == -1 && ctl->b >= 0 && ctl->b < TV_MASTER_FX) {
            f = &d->master_fx[ctl->b];
        } else if (ctl->a >= 0 && ctl->a < TV_LAYERS && ctl->b >= 0 && ctl->b < TV_LAYER_FX) {
            f = &d->layers[ctl->a].fx[ctl->b];
        }
        return f ? f->enabled : -1;
    }
    case TV_CTL_SIDE:
        return ctl->a >= 0 && ctl->a < TV_LAYERS ? d->layers[ctl->a].side == (tv_xfade_side)ctl->b : -1;
    case TV_CTL_SLICE_LAYER:
        return ctl->a >= 0 && ctl->a < TV_LAYERS ? (d->slice_layers >> ctl->a) & 1 : -1;
    case TV_CTL_BLACKOUT:
        return d->blackout;
    case TV_CTL_FREEZE:
        return d->freeze;
    case TV_CTL_ACCENT:
        return !c->accents_off;
    default:
        return -1;
    }
}

/* Reads a non-negative canonical decimal index ("0", "1", .. "31") up to `end_ch`.
 * Rejects signs, spaces, empty segments and leading zeros like "01". */
static const char *parse_idx(const char *p, char end_ch, int *out)
{
    if (!p || *p < '0' || *p > '9') {
        return NULL;
    }
    if (*p == '0' && p[1] >= '0' && p[1] <= '9') {
        return NULL;
    }
    int v = 0;
    while (*p >= '0' && *p <= '9') {
        if (v > 1000) {
            return NULL;
        }
        v = v * 10 + (*p++ - '0');
    }
    if (*p != end_ch) {
        return NULL;
    }
    *out = v;
    return end_ch ? p + 1 : p;
}

/* Matches direct parameter addresses:
 *   /master/fx/F/param/P
 *   /layer/L/fx/F/param/P
 *   /layer/L/slot/C/param/P
 * Returns 1 if applied, 0 if the address does not match or the target is empty. */
static int apply_direct_param(const tv_osc_msg *msg, tv_control *c)
{
    tv_deck *d = c->deck;
    if (!d || msg->nvals <= 0) {
        return 0;
    }
    float v = msg->vals[0];
    if (!(v == v)) {
        return 0; /* NaN */
    }
    if (v < 0.0f) {
        v = 0.0f;
    } else if (v > 1.0f) {
        v = 1.0f;
    }
    const char *s = msg->addr;
    float *params = NULL;
    int p = -1;
    if (strncmp(s, "/master/fx/", 11) == 0) {
        int f = -1;
        const char *q = parse_idx(s + 11, '/', &f);
        if (!q || strncmp(q, "param/", 6) != 0 || !parse_idx(q + 6, '\0', &p)) {
            return 0;
        }
        if (f >= 0 && f < TV_MASTER_FX && d->master_fx[f].name[0]) {
            params = d->master_fx[f].params;
        }
    } else if (strncmp(s, "/layer/", 7) == 0) {
        int l = -1;
        const char *q = parse_idx(s + 7, '/', &l);
        if (!q || l < 0 || l >= TV_LAYERS) {
            return 0;
        }
        if (strncmp(q, "fx/", 3) == 0) {
            int f = -1;
            const char *r = parse_idx(q + 3, '/', &f);
            if (!r || strncmp(r, "param/", 6) != 0 || !parse_idx(r + 6, '\0', &p)) {
                return 0;
            }
            if (f >= 0 && f < TV_LAYER_FX && d->layers[l].fx[f].name[0]) {
                params = d->layers[l].fx[f].params;
            }
        } else if (strncmp(q, "slot/", 5) == 0) {
            int col = -1;
            const char *r = parse_idx(q + 5, '/', &col);
            if (!r || strncmp(r, "param/", 6) != 0 || !parse_idx(r + 6, '\0', &p)) {
                return 0;
            }
            if (col >= 0 && col < d->columns && d->layers[l].slots[col].kind == TV_SLOT_SOURCE) {
                params = d->layers[l].slots[col].params;
            }
        }
    }
    if (!params || p < 0 || p >= TV_FX_PARAMS) {
        return 0;
    }
    params[p] = v;
    return 1;
}

int tv_osc_map_apply(tv_osc_map *m, const tv_osc_msg *msg, tv_control *c, double now)
{
    if (!m || !msg || !c) {
        return 0;
    }
    int i = tv_osc_lookup(m, msg->addr);
    if (i < 0) {
        return apply_direct_param(msg, c);
    }
    const tv_osc_entry *e = &m->items[i];
    float v = 1.0f;
    if (msg->nvals > 0) {
        v = msg->vals[0];
        if (!(v == v)) {
            return 0; /* NaN */
        }
        if (e->val_type == TV_OSC_VAL_BOOL) {
            v = v > 0.0f ? 1.0f : 0.0f;
        } else if (e->val_type == TV_OSC_VAL_INT) {
            if (v < (float)e->int_min) {
                v = (float)e->int_min;
            } else if (v > (float)e->int_max) {
                v = (float)e->int_max;
            }
        } else {
            if (v < 0.0f) {
                v = 0.0f; /* Float 0.0 - 1.0 clamps to 0..1 */
            } else if (v > 1.0f) {
                v = 1.0f;
            }
        }
    } else if (e->val_type == TV_OSC_VAL_BOOL) {
        v = 1.0f; /* a message with no value presses/flips a Bool control */
    } else {
        return 0; /* a Float or Int control needs a value */
    }
    tv_ctl_kind kind = e->ctl.kind;
    if (msg->nvals > 0 && e->val_type == TV_OSC_VAL_BOOL &&
        (kind == TV_CTL_BYPASS || kind == TV_CTL_FX_TOGGLE || kind == TV_CTL_SIDE || kind == TV_CTL_SLICE_LAYER ||
         kind == TV_CTL_BLACKOUT || kind == TV_CTL_FREEZE || kind == TV_CTL_ACCENT)) {
        /* With a Bool value, a toggle is absolute (false/0 = off, true/1 = on)
         * and does nothing if already in that state; with no value it falls
         * through and flips once. */
        int want = v > 0.0f;
        int have = tv_osc_toggle_state(c, &e->ctl);
        if (have < 0 || have == want) {
            return 0; /* unknown state, or already in that state */
        }
        /* the state has to change and a toggle flips on a press, so send
         * a press: tv_control_apply ignores the number for these kinds */
        return tv_control_apply(c, &e->ctl, 1.0f, now);
    }
    return tv_control_apply(c, &e->ctl, v, now);
}

int tv_osc_map_apply_text(tv_osc_map *m, const char *text, tv_control *c, double now)
{
    if (!text || !c) {
        return 0;
    }
    int applied = 0;
    const char *line = text;
    while (line && *line) {
        const char *eol = strchr(line, '\n');
        size_t len = eol ? (size_t)(eol - line) : strlen(line);
        char buf[TV_OSC_ADDR_LEN + 64];
        if (len >= sizeof buf) {
            len = sizeof buf - 1;
        }
        memcpy(buf, line, len);
        buf[len] = 0;
        line = eol ? eol + 1 : NULL;

        char *s = buf;
        while (*s == ' ' || *s == '\t' || *s == '\r') {
            s++;
        }
        if (!*s || *s == '#') {
            continue;
        }
        tv_osc_msg msg;
        char *sep = s;
        while (*sep && *sep != ' ' && *sep != '\t' && *sep != ',' && *sep != '\r') {
            sep++;
        }
        int has_val = 0;
        if (*sep) {
            *sep = 0;
            char *num = sep + 1;
            while (*num == ' ' || *num == '\t' || *num == ',') {
                num++;
            }
            char *endp;
            float v = (float)strtod(num, &endp);
            has_val = endp != num && v == v; /* not empty and not NaN */
            if (has_val) {
                msg.vals[0] = v;
            }
        }
        size_t alen = strlen(s);
        if (alen >= sizeof msg.addr) {
            alen = sizeof msg.addr - 1;
        }
        memcpy(msg.addr, s, alen);
        msg.addr[alen] = 0;
        msg.nvals = has_val ? 1 : 0;
        applied += tv_osc_map_apply(m, &msg, c, now);
    }
    return applied;
}
