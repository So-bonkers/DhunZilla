/*
 * TranscribeJob.h - one audio-to-MIDI transcription sidecar job
 *                   ("basicpitch"/"transcribe") driven from a timer, so the
 *                   calling thread - typically the GUI thread - stays free
 *                   while the sidecar works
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

#ifndef LMMS_TRANSCRIBE_JOB_H
#define LMMS_TRANSCRIBE_JOB_H

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>

#include "lmms_export.h"

namespace lmms {
namespace ai {

/**
	\brief Runs one transcription job of an already running sidecar and reports
		the notes of the MIDI file it produced.
	\param port Port the sidecar listens on (1..65535); it is contacted on
		127.0.0.1 only. This class never starts or stops a sidecar - the
		caller owns it and hands its port over.
	\param audioFile The file to transcribe, sent as the job's only parameter
		"audio_path" exactly as given: a relative path stays relative.
	\param parent Usual QObject parent.

	`start()` submits `{"backend": "basicpitch", "task": "transcribe",
	"params": {"audio_path": <audioFile>}}`, then asks for the job snapshot
	once per pollInterval() until the job reports a terminal state. On "done"
	the MIDI file is the "midi" key inside the result's "artifacts" object and
	goes through readMidiNotes(), whose note count is what finished() reports;
	any other terminal state ends the job with the sidecar's own message. A
	"midi" that is not an absolute path ends the job naming it, because a
	sidecar run with a relative "--jobs-dir" answers with relative paths and
	this class does not guess which directory they are relative to. One job
	sends at most one request at a time and ends with exactly one of
	finished() and failed().

	This package only follows the job and reports: nothing is added to the
	song, no track, no clip and no mixer channel, and everything already in
	the song stays exactly as it was. Everything runs on the thread that owns
	the object, so a job must never be used from an engine or realtime thread.
	The only place anything blocks is inside the sidecar client, which keeps
	processing events while a request is out; the job itself just arms timers.
	Nothing here opens, reads or writes `audioFile`.
*/
class LMMS_EXPORT TranscribeJob : public QObject
{
	Q_OBJECT
public:
	TranscribeJob(int port, const QString& audioFile, QObject* parent = nullptr);

	//! Between two status requests at least this long passes; a value set
	//! while the job runs counts from the next re-arm. Default 500 ms.
	void setPollInterval(int milliseconds);
	int pollInterval() const;

	//! How long the job may take, counted from start(); the deadline is
	//! checked before every status request. Default 300000 ms.
	void setJobTimeout(int milliseconds);
	int jobTimeout() const;

	//! Defers the submit of the job and keeps polling until it ends. A job
	//! that was already started - running or over - is not started again.
	void start();
	bool running() const;

signals:
	//! A non-terminal snapshot carried a numeric progress.
	void progress(int percent);
	//! The transcription arrived: the number of notes of its MIDI file.
	void finished(int notes);
	//! The job ended without a note count, with one message.
	void failed(const QString& error);

private:
	void submit();
	void poll();
	void finishWith(int notes);
	void failWith(const QString& error);

	int m_port;
	QString m_audioFile;
	int m_pollIntervalMs;
	int m_jobTimeoutMs;

	bool m_started;
	bool m_running;

	QTimer m_submitTimer;
	QTimer m_pollTimer;
	QElapsedTimer m_clock;
	QString m_jobId;
};

} // namespace ai
} // namespace lmms

#endif // LMMS_TRANSCRIBE_JOB_H
