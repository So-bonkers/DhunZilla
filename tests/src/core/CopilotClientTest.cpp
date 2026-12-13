/*
 * CopilotClientTest.cpp - unit tests for lmms::CopilotSettings and
 *                         lmms::CopilotClient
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

#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQueue>
#include <QTcpServer>
#include <QTcpSocket>

#include "CopilotClient.h"

namespace {

using namespace lmms;

// A fake copilot server on 127.0.0.1: it records every request it sees and
// answers with the next canned response - or never answers, or closes the
// connection without one. Like the client, it works on the event loop of the
// test thread, so no extra thread is involved anywhere.
//
// The JSON fixtures are ordinary escaped C++ strings on purpose: raw string
// literals in this file break moc 5.15 (see the same note in
// AiSidecarClientTest.cpp).
class FakeCopilotServer : public QObject
{
public:
	enum class Kind { Answer, // the status and the body below
		Close, // read the request, close the connection, answer nothing
		Stay };  // read the request and never answer

	/**
		\brief One canned answer, handed to the first request that fits it.

		`match` is the text the request must contain to be answered this way -
		empty for any request. Which request of a test the client really gets to
		send (a cancelled one may never reach the server at all) must never decide
		which answer arrives, so the answers are matched by what was asked for.
	*/
	struct Response
	{
		Kind kind = Kind::Answer;
		int status = 200;
		QByteArray body;
		QByteArray match;
		bool used = false;
	};

	FakeCopilotServer()
	{
		m_ok = m_server.listen(QHostAddress::LocalHost, 0);
		connect(&m_server, &QTcpServer::newConnection,
			this, [this]() { acceptConnection(); });
	}

	~FakeCopilotServer() override
	{
		// Close every connection while the members its lambdas touch are still
		// alive: a socket left connected would emit disconnected() only after
		// ~FakeCopilotServer already destroyed m_conns.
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
	QString url() const
	{
		return QStringLiteral("http://127.0.0.1:%1").arg(port());
	}
	int requestCount() const { return m_requests.size(); }
	QByteArray request(int index) const { return m_requests.at(index); }
	void enqueue(const Response& response) { m_responses.append(response); }
	void enqueueAnswer(const int status, const QByteArray& body,
		const QByteArray& match = QByteArray())
	{
		Response response;
		response.kind = Kind::Answer;
		response.status = status;
		response.body = body;
		response.match = match;
		m_responses.append(response);
	}
	//! Any request that is never answered.
	void enqueueStayingSilent(const QByteArray& match = QByteArray())
	{
		Response response;
		response.kind = Kind::Stay;
		response.match = match;
		m_responses.append(response);
	}

	// The path the last request came in on, e.g. "/v1/chat/completions".
	QString requestPath(int index) const
	{
		const QByteArray& request = m_requests.at(index);
		const int start = request.indexOf(' ') + 1;
		const int end = request.indexOf(" HTTP", start);
		return QString::fromUtf8(request.mid(start, end - start));
	}

	// The value of one header of a recorded request, asked without case.
	static QByteArray header(const QByteArray& request, const QByteArray& name)
	{
		const int headerEnd = request.indexOf("\r\n\r\n");
		const QByteArray headers = request.left(headerEnd);
		for (const QByteArray& line : headers.split('\n'))
		{
			const QByteArray trimmed = line.trimmed();
			if (trimmed.toLower().startsWith(name.toLower() + ':'))
			{
				return trimmed.mid(name.size() + 1).trimmed();
			}
		}
		return QByteArray();
	}

	static QJsonObject bodyOf(const QByteArray& request)
	{
		const int headerEnd = request.indexOf("\r\n\r\n");
		const QJsonDocument body =
			QJsonDocument::fromJson(request.mid(headerEnd + 4));
		return body.object();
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
		m_requests.append(conn->request);

		Response* matched = nullptr;
		for (Response& response : m_responses)
		{
			if (!response.used && (response.match.isEmpty()
				|| conn->request.contains(response.match)))
			{
				matched = &response;
				break;
			}
		}
		if (matched == nullptr)
		{
			// nothing here for this request: it stays unanswered
			return;
		}
		matched->used = true;
		const Response response = *matched;
		if (response.kind == Kind::Stay)
		{
			return;
		}
		if (response.kind == Kind::Close)
		{
			conn->socket->disconnectFromHost();
			return;
		}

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
		for (const QByteArray& line : headers.split('\n'))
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
	QList<QByteArray> m_requests;
	QList<Response> m_responses;
	QList<Conn*> m_conns;
};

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

//! The settings that point a local request at `server`.
CopilotSettings localSettings(const FakeCopilotServer& server)
{
	CopilotSettings settings;
	settings.url = server.url();
	return settings;
}

//! The settings that point a Claude request at `server` - the base URL is the
//! only thing of CopilotSettings::claude() a test changes.
CopilotSettings claudeSettings(const FakeCopilotServer& server,
	const QString& apiKey)
{
	CopilotSettings settings = CopilotSettings::claude(apiKey);
	settings.url = server.url();
	return settings;
}

} // namespace

class CopilotClientTest : public QObject
{
	Q_OBJECT
private slots:
	// The default settings are the local ones; claude() gives the Claude ones.
	void testSettings()
	{
		const CopilotSettings local;
		QCOMPARE(local.provider, CopilotSettings::Provider::Local);
		QCOMPARE(local.url, QString("http://127.0.0.1:8080"));
		QCOMPARE(local.model, QString("local"));
		QCOMPARE(local.apiKey, QString());
		QCOMPARE(local.maxTokens, 4096);
		QCOMPARE(local.timeoutMs, 300000);

		const CopilotSettings claude = CopilotSettings::claude("a-key");
		QCOMPARE(claude.provider, CopilotSettings::Provider::Claude);
		QCOMPARE(claude.url, QString("https://api.anthropic.com"));
		QCOMPARE(claude.model, QString("claude-opus-5-5"));
		QCOMPARE(claude.apiKey, QString("a-key"));
		QCOMPARE(claude.maxTokens, 16000);
		QCOMPARE(claude.timeoutMs, 300000);
	}

