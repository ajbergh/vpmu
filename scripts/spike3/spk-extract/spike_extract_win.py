#!/usr/bin/env python3
"""Windows driver for spike_extract.py's extraction commands.

spike_extract.py recreates card symlinks with os.symlink. This driver runs
the tool unmodified with two shims:

- os.symlink writes the link text as a stub file and records it, regardless
  of Developer Mode or elevation. After extraction every stub is resolved: file targets
  become real copies, directory targets become NTFS junctions, and chains
  iterate to fixpoint. Unresolvable stubs (targets on tmpfs mounts such as
  /run or /proc) are reported and left in place -- the same paths dangle
  after a POSIX extraction too.
- materialize_state() is guarded so a mutable namespace laid down as a
  stub is cleared before the original routine runs; it expects a symlink
  or a directory there, never a regular file.

Usage is identical to the underlying tool:

    python spike_extract_win.py IMAGE extractall ./out [--kiki]
        [--key FILE] [--raw-cache IMAGE.raw] [--image-member NAME]

One deliberate difference from a POSIX extraction: symlinked loaders
(lib/ld-linux*.so.*) come out as real file copies, which is what the
portable harness's secure-open requires of a sysroot.
"""

import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

pending = {}


def extended_path(path):
    """Return an absolute Win32 extended-length path for filesystem I/O."""
    absolute = os.path.abspath(path)
    if absolute.startswith("\\\\?\\"):
        return absolute
    if absolute.startswith("\\\\"):
        return "\\\\?\\UNC\\" + absolute[2:]
    return "\\\\?\\" + absolute


def extend_destination(argv):
    """Apply extended-length syntax to an extraction destination in-place."""
    if len(argv) < 4 or argv[2] != "extractall":
        return
    options_with_values = {"--key", "--raw-cache", "--image-member"}
    i = 3
    while i < len(argv):
        if argv[i] in options_with_values:
            i += 2
        elif argv[i].startswith("--"):
            i += 1
        else:
            argv[i] = extended_path(argv[i])
            return


def canonical_path(path):
    """Return one stable Windows identity for an existing path or parent."""
    return os.path.normcase(os.path.realpath(os.path.abspath(path)))


def native_link_path(src):
    """Translate a POSIX link target, rejecting unrepresentable components."""
    # Ext permits a literal backslash in a filename, but Windows treats it as
    # a separator. Leave such links as inert stubs rather than changing their
    # meaning or allowing an apparent child path to escape the extraction root.
    if '\\' in src:
        return src.startswith('/'), None
    absolute = src.startswith('/')
    normalized = os.path.normpath(src.replace('/', os.sep))
    components = normalized.lstrip('/\\').split(os.sep)
    for component in components:
        if component in ('', '.'):
            continue
        if component == '..':
            continue
        if (component[-1] in ' .' or
                any(ord(char) < 32 or char in '<>:"\\|?*'
                    for char in component)):
            return absolute, None
        stem = component.split('.', 1)[0].upper()
        if (stem in {'CON', 'PRN', 'AUX', 'NUL', 'CLOCK$'} or
                (len(stem) == 4 and stem[:3] in {'COM', 'LPT'} and
                 stem[3] in '123456789')):
            return absolute, None
    return absolute, normalized


def stub_symlink(src, dst, target_is_directory=False, *, dir_fd=None):
    if dir_fd is not None:
        raise NotImplementedError("dir_fd is not supported by the Windows extractor")
    with open(dst, "x", encoding="utf-8") as fh:
        fh.write(src)
    pending[canonical_path(dst)] = src


def guard_materialize_state(se):
    original = se.materialize_state

    def materialize_state(dest):
        for rel in se.MUTABLE_NS:
            path = canonical_path(se.join_guest_path(dest, rel))
            if path in pending and os.path.isfile(path):
                os.remove(path)
                del pending[path]
        original(dest)

    se.materialize_state = materialize_state


def dest_dir(argv):
    positional, i = [], 3
    while i < len(argv):
        arg = argv[i]
        if arg in ("--key", "--raw-cache", "--image-member"):
            i += 2
            continue
        if arg.startswith("--"):
            i += 1
            continue
        positional.append(arg)
        i += 1
    if argv[2] == "extractall":
        return positional[0] if positional else None
    if argv[2] == "dump":
        return positional[-1] if positional else None
    return None


def output_is_partitioned(argv):
    return len(argv) > 2 and argv[2] == "extractall" and "--kiki" not in argv


def target_root(dst, out_dir, partitioned_output):
    if not partitioned_output:
        return out_dir
    relative = os.path.relpath(dst, out_dir)
    return os.path.join(out_dir, relative.split(os.sep, 1)[0])


def resolved_link_target(dst, src, out_dir, partitioned_output):
    root = canonical_path(target_root(dst, out_dir, partitioned_output))
    absolute, native_src = native_link_path(src)
    if native_src is None:
        return None
    if absolute:
        target = os.path.join(root, native_src.lstrip("/\\"))
    else:
        target = os.path.join(os.path.dirname(dst), native_src)
    target = canonical_path(os.path.normpath(target))
    try:
        contained = os.path.commonpath((root, target)) == root
    except ValueError:
        contained = False
    if not contained:
        return None
    return target


def resolve_stubs(out_dir, partitioned_output):
    import _winapi
    import spike_extract

    progress = True
    while progress:
        progress = False
        for dst in list(pending):
            if not os.path.isfile(dst):
                del pending[dst]
                continue
            src = pending[dst]
            # Card link targets are POSIX paths; Python 3.13+ ntpath.isabs()
            # no longer treats drive-less "/bin/..." as absolute on Windows.
            target = resolved_link_target(dst, src, out_dir, partitioned_output)
            if target is None:
                continue
            if os.path.isdir(target):
                os.remove(dst)
                # canonical_path keeps the destination's extended-length
                # prefix; CreateJunction adds its own, so strip first.
                _winapi.CreateJunction(
                    spike_extract.strip_extended_prefix(target), dst)
                del pending[dst]
                progress = True
            elif (os.path.isfile(target)
                  and canonical_path(target) not in pending):
                shutil.copyfile(target, dst)
                del pending[dst]
                progress = True
    for dst, src in sorted(pending.items()):
        print("unresolved link stub: %s -> %s" % (dst, src))
    return len(pending)


def main():
    if os.name != "nt":
        sys.exit("Windows-only driver; run spike_extract.py directly")
    argv = sys.argv
    if len(argv) < 3:
        sys.exit(__doc__)

    os.symlink = stub_symlink
    import spike_extract
    guard_materialize_state(spike_extract)

    sys.argv = ["spike_extract.py"] + argv[1:]
    extend_destination(sys.argv)
    spike_extract.main()

    dest = dest_dir(sys.argv)
    if dest and pending:
        unresolved = resolve_stubs(canonical_path(dest), output_is_partitioned(argv))
        print("link stubs resolved; %d left dangling" % unresolved)


if __name__ == "__main__":
    try:
        main()
    except BrokenPipeError:
        os.dup2(os.open(os.devnull, os.O_WRONLY), sys.stdout.fileno())
    except (ValueError, OSError) as error:
        sys.exit("error: %s" % error)
