/*
 * SplitAndTranscribeWindowTest.cpp - unit tests for the "Split and transcribe"
 *                                     menu item and its window: the stem split,
 *                                     then one note track per checked stem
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
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QAction>
#include <QCheckBox>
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
#include "SplitAndTranscribeWindow.h"
#include "StemSplitProgressWindow.h"
#include "TimePos.h"
#include "Track.h"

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

//! A done snapshot of a split: the bundle is result.stems_file.
QByteArray splitDoneSnapshot(const QString& bundlePath)
{
	return "{\"job_id\":\"s1\",\"backend\":\"demucs\",\"task\":\"separate\","
		"\"state\":\"done\",\"progress\":1.0,\"result\":{\"stems_file\":\""
		+ bundlePath.toUtf8() + "\"}}";
}

//! A failed snapshot in the real shape: error.message.
QByteArray failedSnapshot(const QString& id, const QString& message)
{
	return "{\"job_id\":\"" + id.toUtf8() + "\",\"state\":\"failed\","
		"\"error\":{\"message\":\"" + message.toUtf8() + "\"}}";
}

//! The four stem WAVs, their stems.json and one MIDI file per stem, in `dir`;
//! returns the bundle file.
QString writeFixture(const QString& dir)
{
	const QStringList names = {"bass", "drums", "other", "vocals"};
	QString entries;
	for (const QString& name : names)
	{
		if (!writeWav(dir + "/" + name + ".wav", 4410)
			|| !writeFile(dir + "/" + name + ".mid", midiFileOf(threeNoteEvents())))
		{
			return QString();
		}
		entries += QStringLiteral("%1{\"name\": \"%2\", \"file\": \"%2.wav\","
			" \"frames\": 4410}").arg(entries.isEmpty() ? "" : ", ", name);
	}
	const QString bundle = dir + "/stems.json";
	if (!writeFile(bundle, QStringLiteral("{\"schema\": 1, \"sample_rate\": 44100,"
		" \"channels\": 1, \"frames\": 4410, \"stems\": [%1]}").arg(entries).toUtf8()))
	{
		return QString();
	}
	return bundle;
}

using Response = FakeSidecar::Response;

//! The two answers of a split job that finishes at once.
void enqueueSplit(FakeSidecar& fake, const QString& bundle)
{
	fake.enqueue(Response{202, "{\"job_id\":\"s1\"}", true, 0});
	fake.enqueue(Response{200, splitDoneSnapshot(bundle), true, 0});
}

//! The two answers of a transcription that finishes at once.
void enqueueTranscribe(FakeSidecar& fake, const QString& id, const QString& midi)
{
	fake.enqueue(Response{202, "{\"job_id\":\"" + id.toUtf8() + "\"}", true, 0});
	QByteArray done = doneSnapshot(midi);
	done.replace("\"j7\"", "\"" + id.toUtf8() + "\"");
	fake.enqueue(Response{200, done, true, 0});
}

int trackCount()
{
	return static_cast<int>(lmms::Engine::getSong()->tracks().size());
}

} // namespace

class SplitAndTranscribeWindowTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		using namespace lmms;
		// The note track wants the tripleoscillator plugin.
		qputenv("LMMS_PLUGIN_DIR",
			(QCoreApplication::applicationDirPath() + "/../plugins").toUtf8());
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		using namespace lmms;
		Engine::destroy();
	}

	void cleanup() { qunsetenv("LMMS_AI_SIDECAR_PORT"); }

	void the_boxes_are_the_four_stems_with_only_bass_checked()
	{
		using namespace lmms;
		using namespace lmms::gui;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeWav(dir.path() + "/clip.wav", 8820));
		SampleClip* clip = newClip(Engine::getSong());
		clip->setSampleFile(dir.path() + "/clip.wav");

		QCOMPARE(SplitAndTranscribeWindow::stemNames(),
			QStringList({"bass", "drums", "other", "vocals"}));
		QWidget parent;
		SplitAndTranscribeWindow window(clip, &parent);
		QCOMPARE(window.windowTitle(), QString("Split and transcribe"));
		QCOMPARE(window.windowModality(), Qt::NonModal);
		QVERIFY(!window.isVisible());
		QVERIFY(window.clip() == clip);

		auto layout = qobject_cast<QVBoxLayout*>(window.layout());
		Q_CHECK_PTR(layout);
		QCOMPARE(layout->count(), 8);
		const QStringList names = SplitAndTranscribeWindow::stemNames();
		for (int i = 0; i < 4; ++i)
		{
			auto box = qobject_cast<QCheckBox*>(layout->itemAt(i)->widget());
			QVERIFY(box != nullptr);
			QCOMPARE(box->text(), names[i]);
			QCOMPARE(box->isChecked(), names[i] == "bass");
			QVERIFY(window.stemBox(names[i]) == box);
		}
		QVERIFY(window.stemBox("keys") == nullptr);
		QVERIFY(window.stemBox("Bass") == nullptr);
		QCOMPARE(window.findChildren<QCheckBox*>().count(), 4);
		QCOMPARE(window.findChildren<QPushButton*>().count(), 2);
		QCOMPARE(window.findChildren<QLabel*>().count(), 3);

		// The menu item: one, enabled for a clip with audio, never starting a job.
		QMenu menu;
		SplitAndTranscribeWindow::addSplitAndTranscribeAction(&menu, clip, &parent);
		QCOMPARE(static_cast<int>(menu.actions().size()), 1);
		QCOMPARE(menu.actions().first()->text(), QString("Split and transcribe"));
		QVERIFY(menu.actions().first()->isEnabled());
		QMenu other;
		SplitAndTranscribeWindow::addSplitAndTranscribeAction(&other, nullptr, &parent);
		QVERIFY(!other.actions().first()->isEnabled());
		SplitAndTranscribeWindow::addSplitAndTranscribeAction(nullptr, clip, &parent);
		QVERIFY(SplitAndTranscribeWindow::openSplitAndTranscribe(nullptr, &parent) == nullptr);

		// One window per clip under one parent.
		SplitAndTranscribeWindow* opened =
			SplitAndTranscribeWindow::openSplitAndTranscribe(clip, &parent);
		QVERIFY(opened != nullptr);
		QVERIFY(opened->isVisible());
		QVERIFY(SplitAndTranscribeWindow::openSplitAndTranscribe(clip, &parent) == opened);
		SampleClip* second = newClip(Engine::getSong());
		second->setSampleFile(dir.path() + "/clip.wav");
		QVERIFY(SplitAndTranscribeWindow::openSplitAndTranscribe(second, &parent) != opened);
	}

	void no_port_at_start_says_so_and_starts_nothing()
	{
		using namespace lmms;
		using namespace lmms::gui;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeWav(dir.path() + "/clip.wav", 8820));
		SampleClip* clip = newClip(Engine::getSong());
		clip->setSampleFile(dir.path() + "/clip.wav");
		const int tracksBefore = trackCount();

		qunsetenv("LMMS_AI_SIDECAR_PORT");
		QWidget parent;
		SplitAndTranscribeWindow window(clip, &parent);
		window.setStepText("step");
		window.start();
		QCOMPARE(window.errorText(),
			QString("no AI sidecar port set (LMMS_AI_SIDECAR_PORT)"));
		QCOMPARE(window.percentText(), QString("0%"));
		QVERIFY(!window.hasJob());
		QCOMPARE(trackCount(), tracksBefore);

		// A later Start with a port works: the chain begins and is cancelled.
		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue(Response{202, "{\"job_id\":\"s1\"}", true, 0});
		fake.enqueue(Response{200, "{\"state\":\"running\"}", true, 0});
		qputenv("LMMS_AI_SIDECAR_PORT", QByteArray::number(fake.port()));
		window.start();
		QVERIFY(window.hasJob());
		QCOMPARE(window.errorText(), QString());
		QVERIFY(pumpUntil([&fake]() { return fake.requestCount() >= 1; }, 5000));
		window.cancel();
		QVERIFY(!window.hasJob());
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QCOMPARE(trackCount(), tracksBefore);
	}

	void the_checked_stems_are_transcribed_one_after_another()
	{
		using namespace lmms;
		using namespace lmms::gui;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeWav(dir.path() + "/clip.wav", 8820));
		const QString bundle = writeFixture(dir.path());
		QVERIFY(!bundle.isEmpty());
		SampleClip* clip = newClip(Engine::getSong());
		clip->setSampleFile(dir.path() + "/clip.wav");
		const int tracksBefore = trackCount();

		FakeSidecar fake;
		QVERIFY(fake.ok());
		enqueueSplit(fake, bundle);
		enqueueTranscribe(fake, "t1", dir.path() + "/bass.mid");
		enqueueTranscribe(fake, "t2", dir.path() + "/other.mid");
		qputenv("LMMS_AI_SIDECAR_PORT", QByteArray::number(fake.port()));

		QWidget parent;
		SplitAndTranscribeWindow window(clip, &parent);
		window.show();
		window.stemBox("other")->setChecked(true);
		window.start();
		// The boxes were read once: ticking more now changes nothing.
		window.stemBox("vocals")->setChecked(true);
		QCOMPARE(window.errorText(), QString());
		QVERIFY(window.hasJob());
		// A second Start while the chain runs does nothing.
		window.start();

		QVERIFY2(pumpUntil([&window]() { return !window.isVisible(); }, 20000),
			"the chain never ended");
		QVERIFY(!window.hasJob());
		QCOMPARE(window.errorText(), QString());
		QCOMPARE(fake.requestCount(), 6);
		QCOMPARE(trackCount(), tracksBefore + 6);
		QVERIFY(clip->isMuted());

		const auto& tracks = Engine::getSong()->tracks();
		const QStringList stems = {"bass", "drums", "other", "vocals"};
		for (int i = 0; i < 4; ++i)
		{
			QCOMPARE(static_cast<int>(tracks[tracksBefore + i]->type()),
				static_cast<int>(Track::Type::Sample));
			QCOMPARE(tracks[tracksBefore + i]->name(), stems[i]);
		}
		const QStringList notes = {"bass", "other"};
		for (int i = 0; i < 2; ++i)
		{
			Track* track = tracks[tracksBefore + 4 + i];
			QCOMPARE(static_cast<int>(track->type()),
				static_cast<int>(Track::Type::Instrument));
			QCOMPARE(track->name(), notes[i]);
			QCOMPARE(track->numOfClips(), 1);
			QCOMPARE(track->getClips().front()->startPosition().getTicks(), 0);
		}
		// The jobs asked for the stem files, one after another.
		QVERIFY(fake.request(0).contains("clip.wav"));

		// The window is reusable: a second chain adds a second set.
		enqueueSplit(fake, bundle);
		enqueueTranscribe(fake, "t1", dir.path() + "/bass.mid");
		window.stemBox("other")->setChecked(false);
		window.stemBox("vocals")->setChecked(false);
		window.show();
		window.start();
		QVERIFY(pumpUntil([&window]() { return !window.isVisible(); }, 20000));
		QCOMPARE(trackCount(), tracksBefore + 6 + 5);
	}

	void a_failed_transcription_keeps_what_arrived()
	{
		using namespace lmms;
		using namespace lmms::gui;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeWav(dir.path() + "/clip.wav", 8820));
		const QString bundle = writeFixture(dir.path());
		QVERIFY(!bundle.isEmpty());
		SampleClip* clip = newClip(Engine::getSong());
		clip->setSampleFile(dir.path() + "/clip.wav");
		const int tracksBefore = trackCount();

		FakeSidecar fake;
		QVERIFY(fake.ok());
		enqueueSplit(fake, bundle);
		enqueueTranscribe(fake, "t1", dir.path() + "/bass.mid");
		fake.enqueue(Response{202, "{\"job_id\":\"t2\"}", true, 0});
		fake.enqueue(Response{200, failedSnapshot("t2", "no pitch found"), true, 0});
		qputenv("LMMS_AI_SIDECAR_PORT", QByteArray::number(fake.port()));

		QWidget parent;
		SplitAndTranscribeWindow window(clip, &parent);
		window.show();
		window.stemBox("other")->setChecked(true);
		window.start();
		QVERIFY2(pumpUntil([&window]() { return !window.errorText().isEmpty(); }, 20000),
			"no failure was shown");
		QCOMPARE(window.errorText(),
			QString("transcribe other: job t2 failed: no pitch found"));
		QVERIFY(window.isVisible());
		QVERIFY(!window.hasJob());
		QCOMPARE(trackCount(), tracksBefore + 5);
		pumpEventsFor(800);
		QCOMPARE(fake.requestCount(), 6);

		// A stem the split did not produce.
		QVERIFY(writeFile(dir.path() + "/stems.json",
			"{\"schema\": 1, \"sample_rate\": 44100, \"channels\": 1,"
			" \"frames\": 4410, \"stems\": [{\"name\": \"bass\","
			" \"file\": \"bass.wav\", \"frames\": 4410}]}"));
		enqueueSplit(fake, bundle);
		enqueueTranscribe(fake, "t1", dir.path() + "/bass.mid");
		window.start();
		QVERIFY(pumpUntil([&window]()
			{ return window.errorText().contains("no stem named"); }, 20000));
		QCOMPARE(window.errorText(),
			QString("transcribe other: the split produced no stem named other"));
		QVERIFY(!window.hasJob());
		QCOMPARE(trackCount(), tracksBefore + 5 + 2);
	}

	void cancel_during_a_transcription_keeps_the_tracks_it_brought()
	{
		using namespace lmms;
		using namespace lmms::gui;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeWav(dir.path() + "/clip.wav", 8820));
		const QString bundle = writeFixture(dir.path());
		QVERIFY(!bundle.isEmpty());
		SampleClip* clip = newClip(Engine::getSong());
		clip->setSampleFile(dir.path() + "/clip.wav");
		const int tracksBefore = trackCount();

		FakeSidecar fake;
		QVERIFY(fake.ok());
		enqueueSplit(fake, bundle);
		enqueueTranscribe(fake, "t1", dir.path() + "/bass.mid");
		fake.enqueue(Response{202, "{\"job_id\":\"t2\"}", true, 0});
		QByteArray done = doneSnapshot(dir.path() + "/other.mid");
		fake.enqueue(Response{200, done, true, 2000}); // answered late

		qputenv("LMMS_AI_SIDECAR_PORT", QByteArray::number(fake.port()));
		QWidget parent;
		SplitAndTranscribeWindow window(clip, &parent);
		window.show();
		window.stemBox("other")->setChecked(true);
		window.start();
		QVERIFY(pumpUntil([&fake]() { return fake.requestCount() >= 5; }, 20000));
		// The 6th request goes out 500 ms after the 5th and is answered late; cancel from inside the client's wait.
		QTimer::singleShot(800, &window, [&window]() { window.cancel(); });
		QVERIFY(pumpUntil([&window]() { return !window.hasJob(); }, 20000));
		QVERIFY(!window.isVisible());
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		pumpEventsFor(2500);
		QCOMPARE(fake.requestCount(), 6);
		QCOMPARE(trackCount(), tracksBefore + 5);
		QVERIFY(clip->isMuted());
	}

	void a_deleted_clip_ends_the_chain()
	{
		using namespace lmms;
		using namespace lmms::gui;

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeWav(dir.path() + "/clip.wav", 8820));
		const QString bundle = writeFixture(dir.path());
		QVERIFY(!bundle.isEmpty());
		SampleClip* clip = newClip(Engine::getSong());
		clip->setSampleFile(dir.path() + "/clip.wav");
		const int tracksBefore = trackCount();

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue(Response{202, "{\"job_id\":\"s1\"}", true, 0});
		fake.enqueue(Response{200, splitDoneSnapshot(bundle), true, 2000});
		qputenv("LMMS_AI_SIDECAR_PORT", QByteArray::number(fake.port()));

		QWidget parent;
		SplitAndTranscribeWindow window(clip, &parent);
		window.show();
		window.start();
		QVERIFY(pumpUntil([&fake]() { return fake.requestCount() >= 1; }, 5000));
		QTimer::singleShot(800, &window, [clip]() { delete clip; });
		QVERIFY(pumpUntil([&window]() { return window.clip() == nullptr; }, 20000));
		QVERIFY(!window.hasJob());
		QVERIFY(!window.isVisible());
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		pumpEventsFor(2500);
		QCOMPARE(fake.requestCount(), 2);
		QCOMPARE(trackCount(), tracksBefore);
		QCOMPARE(window.errorText(), QString());

		// A Start now does nothing.
		window.start();
		QVERIFY(!window.hasJob());
		QCOMPARE(window.errorText(), QString());
	}

	void the_stem_pitch_ranges_are_as_stated()
	{
		using namespace lmms::gui;

		const auto bass = SplitAndTranscribeWindow::stemPitchRange(QStringLiteral("bass"));
		QVERIFY(bass.has_value());
		QCOMPARE(bass->first, 30.0);
		QCOMPARE(bass->second, 400.0);

		const auto vocals = SplitAndTranscribeWindow::stemPitchRange(QStringLiteral("vocals"));
		QVERIFY(vocals.has_value());
		QCOMPARE(vocals->first, 75.0);
		QCOMPARE(vocals->second, 1100.0);

		// The unpitched and the too-wide stem, and every name that is not one
		// of the four exactly: no band at all, not a band of zeros.
		const QStringList unbounded = {QStringLiteral("drums"), QStringLiteral("other"),
			QStringLiteral("keys"), QStringLiteral("Bass"), QStringLiteral("bass "),
			QString(), QStringLiteral("vocals2")};
		for (const QString& stem : unbounded)
		{
			QVERIFY2(!SplitAndTranscribeWindow::stemPitchRange(stem).has_value(),
				qPrintable(QStringLiteral("%1 must ask for no pitch range").arg(stem.isEmpty()
					? QStringLiteral("<empty>") : stem)));
		}
	}

	void each_stem_is_transcribed_with_its_own_pitch_range()
	{
		using namespace lmms;
		using namespace lmms::gui;

		// The body of a recorded request, parsed: Qt writes the keys of a
		// QJsonObject sorted and a whole double without a decimal point, so the
		// request text says the same thing in a shape no fixed string matches.
		auto paramsOf = [](const QByteArray& request) -> QJsonObject
		{
			const int bodyStart = request.indexOf("\r\n\r\n");
			if (bodyStart < 0)
			{
				return QJsonObject();
			}
			QJsonParseError error;
			const QJsonDocument document =
				QJsonDocument::fromJson(request.mid(bodyStart + 4), &error);
			if (error.error != QJsonParseError::NoError || !document.isObject())
			{
				return QJsonObject();
			}
			return document.object().value("params").toObject();
		};

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeWav(dir.path() + "/clip.wav", 8820));
		const QString bundle = writeFixture(dir.path());
		QVERIFY(!bundle.isEmpty());
		SampleClip* clip = newClip(Engine::getSong());
		clip->setSampleFile(dir.path() + "/clip.wav");
		const int tracksBefore = trackCount();

		const QStringList stems = {"bass", "drums", "other", "vocals"};
		FakeSidecar fake;
		QVERIFY(fake.ok());
		enqueueSplit(fake, bundle);
		for (int i = 0; i < stems.size(); ++i)
		{
			enqueueTranscribe(fake, QStringLiteral("t%1").arg(i + 1),
				dir.path() + "/" + stems[i] + ".mid");
		}
		qputenv("LMMS_AI_SIDECAR_PORT", QByteArray::number(fake.port()));

		QWidget parent;
		SplitAndTranscribeWindow window(clip, &parent);
		window.show();
		for (const QString& stem : stems)
		{
			window.stemBox(stem)->setChecked(true);
		}
		window.start();
		QVERIFY2(pumpUntil([&window]() { return !window.isVisible(); }, 20000),
			"the chain never ended");
		QVERIFY(!window.hasJob());
		QCOMPARE(window.errorText(), QString());
		// Two requests for the split, then a submit and one status per stem, in
		// check-box order: the submits are requests 2, 4, 6 and 8.
		QCOMPARE(fake.requestCount(), 10);
		QCOMPARE(trackCount(), tracksBefore + 8);
		QVERIFY(clip->isMuted());

		for (int i = 0; i < stems.size(); ++i)
		{
			QVERIFY2(fake.request(2 + 2 * i).contains("\r\n\r\n"),
				qPrintable(QStringLiteral("submit %1 has no body").arg(stems[i])));
			QVERIFY2(paramsOf(fake.request(2 + 2 * i))
				.value("audio_path").toString().endsWith(QStringLiteral("/") + stems[i]
				+ QStringLiteral(".wav")),
				qPrintable(QStringLiteral("submit %1 is not for %1.wav").arg(stems[i])));
		}

		const QJsonObject bassParams = paramsOf(fake.request(2));
		QVERIFY2(bassParams.contains("opts"), "the bass submit carries no opts");
		const QJsonObject bassOpts = bassParams.value("opts").toObject();
		QCOMPARE(bassOpts.value("min_hz").toDouble(), 30.0);
		QCOMPARE(bassOpts.value("max_hz").toDouble(), 400.0);

		// The bass band is the bass's own: the drums and the other stem are
		// asked for no band at all, so they carry no opts key whatsoever.
		const QJsonObject drumsParams = paramsOf(fake.request(4));
		QVERIFY2(!drumsParams.contains("opts"), "the drums submit carries an opts key");

		const QJsonObject otherParams = paramsOf(fake.request(6));
		QVERIFY2(!otherParams.contains("opts"), "the other submit carries an opts key");

		const QJsonObject vocalsParams = paramsOf(fake.request(8));
		QVERIFY2(vocalsParams.contains("opts"), "the vocals submit carries no opts");
		const QJsonObject vocalsOpts = vocalsParams.value("opts").toObject();
		QCOMPARE(vocalsOpts.value("min_hz").toDouble(), 75.0);
		QCOMPARE(vocalsOpts.value("max_hz").toDouble(), 1100.0);
	}
};

QTEST_MAIN(SplitAndTranscribeWindowTest)

#include "SplitAndTranscribeWindowTest.moc"
