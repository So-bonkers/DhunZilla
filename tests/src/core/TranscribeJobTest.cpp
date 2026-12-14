/*
 * TranscribeJobTest.cpp - unit tests for lmms::ai::TranscribeJob against a
 *                         fake sidecar on 127.0.0.1 and hand-written .mid
 *                         fixtures in a temporary directory: what a terminal
 *                         snapshot does to the signal, and what a "done"
 *                         snapshot adds to the open song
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
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include <QtTest>

#include <algorithm>
#include <functional>
#include <tuple>
#include <vector>

#include <QCoreApplication>
#include <QByteArray>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPair>
#include <QQueue>
#include <QScopeGuard>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>

#include "AiJobRecords.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "Note.h"
#include "Song.h"
#include "Track.h"
#include "TranscribeJob.h"

namespace {

// The helpers below look at the engine's own types and at the job; every slot
// keeps its own using-declaration on top of these.
using namespace lmms;
using namespace lmms::ai;

// A fake AI sidecar: a QTcpServer on 127.0.0.1 on an OS-picked port that
// answers every request with the next canned response and records what it
// saw. The sidecar client processes events while it is out, so this fake runs
// in the test thread.
//
// The JSON fixtures are ordinary escaped C++ strings on purpose: raw string
// literals in this file break moc 5.15 (it stops emitting the meta-object of
// the QtTest class and the test then fails to link).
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
		// away, and close every connection while the members its lambdas
		// touch are still alive.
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

	//! Stops accepting new connections; connections already open stay.
	void stopListening() { m_server.close(); }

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
			// The request stays open and unanswered until the timer gets to
			// it: a client that armed its next request before this answer
			// would show a second request here.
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
// processing events until `condition` holds - never by resting, and never by
// an unbounded loop.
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

//! The whole content of a file, or nothing if it cannot be opened.
QByteArray readFile(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
	{
		return QByteArray();
	}
	return file.readAll();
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

// A whole one-track standard MIDI file holding these events.
//
// The delta time of an SMF event counts from the PREVIOUS event, not from the
// previous note's start, so the note events below are written that way: each
// note is turned off 96 ticks after it was turned on, and the next "note on"
// delta is only the distance further on - writing it as the distance from the
// previous note's start would shift every note after the first.
QByteArray midiFileOf(const QByteArray& events, quint16 division = 480, quint16 format = 1)
{
	QByteArray out = hex("4d546864") + bigEndian32(6)
		+ bigEndian16(format) + bigEndian16(1) + bigEndian16(division);
	out += hex("4d54726b") + bigEndian32(quint32(events.size()));
	out += events;
	return out;
}

//! Three notes on three different keys, each turned off again: 3 note-on and
//! note-off pairs, plus the end of track.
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

//! A file whose only track holds no note at all.
QByteArray noNoteEvents()
{
	return hex("00 FF 2F 00");
}

//! The three notes of threeNoteEvents(), on three different MIDI channels
//! (0, 5 and 11) instead of one: the same keys, the same ticks and the same
//! velocities, so the same clip must come out of it.
QByteArray threeChannelNoteEvents()
{
	return hex("00 90 3C 5A"   // on  60 ch 0  at tick 0
		"60 80 3C 40"         // off 60 ch 0  96 ticks later
		"30 95 40 5A"         // on  64 ch 5  48 ticks later, tick 144
		"60 85 40 40"         // off 64 ch 5  96 ticks later
		"78 9B 47 5A"         // on  71 ch 11 120 ticks later, tick 360
		"60 8B 47 40"         // off 71 ch 11 96 ticks later
		"00 FF 2F 00");       // end of track
}

//! One note, a single note-on and its note-off.
QByteArray oneNoteEvents()
{
	return hex("00 90 3C 5A 60 80 3C 40 00 FF 2F 00");
}

/**
	A file the MIDI reader still accepts and the importer of the song refuses.
	Its division is 1 - one tick per quarter note - and its only note starts at
	tick 100000000, the reader's own limit, which is still inside it. With no
	set tempo event the reader uses 120 BPM, so that tick is 50000000 seconds:
	far past the end the importer allows, so the importer refuses the list with
	its own message and adds nothing. The delta time 100000000 needs all four
	bytes of a variable-length number: AF D7 C2 00.
*/
QByteArray farAwayNoteEvents()
{
	return hex("AF D7 C2 00"   // 100000000 ticks after the start of the track
		"90 3C 5A"            // on 60, velocity 90
		"00 80 3C 40"         // off 60 at that same tick
		"00 FF 2F 00");       // end of track
}

//! A done snapshot in the shape the real sidecar answers: the MIDI file the
//! transcriber wrote is result.artifacts.midi, `raw_dir` really is null, and
//! the rest of that result object means nothing to this job.
QByteArray doneSnapshot(const QString& midiPath)
{
	static const QByteArray head = "{\"job_id\":\"j7\",\"backend\":\"basicpitch\","
		"\"task\":\"transcribe\",\"state\":\"done\",\"progress\":1.0,"
		"\"result\":{\"artifacts\":{\"midi\":\"";
	return head + midiPath.toUtf8() + "\"},\"raw_dir\":null,"
		"\"provenance_file\":\"/j/provenance.json\"}}";
}

QJsonObject parsedJson(const QByteArray& text)
{
	return QJsonDocument::fromJson(text).object();
}

//! The JSON object a recorded request sent as its body.
QJsonObject sentBody(const QByteArray& request)
{
	const int bodyStart = request.indexOf("\r\n\r\n") + 4;
	return parsedJson(request.mid(bodyStart));
}

//! A job against a sidecar that answers the submit and exactly one "done"
//! snapshot naming `midiFile`, with the three spies already attached. Only the
//! slots that repeat the same setup use this; the slot that shows the whole
//! done branch spells it out itself.
struct DoneRun
{
	DoneRun(const QString& midiFile, const QString& audioFile)
		: job(fake.port(), audioFile),
		  progressSpy(&job, &TranscribeJob::progress),
		  finishedSpy(&job, &TranscribeJob::finished),
		  failedSpy(&job, &TranscribeJob::failed)
	{
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, doneSnapshot(midiFile), true, 0});
		job.setPollInterval(5);
	}

	//! The job over - the same pump every other slot uses.
	bool run(int maxMs = 8000)
	{
		job.start();
		return pumpUntil([this]() { return !job.running(); }, maxMs);
	}

	FakeSidecar fake;
	TranscribeJob job;
	QSignalSpy progressSpy;
	QSignalSpy finishedSpy;
	QSignalSpy failedSpy;
};

//! The observable content of one clip note, as plain numbers.
struct NoteTicks
{
	int position;
	int length;
	int key;
	int volume;

	bool operator==(const NoteTicks& other) const = default;
	bool operator<(const NoteTicks& other) const
	{
		return std::tie(position, length, key, volume)
			< std::tie(other.position, other.length, other.key, other.volume);
	}
};

QString describe(const std::vector<NoteTicks>& notes)
{
	QString out;
	for (const auto& note : notes)
	{
		out += QString(" (%1,%2,%3,%4)").arg(note.position).arg(note.length)
			.arg(note.key).arg(note.volume);
	}
	return out;
}

//! The notes of the single clip of `track`, sorted - the order inside a clip is
//! LMMS's own, so a test compares the set and not the indices.
std::vector<NoteTicks> clipNotes(Track* track)
{
	Q_ASSERT(track != nullptr);
	Q_ASSERT(track->numOfClips() == 1);
	const auto& notes = static_cast<MidiClip*>(track->getClips().front())->notes();
	auto out = std::vector<NoteTicks>();
	for (const auto* note : notes)
	{
		out.push_back(NoteTicks{note->pos().getTicks(), note->length().getTicks(),
			note->key(), int(note->getVolume())});
	}
	std::sort(out.begin(), out.end());
	return out;
}

//! Empty when the single clip of `track` holds exactly `expected`, and a
//! description of the difference otherwise.
QByteArray noteMismatch(Track* track, const std::vector<NoteTicks>& expected)
{
	const auto got = clipNotes(track);
	if (got == expected)
	{
		return QByteArray();
	}
	return QStringLiteral("expected%1, got%2")
		.arg(describe(expected), describe(got)).toUtf8();
}

//! Everything of the song a job may be checked against: the very track objects
//! with their clip counts, the mixer channels with their names and volumes, and
//! the tempo.
struct SongSnapshot
{
	std::vector<Track*> tracks;
	std::vector<int> clipsPerTrack;
	std::vector<QString> channelNames;
	std::vector<float> channelVolumes;
	int channelCount = 0;
	int tempo = 0;
};

SongSnapshot snapshotSong(Song* song)
{
	auto out = SongSnapshot();
	for (Track* track : song->tracks())
	{
		out.tracks.push_back(track);
		out.clipsPerTrack.push_back(track->numOfClips());
	}
	out.channelCount = Engine::mixer()->numChannels();
	for (int channel = 0; channel < out.channelCount; ++channel)
	{
		MixerChannel* mixerChannel = Engine::mixer()->mixerChannel(channel);
		out.channelNames.push_back(mixerChannel->m_name);
		out.channelVolumes.push_back(mixerChannel->m_volumeModel.value());
	}
	out.tempo = int(song->getTempo());
	return out;
}

} // namespace

class TranscribeJobTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		using namespace lmms;
		// A test binary sits in <build>/tests and the plugins are in
		// <build>/plugins; PluginFactory only looks next to the executable.
		// Without this the added track silently gets a DummyInstrument instead
		// of the tripleoscillator plugin addNoteTrack() asks for.
		qputenv("LMMS_PLUGIN_DIR",
			(QCoreApplication::applicationDirPath() + "/../plugins").toUtf8());
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		using namespace lmms;
		Engine::destroy();
	}

	// start() sends nothing by itself; when its timer gets to it the body is
	// the transcribe job with the audio path exactly as given, the poll then
	// asks for the job id the submit answered, and a second start() does
	// nothing at all. A submit that fails ends the job with the client's own
	// message and never sends a status request.
	void submit_posts_the_transcribe_job()
	{
		using namespace lmms::ai;

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"cancelled\","
			"\"progress\":0.5}", true, 0});

		// A relative path with a "." and a ".." in it: it must reach the
		// sidecar untouched.
		const QString audioFile = "./sub dir/../song.wav";

		TranscribeJob job(fake.port(), audioFile);
		QCOMPARE(job.pollInterval(), 500);
		QCOMPARE(job.jobTimeout(), 300000);
		QVERIFY(!job.running());
		QCOMPARE(fake.requestCount(), 0); // the constructor sent nothing
		// Short polls, so the "nothing more happened" guards below are real.
		job.setPollInterval(50);

		QSignalSpy progressSpy(&job, &TranscribeJob::progress);
		QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
		QSignalSpy failedSpy(&job, &TranscribeJob::failed);

		job.start();
		QCOMPARE(fake.requestCount(), 0); // start() itself sends nothing
		QVERIFY(job.running());

		QVERIFY2(pumpUntil([&fake]() { return fake.requestCount() >= 2; }, 8000),
			"the submit or the status request never arrived");

		const QByteArray submit = fake.request(0);
		QVERIFY(submit.startsWith("POST /jobs HTTP/1.1\r\n"));
		QVERIFY(submit.toLower().contains("content-type: application/json"));
		const QJsonObject sent = sentBody(submit);
		const QStringList keys = sent.keys();
		QCOMPARE(keys.count(), 3);
		QVERIFY(keys.contains("backend"));
		QVERIFY(keys.contains("task"));
		QVERIFY(keys.contains("params"));
		QCOMPARE(sent.value("backend").toString(), QString("basicpitch"));
		QCOMPARE(sent.value("task").toString(), QString("transcribe"));
		const QJsonObject params = sent.value("params").toObject();
		QCOMPARE(static_cast<int>(params.keys().count()), 1);
		QVERIFY(params.keys() == QStringList({"audio_path"}));
		QCOMPARE(params.value("audio_path").toString(), audioFile);
		qDebug().noquote() << QStringLiteral("the submit body was: %1")
			.arg(QString::fromUtf8(QJsonDocument(sent).toJson(QJsonDocument::Compact)));

		// The status request uses the job id the submit answered.
		QVERIFY2(fake.request(1).startsWith("GET /jobs/j7 HTTP/1.1\r\n"),
			fake.request(1).constData());

		// A terminal snapshot: one signal, the job over, nothing more asked.
		QVERIFY(!job.running());
		QCOMPARE(finishedSpy.count(), 0);
		QCOMPARE(failedSpy.count(), 1);
		QCOMPARE(failedSpy.at(0).at(0).toString(), QString("job j7 cancelled"));
		QCOMPARE(progressSpy.count(), 0); // a terminal snapshot reports nothing

		job.start(); // already over: no second submit
		pumpEventsFor(600);
		QCOMPARE(fake.requestCount(), 2);
		QCOMPARE(failedSpy.count(), 1);
		QVERIFY(!job.running());

		// A submit that fails (a port nothing could ever listen on) ends the
		// job with submitJob's message, unchanged, and asks for nothing.
		TranscribeJob badJob(0, "song.wav");
		QSignalSpy badFinishedSpy(&badJob, &TranscribeJob::finished);
		QSignalSpy badFailedSpy(&badJob, &TranscribeJob::failed);
		badJob.start();
		QVERIFY2(pumpUntil([&badJob]() { return !badJob.running(); }, 8000),
			"the failed submit never ended the job");
		QCOMPARE(badFinishedSpy.count(), 0);
		QCOMPARE(badFailedSpy.count(), 1);
		QCOMPARE(badFailedSpy.at(0).at(0).toString(),
			QString("invalid sidecar port 0"));
		QCOMPARE(fake.requestCount(), 2); // nothing at all reached the sidecar
		QVERIFY(!badJob.running());

		// A 202 whose body names no usable job id, and one that is not a JSON
		// object at all: again the client's own message, and no status request.
		struct Case
		{
			QByteArray submitBody;
			QString message;
		};
		const QList<Case> cases = {
			{"{\"job_id\":\"\"}", "missing job_id in /jobs"},
			{"[1,2,3]", "invalid JSON from /jobs"},
		};
		for (const Case& testCase : cases)
		{
			FakeSidecar other;
			QVERIFY(other.ok());
			other.enqueue({202, testCase.submitBody, true, 0});

			TranscribeJob otherJob(other.port(), "song.wav");
			otherJob.setPollInterval(50);
			QSignalSpy otherFinishedSpy(&otherJob, &TranscribeJob::finished);
			QSignalSpy otherFailedSpy(&otherJob, &TranscribeJob::failed);
			otherJob.start();
			QVERIFY2(pumpUntil([&otherJob]() { return !otherJob.running(); }, 8000),
				"the unusable submit answer never ended the job");
			QCOMPARE(otherFinishedSpy.count(), 0);
			QCOMPARE(otherFailedSpy.count(), 1);
			QCOMPARE(otherFailedSpy.at(0).at(0).toString(), testCase.message);
			QCOMPARE(other.requestCount(), 1); // no status request was ever sent
		}

		// A POST the sidecar answers HTTP 400 to: its own message, and the
		// status request is never asked for.
		{
			FakeSidecar other;
			QVERIFY(other.ok());
			other.enqueue({400, "{\"error\":{\"code\":\"bad_input\","
				"\"message\":\"no such file\"}}", true, 0});

			TranscribeJob otherJob(other.port(), "missing.wav");
			otherJob.setPollInterval(50);
			QSignalSpy otherFinishedSpy(&otherJob, &TranscribeJob::finished);
			QSignalSpy otherFailedSpy(&otherJob, &TranscribeJob::failed);
			otherJob.start();
			QVERIFY2(pumpUntil([&otherJob]() { return !otherJob.running(); }, 8000),
				"the rejected POST never ended the job");
			QCOMPARE(otherFinishedSpy.count(), 0);
			QCOMPARE(otherFailedSpy.count(), 1);
			QCOMPARE(otherFailedSpy.at(0).at(0).toString(),
				QString("bad_input: no such file"));
			QCOMPARE(other.requestCount(), 1);
		}
	}

	// Only a snapshot that is not terminal and carries a JSON number reports
	// progress: times 100, clamped into 0..100 and only then converted, so an
	// absurd value cannot overflow. A null, missing or non-number progress
	// reports nothing, an unknown state keeps the job going, and a full done
	// shaped result with state "running" does not finish it.
	void progress_percent_from_the_snapshot()
	{
		using namespace lmms::ai;

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		const QList<QByteArray> snapshots = {
			"{\"job_id\":\"j7\",\"state\":\"queued\",\"progress\":null}",
			"{\"job_id\":\"j7\",\"state\":\"running\",\"progress\":0}",
			"{\"job_id\":\"j7\",\"state\":\"running\",\"progress\":\"50%\"}",
			"{\"job_id\":\"j7\",\"state\":\"running\"}",
			"{\"job_id\":\"j7\",\"state\":\"running\",\"progress\":0.4,"
				"\"result\":{\"artifacts\":{\"midi\":\"/does/not/exist/x.mid\"},"
				"\"raw_dir\":null}}",
			"{\"job_id\":\"j7\",\"state\":\"running\",\"progress\":0.999}",
			"{\"job_id\":\"j7\",\"state\":\"running\",\"progress\":1}",
			"{\"job_id\":\"j7\",\"state\":\"running\",\"progress\":1.5}",
			"{\"job_id\":\"j7\",\"state\":\"running\",\"progress\":-0.5}",
			"{\"job_id\":\"j7\",\"state\":\"running\",\"progress\":1e18}",
			"{\"job_id\":\"j7\",\"state\":\"cancelling\",\"progress\":1e300}",
			"{\"job_id\":\"j7\",\"state\":\"running\",\"progress\":-1e300}",
			"{\"job_id\":\"j7\",\"progress\":0.75}", // no state at all
			"{\"job_id\":\"j7\",\"state\":\"working\",\"progress\":0.75}",
			"{\"job_id\":\"j7\",\"state\":\"cancelled\",\"progress\":1}",
		};
		for (const QByteArray& snapshot : snapshots)
		{
			fake.enqueue({200, snapshot, true, 0});
		}

		TranscribeJob job(fake.port(), "song.wav");
		job.setPollInterval(5);
		QSignalSpy progressSpy(&job, &TranscribeJob::progress);
		QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
		QSignalSpy failedSpy(&job, &TranscribeJob::failed);

		job.start();
		QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 20000),
			"the cancelled snapshot never ended the job");

		// In the order of the snapshots above: a null, a "50%" and a missing
		// progress emit nothing at all, and the last snapshot is terminal.
		const QList<int> expected = {0, 40, 99, 100, 100, 0, 100, 100, 0, 75, 75};
		QCOMPARE(progressSpy.count(), static_cast<int>(expected.size()));
		QStringList reported;
		for (int i = 0; i < expected.size(); ++i)
		{
			QCOMPARE(progressSpy.at(i).count(), 1);
			QCOMPARE(progressSpy.at(i).at(0).toInt(), expected[i]);
			reported << QString::number(progressSpy.at(i).at(0).toInt());
		}
		qDebug().noquote() << QStringLiteral("the percents in order were: %1")
			.arg(reported.join(", "));
		QCOMPARE(finishedSpy.count(), 0);
		QCOMPARE(failedSpy.count(), 1);
		QCOMPARE(failedSpy.at(0).at(0).toString(), QString("job j7 cancelled"));
		// One submit plus one request per snapshot, and the job is over.
		QCOMPARE(fake.requestCount(), 1 + static_cast<int>(snapshots.size()));
		QVERIFY(!job.running());
	}

	// A status request the sidecar rejected: exactly its message, nothing
	// added to the song, no further request. The same for a snapshot whose
	// state is failed or cancelled, and for a port that stopped answering.
	void failed_job_reports_the_sidecar_message()
	{
		using namespace lmms;
		using namespace lmms::ai;

		Song* song = Engine::getSong();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());
		const int tempoBefore = int(song->getTempo());

		// The sidecar rejected the status request.
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({500, "{\"error\":{\"code\":\"backend_down\","
				"\"message\":\"basicpitch is not running\",\"retryable\":false}}",
				true, 0});

			TranscribeJob job(fake.port(), "song.wav");
			job.setPollInterval(50);
			QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
			QSignalSpy failedSpy(&job, &TranscribeJob::failed);
			job.start();
			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				"the rejected status request never ended the job");

			QCOMPARE(finishedSpy.count(), 0);
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(failedSpy.at(0).at(0).toString(),
				QString("backend_down: basicpitch is not running"));
			QVERIFY(!job.running());
			QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
			QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
				channelsBefore);

			pumpEventsFor(600);
			QCOMPARE(fake.requestCount(), 2); // nothing was asked again
			QCOMPARE(failedSpy.count(), 1);
		}

		// A 404 whose body is not an error object: the client's own message,
		// naming the path of the request.
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({404, "{\"detail\":\"gone\"}", true, 0});

			TranscribeJob job(fake.port(), "song.wav");
			job.setPollInterval(50);
			QSignalSpy failedSpy(&job, &TranscribeJob::failed);
			job.start();
			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				"the 404 never ended the job");
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(failedSpy.at(0).at(0).toString(),
				QString("HTTP 404 from /jobs/j7"));
			QCOMPARE(fake.requestCount(), 2);
		}

		// A snapshot whose state is terminal: the state decides, and a result
		// object in it does not turn a failure into a success.
		struct Case
		{
			QByteArray snapshot;
			QString message;
		};
		const QList<Case> cases = {
			{"{\"job_id\":\"j7\",\"state\":\"failed\",\"error\":{\"code\":"
				"\"model\",\"message\":\"model not downloaded\",\"retryable\":"
				"false}}", "job j7 failed: model not downloaded"},
			{"{\"job_id\":\"j7\",\"state\":\"failed\",\"error\":\"boom\"}",
				"job j7 failed"},
			{"{\"job_id\":\"j7\",\"state\":\"failed\",\"error\":{\"code\":"
				"\"model\",\"message\":7}}", "job j7 failed"},
			{"{\"job_id\":\"j7\",\"state\":\"failed\"}", "job j7 failed"},
			{"{\"job_id\":\"j7\",\"state\":\"failed\",\"result\":{\"artifacts\":"
				"{\"midi\":\"/does/not/exist/x.mid\"}}}", "job j7 failed"},
			{"{\"job_id\":\"j7\",\"state\":\"cancelled\"}", "job j7 cancelled"},
		};
		for (const Case& testCase : cases)
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({200, testCase.snapshot, true, 0});

			TranscribeJob job(fake.port(), "song.wav");
			job.setPollInterval(50);
			QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
			QSignalSpy failedSpy(&job, &TranscribeJob::failed);
			job.start();
			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				qPrintable(QStringLiteral("snapshot %1 never ended the job")
					.arg(QString::fromUtf8(testCase.snapshot))));

			QCOMPARE(finishedSpy.count(), 0);
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(failedSpy.at(0).at(0).toString(), testCase.message);
			QCOMPARE(fake.requestCount(), 2);
			QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
			QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
				channelsBefore);
			qDebug().noquote() << QStringLiteral("%1 -> %2")
				.arg(QString::fromUtf8(testCase.snapshot))
				.arg(failedSpy.at(0).at(0).toString());

			// One terminal signal per job: a later start() asks for nothing.
			job.start();
			pumpEventsFor(200);
			QCOMPARE(fake.requestCount(), 2);
			QCOMPARE(failedSpy.count(), 1);
			QVERIFY(!job.running());
		}

		// Nothing listening any more when the poll goes out.
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"running\","
				"\"progress\":0.5}", true, 0});

			TranscribeJob job(fake.port(), "song.wav");
			job.setPollInterval(200);
			QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
			QSignalSpy failedSpy(&job, &TranscribeJob::failed);
			job.start();
			QVERIFY2(pumpUntil([&fake]() { return fake.requestCount() >= 1; },
				8000), "the submit never arrived");
			const int port = fake.port();
			fake.stopListening(); // the sidecar is gone for the next request

			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				"the unreachable status request never ended the job");
			QCOMPARE(finishedSpy.count(), 0);
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(failedSpy.at(0).at(0).toString(),
				QString("cannot reach http://127.0.0.1:%1/jobs/j7").arg(port));
			QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
		}

		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()), channelsBefore);
		QCOMPARE(int(song->getTempo()), tempoBefore);
	}

	// A real done snapshot over a hand-written 3-note .mid: finished(1) - one
	// track, never a note count - exactly one new instrument track appended
	// after the track that was already there, named after the AUDIO file and not
	// after the .mid, one mixer channel of its own with that same name, one clip
	// at position 0 holding the three notes as the whole ticks of the song's own
	// tempo of 144 BPM, and the tempo, that track and those channels unchanged.
	// A start() afterwards adds no second track.
	void the_done_snapshot_adds_one_note_track()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		// A .mid whose own name must not turn up anywhere in the song.
		const QString midiFile = dir.path() + "/sidecar_output.mid";
		QVERIFY(writeFile(midiFile, midiFileOf(threeNoteEvents())));
		const QByteArray midiBefore = readFile(midiFile);
		QVERIFY(!midiBefore.isEmpty());

		Song* song = Engine::getSong();
		// 192 ticks per bar at 144 BPM is 115.2 ticks per second; the job and
		// the importer of the song use exactly this tempo and never touch it.
		song->setTempo(144);

		// Something already in the song, which must keep its place, its name,
		// its clip count and its channel settings.
		Track* kept = Track::create(Track::Type::Pattern, song);
		QVERIFY(kept != nullptr);
		kept->setName("keep me");
		// A mixer channel with a setting out of the ordinary, so that "the
		// channels that were there keep their settings" checks a real value.
		const int keptChannel = Engine::mixer()->createChannel();
		MixerChannel* keptMixerChannel = Engine::mixer()->mixerChannel(keptChannel);
		keptMixerChannel->m_name = "the old channel";
		keptMixerChannel->m_volumeModel.setValue(0.25f);

		const auto before = snapshotSong(song);
		QCOMPARE(int(song->getTempo()), 144);

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, doneSnapshot(midiFile), true, 0});

		// The audio file is only ever named here, never opened; its base name is
		// what the new track and its channel are called.
		TranscribeJob job(fake.port(), "/j/take 03.wav");
		job.setPollInterval(5);
		QSignalSpy progressSpy(&job, &TranscribeJob::progress);
		QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
		QSignalSpy failedSpy(&job, &TranscribeJob::failed);
		job.start();
		QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
			"the done snapshot never ended the job");

		QCOMPARE(failedSpy.count(), 0);
		QCOMPARE(finishedSpy.count(), 1);
		// Three notes went in, ONE track came out.
		QCOMPARE(finishedSpy.at(0).at(0).toInt(), 1);
		QCOMPARE(progressSpy.count(), 0); // the done snapshot reports nothing
		QCOMPARE(fake.requestCount(), 2);
		QVERIFY(!job.running());
		qDebug().noquote() << QStringLiteral("the real done snapshot over %1 "
			"added %2 track for the audio file \"/j/take 03.wav\" at %3 BPM")
			.arg(midiFile).arg(finishedSpy.at(0).at(0).toInt()).arg(144);

		// Exactly one new track, appended after every track that was there, and
		// those keep their very identity and their clip counts.
		const auto& tracks = song->tracks();
		QCOMPARE(static_cast<int>(tracks.size()),
			static_cast<int>(before.tracks.size()) + 1);
		for (std::size_t i = 0; i < before.tracks.size(); ++i)
		{
			QCOMPARE(tracks[i], before.tracks[i]);
			QCOMPARE(tracks[i]->numOfClips(), before.clipsPerTrack[i]);
		}
		Track* added = tracks[before.tracks.size()];
		QVERIFY(added != kept);
		QCOMPARE(int(added->type()), static_cast<int>(Track::Type::Instrument));
		// named after the audio file, and NOT after the .mid the sidecar wrote
		QCOMPARE(added->name(), QString("take 03"));
		QVERIFY(added->name() != QString("sidecar_output"));

		// The instrument is the one addNoteTrack() gives it, really loaded.
		auto instrumentTrack = static_cast<InstrumentTrack*>(added);
		QCOMPARE(QString::fromUtf8(instrumentTrack->instrument()->descriptor()->name),
			QStringLiteral("tripleoscillator"));

		// Exactly one new mixer channel, at the end of the channel list, with the
		// track's own name, and that track is routed to it.
		const int newChannel = before.channelCount;
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()), newChannel + 1);
		QVERIFY(instrumentTrack->mixerChannelModel()->value() != 0);
		QCOMPARE(instrumentTrack->mixerChannelModel()->value(), newChannel);
		QCOMPARE(Engine::mixer()->mixerChannel(newChannel)->m_name,
			QString("take 03"));
		// Every channel that was there keeps its name and its volume.
		for (int channel = 0; channel < before.channelCount; ++channel)
		{
			MixerChannel* old = Engine::mixer()->mixerChannel(channel);
			QCOMPARE(old->m_name, before.channelNames[channel]);
			QCOMPARE(old->m_volumeModel.value(), before.channelVolumes[channel]);
		}

		// Exactly one clip, at position 0, holding all three notes: MIDI
		// division 480 at the default tempo is a tick per 1/960 s, so the notes
		// start at 0 s, 0.15 s and 0.375 s and are each 0.1 s long - 115.2 ticks
		// per second makes that (0,12), (17,12) and (43,12), and the velocity 90
		// of 127 becomes volume 71.
		QCOMPARE(added->numOfClips(), 1);
		QCOMPARE(added->getClips().front()->startPosition().getTicks(), 0);
		const auto expected = std::vector<NoteTicks>{
			{0, 12, 60, 71}, {17, 12, 64, 71}, {43, 12, 71, 71}};
		const auto mismatch = noteMismatch(added, expected);
		QVERIFY2(mismatch.isEmpty(), mismatch.constData());

		// The tempo of the song is never changed, and what was already there is
		// exactly what it was.
		QCOMPARE(int(song->getTempo()), 144);
		QCOMPARE(kept->name(), QString("keep me"));
		QCOMPARE(kept->numOfClips(), 0);
		QCOMPARE(keptMixerChannel->m_name, QString("the old channel"));
		QCOMPARE(keptMixerChannel->m_volumeModel.value(), 0.25f);
		QCOMPARE(readFile(midiFile), midiBefore); // the .mid is only ever read

		// One terminal signal per job, and no second track: a start() after the
		// job ended - and one from inside the finished() slot, see the slot with
		// that name - asks for nothing and adds nothing.
		const int tracksAfter = static_cast<int>(song->tracks().size());
		const int channelsAfter = static_cast<int>(Engine::mixer()->numChannels());
		job.start();
		pumpEventsFor(600);
		QCOMPARE(fake.requestCount(), 2);
		QCOMPARE(finishedSpy.count(), 1);
		QCOMPARE(failedSpy.count(), 0);
		QVERIFY(!job.running());
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksAfter);
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()), channelsAfter);
	}

	// The same .mid at a second song tempo lands on other whole ticks: the
	// importer converts the seconds at the tempo the song has at that moment -
	// 72 ticks per second at 90 BPM - and the job changes no tempo itself.
	void the_same_midi_at_a_second_song_tempo()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString midiFile = dir.path() + "/sidecar_output.mid";
		QVERIFY(writeFile(midiFile, midiFileOf(threeNoteEvents())));

		Song* song = Engine::getSong();
		song->setTempo(90);
		const auto before = snapshotSong(song);

		DoneRun run(midiFile, "/j/take 03.wav");
		QVERIFY(run.fake.ok());
		QVERIFY2(run.run(), "the done snapshot never ended the job");

		QCOMPARE(run.failedSpy.count(), 0);
		QCOMPARE(run.finishedSpy.count(), 1);
		QCOMPARE(run.finishedSpy.at(0).at(0).toInt(), 1);

		Track* added = song->tracks()[before.tracks.size()];
		QCOMPARE(added->name(), QString("take 03"));
		QCOMPARE(added->numOfClips(), 1);
		// 0 s, 0.15 s and 0.375 s at 72 ticks per second, 0.1 s long: (0,7),
		// (11,7) and (27,7) - the very same file, other ticks.
		const auto expected = std::vector<NoteTicks>{
			{0, 7, 60, 71}, {11, 7, 64, 71}, {27, 7, 71, 71}};
		const auto mismatch = noteMismatch(added, expected);
		QVERIFY2(mismatch.isEmpty(), mismatch.constData());
		qDebug().noquote() << QStringLiteral("the same .mid at %1 BPM gave%2")
			.arg(90).arg(describe(clipNotes(added)));

		QCOMPARE(int(song->getTempo()), 90); // the job never changed it
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
			before.channelCount + 1);
	}

	// The notes of every MIDI channel of the file end up in the ONE clip of the
	// ONE added track: MidiFileNote::channel means nothing to an LMMS note, so
	// three channels give the same clip three notes on channel 0 would.
	void notes_of_three_midi_channels_become_one_clip()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString midiFile = dir.path() + "/three_channels.mid";
		QVERIFY(writeFile(midiFile, midiFileOf(threeChannelNoteEvents())));

		Song* song = Engine::getSong();
		song->setTempo(144);
		const auto before = snapshotSong(song);

		DoneRun run(midiFile, "three channels.wav");
		QVERIFY(run.fake.ok());
		QVERIFY2(run.run(), "the done snapshot never ended the job");

		QCOMPARE(run.finishedSpy.count(), 1);
		QCOMPARE(run.finishedSpy.at(0).at(0).toInt(), 1); // one track, not one per channel
		QCOMPARE(run.failedSpy.count(), 0);

		const auto& tracks = song->tracks();
		QCOMPARE(static_cast<int>(tracks.size()),
			static_cast<int>(before.tracks.size()) + 1);
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
			before.channelCount + 1);
		Track* added = tracks[before.tracks.size()];
		QCOMPARE(added->numOfClips(), 1);
		const auto expected = std::vector<NoteTicks>{
			{0, 12, 60, 71}, {17, 12, 64, 71}, {43, 12, 71, 71}};
		const auto mismatch = noteMismatch(added, expected);
		QVERIFY2(mismatch.isEmpty(), mismatch.constData());
		qDebug().noquote() << QStringLiteral("the channels 0, 5 and 11 of %1 all "
			"landed in the one clip of the track \"%2\" as%3")
			.arg(midiFile, added->name()).arg(describe(clipNotes(added)));
	}

	// A second job adds a second full set: its own track after the first one and
	// its own new mixer channel, each named after its own audio file, and the
	// track of the first job keeps its identity, its name and its clip.
	void a_second_job_adds_a_second_track()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString midiFile = dir.path() + "/sidecar_output.mid";
		QVERIFY(writeFile(midiFile, midiFileOf(threeNoteEvents())));

		Song* song = Engine::getSong();
		song->setTempo(144);
		const auto before = snapshotSong(song);

		DoneRun first(midiFile, "first take.wav");
		QVERIFY(first.fake.ok());
		QVERIFY2(first.run(), "the first done snapshot never ended the job");
		QCOMPARE(first.finishedSpy.count(), 1);
		QCOMPARE(first.finishedSpy.at(0).at(0).toInt(), 1);

		const int afterFirst = static_cast<int>(song->tracks().size());
		QCOMPARE(afterFirst, static_cast<int>(before.tracks.size()) + 1);
		Track* firstTrack = song->tracks()[before.tracks.size()];
		QCOMPARE(firstTrack->name(), QString("first take"));

		DoneRun second(midiFile, "second take.wav");
		QVERIFY(second.fake.ok());
		QVERIFY2(second.run(), "the second done snapshot never ended the job");
		QCOMPARE(second.finishedSpy.count(), 1);
		QCOMPARE(second.finishedSpy.at(0).at(0).toInt(), 1);

		const auto& tracks = song->tracks();
		QCOMPARE(static_cast<int>(tracks.size()),
			static_cast<int>(before.tracks.size()) + 2);
		// the first job's track is still the very same object, still with its
		// one clip, and the older tracks are untouched
		for (std::size_t i = 0; i < before.tracks.size(); ++i)
		{
			QCOMPARE(tracks[i], before.tracks[i]);
			QCOMPARE(tracks[i]->numOfClips(), before.clipsPerTrack[i]);
		}
		QCOMPARE(tracks[before.tracks.size()], firstTrack);
		QCOMPARE(firstTrack->numOfClips(), 1);
		QCOMPARE(firstTrack->name(), QString("first take"));

		Track* secondTrack = tracks[afterFirst];
		QCOMPARE(secondTrack->name(), QString("second take"));
		QCOMPARE(secondTrack->numOfClips(), 1);
		// each job got its own new channel, at the end of the list, named for it
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
			before.channelCount + 2);
		QCOMPARE(static_cast<InstrumentTrack*>(firstTrack)->mixerChannelModel()->value(),
			before.channelCount);
		QCOMPARE(static_cast<InstrumentTrack*>(secondTrack)->mixerChannelModel()->value(),
			before.channelCount + 1);
		QCOMPARE(Engine::mixer()->mixerChannel(before.channelCount)->m_name,
			QString("first take"));
		QCOMPARE(Engine::mixer()->mixerChannel(before.channelCount + 1)->m_name,
			QString("second take"));
		const auto expected = std::vector<NoteTicks>{
			{0, 12, 60, 71}, {17, 12, 64, 71}, {43, 12, 71, 71}};
		QVERIFY2(noteMismatch(firstTrack, expected).isEmpty(),
			noteMismatch(firstTrack, expected).constData());
		QVERIFY2(noteMismatch(secondTrack, expected).isEmpty(),
			noteMismatch(secondTrack, expected).constData());
		qDebug().noquote() << QStringLiteral("two jobs gave the tracks \"%1\" and "
			"\"%2\" on channels %3 and %4").arg(firstTrack->name(),
			secondTrack->name()).arg(before.channelCount)
			.arg(before.channelCount + 1);
	}

	// The track is named after the audio file the constructor was given, exactly
	// as baseName() cuts it: "take 03.wav" is "take 03" and "take.02.wav" is
	// "take" - the cut is at the FIRST dot - while ".hidden.wav", a path whose
	// last component ends in "/" and an empty path have no usable base name at
	// all and get the name "transcription", which the importer accepts.
	void the_track_name_comes_from_the_audio_file()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		// One note, so the clip proves nothing about the name; a .mid whose name
		// differs from every expected track name.
		const QString midiFile = dir.path() + "/sidecar_output.mid";
		QVERIFY(writeFile(midiFile, midiFileOf(oneNoteEvents())));

		Song* song = Engine::getSong();
		song->setTempo(120);

		struct Case
		{
			QString audioFile;
			QString expectedName;
		};
		const QList<Case> cases = {
			{"/j/take 03.wav", "take 03"},
			{"take.02.wav", "take"},
			{".hidden.wav", "transcription"},
			{"/j/sub dir/", "transcription"},
			{QString(), "transcription"},
		};
		for (const Case& testCase : cases)
		{
			const auto before = snapshotSong(song);

			DoneRun run(midiFile, testCase.audioFile);
			QVERIFY(run.fake.ok());
			QVERIFY2(run.run(), qPrintable(QStringLiteral("the audio file \"%1\" "
				"never ended the job").arg(testCase.audioFile)));

			QCOMPARE(run.finishedSpy.count(), 1);
			QCOMPARE(run.finishedSpy.at(0).at(0).toInt(), 1);
			QCOMPARE(run.failedSpy.count(), 0);

			const auto& tracks = song->tracks();
			QCOMPARE(static_cast<int>(tracks.size()),
				static_cast<int>(before.tracks.size()) + 1);
			Track* added = tracks[before.tracks.size()];
			QCOMPARE(added->name(), testCase.expectedName);
			QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
				before.channelCount + 1);
			// the track's own new channel carries the same name
			const int newChannel = before.channelCount;
			QCOMPARE(static_cast<InstrumentTrack*>(added)
				->mixerChannelModel()->value(), newChannel);
			QCOMPARE(Engine::mixer()->mixerChannel(newChannel)->m_name,
				testCase.expectedName);
			// never the name of the MIDI file the sidecar wrote
			QVERIFY(added->name() != QString("sidecar_output"));

			qDebug().noquote() << QStringLiteral("the audio file \"%1\" named the "
				"track and its channel \"%2\"").arg(testCase.audioFile,
				added->name());
		}
	}

	// A .mid the MIDI reader accepts but the importer of the song refuses: the
	// job is over with the importer's message exactly as it is - not prefixed,
	// not reworded - and nothing at all is in the song: no track, no channel, no
	// clip, and the tempo untouched.
	void a_midi_file_the_importer_refuses_fails_the_job()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString midiFile = dir.path() + "/far_away.mid";
		// Division 1 and one note at tick 100000000: readMidiNotes() still takes
		// that (50000000 seconds at its default tempo), addNoteTrack() does not.
		QVERIFY(writeFile(midiFile, midiFileOf(farAwayNoteEvents(), 1)));
		const QByteArray midiBefore = readFile(midiFile);

		Song* song = Engine::getSong();
		song->setTempo(120);
		const auto before = snapshotSong(song);

		DoneRun run(midiFile, "far away.wav");
		QVERIFY(run.fake.ok());
		QVERIFY2(run.run(), "the refused note list never ended the job");

		QCOMPARE(run.finishedSpy.count(), 0);
		QCOMPARE(run.failedSpy.count(), 1);
		QCOMPARE(run.failedSpy.at(0).at(0).toString(),
			QString("note 1 is too far into the song"));
		QVERIFY(!run.job.running());
		qDebug().noquote() << QStringLiteral("%1 ended with: %2").arg(midiFile)
			.arg(run.failedSpy.at(0).at(0).toString());

		// Nothing was added: not a track, not a clip, not a channel, and every
		// track and channel that was there is still the same one.
		const auto& tracks = song->tracks();
		QCOMPARE(static_cast<int>(tracks.size()),
			static_cast<int>(before.tracks.size()));
		for (std::size_t i = 0; i < before.tracks.size(); ++i)
		{
			QCOMPARE(tracks[i], before.tracks[i]);
			QCOMPARE(tracks[i]->numOfClips(), before.clipsPerTrack[i]);
		}
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
			before.channelCount);
		for (int channel = 0; channel < before.channelCount; ++channel)
		{
			MixerChannel* old = Engine::mixer()->mixerChannel(channel);
			QCOMPARE(old->m_name, before.channelNames[channel]);
			QCOMPARE(old->m_volumeModel.value(), before.channelVolumes[channel]);
		}
		QCOMPARE(int(song->getTempo()), before.tempo);
		QCOMPARE(readFile(midiFile), midiBefore);

		// One terminal signal: nothing is asked or added afterwards either.
		run.job.start();
		pumpEventsFor(600);
		QCOMPARE(run.fake.requestCount(), 2);
		QCOMPARE(run.failedSpy.count(), 1);
		QCOMPARE(static_cast<int>(song->tracks().size()),
			static_cast<int>(before.tracks.size()));
	}

	// A start() from INSIDE the finished() slot: "was this job ever started"
	// outlives running(), so that start() sends no submit and no second
	// signal, adds no second track, and the same for a start() from inside a
	// failed() slot, which adds nothing at all.
	void start_from_inside_a_terminal_slot_sends_nothing()
	{
		using namespace lmms::ai;

		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"cancelled\"}",
				true, 0});

			TranscribeJob job(fake.port(), "song.wav");
			job.setPollInterval(5);
			QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
			QSignalSpy failedSpy(&job, &TranscribeJob::failed);

			// The listener outlives the job, so this runs from inside the
			// emit, at a moment when running() is already false again.
			QObject listener;
			bool runningInsideSlot = true;
			connect(&job, &TranscribeJob::failed, &listener,
				[&job, &runningInsideSlot](const QString&)
				{
					runningInsideSlot = job.running();
					job.start();
				});

			job.start();
			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				"the cancelled snapshot never ended the job");
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(finishedSpy.count(), 0);
			QVERIFY2(!runningInsideSlot,
				"running() was still true when failed() was delivered");

			pumpEventsFor(600);
			QCOMPARE(fake.requestCount(), 2); // no submit from that start()
			QCOMPARE(failedSpy.count(), 1);
			QVERIFY(!job.running());
		}

		{
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QString midiFile = dir.path() + "/one.mid";
			QVERIFY(writeFile(midiFile, midiFileOf(oneNoteEvents())));

			lmms::Song* song = lmms::Engine::getSong();
			const int tracksBefore = static_cast<int>(song->tracks().size());
			const int channelsBefore = static_cast<int>(lmms::Engine::mixer()->numChannels());

			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({200, doneSnapshot(midiFile), true, 0});

			TranscribeJob job(fake.port(), "one note.wav");
			job.setPollInterval(5);
			QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
			QSignalSpy failedSpy(&job, &TranscribeJob::failed);

			QObject listener;
			bool runningInsideSlot = true;
			connect(&job, &TranscribeJob::finished, &listener,
				[&job, &runningInsideSlot](int)
				{
					runningInsideSlot = job.running();
					job.start();
				});

			job.start();
			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				"the done snapshot never ended the job");
			QCOMPARE(finishedSpy.count(), 1);
			QCOMPARE(finishedSpy.at(0).at(0).toInt(), 1);
			QCOMPARE(failedSpy.count(), 0);
			QVERIFY2(!runningInsideSlot,
				"running() was still true when finished() was delivered");

			// The track of this job is there, and the start() that ran from
			// inside the finished() slot added no second one.
			QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore + 1);
			QCOMPARE(static_cast<int>(lmms::Engine::mixer()->numChannels()),
				channelsBefore + 1);

			pumpEventsFor(600);
			QCOMPARE(fake.requestCount(), 2); // no submit from that start()
			QCOMPARE(finishedSpy.count(), 1);
			QVERIFY(!job.running());
			QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore + 1);
			QCOMPARE(static_cast<int>(lmms::Engine::mixer()->numChannels()),
				channelsBefore + 1);
			QCOMPARE(song->tracks()[tracksBefore]->name(), QString("one note"));
			QCOMPARE(song->tracks()[tracksBefore]->numOfClips(), 1);
		}
	}

	// A "done" snapshot whose artifacts.midi is not an absolute path ends the
	// job naming that value exactly as it was sent, before the path is opened
	// anywhere. The working directory is a directory that DOES hold a readable
	// .mid - three notes and all - so an implementation that resolved the
	// relative path against it would end with finished(3).
	void a_relative_midi_path_names_it_and_reads_nothing()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString midiFile = dir.path() + "/incwd.mid";
		const QString subDirectory = dir.path() + "/sub";
		QVERIFY(QDir().mkpath(subDirectory));
		QVERIFY(writeFile(midiFile, midiFileOf(threeNoteEvents())));
		QVERIFY(writeFile(subDirectory + "/incwd.mid",
			midiFileOf(threeNoteEvents())));

		// The CWD holds that .mid, and it goes back whatever this slot does.
		const QString workingDirectoryBefore = QDir::currentPath();
		QVERIFY(QDir::setCurrent(dir.path()));
		const auto workingDirectoryGuard = qScopeGuard(
			[workingDirectoryBefore]() { QDir::setCurrent(workingDirectoryBefore); });

		Song* song = Engine::getSong();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());

		const QStringList relativePaths = {"incwd.mid", "./incwd.mid",
			"sub/incwd.mid", "."};
		for (const QString& relativePath : relativePaths)
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({200, doneSnapshot(relativePath), true, 0});

			TranscribeJob job(fake.port(), "song.wav");
			job.setPollInterval(5);
			QSignalSpy progressSpy(&job, &TranscribeJob::progress);
			QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
			QSignalSpy failedSpy(&job, &TranscribeJob::failed);
			job.start();
			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				qPrintable(QStringLiteral("artifacts.midi \"%1\" never ended "
					"the job").arg(relativePath)));

			QCOMPARE(finishedSpy.count(), 0);
			QCOMPARE(progressSpy.count(), 0);
			QCOMPARE(failedSpy.count(), 1); // exactly one signal, and it is this
			QCOMPARE(failedSpy.at(0).at(0).toString(),
				QString("artifacts.midi must be an absolute path: ") + relativePath);
			qDebug().noquote() << QStringLiteral("a done snapshot with "
				"artifacts.midi \"%1\" ended with: %2").arg(relativePath)
				.arg(failedSpy.at(0).at(0).toString());
			QVERIFY(!job.running());

			pumpEventsFor(600);
			QCOMPARE(fake.requestCount(), 2); // no third request
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
			QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
				channelsBefore);
		}
	}

	// A done snapshot that names no usable MIDI file, and one whose file the
	// reader refuses: in every case the job is over with the message rule 6
	// names - the reader's own message when it is the reader that refused -
	// nothing is added, and nothing is asked again.
	void a_done_snapshot_without_a_readable_midi_file()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString notMidiFile = dir.path() + "/notmidi.mid";
		QVERIFY(writeFile(notMidiFile, "this is not a standard MIDI file"));
		const QString aDirectory = dir.path();

		Song* song = Engine::getSong();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());
		const int tempoBefore = int(song->getTempo());

		struct Case
		{
			QByteArray snapshot;
			QString message;
		};
		const QList<Case> cases = {
			// No result at all, and a result that is not an object.
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"progress\":1}",
				"no result for job j7"},
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":\"x.mid\"}",
				"no result for job j7"},
			// No artifacts object: absent, null, or not an object.
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":{\"raw_dir\":null}}",
				"no MIDI file for job j7"},
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":{\"artifacts\":"
				"null}}", "no MIDI file for job j7"},
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":{\"artifacts\":"
				"\"x.mid\"}}", "no MIDI file for job j7"},
			// An artifacts object with no usable midi key.
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":{\"artifacts\":"
				"{\"wav\":\"/j/x.wav\"}}}", "no MIDI file for job j7"},
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":{\"artifacts\":"
				"{\"midi\":\"\"}}}", "no MIDI file for job j7"},
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":{\"artifacts\":"
				"{\"midi\":7}}}", "no MIDI file for job j7"},
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":{\"artifacts\":"
				"{\"midi\":null}}}", "no MIDI file for job j7"},
			// The file is not there: the reader's message, unchanged.
			{doneSnapshot("/no/such/dir/transcription.mid"),
				"cannot read /no/such/dir/transcription.mid"},
			// A directory is not readable as a file: again the reader's message.
			{doneSnapshot(aDirectory), QString("cannot read ") + aDirectory},
			// A file that is not a standard MIDI file: again the reader's own.
			{doneSnapshot(notMidiFile), "not a SMF file"},
		};

		for (const Case& testCase : cases)
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({200, testCase.snapshot, true, 0});

			TranscribeJob job(fake.port(), "song.wav");
			job.setPollInterval(5);
			QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
			QSignalSpy failedSpy(&job, &TranscribeJob::failed);
			job.start();
			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				qPrintable(QStringLiteral("snapshot %1 never ended the job")
					.arg(QString::fromUtf8(testCase.snapshot))));

			QCOMPARE(finishedSpy.count(), 0);
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(failedSpy.at(0).at(0).toString(), testCase.message);
			QCOMPARE(fake.requestCount(), 2);
			QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
			QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
				channelsBefore);
			qDebug().noquote() << QStringLiteral("%1 -> %2")
				.arg(QString::fromUtf8(testCase.snapshot))
				.arg(failedSpy.at(0).at(0).toString());
		}

		QCOMPARE(int(song->getTempo()), tempoBefore);
	}

	// A MIDI file the transcriber wrote that holds not a single note is a
	// stated outcome and not a failure: finished(0), no failed(), no new track,
	// no new mixer channel and no clip - and the tempo is untouched.
	void a_midi_file_without_notes_gives_finished_zero()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString midiFile = dir.path() + "/empty.mid";
		QVERIFY(writeFile(midiFile, midiFileOf(noNoteEvents())));

		Song* song = Engine::getSong();
		const auto before = snapshotSong(song);
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, doneSnapshot(midiFile), true, 0});

		TranscribeJob job(fake.port(), "song.wav");
		job.setPollInterval(5);
		QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
		QSignalSpy failedSpy(&job, &TranscribeJob::failed);
		job.start();
		QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
			"the empty MIDI file never ended the job");

		QCOMPARE(failedSpy.count(), 0);
		QCOMPARE(finishedSpy.count(), 1);
		QCOMPARE(finishedSpy.at(0).at(0).toInt(), 0);
		QVERIFY(!job.running());
		qDebug().noquote() << QStringLiteral("a .mid without notes gave "
			"finished(0) for %1").arg(midiFile);

		pumpEventsFor(600);
		QCOMPARE(fake.requestCount(), 2);
		QCOMPARE(finishedSpy.count(), 1);
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()), channelsBefore);
		for (std::size_t i = 0; i < before.tracks.size(); ++i)
		{
			QCOMPARE(song->tracks()[i], before.tracks[i]);
			QCOMPARE(song->tracks()[i]->numOfClips(), before.clipsPerTrack[i]);
		}
		for (int channel = 0; channel < before.channelCount; ++channel)
		{
			MixerChannel* old = Engine::mixer()->mixerChannel(channel);
			QCOMPARE(old->m_name, before.channelNames[channel]);
			QCOMPARE(old->m_volumeModel.value(), before.channelVolumes[channel]);
		}
		QCOMPARE(int(song->getTempo()), before.tempo);
	}

	// A progress a real sidecar could never send: the bounds are applied before
	// the number is converted, so 1e300 and -1e300 become 100 and 0 and nothing
	// overflows.
	void a_progress_far_outside_the_range_is_clamped()
	{
		using namespace lmms::ai;

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"running\","
			"\"progress\":1e300}", true, 0});
		fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"running\","
			"\"progress\":-1e300}", true, 0});
		fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"cancelled\"}",
			true, 0});

		TranscribeJob job(fake.port(), "song.wav");
		job.setPollInterval(5);
		QSignalSpy progressSpy(&job, &TranscribeJob::progress);
		QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
		QSignalSpy failedSpy(&job, &TranscribeJob::failed);
		job.start();
		QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
			"the cancelled snapshot never ended the job");

		QCOMPARE(progressSpy.count(), 2);
		QCOMPARE(progressSpy.at(0).at(0).toInt(), 100); // 1e300
		QCOMPARE(progressSpy.at(1).at(0).toInt(), 0);   // -1e300
		QCOMPARE(finishedSpy.count(), 0);
		QCOMPARE(failedSpy.count(), 1);
		QCOMPARE(fake.requestCount(), 4);
		qDebug().noquote() << QStringLiteral("1e300 -> %1, -1e300 -> %2")
			.arg(progressSpy.at(0).at(0).toInt())
			.arg(progressSpy.at(1).at(0).toInt());
	}

	// The deadline is checked before every status request and only there: with
	// a timeout of 0 the submit still goes out and the job then ends without a
	// note count, and a job that keeps answering "running" ends with "sidecar
	// job timed out after <jobTimeout> ms".
	void a_job_that_never_ends_times_out()
	{
		using namespace lmms::ai;

		{
			// A job that never reaches a terminal state.
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			for (int i = 0; i < 40; ++i)
			{
				fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"running\","
					"\"progress\":0.5}", true, 0});
			}

			TranscribeJob job(fake.port(), "song.wav");
			job.setPollInterval(20);
			job.setJobTimeout(250);
			QCOMPARE(job.jobTimeout(), 250);
			QSignalSpy progressSpy(&job, &TranscribeJob::progress);
			QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
			QSignalSpy failedSpy(&job, &TranscribeJob::failed);
			job.start();
			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				"the timeout never ended the job");

			QCOMPARE(finishedSpy.count(), 0);
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(failedSpy.at(0).at(0).toString(),
				QString("sidecar job timed out after 250 ms"));
			QVERIFY(!job.running());
			QVERIFY2(progressSpy.count() >= 1, "the running snapshots reported "
				"nothing");
			qDebug().noquote() << QStringLiteral("a job that never ended timed "
				"out after %1 requests: %2").arg(fake.requestCount())
				.arg(failedSpy.at(0).at(0).toString());

			// The timed-out check itself asked for nothing more.
			const int requests = fake.requestCount();
			pumpEventsFor(600);
			QCOMPARE(fake.requestCount(), requests);
			QCOMPARE(failedSpy.count(), 1);

			job.start(); // already over
			pumpEventsFor(200);
			QCOMPARE(fake.requestCount(), requests);
			QCOMPARE(failedSpy.count(), 1);
		}

		{
			// A timeout of 0: the submit still goes out, the job ends with the
			// timeout message, and no MIDI file is ever read.
			QTemporaryDir dir;
			QVERIFY(dir.isValid());
			const QString midiFile = dir.path() + "/transcription.mid";
			QVERIFY(writeFile(midiFile, midiFileOf(threeNoteEvents())));

			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({200, doneSnapshot(midiFile), true, 0});

			TranscribeJob job(fake.port(), "song.wav");
			job.setPollInterval(5);
			job.setJobTimeout(0);
			QCOMPARE(job.jobTimeout(), 0);
			QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
			QSignalSpy failedSpy(&job, &TranscribeJob::failed);
			job.start();
			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				"the timeout never ended the job");

			QCOMPARE(finishedSpy.count(), 0); // no notes were ever read
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(failedSpy.at(0).at(0).toString(),
				QString("sidecar job timed out after 0 ms"));
			// The submit plus at most one poll inside the first millisecond:
			// how many requests this took is not part of the contract.
			QVERIFY2(fake.requestCount() == 1 || fake.requestCount() == 2,
				qPrintable(QStringLiteral("requests %1").arg(fake.requestCount())));
		}
	}

	// While one status request is out, no other request is: a sidecar that
	// answers 300 ms late saw exactly the submit and that one. Its answer came
	// after the job's deadline and is still handled as usual - the progress is
	// reported - and only the next poll ends the job with the timeout.
	void one_request_at_a_time_and_a_late_answer_still_counts()
	{
		using namespace lmms::ai;

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"running\","
			"\"progress\":0.4}", true, 300});
		fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"running\","
			"\"progress\":0.9}", true, 0});

		TranscribeJob job(fake.port(), "song.wav");
		job.setPollInterval(20);
		job.setJobTimeout(100);
		QSignalSpy progressSpy(&job, &TranscribeJob::progress);
		QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
		QSignalSpy failedSpy(&job, &TranscribeJob::failed);
		job.start();
		QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
			"the late answer and the timeout never ended the job");

		// Only the submit and the request that was answered late went out -
		// nothing was asked while that one was still open.
		QCOMPARE(fake.requestCount(), 2);
		QVERIFY(fake.request(1).startsWith("GET /jobs/j7 HTTP/1.1\r\n"));

		// The late running snapshot still reported its progress; the poll
		// after it found the deadline passed and asked for nothing.
		QCOMPARE(progressSpy.count(), 1);
		QCOMPARE(progressSpy.at(0).at(0).toInt(), 40);
		QCOMPARE(finishedSpy.count(), 0);
		QCOMPARE(failedSpy.count(), 1);
		QCOMPARE(failedSpy.at(0).at(0).toString(),
			QString("sidecar job timed out after 100 ms"));
		QVERIFY(!job.running());
	}

	// Both client calls wait in a nested event loop, so the job can die while
	// one of them is out. Here the submit answer is held off for 500 ms and the
	// job is destroyed 150 ms into that wait - once with a direct delete from a
	// timer armed before the wait, once with a deleteLater() that that very
	// loop executes, which is what a Cancel button does. Either way the answer
	// arrives at a job that is gone: it stores no job id, sends nothing more -
	// no status request at all - reports nothing, and the song keeps its tracks
	// and its mixer channels.
	void the_job_destroyed_during_the_submit_wait_sends_nothing_more()
	{
		using namespace lmms;
		using namespace lmms::ai;

		Song* song = Engine::getSong();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());

		// The direct delete: the timer fires while submitJob() is still out,
		// so its answer comes back to freed memory unless the job guards.
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 500}); // held back
			fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"cancelled\"}",
				true, 0});

			TranscribeJob* job = new TranscribeJob(fake.port(), "song.wav");
			job->setPollInterval(5);
			QSignalSpy progressSpy(job, &TranscribeJob::progress);
			QSignalSpy finishedSpy(job, &TranscribeJob::finished);
			QSignalSpy failedSpy(job, &TranscribeJob::failed);
			job->start();

			bool destroyed = false;
			QTimer::singleShot(150, [&job, &destroyed]()
				{
					delete job;
					job = nullptr;
					destroyed = true;
				});

			pumpEventsFor(1500);
			QVERIFY(destroyed);
			// The POST got through and nothing after it ever went out.
			QCOMPARE(fake.requestCount(), 1);
			QVERIFY(fake.request(0).startsWith("POST /jobs HTTP/1.1\r\n"));
			// A gone job reports nothing at all.
			QCOMPARE(progressSpy.count(), 0);
			QCOMPARE(finishedSpy.count(), 0);
			QCOMPARE(failedSpy.count(), 0);
			QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
			QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
				channelsBefore);
		}

		// The deferred delete: the deleteLater() is posted from inside the
		// client's loop, and that same loop executes it - so the object is gone
		// before submitJob() even returns.
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 500}); // held back
			fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"cancelled\"}",
				true, 0});

			TranscribeJob* job = new TranscribeJob(fake.port(), "song.wav");
			job->setPollInterval(5);
			QSignalSpy progressSpy(job, &TranscribeJob::progress);
			QSignalSpy finishedSpy(job, &TranscribeJob::finished);
			QSignalSpy failedSpy(job, &TranscribeJob::failed);
			job->start();

			bool destroyed = false;
			QTimer::singleShot(150, [&job, &destroyed]()
				{
					job->deleteLater();
					QCoreApplication::sendPostedEvents(job, QEvent::DeferredDelete);
					job = nullptr;
					destroyed = true;
				});

			pumpEventsFor(1500);
			QVERIFY(destroyed);
			// Again: the POST and nothing more, no signal and nothing added.
			QCOMPARE(fake.requestCount(), 1);
			QVERIFY(fake.request(0).startsWith("POST /jobs HTTP/1.1\r\n"));
			QCOMPARE(progressSpy.count(), 0);
			QCOMPARE(finishedSpy.count(), 0);
			QCOMPARE(failedSpy.count(), 0);
			QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
			QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
				channelsBefore);
		}
	}

	// A status request is held open whose answer is a real "done" snapshot over
	// a real one-track .mid of three notes - a snapshot that really would add a
	// track - and the job is destroyed while that request is out. The snapshot
	// is dropped whole: no note track, no mixer channel, no signal, and nothing
	// is asked a third time.
	void the_job_destroyed_during_a_status_wait_adds_no_track()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString midiFile = dir.path() + "/sidecar_output.mid";
		QVERIFY(writeFile(midiFile, midiFileOf(threeNoteEvents())));

		Song* song = Engine::getSong();
		const auto before = snapshotSong(song);
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, doneSnapshot(midiFile), true, 500}); // held open

		TranscribeJob* job = new TranscribeJob(fake.port(), "/j/destroyed take.wav");
		job->setPollInterval(5);
		QSignalSpy progressSpy(job, &TranscribeJob::progress);
		QSignalSpy finishedSpy(job, &TranscribeJob::finished);
		QSignalSpy failedSpy(job, &TranscribeJob::failed);
		job->start();

		bool destroyed = false;
		QTimer::singleShot(150, [&job, &destroyed]()
			{
				delete job;
				job = nullptr;
				destroyed = true;
			});

		pumpEventsFor(1500);
		QVERIFY(destroyed);
		// The submit and that one status request - the answer reached a job that
		// dropped it instead of reading the .mid.
		QCOMPARE(fake.requestCount(), 2);
		QVERIFY2(fake.request(1).startsWith("GET /jobs/j7 HTTP/1.1\r\n"),
			fake.request(1).constData());
		QCOMPARE(progressSpy.count(), 0);
		QCOMPARE(finishedSpy.count(), 0);
		QCOMPARE(failedSpy.count(), 0);
		// Nothing of the song changed: not a track, not a clip, not a channel.
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()), channelsBefore);
		for (std::size_t i = 0; i < before.tracks.size(); ++i)
		{
			QCOMPARE(song->tracks()[i], before.tracks[i]);
			QCOMPARE(song->tracks()[i]->numOfClips(), before.clipsPerTrack[i]);
		}
		for (int channel = 0; channel < before.channelCount; ++channel)
		{
			MixerChannel* old = Engine::mixer()->mixerChannel(channel);
			QCOMPARE(old->m_name, before.channelNames[channel]);
			QCOMPARE(old->m_volumeModel.value(), before.channelVolumes[channel]);
		}
	}

	// A lambda connected to the job's own progress() signal destroys the job.
	// The emit is the last thing the poll may do: the job must neither crash nor
	// keep polling nor add anything, and it must report nothing after its own
	// signal was handled.
	void a_slot_of_progress_may_destroy_the_job()
	{
		using namespace lmms;
		using namespace lmms::ai;

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		for (int i = 0; i < 10; ++i)
		{
			fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"running\","
				"\"progress\":0.5}", true, 0});
		}

		Song* song = Engine::getSong();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());

		TranscribeJob* job = new TranscribeJob(fake.port(), "/j/destroyed take.wav");
		job->setPollInterval(5);
		QSignalSpy progressSpy(job, &TranscribeJob::progress);
		QSignalSpy finishedSpy(job, &TranscribeJob::finished);
		QSignalSpy failedSpy(job, &TranscribeJob::failed);

		// The listener outlives the job, so this fires exactly once, from
		// inside the emit, and the job is gone when the emit returns.
		QObject listener;
		bool destroyed = false;
		connect(job, &TranscribeJob::progress, &listener,
			[&job, &destroyed](int)
			{
				delete job;
				job = nullptr;
				destroyed = true;
			});

		job->start();
		pumpEventsFor(1500);
		QVERIFY(destroyed);
		// The submit plus the one status request whose snapshot reported the
		// progress: no poll was armed after the job was gone.
		QCOMPARE(fake.requestCount(), 2);
		QCOMPARE(progressSpy.count(), 1); // that one signal, and no other
		QCOMPARE(finishedSpy.count(), 0);
		QCOMPARE(failedSpy.count(), 0);
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()), channelsBefore);
	}

	// A job that was never given a pitch range: hasPitchRange() is false before
	// start(), false while the job runs and false once it is over, and the
	// submit's "params" is exactly the audio path - no "opts" key at all, not an
	// empty one and not one with zeros in it, so the transcriber keeps its own
	// range. The body keeps its three keys, and the path is still the relative
	// path as the constructor got it. The job itself behaves as before.
	void no_pitch_range_call_sends_no_opts_key()
	{
		using namespace lmms::ai;

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"cancelled\"}",
			true, 0});

		const QString audioFile = "./sub dir/../song.wav";
		TranscribeJob job(fake.port(), audioFile);
		job.setPollInterval(20);
		QSignalSpy progressSpy(&job, &TranscribeJob::progress);
		QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
		QSignalSpy failedSpy(&job, &TranscribeJob::failed);

		QVERIFY(!job.hasPitchRange());
		QCOMPARE(fake.requestCount(), 0); // the constructor sent nothing

		job.start();
		QVERIFY(!job.hasPitchRange()); // start() decides nothing about a range
		QVERIFY2(pumpUntil([&fake]() { return fake.requestCount() >= 2; }, 8000),
			"the submit or the status request never arrived");
		QVERIFY(!job.hasPitchRange()); // nothing of a range was ever asked for

		// Read back as parsed JSON: Qt writes the keys sorted and 440.0 as 440,
		// so the text of the request is not what is compared here.
		const QJsonObject sent = sentBody(fake.request(0));
		QVERIFY(sent.keys() == QStringList({"backend", "params", "task"}));
		const QJsonObject params = sent.value("params").toObject();
		QVERIFY(params.keys() == QStringList({"audio_path"}));
		QVERIFY(!params.contains("opts"));
		QCOMPARE(params.value("audio_path").toString(), audioFile);
		qDebug().noquote() << QStringLiteral("no pitch range was asked for, the "
			"submit body was: %1")
			.arg(QString::fromUtf8(QJsonDocument(sent).toJson(QJsonDocument::Compact)));

		// Nothing else about the job changed: one terminal signal, and nothing
		// is asked again.
		QVERIFY(!job.running());
		QCOMPARE(progressSpy.count(), 0);
		QCOMPARE(finishedSpy.count(), 0);
		QCOMPARE(failedSpy.count(), 1);
		QCOMPARE(failedSpy.at(0).at(0).toString(), QString("job j7 cancelled"));
		pumpEventsFor(200);
		QCOMPARE(fake.requestCount(), 2);
	}

	// One pitch range call before start(): the submit's "params" carries exactly
	// two keys, "audio_path" and "opts", and "opts" is an object with exactly the
	// two keys "min_hz" and "max_hz" as JSON numbers holding exactly the values
	// that call was given. Nothing range-shaped is flat in "params" or at the top
	// level of the body, and the audio path is still the path as given.
	void the_pitch_range_arrives_in_opts_as_given()
	{
		using namespace lmms::ai;

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"cancelled\"}",
			true, 0});

		const QString audioFile = "./sub dir/../song.wav";
		TranscribeJob job(fake.port(), audioFile);
		job.setPollInterval(20);
		QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
		QSignalSpy failedSpy(&job, &TranscribeJob::failed);

		QVERIFY(!job.hasPitchRange());
		job.setPitchRange(41.25, 7999.5);
		QVERIFY(job.hasPitchRange());

		job.start();
		QVERIFY2(pumpUntil([&fake]() { return fake.requestCount() >= 2; }, 8000),
			"the submit or the status request never arrived");

		const QJsonObject sent = sentBody(fake.request(0));
		QVERIFY(sent.keys() == QStringList({"backend", "params", "task"}));
		// the range is nested, never flat next to backend, task and params
		QVERIFY(!sent.contains("min_hz"));
		QVERIFY(!sent.contains("max_hz"));
		QVERIFY(!sent.contains("opts"));

		const QJsonObject params = sent.value("params").toObject();
		QVERIFY(params.keys() == QStringList({"audio_path", "opts"}));
		QVERIFY(!params.contains("min_hz"));
		QVERIFY(!params.contains("max_hz"));
		QCOMPARE(params.value("audio_path").toString(), audioFile);

		const QJsonValue optsValue = params.value("opts");
		QVERIFY(optsValue.isObject());
		const QJsonObject opts = optsValue.toObject();
		QVERIFY(opts.keys() == QStringList({"max_hz", "min_hz"}));
		QVERIFY(opts.value("min_hz").isDouble());
		QVERIFY(opts.value("max_hz").isDouble());
		QCOMPARE(opts.value("min_hz").toDouble(), 41.25);
		QCOMPARE(opts.value("max_hz").toDouble(), 7999.5);
		qDebug().noquote() << QStringLiteral("the range 41.25..7999.5 arrived "
			"under params.opts as: %1")
			.arg(QString::fromUtf8(QJsonDocument(opts).toJson(QJsonDocument::Compact)));

		QVERIFY(!job.running());
		QCOMPARE(finishedSpy.count(), 0);
		QCOMPARE(failedSpy.count(), 1);
		QCOMPARE(failedSpy.at(0).at(0).toString(), QString("job j7 cancelled"));
		pumpEventsFor(200);
		QCOMPARE(fake.requestCount(), 2);
	}

	// Several calls on one object: every call replaces the pair before it, and
	// the pair that goes into the body is the one stored when the submit is
	// built, not the one stored at the moment of a call - so a call that lands
	// after start() while the deferred submit has not been sent yet is the pair
	// that counts. Each object carries its own pair: a second job of the same
	// sidecar sends its own range and neither one's range reaches the other.
	void the_last_pitch_range_call_before_the_submit_wins()
	{
		using namespace lmms::ai;

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"cancelled\"}",
			true, 0});
		fake.enqueue({202, "{\"job_id\":\"j8\"}", true, 0});
		fake.enqueue({200, "{\"job_id\":\"j8\",\"state\":\"cancelled\"}",
			true, 0});

		// The first object: two calls, the second one wins.
		TranscribeJob job(fake.port(), "first take.wav");
		job.setPollInterval(20);
		QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
		QSignalSpy failedSpy(&job, &TranscribeJob::failed);
		QVERIFY(!job.hasPitchRange());
		job.setPitchRange(50.0, 6000.0);
		job.setPitchRange(100.5, 200.25);
		QVERIFY(job.hasPitchRange());

		job.start();
		QVERIFY2(pumpUntil([&fake]() { return fake.requestCount() >= 2; }, 8000),
			"the first submit or its status request never arrived");

		const QByteArray firstRequest = fake.request(0);
		const QJsonObject firstParams = sentBody(firstRequest).value("params").toObject();
		QVERIFY(firstParams.keys() == QStringList({"audio_path", "opts"}));
		const QJsonObject firstOpts = firstParams.value("opts").toObject();
		QVERIFY(firstOpts.keys() == QStringList({"max_hz", "min_hz"}));
		QCOMPARE(firstOpts.value("min_hz").toDouble(), 100.5);
		QCOMPARE(firstOpts.value("max_hz").toDouble(), 200.25);
		// Neither number of the replaced pair is anywhere in that body.
		QVERIFY(!firstRequest.contains("\"min_hz\":50"));
		QVERIFY(!firstRequest.contains("\"max_hz\":6000"));
		QCOMPARE(finishedSpy.count(), 0);
		QCOMPARE(failedSpy.count(), 1);
		QCOMPARE(failedSpy.at(0).at(0).toString(), QString("job j7 cancelled"));
		qDebug().noquote() << QStringLiteral("two calls, the body of the first "
			"job was: %1").arg(QString::fromUtf8(firstRequest.mid(
			firstRequest.indexOf("\r\n\r\n") + 4)));

		// The second object: its range arrives after start() and before the
		// event loop gets to the submit, and it is that pair that is sent.
		TranscribeJob other(fake.port(), "second take.wav");
		other.setPollInterval(20);
		QSignalSpy otherFinishedSpy(&other, &TranscribeJob::finished);
		QSignalSpy otherFailedSpy(&other, &TranscribeJob::failed);
		QVERIFY(!other.hasPitchRange());
		other.start();
		QCOMPARE(fake.requestCount(), 2); // this job's submit has not run yet
		other.setPitchRange(1000.25, 2000.75);
		QVERIFY(other.hasPitchRange());
		QVERIFY2(pumpUntil([&fake]() { return fake.requestCount() >= 4; }, 8000),
			"the second submit or its status request never arrived");

		const QByteArray secondRequest = fake.request(2);
		const QJsonObject secondParams = sentBody(secondRequest).value("params").toObject();
		QVERIFY(secondParams.keys() == QStringList({"audio_path", "opts"}));
		QCOMPARE(secondParams.value("audio_path").toString(),
			QString("second take.wav"));
		const QJsonObject secondOpts = secondParams.value("opts").toObject();
		QVERIFY(secondOpts.keys() == QStringList({"max_hz", "min_hz"}));
		QCOMPARE(secondOpts.value("min_hz").toDouble(), 1000.25);
		QCOMPARE(secondOpts.value("max_hz").toDouble(), 2000.75);
		// The first job's pair stayed out of this body.
		QVERIFY(!secondRequest.contains("\"min_hz\":100.5"));
		QVERIFY(!secondRequest.contains("\"max_hz\":200.25"));
		QCOMPARE(otherFinishedSpy.count(), 0);
		QCOMPARE(otherFailedSpy.count(), 1);
		QCOMPARE(otherFailedSpy.at(0).at(0).toString(), QString("job j8 cancelled"));
		qDebug().noquote() << QStringLiteral("a range set after start() sent the "
			"body: %1").arg(QString::fromUtf8(secondRequest.mid(
			secondRequest.indexOf("\r\n\r\n") + 4)));

		pumpEventsFor(200);
		QCOMPARE(fake.requestCount(), 4); // two requests per job, no more
		QVERIFY(!job.running());
		QVERIFY(!other.running());
	}

	// Every pair of doubles is stored and sent as given: 0.0 and 0.0 really do
	// send an "opts" object - only the absence of a call means no range - a min
	// above the max is not sorted or swapped, equal bounds stay equal, a negative
	// bound goes out as it is, and a fraction next to a whole number keeps both
	// of its values as JSON numbers. One job per pair, hasPitchRange() true in
	// every case, and each job ends with a terminal snapshot.
	void any_two_numbers_are_sent_as_given()
	{
		using namespace lmms::ai;

		struct Case
		{
			double minHz;
			double maxHz;
		};
		const QList<Case> cases = {
			{0.0, 0.0},         // 0 does not mean "no range"
			{7999.5, 41.25},    // reversed: not sorted, not swapped
			{-5.25, 0.0},       // a negative bound
			{440.0, 440.0},     // equal bounds
			{0.0625, 20000.0},  // a fraction and a whole number
		};
		for (const Case& testCase : cases)
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"cancelled\"}",
				true, 0});

			TranscribeJob job(fake.port(), "song.wav");
			job.setPollInterval(20);
			QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
			QSignalSpy failedSpy(&job, &TranscribeJob::failed);

			QVERIFY(!job.hasPitchRange());
			job.setPitchRange(testCase.minHz, testCase.maxHz);
			QVERIFY(job.hasPitchRange());

			job.start();
			QVERIFY2(pumpUntil([&fake]() { return fake.requestCount() >= 2; },
				8000), "the submit or the status request never arrived");

			const QJsonObject sent = sentBody(fake.request(0));
			const QJsonObject params = sent.value("params").toObject();
			QVERIFY(params.keys() == QStringList({"audio_path", "opts"}));
			const QJsonValue optsValue = params.value("opts");
			QVERIFY(optsValue.isObject());
			const QJsonObject opts = optsValue.toObject();
			QVERIFY(opts.keys() == QStringList({"max_hz", "min_hz"}));
			// numbers, never strings, and 0.0625 must not become 0
			QVERIFY(opts.value("min_hz").isDouble());
			QVERIFY(opts.value("max_hz").isDouble());
			QCOMPARE(opts.value("min_hz").toDouble(), testCase.minHz);
			QCOMPARE(opts.value("max_hz").toDouble(), testCase.maxHz);
			qDebug().noquote() << QStringLiteral("the pair %1 / %2 reached the "
				"sidecar as: %3").arg(testCase.minHz).arg(testCase.maxHz)
				.arg(QString::fromUtf8(QJsonDocument(sent)
					.toJson(QJsonDocument::Compact)));

			QVERIFY(!job.running());
			QCOMPARE(finishedSpy.count(), 0);
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(failedSpy.at(0).at(0).toString(), QString("job j7 cancelled"));
			pumpEventsFor(200);
			QCOMPARE(fake.requestCount(), 2);
		}
	}

	// A transcription that added its track leaves exactly one record of itself in
	// the open song, and that record is already there when finished() is emitted:
	// the job id the SUBMIT answered - never the "job_id" the done snapshot
	// repeats -, kind "transcribe", the snapshot's "backend" (empty when that key
	// is absent or is not a string), an empty modelVersion and no results, the
	// audio file of the job as the clean absolute path while the "audio_path" that
	// went to the sidecar stayed the relative path exactly as given, and exactly
	// ONE output file: the "artifacts.midi" string of the snapshot unchanged, its
	// ".." still in it, and nothing else of that result object. "created" is the
	// moment of the record in UTC, so read back with Qt::ISODate it stands within
	// seconds of QDateTime::currentDateTimeUtc() on a machine that is not in UTC.
	// The record survives saveProjectFile() and loadProject() with every field
	// unchanged, and nothing of the job wrote a file on the way. Two jobs whose id
	// is the same leave one record, jobs of different ids leave both, after
	// everything the song already held. A job that does not get that far -
	// cancelled, failed, timed out, a refused submit, a snapshot without a result
	// or without artifacts, a "midi" that is not a string, a relative "midi", an
	// unreadable .mid, a note list the importer refuses - stores nothing at all,
	// not even an <aidata> element, and so does the finished(0) of a .mid without
	// a single note. A job id the records refuse is only reported with a warning:
	// that job still ends finished(1) with its track in the song and no record.
	void a_finished_transcription_stores_one_job_record()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());

		// The job is given a RELATIVE source with a "." and a ".." in it, so its
		// record has to show the clean absolute path while the submit sends that
		// very relative path. The working directory is the temporary dir and goes
		// back whatever this slot does.
		const QString workingDirectoryBefore = QDir::currentPath();
		QVERIFY(QDir::setCurrent(dir.path()));
		const auto workingDirectoryGuard = qScopeGuard(
			[workingDirectoryBefore]() { QDir::setCurrent(workingDirectoryBefore); });
		QVERIFY(QDir().mkpath(dir.path() + "/jobs dir"));

		const QString absoluteMidi = dir.path() + "/sidecar_output.mid";
		QVERIFY(writeFile(absoluteMidi, midiFileOf(threeNoteEvents())));
		// The path the snapshot names goes through a directory and back out again:
		// the record keeps that string as it is, because it is the very file this
		// job read its notes out of.
		const QString midiWithDots = dir.path() + "/jobs dir/../sidecar_output.mid";
		const QString emptyMidi = dir.path() + "/no_notes.mid";
		QVERIFY(writeFile(emptyMidi, midiFileOf(noNoteEvents())));
		const QString farAwayMidi = dir.path() + "/far_away.mid";
		QVERIFY(writeFile(farAwayMidi, midiFileOf(farAwayNoteEvents(), 1)));
		const QString notMidi = dir.path() + "/notmidi.mid";
		QVERIFY(writeFile(notMidi, "this is not a standard MIDI file"));

		const QString audioFile = "./sub dir/../take one.wav";
		const QString absoluteAudio = QDir::currentPath() + "/take one.wav";

		Song* song = Engine::getSong();
		const auto storedIds = [song]()
			{
				QStringList ids;
				for (const AiJobRecord& record : aiJobRecords(song))
				{
					ids << record.id;
				}
				return ids;
			};
		// An earlier slot already ran a job whose id is "j7", and that record stays
		// exactly where it stands.
		const QStringList idsBefore = storedIds();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const QStringList filesOnDiskBefore = QDir(dir.path())
			.entryList(QDir::Files, QDir::Name);
		QVERIFY(!filesOnDiskBefore.contains("transcriptions.mmp"));

		// How one of the runs below ended.
		struct Outcome
		{
			int finishedCount = 0;
			int tracksAdded = 0;
			int failedCount = 0;
			QString failure;
		};
		// Runs one job against a sidecar that answers exactly this submit and this
		// snapshot - the snapshot's own "job_id" is the fixed "j7" of
		// doneSnapshot(), while the submit answers the id given here. An empty
		// snapshot asks for nothing, and a jobTimeout of -1 keeps the default.
		auto runJob = [](const QString& submittedJobId, const QByteArray& snapshot,
			const QString& source, int jobTimeoutMs = -1)
			{
				FakeSidecar fake;
				fake.enqueue({202, "{\"job_id\":\"" + submittedJobId.toUtf8() + "\"}",
					true, 0});
				if (!snapshot.isEmpty())
				{
					fake.enqueue({200, snapshot, true, 0});
				}

				TranscribeJob job(fake.port(), source);
				job.setPollInterval(5);
				if (jobTimeoutMs >= 0)
				{
					job.setJobTimeout(jobTimeoutMs);
				}
				QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
				QSignalSpy failedSpy(&job, &TranscribeJob::failed);
				job.start();
				pumpUntil([&job]() { return !job.running(); }, 8000);
				return Outcome{finishedSpy.count(),
					finishedSpy.isEmpty() ? 0 : finishedSpy.at(0).at(0).toInt(),
					failedSpy.count(),
					failedSpy.isEmpty() ? QString() : failedSpy.at(0).at(0).toString()};
			};

		// The one run that is spelled out: the submit answers an id the snapshot
		// does not name, so a record of the snapshot's id would be a record nobody
		// asked for.
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"jrec-1\"}", true, 0});
			fake.enqueue({200, doneSnapshot(midiWithDots), true, 0});

			TranscribeJob job(fake.port(), audioFile);
			job.setPollInterval(5);
			QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
			QSignalSpy failedSpy(&job, &TranscribeJob::failed);

			// What the song holds at the very moment finished() is emitted: the
			// record has to be in there already, next to the new track.
			int recordsAtFinished = -1;
			int tracksAtFinished = -1;
			connect(&job, &TranscribeJob::finished, &job,
				[song, &recordsAtFinished, &tracksAtFinished](int)
				{
					recordsAtFinished = static_cast<int>(aiJobRecords(song).size());
					tracksAtFinished = static_cast<int>(song->tracks().size());
				});

			job.start();
			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				"the done snapshot never ended the job");

			QCOMPARE(failedSpy.count(), 0);
			QCOMPARE(finishedSpy.count(), 1);
			QCOMPARE(finishedSpy.at(0).at(0).toInt(), 1);
			QCOMPARE(recordsAtFinished, static_cast<int>(idsBefore.size()) + 1);
			QCOMPARE(tracksAtFinished, tracksBefore + 1);
			QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore + 1);
			QCOMPARE(song->tracks()[tracksBefore]->name(), QString("take one"));
			QCOMPARE(fake.requestCount(), 2);
			QVERIFY2(fake.request(1).startsWith("GET /jobs/jrec-1 HTTP/1.1\r\n"),
				fake.request(1).constData());
			// The audio path the sidecar was sent is the relative path as given.
			const QJsonObject sentParams =
				sentBody(fake.request(0)).value("params").toObject();
			QCOMPARE(sentParams.value("audio_path").toString(), audioFile);
			// Nothing of the job went to disk: the temporary dir holds exactly the
			// fixture files it held before, and no project file.
			QCOMPARE(QDir(dir.path()).entryList(QDir::Files, QDir::Name),
				filesOnDiskBefore);
		}

		// Every field of the record that is stored.
		const auto stored = findAiJobRecord(song, "jrec-1");
		QVERIFY2(stored.has_value(), "the finished transcription stored no record");
		QCOMPARE(stored->id, QString("jrec-1"));
		QCOMPARE(stored->kind, QString("transcribe"));
		QCOMPARE(stored->backend, QString("basicpitch"));
		QCOMPARE(stored->modelVersion, QString());
		QCOMPARE(static_cast<int>(stored->results.count()), 0);
		// The relative source shows up as the clean absolute path - no ".", no
		// ".." - and not the file the job was given.
		QCOMPARE(stored->sourceFile, absoluteAudio);
		QVERIFY(QFileInfo(stored->sourceFile).isAbsolute());
		QCOMPARE(stored->sourceFile, QDir::cleanPath(stored->sourceFile));
		QVERIFY(stored->sourceFile != audioFile);
		// The one output file is the snapshot's "artifacts.midi" string unchanged,
		// ".." and all, and neither raw_dir nor provenance_file came along.
		const QStringList expectedOutputs = QStringList() << midiWithDots;
		QCOMPARE(stored->outputFiles, expectedOutputs);
		QCOMPARE(static_cast<int>(stored->outputFiles.count()), 1);
		// It was not cleaned, not resolved and not made relative: the cleaned path
		// is a different string, and that is not what stands in the record.
		QVERIFY(stored->outputFiles.first().contains("/../"));
		QVERIFY(stored->outputFiles.first() != QDir::cleanPath(midiWithDots));
		QCOMPARE(static_cast<int>(stored->created.size()), 20);
		// Qt::ISODate reads the trailing "Z" as UTC, so a record written from the
		// local clock on a machine that is not in UTC is hours off here.
		const QDateTime created = QDateTime::fromString(stored->created, Qt::ISODate);
		QVERIFY2(created.isValid(), qPrintable(stored->created));
		const qint64 utcDrift = qAbs(created.secsTo(QDateTime::currentDateTimeUtc()));
		QVERIFY2(utcDrift <= 5, qPrintable(QStringLiteral("created \"%1\" is %2 s "
			"off the current UTC time").arg(stored->created).arg(utcDrift)));
		qDebug().noquote() << QStringLiteral("created \"%1\" read back with "
			"Qt::ISODate is %2 s off QDateTime::currentDateTimeUtc(), which is %3 "
			"right now").arg(stored->created).arg(utcDrift)
			.arg(QDateTime::currentDateTimeUtc().toString("yyyy-MM-ddTHH:mm:ssZ"));
		qDebug().noquote() << QStringLiteral("the finished transcription stored "
			"id=%1 kind=%2 backend=%3 model=%4 created=%5 source=%6 outputs=%7")
			.arg(stored->id, stored->kind, stored->backend,
				stored->modelVersion.isEmpty() ? QStringLiteral("(none)")
					: stored->modelVersion,
				stored->created, stored->sourceFile, stored->outputFiles.join(", "));

		// It survives a save and a reload with every field unchanged; this slot's
		// saveProjectFile is the only thing that wrote a file.
		const QString projectFile = dir.path() + "/transcriptions.mmp";
		QVERIFY(song->saveProjectFile(projectFile));
		song->loadProject(projectFile);
		const auto reloaded = findAiJobRecord(song, "jrec-1");
		QVERIFY2(reloaded.has_value(), "the record did not survive save and load");
		QCOMPARE(reloaded->id, stored->id);
		QCOMPARE(reloaded->kind, stored->kind);
		QCOMPARE(reloaded->backend, stored->backend);
		QCOMPARE(reloaded->modelVersion, stored->modelVersion);
		QCOMPARE(reloaded->created, stored->created);
		QCOMPARE(reloaded->sourceFile, stored->sourceFile);
		QCOMPARE(reloaded->outputFiles, stored->outputFiles);
		QCOMPARE(static_cast<int>(reloaded->results.count()), 0);
		qDebug().noquote() << QStringLiteral("the saved and loaded project still "
			"holds the record of \"%1\" from \"%2\"").arg(reloaded->id,
			reloaded->sourceFile);

		// Twice under one job id: one record, not two.
		const int recordsBeforeRepeats = static_cast<int>(aiJobRecords(song).size());
		Outcome outcome = runJob("jrec-2", doneSnapshot(midiWithDots), audioFile);
		QCOMPARE(outcome.finishedCount, 1);
		QCOMPARE(outcome.tracksAdded, 1);
		QCOMPARE(outcome.failedCount, 0);
		outcome = runJob("jrec-2", doneSnapshot(midiWithDots), audioFile);
		QCOMPARE(outcome.finishedCount, 1);
		QCOMPARE(outcome.tracksAdded, 1);
		QCOMPARE(outcome.failedCount, 0);
		const auto repeated = findAiJobRecord(song, "jrec-2");
		QVERIFY(repeated.has_value());
		QCOMPARE(repeated->outputFiles, expectedOutputs);
		QCOMPARE(static_cast<int>(aiJobRecords(song).size()),
			recordsBeforeRepeats + 1);

		// A done snapshot with no "backend" key, and one whose "backend" is not a
		// string: the record is stored all the same, with an empty backend.
		const QByteArray noBackend = QByteArray("{\"job_id\":\"j7\","
			"\"task\":\"transcribe\",\"state\":\"done\",\"progress\":1.0,"
			"\"result\":{\"artifacts\":{\"midi\":\"") + midiWithDots.toUtf8()
			+ "\"},\"raw_dir\":null,\"provenance_file\":\"/j/provenance.json\"}}";
		const QByteArray nonStringBackend = QByteArray("{\"job_id\":\"j7\","
			"\"backend\":7,\"state\":\"done\",\"result\":{\"artifacts\":{\"midi\":\"")
			+ midiWithDots.toUtf8() + "\"}}}";
		const QList<QPair<QString, QByteArray>> backendlessRuns = {
			{"jrec-3", noBackend},
			{"jrec-4", nonStringBackend},
		};
		for (const QPair<QString, QByteArray>& run : backendlessRuns)
		{
			outcome = runJob(run.first, run.second, audioFile);
			QCOMPARE(outcome.finishedCount, 1);
			QCOMPARE(outcome.tracksAdded, 1);
			QCOMPARE(outcome.failedCount, 0);

			const auto withoutBackend = findAiJobRecord(song, run.first);
			QVERIFY2(withoutBackend.has_value(), qPrintable(run.first));
			QCOMPARE(withoutBackend->backend, QString());
			QCOMPARE(withoutBackend->kind, QString("transcribe"));
			QCOMPARE(withoutBackend->modelVersion, QString());
			QCOMPARE(withoutBackend->outputFiles, expectedOutputs);
		}

		// Every record this slot added stands after everything the song already
		// held, in the order they were added.
		QStringList expectedIds = idsBefore;
		expectedIds << QStringLiteral("jrec-1") << QStringLiteral("jrec-2")
			<< QStringLiteral("jrec-3") << QStringLiteral("jrec-4");
		QCOMPARE(storedIds(), expectedIds);

		// A job that does not get that far stores nothing at all and adds no track.
		const int tracksBeforeFailures = static_cast<int>(song->tracks().size());
		struct NoRecordCase
		{
			QString id;
			QByteArray snapshot;
			int jobTimeoutMs;
			QString failure;
		};
		const QList<NoRecordCase> noRecordCases = {
			{"jrec-5", "{\"job_id\":\"jrec-5\",\"state\":\"cancelled\"}", -1,
				"job jrec-5 cancelled"},
			{"jrec-6", "{\"job_id\":\"jrec-6\",\"state\":\"failed\",\"error\":"
				"{\"code\":\"model\",\"message\":\"model not downloaded\","
				"\"retryable\":false}}", -1,
				"job jrec-6 failed: model not downloaded"},
			{"jrec-7", QByteArray(), 0, "sidecar job timed out after 0 ms"},
			{"jrec-8", "{\"job_id\":\"jrec-8\",\"state\":\"done\",\"progress\":1}",
				-1, "no result for job jrec-8"},
			{"jrec-9", "{\"job_id\":\"jrec-9\",\"state\":\"done\",\"result\":"
				"{\"raw_dir\":null}}", -1, "no MIDI file for job jrec-9"},
			{"jrec-10", "{\"job_id\":\"jrec-10\",\"state\":\"done\",\"result\":"
				"{\"artifacts\":{\"midi\":7}}}", -1, "no MIDI file for job jrec-10"},
			{"jrec-11", doneSnapshot("jobs dir/../sidecar_output.mid"), -1,
				"artifacts.midi must be an absolute path: "
				"jobs dir/../sidecar_output.mid"},
			{"jrec-12", doneSnapshot(notMidi), -1, "not a SMF file"},
			{"jrec-13", doneSnapshot(farAwayMidi), -1,
				"note 1 is too far into the song"},
		};
		for (const NoRecordCase& testCase : noRecordCases)
		{
			outcome = runJob(testCase.id, testCase.snapshot, audioFile,
				testCase.jobTimeoutMs);
			QCOMPARE(outcome.finishedCount, 0);
			QCOMPARE(outcome.failedCount, 1);
			QCOMPARE(outcome.failure, testCase.failure);
			QVERIFY2(!findAiJobRecord(song, testCase.id).has_value(),
				qPrintable(QStringLiteral("%1 stored a record").arg(testCase.id)));
		}
		// A submit that was refused never got a job id at all.
		{
			TranscribeJob refused(0, audioFile);
			refused.setPollInterval(5);
			QSignalSpy finishedSpy(&refused, &TranscribeJob::finished);
			QSignalSpy failedSpy(&refused, &TranscribeJob::failed);
			refused.start();
			QVERIFY2(pumpUntil([&refused]() { return !refused.running(); }, 8000),
				"the refused submit never ended the job");
			QCOMPARE(finishedSpy.count(), 0);
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(failedSpy.at(0).at(0).toString(),
				QString("invalid sidecar port 0"));
		}
		// A "done" snapshot whose .mid holds not a single note: finished(0), no
		// track - and nothing to attribute to a job.
		outcome = runJob("jrec-14", doneSnapshot(emptyMidi), audioFile);
		QCOMPARE(outcome.finishedCount, 1);
		QCOMPARE(outcome.tracksAdded, 0);
		QCOMPARE(outcome.failedCount, 0);
		QVERIFY2(!findAiJobRecord(song, "jrec-14").has_value(),
			"a MIDI file without notes stored a record");

		QCOMPARE(storedIds(), expectedIds);
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBeforeFailures);

		// A job id the records refuse - the sidecar answers what it likes - is only
		// reported: the transcription still ends finished(1) with its track in the
		// song, stores no record and does not fail.
		outcome = runJob("jrec/3", doneSnapshot(midiWithDots), audioFile);
		QCOMPARE(outcome.finishedCount, 1);
		QCOMPARE(outcome.tracksAdded, 1);
		QCOMPARE(outcome.failedCount, 0);
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBeforeFailures + 1);
		QCOMPARE(song->tracks()[tracksBeforeFailures]->name(), QString("take one"));
		QVERIFY2(!findAiJobRecord(song, "jrec/3").has_value(),
			"a refused job id stored a record");
		QCOMPARE(storedIds(), expectedIds);

		// A project that only ever saw jobs that store nothing keeps its missing
		// <aidata> element: not an empty one, none at all.
		song->clearProject();
		const QString freshFile = dir.path() + "/fresh.mmp";
		QVERIFY(song->saveProjectFile(freshFile));
		song->loadProject(freshFile);
		QVERIFY2(song->aiData().isNull(), "the fresh project has an <aidata>");
		const int freshTracks = static_cast<int>(song->tracks().size());
		for (const NoRecordCase& testCase : noRecordCases)
		{
			outcome = runJob(testCase.id + "-fresh", testCase.snapshot, audioFile,
				testCase.jobTimeoutMs);
			QCOMPARE(outcome.finishedCount, 0);
			QCOMPARE(outcome.failedCount, 1);
		}
		outcome = runJob("jrec-14-fresh", doneSnapshot(emptyMidi), audioFile);
		QCOMPARE(outcome.finishedCount, 1);
		QCOMPARE(outcome.tracksAdded, 0);
		QCOMPARE(static_cast<int>(song->tracks().size()), freshTracks);
		QVERIFY2(song->aiData().isNull(), "a job that stores nothing created an "
			"<aidata> element");
		QCOMPARE(static_cast<int>(aiJobRecords(song).size()), 0);
		qDebug().noquote() << QStringLiteral("%1 jobs that ended without a record "
			"left <aidata> %2").arg(static_cast<int>(noRecordCases.size()))
			.arg(song->aiData().isNull() ? QStringLiteral("absent")
				: QStringLiteral("present"));
	}
};

QTEST_GUILESS_MAIN(TranscribeJobTest)

#include "TranscribeJobTest.moc"
