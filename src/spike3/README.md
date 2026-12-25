# Stern Spike 3

Stern's third SPIKE platform (Pokemon, Star Wars, The Walking Dead Remastered, Transformers, Fallout, AC/DC
Remastered ...). The game is a Godot program: a dynamically linked **AArch64** Linux executable for a
Raspberry Pi CM4 class board. Like Spike 2 (`src/spike2/README.md`) it runs under dynarmic with Linux emulated
at the system-call level, and the node boards, the netbridge, the LCD and the sound are modelled around it.

**Status: bring-up. Nothing is playable in VPX yet, and no Spike 3 game is in the supported list.** What works
and what does not is below; do not read this directory as "Spike 3 support" until the last section is done.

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
  the inner bytes through a per-slot XOR stream. Answered so far: GetVersion (`0xfe`, the version read from the
  title's own `.hex` image header), the switch poll (`0x11`, every switch open), status, probes and key fetches
  (checked blocks of zeros), traffic control (`0xf0`). A board the title does not have times out as the bridge
  does (unread bytes 0x55, status bit 2).
- **`/dev/spidev4.0`**: the cabinet's own inputs (channel 0), at rest.
- **`/dev/i2c-10`**: the 32 KiB EEPROMs at 0x50 and 0x57, the amplifier's registers.
- **`/dev/dri/card1`**: KMS (`spike3_drm`), 1920x1080: dumb buffers, one CRTC, two connected HDMI connectors,
  `PAGE_FLIP` with its completion events at 60 Hz.

## Measured with Transformers MTMTE LE 1.00.0 (`spike3boot`, Windows x64)

The card's partitions are LUKS2 volumes; the set was extracted with Kiki's `spike_extract_win.py` and the
owner's OTP key (never stored in this repository).

- The program loads through Stern's own dynamic linker and libraries and runs at about 12x real time with no drawing.
- Past the netbridge's identity checks (`netbridge image okay, CRC32=0x9b708f9f`), the power distribution
  board's (`power dist. runtime image matches, not written`, `detected Spike 3 power distribution board`).

### Phase 1: the LCD (measured 2026-12-25, Windows x64, ANGLE from an Electron build's `libEGL.dll`/`libGLESv2.dll`)

`spike3boot --root <card> --game /games/transformers_mtmte_le/game --gl <ANGLE dir> --frames <dir> --frame-ms N`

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
  be the attract video's, which needs the video part below.

### Phase 3 (started): switches, `--press` (measured 2026-12-25)

- `spike3_machine::set_switch(slot, input, closed)` closes a board's switch (input p: byte p/8, bit p%8, 1 = open;
  slot 0 is the CPU board's SPI channel 0). `spike3boot --press <slot>:<input>[@<seconds>[:<hold_ms>]]` scripts
  it on the emulated clock. Transformers' numbers (Kiki's `machine_profile.c` 0.87.0): Start Button 1:11, Left
  Coin 1:16, coin door interlock 0:23 (channel 0).
- **The coin press did not register**: `--press 1:16@24,1:11@27` closes and opens the inputs as scripted, but the
  LCD still shows CREDITS 0 at 35 s and 45 s, and the WAV is silence (so sound is still unverified in a started
  game - the user's note is right that attract has none).
- **Why**: in 45 s of emulated time the game's node frames (0x41) carry only inner `f0`, `f1`, `f9`, `fa`, `fc`,
  `fe`, `ff` (and LED updates `0x86`); **no `0x11` switch poll was sent**, so the 1.00.0 build's switch read is
  not the command the model answers (the 1.44.0 pin firmware family or this title's tables use another). The
  netbridge summary's `41/00` count is every 0x41 frame (the frame counter keys them all under `cmd << 8`), not an
  inner command 0x00. Finding the switch read path is the next step (phase 3).

## Not done (what stops a game here, in order)

2. **Sound's remaining parts, video, GPIO and the small libraries.** libasound, volume and `--wav` are in
   (above); libavcodec/libavformat/libavutil (the clips: `spike2_h264` underneath), libgpiod, libglib's threads,
   libnl, libcurl, GStreamer's two calls and the fork/execve (popen/system) are not.

The earlier list (kept for reference):

The full plan is in [ROADMAP.md](ROADMAP.md) (seven phases, each with its acceptance check), and
[PROMPTS.md](PROMPTS.md) has a self-contained prompt for each phase. The list below is the short form.

1. ~~The graphics libraries~~ - done, see "Phase 1" above (live speed is not).
2. **Sound** (`libasound`, 18 functions), **video** (the game decodes H.264/HEVC through libavcodec 59:
   25 functions, which VPMU would provide on top of its own decoder, `spike2_h264`), GPIO (`libgpiod`, 8),
   and the small ones (libglib's 7, uuid's 7, libnl's 29, curl's 9, GStreamer's 2).
3. **The machine's outputs and inputs**: the node boards' coil, lamp and switch commands decoded to the
   manual's numbers, from the title's own tables (`build_inventory.py` of the Kiki project reproduces them
   from the program for Transformers: 80 switches, 22 drivers, 157 lamps); the coil rules; the cabinet's
   switches.
4. **PinMAME's half** (`src/wpc/spike3.c`, the library's C contract), the ROM set (`make_romset`, the app's ROM
   builder with the sets' CRCs, which needs the `.sdcard-secure.raw` image read through LUKS2), the plugin's
   system script, and the supported-list entries.
5. **Every release.** A game's identity (netbridge and power board versions, node firmware, the chip table's
   place in the program, the switch table's anchors) is per version, found by structure as Spike 2's are; none of
   it is done beyond Transformers' 1.00.0 start.
