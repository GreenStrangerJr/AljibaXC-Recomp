# Research findings

Verified findings worth not re-deriving. Each: date, what, evidence. The older
history is in `recomp/README.md`.

## 2026-12 Boss demos: the PSP's random numbers (parked 2026-12-23, not in the tree)

Linux, headless, EU. All addresses module-relative. Patch, test scripts and traces: `..\archive\boss-demos-20261223`.
- A demo (`replayN`, 16 of them, 0-15; the title screen's demo uses the same files) is a 0x30-byte header and one byte of
  buttons per tick. Loaded at 0x9A2EC (menu) / 0x3CC54 (title) by 0x824F0; header pointer 0x480A3C, length at +8, position
  0x47C3B8, playing 0x47C3B4; g_game_session (0x2EE470) is 2. Start (0x825FC, from 0x51DF4) puts header +0x10..+0x2C into
  the VFPU's random registers RCX0-7 (0x153A8). Each player update takes the next byte (0x82690, called at 0x86080).
- Cause: vfpu_ext.cpp has its own generator (xorshift32, one number of host state) and ignores RCX0-7, so the boss acts
  differently from the recording. **Not a 60 fps fault**: the demos also fail at 30 fps in the recompilation (the 15 with a
  boss bar, old generator: none played out cleanly; in two the player died and the demo never finished).
- The PSP's generator (PPSSPP, MIPSVFPUUtils.cpp vrnd_generate): parts A-D from the low halves of RCX0-3 / RCX4-7, E from
  bits 16-19 of each. A = 69069A+1; B xorshift 13,17,5; t = 2D+C+E; E = (C + (D>>1) + E) >> 32; C = D; D = t; result A+B+D.
  vrndf1/2 use the low 23 bits, vectors are filled from the last element. `D>>1` looks odd (`2D` in t) but is right: with
  `D<<1` the demos fail.
- With it, at 30 fps: 1, 2, 3, 4, 5, 6, 8, 9, 10, 13, 14 play out (every input used, boss to 0, player never hit). 0 (Death,
  stage 0) has no boss bar; its 60 and 30 fps pictures look alike and right.
- Still wrong: 7 (area 60, first hit at input 4687 of 6319), 11 (area 89, 2786), 12 (area 100, 3746), 15 (area 89, 3627).
  They follow for a long time first. Guess, NOT tested: rounding of the VFPU's dot product (sum with 2 extra bits), sin,
  sqrt, 1/x, which the framework does with plain float maths. `pspmath.cpp` / `aot.sh` there are the start of that test (never run).
  Exact versions of sin, sqrt, 1/x need PPSSPP's tables (in its source, GPL-2.0-or-later).
- Not checked: per-tick comparison of 60 with 30 fps (only demo 0's pictures), the old recordings, Rondo / Symphony / Peke, Windows, Android,
  a real PSP or PPSSPP. The patch as saved lost a test switch after the last build, so it has not itself been compiled.
- The patch changes every random number in the game: recordings get an "rng psp" line, and one without it is replayed with
  the old generator, so the existing recordings should still follow (not run).

## 2026-12 Stages, areas and the checkpoint (for debug mode's stage loading)

Found on Claude's side (BOOT.BIN disassembly, RAM dumps of the user's save and
Stage 1 recording); module-relative addresses (BOOT.BIN at 0x08804000), EU.
- Globals: current stage 0x2EE484, area within the stage 0x2EE47C (Stage 1 went
  1, 2, 3, 4, 5 through the user's run), play time 0x2EE494 (counts frames).
- The file record (the save's per-file data): base 0x3701AC + file * 0x1FC (file
  index at 0x3701AC). Its checkpoint: +0x1D4 stage (get 0x2D7E4, set 0x2D80C),
  +0x1D8 area (0x2D834 / 0x2D85C), +0x1DC time (0x2D8AC), +0x1E0 a byte from
  0x50D90 (0x2D8FC). Saved together at 0x524B0 and 0x52BC8 (the stage's progress
  saves); Stage 1's checkpoint became stage 1 area 2 on reaching area 2.
- Stage Select (TaskTitle, cursor at task+0x44) sets the record's stage on confirm
  (0x99A24 -> 0x2D80C(cursor)).
- TaskGame (vtable 0x2EC5BC, update 0x511C4, state at task+0x30, 0x49 states,
  jump table 0x230FD4). State 0 reads the checkpoint (0x513BC: stage = record
  +0x1D4) and starts the game; states 0x22, 0x34, 0x35 send it back to state 2
  (restart: stage clear, continue). At 0x54180 the game sets the area to the stage's
  first (table 0x2C0768[stage], byte; 0xFF none) and calls 0x60C7C(0, 0, -1).
- Stages 0..12 (Stage Select's order: its cursor is the stage) and areas 0..104:
  first area per stage 0x2C0768, stage of an area 0x2C0910, area group 0x2C06E0
  (which resources it needs), respawn area 0x2C0800, checkpoint areas 0x2C0888.
  Stage 0 is area 0; stage 10 one area; the rest 4-14 areas.
- Area changes (doors, stage ends): 0x60C7C(entrance x, entrance y, area) sets
  0x3F6DCC, 0x3F6DD0, 0x2C1208 (-1 none). TaskGame state 0x1B (playing) sees it and
  goes to 0x29 (5 ticks, counted at task+0x40), which takes the area and goes to 0x17
  (same group) or 0x09 (loads the group's resources, 0x09..0x16, then 0x17 or 0x19,
  the stage's title card). 0x17 sets the stage from the area and, at a checkpoint
  area, saves the checkpoint and progress: stage reached (record +0x11 + stage, the
  Stage Select list), record +0x1E + n, +0x140 + n and 0x37015C + n. Stage 0 plays
  its opening (state 0x27, about 1300 vblanks) before 0x1B.
- Debug warp (debug_warp.cpp), checked on Claude's side from the user's Stage 1
  replay: all 105 areas reached (entrance 0), no crash, pictures right; warps in a
  row; save block unchanged but the checkpoint with "keep save progress" (new file:
  without it, stage 6 reached and four other flags set). Two ways crash (a stale
  model, 0x39204: func 0x21898 returns 0): going to 0x09 straight from 0x1B, and
  letting 0x29 pick 0x17 for another stage of the same group (stages 1, 4, 5, ...);
  the warp takes over 0x29 on its fourth tick for another stage.
- Stage names (the game menu's "STAGE n" with the record's stage, +0x1D4, set to each
  number): 0 0, 1 1, 2 2, 3 2', 4 3, 5 3', 6 4, 7 4', 8 5, 9 5', 10 6, 11 7, 12 8.
  Stage 6 (number 10) is one long area, 0x59.
- Boss intro cutscenes: a stage object (update 0xBF278) starts one by its id at
  +0xD9 (jump table 0x231EAC from id 4): 12 Medusa (TaskExEfDemoMedusa, 0x21EB4C),
  15 Shaft (TaskExEfDemoShaft, 0x21D484). The game menu's BOSS DEMO plays a boss fight
  as a demo (S0 Death .. S8 Dracula, Ex L.Vampire, Secret; no Medusa); Shaft's demo
  starts at the fight, without the cutscene.
Open: entrances other than 0.

## 2026-12 Models drawn one step ahead of their motion time (60 fps)

Stage 1 cinematic NPCs (TaskNpc: Annette 31 nodes, skeleton 20, Shaft) and
several stage 0 cinematic models are drawn with their motion evaluated at
time + step: func_00021464 with step 0 at the stored time, or one step back,
reproduces none of their nodes, but evaluating at time + step reproduces all
of them bit for bit. Without knowing this the CODE_BONES checks treat them as
posed by other code and extrapolate them (30 fps holds and overshoots). Motions
can also contain keyed cuts (thousands of units between two keys): a
fractional evaluation across such a key lands in between. fps60.cpp
`ALJIBAXC_FPS60_REANIM_AHEAD=1` (trial) uses both facts (HANDOFF 2026-12-09).

## 2026-12 Tumbling debris: matrices judged by their mesh, nodes moved whole (report_007, Stage 2 bull)

The bull breaking the wall (Stage 2 area 10, recording from the Annette saves with a
warp to area 10): in extra frames wall chunks vanished or were thrown off and the
bull's horns showed through. With every correction off the extra frames were clean.
The comparison tool (reference = CORRECTIONS=0) flagged it as Stage 2's worst
cluster (v6100-6240: offpath 934, vanish 512 of 14186 draws).
Cause, twice the same: the debris meshes sit thousands of units from the origin of
the matrix that places them, so while a piece tumbles its matrix's translation swings
1000-3000 units a real frame though the piece moves about 15.
1. Matrix pass (world matrices, MATRICES): a fast-turning matrix kept its 3x3 part
   and had its translation put half a step on (hundreds of units off). With every
   other correction off, MATRICES alone gave 776 vanished draws (3 without).
   Now the GE walker reads ahead to the mesh the world matrix is used for (first PRIM
   before the next world matrix, mean of up to 16 vertices, hle_av.cpp
   world_mesh_centre) and the pass judges where the matrix puts that centre (steps,
   guards and the half step); kept 3x3 part: the translation takes the centre's step.
   No centre found: the origin, as before. MATRICES alone: 776 -> 98 vanished.
   ALJIBAXC_FPS60_MATRIX_ORIGIN=1: as before.
2. Node extrapolation (EXTRAPOLATE, actors posed by code): component by component, a
   component that jumped (> 100 units) kept the real frame's value while the rest
   moved: the turn put on, the far-off translation kept, the piece thrown off. Now a
   node matrix (local +0xB0, model +0xF0) moves whole or not at all.
   ALJIBAXC_FPS60_NODE_PARTIAL=1: component by component, as before.
Both together, all corrections on: bull v6100-6240 vanish 512 -> 4, offpath 934 -> 103;
whole Stage 2 recording offpath 1955 -> 887, vanish 732 -> 200 (held +101, shape +21);
real frames identical. Stage 0 (session1, 300-4010): real identical, 095530C0 2.11 ->
0.58 px, others within 0.02. Annette (4320-6200): real identical, 2 extras differ,
095C7EC0_36 0.887 -> 0.815, 095B86C0_3 1.163 -> 1.103. Not caused by REANIM_AHEAD
(the same with it off and with AHEAD_EXACT=1).

## 2026-12 Code-posed nodes: which tick moves them (report_006, peeping eye's tail)

Stage 2 area 10 (same recording as the bull), the yellow peeping eye (model
09B719D0, texture 09987740, 10 nodes). Its body moved half way in the extra frames,
but its shape (sample points around the centre) sat at the NEXT real frame's (shape
fraction 0.65-1.02 at v4501-4515): the tail changed a full step early, then held,
the 30 fps look. REANIM_AHEAD trace: 4 nodes differ at every check -> code-posed nodes,
left to the extrapolation (b + half of b - a, b = the state after tick 2, a = after
the last tick 2). The tail's code runs in tick 2 only, so b is already the next real
pose; put on further, the node-shape guard held it at b.
Fix: every known actor's nodes are also copied at the real frame (after tick 1,
snapshot_real_nodes), and per code-posed node: moved only by tick 2 -> drawn half way
from the real frame's pose to b (whole node; a jump > 100 anywhere: the real frame's
pose); moved by both ticks -> b kept (the game's own in-between); only by tick 1 -> put
on from the last step, as before. ALJIBAXC_FPS60_NODE_TICKS=0: as before.
Eye: shape fraction 0.49-0.51, centre 0.47-0.54 (before 0.30-0.42). Counts in the
Stage 2 replay: 30 node-frames moved only by tick 2, 3235 by both. Stage 2 whole
recording: real identical, shape 54 -> 45, the rest within 10 draws. Stage 0
(300-4010) and Annette (4320-6200): every real and extra frame identical.

## 2026-12 Water splash (report_008): fixed by the particle pass being on

Report (session1, 2026-12-07 build): the fishmen's water splash looked choppy. Stage 2
area 12 (room 4; Annette saves, stage2.rec with its warp changed to area 12:
/tmp/water12-8rxm). The splash is effect particles (0x90 records, types 1/2/4, textures
09230840 and 09251440) that the game moves in tick 1 only. Per drawn vertex, in-between
frames v3480-4300 (tools: vfrac.py-style check, matched draws with equal vertex counts):
corrections off 84-92 % of the points held where the real frame had them (the report's
look; the particle pass was off by default until 2026-12-09); current build 85-92 % half
way, 5-9 % held (particles born at that real frame, left in place by the births rule).
"shape" in fps60cmp/frac.py reads held there because droplets appear and vanish.
New trace: ALJIBAXC_TRACE_PARTICLE_RECORDS=v0:v1 (every particle-like record: clock
before/now, +0x74, x y z now, before and as drawn; v = the real frame's vblank).

## 2026-12 Werewolf cinematic: the frame before a cut, and bones that change owner (Stage 2)

Found with the user's recording (werewolf cinematic, Stage 2), Linux replay,
software renderer, every correction switched off in turn (bisection).

- **The last extra frame before a camera cut** (v3921) drew the werewolf huge in
  front of the camera. The camera kept the old shot's view (the next step is a
  cut), but re-animation and code-posed nodes had put the models half way to where
  the next shot places them. Fix: that extra frame is held (the real frame stays
  for both vblanks), as the original shows it; the same rule as the existing holds
  on a cut and the first frame after one. `ALJIBAXC_FPS60_CUT_NEXT_HOLD=0`: not
  held. Werewolf: the frame now equals the last real frame (difference 22.5 -> 0).
  Annette replay: 8 more held frames, all at cutscene shot changes.
- **Bone slots that change owner** (transformation, v3609): as the wolf model came
  in, 21 bone slots went to other models' bones, about 4400 units away and turned
  76-180 degrees. BONE_TURN took them for a steady spin and drew shards across the
  screen. Now a bone whose place moves over 512 units between two real frames, or
  that turns over 170 degrees (half_turn_on cannot tell the way), is left as the
  extra list has it. `ALJIBAXC_FPS60_BONE_JUMP=0`: not checked. Werewolf
  transformation 3.50 -> 2.05 (the same as BONE_TURN off; all off 2.47). In the
  werewolf session every other turned bone moved under 100 units and turned
  under 66 degrees; Stage 2 has turns of 90-115 degrees that speed up steadily,
  still turned on. A first limit at 90 degrees stopped those, hence 170.
- The broken sky for one frame after the cut is not 60 fps: it shows at 30 fps
  and with all corrections off (PPSSPP comparison pending).
- Verified: Linux replays (werewolf, Annette, Stage 2: real frames unchanged).
  Both fixes confirmed by the user on Windows (2026-12-11). Android not tested.

## 2026-12 Richter's in-between frames: landing, body, whip (report_013, report_015)

Richter (TaskPlayer00, actor 095269B0, model 09527030, 20 nodes 0x170 apart)
runs his update in both ticks; only his animation (func_00039360) is skipped in
tick 2. His whip is actor 09532910 (TaskSubWeapon), model 09532BD0, 9 nodes,
one 272-vertex draw (texture 0950C000), drawn on the world matrix of his hand.
- **Into the floor on landing (b040, b088): TICK2_MOVERS.** Tick 2 kept him on
  the floor (389.6 -> 360), but ACTOR_POS and the matrix pass saw "unmoved in
  tick 2" and carried the fall on half a step (to 345.2): his feet went 5 px into
  the floor. An actor that once moved in tick 2 (for its current model) keeps
  tick 2's place, and the matrix pass leaves matrices at those places
  (g_tick2_places). Caught: Richter, the whip, actor 09B6FEC0 (drawbridge).
  `ALJIBAXC_FPS60_TICK2_MOVERS=0`: off. Confirmed by the user on Windows.
- **Body breaks and overshoots (b050, b143-b149, b191, b260): CHECK_ROUNDING.**
  Not other game code: a write trace shows only the animation library writing
  his nodes (func_00022284 > func_0001BA74). The step-0 and step-back checks
  compared node bytes exactly; his model-space places are sums down the parent
  chain and missed by 1e-7 to 3e-5 at values in the hundreds, so 2-18 nodes were
  taken for code-posed nodes and extrapolated in straight lines. Both checks now
  allow 4 roundings scaled by the node's largest value (as the step-ahead check
  already did, report_003). Code-node frames 66 -> 1 of 124 extra frames in the
  werewolf replay; body outside the real frames' span 20 -> 11 (1-8 px, arcs).
  `ALJIBAXC_FPS60_CHECK_ROUNDING=0`: exact bytes. Confirmed by the user on Windows.
  (The older note that 18 of 20 of his nodes are code-posed came from this.)
- **Straight or folded whip (b141, b209, b211): HOLD_OFF_PATH.** In a crack the
  whip's joints turn 35-84 degrees a real frame and its hand 69 degrees. Each
  joint half way (the game's own blend, short way) is a whip on neither real
  frame's way to the other (node 7: 79.7 degrees off the path, every crack), and
  the 30 fps keys hold no in-between. User's choice: hold such a model as the
  real frame drew it. A model is held when a node's real -> extra -> next real
  turn exceeds the direct turn by over 30 degrees (the next real pose follows
  from the half-way blend: place and scale 2E - A, quaternion 2(A.E)E - A). Held:
  nodes restored, its bone matrices left alone by the bone pass, and its world
  matrix turned as the real frame's at the extra frame's place (stays in his
  hand). Werewolf replay: 6 holds, all the crack, whip off-path 79.7; every other
  whip frame under 5 degrees, Richter's body 5-20 (kept).
  `ALJIBAXC_FPS60_HOLD_OFF_PATH=0`: off.
- **Held whip flat; V at the end of an attack (report_018, crouching and
  standing attacks, user recording rec-crouch).** (a) The real world matrix was
  taken from the same position in the real list; in some attacks the extra list
  draws one more model before it, the matrix was another draw's (turned 170
  degrees) and the held whip came out flat. Now matched by the actor's place at
  the real frame (g_real_world, g_held_real_places). (b) At the end of an attack
  the half step leaves part of the whip where it was (its motion ends) and the
  rest re-posed: a node 43 degrees / 57 units off where its parent and its local
  matrix put it (the V); the first extra frame of an attack 9 degrees, the one
  after the V 14. Real frames are always skeletons (model = local x parent
  model, within 3 degrees / 2 units); a model whose real pose is one and whose
  extra pose has a node over 20 degrees off is held too. Models whose bones
  other code moves apart (a skeleton enemy falling to pieces, 09B70150) fail
  the real-frame test and are left. Smaller breaks are left: a 3-degree limit
  held the Stage 1 cinematic characters (2.8-15 degrees, a few nodes other code
  poses, extrapolated) and made Annette's scene measurably worse (off-path draws
  19 -> 29); limiting it to models drawn ahead missed most of the whip's V.
  Held with 20: the whip's V, Richter 4 times in the Linux recordings (21-32
  degrees, likely the report_018 b145 body jump; that exact frame is not in a
  recording), a boss part (09A34F10) off screen. Annette, drawbridge, dragon
  and werewolf draw statistics unchanged; all replays match their recordings.
