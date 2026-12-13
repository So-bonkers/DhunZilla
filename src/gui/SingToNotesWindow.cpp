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
#include <atomic>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>

#include <QAction>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QLabel>
#include <QMenu>
#include <QElapsedTimer>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QThreadPool>
#include <QTimer>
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

//! The window each clip has open (not yet added); see startSingToNotes().
std::map<SampleClip*, QPointer<SingToNotesWindow>>& windows()
{
	static std::map<SampleClip*, QPointer<SingToNotesWindow>> s_windows;
	return s_windows;
}

//! The progress window each clip's running analysis has.
std::map<SampleClip*, QPointer<QWidget>>& analyses()
{
	static std::map<SampleClip*, QPointer<QWidget>> s_analyses;
	return s_analyses;
}

//! What the worker fills; the flag is the last thing it writes.
struct AnalysisResult
{
	std::vector<MidiFileNote> notes;
	std::vector<std::vector<PitchBendPoint>> curves;
	f_cnt_t sound = 0;
	std::atomic<bool> done{ false };
};

//! The progress window: "Analysing... N s", a busy bar and Cancel.
class AnalysisProgress : public QWidget
{
public:
	AnalysisProgress( SampleClip* clip, QWidget* parent, std::function<void()> onDone,
		std::shared_ptr<AnalysisResult> result ) :
		QWidget( parent ),
		m_clip( clip ),
		m_onDone( std::move( onDone ) ),
		m_result( std::move( result ) ),
		m_timer( new QTimer( this ) )
	{
		setWindowTitle( SingToNotesWindow::tr( "Sing to notes" ) );
		setWindowFlags( Qt::Window );
		auto layout = new QVBoxLayout( this );
		m_label = new QLabel( SingToNotesWindow::tr( "Analysing... %1 s" ).arg( 0 ), this );
		auto bar = new QProgressBar( this );
		bar->setRange( 0, 0 );
		auto cancel = new QPushButton( SingToNotesWindow::tr( "Cancel" ), this );
		layout->addWidget( m_label );
		layout->addWidget( bar );
		layout->addWidget( cancel );
		connect( cancel, &QPushButton::clicked, this, [this]() { finish(); } );
		m_elapsed.start();
		m_timer->setInterval( 50 );
		connect( m_timer, &QTimer::timeout, this, [this]() { tick(); } );
		m_timer->start();
	}

	//! Leaves the registry, stops the timer and goes away; safe to call twice.
	void finish()
	{
		m_timer->stop();
		const auto it = analyses().find( m_clip );
		if( it != analyses().end() && it->second == this )
		{
			analyses().erase( it );
		}
		hide();
		deleteLater();
	}

protected:
	void closeEvent( QCloseEvent* event ) override
	{
		finish();
		event->accept();
	}

private:
	void tick()
	{
		m_label->setText( SingToNotesWindow::tr( "Analysing... %1 s" )
			.arg( int( m_elapsed.elapsed() / 1000 ) ) );
		if( m_result->done.load( std::memory_order_acquire ) )
		{
			finish();
			m_onDone();
		}
	}

