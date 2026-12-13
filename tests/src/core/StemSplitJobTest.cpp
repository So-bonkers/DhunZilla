/*
 * StemSplitJobTest.cpp - unit tests for lmms::ai::StemSplitJob against a fake
 *                        sidecar on 127.0.0.1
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

#include <functional>

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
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
#include "Mixer.h"
#include "PathUtil.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "StemSplitJob.h"
#include "TimePos.h"
#include "Track.h"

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

//! Writes a tiny 16-bit PCM mono WAV (44100 Hz, `frames` frames) - decodable
//! by LMMS's sample loader, content does not matter.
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

QByteArray readFile(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
	{
		return QByteArray();
	}
	return file.readAll();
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

// Burns `milliseconds` of wall clock WITHOUT touching the event queue, so no
// timer of the job can fire.
void spinWithoutEventsFor(int milliseconds)
{
	QElapsedTimer clock;
	clock.start();
	while (!clock.hasExpired(milliseconds))
	{
	}
}

//! A done snapshot in the shape the real sidecar answers (2026-11-30 run): the
//! bundle it produced is result.stems_file, and the rest of that result object
//! is present but means nothing to this job.
QByteArray doneSnapshot(const QString& bundlePath)
{
	static const QByteArray head = "{\"job_id\":\"j7\",\"backend\":\"mocksep\","
		"\"task\":\"separate\",\"state\":\"done\",\"progress\":1.0,"
		"\"result\":{\"artifacts\":{\"vocals\":\"/j/vocals.wav\","
		"\"drums\":\"/j/drums.wav\",\"bass\":\"/j/bass.wav\","
		"\"other\":\"/j/other.wav\"},\"raw_dir\":null,"
		"\"provenance_file\":\"/j/provenance.json\",\"stems_file\":\"";
	return head + bundlePath.toUtf8() + "\"}}";
}

} // namespace

class StemSplitJobTest : public QObject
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

	// start() sends nothing by itself; when the timer gets to it the body is
	// the separate job with the audio path exactly as given, the poll then
	// asks for the job id the submit answered, and a second start() does
	// nothing at all. A submit that fails ends the job with the client's own
	// message and never sends a status request.
	void submit_posts_the_separate_job()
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

		StemSplitJob job(fake.port(), audioFile);
		QCOMPARE(job.pollInterval(), 500);
		QCOMPARE(job.jobTimeout(), 300000);
		QVERIFY(!job.running());
		QCOMPARE(fake.requestCount(), 0); // the constructor sent nothing
		// Short polls, so the "nothing more happened" guards below are real.
		job.setPollInterval(50);

		QSignalSpy progressSpy(&job, &StemSplitJob::progress);
		QSignalSpy finishedSpy(&job, &StemSplitJob::finished);
		QSignalSpy failedSpy(&job, &StemSplitJob::failed);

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
		QCOMPARE(sent.value("backend").toString(), QString("demucs"));
		QCOMPARE(sent.value("task").toString(), QString("separate"));
		const QJsonObject params = sent.value("params").toObject();
		QCOMPARE(static_cast<int>(params.keys().count()), 1);
		QVERIFY(params.keys() == QStringList({"audio_path"}));
		QCOMPARE(params.value("audio_path").toString(), audioFile);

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
		pumpEventsFor(400);
		QCOMPARE(fake.requestCount(), 2);
		QCOMPARE(failedSpy.count(), 1);
		QVERIFY(!job.running());

		// A submit that fails (a port nothing could ever listen on) ends the
		// job with submitJob's message, unchanged, and asks for nothing.
		StemSplitJob badJob(0, "song.wav");
		QSignalSpy badFinishedSpy(&badJob, &StemSplitJob::finished);
		QSignalSpy badFailedSpy(&badJob, &StemSplitJob::failed);
		badJob.start();
		QVERIFY2(pumpUntil([&badJob]() { return !badJob.running(); }, 8000),
			"the failed submit never ended the job");
		QCOMPARE(badFinishedSpy.count(), 0);
		QCOMPARE(badFailedSpy.count(), 1);
		QCOMPARE(badFailedSpy.at(0).at(0).toString(),
			QString("invalid sidecar port 0"));
		QCOMPARE(fake.requestCount(), 2); // nothing at all reached the sidecar
	}

	// Only a snapshot that is not terminal and carries a JSON number reports
	// progress: times 100, truncated toward zero, clamped into 0..100. A
	// null, missing or non-number progress reports nothing, an unknown state
	// keeps the job going, and a full result with state "running" does not
	// finish it.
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
				"\"result\":{\"stems_file\":\"/does/not/exist/stems.json\"}}",
			"{\"job_id\":\"j7\",\"state\":\"running\",\"progress\":0.999}",
			"{\"job_id\":\"j7\",\"state\":\"running\",\"progress\":1.5}",
			"{\"job_id\":\"j7\",\"state\":\"running\",\"progress\":-0.5}",
			"{\"job_id\":\"j7\",\"state\":\"cancelling\",\"progress\":0.25}",
			"{\"job_id\":\"j7\",\"progress\":0.75}", // no state at all
			"{\"job_id\":\"j7\",\"state\":\"working\",\"progress\":0.75}",
			"{\"job_id\":\"j7\",\"state\":\"cancelled\",\"progress\":1}",
		};
		for (const QByteArray& snapshot : snapshots)
		{
			fake.enqueue({200, snapshot, true, 0});
		}

		StemSplitJob job(fake.port(), "song.wav");
		job.setPollInterval(5);
		QSignalSpy progressSpy(&job, &StemSplitJob::progress);
		QSignalSpy finishedSpy(&job, &StemSplitJob::finished);
		QSignalSpy failedSpy(&job, &StemSplitJob::failed);

		job.start();
		QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 20000),
			"the cancelled snapshot never ended the job");

		const QList<int> expected = {0, 40, 99, 100, 0, 25, 75, 75};
		QCOMPARE(progressSpy.count(), static_cast<int>(expected.size()));
		for (int i = 0; i < expected.size(); ++i)
		{
			QCOMPARE(progressSpy.at(i).count(), 1);
			QCOMPARE(progressSpy.at(i).at(0).toInt(), expected[i]);
		}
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

		// The sidecar rejected the status request.
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({500, "{\"error\":{\"code\":\"backend_down\","
				"\"message\":\"demucs is not running\",\"retryable\":false}}",
				true, 0});

			StemSplitJob job(fake.port(), "song.wav");
			job.setPollInterval(50);
			QSignalSpy finishedSpy(&job, &StemSplitJob::finished);
			QSignalSpy failedSpy(&job, &StemSplitJob::failed);
			job.start();
			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				"the rejected status request never ended the job");

			QCOMPARE(finishedSpy.count(), 0);
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(failedSpy.at(0).at(0).toString(),
				QString("backend_down: demucs is not running"));
			QVERIFY(!job.running());
			QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
			QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
				channelsBefore);

			pumpEventsFor(400);
			QCOMPARE(fake.requestCount(), 2); // nothing was asked again
			QCOMPARE(failedSpy.count(), 1);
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
			{"{\"job_id\":\"j7\",\"state\":\"failed\",\"result\":{\"stems_"
				"file\":\"/does/not/exist/stems.json\"}}", "job j7 failed"},
			{"{\"job_id\":\"j7\",\"state\":\"cancelled\"}", "job j7 cancelled"},
		};
		for (const Case& testCase : cases)
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({200, testCase.snapshot, true, 0});

			StemSplitJob job(fake.port(), "song.wav");
			job.setPollInterval(50);
			QSignalSpy finishedSpy(&job, &StemSplitJob::finished);
			QSignalSpy failedSpy(&job, &StemSplitJob::failed);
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

			StemSplitJob job(fake.port(), "song.wav");
			job.setPollInterval(200);
			QSignalSpy finishedSpy(&job, &StemSplitJob::finished);
			QSignalSpy failedSpy(&job, &StemSplitJob::failed);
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
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
			channelsBefore);
	}

	// A done job loads the bundle and adds its tracks - sorted by name, on
	// their own new channels - and leaves the track, the clip and the mixer
	// channels that were already there, as well as the file that was split,
	// exactly as they were.
	void tracks_are_added_and_nothing_existing_changes()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString songFile = dir.path() + "/song.wav";
		const QString bundleFile = dir.path() + "/stems.json";
		QVERIFY(writeWav(songFile, 8820));
		QVERIFY(writeWav(dir.path() + "/drums.wav", 4410));
		QVERIFY(writeWav(dir.path() + "/bass.wav", 4410));
		QVERIFY(writeFile(bundleFile,
			"{\"schema\": 1, \"sample_rate\": 44100, \"channels\": 1,"
			" \"frames\": 4410, \"stems\": ["
			"{\"name\": \"drums\", \"file\": \"drums.wav\", \"frames\": 4410},"
			" {\"name\": \"bass\", \"file\": \"bass.wav\", \"frames\": 4410}]}"));
		const QByteArray songBefore = readFile(songFile);
		const QByteArray bundleBefore = readFile(bundleFile);
		QVERIFY(!songBefore.isEmpty());
		QVERIFY(!bundleBefore.isEmpty());

		// Something already in the song, which must not change.
		Song* song = Engine::getSong();
		auto kept = static_cast<SampleTrack*>(
			Track::create(Track::Type::Sample, song));
		QVERIFY(kept != nullptr);
		kept->setName("keep me");
		auto keptClip = static_cast<SampleClip*>(kept->createClip(TimePos(0)));
		QVERIFY(keptClip != nullptr);
		keptClip->setSampleFile(songFile);

		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, doneSnapshot(bundleFile), true, 0});

		StemSplitJob job(fake.port(), songFile);
		job.setPollInterval(5);
		QSignalSpy progressSpy(&job, &StemSplitJob::progress);
		QSignalSpy finishedSpy(&job, &StemSplitJob::finished);
		QSignalSpy failedSpy(&job, &StemSplitJob::failed);
		job.start();
		QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
			"the done snapshot never ended the job");

		QCOMPARE(failedSpy.count(), 0);
		QCOMPARE(finishedSpy.count(), 1);
		QCOMPARE(finishedSpy.at(0).at(0).toInt(), 2);
		QCOMPARE(progressSpy.count(), 0); // the done snapshot reports nothing
		QCOMPARE(fake.requestCount(), 2);
		QVERIFY(!job.running());

		// The stems arrived, in the order loadStemBundle() sorted them.
		const auto& tracks = song->tracks();
		QCOMPARE(static_cast<int>(tracks.size()), tracksBefore + 2);
		const QStringList order = {"bass", "drums"};
		for (int i = 0; i < 2; ++i)
		{
			Track* track = tracks[tracksBefore + i];
			QCOMPARE(static_cast<int>(track->type()),
				static_cast<int>(Track::Type::Sample));
			QCOMPARE(track->name(), order[i]);
			QCOMPARE(track->numOfClips(), 1);
			auto clip = static_cast<SampleClip*>(track->getClips().front());
			QCOMPARE(clip->startPosition().getTicks(), 0);
			QCOMPARE(PathUtil::toAbsolute(clip->sampleFile()),
				PathUtil::toAbsolute(dir.path() + "/" + order[i] + ".wav"));

			// Each stem got its own new mixer channel, named after it.
			auto sampleTrack = static_cast<SampleTrack*>(track);
			const int channelIndex = channelsBefore + i;
			QCOMPARE(sampleTrack->mixerChannelModel()->value(), channelIndex);
			QCOMPARE(Engine::mixer()->mixerChannel(channelIndex)->m_name,
				order[i]);
		}
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
			channelsBefore + 2);
		qDebug().noquote() << QStringLiteral("the real done snapshot added %1 "
			"tracks: %2").arg(finishedSpy.at(0).at(0).toInt())
			.arg(order.join(", "));

		// The track and the clip that were there before are untouched, and so
		// is the file that was split - this class never opens it.
		QCOMPARE(kept->name(), QString("keep me"));
		QCOMPARE(kept->numOfClips(), 1);
		auto keptClipAfter = static_cast<SampleClip*>(kept->getClips().front());
		QCOMPARE(PathUtil::toAbsolute(keptClipAfter->sampleFile()),
			PathUtil::toAbsolute(songFile));
		QCOMPARE(keptClipAfter->startPosition().getTicks(), 0);
		QCOMPARE(readFile(songFile), songBefore);
		QCOMPARE(readFile(bundleFile), bundleBefore);
	}

	// A done job whose stems_file cannot be read ends with loadStemBundle()'s
	// own message and adds nothing - same for a bundle whose stem file is
	// missing, for a result or a stems_file the snapshot does not carry
	// properly, and for a result that names the bundle under the old key the
	// real sidecar never sends.
	void stems_file_that_cannot_be_read_adds_nothing()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString bundleFile = dir.path() + "/stems.json";
		QVERIFY(writeFile(bundleFile,
			"{\"schema\": 1, \"sample_rate\": 44100, \"channels\": 1,"
			" \"frames\": 4410, \"stems\": ["
			"{\"name\": \"drums\", \"file\": \"drums.wav\", \"frames\": 4410}]}"));

		Song* song = Engine::getSong();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());

		struct Case
		{
			QByteArray snapshot;
			QString message;
		};
		const QList<Case> cases = {
			// The file is not there: the loader's message, unchanged.
			{doneSnapshot("/no/such/dir/stems.json"),
				"cannot read /no/such/dir/stems.json"},
			// The bundle parses, but one of its stem files is not there -
			// again the loader's own message.
			{doneSnapshot(bundleFile),
				QString("stem 'drums': missing file ") + dir.path()
					+ "/drums.wav"},
			// No result at all, and a result that is not an object: the state
			// said done, but rule 6.1 calls both of these "no result".
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"progress\":1}",
				"no result for job j7"},
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":\"stems.json\"}",
				"no result for job j7"},
			// A result object whose stems_file is missing, empty or not a
			// string.
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":{\"out\":"
				"\"stems.json\"}}", "no stems.json for job j7"},
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":{\"stems_"
				"file\":\"\"}}", "no stems.json for job j7"},
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":{\"stems_"
				"file\":7}}", "no stems.json for job j7"},
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":{\"stems_"
				"file\":null}}", "no stems.json for job j7"},
			// A result that names the bundle under the old key only: that file
			// is here and would load, and the job still has no bundle.
			{QStringLiteral("{\"job_id\":\"j7\",\"state\":\"done\",\"progress\":1,"
				"\"result\":{\"stems_json\":\"%1\"}}").arg(bundleFile).toUtf8(),
				"no stems.json for job j7"},
		};

		for (const Case& testCase : cases)
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({200, testCase.snapshot, true, 0});

			StemSplitJob job(fake.port(), "song.wav");
			job.setPollInterval(5);
			QSignalSpy finishedSpy(&job, &StemSplitJob::finished);
			QSignalSpy failedSpy(&job, &StemSplitJob::failed);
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
		}
	}

	// A "done" snapshot whose stems_file is not an absolute path ends the job
	// naming that value exactly as it was sent, before the path is opened
	// anywhere. The working directory is a directory that DOES hold a loadable
	// bundle - two stem tracks and all - so an implementation that resolved the
	// relative path against it would end with finished(2) and add two tracks
	// from a bundle that has nothing to do with the job.
	void a_relative_stems_file_names_it_and_adds_nothing()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString bundleFile = dir.path() + "/stems.json";
		QVERIFY(writeWav(dir.path() + "/drums.wav", 4410));
		QVERIFY(writeWav(dir.path() + "/bass.wav", 4410));
		QVERIFY(writeFile(bundleFile,
			"{\"schema\": 1, \"sample_rate\": 44100, \"channels\": 1,"
			" \"frames\": 4410, \"stems\": ["
			"{\"name\": \"drums\", \"file\": \"drums.wav\", \"frames\": 4410},"
			" {\"name\": \"bass\", \"file\": \"bass.wav\", \"frames\": 4410}]}"));

		// The CWD holds that bundle, and it goes back whatever this slot does.
		const QString workingDirectoryBefore = QDir::currentPath();
		QVERIFY(QDir::setCurrent(dir.path()));
		const auto workingDirectoryGuard = qScopeGuard(
			[workingDirectoryBefore]() { QDir::setCurrent(workingDirectoryBefore); });

		Song* song = Engine::getSong();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());

		const QStringList relativePaths = {"stems.json", "./stems.json",
			"./sub dir/../stems.json", "jobs/stems.json", "."};
		for (const QString& relativePath : relativePaths)
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({200, doneSnapshot(relativePath), true, 0});

			StemSplitJob job(fake.port(), "song.wav");
			job.setPollInterval(5);
			QSignalSpy progressSpy(&job, &StemSplitJob::progress);
			QSignalSpy finishedSpy(&job, &StemSplitJob::finished);
			QSignalSpy failedSpy(&job, &StemSplitJob::failed);
			job.start();
			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				qPrintable(QStringLiteral("stems_file \"%1\" never ended the job")
					.arg(relativePath)));

			QCOMPARE(finishedSpy.count(), 0);
			QCOMPARE(progressSpy.count(), 0);
			QCOMPARE(failedSpy.count(), 1); // exactly one signal, and it is this
			QCOMPARE(failedSpy.at(0).at(0).toString(),
				QString("stems_file must be an absolute path: ") + relativePath);
			qDebug().noquote() << QStringLiteral("a done snapshot with "
				"stems_file \"%1\" ended with: %2").arg(relativePath)
				.arg(failedSpy.at(0).at(0).toString());
			QVERIFY(!job.running());

			pumpEventsFor(400);
			QCOMPARE(fake.requestCount(), 2); // no third request
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
			QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
				channelsBefore);
		}

	}

	// A done job whose bundle has an empty stems list ends with the loader's
	// "no stems", adds nothing, and asks for nothing more.
	void empty_stem_list_adds_nothing()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString bundleFile = dir.path() + "/stems.json";
		QVERIFY(writeFile(bundleFile,
			"{\"schema\": 1, \"sample_rate\": 44100, \"channels\": 1,"
			" \"frames\": 4410, \"stems\": []}"));

		Song* song = Engine::getSong();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, doneSnapshot(bundleFile), true, 0});

		StemSplitJob job(fake.port(), "song.wav");
		job.setPollInterval(5);
		QSignalSpy finishedSpy(&job, &StemSplitJob::finished);
		QSignalSpy failedSpy(&job, &StemSplitJob::failed);
		job.start();
		QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
			"the rejected bundle never ended the job");

		QCOMPARE(finishedSpy.count(), 0);
		QCOMPARE(failedSpy.count(), 1);
		QCOMPARE(failedSpy.at(0).at(0).toString(), QString("no stems"));
		QVERIFY(!job.running());

		pumpEventsFor(400);
		QCOMPARE(fake.requestCount(), 2); // no third request
		QCOMPARE(failedSpy.count(), 1);
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
			channelsBefore);
	}

	// While one status request is out, no other request is: a sidecar that
	// answers 300 ms late saw exactly the submit and that one. Its answer came
	// after the job's deadline and is still handled as usual - the progress
	// is reported - and only the next poll ends the job with the timeout.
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

		StemSplitJob job(fake.port(), "song.wav");
		job.setPollInterval(20);
		job.setJobTimeout(100);
		QSignalSpy progressSpy(&job, &StemSplitJob::progress);
		QSignalSpy finishedSpy(&job, &StemSplitJob::finished);
		QSignalSpy failedSpy(&job, &StemSplitJob::failed);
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

	// The poll interval is the timer's: set before start(), no second request
	// can arrive within a second; set while the job runs, it counts from the
	// next re-arm.
	void poll_interval_is_the_timer_of_the_next_re_arm()
	{
		using namespace lmms::ai;

		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"running\","
				"\"progress\":0.5}", true, 0});

			StemSplitJob job(fake.port(), "song.wav");
			job.setPollInterval(60000);
			QCOMPARE(job.pollInterval(), 60000);
			job.start();
			QVERIFY2(pumpUntil([&fake]() { return fake.requestCount() >= 1; },
				8000), "the submit never arrived");
			pumpEventsFor(600);
			QCOMPARE(fake.requestCount(), 1); // no status within a second
			QVERIFY(job.running());
		}

		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			for (int i = 0; i < 20; ++i)
			{
				fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"running\","
					"\"progress\":0.5}", true, 0});
			}

			StemSplitJob job(fake.port(), "song.wav");
			job.setPollInterval(200);
			job.start();
			QVERIFY2(pumpUntil([&fake]() { return fake.requestCount() >= 2; },
				8000), "the submit or the first status never arrived");
			// The status request that was already armed with 200 ms still
			// goes out; the interval of the re-arm after it is the new one.
			job.setPollInterval(60000);
			QVERIFY2(pumpUntil([&fake]() { return fake.requestCount() >= 3; },
				8000), "the status request armed before the change never went out");
			pumpEventsFor(1200);
			QCOMPARE(fake.requestCount(), 3);
			QVERIFY(job.running());
		}
	}

	// The deadline is checked before every status request and only there: with
	// a timeout of 0 the first poll fails after the submit, a running job ends
	// with "sidecar job timed out after <jobTimeout> ms" without sending
	// another request, and a timeout set while the job runs counts from the
	// next poll.
	void job_deadline_ends_the_job_before_the_next_request()
	{
		using namespace lmms::ai;

		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"running\","
				"\"progress\":0.5}", true, 0});

			StemSplitJob job(fake.port(), "song.wav");
			job.setPollInterval(5);
			job.setJobTimeout(0);
			QCOMPARE(job.jobTimeout(), 0);
			QSignalSpy finishedSpy(&job, &StemSplitJob::finished);
			QSignalSpy failedSpy(&job, &StemSplitJob::failed);
			job.start();
			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				"the timeout never ended the job");
			QCOMPARE(fake.requestCount(), 1); // only the submit
			QCOMPARE(finishedSpy.count(), 0);
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(failedSpy.at(0).at(0).toString(),
				QString("sidecar job timed out after 0 ms"));
		}

		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			for (int i = 0; i < 20; ++i)
			{
				fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"queued\"}",
					true, 0});
			}

			StemSplitJob job(fake.port(), "song.wav");
			job.setPollInterval(50);
			job.setJobTimeout(200);
			QSignalSpy failedSpy(&job, &StemSplitJob::failed);
			job.start();
			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				"the timeout never ended the job");
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(failedSpy.at(0).at(0).toString(),
				QString("sidecar job timed out after 200 ms"));
			// The submit plus the polls that were still inside the deadline,
			// and the timed-out check itself sent nothing.
			QVERIFY2(fake.requestCount() >= 2 && fake.requestCount() <= 6,
				qPrintable(QStringLiteral("requests %1")
					.arg(fake.requestCount())));
			const int requests = fake.requestCount();
			pumpEventsFor(400);
			QCOMPARE(fake.requestCount(), requests);
		}

		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
			fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"running\","
				"\"progress\":0.5}", true, 0});
			fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"running\","
				"\"progress\":0.8}", true, 0});

			StemSplitJob job(fake.port(), "song.wav");
			job.setPollInterval(200);
			QSignalSpy failedSpy(&job, &StemSplitJob::failed);
			job.start();
			QVERIFY2(pumpUntil([&fake]() { return fake.requestCount() >= 2; },
				8000), "the first status never arrived");
			// A new timeout counts from the next poll, and the message names
			// the timeout in effect at that moment.
			job.setJobTimeout(0);
			QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
				"the new timeout never ended the job");
			QCOMPARE(fake.requestCount(), 2);
			QCOMPARE(failedSpy.count(), 1);
			QCOMPARE(failedSpy.at(0).at(0).toString(),
				QString("sidecar job timed out after 0 ms"));
		}
	}

	// The job's clock runs from start(), not from the submit: an event loop
	// that only gets to the submit after the whole deadline has passed still
	// sends it - and the first poll after it ends the job. One request in all.
	void start_without_an_event_loop_still_submits_once()
	{
		using namespace lmms::ai;

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"running\","
			"\"progress\":0.5}", true, 0});

		StemSplitJob job(fake.port(), "song.wav");
		job.setPollInterval(10);
		job.setJobTimeout(50);
		QSignalSpy finishedSpy(&job, &StemSplitJob::finished);
		QSignalSpy failedSpy(&job, &StemSplitJob::failed);
		job.start();
		spinWithoutEventsFor(300);
		QCOMPARE(fake.requestCount(), 0); // nothing was sent without an event loop
		QVERIFY(job.running());

		QVERIFY2(pumpUntil([&job]() { return !job.running(); }, 8000),
			"the submit and the timeout never finished the job");
		QCOMPARE(fake.requestCount(), 1);
		QCOMPARE(finishedSpy.count(), 0);
		QCOMPARE(failedSpy.count(), 1);
		QCOMPARE(failedSpy.at(0).at(0).toString(),
			QString("sidecar job timed out after 50 ms"));
	}

	// Both client calls wait in a nested event loop, so the job can die while
	// one of them is out. Here the submit answer is held off and the job is
	// destroyed inside that wait - once with a direct delete from a timer
	// armed before the wait, once with a deleteLater() that the same loop
	// executes. Either way the answer arrives at a job that is gone: it stores
	// no job id, sends nothing more - no status request at all - reports
	// nothing, and the song keeps the tracks it had.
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
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 600}); // held off
			fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"cancelled\"}",
				true, 0});

			StemSplitJob* job = new StemSplitJob(fake.port(), "song.wav");
			job->setPollInterval(5);
			QSignalSpy finishedSpy(job, &StemSplitJob::finished);
			QSignalSpy failedSpy(job, &StemSplitJob::failed);
			job->start();

			bool destroyed = false;
			QTimer::singleShot(200, [&job, &destroyed]()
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
			QCOMPARE(finishedSpy.count(), 0); // a gone job reports nothing
			QCOMPARE(failedSpy.count(), 0);
			QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
			QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
				channelsBefore);
		}

		// The deferred delete: the deleteLater() is posted from inside the
		// client's loop, and that very loop executes it - which is what a real
		// Cancel button does.
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 600}); // held off
			fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"cancelled\"}",
				true, 0});

			StemSplitJob* job = new StemSplitJob(fake.port(), "song.wav");
			job->setPollInterval(5);
			QSignalSpy finishedSpy(job, &StemSplitJob::finished);
			QSignalSpy failedSpy(job, &StemSplitJob::failed);
			job->start();

			bool destroyed = false;
			QTimer::singleShot(200, [&job, &destroyed]()
				{
					job->deleteLater();
					QCoreApplication::sendPostedEvents(job, QEvent::DeferredDelete);
					job = nullptr;
					destroyed = true;
				});

			pumpEventsFor(1500);
			QVERIFY(destroyed);
			QCOMPARE(fake.requestCount(), 1); // again: the POST and nothing more
			QVERIFY(fake.request(0).startsWith("POST /jobs HTTP/1.1\r\n"));
			QCOMPARE(finishedSpy.count(), 0);
			QCOMPARE(failedSpy.count(), 0);
			QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
			QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()),
				channelsBefore);
		}
	}

	// A status request is held open with a "done" answer that names a real
	// bundle, and the job is destroyed while that request is out. The snapshot
	// is dropped whole: no stem track is created, no mixer channel is added,
	// no signal comes, and nothing is asked a third time.
	void the_job_destroyed_during_a_status_wait_adds_no_tracks()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString songFile = dir.path() + "/song.wav";
		const QString bundleFile = dir.path() + "/stems.json";
		QVERIFY(writeWav(songFile, 8820));
		QVERIFY(writeWav(dir.path() + "/drums.wav", 4410));
		QVERIFY(writeWav(dir.path() + "/bass.wav", 4410));
		QVERIFY(writeFile(bundleFile,
			"{\"schema\": 1, \"sample_rate\": 44100, \"channels\": 1,"
			" \"frames\": 4410, \"stems\": ["
			"{\"name\": \"drums\", \"file\": \"drums.wav\", \"frames\": 4410},"
			" {\"name\": \"bass\", \"file\": \"bass.wav\", \"frames\": 4410}]}"));

		Song* song = Engine::getSong();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const int channelsBefore = static_cast<int>(Engine::mixer()->numChannels());

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, doneSnapshot(bundleFile), true, 600}); // held open

		StemSplitJob* job = new StemSplitJob(fake.port(), songFile);
		job->setPollInterval(5);
		QSignalSpy finishedSpy(job, &StemSplitJob::finished);
		QSignalSpy failedSpy(job, &StemSplitJob::failed);
		job->start();

		bool destroyed = false;
		QTimer::singleShot(200, [&job, &destroyed]()
			{
				delete job;
				job = nullptr;
				destroyed = true;
			});

		pumpEventsFor(1500);
		QVERIFY(destroyed);
		// The submit and that one status request - the answer reached a job
		// that dropped it instead of importing the bundle.
		QCOMPARE(fake.requestCount(), 2);
		QVERIFY2(fake.request(1).startsWith("GET /jobs/j7 HTTP/1.1\r\n"),
			fake.request(1).constData());
		QCOMPARE(finishedSpy.count(), 0);
		QCOMPARE(failedSpy.count(), 0);
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()), channelsBefore);
	}

	// A slot of the job's own progress() signal destroys the job. The emit is
	// the last thing the poll may do: the job must neither crash nor keep
	// polling nor add anything, and it must report nothing after its own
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

		StemSplitJob* job = new StemSplitJob(fake.port(), "song.wav");
		job->setPollInterval(5);
		QSignalSpy finishedSpy(job, &StemSplitJob::finished);
		QSignalSpy failedSpy(job, &StemSplitJob::failed);

		// The listener outlives the job, so its connection goes with the job
		// and this fires exactly once, from inside the emit.
		QObject listener;
		bool destroyed = false;
		connect(job, &StemSplitJob::progress, &listener,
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
		QCOMPARE(finishedSpy.count(), 0);
		QCOMPARE(failedSpy.count(), 0);
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBefore);
		QCOMPARE(static_cast<int>(Engine::mixer()->numChannels()), channelsBefore);
	}

	// A split that finished leaves one record of itself in the open song, and it
	// is there before finished() is emitted: the job id the submit answered - never
	// the done snapshot's "job_id" -, kind "stem-split", the snapshot's backend
	// (empty when it has none or when it is not a string), the split source as the
	// clean absolute path, and the stems' absolute paths in stem NAME order - where
	// sorting by path would put them the other way round. "created" is the moment of
	// the split in UTC. The record survives saveProjectFile() and loadProject()
	// unchanged, and nothing of the job wrote a file on the way. Two splits of one
	// job id leave one record; jobs that never got that far - cancelled, failed,
	// timed out, an unreadable or relative stems_file, a bundle with no stems - leave
	// nothing, not even an <aidata> element; and a job id the records refuse is only
	// reported, the split ending finished(2) with its tracks and no record.
	void a_successful_split_stores_one_job_record()
	{
		using namespace lmms;
		using namespace lmms::ai;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());

		// The source reaches the job as a relative path with a "." and a ".." in
		// it, so the record has to show the cleaned absolute path. The working
		// directory is the temporary dir and goes back whatever this slot does.
		const QString workingDirectoryBefore = QDir::currentPath();
		QVERIFY(QDir::setCurrent(dir.path()));
		const auto workingDirectoryGuard = qScopeGuard(
			[workingDirectoryBefore]() { QDir::setCurrent(workingDirectoryBefore); });

		const QString audioFile = "./sub dir/../song.wav";
		const QString songFile = dir.path() + "/song.wav";
		const QString bundleFile = dir.path() + "/stems.json";
		const QString oneStemBundleFile = dir.path() + "/one_stem.json";
		const QString noStemsBundleFile = dir.path() + "/no_stems.json";
		QVERIFY(QDir().mkpath(dir.path() + "/sub dir"));
		QVERIFY(writeWav(songFile, 8820));
		// The file names disagree with the stem names on purpose: name order is
		// bass before drums, path order would be a_drums.wav first.
		QVERIFY(writeWav(dir.path() + "/z_bass.wav", 4410));
		QVERIFY(writeWav(dir.path() + "/a_drums.wav", 4410));
		QVERIFY(writeFile(bundleFile,
			"{\"schema\": 1, \"sample_rate\": 44100, \"channels\": 1,"
			" \"frames\": 4410, \"stems\": ["
			"{\"name\": \"drums\", \"file\": \"a_drums.wav\", \"frames\": 4410},"
			" {\"name\": \"bass\", \"file\": \"z_bass.wav\", \"frames\": 4410}]}"));
		QVERIFY(writeFile(oneStemBundleFile,
			"{\"schema\": 1, \"sample_rate\": 44100, \"channels\": 1,"
			" \"frames\": 4410, \"stems\": ["
			"{\"name\": \"bass\", \"file\": \"z_bass.wav\", \"frames\": 4410}]}"));
		QVERIFY(writeFile(noStemsBundleFile,
			"{\"schema\": 1, \"sample_rate\": 44100, \"channels\": 1,"
			" \"frames\": 4410, \"stems\": []}"));

		// What the song holds before any job of this slot ran: an earlier slot
		// already stored a record of its own, and its id stays where it was.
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
		const QStringList idsBefore = storedIds();
		const int tracksBefore = static_cast<int>(song->tracks().size());
		const QStringList filesOnDiskBefore = QDir(dir.path())
			.entryList(QDir::Files, QDir::Name);
		QVERIFY(!filesOnDiskBefore.contains("split.mmp"));

		// How one of the splits below ended.
		struct Outcome
		{
			int finishedCount = 0;
			int tracksAdded = 0;
			int failedCount = 0;
			QString failure;
		};
		// Runs one split against a sidecar that answers exactly this submit and
		// this snapshot; a jobTimeout of -1 keeps the default of 300000 ms.
		auto runSplit = [](const QString& submittedJobId, const QByteArray& snapshot,
			const QString& source, int jobTimeoutMs = -1)
			{
				FakeSidecar fake;
				fake.enqueue({202, "{\"job_id\":\"" + submittedJobId.toUtf8() + "\"}",
					true, 0});
				fake.enqueue({200, snapshot, true, 0});

				StemSplitJob job(fake.port(), source);
				job.setPollInterval(5);
				if (jobTimeoutMs >= 0)
				{
					job.setJobTimeout(jobTimeoutMs);
				}
				QSignalSpy finishedSpy(&job, &StemSplitJob::finished);
				QSignalSpy failedSpy(&job, &StemSplitJob::failed);
				job.start();
				pumpUntil([&job]() { return !job.running(); }, 8000);
				return Outcome{finishedSpy.count(),
					finishedSpy.isEmpty() ? 0 : finishedSpy.at(0).at(0).toInt(),
					failedSpy.count(),
					failedSpy.isEmpty() ? QString() : failedSpy.at(0).at(0).toString()};
			};

		// The submit answers an id the done snapshot does not name (its own
		// "job_id" is "j7"), so an implementation that took the snapshot's would
		// store a record of a different id - and not the one this slot looks for.
		{
			FakeSidecar fake;
			QVERIFY(fake.ok());
			fake.enqueue({202, "{\"job_id\":\"jrec-1\"}", true, 0});
			fake.enqueue({200, doneSnapshot(bundleFile), true, 0});

			StemSplitJob job(fake.port(), audioFile);
			job.setPollInterval(5);
			QSignalSpy finishedSpy(&job, &StemSplitJob::finished);
			QSignalSpy failedSpy(&job, &StemSplitJob::failed);

			// What the song holds at the very moment finished() is emitted: the
			// record has to be in there already, next to the stem tracks.
			int recordsAtFinished = -1;
			int tracksAtFinished = -1;
			connect(&job, &StemSplitJob::finished, &job,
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
			QCOMPARE(finishedSpy.at(0).at(0).toInt(), 2);
			QCOMPARE(recordsAtFinished, static_cast<int>(idsBefore.size()) + 1);
			QCOMPARE(tracksAtFinished, tracksBefore + 2);
			QCOMPARE(fake.requestCount(), 2);
			QVERIFY2(fake.request(1).startsWith("GET /jobs/jrec-1 HTTP/1.1\r\n"),
				fake.request(1).constData());
			// Nothing of the job went to disk: the temporary dir holds exactly the
			// fixture files it held before, and no project file.
			QCOMPARE(QDir(dir.path()).entryList(QDir::Files, QDir::Name),
				filesOnDiskBefore);
		}

		// Every field of the record that is stored.
		const auto stored = findAiJobRecord(song, "jrec-1");
		QVERIFY2(stored.has_value(), "the finished split stored no job record");
		QCOMPARE(stored->id, QString("jrec-1"));
		QCOMPARE(stored->kind, QString("stem-split"));
		QCOMPARE(stored->backend, QString("mocksep"));
		QCOMPARE(stored->modelVersion, QString());
		QCOMPARE(static_cast<int>(stored->results.count()), 0);
		// The relative source of the job shows up as the clean absolute path - no
		// ".", no "..", and the file the slot wrote.
		QCOMPARE(stored->sourceFile, QDir::currentPath() + "/song.wav");
		QVERIFY(QFileInfo(stored->sourceFile).isAbsolute());
		QCOMPARE(stored->sourceFile, QDir::cleanPath(stored->sourceFile));
		QCOMPARE(readFile(stored->sourceFile), readFile(songFile));
		const QStringList stemFiles = QStringList()
			<< dir.path() + "/z_bass.wav" << dir.path() + "/a_drums.wav";
		QCOMPARE(stored->outputFiles, stemFiles);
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
		qDebug().noquote() << QStringLiteral("the finished split stored id=%1 kind=%2 "
			"backend=%3 model=%4 created=%5 source=%6 outputs=%7")
			.arg(stored->id, stored->kind, stored->backend,
				stored->modelVersion.isEmpty() ? QStringLiteral("(none)")
					: stored->modelVersion,
				stored->created, stored->sourceFile, stored->outputFiles.join(", "));

		// It survives a save and a reload with every field unchanged; this slot's
		// saveProjectFile is the only thing that wrote a file.
		const QString projectFile = dir.path() + "/split.mmp";
		QVERIFY(song->saveProjectFile(projectFile));
		song->loadProject(projectFile);
		const auto reloaded = findAiJobRecord(song, "jrec-1");
		QVERIFY2(reloaded.has_value(), "the job record did not survive save and load");
		QCOMPARE(reloaded->id, stored->id);
		QCOMPARE(reloaded->kind, stored->kind);
		QCOMPARE(reloaded->backend, stored->backend);
		QCOMPARE(reloaded->modelVersion, stored->modelVersion);
		QCOMPARE(reloaded->created, stored->created);
		QCOMPARE(reloaded->sourceFile, stored->sourceFile);
		QCOMPARE(reloaded->outputFiles, stored->outputFiles);
		QCOMPARE(static_cast<int>(reloaded->results.count()), 0);

		// The smallest bundle that gets that far has one stem, and its record has
		// exactly one output file; run twice under one job id, it leaves one record.
		const int recordsBeforeRepeats = static_cast<int>(aiJobRecords(song).size());
		Outcome outcome = runSplit("jrec-2", doneSnapshot(oneStemBundleFile),
			"song.wav");
		QCOMPARE(outcome.finishedCount, 1);
		QCOMPARE(outcome.tracksAdded, 1);
		QCOMPARE(outcome.failedCount, 0);
		outcome = runSplit("jrec-2", doneSnapshot(oneStemBundleFile), "song.wav");
		QCOMPARE(outcome.finishedCount, 1);
		QCOMPARE(outcome.failedCount, 0);
		const auto repeated = findAiJobRecord(song, "jrec-2");
		QVERIFY(repeated.has_value());
		QCOMPARE(repeated->outputFiles,
			QStringList() << dir.path() + "/z_bass.wav");
		QCOMPARE(static_cast<int>(aiJobRecords(song).size()),
			recordsBeforeRepeats + 1);

		// A snapshot with no "backend" key, and one whose "backend" is not a
		// string: the record is stored all the same, with an empty backend.
		const QByteArray noBackendSnapshot = QByteArray("{\"job_id\":\"jrec-3\","
			"\"task\":\"separate\",\"state\":\"done\",\"progress\":1.0,\"result\":"
			"{\"stems_file\":\"") + bundleFile.toUtf8() + "\"}}";
		const QByteArray nonStringBackendSnapshot = QByteArray("{\"job_id\":"
			"\"jrec-4\",\"backend\":7,\"state\":\"done\",\"result\":{\"stems_file\":\"")
			+ bundleFile.toUtf8() + "\"}}";
		const QList<QPair<QString, QByteArray>> backendLessRuns = {
			{"jrec-3", noBackendSnapshot},
			{"jrec-4", nonStringBackendSnapshot},
		};
		for (const QPair<QString, QByteArray>& run : backendLessRuns)
		{
			outcome = runSplit(run.first, run.second, "song.wav");
			QCOMPARE(outcome.finishedCount, 1);
			QCOMPARE(outcome.failedCount, 0);

			const auto withoutBackend = findAiJobRecord(song, run.first);
			QVERIFY2(withoutBackend.has_value(), qPrintable(run.first));
			QCOMPARE(withoutBackend->backend, QString());
			QCOMPARE(withoutBackend->kind, QString("stem-split"));
			QCOMPARE(withoutBackend->modelVersion, QString());
			QCOMPARE(withoutBackend->outputFiles, stemFiles);
		}

		// Every record this slot added stands after everything the song already
		// held, in the order they were added.
		QStringList expectedIds = idsBefore;
		expectedIds << QStringLiteral("jrec-1") << QStringLiteral("jrec-2")
			<< QStringLiteral("jrec-3") << QStringLiteral("jrec-4");
		QCOMPARE(storedIds(), expectedIds);

		// A job that does not get that far stores nothing at all - a cancelled or
		// failed snapshot, the job's own timeout, an unreadable or a relative
		// stems_file, a bundle whose stem list is empty - and adds no track.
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
			{"jrec-8", doneSnapshot("/no/such/dir/stems.json"), -1,
				"cannot read /no/such/dir/stems.json"},
			{"jrec-9", doneSnapshot("stems.json"), -1,
				"stems_file must be an absolute path: stems.json"},
			{"jrec-10", doneSnapshot(noStemsBundleFile), -1, "no stems"},
		};
		for (const NoRecordCase& testCase : noRecordCases)
		{
			outcome = runSplit(testCase.id, testCase.snapshot, "song.wav",
				testCase.jobTimeoutMs);
			QCOMPARE(outcome.finishedCount, 0);
			QCOMPARE(outcome.failedCount, 1);
			QCOMPARE(outcome.failure, testCase.failure);
			QVERIFY2(!findAiJobRecord(song, testCase.id).has_value(),
				qPrintable(QStringLiteral("%1 stored a record").arg(testCase.id)));
		}
		QCOMPARE(storedIds(), expectedIds);
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBeforeFailures);

		// A job id the records refuse - the sidecar answers what it likes - is only
		// reported: the split still ends finished(2) with its two tracks in the
		// song, stores no record and does not fail.
		outcome = runSplit("jrec/3", doneSnapshot(bundleFile), "song.wav");
		QCOMPARE(outcome.finishedCount, 1);
		QCOMPARE(outcome.tracksAdded, 2);
		QCOMPARE(outcome.failedCount, 0);
		QCOMPARE(static_cast<int>(song->tracks().size()), tracksBeforeFailures + 2);
		QVERIFY(!findAiJobRecord(song, "jrec/3").has_value());
		QCOMPARE(storedIds(), expectedIds);

		// A project that only ever saw jobs that ended without a record still holds
		// no <aidata> element at all.
		song->clearProject();
		const QString freshFile = dir.path() + "/fresh.mmp";
		QVERIFY(song->saveProjectFile(freshFile));
		song->loadProject(freshFile);
		QVERIFY2(song->aiData().isNull(), "the fresh project has an <aidata> element");
		const int freshTracks = static_cast<int>(song->tracks().size());
		for (const NoRecordCase& testCase : noRecordCases)
		{
			outcome = runSplit(testCase.id + "-fresh", testCase.snapshot, "song.wav",
				testCase.jobTimeoutMs);
			QCOMPARE(outcome.finishedCount, 0);
			QCOMPARE(outcome.failedCount, 1);
		}
		QCOMPARE(static_cast<int>(song->tracks().size()), freshTracks);
		QVERIFY2(song->aiData().isNull(), "a job that stores nothing created an "
			"<aidata> element");
		QCOMPARE(static_cast<int>(aiJobRecords(song).size()), 0);
	}
};

QTEST_GUILESS_MAIN(StemSplitJobTest)

#include "StemSplitJobTest.moc"
