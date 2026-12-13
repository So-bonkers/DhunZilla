/*
 * CopilotClient.cpp - ask a language model one question about the project
 *                     without blocking the caller: a local OpenAI-style server
 *                     or the Anthropic Messages API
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

#include "CopilotClient.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

namespace lmms {

CopilotSettings CopilotSettings::claude(const QString& key)
{
	CopilotSettings settings;
	settings.provider = Provider::Claude;
	settings.url = QStringLiteral("https://api.anthropic.com");
	settings.model = QStringLiteral("claude-opus-5-5");
	settings.apiKey = key;
	settings.maxTokens = 16000;
	settings.timeoutMs = 300000;
	return settings;
}

namespace {

//! Every occurrence of the API key in a text the caller can see, so that a key
//! can never end up in an error text, a log line or the GUI - whatever the
//! provider or the server echoed back.
QString redactKey(const CopilotSettings& settings, const QString& text)
{
	if (settings.apiKey.isEmpty())
	{
		return text;
	}
	QString redacted = text;
	redacted.replace(settings.apiKey, QStringLiteral("[key]"));
	return redacted;
}

//! The base URL: the configured one with surrounding blanks and every trailing
//! '/' removed, so that "http://127.0.0.1:8080/" and "...:8080//" give the same
//! endpoint.
QString baseUrl(const QString& url)
{
	QString base = url.trimmed();
	while (base.endsWith(QLatin1Char('/')))
	{
		base.chop(1);
	}
	return base;
}

/**
	\brief Checks what can be checked before anything is sent, in the stated
	order, and names the endpoint the request would go to. The first problem
	found is the only one reported.
*/
bool endpointOf(const CopilotSettings& settings, QString* endpoint,
	QString* message)
{
	if (settings.url.trimmed().isEmpty())
	{
		*message = QStringLiteral("no copilot URL set");
		return false;
	}

	const QString base = baseUrl(settings.url);
	const QUrl parsedBase(base, QUrl::StrictMode);
	if (!parsedBase.isValid() || parsedBase.host().isEmpty()
		|| (parsedBase.scheme() != QLatin1String("http")
			&& parsedBase.scheme() != QLatin1String("https")))
	{
		// The URL exactly as it was set, so a typo is visible in the error.
		*message = QStringLiteral("invalid copilot URL: %1").arg(settings.url);
		return false;
	}

	if (settings.provider == CopilotSettings::Provider::Claude
		&& settings.apiKey.isEmpty())
	{
		*message = QStringLiteral("no Claude API key set");
		return false;
	}

	*endpoint = base + (settings.provider == CopilotSettings::Provider::Claude
		? QStringLiteral("/v1/messages")
		: QStringLiteral("/v1/chat/completions"));
	return true;
}

/**
	\brief Checks the turn list of a conversation after the endpoint checks, in
	the stated order, and names the first problem found. A turn's role is taken
	exactly as it was given - "User", "user " and an empty role are all wrong -
	and the role that is named in the error is the first wrong one in the list.
*/
bool turnsOk(const std::vector<CopilotTurn>& turns, QString* message)
{
	if (turns.empty())
	{
		*message = QStringLiteral("no question");
		return false;
	}

	// Asked over the whole list before the start and the end of it, so that a
	// wrong role anywhere - the middle or the last turn included - is what the
	// caller hears about.
	for (const CopilotTurn& turn : turns)
	{
		if (turn.role != QLatin1String("user")
			&& turn.role != QLatin1String("assistant"))
		{
			*message = QStringLiteral("invalid turn role: %1").arg(turn.role);
			return false;
		}
	}

	if (turns.front().role != QLatin1String("user")
		|| turns.back().role != QLatin1String("user"))
	{
		*message = QStringLiteral("turns must start and end with a user turn");
		return false;
	}
	return true;
}

//! The request body of a conversation: the local provider takes a system
//! message in `messages`, Claude takes `system` beside them. The turns go in as
//! they are, in their own order, one message each.
QByteArray requestBody(const CopilotSettings& settings, const QString& system,
	const std::vector<CopilotTurn>& turns)
{
	QJsonArray messages;
	if (settings.provider == CopilotSettings::Provider::Local && !system.isEmpty())
	{
		QJsonObject systemMessage;
		systemMessage["role"] = QStringLiteral("system");
		systemMessage["content"] = system;
		messages.append(systemMessage);
	}
	for (const CopilotTurn& turn : turns)
	{
		QJsonObject turnMessage;
		turnMessage["role"] = turn.role;
		turnMessage["content"] = turn.content;
		messages.append(turnMessage);
	}

	QJsonObject body;
	body["model"] = settings.model;
	if (settings.maxTokens >= 1)
	{
		body["max_tokens"] = settings.maxTokens;
	}

	if (settings.provider == CopilotSettings::Provider::Claude)
	{
		if (!system.isEmpty())
		{
			body["system"] = system;
		}
		body["messages"] = messages;
	}
	else
	{
		body["messages"] = messages;
	}

	return QJsonDocument(body).toJson(QJsonDocument::Compact);
}

