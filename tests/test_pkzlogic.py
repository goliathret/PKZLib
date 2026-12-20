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
