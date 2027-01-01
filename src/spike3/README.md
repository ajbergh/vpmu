# Stern Spike 3

Stern's third SPIKE platform (Pokemon, Star Wars, The Walking Dead Remastered, Transformers, Fallout, AC/DC
Remastered ...). The game is a Godot program: a dynamically linked **AArch64** Linux executable for a
Raspberry Pi CM4 class board. Like Spike 2 (`src/spike2/README.md`) it runs under dynarmic with Linux emulated
at the system-call level, and the node boards, the netbridge, the LCD and the sound are modelled around it.

**Experimental, opt-in.** Configure with `-DPINMAME_SPIKE3=ON` and build the Release targets
`vpmu_plugin` and `spike3boot`. The [set list](spike3_sets.inc) covers 19 Kiki profile versions
and Transformers LE 1.00.0. These entries are marked experimental. Registration alone does
not establish that a release boots or plays. The measurements below are development history.

## Installing through VPMU

In Games > Add a game, use **Folder...** to select a readable filesystem containing
`games/<title>/game` and `lib` or `lib64`. Choose the ROM destination and click **Build**.
The builder checks the executable against the known SHA-256 values in the set list. A card whose release has an
entry without a digest (e.g. `swars_098h`) is linked by its card name and version as an unverified set; the log
prints the executable's SHA-256. The log also shows the extractor's own progress lines and the gigabytes written,
since a 64 GB card takes several minutes to unpack and extract.
It creates a directory junction on Windows or a symbolic link elsewhere. Keep the
source in place. Existing sets are preserved.

On Windows, select a Stern `.sdcard-secure.raw.zip` or `.sdcard-secure.raw` and click
**Build** to enter your own encryption key as hexadecimal bytes. The masked dialog
passes it to the configured local extractor via standard input. The CLI accepts
`--key-file -` for a line of hexadecimal input. VPMU keeps extracted games under
`%LOCALAPPDATA%\VPMU\images`. Allow space there for the expanded card and the game.
A retry reuses the temporary card until the build finishes or stops. Pause holds the extractor, and Stop ends it.

VPMU's Windows installer bundles a private Python 3.14 runtime with `cryptography`
and the `spk-extract` scripts in `spike3-tools` beside `VPMU.exe`, so no separate
Python or Kiki installation is needed. To use a different extractor installation,
put the absolute path to `python.exe` on line one and the absolute directory containing
`spike_extract.py` and `spike_extract_win.py` on line two of
`%LOCALAPPDATA%\VPMU\spike3-tools.txt`; VPMU also accepts a Python installation
directory, a parent of `spk-extract`, quotes, surrounding whitespace, a UTF-8 BOM,
and `%VARIABLE%` paths in this file. This file contains paths only.

Alternatively, use **Choose extracted folder...** to pair the card with an existing
readable filesystem. VPMU checks the card filename against the game and version.
The equivalent command for a readable folder is
`VPMU --build "C:\Games\acdc" --out "D:\PinMAME\roms"`.

## Guided Setup in the Windows viewer

Focus the game window. Left Shift moves up and Right Shift moves down.
Use the number row for **0** (Select) and **7** (Back). To finish setup,
highlight **Save & Exit** and press **0**. During play the Shift keys operate
the flippers.

## Using extracted games

A set is named as Spike 2's are: the title, the version's major and two-digit minor, `h` for a Limited or Premium Edition, no suffix for a Pro and `e` for a Home Edition (e.g. `pokemon_087h`, `fallout_080`, `acdr_087h`, `swars_097h`, `tfmt_100h`, `twdr_093h`). Add a game and `import_root.py` build the extracted filesystem as one self-contained stored zip, `<set>.zip`, in the PinMAME `roms` folder, like Spike 2's sets. The zip is stored (not compressed), ZIP64 when over 4 GB, and contains the extracted root files under their paths (`games/<title>/...`, `lib/...`, `usr/...`); it is mapped whole and read on demand, so nothing is extracted when the set starts. An extracted folder or junction is still accepted for development.

1. Use your own complete extracted filesystem. Add a game (or `import_root.py --roms`) writes
   `roms/<set>.zip`. Alternatively set `SPIKE3_IMAGES` to a directory containing
   `ac_dc_remastered-0.87.0/games/ac_dc_remastered/game` (or `ac_dc_remastered-0.87.0.zip`), or
   put a test filesystem under `roms/acdr_087h/`. Keep all sibling files and directories when using
   a folder. Availability checks for the executable; startup verifies the executable digest when
   known. An empty digest in the set list means the release is unverified.
2. On Windows point `SPIKE3_ANGLE` at the directory containing libEGL and libGLESv2 and
   `SPIKE3_FFMPEG` at a compatible local FFmpeg runtime. No game or decoder is bundled.
3. Use VPMU.Controller and the set ID for cGameName (e.g. `pokemon_087h`). The plugin can discover a table's
   `kiki/images` directory. A library host can call `PinmameSetSpike3Images` before running a set.
   The table must drive its physical switches, including trough and captive balls. Only the
   standalone harness simulates ball serve. Each set has its own VPMU NVRAM.
   Existing Kiki.Controller table scripts and saves require separate integration.

The guest renders at 1920�1080. PinMAME receives a 1280�720 LCD and 44.1 kHz stereo.
For a standalone smoke test substitute the extracted root, game folder and ANGLE directory:

```powershell
spike3boot --root $root --game /games/pokemon_le/game --version 0.87.0 --gl $env:SPIKE3_ANGLE --seconds 40 --devices --serve --press '0:10@19:250,0:8@20:250,1:16@22:800,1:16@23:800,1:16@24:800,1:16@25:800,1:11@28:800'
```

`--version` gives the harness the release's Kiki profile facts: its version-specific boards, rest and
held-driver lists, inventory topper group corrections and the firmware-record anchors GetVersion walks.
`--patch --version` applies the release's verified profile patch table (without `--version`, patches apply
only to a folder with one profiled release, such as `ac_dc_remastered`).

### NVRAM and the game's settings

Each set's VPMU NVRAM (`<set>.nv` in PinMAME's `nvram` folder) keeps everything the machine retains
across power cycles: the files the game writes under `/data/nv/<game>/` (its NVRAM stores, in
generations) and the I2C EEPROMs at 0x50 and 0x57, which hold the machine's settings. The block has the
same layout as Spike 2's: `S1ST`, a version, then the written files and the EEPROMs.

On exit the machine is switched off like the hardware: `s3_power_down()` delivers the guest's `SIGPWR`
(30), which runs the game's PowerLoss handler; that thread commits the settings, audits and high scores
the game keeps in memory to its NVRAM stores and syncs them, and only then is the block saved (and
reloaded on the next start, before the program runs). So changes made in Guided Setup or the operator
menu — Free Play, pricing, volume, audits, high scores — survive a restart in `vpmu_view`, the VPMU app
and VPX. A save from before this (the written files alone, `S1NV`) still loads; its EEPROMs start blank.

### Importing a local extraction

