/*
 * DetectTempoWindowTest.cpp - unit tests for the "Detect tempo" item of a
 *                             sample clip's context menu, the window that
 *                             answers the tempo of its file, and the one
 *                             button that makes it the project tempo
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
#include <vector>

#include <QAction>
#include <QByteArray>
#include <QCoreApplication>
#include <QEvent>
#include <QFile>
#include <QIcon>
#include <QLabel>
#include <QLayout>
#include <QList>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QString>
#include <QTemporaryDir>
#include <QWidget>

#include "DetectTempoWindow.h"

#include "Engine.h"
#include "Mixer.h"
#include "PathUtil.h"
#include "ProjectJournal.h"
#include "Sample.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleDecoder.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace {

/* ---------------- fixtures: hand-written 16-bit stereo PCM WAVs ------------ */

constexpr int rate44 = 44100;
constexpr int rate48 = 48000;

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

//! `seconds` of exact silence.
std::vector<SampleFrame> silence(double seconds, int sampleRate = rate44)
{
	return std::vector<SampleFrame>(std::size_t(framesOf(seconds, sampleRate)));
}

//! A click track: one click of `amplitude` every 60/`bpm` seconds, the first one
//! at the very start, `seconds` long in total - the shape estimateTempo()'s own
//! tests use.
std::vector<SampleFrame> clicks(double bpm, double seconds, double amplitude,
	int sampleRate = rate44)
{
	std::vector<SampleFrame> buffer = silence(seconds, sampleRate);
	const double secondsPerBeat = 60.0 / bpm;
	for (long long beat = 0;; ++beat)
	{
		const auto start = std::size_t(std::llround(
			double(beat) * secondsPerBeat * sampleRate));
		if (start >= buffer.size())
		{
			break;
		}
		buffer[start] += SampleFrame(sample_t(amplitude));
	}
	return buffer;
}

std::vector<SampleFrame> followedBy(const std::vector<SampleFrame>& first,
	const std::vector<SampleFrame>& second)
{
	std::vector<SampleFrame> all = first;
	all.insert(all.end(), second.begin(), second.end());
	return all;
}

//! Writes plain text over `path` - the "file that became garbage" fixture.
bool writeFileText(const QString& path, const QString& text)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
	{
		return false;
	}
	file.write(text.toUtf8());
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

/* ------------------------------- the song side ---------------------------- */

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

//! Everything a tempo change is not allowed to touch. Deliberately *not*
//! clip->length(), which follows the tempo by design.
struct Witnesses
{
	QString sampleFile;
	std::size_t sampleSize;
	int sampleRate;
	int startFrame;
	int endFrame;
	int tracks;
	int mixerChannels;
	QByteArray fileBytes;
};

Witnesses witnessesOf(SampleClip* clip, const QString& wavPath)
{
	return Witnesses{
		clip->sampleFile(),
		clip->sample().sampleSize(),
		clip->sample().sampleRate(),
		clip->sample().startFrame(),
		clip->sample().endFrame(),
		int(Engine::getSong()->tracks().size()),
		int(Engine::mixer()->numChannels()),
		readFile(wavPath)
	};
}

/* --------------------------------- widgets -------------------------------- */

