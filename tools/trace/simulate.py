#!/usr/bin/env python3
"""Replays a recorded session against other settings, without the game.

Every thread keeps its own pauses between reads, as recorded. The connection has a fixed time to the
first byte and a speed that parallel requests share. The rules follow src/streaming.cpp,
src/progressive.hpp and src/stored_loader.hpp.

Tiny differences in timing can change a whole session, in the simulation as in a game. Each row is
therefore the middle of several runs with slightly different connections."""
import argparse
import heapq
import multiprocessing
import os
import random
from collections import OrderedDict, defaultdict
from dataclasses import dataclass, replace
from itertools import count
from typing import Optional

import rmtr
from report import WAIT, quantile
from rmtr import MIB


@dataclass
class Settings:
    block: int = MIB
    ram: int = 2048 * MIB
    disk: int = 0  # 0: no storage cache
    run: int = 8 * MIB  # the most one request downloads
    workers: int = 2
    slots: int = 1  # for the game's own requests
    buffer: int = 8  # blocks from the start and the end of the file that come first
    window: int = 64  # blocks to read ahead
    window_share: float = .25  # the most of RAM to use for them
    read_ahead: bool = True
    load_stored: bool = True  # move stored blocks to RAM ahead of the reads
    cold: bool = False  # nothing stored at the start
    learned: Optional[rmtr.Trace] = None  # an earlier session whose first reads are fetched first
    yields: bool = False  # the background downloads pause while data that the game waits for arrives
    ramp: int = 0  # blocks to read ahead after a jump, doubled while the game reads on; 0: always all
    parallel: int = 1  # requests at once for one large read of the game
    first_byte: float = .06
    first_byte_load: float = 0.0  # added for each other transfer under way
    rate: float = 16e6
    drive_fixed: float = .0065  # per block, plus its size at drive_rate
    drive_rate: float = 79e6
    drive_shared: float = .6  # how much each other read at the same time adds
    ram_cost: float = 0.0


@dataclass
class Result:
    waits: list
    starts: list
    requests: int
    megabytes: float

    def summary(self):
        early = sum(w for w, s in zip(self.waits, self.starts) if s < 60)
        return (sum(self.waits), sum(w >= WAIT for w in self.waits), max(self.waits, default=0), early,
                self.requests, self.megabytes)


class _Thread:
    def __init__(self, reads):
        self.reads, self.next = reads, 0
        self.began = self.block = self.last = 0

    def pause(self):
        """The game's own time between the read that just ended and the next one."""
        a, b = self.reads[self.next - 1], self.reads[self.next]
        return max(0.0, b.start - a.start - a.duration)


class _Worker:
    """A background download worker with the run of blocks it has claimed."""
    def __init__(self, file, first, last):
        self.file, self.first, self.block, self.last = file, first, first, last


class _Request:
    def __init__(self, file, first, last, worker=None):
        self.file, self.block, self.last, self.worker = file, first, last, worker
        self.left = 0


