/*
 * AceMusicService.h - start, reuse and stop the local ACE Music service
 *                     without blocking the caller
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

#ifndef LMMS_ACE_MUSIC_SERVICE_H
#define LMMS_ACE_MUSIC_SERVICE_H

#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include "lmms_export.h"

class QNetworkReply;

namespace lmms {

//! Where the ACE Music program is, how it is started and when it is stopped.
struct LMMS_EXPORT AceMusicSettings
{
	QString program;
	QString models;
	//! Python environment of the program (ACEMUSIC_PYTHON); empty: none set.
	QString python;
	int port = 23765;
	QString out;
	int idleSeconds = 600;
	int startTimeoutSeconds = 300;
	QString meminfoPath = QStringLiteral("/proc/meminfo");
	int shutdownGraceSeconds = 45;
	int terminateGraceSeconds = 5;

	//! The settings from the environment, the `acemusic` section of the
	//! configuration and the defaults, in this order.
	static AceMusicSettings fromEnvironment();
	//! "http://127.0.0.1:<port>"
	QString baseUrl() const;
};


/**
	\brief Makes sure the ACE Music service runs - reusing one that does, or
	starting the program when memory allows - and stops a service this object
	started once it has been idle. Never blocks: everything is driven by the
	event loop. The destructor never stops a service.
*/
class LMMS_EXPORT AceMusicService : public QObject
{
	Q_OBJECT
public:
	explicit AceMusicService(const AceMusicSettings& settings,
		QObject* parent = nullptr);
	~AceMusicService() override;

	//! Ends in exactly one `ready()` or `failed()`, from the event loop; false
	//! (and nothing else) while an earlier call has not ended.
	bool ensureRunning();
	//! True while this object started (or watches) a service it has not stopped.
	bool isOwned() const;
	qint64 servicePid() const;
	//! "<out>/dhunzilla-acemusic.log"
	QString logPath() const;
	//! The last at most 20 lines of the log, oldest first.
	QStringList lastOutput() const;
	//! Stops the owned service: asks it to shut down, then SIGTERM, then
	//! SIGKILL. Ends in `stopped()`. False when the service is not owned.
	bool shutdown();
	//! `pid` is our service from now on: stops it once it has been idle for
	//! `idleSeconds`, `stopped()` when it is gone.
	void watch(qint64 pid);
	//! While owned: starts `lmmsProgram` detached as `ace-watch <port> <pid>`
	//! (the idle watcher of this service); false when not owned or not started.
	bool startWatcher(const QString& lmmsProgram) const;

signals:
	void ready();
	void failed(const QString& message);
	void stopped();

private:
	enum class State { Idle, Ensuring, Watching, ShuttingDown };

	QNetworkReply* request(const QString& path, bool post, int deadlineMs);
	//! Ends operation `operation` with `failed(message)`.
	void fail(int operation, const QString& message);
	void beginReadiness(int operation);
	void handleIdentity(int operation, QNetworkReply* reply);
	void startService(int operation);
	void pollReadiness(int operation);
	void handleReadiness(int operation, QNetworkReply* reply);
	void pollWatch(int operation);
	void handleWatch(int operation, QNetworkReply* reply);
	void finishShutdown(int operation);
	void checkShutdown(int operation);
	void terminateOwned();

	AceMusicSettings m_settings;
	QNetworkAccessManager m_manager;
	QTimer* m_timer;
	State m_state = State::Idle;
	//! Names the operation in progress; a leftover of an older one stays silent.
	int m_operation = 0;
	bool m_owned = false;
	qint64 m_pid = 0;
	QElapsedTimer m_readinessClock;
	//! Invalid while the service is not in an idle stretch.
	QElapsedTimer m_idleClock;
	QElapsedTimer m_shutdownClock;
	QElapsedTimer m_terminateClock;
	bool m_terminated = false;
};

} // namespace lmms

#endif // LMMS_ACE_MUSIC_SERVICE_H
