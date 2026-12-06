/*
 * AudioToMidiProgressWindowTest.cpp - unit tests for the "Audio to MIDI" menu
 *                                     item and the non-modal progress window of
 *                                     an audio-to-MIDI transcription job
 *
 * Copyright (c) 2026 DhunZilla contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU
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

#include <functional>
#include <limits>
#include <vector>

#include <QByteArray>
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QEvent>
#include <QFile>
#include <QHostAddress>
#include <QLabel>
#include <QList>
#include <QMenu>
#include <QPushButton>
#include <QPointer>
#include <QQueue>
#include <QVBoxLayout>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>

#include "AudioToMidiProgressWindow.h"
#include "Clip.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "PathUtil.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleFrame.h"
#include "SampleTrack.h"
#include "Song.h"
#include "StemSplitProgressWindow.h"
#include "TimePos.h"
#include "Track.h"
#include "TranscribeJob.h"

namespace {

// The helpers below look at the engine's own types; every slot keeps its own
// using-declaration on top of these.
using namespace lmms;

// A fake AI sidecar: a QTcpServer on 127.0.0.1 on an OS-picked port that
// answers every request with the next canned response and records what it saw.
// The sidecar client processes events while it is out, so this fake runs in the
// test thread.
//
// The JSON fixtures are ordinary escaped C++ strings on purpose: raw string
// literals in this file break moc 5.15 (it stops emitting the meta-object of the
// QtTest class and the test then fails to link).
class FakeSidecar : public QObject
{
public:
	struct Response
	{
		int status = 200;
		QByteArray body;
		bool answer = true; // false: accept the connection, never answer
		int delayMs = 0; // answer only this late, keeping the request open
	};

	FakeSidecar()
	{
		m_ok = m_server.listen(QHostAddress::LocalHost, 0);
		connect(&m_server, &QTcpServer::newConnection,
			this, [this]() { acceptConnection(); });
	}

	~FakeSidecar() override
	{
		// Stop the deferred answers before the connections they write to go
		// away, and close every connection while the members its lambdas touch
		// are still alive.
		qDeleteAll(m_delayed);
		m_delayed.clear();
		const QList<QTcpSocket*> sockets = m_server.findChildren<QTcpSocket*>();
		for (QTcpSocket* socket : sockets)
		{
			socket->abort();
		}
		qDeleteAll(m_conns);
		m_conns.clear();
	}

	bool ok() const { return m_ok; }
	int port() const { return static_cast<int>(m_server.serverPort()); }
	int requestCount() const { return m_requestCount; }
	QByteArray request(int index) const { return m_requests.at(index); }
	void enqueue(const Response& response) { m_responses.enqueue(response); }

private:
	struct Conn
	{
		QTcpSocket* socket;
		QByteArray request;
		int headerEnd;
		qint64 bodyNeeded;
	};

	void acceptConnection()
	{
		QTcpSocket* socket = m_server.nextPendingConnection();
		Conn* conn = new Conn{socket, QByteArray(), -1, 0};
		connect(socket, &QTcpSocket::readyRead,
			this, [this, conn]() { readRequest(conn); });
		connect(socket, &QTcpSocket::disconnected,
			this, [this, conn, socket]()
			{
				m_conns.removeOne(conn);
				delete conn;
				socket->deleteLater();
			});
		m_conns.append(conn);
	}

	void readRequest(Conn* conn)
	{
		conn->request += conn->socket->readAll();
		if (conn->headerEnd < 0)
		{
			conn->headerEnd = conn->request.indexOf("\r\n\r\n");
			if (conn->headerEnd < 0)
			{
				return;
			}
			conn->bodyNeeded = contentLength(conn->request.left(conn->headerEnd));
		}
		if (conn->request.size() - conn->headerEnd - 4 < conn->bodyNeeded)
		{
			return;
		}
		answerRequest(conn);
	}

	void answerRequest(Conn* conn)
	{
		++m_requestCount;
		m_requests.append(conn->request);
		if (m_responses.isEmpty())
		{
			conn->socket->disconnectFromHost();
			return;
		}
		const Response response = m_responses.dequeue();
		if (!response.answer)
		{
			return; // accepted, but this fake never answers
		}
		if (response.delayMs > 0)
		{
			QTimer* timer = new QTimer(this);
			timer->setSingleShot(true);
			connect(timer, &QTimer::timeout, this,
				[this, timer, conn, response]()
				{
					m_delayed.removeOne(timer);
					timer->deleteLater();
					write(conn, response);
				});
			m_delayed.append(timer);
			timer->start(response.delayMs);
			return;
		}
		write(conn, response);
	}

	static void write(Conn* conn, const Response& response)
	{
		QByteArray out =
			"HTTP/1.1 " + QByteArray::number(response.status) + " fake\r\n";
		out += "Content-Type: application/json\r\nConnection: close\r\n";
		out += "Content-Length: "
			+ QByteArray::number(response.body.size()) + "\r\n\r\n";
		out += response.body;
		conn->socket->write(out);
		conn->socket->disconnectFromHost();
	}

	static qint64 contentLength(const QByteArray& headers)
	{
		const QList<QByteArray> lines = headers.split('\n');
		for (const QByteArray& line : lines)
		{
			if (line.toLower().startsWith("content-length:"))
			{
				return line.mid(line.indexOf(':') + 1).trimmed().toLongLong();
			}
		}
		return 0;
	}

	QTcpServer m_server;
	bool m_ok = false;
	int m_requestCount = 0;
	QList<QByteArray> m_requests;
	QQueue<Response> m_responses;
	QList<Conn*> m_conns;
	QList<QTimer*> m_delayed;
};

// The job never blocks: it arms timers, so a test moves time forward by
// processing events until `condition` holds - never by resting, and never by an
// unbounded loop.
bool pumpUntil(const std::function<bool()>& condition, int maxMs)
{
	QDeadlineTimer deadline(maxMs);
	while (!condition())
	{
		QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
		if (deadline.hasExpired())
		{
			break;
		}
	}
	return condition();
}

// Processes events for a fixed stretch, for "nothing more happened".
void pumpEventsFor(int milliseconds)
{
	QDeadlineTimer deadline(milliseconds);
	while (!deadline.hasExpired())
	{
		QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
	}
}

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

QByteArray bigEndian32(quint32 value)
{
	QByteArray out;
	out.append(static_cast<char>((value >> 24) & 0xFF));
	out.append(static_cast<char>((value >> 16) & 0xFF));
	out.append(static_cast<char>((value >> 8) & 0xFF));
	out.append(static_cast<char>(value & 0xFF));
	return out;
}

QByteArray bigEndian16(quint16 value)
{
	QByteArray out;
	out.append(static_cast<char>((value >> 8) & 0xFF));
	out.append(static_cast<char>(value & 0xFF));
	return out;
}

//! Bytes from a hex string; the spaces between the bytes are read as nothing.
QByteArray hex(const char* text)
{
	QByteArray digits;
	for (const char c : QByteArray(text))
	{
		if (c != ' ')
		{
			digits.append(c);
		}
	}
	return QByteArray::fromHex(digits);
}

//! A one-track standard MIDI file holding these events (the delta time of an
//! SMF event counts from the PREVIOUS event, note off 96 ticks after note on).
QByteArray midiFileOf(const QByteArray& events, quint16 division = 480)
{
	QByteArray out = hex("4d546864") + bigEndian32(6)
		+ bigEndian16(1) + bigEndian16(1) + bigEndian16(division);
	out += hex("4d54726b") + bigEndian32(quint32(events.size()));
	out += events;
	return out;
}

//! Three notes on three different keys, each turned off again.
QByteArray threeNoteEvents()
{
	return hex("00 90 3C 5A"   // on  60 at tick 0
		"60 80 3C 40"         // off 60 96 ticks later
		"30 90 40 5A"         // on  64 48 ticks later, tick 144
		"60 80 40 40"         // off 64 96 ticks later
		"78 90 47 5A"         // on  71 120 ticks later, tick 360
		"60 80 47 40"         // off 71 96 ticks later
		"00 FF 2F 00");       // end of track
}

//! A done snapshot in the shape the real sidecar answers: the MIDI file the
//! transcriber wrote is result.artifacts.midi.
QByteArray doneSnapshot(const QString& midiPath)
{
	static const QByteArray head = "{\"job_id\":\"j7\",\"backend\":\"basicpitch\","
		"\"task\":\"transcribe\",\"state\":\"done\",\"progress\":1.0,"
		"\"result\":{\"artifacts\":{\"midi\":\"";
	return head + midiPath.toUtf8() + "\"},\"raw_dir\":null,"
		"\"provenance_file\":\"/j/provenance.json\"}}";
}

//! A sample track with one clip of its own, on a track that is not shared, so
//! that what one clip does cannot reach another one.
lmms::SampleClip* newClip(lmms::Song* song)
{
	auto track = static_cast<lmms::SampleTrack*>(
		lmms::Track::create(lmms::Track::Type::Sample, song));
	Q_CHECK_PTR(track);
	auto clip = static_cast<lmms::SampleClip*>(
		track->createClip(lmms::TimePos(0)));
	Q_CHECK_PTR(clip);
	return clip;
}

//! The menu item `addAudioToMidiAction()` added, or null if it is not there.
QAction* audioToMidiItem(QMenu* menu)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == QLatin1String("Audio to MIDI"))
		{
			return action;
		}
	}
	return nullptr;
}

int itemCount(QMenu* menu)
{
	return static_cast<int>(menu->actions().size());
}

//! The observable state of one clip, so that "the clip was left as it was" is
//! one comparison instead of six.
struct ClipState
{
	QString name;
	QString sampleFile;
	int position = 0;
	int length = 0;
	bool muted = false;
	bool solo = false;

	bool operator==(const ClipState& other) const = default;
};

ClipState clipState(lmms::Clip* clip)
{
	return ClipState{clip->name(), QString(), clip->startPosition().getTicks(),
		clip->length().getTicks(), clip->isMuted(), clip->isSolo()};
}

} // namespace

class AudioToMidiProgressWindowTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		using namespace lmms;
		// A test binary sits in <build>/tests and the plugins are in
		// <build>/plugins; PluginFactory only looks next to the executable.
		// Without this the track the job adds silently gets a DummyInstrument
		// instead of the tripleoscillator plugin addNoteTrack() asks for.
		qputenv("LMMS_PLUGIN_DIR",
			(QCoreApplication::applicationDirPath() + "/../plugins").toUtf8());
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		using namespace lmms;
		Engine::destroy();
	}

	// A clip can be transcribed only if it has a sample file and that file
	// carries audio: an empty clip, a clip with sample data only in memory and a
	// clip whose file holds a handful of frames cannot, and neither can no clip
	// at all. The item is added in every case, exactly once per call, and is
	// enabled exactly for the clip that can - together with the "Split stems"
	// item of that same clip. A menu that is not there is left alone, and adding
	// the item starts nothing at all.
	void the_item_is_enabled_only_for_a_clip_with_audio_in_a_file()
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
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());

		// The one clip that can be transcribed: a file, and audio in it.
		SampleClip* fileClip = newClip(song);
		fileClip->setSampleFile(audioFile);
		QCOMPARE(PathUtil::toAbsolute(fileClip->sampleFile()),
			PathUtil::toAbsolute(audioFile));
		QVERIFY(fileClip->sampleLength() != 0);

		// Nothing in it at all.
		SampleClip* emptyClip = newClip(song);
		QCOMPARE(emptyClip->sampleFile(), QString());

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

		// A file whose audio is a handful of frames: nothing to transcribe.
		SampleClip* framesClip = newClip(song);
		framesClip->setSampleFile(framesFile);
		QVERIFY(!framesClip->sampleFile().isEmpty());
		QVERIFY2(framesClip->sampleLength() == 0, qPrintable(QStringLiteral(
			"sampleLength() of an 8 frame WAV is %1")
			.arg(framesClip->sampleLength().getTicks())));

		// The gate is the stem window's own question, asked, not re-stated.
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
			QCOMPARE(StemSplitProgressWindow::canSplitStems(testCase.clip),
				testCase.enabled);
			QMenu menu;
			AudioToMidiProgressWindow::addAudioToMidiAction(
				&menu, testCase.clip, nullptr);
			QAction* item = audioToMidiItem(&menu);
			QVERIFY2(item != nullptr, "the menu item is missing");
			QCOMPARE(item->text(), QString("Audio to MIDI"));
			QCOMPARE(item->isEnabled(), testCase.enabled);

			// The two sidecar items of one clip always want the same thing.
			StemSplitProgressWindow::addSplitStemsAction(&menu, testCase.clip,
				nullptr);
			QCOMPARE(StemSplitProgressWindow::canSplitStems(testCase.clip),
				testCase.enabled);
		}

		// Exactly one item per call - and a menu that is not there is simply
		// left alone.
		QMenu once;
		AudioToMidiProgressWindow::addAudioToMidiAction(&once, fileClip, nullptr);
		QCOMPARE(itemCount(&once), 1);
		QCOMPARE(audioToMidiItem(&once) != nullptr, true);
		AudioToMidiProgressWindow::addAudioToMidiAction(nullptr, fileClip, nullptr);

		// Adding the item did nothing: no window, no job, nothing asked, and
		// neither the clip nor the song changed.
		for (SampleClip* clip : {fileClip, emptyClip, memoryClip, framesClip})
		{
			QCOMPARE(clip->isMuted(), false);
		}
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore + 4);
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()), channelsBefore);
		qDebug().noquote() << QStringLiteral("the item is there for all %1 cases "
			"and enabled for exactly %2 of them").arg(cases.size())
			.arg(1);
	}

	// The window of a job: its own non-modal window, visible, "0%" at first, and
	// what the job reports through progress() and failed() lands in the two
	// visible labels - the same strings the getters answer, both lines shown from
	// the start, both as plain text, percent line above error line above the
	// Cancel button. A failure keeps the window open and the job. finished()
	// hides the window and gives the job up, and changes nothing about the clip.
	void the_window_shows_percent_and_error_from_the_job()
	{
		using namespace lmms::ai;
		using namespace lmms::gui;

		TranscribeJob* job = new TranscribeJob(1, "/does/not/matter.wav");
		QWidget parent;
		auto window = new AudioToMidiProgressWindow(job, &parent);
		const QPointer<AudioToMidiProgressWindow> windowStays(window);

		QVERIFY(window->parentWidget() == &parent);
		QVERIFY(window->isWindow());
		QCOMPARE(window->windowModality(), Qt::NonModal);
		QCOMPARE(window->windowTitle(), QString("Audio to MIDI"));
		QVERIFY(window->hasJob());
		window->show();
		QVERIFY(window->isVisible());
		QCOMPARE(window->percentText(), QString("0%"));
		QCOMPARE(window->errorText(), QString());

		// Both labels are visible right away, even the still empty error one,
		// and neither text is read as markup.
		const QList<QLabel*> labels = window->findChildren<QLabel*>();
		QCOMPARE(labels.count(), 2);
		for (const QLabel* label : labels)
		{
			QVERIFY(label->isVisible());
			QCOMPARE(label->textFormat(), Qt::PlainText);
		}

		// Percent line, error line, Cancel button - in that order, top to
		// bottom, in the window's own layout.
		auto layout = qobject_cast<QVBoxLayout*>(window->layout());
		Q_CHECK_PTR(layout);
		const QList<QPushButton*> buttons = window->findChildren<QPushButton*>();
		QCOMPARE(buttons.count(), 1);
		QCOMPARE(layout->count(), 3);
		QVERIFY(layout->itemAt(0)->widget() == labels.first()
			|| layout->itemAt(0)->widget() == labels.last());
		QVERIFY(layout->itemAt(1)->widget() == labels.first()
			|| layout->itemAt(1)->widget() == labels.last());
		QVERIFY(layout->itemAt(2)->widget() == buttons.first());
		QCOMPARE(buttons.first()->text(), QString("Cancel"));
		QVERIFY(buttons.first()->isVisible());

		QVERIFY2(QMetaObject::invokeMethod(job, "progress", Q_ARG(int, 40)),
			"progress() could not be emitted");
		QCOMPARE(window->percentText(), QString("40%"));
		QVERIFY2(QMetaObject::invokeMethod(job, "progress", Q_ARG(int, 100)),
			"progress() could not be emitted");
		QCOMPARE(window->percentText(), QString("100%")); // no old percent left

		QVERIFY2(QMetaObject::invokeMethod(job, "failed",
			Q_ARG(QString, "basicpitch is not running")),
			"failed() could not be emitted");
		QCOMPARE(window->errorText(), QString("basicpitch is not running"));
		// A failure keeps the window open so that the user can read it, and it
		// does not change anything about the job the window has.
		QVERIFY(window->isVisible());
		QVERIFY(window->hasJob());

		// What the getters answer is what the labels of the window show.
		bool percentShown = false;
		bool errorShown = false;
		for (const QLabel* label : labels)
		{
			percentShown = percentShown || label->text() == window->percentText();
			errorShown = errorShown || label->text() == window->errorText();
		}
		QVERIFY(percentShown);
		QVERIFY(errorShown);
		qDebug().noquote() << QStringLiteral("the window shows \"%1\" and \"%2\"")
			.arg(window->percentText(), window->errorText());

		QVERIFY2(QMetaObject::invokeMethod(job, "finished", Q_ARG(int, 1)),
			"finished() could not be emitted");
		QVERIFY(!window->isVisible());
		QVERIFY(!window->hasJob());
		QVERIFY2(windowStays != nullptr, "the window destroyed itself");

		// The job went the same way - through the event loop only.
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	}

	// The Cancel button and closing the window: the window is hidden at once and
	// gives the job up, so that nothing the job reports later reaches it, and no
	// further status request is armed. Cancelling while a status request is out
	// is safe, and a second Cancel or a Cancel after closing touches nothing.
	// Neither the click nor closing deletes the job itself - deferred deletion
	// does - and the window stays alive as a child of its parent, hideable
	// again.
	void cancel_gives_up_the_job_and_hides_the_window()
	{
		using namespace lmms::ai;
		using namespace lmms::gui;

		TranscribeJob* job = new TranscribeJob(1, "/does/not/matter.wav");
		QWidget parent;
		auto window = new AudioToMidiProgressWindow(job, &parent);
		const QPointer<AudioToMidiProgressWindow> windowStays(window);
		const QPointer<TranscribeJob> jobStays(job);
		window->show();
		QVERIFY(window->isVisible());
		QVERIFY(window->hasJob());

		const QList<QPushButton*> buttons = window->findChildren<QPushButton*>();
		QCOMPARE(buttons.count(), 1);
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
		QVERIFY2(QMetaObject::invokeMethod(job, "finished", Q_ARG(int, 1)),
			"finished() could not be emitted");
		QCOMPARE(window->percentText(), QString("0%"));
		QCOMPARE(window->errorText(), QString());
		QVERIFY(!window->isVisible());
		QVERIFY(windowStays != nullptr);

		// Cancelling a second time, with no job left, does nothing at all.
		window->cancel();
		QVERIFY(!window->isVisible());
		QVERIFY(!window->hasJob());

		// The very same window can be shown again - it is only hidden.
		window->show();
		QVERIFY(window->isVisible());
		window->hide();

		// Only now - once deferred deletion has run - is the job gone, and the
		// window is still the object it was.
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(jobStays == nullptr,
			"the job was not deleted by deferred deletion");
		QVERIFY2(windowStays != nullptr, "the window destroyed itself");

		// Closing the window instead of pressing the button does the same.
		TranscribeJob* otherJob = new TranscribeJob(1, "/does/not/matter.wav");
		auto other = new AudioToMidiProgressWindow(otherJob, &parent);
		const QPointer<TranscribeJob> otherJobStays(otherJob);
		other->show();
		QVERIFY(other->isVisible());
		QVERIFY(other->close());
		QVERIFY(!other->isVisible());
		QVERIFY(!other->hasJob());
		QVERIFY2(otherJobStays != nullptr,
			"closing must not delete the job itself");
		QCOMPARE(otherJob->pollInterval(), std::numeric_limits<int>::max());
		QVERIFY2(QMetaObject::invokeMethod(otherJob, "progress", Q_ARG(int, 30)),
			"progress() could not be emitted");
		QCOMPARE(other->percentText(), QString("0%"));
		// A second close, and a Cancel after it, touch nothing.
		other->close();
		other->cancel();
		QVERIFY(!other->isVisible());
		QVERIFY(!other->hasJob());
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(otherJobStays == nullptr,
			"the job was not deleted by deferred deletion");

		// And Cancel while a status request really is out: the fake sidecar
		// accepts the submit and the one status request and answers neither, so
		// the request is still open when the button is pressed.
		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, QByteArray(), false, 0}); // never answered

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString outSoundFile = dir.path() + "/still_running.wav";
		QVERIFY(writeWav(outSoundFile, 8820));
		SampleClip* runningClip = newClip(Engine::getSong());
		runningClip->setSampleFile(outSoundFile);
		QVERIFY(StemSplitProgressWindow::canSplitStems(runningClip));

		Song* song = Engine::getSong();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int requestsBefore = fake.requestCount();

		qputenv("LMMS_AI_SIDECAR_PORT", QByteArray::number(fake.port()));
		AudioToMidiProgressWindow* started = AudioToMidiProgressWindow::
			startAudioToMidi(runningClip, &parent);
		qunsetenv("LMMS_AI_SIDECAR_PORT");
		QVERIFY(started != nullptr);
		auto startedJob = started->findChild<TranscribeJob*>();
		Q_CHECK_PTR(startedJob);
		const QPointer<TranscribeJob> startedJobStays(startedJob);
		QVERIFY(startedJob->running());

		// Let the submit and the first status request go out, unanswered.
		QVERIFY2(pumpUntil([&fake]() { return fake.requestCount() >= 2; }, 5000),
			"the status request never went out");
		started->cancel();
		QVERIFY(!started->isVisible());
		QVERIFY(!started->hasJob());
		// A second Cancel, and closing the already hidden window, are harmless.
		started->cancel();
		started->close();

		// Nothing more is asked anywhere while the open connection is around.
		pumpEventsFor(800);
		QCOMPARE(fake.requestCount(), 2);
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
		QVERIFY2(startedJobStays != nullptr, "Cancel must not delete the job");
		QCOMPARE(startedJobStays->pollInterval(),
			std::numeric_limits<int>::max());
		QCOMPARE(started->percentText(), QString("0%"));
		QVERIFY(fake.requestCount() > requestsBefore);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		qDebug().noquote() << QStringLiteral("Cancel with %1 request(s) out: no "
			"job left, %2 requests in total, window alive and hidden")
			.arg(fake.requestCount()).arg(fake.requestCount());
	}

	// Without a usable LMMS_AI_SIDECAR_PORT - unset, empty, blanks, letters, 0,
	// negative, above 65535 - the window still opens, visibly, at 0% and with
	// exactly that one error line; no job, so nothing is asked anywhere and
	// nothing is added to the song. 1, 65535 and a number with blanks around it
	// are a port, and the job that comes with one keeps its own defaults. A clip
	// that cannot be transcribed gets nothing at all, with a port and without
	// one: its gate is checked before the port. Two clips of the same file give
	// two independent windows, each with its own job.
	void no_sidecar_port_shows_the_error_only()
	{
		using namespace lmms;
		using namespace lmms::ai;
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
			AudioToMidiProgressWindow* window =
				AudioToMidiProgressWindow::startAudioToMidi(fileClip, &parent);
			QVERIFY2(window != nullptr, qPrintable(value));
			QVERIFY(window->isVisible());
			QCOMPARE(window->windowTitle(), QString("Audio to MIDI"));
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
			AudioToMidiProgressWindow* window =
				AudioToMidiProgressWindow::startAudioToMidi(fileClip, &parent);
			QVERIFY(window != nullptr);
			QVERIFY(window->isVisible());
			QCOMPARE(window->errorText(),
				QString("no AI sidecar port set (LMMS_AI_SIDECAR_PORT)"));
			QVERIFY(!window->hasJob());
			delete window;
		}
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);

		// A usable port, and the window says nothing about a port at all. The
		// job is given up before its first request could go out, so nothing is
		// attempted anywhere; it keeps its own poll interval and deadline.
		const QStringList withPort = {"1", "65535", "  40  "};
		for (const QString& value : withPort)
		{
			qputenv("LMMS_AI_SIDECAR_PORT", value.toUtf8());
			AudioToMidiProgressWindow* window =
				AudioToMidiProgressWindow::startAudioToMidi(fileClip, &parent);
			QVERIFY2(window != nullptr, qPrintable(value));
			QVERIFY(window->isVisible());
			QVERIFY(window->hasJob());
			QCOMPARE(window->percentText(), QString("0%"));
			QCOMPARE(window->errorText(), QString());
			auto job = window->findChild<TranscribeJob*>();
			Q_CHECK_PTR(job);
			QCOMPARE(job->pollInterval(), 500);
			QCOMPARE(job->jobTimeout(), 300000);
			qDebug().noquote() << QStringLiteral("port \"%1\" is a port: the "
				"window opened with a job (pollInterval() %2, jobTimeout() %3) "
				"and no error").arg(value).arg(job->pollInterval())
				.arg(job->jobTimeout());
			window->cancel();
			QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
			delete window;
		}
		qunsetenv("LMMS_AI_SIDECAR_PORT");
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);

		// A clip that cannot be transcribed gets nothing - not with a port, not
		// without one: the gate comes first.
		SampleClip* emptyClip = newClip(song);
		SampleClip* framesClip = newClip(song);
		framesClip->setSampleFile(framesFile);
		const int tracksNow = static_cast<int>(song->tracks().size());
		QCOMPARE(tracksNow, tracksBefore + 2);
		const QStringList noSuchClip = {"", "4711"};
		const QList<SampleClip*> cannotTranscribe = {nullptr, emptyClip,
			framesClip};
		for (SampleClip* clip : cannotTranscribe)
		{
			for (const QString& value : noSuchClip)
			{
				qputenv("LMMS_AI_SIDECAR_PORT", value.toUtf8());
				QVERIFY2(AudioToMidiProgressWindow::startAudioToMidi(clip, &parent)
					== nullptr, qPrintable(value));
			}
		}
		qunsetenv("LMMS_AI_SIDECAR_PORT");
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksNow);

		// Two triggers on one clip: two windows, two jobs, and giving one up
		// leaves the other one alone.
		FakeSidecar fake;
		QVERIFY(fake.ok());
		qputenv("LMMS_AI_SIDECAR_PORT", QByteArray::number(fake.port()));
		AudioToMidiProgressWindow* first =
			AudioToMidiProgressWindow::startAudioToMidi(fileClip, &parent);
		AudioToMidiProgressWindow* second =
			AudioToMidiProgressWindow::startAudioToMidi(fileClip, &parent);
		qunsetenv("LMMS_AI_SIDECAR_PORT");
		QVERIFY(first != nullptr);
		QVERIFY(second != nullptr);
		QVERIFY(first != second);
		auto firstJob = first->findChild<TranscribeJob*>();
		auto secondJob = second->findChild<TranscribeJob*>();
		Q_CHECK_PTR(firstJob);
		Q_CHECK_PTR(secondJob);
		QVERIFY(firstJob != secondJob);
		QVERIFY(first->isVisible());
		QVERIFY(second->isVisible());
		first->cancel();
		QVERIFY(!first->hasJob());
		QVERIFY(second->hasJob());
		QVERIFY(second->isVisible());
		QVERIFY(secondJob->running());
		const QPointer<TranscribeJob> firstJobStays(firstJob);
		const QPointer<TranscribeJob> secondJobStays(secondJob);
		second->cancel();
		QVERIFY(!second->hasJob());
		// Each window gave up its own job and only that one; neither job was
		// destroyed by the click itself, both go away through the event loop, and
		// no request of either was ever attempted.
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksNow);
		QCOMPARE(fake.requestCount(), 0);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(firstJobStays == nullptr && secondJobStays == nullptr,
			"a job survived deferred deletion");
		delete first;
		delete second;
		qDebug().noquote() << QStringLiteral("two triggers gave 2 windows and 2 "
			"jobs; %1 request(s) reached the fake sidecar").arg(fake.requestCount());
	}

	// The whole thing end to end, through the menu action's own path: a clip of
	// a sample track, the fake sidecar on a real port, the submit, one "done"
	// snapshot naming a hand-written 3-note .mid. finished(1) arrives, the window
	// hides, and the song has exactly one new instrument track named after the
	// AUDIO file plus one mixer channel of the same name - the job put them
	// there. The clip that was transcribed is left exactly as it was, and not
	// muted, and the tempo is untouched; the job polls at its own 500 ms.
	void a_real_done_snapshot_adds_one_track_and_hides_the_window()
	{
		using namespace lmms;
		using namespace lmms::ai;
		using namespace lmms::gui;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		// A .mid whose own name must not turn up anywhere in the song.
		const QString midiFile = dir.path() + "/sidecar_output.mid";
		QVERIFY(writeFile(midiFile, midiFileOf(threeNoteEvents())));
		const QString audioFile = dir.path() + "/take 03.wav";
		QVERIFY(writeWav(audioFile, 8820));

		Song* song = Engine::getSong();
		song->setTempo(144);

		SampleClip* clip = newClip(song);
		clip->setSampleFile(audioFile);
		QVERIFY(StemSplitProgressWindow::canSplitStems(clip));
		const ClipState clipBefore = clipState(clip);
		const QString sampleFile = clip->sampleFile();
		Track* clipTrack = clip->getTrack();

		// Everything the job may change, taken before it runs.
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());
		std::vector<Track*> tracks;
		for (Track* track : song->tracks())
		{
			tracks.push_back(track);
		}

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, doneSnapshot(midiFile), true, 0});

		QWidget parent;
		qputenv("LMMS_AI_SIDECAR_PORT", QByteArray::number(fake.port()));
		AudioToMidiProgressWindow* window =
			AudioToMidiProgressWindow::startAudioToMidi(clip, &parent);
		qunsetenv("LMMS_AI_SIDECAR_PORT");
		QVERIFY(window != nullptr);
		QVERIFY(window->isVisible());
		auto job = window->findChild<TranscribeJob*>();
		Q_CHECK_PTR(job);
		QCOMPARE(job->pollInterval(), 500); // the job's own, untouched here
		QCOMPARE(job->jobTimeout(), 300000);

		QVERIFY2(pumpUntil([job]() { return !job->running(); }, 8000),
			"the done snapshot never ended the job");

		// The window saw the job end and is through with it.
		QVERIFY(!window->isVisible());
		QVERIFY(!window->hasJob());
		QCOMPARE(fake.requestCount(), 2);
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore + 1);

		// Exactly one new track, appended, of the right kind, named after the
		// audio file - not after the .mid the sidecar wrote - with the notes the
		// job read out of it, in one clip.
		const auto& allTracks = song->tracks();
		Track* added = allTracks[tracksBefore];
		for (std::size_t i = 0; i < tracks.size(); ++i)
		{
			QCOMPARE(allTracks[i], tracks[i]);
		}
		QCOMPARE(int(added->type()), static_cast<int>(Track::Type::Instrument));
		QCOMPARE(added->name(), QString("take 03"));
		QVERIFY(added->name() != QString("sidecar_output"));
		QCOMPARE(added->numOfClips(), 1);
		auto instrumentTrack = static_cast<InstrumentTrack*>(added);
		QCOMPARE(QString::fromUtf8(
			instrumentTrack->instrument()->descriptor()->name),
			QStringLiteral("tripleoscillator"));

		// Exactly one new mixer channel, named like that track.
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
			channelsBefore + 1);
		QCOMPARE(instrumentTrack->mixerChannelModel()->value(), channelsBefore);
		QCOMPARE(Engine::mixer()->mixerChannel(channelsBefore)->m_name,
			QString("take 03"));

		// The clip that was transcribed is left exactly as it was - and it is
		// not muted, which is where this window differs from a stem split.
		QVERIFY2(clipState(clip) == clipBefore,
			"the clip the transcription was started for changed");
		QCOMPARE(clip->isMuted(), false);
		QCOMPARE(clip->sampleFile(), sampleFile);
		QVERIFY(clip->getTrack() == clipTrack);
		QCOMPARE(static_cast<int>(clipTrack->numOfClips()), 1);

		// The tempo of the song is never touched.
		QCOMPARE(int(song->getTempo()), 144);

		// No further status request after the job is over, and the window is
		// still the same object.
		pumpEventsFor(600);
		QCOMPARE(fake.requestCount(), 2);
		QCOMPARE(window->percentText(), QString("0%"));
		QCOMPARE(window->errorText(), QString());
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		qDebug().noquote() << QStringLiteral("the done snapshot over %1 added 1 "
			"track (\"%2\") and 1 channel, left the clip as it was and the tempo "
			"at %3 BPM, and the window hid after %4 requests")
			.arg(midiFile).arg(added->name()).arg(int(song->getTempo()))
			.arg(fake.requestCount());
		delete window;
	}

	// A job that ends without a single note adds no track at all - and hides the
	// window just the same, leaving the clip alone. A job that ends with the
	// sidecar's own failure shows that message unchanged and keeps the window
	// open with its job.
	void a_job_that_adds_nothing_still_hides_the_window()
	{
		using namespace lmms;
		using namespace lmms::ai;
		using namespace lmms::gui;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString midiFile = dir.path() + "/no_notes.mid";
		QVERIFY(writeFile(midiFile, midiFileOf(hex("00 FF 2F 00"))));
		const QString audioFile = dir.path() + "/quiet.wav";
		QVERIFY(writeWav(audioFile, 8820));

		Song* song = Engine::getSong();
		SampleClip* clip = newClip(song);
		clip->setSampleFile(audioFile);
		const ClipState clipBefore = clipState(clip);
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, doneSnapshot(midiFile), true, 0});

		qputenv("LMMS_AI_SIDECAR_PORT", QByteArray::number(fake.port()));
		AudioToMidiProgressWindow* window =
			AudioToMidiProgressWindow::startAudioToMidi(clip, nullptr);
		qunsetenv("LMMS_AI_SIDECAR_PORT");
		QVERIFY(window != nullptr);
		auto job = window->findChild<TranscribeJob*>();
		Q_CHECK_PTR(job);
		QVERIFY2(pumpUntil([job]() { return !job->running(); }, 8000),
			"the done snapshot never ended the job");

		QVERIFY(!window->isVisible());
		QVERIFY(!window->hasJob());
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()), channelsBefore);
		QVERIFY2(clipState(clip) == clipBefore,
			"the clip the transcription was started for changed");
		QCOMPARE(clip->isMuted(), false);

		// A failure of the sidecar itself: the job's own message - the sidecar's
		// message inside it - lands in the error line unchanged, and the window
		// stays open and keeps its job.
		FakeSidecar broken;
		QVERIFY(broken.ok());
		broken.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		broken.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"failed\","
			"\"progress\":0.4,\"error\":{\"message\":"
			"\"backend basicpitch is not installed\"}}", true, 0});
		qputenv("LMMS_AI_SIDECAR_PORT", QByteArray::number(broken.port()));
		AudioToMidiProgressWindow* failedWindow =
			AudioToMidiProgressWindow::startAudioToMidi(clip, nullptr);
		qunsetenv("LMMS_AI_SIDECAR_PORT");
		QVERIFY(failedWindow != nullptr);
		auto failedJob = failedWindow->findChild<TranscribeJob*>();
		Q_CHECK_PTR(failedJob);
		QVERIFY2(pumpUntil([failedJob]() { return !failedJob->running(); }, 8000),
			"the failed snapshot never ended the job");
		QCOMPARE(failedWindow->errorText(),
			QString("job j7 failed: backend basicpitch is not installed"));
		QVERIFY(failedWindow->isVisible());
		QVERIFY(failedWindow->hasJob());
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
		qDebug().noquote() << QStringLiteral("a job with no notes hid the window "
			"and added nothing; a failed job showed \"%1\" and stayed open")
			.arg(failedWindow->errorText());
		failedWindow->cancel();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		delete window;
		delete failedWindow;
	}

	// Through the menu item itself: the action of a clip that can be
	// transcribed, triggered, opens the window of a real job for the ABSOLUTE
	// path of the clip's shortened sample file - and adding or not triggering it
	// starts nothing.
	void the_menu_item_starts_the_job_of_the_clip_it_belongs_to()
	{
		using namespace lmms;
		using namespace lmms::ai;
		using namespace lmms::gui;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString audioFile = dir.path() + "/the take.wav";
		QVERIFY(writeWav(audioFile, 8820));

		Song* song = Engine::getSong();
		SampleClip* clip = newClip(song);
		clip->setSampleFile(audioFile);
		const int tracksBefore = static_cast<int>(song->tracks().size());

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"cancelled\","
			"\"progress\":0.5}", true, 0});

		QMenu menu;
		QWidget parent;
		AudioToMidiProgressWindow::addAudioToMidiAction(&menu, clip, &parent);
		QAction* item = audioToMidiItem(&menu);
		Q_CHECK_PTR(item);
		QCOMPARE(item->isEnabled(), true);
		QCOMPARE(fake.requestCount(), 0); // adding the item started nothing

		qputenv("LMMS_AI_SIDECAR_PORT", QByteArray::number(fake.port()));
		item->trigger();
		qunsetenv("LMMS_AI_SIDECAR_PORT");

		// The window the trigger opened: a child of the view-like parent, with
		// the job for the clip's absolute path.
		const QList<AudioToMidiProgressWindow*> windows =
			parent.findChildren<AudioToMidiProgressWindow*>();
		QCOMPARE(windows.count(), 1);
		AudioToMidiProgressWindow* window = windows.first();
		QVERIFY(window->isVisible());
		QVERIFY(window->hasJob());
		auto job = window->findChild<TranscribeJob*>();
		Q_CHECK_PTR(job);

		QVERIFY2(pumpUntil([job]() { return !job->running(); }, 8000),
			"the job never ended");
		QCOMPARE(fake.requestCount(), 2);
		const QByteArray submit = fake.request(0);
		QVERIFY2(submit.contains(PathUtil::toAbsolute(audioFile).toUtf8()),
			qPrintable(QStringLiteral("the submit did not name the absolute "
				"path of the clip's sample file: %1").arg(
				QString::fromUtf8(submit))));
		QVERIFY2(!submit.contains(clip->sampleFile().toUtf8())
			|| PathUtil::toAbsolute(audioFile) == audioFile,
			"the clip's shortened sample file reached the sidecar as it is");

		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
		QCOMPARE(clip->isMuted(), false);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		qDebug().noquote() << QStringLiteral("the item triggered a job for \"%1\" "
			"(%2 requests)").arg(PathUtil::toAbsolute(audioFile))
			.arg(fake.requestCount());
		delete window;
	}
};

QTEST_MAIN(AudioToMidiProgressWindowTest)

#include "AudioToMidiProgressWindowTest.moc"
