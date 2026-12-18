"""python3 -m unittest, from this folder."""
import os
import tempfile
import unittest
from dataclasses import replace

import report
import rmtr
from rmtr import MIB, record
from simulate import Settings, estimate, recorded_settings, simulate

GAME = 100 * MIB


def trace(*records, size=GAME, **cache):
    files = [record(rmtr.FILE, 0, offset=size, size=7)]
    return rmtr.Trace({"settings": {"cache": {"block_size_mib": 1, **cache}}}, files + list(records))


def read(start, block, size=1, thread=0, detail=rmtr.NETWORK, duration=0.0, file=0):
    return record(rmtr.READ, start, duration, int(block * MIB), size, file, thread, detail)


def window(start=0.0, block=0):
    return record(rmtr.WINDOW, start, offset=block * MIB, size=100)


def stored(start, block):
    return record(rmtr.STORAGE_READ, start, .01, block * MIB, MIB)


# 100 ms to the first byte, then a 1 MiB block every 100 ms; 20 ms to read one from storage.
def settings(**changes):
    values = dict(block=MIB, ram=1000 * MIB, disk=0, first_byte=.1, rate=10 * MIB, drive_fixed=.01,
                  drive_rate=100 * MIB, ram_cost=0, slots=4)
    return Settings(**{**values, **changes})


def waits(t, s):
    return [round(w, 4) for w in simulate(t, s).waits]


