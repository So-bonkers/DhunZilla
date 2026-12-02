/*
 * TranscribeJobTest.cpp - unit tests for lmms::ai::TranscribeJob against a
 *                         fake sidecar on 127.0.0.1 and hand-written .mid
 *                         fixtures in a temporary directory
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

#include <functional>

#include <QCoreApplication>
#include <QByteArray>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQueue>
#include <QScopeGuard>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>

#include "Engine.h"
#include "Mixer.h"
#include "Song.h"
#include "Track.h"
#include "TranscribeJob.h"

namespace {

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

} // namespace

class TranscribeJobTest : public QObject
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

	// A real done snapshot over a hand-written 3-note .mid: finished(3), and
	// the song keeps its track, its mixer channels and its tempo exactly.
	void the_done_snapshot_reports_the_notes_and_adds_nothing()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString midiFile = dir.path() + "/transcription.mid";
		QVERIFY(writeFile(midiFile, midiFileOf(threeNoteEvents())));
		const QByteArray midiBefore = readFile(midiFile);
		QVERIFY(!midiBefore.isEmpty());

		// Something already in the song, which must not change.
		Song* song = Engine::getSong();
		Track* kept = Track::create(Track::Type::Pattern, song);
		QVERIFY(kept != nullptr);
		kept->setName("keep me");

		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());
		const int tempoBefore = int(song->getTempo());

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, doneSnapshot(midiFile), true, 0});

		TranscribeJob job(fake.port(), dir.path() + "/song.wav");
		job.setPollInterval(5);
		QSignalSpy progressSpy(&job, &TranscribeJob::progress);
		QSignalSpy finishedSpy(&job, &TranscribeJob::finished);
		QSignalSpy failedSpy(&job, &TranscribeJob::failed);
		job.start();
		QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
			"the done snapshot never ended the job");

		QCOMPARE(failedSpy.count(), 0);
		QCOMPARE(finishedSpy.count(), 1);
		QCOMPARE(finishedSpy.at(0).at(0).toInt(), 3);
		QCOMPARE(progressSpy.count(), 0); // the done snapshot reports nothing
		QCOMPARE(fake.requestCount(), 2);
		QVERIFY(!job.running());
		qDebug().noquote() << QStringLiteral("the real done snapshot over %1 "
			"reported %2 notes").arg(midiFile)
			.arg(finishedSpy.at(0).at(0).toInt());

		// Nothing was added to the song: no track, no clip, no mixer channel,
		// and the track that was already there is untouched.
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()), channelsBefore);
		QCOMPARE(int(song->getTempo()), tempoBefore);
		QCOMPARE(kept->name(), QString("keep me"));
		QCOMPARE(kept->numOfClips(), 0);
		QCOMPARE(readFile(midiFile), midiBefore); // the .mid is only ever read

		// One terminal signal per job, also from inside the finished() slot:
		// a start() called there sends nothing more and signals nothing more.
		job.start();
		pumpEventsFor(600);
		QCOMPARE(fake.requestCount(), 2);
		QCOMPARE(finishedSpy.count(), 1);
		QCOMPARE(failedSpy.count(), 0);
		QVERIFY(!job.running());
	}

	// A start() from INSIDE the finished() slot: "was this job ever started"
	// outlives running(), so that start() sends no submit and no second
	// signal, and the same for a start() from inside a failed() slot.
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
			QVERIFY(writeFile(midiFile, midiFileOf(
				hex("00 90 3C 5A 60 80 3C 40 00 FF 2F 00"))));

			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({200, doneSnapshot(midiFile), true, 0});

			TranscribeJob job(fake.port(), "song.wav");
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

			pumpEventsFor(600);
			QCOMPARE(fake.requestCount(), 2); // no submit from that start()
			QCOMPARE(finishedSpy.count(), 1);
			QVERIFY(!job.running());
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
	// stated outcome: finished(0), no failure, nothing added.
	void a_midi_file_without_notes_gives_finished_zero()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString midiFile = dir.path() + "/empty.mid";
		QVERIFY(writeFile(midiFile, midiFileOf(noNoteEvents())));

		Song* song = Engine::getSong();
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
};

QTEST_GUILESS_MAIN(TranscribeJobTest)

#include "TranscribeJobTest.moc"
