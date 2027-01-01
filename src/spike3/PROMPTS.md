# Stern Spike 3: prompts for the remaining phases

One prompt per phase of `ROADMAP.md`, to be pasted into a fresh session. Each is self-contained: it names what to
read first, what to build, how to check it and when to stop. Use them in order (phases 2 and 3 may run in
parallel after phase 1). Start every session with the **common preamble**, then the phase's prompt.

Before using them, put the working environment in place (`ROADMAP.md`, "Working environment"): the dynarmic
checkout, a build directory, and the extracted Transformers card. The owner gives the key by a file path; it is
never written into the repository, a log, a prompt or a commit message.

## Common preamble

```
You are continuing the Stern Spike 3 port in the VPMU repository, on the existing branch `spike3-support`
(do not create another branch; commit as you go, one logical commit per step, in the repository's style).

First read, in this order: src/spike3/ROADMAP.md, src/spike3/README.md, src/spike2/README.md (Spike 2 is the
model: Spike 3 must work "exactly like" it), then the source files the phase names.

Rules:
- Never commit the OTP key, a card image, an extracted card, or any game file. The key comes from a file path
  the owner gives; use it for that run only.
- The Kiki repositories (../kiki, ../kiki-vpx-plugin) are private and unlicensed. Read their documents and
  tools for FACTS (protocol, command numbers, layouts, where the firmware keeps its tables). Copy no code.
- Follow the repository's conventions: tabs, the BSD-3-Clause header, one responsibility per file, nothing of
  dynarmic outside spike3_cpu.cpp. Prefer finding things by the structure of the game's own tables over a
  per-version address.
- Verify on the real game (Transformers MTMTE LE 1.00.0, extracted at the path the owner gives) before moving
  on, and write what you measured, with its date, into src/spike3/README.md. Say what you could not verify.
- Spike 2 must not regress: after touching any shared file, build it and run an existing Spike 2 set.
- The shell's file edits are limited to about 6,000 characters each: write large files in several parts, and
  re-read a file after inserting into it.
- Do not push, tag or release. Do not claim a title is supported until the phase's acceptance check passes.
- Finish with: what changed, what was measured, what is still not done. Update ROADMAP.md's status section.
```

## Phase 1 prompt: graphics

```
Phase 1 of src/spike3/ROADMAP.md: make the LCD draw.

Today the Transformers game (/games/transformers_mtmte_le/game) runs under spike3boot, passes the netbridge
and power board checks, then stops with "failed to create GBM device": it links Mesa's libgbm, libEGL and
libGLESv2 from the card, which need a GPU driver. Provide them from the host instead, as Spike 2 does.

Read first: src/spike2/spike2_hle_gl.cpp (the model: ANGLE loaded at run time, guest pointers as host pointers,
direct textures, the per-thread binding, the readback through pixel buffers, the 60 Hz pacing), src/spike3/
spike3_hle.h/.cpp (stand_in, call::x/ptr/vf), src/spike3/spike3_drm.cpp, and for the facts of this game
../kiki/src/platforms/spike3/guest/headless/spike3_headless.c (what the game needs of GBM/EGL: bookkeeping-only
GBM objects, EGL_NATIVE_VISUAL_ID echoing XRGB8888, EGLImage and fence-sync extensions, the KMS page flip as the
present) and spike3_gl_guest.c.

Build src/spike3/spike3_hle_gl.cpp (and a header if it helps):
1. stand-in libgbm.so.1, libEGL.so.1, libGLESv2.so.2 exporting exactly the game's imports (16 gbm_*, 14 egl*,
   73 gl*; list them from the program's .dynsym) with 64-bit pointers; eglGetProcAddress for the extension
   entry points by name (eglCreateImageKHR, glEGLImageTargetTexture2DOES, eglCreateSyncKHR, eglClientWaitSyncKHR,
   glGetStringi, the GLES 3 calls). Try the card's own libdrm on the DRM model first; add a libdrm stand-in
   only if the DRM ioctls are not enough.
2. the present: drmModePageFlip is the frame. Read back what the flipped framebuffer shows, deliver the
   completion event on the DRM fd (32-byte drm_event_vblank) for drmHandleEvent, pace to 60 Hz.
3. GL strings and limits (GLES 3.1, the extension list the game's Config::initialize checks, GL_MAX_*).
4. a display_config like Spike 2's (on_frame, lcd_storage), and spike3boot options --gl <ANGLE dir>,
   --frames <dir>, --frame-ms.
Find the LCD's real size and orientation and whether a second CRTC is used by reading the game's behaviour, not
by assuming 1920x1080.

Accept when: spike3boot --gl writes PNGs of the real boot screen and then the attract or Guided Setup screen
(look at them), at 30 frames a second or better, with no "failed to create GBM device" and no unknown system
call; Spike 2 still draws. Commit, update the README's measured section.
```

