# Stern Spike 3: roadmap to full support

Goal: every current Stern Spike 3 ROM release runs in VPMU the way Spike 2's do (`src/spike2/README.md`): a
ROM set made by the app's "Add a game", played through the VPX plugin, with the manual's switch, coil, lamp and
motor numbers, the LCD, sound, video clips and NVRAM.

Work stays on the branch `spike3-support`, one logical commit per step. `PROMPTS.md` has a prompt for each phase.

The [current setup and remaining work](README.md) supersede the initial status below.
The plugin now has an experimental driver for extracted images, a set registry and cabinet script.

## Status at the start of this roadmap

Done (see `README.md` in this directory for the measurements):

- The AArch64 Linux layer (`spike3_cpu`, `_memory`, `_linux`, `_hle`, `_vfs`, `_drm`), ported from
  `src/cgc/cgc_a64_*`, and the `spike3boot` harness.
- The CPU board's devices (`spike3_machine`): the netbridge on `/dev/ttyAMA5` with its framing, the bridge's
  own commands and the node frames (0x41), SPI, I2C, DRM `card1`.
- Transformers MTMTE LE 1.00.0 runs under `spike3boot` at about 12x real time, passes the netbridge CRC check
  (`0x9b708f9f`) and the power board's image check, and stops at `failed to create GBM device`.

**Phase 1 (graphics) done 2026-12-25** (README "Phase 1"): the boot screen and the attract loop draw, 100 s of
emulated time with no stop, 57 flips a second of emulated time; the live speed is about 0.4x real time, so the
"30 frames a second" is met in emulated time only, which phase 7 revisits.

**Phase 2 started 2026-12-25**: libasound provided by the host (the 18 `snd_pcm_*`, stereo S16 44.1 kHz paced in
emulated time, the TAS5711 amplifier gain, `--wav`); the small libraries are in too (`spike3_hle_libs.*`:
libglib's threads and main loop through the program's pthread_create, GStreamer's two calls, libgpiod's
gpiochip1 lines 3/7 accepted, libnl and libcurl failing cleanly with no network, popen/system refused and the
game coping; empty satellites for gobject and gst-*). **Video is in too**: `spike3_hle_av.*` +
`spike3_hle_video.*` demux the MP4 (avc1/hvc1/hev1), decode with the FFmpeg found at run time (Windows:
`avcodec*.dll` beside the program or `SPIKE3_FFMPEG`, e.g. VPX 10.9's `avcodec64-63.dll`; Linux/macOS: dlopen),
and publish DRM_PRIME frames whose dma-buf sentinel the EGL layer uploads as a texture; AC/DC Remastered's
HEVC attract clip and Transformers 1.00.0's title clip now draw over their slides. Measured 2026-12-25:
AC/DC Remastered ran 300.0 s of emulated time with no stop and no unknown system call (17,667 flips, 298.9 s
of sound, 47,117 switch polls; 0.22x real time). Phase 2 acceptance met except the unexplained black after
the attract clip ends on AC/DC. **Phase 3 started**: the game's device tables (master table + the switch,
driver and lamp object arrays) are found by structure in the live image (`spike3_inventory.*`,
`spike3boot --devices`): AC/DC Remastered 0.87.0 85 switches / 27 drivers / 403 lamps, Transformers 1.00.0
80 / 22 / 299, all rows identical to Kiki's `build_inventory.py` on the same ELFs; a switch's runtime number
is its master class-1 ordinal. Measured 2026-12-25 (same run): the rest-closed switches (troughs, EOS) come
from the tables (`--rest`), switches can be set by manual number, the coil commands (0x40 CoilTrigger, 0x41
rule, 0x4D stop) are decoded to the manual's drivers, and **a game starts**: four coins (the display counts
quarter credits: `CREDITS 1/4` is $0.25 of a $1.00 game) and Start after Guided Setup's Save & Exit take
`mode_flags` 0x0110 (Guided Setup, the black page) -> 0x0010 -> 0x0000 (gameplay), the Trough (8-DR-1) fires,
the flipper and slingshot rules arm, and the LCD shows BALL 1 / BACK IN BLACK; Kiki's factory-config patch
table for AC/DC 0.87.0 is in `spike3_patches.*` (`--patch`, not needed for the start). The lamp writes are
decoded to the manual's lamps by Kiki's SetLEDMultiple2 grammar (181 lamps driven in a 16 s attract run, 0
refused; the 16 GI channels at 204 and Coin Enable at 255 on), and the 0x41 coil rules to their fields
(switch + polarity, pulse level/ticks, hold level, EOS: the started game's flipper rule is the button switch
8-SW-25 closed, pulse 255 for 40 ms, hold 30, EOS 8-SW-16), and the rule's local reflex fires on its
switch's edge (pressing the left/right flipper buttons fires the flipper coils at the rule's level and
length). Standalone `--serve` now feeds the trough and shooter lane switches back on coil pulses
(AC/DC, 40 s, 2 Trough commands including boot vs 17 with static rest states). VPX will supply ball physics.

