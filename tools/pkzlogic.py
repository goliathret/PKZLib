"""Recover EOT Xbox logic records in a pkzproject extraction."""
import argparse
import json
import math
import struct
from pathlib import Path

from pkzfields import Package

# Parameter offsets start at fixedSize, after the outer hash.
# Layout hypotheses from deeot/include, checked against EOT Xbox records.
LAYOUTS = {
    "TimerTrigger": "showHud seconds:f expired:a stopped:a alternateClock progress:a",
    "CounterTrigger": "increment:a decrement:a steps:a clamp randomStart group",
    "MultiTimerTrigger": "startSeconds:f countUp steps:a",
    "Checkpoint": "checkpointId _ _ reachedOrReset:a reset:a reached:a unknownActions:a once:a",
    "RelayTrigger": "startsOn whileOff:a whileOn:a",
    "ZoneTrigger": "zone endOnTransition startDisabled watchedObject watchHero leave:a enter:a group",
    "SlammerTentacle": "_ _ _ actions18:a actions1c:a _ actions24:a",
    "SpikeTentacle": "_ _ _ _ thrust:a thrustEnd:a retract:a retractEnd:a "
                     "vortex0 vortex1 vortex2 fullReset direction pushObject pathfinding slam:a fxEnabled",
    "BaseSectionControl": "object3d object lightManager _ _ _ _ _ _ _ navObject _ control _ ambiance _ _ postInit:a",
    "TimedEvent": "time:f actions:a frames",
    "IndexEvent": "threshold actions:a",
    "EventBlock": "target argument:r",
}


def word(n):
    return f"0x{n:08x}"


def text(data):
    return data.split(b'\0', 1)[0].decode("ascii", errors="replace")


def catalog(paths):
    classes, logic, objects = {}, {}, {}
    for path in paths:
        data = path.read_bytes()
        for c in Package(data).walk():
            if c.chunk_id == 0x3f and c.version == 1:
                for key, name in struct.iter_unpack(">I64s", data[c.payload_offset:c.end]):
                    classes[word(key)] = text(name)
            elif c.chunk_id == 0x265 and c.version == 1 and c.payload_size == 68:
                name, key = struct.unpack_from(">64sI", data, c.payload_offset)
                logic[word(key)] = text(name)
            elif c.chunk_id == 0x138e and c.version == 5 and c.payload_size == 88:
                key, kind = struct.unpack_from(">II", data, c.payload_offset)
                if 0x101 <= kind <= 0x108:
                    objects.setdefault(word(key), set()).add(text(data[c.payload_offset+24:c.end]))
        del data
    return classes, logic, {k: sorted(v) for k, v in objects.items()}


def interpret(raw, kind, offset):
    labels = LAYOUTS.get(kind, "").split()
    fields = {}
    for i, (value,) in enumerate(struct.iter_unpack(">I", raw)):
        label = labels[i] if i < len(labels) else "_"
        key, _, form = label.partition(":")
        if key == "_":
            key = f"field_{12+4*i:02x}"
        if form in ("a", "r"):
            fields[key] = dict(relative=value >> 16, count=value & 65535,
                               destination=word(offset + 12 + i*4 + (value >> 16)))
        elif form == "f":
            number = struct.unpack(">f", struct.pack(">I", value))[0]
            fields[key] = number if math.isfinite(number) else word(value)
        else:
            fields[key] = word(value)
    return fields


def decode_params(data, classes, objects):
    checksum, fixed, key, total = struct.unpack_from(">4I", data)
    if not (12 <= fixed <= total and fixed % 4 == 0 and len(data) == 4 + ((total+3) & ~3)):
        raise ValueError("bad parameter sizes")
    kind = classes.get(word(key))
    # CRC32("Empty") is absent from Main's name table. Only infer it for
    # the header-only layout observed in HAnim_Events.
    if kind is None and key == 0xa90612c0 and fixed == total == 12:
        kind = "Empty"
    result = dict(hash=word(checksum), classId=word(key), parameterType=kind,
                  fields=interpret(data[16:4+fixed], kind, 0), records=[],
                  padding=data[4+total:].hex())
    if kind in ("VOContext", "HUDSavingData") and fixed >= 16:
        relative, count = struct.unpack_from(">HH", data, 16)
        if 12 + relative == fixed and fixed + count * 4 == total:
            result["values"] = [word(x) for x, in struct.iter_unpack(">I", data[4+fixed:4+total])]
            result["unparsed"] = ""
            return result
    cursor = fixed
    while cursor + 12 <= total:
        size, tag, unknown = struct.unpack_from(">III", data, cursor+4)
        name = classes.get(word(tag))
        if not name or size < 12 or size % 4 or cursor + size > total:
            break
        fields = interpret(data[cursor+16:cursor+4+size], name, cursor)
        record = dict(offset=word(cursor), type=name, classId=word(tag), unknown=word(unknown), fields=fields)
        if name == "EventBlock" and "target" in fields:
            record["targetNames"] = objects.get(fields["target"], [])
        result["records"].append(record)
        cursor += size
    result["unparsed"] = data[4+cursor:4+total].hex()
    by_offset = {r["offset"]: r for r in result["records"]}
    for record in result["records"]:
        if record["type"] == "EventBlock" and "argument" in record["fields"]:
            at = record["fields"]["argument"]["destination"]
            record["action"] = by_offset.get(at, {}).get("type")
            # Some layouts interleave scalar arrays and nested records. A
            # relative pointer may still identify a typed action in the tail.
            pos = int(at, 16)
            if record["action"] is None and cursor <= pos <= total - 12:
                stride, tag = struct.unpack_from(">II", data, 4 + pos)
                action = classes.get(word(tag))
                if (action and action.endswith("Action") and 12 <= stride <= total - pos
                        and not stride % 4):
                    record["action"] = action
                    record["actionInTail"] = True
    return result


