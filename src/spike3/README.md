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
- **`/dev/dri/card1`**: KMS dumb buffers (`spike3_drm`), 1920x1080.

## Measured with Transformers MTMTE LE 1.00.0 (`spike3boot`, Windows x64)

The card's partitions are LUKS2 volumes; the set was extracted with Kiki's `spike_extract_win.py` and the
owner's OTP key (never stored in this repository).

- The program loads through Stern's own dynamic linker and libraries and runs at about 12x real time.
- Past the netbridge's identity checks (`netbridge image okay, CRC32=0x9b708f9f`), the power distribution
  board's (`power dist. runtime image matches, not written`, `detected Spike 3 power distribution board`).
- It opens `/dev/dri/card1`, reads one CRTC, connector and encoder, and then calls `gbm_create_device`.

## Not done (what stops a game here, in order)

The full plan is in [ROADMAP.md](ROADMAP.md) (seven phases, each with its acceptance check), and
[PROMPTS.md](PROMPTS.md) has a self-contained prompt for each phase. The list below is the short form.

1. **The graphics libraries.** The game's own libgbm/libEGL/libGLESv2 are Mesa's and need a GPU driver the
   emulated machine does not have (`failed to create GBM device`). They have to be provided by the host as
   stand-in libraries, as Spike 2's are (`spike2_hle_gl.cpp`: 64-bit pointers, the GBM/KMS present path through
   `drmModePageFlip` rather than `eglSwapBuffers`, ANGLE underneath). 73 GL functions and 14 EGL functions, 16 GBM and 13 libdrm.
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
