---
id: WP-1050
title: "Detect key" in a sample clip's context menu - the key of the clip's audio, answered in a window
phase: C
status: ready
depends_on: [WP-1015, WP-1027, WP-1028, WP-1036, WP-1046]
estimate_agent_hours: 1.0
human_review: none
touches: [include/DetectSampleKeyWindow.h, src/gui/DetectSampleKeyWindow.cpp, src/gui/clips/SampleClipView.cpp, src/gui/CMakeLists.txt, tests/src/core/DetectSampleKeyWindowTest.cpp, tests/CMakeLists.txt]
---

## Context - why this exists

`dz/docs/PLAN.md`, milestone "key and tempo in the GUI": the user right-clicks a **sample** clip, chooses
**Detect key**, and a small window answers which key that clip's audio is in - the same answer the MIDI clip
already gives in its own context menu, the same words, the same layout. A sample is the half that was missing:
WP-1029 gave a MIDI clip its **Detect key** item and its answer window (`src/gui/clips/MidiClipView.cpp:938-1085`),
and WP-1030/WP-1036/WP-1042/WP-1046 built the audio detector; nothing calls that detector from the GUI yet.
This package is the whole audio half: the menu item, the window, and the one call that runs the analysis.
It adds **no** analysis, **no** chroma, **no** key scoring and **no** name formatting of its own, and it changes
**nothing** in the song - detecting a key is a question, not an edit.

Existing code - read it first, do not reimplement or change any of it:
- `include/EstimateKeyFromAudio.h` / `src/core/EstimateKeyFromAudio.cpp` (WP-1030/WP-1036/WP-1042/WP-1046, all on
  this base): `std::optional<ChromaAnalysis> estimateKeyFromAudio( const SampleFrame* buffer, f_cnt_t frames,
  int sampleRate )`. Since WP-1046 it resamples to one fixed analysis rate, so it answers the **same key at any
  sample rate** - which is exactly why this package must hand it the file's own rate and nothing else. It refuses
  a rate that cannot carry the analysed band, and it refuses a buffer too short for one analysis window or too
  quiet to say anything, returning `std::nullopt`. `ChromaAnalysis` carries `KeyEstimate key`.
- `include/EstimateKey.h` (WP-1028): `KeyEstimate{int tonic /* 0..11 before display */, KeyMode mode, double score,
  int runnerUpTonic, KeyMode runnerUpMode, double runnerUpScore}`.
- `include/DetectClipKey.h` (WP-1028): `QString keyDisplayName( const KeyEstimate& )` - the only thing that turns an
  estimate into words (`C major`, `F# minor`, sharp spellings, the tonic wrapped mod 12). Never build a note name here.
- `include/SampleDecoder.h` (WP-1015): `SampleDecoder::decode( const QString& path )` returns
  `std::optional<Result>` with `std::vector<SampleFrame> data; int sampleRate;` - a **whole-file, blocking** decode,
  `std::nullopt` when the file cannot be read or understood. It cannot read part of a file, and `sampleRate` is the
  only truthful rate for those frames.
- `include/SampleClip.h`: `sampleFile()` - stored **shortened** (`userladspa:tmp/xyz/click.wav`), so nothing but
  `PathUtil::toAbsolute()` understands it - and `sampleLength()`, `sample()`.
- `src/gui/DetectTempoWindow.cpp` / `include/DetectTempoWindow.h` (WP-1027, on this base): the sibling per-action
  window on the very same clip. Copy its **shape** exactly: `QWidget(parent)` plus `setWindowFlags( Qt::Window )`,
  never modal, never a `QDialog`, it never destroys itself, a static `canDetectX(clip)` gate, a static
  `addDetectXAction( QMenu*, clip, parent )` that only sets the item's enabled state, and a static
  `startDetectX( clip, parent )` that does the work and returns the window. `SampleClipView::constructContextMenu`
  already ends with `DetectTempoWindow::addDetectTempoAction( cm, m_clip, this );`.
- `src/gui/clips/MidiClipView.cpp:938-1085` (WP-1029): the MIDI clip's answer window. The two windows must **read
  the same**, so take its wording and its layout from there: the title, the three answer lines, the one message
  line when there is no answer, and the four labels in that order.

