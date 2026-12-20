/**
 * @file tests/unit/platform/macos/test_display_policy.cpp
 * @brief Tests for the macOS lid, exclusive layout, capture recovery, wake, virtual display size and serial, remembered position, and display-off-after-disconnect decisions.
 */
// test includes
#include "../../../tests_common.h"

// standard includes
#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <vector>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

// local includes
#include <src/platform/macos/display_policy.h>

using namespace platf::macos_display_policy;
using namespace std::literals;

TEST(MacosLidClosePolicy, QuitsTheAppAndEndsRemoteStreamsWithIt) {
  // A game, a Remote Monitor, and a Remote Input stream: the app's exit ends only the game's.
  const auto plan = plan_lid_close(true, {stream_role_e::app, stream_role_e::remote, stream_role_e::remote}, true);
  EXPECT_TRUE(plan.quit_app);
  EXPECT_EQ(plan.end_streams, (std::vector<std::size_t> {1, 2}));
}

TEST(MacosLidClosePolicy, EndsRemoteOnlyStreams) {
  const auto plan = plan_lid_close(true, {stream_role_e::remote, stream_role_e::remote}, false);
  EXPECT_FALSE(plan.quit_app);
  EXPECT_EQ(plan.end_streams, (std::vector<std::size_t> {0, 1}));
}

TEST(MacosLidClosePolicy, RemoteStreamsEndEvenWhileAnAppRunsWithoutItsStream) {
  const auto plan = plan_lid_close(true, {stream_role_e::remote}, true);
  EXPECT_TRUE(plan.quit_app);
  EXPECT_EQ(plan.end_streams, (std::vector<std::size_t> {0}));
}

TEST(MacosLidClosePolicy, LeavesTheAppsStreamsToItsExit) {
  const auto plan = plan_lid_close(true, {stream_role_e::app}, true);
  EXPECT_TRUE(plan.quit_app);
  EXPECT_TRUE(plan.end_streams.empty());
}

TEST(MacosLidClosePolicy, EndsStreamsWhenNoAppRuns) {
  const auto plan = plan_lid_close(true, {stream_role_e::app, stream_role_e::app}, false);
  EXPECT_FALSE(plan.quit_app);
  EXPECT_EQ(plan.end_streams, (std::vector<std::size_t> {0, 1}));
}

TEST(MacosLidClosePolicy, DoesNothingWithoutStreams) {
  for (const bool app_running : {true, false}) {
    const auto plan = plan_lid_close(true, {}, app_running);
    EXPECT_FALSE(plan.quit_app);
    EXPECT_TRUE(plan.end_streams.empty());
  }
}

TEST(MacosLidClosePolicy, KeepsStreamingWhenTheSettingIsOff) {
  for (const bool app_running : {true, false}) {
    const auto plan = plan_lid_close(false, {stream_role_e::app, stream_role_e::remote}, app_running);
    EXPECT_FALSE(plan.quit_app);
    EXPECT_TRUE(plan.end_streams.empty());
  }
}

TEST(MacosExclusiveLayoutPolicy, NothingToDoWhenOnlyTheStreamsDisplaysAreOn) {
  const auto plan = plan_exclusive_layout({5}, {5}, {1});
  EXPECT_TRUE(plan.turn_off.empty());
  EXPECT_TRUE(plan.newly_tracked.empty());
}

TEST(MacosExclusiveLayoutPolicy, TurnsOffTheBuiltInDisplayWhenTheLidReopens) {
  // The built-in display (1) was turned off when the stream started and came back with the lid.
  const auto plan = plan_exclusive_layout({1, 5}, {5}, {1});
  EXPECT_EQ(plan.turn_off, (std::vector<display_id_t> {1}));
  EXPECT_TRUE(plan.newly_tracked.empty());
}

TEST(MacosExclusiveLayoutPolicy, TracksDisplaysThatAppearDuringTheSession) {
  // Started with the lid closed, so nothing was turned off; then the lid opened and a monitor was plugged in.
  const auto plan = plan_exclusive_layout({1, 5, 9}, {5}, {});
  EXPECT_EQ(plan.turn_off, (std::vector<display_id_t> {1, 9}));
  EXPECT_EQ(plan.newly_tracked, (std::vector<display_id_t> {1, 9}));
}

TEST(MacosExclusiveLayoutPolicy, LeavesRemoteMonitorsOn) {
  const auto plan = plan_exclusive_layout({1, 5, 7, 8}, {5, 7, 8}, {1});
  EXPECT_EQ(plan.turn_off, (std::vector<display_id_t> {1}));
}

TEST(MacosExclusiveLayoutPolicy, LeavesNewDisplaysAloneWhileARemoteMonitorIsBeingMade) {
  // 7 is a Remote Monitor that's online but not yet published; 1 is the built-in display, already
  // turned off once and back with the lid.
  const auto plan = plan_exclusive_layout({1, 5, 7}, {5}, {1}, true);
  EXPECT_EQ(plan.turn_off, (std::vector<display_id_t> {1}));
  EXPECT_TRUE(plan.newly_tracked.empty());
}

TEST(MacosExclusiveLayoutPolicy, InitialLayoutWaitsForARemoteMonitorBeingMade) {
  // The game's display (5) comes up while a Remote Monitor (7) is still being made.
  const auto pending = plan_exclusive_layout({1, 5, 7}, {5}, {}, true);
  EXPECT_TRUE(pending.turn_off.empty());
  // Once it's published, only the physical display is turned off.
  const auto published = plan_exclusive_layout({1, 5, 7}, {5, 7}, {}, false);
  EXPECT_EQ(published.turn_off, (std::vector<display_id_t> {1}));
}

TEST(MacosExclusiveLayoutPolicy, ModeReplacementKeepsTheRemoteMonitorOn) {
  // The old Remote Monitor display (7) is gone and its replacement (8) is still being made.
  const auto plan = plan_exclusive_layout({5, 8}, {5}, {1}, true);
  EXPECT_TRUE(plan.turn_off.empty());
}

TEST(MacosExclusiveLayoutPolicy, IgnoresDuplicateEntries) {
  const auto plan = plan_exclusive_layout({1, 1, 5}, {5}, {});
  EXPECT_EQ(plan.turn_off, (std::vector<display_id_t> {1}));
  EXPECT_EQ(plan.newly_tracked, (std::vector<display_id_t> {1}));
}

TEST(MacosAttemptBudget, StopsAfterTheLimitWithinTheWindow) {
  attempt_budget_t budget {3, 60s};
  const auto start = clock::time_point {};
  EXPECT_TRUE(budget.try_spend(start));
  EXPECT_TRUE(budget.try_spend(start + 1s));
  EXPECT_TRUE(budget.try_spend(start + 2s));
  EXPECT_FALSE(budget.try_spend(start + 3s));
  EXPECT_FALSE(budget.try_spend(start + 59s));
}

