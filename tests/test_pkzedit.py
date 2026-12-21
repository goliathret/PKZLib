"""Compare C++ construction with independent Python decoding and reassembly."""
import json
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from pkzedit import change, edit, package, run
from pkzlogic import decode_params, events, word

classes = {
    "0xdca8dfa2": "PatrolPoint", "0x8e576d3a": "PatrolPointEventGoAggressive",
    "0x9bd2e5fa": "GoAggressiveAction", "0x0438d058": "PatrolPointNextPatrolPoint",
    "0x2f91ee94": "RegisterCameraAction", "0x95684b29": "CameraAnimation",
    "0x32018e95": "Spawner", "0x57058c20": "StartSpawnerAction",
    "0x6a1f9c7a": "PreSpawnSpawnerAction", "0xe53fa131": "KillEnemyAction",
    "0xfb133bd8": "TimerTrigger", "0x34327107": "CounterTrigger",
    "0xde80a40c": "MultiTimerTrigger", "0x4f698746": "EventBlock",
    "0x43978e3b": "IndexEvent", "0x9efd3061": "TimedEvent",
    "0x2bf9b5eb": "StartTimerTriggerAction", "0x17531f2e": "StopTimerTriggerAction",
    "0xcd20458c": "IncrementCounterTriggerAction", "0x062c6f19": "ResetCounterTriggerAction",
}


def chunk(tag, payload, container=False, version=1):
    return struct.pack(">IHHI", tag, version, container, len(payload)) + payload


def blocks(data):
    return [decode_params(data[c.payload_offset:c.end], classes, {})
            for c in package(data).walk() if c.chunk_id == 0x1391]