Run `python scripts/spike3/import_root.py ROOT` from the repository to identify a root by
its known executable digest. Append `--roms ROM_DIRECTORY` to build the self-contained stored zip
`<set>.zip` there (ZIP64 when over 4 GB); internal junctions and symlinks are followed, and empty
directories are kept. `--link` creates the old directory junction instead. The command rejects
unknown or ambiguous images and existing destinations. It does not validate the assets or convert
raw cards. The extracted root is left untouched; the app removes its own extracted copy after the
zip is built.

### Pok�mon LE 0.87.0 in VPX 10.9

The local table conversion uses `pokemon_087h`, `VPMU.Controller` and the embedded Spike cabinet
script. Its existing 10 ms LampTimer advances vpmTimer, provides a time fence 25 ms ahead of
GameTime and drains changed outputs. Use physical mode (SolMask index 2 set to 2).
On Pok�mon LE the driver exposes board 10 DR6 and DR7 on custom outputs 65 and 66. Send
those bytes to the table's servo 5 and 6 handlers. Outputs 5 and 6 remain the slingshots.

The Windows test player reported 97 and 87 for the two servo positions. A cold test with
timed service, coin, Start and flipper inputs saw Game On, the trough pulse at level 240,
a six-to-five ball transition, and left flipper levels 245, 30 and 0. The clean table
contains no test inputs. Its ROM produced 3,600 flips in 60.091 seconds between frames
600 and 4,200. Startup to frame 600 took about 37 seconds. These are guest display flips,
not a measurement of speaker synchronization or unique LCD frames shown by VPX.
The installed Kiki dispatcher reported no installed system for this version.

### Windows x64 host regression check

Run in a fresh working directory with `SPIKE3_IMAGES` set, or with a test `roms/<set>.zip` (or a legacy `roms/<set>` directory).
Pass absolute paths for the script and DLL. Use one process per set.

```powershell
python "$repo/src/spike3/test_host.py" "$build/Release/vpmu64.dll" acdr_087h
```

To run the thread-context, JIT translate-ahead, LCD readback and audio HLE regression tests and all
five `test_host.py` sets together automatically, build the `spike3_test_threads`,
`spike3_test_jit`, `spike3_test_lcd`, `spike3_test_audio` and `vpmu_plugin` targets and use the
default suite runner:

```powershell
python "$repo/src/spike3/test_suite.py" --dll "$build/Release/vpmu64.dll" --roms "$roms"
```

This drives the public API for 48 seconds of audio callbacks. It requires nonblack frames,
non-silent samples, lamps, a trough pulse after Start, Game On and a nonempty save.
The wall timings include startup and callback overhead. This does not measure speaker latency
or prove that the VPX player keeps up. The switch fixtures are specific to the named releases.
Pass the images folder as an optional third argument to exercise the plugin's per-table override.

| Set | Library smoke test | Wall seconds at 45 s of audio callbacks |
| --- | --- | ---: |
| AC/DC Remastered 0.87.0 (`acdr_087h`) | Passed | 53.20 |
| Transformers LE 1.00.0 (`tfmt_100h`) | Passed | 53.49 |
| Fallout Pro 0.80.0 (`fallout_080`) | Passed | 87.21 |
| Pok�mon LE 0.87.0 (`pokemon_087h`) | Passed | 63.16 |
| Walking Dead Remastered LE 0.93.0 (`twdr_093h`) | Passed | 49.59 |

The AC/DC and Transformers inventory dumps matched the previous 516 and 402 CSV lines
respectively, including their headers. The changed audio pacing reserves a complete write
inside the PCM buffer. Startup, rendering and emulation overhead can still cause underruns.
No other release should be inferred to work from an edition or folder name.

## Where it comes from

- The CPU, memory, Linux and HLE layers (`spike3_cpu`, `spike3_memory`, `spike3_linux`, `spike3_hle`,
  `spike3_vfs`, `spike3_drm`) are the Chicago Gaming A64 layer (`src/cgc/cgc_a64_*`, which runs Tales of the
  Arabian Nights) taken over as it is: dynarmic's A64 frontend, a 36-bit guest address space, AArch64 system
  calls, stand-in libraries built at start-up whose functions trap to the host. Nothing of dynarmic is seen
  outside `spike3_cpu.cpp`.