TEST(MacosAttemptBudget, RecoversAsOldAttemptsAge) {
  attempt_budget_t budget {2, 10s};
  const auto start = clock::time_point {};
  EXPECT_TRUE(budget.try_spend(start));
  EXPECT_TRUE(budget.try_spend(start + 5s));
  EXPECT_FALSE(budget.try_spend(start + 9s));
  EXPECT_TRUE(budget.try_spend(start + 10s));
  EXPECT_FALSE(budget.try_spend(start + 11s));
  EXPECT_TRUE(budget.try_spend(start + 15s));
}

TEST(MacosAttemptBudget, ResetForgetsAttempts) {
  attempt_budget_t budget {1, 60s};
  const auto start = clock::time_point {};
  EXPECT_TRUE(budget.try_spend(start));
  EXPECT_FALSE(budget.try_spend(start + 1s));
  budget.reset();
  EXPECT_TRUE(budget.try_spend(start + 2s));
}

TEST(MacosDisplayPresence, BriefDropoutsDontCount) {
  display_presence_t presence {2s};
  const auto start = clock::time_point {};
  EXPECT_FALSE(presence.lost(false, start));
  EXPECT_FALSE(presence.lost(false, start + 1s));
  EXPECT_FALSE(presence.lost(true, start + 1500ms));
  EXPECT_FALSE(presence.lost(false, start + 2500ms));
  EXPECT_FALSE(presence.lost(false, start + 4s));
}

TEST(MacosDisplayPresence, LostAfterTheGracePeriod) {
  display_presence_t presence {2s};
  const auto start = clock::time_point {};
  EXPECT_FALSE(presence.lost(false, start));
  EXPECT_TRUE(presence.lost(false, start + 2s));
  EXPECT_TRUE(presence.lost(false, start + 3s));
  EXPECT_FALSE(presence.lost(true, start + 4s));
}

namespace {
  /// Records what cover_and_turn_off() does, and fails where a test asks it to.
  struct fake_safeguards_t {
    bool marker_write_fails = false;
    bool helper_fails = false;
    bool turn_off_fails = false;

    std::optional<std::vector<display_id_t>> marker;
    std::vector<std::vector<display_id_t>> helpers_started;
    std::vector<std::pair<int, bool>> helpers_stopped;  ///< pid, and whether "done" was sent.
    std::vector<std::vector<display_id_t>> turned_off;
    int next_pid = 100;

    safeguard_ops_t ops() {
      return {
        .write_marker = [this](const auto &ids) {
          if (marker_write_fails) {
            marker = std::vector<display_id_t> {0xBAD};  // partly written
            return false;
          }
          marker = ids;
          return true;
        },
        .remove_marker = [this]() {
          marker.reset();
        },
        .start_helper = [this](const auto &ids) {
          if (helper_fails) {
            return restore_helper_t {};
          }
          helpers_started.push_back(ids);
          return restore_helper_t {next_pid++, 3};
        },
        .stop_helper = [this](restore_helper_t &helper, const bool restored) {
          helpers_stopped.emplace_back(helper.pid, restored);
          helper = {};
        },
        .turn_off = [this](const auto &ids) {
          if (turn_off_fails) {
            return false;
          }
          turned_off.push_back(ids);
          return true;
        },
      };
    }
  };
}  // namespace

TEST(MacosSafeguards, SpawnedHelperKeepsLockAfterParentCloses) {
  const auto path = std::filesystem::temp_directory_path() / ("sunshine-restore-" + std::to_string(getpid()));
  restore_lock_t session, reconnect;
  ASSERT_TRUE(session.try_acquire(path));
  int pipe_fds[2];
  ASSERT_EQ(pipe(pipe_fds), 0);
  ASSERT_EQ(fcntl(pipe_fds[1], F_SETFD, FD_CLOEXEC), 0);
  // Use the actual spawn actions. The shell waits for stdin EOF in place of AppKit.
  pid_t child = -1;
  ASSERT_EQ(spawn_restore_helper(child, "/bin/sh", "-s", session.fd(), pipe_fds[0], {1}), 0);
  close(pipe_fds[0]);
  session.release();
  EXPECT_FALSE(reconnect.try_acquire(path));
  close(pipe_fds[1]);
  int status = 0;
  ASSERT_EQ(waitpid(child, &status, 0), child);
  EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
  EXPECT_TRUE(reconnect.try_acquire(path));
  std::filesystem::remove(path);
}

TEST(MacosSafeguards, RetriesUnlockedWithFreshMarkerAndStopsWhenRemoved) {
  const auto path = std::filesystem::temp_directory_path() / ("sunshine-retry-" + std::to_string(getpid()));
  restore_lock_t helper, probe;
  ASSERT_TRUE(helper.try_acquire(path));
  std::vector<display_id_t> marker {1};
  std::vector<std::chrono::seconds> delays;
  int attempts = 0;
  restore_with_backoff(helper, path, marker, [&] {
    EXPECT_FALSE(probe.try_acquire(path));
    return marker;
  }, [&](const auto &ids) {
    EXPECT_FALSE(probe.try_acquire(path));
    EXPECT_EQ(ids, marker);
    return ++attempts > 12;  // Bound the test even if a missing marker is ignored.
  }, [&](auto delay) {
    EXPECT_TRUE(probe.try_acquire(path));
    probe.release();
    delays.push_back(delay);
    if (attempts == 12) marker.clear();
    else ++marker.front();
  });
  EXPECT_EQ(attempts, 12);
  EXPECT_EQ(delays, (std::vector<std::chrono::seconds> {5s, 10s, 20s, 40s, 60s, 60s, 60s, 60s, 60s, 60s, 60s, 60s}));
  std::filesystem::remove(path);
}

TEST(MacosSafeguards, ReconnectDuringBackoffStopsHelperBeforeReadingMarker) {
  const auto path = std::filesystem::temp_directory_path() / ("sunshine-reconnect-" + std::to_string(getpid()));
  restore_lock_t helper, reconnect;
  ASSERT_TRUE(helper.try_acquire(path));
  int attempts = 0;
  restore_with_backoff(helper, path, {1}, [&] {
    EXPECT_EQ(attempts, 0) << "must not read the new session's marker";
    return std::vector<display_id_t> {};
  }, [&](const auto &ids) {
    EXPECT_EQ(ids, (std::vector<display_id_t> {1}));
    return ++attempts > 1;
  }, [&](auto) {
    EXPECT_TRUE(reconnect.try_acquire(path));
  });
  EXPECT_EQ(attempts, 1);
  EXPECT_EQ(helper.fd(), -1);
  std::filesystem::remove(path);
}

