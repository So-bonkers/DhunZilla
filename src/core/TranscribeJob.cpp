/*
 * TranscribeJob.cpp - implementation of lmms::ai::TranscribeJob: submit the
 *                     sidecar's "basicpitch"/"transcribe" job, follow it from
 *                     a timer and put the notes of the MIDI file it wrote into
 *                     the open song as one note track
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
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "TranscribeJob.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QJsonValue>
#include <QPointer>

#include "AiJobRecords.h"
#include "AiSidecarClient.h"
#include "Engine.h"
#include "MidiFileReader.h"
#include "NoteImport.h"
#include "Song.h"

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

// The record of a transcription that finished and added its track: which job ran
// (the id the submit answered, which every request and message of that job also
// names - never the id the snapshot repeats), over which audio file, and which
// MIDI file it read its notes out of. "created" is the moment of the record in
// UTC: the local clock would read differently on every machine. No key of a real
// transcribe snapshot names a model or a model version, so none is read for it,
// and a transcription records no answer beyond the file itself. The other keys of
// that result object - "raw_dir", "provenance_file" - mean nothing to a record.
// Only the source path is made absolute, because the record is read back on
// another day in another working directory; the MIDI path stays exactly as the
// snapshot gave it, since that is the very file this job opened. This only builds
// the record; storing it in the open song is the caller's.
AiJobRecord transcriptionJobRecord(const QString& jobId, const QJsonObject& status,
	const QString& audioFile, const QString& midiFile)
{
	AiJobRecord record;
	record.id = jobId;
	record.kind = QStringLiteral("transcribe");
	// Only a value that is a string names a backend; a missing or foreign one
	// records nothing.
	const QJsonValue backendValue = status.value("backend");
	if (backendValue.isString())
	{
		record.backend = backendValue.toString();
	}
	record.created = QDateTime::currentDateTimeUtc()
		.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ssZ"));
	// QFileInfo resolves "." and ".." itself, so one call gives the clean
	// absolute path of what the constructor got - which is not what was sent to
	// the sidecar, and that stays as it was given.
	record.sourceFile = QFileInfo(audioFile).absoluteFilePath();
	record.outputFiles << midiFile;
	return record;
}

} // namespace

TranscribeJob::TranscribeJob(int port, const QString& audioFile, QObject* parent)
	: QObject(parent),
	  m_port(port),
	  m_audioFile(audioFile),
	  m_pollIntervalMs(defaultPollIntervalMs),
	  m_jobTimeoutMs(defaultJobTimeoutMs),
	  m_minHz(0.0),
	  m_maxHz(0.0),
	  m_hasPitchRange(false),
	  m_started(false),
	  m_running(false)
{
	m_submitTimer.setSingleShot(true);
	m_pollTimer.setSingleShot(true);
	connect(&m_submitTimer, &QTimer::timeout, this, &TranscribeJob::submit);
	connect(&m_pollTimer, &QTimer::timeout, this, &TranscribeJob::poll);
}

void TranscribeJob::setPollInterval(int milliseconds)
{
	m_pollIntervalMs = milliseconds;
}

int TranscribeJob::pollInterval() const
{
	return m_pollIntervalMs;
}

void TranscribeJob::setJobTimeout(int milliseconds)
{
	m_jobTimeoutMs = milliseconds;
}

int TranscribeJob::jobTimeout() const
{
	return m_jobTimeoutMs;
}

void TranscribeJob::setPitchRange(double minHz, double maxHz)
{
	// Stored as given and read again only when the submit builds its params, so
	// the last call before that is the one that counts - a call after start()
	// but before the deferred submit included. No clamping, no sorting, no
	// validating and nothing ever refused: the two numbers are the caller's,
	// and whether they make musical sense is the transcriber's question.
	m_minHz = minHz;
	m_maxHz = maxHz;
	m_hasPitchRange = true;
}

bool TranscribeJob::hasPitchRange() const
{
	// Only the absence of a call means "no range": 0.0, 0.0 is a range like any
	// other, and a range changes nothing of the job - it is only ever sent.
	return m_hasPitchRange;
}

void TranscribeJob::start()
{
	// One job per object: a job that is running, or already over however it
	// ended, is never started again. This is the job's own state, kept apart
	// from running(), which is false again the moment the job is over.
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

bool TranscribeJob::running() const
{
	return m_running;
}

void TranscribeJob::submit()
{
	// "audio_path" is the sidecar's parameter naming the file of a transcribe
	// job, and it carries the path exactly as the constructor got it - a
	// relative path stays relative, nothing is cleaned or resolved. The audio
	// file itself is never opened here.
	QJsonObject params;
	params.insert("audio_path", m_audioFile);
	// A pitch range the caller set goes under "opts" as exactly the two numbers
	// "min_hz" and "max_hz" it was given, and nothing else; with no call there
	// is no "opts" key at all, not an empty one, so the sidecar keeps its own
	// range. The bounds are JSON numbers, never strings, so a fraction such as
	// 0.0625 keeps its value, and they stay nested here: nothing range-shaped
	// goes into "params" itself or next to "backend", "task" and "params".
	if (m_hasPitchRange)
	{
		QJsonObject opts;
		opts.insert("min_hz", m_minHz);
		opts.insert("max_hz", m_maxHz);
		params.insert("opts", opts);
	}

	QString error;
	// The id comes back through a local: submitJob() writes it only after its
	// own wait, so writing it into a member of a job that died during that
	// wait would be a write into freed memory.
	QString jobId;
	// The client waits with a nested event loop, so the job can be destroyed
	// while this request is out - by a cancel, by the window that owns it, by
	// a deleteLater() that loop runs itself. The guard of this object says
	// whether the code below may still touch it; a job that is gone stops
	// here without a message and without a signal.
	const QPointer<TranscribeJob> self = this;
	if (!submitJob(m_port, "basicpitch", "transcribe", params, &jobId, &error))
	{
		if (self.isNull())
		{
			return; // a refused submit says nothing through a job that is gone
		}
		failWith(error);
		return;
	}
	if (self.isNull())
	{
		return; // gone: the id is not stored and no status request is armed
	}
	m_jobId = jobId;

	// Armed only now, so the first status request comes no sooner than a full
	// poll interval after the submit came back.
	m_pollTimer.start(m_pollIntervalMs);
}

void TranscribeJob::poll()
{
	// The deadline is looked at here and only here - and never again once the
	// request is out, so a late answer is still handled as usual.
	if (m_clock.hasExpired(m_jobTimeoutMs))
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
	// event loop too, and anything that ran in that window may have destroyed
	// the job. Nothing between the call and its check touches this object.
	const QPointer<TranscribeJob> self = this;
	if (!jobStatus(m_port, m_jobId, &status, &error))
	{
		if (self.isNull())
		{
			return; // a refused request says nothing through a job that is gone
		}
		failWith(error);
		return;
	}
	if (self.isNull())
	{
		return; // the whole snapshot is dropped: nothing read, added or emitted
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
		// The transcriber names its MIDI file under result.artifacts.midi;
		// the rest of that result object means nothing to this job.
		const QJsonValue artifactsValue = resultValue.toObject().value("artifacts");
		if (!artifactsValue.isObject())
		{
			failWith(QStringLiteral("no MIDI file for job %1").arg(m_jobId));
			return;
		}
		const QJsonValue midiValue = artifactsValue.toObject().value("midi");
		if (!midiValue.isString() || midiValue.toString().isEmpty())
		{
			failWith(QStringLiteral("no MIDI file for job %1").arg(m_jobId));
			return;
		}
		// The path is used exactly as the sidecar sent it, and only if it is
		// absolute. A relative one - what a sidecar started with a relative
		// --jobs-dir answers with - would be resolved against this process's
		// current directory and could read a file that has nothing to do with
		// the job, so the job names it instead of guessing where it belongs.
		const QString midiFile = midiValue.toString();
		if (!QDir::isAbsolutePath(midiFile))
		{
			failWith(QStringLiteral("artifacts.midi must be an absolute path: %1")
				.arg(midiFile));
			return;
		}

		QString readError;
		const auto notes = readMidiNotes(midiFile, &readError);
		if (!notes)
		{
			failWith(readError);
			return;
		}
		// A file without a single note is a stated outcome, not a failure: it
		// gets no track at all, and the importer is not even asked - it would
		// refuse an empty list with a message of its own.
		if (notes->empty())
		{
			finishWith(0);
			return;
		}

		// The track is named after the audio file the caller handed this job,
		// never after the MIDI file the sidecar wrote: the user asked for a
		// transcription of that file, and the job's output directory is none of
		// their business. baseName() cuts at the first dot and is empty for a
		// path with no file name of its own, and the importer refuses an empty
		// name, so such a file gets a name of its own.
		QString name = QFileInfo(m_audioFile).baseName();
		if (name.isEmpty())
		{
			name = QStringLiteral("transcription");
		}

		// The whole list in this one call, exactly as readMidiNotes() returned
		// it: the importer makes the one channel, the one track and the one clip
		// out of it, and refuses a list it cannot take without adding anything.
		QString importError;
		if (!addNoteTrack(*notes, name, Engine::getSong(), &importError))
		{
			failWith(importError);
			return;
		}
		// The record of this job goes into the open song before finished() is
		// emitted, so a slot of that signal - the progress window - already finds
		// it there next to the new track. Only the song is touched: nothing here
		// writes a file, and nothing of it reaches the project file before the
		// user's next save. A record the records refuse - a job id with a
		// character they do not allow - is only reported: the track is already in
		// the song and stays there, and the job ends as finished.
		const AiJobRecord record =
			transcriptionJobRecord(m_jobId, status, m_audioFile, midiFile);
		QString recordError;
		if (!addAiJobRecord(Engine::getSong(), record, &recordError))
		{
			qWarning("could not store the job record of transcription %s: %s",
				m_jobId.toUtf8().constData(), recordError.toUtf8().constData());
		}
		// One track, however many notes went into it.
		finishWith(1);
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

	// Re-armed only now that the answer came back, so one request at a time:
	// the request itself keeps processing events while it waits, and a timer
	// armed before it would put a second request out into that same wait.
	m_pollTimer.start(m_pollIntervalMs);
}

void TranscribeJob::finishWith(int tracks)
{
	m_submitTimer.stop();
	m_pollTimer.stop();
	m_running = false;
	emit finished(tracks);
}

void TranscribeJob::failWith(const QString& error)
{
	m_submitTimer.stop();
	m_pollTimer.stop();
	m_running = false;
	emit failed(error);
}

} // namespace ai
} // namespace lmms
