/*
 * AiSidecarClientTest.cpp - unit tests for lmms::ai::submitJob, jobStatus,
 *                           jobResult and launchSidecar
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

#include <memory>

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QQueue>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include "AiSidecarClient.h"

namespace {

// A fake AI sidecar: a QTcpServer on 127.0.0.1 that answers every request
// with the next canned response and records the requests it saw. The client
// processes events while it waits, so this runs in the test thread.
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
		QByteArray location; // adds a Location header when not empty
		bool answer = true; // false: accept the connection, never answer
	};

	FakeSidecar()
	{
		m_ok = m_server.listen(QHostAddress::LocalHost, 0);
		connect(&m_server, &QTcpServer::newConnection,
			this, [this]() { acceptConnection(); });
	}

	~FakeSidecar() override
	{
		// Close every connection while the members its lambdas touch are
		// still alive: a socket left connected would emit disconnected() from
		// ~QTcpSocket, after ~FakeSidecar already destroyed m_conns.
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
		QByteArray out =
			"HTTP/1.1 " + QByteArray::number(response.status) + " fake\r\n";
		if (!response.location.isEmpty())
		{
			out += "Location: " + response.location + "\r\n";
		}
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
};

// Writes an executable shell script into `dir`, so launcher tests never use
// fixed paths. Returns its path, or an empty string on failure.
QString writeScript(const QTemporaryDir& dir, const QString& name,
	const QByteArray& body)
{
	const QString path = dir.filePath(name);
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly))
	{
		return QString();
	}
	file.write(body);
	file.close();
	file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner
		| QFileDevice::ExeOwner | QFileDevice::ReadGroup | QFileDevice::ExeGroup
		| QFileDevice::ReadOther | QFileDevice::ExeOther);
	return path;
}

// True when the pid a script wrote into `pidFile` still has a /proc entry.
bool pidAlive(const QString& pidFile)
{
	QFile file(pidFile);
	if (!file.open(QIODevice::ReadOnly))
	{
		return false;
	}
	const QByteArray pid = file.readAll().trimmed();
	if (pid.isEmpty())
	{
		return false;
	}
	return QFileInfo::exists(QStringLiteral("/proc/") + QString::fromLatin1(pid));
}

// A port nothing is listening on: an OS-picked port, closed again.
quint16 closedPort()
{
	QTcpServer server;
	if (!server.listen(QHostAddress::LocalHost, 0))
	{
		return 0;
	}
	const quint16 port = server.serverPort();
	server.close();
	return port;
}

QJsonObject parsedJson(const QByteArray& text)
{
	return QJsonDocument::fromJson(text).object();
}

} // namespace

class AiSidecarClientTest : public QObject
{
	Q_OBJECT

private slots:
	void testSubmitJobSuccess()
	{
		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", QByteArray(), true});

		QJsonObject params;
		params.insert("input", "song.wav");
		params.insert("stem_count", 2);

		QString jobId;
		QString error("sentinel");
		QVERIFY(lmms::ai::submitJob(fake.port(), "demucs", "separate", params,
			&jobId, &error));
		QCOMPARE(jobId, QString("j7"));
		QCOMPARE(error, QString("sentinel"));
		QCOMPARE(fake.requestCount(), 1);

		const QByteArray request = fake.request(0);
		QVERIFY(request.startsWith("POST /jobs HTTP/1.1\r\n"));
		QVERIFY(request.toLower().contains("content-type: application/json"));

		const int bodyStart = request.indexOf("\r\n\r\n") + 4;
		QVERIFY(bodyStart > 3);
		const QJsonObject sent = parsedJson(request.mid(bodyStart));
		const QStringList keys = sent.keys();
		QCOMPARE(keys.count(), 3);
		QVERIFY(keys.contains("backend"));
		QVERIFY(keys.contains("task"));
		QVERIFY(keys.contains("params"));
		QCOMPARE(sent.value("backend").toString(), QString("demucs"));
		QCOMPARE(sent.value("task").toString(), QString("separate"));
		QVERIFY(sent.value("params").toObject() == params);

		// An empty params is still sent, as {}.
		fake.enqueue({202, "{\"job_id\":\"j8\"}", QByteArray(), true});
		QString jobId2;
		QVERIFY(lmms::ai::submitJob(fake.port(), "mockgen", "generate",
			QJsonObject(), &jobId2, &error));
		QCOMPARE(jobId2, QString("j8"));
		QCOMPARE(fake.requestCount(), 2);
		const QByteArray request2 = fake.request(1);
		const QJsonObject sent2 =
			parsedJson(request2.mid(request2.indexOf("\r\n\r\n") + 4));
		QVERIFY(sent2.value("params").isObject());
		QVERIFY(sent2.value("params").toObject().isEmpty());
	}

	void testSubmitJobFailureMessages()
	{
		struct Case
		{
			FakeSidecar::Response response;
			QString message;
		};
		const QList<Case> cases = {
			{{200, "{\"job_id\":\"j7\"}", QByteArray(), true},
				"HTTP 200 from /jobs"},
			{{202, "{\"id\":\"j7\"}", QByteArray(), true},
				"missing job_id in /jobs"},
			{{202, "{\"job_id\":7}", QByteArray(), true},
				"missing job_id in /jobs"},
			{{202, "{\"job_id\":\"\"}", QByteArray(), true},
				"missing job_id in /jobs"},
			{{422, "{\"error\":{\"code\":\"unknown_backend\","
					"\"message\":\"no backend mockgen\",\"retryable\":false}}",
				QByteArray(), true},
				"unknown_backend: no backend mockgen"},
			{{202, "not json", QByteArray(), true},
				"invalid JSON from /jobs"},
			{{202, "[1,2]", QByteArray(), true},
				"invalid JSON from /jobs"},
		};

		FakeSidecar fake;
		QVERIFY(fake.ok());
		for (const Case& testCase : cases)
		{
			fake.enqueue(testCase.response);
			QString jobId("sentinel");
			QString error("sentinel");
			QVERIFY(!lmms::ai::submitJob(fake.port(), "demucs", "separate",
				QJsonObject(), &jobId, &error));
			QCOMPARE(error, testCase.message);
			QCOMPARE(jobId, QString("sentinel"));
		}
		QCOMPARE(fake.requestCount(), static_cast<int>(cases.size()));
	}

	void testJobStatusPassesSnapshotThrough()
	{
		FakeSidecar fake;
		QVERIFY(fake.ok());
		const QByteArray snapshot =
			"{\"job_id\":\"j7\",\"backend\":\"demucs\",\"task\":\"separate\","
			"\"state\":\"queued\",\"progress\":null,"
			"\"meta\":{\"layers\":[\"htdemucs\",{\"stem\":\"drums\"}]}}";
		fake.enqueue({200, snapshot, QByteArray(), true});

		QJsonObject status;
		QString error("sentinel");
		QVERIFY(lmms::ai::jobStatus(fake.port(), "j7", &status, &error));
		QCOMPARE(error, QString("sentinel"));
		QCOMPARE(fake.requestCount(), 1);
		QVERIFY(fake.request(0).startsWith("GET /jobs/j7 HTTP/1.1\r\n"));

		QVERIFY(status == parsedJson(snapshot));
		QVERIFY(status.contains("progress"));
		QVERIFY(status.value("progress").isNull());
	}

	void testJobStatusFailureMessages()
	{
		struct Case
		{
			FakeSidecar::Response response;
			QString message;
		};
		const QList<Case> cases = {
			{{404, "{\"error\":{\"code\":\"unknown_job\",\"message\":"
					"\"no job j7 (it may have expired)\",\"retryable\":false}}",
				QByteArray(), true},
				"unknown_job: no job j7 (it may have expired)"},
			{{422, "{\"error\":{\"message\":\"bad request\"}}",
				QByteArray(), true},
				"bad request"},
			{{404, "{\"error\":{\"code\":\"unknown_job\",\"message\":\"gone\","
					"\"retryable\":false}}", QByteArray(), true},
				"unknown_job: gone"},
			{{500, "boom", QByteArray(), true},
				"HTTP 500 from /jobs/j7"},
			{{404, "{\"error\":{\"code\":\"unknown_job\",\"message\":\"\","
					"\"retryable\":false}}", QByteArray(), true},
				"HTTP 404 from /jobs/j7"},
			{{200, "not json", QByteArray(), true},
				"invalid JSON from /jobs/j7"},
			{{200, "[1,2]", QByteArray(), true},
				"invalid JSON from /jobs/j7"},
			{{200, "", QByteArray(), true},
				"invalid JSON from /jobs/j7"},
		};

		FakeSidecar fake;
		QVERIFY(fake.ok());
		for (const Case& testCase : cases)
		{
			fake.enqueue(testCase.response);
			QJsonObject status;
			QString error("sentinel");
			QVERIFY(!lmms::ai::jobStatus(fake.port(), "j7", &status, &error));
			QCOMPARE(error, testCase.message);
			QVERIFY(status.isEmpty());
		}
		QCOMPARE(fake.requestCount(), static_cast<int>(cases.size()));
	}

	void testJobStatusDoesNotFollowRedirects()
	{
		FakeSidecar fake;
		QVERIFY(fake.ok());
		// A redirect on the same fake that the client must not follow - even
		// though a good answer waits behind it.
		const QByteArray location =
			"http://127.0.0.1:" + QByteArray::number(fake.port()) + "/jobs/j8";
		fake.enqueue({302, QByteArray(), location, true});
		fake.enqueue({200, "{\"job_id\":\"j8\"}", QByteArray(), true});

		QJsonObject status;
		QString error("sentinel");
		QVERIFY(!lmms::ai::jobStatus(fake.port(), "j7", &status, &error));
		QCOMPARE(error, QString("HTTP 302 from /jobs/j7"));
		QCOMPARE(fake.requestCount(), 1);
	}

	void testJobResult()
	{
		struct Case
		{
			QByteArray snapshot;
			bool succeeds;
			QString message; // expected error when it fails
			QByteArray result; // expected result object when it succeeds
		};
		const QList<Case> cases = {
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"progress\":1,"
				"\"result\":{\"out\":\"stems.json\",\"count\":4}}",
				true, QString(),
				"{\"out\":\"stems.json\",\"count\":4}"},
			// A result object wins over a failed state.
			{"{\"job_id\":\"j7\",\"state\":\"failed\","
				"\"error\":{\"code\":\"c\",\"message\":\"half done\"},"
				"\"result\":{\"partial\":true}}",
				true, QString(), "{\"partial\":true}"},
			{"{\"job_id\":\"j7\",\"state\":\"running\",\"progress\":0.5}",
				false, "no result for job j7", QByteArray()},
			{"{\"job_id\":\"j7\",\"state\":\"failed\",\"error\":"
				"{\"code\":\"model\",\"message\":\"model not downloaded\","
				"\"retryable\":false}}",
				false, "job j7 failed: model not downloaded", QByteArray()},
			// A failed job whose error is a plain string has no message.
			{"{\"job_id\":\"j7\",\"state\":\"failed\",\"error\":\"boom\"}",
				false, "no result for job j7", QByteArray()},
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":\"stems.json\"}",
				false, "no result for job j7", QByteArray()},
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":null}",
				false, "no result for job j7", QByteArray()},
			{"{\"job_id\":\"j7\",\"state\":\"done\",\"result\":[1]}",
				false, "no result for job j7", QByteArray()},
			// An error message without a failed state is not a failed job.
			{"{\"job_id\":\"j7\",\"state\":\"running\",\"error\":"
				"{\"code\":\"c\",\"message\":\"not yet\"}}",
				false, "no result for job j7", QByteArray()},
		};

		FakeSidecar fake;
		QVERIFY(fake.ok());
		for (const Case& testCase : cases)
		{
			fake.enqueue({200, testCase.snapshot, QByteArray(), true});
			QJsonObject result;
			result.insert("untouched", true);
			QString error("sentinel");
			const bool ok = lmms::ai::jobResult(fake.port(), "j7", &result,
				&error);
			if (testCase.succeeds)
			{
				QVERIFY(ok);
				QCOMPARE(error, QString("sentinel"));
				QVERIFY(result == parsedJson(testCase.result));
			}
			else
			{
				QVERIFY(!ok);
				QCOMPARE(error, testCase.message);
				// *result stays untouched in every failing case.
				QVERIFY(result.keys() == QStringList({"untouched"}));
				QVERIFY(result.value("untouched").toBool());
			}
		}
		QCOMPARE(fake.requestCount(), static_cast<int>(cases.size()));
	}

	void testCannotReachDeadPort()
	{
		const quint16 deadPort = closedPort();
		QVERIFY(deadPort != 0);

		QJsonObject status;
		QString error;
		QVERIFY(!lmms::ai::jobStatus(deadPort, "j7", &status, &error));
		QCOMPARE(error, QString("cannot reach http://127.0.0.1:%1/jobs/j7")
			.arg(deadPort));

		QString jobId;
		QVERIFY(!lmms::ai::submitJob(deadPort, "demucs", "separate",
			QJsonObject(), &jobId, &error));
		QCOMPARE(error,
			QString("cannot reach http://127.0.0.1:%1/jobs").arg(deadPort));
	}

	void testRequestTimeouts()
	{
		FakeSidecar fake;
		QVERIFY(fake.ok());
		for (int i = 0; i < 3; ++i)
		{
			fake.enqueue({200, QByteArray(), QByteArray(), false});
		}

		QElapsedTimer clock;
		QString error;

		clock.start();
		QJsonObject status;
		QVERIFY(!lmms::ai::jobStatus(fake.port(), "j7", &status, &error, 400));
		const qint64 statusElapsed = clock.elapsed();
		QCOMPARE(error, QString("sidecar request timed out after 400 ms"));
		QVERIFY2(statusElapsed >= 350 && statusElapsed < 3000,
			qPrintable(QStringLiteral("elapsed %1").arg(statusElapsed)));

		clock.start();
		QString jobId;
		QVERIFY(!lmms::ai::submitJob(fake.port(), "demucs", "separate",
			QJsonObject(), &jobId, &error, 400));
		QCOMPARE(error, QString("sidecar request timed out after 400 ms"));

		clock.start();
		QJsonObject result;
		QVERIFY(!lmms::ai::jobResult(fake.port(), "j7", &result, &error, 400));
		QCOMPARE(error, QString("sidecar request timed out after 400 ms"));

		// A call that leaves timeoutMs at its default times out at 10000 ms.
		fake.enqueue({200, QByteArray(), QByteArray(), false});
		clock.start();
		QJsonObject status2;
		QVERIFY(!lmms::ai::jobStatus(fake.port(), "j7", &status2, &error));
		const qint64 defaultElapsed = clock.elapsed();
		QCOMPARE(error, QString("sidecar request timed out after 10000 ms"));
		QVERIFY2(defaultElapsed >= 9900 && defaultElapsed < 15000,
			qPrintable(QStringLiteral("elapsed %1").arg(defaultElapsed)));
	}

	void testInvalidPortsSendNothing()
	{
		FakeSidecar fake;
		QVERIFY(fake.ok());

		const QList<int> badPorts = {0, -1, 65536, 70000};
		for (const int port : badPorts)
		{
			const QString message =
				QStringLiteral("invalid sidecar port %1").arg(port);
			QString error("sentinel");

			QString jobId;
			QVERIFY(!lmms::ai::submitJob(port, "demucs", "separate",
				QJsonObject(), &jobId, &error));
			QCOMPARE(error, message);

			QJsonObject status;
			QVERIFY(!lmms::ai::jobStatus(port, "j7", &status, &error));
			QCOMPARE(error, message);

			QJsonObject result;
			QVERIFY(!lmms::ai::jobResult(port, "j7", &result, &error));
			QCOMPARE(error, message);
		}
		QCOMPARE(fake.requestCount(), 0);
	}

	void testBoundaryPortsAreSentTo()
	{
		// 1 and 65535 are ordinary ports: with nothing listening there the
		// error is "cannot reach ...", never "invalid sidecar port ...".
		QString error;

		QJsonObject status;
		QVERIFY(!lmms::ai::jobStatus(1, "j7", &status, &error));
		QCOMPARE(error, QString("cannot reach http://127.0.0.1:1/jobs/j7"));

		QString jobId;
		QVERIFY(!lmms::ai::submitJob(65535, "demucs", "separate", QJsonObject(),
			&jobId, &error));
		QCOMPARE(error, QString("cannot reach http://127.0.0.1:65535/jobs"));
	}

	void testLauncherRecordsArgumentsAndEnvironment()
	{
		qputenv("DZ_WP1005_ENV", "kept");

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString script = writeScript(dir, "sidecar.sh",
			"#!/bin/sh\n"
			"args=\"$1\"\n"
			"shift\n"
			"for a in \"$@\"; do printf '%s\\n' \"$a\" >> \"$args\"; done\n"
			"printf 'env=%s\\n' \"$DZ_WP1005_ENV\" >> \"$args\"\n"
			"echo \"SIDECAR_PORT=41234\"\n");
		QVERIFY(!script.isEmpty());

		int port = -7;
		QString error("sentinel");
		const std::unique_ptr<QProcess> process = lmms::ai::launchSidecar(
			script, {dir.filePath("sidecar-args.txt"), "serve"}, &port, &error);
		QVERIFY(process != nullptr);
		QCOMPARE(port, 41234);
		QCOMPARE(error, QString("sentinel"));
		process->waitForFinished(5000); // the caller owns - and cleans up - the process

		QFile file(dir.filePath("sidecar-args.txt"));
		QVERIFY(file.open(QIODevice::ReadOnly));
		QCOMPARE(QString::fromUtf8(file.readAll()),
			QString("serve\n--port\n0\nenv=kept\n"));
	}

	void testLauncherFindsPortAmongOtherLines()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString script = writeScript(dir, "sidecar.sh",
			"#!/bin/sh\n"
			"echo \"sidecar starting\"\n"
			"echo \"loading models\"\n"
			"echo \"INFO ready SIDECAR_PORT=41234 listening\"\n");
		QVERIFY(!script.isEmpty());

		int port = -7;
		QString error("sentinel");
		const std::unique_ptr<QProcess> process =
			lmms::ai::launchSidecar(script, QStringList(), &port, &error);
		QVERIFY(process != nullptr);
		QCOMPARE(port, 41234);
		QCOMPARE(error, QString("sentinel"));
		process->waitForFinished(5000);
	}

	void testLauncherSkipsInvalidAnnouncements()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString skipped = writeScript(dir, "skipped.sh",
			"#!/bin/sh\n"
			"echo \"SIDECAR_PORT=abc\"\n"
			"echo \"SIDECAR_PORT=0\"\n"
			"echo \"SIDECAR_PORT=70000\"\n"
			"echo \"SIDECAR_PORT=65536\"\n"
			"echo \"SIDECAR_PORT=65535\"\n");
		QVERIFY(!skipped.isEmpty());

		int port = -7;
		QString error;
		const std::unique_ptr<QProcess> process =
			lmms::ai::launchSidecar(skipped, QStringList(), &port, &error);
		QVERIFY(process != nullptr);
		QCOMPARE(port, 65535);
		process->waitForFinished(5000);

		const QString one = writeScript(dir, "one.sh",
			"#!/bin/sh\n"
			"echo \"SIDECAR_PORT=1\"\n");
		QVERIFY(!one.isEmpty());
		port = -7;
		const std::unique_ptr<QProcess> process2 =
			lmms::ai::launchSidecar(one, QStringList(), &port, &error);
		QVERIFY(process2 != nullptr);
		QCOMPARE(port, 1);
		process2->waitForFinished(5000);
	}

	void testLauncherDigitsJoinUpAcrossReads()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		// The number is only complete once "234" arrives and a non-digit (the
		// newline) follows: the announcement is 41234, not 41.
		const QString script = writeScript(dir, "split.sh",
			"#!/bin/sh\n"
			"printf 'SIDECAR_PORT=41'\n"
			"sleep 0.5\n"
			"printf '234\\n'\n");
		QVERIFY(!script.isEmpty());

		int port = -7;
		QString error("sentinel");
		const std::unique_ptr<QProcess> process =
			lmms::ai::launchSidecar(script, QStringList(), &port, &error, 5000);
		QVERIFY(process != nullptr);
		QCOMPARE(port, 41234);
		QCOMPARE(error, QString("sentinel"));
		process->waitForFinished(5000);
	}

	void testLauncherOpenDigitsAnnounceNothing()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		// Digits still open and the process keeps running: not a number yet,
		// so nothing was ever announced.
		const QString script = writeScript(dir, "open.sh",
			"#!/bin/sh\n"
			"echo $$ > \"$1\"\n"
			"printf 'SIDECAR_PORT=41'\n"
			"exec sleep 10\n");
		QVERIFY(!script.isEmpty());

		const QString pidFile = dir.filePath("pid");
		int port = -7;
		QString error;
		QElapsedTimer clock;
		clock.start();
		const std::unique_ptr<QProcess> process =
			lmms::ai::launchSidecar(script, {pidFile}, &port, &error, 600);
		const qint64 elapsed = clock.elapsed();
		QVERIFY(process == nullptr);
		QCOMPARE(error, QString("sidecar did not announce a port"));
		QCOMPARE(port, -7);
		QVERIFY2(elapsed >= 550,
			qPrintable(QStringLiteral("elapsed %1").arg(elapsed)));
		QVERIFY2(!pidAlive(pidFile),
			"the sidecar of the failed call is still running");
	}

	void testLauncherLastLineWithoutNewline()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		// The process stops, so its output has ended: the number is complete
		// even without a newline, and the (finished) process is returned.
		const QString script = writeScript(dir, "eof.sh",
			"#!/bin/sh\n"
			"printf 'SIDECAR_PORT=41234'");
		QVERIFY(!script.isEmpty());

		int port = -7;
		QString error("sentinel");
		const std::unique_ptr<QProcess> process =
			lmms::ai::launchSidecar(script, QStringList(), &port, &error, 5000);
		QVERIFY(process != nullptr);
		QCOMPARE(port, 41234);
		QCOMPARE(error, QString("sentinel"));
	}

	void testLauncherDeadlineIsOneDeadline()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		// A line every 0.4 s, announcing only after about 1.6 s.
		const QString script = writeScript(dir, "tick.sh",
			"#!/bin/sh\n"
			"echo $$ > \"$1\"\n"
			"i=0\n"
			"while [ $i -lt 4 ]; do\n"
			"  echo \"tick $i\"\n"
			"  i=$((i+1))\n"
			"  sleep 0.4\n"
			"done\n"
			"echo \"SIDECAR_PORT=45678\"\n");
		QVERIFY(!script.isEmpty());

		const QString pidFile = dir.filePath("pid");
		int port = -7;
		QString error;

		// Output does not extend the deadline: at 1000 ms this fails, returns
		// at about 1000 ms (the script would announce at ~1600 ms) and leaves
		// no process behind.
		QElapsedTimer clock;
		clock.start();
		const std::unique_ptr<QProcess> timedOut =
			lmms::ai::launchSidecar(script, {pidFile}, &port, &error, 1000);
		const qint64 elapsed = clock.elapsed();
		QVERIFY(timedOut == nullptr);
		QCOMPARE(error, QString("sidecar did not announce a port"));
		QCOMPARE(port, -7);
		QVERIFY2(elapsed >= 950 && elapsed < 1500,
			qPrintable(QStringLiteral("elapsed %1").arg(elapsed)));
		QVERIFY2(!pidAlive(pidFile),
			"the timed-out sidecar is still running");

		// The same script succeeds when the deadline has not passed.
		port = -7;
		const std::unique_ptr<QProcess> process =
			lmms::ai::launchSidecar(script, {pidFile}, &port, &error, 6000);
		QVERIFY(process != nullptr);
		QCOMPARE(port, 45678);
		process->waitForFinished(5000);
	}

	void testLauncherIgnoresStandardError()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString script = writeScript(dir, "stderr.sh",
			"#!/bin/sh\n"
			"echo $$ > \"$1\"\n"
			"echo \"SIDECAR_PORT=41111\" >&2\n"
			"exec sleep 10\n");
		QVERIFY(!script.isEmpty());

		const QString pidFile = dir.filePath("pid");
		int port = -7;
		QString error;
		const std::unique_ptr<QProcess> process =
			lmms::ai::launchSidecar(script, {pidFile}, &port, &error, 600);
		QVERIFY(process == nullptr);
		QCOMPARE(error, QString("sidecar did not announce a port"));
		QCOMPARE(port, -7);
		QVERIFY2(!pidAlive(pidFile),
			"the sidecar of the failed call is still running");
	}

	void testLauncherExitsWithoutAnnouncing()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString script = writeScript(dir, "quiet.sh",
			"#!/bin/sh\n"
			"echo \"ready\"\n");
		QVERIFY(!script.isEmpty());

		int port = -7;
		QString error;
		QElapsedTimer clock;
		clock.start();
		const std::unique_ptr<QProcess> process =
			lmms::ai::launchSidecar(script, QStringList(), &port, &error, 10000);
		const qint64 elapsed = clock.elapsed();
		QVERIFY(process == nullptr);
		QCOMPARE(error, QString("sidecar did not announce a port"));
		QCOMPARE(port, -7);
		// The process stopping ends the wait - no waiting out timeoutMs.
		QVERIFY2(elapsed < 3000,
			qPrintable(QStringLiteral("elapsed %1").arg(elapsed)));
	}

	void testLauncherCannotStartProgram()
	{
		int port = -7;
		QString error;
		const std::unique_ptr<QProcess> process = lmms::ai::launchSidecar(
			"/nonexistent/dz-sidecar-42", {"serve"}, &port, &error);
		QVERIFY(process == nullptr);
		QCOMPARE(error, QString("cannot start /nonexistent/dz-sidecar-42"));
		QCOMPARE(port, -7);
	}

	void testEndToEndLaunchSubmitAndResult()
	{
		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j9\"}", QByteArray(), true});
		fake.enqueue({200, "{\"job_id\":\"j9\",\"state\":\"done\",\"progress\":1,"
			"\"result\":{\"stems\":\"stems.json\"}}", QByteArray(), true});

		// The launcher fake announces the port of the fake HTTP server.
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString script = writeScript(dir, "announce.sh",
			"#!/bin/sh\n"
			"echo \"SIDECAR_PORT=$1\"\n");
		QVERIFY(!script.isEmpty());

		int port = -7;
		QString error("sentinel");
		const std::unique_ptr<QProcess> process = lmms::ai::launchSidecar(
			script, {QString::number(fake.port())}, &port, &error);
		QVERIFY(process != nullptr);
		QCOMPARE(port, fake.port());
		QCOMPARE(error, QString("sentinel"));
		process->waitForFinished(5000);

		QString jobId;
		QVERIFY(lmms::ai::submitJob(port, "demucs", "separate",
			QJsonObject(), &jobId, &error));
		QCOMPARE(jobId, QString("j9"));

		QJsonObject result;
		QVERIFY(lmms::ai::jobResult(port, "j9", &result, &error));
		QCOMPARE(result.value("stems").toString(), QString("stems.json"));
		QCOMPARE(error, QString("sentinel"));
		QCOMPARE(fake.requestCount(), 2);
	}
};

QTEST_GUILESS_MAIN(AiSidecarClientTest)

#include "AiSidecarClientTest.moc"
