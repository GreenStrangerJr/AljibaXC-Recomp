# RESC resource packs (`*.res`)

Container used for the game's assets (e.g. `pl00pack.res`, `pl01pack.res`,
`title2.res`). Inspect with `tools/resc.py list|info|extract`. Extracted data
is your own and stays local; nothing here contains game assets.

## Container

| Offset | Type | Meaning |
|---|---|---|
| 0x00 | char[4] | `RESC` |
| 0x04 | u32 | entry count |
| 0x08 | char[8] | version, `"1.20"` |
| 0x10 | entry[count] | 0x20 bytes each |

Entry:

| Offset | Type | Meaning |
|---|---|---|
| +0x00 | char[8] | name, **byte-reversed**, NUL-padded (`"\0\0\0\0\0" "00p"` = `p00`) |
| +0x08 | char[4] | type, byte-reversed (`"\0omg"` = `gmo`) |
| +0x0C | u32 | size |
| +0x10 | u32 | offset from file start |
| +0x14 | u32 | flags (0; 1/2 distinguish the two `.spk` variants) |
| +0x18 | 8 bytes | zero |

Files are padded to 0x800 (sector) multiples. The names are exactly the
strings BOOT.BIN passes to its loaders (`p00`, `p00_s`, `p01`, `p01_s`).

## Entry types

| Type | Magic | Content |
|---|---|---|
| `.gmo` | `OMG.00.1PSP` | Sony PSP model: skeleton, meshes, materials, animation curves; may embed a GIM. No part or motion names (stripped). |
| `.gim` | `MIG.00.1PSP` | Sony PSP texture. Chunks: `u16 id, u16 pad, u32 size, u32 size, u32 header_offset`; image header at chunk + header_offset: `u16 len, u16 ?, u16 format, u16 order, u16 width, u16 height`. Formats 0–3 RGBA 5650/5551/4444/8888, 4–7 indexed 4/8/16/32 bit. |
| `.spk` | `SEPK1.30` | sound-effect pack of PSP VAG clips; u32 count at +8. Two variants (flags 1 and 2) with identical counts, likely alternative voice sets. |
| `.med` | none | per-character motion data: u32 motion count (matches the GMO), u32 second count, then three floats. |
| `.hat` | `HTAT1.00` | small table (40 bytes): one entry, value 0x20. Purpose unknown. |
| `.scc` | — | `vssver.scc`, a Visual SourceSafe file accidentally shipped in every pack. |

## Contents

**`pl00pack.res` — Richter (character 0), 16 entries**
- `p00.gmo`: 20 bones, **50 motions**, 3,600 curves (72 per motion), 1 embedded texture
- `p00_s.gim`: 128×128, 4-bit indexed
- `p00med.med`: 50 motions, second count 24, floats 90 / 36 / 150
- `sepl00.spk` ×2: 41 sounds each
- `w00`–`w06`, `w08`, `w11` `.gmo`: small models (`w00` has 9 bones and 3 motions; most others 2 bones, no motion), presumably weapons and sub-weapons

