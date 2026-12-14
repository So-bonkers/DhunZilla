/*
 * AceMusicClientTest.cpp - unit tests for lmms::AceMusicClient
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

#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include "AceMusicClient.h"

namespace {

using namespace lmms;

// A fake ACE Music service on 127.0.0.1: it records every request and answers
// from scripts kept per request line ("GET /api/identity"). The answers of one
// script are used in order and the last one repeats. It works on the event
// loop of the test thread, like the client does.
//
// JSON fixtures are built with QJsonObject and escaped strings: raw string
// literals in this file break moc 5.15.
class FakeAceServer : public QObject
{
public:
	enum class Kind { Answer, Stay };

	struct Response
	{
		Kind kind = Kind::Answer;
		int status = 200;
		QByteArray body;
	};

	FakeAceServer()
	{
		m_ok = m_server.listen(QHostAddress::LocalHost, 0);
		connect(&m_server, &QTcpServer::newConnection,
			this, [this]() { acceptConnection(); });
	}

	~FakeAceServer() override
	{
		const QList<QTcpSocket*> sockets = m_server.findChildren<QTcpSocket*>();
		for (QTcpSocket* socket : sockets)
		{
			socket->abort();
		}
		qDeleteAll(m_conns);
		m_conns.clear();
	}

	bool ok() const { return m_ok; }
	QString url() const
	{
		return QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort());
	}

	//! The next answer of the script whose request line starts with `route`.
	void answer(const QString& route, int status, const QByteArray& body)
	{
		Response response;
		response.status = status;
		response.body = body;
		m_scripts[route].append(response);
	}
	void answerJson(const QString& route, int status, const QJsonObject& body)
	{
		answer(route, status, QJsonDocument(body).toJson(QJsonDocument::Compact));
	}
	void stay(const QString& route)
	{
		Response response;
		response.kind = Kind::Stay;
		m_scripts[route].append(response);
	}

	QStringList requestLines() const { return m_lines; }
	int count(const QString& linePrefix) const
	{
		int n = 0;
		for (const QString& line : m_lines)
		{
			n += line.startsWith(linePrefix) ? 1 : 0;
		}
		return n;
	}
	QJsonObject bodyOf(const QString& linePrefix, int index = 0) const
	{
		int seen = 0;
		for (int i = 0; i < m_lines.size(); ++i)
		{
			if (m_lines.at(i).startsWith(linePrefix) && seen++ == index)
			{
				const QByteArray& request = m_requests.at(i);
				const int headerEnd = request.indexOf("\r\n\r\n");
				return QJsonDocument::fromJson(request.mid(headerEnd + 4)).object();
			}
		}
		return QJsonObject();
	}
	QByteArray headerOf(const QString& linePrefix, const QByteArray& name) const
	{
		for (int i = 0; i < m_lines.size(); ++i)
		{
			if (m_lines.at(i).startsWith(linePrefix))
			{
				for (const QByteArray& line : m_requests.at(i).split('\n'))
				{
					if (line.toLower().startsWith(name.toLower() + ':'))
					{
						return line.mid(name.size() + 1).trimmed();
					}
				}
			}
		}
		return QByteArray();
	}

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
			conn->bodyNeeded = 0;
			for (const QByteArray& line : conn->request.left(conn->headerEnd).split('\n'))
			{
				if (line.toLower().startsWith("content-length:"))
				{
					conn->bodyNeeded = line.mid(line.indexOf(':') + 1).trimmed().toLongLong();
				}
			}
		}
		if (conn->request.size() - conn->headerEnd - 4 < conn->bodyNeeded)
		{
			return;
		}
		answerRequest(conn);
	}

	void answerRequest(Conn* conn)
	{
		const int lineEnd = conn->request.indexOf(" HTTP");
		const QString line = QString::fromUtf8(conn->request.left(lineEnd + 5));
		m_requests.append(conn->request);
		m_lines.append(line);

		Response response;
		response.status = 404;
		response.body = "{\"error\":\"no route\"}";
		for (auto it = m_scripts.begin(); it != m_scripts.end(); ++it)
		{
			if (line.startsWith(it.key()))
			{
				int& used = m_used[it.key()];
				response = it.value().at(qMin(used, it.value().size() - 1));
				++used;
				break;
			}
		}
		if (response.kind == Kind::Stay)
		{
			return;
		}

		QByteArray out = "HTTP/1.1 " + QByteArray::number(response.status) + " fake\r\n";
		out += "Content-Type: application/json\r\nConnection: close\r\n";
		out += "Content-Length: " + QByteArray::number(response.body.size()) + "\r\n\r\n";
		out += response.body;
		conn->socket->write(out);
		conn->socket->disconnectFromHost();
	}

	QTcpServer m_server;
	bool m_ok = false;
	QList<QByteArray> m_requests;
	QStringList m_lines;
	QMap<QString, QList<Response>> m_scripts;
	QMap<QString, int> m_used;
	QList<Conn*> m_conns;
};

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

const QString SongId = QStringLiteral("0123456789abcdef0123456789abcdef");
const QString SongPath = QStringLiteral("/api/sessions/") + SongId;

QJsonObject identityOk()
{
	QJsonObject object;
	object["service"] = QStringLiteral("acemusic");
	object["version"] = QStringLiteral("0.1.0");
	return object;
}

QJsonObject createOk()
{
	QJsonObject object;
	object["id"] = SongId;
	object["status"] = QStringLiteral("queued");
	return object;
}

QJsonObject progressEvent(int seq, const QString& stage, int tokens)
{
	QJsonObject event;
	event["event"] = QStringLiteral("lm_progress");
	event["seq"] = seq;
	event["id"] = SongId;
	event["elapsed"] = 1.5;
	event["stage"] = stage;
	event["tokens"] = tokens;
	return event;
}

QJsonObject eventsReply(const QJsonArray& events, const QString& status)
{
	QJsonObject object;
	object["events"] = events;
	object["status"] = status;
	return object;
}

//! A server that runs the happy path up to the song's events.
void scriptStart(FakeAceServer& server)
{
	server.answerJson("GET /api/identity", 200, identityOk());
	server.answerJson("POST /api/sessions HTTP", 200, createOk());
}

AceMusicRequest songOf(const QString& caption)
{
	AceMusicRequest request;
	request.caption = caption;
	request.duration = 60;
	return request;
}

} // namespace

class AceMusicClientTest : public QObject
{
	Q_OBJECT
private slots:
	void testBaseUrlAndTimeout()
	{
		AceMusicClient client;
		QCOMPARE(client.baseUrl(), QString("http://127.0.0.1:23765"));
		QCOMPARE(client.requestTimeout(), 60000);
		QCOMPARE(AceMusicClient::PollIntervalMs, 500);
		client.setBaseUrl("  http://127.0.0.1:5000//  ");
		QCOMPARE(client.baseUrl(), QString("http://127.0.0.1:5000"));
		client.setRequestTimeout(1234);
		QCOMPARE(client.requestTimeout(), 1234);
		QVERIFY(!client.isBusy());
	}

	void testSuccessWritesWavAndReportsProgress()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString out = dir.filePath("song.wav");

		FakeAceServer server;
		QVERIFY(server.ok());
		scriptStart(server);
		server.answerJson("GET " + SongPath + "/events?since=0", 200,
			eventsReply(QJsonArray{progressEvent(1, "plan", 40),
				progressEvent(2, "plan", 12), progressEvent(3, "music", 750),
				[]() { QJsonObject e; e["event"] = "other"; e["seq"] = 4; return e; }()},
				"running"));
		server.answerJson("GET " + SongPath + "/events?since=4", 200,
			eventsReply(QJsonArray{progressEvent(5, "music", 1499)}, "complete"));
		QByteArray wav("RIFF\x24\x00\x00\x00WAVE", 12);
		wav.append(QByteArray(1000, '\x7f'));
		server.answer("GET " + SongPath + "/wav", 200, wav);

		AceMusicClient client;
		client.setBaseUrl(server.url());
		QSignalSpy progress(&client, &AceMusicClient::progress);
		QSignalSpy finished(&client, &AceMusicClient::finished);
		QSignalSpy failed(&client, &AceMusicClient::failed);

		AceMusicRequest request = songOf("calm piano");
		request.lyrics = "la la";
		QVERIFY(client.generate(request, out));
		QVERIFY(client.isBusy());
		// a second song is refused and changes nothing
		QVERIFY(!client.generate(songOf("other"), dir.filePath("other.wav")));

		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
		QCOMPARE(failed.count(), 0);
		QCOMPARE(finished.at(0).at(0).toString(), out);
		QVERIFY(!client.isBusy());

		QFile file(out);
		QVERIFY(file.open(QIODevice::ReadOnly));
		QCOMPARE(file.readAll(), wav);

		QCOMPARE(progress.count(), 4);
		QCOMPARE(progress.at(0).at(0).toString(), QString("plan"));
		QCOMPARE(progress.at(0).at(1).toDouble(), 0.0);
		QCOMPARE(progress.at(1).at(0).toString(), QString("plan"));
		QCOMPARE(progress.at(2).at(0).toString(), QString("music"));
		QCOMPARE(progress.at(2).at(1).toDouble(), 0.5);
		QVERIFY(qAbs(progress.at(3).at(1).toDouble() - 1499 / 1500.0) < 1e-9);

		// the requests, in order
		const QStringList lines = server.requestLines();
		QCOMPARE(lines.size(), 5);
		QVERIFY(lines.at(0).startsWith("GET /api/identity"));
		QVERIFY(lines.at(1).startsWith("POST /api/sessions HTTP"));
		QVERIFY(lines.at(2).startsWith("GET " + SongPath + "/events?since=0"));
		QVERIFY(lines.at(3).startsWith("GET " + SongPath + "/events?since=4"));
		QVERIFY(lines.at(4).startsWith("GET " + SongPath + "/wav"));
		QCOMPARE(server.headerOf("POST /api/sessions HTTP", "content-type"),
			QByteArray("application/json"));

		const QJsonObject body = server.bodyOf("POST /api/sessions HTTP");
		QCOMPARE(body.keys(), QStringList({"abc", "caption", "duration", "lyrics", "streaming"}));
		QCOMPARE(body.value("caption").toString(), QString("calm piano"));
		QCOMPARE(body.value("lyrics").toString(), QString("la la"));
		QCOMPARE(body.value("duration").toInt(), 60);
		QCOMPARE(body.value("streaming").toBool(true), false);
		QCOMPARE(body.value("abc").toBool(true), false);
	}

	void testOptionalBodyKeys()
	{
		QTemporaryDir dir;
		FakeAceServer server;
		scriptStart(server);
		server.answerJson("GET " + SongPath + "/events", 200,
			eventsReply(QJsonArray(), "stopped"));

		AceMusicClient client;
		client.setBaseUrl(server.url());
		QSignalSpy failed(&client, &AceMusicClient::failed);

		AceMusicRequest request = songOf("rock");
		request.seed = 0;
		request.bpm = 120;
		request.keyscale = "A minor";
		QVERIFY(client.generate(request, dir.filePath("a.wav")));
		QTRY_COMPARE(failed.count(), 1);
		QCOMPARE(failed.at(0).at(0).toString(), QString("Song stopped"));

		const QJsonObject body = server.bodyOf("POST /api/sessions HTTP");
		QCOMPARE(body.keys(), QStringList({"abc", "bpm", "caption", "duration",
			"keyscale", "lyrics", "seed", "streaming"}));
		QCOMPARE(body.value("seed").toInt(-1), 0);
		QCOMPARE(body.value("bpm").toInt(), 120);
		QCOMPARE(body.value("keyscale").toString(), QString("A minor"));
		QCOMPARE(body.value("lyrics").toString(), QString(""));
		QVERIFY(body.value("lyrics").isString());
	}

	void testTimeSignature()
	{
		for (const int beats : {3, 1, 0, -2})
		{
			QTemporaryDir dir;
			FakeAceServer server;
			scriptStart(server);
			server.answerJson("GET " + SongPath + "/events", 200,
				eventsReply(QJsonArray(), "stopped"));

			AceMusicClient client;
			client.setBaseUrl(server.url());
			QSignalSpy failed(&client, &AceMusicClient::failed);
			AceMusicRequest request = songOf("rock");
			request.timesignature = beats;
			QVERIFY(client.generate(request, dir.filePath("a.wav")));
			QTRY_COMPARE(failed.count(), 1);

			const QJsonObject body = server.bodyOf("POST /api/sessions HTTP");
			if (beats > 0)
			{
				QVERIFY(body.value("timesignature").isDouble());
				QCOMPARE(body.value("timesignature").toInt(), beats);
				QCOMPARE(body.keys(), QStringList({"abc", "caption", "duration",
					"lyrics", "streaming", "timesignature"}));
			}
			else
			{
				QVERIFY(!body.contains("timesignature"));
			}
		}
	}

	void testStatusTexts()
	{
		QTemporaryDir dir;
		struct Case { int status; QByteArray body; QString text; };
		const QList<Case> cases = {
			{503, "{\"error\":\"loading\"}", "ACE Music is still loading its models"},
			{500, "{\"error\":\"model exploded\"}", "ACE Music failed: model exploded"},
			{500, "oops", "ACE Music failed: HTTP 500"},
			{502, "{\"error\":\"\"}", "ACE Music failed: HTTP 502"},
			{400, "{\"error\":5}", "ACE Music failed: HTTP 400"},
		};
		for (const Case& c : cases)
		{
			FakeAceServer server;
			server.answerJson("GET /api/identity", 200, identityOk());
			server.answer("POST /api/sessions HTTP", c.status, c.body);

			AceMusicClient client;
			client.setBaseUrl(server.url());
			QSignalSpy failed(&client, &AceMusicClient::failed);
			QVERIFY(client.generate(songOf("x"), dir.filePath("t.wav")));
			QTRY_COMPARE(failed.count(), 1);
			QCOMPARE(failed.at(0).at(0).toString(), c.text);
			QVERIFY(!client.isBusy());
		}
	}

	void testInvalidReplies()
	{
		QTemporaryDir dir;
		// create reply without an id
		{
			FakeAceServer server;
			server.answerJson("GET /api/identity", 200, identityOk());
			server.answer("POST /api/sessions HTTP", 200, "{\"id\":\"\"}");
			AceMusicClient client;
			client.setBaseUrl(server.url());
			QSignalSpy failed(&client, &AceMusicClient::failed);
			QVERIFY(client.generate(songOf("x"), dir.filePath("t.wav")));
			QTRY_COMPARE(failed.count(), 1);
			QCOMPARE(failed.at(0).at(0).toString(), QString("ACE Music failed: invalid reply"));
		}
		// events reply without a status
		{
			FakeAceServer server;
			scriptStart(server);
			server.answer("GET " + SongPath + "/events", 200, "{\"events\":[]}");
			AceMusicClient client;
			client.setBaseUrl(server.url());
			QSignalSpy failed(&client, &AceMusicClient::failed);
			QVERIFY(client.generate(songOf("x"), dir.filePath("t.wav")));
			QTRY_COMPARE(failed.count(), 1);
			QCOMPARE(failed.at(0).at(0).toString(), QString("ACE Music failed: invalid reply"));
		}
		// a WAV that is not a WAV
		{
			FakeAceServer server;
			scriptStart(server);
			server.answerJson("GET " + SongPath + "/events", 200,
				eventsReply(QJsonArray(), "complete"));
			server.answer("GET " + SongPath + "/wav", 200, "not audio");
			AceMusicClient client;
			client.setBaseUrl(server.url());
			QSignalSpy failed(&client, &AceMusicClient::failed);
			QVERIFY(client.generate(songOf("x"), dir.filePath("t.wav")));
			QTRY_COMPARE(failed.count(), 1);
			QCOMPARE(failed.at(0).at(0).toString(), QString("ACE Music failed: invalid reply"));
			QVERIFY(!QFile::exists(dir.filePath("t.wav")));
		}
	}

	void testSongFailedTexts()
	{
		QTemporaryDir dir;
		QJsonObject errorEvent;
		errorEvent["event"] = "error";
		errorEvent["seq"] = 2;
		errorEvent["message"] = "boom";
		QJsonObject emptyError;
		emptyError["event"] = "error";
		emptyError["seq"] = 3;
		emptyError["message"] = "";

		for (const bool withError : {true, false})
		{
			FakeAceServer server;
			scriptStart(server);
			// the error arrives in an earlier reply than the failure
			server.answerJson("GET " + SongPath + "/events", 200,
				eventsReply(withError ? QJsonArray{errorEvent} : QJsonArray{emptyError},
					"running"));
			server.answerJson("GET " + SongPath + "/events", 200,
				eventsReply(QJsonArray(), "failed"));
			AceMusicClient client;
			client.setBaseUrl(server.url());
			QSignalSpy failed(&client, &AceMusicClient::failed);
			QVERIFY(client.generate(songOf("x"), dir.filePath("t.wav")));
			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 10000);
			QCOMPARE(failed.at(0).at(0).toString(),
				withError ? QString("Song failed: boom") : QString("Song failed"));
		}

		// paused
		FakeAceServer server;
		scriptStart(server);
		server.answerJson("GET " + SongPath + "/events", 200,
			eventsReply(QJsonArray(), "paused"));
		AceMusicClient client;
		client.setBaseUrl(server.url());
		QSignalSpy failed(&client, &AceMusicClient::failed);
		QVERIFY(client.generate(songOf("x"), dir.filePath("t.wav")));
		QTRY_COMPARE(failed.count(), 1);
		QCOMPARE(failed.at(0).at(0).toString(), QString("Song paused"));
	}

	void testWrongIdentityAndNoService()
	{
		QTemporaryDir dir;
		const QList<QPair<int, QByteArray>> wrong = {
			{200, "{\"service\":\"other\"}"}, {200, "[]"}, {200, "{}"},
			{404, "{\"service\":\"acemusic\"}"}, {503, "{\"service\":\"acemusic\"}"}};
		for (const auto& answer : wrong)
		{
			FakeAceServer server;
			server.answer("GET /api/identity", answer.first, answer.second);
			AceMusicClient client;
			client.setBaseUrl(server.url());
			QSignalSpy failed(&client, &AceMusicClient::failed);
			QVERIFY(client.generate(songOf("x"), dir.filePath("t.wav")));
			QTRY_COMPARE(failed.count(), 1);
			QCOMPARE(failed.at(0).at(0).toString(),
				QStringLiteral("Not an ACE Music service at %1").arg(server.url()));
			// nothing else was sent
			QCOMPARE(server.requestLines().size(), 1);
		}

		// nothing listens
		AceMusicClient client;
		const QString base = QStringLiteral("http://127.0.0.1:%1").arg(closedPort());
		client.setBaseUrl(base);
		QSignalSpy failed(&client, &AceMusicClient::failed);
		QVERIFY(client.generate(songOf("x"), dir.filePath("t.wav")));
		QTRY_COMPARE(failed.count(), 1);
		QCOMPARE(failed.at(0).at(0).toString(),
			QStringLiteral("ACE Music is not running at %1").arg(base));
	}

	void testRequestTimeout()
	{
		QTemporaryDir dir;
		FakeAceServer server;
		scriptStart(server);
		server.stay("GET " + SongPath + "/events");
		AceMusicClient client;
		client.setBaseUrl(server.url());
		client.setRequestTimeout(300);
		QSignalSpy failed(&client, &AceMusicClient::failed);
		QVERIFY(client.generate(songOf("x"), dir.filePath("t.wav")));
		QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 10000);
		QCOMPARE(failed.at(0).at(0).toString(),
			QString("ACE Music did not answer within 300 ms"));
		QVERIFY(!client.isBusy());
	}

	// Problems found before sending come from the event loop, in this order,
	// and nothing is sent.
	void testErrorsBeforeSending()
	{
		QTemporaryDir dir;
		QFile existing(dir.filePath("there.wav"));
		QVERIFY(existing.open(QIODevice::WriteOnly));
		existing.write("keep");
		existing.close();

		FakeAceServer server;
		AceMusicClient client;
		client.setBaseUrl(server.url());
		QSignalSpy failed(&client, &AceMusicClient::failed);
		QSignalSpy finished(&client, &AceMusicClient::finished);

		struct Case { AceMusicRequest request; QString out; QString text; };
		AceMusicRequest blank = songOf("   ");
		AceMusicRequest low = songOf("x");
		low.duration = 9;
		AceMusicRequest high = songOf("x");
		high.duration = 601;
		AceMusicRequest bothBad = songOf(" ");
		bothBad.duration = 5;
		const QList<Case> cases = {
			{blank, dir.filePath("a.wav"), "No caption given"},
			{low, dir.filePath("a.wav"), "Invalid duration: 9"},
			{high, dir.filePath("a.wav"), "Invalid duration: 601"},
			{bothBad, existing.fileName(), "No caption given"},
			{songOf("x"), existing.fileName(), "Output file exists: " + existing.fileName()},
			{songOf("x"), dir.path(), "Output file exists: " + dir.path()},
		};
		for (const Case& c : cases)
		{
			failed.clear();
			QVERIFY(client.generate(c.request, c.out));
			QCOMPARE(failed.count(), 0); // never from inside generate()
			QVERIFY(client.isBusy());
			QTRY_COMPARE(failed.count(), 1);
			QCOMPARE(failed.at(0).at(0).toString(), c.text);
			QVERIFY(!client.isBusy());
		}
		QCOMPARE(finished.count(), 0);
		QCOMPARE(server.requestLines().size(), 0);

		QVERIFY(existing.open(QIODevice::ReadOnly));
		QCOMPARE(existing.readAll(), QByteArray("keep"));
	}

	void testWriteFailure()
	{
		QTemporaryDir dir;
		FakeAceServer server;
		scriptStart(server);
		server.answerJson("GET " + SongPath + "/events", 200,
			eventsReply(QJsonArray(), "complete"));
		server.answer("GET " + SongPath + "/wav", 200, "RIFFxxxx");
		AceMusicClient client;
		client.setBaseUrl(server.url());
		QSignalSpy failed(&client, &AceMusicClient::failed);
		const QString out = dir.filePath("missing/folder/t.wav");
		QVERIFY(client.generate(songOf("x"), out));
		QTRY_COMPARE(failed.count(), 1);
		QCOMPARE(failed.at(0).at(0).toString(), "Could not write " + out);
	}

	// cancel(): one stop request for the song, exactly one "Cancelled" from the
	// event loop, nothing more for that song, and a new song is possible at once.
	void testCancelPostsStop()
	{
		QTemporaryDir dir;
		FakeAceServer server;
		scriptStart(server);
		server.stay("GET " + SongPath + "/events");
		server.answer("POST " + SongPath + "/stop", 200, "{}");

		AceMusicClient client;
		client.setBaseUrl(server.url());
		QSignalSpy failed(&client, &AceMusicClient::failed);
		QSignalSpy finished(&client, &AceMusicClient::finished);

		client.cancel(); // idle: nothing
		QVERIFY(!client.isBusy());

		QVERIFY(client.generate(songOf("x"), dir.filePath("t.wav")));
		QTRY_VERIFY(server.count("GET " + SongPath + "/events") == 1);
		client.cancel();
		QVERIFY(!client.isBusy());
		QCOMPARE(failed.count(), 0); // not from inside cancel()
		client.cancel();             // a second one does nothing
		QTRY_COMPARE(failed.count(), 1);
		QCOMPARE(failed.at(0).at(0).toString(), QString("Cancelled"));
		QTRY_COMPARE(server.count("POST " + SongPath + "/stop"), 1);
		QCOMPARE(server.bodyOf("POST " + SongPath + "/stop"), QJsonObject());
		QTest::qWait(900);
		QCOMPARE(failed.count(), 1);
		QCOMPARE(finished.count(), 0);
		QCOMPARE(server.count("GET " + SongPath + "/events"), 1);
		QCOMPARE(server.count("POST " + SongPath + "/stop"), 1);
	}

	// cancel() while the create request is still unanswered: the song it names
	// is stopped once the answer arrives, silently.
	void testCancelDuringCreate()
	{
		QTemporaryDir dir;
		FakeAceServer server;
		server.answerJson("GET /api/identity", 200, identityOk());
		server.stay("POST /api/sessions HTTP");
		server.answer("POST " + SongPath + "/stop", 200, "{}");

		AceMusicClient client;
		client.setBaseUrl(server.url());
		QSignalSpy failed(&client, &AceMusicClient::failed);
		QVERIFY(client.generate(songOf("x"), dir.filePath("t.wav")));
		QTRY_VERIFY(server.count("POST /api/sessions HTTP") == 1);
		client.cancel();
		QTRY_COMPARE(failed.count(), 1);
		QCOMPARE(failed.at(0).at(0).toString(), QString("Cancelled"));
		QTest::qWait(300);
		QCOMPARE(server.count("GET " + SongPath + "/events"), 0);
		QCOMPARE(failed.count(), 1);
	}

	void testCancelDuringCreateWithAnswer()
	{
		QTemporaryDir dir;
		// the answer comes after the cancel: the server answers on demand
		QTcpServer raw;
		QVERIFY(raw.listen(QHostAddress::LocalHost, 0));
		QStringList lines;
		QList<QTcpSocket*> held;
		connect(&raw, &QTcpServer::newConnection, &raw, [&]() {
			QTcpSocket* socket = raw.nextPendingConnection();
			connect(socket, &QTcpSocket::readyRead, socket, [&lines, &held, socket]() {
				const QByteArray request = socket->readAll();
				if (!request.startsWith("GET ") && !request.startsWith("POST "))
				{
					return; // the body of a request already answered or held
				}
				const QString line = QString::fromUtf8(request.left(request.indexOf(" HTTP") + 5));
				lines.append(line);
				QByteArray body;
				if (line.startsWith("GET /api/identity"))
				{
					body = "{\"service\":\"acemusic\"}";
				}
				else if (line.startsWith("POST /api/sessions HTTP"))
				{
					held.append(socket); // answered later
					return;
				}
				else
				{
					body = "{}";
				}
				socket->write("HTTP/1.1 200 ok\r\nConnection: close\r\nContent-Length: "
					+ QByteArray::number(body.size()) + "\r\n\r\n" + body);
				socket->disconnectFromHost();
			});
		});

		AceMusicClient client;
		client.setBaseUrl(QStringLiteral("http://127.0.0.1:%1").arg(raw.serverPort()));
		QSignalSpy failed(&client, &AceMusicClient::failed);
		QVERIFY(client.generate(songOf("x"), dir.filePath("t.wav")));
		QTRY_COMPARE(held.size(), 1);
		client.cancel();
		QTRY_COMPARE(failed.count(), 1);

		const QByteArray body = QJsonDocument(createOk()).toJson(QJsonDocument::Compact);
		held.at(0)->write("HTTP/1.1 200 ok\r\nConnection: close\r\nContent-Length: "
			+ QByteArray::number(body.size()) + "\r\n\r\n" + body);
		held.at(0)->disconnectFromHost();

		QTRY_VERIFY2(lines.contains("POST " + SongPath + "/stop HTTP"), qPrintable(lines.join("|")));
		QTest::qWait(300);
		QCOMPARE(failed.count(), 1);
		for (const QString& line : lines)
		{
			QVERIFY(!line.contains("/events"));
		}
	}

	void testCancelFromProgressSlot()
	{
		QTemporaryDir dir;
		FakeAceServer server;
		scriptStart(server);
		server.answerJson("GET " + SongPath + "/events", 200,
			eventsReply(QJsonArray{progressEvent(1, "plan", 1),
				progressEvent(2, "music", 10)}, "complete"));
		server.answer("GET " + SongPath + "/wav", 200, "RIFFxxxx");
		server.answer("POST " + SongPath + "/stop", 200, "{}");

		AceMusicClient client;
		client.setBaseUrl(server.url());
		QSignalSpy progress(&client, &AceMusicClient::progress);
		QSignalSpy failed(&client, &AceMusicClient::failed);
		QSignalSpy finished(&client, &AceMusicClient::finished);
		connect(&client, &AceMusicClient::progress, &client, [&client]() { client.cancel(); });
		QVERIFY(client.generate(songOf("x"), dir.filePath("t.wav")));
		QTRY_COMPARE(failed.count(), 1);
		QCOMPARE(failed.at(0).at(0).toString(), QString("Cancelled"));
		QTest::qWait(200);
		QCOMPARE(progress.count(), 1);
		QCOMPARE(finished.count(), 0);
		QCOMPARE(server.count("GET " + SongPath + "/wav"), 0);
	}

	void testGenerateAgainFromEndingSignal()
	{
		QTemporaryDir dir;
		FakeAceServer server;
		scriptStart(server);
		server.answerJson("GET " + SongPath + "/events", 200,
			eventsReply(QJsonArray(), "complete"));
		server.answer("GET " + SongPath + "/wav", 200, "RIFFxxxx");

		AceMusicClient client;
		client.setBaseUrl(server.url());
		QSignalSpy finished(&client, &AceMusicClient::finished);
		bool again = false;
		connect(&client, &AceMusicClient::finished, &client, [&]() {
			if (!again)
			{
				again = true;
				QVERIFY(client.generate(songOf("two"), dir.filePath("two.wav")));
			}
		});
		QVERIFY(client.generate(songOf("one"), dir.filePath("one.wav")));
		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 10000);
		QVERIFY(QFile::exists(dir.filePath("one.wav")));
		QVERIFY(QFile::exists(dir.filePath("two.wav")));
	}

	void testDestroyWhileBusyEmitsNothing()
	{
		QTemporaryDir dir;
		FakeAceServer server;
		scriptStart(server);
		server.stay("GET " + SongPath + "/events");

		int signalsSeen = 0;
		{
			AceMusicClient client;
			client.setBaseUrl(server.url());
			connect(&client, &AceMusicClient::failed, &client, [&]() { ++signalsSeen; });
			connect(&client, &AceMusicClient::finished, &client, [&]() { ++signalsSeen; });
			QVERIFY(client.generate(songOf("x"), dir.filePath("t.wav")));
			QTRY_VERIFY(server.count("GET " + SongPath + "/events") == 1);
		}
		QTest::qWait(300);
		QCOMPARE(signalsSeen, 0);
		QCOMPARE(server.count("POST " + SongPath + "/stop"), 0);
	}
};

QTEST_GUILESS_MAIN(AceMusicClientTest)

#include "AceMusicClientTest.moc"