- The device model is written against the [Kiki](https://github.com/christiancoleman/kiki) project's
  documentation of the same hardware (`docs/platforms/spike2-spike3/protocol.md`, `src/platforms/spike3`),
  which was checked there against the netbridge firmware's own code. The Kiki and kiki-vpx-plugin repositories
  are private development repositories without a public licence: only their documented facts (the frame format,
  command numbers, reply layouts, where the firmware keeps its tables) are used here, no code is copied.

## The machine

| File | What |
|---|---|
| `spike3_devices.*`, `spike3_netbridge.cpp`, `spike3_nodes.cpp`, `spike3_cpuboard.cpp` | `spike3_machine`: the devices the game reaches through `/dev` |
| `spike3_hle_gl.*`, `spike3_hle_gl_{gbm,egl,image,gles,objects,draw,query,host}.cpp`, `spike3_gl_impl.h`, `spike3_gl_host.h` | `spike3_gl`: the game's libgbm, libEGL and libGLESv2, provided by the host over ANGLE (`--gl`) |
| `spike3_png.h` | the harness's PNG writer (`--frames`) |
| `spike3_boot.cpp` | `spike3boot`, the standalone harness (`cmake --build ... --target spike3boot`) |

- **`/dev/ttyAMA5`, the netbridge** (an RP2040 on the CPU board): `STX cmd id payload checksum ETX`, with
  0x02, 0x03 and 0x1b escaped as 0x1b + (byte | 0x80). The game's own commands are answered: the bridge's
  version and CRC-32 (computed from `netbridge.elf`'s `.text`, `.rodata` and `.binary_info` sections in
  turn, as the bridge does: the Transformers image gives 0x9b708f9f, the value the game checks), the power
  distribution board's versions and image check (`0x18`/`0x17`), the line frequency and voltage, the backbox's
  brightness and LCD status, node enumeration. Everything for a node board is command `0x41`.
- **Node boards (0x41)**: `[slot | 0x80 (| 0x40 scrambled)][inner length][inner command and bytes][reply length]`,
  the inner bytes through a per-slot XOR stream. Answered so far: GetVersion (`0xfe`, the version from the profile's
  node-bus anchors walking the game's own loaded firmware record in its declared layout, then the `.hex` image header
  and the profile's static firmware fallback), the switch poll (`0x11`, every switch open), status, probes and key
  fetches (checked blocks of zeros; a profile-verified QR reader's `0xf9` page 0 puts its firmware major/minor in
  response bytes 4/5), traffic control (`0xf0`). A board the title does not have times out as the bridge
  does (unread bytes 0x55, status bit 2).
- **`/dev/spidev4.0`**: the cabinet's own inputs (channel 0), at rest.
- **`/dev/i2c-10`**: the 32 KiB EEPROMs at 0x50 and 0x57, the amplifier's registers.
- **`/dev/dri/card1`**: KMS (`spike3_drm`), 1920x1080: dumb buffers, two connected HDMI connectors,
  `PAGE_FLIP` with its completion events at 60 Hz. Fallout LE/Pro add a second CRTC behind connector A
  advertising its declared 800x480 "Playfield LCD" (`spike3_profiles.h`); the GL layer reads that CRTC's
  framebuffer back separately and PinMAME exposes it as display index 1 (its `spike3_lcd` table has a
  second CORE_VIDEO layout; `spike3boot --frames` saves its frames as `lcd2_*.png`).

## Measured with Transformers MTMTE LE 1.00.0 (`spike3boot`, Windows x64)

The card's partitions are LUKS2 volumes; the set was extracted with Kiki's `spike_extract_win.py` and the
owner's OTP key (never stored in this repository).

- The program loads through Stern's own dynamic linker and libraries and runs at about 12x real time with no drawing.
- Past the netbridge's identity checks (`netbridge image okay, CRC32=0x9b708f9f`), the power distribution
  board's (`power dist. runtime image matches, not written`, `detected Spike 3 power distribution board`).

### Phase 1: the LCD (measured 2026-12-25, Windows x64, ANGLE from an Electron build's `libEGL.dll`/`libGLESv2.dll`)

`spike3boot --root <card> --game /games/transformers_mtmte_le/game --gl <ANGLE dir> --frames <dir> --frame-ms N`

With **`--window`** instead of `--frames`, ANGLE blits the shared LCD texture straight to a 960x540
EGL window surface. CPU readback and the Win32 DIB remain available if direct presentation fails.
Closing the window stops the run. e.g. the AC/DC demo:
`spike3boot --root acdc --game /games/ac_dc_remastered/game --gl <ANGLE dir> --rest --patch --window
--seconds 75 --press 0:10@19:250,0:8@20:250,1:16@22:800,1:16@23:800,1:16@24:800,1:16@25:800,1:11@28:800,...`.

Window mode plays stereo 16-bit 44.1 kHz PCM through waveOut in 10 ms blocks, priming with 80 ms.
The device and pending queue each hold at most 100 ms. The harness waits until each slice's deadline
and resets the deadline after falling more than 50 ms behind. Every two wall seconds, `[live]` reports
successful presentations per wall second, submitted audio still outstanding (whole blocks), cumulative
queue-empty transitions and discarded stereo frames. Queue depth excludes driver latency. The final
guest flip count alone cannot establish real-time performance.

**The SPI port's transfers take their wire time** (measured 2026-12-25): the CPU board's SPI service thread
polls `/dev/spidev4.0` in a tight loop with an `SPI_IOC_MESSAGE` ioctl each turn (requests
`0x40046b04` sets the clock, `0x40206b00` is the transfer); returning instantly let it run 3.5 M ioctls per
emulated second - 125.3 M of the 125.7 M system calls in a 36 s run - each handled on the host, so the run
went at 0.17x real time. `spike3_devices::ioctl_ns` now answers the transfer's duration (its bytes at the
clock the game set, 1 MHz when it set none, plus 20 us of driver overhead) and `spike3_linux::sys_ioctl`
makes the calling thread wait that long for the result (`block(... result_later ...)`), as the real driver's
completion does: the thread sleeps while the others run. Measured: a 2 s run 8.5 s -> 4.0 s wall, syscalls
3.97 M -> 25,847, SPI ioctls 2.5 M -> 2,948; a 34 s run with the game start 212.8 s (36 s) -> **40.0 s wall
(0.85x real time)**, 442,315 syscalls, 51,240 SPI ioctls, same behaviour (Trough fired 11, flipper reflexes
1 each).

**The clip decode's host cost** (measured 2026-12-25): the attract clip is 1920x1080 HEVC at 30 fps; the
decoder had been opened with `threads=1`, converted a full 8 MB RGBA picture per frame in a scalar loop and
`spike3_outputs`-style uploads had copied it again - 22 s of emulated time took 25.3 s wall with the clip
playing against 14.8 s without any decoder (1.49x). Now: FFmpeg frame threads (`threads=8`, `thread_type
frame`; the send is retried when the decoder answers EAGAIN as its queue fills); the YUV420 to RGBA
conversion has an SSE2 fast path; and a large clip's picture is made at **half size** (960x540, each pixel the
average of its 2x2 block - the scene samples the texture scaled to the panel as for any clip size): 899
frames of a 1920x1080 H.264 clip went 17.4 s -> 7.15 s in `vtest` (decode alone 1.4 s, the fresh 8 MB
buffer's page faults were the rest). Measured in the game: the 22 s run 25.3 s -> **17.5 s wall (1.26x)**,
the 34 s game-start run 40.0 s -> **23.8 s wall (1.43x real time)**, same behaviour. The first ~6 s of boot
stay slower (~0.7x: ANGLE's shader compiles and the guest's asset loading, before the clip path), then the
emulation is ahead of real time; with the window's pacing the panel is 60 Hz at 1x and the sound is
continuous once past boot.

- **What the game needs.** `libgbm.so.1`, `libEGL.so.1` and `libGLESv2.so.2` are Mesa's on the card
  (`/usr/lib64`, with GPU drivers the machine has not): the host provides all three (`spike3_hle_gl*.cpp`, the
  16 `gbm_*`, 14 `egl*` the game imports plus the EGL extensions it takes by name, and the 73 `gl*`). The card's own
  `libdrm` runs as it is, on `spike3_drm`'s ioctls: no libdrm stand-in was needed.
- **The path.** `gbm_bo_create` makes a KMS dumb buffer (so the handle `drmModeAddFB` gets is real) with a
  bookkeeping object over it; `eglCreateImageKHR` (a dma-buf descriptor from `gbm_bo_get_fd`) and
  `glEGLImageTargetTexture2DOES` make a texture of it, which the game draws into through a framebuffer object;
  `drmModePageFlip` is the frame. On the flip the host reads that texture back through four pixel buffers behind
  fences into `display_config::on_frame` (or `lcd_storage`) and queues the completion event, a 32-byte
  `drm_event_vblank` the game reads from the DRM fd (`drmHandleEvent`) at the next 60 Hz vertical blank; `poll`
  on the fd is readable when one is due.
- **Display facts, from the game's behaviour.** The LCD is **1920x1080**, landscape, drawn the right way up when
  the buffer's rows are kept in GL's order (read back flipped, the first run showed everything upside down). It
  asks for `display_number 1` and **fails `create_window` (27 retries) with one connector**: `card1` reports one
  CRTC and **two** connected connectors with two encoders (the CM4's two HDMI outputs, as Kiki's protocol notes
  say). No flip to a second CRTC was seen in 100 s of attract; whether another title uses one is not known.
- **Result.** The boot screen (Stern logo, "TRANSFORMERS: MTMTE PRE/LE", "V1.00.0", "U.S.A.", "ENGLISH - 0"), then
  the attract loop (the title, "ADD CREDITS 1/1.00 3/2.00", "HIGH SCORE #2 EAG 40,000,000", the Stern logo) were
  looked at in the PNGs. **No `failed to create GBM device`, no unknown system call, no stop in 100 s of emulated
  time.** The game flips 57 pictures a second of emulated time.
- **Not met: 30 frames a second of wall time.** The emulation runs at about 0.4x real time with the LCD drawing
  (100 s of emulated time in 248 s on this machine, one CPU thread), so about 23 flips a second of wall time; the
  game's own clock is the emulated one, so it plays at the right speed in emulated time but not yet live.
  Phase 7's performance work (translate-ahead, thread use) is where this goes; nothing was tuned here.
- **What the first screens still print on stderr** (phase 2): ALSA's "Unknown PCM default" (no sound device),
  `Failed to find a V4L2 device for H265` and `invalid DRM frame dropped` (the attract video, whose hardware
  decoder the game asks libavcodec for), `failed to write BQ coefficients` (the amplifier), and the GPIO sysfs path.
- **A node-bus fact found on the way.** The game puts each pin board into "runtime mode" and stops with a null
  read (`failed to switch node 1 into boot mode`'s check) unless the board's `GetVersion` ends with the family
  byte at +14 of the `.hex` header's type-06 record (the fourth version byte) and its first byte is the address
  with bit 7 (boot) clear; `GetStatus` (`0xff`) returns the count of frames addressed to the board since the
  last one, cleared by it, as Spike 2's does. Both are modelled now (`spike3_nodes.cpp`).

### Phase 2 (in progress): libasound (measured 2026-12-25, Windows x64)

`spike3boot ... --wav <file>` (`spike3_hle_audio.*`).

- **The method, from Kiki's guest shim (`spike3_alsa.inc`) and Spike 2's model:** the host provides
  `libasound.so.2` (`/usr/lib64`), the 18 `snd_pcm_*` the game imports, with the two symbol versions the game's
  `.gnu.version_r` asks for (`ALSA_0.9`, and `ALSA_0.9.0rc4` for `snd_pcm_hw_params_get_channels`,
  `snd_pcm_hw_params_get_rate`, `snd_pcm_hw_params_set_rate_near`): `spike3_hle::stand_in::versions` now carries
  them into the built library's version tables.
- One PCM: stereo S16 at 44.1 kHz. `snd_pcm_open("default")` is logged; `snd_pcm_writei` takes the samples and
  the calling thread waits in emulated time until the card has played them (the DRM page flip's mechanism, so the
  game's audio thread runs at the card's pace).
- **The amplifier**: I2C writes to the TAS5711 at slave 0x1b, registers 0x05/0x06/0x07/0x08/0x09, give the card's
  gain (0x30 unity, 0xff mute, half-dB steps, master and channels multiplied, 0x05 bit 6 shutdown, 0x06 bits 0/1
  soft mute; Kiki's "Speaker volume" notes). At boot the game writes 0x05=0x8e, 0x07=0x30 (master unity),
  0x08=0x64 (left -26 dB).
- **Measured**: 1,728,400 frames (39.2 s) in 40 s of emulated time, 3,272,000 (74.2 s) in 75 s; the WAV's header
  is RIFF/WAVE, 2 channels, 44100 Hz, 16 bits. ALSA's "Unknown PCM default" and `snd_*` errors are gone from
  stderr. **The samples are silence** (peak 0 for 75 s): the game writes zeros to the PCM during boot and
  attract, so whether a real sound reaches it (the volume, a coin, a mode) is not verified. Attract sound may
  be the attract video's, which needs the video part below. (Real sound was measured later on AC/DC
  Remastered: see its section - non-zero peaks up to 26407.)

### Phase 2: the small libraries (measured 2026-12-25, Windows x64)

`spike3_hle_libs.*`: stand-ins of the same kind, put at `/usr/lib64` under the sonames the dynamic linker finds
the card's at (`/usr/lib`), plus empty ones where the card's copies would otherwise load against them.

- **libglib-2.0.so.0** (7 imports + the stand-in's own `__spike3_thread_start`): `g_thread_new` starts a guest
  thread through the program's own glibc `pthread_create` (found by `spike3_hle::guest_function`, its start
  routine is the stand-in's `__spike3_thread_start` stub, which calls the GThreadFunc and records its value);
  `g_thread_join` waits for it in emulated time, `g_thread_exit` ends it with its value; `g_main_loop_run`
  waits for `g_main_loop_quit` in emulated time (10 ms slices), `g_main_loop_unref` drops it. The card's
  libgobject-2.0 is an empty stand-in. Not seen called in the first 14 s of AC/DC's boot or Transformers' 16 s
  (the imports are there for code not yet reached).
- **libgstreamer-1.0.so.0** (2): `gst_init_check` → 1 (TRUE), `gst_deinit` → 0; the card's gstapp/gstvideo/
  gstbase/gstallocators are empty stand-ins.
- **libgpiod.so.2** (8): AC/DC's boot opens `gpiochip1`, gets lines 3 and 7 (consumer names `ant1`, `ant2`),
  requests both as outputs (default low), sets line 3 high, releases both and closes the chip - accepted, the
  calls succeed (nothing is wired to the lines). Transformers does the same.
- **libnl-3.so.200** (23) and **libnl-genl-3.so.200** (6), symbol version `libnl_3`: the sockets fail cleanly
  (`genl_connect` → -ECONNREFUSED, `genl_ctrl_resolve` → -ENOENT); the netlink helpers answer without crashing.
  Not seen called in the first 14 s of AC/DC (the card's own libnl had opened an AF_NETLINK socket refused at
  boot in the earlier runs; the game carries on either way).
- **libcurl.so.4** (9): `curl_easy_init` returns NULL (Insider Connected disabled: no network), so the
  game never starts a request; `curl_global_init` succeeds and any `curl_easy_perform` call still returns
  `CURLE_COULDNT_CONNECT` (7). The game carries on.
- **popen/system** (decided: refused): `clone(0x4111)` returns ENOSYS ("fork refused") and `execve` ENOSYS; at
  9.8 s the game tries five forks (its `xdg-user-dir`/`mkdir`/`rm -r` probes) and carries on - no stand-in added.
- **Measured**: AC/DC Remastered 0.87.0 still boots to attract with the small libraries in (1174 flips in 22 s,
  the coin still gives CREDITS 1/4 at 24.9 s), Transformers 1.00.0 still draws (600 flips by 20 s); no unknown
  system call. **Still open: the libav* libraries (the clips) - see below.**

### Phase 2: the video clips (measured 2026-12-25, Windows x64)

`spike3_hle_av.*` (the stand-ins: libavformat 59's 9, libavcodec 59's 10, libavutil 57's 6, symbol versions
LIBAVFORMAT_59 / LIBAVCODEC_59 / LIBAVUTIL_57, an empty libavfilter 8) and `spike3_hle_video.*` (the MP4
demuxer, the decoder found at run time, the published frames).

- **What the game does** (`SpiVideoStreamDecoderBase.cpp`): `avformat_open_input(path)` (an empty filename
  for its preload: "Cannot open input file '%s'"), `av_find_best_stream` (decoder_ret), `avcodec_get_hw_config`,
  `avcodec_alloc_context3`, `avcodec_parameters_to_context`, `avcodec_open2`; then a thread reading
  `av_read_frame` packets (`pkt->pts`), `avcodec_send_packet` and `avcodec_receive_frame`. `avformat`'s and
  `avcodec`'s structures are the card's FFmpeg 5.1 (libavutil 57.28.100, libavcodec 59.37.100, libavformat
  59.27.100): the offsets in `spike3_hle_av.cpp` came from FFmpeg n5.1's own headers (AVFrame.format at 116,
  AVDRMFrameDescriptor's nb_layers at 104 / layers at 112, sizeof 528 - and the frame's format is
  `AV_PIX_FMT_DRM_PRIME` = 179, codec ids H264 27 / HEVC 173, AV_HWDEVICE_TYPE_DRM 8, matching Kiki's
  `spike3_video_forward_open.h` facts). The game expects each **DRM prime frame**: an `AVDRMFrameDescriptor`
  (one object, one layer, `DRM_FORMAT_ABGR8888` = bytes r,g,b,a), which it imports with
  `eglCreateImageKHR(EGL_LINUX_DMA_BUF_EXT, fd ...)` and `glEGLImageTargetTexture2DOES` on a
  `GL_TEXTURE_EXTERNAL_OES` texture, then draws a full-screen triangle strip with its external sampler.
- **The stand-in's demuxer** (`spike3_mp4`, from the moov box as qtdemux reads it): the video track's
  sample table (stts/ctts/elst/stss/stsc/stco/co64/stsz), its `avc1` or `hvc1`/`hev1` sample entry, its
  avcC/hvcC extradata; `avformat_open_input` gives the game one video stream (AVStream/AvCodecParameters at
  the FFmpeg 5.1 offsets), `av_read_frame` hands out each sample in a pooled guest buffer, `seek_file` takes
  the key frame at or before the time. The clip's bytes come from the machine's own files by the path the
  game gives (`spike3_machine::config::read_guest_file`; in the harness, the title's folder).
- **The decoder** (`spike3_video_decoder`): FFmpeg's libavcodec found at run time, nothing linked. Windows:
  `avcodec*.dll` + the sibling `avutil*.dll` in the program's folder (VPX 10.9 standalone's are
  `avcodec64-63.dll` / `avutil64-61.dll` beside its exe), or in the directory `SPIKE3_FFMPEG` names, loaded
  with `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR`; Linux/macOS: `libavcodec.so.58` to `.66` (dlopen), loaded ones or
  beside the program, then the system's. On this machine: `D:\VPinballX-10.9.0\avcodec64-63.dll` (FFmpeg
  `0f53820`, libavcodec 63.24.100, decoders h264 and hevc). The software h264/hevc decoders are used (the
  board's v4l2mem2mem names and its DRM device are answered by the stand-in, `avcodec_get_hw_config` returns
  one DRM_PRIME config). Each sample is turned into Annex B with the parameter sets in front (so no
  AVCodecContext field is written: its layout differs between FFmpeg majors) and the decoder's yuv420p/nv12
  picture is converted to RGBA (BT.601 studio range).
- **The frames**: each picture is published to `spike3_video_frames` under a sentinel dma-buf number (from
  0x5000); its descriptor's `objects[0].fd` is that number, and the EGL layer's `eglCreateImageKHR` looks it
  up there (not a GBM buffer object) and uploads the pixels as a 2D RGBA texture on
  `glEGLImageTargetTexture2DOES`. `glShaderSource` hands ANGLE `sampler2D` where the game wrote
  `samplerExternalOES` (its external textures are 2D ones here); the AVFrame's descriptor and AVBufferRef are
  recycled once `av_frame_free`/`receive_frame` release them.
- **Measured**: a standalone decode (`vtest`) of the first clip gave 45 of 45 pictures (1920x1080, 30 fps); in
  the game, AC/DC Remastered 0.87.0's HEVC attract clip (1.5 s, then a second 1360x768 clip) plays with the
  attract slides over it - the frames at 17-23.5 s of the game's clock show the red smoke behind "PLAYER 1",
  "REPLAY AT 20,000,000" (mean brightness 26, where without the clip it was 4), and Transformers 1.00.0's
  attract clip shows its title over the neon grid (its two clips are HEVC: 1920x1080 and 1360x768).
  **Still seen**: after those clips end (24 s on AC/DC) the LCD is black until the next attract thing: the
  game opens no further clip and draws none, the same black that was there before video decoded - not yet
  explained.

### Phase 2 acceptance: five minutes of emulated time (measured 2026-12-25, Windows x64)

`spike3boot --root acdc --game /games/ac_dc_remastered/game --seconds 300 --gl angle --wav acdc_5min.wav`:

- **Still running after 300.0 s of emulated time** in 1381.9 s wall (0.22x real time, one CPU thread), no stop,
  **no unknown system call** (1,066,339,047 system calls); the only "not modelled" notes are the three termios
  ioctls on `/dev/ttyAMA5` (TIOCGSOFTCAR, TIOCSSOFTCAR, TIOCSBRK) the game tries and ignores.
- 17,667 flips (58.9 a second of emulated time); `0x11` switch polls x47,117 (six boards at ~14/s each);
  sound 13,182,000 frames (298.9 s at 44100 Hz), 568,708 non-zero samples, peak 26,142, RMS 793 (real sound:
  boot chime, jingles - the attract clip is silent because its picture/audio is not decoded).
- **Still not met**: a video clip playing in the attract loop (the clip decode is the next work item); the
  gallery of the attract slides still ends at ~26 s of the game's clock with the screen black (HEVC clip).

### Phase 3 (started): switches, `--press` (measured 2026-12-25)

- `spike3_machine::set_switch(slot, input, closed)` closes a board's switch (input p: byte p/8, bit p%8, 1 = open;
  slot 0 is the CPU board's SPI channel 0). `spike3boot --press <slot>:<input>[@<seconds>[:<hold_ms>]]` scripts
  it on the emulated clock. Transformers' numbers (Kiki's `machine_profile.c` 0.87.0): Start Button 1:11, Left
  Coin 1:16, coin door interlock 0:23 (channel 0).