**Phase 3 started 2026-12-25 (AC/DC Remastered 0.87.0, a Kiki version)**: the title's boards now come from
`spike3_titles.h` (the Kiki profiles' nodebus slots, checked against the `.hex` files); with AC/DC's own six
boards the game finishes node classification and runs to attract: boot screen and slides draw, `0x11` switch
polls flow, `--press 1:16` (Left Coin) gives CREDITS 1/4 and the coin sound plays (real, non-zero WAV), and
`--press 1:11` (Start) reaches the game's switch table. The cabinet's channel 1 is derived by the game from the
slot-1 poll snapshot plus CPU-SPI byte 3 (recorded in README). Still open: the LCD goes black from ~26 s because
the attract clip is HEVC (phase 2 video), and START does not yet start a game (to re-check with video); coils,
lamps, motors by structure and `--devices` remain.

Not done: phases 2 (rest)-7. **No Spike 3 game plays, and none is in the supported list.**

**2026-12-26 (Kiki profile parity pass)**: all verified Kiki patch tables (16 profiles) are applied by the
PinMAME start and `spike3boot --patch --version`; per-version board lists include Star Wars 0.85.0's topper
slots; rest/hold facts (Pokemon Meowth Up, Trap Door/Top Gate latching) and topper lamp group corrections
(Pokemon topper lamps on slot 12) are in; GetVersion walks the game's loaded firmware record using Kiki's
node-bus anchors (IMAGE_HEADER/LEGACY layouts) before the `.hex`/static fallbacks, with QR 0xF9 page-0
identity; four more Kiki executable hashes are pinned. Fallout's declared second 800x480 "Playfield LCD" is
also supported end to end: a second DRM CRTC/encoder on connector A, separate GL readback and `s3_lcd1`, and
a second PinMAME CORE_VIDEO layout (display index 1) only on Fallout sets. Validation:
`vpmu_rombuild_tests` 187 passed, `spike3_key.py`, and `test_host.py` on AC/DC 0.87.0, Pokemon LE 0.87.0 and
Fallout Pro 0.80.0 (frames 5760, second_frames 2880, second_pictures 1). Remaining gaps: optional topper
packages and WS2812 topper lamp grammar, qualified LED/driver commands (0x72/0x14/0x42/0x45/0x46/0x50),
bridge WS2812 strips, QR 0xF2/IC service, and full mech models.

## Rules for every phase

- Do not commit the OTP key, a card image, an extracted card or any game file. The key is the owner's; it goes
  to a tool by a file path or the `--key-file` option, is used for that run and is kept nowhere.
- The Kiki repositories (`kiki`, `kiki-vpx-plugin`) are private, with no public licence. Take their documented
  facts (protocol, command numbers, layouts, where the firmware keeps things); copy no code. Credit them in the
  README the way Spike 2's README credits PAD and the Spike-Pi project.
- Follow the repository's conventions: tabs, BSD-3-Clause header, the file-by-file layout of `src/spike2`,
  nothing of dynarmic outside `spike3_cpu.cpp`, behaviour reached by the structure of the game's own tables and
  not by per-version addresses wherever it can be.
- Verify each step on the real game before the next, and write what was measured in `README.md`.
- Spike 2 must not regress: build it and run an existing Spike 2 set after any change to a shared file.

## Working environment

Not in the repository, so a new session can rebuild it:

| What | How |
|---|---|
| dynarmic | `git clone --recursive https://github.com/VPMUnleashed/dynarmic`, checkout `9b0083fe71` |
| Build | `cmake -S . -B <dir> -G "Visual Studio 17 2022" -A x64 -DSPIKE2_DYNARMIC_DIR=<dynarmic> -DCGC_DYNARMIC_DIR=<dynarmic> -DPINMAME_PROC=OFF -DPINMAME_SPOOKY=OFF -DPINMAME_SPIKE3=ON`, then `--target spike3boot` or `vpmu_plugin` |
| The card | `python <kiki>/tools/spk-extract/spike_extract_win.py <card>.raw.zip extractall <out> --kiki --key <keyfile> --raw-cache <out>.raw` (needs `pip install cryptography pyelftools`; 62 GB sparse cache, about 8 GB extracted) |
| A run | `spike3boot --root <out> --game /games/<title>/game --seconds N` |
| The key | 32 raw bytes or 64 hex characters in a file outside the repository; the extractor's `--key` takes the raw form |

The Transformers card is `transformers_mtmte_le-1_00_0_spike3.Release.64G.sdcard-secure.raw.zip`: MBR, a FAT
boot partition, and LUKS2 volumes (aes-xts-plain64, PBKDF2-SHA256 250000, AF split 4000 stripes) holding ext4.
The game is `/games/transformers_mtmte_le/game`, a PIE ELF with the interpreter `/lib/ld-linux-aarch64.so.1`.

## The phases

| # | Phase | Result | Depends on |
|---|---|---|---|
| 1 | Graphics: GBM, EGL, OpenGL ES, KMS present | the LCD draws | - |
| 2 | The other hardware libraries | sound, video clips, GPIO, no stops | 1 |
| 3 | Boards: switches, coils, lamps, motors | the manual's numbers both ways | 1 |
| 4 | PinMAME's half and the ROM set | a set plays through libpinmame | 1-3 |
| 5 | The plugin, the app and the installers | a table starts it in VPX | 4 |
| 6 | Every release | all current Spike 3 releases | 4 |
| 7 | Verification and release | CI, docs, the supported list | 5, 6 |

Phases 2 and 3 can run in parallel once phase 1 draws.

## Phase 1: graphics

**Why it stops now.** The game links Mesa's libgbm, libEGL and libGLESv2 from the card. Mesa wants a GPU driver
the emulated machine has not, so `gbm_create_device` fails. The game presents through KMS, not
`eglSwapBuffers`: it renders into a GBM buffer, imports it as an EGLImage, draws into a framebuffer on it, and
flips with `drmModePageFlip`.

**What to build** (new `src/spike3/spike3_hle_gl.cpp`, modelled on `src/spike2/spike2_hle_gl.cpp`, ANGLE under it):

1. Stand-in libraries `libgbm.so.1`, `libEGL.so.1`, `libGLESv2.so.2` (`spike3_hle::stand_in`; the library
   builder already makes an AArch64 ELF whose stubs trap to host functions). Export exactly what the program
   imports: 16 `gbm_*`, 14 `egl*` (plus what `eglGetProcAddress` hands back), 73 `gl*`, and `libdrm`'s 13
   `drmMode*` (these are real libdrm calls on `/dev/dri/card1`; the card's libdrm can stay if the DRM model is
   enough: try it first).
2. 64-bit guest pointers: Spike 2's handlers read 32-bit `c.arg(n)`; use `call::x(i)` and `call::ptr()`, and
   `call::vf()` for floats.
3. The GBM objects are bookkeeping only (a buffer's size, stride, a handle); the buffer's pixels live in the
   guest's own memory (the DRM dumb buffer or the EGLImage's backing).
4. EGL: one display, a config, contexts that share, a window surface per display. `eglCreateImageKHR` /
   `glEGLImageTargetTexture2DOES` / `eglCreateSyncKHR` / `eglClientWaitSyncKHR` come from `eglGetProcAddress`
   by name: provide them.
5. The present: `drmModePageFlip(fd, crtc, fb, flags, user_data)` is the frame. Read back the framebuffer the
   page flip names, queue the completion event the game reads from the DRM fd (`drmHandleEvent`, a 32-byte
   `drm_event_vblank`), wait for the 60 Hz vblank, as Spike 2's `eglSwapBuffers` does.
6. Strings the game checks: GLES 3.1, the extension list (`GL_OES_EGL_image_external_essl3`,
   `GL_EXT_texture_format_BGRA8888`, ...); `GL_MAX_*` limits; `eglGetConfigAttrib`'s
   `EGL_NATIVE_VISUAL_ID` echoing the GBM fourcc the game asked for (XRGB8888).
7. Hand the frame to the machine: a `display_config` as Spike 2's (`on_frame`, `lcd_storage`).

**Facts to check against the game, not assume.** Transformers' LCD size and orientation (1920x1080 on the
Pokemon cabinet, a portrait playfield LCD on others); the second display (some titles have a playfield LCD on a
second CRTC: `KIKI_SPIKE3_SECONDARY_DISPLAY` in Kiki's runtime is the model); whether `drmModeGetResources`
needs more than one CRTC/connector.

**Acceptance.** `spike3boot --gl <ANGLE dir> --frames <dir>` writes PNGs; the boot screen and then the attract
or Guided Setup screen come out right, at 30 frames a second or better. `[stderr]` shows no `failed to create
GBM device`. Spike 2 still draws.

## Phase 2: the other hardware libraries

All are stand-ins of the same kind. For each: export what the program imports, log the first call of anything
unimplemented, verify with the real game.

| Library | Imports | What the game does |
|---|---|---|
| `libasound.so.2` | 18 `snd_pcm_*` (versioned `ALSA_0.9`, `ALSA_0.9.0rc4`: the stand-in must carry the symbol versions) | stereo S16 PCM at 44.1 kHz through one PCM; pace `snd_pcm_writei` at the card's rate; mixer controls come as I2C writes to the TAS5711 (slave 0x1b; registers 0x07 master, 0x08/0x09 channels: 0x30 unity, 0xff mute, half-dB steps) |
| `libavcodec.so.59`, `libavformat.so.59`, `libavutil.so.57` | 10 + 9 + 6 | video clips: `avformat_open_input`, `av_read_frame`, `avcodec_send_packet`/`receive_frame`; the game asks for `h264_v4l2request`/`hevc_v4l2request` hardware decoders (`avcodec_find_decoder_by_name`, `avcodec_get_hw_config`, `av_hwdevice_ctx_create` with DRM): remap to the software `h264`/`hevc` and hand frames back as RGBA or NV12; use `spike2_h264` (Media Foundation / libavcodec by dlopen) for the pictures |
| `libgpiod.so.2` | 8 | `gpiod_chip_open_by_name("gpiochip1")`, lines 3 and 7 as outputs (the amplifier's enables), set values: succeed |
| `libglib-2.0` | 7 (`g_thread_new/join/exit`, `g_main_loop_*`) | threads and a main loop: implement `g_thread_new` through the program's `pthread_create` |
| `libuuid` | 7 | `uuid_generate`, `_parse`, `_unparse`, ...: use the card's own libuuid; it runs as it is |
| `libnl-3`, `libnl-genl-3` | 23 + 6 | netlink to the Wi-Fi: no network here; make the sockets fail cleanly and keep the game going |
| `libcurl` | 9 | the online services: refuse every request (`CURLE_COULDNT_CONNECT`); the games have no network |
| `libgstreamer-1.0` | 2 (`gst_init_check`, `gst_deinit`) | return success |
| `libcrypto.so.3` | 15 (SHA-1, SHA-256, AES-192-OFB) | the card's own library runs as it is |

The libraries the card holds itself (glibc, libstdc++, libcrypto, libuuid, freetype ...) run unchanged.

Also in this phase, the system calls the run showed: `clone` with the flags `0x4111` (a `fork` for `popen`;
glibc's `popen`/`system` need `execve`): the game calls it for `xdg-user-dir`, `mkdir`, `rm -r`: either refuse
(`ENOSYS`) as now and let the game take the error, or interpose `popen`/`system` as Kiki's guest shim does.

**Acceptance.** The game runs 5 minutes of emulated time with no `unknown system call`, no stub-device warning
that matters, sound arriving at the host at the right rate (a WAV from the test harness), a video clip playing
in the attract loop.

## Phase 3: the boards (switches, coils, lamps, motors)

**State now.** `spike3_machine` answers the node frames' identity (`0xfe` version from the `.hex` header, `0xff`
status, probes) and the switch poll (`0x11`) with every switch open. Output commands (coils, lamps, LEDs,
motors) are read and dropped. The boards for Transformers are hard-coded in `spike3_boot.cpp`
(slots 1, 8, 9: pinnodes `0x042D502B`; the QR reader at slot 4, `0x00140040`, is not listed yet).

**Do:**

1. **Find the tables by structure**, as `spike2_devices::find_tables()` does, instead of a per-version profile.
   Transformers' master device table is at `0xafe4f0` (979 records of 0x50 bytes: +0x00 name pointer, +0x20 key
   `(board u16, position u16, class u16, type u16)` with class 1 switch / 2 driver / 3 lamp), and the
   per-class object arrays hold the manual's numbers (lamps `0xaf4798` stride 0x28, drivers `0xaf3f60` stride
   0x58, switches `0xafccd8` stride 0x40; a record's u16 manual id and master index). The Kiki project's
   `tools/profilegen/build_inventory.py` reproduces them (Transformers: 80 switches, 22 drivers, 157 lamps);
   re-derive the method in C++ from the guest's memory once it has loaded, and check it against that tool's
   output for every release in phase 6. The board-to-node mapping is not constant: reconcile it against the
   wire (which slot the game addresses) for each title.
2. **Switches.** Slots 8 and 9 (playfield) and 1 (cabinet) report 8-byte active-low images through `0x11`;
   the byte for input *p* is `p/8`, bit `p%8`, 1 = open. The reply is `rol(x, i) ^ image[i]` with `x` the seed
   byte of a 3-byte inner frame. Take the resting image from the game's own per-channel buffer where Kiki's
   profile says it lives (`channel_idle_base`, +0x20 fold, stride 0xb0), or from the table's "closed at rest"
   switches (troughs, EOS, optos); the cabinet's channel 0 is the SPI image (`m_spi_idle`). Add
   `spike3_pinmame_set_switch(number, closed)`.
3. **Coils and rules.** The inner commands match Spike 2's family: `0x40` pulse, `0x41` the 47/48-byte coil
   rule (flippers, pops, slings: see "Coil reflexes" in `src/spike2/README.md`; Spike 3 uses the same pin node
   firmware families, 1.44.0 on Transformers), `0x4d` driver off, `0x46` mask. Reuse the Spike 2 decoder's
   logic; do not duplicate it: factor the shared parts into one place if that is cleaner, with Spike 2's
   behaviour unchanged.
4. **Lamps and LEDs.** `0x80-0xbf` LED updates, `0xc0` run, `0x72` mask, RGB feature lamps as three channels,
   the WS2812 strips (the backbox LEDs are bridge commands `0x29/0x2a/0x2b/0x2f`, not node frames), the
   backbox brightness (`0x21`) and the LCD backlight (`0x27` sub 4/5).
5. **Motors and steppers.** `0x50` family, `tmc5041node` steppers, magnets (`magsensornode`): as Spike 2's, on
   the titles that have them. Read what each title's tables list.
6. **QR reader (slot 4).** Answer `0xf2` sub 0 (status "READY"), 5 (pending), 6 (chunk) so the game does not
   report a missing reader; a table may later inject a code.
7. **Optional boards.** A title's LE/Premium equipment (topper, cabinet lights, second display node) answers
   only when the model has it (`SPIKE2_BOARD(n)` in Spike 2): the same rule here.

**Acceptance.** `--devices <dir>` writes a CSV of the game's switches, coils, motors and lamps with the manual's
numbers; for Transformers it matches the Kiki profile's inventory row for row. A scripted coin and START start a
game, the flippers' rules arm, the trough kicks a ball (switches driven from the harness).

## Phase 4: PinMAME's half and the ROM set

Mirror the Spike 2 arrangement exactly (`src/wpc/spike2.c`, `spike2_pinmame.cpp`, `spike2_public.h`,
`scripts/spike2`, the app's `rombuild`).

1. `src/spike3/spike3_public.h` (the C contract: start, run, switches, coils, LED levels, the LCD, sound, NVRAM,
   power down, read memory) and `spike3_pinmame.cpp`; `src/wpc/spike3.c` and `spike3.h` (the machine driver, the
   CPU interface, the switch/solenoid/lamp mapping, the LCD, sound, NVRAM), registered in `cpuintrf.c/.h`,
   `driver.c`, `gen.h`, `libpinmame` and the CMake files (`HAS_SPIKE3`), under `PINMAME_SPIKE3`, which should
   default ON in the VPMU build once it builds everywhere (the object library already exists).
2. **NVRAM**: the machine keeps its EEPROMs (0x50 and 0x57 over I2C: `spike3_machine`'s `m_eeproms`) and the
   files written under `/data`: the same block format as Spike 2's `nvram()`/`set_nvram()`. A blank machine
   opens Guided Setup.
3. **The set**: a self-contained stored zip (`<set>.zip`, ZIP64 when over 4 GB) with the extracted root
   filesystem's paths at the top level (`games/<title>/...`, `lib/...`, `usr/...`), mapped whole and read on
   demand like `spike2_set` (`spike3_set`; the 1.8 GB `image.bin` is mapped lazily and the clips and scenes are
   many files). Internal links and junctions are followed so the zip stands alone; empty directories are kept.
   Extracted folders and legacy directory junctions remain accepted. The card extraction/package path is:
   the app extracts with Kiki's local `spike_extract_win.py` (using the user's OTP key, never stored), matches
   the executable digest, then builds the stored zip in `rombuild`; `spk_extract import-root ROOT --roms` does the same from
   an already extracted folder. The sets' CRCs/digests live in `spike3_sets.inc`.
4. **Building the set**: LUKS2/ext4 extraction is done by Kiki's `spike_extract.py`/`spk-extract` (AES-XTS,
   PBKDF2-SHA256, AF merge; format notes in `tools/spk-extract/docs/spike3/format.md`), invoked by the app's
   `rombuild` with the user's card and key. The resulting root filesystem is packaged by `write_zip` (stored,
   ZIP64, CRCs checked as it copies), the same zip writer Spike 2's sets use.
