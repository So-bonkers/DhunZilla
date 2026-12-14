/*
 * GenerateMusicWindowTest.cpp - tests of the "Generate music..." window and its
 *                                Edit menu item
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

#include <sndfile.h>

#include <QAction>
#include <QCheckBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUrl>

#include <vector>

#include "GenerateMusicWindow.h"

#include "Engine.h"
#include "PathUtil.h"
#include "ProjectJournal.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace {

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

const QString SongId = QStringLiteral("0123456789abcdef0123456789abcdef");
const QString SongPath = QStringLiteral("/api/sessions/") + SongId;

QJsonObject object(const QString& key, const QString& value)
{
	QJsonObject result;
	result[key] = value;
	return result;
}

QJsonObject progressEvent(int seq, const QString& stage, int tokens)
{
	QJsonObject event;
	event["event"] = QStringLiteral("lm_progress");
	event["seq"] = seq;
	event["id"] = SongId;
	event["stage"] = stage;
	event["tokens"] = tokens;
	return event;
}

QJsonObject eventsReply(const QJsonArray& events, const QString& status)
{
	QJsonObject result;
	result["events"] = events;
	result["status"] = status;
	return result;
}

//! A 48 kHz stereo WAV of `frames` frames of a tone, as the service writes it.
QByteArray wavBytes(int frames)
{
	QTemporaryDir dir;
	const QString path = dir.filePath("t.wav");
	auto info = SF_INFO{};
	info.samplerate = 48000;
	info.channels = 2;
	info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
	SNDFILE* f = sf_open(path.toLocal8Bit().constData(), SFM_WRITE, &info);
	std::vector<short> data(std::size_t(frames) * 2);
	for (std::size_t i = 0; i < data.size(); ++i)
	{
		data[i] = short((i / 2) % 100 * 200);
	}
	sf_write_short(f, data.data(), sf_count_t(data.size()));
	sf_close(f);
	QFile file(path);
	file.open(QIODevice::ReadOnly);
	return file.readAll();
}

//! A fake service that runs one whole song: identity, ready, create, a
//! progress report, then the finished song with its WAV.
void scriptSong(FakeAceServer& server)
{
	server.answer("GET /api/identity", 200, QJsonDocument(object("service", "acemusic"))
		.toJson(QJsonDocument::Compact));
	server.answer("GET /api/info", 200,
		"{\"readiness\":\"ready\",\"busy\":false,\"running\":[],\"queued\":[]}");
	server.answer("POST /api/sessions HTTP", 200, QJsonDocument(object("id", SongId))
		.toJson(QJsonDocument::Compact));
	server.answer("GET " + SongPath + "/events", 200, QJsonDocument(eventsReply(
		QJsonArray{progressEvent(1, "plan", 10), progressEvent(2, "music", 750)},
		"running")).toJson(QJsonDocument::Compact));
	server.answer("GET " + SongPath + "/events", 200, QJsonDocument(eventsReply(
		QJsonArray{progressEvent(3, "music", 1484)}, "running"))
		.toJson(QJsonDocument::Compact));
	server.answer("GET " + SongPath + "/events", 200, QJsonDocument(eventsReply(
		QJsonArray{progressEvent(4, "music", 1499)}, "complete"))
		.toJson(QJsonDocument::Compact));
	server.answer("GET " + SongPath + "/wav", 200, wavBytes(48000));
}

int sampleTracks()
{
	int n = 0;
	for (Track* track : Engine::getSong()->tracks())
	{
		n += track->type() == Track::Type::Sample ? 1 : 0;
	}
	return n;
}

} // namespace

class GenerateMusicWindowTest : public QObject
{
	Q_OBJECT

	template<typename T>
	static T* find(QWidget* w, const char* name)
	{
		T* child = w->findChild<T*>(name);
		return child;
	}

	AceMusicSettings settingsFor(const FakeAceServer& server, const QString& out) const
	{
		AceMusicSettings s;
		s.port = QUrl(server.url()).port();
		s.out = out;
		return s;
	}

private slots:
	void initTestCase() { Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	void init()
	{
		Engine::getSong()->clearProject();
		Engine::getSong()->setTempo(128);
		Engine::getSong()->getTimeSigModel().setNumerator(3);
	}

	void fields_are_prefilled_from_the_song()
	{
		GenerateMusicWindow window(AceMusicSettings{});
		QVERIFY(!window.isVisible());
		QCOMPARE(window.windowTitle(), QString("Generate music"));
		QCOMPARE(find<QSpinBox>(&window, "tempo")->value(), 128);
		QVERIFY(!find<QSpinBox>(&window, "tempo")->isEnabled());
		QVERIFY(find<QCheckBox>(&window, "useProjectTempo")->isChecked());
		QCOMPARE(find<QSpinBox>(&window, "beatsPerBar")->value(), 3);
		QCOMPARE(find<QSpinBox>(&window, "length")->value(), 60);
		QCOMPARE(find<QSpinBox>(&window, "length")->suffix(), QString(" s"));
		QCOMPARE(find<QSpinBox>(&window, "seed")->value(), -1);
		QCOMPARE(find<QSpinBox>(&window, "seed")->specialValueText(), QString("Random"));
		QCOMPARE(find<QProgressBar>(&window, "progress")->value(), 0);
		QCOMPARE(find<QPlainTextEdit>(&window, "description")->placeholderText(),
			QString("What the music should be like (required)"));

		// the request rules
		find<QPlainTextEdit>(&window, "description")->setPlainText("  slow\n beat  ");
		find<QPlainTextEdit>(&window, "lyrics")->setPlainText(" la\nla ");
		find<QLineEdit>(&window, "key")->setText("  A minor ");
		AceMusicRequest r = window.request();
		QCOMPARE(r.caption, QString("slow\n beat"));
		QCOMPARE(r.lyrics, QString(" la\nla "));
		QCOMPARE(r.bpm, 128);
		QCOMPARE(r.timesignature, 3);
		QCOMPARE(r.keyscale, QString("A minor"));
		QCOMPARE(r.duration, 60);
		QCOMPARE(r.seed, -1);

		find<QCheckBox>(&window, "useProjectTempo")->setChecked(false);
		QVERIFY(find<QSpinBox>(&window, "tempo")->isEnabled());
		for (const auto& c : QList<QPair<int, int>>{{29, 0}, {30, 30}, {300, 300}, {301, 0}})
		{
			find<QSpinBox>(&window, "tempo")->setValue(c.first);
			QCOMPARE(window.request().bpm, c.second);
		}
		find<QCheckBox>(&window, "useProjectTempo")->setChecked(true);
		QVERIFY(!find<QSpinBox>(&window, "tempo")->isEnabled());
		QCOMPARE(find<QSpinBox>(&window, "tempo")->value(), 128);

		// names and files
		QCOMPARE(GenerateMusicWindow::trackNameFor(
			"  Slow   dusty boom-bap beat, mellow Rhodes\n\tand soft vinyl hiss  "),
			QString("Slow dusty boom-bap beat, mellow Rhodes"));
		AceMusicSettings s;
		s.out = "/ace/out";
		QCOMPARE(GenerateMusicWindow::outputFolder("", s), QString("/ace/out"));
		QCOMPARE(GenerateMusicWindow::outputFolder("/music/projects/song.mmpz", s),
			QString("/music/projects"));
		QDir::setCurrent(QDir::tempPath());
		QCOMPARE(GenerateMusicWindow::outputFolder("demo/x.mmp", s),
			QDir::current().absoluteFilePath("demo"));
		QTemporaryDir dir;
		const QDateTime time(QDate(2026, 1, 2), QTime(3, 4, 5));
		QCOMPARE(GenerateMusicWindow::outputFileFor(dir.path(), time),
			dir.path() + "/ace-20260102-030405.wav");
		QFile(dir.path() + "/ace-20260102-030405.wav").open(QIODevice::WriteOnly);
		QCOMPARE(GenerateMusicWindow::outputFileFor(dir.path(), time),
			dir.path() + "/ace-20260102-030405-2.wav");

		// the menu item
		QMenu menu;
		QCOMPARE(GenerateMusicWindow::addGenerateMusicAction(nullptr, nullptr), nullptr);
		QAction* action = GenerateMusicWindow::addGenerateMusicAction(&menu, nullptr);
		QVERIFY(action != nullptr);
		QCOMPARE(action->text(), QString("Generate music..."));
		QCOMPARE(menu.actions().size(), 1);
		QWidget parent;
		GenerateMusicWindow* opened = GenerateMusicWindow::openGenerateMusic(&parent);
		QVERIFY(opened->isVisible());
		QVERIFY(opened->windowModality() == Qt::NonModal);
		opened->hide();
		QCOMPARE(GenerateMusicWindow::openGenerateMusic(&parent), opened);
		QVERIFY(opened->isVisible());
	}

	void generate_is_disabled_while_the_description_is_empty()
	{
		GenerateMusicWindow window(AceMusicSettings{});
		auto generate = find<QPushButton>(&window, "generate");
		auto cancel = find<QPushButton>(&window, "cancel");
		auto description = find<QPlainTextEdit>(&window, "description");
		QVERIFY(!generate->isEnabled());
		QVERIFY(!cancel->isEnabled());
		description->setPlainText(" \n\t ");
		QVERIFY(!generate->isEnabled());
		description->setPlainText("calm piano");
		QVERIFY(generate->isEnabled());
		description->clear();
		QVERIFY(!generate->isEnabled());
		window.generate();
		QVERIFY(!window.isRunning());
		window.cancel();
		QCOMPARE(find<QLabel>(&window, "error")->text(), QString());
	}

	void a_song_adds_one_sample_track_at_the_start()
	{
		QTemporaryDir dir;
		FakeAceServer server;
		QVERIFY(server.ok());
		scriptSong(server);

		GenerateMusicWindow window(settingsFor(server, dir.filePath("out/songs")));
		find<QPlainTextEdit>(&window, "description")->setPlainText("  Slow   dusty beat\n ");
		QStringList stages;
		auto client = window.findChild<AceMusicClient*>();
		QVERIFY(client != nullptr);
		connect(client, &AceMusicClient::progress, this,
			[&](const QString&, double) { stages << find<QLabel>(&window, "stage")->text(); });
		auto stage = find<QLabel>(&window, "stage");

		QCOMPARE(sampleTracks(), 0);
		window.generate();
		QVERIFY(window.isRunning());
		QCOMPARE(stage->text(), QString("Starting ACE Music..."));
		QVERIFY(!find<QPushButton>(&window, "generate")->isEnabled());
		QVERIFY(find<QPushButton>(&window, "cancel")->isEnabled());
		window.generate(); // one take at a time
		QTRY_VERIFY_WITH_TIMEOUT(!window.isRunning(), 15000);

		QCOMPARE(stage->text(), QString("Done"));
		QCOMPARE(find<QProgressBar>(&window, "progress")->value(), 100);
		QCOMPARE(find<QLabel>(&window, "error")->text(), QString());
		QVERIFY(find<QPushButton>(&window, "generate")->isEnabled());
		QVERIFY(!find<QPushButton>(&window, "cancel")->isEnabled());
		QCOMPARE(stages, QStringList({"Planning", "Writing music", "Writing music",
			"Decoding"}));

		QCOMPARE(sampleTracks(), 1);
		auto track = static_cast<SampleTrack*>(Engine::getSong()->tracks().back());
		QCOMPARE(track->name(), QString("Slow dusty beat"));
		QCOMPARE(track->numOfClips(), 1);
		auto clip = static_cast<SampleClip*>(track->getClip(0));
		QCOMPARE(clip->startPosition(), TimePos(0));
		const QString written = PathUtil::toAbsolute(clip->sampleFile());
		QVERIFY2(written.startsWith(dir.filePath("out/songs/ace-")), qPrintable(written));
		QVERIFY(written.endsWith(".wav"));
		QVERIFY(QFile::exists(written));
		QCOMPARE(server.count("POST /api/sessions HTTP"), 1);

		const QJsonObject body = server.bodyOf("POST /api/sessions HTTP");
		QCOMPARE(body.value("caption").toString(), QString("Slow   dusty beat"));
		QCOMPARE(body.value("timesignature").toInt(), 3);
		QCOMPARE(body.value("bpm").toInt(), 128);
		QCOMPARE(body.value("duration").toInt(), 60);
		QVERIFY(!body.contains("seed"));
		QVERIFY(!body.contains("keyscale"));

		// a second take adds a second track and a second file
		QTest::qWait(1100);
		window.generate();
		QTRY_VERIFY_WITH_TIMEOUT(!window.isRunning(), 15000);
		QCOMPARE(sampleTracks(), 2);
		QCOMPARE(QDir(dir.filePath("out/songs")).entryList({"ace-*.wav"}).size(), 2);
	}

	void one_undo_removes_the_song()
	{
		QTemporaryDir dir;
		FakeAceServer server;
		scriptSong(server);

		auto earlier = static_cast<SampleTrack*>(
			Track::create(Track::Type::Sample, Engine::getSong()));
		earlier->setName("earlier");
		earlier->createClip(TimePos(0));
		QCOMPARE(sampleTracks(), 1);

		GenerateMusicWindow window(settingsFor(server, dir.path()));
		find<QPlainTextEdit>(&window, "description")->setPlainText("calm piano");
		window.generate();
		QTRY_VERIFY_WITH_TIMEOUT(!window.isRunning(), 15000);
		QCOMPARE(sampleTracks(), 2);

		Engine::projectJournal()->undo();
		QCOMPARE(sampleTracks(), 1);
		QCOMPARE(Engine::getSong()->tracks().size(), 1);
		auto track = static_cast<SampleTrack*>(Engine::getSong()->tracks().front());
		QCOMPARE(track->name(), QString("earlier"));
		QCOMPARE(track->numOfClips(), 1);
	}

	void cancel_adds_nothing()
	{
		QTemporaryDir dir;
		{
			// cancelled while the song runs: the song's stop is posted
			FakeAceServer slow;
			slow.answer("GET /api/identity", 200, QJsonDocument(object("service", "acemusic"))
				.toJson(QJsonDocument::Compact));
			slow.answer("GET /api/info", 200,
				"{\"readiness\":\"ready\",\"busy\":false,\"running\":[],\"queued\":[]}");
			slow.answer("POST /api/sessions HTTP", 200,
				QJsonDocument(object("id", SongId)).toJson(QJsonDocument::Compact));
			slow.answer("GET " + SongPath + "/events", 200, QJsonDocument(eventsReply(
				QJsonArray{progressEvent(1, "music", 300)}, "running"))
				.toJson(QJsonDocument::Compact));
			slow.answer("POST " + SongPath + "/stop", 200, "{}");

			GenerateMusicWindow window(settingsFor(slow, dir.path()));
			find<QPlainTextEdit>(&window, "description")->setPlainText("calm piano");
			window.generate();
			QTRY_VERIFY_WITH_TIMEOUT(find<QProgressBar>(&window, "progress")->value() > 0, 15000);
			window.cancel();
			QVERIFY(!window.isRunning());
			QCOMPARE(find<QLabel>(&window, "error")->text(), QString("Cancelled"));
			QCOMPARE(find<QLabel>(&window, "stage")->text(), QString());
			QCOMPARE(find<QProgressBar>(&window, "progress")->value(), 0);
			QVERIFY(find<QPushButton>(&window, "generate")->isEnabled());
			QVERIFY(!find<QPushButton>(&window, "cancel")->isEnabled());
			QTRY_COMPARE(slow.count("POST " + SongPath + "/stop"), 1);
			QTest::qWait(300);
			QCOMPARE(find<QLabel>(&window, "error")->text(), QString("Cancelled"));
			QCOMPARE(sampleTracks(), 0);
			QVERIFY(QDir(dir.path()).entryList({"ace-*.wav"}).isEmpty());

			// closing is Cancel, then the window hides
			window.show();
			window.generate();
			QVERIFY(window.isRunning());
			window.close();
			QVERIFY(!window.isRunning());
			QVERIFY(!window.isVisible());
			QTest::qWait(500);
			QCOMPARE(sampleTracks(), 0);
		}
	}

	void a_failure_text_is_shown_and_nothing_added()
	{
		QTemporaryDir dir;
		{
			// no program and nothing listening: the service's own text
			AceMusicSettings s;
			s.port = 1;
			QTcpServer probe;
			QVERIFY(probe.listen(QHostAddress::LocalHost, 0));
			s.port = probe.serverPort();
			probe.close();
			s.out = dir.path();
			GenerateMusicWindow window(s);
			find<QPlainTextEdit>(&window, "description")->setPlainText("calm piano");
			window.generate();
			QTRY_VERIFY_WITH_TIMEOUT(!window.isRunning(), 15000);
			QCOMPARE(find<QLabel>(&window, "error")->text(), QString("ACE Music program not set"));
			QCOMPARE(find<QLabel>(&window, "stage")->text(), QString());
			QCOMPARE(find<QProgressBar>(&window, "progress")->value(), 0);
			QVERIFY(find<QPushButton>(&window, "generate")->isEnabled());
		}
		{
			// the song itself fails
			FakeAceServer server;
			server.answer("GET /api/identity", 200, QJsonDocument(object("service", "acemusic"))
				.toJson(QJsonDocument::Compact));
			server.answer("GET /api/info", 200,
				"{\"readiness\":\"ready\",\"busy\":false,\"running\":[],\"queued\":[]}");
			server.answer("POST /api/sessions HTTP", 500, "{}");
			GenerateMusicWindow window(settingsFor(server, dir.path()));
			find<QPlainTextEdit>(&window, "description")->setPlainText("calm piano");
			window.generate();
			QTRY_VERIFY_WITH_TIMEOUT(!window.isRunning(), 15000);
			QCOMPARE(find<QLabel>(&window, "error")->text(), QString("ACE Music failed: HTTP 500"));
			// the next take clears the error line
			window.generate();
			QVERIFY(find<QLabel>(&window, "error")->text().isEmpty());
			QTRY_VERIFY_WITH_TIMEOUT(!window.isRunning(), 15000);
		}
		QCOMPARE(sampleTracks(), 0);
		QVERIFY(QDir(dir.path()).entryList({"ace-*.wav"}).isEmpty());
	}

	void the_credit_line_links_to_ace_music()
	{
		GenerateMusicWindow window(AceMusicSettings{});
		auto credit = find<QLabel>(&window, "credit");
		QCOMPARE(credit->text(),
			QString("Music generation by <a href=\"https://acemusic.ai\">ACE Music</a>"));
		QVERIFY(credit->openExternalLinks());
		QCOMPARE(credit->textFormat(), Qt::RichText);
		window.show();
		QVERIFY(credit->isVisible());
	}
};

QTEST_MAIN(GenerateMusicWindowTest)

#include "GenerateMusicWindowTest.moc"
