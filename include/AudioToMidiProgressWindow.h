/*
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
 */

#ifndef LMMS_AUDIO_TO_MIDI_PROGRESS_WINDOW_H
#define LMMS_AUDIO_TO_MIDI_PROGRESS_WINDOW_H

#include <QString>
#include <QWidget>
#include "lmms_export.h"

// Forward-declared outside namespace lmms: inside it these would shadow the real
// Qt classes in every translation unit including this header.
class QLabel;
class QMenu;
class QPushButton;

namespace lmms
{
class SampleClip;
namespace ai
{
class TranscribeJob;
} // namespace ai

namespace gui
{

/*!
	\brief The one visible half of a transcription: what the job reports while it
		runs, and a way out - one percent line, one error line and a Cancel button.
		`Audio to MIDI` in a sample clip's context menu starts the ai::TranscribeJob
		and opens this window; the job does everything else, including adding the
		instrument track and the mixer channel its notes arrived in. The window is
		never modal, owns its job, changes nothing about the clip the transcription
		was started for, and never destroys itself: on Cancel, on closing and on a
		finished job it hides and lets go of the job through deleteLater(), because
		a request may still be out inside the sidecar client.
*/
class LMMS_EXPORT AudioToMidiProgressWindow : public QWidget
{
	Q_OBJECT

public:
	//! Takes ownership of `job`, which becomes a child of the window; a null
	//! `job` is legal and the window then only ever shows an error.
	AudioToMidiProgressWindow( ai::TranscribeJob* job, QWidget* parent = nullptr );

	QString percentText() const; // the one percent line, as the user sees it
	QString errorText() const; // the error line, empty until something failed
	bool hasJob() const; // until Cancel, closing or a finished job

	//! The one "Audio to MIDI" item of `menu`, enabled exactly when that clip can
	//! be transcribed; adding it starts nothing, triggering it starts the job.
	static void addAudioToMidiAction( QMenu* menu, SampleClip* clip, QWidget* parent );
	//! The visible window of `clip`'s job, or nullptr for a clip that cannot be
	//! transcribed.
	static AudioToMidiProgressWindow* startAudioToMidi( SampleClip* clip,
		QWidget* parent );

public slots:
	void updatePercent( int percent );
	void showFailure( const QString& error );
	void jobFinished( int tracks ); //! the job is over, its track in the song
	void cancel();

protected:
	void closeEvent( QCloseEvent* event ) override;

private:
	//! Stops listening to the job, stops its polling and lets the event loop
	//! destroy it; does nothing when there is no job any more.
	void letGoOfJob();

	QLabel* m_percentLabel;
	QLabel* m_errorLabel;
	QPushButton* m_cancelButton;
	ai::TranscribeJob* m_job;
};

} // namespace gui
} // namespace lmms

#endif // LMMS_AUDIO_TO_MIDI_PROGRESS_WINDOW_H
