"""Build a smaller local Apple silicon executable without changing the codec."""

import struct
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory


def require(condition, message):
    if not condition:
        sys.exit("silpack_compact: " + message)


def runtime_image(data):
    """Keep the Mach-O layout, mapped bytes and loader inputs for comparison."""
    magic, cpu, _, kind, count, size, _, _ = struct.unpack_from("<8I", data)
    require((magic, cpu, kind) == (0xfeedfacf, 0x100000c, 2),
            "expected a single arm64 Mach-O executable")
    offset, end = 32, 32 + size
    require(end <= len(data), "truncated Mach-O header")
    commands = []
    linkedit = None
    fixups = None
    for _ in range(count):
        require(offset + 8 <= end, "missing load command")
        tag, length = struct.unpack_from("<II", data, offset)
        require(8 <= length <= end - offset, "invalid load command")
        cmd = data[offset:offset + length]
        offset += length
        if tag == 0x19 and cmd[8:24].rstrip(b"\0") == b"__LINKEDIT":
            # Only the virtual and file sizes of this segment may change.
            linkedit, = struct.unpack_from("<Q", cmd, 40)
            cmd = cmd[:32] + cmd[40:48] + cmd[56:]
        elif tag in (0x80000034, 0x26, 0x29):
            # Chained fixups, function starts and data-in-code records.
            start, size = struct.unpack_from("<II", cmd, 8)
            require(start + size <= len(data), "truncated link-edit data")
            if tag == 0x80000034:
                fixups = cmd, data[start:start + size]
            cmd = cmd[:8], data[start:start + size]
        elif tag in (0x2, 0xb, 0x1b, 0x1d, 0x80000033):
            # Symbol tables, UUID, signature and export trie are repackaged.
            cmd = cmd[:8]
        commands.append(cmd)
    require(offset == end and linkedit is not None and end < linkedit <= len(data),
            "unexpected Mach-O layout")
    require(fixups and fixups[1], "expected chained fixups")
    # Includes every section and padding before __LINKEDIT.
    return data[:32], commands, data[end:linkedit], fixups


def build(action, original, *paths):
    output = paths[-1]
    output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=output.parent) as work:
        reference = Path(work) / "reference"
        subprocess.run(["/usr/bin/strip", "-o", reference, original], check=True)
        if action == "exports":
            staged = Path(work) / "exports.txt"
            names = subprocess.check_output(["/usr/bin/nm", "-Ugj", reference])
            require(b"__mh_execute_header" in names.splitlines(), "missing executable header")
            staged.write_bytes(names)
        elif action == "package":
            linked, output = paths
            staged = Path(work) / "silpack"
            subprocess.run(["/usr/bin/strip", "-o", staged, linked], check=True)
            subprocess.run(["/usr/bin/codesign", "-s", "-", "-f", "-i", "silpack",
                            "-P", "16384", "--signature-size", "1", staged], check=True)
            subprocess.run(["/usr/bin/codesign", "--verify", "--strict", staged], check=True)
            before, after = original.read_bytes(), staged.read_bytes()
            require(runtime_image(before) == runtime_image(after),
                    "compact link changed the code, data, layout or loader inputs")
            symbols = ["/usr/bin/nm", "-Ugn"]
            require(subprocess.check_output(symbols + [reference]) ==
                    subprocess.check_output(symbols + [staged]), "retained symbols changed")
            require(len(after) < len(before), "no size reduction")
            print(f"silpack: {len(before):,} -> {len(after):,} bytes")
        else:
            sys.exit("expected exports or package")
        staged.replace(output)


if __name__ == "__main__":
    build(sys.argv[1], *map(Path, sys.argv[2:]))