class _Simulator:
    def __init__(self, trace, settings):
        self.s = s = settings
        self.sizes = {f: size for f, (_, size) in trace.files.items()}
        self.ids = {romm: f for f, (romm, _) in trace.files.items()}
        for r in trace.of(rmtr.READ, rmtr.REQUEST, rmtr.STORAGE_READ):
            if not trace.files.get(r.file, (0, 0))[1]:  # its size was never noted
                self.sizes[r.file] = max(self.sizes.get(r.file, 0), r.offset + r.size)
        self.now, self.events, self.order = 0.0, [], count()
        self.ram, self.disk = OrderedDict(), OrderedDict()
        self.pending = {}  # block -> the threads and workers that wait for it
        self.claimed = set()  # the blocks the background workers are busy with
        self.room = max(1, s.ram // s.block)
        self.disk_room = s.disk // s.block
        self.run = max(1, min(s.run, s.ram) // s.block)
        self.window = min(s.window, self.room - 1, int(self.room * s.window_share)) if s.read_ahead else 0
        self.link, self.running, self.link_time, self.link_version = [], [], 0.0, 0
        self.streams = defaultdict(list)  # file -> [last block, blocks to read ahead], the latest first
        self.active, self.queue, self.working = 0, [], 0  # the game's requests, and busy workers
        self.drive_active, self.game_reads = 0, 0
        self.jobs, self.turn = {}, 0  # file -> the block ranges still to download, in order
        self.loading, self.loader_busy, self.latest = {}, False, None
        self.waits, self.starts, self.requests, self.bytes = [], [], 0, 0
        self.learned = defaultdict(list)
        self._start_state(trace)
        self._learn()
        starts = {}
        for r in trace.of(rmtr.WINDOW):
            starts.setdefault(r.file, r.start)
        for file, at in starts.items():
            self._at(at, self._start_job, file)
        threads = defaultdict(list)
        for r in trace.of(rmtr.READ):
            threads[r.thread].append(r)
        self.playing = len(threads)
        for reads in threads.values():
            self._at(reads[0].start, self._read, _Thread(reads))

    # What the caches held when the recording began, worked out from what was loaded later.
    def _start_state(self, trace):
        unit, seen = trace.block, set()
        stored, loaded = [], []
        settled = {r.file for r in trace.of(rmtr.SETTLED)}
        requested = defaultdict(set)
        for r in trace.of(rmtr.READ, rmtr.REQUEST, rmtr.STORAGE_READ):
            pieces = [(r.file, b) for b in range(r.offset // unit, (r.offset + max(r.size, 1) - 1) // unit + 1)]
            if r.kind == rmtr.REQUEST:
                requested[r.file].update(b for _, b in pieces)
            for p in pieces:
                if p not in seen:
                    if r.kind == rmtr.STORAGE_READ or (r.kind == rmtr.READ and r.detail & rmtr.STORAGE):
                        stored.append(p)
                    elif r.kind == rmtr.READ and r.detail == rmtr.RAM:
                        loaded.append(p)
                    elif r.kind == rmtr.READ:
                        continue  # its request or storage read comes later
                    seen.add(p)
        # A finished download skips what is stored already.
        if self.s.disk:
            for file in settled:
                total = -(-self.sizes[file] // unit)
                if total * unit <= max(self.s.ram, self.s.disk) + unit:
                    stored += [(file, b) for b in range(total) if (file, b) not in seen]
        for pieces, cache in ((stored, self.disk if self.s.disk and not self.s.cold else None), (loaded, self.ram)):
            if cache is None:
                continue
            held = set(pieces)
            for file, b in pieces:
                first, last = b * unit // self.s.block, ((b + 1) * unit - 1) // self.s.block
                for k in range(first, min(last, self._last(file)) + 1):
                    if all((file, u) in held for u in range(k * self.s.block // unit, ((k + 1) * self.s.block - 1) // unit + 1)
                           if u * unit < self.sizes[file]):
                        cache[file, k] = True

    def _learn(self):
        if not self.s.learned:
            return
        seen = set()
        for r in self.s.learned.of(rmtr.READ):
            file = self.ids.get(self.s.learned.files.get(r.file, (None, 0))[0])
            if file is None:
                continue
            for b in range(r.offset // self.s.block, (r.offset + max(r.size, 1) - 1) // self.s.block + 1):
                if (file, b) not in seen and b <= self._last(file):
                    seen.add((file, b))
                    ranges = self.learned[file]
                    if ranges and ranges[-1][1] == b:
                        ranges[-1][1] = b + 1
                    else:
                        ranges.append([b, b + 1])

    def _last(self, file):
        return max(0, (self.sizes[file] - 1) // self.s.block)

    def _at(self, time, action, *args):
        heapq.heappush(self.events, (time, next(self.order), action, args))

    def run_all(self):
        while self.events and self.playing:
            self.now, _, action, args = heapq.heappop(self.events)
            action(*args)
        return Result(self.waits, self.starts, self.requests, self.bytes / 1e6)

    # ---- the game's reads
    def _read(self, t):
        r = t.reads[t.next]
        t.began = self.now
        t.block = r.offset // self.s.block
        t.last = min((r.offset + max(r.size, 1) - 1) // self.s.block, self._last(r.file))
        self._serve(t)

    def _serve(self, t):
        file = t.reads[t.next].file
        while t.block <= t.last:
            key = file, t.block
            if key in self.ram:
                self.ram.move_to_end(key)
                t.block += 1
            elif key in self.pending:
                self._transfer()
                self.pending[key].append(t)
                self._plan()
                return
            elif key in self.disk:
                self.pending[key] = [t]
                self._read_drive(key, True)
                return
            else:
                first = t.block
                for _ in range(self.s.parallel):
                    while first <= t.last and self._has(file, first):
                        first += 1
                    if first > t.last:
                        break
                    last = first
                    while last < min(t.last, first + self.run - 1) and not self._has(file, last + 1):
                        last += 1
                    self._request(_Request(file, first, last))
                    first = last + 1
                self.pending[key].append(t)
                return
        self.waits.append(self.now - t.began + self.s.ram_cost)
        self.starts.append(t.began)
        self._follow(file, t.last)
        t.next += 1
        if t.next < len(t.reads):
            self._at(self.now + self.s.ram_cost + t.pause(), self._read, t)
        else:
            self.playing -= 1

    def _has(self, file, block):
        key = file, block
        return key in self.ram or key in self.pending or key in self.disk

    def _arrived(self, key):
        while len(self.ram) >= self.room:
            self.ram.popitem(last=False)
        self.ram[key] = True
        for waiting in self.pending.pop(key, ()):
            self._at(self.now, self._work if isinstance(waiting, _Worker) else self._serve, waiting)

    # ---- storage
    def _read_drive(self, key, game):
        takes = (self.s.drive_fixed + self.s.block / self.s.drive_rate) * (1 + self.s.drive_shared * self.drive_active)
        self.drive_active += 1
        self.game_reads += game
        self._at(self.now + takes, self._drive_done, key, game)

    def _drive_done(self, key, game):
        self.drive_active -= 1
        self.game_reads -= game
        if key in self.disk:
            self.disk.move_to_end(key)
        self._arrived(key)
        if not game:
            self.loader_busy = False
        self._load()

    def _load(self):
        """Moves the next stored block to RAM, unless the game is reading from storage itself."""
        if self.loader_busy or self.game_reads:
            return
        for file in sorted(self.loading, key=lambda f: f != self.latest):
            work = self.loading[file]
            while work["ahead"] or work["rest"]:
                ahead = bool(work["ahead"])
                ranges = work["ahead"] if ahead else work["rest"]
                if not ahead and len(self.ram) + len(self.pending) >= self.room:
                    work["rest"] = []
                    break
                block = ranges[0][0]
                ranges[0][0] += 1
                if ranges[0][0] >= ranges[0][1]:
                    ranges.pop(0)
                key = file, block
                if key in self.disk and key not in self.ram and key not in self.pending:
                    self.pending[key] = []
                    self.loader_busy = True
                    self._read_drive(key, False)
                    return

    # ---- the background download
    def _start_job(self, file):
        total = self._last(file) + 1
        learned = self.learned[file]
        if self.sizes[file] <= max(self.s.ram, self.s.disk):
            n = min(self.s.buffer, total)
            tail = max(n, total - n)
            self.jobs[file] = [[0, n], [tail, total], [n, tail]]
        else:
            self.jobs[file] = [[1, 1 + self._ahead(file, 0)]]
        if self.s.load_stored and self.disk and self.window:
            self.latest = file
            self.loading[file] = {"last": 0, "ahead": [list(r) for r in learned] + [[1, min(total, 1 + self.window)]], "rest": [[0, total]]}
            self._load()
        self._download()

    def _follow(self, file, last):
        if file not in self.jobs:
            return
        total, after = self._last(file) + 1, last + 1
        if self.sizes[file] > max(self.s.ram, self.s.disk):
            self.jobs[file] = [[after, min(total, after + self._ahead(file, last))]]
        elif (after < total and (file, after) not in self.claimed and (file, after) not in self.ram
              and (file, after) not in self.disk and self._front(file) != after):
            self.jobs[file] = [[after, total], [0, after]]
        work = self.loading.get(file)
        if work and work["last"] != last:
            self.latest, work["last"] = file, last
            work["ahead"] = [[after, min(total, after + self.window)]] if after < total else []
            self._load()
        self._download()

    def _ahead(self, file, last):
        """How many blocks to read ahead of a read that ended in this block."""
        if not self.s.ramp:
            return self.window
        streams = self.streams[file]
        size = min(self.s.ramp, self.window)
        for stream in streams:
            if stream[0] <= last <= stream[0] + stream[1] + 1:
                size = stream[1] if last == stream[0] else min(self.window, stream[1] * 2)
                streams.remove(stream)
                break
        streams.insert(0, [last, size])
        del streams[8:]
        return size

    def _next(self, file):
        """The next range to download, after dropping what is there or claimed; a learned order first."""
        for ranges in (self.learned[file], self.jobs[file]):
            while ranges:
                r = ranges[0]
                while r[0] < r[1] and ((file, r[0]) in self.ram or (file, r[0]) in self.disk or (file, r[0]) in self.claimed):
                    r[0] += 1
                if r[0] < r[1]:
                    return r
                ranges.pop(0)
        return None

    def _front(self, file):
        r = self._next(file)
        return r[0] if r else None

    def _download(self):
        while self.working < self.s.workers:
            files = sorted(f for f in self.jobs if self._front(f) is not None)
            if not files:
                return
            file = next((f for f in files if f > self.turn), files[0])
            self.turn = file
            r = self._next(file)
            first = last = r[0]
            while last + 1 < r[1] and last - first + 1 < self.run and (file, last + 1) not in self.claimed:
                last += 1
            r[0] = last + 1
            self.claimed.update((file, b) for b in range(first, last + 1))
            self.working += 1
            self._work(_Worker(file, first, last))

    def _work(self, worker):
        """Requests what is missing of a worker's run, after waiting for what the game is fetching."""
        while worker.block <= worker.last:
            key = worker.file, worker.block
            if key in self.ram or key in self.disk:
                worker.block += 1
            elif key in self.pending:
                self.pending[key].append(worker)
                return
            else:
                last = worker.block
                while last < worker.last and not self._has(worker.file, last + 1):
                    last += 1
                self._request(_Request(worker.file, worker.block, last, worker))
                return
        self.claimed.difference_update((worker.file, b) for b in range(worker.first, worker.last + 1))
        self.working -= 1
        self._at(self.now, self._download)

    # ---- the connection
    def _request(self, request):
        for b in range(request.block, request.last + 1):
            self.pending[request.file, b] = []
        if not request.worker and self.active >= self.s.slots:
            self.queue.append(request)
        else:
            self._send(request)

    def _send(self, request):
        self._transfer()
        self.active += not request.worker
        self.requests += 1
        self._plan()
        self._at(self.now + self.s.first_byte + self.s.first_byte_load * len(self.running), self._answered, request)

    def _size(self, file, block):
        return min(self.s.block, self.sizes[file] - block * self.s.block)

    def _answered(self, request):
        self._transfer()
        request.left = self._size(request.file, request.block)
        self.link.append(request)
        self._plan()

    def _transfer(self):
        if self.running:
            each = (self.now - self.link_time) * self.s.rate / len(self.running)
            for request in self.running:
                request.left -= each
        self.link_time = self.now

    def _plan(self):
        self.link_version += 1
        self.running = self.link
        if self.s.yields:
            wanted = [r for r in self.link if self._wanted(r)]
            self.running = wanted or self.link
        if self.running:
            left = max(0.0, min(r.left for r in self.running))
            self._at(self.now + left * len(self.running) / self.s.rate, self._progress, self.link_version)

    def _wanted(self, request):
        """Whether the game waits for something in this request."""
        return not request.worker or any(isinstance(w, _Thread) for b in range(request.block, request.last + 1)
                                         for w in self.pending.get((request.file, b), ()))

    def _progress(self, version):
        if version != self.link_version:
            return
        self._transfer()
        for request in [r for r in self.running if r.left < 1]:
            key = request.file, request.block
            self.bytes += self._size(*key)
            if self.disk_room:
                while len(self.disk) >= self.disk_room:
                    self.disk.popitem(last=False)
                self.disk[key] = True
            self._arrived(key)
            request.block += 1
            if request.block <= request.last:
                request.left += self._size(request.file, request.block)
                continue
            self.link.remove(request)
            if request.worker:
                self._at(self.now, self._work, request.worker)
                continue
            self.active -= 1
            if self.queue:
                self._send(self.queue.pop(0))
        self._plan()


def simulate(trace, settings):
    return _Simulator(trace, settings).run_all()


def middle(trace, settings, runs):
    """The summary of the run with the median waiting time."""
    results = []
    for seed in range(runs):
        g = random.Random(seed)
        varied = replace(settings, rate=settings.rate * g.uniform(.995, 1.005),
                         first_byte=settings.first_byte * g.uniform(.99, 1.01)) if runs > 1 else settings
        results.append(simulate(trace, varied).summary())
    return sorted(results)[runs // 2]


def estimate(trace):
    """The connection's and the drive's speed in a recording, as Settings fields."""
    out = {}
    requests = [r for r in trace.of(rmtr.REQUEST) if not r.detail & rmtr.FAILED]
    if requests:
        # A download that made way for the game counts as if it had begun that much later.
        transfers = [(r.start + r.first + r.held, r.start + r.duration) for r in requests]
        others = [sum(a < r.start + r.first and r.start < b for a, b in transfers) for r in requests]
        alone = [r.first for r, n in zip(requests, others) if n == 0]
        shared = [(r.first, n) for r, n in zip(requests, others) if n]
        out["first_byte"] = quantile(alone or [r.first for r in requests], .5)
        if alone and shared:
            out["first_byte_load"] = max(0.0, quantile([(first - out["first_byte"]) / n for first, n in shared], .5))
        busy, end = 0.0, 0.0
        for a, b in sorted(transfers):
            busy += max(0.0, b - max(a, end))
            end = max(end, b)
        if busy:
            out["rate"] = sum(r.size for r in requests) / busy
    reads = [r for r in trace.of(rmtr.STORAGE_READ) if r.size == trace.block]
    if reads:
        usual = Settings.drive_fixed + trace.block / Settings.drive_rate
        measured = quantile([r.duration for r in reads], .5) / usual
        out["drive_fixed"] = Settings.drive_fixed * measured
        out["drive_rate"] = Settings.drive_rate / measured
    hits = [r.duration for r in trace.of(rmtr.READ) if r.detail == rmtr.RAM]
    out["ram_cost"] = quantile(hits, .5)
    return out


def recorded_settings(trace):
    cache = trace.cache
    ahead = cache.get("read_ahead", {})
    disk = cache.get("disk", {})
    return Settings(
        block=trace.block,
        ram=cache.get("max_size_mib", 2048) * MIB,
        disk=disk.get("max_size_mib", 0) * MIB if disk.get("path") else 0,
        workers=cache.get("background_workers", 2),
        slots=cache.get("foreground_slots", 1),
        buffer=cache.get("initial_buffer_blocks", 8),
        window=ahead.get("maximum_blocks", 64),
        window_share=ahead.get("maximum_cache_fraction", .25),
        read_ahead=ahead.get("enabled", True),
        yields=any(r.held for r in trace.of(rmtr.REQUEST)),
        **estimate(trace),
    )


def variants(base, trace):
    yield "as recorded", base
    yield "nothing stored at the start", replace(base, cold=True)
    yield "nothing stored, learned order", replace(base, cold=True, learned=trace)
    yield "learned order", replace(base, learned=trace)
    yield "without loading stored blocks ahead", replace(base, load_stored=False)
    for mib in (.25, .5, 2):
        if int(mib * MIB) != base.block:
            yield f"{mib:g} MiB blocks", replace(base, block=int(mib * MIB), window=int(base.window * base.block / (mib * MIB)))
    for run in (2, 4, 16):
        yield f"requests of up to {run} MiB", replace(base, run=run * MIB)
    for workers in (2, 4, 8):
        if workers != base.workers:
            yield f"{workers} background downloads", replace(base, workers=workers)
    yield "downloads make way for the game", replace(base, yields=True)
    yield "large reads in 4 requests at once", replace(base, parallel=4)
    yield "read ahead 4 blocks after a jump", replace(base, ramp=4)
    yield "these three together", replace(base, yields=True, parallel=4, ramp=4)
    yield "these three and a learned order", replace(base, cold=True, yields=True, parallel=4, ramp=4, learned=trace)
    yield "200 ms more to the first byte", replace(base, first_byte=base.first_byte + .2)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("recording")
    parser.add_argument("--learn-from", help="an earlier recording of the same game, for the learned order")
    parser.add_argument("--set", action="append", default=[], metavar="NAME=VALUE", help="change a setting for every run, as in workers=3")
    parser.add_argument("--runs", type=int, default=5, help="runs per row (default: 5)")
    args = parser.parse_args()
    trace = rmtr.load(args.recording)
    base = recorded_settings(trace)
    for item in args.set:
        name, value = item.split("=", 1)
        base = replace(base, **{name: type(getattr(base, name))(float(value))})
    reads = [r.duration for r in trace.of(rmtr.READ)]
    starts = [r.start for r in trace.of(rmtr.READ)]
    print(f"Connection: first byte after {base.first_byte * 1000:.0f} ms, {base.rate / 1e6:.1f} MB/s. "
          f"A block from storage: {(base.drive_fixed + base.block / base.drive_rate) * 1000:.1f} ms.\n")
    print(f"{'':38} {'waiting':>9} {'over 20 ms':>11} {'longest':>9} {'first min.':>10} {'requests':>9} {'MB':>7}")

    def row(name, values):
        total, slow, longest, early, requests, megabytes = values
        print(f"{name:38} {total:7.2f} s {slow:11} {longest * 1000:6.0f} ms {early:8.2f} s {requests:9} {megabytes:7.0f}")

    requests = trace.of(rmtr.REQUEST)
    recorded = Result(reads, starts, len(requests), sum(r.size for r in requests) / 1e6)
    row("the recording itself", recorded.summary())
    learned = rmtr.load(args.learn_from) if args.learn_from else trace
    rows = list(variants(base, learned))
    with multiprocessing.Pool(min(8, os.cpu_count() or 1)) as pool:
        summaries = pool.starmap(middle, [(trace, settings, args.runs) for _, settings in rows])
    for (name, _), summary in zip(rows, summaries):
        row(name, summary)
        if name == "as recorded":
            actual = sum(reads)
            off = abs(summary[0] - actual) / actual if actual else 0
            print(f"{'':38} off by {off:.0%}" + ("" if off <= .15 else ": too much to trust the rows below"))


if __name__ == "__main__":
    main()
