/*
 * CopilotContext.cpp - the song as one compact, deterministic JSON document for
 *                      the copilot, cut down to a token budget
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

#include "CopilotContext.h"

#include <algorithm>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

#include "AutomatableModel.h"
#include "ComboBoxModel.h"
#include "DummyEffect.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectControls.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "ProjectSummary.h"
#include "SampleTrack.h"
#include "Song.h"
#include "Track.h"

namespace lmms {

int estimateCopilotTokens(const QByteArray& utf8)
{
	return (utf8.size() + 3) / 4;
}

namespace {

//! The names of the cut steps in the order they are applied.
const char* const CutStepNames[] = {"parameters:unnamed", "parameters:all",
	"clips:unnamed", "clips:all"};
constexpr int NumCutSteps = 4;


//! A float number of a parameter rounded to 6 decimals, exactly as the control
//! catalog does it, so that one model always gives the same number - a step of
//! 0.001f comes out as 0.001 and not as 0.0010000000474974513.
double roundedFloat(const float value)
{
	return qRound64(static_cast<double>(value) * 1000000.0) / 1000000.0;
}


/**
	\brief The name an effect is reported under.

	A plugin LMMS cannot load is a DummyEffect that names itself after the key
	attribute its saved data carries (LADSPA plugins do), and otherwise after
	its dummy descriptor, "dummy". A dummy of the second kind still comes from
	the `<effect name="...">` element of the project file, so its plugin name is
	read from there - a context that just said "dummy" would name nothing.
*/
QString effectName(Effect* effect)
{
	auto* dummy = dynamic_cast<DummyEffect*>(effect);
	if (dummy != nullptr && effect->displayName() == QLatin1String("dummy"))
	{
		const QString pluginName = dummy->originalPluginData().attribute("name");
		if (!pluginName.isEmpty())
		{
			return QStringLiteral("NOT FOUND (%1)").arg(pluginName);
		}
	}
	return effect->displayName();
}


/**
	\brief The parameters of one effect: the automatable models that are direct
	children of its controls, in construction order.

	The kind is decided by qobject_cast in the order combo, bool, int, float -
	a ComboBoxModel is an IntModel and a BoolModel an IntModel too, so the
	specific classes have to be asked first. LADSPA effects keep their models
	one level deeper inside LadspaControl objects and so report no parameters
	here, which v0 accepts; anything of none of these kinds is skipped. The
	effect's own "Effect enabled", "Wet/Dry mix" and "Decay" models are children
	of the effect and not of its controls, so they are no parameters either.
*/
QJsonArray parametersJson(Effect* effect)
{
	QJsonArray parameters;
	EffectControls* controls = effect->controls();
	if (controls == nullptr)
	{
		return parameters;
	}

	for (QObject* child : controls->children())
	{
		auto* model = qobject_cast<AutomatableModel*>(child);
		if (model == nullptr)
		{
			continue;
		}

		const auto* combo = qobject_cast<const ComboBoxModel*>(model);
		const auto* boolean = qobject_cast<const BoolModel*>(model);
		const auto* integer = qobject_cast<const IntModel*>(model);
		const auto* floating = qobject_cast<const FloatModel*>(model);
		if (combo == nullptr && boolean == nullptr && integer == nullptr
			&& floating == nullptr)
		{
			continue;
		}

		QJsonObject parameter;
		parameter["name"] = model->displayName();
		if (combo != nullptr)
		{
			// The selected option's text; a combo without items has none.
			parameter["value"] = combo->currentText();
		}
		else if (boolean != nullptr)
		{
			parameter["value"] = boolean->value();
		}
		else if (integer != nullptr)
		{
			parameter["value"] = integer->value();
		}
		else
		{
			parameter["value"] = roundedFloat(floating->value());
		}
		parameters.append(parameter);
	}

	return parameters;
}


//! One effect chain: its own switch and its effects in chain order.
QJsonObject effectChainJson(const EffectChain* chain)
{
	QJsonObject chainObject;
	chainObject["enabled"] = chain->isEnabled();

	QJsonArray effectArray;
	for (Effect* effect : chain->effects())
	{
		if (effect == nullptr)
		{
			continue;
		}
		QJsonObject effectObject;
		effectObject["name"] = effectName(effect);
		effectObject["enabled"] = effect->isEnabled();
		effectObject["parameters"] = parametersJson(effect);
		effectArray.append(effectObject);
	}
	chainObject["effects"] = effectArray;

	return chainObject;
}


//! The effect chain a track plays through, or nullptr when its track type has
//! none - only sample tracks and instrument tracks own an audio bus, so a
//! pattern track has to be asked that way and never simply cast.
EffectChain* trackEffectChain(Track* track)
{
	if (auto* sampleTrack = dynamic_cast<SampleTrack*>(track))
	{
		return sampleTrack->audioBusHandle()->effects();
	}
	if (auto* instrumentTrack = dynamic_cast<InstrumentTrack*>(track))
	{
		return instrumentTrack->audioBusHandle()->effects();
	}
	return nullptr;
}


