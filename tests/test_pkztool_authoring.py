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


def write_flat(path, width, height, color):
    row = b"\0" + bytes(color) * width
    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    path.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + png_chunk(b"IHDR", header)
        + png_chunk(b"IDAT", zlib.compress(row * height))
        + png_chunk(b"IEND", b"")
    )


def read_png(path):
    """The pixels of an RGBA picture that is not interlaced."""
    data = path.read_bytes()
    width, height, depth, kind = struct.unpack_from(">IIBB", data, 16)
    if (depth, kind) != (8, 6):
        raise AssertionError(f"{path} is no RGBA picture")
    packed, at = b"", 8
    while at < len(data):
        size = struct.unpack_from(">I", data, at)[0]
        if data[at + 4 : at + 8] == b"IDAT":
            packed += data[at + 8 : at + 8 + size]
        at += size + 12
    raw, stride, rows = zlib.decompress(packed), width * 4, []
    for y in range(height):
        kind = raw[y * (stride + 1)]
        row = bytearray(raw[y * (stride + 1) + 1 : (y + 1) * (stride + 1)])
        above = rows[-1] if rows else bytes(stride)
        for x in range(stride):
            a = row[x - 4] if x >= 4 else 0
            b = above[x]
            c = above[x - 4] if x >= 4 else 0
            nearest = min((abs(b - c), 0, a), (abs(a - c), 1, b), (abs(a + b - 2 * c), 2, c))[2]
            row[x] = (row[x] + [0, a, b, (a + b) // 2, nearest][kind]) & 255
        rows.append(bytes(row))
    return width, height, rows


def pixel(picture, x, y):
    return tuple(picture[2][y][x * 4 : x * 4 + 4])


def expect_near(what, color, wanted, tolerance=6):
    if any(abs(a - b) > tolerance for a, b in zip(color, wanted)):
        raise AssertionError(f"{what} is {color}, not {wanted}")


def test_pictures(tool, directory):
    write_flat(directory / "red.png", 64, 64, (200, 0, 0, 255))
    write_flat(directory / "bumps.png", 64, 64, (40, 180, 255, 255))
    write_flat(directory / "raised.png", 40, 20, (0, 200, 0, 255))
    write_flat(directory / "pressed.png", 40, 16, (0, 0, 200, 255))
    write_flat(directory / "plate.png", 64, 64, (0, 200, 200, 255))
    (directory / "icons").mkdir()
    write_flat(directory / "icons" / "1.png", 64, 64, (200, 0, 0, 255))
    write_flat(directory / "icons" / "3.png", 128, 128, (0, 0, 200, 255))
    (directory / "pictures.manifest").write_text(
        "package 0x7A2 Pictures\n"
        "texture Color png red.png dxt1 mips=3 size=128x128\n"
        "texture Bumps png bumps.png normal mips=2\n"
        "texture Icons atlas 2 4 icons cell=32 last=plate.png\n"
        "texture Key key raised.png pressed.png 64 32 4 24 dxt5\n",
        encoding="utf-8",
    )
    report = run_tool(tool, directory, "make", "pictures.manifest", "pictures.pkz")
    for line in ["128x128 DXT1", "64x64 DXT4_5", "64x64 8_8_8_8"]:
        if line not in report:
            raise AssertionError(f"No texture is {line}: {report}")

    def extract(name):
        run_tool(tool, directory, "texture", "pictures.pkz", name, f"{name}.png")
        return read_png(directory / f"{name}.png")

    expect_near("The colour", pixel(extract("Color"), 60, 60), (200, 0, 0, 255))
    # The game has X of a normal map in alpha and Y in green.
    expect_near("The normal map", pixel(extract("Bumps"), 30, 30), (255, 180, 0, 40))
    icons = extract("Icons")
    expect_near("The first icon", pixel(icons, 16, 16), (200, 0, 0, 255))
    expect_near("The missing icon", pixel(icons, 48, 16), (0, 0, 0, 0))
    expect_near("The third icon", pixel(icons, 16, 48), (0, 0, 200, 255))
    expect_near("The last icon", pixel(icons, 48, 48), (0, 200, 200, 255))
    key = extract("Key")
    if key[:2] != (64, 64):
        raise AssertionError(f"The key has the size {key[:2]}")
    expect_near("The raised key", pixel(key, 32, 12), (0, 200, 0, 255))
    expect_near("The pressed key", pixel(key, 32, 32 + 16), (0, 0, 200, 255))
    expect_near("What is over the pressed key", pixel(key, 32, 32 + 4), (0, 0, 0, 0))


def test_texts(tool, directory):
    (directory / "menu.txt").write_text("PLAY\tPlay\nQUIT\tQuit\n", encoding="utf-8")
    (directory / "menu.fr.txt").write_text("QUIT\tQuitter\n", encoding="utf-8")
    (directory / "achievements.toml").write_text(
        '[[achievements]]\nid = 7\nlabel = "First \\"Light\\""\ndescription = "Lit the lantern"\n'
        'unachieved_description = "Light the lantern"\n',
        encoding="utf-8",
    )
    manifest = directory / "texts.manifest"
    manifest.write_text(
        "package 0x7A3 Texts\n"
        "strings menu.txt Menu lang=1\n"
        "strings menu.fr.txt Menu lang=2 base=menu.txt\n"
        "strings menu.txt All achievements=achievements.toml prefix=ACH_\n",
        encoding="utf-8",
    )
    run_tool(tool, directory, "make", "texts.manifest", "texts.pkz")
    tables = run_tool(tool, directory, "strings", "texts.pkz").split("== ")[1:]
    for table, texts in zip(
        tables, [['"Play"', '"Quit"'], ['"Play"', '"Quitter"'], ["Light the lantern", '"Quit"']]
    ):
        places = [table.find(text) for text in texts]
        if -1 in places or places != sorted(places):
            raise AssertionError(f"Expected {texts} in this order: {table}")

    (directory / "menu.fr.txt").write_text("QUIR\tQuitter\n", encoding="utf-8")
    result = subprocess.run(
        [str(tool), "make", manifest.name, "wrong.pkz"], cwd=directory, capture_output=True
    )
    if result.returncode == 0:
        raise AssertionError("A translation of an unknown text was taken")


def test_buttons(tool, directory):
    (directory / "art").mkdir()
    write_flat(directory / "art" / "a.png", 40, 40, (200, 0, 0, 255))
    write_flat(directory / "art" / "key.png", 60, 40, (0, 200, 0, 255))
    (directory / "buttons.txt").write_text(
        "sheet 256 2\nink 0.04 0.72 0.90\nslot 00 36 35\nset pad\ncell 00 a\ncaps\ncap K key\n",
        encoding="utf-8",
    )
    (directory / "buttons.manifest").write_text(
        "package 0x7A4 Buttons\nbuttons Sheet Cells IC_ buttons.txt art dxt5\n", encoding="utf-8"
    )
    report = run_tool(tool, directory, "make", "buttons.manifest", "buttons.pkz")
    if "Cells" not in report or "Sheet" not in report:
        raise AssertionError(f"The buttons are not there: {report}")
    run_tool(tool, directory, "texture", "buttons.pkz", "Sheet", "sheet.png")
    sheet = read_png(directory / "sheet.png")
    colors = {pixel(sheet, x, y) for y in range(sheet[1]) for x in range(sheet[0])}
    for wanted in [(200, 0, 0), (0, 200, 0)]:
        if not any(
            color[3] > 250 and all(abs(a - b) < 7 for a, b in zip(color, wanted))
            for color in colors
        ):
            raise AssertionError(f"The sheet has no {wanted}")


def main(tool):
    with tempfile.TemporaryDirectory() as temporary:
        for test in [test_pictures, test_texts, test_buttons]:
            directory = Path(temporary) / test.__name__
            directory.mkdir()
            test(tool, directory)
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