//! The answer of a local chat-completions answer: the content of the first
//! choice, when it is a string.
QString localAnswer(const QJsonObject& answer)
{
	const QJsonValue choices = answer.value("choices");
	if (!choices.isArray() || choices.toArray().isEmpty())
	{
		return QString();
	}
	const QJsonValue message = choices.toArray().at(0).toObject().value("message");
	if (!message.isObject())
	{
		return QString();
	}
	const QJsonValue content = message.toObject().value("content");
	return content.isString() ? content.toString() : QString();
}

/**
	\brief The answer of a Messages answer: the text of every "text" content
	block, in order, with nothing between them. A thinking block, a tool_use
	block and every other block type are not the answer - `claude-opus-5-5`
	thinks by default, so a thinking block usually comes first.
*/
QString claudeAnswer(const QJsonObject& answer)
{
	const QJsonValue content = answer.value("content");
	if (!content.isArray())
	{
		return QString();
	}

	QString text;
	bool hasTextBlock = false;
	for (const QJsonValue& block : content.toArray())
	{
		if (!block.isObject()
			|| block.toObject().value("type").toString() != QLatin1String("text"))
		{
			continue;
		}
		const QJsonValue blockText = block.toObject().value("text");
		if (!blockText.isString())
		{
			continue;
		}
		hasTextBlock = true;
		text += blockText.toString();
	}
	return hasTextBlock ? text : QString();
}

} // namespace


CopilotClient::CopilotClient(QObject* parent) :
	QObject(parent),
	m_timeout(new QTimer(this))
{
	// A copilot server is a server the user pointed at: never send the request
	// through a system proxy.
	m_manager.setProxy(QNetworkProxy::NoProxy);

	m_timeout->setSingleShot(true);
	connect(m_timeout, &QTimer::timeout, this, [this]() {
		handleTimeout(m_generation);
	});
}


CopilotClient::~CopilotClient()
{
	// Whatever is in flight is dropped without a signal of its own.
	cancel();
}


bool CopilotClient::isBusy() const
{
	return m_busy;
}


void CopilotClient::ask(const CopilotSettings& settings, const QString& system,
	const QString& question)
{
	// One question is exactly a conversation of one user turn - the same
	// request, endpoint and rules as the turn-list overload below.
	const std::vector<CopilotTurn> turns = {
		CopilotTurn{QStringLiteral("user"), question}
	};
	ask(settings, system, turns);
}


void CopilotClient::ask(const CopilotSettings& settings, const QString& system,
	const std::vector<CopilotTurn>& turns)
{
	// One question at a time: a running request is dropped exactly like a
	// cancel() would drop it, then this one takes its place.
	cancel();

	const int generation = ++m_generation;
	m_settings = settings;
	m_endpoint.clear();
	m_busy = true;

	QString endpoint;
	QString message;
	if (!endpointOf(settings, &endpoint, &message))
	{
		// Nothing was sent, but the caller is never called back from inside
		// ask() - the error comes from the event loop like an answer does.
		const QString text = redactKey(settings, message);
		QTimer::singleShot(0, this, [this, generation, text]() {
			settle(generation, false, text);
		});
		return;
	}

	QString turnMessage;
	if (!turnsOk(turns, &turnMessage))
	{
		// A conversation that cannot be asked is refused the same way: nothing
		// reaches the network, and the error comes from the event loop.
		const QString text = redactKey(settings, turnMessage);
		QTimer::singleShot(0, this, [this, generation, text]() {
			settle(generation, false, text);
		});
		return;
	}

	m_endpoint = endpoint;

	QNetworkRequest request{QUrl(endpoint)};
	// A 3xx answer is an error of its own, not something to follow.
	request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::ManualRedirectPolicy);
	request.setHeader(QNetworkRequest::ContentTypeHeader,
		QStringLiteral("application/json"));
	if (settings.provider == CopilotSettings::Provider::Claude)
	{
		// The key goes into this header only - never into the body or the URL.
		request.setRawHeader("x-api-key", settings.apiKey.toUtf8());
		request.setRawHeader("anthropic-version",
			QByteArrayLiteral("2026-10-21"));
	}

	QNetworkReply* reply = m_manager.post(request,
		requestBody(settings, system, turns));
	m_reply = reply;
	connect(reply, &QNetworkReply::finished, this, [this, generation]() {
		handleReply(generation);
	});

	// One deadline for the whole request, measured from the moment it was
	// sent, and nothing restarts it. A timeout below 1 asks for none.
	if (settings.timeoutMs >= 1)
	{
		m_timeout->start(settings.timeoutMs);
	}
}