**`pl01pack.res` — Maria (character 1), 21 entries**
- `p01.gmo`: 19 bones, **47 motions**, 3,196 curves (68 per motion), 1 embedded texture
- `p01_s.gim`: 128×128, 4-bit indexed
- `p01med.med`: 47 motions, second count 30, floats 75 / 30 / 120 (all smaller than Richter's)
- `sepl01.spk` ×2: 48 entries / 45 clips each
- `w08` shared with Richter; `w12`–`w26`: her own models and textures (five 256×128 4-bit textures among them)

**`title2.res` — title screen, 342 entries**
- 303 `ss_NNNNx.gim` textures: 283 8-bit and 20 4-bit indexed, mostly 32×32, 64×64, 64×32 (tiles/sprite parts)
- 36 `ss_NNNNx.gmo` models with no embedded textures (they use the GIMs in the same pack)
- `setitle.spk` ×2: 7 title sounds each
- The portrait names BOOT.BIN uses on the title screen (`ss_richt`, `ss_maria`) are **not** in this pack, so they come from another file.

## Links to the code
- `Player_init` builds `"p0" + character` and `TaskPlayer00/01::init` also load `p00_s`/`p01_s`: the two packs map one-to-one onto the two player classes.
- The motion counts (50 / 47) in `.med` match the GMOs; the per-character state machines (`richter_state_update`, `maria_state_update`) presumably index these motions.

## GMO motions (from p00.gmo, Richter)

Chunk tree: 0x0002 file > 0x0003 model > 20 x 0x0004 bone, 0x0005 part, 0x0008
material, 0x000A texture, 50 x 0x000B motion. Each motion: 0x80B1 frame range
(2 floats, e.g. 0..23), 0x80B2 frame rate (float: **30.0 for all 50 motions**),
72 x 0x80B3 animate (target block ref, channel, index, fcurve ref) and
72 x 0x000C fcurve.

FCurve body (after the 0x1C-byte chunk header with its name "fcurve-N"):
u32 format, u32 dimension, u32 key count, u32 0, then keys. Format 0x80 bit =
keys packed as **16-bit half floats**; low bits = interpolation: 0x80 constant
(one key, 3 x f32), **0x81 linear** (dim 3: half frame + 3 half values, 8 bytes),
**0x84 spherical linear / slerp** (dim 4 quaternion: half frame + 4 halves,
10 bytes). Keys sit on whole 30 fps frames, often one per frame but many curves
skip frames (e.g. 0, 4, 9, 11, 13, 16, 23), so the engine interpolates between
keys by design: an in-between pose is the same evaluation at a fractional frame.

In RAM (gameplay dump): the GMO files stay loaded (relocated in place; p00.gmo
at 0x093FD694 in one session). Richter's skinned vertex data lies inside it.
A motion instance just after his object (0x09529740 for object 0x09526980):
+0 pointer to the current motion block, +12/+16 arrays of pointers to the
motion's 72 animate commands and 72 fcurves, +20/+24 = 72, +32 end frame
(23.0), +36 1.0 (speed?), +44 3.0. It holds **no time of its own**: the only
matching value nearby is the player's counter (+0x14C = 6.0 in that frame), so
the curves are evaluated from that counter, during the logic (changing the
counter before the extra draw does not change the drawn pose). An exact
in-between pose therefore needs the game's evaluation run again with the
counter at c + 0.5 before the extra draw.

## The model runtime library in BOOT.BIN (animation evaluation)

The game's GMO runtime sits at 0x1A000-0x1D000, reached through an API layer
at 0x19000-0x2E000. Animation evaluation chain (from the code):
- func_00021464(model, ..., f12 = time): animates a model at a time; loops the
  model's motion slots calling func_00022058(curves, model, ..., f12 = time),
  which dispatches on the GMO channel numbers (0x42/0x48/0x4B/0x4C via
  func_0001BA74). func_00038B28 then calls func_0002161C and func_000214FC
  (presumably the bone-matrix update).
- func_00038414 (model setup, called from hundreds of actor functions,
  Player_init included) calls func_00021464 with time 0; func_00039360 calls
  it with time = (+0x114) * (+0x118) of its actor structure.
- The library entry func_00021504 has no direct callers (called through a
  pointer).
- Richter's pose matrices (4x4, 20 bones) were found in RAM at object
  + 0xCC0 (0x09527640 for object 0x09526980), referenced from +0xAF8; a model
  instance at about object + 0x6C0 holds pointers to 20 bone nodes (0x170
  bytes) and 50 motion instances (0x2E0 bytes).

`ALJIBAXC_TRACE_ANIM=1` wraps these entry points (anim_trace.cpp) and logs calls
with arguments, the time in $f12 and the caller, every ~2 s.

## Why characters animated at 30 fps, and the fix

Trace (ALJIBAXC_TRACE_ANIM, in a stage): Richter's model instance (object + 0x6B0)
is animated by func_00021464 called from **func_00039360(actor)** (caller
0x3940C), the per-actor model update called from func_000617A8 for every
actor. That function **skips its animation call and the bone-matrix update
when g_frame_substep != 0**, i.e. the game animates only in the first of its
two logic ticks. f12 is the step (1.0 here): the library keeps its own
playback time and advances it by f12 per call. Paths after the animation
call (actor+0x130 flags): 0x40 set -> func_000214FC(model) and
func_0002161C(model, actor+0x60); otherwise func_00039240, func_00038BD0,
func_000214FC(model), func_0003918C (00038BD0/0003918C also run in tick 2).
The tail calls up to 7 per-actor member functions (actor+0x215 bits) on every
tick.

Fix (fps60.cpp): a wrapper on func_00021464 records each actor animated in
tick 1 from inside func_00039360 (actor = $s2, model, a2, a3, step; a wrapper on
func_00039360 itself is never reached, its caller bypasses the dispatcher -
the first build re-animated 0 actors); for the extra frame the host runs the
animation call with half the step plus the matching follow-up path, before the
draw block. The library computes the exact in-between pose; the RAM restore
undoes it. Covers every actor animated this way (enemies too).
ALJIBAXC_FPS60_REANIM=0 turns it off; ALJIBAXC_TRACE_REANIM=1 logs the actors.
The earlier renderer-side pose blending is now opt-in (ALJIBAXC_FPS60_POSE=1).

## True 60 fps animation: state of the research (parked)

With the re-animation running (2-4 actors per frame, Richter's actor component
at object + 0x30), a copy-on-write write trace (ALJIBAXC_TRACE_REANIM_WRITES=1)
taken between the re-animation and the extra draw shows: ~430-505 values change
in Richter's area, almost all at object + 0x1100..+0x2A00 (his 20 bone nodes,
0x170 bytes each), but the bone-matrix buffer the draw reads (object + 0xCC0,
20 x 4x4 floats, pointer at + 0xAF8) is **not** updated (5-7 values at its end).
So the library evaluation updates the pose inputs; the stage converting bone
nodes into that matrix buffer is not run by the re-animation. Next step when
resumed: find the code writing object + 0xCC0 (from the bone nodes) and add it
to the re-animation. Meanwhile 60 fps uses renderer interpolation (fps60_mode 0).

