# OSC in TurVJ

TurVJ listens on one UDP port for Open Sound Control messages and carries them
out through the same control vocabulary as the panel, MIDI and the web
interface. From a laptop running TouchDesigner or Max/MSP, from a lighting
desk, from a phone, or from a shell: anything that can send a UDP packet to
the handheld can drive it.

```
turvj --osc 9000     listen for OSC on UDP port 9000
```

OSC is off unless `--osc PORT` is given: unlike the web remote, which is
protected by a PIN, an open UDP port would be a way around it, so TurVJ does
not bind one on its own. If the port is taken or cannot be opened, TurVJ says
so on stderr and runs without OSC input; everything else keeps working.
Messages are read at most 64 packets per frame, so a burst never starves the
picture.

## Every control has an address

The addresses are not a separate table to keep in step with the app: every
control gets its address automatically when it is declared, generated from
what the control already is - its kind and its indices (`src/core/osc_map.c`).
`tv_osc_declare_all()` declares the whole vocabulary at start, so from the
moment TurVJ runs every control can be reached over the wire.

L = layer 0..3, C = column 0..31, F = effect slot, P = parameter 0..7. Each
control's variable type is defined by its control surface: faders use
`Float 0.0 - 1.0`, buttons/toggles/held keys use `Bool`, and discrete option
selectors use `Int`. Pressing **Menu+Y** (MIDI learn) on any control in the
panel shows its OSC address and variable type on the status line (for example,
`/layer/0/opacity (Float 0.0 - 1.0)`).

| Address | What it does | Type |
|---|---|---|
| `/layer/L/slot/C` | trigger that clip or generator | Bool (true/none presses) |
| `/column/C` | trigger a whole column | Bool (true/none presses) |
| `/layer/L/clear` | stop the layer | Bool (true/none presses) |
| `/layer/L/bypass` | mute the layer | Bool (0/F = off, 1/T = on, none = flip) |
| `/layer/L/fx/F` | effect F of the layer on/off | Bool (0/F = off, 1/T = on, none = flip) |
| `/master/fx/F` | master effect F on/off | Bool (0/F = off, 1/T = on, none = flip) |
| `/layer/L/blend/next` | blend mode one step forward | Bool (true/none presses) |
| `/layer/L/blend/prev` | blend mode one step back | Bool (true/none presses) |
| `/layer/L/xition/next` | transition kind one step forward | Bool (true/none presses) |
| `/layer/L/xition/prev` | transition kind one step back | Bool (true/none presses) |
| `/layer/L/side/a` | crossfader side A | Bool (0/F = off, 1/T = on, none = flip) |
| `/layer/L/side/b` | crossfader side B | Bool (0/F = off, 1/T = on, none = flip) |
| `/layer/L/select` | select the layer for the parameter controls | Bool (true/none presses) |
| `/layer/L/slicelayer` | the beat slicer covers the layer or not | Bool (0/F = off, 1/T = on, none = flip) |
| `/layer/L/opacity` | opacity | Float 0.0 - 1.0 |
| `/layer/L/transition` | transition time (0..5 s) | Float 0.0 - 1.0 |
| `/master/opacity` | master level | Float 0.0 - 1.0 |
| `/master/crossfade` | crossfader (0 = side A .. 1 = side B) | Float 0.0 - 1.0 |
| `/master/fx/F/param/P` | parameter P of master effect F | Float 0.0 - 1.0 |
| `/layer/L/fx/F/param/P` | parameter P of layer L's effect F | Float 0.0 - 1.0 |
| `/layer/L/slot/C/param/P` | parameter P of layer L's generator in slot C | Float 0.0 - 1.0 |
| `/param/P` | parameter P of the selected layer's focus | Float 0.0 - 1.0 |
| `/slice/N` | hold the beat slicer at note N (1, 2, 4 .. 32) | Bool (1/T/none = hold, 0/F = release) |
| `/blackout` | blackout | Bool (0/F = off, 1/T = on, none = flip) |
| `/freeze` | freeze | Bool (0/F = off, 1/T = on, none = flip) |
| `/tap` | tap tempo | Bool (true/none presses) |
| `/accent` | shaders follow the beat or ignore it | Bool (0/F = off, 1/T = on, none = flip) |
| `/bpmreset` | tempo back to 120 BPM | Bool (true/none presses) |

A `Bool` message accepts OSC `T`/`F`, `1`/`0` (any value above 0 is true, 0 or
below is false), or no value (which presses a button or flips a toggle once).
With an explicit value, a toggle is absolute and does nothing if it is already
in that state. The beat slicer is held: `/slice/N 1` (or `/slice/N`) starts
it, `/slice/N 0` releases it. `Float 0.0 - 1.0` controls clamp to 0..1.
Addresses are matched exactly, case sensitively; unknown addresses are ignored.

## Sending

Standard OSC 1.0 packets over UDP - plain messages and bundles (bundles are
unwrapped in order, nested ones too). Argument types `f`, `d`, `i`, and `T`/`F`
are accepted; strings and blobs are skipped. From a shell, with any OSC sender:

```
sendosc localhost 9000 /layer/0/opacity 0.5
sendosc localhost 9000 /blackout
sendosc localhost 9000 /master/crossfade 0.7
```

A bundle of the three arrives and is carried out in order, within one frame.

## What was and was not tested

The address generation, the decoder (messages, bundles, nested bundles, every
argument type, damaged packets) and applying are unit-tested:
`tests/test_osc_map.c`, 158 checks, part of `make test`. The UDP side
(`src/app/osc.c`) is thin - open a socket, declare the vocabulary, read
packets per frame - but has not been run against a real sender on the device
yet.
