#!/usr/bin/env python3
"""
Extractor for Stern SPIKE-2 and SPIKE-3 SD card images.

No root, no loop mounts. Parses MBR, FAT and ext2/4 directly. Spike 2
cards are plaintext and need nothing extra. Spike 3 cards LUKS2-encrypt their
Linux partitions; decrypting them needs the `cryptography` package and the LUKS
keyfile, which must be named explicitly with --key FILE
(never auto-discovered). The tool auto-detects which platform an image is.

  # Extract the single tree Kiki uses (rootfs + game data at /games, with the
  # mutable namespaces /data /connectivity /tmp /var/tmp made real + writable):
  python3 spike_extract.py IMAGE extractall <destdir> --kiki [--key KEY]
                           [--raw-cache IMAGE.raw] [--image-member NAME]

  python3 spike_extract.py IMAGE extractall <destdir> [--key KEY]  # all partitions
  python3 spike_extract.py IMAGE parts
  python3 spike_extract.py IMAGE ls     <part#> [/path]
  python3 spike_extract.py IMAGE tree   <part#> [/path]
  python3 spike_extract.py IMAGE cat    <part#> /path > out
  python3 spike_extract.py IMAGE dump   <part#> [/path] <destdir>
  python3 spike_extract.py IMAGE sidx   [file.sidx]   # default: read it from the image
  python3 spike_extract.py IMAGE verify [n]           # size + md5 + hmac-sha1 check
  python3 spike_extract.py IMAGE imgbin [image.bin] [--strings]   # image.bin section map

  python3 spike_extract.py inspect-root <dir> [--json]     # read-only root check
  python3 spike_extract.py inspect-sysroot <dir> --platform PLATFORM
                           --guest-abi ABI [--interpreter PATH] [--json]
  python3 spike_extract.py inspect-library <dir> [--json]  # scan for roots
  python3 spike_extract.py plan-import IMAGE DEST [--raw-cache IMAGE.raw]
                           [--image-member NAME] [--key KEY] [--json]
  python3 spike_extract.py relink <root> --from OLDPATH  # repair a moved tree's
                           # Windows junctions (no-op on POSIX)

  python3 spike_extract.py PKG.spk spk-list           # list a .spk update package
  python3 spike_extract.py PKG.spk spk-extract <dir>  # unpack a .spk update package

See docs/spike{2,3}/format.md for the on-disk layouts and SIDX/SPKS structures.
"""
import base64, contextlib, hashlib, hmac, json, os, posixpath, shutil, stat, struct, sys, tempfile, zipfile


_COPY_CHUNK = 16 * 1024 * 1024
_PROGRESS_STEP = 4 * 1024 * 1024 * 1024


ROOT_INSPECTION_SCHEMA = 'kiki-root-inspection/v2'
SYSROOT_INSPECTION_SCHEMA = 'kiki-sysroot-inspection/v1'
LIBRARY_INSPECTION_SCHEMA = 'kiki-library-inspection/v2'
IMPORT_PLAN_SCHEMA = 'kiki-import-plan/v1'


def _take_value_option(argv, name):
    """Remove one `name VALUE` option and return (value, remaining argv)."""
    value = None
    remaining = []
    i = 0
    while i < len(argv):
        if argv[i] == name:
            if value is not None:
                sys.exit('%s may be passed only once' % name)
            if i + 1 == len(argv):
                sys.exit('%s needs a file' % name)
            value = argv[i + 1]
            i += 2
        else:
            remaining.append(argv[i])
            i += 1
    return value, remaining


def _decompress_raw(zf, member, target):
    """Decompress one disk-image zip member in a single sequential pass."""
    total = zf.getinfo(member).file_size
    print('decompressing %s -> %s (%.1f GB, one-time)' %
          (member, target, total / 1e9), file=sys.stderr, flush=True)
    written = 0
    mark = _PROGRESS_STEP
    with zf.open(member) as src, open(target, 'wb') as dst:
        sparse = os.name != 'nt'
        if os.name == 'nt':
            # Stern's large logical card images contain long all-zero regions.
            # Mark the cache sparse before seeking over those regions so a 64 GB
            # image does not consume 64 GB of physical NTFS storage.
            import ctypes
            import msvcrt
            returned = ctypes.c_ulong()
            sparse = bool(ctypes.windll.kernel32.DeviceIoControl(
                ctypes.c_void_p(msvcrt.get_osfhandle(dst.fileno())), 0x000900C4,
                None, 0, None, 0, ctypes.byref(returned), None))
        while True:
            chunk = src.read(_COPY_CHUNK)
            if not chunk:
                break
            if sparse and chunk.count(0) == len(chunk):
                dst.seek(len(chunk), os.SEEK_CUR)
            else:
                dst.write(chunk)
            written += len(chunk)
            if written >= mark:
                print('  %.0f / %.0f GB' % (written / 1e9, total / 1e9),
                      file=sys.stderr, flush=True)
                mark += _PROGRESS_STEP
        dst.truncate(written)
    if written != total:
        raise ValueError('short zip extraction: expected %d bytes, wrote %d' %
                         (total, written))


def _raw_cache_identity(zf, member):
    """Return stable zip metadata binding a cache to one disk-image member."""
    info = zf.getinfo(member)
    return {
        'schema': 1,
        'member': member,
        'size': info.file_size,
        'crc32': '%08x' % info.CRC,
    }


def _raw_cache_matches(target, manifest, identity):
    if not os.path.isfile(target) or os.path.getsize(target) != identity['size']:
        return False
    try:
        with open(manifest, 'r', encoding='utf-8') as stream:
            return json.load(stream) == identity
    except (OSError, ValueError, TypeError):
        return False


def _write_raw_cache_manifest(manifest, identity):
    partial = manifest + '.partial'
    try:
        with open(partial, 'w', encoding='utf-8', newline='\n') as stream:
            json.dump(identity, stream, sort_keys=True)
            stream.write('\n')
        os.replace(partial, manifest)
    finally:
        try:
            os.remove(partial)
        except OSError:
            pass


def _disk_image_members(zf):
    """Return eligible .raw/.iso members, ignoring macOS resource forks."""
    members = []
    for name in zf.namelist():
        normalized = name.replace('\\', '/')
        parts = normalized.split('/')
        if '__MACOSX' in parts or parts[-1].startswith('._'):
            continue
        if normalized.lower().endswith(('.raw', '.iso')):
            members.append(name)
    return members


def _temporary_raw_parent(argv):
    """Use an extractall destination's volume for an un-cached raw image."""
    if len(argv) < 4 or argv[2] != 'extractall':
        return None
    destination = None
    i = 3
    while i < len(argv):
        if argv[i] == '--key':
            i += 2
        elif argv[i].startswith('--'):
            i += 1
        else:
            destination = argv[i]
            break
    if destination is None:
        return None
    candidate = os.path.dirname(os.path.abspath(destination))
    while candidate and not os.path.isdir(candidate):
        parent = os.path.dirname(candidate)
        if parent == candidate:
            return None
        candidate = parent
    return candidate or None


@contextlib.contextmanager
def raw_image_path(path, raw_cache=None, image_member=None, temp_dir=None):
    """Yield a seekable path from a disk image or a Stern image archive.

    Ext traversal seeks backwards frequently, so a compressed member must be
    expanded once instead of being read through ZipExtFile. `raw_cache` keeps
    that large expansion for later runs; otherwise a temporary file is removed
    when the command exits.
    """
    if not path.lower().endswith('.zip'):
        if raw_cache:
            sys.exit('--raw-cache is only valid with a zip input')
        if image_member:
            sys.exit('--image-member is only valid with a zip input')
        yield path
        return

    temp_path = None
    with zipfile.ZipFile(path) as zf:
        members = _disk_image_members(zf)
        if image_member:
            if image_member not in members:
                raise ValueError(
                    'requested disk image %r is not an eligible member of %s; found %r' %
                    (image_member, path, members))
            if members.count(image_member) != 1:
                raise ValueError(
                    'requested disk image %r occurs more than once in %s' %
                    (image_member, path))
            member = image_member
        elif len(members) == 1:
            member = members[0]
        elif not members:
            raise ValueError('%s contains no .raw or .iso disk image' % path)
        else:
            raise ValueError(
                '%s contains multiple disk images %r; select one with --image-member' %
                (path, members))
        identity = _raw_cache_identity(zf, member)
        if raw_cache:
            target = os.path.abspath(raw_cache)
            manifest = target + '.spike-extract.json'
            parent = os.path.dirname(target)
            if parent:
                os.makedirs(parent, exist_ok=True)
        else:
            fd, target = tempfile.mkstemp(
                prefix='spike-extract-', suffix='.raw', dir=temp_dir)
            os.close(fd)
            temp_path = target
            manifest = None
        if manifest is not None and _raw_cache_matches(target, manifest, identity):
            print('reusing decompressed image: %s' % target,
                  file=sys.stderr, flush=True)
        else:
            partial = target + '.partial'
            try:
                _decompress_raw(zf, member, partial)
                if manifest is not None:
                    try:
                        os.remove(manifest)
                    except FileNotFoundError:
                        pass
                os.replace(partial, target)
                if manifest is not None:
                    _write_raw_cache_manifest(manifest, identity)
            except BaseException:
                if temp_path is not None:
                    try:
                        os.remove(temp_path)
                    except OSError as cleanup_error:
                        print('warning: could not remove temporary image %s: %s' %
                              (temp_path, cleanup_error), file=sys.stderr,
                              flush=True)
                raise
            finally:
                try:
                    os.remove(partial)
                except OSError:
                    pass
        try:
            yield target
        finally:
            if temp_path is not None:
                active_error = sys.exc_info()[0] is not None
                try:
                    os.remove(temp_path)
                except FileNotFoundError:
                    pass
                except OSError as cleanup_error:
                    if not active_error:
                        raise
                    print('warning: could not remove temporary image %s: %s' %
                          (temp_path, cleanup_error), file=sys.stderr,
                          flush=True)


# ---------------------------------------------------------------- readers + LUKS2
#
# Spike 2 cards are plaintext MBR/FAT/ext and read straight off the image.
# Spike 3 cards LUKS2-encrypt each Linux partition (aes-xts-plain64), so those
# have to be decrypted on the fly. Everything below the reader interface is
# shared: Ext/Fat read through an object exposing `pread(pos, n)`, which is
# either a plain FileReader (Spike 2) or a Luks2Reader that decrypts the
# covering sectors (Spike 3). The whole chain — PBKDF2 keyslot unlock, LUKS1
# anti-forensic merge, and aes-xts-plain64 segment decryption — is validated
# against real cards (see docs/spike3/format.md).

class FileReader:
    """pread over a plain file (absolute byte offsets in the image)."""

    def __init__(self, path):
        self.f = open(path, 'rb')

    def pread(self, pos, n):
        self.f.seek(pos)
        return self.f.read(n)

    def close(self):
        self.f.close()


_AES = None


def _aes_xts():
    """Lazily import the AES-XTS backend, with a clear message if it is missing.

    Only Spike 3 (LUKS2) images need this; Spike 2 extraction stays dependency-free.
    """
    global _AES
    if _AES is None:
        try:
            from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
            from cryptography.hazmat.backends import default_backend
            _AES = (Cipher, algorithms, modes, default_backend())
        except ImportError:
            sys.exit("error: Spike 3 (LUKS2) images need the 'cryptography' package.\n"
                     "  pip install cryptography   (or: apt install python3-cryptography)")
    return _AES


