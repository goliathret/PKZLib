"""Author trigger changes for big-endian EOT packages. Write a separate file."""
import argparse
import json
import math
import struct
import subprocess
import tempfile
from pathlib import Path

from pkzfields import MAGIC_BUCOMPRESS, Package
from pkzlogic import catalog, decode_params, encode, events, text, word

# Only no-argument actions whose receivers are known. Targets stay package-local.
RECEIVERS = {
    "PreSpawnSpawnerAction": ("Spawner",),
    "DespawnEnemyAction": ("Spawner",),
    "KillEnemyAction": ("Spawner",),
    "RegisterSpiderSenseSpawnerAction": ("Spawner",),
    "UnregisterSpiderSenseSpawnerAction": ("Spawner",),
    "GoAggressiveAction": ("Spawner",),
    "StartSpawnerAction": ("Spawner",),
    "StartArenaControllerAction": ("ArenaController",),
    "StopArenaControllerAction": ("ArenaController",),
    "ResetArenaControllerAction": ("ArenaController",),
    "DeactivateArenaControllerAction": ("ArenaController",),
    "PreSpawnArenaControllerAction": ("ArenaController",),
    "StartTimerTriggerAction": ("TimerTrigger", "MultiTimerTrigger"),
    "StopTimerTriggerAction": ("TimerTrigger", "MultiTimerTrigger"),
    "IncrementCounterTriggerAction": ("CounterTrigger",),
    "DecrementCounterTriggerAction": ("CounterTrigger",),
    "ResetCounterTriggerAction": ("CounterTrigger",),
    "EnableRelayTriggerAction": ("RelayTrigger",),
    "LockRelayTriggerAction": ("RelayTrigger",),
    "UnlockRelayTriggerAction": ("RelayTrigger",),
    "EnableZoneTriggerAction": ("ZoneTrigger",),
    "DisableZoneTriggerAction": ("ZoneTrigger",),
}
# Fixed size and array descriptors, in allocation order.
TRIGGERS = {
    "PatrolPoint": (48, {"onMessage7a3b4ea9": 36}),
    "Spawner": (92, {"onRemoved": 40, "onSpawn": 44, "onPreSpawn": 60,
                     "onMessage4986c308": 84, "onMessage6ad3baec": 88}),
    "TimerTrigger": (36, {"expired": 20, "stopped": 24, "progress": 32}),
    "CounterTrigger": (36, {"increment": 12, "decrement": 16, "steps": 20}),
    "MultiTimerTrigger": (28, {"steps": 20}),
    "RelayTrigger": (24, {"whileOff": 16, "whileOn": 20}),
}
FLAGS = {"checkPosition", "randomDelay", "replaceActive", "showHud", "alternateClock", "clamp", "randomStart", "countUp", "startsOn"}


def check_keys(obj, allowed):
    if not isinstance(obj, dict) or obj.keys() - set(allowed):
        raise ValueError(f"expected an object with keys from {list(allowed)}")


def real(value):
    if type(value) not in (float, int) or not math.isfinite(value) or not 0 <= value <= 3.4028234e38:
        raise ValueError("expected a nonnegative finite float32")
    return struct.unpack(">f", struct.pack(">f", value))[0]


# Observed inline payload lengths, excluding the 12-byte action header.
# Only the camera action has a nested record in the sampled Xbox spawners.
ACTION_WORDS = {
    1: ("GoToPatrolPoint", "EnterCombatSpider", "IncrementChallengeEnemyKillCount", "SetEventSpecificVOHero",
        "StartDialog", "StartOpenSecurityDoor", "ToggleHoldPosition", "TryPlayGrunt",
        "UnlockActionFigure", "UnlockNewspaperReward"),
    2: ("AttackPatrolPoint", "StopDialog", "UnregisterSpiderSense"),
    3: ("ChallengeFailed", "ChangeNavMeshGroupPathfinding", "StopSoundCueFX",
        "StopSoundCueLoopFX", "UnregisterCamera"),
    4: ("ShowHUDGoalReminder",), 5: ("RegisterCamera",), 6: ("ActivateKey",),
    10: ("PlaySoundCueFX",), 12: ("RegisterSpiderSense",),
}