5. **Set names.** PinMAME-style as Spike 2's (`<abbr>_<version>h` for LE, no suffix for Pro, `e` for Home
   Edition); Transformers MTMTE LE 1.00.0 first. The titles' abbreviations: `acdr` (AC/DC Remastered), `fallout`,
   `pokemon`, `swars` (Star Wars 2025), `tfmt` (Transformers MTMTE) and `twdr` (Walking Dead Remastered).

**Acceptance.** `vpmu_view <set>` (or the test harness) runs Transformers from its set: the LCD in a window,
sound, keys for the buttons, NVRAM kept across a restart; the app builds the set from the card image and its
CRCs match.

## Phase 5: the plugin, the app and the installers

Spike 3 needs its own system script. The Spike 2 chain is: the game's driver file (`spike2.c`) names a system
script (`SystemScript.cpp`: `"spike2"`), the plugin holds `scripts/spike2/spike2.vbs` built in
(`src/vpx-plugin/CMakeLists.txt`, `foreach(_s spike2 cgc)`), a small stub `stubs/spike2.vbs` serves tables that
load the file themselves, and the installers and the app (`vpx.cpp`, `script_names[]`) know the two names.

1. `scripts/spike3/spike3.vbs`: the Spike 3 system script, from `scripts/spike2/spike2.vbs` (the switch, coil,
   lamp, GI, mech and `GetMech` layer on the controller). Differences are the manual's numbering and the
   LCD (`Controller.Pause`, display sources). Read `spike2.vbs` first; keep what is common.
