/*
 * AceMusicClient.h - make one song with a local ACE Music service without
 *                    blocking the caller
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

#ifndef LMMS_ACE_MUSIC_CLIENT_H
#define LMMS_ACE_MUSIC_CLIENT_H

#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include "lmms_export.h"

class QNetworkReply;

namespace lmms {

//! One song to make: the caption (and optional lyrics) and its length.
struct LMMS_EXPORT AceMusicRequest
{
	QString caption;
	QString lyrics;
	int duration = 30;   // seconds, 10..600
	int seed = -1;       // below 0: not sent
	int bpm = 0;         // 0 (or below): not sent
	QString keyscale;    // empty: not sent
	int timesignature = 0; // beats per bar; 0 (or below): not sent
};


/**
	\brief Makes one song with the ACE Music service on 127.0.0.1 and writes its
	WAV file, without blocking the caller.

	`generate()` only starts the work; the song's one ending signal -
	`finished(path)` or `failed(message)` - arrives later from the event loop.
	A destroyed client emits nothing. The output file is always a new file.
*/
class LMMS_EXPORT AceMusicClient : public QObject
{
	Q_OBJECT
public:
	static constexpr int PollIntervalMs = 500;

	explicit AceMusicClient(QObject* parent = nullptr);
	~AceMusicClient() override;

	void setBaseUrl(const QString& url);
	QString baseUrl() const;
	void setRequestTimeout(int ms);
	int requestTimeout() const;

	//! Starts one song; false (and nothing else) while one is running.
	bool generate(const AceMusicRequest& request, const QString& outWavPath);
	//! Ends the running song with `failed("Cancelled")` from the event loop.
	void cancel();
	bool isBusy() const;

signals:
	void progress(const QString& stage, double fraction);
	void finished(const QString& path);
	void failed(const QString& message);

private:
	enum class Step { Identity, Create, Events, Wav };

	void send(Step step, const QString& path, const QByteArray& body, bool post);
	void handleReply(int generation, Step step, QNetworkReply* reply);
	void handleEvents(int generation, const QByteArray& payload);
	void handleWav(int generation, const QByteArray& payload);
	void settle(int generation, bool done, const QString& text);
	void postStop(const QString& id);
	void guardDeadline(QNetworkReply* reply);

	QNetworkAccessManager m_manager;
	QTimer* m_pollTimer;
	QPointer<QNetworkReply> m_reply;
	Step m_step = Step::Identity;
	QString m_base = QStringLiteral("http://127.0.0.1:23765");
	int m_requestTimeoutMs = 60000;
	//! Names the song in progress; a leftover of an older one stays silent.
	int m_generation = 0;
	bool m_busy = false;
	AceMusicRequest m_request;
	QString m_outPath;
	QString m_sessionId;
	QString m_lastError;
	qint64 m_lastSeq = 0;
};

} // namespace lmms

#endif // LMMS_ACE_MUSIC_CLIENT_H
