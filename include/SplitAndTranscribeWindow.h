/*
 * SplitAndTranscribeWindow.h - a sample clip's "Split and transcribe": the stem split,
 *                              then each checked stem transcribed into its own
 *                              note track, one sidecar job at a time
 *
 * Copyright (c) 2026 DhunZilla contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#ifndef LMMS_SPLIT_AND_TRANSCRIBE_WINDOW_H
#define LMMS_SPLIT_AND_TRANSCRIBE_WINDOW_H

#include <optional>
#include <utility>
#include <vector>

#include <QList>
#include <QPointer>
#include <QString>
#include <QStringList>

#include "SidecarProgressWindow.h"
#include "StemBundle.h"
#include "lmms_export.h"

// Forward declarations of the Qt classes on purpose outside namespace lmms:
// inside it they would shadow the real ones in every translation unit that
// includes this header.
class QCheckBox;
class QMenu;

namespace lmms
{

class SampleClip;

namespace ai
{

class StemSplitJob;

} // namespace ai

namespace gui
{

/*!
	\brief Splits a sample clip into stems, then transcribes each checked stem
		into its own note track.

	The window shows one check box per stem (only `bass` checked at first) and the
	shared step, percent and error lines. Start runs a chain of sidecar jobs, one
	at a time: the split exactly as "Split stems" runs it (which also mutes the
	clip once tracks arrived), then one transcription per checked stem, in
	check-box order, on the stem file the split wrote - what "Audio to MIDI" does
	by hand. The next job is created only once the previous one is over. A failure
	ends the chain and keeps what was added; Cancel, closing the window and the
	clip going away end it at once and keep it too.
*/
class LMMS_EXPORT SplitAndTranscribeWindow : public SidecarProgressWindow
{
	Q_OBJECT
public:
	explicit SplitAndTranscribeWindow( SampleClip* clip, QWidget* parent = nullptr );

	//! The four stems Demucs writes, sorted the way `stems.json` is.
	static QStringList stemNames();
	//! The check box of that stem, nullptr for any other string.
	QCheckBox* stemBox( const QString& stem ) const;
	//! The pitch band the transcriber is asked for on that stem, in Hertz, as
	//! the pair low-high: `bass` 30-400, `vocals` 75-1100. The name is compared
	//! exactly, case and spaces included. `drums`, `other` and every other name
	//! give std::nullopt, which means no band at all - not a band of zeros.
	static std::optional<std::pair<double, double>> stemPitchRange( const QString& stem );
	//! The clip this window was built for, nullptr once that clip is gone.
	SampleClip* clip() const;

	//! Adds the one "Split and transcribe" item to `menu`; triggering it opens
	//! the clip's window, adding it or triggering it starts no job.
	static void addSplitAndTranscribeAction( QMenu* menu, SampleClip* clip, QWidget* parent );
	//! The one window of `clip` under `parent`, opened or raised; nullptr for a
	//! clip that cannot be split.
	static SplitAndTranscribeWindow* openSplitAndTranscribe( SampleClip* clip, QWidget* parent );

public slots:
	void start();
	void jobFinished( int result ) override;

private:
	//! Ends the chain with `message` on the error line; the window stays open.
	void failChain( const QString& message );
	//! Starts the transcription of the next stem of the list, or ends the chain.
	void nextStep();

	QPointer<SampleClip> m_clip;
	QList<QCheckBox*> m_boxes;
	QPointer<ai::StemSplitJob> m_splitJob;
	std::vector<StemBundleEntry> m_stems;
	QStringList m_todo;
	int m_n;
	int m_port;
};

} // namespace gui
} // namespace lmms

#endif // LMMS_SPLIT_AND_TRANSCRIBE_WINDOW_H
