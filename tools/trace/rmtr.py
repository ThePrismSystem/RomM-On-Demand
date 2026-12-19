"""Reads the recordings of romm_engine_start_trace; src/trace.hpp describes the format."""
import json
import struct
from collections import namedtuple

FILE, READ, REQUEST, STORAGE_READ, STORAGE_WRITE, STORAGE_DELETE, WINDOW, EVICTION, SETTLED, FRAME, LOST, MEMORY = range(1, 13)
RAM, STORAGE, WAITED, NETWORK, ERROR = 1, 2, 4, 8, 128
BACKGROUND, MISSING, FAILED = 1, 2, 128
MIB = 1 << 20

_HEADER = struct.Struct("<4sII")
_RECORD = struct.Struct("<QQIIIIHHBBH")

# Times are in seconds since the recording began.
Record = namedtuple("Record", "start offset duration first queued size file thread kind detail held", defaults=[0.0])


class Trace:
    def __init__(self, header, records):
        self.header = header
        # They are written when things end; sort them by when they began.
        self.records = sorted(records, key=lambda r: r.start)
        self.files = {}  # number -> (id in RomM, size in bytes or 0)
        for r in self.of(FILE):
            self.files[r.file] = (r.size, r.offset or self.files.get(r.file, (0, 0))[1])

    def of(self, *kinds):
        return [r for r in self.records if r.kind in kinds]

    @property
    def cache(self):
        return self.header.get("settings", {}).get("cache", {})

    @property
    def block(self):
        return int(self.cache.get("block_size_mib", 1) * MIB)

    @property
    def length(self):
        return max((r.start + r.duration for r in self.records), default=0)


def load(path):
    with open(path, "rb") as f:
        data = f.read()
    if len(data) < _HEADER.size or data[:4] != b"RMTR":
        raise ValueError(f"{path} is not a recording")
    _, version, length = _HEADER.unpack_from(data)
    if version != 1:
        raise ValueError(f"{path} has the unknown version {version}")
    begin = _HEADER.size + length
    end = begin + (len(data) - begin) // _RECORD.size * _RECORD.size  # the last one may be cut off
    return Trace(
        json.loads(data[_HEADER.size:begin]),
        [
            Record(start / 1e9, offset, duration / 1e6, first / 1e6, queued / 1e6, size, file, thread, kind, detail, held / 1e3)
            for start, offset, duration, first, queued, size, file, thread, kind, detail, held in _RECORD.iter_unpack(data[begin:end])
        ],
    )


def save(path, header, records):
    """Writes a recording; for tests."""
    text = json.dumps(header).encode()
    with open(path, "wb") as f:
        f.write(_HEADER.pack(b"RMTR", 1, len(text)) + text)
        for r in records:
            f.write(_RECORD.pack(round(r.start * 1e9), r.offset, round(r.duration * 1e6), round(r.first * 1e6),
                                 round(r.queued * 1e6), r.size, r.file, r.thread, r.kind, r.detail, round(r.held * 1e3)))


def record(kind, start, duration=0.0, offset=0, size=0, file=0, thread=0, detail=0, first=0.0, queued=0.0, held=0.0):
    return Record(start, offset, duration, first, queued, size, file, thread, kind, detail, held)
