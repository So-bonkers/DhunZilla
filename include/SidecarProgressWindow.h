/*
 * SidecarProgressWindow.h - the window rules every AI sidecar job window of
 *                           this house shares: its three lines, its Start/Cancel
 *                           row, the one way a job is let go of, the
 *                           LMMS_AI_SIDECAR_PORT rule and the one menu item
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

#ifndef LMMS_SIDECAR_PROGRESS_WINDOW_H
#define LMMS_SIDECAR_PROGRESS_WINDOW_H

#include <functional>
#include <limits>

#include <QPointer>
#include <QString>
#include <QWidget>

#include "lmms_export.h"

// Forward declarations of the Qt classes on purpose outside namespace lmms:
// inside it they would shadow the real ones in every translation unit that
// includes this header.
class QAction;
class QLabel;
class QMenu;
class QPushButton;

namespace lmms
{

/*!
	\brief This machine's one AI sidecar port, or false when
		LMMS_AI_SIDECAR_PORT names no port.

	The variable is read again on every call, never kept - it may be set long
	after the window asking for it was built - and only ever read. Its value is
	trimmed, and only a whole number in 1..65535 is a port: blanks, a sign or
	leading zeroes of its own (`  40  `, `+4711`, `04711`) are part of a port,
	while `abc`, `0`, `-1`, `1.5`, `65536`, `0x1234`, `--4711` and `port=4711`
	are none, and so is `47111x` - a string with trailing garbage does not parse
	at all. `*out` is the port, and only then: on a refusal it is left exactly as
	it was. `out` may be null; the answer is still given.
*/
LMMS_EXPORT bool aiSidecarPort( int* out );

namespace gui
{

/*!
	\brief The half of a sidecar job the user sees, shared by every such window.

	One step line, one percent line, one error line and a Start/Cancel row, in its
	own non-modal window next to its parent, so that the user keeps working while
	the sidecar runs. A job that is already under way before its window is on
	screen, with no steps to name and nothing to start by hand, takes the smaller
	`Form::CancelOnly` instead: the two lines and one Cancel button. Which job that
	is and what starting it means are the derived window's: `adoptJob()` takes over
	anything reporting `progress(int)`,
	`failed(const QString&)` and `finished(int)` and stopping its polling through
	`setPollInterval( int )`, and `startRequested()` asks the derived window to
	start one. The base owns that job and lets go of it - and only of it - when the
	user cancels, closes the window or the job ends. It never destroys itself and
	never touches the song: after any of those it is hidden, still a child of its
	parent, and still holding its three lines.
*/
class LMMS_EXPORT SidecarProgressWindow : public QWidget
{
	Q_OBJECT

public:
	//! Shows nothing - `openOrRaise()` does. Builds `Form::Full`; the title is the
	//! window's own, its lines and buttons the same in every window of that form.
	explicit SidecarProgressWindow( const QString& title, QWidget* parent = nullptr );

	//! The text of the one percent line - what the user sees, not a copy.
	QString percentText() const;
	//! The text of the error line, empty until something failed.
	QString errorText() const;
	//! True from `adoptJob()` with a job until this window lets go of it.
	bool hasJob() const;
	//! The step line, exactly as given - which step a chain is at is the derived
	//! window's business.
	void setStepText( const QString& text );
	//! Puts the window on screen and next to its parent; `show()` first, since
	//! raising a hidden window does nothing.
	void openOrRaise();

	/*!
		\brief The one item of `menu` that opens the one window of this kind.

		Adds exactly one item labelled `text`, enabled exactly when `enabled` - an
		unusable item is still there, so that the user sees it exists - and starts
		nothing; returns it, or nullptr for a null `menu`, which is left alone.
		`window` is a `QPointer` the caller owns and that must outlive `menu`: on a
		trigger an existing window is only raised, and `create()` runs - once - only
		once it is gone; a factory returning null opens nothing. A programmatic
		`trigger()` runs whatever `isEnabled()` says, so the gate is not re-read
		here - gating what gets built is the factory's job.
	*/
	static QAction* addMenuAction( QMenu* menu, const QString& text, bool enabled,
		QPointer<SidecarProgressWindow>& window,
		const std::function<SidecarProgressWindow*()>& create );

public slots:
	//! Writes `<percent>%` into the one percent line, leaving no old percent.
	void updatePercent( int percent );
	//! Puts exactly that message, unchanged, on the error line, replacing an
	//! earlier one; an empty message clears the line. It hides nothing, clears no
	//! percent and keeps the job.
	void showFailure( const QString& error );
	//! The job is over; `result` is the job's own business and is ignored, so the
	//! window lets go of the job and hides. Virtual, because a window chaining
	//! several jobs overrides it and keeps both.
	virtual void jobFinished( int result );
	void cancel();

signals:
	//! The user pressed Start; what starting means is the derived window's.
	void startRequested();

protected:
	//! What the window of this job looks like - see the two constructors.
	enum class Form { Full, CancelOnly };

	/*!
		\brief Builds a window of `form`; shows nothing, as the other constructor.

		`Form::Full` is the three lines and the Start/Cancel row. `Form::CancelOnly`
		is the percent line, the error line and one Cancel button directly under
		them - what a job needs that is started from a menu item and has no steps to
		name - and leaves `m_stepLabel` and `m_startButton` null, so that
		`setStepText()` writes nothing and no click can ask for a start. Everything
		else, the job above all, is the same in both forms.
	*/
	SidecarProgressWindow( const QString& title, QWidget* parent, Form form );

	/*!
		\brief Takes over `job`: first gives up the job still held, then listens.

		A null `job` leaves this window with none. Otherwise the job becomes a child
		of the window and its three signals go to `updatePercent()`, `showFailure()`
		and - through the virtual slot a chaining window overrides - `jobFinished()`.
	*/
	template <class Job>
	void adoptJob( Job* job );

	//! Disconnects the job, stops its polling and lets the event loop destroy it,
	//! doing nothing at all when there is no job. A derived window may give its
	//! job up without hiding.
	void letGoOfJob();

	void closeEvent( QCloseEvent* event ) override;

	// The lines and the Start button, in the order they appear on screen; a
	// Form::CancelOnly window has no step line and no Start, and leaves those two
	// members null.
	QLabel* m_stepLabel;
	QLabel* m_percentLabel;
	QLabel* m_errorLabel;
	QPushButton* m_startButton;

private:
	QObject* m_job;
	//! `job`'s own `setPollInterval( std::numeric_limits<int>::max() )`, kept
	//! because `letGoOfJob()` does not know its type; cleared with the job.
	std::function< void() > m_stopPolling;
};

template <class Job>
void SidecarProgressWindow::adoptJob( Job* job )
{
	letGoOfJob();
	if (!job)
	{
		return;
	}
	m_job = job;
	job->setParent( this );
	// Pointer-to-member connects: only these give `finished` its one virtual
	// dispatch, which a window chaining several jobs has to be able to override.
	connect( job, &Job::progress, this, &SidecarProgressWindow::updatePercent );
	connect( job, &Job::failed, this, &SidecarProgressWindow::showFailure );
	connect( job, &Job::finished, this, &SidecarProgressWindow::jobFinished );
	m_stopPolling = [job]() { job->setPollInterval( std::numeric_limits<int>::max() ); };
}

} // namespace gui
} // namespace lmms

#endif // LMMS_SIDECAR_PROGRESS_WINDOW_H
