/*
 * DetectSampleKeyWindowTest.cpp - unit tests for the "Detect key" item of a
 *                                 sample clip's context menu and the window
 *                                 that answers the key of its audio file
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
#include <memory>
#include <optional>
#include <vector>

#include <QAction>
#include <QByteArray>
#include <QCoreApplication>
#include <QDataStream>
#include <QDialog>
#include <QEvent>
#include <QFile>
#include <QLabel>
#include <QLayout>
#include <QList>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QString>
#include <QTemporaryDir>
#include <QWidget>

#include "DetectSampleKeyWindow.h"

#include "DetectClipKey.h"
#include "Engine.h"
#include "EstimateKeyFromAudio.h"
#include "Mixer.h"
#include "PathUtil.h"
#include "Sample.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleDecoder.h"
#include "SampleFrame.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace {

/* ---------------- fixtures: hand-written 16-bit stereo PCM WAVs ------------ */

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

/* --------------------------------- the song side -------------------------- */

//! A sample track of its own with one clip on it, so that what one clip does
//! cannot reach another one.
SampleClip* newClip(Song* song)
{
	auto track = static_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
	Q_CHECK_PTR(track);
	auto clip = static_cast<SampleClip*>(track->createClip(TimePos(0)));
	Q_CHECK_PTR(clip);
	return clip;
}

//! A clip on a sample file written into `dir`.
SampleClip* clipOnFile(Song* song, const QString& path,
	const std::vector<SampleFrame>& frames, int sampleRate)
{
	writeWav(path, frames, sampleRate);
	SampleClip* clip = newClip(song);
	clip->setSampleFile(path);
	return clip;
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

//! Everything asking for a key is not allowed to touch.
struct Witnesses
{
	QString sampleFile;
	std::size_t sampleSize;
	int sampleRate;
	int startFrame;
	int endFrame;
	int tracks;
	int mixerChannels;
	int tempo;
	bool modified;
	QByteArray fileBytes;
};

Witnesses witnessesOf(SampleClip* clip, const QString& wavPath)
{
	Song* song = Engine::getSong();
	return Witnesses{
		clip->sampleFile(),
		clip->sample().sampleSize(),
		clip->sample().sampleRate(),
		clip->sample().startFrame(),
		clip->sample().endFrame(),
		int(song->tracks().size()),
		int(Engine::mixer()->numChannels()),
		int(song->getTempo()),
		song->isModified(),
		readFile(wavPath)
	};
}

void witnessesUnchanged(const Witnesses& before, const Witnesses& after)
{
	QCOMPARE(after.sampleFile, before.sampleFile);
	QCOMPARE(after.sampleSize, before.sampleSize);
	QCOMPARE(after.sampleRate, before.sampleRate);
	QCOMPARE(after.startFrame, before.startFrame);
	QCOMPARE(after.endFrame, before.endFrame);
	QCOMPARE(after.tracks, before.tracks);
	QCOMPARE(after.mixerChannels, before.mixerChannels);
	QCOMPARE(after.tempo, before.tempo);
	QCOMPARE(after.modified, before.modified);
	QCOMPARE(after.fileBytes, before.fileBytes);
}

/* --------------------------------- widgets -------------------------------- */

//! The four labels of the window, in layout order: key, score, runner-up,
//! message - and nothing else, in either case, and no button ever.
void checkWindowContents(DetectSampleKeyWindow* window)
{
	QVERIFY(window->layout() != nullptr);
	window->layout()->activate();
	QCOMPARE(window->layout()->count(), 4);
	// No widget outside the layout, and no fifth one inside it.
	QCOMPARE(window->findChildren<QLabel*>().count(), 4);
	QCOMPARE(window->findChildren<QPushButton*>().count(), 0);
	QCOMPARE(window->findChildren<QWidget*>().count(), 4);
	QCOMPARE(dynamic_cast<QDialog*>(window) != nullptr, false);

	const QWidget* widgets[4] = {nullptr, nullptr, nullptr, nullptr};
	for (int i = 0; i < window->layout()->count(); ++i)
	{
		QWidget* widget = window->layout()->itemAt(i)->widget();
		QVERIFY2(widget != nullptr, "a layout item is not a widget");
		QCOMPARE(widget->parentWidget(), static_cast<QWidget*>(window));
		QVERIFY2(widget->isVisible(), "a widget of the window is hidden");
		widgets[i] = widget;
	}

	const auto* key = qobject_cast<const QLabel*>(widgets[0]);
	const auto* score = qobject_cast<const QLabel*>(widgets[1]);
	const auto* runnerUp = qobject_cast<const QLabel*>(widgets[2]);
	const auto* message = qobject_cast<const QLabel*>(widgets[3]);
	QVERIFY(key != nullptr);
	QVERIFY(score != nullptr);
	QVERIFY(runnerUp != nullptr);
	QVERIFY(message != nullptr);

	// What the getters answer is what these visible labels say.
	QCOMPARE(key->text(), window->keyText());
	QCOMPARE(score->text(), window->scoreText());
	QCOMPARE(runnerUp->text(), window->runnerUpText());
	QCOMPARE(message->text(), window->messageText());
	// ... and in the order key, score, runner-up, message.
	QVERIFY(key->pos().y() < score->pos().y());
	QVERIFY(score->pos().y() < runnerUp->pos().y());
	QVERIFY(runnerUp->pos().y() < message->pos().y());
}

//! `menu`'s one action, or null if it does not have exactly one.
QAction* onlyItem(QMenu* menu)
{
	return menu->actions().count() == 1 ? menu->actions().first() : nullptr;
}

QString shownScore(double score)
{
	return QStringLiteral("Score: %1").arg(score, 0, 'f', 3);
}

} // namespace


class DetectSampleKeyWindowTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}


	// Which clip can be asked: a file with audio in it, and nothing else - no
	// clip at all, a clip with sample data in memory only and a clip whose file
	// holds no audio all fail the gate and get no window at all.
	void the_gate_needs_a_sample_file_with_audio()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString audioFile = dir.path() + "/chords.wav";
		const QString almostNothing = dir.path() + "/almost_nothing.wav";

		Song* song = Engine::getSong();

		// The one clip that can be asked.
		SampleClip* fileClip = clipOnFile(song, audioFile,
			steadyChord(44100, 44100), 44100);
		QCOMPARE(PathUtil::toAbsolute(fileClip->sampleFile()),
			PathUtil::toAbsolute(audioFile));
		QVERIFY(!fileClip->sampleFile().isEmpty());
		QVERIFY(fileClip->sampleLength() != 0);
		QCOMPARE(DetectSampleKeyWindow::canDetectKey(fileClip), true);

		// Audio in memory only: no file for the decoder to read.
		SampleClip* memoryClip = newClip(song);
		memoryClip->setSampleBuffer(
			std::make_shared<const SampleBuffer>(steadyChord(44100, 44100), 44100));
		QCOMPARE(memoryClip->sampleFile(), QString());
		QVERIFY2(memoryClip->sampleLength() != 0, qPrintable(QStringLiteral(
			"sampleLength() of a 44100 frame buffer is %1")
			.arg(memoryClip->sampleLength().getTicks())));
		QCOMPARE(DetectSampleKeyWindow::canDetectKey(memoryClip), false);

		// A file, but no audio in it.
		SampleClip* emptyFileClip = clipOnFile(song, almostNothing,
			steadyChord(44100, 8), 44100);
		QVERIFY(!emptyFileClip->sampleFile().isEmpty());
		QVERIFY2(emptyFileClip->sampleLength() == 0, qPrintable(QStringLiteral(
			"sampleLength() of an 8 frame WAV is %1")
			.arg(emptyFileClip->sampleLength().getTicks())));
		QCOMPARE(DetectSampleKeyWindow::canDetectKey(emptyFileClip), false);

		// A clip that is not there at all.
		QCOMPARE(DetectSampleKeyWindow::canDetectKey(nullptr), false);

		// Every clip that fails the gate gets neither a window nor a decode.
		QWidget parent;
		QCOMPARE(DetectSampleKeyWindow::startDetectKey(memoryClip, &parent), nullptr);
		QCOMPARE(DetectSampleKeyWindow::startDetectKey(emptyFileClip, &parent),
			nullptr);
		QCOMPARE(DetectSampleKeyWindow::startDetectKey(nullptr, &parent), nullptr);
		QCOMPARE(parent.findChildren<DetectSampleKeyWindow*>().count(), 0);

		// The gate is only those three: audio too short for one analysis window,
		// and silence, are the analysis' business, and both keep an enabled item.
		const QString tooShort = dir.path() + "/too_short.wav";
		SampleClip* shortClip = clipOnFile(song, tooShort, steadyChord(44100, 8191),
			44100);
		QCOMPARE(DetectSampleKeyWindow::canDetectKey(shortClip), true);
		const QString silenceFile = dir.path() + "/silence.wav";
		SampleClip* silentClip = clipOnFile(song, silenceFile,
			std::vector<SampleFrame>(44100), 44100);
		QCOMPARE(DetectSampleKeyWindow::canDetectKey(silentClip), true);
	}

	// The window of an answer: the key, the score to three decimals and the
	// runner-up, named by keyDisplayName for both, and no message line.
	void the_window_names_key_score_and_runner_up()
	{
		QWidget parent;

		KeyEstimate estimate;
		estimate.tonic = 0;
		estimate.mode = KeyMode::Major;
		estimate.score = 0.911234;
		estimate.runnerUpTonic = 7;
		estimate.runnerUpMode = KeyMode::Major;
		estimate.runnerUpScore = 0.791901;

		DetectSampleKeyWindow window(estimate, &parent);
		window.show();
		QCOMPARE(window.keyText(), QString("Key: C major"));
		QCOMPARE(window.scoreText(), QString("Score: 0.911"));
		QCOMPARE(window.runnerUpText(), QString("Runner-up: G major (0.792)"));
		QCOMPARE(window.messageText(), QString());
		QCOMPARE(window.hasKey(), true);
		QCOMPARE(window.windowTitle(), QString("Detect key"));
		checkWindowContents(&window);

		// Sharp spellings, a minor mode, and a tonic that is wrapped mod 12.
		KeyEstimate sharp = estimate;
		sharp.tonic = 43; // 7 mod 12 -> G
		sharp.mode = KeyMode::Minor;
		sharp.runnerUpTonic = 10;
		sharp.runnerUpMode = KeyMode::Minor;
		DetectSampleKeyWindow sharpWindow(sharp, &parent);
		QCOMPARE(sharpWindow.keyText(), QString("Key: G minor"));
		QCOMPARE(sharpWindow.runnerUpText(), QString("Runner-up: A# minor (0.792)"));

		// Both scores are shown to three decimals and nowhere else are they
		// rounded: a tonic, a mode and a score of any size come through as they
		// are given.
		KeyEstimate tiny = estimate;
		tiny.score = 0.0004;
		tiny.runnerUpScore = 0.9999;
		DetectSampleKeyWindow tinyWindow(tiny, &parent);
		QCOMPARE(tinyWindow.scoreText(), QString("Score: 0.000"));
		QCOMPARE(tinyWindow.runnerUpText(), QString("Runner-up: G major (1.000)"));
		QCOMPARE(tinyWindow.hasKey(), true);
	}

	// With no answer there is exactly one message, the three answer lines are
	// empty, and the same one line for silence, for audio shorter than one
	// analysis window and for a file that cannot be decoded at all.
	void no_answer_shows_one_message_only()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		Song* song = Engine::getSong();
		QWidget parent;

		// The window without an answer, built directly.
		DetectSampleKeyWindow window(&parent);
		window.show();
		QCOMPARE(window.messageText(), QString("No key found."));
		QCOMPARE(window.keyText(), QString());
		QCOMPARE(window.scoreText(), QString());
		QCOMPARE(window.runnerUpText(), QString());
		QCOMPARE(window.hasKey(), false);
		checkWindowContents(&window);

		// End to end, through the action: exact silence, a file one frame below
		// the length floor, and a file that cannot be decoded any more.
		const struct
		{
			const char* name;
			std::vector<SampleFrame> audio;
			int sampleRate;
		} cases[] = {
			{"silence.wav", std::vector<SampleFrame>(44100), 44100},
			{"8191_frames.wav", steadyChord(44100, 8191), 44100},
		};
		for (const auto& testCase : cases)
		{
			const QString path = dir.path() + '/' + testCase.name;
			SampleClip* clip = clipOnFile(song, path, testCase.audio,
				testCase.sampleRate);
			QCOMPARE(DetectSampleKeyWindow::canDetectKey(clip), true);
			DetectSampleKeyWindow* answer = DetectSampleKeyWindow::startDetectKey(
				clip, &parent);
			QVERIFY2(answer != nullptr, path.toUtf8().constData());
			QCOMPARE(answer->messageText(), QString("No key found."));
			QCOMPARE(answer->keyText(), QString());
			QCOMPARE(answer->scoreText(), QString());
			QCOMPARE(answer->runnerUpText(), QString());
			QCOMPARE(answer->hasKey(), false);
			qDebug().noquote() << QStringLiteral("%1: \"%2\"")
				.arg(path, answer->messageText());
		}

		// A file that cannot be decoded: real audio the clip was given, garbage
		// written over it afterwards. The gate still lets the clip through.
		const QString broken = dir.path() + "/broken.wav";
		SampleClip* brokenClip = clipOnFile(song, broken, steadyChord(44100, 44100),
			44100);
		QVERIFY(readFile(broken).size() > 44);
		{
			QFile file(broken);
			QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
			file.write("this is not audio at all");
		}
		QCOMPARE(SampleDecoder::decode(PathUtil::toAbsolute(brokenClip->sampleFile()))
			.has_value(), false);
		DetectSampleKeyWindow* undecodable = DetectSampleKeyWindow::startDetectKey(
			brokenClip, &parent);
		QVERIFY(undecodable != nullptr);
		QCOMPARE(undecodable->messageText(), QString("No key found."));
		QCOMPARE(undecodable->keyText(), QString());
		QCOMPARE(undecodable->hasKey(), false);
	}

	// The window is a window: non-modal, titled, parented, not a QDialog, with
	// no button, and closing it only hides it - it stays alive, keeps its answer
	// and can be shown again.
	void the_window_is_non_modal_and_survives_close()
	{
		KeyEstimate estimate;
		estimate.tonic = 9;
		estimate.mode = KeyMode::Minor;
		estimate.score = 0.877;
		estimate.runnerUpTonic = 4;
		estimate.runnerUpMode = KeyMode::Minor;
		estimate.runnerUpScore = 0.689;

		QWidget parent;
		auto window = new DetectSampleKeyWindow(estimate, &parent);
		const QPointer<DetectSampleKeyWindow> windowStays(window);

		QCOMPARE(window->windowTitle(), QString("Detect key"));
		QVERIFY(window->isWindow());
		QCOMPARE(window->windowModality(), Qt::NonModal);
		QCOMPARE(window->parentWidget(), &parent);
		QCOMPARE(window->testAttribute(Qt::WA_DeleteOnClose), false);
		QCOMPARE(dynamic_cast<QDialog*>(window) != nullptr, false);

		window->show();
		QVERIFY(window->isVisible());
		QCOMPARE(window->keyText(), QString("Key: A minor"));
		QCOMPARE(window->scoreText(), QString("Score: 0.877"));
		QCOMPARE(window->runnerUpText(), QString("Runner-up: E minor (0.689)"));

		// Closing hides, keeps the window alive and changes nothing in the song.
		Song* song = Engine::getSong();
		const int tracksBefore = int(song->tracks().size());
		const int tempoBefore = int(song->getTempo());
		QVERIFY(window->close());
		QCOMPARE(int(song->tracks().size()), tracksBefore);
		QCOMPARE(int(song->getTempo()), tempoBefore);
		QVERIFY(!window->isVisible());

		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(windowStays != nullptr, "the window destroyed itself");
		QCOMPARE(windowStays->parentWidget(), &parent);

		// Shown again with the very same answer.
		window->show();
		QVERIFY(window->isVisible());
		QCOMPARE(window->keyText(), QString("Key: A minor"));
		QCOMPARE(window->scoreText(), QString("Score: 0.877"));
		QCOMPARE(window->runnerUpText(), QString("Runner-up: E minor (0.689)"));
		QCOMPARE(window->messageText(), QString());
		QCOMPARE(window->hasKey(), true);

		// And closing a window without an answer is just hiding as well.
		auto noAnswer = new DetectSampleKeyWindow(&parent);
		noAnswer->show();
		QVERIFY(noAnswer->close());
		QVERIFY(!noAnswer->isVisible());
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY(noAnswer != nullptr);
		QCOMPARE(noAnswer->messageText(), QString("No key found."));
	}

	// The menu item: one per call, "Detect key", no icon, present but disabled
	// without a sample file with audio, and only triggering it opens a window.
	void the_menu_item_is_disabled_without_a_sample()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		Song* song = Engine::getSong();
		const QString wav = dir.path() + "/chords.wav";
		SampleClip* fileClip = clipOnFile(song, wav, chordSequence(44100, cMajorChords),
			44100);

		SampleClip* memoryClip = newClip(song);
		memoryClip->setSampleBuffer(
			std::make_shared<const SampleBuffer>(chordSequence(44100, cMajorChords), 44100));

		const QString noAudio = dir.path() + "/no_audio.wav";
		SampleClip* emptyFileClip = clipOnFile(song, noAudio, steadyChord(44100, 8),
			44100);

		QWidget parent;
		const Witnesses before = witnessesOf(fileClip, wav);

		QMenu menu;
		DetectSampleKeyWindow::addDetectKeyAction(&menu, fileClip, &parent);
		QCOMPARE(menu.actions().count(), 1);
		QAction* item = onlyItem(&menu);
		QVERIFY(item != nullptr);
		QCOMPARE(item->text(), QString("Detect key"));
		QCOMPARE(item->icon().isNull(), true);
		QCOMPARE(item->isEnabled(), true);
		// Adding the item alone decodes nothing, analyses nothing and opens
		// nothing.
		QCOMPARE(parent.findChildren<DetectSampleKeyWindow*>().count(), 0);
		witnessesUnchanged(before, witnessesOf(fileClip, wav));

		// Triggering it opens exactly one window per call, a child of the widget
		// the action was given, answering the same both times.
		item->trigger();
		item->trigger();
		const QList<DetectSampleKeyWindow*> windows =
			parent.findChildren<DetectSampleKeyWindow*>();
		QCOMPARE(windows.count(), 2);
		for (DetectSampleKeyWindow* window : windows)
		{
			QCOMPARE(window->parentWidget(), &parent);
			QVERIFY(window->isWindow());
			QCOMPARE(window->windowModality(), Qt::NonModal);
			QVERIFY(window->isVisible());
			QCOMPARE(window->keyText(), QString("Key: C major"));
		}
		QVERIFY(windows.at(0) != windows.at(1));
		witnessesUnchanged(before, witnessesOf(fileClip, wav));

		// Without a sample file with audio the item is still added, only disabled
		// - and a disabled item opens nothing.
		SampleClip* const disabledClips[] = {memoryClip, emptyFileClip, nullptr};
		for (SampleClip* clip : disabledClips)
		{
			QMenu disabledMenu;
			DetectSampleKeyWindow::addDetectKeyAction(&disabledMenu, clip, &parent);
			QCOMPARE(disabledMenu.actions().count(), 1);
			QCOMPARE(onlyItem(&disabledMenu)->text(), QString("Detect key"));
			QCOMPARE(onlyItem(&disabledMenu)->isEnabled(), false);
			onlyItem(&disabledMenu)->trigger();
		}
		QCOMPARE(parent.findChildren<DetectSampleKeyWindow*>().count(), 2);

		// No menu at all is simply left alone.
		DetectSampleKeyWindow::addDetectKeyAction(nullptr, fileClip, &parent);
	}

	// Through the action, on a real chord sequence: the exact answer, at the
	// file's own sample rate, over the whole file, and nothing in the song.
	void the_action_answers_on_a_chord_sequence()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		Song* song = Engine::getSong();
		QWidget parent;

		const struct
		{
			const char* name;
			const std::vector<std::vector<int>>* chords;
			const char* key;
			const char* score;
			const char* runnerUp;
		} fixtures[] = {
			{"cmaj", &cMajorChords, "Key: C major", "Score: 0.911",
				"Runner-up: G major (0.792)"},
			{"amin", &aMinorChords, "Key: A minor", "Score: 0.877",
				"Runner-up: E minor (0.689)"},
		};

		for (const int sampleRate : {22050, 44100, 48000})
		{
			for (const auto& fixture : fixtures)
			{
				const QString path = dir.path()
					+ '/' + fixture.name + '_'
					+ QString::number(sampleRate) + ".wav";
				SampleClip* clip = clipOnFile(song, path,
					chordSequence(sampleRate, *fixture.chords), sampleRate);

				DetectSampleKeyWindow* window =
					DetectSampleKeyWindow::startDetectKey(clip, &parent);
				QVERIFY2(window != nullptr, path.toUtf8().constData());
				qDebug().noquote() << QStringLiteral("%1 (%2 Hz): \"%3\", \"%4\", \"%5\"")
					.arg(path).arg(sampleRate).arg(window->keyText(),
						window->scoreText(), window->runnerUpText());

				// The key and the runner-up do not move with the sample rate at
				// all; only the score does, by a little.
				QCOMPARE(window->keyText(), QString(fixture.key));
				QCOMPARE(window->runnerUpText(), QString(fixture.runnerUp));
				QCOMPARE(window->hasKey(), true);
				QCOMPARE(window->messageText(), QString());
				if (sampleRate == 44100)
				{
					QCOMPARE(window->scoreText(), QString(fixture.score));
				}
				else
				{
					// Compared with what the analysis itself answers for this
					// file whole at its own rate, not with a second number.
					const auto decoded = SampleDecoder::decode(
						PathUtil::toAbsolute(clip->sampleFile()));
					QVERIFY(decoded.has_value());
					const auto analysis = estimateKeyFromAudio(
						decoded->data.data(), f_cnt_t(decoded->data.size()),
						decoded->sampleRate);
					QCOMPARE(analysis.has_value(), true);
					QCOMPARE(decoded->sampleRate, sampleRate);
					QCOMPARE(window->scoreText(),
						shownScore(analysis->key.score));
					QCOMPARE(window->keyText(),
						QStringLiteral("Key: %1").arg(
							keyDisplayName(analysis->key)));
				}
			}
		}

		// The whole decoded file, at the rate the decoder reported: a clip
		// trimmed on screen to the silent stretch at its start still answers the
		// whole file's key, and the trimmed range plays no part.
		const QString cmaj = dir.path() + "/cmaj_44100.wav";
		SampleClip* trimmed = newClip(song);
		trimmed->setSampleFile(cmaj);
		trimmed->setSampleStartFrame(0);
		trimmed->setSamplePlayLength(600); // inside the leading 1.1 s of silence
		QCOMPARE(trimmed->sample().startFrame(), 0);
		QCOMPARE(trimmed->sample().endFrame(), 600);
		QVERIFY(trimmed->sampleLength() != 0);
		DetectSampleKeyWindow* trimmedWindow =
			DetectSampleKeyWindow::startDetectKey(trimmed, &parent);
		QVERIFY(trimmedWindow != nullptr);
		qDebug().noquote() << QStringLiteral("trimmed to the silent start: \"%1\"")
			.arg(trimmedWindow->keyText());
		QCOMPARE(trimmedWindow->keyText(), QString("Key: C major"));

		// The length floor of the analysis, readable on both sides at either
		// rate: 8191 frames at 44100 Hz answer nothing, 8192 and 8193 answer a
		// key, and 4095 / 4096 at 22050 Hz do the same.
		for (const int sampleRate : {44100, 22050})
		{
			const int floorFrames = sampleRate == 44100 ? 8192 : 4096;
			for (const int frames : {floorFrames - 1, floorFrames, floorFrames + 1})
			{
				const QString path = dir.path() + "/floor_"
					+ QString::number(sampleRate) + '_'
					+ QString::number(frames) + ".wav";
				SampleClip* clip = clipOnFile(song, path,
					steadyChord(sampleRate, frames), sampleRate);
				DetectSampleKeyWindow* window =
					DetectSampleKeyWindow::startDetectKey(clip, &parent);
				QVERIFY2(window != nullptr, path.toUtf8().constData());
				qDebug().noquote() << QStringLiteral("%1 (%2 Hz): \"%3\", \"%4\"")
					.arg(path).arg(sampleRate).arg(window->keyText(),
						window->messageText());
				if (frames < floorFrames)
				{
					QCOMPARE(window->messageText(), QString("No key found."));
					QCOMPARE(window->keyText(), QString());
					QCOMPARE(window->hasKey(), false);
				}
				else
				{
					QCOMPARE(window->messageText(), QString());
					QVERIFY(!window->keyText().isEmpty());
					QCOMPARE(window->hasKey(), true);
				}
			}
		}

		// Asking the same clip twice answers the same and changes nothing in the
		// song - not the tracks, the tempo, the mixer or the modified flag, not
		// the clip's own sample, and not one byte of the file on disk.
		SampleClip* asked = clipOnFile(song, dir.path() + "/asked.wav",
			chordSequence(44100, aMinorChords), 44100);
		const Witnesses before = witnessesOf(asked, dir.path() + "/asked.wav");
		DetectSampleKeyWindow* first =
			DetectSampleKeyWindow::startDetectKey(asked, &parent);
		DetectSampleKeyWindow* second =
			DetectSampleKeyWindow::startDetectKey(asked, &parent);
		QVERIFY(first != nullptr && second != nullptr);
		QVERIFY(first != second);
		QCOMPARE(first->keyText(), second->keyText());
		QCOMPARE(first->scoreText(), second->scoreText());
		QCOMPARE(first->runnerUpText(), second->runnerUpText());
		QCOMPARE(first->keyText(), QString("Key: A minor"));
		witnessesUnchanged(before, witnessesOf(asked, dir.path() + "/asked.wav"));
	}
};

QTEST_MAIN(DetectSampleKeyWindowTest)

#include "DetectSampleKeyWindowTest.moc"
