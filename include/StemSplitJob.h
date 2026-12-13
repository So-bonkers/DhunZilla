/*
 * StemSplitJob.h - one stem-splitting sidecar job ("demucs"/"separate") driven
 *                  from a timer, so the calling thread - typically the GUI
 *                  thread - stays free while the sidecar works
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

#ifndef LMMS_STEM_SPLIT_JOB_H
#define LMMS_STEM_SPLIT_JOB_H

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>

#include "StemBundle.h"
#include "lmms_export.h"

namespace lmms {
namespace ai {

/**
	\brief Runs one stem-splitting job of an already running sidecar and puts
		the stems it produced into the open song.
	\param port Port the sidecar listens on (1..65535); it is contacted on
		127.0.0.1 only. This class never starts or stops a sidecar - the
		caller owns it and hands its port over.
	\param audioFile The file to split, sent as the job's only parameter
		"audio_path" exactly as given: a relative path stays relative.
	\param parent Usual QObject parent.

	`start()` submits `{"backend": "demucs", "task": "separate", "params":
	{"audio_path": <audioFile>}}`, then asks for the job snapshot once per
	pollInterval() until the job reports a terminal state: on "done" the stem
	bundle named by the result's "stems_file" goes through loadStemBundle() and
	addStemTracks() into Engine::getSong(), any other terminal state ends the
	job with the sidecar's own message. A "stems_file" that is not an absolute
	path ends the job naming it, because a sidecar run with a relative
	"--jobs-dir" answers with relative paths and this class does not guess
	which directory they are relative to. One job sends at most one request at
	a time and ends with exactly one of finished() and failed().

	Everything runs on the thread that owns the object, and adding the tracks
	needs an initialized engine (like addStemTracks), so a job must never be
	used from an engine or realtime thread. The only place anything blocks is
	inside the sidecar client, which keeps processing events while a request
	is out; the job itself just arms timers. Nothing here opens, reads or
	writes `audioFile`, and everything already in the song stays as it was.

	A split that finished stores one <job> record of itself in the open song
	before finished() is emitted: kind "stem-split", the job id the submit
	answered, the done snapshot's backend, the file that was split and the stem
	files that were added. A job that ends with failed() stores nothing at all,
	and a record the project refuses is only reported with a warning - the
	stems and the finished() signal are unaffected. None of it is written to
	disk here: the record reaches the project file with the user's next save.
*/
class LMMS_EXPORT StemSplitJob : public QObject
{
	Q_OBJECT
public:
	StemSplitJob(int port, const QString& audioFile, QObject* parent = nullptr);

	//! Between two status requests at least this long passes; a value set
	//! while the job runs counts from the next re-arm. Default 500 ms.
	void setPollInterval(int milliseconds);
	int pollInterval() const;

	//! How long the job may take, counted from start(); the deadline is
	//! checked before every status request. Default 300000 ms.
	void setJobTimeout(int milliseconds);
	int jobTimeout() const;

	//! Submits the job and keeps polling until it ends. A job that was
	//! already started - running or over - is not started a second time.
	void start();
	bool running() const;

	//! The stems of the bundle the done snapshot named, as loadStemBundle()
	//! returned them (sorted by name, absolute files). Set after the stem tracks
	//! were added and before finished() is emitted; empty before the job is done
	//! and after a failure.
	const std::vector<StemBundleEntry>& stems() const;

signals:
	//! A non-terminal snapshot carried a numeric progress.
	void progress(int percent);
	//! The stems arrived: the number of tracks added to the song.
	void finished(int tracks);
	//! The job ended without adding anything, with one message.
	void failed(const QString& error);

private:
	void submit();
	void poll();
	void succeedWith(int tracks);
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
	std::vector<StemBundleEntry> m_stems;
};

} // namespace ai
} // namespace lmms

#endif // LMMS_STEM_SPLIT_JOB_H