TEST(MacosSafeguards, FailedTakeoverKeepsHelperForInheritedDisplays) {
  fake_safeguards_t fake;
  fake.turn_off_fails = true;
  restore_helper_t helper;
  EXPECT_EQ(cover_and_turn_off(fake.ops(), helper, {1}, {1, 2}, {2}), cover_result_e::turn_off_failed);
  EXPECT_EQ(fake.marker, (std::vector<display_id_t> {1}));
  ASSERT_TRUE(helper.running());
  EXPECT_TRUE(fake.helpers_stopped.empty());
  const auto path = std::filesystem::temp_directory_path() / ("sunshine-rollback-" + std::to_string(getpid()));
  restore_lock_t lock;
  ASSERT_TRUE(lock.try_acquire(path));
  std::vector<display_id_t> restored;
  restore_with_backoff(lock, path, fake.helpers_started.front(), [&] { return *fake.marker; },
                       [&](const auto &ids) {
                         restored = ids;
                         return true;
                       }, [](auto) { ADD_FAILURE(); });
  EXPECT_EQ(restored, (std::vector<display_id_t> {1}));
  std::filesystem::remove(path);
}

TEST(MacosSafeguards, ReconnectPreservesDisplaysMissingFromTheOnlineList) {
  fake_safeguards_t fake;
  restore_helper_t helper;
  const std::vector<display_id_t> previous {1};
  const auto plan = plan_exclusive_layout({2, 3}, {3}, previous);
  auto covered = previous;
  covered.insert(covered.end(), plan.newly_tracked.begin(), plan.newly_tracked.end());
  EXPECT_EQ(cover_and_turn_off(fake.ops(), helper, previous, covered, plan.turn_off), cover_result_e::turned_off);
  EXPECT_EQ(fake.marker, (std::vector<display_id_t> {1, 2}));
  EXPECT_EQ(fake.helpers_started, (std::vector<std::vector<display_id_t>> {{1, 2}}));
  EXPECT_EQ(fake.turned_off, (std::vector<std::vector<display_id_t>> {{2}}));
}

TEST(MacosSafeguards, InitialSetupCoversBeforeTurningOff) {
  fake_safeguards_t fake;
  restore_helper_t helper;
  EXPECT_EQ(cover_and_turn_off(fake.ops(), helper, {}, {1, 2}, {1, 2}), cover_result_e::turned_off);
  EXPECT_EQ(fake.marker, (std::vector<display_id_t> {1, 2}));
  EXPECT_EQ(fake.helpers_started, (std::vector<std::vector<display_id_t>> {{1, 2}}));
  EXPECT_EQ(fake.turned_off, (std::vector<std::vector<display_id_t>> {{1, 2}}));
  EXPECT_TRUE(helper.running());
  EXPECT_TRUE(fake.helpers_stopped.empty());
}

TEST(MacosSafeguards, InitialSetupTurnsNothingOffWhenTheMarkerCantBeWritten) {
  fake_safeguards_t fake;
  fake.marker_write_fails = true;
  restore_helper_t helper;
  EXPECT_EQ(cover_and_turn_off(fake.ops(), helper, {}, {1, 2}, {1, 2}), cover_result_e::safeguards_failed);
  EXPECT_TRUE(fake.turned_off.empty());
  EXPECT_TRUE(fake.helpers_started.empty());
  EXPECT_FALSE(fake.marker);
  EXPECT_FALSE(helper.running());
}

TEST(MacosSafeguards, InitialSetupTurnsNothingOffWhenTheHelperCantStart) {
  // Covers both a failed pipe and a failed spawn: either way start_watchdog() returns no helper.
  fake_safeguards_t fake;
  fake.helper_fails = true;
  restore_helper_t helper;
  EXPECT_EQ(cover_and_turn_off(fake.ops(), helper, {}, {1, 2}, {1, 2}), cover_result_e::safeguards_failed);
  EXPECT_TRUE(fake.turned_off.empty());
  EXPECT_FALSE(fake.marker);
  EXPECT_FALSE(helper.running());
}

TEST(MacosSafeguards, InitialSetupUndoesTheSafeguardsWhenTurningOffFails) {
  fake_safeguards_t fake;
  fake.turn_off_fails = true;
  restore_helper_t helper;
  EXPECT_EQ(cover_and_turn_off(fake.ops(), helper, {}, {1, 2}, {1, 2}), cover_result_e::turn_off_failed);
  EXPECT_FALSE(fake.marker);
  EXPECT_EQ(fake.helpers_stopped, (std::vector<std::pair<int, bool>> {{100, true}}));
  EXPECT_FALSE(helper.running());
}

TEST(MacosSafeguards, HotplugReplacesTheHelperOnlyOnceTheDisplayIsOff) {
  fake_safeguards_t fake;
  restore_helper_t helper {42, 7};
  fake.marker = std::vector<display_id_t> {1};
  EXPECT_EQ(cover_and_turn_off(fake.ops(), helper, {1}, {1, 9}, {9}), cover_result_e::turned_off);
  EXPECT_EQ(fake.marker, (std::vector<display_id_t> {1, 9}));
  EXPECT_EQ(fake.turned_off, (std::vector<std::vector<display_id_t>> {{9}}));
  EXPECT_EQ(helper.pid, 100);
  EXPECT_EQ(fake.helpers_stopped, (std::vector<std::pair<int, bool>> {{42, true}}));
}

TEST(MacosSafeguards, HotplugKeepsTheCurrentCoverageWhenTheMarkerCantBeWritten) {
  fake_safeguards_t fake;
  restore_helper_t helper {42, 7};
  fake.marker = std::vector<display_id_t> {1};
  fake.marker_write_fails = true;
  EXPECT_EQ(cover_and_turn_off(fake.ops(), helper, {1}, {1, 9}, {9}), cover_result_e::safeguards_failed);
  EXPECT_TRUE(fake.turned_off.empty());
  EXPECT_TRUE(fake.helpers_stopped.empty());
  EXPECT_EQ(helper.pid, 42);
  EXPECT_TRUE(helper.running());
}

TEST(MacosSafeguards, HotplugKeepsTheCurrentHelperWhenTheNewOneCantStart) {
  fake_safeguards_t fake;
  restore_helper_t helper {42, 7};
  fake.marker = std::vector<display_id_t> {1};
  fake.helper_fails = true;
  EXPECT_EQ(cover_and_turn_off(fake.ops(), helper, {1}, {1, 9}, {9}), cover_result_e::safeguards_failed);
  EXPECT_TRUE(fake.turned_off.empty());
  EXPECT_TRUE(fake.helpers_stopped.empty());
  EXPECT_EQ(helper.pid, 42);
  EXPECT_EQ(fake.marker, (std::vector<display_id_t> {1}));
}