## Phase 2 prompt: the other hardware libraries

```
Phase 2 of src/spike3/ROADMAP.md: sound, video clips, GPIO and the small libraries, so the game runs without a
stop. Requires phase 1 (the LCD draws).

For each library in the roadmap's phase 2 table, build a stand-in in the spike3_hle style (new files
src/spike3/spike3_hle_<area>.cpp): export what the program imports, log the first call of anything
unimplemented, check against the real game. Read src/spike2/spike2_hle_libs.cpp (ALSA at the card's pace, the
mixer model, symbol versions: the stand-in library builder must write ALSA_0.9 / ALSA_0.9.0rc4 version
definitions, so check spike3_hle::build_library handles versioned exports) and spike2_hle_gst.cpp,
spike2_video.*, spike2_h264.* for the decoder (Media Foundation or libavcodec by dlopen; nothing of FFmpeg is
linked).

Order: libasound (stereo S16 at 44.1 kHz, paced; the game's volume reaches the amplifier as I2C writes to the
TAS5711 at slave 0x1b, registers 0x07/0x08/0x09: map them to a host gain as Kiki's docs describe, in
../kiki/src/platforms/spike2-spike3/README.md "Speaker volume"); then libavcodec/libavformat/libavutil (the game
asks for h264_v4l2request / hevc_v4l2request and a DRM hardware device: remap to software h264/hevc and return
frames the way the game's scene player expects: read ../kiki/docs/platforms/spike2-spike3/protocol.md
"Godot ExternalTexture video upload chain" and "Pokemon LE video receive" for how frames are consumed); then
libgpiod, libglib's thread calls, libnl and libcurl (fail cleanly: no network), libgstreamer's two calls. The
card's own libc, libstdc++, libcrypto, libuuid and freetype run as they are. Decide what to do about the
fork/execve the game attempts for popen/system (xdg-user-dir, mkdir, rm -r): the simplest correct choice is to
fail them and let the game take the error, if it does.

Accept when: five minutes of emulated time with no unknown system call and no stop, sound reaching the host at
the right rate (add a --wav option to spike3boot and measure it), a video clip playing in the attract loop
(frames visible in --frames output), the log showing which stub calls remain. Commit, update the README.
```

## Phase 3 prompt: the boards

```
Phase 3 of src/spike3/ROADMAP.md: switches, coils, lamps and motors with the manual's numbers. Needs only
phase 1's stop-free boot to observe the game's traffic; it can run in parallel with phase 2.

Today spike3_machine (src/spike3/spike3_nodes.cpp) answers a node's identity and every switch open, and drops
every output command. Make the boards real, in the way src/spike2/spike2_devices.cpp does for Spike 2, and
share code with it where that is cleaner, with Spike 2's behaviour unchanged and tested.

Read first: src/spike2/README.md's "spike2_devices" section (tables found by structure, coil reflexes, LED
forms, motors, optional boards, the node bus), spike2_devices.h/.cpp (find_tables, load_device_table, node_bus_
frame, coil_reflex, led_update, switch handling), ../kiki/docs/platforms/spike2-spike3/protocol.md (the 0x41
frame, the switch poll 0x11 and its XOR, switch table layout, the master device table), ../kiki/tools/profilegen/
build_inventory.py (the structure of the master table and the per-class object arrays: reproduce its method in
C++ from the guest's memory; do not copy its code), and ../kiki/src/games/spike3/TRANSFORMERS_MTMTE_LE/0.87.0/
machine_profile.c for the expected inventory and the switch-buffer anchors.

Do, in order, committing each:
1. Find the boards, devices, switches, coils and LEDs by structure from the loaded game (master table, object
   arrays, board kinds, firmware families), replacing the hard-coded board list in spike3_boot.cpp. For
   Transformers expect 80 switches, 22 drivers, 157 lamps; list what you find and compare with the Kiki
   inventory (../kiki/tools/profilegen/build_inventory.py on the same game binary prints it).
2. Switch images per board for the 0x11 poll (active low, byte p/8 bit p%8, the rol(x,i) ^ image reply), rest
   states (troughs, EOS, optos closed or open as the table says), the cabinet channel 0 over SPI, the service
   request/poll model Spike 2 has; an API: set_switch(number, closed).
3. Coils: 0x40 pulse, 0x41 coil rules (47/48 bytes: flippers, pops, slings, the second power, the end-of-stroke
   switch, lockout), 0x4d, 0x46; a coil level function for the host; the GAME ON solenoid.
4. LEDs and lamps: 0x80-0xbf updates, 0xc0 run, 0x72 mask, RGB as three channels, fades; the WS2812 strips and
   backbox brightness/LCD backlight as bridge commands (0x29/0x2a/0x2b/0x2f, 0x21, 0x27).
5. Motors, steppers, magnets, the QR reader (slot 4, 0xf2 sub 0/5/6), optional boards.
6. spike3boot --devices <dir>: a CSV of switches, coils, motors and lamps with the manual's numbers.
Add unit tests for the frame arithmetic that need no game.

Accept when: the CSV for Transformers matches the Kiki inventory row for row; a scripted coin and START
(--press) start a game, the flippers' rules arm, the trough kicks a ball. Commit, update the README.
```

