/*
 * SimilarSamplesWindow.cpp - implementation of the similar samples window
 *
 * Copyright (c) 2026 DhunZilla contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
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

#include "SimilarSamplesWindow.h"

#include <QCloseEvent>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>

#include "ConfigManager.h"
#include "SampleDescriptor.h"
#include "SampleIndex.h"
#include "ThreadPool.h"

namespace lmms::gui {

namespace {
constexpr int RowCount = 10;
constexpr int PollMilliseconds = 10;
} // namespace

//! Everything the worker uses; the worker task owns a copy of the pointer, so
//! the task may outlive the window.
struct SimilarSamplesWindow::State
{
	SampleIndex index;
	std::atomic<int> done{0};
	std::atomic<int> total{0};
	bool ok = false; // written by the worker before its task ends

	std::mutex mutex;
	std::condition_variable wake;
	bool cancelled = false;
	const SampleDecoder::Result* pending = nullptr; // a decoded file waiting for its fingerprint
	bool answered = false;
	std::optional<SampleDescriptor> answer;

	void cancel()
	{
		{
			const auto lock = std::lock_guard{mutex};
			cancelled = true;
		}
		wake.notify_all();
	}
};

SimilarSamplesWindow::SimilarSamplesWindow(const QString& sampleFile, const QString& rootFolder,
	const QString& cacheFile, PreviewFunction preview, QWidget* parent)
	: QWidget(parent, Qt::Window)
	, m_state(std::make_shared<State>())
	, m_root(QDir::cleanPath(QFileInfo{rootFolder}.absoluteFilePath()))
	, m_query(QDir{m_root}.relativeFilePath(QFileInfo{sampleFile}.absoluteFilePath()))
	, m_preview(std::move(preview))
{
	setWindowTitle(tr("Similar samples"));
	resize(560, 380);

	auto layout = new QVBoxLayout{this};
	m_status = new QLabel{tr("Indexing samples..."), this};
	m_progress = new QProgressBar{this};
	m_progress->setRange(0, 0);
	m_cancelButton = new QPushButton{tr("Cancel"), this};
	m_tree = new QTreeWidget{this};
	m_tree->setColumnCount(3);
	m_tree->setHeaderLabels({tr("Name"), tr("Folder"), tr("Distance")});
	m_tree->setRootIsDecorated(false);
	layout->addWidget(m_status);
	layout->addWidget(m_progress);
	layout->addWidget(m_cancelButton);
	layout->addWidget(m_tree);

	connect(m_cancelButton, &QPushButton::clicked, this, &SimilarSamplesWindow::cancel);
	connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
		previewRow(m_tree->indexOfTopLevelItem(item));
	});

	m_timer = new QTimer{this};
	m_timer->setInterval(PollMilliseconds);
	connect(m_timer, &QTimer::timeout, this, [this] { tick(); });

	auto state = m_state;
	const auto root = m_root;
	m_future = ThreadPool::instance().enqueue([state, root, cacheFile] {
		auto progress = [&state](int done, int total) {
			state->done = done;
			state->total = total;
			const auto lock = std::lock_guard{state->mutex};
			return !state->cancelled;
		};
		// Hands the decoded file to the GUI thread, which makes the fingerprint.
		auto describe = [&state](const SampleDecoder::Result& decoded) -> std::optional<SampleDescriptor> {
			auto lock = std::unique_lock{state->mutex};
			if (state->cancelled) { return std::nullopt; }
			state->answer.reset();
			state->answered = false;
			state->pending = &decoded;
			state->wake.wait(lock, [&state] { return state->answered || state->cancelled; });
			state->pending = nullptr;
			if (state->cancelled) { return std::nullopt; }
			return state->answer;
		};
		state->ok = state->index.build(root, cacheFile, progress, describe);
	});

	m_timer->start();
}

SimilarSamplesWindow::~SimilarSamplesWindow()
{
	m_state->cancel();
}

bool SimilarSamplesWindow::canFindSimilar(const QString& filePath)
{
	const auto suffix = QFileInfo{filePath}.suffix().toLower();
	return suffix == "wav" || suffix == "ogg" || suffix == "flac";
}

QString SimilarSamplesWindow::browserRoot(const QString& sampleFile, int depth)
{
	auto dir = QFileInfo{sampleFile}.absolutePath();
	for (auto i = 0; i < depth; ++i)
	{
		if (QDir{dir}.isRoot()) { break; }
		dir = QFileInfo{dir}.path();
	}
	return QDir::cleanPath(dir);
}

QString SimilarSamplesWindow::cacheFileFor(const QString& rootFolder, const QString& workingDir)
{
	const auto root = QDir::cleanPath(QFileInfo{rootFolder}.absoluteFilePath());
	const auto hex = QString::fromLatin1(QCryptographicHash::hash(root.toUtf8(), QCryptographicHash::Sha1).toHex());
	return QDir{workingDir}.filePath("similar-samples/" + hex + ".json");
}

SimilarSamplesWindow* SimilarSamplesWindow::findSimilar(const QString& sampleFile, int depth,
	PreviewFunction preview, QWidget* parent)
{
	const auto root = browserRoot(sampleFile, depth);
	auto window = new SimilarSamplesWindow{
		sampleFile, root, cacheFileFor(root, ConfigManager::inst()->workingDir()), std::move(preview), parent};
	window->show();
	return window;
}

bool SimilarSamplesWindow::isBuilding() const { return m_building; }
QString SimilarSamplesWindow::statusText() const { return m_status->text(); }
int SimilarSamplesWindow::rowCount() const { return m_tree->topLevelItemCount(); }
QString SimilarSamplesWindow::rowText(int row, int column) const
{
	const auto item = m_tree->topLevelItem(row);
	return item != nullptr && column >= 0 && column < 3 ? item->text(column) : QString{};
}

void SimilarSamplesWindow::cancel()
{
	if (!m_building) { return; }
	m_state->cancel();
	m_timer->stop();
	m_building = false;
	m_cancelButton->setEnabled(false);
	m_cancelButton->setVisible(false);
	m_status->setText(tr("Cancelled."));
	m_tree->clear();
}

void SimilarSamplesWindow::previewRow(int row)
{
	const auto item = m_tree->topLevelItem(row);
	if (item == nullptr || !m_preview) { return; }
	m_preview(QDir::cleanPath(m_root + "/" + item->data(0, Qt::UserRole).toString()));
}

void SimilarSamplesWindow::closeEvent(QCloseEvent* event)
{
	cancel();
	hide();
	event->accept();
}

void SimilarSamplesWindow::showProgress()
{
	const auto total = m_state->total.load();
	m_progress->setRange(0, total);
	m_progress->setValue(m_state->done.load());
}

void SimilarSamplesWindow::tick()
{
	if (!m_building) { return; }

	// at most one fingerprint per tick
	const SampleDecoder::Result* decoded = nullptr;
	{
		const auto lock = std::lock_guard{m_state->mutex};
		if (m_state->pending != nullptr && !m_state->answered) { decoded = m_state->pending; }
	}
	if (decoded != nullptr)
	{
		const auto descriptor = sampleDescriptor(decoded->data.data(), decoded->data.size(), decoded->sampleRate);
		{
			const auto lock = std::lock_guard{m_state->mutex};
			m_state->answer = descriptor;
			m_state->answered = true;
			m_state->pending = nullptr;
		}
		m_state->wake.notify_all();
	}

	showProgress();

	if (m_future.wait_for(std::chrono::seconds{0}) == std::future_status::ready)
	{
		showProgress();
		finish();
	}
}

void SimilarSamplesWindow::finish()
{
	m_timer->stop();
	m_building = false;
	m_cancelButton->setEnabled(false);
	m_cancelButton->setVisible(false);
	m_future.get();

	auto matches = std::vector<SampleIndex::Match>{};
	if (m_state->ok) { matches = m_state->index.nearest(m_query, RowCount); }

	if (matches.empty())
	{
		m_status->setText(tr("No similar samples found."));
		return;
	}

	for (const auto& match : matches)
	{
		const auto info = QFileInfo{match.path};
		auto item = new QTreeWidgetItem{
			QStringList{info.fileName(), info.path(), QString::number(match.distance, 'f', 3)}};
		item->setData(0, Qt::UserRole, match.path);
		m_tree->addTopLevelItem(item);
	}
	m_tree->resizeColumnToContents(0);
	m_tree->resizeColumnToContents(1);
	m_status->setText(tr("Samples that sound like %1:").arg(QFileInfo{m_query}.fileName()));
}

} // namespace lmms::gui
