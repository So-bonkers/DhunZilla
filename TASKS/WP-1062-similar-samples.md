---
id: WP-1062
title: "Find similar samples" - a sound fingerprint, a cached folder index with a nearest-match query, and the file browser window that lists the 10 closest samples
phase: F
status: ready
depends_on: [WP-1021]
estimate_agent_hours: 3.0
human_review: none
touches: [include/SampleDescriptor.h, src/core/SampleDescriptor.cpp, include/SampleIndex.h, src/core/SampleIndex.cpp, include/SimilarSamplesWindow.h, src/gui/SimilarSamplesWindow.cpp, src/gui/FileBrowser.cpp, src/core/CMakeLists.txt, src/gui/CMakeLists.txt, tests/src/core/SampleDescriptorTest.cpp, tests/src/core/SampleIndexTest.cpp, tests/src/core/SimilarSamplesWindowTest.cpp, tests/CMakeLists.txt, CMakeLists.txt, src/CMakeLists.txt, src/lmmsconfig.h.in, src/core/Engine.cpp]
---

## Context - why this exists

`dz/docs/PLAN.md`, T1 "Semantic sample browser": in-house, without the AI sidecar, "find samples that sound like this
one" (text search such as "snares like this" needs an embedding model and comes later). The user right-clicks an audio
file in LMMS's file browser, chooses **Find similar samples**, and a small non-modal window indexes the browser root that
file belongs to (cached, so the second time is quick), then lists the 10 samples that sound most like it. Double-clicking
a row plays that sample with the browser's existing preview.

This one package is the whole feature, in three layers, each testable on its own:
1. `sampleDescriptor()` - a fixed vector of 24 numbers describing a short sound - and `descriptorDistance()`.
2. `SampleIndex` - the descriptors of every sample under a folder, cached in a JSON file, with `nearest()`.
3. `SimilarSamplesWindow` + one menu item in `src/gui/FileBrowser.cpp`.
Plus one safety change the threading needs: FFTW's planner is made thread-safe at startup when the platform has
`fftw3f_threads` (step 10).

Existing code - read it first, reuse it, do not change it:
- `include/BandEnergy.h` (WP-1021, on main): `bandEnergies(const SampleFrame* buffer, f_cnt_t frames, int sampleRate,
  const std::vector<double>& edgesHz) -> std::optional<BandEnergies>` - mean power per band (`monoMeanPower` is the
  power of `(left + right) / 2`), 2048-frame periodic-Hann windows with a 1024-frame hop; a buffer shorter than 2048
  frames measures 0 windows and every band 0.0; refuses edges above `sampleRate / 2` (exactly Nyquist is allowed). It is
  the **only** spectral tool this package uses: no FFT of your own, no `fftw` include, no `fft_helpers`.
- `include/SampleDecoder.h`: `SampleDecoder::decode(const QString&) -> std::optional<Result>` with
  `std::vector<SampleFrame> data; int sampleRate;` - whole-file, blocking.
- `include/ThreadPool.h`: `ThreadPool::instance().enqueue(fn)` returns a `std::future` (used by `FileSearchJob`).
  **Pitfall, measured:** with a lambda that *returns a value* the template does not compile on this tree (both
  `if constexpr` branches are instantiated: `no matching function for call to std::promise<bool>::set_value()`); enqueue a
  lambda that returns `void` and keep the result elsewhere.
- `src/gui/FileBrowser.cpp`: `FileBrowserTreeWidget::contextMenuEvent()`, whose `case TypeFileItem:` block adds
  "Show in ...", the favourite item and "Send to active instrument-track"; and the private
  `FileBrowserTreeWidget::previewFileItem(FileItem*)`, the browser's own preview (it stops a running preview, decodes
  the file and plays it). `FileItem(const QString& name, const QString& path)` builds an item for any file; a
  `FileItem`'s `fullName()` is its absolute path and `type()` is `FileItem::FileType::Sample` for audio files.
- FFTW: `CMakeLists.txt` finds it with `FIND_PACKAGE(FFTW COMPONENTS fftw3f REQUIRED)` (sets `FFTW3F_LIBRARY`,
  `FFTW3F_LIBRARIES`); `src/CMakeLists.txt` links `${FFTW3F_LIBRARIES}` into `lmmsobjs` through `LMMS_REQUIRED_LIBS`;
  `src/lmmsconfig.h.in` holds the `#cmakedefine LMMS_HAVE_...` lines, configured into `<build>/lmmsconfig.h`. The first
  FFTW plans of a run are `Oscillator::createFFTPlans()`, reached from `Oscillator::waveTableInit()` in `Engine::init()`
  (`src/core/Engine.cpp`); every other plan (`bandEnergies()`, `EstimateKeyFromAudio`, `ReduceNoise`, plugin analysers)
  comes later. FFTW's planner (making and destroying plans) is **not thread-safe** unless
  `fftwf_make_planner_thread_safe()` (in `libfftw3f_threads`, FFTW >= 3.3.5) was called; executing a plan is. Until this
  package every plan in the fork is made on the GUI thread. Here `/usr/lib/aarch64-linux-gnu/libfftw3f_threads.so`
  exists (FFTW 3.3.10); CI also builds with MinGW, MSVC (vcpkg), macOS and MSYS2, where it may be missing.
- `ConfigManager::inst()->workingDir()` - the user's LMMS working directory (ends with `/`).
- `include/DetectTempoWindow.h` / `src/gui/DetectTempoWindow.cpp`: the shape of a per-action window
  (`QWidget(parent, Qt::Window)`, never modal, never destroys itself, Qt classes forward-declared **outside**
  `namespace lmms`).

Measured on this base (`462cac4074a2`), aarch64, `QT_QPA_PLATFORM=offscreen`:
- LMMS's bundled `data/samples` holds 240 `.wav`/`.ogg`/`.flac` files (plus 764 `.ds` files, which this package does not
  index); with the descriptor of step 1 all 240 fingerprint, and a full build of that tree takes **1.3 s**; sample rates
  there are 22050 (`drums/kick01.ogg`), 44100 and 96000 Hz; the shortest drum file is `drums/zap01.ogg`, 39 ms (1734
  frames - shorter than one 2048-frame window).