	SampleClip* m_clip;
	std::function<void()> m_onDone;
	std::shared_ptr<AnalysisResult> m_result;
	QTimer* m_timer;
	QLabel* m_label;
	QElapsedTimer m_elapsed;
};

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
	m_gridBox->addItem( tr( "1/4" ) );
	m_gridBox->addItem( tr( "1/8" ) );
	m_gridBox->addItem( tr( "1/16" ) );
	m_gridBox->addItem( tr( "1/32" ) );
	m_gridBox->addItem( tr( "1/64" ) );
	m_gridBox->addItem( tr( "1/4T" ) );
	m_gridBox->addItem( tr( "1/8T" ) );
	m_gridBox->addItem( tr( "1/16T" ) );
	m_gridBox->addItem( tr( "5 per beat" ) );
	m_gridBox->addItem( tr( "7 per beat" ) );
	m_gridBox->addItem( tr( "9 per beat" ) );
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
	const auto quantized = quantizeNotes( m_notes,
		double( Engine::getSong()->getTempo() ), gridBeats( gridIndex() ),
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

double SingToNotesWindow::gridBeats( int index )
{
	switch( index )
	{
		case 0: return 1.0;
		case 1: return 0.5;
		case 2: return 0.25;
		case 3: return 0.125;
		case 4: return 0.0625;
		case 5: return 2.0 / 3.0;
		case 6: return 1.0 / 3.0;
		case 7: return 1.0 / 6.0;
		case 8: return 1.0 / 5.0;
		case 9: return 1.0 / 7.0;
		case 10: return 1.0 / 9.0;
		default: return 0.0;
	}
}

QWidget* SingToNotesWindow::analysisWindow( SampleClip* clip )
{
	const auto it = analyses().find( clip );
	if( clip == nullptr || it == analyses().end() )
	{
		return nullptr;
	}
	if( !it->second )
	{
		analyses().erase( it );
		return nullptr;
	}
	return it->second;
}

SingToNotesWindow* SingToNotesWindow::windowOf( SampleClip* clip )
{
	const auto it = windows().find( clip );
	if( clip == nullptr || it == windows().end() )
	{
		return nullptr;
	}
	if( !it->second )
	{
		windows().erase( it );
		return nullptr;
	}
	return it->second;
}

SingToNotesWindow* SingToNotesWindow::startSingToNotes( SampleClip* clip,
	QWidget* parent )
{
	if( !canSingToNotes( clip ) )
	{
		return nullptr;
	}

	// One window per clip, until it has added its track.
	if( SingToNotesWindow* existing = windowOf( clip ) )
	{
		existing->show();
		existing->raise();
		return existing;
	}

	// One analysis per clip while it runs.
	if( QWidget* running = analysisWindow( clip ) )
	{
		running->show();
		running->raise();
		return nullptr;
	}

	// Everything the clip and the song say is read now, on the GUI thread; the
	// audible range of the sample, as SampleTrack::play maps it.
	const Sample& sample = clip->sample();
	const std::shared_ptr<const SampleBuffer> buffer = sample.shareBuffer();
	const int rate = sample.sampleRate();
	const f_cnt_t size = sample.sampleSize();
	const double framesPerTick = double( Engine::framesPerTick( rate ) );
	const int offset = clip->startTimeOffset().getTicks();
	const f_cnt_t first = std::min( size,
		f_cnt_t( std::max( 0, -offset ) * framesPerTick ) );
	const double endFrames = std::max( 0.0,
		( clip->length().getTicks() - offset ) * framesPerTick );
	const f_cnt_t end = std::clamp( f_cnt_t( endFrames ), first, size );
	const double ticksPerSecond = double( DefaultTicksPerBar )
		* double( Engine::getSong()->getTempo() ) / 240.0;
	const int clipTicks = clip->startPosition().getTicks() + std::max( 0, offset );
	const QString trackName = clip->getName() + " (sung)";

	auto result = std::make_shared<AnalysisResult>();
	const QPointer<SampleClip> guard( clip );

	// Back on the GUI thread, the analysis is over: open the window.
	auto onDone = [result, guard, clip, parent, first, rate, clipTicks, ticksPerSecond, trackName]()
	{
		if( !guard )
		{
			return;
		}
		// Into song seconds; the curves stay relative to their notes.
		const double shift = double( clipTicks ) / ticksPerSecond
			+ double( result->sound - first ) / rate;
		for( auto& note : result->notes )
		{
			note.start += shift;
		}
		auto window = new SingToNotesWindow( result->notes, result->curves,
			trackName, parent );
		windows()[clip] = window;
		// The window goes away with its clip, which includes a cleared song.
		QObject::connect( clip, &QObject::destroyed, window, &QObject::deleteLater );
		QObject::connect( clip, &QObject::destroyed, window,
			[clip]() { windows().erase( clip ); } );
		window->show();
	};

	auto progress = new AnalysisProgress( clip, parent, onDone, result );
	analyses()[clip] = progress;
	// A deleted clip (or cleared song) ends the analysis like Cancel does.
	QObject::connect( clip, &QObject::destroyed, progress,
		[progress]() { progress->finish(); } );
	progress->show();

	QThreadPool::globalInstance()->start( [buffer, first, end, rate, result]()
	{
		const SampleFrame* data = buffer->data();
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
		result->sound = sound;

		if( sound < end )
		{
			const f_cnt_t frames = end - sound;
			const auto track = estimatePitchTrack( data + sound, frames, rate );
			if( track )
			{
				result->notes = notesFromPitchTrack( *track, 100.0, 0.05, 0.05 );
				result->curves = pitchBendCurves( *track, result->notes );
				const auto velocities = noteVelocitiesFromLoudness(
					data + sound, frames, rate, result->notes );
				if( velocities && velocities->size() == result->notes.size() )
				{
					for( std::size_t i = 0; i < result->notes.size(); ++i )
					{
						result->notes[i].velocity = ( *velocities )[i];
					}
				}
			}
		}
		result->done.store( true, std::memory_order_release );
	} );
	return nullptr;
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
