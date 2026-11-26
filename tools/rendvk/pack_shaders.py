#!/usr/bin/env python3
"""Pack compiled SPIR-V modules into the rend-rewrite shader pack.

The format is described in Code/RendVk/Gfx/ShaderPack.h, which reads it. Called by the build
(Code/RendVk/RendVk.cmake):

    pack_shaders.py --compiler 2026.22.1 --output shaders.pak name=module.spv [...]
"""

import argparse
import struct
import sys
from pathlib import Path

MAGIC = b"BF2SPAK\0"
VERSION = 1
COMPILER_SIZE = 32
NAME_SIZE = 48
HEADER_SIZE = 8 + 4 + 4 + COMPILER_SIZE
ENTRY_SIZE = NAME_SIZE + 4 + 4
SPIRV_MAGIC = 0x07230203


def fixed(text: str, size: int, what: str) -> bytes:
    data = text.encode("ascii")
    if len(data) >= size:
        sys.exit(f"pack_shaders: {what} '{text}' is longer than {size - 1} characters")
    return data.ljust(size, b"\0")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--compiler", required=True, help="slangc version that built the modules")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("modules", nargs="+", metavar="name=path")
    args = parser.parse_args()

    modules = []
    for spec in args.modules:
        name, sep, path = spec.partition("=")
        if not sep or not name:
            sys.exit(f"pack_shaders: expected name=path, got '{spec}'")
        if any(name == n for n, _ in modules):
            sys.exit(f"pack_shaders: module '{name}' given twice")
        data = Path(path).read_bytes()
        if len(data) < 20 or len(data) % 4 or struct.unpack_from("<I", data)[0] != SPIRV_MAGIC:
            sys.exit(f"pack_shaders: {path} is not a SPIR-V module")
        modules.append((name, data))

    out = bytearray()
    out += MAGIC
    out += struct.pack("<II", VERSION, len(modules))
    out += fixed(args.compiler, COMPILER_SIZE, "compiler version")
    offset = HEADER_SIZE + ENTRY_SIZE * len(modules)
    for name, data in modules:
        out += fixed(name, NAME_SIZE, "module name")
        out += struct.pack("<II", offset, len(data))
        offset += len(data)
    for _, data in modules:
        out += data

    args.output.parent.mkdir(parents=True, exist_ok=True)
    tmp = args.output.with_name(args.output.name + ".tmp")
    tmp.write_bytes(out)
    tmp.replace(args.output)
    return 0


if __name__ == "__main__":
    sys.exit(main())