def encode_fields(fields):
    buf = bytearray()
    for value in fields.values():
        if isinstance(value, dict):
            buf.extend(struct.pack(">HH", value["relative"], value["count"]))
        elif isinstance(value, (int, float)):
            buf.extend(struct.pack(">f", value))
        else:
            buf.extend(struct.pack(">I", int(value, 16)))
    return buf


def encode(record):
    if record["format"] == "frequency-v2":
        return struct.pack(">I", int(record["logicId"], 16)) + encode_fields(record["fields"])
    if record["format"] != "parameters-v6":
        raise ValueError("unsupported logic format")
    fields = encode_fields(record["fields"])
    extra = bytearray()
    for child in record["records"]:
        if int(child["offset"], 16) != 12 + len(fields) + len(extra):
            raise ValueError("unexpected parameter record offset")
        payload = encode_fields(child["fields"])
        extra.extend(struct.pack(">III", 12+len(payload), int(child["classId"], 16),
                                 int(child["unknown"], 16)))
        extra.extend(payload)
    for value in record.get("values", []):
        extra.extend(struct.pack(">I", int(value, 16)))
    extra.extend(bytes.fromhex(record["unparsed"]))
    fixed = 12 + len(fields)
    return (struct.pack(">4I", int(record["hash"], 16), fixed, int(record["classId"], 16),
                        fixed + len(extra)) + fields + extra + bytes.fromhex(record["padding"]))


def events(record):
    """Resolve named arrays to steps and actions without executing the DLL."""
    children = {int(r["offset"], 16): r for r in record["records"]}
    routes = {}

    def walk(fields, prefix, depth):
        for key, array in fields.items():
            if not isinstance(array, dict) or not array["count"]:
                continue
            at = int(array["destination"], 16)
            for _ in range(array["count"]):
                child = children.get(at)
                if not child:
                    break
                args = child["fields"]
                if child["type"] == "EventBlock":
                    routes[child["offset"]] = prefix + key
                elif child["type"] in ("IndexEvent", "TimedEvent") and depth == 0:
                    value = args.get("threshold", args.get("time"))
                    if "threshold" in args:
                        value = int(value, 16)
                    unit = ""
                    if "frames" in args:
                        unit = " frames" if int(args["frames"], 16) else " seconds"
                    walk(args, f"{key}[{value}{unit}].", depth + 1)
                at += 12 + 4 * len(args)

    walk(record["fields"], "", 0)
    for child in record["records"]:
        if child["type"] != "EventBlock" or "target" not in child["fields"]:
            continue
        target = child["fields"]["target"]
        names = child.get("targetNames", [])
        if target == "0x80000001":
            names = ["self"]
        yield dict(when=routes.get(child["offset"], child["offset"]), action=child.get("action"),
                   target=target, candidates=names)


def recover(project, catalogs, factories):
    classes, logic, objects = catalog(catalogs)
    manifest = json.loads((project / "project.json").read_text())
    index = []

    def read(node):
        path = (project / node["file"]).resolve()
        if path.parent != project.resolve():
            raise ValueError("invalid project path")
        return path.read_bytes()

    def visit(node, owner=None, instance=None):
        if node["id"] == 0x138d:
            header = next((c for c in node["children"] if c["id"] == 0x138e and c["version"] == 5), None)
            if header:
                raw = read(header)
                owner = dict(id=word(int.from_bytes(raw[:4], "big")), name=text(raw[24:88]))
        if node["id"] == 0x1f6:
            instance = dict(owner=owner)
            index.append(instance)
        if "children" in node:
            for child in node["children"]:
                visit(child, owner, instance)
            return
        if node["id"] == 0x267 and node["version"] == 2 and instance is not None:
            raw = read(node)
            if len(raw) != 80:
                raise ValueError("bad frequency record")
            key = word(int.from_bytes(raw[:4], "big"))
            name = logic.get(key)
            fields = {}
            labels = ("unknown", "size", "value0", "value1", "value2", "value3", "value4", "value5", "value6")
            for i, (val,) in enumerate(struct.iter_unpack(">I", raw[4:])):
                label = "tail" if i == 18 else f"group{i//9}_{labels[i % 9]}"
                fields[label] = word(val)
            record = dict(format="frequency-v2", logicId=key, runtimeClass=name, fields=fields)
            instance.update(runtimeClass=name, logicId=key, factory=factories.get(name))
        elif node["id"] == 0x1391 and node["version"] == 6:
            raw = read(node)
            record = dict(format="parameters-v6", **decode_params(raw, classes, objects))
            if instance is not None:
                instance["events"] = list(events(record))
                instance.update(parameterType=record["parameterType"], parameters=node["file"]+".json")
        else:
            return
        if encode(record) != raw:
            raise ValueError(f"logic roundtrip failed for {node['file']}")
        filename = node.pop("file") + ".json"
        node["logic"] = filename
        with (project / filename).open("x", encoding="utf8") as handle:
            json.dump(record, handle, indent=2)

    for root in manifest["roots"]:
        visit(root)
    for name, content in [("logic-index.json", index), ("logic-project.json", manifest)]:
        with (project / name).open("x", encoding="utf8") as handle:
            json.dump(content, handle, indent=2)
    print(project.name, len(index), "logic instances")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    parser.add_argument("catalogs", nargs="+", type=Path)
    parser.add_argument("--factories", type=Path)
    args = parser.parse_args()
    recover(args.project, args.catalogs, json.loads(args.factories.read_text()) if args.factories else {})
