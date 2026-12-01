/*
 * DetectKeyWindowTest.cpp - unit tests for the "Detect key" item of a MIDI
 *                           clip, the window that answers its key, and the
 *                           piano roll's key and scale selectors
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

#include <QtTest>

#include <array>
#include <optional>

#include <QAction>
#include <QCoreApplication>
#include <QEvent>
#include <QLabel>
#include <QLayout>
#include <QList>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QStringList>
#include <QWidget>

#include "ComboBoxModel.h"
#include "DetectClipKey.h"
#include "EstimateKey.h"
#include "InstrumentFunctions.h"
#include "MidiClip.h"
#include "MidiClipView.h"
#include "Note.h"
#include "PianoRoll.h"
#include "TimePos.h"

#include "Engine.h"
#include "InstrumentTrack.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace {

// A clip on a track of its own: a Clip registers itself with its track, so
// track and clip live and die inside the test that uses them.
struct ClipFixture
{
	explicit ClipFixture(Song* song) :
		track(song),
		clip(&track)
	{
	}

	InstrumentTrack track;
	MidiClip clip;
};

// Adds a regular note to `clip`. The second argument of MidiClip::addNote() has
// to be false: its default of true dereferences gui::getGUI()->pianoRoll(),
// which is null here.
Note* addNote(MidiClip* clip, int key, int length, int pos)
{
	return clip->addNote(Note(TimePos(length), TimePos(pos), key), false);
}

// Adds an A-C-E triad of `length` ticks at positions 0, 192 and 384.
void addTriad(MidiClip* clip, int length)
{
	addNote(clip, 69, length, 0);
	addNote(clip, 72, length, 192);
	addNote(clip, 76, length, 384);
}

// The twelve note names the piano roll puts into its key dropdown, in its own
// order (PianoRoll.cpp's own s_noteStrings, which is static to that file).
const std::array<QString, 12>& rollNoteStrings()
{
	static const std::array<QString, 12> noteStrings {
		"C", "C♯ / D♭", "D", "D♯ / E♭", "E", "F", "F♯ / G♭",
		"G", "G♯ / A♭", "A", "A♯ / B♭", "B"
	};
	return noteStrings;
}

// A key model built exactly the way PianoRoll's constructor fills m_keyModel:
// "No key" first, then the twelve note names. tr() answers its source text
// without translations, so the plain strings are what the constructor adds.
void buildKeyModel(ComboBoxModel& keyModel)
{
	keyModel.addItem(QStringLiteral("No key"));
	for (const QString& noteString : rollNoteStrings())
	{
		keyModel.addItem(noteString);
	}
	keyModel.setValue(0);
}

// A scale model built exactly the way the constructor fills m_scaleModel:
// "No scale" first, then every chord table entry that is a scale.
void buildScaleModel(ComboBoxModel& scaleModel)
{
	scaleModel.addItem(QStringLiteral("No scale"));
	for (const InstrumentFunctionNoteStacking::Chord& chord
		: InstrumentFunctionNoteStacking::ChordTable::getInstance().chords())
	{
		if (chord.isScale())
		{
			scaleModel.addItem(chord.getName());
		}
	}
	scaleModel.setValue(0);
}

// The "Detect key" item addDetectKeyAction() added to `menu`, or null.
QAction* detectKeyItem(QMenu* menu)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == QLatin1String("Detect key"))
		{
			return action;
		}
	}
	return nullptr;
}

int howMany(QMenu* menu)
{
	int count = 0;
	for (QAction* action : menu->actions())
	{
		if (action->text() == QLatin1String("Detect key"))
		{
			++count;
		}
	}
	return count;
}

// The texts of the five widgets of the window, in the order its layout holds
// them, so that one QCOMPARE covers which line says what and in which order.
QStringList linesOf(const QWidget* window)
{
	QStringList out;
	QLayout* layout = window->layout();
	if (layout == nullptr || layout->parentWidget() != window)
	{
		out << QStringLiteral("<not the window's own layout>");
		return out;
	}
	for (int i = 0; i < layout->count(); ++i)
	{
		QWidget* widget = layout->itemAt(i)->widget();
		if (widget == nullptr)
		{
			out << QStringLiteral("<spacer or sub-layout>");
		}
		else if (const QLabel* label = qobject_cast<QLabel*>(widget))
		{
			out << label->text();
		}
		else if (const QPushButton* button = qobject_cast<QPushButton*>(widget))
		{
			out << QStringLiteral("<button:%1 enabled=%2>")
				.arg(button->text()).arg(int(button->isEnabled()));
		}
		else
		{
			out << QStringLiteral("<%1>").arg(widget->metaObject()->className());
		}
	}
	return out;
}

int nonEmptyLabels(const QWidget* window)
{
	int count = 0;
	for (const QLabel* label : window->findChildren<QLabel*>())
	{
		if (!label->text().isEmpty())
		{
			++count;
		}
	}
	return count;
}

// Everything a clip and its notes carry, as strings: comparing the snapshot
// before and after the window was opened shows any change it made.
QStringList snapshot(const MidiClip& clip)
{
	QStringList out;
	out << QStringLiteral("clip name=%1 length=%2 type=%3 muted=%4 solo=%5 modified=%6")
		.arg(clip.name())
		.arg(int(clip.length()))
		.arg(int(clip.type()))
		.arg(int(clip.isMuted()))
		.arg(int(clip.isSolo()))
		.arg(int(Engine::getSong()->isModified()));
	for (const Note* note : clip.notes())
	{
		out << QStringLiteral("note pos=%1 length=%2 key=%3 type=%4")
			.arg(int(note->pos()))
			.arg(int(note->length()))
			.arg(note->key())
			.arg(int(note->type()));
	}
	return out;
}

} // namespace


class DetectKeyWindowTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		// A MidiClip needs the engine and a track of a song; the window is a
		// real widget, so this test runs with a QApplication (offscreen).
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	// canDetectKey() is MidiClip::empty() and nothing else: the triad and a
	// beat clip with steps pass, a clip with no notes and a clip whose single
	// note has length 0 (it does hold one note) fail, and so does no clip.
	void can_detect_key_needs_notes()
	{
		Song* song = Engine::getSong();

		ClipFixture triad(song);
		addTriad(&triad.clip, 192);
		QCOMPARE(int(triad.clip.notes().size()), 3);
		QVERIFY(!triad.clip.empty());
		QCOMPARE(DetectKeyWindow::canDetectKey(&triad.clip), true);

		ClipFixture noNotes(song);
		QCOMPARE(int(noNotes.clip.notes().size()), 0);
		QVERIFY(noNotes.clip.empty());
		QCOMPARE(DetectKeyWindow::canDetectKey(&noNotes.clip), false);

		// empty() means "no note has a length other than 0", not "no notes".
		ClipFixture zeroLength(song);
		addNote(&zeroLength.clip, 69, 0, 0);
		QCOMPARE(int(zeroLength.clip.notes().size()), 1);
		QVERIFY(zeroLength.clip.empty());
		QCOMPARE(DetectKeyWindow::canDetectKey(&zeroLength.clip), false);

		// A beat clip: its steps are 12 ticks long, so it is not empty, and it
		// still gives no key - which is the window's answer, not a reason to
		// disable the item.
		ClipFixture beat(song);
		beat.clip.addStepNote(0);
		beat.clip.addStepNote(1);
		QCOMPARE(int(beat.clip.notes().size()), 2);
		QVERIFY(!beat.clip.empty());
		QCOMPARE(DetectKeyWindow::canDetectKey(&beat.clip), true);

		QCOMPARE(DetectKeyWindow::canDetectKey(nullptr), false);

		// Nothing here is a score threshold or a note count: the triad answers,
		// the beat clip does not, and both can be asked.
		QVERIFY(detectClipKey(&triad.clip).has_value());
		QVERIFY(!detectClipKey(&beat.clip).has_value());
	}

	// The window of the A-C-E triad: three lines - the key, its score at three
	// decimals, the runner-up with its own score - and an empty message line.
	// The five widgets sit in the window's own layout in that order, the button
	// last, and clicking it with no piano roll changes nothing.
	void window_shows_key_score_and_runner_up()
	{
		Song* song = Engine::getSong();

		ClipFixture triad(song);
		addTriad(&triad.clip, 192);
		const auto estimate = detectClipKey(&triad.clip);
		QVERIFY(estimate.has_value());
		QCOMPARE(keyDisplayName(*estimate), QStringLiteral("A minor"));
		qDebug().noquote() << QStringLiteral("the clip answers %1, score %2, runner-up "
			"%3/%4 at %5")
			.arg(keyDisplayName(*estimate))
			.arg(estimate->score, 0, 'f', 9)
			.arg(estimate->runnerUpTonic)
			.arg(estimate->runnerUpMode == KeyMode::Major ? "major" : "minor")
			.arg(estimate->runnerUpScore, 0, 'f', 9);

		Song* songState = Engine::getSong();
		const QStringList clipBefore = snapshot(triad.clip);
		const bool modifiedBefore = songState->isModified();

		QWidget parent;
		DetectKeyWindow* window = DetectKeyWindow::detectKey(&triad.clip, nullptr, &parent);
		QVERIFY2(window != nullptr, "no window for a clip with notes");
		QVERIFY(window->isVisible());

		QCOMPARE(window->keyText(), QStringLiteral("Key: A minor"));
		QCOMPARE(window->scoreText(), QStringLiteral("Score: 0.889"));
		QCOMPARE(window->runnerUpText(), QStringLiteral("Runner-up: C major (0.601)"));
		QCOMPARE(window->messageText(), QString());
		QCOMPARE(window->hasKey(), true);

		qDebug().noquote() << QStringLiteral("the window says: \"%1\" | \"%2\" | \"%3\"")
			.arg(window->keyText(), window->scoreText(), window->runnerUpText());

		// Four labels, exactly three of them with something on them, and the
		// button of its own, enabled.
		QCOMPARE(window->findChildren<QLabel*>().count(), 4);
		QCOMPARE(nonEmptyLabels(window), 3);
		const QList<QPushButton*> buttons = window->findChildren<QPushButton*>();
		QCOMPARE(buttons.count(), 1);
		QCOMPARE(buttons.first()->text(), QStringLiteral("Mark in piano roll"));
		QVERIFY(buttons.first()->isEnabled());

		// The window's own layout holds exactly those five widgets, in order,
		// and nothing else - no stretch, no spacer, no nested layout.
		QVERIFY2(window->layout()->parentWidget() == window,
			"the five widgets are not in the window's own layout");
		QCOMPARE(window->layout()->count(), 5);
		const QStringList expectedLines = {
			window->keyText(),
			window->scoreText(),
			window->runnerUpText(),
			window->messageText(),
			QStringLiteral("<button:Mark in piano roll enabled=1>")
		};
		QCOMPARE(linesOf(window), expectedLines);

		// The button is connected to markInPianoRoll(); with no piano roll -
		// there is no GUI here - pressing it does nothing at all.
		buttons.first()->click();
		QCOMPARE(linesOf(window), expectedLines);
		QCOMPARE(window->hasKey(), true);

		// Looking at the answer changed nothing: not the clip, not its notes,
		// not the song, and a second window on the same clip says the same.
		DetectKeyWindow* other = DetectKeyWindow::detectKey(&triad.clip, nullptr, &parent);
		QVERIFY2(other != nullptr, "a second window on the same clip");
		QCOMPARE(other->keyText(), window->keyText());
		QCOMPARE(other->scoreText(), window->scoreText());
		QCOMPARE(other->runnerUpText(), window->runnerUpText());

		QCOMPARE(snapshot(triad.clip), clipBefore);
		QCOMPARE(Engine::getSong()->isModified(), modifiedBefore);
	}

	// A clip whose notes treat all twelve pitch classes alike gives no answer:
	// the window then says exactly one line, "No key found.", the other three
	// are empty, the button is off, and markInPianoRoll() does nothing. A clip
	// of nothing but steps is answered the same way.
	void no_key_shows_one_message_and_no_button_effect()
	{
		Song* song = Engine::getSong();

		ClipFixture chromatic(song);
		for (int key = 60; key <= 71; ++key)
		{
			addNote(&chromatic.clip, key, 192, key * 192);
		}
		QCOMPARE(int(chromatic.clip.notes().size()), 12);
		QVERIFY(!detectClipKey(&chromatic.clip).has_value());
		// The clip is not empty, so it can be asked - and the answer is none.
		QCOMPARE(DetectKeyWindow::canDetectKey(&chromatic.clip), true);

		const QStringList clipBefore = snapshot(chromatic.clip);

		QWidget parent;
		DetectKeyWindow* window = DetectKeyWindow::detectKey(&chromatic.clip, nullptr, &parent);
		QVERIFY2(window != nullptr, "no window for a clip with notes");
		QCOMPARE(window->hasKey(), false);
		QCOMPARE(window->messageText(), QStringLiteral("No key found."));
		QCOMPARE(window->keyText(), QString());
		QCOMPARE(window->scoreText(), QString());
		QCOMPARE(window->runnerUpText(), QString());
		qDebug().noquote() << QStringLiteral("no key: the window says only \"%1\"")
			.arg(window->messageText());

		QCOMPARE(window->findChildren<QLabel*>().count(), 4);
		QCOMPARE(nonEmptyLabels(window), 1);
		const QStringList expectedNoKey = {
			QString(), QString(), QString(), QStringLiteral("No key found."),
			QStringLiteral("<button:Mark in piano roll enabled=0>")
		};
		QCOMPARE(linesOf(window), expectedNoKey);

		const QList<QPushButton*> buttons = window->findChildren<QPushButton*>();
		QCOMPARE(buttons.count(), 1);
		QCOMPARE(buttons.first()->isEnabled(), false);

		// Marking without an answer - through the slot directly, and through
		// the disabled button - touches nothing and does not crash.
		window->markInPianoRoll();
		buttons.first()->click();
		QCOMPARE(window->hasKey(), false);
		QCOMPARE(window->messageText(), QStringLiteral("No key found."));
		QCOMPARE(snapshot(chromatic.clip), clipBefore);

		// A beat clip: not empty, so the window opens, and it has no key to
		// answer either.
		ClipFixture beat(song);
		beat.clip.addStepNote(0);
		beat.clip.addStepNote(1);
		DetectKeyWindow* beatWindow = DetectKeyWindow::detectKey(&beat.clip, nullptr, &parent);
		QVERIFY2(beatWindow != nullptr, "no window for a beat clip");
		QCOMPARE(beatWindow->hasKey(), false);
		QCOMPARE(beatWindow->messageText(), QStringLiteral("No key found."));
		QCOMPARE(beatWindow->keyText(), QString());
		QCOMPARE(nonEmptyLabels(beatWindow), 1);
		beatWindow->markInPianoRoll();
		QCOMPARE(beatWindow->messageText(), QStringLiteral("No key found."));
	}

	// One trigger of the item, one window - parented to the widget the item was
	// given, its own non-modal window, visibly. close() hides it and keeps it
	// alive, show() shows it again with the same answer, and it is never
	// deleted, not even by a deferred delete posted while closing. A clip that
	// cannot be detected and no clip at all get no window.
	void window_is_non_modal_and_stays_alive()
	{
		Song* song = Engine::getSong();

		ClipFixture triad(song);
		addTriad(&triad.clip, 192);
		ClipFixture emptyClip(song);
		ClipFixture beat(song);
		beat.clip.addStepNote(0);

		QWidget parent;
		QMenu menu;
		DetectKeyWindow::addDetectKeyAction(&menu, &triad.clip, &parent);
		QAction* item = detectKeyItem(&menu);
		QVERIFY2(item != nullptr, "the menu item is missing");

		item->activate(QAction::Trigger);
		QCOMPARE(parent.findChildren<DetectKeyWindow*>().count(), 1);
		item->activate(QAction::Trigger);
		QCOMPARE(parent.findChildren<DetectKeyWindow*>().count(), 2);
		qDebug() << "two triggers of the item opened two windows";

		DetectKeyWindow* window = parent.findChildren<DetectKeyWindow*>().first();
		QCOMPARE(window->windowTitle(), QStringLiteral("Detect key"));
		QCOMPARE(window->windowModality(), Qt::NonModal);
		QVERIFY(window->isWindow());
		QVERIFY(window->isVisible());
		QVERIFY2(window->parentWidget() == &parent, "the window is not parented to "
			"the widget the item was given");
		QCOMPARE(window->testAttribute(Qt::WA_DeleteOnClose), false);

		const QString keyLine = window->keyText();
		const QPointer<DetectKeyWindow> windowStays(window);

		QVERIFY(window->close());
		QCOMPARE(window->isVisible(), false);
		QVERIFY2(window->parentWidget() == &parent, "closing changed the parent");
		QVERIFY(windowStays != nullptr);

		// Nothing a closing window posted - a deferred delete being the way a
		// window that means to destroy itself does it - takes it away.
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(windowStays != nullptr, "the window destroyed itself");

		window->show();
		QVERIFY(window->isVisible());
		QCOMPARE(window->keyText(), keyLine);
		QCOMPARE(window->hasKey(), true);
		qDebug().noquote() << QStringLiteral("shown again after close(): still \"%1\"")
			.arg(window->keyText());

		// Nothing for a clip with no notes, and nothing for no clip - no window
		// and no detection at all.
		QVERIFY2(DetectKeyWindow::detectKey(&emptyClip.clip, nullptr, &parent) == nullptr,
			"an empty clip got a window");
		QVERIFY2(DetectKeyWindow::detectKey(nullptr, nullptr, &parent) == nullptr,
			"a null clip got a window");
		QCOMPARE(parent.findChildren<DetectKeyWindow*>().count(), 2);

		// The item of an empty clip is disabled, and triggering it anyway opens
		// nothing.
		QMenu emptyMenu;
		DetectKeyWindow::addDetectKeyAction(&emptyMenu, &emptyClip.clip, &parent);
		QAction* emptyItem = detectKeyItem(&emptyMenu);
		QVERIFY2(emptyItem != nullptr, "the menu item is missing");
		QCOMPARE(emptyItem->isEnabled(), false);
		emptyItem->activate(QAction::Trigger);
		QCOMPARE(parent.findChildren<DetectKeyWindow*>().count(), 2);
	}

	// The item itself: exactly one per call, text "Detect key", no icon, and
	// its enabled state is canDetectKey() - on for the triad and for a beat
	// clip with steps, off for a clip with no notes, for a clip whose only note
	// has length 0, and for no clip. A menu that is not there is left alone.
	void menu_item_is_disabled_for_an_empty_clip()
	{
		Song* song = Engine::getSong();

		ClipFixture triad(song);
		addTriad(&triad.clip, 192);
		ClipFixture beat(song);
		beat.clip.addStepNote(0);
		beat.clip.addStepNote(1);
		ClipFixture noNotes(song);
		ClipFixture zeroLength(song);
		addNote(&zeroLength.clip, 69, 0, 0);

		struct Case
		{
			MidiClip* clip;
			bool enabled;
		};
		const QList<Case> cases = {
			{&triad.clip, true},
			{&beat.clip, true},
			{&noNotes.clip, false},
			{&zeroLength.clip, false},
			{nullptr, false},
		};
		for (const Case& testCase : cases)
		{
			QMenu menu;
			DetectKeyWindow::addDetectKeyAction(&menu, testCase.clip, nullptr);
			QCOMPARE(howMany(&menu), 1);
			QAction* item = detectKeyItem(&menu);
			QVERIFY2(item != nullptr, "the menu item is missing");
			QCOMPARE(item->isEnabled(), testCase.enabled);
			qDebug().noquote() << QStringLiteral("item \"Detect key\" enabled=%1 for "
				"clip %2").arg(int(testCase.enabled))
				.arg(testCase.clip == nullptr ? "none"
					: QStringLiteral("%1 notes").arg(int(testCase.clip->notes().size())));
		}

		// No icon, and it is the last thing the clip's menu adds.
		QMenu menu;
		DetectKeyWindow::addDetectKeyAction(&menu, &triad.clip, nullptr);
		QAction* item = detectKeyItem(&menu);
		QVERIFY2(item != nullptr, "the menu item is missing");
		QCOMPARE(item->icon().isNull(), true);
		QCOMPARE(menu.actions().last(), item);

		// Two calls on one menu, because the item is added once per menu.
		DetectKeyWindow::addDetectKeyAction(&menu, &triad.clip, nullptr);
		QCOMPARE(howMany(&menu), 2);

		// A menu that is not there is simply ignored.
		DetectKeyWindow::addDetectKeyAction(nullptr, &triad.clip, nullptr);
	}

	// There is no GUI in a test, so there is no piano roll to mark: the current
	// roll is null, and a window built with a null roll marks nothing - with an
	// answer and without one.
	void mark_needs_a_piano_roll()
	{
		Song* song = Engine::getSong();

		QVERIFY2(DetectKeyWindow::pianoRoll() == nullptr,
			"a test has no GUI, so there is no piano roll to mark");

		ClipFixture triad(song);
		addTriad(&triad.clip, 192);
		const QStringList clipBefore = snapshot(triad.clip);

		QWidget parent;
		DetectKeyWindow* window = DetectKeyWindow::detectKey(&triad.clip, nullptr, &parent);
		QVERIFY2(window != nullptr, "no window for a clip with notes");
		QCOMPARE(window->hasKey(), true);
		const QStringList linesBefore = linesOf(window);

		window->markInPianoRoll();
		window->markInPianoRoll();
		QCOMPARE(linesOf(window), linesBefore);
		QCOMPARE(window->hasKey(), true);
		QCOMPARE(snapshot(triad.clip), clipBefore);
		QVERIFY(window->isVisible());
		qDebug() << "no GUI here: pianoRoll() is null and marking changes nothing";

		// The same without an answer.
		ClipFixture chromatic(song);
		for (int key = 60; key <= 71; ++key)
		{
			addNote(&chromatic.clip, key, 192, key * 192);
		}
		DetectKeyWindow* noKey = DetectKeyWindow::detectKey(&chromatic.clip, nullptr, &parent);
		QVERIFY2(noKey != nullptr, "no window for a clip with notes");
		QCOMPARE(noKey->hasKey(), false);
		noKey->markInPianoRoll();
		QCOMPARE(noKey->messageText(), QStringLiteral("No key found."));
	}

	// The two selectors, on models built exactly like the constructor builds
	// them: the key list is "No key" plus the twelve note names, so a pitch
	// class is entry pitch class + 1; the scale is picked by its exact name,
	// "Minor" (18) being a different entry from "Harmonic minor" (2). The wrap
	// is a real modulo 12 in both directions. A list with no entry of that
	// exact name changes neither model, and a list that starts with it selects
	// entry 0.
	void selectors_point_at_the_detected_key()
	{
		ComboBoxModel keyModel;
		buildKeyModel(keyModel);
		ComboBoxModel scaleModel;
		buildScaleModel(scaleModel);

		// The measured lists: 13 keys and 23 scales.
		QCOMPARE(keyModel.size(), 13);
		QCOMPARE(keyModel.itemText(0), QStringLiteral("No key"));
		QCOMPARE(keyModel.itemText(1), QStringLiteral("C"));
		QCOMPARE(keyModel.itemText(10), QStringLiteral("A"));
		QCOMPARE(keyModel.itemText(12), QStringLiteral("B"));
		QCOMPARE(scaleModel.size(), 23);
		QCOMPARE(scaleModel.itemText(0), QStringLiteral("No scale"));
		qDebug().noquote() << QStringLiteral("the scale list is: %1")
			.arg([&scaleModel]() {
				QStringList names;
				for (int i = 0; i < scaleModel.size(); ++i) { names << scaleModel.itemText(i); }
				return names.join(", ");
			}());

		// "Minor" and "Harmonic minor" are different entries, and findText is
		// the exact match that picks the one the detected key asks for.
		const int minorEntry = scaleModel.findText(QStringLiteral("Minor"));
		const int harmonicEntry = scaleModel.findText(QStringLiteral("Harmonic minor"));
		QCOMPARE(minorEntry, 18);
		QCOMPARE(harmonicEntry, 2);
		QVERIFY2(minorEntry != harmonicEntry, "\"Minor\" and \"Harmonic minor\" are "
			"the same entry");
		QCOMPARE(scaleModel.itemText(minorEntry), QStringLiteral("Minor"));
		QCOMPARE(scaleModel.itemText(harmonicEntry), QStringLiteral("Harmonic minor"));
		QCOMPARE(scaleModel.findText(QStringLiteral("minor")), -1);

		// A-C-E: tonic 9, the estimator's minor mode.
		Song* song = Engine::getSong();
		ClipFixture triad(song);
		addTriad(&triad.clip, 192);
		const auto estimate = detectClipKey(&triad.clip);
		QVERIFY(estimate.has_value());
		PianoRoll::setKeyAndScale(keyModel, scaleModel, estimate->tonic, estimate->mode);
		QCOMPARE(keyModel.value(), 10);
		QCOMPARE(keyModel.currentText(), QStringLiteral("A"));
		QCOMPARE(scaleModel.value(), 18);
		QCOMPARE(scaleModel.currentText(), QStringLiteral("Minor"));
		qDebug().noquote() << QStringLiteral("the detected key points the selectors at "
			"key entry %1 \"%2\" and scale entry %3 \"%4\"")
			.arg(keyModel.value()).arg(keyModel.currentText())
			.arg(scaleModel.value()).arg(scaleModel.currentText());

		PianoRoll::setKeyAndScale(keyModel, scaleModel, 0, KeyMode::Major);
		QCOMPARE(keyModel.value(), 1);
		QCOMPARE(keyModel.currentText(), QStringLiteral("C"));
		QCOMPARE(scaleModel.value(), 1);
		QCOMPARE(scaleModel.currentText(), QStringLiteral("Major"));

		// The wrap is a real modulo 12, in both directions; the entry is the
		// pitch class plus one.
		const struct
		{
			int pitchClass;
			int entry;
			const char* name;
		} wrapped[] = {
			{9, 10, "A"}, {11, 12, "B"}, {12, 1, "C"}, {23, 12, "B"},
			{-1, 12, "B"}, {-12, 1, "C"}, {-13, 12, "B"}
		};
		for (const auto& entry : wrapped)
		{
			buildKeyModel(keyModel);
			buildScaleModel(scaleModel);
			PianoRoll::setKeyAndScale(keyModel, scaleModel, entry.pitchClass, KeyMode::Major);
			QCOMPARE(keyModel.value(), entry.entry);
			QCOMPARE(keyModel.currentText(), QString::fromLatin1(entry.name));
			QCOMPARE(scaleModel.value(), 1);
		}

		// A scale list with no entry named exactly "Minor" leaves both models
		// exactly where they were - no half-applied selection.
		ComboBoxModel keyWithoutScale;
		buildKeyModel(keyWithoutScale);
		keyWithoutScale.setValue(5);
		ComboBoxModel otherScale;
		otherScale.addItem(QStringLiteral("No scale"));
		otherScale.addItem(QStringLiteral("Harmonic minor"));
		otherScale.addItem(QStringLiteral("Major"));
		otherScale.setValue(1);
		PianoRoll::setKeyAndScale(keyWithoutScale, otherScale, 9, KeyMode::Minor);
		QCOMPARE(keyWithoutScale.value(), 5);
		QCOMPARE(otherScale.value(), 1);

		// Index 0 is a found entry like any other: only -1 means "not found".
		ComboBoxModel firstKey;
		buildKeyModel(firstKey);
		firstKey.setValue(0);
		ComboBoxModel startsWithMajor;
		startsWithMajor.addItem(QStringLiteral("Major"));
		startsWithMajor.addItem(QStringLiteral("Other"));
		startsWithMajor.setValue(1);
		PianoRoll::setKeyAndScale(firstKey, startsWithMajor, 3, KeyMode::Major);
		QCOMPARE(startsWithMajor.value(), 0);
		QCOMPARE(startsWithMajor.currentText(), QStringLiteral("Major"));
		QCOMPARE(firstKey.value(), 4);
	}
};

QTEST_MAIN(DetectKeyWindowTest)

#include "DetectKeyWindowTest.moc"
