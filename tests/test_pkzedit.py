"""Compare C++ construction with independent Python decoding and reassembly."""
import json
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from pkzedit import edit, package, run
from pkzlogic import decode_params, events, word

classes = {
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
