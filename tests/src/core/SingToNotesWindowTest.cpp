/*
 * SingToNotesWindowTest.cpp - unit tests for the "Sing to notes" item of a
 *                              sample clip's context menu, the window that
 *                              shows the sung notes and its "Add track" button
 *
 * Copyright (c) 2026 DhunZilla contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include <QtTest>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <vector>

#include <QAction>
#include <QByteArray>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDomDocument>
#include <QFile>
#include <QLabel>
#include <QLayout>
#include <QMenu>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QString>
#include <QThreadPool>
#include <QTemporaryDir>
#include <QWidget>

#include "SingToNotesWindow.h"

#include "AutomationClip.h"
#include "DetuningHelper.h"
#include "Engine.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "Note.h"
#include "NoteImport.h"
#include "QuantizeMidiNotes.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace {

constexpr double pi = 3.14159265358979323846;

/* ---------------- fixtures: hand-written 16-bit stereo PCM WAVs ------------ */

f_cnt_t framesOf(double seconds, int sampleRate)
{
	return static_cast<f_cnt_t>(std::llround(seconds * sampleRate));
}

//! Writes `frames` frames as a 16-bit stereo PCM WAV at `sampleRate`.
bool writeWav(const QString& path, const std::vector<SampleFrame>& frames,
	int sampleRate)
{
	auto append16 = [](QByteArray& out, quint16 v) {
		out.append(char(v & 0xff));
		out.append(char((v >> 8) & 0xff));
	};
	auto append32 = [](QByteArray& out, quint32 v) {
		out.append(char(v & 0xff));
		out.append(char((v >> 8) & 0xff));
		out.append(char((v >> 16) & 0xff));
		out.append(char((v >> 24) & 0xff));
	};
	auto quantise = [](sample_t v) {
		const double scaled = std::clamp(double(v), -1.0, 1.0) * 32767.0;
		return quint16(quint16(std::int16_t(std::llround(scaled))));
	};

	const quint32 frameCount = quint32(frames.size());
	const quint32 dataSize = frameCount * 4; // two channels, 16 bit

	QByteArray out;
	out.append("RIFF", 4);
	append32(out, 36 + dataSize);
	out.append("WAVE", 4);
	out.append("fmt ", 4);
	append32(out, 16); // fmt chunk size
	append16(out, 1); // PCM
	append16(out, 2); // stereo
	append32(out, quint32(sampleRate));
	append32(out, quint32(sampleRate) * 4); // byte rate
	append16(out, 4); // block align
	append16(out, 16); // bits per sample
	out.append("data", 4);
	append32(out, dataSize);
	for (const SampleFrame& frame : frames)
	{
		append16(out, quantise(frame[0]));
		append16(out, quantise(frame[1]));
	}

	QFile file(path);
	if (!file.open(QIODevice::WriteOnly))
	{
		return false;
	}
	file.write(out);
	return true;
}

QByteArray readFile(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
	{
		return QByteArray();
	}
	return file.readAll();
}

struct Tone
{
	double start;
	double length;
	int key;
	double peak;
};

//! Sung tones: harmonics 1-3 of a per-harmonic accumulated phase (so a
//! vibrato does not drift), a 15 ms attack and a 60 ms release.
std::vector<SampleFrame> sung(const std::vector<Tone>& tones, double seconds,
	int rate, double vibrato = 0.015)
{
	std::vector<SampleFrame> out(std::size_t(framesOf(seconds, rate)));
	for (const Tone& tone : tones)
	{
		const double f0 = 440.0 * std::pow(2.0, (tone.key - 69) / 12.0);
		const auto first = std::size_t(framesOf(tone.start, rate));
		const auto count = std::size_t(framesOf(tone.length, rate));
		double phase = 0.0;
		for (std::size_t i = 0; i < count && first + i < out.size(); ++i)
		{
			const double t = double(i) / rate;
			phase += 2.0 * pi * f0 * (1.0 + vibrato * std::sin(2.0 * pi * 5.0 * t)) / rate;
			const double attack = std::min(1.0, t / 0.015);
			const double release = std::min(1.0, (tone.length - t) / 0.06);
			const double value = tone.peak * attack * release
				* (std::sin(phase) + 0.5 * std::sin(2.0 * phase) + 0.25 * std::sin(3.0 * phase))
				/ 1.75;
			out[first + i] = SampleFrame(sample_t(value));
		}
	}
	return out;
}

//! Plain sine tones at a constant 440 Hz-keyed pitch, no envelope - for the
//! level threshold.
std::vector<SampleFrame> plain(const std::vector<Tone>& tones, double seconds, int rate)
{
	std::vector<SampleFrame> out(std::size_t(framesOf(seconds, rate)));
	for (const Tone& tone : tones)
	{
		const double f0 = 440.0 * std::pow(2.0, (tone.key - 69) / 12.0);
		const auto first = std::size_t(framesOf(tone.start, rate));
		const auto count = std::size_t(framesOf(tone.length, rate));
		for (std::size_t i = 0; i < count && first + i < out.size(); ++i)
		{
			out[first + i] = SampleFrame(sample_t(
				tone.peak * std::sin(2.0 * pi * f0 * double(i) / rate)));
		}
	}
	return out;
}