2. `SystemScript.cpp`: `"spike3.c"` maps to `"spike3"`. `stubs/spike3.vbs`. `CMakeLists.txt`'s script loop.
3. The installers and the app: `installer/unix/install.sh` and `test-install.sh`, `installer/windows/VPMU.iss`
   and `Test-Setup.ps1`, `installer/README.md`, `.github/workflows/vpmu.yml` (the package's `scripts` folder),
   `src/vpmu-app/vpx.cpp`. Every place that lists `spike2.vbs cgc.vbs` gets `spike3.vbs`. An existing install
   must upgrade cleanly (the setup keeps files that were there before; test the upgrade).
4. The plugin: the Spike 3 display(s). The "Initializing" and update-in-progress screens the games draw
   themselves need nothing; a table's second display (a playfield LCD) is a display source as Spike 2's mini LCD.
5. `vpmu_view` (the viewer) and the test harness learn Spike 3: the window's size and the keys.
6. A worked table: the README's "Making a table" gets a Spike 3 section (`LoadVPMALT`, the game name, the
   numbers from `--devices`). The owner's `Tables` folder has none for Transformers yet.

**Acceptance.** A table that names `transformers_mtmte_le`'s set starts in VPX (Windows first), draws the LCD
through ScoreView/Nixie, plays sound, takes the keys, saves NVRAM; the installers build and test clean; Spike 2
and Chicago Gaming tables are unchanged.

