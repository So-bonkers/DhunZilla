/*
 * AceMusicServiceTest.cpp - unit tests for lmms::AceMusicSettings and
 *                           lmms::AceMusicService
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

#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <csignal>
#include <sys/types.h>

#include "AceMusicService.h"

namespace {

using namespace lmms;

// A fake ACE Music service on 127.0.0.1 answering from scripts per request
// line; the last answer of a script repeats. It can start listening late, so
// that a test can bring the "service" up after its program was started.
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

	explicit FakeAceServer(bool listenNow = true)
	{
		connect(&m_server, &QTcpServer::newConnection,
			this, [this]() { acceptConnection(); });
		if (listenNow)
		{
			m_ok = m_server.listen(QHostAddress::LocalHost, 0);
		}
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

	bool listenOn(quint16 port)
	{
		m_ok = m_server.listen(QHostAddress::LocalHost, port);
		return m_ok;
	}
	bool ok() const { return m_ok; }
	int port() const { return m_server.serverPort(); }

	void answer(const QString& route, int status, const QByteArray& body)
	{
		Response response;
		response.status = status;
		response.body = body;
		m_scripts[route].append(response);
	}
	void stay(const QString& route)
	{
		Response response;
		response.kind = Kind::Stay;
		m_scripts[route].append(response);
	}

	int count(const QString& linePrefix) const
	{
		int n = 0;
		for (const QString& line : m_lines)
		{
			n += line.startsWith(linePrefix) ? 1 : 0;
		}
		return n;
	}
	QStringList lines() const { return m_lines; }

private:
	struct Conn
	{
		QTcpSocket* socket;
		QByteArray request;
	};

	void acceptConnection()
	{
		QTcpSocket* socket = m_server.nextPendingConnection();
		Conn* conn = new Conn{socket, QByteArray()};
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
		// every request of the service is a GET or a POST of "{}"
		const int headerEnd = conn->request.indexOf("\r\n\r\n");
		if (headerEnd < 0)
		{
			return;
		}
		qint64 bodyNeeded = 0;
		for (const QByteArray& line : conn->request.left(headerEnd).split('\n'))
		{
			if (line.toLower().startsWith("content-length:"))
			{
				bodyNeeded = line.mid(line.indexOf(':') + 1).trimmed().toLongLong();
			}
		}
		if (conn->request.size() - headerEnd - 4 < bodyNeeded)
		{
			return;
		}

		const QString line = QString::fromUtf8(
			conn->request.left(conn->request.indexOf(" HTTP")));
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

const QByteArray IdentityOk = "{\"service\":\"acemusic\",\"version\":\"0.1.0\"}";

QByteArray infoOf(const QString& readiness, bool busy = false,
	const QString& running = QString(), const QString& queued = QString())
{
	return "{\"readiness\":\"" + readiness.toUtf8() + "\",\"busy\":"
		+ (busy ? "true" : "false") + ",\"running\":[" + running.toUtf8()
		+ "],\"queued\":[" + queued.toUtf8() + "]}";
}

//! Whether process `pid` runs: a zombie does not.
bool alive(qint64 pid)
{
	QFile stat(QStringLiteral("/proc/%1/stat").arg(pid));
	if (!stat.open(QIODevice::ReadOnly))
	{
		return false;
	}
	const QByteArray content = stat.readAll();
	const int close = content.lastIndexOf(')');
	return close >= 0 && close + 2 < content.size() && content.at(close + 2) != 'Z';
}

QString readFile(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

void writeFile(const QString& path, const QByteArray& content)
{
	QFile file(path);
	QVERIFY2(file.open(QIODevice::WriteOnly), qPrintable(path));
	file.write(content);
}

//! A tidy workspace: a program script, a models folder with the three
//! folders the service needs, a meminfo file and an output folder name.
struct Workspace
{
	QTemporaryDir dir;
	QString program;
	QString models;
	QString out;
	QString meminfo;

	Workspace()
	{
		program = dir.filePath("fake-acemusic");
		models = dir.filePath("models");
		out = dir.filePath("out/songs");
		meminfo = dir.filePath("meminfo");
		for (const char* name : {"lm-int8", "dit", "decoder"})
		{
			QDir().mkpath(models + "/" + name);
		}
		setMemory(16777216);
		// records how it was started, writes two lines of output and stays
		writeScript("echo \"$@\" > \"" + dir.path() + "/args\"\n"
			"echo \"$ACEMUSIC_LOW_VRAM $ACEMUSIC_DECODER_HALF\" > \"" + dir.path() + "/env\"\n"
			"echo $$ > \"" + dir.path() + "/pid\"\n"
			"echo \"hello out\"\n"
			"echo \"hello err\" >&2\n"
			"exec sleep 60\n");
	}

	void setMemory(qint64 kb)
	{
		writeFile(meminfo, "MemTotal: 99999999 kB\nMemFree:   "
			+ QByteArray::number(kb) + " kB\nMemAvailable: 99999999 kB\n");
	}

	void writeScript(const QString& body)
	{
		writeFile(program, "#!/bin/sh\n" + body.toUtf8());
		QFile::setPermissions(program, QFileDevice::ReadOwner | QFileDevice::WriteOwner
			| QFileDevice::ExeOwner);
	}

	AceMusicSettings settings(int port) const
	{
		AceMusicSettings s;
		s.program = program;
		s.models = models;
		s.port = port;
		s.out = out;
		s.meminfoPath = meminfo;
		s.shutdownGraceSeconds = 1;
		s.terminateGraceSeconds = 1;
		return s;
	}

	qint64 pid() const { return readFile(dir.filePath("pid")).trimmed().toLongLong(); }
};

//! Runs ensureRunning() and returns its failure text ("" when ready).
QString ensure(AceMusicService& service, int timeoutMs = 10000)
{
	QSignalSpy ready(&service, &AceMusicService::ready);
	QSignalSpy failed(&service, &AceMusicService::failed);
	if (!service.ensureRunning())
	{
		return QStringLiteral("<refused>");
	}
	if (ready.count() + failed.count() != 0)
	{
		return QStringLiteral("<emitted inside ensureRunning>");
	}
	const int waitLimit = timeoutMs;
	QElapsedTimer clock;
	clock.start();
	while (ready.count() + failed.count() == 0 && clock.elapsed() < waitLimit)
	{
		QTest::qWait(20);
	}
	if (ready.count() + failed.count() != 1)
	{
		return QStringLiteral("<no single signal>");
	}
	return failed.count() == 1 ? failed.at(0).at(0).toString() : QString();
}

class EnvGuard
{
public:
	explicit EnvGuard(const char* name) : m_name(name), m_had(qEnvironmentVariableIsSet(name)),
		m_old(qgetenv(name)) {}
	~EnvGuard()
	{
		if (m_had)
		{
			qputenv(m_name, m_old);
		}
		else
		{
			qunsetenv(m_name);
		}
	}
private:
	const char* m_name;
	bool m_had;
	QByteArray m_old;
};

} // namespace

class AceMusicServiceTest : public QObject
{
	Q_OBJECT
private slots:
	void testSettingsFromEnvironment()
	{
		const char* names[] = {"DZ_ACEMUSIC", "DZ_ACEMUSIC_MODELS", "DZ_ACEMUSIC_PORT",
			"DZ_ACEMUSIC_OUT", "DZ_ACEMUSIC_IDLE_SECONDS", "DZ_ACEMUSIC_START_TIMEOUT",
			"DZ_ACEMUSIC_MEMINFO"};
		QList<EnvGuard*> guards;
		for (const char* name : names)
		{
			guards.append(new EnvGuard(name));
			qunsetenv(name);
		}

		AceMusicSettings defaults = AceMusicSettings::fromEnvironment();
		QCOMPARE(defaults.program, QString());
		QCOMPARE(defaults.models, QString());
		QCOMPARE(defaults.port, 23765);
		QVERIFY(defaults.out.endsWith("/dhunzilla/acemusic"));
		QCOMPARE(defaults.idleSeconds, 600);
		QCOMPARE(defaults.startTimeoutSeconds, 300);
		QCOMPARE(defaults.meminfoPath, QString("/proc/meminfo"));
		QCOMPARE(defaults.shutdownGraceSeconds, 45);
		QCOMPARE(defaults.terminateGraceSeconds, 5);
		QCOMPARE(defaults.baseUrl(), QString("http://127.0.0.1:23765"));

		qputenv("DZ_ACEMUSIC", "/bin/prog");
		qputenv("DZ_ACEMUSIC_MODELS", "/m");
		qputenv("DZ_ACEMUSIC_PORT", "4000");
		qputenv("DZ_ACEMUSIC_OUT", "/o");
		qputenv("DZ_ACEMUSIC_IDLE_SECONDS", "10");
		qputenv("DZ_ACEMUSIC_START_TIMEOUT", "20");
		qputenv("DZ_ACEMUSIC_MEMINFO", "/tmp/mi");
		const AceMusicSettings set = AceMusicSettings::fromEnvironment();
		QCOMPARE(set.program, QString("/bin/prog"));
		QCOMPARE(set.models, QString("/m"));
		QCOMPARE(set.port, 4000);
		QCOMPARE(set.out, QString("/o"));
		QCOMPARE(set.idleSeconds, 10);
		QCOMPARE(set.startTimeoutSeconds, 20);
		QCOMPARE(set.meminfoPath, QString("/tmp/mi"));
		QCOMPARE(set.baseUrl(), QString("http://127.0.0.1:4000"));

		qputenv("DZ_ACEMUSIC_PORT", "abc");
		QCOMPARE(AceMusicSettings::fromEnvironment().port, 0);
		for (const char* bad : {"0", "x1", "-3"})
		{
			qputenv("DZ_ACEMUSIC_IDLE_SECONDS", bad);
			qputenv("DZ_ACEMUSIC_START_TIMEOUT", bad);
			const AceMusicSettings s = AceMusicSettings::fromEnvironment();
			QCOMPARE(s.idleSeconds, 600);
			QCOMPARE(s.startTimeoutSeconds, 300);
		}
		qDeleteAll(guards);
	}

	void testInvalidPort()
	{
		for (const int port : {0, -1, 65536})
		{
			AceMusicSettings settings;
			settings.port = port;
			AceMusicService service(settings);
			QCOMPARE(ensure(service), QStringLiteral("Invalid ACE Music port: %1").arg(port));
			QVERIFY(!service.isOwned());
		}
	}

	void testReuseRunningService()
	{
		FakeAceServer server;
		QVERIFY(server.ok());
		server.answer("GET /api/identity", 200, IdentityOk);
		server.answer("GET /api/info", 200, infoOf("ready"));

		Workspace ws; // never used: nothing is started
		AceMusicService service(ws.settings(server.port()));
		QSignalSpy ready(&service, &AceMusicService::ready);
		QVERIFY(service.ensureRunning());
		QCOMPARE(ready.count(), 0);
		QVERIFY(!service.ensureRunning()); // one at a time
		QTRY_COMPARE(ready.count(), 1);
		QVERIFY(!service.isOwned());
		QCOMPARE(service.servicePid(), qint64(0));
		QVERIFY(!QFileInfo::exists(ws.out)); // nothing was written
		QCOMPARE(server.count("GET /api/identity"), 1);
		QCOMPARE(server.count("GET /api/info"), 1);

		// a second call works again, and a service we did not start is not stopped
		QCOMPARE(ensure(service), QString());
		QVERIFY(!service.shutdown());
		QCOMPARE(server.count("POST /api/shutdown"), 0);
	}

	void testReuseWaitsForReadiness()
	{
		FakeAceServer server;
		server.answer("GET /api/identity", 200, IdentityOk);
		server.answer("GET /api/info", 200, infoOf("warming"));
		server.answer("GET /api/info", 503, "{}");
		server.answer("GET /api/info", 200, infoOf("ready"));
		Workspace ws;
		AceMusicService service(ws.settings(server.port()));
		QCOMPARE(ensure(service), QString());
		QCOMPARE(server.count("GET /api/info"), 3);
	}

	void testReuseFailedAndTimeout()
	{
		{
			FakeAceServer server;
			server.answer("GET /api/identity", 200, IdentityOk);
			server.answer("GET /api/info", 200, infoOf("failed"));
			Workspace ws;
			AceMusicService service(ws.settings(server.port()));
			QCOMPARE(ensure(service), QString("ACE Music did not start: model loading failed"));
		}
		{
			FakeAceServer server;
			server.answer("GET /api/identity", 200, IdentityOk);
			server.answer("GET /api/info", 200, infoOf("warming"));
			Workspace ws;
			AceMusicSettings settings = ws.settings(server.port());
			settings.startTimeoutSeconds = 1;
			AceMusicService service(settings);
			QCOMPARE(ensure(service), QString("ACE Music did not start: not ready after 1 s"));
			QVERIFY(server.count("GET /api/info") >= 2);
		}
	}

	void testPortUsedByAnotherProgram()
	{
		Workspace ws;
		const QList<QPair<int, QByteArray>> answers = {
			{200, "{\"service\":\"other\"}"}, {200, "[]"}, {404, "{}"},
			{200, "not json"}, {503, IdentityOk}};
		for (const auto& answer : answers)
		{
			FakeAceServer server;
			server.answer("GET /api/identity", answer.first, answer.second);
			AceMusicService service(ws.settings(server.port()));
			QCOMPARE(ensure(service),
				QStringLiteral("Port %1 is used by another program").arg(server.port()));
			QVERIFY(!QFileInfo::exists(ws.out));
		}
		// no answer within 2000 ms
		FakeAceServer silent;
		silent.stay("GET /api/identity");
		AceMusicService service(ws.settings(silent.port()));
		QCOMPARE(ensure(service),
			QStringLiteral("Port %1 is used by another program").arg(silent.port()));
	}

	void testProgramAndModelsChecks()
	{
		const int port = closedPort();
		Workspace ws;

		AceMusicSettings settings = ws.settings(port);
		settings.program.clear();
		{
			AceMusicService service(settings);
			QCOMPARE(ensure(service), QString("ACE Music program not set"));
		}
		// a missing file, a folder and a file that is not executable
		const QString plain = ws.dir.filePath("plain");
		writeFile(plain, "#!/bin/sh\n");
		for (const QString& program : {ws.dir.filePath("nope"), ws.dir.path(), plain})
		{
			settings.program = program;
			AceMusicService service(settings);
			QCOMPARE(ensure(service), "ACE Music program not found: " + program);
		}

		settings = ws.settings(port);
		settings.models.clear();
		{
			AceMusicService service(settings);
			QCOMPARE(ensure(service), QString("ACE Music models not set"));
		}
		for (const char* missing : {"lm-int8", "dit", "decoder"})
		{
			QDir(ws.models + "/" + missing).removeRecursively();
			settings = ws.settings(port);
			AceMusicService service(settings);
			QCOMPARE(ensure(service), "ACE Music models not found: " + ws.models);
			QDir().mkpath(ws.models + "/" + missing);
		}
		settings.models = ws.dir.filePath("absent");
		{
			AceMusicService service(settings);
			QCOMPARE(ensure(service), "ACE Music models not found: " + settings.models);
		}
		QVERIFY(!QFileInfo::exists(ws.out));
		QVERIFY(!QFileInfo::exists(ws.dir.filePath("args")));
	}

	void testMemoryRefusal()
	{
		const int port = closedPort();
		Workspace ws;
		struct Case { qint64 kb; QString text; };
		const QList<Case> cases = {
			{8388607, "7.9"}, {6815744, "6.5"}, {0, "0.0"}, {1048576, "1.0"}, {8000000, "7.6"}};
		for (const Case& c : cases)
		{
			ws.setMemory(c.kb);
			AceMusicService service(ws.settings(port));
			QCOMPARE(ensure(service),
				"Not enough free memory for ACE Music (" + c.text + " GiB free, 8 GiB needed)");
			QVERIFY(!service.isOwned());
			QVERIFY(!QFileInfo::exists(ws.out));
			QVERIFY(!QFileInfo::exists(ws.dir.filePath("args")));
		}

		AceMusicSettings settings = ws.settings(port);
		settings.meminfoPath = ws.dir.filePath("no-such-file");
		{
			AceMusicService service(settings);
			QCOMPARE(ensure(service), "Could not read free memory from " + settings.meminfoPath);
		}
		writeFile(ws.meminfo, "MemTotal: 5 kB\nMemAvailable: 5 kB\n");
		settings.meminfoPath = ws.meminfo;
		{
			AceMusicService service(settings);
			QCOMPARE(ensure(service), "Could not read free memory from " + ws.meminfo);
		}
		QVERIFY(!QFileInfo::exists(ws.out));
	}

	// Exactly 8 GiB is enough; the program is run with the exact arguments and
	// environment, its output is kept in the log, the service comes up, is ours,
	// and is stopped by shutdown().
	void testStartAndShutdown()
	{
		const quint16 port = closedPort();
		Workspace ws;
		ws.setMemory(8388608);

		FakeAceServer server(false);
		server.answer("GET /api/identity", 200, IdentityOk);
		server.answer("GET /api/info", 200, infoOf("warming"));
		server.answer("GET /api/info", 200, infoOf("ready"));
		server.answer("POST /api/shutdown", 202, "{\"shutting_down\":true}");

		AceMusicService service(ws.settings(port));
		QSignalSpy ready(&service, &AceMusicService::ready);
		QSignalSpy failed(&service, &AceMusicService::failed);
		QSignalSpy stopped(&service, &AceMusicService::stopped);
		QVERIFY(service.ensureRunning());

		// the "service" comes up once its program was started
		QTRY_VERIFY(QFile::exists(ws.dir.filePath("args")) && ws.pid() > 0);
		QVERIFY(server.listenOn(port));
		QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 15000);
		QCOMPARE(failed.count(), 0);

		const QString expectedArgs = QStringLiteral(
			"serve --models %1 --port %2 --out %3 --target %1/lm-int8 "
			"--gpu-memory-utilization 0.06 --kv-cache-memory-bytes 2147483648 --staged")
			.arg(ws.models).arg(port).arg(ws.out);
		QCOMPARE(readFile(ws.dir.filePath("args")).trimmed(), expectedArgs);
		QCOMPARE(readFile(ws.dir.filePath("env")).trimmed(), QString("1 1"));

		QVERIFY(service.isOwned());
		QCOMPARE(service.servicePid(), ws.pid());
		QVERIFY(alive(service.servicePid()));
		QCOMPARE(service.logPath(), ws.out + "/dhunzilla-acemusic.log");
		const QStringList output = service.lastOutput();
		QCOMPARE(output.size(), 2);
		QVERIFY(output.contains("hello out"));
		QVERIFY(output.contains("hello err"));

		const qint64 pid = service.servicePid();
		QVERIFY(service.shutdown());
		QVERIFY(service.shutdown()); // already stopping
		QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 15000);
		QVERIFY(!service.isOwned());
		QCOMPARE(service.servicePid(), qint64(0));
		QCOMPARE(server.count("POST /api/shutdown"), 1);
		QTRY_VERIFY(!alive(pid));
		QVERIFY(!service.shutdown());
	}

	// DZ_ACEMUSIC_PYTHON is read; the program sees ACEMUSIC_PYTHON only when
	// `python` is set; startWatcher() runs `<program> ace-watch <port> <pid>`
	// detached for an owned service and does nothing for another one.
	void testPythonSetting()
	{
		EnvGuard guard("DZ_ACEMUSIC_PYTHON");
		EnvGuard inherited("ACEMUSIC_PYTHON");
		qunsetenv("DZ_ACEMUSIC_PYTHON");
		qunsetenv("ACEMUSIC_PYTHON");
		QCOMPARE(AceMusicSettings::fromEnvironment().python, QString());
		qputenv("DZ_ACEMUSIC_PYTHON", "/opt/py/bin/python");
		QCOMPARE(AceMusicSettings::fromEnvironment().python, QString("/opt/py/bin/python"));
		qputenv("DZ_ACEMUSIC_PYTHON", "");
		QCOMPARE(AceMusicSettings::fromEnvironment().python, QString());

		for (const QString& python : {QString("/opt/py/bin/python"), QString()})
		{
			const quint16 port = closedPort();
			Workspace ws;
			ws.writeScript("echo \"[$ACEMUSIC_PYTHON]\" > \"" + ws.dir.path() + "/py\"\n"
				"echo $$ > \"" + ws.dir.path() + "/pid\"\n"
				"exec sleep 60\n");
			writeFile(ws.dir.filePath("watcher"), ("#!/bin/sh\n"
				"echo \"$@\" > \"" + ws.dir.path() + "/watched\"\n").toUtf8());
			QFile::setPermissions(ws.dir.filePath("watcher"), QFileDevice::ReadOwner
				| QFileDevice::WriteOwner | QFileDevice::ExeOwner);

			FakeAceServer server(false);
			server.answer("GET /api/identity", 200, IdentityOk);
			server.answer("GET /api/info", 200, infoOf("ready"));
			server.answer("POST /api/shutdown", 202, "{\"shutting_down\":true}");

			AceMusicSettings settings = ws.settings(port);
			settings.python = python;
			AceMusicService service(settings);
			QVERIFY(!service.startWatcher(ws.dir.filePath("watcher"))); // not owned
			QSignalSpy ready(&service, &AceMusicService::ready);
			QVERIFY(service.ensureRunning());
			QTRY_VERIFY(QFile::exists(ws.dir.filePath("py")) && ws.pid() > 0);
			QVERIFY(server.listenOn(port));
			QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 15000);
			QCOMPARE(readFile(ws.dir.filePath("py")).trimmed(),
				QStringLiteral("[%1]").arg(python));

			QVERIFY(service.startWatcher(ws.dir.filePath("watcher")));
			QTRY_VERIFY(QFile::exists(ws.dir.filePath("watched")));
			QCOMPARE(readFile(ws.dir.filePath("watched")).trimmed(),
				QStringLiteral("ace-watch %1 %2").arg(port).arg(service.servicePid()));

			QSignalSpy stopped(&service, &AceMusicService::stopped);
			QVERIFY(service.shutdown());
			QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 15000);
			QVERIFY(!service.startWatcher(ws.dir.filePath("watcher")));
		}
	}

	void testStartedServiceThatExitsAndFailsToLoad()
	{
		const quint16 port = closedPort();
		Workspace ws;
		// a program that prints and ends at once
		ws.writeScript("echo \"boom\" >&2\nexit 3\n");
		{
			AceMusicService service(ws.settings(port));
			QCOMPARE(ensure(service), QString("ACE Music did not start: the service exited"));
			QVERIFY(!service.isOwned());
			QCOMPARE(service.lastOutput(), QStringList({"boom"}));
		}

		// a program whose interpreter is missing
		ws.writeScript("");
		writeFile(ws.program, "#!/nonexistent/interpreter\n");
		QFile::setPermissions(ws.program, QFileDevice::ReadOwner | QFileDevice::WriteOwner
			| QFileDevice::ExeOwner);
		AceMusicService service(ws.settings(port));
		QCOMPARE(ensure(service),
			"ACE Music did not start: could not run " + ws.program);
	}

	void testStartedServiceReportsFailedLoading()
	{
		const quint16 port = closedPort();
		Workspace ws;
		FakeAceServer server(false);
		server.answer("GET /api/identity", 200, IdentityOk);
		server.answer("GET /api/info", 200, infoOf("failed"));

		AceMusicService service(ws.settings(port));
		QSignalSpy failed(&service, &AceMusicService::failed);
		QVERIFY(service.ensureRunning());
		QTRY_VERIFY(ws.pid() > 0);
		QVERIFY(server.listenOn(port));
		QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 15000);
		QCOMPARE(failed.at(0).at(0).toString(),
			QString("ACE Music did not start: model loading failed"));
		QVERIFY(!service.isOwned());
		// the service we started was sent SIGTERM
		QTRY_VERIFY_WITH_TIMEOUT(!alive(ws.pid()), 5000);
	}

	void testStartedServiceNotReadyInTime()
	{
		const quint16 port = closedPort();
		Workspace ws;
		AceMusicSettings settings = ws.settings(port);
		settings.startTimeoutSeconds = 1;

		AceMusicService service(settings);
		QCOMPARE(ensure(service), QString("ACE Music did not start: not ready after 1 s"));
		QVERIFY(!service.isOwned());
		QTRY_VERIFY_WITH_TIMEOUT(!alive(ws.pid()), 5000);
	}

	void testLastOutput()
	{
		Workspace ws;
		AceMusicService service(ws.settings(1));
		QCOMPARE(service.lastOutput(), QStringList());
		QDir().mkpath(ws.out);
		QByteArray log;
		for (int i = 1; i <= 25; ++i)
		{
			log += "line " + QByteArray::number(i) + "\n";
		}
		log += "\n\n";
		writeFile(service.logPath(), log);
		const QStringList lines = service.lastOutput();
		QCOMPARE(lines.size(), 20);
		QCOMPARE(lines.first(), QString("line 6"));
		QCOMPARE(lines.last(), QString("line 25"));

		writeFile(service.logPath(), "a\nb");
		QCOMPARE(service.lastOutput(), QStringList({"a", "b"}));
	}

	// watch(): a service that stays idle for idleSeconds is shut down; a busy
	// poll starts the idle stretch over; the process ending ends the watch with
	// no shutdown request.
	void testWatchStopsIdleService()
	{
		Workspace ws;
		QProcess process;
		process.start("sleep", {"60"});
		QVERIFY(process.waitForStarted());
		const qint64 pid = process.processId();

		FakeAceServer server;
		server.answer("GET /api/info", 200, infoOf("ready", true, "\"abc\""));
		server.answer("GET /api/info", 200, infoOf("ready"));
		server.answer("POST /api/shutdown", 202, "{}");

		AceMusicSettings settings = ws.settings(server.port());
		settings.idleSeconds = 3;
		AceMusicService service(settings);
		QSignalSpy stopped(&service, &AceMusicService::stopped);
		QElapsedTimer clock;
		clock.start();
		service.watch(pid);
		QVERIFY(service.isOwned());
		QCOMPARE(service.servicePid(), pid);
		QVERIFY(!service.ensureRunning());
		QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 20000);
		// the busy first poll delays the idle stretch: busy at 0 s, idle from
		// 2 s, shut down once 3 s of idleness passed (>= 5 s in all)
		QVERIFY2(clock.elapsed() >= 4800, qPrintable(QString::number(clock.elapsed())));
		QCOMPARE(server.count("POST /api/shutdown"), 1);
		QTRY_COMPARE_WITH_TIMEOUT(process.state(), QProcess::NotRunning, 5000);
		QVERIFY(!service.isOwned());
	}

	void testWatchEndsWhenProcessEnds()
	{
		Workspace ws;
		QProcess process;
		process.start("sleep", {"60"});
		QVERIFY(process.waitForStarted());

		FakeAceServer server;
		server.answer("GET /api/info", 200, infoOf("ready", true));
		AceMusicService service(ws.settings(server.port()));
		QSignalSpy stopped(&service, &AceMusicService::stopped);
		service.watch(process.processId());
		QTest::qWait(300);
		QCOMPARE(stopped.count(), 0);
		process.kill();
		QVERIFY(process.waitForFinished(5000));
		QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 10000);
		QCOMPARE(server.count("POST /api/shutdown"), 0);
	}

	void testDestroyDoesNotStopService()
	{
		const quint16 port = closedPort();
		Workspace ws;
		FakeAceServer server(false);
		server.answer("GET /api/identity", 200, IdentityOk);
		server.answer("GET /api/info", 200, infoOf("ready"));
		qint64 pid = 0;
		{
			AceMusicService service(ws.settings(port));
			QSignalSpy ready(&service, &AceMusicService::ready);
			QVERIFY(service.ensureRunning());
			QTRY_VERIFY(ws.pid() > 0);
			QVERIFY(server.listenOn(port));
			QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 15000);
			pid = service.servicePid();
		}
		QTest::qWait(200);
		QVERIFY(alive(pid));
		QCOMPARE(server.count("POST /api/shutdown"), 0);
		::kill(static_cast<pid_t>(pid), SIGKILL);
	}
};

QTEST_GUILESS_MAIN(AceMusicServiceTest)

#include "AceMusicServiceTest.moc"
