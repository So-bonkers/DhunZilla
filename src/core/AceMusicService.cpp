/*
 * AceMusicService.cpp - start, reuse and stop the local ACE Music service
 *                       without blocking the caller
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

#include "AceMusicService.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

#include "ConfigManager.h"

#ifndef LMMS_BUILD_WIN32
#include <cerrno>
#include <csignal>
#include <sys/types.h>
#endif

namespace lmms {

namespace {

constexpr int IdentityDeadlineMs = 2000;
constexpr int InfoDeadlineMs = 2000;
constexpr int PollIntervalMs = 2000;
constexpr int ShutdownCheckMs = 250;
constexpr qint64 RequiredMemoryKb = 8388608; // 8 GiB
constexpr int LogLines = 20;

//! `variable` of the environment when set and not empty, else the `key` of the
//! acemusic section of the configuration (empty when there is none).
QString fromEnvironmentOrConfig(const char* variable, const char* key)
{
	const QString value = qEnvironmentVariable(variable);
	if (!value.isEmpty())
	{
		return value;
	}
	return key != nullptr
		? ConfigManager::inst()->value(QStringLiteral("acemusic"),
			QString::fromLatin1(key))
		: QString();
}

//! A positive integer of the environment, else `fallback`.
int positiveFromEnvironment(const char* variable, int fallback)
{
	bool ok = false;
	const int value = qEnvironmentVariable(variable).toInt(&ok);
	return ok && value > 0 ? value : fallback;
}

bool parseObject(const QByteArray& payload, QJsonObject* object)
{
	const QJsonDocument document = QJsonDocument::fromJson(payload);
	if (!document.isObject())
	{
		return false;
	}
	*object = document.object();
	return true;
}

//! Whether process `pid` still runs. A zombie - a process that ended but has
//! not been waited for, which lmms as a child subreaper keeps around - does
//! not run.
bool processRunning(qint64 pid)
{
#ifdef LMMS_BUILD_WIN32
	Q_UNUSED(pid);
	return false;
#else
	if (pid <= 0)
	{
		return false;
	}
	if (::kill(static_cast<pid_t>(pid), 0) != 0 && errno != EPERM)
	{
		return false;
	}

	QFile stat(QStringLiteral("/proc/%1/stat").arg(pid));
	if (stat.open(QIODevice::ReadOnly))
	{
		// "<pid> (<command>) <state> ...": the command may hold anything, so
		// the state is the field after the last ')'.
		const QByteArray content = stat.read(4096);
		const int close = content.lastIndexOf(')');
		if (close >= 0 && close + 2 < content.size()
			&& content.at(close + 2) == 'Z')
		{
			return false;
		}
	}
	return true;
#endif
}

void signalProcess(qint64 pid, bool kill)
{
#ifdef LMMS_BUILD_WIN32
	Q_UNUSED(pid);
	Q_UNUSED(kill);
#else
	if (pid > 0)
	{
		::kill(static_cast<pid_t>(pid), kill ? SIGKILL : SIGTERM);
	}
#endif
}

} // namespace


AceMusicSettings AceMusicSettings::fromEnvironment()
{
	AceMusicSettings settings;
	settings.program = fromEnvironmentOrConfig("DZ_ACEMUSIC", "program");
	settings.models = fromEnvironmentOrConfig("DZ_ACEMUSIC_MODELS", "models");
	settings.python = fromEnvironmentOrConfig("DZ_ACEMUSIC_PYTHON", "python");

	const QString port = fromEnvironmentOrConfig("DZ_ACEMUSIC_PORT", "port");
	if (!port.isEmpty())
	{
		bool ok = false;
		const int value = port.toInt(&ok);
		settings.port = ok ? value : 0;
	}

	const QString out = fromEnvironmentOrConfig("DZ_ACEMUSIC_OUT", "out");
	settings.out = !out.isEmpty() ? out
		: QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
			+ QStringLiteral("/dhunzilla/acemusic");

	settings.idleSeconds = positiveFromEnvironment("DZ_ACEMUSIC_IDLE_SECONDS", 600);
	settings.startTimeoutSeconds =
		positiveFromEnvironment("DZ_ACEMUSIC_START_TIMEOUT", 300);

	const QString meminfo = qEnvironmentVariable("DZ_ACEMUSIC_MEMINFO");
	if (!meminfo.isEmpty())
	{
		settings.meminfoPath = meminfo;
	}
	return settings;
}


QString AceMusicSettings::baseUrl() const
{
	return QStringLiteral("http://127.0.0.1:%1").arg(port);
}


AceMusicService::AceMusicService(const AceMusicSettings& settings, QObject* parent) :
	QObject(parent),
	m_settings(settings),
	m_timer(new QTimer(this))
{
	// The service is on this machine: never go through a system proxy.
	m_manager.setProxy(QNetworkProxy::NoProxy);

	m_timer->setSingleShot(true);
	connect(m_timer, &QTimer::timeout, this, [this]() {
		switch (m_state)
		{
		case State::Ensuring: pollReadiness(m_operation); break;
		case State::Watching: pollWatch(m_operation); break;
		case State::ShuttingDown: checkShutdown(m_operation); break;
		case State::Idle: break;
		}
	});
}


AceMusicService::~AceMusicService()
{
	// A service is never stopped here, and nothing is emitted: whatever is in
	// flight is just dropped.
	++m_operation;
	const QList<QNetworkReply*> replies = m_manager.findChildren<QNetworkReply*>();
	for (QNetworkReply* reply : replies)
	{
		reply->disconnect(this);
		reply->abort();
	}
}


bool AceMusicService::isOwned() const
{
	return m_owned;
}


qint64 AceMusicService::servicePid() const
{
	return m_owned ? m_pid : 0;
}


bool AceMusicService::startWatcher(const QString& lmmsProgram) const
{
	if (!m_owned)
	{
		return false;
	}
	// a separate process stops the service we started once it has been idle;
	// it holds none of our pipes
	QProcess watcher;
	watcher.setProgram(lmmsProgram);
	watcher.setArguments({QStringLiteral("ace-watch"),
		QString::number(m_settings.port), QString::number(servicePid())});
	watcher.setStandardInputFile(QProcess::nullDevice());
	watcher.setStandardOutputFile(QProcess::nullDevice());
	watcher.setStandardErrorFile(QProcess::nullDevice());
	return watcher.startDetached();
}


QString AceMusicService::logPath() const
{
	return m_settings.out + QStringLiteral("/dhunzilla-acemusic.log");
}


QStringList AceMusicService::lastOutput() const
{
	QFile log(logPath());
	if (!log.open(QIODevice::ReadOnly))
	{
		return QStringList();
	}

	// Only the end of a long log matters.
	constexpr qint64 tail = 256 * 1024;
	if (log.size() > tail)
	{
		log.seek(log.size() - tail);
	}

	QStringList lines = QString::fromUtf8(log.readAll()).split(QLatin1Char('\n'));
	while (!lines.isEmpty() && lines.last().isEmpty())
	{
		lines.removeLast();
	}
	while (lines.size() > LogLines)
	{
		lines.removeFirst();
	}
	return lines;
}


QNetworkReply* AceMusicService::request(const QString& path, bool post, int deadlineMs)
{
	QNetworkRequest networkRequest{QUrl(m_settings.baseUrl() + path)};
	networkRequest.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::ManualRedirectPolicy);
	if (post)
	{
		networkRequest.setHeader(QNetworkRequest::ContentTypeHeader,
			QStringLiteral("application/json"));
	}

	QNetworkReply* reply = post ? m_manager.post(networkRequest, QByteArrayLiteral("{}"))
		: m_manager.get(networkRequest);

	auto* deadline = new QTimer(reply);
	deadline->setSingleShot(true);
	connect(deadline, &QTimer::timeout, reply, [reply]() {
		if (!reply->isFinished())
		{
			reply->setProperty("timedOut", true);
			reply->abort();
		}
	});
	deadline->start(deadlineMs);
	return reply;
}


void AceMusicService::fail(int operation, const QString& message)
{
	if (operation != m_operation)
	{
		return;
	}
	++m_operation;
	m_state = State::Idle;
	m_timer->stop();
	emit failed(message);
}


bool AceMusicService::ensureRunning()
{
	if (m_state != State::Idle)
	{
		return false;
	}

	m_state = State::Ensuring;
	const int operation = ++m_operation;

	if (m_settings.port < 1 || m_settings.port > 65535)
	{
		const QString message =
			QStringLiteral("Invalid ACE Music port: %1").arg(m_settings.port);
		QTimer::singleShot(0, this, [this, operation, message]() {
			fail(operation, message);
		});
		return true;
	}

	QNetworkReply* reply = request(QStringLiteral("/api/identity"), false,
		IdentityDeadlineMs);
	connect(reply, &QNetworkReply::finished, this, [this, operation, reply]() {
		handleIdentity(operation, reply);
	});
	return true;
}


void AceMusicService::handleIdentity(int operation, QNetworkReply* reply)
{
	reply->deleteLater();
	if (operation != m_operation)
	{
		return;
	}

	const int status =
		reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	const bool refused = status == 0 && !reply->property("timedOut").toBool()
		&& reply->error() == QNetworkReply::ConnectionRefusedError;
	const QByteArray payload = reply->isOpen() ? reply->readAll() : QByteArray();

	QJsonObject object;
	if (status == 200 && parseObject(payload, &object)
		&& object.value("service").isString()
		&& object.value("service").toString() == QLatin1String("acemusic"))
	{
		// Reuse. The service is ours only when this object started it and
		// that process still runs.
		if (m_owned && !processRunning(m_pid))
		{
			m_owned = false;
			m_pid = 0;
		}
		beginReadiness(operation);
	}
	else if (refused)
	{
		startService(operation);
	}
	else
	{
		fail(operation, QStringLiteral("Port %1 is used by another program")
			.arg(m_settings.port));
	}
}


void AceMusicService::startService(int operation)
{
	const QString& program = m_settings.program;
	if (program.isEmpty())
	{
		fail(operation, QStringLiteral("ACE Music program not set"));
		return;
	}
	const QFileInfo programInfo(program);
	if (!programInfo.isFile() || !programInfo.isExecutable())
	{
		fail(operation, QStringLiteral("ACE Music program not found: %1")
			.arg(program));
		return;
	}

	const QString& models = m_settings.models;
	if (models.isEmpty())
	{
		fail(operation, QStringLiteral("ACE Music models not set"));
		return;
	}
	if (!QFileInfo(models + QStringLiteral("/lm-int8")).isDir()
		|| !QFileInfo(models + QStringLiteral("/dit")).isDir()
		|| !QFileInfo(models + QStringLiteral("/decoder")).isDir())
	{
		fail(operation, QStringLiteral("ACE Music models not found: %1")
			.arg(models));
		return;
	}

	// Memory: the service and the local model must fit together.
	qint64 availableKb = -1;
	QFile meminfo(m_settings.meminfoPath);
	if (meminfo.open(QIODevice::ReadOnly))
	{
		const QRegularExpression pattern(
			QStringLiteral("^MemFree:\\s+(\\d+)\\s*kB"),
			QRegularExpression::MultilineOption);
		const QRegularExpressionMatch match =
			pattern.match(QString::fromUtf8(meminfo.readAll()));
		if (match.hasMatch())
		{
			availableKb = match.captured(1).toLongLong();
		}
	}
	if (availableKb < 0)
	{
		fail(operation, QStringLiteral("Could not read free memory from %1")
			.arg(m_settings.meminfoPath));
		return;
	}
	if (availableKb < RequiredMemoryKb)
	{
		// Rounded down to one decimal.
		const qint64 tenths = availableKb * 10 / 1048576;
		fail(operation, QStringLiteral(
			"Not enough free memory for ACE Music (%1.%2 GiB free, 8 GiB needed)")
			.arg(tenths / 10).arg(tenths % 10));
		return;
	}

	QDir().mkpath(m_settings.out);
	QFile log(logPath());
	if (log.open(QIODevice::WriteOnly | QIODevice::Truncate))
	{
		log.close();
	}

	QProcess process;
	process.setProgram(program);
	process.setArguments({
		QStringLiteral("serve"),
		QStringLiteral("--models"), models,
		QStringLiteral("--port"), QString::number(m_settings.port),
		QStringLiteral("--out"), m_settings.out,
		QStringLiteral("--target"), models + QStringLiteral("/lm-int8"),
		QStringLiteral("--gpu-memory-utilization"), QStringLiteral("0.06"),
		QStringLiteral("--kv-cache-memory-bytes"), QStringLiteral("2147483648"),
		QStringLiteral("--staged")});
	QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
	environment.insert(QStringLiteral("ACEMUSIC_LOW_VRAM"), QStringLiteral("1"));
	environment.insert(QStringLiteral("ACEMUSIC_DECODER_HALF"), QStringLiteral("1"));
	if (!m_settings.python.isEmpty())
	{
		environment.insert(QStringLiteral("ACEMUSIC_PYTHON"), m_settings.python);
	}
	process.setProcessEnvironment(environment);
	process.setStandardInputFile(QProcess::nullDevice());
	process.setStandardOutputFile(logPath(), QIODevice::Append);
	process.setStandardErrorFile(logPath(), QIODevice::Append);

	qint64 pid = 0;
	if (!process.startDetached(&pid))
	{
		fail(operation, QStringLiteral("ACE Music did not start: could not run %1")
			.arg(program));
		return;
	}

	m_owned = true;
	m_pid = pid;
	beginReadiness(operation);
}


void AceMusicService::beginReadiness(int operation)
{
	m_readinessClock.start();
	pollReadiness(operation);
}


void AceMusicService::pollReadiness(int operation)
{
	if (operation != m_operation || m_state != State::Ensuring)
	{
		return;
	}
	QNetworkReply* reply = request(QStringLiteral("/api/info"), false, InfoDeadlineMs);
	connect(reply, &QNetworkReply::finished, this, [this, operation, reply]() {
		handleReadiness(operation, reply);
	});
}


void AceMusicService::terminateOwned()
{
	if (m_owned)
	{
		signalProcess(m_pid, false);
		m_owned = false;
		m_pid = 0;
	}
}


void AceMusicService::handleReadiness(int operation, QNetworkReply* reply)
{
	reply->deleteLater();
	if (operation != m_operation)
	{
		return;
	}

	const int status =
		reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	QJsonObject object;
	const bool isObject = parseObject(reply->isOpen() ? reply->readAll() : QByteArray(), &object);
	const QString readiness = status == 200 && isObject
		? object.value("readiness").toString() : QString();

	if (readiness == QLatin1String("ready"))
	{
		++m_operation;
		m_state = State::Idle;
		m_timer->stop();
		emit ready();
		return;
	}
	if (readiness == QLatin1String("failed"))
	{
		terminateOwned();
		fail(operation, QStringLiteral("ACE Music did not start: model loading failed"));
		return;
	}
	if (m_owned && !processRunning(m_pid))
	{
		m_owned = false;
		m_pid = 0;
		fail(operation, QStringLiteral("ACE Music did not start: the service exited"));
		return;
	}
	if (m_readinessClock.elapsed() >= qint64(m_settings.startTimeoutSeconds) * 1000)
	{
		terminateOwned();
		fail(operation, QStringLiteral("ACE Music did not start: not ready after %1 s")
			.arg(m_settings.startTimeoutSeconds));
		return;
	}
	m_timer->start(PollIntervalMs);
}


bool AceMusicService::shutdown()
{
	if (!m_owned)
	{
		return false;
	}
	if (m_state == State::ShuttingDown)
	{
		return true;
	}

	if (m_state == State::Ensuring)
	{
		// The start that was still running ends here, from the event loop.
		QTimer::singleShot(0, this, [this]() {
			emit failed(QStringLiteral("ACE Music did not start: shut down"));
		});
	}
	++m_operation;
	m_state = State::ShuttingDown;
	m_terminated = false;
	m_timer->stop();

	QNetworkReply* reply = request(QStringLiteral("/api/shutdown"), true,
		(m_settings.shutdownGraceSeconds + 1) * 1000);
	connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);

	m_shutdownClock.start();
	m_timer->start(ShutdownCheckMs);
	return true;
}


void AceMusicService::checkShutdown(int operation)
{
	if (operation != m_operation || m_state != State::ShuttingDown)
	{
		return;
	}

	if (!processRunning(m_pid))
	{
		finishShutdown(operation);
	}
	else if (!m_terminated
		&& m_shutdownClock.elapsed() >= qint64(m_settings.shutdownGraceSeconds) * 1000)
	{
		signalProcess(m_pid, false);
		m_terminated = true;
		m_terminateClock.start();
		m_timer->start(ShutdownCheckMs);
	}
	else if (m_terminated
		&& m_terminateClock.elapsed() >= qint64(m_settings.terminateGraceSeconds) * 1000)
	{
		signalProcess(m_pid, true);
		finishShutdown(operation);
	}
	else
	{
		m_timer->start(ShutdownCheckMs);
	}
}


void AceMusicService::finishShutdown(int operation)
{
	if (operation != m_operation)
	{
		return;
	}
	++m_operation;
	m_state = State::Idle;
	m_owned = false;
	m_pid = 0;
	m_timer->stop();
	emit stopped();
}


void AceMusicService::watch(qint64 pid)
{
	if (m_state != State::Idle)
	{
		return;
	}
	m_owned = true;
	m_pid = pid;
	m_state = State::Watching;
	m_idleClock.invalidate();
	pollWatch(++m_operation);
}


void AceMusicService::pollWatch(int operation)
{
	if (operation != m_operation || m_state != State::Watching)
	{
		return;
	}
	if (!processRunning(m_pid))
	{
		finishShutdown(operation);
		return;
	}
	QNetworkReply* reply = request(QStringLiteral("/api/info"), false, InfoDeadlineMs);
	connect(reply, &QNetworkReply::finished, this, [this, operation, reply]() {
		handleWatch(operation, reply);
	});
}


void AceMusicService::handleWatch(int operation, QNetworkReply* reply)
{
	reply->deleteLater();
	if (operation != m_operation || m_state != State::Watching)
	{
		return;
	}
	if (!processRunning(m_pid))
	{
		finishShutdown(operation);
		return;
	}

	const int status =
		reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	QJsonObject object;
	const bool isObject = parseObject(reply->isOpen() ? reply->readAll() : QByteArray(), &object);

	bool idle = false;
	bool busy = false;
	if (status == 0)
	{
		// No answer while the process runs: nothing is being made.
		idle = true;
	}
	else if (status == 200)
	{
		busy = isObject && (object.value("busy").toBool()
			|| !object.value("running").toArray().isEmpty()
			|| !object.value("queued").toArray().isEmpty());
		idle = !busy;
	}

	if (busy)
	{
		m_idleClock.invalidate();
	}
	else if (idle)
	{
		if (!m_idleClock.isValid())
		{
			m_idleClock.start();
		}
		if (m_idleClock.elapsed() >= qint64(m_settings.idleSeconds) * 1000)
		{
			shutdown();
			return;
		}
	}
	m_timer->start(PollIntervalMs);
}

} // namespace lmms
