/*
 * AiSidecarClient.cpp - Qt client for the AI sidecar's HTTP job API (submit,
 *                       status, result) and its launcher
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

#include "AiSidecarClient.h"

#include <algorithm>
#include <memory>

#include <QByteArray>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QStringList>
#include <QTimer>
#include <QUrl>

namespace {

void setError(QString* error, const QString& message)
{
	if (error != nullptr)
	{
		*error = message;
	}
}

// True for the ports a sidecar could ever be listening on.
bool validPort(int port)
{
	return port >= 1 && port <= 65535;
}

// Builds the URL of a sidecar endpoint on 127.0.0.1, or reports the invalid
// port without sending anything.
bool sidecarUrl(int port, const QString& path, QUrl* url, QString* error)
{
	if (!validPort(port))
	{
		setError(error, QStringLiteral("invalid sidecar port %1").arg(port));
		return false;
	}
	*url = QUrl(QStringLiteral("http://127.0.0.1:%1%2").arg(port).arg(path));
	return true;
}

// Sends exactly one request to the sidecar and processes events until it was
// answered or `timeoutMs` milliseconds after the send passed - one deadline,
// which nothing the sidecar sends restarts. On success `*body` is the JSON
// object of the answer; on failure exactly one message goes to *error, chosen
// in this order: timeout, unreachable, unexpected HTTP status, invalid JSON.
bool requestJsonObject(const QUrl& url, const QString& path, bool post,
	const QByteArray& requestBody, int expectedStatus, int timeoutMs,
	QJsonObject* body, QString* error)
{
	QNetworkAccessManager manager;
	// The sidecar is local: never send the request through a proxy.
	manager.setProxy(QNetworkProxy::NoProxy);

	QNetworkRequest request(url);
	// A 3xx answer is an unexpected status, not something to follow.
	request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::ManualRedirectPolicy);
	if (post)
	{
		request.setHeader(QNetworkRequest::ContentTypeHeader,
			QStringLiteral("application/json"));
	}

	QNetworkReply* reply = post
		? manager.post(request, requestBody)
		: manager.get(request);

	// One deadline for the whole call, measured from the moment the request
	// was sent - and tracked with a QElapsedTimer, because a QTimer can wake
	// up a few percent early on some kernels: the wait is re-armed until the
	// deadline has really passed. Nothing the sidecar sends restarts it.
	QElapsedTimer timer;
	timer.start();

	QEventLoop loop;
	QTimer watchdog;
	watchdog.setSingleShot(true);
	QObject::connect(&watchdog, &QTimer::timeout, &loop, &QEventLoop::quit);
	QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
	while (!reply->isFinished() && !timer.hasExpired(timeoutMs))
	{
		watchdog.start(qMax(1, timeoutMs - static_cast<int>(timer.elapsed())));
		loop.exec();
	}
	watchdog.stop();

	if (!reply->isFinished())
	{
		reply->abort();
		delete reply;
		setError(error, QStringLiteral("sidecar request timed out after %1 ms")
			.arg(timeoutMs));
		return false;
	}

	const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute)
		.toInt();
	const QByteArray payload = reply->readAll();
	delete reply;

	if (status == 0)
	{
		setError(error, QStringLiteral("cannot reach %1").arg(url.toString()));
		return false;
	}
	if (status != expectedStatus)
	{
		// A rejected request answers with {"error": {code, message, ...}}.
		const QJsonDocument answer = QJsonDocument::fromJson(payload);
		if (answer.isObject())
		{
			const QJsonValue errorValue = answer.object().value("error");
			if (errorValue.isObject())
			{
				const QJsonObject errorObject = errorValue.toObject();
				const QJsonValue message = errorObject.value("message");
				if (message.isString() && !message.toString().isEmpty())
				{
					const QJsonValue code = errorObject.value("code");
					if (code.isString() && !code.toString().isEmpty())
					{
						setError(error,
							code.toString() + ": " + message.toString());
					}
					else
					{
						setError(error, message.toString());
					}
					return false;
				}
			}
		}
		setError(error,
			QStringLiteral("HTTP %1 from %2").arg(status).arg(path));
		return false;
	}

	QJsonParseError parseError;
	const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
	if (parseError.error != QJsonParseError::NoError || !document.isObject())
	{
		setError(error, QStringLiteral("invalid JSON from %1").arg(path));
		return false;
	}
	*body = document.object();
	return true;
}

// Scans the sidecar's standard output for its port announcement:
// "SIDECAR_PORT=" followed by digits, counted only once a non-digit follows
// them or - when `outputEnded` - once the output has ended. Announcements
// that do not count (a value that is not digits, a number outside 1..65535)
// are skipped and scanning continues. Returns the first port that counts or
// -1 when nothing has counted yet, and advances `*position` past everything
// it examined so a later call continues in the same buffer.
int scanAnnouncedPort(const QByteArray& output, int* position, bool outputEnded)
{
	static const QByteArray marker("SIDECAR_PORT=");

	while (true)
	{
		const int at = output.indexOf(marker, *position);
		if (at < 0)
		{
			// The tail of the output may still be a marker cut in half
			// between two reads - rescan from the earliest start it could have.
			*position = std::max(*position,
				static_cast<int>(output.size()) - static_cast<int>(marker.size()) + 1);
			return -1;
		}

		const int valueStart = at + static_cast<int>(marker.size());
		int valueEnd = valueStart;
		while (valueEnd < static_cast<int>(output.size())
			&& output.at(valueEnd) >= '0' && output.at(valueEnd) <= '9')
		{
			++valueEnd;
		}

		if (valueEnd == static_cast<int>(output.size()) && !outputEnded)
		{
			// Digits still open while the process keeps writing: this is not a
			// number yet - the next read continues it and the digits join up.
			*position = at;
			return -1;
		}

		if (valueEnd > valueStart)
		{
			bool ok = false;
			const uint value =
				output.mid(valueStart, valueEnd - valueStart).toUInt(&ok);
			if (ok && value >= 1 && value <= 65535)
			{
				return static_cast<int>(value);
			}
		}
		*position = valueEnd;
	}
}

} // namespace

namespace lmms {
namespace ai {

bool submitJob(int port, const QString& backend, const QString& task,
	const QJsonObject& params, QString* jobId, QString* error, int timeoutMs)
{
	const QString path = QStringLiteral("/jobs");
	QUrl url;
	if (!sidecarUrl(port, path, &url, error))
	{
		return false;
	}

	QJsonObject payload;
	payload.insert("backend", backend);
	payload.insert("task", task);
	payload.insert("params", params);

	QJsonObject answer;
	if (!requestJsonObject(url, path, true,
		QJsonDocument(payload).toJson(QJsonDocument::Compact),
		202, timeoutMs, &answer, error))
	{
		return false;
	}

	const QJsonValue id = answer.value("job_id");
	if (!id.isString() || id.toString().isEmpty())
	{
		setError(error, QStringLiteral("missing job_id in /jobs"));
		return false;
	}
	*jobId = id.toString();
	return true;
}

bool jobStatus(int port, const QString& jobId, QJsonObject* status,
	QString* error, int timeoutMs)
{
	const QString path = QStringLiteral("/jobs/") + jobId;
	QUrl url;
	if (!sidecarUrl(port, path, &url, error))
	{
		return false;
	}
	return requestJsonObject(url, path, false, QByteArray(), 200, timeoutMs,
		status, error);
}

bool jobResult(int port, const QString& jobId, QJsonObject* result,
	QString* error, int timeoutMs)
{
	const QString path = QStringLiteral("/jobs/") + jobId;
	QUrl url;
	if (!sidecarUrl(port, path, &url, error))
	{
		return false;
	}

	QJsonObject snapshot;
	if (!requestJsonObject(url, path, false, QByteArray(), 200, timeoutMs,
		&snapshot, error))
	{
		return false;
	}

	const QJsonValue resultValue = snapshot.value("result");
	if (resultValue.isObject())
	{
		*result = resultValue.toObject();
		return true;
	}

	const QJsonValue errorValue = snapshot.value("error");
	if (snapshot.value("state").toString() == QLatin1String("failed")
		&& errorValue.isObject()
		&& errorValue.toObject().value("message").isString())
	{
		setError(error, QStringLiteral("job %1 failed: %2")
			.arg(jobId, errorValue.toObject().value("message").toString()));
		return false;
	}

	setError(error, QStringLiteral("no result for job %1").arg(jobId));
	return false;
}

std::unique_ptr<QProcess> launchSidecar(const QString& program,
	const QStringList& arguments, int* port, QString* error, int timeoutMs)
{
	auto process = std::make_unique<QProcess>();

	// The sidecar always gets a port the OS picks; which one it got is read
	// back from its standard output below.
	QStringList argumentsWithPort = arguments;
	argumentsWithPort << QStringLiteral("--port") << QStringLiteral("0");
	process->start(program, argumentsWithPort);

	if (!process->waitForStarted(timeoutMs))
	{
		setError(error, QStringLiteral("cannot start %1").arg(program));
		return nullptr;
	}

	// Leave no process behind: whatever was started is killed and waited for.
	auto stopProcess = [&process]()
	{
		if (process->state() != QProcess::NotRunning)
		{
			process->kill();
			process->waitForFinished(5000);
		}
	};

	auto failed = [&stopProcess, &error](const QString& message)
		-> std::unique_ptr<QProcess>
	{
		stopProcess();
		setError(error, message);
		return nullptr;
	};

	// One deadline for the whole launch; output does not extend it.
	QElapsedTimer deadline;
	deadline.start();

	QByteArray output;
	int position = 0;

	while (true)
	{
		const qint64 remaining = static_cast<qint64>(timeoutMs) - deadline.elapsed();
		if (remaining <= 0)
		{
			return failed(QStringLiteral("sidecar did not announce a port"));
		}

		const bool ready = process->waitForReadyRead(static_cast<int>(remaining));
		output += process->readAllStandardOutput();

		bool stopped = process->state() == QProcess::NotRunning;
		if (!ready && !stopped)
		{
			// The read ended without new data: the process stopped (its exit
			// notification may still be on its way) or the deadline passed -
			// a short wait tells the two apart.
			stopped = process->waitForFinished(100);
		}
		if (stopped)
		{
			// The output has ended - take whatever is still buffered.
			output += process->readAllStandardOutput();
		}

		const int announced = scanAnnouncedPort(output, &position, stopped);
		if (announced != -1)
		{
			*port = announced;
			return process;
		}
		if (stopped)
		{
			// The process is gone already - nothing to kill.
			setError(error, QStringLiteral("sidecar did not announce a port"));
			return nullptr;
		}
		if (deadline.hasExpired(timeoutMs))
		{
			return failed(QStringLiteral("sidecar did not announce a port"));
		}
	}
}

} // namespace ai
} // namespace lmms
