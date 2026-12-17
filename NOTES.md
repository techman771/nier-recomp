# NieR (Xbox 360) static recompilation notes

`Nier/` is the untouched extracted game. Treat it as read-only, and never commit or
redistribute it or anything generated from it (recompiled sources contain the game's code).

## default.xex

| Field | Value |
| --- | --- |
| Title ID | `0x535107E8` |
| Media ID | `0x507D2720` |
| Original PE name | `nier.exe` |
| Load address | `0x82000000` |
| Entry point | `0x8255CEA0` |
| Image size | `0x4090000` |
| Stack size | `0x40000` |
| TLS slots | 64 |
| Encryption | AES (normal) |
| Compression | basic |
| XDK | 2.0.9328 |
| Imports | `xam.xex` (88 records), `xboxkrnl.exe` (284 records) |

Static libraries: XAUDIO2, XAPOBA, XMCORE, XAPILIB, D3D9, XGRAPHC, XBOXKRNL, LIBCPMT,
XONLINE, XMP, D3DX9.

No title update (`.xexp`) is present. `$SystemUpdate/` is a console dashboard update and is
not needed for the port.

## Data

- `media/layer1.cpk` (3.0 GB), `media/layer2.cpk` (1.4 GB): CRI archives
- `media/movie/*.sfd`: 4 CRI Sofdec movies (1.6 GB)

## Toolchain

Everything comes from Visual Studio 2026 Community. Dot-source `tools/devshell.ps1` to get it on PATH.

`tools/xexinfo.py <xex>` dumps the XEX header (read-only).

## Recompiler setup

XenonRecomp is at `tools/XenonRecomp` (commit `ddd128b`), built into `tools/build`.

To regenerate everything, from a shell with `devshell.ps1` loaded:

    tools/make_config.ps1
    tools/build/XenonRecomp/XenonRecomp.exe recomp/config/nier.toml tools/XenonRecomp/XenonUtils/ppc_context.h

`recomp/config/nier.base.toml` is hand-written. `nier.toml`, `nier_switch_tables.toml` and
`nier_functions.snippet.toml` are generated; don't edit them.

### Do not use XenonAnalyse on this game

It matches `lis, addi, rlwinm, lwzx`, but this compiler emits `lis, rlwinm, addi, lwzx`, so it
finds 1 bogus table. `tools/xenonscan/jumptables.cpp` replaces it. Other things it handles:

- Jump tables are inline in `.text`, directly after the `bctr`.
- 43 leaf functions containing tables have no `.pdata` entry, so they get explicit bounds.
- The index register is sometimes a copy of the compared register.
- The default branch sometimes uses `ble +8; b default`.

### Confirmed addresses

| Function | Address |
| --- | --- |
| `longjmp` | `0x825D5AC0` |
| `setjmp` | `0x825D5DE0` |
| `RtlUnwind` thunk | `0x82625C14` |

The eight save/restore helpers are in `nier.base.toml`.

## Status

The recompile runs clean: 22,354 functions, 248 of 248 jump tables, 0 label errors, 0 missing
tables, 0 unrecognized instructions. All generated C++ compiles (`tools/compile_ppc.ps1`, `/Od`,
warnings suppressed). Nothing has been linked or run, because the Windows runtime doesn't exist yet.

### Local XenonRecomp changes

`tools/xenonrecomp-nier.patch` holds them, against upstream commit `ddd128b`. It adds 29 opcodes
and `simde_mm_cmpgt_epu32`. The recompiler emits only a comment for opcodes it doesn't know, so
**always check `recomp/recomp.log` for `Unrecognized instruction` after a recompile.**

`tools/xenonscan/opcode_tests` runs the emitted C++ for each added opcode against expected values
from the PowerPC architecture. `gen.py` extracts real instances from `recomp/out`, so rerun it
after a recompile. The harness caught all three bugs deliberately injected to test it.

These tests cover the added opcodes only. The opcodes XenonRecomp already implemented have not
been re-verified for this game. The existing `bdnzf` assumes the `eq` bit, which holds for every
use in NieR but would need fixing for another title.

### Exception handler data (fixed)

Functions with an exception handler have 8 bytes of data just before them (handler address, then
handler data). XenonRecomp decoded those as code, creating ghost functions that ran into the real
one, and its scan then resumed mid-function and created more. Their branches had no valid target,
which produced 51 `// ERROR` markers, where the recompiler emits no branch at all.

`jumptables.exe` now reads the handlers from the `.pdata` exception flag and writes them to
`invalid_instructions`. The flag is also set on three register-restore helpers (`0x825D17F0`,
`0x825D224C`, `0x825D2538`) where the preceding words are code, so only words that are valid code
addresses count as handlers.

**After every recompile, run the audit.** It fails on any `// ERROR` marker or ghost function:

    python -I tools/xenonscan/check_functions.py recomp/out tools/build/xenonscan/dis.exe Nier/default.xex tools/build/xenonscan

Current result: 22,021 functions, 0 markers, 0 ghosts. 28 symbols start inside a `.pdata` function;
all are genuine `bl` targets, called once from their parent.

`recomp/ppc` is stale output from before this fix and can be deleted. Output now goes to `recomp/out`.

### Hard traps (fixed)

XenonRecomp also emits `__builtin_debugtrap()` for some variants it doesn't implement. NieR had 5:
`vcmpbfp128`, `blrl`, `vpkd3d128` type 3 (float16_2) and `vupkd3d128` type 4 (4 shorts).
`tools/recompile.ps1` reports the trap count, which must stay 0. The two pack variants were
derived from neighbouring cases, call sites and memory of the XDK's pack types, not from a spec.

## Runtime

`recomp/runtime` plus the generated code link to `recomp/build/nier.exe`.

    . tools/devshell.ps1
    tools/recompile.ps1                       # only after changing XenonRecomp or the config
    tools/compile_ppc.ps1                     # builds nier.exe (add -Opt /O2 for speed)
    tools/run_boot.ps1 -Seconds 40 -DumpAfter 25

Output goes to `recomp/boot.log`. `-DumpAfter N` prints every guest thread's call stack after N
seconds and exits. `-Trace` logs every import call. Crashes print the guest function, registers,
recent imports and call stack.

Imports are defined with `GUEST_IMPORT(Name)`. `tools/gen_stubs.py` generates a logging stub
returning 0 for the rest (`stubs.gen.cpp`). Currently 117 implemented, 63 stubbed.

Layout: 4GB guest space committed flat; heap `0x20000000`, virtual `0x40000000`, physical
`0xA6100000`; the indirect call table sits at `0x86090000`, right after the image. Physical
addresses in `0x02000000-0x06100000` belong to the image, which is why physical memory starts
above them (`PhysicalToGuest`). Files are
read-only and resolved under `Nier/`; writes are refused. Each guest thread is a host thread.

### Status

Runs for over 4 minutes with no crash at 60 frames per second (15,523 frames, unoptimized build) and
shows the title movie in a window. `TITLE_NIER_ALL.SFD` plays to the end (about 3 minutes), then
about 33 seconds pass with no movie source, then the game reopens the movie. That gap is presumably
the title screen, but it can't be confirmed because only movies have a picture so far.

`run_boot.ps1 -SaveFrames 2400,3600` writes `recomp/frames/f<N>.ppm`, and `tools/ppm2png.py` converts
them for inspection. Always look at the output: frame counts stayed healthy while the image was black.

### Window and movies (`present.cpp`, `gpu.cpp`)

`renderer_d3d12.cpp` presents with vsync on its own thread, taking the newest submitted frame. Movies
are detected as a quad list over three 8-bit linear textures (Y in slot 0, half-size U and V in slots 1
and 2) and converted with BT.601 limited-range constants in a pixel shader. That detection is a shortcut
that real shader translation will replace. Everything else presents black. `SET_CONSTANT` and related
packets now fill the register file, so fetch constants are available to the renderer. Saved frames are
read back from the swap chain, so they show exactly what the GPU produced. `NIER_D3D_DEBUG=1` enables
the D3D12 debug layer.

### Audio timing (`audio.cpp`)

Movies stall unless the render callback runs. The callback's parameter is the **address** of the
argument, because it starts with `lwz r3,0(r3)`. Output is WASAPI stereo float 48 kHz, and the device's
consumption decides when the next 256-sample block is requested (about 43ms queued), falling back to
a timer with no device. Frames arrive as six planes of 256 big-endian floats (FL, FR, FC, LFE, BL, BR),
downmixed to stereo. The thread dump prints RMS, peaks and a smoothness figure for checking the signal.

### Input (`input.cpp`)

XInput pads map directly. The keyboard acts as player one's pad while the window has focus:
WASD left stick, IJKL right stick, arrows d-pad, Space A, Left Shift B, E X, R Y, Q LB, F RB, Z LT,
C RT, V L3, B R3, Enter Start, Tab Back.

`run_boot.ps1 -AutoPress 2000:10,3200:1000` presses hex button masks at frame numbers, for 12 frames.
Pressing Start at frame 2000 ended the title movie, and draws per frame rose. Confirmed by hand on
real hardware: movie sound is audible and live input skips the movie.

### Menus (stage 2)

The title screen, storage prompts and main menu render through the real pipeline and match reference
footage of the original. Flow: `gpu.cpp` captures each draw (vertices, constants, decoded textures) and
each resolve into a `RendererFrame`; `xenos_shader.cpp` translates microcode to HLSL; `renderer_d3d12.cpp`
executes them. `tools/xenos_dis.py` disassembles the `.bin` files in `recomp/shaders`, where the
generated `.hlsl` is also written.

Xenos facts confirmed here: ALU source swizzles are offsets from identity, but fetch source swizzles
are absolute. A tiled surface with a dimension of 16 or less and the packed-mips flag (fetch constant
dword 5, bit 11) starts at a 16-texel offset inside its tile; missing this made the copyright text
vanish. Resolves with the swap bit change which channel each guest component reads, but scanout does not.

Known shortcuts, all to revisit for 3D: depth is ignored and depth-only passes are skipped; indexed
draws and point lists are skipped; render target heights are assumed 16:9; only color resolves and
one sampler address mode (clamp) exist; only base mip levels are decoded; the translator rejects
loops, jumps, predicates and relative addressing. It logs a reason whenever it declines a shader.
Rect lists use a geometry shader, which MoltenVK won't have. Decoded textures are never evicted.

### Gameplay rendering (stage 3, in progress)

New Game now reaches the prologue (`C_TOKYO_FIELD_01`) and renders 3D: indexed draws with primitive
restart, depth/stencil targets, depth-only passes, predicates and kills in the translator, packed vertex
formats, the address register, pixel depth export, and cube maps (the `CUBE` instruction, cube
fetches, six-face textures as `TextureCube`; used by the character materials). The opening
credits, the snow-sky shot and the Grimoire scene ("Take it and save your daughter...") play through.
Only 24 draws a run are skipped (primitive type 1). The scene looks like the game: textured ruined
buildings, fences, snow, fog and light shafts. Characters render with plausible
materials. The cinematic letterbox bars are translucent in the real game too (checked against a
reference video of the Xbox version, https://www.youtube.com/watch?v=7UjhobXbIU0, 0:00-5:00).

16-bit vertex formats (`k_16_16`, `k_16_16_16_16` and their float versions) take component x from
the low half of each 32-bit word and y from the high half (Xenia: offsets 0, 16). The translator had
them the other way round, which swapped every 16-bit attribute pair: texture coordinates came out as
(v, u), so textures were smeared into stripes, and much of the store's geometry was garbled.

Packed 10/11-bit vertex formats: names list fields from the most significant bit (Xenia):
`k_10_11_11` (16) is x 11 bits at bit 0, y 11 at 11, z 10 at 22; `k_11_11_10` (17) is x 10 at 0,
y 11 at 10, z 11 at 21. The translator had the two swapped, which scrambled every character's
normals (format 16): faces under Nier's hood rendered black, cloth looked glossy, Yonah was lit
wrongly. Fixed; the user confirmed Nier and Yonah now match the reference video.

Textures are made readable for every shader stage (`kShaderRead` in `renderer_d3d12.cpp`), not just
pixel shaders: the bone texture is read by vertex shaders, and with the pixel-shader state alone a
vertex shader may read it before the upload into it has finished.

Fixed: `memset` (`sub_825D3D90`) was cut short by XenonRecomp. Its byte tail is
`stb; bdzlr; stb r4,1(r6); bdzlr; stb r4,2(r6); blr`, and the recompiler ended the function at the
first `bdzlr`, splitting the rest into unreachable fragments, so sets leaving two or three tail bytes
stopped one or two bytes short. Nier's skeleton update (`sub_8218BF70`) fills a 95-byte "needs
parent" mask with `memset(mask, 1, 95)`; the last two entries stayed unset, so bones 92 and 93 skipped
the hierarchy pass (`sub_821898F0` / `sub_82189840`: world = parent x local, parents resolved
recursively) and stayed in local space. Vertices weighted to them landed near the world origin: a
black beam from Nier's chest across the screen in the Grimoire scene, and a split pipe. The true
bounds are now in `recomp/config/nier_functions.manual.toml` (merged by `make_config.ps1`), and
`tools/find_fallthrough.py recomp/out` lists recompiled functions whose last instruction can fall
through (now only calls to functions that never return, and one data word).
How it was found: dumped draw data (`NIER_DUMP_DRAW`) skinned on the CPU reproduced the beam, so
the bone matrices were wrong; write watches (`NIER_WATCH_WRITE`) and a memory scan (`NIER_SCAN`)
followed the matrices back through the copies to the hierarchy pass, and a hardware breakpoint
(`NIER_BREAK`) on `sub_821898F0` showed the mask's last two bytes unset.
Texture address modes: every texture used to be sampled with clamp addressing, so tiling textures
(floors, shelves, walls, building facades, with coordinates far outside 0-1) smeared their edge
texels into stripes; only textures used within 0-1 (product labels) looked right. The fetch
constant's clamp modes (dword 0 bits 10-12 for x, 13-15 for y) now pick the sampler, mapped as Xenia
does: repeat -> wrap, mirrored repeat -> mirror, clamp to edge / halfway -> clamp, the mirror-clamps ->
mirror once, clamp to border -> border. The renderer has 50 samplers (point/linear x 5 x 5 address
modes) in a sampler descriptor table (root parameter 4; static samplers can't back an indexed
array); the shader samples `samplers[samplerIndex[slot]]`. Border colour is transparent black for
now (the fetch constant's border colour is not read yet). Found with `NIER_DUMP_TEX=<base>[,...]`,
which writes a decoded texture to `recomp/captures/` (`tools/tex2png.py` converts it), plus
per-triangle texture-coordinate checks of dumped draws.

Character materials (Nier's shader `C67CA1BB...`): t7 colour atlas (BC1), t8 normal map (CTX1), t9 BC3
material parameters (all four channels feed the lighting), t1 a 64x64 `k_16_16_16_16_EXPAND` cube
that is the main (ambient) lighting, not a reflection: zeroing it leaves only the head visible. The
cube's data is float16 (values cluster at 0x3C00 = 1.0, range 0.04-15.6), as Xenia uploads EXPAND
formats; its sign modes (two's complement on every channel) are ignored for float formats, as in
Xenia. With the texture coordinate and address mode fixes, close-ups match the reference video.
`NIER_SHADER_PATCH=<hash>|<find>|<replace>[;;...]` edits a translated shader's HLSL before compiling
(e.g. zero a term to see what it contributes); the log lists each texture format's component swizzle.

An intermittent crash was seen once, right after New Game (the log's last line was the open of
`STAGE_SELECT.INI`): the main thread in the game's initialisation (`sub_825A5FE8` <- `sub_825A5858` <-
`sub_825A7B60`, linked-list updates) wrote guest address 0x10, a null pointer plus 16. It did not recur
in 12 boots and 5 New Game runs, so it is probably a rare thread-timing race in the kernel emulation.
Not fixed; the crash handler logs the host and guest stacks if it happens again.

Mipmaps follow Xenia's `GetGuestTextureLayout`: levels 1 and up start at the fetch constant's mip
address (dword 5); each level's pitch and height come from the power-of-two base size shifted down
and padded to 32x32-block tiles, and each level (all six faces for a cube) is padded to 4 KB. From
the packed level (shorter side 16 texels or less) on, the remaining levels share that level's tile at
`GetPackedMipOffset` positions; when the base itself is packed, all mips share one tile at the mip
address. The max level is dword 4 bits 6-9; mip filter "base map" (dword 3 bits 23-24 = 2) binds
the base only. The set-LOD fetch (opcode 24) stores a level that fetches with "use register LOD"
(dword 1 bit 29) sample with `SampleLevel`; the character shaders use it to blur reflections on
rough surfaces, and without it they looked like chrome.

Scalar ALU ops read source 3 with Xenia's component rule: one-operand ops use swizzle component 3,
two-operand ops use component 3 then component 0. The translator used components 0 and 1, which only
works for replicated swizzles; it broke the character lighting (dark bodies with chrome-like edges)
and shifted the city's colours. The game runs slower than real time in the character scenes (about 40 fps).

Characters are skinned in the vertex shader from a bone texture (fetch constant 16, format 38,
1024x1, 1D). Vertex shaders sample with `SampleLevel` at level 0; 1D textures are bound as one-row
2D textures. Texture bindings cover all 32 fetch constants, in register space 1 (space 0 `t16` is
the vertex buffer).

Texture formats decoded: 2 (R8), 6 (RGBA8), 18-20 (BC1-3), 29 (`k_16_16_16_16_EXPAND`, uploaded as
half floats like Xenia), 31/32 (16-bit float), 36-38 (32-bit float), 60 (`k_CTX1`, decoded on the
CPU to (x, y, y, y) following Xenia's `texture_load_ctx1`), and 22 when it is a depth resolve.
Texture sign modes (fetch constant dword 0 bits 2-9) are applied after sampling: two's complement
for 8-bit data, biased (2x-1), and gamma (Xenia's piecewise-linear curve). The game's colour maps
(formats 18 and 20) use gamma. Host textures are keyed by address and shape and re-uploaded when the
contents change; keying by contents created a new texture every frame for the bone matrices.

Scalar "constant" ops (opcodes 42-47: MULsc/ADDsc/SUBsc with a constant and a register) take the
constant from source 3's register with swizzle component 3, and a temporary whose index is
`opcode bit 0 | src3_sel << 1 | swizzle bits 2-5`, with swizzle component 0 (Xenia
`scalar_const_reg_op_src_temp_reg`). Getting the bit order and components wrong made every scene
vertex shader compute the fog factor from the wrong register, so all surfaces came out as flat fog
colour.

Physical memory windows: on the console, 0xA0000000 and 0xC0000000 show the same physical memory.
D3D writes vertex shader microcode through one and copies it into command buffers through the other,
so with separate memory every game vertex shader arrived as zeros except the fetch instructions D3D
patches in (they "translated" into shaders that drew nothing; roughly 43,000 draws a run were lost).
`memory.cpp` now maps one 512 MB section at both addresses inside the 4 GB reservation (placeholders:
`VirtualAlloc2` / `MapViewOfFile3`, Windows 10 1803+). The 0xE0000000 window is offset by 4 KB on the
console, which 64 KB mapping granularity can't express, so it is still separate. Linux and macOS
will need the same arrangement with `memfd_create` / `shm_open` and `mmap`.

Depth resolves (copy source 4) draw the depth buffer into an R32_FLOAT texture, which shaders sample as
format 22 (`k_24_8`) with the depth in every channel, as Xenia does. Depth buffers are created
`R24G8_TYPELESS` so they can be read. The shadow map pass and the scene depth (`07A7D000`,
`072E2000`, `14D55000` in the prologue) are real now.

Auto-exposure and resolve write-back: the scene is rendered in HDR (RGBM) and the game measures its
brightness by resolving each downsampling step into the next mip level of one texture (`07184000`
512x512, levels at `07284000`, `072C4000` ... `072DC000`, then `0767A000`), sampling the levels with
set-LOD. The CPU then reads the result to set the exposure constant (`c0`) of the next frames.
Gameplay (not the cutscenes, which use fixed exposure) turned white because resolves only existed as
host textures. Now:
- a texture whose base is a resolved surface gets its mip levels from the resolved surfaces at the
  level addresses, combined into one mipmapped host texture and recopied when a level is rewritten;
- resolves of 64x64 texels or less are read back after the frame's GPU work and written into guest
  memory as the copy hardware would (tiled, red/blue swap, endian swap from `RB_COPY_DEST_INFO`).
  `NIER_RESOLVE_WRITEBACK=all` writes back every resolve (slow), `none` disables it.

Gameplay renders at 768x432 into 800-pixel-wide EDRAM surfaces (cutscenes use 1280x720).

Performance: the GPU command thread (PM4 parsing, texture decoding, vertex copies) bounded gameplay
speed. Measured with the sampling profiler (`NIER_PROFILE`), 20 s of the first fight:
- runtime built `/Od`: 7 fps (under the profiler); `compile_ppc.ps1` now builds the runtime `/O2`
  too (`-RuntimeOpt /Od` for a debuggable runtime; symbols are kept either way): 17 fps;
- textures over 64 KB are hashed once per frame instead of on every use (small ones, such as bone
  matrices, are still hashed on every use, every byte), and when a vertex shader addresses vertices
  only with the unmodified vertex index, only the vertices between a draw's smallest and largest
  index are copied (fetch constants often cover a whole level's geometry): 30 fps.
The command thread is now about 60% busy; the game's main thread is always busy.
`NIER_HASH_EVERY_USE=1` and `NIER_NO_VERTEX_TRIM=1` turn the two shortcuts off for comparison.
Command thread, second round (with the frame rate unlocked it is what limits the game: 99.5% busy
at The Aerie). Measured with the 240 cap, VSync off, the load script's frame numbers times four
(fully uncapped, scripted presses are over before a menu reacts), NIER_PROFILE=11000,10:
107 fps before. Its time went to CopySwapped 23% (vertex data), texture hashing 21%,
AssemblePrimitives 19% with its zero-filled result, and about 20% in building and moving the draw
record (emplace, memcpy, memset).
- Command lists are recycled: each frame's list used to be a new allocation, so every draw's
  10 KB record landed on untouched pages; the render thread now empties a finished frame's list and
  hands it back (`RendererTakeCommandList`). Draws are built in place at the end of the list
  (`#define draw (*building)` in BuildDraw, taken off again by `Pending` on an early return; the
  depth-fill clear is inserted before it) and `RendererDraw() {}` leaves `constants`
  uninitialized. Building in place alone gained nothing; with recycling: 140 fps.
- Texture hashing: block-compressed textures (never edited in place, only replaced whole) get a
  sampled check per frame, 64 bytes at 48 places, and a full hash only when it changes or every
  600-855 frames; plain formats (glyph sheets are edited a glyph at a time) are still hashed in
  full once a frame. NIER_HASH_FULL=1 for the old way. (Guest physical memory is file-mapped
  views, so write watching isn't available.)
- Triangle strips, most of the geometry, are drawn as strips (`RendererDraw::strip`, the restart
  marker 0xFFFFFFFF being D3D12's strip cut value, set in every pipeline) instead of being expanded
  to lists; the vertex range scan skips the markers. Captures record the flag (NFRM 5, NSEQ 4;
  older ones still load). 170 fps, the picture unchanged at frame 3000 of Game 3.
- AVX2: `compile_ppc.ps1` builds with `/arch:AVX2` (AVX2, BMI, FMA; `-CpuArch /arch:AVX` for the old
  target) and `-ffp-contract=off`, so that the recompiled code's `a * b + c` (how fmadd is emitted)
  and everything else compute exactly as in the AVX build that was tested, not fused. main.cpp
  refuses to start on a processor without AVX2, with a message box. The opcode tests pass (1663
  checks). 185 fps in the same measurement (170 before; the copy-and-swap loop is the main gainer).
- User after the three changes above: "so far no broken visuals".
- Left: CopySwapped 29% of what remains (vertex data copied and swapped for every draw, then
  copied again by the render thread into the upload arena; swapping in the vertex shader and
  writing straight into a per-frame upload buffer would remove most of it), XXH3 14%, heap 7%.

Frame rate caps (asked for by the user after Uncapped gave no trouble: the Steam Deck OLED is 90 Hz,
and some prefer a cap to VSync): Frame Rate is now 30, 60, 90, 120, 144, 240 fps and Uncapped
(setting `frame_rate`, the index 0-6; the old `frame_rate_60` is still read: 0, 1, and anything
higher as Uncapped; NIER_FRAME_RATE=<index> for tests). 30 and 60 keep the fixed 60 Hz vblank. The
rates above are Uncapped with a limiter (`FrameRateCap`): the vblank follows each queued flip, no
sooner than 1/cap after the one before (or one display refresh with VSync on, whichever is longer),
the earliest moment stepping on by exactly that gap so the average is exact. Measured on Game 3
with the counter on (the user asked for the counter to be on when testing caps): the 90 cap gave
90.0 fps and "90 fps" on the counter; the 120 cap 115 fps on the 120 Hz display. Not tried: 144,
240, the menu row.

Frame Rate above 60, as first built (setting `frame_rate_60`: 0 30 fps cap, 1 60, 2 Uncapped, experimental). The
user tried 120, 240 and Unlocked in a playtest and asked for 120 and 240 to be dropped; fixed rates
above 60 now exist only through NIER_GUEST_HZ. What follows describes all of them, except that
Uncapped no longer follows the display's refreshes with VSync on: the user found that it behaved
like double-buffered vsync (a late frame cost a whole refresh), where a G-Sync display shows a late
frame when it is ready. Uncapped now always raises the vblank when a flip is queued, no sooner after the last than one
display refresh with VSync on (a limiter; presenting alone didn't hold it: a menu ran at 665 fps on
a 120 Hz display, with half the frames dropped) or 1 ms with it off. What paces the game is its vblank, which the runtime raises itself
(`VblankThread`); `GuestRefreshHz()` gives its rate (NIER_GUEST_HZ=<rate>, or -1 for unlocked, for
tests). 120 and 240 simply raise it; where the display's rate is a multiple, the vblank follows the
display's refreshes as at 60 and each frame is held for that many. Unlocked: with VSync on, a vblank
for every refresh of whatever display the window is on (so 144 or 165 Hz displays get their own
rate); with VSync off, a vblank as soon as the game queues a flip (`gVblankKick`), at least 1 ms
apart (left free, a menu ran at 2,700 frames a second). The video mode still reports 60 Hz to the
game. Speed check (Game 1's opening camera cuts, 60 against 120 Hz with the scripted presses' frame
numbers doubled): the shots pass at the same real-time pace, so the game is timed by the clock, not
by frames. At The Aerie the game doesn't reach 120: 97 fps in the opening shots, about 70 in the
ones after, every frame still one vblank long; the vblank thread itself only gets that many through
(the interrupt it delivers appears to wait for the frame's work), with the command thread at about
8.7 ms a frame. Not tried: 240, Unlocked without VSync, the menu row, anything but that scene, and
whether physics or scripted events misbehave at high rates.

Frame rate counter (PC Settings > Frame Rate Counter, `show_fps`; NIER_SHOW_FPS=1 forces it on):
`DrawFpsCounter` counts the game frames presented and twice a second redraws "NN fps" on a dark
plate (`DrawSmallLabel` in osk.cpp, GDI+), shown in the top left corner of the picture through the
overlay pipeline. Checked in a test run ("60 fps"); the menu row hasn't been looked at.

Dark picture at 1600x900 (user's capture seq_f32624: dark while at 900p, normal after switching
to 720p; the darkness is in the recorded constants, i.e. the game's own exposure). Reproduced with
no upscaler: mean picture brightness 37 at scale 1.25 against 84 at 1. The game reads the end of
its luminance reduction back (512x512 ... 32x2) to set the exposure; at a fractional scale the
smallest surfaces have a fractional viewport (32x2 -> 40x3 with 2.5 rows drawn), part of the last
row is never written and the average is too low. `DataPasses` now finds every colour copy that
doesn't have the screen's shape (and isn't the picture) with the commands leading to it, and those
passes run at `DataTwelfths()`, the whole multiple of the game's size at or below the render scale
(4K, 3x, is unchanged; 900p and 1080p use 1x). The chain has to go together: its surfaces are
levels of one texture (running only the surfaces of 64 pixels and less at 1x blew the exposure out
at 1.5x and 3x). Brightness at frame 3000 of Game 3 now: 83.7, 83.6, 83.8, 83.9, 83.8, 83.3, 83.7
at 0.5, 0.667, 1, 1.25, 1.5, 2.5 and 3x. Awaiting the user's check. The blur buffers depth of
field and bloom use are part of that chain, so at fractional scales they are now the game's size.

Variable refresh rate (G-Sync / FreeSync): nothing to add for it to engage. It needs a flip-model
swap chain presenting with sync interval 0 and DXGI_PRESENT_ALLOW_TEARING in a window covering the
display, which is what VSync Off already does (FLIP_DISCARD, the tearing flag when DXGI supports
it), and with VSync off the game's vblank runs from its own timer (or follows each flip, in
Unlocked) instead of the display's refreshes. So: VSync Off + Borderless + a Frame Rate at or
below the display's maximum. Whether it engages can't be read back from DXGI; the display's own
refresh readout shows it. Possible refinement: in Unlocked without VSync, hold the rate a few
frames under the display's maximum so it stays inside the variable range instead of tearing above
it.

60 fps: the original runs 3D scenes at 30 fps (menus at 60). D3D queues each flip from the swap
interrupt (`sub_8257A4B0`, reached only through the indirect call table); its swap word carries the
present interval in bits 8-11 (2 in 3D scenes, 3 somewhere at boot), the flip waits that many vblanks
after the previous one, and the GPU waits on a flip gate (`WAIT_REG_MEM` on the word at physical
`0630E004`) until it has happened. `NIER_60FPS=1` (set by `run_boot.ps1` unless `-Fps30`) replaces the
table entry with a wrapper that lowers the interval to 1, like the Series X FPS Boost. Game logic is
time-based: at 60 fps every scene arrives at a later frame number and real time to reach the first
fight is unchanged (~10,300 vblanks at 30 fps, ~11,250 at 60), so nothing runs at double speed.
Speed work for 60 fps (first fight, 15 s): vertex range trimming now also applies when a shader writes
r0 after its last vertex fetch or only r0's other components (the skinning shaders); vertex data is
appended and swapped in place instead of resized (zero-filled) first; the frame's command list
reserves capacity; index reads reuse a buffer; texture contents are hashed with XXH3 (every byte);
the command thread polls for 4 ms before sleeping and the vblank thread spins its last 2 ms. Guest
shaders compile on worker threads as soon as they are translated, with the DXBC cached on disk
(`recomp/shadercache`, keyed by the HLSL's hash, ignored by git): compiling at first use on the render
thread caused 100-500 ms hitches. Result: 59.8 fps in the fight with a warm cache (58.7 cold), the
command thread ~40% busy and waiting on the flip gate the rest. The stats dump (profiler exit) now
lists frame times in vblanks, on-time and late frames split into waiting / idle / working time, and
each `WAIT_REG_MEM` location's count and total wait.
Where the shaders live (for ahead-of-time compilation): of 97 captured shaders long enough to search
(`tools/find_shaders.py`), 45 are stored byte-for-byte in the CPK archives, uncompressed, packed back
to back (each model/package carries its own copies, so most appear dozens of times), and 36 in the
executable image (`NIER_DUMP_IMAGE=1` writes it to `recomp/captures/image.bin`): D3D's utility shaders,
post-processing and UI. Pixel shaders match exactly; vertex shaders differ only in their vertex fetch
instructions, which D3D patches at runtime (`tools/shader_context.py` compares a capture with its stored
copy). The archives also hold 1,175 CRILAYLA-compressed blocks (530 MB unpacked, `tools/crilayla.cpp`);
no further shaders are in them. 16 shaders, mostly the main scene and character material shaders
(`8263A851`, Nier's head `D461B875` and hair `8330682F`), are not stored as-is anywhere searched: their
closest stored relatives differ like separate compiles (instructions shifted, registers renumbered),
and the executable contains the Xbox 360 HLSL compiler's intrinsic tables and messages, though no HLSL
source was found in the archives. So these are probably generated at runtime; how is not known yet.

Load-time shader compilation (investigated, not done): the game copies blocks of shaders into
physical memory while loading (`memcpy` from `sub_8255C260`, called from the game's loader around
`sub_8211D2D0`; e.g. 0x1B00 bytes to `AB933400` at frame 1669, the store scene). In the block each
shader's microcode follows a 64-byte table of float literals, with padding after; sizes are not
stored next to them. No D3D shader object holds the microcode address: the encoded address (physical
| stage, e.g. `0B933421`) appears only in `IM_LOAD` packets in the live ring buffer, a frame before
use, so command buffers aren't recorded ahead of time and can't be scanned for upcoming shaders
(`NIER_SCAN_IMLOAD=1` at a profiler exit lists the `IM_LOAD` packets in physical memory).
Discovering shaders at load time therefore needs the game's package format (the loader knows the
sizes). Compile cost per shader, measured on 111 captured shaders: FXC as used now 54 ms average /
210 ms worst; with registers as separate variables instead of the `r[]` array and
`D3DCOMPILE_SKIP_OPTIMIZATION` 21 / 75 ms; DXC (`-O0`, SM 6.0) 14.5 / 64 ms (the SDK's DXC lacks SPIR-V
output). Debug switches added: `NIER_SCAN_U32=<hex>,...` (find 32-bit values in guest memory),
`NIER_DUMP_RANGE=<address>,<bytes>` (both at a profiler exit), and the log names each shader's
microcode address the first time it is loaded.

Upscaling (PC Settings > Upscaling, item 69, `upscaling` in settings.ini: 0 Off, 1 FSR 1;
NIER_UPSCALING=<0|1> overrides): what happens when the render resolution is below the display's.
- Off: the 2D pass's first draws sample the render-sized scene with the game's own bilinear filter.
- FSR 1 (AMD's spatial upscaler): before a draw of the 2D pass, each render-sized resolved surface
  it samples that is at least 1024x576 in guest pixels (the scene; seen: 06A52000) is enlarged to
  display size by EASU and sharpened by RCAS (`Upscaled`, `PrepareUpscaledTextures`), and
  `WriteTextureDescriptor` binds the result in its place; redone only when the surface has been
  copied to since. Constants as FsrEasuCon / FsrRcasCon; sharpness 0.2 stops
  (NIER_FSR_SHARPNESS=<stops>, 0 sharpest). Alpha is filtered plainly. The shaders are AMD's
  `ffx_a.h` and `ffx_fsr1.h` (MIT), not committed: `tools/get_fsr1.ps1` fetches them (hash-checked)
  into `tools/FidelityFX/fsr1`, `compile_ppc.ps1` copies them to `recomp/build/fsr1`, and the
  runtime compiles the two passes from those files at first use (`[fsr1] ready`); without the files
  the setting does nothing. Checked at 640x360 -> 1280x720 (Game 3): clearly crisper edges, HUD
  unaffected. The menu row itself hasn't been looked at yet.
- FSR 1 confirmed by the user ("looks good"), menu row included.
- Temporal upscalers (FSR 3.1 first, then DLSS, XeSS, FSR 4): groundwork, nothing built yet.
  A gameplay frame (frame_f8519.nfrm, 188 commands) runs: 0-14 shadow map (-> 07A7D000
  1024x1024); 17-29 a half-size pass (-> 07E7D000 640x360); 31-101 the scene; 102-106 copies
  of it (149BD000 colour, 072E2000, 06A52000); 107-131 post-processing (depth of field
  C42C4BC0 / AE4637CC, the luminance chain 512 -> 32x2, tone mapping); 135-138 more
  depth-tested draws; 144-157 bloom; 160 on the 2D pass.
  - Camera: every scene draw (71 draws, 10 vertex shaders) carries the same vertex constants
    c5-c8, the view-projection matrix by rows (x, y, z, w; z = w - 0.094 here, so depth is 0 at
    the near plane and approaches 1 far away), and c19 = the camera position. Motion vectors
    for the static world can therefore be computed from the depth buffer and this matrix of the
    current and the previous frame; moving and skinned objects would need more (their own
    previous transforms) and will ghost until then.
  - Jitter: add `jitter * position.w` to the clip position at the end of the translated vertex
    shaders, from a system constant the renderer sets only for scene draws (depth-tested, main
    target, not a shadow pass); full-screen passes stay unjittered.
  - Where to upscale: the simple place is where FSR 1 sits (the finished scene before the 2D
    pass), feeding the upscaler tone-mapped colour; the better one is after command 102, which
    means running post-processing at display size and giving the later depth-tested draws a
    display-sized depth buffer. Start with the simple place.
- FSR 3.1 built (Upscaling value 2, "FSR 3.1"; NIER_UPSCALING=2). User, at 720p down to 360p on a
  1440p window: "Looks good, shimmering and trailing with very low res but that's expected":
  - SDK: AMD FSR SDK 2.4.0 (`tools/get_fsr_sdk.ps1`: API headers and the signed
    `amd_fidelityfx_loader_dx12.dll` 39 KB and `amd_fidelityfx_upscaler_dx12.dll` 57.7 MB,
    hash-checked, into `tools/FidelityFX/sdk`, not committed; `compile_ppc.ps1` adds the include
    path and copies the DLLs beside nier.exe). The runtime loads the loader DLL by name and
    calls ffxCreateContext / ffxQuery / ffxDispatch; without it the setting falls back to FSR 1.
    The upscaler DLL reported "3.1.6" here; on Radeon cards that support it the same DLL
    provides FSR 4 (untested).
  - Jitter (`TemporalBeginFrame`): Halton(2,3), 8 x area-ratio phases, as the SDK recommends;
    passed to draws as NDC offsets in `systemExtra.yz` for depth-tested draws outside the
    shadow and 2D passes, and added at the end of the translated vertex shaders only when the
    vertex's w isn't exactly 1. That last test matters: depth of field (AE4637CC), the shadow
    mask (53D2B139) and soft particles (70D071F1) are full-screen quads with the depth test
    on, and jittering them slid their picture against the scene (doubled image, and the
    upscaler then never sharpened).
  - Camera: the perspective matrix in c5-c8 carried by the most scene draws of the frame (a
    vote; single objects carry their own combined matrix in the same registers and pass the
    same shape test, so the first one found is wrong).
  - Depth: the frame's latest full-size depth copy (`gSceneDepthBase`, here 14D55000), not
    inverted, infinite far plane; near and vertical field of view come from the matrix (0.092,
    55 degrees here).
  - Motion vectors: a full-screen pass into R16G16F from that depth and
    previous-camera x inverse(current-camera), in screen fractions (camera movement only).
  - Dispatch in `TemporalUpscaled`, at FSR 1's place: colour = the finished render-sized scene
    (flags: non-linear colour space, sRGB), output a display-sized UAV texture bound in place
    of the surface; sharpening 0.3 (NIER_FSR3_SHARPNESS). The SDK leaves its own descriptor
    heaps on the command list: ours are set again after the dispatch.
  - Result at 640x360 -> 1280x720 (Game 3): while walking, ropes, banners and railings come
    out close to a native picture; standing still the scenery is detailed and the idling
    character slightly soft (it moves without motion vectors of its own).
  - Debugging: NIER_FSR3_DEBUG=1 (the SDK's debug overlay, and a log line every 300 frames),
    NIER_FSR3_BYPASS=1 (jittered frames straight to FSR 1), NIER_JITTER_SCALE=<x>[,<y>]
    (scales the drawn jitter only; large values shake the window, so not on a visible run).
  - Per-object motion vectors for skinned geometry (`ObjectMotion`, after the camera pass, into
    the same texture; NIER_NO_OBJECT_MOTION=1 turns it off; awaiting the user's playtest).
    Skinning vertex shaders read their bone matrices from a texture (t16, one row) and the
    shared camera from c5-c8, so the bones are in world space. `ExecuteDraw` notes each opaque
    scene draw whose vertex shader declares textures (`gSkinnedDraws`, with the arena blocks
    it used); at the end of the frame its constants and those textures are kept
    (`RememberSkinnedDraws`), keyed by shaders, vertex/index counts and order among equals. The
    next frame, each paired draw is repeated with a second form of its vertex shader
    (`PrepareVariant`: the translated main body twice, the copy reading `cP[]` and `tPN` in
    slot (N+16)%32, i.e. last frame's inputs) and a pixel shader that writes the difference of
    the two clip positions where the fragment is the visible surface (depth copy in slot 31,
    2% of 1 - depth allowed). Last frame's texture contents live in their own host textures
    (`gDecodedBefore`). Game 3: 7 of 7 skinned draws paired; at 360p -> 720p the running
    character keeps its shape where the camera-only vectors left it speckled and dissolving.
    Limit: two identical enemies that swap draw order get each other's history for a frame.
  - Rigid moving objects, 17 November 2026 (same pass; NIER_NO_RIGID_MOTION=1 turns it off). Every
    opaque scene draw is now noted and paired with last frame's; a draw is repeated with the
    two-bodied shader if its transform changed. Where the transform lives varies by shader: the
    shared camera in c5-c8 with a world matrix elsewhere; one combined matrix in c36-c39 (most
    static scenery) or c4-c7; a palette of 3-row world matrices indexed by a vertex attribute
    (`c[43 + a0]`: Junk Heap robots and rolling cylinders, props). So the test goes by the
    constants the shader's position depends on, found from the translated HLSL
    (`PositionConstants`: one pass over its assignments, each register component carrying the
    set of constants its value came from). One of them changed = moved, except four registers in
    a row that look like a combined perspective matrix (z row = w row but for the last term)
    whose world part, inverse(camera) x matrix, is the same now and a frame ago: only the
    camera moved. Two things that went wrong on the way: comparing that world part against its
    largest element hid slow rotations (now element by element, 5e-5), and letting palette rows
    through the camera-only test hid the rolling cylinders (hence the shape test). Counts: Junk
    Heap room 14-111 of 150 draws, the field 30-155 of 120-430 (grass and trees sway with a time
    constant in c0; props turn), the village 213 of 414; a palette shader counts as moved when
    any register from 43 up changes, including stale ones left by other objects (costs draws,
    gives the same vectors as the camera pass). 0.05-0.35 ms a frame on the render thread.
    Seen in seq_f142863 (640x360 -> 1280x720): the rolling cylinder keeps its edges and surface
    where it used to dissolve.
  - The two-bodied shader and its pipelines are now made on a thread of their own
    (`MotionWorker`; log line `motion form of vertex shader ... compiled in N ms (off the render
    thread)`, 15-200 ms each); until one is ready its draws keep the camera-only vectors. This
    was the likely cause of the 950 ms frame in the playtest of 16 November.
  - Reactive mask for blended effects, 17 November 2026 (NIER_NO_REACTIVE=1 turns it off).
    Particles, smoke, lightning and magic are blended without writing depth, so depth and
    motion vectors at their pixels describe the surface behind them. Every such draw of the
    scene (depth test on, depth write off, blended, full-size viewport, not a rect list; all
    of them use SRC_ALPHA over INV_SRC_ALPHA or over ONE) is drawn a second time straight after
    itself, same shaders, state and depth buffer, into an R8 target that starts the frame at 1
    and is multiplied by (1 - alpha); before the dispatch a full-screen pass writes
    min(1 - that, 0.9) into the mask given to FSR as `reactive`. The second pipeline is made on
    the motion worker. Not masked: blended draws that do write depth (they get vectors), the
    half-size particle pass itself (640x360; whatever puts it into the scene is), the shadow
    mask (a rect list). Seen in seq_f142863: smoke keeps its shape where it was grainy and
    smeared, the sword arc is cleaner. `NIER_MOTION_LOG=<n>` logs the counts every n frames
    (default 600): `[fsr3] object motion: of N scene draws ... K effect draws in the reactive mask`.
  - Not verified in play by the user yet. Not looked at: vertices animated on the processor
    (same constants, new vertex data: camera-only vectors); alpha-blended geometry that writes
    depth and moves by its texture only.
  - Not done: upscaling before the game's
    post-processing; use at native resolution (anti-aliasing only); the half-size and particle
    passes are jittered by the same rule but weren't checked separately. The vertex shader
    change gives every vertex shader new HLSL, so the DXBC cache refills once.

Pre-compilation, second look (after 581 shaders captured in the playthrough so far):
- The archives and the executable hold standard shader containers (`tools/shader_containers.py`):
  magic 102A1100 pixel / 102A1101 vertex, then virtual size, physical size, 0, constant table
  offset, definition table offset, shader record offset; the record starts with the microcode's
  offset inside the physical part (0x40: after the float literals) and its size. 557 distinct
  pixel and 331 distinct vertex shaders are stored that way (about 1,800 copies of each kind).
  But of the 331 pixel shaders captured only 32 are among them byte for byte and 23 with a few
  words changed; of 250 vertex shaders none identically (19 with a few words changed). The rest
  are the headerless physical parts described above (their headers are elsewhere) or generated.
- What a first-run hitch is made of (Game 1 from boot with NIER_SHADER_SALT=1, 130 pipelines):
  the driver's CreateGraphicsPipelineState takes 2,553 ms in total (59 over 5 ms, worst 106 ms)
  and the render thread waits 881 ms for pipelines in 20 waits; it never waits for an FXC compile
  directly. A pipeline needs the patched vertex shader, the pixel shader and the render state,
  none of which the files give by themselves, so compiling stored pixel shaders ahead would
  remove only the smaller, parallel part of each hitch.
- What would remove them: a pipeline list recorded while playing (vertex shader, pixel shader,
  render state), replayed on a background thread at boot. For the player who recorded it that
  only guards against the driver's cache being reset. For other players the list would have to
  say where each shader's microcode is in their own copy of the game (file, offset, length,
  hash) plus the few vertex fetch words D3D patches in; shaders stored nowhere (about a sixth
  in the first sample) would still compile at first use. The user approved shipping it.
- Built (pipeline list):
  - Recording: `RendererPreparePipeline` appends every new combination the game uses to
    `recomp/pipelines_seen.txt` (kept across runs, test runs included; not committed):
    `P <vs hash> <ps hash> <blend> <write mask> <depth control> <stencil masks> <flags>`
    (flags: 1 rect list, 2 colour, 4 depth bound, 8/16 cull, 32 counter-clockwise front).
  - `tools/pipeline_list.cpp` (build: `clang++ -O2 -std=c++20 tools\pipeline_list.cpp -o
    toolsuild\pipeline_list.exe` in the dev shell; run: `pipeline_list recomp\pipelines_seen.txt
    recomp\shaders recomp\config\pipeline_list.txt Nier recomp\captures\image.bin
    media\layer1.cpk media\layer2.cpk`, about 10 s) looks for each used shader's microcode
    (`recomp/shaders/*.bin`) in the image and the archives, allowing up to a third of the words
    to differ, and writes `recomp/config/pipeline_list.txt` (committed): `S <vs|ps> <hash>
    <source> <offset> <dwords> [index:value,...]` (source `image`: offset is the guest address;
    the index:value pairs are the words to patch in) and the `P` lines whose shaders were found.
  - `recomp/runtime/prewarm.cpp` (`PrewarmStart`, after LoadGame): a thread waits for the
    renderer, reads each listed shader from the player's files, patches it, checks the hash,
    translates it and queues the compile and the pipelines (`RendererPrewarmShader/Pipeline`).
    Those jobs go to the back of the worker queues; whatever the game asks for goes to the front
    and pulls its own queued job forward. NIER_NO_PREWARM=1 turns it off. Log: `[prewarm]`.
  - First result (boot to The Aerie, 131 pipelines, 94 shaders): 65 shaders placed (vertex: 1
    as captured, 30 patched, 8 not found; pixel: 29 as captured, 5 patched, 21 not found; 412
    patched words in all), 84 pipelines made ahead. With the DXBC cache emptied (the driver's
    cache was warm, so this measures only the FXC part): render thread waits for pipelines
    545 ms in 15 waits without the list, 207 ms in 9 with it. A run with the driver's cache
    cold as well hasn't been measured since (NIER_SHADER_SALT gives only one other variant).
  - The scene and character material family (`8263A851`, `D461B875`, ...) was not placed at first: those
    shaders are inside "lzo" containers. Most model files in the archives (*.MDP; found by the
    magic at any 0x800 boundary, 333 in the two archives) are stored that way: `lzo\0`, slot size
    at +8 (0x20000), block count at +12, unpacked size at +16; block b starts at container + slot
    * b (block 0: 0x20 further on) with its unpacked offset, unpacked size and packed size
    (big-endian), then LZO1X data, or the bytes as they are when the two sizes are equal
    (`recomp/runtime/lzo1x.h`, our own decoder). The *.MDV beside each is CRILAYLA-compressed by
    the archive itself and holds no microcode. `tools/pipeline_list` unpacks every container and
    searches it; a shader found there gets a `Z` line (container offset in the archive, offset in
    the unpacked data) and prewarm.cpp unpacks the block it is in. Result: 559 of 559 recorded
    pipelines and all 451 shaders placed (before: 199 of 353), the tool takes about 11 s.
  - The user's first play of the opening with the list at 353 recorded 206 more combinations:
    the opening had not been recorded on this machine, and it stuttered from compiles.
  - The game's start waits for the list (`PrewarmWait`, prewarm.cpp, called after `PrewarmStart`):
    before, the list was built in the background and a fresh machine reached the opening first.
    While it waits extra shader and pipeline workers run (`RendererPrewarmBoost`: nothing else
    needs the processor), and after 0.7 s a "Preparing shaders" picture with a bar is shown
    (`DrawProgressScreen`, osk.cpp, as the overlay over empty frames). Here: 0.4 s with warm
    caches (nothing shown), 1.7 s with the game's shader cache emptied and the driver's partly
    warm. `NIER_NO_PREWARM_WAIT=1` starts at once as before; `NIER_PREWARM_SHOW=<ms>` keeps the
    picture up that long to look at it. It gives up if no pipeline finishes for 30 s.
  - Shaders nobody has drawn yet: `tools/pipeline_list` also lists every pixel shader stored in the
    archives' model and effect files (`EnumerateStored`; 612 beyond the 254 recorded, so about 866
    in all). A file pair X.MDV / X.MDP (models; X.EFV / X.EFP effects) holds the shader headers in
    the V file (CRILAYLA-compressed by the archive for models, plain for effects; found by the
    magic 102A1100 / 102A1101) and the code in the P file. The code parts of a group of headers
    follow one another in header order, each rounded up to 32 bytes; a model has one group at the
    end of its unpacked data starting on a 4 KB boundary, an effect file several groups. Each
    header's code is looked for right after the one before, and when that does not read as
    microcode (`PlausibleMicrocode`: control flow first, only exec/alloc kinds, blocks start right
    after it and reach the end) the file is searched. All 5,291 pixel shader headers are placed
    that way, 264 of the recorded pixel shaders come out among them, and all 612 new ones
    translate. The archive's file table (`CPK `/`TOC ` @UTF tables) gives the pairs.
  - The game compiles those once: shader lines no P line uses are skipped when
    `recomp/shadercache/prepared_<hash of the list>.txt` exists, and compiled (behind the
    "Preparing shaders" picture) when it does not; `NIER_PREWARM_ALL=1` forces it. With the
    shader cache emptied: 1,063 shaders and 559 pipelines in 3.5 s here, 0.3 s on the next start.
    What this saves when an unrecorded place is first drawn is the pixel shader's compile; the
    vertex shader (patched per vertex layout, so unknown ahead) and the driver's pipeline build
    still happen then. Not measured in play.
  - An earlier count of "2,285 pixel / 1,030 vertex shaders stored" (tools/shader_containers.py over
    the unpacked data) was wrong: in a V file the code does not follow the header, so the script
    read whatever came next as code and counted it.
  - The list covers only what has been recorded since this was built; it grows as the user
    plays (regenerate and commit now and then).

Cheaper first-use compiles (both measured over the 60 fps route, fight profiled at frame 11000):
registers are emitted as separate variables (`r0`, `r1`, ...) instead of an `r[]` array (written as
`r[N]` during translation and rewritten at the end, so `NIER_PS_DEBUG` / `NIER_SHADER_PATCH`
expressions still use `r[N]`), and FXC skips optimization (the flags are part of the cache key;
`NIER_SHADER_OPTIMIZE=1` restores level 1 for comparison). Pipelines are now also created on worker
threads (their own pool, since they wait for shader compiles), started by the GPU emulation when it
first sees a shader/state combination (`RendererPreparePipeline`). On a first run (nothing cached,
forced with `NIER_SHADER_SALT=1`, which makes bytecode neither cache has seen) the driver spends about
4.2 s building ~114 pipelines (worst ~220 ms) over the route; the render thread now waits 1.5 s of that
in total (optimized FXC: 2.1 s), and the fight runs at 58.6 fps. Warm: no waits, 59.9 fps. The stats
dump reports shader-compile and pipeline waits on the render thread and total pipeline creation time.

On-screen keyboard (`recomp/runtime/osk.cpp`), for XamShowKeyboardUI: the game asks for the hero's
name with it (New Game > difficulty > keyboard > "Set your name as ...?", whose cursor starts on No;
answering No shows "Please enter another name." and the keyboard again). Title "Enter a name",
description "Please enter your name.", 10 characters at most. It is drawn with GDI+ into a 1920x1080
image whenever something changes and shown by the renderer as an alpha-blended overlay over the
scanout (`RendererSetOverlay`, `DrawOverlay`; the game keeps presenting frames meanwhile).
Controller: d-pad / left stick move (with repeat), A types, X deletes, Y space, LB shift, Start
accepts, B cancels; keyboard: WM_CHAR types, Enter accepts, Esc cancels, arrows move; mouse: click a
key (`OskChar/OskKey/OskClick` from the window procedure). Shift is one-shot and on for the first
letter. Only ASCII 32-126 is typed. While it is open the game gets an idle pad and key bindings are
off (`InputSetOverlay`), and after it closes input stays held until the buttons are released, or the
closing press would answer the game's next question. The hint line follows the last device used.
Two things the old Windows dialog path also got wrong: the request must be marked pending in the
overlapped block (first word and +0x18 = 997) before the thread starts, or the game takes it as
done at once with no name; and `run_boot.ps1` always preset NIER_PLAYER_NAME, so a playtest never
showed any keyboard. Now a playtest, or `-AskName`, shows it; other test runs still preset "Nier".
NIER_KEYBOARD_DIALOG=1 uses the old dialog. Test route (with saves present the title cursor starts
on Continue): Start every 60 frames to 600, `700:1` (Up), `800:1000` (New Game), `1150:1000`
(Normal), `1400:1000`; the keyboard is up by frame 1550. Checked by script: typing, moving, Shift,
accepting ("Set your name as Qw?" follows). The user tried it in a playtest ("all good"; the log
shows a name returned and a cancel).

Fast route to the fight: `recomp/newgame_args.txt` (Start every 60 frames skips the logos and menus;
A at the "Overwrite previously-saved system data?" prompt keeps the default No; Left, A answers Yes
to "Set your name as Nier?"). The opening credits can't be skipped; the fight starts around frame
5,600 at 30 fps and 11,000 at 60 fps.

Runs on the scripted path don't reach the same scene at the same frame number when speed changes
(loading takes wall-clock time), so compare frames by scene, not by number.

Scripted path into gameplay (the first fight in the prologue starts around frame 10600):
`recomp/gameplay_args.txt` holds the `-AutoPress` string (the opening sequence above, then Start /
Left / A to skip the cutscene). F12 in the game window logs every draw of the next frame to
`recomp/captures/capture_f<frame>.log` and saves its image (not yet verified).

ALU exports follow Xenia's rules (`ucode.h`, `GetConstant0WriteMask` / `GetConstant1WriteMask`): both
the vector and scalar results go to the vector destination, components in both write masks receive
1.0, and with the scalar-relative bit set, components in neither receive 0.0. Getting this wrong left
full-screen quads with position w = y, which clipped the top half of every post-processing pass, so
the prologue showed nothing above the horizon. Fetch source swizzles are absolute (the disassembler
used to print them relative).

Register meanings were checked against Xenia's `register_table.inc` and `registers.h`; every bit field
used here matches. `SQ_PS_CONST` reads 0x000FF100, so pixel constants do start at 256. Not yet
handled: alpha test (`RB_COLORCONTROL` at 0x2202), culling, vertex texture fetch, mipmaps, and EDRAM
addresses wrapping every 2048 tiles.

Render targets are keyed by EDRAM address and width, with height covering the rest of EDRAM, because
the same address is reused at several sizes in one frame; replaced resolve textures are retired only
after the frame's GPU work completes.

Test runs open the window on the secondary monitor (`NIER_MONITOR=secondary`, set by `run_boot.ps1`;
a number picks a monitor by enumeration order).

More debugging switches:
- `NIER_PROFILE=<frame>,<seconds>[,exit]`: samples every thread about 1000 times a second from that
  guest frame on and logs each busy thread's hot functions, inclusive time, callers and waits;
  `exit` ends the process after the report.
- `NIER_DUMP_DRAW=<vs hash>[,...]` with `-LogDrawsAt <frame>`: writes the next three draws with each
  shader to `recomp/captures/` (byte-swapped vertex data, indices, constants, the slot 16 texture).
- `NIER_WATCH_WRITE=<guest address>,<bytes>` (and `NIER_WATCH_FROM=<frame>`): write-protects that
  page (in both physical windows for 0xA/0xC addresses) and logs the guest call chain and registers
  of each writer (registers are as last stored to the context, so they can be stale).
- `NIER_BREAK=<guest function>,<frame>` (`NIER_BREAK_MIN_R3`, `NIER_BREAK_DUMP=r5:192,r6:96`): a
  hardware breakpoint on the function's recompiled code logs the guest registers (exact, at entry)
  and memory at given registers. Overriding a recompiled function by defining `sub_X` in the runtime
  does not work for callers in the same generated file (they call `__imp__sub_X` directly).
- `NIER_SCAN=<f1>,<f2>,<f3>[;...]` with `NIER_PROFILE=...,exit`: logs guest addresses holding those
  big-endian floats (within 0.01); `NIER_PROFILE` exits also dump every guest thread's stack.
- `NIER_FIXED_TIME=1`: the kernel time stamp bundle and the game's QueryPerformanceCounter advance
  1/60 s per submitted frame (experiment; did not affect the skeleton problem).

`NIER_PS_DEBUG=<hash>=<HLSL float4 expression>[;...]` replaces a pixel shader's colour with any
expression over its registers (`r[n]`), inputs and textures; splitting by `input.position.x` shows
several intermediate terms side by side, which is how the scalar operand bug was found.

Debugging switches: `NIER_SHOW_SURFACE=<hex>` shows a resolved surface instead of the scanout;
`<hex>@n` picks the n-th copy to that address in a frame, and a comma-separated list shows each entry
for 60 frames in turn (never per frame, which flickers badly in the visible window; save frames 60
apart to capture each pass; the log says which frame shows which). `NIER_SHOW_ALPHA=1` shows the alpha channel. `NIER_SKIP_SHADER=<hash>,...` drops draws using
those shaders. `NIER_NO_DEPTH=1` disables depth and stencil, `NIER_D3D_DEBUG=1` routes D3D12 debug-layer messages into
the log, `-LogDrawsAt <frame>` logs every draw's state. Crashes print a symbolized host stack from
`nier.pdb`. Scripted path from boot to the prologue (about frame 9200):
`-AutoPress 1300:10,2300:10,3000:1000,4400:1000,5000:1000,5550:4,5650:1000,6900:1000,7700:1000,8700:4,8800:1000`.

### System services and saves (`xam.cpp`, `io.cpp`)

Asynchronous requests complete immediately through the XOVERLAPPED. One profile is signed in as
"Player", with one virtual hard drive as device 1. `XamNotifyCreateListener` must return a real handle:
sign-in, storage and input notifications are what let the title proceed. Saves go to `save/<package>/`
beside the game folder, the only writable location. `XamEnumerate` always reports no content, so
Continue will not list existing saves yet. `run_boot.ps1` sets `NIER_MUTE` unless given `-Sound`.

### Movie smoothness

Unsolved. Optimization (now the default, `/O2`) barely changed it, and moving from GDI to a vsynced
D3D12 presenter changed nothing: gaps on screen match the gaps at the guest swap, and every frame is
presented. So the unevenness is produced before presentation. With D3D12, gaps between new images in
60Hz refreshes were 1:170, 2:716, 3:169, 4:6, 5:17, 6:65, 7+:23. The movie is 30fps, so 2 is correct.
The 1s and 3s are images landing a refresh early or late. Next things to look at: the movie library's
service thread (`sub_8251AC78`, which self-suspends and is resumed by the game), audio blocks being
requested in bursts of the device period, and whether the 6-refresh gaps line up with file reads or
keyframes. They may also be deliberately held frames in the source.

## Crackling sound and log stalls, 2026-11-21

- Report (the user, 2026-11-19 and again 2026-11-21, playtests only): music crackling and a little
  slow. First put down to the user's speaker; it was ours.
- Diagnostics in audio.cpp (`HealthAfterPump`): every 1875 blocks (ten seconds) a line with blocks
  a second (187.5 keeps up), how often the device ran dry, the longest time between two blocks,
  the slowest block, blocks that were pure silence straight after one with sound in it, and the
  timer resolution (`NtQueryTimerResolution`). Logged when any of it is off; `NIER_AUDIO_HEALTH=1`
  logs every one. `NIER_SILENT_DEVICE=1` (or `NIER_MUTE=2`) runs the real device fed silence, for
  muted test runs (replay_input_test.ps1 sets NIER_MUTE=1 itself).
- Seen in the bad playtest: about 150 silent blocks every ten seconds (15 a second), in every
  window, whatever the frame rate (119 at 236 fps, 150 at 176); longest time between blocks 21 ms
  in every window, against 12 ms in muted replays on the same output, which had none. The device
  never ran dry. So the pump thread woke late, found three blocks' worth gone from the queue and
  asked the game for them back to back; the game's streams had less ready and a block came back
  silent.
- Fix (audio.cpp, the device loop): no block sooner than 3/4 of a block's length after the last
  (1/2 while fewer than three blocks are queued), and the loop's waits are `ShortWait`, a
  high-resolution waitable timer (Sleep(1) where there is none: Wine, old Windows). Playtest
  after: 0 silent blocks in 18 windows, 12 ms between blocks; the user: "crackling is gone".
- NOT explained: why the thread woke late. The guess was a 15.6 ms timer tick (Sleep(1) lasting
  a tick), but the fixed build read a 0.5 ms resolution all through its playtest, and there is no
  reading from the bad one. Device period 10.0 ms (now in the "output started" line).
- Stalls on the log's frames: in that playtest the main loop stopped 22 times in three minutes
  (140-830 ms, part of that the stall watchdog's own thread dump), every time on a frame that is
  a multiple of 300, where gpu.cpp logs its periodic lines. `Log` wrote and flushed each line
  into two files in the caller's thread. Now (main.cpp) `Log` only queues the text and a writer
  thread writes it; `LogFlush` writes what is waiting, and guest.h wraps `ExitProcess` and
  `TerminateProcess` so every way out goes through it (include guest.h after windows.h).
  `NIER_LOG_SYNC=1` is the old behaviour. Muted replay after: the last windows 600 of 600 frames
  on time, two stalls of 140 ms at loads (none on a multiple of 300), the log complete; the
  reference frame replays to the same file (541B6019...). Not yet played by the user. Whether
  the 77 ms hitches of 2026-11-19 were this is a guess: they also came about once a log interval.

## DLSS (NVIDIA RTX cards), 2026-11-19

The Upscaling setting's fifth value (stored as 4), offered only where it can run. Built on
NVIDIA's Streamline SDK 2.14.16, chosen over the DLSS SDK itself because Streamline's own code is
MIT licensed and everything of NVIDIA's is loaded at run time: nothing closed is linked into
the program, which is GPL-3.0.

- `tools/get_streamline.ps1` fetches the SDK (276 MB, checksum pinned) into `tools/Streamline`
  (not committed; nothing runs it unasked). `compile_ppc.ps1` builds with DLSS when
  `tools/Streamline/sdk/include/sl.h` is there (include path, `sl.interposer.lib` with
  `/DELAYLOAD:sl.interposer.dll`) and copies `sl.interposer.dll`, `sl.common.dll`,
  `sl.dlss.dll` and `nvngx_dlss.dll` beside nier.exe. Without the SDK `dlss.cpp` compiles to
  stubs that answer "not available".
- `recomp/runtime/dlss.cpp` holds everything of Streamline's. `DlssStart` (before the device is
  made): the four files must be beside the executable, the interposer is loaded by its full
  path, `slInit` with manual hooking, frame-based tagging, DLSS as the only feature and no
  over-the-air updates (nothing goes to the network). Not attempted under Wine unless
  `NIER_DLSS=1`; `NIER_DLSS=0` turns it off anywhere. `DlssSetDevice` hands over the device and
  asks `slIsFeatureSupported` for the chosen adapter. No application id from NVIDIA: engine
  "custom", a version and a project GUID of our own, which Streamline accepted.
- The swap chain is passed through `slUpgradeInterface` right after it is created
  (`DlssUpgradeInterface`), and the renderer uses what comes back. Without that Streamline
  logged "presentCommon() was not observed" (its bookkeeping runs on Present). The device and
  factory are left as they are; with only DLSS upscaling nothing has complained.
- In the renderer DLSS takes the FSR upscaler's place inside `TemporalUpscaled`
  (`TemporalWantsDlss`): the same jitter, depth, motion vector texture (screen fractions, so
  `mvecScale` 1) and reset; no reactive mask (DLSS takes none, so that pass is skipped). The
  quality modes map one to one, the render sizes being the same factors: Native is DLAA, then
  Ultra Quality 1.3 (DLSS has no such mode: asking for it fails with "NGX create feature
  failed" and the picture fell to FSR 1, seen in the 2026-11-19 playtest; it is DLSS's Quality
  mode given the 1.3 picture), Quality 1.5, Balanced 1.7, Performance 2.0, Ultra Performance 3.0. The
  picture is declared 8-bit sRGB (`colorBuffersHDR` off), depth not inverted. A setting of 4 on
  a system without DLSS counts as FSR 3.1 (`UpscalingSetting`).
- Menu (pcsettings.cpp `UpscalingChoices`): the row lists Off, FSR 1, FSR 3.1, FSR 4 where
  the driver has it, DLSS where it is available; positions map to stored values through that
  list. Used in the 2026-11-19 playtest (every quality level; "looks good").
- Jitter direction: the same values FSR gets. Checked on a captured frame replayed to a still
  (`replay_frame.ps1`, 720p to 1440p): the picture is sharpest as it is and softer with either
  axis flipped (`NIER_DLSS_JITTER=<x,y factors>`; edge energy 1.164 against 1.121, 1.155 and
  1.093 with both flipped; FSR 3.1 1.158). Two consecutive frames of a moving replay did not
  tell them apart.
- Measured on the RTX 4090 (lighthouse replay, 240 fps cap, 4K output): DLSS 310.9.16,
  1.25-1.29 ms a frame for the upscale at Quality and at Native, the same as FSR 3.1 there
  (1.22-1.28); frame rate at the cap. The D3D12 debug layer reports nothing with DLSS on. The
  default path's captured frame replays to the same file as before.
- Open: the NVIDIA licence for `nvngx_dlss.dll` (`nvngx_dlss.license.txt` in the SDK) says the
  SDK may not be used in a way that makes it subject to an open source licence, and asks for
  NVIDIA's marks in an application's credits. Whether a GPL-3.0 program may ship that file
  beside it is not for these notes to settle; until it is, releases should not include the
  NVIDIA files (a player with an RTX card can fetch them with the script).
- Decided 2026-11-21: NVIDIA's files are not shipped. `tools/get_dlss.ps1` (with `get_dlss.cmd` to
  double-click; `compile_ppc.ps1` copies both beside nier.exe) is what a player runs: it downloads
  the same SDK zip, checks its checksum, keeps the four DLLs and `nvngx_dlss.license.txt` beside
  nier.exe (each DLL checked too) and deletes the zip. `-Zip <file>` takes a copy already
  downloaded, which is how it was tested; the download itself was not run from this script (the
  address is the one `get_streamline.ps1` used). A release must be built with the SDK present,
  or nier.exe has only the stubs.
- Ultra Quality is offered only with FSR 1 or with Upscaling off (the user's request, 2026-11-21;
  pcsettings.cpp `QualityChoices`). With FSR 3.1, FSR 4 or DLSS the Upscaling Quality row goes
  Native, Quality, Balanced, Performance, Ultra Performance, and the renderer counts a stored 2
  as Quality (`UpscalingQuality`), so an old settings.ini or `NIER_UPSCALING_QUALITY=2` gives
  1.5 there. The row's record is rewritten (position and length) when the Upscaling row changes
  while the page is open (`ReadPcRecords`). Checked by replay: DLSS with a stored 2 draws
  2560x1440 for 4K, FSR 1 still 2986x1680. Seen by the user in a playtest: "it works".
- The Upscaling Quality row is left off the PC page while Upscaling is Off (`FillPcRecords`). The
  user asked for it greyed out, but the game's settings records have no disabled state (the
  layout and input routines read only type, value, min, max and the flag at +5), so it is hidden
  instead. When Upscaling goes to or from Off, `ReadPcRecords` sets `gRefillPc` and
  `PcSettingsTick` writes the rows again (`RefillPcRecords`: Display Mode keeps the value shown,
  the cursor its row) and lays the page out. Seen by the user: "it works".
- `NIER_DLSS_LOG=1` passes all of Streamline's messages to the log (warnings and errors always).

## Portability plan

Target: Windows, Linux and a macOS Universal binary, with D3D12 first and Vulkan tested later.
Only Windows x64 has been built or run so far. Known work:

- **Renderer:** `renderer.h` is backend-neutral. D3D12 is `renderer_d3d12.cpp`; add `renderer_vulkan.cpp`
  implementing the same functions. macOS has no native Vulkan, so it needs MoltenVK or a Metal
  backend. Xenos features such as rect lists may need emulation there.
- **Platform layer:** all runtime files except the generated stubs include `windows.h`. Threads, sync,
  files, window, WASAPI and XInput need cross-platform versions; SDL would cover window, input and
  audio.
- **Apple Silicon memory ordering (the largest CPU risk):** the recompiler emits nothing for `sync`,
  `lwsync` and `eieio`, which is safe only on x86's strong memory model. On ARM these must become real
  barriers. NieR has about 70 such sites and 134 `lwarx`/`ldarx` atomics.
- **Generated code:** `ppc_context.h` already has AArch64 paths for FP control and the timebase.
  XenonRecomp's weak-alias output is disabled on Apple, so generated code differs per platform
  unless alias use is turned off everywhere.
- **Page size:** Apple Silicon uses 16KB pages, which the guest memory setup must allow for.
- **Universal binary:** build x86_64 and arm64 separately, then combine with `lipo`. Needs a Mac.
- All of this also has to be built and tested on those systems; this machine can only verify Windows.

### GPU stub (`gpu.cpp`)

Parses the real PM4 stream including indirect buffers and carries out what the CPU can observe:
read pointer writeback, memory and scratch writes, fences, `WAIT_REG_MEM`, CP interrupts and vblank.
**Draws, shaders and textures are counted and discarded.** Facts learned from the game's own code:

- `0x7FC80714` is the ring write pointer, `0x7FC86110` the scanout surface, and `0x7FC86544` must
  have bit 0 set on vblank or the game's handler won't flip.
- CP interrupts are PM4 opcode `0x54`, delivered once per CPU in the packet's mask, with the CPU
  number in the PCR at `+0x10C`. The handler clears that CPU's bit in `*(device+10900)`.

### Still to do

- Real renderer: PM4 state tracking, Xenos shader translation, textures, EDRAM resolves and a
  D3D12/Vulkan presenter. This is the largest remaining piece.
- `EVENT_WRITE_EXT`/`ZPD` are ignored, so queries that read their results get nothing.
- `VdGetCurrentDisplayInformation` is still a stub that fills nothing.
- Stubs that return 0 without filling their output are suspect in general.
- Physical memory has one mapping only. If the game reaches a physical page through another alias
  (`0xC...`, `0xE...`), it will see different memory.
- 71 functions have exception handlers, and their `__except` bodies are only reachable through
  exception dispatch. `RtlRaiseException` and `RtlUnwind` are still stubs.
- XMA decoding is unimplemented and `XMACreateContext` is still a stub, so XMA-encoded music will be
  silent. The title movie's audio doesn't need it.
- Movie smoothness: see below.

### Resolution

PC Settings > Resolution chooses the size the game is drawn at, any of ten 16:9 sizes
(`resolution_scale` in settings.ini, an index: 0 640x360, 1 854x480, 2 960x540, 3 1280x720 = the
original and the default, 4 1600x900, 5 1920x1080, 6 2560x1440, 7 3200x1800, 8 3840x2160,
9 5120x2880; `NIER_RES_SCALE=<0.5-4>` overrides with a scale). A change applies between frames
(`ApplyResolutionSetting` at the start of `RenderFrame`, when the GPU is idle): every scaled
surface is dropped and the next frame creates what it uses at the new size, so surfaces resolved
in the frame before are missing for one frame (a brief dip in exposure). The menu stores the
value when the PC Settings page is left. `NIER_RES_AT=<frame>,<index>` changes it in a test run.
All of it is in renderer_d3d12.cpp: the scale is
kept in twelfths (`gResTwelfths`, 12 = 1x) so every size is exact, and `Scaled()` converts guest
lengths. Every colour target, depth target, resolved surface and resolved mip chain is created
at the scaled size, and draw viewports, scissors and the resolve copy rectangles are scaled to
match (copies are clamped to both textures, since rounding can add a pixel at fractional
scales). Everything the guest sees (target keys, sizes, rectangles) stays in guest pixels, and
shaders use normalized texture coordinates, so nothing else changes; shadow maps and
reduced-size passes scale too. Resolve write-back still hands the game pixels at its
own size: the read-back is averaged down (or up) to the guest size first. The game reads its
luminance reduction that way to set exposure; skipping it at other scales (an early version did)
left the exposure on a stale value, and the scene went nearly black at low sizes after a high
one (`NIER_NO_SCALED_WRITEBACK=1` reproduces that). New render targets and resolve textures are
also cleared when created, not left holding old memory. The window shows the result with one linear-filtered copy, so a size far above the
window's is not properly downsampled.
Checked on frame captures at 0.5, 0.667, 0.75, 1, 1.25, 1.5, 2, 2.5 and 3 (all draws run, the
picture is the same, softer or sharper) and in live runs at 1.25 and 2 (title, save list,
village). At 2x the single-pixel highlights on characters go from 46 to 3 in the Nier area of
capture f7338. Not measured: frame rate at any size. Not done: sizes that aren't 16:9 (16:10
for the Steam Deck is wanted later), choosing the size from the display, modern upscalers.

### Material for the motion vector work (recorded by the user, 16 November 2026)

A 47 minute playtest of main, further into the game, with FSR 3.1.6 active for most of it
(Resolution 3200x1800 and then 2560x1440 on the 3840x2160 display; `[fsr3] object motion: 7 of
7 skinned draws paired with last frame's`). The user pressed F9 "for motion vectors" at:
seq_f49124 (1187 MB, 2206 frames), seq_f67567 (1058 MB), seq_f75137 (1517 MB), seq_f99506
(1174 MB), seq_f103289 (1499 MB), seq_f136112 (427 MB), seq_f142863 (353 MB), seq_f144408
(352 MB), all in recomp\captures (never committed), and F12 at frame 14596 (frame_f14596.nfrm).
What they show (replayed 17 November): 49124 a field fight, a shade dissolving into dark
particles; 67567 the village gate and guards; 75137 a ruin with red magic projectiles and
Grimoire Weiss; 99506 a menu over the scene; 103289 the tavern (Devola, candle flames); 136112
the Junk Heap, close on robots with lightning; 142863 and 144408 a Junk Heap room from above
with robots, rolling cylinders, smoke and sword arcs. Seen in that session's log, with FSR 3 on:
- 950 ms for one frame in the window ending at frame 63600, with 19 new shaders logged in it:
  most likely the motion form of new vertex shaders compiled, and their pipelines built, on the
  render thread (the part of the motion vector work already on the list); not confirmed.
- 987 ms in the window ending at 78000, at a loading screen (31 new shaders, 34 files opened).
- 412 ms at 35400: the Resolution setting was changed there (every scaled surface is rebuilt).
- Two frames held by a pipeline that may not be left out: 39 ms (vs C241C2AA31B867C4 ps
  96DE927CDF9CD541) and 184 ms (same vertex shader, ps C0AC7283D1789EA8), both 6-vertex quads.
- One pipeline was `ready after 1000 ms`, two draws left out for that second (vs
  051A81E76BFCC43D ps ABA8D0F7C6750FEF); fourteen others were ready in 0-63 ms.
- 53 new pipelines met (564 to 617 in pipelines_seen.txt); no crash; 5 frames skipped from
  view; 60 fps in the 60 fps stretches, 195-240 in most of the uncapped ones.

### Exposure swinging between dark and white at high frame rates (17 November 2026)

Reported by the user after a playtest at 240 fps (Frame Rate 240, VSync off, FSR 3.1 at 2560x1440):
"extreme lighting issues" in the Northern Plains. Captures: frame_f355632.nfrm (the whole screen
white: every material drawn far too bright, i.e. the game's own exposure constant), frame_f355853,
seq_f351692, seq_f364477, seq_f381408 (seq_f29592, seq_f41436 and seq_f148055 from the same session
are spare material for motion vectors). Mean brightness of the replayed recordings goes up and down
in a wave, about 300 frames from peak to peak and at times 80, between 25 and 250 of 255; replayed
without FSR 3 it is the same, so it is in the recorded constants and not the upscaler.
- Cause: the game reads each frame's luminance reduction back (072DC000, 32x2) and corrects its
  exposure a step every frame. NIER_LOG_WRITEBACK=1 in the village: at 30 and 60 fps the
  measurement of frame N arrives while frame N+1 is built; at 240 fps and uncapped while frame
  N+5 is built, because the renderer is then the slower side and three frames wait in the queue.
  Corrections made against a picture five frames old overshoot.
- Change (RendererSubmitFrame): the game hands over its next frame only when none waits and the
  frame before has given its read-backs back (`gFrameInHand`, cleared straight after the
  read-backs, before Present). Measured: N+2 at 240 fps and uncapped (5,940 of 5,940 frames), the
  same 180 fps as before in that test; at 60 fps with VSync still N+1, 60.0 fps, none skipped.
  NIER_QUEUE_LIMIT=3 is the old behaviour, NIER_QUEUE_LIMIT=1 gives N+3.
- NOT shown yet: that two frames is short enough to stop the swing. Standing in the village the
  exposure is steady at any delay; the swing needs the Northern Plains in motion, which no test
  route reaches. For the user to confirm at 240 fps.
- The swing again, on the Steam Deck in Facade at 60 fps (21 November 2026; the user: "same
  lighting issue as before but in facade"; 720p, no upscaling, VSync off, overlap on). Five
  recordings on the Deck (recomp/captures/seq_f56971, f57984, f58958, f59551, f60703; f57984
  copied to recomp\deck_logs\caps2). Replayed, f57984's mean brightness goes 54 to 144 of 255
  and back about every 14 frames while the player moves, and is flat (76) once he stands.
  - Why the Deck and not the PC: with the overlap the game was let go as soon as a frame was
    handed to the GPU, so it built a whole frame more while the GPU drew. The Deck's [perf]
    lines show the render thread 12 ms in Present and about 8 ms of GPU work a frame; the PC's
    GPU is done in 1-3 ms. Read-backs were not logged on the Deck, so "three frames late there"
    is reasoned from that timing and the 14-frame period, not measured.
  - Change (RendererSubmitFrame, overlap only): after handing a frame over, the game waits
    until the read-backs of the frame before it (the one on the GPU) have been delivered, 100 ms
    at most, before it builds the next. The frame handed over is recorded meanwhile.
    NIER_READBACK_WAIT=0 is the old behaviour.
  - Measured on the PC (NIER_LOG_WRITEBACK=1): standing in Facade (slot 3) at 60 fps with the
    Deck's timing put on (new test switches NIER_SLOW_GPU_MS=8, which holds each delivery back
    until 8 ms after the frame went to the GPU, and NIER_SLOW_PRESENT_MS=12, a sleep before
    Present): every read-back 2 frames late without the wait, 1 with it, 60.0 fps both ways.
    The desert replay at 240 fps: 1 late 58% / 2 late 42% without, 79% / 21% with, 240.0 fps
    both ways. With only NIER_SLOW_GPU_MS the PC shows 1 late either way (the game's own 60 fps
    wait hides it), so both switches are needed to imitate the Deck.
  - The user on the Deck, 2026-11-22: "facade is better"; 2026-11-25: what is left "reflects
    how it is on Xbox Series", which shows it too when the camera is aimed a certain way. So the
    remaining swing in Facade is the game's own and is left alone.
  - (Before that check: the PC never showed it in Facade, so only the Deck could tell.) If it remains, log the read-backs there (NIER_LOG_WRITEBACK=1 in the
    launch options) before anything else.
- `NIER_FPS_AT=<frame>,<index>` (test runs) sets the Frame Rate setting at a frame: the scripted
  route to a save is timed for 60 fps and does not arrive at 240.

### High frame rate game logic problems (reported 17 November 2026, nothing fixed yet)

State on 12 December 2026, from the user: Kaine's teleporting at 240 fps and her hair in cutscenes are
"mostly fixed" and stay open for now; the lighthouse hitching and Kaine's absence from the village are
closed (see the two lines below). (The heading's "nothing fixed yet" is of 17 November.)

User's playtest at 240 fps (exposure fix confirmed: "lighting is fixed"). New reports, with the
recordings that show them (recomp\captures, never committed):
- Kaine teleports to the player very often when following at 240 fps; not at 120 and below
  (seq_f617153 at 240 with the warp flash around recorded frame 700; seq_f619982 at 120, fine).
- Kaine's hair physics wrong: strands stand straight out in cutscenes (seq_f563734, frame_f571955).
- Fishing: the camera turns extremely fast and ends up at the sky (seq_f184466).
- Lighthouse hitching (seq_f165656: three frames of 148-178 ms with no shader or pipeline waits
  and the render thread idle, so the game thread itself stalls; cause not found).
- Kaine doesn't appear in the village (user's remark). CLOSED by the user, 12 December 2026: "that is
  normal game behavior".

What is known about the game's time step:
- The main loop is sub_82496D00. Each frame it calls a virtual function of the object at
  [0x827C..] (r14, vtable slot 3) that returns the frame's time in seconds as a double, caps it at
  the float at 0x820007E0 unless sub_82336F88 says otherwise, and hands it (f31) to every
  subsystem: sub_82497018, sub_82336958, sub_8211EAA8, sub_82103C50, sub_821843C8, sub_82102C48.
- sub_82102C48 stores it as a float at 0x827B8B34 (the game-wide time step; copies at 85F0845C
  and 85F50638). Measured 0.016662 / 0.011127 / 0.008314 at 60 / 90 / 120 fps, so it is real
  time and fine-grained. There is a maximum but no minimum.
- The game's code never calls QueryPerformanceCounter (sub_825611A0), KeQuerySystemTime or
  GetTickCount (sub_82561038) during play; those are only used by the libraries.
- So the three logic problems are per-system reactions to a small step (4 ms), not a bad clock.
  Not found yet: the companion's warp test, the hair solver, the fishing camera.
- Test tools: NIER_LOG_CLOCK=1 (callers of the clock functions), NIER_SCAN_F32 now reports up to
  20,000 addresses, NIER_FPS_AT=<frame>,<index>, NIER_AUTO_MOVE takes stick values up to 32767.
  The user's newest save is GAME_DATA1 (Northern Plains mailbox); a copy loads with the usual
  loadsave_args.txt when it is the only slot in the test save folder. Kaine was not seen within
  10 s of running from there at 240 fps, so the teleport is not reproduced in a test run yet.

Kaine's warp reproduced in a test run (17 November 2026, late):
- The user recorded their input (`run_boot.ps1 14400 -Playtest -Record recompecordings\kaine_desert.input`,
  never committed): load slot 3 (GAME_DATA2, saved in Facade), out the door, run in the desert
  with Kaine following, 15,000 frames at 240 fps. `toolseplay_input_test.ps1 <seconds> <label>
  [<exe>]` replays it muted on the second monitor with a copy of all the saves and the user's
  settings (log: recomp\replay_<label>.log). The route holds
  (desert by frame 9000) and Kaine warps with the white flash several times between frames 9600
  and 11800; the exact frames move by a couple of hundred between runs.
- Function coverage: `recompuntime\cover.cpp` + `cover_prologue.h`. A coverage build is the
  normal build.ninja copied to recompuild_cover with `/FI../runtime/cover_prologue.h` added to
  the cxx rule (ninja -C recompuild_cover, under a minute), its nier.exe copied to
  recompuild
ier_cover.exe. `NIER_COVER=<first frame>,<last frame>` then logs every guest
  function that ran in that window with the first and last frame it ran in and in how many
  frames. Normal builds never call it.
- First pass (frames 9600-11800, 3,125 functions): the ones that ran in only 1-7 frames include a
  family at 0x82153A08-0x82155EC0 and 0x82164360 / 0x82164CF8 (the latter called from 0x82170744
  with r4 = 0x3E on three different objects, so probably enemies, not Kaine), and
  0x821D9xxx-0x821DAxxx / 0x8225Cxxx. Not yet tied to the warp. Next: record and cover the same
  run, take the exact frame the flash starts from the recording, and look only at functions whose
  first frame is within a few frames before it; then NIER_BREAK on those for the call chain.

Kaine's warp at high frame rates: cause found and fixed (18 November 2026, awaiting the user's check):
- Kaine is a static object at 0x84883BA0 (vtable 0x8201D088; Emil's is at 0x848C50E0), found
  through the script commands that control her (`_SetKaineEnableJump` writes +9368 of it; the
  script table at 0x82740B80 pairs names with thunks). Position at +144. Her update is vtable
  +424, sub_82213DC0; the follow logic sub_821F02C0; "warp to the player" is vtable +944,
  sub_821E7C70, which calls sub_82212028.
- The cause: while she follows (state 13 or 18 at +6556), sub_82213DC0 puts her own position into
  a ring at +6912 when the game's frame counter (0x85F08468) is a multiple of 4. Once the ring is
  full, if its oldest and newest points are closer than a threshold she counts as stuck and is
  warped. At 30 fps the ring spans about six seconds; at 240 under one, and ordinary running
  doesn't cover the distance. Mid-asm hook PartnerStuckCadence at 0x82214118 (highfps.cpp) makes
  the test pass every 4/30 s of game time instead.
- A second frame count in the same family: the trail of the player's positions she follows (ring
  of 64 at +7712, sub_822559F0) gets a point every 8 frames. Hook PartnerTrailCadence at
  0x821F06FC: every 8/30 s. On its own it did NOT stop the warps (the user checked); it is kept
  because it restores the 30 fps spacing. NIER_FRAME_COUNTS=1 turns both hooks off.
- Measured with the recorded desert run at 240 fps (scratchpad warp_count.ps1: NIER_BREAK on
  sub_82212028 with the call chain): 4 warps in 20 seconds with the game's own tests, all through
  sub_821E7C70 from sub_82213DC0; 0 with the hooks.
- Wrong turns, so they aren't repeated: sub_82154BA8 is NOT the warp (it is some particle's set-up
  and runs about as often with the fix); the list at 0x847B4990 is rebuilt every frame.
- The game's frame counter is used the same way elsewhere (`& 7`, `& 3`, ... on the word at
  0x85F08458+16): every such test is a 30 fps assumption and a candidate for the other high
  frame rate problems (hair, fishing camera). Tools: NIER_BREAK now logs the guest call chain,
  NIER_WATCH_WRITE logs the full chain too.

Kaine's hair (18 November 2026): not a bug. Her hair streaming sideways while she stands is the
game's wind (the user's correction); nothing was changed for it.

Wind too strong on hair and cloth at high frame rates (21 November 2026): fixed (hook
ChainWindPush). Confirmed by the user 2026-11-25: "wind and hair physics are good" (so the
per-frame blend at chain+52 noted below needs no work).
- The user after a two-hour playtest: "the wind at 240fps is blowing quicker which is causing
  the issues in Kaine's hair and cloth physics". So the 17 November report (strands standing
  straight out in cutscenes) was the same thing.
- The code: hair and cloth are "chains" of bones (the only name in the image is the message
  "[%s] Chain Child Bone Not Exist" at 0x82017F88, used by sub_82185460). A character's update,
  sub_82205760 (chains at +2504, count +2500), asks for the wind where it stands (sub_82347368:
  the static object 0x826E1660; sub_82148408 gives the area's wind plus point sources, no clock
  in it), hands it to each chain with sub_82186448 and then simulates the chain with sub_82187030
  -> sub_82186710, which does go by time (its step is the game's time step times 60).
- The cause: sub_82186448 adds to every link's velocity (array at chain+20, 64 bytes a link,
  velocity at +16) a push along the wind of strength chain+48 x wind speed x 0.01 x a random
  factor, once a frame, with no time step. Eight times the pushes a second at 240 fps as at 30.
- The fix: mid-asm hook at 0x8218665C scales the push (f26) by time step x 30, so a second of
  wind is what it was on the console. Note this also halves the wind at 60 fps compared with
  the builds before it. NIER_FRAME_COUNTS=1 turns it off like the other highfps.cpp hooks.
- Measured with NIER_LOG_WIND=1 (logs the pushes and the links' average speed for every two
  seconds of game time), standing in the Aerie after loading slot 1 with loadsave_args.txt and
  NIER_FPS_AT=2800,<index>. Push a second for each link / average link speed:
  with the hook 0.0187 / 0.0052 at 30 fps, 0.0188 / 0.0052 at 60, 0.0190 / 0.0054 at 120;
  without it 0.0191 / 0.0055 at 30, 0.0932 / 0.0300 at 120. The test monitor held the 240 fps
  setting to 120, so 240 itself was not measured. Not looked at on screen by me.
- Not checked: the rest of the chain code for other per-frame terms (sub_82186710 blends each
  link towards its animated place by the factor at chain+52 once a frame, with no time step).
- How it was found, for the next one: the frame counter (NIER_WATCH_READ on 0x85F08468) was a
  wrong turn, the wind does not use it. Searching a dump of the image (NIER_DUMP_RANGE=
  82000000,0x7C0000 with NIER_PROFILE=900,1,exit) for words found the "Chain" message, and its
  neighbours in the code were in the profile of a run with Kaine on screen.

Fishing camera too fast at 240 fps (18 November 2026): fixed (hook FishingCameraTurn).
- Repro: `tools\replay_input_test.ps1 78 <label> nier.exe fishing.input` replays the user's input
  (slot 2, GAME_DATA1; walk to the water at Seafront, fish; recorded at 240 fps; a copy of the
  saves it was made with is in recomp\recordings\fishing_save). The rod is out by frame 12300;
  from about frame 12750 the user works the right stick and the camera swung from behind the
  player to the sky. The replay script pins the recorded frame rate (-FrameRate, 5).
- How it was found: NIER_BREAK on sub_8258CBC0 (the caller of XamInputGetState) gives the pads'
  storage: pad 0's XINPUT_STATE at 85F4FCAC, 0x228 bytes a pad, the processed values around it
  (right stick as floats at 85F4FD18 / 85F4FD1C, read through sub_8258CA90 / sub_8258CAA8).
  NIER_WATCH_READ=85F4FCA0,552,12800 during the fishing lists the readers: the ordinary camera
  (sub_821A1850) and sub_821A5830, both from sub_821A7D00.
- Cause: sub_821A5830 (the fishing camera) turns its angles (+424 across, +452 up/down) into
  degrees, adds stick * constant * sensitivity setting, and stores them back: a fixed number of
  degrees a frame with no time step. The hook at 0x821A5B68 multiplies the two stick terms
  (f29, f30) by step * 30. NIER_FRAME_COUNTS=1 turns it off for comparison.
- Check: the same replay captured at frame 13300: behind the player looking at the water with
  the hook, under the player looking at the sky without. Confirmed by the user in a playtest.
- The coverage build's build.ninja must be regenerated from recomp\build\build.ninja whenever a
  runtime file is added (it failed to link without highfps.cpp).

Recorded input replays tick for tick (18 November 2026). The user, watching a replay walk off
course: "there got to be someway to make these better".
- Why a replay drifted: the game simulates each turn of its main loop with the real time the last
  one took, and the two runs' frame times are never the same (the user's run dipped to 204 fps in
  one stretch, the replay in another), so the camera and the movement came out different and the
  same stick input walked somewhere else. Going by time instead of frame number did not fix it.
- Now (recomp/runtime/gametick.cpp, hook GameStepHook at 0x82496E60 in sub_82496D00, f31 = the
  step about to be simulated): from a recording's last route marker on, every step is written to
  <recording>.steps (one float a tick); pad lines and the marker carry the tick; a replay hands
  the game the recorded steps and looks the pad up by tick. NIER_REPLAY_BY_FRAME=1: the old way.
  Recordings without ticks (kaine_desert, fishing) are replayed by time of day.
- tools\replay_input_test.ps1: -Saves <folder in recomp\recordings> uses the snapshot of the
  saves taken with a recording (the fishing recording no longer reaches the water with today's
  slot 2); -Record <file> records the replay itself (to test replays).
- Check: lighthouse.input (slot 2, 240 fps, 15,744 ticks) replays into the lighthouse and up its
  floors, where the by-frame and by-time replays of the first recording ran into a hillside.
- Test runs open behind every other window (12 December 2026; the user asked, working on the same PC
  while tests ran): run_boot.ps1 and replay_frame.ps1 set `NIER_BACKGROUND=1`, and
  present.cpp then shows a test run's window (NIER_FULLSCREEN=0) at the bottom of the window order
  without activating it. Checked during a run: 24 visible windows above it, not the foreground
  window, and the run went on as before. Playtests are unchanged.
  - 13 December 2026: NIER_BACKGROUND=1 no longer needs NIER_FULLSCREEN=0. Any run opens at the bottom of
    the window order without the focus, in the display mode the settings ask for (borderless fullscreen
    is then the size of the screen, still behind: `SetFullscreen(true, true)`).
  - `NIER_BEHIND_WINDOW=<title>` (present.cpp) opens the window centred on the first visible window whose
    title begins with that text, kept inside that window's monitor, whichever monitor it is; with
    NIER_BACKGROUND=1 it is then hidden behind that window. Without such a window NIER_MONITOR decides
    as before. The user confirmed the game opening behind the chosen window and working; not tried
    with that window on the second monitor.
- When launching a playtest, don't redirect run_boot.ps1's output to recomp\playtest.log: that
  is the game's own log and the redirect overwrites it when the run ends.

Lighthouse hitching (18 November 2026): NOT reproduced, cause unknown. CLOSED by the user, 12 December
2026: gone since the optimizations made after it (the user's judgement; no cause was ever found here).
- The earlier capture (seq_f165656, 17 November, 11 minutes into a session): 178, 148 and 154 ms
  frames inside the lighthouse tower (side view) as the camera moves between floors; no shader
  or pipeline waits.
- The user's recording run of 18 November through the same floors: "it was smooth", and its
  steps file agrees: after the load no tick over 10 ms in 67 seconds. The replay is as smooth.
- So it needs something that run didn't have (a long session, a first visit, what came before).
- For when it comes back: NIER_LOG_STALLS=1 (gametick.cpp; run_boot.ps1 -Playtest sets it): when
  the main loop has not turned for 100 ms the log gets "[stall] ..." and every guest thread's
  stack (the first 25 stalls of a run). Look for [stall] in recomp\playtest.log.

Replays hold only at the speed they were recorded at (18 November 2026).
- A replayed fight went differently (the user: "I was hit by an enemy"). The enemies' choices
  come from the game's random numbers: an inlined rand() at over a thousand places, nearly all
  on the seed at 0x826303A0, 43 on 0x826908A0; and from its frame counter (0x85F08468). A
  recording now keeps those three words from the route's first tick (<recording>.state) and a
  replay puts them back there (gametick.cpp).
- The log gets "[route] tick N: random ..." every 600 ticks while recording or replaying:
  two runs are in step exactly as long as the first seed agrees. A recorded run and two replays
  of it at the same speed agreed at every one of 16 checkpoints over 9,000 ticks, fights
  included. The second seed differs from run to run (not traced; it did not disturb the first).
- At another speed they do not agree. The Game 1 route (recorded at 60 fps) replayed at its own
  speed and at five times it: the same through the Aerie's opening cutscene (2,400 ticks), and
  different from its end on. The cutscene ends by a real clock, not by the main loop's step (the
  user saw its pan to the tower come late). The lighthouse recording (240 fps) replayed at 240
  and at 60: different within 600 ticks, so something at a scene's start goes by real time too
  (not traced; loading is a candidate).
- So: tick-for-tick replay is for test runs on the machine and at the frame rate of the
  recording. To hold at any speed, the game's real-time clocks would have to be found and made
  to follow the recording (not started).
- God mode (asked about by the user) would not keep a route on course: a hit staggers and moves
  the player whatever the damage.

### Other aspect ratios (16:10, ultrawide): findings so far, nothing built

SET ASIDE by the user for later (16 November 2026, after these findings): "let's have this for
later". The test switches (NIER_VIDEO_WIDE, NIER_POKE_F32) are in the working copy, uncommitted.


Wanted by the user (16 November 2026): 16:10 and ultrawide; "menus, cutscenes can stay 16:9
with black bars", so it is gameplay that should fill the screen.
- The video mode's widescreen flag changes nothing: with `NIER_VIDEO_WIDE=0` (a 4:3 display
  reported by VdQueryVideoMode / XGetVideoMode) the title and gameplay pictures are the same.
- The game holds 16/9 (1.777778) as a float in four places of its image (820007E4, 826B4204,
  827B89D8, 827CE7B8) and in eighteen of its data (8487CA68 ... 84880528, 0x380 apart from the
  second on: one per some object). Found with `NIER_PROFILE=2400,1` and
  `NIER_SCAN_F32=1.777778,0.0004`; each was then overwritten every frame with 2.37
  (`NIER_POKE_F32=<address>:<value>[,...]`, new, in the swap handler) and frame 2400 of Game 3
  compared. Only 827CE7B8 changes the picture: the 3D scene is drawn with the wider horizontal
  field of view, squeezed into the same 1280x720 (so right once the surface is 2.37 wide),
  and nothing is missing at the sides, so the game's culling follows it. The health bars and
  the marks on the minimap move towards the middle by the same 0.75 (they are placed through
  that aspect); the minimap's frame and the rest of the 2D stay where they were.
- So the plan: write the window's aspect into 827CE7B8; make the screen-shaped surfaces
  (guest 16:9: 1280x720 and its reductions) wider on the host, with viewports, scissors and
  resolve rectangles scaled in x to match (about two dozen uses of Scaled / ScaledInt in
  renderer_d3d12.cpp); keep the 2D that does not follow the aspect inside the middle 16:9
  (full-width flat overlays such as fades stretched instead); show menus and cutscenes at 16:9
  with black at the sides, telling gameplay by the HUD being drawn. 16:10 is the mirror case
  (taller, not wider) and needs the field of view looked at too; not worked out yet.
- Not known yet: how to tell the 2D draws that follow the aspect from those that do not (the
  capture log does not list vertex constants; the frame capture does), and whether anything
  else reads that constant.

### 2D at the display's resolution

The Resolution setting sizes the 3D scene; the HUD, menus, text and the title screen are drawn at
the display's own size whatever it is set to (renderer_d3d12.cpp; `NIER_NATIVE_2D=0` turns this
off). A frame ends with the copy that produces the picture shown (the scanout). Before it the
game draws, into the same target and with no depth test, the final full-screen composite of the
scene and then every 2D element. `FindFlatPhase` finds that run by walking back from the scanout
copy: draws into that target that aren't depth-tested (depth test off, or one that always passes)
belong to it; it stops at the first depth-tested draw or at a copy out of that target (the
scene being captured); passes into other targets in between are left alone. In the village frame
it starts at the full-screen copy of the finished scene, then the bloom composite, then the HUD.
Those draws, and the scanout copy, run at the display's scale (`gDisplayTwelfths`: the largest
16:9 picture that fits the window against 1280x720, in twelfths) instead of the render scale:
`gActiveTwelfths` is the scale in force for the command being executed and is part of the key
of render and depth targets, so the display-sized target is a separate object from the
render-sized one with the same guest address. When the pass begins, the render-sized target's
picture is copied (scaled) into the display-sized one, unless nothing drew to it this frame
(menus drawn over the last picture); the pass has its own depth and stencil surface, cleared
once a frame (the minimap's stencil mask works); a clear that ends the frame is applied to
both targets. The composite then scales the scene texture to the display as it draws, so no
separate upscale pass exists. A window resize changes the display scale and drops every
surface, like a resolution change.
Checked: captures at render scale 0.5 and 2 in a 1280x720 window (HUD and markers sharp, scene
soft or sharp, stencil-masked minimap right); a live run at 640x360 (title, menu, save list,
gameplay HUD, pause menu) and switching to 2560x1440 while paused. Not checked: shops, dialogue
windows, movies with subtitles, loading screens, and 2D that is depth-tested (it would stay at
the render size). 3D-looking UI is unaffected by design.

### Shadow quality

PC Settings > Shadow Quality (`shadow_quality` in settings.ini: 0 Original, 1 High, 2 Very High,
3 Ultra; `NIER_SHADOW_SCALE=<1-4>` overrides) sizes the shadow map: 1024, 2048, 3072 or 4096
texels a side. The blocky character shadows were never a screen-resolution matter. Each frame the
game renders one 1024x1024 depth map of the casters from the light (commands into target 2D0/1040,
square viewport, ending in a depth copy to 07A7D000), then a half-size mask pass (target B8/640,
640x360; pixel shaders 1F81BF6889FC24EC and D0CE46D136802B42) reads that map with a hand-written
filter, nine taps one texel apart blended by the position inside a texel, and the result
(07E7D000) is laid over the scene. The map covers a wide area, so Nier fills about 5 by 15
texels: his shadow is a few squares at any render size.
`ShadowPasses` (renderer_d3d12.cpp) finds the shadow passes: a square depth copy of at least
256 texels, and the commands before it back to the previous copy (rectangles and draws through
a square viewport). They run at `gShadowTwelfths` instead of the render scale, so their depth
target and the resolved depth texture are that much larger; nothing else about them changes.
The filter's idea of the map comes from pixel shader constants the game sets: 257.z = 1024,
257.w = 1/1024, 258 = (0, 1, 2, 3) texels. For a draw that binds a shadow-scaled square depth
texture and has those constants, `ExecuteDraw` restates them for the real size (without that the
taps skip texels and the shadow streaks). Four times is the most: the map's surface is 1040 by
about 2500 guest pixels, and a texture side can't pass 16384.
Checked on captures with `NIER_SHOW_SURFACE=07E7D000` (the mask alone: squares at 1x, Nier's
outline at 4x), in the final picture of four scenes, and in a live run at 4x. Not measured: the
cost. Not done: the mask itself is still half the render size, so its edges soften rather than
sharpen at high render sizes; wide shadows (trees, clouds) come from elsewhere and are unchanged.

### Frame captures (the fastest way to work on a graphics bug)

F12 in the game (or `NIER_CAPTURE_AT=<frame>` in a test run) saves that frame's renderer commands
to `recomp/captures/frame_f<N>.nfrm` next to the draw log and the picture: every draw's shaders
(with their microcode), raw vertex data, constants, state and decoded textures, and the resolves
(framecapture.cpp; about 90 MB a frame, not committed). `tools/replay_frame.ps1 <capture>` renders
it without the game in about two seconds and writes a PNG beside it (or `-Out`); the picture
matches the game's. `-Cull 'mode,ccw'` forces face culling (captures made before culling
existed, version 1, hold no cull state). `tools/nfrm.py` reads a capture: lists commands,
prints a draw's vertex streams, histograms a bit field, returns constants. The shaders are translated again from the microcode, so translator changes,
`-PsDebug '<hash>=<expr>'` and `-Patch '<hash>|<find>|<replace>'` apply. `-Zoom 'z,x,y'` magnifies
the scene z times around the screen point x,y (0-1); it is a real close-up, not an enlarged
picture: the viewport of depth-tested draws into full-width targets is scaled, while full-screen
passes, the HUD and shadow passes are left alone. `-Skip '3,10-14'` leaves commands out and
`-Stop n` drops every draw from command n on; `recomp/replay.log` lists the commands by index
with their shaders and textures. `-Show` keeps the window open. Limits: one frozen frame, so
nothing that depends on game logic or timing; textures that the previous frame resolved are
approximated by replaying the frame repeatedly (40 times by default); texture decoding is not
redone (the capture holds decoded textures).

### Recordings (10 seconds of frames)

F9 in the game (or `NIER_RECORD_AT=<frame>[,<seconds>]` in a test run) records every frame for 10
seconds to `recomp/captures/seq_f<N>.nseq`, for faults that only show in motion and for stutter
(framecapture.cpp). Shaders, textures and data blocks (vertex data, indices, constants in
256-float pieces) are stored once however many frames use them: about 650 MB for 10 seconds at
The Aerie. Beside it a `.txt` has one line per frame: milliseconds since the frame before, new
textures (count, KB), new shaders, new data KB, and the renderer's waits in that frame (shader
compiles, pipeline creation, pipeline waits), then `frames: N`. Recording costs a little time
per frame (it hashes the frame's data), so judge stutter from the pattern, not the absolute times.
`tools/replay_frame.ps1 seq_f<N>.nseq` plays it once at 60 frames a second and saves every
`-Every`'th frame (default 6; 1 for all) as .ppm into `<capture>_frames/` or `-Out`; `-Show`
loops it in a window; `-Surface <address>`, `-PsDebug`, `-Patch`, `-Zoom`, `-Cull` work as for a
single capture, and `recomp/replay.log` lists each recorded frame's interval.
A playtest now logs to `recomp/playtest.log`; test runs keep `recomp/boot.log` (they used to share
the file when run at the same time). Test runs and replays made while the user plays also compete
with their game for the CPU and the graphics card: avoid them while a stutter is being judged.

### Playtest issues

Saves: the user's playthrough saves live in `save/` (backup in `save_backups/`). Test runs from
`tools/run_boot.ps1` (anything but `-Playtest`) set `NIER_SAVE_DIR=recomp/test_save`, a fresh copy
of `save/` made every run, so they can load the playthrough (Game 1) without writing to it. Test
routes load Game 1 by default rather than start a new game, unless the user says otherwise.

From the user's playthrough (open unless marked):
- Blocky shadows: see "Shadow quality" (a setting; the user is happy with the result).
- FIXED (confirmed by the user in play): square patches on the sheep's
  legs and beards, Yonah's dress and hair, Nier's waist cloth, AND the dust that filled the screen
  in the cutscene after the Lost Shrine boss. One cause: no face culling. Cloth, fur and hair are
  modelled double-sided as two coincident layers, every vertex twice at the same position with
  exactly opposite normals (877 of 1,234 seam pairs on Yonah's dress), and the game culls back
  faces (PA_SU_SC_MODE_CNTL, register 0x2205: bit 0 cull front, bit 1 cull back, bit 2 clockwise
  is front). The renderer drew with culling off, so the inward layer fought the outward one at
  equal depth and won in patches; the dust and light-ray effects likewise showed the faces that
  should be hidden. Now `RendererDraw::cull` / `frontCounterClockwise` (gpu.cpp BuildDraw,
  pipeline state in renderer_d3d12.cpp); a draw with both faces culled is skipped; rectangles
  are never culled; `NIER_NO_CULL=1` turns it off. In the village frame 163 draws cull back
  faces, 92 don't cull, none cull front. Found with a frame capture: showing `input.t[0]` (the
  interpolated normal) with -PsDebug gave a checker, and tools/nfrm.py showed the paired vertices.
  Dead ends on the way, all ruled out: NaN in shader 46155F8651382D13 (the select translation
  was still wrong for NaN and is fixed; its guard is now `precise`), IEEE strictness, a precise
  vertex position, broken mip levels, the 4x4 texture in slot 10 of Yonah's dress, handedness.
- Test tools added for this: `run_boot.ps1 -Record <file>` / `-Replay <file>` (NIER_RECORD_INPUT,
  NIER_REPLAY_INPUT: the pad state by frame; scripted presses still apply during a replay) and
  NIER_AUTO_MOVE=<frame>,<frames>,<lx>,<ly>[;...] for the left stick. Test runs ignore real
  controllers (NIER_IGNORE_PADS=1, set by run_boot.ps1 unless -Playtest or -Record). `recomp/recordings/shrine_roof.txt` (not committed)
  loads Game 2 (Lost Shrine: Roof) and walks through the boss door to the altar where Yonah
  lies, about 5,000 frames; Examine there only says a force blocks the way.
- DLC ("The World of Recycled Vessel"): works, confirmed by the user after getting Grimoire Weiss.
- Sparkles on Nier (single bright pixels on skin, hair and armour, e.g. capture f7338 in his
  house): NOT a bug; the user checked reference footage of the original and it shows them too.
  They are specular highlights of the character shaders at normal size (gone when zoomed in;
  the same count with and without face culling; they vanish when D461B8752A20D67B and
  EDAC9A9A457EFED6 are painted flat).
- Mouse on the menus other than the settings pages (title, pause tabs, save list, shops): the
  user reports the cursor stuck at the screen edge there while the game has focus. That is the
  camera capture (hidden, confined cursor), not a fault: no pointer exists for those menus yet.
  It needs to know when such a menu is on screen, and three cheap signals don't work: the legend
  texts "Select" 11100000 / "Confirm" 11100100 are looked up once when a menu opens (frame 854
  save list, 3300 pause menu in the load route), not every frame; a paused frame still draws the
  whole 3D scene (316 depth-tested draws against 201 in play); nothing marks a menu closing.
  Next step: log the guest call chain at those legend lookups to find each menu's object and its
  per-frame handler (as sub_8241C020 is for the settings pages), then hook that.
- Shadows "still flicker" at higher Shadow Quality (user, at 3840x2160 with shadow maps x3 / x4):
  CLOSED by the user ("we can ignore the shadows, they are pretty good now"). Never reproduced. Standing still (Game 3) the shadow mask is identical frame to frame (955 +/- 1
  dark pixels over 10 frames); in a 3-second recording of running, the mask follows the stride
  smoothly with no dropouts. Guess, untested: the nine-tap filter is one texel wide, so at a
  larger map the edge is harder and its stair steps crawl as the light's projection moves; a
  wider filter or a blur of the mask would hide it. Needs an F9 recording from the user.
- Micro stutter at The Aerie (Game 1): reproduced. Walking for 10 seconds with nothing else
  running, 6 to 7 of about 593 frames take two refreshes (while recording; 4 of 604 under the
  profiler), none with new textures, shaders or pipelines. The scene is about 670 draws a
  frame; the command-processing thread works 10.6 ms of each 16.7 ms frame on average and
  18.1 ms in the late ones, so it has little headroom. Its time (NIER_PROFILE): OnDraw 56%, of
  which texture hashing in DecodeTexture 14% (XXH3 over small textures on every use),
  AssemblePrimitives 14% (index lists rebuilt per draw), copying vertex data 9%, byte-swapping
  it 9%, allocation 7%. The game's main thread is 100% busy in sub_82579D50 <- sub_82573758 <-
  sub_8257AB38 (looks like a spin wait in the D3D library; not examined). Next: cut the command
  thread's work (memoise small texture hashes per frame, a bulk path for plain triangle lists,
  share vertex data between a mesh's passes) and see what makes the late frames heavier.
  Done since (awaiting the user's playtest): (1) command thread: only data textures (one row
  or a float format) are hashed on every use, the rest once a frame; plain triangle lists are
  taken as read and strips written through a pointer; vertex and index data are copied and
  byte-swapped in one pass into a buffer that isn't zero-filled (`ByteBuffer`). Its work per
  frame went from 10.6 to about 7.3 ms (OnDraw 56% -> 37% of the thread), late guest frames
  under the profiler from 4 of 604 to 0 of 609. The main thread's sub_82579D50 is the D3D
  library's spin wait for the GPU, not work. (2) Presentation: the user's display is 240 Hz,
  and a 60 fps frame presented at the next refresh stayed up 3, 4 or 5 refreshes depending on
  when it was ready. On a display at 120, 180 or 240 Hz each game frame is now presented with
  that sync interval (2-4), or 1 when frames are queued so no delay builds up; the display's
  rate is re-read every 120 frames (`[present] display at ...` in the log;
  NIER_PRESENT_INTERVAL=<n> forces the count, 1 turns it off). Nothing can be done this way
  for 144 or 165 Hz (60 doesn't divide them). (3) The guest vblank is 60 Hz exactly instead of
  59.94, so the game doesn't fall a frame behind the display every 17 seconds. Checked at
  120 Hz on monitor 2: 609 of 609 frames on time. IDXGISwapChain::GetFrameStatistics gave no
  usable on-screen durations in the windowed flip model, so evenness is judged by eye.
  Test runs are noisy when the user is using the machine (one run showed 40 late frames).
  User after (1)-(3): "frame pacing is much better, there are still some tiny stutters on the
  aerie". (4) Two free-running 60 Hz clocks (the vblank thread's timer and the display) still
  drift, and each crossing shows one frame too long or too briefly. The vblank thread now waits
  on the display itself: `RendererWaitDisplayVblank` (IDXGIOutput::WaitForVBlank on the swap
  chain's containing output, once per refresh in the 60 Hz period) when vsync is on and the
  display's rate is 60, 120, 180 or 240 Hz; otherwise, or if the wait returns at once or fails,
  the timer as before (NIER_NO_VBLANK_LOCK=1 forces the timer). Log: `[present] the game's
  vblank follows the display`. Test run at 120 Hz with the user's 4K playtest running beside
  it: 604 of 607 frames on time. Awaiting the user's verdict. The user plays at 3840x2160
  internal with shadow maps x3, so GPU time is the next suspect if stutters remain (F9).
- Stutter in the cutscene after leaving the library, and "the light does not come in smoothly"
  when the home appears after the prologue (user, 60 Hz display, recordings seq_f56943 = home,
  seq_f63744 / seq_f64736 = the cutscene). OPEN, two changes awaiting the user's playtest.
  What the recordings show: (a) the cutscene has about 20 frames of 33.3 ms in 10 s with no new
  shaders, pipelines or textures, render thread 11-13 ms and GPU 6 ms: frames the game itself
  was late with, not the renderer. (b) In the home the game's exposure value (the clear colour
  it resolves to 0767A000: pixel constant c256 of the D0C7E9595FC160B9 draw into the 80-wide
  target) is run down to a floor of 0.042 during the fade to black, stays there for 2 s while
  the fade lifts (only the candle flames show), then climbs x3.6 a frame for six frames to 114
  and falls back to 6 over twenty: a white flash. Found on the way (NIER_LOG_WRITEBACK=1): on a
  display at the game's own rate the frame queue, once full after a load, never drained (the
  "show queued frames for one refresh" rule only helped at 120-240 Hz), so the game ran 4-5
  frames ahead of the picture: input lag, exposure set from a measurement that old, and the
  game paced by the renderer's pops instead of the vblank (in a test run every frame took 33 ms
  for a while after the load). Changed: (1) a frame presented while others wait, at interval 1,
  is presented at interval 0 (NIER_KEEP_QUEUE=1: as before); the game is now 1 frame ahead in
  561 of 586 frames. (2) Read-back resolves are written to guest memory before Present instead
  of after (NIER_LATE_WRITEBACK=1: as before). NOT shown to fix the flash: loading Game 3, the
  exposure ramp (0.547 x1.25 a frame to 1.66, then back to 0.91) is identical to three digits
  with the game 1 or 5 frames ahead, so that overshoot is the game's own behaviour, and the
  home's may be too (not reproducible without playing the prologue again). Test runs in a
  window on the 60 Hz display still show 59.3-59.6 fps in Game 3 with old and new alike (3-4
  late frames in 10 s; the playtest's light scenes logged 60.0): not looked into.
  User, after playing the new build and checking reference footage of the console version: "it
  look to be correct", so the light's behaviour is taken to be the game's own. Which of the two
  that covers, and whether the cutscene stutter is gone, is not yet confirmed.
  `NIER_REPLAY_CONSTANTS=<ps hash>,<first>,<count>[,<target width>][;...]` lists those
  constants for every frame of a recording in replay.log.
- Pipelines not ready in time no longer hold the frame for scene geometry (awaiting the user's
  playtest). Pipelines were already built on workers, started by the GPU emulation a frame or
  more ahead; the render thread waited when one was still not there (PipelineFor). Now a draw
  that tests against a depth buffer, is not a rectangle list and has more than 6 vertices is
  left out until its pipeline is ready (MayDeferDraw): the object appears late, the frame is on
  time. Everything else still waits: full-screen and 2D quads (3-6 vertices), whose absence
  would make the whole picture wrong. Frame replays wait for everything
  (RendererSetSynchronousPipelines). NIER_SYNC_PIPELINES=1: as before. Log: `[pipeline] vs ..
  ps ..: ready after N ms, M draws left out meanwhile`, and for every wait over 5 ms that
  remains `[pipeline] ..: the frame waited N ms (state, vertices, target)`, so a playtest log
  now says which slow frames were pipelines. Also: a job somebody waits for goes to the front
  of its queue (urgent jobs are taken newest first, and in a burst the awaited one lay under
  the rest: seen as a 2.3 s wait with NIER_PIPELINE_DELAY). Tests, loading Game 3 with
  NIER_NO_PREWARM=1: with NIER_PIPELINE_DELAY=150 (every pipeline 150 ms slower) 13 pipelines
  and 496 draws left out, picture whole once they were in (frames 1500/1800/2400 looked at);
  the level's first frame still took 2.4 s there because its ten or so post-processing quads
  each waited their 150 ms. With a cold shader cache and NIER_SHADER_SALT=1 (real compile
  times): waiting as before 4 waits, 304 ms, slowest frame 226 ms; leaving out 7 waits (all
  quads), 206 ms, slowest 187 ms, 10 pipelines and 125 draws left out for at most 172 ms. So
  the gain without the pipeline list is modest; with the list, post-processing is built at
  start-up and what is left to meet in play is scene geometry, which this covers. Risks, not
  seen: something drawn once into a surface that is kept (it would stay missing); a quad with
  more than 6 vertices that a later pass depends on. The motion-vector form of a vertex shader
  (FSR 3 only) was still compiled on the render thread then; since 17 November 2026 it has a
  worker of its own (see the FSR 3.1 notes).
- The stutter in the cutscene after leaving the library, looked at again with the recordings
  (seq_f63744, seq_f64736; seq_f57737 from the same morning is as heavy). CAUSE FOUND, not
  fixed. All thirteen recordings side by side: the ones made at home on 14-15 November have 0-2
  frames of 33 ms in 600; the three heavy cutscene recordings of 16 November have 4, 7 and 19,
  the light home scene of the same session 1. In seq_f64736 the late frames come in runs with
  a fixed spacing (65149, 65153, 65157, 65161: every fourth frame, right after a camera cut
  that takes the frame's data from 733 to 831 KB), which is what a stage needing a little more
  than one refresh per frame looks like, not the virtual display's scattered late vblanks.
  Replayed at the user's settings (resolution_scale 8 = 3840x2160 internal, shadow_quality 3 =
  shadow maps x4, `NIER_SETTINGS_FILE` pointed at a copy of recomp\build\settings.ini) with
  NIER_LOG_PACING=1, which now also gives the wait for the GPU after Present: recording the
  frame takes 4.7-5.8 ms and the GPU 8-11.7 ms (average 10.5, up to 15.5), and the render
  thread does the two one after the other, so a frame costs it 15.6 ms on average and more
  than 16.7 ms in 131 of 576 frames; from frame 65141 on the average is 17 ms. The other
  cutscene recordings: 12.8 ms (27 frames over) and 14.8 ms (73 over); the home scene 6.4 ms
  (2 over). Shadow maps at x1 take 1.5 ms off, not enough. Playing over Parsec adds the
  stream's own use of the GPU on top (not measured). So the renderer is the limit there: the
  render thread waits for the GPU to finish a frame (WaitForGpu after Present, and before it
  for the read-backs) before it starts recording the next, where the two could overlap (the
  limit would be the larger of the two, 11 ms, instead of their sum). That needs per-frame
  resources in two sets (command allocator, upload arena, retired list, read-back buffers) and
  the read-backs delivered a frame later. The replay's own time between presents (33 ms at any
  resolution, even 640x360) is the cost of reading the recording, and says nothing.
  FIXED another way (awaiting the user's playtest): the frame goes to the GPU in pieces while
  the rest of it is still being recorded (ExecuteGuestCommands: every 0.25 ms of recording the
  command list is closed, executed and reset; `NIER_SUBMIT_MS=<ms>`, 0 = the whole frame at
  once as before). Every draw sets all of its own state, so a list can end between any two
  commands and only the descriptor heaps are set again; one set of per-frame resources stays
  enough, because the frame is still finished before the next begins. Replayed at the user's
  settings, ms a frame (recording + waiting for the GPU), whole then in pieces: seq_f64736
  14.8 -> 9.4 (frames over 16.7 ms: 70 -> 5 of 576), seq_f63744 11.9 -> 8.5 (16 -> 1),
  seq_f57737 13.3 -> 9.1 (36 -> 2), the home scene 6.2 -> 5.1. Recording itself gets 0.3-0.9
  ms longer (about twenty submissions a frame). Pictures: ten frames of seq_f64736 rendered
  both ways are byte for byte the same. Live: loading Game 3, 60 fps, no crash. Not tried:
  the cutscene itself in play, and a GPU other than this one.
- The display-locked vblank ran the game too fast on a monitor whose rate Windows misreports
  (found in a test window on the user's second monitor at home: reported 120 Hz, a vblank every
  6.94 ms = 144 Hz, so "every 2 refreshes" made 72 frames a second; the same with the old
  submission, so not from the change above). FIXED: RendererWaitDisplayVblank compares the
  middle one of every 31 waits with the period expected and, more than 4% off, leaves the
  vblank to the timer for as long as the display's mode and the divider stay the same. Log:
  `[present] the display reported as 120 Hz gives a vblank every 6.94 ms where 8.33 was
  expected`. After it: 60.0 fps there. The middle value, so that a virtual display's
  occasional missed refresh does not count.
  Playtest at home after it (50,400 frames, primary 3840x2160 at 240 Hz, fullscreen). With
  VSync off (the setting left from the Parsec session) frames 1-42,000 logged 60.0 in every
  window but two. At frame 42,000 the user turned VSync on: "each frame is held for 4
  refreshes", the vblank followed the display, and the game ran at 58.5; then the guard
  reported "a vblank every 4.59 ms where 4.17 was expected" (four waits took 18.4 ms), went to
  the timer, and it got worse: 51, 39 and 46 fps for three windows, 857 frames skipped from
  view, the user's recording seq_f43609 (386 frames in 10 s, a 100 ms stall about every tenth
  frame, a light scene, no renderer waits). Measured on its own afterwards (a small program
  timing 480 WaitForVBlank on each output, no game running) that monitor ticks at 240.1 Hz and
  the second one at 144.0 (reported 120). So in the fullscreen game with VSync on the
  refreshes did not come at 240 Hz: most likely a variable refresh rate, where the display's
  refreshes follow the game's presents and are no clock (the user has since confirmed that
  G-SYNC is on for that monitor). Two things were wrong: the display-locked vblank on such a
  display (the guard caught that), and what the guard fell back to, the timer with frames
  still held for 4 refreshes each. Changed: the guard now needs three readings in a row more
  than 4% off, and once it has tripped frames are presented at the next refresh
  (gDisplayTicksOff) instead of being held for a count of them. Tested only on the second
  monitor (60.0 fps, the guard trips, no skips after the load); NOT tested on the primary with
  VSync on, which is where it went wrong. The other recording of that session, seq_f48136
  (a heavy scene, 752 KB of data a frame, VSync off again), has 591 of 596 frames at 16.7 ms,
  and the log there shows the pieces at work: render thread 7.7-7.9 ms a frame (recording
  3.8-5.1, waiting for the GPU 2.6-3.7).
  The playtest after the change did not try it: the game started at 60 with VSync on for the
  first 900 frames (menus), then the user set Frame Rate to uncapped and played 87,600 frames
  that way, most windows at 240 fps, 100-190 in heavy places, no crash, no pipeline waits, no
  F9. In the heavy places the render thread takes 7.4 ms (recording 5.4, GPU 1.8) while the
  game delivers a frame every 10 ms, so there the limit is the game or the GPU emulation
  thread, not the renderer. (The "skipped from view" count read 600 of 600 in that mode: every
  uncapped frame is presented at once and none is lost; it now counts only at a locked rate.)
  So 60 fps with VSync on, on the G-SYNC monitor, is still NOT verified.
  CORRECTION after the next playtest (60 fps, VSync on, 240 Hz primary: 58.6, 59, 53.9, then
  40 fps for three windows with 442-444 of 600 frames "skipped from view", recording
  seq_f8550, and the guard silent). The user: "might need to revert back to the previous vsync
  behavior". They were right, and the variable refresh rate theory above is NOT established:
  the cause in plain sight is the queue change committed that morning (1ca514c). It was meant
  for a display at the game's own rate, but its test was `waiting && interval == 1`, and on a
  faster display a queued frame has interval 1 precisely because it is queued (frames not
  queued get the multiple, 4 at 240 Hz). So on 240 Hz every queued frame was presented at
  interval 0 and never seen, where before it was shown for one refresh: the catch-up that had
  always worked there. The recordings made at home on 14-15 November, before any of this, have
  0-2 late frames in 600 with VSync on. Changed: frames are dropped only when the multiple is
  1; on faster displays the behaviour is the previous one again. The guard is now only for a
  display that steadily runs at another rate than reported (refreshes counted against the
  real clock a second at a time; two seconds in a row more than 2% off and equal to each other
  within 0.5%): it trips on the second monitor (`reported as 120 Hz refreshes 144.0 times a
  second`, then 60.0 fps and 0 skipped) and leaves a display whose count wanders alone.
  Whether the earlier "4.59 ms" reading on the primary was the display or a product of the
  dropped frames is not known. Awaiting a playtest at 60 fps with VSync on.
  SETTLED by testing on the primary monitor itself (the user: "I think you should test on the
  primary monitor since that's what we are checking"; scratch script primary_test.ps1: muted,
  fullscreen, a copy of the user's settings, the copied Game 3 save; note NIER_MONITOR=primary
  means the SECOND monitor, atoi gives 0: leave the variable unset for the primary). Three
  things were wrong, all of them real:
  (1) the queue change dropping frames on displays faster than the game (above; fixed);
  (2) the G-SYNC display's refreshes are no clock after all: with VSync on, frames held for 4
  refreshes and the vblank following the display, the display was counted at 85.6-88.5
  refreshes a second (155.6 in the user's playtest), four waits took 46 ms, and the game ran at
  35 and then 21 fps. The game's clock followed the display, which refreshes when a frame is
  presented, which happens when the game's clock ticks: nothing in the circle keeps time;
  (3) the guard said "use the timer" only AFTER waiting for the display's four refreshes, so
  the fallback never ran on the timer either (frames 46 ms apart with interval 1).
  Now: a refused display is not waited for at all; the count is taken a quarter of a second at
  a time and two in a row more than 5% off refuse it (so within about half a second of the
  first game frames); then the timer and Present at the next refresh. Result on the primary,
  60 fps, VSync on, 3840x2160 internal: 60.0 fps in every gameplay window, 0 frames skipped,
  and with NIER_LOG_PACING 1608 of 1611 gameplay frames 15.5-17.9 ms after the one before, none
  over 25 ms, no late vblanks. The second monitor (reported 120, really 144) is refused the
  same way and runs at 60.0. A Parsec display's 1-3% of missed refreshes stays under the 5%.
  Not checked: a fixed-refresh 120 or 240 Hz display, where the lock should stay on (none
  here to test with).
  The user's playtest after it (7,200 frames, 60 fps, VSync on): "fix worked but now the
  cutscene reverted back to stuttering", "even though it reports 60fps". The log agrees with
  the second half: the cutscene's windows (frames 5,400-7,200, recording 2.5-4.8 ms) read
  59.8-60.0 fps, slowest frame 8.8-18.2 ms, nothing skipped, nothing queued. So the frames are
  all made and none is late by a refresh; what is uneven must be WHEN each is shown, which the
  log does not record without NIER_LOG_PACING. Suspected, not measured: with the timer and
  Present at the next refresh on a G-SYNC display a frame appears when it is finished, and in
  that cutscene the time to finish one varies by several ms from frame to frame (recording 1
  to 5 ms, GPU 3 to 6), where holding each frame for a count of refreshes used to even that
  out. OPEN: needs a playtest of the cutscene with the trace on.
  Traced playtest (7,909 frames, 60 fps, VSync on throughout): that suspicion was WRONG. In
  the cutscene (frames 4,848-7,248) 582-590 of every 600 frames come within 1 ms of 16.7 ms
  after the one before; what stands out is 12 frames at 33 ms, each alone (5694, 5730, 5764,
  5782, 5913, 6470, 6500, 6530, 6834, 7014, 7087, 7142; plus two at the scene's start with new
  shaders). For each of them the vblank came on time (no late vblank line), nothing was queued,
  and the render thread's own work was as usual (recording 5 ms, GPU 2.5 ms): the frame simply
  reached the renderer one tick late. So it is the game's side, the game thread or the GPU
  emulation's command thread, about once in 200 frames; the rate is about what seq_f48136
  showed with VSync off (5 in 596), so "reverted" may be the same thing noticed again rather
  than something the VSync fix brought back (not established). New for the next pass:
  NIER_LOG_PACING also logs, for every frame over 1.5 vblanks and every 100th other one,
  `[pace] command thread, frame N (late|on time): T ms = W waiting (WAIT_REG_MEM) + I idle (no
  commands from the game) + K working`. In Game 3's gameplay that reads 16.7 = 11-12 waiting +
  0 idle + 4.2-5.6 working: the command thread is never short of commands there and has 11 ms
  to spare. The cutscene sends about four times the data a frame (750-830 KB against 100-200),
  so its working time may be near the whole 16.7 ms; that is the thing to measure.
  Measured (second traced playtest): in the cutscene the command thread works 9.2-9.9 ms a
  frame (most 12.7) and waits 7 in WAIT_REG_MEM, idle 0: not near the limit on a normal frame.
  The late frames are that thread working 17-29 ms. Two kinds. (a) With a dozen new shaders
  logged in the frame before (scene starts; 61 ms at frame 2329): ShaderFor and StoreShader
  wrote each new shader's dumps (recomp\shaders\*.bin and *.hlsl) to disk there and then. (b)
  With nothing new (6024, 6973, 7098; in the first traced session 5694/5730/5764/5782 and then
  6470/6500/6530, the same group about 770 frames later): the periodic full hash of block
  compressed textures in DecodeTexture ("every ten seconds or so regardless"). Its stagger was
  `600 + (key & 255)`, but the key's low bits are the same for nearly every texture, so all the
  textures first seen in one frame, a scene's worth (88 MB in the first frame of seq_f64736),
  came due in the same frame again and again. FIXED, (b) awaiting the user's pass through the
  cutscene: (a) the dumps go to a writer thread (WriteDumpLater); (b) the stagger is a hash of
  the key (600-1111 frames) and at most 2 MB of due textures are hashed in a frame, the rest
  staying due (one larger than that still gets its turn). Loading Game 3 on the primary, the
  command thread's work in the late frames around the load went from 363 ms in all (106, 60,
  six of 19-25, 64) to 236 (52, 57, 36, three of 18-22, 31); what is left there is not looked
  into (texture decoding is the likely part), and it falls on the loading screen.
  Third traced playtest, the cutscene watched twice: NOT fixed. 7 late frames the first time
  (5536, 5595, 6219, 6398, 6460, 6792, 6857), 3 the second (13463, 14238, 14825), none with
  new shaders, each "33.3 ms = 16 waiting + 17-19.5 working" against a normal 7 + 9.5: the
  work ran past the tick by a little and the thread then waited out the next one. So the
  periodic hash was not it, or not all of it. The trace now also gives, per late frame,
  textures converted (count, KB, ms) and KB hashed in full with its ms. At the Game 3 load:
  83 textures, 42 MB converted in 29.6 ms (1.4 GB/s: the per-block TiledOffset + CopySwapped
  loop), 67 textures, 25 MB in 13.3 ms; hashing is cheap (44 MB in 1.6 ms) but 31 MB is hashed
  in full EVERY frame in gameplay there (textures in plain formats over 64 KB: not looked into
  which). Frames 1379-1382 of that load are 18-57 ms of work with nothing converted, so there
  is a third cost not yet named. The sampling profiler (NIER_PROFILE=<frame>,<seconds>) on
  Game 3's gameplay: command thread busy 37%, of the process's samples CopySwapped 8.6%
  (vertex data in BuildDraw), XXH3 5.4%, BuildDraw itself 3.9%, ReadIndices 2.3%; and one guest
  thread is busy 100% of the time in sub_82579D50 / sub_82573758 (a wait loop of the game's).
  Next: a pass through the cutscene with both the trace and the profiler on.
  Fourth traced playtest (the profiler's window, frames 5000-7100, missed the cutscene, which
  came at 6833-9400 this time): 6 late frames in it, one with 22 textures converted (7.6 MB,
  4.7 ms), the other five with nothing converted and 1 ms of hashing, each again "16 waiting +
  16.7-17.6 working". That narrow range, always just past one tick, says the thread is not
  doing 8 ms more work but is HELD until about the next tick somewhere inside what is counted
  as work. The trace now times every kind of packet (`[pace]   packets: 0x64 x1 30.4 ms, ...`
  after a late frame's line; 0x22 draws, 0x27 shader loads, 0x64 the swap) and the hand-over
  of a finished frame (`[pace] frame N: handing it to the renderer took X ms (L for the lock,
  R for room: Q frames were queued)`). At the Game 3 load the late frames are of two kinds:
  draws (52 ms with 42 MB of textures converted) and the swap packet, 14-58 ms, which is
  RendererSubmitFrame waiting for room in the frame queue (3 queued) while the render thread
  is behind with the scene's uploads. Whether the cutscene's late frames are that same wait
  is what the next pass shows.
  Fifth traced playtest: it is NOT the hand-over. The cutscene's nine late frames (7429, 7496,
  7630, 8064, 8169, 8229, 8495, 8561, and 6540 with 22 textures converted) are all draws:
  860-965 draw packets taking 15.1-17.4 ms where the scene's usual frame spends about 9 on
  them; nothing converted, 1 ms hashed, shader loads 0.3 ms, the swap 0.0, no hand-over wait
  anywhere in the scene. So the command thread's draw handling (BuildDraw) is what runs
  long, by 6-8 ms, a few times a minute; why those frames and not their neighbours is not
  known (the "held until the tick" reading above was wrong: the 16.7-17.6 range is just where
  a frame becomes late). Two ideas tried on Game 3's gameplay and TAKEN OUT again, since
  neither changed the thread's 3.9 ms a frame: sharing one vertex copy between a mesh's draws
  in a frame (only 1.1 of 11.5 MB a frame were repeats there; verified correct with a copy
  and compare, 0 mismatches) and cutting the vertex bytes from recycled blocks instead of a
  fresh allocation per draw. What the trace says about that thread in Game 3's gameplay: 375
  draws in 3.4 ms (9 microseconds each, the longest 0.5 ms), of which 0.9 ms is hashing 28.7
  MB of textures in full every frame, and 11.5 MB of vertex data copied. The packets line now
  gives the longest single packet of each kind and is also written for every 100th on-time
  frame, so the next pass through the cutscene shows whether a late frame is one draw taking
  7 ms or all of them taking longer, and what an ordinary frame there looks like.
  OPEN. Still to try: finding what the 28.7 MB hashed every frame is (a fifth of the thread's
  work in gameplay), and the sampling profiler over the cutscene itself.
  Sixth traced playtest (fresh shader cache: 3,845 shaders and pipelines ready after 12.6 s,
  once): three late frames in the cutscene (8532, 9001, 9131) and one at its start. An ordinary
  frame of that cutscene on the command thread: 831 draws in 7.7 ms, the longest single draw
  0.63 ms (1.59 at most), 32.6 MB of vertex data copied, 1.1 ms hashing 32.5 MB. The late
  ones: 909-962 draws in 14.9-16.7 ms, the longest draw 2.7-4.0 ms, 35-37 MB of vertex data.
  So a late frame has a tenth more draws and data, one draw four to six times the usual
  longest, and the rest slower as well; no single cause. The profiler can now start by
  itself: `NIER_PROFILE=work<ms>,<seconds>` begins when the command thread's work has averaged
  that many ms a frame (GpuCommandWorkMs, smoothed over about a second; work7.5 is the
  cutscene, gameplay being 2-5).
  The profile of the cutscene (30 s from frame 5408, NIER_PROFILE=work7.5,30): command thread
  busy 59.4% of the time (9.9 ms a frame). Of the process's samples: CopySwapped 17.1% (14.6
  from BuildDraw's vertex data, 2.5 from ReadIndices), BuildDraw itself 8.5%, XXH3 6.3% (the
  full hash in DecodeTexture), ExecuteStream itself 5.8%, ReadIndices 7.4% with what it calls,
  the heap about 8% (operator new 4.4, RtlSizeHeap 2.7, memset 1.4, the command list's
  emplace_back 1.5), DecodeTexture 8.9% with what it calls, a std::set copied per draw 1.5%.
  No one thing; the largest, vertex data, is 32 MB a frame at about 13 GB/s. The render
  thread's 37% is mostly its own memcpy of the same bytes into the upload arena (9.4%) and
  ExecuteDraw (4.4%).
  What is hashed in full every frame (new `[pace] full hash of texture` lines): nine plain
  RGBA8 textures (format 6), 29 MB in Game 3's gameplay, the largest 2048x2048 (16 MB) and
  1024x1024 (4 MB). They cannot simply be sampled like the block compressed ones: plain
  textures are where the game edits in place (its text sheets, a glyph at a time), a sample
  would miss a small glyph, and Windows' write watch is not available because guest memory is
  mapped views of a section (memory.cpp). Left as it is.
  Uncapped (user's test, 240 Hz, VSync on): 240 fps in gameplay, 104-130 in the cutscene, and
  there the command thread's frame is all work (9.7 ms = 0.0 waiting + 9.7 working): it is
  the limit of the frame rate in that scene, render thread 7.4 ms (recording 5.3, GPU 1.8).
  So: at 60 fps the cutscene's occasional late frame, and uncapped its ceiling of about 105
  fps, are the same thing, the command thread's draw handling, which is already spread over
  several medium costs. What would change it is structural (the vertex bytes copied once
  instead of twice, straight into memory the renderer uploads from; or that copy done by
  helper threads, which needs care with buffers the game rewrites between draws). Not started.
  DONE instead, awaiting the user's pass through the cutscene: vertex copies are kept from
  frame to frame (BuildDraw: gVertexCache, by where the bytes came from and an XXH3 hash of all
  of them; RendererDraw's ByteBuffer now shares its bytes between copies). A draw whose
  vertices are unchanged since an earlier draw, in this frame or a later one, takes the copy
  made then: no copy, no allocation. Ranges whose bytes are new three times running are just
  copied for 120 frames before being tried again; ranges under 4 KB are always copied; copies
  not drawn from for 120 frames are dropped (15 when over 768 MB are held). The renderer
  uploads a copy shared by several draws of a frame once. `NIER_NO_VERTEX_CACHE=1` off,
  `NIER_VERIFY_VERTEX_CACHE=1` copies anyway and compares, `NIER_VERTEX_CACHE_AB=1` switches it
  on and off every 300 frames. Loading Game 3 on the primary: 11.3 of 11.5 MB a frame are
  taken from kept copies, 27 MB held, and the verify runs logged no difference. Measuring it
  took care: from one run to the next the command thread's time differs by about half a
  millisecond (3.8 to 4.8 for the same build and settings), more than the change, and the
  first comparisons between runs pointed both ways. Within one run (the A/B switch, two
  runs): 3.14 and 3.21 ms a frame with the cache, 3.93 and 3.78 without, i.e. 0.6-0.8 ms less
  for 11 MB of vertex data; the render thread's recording 2.20 against 2.34. The cutscene has
  32 MB a frame, so about 2 of its 9.9 ms should go; not measured there yet.
  Measured there (user's traced playtest, 60 fps, VSync on; the cutscene at frames 9,600 to
  12,000): the command thread works 6.9-8.0 ms a frame where it was 9.1-9.9 in the passes
  before, 0.5 MB of vertex data copied and 33 MB taken from kept copies, 36-61 MB held; the
  render thread's recording 4.3-4.5 ms where it was 5.2-5.5. Late frames in the scene: one at
  its start (18 ms of work with 3.6 MB of new vertex data) and one where the thread worked
  11.9 ms and sat idle for want of commands (the game's side); none from the command thread
  running long mid-scene, where the six passes before had 3 to 12 each. One pass, so the
  count may be luck; the 2 ms is not.
  The user after that pass: "Still hitches". What the frame trace of the scene holds (2,551
  frames, timer and Present at the next refresh on the G-SYNC display): 2,445 within 1 ms of
  16.7 ms after the one before, 73 off by 1-2 ms, 15 by 2-4, 12 by 4-8, 6 by more than 8. The
  large ones: the scene's first second and a half (31.8 ms at 9617, 22.2 at 9685, 42.7 at 9695,
  29.2 at 9697: new vertex data and textures arriving); 75.9 ms at 11613, where the render
  thread waited 58 ms for the swap chain to take a frame, straight after `[input] glyph
  style: keyboard` (a key was pressed; three frames queued meanwhile and were then shown 11-13
  ms apart); 31.5 ms at 11787, again the swap chain (15 ms). The small ones are frames
  shown 2 ms late followed by one 2 ms early, about twice a second: with a variable refresh
  rate a frame appears when it is finished, and the time to finish one varies. Which of
  these the user means is not known; asked.
  The user, after a long session switching between 60 and uncapped: "hitching is not a thing
  with frame rates above 60fps, 60fps still has the hich" (distinct hitches; no F12 marks).
  That names the difference. Above 60 the game is paced by a limiter (GuestRefreshHz() == 0:
  the vblank comes when a flip is queued, no sooner than the cap allows, gpu.cpp's vblank
  thread), so a frame that is a millisecond late is shown a millisecond late. At 60 the vblank
  is fixed, and off the display's own refreshes it was a timer's: a frame that missed a tick
  by a millisecond waited for the next, 33 ms. Everything found in that cutscene today (the
  command thread a little over its 16.7 ms, a few times a minute) only shows because of that.
  CHANGED, awaiting the user's playtest: at 60 with VSync off, or on a display whose
  refreshes are no clock (gDisplayTicksOff), the game is paced by the limiter with a cap of 60
  (pcsettings.cpp LimiterAt60: GuestRefreshHz() then returns 0 and FrameRateCap() 60;
  `NIER_FIXED_60=1` keeps the timer). With VSync on and a display refreshing at a multiple of
  60 nothing changes: the vblank is the display's and frames are held for whole refreshes.
  gDisplayTicksOff is cleared when the display's reported rate changes. Loading Game 3 on the
  primary, 60 fps, VSync on, 2,800 frames each: with the fixed tick four frames over 21 ms (the
  two load frames, and 27.7 and 33.7 ms later on); with the limiter only the two load frames;
  60.0 fps and 16.68 ms average either way.
  The user's playtest after it: "hitching is gone at 60fps" (uncapped for 14,400 frames, then
  60 with VSync on for 8,844, the cutscene included). But the trace says that stretch did NOT
  run on the limiter: the display check never tripped, every frame was presented with interval
  4 and the vblank followed the display throughout, with no late vblank. So this time the
  G-SYNC display kept to 240 refreshes a second with frames held for four each, and the
  display-locked path did the pacing: 8,417 of 8,844 frames within 1 ms of 16.7, 414 off by
  1-4 ms, 11 by 4-12, 2 by more (40.4 ms at 20234, 33.5 at 21886), and two late frames from
  the command thread in the whole stretch. Why the display behaved this time and fell to
  85-156 refreshes a second in the sessions before is NOT known (those started at 60 from the
  title; this one came to 60 from uncapped, in play; and the command thread is 2 ms faster
  now, so there were fewer late frames to start the slide). The limiter at 60 therefore
  stands verified only by the test run above; it is what the game falls back to if the
  display's count goes off again.
  SHELVED by the user (16 November 2026): the hitches at a scene's start and at a save load
  (frames of 22-43 ms as a scene's vertex data and textures arrive, over 100 ms at a load:
  texture conversion at 1.4 GB/s, the frame queue full while the renderer uploads). "can be
  shelved since the major scene has been fixed". Not to be picked up unless asked.
  Also shelved "for now" by the user the same day: the uncapped ceiling in heavy scenes (the
  command thread at 105-130 fps in that cutscene). Order given for what is next: aspect ratios
  other than 16:9 first, then the motion vector work (rigid moving objects, particles, and
  the FSR 3 motion form of vertex shaders still compiled on the render thread).
  xxhash is now compiled inline in gpu.cpp with the runtime's flags (XXH_INLINE_ALL; the
  linked xxhash.lib is built without AVX2). The texture hash times did not change with it
  (0.8-0.9 ms for 28.7 MB either way), so the library was not the slow part it looked like.
- Vertex shaders nobody has drawn yet are on the pipeline list too (awaiting the user's
  playtest; nothing in play is expected to look different, only first-use builds get shorter).
  The archives' model and effect files (X.MDV/X.MDP, X.EFV/X.EFP, X.2DV/X.2DP) hold 627
  distinct vertex shaders with blank fetch instructions; play had recorded 199. What the
  console's D3D writes into them, worked out from the recorded ones (tools/pipeline_list.cpp
  VertexForms has the rule in full): the shader's header record has an input table (count at
  record+28, entries at record+40: instruction index in bits 0-11, usage 12-15, usage index
  16-19, a flag 20-23); the fetches are rewritten in the order of the mesh's vertex elements,
  each keeping its input's register; format, sign bits, swizzle, stride and offset come from
  the element's declaration type; fetches inside the 8 dwords a full fetch brought in are mini
  fetches. The meshes' declarations are in the header files (12 bytes an element: offset,
  type, usage/index/0x78; seven types in the whole game: FLOAT3 2A23B9, HEND3N 2A2190,
  FLOAT16_4 1A2360, FLOAT16_2 2C235F, DEC3N 1A2187, UBYTE4N 1A2086, UBYTE4 1A2286), but they
  are not needed: in every recorded case the layout is exactly the shader's own inputs in one
  fixed order (position, weights, indices, normal, texture coordinates, tangents, colours), and
  23 recorded shaders use layouts that are in no file. So the forms are made from the inputs
  alone, with each texture coordinate tried as two and as four half floats and each tangent
  tried present and absent: 2,396 forms, of which 2,216 are new on the list. Check: 180 of the
  182 recorded vertex shaders whose stored copy is in an archive are among the forms, bit for
  bit (the other two are stored outside the V/P file pairs). First start with the new list:
  3,281 shaders, 0 different from the list, 0 untranslated, ready after 10.4 s (once; 0.3 s
  after that); the shader cache grows to 3,284 files, 100 MB; the list from 123 KB to 624 KB.
  Not measured: how many of the new forms the game ever draws, and so how much it saves.
  Scratch tools used for the analysis are not kept in the repository.