void CopilotClient::cancel()
{
	// Everything that still carries this request - a late answer, a late
	// timeout, an error found before sending - stays silent from here on.
	++m_generation;
	m_busy = false;
	m_timeout->stop();

	if (m_reply != nullptr)
	{
		QNetworkReply* reply = m_reply;
		m_reply = nullptr;
		reply->abort();
		reply->deleteLater();
	}
}


void CopilotClient::settle(int generation, bool answered, const QString& text)
{
	if (generation != m_generation)
	{
		// Cancelled, replaced, or already settled - this request gets no signal.
		return;
	}

	// This request is over before anything of it can arrive a second time.
	++m_generation;
	m_busy = false;
	m_timeout->stop();

	if (m_reply != nullptr)
	{
		QNetworkReply* reply = m_reply;
		m_reply = nullptr;
		reply->abort();
		reply->deleteLater();
	}

	if (answered)
	{
		emit finished(text);
	}
	else
	{
		emit failed(text);
	}
}


void CopilotClient::handleTimeout(int generation)
{
	if (generation != m_generation)
	{
		return;
	}
	settle(generation, false,
		redactKey(m_settings, QStringLiteral("copilot request timed out after %1 ms")
			.arg(m_settings.timeoutMs)));
}


void CopilotClient::handleReply(int generation)
{
	if (generation != m_generation || m_reply == nullptr)
	{
		return;
	}

	const int status =
		m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	const QByteArray payload = m_reply->readAll();

	if (status == 0)
	{
		// No HTTP answer at all: refused, closed without an answer or an
		// unknown host.
		settle(generation, false, redactKey(m_settings,
			QStringLiteral("cannot reach %1").arg(m_endpoint)));
		return;
	}

	if (status != 200)
	{
		// Whatever the server said, in one line and short enough to show -
		// the key out of it first, so that it cannot be cut in half by the
		// simplifying or the length limit.
		QString excerpt = redactKey(m_settings, QString::fromUtf8(payload));
		excerpt = excerpt.simplified().left(200);

		QString text = QStringLiteral("HTTP %1 from %2")
			.arg(status).arg(m_endpoint);
		if (!excerpt.isEmpty())
		{
			text += QStringLiteral(": %1").arg(excerpt);
		}
		settle(generation, false, redactKey(m_settings, text));
		return;
	}

	const QJsonDocument document = QJsonDocument::fromJson(payload);
	if (!document.isObject())
	{
		settle(generation, false, redactKey(m_settings,
			QStringLiteral("invalid JSON from %1").arg(m_endpoint)));
		return;
	}

	const QJsonObject answer = document.object();
	QString text;
	if (m_settings.provider == CopilotSettings::Provider::Claude)
	{
		// Why Claude stopped says more than its (possibly cut off) text does,
		// so it is asked before the content.
		const QString stopReason = answer.value("stop_reason").toString();
		if (stopReason == QLatin1String("refusal"))
		{
			settle(generation, false, redactKey(m_settings,
				QStringLiteral("Claude declined to answer (refusal)")));
			return;
		}
		if (stopReason == QLatin1String("max_tokens"))
		{
			settle(generation, false, redactKey(m_settings,
				QStringLiteral("answer cut off at max_tokens (%1)")
					.arg(m_settings.maxTokens)));
			return;
		}
		text = claudeAnswer(answer);
	}
	else
	{
		text = localAnswer(answer);
	}

	if (text.trimmed().isEmpty())
	{
		settle(generation, false, redactKey(m_settings,
			QStringLiteral("empty answer from %1").arg(m_endpoint)));
		return;
	}

	// The answer exactly as it was received, blanks included.
	settle(generation, true, text);
}


} // namespace lmms
