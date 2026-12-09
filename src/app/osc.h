/* osc.h - Open Sound Control in, over UDP.
 *
 * TurVJ listens on one UDP port (enabled with --osc PORT, off by default) for
 * OSC messages and carries them out through the same control vocabulary as the
 * panel and MIDI (core/control.h). Every control has an address made for it
 * when it is declared (core/osc_map.h): /layer/0/opacity, /master/crossfade,
 * /blackout, ... - the full table is in docs/OSC.md.
 *
 * Messages arrive as binary OSC packets (plain messages and bundles), from
 * anything on the network: a laptop running TouchDesigner or Max/MSP, a
 * lighting desk, a phone, or `sendosc` from a shell. Addresses are matched
 * exactly; unknown ones are ignored.
 *
 * If the port cannot be opened TurVJ runs without OSC input.
 */
#ifndef TV_OSC_H
#define TV_OSC_H

#include "app.h"

typedef struct tv_osc tv_osc;

/* Opens a UDP socket on `port` and declares every control address on it.
 * Returns NULL (with a line on stderr) if the port is taken or the socket
 * cannot be created. */
tv_osc *tv_osc_open(int port);
void tv_osc_close(tv_osc *o);

/* Call once per frame from the frame loop: reads waiting packets (at most 64
 * per frame), decodes them and applies their messages to the composition. */
void tv_osc_poll(tv_osc *o, tv_app *app, double now);

#endif