/**
	\brief The summary of the song plus the effect chains and the reserved mix
	slot - the document before any cut step is applied to it.
*/
QJsonObject fullContext(Song* song)
{
	QJsonObject document = projectSummary(song);

	// Reserved for the mix analysis of a later package; nothing here computes
	// it, so a consumer can always count on the key.
	document["mix"] = QJsonValue();

	// Entry i of "tracks" is song->tracks()[i], so the effect chain is read
	// from the same track the summary entry describes.
	QJsonArray tracks = document["tracks"].toArray();
	const auto& songTracks = song->tracks();
	for (int i = 0; i < tracks.size() && i < static_cast<int>(songTracks.size());
		++i)
	{
		EffectChain* chain = trackEffectChain(songTracks[i]);
		if (chain == nullptr)
		{
			continue;
		}
		QJsonObject trackObject = tracks.at(i).toObject();
		trackObject["effectChain"] = effectChainJson(chain);
		tracks[i] = trackObject;
	}
	document["tracks"] = tracks;

	// Entry i of "mixerChannels" is mixer channel i, master included.
	Mixer* mixer = Engine::mixer();
	QJsonArray channels = document["mixerChannels"].toArray();
	for (int i = 0; i < channels.size(); ++i)
	{
		QJsonObject channelObject = channels.at(i).toObject();
		channelObject["effectChain"] =
			effectChainJson(&mixer->mixerChannel(i)->m_fxChain);
		channels[i] = channelObject;
	}
	document["mixerChannels"] = channels;

	return document;
}


//! True when the question names this track or mixer channel entry: its name is
//! not empty and the question contains it, ignoring case.
bool entryIsNamed(const QJsonObject& entry, const QString& question)
{
	const QString name = entry["name"].toString();
	return !name.isEmpty() && question.contains(name, Qt::CaseInsensitive);
}


//! Removes the "parameters" key from every effect of this entry's chain.
void dropParameters(QJsonObject& entry)
{
	if (!entry.contains("effectChain"))
	{
		return;
	}
	QJsonObject chainObject = entry["effectChain"].toObject();
	QJsonArray effects = chainObject["effects"].toArray();
	for (int i = 0; i < effects.size(); ++i)
	{
		QJsonObject effectObject = effects.at(i).toObject();
		effectObject.remove("parameters");
		effects[i] = effectObject;
	}
	chainObject["effects"] = effects;
	entry["effectChain"] = chainObject;
}


//! Applies one of the four cut steps to the document.
void applyCutStep(QJsonObject& document, int step, const QString& question)
{
	QJsonArray tracks = document["tracks"].toArray();
	QJsonArray channels = document["mixerChannels"].toArray();

	if (step <= 2)
	{
		for (int i = 0; i < tracks.size(); ++i)
		{
			QJsonObject trackObject = tracks.at(i).toObject();
			if (step == 2 || !entryIsNamed(trackObject, question))
			{
				dropParameters(trackObject);
				tracks[i] = trackObject;
			}
		}
		for (int i = 0; i < channels.size(); ++i)
		{
			QJsonObject channelObject = channels.at(i).toObject();
			if (step == 2 || !entryIsNamed(channelObject, question))
			{
				dropParameters(channelObject);
				channels[i] = channelObject;
			}
		}
	}
	else
	{
		for (int i = 0; i < tracks.size(); ++i)
		{
			QJsonObject trackObject = tracks.at(i).toObject();
			if (step == 4 || !entryIsNamed(trackObject, question))
			{
				// clipCount stays: how many clips a track has is cheap and
				// the one clip fact a question about the song's shape needs.
				trackObject.remove("clips");
				tracks[i] = trackObject;
			}
		}
	}

	document["tracks"] = tracks;
	document["mixerChannels"] = channels;
}


} // namespace


QByteArray copilotContextJson(Song* song, int budgetTokens,
	const QString& question)
{
	if (song == nullptr)
	{
		return QByteArrayLiteral("{}");
	}

	const QJsonObject document = fullContext(song);
	const int budget = qMax(1, budgetTokens);

	// Try the document with 0, 1, 2, 3, 4 cut steps applied and return the
	// first that fits; when even all four do not fit, return the 4-step one.
	// Measured on the complete compact bytes, so the "truncated" array the cut
	// steps grow is part of what has to fit.
	QByteArray bytes;
	for (int steps = 0; steps <= NumCutSteps; ++steps)
	{
		QJsonObject cut = document;

		QJsonArray truncated;
		for( int step = 1; step <= steps; ++step )
		{
			applyCutStep(cut, step, question);
			truncated.append(QLatin1String(CutStepNames[step - 1]));
		}
		cut["truncated"] = truncated;

		bytes = QJsonDocument(cut).toJson(QJsonDocument::Compact);
		if (estimateCopilotTokens(bytes) <= budget || steps == NumCutSteps)
		{
			return bytes;
		}
	}

	return bytes;
}


} // namespace lmms
