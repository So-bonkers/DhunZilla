/*
 * DetectTempoWindow.h - the window that answers the tempo of a sample clip's
 *                       audio file and the "Detect tempo" item of its context
 *                       menu that opens it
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

#ifndef LMMS_DETECT_TEMPO_WINDOW_H
#define LMMS_DETECT_TEMPO_WINDOW_H

#include <QWidget>

#include <optional>

#include "EstimateTempo.h"
#include "lmms_export.h"

// Forward-declared outside namespace lmms on purpose, as inside it they would
// shadow the real Qt classes.
class QLabel;
class QMenu;
class QPushButton;

namespace lmms
{

class SampleClip;

namespace gui
{

/*!
	\brief The tempo of a sample clip's file - and one button that makes it the
		project tempo. `Detect tempo` measures the file and opens this window
		with the answer, which changes nothing until its button is pressed. The
		window never destroys itself: closing it only hides it.
*/
class LMMS_EXPORT DetectTempoWindow : public QWidget
{
	Q_OBJECT

public:
	// the window for a measured answer: bpm and confidence exactly as the
	// estimate reported them (they are rounded only when they are used/shown)
	DetectTempoWindow( double bpm, double confidence, QWidget* parent = nullptr );
	// the window when there is no answer at all
	DetectTempoWindow( QWidget* parent = nullptr );

	QString tempoText() const;
	QString confidenceText() const;
	QString messageText() const;
	bool hasResult() const;

	static bool canDetectTempo( SampleClip* clip );
	static void addDetectTempoAction( QMenu* menu, SampleClip* clip, QWidget* parent );
	static DetectTempoWindow* startDetectTempo( SampleClip* clip, QWidget* parent );
	static bpm_t projectTempoFor( double bpm );

public slots:
	void applyTempo();

protected:
	void closeEvent( QCloseEvent* event ) override;

private:
	QLabel* m_tempoLabel;
	QLabel* m_confidenceLabel;
	QLabel* m_messageLabel;
	QPushButton* m_applyButton;

	//! The measurement; empty exactly when there is no answer.
	std::optional<TempoEstimate> m_estimate;
	//! This window's answer has already been written into the song.
	bool m_applied;
};

} // namespace gui
} // namespace lmms

#endif // LMMS_DETECT_TEMPO_WINDOW_H