- **Transformers 1.00.0's coin press did not register**: `--press 1:16@24,1:11@27` closes and opens the inputs as
  scripted, but the LCD still shows CREDITS 0, and the WAV is silence. In 45 s of emulated time that build's
  node frames (0x41) carry only inner `f0`, `f1`, `f9`, `fa`, `fc`, `fe`, `ff` (and LED updates `0x86`); **no
  `0x11` switch poll was sent**. The netbridge summary's `41/00` count is every 0x41 frame (the frame counter
  keys them all under `cmd << 8`), not an inner command 0x00. Its board list was also the hard-coded one (see
  below).

### AC/DC Remastered 0.87.0: the boards, switches and sound (measured 2026-12-25, Windows x64)

Kiki has this exact version (`AC_DC_REMASTERED/0.87.0`), so its profile gives the cabinet's facts.

- **The title's boards (`spike3_titles.h`, from Kiki's nodebus slot tables and checked against the `.hex` files)**
  are now used instead of the hard-coded list: AC/DC Remastered 0.87.0 has six node boards - slot 1 the cabinet
  board (`pinnode`, LPC1112FHN33/101, chip id `0x042D502B`), slot 4 the QR reader (`node4`,
  LPC1124JBD48/303, `0x00140040`), slot 7 the backbox LED board (`ws2812node`, LPC1313, `0x2C40102B`) and slots
  8, 9, 10 the playfield boards (`pinnode`, LPC1313). **With the old Transformers list** AC/DC never got past
  node classification: the game only sent `0xfe`/`0xfa`/`0xf9`/`0xfc` probes (3,907 0x41 frames in 20 s) and
  never polled a switch. **With its own list** the enumeration completes: "slot 1 runs
  pinnode-LPC1112_101-1_43_0.hex, version 1.43.0", "slot 4 runs node4-LPC1124_303-1_43_0.hex", slot 7
  ws2812node, slots 8/9/10 pinnode-LPC1313 - the `.hex` header's family byte matches Kiki's per-slot versions
  (1, 3, 5, 1, 1, 1).