Measured on this base (`80d3b91b7d57`), in a QtTest with `Engine::init( true )` and `QT_QPA_PLATFORM=offscreen`,
fixtures written by hand as 16-bit stereo WAVs (two chord sequences, each 7 chords of 0.55 s with 0.03 s gaps, a
silent first 1.1 s, chords alternating amplitude 0.5 / 0.14, each note doubled an octave down, harmonics 1-3):
- the C major sequence at 44100 Hz: `Key: C major`, `Score: 0.911`, `Runner-up: G major (0.792)`;
- the A minor sequence at 44100 Hz: `Key: A minor`, `Score: 0.877`, `Runner-up: E minor (0.689)`;
- the same two fixtures written at **22050 Hz** and at **48000 Hz** answer the **same key and the same runner-up**;
  only the score moves a little with the rate (the C major fixture answers `Score: 0.911` at 44100 and at 22050 and
  `Score: 0.905` at 48000), because WP-1046's resampling is not bit-identical between rates. So the **key** is what
  the rate must not change; do not chase the last decimal of the score.
- the rate argument is not a formality: those same 48000 Hz frames handed to `estimateKeyFromAudio` with **44100**
  in the rate argument answer **D# minor** for the C major fixture and **D# major** for the A minor one, and the
  8000 Hz fixtures answer **A# minor** and **A# major** - the whole chromagram shifts by the rate ratio. A window
  that hard-codes 44100 is wrong on every file that is not 44100 Hz.
- the length floor is observable through the action at both rates: a 44100 Hz file of **8191** frames answers
  `No key found.` while **8192** and 8193 answer a key; at 22050 Hz **4095** frames answer `No key found.` and
  **4096** and 4097 answer - 4096 frames at 22050 Hz are the 8192 analysed frames WP-1046 needs.
- exact silence (1 s at 44100 Hz, both channels 0.0) decodes fine and analyses to `std::nullopt` - the window still
  opens, and it says `No key found.`
- cost, over real audio (demo project renderings, 44100 Hz stereo): the analysis is about **11 ms per second of
  audio** - 66 s of audio took **711 ms** to analyse, and a whole real piece took **1.4 s to 4.0 s** end to end
  through the action, decode included. The decode itself dominates memory: a 66 s file decodes to 2.9 M frames
  (**22 MB**) and a longer real piece to 16.1 M frames (**129 MB**). Nothing here is fast enough to matter for a
  clip the user can see, but nothing here is free either: say in the header that the decode is whole-file and
  synchronous, and do not add a length cap (see step 5).

## Spec - what to build

### Files

Six files, all of them yours; a working package of this shape measures 266 changed source lines
(header 101, implementation 159, `SampleClipView.cpp` 5, `src/gui/CMakeLists.txt` 1) plus your own test -
under the 300 changed-source-line cap for one package, with little room to spare. If you find yourself
needing more, or needing a change in a file not listed here, stop and write a `PROPOSE:` note instead.

- `include/DetectSampleKeyWindow.h` - new.
- `src/gui/DetectSampleKeyWindow.cpp` - new, add one line `gui/DetectSampleKeyWindow.cpp` to `src/gui/CMakeLists.txt`
  in the sorted place (directly before `gui/DetectTempoWindow.cpp`).
- `src/gui/clips/SampleClipView.cpp` - the menu item and its include.
- `tests/src/core/DetectSampleKeyWindowTest.cpp` - new, plus one line in the `LMMS_TESTS` list of
  `tests/CMakeLists.txt` in the sorted place (between `src/core/DetectKeyWindowTest.cpp` and
  `src/core/DetectTempoWindowTest.cpp`).

The name is `DetectSampleKeyWindow` because `DetectKeyWindow` is already taken by the MIDI clip window in the same
namespace (`lmms::gui`).

### Interface - exactly these names, in `namespace lmms::gui`, `LMMS_EXPORT`

```cpp
class LMMS_EXPORT DetectSampleKeyWindow : public QWidget
{
public:
	DetectSampleKeyWindow( const KeyEstimate& estimate, QWidget* parent = nullptr );
	DetectSampleKeyWindow( QWidget* parent = nullptr );	// the window with no answer

	QString keyText() const;		// the key line, empty when there is no answer
	QString scoreText() const;		// the score line
	QString runnerUpText() const;	// the runner-up line
	QString messageText() const;	// the message line, "No key found." without an answer
	bool hasKey() const;		// whether this window carries an answer

	static bool canDetectKey( SampleClip* clip );
	static void addDetectKeyAction( QMenu* menu, SampleClip* clip, QWidget* parent );
	static DetectSampleKeyWindow* startDetectKey( SampleClip* clip, QWidget* parent );

protected:
	void closeEvent( QCloseEvent* event ) override;
};
```

`keyText()`, `scoreText()`, `runnerUpText()` and `messageText()` are the window's own labels read back; they exist
so the menu item and the answer can be verified without a screen.

