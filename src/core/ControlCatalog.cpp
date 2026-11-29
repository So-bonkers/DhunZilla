/*
 * ControlCatalog.cpp - read every automatable control of a song (its own
 *                      models, its tracks' models and the mixer channels'
 *                      models) as one JSON list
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

#include "ControlCatalog.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "AutomatableModel.h"
#include "ComboBoxModel.h"
#include "Engine.h"
#include "Mixer.h"
#include "Song.h"
#include "Track.h"


namespace lmms
{


namespace
{

//! A float number of the catalog rounded to 6 decimals, so that one model
//! always gives the same text - a step of 0.001f comes out as "0.001" and not
//! as "0.0010000000474974513".
double roundedFloat( const float value )
{
	return qRound64( static_cast<double>( value ) * 1000000.0 ) / 1000000.0;
}


//! One model as one catalog entry. The kind is decided by qobject_cast in the
//! order combo, bool, int, float - a ComboBoxModel is an IntModel and a
//! BoolModel an IntModel too, so the specific classes have to be asked first,
//! and every FloatModel subclass (a TempoSyncKnobModel too) comes out float.
void appendModelEntry( QJsonArray& catalog, const QString& scope,
	const QString& owner, AutomatableModel* model )
{
	const auto* combo = qobject_cast<const ComboBoxModel*>( model );
	const auto* boolean = qobject_cast<const BoolModel*>( model );
	const auto* integer = qobject_cast<const IntModel*>( model );
	const auto* floating = qobject_cast<const FloatModel*>( model );

	QJsonObject entry;
	entry["scope"] = scope;
	entry["owner"] = owner;
	// The display name verbatim, empty or not - a model without a name is
	// still a control the session can move.
	entry["name"] = model->displayName();

	if( combo != nullptr )
	{
		// A combo ranges over its item indices: addItem re-ranges the
		// model to 0..size()-1, an empty one still holds the 0..0 it was
		// constructed with - never -1.
		entry["kind"] = QStringLiteral("combo");
		entry["min"] = combo->minValue();
		entry["max"] = combo->maxValue();
		entry["step"] = combo->step<int>();
		entry["value"] = combo->value();
		entry["default"] = combo->initValue();
		QJsonArray options;
		for( int i = 0; i < combo->size(); ++i )
		{
			options.append( combo->itemText( i ) );
		}
		entry["options"] = options;
	}
	else if( boolean != nullptr )
	{
		// A BoolModel is an IntModel over false..true built with step 1;
		// all its numbers are reported as booleans, its step included.
		entry["kind"] = QStringLiteral("bool");
		entry["min"] = boolean->minValue();
		entry["max"] = boolean->maxValue();
		entry["step"] = boolean->step<bool>();
		entry["value"] = boolean->value();
		entry["default"] = boolean->initValue();
	}
	else if( integer != nullptr )
	{
		entry["kind"] = QStringLiteral("int");
		entry["min"] = integer->minValue();
		entry["max"] = integer->maxValue();
		entry["step"] = integer->step<int>();
		entry["value"] = integer->value();
		entry["default"] = integer->initValue();
	}
	else if( floating != nullptr )
	{
		entry["kind"] = QStringLiteral("float");
		entry["min"] = roundedFloat( floating->minValue() );
		entry["max"] = roundedFloat( floating->maxValue() );
		entry["step"] = roundedFloat( floating->step<float>() );
		entry["value"] = roundedFloat( floating->value() );
		entry["default"] = roundedFloat( floating->initValue() );
	}
	else
	{
		// Nothing concrete in LMMS is an AutomatableModel without being
		// one of the four kinds above; an entry without a kind would be a
		// lie, so an unknown model is left out instead.
		return;
	}

	catalog.append( entry );
}


//! The automatable direct children of one owner, in QObject::children() order
//! - construction order. Never recurses: a model under a clip, an instrument,
//! a plugin or an effect chain is not a direct child and stays out.
void appendOwnerEntries( QJsonArray& catalog, const QObject* owner,
	const QString& scope, const QString& ownerName )
{
	if( owner == nullptr )
	{
		return;
	}
	for( QObject* child : owner->children() )
	{
		if( auto* model = qobject_cast<AutomatableModel*>( child ) )
		{
			appendModelEntry( catalog, scope, ownerName, model );
		}
	}
}

} // namespace


QString controlCatalogJson( Song* song )
{
	QJsonArray catalog;

	if( song != nullptr )
	{
		// The song's own models as they were constructed - a name-free
		// list: a model made as a direct child of the song belongs here too.
		appendOwnerEntries( catalog, song, QStringLiteral("song"),
			QStringLiteral("song") );

		for( Track* track : song->tracks() )
		{
			appendOwnerEntries( catalog, track, QStringLiteral("track"),
				track->name() );
		}

		// A MixerChannel is a ThreadableJob, not a Model, so its models are
		// children of the mixer and are walked explicitly here - in volume,
		// mute, solo order, which is not their children() order.
		Mixer* mixer = Engine::mixer();
		if( mixer != nullptr )
		{
			for( int i = 0; i < static_cast<int>( mixer->numChannels() ); ++i )
			{
				MixerChannel* channel = mixer->mixerChannel( i );
				if( channel == nullptr )
				{
					continue;
				}
				appendModelEntry( catalog, QStringLiteral("mixer"),
					channel->m_name, &channel->m_volumeModel );
				appendModelEntry( catalog, QStringLiteral("mixer"),
					channel->m_name, &channel->m_muteModel );
				appendModelEntry( catalog, QStringLiteral("mixer"),
					channel->m_name, &channel->m_soloModel );
			}
		}
	}

	return QString::fromUtf8(
		QJsonDocument( catalog ).toJson( QJsonDocument::Compact ) );
}


} // namespace lmms
