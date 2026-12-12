/*
 * SimilarSamplesWindow.h - the window listing the samples that sound like one
 *                         file, and the file browser's "Find similar samples" hook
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

#ifndef LMMS_SIMILAR_SAMPLES_WINDOW_H
#define LMMS_SIMILAR_SAMPLES_WINDOW_H

#include <QString>
#include <QWidget>

#include <functional>
#include <future>
#include <memory>

#include "lmms_export.h"

// Forward-declared outside namespace lmms on purpose, as inside it they would
// shadow the real Qt classes.
class QCloseEvent;
class QLabel;
class QProgressBar;
class QPushButton;
class QTimer;
class QTreeWidget;

namespace lmms::gui {

//! The 10 samples that sound most like one sample file: the folder is indexed on a worker thread, the
//! fingerprints are made on the GUI thread. Closing the window only hides it.
class LMMS_EXPORT SimilarSamplesWindow : public QWidget
{
	Q_OBJECT
public:
	using PreviewFunction = std::function<void(const QString& absolutePath)>;

	SimilarSamplesWindow(const QString& sampleFile, const QString& rootFolder, const QString& cacheFile,
		PreviewFunction preview, QWidget* parent = nullptr);
	~SimilarSamplesWindow() override;

	static bool canFindSimilar(const QString& filePath);
	static QString browserRoot(const QString& sampleFile, int depth);
	static QString cacheFileFor(const QString& rootFolder, const QString& workingDir);
	static SimilarSamplesWindow* findSimilar(const QString& sampleFile, int depth, PreviewFunction preview,
		QWidget* parent);

	bool isBuilding() const;
	QString statusText() const;
	int rowCount() const;
	QString rowText(int row, int column) const;

public slots:
	void cancel();
	void previewRow(int row);

protected:
	void closeEvent(QCloseEvent* event) override;

private:
	struct State;

	void tick();
	void finish();
	void showProgress();

	std::shared_ptr<State> m_state;
	std::future<void> m_future;
	QString m_root;
	QString m_query;
	PreviewFunction m_preview;
	bool m_building = true;

	QLabel* m_status;
	QProgressBar* m_progress;
	QPushButton* m_cancelButton;
	QTreeWidget* m_tree;
	QTimer* m_timer;
};

} // namespace lmms::gui

#endif // LMMS_SIMILAR_SAMPLES_WINDOW_H
