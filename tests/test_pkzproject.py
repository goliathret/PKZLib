"""Test lossless projects without any game data."""
import json
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from pkzproject import build, extract


def chunk(key, flags, data):
    return struct.pack(">IHHI", key, 1, flags, len(data)) + data


def test(tool, root):
    library = root / "shaders"
    library.mkdir()
    variant = struct.pack(">III", 0x102A1101, 36, 4) + bytes(24) + b"test"
    shader = library / "variant.bin"
    shader.write_bytes(variant)
    material = chunk(0x331, 0, b"head" + variant * 2 + b"tail")
    raw = root / "raw.pkz"
    raw.write_bytes(chunk(1, 1, chunk(2, 1, b"") + material))
    compressed = root / "compressed.pkz"
    subprocess.run([tool, "pack", raw, compressed], check=True)
    for source in (raw, compressed):
        project = root / source.stem
        extract(tool, source, project, library)
        manifest = json.loads((project / "project.json").read_text())
        assert len(manifest["variants"]) == 1
        leaf = manifest["roots"][0]["children"][1]
        assert (project / leaf["file"]).read_bytes() == b"head" + bytes(80) + b"tail"
        output = project / "result.pkz"
        build(tool, project, output, library)
        assert output.read_bytes() == source.read_bytes()
        shader.write_bytes(bytes(40))
        try:
            build(tool, project, root / "bad.pkz", library)
        except ValueError as error:
            assert "shader mismatch" in str(error)
        else:
            raise AssertionError("accepted modified shader")
        assert not (root / "bad.pkz").exists()
        shader.write_bytes(variant)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        test(sys.argv[1], Path(tmp))