**How the steps below are meant to be read.** The bodies they show are the bodies the check reads, so write them as
they are written, with the **same names** and the **same conditions**: the parameters `clip`, `menu`, `parent` and
`event`, the locals `decoded`, `analysis`, `window` and `runnerUp`, and the three conditions of step 2 sitting
directly on `clip`, `clip->sampleFile()` and `clip->sampleLength()` - the check reads `canDetectKey`'s body,
`addDetectKeyAction`'s body and `startDetectKey`'s body once each, and a condition or a name it cannot see in that
body counts as a missing one. Only the **shape** is free: spacing and line breaks, `||` or `!`-guards or `?:`, one
`return` or three, `!clip` or `clip != nullptr` - all of those are accepted, and nothing outside those three
conditions may decide the gate.

### Step 1 - the menu item

In `SampleClipView::constructContextMenu( QMenu* cm )`, after the existing
`DetectTempoWindow::addDetectTempoAction( cm, m_clip, this );`, add one separator and one call, and nothing else:

```cpp
	DetectTempoWindow::addDetectTempoAction( cm, m_clip, this );

	cm->addSeparator();

	DetectSampleKeyWindow::addDetectKeyAction( cm, m_clip, this );
```

`DetectSampleKeyWindow::addDetectKeyAction( cm, m_clip, this )` is the **last statement** of the function, it is
passed `cm`, `m_clip` and `this`, and it is not nested inside anything. Add `#include "DetectSampleKeyWindow.h"`.

### Step 2 - which clip can be asked

`canDetectKey( SampleClip* clip )` is true exactly when all three hold, and false otherwise:

```cpp
	return clip != nullptr
		&& !clip->sampleFile().isEmpty()
		&& clip->sampleLength() != 0;
```

The same three gates as "Detect tempo" and the stem split. A clip whose sample lives in memory only (no file to
decode) and a clip whose file holds no audio are both **disabled**. Whether the audio yields an answer at all is
the analysis' business and never a reason to disable the item.

### Step 3 - adding the item does nothing but add it

`addDetectKeyAction( QMenu* menu, SampleClip* clip, QWidget* parent )`:
* `menu == nullptr` - return, having done nothing;
* one item, text exactly `tr("Detect key")`, no icon;
* `action->setEnabled( canDetectKey( clip ) )` - the item is **present even when it cannot be used**;
* `connect( action, &QAction::triggered, menu, [clip, parent]() { startDetectKey( clip, parent ); } )`.

Adding the item must decode nothing, analyse nothing and open no window. Only triggering it works.

### Step 4 - what the window says, word for word

Both constructors build the window the same way: the title `tr("Detect key")`,
`setWindowFlags( Qt::Window )`, one `QVBoxLayout` holding exactly four `QLabel`s as children of the window, added
in this order and no other:

1. the key line,
2. the score line,
3. the runner-up line,
4. the message line.

With an answer, from the `KeyEstimate`:

```cpp
	m_keyLabel->setText( tr( "Key: %1" ).arg( keyDisplayName( estimate ) ) );
	m_scoreLabel->setText( tr( "Score: %1" ).arg( estimate.score, 0, 'f', 3 ) );
	m_runnerUpLabel->setText( tr( "Runner-up: %1 (%2)" )
		.arg( keyDisplayName( runnerUp ) )	// the estimate with the runner-up in the winner's place
		.arg( estimate.runnerUpScore, 0, 'f', 3 ) );
```

and the message line is **empty**. Without an answer the three answer lines are **empty** and the message line is
exactly `tr("No key found.")`. All four labels stay visible in both cases - an empty one is still a label, so the
window does not move when it has an answer. Only the two scores are ever rounded, and only in these labels: keep the
`KeyEstimate` you were given exactly as it is. The window has **no button**: detecting a key applies nothing, so
there is nothing to apply.

### Step 5 - what is analysed

`startDetectKey( SampleClip* clip, QWidget* parent )`:

```cpp
	if ( !canDetectKey( clip ) )	{ return nullptr; }
	const auto decoded = SampleDecoder::decode( PathUtil::toAbsolute( clip->sampleFile() ) );
	std::optional<ChromaAnalysis> analysis;
	if ( decoded )
	{
		analysis = estimateKeyFromAudio( decoded->data.data(),
			f_cnt_t( decoded->data.size() ), decoded->sampleRate );
	}
	DetectSampleKeyWindow* window = analysis
		? new DetectSampleKeyWindow( analysis->key, parent )
		: new DetectSampleKeyWindow( parent );
	window->show();
	return window;
```