- **It draws**: the boot screen ("AC/DC REMASTERED PRE/LE", "U.S.A.", "V0.87.0", "ENGLISH - 0", the Stern
  logo), then the attract slides ("PLAYER 1 / 00", "REPLAY AT 20,000,000", "CREDITS 0/4", "1/1.00 3/2.00"),
  1920x1080, 50-57 flips a second of emulated time. **From about 26 s of the game's clock the LCD is black**:
  the attract loop's clip is HEVC and can't be decoded (`Failed to find a V4L2 device for H265`, `Failed setup
  for format drm_prime`, then `VP-ERR VideoFrame: invalid DRM frame dropped` in a stream) - phase 2's video work.
- **Its node traffic** now includes the switch poll: `0x11` x2500-3900 to every board (12 reply bytes wanted:
  the 8 input bytes, the 2-byte age word, checksum and status; the seed byte changes every poll and the reply is
  `rol(seed, i) ^ image[i]`), coils `0x40` (11 bytes), rules `0x41` (3-byte clear and the 48-byte rule: one rule
  during the boot driver test at ~24 s then its clear), `0x46` masks, LED updates `0x84/0x85/0x96/0x97/0xa6/0xaa/
  0xb4..0xb6`, `0xf2` x40 for the QR board, `0x11` x1250-3900. The boot "driver test" pulses every coil of slots
  1, 8, 9 and 10 once.