TEST(MacosSafeguards, HotplugKeepsTheCurrentHelperWhenTurningOffFails) {
  fake_safeguards_t fake;
  restore_helper_t helper {42, 7};
  fake.marker = std::vector<display_id_t> {1};
  fake.turn_off_fails = true;
  EXPECT_EQ(cover_and_turn_off(fake.ops(), helper, {1}, {1, 9}, {9}), cover_result_e::turn_off_failed);
  EXPECT_EQ(helper.pid, 42);
  EXPECT_EQ(fake.marker, (std::vector<display_id_t> {1}));
  EXPECT_EQ(fake.helpers_stopped, (std::vector<std::pair<int, bool>> {{100, true}}));
}

TEST(MacosSafeguards, RestartsAMissingHelperBeforeTurningCoveredDisplaysOffAgain) {
  // The built-in display (1) came back with the lid, but the helper covering it isn't running.
  fake_safeguards_t fake;
  restore_helper_t helper;
  fake.marker = std::vector<display_id_t> {1};
  EXPECT_EQ(cover_and_turn_off(fake.ops(), helper, {1}, {1}, {1}), cover_result_e::turned_off);
  EXPECT_EQ(fake.helpers_started, (std::vector<std::vector<display_id_t>> {{1}}));
  EXPECT_TRUE(helper.running());
}

namespace {
  /// Displays that come on some time after they're asked to, on a clock the waits advance.
  struct fake_slow_displays_t {
    std::chrono::milliseconds now {0};
    std::vector<display_id_t> active;
    std::vector<display_id_t> gone;
    std::map<display_id_t, std::chrono::milliseconds> wake_delay;  ///< Displays not listed never come on.
    int ignored_requests = 0;  ///< How many first requests do nothing, as while displays reconfigure.
    bool macos_answer = true;  ///< What a request returns, whatever it does.

    std::vector<display_id_t> requests;
    std::map<display_id_t, std::chrono::milliseconds> comes_on_at;

    bool on(const display_id_t id) const {
      const auto at = comes_on_at.find(id);
      return std::find(active.begin(), active.end(), id) != active.end() || (at != comes_on_at.end() && now >= at->second);
    }

    turn_on_ops_t ops() {
      return {
        .is_active = [this](const display_id_t id) {
          return on(id);
        },
        .is_gone = [this](const display_id_t id) {
          return std::find(gone.begin(), gone.end(), id) != gone.end();
        },
        .is_asleep = [](display_id_t) { return false; },
        .wake = [] {},
        .enable = [this](const display_id_t id) {
          requests.push_back(id);
          if (ignored_requests > 0) {
            --ignored_requests;
            return false;
          }
          if (const auto delay = wake_delay.find(id); delay != wake_delay.end() && !comes_on_at.contains(id)) {
            comes_on_at[id] = now + delay->second;
          }
          return macos_answer;
        },
        .wait = [this](const std::function<bool()> &done, const std::chrono::milliseconds timeout) {
          const auto deadline = now + timeout;
          while (!done()) {
            if (now >= deadline) {
              return false;
            }
            now += 50ms;
          }
          return true;
        },
      };
    }
  };
}  // namespace

TEST(MacosTurnBackOn, WakesAnActivePhysicalDisplayEvenWithAnAwakeMainDisplay) {
  fake_slow_displays_t displays;
  displays.active = {1, 2};
  auto ops = displays.ops();
  int wakes = 0;
  ops.is_asleep = [&](auto id) { return id == 2 && wakes < 2; };
  ops.wake = [&] { ++wakes; };
  EXPECT_TRUE(turn_back_on(ops, {1, 2}));
  EXPECT_EQ(wakes, 2);
  EXPECT_TRUE(displays.requests.empty());
}

TEST(MacosTurnBackOn, StillAsleepAfterEnableIsNotSuccessAndHelperRetriesWake) {
  fake_slow_displays_t displays;
  displays.wake_delay[1] = 100ms;
  auto ops = displays.ops();
  int wakes = 0;
  ops.is_asleep = [&](auto) { return wakes < 3; };
  ops.wake = [&] { ++wakes; };
  EXPECT_FALSE(turn_back_on(ops, {1}));
  EXPECT_EQ(wakes, 2);
  EXPECT_TRUE(turn_back_on(ops, {1}));
  EXPECT_EQ(wakes, 3);
  EXPECT_EQ(displays.requests.size(), 1u);
}

TEST(MacosTurnBackOn, LeavesDisplaysThatAreAlreadyOnAlone) {
  // Enabling a display that's already on fails, so it isn't asked.
  fake_slow_displays_t displays;
  displays.active = {1};
  EXPECT_TRUE(turn_back_on(displays.ops(), {1}));
  EXPECT_TRUE(displays.requests.empty());
  EXPECT_EQ(displays.now, 0ms);
}

TEST(MacosTurnBackOn, WaitsForASlowMonitorThatMacOSSaidFailed) {
  // As seen on a Mac mini: the request failed, and the 4K monitor came on 6.3 s later anyway.
  fake_slow_displays_t displays;
  displays.wake_delay[1] = 6300ms;
  displays.macos_answer = false;
  EXPECT_TRUE(turn_back_on(displays.ops(), {1}));
  EXPECT_EQ(displays.requests, (std::vector<display_id_t> {1}));
  EXPECT_GE(displays.now, 6300ms);
}

TEST(MacosTurnBackOn, AsksAgainWhenTheFirstRequestDidNothing) {
  fake_slow_displays_t displays;
  displays.wake_delay[1] = 500ms;
  displays.ignored_requests = 1;
  EXPECT_TRUE(turn_back_on(displays.ops(), {1}));
  EXPECT_EQ(displays.requests, (std::vector<display_id_t> {1, 1}));
  EXPECT_LT(displays.now, turn_on_timeout);
}

TEST(MacosTurnBackOn, RemovedDisplaysCountAsBack) {
  fake_slow_displays_t displays;
  displays.gone = {2};
  displays.wake_delay[1] = 100ms;
  EXPECT_TRUE(turn_back_on(displays.ops(), {1, 2}));
  EXPECT_EQ(displays.requests, (std::vector<display_id_t> {1}));
}

TEST(MacosTurnBackOn, AsksEachDisplayOnce) {
  fake_slow_displays_t displays;
  displays.wake_delay[1] = 100ms;
  displays.wake_delay[2] = 100ms;
  EXPECT_TRUE(turn_back_on(displays.ops(), {1, 2, 1}));
  EXPECT_EQ(displays.requests, (std::vector<display_id_t> {1, 2}));
}

