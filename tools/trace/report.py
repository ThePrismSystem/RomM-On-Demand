#!/usr/bin/env python3
"""Shows where a recorded session waited, and with two recordings how alike their reads are."""
import argparse
from bisect import bisect_left
from collections import defaultdict

import rmtr
from rmtr import BACKGROUND, FAILED, MIB

WAIT = 0.020  # a read this slow can cost a frame
SOURCES = ((rmtr.ERROR, "failed"), (rmtr.NETWORK, "new download"), (rmtr.WAITED, "block on its way"),
           (rmtr.STORAGE, "storage"), (rmtr.RAM, "RAM"))


def source(read):
    """The slowest place a read's data came from."""
    return next((name for bit, name in SOURCES if read.detail & bit), "nothing")


def quantile(values, q):
    values = sorted(values)
    return values[min(len(values) - 1, int(len(values) * q))] if values else 0.0


def ms(seconds):
    return f"{seconds * 1000:.1f} ms"


def by_source(trace):
    """name -> (reads, total time, reads over WAIT, longest)"""
    out = {}
    groups = defaultdict(list)
    for r in trace.of(rmtr.READ):
        groups[source(r)].append(r.duration)
    for _, name in SOURCES:
        if name in groups:
            d = groups[name]
            out[name] = (len(d), sum(d), sum(x >= WAIT for x in d), max(d))
    return out


def cause(trace, read):
    """What the engine was doing for a read that waited."""
    end = read.start + read.duration
    over = [r for r in trace.of(rmtr.REQUEST, rmtr.STORAGE_READ)
            if r.file == read.file and r.offset < read.offset + read.size and read.offset < r.offset + r.size
            and r.start - r.queued < end and read.start < r.start + r.duration]
    if not over:
        return source(read)
    r = max(over, key=lambda r: min(end, r.start + r.duration) - max(read.start, r.start))
    if r.kind == rmtr.STORAGE_READ:
        return f"storage read of {ms(r.duration)}"
    who = "background" if r.detail & BACKGROUND else "own"
    state = ", failed" if r.detail & FAILED else ""
    return (f"{who} request of {r.size / MIB:.1f} MiB, sent {ms(r.start - read.start)} after the read began, "
            f"queued {ms(r.queued)}, first byte {ms(r.first)}{state}")


def slow_frames(trace):
    """(slow frames, those during which a read waited)"""
    waits = sorted((r.start, r.start + r.duration) for r in trace.of(rmtr.READ) if r.duration >= WAIT / 2)
    frames = trace.of(rmtr.FRAME)
    hit = sum(any(a < f.start + f.duration and f.start < b for a, b in waits) for f in frames)
    return len(frames), hit


def unsettled(trace):
    """How long downloads went on after each file's last read: (file, seconds), the longest first."""
    last = {}
    for r in trace.of(rmtr.READ):
        last[r.file] = max(last.get(r.file, 0), r.start + r.duration)
    ended = {}
    for r in trace.of(rmtr.REQUEST):
        ended[r.file] = max(ended.get(r.file, 0), r.start + r.duration)
    return sorted(((f, max(0.0, ended.get(f, 0) - t)) for f, t in last.items()), key=lambda x: -x[1])


def first_reads(trace, until=None):
    """The (RomM id, block) pairs in the order the game first read them."""
    seen = {}
    for r in trace.of(rmtr.READ):
        if until is not None and r.start > until:
            break
        for b in range(r.offset // MIB, (r.offset + max(r.size, 1) - 1) // MIB + 1):
            seen.setdefault((trace.files.get(r.file, (r.file, 0))[0], b), None)
    return list(seen)


def alike(a, b, until=None):
    """(share of b's 1 MiB pieces that a read too, share of those that came in the same order)"""
    first, second = first_reads(a, until), first_reads(b, until)
    place = {key: i for i, key in enumerate(first)}
    common = [place[key] for key in second if key in place]
    ends = []  # longest increasing subsequence
    for p in common:
        i = bisect_left(ends, p)
        ends[i:i + 1] = [p]
    return (len(common) / len(second) if second else 0.0, len(ends) / len(common) if common else 0.0)


def show(trace, worst=10):
    reads, requests = trace.of(rmtr.READ), trace.of(rmtr.REQUEST)
    lost = sum(r.size for r in trace.of(rmtr.LOST))
    print(f"{trace.length / 60:.1f} minutes, {len(reads)} reads of {sum(r.size for r in reads) / 1e6:.0f} MB "
          f"in {len(trace.files)} files" + (f"; {lost} records lost" if lost else ""))
    print("\nReads by source              count   waiting   over 20 ms    longest")
    for name, (count, total, slow, longest) in by_source(trace).items():
        print(f"  {name:22} {count:9} {total:8.2f} s {slow:9} {longest * 1000:10.0f} ms")
    print("\nWaiting in the first minute, per 10 s: " + "  ".join(
        f"{sum(r.duration for r in reads if t <= r.start < t + 10):.2f}" for t in range(0, 60, 10)))
    for label, group in (("The game's requests", [r for r in requests if not r.detail & BACKGROUND]),
                         ("Background requests", [r for r in requests if r.detail & BACKGROUND])):
        if group:
            print(f"{label}: {len(group)}, {sum(r.size for r in group) / 1e6:.0f} MB, first byte "
                  f"{ms(quantile([r.first for r in group], .5))} (90%: {ms(quantile([r.first for r in group], .9))}), "
                  f"longest wait for a slot {ms(max(r.queued for r in group))}, "
                  f"{sum(bool(r.detail & FAILED) for r in group)} failed")
    for label, kind in (("Storage reads", rmtr.STORAGE_READ), ("Storage writes", rmtr.STORAGE_WRITE)):
        group = trace.of(kind)
        if group:
            print(f"{label}: {len(group)}, median {ms(quantile([r.duration for r in group], .5))}, "
                  f"90% {ms(quantile([r.duration for r in group], .9))}")
    frames, during = slow_frames(trace)
    print(f"Slow frames: {frames}, of which {during} while a read waited")
    print(f"Evictions from RAM: {len(trace.of(rmtr.EVICTION))}")
    memory = trace.of(rmtr.MEMORY)
    if memory:
        print(f"Memory for other apps: at least {min(r.size for r in memory)} MiB; "
              f"the RAM cache could use {min(r.offset for r in memory) // MIB} to "
              f"{max(r.offset for r in memory) // MIB} MiB")
    if unsettled(trace):
        print(f"Downloads went on for up to {unsettled(trace)[0][1]:.1f} s after a file's last read")
    slowest = [r for r in sorted(reads, key=lambda r: -r.duration) if r.duration >= WAIT][:worst]
    if slowest:
        print("\nLongest waits")
        for r in slowest:
            print(f"  at {r.start:7.1f} s  {r.duration * 1000:6.0f} ms  file {r.file}, {r.size / 1024:.0f} KiB "
                  f"at {r.offset / MIB:.1f} MiB: {cause(trace, r)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("recording")
    parser.add_argument("other", nargs="?", help="a second recording of the same game")
    args = parser.parse_args()
    trace = rmtr.load(args.recording)
    show(trace)
    if args.other:
        other = rmtr.load(args.other)
        for label, until in (("first minute", 60), ("whole session", None)):
            share, order = alike(trace, other, until)
            print(f"\nCompared over the {label}: {share:.0%} of what the second one read was read by the first too, "
                  f"{order:.0%} of it in the same order")


if __name__ == "__main__":
    main()