## Phase 4 prompt: PinMAME's half and the ROM set

```
Phase 4 of src/spike3/ROADMAP.md: make Spike 3 a PinMAME machine with a ROM set. Needs phases 1-3.

Mirror Spike 2 file for file. Read: src/wpc/spike2.c and spike2.h (machine drivers, CPU interface, the
switch/solenoid/lamp mapping, the LCD, sound, NVRAM, the ROM_START blocks, spike2_find_set, the devices CSV),
src/spike2/spike2_public.h, spike2_pinmame.cpp, spike2_set.*, scripts/spike2/make_romset.py, the registration in
src/cpuintrf.c/.h, src/wpc/driver.c, gen.h, src/libpinmame, CMakeLists.txt and cmake/spike2.cmake, and the app's
src/vpmu-app/rombuild (machines.cpp build_spike2, sets.*, sets_data.cpp, source.*, package.*, aes.*).

Do:
1. spike3_public.h + spike3_pinmame.cpp (the C contract), src/wpc/spike3.c/.h (HAS_SPIKE3), the registrations,
   PINMAME_SPIKE3 in the build (the VPMU build turns it on once it builds on every platform). NVRAM: the I2C
   EEPROMs and the files under /data as one block; a blank machine opens Guided Setup. Sound and the LCD to
   PinMAME's displays. spike3_lptest / viewer support so `vpmu_view <set>` runs Spike 3.
2. The set: scripts/spike3/make_romset.py (a stored zip: the game folder's files at the top level, the card's
   root files under root/, the ELF walk for the libraries, the --rom-block output for spike3.c's ROM_START),
   read on demand through spike2_set (share it) so the 1.8 GB image.bin and thousands of clips are mapped.
3. Building the set in the app: the card image is MBR + FAT + LUKS2 partitions holding ext4. Add an AES-XTS
   (aes-xts-plain64, sector 512, 16 MiB data offset) and a LUKS2 unlock (PBKDF2-HMAC-SHA256, anti-forensic merge
   with SHA-256 over 4000 stripes, digest check; facts in ../kiki/tools/spk-extract/docs/spike3/format.md; the
   native reader in scripts/spike3/spk-extract shows the order) to the app's reader, ask the user for the
   OTP key the way the Spooky updates' keys are asked (a window, --key-file, used for that build only, kept
   nowhere), and read ext4 through the existing reader. Add the sets' CRCs to sets_data.cpp.
4. Set names and the app's list: Transformers MTMTE LE 1.00.0 first.
Never put the key in a log or a file. Do not add a title to the README's supported list until phase 7.

Accept when: the app builds the Transformers set from the card image and its CRCs match; vpmu_view <set> runs it
(LCD window, sound, buttons), NVRAM survives a restart; Spike 2 and Chicago Gaming sets still build and run.
Commit, update the README.
```

## Phase 5 prompt: the plugin, the app and the installers