- **A real in-between for the swing instead of a hold: WHIP_BLEND (prototype,
  2026-12-11; user: the hold repeats the last frame, the whip then moves at 30
  fps).** The half-step pose is exactly the joint-by-joint quaternion half way of
  the real poses (median 0 degrees from the slerp of the two real ones in 119
  swing frames), so the next real pose is recoverable: 2E - A (quaternion
  2(A.E)E - A) matched the real next frame within 1 degree in 555 of 603 whip
  frames (the 39 others: nodes 3-7, the V cases and code-posed nodes). A swing
  frame (off the path by over 30 degrees) is now blended: every node's WORLD
  orientation (node x the whip's world matrix) is the short-way half of its real
  and its next real one (the world matrix's next orientation from the real and
  extra ones, slerp t = 2), node places follow down the chain from the local
  places half way, written as model matrix, local matrix and parts. Done at the
  end of the attached-actor chain (run_blend_jobs: needs the extra frame's world
  matrix at actor +0x60, rows 4 floats, place +0x90) and the world matrix stays
  the extra frame's; if the real world matrix is not found by place it falls
  back to the hold. A first version blended in model space (hand-relative): the
  whip came out flat (screen rectangle 10 px high between two of 40-50 px), the
  hand turns 69 degrees in the same swing. The V cases (a model whose extra pose
  is no skeleton) are still held: their next pose cannot be derived. Crouch
  replay: 12 blended, 15 held; werewolf 6 blended (all the crack), 5 held;
  drawbridge 27 / 12. Whip rectangles at the extra frame fall between the real
  frames' (v1169: 109-137 x 187-238 between 107-140 x 193-233 and 98-144 x
  178-227; the tip dips 5 px below both). All five replays match their
  recordings, draw statistics as before. `ALJIBAXC_FPS60_WHIP_BLEND=0`: hold.
  Not yet seen on Windows. `ALJIBAXC_TRACE_WORLD=1`: world matrix diagnostic.
- Verified: Linux werewolf replay (matches the recording). Windows: landing and
  body confirmed; whip pending. Android not tested.

## 2026-12 Moon halo edges: texture edge clamp for 3D draws (report_009, Stage 2 werewolf)

- Symptom: thin bright lines along straight borders right of and below the
  moon, in the cinematic and in gameplay, on real frames too (internal
  resolution 5x).
- Evidence (gedump of the new capture): the moon is an opaque 256x256 CLUT8
  texture (0955B2C0); its halo is a 128x128 CLUT8 quarter ring (0956B8C0,
  CLUT 0956B400, swizzled) drawn four times, mirrored, as transformed quads
  with UVs 0..0.987 (u16 65535 x UV scale 0.4937), TEXWRAP repeat, linear
  filtering, blend src alpha / 1 - src alpha. Its left column and top row
  are wholly transparent; the ring meets the right column and bottom row
  (alpha up to 146).
- Cause: the Vulkan sampler always repeats, and transformed draws had no
  clamp at all (only through quads did, in clamp_through_quad). At a quad's
  u = 0 edge, bilinear filtering blends texel 0 with texel 127. At 480x272
  the edge pixel's centre lies ~0.35 texel inside (about 15 % of the far
  texel); at 5x it lies ~0.07 inside, close to half. That is where the ring
  shows through as a line.
- Fix (vulkan_renderer.cpp draw, ge.frag): push.viewport.w bits 16/32 clamp
  u/v to the edge texels' centres for transformed draws where the GE's
  TEXWRAP says clamp, or where the texture repeats, the draw's UVs lie in
  0..1 on that axis (draw_uv_range, decoded or raw vertices), and exactly
  one of that axis' borders is wholly transparent (clear_edges, at decode).
  With both borders transparent, or none, wrapping and clamping look the
  same or tiling is likely, so those are left alone. ALJIBAXC_NO_EDGE_CLAMP=1
  repeats as before. The software renderer is unchanged.
- Verification: Linux build compiles (the Linux workspace has no Vulkan
  driver). Windows: the user confirmed the lines are gone (2026-12-10).
  Android untested.

## 2026-12 Fishman fireball: effects carried by an owner (Stage 2 area 12)

User report (Windows, 2026-12-10): the pink fireball the fishmen spit (draw M133-M141,
texture 09251440, with 09230840) skips every other picture. Same replay as the splash
(/tmp/water12-8rxm); a fireball flies v3946-3975 (pictures f3876-3905: SHOT_RANGE names
pictures, 70 behind vblanks here). Real frames step 8.07 px; the extra frame sat 6.2 px
on (0.77), so the eye saw 6, 2, 6, 2. Corrections off: 0.26. Particle pass off (the rest
on): 0.5 on screen.

