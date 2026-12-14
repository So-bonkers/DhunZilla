/*
 * GenerateMusicWindow.h - the "Generate music..." window: describe music, get
 *                         one ACE Music song as a new sample track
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

#ifndef LMMS_GUI_GENERATE_MUSIC_WINDOW_H
#define LMMS_GUI_GENERATE_MUSIC_WINDOW_H

#include <QPointer>
#include <QString>
#include <QWidget>

#include "AceMusicClient.h"
#include "AceMusicService.h"
#include "lmms_export.h"

// Forward-declared outside namespace lmms on purpose, as inside it they would
// shadow the real Qt classes.
class QAction;
class QCheckBox;
class QCloseEvent;
class QDateTime;
class QLabel;
class QLineEdit;
class QMenu;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;

namespace lmms::gui
{

/*!
	\brief Asks the local ACE Music service for one song and adds it to the
		project as a new sample track, undoable in one step. Never modal and
		never blocking; closing the window only hides it.
*/
class LMMS_EXPORT GenerateMusicWindow : public QWidget
{
	Q_OBJECT
public:
	explicit GenerateMusicWindow(const AceMusicSettings& settings, QWidget* parent = nullptr);

	//! The program the idle watcher is started with (default: lmms itself).
	void setWatcherProgram(const QString& program);
	//! True from an accepted Generate until that take ended.
	bool isRunning() const;
	//! The song the fields describe now.
	AceMusicRequest request() const;

	static QString outputFolder(const QString& projectFile, const AceMusicSettings& settings);
	static QString outputFileFor(const QString& folder, const QDateTime& time);
	static QString trackNameFor(const QString& description);
	static QAction* addGenerateMusicAction(QMenu* menu, QWidget* parent);
	static GenerateMusicWindow* openGenerateMusic(QWidget* parent);

public slots:
	void generate();
	void cancel();

protected:
	void closeEvent(QCloseEvent* event) override;

private:
	void updateButtons();
	void useProjectTempoChanged(bool checked);
	void startClient(const AceMusicRequest& request, const QString& file);
	void onProgress(const QString& stage, double fraction);
	void onFinished(const QString& path);
	void onFailed(const QString& message);
	void failTake(const QString& message);

	AceMusicSettings m_settings;
	QString m_watcherProgram;
	AceMusicClient* m_client;

	QPlainTextEdit* m_description;
	QPlainTextEdit* m_lyrics;
	QSpinBox* m_length;
	QSpinBox* m_tempo;
	QCheckBox* m_useProjectTempo;
	QSpinBox* m_beatsPerBar;
	QLineEdit* m_key;
	QSpinBox* m_seed;
	QProgressBar* m_progress;
	QLabel* m_stage;
	QLabel* m_error;
	QPushButton* m_generate;
	QPushButton* m_cancel;
	QLabel* m_credit;

	bool m_running = false;
	//! Names the take in progress; a leftover of an older one stays silent.
	int m_take = 0;
	//! Cancelled songs of the client whose "Cancelled" ending is still to come.
	int m_staleEndings = 0;
	QString m_trackName;
};

} // namespace lmms::gui

#endif // LMMS_GUI_GENERATE_MUSIC_WINDOW_H