- Crash while preparing shaders at start-up (user's playtest, once; ten test starts after it did
  not crash): C0000005 at host address 0x18 in all seven pipeline workers at the same moment,
  in CreatePipeline where it copied a shader's ComPtr<ID3DBlob> out of its future (AddRef on a
  blob whose memory had been freed; found with llvm-symbolizer --inlines on the logged
  PipelineWorker+0x547). Cause: a d3dcompiler blob's reference count is not safe to change from
  several threads at once. Measured with a small program: D3DCreateBlob, then balanced
  AddRef/Release from 8 threads, ends in heap corruption (exit C0000374) every time. The
  workers each took and dropped a reference to the shaders their pipelines share, so now and
  then the count came out short and the blob was freed. Not new with the pipeline skipping; it
  has been possible since pipelines got several workers. Fixed: the blob is held only by its
  entry in gShaderJobs.results, for the whole run, and CreatePipeline and ShaderBlob use plain
  pointers (no reference counting outside the shader worker that made it). Not provable by
  test, since it never reproduced: 16 starts and one loaded game since, none crashed.
- "Noticing some hitching" (user, playtest with a fresh shader cache, 3 minutes). CLOSED by the user,
  12 December 2026: hitching with a fresh cache is normal. The log:
  gameplay windows at 59.1-59.4 fps with the slowest frame under 10 ms and no `[pipeline]`
  lines at all, so neither pipelines nor slow frames: about 4-5 refreshes missed in 10 s. The
  playtest before it (same queue code) logged 60.0 in gameplay. The display both times is
  reported as 60 Hz, and Win32_VideoController shows why: the active display is a "Parsec
  Virtual Display Adapter" at 1600x1200, 60 Hz (the RTX 4090's own output is listed at
  3840x2160, 240 Hz), i.e. the user is on a streamed virtual display, whose vblank is not a
  monitor's. Not yet asked whether both playtests were over Parsec. Measured in windowed test
  runs on that display with the new `NIER_LOG_PACING=1` (one line a frame: time since the last
  present, wait for the swap chain, recording, read-backs, Present, frames queued, interval):
  a frame is 5 ms waiting for the swap chain + 3 recording + 7 waiting for the GPU; in 1200
  gameplay frames 10-13 intervals of two refreshes, each one a frame where the swap chain's
  wait was 22 ms instead of 5, i.e. the frame before it missed its refresh after being
  presented on time. The count is the same with read-backs before or after Present
  (NIER_LATE_WRITEBACK) and with `NIER_QUEUE_CUSHION` 0 or 1 (frames allowed to stay queued,
  default 0); NIER_KEEP_QUEUE=1 gave 149 (33 ms frames for seconds after the load). So in
  these tests the missed refreshes come from the display side, not from our frame times. With
  the queue drained each one shows as a repeated picture and then a skipped one; whether the
  old full queue hid them better in steady play is not measured. `[present] last 600 frames:
  N shown with none queued behind them, M skipped from view` is logged every 600 frames.
  The user confirmed both playtests were over Parsec, so the display did not change between
  them. CAUSE FOUND (windowed tests): NIER_LOG_PACING=1 also logs `[pace] vblank N (frame M):
  X ms after the one before, its handler took Y ms` for a late vblank or a slow handler. With
  no frames queued every long interval is a late vblank: IDXGIOutput::WaitForVBlank on the
  Parsec virtual display returns a refresh late (33 ms) 10 to 33 times in 1200 frames, the
  handler in the game takes 0.0 ms, and the game runs exactly one frame a vblank, so it loses
  that frame. Presents with interval 1 are held a refresh too at times (swap chain wait 22 ms
  with a frame queued). With VSync off (NIER_VSYNC=0, or the setting: the vblank is then the
  timer and frames are presented at once) 0 long intervals and 0 late vblanks in 1200 gameplay
  frames, 60.0 fps in every gameplay window; the timer alone with VSync on
  (NIER_NO_VBLANK_LOCK=1) still had 12. How many refreshes that display misses seems to vary
  from session to session (60.0 in one playtest, 59.2 in the next, same code path). Not done:
  choosing this by itself on such a display (late vblanks counted, or the adapter's name): the
  user will set VSync off by hand over Parsec. Playtest after (12,000 frames): 60 fps in 18 of
  20 windows, 1 frame skipped from view, no crash; the first pipeline left out in real play
  (`vs E57CD156111D2B4C ps B12CB4FE50555DD0: ready after 47 ms, 15 draws left out`). User:
  "The game was smooth overall, some of the hitching might just be latency due to Parsec" (they
  stream from home to their workplace, 13 miles away), so what is left to see there cannot be
  told apart from the stream; smoothness is best judged on the real monitor.
- FIXED (confirmed by the user in play): the Aerie boss's red orbs
  showed their whole quad as a square. Not the resolution work (it shows at 1x with the 2D pass
  off): the renderer had no alpha test. The orbs are 19 quads drawn with the 2D shader (vs
  E51E77673993E73F, ps A87A2B7182F92D9D, an RGBA8 2048x128 sprite strip, blend 000E0706: colour
  by source alpha, alpha by the CONSTANT alpha factor); outside the orb their alpha is almost
  zero, so the colour is untouched but the target's alpha is rewritten over the whole quad, and
  the passes after it that read that alpha show the quad. The console drops those pixels with
  the alpha test. Now: `RendererDraw::alphaFunc` / `alphaRef` from RB_COLORCONTROL (0x2202:
  function bits 0-2, enable bit 3) and RB_ALPHA_REF (0x210E, float), handed to pixel shaders
  in the System constants and applied at the end of every translated pixel shader (so every
  pixel shader recompiles once). The only test seen so far: function 6 (greater or equal),
  reference 2/255. Also new: the blend constant (RB_BLEND_RED..ALPHA, 0x2105-0x2108) is passed
  to the card (`OMSetBlendFactor`); it was left at zero. Captures are now NFRM version 3 /
  NSEQ version 2 (both fields); `replay_frame.ps1 -Alpha '<ps hash>,<function>,<reference>'`
  and `-Blend 'r,g,b,a'` force them on older captures, `-Only <n>` takes one frame of a
  recording as a single capture.
- Depth of field "a bit low res" (user, cutscene with Kaine; recording seq_f17594). The game's
  depth of field is a mip blur: C42C4BC07882DC33 copies the picture to 512x512 (07184000) with
  one sample a texel, C2DA0F3502D52B51 builds each smaller level from the one before (four
  taps; the same chain feeds the exposure read-back), and AE4637CCAACCEBD4 picks a level from
  the depth (log2 of the circle of confusion) and blends it with the sharp picture. Two built-in
  shader improvements (xenos_shader.cpp, by shader hash; NIER_ORIGINAL_EFFECTS=1 leaves them
  out): the first copy averages 4x4 samples over each texel's footprint, and the chain is read
  with a bicubic B-spline filter at the two nearest levels. In the replay the blurred figure's
  edges lose their stair steps and the mean brightness is unchanged (103.1 before and after).
  Awaiting the user's check. Fine texture detail still shows through weakly blurred areas; that
  is the sharp picture in the blend, not the blur.
- FIXED (confirmed by the user in play): the sphere
  around Kaine was a solid bright disc; in the original (the user's screen recording) it is a
  glowing red rim with a see-through centre. Cause: no generated pixel parameter. With
  SQ_PROGRAM_CNTL (0x2180) bit 18 set, the console replaces the interpolator numbered in
  SQ_CONTEXT_MISC (0x2181) bits 8-15 with the pixel's position (xy, whole pixels) and the sign
  bit of x set on a back face. The game's two-sided materials read it as `1 / x >= 0` and flip
  the normal for back faces; the sphere's layers (ps 977F5D4A37D9C39A, 4EEE96B916E520A0, the
  dark shell DCFB0D9513F263B2; no culling, additive) then light only the rim (fresnel to the
  fourth power). Without it every face counted as a front face and the far half of the sphere
  glowed at full strength. Now `RendererDraw::paramGen`, `paramGen` / `systemExtra.x` in the
  System constants, an SV_IsFrontFace input and a prologue in every pixel shader
  (xenos_shader.cpp). Seen live: interpolator 4 (B6D8EB27C0AE69CC), 5 (D461B8752A20D67B, the
  character material: its two-sided parts were lit as front faces too), 6 (46155F8651382D13).
  The point-sprite part of the parameter (zw) is zero. Captures: NFRM version 4 / NSEQ
  version 3; `replay_frame.ps1 -ParamGen '<interpolator>,<ps hash>[,...]'` for older ones.
  To look at a video reference without ffmpeg: copy it beside a one-line HTML page, serve the
  folder with `python -m http.server`, open it in the built-in browser, load the file into a
  blob (the plain server can't seek), set `currentTime` and take screenshots.
- DLC notice on Continue ("The quest "Recycled World" is now available." and where to find it:
  info-window messages 2481 / 2482, two pages to confirm on every load) is skipped: sub_8219B0D0
  shows it through sub_823C5140 while a flag at its object +0x20C00 is set, then clears the flag;
  the hook `SkipDlcNotice` at 0x8219B300 clears the flag and jumps past (xam.cpp;
  NIER_DLC_NOTICE=1 keeps the notice). The load route in loadsave_args.txt still works; its
  extra A presses now land after the save has loaded.
- Quit to Desktop replaces the title menu's fourth entry, "Downloadable Content" (it only opened
  the Xbox Live store, and was selectable only when signed in to Live). The title object's flag
  at +3043 means "offer the entry"; `TitleEnableQuit` at 0x82197498 (its setter, r4 = 1) and
  `TitleKeepQuitEnabled` at 0x8219B0B4 (r11 = 0, so sub_8219AF70 doesn't clear it) keep it on.
  Confirming the entry (sub_82199788, cursor +3020 == 3) reaches `TitleQuitToDesktop` at
  0x82199B20: settings are saved and the process ends, as closing the window does
  (pcsettings.cpp). The label is two DXT3 images (letters 213x14, glow 225x26), redrawn as
  "Quit to Desktop" by `TitleLabelFor` (glyphs.cpp) in the image's own colour and peak alpha. The letters image is too short for descenders (the
  original wording had none; anything below it was lit by the glow alone, so Q and p looked half
  lit): `DrawPromptMask` takes a row band, fits capitals plus descenders at 60% depth into it
  (the text comes out about 7% smaller).
  The user found it dead at boot and working after backing out of New Game (never reproduced
  in a test run, where it worked at boot): the flag is cleared when the title object is set up
  (0x8219ACF8) and the setter is called from one place only (0x8219B1E8, after the game
  re-checks its DLC), so `TitleInitQuit` at 0x8219ACFC now sets it at set-up too. Confirmed
  by the user ("all good").
  NIER_TITLE_DLC=1 keeps the original entry and label. Checked in a test run (entry
  highlights, confirm exits with code 0); not yet tried in a playtest.
- "Press START to Skip" in cutscenes: text 11202000 now returns "Press <ICON=13> to Skip"
  (confirmed by the user). `<ICON=n>` in game text draws cell n of
  the button atlas (0 A, 1 B, 2 X, 3 Y, 4-7 LT RT LB RB, 8 L, 9 R, 11 R3, 12 Back, 13 Start,
  16-19 d-pad right left up down); the tutorials use it.
- PC settings menu: phase 1 done (see "PC Settings page"). Still to come, by phase: mouse input and
  rebinding (controllers and input-aware glyphs are done, see "Controllers and button glyphs"); graphics quality
  (resolution scale, shadow resolution, ambient occlusion); a Vulkan renderer (then DX12 / Vulkan).
- Fixed (confirmed by the user): missing colour in the 3D scene (house grey, open world
  washed out; HUD and 2D fine). The final composite (ps A386CE74148E6F9C) converts to HSV, adjusts,
  and converts back inside a `setp_ne_push` branch. We translated the predicate push as
  `a.w <test> && b.w == 0`; Xenia's ucode.h has `a.w == 0 && b.w <test>` (and the result uses the x
  components the same way). With a = 0 the branch was never taken, leaving only the value channel.