Cause. The effect pool (manager at 0x3B2AA4) is groups of 0x4D0 bytes from the manager's
+0x1C: a header (+0x00 x y z, the origin; +0x18 0x04000001 here), 8 records at +0x20, a
trailer (+0x4AC: pointer to the owner's position, here actor 09B94700 +0xD0; not in
every group of a chain). The fireball actor moves -6.74 every tick. In tick 1 the group
origin is set from it (-13.47 per real frame) and the records' x y z are carried with it;
in tick 2 the origin stays, the records move by their own velocity (+0x10, +2.48 and
+3.80) and their clock, +0x30 and +0x34 advance. The draw adds the owner's offset from
the origin (measured: the drawn world centre is the records' x minus 6.74 in tick 2's
state, exactly the owner's tick-2 move, and equal to x on real frames). So in the extra
frame the owner's half step is already in the picture; the particle pass then added half
the records' whole real step (carry included): 1.15 steps in world space.

Fix (fps60.cpp, particle pass): where a record's group origin moved between the real
frames and not in tick 2 (and, if the trailer has an owner pointer, the owner is off the
origin in tick 2), its x y z go on half of their own step (the real step minus the
origin's); the draw adds the owner's. ALJIBAXC_FPS60_PARTICLE_OWNER=0: as before.
Results (per drawn vertex, near half way = 0.3-0.7): the fireball v3940-3980 73 -> 98 %
(screen and world steps now even, 3.27 px per picture); area 12 overall 85 -> 89 %.
Stage 0 (session1 300-4010, Dracula's fireballs): 540 extra frames change, 09220240
51 -> 78 %, 09251440 46 -> 76 %, 09230840 48 -> 52 %. Stage 2 whole recording: 7 extra
frames change, same score; Annette: identical. Real frames identical everywhere.
New traces: ALJIBAXC_TRACE_PARTICLE_FULL=hex record (every word: before, now, tick 2,
drawn; needs TRACE_PARTICLE_RECORDS' range), ALJIBAXC_TRACE_EFFECT_DIFF=lo:hi (hex; every
word there that changed between the real frames or in tick 2).

## 2026-12 Drawbridge "pulled back up" (report_005): the game's own, plus a fixed freeze

Report (session1 b186, build/captures/report_005): the dropping bridge snaps shut again
before the cut to the side view. Replay of the user's recording (stage select, Stage 2
area 9; /tmp/userbridge-WHqN): the bridge's world height falls 535 -> 522, jumps back to
608 at v3883/3884 and falls again; the camera cuts one real frame later (v3886). The
same with --fps30 (identical positions) and with every correction off: the game resets
the bridge for the next shot one frame before it switches the camera. At 30 fps the shut
bridge shows 2 vblanks, at 60 fps (current build) 3. In the report it showed 8: b189-b191
are the same picture (the shot-change freeze, fixed in c999766).
Left over, 60 fps only: on the landing frame (extra v3905) two end pieces (095522C0,
0954F4C0, world matrices moved by tick 1 only) are drawn past the landing, as the matrix
pass puts them on along their last step and the stop cannot be known yet: 27-33 px
before the mesh-centre change, 16-20 px after it (one in-between frame).

Fixed 2026-12-13 (rec-bridge-141822): the two pieces are the chain (095522C0) and the
ball (0954F4C0), and tick 2 does move them while they fall: the in-between pictures
before the landing are exactly half way (ball 415 between 443 and 387). Only on the
landing frame does tick 2 leave their matrices as the real frame had them, which is what
the pass took for "placed by tick 1 only". A world matrix tick 2 moved in the last extra
frame and not in this one is now left where it is (`BoneWord::tick2_v`,
ALJIBAXC_FPS60_TICK2_STOP=0: off). Checked at v3905: both at the landing place, was 14
and 22 px past.
All 21 recordings against the same build without the rule (kept shared, not limited to
the scene): real pictures identical; changed in-between draws of 09215240 almost all closer
to half way (bridge 9.15 -> 1.64 px, crouch and moon 7.4 -> 0.0, werewolf 15.0 -> 8.1),
3 of 122 worse by under 1 px. Known cost: falling pieces in the moon and werewolf
recordings (0957B2C0, 09575CC0) that tick 2 skips for one frame while still moving are now
held, up to 9 px worse, all off screen there.
## 2026-12 Particle births in the extra frame (Stage 1 area 7 braziers)

User report (2026-12-10, not at 30 fps): the three braziers' flames in Stage 1
area 7 throw pieces out of the bowl. The flames are one draw (texture 09251440,
~91 quads) from effect particles (0x90-byte records, clock +0x70). The particle
pass (ALJIBAXC_FPS60_PARTICLES, on) moves every plain value that changed since
the last real frame half a step further. RAM dumps at consecutive pad reads
(replay of the area 7 warp recording): positions +0x00/+0x04 were right to a
median 0.02 units but 30/20 units off at worst, +0x30/+0x34 up to 9; 88 of the
90 wrong guesses were particles born at that real frame (clock -1 -> 0): the
record still held the particle it replaced, so "now - prev" was the jump between
the two. Now a particle born at this real frame keeps its values in the extra
frame (its clock still goes half a step on). Flame outline beyond both real
frames' by > 3 px: 32 of 109 extra pictures -> 0 (worst was 9.7 px). Stage 0
replay (real frames identical): intro effect 09220240 10.74 -> 9.39 px RMS,
scythe pieces 09230840 2.68 -> 2.13, 095602C0 1.78 -> 1.62, nothing worse.
`ALJIBAXC_FPS60_PARTICLE_BIRTHS=1`: moved as before.

## 2026-12 Step-ahead check: exact bytes vs floats (report_003, Stage 1 dragon)

The dragon cinematic (Stage 1 area 7, model 09729690, 51 nodes; drawn texture
095709C0) is drawn one step ahead like Annette. Without REANIM_AHEAD its extra
frames went backward (t = -1.2 .. 0.2 between the real frames, v4411-4449 in a
warp replay): the reported choppiness. With REANIM_AHEAD the forward check
still failed on about one extra frame in four (v4422, 4444, 4456, 4466, 4470,
4482, 4490, 4506, 4508, 4512, 4520, 4522, 4540): all 49 moving nodes "differed"
from the real pose by at most 0.0005 units at coordinates ~4000 (one float
rounding; the game's evaluation at a whole-key time vs ours at the exact time),
the byte comparison rejected them, the dragon fell back to extrapolation and
stepped back (t -0.64 at v4423). The forward check now compares floats within
4 FLT_EPSILON of the larger value (`differs_fwd`, fps60.cpp); the step-0 and
step-back checks stay byte-exact. Dragon: t 0.46-0.51 over the whole flight.
Same-build A/B, RMS px of sample points against the real frames' midpoint
(real step < 40 px), exact -> tolerant: Annette 0.785 -> 0.500, 095C7EC0 2.81
-> 1.27, 095B86C0 2.69 -> 1.23, 08A39A40 0.555 -> 0.250, 099CC7C0 0.848 ->
0.546; Stage 0: Richter 096D4CC0 1.442 -> 0.417, scythe 099B3680 2.46 -> 2.04,
horses 1.69 -> 1.32 and 1.46 -> 1.20, Death 0940EA80 0.90 -> 0.77, 097F8BC0
0.78 -> 0.64. Worse: Death's slash effect (model 09532BD0, drawn 0950C000, 39
pictures) on the first extra frame of each slash, 12 -> 31 px (v3739, 3849,
3897), its later frames 1.0 -> 0.16 px. Real frames identical (941/941,
1816/1816). `ALJIBAXC_FPS60_AHEAD_EXACT=1`: the byte comparison.
`ALJIBAXC_TRACE_AHEAD=v0:v1`: each model's classification, its largest forward
difference and the jump guard.

## 2026-12 Camera stops and door swings: extra frames that overshoot (report_014, report_023)

- Symptom: when the camera arrives at a door and stops, the extra frame was drawn
  1-2 px off both real frames (report_023 b063, b223; report_014 b016, b176), and a
  swinging door stopping at its end jumped for one extra frame (b141; report_014 b096).
- Camera: `predict_camera` already placed the camera vectors half way to where the game
  puts them next (a stop included: "cam0 next step 0.00"). The view-matrix pass
  (`fps60_matrix_block`, kind 1) then saw the view history's 7.5-unit steps and put the
  view another half step on, ignoring the stop. Fix: a view matrix whose real step equals
  the camera's last real step (`g_cam_pred_step`) is the game's own, exact one and is left
  alone. Switch `ALJIBAXC_FPS60_CAMERA_VIEW=0` restores the old pass.
- Door: world matrix with a large turn (rstep 0.5) and a centre step of 51 units after 82
  the real frame before; the pass put it half a step on (21 units) but it had stopped. An
  eased motion that ends cannot be known without look-ahead, so a world matrix whose step
  is under 75% of the previous one is now held at the real frame's place
  (`ALJIBAXC_FPS60_DECEL_HOLD=0` restores the old pass). Cost: decelerating objects draw at 30 fps.
- Verified on Linux with the user's recording (debug warp, stage 2 area 16): no static-scene
  jumps in the extra frames 2100-2460, the three door pieces back on the in-between; the
  other five recordings still match the recording at every change and keep their draw
  statistics. Windows and Android: not tested.
- report_012 (gameplay frame with NOW LOADING between black loading frames, b163): the user
  later saw it no longer appear; no cause found (hypothesis, unconfirmed: the overlay draws
  more than 4 prims, so the `black_real` hold did not fire). Could return.

## 2026-12 Spear soldier: arms off the path for one extra frame (notes: Stage 3, item 1 follow-up)

- Symptom (user, dist report_000 / rec-spear-224456, Stage 3 (the game's own numbering; the warp log says "stage 4"), area 26, by the debug warp): in the
  soldier's attack the hands and spear overshoot for a single extra frame (b181, b225; the same
  frame in each 48-vblank cycle of the attack).
- Cause: the animation's pose at the half step (time + 1, an odd time the game never draws) is
  not between the real poses at time and time + 2 for a few arm nodes: node 5 local rotation
  88 deg off the path between two real poses 7 deg apart, the hands' world position 30-65 units
  off their chord (v1820 and v1868 in the Linux replay). The curves are exact at the real
  frames' times only. Not REANIM_AHEAD (same with and without).
- Fix (`hold_off_path_models`, `history_dev`, probe in `finish`): a model whose half-step pose
  is over 25 deg (and a step) from the extrapolation of the last two real poses gets the motion
  evaluated at time + step (the next real pose; nodes put back as the half step left them). If
  the half step is not between the real pose and that one (angle excess over 15 deg and half
  their step), the model is held as the real frame. Only those models pay the extra evaluation.
  `ALJIBAXC_FPS60_HOLD_HISTORY=0` switches it off. The extrapolation alone held Richter's legs
  every stride (limbs turning back are legitimate): the next-pose test is what separates them.
- Linux: the two bad frames held (all nodes at the real pose), nothing else in the recording;
  no new holds and unchanged draw statistics in the other five recordings. Windows: not tested.

## 2026-12 Stage 3 spear soldier: arms folded into the chest for a frame (report_004 b280)

- Symptom (user, rec-knight-235845, dist report_004 b280; report_003 b235 looked the same): in the
  soldier's attack an extra frame drew both arms folded into the chest. Replays of the
  first recording (rec-thrust-233313) could not reproduce it (the replay drifted from the game at
  pad read 1058); the second recording replayed with the game state matching at every change and
  its extra frame f1241 matched b280 pixel for pixel.
- Cause: not the node re-animation (the model's nodes were on their path). Twenty bones of the
  model were not moved by the extra list, so the bone pass put them half a step on, and two arm
  bones (12, 24) "turned on" by half their last turn: 36 deg after 19 and 47 after 22, a limb
  speeding up, not a steady turn. `ALJIBAXC_FPS60_BONE_TURN=0` and `ALJIBAXC_FPS60_CORRECTIONS=0` both
  removed it.
- Fix (`fps60_bone_block`, the turn test): under 60 deg a real frame the last turn may be at most
  1.5 times the one before (+5 deg); faster spins keep 2.0 (scythe, Stage 2). `ALJIBAXC_FPS60_BONE_TURN_ACCEL=0`:
  as before. Linux regression (5 recordings): all match the recorded state; turned-on bones
  4/292/395/273/9 -> 2/281/390/268/5 (werewolf/annette/bridge/dragon/crouch): the ones given
  up are accelerating limbs, drawn at 30 fps instead. Windows: not tested.

## 2026-12 Stop Watch circles shake while the camera moves (report_008..013)

- `TaskSubWeapon` (vtable 0x2EC80C, update 0xAE560; +0x44: 6 regular use, 14 Item Crash)
  holds twelve circles from +0x110 and the ring's centre (the camera target): use: 0x20
  apart, +0 place from the centre, +0x10 spin angle, +0x14 colour; centre +0x2C0. Crash:
  0x50 apart, +0 place, +0x10 home, +0x30 flight distance, +0x34 flown, +0x38 spin,
  +0x3C colour, +0x44 state (high half: 3 out, 4 back, 5 arrived); centre +0x500.
- Both ticks move the circles (30 world units a tick in flight), so after tick 2 they are
  already half way to the next real frame. The centre is still the real frame's camera
  target (the camera moves in tick 1 only), while the extra frame's camera is half way on.
- Fix (`place_stopwatch`, fps60.cpp; `ALJIBAXC_FPS60_STOPWATCH=0` off): before the extra
  draw the centre takes the camera's step; the matrix pass leaves those twelve places
  alone. It replaces a first fix that recognised still circles in the draw list
  (`screen_fixed`), which missed flying and spinning-in ones (user, report_012/013).
- Linux, warp to area 26, walk and whip with the ring up; circle more than 1 px from half
  way between the real frames, off -> on: Item Crash still 219 -> 6, moving 52 -> 7 (of
  3098 / 387); regular use still 151 -> 0, moving 73 -> 1 (of 1812 / 283). Of the rest,
  those looked at are the script pairing a flying circle with a still one it passes, or
  the game's own step (a circle starting or arriving within one tick).
- The same runs: every other draw, and every real frame's, identical with the fix on and
  off. The other recordings were not rerun (the code does nothing without the task).
  Fire-ring particle phase not measured. Windows, Android: not tested.
- F12 reports: before.txt has `stopwatch on|OFF circles N left M camstep d` per frame.
- A short room hides this: the camera stops at its edge. Test in a long stretch.

## 2026-12 Cross Item Crash crosses shake (report_000 after the Stop Watch reports)

- Not the sub-weapon task: the giant crosses (texture 0x09261A40) are records of the
  effect particle table (type 7; position +0x00, velocity +0x10, world space, identity
  matrix). The draw advances them, so the extra draw showed the next real position.
- The particle pass rejected them: `sane()` allows at most 64 units a frame, they rise
  about 82 (the streaks at the end fall faster, relative to a rising group origin).
- Fix (fps60.cpp; `ALJIBAXC_FPS60_PARTICLE_VELOCITY=0` off): a position step equal to the
  record's velocity (2% + 0.1, at most 256) is motion whatever its size, including while
  the particle's clock is still negative. Only steps past 64 take the velocity test, so
  slower particles behave as before (without that limit, other recordings changed a few
  draws of texture 0x09251440).
- Linux, warp to area 26, walk and whip during the crash; distance of a cross from half way
  in extra frames, off -> on: mean 80.0 -> 10.7 world units (1507 quads); crosses moving on
  screen, rising ones 147 of 155 half way (the other 8: first frame). Left: first and last
  frames of a streak and accelerating or turning ones.
- Same runs: real pictures identical; extra pictures differ only in textures 0x09261A40
  (676 of 741 draws).
- 12 recordings on and off: real pictures identical; extra pictures differ only in
  rec-bridge-141822 (texture 0x09230840), whose particles falling 70-130 a frame had the
  same fault: quads drawn half way 761 -> 5314 of 7656 (vblanks 2000-2200). Batched draws:
  a per-draw rectangle centre cannot judge this; measure per quad.
- Windows, Android: not tested.

### Sideways shake while the camera moves (report_001, same crash)

- With the rise fixed, the crosses still sat off to the side in every extra frame while the
  camera moved (frame tracking in the report: +2 px, then back). The first Linux test
  missed it: its camera stood still while the crosses were up.
- Their particle groups' origin follows the camera sideways (tick 1 only) and rises on
  both ticks; the draw adds the owner's offset from the origin (and draws part of the glow
  at the owner itself, held by no record). The owner rule treated any moved axis as moved
  for all three, so the records' x stayed at this real frame's. A chain's later groups can
  hold a +0x4AC pointer to an unrelated object; they share the origin of a sibling whose
  pointer is near it.
- Fix (`ALJIBAXC_FPS60_PARTICLE_CAMERA=0` off): the owner rule is taken axis by axis; where
  a group's origin moved exactly as the camera target did, the owner is given the extra
  frame's camera step (`g_cam_followers`, after `place_stopwatch`), or, with no owner, the
  records are. This also covers an easing camera, births and type 3 records.
- Linux, crash while walking (camera scrolling), quads within 2 world units of half way,
  off -> on: crosses (0x09261A40) 1640 -> 2149 of 2281; glow (0x09230840) 1567 -> 2019 of
  2275. Much of the rest is the script pairing different quads (it also "misses" with the
  camera still).
- 12 recordings on and off: every picture identical. The crash run differs only in extra
  pictures, textures 0x09261A40, 0x09230840 and 0x09522880 (the last 121 draws nearer half
  way, none further). Windows: the user reports these crosses fine (report_002); Android:
  not tested.

### The last cross of the Item Crash zigzags (report_002; recording rec-cross-160212)

- The crash opens and ends with one big cross rising in the middle of the view. It is not a
  particle but a mesh (texture 0x09522880, identity world rotation). Its place is at
  TaskSubWeapon (+0x44 = 12) +0x110, on the play plane; the draw projects it from the
  camera's eye to its depth (about 0.85 of the way).
- Tick 1 sets its x to the camera's x (+0x440 keeps that copy); both ticks raise it; it
  stops following when it reaches the camera target's height, then fades. In the extra
  frame only the eye end of the projection had moved: the cross got 0.15 of the camera's
  step, and stood 1.9 px off every other frame while Richter walked.
- Fix (`ALJIBAXC_FPS60_ITEM_CROSS=0` off), `place_item_cross`: while it is rising and at the
  camera's x, +0x110 takes the extra frame's camera step.
- Linux, the user's recording: screen x in the rising extra frames 238.1 -> 240.0 (real
  frames 240.0); the only pictures that differ are 14 extra ones (the last cross's 13, and
  one of the opening cross), the fading frames unchanged.
- Not covered: a camera that moves vertically during the crash (the height is left to the
  game). Windows: confirmed by the user (2026-12-12). Android: not tested.

## 2026-12 Richter's sub-weapon (debug mode: give one from the F5 pause)

- Held sub-weapon: byte 0x3F5A2C (`g_subweapon`; `subweapon_get` 0x50D24, `subweapon_set`
  0x50E18), copied to TaskPlayer00 +0x405 when a player is set up; the pickup (0x89478) writes
  both.
- Codes, checked by giving each and reading the HUD, then using it (Up+Square): 0 none,
  1 Dagger, 2 Axe, 3 Holy Water, 4 Cross, 5 Bible, 6 Stop Watch, 7 Key.
- `debug_subweapon_give` (debug_warp.cpp): F5 pause, "Sub-weapon (Richter)" window. Recorded
  as `subweapon read code` and replayed at that pad read. Tests: `ALJIBAXC_SUBWEAPON_AT=READ:CODE`.
  Maria (TaskPlayer01) not done. Linux: all seven fire, record + replay matches; the window
  itself not seen (headless). Windows: not tested.

## 2026-12 Stage 3 spear soldier: head off the neck for a frame (report_007 b272)

- Symptom (user, rec-head-091308, dist report_007 b272; report_006 b222 looked the same): at the
  end of the soldier's lunge an extra frame drew the head shifted off the neck.
- Cause: the animation ended (its time stayed at 28), so the half step left every node where
  the last real frame had it (v1351). The soldier's bones were then "as the real frame drew
  them" in the extra list and the bone pass put them half a step on: the last real step (the
  lunge arriving) carried past the stop. `ALJIBAXC_FPS60_BONE_EXTRAPOLATE=0` removed it;
  BONE_TURN and HOLD_HISTORY did not.
- Fix (`motion_stopped` in `hold_off_path_models`): a re-posed model whose nodes' local place,
  quaternion and scale all equal the last real frame's, while the real frame before differed,
  has its bones left as the extra list has them (pose and world matrix unchanged).
  `ALJIBAXC_FPS60_STOP_HOLD=0`: not checked. The fourth words of place and scale are NaN.
- Linux: fires once in rec-head (v1351), the frame matches the neighbours; 2-12 times in the
  other recordings; recorded state and draw statistics unchanged (the thrust recording drifts
  as before). Those other firings were not checked picture by picture. Windows: fix confirmed by
  the user (2026-12-12).

## 2026-12 Stage title card (report_024)

- The text's last step distorted one extra frame (b184): the 2D smoothing (`smooth_2d`) put the
  name's glyph quads half a step on, and the final settling step moved some vertices 4 px and
  others none, so the letters sheared. The old steadiness test compared the group's summed steps
  only. Now every vertex must step as it did the step before (within 1 px or half its step), else
  the group is left as drawn (`ALJIBAXC_FPS60_2D_STEADY=0` restores the sums-only test). Found in
  the crouch and first doors recordings (one-frame text change at their picture 934 and 960);
  gone in both; the sliding text before it is still smoothed.
- The "STAGE n" reveal (letters warping in, about 45 pictures) stays at 30 fps. It is a feedback
  effect: a 720-vertex mesh drawn from the VRAM render target (tex 0C088000 in the real list,
  0C000000 in the extra list), updated once per frame in tick 2. The extra frame therefore
  already shows the state the next real frame shows (identical pairs); an in-between would need
  both states blended (two lists drawn at half alpha) or the effect re-run: not attempted.

## 2026-12 Shot changes froze for five vblanks (60 fps hold)

At a camera cut the extra frame is held (no extra for the cut and for its
first frame after). A present shows the buffer that was on display before that
vblank's flip, so a real frame reaches the screen one present after its flip.
`fps60_skip_present` passed only one flip and then skipped, which suppressed
the cut's real frame: the old shot's last picture stayed up for five vblanks
and the new shot's first two frames were never shown (report_048 b251-b253;
Stage 0 prologue: 11 such freezes in session1 f1700-3000). Fix: pass two flips,
then skip one (a re-armed hold: skip, pass, skip). Linux replays: no runs of
five identical presents left; the window shot after Annette's cut appears 4
vblanks sooner; fades from black are visible. User verified on Windows
(Vulkan) for the Annette scene and the Stage 0 prologue, 2026-12-10.
`ALJIBAXC_FPS60_HOLD_EARLY=1` restores the old state machine.

## 2026-12 60 fps look-ahead (prototype, deprecated)

game_frame's tick 1 (0x29B58..0x29BDC without the pad read 0x12060C and the sound
update 0x7C0F0) run at H2 on the copy-on-write snapshot, results noted, RAM put back:
real frames stayed pixel-identical, its nodes were what the next real frame drew in
99.5-100%, the judder meter's even share rose (Stage 1 84% -> 93%, the Hydra's head
57% -> 97%). It must not run during area loads (crashed) or menus; system calls in it:
interrupts on/off and sound queries are safe, sound settings and the power tick can
be skipped, anything else spoils it. Cost: 1.2-2.3 ms on Claude's side, 3.7-4.9 ms on
the user's PC, too much there. Removed (DECISIONS.md).

## 2026-12 Host performance (Claude-side profile)

A SIGPROF sampler and per-function timers on a Stage 1 replay (software renderer
left out): the 60 fps host code cost more than the game's own code. Biggest: the heap
scans for projectiles and score pops (16 MB in 16-byte steps through the checked
GuestMemory::load32, every 4th frame: 2.2 ms a frame on average), the display-list
walks (list_draws, list_2d, list_state, list_prims: same accessor), and the player
lookup (frontend.cpp task_state: the second player's task, never there, searched by
copying the 22 MB heap out every 30th call). Fixed 2026-12-04 (fast_mem.hpp, one heap
pass for both, the task list instead of the heap): scans 2.2 -> 0.3-0.5 ms a frame,
lists about a third faster, task lookups 0.02 -> 0.0001 ms; every frame of the Stage 1
replay and the stage 0 intro pixel-identical. Left: the copy-on-write begin/restore
(protecting 24 MB twice a frame, 0.35-0.75 ms here), hook_h2_extra's own work
(0.6-0.8 ms), smooth_meshes (0.4-0.5 ms), then the generated code.
Generated code (2026-12-04 night): the 1.35 GB Windows exe was 1,334 MB of machine code;
objects: SotN EU 658 MB, SotN US 498, BOOT 307 per release, PCE 130 per release. Per unit
(GCC, BOOT unit 18): registration calls 61% (one inlined register_function with a
std::string per instruction word), call sites 30% of the rest (~350 bytes each, 126 per
unit), the entry switch 20%, loads and stores 27%. Patch 06 (loops): unit 843 -> 270 KB.
Patch 07 (sparse entries, 54,479 of 572,216 words): 161 KB. BOOT on Linux: 125 -> 34 MB.
CPU (SIGPROF, Stage 1 replay, two runs each): generated code 1043 -> 753 samples, runtime
908 -> 840, guest memory 620 -> 627 (GuestMemory: the next target). GCC kept guest
registers in memory even with __restrict on ctx: every load/store slow path is an opaque
call, so only locals would help.
MSVC (2026-12-05): the 06+07 Windows exe was 945 MB. MSVC compiled each 16 KiB unit
function without optimisation (no warning printed): registers spilled to a 150 KB stack
frame, 6,774 calls to std::array::operator[] in one unit. Same code compiled by the user:
16 KiB unit 12.5 s / 865 KB; /d2OptimizeHugeFunctions 233 s / 159 KB; 2 x 8 KiB 42.8 s /
175 KB; 4 x 4 KiB 23.6 s / 177 KB, both optimised by default. GCC, Stage 1 replay, three
interleaved runs, 16 vs 4 KiB units: generated code 1169 vs 1235 samples, runtime 939 vs
973, guest total +3% (within the sampling noise, see below). The US code (deps\us) is
regenerated only with -IsoUs.
Correction (2026-12-05, deterministic): valgrind callgrind with cache simulation, Stage 1
replay, 1,200 frames at 30 fps (60 fps runs crash under valgrind in the copy-on-write
snapshot, not natively), the same sparse code and host, 16 vs 4 KiB units: generated
code 829.6M vs 828.9M instructions, runtime 81.1M vs 76.1M, I1 misses in the units
5.44M vs 5.88M; native unit-to-unit calls 2.10M vs 2.47M, dynamic runtime chains 258K vs
116K. Fewer instructions with 4 KiB (-0.6%), more instruction-cache misses (+8%, +0.45M):
equal within ~1%. Native timing on the 2-core workspace varies by +-5% between runs, too
much to see this. So 4 KiB units cost nothing measurable; function-aligned units and a
separate 16 KiB generation for Android were dropped (no gain to win back).

## 2026-12 Event and progress flags (debug mode's Flags tab)

Claude's side: the save record's getters and setters (0x2CA54..0x2D46C) and their
callers, checked by warping a new file (harness) and watching what changes.
- File record (0x3701AC + file * 0x1FC): +0x0D + n (4) set by four stage objects
  (functions 0x2C54A0 entries 12-15), notice for 0, 2, 3, and 0 also sets +0x1E + 15:
  probably the four rescues (not checked). +0x11 + stage (13) stages reached (Stage
  Select). +0x1E + n (16): 1 at checkpoint areas by table 0x2C0BB8 (area 0 -> 0, the
  boss area 7 -> 1, area 8 -> 2, ...), 2 once Stage Select shows it. +0x2E + n (16):
  set by stage objects (2, 9, 11, 13) and TaskGame (0: set on leaving stage 0; 14,
  15). +0x3E + n (3) extras (decomp/unlock.c). +0x140 + n (49) progress
  (decomp/events.c): 0-11 at checkpoint areas by table 0x2C0C40 (stage 1's areas ->
  0, its boss area 7 -> 10, stage 2 -> 1), 12-48 by pickups 0x29-0x4D. Other record
  parts: +0x54.. words per stage (times?), +0xC8 3 x 8 bytes, +0x190.. a list, +0x1C0,
  +0x1C4..+0x1E3 checkpoint.
- TaskGame keeps a copy of progress 12-48, extras 0-1 and +0x0D 0, 2, 3 at task+0x64
  and shows a notice when one changes (0x52DC0..0x52EE0).