- **The switch reaches the game's own table** (Kiki's AC/DC anchors: switch array pointer `0x460d3b0`, record
  stride `0x30`, state at +0x28; channel idle `0x460d668`, stride `0xb0`): `--press 1:16` (Left Coin, `1-SW-16`,
  runtime sw_id 83) makes its state 0x00 and the channel-1 idle `ff ff fe`; `--press 1:11` (Start, sw_id 81)
  gives state 0x00 and idle `ff f7 ff`. The **left coin gives a credit**: the LCD shows "CREDITS 1/4" about 1.2 s
  after the press, and the coin sound plays. **Sound is real now** (`--wav`): the 45 s run wrote 1,936,000
  frames (43.9 s) with 742,764 non-zero samples, peak 26407; the boot chime (0-6 s), a jingle at 14-15 s and the
  coin/start sounds.
- **The cabinet's switches are derived by the game**: channel 1 (coins, START, Action, tilt, slam) is not read
  from slot 1's poll directly - the game snapshots the slot-1 `0x11` reply (`0x436b020` in Kiki's notes) and
  rebuilds channel 1 from that snapshot plus the CPU board's SPI (channel 0) byte 3, whose low three bits the
  bridge's `0x15` status is folded into (Action/Start/adjacent at derived bits 2/13/11). Our
  `set_switch(1, ...)` arrives through that snapshot (verified in the idle buffer above).
- **Balls and rest states**: the game reads 6 balls installed when the trough switches are closed (slot 8 inputs
  32-37, Trough 6..1, Kiki manual 15-20; `--press 8:32@0:900000,...`); they rest open in the model until the
  inventory's rest states close them (`--rest`, see below).
- **START didn't start a game yet**: (solved later - see below) with a credit on the board, `--press 1:11`
  reaches the game's switch table (sw_id 81 = 0) and a start-button sound plays, but no new coil rule, trough
  pulse or flipper rule follows (`41/41` stays at 6, `41/40` at 28-29).
- **After the video decoded, START still didn't land - until the credit was right** (re-checked, then solved):
  with "CREDITS 1/4" on the LCD, `--press 1:11` (800 ms, or 2.5 s) gave no new rule and no coil pulse; the
  game's mode flags (`0x886710` -> `0x0010`, Kiki's "ready-for-start") were set throughout. The LCD shows the
  red attract clip and slides 17-24 s, then **black** from 24 s until Service Minus + Service Select (`0:10`,
  `0:8`, the Guided Setup "Save & Exit" keys Kiki documents) are pressed - on first boot with no saved NVRAM
  the game opens Guided Setup (mode flags `0x0110` while the page is up: the event queue diag shows the
  transitions), and its Nuklear page is not drawn here: the screen is black waiting for Service Select.
  **The blocker was the coin's value**: the display is in quarter-units: one Left Coin press gives "CREDITS
  1/4" = one quarter of the $1.00 price (its slide reads "ADD CREDITS"); Kiki's Godzilla notes say the same
  ("a fresh `CREDITS 1/4` ... a quarter credit ... not zero-credit qualification", a game deducts 1.00).
  With **four coins** (Left Coin `1:16` at 22, 23, 24, 25 s, 800 ms each) and a Start (`1:11` at 28 s) after
  the Save & Exit: `mode_flags` goes `0x0110` -> `0x0010` -> **`0x0000`** (active gameplay) just after the
  Start; the outputs decode shows **Trough (8-DR-1, manual 1) fired 13-14 times at level 64** (the second run
  with the Captive opto also rest closed: 14), Left and Right
  Flipper (8-DR-5, 8-DR-0) rules armed, Left and Right Slingshot rules armed; the LCD frames from the game
  clock's 38 s show the in-game display: "BALL 1", the "BACK IN BLACK" mode start over the insert/radio
  playfield, "PLAYER 1 00", CREDITS 0. **The trough kept firing** because the ball never leaves trough switch
  8-SW-37 with static rest states.
- **Standalone serve** (`--serve` implies `--rest`). The scripted Start contact arms feedback so the boot
  driver test leaves the trough full. A Trough pulse opens Trough 1, pulses Trough Jam if present, shifts
  the remaining balls forward and closes Shooter Lane. Auto Plunger clears the lane. Times are estimates.
  No drain or manual plunge is simulated. Leave these switches out of the press script.
  Reproduce on AC/DC 0.87.0 with ANGLE, `--seconds 40 --serve --diag` and
  `--press 0:10@19:250,0:8@20:250,1:16@22:800,1:16@23:800,1:16@24:800,1:16@25:800,1:11@28:800`.
  Measured 2026-12-25 without patches, Trough fired twice (boot and serve) vs 17 with just `--rest`.
  Shooter Lane closed at 28.86 s. At 38 s the game read sw29 open, sw34 closed, sw35 open and sw36 closed.
- **The factory-config patches** (`spike3_patches.*`, `spike3boot --patch`): Kiki's Spike 3 runtime applies
  its profile's patch table before the guest runs, in the default "emulated valid" mode: the factory-config
  query's call sites return valid (`MOV W0,#1`; the real config is the board's SPI chip / factory key file,
  which an emulator lacks) and the video decoder's `get_format` BNE becomes a NOP. The tables now cover every
  Kiki profile whose `runtime_patches_verified` is set (16 profiles, 112 sites: AC/DC Remastered, Fallout LE/Pro,
  Pokemon LE/Pro, Star Wars LE, Walking Dead Remastered LE; Pokemon 0.83.0 and Transformers have no patch
  profile). The PinMAME Spike 3 start applies them automatically, as Kiki's runtime does, and logs the report;
  a site is applied only when its expected instruction word is there (measured 2026-12-26: AC/DC 0.87.0 and
  Pokemon LE 0.87.0 7 applied, 0 refused; an unknown Walking Dead build refused all 7). The game start above
  does not depend on them (credit was the whole cause); the game behaves the same without.