//! The hummed line of the spec: eight notes after 0.6 s of silence.
std::vector<Tone> humLine(double offset = 0.0)
{
	const int keys[8] = {57, 60, 60, 62, 64, 57, 69, 65};
	const double starts[8] = {0.60, 1.15, 1.55, 2.25, 2.75, 3.20, 3.85, 4.25};
	const double lengths[8] = {0.45, 0.30, 0.55, 0.35, 0.30, 0.50, 0.30, 0.40};
	const double peaks[8] = {0.60, 0.30, 0.50, 0.15, 0.45, 0.25, 0.60, 0.10};
	std::vector<Tone> out;
	for (int i = 0; i < 8; ++i)
	{
		out.push_back(Tone{starts[i] + offset, lengths[i], keys[i], peaks[i]});
	}
	return out;
}

const std::vector<int> humKeys = {57, 60, 60, 62, 64, 57, 69, 65};

std::vector<int> keysOf(const std::vector<MidiFileNote>& notes)
{
	std::vector<int> out;
	for (const auto& note : notes) { out.push_back(note.key); }
	return out;
}

/* ------------------------------- the song side ---------------------------- */

//! A sample track of its own with one clip on it holding `file`.
SampleClip* newClip(Song* song, const QString& file = QString())
{
	auto track = static_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
	Q_CHECK_PTR(track);
	auto clip = static_cast<SampleClip*>(track->createClip(TimePos(0)));
	Q_CHECK_PTR(clip);
	if (!file.isEmpty()) { clip->setSampleFile(file); }
	return clip;
}

QString writeFixture(const QTemporaryDir& dir, const QString& name,
	const std::vector<SampleFrame>& frames, int rate)
{
	const QString path = dir.path() + "/" + name;
	return writeWav(path, frames, rate) ? path : QString();
}

//! startSingToNotes(); when it starts an analysis, waits for the worker and
//! processes events until the progress window is gone; returns the clip's window.
SingToNotesWindow* startAndWait(SampleClip* clip, QWidget* parent)
{
	if (SingToNotesWindow* window = SingToNotesWindow::startSingToNotes(clip, parent))
	{
		return window;
	}
	QThreadPool::globalInstance()->waitForDone();
	for (int i = 0; i < 500 && SingToNotesWindow::analysisWindow(clip); ++i)
	{
		QTest::qWait(20);
	}
	return SingToNotesWindow::windowOf(clip);
}

//! The notes a fresh window of `clip` holds, in song seconds (strength 0).
std::vector<MidiFileNote> measured(SampleClip* clip, QWidget* parent)
{
	SingToNotesWindow* window = startAndWait(clip, parent);
	return window ? window->notesToAdd() : std::vector<MidiFileNote>();
}

QPushButton* onlyButton(SingToNotesWindow* window)
{
	const QList<QPushButton*> buttons = window->findChildren<QPushButton*>();
	return buttons.count() == 1 ? buttons.first() : nullptr;
}

//! The track a window added: the last track of the song.
Track* lastTrack()
{
	return Engine::getSong()->tracks().back();
}

MidiClip* midiClipOf(Track* track)
{
	return static_cast<MidiClip*>(track->getClips().front());
}

//! tick -> semitones of a note's detuning.
std::map<int, float> detuningOf(const Note* note)
{
	std::map<int, float> out;
	if (!note->detuning()) { return out; }
	const auto& map = note->detuning()->automationClip()->getTimeMap();
	for (auto it = map.begin(); it != map.end(); ++it)
	{
		out[it.key()] = it.value().getInValue();
	}
	return out;
}

std::map<int, float> expectedDetuning(const std::vector<PitchBendPoint>& curve)
{
	std::map<int, float> out;
	for (const auto& point : curve)
	{
		out[int(std::llround(point.time * 100.0))] = float(point.cents / 100.0);
	}
	return out;
}

} // namespace


class SingToNotesWindowTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("LMMS_PLUGIN_DIR",
			(QCoreApplication::applicationDirPath() + "/../plugins").toUtf8());
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->setTempo(125);
	}

	void the_item_is_present_and_disabled_for_a_clip_with_no_sample()
	{
		SampleClip* empty = newClip(Engine::getSong());
		QWidget parent;
		QMenu menu;
		SingToNotesWindow::addSingToNotesAction(&menu, empty, &parent);
		QCOMPARE(menu.actions().count(), 1);
		QCOMPARE(menu.actions().first()->text(), QString("Sing to notes"));
		QVERIFY(!menu.actions().first()->isEnabled());
		QVERIFY(menu.actions().first()->icon().isNull());

		QMenu nothing;
		SingToNotesWindow::addSingToNotesAction(&nothing, nullptr, &parent);
		QCOMPARE(nothing.actions().count(), 1);
		QVERIFY(!nothing.actions().first()->isEnabled());
		SingToNotesWindow::addSingToNotesAction(nullptr, empty, &parent);

		QCOMPARE(SingToNotesWindow::canSingToNotes(nullptr), false);
		QCOMPARE(SingToNotesWindow::canSingToNotes(empty), false);
		QCOMPARE(SingToNotesWindow::startSingToNotes(empty, &parent), nullptr);
		QCOMPARE(SingToNotesWindow::startSingToNotes(nullptr, &parent), nullptr);
		QCOMPARE(SingToNotesWindow::analysisWindow(nullptr), nullptr);
		QCOMPARE(SingToNotesWindow::windowOf(nullptr), nullptr);
		QCOMPARE(SingToNotesWindow::analysisWindow(empty), nullptr);
		QCOMPARE(parent.findChildren<SingToNotesWindow*>().count(), 0);

		// a clip with a file is enabled, whatever the audio holds; adding the
		// item opens nothing
		QTemporaryDir dir;
		const QString file = writeFixture(dir, "hum.wav", sung(humLine(), 6.0, 48000), 48000);
		SampleClip* clip = newClip(Engine::getSong(), file);
		QMenu menu2;
		SingToNotesWindow::addSingToNotesAction(&menu2, clip, &parent);
		QVERIFY(menu2.actions().first()->isEnabled());
		QCOMPARE(parent.findChildren<SingToNotesWindow*>().count(), 0);
		menu2.actions().first()->trigger();
		QVERIFY(SingToNotesWindow::analysisWindow(clip) != nullptr);
		QCOMPARE(parent.findChildren<SingToNotesWindow*>().count(), 0);
		QThreadPool::globalInstance()->waitForDone();
		for (int i = 0; i < 500 && SingToNotesWindow::analysisWindow(clip); ++i) { QTest::qWait(20); }
		QCOMPARE(parent.findChildren<SingToNotesWindow*>().count(), 1);
	}

	void the_window_shows_the_count_and_the_controls_start_at_their_defaults()
	{
		QTemporaryDir dir;
		const QString file = writeFixture(dir, "hum.wav", sung(humLine(), 6.0, 48000), 48000);
		SampleClip* clip = newClip(Engine::getSong(), file);
		Song* song = Engine::getSong();
		const int tracks = int(song->tracks().size());
		const int channels = Engine::mixer()->numChannels();

		QWidget parent;
		SingToNotesWindow* window = startAndWait(clip, &parent);
		QVERIFY(window != nullptr);
		QVERIFY(window->isVisible());
		QVERIFY(window->isWindow());
		QCOMPARE(window->parentWidget(), &parent);
		QCOMPARE(window->windowTitle(), QString("Sing to notes"));
		QCOMPARE(window->notesText(), QString("Notes: 8"));
		QCOMPARE(window->messageText(), QString());
		QCOMPARE(window->strengthText(), QString("Quantize: 0%"));
		QCOMPARE(window->strength(), 0);
		QCOMPARE(window->gridIndex(), 2);
		QCOMPARE(window->pitchBends(), false);
		QVERIFY(window->hasNotes());
		QCOMPARE(window->trackName(), clip->getName() + " (sung)");
		QVERIFY(onlyButton(window)->isEnabled());
		QCOMPARE(onlyButton(window)->text(), QString("Add track"));

		QCOMPARE(window->layout()->count(), 7);
		QCOMPARE(window->findChildren<QLabel*>().count(), 3);
		QCOMPARE(window->findChildren<QSlider*>().count(), 1);
		QCOMPARE(window->findChildren<QComboBox*>().count(), 1);
		QCOMPARE(window->findChildren<QCheckBox*>().count(), 1);
		auto* slider = window->findChild<QSlider*>();
		QCOMPARE(slider->minimum(), 0);
		QCOMPARE(slider->maximum(), 100);
		QCOMPARE(slider->orientation(), Qt::Horizontal);
		auto* grid = window->findChild<QComboBox*>();
		const QStringList labels = {"1/4", "1/8", "1/16", "1/32", "1/64", "1/4T", "1/8T",
			"1/16T", "5 per beat", "7 per beat", "9 per beat"};
		QCOMPARE(grid->count(), 11);
		for (int i = 0; i < 11; ++i) { QCOMPARE(grid->itemText(i), labels[i]); }
		QCOMPARE(window->findChild<QCheckBox*>()->text(), QString("Pitch bends"));

		slider->setValue(37);
		QCOMPARE(window->strengthText(), QString("Quantize: 37%"));
		slider->setValue(100);
		QCOMPARE(window->strengthText(), QString("Quantize: 100%"));
		slider->setValue(0);
		QCOMPARE(window->strengthText(), QString("Quantize: 0%"));

		const auto notes = window->notesToAdd();
		QCOMPARE(keysOf(notes), humKeys);
		double lowest = 1.0, highest = 0.0;
		for (const auto& note : notes)
		{
			lowest = std::min(lowest, note.velocity);
			highest = std::max(highest, note.velocity);
		}
		QVERIFY(highest - lowest > 0.2);
		window->findChild<QCheckBox*>()->setChecked(true);
		const auto curves = window->curvesToAdd();
		QCOMPARE(curves.size(), std::size_t(8));
		int manyPoints = 0;
		for (const auto& curve : curves)
		{
			QVERIFY(!curve.empty());
			manyPoints += curve.size() > 1 ? 1 : 0;
		}
		QVERIFY(manyPoints >= 4);

		// nothing was added to the song by any of this
		QCOMPARE(int(song->tracks().size()), tracks);
		QCOMPARE(int(Engine::mixer()->numChannels()), channels);
	}

	void the_analysis_starts_at_the_first_sound_and_has_no_cap()
	{
		QTemporaryDir dir;
		QWidget parent;
		Song* song = Engine::getSong();

		// the same line behind 40 s of digital zeros: the same notes, 40 s later
		const auto line = sung(humLine(), 6.0, 8000);
		const auto behind = [&](double seconds) {
			std::vector<SampleFrame> all(std::size_t(framesOf(seconds, 8000)));
			all.insert(all.end(), line.begin(), line.end());
			return all;
		};
		const auto base = measured(newClip(song, writeFixture(dir, "a.wav", line, 8000)), &parent);
		const auto late = measured(newClip(song, writeFixture(dir, "b.wav", behind(40.0), 8000)), &parent);
		QCOMPARE(keysOf(base), humKeys);
		QCOMPARE(keysOf(late), humKeys);
		for (std::size_t i = 0; i < base.size(); ++i)
		{
			QVERIFY(std::abs(late[i].start - base[i].start - 40.0) < 0.001);
		}

		// no cap: notes at 2, 33 and 70 s of a 72 s file are three notes
		const auto notes = measured(newClip(song, writeFixture(dir, "c.wav",
			plain({Tone{2.0, 0.5, 60, 0.5}, Tone{33.0, 0.5, 64, 0.5}, Tone{70.0, 0.5, 67, 0.5}},
				72.0, 8000), 8000)), &parent);
		QCOMPARE(keysOf(notes), std::vector<int>({60, 64, 67}));
		QVERIFY(std::abs(notes[2].start - 70.0) < 0.1);

		// -60 dBFS: a quiet tone is not a sound, a slightly louder one is
		const auto quiet = [&](double peak, const QString& name) {
			return measured(newClip(song, writeFixture(dir, name,
				plain({Tone{0.0, 1.0, 69, peak}, Tone{5.0, 1.0, 60, 0.5}}, 7.0, 44100), 44100)), &parent);
		};
		const auto below = quiet(29.0 / 32768.0, "e.wav");
		QCOMPARE(keysOf(below), std::vector<int>({60}));
		const auto above = quiet(36.0 / 32768.0, "f.wav");
		QCOMPARE(above.size(), std::size_t(2));
		QCOMPARE(above[0].key, 69);
	}

	void an_offset_clip_measures_its_audible_range_and_places_notes_at_the_clip()
	{
		QTemporaryDir dir;
		QWidget parent;
		Song* song = Engine::getSong();
		const QString file = writeFixture(dir, "tones.wav", sung({
			Tone{1.0, 0.6, 72, 0.5}, Tone{3.5, 0.6, 60, 0.5}, Tone{5.0, 0.6, 64, 0.5},
			Tone{7.0, 0.6, 67, 0.5}, Tone{9.0, 0.6, 71, 0.5}}, 10.0, 48000), 48000);

		SampleClip* clip = newClip(song, file);
		clip->movePosition(TimePos(400));
		clip->setStartTimeOffset(TimePos(-300));
		clip->changeLength(TimePos(500));
		const auto notes = measured(clip, &parent);
		QCOMPARE(keysOf(notes), std::vector<int>({60, 64, 67}));
		QVERIFY(std::abs(notes[0].start - 4.5) < 0.1);
		QVERIFY(std::abs(notes[1].start - 6.0) < 0.1);
		QVERIFY(std::abs(notes[2].start - 8.0) < 0.1);

		SampleClip* later = newClip(song, writeFixture(dir, "one.wav",
			sung({Tone{0.5, 0.6, 62, 0.5}}, 3.0, 48000), 48000));
		later->movePosition(TimePos(200));
		later->setStartTimeOffset(TimePos(100));
		const auto one = measured(later, &parent);
		QCOMPARE(one.size(), std::size_t(1));
		QVERIFY(std::abs(one[0].start - 3.5) < 0.1);

		// the audible part is silent while the sample has tones outside it
		SampleClip* silent = newClip(song, file);
		silent->setStartTimeOffset(TimePos(-800));
		silent->changeLength(TimePos(80));
		SingToNotesWindow* window = startAndWait(silent, &parent);
		QCOMPARE(window->messageText(), QString("No notes found."));
	}

	void no_notes_shows_one_message_and_a_disabled_button()
	{
		QTemporaryDir dir;
		QWidget parent;
		Song* song = Engine::getSong();
		const int tracks = int(song->tracks().size());
		SampleClip* clip = newClip(song, writeFixture(dir, "zeros.wav",
			std::vector<SampleFrame>(48000 * 3), 48000));
		const int withClip = int(song->tracks().size());
		SingToNotesWindow* window = startAndWait(clip, &parent);
		QVERIFY(window != nullptr);
		QCOMPARE(window->messageText(), QString("No notes found."));
		QCOMPARE(window->notesText(), QString());
		QCOMPARE(window->strengthText(), QString("Quantize: 0%"));
		QVERIFY(!window->hasNotes());
		QVERIFY(!onlyButton(window)->isEnabled());
		QVERIFY(window->notesToAdd().empty());
		window->addTrack();
		QCOMPARE(int(song->tracks().size()), withClip);
		QVERIFY(withClip > tracks);

		// too short for any pitch estimate
		SampleClip* tiny = newClip(song, writeFixture(dir, "tiny.wav",
			plain({Tone{0.0, 0.01, 69, 0.5}}, 0.01, 48000), 48000));
		QCOMPARE(startAndWait(tiny, &parent)->messageText(),
			QString("No notes found."));
	}

	void strength_and_grid_decide_the_starts_at_the_project_tempo()
	{
		const std::vector<MidiFileNote> notes = {
			{0.113, 0.2, 60, 0.9, 0}, {0.401, 0.1, 64, 0.3, 0}, {1.07, 0.5, 67, 0.5, 0}};
		const std::vector<std::vector<PitchBendPoint>> curves(3);
		QWidget parent;
		Song* song = Engine::getSong();
		song->setTempo(120);
		SingToNotesWindow window(notes, curves, "x", &parent);

		QVERIFY(window.notesToAdd() == notes);

		auto* slider = window.findChild<QSlider*>();
		auto* grid = window.findChild<QComboBox*>();
		slider->setValue(100);
		QCOMPARE(SingToNotesWindow::gridBeats(0), 1.0);
		QCOMPARE(SingToNotesWindow::gridBeats(1), 0.5);
		QCOMPARE(SingToNotesWindow::gridBeats(2), 0.25);
		QCOMPARE(SingToNotesWindow::gridBeats(3), 0.125);
		QCOMPARE(SingToNotesWindow::gridBeats(4), 0.0625);
		QVERIFY(SingToNotesWindow::gridBeats(5) == 2.0 / 3.0);
		QVERIFY(SingToNotesWindow::gridBeats(6) == 1.0 / 3.0);
		QVERIFY(SingToNotesWindow::gridBeats(7) == 1.0 / 6.0);
		QVERIFY(SingToNotesWindow::gridBeats(8) == 1.0 / 5.0);
		QVERIFY(SingToNotesWindow::gridBeats(9) == 1.0 / 7.0);
		QVERIFY(SingToNotesWindow::gridBeats(10) == 1.0 / 9.0);
		QCOMPARE(SingToNotesWindow::gridBeats(-1), 0.0);
		QCOMPARE(SingToNotesWindow::gridBeats(11), 0.0);
		for (int index = 0; index < 11; ++index)
		{
			grid->setCurrentIndex(index);
			const double step = SingToNotesWindow::gridBeats(index) * 60.0 / 120.0; // seconds
			const auto got = window.notesToAdd();
			QCOMPARE(got.size(), notes.size());
			for (std::size_t i = 0; i < got.size(); ++i)
			{
				const double lines = got[i].start / step;
				QVERIFY(std::abs(got[i].start - std::round(lines) * step) < 1e-9);
				QCOMPARE(got[i].key, notes[i].key);
				QCOMPARE(got[i].length, notes[i].length);
				QCOMPARE(got[i].velocity, notes[i].velocity);
			}
		}

		// half way
		grid->setCurrentIndex(2);
		slider->setValue(50);
		const auto half = window.notesToAdd();
		const auto full = quantizeNotes(notes, 120.0, 0.25, 1.0);
		QVERIFY(full.has_value());
		for (std::size_t i = 0; i < notes.size(); ++i)
		{
			QVERIFY(std::abs(half[i].start - (notes[i].start + (*full)[i].start) / 2.0) < 1e-9);
		}

		// the tempo of the moment of the call
		slider->setValue(100);
		song->setTempo(60);
		const auto slower = window.notesToAdd();
		for (const auto& note : slower)
		{
			const double lines = note.start / 0.25; // a quarter beat at 60 bpm
			QVERIFY(std::abs(lines - std::round(lines)) < 1e-9);
		}
		QCOMPARE(int(song->getTempo()), 60);
	}

	void add_track_adds_one_track_named_after_the_clip_and_only_once()
	{
		QTemporaryDir dir;
		QWidget parent;
		Song* song = Engine::getSong();
		const QString file = writeFixture(dir, "1_Lead.wav", sung(humLine(), 6.0, 48000), 48000);
		const QByteArray bytes = readFile(file);
		SampleClip* clip = newClip(song, file);
		const QString name = clip->getName();
		const TimePos position = clip->startPosition();
		const TimePos length = clip->length();
		const TimePos offset = clip->startTimeOffset();
		const std::size_t size = clip->sample().sampleSize();
		const int tracks = int(song->tracks().size());
		const int channels = Engine::mixer()->numChannels();

		SingToNotesWindow* window = startAndWait(clip, &parent);
		QPointer<SingToNotesWindow> guard(window);
		QCOMPARE(int(song->tracks().size()), tracks);
		window->findChild<QSlider*>()->setValue(100);
		window->findChild<QComboBox*>()->setCurrentIndex(0);
		QCOMPARE(int(song->tracks().size()), tracks);

		onlyButton(window)->click();
		QCOMPARE(int(song->tracks().size()), tracks + 1);
		QCOMPARE(int(Engine::mixer()->numChannels()), channels + 1);
		Track* added = lastTrack();
		QCOMPARE(added->name(), name + " (sung)");
		QCOMPARE(added->numOfClips(), 1);
		QCOMPARE(int(midiClipOf(added)->notes().size()), 8);
		QVERIFY(!window->isVisible());
		QVERIFY(!onlyButton(window)->isEnabled());

		onlyButton(window)->click();
		window->addTrack();
		QCOMPARE(int(song->tracks().size()), tracks + 1);
		QCOMPARE(int(Engine::mixer()->numChannels()), channels + 1);

		// the original clip and its file are untouched
		QCOMPARE(clip->getName(), name);
		QVERIFY(clip->startPosition() == position);
		QVERIFY(clip->length() == length);
		QVERIFY(clip->startTimeOffset() == offset);
		QCOMPARE(clip->sample().sampleSize(), size);
		QCOMPARE(readFile(file), bytes);

		// the next "Sing to notes" measures again and opens a new window
		SingToNotesWindow* again = startAndWait(clip, &parent);
		QVERIFY(again != window);
		QVERIFY(again->isVisible());
		QCOMPARE(int(song->tracks().size()), tracks + 1);
	}

	void one_window_per_clip_that_goes_away_with_the_clip()
	{
		QTemporaryDir dir;
		const QString file = writeFixture(dir, "hum.wav", sung(humLine(), 6.0, 48000), 48000);
		Song* song = Engine::getSong();

		QWidget parent;
		SampleClip* clip = newClip(song, file);
		SingToNotesWindow* window = startAndWait(clip, &parent);
		window->findChild<QSlider*>()->setValue(40);
		QCOMPARE(startAndWait(clip, &parent), window);
		QCOMPARE(parent.findChildren<SingToNotesWindow*>().count(), 1);
		QCOMPARE(window->strength(), 40);

		// closing hides; the same window comes back with its controls
		window->close();
		QVERIFY(!window->isVisible());
		QCOMPARE(startAndWait(clip, &parent), window);
		QVERIFY(window->isVisible());
		QCOMPARE(window->strength(), 40);

		// another clip has its own window
		SampleClip* other = newClip(song, file);
		SingToNotesWindow* second = startAndWait(other, &parent);
		QVERIFY(second != window);

		// the window goes away with its clip
		QPointer<SingToNotesWindow> guard(window);
		delete clip;
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY(guard.isNull());
		QVERIFY(!QPointer<SingToNotesWindow>(second).isNull());

		// ... with its parent widget
		auto* lone = new QWidget;
		SampleClip* third = newClip(song, file);
		QPointer<SingToNotesWindow> viaParent(startAndWait(third, lone));
		QVERIFY(!viaParent.isNull());
		delete lone;
		QVERIFY(viaParent.isNull());
		QVERIFY(startAndWait(third, &parent) != nullptr);

		// ... and with a cleared song
		SampleClip* fourth = newClip(song, file);
		QPointer<SingToNotesWindow> viaSong(startAndWait(fourth, &parent));
		QVERIFY(!viaSong.isNull());
		song->clearProject();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY(viaSong.isNull());
	}

	void the_analysis_runs_off_the_gui_thread_behind_a_progress_window()
	{
		QTemporaryDir dir;
		QWidget parent;
		Song* song = Engine::getSong();
		const int tracks = int(song->tracks().size());
		SampleClip* clip = newClip(song, writeFixture(dir, "long.wav",
			sung(humLine(), 40.0, 48000), 48000));
		const int withClip = int(song->tracks().size());
		QVERIFY(withClip > tracks);

		QCOMPARE(SingToNotesWindow::startSingToNotes(clip, &parent), nullptr);
		QWidget* progress = SingToNotesWindow::analysisWindow(clip);
		QVERIFY(progress != nullptr);
		QVERIFY(!qobject_cast<SingToNotesWindow*>(progress));
		QCOMPARE(progress->windowTitle(), QString("Sing to notes"));
		QCOMPARE(progress->parentWidget(), &parent);
		QVERIFY(progress->isVisible());
		QVERIFY(progress->isWindow());
		QCOMPARE(progress->layout()->count(), 3);
		QCOMPARE(progress->findChildren<QLabel*>().count(), 1);
		QCOMPARE(progress->findChildren<QPushButton*>().count(), 1);
		QCOMPARE(progress->findChildren<QProgressBar*>().count(), 1);
		QCOMPARE(progress->findChild<QLabel*>()->text(), QString("Analysing... 0 s"));
		QCOMPARE(progress->findChild<QProgressBar*>()->minimum(), 0);
		QCOMPARE(progress->findChild<QProgressBar*>()->maximum(), 0);
		QCOMPARE(progress->findChild<QPushButton*>()->text(), QString("Cancel"));
		QCOMPARE(SingToNotesWindow::windowOf(clip), nullptr);

		// a second trigger shows the same progress window and starts nothing
		QCOMPARE(SingToNotesWindow::startSingToNotes(clip, &parent), nullptr);
		QCOMPARE(SingToNotesWindow::analysisWindow(clip), progress);
		QCOMPARE(parent.findChildren<QProgressBar*>().count(), 1);

		// the clip changes after the trigger: the result is the old audio's
		clip->setSampleFile(writeFixture(dir, "other.wav", std::vector<SampleFrame>(48000), 48000));

		SingToNotesWindow* window = startAndWait(clip, &parent);
		QVERIFY(window != nullptr);
		QCOMPARE(window->notesText(), QString("Notes: 8"));
		QVERIFY(SingToNotesWindow::analysisWindow(clip) == nullptr);
		QVERIFY(window->isVisible());
		QCOMPARE(SingToNotesWindow::startSingToNotes(clip, &parent), window);
		QCOMPARE(int(song->tracks().size()), withClip);
	}

	void cancel_and_a_deleted_clip_open_nothing()
	{
		QTemporaryDir dir;
		QWidget parent;
		Song* song = Engine::getSong();
		const QString file = writeFixture(dir, "long.wav", sung(humLine(), 30.0, 48000), 48000);

		// Cancel
		SampleClip* clip = newClip(song, file);
		const int tracks = int(song->tracks().size());
		QCOMPARE(SingToNotesWindow::startSingToNotes(clip, &parent), nullptr);
		QWidget* progress = SingToNotesWindow::analysisWindow(clip);
		QVERIFY(progress != nullptr);
		QPointer<QWidget> guard(progress);
		progress->findChild<QPushButton*>()->click();
		QCOMPARE(SingToNotesWindow::analysisWindow(clip), nullptr);
		QVERIFY(!progress->isVisible());
		QThreadPool::globalInstance()->waitForDone();
		QTest::qWait(150);
		QVERIFY(guard.isNull());
		QCOMPARE(SingToNotesWindow::windowOf(clip), nullptr);
		QCOMPARE(parent.findChildren<SingToNotesWindow*>().count(), 0);
		QCOMPARE(int(song->tracks().size()), tracks);

		// the next trigger analyses again
		SingToNotesWindow* again = startAndWait(clip, &parent);
		QVERIFY(again != nullptr);
		QCOMPARE(again->notesText(), QString("Notes: 8"));

		// closing the progress window is Cancel
		SampleClip* closed = newClip(song, file);
		QCOMPARE(SingToNotesWindow::startSingToNotes(closed, &parent), nullptr);
		SingToNotesWindow::analysisWindow(closed)->close();
		QCOMPARE(SingToNotesWindow::analysisWindow(closed), nullptr);
		QThreadPool::globalInstance()->waitForDone();
		QTest::qWait(150);
		QCOMPARE(SingToNotesWindow::windowOf(closed), nullptr);

		// the clip is deleted while it is analysed
		SampleClip* doomed = newClip(song, file);
		QCOMPARE(SingToNotesWindow::startSingToNotes(doomed, &parent), nullptr);
		QPointer<QWidget> doomedProgress(SingToNotesWindow::analysisWindow(doomed));
		delete doomed;
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY(doomedProgress.isNull());
		QThreadPool::globalInstance()->waitForDone();
		QTest::qWait(150);

		// the parent is deleted while it is analysed
		auto* lone = new QWidget;
		SampleClip* orphan = newClip(song, file);
		QCOMPARE(SingToNotesWindow::startSingToNotes(orphan, lone), nullptr);
		QVERIFY(SingToNotesWindow::analysisWindow(orphan) != nullptr);
		delete lone;
		QCOMPARE(SingToNotesWindow::analysisWindow(orphan), nullptr);
		QThreadPool::globalInstance()->waitForDone();
		QTest::qWait(150);
		QCOMPARE(SingToNotesWindow::windowOf(orphan), nullptr);
		QCOMPARE(SingToNotesWindow::startSingToNotes(orphan, &parent), nullptr);
		QVERIFY(SingToNotesWindow::analysisWindow(orphan) != nullptr);
		QVERIFY(startAndWait(orphan, &parent) != nullptr);
	}

	void pitch_bends_become_each_notes_own_detuning()
	{
		QTemporaryDir dir;
		QWidget parent;
		const QString file = writeFixture(dir, "hum.wav", sung(humLine(), 6.0, 48000), 48000);
		Song* song = Engine::getSong();

		SingToNotesWindow* window = startAndWait(newClip(song, file), &parent);
		QVERIFY(window->curvesToAdd().empty());
		window->findChild<QCheckBox*>()->setChecked(true);
		const auto curves = window->curvesToAdd();
		const auto notes = window->notesToAdd();
		QCOMPARE(curves.size(), notes.size());
		onlyButton(window)->click();

		const auto& added = midiClipOf(lastTrack())->notes();
		QCOMPARE(int(added.size()), 8);
		for (std::size_t i = 0; i < added.size(); ++i)
		{
			QVERIFY(added[i]->detuning() != nullptr);
			QCOMPARE(added[i]->key(), notes[i].key);
			const auto got = detuningOf(added[i]);
			const auto want = expectedDetuning(curves[i]);
			QVERIFY(!want.empty());
			QCOMPARE(got.size(), want.size());
			for (const auto& [tick, value] : want)
			{
				QVERIFY(got.count(tick) == 1);
				QCOMPARE(got.at(tick), value);
			}
		}

		// off: no detuning at all
		SingToNotesWindow* plain = startAndWait(newClip(song, file), &parent);
		onlyButton(plain)->click();
		for (const Note* note : midiClipOf(lastTrack())->notes())
		{
			QVERIFY(note->detuning() == nullptr);
		}
	}

	void the_detuning_survives_save_and_reload()
	{
		QTemporaryDir dir;
		QWidget parent;
		const QString file = writeFixture(dir, "hum.wav", sung(humLine(), 6.0, 48000), 48000);
		SingToNotesWindow* window = startAndWait(
			newClip(Engine::getSong(), file), &parent);
		window->findChild<QCheckBox*>()->setChecked(true);
		onlyButton(window)->click();

		Track* track = lastTrack();
		MidiClip* original = midiClipOf(track);
		QDomDocument doc;
		QDomElement element = doc.createElement("midiclip");
		doc.appendChild(element);
		original->saveSettings(doc, element);
		QVERIFY(doc.toString().contains("detuning"));

		auto* loaded = static_cast<MidiClip*>(track->createClip(TimePos(1920)));
		loaded->loadSettings(element);
		QCOMPARE(loaded->notes().size(), original->notes().size());
		for (std::size_t i = 0; i < original->notes().size(); ++i)
		{
			const auto want = detuningOf(original->notes()[i]);
			QVERIFY(!want.empty());
			const auto got = detuningOf(loaded->notes()[i]);
			// the saved text keeps about six digits of a value
			QCOMPARE(got.size(), want.size());
			for (const auto& [tick, value] : want)
			{
				QVERIFY(got.count(tick) == 1);
				QVERIFY(std::abs(got.at(tick) - value) < 1e-5f);
			}
		}
	}

	void add_note_track_without_curves_writes_no_detuning()
	{
		Song* song = Engine::getSong();
		const std::vector<MidiFileNote> notes = {
			{1.0, 0.5, 60, 0.8, 0}, {2.0, 0.5, 62, 0.8, 0}};

		for (int variant = 0; variant < 2; ++variant)
		{
			QVERIFY(variant == 0 ? addNoteTrack(notes, "plain", song)
				: addNoteTrack(notes, "plain", song, nullptr, {}));
			QDomDocument doc;
			QDomElement element = doc.createElement("midiclip");
		doc.appendChild(element);
			midiClipOf(lastTrack())->saveSettings(doc, element);
			QVERIFY(!doc.toString().contains("detuning"));
			for (const Note* note : midiClipOf(lastTrack())->notes())
			{
				QVERIFY(note->detuning() == nullptr);
			}
		}

		// the exact points of a curve: later wins a tick, empty curve writes nothing
		const std::vector<std::vector<PitchBendPoint>> curves = {
			{{0.0, 0.0}, {0.025, 250.0}, {0.024999, -37.5}, {0.5, -1200.0}}, {}};
		QVERIFY(addNoteTrack(notes, "bent", song, nullptr, curves));
		const auto& added = midiClipOf(lastTrack())->notes();
		QVERIFY(detuningOf(added[0]) == (std::map<int, float>{
			{0, 0.0f}, {2, -0.375f}, {3, 2.5f}, {50, -12.0f}}));
		QVERIFY(added[1]->detuning() == nullptr);

		// refusals: in order, and nothing is added
		const int tracks = int(song->tracks().size());
		QString error = "untouched";
		QVERIFY(!addNoteTrack(notes, "bad", song, &error, {{}}));
		QCOMPARE(error, QString("there must be one pitch bend curve per note"));
		QVERIFY(!addNoteTrack(notes, "bad", song, &error, {{{0.6, 0.0}}, {}}));
		QCOMPARE(error, QString("note 1: pitch bend time must be inside the note"));
		QVERIFY(!addNoteTrack(notes, "bad", song, &error, {{{0.5, 1200.5}}, {}}));
		QCOMPARE(error, QString("note 1: pitch bend must be between -1200 and 1200 cents"));
		QVERIFY(addNoteTrack(notes, "edge", song, nullptr, {{{0.5, 1200.0}}, {}}));
		QCOMPARE(int(song->tracks().size()), tracks + 1);
	}
};

QTEST_MAIN(SingToNotesWindowTest)

#include "SingToNotesWindowTest.moc"
