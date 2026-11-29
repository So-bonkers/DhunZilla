/*
 * AiSidecarClient.h - Qt client for the AI sidecar's HTTP job API (submit,
 *                     status, result) and its launcher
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

#ifndef LMMS_AI_SIDECAR_CLIENT_H
#define LMMS_AI_SIDECAR_CLIENT_H

#include <memory>

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include "lmms_export.h"

class QProcess;

namespace lmms {
namespace ai {

/**
	\brief Submits a sidecar job (`POST /jobs`) and returns its job id.
	\param port Port the sidecar listens on (1..65535); it is contacted on
		127.0.0.1 only.
	\param backend Backend id the job runs on, e.g. "demucs".
	\param task Task id, e.g. "separate".
	\param params Job parameters, sent as the JSON object "params" (an empty
		object when the caller passes none).
	\param jobId On success, set to the "job_id" the sidecar answered with.
	\param error If not null and the call fails, set to exactly one
		human-readable message; left unchanged on success.
	\param timeoutMs One deadline for the whole call, measured from the moment
		the request is sent; nothing the sidecar sends restarts it.
	\return True if the sidecar answered HTTP 202 with a non-empty "job_id".

	The call blocks - processing events while it waits - so it must never be
	called from an engine or realtime thread. One call sends at most one
	request; there are no retries.
*/
LMMS_EXPORT bool submitJob(int port, const QString& backend, const QString& task,
	const QJsonObject& params, QString* jobId, QString* error = nullptr,
	int timeoutMs = 10000);

/**
	\brief Reads a job snapshot (`GET /jobs/<jobId>`) unchanged.
	\param status On success, set to the JSON object the sidecar answered with
		- every key, nested object, array and null kept as it came.
	\return True on HTTP 200 with a JSON object body; nothing is interpreted.
*/
LMMS_EXPORT bool jobStatus(int port, const QString& jobId, QJsonObject* status,
	QString* error = nullptr, int timeoutMs = 10000);

/**
	\brief Reads the result of a sidecar job out of its snapshot.
	\param result On success, set to the snapshot's "result" object.
	\return True if the snapshot has a "result" JSON object (checked first, so
		a snapshot with both a "result" object and "state": "failed" still
		yields the result). Otherwise false, with "job <jobId> failed: ..." for
		a failed job carrying an error message and "no result for job <jobId>"
		for everything else.
*/
LMMS_EXPORT bool jobResult(int port, const QString& jobId, QJsonObject* result,
	QString* error = nullptr, int timeoutMs = 10000);

/**
	\brief Starts the sidecar and finds out which port it was given.
	\param program Sidecar program, started with `arguments` followed by
		exactly "--port" and "0"; the environment is not changed.
	\param arguments Launcher arguments to run the sidecar with.
	\param port On success, set to the port the sidecar announced on standard
		output as `SIDECAR_PORT=<n>` (the first announcement that counts with a
		number in 1..65535).
	\param error If not null and the launch fails, set to exactly one message:
		"cannot start <program>" or "sidecar did not announce a port"; left
		unchanged on success.
	\param timeoutMs One deadline for the whole launch, counted from the moment
		the process is started; output does not extend it.
	\return The process on success - running or already finished - which the
		caller owns; nullptr on failure, leaving no process behind.
*/
LMMS_EXPORT std::unique_ptr<QProcess> launchSidecar(const QString& program,
	const QStringList& arguments, int* port, QString* error = nullptr,
	int timeoutMs = 10000);

} // namespace ai
} // namespace lmms

#endif // LMMS_AI_SIDECAR_CLIENT_H
