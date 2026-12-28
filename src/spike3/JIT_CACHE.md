# Persistent JIT block cache: design sketch

The current `.jit` file is a **translate-ahead list with optional restored IR**. Its base section stores,
per translated block:

- its dynarmic location descriptor (guest PC plus the translation mode bits, e.g. FPCR/CPSR),
- the guest code length and a checksum of the descriptor and guest bytes.

An appended section (magic `S3IRBLOB`) stores each block's optimized dynarmic IR, checksummed per
record. On the next run Spike 3 calls `set_blocks()`, validates the guest code checksum in `warm()`,
and uses `PrecompileIR()` to deserialize and emit the saved IR without decoding/optimizing the guest
again. Blocks without a valid IR record fall back to `Precompile()`. Older list-only `.jit` files
still work. The first run still emits every block on demand and serializes its IR.

Deserializing and re-emitting IR still runs x64 emission, so a full **compiled-host-code cache**
remains a later step.

## What is already in place

- A64 (Spike 3) and A32 (Spike 2) x64 backends expose a compile hook, `Precompile()`,
  `DescriptorFormat()`, `TranslationSpace()`, cache-clear/range-invalidation counts and translation
  timing (`ObserveTranslations`).
- `spike3_cpu` records `{descriptor, guest length, checksum}` per translated block, loads/saves the
  list, and spaces `Precompile()` passes with guest-time deadlines.
- `spike3_pinmame`/`spike3.c` persist that list as `<nvram>/<set>.jit`. The file is emptied while a
  loaded list is translated ahead, rewritten when the passes settle or at stop, and left alone when
  translate-ahead is disabled.
- Guest code changes are already detected by the per-block checksum and by range invalidation from
  `mprotect`/`munmap`/`cacheflush`.

## Main obstacles to saving emitted code

Emitted dynarmic blocks are not position-independent or self-contained:

1. **Host absolute addresses.** Blocks contain constants for the page-table base, fastmem pointers,
   `UserCallbacks` vtable/devirtualized functions (`AddTicks`, `GetTicksRemaining`, memory/exception
   callbacks), CP15/TPIDR/CNTVCT accessors and other process-specific host pointers. ASLR, a different
   build, or a different `UserConfig` changes them.
2. **Code-cache addresses and cross-block links.** Dynarmic patches direct jumps between translated
   blocks, RSB hints, fast-dispatch entries and cache-invalidation sites. A saved block may contain
   absolute jumps to other saved blocks, and the emitter's internal maps must know where blocks live
   after import.
3. **Build/configuration sensitivity.** Backend version, descriptor layout, optimization flags,
   `define_unpredictable_behaviour`, `wall_clock_cntpct`, CPU feature set (AVX/SSE/etc.) and compiler
   ABI can change emitted code even when guest bytes and descriptors are unchanged.
4. **Trust and corruption.** The cache file is guest-visible only on the host NVRAM path, but it is
   still an executable payload. Every section and record needs strict bounds checks and strong
   checksums; an invalid/mismatched cache must fall back silently to normal translation.

## Proposed file format

Keep the existing `.jit` list as the always-safe fallback and add an optional
`<nvram>/<set>.jitc` compiled-code cache.

```
header:
  magic "S3JITC\0\0"
  format version
  dynarmic backend/descriptor format
  host arch/OS + CPU feature mask
  optimization/config hash (A64/A32 UserConfig flags)
  emitter/codegen ABI version
  guest image fingerprint (set/executable hash)
  record count, total bytes, header checksum

record (one per block):
  descriptor (u64)
  guest code length + guest code checksum (same key as .jit)
  emitted code length + compressed payload
  relocation table:
    code offset, kind (abs64 const / call target / patch site / fastmem site),
    target id (host symbol or another block descriptor)
  patch/invalidation metadata:
    block range info, dependency/terminal hints, original unpatched bytes at patch sites
  record checksum (e.g. SHA-256)
```

Writes go to a temporary file beside the final path and are renamed atomically on stop/settle. The
loader validates magic/version/fingerprints/checksums before touching executable memory. A header
mismatch (new dynarmic build, changed host CPU, different guest executable) discards the cache and
falls back to `.jit` plus demand translation.

## Implementation path

1. **Measure first.** Use `ObserveTranslations` to split translation time into decode/IR,
   optimization and emit. If emit dominates, the compiled-code cache is worth its complexity; if
   decode/IR dominates, an IR cache is simpler.
2. **IR-cache prototype (safer intermediate).** Serialize optimized dynarmic IR per block keyed by
   descriptor + guest checksum + backend format. On load, validate and emit IR with the current
   process's host addresses and config. No relocation table is needed, but codegen still runs.
3. **Compiled-code export/import in dynarmic.** Add x64 backend hooks to record relocation sites and
   terminal patch sites during `Emit()`, then an import path that copies code into the current
   `BlockOfCode` and registers it in the emitter's block map. Re-link saved blocks lazily as normal
   runtime patching does; never reuse a block whose guest checksum/invalidation range changed.
4. **Cache policy.** Enable only when a build/host fingerprint matches; cap size (e.g. 64–256 MB),
   evict by LRU/least-recently-used blocks or trim to N blocks, and keep `.jit` as the fallback. The
   cache is advisory: a read failure, write failure, checksum mismatch or relocation failure must
   behave exactly like a cold start.
5. **Validation.** Unit-test export/import of a synthetic block (including a branch to a second
   block), stale-code rejection, wrong-CPU/config rejection, corrupt-record rejection and a full
   game run with the cache forced on/off, comparing frames/audio and measuring warm/translate/emit
   times and startup wall time.