def _xts_decrypt(key, sector0, data, sector_size=512):
    """Decrypt aes-xts-plain64 `data` starting at logical sector `sector0`.

    dm-crypt re-tweaks every `sector_size` bytes; the plain64 IV is the 64-bit
    little-endian sector number, zero-padded to the 16-byte XTS tweak. `data`
    must be a whole number of sectors. A 32-byte key selects AES-128-XTS, 64-byte
    AES-256-XTS (the cryptography library infers this from the key length).
    """
    Cipher, algorithms, modes, backend = _aes_xts()
    out = bytearray(len(data))
    for i in range(0, len(data), sector_size):
        tweak = struct.pack('<Q', sector0 + i // sector_size) + b'\x00' * 8
        dec = Cipher(algorithms.AES(key), modes.XTS(tweak), backend).decryptor()
        out[i:i + sector_size] = dec.update(data[i:i + sector_size]) + dec.finalize()
    return bytes(out)


def _plan_spike3_crypto(report):
    """Fail import planning before archive expansion when AES-XTS is unavailable."""
    try:
        _aes_xts()
    except SystemExit as error:
        _plan_prerequisite(
            report, 'spike3_cryptography', 'blocked',
            str(error.code or 'The Spike 3 AES-XTS backend is unavailable.'))
        return False
    _plan_prerequisite(
        report, 'spike3_cryptography', 'satisfied',
        'The Spike 3 AES-XTS cryptography backend is available.')
    return True


def _af_merge(data, keysize, stripes, hashname):
    """LUKS1 anti-forensic merge: fold `stripes` blocks back into one key.

    Each round XORs the running value with the next stripe and diffuses it with
    a counter-prefixed hash. Matches cryptated's AF_merge (used unchanged by
    LUKS2 keyslots).
    """
    def diffuse(src, size):
        h = hashlib.new(hashname)
        dsz = h.digest_size
        out = bytearray()
        full, rem = divmod(size, dsz)
        for i in range(full):
            out += hashlib.new(hashname, struct.pack('>I', i) + src[i * dsz:(i + 1) * dsz]).digest()
        if rem:
            out += hashlib.new(hashname, struct.pack('>I', full) + src[full * dsz:full * dsz + rem]).digest()[:rem]
        return bytes(out)

    d = bytearray(keysize)
    for i in range(stripes - 1):
        blk = bytes(a ^ b for a, b in zip(d, data[i * keysize:(i + 1) * keysize]))
        d = bytearray(diffuse(blk, keysize))
    return bytes(a ^ b for a, b in zip(d, data[(stripes - 1) * keysize:stripes * keysize]))


def is_luks2(reader, part_off):
    """True if a LUKS2 header sits at `part_off` (magic 'LUKS\\xba\\xbe', version 2)."""
    h = reader.pread(part_off, 8)
    return h[:6] == b'LUKS\xba\xbe' and struct.unpack('>H', h[6:8])[0] == 2


def luks2_unlock(reader, part_off, keyfile):
    """Unlock a LUKS2 partition with `keyfile` bytes.

    Returns (segment_absolute_offset, master_key, sector_size) or None if no
    keyslot accepts the key. Tries every keyslot and verifies the recovered
    master key against the digest before trusting it.
    """
    binhdr = reader.pread(part_off, 4096)
    hdr_size = struct.unpack('>Q', binhdr[8:16])[0]
    meta = json.loads(reader.pread(part_off + 4096, hdr_size - 4096).split(b'\x00', 1)[0])
    seg = meta['segments']['0']
    seg_off = part_off + int(seg['offset'])
    sector_size = int(seg.get('sector_size', 512))
    digest = meta['digests']['0']
    want = base64.b64decode(digest['digest'])

    for ks in meta['keyslots'].values():
        if ks.get('type') != 'luks2':
            continue
        keysize = ks['key_size']
        stripes = ks['af']['stripes']
        kdf = ks['kdf']
        area_key = hashlib.pbkdf2_hmac(kdf['hash'], keyfile,
                                       base64.b64decode(kdf['salt']), kdf['iterations'], keysize)
        af_len = keysize * stripes
        padded = af_len + ((512 - af_len % 512) % 512)
        area = reader.pread(part_off + int(ks['area']['offset']), padded)
        af_pt = _xts_decrypt(area_key, 0, area)[:af_len]
        cand = _af_merge(af_pt, keysize, stripes, ks['af']['hash'])
        check = hashlib.pbkdf2_hmac(digest['hash'], cand,
                                    base64.b64decode(digest['salt']), digest['iterations'], len(want))
        if check == want:
            return seg_off, cand, sector_size
    return None


class Luks2Reader:
    """pread over the decrypted data segment of a LUKS2 partition.

    Presents plaintext offset 0 == the first byte of the segment, so an Ext can
    be built with off=0 on top of it. Decrypts only the sectors each read
    touches, so extracting a few GB out of a 35 GB partition never decrypts the
    whole thing.
    """

    def __init__(self, base, seg_off, master_key, sector_size=512):
        self.base, self.seg, self.key, self.ss = base, seg_off, master_key, sector_size

    def close(self):
        self.base.close()

    def pread(self, pos, n):
        s0 = pos // self.ss
        s1 = (pos + n + self.ss - 1) // self.ss
        ct = self.base.pread(self.seg + s0 * self.ss, (s1 - s0) * self.ss)
        pt = _xts_decrypt(self.key, s0, ct, self.ss)
        o = pos - s0 * self.ss
        return pt[o:o + n]


# ---------------------------------------------------------------- partitions

# MBR partition-type bytes that hold a FAT filesystem. Spike 1's boot partition
# is FAT12 (0x01); Spike 2/3 use FAT32 (0x0b/0x0c). The rest round out the family
# so odd cards still read: 0x04 FAT16<32M, 0x06 FAT16B, 0x0e FAT16-LBA.
FAT_TYPES = (0x01, 0x04, 0x06, 0x0B, 0x0C, 0x0E)


def partitions(path):
    """Return [(num, type, start_lba, sectors)] including logical (EBR chain)."""
    f = open(path, 'rb')

    def table(lba):
        f.seek(lba * 512)
        mbr = f.read(512)
        out = []
        for i in range(4):
            e = mbr[446 + 16 * i:462 + 16 * i]
            if e[4]:
                out.append((e[4],) + struct.unpack('<II', e[8:16]))
        return out

    res, ext = [], None
    for n, (t, s, c) in enumerate(table(0), 1):
        res.append((n, t, s, c))
        if t in (0x05, 0x0F, 0x85):
            ext = s
    if ext is not None:
        cur, num = 0, 5
        while True:
            nxt = None
            for t, s, c in table(ext + cur):
                if t in (0x05, 0x0F, 0x85):
                    nxt = s
                else:
                    res.append((num, t, ext + cur + s, c))
                    num += 1
            if nxt is None:
                break
            cur = nxt
    f.close()
    return res


# ---------------------------------------------------------------- ext2/3/4

class Ext:
    """Read-only ext2/3/4: extent trees, indirect blocks, symlinks, 64-bit."""

    def __init__(self, src, off):
        # `src` is either an image path (plaintext Spike 2) or any object with a
        # pread(pos, n) method (e.g. a Luks2Reader for a decrypted Spike 3 part).
        self.reader = src if hasattr(src, 'pread') else FileReader(src)
        self.off = off
        try:
            sb = self._pread(off + 1024, 1024)
            if sb[56:58] != b'\x53\xef':
                raise ValueError('not an ext filesystem at offset %d' % off)
            self.bs = 1024 << struct.unpack('<I', sb[24:28])[0]
            self.ipg = struct.unpack('<I', sb[40:44])[0]
            self.isize = struct.unpack('<H', sb[88:90])[0] or 128
            self.first_block = struct.unpack('<I', sb[20:24])[0]
            incompat = struct.unpack('<I', sb[96:100])[0]
            self.dsize = (
                struct.unpack('<H', sb[254:256])[0]
                if incompat & 0x80 else 32) or 32
            self.label = sb[120:136].split(b'\0')[0].decode(
                'ascii', 'replace')
            self.uuid = sb[104:120].hex()
            self.total = struct.unpack('<I', sb[4:8])[0] * self.bs
        except BaseException:
            try:
                self.close()
            except Exception as error:
                print('warning: could not close image reader: %s' % error,
                      file=sys.stderr, flush=True)
            raise

    def _pread(self, pos, n):
        return self.reader.pread(pos, n)

    def close(self):
        close = getattr(self.reader, 'close', None)
        if close is not None:
            close()

    def _block(self, n, count=1):
        return self._pread(self.off + n * self.bs, self.bs * count)

    def _stream(self, pblock, count, limit, chunk_blocks=2048):
        """Yield (offset_within_extent, bytes) in bounded pieces, capped at `limit`."""
        pos = 0
        span = min(count * self.bs, limit)
        while pos < span:
            n = min(chunk_blocks * self.bs, span - pos)
            yield pos, self._pread(self.off + pblock * self.bs + pos, n)
            pos += n

    def _inode(self, ino):
        g, idx = divmod(ino - 1, self.ipg)
        gd = self._pread(self.off + (self.first_block + 1) * self.bs + g * self.dsize, self.dsize)
        itab = struct.unpack('<I', gd[8:12])[0]
        if self.dsize >= 44:
            itab |= struct.unpack('<I', gd[40:44])[0] << 32
        return self._pread(self.off + itab * self.bs + idx * self.isize, self.isize)

    def _extents(self, node, out):
        magic, entries, _, depth, _ = struct.unpack('<HHHHI', node[:12])
        if magic != 0xF30A:
            return False
        for k in range(entries):
            e = node[12 + 12 * k:24 + 12 * k]
            if depth == 0:
                lo, ln, hi, plo = struct.unpack('<IHHI', e)
                # ee_len > 32768 means an uninitialized (preallocated) extent of
                # ee_len - 32768 blocks, which must read back as zeros. A length of
                # exactly 32768 is a normal, fully-initialized max-size extent.
                init = ln <= 32768
                out.append((lo, (hi << 32) | plo, ln if init else ln - 32768, init))
            else:
                lo, plo, phi, _ = struct.unpack('<IIHH', e)
                self._extents(self._block((phi << 32) | plo), out)
        return True

    def _blocklist(self, node):
        """[(logical_block, physical_block, count, initialized)] for this inode."""
        out = []
        if struct.unpack('<I', node[32:36])[0] & 0x80000:      # EXT4_EXTENTS_FL
            self._extents(node[40:100], out)
        else:
            ptrs = struct.unpack('<15I', node[40:100])
            blocks = list(ptrs[:12])

            def ind(b, lvl):
                if not b:
                    return
                for v in struct.unpack('<%dI' % (self.bs // 4), self._block(b)):
                    if lvl == 1:
                        blocks.append(v)
                    else:
                        ind(v, lvl - 1)
            ind(ptrs[12], 1)
            ind(ptrs[13], 2)
            ind(ptrs[14], 3)
            out = [(i, b, 1, True) for i, b in enumerate(blocks) if b]
        return sorted(out)

    def stat(self, ino):
        node = self._inode(ino)
        mode = struct.unpack('<H', node[:2])[0]
        size = struct.unpack('<I', node[4:8])[0] | (struct.unpack('<I', node[108:112])[0] << 32)
        return mode, size

    def readlink(self, ino):
        node = self._inode(ino)
        _, size = self.stat(ino)
        if size < 60:                                          # fast symlink, inline
            return node[40:40 + size].decode('utf-8', 'replace')
        return self.read(ino).decode('utf-8', 'replace')

    def read(self, ino, out=None):
        """Return bytes, or stream into file object `out` (constant memory)."""
        node = self._inode(ino)
        _, size = self.stat(ino)
        blocks = self._blocklist(node)
        if out is None:
            buf = bytearray(size)
            for lb, pb, ln, init in blocks:
                pos = lb * self.bs
                if pos >= size or not init:                    # unwritten -> stays zero
                    continue
                for o, chunk in self._stream(pb, ln, size - pos):
                    buf[pos + o:pos + o + len(chunk)] = chunk
            return bytes(buf)
        written = 0
        for lb, pb, ln, init in blocks:
            pos = lb * self.bs
            if pos >= size:
                continue
            if pos > written:                                  # sparse hole
                out.write(b'\0' * (pos - written))
                written = pos
            if not init:
                n = min(ln * self.bs, size - pos)
                out.write(b'\0' * n)
                written += n
                continue
            for _, chunk in self._stream(pb, ln, size - pos):
                out.write(chunk)
                written += len(chunk)
        if written < size:
            out.write(b'\0' * (size - written))
        return size

    def md5(self, ino):
        """Streaming MD5 of a file's contents (constant memory)."""
        node = self._inode(ino)
        _, size = self.stat(ino)
        h, written = hashlib.md5(), 0
        for lb, pb, ln, init in self._blocklist(node):
            pos = lb * self.bs
            if pos >= size:
                continue
            if pos > written:
                h.update(b'\0' * (pos - written))
                written = pos
            if not init:
                n = min(ln * self.bs, size - pos)
                h.update(b'\0' * n)
                written += n
                continue
            for _, chunk in self._stream(pb, ln, size - pos):
                h.update(chunk)
                written += len(chunk)
        if written < size:
            h.update(b'\0' * (size - written))
        return h.hexdigest()

    def read_head(self, ino, n):
        """Read just the first n bytes of a file (cheap for huge files)."""
        node = self._inode(ino)
        n = min(n, self.stat(ino)[1])
        buf = bytearray(n)
        for lb, pb, ln, init in self._blocklist(node):
            pos = lb * self.bs
            if pos >= n or not init:
                continue
            for o, chunk in self._stream(pb, ln, n - pos):
                buf[pos + o:pos + o + len(chunk)] = chunk
        return bytes(buf)

    def readdir(self, ino):
        raw, p, out = self.read(ino), 0, []
        while p + 8 <= len(raw):
            child, reclen, namelen, ftype = struct.unpack('<IHBB', raw[p:p + 8])
            if reclen < 8:
                break
            name = raw[p + 8:p + 8 + namelen].decode('utf-8', 'replace')
            if child and name not in ('.', '..'):
                out.append((name, child, ftype))
            p += reclen
        return sorted(out)

    def resolve(self, path):
        ino = 2
        for part in [x for x in path.split('/') if x]:
            for name, child, _ in self.readdir(ino):
                if name == part:
                    ino = child
                    break
            else:
                raise FileNotFoundError(path)
        return ino


# ---------------------------------------------------------------- FAT12/16/32

class Fat:
    def __init__(self, path, off):
        self.f, self.off = open(path, 'rb'), off
        b = self._pread(off, 512)
        self.bps = struct.unpack('<H', b[11:13])[0]
        self.spc = b[13]
        self.res = struct.unpack('<H', b[14:16])[0]
        self.nfat = b[16]
        self.rootent = struct.unpack('<H', b[17:19])[0]
        total = struct.unpack('<H', b[19:21])[0] or struct.unpack('<I', b[32:36])[0]
        self.spf = struct.unpack('<H', b[22:24])[0] or struct.unpack('<I', b[36:40])[0]
        self.rootdir_sectors = (self.rootent * 32 + self.bps - 1) // self.bps
        self.data_start = self.res + self.nfat * self.spf + self.rootdir_sectors
        clusters = (total - self.data_start) // self.spc
        self.bits = 12 if clusters < 4085 else (16 if clusters < 65525 else 32)
        self.root_cluster = struct.unpack('<I', b[44:48])[0] if self.bits == 32 else 0
        self.fat = self._pread(off + self.res * self.bps, self.spf * self.bps)

    def close(self):
        self.f.close()

    def _pread(self, pos, n):
        self.f.seek(pos)
        return self.f.read(n)

    def _next(self, c):
        if self.bits == 12:
            i = c + c // 2
            v = struct.unpack('<H', self.fat[i:i + 2])[0]
            v = (v >> 4) if c & 1 else (v & 0xFFF)
            return None if v >= 0xFF8 else v
        if self.bits == 16:
            v = struct.unpack('<H', self.fat[c * 2:c * 2 + 2])[0]
            return None if v >= 0xFFF8 else v
        v = struct.unpack('<I', self.fat[c * 4:c * 4 + 4])[0] & 0x0FFFFFFF
        return None if v >= 0x0FFFFFF8 else v

    def _chain(self, c):
        while c and c >= 2:
            yield c
            c = self._next(c)

    def _read_cluster(self, c):
        lba = self.data_start + (c - 2) * self.spc
        return self._pread(self.off + lba * self.bps, self.spc * self.bps)

    def _dirdata(self, cluster):
        if cluster == 0 and self.bits != 32:
            lba = self.res + self.nfat * self.spf
            return self._pread(self.off + lba * self.bps, self.rootdir_sectors * self.bps)
        return b''.join(self._read_cluster(c) for c in self._chain(cluster))

    def readdir(self, cluster=None):
        raw = self._dirdata(self.root_cluster if cluster is None else cluster)
        out, lfn = [], []
        for i in range(0, len(raw), 32):
            e = raw[i:i + 32]
            if not e or e[0] == 0:
                break
            if e[0] == 0xE5:
                lfn = []
                continue
            if e[11] == 0x0F:                                  # long-filename part
                lfn.insert(0, (e[1:11] + e[14:26] + e[28:32]).decode('utf-16-le', 'ignore'))
                continue
            if lfn:
                name = ''.join(lfn).split('\0')[0]
            else:
                name = e[:8].decode('ascii', 'replace').rstrip()
                if e[8:11].strip():
                    name += '.' + e[8:11].decode('ascii', 'replace').rstrip()
            lfn = []
            if name in ('.', '..') or e[11] & 0x08:            # skip volume label
                continue
            first = (struct.unpack('<H', e[20:22])[0] << 16) | struct.unpack('<H', e[26:28])[0]
            out.append((name, first, struct.unpack('<I', e[28:32])[0], bool(e[11] & 0x10)))
        return sorted(out)

    def read(self, cluster, size, out=None):
        got, chunks = 0, []
        for c in self._chain(cluster):
            d = self._read_cluster(c)[:size - got]
            got += len(d)
            (chunks.append(d) if out is None else out.write(d))
            if got >= size:
                break
        if got != size:
            raise EOFError('FAT cluster chain ended before the declared file size')
        return b''.join(chunks) if out is None else got


# ---------------------------------------------------------------- SIDX index

# HMAC-SHA1 key Stern uses to authenticate every file in a package.
HMAC_KEY = bytes.fromhex('8e1f5543c2f54a11673a282a2f87c006')

PKG_TYPE = {1: 'SPIKE1', 2: 'GAME', 3: 'SPIKE2'}


def sidx(data, base=0):
    """Parse a SIDX index (standalone .sidx, or one embedded in a .spk).

    Returns (header dict, [record dicts]). Handles both the 32-bit (FINF) and
    64-bit (FI64/SZ64) variants by dispatching on the chunk tags rather than on
    the 0xFFFFFFFF length sentinel, so it works on indexes lifted out of an
    image as well as ones still inside a package.
    """
    p = base
    assert data[p:p + 4] == b'SIDX', 'not a SIDX index'
    length = struct.unpack('<I', data[p + 4:p + 8])[0]
    p += 8
    if length == 0xFFFFFFFF:                                   # 64-bit length follows
        length = struct.unpack('<Q', data[p:p + 8])[0]
        p += 8
    sdat = p + length + 8

    name = data[p:p + 32]
    p += 32
    major, minor, patch, ptype = data[p:p + 4]
    p += 4
    p += 4                                                     # reserved
    count = struct.unpack('<I', data[p:p + 4])[0]
    p += 8                                                     # count + reserved

    hdr = {
        # The last 4 bytes of the 32-byte name field hold a short game code on the
        # images seen so far ("\0ZIL" for godzilla_le); tools that read the whole
        # field as one string will show it glued onto the name.
        'name': name[:28].split(b'\0')[0].decode('ascii', 'replace'),
        'code': name[28:32],
        'version': '%d.%d.%d' % (major, minor, patch),
        'pkg_type': PKG_TYPE.get(ptype, 'UNKNOWN(%d)' % ptype),
        'count': count, 'total_size': None, 'sdat_offset': sdat,
    }

    strs, recs = b'', []
    while p + 8 <= len(data):
        tag, ln = data[p:p + 4], struct.unpack('<I', data[p + 4:p + 8])[0]
        body = data[p + 8:p + 8 + ln]
        if tag == b'SZ64':
            hdr['total_size'] = struct.unpack('<Q', body)[0]
        elif tag == b'STRS':
            strs = body
        elif tag in (b'FI64', b'FINF'):
            if tag == b'FI64':
                no, size, off, _ = struct.unpack('<QQQQ', body[:32])
                q = 32
            else:
                no, size, off, _ = struct.unpack('<IIII', body[:16])
                q = 16
            perm, uid = struct.unpack('<HH', body[q:q + 4])
            recs.append({
                'path': strs[no:strs.index(b'\0', no)].decode(),
                'size': size, 'offset': off, 'perm': perm, 'uid': uid,
                'hmac_sha1': body[q + 5:q + 25].hex(),
                'md5': body[q + 25:q + 41].hex(),
            })
        elif tag == b'FEND':
            break
        p += 8 + ln
    return hdr, recs


# ------------------------------------------------------- extracted-root check

def _root_issue(code, message, path=None, severity='error'):
    issue = {'code': code, 'severity': severity, 'message': message}
    if path:
        issue['path'] = path
    return issue


def _read_elf_identity(stream):
    """Return the guest ABI facts needed to classify one open title file."""
    stream.seek(0)
    header = stream.read(64)
    if len(header) < 52 or header[:4] != b'\x7fELF':
        raise ValueError('game executable is not an ELF file')
    elf_class = header[4]
    byte_order = header[5]
    if elf_class not in (1, 2) or byte_order != 1:
        raise ValueError('game executable has an unsupported ELF format')

    machine = struct.unpack_from('<H', header, 18)[0]
    if elf_class == 1:
        phoff = struct.unpack_from('<I', header, 28)[0]
        phentsize = struct.unpack_from('<H', header, 42)[0]
        phnum = struct.unpack_from('<H', header, 44)[0]
    else:
        if len(header) < 64:
            raise ValueError('game executable has a truncated ELF64 header')
        phoff = struct.unpack_from('<Q', header, 32)[0]
        phentsize = struct.unpack_from('<H', header, 54)[0]
        phnum = struct.unpack_from('<H', header, 56)[0]

    minimum_entry_size = 32 if elf_class == 1 else 56
    if phnum > 4096 or (phnum and not minimum_entry_size <= phentsize <= 4096):
        raise ValueError('game executable has invalid program headers')
    file_size = os.fstat(stream.fileno()).st_size
    if phnum and (phoff > file_size or
                  phnum * phentsize > file_size - phoff):
        raise ValueError('game executable has truncated program headers')

    interpreter = None
    for index in range(phnum):
        stream.seek(phoff + index * phentsize)
        entry = stream.read(phentsize)
        if len(entry) != phentsize:
            raise ValueError('game executable has truncated program headers')
        if struct.unpack_from('<I', entry, 0)[0] != 3:       # PT_INTERP
            continue
        if elf_class == 1:
            offset = struct.unpack_from('<I', entry, 4)[0]
            size = struct.unpack_from('<I', entry, 16)[0]
        else:
            if phentsize < 40:
                raise ValueError('game executable has an invalid ELF64 interpreter header')
            offset = struct.unpack_from('<Q', entry, 8)[0]
            size = struct.unpack_from('<Q', entry, 32)[0]
        if size == 0 or size > 4096:
            raise ValueError('game executable has an invalid interpreter path')
        stream.seek(offset)
        encoded = stream.read(size)
        if len(encoded) != size:
            raise ValueError('game executable has a truncated interpreter path')
        interpreter = encoded.split(b'\0', 1)[0].decode('utf-8', 'strict')
        break

    if elf_class == 1 and machine == 40:
        if not interpreter:
            raise ValueError('Spike 1 static ARM games are not supported')
        identity = {
            'platform': 'spike2',
            'guest_abi': 'armhf',
        }
        if interpreter:
            identity['interpreter'] = interpreter
        return identity
    if elf_class == 2 and machine == 183:
        identity = {
            'platform': 'spike3',
            'guest_abi': 'aarch64',
        }
        if interpreter:
            identity['interpreter'] = interpreter
        return identity
    raise ValueError('game executable is not a supported ARM or AArch64 title')


def _stat_identity(value):
    return (value.st_dev, value.st_ino, value.st_size, value.st_mtime_ns)


def _hash_open_file(stream):
    digest = hashlib.sha256()
    stream.seek(0)
    while True:
        chunk = stream.read(1024 * 1024)
        if not chunk:
            return digest.hexdigest()
        digest.update(chunk)


def _guest_loader_matches_abi(path, guest_abi):
    expected = {
        'armhf': (1, 40),
        'aarch64': (2, 183),
    }.get(guest_abi)
    if expected is None:
        return False
    try:
        with open(path, 'rb') as stream:
            header = stream.read(20)
    except OSError:
        return False
    if (len(header) < 20 or header[:4] != b'\x7fELF' or
            header[5] != 1):
        return False
    return (header[4], struct.unpack_from('<H', header, 18)[0]) == expected


def _hashes_open_file(stream):
    sha256 = hashlib.sha256()
    md5 = hashlib.md5()
    authenticated = hmac.new(HMAC_KEY, digestmod=hashlib.sha1)
    stream.seek(0)
    size = 0
    while True:
        chunk = stream.read(1024 * 1024)
        if not chunk:
            return {
                'size': size,
                'sha256': sha256.hexdigest(),
                'md5': md5.hexdigest(),
                'hmac_sha1': authenticated.hexdigest(),
            }
        size += len(chunk)
        sha256.update(chunk)
        md5.update(chunk)
        authenticated.update(chunk)


def _stable_file_bytes(path, maximum_size=64 << 20):
    """Read one bounded file and reject replacement or mutation during the read."""
    path_before = os.stat(path)
    with open(path, 'rb') as stream:
        opened_before = os.fstat(stream.fileno())
        data = stream.read(maximum_size + 1)
        opened_after = os.fstat(stream.fileno())
    path_after = os.stat(path)
    identities = {
        _stat_identity(path_before),
        _stat_identity(opened_before),
        _stat_identity(opened_after),
        _stat_identity(path_after),
    }
    if len(identities) != 1:
        raise ValueError('file changed while it was being inspected')
    if len(data) > maximum_size:
        raise ValueError('file exceeds the inspection size limit')
    return data


def _stable_file_sha256(path):
    """Hash one path and reject replacement or mutation during the read."""
    path_before = os.stat(path)
    with open(path, 'rb') as stream:
        opened_before = os.fstat(stream.fileno())
        digest = _hash_open_file(stream)
        opened_after = os.fstat(stream.fileno())
    path_after = os.stat(path)
    identities = {
        _stat_identity(path_before),
        _stat_identity(opened_before),
        _stat_identity(opened_after),
        _stat_identity(path_after),
    }
    if len(identities) != 1:
        raise ValueError('file changed while it was being inspected')
    return digest


def _inspect_game_executable(path):
    """Classify and hash the same stable game executable."""
    path_before = os.stat(path)
    with open(path, 'rb') as stream:
        opened_before = os.fstat(stream.fileno())
        identity = _read_elf_identity(stream)
        digests = _hashes_open_file(stream)
        opened_after = os.fstat(stream.fileno())
    path_after = os.stat(path)
    identities = {
        _stat_identity(path_before),
        _stat_identity(opened_before),
        _stat_identity(opened_after),
        _stat_identity(path_after),
    }
    if len(identities) != 1:
        raise ValueError('game executable changed while it was being inspected')
    identity['game_sha256'] = digests['sha256']
    identity['_game_size'] = digests['size']
    identity['_game_md5'] = digests['md5']
    identity['_game_hmac_sha1'] = digests['hmac_sha1']
    return identity


def _versions_match(filename_version, package_version):
    try:
        filename = [int(part) for part in filename_version.split('.')]
        package = [int(part) for part in package_version.split('.')]
    except ValueError:
        return False
    if not filename or len(filename) > 3 or len(package) != 3:
        return False
    return filename + [0] * (3 - len(filename)) == package


def _relative(root, path):
    return os.path.relpath(path, root).replace(os.sep, '/')


def _inside_root(root, path):
    """True when the resolved path stays below the selected extracted root."""
    try:
        resolved_root = os.path.normcase(os.path.realpath(root))
        resolved_path = os.path.normcase(os.path.realpath(path))
        return os.path.commonpath((resolved_root, resolved_path)) == resolved_root
    except (OSError, ValueError):
        return False


def _game_candidates(root):
    games = os.path.join(root, 'games')
    if not os.path.isdir(games) or not _inside_root(root, games):
        return [], []
    candidates = []
    escapes = []
    flat_game = os.path.join(games, 'game')
    if os.path.isfile(flat_game):
        if _inside_root(root, flat_game):
            candidates.append((None, flat_game))
        else:
            escapes.append(_relative(root, flat_game))
    for name in sorted(os.listdir(games)):
        if name in ('data', 'lost+found', 'spk'):
            continue
        candidate = os.path.join(games, name)
        game = os.path.join(candidate, 'game')
        if ((os.path.isdir(candidate) or os.path.isfile(game)) and
                (not _inside_root(root, candidate) or not _inside_root(root, game))):
            escapes.append(_relative(root, game))
            continue
        if os.path.isdir(candidate) and os.path.isfile(game):
            candidates.append((name, game))
    return candidates, escapes


def _collapse_duplicate_flat_game(candidates):
    """Treat the cabinet alias and its named title target as one executable."""
    if len(candidates) != 2:
        return candidates
    flat = [candidate for candidate in candidates if candidate[0] is None]
    named = [candidate for candidate in candidates if candidate[0] is not None]
    if len(flat) != 1 or len(named) != 1:
        return candidates
    try:
        # Stern roots link /games/game into /games/<title>. The Windows
        # extractor must materialize file links as copies, so samefile() alone
        # cannot recognize the alias. Prefer the named path in either case:
        # the launch contract uses it to preserve the title working directory
        # when argv[0] drives relative asset lookup (the runtime derives guest
        # argv[0] from the selected game path — kiki_runtime_derive_game_paths
        # in src/api/kiki_runtime_game_path.c; the rule dates to the retired
        # QEMU tree's run_game.sh, now in the archived reference tree (not included)).
        if (os.path.samefile(flat[0][1], named[0][1]) or
                (os.path.getsize(flat[0][1]) ==
                 os.path.getsize(named[0][1]) and
                 _stable_file_sha256(flat[0][1]) ==
                 _stable_file_sha256(named[0][1]))):
            return named
    except (OSError, ValueError):
        pass
    return candidates


def _recognize_wrapped_root(root):
    """Identify old extraction shapes without treating either as launchable."""
    try:
        children = sorted(os.listdir(root))
    except OSError:
        return None

    nested = []
    for name in children:
        candidate = os.path.join(root, name)
        if (_inside_root(root, candidate) and
                os.path.isdir(os.path.join(candidate, 'games')) and
                os.path.isdir(os.path.join(candidate, 'etc', 'init.d'))):
            nested.append(candidate)
    if len(nested) == 1:
        return {
            'kind': 'nested',
            'candidate_root': os.path.realpath(nested[0]),
            'issue': _root_issue(
                'nested_root',
                'The extracted root is nested one directory below the selected folder.',
                _relative(root, nested[0])),
        }

    rootfs = os.path.join(root, 'rootfs')
    if (_inside_root(root, rootfs) and
            os.path.isdir(os.path.join(rootfs, 'etc', 'init.d'))):
        game_halves = []
        for name in children:
            candidate = os.path.join(root, name)
            if (candidate == rootfs or not _inside_root(root, candidate) or
                    not os.path.isdir(candidate)):
                continue
            for title in sorted(os.listdir(candidate)):
                if os.path.isfile(os.path.join(candidate, title, 'game')):
                    game_halves.append(candidate)
                    break
        if len(game_halves) == 1:
            return {
                'kind': 'split',
                'candidate_root': None,
                'issue': _root_issue(
                    'split_extraction',
                    'The root filesystem and game partition were extracted separately.',
                    _relative(root, game_halves[0])),
            }
    return None


def _inspect_kiki_root(path):
    root = os.path.realpath(os.path.abspath(path))
    report = {
        'schema': ROOT_INSPECTION_SCHEMA,
        'path': root,
        'kind': 'merged',
        'layout_status': 'incomplete',
        'identity': {},
        'runtime': {},
        'issues': [],
    }
    issues = report['issues']
    if not os.path.isdir(root):
        report['kind'] = 'unrecognized'
        report['layout_status'] = 'unrecognized'
        issues.append(_root_issue('not_a_directory', 'The selected path is not a directory.'))
        return report

    required_directories = ('games', 'data', 'etc/init.d', 'games/spk/index')
    for relative in required_directories:
        required = os.path.join(root, *relative.split('/'))
        if os.path.isdir(required) and not _inside_root(root, required):
            issues.append(_root_issue(
                'path_escapes_root',
                'The extracted root path %s resolves outside the selected root.' % relative,
                relative))
        elif not os.path.isdir(required):
            issues.append(_root_issue(
                'missing_required_path',
                'The extracted root is missing %s.' % relative,
                relative))

    index = os.path.join(root, 'games', 'spk', 'index')
    manifest_header = None
    manifest_records = []
    indexes = []
    if os.path.isdir(index) and _inside_root(root, index):
        for name in sorted(os.listdir(index)):
            sidx_path = os.path.join(index, name)
            if not name.endswith('.sidx') or not os.path.isfile(sidx_path):
                continue
            if not _inside_root(root, sidx_path):
                issues.append(_root_issue(
                    'path_escapes_root',
                    'The game identity file resolves outside the selected root.',
                    _relative(root, sidx_path)))
                continue
            indexes.append(name)
    if not indexes:
        issues.append(_root_issue(
            'missing_sidx', 'No concrete .sidx file was found under games/spk/index.',
            'games/spk/index'))
    else:
        versioned_indexes = [name for name in indexes if '-' in name[:-5]]
        sidx_name = versioned_indexes[0] if len(versioned_indexes) == 1 else None
        if not versioned_indexes:
            issues.append(_root_issue(
                'invalid_sidx_identity',
                'No .sidx filename contains both a game id and version.',
                'games/spk/index'))
        elif len(versioned_indexes) > 1:
            issues.append(_root_issue(
                'multiple_sidx',
                'More than one versioned .sidx identity was found.',
                'games/spk/index'))
        else:
            stem = sidx_name[:-5]
            game_id, version_slug = stem.rsplit('-', 1)
            aliases = [name for name in indexes if name != sidx_name]
            expected_alias = game_id + '.sidx'
            if not game_id or not version_slug:
                issues.append(_root_issue(
                    'invalid_sidx_identity',
                    'The .sidx filename does not contain a game id and version.',
                    'games/spk/index/' + sidx_name))
            elif aliases and aliases != [expected_alias]:
                issues.append(_root_issue(
                    'multiple_sidx',
                    'The index directory contains more than one game identity.',
                    'games/spk/index'))
            else:
                aliases_match = True
                alias_readable = True
                if aliases:
                    try:
                        aliases_match = (
                            _stable_file_sha256(os.path.join(index, sidx_name)) ==
                            _stable_file_sha256(os.path.join(index, expected_alias)))
                    except (OSError, ValueError) as error:
                        aliases_match = False
                        alias_readable = False
                        issues.append(_root_issue(
                            'unreadable_sidx', str(error),
                            'games/spk/index/' + expected_alias))
                if aliases and not aliases_match and alias_readable:
                    issues.append(_root_issue(
                        'multiple_sidx',
                        'The versioned .sidx and its unversioned alias differ.',
                        'games/spk/index'))
                if aliases_match:
                    version = version_slug.replace('_', '.')
                    sidx_relative = 'games/spk/index/' + sidx_name
                    try:
                        manifest_header, manifest_records = sidx(
                            _stable_file_bytes(os.path.join(index, sidx_name)))
                        if manifest_header['pkg_type'] != 'GAME':
                            raise ValueError('the selected index is not a game package')
                        if not _versions_match(version, manifest_header['version']):
                            raise ValueError(
                                'the index filename and package header versions disagree')
                        if manifest_header['count'] != len(manifest_records):
                            raise ValueError(
                                'the index header count does not match its file records')
                    except (AssertionError, IndexError, KeyError, OSError,
                            UnicodeError, ValueError, struct.error) as error:
                        manifest_header = None
                        manifest_records = []
                        issues.append(_root_issue(
                            'invalid_sidx', str(error), sidx_relative))
                    else:
                        version = manifest_header['version']
                        report['identity'] = {
                            'game_id': game_id,
                            'version': version,
                            'version_slug': version_slug,
                            'sidx': sidx_relative,
                        }

    games, escaped_games = _game_candidates(root)
    games = _collapse_duplicate_flat_game(games)
    for escaped_game in escaped_games:
        issues.append(_root_issue(
            'path_escapes_root',
            'The game executable resolves outside the selected root.',
            escaped_game))
    if not games:
        issues.append(_root_issue(
            'missing_game',
            'No games/game or games/<title>/game executable was found.',
            'games'))
    elif len(games) > 1:
        issues.append(_root_issue(
            'multiple_games',
            'More than one supported game executable was found under games.',
            'games'))
    else:
        title_directory, game = games[0]
        package_title = manifest_header['name'] if manifest_header else None
        title = title_directory or package_title
        if title:
            report['identity']['title_dir'] = title
        report['runtime']['game_binary'] = _relative(root, game)
        try:
            elf = _inspect_game_executable(game)
            game_size = elf.pop('_game_size')
            game_md5 = elf.pop('_game_md5')
            game_hmac_sha1 = elf.pop('_game_hmac_sha1')
            report['runtime'].update(elf)
        except (OSError, UnicodeError, ValueError, struct.error) as error:
            issues.append(_root_issue(
                'unsupported_game_binary', str(error), _relative(root, game)))
        else:
            if (manifest_header and title_directory and
                    manifest_header['name'] != title_directory):
                issues.append(_root_issue(
                    'sidx_game_mismatch',
                    'The package header does not name the extracted game directory.',
                    report['identity'].get('sidx')))
            if manifest_header:
                expected_record = manifest_header['name'] + '/game'
                game_records = [
                    record for record in manifest_records
                    if os.path.normpath(record['path'].lstrip('/')).replace(
                        os.sep, '/') == expected_record
                ]
                if len(game_records) != 1:
                    issues.append(_root_issue(
                        'missing_sidx_game_record',
                        'The package index does not contain exactly one game executable record.',
                        report['identity'].get('sidx')))
                else:
                    record = game_records[0]
                    if (record['size'] != game_size or
                            record['md5'] != game_md5 or
                            record['hmac_sha1'] != game_hmac_sha1):
                        issues.append(_root_issue(
                            'sidx_game_authentication_failed',
                            'The extracted game executable does not match its authenticated package record.',
                            report['runtime']['game_binary']))

    platform_name = report['runtime'].get('platform')
    if platform_name in ('spike2', 'spike3'):
        connectivity = os.path.join(root, 'connectivity')
        if os.path.isdir(connectivity) and not _inside_root(root, connectivity):
            issues.append(_root_issue(
                'path_escapes_root',
                'The extracted root path connectivity resolves outside the selected root.',
                'connectivity'))
        elif not os.path.isdir(connectivity):
            issues.append(_root_issue(
                'missing_required_path',
                'The extracted root is missing connectivity.', 'connectivity'))
        for relative in MUTABLE_NS:
            mutable_path = os.path.join(root, *relative.split('/'))
            if os.path.islink(mutable_path):
                issues.append(_root_issue(
                    'mutable_namespace_symlink',
                    'The mutable namespace %s must be a real directory, not a '
                    'symbolic link.' % relative,
                    relative))
            elif os.path.lexists(mutable_path) and not os.path.isdir(mutable_path):
                issues.append(_root_issue(
                    'invalid_mutable_namespace',
                    'The mutable namespace %s is not a directory.' % relative,
                    relative))

    interpreter = report['runtime'].get('interpreter')
    if platform_name == 'spike3' and not interpreter:
        issues.append(_root_issue(
            'missing_interpreter',
            'The Spike 3 game executable does not declare its guest loader.',
            report['runtime'].get('game_binary')))
    if interpreter:
        normalized = os.path.normpath(interpreter.lstrip('/\\'))
        if normalized == '..' or normalized.startswith('..' + os.sep):
            issues.append(_root_issue(
                'invalid_interpreter',
                'The game executable declares a loader outside the extracted root.'))
        else:
            loader = os.path.join(root, normalized)
            report['runtime']['loader'] = normalized.replace(os.sep, '/')
            if os.path.isfile(loader) and not _inside_root(root, loader):
                issues.append(_root_issue(
                    'path_escapes_root',
                    'The guest loader resolves outside the selected root.',
                    normalized.replace(os.sep, '/')))
            elif not os.path.isfile(loader):
                issues.append(_root_issue(
                    'missing_interpreter',
                    'The extracted root is missing the game executable\'s guest loader.',
                    normalized.replace(os.sep, '/')))
            elif not _guest_loader_matches_abi(
                    loader, report['runtime'].get('guest_abi')):
                issues.append(_root_issue(
                    'invalid_interpreter',
                    'The game executable\'s guest loader is not a compatible ELF file.',
                    normalized.replace(os.sep, '/')))

    if not issues:
        report['layout_status'] = 'complete'
        return report

    wrapped = _recognize_wrapped_root(root)
    if wrapped and not report['identity'] and not report['runtime']:
        report['kind'] = wrapped['kind']
        report['candidate_root'] = wrapped['candidate_root']
        report['issues'] = [wrapped['issue']]
        return report

    if not report['identity'] and not report['runtime']:
        report['kind'] = 'unrecognized'
        report['layout_status'] = 'unrecognized'
    return report


def inspect_kiki_root(path):
    """Inspect one root and report routine filesystem failures as data."""
    try:
        return _inspect_kiki_root(path)
    except OSError as error:
        root = os.path.realpath(os.path.abspath(path))
        detail = error.strerror or str(error) or error.__class__.__name__
        return {
            'schema': ROOT_INSPECTION_SCHEMA,
            'path': root,
            'kind': 'unrecognized',
            'layout_status': 'unrecognized',
            'identity': {},
            'runtime': {},
            'issues': [_root_issue(
                'inspection_unavailable',
                'The selected path could not be inspected: %s' % detail)],
        }


def inspect_kiki_sysroot(path, platform_name, guest_abi, interpreter=None):
    """Check whether a user-selected Stern root has the requested ABI surface.

    This is deliberately a structural compatibility check. It cannot prove
    that the root came from the same Stern image as a separately extracted
    game.
    """
    root = os.path.realpath(os.path.abspath(path))
    report = {
        'schema': SYSROOT_INSPECTION_SCHEMA,
        'path': root,
        'platform': platform_name,
        'guest_abi': guest_abi,
        'interpreter': interpreter,
        'structurally_compatible': False,
        'issues': [],
    }
    issues = report['issues']
    platform_abis = {
        'spike2': 'armhf',
        'spike3': 'aarch64',
    }
    if platform_name not in platform_abis:
        issues.append(_root_issue(
            'unsupported_platform',
            'The selected game has an unsupported platform.'))
        return report
    if guest_abi != platform_abis[platform_name]:
        issues.append(_root_issue(
            'platform_abi_mismatch',
            'The selected game platform and guest ABI disagree.'))
        return report
    if not os.path.isdir(root):
        issues.append(_root_issue(
            'missing_sysroot',
            'The selected Stern sysroot is not a directory.'))
        return report

    donor = inspect_kiki_root(root)
    donor_platform = donor.get('runtime', {}).get('platform')
    report['detected_platform'] = donor_platform
    if donor.get('layout_status') != 'complete':
        issues.append(_root_issue(
            'selected_resource_not_ready',
            'The selected Stern sysroot inventory contains structural findings.'))
    elif donor_platform != platform_name:
        issues.append(_root_issue(
            'wrong_platform',
            'The selected Stern sysroot does not match %s.' %
            platform_name.replace('spike', 'Spike ')))

    required = ['bin', 'lib', 'usr', 'etc/init.d', 'data']
    if platform_name in ('spike2', 'spike3'):
        required.append('connectivity')
    for relative in required:
        candidate = os.path.join(root, *relative.split('/'))
        if os.path.isdir(candidate) and not _inside_root(root, candidate):
            issues.append(_root_issue(
                'path_escapes_root',
                'The required sysroot path resolves outside the selected root.',
                relative))
        elif not os.path.isdir(candidate):
            issues.append(_root_issue(
                'missing_required_path',
                'The selected Stern sysroot is missing %s.' % relative,
                relative))

    if not interpreter:
        issues.append(_root_issue(
            'missing_interpreter',
            'The selected game does not identify its guest loader.'))
    elif interpreter:
        normalized = os.path.normpath(interpreter.lstrip('/\\'))
        if normalized == '..' or normalized.startswith('..' + os.sep):
            issues.append(_root_issue(
                'invalid_interpreter',
                'The game executable declares a loader outside the sysroot.'))
        else:
            loader = os.path.join(root, normalized)
            portable_loader = normalized.replace(os.sep, '/')
            if os.path.isfile(loader) and not _inside_root(root, loader):
                issues.append(_root_issue(
                    'path_escapes_root',
                    'The guest loader resolves outside the selected root.',
                    portable_loader))
            elif not os.path.isfile(loader):
                issues.append(_root_issue(
                    'missing_interpreter',
                    'The selected Stern sysroot is missing the game loader.',
                    portable_loader))
            elif not _guest_loader_matches_abi(loader, guest_abi):
                issues.append(_root_issue(
                    'invalid_interpreter',
                    'The selected Stern sysroot game loader is not a compatible ELF file.',
                    portable_loader))

    report['structurally_compatible'] = not issues
    return report


def _print_sysroot_inspection(report, json_output=False):
    if json_output:
        print(json.dumps(report, sort_keys=True))
        return
    print('path=%s' % report['path'])
    print('platform=%s' % report['platform'])
    print('guest_abi=%s' % report['guest_abi'])
    print('structurally_compatible=%s' % (
        'yes' if report['structurally_compatible'] else 'no'))
    for issue in report['issues']:
        location = ' (%s)' % issue['path'] if issue.get('path') else ''
        print('%s: %s%s' % (issue['code'], issue['message'], location))


def _print_root_inspection(report, json_output=False):
    if json_output:
        print(json.dumps(report, sort_keys=True))
        return
    identity = report.get('identity', {})
    runtime = report.get('runtime', {})
    print('path=%s' % report['path'])
    print('layout_status=%s' % report['layout_status'])
    print('kind=%s' % report['kind'])
    for key in ('game_id', 'version', 'title_dir', 'sidx'):
        if identity.get(key):
            print('%s=%s' % (key, identity[key]))
    for key in ('platform', 'guest_abi', 'game_binary', 'game_sha256',
                'interpreter', 'loader'):
        if runtime.get(key):
            print('%s=%s' % (key, runtime[key]))
    for issue in report['issues']:
        location = ' (%s)' % issue['path'] if issue.get('path') else ''
        print('%s: %s%s' % (issue['code'], issue['message'], location))


def inspect_kiki_library(path, max_depth=2):
    """Find recognized extracted roots without following an unbounded tree."""
    base = os.path.realpath(os.path.abspath(path))
    result = {
        'schema': LIBRARY_INSPECTION_SCHEMA,
        'path': base,
        'roots': [],
        'error': None,
    }
    if not os.path.isdir(base):
        result['error'] = 'The selected library path is not a directory.'
        return result

    queue = [(base, 0)]
    seen = set()
    while queue:
        candidate, depth = queue.pop(0)
        candidate = os.path.realpath(candidate)
        if not _inside_root(base, candidate):
            continue
        if candidate in seen:
            continue
        seen.add(candidate)
        report = inspect_kiki_root(candidate)
        if report['kind'] == 'nested' and report.get('candidate_root'):
            queue.insert(0, (report['candidate_root'], depth + 1))
        elif report['kind'] != 'unrecognized':
            result['roots'].append(report)
            continue
        if depth >= max_depth:
            continue
        try:
            children = sorted(os.listdir(candidate))
        except OSError as error:
            if candidate == base:
                result['error'] = (
                    'The selected library path could not be inspected: %s' %
                    (error.strerror or str(error) or error.__class__.__name__))
            continue
        for name in children:
            if name.startswith('.'):
                continue
            child = os.path.join(candidate, name)
            if os.path.isdir(child) and not os.path.islink(child):
                queue.append((child, depth + 1))
    return result


def _print_library_inspection(report, json_output=False):
    if json_output:
        print(json.dumps(report, sort_keys=True))
        return
    if report['error']:
        print('error=%s' % report['error'])
    print('path=%s' % report['path'])
    print('roots=%d' % len(report['roots']))
    for root in report['roots']:
        identity = root.get('identity', {})
        extracted_id = identity.get('game_id', '')
        if identity.get('version'):
            extracted_id += '@' + identity['version']
        print('%s\t%s\t%s' % (
            root['layout_status'], extracted_id, root['path']))


def _plan_path(path):
    return os.path.realpath(os.path.abspath(path))


def _plan_parent_is_directory(path):
    parent = os.path.dirname(path)
    while parent and not os.path.lexists(parent):
        next_parent = os.path.dirname(parent)
        if next_parent == parent:
            break
        parent = next_parent
    return bool(parent and os.path.isdir(parent))


def _plan_prerequisite(report, code, status, message, path=None):
    prerequisite = {'code': code, 'status': status, 'message': message}
    if path:
        prerequisite['path'] = path
    report['prerequisites'].append(prerequisite)
    if status == 'blocked':
        report['issues'].append(_root_issue(code, message, path))


def _plan_platform(report, image_path):
    try:
        detected = platform(image_path)
    except SystemExit as error:
        detail = str(error.code or 'image detection failed')
        _plan_prerequisite(
            report, 'image_detection_failed', 'blocked', detail, image_path)
        return None
    except Exception as error:
        detail = str(error) or error.__class__.__name__
        _plan_prerequisite(
            report, 'image_detection_failed', 'blocked', detail, image_path)
        return None
    if detected not in ('spike2', 'spike3'):
        _plan_prerequisite(
            report, 'unsupported_platform', 'blocked',
            'Only Spike 2 and Spike 3 images are supported.',
            image_path)
        return None
    _plan_prerequisite(
        report, 'platform', 'satisfied',
        'The source platform was identified as %s.' % detected, image_path)
    return detected


def plan_kiki_import(source, destination, raw_cache=None, image_member=None,
                     key_path=None):
    """Describe structural prerequisites for --kiki without writing output."""
    source_path = os.path.abspath(source)
    resolved_source = _plan_path(source)
    destination_path = os.path.abspath(destination)
    resolved_destination = _plan_path(destination)
    cache_path = None
    resolved_cache = None
    if raw_cache:
        cache_path = os.path.abspath(raw_cache)
        resolved_cache = _plan_path(raw_cache)
    selected_key_path = None
    resolved_key = None
    if key_path:
        selected_key_path = os.path.abspath(key_path)
        resolved_key = _plan_path(key_path)
    cache_creation_access = 'not_applicable'
    if raw_cache:
        cache_creation_access = 'unverified'
    report = {
        'schema': IMPORT_PLAN_SCHEMA,
        'operation': 'extractall-kiki',
        'status': 'blocked',
        'ready': False,
        'source': {
            'path': source_path,
            'resolved_path': resolved_source,
            'kind': None,
            'platform': None,
        },
        'destination': {
            'path': destination_path,
            'resolved_path': resolved_destination,
            'exists': os.path.lexists(destination_path),
            'creation_access': 'unverified',
        },
        'archive': {
            'eligible_members': [],
            'requested_member': image_member,
            'selected_member': None,
            'selected_identity': None,
        },
        'cache': {
            'path': cache_path,
            'resolved_path': resolved_cache,
            'manifest_path': None,
            'partial_path': None,
            'mode': 'not_applicable',
            'collision_paths': [],
            'creation_access': cache_creation_access,
        },
        'key': {
            'path': selected_key_path,
            'resolved_path': resolved_key,
            'provided': bool(key_path),
            'file_present': bool(
                key_path and os.path.isfile(selected_key_path)),
            'required': None,
            'status': 'deferred',
        },
        'prerequisites': [],
        'issues': [],
    }

    if os.path.isfile(resolved_source):
        _plan_prerequisite(
            report, 'source_available', 'satisfied',
            'The selected source is available.', resolved_source)
    else:
        _plan_prerequisite(
            report, 'source_unavailable', 'blocked',
            'The selected source is not an available regular file.',
            resolved_source)

    if report['destination']['exists']:
        _plan_prerequisite(
            report, 'destination_collision', 'blocked',
            'The destination already exists; import requires a new path.',
            destination_path)
    else:
        if _plan_parent_is_directory(destination_path):
            _plan_prerequisite(
                report, 'destination_no_collision', 'satisfied',
                'No destination entry or non-directory ancestor was found; '
                'creation access remains unverified.',
                destination_path)
        else:
            _plan_prerequisite(
                report, 'destination_parent_unavailable', 'blocked',
                'The destination does not have an existing directory ancestor.',
                destination_path)

    detection_path = None
    if os.path.isfile(resolved_source) and source_path.lower().endswith('.zip'):
        report['source']['kind'] = 'zip-archive'
        report['cache']['mode'] = 'deferred'
        try:
            with zipfile.ZipFile(resolved_source) as archive:
                members = _disk_image_members(archive)
                report['archive']['eligible_members'] = members
                if image_member:
                    if image_member not in members:
                        _plan_prerequisite(
                            report, 'image_member_unavailable', 'blocked',
                            'The requested archive member is not an eligible disk image.',
                            image_member)
                    elif members.count(image_member) != 1:
                        _plan_prerequisite(
                            report, 'archive_member_duplicate', 'blocked',
                            'The requested archive member name occurs more than once.',
                            image_member)
                    else:
                        report['archive']['selected_member'] = image_member
                elif len(members) == 1:
                    report['archive']['selected_member'] = members[0]
                elif not members:
                    _plan_prerequisite(
                        report, 'archive_has_no_image', 'blocked',
                        'The archive contains no .raw or .iso disk image.',
                        resolved_source)
                else:
                    _plan_prerequisite(
                        report, 'archive_member_ambiguous', 'blocked',
                        'The archive contains multiple disk images; select one explicitly.',
                        resolved_source)

                selected = report['archive']['selected_member']
                if selected:
                    _plan_prerequisite(
                        report, 'archive_member', 'satisfied',
                        'The archive member is selected explicitly or unambiguously.',
                        selected)
                    identity = _raw_cache_identity(archive, selected)
                    report['archive']['selected_identity'] = identity
                    if raw_cache:
                        manifest = cache_path + '.spike-extract.json'
                        partial = cache_path + '.partial'
                        report['cache']['manifest_path'] = manifest
                        report['cache']['partial_path'] = partial
                        existing_artifacts = [
                            path for path in (cache_path, manifest, partial)
                            if os.path.lexists(path)
                        ]
                        if os.path.lexists(partial):
                            report['cache']['mode'] = 'collision'
                            report['cache']['collision_paths'] = existing_artifacts
                            _plan_prerequisite(
                                report, 'raw_cache_collision', 'blocked',
                                'An incomplete raw-cache artifact already exists.',
                                partial)
                        elif _raw_cache_matches(cache_path, manifest, identity):
                            report['cache']['mode'] = 'metadata_match_unverified'
                            _plan_prerequisite(
                                report, 'raw_cache_content', 'deferred',
                                'The retained raw cache has matching size and sidecar '
                                'metadata, but its content has not been verified.',
                                cache_path)
                        elif (os.path.lexists(cache_path) or
                              os.path.lexists(manifest)):
                            report['cache']['mode'] = 'collision'
                            report['cache']['collision_paths'] = existing_artifacts
                            _plan_prerequisite(
                                report, 'raw_cache_collision', 'blocked',
                                'Existing raw-cache artifacts are not bound by matching '
                                'metadata to this archive member.',
                                existing_artifacts[0])
                        else:
                            report['cache']['mode'] = 'create'
                            _plan_prerequisite(
                                report, 'raw_cache_no_collision', 'satisfied',
                                'No raw-cache artifact collision was found; '
                                'creation access remains unverified.', cache_path)
                        if not _plan_parent_is_directory(cache_path):
                            _plan_prerequisite(
                                report, 'raw_cache_parent_unavailable', 'blocked',
                                'The raw cache does not have an existing directory ancestor.',
                                cache_path)
                        if _inside_root(destination_path, cache_path):
                            _plan_prerequisite(
                                report, 'cache_destination_overlap', 'blocked',
                                'The raw cache must be outside the destination root.',
                                cache_path)
                    else:
                        report['cache']['mode'] = 'temporary'
                        _plan_prerequisite(
                            report, 'raw_cache', 'satisfied',
                            'A temporary raw cache will be allocated during extraction '
                            'and removed when extraction exits.')
        except (OSError, ValueError, zipfile.BadZipFile) as error:
            _plan_prerequisite(
                report, 'invalid_archive', 'blocked',
                str(error) or error.__class__.__name__, resolved_source)
    elif os.path.isfile(resolved_source):
        report['source']['kind'] = 'raw-image'
        if image_member:
            _plan_prerequisite(
                report, 'image_member_not_applicable', 'blocked',
                '--image-member is valid only for a zip archive.', image_member)
        if raw_cache:
            report['cache']['mode'] = 'invalid'
            _plan_prerequisite(
                report, 'raw_cache_not_applicable', 'blocked',
                '--raw-cache is valid only for a zip archive.',
                report['cache']['path'])
        detection_path = resolved_source

    if detection_path:
        report['source']['platform'] = _plan_platform(report, detection_path)
    elif report['source']['kind'] == 'zip-archive':
        if report['archive']['selected_member']:
            if report['cache']['mode'] == 'metadata_match_unverified':
                platform_message = (
                    'The platform cannot be trusted until the retained raw '
                    'cache content is verified against the archive member.')
            else:
                platform_message = (
                    'The platform and key requirement are determined after the '
                    'selected archive member is expanded.')
        else:
            platform_message = (
                'The platform cannot be determined until an eligible archive '
                'member is selected.')
        _plan_prerequisite(
            report, 'platform', 'deferred', platform_message)

    platform_name = report['source']['platform']
    key = report['key']
    if platform_name == 'spike3' or (platform_name is None and key['provided']):
        _plan_spike3_crypto(report)
    if platform_name == 'spike3':
        key['required'] = True
        if key['file_present']:
            key['status'] = 'file_present_unverified'
            _plan_prerequisite(
                report, 'spike3_key_file', 'satisfied',
                'An explicit Spike 3 key file is present; extraction validates '
                'whether it can unlock this image.', key['path'])
        else:
            key['status'] = 'blocked'
            _plan_prerequisite(
                report, 'spike3_key_required', 'blocked',
                'Spike 3 import requires an explicit readable key file.', key['path'])
    elif platform_name == 'spike2':
        key['required'] = False
        key['status'] = 'not_required'
        _plan_prerequisite(
            report, 'spike3_key', 'not_applicable',
            'This plaintext platform does not require a Spike 3 key.')
    elif key['provided'] and not key['file_present']:
        key['status'] = 'blocked'
        _plan_prerequisite(
            report, 'key_unavailable', 'blocked',
            'The explicitly selected key file is unavailable.', key['path'])
    elif key['provided']:
        key['status'] = 'file_present_if_required'
        if report['source']['kind'] == 'zip-archive':
            key_message = (
                'The explicit key file is present if archive expansion identifies '
                'Spike 3.')
        else:
            key_message = (
                'The explicit key file is present, but the source platform is '
                'unresolved.')
        _plan_prerequisite(
            report, 'spike3_key', 'deferred', key_message, key['path'])
    else:
        if report['source']['kind'] == 'zip-archive':
            key_message = (
                'The key requirement is determined after archive expansion.')
        else:
            key_message = (
                'The key requirement cannot be determined until source platform '
                'detection succeeds.')
        _plan_prerequisite(
            report, 'spike3_key', 'deferred', key_message)

    if report['issues']:
        report['status'] = 'blocked'
    elif report['cache']['mode'] == 'metadata_match_unverified':
        report['status'] = 'requires_cache_verification'
    elif report['source']['kind'] == 'zip-archive' and not platform_name:
        report['status'] = 'requires_expansion'
    else:
        report['status'] = 'ready'
        report['ready'] = True
    return report


def _print_import_plan(report, json_output=False):
    if json_output:
        print(json.dumps(report, sort_keys=True))
        return
    print('status=%s' % report['status'])
    print('ready=%s' % ('yes' if report['ready'] else 'no'))
    print('source=%s' % report['source']['resolved_path'])
    print('destination=%s' % report['destination']['path'])
    print('member=%s' % (report['archive']['selected_member'] or ''))
    print('cache=%s' % report['cache']['mode'])
    print('platform=%s' % (report['source']['platform'] or 'deferred'))
    print('key=%s' % report['key']['status'])
    for issue in report['issues']:
        location = ' (%s)' % issue['path'] if issue.get('path') else ''
        print('%s: %s%s' % (issue['code'], issue['message'], location))


def imagebin(d):
    """Parse the 0xB0-byte header of godzilla_le/image.bin and derive its section map.

    Only the container's directory structures are understood; the bulk payload
    (everything past roughly 0x51000, ~99.98% of the file) is an unidentified
    compressed format. See docs/spike2/format.md section 4.
    """
    u64 = lambda o: struct.unpack('<Q', d[o:o + 8])[0]
    u32 = lambda o: struct.unpack('<I', d[o:o + 4])[0]

    info = {
        'header_size': u64(0x00),                              # 0xb0
        'strings_start': u64(0x08),
        'offsets_end': u64(0x10),
        'offsets_start': u64(0x18),
        'records_start': u64(0x20),
        'ids_start': u64(0x28),
        # 0x38 is the file size minus 4 on every image tested -- NOT a timestamp.
        # A ~1.6e9 byte size and a 2022-era epoch value look alike; they are not.
        'size_minus_4': u64(0x38),
        'length2': u64(0x40),                                  # second length, unidentified
        'n_records': u32(0x50),
        'n_offsets': u32(0x54),
        'n_groups': u32(0x5c),
        'field_0x60': u32(0x60),
        'digest': d[0x6c:0xb0].hex(),                          # 68 bytes, unidentified
    }
    info['n_ids'] = (info['records_start'] - info['ids_start']) // 8
    info['strings'] = []
    p = info['strings_start'] + 8                              # u32 len + u32 timestamp
    while p < len(d):
        e = d.find(b'\0', p)
        if e < 0:
            break
        s = d[p:e]
        if s and not all(32 <= c < 127 or c in (9, 10, 13) for c in s):
            break
        info['strings'].append(s.decode('utf-8', 'replace'))
        p = e + 1
    info['strings_end'] = p
    return info


def spks(path):
    """Parse a .spk update package -> [(header, records, sdat_absolute_offset)].

    A .spk is an SPKS container holding one or more SPK0 sub-packages, each of
    which is a SIDX index followed by an SDAT blob of concatenated file bodies.
    NOTE: exercised against the format description only -- no .spk was present in
    the SD card image used to develop this, so treat .spk support as unverified.
    """
    f = open(path, 'rb')
    f.seek(0, os.SEEK_END)
    size = f.tell()

    def pread(off, n):
        f.seek(off)
        return f.read(n)

    # Diagnose the most likely mistake before anything else: an SD card image
    # passed to a .spk command. Do this by sniffing, not by reading the file --
    # these images are multi-gigabyte.
    if size > 512 and pread(510, 2) == b'\x55\xaa':
        types = {pread(446 + 16 * i + 4, 1)[0] for i in range(4)}
        if types & {0x83, 0x0c, 0x0b, 0x0f}:
            raise ValueError(
                '%s is an SD card image, not a .spk update package.\n'
                'To extract from an image use dump, e.g.:\n'
                '    python3 %s %s dump 3 /<game> ./out\n'
                'Run `ls 3 /` first to see the game directory name.'
                % (path, os.path.basename(sys.argv[0]), path))

    tail = pread(max(0, size - 16), 16)
    if tail[4:8] == b'SEND':                                   # 12 bytes from EOF
        fmt, count, p = 'SEND', 1, 8
    elif tail[0:4] == b'SE64':                                 # 16 bytes from EOF
        fmt = 'SE64'
        head = pread(8, 12)
        count = struct.unpack('<I', head[8:12])[0]
        p = 20
    else:
        raise ValueError('%s is not a .spk package: expected a SEND or SE64 '
                         'footer, found %r' % (path, tail[-8:]))

    out = []
    for _ in range(count):
        blk = pread(p, 16)
        if blk[:4] != b'SPK0':
            raise ValueError('expected SPK0 at 0x%x, found %r' % (p, blk[:4]))
        if fmt == 'SE64':
            sub_len = struct.unpack('<Q', blk[8:16])[0]
            q = p + 16
        else:
            sub_len = struct.unpack('<I', blk[4:8])[0]
            q = p + 8
        # The index lives at the front of the sub-package; never read the SDAT.
        hdr, recs = sidx(pread(q, min(sub_len, 64 << 20)), 0)
        hdr['format'] = fmt
        out.append((hdr, recs, q + hdr['sdat_offset']))
        p = q + sub_len
    return f, out


# ---------------------------------------------------------------- CLI

S_IFMT, S_IFDIR, S_IFLNK = 0xF000, 0x4000, 0xA000

_DEFERRED_DIR_LINKS = []


def resolve_link(fs, link, src, budget=16):
    """Follow a guest symlink chain inside the image. Returns (ino, mode, path).

    Absolute targets are image-root-relative — never host-absolute, so a link
    like `var/run -> /run` can never escape onto the extracting machine.
    Returns None for a dangling or cyclic chain.
    """
    path = link if link.startswith('/') else posixpath.join(posixpath.dirname(src), link)
    for _ in range(budget):
        path = posixpath.normpath('/' + path.lstrip('/'))
        try:
            ino = fs.resolve(path)
        except FileNotFoundError:
            return None
        mode = fs.stat(ino)[0]
        if mode & S_IFMT != S_IFLNK:
            return ino, mode, path
        nxt = fs.readlink(ino)
        path = nxt if nxt.startswith('/') else posixpath.join(posixpath.dirname(path), nxt)
    return None


_WINDOWS_FORBIDDEN = frozenset('<>:"\\|?*')
_WINDOWS_RESERVED = frozenset(
    ('CON', 'PRN', 'AUX', 'NUL', 'CLOCK$') +
    tuple('COM%d' % n for n in range(1, 10)) +
    tuple('LPT%d' % n for n in range(1, 10)))


def _validate_guest_component(component, relative):
    if component in ('', '.', '..'):
        raise ValueError('unsafe guest path component in %r' % relative)
    if '\0' in component:
        raise ValueError('guest path contains NUL: %r' % relative)
    if os.name != 'nt':
        return
    if (component[-1] in ' .' or
            any(ord(char) < 32 or char in _WINDOWS_FORBIDDEN
                for char in component) or
            component.split('.', 1)[0].upper() in _WINDOWS_RESERVED):
        raise ValueError(
            'guest path cannot be represented safely on Windows: %r' % relative)


def join_guest_path(dest, relative, follow_leaf=True):
    """Safely join a slash-separated guest path below a native host root.

    Set follow_leaf=False only when the caller intends to inspect or replace
    the leaf itself. Intermediate links are still resolved and contained.
    """
    if relative == '':
        return dest
    components = relative.split('/')
    for component in components:
        _validate_guest_component(component, relative)
    target = os.path.join(dest, *components)
    resolved_root = os.path.normcase(os.path.realpath(os.path.abspath(dest)))
    if follow_leaf:
        resolved_target = os.path.realpath(os.path.abspath(target))
    else:
        resolved_parent = os.path.realpath(os.path.abspath(os.path.dirname(target)))
        resolved_target = os.path.join(resolved_parent, os.path.basename(target))
    resolved_target = os.path.normcase(resolved_target)
    try:
        contained = os.path.commonpath((resolved_root, resolved_target)) == resolved_root
    except ValueError:
        contained = False
    if not contained:
        raise ValueError('guest path escapes extraction root: %r' % relative)
    return target


def host_path(dest, root, guest):
    """Host path for an image path, or None when it falls outside the dump."""
    rel = posixpath.relpath(guest, root or '/')
    if rel == '..' or rel.startswith('../'):
        return None
    return join_guest_path(dest, '' if rel == '.' else rel)


def link_or_materialize(fs, link, target, src, dest, root=''):
    """Symlink where the OS allows it, else materialize what the link points at.

    Windows refuses symlinks without Developer Mode or administrator rights.
    There a file link becomes a copy of its target and a directory link becomes
    a text stub that finalize_directory_links() upgrades to a junction. A link
    that dangles or leaves the dumped subtree stays a stub, which is what the
    guest sees anyway.
    """
    try:
        os.symlink(link, target)
        return
    except (OSError, NotImplementedError):
        pass
    resolved = resolve_link(fs, link, src)
    if resolved and resolved[1] & S_IFMT == S_IFDIR:
        host = host_path(dest, root, resolved[2])
        if host:
            _DEFERRED_DIR_LINKS.append((target, host, link))
    elif resolved:
        with open(target, 'wb') as fh:
            fs.read(resolved[0], fh)
        return
    with open(target, 'w', encoding='utf-8') as fh:
        fh.write(link)


def finalize_directory_links():
    """Upgrade directory-link stubs to junctions now their targets exist.

    Repeats while a pass makes progress, so a link reached through another
    link (`/tmp -> /var/tmp -> /var/volatile/tmp`) lands once its own target
    becomes a directory.
    """
    pending, fixed = list(_DEFERRED_DIR_LINKS), 0
    _DEFERRED_DIR_LINKS.clear()
    while pending:
        remaining = []
        for entry in pending:
            stub, resolved, link = entry
            if not os.path.isdir(resolved):
                remaining.append(entry)
                continue
            try:
                import _winapi
                os.unlink(stub)
                _winapi.CreateJunction(strip_extended_prefix(resolved), stub)
                fixed += 1
            except (OSError, ImportError, AttributeError):
                if not os.path.exists(stub):
                    with open(stub, 'w', encoding='utf-8') as fh:
                        fh.write(link)
        if len(remaining) == len(pending):
            break
        pending = remaining
    return fixed


def dump_ext(fs, ino, dest, skip=(), root=''):
    """Recursively extract an ext directory to dest. Returns (files, bytes).

    `skip` drops top-level entries by name (used to leave lost+found behind).
    `root` is the image path of `ino`, needed to resolve links when only a
    subtree is dumped.
    """
    n = total = 0
    for p, child, kind in walk_ext(fs, ino, ''):
        rel = p.lstrip('/')
        if rel.split('/')[0] in skip:
            continue
        target = join_guest_path(dest, rel)
        if kind == 'd':
            os.makedirs(target, exist_ok=True)
        elif kind == 'l':
            os.makedirs(os.path.dirname(target), exist_ok=True)
            if not os.path.lexists(target):
                link_or_materialize(
                    fs, fs.readlink(child), target, root + p, dest, root)
        else:
            os.makedirs(os.path.dirname(target), exist_ok=True)
            with open(target, 'wb') as fh:
                fs.read(child, fh)
            os.chmod(target, fs.stat(child)[0] & 0o777)
            n += 1
            total += fs.stat(child)[1]
    finalize_directory_links()
    return n, total


def dump_fat(fs, dest, canonical_names=None):
    """Extract a FAT volume (flat) to dest. Returns (files, bytes)."""
    canonical_names = canonical_names or {}
    os.makedirs(dest, exist_ok=True)
    if os.path.islink(dest) or _junction_target(dest) is not None:
        raise ValueError('FAT extraction destination must not be a link: ' + dest)
    n = total = 0
    for name, first, size, isdir in fs.readdir():
        if isdir:
            continue
        name = canonical_names.get(name.lower(), name)
        if '/' in name or '\\' in name:
            raise ValueError('unsafe FAT filename: %r' % name)
        target = join_guest_path(dest, name, follow_leaf=False)
        handle, partial = tempfile.mkstemp(prefix='.spk-extract-', dir=dest)
        try:
            with os.fdopen(handle, 'wb') as fh:
                if fs.read(first, size, fh) != size:
                    raise EOFError(
                        'FAT file ended before its declared size: %s' % name)
            os.replace(partial, target)
        except BaseException:
            try:
                os.remove(partial)
            except FileNotFoundError:
                pass
            raise
        n += 1
        total += size
    return n, total


def extract_kiki(img, dest, plat='spike2'):
    opened = []
    try:
        return _extract_kiki(img, dest, plat, opened)
    finally:
        active_error = sys.exc_info()[0] is not None
        cleanup_errors = []
        for fs in reversed(opened):
            try:
                fs.close()
            except Exception as error:
                cleanup_errors.append(error)
        if cleanup_errors:
            if active_error:
                for error in cleanup_errors:
                    print('warning: could not close image reader: %s' % error,
                          file=sys.stderr, flush=True)
            else:
                for error in cleanup_errors[1:]:
                    print('warning: could not close image reader: %s' % error,
                          file=sys.stderr, flush=True)
                raise cleanup_errors[0]


def _extract_kiki(img, dest, plat, opened):
    """Extract one merged root in the layout the Kiki emulator uses.

    Imports the plaintext Spike 2 platform. Kiki wants a single
    tree: the rootfs, with the game data partition laid down at /games. On the
    card that /games is an empty mountpoint, so a plain `extractall` leaves the
    two halves in sibling directories instead of one usable root. Spike 2 also
    preserves the FAT boot partition at /mnt/boot because the game validates
    its kernel image even though Kiki runs the game binary directly.
    """
    if plat != 'spike2':
        raise ValueError('The plaintext importer supports Spike 2 only')
    rnum, rootfs = root_partition(img)
    opened.append(rootfs)
    gnum, gamefs = game_partition(img)
    opened.append(gamefs)
    title = game_dir(gamefs)
    bnum = bootfs = None
    if plat == 'spike2':
        bnum, bootfs = boot_partition(img, 'zImage')
        opened.append(bootfs)

    print('rootfs  p%-2d -> %s' % (rnum, dest))
    nr, tr = dump_ext(rootfs, 2, dest, skip=('lost+found',))
    print('          %6d files %9.1f MB' % (nr, tr / 1e6))

    games = os.path.join(dest, 'games')
    print('games   p%-2d -> %s' % (gnum, games))
    ng, tg = dump_ext(gamefs, 2, games, skip=('lost+found',))
    print('          %6d files %9.1f MB' % (ng, tg / 1e6))

    nb = tb = 0
    if plat == 'spike2':
        boot = join_guest_path(dest, 'mnt/boot', follow_leaf=False)
        print('boot    p%-2d -> %s' % (bnum, boot))
        nb, tb = dump_fat(bootfs, boot, {'zimage': 'zImage'})
        print('          %6d files %9.1f MB' % (nb, tb / 1e6))

    print('materializing mutable state: %s' % ', '.join(MUTABLE_NS))
    materialize_state(dest)

    # Every path the merged-root inspector requires; fail before publishing an
    # extraction that would be reported as incomplete.
    for d in ('games', 'connectivity', 'data'):
        os.makedirs(os.path.join(dest, d), exist_ok=True)
    required = ['games', 'connectivity', 'data', 'etc/init.d',
                'games/spk/index', 'games/' + title + '/game']
    if plat == 'spike2':
        required.append('mnt/boot/zImage')
    missing = [r for r in required
               if not os.path.exists(join_guest_path(dest, r))]

    print('total: %d files, %.2f GB -> %s' %
          (nr + ng + nb, (tr + tg + tb) / 1e9, dest))
    if missing:
        sys.exit('error: incomplete Kiki root, missing: ' + ', '.join(missing))
    print('game_dir=%s platform=%s' % (title, plat))

# ---------------------------------------------------------------- Spike 3 (LUKS)

# Guest paths the game writes to. On the card these are symlinks into the
# read-only image (e.g. /data -> pokemon_le/data) or bare dirs; the emulator
# treats the sysroot as read-only and needs these as real, writable
# directories, seeded from the image. See docs/spike3/format.md "state".
MUTABLE_NS = ('data', 'connectivity', 'tmp', 'var/tmp')


def open_partition_ext(img, start_lba, keyfile=None):
    """Return an Ext for a partition, transparently LUKS2-decrypting if needed.

    None if the partition is not ext (or is LUKS but no key/keyslot matched).
    Each call gets its own file handle so several partitions can be read at once.
    """
    off = start_lba * 512
    base = FileReader(img)
    try:
        if is_luks2(base, off):
            if keyfile is None:
                base.close()
                return None
            res = luks2_unlock(base, off, keyfile)
            if res is None:
                base.close()
                return None
            seg_off, mk, ss = res
            return Ext(Luks2Reader(base, seg_off, mk, ss), 0)
        return Ext(base, off)
    except Exception:
        base.close()
        return None
    except BaseException:
        # SystemExit carries user-facing dependency/key errors. Close the
        # archive-backed image before raw_image_path tries to unlink its
        # temporary file on Windows, where open files cannot be removed.
        base.close()
        raise


def is_spike3(img):
    """True if any Linux partition on the image is LUKS2-encrypted."""
    base = FileReader(img)
    try:
        return any(
            t == 0x83 and is_luks2(base, s * 512)
            for _, t, s, _ in partitions(img))
    finally:
        base.close()


def find_game_dir(fs):
    """Name of the per-game directory (the one holding a `game` binary), or None.

    The game directory is the only top-level entry (other than lost+found/spk)
    that contains a regular file named `game` — the game ELF. This is what marks
    the data partition apart from the rootfs on every platform, and on Spike 1
    the rootfs also carries `/spk/index` (system packages), so a `/spk/index`
    probe alone is not enough to tell them apart.
    """
    for name, child, ft in fs.readdir(2):
        if ft != 2 or name in ('lost+found', 'spk'):
            continue
        try:
            if any(n == 'game' and t == 1 for n, _, t in fs.readdir(child)):
                return name
        except Exception:
            continue
    return None


def materialize_state(dest):
    """Turn the mutable guest namespaces into real, writable directories.

    dump_ext already lays symlinks down verbatim (never dereferenced), so
    absolute links like `dump -> /connectivity/dump/` can't leak onto the host.
    This second pass fixes the other half: where a mutable namespace is a symlink
    into the read-only image (or a read-only dir), replace it with a real
    writable directory seeded from the image, so the game's writes to
    /data, /connectivity, /tmp, /var/tmp succeed. See docs/spike3/format.md.
    """
    for rel in MUTABLE_NS:
        path = join_guest_path(dest, rel, follow_leaf=False)
        junction = _junction_target(path)
        if junction is not None:
            # Never traverse a pre-existing reparse point while making the
            # mutable tree writable, even when reusing a partial destination.
            os.rmdir(path)
            os.makedirs(path, exist_ok=True)
        elif os.path.islink(path):
            link = os.readlink(path)
            seed = None
            if not os.path.isabs(link):
                candidate = os.path.normcase(os.path.realpath(os.path.abspath(
                    os.path.join(os.path.dirname(path), link))))
                extraction_root = os.path.normcase(
                    os.path.realpath(os.path.abspath(dest)))
                try:
                    if os.path.commonpath((extraction_root, candidate)) == extraction_root:
                        seed = candidate
                except ValueError:
                    pass
            os.remove(path)
            os.makedirs(path, exist_ok=True)
            if seed and os.path.isdir(seed):
                shutil.copytree(seed, path, symlinks=True, dirs_exist_ok=True)
        else:
            os.makedirs(path, exist_ok=True)
        # make the tree writable (u+rwX) without touching group/other bits
        for root, dirs, files in os.walk(path):
            for name in dirs + files:
                p = os.path.join(root, name)
                if not os.path.islink(p):
                    st = os.stat(p).st_mode
                    os.chmod(p, st | 0o200 | (0o100 if os.path.isdir(p) else 0))
        os.chmod(path, os.stat(path).st_mode | 0o700)


def strip_extended_prefix(path):
    """Drop every leading Win32 extended-length prefix from a path.

    `_winapi.CreateJunction` prepends its own NT prefix, so a target handed to
    it must not already carry one: an extended-length destination otherwise
    produces a reparse point spelling the prefix twice, which no later reader
    can match against an ordinary absolute path. Strips repeatedly, because a
    target read back out of such a junction still carries one.
    """
    while True:
        if path.startswith('\\\\?\\UNC\\'):
            path = '\\\\' + path[8:]
        elif path.startswith('\\\\?\\'):
            path = path[4:]
        else:
            return path


def _junction_target(path):
    """Absolute target of an NTFS junction, or None when path is not one.

    Windows extraction materializes guest directory symlinks as junctions
    (both the win driver and this module's own symlink fallback create
    them); Python reports junctions as directories, not symlinks, so they
    need an explicit reparse-tag check.
    """
    if os.name != 'nt':
        return None
    try:
        st = os.lstat(path)
    except OSError:
        return None
    if not st.st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        return None
    if st.st_reparse_tag != stat.IO_REPARSE_TAG_MOUNT_POINT:
        return None
    return strip_extended_prefix(os.readlink(path))


def relink_kiki_root(root, old_root, new_root):
    """Re-point junctions under root after the tree moved from old_root.

    Junction targets are always absolute host paths, so renaming or moving an
    extracted tree strands every junction that points inside it. Each junction
    whose target sits under old_root is recreated at the same relative
    location under new_root; junctions pointing elsewhere are left alone.
    POSIX extractions recreate symlinks verbatim, so the walk finds no
    junctions and the call is a no-op. Returns the number rewritten.

    Stored targets may spell old_root literally or as its resolved physical
    path (the Windows driver canonicalizes them), so both spellings are
    matched. Per-junction failures never destroy a junction (the replacement
    is created before the original is removed) and do not stop the walk; the
    call fails if any junction under root still dangles at the end, so a
    partial repair can never masquerade as success.
    """
    if os.name != 'nt':
        return 0
    import _winapi
    # Callers may hand in extended-length spellings (the Windows driver
    # extends the destination); junction targets never carry the prefix once
    # _junction_target has run, so both sides are compared unprefixed.
    root = strip_extended_prefix(os.path.abspath(root))
    new_root = strip_extended_prefix(os.path.abspath(new_root))
    old_root = strip_extended_prefix(os.path.abspath(old_root))
    old_parent = os.path.dirname(old_root)
    old_prefixes = {os.path.normcase(old_root),
                    os.path.normcase(strip_extended_prefix(os.path.join(
                        os.path.realpath(old_parent),
                        os.path.basename(old_root))))}

    def junctions_under(top):
        found = []
        for parent, dirs, _files in os.walk(top):
            for name in list(dirs):
                path = os.path.join(parent, name)
                target = _junction_target(path)
                if target is None:
                    continue
                dirs.remove(name)  # a junction is a boundary, not a subtree
                found.append((path, os.path.abspath(target)))
        return found

    relinked = 0
    errors = []
    for path, target in junctions_under(root):
        target_case = os.path.normcase(target)
        matched = next((prefix for prefix in old_prefixes
                        if target_case == prefix or
                        target_case.startswith(prefix + os.sep)), None)
        if matched is None:
            continue
        replacement = path + '.kiki-relink'
        original = path + '.kiki-relink-original'
        try:
            _winapi.CreateJunction(
                strip_extended_prefix(new_root + target[len(matched):]),
                replacement)
            try:
                os.rename(path, original)
            except OSError:
                os.rmdir(replacement)
                raise
            try:
                os.rename(replacement, path)
            except OSError:
                os.rename(original, path)
                os.rmdir(replacement)
                raise
            os.rmdir(original)
        except OSError as error:
            errors.append('%s: %s' % (path, error))
            continue
        relinked += 1
    for path, target in junctions_under(root):
        if not os.path.isdir(path):
            errors.append('%s still dangles (target %s)' % (path, target))
    if errors:
        raise OSError('; '.join(errors))
    return relinked


def extract_kiki_spike3(img, dest, keyfile):
    opened = []
    try:
        return _extract_kiki_spike3(img, dest, keyfile, opened)
    finally:
        for fs in opened:
            fs.close()


def _extract_kiki_spike3(img, dest, keyfile, opened):
    """Extract a Spike 3 (LUKS2) card into the single tree the Kiki emulator uses.

    Mirrors extract_kiki (Spike 2): the rootfs partition becomes the tree, the
    game-data partition is laid down at /games, and the mutable namespaces are
    materialized. The two Linux partitions are LUKS2-decrypted on the fly with
    `keyfile`; the FAT boot partition is skipped (the emulator runs the game
    binary directly, it does not boot a kernel).
    """
    rootfs = gamefs = None
    for n, t, s, c in partitions(img):
        if t != 0x83:
            continue
        fs = open_partition_ext(img, s, keyfile)
        if fs is None:                                         # not ext, or wrong/empty
            continue
        opened.append(fs)
        try:
            fs.resolve('/etc/init.d')
            rootfs = (n, fs)
            continue
        except FileNotFoundError:
            pass
        try:
            fs.resolve('/spk/index')
            gamefs = (n, fs)
        except FileNotFoundError:
            pass
    if rootfs is None:
        sys.exit('no rootfs partition (with /etc/init.d) found — wrong key, or not a Spike 3 card')
    if gamefs is None:
        sys.exit('no game-data partition (with /spk/index) found')

    title = game_dir(gamefs[1])

    print('rootfs  p%-2d -> %s' % (rootfs[0], dest))
    nr, tr = dump_ext(rootfs[1], 2, dest, skip=('lost+found',))
    print('          %6d files %9.1f MB' % (nr, tr / 1e6))

    games = os.path.join(dest, 'games')
    print('games   p%-2d -> %s' % (gamefs[0], games))
    ng, tg = dump_ext(gamefs[1], 2, games, skip=('lost+found',))
    print('          %6d files %9.1f MB' % (ng, tg / 1e6))

    # Preserve the game partition under games exactly as extracted; the merged
    # root contract does not synthesize additional game payload files here.

    print('materializing mutable state: %s' % ', '.join(MUTABLE_NS))
    materialize_state(dest)

    for d in ('games', 'connectivity', 'data', 'etc/init.d'):
        os.makedirs(join_guest_path(dest, d), exist_ok=True)
    missing = [r for r in ('games', 'connectivity', 'data', 'etc/init.d',
                           'games/spk/index', 'games/' + title + '/game')
               if not os.path.exists(join_guest_path(dest, r))]
    print('total: %d files, %.2f GB -> %s' % (nr + ng, (tr + tg) / 1e9, dest))
    if missing:
        sys.exit('error: incomplete Kiki root, missing: ' + ', '.join(missing))
    print('game_dir=%s platform=spike3' % title)


def load_key(path):
    """Read the LUKS keyfile named explicitly on the command line (--key).

    The key is never auto-discovered: it must be passed each run, so a key left
    lying next to the tool can never be picked up silently.
    """
    if not os.path.isfile(path):
        sys.exit('LUKS key not found: ' + path)
    return open(path, 'rb').read()


def perms(mode):
    """st_mode -> 'drwxr-xr-x' style string."""
    kind = {0o040000: 'd', 0o100000: '-', 0o120000: 'l'}.get(mode & 0o170000, '?')
    bits = ''.join(('r' if m & 4 else '-') + ('w' if m & 2 else '-') + ('x' if m & 1 else '-')
                   for m in ((mode >> 6) & 7, (mode >> 3) & 7, mode & 7))
    return kind + bits


def game_partition(img):
    """Find the plaintext ext partition holding the game (a <game>/game binary).

    Detected by content, not by /spk/index: on Spike 1 the rootfs also carries
    /spk/index (system packages), so the game partition is the one with an actual
    game directory. Spike 3 partitions are encrypted and never match here.
    """
    for n, t, s, c in partitions(img):
        if t != 0x83:
            continue
        fs = None
        selected = False
        try:
            fs = Ext(img, s * 512)
            if find_game_dir(fs):
                selected = True
                return n, fs
        except Exception:
            pass
        finally:
            if fs is not None and not selected:
                fs.close()
    sys.exit('no game data partition (with a <game>/game binary) found in ' + img)


def root_partition(img):
    """Find the ext partition holding /etc/init.d (the Linux rootfs)."""
    for n, t, s, c in partitions(img):
        if t != 0x83:
            continue
        fs = None
        selected = False
        try:
            fs = Ext(img, s * 512)
            fs.resolve('/etc/init.d')
            selected = True
            return n, fs
        except Exception:
            pass
        finally:
            if fs is not None and not selected:
                fs.close()
    sys.exit('no rootfs partition (with /etc/init.d) found in ' + img)


def boot_partition(img, required_name):
    """Find the plaintext FAT partition containing required_name."""
    wanted = required_name.lower()
    for n, t, s, c in partitions(img):
        if t not in FAT_TYPES:
            continue
        fs = None
        selected = False
        try:
            fs = Fat(img, s * 512)
            entries = fs.readdir()
            names = {name.lower() for name, _, _, isdir in entries if not isdir}
            if wanted in names:
                if any(name.lower() == wanted and size == 0
                       for name, _, size, isdir in entries if not isdir):
                    raise ValueError('required boot file is empty: ' + required_name)
                for name, first, size, isdir in entries:
                    if not isdir:
                        fs.read(first, size)
                selected = True
                return n, fs
        except Exception:
            pass
        finally:
            if fs is not None and not selected:
                fs.close()
    sys.exit('no FAT boot partition (with %s) found in %s' %
             (required_name, img))


def game_dir(fs):
    """Name of the per-game directory on the data partition (e.g. 'godzilla_le')."""
    name = find_game_dir(fs)
    if name is None:
        sys.exit('no game directory (with a game binary) found on the data partition')
    return name


def platform(img):
    """Classify an image as 'spike1', 'spike2' or 'spike3'.

    Spike 3 is the only encrypted platform (any LUKS2 Linux partition). Spike 1
    and Spike 2 are both plaintext and are told apart by the system package
    installed on the rootfs — /spk/index/spike-*.sidx, whose pkg_type is SPIKE1
    or SPIKE2. Absent that marker (e.g. an unusual card), default to spike2.
    """
    if is_spike3(img):
        return 'spike3'
    fs = None
    try:
        _, fs = root_partition(img)
        for name, child, ft in fs.readdir(fs.resolve('/spk/index')):
            if ft == 1 and name.endswith('.sidx'):
                t = sidx(fs.read(child))[0]['pkg_type']
                if t in ('SPIKE1', 'SPIKE2'):
                    return t.lower()
    except Exception:
        pass
    finally:
        if fs is not None:
            fs.close()
    return 'spike2'


def ext_role(fs, num):
    """Name an extracted ext partition by content: 'rootfs', 'data', or 'pN'."""
    try:
        fs.resolve('/etc/init.d')
        return 'rootfs'
    except Exception:
        pass
    if find_game_dir(fs):
        return 'data'
    return 'p%d' % num


def load_sidx(img):
    """Read the .sidx out of the image itself."""
    _, fs = game_partition(img)
    for name, child, ft in fs.readdir(fs.resolve('/spk/index')):
        if ft == 1 and name.endswith('.sidx'):
            return name, fs.read(child), fs
    sys.exit('no .sidx found under /spk/index')


def open_part(img, num):
    for n, t, s, c in partitions(img):
        if n == num:
            return t, s * 512, c * 512
    sys.exit('no such partition: %d' % num)


def walk_ext(fs, ino, prefix=''):
    for name, child, ft in fs.readdir(ino):
        path = prefix + '/' + name
        if ft == 2:
            yield path, child, 'd'
            yield from walk_ext(fs, child, path)
        else:
            yield path, child, {7: 'l'}.get(ft, 'f')


def _main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    img, cmd = sys.argv[1], sys.argv[2]

    if cmd in ('spk-list', 'spk-extract'):
        fh, pkgs = spks(img)
        for hdr, recs, sdat in pkgs:
            print('# %(name)s version=%(version)s type=%(pkg_type)s format=%(format)s '
                  'files=%(count)d' % hdr)
            ok = bad = 0
            for r in recs:
                fh.seek(sdat + r['offset'])
                body = fh.read(r['size'])
                good = hmac.new(HMAC_KEY, body, hashlib.sha1).hexdigest() == r['hmac_sha1']
                ok, bad = ok + good, bad + (not good)
                if cmd == 'spk-list':
                    print('%s %5d %12d  %s  %s' % (perms(r['perm']), r['uid'], r['size'],
                                                   'OK  ' if good else 'FAIL', r['path']))
                else:
                    target = os.path.join(sys.argv[3], r['path'])
                    os.makedirs(os.path.dirname(target), exist_ok=True)
                    with open(target, 'wb') as fh:
                        fh.write(body)
                    os.chmod(target, r['perm'] & 0o777)
            print('# %d files authenticated, %d failed' % (ok, bad))
        return

    if cmd == 'extractall':
        # --key takes a value; --kiki is a bare flag; one positional (destdir).
        argv, key_arg, kiki, rest, i = sys.argv[3:], None, False, [], 0
        while i < len(argv):
            a = argv[i]
            if a == '--key':
                key_arg = argv[i + 1] if i + 1 < len(argv) else sys.exit('--key needs a file')
                i += 2
            elif a == '--kiki':
                kiki = True
                i += 1
            elif a.startswith('--'):
                sys.exit('unknown option: ' + a)
            else:
                rest.append(a)
                i += 1
        if not rest:
            sys.exit('usage: spike_extract.py IMAGE extractall <destdir> [--kiki] [--key FILE]')
        dest = rest[0]

        plat = platform(img)
        if plat not in ('spike2', 'spike3'):
            sys.exit('Only Spike 2 and Spike 3 images are supported')
        if plat == 'spike3' and not key_arg:
            sys.exit('this is a Spike 3 (encrypted) card — pass the LUKS key on the\n'
                     'command line with:  --key <keyfile>')
        keyfile = load_key(key_arg) if (plat == 'spike3' and key_arg) else None

        if kiki:
            (extract_kiki_spike3(img, dest, keyfile) if plat == 'spike3'
             else extract_kiki(img, dest, plat))
            return

        grand = files = 0
        for num, ptype, start, _ in partitions(img):
            if ptype == 0x0F:                                  # extended container
                continue
            try:
                if ptype in FAT_TYPES:
                    name, fs = 'boot', None
                else:
                    fs = open_partition_ext(img, start, keyfile)
                    if fs is None:
                        raise ValueError('not ext (or locked)')
                    name = ext_role(fs, num)                    # rootfs / data / pN
                sub = os.path.join(dest, name)
                if fs is None:
                    n, total = dump_fat(Fat(img, start * 512), sub)
                else:
                    n, total = dump_ext(fs, 2, sub)
            except Exception as e:                             # empty/unreadable partition
                print('  p%-2d skipped (%s)' % (num, e))
                continue
            if n == 0:                                         # nothing but lost+found
                shutil.rmtree(sub, ignore_errors=True)
                print('  p%-2d empty' % num)
                continue
            print('  p%-2d %-7s %6d files %9.1f MB' % (num, name, n, total / 1e6))
            files += n
            grand += total
        print('total: %d files, %.2f GB -> %s' % (files, grand / 1e9, dest))
        return

    if cmd == 'imgbin':
        extra = [a for a in sys.argv[3:] if not a.startswith('--')]
        if extra:                                              # standalone image.bin
            with open(extra[0], 'rb') as fh:
                head = fh.read(1 << 21)
        else:                                                  # pull it out of the SD image
            _, fs = game_partition(img)
            head = fs.read_head(fs.resolve('/%s/image.bin' % game_dir(fs)), 1 << 21)
        # The section map below is the Spike 2 image.bin container. Spike 1 uses a
        # different, raw-flash-style container (its header is 0xFF-filled), so bail
        # with a clear note rather than printing nonsense parsed from padding.
        if head[:16] == b'\xff' * 16 or imagebin(head)['header_size'] > len(head):
            sys.exit('image.bin is not the Spike 2 container format (Spike 1 uses a\n'
                     'different, still-unidentified layout) — nothing to map.')
        i = imagebin(head)
        print('image.bin container')
        print('  header             0x00      .. 0x%-8x (%d bytes)' % (i['header_size'], i['header_size']))
        print('  id array           0x%-8x.. 0x%-8x %d entries (= 5 x %d)'
              % (i['ids_start'], i['records_start'], i['n_ids'], i['n_ids'] // 5))
        print('  32-byte records    0x%-8x.. 0x%-8x %d records'
              % (i['records_start'], i['offsets_start'], i['n_records']))
        print('  offset table       0x%-8x.. 0x%-8x %d offsets'
              % (i['offsets_start'], i['offsets_end'], i['n_offsets']))
        print('  string table       0x%-8x.. 0x%-8x %d strings'
              % (i['strings_start'], i['strings_end'], len(i['strings'])))
        print('  payload            0x%-8x.. EOF      (unidentified format)' % i['strings_end'])
        print('  size-4=%d length2=%d n_groups=%d f0x60=%d'
              % (i['size_minus_4'], i['length2'], i['n_groups'], i['field_0x60']))
        if '--strings' in sys.argv:
            print()
            for s in i['strings']:
                print(s)
        return

    if cmd == 'parts':
        names = {0x01: 'FAT12', 0x04: 'FAT16', 0x06: 'FAT16', 0x0E: 'FAT16-LBA',
                 0x0C: 'FAT32-LBA', 0x0B: 'FAT32', 0x83: 'Linux', 0x0F: 'Extended',
                 0xDA: 'Stern-boot'}
        for n, t, s, c in partitions(img):
            note = ''
            if t == 0x83:
                if is_luks2(FileReader(img), s * 512):
                    note = 'LUKS2 (encrypted — needs --key)'
                else:
                    try:
                        e = Ext(img, s * 512)
                        note = 'ext bs=%d label=%r uuid=%s' % (e.bs, e.label, e.uuid)
                    except Exception as ex:
                        note = str(ex)
            elif t in FAT_TYPES:
                f = Fat(img, s * 512)
                note = 'FAT%d cluster=%d' % (f.bits, f.spc * f.bps)
            print('p%-2d type=0x%02x %-10s start=%-10d (%13d B) size=%9.1f MB  %s'
                  % (n, t, names.get(t, '?'), s, s * 512, c * 512 / 1e6, note))
        return

    if cmd in ('sidx', 'verify'):
        if len(sys.argv) > 3 and os.path.exists(sys.argv[3]):
            hdr, recs = sidx(open(sys.argv[3], 'rb').read())
            fs = None
        else:
            name, blob, fs = load_sidx(img)
            hdr, recs = sidx(blob)
            print('# index: %s' % name)
        print('# %(name)s code=%(code)r version=%(version)s type=%(pkg_type)s '
              'files=%(count)d total=%(total_size)s' % hdr)

        if cmd == 'sidx':
            for r in recs:
                print('%s %5d %12d  0x%011x  %s  %s'
                      % (perms(r['perm']), r['uid'], r['size'], r['offset'], r['md5'], r['path']))
            return

        if fs is None:
            _, fs = game_partition(img)
        limit = int(sys.argv[3]) if len(sys.argv) > 3 and sys.argv[3].isdigit() else len(recs)
        ok = bad = 0
        for r in recs[:limit]:
            try:
                ino = fs.resolve('/' + r['path'])
            except FileNotFoundError:
                print('MISSING   %s' % r['path'])
                bad += 1
                continue
            if fs.stat(ino)[1] != r['size']:
                print('SIZE      %s' % r['path'])
                bad += 1
            elif fs.md5(ino) != r['md5']:
                print('MD5       %s' % r['path'])
                bad += 1
            elif hmac.new(HMAC_KEY, fs.read(ino), hashlib.sha1).hexdigest() != r['hmac_sha1']:
                print('HMAC      %s' % r['path'])
                bad += 1
            else:
                ok += 1
        print('verified %d files (size + md5 + hmac-sha1), %d bad' % (ok, bad))
        return

    num = int(sys.argv[3])
    path = sys.argv[4] if len(sys.argv) > 4 else '/'
    ptype, off, _ = open_part(img, num)
    is_fat = ptype in FAT_TYPES

    if is_fat:
        fs = Fat(img, off)
        if cmd in ('ls', 'tree'):
            for name, first, size, isdir in fs.readdir():
                print('%s %12d %s' % ('d' if isdir else 'f', size, name))
        elif cmd == 'cat':
            for name, first, size, isdir in fs.readdir():
                if name == path.strip('/'):
                    fs.read(first, size, sys.stdout.buffer)
                    return
            sys.exit('not found: ' + path)
        elif cmd == 'dump':
            dest = sys.argv[-1]
            n, total = dump_fat(fs, dest)
            print('extracted %d files, %.1f MB -> %s' % (n, total / 1e6, dest))
        return

    fs = Ext(img, off)
    ino = fs.resolve(path)

    if cmd == 'ls':
        for name, child, ft in fs.readdir(ino):
            mode, size = fs.stat(child)
            kind = {1: 'f', 2: 'd', 7: 'l'}.get(ft, '?')
            extra = ' -> ' + fs.readlink(child) if ft == 7 else ''
            print('%s %04o %12d %s%s' % (kind, mode & 0o7777, size, name, extra))
    elif cmd == 'tree':
        for p, child, kind in walk_ext(fs, ino, path.rstrip('/')):
            print('%s %12d %s' % (kind, fs.stat(child)[1], p))
    elif cmd == 'cat':
        fs.read(ino, sys.stdout.buffer)
    elif cmd == 'dump':
        n, total = dump_ext(fs, ino, sys.argv[-1], root=path.rstrip('/'))
        print('extracted %d files, %.1f MB -> %s' % (n, total / 1e6, sys.argv[-1]))
    else:
        sys.exit(__doc__)


def main():
    """Resolve compressed image input, then run the original command parser."""
    original = sys.argv
    if len(original) >= 2 and original[1] == 'inspect-sysroot':
        options = original[2:]
        platform_name, options = _take_value_option(options, '--platform')
        guest_abi, options = _take_value_option(options, '--guest-abi')
        interpreter, options = _take_value_option(options, '--interpreter')
        if options.count('--json') > 1:
            sys.exit('--json may be passed only once')
        json_output = '--json' in options
        positional = [value for value in options if value != '--json']
        if (len(positional) != 1 or not platform_name or not guest_abi or
                any(value.startswith('--') for value in positional)):
            sys.exit(
                'usage: spike_extract.py inspect-sysroot <dir> '
                '--platform PLATFORM --guest-abi ABI '
                '[--interpreter PATH] [--json]')
        report = inspect_kiki_sysroot(
            positional[0], platform_name, guest_abi, interpreter)
        _print_sysroot_inspection(report, json_output)
        if not report['structurally_compatible']:
            raise SystemExit(2)
        return
    if len(original) >= 2 and original[1] == 'relink':
        from_path, options = _take_value_option(original[2:], '--from')
        if (len(options) != 1 or options[0].startswith('--') or
                not from_path):
            sys.exit('usage: spike_extract.py relink <root> --from OLDPATH')
        root = options[0]
        if not os.path.isdir(root):
            sys.exit('relink root is not a directory: %s' % root)
        try:
            count = relink_kiki_root(root, from_path, root)
        except OSError as error:
            sys.exit('could not relink %s: %s' % (root, error))
        print('relinked %d junction(s) under %s' % (count, root))
        return
    if len(original) >= 2 and original[1] == 'plan-import':
        options = original[2:]
        raw_cache, options = _take_value_option(options, '--raw-cache')
        image_member, options = _take_value_option(options, '--image-member')
        key_path, options = _take_value_option(options, '--key')
        if options.count('--json') > 1:
            sys.exit('--json may be passed only once')
        json_output = '--json' in options
        positional = [value for value in options if value != '--json']
        if len(positional) != 2 or any(
                value.startswith('--') for value in positional):
            sys.exit(
                'usage: spike_extract.py plan-import IMAGE DEST '
                '[--raw-cache IMAGE.raw] [--image-member NAME] '
                '[--key KEY] [--json]')
        report = plan_kiki_import(
            positional[0], positional[1], raw_cache, image_member, key_path)
        _print_import_plan(report, json_output)
        if not report['ready']:
            raise SystemExit(2)
        return
    if len(original) >= 2 and original[1] in ('inspect-root', 'inspect-library'):
        command = original[1]
        options = original[2:]
        json_output = '--json' in options
        positional = [value for value in options if value != '--json']
        if len(positional) != 1:
            sys.exit('usage: spike_extract.py %s <dir> [--json]' % command)
        if command == 'inspect-library':
            report = inspect_kiki_library(positional[0])
            _print_library_inspection(report, json_output)
            if report['error']:
                raise SystemExit(2)
            return
        report = inspect_kiki_root(positional[0])
        _print_root_inspection(report, json_output)
        if report['layout_status'] != 'complete':
            raise SystemExit(2)
        return
    raw_cache, argv = _take_value_option(original, '--raw-cache')
    image_member, argv = _take_value_option(argv, '--image-member')
    if len(argv) < 2:
        sys.exit(__doc__)
    try:
        temp_dir = _temporary_raw_parent(argv)
        with raw_image_path(
                argv[1], raw_cache, image_member, temp_dir=temp_dir) as image:
            sys.argv = list(argv)
            sys.argv[1] = image
            _main()
    finally:
        sys.argv = original


if __name__ == '__main__':
    try:
        main()
    except BrokenPipeError:                                    # `| head` etc.
        os.dup2(os.open(os.devnull, os.O_WRONLY), sys.stdout.fileno())
    except (ValueError, FileNotFoundError, IsADirectoryError) as e:
        sys.exit('error: %s' % e)                              # user error, not a crash
