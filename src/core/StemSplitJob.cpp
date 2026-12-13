/*
 * StemSplitJob.cpp - implementation of lmms::ai::StemSplitJob: submit the
 *                    sidecar's "demucs"/"separate" job, follow it from a
 *                    timer and put the stems it produced into the open song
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

#include "StemSplitJob.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QJsonValue>
#include <QPointer>

#include "AiJobRecords.h"
#include "AiSidecarClient.h"
#include "Engine.h"
#include "Song.h"
#include "StemBundle.h"
#include "StemImport.h"

namespace lmms {
namespace ai {

namespace {

constexpr int defaultPollIntervalMs = 500;
constexpr int defaultJobTimeoutMs = 300000;

// The percent of a snapshot's "progress": that number times 100, truncated
// toward zero, then clamped into 0..100. The bounds are applied before the
// cast, so an absurd value cannot leave the double's range.
int percentOf(double progress)
{
	if (progress >= 1.0)
	{
		return 100;
	}
	if (progress <= 0.0)
	{
		return 0;
	}
	return static_cast<int>(progress * 100.0);
}

// The record of a split that finished: which job ran (the id the submit answered,
// which every request and message of that job also names), over which file, and
// which stem files it produced, in the order the bundle listed them - stem name
// order, not path order. "created" is the moment of the record in UTC: the local
// clock would read differently on every machine. No key of a real done snapshot
// names a model or a model version, so none is read for it, and a split records no
// answer beyond the files themselves. This only builds the record; storing it in the
// open song is the caller's, and a record the records refuse - a job id with a
// character they do not allow - is only reported there: the stems are already in the
// song and stay there, and the job ends as finished.
AiJobRecord splitJobRecord(const QString& jobId, const QJsonObject& status,
	const QString& audioFile, const StemBundle& bundle)
{
	AiJobRecord record;
	record.id = jobId;
	record.kind = QStringLiteral("stem-split");
	// Only a value that is a string names a backend; a missing or foreign one
	// records nothing.
	const QJsonValue backendValue = status.value("backend");
	if (backendValue.isString())
	{
		record.backend = backendValue.toString();
	}
	record.created = QDateTime::currentDateTimeUtc()
		.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ssZ"));
	// The path the constructor got, made absolute: QFileInfo resolves "." and
	// ".." itself, so one call gives the clean path.
	record.sourceFile = QFileInfo(audioFile).absoluteFilePath();
	for (const StemBundleEntry& stem : bundle.stems)
	{
		// already absolute, already in name order - not re-sorted
		record.outputFiles << stem.filePath;
	}
	return record;
}

} // namespace

StemSplitJob::StemSplitJob(int port, const QString& audioFile, QObject* parent)
	: QObject(parent),
	  m_port(port),
	  m_audioFile(audioFile),
	  m_pollIntervalMs(defaultPollIntervalMs),
	  m_jobTimeoutMs(defaultJobTimeoutMs),
	  m_started(false),
	  m_running(false)
{
	m_submitTimer.setSingleShot(true);
	m_pollTimer.setSingleShot(true);
	connect(&m_submitTimer, &QTimer::timeout, this, &StemSplitJob::submit);
	connect(&m_pollTimer, &QTimer::timeout, this, &StemSplitJob::poll);
}

void StemSplitJob::setPollInterval(int milliseconds)
{
	m_pollIntervalMs = milliseconds;
}

int StemSplitJob::pollInterval() const
{
	return m_pollIntervalMs;
}

void StemSplitJob::setJobTimeout(int milliseconds)
{
	m_jobTimeoutMs = milliseconds;
}

int StemSplitJob::jobTimeout() const
{
	return m_jobTimeoutMs;
}

void StemSplitJob::start()
{
	// One job per object: a job that is running, or already over however it
	// ended, is never started again.
	if (m_started)
	{
		return;
	}
	m_started = true;
	m_running = true;

	// The job's own clock runs from here, not from the submit. Nothing has
	// been sent yet and nothing is blocked for: the submit goes out when the
	// event loop gets to this timer.
	m_clock.start();
	m_submitTimer.start(0);
}

bool StemSplitJob::running() const
{
	return m_running;
}

const std::vector<StemBundleEntry>& StemSplitJob::stems() const
{
	return m_stems;
}

void StemSplitJob::submit()
{
	// "audio_path" is the sidecar's one parameter for a separate job, and it
	// carries the path exactly as the constructor got it - a relative path
	// stays relative, nothing is cleaned or resolved.
	QJsonObject params;
	params.insert("audio_path", m_audioFile);

	// The client waits with a nested event loop, so the job can be destroyed
	// while this request is out - by a cancel, by the window that owns it, by
	// a deleteLater() that loop runs itself. The guard of this object says
	// whether the code below may still touch it; a job that is gone stops
	// here without a message and without a signal.
	const QPointer<StemSplitJob> self = this;

	QString error;
	// The id comes back through a local: submitJob() writes it only after its
	// own wait, so writing into a member of a job that died during the wait
	// would be a write into freed memory.
	QString jobId;
	if (!submitJob(m_port, "demucs", "separate", params, &jobId, &error))
	{
		if (self.isNull())
		{
			return;
		}
		failWith(error);
		return;
	}
	if (self.isNull())
	{
		return;
	}
	m_jobId = jobId;
	m_pollTimer.start(m_pollIntervalMs);
}

void StemSplitJob::poll()
{
	// The deadline is looked at here and only here - and never again once the
	// request is out, so a late answer is still handled as usual.
	if (m_clock.elapsed() >= m_jobTimeoutMs)
	{
		failWith(QStringLiteral("sidecar job timed out after %1 ms")
			.arg(m_jobTimeoutMs));
		return;
	}

	// One status request, and its answer is the snapshot itself - asking the
	// sidecar for the same snapshot a second time would only double the
	// requests.
	QJsonObject status;
	QString error;
	// Same guard as in submit(): this request is answered through a nested
	// event loop, and anything that ran in that window may have destroyed the
	// job. Nothing between the call and its check touches this object.
	const QPointer<StemSplitJob> self = this;
	if (!jobStatus(m_port, m_jobId, &status, &error))
	{
		if (self.isNull())
		{
			return;
		}
		failWith(error);
		return;
	}
	if (self.isNull())
	{
		return; // the whole snapshot is dropped: nothing is added, nothing is emitted
	}

	// The "state" string decides, not the presence of a result.
	const QString state = status.value("state").toString();
	if (state == QLatin1String("done"))
	{
		const QJsonValue resultValue = status.value("result");
		if (!resultValue.isObject())
		{
			failWith(QStringLiteral("no result for job %1").arg(m_jobId));
			return;
		}
		const QJsonValue stemsValue = resultValue.toObject().value("stems_file");
		if (!stemsValue.isString() || stemsValue.toString().isEmpty())
		{
			failWith(QStringLiteral("no stems.json for job %1").arg(m_jobId));
			return;
		}
		// The path is used exactly as the sidecar sent it, and only if it is
		// absolute. A relative one - what a sidecar started with a relative
		// --jobs-dir answers with - would be resolved against this process's
		// current directory and could load a bundle that has nothing to do with
		// the job, so the job names it instead of guessing where it belongs.
		const QString stemsFile = stemsValue.toString();
		if (!QDir::isAbsolutePath(stemsFile))
		{
			failWith(QStringLiteral("stems_file must be an absolute path: %1")
				.arg(stemsFile));
			return;
		}

		QString loadError;
		const auto bundle = loadStemBundle(stemsFile, &loadError);
		if (!bundle)
		{
			failWith(loadError);
			return;
		}
		const int added = addStemTracks(*bundle, Engine::getSong());
		m_stems = bundle->stems;
		// The record of this job goes into the open song before finished() is
		// emitted, so a slot of that signal already finds it there. Only the song
		// is touched: nothing here writes a file, and nothing of it reaches the
		// project file before the user's next save. A record the records refuse is
		// only reported - the stems stay in the song and the job ends as finished.
		const AiJobRecord record = splitJobRecord(m_jobId, status, m_audioFile, *bundle);
		QString recordError;
		if (!addAiJobRecord(Engine::getSong(), record, &recordError))
		{
			qWarning("could not store the job record of stem split %s: %s",
				m_jobId.toUtf8().constData(), recordError.toUtf8().constData());
		}
		succeedWith(added);
		return;
	}

	if (state == QLatin1String("failed"))
	{
		const QJsonValue errorValue = status.value("error");
		const QJsonObject errorObject = errorValue.toObject();
		if (errorValue.isObject() && errorObject.value("message").isString())
		{
			failWith(QStringLiteral("job %1 failed: %2")
				.arg(m_jobId, errorObject.value("message").toString()));
		}
		else
		{
			failWith(QStringLiteral("job %1 failed").arg(m_jobId));
		}
		return;
	}

	if (state == QLatin1String("cancelled"))
	{
		failWith(QStringLiteral("job %1 cancelled").arg(m_jobId));
		return;
	}

	// queued, running, cancelling, an unknown state or no state at all: still
	// going.
	const QJsonValue progressValue = status.value("progress");
	if (progressValue.isDouble())
	{
		emit progress(percentOf(progressValue.toDouble()));
		// A slot of that very signal may have destroyed the job: nothing of it
		// may be touched, and no further poll is armed, once it is gone.
		if (self.isNull())
		{
			return;
		}
	}

	// Re-armed only now that the answer came back, so one request at a time.
	m_pollTimer.start(m_pollIntervalMs);
}

void StemSplitJob::succeedWith(int tracks)
{
	m_submitTimer.stop();
	m_pollTimer.stop();
	m_running = false;
	emit finished(tracks);
}

void StemSplitJob::failWith(const QString& error)
{
	m_submitTimer.stop();
	m_pollTimer.stop();
	m_running = false;
	emit failed(error);
}

} // namespace ai
} // namespace lmms