def retained_action(record, children, source, entry):
    check_keys(entry, ("keep", "index"))
    route, index = entry["keep"], entry["index"]
    kind = record["parameterType"]
    if kind not in ("Spawner", "PatrolPoint") or route not in TRIGGERS[kind][1]:
        raise ValueError("expected an original event route")
    array = record["fields"][route]
    if type(index) is not int or not 0 <= index < array["count"]:
        raise ValueError("invalid event index")
    event = children.get(int(array["destination"], 16) + 20 * index)
    if not event or event["type"] != "EventBlock":
        raise ValueError("missing original event")
    fields = event["fields"]
    at = int(fields["argument"]["destination"], 16)
    arg = children.get(at)
    if not arg or not arg["type"].endswith("Action"):
        raise ValueError("missing original action")
    count = len(arg["fields"])
    if count and arg["type"][:-6] not in ACTION_WORDS.get(count, ()):
        raise ValueError("unsupported nested action layout")
    payload = source[at:at+12+4*count]
    camera = None
    if arg["type"] == "RegisterCameraAction":
        if count != 5:
            raise ValueError("unexpected camera action size")
        relative, extra = struct.unpack_from(">HH", payload, 16)
        pos = at + 16 + relative
        nested = children.get(pos)
        if extra or not nested or nested["type"] != "CameraAnimation" or len(nested["fields"]) != 2:
            raise ValueError("missing camera animation")
        camera = source[pos:pos+20]
    return int(fields["target"], 16), payload, camera


def compile_routes(record, routes, classes, targets):
    """Allocate sibling arrays contiguously before writing their descendants."""
    kind = record["parameterType"]
    size, arrays = TRIGGERS[kind]
    check_keys(routes, arrays)
    if routes.keys() != arrays.keys():
        raise ValueError(f"replaceRoutes must specify every array in {kind}")
    if routes.get("progress"):
        raise ValueError("timer progress events have no verified authoring layout")
    ids = {name: int(key, 16) for key, name in classes.items()}
    source = encode(record)[4:]
    children = {int(r["offset"], 16): r for r in record["records"]}
    buf = bytearray(source[:size])
    pending, arguments = [], []
    if kind == "PatrolPoint":
        # Animation, link and look-at records precede the event array.
        fields = record["fields"]
        start = 48
        for key in ("animations", "links"):
            array = fields[key]
            if int(array["destination"], 16) != start or (key == "animations" and array["count"] > 3):
                raise ValueError("invalid patrol array")
            start += 20 * array["count"]
        arrival = fields["onMessage7a3b4ea9"]
        bits = fields["actionBits"]
        bit_start = int(bits["destination"], 16)
        if (int(fields["lookAt"]["destination"], 16) != start or
                int(arrival["destination"], 16) != start + 16 or
                bit_start != start + 16 + 20 * arrival["count"] or
                bit_start + 4 * bits["count"] > len(source)):
            raise ValueError("unsupported patrol point layout")
        buf.extend(source[48:start+16])

    def descriptor(at, count):
        distance = len(buf) - at
        if not (0 <= distance <= 65535 and 0 <= count <= 65535):
            raise ValueError("array does not fit 16-bit displacement or count")
        struct.pack_into(">HH", buf, at, distance, count)

    def actions(at, entries):
        if not isinstance(entries, list):
            raise ValueError("expected an action list")
        descriptor(at, len(entries))
        for entry in entries:
            if isinstance(entry, dict) and "keep" in entry:
                key, payload, camera = retained_action(record, children, source, entry)
            else:
                check_keys(entry, ("action", "target"))
                name, target = entry["action"], entry["target"]
                if target not in targets or targets[target][1] not in RECEIVERS.get(name, ()):
                    raise ValueError(f"unsupported action or incompatible target {name} -> {target}")
                key = targets[target][0]
                payload, camera = struct.pack(">3I", 12, ids[name], 0), None
            arguments.append((len(buf)+16, payload, camera))
            buf.extend(struct.pack(">5I", 20, ids["EventBlock"], 0, key, 0))

    for name, at in arrays.items():
        entries = routes[name]
        if name != "steps":
            actions(at, entries)
            continue
        if not isinstance(entries, list) or not entries:
            raise ValueError("a step trigger requires at least one step")
        descriptor(at, len(entries))
        previous = 0
        for step in entries:
            pending.append((len(buf)+16, step["actions"]))
            if kind == "CounterTrigger":
                check_keys(step, ("threshold", "actions"))
                value = step["threshold"]
                if type(value) is not int or not previous < value <= 0x7fffffff:
                    raise ValueError("expected increasing positive counter thresholds")
                previous = value
                buf.extend(struct.pack(">5I", 20, ids["IndexEvent"], 0, value, 0))
            else:
                check_keys(step, ("time", "frames", "actions"))
                if type(step.get("frames", False)) is not bool:
                    raise ValueError("frames must be boolean")
                buf.extend(struct.pack(">3IfII", 24, ids["TimedEvent"], 0,
                                       real(step["time"]), 0, step.get("frames", False)))
    for at, entries in pending:
        actions(at, entries)
    if kind == "PatrolPoint":
        descriptor(44, bits["count"])
        buf.extend(source[bit_start:bit_start + 4 * bits["count"]])
    cameras = []
    for at, payload, camera in arguments:
        descriptor(at, 0)
        if camera:
            cameras.append((len(buf)+16, camera))
        buf.extend(payload)
    for at, camera in cameras:
        descriptor(at, 0)
        buf.extend(camera)
    struct.pack_into(">I", buf, 8, len(buf))
    return b"\xff" * 4 + buf


