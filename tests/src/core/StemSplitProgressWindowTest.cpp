/*
 * StemSplitProgressWindowTest.cpp - unit tests for the "Split stems" menu item
 *                                   and the non-modal progress window of a
 *                                   stem-splitting job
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
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include <QtTest>

#include <limits>
#include <vector>

#include <QByteArray>
#include <QCoreApplication>
#include <QEvent>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector>
#include <QWidget>

#include "Engine.h"
#include "PathUtil.h"
#include "ProjectJournal.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleFrame.h"
#include "SampleTrack.h"
#include "Song.h"
#include "StemSplitJob.h"
#include "StemSplitProgressWindow.h"
#include "TimePos.h"
#include "Track.h"

namespace {

bool writeFile(const QString& path, const QByteArray& content)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly))
	{
		return false;
	}
	file.write(content);
	return true;
}

//! Writes a tiny 16-bit PCM mono WAV (44100 Hz, `frames` frames) - decodable by
//! LMMS's sample loader, content does not matter.
bool writeWav(const QString& path, int frames)
{
	QByteArray out;
	auto append16 = [&out](quint16 v) {
		out.append(char(v & 0xff));
		out.append(char((v >> 8) & 0xff));
	};
	auto append32 = [&out](quint32 v) {
		out.append(char(v & 0xff));
		out.append(char((v >> 8) & 0xff));
		out.append(char((v >> 16) & 0xff));
		out.append(char((v >> 24) & 0xff));
	};

	const quint32 sampleRate = 44100;
	const quint32 dataSize = quint32(frames) * 2;

	out.append("RIFF", 4);
	append32(36 + dataSize);
	out.append("WAVE", 4);
	out.append("fmt ", 4);
	append32(16); // fmt chunk size
	append16(1); // PCM
	append16(1); // mono
	append32(sampleRate);
	append32(sampleRate * 2); // byte rate
	append16(2); // block align
	append16(16); // bits per sample
	out.append("data", 4);
	append32(dataSize);
	for (int i = 0; i < frames; ++i)
	{
		append16(quint16(1000 + (i * 7) % 1500));
	}

	return writeFile(path, out);
}

//! A sample track with one clip of its own, on a track that is not shared, so
//! that what one clip does to its length cannot reach another one.
lmms::SampleClip* newClip(lmms::Song* song)
{
	auto track = static_cast<lmms::SampleTrack*>(
		lmms::Track::create(lmms::Track::Type::Sample, song));
	Q_CHECK_PTR(track);
	auto clip = static_cast<lmms::SampleClip*>(track->createClip(lmms::TimePos(0)));
	Q_CHECK_PTR(clip);
	return clip;
}

//! How many clips of the whole song are muted right now, out of how many in
//! total.
int mutedClipCount(lmms::Song* song, int* totalOut = nullptr)
{
	int muted = 0;
	int total = 0;
	for (lmms::Track* track : song->tracks())
	{
		for (lmms::Clip* clip : track->getClips())
		{
			++total;
			if (clip->isMuted())
			{
				++muted;
			}
		}
	}
	if (totalOut != nullptr)
	{
		*totalOut = total;
	}
	return muted;
}

//! The menu item `addSplitStemsAction()` added, or null if it is not there.
QAction* splitStemsItem(QMenu* menu)
{
	const QList<QAction*> actions = menu->actions();
	for (QAction* action : actions)
	{
		if (action->text() == QLatin1String("Split stems"))
		{
			return action;
		}
	}
	return nullptr;
}

} // namespace

class StemSplitProgressWindowTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		using namespace lmms;
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		using namespace lmms;
		Engine::destroy();
	}

	// A clip can be split only if it has a sample file and that file carries
	// audio: an empty clip, a clip with sample data only in memory and a clip
	// whose file holds a handful of frames (sampleLength() 0) cannot, and
	// neither can no clip at all. The menu item is added in every case and is
	// enabled exactly for the clip that can.
	void can_split_stems_only_for_clips_with_a_file_sample()
	{
		using namespace lmms;
		using namespace lmms::gui;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString audioFile = dir.path() + "/clip.wav";
		const QString framesFile = dir.path() + "/almost_nothing.wav";
		QVERIFY(writeWav(audioFile, 8820));
		QVERIFY(writeWav(framesFile, 8)); // a WAV with a handful of frames

		Song* song = Engine::getSong();

		// The one clip that can be split: a file, and audio in it.
		SampleClip* fileClip = newClip(song);
		fileClip->setSampleFile(audioFile);
		QCOMPARE(PathUtil::toAbsolute(fileClip->sampleFile()),
			PathUtil::toAbsolute(audioFile));
		QVERIFY(fileClip->sampleLength() != 0);
		QCOMPARE(StemSplitProgressWindow::canSplitStems(fileClip), true);

		// Nothing in it at all.
		SampleClip* emptyClip = newClip(song);
		QCOMPARE(emptyClip->sampleFile(), QString());
		QCOMPARE(StemSplitProgressWindow::canSplitStems(emptyClip), false);

		// Sample data in memory only: no file for the sidecar to read.
		SampleClip* memoryClip = newClip(song);
		std::vector<SampleFrame> frames;
		for (int i = 0; i < 8820; ++i)
		{
			frames.emplace_back(SampleFrame(float(i % 100) / 100.0f));
		}
		memoryClip->setSampleBuffer(
			std::make_shared<const SampleBuffer>(std::move(frames), 44100));
		QCOMPARE(memoryClip->sampleFile(), QString());
		QVERIFY(memoryClip->sampleLength() != 0);
		QCOMPARE(StemSplitProgressWindow::canSplitStems(memoryClip), false);

		// A file whose audio is a handful of frames: nothing to split.
		SampleClip* framesClip = newClip(song);
		framesClip->setSampleFile(framesFile);
		QVERIFY(!framesClip->sampleFile().isEmpty());
		QVERIFY2(framesClip->sampleLength() == 0, qPrintable(QStringLiteral(
			"sampleLength() of an 8 frame WAV is %1")
			.arg(framesClip->sampleLength().getTicks())));
		QCOMPARE(StemSplitProgressWindow::canSplitStems(framesClip), false);

		QCOMPARE(StemSplitProgressWindow::canSplitStems(nullptr), false);

		// The item is added for every one of them - and enabled only for the
		// clip that has a file with audio in it.
		struct Case
		{
			SampleClip* clip;
			bool enabled;
		};
		const QList<Case> cases = {
			{fileClip, true},
			{emptyClip, false},
			{memoryClip, false},
			{framesClip, false},
			{nullptr, false},
		};
		for (const Case& testCase : cases)
		{
			QMenu menu;
			StemSplitProgressWindow::addSplitStemsAction(
				&menu, testCase.clip, nullptr);
			QAction* item = splitStemsItem(&menu);
			QVERIFY2(item != nullptr, "the menu item is missing");
			QCOMPARE(item->isEnabled(), testCase.enabled);
		}

		// A menu that is not there is simply left alone.
		StemSplitProgressWindow::addSplitStemsAction(nullptr, fileClip, nullptr);
	}

	// The window of a job: its own non-modal window, visible, "0%" at first,
	// and what the job reports through progress() and failed() lands in the two
	// visible labels of the window - the same strings the getters answer. When
	// the job is finished the window is hidden and has given up the job, but it
	// is still the same object. A finished job mutes the clip the split was
	// started for - this window was built by hand, so it knows no clip and
	// mutes nothing, which is what the next slot checks for the other half.
	void window_shows_percent_and_error_from_the_job()
	{
		using namespace lmms::ai;
		using namespace lmms::gui;

		StemSplitJob* job = new StemSplitJob(1, "/does/not/matter.wav");
		QWidget parent;
		auto window = new StemSplitProgressWindow(job, &parent);
		const QPointer<StemSplitProgressWindow> windowStays(window);

		QVERIFY(window->parentWidget() == &parent);
		QVERIFY(window->isWindow());
		QCOMPARE(window->windowModality(), Qt::NonModal);
		QCOMPARE(window->windowTitle(), QString("Split stems"));
		QVERIFY(window->hasJob());
		window->show();
		QVERIFY(window->isVisible());
		QCOMPARE(window->percentText(), QString("0%"));
		QCOMPARE(window->errorText(), QString());

		// Both labels are visible right away, even the still empty error one.
		const QList<QLabel*> labels = window->findChildren<QLabel*>();
		QCOMPARE(labels.count(), 2);
		for (const QLabel* label : labels)
		{
			QVERIFY(label->isVisible());
		}

		QVERIFY2(QMetaObject::invokeMethod(job, "progress", Q_ARG(int, 40)),
			"progress() could not be emitted");
		QCOMPARE(window->percentText(), QString("40%"));
		QVERIFY2(QMetaObject::invokeMethod(job, "progress", Q_ARG(int, 100)),
			"progress() could not be emitted");
		QCOMPARE(window->percentText(), QString("100%"));

		QVERIFY2(QMetaObject::invokeMethod(job, "failed",
			Q_ARG(QString, "demucs is not running")),
			"failed() could not be emitted");
		QCOMPARE(window->errorText(), QString("demucs is not running"));
		// A failure keeps the window open so that the user can read it, and it
		// does not change anything about the job the window has.
		QVERIFY(window->isVisible());
		QVERIFY(window->hasJob());

		// What the getters answer is what the labels of the window show.
		bool percentShown = false;
		bool errorShown = false;
		for (const QLabel* label : labels)
		{
			QVERIFY(label->isVisible());
			percentShown = percentShown || label->text() == window->percentText();
			errorShown = errorShown || label->text() == window->errorText();
		}
		QVERIFY(percentShown);
		QVERIFY(errorShown);
		qDebug().noquote() << QStringLiteral("the window shows \"%1\" and \"%2\"")
			.arg(window->percentText(), window->errorText());

		QVERIFY2(QMetaObject::invokeMethod(job, "finished", Q_ARG(int, 2)),
			"finished() could not be emitted");
		QVERIFY(!window->isVisible());
		QVERIFY(!window->hasJob());
		QVERIFY2(windowStays != nullptr, "the window destroyed itself");

		// The job went the same way - through the event loop only.
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	}

	// The Cancel button: the window is hidden at once and gives the job up, so
	// that nothing the job reports later reaches it, and no further status
	// request is armed. The click itself does not destroy the job - deferred
	// deletion does - and the window is still there.
	void cancel_closes_the_window_and_gives_up_the_job()
	{
		using namespace lmms::ai;
		using namespace lmms::gui;

		StemSplitJob* job = new StemSplitJob(1, "/does/not/matter.wav");
		job->setPollInterval(20);
		QWidget parent;
		auto window = new StemSplitProgressWindow(job, &parent);
		const QPointer<StemSplitProgressWindow> windowStays(window);
		const QPointer<StemSplitJob> jobStays(job);
		window->show();
		QVERIFY(window->isVisible());
		QVERIFY(window->hasJob());

		const QList<QPushButton*> buttons = window->findChildren<QPushButton*>();
		QCOMPARE(buttons.count(), 1);
		QCOMPARE(buttons.first()->text(), QString("Cancel"));
		QVERIFY(buttons.first()->isVisible());

		buttons.first()->click();

		QVERIFY(!window->isVisible());
		QVERIFY(!window->hasJob());
		QVERIFY2(jobStays != nullptr, "the click itself must not delete the job");
		QCOMPARE(job->pollInterval(), std::numeric_limits<int>::max());

		// Whatever the job reports now changes nothing - and this is exactly
		// what a late answer of a request that was already out does.
		QVERIFY2(QMetaObject::invokeMethod(job, "progress", Q_ARG(int, 55)),
			"progress() could not be emitted");
		QVERIFY2(QMetaObject::invokeMethod(job, "failed",
			Q_ARG(QString, "job j7 cancelled")),
			"failed() could not be emitted");
		QVERIFY2(QMetaObject::invokeMethod(job, "finished", Q_ARG(int, 2)),
			"finished() could not be emitted");
		QCOMPARE(window->percentText(), QString("0%"));
		QCOMPARE(window->errorText(), QString());
		QVERIFY(!window->isVisible());
		QVERIFY(windowStays != nullptr);

		// Cancelling a second time, with no job left, does nothing at all.
		window->cancel();
		QVERIFY(!window->isVisible());
		QVERIFY(!window->hasJob());

		// Only now - once deferred deletion has run - is the job gone, and the
		// window is still the object it was.
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(jobStays == nullptr, "the job was not deleted by deferred "
			"deletion");
		QVERIFY2(windowStays != nullptr, "the window destroyed itself");

		// Closing the window instead of pressing the button does the same.
		StemSplitJob* otherJob = new StemSplitJob(1, "/does/not/matter.wav");
		auto other = new StemSplitProgressWindow(otherJob, &parent);
		const QPointer<StemSplitJob> otherJobStays(otherJob);
		other->show();
		QVERIFY(other->isVisible());
		QVERIFY(other->close());
		QVERIFY(!other->isVisible());
		QVERIFY(!other->hasJob());
		QVERIFY2(otherJobStays != nullptr, "closing must not delete the job "
			"itself");
		QCOMPARE(otherJob->pollInterval(), std::numeric_limits<int>::max());
		QVERIFY2(QMetaObject::invokeMethod(otherJob, "progress", Q_ARG(int, 30)),
			"progress() could not be emitted");
		QCOMPARE(other->percentText(), QString("0%"));
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(otherJobStays == nullptr, "the job was not deleted by deferred "
			"deletion");
	}

	// Without a usable LMMS_AI_SIDECAR_PORT - unset, empty, blanks, letters, 0,
	// negative, above 65535 - the window still opens, visibly, at 0% and with
	// exactly that one error line; no job, so nothing is asked anywhere and
	// nothing is added to the song. 1, 65535 and a number with blanks around it
	// are a port. A clip that cannot be split gets nothing at all, with a port
	// and without one: its gate is checked before the port.
	void no_sidecar_port_shows_the_error_only()
	{
		using namespace lmms;
		using namespace lmms::gui;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString audioFile = dir.path() + "/clip.wav";
		const QString framesFile = dir.path() + "/almost_nothing.wav";
		QVERIFY(writeWav(audioFile, 8820));
		QVERIFY(writeWav(framesFile, 8));

		Song* song = Engine::getSong();
		SampleClip* fileClip = newClip(song);
		fileClip->setSampleFile(audioFile);
		QVERIFY(StemSplitProgressWindow::canSplitStems(fileClip));

		const int tracksBefore = static_cast<int>(song->tracks().size());
		QWidget parent;

		// No usable port at all.
		const QStringList noPort = {"", "   ", "abc", "0", "-1", "65536",
			"47111x", "1.5"};
		for (const QString& value : noPort)
		{
			qputenv("LMMS_AI_SIDECAR_PORT", value.toUtf8());
			StemSplitProgressWindow* window =
				StemSplitProgressWindow::startStemSplit(fileClip, &parent);
			QVERIFY2(window != nullptr, qPrintable(value));
			QVERIFY(window->isVisible());
			QCOMPARE(window->windowTitle(), QString("Split stems"));
			QCOMPARE(window->windowModality(), Qt::NonModal);
			QVERIFY(window->parentWidget() == &parent);
			QCOMPARE(window->percentText(), QString("0%"));
			QCOMPARE(window->errorText(),
				QString("no AI sidecar port set (LMMS_AI_SIDECAR_PORT)"));
			QVERIFY(!window->hasJob());
			for (const QLabel* label : window->findChildren<QLabel*>())
			{
				QVERIFY(label->isVisible());
			}
			qDebug().noquote() << QStringLiteral("no port \"%1\": visible window, "
				"percent \"%2\", error \"%3\", job: %4")
				.arg(value, window->percentText(), window->errorText())
				.arg(window->hasJob() ? "yes" : "none");
			delete window;
		}
		qunsetenv("LMMS_AI_SIDECAR_PORT");
		{
			StemSplitProgressWindow* window =
				StemSplitProgressWindow::startStemSplit(fileClip, &parent);
			QVERIFY(window != nullptr);
			QVERIFY(window->isVisible());
			QCOMPARE(window->errorText(),
				QString("no AI sidecar port set (LMMS_AI_SIDECAR_PORT)"));
			QVERIFY(!window->hasJob());
			delete window;
		}
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);

		// A usable port, and the window says nothing about a port at all.
		const QStringList withPort = {"1", "65535", "  40  "};
		for (const QString& value : withPort)
		{
			qputenv("LMMS_AI_SIDECAR_PORT", value.toUtf8());
			StemSplitProgressWindow* window =
				StemSplitProgressWindow::startStemSplit(fileClip, &parent);
			QVERIFY2(window != nullptr, qPrintable(value));
			QVERIFY(window->isVisible());
			QVERIFY(window->hasJob());
			QCOMPARE(window->percentText(), QString("0%"));
			QCOMPARE(window->errorText(), QString());
			qDebug().noquote() << QStringLiteral("port \"%1\" is a port: the "
				"window opened with a job and no error").arg(value);
			// Given up before its first request could go out, so that no
			// connection is attempted anywhere.
			window->cancel();
			QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
			delete window;
		}
		qunsetenv("LMMS_AI_SIDECAR_PORT");
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);

		// A clip that cannot be split gets nothing - not with a port, not
		// without one: the gate comes first.
		SampleClip* emptyClip = newClip(song);
		SampleClip* framesClip = newClip(song);
		framesClip->setSampleFile(framesFile);
		// Those two clips brought their own tracks with them; from here on the
		// song must not gain another one.
		const int tracksNow = static_cast<int>(song->tracks().size());
		QCOMPARE(tracksNow, tracksBefore + 2);
		const QStringList noSuchClip = {"", "4711"};
		const QList<SampleClip*> cannotSplit = {nullptr, emptyClip, framesClip};
		for (SampleClip* clip : cannotSplit)
		{
			for (const QString& value : noSuchClip)
			{
				qputenv("LMMS_AI_SIDECAR_PORT", value.toUtf8());
				QVERIFY2(StemSplitProgressWindow::startStemSplit(clip, &parent)
					== nullptr, qPrintable(value));
			}
		}
		qunsetenv("LMMS_AI_SIDECAR_PORT");
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksNow);
	}

	// What a finished job does to the clip the split was started for: it mutes
	// that one clip, once the job really added tracks. Through startStemSplit()
	// (no port, so the window has no job and its jobFinished() is reached
	// directly): 0 tracks mute nothing at all, 1 track mutes the split clip and
	// nothing else - not its track, not the other clip of that track, not the
	// clip of the same sample file on another track - and leaves name,
	// position, length, sample file, track, solo and auto-resize of that clip
	// as they were. A window built by hand knows no clip and mutes nothing even
	// around a job for that very file. The mute is one undo step taken by the
	// clip's own model, a second finished adds no second step, and a clip the
	// user had muted is never toggled.
	void the_finished_job_mutes_only_the_clip_that_was_split()
	{
		using namespace lmms;
		using namespace lmms::gui;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString audioFile = dir.path() + "/clip.wav";
		QVERIFY(writeWav(audioFile, 8820));

		Song* song = Engine::getSong();
		const int tracksBefore = static_cast<int>(song->tracks().size());

		// One sample track with two clips of the same sample file...
		auto track = static_cast<SampleTrack*>(
			Track::create(Track::Type::Sample, song));
		Q_CHECK_PTR(track);
		auto splitClip = static_cast<SampleClip*>(track->createClip(TimePos(0)));
		Q_CHECK_PTR(splitClip);
		auto otherOnTheSameTrack =
			static_cast<SampleClip*>(track->createClip(TimePos(192)));
		Q_CHECK_PTR(otherOnTheSameTrack);
		// ... and that very file again on a second track.
		auto otherTrack = static_cast<SampleTrack*>(
			Track::create(Track::Type::Sample, song));
		Q_CHECK_PTR(otherTrack);
		auto sameFileElsewhere =
			static_cast<SampleClip*>(otherTrack->createClip(TimePos(0)));
		Q_CHECK_PTR(sameFileElsewhere);
		for (SampleClip* clip : {splitClip, otherOnTheSameTrack,
			sameFileElsewhere})
		{
			clip->setSampleFile(audioFile);
			QVERIFY(StemSplitProgressWindow::canSplitStems(clip));
		}
		QVERIFY2(splitClip->getTrack() == track &&
			otherOnTheSameTrack->getTrack() == track &&
			sameFileElsewhere->getTrack() == otherTrack,
			"the clips are not on the tracks they were made for");

		// startStemSplit() is the only place a window learns its clip.
		qputenv("LMMS_AI_SIDECAR_PORT", "");
		StemSplitProgressWindow* window =
			StemSplitProgressWindow::startStemSplit(splitClip, nullptr);
		qunsetenv("LMMS_AI_SIDECAR_PORT");
		QVERIFY(window != nullptr);
		QVERIFY(!window->hasJob());
		// The two tracks made above are all the song has gained.
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore + 2);

		const QString name = splitClip->name();
		const int position = splitClip->startPosition().getTicks();
		const int length = splitClip->length().getTicks();
		const QString sampleFile = splitClip->sampleFile();
		Track* splitTrack = splitClip->getTrack();
		const bool solo = splitClip->isSolo();
		const bool autoResize = splitClip->getAutoResize();

		// Not a single track arrived: nothing anywhere is muted.
		window->jobFinished(0);
		int totalClips = 0;
		const int mutedAfterZero = mutedClipCount(song, &totalClips);
		QCOMPARE(mutedAfterZero, 0);
		QCOMPARE(splitClip->isMuted(), false);
		QCOMPARE(otherOnTheSameTrack->isMuted(), false);
		QCOMPARE(sameFileElsewhere->isMuted(), false);
		QCOMPARE(splitTrack->isMuted(), false);
		QCOMPARE(otherTrack->isMuted(), false);

		// A window constructed by hand knows no clip - not even with a job for
		// that very sample file - so it mutes nothing. (That job is never
		// started, so nothing is sent anywhere.)
		{
			auto byHand = new StemSplitProgressWindow(
				new lmms::ai::StemSplitJob(1, PathUtil::toAbsolute(audioFile)),
				nullptr);
			byHand->jobFinished(4);
			QCOMPARE(splitClip->isMuted(), false);
			QCOMPARE(otherOnTheSameTrack->isMuted(), false);
			QCOMPARE(sameFileElsewhere->isMuted(), false);
			delete byHand; // and its job with it
		}

		// One track is enough: the clip that was split is muted, and it alone -
		// out of every clip of every track of the song.
		window->jobFinished(1);
		const int mutedAfterOne = mutedClipCount(song);
		QCOMPARE(mutedAfterOne, 1);
		QCOMPARE(splitClip->isMuted(), true);
		QCOMPARE(otherOnTheSameTrack->isMuted(), false);
		QCOMPARE(sameFileElsewhere->isMuted(), false);
		QCOMPARE(splitTrack->isMuted(), false);
		QCOMPARE(otherTrack->isMuted(), false);
		QVERIFY(!window->hasJob());
		QVERIFY(!window->isVisible());

		// Nothing else about that clip changed - it is only muted.
		QCOMPARE(splitClip->name(), name);
		QCOMPARE(splitClip->startPosition().getTicks(), position);
		QCOMPARE(splitClip->length().getTicks(), length);
		QCOMPARE(splitClip->sampleFile(), sampleFile);
		QVERIFY(splitClip->getTrack() == splitTrack);
		QCOMPARE(splitClip->isSolo(), solo);
		QCOMPARE(splitClip->getAutoResize(), autoResize);

		// One undo - the checkpoint the clip's own model took - unmutes it, and
		// the clip is still the same clip in the same track.
		QVERIFY(Engine::projectJournal()->canUndo());
		Engine::projectJournal()->undo();
		const int mutedAfterUndo = mutedClipCount(song);
		QCOMPARE(mutedAfterUndo, 0);
		QCOMPARE(splitClip->isMuted(), false);
		QCOMPARE(splitClip->name(), name);
		QCOMPARE(splitClip->startPosition().getTicks(), position);
		QCOMPARE(splitClip->length().getTicks(), length);
		QCOMPARE(splitClip->sampleFile(), sampleFile);
		QVERIFY(splitClip->getTrack() == splitTrack);

		// A second finished for the same window mutes again and journals no
		// second step: after two of them, one undo still unmutes.
		window->jobFinished(1);
		window->jobFinished(1);
		QCOMPARE(splitClip->isMuted(), true);
		QVERIFY(Engine::projectJournal()->canUndo());
		Engine::projectJournal()->undo();
		QCOMPARE(splitClip->isMuted(), false);

		// A clip the user had muted stays muted - it is never toggled - and the
		// finished job put no second step on the journal: the one undo below is
		// the user's own mute.
		splitClip->setMuted(true);
		window->jobFinished(1);
		QCOMPARE(splitClip->isMuted(), true);
		QCOMPARE(mutedClipCount(song), 1);
		Engine::projectJournal()->undo();
		QCOMPARE(splitClip->isMuted(), false);

		// And no track came with any of this.
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore + 2);
		qDebug().noquote() << QStringLiteral("of %1 clips in the song: "
			"jobFinished(0) left %2 muted, jobFinished(1) left %3 muted (the "
			"split clip; its track and both other clips unmuted), one undo back "
			"to %4 muted").arg(totalClips).arg(mutedAfterZero)
			.arg(mutedAfterOne).arg(mutedAfterUndo);

		delete window;
	}

	// The job that startStemSplit() starts gets a one hour job timeout: a
	// normal song takes the sidecar far longer than the job's default 300000 ms
	// (measured 2026-11-30: Demucs on the CPU needs more than 466 s for a
	// 180 s song), while the sidecar's own 1800 s limit ends a genuinely stuck
	// job first, with its own message. The long timeout belongs to the split
	// started from a clip, not to the class: a job nobody started through
	// startStemSplit() still reports the defaults 300000 and 500.
	// No events are processed between startStemSplit() and the delete - the
	// submit timer is armed for 0 ms, so one turn of the event loop would let a
	// request leave; the two numbers off the started job are the proof, and no
	// connection is attempted anywhere.
	void the_split_stems_job_gets_a_one_hour_timeout()
	{
		using namespace lmms;
		using namespace lmms::gui;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString audioFile = dir.path() + "/clip.wav";
		QVERIFY(writeWav(audioFile, 8820));

		Song* song = Engine::getSong();
		SampleClip* clip = newClip(song);
		clip->setSampleFile(audioFile);
		QVERIFY(StemSplitProgressWindow::canSplitStems(clip));

		qputenv("LMMS_AI_SIDECAR_PORT", "4711");
		StemSplitProgressWindow* window =
			StemSplitProgressWindow::startStemSplit(clip, nullptr);
		qunsetenv("LMMS_AI_SIDECAR_PORT");
		QVERIFY(window != nullptr);
		QVERIFY(window->hasJob());

		// The window owns the started job as a child - that is the job taken
		// out of it here.
		auto job = window->findChild<lmms::ai::StemSplitJob*>();
		Q_CHECK_PTR(job);
		QCOMPARE(job->jobTimeout(), 3600000);
		QCOMPARE(job->pollInterval(), 500);
		QCOMPARE(job->running(), true);
		qDebug().noquote() << QStringLiteral("the started job: jobTimeout() %1, "
			"pollInterval() %2, running() %3").arg(job->jobTimeout())
			.arg(job->pollInterval()).arg(job->running() ? "true" : "false");

		// A job that was not started through startStemSplit() keeps the
		// class's own defaults.
		ai::StemSplitJob byHand(1, "/does/not/matter.wav");
		QCOMPARE(byHand.jobTimeout(), 300000);
		QCOMPARE(byHand.pollInterval(), 500);
		qDebug().noquote() << QStringLiteral("a job by hand: jobTimeout() %1, "
			"pollInterval() %2").arg(byHand.jobTimeout())
			.arg(byHand.pollInterval());

		delete window; // and its job with it
	}
};

QTEST_MAIN(StemSplitProgressWindowTest)

#include "StemSplitProgressWindowTest.moc"
