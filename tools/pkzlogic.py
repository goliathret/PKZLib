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
    "MovieInfo": "path:s _ _ index",
    "BaseEnemyExtraData": "grunts:a enemyClass",
    "BaseEnemyGrunt_Item": "primary common secondary primaryWeight secondaryWeight silentWeight "
                           "primary1 primary2 secondary1 secondary2",
    "GoToPatrolPointAction": "point",
    "AttackPatrolPointAction": "mode target",
    "ToggleHoldPositionAction": "value",
    "TryPlayGruntAction": "index",
    "PlayEnemyMatAnimFXAction": "material animation flag",
    "StopEnemyMatAnimFXAction": "material",
    "EnemyAttack": "entries:a name:s",
    "RewardParameters": "_ " * 8 + "name:s",
    "HUDUpgradeBackgroundColors": "colors:c",
    "WebOfChallengeColors": "colors0:c colors1:c",
    "PatrolPoint": "duration:f mode animations:a flag links:a lookAt:a onMessage7a3b4ea9:a _ actionBits:w",
    "PatrolPointNextPatrolPoint": "point weight",
    "PatrolPointEventAnim": "flag animation",
    "PatrolPointEventGoAggressive": "target",
    "Spawner": "checkPosition animation target object18 preAnimation preAnimationMode templateObject onRemoved:a onSpawn:a enemyClass "
               "object34 object38 onPreSpawn:a _ _ randomDelay animationMode replaceActive onMessage4986c308:a onMessage6ad3baec:a",
    "ArenaController": "waves:a _ _ _ repeatSpawns onFinish:a onStart:a",
    "EnemyWave": "delay:f endEnemyCount nextDelay:f _ _ spawners:w start:a end:a",
    "LightManager": "lights:w _ _ zone watchedObject _",
    "SyncObjGroup": "members:w",
    "Destructible": "_ _ gravityX:f gravityY:f gravityZ:f mass:f _ _ _ _ _ residualObject "
                    "stages:a deactivateOnExplosion _ _ collisionGroup geometryActions damageGroups:w "
                    "explosionSound hitSound _",
    "DestructionStage": "hitPoints end:a",
    "PatternLoader": "patterns:a _",
    "Pattern": "timeEvents:a _ requirements:a _ _ _ name:s _ _ _ _ _ _",
    "DebugGameText": "_ _ text:s _ _",
    "FXPhysicObjectSpawner": "_ _ _ _ spawnPoints:a _ _ _",
    "FXPhysicObjectSpawnPoint": "_ _ _ _ _ _ resources:w _ _ _",
    "FXHeroMotionTrail": "_ _ _ indices:w",
    "FXCloneMotionTrail": "_ _ indices:w",
    "FXHeroLeveledMotionTrail": "_ _ indices0:w indices1:w indices2:w",
    "ComboMoveBlock": "moves:w",
    "DamageZone": "_ _ _ _ _ _ _ entries:w",
    "RainChunkSpawnerManager": "_ _ _ chunks:w",
    "PiPTVInfo": "entries:w",
    "Simple3DObj": "_ " * 28 + "entries7c:w",
    "Simple3DObjAnimated": "_ " * 28 + "entries7c:w",
    "SurfaceTexture": "_ textures:w",
    "Ragdoll": "_ " * 17 + "entries50:w",
    "ChallengeWaypoint": "_ _ entries:w",
    "MultiTentacleManager": "entries0:w entries1:w",
    "FXEmitter": "_ " * 14 + "entries44:w",
    "FXGravityControl": "items:a entries:w",
    "SetSubWaypointStatusAction": "waypoints:w",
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
        if form in ("a", "r", "w", "s", "c"):
            fields[key] = dict(relative=value >> 16, count=value & 65535,
                               destination=word(offset + 12 + i*4 + (value >> 16)))
            if form in ("w", "s", "c"):
                fields[key]["storage"] = {"w": "words", "s": "string", "c": "colors"}[form]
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
    # Offsets are relative to the descriptor, including in nested records.
    # Only consume a declared region at the current cursor. Never scan for
    # plausible record headers inside opaque data.
    regions = {}
    candidates = {}

    def header_at(pos):
        if pos + 12 > total:
            return False
        size, tag = struct.unpack_from(">II", data, 4 + pos)
        return size >= 12 and not size % 4 and pos + size <= total and word(tag) in classes

    def infer(start):
        # Require both a reference and an independent end boundary. Leave
        # ambiguous spans untouched. The manifest marks these as inferred.
        matches = []
        for owner, field, count in candidates.get(start, ()):
            if count:
                storage = "words"
                end = start + count * 4
            else:
                storage = "string"
                nul = data.find(b"\0", 4+start, 4+total)
                if nul <= 4+start:
                    continue
                end = min(total, nul & ~3)
            if end == total or end in candidates or end in regions or header_at(end):
                matches.append((owner, field, storage, count))
        return matches[0] if len(matches) == 1 else None

    def register(fields, owner):
        for index, (field, descriptor) in enumerate(fields.items()):
            if field.startswith("field_") and isinstance(descriptor, str):
                at = owner + 12 + 4 * index
                displacement, n = struct.unpack_from(">HH", data, 4 + at)
                dest = at + displacement
                if (dest >= owner + 12 + 4 * len(fields) and not dest % 4
                        and dest < total and dest + 4*n <= total):
                    candidates.setdefault(dest, []).append((owner, field, n))
            if not isinstance(descriptor, dict) or "storage" not in descriptor:
                continue
            start = int(descriptor["destination"], 16)
            storage = descriptor["storage"]
            count = descriptor["count"]
            if start < fixed or start >= total or start % 4 or not descriptor["relative"]:
                continue
            if storage == "colors" and (not count or start + 16 * count > total):
                continue
            if storage == "words" and (not count or start + 4 * count > total):
                continue
            regions[start] = (owner, field, storage, count)

    register(result["fields"], 0)
    cursor = fixed
    while cursor < total:
        region_info = regions.get(cursor)
        if region_info is None and not header_at(cursor):
            region_info = infer(cursor)
        if region_info is not None:
            owner, field, storage, count = region_info
            region = dict(offset=word(cursor), owner=word(owner), field=field,
                          inferred=cursor not in regions)
            if storage == "colors":
                end = cursor + 16 * count
                colors = list(struct.iter_unpack(">4f", data[4+cursor:4+end]))
                if not all(math.isfinite(channel) for color in colors for channel in color):
                    break
                region["colors"] = colors
            elif storage == "words":
                end = cursor + 4 * count
                region["words"] = [word(x) for x, in struct.iter_unpack(">I", data[4+cursor:4+end])]
            else:
                nul = data.find(b"\0", 4+cursor, 4+total)
                if nul < 0:
                    break
                raw = data[4+cursor:nul]
                if not raw.isascii() or not all(32 <= c <= 126 or c in (9, 10, 13) for c in raw):
                    break
                end = min(total, ((nul - 4) + 4) & ~3)
                if any(data[nul+1:4+end]):
                    break
                region.update(text=raw.decode("ascii"), terminators=4+end-nul)
            result.setdefault("regions", []).append(region)
            cursor = end
            continue
        if cursor + 12 > total:
            break
        size, tag, unknown = struct.unpack_from(">III", data, cursor+4)
        name = classes.get(word(tag))
        if not name or size < 12 or size % 4 or cursor + size > total:
            break
        fields = interpret(data[cursor+16:cursor+4+size], name, cursor)
        register(fields, cursor)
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
    parts = record["records"]
    if record.get("regions"):
        parts = sorted(parts + record["regions"], key=lambda part: int(part["offset"], 16))
    for child in parts:
        if int(child["offset"], 16) != 12 + len(fields) + len(extra):
            raise ValueError("unexpected parameter record offset")
        if "colors" in child:
            for color in child["colors"]:
                extra.extend(struct.pack(">4f", *color))
            continue
        if "words" in child:
            for value in child["words"]:
                extra.extend(struct.pack(">I", int(value, 16)))
            continue
        if "text" in child:
            terminators = child["terminators"]
            if not 1 <= terminators <= 4:
                raise ValueError("invalid string padding")
            extra.extend(child["text"].encode("ascii") + bytes(terminators))
            continue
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
            if not isinstance(array, dict) or not array["count"] or "storage" in array:
                continue
            at = int(array["destination"], 16)
            for index in range(array["count"]):
                child = children.get(at)
                if not child:
                    break
                args = child["fields"]
                if child["type"] == "EventBlock":
                    routes[child["offset"]] = prefix + key
                elif child["type"] in ("EnemyWave", "DestructionStage") and depth == 0:
                    walk(args, f"{key}[{index}].", depth + 1)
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