- **`spike3boot --diag`** prints AC/DC Remastered 0.87.0's start-readiness anchors from Kiki's
  `STARTUP_READINESS.md`: boot complete `0x45fd648`, node flags `0x4678af0` / state `0x4678b88` (they go
  `0x11`/`1` -> `0x10`/`2` at the node init's completion), the factory bitmap through `0x467bef0`
  (`04 00 ...`, bit 2 CHECKED), the mode flags, the event queue at `0x45fe6b0` (head/current/tail + entries,
  `0x1c8` bytes, id/flags/next/ticks at 0/2/0xe8/0xf0), the game's switch table (sw 81 Start goes 01 -> 00
  when pressed, sw 29 Trough 6 = 00 from `--rest`, sw 25 EOS = 00) and the derived channel-1 idle buffer
  (`0x460d668 + 0xb0`: `...ff7ff` while Start is closed).
- **The game's own device tables are found by structure** (`spike3_inventory.h/.cpp`,
  `spike3boot --devices`, CSV on stdout): the master table (AArch64 0x50-byte records, starting at its class-0
  "INVALID" record, which index 0 is) and the three per-class object arrays (lamp 0x28, driver 0x58, switch
  0x40 records: manual callout u16, master index u16). The method is Kiki's `build_inventory.py`'s: the master
  table's run of printable names; each class array as the record-aligned run that joins the most distinct class
  records on a physical board (group maps: switches 5/6/7/8/9/10 -> 0/1/8/9/10/11, lamps/drivers 1/3/5/6 ->
  1, 7..10 -> 8..11, plus Kiki's title-specific topper corrections: Pokemon LE 0.83.0+ lamp group 10 is the
  Magikarp topper bank at slot 12, Pokemon Pro groups 9/10 -> slots 12/13); banks without a board (the QR reader's 16 status "switches", group 2) stay in the array
  but not in the rows. **Measured 2026-12-25, against Kiki's builder on the same ELFs**: AC/DC Remastered
  0.87.0 — master 1089 records at `0x145b7e98`, switches 85 (`0x145b6540`), drivers 27 (`0x145ac5a8`), lamps 403
  (`0x145b2600`): all 403 lamps and 27 drivers identical (name, manual, node, pin), all 85 switches identical
  but for the cabinet callout's rendering (ours `1000+N`, Kiki's `C9`); Transformers 1.00.0 — master 977 at
  `0x10afe4f0`, 80 switches (`0x10afccd8`), 22 drivers (`0x10af3f60`), 299 lamps (`0x10af9dd8`): all 80/22/299
  identical. The finder also scans the program image to its data end (`spike3_linux::program_end()`, all
  PT_LOADs: `m_text_hi` had only the executable ones, which missed the tables), by page through the host
  pointer.
- **The coil outputs are decoded to the manual's numbers** (`spike3_outputs.*`): each inner 0x41 frame to a
  board with a coil command is decoded with the layout Kiki's protocol document gives for the 0x40
  CoilTrigger (long form `[cmd][driver][kick level][kick ms LE16][hold level][hold ms LE16][two trailing bytes]`,
  short form `[cmd][driver]`, 0x4D release) and the 0x41 CoilConfig/rule (a rule, or a clear when only its
  driver index came); the driver index is the board's DR number, which the inventory names. Measured
  2026-12-25 (20 s run with `--rest`): the boot driver test's pulses come out as Trough (8-DR-1, manual 1),
  Auto Plunger (8-DR-4, manual 2), Left Flipper (8-DR-5, manual 3), Right Flipper (8-DR-0, manual 4), Left
  Slingshot (8-DR-3, manual 5) and Right Slingshot (8-DR-2, manual 6), each fired once (the slingshots' rules
  then cleared), Shaker Motor (1-DR-0) among them. These 1 ms diagnostics are now excluded from the playable outputs. The 0x41 rule frames are decoded to their fields as Kiki's
  `configure_reflex_driver` reads the 47/48-byte form (`payload[1]` pulse level, `[2..3]` pulse ticks of a
  1 kHz node, `[4]` hold level, `[23]` the local reflex switch in the low six bits with `0x40` its closed
  polarity, `[26]` the end-of-stroke contact; a one-byte payload clears the rule): measured in the started
  game, Left Flipper (8-DR-5) rule sw 25 closed (8-SW-25, the button), pulse 255 for 40 ms, hold 30, EOS 16
  (8-SW-16); Right Flipper (8-DR-0) sw 24 closed, pulse 232, 40 ms, hold 30, EOS 31; Left/Right Slingshot
  (8-DR-3/-2) sw 30/29 closed, pulse 255, 64 ms, hold 0. **The rule's local reflex fires on the switch**:
  `spike3_machine::set_switch` tells the outputs when a switch changes, and a coil whose rule names that
  switch (and polarity) as its primary contact fires the rule's pulse and counts it (Kiki's
  `reflex_primary_active`; the EOS contact's reach is counted too). Measured in the started game:
  `--press 8:25` (8-SW-25, Left Flipper Button) gave Left Flipper (8-DR-5) fired (level 255, 40 ms),
  reflex fires 1; `--press 8:24` gave Right Flipper (8-DR-0) fired (level 232, 40 ms), reflex fires 1.
- **The lamp outputs are decoded to the manual's lamps too** (`spike3_outputs.*`): inner 0x80-0xBF
  SetLEDMultiple2 through the grammar of Kiki's `nodebus_lamp_command.c` (the pin nodes' LPC1313 parser: 96
  channels = 12 groups of 8, the 1.43 image's strict embedded-bank form): a single index, an explicit list
  (command bit 0x20, ended by the high bit), or grouped selectors (payload[0] bit 7: byte 1 the start/end
  group span; short spans take endpoint masks, long spans the selector bits); brightness `cmd & 3` (all 0, all
  255, per-channel, common) and timing `cmd & 0x1c` (per-channel, common, alternate bitmap, mixed); and 0xC0-0xCF
  the pin node's contiguous form (first channel LE16, common time, levels or time/level pairs). The selected
  channel is the board's LP number, which the inventory names. **Measured 2026-12-25** (16 s run, `--rest`):
  all 243 lamp commands parsed (0 refused by the grammar); 181 lamps driven, **17 on: Coin Enable=255 and the
  16 GI channels at 204** (Bottom/Top Left/Right GI, Lower PF Back/Front GI, Backpanel GI, Coin Door GI), the
  inserts off at that moment (Back In Black=0, the RGB "AC/DC" opto lamps, the song lamps, the flash lamps):
  the attract GI/coin-door lighting.
