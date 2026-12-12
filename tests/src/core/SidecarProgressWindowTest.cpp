/*
 * SidecarProgressWindowTest.cpp - unit tests for the window rules the AI sidecar
 *                                 job windows share: its three lines and its
 *                                 Start/Cancel row, the one way a job is let go
 *                                 of, the LMMS_AI_SIDECAR_PORT rule and the one
 *                                 menu item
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

#include <QByteArray>
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QEvent>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QLabel>
#include <QList>
#include <QMenu>
#include <QPushButton>
#include <QPointer>
#include <QQueue>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QVBoxLayout>

#include "SidecarProgressWindow.h"
#include "StemSplitJob.h"
#include "TranscribeJob.h"

// The shared base is written in namespace lmms::gui; naming it once here keeps
// the window under test readable as a plain subclass of it.
using namespace lmms::gui;

// The smallest job the base can adopt: the three signals of a sidecar job and
// the one call that stops its polling - no HTTP, nothing of a song.
class FakeJob : public QObject
{
	Q_OBJECT

public:
	using QObject::QObject;

	void setPollInterval(int milliseconds) { m_pollIntervalMs = milliseconds; }
	int pollInterval() const { return m_pollIntervalMs; }

	void reportProgress(int percent) { emit progress(percent); }
	void reportFailure(const QString& error) { emit failed(error); }
	void reportFinished(int result) { emit finished(result); }

signals:
	void progress(int percent);
	void failed(const QString& error);
	void finished(int result);

private:
	int m_pollIntervalMs = 500;
};

namespace {

// The base class owns no job of its own and starts nothing, so it is driven
// through the smallest window that can adopt one: the three lines, the two
// buttons and the let-go are the base's, and what a Start means here is a
// counter.
class TestWindow : public SidecarProgressWindow
{
	Q_OBJECT

public:
	TestWindow(const QString& title, QWidget* parent = nullptr)
		: SidecarProgressWindow(title, parent)
	{
		connect(this, &SidecarProgressWindow::startRequested,
			this, [this]() { ++m_starts; });
	}

	// adoptJob() is the base's, and protected: a derived window is who adopts.
	// The three types below are what the base has to fit - a test double and the
	// two real sidecar jobs.
	void adopt(FakeJob* job) { adoptJob(job); }
	void adopt(lmms::ai::TranscribeJob* job) { adoptJob(job); }
	void adopt(lmms::ai::StemSplitJob* job) { adoptJob(job); }
	// letGoOfJob() is protected too: a derived window may give its job up
	// without hiding.
	void giveUp() { letGoOfJob(); }

	int starts() const { return m_starts; }
	QString stepText() const { return m_stepLabel->text(); }
	QLabel* stepLabel() const { return m_stepLabel; }
	QLabel* percentLabel() const { return m_percentLabel; }
	QLabel* errorLabel() const { return m_errorLabel; }
	QPushButton* startButton() const { return m_startButton; }

private:
	int m_starts = 0;
};

// A window that chains several jobs: it overrides the virtual slot, so the base
// must neither give the job up nor hide here.
class ChainingWindow : public TestWindow
{
	Q_OBJECT

public:
	using TestWindow::TestWindow;

	int finishedSeen() const { return m_finishedSeen; }

	void jobFinished(int result) override
	{
		++m_finishedSeen;
		setStepText(QStringLiteral("step over (%1), next one").arg(result));
		// Deliberately not the base's jobFinished(): no let-go, no hide.
	}

private:
	int m_finishedSeen = 0;
};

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

void flushDeferredDeletions()
{
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

} // namespace

class SidecarProgressWindowTest : public QObject
{
	Q_OBJECT

private slots:
	// The window as the base builds it: its own non-modal Qt::Window, not shown
	// by the constructor and shown by openOrRaise(), with the step line, the
	// percent line at "0%" and the error line - all three there and visible from
	// the start, the empty ones included, before and after the window is shown,
	// all as plain text - and one row holding Start left of Cancel, exactly two
	// buttons. Start asks once per click; Cancel cancels.
	void the_window_shows_three_lines_and_a_start_and_cancel_row()
	{
		QWidget parent;
		TestWindow window("Split stems", &parent);

		QVERIFY(window.parentWidget() == &parent);
		QCOMPARE(window.windowTitle(), QString("Split stems"));
		QVERIFY(window.isWindow());
		QCOMPARE(window.windowModality(), Qt::NonModal);
		QCOMPARE(int(window.windowFlags() & Qt::Window), int(Qt::Window));

		// The constructor shows nothing; openOrRaise() does.
		QVERIFY(!window.isVisible());
		// ... and the lines are all there, visible to the window, before it is
		// ever shown, so that the layout does not jump once the job reports.
		QCOMPARE(window.stepText(), QString());
		QCOMPARE(window.percentText(), QString("0%"));
		QCOMPARE(window.errorText(), QString());

		const QList<QLabel*> labels = window.findChildren<QLabel*>();
		QCOMPARE(labels.count(), 3);
		for (const QLabel* label : labels)
		{
			QVERIFY2(label->isVisibleTo(&window),
				"a line is hidden while the window is closed");
			QVERIFY(!label->isVisible());
			QCOMPARE(label->textFormat(), Qt::PlainText);
		}

		// Step line, percent line, error line, then the Start/Cancel row.
		auto layout = qobject_cast<QVBoxLayout*>(window.layout());
		Q_CHECK_PTR(layout);
		QCOMPARE(layout->count(), 4);
		QVERIFY(layout->itemAt(0)->widget() == window.stepLabel());
		QVERIFY(layout->itemAt(1)->widget() == window.percentLabel());
		QVERIFY(layout->itemAt(2)->widget() == window.errorLabel());
		QLayoutItem* row = layout->itemAt(3);
		QVERIFY2(row->layout() != nullptr, "the buttons are not in a row");
		QCOMPARE(row->layout()->count(), 2);
		QVERIFY(row->layout()->itemAt(0)->widget() == window.startButton());

		const QList<QPushButton*> buttons = window.findChildren<QPushButton*>();
		QCOMPARE(buttons.count(), 2);
		QCOMPARE(window.startButton()->text(), QString("Start"));
		QPushButton* cancelButton =
			buttons.first() == window.startButton() ? buttons.last()
				: buttons.first();
		QVERIFY(cancelButton != window.startButton());
		QCOMPARE(cancelButton->text(), QString("Cancel"));
		QVERIFY(row->layout()->itemAt(1)->widget() == cancelButton);

		window.openOrRaise();
		QVERIFY(window.isVisible());
		for (const QLabel* label : labels)
		{
			QVERIFY2(label->isVisible(), "a line is missing once shown");
		}
		QCOMPARE(window.percentLabel()->text(), QString("0%"));

		// Start asks, exactly once per click, and means nothing by itself.
		QSignalSpy startsSpy(&window,
			&SidecarProgressWindow::startRequested);
		QVERIFY(startsSpy.isValid());
		window.startButton()->click();
		QCOMPARE(startsSpy.count(), 1);
		QCOMPARE(window.starts(), 1);
		QCOMPARE(window.percentText(), QString("0%"));
		QCOMPARE(window.errorText(), QString());

		// Cancel is the base's cancel(): it hides the window - and with no job
		// there, it touches nothing else.
		cancelButton->click();
		QVERIFY(!window.isVisible());
		QVERIFY(!window.hasJob());
		QCOMPARE(window.stepText(), QString());
		QCOMPARE(window.percentText(), QString("0%"));
		qDebug().noquote() << QStringLiteral("window \"%1\": 3 plain-text lines "
			"(\"%2\", \"%3\", \"%4\") and a row of \"%5\"/\"%6\", layout count %7")
			.arg(window.windowTitle(), window.stepText(), window.percentText(),
				window.errorText(), window.startButton()->text(),
				cancelButton->text()).arg(layout->count());
	}

	// What the job reports lands in the one line it belongs to, in place: the
	// percent line shows <percent>% and never a second percent, the error line
	// shows exactly one message, replaced by a later one and never concatenated,
	// and an empty message clears it. A failure hides nothing, clears no percent
	// and keeps the job. hasJob() is true from adoptJob() until the window gives
	// the job up, and false for adoptJob(nullptr); adopting a second job gives up
	// the first one first, so that nothing it reports later reaches the window.
	// adoptJob() fits the two real sidecar jobs as well as the double.
	void the_three_lines_show_what_the_job_reports()
	{
		using namespace lmms::ai;

		QWidget parent;
		auto window = new TestWindow("Split stems", &parent);
		QVERIFY(!window->hasJob());

		auto job = new FakeJob();
		window->adopt(job);
		QVERIFY(window->hasJob());

		// The step line is set through the base and reads back as it was given.
		window->setStepText("step 1 of 2: splitting stems");
		QCOMPARE(window->stepText(), QString("step 1 of 2: splitting stems"));
		QCOMPARE(window->stepLabel()->text(), window->stepText());
		window->setStepText("step 2 of 2: transcribing");
		QCOMPARE(window->stepText(), QString("step 2 of 2: transcribing"));

		window->openOrRaise();
		QVERIFY(window->isVisible());

		// One percent line, written in place.
		job->reportProgress(0);
		QCOMPARE(window->percentText(), QString("0%"));
		job->reportProgress(40);
		QCOMPARE(window->percentText(), QString("40%"));
		job->reportProgress(100);
		QCOMPARE(window->percentText(), QString("100%"));
		job->reportProgress(7);
		QCOMPARE(window->percentText(), QString("7%"));
		int percentLines = 0;
		for (const QLabel* label : window->findChildren<QLabel*>())
		{
			percentLines += label->text().contains('%') ? 1 : 0;
		}
		QCOMPARE(percentLines, 1);
		QVERIFY2(!window->percentText().contains(" %")
			&& !window->percentText().endsWith("%%"),
			"the percent line is not <percent>%");

		// One error message, unchanged, replaced - never concatenated.
		job->reportFailure("demucs is not running");
		QCOMPARE(window->errorText(), QString("demucs is not running"));
		QCOMPARE(window->errorLabel()->text(), window->errorText());
		job->reportFailure("job j7 failed: backend demucs is not installed");
		QCOMPARE(window->errorText(),
			QString("job j7 failed: backend demucs is not installed"));
		QVERIFY2(!window->errorText().contains("demucs is not running"),
			"the two failure messages were concatenated");
		// A failure changes nothing of the window and nothing of its job.
		QVERIFY(window->isVisible());
		QVERIFY(window->hasJob());
		QCOMPARE(window->percentText(), QString("7%"));
		QCOMPARE(job->pollInterval(), 500);
		// An empty message clears the line.
		job->reportFailure(QString());
		QCOMPARE(window->errorText(), QString());

		// A second job: the first one is given up first, so nothing it reports
		// later reaches the window, and the new one reports right away.
		auto second = new FakeJob();
		window->adopt(second);
		QVERIFY(window->hasJob());
		QCOMPARE(job->pollInterval(), std::numeric_limits<int>::max());
		job->reportProgress(55);
		job->reportFailure("a late answer of a request that was already out");
		job->reportFinished(1);
		QCOMPARE(window->percentText(), QString("7%"));
		QCOMPARE(window->errorText(), QString());
		QVERIFY(window->isVisible()); // the base's jobFinished() never ran for it
		QCOMPARE(second->pollInterval(), 500);
		second->reportProgress(90);
		QCOMPARE(window->percentText(), QString("90%"));
		second->reportFailure("still the same window");
		QCOMPARE(window->errorText(), QString("still the same window"));

		// The same template fits the real jobs, and letGoOfJob() is the derived
		// window's too.
		auto stemJob = new StemSplitJob(1, "/does/not/matter.wav");
		window->adopt(stemJob);
		QVERIFY(window->hasJob());
		QCOMPARE(int(window->findChildren<StemSplitJob*>().count()), 1);
		window->giveUp();
		QVERIFY(!window->hasJob());
		QCOMPARE(stemJob->pollInterval(), std::numeric_limits<int>::max());
		auto transcribeJob = new TranscribeJob(1, "/does/not/matter.wav");
		window->adopt(transcribeJob);
		QVERIFY(window->hasJob());
		QCOMPARE(int(window->findChildren<TranscribeJob*>().count()), 1);
		QCOMPARE(transcribeJob->pollInterval(), 500);

		// adoptJob(nullptr) leaves the window with no job at all.
		window->adopt(static_cast<TranscribeJob*>(nullptr));
		QVERIFY(!window->hasJob());
		QCOMPARE(window->percentText(), QString("90%"));
		QCOMPARE(window->errorText(), QString("still the same window"));

		// Every given-up job went through the event loop, none by hand.
		const QPointer<FakeJob> jobStays(job);
		const QPointer<FakeJob> secondStays(second);
		const QPointer<StemSplitJob> stemStays(stemJob);
		flushDeferredDeletions();
		QVERIFY2(jobStays == nullptr && secondStays == nullptr
			&& stemStays == nullptr, "a given-up job survived the event loop");
		qDebug().noquote() << QStringLiteral("percent \"%1\", error \"%2\", step "
			"\"%3\", job after a second adoptJob and an adoptJob(nullptr): %4")
			.arg(window->percentText(), window->errorText(), window->stepText())
			.arg(window->hasJob() ? "yes" : "none");
		delete window;
	}

	// Cancel, closing and a finished job do all four steps of the let-go - the
	// window stops hearing the job, its polling is stopped, it goes through
	// deleteLater() and hasJob() is false again - and hide the window without
	// destroying it: it stays a live child of its parent, holding its three
	// lines. A second Cancel, or a close after it, does nothing more. A subclass
	// overriding the virtual jobFinished() gets its own dispatch instead: the
	// base neither gives the job up nor hides, the job keeps reporting to the
	// other two lines, and Cancel ends it the usual way.
	void cancel_close_and_a_finished_job_all_let_go_of_the_job()
	{
		QWidget parent;

		// Cancel through the button.
		auto window = new TestWindow("Audio to MIDI", &parent);
		auto job = new FakeJob();
		window->adopt(job);
		window->openOrRaise();
		QVERIFY(window->isVisible());
		QCOMPARE(window->percentText(), QString("0%"));
		const QList<QPushButton*> buttons = window->findChildren<QPushButton*>();
		QCOMPARE(buttons.count(), 2);
		(buttons.first() == window->startButton() ? buttons.last()
			: buttons.first())->click();

		const QPointer<TestWindow> windowStays(window);
		const QPointer<FakeJob> jobStays(job);
		QVERIFY(!window->isVisible());
		QVERIFY(!window->hasJob());
		QCOMPARE(job->pollInterval(), std::numeric_limits<int>::max());
		QVERIFY2(jobStays != nullptr, "the click itself must not delete the job");
		// Nothing the job reports afterwards reaches the window.
		job->reportProgress(55);
		job->reportFailure("job j7 cancelled");
		job->reportFinished(1);
		QCOMPARE(window->percentText(), QString("0%"));
		QCOMPARE(window->errorText(), QString());
		// Still alive, still the parent's child, still holding its three lines.
		QVERIFY2(windowStays != nullptr, "the window destroyed itself");
		QVERIFY(window->parentWidget() == &parent);
		QCOMPARE(int(window->findChildren<QLabel*>().count()), 3);
		for (const QLabel* label : window->findChildren<QLabel*>())
		{
			QVERIFY(label->isVisibleTo(window));
		}
		// A second Cancel and a close after it do nothing more.
		window->cancel();
		window->close();
		QVERIFY(!window->isVisible());
		QVERIFY(!window->hasJob());
		flushDeferredDeletions();
		QVERIFY2(jobStays == nullptr, "the job was not deleted by deferred "
			"deletion");
		QVERIFY2(windowStays != nullptr, "the window deleted itself with its job");

		// Closing the window instead.
		auto other = new TestWindow("Audio to MIDI", &parent);
		auto otherJob = new FakeJob();
		other->adopt(otherJob);
		other->openOrRaise();
		QVERIFY(other->isVisible());
		QVERIFY(other->close());
		QVERIFY(!other->isVisible());
		QVERIFY(!other->hasJob());
		QCOMPARE(otherJob->pollInterval(), std::numeric_limits<int>::max());
		const QPointer<FakeJob> otherJobStays(otherJob);
		QVERIFY2(otherJobStays != nullptr, "closing must not delete the job");
		otherJob->reportProgress(30);
		QCOMPARE(other->percentText(), QString("0%"));
		other->close();
		other->cancel();
		QVERIFY(!other->isVisible());
		QVERIFY(!other->hasJob());
		flushDeferredDeletions();
		QVERIFY2(otherJobStays == nullptr, "the job was not deleted by deferred "
			"deletion");

		// A finished job: the result value is the job's business, this window is
		// through with it either way.
		auto third = new TestWindow("Audio to MIDI", &parent);
		auto thirdJob = new FakeJob();
		third->adopt(thirdJob);
		third->openOrRaise();
		thirdJob->reportProgress(60);
		thirdJob->reportFinished(0);
		QVERIFY(!third->isVisible());
		QVERIFY(!third->hasJob());
		QCOMPARE(thirdJob->pollInterval(), std::numeric_limits<int>::max());
		QCOMPARE(third->percentText(), QString("60%"));
		const QPointer<FakeJob> thirdJobStays(thirdJob);
		flushDeferredDeletions();
		QVERIFY2(thirdJobStays == nullptr, "the job was not deleted by deferred "
			"deletion");
		QVERIFY(third->parentWidget() == &parent);

		// The virtual dispatch: a window chaining steps overrides the slot, so
		// the base's let-go and hide must not run - the job stays the window's,
		// keeps reporting, and Cancel ends it the usual way.
		auto chaining = new ChainingWindow("Split and transcribe", &parent);
		auto chainJob = new FakeJob();
		chaining->adopt(chainJob);
		chaining->setStepText("step 1 of 2: splitting stems");
		chaining->openOrRaise();
		chainJob->reportProgress(40);
		chainJob->reportFinished(4); // the first step is over
		QCOMPARE(chaining->finishedSeen(), 1);
		QCOMPARE(chaining->stepText(), QString("step over (4), next one"));
		QVERIFY2(chaining->isVisible(), "a chaining window hid on a finished "
			"step");
		QVERIFY2(chaining->hasJob(), "a chaining window gave its job up on a "
			"finished step");
		QCOMPARE(chainJob->pollInterval(), 500);
		// The other two connects still work, and the job is still reporting.
		chainJob->reportProgress(75);
		QCOMPARE(chaining->percentText(), QString("75%"));
		chainJob->reportFailure("sidecar went away");
		QCOMPARE(chaining->errorText(), QString("sidecar went away"));
		QVERIFY(chaining->isVisible());
		// Cancel then ends it the usual way.
		chaining->cancel();
		QVERIFY(!chaining->isVisible());
		QVERIFY(!chaining->hasJob());
		QCOMPARE(chainJob->pollInterval(), std::numeric_limits<int>::max());
		const QPointer<FakeJob> chainJobStays(chainJob);
		flushDeferredDeletions();
		QVERIFY2(chainJobStays == nullptr, "the job was not deleted by deferred "
			"deletion");
		qDebug().noquote() << QStringLiteral("Cancel, close and finished each "
			"let go of the job (pollInterval() %1) and hid a window that stayed "
			"alive with its 3 lines; a chaining window stayed visible with its "
			"job at \"%2\"")
			.arg(std::numeric_limits<int>::max()).arg(chaining->percentText());
		delete window;
		delete other;
		delete third;
		delete chaining;
	}

	// The port rule of this machine: LMMS_AI_SIDECAR_PORT is read again on every
	// call and never kept, and only ever read. Blanks around the value are
	// ignored, a sign or leading zeroes of its own are part of the number, and
	// only a whole number in 1..65535 is a port - on a refusal *out is left
	// exactly as it was, and a null out is legal while the answer is still given.
	void the_sidecar_port_rule_is_read_again_on_every_call()
	{
		qunsetenv("LMMS_AI_SIDECAR_PORT");

		struct Case
		{
			const char* value;
			bool isPort;
			int port;
		};
		const QList<Case> cases = {
			{"4711", true, 4711},
			{"1", true, 1},
			{"65535", true, 65535},
			{"  40  ", true, 40},
			{"\t4711\n", true, 4711},
			{"+4711", true, 4711},
			{"04711", true, 4711},
			{"", false, 0},
			{"   ", false, 0},
			{"abc", false, 0},
			{"0", false, 0},
			{"-1", false, 0},
			{"1.5", false, 0},
			{"47111x", false, 0}, // trailing garbage does not parse at all
			{"65536", false, 0},
			{"+0", false, 0},
			{"+65536", false, 0},
			{"0x1234", false, 0},
			{"99999999999", false, 0},
			{"99999999999999999999", false, 0},
			{"4 7 1 1", false, 0},
			{"--4711", false, 0},
			{"port=4711", false, 0},
		};
		int accepted = 0;
		for (const Case& testCase : cases)
		{
			qputenv("LMMS_AI_SIDECAR_PORT", QByteArray(testCase.value));
			int port = 4242; // a refusal leaves exactly this alone
			const bool isPort = lmms::aiSidecarPort(&port);
			QVERIFY2(isPort == testCase.isPort,
				qPrintable(QStringLiteral("\"%1\": answered %2, expected %3")
					.arg(testCase.value).arg(isPort).arg(testCase.isPort)));
			const int expectedPort = testCase.isPort ? testCase.port : 4242;
			QVERIFY2(port == expectedPort,
				qPrintable(QStringLiteral("\"%1\": *out became %2, expected %3")
					.arg(testCase.value).arg(port).arg(expectedPort)));
			accepted += testCase.isPort ? 1 : 0;
			// A null out is legal and the answer is still the same.
			const bool nullAnswer = lmms::aiSidecarPort(nullptr);
			QVERIFY2(nullAnswer == testCase.isPort,
				qPrintable(QStringLiteral("\"%1\": a null out answered %2")
					.arg(testCase.value).arg(nullAnswer)));
		}
		QCOMPARE(accepted, 7);

		// Unset is no port, and the variable is read again on every call - never
		// kept from an earlier one, and a window built without one can still get
		// a port later on.
		qunsetenv("LMMS_AI_SIDECAR_PORT");
		int port = 4242;
		QVERIFY(!lmms::aiSidecarPort(&port));
		QCOMPARE(port, 4242);
		QVERIFY(!lmms::aiSidecarPort(nullptr));

		qputenv("LMMS_AI_SIDECAR_PORT", "4711");
		QVERIFY(lmms::aiSidecarPort(&port));
		QCOMPARE(port, 4711);
		qputenv("LMMS_AI_SIDECAR_PORT", "18234");
		QVERIFY(lmms::aiSidecarPort(&port));
		QCOMPARE(port, 18234);
		qputenv("LMMS_AI_SIDECAR_PORT", "0");
		QVERIFY(!lmms::aiSidecarPort(&port));
		QCOMPARE(port, 18234); // the last answer is not zeroed away
		qputenv("LMMS_AI_SIDECAR_PORT", "\n 65535 \t");
		QVERIFY(lmms::aiSidecarPort(&port));
		QCOMPARE(port, 65535);
		qunsetenv("LMMS_AI_SIDECAR_PORT");
		QVERIFY(!lmms::aiSidecarPort(&port));
		QCOMPARE(port, 65535);

		// Nothing here writes the environment: reading it twice gives the very
		// same answer.
		qputenv("LMMS_AI_SIDECAR_PORT", "  +4711  ");
		QVERIFY(lmms::aiSidecarPort(&port));
		QCOMPARE(port, 4711);
		QVERIFY(lmms::aiSidecarPort(&port));
		QCOMPARE(port, 4711);
		QCOMPARE(QString::fromUtf8(qgetenv("LMMS_AI_SIDECAR_PORT")),
			QString("  +4711  "));
		qunsetenv("LMMS_AI_SIDECAR_PORT");
		qDebug().noquote() << QStringLiteral("%1 of %2 values name a port; the "
			"variable is read on every call and a refusal leaves *out at %3")
			.arg(accepted).arg(cases.size()).arg(port);
	}

	// The menu item: exactly one item, enabled exactly as it was given, adding it
	// starts nothing. A trigger builds its one window and shows it; every later
	// trigger raises that same window, and never two windows exist for one item -
	// until the user destroys it for good, and then the factory runs again. An
	// item gated off is still that one item and still disabled, opens nothing on
	// its own, and a programmatic trigger() on it still builds and shows its one
	// window, because gating what gets built is the factory's job. A null menu is
	// left alone and answers nullptr, and a factory returning null opens nothing.
	void the_menu_item_opens_the_window_once_and_raises_it_afterwards()
	{
		using lmms::gui::SidecarProgressWindow;

		QWidget parent;
		QMenu menu;
		QPointer<SidecarProgressWindow> window;
		int created = 0;
		auto factory = [&created, &parent]() -> SidecarProgressWindow*
			{
				++created;
				return new TestWindow("Split stems", &parent);
			};

		QAction* item = SidecarProgressWindow::addMenuAction(&menu,
			"Split stems", true, window, factory);
		Q_CHECK_PTR(item);
		QCOMPARE(int(menu.actions().size()), 1); // one item, whatever else happens
		QVERIFY2(menu.actions().first() == item, "the item is not the one added");
		QCOMPARE(item->text(), QString("Split stems"));
		QCOMPARE(item->isEnabled(), true);
		// Adding the item added nothing else and started nothing.
		QCOMPARE(created, 0);
		QVERIFY(window == nullptr);
		QCOMPARE(int(parent.findChildren<SidecarProgressWindow*>().count()), 0);

		// The first trigger builds and shows the one window.
		item->trigger();
		QCOMPARE(created, 1);
		QVERIFY(window != nullptr);
		QVERIFY(window->isVisible());
		QCOMPARE(int(parent.findChildren<SidecarProgressWindow*>().count()), 1);
		SidecarProgressWindow* built = window;

		// Every later trigger raises that same window: no second window, no
		// second factory call.
		item->trigger();
		item->trigger();
		QCOMPARE(created, 1);
		QVERIFY(window == built);
		QCOMPARE(int(parent.findChildren<SidecarProgressWindow*>().count()), 1);
		QVERIFY(window->isVisible());

		// Hidden is not gone: a hidden window is raised, not replaced.
		window->hide();
		item->trigger();
		QCOMPARE(created, 1);
		QVERIFY(window == built);
		QVERIFY(window->isVisible());

		// Destroyed for good is gone: now the factory runs again, once.
		delete window.data();
		QVERIFY(window == nullptr);
		item->trigger();
		QCOMPARE(created, 2);
		QVERIFY(window != nullptr);
		QVERIFY(window != built);
		QVERIFY(window->isVisible());
		QCOMPARE(int(parent.findChildren<SidecarProgressWindow*>().count()), 1);

		// The gated-off item: still the one item of its menu, still disabled,
		// opening nothing until it is triggered - and a programmatic trigger()
		// runs anyway, because only the user is stopped by a disabled item.
		QMenu gated;
		QPointer<SidecarProgressWindow> gatedWindow;
		int gatedCreated = 0;
		auto gatedFactory = [&gatedCreated, &parent]() -> SidecarProgressWindow*
			{
				++gatedCreated;
				return new TestWindow("Audio to MIDI", &parent);
			};
		QAction* off = SidecarProgressWindow::addMenuAction(&gated,
			"Audio to MIDI", false, gatedWindow, gatedFactory);
		Q_CHECK_PTR(off);
		QCOMPARE(int(gated.actions().size()), 1);
		QCOMPARE(off->text(), QString("Audio to MIDI"));
		QCOMPARE(off->isEnabled(), false);
		QCOMPARE(gatedCreated, 0);
		QVERIFY(gatedWindow == nullptr);
		off->trigger();
		QCOMPARE(gatedCreated, 1);
		QVERIFY(gatedWindow != nullptr);
		QVERIFY(gatedWindow->isVisible());
		QCOMPARE(off->isEnabled(), false); // the gate was not re-read
		off->trigger();
		QCOMPARE(gatedCreated, 1);
		QCOMPARE(int(parent.findChildren<SidecarProgressWindow*>().count()), 2);

		// A factory that refuses opens nothing and leaves the caller's QPointer
		// alone.
		QMenu empty;
		QPointer<SidecarProgressWindow> nothing;
		int attempted = 0;
		QAction* never = SidecarProgressWindow::addMenuAction(&empty,
			"Split stems", true, nothing,
			[&attempted]() -> SidecarProgressWindow*
			{
				++attempted;
				return nullptr;
			});
		Q_CHECK_PTR(never);
		QCOMPARE(int(empty.actions().size()), 1);
		never->trigger();
		QCOMPARE(attempted, 1);
		QVERIFY(nothing == nullptr);
		QCOMPARE(int(parent.findChildren<SidecarProgressWindow*>().count()), 2);

		// A menu that is not there is left alone and answers nullptr.
		QPointer<SidecarProgressWindow> untouched;
		QVERIFY(SidecarProgressWindow::addMenuAction(nullptr, "Split stems", true,
			untouched, factory) == nullptr);
		QVERIFY(untouched == nullptr);
		QCOMPARE(created, 2);
		qDebug().noquote() << QStringLiteral("one item per call; %1 factory calls "
			"for %2 triggers on the enabled item, the gated-off one built its "
			"window while still disabled").arg(created).arg(4);

		delete window.data();
		delete gatedWindow.data();
	}

	// End to end against the fake sidecar with a real ai::TranscribeJob, through
	// the port rule of §5: the submit, a "running" snapshot whose progress lands
	// on the percent line, then the sidecar's own failure unchanged on the error
	// line - the window stays open with its job. Cancel gives the job up, stops
	// its polling and arms no further status request.
	void a_real_sidecar_job_answers_in_the_two_lines()
	{
		using namespace lmms::ai;
		using lmms::gui::SidecarProgressWindow;

		FakeSidecar fake;
		QVERIFY(fake.ok());
		fake.enqueue({202, "{\"job_id\":\"j7\"}", true, 0});
		fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"running\","
			"\"progress\":0.4}", true, 0});
		fake.enqueue({200, "{\"job_id\":\"j7\",\"state\":\"failed\","
			"\"progress\":0.4,\"error\":{\"message\":"
			"\"backend basicpitch is not installed\"}}", true, 0});

		// The port the window's own rule answers, read from the environment.
		qputenv("LMMS_AI_SIDECAR_PORT", QByteArray::number(fake.port()));
		int port = 0;
		QVERIFY(lmms::aiSidecarPort(&port));
		QCOMPARE(port, fake.port());

		auto job = new TranscribeJob(port, "/does/not/matter/holdout.wav");
		QWidget parent;
		TestWindow window("Audio to MIDI", &parent);
		window.adopt(job);
		window.setStepText("transcribing");
		window.openOrRaise();
		QVERIFY(window.hasJob());
		QCOMPARE(window.percentText(), QString("0%"));
		QCOMPARE(window.errorText(), QString());
		QCOMPARE(job->pollInterval(), 500); // the job's own, untouched here

		job->start();
		QVERIFY2(pumpUntil([&job]() { return !job->running(); }, 8000),
			"the snapshot never ended the job");

		// What the sidecar reported is in the two lines, as the user sees it.
		QCOMPARE(fake.requestCount(), 3);
		QCOMPARE(window.percentText(), QString("40%"));
		QCOMPARE(window.errorText(),
			QString("job j7 failed: backend basicpitch is not installed"));
		QVERIFY2(window.isVisible(), "a failed job hid the window");
		QVERIFY2(window.hasJob(), "a failed job was given up");
		QCOMPARE(job->pollInterval(), 500);
		// The first thing that went out is the submit of the window's own job.
		QVERIFY2(fake.request(0).contains("basicpitch")
			&& fake.request(0).contains("holdout.wav"),
			qPrintable(QString::fromUtf8(fake.request(0))));

		// Cancel: all four steps on a real job, and no further status request
		// goes out anywhere while the connection is around.
		const QPointer<TranscribeJob> jobStays(job);
		window.cancel();
		QVERIFY(!window.isVisible());
		QVERIFY(!window.hasJob());
		QCOMPARE(job->pollInterval(), std::numeric_limits<int>::max());
		QVERIFY2(jobStays != nullptr, "Cancel must not delete the job itself");
		pumpEventsFor(800);
		QCOMPARE(fake.requestCount(), 3);
		QCOMPARE(window.percentText(), QString("40%"));
		QCOMPARE(window.errorText(),
			QString("job j7 failed: backend basicpitch is not installed"));
		flushDeferredDeletions();
		QVERIFY2(jobStays == nullptr, "the job was not deleted by deferred "
			"deletion");
		qDebug().noquote() << QStringLiteral("a real job over port %1 answered "
			"\"%2\" and \"%3\" in the two lines after %4 requests; Cancel left "
			"pollInterval() at %5 and asked for nothing more")
			.arg(port).arg(window.percentText(), window.errorText())
			.arg(fake.requestCount()).arg(job->pollInterval());
	}
};

QTEST_MAIN(SidecarProgressWindowTest)

#include "SidecarProgressWindowTest.moc"
