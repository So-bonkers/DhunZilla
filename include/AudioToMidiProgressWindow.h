/*
 * AudioToMidiProgressWindow.h - the window of one audio-to-MIDI transcription
 *                               job and the "Audio to MIDI" item of a sample
 *                               clip's context menu that starts such a job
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

#ifndef LMMS_AUDIO_TO_MIDI_PROGRESS_WINDOW_H
#define LMMS_AUDIO_TO_MIDI_PROGRESS_WINDOW_H

#include "SidecarProgressWindow.h"
#include "lmms_export.h"

// Forward declaration of the Qt class on purpose outside namespace lmms: inside
// it it would shadow the real one in every translation unit that includes this
// header.
class QMenu;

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
		runs, and a way out.

	`Audio to MIDI` in a sample clip's context menu starts the ai::TranscribeJob
	for that clip's sample file and opens this window; the job does everything
	else, including adding the instrument track and the mixer channel its notes
	arrived in. The window is never modal, owns its job, changes nothing about the
	clip the transcription was started for, and never destroys itself.

	Every window rule that is not a transcription - its own non-modal window next
	to its parent, its percent line, its error line and its one Cancel button, the
	one way a job is taken over and let go of, and this machine's sidecar port -
	is SidecarProgressWindow's and is not copied here. A transcription has no
	steps to name and nothing to start by hand, so this window is built as
	`Form::CancelOnly` and owns nothing beyond its job.
*/
class LMMS_EXPORT AudioToMidiProgressWindow : public SidecarProgressWindow
{
	Q_OBJECT

public:
	//! Takes ownership of `job`, which becomes a child of the window; a null
	//! `job` is legal and the window then only ever shows an error.
	AudioToMidiProgressWindow( ai::TranscribeJob* job, QWidget* parent = nullptr );

	//! The one "Audio to MIDI" item of `menu`, enabled exactly when that clip can
	//! be transcribed; adding it starts nothing, triggering it starts the job.
	static void addAudioToMidiAction( QMenu* menu, SampleClip* clip, QWidget* parent );
	//! The visible window of `clip`'s job, or nullptr for a clip that cannot be
	//! transcribed.
	static AudioToMidiProgressWindow* startAudioToMidi( SampleClip* clip,
		QWidget* parent );
};

} // namespace gui
} // namespace lmms

#endif // LMMS_AUDIO_TO_MIDI_PROGRESS_WINDOW_H