- Fixed: the storage messages at the title screen are skipped (see "Storage messages" below).
- Fixed: "Select Device" removed from Options / pause Game Settings and the save list (see below).
- Fixed in memory, not yet seen on screen (12 December 2026, not committed): "console" is "PC" in
  the save messages ("Saving game data. Please don't turn off your PC." and five more: loading and
  erasing game data, creating and loading system data, checking the storage device).
  `SaveTextsSayPc` (pcsettings.cpp), with no change to the game's code or hooks.
  - These messages are NOT in the text table of sub_823CB8C8 (a first attempt there changed
    nothing). They are in the window system's string pool: 64 KB at 0x85800818 with the bytes in
    use in the word after it (0x85810818), part of the object at 0x857E7120. sub_823C50C8 (from
    sub_82190D40) clears and refills it from the window files whenever a scene loads; each string
    is added by sub_823C3CC0, which returns its address in the pool (keys such as
    `INFO_SYS_MES_NOW_SAVING_SID` and `INFO_WINDOW_SAVE_LOAD_50` lie beside the texts).
  - The words are changed where they lie ("your console." to "your PC." and the string's end; the
    rest of the old tail stays behind it as a stray "ole."), so no address moves. The pool is looked
    over when its size has changed or a remembered changed string no longer reads "your PC.": a
    refill ends at the same size as before, which the size alone missed. Called from the text
    lookup hook (PcSettingsText) and from the save message wrapper (ShowSaveMessage, xam.cpp).
    `NIER_STORAGE_MESSAGES=1` keeps the game's wording.
  - Tested: on the scripted route into Game 1 the log reports 6 texts changed twice (title, then
    again after the refill at the load) and `NIER_SCAN_TEXT` finds no "your console" left. Not
    seen on screen: the route's saved frames show no save message (the picture stands still while
    the save loads). To be looked at when the user next saves.
  - `NIER_SCAN_TEXT` skips a page under `NIER_WATCH_READ` (it is inaccessible), so don't use both
    on the same text. Other "console" texts found and left alone: the PAL-50 display notice
    (UTF-16, in the image at 0x82096100, never shown here).