TEST(MacosTurnBackOn, GivesUpOnADisplayThatNeverComesOn) {
  fake_slow_displays_t displays;
  displays.active = {2};
  EXPECT_FALSE(turn_back_on(displays.ops(), {1, 2}));
  EXPECT_EQ(displays.requests, (std::vector<display_id_t> {1, 1}));
  EXPECT_GE(displays.now, turn_on_timeout);
}

TEST(MacosVirtualDisplayScale, ResolutionBasedPicksRetinaAboveFullHd) {
  EXPECT_EQ(scale_percent(-1, 2420, 1668), 200);
  EXPECT_EQ(scale_percent(-1, 1920, 1201), 200);
  EXPECT_EQ(scale_percent(-1, 1921, 1080), 200);
  EXPECT_EQ(scale_percent(-1, 1920, 1200), 100);
  EXPECT_EQ(scale_percent(-1, 1280, 720), 100);
}

TEST(MacosVirtualDisplayScale, RetainKeepsMacosDefaultOfStandardDensity) {
  EXPECT_EQ(scale_percent(0, 2420, 1668), 100);
}

TEST(MacosVirtualDisplayScale, ExplicitPercentagesAreUsedAsTheyAre) {
  EXPECT_EQ(scale_percent(100, 2420, 1668), 100);
  EXPECT_EQ(scale_percent(150, 2420, 1668), 150);
  EXPECT_EQ(scale_percent(250, 1280, 720), 250);
  EXPECT_EQ(scale_percent(500, 2420, 1668), 500);
}

TEST(MacosVirtualDisplayScale, NeverDrawsSmallerThanOnePointPerPixel) {
  EXPECT_EQ(scale_percent(50, 2420, 1668), 100);
}

TEST(MacosVirtualDisplaySize, RetinaIsHalfThePixelsInPoints) {
  const auto size = virtual_display_size(3840, 2160, 200);
  EXPECT_TRUE(size.hidpi);
  EXPECT_EQ(size.width, 1920);
  EXPECT_EQ(size.height, 1080);
  EXPECT_EQ(size.pixel_width, 3840);
  EXPECT_EQ(size.pixel_height, 2160);
}

TEST(MacosVirtualDisplaySize, StandardDensityIsOnePointPerPixel) {
  const auto size = virtual_display_size(1920, 1080, 100);
  EXPECT_FALSE(size.hidpi);
  EXPECT_EQ(size.width, 1920);
  EXPECT_EQ(size.height, 1080);
  EXPECT_EQ(size.pixel_width, 1920);
  EXPECT_EQ(size.pixel_height, 1080);
}

TEST(MacosVirtualDisplaySize, OddRetinaSizesRoundDown) {
  const auto size = virtual_display_size(2161, 1081, 200);
  EXPECT_EQ(size.width, 1080);
  EXPECT_EQ(size.pixel_width, 2160);
  EXPECT_EQ(size.pixel_height, 1080);
}

TEST(MacosVirtualDisplaySize, LargerScalesLookSmallerAndRenderBelowTheStream) {
  // An 11-inch iPad Pro at 250%: everything a quarter larger than at 200%, rendered at
  // 1936x1334 and scaled up to the stream's 2420x1668.
  const auto size = virtual_display_size(2420, 1668, 250);
  EXPECT_TRUE(size.hidpi);
  EXPECT_EQ(size.width, 968);
  EXPECT_EQ(size.height, 667);
  EXPECT_EQ(size.pixel_width, 1936);
  EXPECT_EQ(size.pixel_height, 1334);
}

TEST(MacosVirtualDisplaySize, SmallerRetinaScalesRenderAboveTheStream) {
  // 150% looks like 1280x720 on a 1920x1080 stream, rendered at 2560x1440 and scaled down.
  const auto size = virtual_display_size(1920, 1080, 150);
  EXPECT_TRUE(size.hidpi);
  EXPECT_EQ(size.width, 1280);
  EXPECT_EQ(size.height, 720);
  EXPECT_EQ(size.pixel_width, 2560);
  EXPECT_EQ(size.pixel_height, 1440);
}

TEST(MacosVirtualDisplaySize, TinyModesKeepAtLeastOnePoint) {
  const auto size = virtual_display_size(2, 3, 500);
  EXPECT_EQ(size.width, 1);
  EXPECT_EQ(size.height, 1);
  EXPECT_EQ(size.pixel_width, 2);
  EXPECT_EQ(size.pixel_height, 2);
}

TEST(MacosPointerDisplay, ParsesOnlyWholeDisplayIds) {
  EXPECT_EQ(parse_display_identity("7"), std::optional<display_id_t> {7});
  EXPECT_FALSE(parse_display_identity(""));
  EXPECT_FALSE(parse_display_identity("0"));
  EXPECT_FALSE(parse_display_identity("7a"));
  EXPECT_FALSE(parse_display_identity("HDMI-A-1"));
}

TEST(MacosPointerDisplay, RemoteStartupThenANormalPrimaryDisplay) {
  // A Remote Monitor (7) started at (0, 0) with no game running; then a game made its virtual
  // display (5) the main display at (0, 0), moving 7 aside. Each stream's input stays on its own display.
  const auto is_remote = [](const display_id_t id) {
    return id == 7;
  };
  EXPECT_EQ(pointer_display(display_id_t {7}, is_remote, 5), 7u);
  EXPECT_EQ(pointer_display(display_id_t {5}, is_remote, 5), 5u);
}

TEST(MacosPointerDisplay, NormalStreamsFollowTheStreamedDisplay) {
  const auto is_remote = [](const display_id_t id) {
    return id == 7;
  };
  // Captured before the game's virtual display existed, or with no identity at all.
  EXPECT_EQ(pointer_display(display_id_t {1}, is_remote, 5), 5u);
  EXPECT_EQ(pointer_display(std::nullopt, is_remote, 5), 5u);
}

TEST(MacosPointerDisplay, AGoneRemoteMonitorFallsBackToTheStreamedDisplay) {
  const auto none = [](display_id_t) {
    return false;
  };
  EXPECT_EQ(pointer_display(display_id_t {7}, none, 1), 1u);
}

TEST(MacosPointerDisplay, TwoRemoteMonitorsStayApart) {
  // After a rearrangement, either display may sit where the other used to.
  const auto is_remote = [](const display_id_t id) {
    return id == 7 || id == 8;
  };
  EXPECT_EQ(pointer_display(display_id_t {7}, is_remote, 1), 7u);
  EXPECT_EQ(pointer_display(display_id_t {8}, is_remote, 1), 8u);
}

TEST(MacosWakePolicy, WakesWhenTheDisplaysLookAsleep) {
  EXPECT_TRUE(needs_wake(false, std::uint32_t {0x0F}));
  EXPECT_TRUE(needs_wake(false, std::nullopt));
}