- Checked: warping a new file to area 7 then area 9 set exactly stages reached 1 and
  2, mark 1, progress 10 and 1, and Events 0 on leaving stage 0; setting a flag from
  the debug code wrote both copies.
Open: what each flag means (rescues, events, the 49), flags the game keeps outside
the save (per stage, reset on loading).

## 2026-11 performance audit (desktop, code reading + one measurement)

- Generated code: every guest instruction is a label and a switch entry, so
  the C++ compiler sees a merge point at each instruction; guest registers are
  memory (`ctx.gpr[]`), and every guest store goes through a `uint8_t*`
  (aliases everything), forcing reloads of registers and of the memory view's
  base/limits after each store. Evidence: deps/aot units, PSPRecomp
  `guest_memory.hpp` (`aot_load32`/`aot_store32`).
- PSPRecomp's `PSPRECOMP_AOT_PRODUCTION_FASTPATHS` is not defined in our
  builds (diagnostic counters compiled in). The write-watch branch on stores
  is needed by the bug-report feature (`write_watch.cpp`).
- Game code is built with -O2 (/O2 on MSVC); the host with CMake Release defaults; no LTO/PGO.
- Single-threaded main loop (guest, HLE, list translation, present).
- The ported Yakumo frame statistics were never closed per frame (nothing
  called `end_frame`): overlay empty, Android performance hints never fed.
  Fixed for statistics; hints kept off (30 fps target) - see DECISIONS.
- x86 cloud CPU, llvmpipe, title/intro replay: game code ~2-9 ms, list
  translation ~0.1-2.6 ms per frame. CPU only; GPU numbers meaningless there.

## Graphics

- Android dots/lines along sprites (Adreno): the texel-edge nudge in
  `ge.frag` broke sharp bilinear; skipped for sharp bilinear, and whole-number
  magnification snaps each pixel to its own texel centre. Fixed on a fast handheld
  (Adreno GPU): the user reports them gone at all settings (2026-11).
- SotN/Rondo wallpaper TYPE 7 (black): the backdrop hook alone did not change
  the picture; serving the wallpaper TIM2 files blackened from `hle_io.cpp` did.

## Linux / Steam Deck (2026-11)

- vcpkg's SDL3 port forces PipeWire, PulseAudio, udev and the X11 extensions
  (XRandR, XInput2, ...) off: an SDL3 from it has no audio driver on Linux
  (confirmed in the 0.9.1 test package). `build_linux.sh` now builds an
  overlay of vcpkg's own port without those lines.
- The Vulkan device was the first enumerated unless one was discrete:
  llvmpipe can be listed first on integrated-GPU machines. Now ranked by type.
  (Whether this caused the Deck's slowness is unconfirmed.)

### A falling candle's flame moves at 30 fps (report_004; recording rec-candle-201801)

- Seen: Stage 3 area 29, the candle on the tall pole falls when broken; its flame updated only
  on real frames.
- Cause: the owner rule for particles. The flame's groups keep a pointer at +0x4AC that leads
  to 0 0 0 (or nowhere), not to an owner; with no owner found anywhere in the chain the rule
  still assumed the draw adds an owner's offset, and moved the records only by their own step
  relative to the group origin (about nothing). The draw adds nothing here.
- Fix (fps60.cpp): with no owner known, the records take their whole step
  (ALJIBAXC_FPS60_PARTICLE_UNOWNED=0: as before); a step past 64 a frame still counts when it
  is within 64 of the group's own step (the candle falls 96 a frame). Per particle, v1780-1870:
  at half way 0 -> 167 of 232, standing still 204 -> 27 (the ones still are not yet running:
  clock below zero or restarting); real pictures unchanged.
- Follow-up (report_007 b093/b094): on the first extra frame of the fall the flame flew off
  the candle. The rule extrapolates half the last real step, which at the break is the jump
  into the fall; the candle's mesh does not move in that extra frame. Now only an origin that
  was already moving between the two real frames before (g_anim_prev2) is extrapolated.
  At 60 fps the real pictures' candle and flame draws equal the 30 fps ones (375 compared).
- Second follow-up (report_012: the tail above the candle jittered). The game drags an ownerless
  group's records along with its origin, but leaves the whole group where it is on a frame in
  which one of them is born by the next frame's first tick (the long tails, one real frame in
  four; also so at 30 fps). The extra frame had moved them on half a step, so they snapped back.
  Groups whose clocks run in tick 2 are not held. Rule now: predict the next real frame as own
  step + origin step, the origin's left out when a record of the group reads clock -1 after
  tick 2 as before it; a record left behind on this frame takes the origin step again.
  Replay of rec-candle, flame records after the break: off the half-way point 157 -> 35.

### A wall tile covers the Minotaur cinematic (report_005; notes report_017)

- Seen: the cinematic's first shot mostly hidden by one hugely magnified surface.
- Cause (from the report's gedump_1): a wall face (texture 0x0954AEC0) beside the camera with
  two vertices behind it (w < 0), drawn with depth clipping off (0x1C never set in the frame).
  Vulkan clips such a triangle and draws the rest; per PPSSPP (GPU/Software/Clipper.cpp) the
  GE drops the whole triangle. Not a 60 fps matter.
- Fix (core/gpu/ge_state.cpp drop_triangles_outside; ALJIBAXC_GE_BEHIND=1: clipped as before).
  The software renderer (ALJIBAXC_GPU=0) is unchanged.
- First attempt (w <= 0 only) left the wall in the shot's first four frames (report_008
  b181-b184): the corner was still just in front (w about 0..1) and far outside the GE's
  drawing space. The full PSP rule also drops a triangle with a vertex outside x, y 0..4096
  (before the screen offset) or z 0..65535 (PPSSPP TransformUnit.cpp, SCREEN_BOUND).
- Checked: GeState fed all 12 gedumps of report_004/005/007/008 through
  load_registers()/command() removes exactly what a separate script predicts (260 to 1392
  draws, nearly all off screen). On screen: the wall, and in the cinematic a few hundred px^2
  of one surface at the bottom edge (#858, corners at x -358 and -4912).
  NOT checked: the Vulkan picture. Headless replays draw with the software renderer (main.cpp
  want_gpu needs a window), and the Linux workspace has no Vulkan driver, so DRAWCAP and
  screenshots there cannot test a change in core/gpu.

### Replaying a recording made with a warp early on

- rec-candle-201801 stayed on the title screen on Linux (the title came up later, in pad reads,
  than on the recording PC, so its Start presses were too early) and then played the attract
  demo. Adding 120 to every read number from 440 on (lines, warp, subweapon, end) reproduced it.
  It still leaves the recorded state at its read 1736, whatever the shift (cause not found).

## 2026-12 Dullahan cinematic: fist past the spear, zoom out in steps (report_016)

Recording rec-stage5-223920 (warp to area 60): it replays on Linux picture for picture
(report bN = replay f(2505+N); replay vblank counts differ from the PC's).

- Fist (b157, b163, b165): model 0980ACD0 is drawn one step ahead of its motion time, so
  with that check off all 46 nodes passed for code-posed and were extrapolated; where the
  hand slowed onto the spear the extra frame's fist bones were 74-91 view units off half
  way (they moved 1.8 between those real frames). `ALJIBAXC_FPS60_REANIM_AHEAD` is now on
  by default (=0: off). Whole recording (v1150-3400): draws over 8 px from half way 1020
  -> 681; 637 better by over 2 px, 10 worse (one a piece below the screen, 0 -> 91 px in
  one picture); real frames identical.
- Zoom (b241 on): the cinematic ends on the stage camera zooming out, field of view 5 ->
  10 degrees at camera block +0xF4 (radians), written once per real frame but not by
  func_0004CB18, so `predict_camera` does not give it and the extra frames repeated the
  real value. Now half way along the zoom's own trend (last step, changed as it changed
  the frame before), only within a ramp of small same-signed steps
  (`ALJIBAXC_FPS60_FOV=0`: off). The first two extra frames of this zoom still repeat
  (no history right after the cut).

## 2026-12 Red skeleton death stepping at 30 fps: bone histories (report_018)

- The bone pass kept each bone matrix's history by its place among the list's bone
  words. When draws appear or go (the flames of the burning pieces, an enemy spawning)
  the places shift, each bone is compared with another's history and the extra frame
  leaves it where the real frame had it: in the death every one of 1792 sampled bone
  entries was held in most pictures. Fixed by keying the history by the draw's mesh
  (vertex address, following CALL/JUMP to the PRIM), the bone word number and the
  occurrence in the list (`ALJIBAXC_FPS60_BONE_KEY=0`: by place). The sub-lists are
  rebuilt each frame in two buffers, so CALL targets are not a stable identity; vertex
  addresses are.
- World matrices (`g_mat_words`) are still kept by place.
- A bone report's `before.txt` label "real/extra" names the last list drawn, one picture
  behind the picture shown: a picture labelled "real" is an in-between one.

## 2026-12 Replay of rec-stage5-000852 drifting (F12 captures)

Writing an F12 report stalls the game (vblank counts jump by about 50 around 120 reads
after the mark), and a floating skull near read 3489 then hits Richter in the replay but
not in the recording (or the other way round). Vblank stalls alone did not remove it;
holding the post-hit invincibility countdown (player object +0x3B0) over reads
3400-7300 kept the replay in step to read 12144; the Death cutscene (scripted) still
matches the F12 capture after that, the Death fight does not. Both were temporary test
hooks, not kept.
Values used (pad read:vblanks, at sceCtrlReadBufferPositive): stalls 575:3, 3136:6,
3253:53, 5466:11, 5585:54, 5751:4, 12958:7, 13077:50, 19732:9, 19851:51; shield 3400-7300
and 13000-25700. Report_021's picture bN is then presented frame 19382+N.

## 2026-12 Ambushing ninja skeletons breaking apart (report_019)

In their leap the bones turn 130-155 degrees a real frame, then the other way or stop.
The bone pass turned them on by half the last step (its limit was 170 degrees), which for
such turns is up to 100+ px wrong: limbs flew apart in that extra frame. Now not turned
on above 120 degrees (`ALJIBAXC_FPS60_BONE_TUMBLE=0`: 170). Replay of v5320/v5322 matches
whole bodies where the report has pieces.

## 2026-12 Cutscene where Death appears flashing: a beam missing on extra frames (report_021)

Every other picture lost the large light beam (texture 08E0D140) and showed the ship
behind; it looked like the camera tilting and a fading light. One beam object (draw
method 0x0883D714, vtable at 0x2EC4F8) is reused for several beams. Tick 1's effect
update (0x08A19E9C) sets the object's matrix (+0xA0) and opacity (+0x1B3); the draw
block draws it, then its loop (0x08A19678) overwrites per beam the position (+0x10),
matrix, size (+0xF0), +0x120/+0x124 and opacity, and the last one leaves the opacity 0.
Tick 2 updates nothing, so the extra draw ran the same calls with the last beam's values.
Fixed by hooking the draw method: where tick 2 left the object as the real draw did, the
real draw's values are put back for the extra one (`ALJIBAXC_FPS60_BLINK=0`: off).
The swirling halo there (texture 08E11680) is the same case with a visible leftover: the
extra frame drew the small swirl twice and not the large one, so it pulsed at 30 Hz.
The screenshot numbers of `ALJIBAXC_SHOT_RANGE` count presented frames; DRAWCAP ranges
count vblanks (the `[shot] f.. v..` log lines give both).
Lessons: identical guest calls in both draws does not mean identical lists; check the
data the draw reads, and remember draw loops that reuse one object. The method is in the
same 16 KiB unit as an existing hook (0x0883D478), so no chaining is lost.

## 2026-12 Knight's ball and chain dragging at 30 fps (report_020)

The chain's bone matrices are placed by each draw. In the extra list they came out a
little behind the real frame before them while the real frames moved on, so they counted
as "posed by tick 2" and were left: the ball went +1.6, -6.5 px on alternate pictures. A
blanket "put it half a step on" is wrong almost always (tested offline on bone logs of
all recordings: thousands of bones that really do stop or turn back). What works: only
for a bone whose last two extra values were far (>6 units) from half way while half a
step on would have been under half as far off (`ALJIBAXC_FPS60_BONE_LEARNED=0`: off).
Offline it fired only on the knight: 354 better, 7 worse, mean error 15.8 -> 5.0 units.
It needs two pictures to warm up. (Those figures are of the matrix's place words; it now
judges and places the centre of the vertices, see "The knight's chain jumping" below.)

## 2026-12 Death's second form standing for one picture (report_022)

The model is made in tick 2, so the extra list drew it before the game had posed it. A
skinned draw whose bones were in no recent real frame is now left out of the extra list
(`ALJIBAXC_FPS60_NEW_MODELS=0`: off). "Recent" counts game frames: counted in vblanks,
every character was left out of one in-between after a hitch of 10 vblanks or more.
In report_022 the 2D cloak of the transformation is already gone from that in-between
(b128), so leaving the model out should show the picture without Death. If that reads as
a blink, the other choice is to hold the previous picture (`fps60_skip_present`, armed
today only before the extra list runs, and only the Vulkan display path uses it). Not checked in a replay (the fight goes out of
step). The user has accepted the fix as it is (2026-12-13).

## 2026-12 Camera roll and scrolling effect textures in cutscenes (report_021)

The camera's up vector (camera +0x40, third input of the look-at at func_0004C968) was
not placed half way like eye and target, so a rolling camera rolled at 30 fps
(`ALJIBAXC_FPS60_CAMERA_UP=0`: off). Effect textures (08E08C00, 08E0D140, 08E11680)
scroll TEXOFFSET in one tick only; a steady scroll is now put half a step on
(`ALJIBAXC_FPS60_UV_SCROLL=0`: off). The user confirmed the cutscene fixed on Windows
(2026-12-13).

## 2026-12 Red skeleton's flying pieces stepping unevenly (report_028)

A bone matrix takes its vertices from the model as built, so its translation words are
not where the piece is. Turning the axes by half while carrying the translation on in a
straight line swung every spinning piece about the model's origin: up to 20 units off,
1 px and 10 px steps in turn. The turn is now made about the centre of the vertices the
matrix moves (`ge_mesh_bone_centres`, over every PRIM up to the next upload;
`ALJIBAXC_FPS60_BONE_PIVOT=0`: off). Over the death in the replay, translation error
from the straight prediction: 6.48 -> 1.17 units. Real pictures are unchanged. What is
left is the real path curving, which a forward prediction cannot know. Rejected:
moving the centre on also where a turn is not made (the axes kept): at a hit the spear
soldier's arm stuck out and his spear rose for one picture (rec-cross-160212).

## 2026-12 Ninja skeletons coming apart as they leap (report_029)

Their whole body tumbles 145-176 degrees a frame, and deciding bone by bone (some
turned, some left, some carried) pulls it apart. A body whose bones mostly tumble past
120 degrees is now drawn in its last real pose, half the mean step on
(`ALJIBAXC_FPS60_BONE_BODY=0`: off). A body is told by its world matrix: bones are
stored relative to their character, so two ninjas overlap at the origin and cannot be
grouped by position. The players are never held: Richter's flip turns as many of his
bones as far as the leap does, and held he stuttered. His world matrix sits exactly on
the player object's position (the ninjas' are hundreds of units away).

## 2026-12 The knight's chain jumping while he stands (report_030)

Our own report_020 correction: it judged and moved the place words only, while the
draw's axes stayed. The links' vertices lie far from the model's origin, so words and
axes from two moments threw a link about 30 units aside where the draw had it right
(and the words alone made it look wrong, which is why the correction fired at all).
BONE_LEARNED now judges and places the centre of the vertices. Scored offline on the
knight replay's 244 000 bone in-betweens: 107 better, 13 worse; the dragged ball moves
in even steps (2.2-3.2 px; before, twice backwards).

At the throw the chain still comes loose from his hand for one picture (report_030
b172): the draw places it near its last spot while the arm moves on, and nothing in
hand gives the next position (chain swings of 120+ units a frame: the draw's own
placement is off by 54 units on average, half a step on by 90).

The user checked the report_028, 029 and 030 spots on Windows: all look good
(2026-12-13). Android not tested.

## 2026-12 Shaft cinematic: fireball, glyph; dialogue scroll (reports 036-038)

- Text overshoot (037): the in-between after the last real step of a text scroll was put
  half a step on, past the place where the text stops. The old line's alpha reaches 0 on
  exactly that step and all vertices move as one: the sign used (2D_SCROLL_END).
- Glyph behind Shaft (038): a world matrix that turns about 0.5 radian a frame kept its
  3x3 part (the old rule for fast turns) and was moved by its middle's travel instead, so
  it bobbed about 4 px on every other picture. A steady turn is now turned on by half
  (MATRIX_TURN); where the translation words do not change, about its own origin. Not a
  turn that has just ended square to the axes (bridge recording: a piece turned to exactly
  90 degrees and stopped; half a step on put it 30 px past for a frame).
- Fireball (036): five quads about one point (texture 09230840), written in world
  coordinates. The extra frame drew them a whole step on (the next place), and the TRAIL
  rule took the stacked layers for afterimages and held them: 30 fps. Now drawn half way
  (MESH_STACK).
- Its puffs (texture 09251440, the particle batch shared with the braziers): drawn from
  the ball's place, so whatever moves the ball in the extra frame moves them too. With
  every correction off the game's extra draw has them where the real one did; re-posing
  any animated model (node extrapolation or motion calls, one of them enough) puts them a
  half or whole ball step away. The real frames themselves move the whole trail a step at
  some times and not at others, so no in-between place is known: held at the real frame's
  places (TRAIL_PARKED). Only the newest puff at the ball moves in the in-between.
  A general rule (three still pieces shifted by one offset) was tried and rejected: over
  the Stage 6 recording about four in ten of its firings were wrong. The first targeted
  version still moved unrelated flames (offsets of small layered sprites): the offset now
  comes only from a layered thing that flew 20 units or more the same way, and two still
  pieces are needed the first time.
