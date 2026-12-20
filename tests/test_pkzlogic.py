import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from pkzlogic import decode_params, encode, events

names = {"0x00000001": "TimerTrigger", "0x00000002": "EventBlock",
         "0x00000003": "ExampleAction"}
data = struct.pack(">5If12I", 99, 36, 1, 68, 0, 2.5, 0x100001, 0, 0, 0,
                   20, 2, 0, 0x80000001, 4 << 16, 12, 3, 0)
timer = decode_params(data, names, {})
timer["format"] = "parameters-v6"
assert timer["fields"]["seconds"] == 2.5
assert list(events(timer)) == [dict(when="expired", action="ExampleAction",
                                   target="0x80000001", candidates=["self"])]
assert encode(timer) == data
timer["fields"]["seconds"] = 5.0
assert encode(timer)[20:24] == struct.pack(">f", 5.0)
unknown = struct.pack(">4I", 99, 12, 0, 15) + b"abcX"
assert encode(dict(format="parameters-v6", **decode_params(unknown, {}, {}))) == unknown
try:
    decode_params(struct.pack(">4I", 0, 16, 0, 12), {}, {})
except ValueError:
    pass
else:
    raise AssertionError("invalid fixed size accepted")

empty = struct.pack(">4I", 0, 12, 0xa90612c0, 12)
assert decode_params(empty, {}, {})["parameterType"] == "Empty"

# A scalar gap stops the sequential parser but the EventBlock descriptor
# still points directly to a typed action.
gap = bytearray(data[:60] + bytes(4) + data[60:])
struct.pack_into(">I", gap, 12, 72)
struct.pack_into(">HH", gap, 56, 8, 0)
mixed = dict(format="parameters-v6", **decode_params(gap, names, {}))
assert mixed["records"][0]["actionInTail"]
assert mixed["records"][0]["action"] == "ExampleAction"
assert encode(mixed) == gap
struct.pack_into(">HH", gap, 56, 0xffff, 0)
assert decode_params(gap, names, {})["records"][0]["action"] is None

# Named word arrays may precede more nested records.
interleaved = struct.pack(">12I", 1, 16, 4, 44, 0x40002, 7, 12, 20, 5, 0, 9, 3)
layouts = {**names, "0x00000004": "SyncObjGroup", "0x00000005": "PatrolPointNextPatrolPoint"}
region = dict(format="parameters-v6", **decode_params(interleaved, layouts, {}))
assert region["regions"][0]["words"] == ["0x00000007", "0x0000000c"]
assert not region["regions"][0]["inferred"]
assert region["records"][0]["fields"]["weight"] == "0x00000003"
assert encode(region) == interleaved
inferred = decode_params(interleaved, {"0x00000005": "PatrolPointNextPatrolPoint"}, {})
assert inferred["regions"][0]["inferred"]
assert encode(dict(format="parameters-v6", **inferred)) == interleaved

# A relative offset into an opaque tail alone is insufficient evidence.
invalid = bytearray(interleaved)
struct.pack_into(">I", invalid, 16, 0x40001)
assert decode_params(invalid, names, {})["unparsed"]
for value in (b"Gate\0\0\0\0", b"Exit 01\0"):
    raw = struct.pack(">5I", 2, 16, 7, 16 + len(value), 4 << 16) + value
    result = decode_params(raw, {"0x00000007": "MovieInfo"}, {})
    assert result["regions"][0]["text"] == value.rstrip(b"\0").decode()
    assert encode(dict(format="parameters-v6", **result)) == raw

colors = struct.pack(">5I4f", 1, 16, 7, 32, 0x40001, 0.25, 0.5, 0.75, 1.0)
result = decode_params(colors, {"0x00000007": "HUDUpgradeBackgroundColors"}, {})
assert result["regions"][0]["colors"][0][1] == 0.5
assert encode(dict(format="parameters-v6", **result)) == colors