- Decoding is whole-file and its time grows with the file: a 190 s / 32 MiB WAV decodes in about **70 ms**, a 61 s / 1 MiB
  ogg in **91 ms**, and a 470 s / 1 MiB low-bitrate ogg in **303 ms**. No size limit bounds the decode time of an ogg,
  which is why listing and decoding run on a worker thread (step 7) and not in slices on the GUI thread.
- One `sampleDescriptor()` call costs at most **31 ms** for 10 s at 44100 Hz and **63 ms** for 10 s at 96000 Hz (worst of
  5, noise; the 10 s cap bounds it). That is the longest single piece of work the window does on the GUI thread
  (step 7). A 192 kHz file would take about twice the 96 kHz figure - a known limit, note it in the handoff.
- A FLAC written by `ffmpeg` to a pipe (no total length in its header) makes `SampleDecoder::decode()` **throw**
  `std::length_error` ("cannot create std::vector larger than max_size()") instead of returning `std::nullopt`; the hidden
  check uses such a 967-byte file. The index must survive it (step 4).
- The reference descriptor of the 1 kHz test tone of step 2 (`0.8 * a(t) * sin(2 pi 1000 t)`, 44100 Hz, 1 s, `a` a linear
  attack over 100 ms then `exp(-(t - 0.1) / 0.1)`), all 24 values in order: `-4 -4 -3.99999 -3.99862 4.33e-05 -3.99998
  -4 -4 10.0719 8.5e-07 7.9e-06 1.3e-05 -1.09054 -0.635409 0 3.30103 13.7804 0.0499994 10.3219 0 1.9e-06 -0.917214
  10.0719 0.185`.
