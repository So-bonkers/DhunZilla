/*
 * SplitAndTranscribeWindow.cpp - implementation of the "Split and transcribe" window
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

#include "SplitAndTranscribeWindow.h"

#include <QAction>
#include <QCheckBox>
#include <QMenu>
#include <QVBoxLayout>

#include "PathUtil.h"
#include "SampleClip.h"
#include "StemSplitJob.h"
#include "StemSplitProgressWindow.h"
#include "TranscribeJob.h"

namespace lmms::gui
{

namespace
{

//! Job timeout of the split, in milliseconds - one hour, as "Split stems".
constexpr int splitJobTimeoutMs = 3600000;

} // namespace

SplitAndTranscribeWindow::SplitAndTranscribeWindow( SampleClip* clip, QWidget* parent ) :
	SidecarProgressWindow( tr( "Split and transcribe" ), parent ),
	m_clip( clip ),
	m_n( 0 ),
	m_port( 0 )
{
	// The four boxes go to the top of the base's layout, in stem order; the
	// names are the sidecar's own and so are not translated.
	auto vbox = qobject_cast<QVBoxLayout*>( layout() );
	const QStringList names = stemNames();
	for( int i = 0; i < names.size(); ++i )
	{
		auto box = new QCheckBox( names[i], this );
		// Only the bass is a single line, the one part Basic Pitch transcribes
		// well on its own.
		box->setChecked( names[i] == QLatin1String( "bass" ) );
		m_boxes.append( box );
		if( vbox )
		{
			vbox->insertWidget( i, box );
		}
	}

	connect( this, &SidecarProgressWindow::startRequested, this, &SplitAndTranscribeWindow::start );
	if( clip )
	{
		connect( clip, &QObject::destroyed, this, &SidecarProgressWindow::cancel );
	}
}

QStringList SplitAndTranscribeWindow::stemNames()
{
	return { QStringLiteral( "bass" ), QStringLiteral( "drums" ),
		QStringLiteral( "other" ), QStringLiteral( "vocals" ) };
}

std::optional<std::pair<double, double>> SplitAndTranscribeWindow::stemPitchRange( const QString& stem )
{
	// Which band each stem actually lives in, so that the transcriber is not
	// left searching its whole range for a bass line. The names are the
	// sidecar's own and are compared exactly; every other name - and the
	// unpitched `drums` and the too-wide `other` - is asked for no band.
	if( stem == QLatin1String( "bass" ) )
	{
		return std::pair<double, double>( 30.0, 400.0 );
	}
	if( stem == QLatin1String( "vocals" ) )
	{
		return std::pair<double, double>( 75.0, 1100.0 );
	}
	return std::nullopt;
}

QCheckBox* SplitAndTranscribeWindow::stemBox( const QString& stem ) const
{
	const int index = stemNames().indexOf( stem );
	return index < 0 ? nullptr : m_boxes.at( index );
}

SampleClip* SplitAndTranscribeWindow::clip() const
{
	return m_clip;
}

void SplitAndTranscribeWindow::addSplitAndTranscribeAction( QMenu* menu, SampleClip* clip,
	QWidget* parent )
{
	if( !menu )
	{
		return;
	}
	// There even when it cannot be used; adding it, like triggering it, starts
	// no job - the user chooses the stems first.
	QAction* action = menu->addAction( tr( "Split and transcribe" ) );
	action->setEnabled( StemSplitProgressWindow::canSplitStems( clip ) );
	QObject::connect( action, &QAction::triggered, menu,
		[clip, parent]() { openSplitAndTranscribe( clip, parent ); } );
}

SplitAndTranscribeWindow* SplitAndTranscribeWindow::openSplitAndTranscribe( SampleClip* clip,
	QWidget* parent )
{
	if( !StemSplitProgressWindow::canSplitStems( clip ) )
	{
		return nullptr;
	}
	if( parent )
	{
		const auto windows = parent->findChildren<SplitAndTranscribeWindow*>(
			QString(), Qt::FindDirectChildrenOnly );
		for( SplitAndTranscribeWindow* window : windows )
		{
			if( window->clip() == clip )
			{
				window->openOrRaise();
				return window;
			}
		}
	}
	auto window = new SplitAndTranscribeWindow( clip, parent );
	window->openOrRaise();
	return window;
}

void SplitAndTranscribeWindow::start()
{
	if( hasJob() )
	{
		return;
	}
	if( !StemSplitProgressWindow::canSplitStems( clip() ) )
	{
		return;
	}
	int port = 0;
	if( !aiSidecarPort( &port ) )
	{
		showFailure( tr( "no AI sidecar port set (LMMS_AI_SIDECAR_PORT)" ) );
		return;
	}

	// The port and the boxes are read here, once, for the whole chain.
	m_port = port;
	m_todo.clear();
	const QStringList names = stemNames();
	for( int i = 0; i < names.size(); ++i )
	{
		if( m_boxes.at( i )->isChecked() )
		{
			m_todo.append( names[i] );
		}
	}
	m_n = m_todo.size();
	m_stems.clear();

	showFailure( QString() );
	setStepText( tr( "Splitting stems..." ) );
	updatePercent( 0 );

	auto job = new ai::StemSplitJob( m_port, PathUtil::toAbsolute( m_clip->sampleFile() ) );
	job->setJobTimeout( splitJobTimeoutMs );
	m_splitJob = job;
	adoptJob( job );
	// After adoptJob(), so that this message is the one left on the line.
	connect( job, &ai::StemSplitJob::failed, this, [this]( const QString& message )
		{
			failChain( QStringLiteral( "split stems: %1" ).arg( message ) );
		} );
	job->start();
}

void SplitAndTranscribeWindow::jobFinished( int result )
{
	if( m_splitJob )
	{
		// After the split: its stems, and the "Split stems" mute rule.
		m_stems = m_splitJob->stems();
		m_splitJob = nullptr;
		if( result >= 1 && m_clip )
		{
			m_clip->setMuted( true );
		}
	}
	letGoOfJob();
	nextStep();
}

void SplitAndTranscribeWindow::failChain( const QString& message )
{
	showFailure( message );
	m_splitJob = nullptr;
	letGoOfJob();
}

void SplitAndTranscribeWindow::nextStep()
{
	if( m_todo.isEmpty() )
	{
		// The clean end.
		hide();
		return;
	}
	const QString stem = m_todo.takeFirst();
	const StemBundleEntry* entry = nullptr;
	for( const StemBundleEntry& candidate : m_stems )
	{
		if( candidate.name == stem )
		{
			entry = &candidate;
			break;
		}
	}
	if( !entry )
	{
		failChain( QStringLiteral( "transcribe %1: the split produced no stem named %1" ).arg( stem ) );
		return;
	}

	const int k = m_n - m_todo.size();
	setStepText( QStringLiteral( "Transcribing %1 (%2 of %3)..." ).arg( stem ).arg( k ).arg( m_n ) );
	updatePercent( 0 );
	auto job = new ai::TranscribeJob( m_port, entry->filePath );
	// The band of this stem, before the job is started: a stem with no band of
	// its own is never given one, so its submit carries no "opts" at all.
	if( const auto range = stemPitchRange( stem ) )
	{
		job->setPitchRange( range->first, range->second );
	}
	adoptJob( job );
	connect( job, &ai::TranscribeJob::failed, this, [this, stem]( const QString& message )
		{
			failChain( QStringLiteral( "transcribe %1: %2" ).arg( stem, message ) );
		} );
	job->start();
}

} // namespace lmms::gui