## Research step 1: who writes the bone-matrix buffer

`ALJIBAXC_TRACE_WRITERS=1` (write_probe.cpp) wraps all 698 functions of the model
library / API layer (0x19000-0x3A000) and the player code (0x82000-0x90000)
and logs, in one frame every ~2 s, every call during which Richter's
bone-matrix buffer (pointer at object + 0xAF8, 0x500 bytes) changed: function,
nesting depth, caller, logic tick, a0. Innermost writers are listed first.
(The renderer interpolation, fps60_mode 0, did not work in game; the default is
the extra game frame, fps60_mode 1, again.)

Result of research step 1 (ALJIBAXC_TRACE_WRITERS, gameplay): every write to
Richter's bone-matrix buffer happens in tick 1. Writers (calls seen through the
dispatcher): func_0001BA74 called from func_00022058 at 0x222F4 (inside the
animation evaluation itself, 71x), func_0001B928 (from 0x21548),
func_0001C258 (from 0x1B96C), func_0001C5B8 (from 0x21B84), func_0001F45C
(from 0x1BCC0), func_0001F2E8 (from 0x1BCD8). So the evaluation normally does
fill the buffer; in the re-animation run that write was skipped - next lead:
the condition in func_00022058 before 0x222F4 (e.g. the +0x40 weight test at
0x22090) and the 0x21504 -> 0x1B928 entry path.

## GMO to glTF (`tools/gmo2gltf.py`)

`gmo2gltf.py IN.gmo OUT.glb` writes the skinned mesh, skeleton, embedded texture
and every motion. Verified on `p00.gmo` (imported in Blender, rendered in three
poses). The weapon models convert but were not looked at.

- Chunk = u16 id, u16 header size, u32 size; data blocks (id >= 0x8000) have an
  8-byte header. Bone refs are `0x0004_1000 | index`; only the low 12 bits matter.
- Bone (0004): 8041 parent, 8048 translation, 804B rotation (xyzw), 804C scale,
  804E part ref. **The stored bone transforms are one animation pose (motion 0,
  frame 0), not the bind pose.** The skin bone (`p00`) has 8044 (17 joint refs)
  and 8045 (17 inverse bind matrices, PSP layout: translation in the last row,
  the same memory as glTF column-major). The bind pose is their inverse.
- Part (0005) holds meshes (0006) and vertex arrays (0007). Mesh: 8061 material,
  8062 bone palette (count + indices into the skin joint list), 8066 primitive
  = arrays ref, type (4 = triangle strip), vertices per strip, strip count, first
  vertex. Arrays: u32 GE vertex type, u32 count, 1, 0, then vertices laid out by
  the GE vertex type (weights u8/128, 8-bit UVs **/256**, s8 normals/127,
  float positions). 8 weights per vertex at most; glTF export keeps the strongest 4.
- Positions are centimetres; the converter scales by 0.01 (metres).
- Motion channels: 0x48 translate, 0x4B rotate (xyzw), 0x4C scale, 0x42 a constant
  1.0 (probably visibility; ignored). Every key = frame + `dim` values (halves when
  format bit 0x80, else floats); constants are a single key with the same layout.