- Same sound, 44100 vs 48000 Hz: distance 0.20 (kick), 0.21 (noise burst), 0.34 (pad); gain 1 vs 0.25: below 0.005;
  click vs noise burst 15.6, click vs pad 18.1, noise burst vs pad 14.1 (sounds defined in step 2's notes).
- Real-run bar measured with the reference (see `## Real-run bar`): mean hit share **0.555** over 53 queries; per class
  kick 0.62, snare 0.63, hihat 0.53, clap 0.35, cymbal 0.40, shaker 0.33 (3 shakers: 0.40 is the most possible). The
  distance scales of step 3 were tuned on that set and stay above the bar when every scale is moved at random by up to
  +-15 % (12 of 12 trials).

## Spec - normative (this task file is the contract)

LMMS style: tabs, braces like the files around you, `namespace lmms` (the window in `namespace lmms::gui`). No new
third-party dependency; includes only from Qt, this tree and the C++ standard library. All values are computed in
`double` unless a step says otherwise.

### Files (these 17, plus the task file; stage no others)
Size cap: 1100 changed source lines in the non-test files (the reference: about 900, GPL headers included).
- `include/SampleDescriptor.h` (new, guard `LMMS_SAMPLE_DESCRIPTOR_H`), `src/core/SampleDescriptor.cpp` (new).
- `include/SampleIndex.h` (new, guard `LMMS_SAMPLE_INDEX_H`), `src/core/SampleIndex.cpp` (new).
- `include/SimilarSamplesWindow.h` (new, guard `LMMS_SIMILAR_SAMPLES_WINDOW_H`), `src/gui/SimilarSamplesWindow.cpp` (new).
- `src/gui/FileBrowser.cpp` - **added lines only**: `#include "SimilarSamplesWindow.h"` and the menu item of step 9.
  This is the one existing file the hook genuinely needs: the context menu and `previewFileItem()` live there, and
  `previewFileItem()` is private, so only code inside `FileBrowserTreeWidget` can hand it to the window. `FileBrowser.h`
  is **not** changed.
- `src/core/CMakeLists.txt` - two added lines `	core/SampleDescriptor.cpp` and `	core/SampleIndex.cpp`;
  `src/gui/CMakeLists.txt` - one added line `	gui/SimilarSamplesWindow.cpp`; `tests/CMakeLists.txt` - three added
  lines `	src/core/SampleDescriptorTest.cpp`, `	src/core/SampleIndexTest.cpp`, `	src/core/SimilarSamplesWindowTest.cpp`.
  Each at its sorted position in its list (case-insensitive), each exactly once; no line of the three lists removed or
  reworded.
- `tests/src/core/SampleDescriptorTest.cpp`, `tests/src/core/SampleIndexTest.cpp`,
  `tests/src/core/SimilarSamplesWindowTest.cpp` (new; slots in "Your own tests").
- `CMakeLists.txt`, `src/CMakeLists.txt`, `src/lmmsconfig.h.in`, `src/core/Engine.cpp` - **added lines only**, step 10.
Not touched: `BandEnergy.h/.cpp`, `SampleDecoder.h/.cpp`, `FileBrowser.h`, `ThreadPool.h/.cpp`, anything under
`plugins/`, any submodule.

### Interface (exact)
```cpp
// include/SampleDescriptor.h
namespace lmms {
constexpr std::size_t SampleDescriptorSize = 24;
using SampleDescriptor = std::array<double, SampleDescriptorSize>;
LMMS_EXPORT auto sampleDescriptor(const SampleFrame* buffer, f_cnt_t frames, int sampleRate)
	-> std::optional<SampleDescriptor>;
LMMS_EXPORT auto descriptorDistance(const SampleDescriptor& a, const SampleDescriptor& b) -> double;
}

// include/SampleIndex.h (includes "SampleDecoder.h" for SampleDecoder::Result)
namespace lmms {
class LMMS_EXPORT SampleIndex
{
public:
	struct Entry
	{
		QString path;        // relative to the root, '/'-separated
		qint64 size = 0;     // bytes
		qint64 mtime = 0;    // last modification, milliseconds since the epoch
		SampleDescriptor descriptor{};
	};
	struct Skipped
	{
		QString path;
		QString reason;
	};
	struct Match
	{
		QString path;
		double distance = 0.0;
	};

	static constexpr int CacheVersion = 1;
	using Progress = std::function<bool(int done, int total)>;
	using Describe = std::function<std::optional<SampleDescriptor>(const SampleDecoder::Result& decoded)>;

	bool build(const QString& rootFolder, const QString& cacheFile, const Progress& progress = {},
		const Describe& describe = {});

	const std::vector<Entry>& entries() const;
	const std::vector<Skipped>& skipped() const;

	std::vector<Match> nearest(const SampleDescriptor& descriptor, int k) const;
	std::vector<Match> nearest(const QString& path, int k) const;
	// private members are yours
};
}

// include/SimilarSamplesWindow.h
namespace lmms::gui {
class LMMS_EXPORT SimilarSamplesWindow : public QWidget
{
	Q_OBJECT
public:
	using PreviewFunction = std::function<void(const QString& absolutePath)>;

	SimilarSamplesWindow(const QString& sampleFile, const QString& rootFolder, const QString& cacheFile,
		PreviewFunction preview, QWidget* parent = nullptr);
	~SimilarSamplesWindow() override;

	static bool canFindSimilar(const QString& filePath);
	static QString browserRoot(const QString& sampleFile, int depth);
	static QString cacheFileFor(const QString& rootFolder, const QString& workingDir);
	static SimilarSamplesWindow* findSimilar(const QString& sampleFile, int depth, PreviewFunction preview,
		QWidget* parent);

	bool isBuilding() const;
	QString statusText() const;
	int rowCount() const;
	QString rowText(int row, int column) const;

public slots:
	void cancel();
	void previewRow(int row);

protected:
	void closeEvent(QCloseEvent* event) override;
	// private members are yours
};
}
```
The check reads these declarations out of the headers as written (whitespace free, names of parameters as shown,
`entries()`/`skipped()` may be defined inline in the header). `struct Entry`'s four members are declared in that order
with those defaults and nothing else in the struct; likewise `Skipped` and `Match`.

### Step 1 - what is analysed
`sampleDescriptor(buffer, frames, sampleRate)` returns `std::nullopt` - and nothing else happens - for: `buffer` null;
`frames` 0; `sampleRate` below **22000** (so 21999, 0 and negative are refused, 22000 and 22050 are accepted); a buffer
whose analysed mono signal (below) has a peak `|m|` below **1e-4** (silence, near-silence, a tone anti-phase in the two
channels); and a buffer whose 8-band total of step 2 is 0. Which refusal fires first is not observable.
- Only the first `n = min(frames, (f_cnt_t)(10.0 * sampleRate))` frames are analysed: 10 seconds **at the buffer's own
  rate**; what comes after them changes nothing (the descriptor of 12 s equals that of its first 10 s exactly).
- A sample that is not finite counts as 0.0 (a NaN anywhere gives exactly the descriptor of a 0.0 there).
- Mono: `m[i] = (L + R) / 2` in double, `i < n` - both channels, also when they differ (a tone left and noise right
  give the descriptor of their average, within 1e-5).
- `padded`: the `n` analysed stereo frames (non-finite samples as 0.0), followed by zero frames up to
  `max(n, 2048)` frames. Only the spectral parts (step 2, values 0-11, 18-20, 22) use `padded`; everything else uses
  the `n` frames of `m`. So a buffer of 1000 or 2047 frames is fingerprinted, not refused.
- `buffer` is only read; the function is deterministic (same input, same 24 values, bit for bit) and keeps no state.

### Step 2 - the 24 values, in this order (index: meaning)
Bands: `BandEdges = {0, 100, 200, 400, 800, 1600, 3200, 6400, 11000}` Hz (8 bands; 11000 <= Nyquist for every accepted
rate). Fine bands: `FineEdges[k] = 40 * 2^(k/2)` Hz for k = 0..16 (17 edges, 16 bands, 40 .. 10240 Hz).
- **0-7** - log band shares: `B = bandEnergies(padded.data(), padded.size(), sampleRate, BandEdges)`;
  `T8 = sum of the 8 monoMeanPower`; refused when `T8 <= 0`; value `b` = `log10(monoMeanPower_b / T8 + 1e-4)`.
- Windows: for `start = 0, 1024, 2048, ...` while `start + 2048 <= padded.size()`:
  `W = bandEnergies(padded.data() + start, 2048, sampleRate, FineEdges)`, `p_b` its 16 `monoMeanPower`, `P = sum p_b`.
  A window is **active** when `P > 0` and `P >= 0.001 * maxP` (`maxP` the largest `P` of all windows). For an active
  window, with `lo_b, hi_b` the band's edges:
  centroid `= sum(p_b * log2(sqrt(lo_b * hi_b))) / P`;
  flatness `= exp(mean(ln d_b)) / mean(d_b)` with `d_b = p_b / (hi_b - lo_b) + 1e-12` (means over the 16 bands);
  rolloff `= log2(hi_b)` of the first band at which the running sum `p_0 + ... + p_b >= 0.85 * P`;
  flux (only when the window just before it, `start - 1024`, exists and is active too)
  `= sum_b |p_b / P - p'_b / P'|` against that previous window.
  `mean` and `spread` below are the population mean and population standard deviation over the active windows
  (both 0 when there is none).
- **8** centroid mean, **9** centroid spread, **10** flatness mean, **11** flatness spread.
- Envelope: blocks of `block = max(1, lround(0.005 * sampleRate))` frames over `m` (the last block may be shorter);
  `env[j]` = the largest `|m[i]|` of block `j`; `peak` = the largest `env`; `kPeak` = the first block with
  `env == peak`; `k10`, `k90` = the first blocks with `env >= 0.1 * peak` / `env >= 0.9 * peak`;
  `kDecay` = the first block after `kPeak` with `env < 0.1 * peak`, or the number of blocks when there is none;
  `blockSeconds = block / sampleRate`.
- **12** attack `= log10((k90 - k10) * blockSeconds + 0.001)`.
- **13** decay `= log10((kDecay - kPeak) * blockSeconds + 0.001)`.
- **14** log duration `= log10(n / sampleRate)` (seconds analysed, so at most 1.0).
- **15** zero crossings `= log10(1 + c * sampleRate / n)`, `c` = the number of `i` in 1..n-1 with
  `(m[i-1] < 0) != (m[i] < 0)`.
- **16** crest factor in dB `= 20 * log10(peakAbs / sqrt(E / n))`, `peakAbs` the largest `|m[i]|`, `E = sum m[i]^2`.
- **17** early share `= (sum of m[i]^2 for i < min(n, lround(0.05 * sampleRate))) / E`.
- **18** rolloff mean, **19** rolloff spread, **20** flux mean (0 when no window has a flux).
- **21** temporal centroid `= log10(sum(i * m[i]^2) / E / sampleRate + 0.001)`.
- **22** attack brightness: the centroid of the first active window (0 when there is none).
- **23** sustain share: the number of blocks with `env >= 0.31623 * peak` divided by the number of blocks.

For the 1 kHz tone of Context these are, in order, the 24 numbers listed there: value 4 about 0 and the other band shares
near -4, centroid about 10.07, attack `log10(0.081)`, decay `log10(0.2313)`, log duration 0, zero crossings
`log10(2001)`, crest 13.78 dB, early share 0.05, rolloff `log2(1280)`, temporal centroid `log10(0.121)`, sustain share
0.185.

### Step 3 - the distance
`descriptorDistance(a, b) = sqrt( sum_i ((a[i] - b[i]) / s[i])^2 )` with these scales `s`, in descriptor order:
```
1.0, 2.4, 1.6, 0.8, 1.1, 0.6, 0.6, 3.0,
0.67, 0.3, 0.14, 0.05,
1.0, 0.64, 1.4, 0.29, 8.0, 0.24,
100.0, 100.0, 0.5, 0.9, 2.0, 0.3
```
(the rolloff pair is kept in the vector but weighted down: it did not help on the drum set). So a difference of exactly
`s[i]` in one element is distance 1.0, and two such differences are `sqrt(2)`.

### Step 4 - building the index
`build(rootFolder, cacheFile, progress)`:
1. Clear `entries()` and `skipped()`. If `rootFolder` is not an existing directory (missing, or a file), return `false`:
   `progress` is never called, no cache file is created or changed.
2. `root` = `QDir::cleanPath` of its absolute path. List the files exactly as
   `QDirIterator(root, {"*.wav", "*.ogg", "*.flac"}, QDir::Files, QDirIterator::Subdirectories)` does: recursive,
   extension case-insensitive (`HAT.WAV` is in), hidden files and hidden folders out (`.x.wav`, `.dir/y.wav`), every other
   extension out (`.mp3`, `.ds`, `.txt`). Each as its path relative to `root` (`QDir::relativeFilePath`, `/`-separated),
   sorted ascending with `QString`'s `operator<`.
3. Read the cache (step 5). Call `progress(0, total)` (`total` = the number of listed files).
4. For each listed file in that order: `size` = `QFileInfo::size()`, `mtime` =
   `QFileInfo::lastModified().toMSecsSinceEpoch()`.
   - a cached entry with the same path **and** the same size **and** the same mtime is taken over as it is - the file
     is **not** decoded (its cached descriptor is believed even if the bytes changed);
   - otherwise decode it with `SampleDecoder::decode()`; an exception thrown by the decoder (see Context) or
     `std::nullopt` -> `skipped` gets `{path, "cannot decode"}`. A decoded file is fingerprinted by
     `describe(decoded)` when `describe` is not empty, else by `sampleDescriptor(decoded.data.data(),
     decoded.data.size(), decoded.sampleRate)` on the calling thread - exactly once per decoded file, never for a reused
     or undecodable one. `std::nullopt` (silent, a rate below 22000 Hz, or whatever `describe` answers) ->
     `{path, "no fingerprint"}`; else a new entry `{path, size, mtime, descriptor}` with that descriptor.
   - then call `progress(k, total)` with `k` the number of files done so far (1, 2, ..., total).
   Whenever `progress` returns `false` the build stops at once and returns `false`: `entries()` and `skipped()` are left
   empty and the cache file is **not written** (byte for byte what it was, or still absent).
5. After the last file: write the cache (step 5), keep the entries and skipped lists (both in path order), return
   `true`. An empty folder is a complete build with no entries.
Unreadable files are never fatal. Files that vanished since the cache was written are simply not listed, so they are
dropped. A second `build()` on the same object replaces everything from the first.
No threads, timers or event loop in `SampleIndex` (the caller decides).

### Step 5 - the cache file, schema version 1
```json
{
    "version": 1,
    "entries": [
        { "path": "drums/kick01.ogg", "size": 9046, "mtime": 1733990000000, "descriptor": [ 24 numbers ] }
    ]
}
```
- Written with `QJsonDocument`: a JSON object, `"version"` the number 1, `"entries"` the entries in path order, each
  with `"path"` (relative, as in `entries()`), `"size"` and `"mtime"` as JSON numbers equal to the entry's, and
  `"descriptor"` an array of the 24 values. Skipped files are not in the cache.
- The cache file's folder is created when missing (`QDir().mkpath`). If the file still cannot be written the build is
  **not** failed: it returns `true` with its entries.
- Reading: a missing file, a file that is not a JSON object, or `"version"` other than 1 -> no cached entries at all. An
  entry without a string `"path"`, numeric `"size"`/`"mtime"`, or with a `"descriptor"` that is not 24 numbers, is ignored
  (that file is decoded again).

### Step 6 - nearest
- `nearest(descriptor, k)`: every entry with its `descriptorDistance(descriptor, entry.descriptor)`, sorted by distance
  ascending, equal distances by path ascending (also for 20 and more equal distances - `std::sort` is not stable), cut to the first `k`; `k` larger than the index -> all of them; `k <= 0`
  -> empty.
- `nearest(path, k)`: `path` is an entry's relative path; the same as `nearest(thatEntry.descriptor, ...)` but with
  that entry itself left out (other entries with distance 0 - identical files - stay in), then cut to `k`. A path that is
  not an entry (not indexed, skipped, or an empty index) -> empty.

### Step 7 - the window works off the GUI thread
`SimilarSamplesWindow(sampleFile, rootFolder, cacheFile, preview, parent)`:
- `QWidget(parent, Qt::Window)`, title `tr("Similar samples")`, non-modal, never `WA_DeleteOnClose`. In
  `SimilarSamplesWindow.cpp`: no `QDialog`, no `QMessageBox`, no `exec()`, no `setWindowModality`, no `deleteLater`,
  and nothing that talks to another process or the network (`QProcess`, `QTcpSocket`, `QLocalSocket`, `QNetwork*`). A `QVBoxLayout`
  holding, in this order: one `QLabel` (the status), one `QProgressBar`, one `QPushButton` `tr("Cancel")` (the only push
  button), one `QTreeWidget` with 3 columns headed `tr("Name")`, `tr("Folder")`, `tr("Distance")`.
- `root` = `QDir::cleanPath` of the absolute `rootFolder`; the query is `sampleFile` relative to `root`.
- The constructor starts the build and returns at once: status `tr("Indexing samples...")`, `isBuilding()` true, no
  rows. The build is one `SampleIndex::build(root, cacheFile, progress, describe)` running inside
  `ThreadPool::instance().enqueue(...)`; its `progress` stores `done`/`total` in atomics and returns false once the
  window was cancelled or destroyed. The state the worker uses (the index, the atomics, the cancel flag, and the hand-over
  below) is held by a `std::shared_ptr` the worker task owns a copy of, so the task may outlive the window.
- **Fingerprints are made on the GUI thread, always** (whether or not step 10's macro is defined): the worker lists,
  stats, reads the cache and decodes - none of which makes an FFTW plan - but never calls `sampleDescriptor()`. Its
  `describe` hands the decoded file over (a pointer under a `std::mutex`) and waits on a `std::condition_variable` until
  the GUI thread has answered or the window was cancelled/destroyed (then it answers `std::nullopt` at once; never wait
  without that cancel check, or a cancelled worker blocks a pool thread for ever). So no FFTW plan is ever made off the GUI
  thread by this package, even on a platform without `fftw3f_threads`.
- A `QTimer` on the GUI thread (10 ms) polls. Each tick, in this order: if a decoded file is waiting, compute its
  `sampleDescriptor()` (at most one per tick), store it and wake the worker; set the progress bar to range `0..total` and
  value `done`; when the future is ready, set the progress bar once more from `done`/`total` (the worker may have
  finished between the two reads) and finish (below).
  **This is how the GUI never freezes for more than 100 ms:** the GUI thread never decodes or lists; its longest step is
  one descriptor of at most 10 s of audio (63 ms at 96 kHz, Context). Verified by a test that indexes a folder holding a
  600 s WAV (decode well over 100 ms) while a 5 ms `QTimer` measures the longest event-loop gap: under 100 ms; and by a
  test that blocks the GUI thread for 1.5 s right after construction: the worker must have finished at most 1 file in
  that time (it waits for the GUI), and the window still completes afterwards.
  `SimilarSamplesWindow.cpp` contains no `SampleDecoder::decode`, `SampleBuffer` or `bandEnergies`.
- Finished, build returned `true`: `isBuilding()` false, Cancel disabled, progress `total` of `total`, and the rows are
  `nearest(query, 10)` of that index, in that order: column 0 the file name (`QFileInfo(path).fileName()`), column 1 the
  folder relative to the root (`QFileInfo(path).path()`, so `.` for a file directly in the root), column 2 the distance
  as `QString::number(distance, 'f', 3)`. Status `tr("Samples that sound like %1:")` with the query's file name. When
  that list is empty (the query has no fingerprint, or it is the only sample) there are no rows and the status is
  `tr("No similar samples found.")` - the same text when the build returned `false` without a cancel.
- `cancel()` (and the Cancel button, connected to it): only while building - set the cancel flag (under the mutex)
  and wake a waiting worker, stop the timer,
  `isBuilding()` false, Cancel disabled, status `tr("Cancelled.")`, no rows; the worker's result is never used. A cancel
  when not building does nothing. Because a cancelled build never writes, the cache stays what it was - still valid,
  and the next window reuses it.
- `closeEvent()`: `cancel()`, `hide()`, accept. The window stays alive (as `DetectTempoWindow`).
- `~SimilarSamplesWindow()` sets the cancel flag and wakes the worker (no wait): destroying a window while its build runs is
  safe and writes no cache.
- Double-clicking a row (`QTreeWidget::itemDoubleClicked`) calls `previewRow(that row)`. `previewRow(row)`: no such
  row, or an empty `preview` function -> nothing; else `preview(QDir::cleanPath(root + "/" + that row's relative path))`
  - an absolute path of an existing file, exactly once per call.
- `isBuilding()`, `statusText()` (the label's text), `rowCount()` (top-level rows), `rowText(row, column)` (that
  cell's text; an empty string for a row that does not exist).

### Step 8 - the statics
- `canFindSimilar(filePath)`: `QFileInfo(filePath).suffix()` is `wav`, `ogg` or `flac`, case-insensitive. Not `ds`,
  `mp3`, `x.wav.txt`, no suffix, empty.
- `browserRoot(sampleFile, depth)`: start at `QFileInfo(sampleFile).absolutePath()` and go up one folder `depth` times
  (`QFileInfo(dir).path()`), never above `/`; `depth <= 0` -> the file's own folder; result `QDir::cleanPath`'d.
  `/a/b/c/kick.wav`: depth 0 -> `/a/b/c`, 1 -> `/a/b`, 3 -> `/`, 7 -> `/`, -1 -> `/a/b/c`.
- `cacheFileFor(rootFolder, workingDir)` - the cache path rule:
  `QDir(workingDir).filePath("similar-samples/" + hex + ".json")` where `hex` is the 40 lowercase hex digits of
  `QCryptographicHash::hash(QDir::cleanPath(QFileInfo(rootFolder).absoluteFilePath()).toUtf8(), QCryptographicHash::Sha1)`.
  So `root`, `root/` and `root/x/..` give one cache file, and every root its own.
- `findSimilar(sampleFile, depth, preview, parent)`: `root = browserRoot(sampleFile, depth)`, then
  `new SimilarSamplesWindow(sampleFile, root, cacheFileFor(root, ConfigManager::inst()->workingDir()), preview, parent)`,
  `show()`, return it.

### Step 9 - the file browser menu item
In `FileBrowserTreeWidget::contextMenuEvent()`, inside `case TypeFileItem:`, after the
"Send to active instrument-track" block and before the two `addActionsGroup(...)` calls:
```cpp
		if (file->type() == FileItem::FileType::Sample && SimilarSamplesWindow::canFindSimilar(file->fullName()))
		{
			contextMenu.addAction(tr("Find similar samples"), [this, file] {
				auto depth = 0;
				for (auto up = file->parent(); up != nullptr; up = up->parent()) { ++depth; }
				SimilarSamplesWindow::findSimilar(file->fullName(), depth, [this](const QString& path) {
					auto item = FileItem{QFileInfo{path}.fileName(), QFileInfo{path}.absolutePath()};
					previewFileItem(&item);
				}, this);
			});
		}
```
The browser root of a file is the folder its tree's top level stands for: the number of tree ancestors of the item is
how many folders to go up from the file's own folder (a `drums/kick01.ogg` under "My Samples" has 1 ancestor, so its
root is the samples folder - the whole factory tree, as the real-run bar wants). The search-results list is flat
(no ancestors), so a file found by searching uses its own folder as the root - stated, not a bug. The string
`"Find similar samples"` appears exactly once in that file. The window is a child of the tree widget (`this`), so the
preview lambda's `this` outlives it. Directory items, presets, projects and `.ds` files get no item.

### Step 10 - FFTW's planner, thread-safe where the platform allows it
- `CMakeLists.txt`, right after `FIND_PACKAGE(FFTW COMPONENTS fftw3f REQUIRED)` (added lines only):
  `find_library(FFTW3F_THREADS_LIBRARY NAMES fftw3f_threads HINTS <the folder of FFTW3F_LIBRARY>)`; when found, check
  with `check_library_exists` (module `CheckLibraryExists`, `CMAKE_REQUIRED_LIBRARIES` set to `${FFTW3F_LIBRARIES}` and
  unset afterwards) that it links `fftwf_make_planner_thread_safe`; only then `set(LMMS_HAVE_FFTW3F_THREADS TRUE)`.
  Library missing or too old -> the macro stays undefined and the build still succeeds (MinGW, MSVC/vcpkg, macOS, MSYS2).
- `src/lmmsconfig.h.in`: one added line `#cmakedefine LMMS_HAVE_FFTW3F_THREADS` (with the other `LMMS_HAVE_` lines).
- `src/CMakeLists.txt`: when `LMMS_HAVE_FFTW3F_THREADS`, `list(APPEND LMMS_REQUIRED_LIBS ${FFTW3F_THREADS_LIBRARY})`
  **before** the existing `SET(LMMS_REQUIRED_LIBS ${LMMS_REQUIRED_LIBS} ...)`, so it is linked into `lmmsobjs` ahead of
  `${FFTW3F_LIBRARIES}` (static linking needs that order).
- `src/core/Engine.cpp`: `#include "lmmsconfig.h"`, and under `#ifdef LMMS_HAVE_FFTW3F_THREADS` `#include <fftw3.h>`;
  the very first statement of `Engine::init()` - before `initProgress`, `BandLimitedWave::generateWaves()`,
  `Oscillator::waveTableInit()` (the first plans) and `new AudioEngine` - is, guarded by `#ifdef LMMS_HAVE_FFTW3F_THREADS`:
  ```cpp
  	static auto plannerThreadSafe = std::once_flag{};
  	std::call_once(plannerThreadSafe, [] { fftwf_make_planner_thread_safe(); });
  ```
  (`#include <mutex>`). Exactly once per process, also when tests call `Engine::init()` / `Engine::destroy()` repeatedly.
  `fftwf_make_planner_thread_safe()` appears nowhere else.
- Measured here: the configured `lmmsconfig.h` has `#define LMMS_HAVE_FFTW3F_THREADS`, `ldd lmms` shows
  `libfftw3f_threads.so.3`, and `nm -D --undefined-only lmms` lists `fftwf_make_planner_thread_safe` (it disappears when
  the call is dropped: the linker keeps only what is used).
- Without the macro nothing in this package plans FFTs off the GUI thread anyway (step 7); with it, any future worker
  that plans (or a GUI-thread plugin planning at the same moment) is safe as well.

### Your own tests (exact slot names; more slots are fine)
- `SampleDescriptorTest` (`QTEST_MAIN` or `QTEST_GUILESS_MAIN`, with `Engine::init(true)` / `Engine::destroy()`):
  `values_follow_the_stated_order`, `refuses_exactly_the_stated_inputs`, `only_the_first_ten_seconds_count`,
  `same_sound_at_two_rates_and_gains_is_close`, `click_noise_and_pad_are_far_apart`, `deterministic`,
  `distance_uses_the_stated_scales`.
- `SampleIndexTest`: `cache_is_version_1_with_relative_paths`, `unchanged_files_are_reused`,
  `vanished_files_are_dropped`, `unreadable_files_are_skipped`, `nearest_orders_by_distance_then_path`,
  `cancel_leaves_the_cache_untouched`.
- `SimilarSamplesWindowTest` (`QTEST_MAIN`: it shows widgets): `cache_file_path_rule`, `lists_the_ten_nearest`,
  `cancel_stops_the_build`, `double_click_previews`.
Fixtures: generated sounds written as 16-bit stereo PCM WAVs into a `QTemporaryDir`. Suggested sounds (the figures in
Context are for these): kick - `0.9 * exp(-t/0.15) * sin(phase)` with frequency `50 + 100 * exp(-t/0.05)` Hz, 0.6 s;
noise burst - LCG white noise (`x = x * 1664525 + 1013904223`) times `0.7 * exp(-t/0.05)`, 0.4 s; sine pad -
`0.4 * min(1, t/0.3) * (sin(2 pi 440 t) + 0.5 sin(2 pi 660 t))`, 2 s; click - one sample of 0.9 at 10 ms in 0.3 s of
silence. To prove "not decoded", rewrite a file with other audio of the same size and set its mtime back
(`QFile::setFileTime`).

## Acceptance criteria
Every one checked, with the commands and their output in the handoff report. `<workspace>` is the directory holding
`agent-build-kit/`; `$B` an empty build directory outside the fork.
1. `bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B"` succeeds with **0** `warning:`
   lines, and `cd "$B/tests" && QT_QPA_PLATFORM=offscreen ctest --output-on-failure --timeout 120 -j 8` is 100 % passed,
   including the three new tests with the slots above.
2. Only the 17 files differ from `main`; the three CMake source lists gain exactly their lines, sorted;
   `FileBrowser.cpp`, `CMakeLists.txt`, `src/CMakeLists.txt`, `src/lmmsconfig.h.in` and `Engine.cpp` only gain lines;
   submodules untouched.
3. The descriptor: 24 values in the order of step 2 (the 1 kHz tone gives the Context numbers within their rounding);
   the refusals of step 1 exactly (21999 refused, 22000 accepted; peak 0.00009 refused, 0.0002 accepted); 1000 and 2047
   frames accepted; 10 s cap at the buffer's own rate; NaN = 0.0; deterministic; buffer untouched.
4. Same sound at 44100/48000 Hz and gain 1/0.25: distance below 1.0 (gain alone below 0.01); click, noise burst and pad
   pairwise above 5.0. `descriptorDistance` uses the scales of step 3 exactly.
5. The index: the listing rule of step 4, cache schema version 1 of step 5 with relative paths, size, mtime and the
   descriptor; unchanged files reused without decoding; changed size or mtime decoded again; vanished files dropped;
   `cannot decode` / `no fingerprint` reasons (the throwing FLAC included); bad caches ignored; `progress` sequence
   `(0,N), (1,N) ... (N,N)`; `false` from it -> `build()` false, empty index, cache untouched; missing root -> false,
   nothing written; unwritable cache -> still true.
6. `nearest`: distance then path; `k` larger than the index, `k = 0`, negative `k`; by path without the query; unknown
   path empty.
7. The window: constructor returns while building; 10 rows `name / folder / distance` equal to `nearest(query, 10)`;
   `.` for root-level files; the statuses of step 7 verbatim; Cancel -> `Cancelled.`, no rows, cache bytes unchanged, a
   later window reuses the cache; close cancels and hides; destroying mid-build is safe; double-click previews the
   row's absolute path once; the event loop never stalls 100 ms while a 600 s WAV is indexed.
8. `cacheFileFor`, `browserRoot`, `canFindSimilar` and `findSimilar` as in step 8; the menu item of step 9, once, only
   for sample files.
9. Fingerprints are computed on the GUI thread through `build()`'s `describe` (called once per decoded file, never for
   reused ones); with the GUI thread blocked for 1.5 s the worker gets at most 1 file done.
10. Step 10: `lmmsconfig.h` of the Linux build defines `LMMS_HAVE_FFTW3F_THREADS`; `nm -D --undefined-only "$B/lmms"`
    lists `fftwf_make_planner_thread_safe`; the call is the first statement of `Engine::init()`, guarded and once only.

## Real-run bar
Set by the planner before any scoring; the planner runs it after the implementation, through the real menu action
(right-click a file in "My Samples" -> `Find similar samples`, i.e. the window's 10 rows), on the files' own sample rates.
Index LMMS's bundled `lmms-spike/lmms/data/samples` (whole tree, the other folders act as distractors). Query with every
file of `data/samples/drums` whose class has at least 3 members, the class taken from the file name: kick =
`bassdrum*`/`kick*`, snare = `snare*`, hihat = `hihat*`, clap = `clap*`, cymbal = `crash*`/`ride*`, shaker = `shaker*`.
For each query take the top 5 results excluding the query itself; a hit = same class. **PASS when the mean hit share over
all queries is >= 0.50 AND no class is below 0.30.** (Chance is well under 0.2.) The reference scores 0.555 with the
lowest class at 0.33 (see Context). There is no hold-out set: the planner fixed this set, and the distance scales of step 3
were tuned on it - implement step 3 exactly as written and do not re-tune.

## Out of scope - do NOT touch
- Text search, embeddings, the sidecar, any network; a search box in the sidebar; drag and drop from the window; sorting
  or filtering the rows; remembering windows; settings entries; icons; keyboard shortcuts.
- `.ds` (DrumSynth) files and any format but wav/ogg/flac; decoding only part of a file; any change to `SampleDecoder`
  (its throw on length-less FLACs is caught here, not fixed), `BandEnergy`, `ThreadPool` or `FileBrowser.h`.
- A limit on how big a root may be (indexing "My Home" walks the home folder on the worker thread; Cancel stops it after
  the current file) - note it in the handoff if you think it matters.

## Git
- Branch `wp-1062-similar-samples` from `main`. Commit:
  `WP-1062: Find similar samples - sound fingerprint, cached folder index and the file browser window`.
  Stage explicit paths only (never `git add -A`). Include `TASKS/WP-1062-similar-samples.md` with the handoff filled.
- **Do not push or merge.**

---
## Handoff report - completed by the agent

Implemented all 10 steps as specified (no re-tuning of the distance scales).

Files: the 17 listed plus this task file. Non-test changed lines: 1077 per git numstat (1030 in the six new files, 47 added lines in
FileBrowser.cpp, CMakeLists.txt, src/CMakeLists.txt, src/lmmsconfig.h.in, Engine.cpp and the two source lists) - under the
1100 cap, so comments are kept short.

Decisions
- `sampleDescriptor` builds the zero-padded stereo copy and the double mono signal once; the spectral values come from
  `bandEnergies()` only (coarse 8 bands over the padded buffer, fine 16 bands per 2048-frame window with hop 1024).
- `SampleIndex`: cache read as a map keyed by path; written with `QSaveFile` (atomic) after `mkpath`; a failed write is
  ignored. Decoder exceptions (`catch (...)`) and an exception from `describe` are turned into skipped entries
  ("cannot decode" / "no fingerprint"). `progress(0, total)` returning false also cancels. `nearest` sorts by
  (distance, path) with an explicit comparator.
- `SimilarSamplesWindow`: shared `State` (index, atomics, mutex/condvar, cancel flag, hand-over pointer) copied into the
  worker task; the worker's `describe` publishes the decoded file and waits for the GUI thread or cancel; the 10 ms
  `QTimer` answers at most one descriptor per tick, updates the progress bar and finishes when the future is ready. The
  void lambda is enqueued (the value-returning pitfall is avoided; the build result lives in `State::ok`).
- Step 10: `check_library_exists` is run against `${FFTW3F_THREADS_LIBRARY}` with `CMAKE_REQUIRED_LIBRARIES` set to
  `${FFTW3F_LIBRARIES}`; the macro is defined only when it links. `Engine::init()` starts with the `std::call_once` call.
- Tests: the length-less FLAC of the check is represented by a 240-byte FLAC (ffmpeg pipe output with STREAMINFO total
  samples 0, padding block removed) embedded as hex in `SampleIndexTest`; it ends up as "cannot decode". Extra window test
  slots: `blocked_gui_thread_lets_the_worker_finish_at_most_one_file`,
  `the_event_loop_does_not_stall_while_a_long_file_is_indexed` (600 s WAV at 22050 Hz).
- Known limit (as stated in the task): a 192 kHz file's descriptor would take about twice the 96 kHz figure (about 125 ms)
  on the GUI thread; indexing a huge root (e.g. the home folder) runs on the worker until Cancel, no size limit.
- The real-run bar (planner) was not run by me.

Acceptance criteria
1. `bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test --out "$B"` -> success;
   `grep -c "warning:" $B/lz_build.log` -> `0`;
   `cd $B/tests && QT_QPA_PLATFORM=offscreen ctest --output-on-failure --timeout 120 -j 8` ->
   `100% tests passed, 0 tests failed out of 47` (includes SampleDescriptorTest 9 slots, SampleIndexTest 8,
   SimilarSamplesWindowTest 8 - all passing, SimilarSamplesWindowTest run 3 more times, stable).
2. `git status --short`: only the 17 files plus this task file; the CMake lists gain exactly their lines at sorted
   positions; `git diff --numstat main` for the five existing files shows 0 deletions (12/0, 4/0, 14/0, 13/0, 1/0).
3. SampleDescriptorTest `values_follow_the_stated_order` (1 kHz tone matches the 24 Context numbers),
   `refuses_exactly_the_stated_inputs` (21999 refused, 22000/22050 accepted, peak 0.00009 refused, 0.0002 accepted, 1000
   and 2047 frames accepted, anti-phase refused), `only_the_first_ten_seconds_count` (12 s == its first 10 s, NaN == 0.0),
   `deterministic` (bit equal, buffer untouched): pass.
4. `same_sound_at_two_rates_and_gains_is_close` (distance < 1.0 across 44100/48000, gain < 0.01),
   `click_noise_and_pad_are_far_apart` (> 5.0), `distance_uses_the_stated_scales`: pass.
5. SampleIndexTest `cache_is_version_1_with_relative_paths` (listing rule, schema, progress (0,3)..(3,3), missing/file
   root -> false and nothing written, unwritable cache -> true), `unchanged_files_are_reused` (same size+mtime not decoded,
   changed mtime / size decoded), `vanished_files_are_dropped` (+ bad caches ignored), `unreadable_files_are_skipped`
   (garbage flac, silent wav, length-less flac), `cancel_leaves_the_cache_untouched`: pass.
6. `nearest_orders_by_distance_then_path` (25 equal distances in path order, k larger, 0, negative, by path without the
   query, twin kept, unknown path empty): pass.
7./9. SimilarSamplesWindowTest `lists_the_ten_nearest`, `cancel_stops_the_build` (Cancelled., no rows, cache bytes
   unchanged, close hides, destroy mid-build, next window reuses the cache), `double_click_previews`,
   `blocked_gui_thread_lets_the_worker_finish_at_most_one_file` (progress value <= 1 after a 1.5 s block, then completes),
   `the_event_loop_does_not_stall_while_a_long_file_is_indexed` (longest gap < 100 ms): pass.
8. `cache_file_path_rule` (cacheFileFor, browserRoot, canFindSimilar) pass; the menu item is in FileBrowser.cpp exactly
   once (`grep -c "Find similar samples" src/gui/FileBrowser.cpp` -> 1), only for `FileType::Sample` wav/ogg/flac.
10. `grep FFTW3F_THREADS $B/lmmsconfig.h` -> `#define LMMS_HAVE_FFTW3F_THREADS`;
    `nm -D --undefined-only $B/lmms | grep planner` -> `U fftwf_make_planner_thread_safe`;
    `ldd $B/lmms | grep fftw` -> `libfftw3f_threads.so.3`, `libfftw3f.so.3`; the call is the first statement of
    `Engine::init()`, under `#ifdef LMMS_HAVE_FFTW3F_THREADS`, in a `std::call_once`.