- Gardening and the clock (13 December 2026, the user asked; read in the recompiled code, not run):
  the garden goes by the real date and time. sub_821845B8 fills a date (year, month, day, hour,
  minute, second, milliseconds) from the runtime library's GetLocalTime (sub_8255C858: KeQuerySystemTime,
  minus a time zone bias from sub_82561760, RtlTimeToTimeFields). Its only callers are garden code:
  sub_82356C80 (r4 field 0-2, r5 plot 0-4, so 15 plots of 24 bytes at about 0x84CC6BA0+2456) stores
  the date when something is planted; sub_82353358 counts the days from a stored date to now (leap
  years and month lengths) and sub_82353560 returns the hours gone by as a float (days x 24 + hours +
  minutes x a constant). A stored date later than now (clock set back) takes a separate path, a
  constant, not followed. Here KeQuerySystemTime is the PC's clock (GetSystemTimeAsFileTime, kernel.cpp).
  - Save dates in local time: FIXED 13 December 2026. The bias was 0 because the
    library's GetTimeZoneInformation (sub_825698E8 -> sub_82569D70) reads the console's time zone
    with ExGetXConfigSetting, category 3, settings 1-7 and 0xC, and the port answered none of them
    (`[xconfig] unhandled category 3 setting 0x1` in every log), so the call failed and the zone
    counted as none: the save list showed 2026/11/30 00:49:50 for a file written 2026-11-29 16:49
    local. ExGetXConfigSetting (gpu.cpp) now gives setting 1 as the PC's bias in minutes as it is at
    that moment, daylight saving included, and zero for 2-7 and 0xC (no daylight dates, so the
    library adds nothing). `NIER_UTC_CLOCK=1` gives UTC as before.
  - The garden is kept on UTC on purpose: when the question comes from sub_821845B8 (found in
    GuestCallChain) the bias is 0. Its planting dates are stored in the save in the clock of the
    time; moving that clock would set crops planted before the change back by the zone's offset
    west of UTC (and, for the first hours, onto the not-followed "date later than now" path), or
    ahead east of it.
  - Tested: the log reads `[xconfig] time zone bias 480 minutes` (UTC-8) and the load list shows
    2026/11/29 16:49:50, 2026/12/12 14:45:13 and 2026/11/29 16:49:50, the files' own local times; so
    the list's date comes from the file's time and saves made before the fix read right too.
    NOT tested: the garden's exemption (no garden visited in the run; its log line
    `... for the garden's clock (kept on UTC)` was not seen), and a daylight saving change.
  - `NIER_LOG_CLOCK=1` logs each distinct caller of KeQuerySystemTime, to confirm this in a run.
