/*
 * CopilotClient.h - ask a language model one question about the project
 *                   without blocking the caller: a local OpenAI-style server or
 *                   the Anthropic Messages API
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

#ifndef LMMS_COPILOT_CLIENT_H
#define LMMS_COPILOT_CLIENT_H

#include <vector>

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QString>
#include <QTimer>

#include "lmms_export.h"

namespace lmms {

/**
	\brief Where and how one copilot question is asked.

	The defaults are the local ones: the local model on 127.0.0.1, which needs
	no key. Claude is the optional provider and is set up with
	`CopilotSettings::claude()`. The API key lives here and in the request
	headers only - never in a project, a log or the copilot context.
*/
struct LMMS_EXPORT CopilotSettings
{
	enum class Provider { Local, Claude };

	Provider provider = Provider::Local;
	//! Base URL without the endpoint path; trailing '/' are ignored.
	QString url = QStringLiteral("http://127.0.0.1:8080");
	QString model = QStringLiteral("local");
	//! Empty for the local provider; Claude needs one.
	QString apiKey;
	//! Below 1 leaves the size of the answer to the provider.
	int maxTokens = 4096;
	//! Below 1 leaves the request no deadline of its own.
	int timeoutMs = 300000;

	//! The same settings for the Claude provider with the owner's key.
	static CopilotSettings claude(const QString& apiKey);
};


/**
	\brief One turn of a copilot conversation: what was said (`role` is "user"
	or "assistant") and the text of it.

	A turn is a plain pair of strings, sent to the provider exactly as it is
	given - nothing is trimmed, reworded or dropped on the way there.
*/
struct LMMS_EXPORT CopilotTurn
{
	QString role;
	QString content;
};


/**
	\brief One question to a language model, without blocking the caller.

	`ask()` only starts the request; the answer or the error arrives later from
	the event loop, exactly once, as `finished(answer)` or `failed(message)` -
	two signals so that a caller can never mistake an error text for an answer.
	A request that is cancelled, replaced by a later `ask()` or destroyed along
	with the client ends in no signal at all. Nothing is ever sent by itself,
	and nothing is logged: an answer or one exact error text, with the API key
	replaced everywhere it could show up.
*/
class LMMS_EXPORT CopilotClient : public QObject
{
	Q_OBJECT
public:
	explicit CopilotClient(QObject* parent = nullptr);
	~CopilotClient() override;

	/**
		\brief Sends `question` to the model `settings` names, with `system` as
		its instructions (empty for none). Never blocks: every signal, an error
		found before sending included, is emitted from the event loop. A running
		request is dropped exactly like `cancel()` first.
	*/
	void ask(const CopilotSettings& settings, const QString& system,
		const QString& question);

	/**
		\brief The same question as a conversation: `turns` are the
		question-answer pairs that came before, in the order they happened, and
		the answer asked for is the one to the last of them. Exactly one
		question's `ask()` is a conversation of one `user` turn, so this overload
		sends the same request for it and follows every rule above.

		The turn list has to start and end with a `user` turn, and every turn in
		it has to be a `user` or an `assistant` one; a conversation that cannot
		be asked is refused like an error found before sending. Nothing is sent
		for it and nothing is stored: the turns are the request and nothing else.
	*/
	void ask(const CopilotSettings& settings, const QString& system,
		const std::vector<CopilotTurn>& turns);

	//! Aborts the running request and emits nothing for it - no answer, no
	//! error, no timeout. Does nothing on an idle client.
	void cancel();

	//! True from `ask()` until its signal was emitted, or until `cancel()`.
	bool isBusy() const;

signals:
	void finished(const QString& answer);
	void failed(const QString& message);

private:
	//! Ends the current request and emits its one signal, unless the request
	//! was cancelled or replaced in the meantime.
	void settle(int generation, bool answered, const QString& text);
	void handleReply(int generation);
	void handleTimeout(int generation);

	QNetworkAccessManager m_manager;
	QTimer* m_timeout;
	QNetworkReply* m_reply = nullptr;
	//! Names the request currently in flight; anything still carrying an older
	//! one is a leftover and stays silent.
	int m_generation = 0;
	bool m_busy = false;
	CopilotSettings m_settings;
	//! The URL the current request went to, as it is named in the error texts.
	QString m_endpoint;
};

} // namespace lmms

#endif // LMMS_COPILOT_CLIENT_H