//! The four widgets of the window, in layout order: tempo, confidence, message,
//! button - and nothing else, in either case.
void checkWindowContents(DetectTempoWindow* window)
{
	QVERIFY(window->layout() != nullptr);
	window->layout()->activate();
	QCOMPARE(window->layout()->count(), 4);
	// No widget outside the layout, and no fifth one inside it.
	QCOMPARE(window->findChildren<QLabel*>().count(), 3);
	QCOMPARE(window->findChildren<QPushButton*>().count(), 1);
	QCOMPARE(window->findChildren<QWidget*>().count(), 4);

	const QWidget* widgets[4] = {nullptr, nullptr, nullptr, nullptr};
	for (int i = 0; i < window->layout()->count(); ++i)
	{
		QWidget* widget = window->layout()->itemAt(i)->widget();
		QVERIFY2(widget != nullptr, "a layout item is not a widget");
		QCOMPARE(widget->parentWidget(), static_cast<QWidget*>(window));
		QVERIFY2(widget->isVisible(), "a widget of the window is hidden");
		widgets[i] = widget;
	}

	QVERIFY(dynamic_cast<QPushButton*>(window->layout()->itemAt(3)->widget())
		!= nullptr);
	const auto* tempo = qobject_cast<const QLabel*>(widgets[0]);
	const auto* confidence = qobject_cast<const QLabel*>(widgets[1]);
	const auto* message = qobject_cast<const QLabel*>(widgets[2]);
	QVERIFY(tempo != nullptr);
	QVERIFY(confidence != nullptr);
	QVERIFY(message != nullptr);

	// What the getters answer is what these visible labels say.
	QCOMPARE(tempo->text(), window->tempoText());
	QCOMPARE(confidence->text(), window->confidenceText());
	QCOMPARE(message->text(), window->messageText());
	// ... and in the order tempo, confidence, message.
	QVERIFY(tempo->pos().y() < confidence->pos().y());
	QVERIFY(confidence->pos().y() < message->pos().y());
}

//! The window's one button, or null if there is not exactly one.
QPushButton* onlyButton(DetectTempoWindow* window)
{
	const QList<QPushButton*> buttons = window->findChildren<QPushButton*>();
	return buttons.count() == 1 ? buttons.first() : nullptr;
}

//! `menu`'s one action, or null if it does not have exactly one.
QAction* onlyItem(QMenu* menu)
{
	return menu->actions().count() == 1 ? menu->actions().first() : nullptr;
}

} // namespace


