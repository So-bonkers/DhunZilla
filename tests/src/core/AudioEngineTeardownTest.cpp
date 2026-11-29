/*
 * AudioEngineTeardownTest.cpp - unit tests for AudioEngineWorkerThread::quit()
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
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include <QtTest>

#include "AudioEngineWorkerThread.h"

// Headless teardown of the audio engine worker threads. No engine is started on
// purpose: while an audio device runs, every rendered period calls
// AudioEngineWorkerThread::startAndWaitForJobs(), which wakes every worker a few
// times per period - a quit() that never wakes anybody would still look correct.
// A worker only needs the static job queue and the static wait condition, so the
// threads are created without a parent engine (the constructor uses that pointer
// only as the QObject parent).
class AudioEngineTeardownTest : public QObject
{
	Q_OBJECT
private slots:
	// A worker that sits in the wait-for-jobs loop must be woken by quit(), so
	// that the engine can join it before destroying it.
	void testQuitWakesWaitingWorker()
	{
		using namespace lmms;

		auto worker = new AudioEngineWorkerThread(nullptr);
		worker->start();
		QVERIFY(worker->isRunning());
		QTest::qWait(200);

		worker->quit();
		QVERIFY(worker->wait(2000));
		QVERIFY(!worker->isRunning());
		delete worker;
	}

	// All workers of the engine have to be woken by their quit(), otherwise the
	// destructor of a still running QThread aborts the process at teardown.
	void testQuitWakesAllWorkers()
	{
		using namespace lmms;

		QList<AudioEngineWorkerThread*> workers;
		for (int i = 0; i < 6; ++i)
		{
			auto worker = new AudioEngineWorkerThread(nullptr);
			worker->start();
			workers << worker;
		}
		for (const auto worker : workers)
		{
			QVERIFY(worker->isRunning());
		}
		QTest::qWait(200);

		// ~AudioEngine() quits the workers in order, the join order does not
		// matter - quit them back to front here
		for (int i = workers.size() - 1; i >= 0; --i)
		{
			workers[i]->quit();
		}
		for (int i = workers.size() - 1; i >= 0; --i)
		{
			// a worker that did not join is deliberately left running: deleting
			// a running QThread aborts the binary and hides this assertion
			QVERIFY(workers[i]->wait(2000));
			QVERIFY(!workers[i]->isRunning());
			delete workers[i];
		}
	}

	// A worker that was quit before it was ever started must leave run() without
	// waiting for jobs.
	void testQuitBeforeStart()
	{
		using namespace lmms;

		auto worker = new AudioEngineWorkerThread(nullptr);
		worker->quit();
		worker->start();
		QTest::qWait(200);

		QVERIFY(worker->wait(2000));
		QVERIFY(!worker->isRunning());
		delete worker;
	}
};

QTEST_GUILESS_MAIN(AudioEngineTeardownTest)

#include "AudioEngineTeardownTest.moc"
