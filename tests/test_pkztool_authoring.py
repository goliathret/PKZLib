import random
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path


def run_tool(tool, directory, *args):
    result = subprocess.run(
        [str(tool), *args], cwd=directory, capture_output=True, text=True, check=True
    )
    return result.stdout


def png_chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def write_texture(path, width, height, seed):
    random_bytes = random.Random(seed)
    rows = b"".join(
        b"\0" + bytes(random_bytes.randrange(256) for _ in range(width * 4))
        for _ in range(height)
    )
    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    path.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + png_chunk(b"IHDR", header)
        + png_chunk(b"IDAT", zlib.compress(rows))
        + png_chunk(b"IEND", b"")
    )


def write_sources(directory):
    (directory / "first.txt").write_text("WELCOME\tThe lantern is ready.\n", encoding="utf-8")
    (directory / "last.txt").write_text("GOODBYE\tSee you at sunrise.\n", encoding="utf-8")
    (directory / "middle.tsv").write_text(
        "1\t0\tMiddle\t0\t0\t12345678\t0\t-1\tThe bridge is open.\n",
        encoding="utf-8",
    )
    write_texture(directory / "lantern.png", 96, 96, 17)
    write_texture(directory / "badge.png", 32, 16, 31)
    return (
        "strings first.txt First lang=1\n"
        "translation middle.tsv Middle lang=1\n"
        "strings last.txt lang=1\n"
        "texture Lantern png lantern.png\n"
        "texture Badge png badge.png\n"
        "window LanternCard type=1 rect=0.25,0.25,0.5,0.5 texture=Lantern\n"
        "package 0x7A1 OriginalSample\n"
    )


def main(tool):
    with tempfile.TemporaryDirectory() as temporary:
        directory = Path(temporary)
        manifest = directory / "original.manifest"
        source = write_sources(directory)
        manifest.write_text(source, encoding="utf-8")
        run_tool(tool, directory, "make", manifest.name, "original.pak")
        inspection = run_tool(tool, directory, "strings", "original.pak")
        names = [line.split()[1] for line in inspection.splitlines() if line.startswith("== ")]
        if names != ["First", "Middle", "OriginalSample"]:
            raise AssertionError(f"Unexpected string table order: {names}")

        manifest.write_text(source + "compress true\n", encoding="utf-8")
        run_tool(tool, directory, "make", manifest.name, "original.pkz")
        run_tool(tool, directory, "make", manifest.name, "second.pkz")
        run_tool(tool, directory, "unpack", "original.pkz", "expanded.pak")
        if (directory / "expanded.pak").read_bytes() != (directory / "original.pak").read_bytes():
            raise AssertionError("Compressed output does not contain the same authored package")
        if (directory / "second.pkz").read_bytes() != (directory / "original.pkz").read_bytes():
            raise AssertionError("Repeated authoring produced different PKZ bytes")
        run_tool(tool, directory, "roundtrip", "original.pkz")
        for texture, width, height in [("Lantern", 96, 96), ("Badge", 32, 16)]:
            path = f"extracted-{texture}.png"
            run_tool(tool, directory, "texture", "original.pkz", texture, path)
            size = struct.unpack_from(">II", (directory / path).read_bytes(), 16)
            if size != (width, height):
                raise AssertionError(f"Unexpected size for {texture}: {size}")
        hud = run_tool(tool, directory, "hud", "original.pkz", "LanternCard")
        if "== LanternCard" not in hud or "2d: texture Lantern" not in hud:
            raise AssertionError("Authored HUD window did not resolve its texture")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve())
