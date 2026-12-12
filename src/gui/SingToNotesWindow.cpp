/*
 * SingToNotesWindow.cpp - implementation of the sung notes window and of the
 *                        sample clip's "Sing to notes" context-menu item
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

#include "SingToNotesWindow.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

#include <QAction>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QSlider>
#include <QVBoxLayout>

#include "Engine.h"
#include "EstimatePitchTrack.h"
#include "NoteImport.h"
#include "NoteVelocitiesFromLoudness.h"
#include "NotesFromPitchTrack.h"
#include "QuantizeMidiNotes.h"
#include "Sample.h"
#include "SampleClip.h"
#include "Song.h"

namespace lmms::gui
{

namespace
{

//! At most this much audio is measured, in seconds at the sample's own rate.
constexpr int MaxAnalyseSeconds = 30;

//! The window each clip has open (not yet added); see startSingToNotes().
std::map<SampleClip*, QPointer<SingToNotesWindow>>& windows()
{
	static std::map<SampleClip*, QPointer<SingToNotesWindow>> s_windows;
	return s_windows;
}

} // namespace

SingToNotesWindow::SingToNotesWindow( const std::vector<MidiFileNote>& notes,
	const std::vector<std::vector<PitchBendPoint>>& curves,
	const QString& trackName, QWidget* parent ) :
	QWidget( parent ),
	m_notes( notes ),
	m_curves( curves ),
	m_trackName( trackName ),
	m_added( false )
{
	setWindowTitle( tr( "Sing to notes" ) );
	// Its own window next to its parent, and never modal.
	setWindowFlags( Qt::Window );

	auto layout = new QVBoxLayout( this );
	m_notesLabel = new QLabel( this );
	m_messageLabel = new QLabel( this );
	m_strengthLabel = new QLabel( this );
	m_strengthSlider = new QSlider( Qt::Horizontal, this );
	m_strengthSlider->setRange( 0, 100 );
	m_strengthSlider->setValue( 0 );
	m_gridBox = new QComboBox( this );
	m_gridBox->addItem( tr( "1/4 beat" ) );
	m_gridBox->addItem( tr( "1/8 beat" ) );
	m_gridBox->addItem( tr( "1/16 beat" ) );
	m_gridBox->setCurrentIndex( 2 );
	m_bendBox = new QCheckBox( tr( "Pitch bends" ), this );
	m_bendBox->setChecked( false );
	m_addButton = new QPushButton( tr( "Add track" ), this );
	layout->addWidget( m_notesLabel );
	layout->addWidget( m_messageLabel );
	layout->addWidget( m_strengthLabel );
	layout->addWidget( m_strengthSlider );
	layout->addWidget( m_gridBox );
	layout->addWidget( m_bendBox );
	layout->addWidget( m_addButton );

	m_strengthLabel->setText( tr( "Quantize: %1%" ).arg( m_strengthSlider->value() ) );
	connect( m_strengthSlider, &QSlider::valueChanged, this, [this]( int value )
	{
		m_strengthLabel->setText( tr( "Quantize: %1%" ).arg( value ) );
	} );
	connect( m_addButton, &QPushButton::clicked, this, &SingToNotesWindow::addTrack );

	if( m_notes.empty() )
	{
		m_messageLabel->setText( tr( "No notes found." ) );
		m_addButton->setEnabled( false );
	}
	else
	{
		m_notesLabel->setText( tr( "Notes: %1" ).arg( int( m_notes.size() ) ) );
	}
}

QString SingToNotesWindow::notesText() const { return m_notesLabel->text(); }
QString SingToNotesWindow::messageText() const { return m_messageLabel->text(); }
QString SingToNotesWindow::strengthText() const { return m_strengthLabel->text(); }
QString SingToNotesWindow::trackName() const { return m_trackName; }
bool SingToNotesWindow::hasNotes() const { return !m_notes.empty(); }
int SingToNotesWindow::strength() const { return m_strengthSlider->value(); }
int SingToNotesWindow::gridIndex() const { return m_gridBox->currentIndex(); }
bool SingToNotesWindow::pitchBends() const { return m_bendBox->isChecked(); }

std::vector<MidiFileNote> SingToNotesWindow::notesToAdd() const
{
	constexpr double grids[3] = { 0.25, 0.125, 0.0625 };
	const int index = std::clamp( gridIndex(), 0, 2 );
	const auto quantized = quantizeNotes( m_notes,
		double( Engine::getSong()->getTempo() ), grids[index],
		double( strength() ) / 100.0 );
	return quantized ? *quantized : std::vector<MidiFileNote>();
}

std::vector<std::vector<PitchBendPoint>> SingToNotesWindow::curvesToAdd() const
{
	return pitchBends() ? m_curves : std::vector<std::vector<PitchBendPoint>>();
}

bool SingToNotesWindow::canSingToNotes( SampleClip* clip )
{
	// Whether the audio holds notes is not a reason to disable the item.
	return clip != nullptr
		&& !clip->sampleFile().isEmpty()
		&& clip->sampleLength() != 0;
}

void SingToNotesWindow::addSingToNotesAction( QMenu* menu, SampleClip* clip,
	QWidget* parent )
{
	if( !menu )
	{
		return;
	}

	// The item is there even when it cannot be used; adding it measures
	// nothing and opens no window.
	QAction* action = menu->addAction( tr( "Sing to notes" ) );
	action->setEnabled( canSingToNotes( clip ) );
	QObject::connect( action, &QAction::triggered, menu,
		[clip, parent]() { startSingToNotes( clip, parent ); } );
}

SingToNotesWindow* SingToNotesWindow::startSingToNotes( SampleClip* clip,
	QWidget* parent )
{
	if( !canSingToNotes( clip ) )
	{
		return nullptr;
	}

	// One window per clip, until it has added its track.
	const auto existing = windows().find( clip );
	if( existing != windows().end() )
	{
		if( existing->second )
		{
			existing->second->show();
			existing->second->raise();
			return existing->second;
		}
		windows().erase( existing );
	}

	// The audible range of the sample, as SampleTrack::play maps it.
	const Sample& sample = clip->sample();
	const int rate = sample.sampleRate();
	const f_cnt_t size = sample.sampleSize();
	const SampleFrame* data = sample.data();
	const double framesPerTick = double( Engine::framesPerTick( rate ) );
	const int offset = clip->startTimeOffset().getTicks();
	const f_cnt_t first = std::min( size,
		f_cnt_t( std::max( 0, -offset ) * framesPerTick ) );
	const double endFrames = std::max( 0.0,
		( clip->length().getTicks() - offset ) * framesPerTick );
	const f_cnt_t end = std::clamp( f_cnt_t( endFrames ), first, size );

	// The first sound: -60 dBFS on either channel.
	f_cnt_t sound = end;
	for( f_cnt_t i = first; i < end; ++i )
	{
		if( std::abs( data[i][0] ) >= 1.0f / 1024.0f
			|| std::abs( data[i][1] ) >= 1.0f / 1024.0f )
		{
			sound = i;
			break;
		}
	}

	std::vector<MidiFileNote> notes;
	std::vector<std::vector<PitchBendPoint>> curves;
	if( sound < end )
	{
		const f_cnt_t frames = std::min( end - sound,
			f_cnt_t( MaxAnalyseSeconds ) * f_cnt_t( rate ) );
		const auto track = estimatePitchTrack( data + sound, frames, rate );
		if( track )
		{
			notes = notesFromPitchTrack( *track, 100.0, 0.05, 0.05 );
			curves = pitchBendCurves( *track, notes );
			const auto velocities = noteVelocitiesFromLoudness(
				data + sound, frames, rate, notes );
			if( velocities && velocities->size() == notes.size() )
			{
				for( std::size_t i = 0; i < notes.size(); ++i )
				{
					notes[i].velocity = ( *velocities )[i];
				}
			}

			// Into song seconds; the curves stay relative to their notes.
			const double ticksPerSecond = double( DefaultTicksPerBar )
				* double( Engine::getSong()->getTempo() ) / 240.0;
			const double shift
				= double( clip->startPosition().getTicks() + std::max( 0, offset ) )
					/ ticksPerSecond
				+ double( sound - first ) / rate;
			for( auto& note : notes )
			{
				note.start += shift;
			}
		}
	}

	auto window = new SingToNotesWindow( notes, curves,
		clip->getName() + " (sung)", parent );
	windows()[clip] = window;
	// The window goes away with its clip, which includes a cleared song.
	QObject::connect( clip, &QObject::destroyed, window, &QObject::deleteLater );
	QObject::connect( clip, &QObject::destroyed, window,
		[clip]() { windows().erase( clip ); } );
	window->show();
	return window;
}

void SingToNotesWindow::addTrack()
{
	if( m_notes.empty() || m_added )
	{
		return;
	}

	if( !addNoteTrack( notesToAdd(), trackName(), Engine::getSong(), nullptr,
			curvesToAdd() ) )
	{
		return;
	}

	m_added = true;
	m_addButton->setEnabled( false );
	// The next "Sing to notes" on that clip measures again.
	for( auto it = windows().begin(); it != windows().end(); )
	{
		it = ( it->second == this ) ? windows().erase( it ) : std::next( it );
	}
	hide();
}

void SingToNotesWindow::closeEvent( QCloseEvent* event )
{
	// Closing is hiding: the window stays alive and keeps its notes.
	hide();
	event->accept();
}

} // namespace lmms::gui
