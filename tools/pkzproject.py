#!/usr/bin/env python3
"""Lossless EOT Xbox 360 package projects, using pkztool for BUCompress."""
import argparse
import hashlib
import json
import struct
import subprocess
import tempfile
from pathlib import Path

from pkzfields import MAGIC_BUCOMPRESS, Package


def digest(data):
    return hashlib.sha256(data).hexdigest()


def shader_ranges(payload):
    # Geo_MaterialInfo stores Xenos containers followed by microcode.
    cursor = 0
    while True:
        start = payload.find(bytes.fromhex("102a11"), cursor)
        if start < 0:
            return
        cursor = start + 1
        if start + 12 > len(payload) or payload[start + 3] not in (0, 1):
            continue
        header, code = struct.unpack_from(">II", payload, start + 4)
        end = start + header + code
        if header >= 36 and code and end <= len(payload):
            yield start, end
            cursor = end


def extract(tool, source, project, shaders=None):
    with source.open("rb") as stream:
        compressed = stream.read(4) == MAGIC_BUCOMPRESS
    with tempfile.TemporaryDirectory() as tmp:
        raw = Path(tmp) / "input.pak"
        subprocess.run([tool, "unpack", source, raw], check=True)
        data = raw.read_bytes()
    package = Package(data)
    if not package.roots or package.tail_offset != len(data):
        raise ValueError("expected complete big-endian chunk trees without trailing data")
    project.mkdir(parents=True, exist_ok=False)

    variants = {}

    def export(chunk):
        chunk_id, version, flags = struct.unpack_from(">IHH", data, chunk.offset)
        if chunk.header_size != 12 or flags not in (0, 1):
            raise ValueError(f"unsupported header at {chunk.offset:#x}")
        node = dict(id=chunk_id, version=version)
        if chunk.has_children:
            node["children"] = [export(child) for child in chunk.children]
        else:
            name = f"{chunk.offset:08x}-{chunk_id:08x}.bin"
            payload = bytearray(data[chunk.payload_offset:chunk.end])
            if shaders and chunk_id == 0x331:
                for start, end in shader_ranges(payload):
                    key = digest(payload[start:end])
                    variants[key] = None
                    node.setdefault("shaders", []).append(dict(offset=start, size=end-start, sha256=key))
                    payload[start:end] = bytes(end-start)
            (project / name).write_bytes(payload)
            node.update(file=name, size=chunk.payload_size)
        return node

    manifest = dict(format="eot-be-v1", compressed=compressed,
                    sha256=digest(source.read_bytes()), raw_sha256=digest(data),
                    roots=[export(root) for root in package.roots])
    if variants:
        for path in shaders.glob("*.bin"):
            key = digest(path.read_bytes())
            if key in variants:
                variants[key] = path.name
        if None in variants.values():
            raise ValueError("shader library is missing required variants")
        manifest["variants"] = variants
    (project / "project.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf8")


def build(tool, project, output, shaders=None, logic=False):
    manifest = json.loads((project / ("logic-project.json" if logic else "project.json")).read_text(encoding="utf8"))
    if manifest["format"] != "eot-be-v1" or type(manifest["compressed"]) is not bool:
        raise ValueError("unsupported package format")
    data = bytearray()

    variants = {}
    for key, name in manifest.get("variants", {}).items():
        if not shaders or (shaders / name).resolve().parent != shaders.resolve():
            raise ValueError("supply --shaders with the original variant directory")
        variant = (shaders / name).read_bytes()
        if digest(variant) != key:
            raise ValueError(f"shader mismatch for {name}")
        variants[key] = variant

    def emit(node):
        offset = len(data)
        container = "children" in node
        data.extend(struct.pack(">IHHI", node["id"], node["version"], container, 0))
        if container:
            for child in node["children"]:
                emit(child)
        else:
            path = (project / (node["logic"] if "logic" in node else node["file"])).resolve()
            if path.parent != project.resolve():
                raise ValueError("payload must be inside project")
            if "logic" in node:
                from pkzlogic import encode
                payload = bytearray(encode(json.loads(path.read_text(encoding="utf8"))))
            else:
                payload = bytearray(path.read_bytes())
            if len(payload) != node["size"]:
                raise ValueError(f"resizing {path.name} can invalidate resource offsets")
            for slot in node.get("shaders", []):
                start = slot["offset"]
                end = start + slot["size"]
                variant = variants[slot["sha256"]]
                if start < 0 or end > len(payload) or len(variant) != slot["size"] or any(payload[start:end]):
                    raise ValueError("invalid shader slot")
                payload[start:end] = variant
            data.extend(payload)
        struct.pack_into(">I", data, offset + 8, len(data) - offset - 12)

    for root in manifest["roots"]:
        emit(root)
    if digest(data) != manifest["raw_sha256"]:
        raise ValueError("rebuilt chunk data differs from the extracted package")
    if manifest["compressed"]:
        with tempfile.TemporaryDirectory() as tmp:
            raw, packed = Path(tmp) / "rebuilt.pak", Path(tmp) / "rebuilt.pkz"
            raw.write_bytes(data)
            subprocess.run([tool, "pack", raw, packed, "1"], check=True)
            data = packed.read_bytes()
    if digest(data) != manifest["sha256"]:
        raise ValueError("container mismatch with EOT compression settings")
    with output.open("xb") as stream:
        stream.write(data)
    print(f"{output}  {len(data)} bytes  SHA256 {digest(data)}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tool", default="pkztool")
    parser.add_argument("--logic", action="store_true")
    parser.add_argument("--shaders", type=Path)
    parser.add_argument("action", choices=("extract", "build"))
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    try:
        if args.action == "extract":
            extract(args.tool, args.source, args.destination, args.shaders)
        else:
            build(args.tool, args.source, args.destination, args.shaders, args.logic)
    except (ValueError, OSError, KeyError, struct.error, subprocess.CalledProcessError) as error:
        parser.error(str(error))