def change(raw, change_spec, classes, targets):
    record = dict(format="parameters-v6", **decode_params(raw, classes, {}))
    kind = record["parameterType"]
    if kind not in TRIGGERS or struct.unpack_from(">I", raw, 4)[0] != TRIGGERS[kind][0]:
        raise ValueError(f"unsupported trigger layout {kind}")
    if encode(record) != raw:
        raise ValueError("parameter reconstruction mismatch")
    changes = change_spec.get("set", {})
    check_keys(changes, record["fields"])
    for key, value in changes.items():
        if kind == "PatrolPoint" and key == "mode" and type(value) is int and 0 <= value <= 3:
            value = word(value)
        elif kind == "PatrolPoint" and key == "flag" and type(value) is bool:
            value = word(int(value))
        elif key in ("seconds", "startSeconds", "duration"):
            value = real(value)
            if key == "seconds" and not value:
                raise ValueError("timer duration must be positive")
        elif key in FLAGS and type(value) is bool:
            value = word(int(value))
        else:
            raise ValueError(f"unsupported field or value {key}")
        record["fields"][key] = value
    record["hash"] = word(0xffffffff)  # ParamBlock_LoadFromChunk, private allocation
    if "replaceRoutes" in change_spec:
        result = compile_routes(record, change_spec["replaceRoutes"], classes, targets)
    else:
        result = encode(record)
    if result[4:] == raw[4:]:
        return raw
    check = dict(format="parameters-v6", **decode_params(result, classes, {}))
    if encode(check) != result:
        raise ValueError("edited parameters failed roundtrip")
    if "replaceRoutes" in change_spec:
        resolved = list(events(check))
        if check["unparsed"] or any(not e["action"] or e["when"].startswith("0x") for e in resolved):
            raise ValueError("unresolved authored event")
    return result


def one(parent, tag):
    matches = [c for c in parent.children if c.chunk_id == tag]
    if len(matches) != 1:
        raise ValueError(f"expected one {tag:#x} under {parent.chunk_id:#x}")
    return matches[0]


def package(data):
    parsed = Package(data)
    if (len(parsed.roots) != 1 or parsed.roots[0].chunk_id != 1 or parsed.tail_offset != len(data)
            or any(c.header_size != 12 for c in parsed.walk())):
        raise ValueError("expected one complete EOT chunk tree")
    return parsed