```
Phase 5 of src/spike3/ROADMAP.md: make a VPX table start Spike 3. Needs phase 4 (a set that runs).

Spike 2's chain: the game's driver file names its system script (src/vpx-plugin/SystemScript.cpp maps
"spike2.c" to "spike2"), the plugin holds scripts/spike2/spike2.vbs built in (src/vpx-plugin/CMakeLists.txt,
the foreach over the script names), a stub (src/vpx-plugin/stubs/spike2.vbs) serves tables that load the file
themselves, and the installers and the app list the script names. Read all of those, plus scripts/spike2/
spike2.vbs, installer/README.md, installer/unix/install.sh and test-install.sh, installer/windows/VPMU.iss and
Test-Setup.ps1, src/vpmu-app/vpx.cpp (script_names), and .github/workflows/vpmu.yml.

Do, committing each: scripts/spike3/spike3.vbs (from spike2.vbs, keeping what is common, with Spike 3's numbering
and displays); the SystemScript mapping for "spike3.c"; stubs/spike3.vbs; the plugin's CMake script list; every
place the installers, the workflow and the app list the two script names (add the third, and test that an
existing install upgrades without losing a file the user had before); vpmu_view and the harness keys and window
for Spike 3; the README's "Making a table" with a Spike 3 section (LoadVPMALT, the game name, the numbers from
--devices). Do not edit a table that is not yours.

Accept when: a table naming the Transformers set starts in VPX on Windows, shows the LCD through ScoreView or
Nixie, plays sound, takes the keys, keeps NVRAM; the installers build and their tests pass; a Spike 2 table and
a Chicago Gaming table are unchanged. Report what you could not run (Linux, macOS).
```

## Phase 6 prompt: every release

```
Phase 6 of src/spike3/ROADMAP.md: make every current Spike 3 release run, not only Transformers 1.00.0.
Needs phases 1-4 for the first release; use the loop below for each further one.

Ask the owner for the next card image and key path (the list is in the roadmap: Pokemon, Star Wars, The Walking
Dead Remastered, Transformers, Fallout, AC/DC Remastered, and every later release). For each release:
1. Extract it (`spk_extract IMAGE extractall <root> --kiki --key <file>`), never committing anything of it.
2. Record its identity into src/spike3/RELEASES.md: netbridge version and CRC (spike3_machine::netbridge_crc
   must reproduce the CRC the game checks: look at "netbridge image okay" / "CRC mismatch" in a run), power
   board version and image hash, node firmware family and versions, display size(s), board list, edition.
3. Run it under spike3boot and the harness. Fix by structure, never by pasting an address from another version:
   the chip table, node record and firmware list, the master device table and object arrays (phase 3's finder),
   the switch buffers. Compare its inventory with the Kiki profile's for that title
   (../kiki/src/games/spike3/<TITLE>/<version>/machine_profile.c) and explain every difference.
4. Note the differences you meet (a netbridge that answers 0x20 and 0x30 separately, a changed 0x18 image
   check, a different GetVersion size, a topper or cabinet-light board, a second display, a QR reader, an
   image-header layout change) in RELEASES.md and in src/spike3/README.md.
5. Build its set in the app, add its CRCs, and its name to the lists; do not add it to the README's supported
   table until phase 7's checks pass for it.
One release per commit. A release you could not run is listed as not run.

Accept when: every release in RELEASES.md boots to attract and takes a credit and START from the harness, and its
set builds in the app with matching CRCs. Say plainly which releases you have not seen.
```

## Phase 7 prompt: verification and release

```
Phase 7 of src/spike3/ROADMAP.md: prove it and prepare the release. Needs phases 1-6 for the titles being
released.

Do: (1) CI: make .github/workflows/vpmu.yml build Spike 3 on Windows x64, Linux x64, Linux ARM64 and macOS, and
fix what fails (the A64 backend on an AArch64 host, 16 KiB host pages in spike3_memory, ANGLE/EGL on each, the
H.264 decoders by dlopen). (2) Tests: a small test target with no card needed: netbridge framing and every
reply, the node cipher round trip, the LUKS2 unlock against a synthetic volume, the .hex header version reader,
the switch-poll arithmetic. (3) Real-game checks for each title, written down: attract, credit, START, a ball,
flippers, a mode, the service menu, Guided Setup, a restart that keeps settings, 30 minutes without a stop,
VPX's pause. Report what you did not do. (4) Performance: speed against real time with the LCD and video,
sound without gaps, CPU use; add translate-ahead as Spike 2 has if it helps. (5) Docs: the README's supported
table (only titles that passed 3), Making a ROM set (with the key prompt), Making a table, Building;
src/spike3/README.md rewritten into the shape of src/spike2/README.md; THIRD_PARTY_NOTICES; installer/README.md;
the licence section. Credit the Kiki project's documentation and any finder of a fact, as Spike 2's README does.
(6) A release note in the repository's commit style, and a version bump.

Do not push, tag or publish: stop and tell the owner what is ready. Accept when the CI builds are green for the
platforms you could run, the tests pass, and the docs match what was measured.
```