class SimulatorTest(unittest.TestCase):
    def test_a_missing_block_takes_one_request(self):
        self.assertEqual(waits(trace(read(0, 3)), settings()), [.2])

    def test_a_block_in_ram_costs_nothing(self):
        self.assertEqual(waits(trace(read(0, 3), read(1, 3)), settings()), [.2, 0])

    def test_missing_neighbors_share_a_request(self):
        result = simulate(trace(read(0, 0, 3 * MIB)), settings())
        self.assertEqual((round(result.waits[0], 4), result.requests), (.4, 1))
        result = simulate(trace(read(0, 0, 3 * MIB)), settings(run=MIB))
        self.assertEqual((round(result.waits[0], 4), result.requests), (.6, 3))

    def test_parallel_requests_share_the_connection(self):
        self.assertEqual(waits(trace(read(0, 3), read(0, 50, thread=1)), settings()), [.3, .3])

    def test_a_read_waits_for_a_free_slot(self):
        self.assertEqual(waits(trace(read(0, 3), read(0, 50, thread=1)), settings(slots=1)), [.2, .4])

    def test_a_read_waits_for_the_rest_of_a_block_on_its_way(self):
        self.assertEqual(waits(trace(read(0, 3), read(.15, 3, thread=1)), settings()), [.2, .05])

    def test_a_block_is_ready_before_the_rest_of_its_request(self):
        self.assertEqual(sorted(waits(trace(read(0, 0, 4 * MIB), read(0, 1, thread=1)), settings())), [.3, .5])

    def test_pauses_stay_as_recorded(self):
        # Recorded: 0.5 s of waiting and then 0.3 s of the game's own work.
        t = trace(read(0, 3, duration=.5), read(.8, 4, duration=.5))
        result = simulate(t, settings())
        self.assertEqual([round(s, 4) for s in result.starts], [0, .5])

    def test_stored_blocks_are_read_from_storage(self):
        t = trace(read(0, 3, detail=rmtr.STORAGE), stored(0, 3))
        self.assertEqual(waits(t, settings(disk=GAME)), [.02])
        self.assertEqual(waits(t, settings(disk=GAME, cold=True)), [.2])

    def test_what_was_in_ram_at_the_start_still_is(self):
        self.assertEqual(waits(trace(read(0, 3, detail=rmtr.RAM)), settings()), [0])

    def test_the_download_runs_ahead_of_the_game(self):
        t = trace(window(), read(5, 0), read(5, 20))
        self.assertEqual(waits(t, settings()), [0, 0])

    def test_it_ends_with_the_last_read(self):
        # A request of 8 blocks ends after 0.9 s, and the first block of the next one comes after 1.1 s.
        self.assertEqual(simulate(trace(window(), read(1.01, 0)), settings(workers=1)).megabytes, 8 * MIB / 1e6)

    def test_the_download_follows_a_jump(self):
        # Block 60 isn't there after 1 s, but the one after it is, soon after the jump.
        result = waits(trace(window(), read(1, 60), read(2, 61)), settings(workers=1))
        self.assertGreater(result[0], 0)
        self.assertEqual(result[1], 0)

    def test_a_download_waits_for_the_block_the_game_is_fetching(self):
        # The worker's first run is blocks 0 to 7; the game fetches block 0 until 0.2 s.
        t = trace(read(0, 0), window(.01), read(.21, 1, thread=1), read(.21, 1, thread=2))
        result = simulate(t, settings(workers=1))
        self.assertEqual([round(w, 4) for w in result.waits], [.2, .19, .19])
        self.assertEqual(result.requests, 2)

    def test_only_the_window_is_downloaded_when_the_file_fits_nowhere(self):
        t = trace(window(), read(0, 10), read(9, 10))
        result = simulate(t, settings(ram=40 * MIB, window=8))
        # Blocks 1 to 8 before the read, block 10 for it, and 11 to 18 after it.
        self.assertEqual(result.megabytes, (8 + 1 + 8) * MIB / 1e6)

    def test_stored_blocks_are_loaded_ahead(self):
        t = trace(window(), *(stored(5 + b / 100, b) for b in range(100)), read(5, 30, detail=rmtr.STORAGE))
        self.assertEqual(waits(t, settings(disk=GAME)), [0])
        self.assertEqual(waits(t, settings(disk=GAME, load_stored=False)), [.02])

    def test_the_oldest_block_leaves_ram_first(self):
        t = trace(read(0, 1), read(1, 2), read(2, 1), read(3, 3), read(4, 1), read(5, 2))
        self.assertEqual(waits(t, settings(ram=2 * MIB)), [.2, .2, 0, .2, 0, .2])

    def test_a_learned_order_comes_first(self):
        t = trace(window(), read(1, 60), read(1.1, 61))
        self.assertGreater(waits(t, settings(workers=1))[0], 0)
        self.assertEqual(waits(t, settings(workers=1, learned=t)), [0, 0])

    def test_a_learned_order_also_works_for_a_file_that_fits_nowhere(self):
        t = trace(window(), read(0, 5), read(3, 60), read(6, 61))
        s = settings(ram=40 * MIB, window=2, workers=1)
        self.assertGreater(waits(t, s)[1], 0)
        self.assertEqual(waits(t, replace(s, learned=t))[1:], [0, 0])

    def test_downloads_can_make_way_for_the_game(self):
        # The download of blocks 0 to 7 has the connection to itself until 0.2 s.
        t = trace(window(), read(.2, 50))
        self.assertEqual(waits(t, settings(workers=1)), [.3])
        self.assertEqual(waits(t, settings(workers=1, yields=True)), [.2])
        # A second one that waits for its first byte doesn't stop it.
        self.assertEqual(simulate(trace(window(), read(0, 50)), settings(workers=1, yields=True)).requests, 2)

    def test_a_download_the_game_waits_for_goes_on(self):
        t = trace(window(), read(.2, 2))
        self.assertEqual(waits(t, settings(workers=1, yields=True)), [.2])

    def test_a_large_read_can_use_several_requests(self):
        # Over a connection that isn't the limit, the wait for the first byte counts once.
        t = trace(read(0, 0, 4 * MIB))
        self.assertEqual(waits(t, settings(run=MIB)), [.8])
        self.assertEqual(waits(t, settings(run=MIB, parallel=4)), [.5])

    def test_read_ahead_can_start_small_after_a_jump(self):
        s = settings(ram=40 * MIB, window=8, workers=1, ramp=2)
        # 2 blocks from the start of the file, the block at 50 and 2 after it.
        self.assertEqual(simulate(trace(window(), read(5, 50), read(9, 50)), s).megabytes, 5 * MIB / 1e6)
        # Reading on doubles it: 51 and 52 after the first read, then up to 55.
        self.assertEqual(simulate(trace(window(), read(5, 50), read(9, 51), read(15, 51)), s).megabytes, 8 * MIB / 1e6)

    def test_other_transfers_delay_the_first_byte(self):
        t = trace(read(0, 3, 4 * MIB), read(.15, 50, thread=1))
        alone, loaded = (simulate(t, settings(first_byte_load=x)).waits for x in (0, .05))
        self.assertGreater(sum(loaded), sum(alone))

    def test_smaller_blocks_arrive_sooner(self):
        self.assertEqual(waits(trace(read(0, 3)), settings(block=MIB // 4)), [.125])

    def test_a_download_that_made_way_is_not_taken_for_a_slow_one(self):
        requests = [record(rmtr.REQUEST, 2 * t, 1.3, t * MIB, 2 * MIB, first=.1, held=1, detail=rmtr.BACKGROUND)
                    for t in range(5)]
        estimated = estimate(trace(*requests))
        self.assertAlmostEqual(estimated["rate"], 10 * MIB, -4)
        self.assertTrue(recorded_settings(trace(*requests)).yields)
        self.assertFalse(recorded_settings(trace(read(0, 1))).yields)

    def test_the_connection_is_estimated_from_the_recording(self):
        requests = [record(rmtr.REQUEST, t, .3, t * MIB, 2 * MIB, first=.1) for t in range(5)]
        estimated = estimate(trace(*requests))
        self.assertAlmostEqual(estimated["first_byte"], .1, 3)
        self.assertAlmostEqual(estimated["rate"], 10 * MIB, -4)


class ReportTest(unittest.TestCase):
    def test_a_recording_survives_being_written_and_read(self):
        t = trace(read(1.5, 3, 100, thread=2, duration=.25))
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "a.rmtr")
            rmtr.save(path, t.header, t.records)
            with open(path, "ab") as f:
                f.write(b"cut off")
            again = rmtr.load(path)
        self.assertEqual(again.records, t.records)
        self.assertEqual(again.files, {0: (7, GAME)})
        self.assertEqual(again.block, MIB)

    def test_waits_are_split_by_source(self):
        t = trace(read(0, 0, duration=.1), read(1, 0, detail=rmtr.RAM), read(2, 0, detail=rmtr.RAM | rmtr.STORAGE, duration=.03))
        self.assertEqual(report.by_source(t), {"new download": (1, .1, 1, .1), "storage": (1, .03, 1, .03), "RAM": (1, 0, 0, 0)})

    def test_a_wait_is_traced_to_the_download_it_waited_for(self):
        t = trace(read(1, 5, duration=.2, detail=rmtr.WAITED),
                  record(rmtr.REQUEST, .9, .4, 4 * MIB, 4 * MIB, detail=rmtr.BACKGROUND, first=.06),
                  record(rmtr.REQUEST, .9, .4, 50 * MIB, 4 * MIB, detail=rmtr.BACKGROUND, first=.06))
        self.assertIn("background request of 4.0 MiB", report.cause(t, t.of(rmtr.READ)[0]))

    def test_slow_frames_are_matched_with_waits(self):
        t = trace(read(1, 5, duration=.2), record(rmtr.FRAME, 1.1, .05), record(rmtr.FRAME, 3, .05))
        self.assertEqual(report.slow_frames(t), (2, 1))

    def test_downloads_after_the_last_read_are_reported(self):
        t = trace(read(1, 5, duration=.5), record(rmtr.REQUEST, 1, 6.5, size=MIB))
        self.assertEqual(report.unsettled(t), [(0, 6.0)])

    def test_two_sessions_are_compared_by_their_first_reads(self):
        a = trace(*(read(i, b) for i, b in enumerate([0, 10, 20, 30])))
        b = trace(*(read(i, b) for i, b in enumerate([0, 20, 10, 30, 40])))
        share, order = report.alike(a, b)
        self.assertEqual((share, order), (.8, .75))


if __name__ == "__main__":
    unittest.main()