- **The rest states come from those tables** (`spike3boot --rest`): `spike3_machine::apply_rest_states()` closes
  the switches that rest closed by Kiki's `spike3_input.c` rule (`spike3_switch_closed_at_rest`): every flipper
  end-of-stroke ("EOS"), a "Captive" opto that is not a "Captive Target", and the trough's numbered ball
  positions ("Trough" with a digit, not "Trough Jam"). On AC/DC 0.87.0 that is 11 switches: Left/Right Flipper
  EOS (8-SW-16/31), Trough 6..1 (8-SW-32..37), Low PF Left/Right Flipper EOS (8-SW-15/14) and Low PF Captive
  Ball Opto (8-SW-13), all from the found inventory (the same node 8 inputs 32-37 that were scripted by hand
  before: measured with `--rest` the 24 s run carries on through the boot screen, the attract video and slides
  at 18-24 s, the black Guided Setup page from 25 s, as before).
  `set_switch_number(manual, closed)` closes a switch by its manual callout (Start Button 93, Left Coin 96,
  Trough 1 20, ...) for the PinMAME half later. The tables' name pointers are relocated by the dynamic linker:
  the inventory reads once the program has started (taken at 0.5 s, before the first switch poll). A run
  **without `--gl`** on AC/DC stops at 1.5 s in `src/ShaderProgram.cpp`: with no ANGLE every GL name is 0 and
  the game's own assert fires - not a fault of the tables.

### Kiki profile parity pass (2026-12-26)

- **Known executables**: the set table now carries the exact Kiki profile hashes for Pokemon LE 0.84.0,
  0.85.0 and 0.86.0 and Pokemon Pro 0.85.0 (Kiki profile headers and `protocol.md`); 12 of the 19 Kiki
  releases are verified. Still unverified from Kiki: Pokemon LE 0.81.0-0.83.0, Star Wars LE 0.85.0,
  Transformers MTMTE LE 0.86.0/0.87.0 and Walking Dead Remastered LE 0.91.0 (plus the unprofiled
  `swars_098h` until its executable hash is sent).
- **Boards per version** (`spike3_titles.*`): Kiki's populated node-bus slots; Star Wars LE 0.85.0 carries
  its populated topper boards at slots 10 (LPC1112), 12/14 (WS2812 LPC1313) and 13 (topper servo LPC1112);
  Pokemon LE 0.86.0+ uses the LPC1313 playfield boards even when the harness has no set-table large flag.
  Kiki's optional node-bus packages (Pokemon Magikarp topper, Star Wars 0.97.0 topper) stay off by default,
  as their profiles declare.
- **Rest and held drivers** (`spike3_profiles.*`): Pokemon LE and Pokemon Pro close manual 60 "Meowth Up"
  at rest in `apply_rest_states`; Pokemon LE's 8-DR-6 (Trap Door) and 9-DR-0 (Top Gate) long CoilTrigger fires
  latch at the fire level until the game's own 0x4D CoilStop (Kiki's `game_held_driver_addresses`) instead of
  auto-expiring. `spike3boot --rest` on Pokemon LE 0.87.0 now lists Meowth Up among the 11 rest switches, and
  the PinMAME start closes the profile's rest switch when it first finds the inventory.
- **Topper lamp banks** (`spike3_inventory.*`): Pokemon's special-topper matrix groups map to physical slot 12
  (LE 0.83.0+) or 12/13 (Pro). Measured on Pokemon LE 0.87.0: 82 switches / 22 drivers / 380 lamps with lamps
  by node 1:7, 8:70, 9:81, 12:222, matching Kiki's profile rows (previously the 222 topper lamps landed on
  node 11).
- **Firmware version echo** (`spike3_nodes.cpp`): `GetVersion` now walks the game's loaded firmware records
  through the profile's `machine_nodebus_profile_t` anchors (node record key1 at +0x60, LPC chip vtable key2,
  firmware list with +0x50 links) and reads the declared layout (IMAGE_HEADER with its bounded backwards magic
  search, or LEGACY simple/buffer-tail) before falling back to the `.hex` header and the profile's
  `firmware_v1/v2/v3/v0`. Measured on Pokemon LE 0.87.0: slots 1/4/8/... report 1.41.0 from the firmware
  record. QR readers on profiles with `qr_f9_identity_verified` return their firmware major/minor in the 0xF9
  page-0 identity bytes 4/5.
- **Fallout's second 800x480 display**: Fallout LE 0.80.0 and Fallout Pro 0.80.0/0.81.0 profiles' declared
  secondary display ("Playfield LCD", `fb_index` 1) is now modelled end to end: `spike3_drm` exposes a
  second CRTC (id 51) with connector A at 800x480 and its own encoder (41) / CRTC flip events; the GL layer
  has a second readback/PBO set and `on_secondary_frame`; `s3_lcd1` and `spike3.c` expose PinMAME display
  index 1 via a second CORE_VIDEO layout (`S3_WIDTH2` 800 x `S3_HEIGHT2` 480) on Fallout sets only. Measured
  with Fallout Pro 0.80.0 (`test_host.py`): `frames=5760 pictures=222 second_frames=2880 second_pictures=1`
  with 800x480 nonblack frames delivered, and `spike3boot --frames` saved 800x480 `lcd2_*.png` frames.
- **Profile patches**: all verified profile tables are in `spike3_patches_data.inc`; PinMAME's `s3_start`
  applies them automatically; `spike3boot --patch --version <ver>` applies the same table (an empty version
  works only for a folder with one profiled release, such as AC/DC). `--version` also selects version-specific
  boards, rest/hold facts and firmware-record anchors for the harness.
- **Validation**: `vpmu_rombuild_tests` 187 passed (VPMU_TEST_BIG=0); `spike3_key.py` passed; `test_host.py`
  passed for AC/DC Remastered 0.87.0 (frames 2880, pictures 422, saved 301299), Pokemon LE 0.87.0 (frames
  2880, pictures 432, saved 274520) and Fallout Pro 0.80.0 (frames 5760, pictures 222, second_frames 2880,
  second_pictures 1, saved 378997). `spike3boot --devices --patch --rest` also checked the AC/DC and Pokemon
  inventories (85/27/403 and 82/22/380); a separate DRM ioctl test checked the dual-screen resources,
  connectors, encoders, GETCRTC/SETCRTC, PAGE_FLIP events and single-screen rejection.

### Not yet ported from Kiki (the next gaps)

- Optional node-bus packages' identity/calibration/signing replies and topper WS2812 lamp grammar; the
  Magikarp topper's letter aggregation.
- The qualified LED/driver models: `0x72` SetLEDMask, `0x14` SetNumLEDsInput, `0x42` servo strobe, `0x45`
  CoilShiftData, `0x46` CoilSetMask, motor-pair `0x50` and the bridge's WS2812 light strips (`0x29`/`0x2a`/
  `0x2b`/`0x2c`/`0x2f`).
- QR reader `0xf2` subcommands and the local IC/connected-registration service.
- Full servo/motor mech models beyond Pokemon LE's custom servo outputs 65/66.

## Remaining work

- Confirm sustained audio timing, frame delivery and gameplay inside VPX with real table scripts.
- Verify every listed version, optional boards, motor outputs, lamp fades and addressable LEDs.
- Add app-based ROM import and repeatable tests for persistence and extended play.
- Diagnose the standalone Walking Dead Remastered LE 0.93.0 startup fault. The harness reads
  address 0x58 in a guest mutex call before 1 s. Shortening scheduler intervals alone did not fix it.
  The same extracted image passed the library test using the table-local images override.