TEST(MacosWakePolicy, WakesFromADarkWakeEvenWhenADisplayLooksAwake) {
  // CPU and network only, as in a dark wake.
  EXPECT_TRUE(needs_wake(true, std::uint32_t {0x09}));
}

TEST(MacosWakePolicy, LeavesAFullyAwakeMacAlone) {
  // CPU, graphics, audio, and network.
  EXPECT_FALSE(needs_wake(true, std::uint32_t {0x0F}));
}

TEST(MacosWakePolicy, TrustsTheDisplaysWhenThePowerManagerSaysNothing) {
  EXPECT_FALSE(needs_wake(true, std::nullopt));
}

TEST(MacosVirtualDisplaySerial, KeepsTheSerialWhenNoDisplayUsesIt) {
  EXPECT_EQ(free_serial(1, {}), 1u);
  EXPECT_EQ(free_serial(1, {7}), 1u);
}

TEST(MacosVirtualDisplaySerial, ATakenSerialGetsAVariantInTheTopByte) {
  EXPECT_EQ(free_serial(1, {1}), 0x01000001u);
  EXPECT_EQ(free_serial(1, {1, 0x01000001}), 0x02000001u);
}

TEST(MacosVirtualDisplaySerial, VariantsWrapAround) {
  EXPECT_EQ(free_serial(0xFF000005, {0xFF000005}), 0x00000005u);
}

TEST(MacosVirtualDisplaySerial, KeepsTheSerialWhenEveryVariantIsTaken) {
  std::vector<std::uint32_t> all;
  for (std::uint32_t variant = 0; variant < 256; ++variant) {
    all.push_back(5 + variant * 0x01000000);
  }
  EXPECT_EQ(free_serial(5, all), 5u);
}

namespace {
  /// Displays as macOS keeps them: it refuses a serial it still has.
  struct fake_displays_t {
    std::vector<std::uint32_t> in_use;  ///< Serials macOS still has.
    bool earlier_go_on_wake = false;  ///< The displays in use were released during a dark wake.
    bool refuse_all = false;  ///< macOS refuses every display, for some other reason.
    std::vector<std::uint32_t> attempts;
    int wakes = 0;

    serial_ops_t ops() {
      serial_ops_t ops;
      ops.make = [this](const std::uint32_t serial) {
        attempts.push_back(serial);
        if (refuse_all || std::find(in_use.begin(), in_use.end(), serial) != in_use.end()) {
          return false;
        }
        in_use.push_back(serial);
        return true;
      };
      ops.serials_in_use = [this]() {
        return in_use;
      };
      ops.wake = [this]() {
        ++wakes;
        if (earlier_go_on_wake) {
          in_use.clear();
        }
      };
      ops.wait = [](const std::function<bool()> &done) {
        return done();
      };
      return ops;
    }
  };
}  // namespace

TEST(MacosVirtualDisplaySerial, MakesTheDisplayWithItsOwnSerial) {
  fake_displays_t fake;
  EXPECT_EQ(make_with_free_serial(1, fake.ops()), std::optional<std::uint32_t> {1});
  EXPECT_EQ(fake.attempts, (std::vector<std::uint32_t> {1}));
  EXPECT_EQ(fake.wakes, 0);
}

TEST(MacosVirtualDisplaySerial, DoesNotWakeTheMacWhenMacOSRefusesForAnotherReason) {
  fake_displays_t fake;
  fake.refuse_all = true;
  EXPECT_EQ(make_with_free_serial(1, fake.ops()), std::nullopt);
  EXPECT_EQ(fake.attempts, (std::vector<std::uint32_t> {1}));
  EXPECT_EQ(fake.wakes, 0);
}

TEST(MacosVirtualDisplaySerial, WakesTheMacSoADisplayReleasedInADarkWakeGoes) {
  // The Desktop's display, released while the Mac was in a dark wake, still holds serial 1.
  fake_displays_t fake;
  fake.in_use = {1};
  fake.earlier_go_on_wake = true;
  EXPECT_EQ(make_with_free_serial(1, fake.ops()), std::optional<std::uint32_t> {1});
  EXPECT_EQ(fake.attempts, (std::vector<std::uint32_t> {1, 1}));
  EXPECT_EQ(fake.wakes, 1);
}

TEST(MacosVirtualDisplaySerial, UsesAnotherSerialWhenTheEarlierDisplayStays) {
  fake_displays_t fake;
  fake.in_use = {1};
  EXPECT_EQ(make_with_free_serial(1, fake.ops()), std::optional<std::uint32_t> {0x01000001});
  EXPECT_EQ(fake.attempts, (std::vector<std::uint32_t> {1, 0x01000001}));
  EXPECT_EQ(fake.wakes, 1);
}

TEST(MacosVirtualDisplaySerial, GivesUpWhenAnotherSerialIsRefusedToo) {
  fake_displays_t fake;
  fake.in_use = {1};
  fake.refuse_all = true;
  EXPECT_EQ(make_with_free_serial(1, fake.ops()), std::nullopt);
  EXPECT_EQ(fake.attempts, (std::vector<std::uint32_t> {1, 0x01000001}));
}

TEST(MacosVirtualDisplaySerial, GivesUpWhenTheEarlierDisplayGoesButMacOSStillRefuses) {
  fake_displays_t fake;
  fake.in_use = {1};
  fake.earlier_go_on_wake = true;
  fake.refuse_all = true;
  EXPECT_EQ(make_with_free_serial(1, fake.ops()), std::nullopt);
  EXPECT_EQ(fake.attempts, (std::vector<std::uint32_t> {1, 1}));
}

TEST(MacosRememberedPosition, ReadsWhatItWrites) {
  const std::vector<remembered_position_t> positions {
    {"610-a050-1", {-1210, 120}, false},
    {"1e6d-5b8e-0", {0, 0}, true},
  };
  const auto text = format_positions(positions);
  EXPECT_EQ(text, "610-a050-1 -1210 120 0\n1e6d-5b8e-0 0 0 1\n");
  EXPECT_EQ(parse_positions(text), positions);
}

TEST(MacosRememberedPosition, SkipsLinesItCantRead) {
  const auto positions = parse_positions(
    "610-a050-1 -1210 120 0\n"
    "\n"
    "short 1 2\n"
    "word x 2 0\n"
    "flag 1 2 7\n"
    "extra 1 2 0 more\n"
    "1e6d-5b8e-0 5 6 1"
  );
  EXPECT_EQ(positions, (std::vector<remembered_position_t> {{"610-a050-1", {-1210, 120}, false}, {"1e6d-5b8e-0", {5, 6}, true}}));
}

