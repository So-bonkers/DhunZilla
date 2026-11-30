---
id: WP-1031
title: readMidiNotes() - the notes of a standard MIDI file as one plain list of notes in seconds
phase: C
status: ready
depends_on: []
estimate_agent_hours: 2
human_review: none
touches: [include/MidiFileReader.h, src/core/MidiFileReader.cpp, src/core/CMakeLists.txt, tests/src/core/MidiFileReaderTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists
The milestone is *audio to MIDI*. The transcriber job (a later package) writes a standard MIDI file (`.mid`) next
to the stem it transcribed; the package after that has to put its notes on a MIDI clip so the user can edit and
play them. What is missing, and what this package is, is the first step only: **read a `.mid` file and hand back
its notes as plain data in seconds.** No clip, no track, no engine, no GUI, no CLI action - one function, one
struct, exact errors, nothing that can crash or hang on a hostile file.

Measured on the base commit `76e0c089fa8b`, verify it yourself:

- **The only SMF reader in the tree is a plugin, and it is not reusable here.** `include/` has no MIDI file reader
  at all (`ls include | grep -i midi` gives the live-MIDI classes, `MidiEvent.h` and `MidiClip.h`). `MThd` appears
  in `plugins/MidiImport/MidiImport.cpp` and in its bundled `portsmf` only. That plugin is registered as
  `Plugin::Type::ImportFilter` (`plugins/MidiImport/MidiImport.cpp:65-72`) and its entry point is
  `bool MidiImport::readSMF(TrackContainer* tc)` (`plugins/MidiImport/MidiImport.cpp:274`): it builds tracks and
  clips inside a `TrackContainer`, and it puts the file's tempo map into the *song* as a tempo automation track
  (`plugins/MidiImport/MidiImport.cpp:339-355`, `tap->putValue(...)` on `Engine::getSong()->tempoModel()`). This
  package must not use it: no `plugins/` include, no `TrackContainer`, no `Engine` (probed).
- **A plain struct + `std::optional` + `QString* error` is the shape this fork already uses** for exactly this kind
  of function: `include/QuantizeNotes.h` (WP-1019) has `struct NoteInTicks { int position; int length; int key;
  int volume; bool operator==(...) const = default; }` and
  `quantizeNotes(..., QString* error = nullptr)`; `include/StemBundle.h` (WP-1003) and `include/EstimateKey.h`
  (WP-1020) do the same. This package follows it with seconds instead of ticks.
- **The transcriber's real file is 51 bytes** (14 header + 8 chunk header + 29 event bytes) and decodes exactly as
  spec'd below; its bytes are the first fixture:
  `4d546864 00000006 0000 0001 01e0 4d54726b 0000001d 00ff510307a120 00903c5a 8360803c40 0090405a 8360804040 00ff2f00`
  - one track, PPQ 480, set-tempo 500000 µs/quarter, note 60 (velocity 0x5a) for 480 ticks, then note 64
    (velocity 0x5a) for 480 ticks, then end of track. At 500000 µs/quarter a quarter (480 ticks) is 0.5 s, so the
    answer is `{0.0, 0.5, 60, 90/127, 0}` and `{0.5, 0.5, 64, 90/127, 0}` - two notes, back to back at 0.5 s.

## Spec - normative (this task file is the contract)

### Files (these 5 source files, plus the task file; stage no others)
- `include/MidiFileReader.h` (new) - the struct and the function below, in `namespace lmms`, include guard
  `LMMS_MIDI_FILE_READER_H`, GPL header like `include/QuantizeNotes.h`. It needs `<optional>`, `<vector>`,
  `<QString>` and `"lmms_export.h"` - nothing else.
- `src/core/MidiFileReader.cpp` (new) - the implementation, in LMMS style (tabs, `namespace lmms`). Its includes
  are its own header, C++ standard headers and `<QFile>`; no other LMMS header, no `plugins/`, no engine, no GUI
  (probed).
  **Nothing is logged or printed.** None of these identifiers may appear anywhere in the two new source files - not
  in a comment either: `qDebug`, `qInfo`, `qWarning`, `qCritical`, `qFatal`, `qCDebug`, `qCInfo`, `qCWarning`,
  `qCCritical`, `cout`, `cerr`, `clog`, `std::cout`, `std::cerr`, `std::clog`, `printf`, `fprintf`, `sprintf`,
  `puts`, `fputs`, `stdout`, `stderr` (probed). The function reports through its return value and `*error` only.
- `src/core/CMakeLists.txt` - ONE added line `	core/MidiFileReader.cpp`, keeping that list in its existing sorted
  order (it belongs between `core/Microtuner.cpp` and `core/MixHelpers.cpp`). Add nothing else, change nothing else.
- `tests/src/core/MidiFileReaderTest.cpp` (new) - QtTest class `MidiFileReaderTest`,
  `QTEST_GUILESS_MAIN(MidiFileReaderTest)`; fixtures are bytes written into a `QTemporaryDir` (never fixed paths).
  The test class has at least these private slots, named exactly like this (probed: the check looks for
  `void <name>` for each): `transcriberFile`, `defaultTempoIs120Bpm`, `tempoChangeInsideNote`,
  `runningStatusAfterSysex`, `noteOnWithVelocityZeroIsNoteOff`, `secondNoteOnEndsTheFirst`,
  `unterminatedNoteEndsAtTrackEnd`, `sortedByStartKeyChannel`, `notesAreMatchedWithinOneTrackOnly`,
  `metaSysexAndOtherEventsIgnored`, `filesWithoutNotesParse`, `errorStrings`, `hostileFilesAreRefused`.
  Every message of the error table must also be present in that file as one literal string, cut where the table
  cuts it - `cannot read `, `bad SMF header length `, `unsupported format `, `truncated track chunk in track `,
  `missing MTrk chunk in track `, `truncated event in track `, `invalid var length in track `,
  `no running status in track `, `invalid data byte in track `, `bad set tempo length in track `,
  `invalid tempo in track `, `sysex not terminated in track `, `tick position too large in track `,
  `too many notes in track `, `file too large`, `not a SMF file`, `no tracks`, `too many tracks`,
  `SMPTE division not supported`, `invalid division` (probed by a literal search of the file; a message built at
  run time from fragments does not count).
- `tests/CMakeLists.txt` - ONE added line `	src/core/MidiFileReaderTest.cpp`, keeping that list in its existing
  sorted order (it belongs between `src/core/MathTest.cpp` and `src/core/ProjectSummaryTest.cpp`).
(+ `TASKS/WP-1031-readmidinotes-standard-midi-file.md` with the Handoff report filled.)

### Interface (exactly this)
```cpp
struct MidiFileNote
{
	double start = 0.0;    // seconds from the start of the file
	double length = 0.0;   // seconds; 0.0 happens for a note re-struck at its own tick
	int key = 0;           // MIDI key number, 0..127
	double velocity = 0.0; // the MIDI velocity byte / 127, so 1/127 .. 1
	int channel = 0;       // MIDI channel, 0..15

	bool operator==(const MidiFileNote& other) const = default;
};

LMMS_EXPORT std::optional<std::vector<MidiFileNote>> readMidiNotes(const QString& path, QString* error = nullptr);
```
`path` is the file to read. `error` may be null; when it is not null and the file is refused, it gets the message
from the table below, and on success it is left exactly as it was. Nothing else is exported; there is no class.

### Reading the file - normative
1. **Only a standard MIDI file is accepted.** `MThd` at offset 0, a header at least 14 bytes long, the header's
   4-byte length field exactly 6, a format of 0 or 1, a track count of at least 1, and a division whose high bit
   (bit 15) is clear and whose value is not 0. A division with bit 15 set is the SMPTE form and is **refused**.
   The track count from the header is the number of track chunks read, whatever the format (a format-0 file that
   carries three chunks is read as three chunks, not refused).
2. **Track chunks.** Chunks follow the header back to back, starting at offset 14. Each chunk starts with `MTrk`
   and its own 4-byte big-endian byte count. A chunk's events are read inside its own byte count and nothing
   beyond it; bytes of the chunk the events did not use, and bytes after the last chunk, are skipped.
3. **Delta times** are SMF variable-length numbers: 1 to 4 bytes, big-endian 7-bit groups, the high bit set on
   every byte but the last. A number needing more than 4 bytes is refused. Each track counts ticks from 0; a tick
   position above 100000000 in one track is refused.
4. **Running status.** A status byte of `0x80` to `0xEF` becomes the current status for that track; a following
   event whose first byte is a data byte (bit 7 clear) reuses it, keeping its channel. Nothing else changes the
   current status: meta events (0xFF), system exclusions (0xF0) and escapes (0xF7) - rules 5 and 6 - and the unused
   system statuses of rule 7 (`0xF1-0xF6` and `0xF8-0xFE`) all leave it exactly as it was. A data byte where an
   event should start, with no status seen yet in that track, is refused.
5. **Meta events** are `0xFF`, a type byte, a variable-length length, then that many bytes; the length must fit the
   chunk. Any type is accepted and its bytes ignored - unknown meta events are not an error. Type `0x2F` ends the
   track: nothing after it **in that chunk** is read as an event, and the next track chunk is read normally
   (rule 2). Type `0x51` is a tempo change: its length must be exactly 3 and its 24-bit value must not be 0.
6. **System exclusions and escapes.** `0xF0` is followed by a variable-length length and that many bytes, whose
   last one must be `0xF7` (an exclusion of length 0, or one not ending in `0xF7`, is refused). `0xF7` (an escape)
   is followed by a length and that many bytes, no terminator required. Neither carries a note.
7. **Status bytes `0xF1-0xF6` and `0xF8-0xFE`** - the system real-time and common messages, which standard MIDI
   files do not use; `0xF0`, `0xF7` and `0xFF` are excluded, they carry their own bytes (rules 5 and 6) - are
   skipped: they consume no data bytes **and leave the current status of rule 4 unchanged**, so the byte after such
   a status is the delta time of the next event, not one of its data bytes. A file using them is parsed from there
   on as whatever the following bytes happen to look like; that is accepted behaviour, not an error.
8. **Data bytes of a channel event** are read for validity but only note events act on them: 0xCn and 0xDn carry
   one data byte, 0x80-0xBF, 0xE0-0xEF and everything else in 0x80..0xEF carry two. A data byte with bit 7 set is
   refused; running past the end of the chunk while reading an event is refused. Note-off (0x8n), after-touch
   (0xAn), control change (0xBn), program change (0xCn), channel pressure (0xDn) and pitch bend (0xEn) start no
   note; only their bytes are consumed.
9. **Notes.** A note-on (0x9n) whose velocity byte is greater than 0 starts a note for that key and channel, at the
   current tick, remembering its velocity. A note-off (0x8n) ends the note sounding on that key and channel at the
   current tick; if none is sounding, nothing happens. A note-on whose velocity byte is 0 **is a note-off**: it ends
   the sounding note and starts nothing. A second note-on on a key and channel that is already sounding ends the
   first note at that very tick (so a length of 0.0 s is possible) and starts the new one with its own velocity.
   A note is matched only within its own track: a note-off in one track never ends a note of another. Every one of
   the 128 keys on each of the 16 channels keeps its own sounding note - key 127 on channel 15 is an ordinary pair,
   and no pair's note is ever ended or overwritten by the events of another pair.
10. **A note that is never turned off** ends at the tick its track reached when it stopped reading - the tick of its
    last event, the delta of the end-of-track event included - so its length is not 0 unless the track ended on the
    tick the note started.
11. **Velocity** is the MIDI velocity byte divided by 127.0, so 127 gives exactly 1.0 and 1 gives 1/127.
12. **Tempo.** Every `0x51` meta event of **every** track joins one tempo map, sorted by tick; several of them at
    the same tick, the last one in file order wins (so the order of events at one tick must survive any sorting, for any number of them); before the first one the tempo is 500000 microseconds per
    quarter note (120 BPM). A tick's time is the sum over the segments it lies in: `(ticks / division) *
    microseconds per quarter`, divided by 1e6 to get seconds, with no rounding of intermediate values. A tempo
    change in the middle of a note splits that note: each of its halves is measured at the tempo in force there.
    `set tempo` events of a track that carries no notes still count.
13. **The result is sorted**: by `start`, then `key`, then `channel`, all ascending. Notes equal in all three keep
    the order of their note-on events (tracks in file order), whatever their lengths and velocities are and however many there are (a stable sort). The order is therefore fully determined by the file,
    and a second call on the same file returns exactly the same list.
14. **Nothing hostile gets through**, and in every one of these cases the call returns `std::nullopt` and no partial
    notes: a file larger than 33554432 bytes; more than 512 tracks; more than 20000 notes started in one file (the
    count is over the whole file, the message names the track where the limit was crossed). A file that is a
    directory, missing or unreadable is refused as `cannot read <path>`. No call may hang or crash, whatever bytes
    it is given: ticks are converted through cumulative segment times (a binary search or one merged pass, never a scan of the
    whole tempo map per note), so 20000 notes over 1.5 million set tempo events are read in under 10 s. A `path` that names
    something other than a regular file or a directory (a FIFO, a device) is out of scope.
15. **The function is pure**: it only reads the file, keeps no state between calls, and never touches the engine,
    a song, a clip or the network.

### The errors - exactly these strings, and this order
The first failure found decides the message; where two could apply, the one checked first wins. `<i>` is the
zero-based index of the track, `<n>` the number read from the file, in unsigned decimal (a header length of `0xFFFFFFFF` prints `4294967295`).

| message | when |
|---|---|
| `cannot read <path>` | the file cannot be opened (missing, a directory, no permission) |
| `file too large` | more than 33554432 bytes |
| `not a SMF file` | fewer than 14 bytes, or no `MThd` at offset 0 |
| `bad SMF header length <n>` | the header length field is not 6 |
| `unsupported format <n>` | format is neither 0 nor 1 |
| `no tracks` | track count is 0 |
| `too many tracks` | track count is more than 512 |
| `SMPTE division not supported` | division has bit 15 set |
| `invalid division` | division is 0 |
| `truncated track chunk in track <i>` | fewer than 8 bytes left for the chunk's `MTrk` and length, or the chunk's byte count runs past the end of the file |
| `missing MTrk chunk in track <i>` | the 4 bytes at the chunk's start are not `MTrk` |
| `truncated event in track <i>` | a delta time, a `0xFF` with no type byte left, a meta, `0xF0` or `0xF7` length, their bytes, or a channel event's data bytes run past the end of the chunk; or a delta time is the last thing in the chunk, with no event after it |
| `invalid var length in track <i>` | a variable-length number needs more than 4 bytes |
| `no running status in track <i>` | an event starts with a data byte and no status was seen in that track yet |
| `invalid data byte in track <i>` | a channel event's data byte has bit 7 set |
| `bad set tempo length in track <i>` | a `0x51` meta event whose length is not 3 |
| `invalid tempo in track <i>` | a `0x51` meta event whose 24-bit value is 0 |
| `sysex not terminated in track <i>` | a `0xF0` exclusion of length 0, or not ending with `0xF7` |
| `tick position too large in track <i>` | the tick position of one track exceeds 100000000 |
| `too many notes in track <i>` | more than 20000 notes started in the file |

Order that is pinned by name, because an implementation could easily pick differently: the header is checked in the
table's own order (so a file that is both format 2 and SMPTE gives `unsupported format 2`, and one that is both
0 tracks and SMPTE gives `no tracks`); a chunk is checked for size **before** it is checked for `MTrk` (a 3-byte
remainder gives `truncated track chunk in track <i>`, not `missing MTrk chunk in track <i>`); a chunk whose byte
count lies about the file is caught before its events are read (so it is `truncated track chunk`, never
`truncated event`), and a header that is exactly the 14 bytes of `MThd`, length, format, track count and division -
a valid header with no chunk after it - is therefore `truncated track chunk in track 0`, not `not a SMF file`; the
file-level bounds (`file too large`, `too many tracks`) are caught before any chunk is read at all. Inside a chunk:
the tick limit is applied immediately after each delta time, **before** that event's own bytes are looked at (a
delta that crosses the limit is `tick position too large in track <i>` even if the event after it is missing or
malformed); a variable-length number of four continuation bytes is `invalid var length in track <i>` even when the
chunk ends right after its fourth byte (a number cut short by the chunk end is the `truncated event` case); and a
meta event's byte count is checked against the chunk **before** the `0x51` rules - a `0x51` whose length promises
more bytes than the chunk holds is `truncated event in track <i>`, not `bad set tempo length in track <i>`. The same holds
for an `0xF0` or `0xF7` payload: it is checked against the chunk **before** the `0xF7` terminator rule. The data bytes of a
channel event are read and validated one at a time, so a first byte with bit 7 set is `invalid data byte in track <i>` even
when the second one is missing. No byte behind the end of a chunk is ever read as part of that chunk: a delta time with
nothing after it is `truncated event in track <i>` (after the tick limit), also when another chunk follows.

## Acceptance criteria
- `bash <kit>/loop/tools/lz_build.sh "$PWD" --test --out <dir>` builds warning-free and `ctest` passes, including
  `MidiFileReaderTest`.
- The five files of `touches:` are exactly the files that change; each CMakeLists gets its one added line in sorted
  order and nothing else changes there; no submodules touched.
- The interface is exactly the code block above: same names, same types, same default argument, `LMMS_EXPORT` on
  the function.
- Every rule 1-15 and every one of the 20 error strings is demonstrated by a test in `MidiFileReaderTest`, with the
  exact message compared (`QCOMPARE`), including: the transcriber's 51-byte file giving the two notes above;
  running status surviving a sysex; velocity 0; a re-note ending the first note at 0.0 s length; an unterminated
  note ending at the track's last tick; a tempo change inside a note and one from another track; the sorted order
  across tracks; and each bound (`33554432`, `512`, `20000`, `100000000`) at both sides.
- No `plugins/` include, no `TrackContainer`, no `Engine`, no `MidiImport` symbol anywhere in the new files, and
  none of the logging/printing identifiers of `Files:` (not even in a comment).

## Out of scope
- Writing a `.mid` file; the transcriber itself; anything that talks to the sidecar.
- SMPTE divisions (bit 15), format 2, RIFF-MIDI, and the meaning of `0xF1-0xF6` and `0xF8-0xFE` (rule 7): all
  refused or skipped, never interpreted.
- Meta events other than `0x51` and `0x2F` are skipped, not interpreted: no time signature, key signature, marker,
  cue point, text, copyright or lyrics; no instrument or port names.
- Putting the notes anywhere: no `MidiClip`, no `Note`, no `MidiEvent`, no track, no pattern, no project, no GUI, no
  CLI action, no `lmms` command. A later package maps this list onto a clip.
- Tuning, transpose, velocity curves, note priorities, polyphony beyond key+channel matching, per-track note
  de-duplication across tracks (rule 9 keeps tracks independent on purpose).
- Microsecond-exact rounding: `start` and `length` are `double` seconds computed as in rule 12; comparing them with
  a tolerance of 1e-9 is the contract, byte-for-byte float equality is not.

## Git
- Branch `wp-1031-midi-file-notes` from the current HEAD (the integration base: do not switch to main first).
- One commit: `WP-1031: readMidiNotes - the notes of a standard MIDI file as a plain list in seconds`
- Stage the five paths of `touches:` plus this task file explicitly (never `git add -A`).
- Do not push, do not merge.

## Handoff report - completed by the agent

Branch `wp-1031-midi-file-notes` off the detached integration base `305b75778`, one commit
`WP-1031: readMidiNotes - the notes of a standard MIDI file as a plain list in seconds`. Nothing pushed, nothing
merged, working tree clean.

The branch name already existed from the failed attempt (it pointed at `61f12808d`, a commit on `36a1862ec`, one
commit behind this package's base and not an ancestor of it). It was reset to the integration base as the Git
section requires - that commit id is recorded here so it stays reachable from this report if anyone wants it
(`git show 61f12808d`), and none of its files were kept: this package is written from the spec again.

### 1. Build - warning-free

A full build from scratch (the tool picks its own directory):

```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "$B"
<workspace>/par/WP-1031-readmidinotes-standard-midi-file/build/lzb.d0DCGz
$ grep -c -i "warning:" "$B/lz_build.log"
0
```

Rebuilds of the same tree reused one directory with `--out`, and the quoted test runs below come from it:

```
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$PWD/build/lzb" | tail -1)
$ echo "$B"
<workspace>/par/WP-1031-readmidinotes-standard-midi-file/build/lzb
$ grep -c -i "warning:" "$B/lz_build.log"
0
```

Every run exits 0 (`[exited with code 0]`) and no log holds a `warning:` line.

### 2. ctest - the whole suite passes, `MidiFileReaderTest` included

```
$ ctest --test-dir "$B/tests"
...
28/32 Test #28: StemResidualTest .................   Passed    0.53 sec
29/32 Test #29: StemSplitJobTest .................   Passed   15.37 sec
30/32 Test #30: StemSplitProgressWindowTest ......   Passed    0.53 sec
31/32 Test #31: TimelineTest .....................   Passed    0.54 sec
32/32 Test #32: AutomationTrackTest ..............   Passed    0.54 sec

100% tests passed, 0 tests failed out of 32

Total Test time (real) =  42.64 sec
```

The same suite in the from-scratch directory:

```
100% tests passed, 0 tests failed out of 32

Total Test time (real) =  42.19 sec
```

```
$ ctest --test-dir "$B/tests" -R MidiFileReaderTest
    Start 18: MidiFileReaderTest
1/1 Test #18: MidiFileReaderTest ...............   Passed    0.90 sec
```

### 3. Every slot of `MidiFileReaderTest` - all 13 required names plus 9 more

```
$ "$B/tests/MidiFileReaderTest"
********* Start testing of MidiFileReaderTest *********
Config: Using QtTest library 5.15.13, Qt 5.15.13 (arm64-little_endian-lp64 shared (dynamic) release build; by GCC 13.3.0), ubuntu 24.04
PASS   : MidiFileReaderTest::initTestCase()
PASS   : MidiFileReaderTest::transcriberFile()
PASS   : MidiFileReaderTest::defaultTempoIs120Bpm()
PASS   : MidiFileReaderTest::tempoChangeInsideNote()
PASS   : MidiFileReaderTest::tempoChangeFromAnotherTrack()
PASS   : MidiFileReaderTest::lastTempoAtOneTickWins()
PASS   : MidiFileReaderTest::runningStatusAfterSysex()
PASS   : MidiFileReaderTest::noteOnWithVelocityZeroIsNoteOff()
PASS   : MidiFileReaderTest::secondNoteOnEndsTheFirst()
PASS   : MidiFileReaderTest::unterminatedNoteEndsAtTrackEnd()
PASS   : MidiFileReaderTest::sortedByStartKeyChannel()
PASS   : MidiFileReaderTest::notesAreMatchedWithinOneTrackOnly()
PASS   : MidiFileReaderTest::metaSysexAndOtherEventsIgnored()
PASS   : MidiFileReaderTest::filesWithoutNotesParse()
PASS   : MidiFileReaderTest::aTrackReadsOnlyItsDeclaredBytes()
PASS   : MidiFileReaderTest::keyAndChannelPairsAreIndependent()
PASS   : MidiFileReaderTest::errorStrings()
PASS   : MidiFileReaderTest::errorOrderIsPinned()
PASS   : MidiFileReaderTest::bounds()
PASS   : MidiFileReaderTest::hostileFilesAreRefused()
PASS   : MidiFileReaderTest::manyTempoChangesStayFast()
PASS   : MidiFileReaderTest::cleanupTestCase()
Totals: 22 passed, 0 failed, 0 skipped, 0 blacklisted, 862ms
********* Finished testing of MidiFileReaderTest *********
```

The 13 required slot names are each present as a `void <name>()` declaration (the check probes for that string):

```
$ for n in transcriberFile defaultTempoIs120Bpm ... hostileFilesAreRefused; do grep -c "void $n" tests/src/core/MidiFileReaderTest.cpp; done
1   (for all 13)
```

### 4. The behaviour, as checked

- `transcriberFile` reads the 51-byte file of the Context section (`QCOMPARE` on its size, then on the whole result):
  `{0.0, 0.5, 60, 90/127, 0}` and `{0.5, 0.5, 64, 90/127, 0}`; a second call returns exactly the same list
  (`QCOMPARE(*first, *second)`).
- `defaultTempoIs120Bpm`: 500000 µs/quarter at divisions 480 / 96 / 192 / 1, so 0.5 s, 0.1 s, 0.2 s, 0.5 s per quarter.
- `tempoChangeInsideNote`: one note split by tempo changes; three changes inside one note give 0.09 s, a change at
  the very end gives 0.15 s. `tempoChangeFromAnotherTrack`: a tempo event in a track with no notes still counts;
  the order of the two chunks decides which of two same-tick tempos wins (`lastTempoAtOneTickWins`).
- `runningStatusAfterSysex`: running status survives a `0xF0` sysex, a meta event and the `0xF1-0xF6`/`0xF8-0xFE`
  statuses of rule 7.
- `noteOnWithVelocityZeroIsNoteOff`, `secondNoteOnEndsTheFirst` (a re-note gives `length` 0.0 and keeps its own
  velocity), `unterminatedNoteEndsAtTrackEnd` (the end-of-track delta counts), `keyAndChannelPairsAreIndependent`
  (key 127 / channel 15 is an ordinary pair, 0x9n and 0x8n on one pair never touch another).
- `sortedByStartKeyChannel`: order across two tracks, and the stable order of notes equal in start, key and channel.
- `notesAreMatchedWithinOneTrackOnly`: a note-off in another track starts nothing and ends nothing.
- `metaSysexAndOtherEventsIgnored`: unknown meta types, `0xF0`/`0xF7` payloads, 0x8n/0xBn/0xCn/0xDn/0xEn consume
  their bytes and start no note.
- `filesWithoutNotesParse`: format 0, empty chunks, a chunk with only a tempo event, bytes after the last chunk.
- `bounds`: `33554432` and `33554433` bytes, 512 and 513 tracks, 20000 and 20001 notes started (the message names
  the track where the count crossed), tick `100000000` accepted and `100000001` refused, a directory refused as
  `cannot read <path>`.

### 5. The two assertions the previous attempt failed

- `probe_a_track_reads_only_its_declared_bytes` - `aTrackReadsOnlyItsDeclaredBytes` (plus the matching fixtures in
  `filesWithoutNotesParse` and `metaSysexAndOtherEventsIgnored`). Events are read strictly inside
  `eventEnd = position + 8 + chunkLength`: a chunk declaring 4 bytes reads its one note-on and stops, the following
  4 undeclared bytes become the *next* chunk's start and are reported as `missing MTrk chunk in track 1`; a chunk
  declaring 3 bytes over a 4-byte event is `truncated event in track 0`; a declared length that runs past the end of
  the file is `truncated track chunk in track 0`/`in track 1`, never `truncated event`; a `0xF0` whose payload lies
  beyond the declared end is caught before its terminator rule; unused declared bytes and bytes after the last
  chunk are skipped.
- `probe_the_chunk_and_event_errors_are_exact` - `errorStrings` and `errorOrderIsPinned`. All 20 table messages are
  compared with `QCOMPARE` against their literal, and the pinned precedences each have their own fixture: header
  checks in the table's own order (format 2 + SMPTE → `unsupported format 2`; 0 tracks + SMPTE → `no tracks`;
  division 0 + SMPTE → `SMPTE division not supported`), chunk size before `MTrk` (a 3-byte remainder →
  `truncated track chunk in track 1`), a valid 14-byte header with no chunk → `truncated track chunk in track 0`,
  the tick limit before the event's own bytes (`tick position too large in track 0` although the event after it is
  missing), four continuation bytes → `invalid var length` even with the chunk ending there while a number cut
  short by the chunk end is `truncated event`, a meta length checked before the `0x51` rules (`truncated event`, not
  `bad set tempo length`), an `0xF0` payload checked before the `0xF7` terminator, and a first data byte with bit 7
  set → `invalid data byte in track 0` even when the second byte is missing. A delta time with nothing after it is
  `truncated event in track 0` also when another chunk follows.
- `hostileFilesAreRefused` adds the safety net: a deterministic set of truncations, mutations and random-looking
  byte soup over the good files - no call hangs or crashes, every refusal is one of the 20 table messages
  (`refusalIsKnown()`), a file that parses never has `*error` touched, and no partial note list is ever returned.

```
$ "$B/tests/MidiFileReaderTest" aTrackReadsOnlyItsDeclaredBytes errorStrings errorOrderIsPinned bounds hostileFilesAreRefused
PASS   : MidiFileReaderTest::aTrackReadsOnlyItsDeclaredBytes()
PASS   : MidiFileReaderTest::errorStrings()
PASS   : MidiFileReaderTest::errorOrderIsPinned()
PASS   : MidiFileReaderTest::bounds()
PASS   : MidiFileReaderTest::hostileFilesAreRefused()
Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted, 276ms
```

All 20 messages appear in the test file as literals cut where the table cuts them:

```
$ for m in "cannot read " "bad SMF header length " ... "invalid division"; do grep -c -- "\"$m" tests/src/core/MidiFileReaderTest.cpp; done
1   (for all 20)
```

### 6. Rule 14 - no scan per note

`TempoMap` merges the `0x51` events of every track with `std::stable_sort` (last one at a tick wins), folds them
into cumulative segment times, and answers a tick with `std::upper_bound` - one binary search, never a scan of the
map. The test writes 1500000 set-tempo events (10.5 MB of events) in one track and puts 20000 notes at tick
~23000000, deep inside the map, so a linear scan per note would blow the 10 s budget; the whole slot, fixture
writing included, takes 0.33 s:

```
$ /usr/bin/time -f "%e s wall clock" "$B/tests/MidiFileReaderTest" manyTempoChangesStayFast
PASS   : MidiFileReaderTest::manyTempoChangesStayFast()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 317ms
0.33 s wall clock
```

### 7. Interface and the "no engine" rule

`include/MidiFileReader.h` is byte-for-byte the code block of the task file - `MidiFileNote` with the same five
members, defaults and `operator== ... = default`, and
`LMMS_EXPORT std::optional<std::vector<MidiFileNote>> readMidiNotes(const QString& path, QString* error = nullptr);`
in `namespace lmms`, guard `LMMS_MIDI_FILE_READER_H`, no class and nothing else exported.
`src/core/MidiFileReader.cpp` includes only `"MidiFileReader.h"`, `<algorithm>`, `<cstddef>`, `<cstdint>`,
`<optional>`, `<vector>` and `<QFile>`.

```
$ grep -n -E "plugins/|TrackContainer|Engine|MidiImport|qDebug|printf|cout|Sys::|Info\(|Err\(|Warning\(" \
    include/MidiFileReader.h src/core/MidiFileReader.cpp tests/src/core/MidiFileReaderTest.cpp
(no output, grep exit 1)
```

### 8. Files that changed - the five of `touches:` and nothing else

```
$ git diff --stat HEAD
 src/core/CMakeLists.txt | 1 +
 tests/CMakeLists.txt    | 1 +
 2 files changed, 2 insertions(+)
$ git status --short
 M src/core/CMakeLists.txt
 M tests/CMakeLists.txt
?? TASKS/WP-1031-readmidinotes-standard-midi-file.md
?? include/MidiFileReader.h
?? src/core/MidiFileReader.cpp
?? tests/src/core/MidiFileReaderTest.cpp
```

Each CMakeLists gets its one line in sorted position, nothing else there:

```
+	core/MidiFileReader.cpp     between core/Microtuner.cpp and core/MixHelpers.cpp
+	src/core/MidiFileReaderTest.cpp   between src/core/MathTest.cpp and src/core/ProjectSummaryTest.cpp
```

No submodule directory was touched (`.gitmodules` entries appear nowhere in the diff or in `git status`).

### 9. Judgement calls worth knowing

- Rule 9's "sounding note per key and channel" is a `std::vector<int>` of 16 * 128 slots per track, index
  `channel * 128 + key`, which is why a note-off with nothing sounding is simply ignored and pairs stay independent.
- Notes are collected as ticks, and one merged tempo map converts them once the whole file has been read - so a
  tempo event in a later track still applies to an earlier track's notes (rule 12).
- The `20000` note count is over the whole file (`notesStarted` is shared by the tracks); the message names the
  track where it was crossed, as the table says.
- A directory is refused as `cannot read <path>` without `QFileInfo`: `QFile::open` fails on it, and the
  `readAll()`-failed check catches the cases where open succeeds but reading does not.

No `PROPOSE:` and no `BLOCKED:` - the package needed nothing outside its scope.

## Previous attempt failed
| WP-1031-readmidinotes-standard-midi-file | 1 | 112 | wp-1031-midi-file-notes@none | no branch | 12.17M (out 239K, uncached in 249K, 144 req) | harness/context (timeout) |
| WP-1031-readmidinotes-standard-midi-file | 0 | 44 | wp-1031-midi-file-notes@61f12808d | FAIL (logs/WP-1031-readmidinotes-standard-midi-file.check.log) | 3.71M (out 96K, uncached in 89K, 38 req) | triage |

The last hidden check reported these failing assertions (fix them this time):

- FAIL probe_a_track_reads_only_its_declared_bytes
- FAIL probe_the_chunk_and_event_errors_are_exact