	// A local question: its endpoint, its headers, its body, and its answer
	// exactly as it was received.
	void testLocalRequestAndAnswer()
	{
		FakeCopilotServer server;
		QVERIFY(server.ok());
		server.enqueueAnswer(200, "{\"choices\":["
			"{\"index\":0,\"message\":{\"role\":\"assistant\","
			"\"content\":\"  140 bpm  \"}}]}");

		CopilotSettings settings = localSettings(server);
		// a key the local provider has no use for and must never send
		settings.apiKey = "unused-local-key";

		CopilotClient client;
		QSignalSpy finished(&client, &CopilotClient::finished);
		QSignalSpy failed(&client, &CopilotClient::failed);

		QCOMPARE(client.isBusy(), false);
		client.ask(settings, "answer from the context only", "what is the tempo?");
		QCOMPARE(client.isBusy(), true);
		// ask() only starts the request: nothing has been emitted for it yet
		QCOMPARE(finished.count(), 0);
		QCOMPARE(failed.count(), 0);

		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);
		QCOMPARE(failed.count(), 0);
		QCOMPARE(client.isBusy(), false);

		// the answer exactly as it was received, blanks included
		QCOMPARE(finished.at(0).at(0).toString(), QString("  140 bpm  "));

		const QByteArray request = server.request(0);
		QCOMPARE(server.requestPath(0), QString("/v1/chat/completions"));
		QVERIFY(request.startsWith("POST "));
		QCOMPARE(FakeCopilotServer::header(request, "content-type"),
			QByteArray("application/json"));
		QCOMPARE(FakeCopilotServer::header(request, "x-api-key"), QByteArray());
		QCOMPARE(FakeCopilotServer::header(request, "authorization"),
			QByteArray());
		// the key appears nowhere in the request, even though it was set
		QVERIFY(!request.contains("unused-local-key"));