def test(example, tool, folder):
    # Moving the arrival list also relocates the action-bit array before the arguments.
    point = bytearray(52)
    struct.pack_into(">4I", point, 0, 77, 48, 0xdca8dfa2, 88)
    for at, destination, count in ((20, 48, 0), (28, 48, 1), (32, 68, 0), (36, 84, 0), (44, 84, 1)):
        struct.pack_into(">HH", point, at+4, destination-at, count)
    point.extend(struct.pack(">5I", 20, 0x0438d058, 0, 12, 1))
    point.extend(struct.pack(">5I", 16, 0x8e576d3a, 0, 0xffffffff, 7))
    route = "onMessage7a3b4ea9"
    targets = {"guard": (99, "Spawner")}
    patch = dict(set=dict(duration=2.5, mode=1, flag=True),
                 replaceRoutes={route: [dict(action="GoAggressiveAction", target="guard")]})
    edited = change(bytes(point), patch, classes, targets)
    assert edited[52:88] == point[52:88] and edited[108:112] == point[88:92]
    info = decode_params(edited, classes, {})
    assert info["fields"]["duration"] == 2.5 and list(events(info))[0]["target"] == word(99)
    keep = dict(replaceRoutes={route: [dict(keep=route, index=0)]})
    assert change(edited, keep, classes, targets) == edited
    cleared = change(edited, dict(replaceRoutes={route: []}), classes, targets)
    assert cleared[52:] == point[52:]

    # The five sibling arrays precede all action arguments in a v6 spawner.
    buf = bytearray(96)
    struct.pack_into(">4I", buf, 0, 123, 92, 0x32018e95, 92)
    for at in (40, 44, 60, 84, 88):
        struct.pack_into(">HH", buf, 4 + at, 92 - at, 0)
    routes = dict(onRemoved=[dict(action="KillEnemyAction", target="next")],
                  onSpawn=[dict(action="PreSpawnSpawnerAction", target="next")],
                  onPreSpawn=[], onMessage4986c308=[],
                  onMessage6ad3baec=[dict(action="StartSpawnerAction", target="next")])
    spec = dict(set=dict(randomDelay=True, checkPosition=False), replaceRoutes=routes)
    changed = change(bytes(buf), spec, classes, {"next": (99, "Spawner")})
    decoded = decode_params(changed, classes, {})
    assert decoded["fields"]["randomDelay"] == word(1)
    assert [e["when"] for e in events(decoded)] == ["onRemoved", "onSpawn", "onMessage6ad3baec"]
    assert len(changed) == 96 + 3 * 32
    assert change(changed, spec, classes, {"next": (99, "Spawner")}) == changed

    # Add a camera with a nested animation, then insert a sibling after it.
    camera = bytearray(buf)
    struct.pack_into(">I", camera, 12, 164)
    struct.pack_into(">HH", camera, 44, 52, 1)
    for at in (44, 60, 84, 88):
        struct.pack_into(">HH", camera, at + 4, 112 - at, 0)
    camera.extend(struct.pack(">5I", 20, 0x4f698746, 0, 99, 4 << 16))
    camera.extend(struct.pack(">8I", 32, 0x2f91ee94, 0, 15, 16 << 16, 0, 0, 0))
    camera.extend(struct.pack(">5I", 20, 0x95684b29, 0, 42, 0xffffffff))
    moved = dict(routes, onRemoved=[], onSpawn=[dict(keep="onRemoved", index=0)])
    output = change(bytes(camera), dict(replaceRoutes=moved), classes, {"next": (99, "Spawner")})
    records = decode_params(output, classes, {})["records"]
    assert records[2]["fields"]["field_10"] == word(28 << 16)
    assert records[-1]["type"] == "CameraAnimation" and records[-1]["fields"]["field_0c"] == word(42)
    moved["onSpawn"][0]["index"] = -1
    try:
        change(bytes(camera), dict(replaceRoutes=moved), classes, {"next": (99, "Spawner")})
    except ValueError:
        pass
    else:
        raise AssertionError("accepted negative keep index")

    pkz, raw = folder / "Pulse.pkz", folder / "Pulse.pak"
    subprocess.run([example, pkz], check=True)
    subprocess.run([tool, "unpack", pkz, raw], check=True)
    data = raw.read_bytes()
    timer, counter, multi = blocks(data)
    assert timer["fields"]["seconds"] == 1
    assert [e["when"] for e in events(counter)] == ["steps[3].actions"]
    assert [e["when"] for e in events(multi)] == ["steps[0.5 seconds].actions", "steps[180.0 frames].actions"]
    start = dict(action="StartTimerTriggerAction", target="PulseClock")
    specs = [
        dict(object="PulseClock", replaceRoutes=dict(
            expired=[dict(start, target="self"), dict(action="IncrementCounterTriggerAction", target="PulseCount")],
            stopped=[], progress=[])),
        dict(object="PulseCount", replaceRoutes=dict(increment=[], decrement=[], steps=[
            dict(threshold=3, actions=[dict(action="StopTimerTriggerAction", target="PulseClock")])])),
        dict(object="PulseSequence", replaceRoutes=dict(steps=[
            dict(time=0.5, actions=[start]),
            dict(time=180, frames=True, actions=[dict(action="ResetCounterTriggerAction", target="PulseCount")])])),
    ]
    assert edit(data, specs, classes) == data

    # Both directory and post-load copies must point at the relocated chunk.
    def header(at):
        return chunk(0x138e, struct.pack(">6I64s", 42, 4, 31, at, 0, 1, b"Texture"), version=5)

    at = len(data) + len(header(0))
    source = chunk(1, data[12:] + header(at) + chunk(38, header(at), True), True)
    patch = [dict(object="PulseClock", clone=dict(name="Second", id="0x7733"), set=dict(seconds=2.5))]
    output = edit(source, patch, classes)
    post = package(output).roots[0].children[-1]
    assert post.offset > at
    assert [struct.unpack_from(">I", output, c.payload_offset+12)[0]
            for c in package(output).walk() if c.chunk_id == 0x138e][-2:] == [post.offset] * 2
    assert blocks(output)[-1]["fields"]["seconds"] == 2.5
    assert blocks(output)[-1]["hash"] == word(0xffffffff)

    main = folder / "Main.pak"
    main.write_bytes(chunk(1, chunk(63, b"".join(struct.pack(">I64s", int(k, 16), v.encode())
                                                for k, v in classes.items())), True))
    spec = folder / "patch.json"
    spec.write_text(json.dumps(patch))
    out = folder / "output.pkz"
    run(tool, pkz, main, spec, out)
    subprocess.run([tool, "unpack", out, raw], check=True)
    assert raw.read_bytes() == edit(data, patch, classes)
    for bad in [dict(object="PulseClock", set=dict(seconds=-1)),
                dict(object="PulseClock", clone=dict(name="Duplicate", id="0x33000101")),
                dict(object="PulseClock", replaceRoutes=dict(expired=[dict(start, target="PulseCount")],
                                                             stopped=[], progress=[]))]:
        try:
            edit(data, [bad], classes)
        except ValueError:
            continue
        raise AssertionError("accepted invalid edit")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        test(sys.argv[1], sys.argv[2], Path(tmp))