- Sky and lighting (13 December 2026; the user asked whether a shift works: "the sky stays the blue
  sky most of the time"): NOT checked in the code or in play. There is no day and night cycle. What
  the user found by searching (unsourced summaries): the look is set by the area and by story
  scenes, and entering an overworld zone such as the Northern or Southern Plains is said to pick
  sunny or overcast at random. If that is right and the port never shows overcast plains, that
  would be a bug here (the random numbers, or how the choice is applied). To check: enter the
  plains from the village a number of times and note the sky, or find the choice in the code.
- CLOSED by the user the same day ("i was wrong it's intended"): "looks like a graphical bug on the bird's shadow" (the user,
  playing at 3840x2160, about 185 fps; the two white birds on the bird bath in the mansion's garden).
  Taken at the user's request: `frame_f57459.nfrm` and the recording `seq_f58042.nseq` (10 s, 1849
  frames, 744 MB) in recomp\captures. What the bug looks like was not said. Seen in a replay of the
  frame (1280x720, and zoomed 3x on the birds): the near bird has no visible shadow on the bath's top,
  and a soft pink-violet patch on its breast; whether either is the bug, or the bird's own texture,
  is not known. Nothing in the shadow passes was looked at yet. Replay zoom at 2.5x around 0.62,0.78
  gave a black picture with only the HUD (not looked into).
- Fixed (confirmed by the user): village fog with the Game 2 save. The camera-attached mist
  emitter (effect 0x220, ~330 faint sprites) is normally drawn straight into the scene; in some
  states the game draws it into a half-resolution layer (EDRAM 0x2D0, 640x360) and composites it.
  D3D clears that layer with a depth fill: a depth-only rectangle (always pass, depth write)
  through a 4x MSAA depth surface at the same EDRAM base as the colour surface, which overwrites
  the colour pixels. Our colour and depth surfaces are separate, so the layer was never wiped and
  the mist accumulated frame on frame. gpu.cpp now turns such a fill (mode 5, rect list, depth base
  == colour base) into a clear of the colour target with that base and width, value = 24.8 depth
  read as 0xAARRGGBB. Ruled out on the way: DLC, 60 fps, game clock, emitter state (identical in
  Game 1 and Game 2). Debug aids added: `NIER_BREAK_DUMP=rN@offset:bytes` (follow a pointer),
  `NIER_BREAK_IF=<offset>:<hex>` + `NIER_BREAK_W8=<offset>:<value>` (poke matching objects),
  `run_boot.ps1 -SaveSlot N` (test copy keeps only that save; route in recomp/loadsave_args.txt:
  A every 200 frames from 760 handles Continue, two DLC notice pages, select, confirm).
- Quit to Desktop: replace the title menu's "Downloadable Content" (store only). Its label is a
  texture (not the text table), so it needs texture replacement (also wanted for button glyphs);
  the entry is greyed out without Xbox Live.
- Fixed: music silent after the intro; crash at frame 42445 (switch index); fullscreen option.

### Storage messages

The title screen showed "Checking system data.", "Loading system data. Please don't turn off your
console.", "System data loaded." and, before the save list, "Checking storage device. Please don't
turn off your console." (about 4.5 s in all). They go through the system message box at 0x826920F0
(+4 type, +8 state, 0 = idle, +12 text, +16 seconds left; animated by sub_82184090): open
animation, a minimum time (1.0 s, 1.3 s from the constant at 0x8200EA64), close animation, and the
save state machines (sub_8213D208 check, sub_8213D488 load) wait for the box to go idle. The
message call sub_8213BE50 (virtual, reached only through the indirect call table; r4 mode, r5
message, f1 seconds) is wrapped in xam.cpp to drop messages 0 and 7 (mode 2) and 8 (mode 0); the
box stays idle and the saves load at once (save list at frame ~800 instead of ~980 on the scripted
route). `NIER_STORAGE_MESSAGES=1` keeps them. `NIER_POKE32=<address>=<value>,...` overwrites image
words at load (experiments).

### Controllers and button glyphs

Input goes through SDL3 (input.cpp; `tools/get_sdl3.ps1` fetches the official VC devel package into
`tools/SDL3`, hash-checked, not committed; `SDL3.dll` is copied beside the exe). An SDL thread owns the
devices; every connected controller (Xbox, DualShock 4, DualSense, Switch Pro, USB or Bluetooth)
drives player one, merged, with rumble renewed every 0.7 s (SDL rumble has a duration); the
touchpad click doubles as Back. The keyboard still acts as player one's pad. `InputLastStyle()`
tracks the device used last (Xbox / PS4 / PS5 / Nintendo / keyboard).

Glyphs: the game draws all button icons from one atlas (128x192 DXT5, base 13A1D000 on the save
list; 4x6 grid of 32-px cells: A B X Y / LT RT LB RB / L R L3 R3 / Back Start D-pad Guide / D-pad
right left up down / L left-right, L up-down, the game emblem, empty). glyphs.cpp recognises it by
shape and content (empty last cell, opaque A cell) at the end of `DecodeTexture` and hands the
renderer one of our atlases instead (256x384 RGBA, drawn by `tools/make_glyphs.ps1` into
`recomp/build/glyphs/*.rgba` at build time; the emblem cell is copied from the game's atlas):
xbox (Series), ps4, ps5, steam (Steam Deck / Steam Controller: Valve vendor id 0x28DE or SDL's
STEAM type), keyboard, chosen by the last device used. `NIER_GLYPHS=<set>|original`
forces one. PC Settings > Button Icons (`button_icons` in settings.ini: 0 Auto, 1 Xbox Series,
2 PlayStation 4, 3 PlayStation 5, 4 Steam Deck, 5 Xbox 360 = the game's own) picks the controller
set; keyboard and mouse always switch to the keyboard set on their own. Help texts longer than
about 60 characters run off the help box: break them with a newline (the box holds three lines).
Still to do: DualSense extras.

Title prompt: "Press the START Button" on the title screen is not text and not part of the movie
(TITLE_NIER_ALL.SFD is the intro that plays before the title; its length in frames varies run to
run, so tests skip it with one Start press, e.g. `-AutoPress 1750:10`, and capture ~400 frames
later). It is two DXT3 images of the title layout (2d	itle), one colour with the shape in the
alpha: the letters (255x14) and their glow (265x26), centred on the same point; the game fades
and pulses them. `GlyphAtlasFor` recognises them by format and size and returns "Press the
(icon) Button" ("Key" on keyboard; GDI+, keyglyphs.cpp `DrawPromptMask`, in the image's own
colour) with the Start icon of the icon set in use (atlas cell column 1, row 3, cropped to what is drawn and scaled to the prompt's
height), at twice the size: Options on PS4 / PS5, the menu button on Xbox Series / Steam, the
keycap of the key bound to Pause Menu on keyboard; the original images with the Xbox 360 icons.
The letters go in both images, the icon only in the glow image (the letters image is 14 pixels
high), so the icon pulses with the glow. Two text-table strings "Press the START Button" /
"...button" (ids 1112500 and 1500400, found by text in `PcSettingsText`) are reworded instead
("Press the OPTIONS Button", "Press the MENU Button", "Press the Esc Key"); where the game shows
those is not known.
The table (r3 of sub_823CB8C8) holds { id, string } pairs: up to 2935 at +0 (count at +23480) and
up to 64 at +23484 (count at +23996).

### Key bindings

PC Settings has "Key Bindings: Buttons" and "Key Bindings: Movement" (12 rows each: a page holds
24 records). Each control has one key (input.cpp `kActions`, saved as `key_<id>` in settings.ini).
A row is a two-way record whose value text is the key's name; pressing Left / Right changes it,
the game then asks for its value text (sub_82416C20), which starts a capture ("Press a key...").
`PcSettingsTick` (hook at the menu handler's entry, every frame) takes the next key pressed once
all keys are released, binds it (swapping with a control that already had it), saves and lays the
page out again; Esc or moving the cursor cancels. Keys don't act as the pad during a capture.
Our action rows (item ids 70-72) are handled by `PcSettingsAction` at 0x8241C778.
`NIER_FAKE_KEY=<frame>:<vk>` presses a key for tests. The keyboard glyph set is drawn at run time from
the bindings (keyglyphs.cpp, GDI+): a keycap per control with the key's short label, rebuilt when a
key is rebound; NIER_DUMP_GLYPHS=1 writes it to captures/keyboard_atlas.rgba. Rows are named by
action (Jump / Confirm (A), Attack (X), Ability Slot (LB), Map (Back), Reset Camera (R3), Item /
1H Sword / 2H Sword / Spear Menu on the D-pad); L3 does nothing in the game and is hidden. Mouse: raw
mouse movement (WM_INPUT in present.cpp, while the window is focused and Mouse Sensitivity > 0;
the cursor is hidden and clipped to the window) becomes right-stick deflection in input.cpp
(speed-based, lifted over the dead zone; untested by hand so the scale may need tuning). Mouse
buttons are bindable like keys (VK 1, 2, 4, 5, 6) and have their own icons; defaults: Attack =
left, Heavy Attack = right, Reset Camera = middle. The menu pointer described next is switched
off since 2026-11-21 (the user: "it's not working as it should"; what went wrong was not said):
PcSettingsTick calls it only with `NIER_MENU_MOUSE=1`. Menu pointer (first
screens: the settings pages, kinds 4-7): PcSettingsTick calls MenuPointer each frame the page is
open; it keeps "pointer mode" on (cursor shown, no camera, mouse buttons not game controls),
maps the cursor to a row (rows 38 px apart from y 172, x 240-905 in 1280x720 space, 9 visible),
writes the cursor row (+3576) and lays the page out again on hover, and injects pad presses for
clicks (A on action rows, d-pad left/right by click side on values, B on right click, d-pad up/down
on the wheel). NIER_FAKE_MOUSE=<frame>,<x>,<y>[,<click frame>] simulates it. Still to do for the
pointer: top Options page, title menu, save list, pause tabs, shops, dialogue choices.

### Direct mouse camera (in progress)

Goal: turn the camera by the mouse delta instead of emulating the right stick. Found so far:
- Global camera at 0x826B40A0, updated by sub_821A6C10 <- sub_821A7D00(camera, dt) <- sub_82193538 /
  821935C8 / 821963C8 (manager 0x82691E70) <- sub_82191D60. It holds only results: rotation rows at
  +0xE0 / +0xF0 / +0x100, eye at +0x110, and a copy at +0x120.. (+0x150 eye).
- Heap object 0x432DB0A0 (vtable 0x8200F3F8, effects module) has the same matrices and eye (+0xD0..);
  also derived.
- Holding the right stick fully for 60 frames turns exactly 1.6 rad (0.02667 rad per frame at 60 fps);
  initial pitch is 0.3 rad. No plain yaw / pitch float found yet in 0x82691E70-0x826B4500 or the
  globals 0x82680000-0x826D0000, so the angles live in a controller object elsewhere (heap).
- Pad: XamInputGetState fills 0x85F4FCAC (rx at +12), read by sub_8258CE90 <- sub_8258D400 <-
  sub_8258D658 (the XInput wrapper) from the main loop sub_82496D00; the game's pad object at
  0x827CE7A0 (sub_8210A3B0) showed no stick floats in its first 8 KB.
- Tools added for this: NIER_AUTO_STICK=<frame>,<frames>,<rx>,<ry>, NIER_SCAN_F32=<value>,<tol>,
  NIER_LOG_PAD=1.
Next: follow sub_8210A3B0 (it calls 0x8258DB38 / DB90 / DBA8 with floats) to where the processed
right stick is stored, watch reads of that, and find the yaw / pitch update in the camera code.
(Done on 14 December 2026: the next section.)

### Direct mouse camera, raw input (14 December 2026)

The user: "look into true mouse support for the game's camera and include raw mouse input".

What the mouse did until now, measured. Raw input was already there (WM_INPUT, present.cpp), but
input.cpp turned the counts into right-stick deflection by their speed (full tilt at 2400 counts a
second at sensitivity 5, starting from 9000 of 32767 "above the dead zone"). The game's own dead
zone is larger than that start, and its camera ignores a stick that is only slightly off centre,
so in test runs (the same save, the Aerie's entrance, 60 fps unless said):
- 600 counts over one second (a slow, steady turn): the camera did not move at all (the game saw a
  stick of 0.10). The same movement at 120 fps: 0.8 degrees.
- 3000 counts in a tenth of a second (a flick): 10.7 degrees, the stick's top speed (0.031 rad a
  frame, 107 degrees a second) for the six frames it lasted.
So slow movement was lost, fast movement was capped, and the result changed with the frame rate.

Where the camera's angles are (found by watching reads of the stick, `NIER_WATCH_READ=85F4FD18,8,4950`
with the stick held, then read in the recompiled code):
- The pad: sub_8258CE90 turns the raw sticks into floats with the dead zone taken out, in the
  pad's record at +104 / +108 (left) and +112 / +116 (right); the record of the pad in use is at
  0x85F4FCA8. sub_8258CA90 / sub_8258CAA8 return the right stick's two floats.
- The camera reads them through sub_8219FB30 (horizontal) and sub_8219FC18 (vertical), r3 the
  camera: 0 when the camera's byte +296 is set, when bit 0x400 is set in any of the four state
  words at 0x84C01E80 + 0x120C4.., or when the byte at 0x827CD42C + 38 is clear; reversed by the
  Game Settings' two camera options (bytes +55 and +56 of 0x826DDC00).
- The follow camera (class vtable 0x82019AE8; the object was at 0x84859D30) holds yaw at +424
  and pitch at +452, floats in radians (+420 and +448 are the ones the view matrix at +16 is built
  from, by sub_821A21E0; they followed at once in every run). That is why scanning the globals for
  angles found nothing: they are in a heap object, and the manager at 0x826B40A0 holds only results.
- Its update, sub_821A4F10 (r3 camera, f1 time step; the first entry of the vtable, called from
  sub_821A7D00), adds the stick: yaw = wrap(yaw - x * speed * step * k) with the speeds at
  0x826DDC00 + 36 / + 40, then limits the pitch (measured: -0.785 to 1.477 rad). It does so only
  when sub_8219FDF0 (the camera is the one shown) and sub_8219FE98 (it has settled in) say yes and
  the camera "is being steered": the vtable's entry at +64, sub_821A0B80, which is "the stick is
  off centre" (sub_821A0890) unless the game is turning the camera itself (bytes +720 / +721) or
  the area's rules say otherwise (sub_821A5C90, a record whose word +4 is non-zero where the
  stick only nudges a fixed view, sub_821A1850). While it is not being steered, the same update
  may turn the camera to follow the hero.
- Other camera updates read the stick too (sub_821A3CE8, 821AA970, 821ABAE8, 821ABF80), and so
  does some of the hero's code (sub_8221C3B0, 82235A80, 822368A0, 82237668). Not looked into.

What was changed (the runtime only; the recompiled code and nier_game.dll are as they were):
- `recomp/runtime/mousecam.cpp` (new). The update and the steering question are both reached
  through the indirect call table, so their entries are replaced (as gpu.cpp does for the flip).
  Before each update, under the stick's own conditions except "off centre", the counts since the
  last update are added to the two angles: 0.0002 rad a count times Mouse Sensitivity (5: 0.001
  rad, 0.057 degrees, a full turn in about 6300 counts), the same on both axes, the same
  directions as before, reversed by the game's two camera options as the stick is. The game's
  update then limits the pitch as always. The steering question answers yes for 0.2 s after the
  mouse last moved, so the game treats a moving mouse as a held stick.
- Where that camera is not the one updating, or its conditions are not met (the pause menu, other
  camera kinds, fixed-view areas), the mouse is still given to the game as the right stick, as
  before: input.cpp's ApplyMouseCamera stands aside only while the camera took the mouse within
  the last 0.1 s. `NIER_MOUSE_STICK=1` gives the old behaviour everywhere.
- Test switches: `NIER_FAKE_MOUSE_MOVE=<frame>,<frames>,<x>,<y>` (present.cpp: counts per frame,
  for runs whose window never has the focus) and `NIER_LOG_CAMERA=<first>,<last>` (the angles at
  each update). Mouse Sensitivity keeps its row, range and meaning (0 off).

Tested, all in background runs with made-up mouse counts (`recomp\loadsave_args.txt`, `-SaveSlot
1`, gameplay from about frame 4800; at 120 fps, `NIER_FRAME_RATE=3 NIER_VSYNC=0` with the route's
frame numbers doubled), reading the angles from the log:
- 600 counts across in one second: -0.60000 rad at 60 fps, -0.60002 rad at 120 fps.
- 3000 counts in 6 frames: -3.00001 rad (172 degrees).
- 180 counts away: pitch -0.18000 rad, and the picture looks up (frames 4995 and 5075 compared);
  mouse right turns the view right.
- 3000 counts away, and towards: the pitch stops at -0.78540 and 1.47655, the game's limits.
- Walking for five seconds with 1 count a frame: -0.29998 rad for 300 counts, and the steering
  question was answered for the mouse 311 times.
- In the pause menu the update does not run, so nothing is added there.
Not tested: a real mouse in a focused window (test runs must stay unfocused, so every count above
was made up; raw input itself is the code that was already there). How it feels, and whether
0.001 rad a count suits. The camera following the hero: it never turned by itself in this spot,
with or without the mouse, so holding it off while the mouse moves is unproven. Rates above 120
fps, the other camera kinds, and the two places the stick's handling differs from this:
the update scales the stick down in a case that was read but not worked out (fields +480..+532,
perhaps a limit set by the surroundings), which the mouse now passes by, and the hero's own code
that asks whether the stick is off centre does not see the mouse.
Afterwards the user played with a real mouse (reported 15 December 2026): "mouse controls work great!".
They play above 120 fps and it "feels natural" there too. That settles the real mouse, the feel at
their sensitivity and the high frame rates; the other points above were not reported on, so they
stay open.
Read in the code, not run: everything above about the conditions and the other camera updates.
Run: the watch, the angles, the vtable, and the measurements.

### Captures folder: size limit (16 December 2026)

The folder had grown to 46 GB. With the user's yes, 74 of the 97 captures were deleted (28 GB); 23 stay
(17.9 GB). Captures named in older sections may therefore be gone. `recomp/captures/keep.txt` protects
the nine of the motion vector playtest (seq_f49124 ... seq_f144408, frame_f14596), a ready test set for
upscaling and frame generation. `captures/cleanup_list.txt` lists what is left.
New in the runtime (capturelimit.cpp): after an F12 or F9 capture is saved, the newest are
kept up to 10 GB (`NIER_CAPTURE_MAX_GB`, 0 = no limit) and older ones deleted with their .txt, .log, .png
and _frames. Names in keep.txt are never deleted and don't count; nor is the capture just saved.
The unprotected captures are at 9.9 GB now, so the next recording made with a build that has this
deletes the oldest of them (seq_f12297 first). Tested on a folder of dummy files and in
the game (title menu, all the user's captures protected for the test): a new F12 capture deleted the
older test files and nothing else. A frame captured during a movie saves only its log, no .nfrm (as before).

### Downloadable content

The user's DLC ("15 Nightmares", "Extra outfit and battle quest pack": `media/DLC01.cpk` plus
`name.txt`) lives in `dlc/535107E8/00000002/<package>` as a console stores it (git-ignored;
`NIER_DLC_DIR` elsewhere). dlc.cpp reads STFS packages (consecutive files only so far) and xam.cpp
lists them for marketplace content (type 2) and, when opened, unpacks one once into `<package>.d/`
and serves it read-only with a full license. `tools/stfs.py` lists or extracts a package.
The game lists DLC at boot (sub_82116548 keeps items that pass sub_8255B970 in its manager, count
+23352, entries of 328 bytes from +2376) but mounts one only on request: sub_82116B48 / 82116BB0
queue it (from sub_8211E658 and sub_8211EB70, called by sub_82117400 and the manager thread
sub_8211BD00); sub_82116670 then opens it and reads name.txt. In the story it is offered at Nier's
house after getting Grimoire Weiss (a second sparkle; Grimoire mentions "the world of the recycled
vessel"), so it is untested until the playthrough gets there. The title menu's "Downloadable
Content" only opens the store (greyed out without Xbox Live); it is to become Quit to Desktop.

### PC Settings page

`settings.ini` beside the exe (`NIER_SETTINGS_FILE` elsewhere; test runs use
`recomp/test_settings.ini`) holds borderless, frame_rate_60, vsync, master_volume (0-10) and
mute_in_background; `NIER_FULLSCREEN`, `NIER_60FPS`, `NIER_30FPS` override it. It is edited in game:
"Select Device" at the bottom of Game Settings (title Options and pause menu) is relabelled "PC
Settings" and opens our page in place of the device selector (pcsettings.cpp; hooks in
nier_hooks.toml):
- Text: our text ids (0x7E000000+) are answered at the text lookup sub_823CB8C8; a record's value
  text ("Borderless", "60 fps") at sub_82416C20.
- Open (action item 27 in the input handler sub_8241C020, case at 0x8241C828): the Game Settings
  records, record count (+5264), first record in view (+3572) and cursor row (+3576) are saved, ours
  written (item ids 60+, which the game's config copy sub_82415C48 and action switch ignore), and the
  page laid out again with the calls the builder makes after its records (824197A8, 824178D0,
  82416168, 82419120, 82416038), without its config copy, so pending Game Settings changes survive.
- Return / B (sub_8241BB60): on our page, the values are read back, saved and applied, and the Game
  Settings records restored.
Display Mode posts to the window thread; Frame Rate is checked on every flip (the 60 fps hook is
always installed); VSync off presents with tearing allowed when DXGI supports it; volume and
background mute scale the final mix with a short ramp. Alt+Enter / F11 also update the setting.
`NIER_WATCH_READ=<address>,<bytes>,<from frame>` catches reads (it found the text lookup).

### "Select Device" removed (PC port)

Mid-asm hooks now exist: `recomp/config/nier_hooks.toml` (appended last by `make_config.ps1`,
since `[[midasm_hook]]` tables would capture keys after them), implemented in xam.cpp.
- Options / pause Game Settings: the builder sub_8241A188 fills 24 records of 56 bytes at +3916
  (+0 type, 0 = unused; +40 item id; +44 label text id; +48 help text id), counts the used ones into
  +5264, then lays them out. `HideSelectDeviceOption` (at 0x8241B7DC, between the two) removed the
  record labelled "Select Device"; superseded by the PC Settings page (below), which relabels it.
- Save list (load and save screens; refreshed by sub_82427978): the 4th cursor stop is the device
  row. `DisableSelectDeviceRow` clears its enable byte (+8367; sub_824274E8 skips disabled stops)
  and `BlankSelectDeviceRow` sets its label to an empty string. The row's underline still shows.
- Save pages (30 slots): the row is back in use. The game has three save slots (packages
  GAME_DATA0-2) and only ever calls XamShowDeviceSelectorUI from this row, so that call now
  turns to the next of ten pages (`save_page` in settings.ini, wrapping), and the game, taking
  it for a newly chosen device, lists its saves again. Page 1 is the save folder itself, page
  N its subfolder `pageN`; SYSTEM_DATA is shared (`PackageFolder`, `ListContent` in xam.cpp).
  The row is labelled "<  Page N / 10  >" (`BlankSelectDeviceRow` now writes that into a guest
  buffer; `DisableSelectDeviceRow` does nothing). Left and Right on the row turn back and
  forward: the list's input routine tests confirm first (0x82427E7C on; cursor +8360, result
  +8356), and `SavePageTurn` at 0x82427E84 makes a Left or Right press on row 3 count as the
  confirm, noting the direction for the selector call (`InputLastGameState` gives the pad
  state the game last saw, key bindings included). Confirm itself turns forward. Checked on
  the load screen: Down from slot 3 reaches the row; Left 1 -> 10, Right -> 1 -> 2, A -> 3,
  each showing that page's slots. The user turned pages both ways in playtests ("it works").
  Not checked: saving into a slot of another page and loading it back.
  NIER_STORAGE_MESSAGES=1 keeps the row as the game's own.
- Text ids: the loaded text table is {id, string} pairs (e.g. around 0x85831000); 6740000 is Audio
  Output, not Select Device. `NIER_STORAGE_MESSAGES=1` keeps all of this original.
- Scripted route to the save list / Game 1 on the test saves: Start every 60 frames to 600, then
  A at 760 (Continue), 880 (Game 1), 1000 (Yes). The pause menu opens by itself in unfocused test
  runs. Title Options: Start to 600, Down at 760, A at 800, A at 900 (Game Settings); Up wraps to
  the last item.

### Jump-table switches index with 32 bits (fixed)

Playtest crash at frame 42445 in sub_821DB288: access violation at a host address 16 GB from the
code. The function bounds-checks its switch index with `cmplwi` (32-bit), but the generated
`switch (ctx.r11.u64)` used all 64 bits. Its argument r4 was -28 with zero upper bits, so the index
became 0x1_0000_004A, passed the guest check, and clang's jump table (no default range check) was
read far out of bounds. The hardware forms the target from the low 32 bits (`rlwinm`), so
XenonRecomp now emits `switch (rN.u32)`. All 248 tables changed; `tools/xenonrecomp-nier.patch`
is updated.

### Fullscreen

Borderless fullscreen on the window's monitor: Alt+Enter or F11 toggles it, `NIER_FULLSCREEN=1`
starts in it (the cursor is hidden over the game). `tools/run_boot.ps1 -Playtest` runs for the
user: sound, primary monitor, fullscreen.

### Music silent after the intro (fixed)

Sound effects and voices played, but the game's music (CRI ADX stems streamed from
`AUDIO/NIER_BGM.CPK` inside `layer1.cpk`, e.g. `Synth/000_tokyo_choir_cmp_wav.aax`) was silent.
The stems were read and decoded at real-time rate, and the game set the layer AISAC controls
(`layer00`..`layer03`, through sub_824E85F8) correctly; forcing all of them to 1.0 changed nothing.
The cause was `XMsgInProcessCall` for the XMP app (0xFA), message 0x7001B
(`XMPGetPlaybackController {client, controller*, locked*}`): the stub returned success without
writing the outputs, so the game read stale memory as "the user's own soundtrack is playing" and
muted its music. It now writes 0 to both (the title controls playback, as Xenia does), and
`XMPGetStatus` (0x70009) reports idle. `NIER_AUDIO_DUMP=<frame>,<seconds>` records the mix to
`captures/audio.wav` for checks like this.

