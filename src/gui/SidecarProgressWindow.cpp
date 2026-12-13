/*
 * SidecarProgressWindow.cpp - the shared window rules of an AI sidecar job and
 *                             this machine's LMMS_AI_SIDECAR_PORT rule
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
 */

#include "SidecarProgressWindow.h"

#include <limits>

#include <QAction>
#include <QCloseEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QVBoxLayout>

namespace lmms
{

bool aiSidecarPort(int* out)
{
	// Read again on every call and never kept. Blanks around the value are
	// ignored and a sign or leading zeroes of its own are part of the number,
	// while `47111x` is refused rather than read as 47111 - a string with
	// trailing garbage does not parse at all.
	bool parsed = false;
	const int port = qEnvironmentVariable("LMMS_AI_SIDECAR_PORT").trimmed().toInt(&parsed);
	if (!parsed || port < 1 || port > 65535)
	{
		return false; // not a port: whatever *out held is left exactly as it was
	}
	if (out)
	{
		*out = port;
	}
	return true;
}

namespace gui
{

SidecarProgressWindow::SidecarProgressWindow(const QString& title, QWidget* parent)
	: SidecarProgressWindow(title, parent, Form::Full)
{
}

SidecarProgressWindow::SidecarProgressWindow(const QString& title, QWidget* parent,
	Form form)
	: QWidget(parent),
	m_stepLabel(nullptr),
	m_percentLabel(nullptr),
	m_errorLabel(nullptr),
	m_startButton(nullptr),
	m_job(nullptr)
{
	setWindowTitle(title);
	// Its own window, kept next to its parent - and nothing modal.
	setWindowFlags(Qt::Window);

	auto layout = new QVBoxLayout(this);
	layout->setContentsMargins(8, 8, 8, 8);
	// Every line is there from the start, the empty ones too, so that the layout
	// never jumps once a job reports, and none of them is ever hidden. Their texts
	// come from the sidecar, so none is ever read as markup.
	if (form == Form::Full)
	{
		m_stepLabel = new QLabel(this);
		m_stepLabel->setTextFormat(Qt::PlainText);
		layout->addWidget(m_stepLabel);
	}
	m_percentLabel = new QLabel(QStringLiteral("0%"), this);
	m_errorLabel = new QLabel(this);
	for (QLabel* label : {m_percentLabel, m_errorLabel})
	{
		label->setTextFormat(Qt::PlainText);
		layout->addWidget(label);
	}
	auto cancelButton = new QPushButton(tr("Cancel"), this);
	connect(cancelButton, &QPushButton::clicked, this, &SidecarProgressWindow::cancel);
	if (form == Form::Full)
	{
		// One row under the lines: Start left of Cancel, and only those two.
		auto row = new QHBoxLayout();
		m_startButton = new QPushButton(tr("Start"), this);
		row->addWidget(m_startButton);
		row->addWidget(cancelButton);
		layout->addLayout(row);
		connect(m_startButton, &QPushButton::clicked, this,
			&SidecarProgressWindow::startRequested);
	}
	else
	{
		// No steps, nothing to start by hand: the Cancel button sits under the
		// two lines as an item of the window's own layout.
		layout->addWidget(cancelButton);
	}
}

QString SidecarProgressWindow::percentText() const
{
	return m_percentLabel->text();
}

QString SidecarProgressWindow::errorText() const
{
	return m_errorLabel->text();
}

bool SidecarProgressWindow::hasJob() const
{
	return m_job != nullptr;
}

void SidecarProgressWindow::setStepText(const QString& text)
{
	// A Form::CancelOnly window has no step line to write into: it says nothing
	// about steps at all, so there is nothing here to do or to create.
	if (m_stepLabel)
	{
		m_stepLabel->setText(text);
	}
}

void SidecarProgressWindow::openOrRaise()
{
	show(); // show() first: raising a hidden window does nothing
	raise();
}

QAction* SidecarProgressWindow::addMenuAction(QMenu* menu, const QString& text,
	bool enabled, QPointer<SidecarProgressWindow>& window,
	const std::function<SidecarProgressWindow*()>& create)
{
	if (!menu)
	{
		return nullptr;
	}
	// The one item of its kind here, there even when it cannot be used, so that
	// the user sees it exists; adding it starts nothing.
	QAction* action = menu->addAction(text);
	action->setEnabled(enabled);
	// `window` is the caller's and outlives the menu, which is what keeps this to
	// one window per item: an existing one is only raised, the factory runs only
	// once it is gone. A disabled item is not re-checked here - a programmatic
	// trigger() runs anyway, and only the user is stopped by the gate.
	QObject::connect(action, &QAction::triggered, menu, [&window, create]()
		{
			if (window)
			{
				window->openOrRaise();
				return;
			}
			SidecarProgressWindow* created = create ? create() : nullptr;
			if (!created)
			{
				return;
			}
			window = created;
			created->openOrRaise();
		});
	return action;
}

void SidecarProgressWindow::updatePercent(int percent)
{
	// The one line is updated in place, so no old percent stays on screen.
	m_percentLabel->setText(QStringLiteral("%1%").arg(percent));
}

void SidecarProgressWindow::showFailure(const QString& error)
{
	// The job's own message, unchanged, one at a time; the window stays open for
	// the user, and the job stays the window's job.
	m_errorLabel->setText(error);
}

void SidecarProgressWindow::jobFinished(int result)
{
	// What the job achieved is the job's business; this window is through with it
	// either way. A window chaining several jobs overrides this and keeps going.
	Q_UNUSED(result)
	letGoOfJob();
	hide();
}

void SidecarProgressWindow::cancel()
{
	letGoOfJob();
	hide();
}

void SidecarProgressWindow::closeEvent(QCloseEvent* event)
{
	letGoOfJob();
	hide();
	event->accept();
}

void SidecarProgressWindow::letGoOfJob()
{
	// Never adopted, already given up, a second Cancel, a close after a Cancel:
	// there is nothing left to let go of.
	if (!m_job)
	{
		return;
	}
	// 1. Nothing the job reports later reaches this window.
	m_job->disconnect(this);
	// 2. Its polling is stopped - setPollInterval( std::numeric_limits<int>::max() )
	//    through the callable adoptJob() kept for exactly this, because the type
	//    of the job is not known here.
	if (m_stopPolling)
	{
		m_stopPolling();
	}
	// 3. Never delete: a request may still be out inside the sidecar client, which
	//    keeps processing events while it waits and can run these very slots from
	//    inside that wait. 4. The job is no longer this window's.
	m_job->deleteLater();
	m_job = nullptr;
	m_stopPolling = nullptr;
}

} // namespace gui
} // namespace lmms