def edit(data, specs, classes):
    parsed = package(data)
    root = parsed.roots[0]
    library = one(root, 4)
    info = one(library, 0x139a)
    resources = [c for c in library.children if c.chunk_id == 0x138d]
    if (library.version != 4 or info.payload_size != 4 or
            struct.unpack_from(">I", data, info.payload_offset)[0] != len(resources)):
        raise ValueError("unexpected game object library")
    sources, targets, used = {}, {}, set()
    for resource in resources:
        header = one(resource, 0x138e)
        if header.version != 5 or header.payload_size != 88:
            raise ValueError("unsupported resource header")
        key, kind = struct.unpack_from(">II", data, header.payload_offset)
        used.add(key)
        name = text(data[header.payload_offset+24:header.end])
        if name in sources:
            raise ValueError(f"ambiguous object name {name}")
        sources[name] = (resource, header, kind)
        for go in resource.children:
            if go.chunk_id != 0x1f4:
                continue
            for logic in go.children:
                if logic.chunk_id != 0x1f6 or logic.version != 3:
                    continue
                for block in logic.children:
                    if block.chunk_id == 0x1391 and block.version == 6:
                        tag = struct.unpack_from(">I", data, block.payload_offset+8)[0]
                        targets[name] = (key, classes.get(word(tag)))
    if not isinstance(specs, list) or not specs:
        raise ValueError("expected a nonempty list of changes")
    plans, reserved = [], set()
    for spec in specs:
        check_keys(spec, ("object", "clone", "set", "replaceRoutes"))
        name = spec["object"]
        if name not in sources or name not in targets:
            raise ValueError(f"missing object or parameters for {name}")
        resource, header, kind = sources[name]
        go = one(resource, 0x1f4)
        block = one(one(go, 0x1f6), 0x1391)
        clone = spec.get("clone")
        if "clone" in spec:
            check_keys(clone, ("name", "id"))
            new = clone["name"]
            key = int(clone["id"], 16)
            if (not new or len(new.encode("ascii")) > 63 or "\0" in new or new in sources
                    or new in targets or new == "self" or not 0 < key < 0xffffffff
                    or key in used or key == 0x80000001):
                raise ValueError("invalid or duplicate clone name or ID")
            if kind != 0x101 or struct.unpack_from(">I", data, header.payload_offset+12)[0]:
                raise ValueError("only inline logic objects can be cloned")
            targets[new] = (key, targets[name][1])
            used.add(key)
        elif name in reserved:
            raise ValueError("duplicate edit")
        else:
            reserved.add(name)
        plans.append((spec, resource, header, block))

    replacements, clones = {}, []

    def emit(chunk, changes):
        if chunk.offset in changes:
            payload = changes[chunk.offset]
        elif chunk.has_children:
            payload = b"".join(emit(c, changes) for c in chunk.children)
            if chunk is library:
                payload += b"".join(clones)
        else:
            return data[chunk.offset:chunk.end]
        return data[chunk.offset:chunk.offset+8] + struct.pack(">I", len(payload)) + payload

    for spec, resource, header, block in plans:
        local = dict(targets, self=(0x80000001, targets[spec["object"]][1]))
        payload = change(data[block.payload_offset:block.end], spec, classes, local)
        if "clone" in spec:
            new = spec["clone"]["name"]
            identity = struct.pack(">I", targets[new][0]) + data[header.payload_offset+4:header.payload_offset+24]
            clones.append(emit(resource, {header.offset: identity + new.encode("ascii").ljust(64, b"\0"),
                                          block.offset: payload}))
        else:
            replacements[block.offset] = payload
    replacements[info.offset] = struct.pack(">I", len(resources)+len(clones))
    output = bytearray(emit(root, replacements))
    rebuilt = package(output)
    posts = [c for c in root.children if c.chunk_id == 0x26]
    moved = [c for c in rebuilt.roots[0].children if c.chunk_id == 0x26]
    offsets = {old.offset: new.offset for old, new in zip(posts, moved, strict=True)}
    for c in rebuilt.walk():
        if c.chunk_id != 0x138e:
            continue
        if c.version != 5 or c.payload_size != 88:
            raise ValueError("unsupported post-load header")
        at = c.payload_offset + 12
        old = struct.unpack_from(">I", output, at)[0]
        if old:
            if old not in offsets:
                raise ValueError(f"unknown post-load offset {old:#x}")
            struct.pack_into(">I", output, at, offsets[old])
    return bytes(output)


def run(tool, source, main, patch, destination):
    with tempfile.TemporaryDirectory() as folder:
        raw = Path(folder) / "source.pak"
        catalog_path = Path(folder) / "classes.pak"
        for path, out in ((source, raw), (main, catalog_path)):
            subprocess.run([tool, "unpack", path, out], check=True)
        classes = catalog([catalog_path])[0]
        specs = json.loads(patch.read_text(encoding="utf8"))
        result = edit(raw.read_bytes(), specs, classes)
        with source.open("rb") as stream:
            compressed = stream.read(4) == MAGIC_BUCOMPRESS
        if compressed:
            raw.write_bytes(result)
            packed = Path(folder) / "edited.pkz"
            subprocess.run([tool, "pack", raw, packed, "1"], check=True)
            result = packed.read_bytes()
        with destination.open("xb") as stream:
            stream.write(result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tool", default="pkztool")
    parser.add_argument("--main", required=True, type=Path)
    parser.add_argument("source", type=Path)
    parser.add_argument("patch", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    try:
        run(args.tool, args.source, args.main, args.patch, args.destination)
    except (ValueError, OSError, KeyError, TypeError, OverflowError, struct.error,
            subprocess.CalledProcessError) as error:
        parser.error(str(error))