Three rules in that code, and all three are checkable:
* the path goes through `PathUtil::toAbsolute()` before the decoder sees it (a clip stores it shortened);
* the **whole decoded file** is analysed - not the clip's trimmed range (`sample().startFrame()` / `endFrame()` /
  `sampleLength()` play no part), and no first-N-seconds cap. A clip trimmed on screen to a silent stretch still
  answers the whole file's key;
* the rate argument is **`decoded->sampleRate`**, the rate the decoder reported for those frames. Never a literal
  44100, never `clip->sample().sampleRate()`, never the project's rate. A 48000 Hz or 8000 Hz file must answer the
  same key as the same audio at 44100 Hz (measured above: a hard-coded 44100 answers D# minor instead of C major).

A file that cannot be decoded any more - deleted, or overwritten with garbage after the clip was made - is the same
case as silence: `SampleDecoder::decode` returns `std::nullopt`, `startDetectKey` still opens the window, and it
says `No key found.`. That is the only message in this package, and it is shown for every no-answer case; the gate
of step 2 is what decides **not** to open a window at all.

One call opens one window: `startDetectKey` shows it and returns it. Asking the same clip again gives another window
with the same answer.

### Step 6 - the song is not touched

Detecting a key changes nothing: no `Engine::getSong()->setModified()`, no new or changed track, clip, note, mixer
channel, tempo or project file, and the file on disk is only ever read. Asking twice answers the same and still
changes nothing.

### Step 7 - the window's ownership and lifetime

Exactly the rules of `DetectTempoWindow`, because the menu rules are the same:
* parented to the clip view (`parent`), and `isWindow()` is true;
* `Qt::NonModal` - never `setModal()`, never `QDialog`, never `exec()`;
* never `Qt::WA_DeleteOnClose`, never `deleteLater()`: closing **hides** it. `closeEvent` is
  `hide(); event->accept();` and the window stays alive with its answer, `close()` returns true, and it can be
  shown again;
* nothing in this package deletes the window.

### Step 8 - what may not be done here

* no analysis, chroma, key scoring, note naming or rate conversion of your own: **one** call to
  `estimateKeyFromAudio`, and `keyDisplayName` for **both** names - the answer and the runner-up, so
  twice, exactly as in step 4. No naming of your own anywhere;
* no threading, no `QThreadPool`, no progress window: the answer is synchronous, like "Detect tempo";
* no new third-party dependency, no CMake change outside the one source line and the one test line;
* nothing in the submodules, and no file outside the six above.

### Your own test

`tests/src/core/DetectSampleKeyWindowTest.cpp`, a QtTest with `Engine::init( true )`, `QT_QPA_PLATFORM=offscreen`
and fixtures it writes itself as 16-bit stereo WAVs (no data file, no absolute `/home/...` path). It must have
these six slots, with these exact names:

* `the_gate_needs_a_sample_file_with_audio`
* `the_window_names_key_score_and_runner_up`
* `no_answer_shows_one_message_only`
* `the_window_is_non_modal_and_survives_close`
* `the_menu_item_is_disabled_without_a_sample`
* `the_action_answers_on_a_chord_sequence`

Write the fixtures with **exactly** these helpers - copy them into your test as they are written here. The answers
measured above are only reproducible with them: the MIDI notes of the two sequences, the 12 ms attack and 90 ms
release, the `1 / (harmonic * 2.2)` weights, the `0.017 * (chord % 3)` start offsets (which do **not** accumulate),
the 1.1 s of leading silence and the 0.35 s tail, the right channel at 0.92 of the left, the harmonics cut above
11 kHz, the normalisation by the number of notes and the 16-bit rounding each move the third decimal of a score.

```cpp
void writeWav(const QString& path, const std::vector<SampleFrame>& frames, int sampleRate)
{
	QFile file(path);
	file.open(QIODevice::WriteOnly);
	QDataStream stream(&file);
	stream.setByteOrder(QDataStream::LittleEndian);
	const quint32 dataBytes = quint32(frames.size()) * 4;
	file.write("RIFF");
	stream << quint32(36 + dataBytes);
	file.write("WAVEfmt ");
	stream << quint32(16) << quint16(1) << quint16(2) << quint32(sampleRate)
		<< quint32(sampleRate * 4) << quint16(4) << quint16(16);
	file.write("data");
	stream << dataBytes;
	for (const SampleFrame& frame : frames)
	{
		const double left = std::clamp(double(frame.left()), -1.0, 1.0) * 32767.0;
		const double right = std::clamp(double(frame.right()), -1.0, 1.0) * 32767.0;
		stream << qint16(std::lround(left)) << qint16(std::lround(right));
	}
}

double midiHz(int key) { return 440.0 * std::pow(2.0, (key - 69) / 12.0); }

//! A chord sequence like music: silent for the first 1.1 s, chords alternating loud and quiet,
//! a bass note an octave down, chords not aligned to anything.
std::vector<SampleFrame> chordSequence(int sampleRate, const std::vector<std::vector<int>>& chords,
	double leadingSilence = 1.1)
{
	const double chordSeconds = 0.55;
	const double gapSeconds = 0.03;
	const double total = leadingSilence + chords.size() * (chordSeconds + gapSeconds) + 0.35;
	std::vector<SampleFrame> out(size_t(total * sampleRate), SampleFrame(0.0f, 0.0f));

	double t0 = leadingSilence;
	for (size_t chord = 0; chord < chords.size(); ++chord)
	{
		const double amplitude = chord % 2 == 0 ? 0.5 : 0.14;
		const double start = t0 + 0.017 * double(chord % 3);
		const double end = start + chordSeconds;
		std::vector<double> freqs;
		for (int key : chords[chord])
		{
			freqs.push_back(midiHz(key));
			freqs.push_back(midiHz(key - 12));
		}
		for (size_t i = 0; i < out.size(); ++i)
		{
			const double t = double(i) / sampleRate;
			if (t < start || t >= end)
			{
				continue;
			}
			const double envelope = std::min(1.0, (t - start) / 0.012)
				* std::min(1.0, (end - t) / 0.09);
			double value = 0.0;
			for (double freq : freqs)
			{
				for (int harmonic = 1; harmonic <= 3; ++harmonic)
				{
					if (freq * harmonic > 11000.0)
					{
						break;
					}
					value += std::sin(2.0 * M_PI * freq * harmonic * t) / (harmonic * 2.2);
				}
			}
			value *= amplitude * envelope / double(freqs.size() / 2);
			out[i] = SampleFrame(float(value), float(value * 0.92));
		}
		t0 += chordSeconds + gapSeconds;
	}
	return out;
}

//! Exactly `frames` frames of a steady C major chord: the shortest buffer the analysis accepts, so
//! its length floor can be read on either side (8191 / 8192 frames at 44100 Hz, 4095 / 4096 at 22050).
std::vector<SampleFrame> steadyChord(int sampleRate, int frames)
{
	std::vector<SampleFrame> out;
	out.resize(size_t(frames));
	for (int i = 0; i < frames; ++i)
	{
		const double t = double(i) / sampleRate;
		double value = 0.0;
		for (int key : {60, 64, 67})
		{
			value += std::sin(2.0 * M_PI * midiHz(key) * t) * 0.33;
		}
		out[i] = SampleFrame(float(value), float(value));
	}
	return out;
}

const std::vector<std::vector<int>> cMajorChords = {{60, 64, 67}, {65, 69, 72}, {67, 71, 74},
	{60, 64, 67}, {65, 69, 72}, {67, 71, 74}, {60, 64, 67}};
const std::vector<std::vector<int>> aMinorChords = {{57, 60, 64}, {62, 65, 69}, {64, 67, 71},
	{57, 60, 64}, {62, 65, 69}, {64, 67, 71}, {57, 60, 64}};
```

The last slot must go **through the action** - build the clip, call `startDetectKey` (or trigger the menu item) -
and must assert, for `chordSequence( 44100, cMajorChords )`, exactly `Key: C major`, `Score: 0.911` and
`Runner-up: G major (0.792)`, and for `chordSequence( 44100, aMinorChords )` exactly `Key: A minor`,
`Score: 0.877` and `Runner-up: E minor (0.689)`. Then the **same key and the same runner-up** for those two
fixtures written at 22050 Hz and at 48000 Hz: only the score moves a little with the rate there (measured above),
so compare a cross-rate score with what `estimateKeyFromAudio` answers for the same file whole at its own rate
rather than with a second number you wrote down.

## Acceptance criteria

- [ ] the build is warning-free and every unit test passes (`lz_build.sh "$PWD" --test`);
- [ ] `SampleClipView::constructContextMenu` ends with `DetectSampleKeyWindow::addDetectKeyAction( cm, m_clip, this )`
      preceded by one `cm->addSeparator()`; the item's text is `Detect key`;
- [ ] the item is disabled - and `startDetectKey` opens nothing - for no clip at all, for a clip with sample data in
      memory and no file, and for a clip whose file holds no audio; it is enabled for a clip with a file with audio;
- [ ] adding the item decodes nothing and opens no window; triggering it opens exactly one window per call,
      parented to the widget passed in, `Qt::NonModal`, `isWindow()`, and the window's own text is asserted;
- [ ] with an answer the window reads `Key: C major`, `Score: 0.911`, `Runner-up: G major (0.792)` for the C major
      fixture and `Key: A minor`, `Score: 0.877`, `Runner-up: E minor (0.689)` for the A minor one, with the message
      line empty; the two scores are shown to three decimal places;
- [ ] with no answer - silence, a file too short for one analysis window, a file that cannot be decoded - the window
      still opens and shows exactly `No key found.` with the three answer lines empty;
- [ ] the whole file is analysed at the rate the decoder reported: a clip trimmed on screen to a silent range still
      answers the whole file's key, and the two fixtures answer their own key at 22050, 44100 and 48000 Hz;
      8191 frames at 44100 Hz answer `No key found.` while 8192 answer a key, and 4095 / 4096 at 22050 Hz the same;
- [ ] the window is not a `QDialog`, never modal, has no button, no `WA_DeleteOnClose` and no `deleteLater()`;
      `close()` hides it, keeps it alive and lets it be shown again with the same answer;
- [ ] asking the same clip twice gives the same answer, and nothing in the song changed: the track count, the tempo,
      the mixer, `isModified()`, the clip's own `sampleFile()` / `sample().sampleSize()` / `sampleRate()` /
      `startFrame()` / `endFrame()`, and the bytes of the file on disk.

## Real-run bar

Gate needs-run: the planner runs the built commit on real music before it merges (not the agent's job).
* Set: the 23 Bach/Chopin preludes (the hold-out set, held back from every draft and fixture), each put on a sample
  clip of a sample track and asked **through the menu action**, every file analysed at its **own sample rate** -
  no file is converted or resampled first.
* Bar: an answer (never `No key found.`) for every clip; the answer identical to what
  `estimateKeyFromAudio` returns for that file whole at its own rate; the same key for the same audio played at
  44100, 48000 and 96000 Hz on at least 21 of 23; nothing in the project changed by the asking, and the whole set
  asked in under 60 s wall clock on the build machine.

## Out of scope - do NOT touch

* WP-1030/WP-1036/WP-1042/WP-1046's detector (`src/core/EstimateKey*.cpp`, the profiles, the resampling) - call it,
  change nothing in it;
* `SampleDecoder`, `SampleBuffer`, `SampleFrame`, `LmmsTypes`, `AudioResampler` - read them, change nothing;
* the MIDI clip's window (`src/gui/clips/MidiClipView.cpp`, `DetectKeyWindow` there) - match its wording, do not
  edit it, do not factor the two windows into one base class;
* `SampleClipView`'s other items, and `DetectTempoWindow` itself;
* "Mark in piano roll", inserting notes, creating a track, or any other way of acting on the answer: this window
  answers only, which is why it has no button;
* showing the key on the clip itself, on the track, or in the project file; no new project-file data;
* a length or quality cap, a progress window, background threads or a cached answer;
* a sample-rate conversion before the analysis - the analysis takes the file as it is (WP-1046);
* performance work beyond what the header says about the whole-file decode.

## Git

* branch `wp-1050-detect-key-sample-clip`, from the current HEAD (the integration base: do not switch to main first)
* one commit, message exactly:
  `WP-1050: "Detect key" on a sample clip - the clip's audio answered in the same window as a MIDI clip's key`
* stage the six paths explicitly (never `git add -A`); do not push or merge.

---

## Handoff report - completed by the agent

### What was written

Exactly the six files of the spec, nothing else:

```
 include/DetectSampleKeyWindow.h            new, 104 lines
 src/gui/DetectSampleKeyWindow.cpp          new, 159 lines
 src/gui/clips/SampleClipView.cpp           +5 (include, one separator, one call)
 src/gui/CMakeLists.txt                     +1 (gui/DetectSampleKeyWindow.cpp, before gui/DetectTempoWindow.cpp)
 tests/src/core/DetectSampleKeyWindowTest.cpp  new, the six required slots
 tests/CMakeLists.txt                       +1 (src/core/DetectSampleKeyWindowTest.cpp, between DetectKeyWindowTest.cpp
                                             and DetectTempoWindowTest.cpp)
```

269 changed source lines (104 + 159 + 5 + 1) against the 266 the task measured for this shape; the test file
(787 lines) is on top of that, in the same range as the sibling `DetectTempoWindowTest.cpp` (833 lines).
No file outside the six was touched, no CMake change beyond the two listed lines.

### Acceptance criterion 1 - warning-free build, every unit test passes

```
$ export QT_QPA_PLATFORM=offscreen
$ B=$(bash <workspace>/agent-build-kit/loop/tools/lz_build.sh "$PWD" --test | tail -1)
$ echo "$B"
/home/shubhankar_dgx/qwen-scratch/par/WP-1050-detect-key-sample-clip/build/lzb.74lzOp

$ grep -c warning "$B/lz_build.log"
0
$ grep "tests passed" "$B/lz_build.log"
100% tests passed, 0 tests failed out of 40
```

The whole suite (40 test binaries, ctest run by `lz_build.sh --test`) passes, including the new one:

```
      Start 13: DetectSampleKeyWindowTest
29/40 Test #13: DetectSampleKeyWindowTest ........   Passed    3.01 sec
```

`QT_QPA_PLATFORM=offscreen` was set for every run. No test was disabled or weakened; no build warning was
silenced.

### Acceptance criterion 2 - the menu item

`SampleClipView::constructContextMenu` ends with the call, preceded by one separator, not nested in anything:

```diff
@@ -178,6 +179,10 @@ void SampleClipView::constructContextMenu(QMenu* cm)
 	cm->addSeparator();
 
 	DetectTempoWindow::addDetectTempoAction(cm, m_clip, this);
+
+	cm->addSeparator();
+
+	DetectSampleKeyWindow::addDetectKeyAction(cm, m_clip, this);
 }
```

The item's own text is asserted in the test (`the_menu_item_is_disabled_without_a_sample`):
`QCOMPARE(item->text(), QString("Detect key"));` and `QCOMPARE(item->icon().isNull(), true);`.

### Acceptance criterion 3 - the gate

`canDetectKey` is the three conditions on `clip`, `clip->sampleFile()` and `clip->sampleLength()` and nothing
else, and `startDetectKey` returns `nullptr` - no window, no decode - for each clip that fails it. Asserted in
`the_gate_needs_a_sample_file_with_audio`: no clip at all (`canDetectKey(nullptr) == false`), a clip with sample
data in memory and no file (`sampleFile() == QString()`, `sampleLength() != 0`), a clip whose file holds no audio
(an 8-frame WAV, `sampleLength() == 0`); all three give `startDetectKey(...) == nullptr` and
`parent.findChildren<DetectSampleKeyWindow*>().count() == 0`. A clip with a file with audio gives `true`, and the
same three disabled cases are re-checked through the menu item in
`the_menu_item_is_disabled_without_a_sample` (`isEnabled() == false`, and triggering opens nothing).

### Acceptance criterion 4 - adding the item does nothing, triggering opens one window

Same slot: after `addDetectKeyAction(&menu, fileClip, &parent)` there is exactly one action, and
`parent.findChildren<DetectSampleKeyWindow*>().count() == 0` - nothing decoded, nothing analysed, no window.
Twice `item->trigger()` gives exactly two windows, `windows.count() == 2`, `windows.at(0) != windows.at(1)`, each
`parentWidget() == &parent`, `isWindow()`, `Qt::NonModal`, visible, and both answering `Key: C major`. The
witnesses of criterion 9 are compared before and after adding, and again after the two triggers.

### Acceptance criterion 5 - the words of an answer

`the_action_answers_on_a_chord_sequence`, at 44100 Hz, both fixtures through the action:

```
cmaj_44100.wav (44100 Hz): "Key: C major", "Score: 0.911", "Runner-up: G major (0.792)"
amin_44100.wav (44100 Hz): "Key: A minor", "Score: 0.877", "Runner-up: E minor (0.689)"
```

asserted as exact `QCOMPARE`s on `keyText()`, `scoreText()`, `runnerUpText()`, with
`QCOMPARE(window->messageText(), QString())`. Three decimals are asserted directly on the labels as well
(`the_window_names_key_score_and_runner_up`: `Score: 0.911` for an estimate whose score is 0.911234,
`Score: 0.000` for 0.0004, `Runner-up: G major (1.000)` for 0.9999), and `keyDisplayName` is the only thing that
names anything - both names, so twice, with a tonic above 12 wrapped (`tonic 43` reads `Key: G minor`).
`checkWindowContents()` additionally proves the getter text is what the four visible labels say, in the order
key, score, runner-up, message.

### Acceptance criterion 6 - no answer

`no_answer_shows_one_message_only`: the no-answer constructor and three real files through the action - 1 s of
exact silence, 8191 frames of a steady chord, and real audio overwritten with garbage (`SampleDecoder::decode`
returns `std::nullopt`):

```
silence.wav: "No key found."
8191_frames.wav: "No key found."
```

each with `messageText() == "No key found."`, all three answer lines empty and `hasKey() == false`. The window
still opens in every case (`QVERIFY(answer != nullptr)`).

### Acceptance criterion 7 - the whole file, at the decoder's rate

```
cmaj_22050.wav (22050 Hz): "Key: C major", "Score: 0.911", "Runner-up: G major (0.792)"
amin_22050.wav (22050 Hz): "Key: A minor", "Score: 0.877", "Runner-up: E minor (0.689)"
cmaj_48000.wav (48000 Hz): "Key: C major", "Score: 0.911", "Runner-up: G major (0.792)"
amin_48000.wav (48000 Hz): "Key: A minor", "Score: 0.877", "Runner-up: E minor (0.689)"
```

Same key and same runner-up at 22050, 44100 and 48000 Hz for both fixtures (the score happened to stay at the
44100 figure here; per the task's instruction the 22050 and 48000 scores are compared against what
`estimateKeyFromAudio` answers for that file whole at its own rate - decoded through `SampleDecoder` in the test
with `QCOMPARE(decoded->sampleRate, sampleRate)` - and not against a second number written down).

The length floor, through the action, on both sides at both rates:

```
floor_44100_8191.wav (44100 Hz): "", "No key found."
floor_44100_8192.wav (44100 Hz): "Key: C major", ""
floor_44100_8193.wav (44100 Hz): "Key: C major", ""
floor_22050_4095.wav (22050 Hz): "", "No key found."
floor_22050_4096.wav (22050 Hz): "Key: C major", ""
floor_22050_4097.wav (22050 Hz): "Key: C major", ""
```

The trimmed range plays no part: the C major file trimmed on screen to frames 0-600 - inside its own 1.1 s of
leading silence, `sample().startFrame() == 0`, `sample().endFrame() == 600` - still answers

```
trimmed to the silent start: "Key: C major"
```

The rate argument is `decoded->sampleRate` and the analysis is called exactly once, over
`decoded->data.data()` / `decoded->data.size()`; there is no cap of any kind.

### Acceptance criterion 8 - the window's shape and lifetime

`the_window_is_non_modal_and_survives_close`: `windowTitle() == "Detect key"`, `isWindow()`,
`windowModality() == Qt::NonModal`, `parentWidget() == &parent`,
`testAttribute(Qt::WA_DeleteOnClose) == false`, `dynamic_cast<QDialog*>(window) == nullptr`; `close()` returns
true and the window is hidden; after `sendPostedEvents(nullptr, QEvent::DeferredDelete)` a `QPointer` still
points at it (with its parent), and showing it again gives the very same three lines. The same for a no-answer
window. `checkWindowContents()` asserts `findChildren<QPushButton*>().count() == 0` - no button - and
`closeEvent` is `hide(); event->accept();`; there is no `deleteLater()` anywhere in the package.

### Acceptance criterion 9 - the song is untouched

Same slot: asking the same clip twice gives two windows with identical `keyText()`, `scoreText()` and
`runnerUpText()`, and a `Witnesses` snapshot taken before both calls is compared after them - `sampleFile()`,
`sample().sampleSize()`, `sample().sampleRate()`, `startFrame()`, `endFrame()`, the track count,
`Engine::mixer()->numChannels()`, the tempo, `song->isModified()`, and the whole `QByteArray` of the file on
disk. All ten comparisons pass. There is no `setModified()`, no note/track/clip/mixer/tempo write anywhere in
`DetectSampleKeyWindow.cpp` - it includes no `Engine.h`/`Song.h` at all, and the only file access is the
read-only `SampleDecoder::decode`.

### Notes

* No analysis, chroma, scoring, naming or resampling of its own: one call to `estimateKeyFromAudio`, two calls to
  `keyDisplayName`, no threading, no progress window, no new dependency.
* The header states that the decode is whole-file and blocking and what it costs (a 66 s file is about 22 MB),
  and no length cap was added, as required.
* No `PROPOSE:` and no `BLOCKED:`. The real-run bar (23 preludes through the menu action) is the planner's gate
  and was not run here.

### Git

Branch `wp-1050-detect-key-sample-clip` from the integration base `80d3b91b7`, one commit:

```
WP-1050: "Detect key" on a sample clip - the clip's audio answered in the same window as a MIDI clip's key
```

staged as the six explicit paths plus this task file; nothing pushed, nothing merged.

