/*
 * AceMusicClient.cpp - make one song with a local ACE Music service without
 *                      blocking the caller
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

#include "AceMusicClient.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QUrl>

#include <algorithm>

namespace lmms {

namespace {

//! The music stage writes this many tokens per second of song.
constexpr double TokensPerSecond = 25.0;

//! True when `payload` is a JSON object, which is then stored in `object`.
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

//! True when something - a file, a folder, a dangling link - is at `path`.
bool somethingAt(const QString& path)
{
	const QFileInfo info(path);
	return info.exists() || info.isSymLink();
}

} // namespace


AceMusicClient::AceMusicClient(QObject* parent) :
	QObject(parent),
	m_pollTimer(new QTimer(this))
{
	// The service is on this machine: never go through a system proxy.
	m_manager.setProxy(QNetworkProxy::NoProxy);

	m_pollTimer->setSingleShot(true);
	connect(m_pollTimer, &QTimer::timeout, this, [this]() {
		if (m_busy)
		{
			send(Step::Events,
				QStringLiteral("/api/sessions/%1/events?since=%2")
					.arg(m_sessionId).arg(m_lastSeq),
				QByteArray(), false);
		}
	});
}


AceMusicClient::~AceMusicClient()
{
	// Whatever is in flight is dropped without a signal of any kind.
	++m_generation;
	m_busy = false;
	const QList<QNetworkReply*> replies = m_manager.findChildren<QNetworkReply*>();
	for (QNetworkReply* reply : replies)
	{
		reply->disconnect(this);
		reply->abort();
	}
}


void AceMusicClient::setBaseUrl(const QString& url)
{
	m_base = url.trimmed();
	while (m_base.endsWith(QLatin1Char('/')))
	{
		m_base.chop(1);
	}
}


QString AceMusicClient::baseUrl() const
{
	return m_base;
}


void AceMusicClient::setRequestTimeout(int ms)
{
	m_requestTimeoutMs = ms;
}


int AceMusicClient::requestTimeout() const
{
	return m_requestTimeoutMs;
}


bool AceMusicClient::isBusy() const
{
	return m_busy;
}


bool AceMusicClient::generate(const AceMusicRequest& request,
	const QString& outWavPath)
{
	if (m_busy)
	{
		return false;
	}

	const int generation = ++m_generation;
	m_busy = true;
	m_request = request;
	m_outPath = outWavPath;
	m_sessionId.clear();
	m_lastError.clear();
	m_lastSeq = 0;
	m_pollTimer->stop();

	QString message;
	if (request.caption.trimmed().isEmpty())
	{
		message = QStringLiteral("No caption given");
	}
	else if (request.duration < 10 || request.duration > 600)
	{
		message = QStringLiteral("Invalid duration: %1").arg(request.duration);
	}
	else if (somethingAt(outWavPath))
	{
		message = QStringLiteral("Output file exists: %1").arg(outWavPath);
	}

	if (!message.isEmpty())
	{
		// Nothing was sent, but the caller is never called back from inside
		// generate() - the error comes from the event loop.
		QTimer::singleShot(0, this, [this, generation, message]() {
			settle(generation, false, message);
		});
		return true;
	}

	send(Step::Identity, QStringLiteral("/api/identity"), QByteArray(), false);
	return true;
}


void AceMusicClient::guardDeadline(QNetworkReply* reply)
{
	if (m_requestTimeoutMs < 1)
	{
		return;
	}

	// Each request has its own deadline, measured from the moment it was sent.
	auto* deadline = new QTimer(reply);
	deadline->setSingleShot(true);
	connect(deadline, &QTimer::timeout, reply, [reply]() {
		if (!reply->isFinished())
		{
			reply->setProperty("timedOut", true);
			reply->abort();
		}
	});
	deadline->start(m_requestTimeoutMs);
}


void AceMusicClient::send(Step step, const QString& path, const QByteArray& body,
	bool post)
{
	QNetworkRequest request{QUrl(m_base + path)};
	// A 3xx answer is an error of its own, not something to follow.
	request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::ManualRedirectPolicy);
	if (post)
	{
		request.setHeader(QNetworkRequest::ContentTypeHeader,
			QStringLiteral("application/json"));
	}

	QNetworkReply* reply = post ? m_manager.post(request, body)
		: m_manager.get(request);
	m_reply = reply;
	m_step = step;

	const int generation = m_generation;
	connect(reply, &QNetworkReply::finished, this,
		[this, generation, step, reply]() {
			handleReply(generation, step, reply);
		});
	guardDeadline(reply);
}


void AceMusicClient::postStop(const QString& id)
{
	QNetworkRequest request{QUrl(
		m_base + QStringLiteral("/api/sessions/%1/stop").arg(id))};
	request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::ManualRedirectPolicy);
	request.setHeader(QNetworkRequest::ContentTypeHeader,
		QStringLiteral("application/json"));

	// The answer is of no interest; the request is not tracked as the song's.
	QNetworkReply* reply = m_manager.post(request, QByteArrayLiteral("{}"));
	connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
	guardDeadline(reply);
}


void AceMusicClient::settle(int generation, bool done, const QString& text)
{
	if (generation != m_generation)
	{
		// Cancelled, replaced, or already settled - this song gets no signal.
		return;
	}

	// The song is over before anything of it can arrive a second time.
	++m_generation;
	m_busy = false;
	m_pollTimer->stop();

	if (m_reply != nullptr)
	{
		QNetworkReply* reply = m_reply;
		m_reply = nullptr;
		reply->abort();
		reply->deleteLater();
	}

	if (done)
	{
		emit finished(text);
	}
	else
	{
		emit failed(text);
	}
}


void AceMusicClient::cancel()
{
	if (!m_busy)
	{
		return;
	}

	++m_generation;
	m_busy = false;
	m_pollTimer->stop();

	QNetworkReply* reply = m_reply;
	m_reply = nullptr;
	if (reply != nullptr)
	{
		if (m_step == Step::Create)
		{
			// The song may already exist: wait for the answer silently and
			// stop the song it names.
			connect(reply, &QNetworkReply::finished, this, [this, reply]() {
				const int status = reply->attribute(
					QNetworkRequest::HttpStatusCodeAttribute).toInt();
				const QByteArray payload = reply->isOpen() ? reply->readAll() : QByteArray();
				reply->deleteLater();
				QJsonObject object;
				if (status == 200 && parseObject(payload, &object)
					&& object.value("id").isString()
					&& !object.value("id").toString().isEmpty())
				{
					postStop(object.value("id").toString());
				}
			});
		}
		else
		{
			reply->abort();
			reply->deleteLater();
		}
	}

	if (!m_sessionId.isEmpty())
	{
		postStop(m_sessionId);
	}

	QTimer::singleShot(0, this, [this]() {
		emit failed(QStringLiteral("Cancelled"));
	});
}


void AceMusicClient::handleReply(int generation, Step step, QNetworkReply* reply)
{
	if (generation != m_generation || reply != m_reply)
	{
		return;
	}
	m_reply = nullptr;
	reply->deleteLater();

	const bool timedOut = reply->property("timedOut").toBool();
	const int status =
		reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	const QByteArray payload = reply->isOpen() ? reply->readAll() : QByteArray();

	if (timedOut)
	{
		settle(generation, false,
			QStringLiteral("ACE Music did not answer within %1 ms")
				.arg(m_requestTimeoutMs));
		return;
	}
	if (status == 0)
	{
		settle(generation, false,
			QStringLiteral("ACE Music is not running at %1").arg(m_base));
		return;
	}

	QJsonObject object;
	const bool isObject = parseObject(payload, &object);

	if (step == Step::Identity
		&& (status != 200 || !isObject || !object.value("service").isString()
			|| object.value("service").toString() != QLatin1String("acemusic")))
	{
		settle(generation, false,
			QStringLiteral("Not an ACE Music service at %1").arg(m_base));
		return;
	}
	if (status == 503)
	{
		settle(generation, false,
			QStringLiteral("ACE Music is still loading its models"));
		return;
	}
	if (status != 200)
	{
		QString error = QStringLiteral("HTTP %1").arg(status);
		if (isObject && object.value("error").isString()
			&& !object.value("error").toString().isEmpty())
		{
			error = object.value("error").toString();
		}
		settle(generation, false, QStringLiteral("ACE Music failed: %1").arg(error));
		return;
	}

	const QString invalid = QStringLiteral("ACE Music failed: invalid reply");
	switch (step)
	{
	case Step::Identity:
	{
		QJsonObject body;
		body["caption"] = m_request.caption;
		body["lyrics"] = m_request.lyrics;
		body["duration"] = m_request.duration;
		body["streaming"] = false;
		body["abc"] = false;
		if (m_request.seed >= 0)
		{
			body["seed"] = m_request.seed;
		}
		if (m_request.bpm > 0)
		{
			body["bpm"] = m_request.bpm;
		}
		if (!m_request.keyscale.isEmpty())
		{
			body["keyscale"] = m_request.keyscale;
		}
		if (m_request.timesignature > 0)
		{
			body["timesignature"] = m_request.timesignature;
		}
		send(Step::Create, QStringLiteral("/api/sessions"),
			QJsonDocument(body).toJson(QJsonDocument::Compact), true);
		break;
	}
	case Step::Create:
	{
		if (!isObject || !object.value("id").isString()
			|| object.value("id").toString().isEmpty())
		{
			settle(generation, false, invalid);
			return;
		}
		m_sessionId = object.value("id").toString();
		send(Step::Events,
			QStringLiteral("/api/sessions/%1/events?since=0").arg(m_sessionId),
			QByteArray(), false);
		break;
	}
	case Step::Events:
		handleEvents(generation, payload);
		break;
	case Step::Wav:
		handleWav(generation, payload);
		break;
	}
}


void AceMusicClient::handleEvents(int generation, const QByteArray& payload)
{
	QJsonObject object;
	if (!parseObject(payload, &object) || !object.value("events").isArray()
		|| !object.value("status").isString())
	{
		settle(generation, false, QStringLiteral("ACE Music failed: invalid reply"));
		return;
	}

	const QJsonArray events = object.value("events").toArray();
	for (const QJsonValue& value : events)
	{
		const QJsonObject event = value.toObject();

		const qint64 seq = static_cast<qint64>(event.value("seq").toDouble());
		m_lastSeq = std::max(m_lastSeq, seq);

		const QString kind = event.value("event").toString();
		if (kind == QLatin1String("error"))
		{
			const QString message = event.value("message").toString();
			if (!message.isEmpty())
			{
				m_lastError = message;
			}
		}
		else if (kind == QLatin1String("lm_progress")
			&& event.value("stage").isString())
		{
			const QString stage = event.value("stage").toString();
			double fraction = 0.0;
			if (stage == QLatin1String("music"))
			{
				fraction = event.value("tokens").toDouble()
					/ (m_request.duration * TokensPerSecond);
				fraction = std::clamp(fraction, 0.0, 1.0);
			}
			emit progress(stage, fraction);
			if (generation != m_generation)
			{
				// A slot cancelled the song: nothing further is handled.
				return;
			}
		}
	}

	const QString status = object.value("status").toString();
	if (status == QLatin1String("complete"))
	{
		send(Step::Wav, QStringLiteral("/api/sessions/%1/wav").arg(m_sessionId),
			QByteArray(), false);
	}
	else if (status == QLatin1String("failed"))
	{
		settle(generation, false, m_lastError.isEmpty()
			? QStringLiteral("Song failed")
			: QStringLiteral("Song failed: %1").arg(m_lastError));
	}
	else if (status == QLatin1String("stopped"))
	{
		settle(generation, false, QStringLiteral("Song stopped"));
	}
	else if (status == QLatin1String("paused"))
	{
		settle(generation, false, QStringLiteral("Song paused"));
	}
	else
	{
		m_pollTimer->start(PollIntervalMs);
	}
}


void AceMusicClient::handleWav(int generation, const QByteArray& payload)
{
	if (!payload.startsWith("RIFF"))
	{
		settle(generation, false, QStringLiteral("ACE Music failed: invalid reply"));
		return;
	}

	// An existing file is never touched, also not by a file that appeared
	// while the song was made.
	if (somethingAt(m_outPath))
	{
		settle(generation, false,
			QStringLiteral("Output file exists: %1").arg(m_outPath));
		return;
	}

	QSaveFile file(m_outPath);
	if (!file.open(QIODevice::WriteOnly) || file.write(payload) != payload.size()
		|| !file.commit())
	{
		file.cancelWriting();
		settle(generation, false,
			QStringLiteral("Could not write %1").arg(m_outPath));
		return;
	}

	settle(generation, true, m_outPath);
}

} // namespace lmms
