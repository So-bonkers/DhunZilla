/*
 * RemoveNoiseWindow.h - the window that removes the noise of a sample clip's
 *                       audio into a new clip on a new track, and the
 *                       "Remove noise" item of its context menu that opens it
 *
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

#ifndef LMMS_REMOVE_NOISE_WINDOW_H
#define LMMS_REMOVE_NOISE_WINDOW_H

#include <QPointer>
#include <QString>
#include <QWidget>

#include "lmms_export.h"

// Forward-declared outside namespace lmms on purpose, as inside it they would
// shadow the real Qt classes.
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
	\brief How much noise to take out of a sample clip, and one button that
		writes the cleaned audio to a new file and puts it on a new track while
		the original clip is muted. The window never destroys itself: closing
		it only hides it.
*/
class LMMS_EXPORT RemoveNoiseWindow : public QWidget
{
	Q_OBJECT

public:
	static constexpr int DefaultAmountDb = 20;

	RemoveNoiseWindow( SampleClip* clip, QWidget* parent = nullptr );

	int amountDb() const;
	void setAmountDb( int db );
	QString amountText() const;
	QString messageText() const;
	bool isApplied() const;

	static void addRemoveNoiseAction( QMenu* menu, SampleClip* clip, QWidget* parent );
	static RemoveNoiseWindow* startRemoveNoise( SampleClip* clip, QWidget* parent );
	static QString outputFileFor( const QString& sampleFile, const QString& projectFile );

public slots:
	void applyNoiseRemoval();

protected:
	void closeEvent( QCloseEvent* event ) override;

private:
	QPointer<SampleClip> m_clip;
	QLabel* m_amountLabel;
	QSlider* m_slider;
	QLabel* m_messageLabel;
	QPushButton* m_applyButton;

	//! This window's cleaned audio has already been put into the song.
	bool m_applied;
};

} // namespace gui
} // namespace lmms

#endif // LMMS_REMOVE_NOISE_WINDOW_H
