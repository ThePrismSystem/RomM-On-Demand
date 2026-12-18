# Streaming recordings

An app can record what the engine does during a play session: every read of the game, every download, storage access and eviction, and the slow frames. These tools read such a recording on a computer. They need Python 3.8 or newer and nothing else.

## Making a recording

In an app built with the Android kit, turn on **Record streaming trace** in the RomM settings and play. Each session is saved as `RomM/traces/<date>-<time>.rmtr` in the app's external files folder, and the newest ten are kept. Other hosts call `romm_engine_start_trace` and `romm_engine_stop_trace`.

A recording holds file ids from RomM, positions, sizes and times. It has no server address, account or file names.

## What happened

    python3 report.py session.rmtr
    python3 report.py first.rmtr second.rmtr

The report shows how long the game waited and for what, the first minute, the longest waits with their cause, and how many slow frames came during a wait. With a second recording of the same game it also shows how alike the two are, which tells whether a learned order could help.

## What other settings would have done

    python3 simulate.py session.rmtr
    python3 simulate.py second.rmtr --learn-from first.rmtr
    python3 simulate.py session.rmtr --set workers=2 --set slots=2

The simulator replays the recorded reads against other block sizes, request sizes, numbers of downloads and connections. Its first row uses the recorded settings and says how far it is from the recording. If that is more than 15%, don't trust the other rows.

It assumes that the game does the same reads with the same pauses, however long they take, and that the server's speed stays the same.

## Tests

    python3 -m unittest

The format is described in `src/trace.hpp`.