class DetectTempoWindowTest : public QObject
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


	// Which clip can be measured: a file with audio in it, and nothing else - a
	// clip with sample data in memory only, a clip whose file holds no audio and
	// no clip at all all fail all three gates and get no window at all.
	void can_detect_tempo_needs_a_file_with_audio()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString audioFile = dir.path() + "/clicks.wav";
		const QString almostNothing = dir.path() + "/almost_nothing.wav";
		QVERIFY(writeWav(audioFile, clicks(120.0, 6.0, 0.8), rate44));
		QVERIFY(writeWav(almostNothing, silence(8.0 / rate44), rate44));

		Song* song = Engine::getSong();

		// The one clip that can be measured.
		SampleClip* fileClip = newClip(song);
		fileClip->setSampleFile(audioFile);
		QCOMPARE(PathUtil::toAbsolute(fileClip->sampleFile()),
			PathUtil::toAbsolute(audioFile));
		QVERIFY(!fileClip->sampleFile().isEmpty());
		QVERIFY(fileClip->sampleLength() != 0);
		QCOMPARE(DetectTempoWindow::canDetectTempo(fileClip), true);

		// Audio in memory only: no file for the decoder to read.
		SampleClip* memoryClip = newClip(song);
		std::vector<SampleFrame> frames;
		for (int i = 0; i < 44100; ++i)
		{
			frames.emplace_back(SampleFrame(sample_t(std::sin(double(i) * 0.1))));
		}
		memoryClip->setSampleBuffer(
			std::make_shared<const SampleBuffer>(std::move(frames), rate44));
		QCOMPARE(memoryClip->sampleFile(), QString());
		QVERIFY2(memoryClip->sampleLength() != 0, qPrintable(QStringLiteral(
			"sampleLength() of a 44100 frame buffer is %1")
			.arg(memoryClip->sampleLength().getTicks())));
		QCOMPARE(DetectTempoWindow::canDetectTempo(memoryClip), false);

		// A file, but no audio in it.
		SampleClip* emptyFileClip = newClip(song);
		emptyFileClip->setSampleFile(almostNothing);
		QVERIFY(!emptyFileClip->sampleFile().isEmpty());
		QVERIFY2(emptyFileClip->sampleLength() == 0, qPrintable(QStringLiteral(
			"sampleLength() of an 8 frame WAV is %1")
			.arg(emptyFileClip->sampleLength().getTicks())));
		QCOMPARE(DetectTempoWindow::canDetectTempo(emptyFileClip), false);

		// A clip that is not there at all.
		QCOMPARE(DetectTempoWindow::canDetectTempo(nullptr), false);

		// Every clip that fails the gate gets neither a window nor a decode.
		QWidget parent;
		QCOMPARE(DetectTempoWindow::startDetectTempo(memoryClip, &parent), nullptr);
		QCOMPARE(DetectTempoWindow::startDetectTempo(emptyFileClip, &parent),
			nullptr);
		QCOMPARE(DetectTempoWindow::startDetectTempo(nullptr, &parent), nullptr);
		QCOMPARE(parent.findChildren<DetectTempoWindow*>().count(), 0);

		// The gate is only the three above: a clip that cannot yield an estimate
		// at all - one second of clicks - still gets an enabled item.
		const QString tooShort = dir.path() + "/too_short.wav";
		QVERIFY(writeWav(tooShort, clicks(150.0, 1.0, 0.8), rate44));
		SampleClip* shortClip = newClip(song);
		shortClip->setSampleFile(tooShort);
		QCOMPARE(DetectTempoWindow::canDetectTempo(shortClip), true);
	}

	// The window of an answer: the tempo and the confidence as they are shown,
	// the message only below a raw confidence of 0.5, and the tempo of every
	// case - the clamped ones included - through projectTempoFor().
	void window_shows_tempo_and_confidence()
	{
		QWidget parent;
		auto window = new DetectTempoWindow(123.4, 0.875, &parent);
		window->show();

		QCOMPARE(window->tempoText(), QString("Tempo: 123 BPM"));
		QCOMPARE(window->confidenceText(), QString("Confidence: 88%"));
		QCOMPARE(window->messageText(), QString());
		QCOMPARE(window->hasResult(), true);
		QVERIFY(onlyButton(window)->isEnabled());
		QCOMPARE(onlyButton(window)->text(), QString("Set project tempo"));
		checkWindowContents(window);

		// A whole-number percentage, and no space before the sign.
		DetectTempoWindow rounded(120.048, 0.953262, &parent);
		QCOMPARE(rounded.tempoText(), QString("Tempo: 120 BPM"));
		QCOMPARE(rounded.confidenceText(), QString("Confidence: 95%"));
		QCOMPARE(DetectTempoWindow(120.048, 0.0, &parent).confidenceText(),
			QString("Confidence: 0%"));
		QCOMPARE(DetectTempoWindow(120.048, 1.0, &parent).confidenceText(),
			QString("Confidence: 100%"));

		// The message comes from the raw confidence, not from the shown
		// percentage: 0.4951 still reads 50% and is already "not sure", 0.5 is
		// sure, and everything else about the window stays the same.
		DetectTempoWindow unsure(120.048, 0.4951, &parent);
		QCOMPARE(unsure.confidenceText(), QString("Confidence: 50%"));
		QCOMPARE(unsure.messageText(),
			QString("Not sure: this tempo may be wrong."));
		QCOMPARE(unsure.tempoText(), QString("Tempo: 120 BPM"));
		QVERIFY(unsure.hasResult());
		DetectTempoWindow sure(120.048, 0.5, &parent);
		QCOMPARE(sure.messageText(), QString());
		QCOMPARE(DetectTempoWindow(123.4, 0.4999, &parent).messageText(),
			QString("Not sure: this tempo may be wrong."));

		// The BPM line goes through the tempo rule, so an out-of-range
		// measurement never shows its raw number.
		QCOMPARE(DetectTempoWindow(9.4, 0.9, &parent).tempoText(),
			QString("Tempo: 10 BPM"));
		QCOMPARE(DetectTempoWindow(999.6, 0.9, &parent).tempoText(),
			QString("Tempo: 999 BPM"));

		// The tempo rule itself: qRound (a half away from zero), the song's own
		// bounds, and only then a bpm_t.
		QCOMPARE(DetectTempoWindow::projectTempoFor(119.4), bpm_t(119));
		QCOMPARE(DetectTempoWindow::projectTempoFor(119.5), bpm_t(120));
		QCOMPARE(DetectTempoWindow::projectTempoFor(119.6), bpm_t(120));
		QCOMPARE(DetectTempoWindow::projectTempoFor(120.5), bpm_t(121));
		QCOMPARE(DetectTempoWindow::projectTempoFor(9.4), bpm_t(10));
		QCOMPARE(DetectTempoWindow::projectTempoFor(10.0), bpm_t(10));
		QCOMPARE(DetectTempoWindow::projectTempoFor(999.0), bpm_t(999));
		QCOMPARE(DetectTempoWindow::projectTempoFor(999.4), bpm_t(999));
		QCOMPARE(DetectTempoWindow::projectTempoFor(999.6), bpm_t(999));
		// A negative measurement is clamped up to MinTempo, not converted into a
		// huge bpm_t that then clamps to MaxTempo.
		QCOMPARE(DetectTempoWindow::projectTempoFor(-20.0), bpm_t(10));
		QCOMPARE(DetectTempoWindow::projectTempoFor(-20.0) == MaxTempo, false);
		qDebug().noquote() << QStringLiteral("projectTempoFor(-20.0) = %1")
			.arg(int(DetectTempoWindow::projectTempoFor(-20.0)));
	}

	// Without an answer there is one message and nothing else, the same for a
	// file that is too short, for silence and for a file that cannot be decoded,
	// and the button cannot do anything.
	void no_tempo_shows_one_message_and_a_dead_button()
	{
		Song* song = Engine::getSong();
		const int tempoBefore = int(song->getTempo());
		const int tracksBefore = int(song->tracks().size());

		QWidget parent;
		auto window = new DetectTempoWindow(&parent);
		window->show();
		QCOMPARE(window->messageText(), QString("No tempo found."));
		QCOMPARE(window->tempoText(), QString());
		QCOMPARE(window->confidenceText(), QString());
		QCOMPARE(window->hasResult(), false);
		QVERIFY(!onlyButton(window)->isEnabled());
		checkWindowContents(window);

		window->applyTempo();
		QCOMPARE(int(song->getTempo()), tempoBefore);
		QCOMPARE(int(song->tracks().size()), tracksBefore);

		// End to end: the shortest audio that can still be measured at all is
		// 88320 frames at 44100 Hz, and one frame less answers nothing.
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const struct
		{
			const char* name;
			std::vector<SampleFrame> audio;
			const char* tempo;
			const char* confidence;
		} cases[] = {
			{"one_second.wav", clicks(150.0, 1.0, 0.8), nullptr, nullptr},
			{"88319_frames.wav", clicks(150.0, 88319.0 / rate44, 0.8),
				nullptr, nullptr},
			{"88320_frames.wav", clicks(150.0, 88320.0 / rate44, 0.8),
				"Tempo: 150 BPM", "Confidence: 99%"},
			{"six_seconds_of_silence.wav", silence(6.0), nullptr, nullptr},
		};

		for (const auto& testCase : cases)
		{
			const QString path = dir.path() + '/' + testCase.name;
			QVERIFY2(writeWav(path, testCase.audio, rate44), path.toUtf8().constData());
			SampleClip* clip = newClip(song);
			clip->setSampleFile(path);

			DetectTempoWindow* answer = DetectTempoWindow::startDetectTempo(clip, &parent);
			QVERIFY2(answer != nullptr, path.toUtf8().constData());
			if (testCase.tempo == nullptr)
			{
				QCOMPARE(answer->messageText(), QString("No tempo found."));
				QCOMPARE(answer->tempoText(), QString());
				QCOMPARE(answer->confidenceText(), QString());
				QCOMPARE(answer->hasResult(), false);
				QVERIFY(!onlyButton(answer)->isEnabled());
				onlyButton(answer)->click();
				QCOMPARE(answer->hasResult(), false);
				qDebug().noquote() << QStringLiteral("%1: \"%2\"")
					.arg(path, answer->messageText());
			}
			else
			{
				QCOMPARE(answer->tempoText(), QString(testCase.tempo));
				QCOMPARE(answer->confidenceText(), QString(testCase.confidence));
				QCOMPARE(answer->hasResult(), true);
				qDebug().noquote() << QStringLiteral("%1: \"%2\", \"%3\"")
					.arg(path, answer->tempoText(), answer->confidenceText());
			}
			QCOMPARE(int(song->getTempo()), tempoBefore);
		}

		// A file that cannot be decoded at all: real audio the clip was given,
		// garbage written over it afterwards. The gate still lets the clip
		// through, and the answer is the very same one line.
		const QString broken = dir.path() + "/broken.wav";
		QVERIFY(writeWav(broken, clicks(120.0, 6.0, 0.8), rate44));
		SampleClip* brokenClip = newClip(song);
		brokenClip->setSampleFile(broken);
		QVERIFY(!brokenClip->sampleFile().isEmpty());
		QVERIFY(brokenClip->sampleLength() != 0);
		QVERIFY(writeFileText(broken, "this is not audio at all"));
		QCOMPARE(SampleDecoder::decode(PathUtil::toAbsolute(brokenClip->sampleFile()))
			.has_value(), false);

		DetectTempoWindow* undecodable = DetectTempoWindow::startDetectTempo(
			brokenClip, &parent);
		QVERIFY(undecodable != nullptr);
		QCOMPARE(undecodable->messageText(), QString("No tempo found."));
		QCOMPARE(undecodable->tempoText(), QString());
		QCOMPARE(undecodable->hasResult(), false);
		onlyButton(undecodable)->click();
		QCOMPARE(int(song->getTempo()), tempoBefore);
	}

	// A real clip end to end: the answer, the button, the one journalled step and
	// the fact that nothing but the song's tempo changed.
	void set_project_tempo_changes_only_the_tempo_once()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString wav = dir.path() + "/clicks120.wav";
		QVERIFY(writeWav(wav, clicks(120.0, 6.0, 0.8), rate44));

		Song* song = Engine::getSong();
		SampleClip* clip = newClip(song);
		clip->setSampleFile(wav);
		QVERIFY(clip->sampleLength() != 0);
		const Witnesses before = witnessesOf(clip, wav);
		qDebug().noquote() << QStringLiteral("clip file \"%1\", sampleLength %2 ticks")
			.arg(clip->sampleFile()).arg(clip->sampleLength().getTicks());

		// The journal probe of step 6: two steps of our own before the window
		// exists, so that the press has to leave exactly one in between.
		song->tempoModel().setValue(140);
		song->tempoModel().setValue(150);
		QCOMPARE(int(song->getTempo()), 150);

		QWidget parent;
		DetectTempoWindow* window = DetectTempoWindow::startDetectTempo(clip, &parent);
		QVERIFY(window != nullptr);
		QCOMPARE(window->tempoText(), QString("Tempo: 120 BPM"));
		// 93% is what this fixture (single-sample impulses, amplitude 0.8)
		// measures; the printed figure is the evidence, the tempo is the point.
		QCOMPARE(window->confidenceText(), QString("Confidence: 93%"));
		qDebug().noquote() << QStringLiteral("6 s of 120 BPM clicks: %1 / %2")
			.arg(window->tempoText(), window->confidenceText());
		QCOMPARE(window->messageText(), QString());
		QCOMPARE(window->hasResult(), true);
		QVERIFY(window->isVisible());
		checkWindowContents(window);

		onlyButton(window)->click();
		QCOMPARE(int(song->getTempo()), 120);
		QVERIFY(!window->isVisible());

		// Exactly one journalled step: one undo takes the tempo of before back,
		// the second one the one before that.
		Engine::projectJournal()->undo();
		QCOMPARE(int(song->getTempo()), 150);
		Engine::projectJournal()->undo();
		QCOMPARE(int(song->getTempo()), 140);

		// A second press leaves the tempo alone, even when it moved in between.
		window->show();
		QVERIFY(window->isVisible());
		QCOMPARE(window->tempoText(), QString("Tempo: 120 BPM"));
		song->tempoModel().setValue(175);
		onlyButton(window)->click();
		QCOMPARE(int(song->getTempo()), 175);

		// And nothing else changed at all - the clip's own length among the
		// things that are expected to differ, so it is not a witness here.
		const Witnesses after = witnessesOf(clip, wav);
		QCOMPARE(after.sampleFile, before.sampleFile);
		QCOMPARE(after.sampleSize, before.sampleSize);
		QCOMPARE(after.sampleRate, before.sampleRate);
		QCOMPARE(after.startFrame, before.startFrame);
		QCOMPARE(after.endFrame, before.endFrame);
		QCOMPARE(after.tracks, before.tracks);
		QCOMPARE(after.mixerChannels, before.mixerChannels);
		QCOMPARE(after.fileBytes, before.fileBytes);
		QCOMPARE(after.fileBytes.size(), int(6 * rate44 * 4 + 44));

		// Two windows pressed once each are two steps.
		song->tempoModel().setValue(150);
		DetectTempoWindow* first = DetectTempoWindow::startDetectTempo(clip, &parent);
		DetectTempoWindow* second = DetectTempoWindow::startDetectTempo(clip, &parent);
		QVERIFY(first != nullptr && second != nullptr);
		QCOMPARE(first->tempoText(), second->tempoText());
		onlyButton(first)->click();
		QCOMPARE(int(song->getTempo()), 120);
		onlyButton(second)->click();
		QCOMPARE(int(song->getTempo()), 120);
		Engine::projectJournal()->undo();
		QCOMPARE(int(song->getTempo()), 150);
		song->tempoModel().setValue(140);
	}

	// The window is a window: non-modal, titled, parented, and closing it only
	// hides it - it stays alive, keeps its answer and can still be applied once.
	void closing_hides_the_window_and_keeps_it_alive()
	{
		Song* song = Engine::getSong();
		QWidget parent;
		auto window = new DetectTempoWindow(120.048, 0.953262, &parent);
		const QPointer<DetectTempoWindow> windowStays(window);

		QCOMPARE(window->windowTitle(), QString("Detect tempo"));
		QVERIFY(window->isWindow());
		QCOMPARE(window->windowModality(), Qt::NonModal);
		QCOMPARE(window->parentWidget(), &parent);
		QCOMPARE(window->testAttribute(Qt::WA_DeleteOnClose), false);

		window->show();
		QVERIFY(window->isVisible());
		QCOMPARE(window->tempoText(), QString("Tempo: 120 BPM"));
		QCOMPARE(window->confidenceText(), QString("Confidence: 95%"));

		// Showing and closing change no tempo by themselves.
		const int tempoBefore = int(song->getTempo());
		QVERIFY(window->close());
		QCOMPARE(int(song->getTempo()), tempoBefore);
		QVERIFY(!window->isVisible());

		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(windowStays != nullptr, "the window destroyed itself");
		QCOMPARE(windowStays->parentWidget(), &parent);

		// Shown again with the very same answer, and still applicable - once.
		window->show();
		QVERIFY(window->isVisible());
		QCOMPARE(window->tempoText(), QString("Tempo: 120 BPM"));
		QCOMPARE(window->confidenceText(), QString("Confidence: 95%"));
		QCOMPARE(window->messageText(), QString());
		QCOMPARE(window->hasResult(), true);

		song->tempoModel().setValue(150);
		onlyButton(windowStays)->click();
		QCOMPARE(int(song->getTempo()), 120);
		windowStays->show();
		onlyButton(windowStays)->click();
		QCOMPARE(int(song->getTempo()), 120);

		// Closing an applied window, and closing one that has no answer, are
		// both just hiding.
		QVERIFY(windowStays->close());
		QVERIFY(!windowStays->isVisible());
		auto noAnswer = new DetectTempoWindow(&parent);
		noAnswer->show();
		QVERIFY(noAnswer->close());
		QVERIFY(!noAnswer->isVisible());
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY(noAnswer != nullptr);
	}

	// The menu item: one per call, "Detect tempo", enabled only for a clip with a
	// file that carries audio, and only triggering it opens a window.
	void the_menu_item_is_disabled_without_a_sample_file()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString wav = dir.path() + "/clicks120.wav";
		QVERIFY(writeWav(wav, clicks(120.0, 6.0, 0.8), rate44));

		Song* song = Engine::getSong();
		SampleClip* fileClip = newClip(song);
		fileClip->setSampleFile(wav);

		SampleClip* memoryClip = newClip(song);
		std::vector<SampleFrame> frames;
		for (int i = 0; i < 44100; ++i)
		{
			frames.emplace_back(SampleFrame(sample_t(std::sin(double(i) * 0.1))));
		}
		memoryClip->setSampleBuffer(
			std::make_shared<const SampleBuffer>(std::move(frames), rate44));

		QWidget parent;
		const int tempoBefore = int(song->getTempo());

		QMenu menu;
		DetectTempoWindow::addDetectTempoAction(&menu, fileClip, &parent);
		QCOMPARE(menu.actions().count(), 1);
		QAction* item = onlyItem(&menu);
		QVERIFY(item != nullptr);
		QCOMPARE(item->text(), QString("Detect tempo"));
		QCOMPARE(item->icon().isNull(), true);
		QCOMPARE(item->isEnabled(), true);
		// Adding the item alone does nothing at all.
		QCOMPARE(parent.findChildren<DetectTempoWindow*>().count(), 0);
		QCOMPARE(int(song->getTempo()), tempoBefore);

		// Triggering it opens exactly one window per trigger, a child of the
		// widget the action was given, and it answers the same both times.
		item->trigger();
		item->trigger();
		const QList<DetectTempoWindow*> windows = parent.findChildren<DetectTempoWindow*>();
		QCOMPARE(windows.count(), 2);
		for (DetectTempoWindow* window : windows)
		{
			QCOMPARE(window->parentWidget(), &parent);
			QVERIFY(window->isVisible());
			QCOMPARE(window->tempoText(), QString("Tempo: 120 BPM"));
			QCOMPARE(window->confidenceText(), QString("Confidence: 93%"));
		}
		QVERIFY(windows.at(0) != windows.at(1));
		QCOMPARE(int(song->getTempo()), tempoBefore);

		// A memory-only clip: the item is added, disabled, and a disabled item
		// opens nothing.
		QMenu memoryMenu;
		DetectTempoWindow::addDetectTempoAction(&memoryMenu, memoryClip, &parent);
		QCOMPARE(memoryMenu.actions().count(), 1);
		QCOMPARE(onlyItem(&memoryMenu)->text(), QString("Detect tempo"));
		QCOMPARE(onlyItem(&memoryMenu)->isEnabled(), false);
		onlyItem(&memoryMenu)->trigger();
		QCOMPARE(parent.findChildren<DetectTempoWindow*>().count(), 2);

		QMenu nullClipMenu;
		DetectTempoWindow::addDetectTempoAction(&nullClipMenu, nullptr, &parent);
		QCOMPARE(nullClipMenu.actions().count(), 1);
		QCOMPARE(onlyItem(&nullClipMenu)->isEnabled(), false);

		// No menu at all is simply left alone.
		DetectTempoWindow::addDetectTempoAction(nullptr, fileClip, &parent);
	}

	// Only the first 30 seconds of the file, at the file's own sample rate, are
	// measured - and the clip's trimmed range never enters.
	void only_the_first_30_seconds_of_the_file_are_measured()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		Song* song = Engine::getSong();
		QWidget parent;

		struct Case
		{
			QString name;
			std::vector<SampleFrame> audio;
			int sampleRate;
			QString tempo;
			QString confidence;
		};
		const QList<Case> cases = {
			// 30 s of 150 BPM then 10 s of 90 BPM: the 30 s cap answers 150,
			// measuring the whole file would answer 90.
			{"mixed40.wav", followedBy(clicks(150.0, 30.0, 0.5),
				clicks(90.0, 10.0, 1.0)), rate44, "Tempo: 150 BPM", QString()},
			// Audio that starts at the mark is out: 30 s of silence then clicks.
			{"silence30.wav", followedBy(silence(30.0), clicks(150.0, 5.0, 0.8)),
				rate44, QString(), QString()},
			// One second before the mark is in: 29 s of silence then clicks.
			{"silence29.wav", followedBy(silence(29.0), clicks(150.0, 6.0, 0.8)),
				rate44, "Tempo: 150 BPM", "Confidence: 82%"},
			// The cap is seconds, not 30 x 44100 frames: at 48000 Hz the window
			// is 1440000 frames wide.
			{"silence29_48k.wav", followedBy(silence(29.0, rate48),
				clicks(150.0, 6.0, 0.8, rate48)), rate48, "Tempo: 150 BPM",
				QString()},
			// And the estimator gets that same rate, not 44100.
			{"clicks150_48k.wav", clicks(150.0, 6.0, 0.8, rate48), rate48,
				"Tempo: 150 BPM", "Confidence: 97%"},
		};

		for (const Case& testCase : cases)
		{
			const QString path = dir.path() + '/' + testCase.name;
			QVERIFY2(writeWav(path, testCase.audio, testCase.sampleRate),
				path.toUtf8().constData());
			SampleClip* clip = newClip(song);
			clip->setSampleFile(path);

			DetectTempoWindow* window = DetectTempoWindow::startDetectTempo(clip,
				&parent);
			QVERIFY2(window != nullptr, path.toUtf8().constData());
			qDebug().noquote() << QStringLiteral("%1 (%2 Hz): \"%3\", \"%4\", \"%5\"")
				.arg(path).arg(testCase.sampleRate).arg(window->tempoText(),
					window->confidenceText(), window->messageText());
			if (testCase.tempo.isEmpty())
			{
				QCOMPARE(window->messageText(), QString("No tempo found."));
				QCOMPARE(window->hasResult(), false);
			}
			else
			{
				QCOMPARE(window->tempoText(), testCase.tempo);
				if (!testCase.confidence.isEmpty())
				{
					QCOMPARE(window->confidenceText(), testCase.confidence);
				}
			}
		}

		// The trimmed range of the clip plays no part: the same mixed file,
		// trimmed to its 90 BPM tail, still answers the first 30 seconds.
		const QString mixed = dir.path() + "/mixed40.wav";
		SampleClip* trimmed = newClip(song);
		trimmed->setSampleFile(mixed);
		trimmed->setSampleStartFrame(30 * rate44);
		trimmed->setSamplePlayLength(40 * rate44);
		QCOMPARE(trimmed->sample().startFrame(), 30 * rate44);
		DetectTempoWindow* window = DetectTempoWindow::startDetectTempo(trimmed,
			&parent);
		QVERIFY(window != nullptr);
		qDebug().noquote() << QStringLiteral("trimmed to the 90 BPM tail: \"%1\", \"%2\"")
			.arg(window->tempoText(), window->confidenceText());
		QCOMPARE(window->tempoText(), QString("Tempo: 150 BPM"));
	}
};

QTEST_MAIN(DetectTempoWindowTest)

#include "DetectTempoWindowTest.moc"
