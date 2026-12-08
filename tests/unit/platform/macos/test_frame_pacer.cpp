/**
 * @file tests/unit/platform/macos/test_frame_pacer.cpp
 * @brief Tests for the pacer that holds a ScreenCaptureKit capture to the stream's frame rate.
 */
// test includes
#include "../../../tests_common.h"

// standard includes
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

// local includes
#include <src/platform/macos/frame_pacer.h>

namespace {
  constexpr std::uint64_t ms = 1'000'000;
  constexpr std::uint64_t period_120 = 1'000'000'000 / 120;

  /// A frame the capture sent: when, and which arrival it carried.
  struct sent_frame_t {
    std::uint64_t time;  ///< When it was sent, in nanoseconds.
    std::size_t frame;  ///< Index of the arrival it carried.
  };

  /**
   * @brief Pace frames that arrive at the given times the way sc_video.m does.
   * @details A frame that may not go out yet is sent when its wait ends, carrying whatever frame
   *          is newest by then; frames that arrive meanwhile only replace it.
   */
  std::vector<sent_frame_t> pace(frame_pacer_t pacer, const std::vector<std::uint64_t> &arrivals) {
    std::vector<sent_frame_t> sent;
    std::optional<std::uint64_t> scheduled;
    std::size_t newest = 0;
    const auto offer = [&](const std::uint64_t now) {
      if (scheduled) {
        return;
      }
      if (const auto wait = frame_pacer_wait(&pacer, now); wait == 0) {
        frame_pacer_sent(&pacer, now);
        sent.push_back({now, newest});
      } else {
        scheduled = now + wait;
      }
    };
    const auto fire_scheduled_until = [&](const std::uint64_t now) {
      while (scheduled && *scheduled <= now) {
        const auto at = *scheduled;
        scheduled.reset();
        offer(at);
      }
    };
    for (std::size_t i = 0; i < arrivals.size(); ++i) {
      fire_scheduled_until(arrivals[i]);
      newest = i;
      offer(arrivals[i]);
    }
    fire_scheduled_until(UINT64_MAX);
    return sent;
  }

  /// Arrival times that start at 0 and follow the given intervals, repeated.
  std::vector<std::uint64_t> arrivals_every(const std::vector<std::uint64_t> &intervals, const std::size_t count) {
    std::vector<std::uint64_t> arrivals {0};
    while (arrivals.size() < count) {
      arrivals.push_back(arrivals.back() + intervals[(arrivals.size() - 1) % intervals.size()]);
    }
    return arrivals;
  }
}  // namespace

TEST(MacosFramePacer, TheFirstFrameGoesOutAtOnce) {
  const auto pacer = frame_pacer_make(period_120);

  EXPECT_EQ(frame_pacer_wait(&pacer, 5 * ms), 0u);
}

TEST(MacosFramePacer, FramesAtTheStreamRateAllGoOutAtOnce) {
  const auto arrivals = arrivals_every({period_120}, 120);

  const auto sent = pace(frame_pacer_make(period_120), arrivals);

  ASSERT_EQ(sent.size(), arrivals.size());
  for (std::size_t i = 0; i < sent.size(); ++i) {
    EXPECT_EQ(sent[i].time, arrivals[i]);
    EXPECT_EQ(sent[i].frame, i);
  }
}

TEST(MacosFramePacer, AFrameUpToAQuarterPeriodEarlyGoesOutAtOnce) {
  auto pacer = frame_pacer_make(period_120);
  frame_pacer_sent(&pacer, 0);

  EXPECT_EQ(frame_pacer_wait(&pacer, period_120 - period_120 / 4), 0u);
  EXPECT_EQ(frame_pacer_wait(&pacer, period_120 - period_120 / 4 - 1), 1u);
}

TEST(MacosFramePacer, AJitteryVirtualDisplayAtTheStreamRateKeepsEveryFrame) {
  // Intervals like a 120 Hz virtual display's, which refreshes on a timer: some frames come over
  // a millisecond early and the next one makes up for it. Each pair adds up to two periods.
  const auto arrivals = arrivals_every({7'270'000, 9'396'667, 6'740'000, 9'926'667, 8'333'333, 8'333'334}, 120);

  const auto sent = pace(frame_pacer_make(period_120), arrivals);

  ASSERT_EQ(sent.size(), arrivals.size());
  for (std::size_t i = 0; i < sent.size(); ++i) {
    EXPECT_EQ(sent[i].time, arrivals[i]);
  }
}

TEST(MacosFramePacer, AFrameThatComesTooSoonWaitsForItsTurn) {
  auto pacer = frame_pacer_make(period_120);
  frame_pacer_sent(&pacer, 0);

  const auto wait = frame_pacer_wait(&pacer, 1 * ms);

  EXPECT_EQ(wait, period_120 - period_120 / 4 - 1 * ms);
  EXPECT_EQ(frame_pacer_wait(&pacer, 1 * ms + wait), 0u);
}

TEST(MacosFramePacer, AFasterDisplayIsHeldToTheStreamRateAndItsNewestFrameStillGoesOut) {
  // A second of a 160 Hz display, streamed at 120 fps.
  const auto arrivals = arrivals_every({1'000'000'000 / 160}, 160);

  const auto sent = pace(frame_pacer_make(period_120), arrivals);

  EXPECT_GE(sent.size(), 119u);
  EXPECT_LE(sent.size(), 121u);
  for (std::size_t i = 1; i < sent.size(); ++i) {
    EXPECT_GT(sent[i].frame, sent[i - 1].frame);
    EXPECT_GE(sent[i].time - sent[i - 1].time, period_120 - period_120 / 4);
  }
  EXPECT_EQ(sent.back().frame, arrivals.size() - 1);
}

TEST(MacosFramePacer, ALateFrameDoesNotHoldBackTheNextOnTimeFrame) {
  auto pacer = frame_pacer_make(period_120);
  frame_pacer_sent(&pacer, 0);
  frame_pacer_sent(&pacer, period_120 + 1 * ms);

  EXPECT_EQ(frame_pacer_wait(&pacer, 2 * period_120), 0u);
}

TEST(MacosFramePacer, IdleTimeDoesNotSaveUpABurst) {
  auto pacer = frame_pacer_make(period_120);
  frame_pacer_sent(&pacer, 0);

  const std::uint64_t later = 1'000 * ms;
  ASSERT_EQ(frame_pacer_wait(&pacer, later), 0u);
  frame_pacer_sent(&pacer, later);

  EXPECT_EQ(frame_pacer_wait(&pacer, later + 1 * ms), period_120 - period_120 / 4 - 1 * ms);
}

TEST(MacosFramePacer, NoPeriodLetsEveryFrameThroughAtOnce) {
  auto pacer = frame_pacer_make(0);
  frame_pacer_sent(&pacer, 10 * ms);

  EXPECT_EQ(frame_pacer_wait(&pacer, 10 * ms), 0u);
  EXPECT_EQ(frame_pacer_wait(&pacer, 10 * ms + 1), 0u);
}
