/*
 * CopilotContext.h - the song as one compact, deterministic JSON document for
 *                    the copilot, cut down to a token budget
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

#ifndef LMMS_COPILOT_CONTEXT_H
#define LMMS_COPILOT_CONTEXT_H

#include <QByteArray>
#include <QString>

#include "lmms_export.h"

namespace lmms {

class Song;

//! The token budget a copilot context is built for when the caller does not
//! name one - a context of that size is what one question plus the answer can
//! leave room for in a local model's context window.
constexpr int DefaultCopilotContextBudget = 12000;

/**
	\brief Estimates the tokens a UTF-8 text takes: its byte count divided by
	4, rounded up (0 bytes -> 0, 1 -> 1, 4 -> 1, 5 -> 2). A rough estimate on
	purpose - no tokenizer ships with LMMS, and the budget only decides how
	much of a context has to be cut.
*/
LMMS_EXPORT int estimateCopilotTokens(const QByteArray& utf8);

/**
	\brief Reads a song as the one JSON document the copilot is asked about:
	`projectSummary(song)` plus the effect chain (its switch, its effects in
	chain order and each effect's parameters) of every instrument track, sample
	track and mixer channel, plus a reserved `mix` slot a later package fills
	and a `truncated` array naming the cut steps that were applied.
	The document is compact, one line, byte-identical for an unchanged song,
	budget and question, and cut down in a stated order when it is bigger than
	`budgetTokens` - see the work package for the exact order. Read-only:
	nothing in the song, its tracks or any effect chain is changed. Needs an
	initialized engine, since it reads the mixer through `Engine::mixer()`.
	\param song The song to read, or nullptr for just `{}`.
	\param budgetTokens How many estimated tokens the document may take; below
	1 counts as 1, so something is always returned.
	\param question The question the context is built for. Entries whose name
	the question contains keep their `parameters` and `clips` one cut step
	longer than unnamed ones; an empty question names nothing.
*/
LMMS_EXPORT QByteArray copilotContextJson(Song* song,
	int budgetTokens = DefaultCopilotContextBudget,
	const QString& question = QString());

} // namespace lmms

#endif // LMMS_COPILOT_CONTEXT_H