TEST(MacosRememberedPosition, TheLastLineForAnAnchorWins) {
  EXPECT_EQ(parse_positions("a 1 2 0\na 3 4 1\n"), (std::vector<remembered_position_t> {{"a", {3, 4}, true}}));
}

TEST(MacosRememberedPosition, RememberingReplacesThePositionAgainstTheSameAnchor) {
  std::vector<remembered_position_t> positions {{"a", {1, 2}, false}};
  EXPECT_FALSE(remember_position(positions, {"a", {1, 2}, false}));
  EXPECT_TRUE(remember_position(positions, {"a", {3, 4}, false}));
  EXPECT_TRUE(remember_position(positions, {"b", {5, 6}, true}));
  EXPECT_EQ(positions, (std::vector<remembered_position_t> {{"a", {3, 4}, false}, {"b", {5, 6}, true}}));
}

TEST(MacosRememberedPosition, FindsThePositionAgainstAnAnchor) {
  const std::vector<remembered_position_t> positions {{"a", {1, 2}, false}, {"b", {3, 4}, true}};
  EXPECT_EQ(position_against(positions, "b"), (remembered_position_t {"b", {3, 4}, true}));
  EXPECT_FALSE(position_against(positions, "c"));
}

TEST(MacosRememberedPosition, ObservesTheVirtualDisplayAgainstItsAnchor) {
  // The monitor (1) is main; the iPad's display (9) is to its left and a little lower.
  const std::vector<placed_display_t> arrangement {{1, {0, 0}}, {9, {-1210, 120}}};
  EXPECT_EQ(observe_position(arrangement, 9, 1, "monitor"), (remembered_position_t {"monitor", {-1210, 120}, false}));
}

TEST(MacosRememberedPosition, ObservesTheVirtualDisplayAsMain) {
  const std::vector<placed_display_t> arrangement {{9, {0, 0}}, {1, {1210, -120}}};
  EXPECT_EQ(observe_position(arrangement, 9, 1, "monitor"), (remembered_position_t {"monitor", {-1210, 120}, true}));
}

TEST(MacosRememberedPosition, ObservesNothingWithoutBothDisplays) {
  EXPECT_FALSE(observe_position({{1, {0, 0}}}, 9, 1, "monitor"));
  EXPECT_FALSE(observe_position({{9, {0, 0}}}, 9, 1, "monitor"));
}

TEST(MacosRememberedPosition, MovesOnlyTheVirtualDisplayBesideAMainAnchor) {
  // macOS put the new display to the right; it goes back to the left.
  const std::vector<placed_display_t> arrangement {{1, {0, 0}}, {2, {1920, 0}}, {9, {3840, 0}}};
  EXPECT_EQ(moves_to_position(arrangement, 9, 1, {"monitor", {-1210, 120}, false}), (std::vector<placed_display_t> {{9, {-1210, 120}}}));
}

TEST(MacosRememberedPosition, PlacesTheVirtualDisplayAgainstAnAnchorThatIsntMain) {
  const std::vector<placed_display_t> arrangement {{2, {0, 0}}, {1, {1920, 0}}, {9, {-1210, 0}}};
  EXPECT_EQ(moves_to_position(arrangement, 9, 1, {"monitor", {0, 1080}, false}), (std::vector<placed_display_t> {{9, {1920, 1080}}}));
}

TEST(MacosRememberedPosition, MakesTheVirtualDisplayMainByMovingTheOthersWithTheAnchor) {
  const std::vector<placed_display_t> arrangement {{1, {0, 0}}, {2, {1920, 0}}, {9, {3840, 0}}};
  EXPECT_EQ(moves_to_position(arrangement, 9, 1, {"monitor", {-1210, 120}, true}), (std::vector<placed_display_t> {{1, {1210, -120}}, {2, {3130, -120}}, {9, {0, 0}}}));
}

TEST(MacosRememberedPosition, MovesNothingWhenAlreadyInPlace) {
  const std::vector<placed_display_t> arrangement {{1, {0, 0}}, {9, {-1210, 120}}};
  EXPECT_TRUE(moves_to_position(arrangement, 9, 1, {"monitor", {-1210, 120}, false}).empty());
  const std::vector<placed_display_t> as_main {{9, {0, 0}}, {1, {1210, -120}}};
  EXPECT_TRUE(moves_to_position(as_main, 9, 1, {"monitor", {-1210, 120}, true}).empty());
}

TEST(MacosRememberedPosition, MovesNothingWithoutBothDisplays) {
  EXPECT_TRUE(moves_to_position({{1, {0, 0}}}, 9, 1, {"monitor", {-1210, 120}, false}).empty());
  EXPECT_TRUE(moves_to_position({{9, {0, 0}}}, 9, 1, {"monitor", {-1210, 120}, false}).empty());
}

TEST(MacosDisplayModeRestore, DetectsResolutionScaleAndRefreshRateChanges) {
  const display_mode_snapshot_t saved {3840, 2160, 1920, 1080, 160.0, true};
  EXPECT_TRUE(same_display_mode(saved, {3840, 2160, 1920, 1080, 160.0, true}));
  EXPECT_TRUE(same_display_mode(saved, {3840, 2160, 1920, 1080, 159.98, false}));
  EXPECT_FALSE(same_display_mode(saved, {3840, 2160, 1920, 1080, 60.0, true}));
  EXPECT_FALSE(same_display_mode(saved, {3840, 2160, 2560, 1440, 160.0, true}));
  EXPECT_FALSE(same_display_mode(saved, {2560, 1440, 1920, 1080, 160.0, true}));
}

TEST(MacosDisplayModeRestore, DetectsHdrDriftOnlyWhenBothStatesAreKnownAndDiffer) {
  EXPECT_TRUE(hdr_state_drifted(true, false));
  EXPECT_TRUE(hdr_state_drifted(false, true));
  EXPECT_FALSE(hdr_state_drifted(true, true));
  EXPECT_FALSE(hdr_state_drifted(false, false));
  EXPECT_FALSE(hdr_state_drifted(std::nullopt, false));
  EXPECT_FALSE(hdr_state_drifted(true, std::nullopt));
  EXPECT_FALSE(hdr_state_drifted(std::nullopt, std::nullopt));
}

TEST(MacosDisplayOffAfterStream, OnlyWhenTheLastStreamEndsBecauseItsClientWentAway) {
  EXPECT_TRUE(display_off_after_stream(true, true, true));
  // The setting is off by default.
  EXPECT_FALSE(display_off_after_stream(false, true, true));
  // Another stream still shows the screen.
  EXPECT_FALSE(display_off_after_stream(true, false, true));
  // The host ended it: the app exited, the lid closed, or the Mac went to sleep.
  EXPECT_FALSE(display_off_after_stream(true, true, false));
}

