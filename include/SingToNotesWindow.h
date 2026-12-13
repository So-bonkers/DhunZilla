/*
 * SingToNotesWindow.h - the window that shows the notes sung or hummed into a
 *                      sample clip and the "Sing to notes" item of its context
 *                      menu that opens it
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

#ifndef LMMS_SING_TO_NOTES_WINDOW_H
#define LMMS_SING_TO_NOTES_WINDOW_H

#include <QString>
#include <QWidget>

#include <vector>

#include "MidiFileReader.h"
#include "PitchBendCurves.h"
#include "lmms_export.h"

// Forward-declared outside namespace lmms on purpose, as inside it they would
// shadow the real Qt classes.
class QCheckBox;
class QCloseEvent;
class QComboBox;
class QLabel;
class QMenu;
class QPushButton;
class QSlider;

namespace lmms
{

class SampleClip;

namespace gui
{

/*!
	\brief The notes measured from a sample clip's audible audio - with their
		velocities and pitch bends - and one button that puts them on a new
		instrument track. `Sing to notes` measures the clip's whole audible range on
		a worker thread behind a progress window with Cancel, then opens this window,
		which changes nothing until its button is pressed. The window never
		destroys itself: closing it only hides it.
*/
class LMMS_EXPORT SingToNotesWindow : public QWidget
{
	Q_OBJECT

public:
	// `notes` in seconds from the start of the song, curves[i] belongs to notes[i];
	// empty notes is the window that found nothing
	SingToNotesWindow( const std::vector<MidiFileNote>& notes,
		const std::vector<std::vector<PitchBendPoint>>& curves,
		const QString& trackName, QWidget* parent = nullptr );

	QString notesText() const;
	QString messageText() const;
	QString strengthText() const;
	QString trackName() const;
	bool hasNotes() const;
	int strength() const;
	int gridIndex() const;
	bool pitchBends() const;
	std::vector<MidiFileNote> notesToAdd() const;
	std::vector<std::vector<PitchBendPoint>> curvesToAdd() const;

	static bool canSingToNotes( SampleClip* clip );
	static void addSingToNotesAction( QMenu* menu, SampleClip* clip, QWidget* parent );
	//! Returns the clip's open window, else starts the analysis (or shows the
	//! running one) and returns nullptr: the window opens when the analysis ends.
	static SingToNotesWindow* startSingToNotes( SampleClip* clip, QWidget* parent );
	//! The progress window of the clip's running analysis, or nullptr.
	static QWidget* analysisWindow( SampleClip* clip );
	//! The clip's window that has not added its track yet, or nullptr.
	static SingToNotesWindow* windowOf( SampleClip* clip );
	//! The grid of combo index `index` in beats (quarter notes); 0.0 outside 0..10.
	static double gridBeats( int index );

public slots:
	void addTrack();

protected:
	void closeEvent( QCloseEvent* event ) override;

private:
	QLabel* m_notesLabel;
	QLabel* m_messageLabel;
	QLabel* m_strengthLabel;
	QSlider* m_strengthSlider;
	QComboBox* m_gridBox;
	QCheckBox* m_bendBox;
	QPushButton* m_addButton;

	std::vector<MidiFileNote> m_notes;
	std::vector<std::vector<PitchBendPoint>> m_curves;
	QString m_trackName;
	//! This window's track has already been added to the song.
	bool m_added;
};

} // namespace gui
} // namespace lmms

#endif // LMMS_SING_TO_NOTES_WINDOW_H
