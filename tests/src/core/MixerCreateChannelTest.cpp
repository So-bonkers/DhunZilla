/*
 * MixerCreateChannelTest.cpp - unit tests for Mixer::createChannel() holding the
 *                              audio engine's change lock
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

#include <atomic>
#include <chrono>
#include <thread>

#include "AudioEngine.h"
#include "Engine.h"
#include "Mixer.h"

using namespace std::chrono_literals;

namespace
{

/*
 * The state a channel that was just created must be in - the defaults clearChannel()
 * gives it: its index, the default name, exactly one send of 1.0 to master, no
 * receives, full volume, neither muted nor soloed and no colour.
 */
void verifyDefaultChannel(lmms::mix_ch_t index)
{
	using namespace lmms;

	MixerChannel* channel = Engine::mixer()->mixerChannel(index);
	QVERIFY(channel != nullptr);
	QVERIFY(channel->m_name == QString("Channel %1").arg(index));
	QVERIFY(channel->m_sends.size() == 1);
	if (channel->m_sends.size() != 1)
	{
		return;
	}
	QVERIFY(channel->m_sends[0]->sender() == channel);
	QVERIFY(channel->m_sends[0]->receiver() == Engine::mixer()->mixerChannel(0));
	QVERIFY(channel->m_sends[0]->amount()->value() == 1.0f);
	QVERIFY(channel->m_receives.empty());
	QVERIFY(channel->index() == static_cast<int>(index));
	QVERIFY(channel->m_volumeModel.value() == 1.0f);
	QVERIFY(!channel->m_muteModel.value());
	QVERIFY(!channel->m_soloModel.value());
	QVERIFY(!channel->color().has_value());
}

/*
 * Joins a std::thread on scope exit, so that a failed QVERIFY in the middle of a test
 * (QVERIFY returns from the test function) cannot leave a joinable thread behind -
 * that would end the whole test binary with std::terminate instead of a clean FAIL.
 */
class Joiner
{
public:
	explicit Joiner(std::thread& thread) :
		m_thread(thread)
	{
	}
	~Joiner()
	{
		if (m_thread.joinable())
		{
			m_thread.join();
		}
	}

private:
	std::thread& m_thread;
};

} // namespace

/*
 * Mixer::createChannel() inserts into Mixer::m_mixerChannels, whose storage the audio
 * thread reads during every rendered period - the push_back() can reallocate it and
 * free memory the audio thread is still reading. So createChannel() has to wait for
 * the audio engine's change lock, like deleteChannel() and createRoute() already do,
 * and hold it over the whole channel set-up.
 *
 * Nothing here is a stress test: every wait is bounded, every thread is joined, and no
 * thread but the engine's own ever renders.
 */
class MixerCreateChannelTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		using namespace lmms;
		// a render-only engine: its dummy audio device runs its periods in a thread of
		// its own and takes the change lock for every one of them
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		using namespace lmms;
		Engine::destroy();
	}

	// The audio thread holds the change lock for a whole period, so a createChannel()
	// that does not wait for it races the audio thread. A helper thread holds the lock
	// and createChannel() must not get past its guard while that happens.
	void createchannel_waits_while_another_thread_holds_the_change_lock()
	{
		using namespace lmms;

		const mix_ch_t channelsBefore = Engine::mixer()->numChannels();

		std::atomic<bool> helperHoldsTheLock{false};
		std::atomic<bool> helperMayLetGo{false};
		std::atomic<bool> callReturned{false};
		int returnedIndex = -1;

		// helper: take the change lock and keep it until told to let go - never longer
		// than 5 s, so that no wait in this test can run unbounded
		std::thread helper(
			[&]()
			{
				Engine::audioEngine()->requestChangeInModel();
				helperHoldsTheLock = true;
				const auto latestRelease = std::chrono::steady_clock::now() + 5000ms;
				while (!helperMayLetGo && std::chrono::steady_clock::now() < latestRelease)
				{
					std::this_thread::sleep_for(2ms);
				}
				Engine::audioEngine()->doneChangeInModel();
			});
		const Joiner joinHelper{helper};

		// only once the helper really holds the lock: the caller must not be able to win
		// the lock before the helper does
		QTRY_VERIFY_WITH_TIMEOUT(helperHoldsTheLock.load(), 5000);

		// the call under test - it must block in the guard of createChannel()
		std::thread caller(
			[&]()
			{
				returnedIndex = Engine::mixer()->createChannel();
				callReturned = true;
			});
		const Joiner joinCaller{caller};

		// one wait of at least 300 ms with the helper holding the lock: the call must
		// not have returned and the channel vector must not have grown
		const auto endOfWait = std::chrono::steady_clock::now() + 400ms;
		while (std::chrono::steady_clock::now() < endOfWait)
		{
			QVERIFY(!callReturned.load());
			QVERIFY(Engine::mixer()->numChannels() == channelsBefore);
			QTest::qWait(5);
		}

		// hand the lock back: the call finishes and does its work
		helperMayLetGo = true;
		helper.join();

		QTRY_VERIFY_WITH_TIMEOUT(callReturned.load(), 5000);
		caller.join();

		QVERIFY(returnedIndex == static_cast<int>(channelsBefore));
		QVERIFY(Engine::mixer()->numChannels() == static_cast<mix_ch_t>(channelsBefore + 1));
		verifyDefaultChannel(returnedIndex);

		// the guard gave the lock back when createChannel() returned: another thread can
		// take it again
		std::atomic<bool> lockIsFreeAgain{false};
		std::thread checker(
			[&]()
			{
				Engine::audioEngine()->requestChangeInModel();
				lockIsFreeAgain = true;
				Engine::audioEngine()->doneChangeInModel();
			});
		const Joiner joinChecker{checker};
		QTRY_VERIFY_WITH_TIMEOUT(lockIsFreeAgain.load(), 5000);
		checker.join();
	}

	// The change lock is a recursive mutex, and createChannel() guards it a second time
	// for a thread that already holds it - clearChannel() -> deleteChannelSend() and
	// createChannelSend() -> createRoute() guard it a third time. All of that nests.
	void createchannel_does_not_deadlock_when_the_caller_holds_the_change_lock()
	{
		using namespace lmms;

		const mix_ch_t channelsBefore = Engine::mixer()->numChannels();

		Engine::audioEngine()->requestChangeInModel();
		const int index = Engine::mixer()->createChannel();
		Engine::audioEngine()->doneChangeInModel();

		QVERIFY(index == static_cast<int>(channelsBefore));
		QVERIFY(Engine::mixer()->numChannels() == static_cast<mix_ch_t>(channelsBefore + 1));
		verifyDefaultChannel(index);
	}

	// Nothing about the returned index, the channel count or the set-up of the new
	// channel changed.
	void the_added_channel_and_its_default_setup_are_unchanged()
	{
		using namespace lmms;

		const mix_ch_t channelsBefore = Engine::mixer()->numChannels();

		const int first = Engine::mixer()->createChannel();
		const int second = Engine::mixer()->createChannel();

		QVERIFY(first == static_cast<int>(channelsBefore));
		QVERIFY(second == first + 1);
		QVERIFY(Engine::mixer()->numChannels() == static_cast<mix_ch_t>(channelsBefore + 2));
		verifyDefaultChannel(first);
		verifyDefaultChannel(second);
	}

	// The solo handling at the end of createChannel() stays: a channel created while
	// another one is soloed starts muted and remembers its previous mute state.
	void a_channel_created_while_another_one_is_soloed_is_still_muted()
	{
		using namespace lmms;

		const int soloed = Engine::mixer()->createChannel();
		Engine::mixer()->mixerChannel(soloed)->m_soloModel.setValue(true);
		Engine::mixer()->toggledSolo();
		QVERIFY(Engine::mixer()->mixerChannel(soloed)->m_soloModel.value());

		const int created = Engine::mixer()->createChannel();
		QVERIFY(Engine::mixer()->mixerChannel(created)->m_muteModel.value());
		QVERIFY(!Engine::mixer()->mixerChannel(created)->m_muteBeforeSolo);

		// undo the solo - the channel is unmuted again, so the other slots of this test
		// start from a mixer with nothing soloed and nothing muted
		Engine::mixer()->mixerChannel(soloed)->m_soloModel.setValue(false);
		Engine::mixer()->toggledSolo();
		QVERIFY(!Engine::mixer()->mixerChannel(created)->m_muteModel.value());
		QVERIFY(!Engine::mixer()->mixerChannel(soloed)->m_muteModel.value());
	}

};

QTEST_GUILESS_MAIN(MixerCreateChannelTest)
#include "MixerCreateChannelTest.moc"