TEST(MacosDisplayOffAfterStream, CountsLocalInputOnlyAfterTheClientsKeysAreReleased) {
  // Nothing touched since well before the disconnect: the client's input was the last.
  EXPECT_FALSE(local_input_since_disconnect(30s, 10s));
  // Releasing the client's keys and buttons posts events just after it disconnects.
  EXPECT_FALSE(local_input_since_disconnect(9500ms, 10s));
  EXPECT_FALSE(local_input_since_disconnect(0s, 800ms));
  // Someone moved the mouse 3 s ago, 7 s after the disconnect.
  EXPECT_TRUE(local_input_since_disconnect(3s, 10s));
  EXPECT_TRUE(local_input_since_disconnect(0s, 2s));
}

namespace {
  /// Displays settled, nothing streaming, nobody at the Mac, and no virtual display.
  display_off_inputs_t quiet_at(const clock::time_point now) {
    return {
      .now = now,
      .enabled = true,
      .stream_running = false,
      .launch_pending = false,
      .local_input = false,
      .virtual_display_up = false,
      .displays_settled = true,
    };
  }
}  // namespace

TEST(MacosDisplayOffAfterDisconnect, TurnsOffOnceTheGracePeriodPasses) {
  const auto start = clock::now();
  display_off_after_disconnect_t plan {start};
  for (auto at = 1s; at < display_off_after_disconnect_t::grace; at += 1s) {
    EXPECT_EQ(plan.next(quiet_at(start + at)), display_off_step_e::wait) << at.count();
  }
  EXPECT_EQ(plan.next(quiet_at(start + display_off_after_disconnect_t::grace)), display_off_step_e::turn_off_and_finish);
}

TEST(MacosDisplayOffAfterDisconnect, WaitsForTheDisplaysToSettleAfterTheVirtualDisplayGoes) {
  // The exclusive layout: removing the virtual display turns the physical displays back on, which
  // takes longer than the grace period here.
  const auto start = clock::now();
  display_off_after_disconnect_t plan {start};
  auto changing = quiet_at(start + 1s);
  changing.displays_settled = false;
  for (auto at = 1s; at <= 15s; at += 1s) {
    changing.now = start + at;
    EXPECT_EQ(plan.next(changing), display_off_step_e::wait) << at.count();
  }
  // Settled at 16 s: still waits out the quiet period, in case another change follows.
  EXPECT_EQ(plan.next(quiet_at(start + 16s)), display_off_step_e::wait);
  EXPECT_EQ(plan.next(quiet_at(start + 17s)), display_off_step_e::wait);
  EXPECT_EQ(plan.next(quiet_at(start + 18s)), display_off_step_e::turn_off_and_finish);
}

TEST(MacosDisplayOffAfterDisconnect, AChangeDuringTheQuietPeriodStartsItOver) {
  const auto start = clock::now();
  display_off_after_disconnect_t plan {start};
  EXPECT_EQ(plan.next(quiet_at(start + 9s)), display_off_step_e::wait);
  // A display mode restore follow-up runs.
  auto changing = quiet_at(start + 10s);
  changing.displays_settled = false;
  EXPECT_EQ(plan.next(changing), display_off_step_e::wait);
  EXPECT_EQ(plan.next(quiet_at(start + 11s)), display_off_step_e::wait);
  EXPECT_EQ(plan.next(quiet_at(start + 12s)), display_off_step_e::wait);
  EXPECT_EQ(plan.next(quiet_at(start + 13s)), display_off_step_e::turn_off_and_finish);
}

TEST(MacosDisplayOffAfterDisconnect, TurnsOffAgainAfterAPausedSessionsVirtualDisplayGoes) {
  const auto start = clock::now();
  display_off_after_disconnect_t plan {start};
  auto held = quiet_at(start + 10s);
  held.virtual_display_up = true;
  EXPECT_EQ(plan.next(held), display_off_step_e::wait);
  // The extended layout leaves the physical displays on while the paused session keeps its virtual display.
  held.now = start + 12s;
  EXPECT_EQ(plan.next(held), display_off_step_e::turn_off);
  // Once is enough while it's held, however long the pause lasts.
  for (auto at = 13s; at <= 120s; at += 1s) {
    held.now = start + at;
    EXPECT_EQ(plan.next(held), display_off_step_e::wait) << at.count();
  }
  // The pause times out: removing the virtual display wakes the displays and turns any it turned off back on.
  auto removing = quiet_at(start + 121s);
  removing.displays_settled = false;
  EXPECT_EQ(plan.next(removing), display_off_step_e::wait);
  EXPECT_EQ(plan.next(quiet_at(start + 122s)), display_off_step_e::wait);
  EXPECT_EQ(plan.next(quiet_at(start + 124s)), display_off_step_e::turn_off_and_finish);
}

TEST(MacosDisplayOffAfterDisconnect, WaitsWhileAClientIsStartingAStream) {
  const auto start = clock::now();
  display_off_after_disconnect_t plan {start};
  auto launching = quiet_at(start + 20s);
  launching.launch_pending = true;
  EXPECT_EQ(plan.next(launching), display_off_step_e::wait);
  // The launch gave up without a stream.
  EXPECT_EQ(plan.next(quiet_at(start + 21s)), display_off_step_e::wait);
  EXPECT_EQ(plan.next(quiet_at(start + 23s)), display_off_step_e::turn_off_and_finish);
}

TEST(MacosDisplayOffAfterDisconnect, CancelsWhenAStreamRunsTheMacIsUsedOrTheSettingIsTurnedOff) {
  const auto start = clock::now();
  for (const auto change : {+[](display_off_inputs_t &inputs) {
                              inputs.stream_running = true;
                            },
                            +[](display_off_inputs_t &inputs) {
                              inputs.local_input = true;
                            },
                            +[](display_off_inputs_t &inputs) {
                              inputs.enabled = false;
                            }}) {
    for (const bool held : {false, true}) {
      display_off_after_disconnect_t plan {start};
      auto before = quiet_at(start + 5s);
      before.virtual_display_up = held;
      EXPECT_EQ(plan.next(before), display_off_step_e::wait);
      auto cancelled = quiet_at(start + 30s);
      cancelled.virtual_display_up = held;
      change(cancelled);
      EXPECT_EQ(plan.next(cancelled), display_off_step_e::cancel);
    }
  }
}

TEST(MacosDisplayOffAfterDisconnect, CancelsWhileTheDisplaysAreStillChanging) {
  // Someone at the Mac during the restore: their input wins over waiting for the displays.
  const auto start = clock::now();
  display_off_after_disconnect_t plan {start};
  auto inputs = quiet_at(start + 3s);
  inputs.displays_settled = false;
  inputs.local_input = true;
  EXPECT_EQ(plan.next(inputs), display_off_step_e::cancel);
}