- Door before Shaft's room: a short pale bar sticks out near its top when seen edge-on,
  also at 30 fps and on original hardware (user, 2026-12-13): the game's own.

- **Where the new corrections act** (16 replays, each allowed everywhere; stage and area as
  the game counts them, Shaft's cinematic is stage 10 area 89):
  - MESH_STACK: stages 1, 2, 4, 8 and 10; untextured draws 5-12 px nearer half way in 13
    recordings, none worse: shared.
  - MATRIX_TURN: stage 10 area 89; stage 2 area 16 (werewolf and moon recordings, 30 -> 5 px);
    stage 2 area 9 (bridge), where it only overshot: limited to the first two.
  - TRAIL_PARKED: stage 10 area 89; stage 8 area 71, where one particle batch went 5 -> 11 px:
    limited to the first.

## 2026-12 Cutscene locked: a streamed, looping track reported as all in memory (report_014)

Shaft stopped talking and only START got past it. TaskDemoVoice sat in state 3, its voice
(en/demo_voice/d05_10.vag) queued. The game loads a queued voice only while the music's
remaining-data figure is healthy (function 0x08882FA8: flag [0x08C4A8A8]&1 and
[0x08C4A8B0] < 31 means busy); that figure was -101, computed from sceAtracGetRemainFrame
= -1. The host returned -1 (whole file in memory) once a streamed, looping track had been
read to its end. PPSSPP keeps such a track positive; it does now (atrac.cpp
remain_frames). The same -101 is in the dumps of reports 006-008, so any line spoken then
would have locked too. The Stage 6 replay reported -1 about 41 s in before, 117 after.

## 2026-12 Stop Watch and item cross after a long session (report_006)

The sub-weapon task's data is not always inside the task (+0xC0): task+0x40 points at it,
and in a long session it was elsewhere on the heap. The Stop Watch circles and the item
cross were read relative to the task, so nothing was placed. Both now go through +0x40
(circles data+0x50 stride 0x50, ring centres data+0x200/0x440, cross data+0x50, tick-1
copy data+0x380).

## 2026-12 Holy Water flames crawling in jerks (report_019; recording rec-test-213831)

The flames are particle records in groups whose owner pointer (+0x4AC) leads to an effect
object (vtable kBase+0x2EC4F8), its position at +0x10, not at +0x00. Read at +0x00 it was
0 0 0, so the group counted as ownerless and its records took a whole step on top of the
owner's tick-2 step. Flame centre, in-between against half way: 1.93 px off with 12 of 19
past the next real frame before, 0.74 px and 1 of 19 after.
ALJIBAXC_FPS60_PARTICLE_OBJECT=0: as before.

## 2026-12 Crow feathers (report_015; recording rec-test-212650)

TaskExEfCrowWing (vtable kBase+0x2ED004) holds six feathers, positions at +0x40 + 0x10 n.
Each is drawn by its own world matrix: depth equal to the feather's, x and y swaying
round it (within 25), updated once per real frame. The matrix pass failed them twice:
it matches matrices by their place in the list, which shifts as other draws come and go
(three real frames held), and its guards against jumps, reversals and slowing held a
feather that turned. Feather matrices now have a history per feather, skip those guards,
need two real frames instead of three, and turn half a step too.
ALJIBAXC_FPS60_FEATHERS=0: as before.

## 2026-12 Shaft's fireball held at 30 fps, and a slow Stage 6 (report_021)

The ball is up to five quads of texture 09230840 (four vertices each), most on one spot,
one trailing a frame behind. In the extra list they do not go the same way: some a whole
real step on, one half way already (rec-test-214038 v2514: two at a whole step, one at
half, the trailing one in between). The mesh pass needed every quad of the texture on one
spot to treat it as one thing, so it either held the ball as a trail (drawn at the real
frame's place, 30 fps) or left it a whole step ahead. BALL_CORE (stage 10 area 89 only):
the ball's step is taken from where three or more lie in the two real frames, and each
quad that went about that far on from itself is drawn half way. In the replay the ball is
half way in every picture of its first flight (v2511-2539); the pictures no longer show it
doubled. User's run (aljibaxc.log, [fireball] lines) showed the same holding as the replay.

Stage 6 slowdown (user, 2026-12-14): the temporary [fireball] logging re-read the whole
display list twice in every extra frame in that room. Removed. Replay of rec-test-214038
(headless, two rounds): game time 8.69/8.61 -> 5.95/5.92 ms per frame.

## 2026-12 Shaft's green orbs (report_023, report_032)

- Replay rec-test-014637 (stage 10 area 89): in every in-between each orb (4-vertex quads,
  texture 0977AA40) had, word for word, the world matrix of the real frame before last, so
  it stepped back and forth; where the cinematic hands over to gameplay the game's own
  extra list has one orb between the two (identical with the matrix pass off).
- SHAFT_ORBS (scene 10/89, `ALJIBAXC_FPS60_SHAFT_ORBS=0`: off): the draw is told by its
  texture and its world translation replaced from the real frames alone: half a frame on
  along the curve of the last three while they move smoothly, held at the last one when
  they stop, turn sharply or jump. The two are matched by draw order (they pass within 21
  units of each other in gameplay, so nearness swaps them).
- Replay: 338 in-betweens judged, 5 over 0.8 units off (at most 2.9, as they first spread);
  the hand-over picture now holds the previous positions; real pictures unchanged.
- Rejected: judging the matrix words by their history (first attempt): matrix slots move
  with the draw list, and its steadiness test failed at the turns of the orbit (report_032
  b182-b186 shaking).

## 2026-12 Knight's sword missing for one in-between (report_027)

NEW_MODELS leaves out a skinned model no real frame has drawn; the breaking sword is one,
so no sword was drawn for that picture. KEEP_NEW_MODEL (all of stage 11,
`ALJIBAXC_FPS60_KEEP_NEW_MODEL=0`: off) draws it. The user confirmed on Windows with the
whole rule off (`ALJIBAXC_FPS60_NEW_MODELS=0`); the scoped switch itself is not yet tried.

## 2026-12 Stage 7 skeleton deaths and Annette's bats (report_026, report_029)

Hound death (Linux replay of rec-test-085207, v1771-1819; mesh texture 09015F80, 21 bone
matrices): the second tick leaves the flying pieces unturned, and the bone pass turns them
on by half their last turn. Their spin is not about one fixed axis, so that lands off
(68 degree turn: 34 from the last pose, 44 to the next). Predicting the next pose from the
last two: quaternion turn median 36 degrees off; Euler angles in X, Z, Y order 16; a fixed
model facing on top 15. Not exact, so no rule was added. Exact would need the game's own
angle state for the pieces (not located).

Annette's bats (rec-test-085326, v5101-5179): tick 2 poses the bone matrices half way
(position and turn) and the bone pass changes nothing (in-between shots identical with
ALJIBAXC_FPS60_BONE_EXTRAPOLATE=0, except one of 101).

## 2026-12 Two moons on the Stage 7 bridge: logic op NOOP (report_025)

The list draws texture 09561240 twice: first a quad at world (2988,1289,-5500) with
LOGICOPENABLE (0x28) on and logic op 0xE6 = 5 (NOOP), then the moon at (3099,1178,-5510)
without. The first writes only depth (alpha test keeps its round shape), so it hides part
of the moon behind it; it slides across to make a crescent (user: one moon on PSP and
PPSSPP). Both renderers ignored 0x28/0xE6 and drew the mask's colour. NOOP now keeps the
colour (GeState color_kept for Vulkan, keep_mask in ge_soft); other logic ops are still
not implemented. Replay rec-test-085052: the only changed pixels are around the moon.
Headless replays draw with ge_soft, so they do not exercise the Vulkan path.

## 2026-12 Stage 7 moon shaking with the camera (report_034)

The moon and its mask are camera-locked world quads. Tick 2 does not move them; the matrix
pass put them half a step on, but its history is by place in the list, and bats entering or
leaving shift the places: the quad then stayed at the last real frame's place while the
camera moved (79 of 549 in-betweens, up to 0.94 px at 480 wide). BACKDROP places both from
their real view-space position (plus half the mask's slide). Replay rec-test-085052: error
at most 0.08 px; only pixels around the moon changed. The same list-place weakness applies
to any object the matrix pass handles.

## 2026-12 Stage 4' boss glyphs vanishing and overshooting (report_001, report_002)

Up to 150 quads (texture 0953BAC0), a world matrix each, moved by tick 1 only, so the
matrix pass puts them half a step on. (The figures below on gliding cover only their
appearing and gathering; see the rush after them.) Its history is by place in the list: as glyphs
appeared, one took another's history and was drawn on top of it (up to 7 of 144 gone
from an in-between) or past where they gather. They glide smoothly (constant-velocity
prediction error at most 0.3 units), so GLYPHS follows each by predicted place and keeps
a history per glyph. Replay rec-test-123604, pictures 23440-23630: glyphs halfway between
their real places 25% -> 97%, misplaced 6% -> 0, missing 1 in 69 in-betweens; the last
in-between before the sphere no longer jumps past it.

## 2026-12 Stream splash puffs: particles on their last frame (report_000)

The splash under Stage 3's alternate-route stream showed a soft puff for one in-between
about twice a second. PPSSPP at 30 fps shows none (user's video, 215 game pictures), nor
does this build at 30 fps. It came from the particle pass: in the 0x90 effect records the
low byte of +0x74 is the life in frames (every record was last seen at age NN-1), and
moving a record on that last age flared it. Holding only its age at this frame changed
nothing; not moving such records at all removed all seven puffs of the test stretch.
Why the move shows so large is not established (the values guessed for the other ages
matched the next frame within 0.5 unit).

## 2026-12 Stage 4' boss glyphs: the rush (report_005)

The glyphs then rush at the boss's place: 35 to 80 units a frame, speeding up, in an
order that changes with depth but mostly holds. The first matching rule (3 units from the
predicted place, 20 for one seen once) rejected all of them, so every in-between held
them. Matching now allows 6 units plus a fifth of the step, and takes a glyph seen only
once from the one drawn at the same place in the order (up to 120 units). Replay
rec-test-123604: in-betweens with glyphs halfway 99.9% in the rush, 98.5% before it.

Check pitfall: ALJIBAXC_SHOT_RANGE numbers pictures by frames presented, DRAWCAP_RANGE by
vblank; here they differ by about 60. The first measurement missed the rush because of it.

## 2026-12 Iris cut lighting and the raft ride (report_007, report_008)

Iris: a tick-1 cut, so the real frame is the new shot's first picture, lit as the old
shot. SHOT_HOLD leaves that flip out too (hold states 7/8). Replay rec-test-123604 with
the rule forced on: each cut differs by exactly that picture pair (two cuts in a row: two
pairs). Whether 30 fps has the dark picture as well is not checked.

Raft ride (report_010, b020-b036, object tracking): per presented picture the cliff
moves (-4,-3) then (-7,-10) and a pickup (0,-2) then (-3,-10) PSP pixels; raft and
Richter a steady (0,-6). The traced ride (ALJIBAXC_TRACE_FRAMES, ~1700 real frames in
areas 66/68) shows kCamera moving smoothly 30-60 units per real frame, while
predict_camera's step is often exactly 25.0 (a speed cap in the camera update, run
once) against an actual 30-60: mean error of the step 15, the half-way point off by
about 7. The last real step carried on is off by a median 0.7 (mean 1.9; worst at
turns). RIDE_CAM (stage 7 areas 66 and 68) uses it. The 3D view's eye then moved 0.58 of
the way instead of 0.5. Not yet checked: world-space quads (tex 09261A40, 09220240,
untextured 272-vertex draws), which the in-between check shows at 0.01-0.15 of their step.
Second trace (report_011, RIDE_CAM camera fix on): the ride draws four 3D views (parallax
layers: 6801, 1115, 694 draws and the 2D layer). In the extra list their rotation equals
the NEXT real frame's (median difference 0.000), so the orbit turns in tick 2 only; the
eye from the view is 27 units (median) off the middle of the real frames; the matrix pass
halved the views in only half the frames (tahead 0.73 of tstep fails its 0.8 test). Screen
error against the real frames' midpoint, test points projected: raw 18 px median, as the
pass left it 8 px, real step carried half on (3x3 part and eye, translation rebuilt) 1.1 px.
That is now done in the matrix pass for RIDE_CAM areas. Linux replays of rec-test-215104
and rec-test-221059 drift, so only PC traces were used; no Stop Watch was involved.

## 2026-12 Item Crash flames and the spearman's upward thrust (report_012; recording rec-test-204012)

Not fixed. Replay of the recording matched at every change; findings so far:

- Spearman (Stage 3 area 26, texture 08F34240, bones in groups of 12 words): the game's own
  second tick moves the pose unevenly. Per bone, the share of the next real step that tick 2
  has done (tick 2's move over the next real step): about 0.5 in some frames, 0.03 in others
  (held, then 90 units in tick 1 of the next frame), 0.8 in others (79 of 97). Steps between
  real frames: 99, 110, 6, 93, 97. So the extra frame is the game's true 60 Hz pose, and the
  thrust is a pause then a snap; at 30 fps the game shows the same jump. No rule that only
  looks back (the bone pass's lagging and full-step-ahead rules) can tell, as the next real
  step is not known: a "held, so put half a step on" rule would overshoot where the next
  step is small (v1343: 6 units; half of the 110 before would be 55). Halving needs the next
  real pose (running the game's next first tick on the snapshot, as predict_camera does for
  the camera), a larger change.
  Tried and dropped (2026-12-15): the extra frame as the middle of the real pose and the
  motion evaluated at time + step (the history probe's next pose), for models with the
  soldier's skeleton (19 nodes, 13 motions). The probe cannot see the change: the actor's
  step (-1 -> 2) and the crossfade are set by the game's logic in the first tick of the next
  real frame (rec-test-204012 v1344-1346: motion times 19,19,2,4; crossfade weights 1.0 then
  0.33), so the "next pose" came out as the old motion continued and the blended frame
  (picture 1413) showed a pose neither real frame had. Left as the game's pose. What would
  work: running the next first tick on the snapshot, or showing this model one real frame
  late (real = previous pose, extra = middle of the two last), at the cost of a frame of lag
  against its hit boxes.
- Item Crash flames (type 6000001x particle groups, head 08BC7840, owner an effect object
  at +0x10 reached through +0x4AC): the owner moves evenly every tick (about 8-10 units a
  tick), the group's origin and its records step once per real frame, so the draw (record plus
  owner minus origin) is smooth in the extra frame. The held draws in the trace
  (09230840 n4, 25 units between two places near the whip, flipping each real frame) are a
  flicker of the game's own. What looked uneven in report_012 b044-b049 (fire centre
  22, 16, 33, 22, 32 over real, extra, real...) was not confirmed in the replay (its Item Crash
  is standing, report_012's is in a jump).

  Spearman, built (2026-12-15, untested on PC): the model with 19 nodes and 13 motions is
  drawn one real frame late by the bone pass (late_model, late_bones, mid_bone in
  fps60.cpp): the real list gets the previous real frame's bone matrices, the extra list
  the middle of the previous and latest (quaternion mid-point). By construction the extra
  frame is half way between the two poses shown. Its world place is not delayed, so it moves
  on time; its animation (and so its pose against hit boxes) lags 33 ms.
  ALJIBAXC_FPS60_SPEAR_LATE=0 turns it off. Checked in the replay rec-test-204012 only
  (pictures 1340-1351: the spear stays in the hand, no pose neither frame had).
  Report_015 f101 (PC test): the body broke in one real frame. Cause found in a replay of
  another recording (rec-test-223819): the game sometimes cuts the soldier's whole pose
  (14-17 of its 19 nodes turn over 50 degrees in one real frame; 8 times in 2600 vblanks),
  and the middle of the two poses is then a pose neither has. A cut (half or more of the
  nodes over 50 degrees) now repeats the previous pose in the extra frame (g_late_pop).
  Pieces attached to the soldier (actors with it as parent) are delayed too, untested: none
  was on screen in either replay. The exact f101 was not reproduced.

## 2026-12 slow phone (Mali GPU): where the time goes and what the sources allow

Evidence: slow phone captures of 2026-12-20/21 (frame-pointer call graph, 32.8k samples, Stage 0 heavy part, EU, 60 fps mode,
gpu_res 2) plus sources read on 2026-12-21. Percentages are shares of the game thread unless stated.

**Where the time goes (measured).**
- The game thread is ~83% of all samples (~91% busy), the Mali driver's backend thread ~7%, everything else (audio, UI) a few
  percent: about 1.2 of the 8 cores are used. The game thread runs on a big core at 2.31 GHz (not clock-limited).
- GE list processing 40% (`draw_primitive` 27%: renderer `submit` 11% incl. its sink 14%, `drop_triangles_outside` 3.5%,
  `decode_run` 3.4%, `decode_vertices` 2%, own 2.3%; `bone_mesh` 3.4%), fps60 host work ~22%, game code ~15%, present ~6%
  (`write_back_frame` copy ~1 ms), allocation ~4%, `mprotect` ~3%, kernel ~8%.
- Inside `submit` (self 6%): the per-vertex convert-and-write into the mapped vertex buffer (memory type 0, coherent,
  write-combined) is only ~17% of that, ~1% of the thread. The uncached vertex memory is NOT a bottleneck (ruled out).
  `texture_descriptor`/`texture_for`/`texture_key` ~1.4%, `triangle_indices` 0.8%.
- fps60 list walkers (`list_draws`, `list_2d`, `list_prims`, `list_state`, `list_reads`) ~4.7% together: not the main cost.
- Measured (not guessed): neither hygiene changes (reused buffers, merged snapshot runs) nor `gpu-raw` moved the heavy part
  (still 36-45 new frames/s vs 60 needed). No item above ~5% remains: the work is spread thin.

**Sources read, and what applies here.**
- Samsung (developer.samsung.com/game/usage): FIFO + 3 swapchain images recommended, MAILBOX only for minimal latency;
  avoid `vkWaitForFences` in the frame loop (use `vkGetFenceStatus`); LOAD_OP_DONT_CARE/CLEAR, STORE_OP_DONT_CARE;
  positions in a separate buffer, 16-bit attributes, no attribute crossing 4-byte boundaries; avoid secondary command
  buffers. No CPU, thermal or GOS content on those pages. Our renderer already merges draws into groups and polls fences;
  it uses MAILBOX with 3 images on the slow phone (FIFO is a setting: a one-run test).
- Arm (blog posts only; the Mali Best Practices guide body could not be fetched): Bifrost's IDVS splits position and
  non-position vertex shading; barrier advice in the 2026 post covers Valhall/CSF only, not Bifrost. GPU-side tuning is
  not the wall here (`res1` test: no change).
- PPSSPP source (DrawEngineCommon.cpp, DrawEngineVulkan.cpp, VertexDecoderArm64.cpp, VulkanRenderManager.cpp/.h):
  draws are deferred (128 draws / 65536 vertices) and flushed on primitive-class, cull or state change; vertices are
  decoded ONCE by an arm64 NEON JIT decoder straight into the Vulkan push buffer (we decode, cull, convert and copy in
  three passes); culling is per draw by a 4-wide bounding-box test (skipped over 1024 vertices), not per triangle; there is
  no vertex cache. Command recording is a list of small records handed to a separate render thread (which does
  vkQueueSubmit/vkQueuePresent per the source summary, not read verbatim); GE processing and decoding stay on the emulator
  thread. So PPSSPP does not parallelise the GE front end either.
- Android ADPF (developer.android.com/games/optimize/adpf/performance-hint-api): Java `PerformanceHintManager` API 31,
  NDK `APerformanceHint_*` API 33 (slow phone's last Android is 13: available); session per thread group, report actual duration
  each cycle; Google advises against pinning threads (the OS picks cores). Our `android_performance.cpp` already implements
  a session for the game thread but it is dormant: `report_frame_work` runs only with ALJIBAXC_PERFORMANCE_HINT=1 and its
  target is 25 ms (a 30 fps value). Clocks are already at maximum on the slow phone, so little gain is expected there.
- NDK PGO guide + AGDE PGO overview: instrumented build with `-fprofile-generate`, write the profile explicitly
  (`__llvm_profile_set_filename`, `__llvm_profile_write_file`; atexit does not run on Android), `llvm-profdata merge`, then
  `-fprofile-use=`; the same NDK for clang and llvm-profdata; regenerate after big code changes; Google's own figure is a
  "very conservative" ~5% lower CPU cost in key threads; instrumented builds run much slower. ThinLTO: `-flto=thin` in
  compile and link (lld); whether non-LTO objects (our AOT units) link in is not stated on the page.
- Samsung GOS throttling reports concern the S21/S22 (Exynos 2100/2200); nothing found for the slow phone. Long-session
  (15+ minute) thermal behaviour of the slow phone is unmeasured here.

**Current build:** `Release` under the NDK toolchain, -O2 (+ -g), no LTO/PGO/visibility flags (PLT calls to `GuestMemory`
were ~1.7% in the profile). About 85% of the thread is host C++, so a build-level gain applies to nearly all of it.

**Options, ranked by expected gain per risk (all estimates; none measured).**
1. Build flags for the host code only (not the AOT units): `-fvisibility=hidden` / `-Bsymbolic`, ThinLTO; ~3-8%. Low risk,
   low effort; Windows/Linux unaffected if kept to the Android build.
2. PGO of the Android host with a profile from a normal play session (Stage 0 heavy part + menus + a Stage 1 area): ~5-15%
   (Google's conservative 5% to ~15% for branchy code); medium effort (instrumented build, pull profraw, commit the
   profdata); low risk; must be regenerated when the code changes much.
3. One-pass vertex path (decode straight into the GPU vertex format, one cull step, no `std::vector<Vertex>`): ~4-6%;
   medium-high risk (the draw-call format is shared with the interpolation/skinning replay).
4. Per-draw instead of per-triangle culling (PPSSPP style) or skip it when no vertex can be outside: ~2-3%; the function
   exists for PSP-exact clipping (triangles with a vertex behind the camera are not drawn): behaviour risk.
5. Move `submit` (minus the texture lookup, which reads guest memory) to a worker thread: ~6-8%; the worker must run on a
   big core (a LITTLE A53 would be slower than the game thread; an ADPF session with the worker thread, not affinity).
6. Asynchronous GE list execution, as the real PSP does (the GE runs while the CPU continues; the game syncs with
   `sceGeDrawSync`/`sceGeListSync`): the only option that can remove 40% of the game thread. Today `sceGeListEnQueue` runs
   the list synchronously and the sync calls are no-ops. Unknown: where DXC syncs relative to its writes to list-referenced
   RAM, and the fps60 rollback needs the extra list finished before restoring RAM. Needs a sync-point trace first.
   CORRECTION (2026-12-21, code read): the "40%" is all of `ge_run`; only ~22% of the thread can leave the game thread.
   The list walker (~13%: fps60 matrix/bone/UV rewriting per command word, `bone_mesh`, `ge_command` dispatch, SIGNAL/FINISH
   interrupts) must stay synchronous: it rewrites list words as it walks and raises guest interrupts at guest time.
   Movable: renderer `submit` + sink (13.8%), `drop_triangles_outside` (3.5%), vertex decode (5.4%, if the raw vertex bytes
   are copied at walk time and decoded on the worker). Safest form = capture-and-replay: the game thread does every guest-RAM
   read at walk time (list, vertex bytes, texture key/decode) and hands the worker an owned draw record; the worker does
   cull, merge, Vulkan recording, submit and present. No RAM hazard, so no DXC sync-point knowledge and no conflict with the
   fps60 rollback. `submit(call, rt_.memory())` still takes GuestMemory (texture lookup), so it must be split first.
   Sync points that force a drain: block transfers (`set_transfer_sink`, `read_back_framebuffer`), `write_back_frame` at
   flip/present, settings/shutdown. Their per-frame counts are not measured. Ceiling: ~43 ms -> ~33 ms from this alone.
7. fps60 host work (22%): second snapshot in the tick-animation redraw, `hook_h1` copies; ~3-5%; medium risk.
8. Ruled out / low value: uncached vertex memory (1%); GPU vertex decode (`gpu-raw`, no gain, Steam Deck hang risk);
   30 fps fallback (rejected by the user); ADPF alone (clocks already max); more GPU-side tuning (`res1`).
Items 1+2 together plausibly give 10-20%, which would bring ~43 ms to ~35-39 ms per game frame: close to, but possibly
not under, 33 ms. Reaching 60 fps with margin probably needs item 5 or 6 as well.

## 2026-12-21 Yakumo (TeamGDB/Yakumo) Android compared with ours

Read from the public repo (HEAD 1d461e1, 2026-12-18; 35 commits after b61852a, our port base). Yakumo is the MHP3rd
profile of the same framework. Those 35 commits are graphics/UI only (actor shadows, scene filters, HUD): nothing in
Android, threading or the renderer's frame loop that we lack. Our Android platform code and renderer are ports: the same
DecodePool (background texture decode), pipeline cache, frames in flight, pre-rotation and `android_performance.cpp`
(identical but for names). Differences that matter:
- Frame model: Yakumo keeps the game at 30 and makes 45/60/90/120 by renderer-side interpolation (older frame redrawn with
  blended transforms), plus a governor that steps the rate down. We run two logic ticks and an extra draw on a RAM snapshot
  per 30 fps frame, so roughly twice the guest and host CPU per game frame. Yakumo's weak-phone reports (Redmi 12C Mali-G52:
  ~100% at 30; issue #330 Snapdragon 685: 5-20 fps in large fights, open) are at 30 fps and show a CPU limit too.
- ADPF hints are on by default in Yakumo (25 ms target); ours are dormant on purpose (30 fps value).
- Build: Yakumo has no LTO/PGO in its release scripts either (`PSPRECOMP_LTO` OFF); AOT code is separate hidden-visibility
  overlay libraries at -O2 -g0. No build-flag evidence to borrow from it.
- The renderer records and submits on the game thread in Yakumo too; its only worker threads are the texture DecodePool
  and background pipelines. A submit/GE worker would be new, not borrowed. DecodePool already copies a texture out of guest
  memory (TextureSnapshot) and decodes it on workers: the capture step proposed for option 6 exists for textures.
- Neither sets sustained-performance mode, GameMode, thread priority or affinity.
- FOUND IN THE SHARED FRAMEWORK (deps/PSPRecomp/CMakeLists.txt:58-108, OFF by default, not set by our Android build):
  `PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH` (removes the per-store `write_watch_enabled_` test in AOT stores,
  guest_memory.hpp) and `PSPRECOMP_AOT_PRODUCTION_FASTPATHS` (removes counter/observer branches in chained calls,
  runtime.hpp). They touch the game's own code (~15% of the thread) and every guest store. Cost: write-watch diagnostics
  (ALJIBAXC_TRACE_WRITE_*) unavailable in that build; every AOT unit rebuilds. Gain unmeasured. Not checked: that nothing
  non-diagnostic uses write watch (only the include in fps60.cpp was found).
- Not checked: our default present mode on the slow phone (MAILBOX, 3 images measured) against Yakumo's FIFO default.

UPDATE 2026-12-21 (counters, slow phone Stage 0): no block transfers, one forced wait per new frame (the picture copy), so a
render worker would rarely need draining. But the load is ~2900 GE draws per new frame of ~7 vertices each, ~2.5-3 us per
draw all-in. New option 3b: batch consecutive PRIMs with unchanged state in `GeState::draw_primitive` into one DrawCall
(PPSSPP's deferred draws), so decode, cull, the DrawCall's four 64-byte matrices, its `std::vector<Vertex>` and `submit`
bookkeeping run once per batch (the renderer already merges 2439 -> 51 Vulkan draws later). Not measured; a per-draw cost cut of
30-60% would save ~5-10 ms of the ~43 ms per game frame. Lower risk than a worker, and it helps every platform.

READ OF `GeState::draw_primitive` (ge_state.cpp:1242-1438, 2026-12-21). Per GE draw: (1) the reused `call_` (vectors keep
capacity, so no per-draw allocation of vertices/indices) gets ~40 state fields copied, among them LightingState (308 B),
TextureState (92 B) and four 64-byte matrices: the DrawCall is 984 B (x86 sizes), ~2% of a 2.5-3 us draw, so not the lever;
(2) indexed prims: an index-resolve loop with min/max and rebase; (3) `decode_vertices` is called twice (a count-0 probe for
the stride, then the real decode; the probe is layout arithmetic only); (4) bone hook for skinned draws; (5) `drop_triangles_outside`
(PSP-exact, needs depth clipping off); (6) the sink -> trace_tex_draw + `submit` (state compare with the previous draw,
texture lookup, merge into a Vulkan draw). Batching consecutive PRIMs of one setup (A prim leaves VADDR/IADDR to advance, so a
run of prims shares its setup) would run (1),(3),(5)-setup and (6) once per batch. Conflicts to design around: DrawCall's
vertex_address/index_address/primitive_count/command_address/call_return identify "the same draw next frame" (interpolation,
debug picks, trace_tex); skinned draws go through bone_hook_ per draw; strips/fans cannot be joined; each indexed prim is rebased
on its own lowest index; the raw-vertex path points into guest RAM. Realistic gain: per-vertex work stays (decode_run 3.4%,
drop 3.5%, vertex write ~1%); the fixed part is own 2.3% + most of submit's 13.8% + decode setup: ~15% of the thread at most,
50-70% of it saved = ~7-10% (about 3-4.5 ms of 43), i.e. similar to the submit worker, not the 12-23% I wrote above.
`write_back_frame` (vulkan_renderer.cpp:7619) waits for the PREVIOUS frame's fence at every new frame, copies 480x272 out of
the GPU readback buffer and stores it into guest VRAM: the 94 ms/s of "picture copies" is wait + copy + store, not split yet.
The old perf-base log's [render-split]/[stalls] (lists = decode + draw(host, texture, record); present; writeback) is from the
1.01-era build (per-command clock reads) and does not apply; a new -Test perf-base run on the current build gives the split.

## 2026-12-21 Crackling music on Windows (first seen), and a test plan for later
Observed (user, desktop GPU, 1.01 build, WASAPI 44100 Hz / 441-frame buffer, render 2400x1360): while recording a run
(`--record`), the music crackled in the load-save menu; sound effects sounded fine. First time on PC; the same sound as on
Android. Checked so far, read-only:
- The recording's log (`ALJIBAXC_PERF=log`): no `ran dry` events, no `took nothing ... dropped` lines, game frames 0.7-5 ms at
  59.9-60 fps. One stall as the menu opens (a 120-vblank window with 86 flips). So the game fed audio on time and the
  device kept taking it, as far as the host can see.
- A fast replay with `--dump-audio` (the samples before the device): no zero-run dropouts; the music channel (ch2) shows no
  isolated discontinuity, only a few passages with more high-frequency content (9.0 s and 13.9 s into the channel), which the
  scan cannot tell from the music itself. The dump holds samples, not their timing, so late delivery cannot show in it.
- A plain play-through of the same section (no `--record`): no dry events; whether it crackled was not noted.
Open: whether the crackle depends on the device buffer (as on Android) or is in the music decode or the menu.

Tests to do later (each real time, same recording so the game state is identical; the crackle recording is
`stage0_b.rec`). The replay stops at 700 frames, past the load menu; the game exe must be launched with `Start-Process -Wait`
(PowerShell's `&` does not wait for a GUI program). Listen for the crackle in the load menu in each run:
- A, default: `AljibaXC.exe --replay stage0_b.rec --frames 700`
- B, 2048-frame device buffer: the same with the environment variable `SDL_AUDIO_DEVICE_SAMPLE_FRAMES=2048` (SDL reads its
  hints from the environment; the `[sdl] audio driver` log line shows the size used).
- Optional C, another driver: `SDL_AUDIO_DRIVER=directsound`.
- A crackles and B does not: the device buffer is too shallow for the feeding jitter, as on Android, and a floor
  (like `android_audio_min_frames`) would belong on the desktop too. Both crackle: look at the music decode (ATRAC3) and the
  menu. Neither: it needs the recorder or something else in that session.
- Also to try then: `--dump-audio` of the same replay with a low-level scan per ATRAC3 frame (1024 samples), and recording the
  menu with `ALJIBAXC_PERF=log` saved right after (aljibaxc.log is overwritten by every run).

### 2026-12-22 The Windows crackle again: `--record` leaves no audio queued ahead
Seen again in a `--record` run (59.9 fps, about 15 ms of 16.7 idle). This log has `ran dry` lines: 54 on ch2 (music) within
about 4 s, nearly all 7.4-9.3 ms, until the counter's limit of 60 lines, so how long they went on is unknown.
- Cause (code + trace): normal play uses Clock::RealTime, where `Kernel::sleep_audio` keeps 4096 frames (~93 ms) queued.
  `--record` uses the paced Virtual clock, which skips that branch: a blocking output waits exactly its own play time.
- The same recording replayed on Linux (2026-12-20 build, ALJIBAXC_TRACE_AUDIO=1): ch2 gives 2048 samples every 46.4 ms and
  ch1 256 every 5.8 ms, exactly their play times. Nothing is spare, so any host delay is a gap in the sound.
- Not established: why the delay is so often ~8.3 ms; that the 2026-12-21 crackle (also `--record`, no `ran dry` lines; gaps
  up to 3 ms are not logged) is the same. It does not explain Android's crackle.
- Confirmed by ear (user, 2026-12-22, same exe and settings): no crackle without `--record`, crackle again with it.
- Fix (2026-12-22; heard by the user on Windows: the crackle is gone, the music now skips a little while recording; parked): `SdlAudio::set_lead(4096)` with `--record`: silence before
  a channel's first output and again after it runs dry. `queued_frames` then returns -1, so the game's questions about the
  queue are answered by game time, as in a headless replay, not by the device. A queue above 4 leads is dropped. Sound is
  up to ~93 ms late while recording, about as in normal play. Normal play and Android are unchanged (lead 0).

## 2026-12-22 60 fps: Maria's sub-weapons and Item Crashes, the Stage 2' skeleton (reports 019-024)
Read from the reports' pictures and memory dumps and the generated code; no recording of these scenes yet, so nothing below
has been replayed. The label in `before.txt` is one list ahead of the picture: a picture labelled "real" is the EXTRA frame.
- Sub-weapon codes: Maria uses Richter's two bytes (kBase+0x3F5A2C, player +0x405) with codes of her own: 1 Cardinal, 2 Cat,
  3 Turtle, 4 Dragon, 5 Musical Notes, 6 Egg (the pickups' TaskObject +0xA4, report_020). TaskSubWeapon +0x44 seen: 9 the
  Cardinal's Item Crash, 13 the Musical Notes'.
- Musical Notes Item Crash (update 0x11B934, data: ten notes of 0x40 bytes from +0x50, arrived flag +0x8D, state +0x2D0):
  every tick copies each arrived note's place from camera_view_rect. The camera moves in tick 1 only, so the extra frame drew
  them in the real frame's view: 2.1 px off in every extra frame of report_024 = the camera's half step (6.45 units).
  Correction: NOTES_CRASH (scene layer, stage 7).
- Phoenix (update 0x114EE8, actor at data +0x50, state +0x2FD): flying in and out its place follows a timer counted only when
  g_frame_substep is 0. Report_020, rising: about 19 px a real frame, 5.5 of them in the extra frame. Probable cause: an
  earlier move in tick 2 marked the actor as a tick-2 mover for good (PosHistory::tick2_moves), so ACTOR_POS left it.
  Correction: PHOENIX_EXIT. The cause given here was wrong: see "Maria's Phoenix" below.
- Open, need a trace: Maria's body at a throw or attack (reports 019, 021, 023: one extra frame as the arms go from crossed
  to stretched shows a deep lunge neither real frame has; the regular attack does the same, b018 and b044 of report_023);
  Maria drawn too high for one extra frame in the Phoenix crash (report_020 b184); the skeleton's green sword trail carried
  on past the sword after it stopped (report_022 b235-b241, stage 3 area 18).

### 2026-12-22 Maria in Stage 1 (reports 027-029, recording rec-maria-20261222-011310, Linux replays)
Every replay matched the recording's game state. Numbers are from draw captures: an extra frame's place against the middle of
the real frames around it.
- Turtle: TaskSubWeapon +0x44 = 3 thrown (shell actor data +0x50, nine pieces), 11 Item Crash (update 0x11814C; two half shells,
  actors data +0x2C0 and +0x530, nine pieces each; rest distances +0x7A0, distances +0x7E8, shared speed +0x830, state +0x861).
  Each piece is a node with no motion. Every tick, both of them, the game sets the node's own matrix (+0xB0) from its distance
  (never below its rest distance) and, as the pieces fly off, a small random turn. Only the draw after tick 1 updates the
  model-space matrices (+0xF0), which the extra frame then drew: the assembled shell in the frame the crash makes it (v6407);
  pieces guessed half a step past their stop (up to 92 units); half to all of them not moved where DECEL_HOLD or the
  "another object" test refused the guess.
  Correction TURTLE_SHELL (scene layer, every stage): the nodes stay as tick 2 left them and kLibBones is run on the model. After:
  no shell at v6407, 0 units past the stop, no piece unmoved, flying off at most 6.6 units off the middle (was 78).
- Musical Notes: the 2026-12-22 correction was listed for stage 7 only and never ran in Stage 1. Now listed for every stage:
  1.98 px off the middle on average before, 0.02 after (worst 1.23).
- Why every stage: both corrections know their object by the weapon's own code (3, 11 and 13), which only Maria's weapons
  have, and she can use them in any stage. The user saw them work in the listed stages and the fault remain elsewhere
  (2026-12-22). Listed with kAnyStage: five replays (Maria's and four of Richter's) have frame traces identical to before.
  Not yet seen in another stage.
- Skeleton ninja's somersault (report_028, v7613-7650), not changed: its in-between poses come from its own motion and turn half
  way between the real ones (BONE_BODY hardly acts there; at v7645 the arm bones, turning over 130 degrees, do not split evenly). The
  real frames themselves turn unevenly (torso 45, 139, 39 degrees in a row, about changing axes). Open: whether it looks as odd
  at 30 fps or on PPSSPP.
- Real pictures unchanged by the corrections. Forced on in recordings of stages 2, 4, 6, 8, 10 and 11: frame traces identical
  (no Maria there, so this shows only that nothing else is touched).

### 2026-12-22 Maria's Phoenix (Item Crash, report_020; recording rec-maria-phoenix-20261222-094957, Linux replays)
Game stage 7 is the menu's Stage 4'. Six crashes: two in area 65, two on the raft (area 66), two in Stage 1. All replays matched the game state.
Numbers are of the drawn pictures: an extra frame's place against the middle of the real frames around it.
- Flight: the Phoenix never moved in an extra frame, in any crash. ACTOR_POS wrote its half step to the actor's place (+0x90), but
  the re-animation's first call (kActFn39240) takes the place from the base place (+0x10) again. A trace of +0x90 as we wrote it
  showed it right while the picture had not changed: measure the drawn picture. On the raft it was also skipped as moved by
  tick 2 (the raft carries it). PHOENIX_EXIT now writes +0x10 as well. Body, mean: area 65 2.1 -> 1.1 px, raft 4.2 -> 1.4,
  Stage 1 1.6 -> 0.9. Any other re-animated actor that ACTOR_POS moves may have the same fault: not looked at.
- Maria 37 px too high for one picture (b184): the Phoenix takes hold of her in tick 2 (parent, actor +0x48) and the extra frame hung
  her there still in her standing pose. PHOENIX_LIFT: no parent for that picture. 37.4 -> 1.9 px (raft 37.9 -> under 3).
- Not changed: one picture 10 px off as the Phoenix lets go (v4758, v6050, v8242): her place and her pose jump opposite ways.
- Both corrections run in every stage (known by the weapon's code 9). Real pictures unchanged; four recordings of Richter identical.
- The Stage 2' skeleton's sword trail (report_022): three slashes of this recording are clean but for a thin strip below the sword in
  the first extra picture after it stops. The user sees it fixed. Which change did it is not known.

### 2026-12-22 Maria, second round (reports 037-043; recording rec-maria-bugs-20261222-183336, Linux replays)
Game state matched the recording in every replay. "Off" = an extra frame's place against the middle of the real frames around it.
- Dracula cinematic (stage 12 area 101), Maria gone in every extra frame: her draw (0x83394, vtable +0x30 = 0xFF878) sets her X scale
  (object +0x120) to her facing, -1 when the byte +0x400 is 0 unless the byte +0x530 is set; it clears +0x530 at its end (0x83680).
  The cinematic sets +0x530 in tick 1 only, so the extra draw mirrored her about x = 0. PLAYER_MIRROR. Maria is TaskPlayer01, vtable
  0x2ECB8C; player00_object finds Richter only.
- Double jump: the splash's particles (record +0x74 = 0x080000NN, +0x78 = 0x10002000) were passed over by the particle layout test.
  Each group steps every other tick, one in tick 1 and one in tick 2, so they moved in turns. JUMP_SPLASH. Richter's effects use the
  same records (stage 6 area 60): 0.42 -> 0.36 px off there.
- Pause, boss orb, collectible: g_run_timer (0x2EE494) counts each tick the world runs. Stopped in tick 2, everything put half a step on
  went past its stop for one picture. FREEZE_HOLD shows the real frame again. Game phases (0x2EE46C) seen: 2 playing, 3 pause,
  4 cutscene (the timer stands but the actors move: not held), 6 and 10 leaving; 5, 7, 8, 9 around cutscenes.
- Dragon: same fault as the Phoenix's flight (base place +0x10). DRAGON_PATH: 2-4.4 px off -> 0.8 at most, but for the first picture of a
  flight and a turn.
- Skeleton snake (task vtable 0x2EC608, state +0x48, actor +0xF4): lunges in state 8, posed by code in tick 1; tick 2 sets state 9 when it
  has arrived. Its nodes AND the list's bone pass each put it half a step on. SNAKE_STOP stops both for that picture.
- Giant skeleton's whirlwind (stage 2 area 17; model of 48 nodes, drawn one step ahead), three faults: (1) the step-ahead check compared
  places near 0 with a rounding of 1, though they come from numbers of ~4000: 0.0005 off, bones counted as code-posed and, flying
  200-470 units a real frame, held as jumps (over 100); (2) one still bone tripped the jump guard for the whole model; (3) the motion has a
  key per real frame whose parents' turns cancel out at the keys only: between them the still core moved 20-70 units and other bones
  stood at 60-70% of the way. WHIRL_BONES puts each bone's place half way to the next real pose, which the motion gives. 512 points of
  its mesh: up to 84 of ~200 moving points off -> none in the second shot, at most 10 in the first.
- The fish in the giant skeleton's arena (report_039) is drawn the same in the real frames: not a 60 fps fault. See the next section.
- ALJIBAXC_DRAWCAP_SAMPLES=n (1-4096, default 16): points sampled per draw by the draw capture; 512 for a mesh of many bones.

### 2026-12-22 Third round (reports 044-047; recordings rec-maria-fixes and rec-whip-shaft, Linux replays)
- Dragon, choppy again (report_044): DRAGON_PATH switched itself off after a throw, because the thrown actor has the same address each
  time and "tick 2 moves it" was remembered from the throw before. Now judged per throw; the 60-degree shake test skips the jump back to
  Maria. 270 of 289 in-between pictures 0.35-0.65 of the way; the rest are a throw's first picture and turns.
- Shaft's orbs as Maria (report_045): their texture is loaded at 09829480, not 0977AA40, so SHAFT_ORBS did not know them. Over 1 unit off:
  108 of 160 -> 3 (at most 16.6 -> 13.4, one picture at v7156). Nothing in Richter's capture (v17140-17460) uses 09829480.
- Whip hit burst (report_047 b283): record types 20000003, 20000004 and 70000007 (+0x74, low byte = life). At age = life the game draws a
  record once more in the same place, then it is gone; the extra frame at age life-1 had moved it half a step on, so it stepped back.
  In a replay, of 3292 records past age life-1 (all types), 2962 stood still, 330 were reborn, none moved. HIT_BURST holds these three.
  Holding the record was not enough: the mesh pass (MESH) took the sparks, still after a steady flight, for a mesh that lags and carried
  them on itself, so held particles are named to it (g_burst_held). Replays of stages 2 and 4: the last three pictures are identical.

### 2026-12-22 The fish in the golden skeleton's arena (report_039): sine precision
- Two TaskObjects (kind +0xA0 = 0x47, update 0x1353D8) made at x 375 and 262.5 in stage 2 area 17. They swim 750 units, then turn
  0x3DB2B8C3 rad (5 degrees) a tick until int(heading + 0.1) % 180 == 0, the heading read back from the axes at actor +0xA0.
- With the PC's exact sines 36 steps end a hair past 180, read back as -179.99, so int() gives -179: it turns a full 360 and swims on:
  homes 375 -> 1880 by v6000 -> 2635 by v6607, into the arena. Simulated: exact sines 72 steps, a sine two bits shorter 36 (it turns back).
  That the PSP's sine rounds that way is inferred, not measured; PPSSPP was not compared.
- Fix (game_fixes.cpp, `ALJIBAXC_FISH_TURN=0`: off; at 30 and 60 fps): a turning fish is kept 0.02 degrees short of its step. Replay: at
  v6607 the homes are 370 and 257.5, the fish stay within x 208-1190, no fish in the arena pictures looked at; state matched to v7190.
  This changes the game's own state, unlike the 60 fps corrections.

### 2026-12-23 Health bars at 30 fps in 60 fps mode (Linux replays)

- Player: the shown health (status object at *0x08AF2950, +0x138 and +0x13C for the second player) goes towards the real one
  (0x08BF9A28) by 2 a frame, in 0x5AABC, only when g_frame_substep is not 0 (tick 2). Boss: gauge object 0x08BF9A74 (+0 state,
  +8 shown, +12 slide-in offset); 0x5BDA4 lowers +8 by 1 a frame, also in tick 2 only; drawn by 0x5BE1C.
- So the extra frame already had the next real frame's bar and that frame repeated it. Fill height: shown * 128 / 92 pixels.
- HEALTH_BARS (every stage): the player's value is put at the unit in between for the extra draw. The boss moves one unit, so its
  fill sprite (x 462, y 139 - h, texture 248, 128 - h) gets the half unit's height in the extra list. Whole pixels only: where half
  a unit is less than a pixel, one picture repeats.
- The general 2D smoothing also carried a bar 1-2 px past its end for one picture; a fill that has stopped is now left alone.
- Measured: recb v4070-4082, recw v2709-2721 (boss), recw v2773-2795, rec-bridge v2832-2850 (player hit, refill), stage start.

## 2026-12-22 Text language (European BOOT.BIN, read from the code; not run yet)
- game_init (0x29350) reads the PSP system language once (sceUtilityGetSystemParamInt 8): 2 fr, 3 sp, 4 ge, 5 it kept, all
  else 1 English, into g_language (0x2EE464) and g_language2 (0x2EE468, the save dialogs). About 50 places read it, and
  gl_pack.res / opening.res stay loaded in the language they were read in. main passes it on to the extras
  (launcher_set_option); PCE.ELF, PS.ELF and PEKE.ELF hold paths for the same five languages.
- Leaving OPTIONS: state 0x25C fades out, 0x294 asks save_changed (0x2C3CC: save 0x37011C against its copy 0x390BEC), then
  0x295 autosaves, 0x194 / 0x195 title menu. Entering OPTIONS (0x258) copies save -> copy (0x2C3B0); a successful save does
  NOT refresh the copy (only loads copy, the other way), so the copy cannot tell that a save was written.
- BOOT.BIN started with "PSPDRAQ", code: any code but 1 goes on without the logos to state 200, autoload (0x193), title menu.

## 2026-12-22 Uneven letters in our menu labels (measured on every letter of the label textures)
- The disc's label rows are not all on one baseline or at one size. press00: every row but the first a pixel higher in
  German, Italian and Spanish (SALIR's I, TERMINA's N), so dy 1. key_c00 and menu01 draw the same font at slightly
  different sizes (German 9.8 / 9.4 pixels tall, Spanish 9.0 / 9.4): there a shift only moves the fault, so the odd letters
  (ge G N R S J V, it B, sp E N P V Z) are taken from a row that matches the rest. key_c02 (German) and save00 (French,
  Spanish): some rows a pixel off, corrected by dy; render_save_line did not apply dy before.
- native_menu_glyphs.inc is corrected by hand: tools/menu_font/gen_table.py would bring the faults back.
- Checked by rendering all labels of the five languages outside the game with the host's own rules. Not run in the game yet.

## 2026-12-22 Rondo of Blood: fades, room changes, CD (recomp/host/rondo_fixes.cpp)
PCE.ELF is not an emulator: it is the PC Engine program converted to native code (6502 registers at 0x09185E80-82, zero
page $XX at 0x08CF7200+XX), with an ATRAC3 player for the CD. Three faults are in that port, not in the recompilation.
Addresses are EU; the US program has the same code, its data moved: picture and zero page -0x7D80, sound object -0x7DC8,
player variables -0x7DC0 (matched instruction by instruction, not run). Korea runs the US code.
- **Fades.** Sound object 0x09727E78: +0x57C start, +0x580 target, +0x584 length, +0x588 left, +0x58C kind (1 to a level,
  2 out then stop, 3 out then pause). Update 0x089825E8, once per FRAME while the player's state (0x09728FF4) is 0x0F.
  Kind 1 uses start + (1 - left/length) * (target - start), right; kinds 2 and 3 use left/length without the "1 -": the
  volume (0x09728FE8, 0-4096) drops to nearly 0 and climbs to full, then the music pauses or stops. Measured: 113, 227 ... 4096 over 36
  vblanks. Because it ends at full volume, the port never had to restore it after a pause; the fix must. Leaving a stage
  (0x08827C2C) waits 30 vblanks without running the update: no fade at all there.
- **Room changes.** Stage mode ($30 = 5), sub-mode $31: 1 play, 2 leave over an edge, 3 enter ($84 = 0: a cut), 4 death. A cut
  calls "clear the screen" (0x088159E8), which sets 0x096CC134 = 4: FRAME keeps the old picture 4 frames, while the
  palette is already the new room's. Doors that scroll do not call it. A whole section is loaded from the CD at once (0x08824250),
  so the PC Engine's black time is not the disc; that it is the console filling its video memory is an inference.
  Measured in a PC Engine video (30 fps): the first cut of stage 1 is black for 7 pictures, about 14 vblanks (0.23 s). Other
  black screens there last 4 and 6 pictures, or about 4 s; what those are was not looked at.
- **FRAME** (0x08829E5C; US 0x08829C0C): repeats itself, music update included, while 0x096CC13C is not 0 (no code found that
  sets it). 0x096CC104/108 (left/length) drive a black overlay on the game's picture only, alpha (length - left) * 256 / length.
- **CD tracks.** CD_PLAYWAIT (0x08824948) held the PC Engine until the disc played. The port returns while the file opens and
  its first 256 KB load: the prologue was at frame 11 of its script when the music started, now at 0. Paths have the voice
  language in front ("jp/bgm/CD_004.at3", "eng/bgm/CD_004.at3"; the two CD_004 files are identical); short jingles are BGM_*.
  Until 2026-12-22 (first 1.03 packages) only "jp/" was recognised: with English voices the prologue got no loading times and
  jingles were waited for. Seen in a Windows log: no "shot loads" line. Fixed in track_is() after those packages.
- **Prologue against its music** (track CD_004, mode $30 = 0x0A, script frame in $7A/$7B). The PC Engine went black at each of the
  19 cuts to load the next shot from the CD while the music track played on; the port cuts at once and only keeps the old
  picture for 4 frames. Measured in a PC Engine video (30 fps, one recording, so +-2 vblanks) and in ours, both from the music's
  first note; the recordings are the same (first note to a late phrase: 55.86 and 55.87 s). The port is 11 vblanks early at
  the second shot, 154 (2.6 s) at the last one, the Item Crash. The biggest single load is 45 (script frame 2560). With the
  measured loads put back the last shot shows 56.64 s after the first note; the video: 56.62 s. The table is in rondo_fixes.cpp.
  The other scenes: "every cutscene against its music" below.
- To reach a stage headless: `--exec disc0:/PSP_GAME/USRDIR/res/pce/PCE.ELF`, enter a name, start, then ALJIBAXC_POKE
  `V:08CF7281=STAGE,V:08CF7237=1` in the prologue ($37 = 1 leaves a mode).

## 2026-12-23 Rondo of Blood: playing any cutscene (recomp/host/rondo_scenes.cpp)
Mode $30 = 9 plays one of seven scenes, number in 0x089D5F3C, handler 0x08827B24. 0x0882609C(N) sets the number and loads the
scene's data: writing the mode and number alone gives scrambled pictures. In play ($30 = 5, $31 = 1) the game goes there itself:
- $9A bit 1: the rescue that belongs to stage $81: 4 Maria (0), 7 Terah, the nun (1; file SISTR), 9 Iris (2; file TERAH), any other Annette (3).
- $9A bit 2: the ending, credits included, by character $9F: 0 Richter (5), 1 Maria (6).
- $37 = 1 with $81 = 0x8A: Dracula and Annette (4). $37 = 1 in a scene or the prologue leaves it; a stage follows.
The Terah, Iris and Annette scenes differ by character $9F (own data in 0x0882609C, own script): 10 scenes in all, and with the
opening and the prologue 12. These are all the callers of the scene code; $9F is read in those three handlers only.
Debug mode: F5 pause, "Cutscenes"; or ALJIBAXC_RONDO_SCENE=0..9 (numbers below). It changes the stage reached and the character.
Not in the list: the opening (plays at start) and the prologue (new game; already matched to the PC Engine).
Script frame ($7A/$7B) at each cut, for measuring against the PC Engine (the first shot is not listed; EU, headless):
- Richter: 0 Maria rescued: 1056 1584 2176 2400 3696 3784 3912 4224 4624 4832. 1 Terah: 512 896 1952 2784. 2 Iris: 256 1056 1216 1280 1440 2048.
  3 Annette: 368 1056 2112 2480 2864 3344 4032. 4 ending: 384 1056 1424 2304 3072 4560 5232 6064 6256 6656 7600.
- Maria: 5 Terah: 576 944 1904 2776. 6 Iris: 256 1120 1328 1424 1600 2176. 7 Annette: 256 816 1264 1440 1704 2192 2576 2896 3504.
  8 ending: 320 960 1280 2240 2720 4928 5376 6560 7040 7552 8128 8528.
- 9 Dracula and Annette, the same for both: 960 5632 6080 6592 7232.
Richter's rescues play tracks of their own ("MARIA_RES...", "SISTR_RES...", "TERAH_RES...", "..NET_RESQ"); 9 CD_019, 4 CD_020, 8 CD_021.


## 2026-12-23 Rondo of Blood: every cutscene against its music (tables in recomp/host/rondo_fixes.cpp)
Each scene plays one CD track from script frame 0; the last frame listed above is its end, not a load. Iris's cuts do not "clear the
screen", so the trigger is the script frame itself. Without the loads the port is early by the last shot (vblanks; from the cuts alone):
Richter: Maria 47, Terah 19, Iris 22, Annette 30, ending 66. Maria: Terah 17, Iris 32, Annette 38, ending 93. Dracula and Annette 23.
- **Cuts**: youtube 1vs8aP5lV18 (PC Engine longplay, English fan dub), 30 fps, so +-2 vblanks; black starts exactly on the script frame.
  load = time between two black starts - script frames between them, summed from the scene's start so that rounding does not add up.
  The dub does not move the cuts: prologue and first cuts agree with Japanese videos.
- **Music start**: the dub does move the music (14 to 38 vblanks later), so it was taken from Japanese videos: 6-iFAltQbMQ (7 scenes),
  ettNWbL_Sxo (Richter: Terah, Iris), 7g0mZbY_HsM (three as a check: within 2 vblanks). Loudness curves matched, correlation 0.95-0.99.
  The port's first shot was early against the music by: Maria 15, Iris 3, Annette 2, Dracula and Annette 5, endings 3 and 2.
  In Terah's scenes it was 14 late, for both characters: the PC Engine track has a longer lead-in. Those loads count against it.
  Maria's Annette rescue: no Japanese footage measured; Richter's value is used (the other two pairs agree with each other).
- **Checked** (EU, headless, Linux): all cuts of the ten scenes trigger once, none at a scene's end; music start within 2.5 vblanks of the
  PC Engine (Terah: the 14 above, made up by her last shot); in Iris's scene no picture of the next shot shows before the black
  (every frame looked at, two cuts); the prologue's cuts at the same vblanks as before; off switch.
- Measuring sound in a page: a hidden page can drop audio blocks; accept a take only if the audio and video clocks advance equally.

## 2026-12-23 BOSS RUSH for two: how the ad hoc mode works (European BOOT.BIN)

Offsets in BOOT.BIN (+0x08804000). Used by recomp/host/local_coop.cpp.
- Globals: 0x2EE474 two-player session, 0x2EE470 session kind (1 rush), 0x2EE494 run timer, 0x486EE0 is host, 0x2EF624 / 0x2EF628 first
  (local) and second (partner) player, 0x2EF47C camera target (first player +0x30, set in Player_init 0x82720 only), 0x3F5A28 health[2],
  0x3F5A2A hearts[2], 0x3F5A2C sub-weapon (one, the local player's), 0x486EFC local and 0x486F48 partner character (0 Richter, 1 Maria).
- Player +0x466 "is local". With 0, Player_update (0x82994) reads no pad and runs no state machine: messages move the player. Stats are
  indexed by !local, some code uses index 0 outright. Pick-ups (0x848CC) give hearts and score to a local player only. A local
  player's update also counts the run timer: two of them would run it at double speed.
- Every enemy runs on the host and goes for the nearer player (0x695C4).
- Lobby, TaskNet (update 0xD5DA0; state +0x30, cursor +0x38, confirmed +0x40, partner's cursor +0x74 and confirmation +0x78): 0x14 menu
  (0 alone, 1 host, 2 join, 3 leave), 0x15 yes/no, 0x16 network dialog, 0x1E/0x28 matching, 0x17 on to the course (0x64), 0x6E-0x74 characters.
- Messages: net_recv_word (0xD5610) looks through the last packet at 0x488030, length at 0x2C8320, from +0x1C: {type, payload}. 3 cursor,
  4 confirmed, 5 ready, 6 ticks at the exit, 9 run timer; 10 and up move the partner and the enemies. The packet pump (0xD4D84, end
  of each game frame) with a PDP id of 0 (0x487028) only clears the buffers. Blocks go over PTP: 0xD5854 send, 0xD599C receive.
- TaskGame: +0x118 / +0x11C own and partner's exit counters (leaves at 300, or when both count); either health at 0 ends the rush.
- Found by running it: (1) stages place the first player only; the second stays at 0, 0 under the floor until told. (2) A weapon keeps "owner
  is local" from its creation (+0x44, 0xAF1A8) and marks its hits with bit 29 if not; enemies skip those in a two-player session (0x750E4), so
  +0x466 must be 1 before the weapon exists (set at the end of Player_init 0x82720). (3) An item always hands itself to 0x2EF624 (0x1D2390).
- Course order: bytes at 0x486F14 (areas 105-129 odd, 255 ends); area + 1 is the boss room. Boss health: byte 0x3F5A3D.
- Checked, Windows, EU, 60 fps, scripted `--press` / `--press2`: lobby, both ways round; player 2 walks, jumps, ducks, attacks, breaks candles, gets
  their own hearts, takes damage; whip hits on the werewolf take 8 from either player (none from player 2 before the fix); run timer 60 a second; boss
  killed, portal, next boss, STAGE CLEAR; player 2's death gives GAME OVER; RETRY, END, then a rush for one is normal. Boss rooms 106, 108, 110
  and 112 were entered. 30 fps: moves and hits. Without the variable the HOST entry asks about ad hoc mode as before.
- Labels and names (2026-12-24): the lobby's words are the picture boss01 of net.res (512x256, rows of 14; row 2 is HOST at x 0-170 and its
  description at 170-392, Spanish on into row 3). STAND ALONE's plate uses the same HOST. The partner's name: 0x486F3A, a byte a letter, length at
  0x486F44; own name 2C948 / 2C970 (save slot). Drawn by 0xBB124: cell n of menu04, 18 cells of 14 a row: 0-25 A-Z, 26 !, 36-45 the digits.
- START in a stage: the box is drawn by 0xBB82C (fade 0x486614, which question 0x486618); "END ad hoc mode?" is row 17 (y 238) of boss01,
  x 0-170. The refusal sound is id 3 of the bank at 0x2C8398 (0x7E0F4), as for a locked course (0xD7604); CLIENT plays it, and the recorded
  sound is the same sample for sample.
- Checked with ALJIBAXC_VIRTUAL_PADS (SDL's virtual gamepads, so the real device code runs; --press goes around it): the second of three pads
  chose COOP and stayed player 1, the third joined after player 1 confirmed, was unplugged, the first took over; the keyboard joined, left, a pad
  took its place; player 1's pad unplugged, another took over; labels in five languages; one player, with and without the variable.

## Symphony of the Night: the wait for each frame (2026-12-23)

- `dra.bin` 0x090F5520 loops on `sceKernelDelayThread(1)` (return address 0x090F5540) until the word 0x091CE1E8 is 0; its vblank interrupt handler
  clears it. `DVDUMD_CTRL` (PS.ELF 0x089123A4) is `for (;;) sceKernelDelayThread(100)` and does nothing else. The main game has neither.
- PPSSPP makes any delay under 200 us 210 us (sceKernelThread.cpp `__KernelDelayThreadUs`). 210 us naps would still be ~80 a vblank and mostly
  spun here, so `Kernel::nap` recognises the two loops by their instructions and waits once: until the word is 0, or the next vblank.
- Both loops are in the USA and Korea files in the same shape (searched in PS.ELF and dra.bin), so no addresses are needed. Only EU was run.
- Checked, Linux, EU, start to the prologue, NAPS=0 against the fix: 1441 frames in a row, every picture of one is in the other, identical, in order; loads end
  1-10 frames apart, because in `--fast` the old naps also moved game time (20,000 dispatches = 450 us). NAPS=0 twice: identical.

## 2026-12-24 Saves: written whole, five copies, a damaged one replaced (save_store.cpp)

- Before: DRACULA.BIN and PARAM.SFO were truncated and rewritten in place; errors at close, of PARAM.SFO and of the folder were not seen, so the
  game could be told "saved"; an empty file loaded as a success. One save is shared by the main game, Rondo and Symphony.
- Now: both files are written as `*.new`, flushed (fsync/_commit), then renamed, PARAM.SFO first. Stopped between the two renames, the data is the
  previous save, whole, and PARAM.SFO is put right at the next load or save. Failure: 0x80110385 to the game, old save untouched.
- Copies: `save-backups/auto/<number> <time>/<folder>`, five per save folder, only when the game's data differs; with `--ms`, inside that folder.
- Damaged = the hash does not match AND the file is shorter than a decrypted save, or has the full size with a 512-byte sector of zeros (encrypted data has
  none). A hash mismatch alone is not enough: PC tools leave the old PARAM.SFO behind. Needs a good copy; the damaged save goes to
  `save-backups/<time> damaged`. Damage that leaves random bytes, or bad values the game itself saved, is not found.
- Checked with recomp/tools/save_store_test.cpp (MSVC; GCC in the sniper SDK with ASan and UBSan): 24 and 25 checks, and the program killed at random
  while saving, 361 and 388 times: save and copies whole each time. A kill is not a power cut: that case rests on the flush. Cost on the PC: about 30 ms a save.
  In the game (user, Windows, EU): saved in all three games, three new copies; save emptied by hand, the next start put copy 4 back and loaded it.

## 2026-12-25 Symphony of the Night: the title screen's door sound, twice on the PSP
User: the PS1 version plays the heavy door once; the PSP one on START and again on START GAME / QUIT. Overlay sel, title routine 0x09240B58 (US 0x091D2B50),
state at 0x091FC440 (US 0x09190D38), table 0x092859A0: state 2 waits for START, plays 0x63D (return 0x09241654, US 0x091D33E8) and goes on; state 7 is START GAME / QUIT,
plays 0x63D and sets state 6. State 4 (a list of numbers) plays it too. PlaySfx is dra's 0x09142FC8 (US 0x0911E960), called through the pointer at 0x091CF7A0 (US 0x09164098).
Fix: sotn_overlays.cpp leaves out state 2's call; hook only while sel is loaded. Korea's dra and sel are the USA's, byte for byte. ALJIBAXC_SOTN_DOOR_TWICE=1: as before. User, Windows: one door sound. US, Korea, Linux, Android not tried.

## 2026-12-24 Symphony of the Night: the developers' debug menu
TCRF: opened with R3 of a DualShock 3 on a PSP Go; L3 is a no-clip mode (its code not looked for). In PS.ELF the per-frame routine 0x089197C8 calls
0x0891FC64, then the menu 0x0891F2B0 (US 0x0891CA7C), which tests bit 0x4 of the held buttons (0x08919BA8, the low 16 bits of the pad's
word at 0x08B41F44). No other flag guards it. It has its own loop: up / down over 12 rows, left / right change a row, Cross closes it.
The host sends R3 as 0x4 to PS.ELF only, in debug mode only, and not while L3 is held (both = bug report): platform_sdl.cpp, main.cpp.
User, Windows, EU: R3 opens it, but only its black box showed (x 304, 176x112, a GE rectangle, 0x0891EFD8). Cause: its text goes through
DebugPrint 0x08903F0C, a queue that 0x089040F4 writes into the framebuffer with the CPU after the GE is done; the Vulkan renderer shows its own
picture and never sees those pixels. Fix (sotn_options.cpp, debug mode only): the text is kept at DebugPrint and drawn as GE rectangles at the start of
0x08932228 (US 0x0892D610), the last routine that adds to the frame's list; font 0x0893B2F0. Text printed after that (the GpuEmuInfo line) is
drawn one frame later. User, Windows, EU, 2026-12-24: the text shows and the functions work. US addresses matched by reading its code.

## 2026-12 What sets character draws apart from scenery (GitHub issue 9, Adreno 630)

102 GE dumps (build/captures/report_*/gedump_1 and _2, EU), lit draws that write depth: 52,765 skinned, 246,449 not.
- Same in both: depth test GREATER, blending (all but 112 skinned draws), culling, material update 7, no stencil, no fog, CLUT textures.
- Light 0 on: 91 % of the skinned draws, 0.2 % of the others. Skinned draws also have normals, mostly no vertex colour, and mostly
  an alpha test of > 127 or > 150 where scenery has > 0. Skinning itself is done on the CPU (GPU decode is off by default).
- No draw uses LESS or LEQUAL, so PPSSPP's Adreno 6xx workaround (pull request 23146: gl_FragDepth for discarding LESS draws) cannot
  apply here and was not ported.
- PPSSPP's UNIFORM_INDEXING_BROKEN (Adreno 5xx, seen on a 506) is wrong lighting from a loop over the lights, not missing models:
  similar code, another GPU and another symptom. Not confirmed on a 630.
- 2026-12-24, the reporter's screenshot with the unrolled loop: Richter's whip trail (green), rain, ground and HUD are drawn, Richter is not. So the
  game runs him and unskinned effects arrive. Left, read in the code: the lit colour (its alpha comes only from the lighting blocks), the alpha
  test above 127, depth, culling. Not the GPU vertex decode: off unless ALJIBAXC_GPU_DECODE=1. Driver version unknown, no log yet.
- 2026-12-25, the graphics test on the phone (8 variants of the lit or skinned draws, 1.03): no lighting, no alpha test, plain triangles without
  culling change nothing; without the depth test everything is there, unsorted. The missing part is not only characters: trees, mist, bushes and
  rain too. What is drawn first at a pixel stays, all later nearer draws fail GREATER.
- The game draws all its 3D with a reversed depth range (viewport z 65535..-1, eight dumps, every 3D draw), so minDepth 1 and maxDepth 0, and we enable
  depthClamp. A driver that clamps with minDepth as the lower bound gives every pixel depth 1: the first draw passes against the cleared 0,
  the rest fail. Same symptom and explanation, Adreno 650 driver 512.502: github.com/YuutaTsubasa/Free-Riders-Recompiled/pull/351 (clips instead
  of clamping on Qualcomm; a newer driver on an Adreno 740 is fine). Fits all 8 results; not proven on the 630 until a fix is tried there. No log yet.
- Fix that keeps the clamp: a normal range (minDepth <= maxDepth) with the transform's z row negated, also in the blended-frame replay.
  Written 2026-12-25 (vulkan_renderer.cpp, depth_flip): on for vendor 0x5143 (Qualcomm), ALJIBAXC_DEPTH_FLIP=0/1 forces it, log line
  "[render] reversed depth ranges flipped". Float model, 300,000 points: depths differ by at most 9e-8, no order changed, and a clamp with the
  suspected fault no longer changes any. Looks right on the user's own devices (2026-12-25), which never had the bug, and it fixes the 630.
  The unrolled light loop (5ffa03b) had no part in it: the shader is 1.03's again.
