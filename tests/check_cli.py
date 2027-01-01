"""Exercise the standalone CLI, including errors that may terminate the process."""

import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory


def member(name, contents=b""):
    # Octal fields and checksum layout used by the Samba header codec.
    name = b"samba-2.2.3a/" + name
    header = bytearray(512)
    header[:len(name)] = name
    header[100:107] = b"0000000"
    header[124:135] = b"%011o" % len(contents)
    header[136:147] = b"00000000000"
    header[156] = ord("5" if name.endswith(b"/") else "0")
    header[148:156] = b" " * 8
    header[148:155] = b"%06o\0" % sum(header)
    return header + contents + bytes(-len(contents) % 512)


def check(program, directory):
    def run(*args, status=0):
        result = subprocess.run([program, *args], capture_output=True, timeout=60)
        if result.returncode != status or (status and not result.stderr):
            raise RuntimeError(args, result.returncode, result.stderr)

    source = directory / "original"
    archive = directory / "archive"
    output = directory / "output"
    run(status=2)
    run("c", source, archive, status=1)
    for damaged in (b"", b"\x80\0", b"\x0f", b"\x80" * 11):
        archive.write_bytes(damaged)
        run("d", archive, output, status=1)
        if output.exists():
            raise RuntimeError("failed decode created output")

    # Some perfectly valid tar files cannot be represented by the specialized
    # codec. Detection must fall back to the generic codec and preserve them.
    alphabet = member(b"source/codepages/UnicodeData-Latest.txt",
                      b"0041;LATIN CAPITAL LETTER A;Lu;0;L;;;;;N;;;;0061;\n")
    for path, data, kind in [
        (b"ordinary.c", b"int n;\n", 5),
        (b"test\nname", b"123", 0),
        (b"<test", b"123", 0),
        (b"test<name", b"123", 5),
        (b"", b"", 0),
        (b"docs/manpages/X.pdf", b"simple", 0),
        (b"x.pdf", b"=\n", 0),
        (b"x.pdf", b"plain\n", 5),
        (b"docs/manpages/test.5", b"simple\n", 5),
    ]:
        tar = member(b"") + member(path, data) + alphabet + bytes(1024)
        source.write_bytes(tar)
        run("c", source, archive)
        if archive.read_bytes()[0] & 15 != kind:
            raise RuntimeError("wrong format", path, kind)
        run("d", archive, output, "1", status=1)
        if output.exists():
            raise RuntimeError("output limit ignored", path)
        run("d", archive, output)
        if output.read_bytes() != tar:
            raise RuntimeError("round trip failed", path)
        output.unlink()
        if kind:
            # -g skips the specialized codecs. Decoding needs no option.
            run("-g", "c", source, archive)
            if archive.read_bytes()[0] & 15:
                raise RuntimeError("-g used a specialized codec", path)
            run("d", archive, output)
            if output.read_bytes() != tar:
                raise RuntimeError("generic round trip failed", path)
            output.unlink()
            run("-g", "d", archive, output, status=2)
        print(f"{path!r} passed with format {kind}", flush=True)


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        check(Path(sys.argv[1]).resolve(), Path(folder))