## Phase 6: every release

"All current Spike 3 releases" means every title and version Stern has shipped. A release differs from the one
before it in its own `game` binary, the `.hex` node firmware, and sometimes the netbridge and the power board.
The method is structure, not addresses.

1. **Collect.** The titles are those of the Kiki profile list (Pokemon LE/Pro 0.81-0.88, Star Wars LE
   0.85/0.97, The Walking Dead Remastered LE 0.91/0.93, Transformers MTMTE LE 0.86/0.87 and the owner's 1.00.0,
   Fallout LE/Pro 0.80/0.81, AC/DC Remastered 0.87 ...). Ask the owner for each card image; run the same
   extraction. Record each release's netbridge version and CRC, power board version, node firmware family,
   chip table, display(s) and board list.
2. **Per-release facts found by structure**: the chip table (Transformers `0x8e8408`, 28 entries of 0x28 bytes:
   `{chip id, ..., key2 at +0x10}`), the node record and firmware-list heads, the master device table and
   object arrays (phase 3's finder), the switch buffers. Never carry an address from one version to the next;
   verify by a run.
3. **Differences to look for**: a netbridge that answers `0x20` and `0x30` as separate commands (0.98.6 and
   later), a changed `0x18` power board image check, the `GetVersion` reply's size, the Pokemon `AH`/`AJ`
   configuration code split, the node image header layout (the reader differs between SDK builds), a topper or
   cabinet-light board, a second display, QR readers.
4. **A table of releases** in this directory (`RELEASES.md`): set name, game, version, edition, netbridge /
   power board / node firmware, display size(s), boards, status (runs / plays / verified), what is not modelled.
5. Add each to the app's set list and the README's supported table only when it passes phase 7's checks.

**Acceptance.** Every release in `RELEASES.md` boots to attract and takes a credit and START from the harness.
A release not run is listed as not run, not as supported.

## Phase 7: verification and release

1. **CI**: `.github/workflows/vpmu.yml` builds the Windows x64, Linux x64, Linux ARM64 and macOS packages with
   Spike 3. Check each: on an AArch64 host dynarmic's A64 backend runs the guest (the Linux ARM64 build already
   carries Chicago Gaming's A64 game), and `spike3_memory` copes with 16 KiB host pages. The Spike 3 video uses
   the same system decoders as Spike 2.
2. **Tests**: unit tests for what needs no game: the netbridge framing and every reply (frames in, frames out),
   the node cipher round trip, the LUKS2 unlock against a synthetic volume, the `.hex` header version reader,
   the switch-poll arithmetic. They run without a card; add a small test target.
3. **Real-game checks** on the owner's machine: attract, a credit, START, a ball, the flippers, a mode, the
   service menu, Guided Setup, a restart that keeps its settings, 30 minutes without a stop, VPX's pause.
4. **Performance**: the speed against real time (12x now with no drawing; measure with the LCD and video),
   sound without gaps, CPU use; translate-ahead as Spike 2 has (`spike2_pinmame_set_blocks`).
5. **Docs**: README (the supported table, Making a ROM set with the key prompt, Making a table, Building),
   `src/spike3/README.md` rewritten from "bring-up" to the Spike 2 README's shape, THIRD_PARTY_NOTICES, the
   installers' README, the licence section (the Spike 3 sources are BSD-3-Clause like Spike 2's).
6. **Release**: a version bump and notes in the repository's commit style. The owner decides when to push and
   tag; do not push or tag unasked.

## Open questions for the owner

- Which Spike 3 cards can be supplied (each release needs its card and the key).
- Windows first, or all platforms at once.
- Whether the Kiki authors agree to closer reuse than "documented facts only".
- The supported-list policy for a release that boots but is not fully played.
