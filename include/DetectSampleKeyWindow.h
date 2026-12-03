/*
 * DetectSampleKeyWindow.h - the window that answers the musical key of a sample
 *                           clip's audio file and the "Detect key" item of its
 *                           context menu that opens it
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

#ifndef LMMS_DETECT_SAMPLE_KEY_WINDOW_H
#define LMMS_DETECT_SAMPLE_KEY_WINDOW_H

#include <QWidget>

#include <optional>

#include "EstimateKey.h"
#include "lmms_export.h"

// Forward-declared outside namespace lmms on purpose, as inside it they would
// shadow the real Qt classes.
class QLabel;
class QMenu;

namespace lmms
{

class SampleClip;

namespace gui
{

/*!
	\brief The key of a sample clip's file - and nothing to apply. `Detect key`
		reads the clip's audio file and opens this window with the answer, which
		changes nothing in the song: detecting a key is a question, not an edit,
		so the window has no button at all. The window never destroys itself:
		closing it only hides it.

	The answer is WP-1030/WP-1036/WP-1042/WP-1046's estimateKeyFromAudio() over
	the whole decoded file, at the sample rate the decoder reported for those
	frames - never a rate of our own, because that shifts the whole chromagram.
	Getting there is a whole-file, blocking decode on the GUI thread: a long
	file costs both time and memory proportional to its length (a 66 s file
	decodes to about 22 MB and analyses in well under a second), which is the
	same shape as "Detect tempo" and why there is no length cap here.
*/
class LMMS_EXPORT DetectSampleKeyWindow : public QWidget
{
	Q_OBJECT

public:
	// the window for an answer: the estimate exactly as the analyser reported
	// it (only the two scores in the labels are ever rounded)
	DetectSampleKeyWindow( const KeyEstimate& estimate, QWidget* parent = nullptr );
	// the window when there is no answer at all
	DetectSampleKeyWindow( QWidget* parent = nullptr );

	// The window's own labels read back, so that the menu item and the answer
	// can be verified without a screen.
	QString keyText() const;
	QString scoreText() const;
	QString runnerUpText() const;
	QString messageText() const;
	bool hasKey() const;

	static bool canDetectKey( SampleClip* clip );
	static void addDetectKeyAction( QMenu* menu, SampleClip* clip, QWidget* parent );
	static DetectSampleKeyWindow* startDetectKey( SampleClip* clip, QWidget* parent );

protected:
	void closeEvent( QCloseEvent* event ) override;

private:
	QLabel* m_keyLabel;
	QLabel* m_scoreLabel;
	QLabel* m_runnerUpLabel;
	QLabel* m_messageLabel;

	//! The analysis' answer; empty exactly when there is none.
	std::optional<KeyEstimate> m_estimate;
};

} // namespace gui
} // namespace lmms

#endif // LMMS_DETECT_SAMPLE_KEY_WINDOW_H