## Handheld test (ROG Xbox Ally X, Radeon 890M), 2026-11-14

- The process is DPI-aware (`SetProcessDpiAwarenessContext`, main.cpp). Before, Windows scaling above
  100% made the game see a smaller screen (1280x720 on the 1080p panel at 150%) and Windows stretched it.
- `[perf]` log line every 600 frames (RenderFrame): frame rate, and the render thread's time a frame split
  into recording, present and waiting for the GPU, with the render and window sizes.
- The FSR loader takes the newest upscaler it finds, and the AMD driver there supplied FSR 4.1.2 for the
  FSR 3.1 setting. The FSR 3.1 setting now asks for the newest 3.x (`TemporalVersion`, ffxOverrideVersion);
  the new FSR 4 setting (`upscaling = 3`) takes a 4.x, or 3.1 when the system has none.
- GPU time by stage: timestamps go into the command list where the stage changes (`StageMark`: shadows,
  scene, post, exposure, upscaling, 2D, present) and the `[perf]` line lists the averages. The passes are
  found for timing even at settings where they need no treatment of their own (`always` on ShadowPasses,
  DataPasses, FindFlatPhase), so the split is the same at every setting. `RendererPerfTake` hands the sums out.
- System load beside the frame rate counter (`NIER_SHOW_LOAD=1`, SampleLoad in renderer_d3d12.cpp): the
  system's CPU and GPU use and the game's RAM and VRAM, sampled twice a second.

### Banners black on the Ally (AMD's Windows driver), 2026-11-25: fixed

- The user's first session on the Ally with the 22 November package: in the Aerie the orange
  banners were black, and smeared into streaks with FSR 3.1 or FSR 4 on (the user: it happens
  "with fsr 3.1 too, and without upscaling"; not on the Steam Deck). Captures frame_f15775 and
  frame_f24874 (copies in recomp\ally_logs\1125, never committed). Replayed on the PC (NVIDIA)
  the same captures have orange banners; replayed on the Ally they are black, with no upscaler.
- The banners are the draws with vs B878E81138C20777 / ps BCF41B24EB51D74A (two 13-vertex draws
  a banner). Their pixel shader ends its specular term with the game's NaN guard: a division by
  a constant that can be 0, then `x - x` (NaN where x is infinite or NaN) and a compare of that
  with itself to choose between x and a constant. The translator wrote both as arithmetic marked
  `precise`; AMD's Windows driver folds them all the same, the NaN reaches the colour, and a NaN
  colour is black (and a temporal upscaler spreads it).
- Fix (xenos_shader.cpp): both halves of the idiom are emitted as tests of the float's bits
  (`asuint`), which cannot be folded. Checked: both captures replayed on the Ally have orange
  banners; on the PC the Deck's frame_f13414 replays to the same file (541B6019304390B2) and
  frame_f24874 to the same file as before the change. Confirmed in play by the user
  2026-11-25 ("black banners are fixed").
- Other shaders with the same idiom get the same treatment; none was looked for by hand.
- Testing on the Ally from the PC (scripts in recomp\ally_logs\tools, copies on the Ally in
  recomp\): a replay needs a display, which an SSH session there does not have (swap chain
  0x887A0022). `ally_run.ps1 -Capture <file>` registers a one-off scheduled task that runs
  `ally_replay.ps1` in the logged-in session, waits and removes the task; switches go in
  recomp\ally_extra.txt as NAME=value lines; the picture is recomp\frames\f40.ppm. `probe.sh
  <label> [<NAME=value>...]` does all of it from Git Bash and fetches the picture. Patches and
  debug expressions use `r[N]` (a patch written with `r0` matches nothing, silently).
- Wrong turns: FSR 4 was blamed first (it only spread the black); bisecting draws by `-Skip`
  ranges with an "orange pixels" count pointed at ps 97E2554800B94422, whose draws are not the
  banners. Painting a candidate shader magenta (NIER_PS_DEBUG) is the reliable test.
- Also from that session's log: FSR 4.1.2 at 1080p with Shadows High ran at 38-48 fps there
  (its pass 3.5-8 ms), FSR 1 from 720p held 60.

## Steam Deck (LCD, AMD Van Gogh) through Proton, first run 2026-11-18

What it took to run (Proton Experimental):
- Microsoft's d3dcompiler_47.dll beside nier.exe and WINEDLLOVERRIDES="d3dcompiler_47=n,b" %command% as
  the Steam launch options. With Proton's own compiler only the videos showed (their one simple shader
  compiled; the game's translated shaders did not). With it: 1483 of 1483 shaders and pipelines ready in
  9.1 s, 0 draws failed.
- Fonts: Proton has no Segoe UI or Consolas, and GDI+ text in a missing font is not drawn (the frame rate
  counter, the "Preparing shaders" screen). AvailableFont (keyglyphs.cpp) falls back to Arial / Courier New /
  Tahoma. The user confirmed the frame rate counter draws on the Deck (2026-11-19).
- nier.exe writes recomp/last_run.log itself (main.cpp): output of a program started from Steam is not kept.

The user's first play log (12 minutes, 60 fps cap, 720p shown at 1280x800; "performance is a bit all over
the place"):
- Menus 58 fps. Gameplay at 720p without upscaling: 47-57 fps, down to 35-41 in the heaviest stretch.
- The GPU is not the limit at 720p: its stages add up to 8-10 ms (scene 4-7.5, exposure 1-1.5, post 1,
  shadows 0.5-1), over 15 only in the heaviest stretch (scene 10.8, shadows 2.3).
- The GPU command thread is: its own work averages 13.4-14.5 ms on the frames that made 60 fps and 25 ms
  on the late ones (a quarter to a third of all frames), at about 290 draws a frame. The render thread's
  recording is 3-10 ms on top. So the Deck is CPU-bound in the translation of the game's draws.
- FSR 3.1.6 from 540p costs 3.5-5.5 ms of GPU there, more than rendering at 720p saves: 37-46 fps with it.
- 8 stalls of the main loop of 115-373 ms. In every one the main thread waits in NtWaitForSingleObjectEx
  under sub_82596EA0 <- sub_82496D00 (what it waits for: not traced). One is the upscaler being switched on.
- Creating 163 pipelines took 35 s of background time (552 over 5 ms, worst 340 ms); nothing waited on them.
- Next: a profile of a heavy scene on the Deck (NIER_PROFILE=work12,30 as a launch option) to see which
  functions of the command thread the time is in.

- Debugging the Deck from the PC: Tailscale on both with Tailscale SSH (`ssh deck@steamdeck`), so
  logs are read and builds copied (`scp`) while the game runs. A process started from the SSH
  session dies with it; long-lived helpers go through `systemd-run --user`.
- A profile on demand: creating `recomp/profile_now` (holding a number of seconds, or empty for
  30) starts the sampling profiler within half a second, no launch option needed (profiler.cpp
  `AskThread`). Under Proton dbghelp names nothing in Wine's DLLs, so waiting threads counted as
  busy; the profiler now falls back to the DLLs' export tables (`ExportName`), and a thread in
  NtSuspendThread counts as idle. The game's own recompiled functions still come out as 4 KB
  regions (`nier+0x11A9000`) there: Wine's dbghelp does not resolve most of the PDB.