		const QJsonObject body = FakeCopilotServer::bodyOf(request);
		QCOMPARE(body.keys(), QStringList({"max_tokens", "messages", "model"}));
		QCOMPARE(body["model"].toString(), QString("local"));
		QCOMPARE(body["max_tokens"].toInt(), 4096);
		const QJsonArray messages = body["messages"].toArray();
		QCOMPARE(messages.size(), 2);
		QCOMPARE(messages.at(0).toObject()["role"].toString(), QString("system"));
		QCOMPARE(messages.at(0).toObject()["content"].toString(),
			QString("answer from the context only"));
		QCOMPARE(messages.at(1).toObject()["role"].toString(), QString("user"));
		QCOMPARE(messages.at(1).toObject()["content"].toString(),
			QString("what is the tempo?"));
	}

	// Without a system prompt the local body has no system message.
	void testLocalRequestWithoutSystem()
	{
		FakeCopilotServer server;
		QVERIFY(server.ok());
		server.enqueueAnswer(200, "{\"choices\":[{\"message\":{\"content\":\"ok\"}}]}");

		CopilotClient client;
		QSignalSpy finished(&client, &CopilotClient::finished);
		client.ask(localSettings(server), QString(), "question");

		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);
		const QJsonObject body = FakeCopilotServer::bodyOf(server.request(0));
		const QJsonArray messages = body["messages"].toArray();
		QCOMPARE(messages.size(), 1);
		QCOMPARE(messages.at(0).toObject()["role"].toString(), QString("user"));
	}

	// A Claude question: its endpoint, its headers - the key in the header only
	// - and its body, and the answer out of the content blocks.
	void testClaudeRequestAndAnswer()
	{
		FakeCopilotServer server;
		QVERIFY(server.ok());
		// thinking is always on, so a thinking block comes first
		server.enqueueAnswer(200, "{\"id\":\"msg_1\",\"type\":\"message\","
			"\"role\":\"assistant\",\"model\":\"claude-opus-5-5\",\"content\":["
			"{\"type\":\"thinking\",\"thinking\":\"hmm\",\"signature\":\"sig\"},"
			"{\"type\":\"text\",\"text\":\"The tempo is \"},"
			"{\"type\":\"tool_use\",\"id\":\"t\",\"name\":\"x\",\"input\":{}},"
			"{\"type\":\"text\",\"text\":\"140 bpm.\"}],"
			"\"stop_reason\":\"end_turn\"}");

		CopilotClient client;
		QSignalSpy finished(&client, &CopilotClient::finished);
		QSignalSpy failed(&client, &CopilotClient::failed);
		client.ask(claudeSettings(server, "secret-claude-key"),
			"answer from the context only", "what is the tempo?");

		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);
		QCOMPARE(failed.count(), 0);
		QCOMPARE(finished.at(0).at(0).toString(),
			QString("The tempo is 140 bpm."));

		const QByteArray request = server.request(0);
		QCOMPARE(server.requestPath(0), QString("/v1/messages"));
		QCOMPARE(FakeCopilotServer::header(request, "x-api-key"),
			QByteArray("secret-claude-key"));
		QCOMPARE(FakeCopilotServer::header(request, "anthropic-version"),
			QByteArray("2026-10-21"));
		QCOMPARE(FakeCopilotServer::header(request, "authorization"),
			QByteArray());

		const QJsonObject body = FakeCopilotServer::bodyOf(request);
		QCOMPARE(body.keys(),
			QStringList({"max_tokens", "messages", "model", "system"}));
		QCOMPARE(body["model"].toString(), QString("claude-opus-5-5"));
		QCOMPARE(body["max_tokens"].toInt(), 16000);
		QCOMPARE(body["system"].toString(), QString("answer from the context only"));
		const QJsonArray messages = body["messages"].toArray();
		QCOMPARE(messages.size(), 1);
		QCOMPARE(messages.at(0).toObject()["role"].toString(), QString("user"));
		QCOMPARE(messages.at(0).toObject()["content"].toString(),
			QString("what is the tempo?"));
		// the key is in the header only, never in the body
		QVERIFY(!QJsonDocument(body).toJson().contains("secret-claude-key"));
	}

	// A Claude question without a system prompt leaves the system key out.
	void testClaudeRequestWithoutSystem()
	{
		FakeCopilotServer server;
		QVERIFY(server.ok());
		server.enqueueAnswer(200, "{\"content\":[{\"type\":\"text\","
			"\"text\":\"fine\"}],\"stop_reason\":\"end_turn\"}");

		CopilotClient client;
		QSignalSpy finished(&client, &CopilotClient::finished);
		client.ask(claudeSettings(server, "key"), QString(), "question");

		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);
		const QJsonObject body = FakeCopilotServer::bodyOf(server.request(0));
		QCOMPARE(body.keys(), QStringList({"max_tokens", "messages", "model"}));
	}

	// Trailing '/' on the base URL change neither the endpoint that is called
	// nor the endpoint the error texts name.
	void testTrailingSlashes()
	{
		for (const QString& suffix : {QString("/"), QString("//")})
		{
			FakeCopilotServer server;
			QVERIFY(server.ok());
			server.enqueueAnswer(500, "broken");

			CopilotSettings settings = localSettings(server);
			settings.url = settings.url + suffix;

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			client.ask(settings, QString(), "question");

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			QCOMPARE(server.requestPath(0), QString("/v1/chat/completions"));
			QCOMPARE(failed.at(0).at(0).toString(), QStringLiteral(
				"HTTP 500 from %1/v1/chat/completions: broken")
				.arg(server.url()));
		}
	}

	// Everything that is wrong before anything is sent: the first problem in
	// this order is the only error, it comes from the event loop, and nothing
	// reaches the network.
	void testErrorsBeforeSending()
	{
		struct Case
		{
			CopilotSettings settings;
			QString message;
		};
		const QList<Case> cases = {
			{[](){ CopilotSettings s; s.url = QString(); return s; }(),
				QString("no copilot URL set")},
			{[](){ CopilotSettings s; s.url = "   "; return s; }(),
				QString("no copilot URL set")},
			{[](){ CopilotSettings s; s.url = "ftp://127.0.0.1:8080"; return s; }(),
				QString("invalid copilot URL: ftp://127.0.0.1:8080")},
			{[](){ CopilotSettings s; s.url = "127.0.0.1:8080"; return s; }(),
				QString("invalid copilot URL: 127.0.0.1:8080")},
			{[](){ CopilotSettings s; s.url = "http://"; return s; }(),
				QString("invalid copilot URL: http://")},
			{[](){ CopilotSettings s; s.url = "https://api.anthropic.com/";
					s.provider = CopilotSettings::Provider::Claude;
					return s; }(),
				QString("no Claude API key set")},
		};

		for (const Case& testCase : cases)
		{
			CopilotClient client;
			QSignalSpy finished(&client, &CopilotClient::finished);
			QSignalSpy failed(&client, &CopilotClient::failed);

			client.ask(testCase.settings, "system", "question");
			// even an error found before sending is never emitted by ask()
			QCOMPARE(failed.count(), 0);
			QCOMPARE(client.isBusy(), true);

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			QCOMPARE(finished.count(), 0);
			QCOMPARE(failed.at(0).at(0).toString(), testCase.message);
			QCOMPARE(client.isBusy(), false);
		}
	}

	// No answer at all - refused, closed without one, or an unknown host - is
	// one error text naming the endpoint.
	void testCannotReach()
	{
		// nobody is listening
		{
			const quint16 port = closedPort();
			QVERIFY(port != 0);

			CopilotSettings settings;
			settings.url = QStringLiteral("http://127.0.0.1:%1").arg(port);

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			client.ask(settings, QString(), "question");

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			QCOMPARE(failed.at(0).at(0).toString(), QStringLiteral(
				"cannot reach http://127.0.0.1:%1/v1/chat/completions").arg(port));
		}

		// a server that closes the connection without answering - twice, since
		// Qt re-sends a request once when the connection closed before any
		// answer byte
		{
			FakeCopilotServer server;
			QVERIFY(server.ok());
			FakeCopilotServer::Response closed;
			closed.kind = FakeCopilotServer::Kind::Close;
			server.enqueue(closed);
			server.enqueue(closed);

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			client.ask(localSettings(server), QString(), "question");

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			QCOMPARE(failed.at(0).at(0).toString(), QStringLiteral(
				"cannot reach %1/v1/chat/completions").arg(server.url()));
			QVERIFY(server.requestCount() >= 1);
		}

		// an unknown host
		{
			CopilotSettings settings;
			settings.url = "http://no-such-host.invalid:8080";

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			client.ask(settings, QString(), "question");

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			QCOMPARE(failed.at(0).at(0).toString(),
				QString("cannot reach http://no-such-host.invalid:8080"
					"/v1/chat/completions"));
		}
	}

	// Any HTTP status other than 200 - a redirect and a 201 included - is the
	// status text, with the body simplified and cut to 200 characters.
	void testHttpStatus()
	{
		// a body in several lines and with double blanks comes out simplified
		{
			FakeCopilotServer server;
			QVERIFY(server.ok());
			server.enqueueAnswer(400, "{\n  \"error\":   {\n    \"message\": \"bad "
				"request   here\"\n  }\n}");

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			client.ask(localSettings(server), QString(), "question");

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			QCOMPARE(failed.at(0).at(0).toString(), QStringLiteral(
				"HTTP 400 from %1/v1/chat/completions: { \"error\": { "
				"\"message\": \"bad request here\" } }").arg(server.url()));
		}

		// an empty body has no colon
		{
			FakeCopilotServer server;
			QVERIFY(server.ok());
			server.enqueueAnswer(404, QByteArray());

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			client.ask(localSettings(server), QString(), "question");

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			QCOMPARE(failed.at(0).at(0).toString(), QStringLiteral(
				"HTTP 404 from %1/v1/chat/completions").arg(server.url()));
		}

		// a long body is cut to its first 200 characters
		{
			FakeCopilotServer server;
			QVERIFY(server.ok());
			server.enqueueAnswer(500, QByteArray(300, 'a'));

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			client.ask(localSettings(server), QString(), "question");

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			const QString message = failed.at(0).at(0).toString();
			QCOMPARE(message, QStringLiteral("HTTP 500 from %1/v1/chat/completions: %2")
				.arg(server.url(), QString(200, 'a')));
		}

		// a redirect is not followed, and a 201 is no answer either
		for (const int status : {302, 307, 201})
		{
			FakeCopilotServer server;
			QVERIFY(server.ok());
			server.enqueueAnswer(status, "nope");

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			client.ask(localSettings(server), QString(), "question");

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			QCOMPARE(failed.at(0).at(0).toString(), QStringLiteral(
				"HTTP %1 from %2/v1/chat/completions: nope")
				.arg(status).arg(server.url()));
		}
	}

	// HTTP 200 with something that is no JSON object.
	void testInvalidJson()
	{
		for (const QByteArray& payload :
			{QByteArray("not json at all"), QByteArray(), QByteArray("[1,2]")})
		{
			FakeCopilotServer server;
			QVERIFY(server.ok());
			server.enqueueAnswer(200, payload);

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			client.ask(localSettings(server), QString(), "question");

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			QCOMPARE(failed.at(0).at(0).toString(), QStringLiteral(
				"invalid JSON from %1/v1/chat/completions").arg(server.url()));
		}
	}

	// Why Claude stopped is asked before its content: a refusal or a cut-off
	// answer is an error even when the answer text is right there.
	void testClaudeStopReasons()
	{
		struct Case
		{
			QByteArray body;
			QString message;
		};
		const QList<Case> cases = {
			{"{\"content\":[{\"type\":\"text\",\"text\":\"some answer\"}],"
				"\"stop_reason\":\"refusal\"}",
				QString("Claude declined to answer (refusal)")},
			{"{\"content\":[{\"type\":\"text\",\"text\":\"half an ans\"}],"
				"\"stop_reason\":\"max_tokens\"}",
				QString("answer cut off at max_tokens (16000)")},
		};

		for (const Case& testCase : cases)
		{
			FakeCopilotServer server;
			QVERIFY(server.ok());
			server.enqueueAnswer(200, testCase.body);

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			QSignalSpy finished(&client, &CopilotClient::finished);
			client.ask(claudeSettings(server, "key"), QString(), "question");

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			QCOMPARE(finished.count(), 0);
			QCOMPARE(failed.at(0).at(0).toString(), testCase.message);
		}

		// every other stop reason, and none at all, go on to the answer
		for (const QByteArray& reason : {QByteArray("\"end_turn\""),
			QByteArray("\"stop_sequence\""), QByteArray("\"tool_use\""),
			QByteArray("\"pause_turn\""), QByteArray("null")})
		{
			FakeCopilotServer server;
			QVERIFY(server.ok());
			server.enqueueAnswer(200, "{\"content\":[{\"type\":\"text\","
				"\"text\":\"an answer\"}],\"stop_reason\":" + reason + "}");

			CopilotClient client;
			QSignalSpy finished(&client, &CopilotClient::finished);
			client.ask(claudeSettings(server, "key"), QString(), "question");

			QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);
			QCOMPARE(finished.at(0).at(0).toString(), QString("an answer"));
		}
	}

	// No answer string, an empty one or a blank one is one error text.
	void testEmptyAnswer()
	{
		const QList<QByteArray> bodies = {
			// no choices at all
			QByteArray("{\"model\":\"local\"}"),
			QByteArray("{\"choices\":[]}"),
			// content that is no string
			QByteArray("{\"choices\":[{\"message\":{\"content\":null}}]}"),
			QByteArray("{\"choices\":[{\"message\":{\"content\":\"\"}}]}"),
			QByteArray("{\"choices\":[{\"message\":{\"content\":\"   \\n\"}}]}"),
			// Claude: no text block, and an empty one
			QByteArray("{\"content\":[{\"type\":\"thinking\",\"thinking\":\"x\"}],"
				"\"stop_reason\":\"end_turn\"}"),
			QByteArray("{\"content\":[{\"type\":\"text\",\"text\":\"  \"}],"
				"\"stop_reason\":\"end_turn\"}"),
		};

		for (const QByteArray& body : bodies)
		{
			FakeCopilotServer server;
			QVERIFY(server.ok());
			server.enqueueAnswer(200, body);

			const bool claude = body.contains("stop_reason");
			const QString endpoint = claude
				? server.url() + "/v1/messages"
				: server.url() + "/v1/chat/completions";

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			QSignalSpy finished(&client, &CopilotClient::finished);
			client.ask(claude ? claudeSettings(server, "key")
				: localSettings(server), QString(), "question");

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			QCOMPARE(finished.count(), 0);
			QCOMPARE(failed.at(0).at(0).toString(),
				QStringLiteral("empty answer from %1").arg(endpoint));
		}
	}

	// A server that never answers is cut off at timeoutMs, and the timeout is
	// one deadline from the moment the request was sent.
	void testTimeout()
	{
		FakeCopilotServer server;
		QVERIFY(server.ok());
		server.enqueueStayingSilent();

		CopilotSettings settings = localSettings(server);
		settings.timeoutMs = 300;

		CopilotClient client;
		QSignalSpy failed(&client, &CopilotClient::failed);
		QSignalSpy finished(&client, &CopilotClient::finished);

		QElapsedTimer timer;
		timer.start();
		client.ask(settings, QString(), "question");
		QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);

		// not early, and no second signal of any kind afterwards
		QVERIFY2(timer.elapsed() >= 250, "the timeout came too early");
		QTest::qWait(200);
		QCOMPARE(failed.count(), 1);
		QCOMPARE(finished.count(), 0);
		QCOMPARE(failed.at(0).at(0).toString(),
			QString("copilot request timed out after 300 ms"));
		QCOMPARE(client.isBusy(), false);
	}

	// cancel() drops the running request without a signal of its own and the
	// client can be asked again afterwards.
	void testCancel()
	{
		FakeCopilotServer server;
		QVERIFY(server.ok());
		// whichever of the two questions reaches the server is answered for what
		// it asks: the cancelled one may never get there at all
		server.enqueueStayingSilent("\"first\"");
		server.enqueueAnswer(200,
			"{\"choices\":[{\"message\":{\"content\":\"second\"}}]}", "\"second\"");

		CopilotClient client;
		QSignalSpy failed(&client, &CopilotClient::failed);
		QSignalSpy finished(&client, &CopilotClient::finished);

		client.ask(localSettings(server), QString(), "first");
		QCOMPARE(client.isBusy(), true);
		client.cancel();
		QCOMPARE(client.isBusy(), false);
		// nothing on an idle client either
		client.cancel();
		QTest::qWait(300);
		QCOMPARE(failed.count(), 0);
		QCOMPARE(finished.count(), 0);

		client.ask(localSettings(server), QString(), "second");
		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);
		QCOMPARE(finished.at(0).at(0).toString(), QString("second"));
	}

	// An error that was found before sending is gone as well when the request
	// is cancelled before the event loop got it.
	void testCancelBeforeDeferredError()
	{
		CopilotSettings settings;
		settings.url = QString();

		CopilotClient client;
		QSignalSpy failed(&client, &CopilotClient::failed);
		client.ask(settings, QString(), "question");
		client.cancel();

		QTest::qWait(200);
		QCOMPARE(failed.count(), 0);
		QCOMPARE(client.isBusy(), false);
	}

	// ask() again drops a running request exactly like cancel() does: only the
	// new one is ever answered.
	void testAskWhileBusy()
	{
		FakeCopilotServer server;
		QVERIFY(server.ok());
		server.enqueueStayingSilent("\"first\"");
		server.enqueueAnswer(200, "{\"choices\":[{\"message\":{\"content\":\"new\"}}]}",
			"\"second\"");

		CopilotClient client;
		QSignalSpy failed(&client, &CopilotClient::failed);
		QSignalSpy finished(&client, &CopilotClient::finished);

		client.ask(localSettings(server), QString(), "first");
		client.ask(localSettings(server), QString(), "second");
		QCOMPARE(client.isBusy(), true);

		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);
		QCOMPARE(finished.at(0).at(0).toString(), QString("new"));
		QTest::qWait(300);
		QCOMPARE(finished.count(), 1);
		QCOMPARE(failed.count(), 0);
	}

	// Destroying a busy client drops its request without a signal.
	void testDestroyBusyClient()
	{
		FakeCopilotServer server;
		QVERIFY(server.ok());
		server.enqueueStayingSilent();

		auto* client = new CopilotClient;
		QSignalSpy failed(client, &CopilotClient::failed);
		QSignalSpy finished(client, &CopilotClient::finished);
		client->ask(localSettings(server), QString(), "question");
		QCOMPARE(client->isBusy(), true);

		delete client;
		QTest::qWait(300);
		QCOMPARE(failed.count(), 0);
		QCOMPARE(finished.count(), 0);
	}

	// The API key shows up nowhere in an error text - not in a URL that holds
	// it, and not in what a server echoes back.
	void testKeyIsNeverShown()
	{
		// the key is part of the URL, so it is part of the endpoint name too
		{
			CopilotSettings settings = CopilotSettings::claude("secret-key-here");
			const quint16 port = closedPort();
			QVERIFY(port != 0);
			settings.url = QStringLiteral("http://127.0.0.1:%1/secret-key-here").arg(port);

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			client.ask(settings, QString(), "question");

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			const QString message = failed.at(0).at(0).toString();
			QCOMPARE(message, QStringLiteral(
				"cannot reach http://127.0.0.1:%1/[key]/v1/messages").arg(port));
			QVERIFY(!message.contains("secret-key-here"));
		}

		// a server that answers with the key in its body
		{
			FakeCopilotServer server;
			QVERIFY(server.ok());
			server.enqueueAnswer(401,
				"{\"error\":{\"message\":\"key secret-key-here is not valid\"}}");

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			client.ask(claudeSettings(server, "secret-key-here"), QString(),
				"question");

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			const QString message = failed.at(0).at(0).toString();
			QVERIFY(!message.contains("secret-key-here"));
			QCOMPARE(message, QStringLiteral("HTTP 401 from %1/v1/messages: "
				"{\"error\":{\"message\":\"key [key] is not valid\"}}")
				.arg(server.url()));
		}

		// the key is out of the body before that body is put on one line, so a
		// key that holds a blank of its own disappears as well: simplified() alone
		// would have turned it into something the key no longer matches
		{
			FakeCopilotServer server;
			QVERIFY(server.ok());
			server.enqueueAnswer(403, "{\"error\":{\"message\":\"key secret  key"
				" is not valid\"}}");

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			client.ask(claudeSettings(server, "secret  key"), QString(), "question");

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			const QString message = failed.at(0).at(0).toString();
			QVERIFY(!message.contains("secret"));
			QCOMPARE(message, QStringLiteral("HTTP 403 from %1/v1/messages: "
				"{\"error\":{\"message\":\"key [key] is not valid\"}}")
				.arg(server.url()));
		}
	}

	// A conversation of three turns, the local provider: the system message and
	// then every turn, in the order of the list, each one with its role and its
	// content exactly as they were given.
	void testMultiTurnLocalBody()
	{
		FakeCopilotServer server;
		QVERIFY(server.ok());
		server.enqueueAnswer(200, "{\"choices\":[{\"message\":{\"role\":\"assistant\","
			"\"content\":\"3\"}}]}");

		const std::vector<CopilotTurn> turns = {
			CopilotTurn{"user", "a"},
			CopilotTurn{"assistant", "b"},
			CopilotTurn{"user", "c"}
		};

		CopilotClient client;
		QSignalSpy finished(&client, &CopilotClient::finished);
		QSignalSpy failed(&client, &CopilotClient::failed);

		client.ask(localSettings(server), "SYS", turns);
		QCOMPARE(client.isBusy(), true);
		QCOMPARE(finished.count(), 0);
		QCOMPARE(failed.count(), 0);

		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);
		QCOMPARE(failed.count(), 0);
		QCOMPARE(client.isBusy(), false);
		QCOMPARE(finished.at(0).at(0).toString(), QString("3"));

		const QByteArray request = server.request(0);
		QCOMPARE(server.requestCount(), 1);
		QCOMPARE(server.requestPath(0), QString("/v1/chat/completions"));
		QCOMPARE(FakeCopilotServer::header(request, "content-type"),
			QByteArray("application/json"));

		// the exact bytes the fake server received, and the same bytes again
		// read back out of them
		const QByteArray received =
			request.mid(request.indexOf("\r\n\r\n") + 4);
		const QByteArray expected = "{\"max_tokens\":4096,\"messages\":[{"
			"\"content\":\"SYS\",\"role\":\"system\"},"
			"{\"content\":\"a\",\"role\":\"user\"},"
			"{\"content\":\"b\",\"role\":\"assistant\"},"
			"{\"content\":\"c\",\"role\":\"user\"}],\"model\":\"local\"}";
		qInfo().noquote() << "local 3-turn body:" << received;
		QCOMPARE(received, expected);
		QCOMPARE(QJsonDocument(FakeCopilotServer::bodyOf(request))
			.toJson(QJsonDocument::Compact), expected);

		const QJsonObject body = FakeCopilotServer::bodyOf(request);
		QCOMPARE(body.keys(), QStringList({"max_tokens", "messages", "model"}));
		QCOMPARE(body["model"].toString(), QString("local"));
		QCOMPARE(body["max_tokens"].toInt(), 4096);
		const QJsonArray messages = body["messages"].toArray();
		QCOMPARE(messages.size(), 4);
		const QStringList roles = {"system", "user", "assistant", "user"};
		const QStringList contents = {"SYS", "a", "b", "c"};
		for (int i = 0; i < messages.size(); ++i)
		{
			const QJsonObject message = messages.at(i).toObject();
			QCOMPARE(message.keys(), QStringList({"content", "role"}));
			QCOMPARE(message["role"].toString(), roles.at(i));
			QCOMPARE(message["content"].toString(), contents.at(i));
		}
	}

	// The same conversation, the Claude provider: no system object inside
	// `messages`, `system` beside them, and the WP-1066 headers.
	void testMultiTurnClaudeBody()
	{
		FakeCopilotServer server;
		QVERIFY(server.ok());
		server.enqueueAnswer(200, "{\"content\":[{\"type\":\"text\",\"text\":\"3\"}],"
			"\"stop_reason\":\"end_turn\"}");

		const std::vector<CopilotTurn> turns = {
			CopilotTurn{"user", "a"},
			CopilotTurn{"assistant", "b"},
			CopilotTurn{"user", "c"}
		};

		CopilotClient client;
		QSignalSpy finished(&client, &CopilotClient::finished);
		QSignalSpy failed(&client, &CopilotClient::failed);

		client.ask(claudeSettings(server, "secret-claude-key"), "SYS", turns);
		QCOMPARE(client.isBusy(), true);

		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);
		QCOMPARE(failed.count(), 0);
		QCOMPARE(finished.at(0).at(0).toString(), QString("3"));

		const QByteArray request = server.request(0);
		QCOMPARE(server.requestCount(), 1);
		QCOMPARE(server.requestPath(0), QString("/v1/messages"));
		QCOMPARE(FakeCopilotServer::header(request, "content-type"),
			QByteArray("application/json"));
		QCOMPARE(FakeCopilotServer::header(request, "x-api-key"),
			QByteArray("secret-claude-key"));
		QCOMPARE(FakeCopilotServer::header(request, "anthropic-version"),
			QByteArray("2026-10-21"));
		QCOMPARE(FakeCopilotServer::header(request, "authorization"),
			QByteArray());

		const QByteArray received =
			request.mid(request.indexOf("\r\n\r\n") + 4);
		const QByteArray expected = "{\"max_tokens\":16000,\"messages\":[{"
			"\"content\":\"a\",\"role\":\"user\"},"
			"{\"content\":\"b\",\"role\":\"assistant\"},"
			"{\"content\":\"c\",\"role\":\"user\"}],"
			"\"model\":\"claude-opus-5-5\",\"system\":\"SYS\"}";
		qInfo().noquote() << "claude 3-turn body:" << received;
		QCOMPARE(received, expected);
		QVERIFY(!received.contains("secret-claude-key"));

		const QJsonObject body = FakeCopilotServer::bodyOf(request);
		QCOMPARE(body.keys(),
			QStringList({"max_tokens", "messages", "model", "system"}));
		QCOMPARE(body["system"].toString(), QString("SYS"));
		const QJsonArray messages = body["messages"].toArray();
		QCOMPARE(messages.size(), 3);
		// never a system object inside the messages of the Claude provider
		for (const QJsonValue& message : messages)
		{
			QVERIFY(message.toObject()["role"].toString() != QLatin1String("system"));
		}
	}

	// The question overload is exactly a conversation of one user turn: the same
	// bytes on the wire, both providers - and an empty question is still a
	// question that is sent.
	void testSingleTurnMatchesQuestion()
	{
		auto bodyBytes = [](const QByteArray& request) -> QByteArray
		{
			return request.mid(request.indexOf("\r\n\r\n") + 4);
		};

		struct Case
		{
			QByteArray expected;
			CopilotSettings settings;
		};
		const QList<Case> cases = {
			{"{\"max_tokens\":4096,\"messages\":[{\"content\":\"SYS\",\"role\":"
				"\"system\"},{\"content\":\"QUES\",\"role\":\"user\"}],"
				"\"model\":\"local\"}",
				CopilotSettings{}},
			{"{\"max_tokens\":16000,\"messages\":[{\"content\":\"QUES\",\"role\":"
				"\"user\"}],\"model\":\"claude-opus-5-5\",\"system\":\"SYS\"}",
				CopilotSettings::claude("a-key")},
		};
		// the provider and its body above are what is compared; the server below
		// replaces the URL of each of them
		for (const Case& testCase : cases)
		{
			FakeCopilotServer server;
			QVERIFY(server.ok());
			server.enqueueAnswer(200, testCase.settings.provider
				== CopilotSettings::Provider::Claude
				? QByteArray("{\"content\":[{\"type\":\"text\",\"text\":\"x\"}],"
					"\"stop_reason\":\"end_turn\"}")
				: QByteArray("{\"choices\":[{\"message\":{\"content\":\"x\"}}]}"));
			server.enqueueAnswer(200, testCase.settings.provider
				== CopilotSettings::Provider::Claude
				? QByteArray("{\"content\":[{\"type\":\"text\",\"text\":\"y\"}],"
					"\"stop_reason\":\"end_turn\"}")
				: QByteArray("{\"choices\":[{\"message\":{\"content\":\"y\"}}]}"));

			CopilotSettings settings = testCase.settings;
			settings.url = server.url();

			CopilotClient client;
			QSignalSpy finished(&client, &CopilotClient::finished);
			QSignalSpy failed(&client, &CopilotClient::failed);

			client.ask(settings, "SYS", "QUES");
			QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);
			const QByteArray byQuestion = bodyBytes(server.request(0));

			client.ask(settings, "SYS",
				std::vector<CopilotTurn>{CopilotTurn{"user", "QUES"}});
			QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 20000);
			const QByteArray byTurns = bodyBytes(server.request(1));

			qInfo().noquote() << "question overload body:" << byQuestion;
			qInfo().noquote() << "one-turn list body:   " << byTurns;
			QCOMPARE(byTurns, byQuestion);
			QCOMPARE(byQuestion, testCase.expected);
			QCOMPARE(server.requestCount(), 2);
			QCOMPARE(failed.count(), 0);
		}

		// an empty question is still a question, and it is still sent
		FakeCopilotServer server;
		QVERIFY(server.ok());
		server.enqueueAnswer(200, "{\"choices\":[{\"message\":{\"content\":\"x\"}}]}");

		CopilotClient client;
		QSignalSpy finished(&client, &CopilotClient::finished);
		QSignalSpy failed(&client, &CopilotClient::failed);
		client.ask(localSettings(server), QString(), QString());

		QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);
		QCOMPARE(failed.count(), 0);
		QCOMPARE(server.requestCount(), 1);
		const QByteArray received = bodyBytes(server.request(0));
		qInfo().noquote() << "empty question body:" << received;
		QCOMPARE(received, QByteArray("{\"max_tokens\":4096,\"messages\":[{"
			"\"content\":\"\",\"role\":\"user\"}],\"model\":\"local\"}"));
	}

	// A conversation that cannot be asked: refused after the three WP-1066
	// checks, in their order, with nothing sent at all and the one error text
	// from the event loop.
	void testTurnRefusals()
	{
		struct Case
		{
			std::vector<CopilotTurn> turns;
			QString message;
		};
		const QList<Case> cases = {
			{{}, QString("no question")},
			// a role is compared exactly, and the first wrong one names it
			{{CopilotTurn{"user", "a"}, CopilotTurn{"tool", "x"},
				CopilotTurn{"user", "c"}},
				QString("invalid turn role: tool")},
			// a wrong role at the end of an otherwise good conversation
			{{CopilotTurn{"user", "a"}, CopilotTurn{"assistant", "b"},
				CopilotTurn{"user", "c"}, CopilotTurn{"system", "no"}},
				QString("invalid turn role: system")},
			{{CopilotTurn{"User", "a"}, CopilotTurn{"assistant", "b"},
				CopilotTurn{"user", "c"}},
				QString("invalid turn role: User")},
			{{CopilotTurn{"user", "a"}, CopilotTurn{"assistant ", "b"},
				CopilotTurn{"user", "c"}},
				QString("invalid turn role: assistant ")},
			// an empty role is written out as it was given: trailing space and all
			{{CopilotTurn{"", "a"}, CopilotTurn{"user", "c"}},
				QString("invalid turn role: ")},
			// rule 5 before rule 6: one turn whose role is wrong
			{{CopilotTurn{"tool", "a"}}, QString("invalid turn role: tool")},
			// rule 6: it has to start and end with a user turn
			{{CopilotTurn{"assistant", "a"}},
				QString("turns must start and end with a user turn")},
			{{CopilotTurn{"assistant", "a"}, CopilotTurn{"user", "b"}},
				QString("turns must start and end with a user turn")},
			{{CopilotTurn{"user", "a"}, CopilotTurn{"assistant", "b"}},
				QString("turns must start and end with a user turn")},
		};

		for (const Case& testCase : cases)
		{
			FakeCopilotServer server;
			QVERIFY(server.ok());
			// an answer that would only be given to a request that was sent
			server.enqueueAnswer(200, "{\"choices\":[{\"message\":{\"content\":\""
				"x\"}}]}");

			CopilotClient client;
			QSignalSpy finished(&client, &CopilotClient::finished);
			QSignalSpy failed(&client, &CopilotClient::failed);

			client.ask(localSettings(server), "SYS", testCase.turns);
			// never emitted from inside ask()
			QCOMPARE(failed.count(), 0);
			QCOMPARE(finished.count(), 0);
			QCOMPARE(client.isBusy(), true);

			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			qInfo().noquote() << "refusal:" << failed.at(0).at(0).toString();
			QCOMPARE(finished.count(), 0);
			QCOMPARE(failed.at(0).at(0).toString(), testCase.message);
			QCOMPARE(client.isBusy(), false);

			// nothing at all went out, and nothing else comes either
			QTest::qWait(300);
			QCOMPARE(failed.count(), 1);
			QCOMPARE(finished.count(), 0);
			QCOMPARE(server.requestCount(), 0);
		}

		// WP-1066's three checks keep their order in front of these.
		{
			CopilotSettings settings;
			settings.url = "ftp://127.0.0.1:8080";

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			client.ask(settings, "SYS", std::vector<CopilotTurn>{});
			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			qInfo().noquote() << "refusal:" << failed.at(0).at(0).toString();
			QCOMPARE(failed.at(0).at(0).toString(),
				QString("invalid copilot URL: ftp://127.0.0.1:8080"));
		}
		{
			CopilotSettings settings = CopilotSettings::claude("");
			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			client.ask(settings, "SYS", std::vector<CopilotTurn>{
				CopilotTurn{"tool", "a"}});
			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			qInfo().noquote() << "refusal:" << failed.at(0).at(0).toString();
			QCOMPARE(failed.at(0).at(0).toString(),
				QString("no Claude API key set"));
		}

		// the key is out of the error text, and cancel() before the event loop
		// got the refusal means no signal at all
		{
			CopilotSettings settings = CopilotSettings::claude("sekrit");
			settings.url = "http://127.0.0.1:1";

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			client.ask(settings, "SYS", std::vector<CopilotTurn>{
				CopilotTurn{"sekrit", "a"}, CopilotTurn{"user", "b"}});
			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);
			qInfo().noquote() << "refusal:" << failed.at(0).at(0).toString();
			QCOMPARE(failed.at(0).at(0).toString(),
				QString("invalid turn role: [key]"));

			client.ask(settings, "SYS", std::vector<CopilotTurn>{
				CopilotTurn{"tool", "a"}});
			client.cancel();
			QTest::qWait(200);
			QCOMPARE(failed.count(), 1);
			QCOMPARE(client.isBusy(), false);
		}

		// Asked again after a refusal, with either overload, the client behaves
		// normally - and two user turns in a row are no problem: there is no
		// alternation rule and no limit on the number of turns.
		{
			FakeCopilotServer server;
			QVERIFY(server.ok());
			server.enqueueAnswer(200, "{\"choices\":[{\"message\":{\"content\":\""
				"fourth\"}}]}", "\"d\"");

			CopilotClient client;
			QSignalSpy failed(&client, &CopilotClient::failed);
			QSignalSpy finished(&client, &CopilotClient::finished);

			client.ask(localSettings(server), "SYS", std::vector<CopilotTurn>{});
			QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 20000);

			// no system prompt here, so the messages are exactly these four
			// turns - a conversation with no assistant turn between them
			client.ask(localSettings(server), QString(), std::vector<CopilotTurn>{
				CopilotTurn{"user", "a"}, CopilotTurn{"user", "b"},
				CopilotTurn{"user", "c"}, CopilotTurn{"user", "d"}});
			QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);
			QCOMPARE(failed.count(), 1);
			QCOMPARE(finished.at(0).at(0).toString(), QString("fourth"));
			QCOMPARE(server.requestCount(), 1);
			const QJsonArray messages =
				FakeCopilotServer::bodyOf(server.request(0))["messages"].toArray();
			QCOMPARE(messages.size(), 4);
		}
	}

private:
};

QTEST_GUILESS_MAIN(CopilotClientTest)

#include "CopilotClientTest.moc"