- What the profile of a heavy area (40-49 fps at 720p) showed, against the first reading of the
  log: the command thread is busy 20% and the render thread 11%, both mostly waiting; vkd3d's
  queue thread waits on the GPU 76% of the time; GPU busy 100%, the APU on its 15 W cap. The
  Deck is GPU and power bound there. The command thread's "working" time in the `[gpu] on-time
  / late frames` lines includes time blocked behind the render thread and is not CPU work.
- The one thread at 100% of a core was the game's main thread in the D3D library's spin wait for
  a fence (sub_82573758 calling sub_82579D50, which pauses 4 x db16cyc and checks again). Hook
  `GpuSpinWait` at 0x82579D68 now sleeps (WaitOnAddress, at most 1 ms) until the command thread
  has written a fence or moved the ring's read pointer (gpu.cpp `Progress`). On the PC the
  thread no longer shows as busy and the lighthouse replay at 240 fps reads the same with and
  without it (`NIER_SPIN_WAIT=1` restores the spin, for comparing). On the Deck the next run
  held 58-60 fps at 720p in the heavy area with the APU at 7-10 W and the CPU at 65-69 C (before:
  40-49 fps, on the 15 W cap, 83-87 C). Not a controlled comparison (another session, and the
  shadow setting one step higher).
- Upscaling Quality (PC Settings, `upscaling_quality` in settings.ini): with Upscaling on, the
  render resolution is the display's divided by FSR's factor: Native 1.0, Ultra Quality 1.3,
  Quality 1.5, Balanced 1.7, Performance 2.0, Ultra Performance 3.0; Custom (0, the default)
  keeps the Resolution setting. Rounded to twelfths of 720p and never below 360p, so on the Deck
  (720p picture) the modes are 720p, 540p, 480p, 420p, 360p, 360p. `NIER_UPSCALING_QUALITY=<0-6>`
  overrides. 420p (7 twelfths, a scale no setting used before) drew correctly in the lighthouse,
  and the Deck's log showed the modes switching. Seen on the Deck with the row's first form (no
  Native, values one lower).
- Frame pacing on the Deck (VSync on, 60 fps, 720p, GPU forced to 1600 MHz so it is not the
  limit): `[perf] present to present` (every 600 frames: median interval, how many within 1 ms
  of it, shorter, longer, the 1% ends, the longest) showed 494-545 of 600 on time in play and
  352-412 in heavier stretches, the late ones at 27-35 ms. `perf record -t <hottest tid>` on the
  Deck, its addresses named on the PC with `llvm-symbolizer --obj=nier.exe` (the Deck runs the
  PC's own build, so they match; our profiler names nothing of the exe under Wine), showed the
  thread at 97% to be the GPU command thread: XXH3 38% (26.7% textures, 11.1% vertex data),
  BuildDraw 11%, Wine's heap about 15%, CopySwapped and ReadIndices 6% each.
  - Plain textures of 256 KB or more were hashed in full every frame (24.8 MB a frame in the
    lighthouse, 16 MB of it one 2048x2048 format 6 texture). One whose hash has come out the
    same 300 times is now checked by 64 bytes of every 1024 at an offset that moves each frame
    (16 offsets, each sample taken while the full hash still was), a full hash every 600 frames
    or when a sample differs: 1.5 MB a frame. `NIER_VERIFY_TEXTURE_HASH=1` takes the full hash
    too and logs a miss (none in the lighthouse); `NIER_HASH_FULL=1` is the old way. The glyph
    sheets are plain textures edited in place: a new glyph could be up to 16 frames late. The
    user saw text draw correctly on the Deck.
  - Vertex data: a range that has hashed the same 60 times is hashed once a frame (level
    geometry is drawn two or three times a frame), and from 16 KB up by a moving sample of 64
    bytes in 512: 8.4 MB a frame to 0.75 MB. `NIER_VERIFY_VERTEX_CACHE=1` found no difference.
  - `Stream::Next` took a remainder by the buffer's length for every command word (ExecuteStream
    11% in the Deck's profile of the village overview); now a compare.
  - Result on the Deck after the texture change alone: 575-593 of 600 on time in play, 59.6-59.8
    fps, the renderer's recording time 6.4-7.3 ms down to 3.1-3.4. The village overview cutscene
    still ran at 30-33 fps, CPU bound (GPU 20% busy; render thread recording 11-12 ms a frame).
    The vertex and stream changes are not measured there yet.
  - Under Wine `IDXGIOutput::WaitForVBlank` is a timer that polls the performance counter, no
    display clock; the vblank thread keeps its own time there (RendererWaitDisplayVblank). It
    made no difference to the late frames.
  - A late frame at 60 fps no longer waits for the next tick (VblankThread: when the last vblank
    found no new flip and one is queued, the vblank comes at once and the ticks go on from
    there; `NIER_FIXED_VBLANK=1` for ticks only). Only with the game's own timer, so not on a PC
    display whose refreshes are followed (VSync on). On the Deck the village overview went from
    30-33 fps to 52-55 (median interval 17.0-17.6 ms, 330-395 of 600 within 1 ms of it), play
    staying at 59.4-59.8.
  - Left in that cutscene (GPU 34% busy): the render thread spends 38% of its time in memmove,
    copying each draw's vertex data to the upload arena every frame (recording 3 ms a frame in
    play, 11 there); the command thread is BuildDraw 23%, DecodeTexture 10%, ReadIndices 10%,
    ExecuteStream 9%, CopySwapped 8%, hashing 3.5%.
  - Unchanged vertex data now stays on the GPU (renderer_d3d12.cpp `KeptVertices`): a draw whose
    bytes come from the command thread's vertex cache and have outlived a frame
    (`RendererDraw::vertexKept`; a posed character's bytes are shared by its shadow and scene
    draws of one frame and must not count) is copied once into a second 160 MB upload buffer and
    drawn from there while those bytes live (found by address, checked against the owner, since
    an address is reused). The buffer only grows; at three quarters full everything in it is
    dropped at the start of a frame and copied in again as drawn. `[perf] vertex data` gives the
    bytes copied a frame and drawn from kept copies. Lighthouse on the PC: 4.2 MB a frame copied
    down to 0.08 MB, recording 1.0 ms to 0.8; the route leaves 59 MB in the buffer (7 MB of it
    live). `NIER_KEPT_RESET_MB=12` (drops at 12 MB, many times over the route) drew correctly;
    `NIER_NO_KEPT_VERTICES=1` turns it off. On the Deck (village overview, VSync off that run):
    55.4 fps against 52-55, recording 8.9 ms a frame against 10.6-11.3, 0.58 MB of vertex data
    copied a frame, memmove 24% of the render thread against 38%; the user saw the geometry
    right.
  - What memmove is left there is the other per-draw copies. Constants: every draw copied all
    8 KB (c[0..511]) to the arena; now only up to the last constant each of its two shaders can
    read, taken once from the shader's text (`ConstantEnd`: literal indices, or the whole half
    when it indexes by a0). A frame captured on the Deck replays pixel for pixel the same with
    `NIER_ALL_CONSTANTS=1` and without. Lighthouse: 1.5 MB a frame now, with index lists 2.0 MB
    (`[perf] vertex data` line). Index lists are still built by the command thread and copied by
    the render thread for every draw: the next thing to share the way vertex data is.
    On the Deck with the trimmed constants (village overview, VSync on): 58.4 fps, recording 8.2
    ms a frame, 477 of 600 frames within 1 ms of 16.7; play 59.6-60. Copied a frame there: vertex
    data 0.6 MB, constants 5.8 MB, index lists 6.1 MB; memmove still 24% of the render thread,
    the command thread at 95% of a core.
  - Index lists are now shared too (gpu.cpp `gIndexCache`, renderer.h `IndexList`): the list
    assembled for a draw is kept by where its indices came from and how they were to be read
    (address, the draw initiator, byte order, index offset, restart value), with a hash of the
    game's bytes there, and a later draw of the same bytes takes the list, its strip or rectangle
    flag and its smallest and largest index as they are: no read, byte swap, widening, primitive
    assembly or range scan. The bytes are checked like vertex ranges (in full 60 times, then
    once a frame, from 4 KB by a moving sample, a full hash every 600 frames; three misses in a
    row and the place is left alone for two seconds). A list that has outlived a frame
    (`indicesKept`) is kept on the GPU in the same buffer as vertex data (`KeptBytes`).
    Lighthouse on the PC: index lists copied 2.0 MB a frame down to 5 KB, the command thread's
    work 1.6 ms a frame (median) down to 0.9. `NIER_VERIFY_INDEX_CACHE=1` assembles anyway and
    compares: no difference in the lighthouse, the desert (kaine_desert) or fishing replays, with
    the vertex and texture checks on as well. `NIER_NO_INDEX_CACHE=1` turns it off. On the Deck
    (village overview, VSync on): the command thread 76% of a core against 95%, 58.7 fps, 533 of
    600 frames within 1 ms of 16.7 against 477, index lists 0.04 MB a frame against 6.1,
    recording 7.6 ms; the user saw the geometry right. Left in the command thread there:
    ExecuteStream 17%, DecodeTexture 15%, BuildDraw's first lambda (a hash sample) 14%, memmove
    8%; the render thread still copies 6.6 MB of constants a frame; the game's own main thread
    is the second busiest at 59%.
  - Tried and taken out again (2026-11-19): four more cuts to the command thread, from that
    profile taken by source line (scratch `perflines.py`): the vertex ranges' moving sample
    (12.4%) replaced by three 64-byte probes a frame with the sample every eighth frame; type 0
    packets storing the constants (registers from 0x4000) straight into gRegisters (7.8%); a
    draw's 32 texture slots made on first use (6.4%, and about 4% of the render thread);
    IM_LOAD recognising a shader by its address and a fast hash of its bytes (4.3%). On the PC
    they worked: the thread's work 0.9 ms a frame down to 0.6, all three verification switches
    silent in three replays, a captured frame pixel for pixel the same. On the Deck the command
    thread fell from 76% of a core to 56%, and the village overview got worse: 55.0-55.8 fps
    against 58.7, 434-463 of 600 frames on time against 533, the render thread's recording
    9.2-9.5 ms against 7.6, waiting for the GPU 4.7 against 3.6, the APU drawing 9.4 W against
    15.2 with the GPU at 1040 MHz against 1600. The user: "feels a lot worse"; same power source
    both runs. EXPLAINED AFTERWARDS: the GPU clock had dropped from 1600 MHz to 1040 between
    the two runs (the user had switched from Proton-GE-Latest to Proton Experimental; see the
    GPU clock entry); with the four changes taken out again the game played the same, at the
    lower clock. Put back and run with the clock forced to 1600 MHz they read 59.7-59.9 fps in
    the village overview, 562-571 of 600 frames on time, recording 6.9-7.2 ms (VSync off that
    run). So these changes were not shown to be at fault
    and deserve a fair run at a fixed clock. What follows was written before that was known. The whole system ran in a lower gear, CPU work and GPU wait about
    a quarter slower together, which fits the Deck clocking down once no thread looks busy
    enough, but that is not shown: `scaling_cur_freq` read 2.4 GHz with a deliberately pinned
    loop too, so it says nothing, and `gamemoderun` (it starts; governor and EPP stay powersave
    / balance_performance) made no difference by the user's eye. The changes are in scratch
    `p26.py` should they be tried one at a time. Before more of the command thread is cut for
    the Deck, find out what sets its clocks; the game's own main thread (73% of a core there)
    is the busiest now in any case.
  - GPU clock, and the Proton version (OPEN; two earlier forms of this note drew conclusions
    that did not hold, first "the Deck now clocks up by itself", then "the good runs had the
    clock forced"). What is observed: runs whose sensor log reads 1600 MHz on every sample,
    none at 200, with the APU at 15 W, played well (60 fps, 562-586 of 600 frames on time in
    play); runs reading 1040 MHz with dips to 200, at 7.6-9.4 W, played worse (57 fps, 550-560
    on time, the render thread waiting 7.3 ms a frame for the GPU against 4.4). The user, on
    2026-11-19: the good runs of that morning were on Proton-GE-Latest with the clock on
    automatic, and switching to Proton Experimental lowered the clock. That fits the one hard
    trace: at 09:25 the game's Wine libraries were mapped from `Latest/files/lib/wine` (a GE
    layout). The evening of 2026-11-18 had the clock forced by hand ("I set the steam deck to
    1600mhz and 15w"); which Proton each run of that evening used is not recorded. Why a Proton
    version should change the GPU's clock is not known. To do: the same build and scene on
    automatic under Proton Experimental, Proton-GE-Latest and a stable Proton, reading clock,
    power and pacing for each; and every Deck run's log should name its Proton (the first
    library line of `/proc/<pid>/maps` under `lib/wine` shows it). Comparisons across a change
    of Proton or of clock setting are void, the next entry's among them.
    Tested the same day, same build, clock on automatic (`steamosctl get-gpu-performance-level`:
    auto), no launch options: Proton Experimental 1040 MHz with dips to 200 at 7.5 W; Proton-GE
    Latest (confirmed from STEAM_COMPAT_TOOL_PATHS) the same, 1040 with dips at 8.3 W. So
    Proton-GE does not raise the clock by itself, and what held 1600 MHz that morning is still
    not known (the manual setting of the evening before surviving until the Proton switch is
    the simplest guess, unproven). What is known to work is forcing the clock.
    A lead, 11:08 the same day: the Deck's Performance menu and its real state can disagree.
    The user had Manual GPU Clock switched off in the menu, yet `steamosctl
    get-gpu-performance-level` said manual, `get-manual-gpu-clock` 1600, the driver's
    `power_dpm_force_performance_level` manual, and the sensor 1600 MHz for the whole run since
    its start at 11:04. Nothing of ours set it (only read-only queries have been run there;
    tools/deck-launch.sh has never run on the Deck). So "the user believed it was on automatic"
    and "the sensor read 1600" can both have been true that morning. For any Deck measurement
    read the real state (steamosctl or the sensor log), never the menu.
    Confirmed a minute later: the user switched the menu's toggle on and off again, and the real
    state went to auto (steamosctl auto, driver auto, the sensor back to 1040 MHz with dips to
    200 from 11:09:30). So the toggle had shown off while the manual clock was still in force.
    How it gets into that state is not known (a switch of Proton version or a restart of the
    game with the menu already set are the candidates).
  - The HLSL compiler without a launch option (main.cpp `PreferOwnShaderCompiler`):
    d3dcompiler_47.dll is linked for delayed loading (compile_ppc.ps1, /DELAYLOAD), and under
    Wine the game writes `d3dcompiler_47 = native,builtin` to HKCU\Software\Wine\DllOverrides
    and loads the copy beside nier.exe by its full path before anything compiles. With the
    launch options empty, both Proton Experimental and Proton-GE Latest mapped only that copy
    and drew the game. `[proton] HLSL compiler:` names the file taken (in playtest.log for now).
  - The game cannot (yet) set the clock itself: started from the game through CreateProcess,
    `/usr/bin/steamosctl` and `/run/host/usr/bin/steamosctl` gave nothing (a read-only probe,
    since removed). Whether the tool is out of reach inside Proton's container or the way of
    starting it is wrong is not settled. `tools/deck-launch.sh` does it from outside: sets the
    clock through steamosctl (which answers to the deck user, SteamOS 3.9.5) while the game
    runs and puts back what was there; its logic is tested against a stand-in only.
  - What is left after that is a slight judder, with the limiter (the rate reading 58-60) and,
    less, without it (the user, 2026-11-19). In the logs every configuration has 5-10% of
    frames a millisecond or three off the beat: the game's 60 Hz tick is a timer of its own and
    drifts against the display. An experiment against that, off unless asked for (renderer_d3d12.cpp
    "Display-locked pacing", `RendererPaceTick`): frames are presented with an interval of 1,
    the render thread passes on the moment the swap chain's frame latency waitable lets the
    next frame in, and the vblank timer lets that nudge its tick (half a millisecond earlier at
    most, three later), so its phase is pulled onto the compositor's. It is on while the file
    `recomp/pace_lock` exists (looked for once a second: `touch` / `rm` it over SSH while the
    game runs) or with NIER_PACE_LOCK=1; NIER_PACE_LOCK_ANYWHERE=1 allows it on Windows for
    testing. `[perf] display-locked pacing:` counts ticks moved onto a signal and ticks left to
    the timer. The first form waited for the signal with a 25 ms time-out and fell into the
    known trap on the PC: once frames and signals stopped coming one for one, every tick was
    the time-out and the game ran at 42 fps. The second form on the PC, lighthouse replay at
    60 fps with VSync on: 600 of 600 ticks on signals, 582-591 of 600 frames on time, 1-4
    early (8-13 without it), 8-14 late and those doubled, 59.1-59.3 fps against 59.7. Not a
    gain there, where the timer already follows the real display. On the Deck (the Aerie,
    limiter on, clock automatic, switched while the game ran): off 59.6 fps, 571-576 of 600 on
    time, 15-19 late; on 59.2 then 58.5 fps, 533 then 499 on time, 47 then 69 late, with 600 of
    600 ticks moved onto signals; off again 59.5 fps, 548-560 on time. So it makes the Deck
    worse: the signal is there every frame but is no steady point in the refresh (Present
    returns in 0.03 ms either way), and pulling the tick onto it adds jitter. Taken out of the
    code again (scratch `p29.py` and `p30.py` hold it); its premise was wrong, see the next entry.
  - THE JUDDER'S CAUSE, found by the user (2026-11-19): "setting a manual clock to 1100mhz
    removed the judder". Read at that setting (steamosctl: manual, 1100; sensor 1100 MHz on
    every sample): 59.8-60.0 fps, 582-593 of 600 frames on time, slowest 1% 17.2-18.8 ms, 7.8 W,
    67 C (a somewhat lighter spot than the earlier Aerie readings: recording 3.7 ms against
    5.5-6.1). On automatic the same clock speed (1040 MHz) came with dips to 200 MHz every few
    seconds in the sensor log, 538-576 on time and 8.6-8.8 W. So the judder is the automatic
    GPU clock going down and up, not the game's timer drifting against the display as supposed
    above, and a fixed clock near what automatic reaches is steadier and no dearer.
    tools/deck-launch.sh now asks for 1100 MHz by default (NIER_GPU_CLOCK=1600 or max for more).
    tools/deck-launch.sh run on the Deck: around a stand-in it set manual 1100 from auto and
    from manual 900 and put each back, passing the exit code through; started from Steam's
    launch options with the real game the Deck read manual 1100, the Aerie 59.8 fps, 566-580 of
    600 on time, slowest 1% 18.5-19.8 ms, 8.1 W. In the village overview the fixed 1100 MHz
    does not beat automatic: 58.9-59.5 fps, 515-539 on time, slowest 1% 20.2-28.3 ms, 7.6 W
    (automatic 59.2-59.4, 530-534, 22.8-28.4 ms, 8.7 W; 1600 MHz 59.7-59.9, 562-571, 18.6-19.5
    ms, 12.7 W). That scene is short of CPU time (recording 8-9 ms a frame, 6-7 MB of constants
    copied), and only the faster GPU clock makes room for it. After a real quit from the game's
    menu the Deck read auto again (steamosctl, the driver, the sensor at 200 MHz) and the script
    was gone. The kept vertex buffer stood at 101-106 MB there, near its 120 MB drop.
    Open: doing it without a launch option (the game could not start steamosctl from inside
    Proton with CreateProcess; other ways not tried), and whether a lower fixed clock would do.
  - Output Resolution in place of Resolution (2026-11-19, the user's design: "an option to
    change window / output resolution ... the custom resolutions can be removed in favour of
    output resolution. Let the upscaler handle the rest"). What prompted it: with Resolution on
    1080p and Upscaling Quality on Native the game drew 720p on the Deck, and nothing in the
    menu said the quality mode had replaced Resolution. Now one setting says how big the
    picture is and the drawn size follows from it:
    - `output_resolution` (settings.h): 0 "Screen's own" (the largest 16:9 picture that fits the
      window; borderless, the monitor), then 720p, 900p, 1080p, 1440p, 1800p, 2160p, 2880p. The
      menu stops at the last one not over twice the screen's height (a Deck: 1440p). It sets
      gDisplayTwelfths (`ApplyResolutionSetting`); the picture is fitted to the window when shown
      (BlitScanout always did that), so a larger output is drawn big and scaled down. A window
      is given the output's size (present.cpp `ApplyWindowSize`, as far as the monitor's working
      area allows). `NIER_OUTPUT=<0-7>` overrides.
    - The drawn size (`ResolutionWanted`): the output's with Upscaling off; the output's divided
      by the quality's factor with it on. Upscaling Quality lost "Custom" and starts at Native
      (stored values 1-6 as before; 0 is read as Native).
    - `resolutionScale` is no setting any more: -1 unless test or measuring code states a drawn
      size outright (NIER_RES_AT and the like), which then wins as before.
    - A settings file from before is carried over on loading: its Resolution counted only with
      Upscaling off or on Custom; 900p and up become that Output Resolution, below 720p becomes
      FSR 1 (if upscaling was off) at the nearest factor (540p Ultra Quality, 480p Quality, 360p
      Performance); 720p becomes Screen's own, which on a large monitor draws more than before.
    Checked on the PC (1920x1200 screen): window 1280x720 draws 720p; NIER_OUTPUT=3 draws
    1080p, with FSR 1 Quality 720p inside a 1080p picture, with FSR 3 Native 1080p; Screen's
    own with FSR 1 Performance 360p; NIER_OUTPUT=2 resizes the window to 1600x900; output 1440p
    borderless on the 1200p screen draws correctly scaled down (lighthouse frame looked at); the
    user's own file (resolution_scale 8, FSR 3, no quality entry) comes out as 2160p output. The
    menu rows have not been seen on screen. On the Deck the user's file came out as Output
    Resolution 1080p with FSR 3.1 Native, and it worked as meant (`[fsr3] upscaler ready:
    3.1.6, 1920x1080 -> 1920x1080`, "1920x1080 shown at 1280x800"); the user changed the rows
    from the menu (the log shows 1493x840 inside 1080p, Ultra Quality, before that). At 40 fps
    with the GPU held at 1100 MHz it does not hold: 24.1 fps in play, the render thread 24.9 ms
    a frame (recording 8.1, waiting for the GPU 16.7, the upscaler alone 8.95), 7.0 W. One
    ten-second window. 1080p is 2.25 times the pixels of the screen's own 720p, where the same
    profile took 15.6 ms.
    Output 900p with FSR 3.1 Native, same clock: 39.5 fps in play, the render thread 20.8 ms of
    the 25 (recording 8.9, waiting for the GPU 11.9, the upscaler 6.7), 557 of 600 frames on
    time and 30 late, the slowest 1% at 44.7 ms (a few doubled), 9.2 W. Holds, with little
    room: a heavier scene would not.
    The same at 1300 MHz (the user's setting, read back as manual 1300): 39.7-39.8 fps, the
    render thread 18.6-19.1 ms (waiting for the GPU 9.9-10.6, the upscaler 5.9), 559-565 of 600
    on time, 21-26 late, the slowest 1% at 27.5-28.8 ms (none doubled any more), 9.5 W against
    9.2. So 200 MHz more buys the doubled frames away for 0.3 W.
    At 1400 MHz: 39.8 fps, the render thread 17.8-18.0 ms in the heavier windows (waiting for
    the GPU 9.0-9.5, the upscaler 5.4-5.6), 571-576 of 600 on time, 15-17 late, the slowest 1%
    at 26.6-27.8 ms, 10.3 W. A little evener again than 1300, for 0.8 W more.
    The user settled on 1300 MHz. The village overview there (900p, FSR 3.1 Native, 40 fps):
    38.6 fps, the render thread 22.3 ms of the 25, 467 of 600 on time, 87 late, the slowest 1%
    at 46.8 ms (doubled frames), 9.1 W. It is the CPU that runs out, not the GPU: recording is
    13.2 ms a frame in that scene with FSR 3 on (8.9 without it at the same draw count: the
    motion-vector pass draws the scene's geometry a second time and 6.9 MB of constants are
    copied), the wait for the GPU 9.0. A faster clock will not help it; a cheaper motion pass
    would.
  - The motion pass made cheaper per draw (2026-11-19; renderer_d3d12.cpp, the comment above
    `FlatTable`). It looks at every opaque scene draw of the frame, and did for each: three or
    four look-ups of the shader's record in a table by hash, two node-based tables filled and
    emptied a frame (`order` twice, gPreviousIndex), and 4 KB of vertex constants compared,
    remembered for the next frame and, for a moving object, copied twice. Now the record hangs
    on the shader (`GuestShader::motionVariant`), the tables are one flat one emptied by a
    count, and the constants go only as far as the vertex shader can read
    (`MotionVariant::constantBytes`, from ConstantEnd); the "only the camera moved" test keeps
    its last answer, since draw after draw asks it about the same shared camera registers.
    Lighthouse replay with FSR 3.1 Native: the pass's counts are the same before and after
    (101 scene draws, 7 skinned and 28 rigid moved, 35 drawn). That scene has a hundred scene
    draws and shows no difference in time on the PC; the village overview has thousands and is
    where it has to be measured. On the Deck in the village overview (900p, FSR 3.1 Native, 40
    fps, 1300 MHz) it moved little: recording 12.8 ms a frame against 13.2, 38.4 fps against
    38.6. The pass's own line there: "of 568 scene draws ... 15 skinned and 358 rigid ones
    moved; 373 drawn ...; 2.29 ms". So the scene has hundreds of scene draws, not thousands,
    and the cost is the 373 motion draws (6 microseconds each) and working out that they moved.
  - Why 358 "rigid" draws move there: they are not still objects mistaken for moving ones. A
    replacement for the camera-only test that judges by position on screen (kept:
    `cameraOnlyWork`, fifteen points of the view, 0.3 of a pixel; NIER_MOTION_EXACT=1 for the
    old element-by-element one) changed no count in the lighthouse replay. `NIER_MOTION_WHY=1`
    logs which register made a draw count as moving: c43, c46 and c0 of a few vertex shaders,
    and those shaders skin from a palette of matrices in their constants (`c[43 + a0]`). They
    are animated things posed on the CPU side, and their motion is real. "Rigid" in this code
    only means "skinned without textures".
  - So the work per moving draw was cut instead: `rigidMoved` stops at the first position
    register that changed and no camera-only window explains (it used to try every window of
    four across a palette shader's two hundred position registers before answering), and the
    pass sets render target, root signature, viewport, scissor, pipeline, descriptor table and
    topology only when they differ from the draw before (a draw that binds textures may upload
    some, so it sets everything and the next starts afresh). Lighthouse replay: the same counts
    as before (rigid moved 50.7 a reading on average, 57.6 drawn), picture looked at. Not yet
    run on the Deck in this form.
  - Shader constants, the rest (2026-11-19). Two things were still copied in full or again:
    - The command thread copied all 8 KB of constants into every draw (BuildDraw: about 20 MB a
      frame in a wide scene). It now copies only as far as the draw's two shaders read
      (`GuestShader::constantEnd`, set when the shader is translated; `ShaderConstantEnd` in
      renderer_d3d12.cpp does the reading of the text for both sides). What lies beyond in
      `RendererDraw::constants` is not set; the one reader that looked there, the camera vote
      in TemporalBeginFrame (c5-c8 of every scene draw), now passes over draws whose vertex
      shader does not read that far.
    - Draws with the same constants as the draw before, as far as they read them, are four in
      ten (lighthouse: 43,000 of 107,000 in 600 frames; the passes of one mesh). BuildDraw gives
      such a run one `constantsGroup` number (a compare against the run's first draw), and
      ExecuteDraw makes one block in the arena for the run instead of one a draw, unless the
      block does not reach as far as this draw's shaders read or either draw needs the shadow
      map's constants restated (that changes the copy, so the test for it was moved ahead of
      the copy and reads the draw's own constants).
    Lighthouse replay at 1080p output with shadows on Ultra: constants copied to the GPU 1410 KB
    a frame down to 1040 (with the game's own shadow maps more draws could share); a frame
    captured on the Deck replays pixel for pixel as before; the three verification switches
    silent; picture looked at. On the Deck, the village overview at 900p with FSR 3.1 Native,
    40 fps, 1300 MHz, with this and the motion pass changes: 38.8 fps (38.4 before), recording
    11.9 ms a frame (12.8), the motion pass 1.78 ms for 406 draws (2.29 for 373: 4.4
    microseconds a draw against 6.1), constants 5.4 MB a frame (6.6), 477 of 600 frames on time
    with 81 late and the slowest 1% at 46.6 ms (470, 84, 47.6). The user saw lighting and shadows
    right. Better on every count and still
    short: the render thread takes 21.5 ms of the 25, recording 11.9 and then waiting 9.6 for
    the GPU.
  - Those two add up because the render thread waits for the GPU to finish each frame before it
    records the next (RenderFrame: WaitForGpu after Present; the arena, the retired resources
    and the read-backs all count on the GPU being idle when a frame starts). Recording frame
    N+1 while the GPU draws frame N would make the frame cost the larger of the two, not the
    sum: 12 ms here instead of 21.5. That is the next large step for this scene, and a deep
    change (two arenas, resources retired a frame later, read-backs delivered a frame later,
    settings changes and the kept buffer's drop waiting for the GPU by themselves).
  - Built (2026-11-19), behind a switch and off unless asked for: `NIER_OVERLAP=1`, or a file
    `recomp/overlap_on` (for the Deck, where it can be made and removed over SSH between
    launches; `NIER_OVERLAP=0` wins over the file). Chosen when the renderer starts
    (renderer_d3d12.cpp `gOverlap`, logged as "overlap on"). What it does:
    - Everything a frame's commands read that the CPU fills in exists twice, and frames take
      the two sets in turn (`SwapFrameSet`): the command allocator, the draw descriptor heap,
      the arena (two of 128 MB in place of one of 256), the list of retired resources, the
      read-back buffer with its pending list, the stage timer. A frame takes the set of the
      frame before last once that frame's fence value has passed and its read-backs are
      delivered; only then are that set's retired resources let go and its stage times read
      (the [perf] line's GPU stage times are therefore those of two frames earlier).
    - A frame is handed to the GPU only when the one before has finished there
      (`WaitForFence(gOtherSetFence)` before ExecuteCommandLists): one frame on the GPU, one
      being recorded. Without that limit two could queue on the GPU, which gains nothing and
      let the game run further ahead of its read-backs (1 to 4 frames late at 240 fps, 4 for a
      third of them).
    - The read-backs go to the game from a thread of their own (`DeliveryThread`) that waits
      for the frame's fence value: the moment the GPU has made them, as before. The game may
      hand over its next frame as soon as this one is with the GPU (`FrameOutOfHand` right
      after the submit), not after the delivery.
    - The wait for the swap chain moved from before recording to before Present: with one
      frame of latency it lasts until the frame before is on screen, and waiting there first
      would put the recording back behind the GPU.
    - Still waiting for an idle GPU by themselves: a resolution or shadow setting change
      (ApplyResolutionSetting), the kept vertex buffer starting again, Resize, the temporal
      upscaler's context being destroyed, a frame being saved, and movie frames (their
      textures and upload buffer are reused frame to frame).
    - "Waiting for the GPU" in the [perf] line is, with overlap on, the time blocked on those
      two fence waits.
    Measured on the PC (lighthouse replay, 240 fps cap, 4K FSR 3 shown at 1920x1200): render
    thread 0.96 ms a frame against 4.14 (the 3.2 ms of GPU time no longer waited for), frame
    rate at the cap both ways, present to present as even. The debug layer (NIER_D3D_DEBUG=1)
    reports nothing through the lighthouse. The Deck's captured frame replays to the same
    file, on and off. Read-backs (NIER_LOG_WRITEBACK=1, frames between the frame a read-back
    is from and the frame the game is building when it arrives): a steady 2 with overlap off;
    with it on 1, 2 or 3 in near equal parts, 2.1 on average. Five late was what made the
    exposure swing (RendererSubmitFrame's comment); three has not been seen to, and has not
    been looked at long.
    On the Deck (same day; village overview, 40 fps profile: 900p, FSR 3.1 Native, manual 1300
    MHz read from steamosctl, Proton-GE, overlap on by the file): 39.9 fps where it was 38.8;
    present to present 596 and 597 of 600 within 1 ms of 25.00 where 477 were, 3 or 4 long
    frames in a window where 81 were; render thread recording 9.4-9.6 ms, waiting for the GPU
    0.02 (it was 11.9 + 9.6), the rest of the 25 ms spent idle before Present. The window
    after the cutscene: 600 of 600. The user saw the brightness steady.
    Same cutscene at 60 fps, 720p FSR 3.1 Native, 1300 MHz, overlap on: 59.4-59.5 fps, 584 and
    588 of 600 within 1 ms of 16.67, 11-13 long frames a window (1% slowest 22 ms, longest
    31-33); recording 8.8-9.5 ms, GPU stages about 13.9 ms together, the render thread idle 7
    ms a frame before Present. Neither the render thread nor the GPU fills the 16.7 ms, so the
    late frames come from somewhere else (not looked into: the game's own threads are the guess).
    The same again with overlap off (file removed, no "overlap on" line in the log, 1300 MHz):
    36.9-42.8 fps in the cutscene, median present to present 19-31 ms, 42-157 of 600 on the
    median; recording 8.9-10.9 ms plus 6.5-7.2 waiting for the GPU. So the overlap is not what
    makes the remaining late frames: without it this scene is nowhere near 60.
  - Late frame trace (2026-11-19): `NIER_LOG_LATE=1`, or a file `recomp/late_on` when the
    renderer starts. One `[late]` line for each frame presented more than 1.3 times the usual
    interval after the one before (at most 24 in 600 frames), with the game's side (arrived how
    long after the frame before, waited for room, lay queued) and the render thread's (free
    before it came, waiting for its set, recording, handing to the GPU, swap chain, Present).
    `RendererFrame::handOverBegan` / `queued` carry the game's times.
    First reading, Deck, village overview at 60 fps (720p FSR 3.1 Native, 1300 MHz, overlap
    on), 8 late frames in the cutscene: six had the game on time (16.7 ms after the frame
    before), recording as usual (7-12 ms), nothing to wait for on the GPU (the frame before had
    finished there) and then 13-22 ms waiting for the swap chain, where 6.5 is usual; two had
    the recording itself take 15 and 24 ms. So most of what is left is on the presenting side:
    the frame before had been drawn and was not yet taken by the display. The GPU is at
    99-100% busy there with 14 ms of stages in 16.7 and gamescope scaling 720p to the panel
    on top, which is the likely reason (not shown: a run at a higher GPU clock would tell).
    The long ones at scene changes are the game arriving late (70-140 ms) or a long recording
    (24-60 ms) and are another matter.
    The run at 1600 MHz (read from steamosctl; else the same) says the GPU clock is not it:
    59.5-59.7 fps with 6-16 long frames a window, the same picture in the trace (game on
    time, 10-24 ms waiting for the swap chain), and the same kind of late frame in light
    scenes where the GPU has most of the frame to spare (frames 2561-5528: recording 3-6 ms,
    swap chain 20-30). The GPU stages were no shorter at 1600 and recording was longer
    (10.5-11.2 ms): the CPU ran at 2400-2700 MHz against 3100-3500, the two sharing 15 W. So
    1600 gains nothing here, and the late frames are in how frames meet the display: the wait
    for the swap chain follows the display's refreshes, the game's frames come from its own 60
    Hz timer, and where the two drift past each other a frame waits a refresh more.
    Second thoughts the same day, nothing new measured: (1) the 1600 MHz run gave the GPU no
    more room (its stages were no shorter), so it does not rule out a full GPU in the heavy
    scene; only the late frames in light scenes do that, and there are few of them (about one
    in ten seconds), so there may be two causes. (2) Taking the game's tick from the swap
    chain's release would not help: in the late frames the game was early and its frame lay
    queued 4-13 ms for the render thread. Not built.
    The trace was extended to tell the two apart (overlap only): a second `[late]` line for
    the frame before (handed to the GPU how long before its present, finished there how long
    after, the swap chain taking the next how long after) and a summary of those every 600
    frames; DeliveryThread notes when the GPU finished each frame (`gGpuDone`). Works on the
    PC; not yet read on the Deck. The user called the performance good enough for now
    (2026-11-19), so this is where it rests.
  - Overlap is the default (2026-11-19, at the user's word, after the Deck runs above and
    before any long play session with it). Off with `NIER_OVERLAP=0` or a file
    `recomp/overlap_off`; the log says which ("overlap on" / "overlap off"). The earlier
    `recomp/overlap_on` file no longer means anything. What to watch for is the exposure: the
    read-backs reach the game 1 to 3 frames late at 240 fps where it was a steady 2.
  - Frame Rate row (2026-11-19, at the user's word): 40 fps added, for a handheld on a 40 Hz
    display, and 90 fps taken off. The row reads 30, 40, 60, 120, 144, 240, Uncapped. Stored
    values keep their old meaning (pcsettings.cpp `MenuValue` / `StoredValue`): 40 is stored as
    7, a saved 2 (90) is read as 120. 40 runs through the limiter like the rates above 60
    (`FrameRateCap`). On the PC with `NIER_FRAME_RATE=7`: 39.9-40.0 fps, median interval 25.00
    ms. The row itself has not been seen on screen.
  - The Deck's own frame rate limiter (Performance menu) with the game's VSync On gives the
    "ticks" (the user's finding, 2026-11-19, then measured). The Aerie, same spot, Proton-GE
    Latest, clock automatic (1040 MHz), 60 fps profile:
      limiter off, VSync On : 59.5-59.6 fps, 554-556 of 600 on time, slowest 1% 20.9-21.5 ms, 9.8 W
      limiter on,  VSync On : 56.4-57.6 fps, 538-553 on time, slowest 1% 33.6-33.7 ms, 5-7 frames
                              of 600 skipped from view to shorten the queue, 8.1 W
      limiter on,  VSync Off: 59.3-59.9 fps, 554-579 on time, slowest 1% 18.1-25.6 ms, 8.2 W
    So it is the pair that is bad, not the limiter alone: with VSync On the game presents with
    an interval of 1 and drops queued frames to stay level, and the limiter holding a frame back
    makes that happen several times a second; a late frame becomes a doubled one. With VSync Off
    the game presents at once and gamescope does the pacing. The "57 fps with frames doubled"
    readings earlier that day were most likely this, not the GPU clock or the Proton version
    (the limiter's state was not recorded then). Either cure works; under gamescope nothing
    tears with VSync Off. Done since: under gamescope VSync counts as off whatever the setting
    says (settings.h `SettingsVsync`: Wine and GAMESCOPE_WAYLAND_DISPLAY set; all three places
    that acted on the setting read it), so the Deck's default limiter does no harm;
    `NIER_GAMESCOPE_VSYNC=1` keeps the setting. Run on the Deck in that form, the same spot,
    limiter on and VSync On in the menu: the log has the gamescope line, the [perf] lines read
    vsync 0, 59.7-60.0 fps, 565-581 of 600 on time, slowest 1% 18.2-18.9 ms, 10.6 W. (The GPU
    clock was at 1600 MHz for that run, see the setting read at the time below, so its figures
    are a little better than the three runs above for that reason too; the test is that the
    1% tail is at 18 ms and not 33.)
    Run again with the real state read as auto (1040 MHz), limiter on, VSync On in the menu:
    59.7-59.8 fps, 538-563 of 600 on time, slowest 1% 19.0-20.3 ms, 8.6 W, 68 C. That is the 60
    fps profile as people will get it by default.
  - Recommended Steam Deck settings, DRAFT (to be measured as two whole profiles; the figures
    are from separate runs of 2026-11-18/19):
    - 60 fps: Deck refresh 60 Hz, the Deck's limiter on or off, GPU clock automatic; in PC
      Settings Frame Rate 60 fps, Output Resolution Screen's own, Upscaling Off, Shadow Quality High (VSync
      does nothing in Game Mode). Measured in the Aerie on Proton-GE Latest at the automatic
      1040 MHz: 59.7-59.8 fps, slowest 1% about 20 ms, 8.6 W. The village overview is heavier
      at the automatic 1040 MHz (real state read as auto, limiter on): 59.2-59.4 fps, 530-534
      of 600 frames on time, slowest 1% 22.8-28.4 ms, 8.7 W, 70 C, the busiest thread 58% of a
      core. With the clock forced to 1600 MHz it read 59.7-59.9 fps, 562-571 on time, slowest 1%
      18.6-19.5 ms at 12.7 W. So forcing the clock buys a slightly evener heaviest scene for
      about 4 W: optional, not part of the profile (tools/deck-launch.sh does it).
    - 40 fps with FSR 3.1 (the user's choice, 2026-11-19): Deck refresh 40 Hz; Frame Rate 40
      fps, Output Resolution 900p, Upscaling FSR 3.1, Upscaling Quality Native, Shadow Quality
      High; GPU held at 1300 MHz (`NIER_GPU_CLOCK=1300` before tools/deck-launch.sh in the launch
      options). In play 39.7-39.8 fps, slowest 1% about 28 ms, 9.5 W. In the village overview
      38.6 fps with some frames doubled (short of CPU time there, see above). Fallback: Output
      Resolution Screen's own at 1100 MHz, 39.9-40.0 fps with the slowest 1% at 27 ms, 8.5 W.
    - Decided by the user, 2026-11-21: with the renderer's overlap the 40 fps profile is no
      longer needed, and the README gives one profile: Deck refresh 60 Hz, Frame Rate 60, Output
      Resolution 720p, Upscaling FSR 3.1 Native, Shadow Quality High, GPU at 1300 MHz. That
      clock is now `tools/deck-launch.sh`'s default (was 1100); 1600 is not recommended (see the
      1600 MHz run above). The two profiles above stay here as what was measured.
    Proton: both draw without launch options; the user found Proton-GE Latest smoother than
    Proton Experimental at the same clock (60 against 57 fps in play, in runs that were not of
    the same spot).
  - The Deck does not always load nier.exe at 0x140000000 (2026-11-19: 0x6ffffbc90000). For
    naming `perf` addresses take the base from the first nier.exe line of `/proc/<pid>/maps`
    and subtract it (scratch `perfsym.py <flat> <exe> <symbolizer> <base>`).
- White line down the right edge at 420p (Upscaling Quality's Balanced on the Deck; F12 captures
  from there, replayed on the PC with `NIER_RES_SCALE=0.5833`): at 7/12, 10/12 and 13/12 the
  1280-wide surfaces come to x.67 pixels and `Scaled()` rounded them up, a column wider than the
  picture. The last column was black and the one before it about six times too bright, already
  in the scene before the bloom passes, with upscaling off as well. Which pass leaves the column
  is not found; `Scaled()` and `ScaledInt()` now round down, and the captured frame is clean at
  7/12 and 10/12 and unchanged at 8/12, 9/12 and 12/12 (edge columns measured).
  The user confirmed on the Deck that the edge is gone.
- Native with FSR 3.1 or 4 is their anti-aliasing alone (Native AA): `UpscalingMode` returns 2 at
  the display's own resolution, the 2D pass is still found (`FindFlatPhase`) so its draws take
  the upscaler's output and no jitter, and `BeginFlatPhase` does nothing when the render-sized
  and display-sized targets are the same one. With FSR 1 Native is plain native rendering.
  Checked on the PC: lighthouse replay, `[fsr3] upscaler ready: 3.1.6, 1493x840 -> 1493x840`,
  picture correct, upscaling 0.37 ms of GPU time there.

## Debugging tools worth taking to another Xbox 360 recompilation

Written 18 November 2026 at the user's request. Most of the tools made here depend on the
recompiler's runtime (guest memory at g_base, the PPC context, the table of recompiled
functions), not on NieR. They are spread through recomp/runtime with NIER_ names and with the
game's addresses inline; for a second game, pull them into a library of their own with the
per-game addresses in a config file.

Usable as they are:
- NIER_BREAK=<function>,<from frame> (main.cpp): hardware breakpoint on a recompiled function;
  logs the guest registers and the guest call chain. NIER_BREAK_MAX, NIER_BREAK_DUMP.
- NIER_WATCH_WRITE=<address>,<bytes> and NIER_WATCH_READ=<address>,<bytes>,<from frame>
  (main.cpp): page protection plus single-stepping; logs which guest code writes or reads a
  range, with the call chain. This is what found Kaine's warp (watch her position) and the
  fishing camera (watch the pad's storage).
- Function coverage (cover.cpp, cover_prologue.h, the build_cover build): NIER_COVER=<first
  frame>,<last frame> lists the functions that ran and the frames a rarely run one ran in.
- The sampling profiler (profiler.cpp, NIER_PROFILE) and its memory tools: NIER_SCAN_F32,
  NIER_SCAN_U32, NIER_SCAN_TEXT, NIER_DUMP_RANGE.
- Guest thread stack dumps (DumpGuestThreads, GuestCallChain) and NIER_LOG_CLOCK (who asks the
  kernel for the time).
- Mid-asm hooks (XenonRecomp's own feature, nier_hooks.toml): the way every game-logic fix here
  was made.

Usable once one address of the new game is found:
- The main loop's time step. Here: sub_82496D00, hook at 0x82496E60 with the step in f31, and
  the float the game keeps it in (0x827B8B34). With it come the stall logger (NIER_LOG_STALLS),
  recorded input replayed tick for tick (gametick.cpp) and the helpers that turn "every N
  frames" into "every N/30 s" (highfps.cpp). To find it: break on the kernel's time functions,
  or scan for a float near 1/60 that follows the frame rate.
- Recorded input (input.cpp): hooks XamInputGetState, which every game calls. The marker for
  "gameplay began after a loading screen" is a draw-count rule tuned to this game.
- Scripted input for test runs (NIER_AUTO_PRESS, NIER_AUTO_MOVE, NIER_AUTO_STICK) and
  NIER_FPS_AT: general, but the routes are this game's.

Tied to this GPU layer rather than to the game:
- Frame captures and their replay (framecapture.cpp, tools/replay_frame.ps1, NIER_CAPTURE_AT,
  NIER_RECORD_AT): they record the Xbox 360 GPU command stream, so they work for any game run
  through this renderer and not with another one.

Not reusable: the fixes themselves and anything keyed to NieR's objects or script tables. The
method is: watch the memory that goes wrong, take the call chain, find the per-frame assumption,
hook it and scale it by the time step.

### Slow on a graphics card in a dock (eGPU), 2026-11-26: kept geometry moved into the card's memory

The user's Ally with an RTX 3080 Ti in a dock ran no faster than the Ally's own Radeon, and changing the
resolution or the upscaler made no difference: the scene took 7 to 10 ms from 720p to 4K. A replay of one
captured frame there showed the copies cost nothing and the 629 draws cost all of it.

The cause: the vertex and index bytes kept between frames (KeptVertices) were in an upload heap, which is
system memory. A card in a slot reads that fast; one on a Thunderbolt/USB4 cable fetched everything it drew
across the cable every frame (17 to 30 MB a frame in play, about 2.3 GB/s). They are now in a default heap
(the card's memory), filled by copies from the arena; `NIER_KEPT_IN_SYSTEM_MEMORY=1` is the old way.
Replay of `frame_f24874` on the eGPU at 720p, with its geometry kept between frames as in play: scene 9.2 ms before, 3.9 ms after. Same picture on the PC, byte for byte.

Not done: the per-frame arena (constants, 2 to 5 MB a frame, and geometry that changes) is still system
memory, likely most of the 3.9 ms that is left there.

### First release (0.7.0): the game's code is built on the player's machine, 2026-11-29

Ending A was reached on 2026-11-29 (909,600 frames in the last session, 0 failed draws). Decided by
the user for the first release: version 0.7.0; an installer; and the installer does not carry the
game's recompiled code, it builds it on the player's machine from their own copy.

- nier.exe is now the runtime alone (2.8 MB). The recompiled code is in `nier_game.dll`, which
  nier.exe loads from beside itself at start (after the frame replay, which does not need it).
  Neither is linked against the other. `tools/gen_gamelink.py` (run by `compile_ppc.ps1`) writes
  both halves of the link from the same lists: `recomp/runtime/gamelink.gen.cpp` (a table of the
  201 runtime functions the game's code calls: 180 kernel imports, 21 mid-function hooks; and the 8
  original functions the runtime calls by name, passed on through pointers) and
  `recomp/gamedll/gamelink_dll.cpp` (each of those 201 defined in the DLL as a jump through the
  table; `NierGameLink`, the DLL's one export, takes the table and gives back `PPCFuncMappings`).
  Both carry a number made from the lists, so a DLL built for another runtime is refused with a
  message. The runtime reads the function table through `GameFunctions()`.
- The DLL is built with llvm-mingw 20261117 (ucrt, x86_64; clang 23.1.6), which may be passed on
  freely and needs no installation, where the runtime is built with Visual Studio's clang-cl
  (22.1.3). Options: `-O3 -march=haswell -mtune=generic -msse4.1 -ffp-contract=on
  -fno-strict-aliasing -fno-exceptions -ffunction-sections -fms-volatile`, which is what clang-cl
  made of the old command line. Found on the way: clang-cl drops `-ffp-contract=off` as an unknown
  argument (hidden by `-Wno-everything`), so every build so far, the playthrough's included, had
  contraction "on" (within one expression), not off as the comment in compile_ppc.ps1 says.
- `compile_ppc.ps1` builds the DLL with llvm-mingw when it is unpacked in `tools/llvm-mingw`
  (clang-cl otherwise). That DLL is byte for byte the one a player's install builds (same SHA-256),
  so a playtest here tests the players' code.
- `tools/gamefiles.cpp` (nier_gamefiles.exe, shipped): `check` / `game` take the player's copy from
  a folder or an Xbox 360 disc image (XDVDFS; partition offsets 0, 0xFD90000, 0x2080000,
  0x18300000) and check default.xex's SHA-1; `checkdlc` / `dlc` take downloadable content from a
  folder (a content package, or a folder already unpacked: dlc.cpp now lists and serves a
  "<name>.d" folder that has no package beside it); `build` downloads the compiler (191 MB, checked
  by SHA-256; curl.exe and tar.exe of Windows), runs jumptables.exe and writes nier.toml (what
  make_config.ps1 does), runs XenonRecomp, compiles and links, then deletes the compiler and
  everything made on the way. 36 seconds on the 9900X3D with the download.
- `tools/installer.iss` (Inno Setup 6.7.4, installed in `tools/InnoSetup`): per-user install, asks
  for the game (folder or image) and optionally DLC and DLSS, runs the steps above with a progress
  page. Unattended: `/VERYSILENT /SUPPRESSMSGBOXES /DIR= /GAME= /DLC=`. Uninstalling removes the
  game copy only if Setup made it, and asks before deleting saves. `tools/make_release.ps1 -Version
  0.7.0` builds from committed source and makes the zip and the installer (13 MB); `-Test` packs
  the working copy for trying it.
- Tested: extraction from a folder and from a test image packed from the game folder (all files
  identical); the image reader also lists a real full disc dump of another game; a silent install
  from the test image with unpacked DLC (51 s), the installed copy boots with the DLC listed, and
  uninstalls cleanly; the load-a-save route runs in the 3D game with the llvm-mingw DLL.
- Not tested: a playthrough on the llvm-mingw DLL (a different compiler from the one Ending A was
  reached on); the wizard's pages by eye; a real NieR disc image; mounting unpacked DLC in the
  game; the DLSS download from Setup; Proton. The Steam Deck needs its own installer.

### A hitch every 1800 frames that grew through a session, 2026-11-29: vertex range records never dropped

The user, after the Ending A session (3.4 hours at a 60 fps cap): "hitching that happens every few
seconds, wonder if it's a memory leak"; a fresh start of the installed copy was fine. The log's
present-to-present lines show it: from a quarter of an hour in, one long frame in every third
10-second window, exactly every 1800 frames, 30-50 ms at first, 50-100 ms after an hour and over
100 ms (median 102, up to 160) by the end. 402 such frames in the session.

- Cause: `gVertexRanges` (gpu.cpp, one record for every place vertex data was drawn from) was
  walked every 1800 frames by `VertexCacheTrim`, which dropped a record only when it had no misses.
  Places whose bytes keep changing (particles, the 2D layer) have misses, and the game keeps
  drawing such geometry from new addresses, so the table only grew: 16,312 records after three
  minutes standing in the Aerie, about 2,000 more every 30 seconds, and the walk (on the GPU
  command thread, a cache miss a record) took longer each time. The same rule dropped the records
  of unchanging geometry that was still in use, which then was hashed in full again.
- Fix: a record goes when nothing was drawn from its place since the last walk (not hashed and not
  in its copy-only spell for 1800 frames), whatever its misses. The same three minutes: 8,800 to
  9,000 records before each walk and 5,300 to 6,000 after, level, and the walk stays under 1 ms.
- The walk is logged when it takes 2 ms or more, and every time with `NIER_LOG_VERTEX_RANGES=1`
  (`[gpu] vertex range records: ...`).
- Not tested: a long session with the fix. At 240 fps the walk came every 7.5 seconds.

### Emil at high frame rates, 2026-11-29: the trail test in the other partner classes, and his flight's fixed step: fixed

The user: "emil was having the same behavior as Kaine due to high frame rate", "emil would also fly
very fast".

- Three partner classes share the update sub_82213DC0 (so the "am I stuck" hook already covered
  Emil), but each has its own follow routine in vtable slot +924: Kaine's sub_821F02C0 (vtable
  0x8201D088), sub_8224D3F0 (0x82021700) and sub_822536A0 (0x82021B68). All three hold the same
  instructions (`lwz r11,16(r10)` / `clrlwi r9,r11,29`: a trail point when the frame counter is a
  multiple of 8), and only Kaine's was hooked. Found by listing every mask test of the frame
  counter (base 0x85F08458, +16) in the recompiled code and matching the functions against
  tables in the image that resemble Kaine's.
- PartnerTrailCadence is now hooked at 0x8224D69C and 0x82253810 as well. Emil in the user's
  save (slot 2, the stone field) is the object at 0x848C50E0 with vtable 0x82021700.
- Measured with `NIER_LOG_PARTNERS=1` (new: trail points a second for each partner), slot 2 at
  60 fps: Kaine and Emil both 3.79 a second with the hooks, where the game's own test would give
  7.5 (and 30 at 240 fps). Not seen on screen by me: whether this ends Emil's warping and his
  flying fast is for the user to check. If he still flies fast, the cause is a per-frame speed
  somewhere else.
- The user's check, 2026-11-29 (240 fps, then 30, with the log now also giving each partner's
  speed over the ground from the position at +144): the trail hooks did not slow him. Emil
  (0x848C50E0) 5.7 to 7.7 a second on average and 20 to 40 in his fastest frames at 240 fps,
  1.5 to 3.7 and 3.2 to 8.5 at 30; Kaine 0.9 to 2.7 and about 7 at both.
- Cause of the speed: sub_822489E8, called by eight of his state routines (sub_82248BA8,
  82249270, 8224ADD8, 8224B148, 8224B778, 8224C4F8, 8224CBF8, 8224E050) with a speed (40 when
  following), returns the step for one frame: direction x speed x 1/216 (0x820216F0) plus a
  weave across his heading, 0.03 cos(2.4 t) + 0.02 sin(8 t); the callers add it to +336, the
  distance he moves this frame. No frame length anywhere: 40/216 a frame is 5.6 a second at
  30 fps and 44 at 240, which is what was measured. Found with NIER_WATCH_WRITE on his position
  and then on +336 (slot 2), which named the routines that write them.
- Fix: hook FlightStepShare at 0x82248A94 (the weave's size, f10) and 0x82248AFC (the speed,
  f31): both times the frame's share of a 30 fps frame. The user's next session at 240 fps: Emil
  1.3 to 2.9 a second on average and 4.3 to 6.3 in his fastest frames, as at 30 fps and as Kaine;
  the user: "looks fixed".
- The two other mask tests of the frame counter are not hooked and not understood: sub_821CB0E8
  (an object's own count at +416 against the counter, low three bits) and sub_822319A8 (multiple
  of 8, then something at 0x84886050).

### The wind round a charging boar, and its hits on enemies, missing above 60 fps, 2026-11-29: fixed

The user: "when using the bull the wind effect on high fps is gone". Recordings (F9) at 30 fps
(seq_f27902: a white cone of streaks round the boar while it charges, and dust at its feet) and
at 280 and 120 fps (seq_f21704, seq_f31695, seq_f33386: neither).

- Cause: the player's update keeps "the distance moved this frame" at +6180. sub_821B6408 stores
  horizontal speed (the vector at +336) x the time scale (0x85F08458+136) x the frame's length
  in 60ths of a second (the float at 0x85F08458: measured 2.001 at 30 fps and 1.000 at 60), and
  sub_821B66F8 compares it with thresholds that only make sense at 30 fps: over 0.25 it runs
  sub_821B6538 (and with it a group of player, partner and camera routines), and over 0.275 while
  riding (state 7) it calls sub_821AF678 with effect 590, the wind. sub_821B8300 uses the 0.25
  test too. At 120 fps the distance is a quarter of what it is at 30 and a charging boar passed
  the tests in one frame out of two hundred.
- First fix, wrong: the hook MoveDistanceAt30 at 0x821B6470 (the `fmuls f11,f0,f13` in
  sub_821B6408) gave the multiply 2.0 for the frame's length. The user at 240 fps: "wind cone is
  not fix and collision is not working on the enemies" (so the 0.25 test does gate the boar's
  hits, and they were broken above 60 fps as well).
- Why: the vector at +336 is not a speed but the distance moved in the frame. Measured in the
  user's next ride (the hook compared it with the change in position at +144): equal on 30 frames
  out of 30 at 240 fps. So the figure goes by the square of the frame's length. Riding, a 30 fps
  frame covers 0.72 and 1.33 in a charge (figures 1.4 and 2.7); at 240 fps the game's own
  figures were 0.02 and 0.04, at 120 fps 0.09 and 0.17, against thresholds of 0.25 and 0.275.
- The fix: the hook (registers f12, f13, r3) makes the distance what a 30 fps frame would have
  covered (x 2 / frame length) and the frame length 2.0. NIER_FRAME_COUNTS=1 turns it off;
  NIER_LOG_MOVE=1 logs the distances and figures. Confirmed by the user in that ride, at 240 and
  120 fps: "wind cone is fixed along with collision". (That build still decided between the two
  cases by measuring; the measuring was taken out afterwards and only the correction kept.)
- How it was found: the recorded input would not replay (the menus lost step: once the cursor
  started on another save slot because `cp` had not kept the save files' dates, once the title
  came up 1,100 frames later), so the user rode again with a coverage build and pressed F8 (new:
  function coverage for two seconds, cover.cpp CoverRequest) twice at 120 fps and once at 30.
  Functions that ran every frame at 30 and once or never at 120 led to sub_821B6538 and its
  caller's test; the effect objects seen only at 30 (vtable 0x8200EE78, made by sub_82156D00)
  are the wind's.
- Function coverage works with the game's code in a DLL: `tools\build_cover.ps1` builds
  nier_game_cover.dll (tools\cover_dll.cpp), run with `NIER_GAME_DLL=nier_game_cover.dll`.

### Bursts of 78 ms frames at 240 fps, 2026-11-29: the main loop waited for the controller (awaiting the user's check)

The user, after the check of Emil's speed at 240 fps: "had some massive fps drops". The log: two
bursts 3,600 frames (15 seconds) apart, each about ten frames of 75 to 90 ms, steady 240 fps
otherwise; nothing logged in them and the render thread never over 10 ms.

- Found with the stall logger at a lower limit (`NIER_STALL_MS=45`, new: gametick.cpp; the limit
  was fixed at 100 ms and these frames are under it). 25 stack dumps in two bursts (frames
  16748-16758 and 22523-22530, 78 ms a turn): the main loop was in sub_8258CBC0, the caller of
  XamInputGetState, in every one, with XamInputGetState its last import.
- Cause: XamInputGetState read the controllers itself (ReadPad: gSlotMutex, SDL_LockJoysticks,
  SDL_GetGamepadButton / Axis), and SDL holds its joystick lock while its own threads talk to a
  device. With the user's Steam Controller that was 78 ms at a time, again and again for about a
  second, every quarter of a minute. Nothing to do with the day's game fixes.
- Fix (input.cpp): the SDL thread copies every controller's state into gSnapshot after each batch
  of events and at least every millisecond (SnapshotPads), and the game reads the copy under a
  mutex held only for the copy. XamInputSetState no longer calls SDL_RumbleGamepad either: it
  leaves the levels for the SDL thread (SendRumble). The game's thread calls nothing of SDL's now.
  Cost: a controller's state reaches the game up to a millisecond later.
- Not tested with a controller by me (test runs ignore them): the build boots. Whether the bursts
  are gone is for the user to see; what SDL is doing with the Steam Controller in those moments
  was not looked into, and a controller's input may still freeze for those 78 ms.
- Also from these logs: the vertex range table (see above) stays bounded but reaches 63,000
  records while moving around, and its walk every 1800 frames then takes 5.6 ms, more than a
  frame at 240 fps. Not done: spreading the walk over several frames.

### Steam Deck installer, 2026-11-29: runs on the Deck, and the game starts from the entry it makes

The user: "it would be a good idea to have an installer for Steam Deck".

- `tools/deck_install.py`, started by `tools/deck-install.sh` (`bash deck-install.sh` in the unzipped
  release folder, Desktop Mode). Python because SteamOS has it and nothing else needs installing.
  The same steps as Setup and nier_gamefiles.exe on Windows, done in place: the game from a folder
  or an .iso (the XDVDFS reader and the DLC search ported from gamefiles.cpp), then the build:
  jumptables.exe and XenonRecomp.exe are Windows programs and are run with Proton
  (`<Proton>/proton run`, a prefix of its own under recomp/gamebuild, relative paths so that no
  Windows paths are needed), nier.toml is assembled as make_config.ps1 does, and the sources are
  compiled with the Linux build of the same llvm-mingw release (84 MB, checked by SHA-256, removed
  afterwards), as `x86_64-w64-mingw32-clang++` with the options of gamefiles.cpp. Proton is found in
  the Steam libraries (Experimental first, then the highest numbered).
  Unattended: `--game <folder or .iso> [--dlc <folder>] [--proton] [--toolchain] [--keep] [--no-steam]`.
- Microsoft's d3dcompiler_47.dll (Proton's own cannot compile the game's shaders): decided by the
  user, shipped in the release. make_release.ps1 takes the copy the Windows SDK provides for
  shipping with applications (Windows Kits\10\Redist\D3D\x64), checks its signature, and puts it
  in recomp\build\proton\ so that on Windows the game keeps using the system's; deck_install.py
  copies it beside nier.exe. It is never committed. Setup leaves the Deck's files out.
- The Steam entry (the user: "rename the Steam entry to NieR Gestalt during the Add to Steam
  portion"). steamos-add-to-steam hands Steam a file and Steam names the entry after it, "nier.exe".
  First try, wrong: a desktop entry (Name, Exec = nier.exe). Steam took the name but made the
  desktop file itself the program, which cannot start (the user: "does not work"). A hard link
  with the name and no .exe ending is no way round it: Proton does not run it (tried with
  jumptables.exe: with the ending it writes its files, without it nothing runs and proton still
  exits 0).
- Now (decided by the user): deck_install.py writes the entry itself (`write_steam_entry`). Steam
  only reads these files when it starts, so it is closed (`steam -shutdown`) and started again;
  not in Gaming Mode. `userdata/<account>/config/shortcuts.vdf` is Steam's binary key/value
  format (0 list, 1 string, 2 number, 8 end; an entry: appid, appname, Exe quoted, StartDir with
  a trailing slash, LaunchOptions, ..., tags): read, checked to write back to the same bytes,
  the entry for this nier.exe renamed or a new one added (appid: CRC-32 of the path and name,
  top bit set), with `"<folder>/deck-launch.sh" %command%` as its launch options. Proton is
  forced through "CompatToolMapping" in config/config.vdf, a block keyed by the appid with Steam's
  name for the tool (proton_experimental, proton_<N>, or a custom tool's own name). Both files
  are copied aside first (`.before-nier-<time>`); a file that does not read back, or anything
  else unexpected, changes nothing and the game is added Steam's own way with the steps printed.
  `--add-to-steam` does only this step.
- Tested on copies of the Deck's own two files on this PC: the existing entry for the new copy
  renamed with its options (its Proton mapping was there already and left alone); a second run
  changes nothing; a new folder gets a new entry and a mapping, and taking the new block out of
  config.vdf gives the old file; no shortcuts.vdf at all gives a file with the one entry; a cut
  file is refused untouched. Run by the user at the Deck against Steam itself
  (`bash deck-install.sh --add-to-steam`, after an attended install of their own): "it works".
- Tested on this PC only, the parts that do not need Linux: the folder check, a real disc image of
  another game read and refused, an image packed from the game folder extracted with every file
  identical, the DLC package found and copied.
- The release zip had backslashes in its entry names (ZipFile.CreateFromDirectory in Windows
  PowerShell 5.1), which unpack on Linux as loose files with no folders. make_release.ps1 now
  writes the entries itself with forward slashes and checks the result. A check with Python's
  zipfile is worthless for this: on Windows it turns the backslashes into slashes when it reads
  the names (read the central directory raw).
- Run on the user's Deck over ssh (SteamOS 3.9.5, Python 3.14.6; Proton Experimental picked from
  Experimental, 11.0 and GE), in a new folder, unattended with the game and DLC folders already
  on the Deck: 2 minutes in all, of which the copy of 6 GB and Proton's first start are most.
  `proton run` ran both tools outside Steam with relative paths; 89 files compiled 7 at a time.
  The nier_game.dll it built is byte for byte the one built on Windows (sha256 23959362...): one
  game code for every player on either system. The zip unpacked into its folders, the scripts
  had LF line ends, the DLL was put beside nier.exe, and what the build made was removed.
- Not tested: starting the game from that folder (it has to be added to Steam on the Deck
  itself), the questions and the zenity / kdialog pickers of an attended run, a disc image on
  the Deck, steamos-add-to-steam.

### Release 0.7.0 published, 2026-11-30

https://github.com/techman771/nier-recomp/releases/tag/v0.7.0, tag v0.7.0 on commit 654f9e1: the
installer (13 MB) and the zip (45 MB), built by `make_release.ps1 -Version 0.7.0`.

- Checked before it went up: built from committed source only; no game files, no NVIDIA files, no
  saves or settings in it, and nothing personal (the build path `C:\Projects\Nier Recomp` is in
  the exe and the PDB); the zip unpacked, the game added and `nier_gamefiles.exe build` run in a
  scratch folder gave the same nier_game.dll as before (sha256 23959362...), and that copy
  booted with 1,533 pipelines. Put on GitHub as a draft first; the user then uninstalled their
  copy, ran the release's own Setup as a new user would ("installed confirmed test is good to
  go") and said to publish.
- Do not install a second copy with Setup on the development PC to test a package: the install
  is recorded under one AppId, and installing elsewhere and uninstalling again would take the
  user's own install's uninstall record with it. Test packages from the zip in a scratch folder.
- GitHub's public API gives each release asset's SHA-256 (`digest`), which an updater can check
  a download against.
- Next, asked for by the user: 0.7.1 with an updater in the game (a notice of a new version, then
  an update that asks first, downloads, rebuilds the game's code and restarts; usable with a
  controller).

### 0.7.1 in progress, 2026-11-30: updater, the game's own font, Yonah's walk on the waits (nothing committed)

Asked for by the user after 0.7.0 went out. State at the end of the session's work; see the code
for the details (update.cpp, gamefont.cpp, tools/gamefiles.cpp "update").

- Version: the `VERSION` file (0.7.1). compile_ppc.ps1 writes recomp/runtime/version.gen.h
  (`NIER_VERSION`); make_release.ps1 refuses a `-Version` that differs (except `-Test`).
- The check (update.cpp, a thread started after SettingsLoad): one WinHTTP request to
  api.github.com/repos/techman771/nier-recomp/releases/latest; the release's zip is found by its
  name and taken with its size and `digest` (SHA-256). `check_updates` in settings.ini and a
  "Check for Updates" row on the PC Settings page (item 76) turn it off; `skip_update` holds a
  version the player skipped. `NIER_UPDATE_FEED=<file>` gives the answer from a file,
  `NIER_UPDATE_ANSWER=<1/0/2>` answers the offer after 1.5 s, `NIER_UPDATE_DUMP` /
  `NIER_SCREEN_DUMP=<file>` save the screens as PPM (all for tests).
- The offer (UpdateOffer, after PrewarmWait, before the game begins): a screen the game draws
  itself, answered with a controller (A update, B not now, Y skip; the names follow the
  controller in use), or Enter / Esc / S. The loops hand an empty frame to the presenter each
  pass, as PrewarmWait does: without one nothing new is shown.
- The update on Windows, tested end to end in a scratch install with a local package and feed
  (19 s without a rebuild, 50 s with one; the game restarted by itself and did not offer again):
  the game copies nier_gamefiles.exe to update\nier_update.exe and runs `update <root> <address>
  <sha256> <pid>` with its output on a pipe (STATUS / PROGRESS / ERROR / READY lines, shown as they
  come). That half is frozen: download (WinHTTP; https only, or a local file for tests), SHA-256,
  `tar -xf` into update\new, then the NEW package's nier_gamefiles.exe (as update\nier_finish.exe)
  with `finish-update <root> <pid>`. That builds the game's code in update\new from a copy of the
  installed default.xex only when it has to: `nier_game.stamp` beside the DLL is a hash of what it
  was built from (the two tools, gamelink_dll.cpp, ppc_context.h, the three config files, the
  compiler's name and options); every build writes it, so 0.7.0 installs rebuild once. Then
  READY, the game closes, the new files are moved over the old ones (which are put back if any
  move fails), and nier.exe is started. The next start sees update\nier_finish.exe, logs "started
  after an update", makes no offer and clears the folder.
- The Steam Deck (asked for by the user before 0.7.1 goes out: "let's get the auto-updater working
  on deck before releasing"). Under Wine the game writes update\request.txt (version, address,
  SHA-256, size, pid) and reads update\status.txt in the same words as the Windows updater's
  pipe. The rest is tools/deck-launch.sh and tools/deck_install.py (their headings say it all):
  - deck-launch.sh, while the game runs, looks for the request once a second and runs the
    INSTALLED deck_install.py `--update-requested`: download (urllib; https, or a local file for
    tests), SHA-256, unpack with zipfile into update/new, then the NEW package's own
    deck_install.py `--finish-update <install>`: builds nier_game.dll in update/new from a copy
    of the installed default.xex when `nier_game.stamp` differs (build_stamp: as BuildStamp on
    Windows, with the Linux compiler's name; every build writes it), puts d3dcompiler_47.dll
    beside the new nier.exe, writes update/ready.txt and READY. The game closes; the launcher
    then runs the new script's `--apply-update <install>` (files moved in with os.replace, the
    old ones put back if one fails; update/applied.txt, which the game reads as "started after
    an update") and starts the game again with the same command, in a loop. As on Windows the
    installed half is frozen: launcher, --update-requested, and the two calls into the new one.
  - If the game is closed before READY the launcher stops the updater (it runs in a session of
    its own, its pid in update/updater.pid; the pid is only used if that process is still
    deck_install.py) and removes update/new.
  - `bash deck-install.sh --update`: the same by hand in Desktop Mode with the game closed (the
    game's own message says so when nothing answers its request within 15 s, i.e. when it was
    not started through deck-launch.sh). It asks GitHub itself (NIER_UPDATE_FEED=<file> as in
    the game) and compares with the `VERSION` file make_release.ps1 now puts in a package.
  - The updater is run without Steam's LD_LIBRARY_PATH and LD_PRELOAD (its runtime's older
    libraries and the overlay are not for the system's python or the compiler), and the two
    Windows tools without DISPLAY, so that nothing of Wine's can open over the game.
  - The compile uses the memory free at the time (MemAvailable), not the total: 6 at a time on
    the Deck instead of 7, also for a first install.
  - deck-launch.env beside deck-launch.sh, when there, is read first (settings without editing
    the launch options; used for the test's NIER_UPDATE_FEED).
  - Tested on the Deck over ssh in the test folder (Documents/NieR-installer-test), with two
    -TEST packages built from the working copy (one with VERSION 0.7.0, one 0.7.1) and a feed
    file naming the second: a first install (2 min 13 s, the same nier_game.dll, sha256
    23959362...); `--update` by hand with nothing to rebuild (1.7 s, 516 files; a second run
    says there is nothing to do); the launcher with a stand-in for the game
    (%TEMP%\claude\decktest\standin.sh: writes the request, waits for READY) and the stamp
    removed: download, compiler, rebuild, READY, files in place, started again, 2 min 15 s, the
    same DLL; the stand-in leaving at "Compiling": everything stopped, update/new gone, the
    version unchanged. Again with Steam's runtime folders in LD_LIBRARY_PATH and a preload set:
    the same.
  - First try by the user in Gaming Mode: "install looks stalled at reading the game code".
    jumptables.exe, started with `proton run` from the launcher, sat for six minutes in a read
    from Wine's server and never wrote anything; the same command typed over ssh at that moment,
    beside the running game, took 2.5 s. Narrowed over ssh by adding groups of what Steam had
    set for the game: gamescope's and the overlay's Vulkan layers do not matter, Mesa's cache
    settings do not matter; Steam's ids for the game do (SteamAppId, SteamGameId,
    SteamOverlayGameId, SteamClientLaunch, SteamEnv, SteamDeck: with these the tool hangs, 45 s
    limit reached, also with no game running). Fix: deck_install.py `plain_environment()` drops
    everything but a login's variables (and NIER_*) at the start of --update-requested and of
    --finish-update when the game asked; the launcher test with those ids set then ran through
    (2 min 7 s). Also: the two tools get ten minutes at most (then an error instead of a wait
    for ever), the game gives up after twelve minutes without a new line in status.txt, and
    --finish-update makes nothing ready when the game has taken its request back. Killing the
    hung tool by hand gave the game its error line ("jump tables could not be read"), update/new
    was removed and the game went on: the failure path works in Gaming Mode.
    (pgrep -f with the tool's name in an ssh command also matches that command: it killed the
    ssh session twice. Use ps and a bracketed letter.)
  - Second try by the user in Gaming Mode: "It works". The game closed, the launcher put the
    files in place and ran Steam's own command a second time; the game came back as 0.7.1
    ("started after an update", no second offer). Their Deck install is now the 0.7.1 -TEST
    package (the folder still has 0.7.0-TEST in its name).
- Save pages, a new install began on page 2 (the user: "set the default page to 1 for saves. It's
  defaulting to page 2"). The note above that "the game only ever calls XamShowDeviceSelectorUI
  from this row" is wrong: with no saves at all the game asks for a storage device by itself at
  the title (frame 612 of a test start with an empty save folder, same call chain as everything
  on that thread), and the port turned the page for it; again on every start until a save
  existed. Seen in the user's fresh 0.7.0 install (settings.ini save_page = 2, no saves).
  Fixed in xam.cpp: SavePageTurn (it runs whenever the save list takes input) notes the time
  and the cursor's row, and the selector call turns the page only when that was within a second
  and on row 3; otherwise it answers as before and logs "asked for a storage device by itself".
  SavePageStart (main, after LoadGame) puts an install back on page 1 when the page it was left
  on holds no GAME_DATA*, which mends installs 0.7.0 had moved. Test starts (scratch settings
  and saves, %TEMP%\claude\pagetest2.ps1): no saves, page 1 -> stays 1; no saves, page 2 ->
  back to 1; saves on page 1, settings on 3 -> back to 1; a save on page 2, settings on 2 ->
  kept; on the list, A / Right / Left / Left on the row -> 2, 3, 2, 1 as before. (The load
  list's cursor starts on the newest save, GAME_DATA1 here: two Downs reach the row.)
- The game's font (gamefont.cpp, formats in its heading): FONT/FONT_MAIN.X360.BIN and
  FONT/FONT_VRAM.X360.BIN in media\layer2.cpk, read through the archive's @UTF index. 3,866
  glyphs, a 1024x1024 tiled 32-bit picture whose four bytes are four layers of glyphs. Used for
  the offer and update screens, "Preparing shaders" and the version label; when it cannot be read
  those fall back to GDI+ as before. '#' has no glyph in the game's font.
- The version on the title screen ("Version 0.7.1", bottom right): drawn by the renderer while
  glyphs.cpp sees the title's own images asked for (TitleScreenShowing). Built; not yet looked at.
- Yonah's walk on the port's own waits ("Preparing shaders", the update's progress), bottom right:
  the user first asked for the game's loading emblem (2D/LOADING/LOAD_NORMAL.2DP, one 128x128
  DXT5 texture; drawn turning, then dropped), then for "the 2d yonah walking animation like on the
  initial loading screen". That is 2D/LOADING/LOADING_MOVE (.2DV and .2DP, media\layer1.cpk),
  read by gamefont.cpp (LoadWalk, GameWalkerDraw; the formats are in its heading). What was
  worked out of the 2D packages:
  - .2DV: three "KPKy" parts. "HEAP" (at 0x1000): offsets from "HEAP" of the texture list (+8),
    the names (+12) and the texture headers (+16), the count (+28); 32 bytes a texture: "TX2D",
    name offset, 0, header offset, header size (0x40), pixel offset in the .2DP, pixel bytes, 0.
    A header is a console D3DBaseTexture; its words at +0x1C are the GPU's texture words (tiled
    and row length in the first, format and byte order in the second, size in the third).
  - "0DPS" (the .spd part): sprites (name, parent, x, y, width, height), then at +0xF8 of this
    package 24 bytes an animation (name, length in seconds, repeats, -1, offset of its tracks,
    how many) and 56-byte tracks (sprite name, twelve floats, four bytes of kind). Kinds 0B / 0D
    step the left and right of the sprite's rectangle in its texture, 0C / 0E the top and bottom
    (each: seconds a step, pixels a step, steps before it starts again); 05 / 06 move the sprite
    the other way by the same steps, so the picture stays where it is.
  - LOADING_MOVE has three textures: uv01 a run (5x3 cells of 73 x 114.67, 0.1 s each, the
    animation 1 s long), uv05 the walk (5x4 cells of 76 x 143.5, rows 143.75 apart, 0.1 s each,
    2 s long), uv04 a stumble and a fall (5x5 cells of 168 x 114, 0.17 s each). All DXT3, grey
    with the figure in the alpha. LOADING_STAND holds her standing and waving; the _KAINE and
    _EMIL packages the same for them; LOAD_LONG / LOAD_SERIOUSLONG a 1280x491 "book" picture.
  - On the game's screen (1280x720) the walk's cell is at about x 791..867, y 517..661, at its
    own size. The port draws it at that size (a fifth of the screen's height) but in the bottom
    right corner, clear of its own words, walking on the spot.
  - Checked on "Preparing shaders" (pictures saved every 0.1 s with NIER_SCREEN_DUMP: the steps
    follow one another). The update screen draws her through the same call; not looked at.
  - tools: %TEMP%\claude\cpk_get.py (lists / copies files of a .cpk), tx2d.py and tx2d_one.py
    (a package's textures as pictures). Scratch only; what they write is the game's art.

### Release 0.7.1 published, 2026-11-30

https://github.com/techman771/nier-recomp/releases/tag/v0.7.1, tag v0.7.1 on commit 423c230: the
installer (13 MB, sha256 75f7e81a...) and the zip (45 MB, a8f0de9b...), built by
`make_release.ps1 -Version 0.7.1`. The first release with the updater: from here on a release is
what installed copies are offered, so a release that does not start or does not update leaves
players to mend it by hand.

- Checked before it went up: built from committed source only; no game files, no NVIDIA files and
  no private code in it; the zip unpacked in a scratch folder, the game added and
  `nier_gamefiles.exe build` run (42 s; the same nier_game.dll, sha256 23959362...), and that
  copy started with no saves: version 0.7.1, the game's font and loading animation read, 1,533
  pipelines, "the save page stays 1", and the real check against GitHub answered. GitHub's own
  SHA-256 of both files is the one make_release.ps1 printed. The user said "publish 0.7.1 now"
  while the package was being checked; it was published straight away, not as a draft first.
- Not tested before release: the update screen on Windows since Yonah's walk took the emblem's
  place there (the shader screen and the Deck's update screen were seen), and an update from the
  real GitHub release, which can only happen once there is a 0.7.2.
- The user's own copies: the PC install is still the 0.7.0 release (no updater: Setup for 0.7.1
  into the same folder, leaving the game box empty). The Deck held a 0.7.1 -TEST package without
  the save page fix, which a real 0.7.1 is not offered to; the same day the released zip was
  copied over and put in place by the Deck's own `deck-install.sh --update --yes`, from a feed
  file naming the copy (all 515 files then equal to the release's, the build stamp the same so
  nothing was compiled, saves and settings as they were). Without the feed file the same script
  asked GitHub and answered "This install: version 0.7.1. The latest release: 0.7.1." The game
  was not started on the Deck afterwards.
- The PC install was brought to 0.7.1 later the same day the way the release notes tell 0.7.0's
  players to: the 0.7.1 Setup into the same folder, unattended (`/VERYSILENT /SUPPRESSMSGBOXES
  /MERGETASKS="!dlss" /DIR=...`, no `/GAME`). 53 s; all of the release's files in place, the
  uninstall entry at 0.7.1, saves, settings, the game, the DLC and NVIDIA's files as they were, and
  the copy starts (version 0.7.1, font and animation read, the list's 2,772 shaders and pipelines
  ready in 3.4 s from the cache it already had). Setup's "build" step always builds, stamp or no
  stamp, so running Setup over an install compiles the game's code again and downloads the
  compiler for it (191 MB); here a copy of tools\llvm-mingw was put in
  recomp\gamebuild\toolchain beforehand (with its `unpacked` file) so that nothing was downloaded.
  The DLL came out the same (23959362...).
- Mended for the release after 0.7.1: Setup asks for `build <app> --if-changed`, which leaves the
  DLL alone (no compiler fetched, "The game's code is already built") when it is there, its
  nier_game.stamp is this package's BuildStamp and Nier\default.xex is the right file.
  build_game.cmd asks without the option and always builds. deck_install.py does the same when
  `bash deck-install.sh` is run over an install (`--rebuild` builds regardless). An install made
  by 0.7.0 has no stamp, so the first Setup over it still builds once. Tried in a scratch copy of
  the 0.7.1 package with the new helper: no DLL, built (31 s, 23959362...); again, left alone in
  under a second with no toolchain folder made; a stamp that differs, built; the right stamp with
  another default.xex, refused as before. The Deck script's check was tried on Windows with
  stand-ins for Proton and the build (five cases), not on the Deck, which was asleep; the changed
  installer.iss compiles but no Setup made from it was run (no second install on this PC).
- (This section and what follows it in the 0.7.1 notes above were written after commit 423c230.)

### Release 0.7.2 published, 2026-11-30: the first update taken from GitHub by an installed copy

https://github.com/techman771/nier-recomp/releases/tag/v0.7.2, tag v0.7.2 on commit b816c66: the
installer (13 MB, sha256 2c4a6e4e...) and the zip (45 MB, 3abb5b5c...), built by
`make_release.ps1 -Version 0.7.2`. Against 0.7.1 it holds only the `--if-changed` change above
(Setup and deck-install.sh leave built code alone) and the version; nothing in the runtime changed.
The user asked for it as "release 0.7.2 that fixes the updater"; no fault in the updater itself
was known or found.

- Before it went up (%TEMP%\claude\updtest072, the released 0.7.1 zip with the game and its code
  built): 0.7.1 offered the 0.7.2 zip through a feed file, `NIER_UPDATE_ANSWER=1`. 6 s: download,
  SHA-256, unpack, "The game's code has not changed" (the same stamp, f01230e6..., so no compiler),
  the game closed and came back by itself as 0.7.2 ("started after an update", no second offer),
  the update folder empty, all 515 files the package's. The update screen was looked at
  ("Updating to version 0.7.2 / Restarting...", the game's font, the bar full).
- After it went up: the same scratch copy put back to 0.7.1 and started with no feed file. It asked
  GitHub, was offered 0.7.2, downloaded it from the release and updated the same way (8 s). The
  updater in 0.7.1 works against a real release on Windows.
- A feed file for tests must have each asset's `browser_download_url` as its last field, as GitHub
  writes it (ParseFeed reads an asset's fields up to that key). One written with PowerShell's
  ConvertTo-Json has the keys in another order: "the answer ... was not understood". Make test
  feeds from GitHub's own answer.
- GitHub's answer to `releases/latest` without a login is cached for 60 s: for about a minute after
  publishing, a copy still hears that the old release is the latest.
- Not done: Setup from the 0.7.2 installer was not run (see 0.7.0's note about a second install on
  this PC); nothing was tried on the Deck (the script's check there, and an update in Gaming Mode
  from the real release); the user's own installs are still 0.7.1 and will be offered 0.7.2.

### Ending D's erasing of saves, 2026-12-10 (committed 12 December, not released, never run from the ending)

Ending D erases the character's saves. Until now it would have erased nothing here: the game's only
delete is `XamContentDelete`, which was a generated stub answering "done".

- The game's side (read in the recompiled code, not run): the save worker sub_8211C8B0 has nine
  operations (byte +5584); 7 is delete, asked for by sub_8211C740 and done with a synchronous
  `XamContentDelete(user, XCONTENT_DATA, 0)`, 0 = deleted. Its one caller is a loop at 0x8213D918
  over the packages the game listed (312 bytes each from +124 of the save menu object, count
  +1372): a package is deleted when the word after its XCONTENT_DATA (+432) is 1 or 2 and its
  device is set.
- That word, traced on 12 December 2026 (read, not run): it only says the slot exists. The list is
  built by sub_8213E650: for each slot of the menu's slot group (object +88: a name and a count; with
  a count over 1 the slot's number is added to the name, sub_8213E0D0) the entry's device and word
  are cleared, and when a package of that file name was found on storage sub_8213C5F0 copies its
  XCONTENT_DATA (308 bytes) in and sets the word to 1. (Where 2 is set was not looked for; the loop
  treats it as 1.) Nothing in the list or the loop reads a character's name. So the game asks for
  EVERY existing slot of the group to be deleted, one `XamContentDelete` each: with the GAME_DATA
  group, all three slots of the page in use, whoever they belong to. Not found: where +88 is set for
  this menu, so that the group is GAME_DATA with a count of 3 (and that SYSTEM_DATA is not in it) is
  an inference from the names, not read.
- What follows for the port: on the page in use another character's save goes with the rest (the
  game's own behaviour, and it is only moved to .erased), while on the other pages the port moves
  only saves with the erased character's name. `EraseCharacterOnOtherPages` is given the name of
  each package the game deletes, so if the page in use holds two characters, both names are
  erased from the other pages too.
  Decided by the user, 12 December 2026: the page in use is left as the game does it ("Leave as the
  game does"); the port does not keep other characters' slots there.
- The port's side (`XamContentDelete`, xam.cpp), as the user chose: nothing is destroyed. The package
  and its `.content` are moved to `save\.erased\<date_time>\` (a page's under `pageN` there);
  copying that folder's contents back into `save\` restores them. ListContent has always skipped
  folders beginning with a dot, so older versions do not list it as a save either.
- Save pages (the user: "it should also be done for all the other folders"): the game only knows
  the page in use, so when it deletes a GAME_DATA package the port also moves every GAME_DATA
  package on the other nine pages with the same character name (SAVE.DAT +0x2C, 32 bytes, plain
  text; `EraseCharacterOnOtherPages`). Another character's saves stay. The page in use is left to
  the game. SYSTEM_DATA is shared by all pages and is only moved if the game itself deletes it.
- `NIER_TEST_ERASE=<package>` does the same at start without the game asking, and only when
  NIER_SAVE_DIR is set (a test folder). Tested with it on a scratch copy of the saves (page 2's
  second save renamed "Other", a page 3 added): GAME_DATA1 of page 1 moved, the "Nier" saves of
  pages 2 and 3 moved, "Other" and page 1's other two slots stayed.
- Not tested: the call from the game (argument layout, and what the game shows afterwards). That
  needs a save at Ending D's choice, which the user's playthrough does not have yet. Back up the
  installed copy's `save` folder before that choice.

## Shelved by the user, 2026-11-25

- Late frames (the 25-60 ms frames at 60 fps on the Deck, the late-session 70 ms hitches and
  the stall clusters on the PC): shelved "for now since performance has been rock solid
  otherwise". Not to be worked on until the user brings them back.
- DLSS at 4K falling under 240 fps at times: not a concern for now (performance on the 4090
  "in general ... is great").
- The charge attack's flame missing in the Aerie on the Ally: a false alarm (it shows in the
  village); recordings seq_f5407 and seq_f9218 in recomp/ally_logs/1125b.
- Still shelved from before: the mouse pointer in menus.
