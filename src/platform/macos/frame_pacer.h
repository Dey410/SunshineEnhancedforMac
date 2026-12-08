/**
 * @file src/platform/macos/frame_pacer.h
 * @brief Holds a capture to the stream's frame rate without losing frames to timing jitter.
 * @details ScreenCaptureKit's own limit, minimumFrameInterval, drops any frame that comes even a
 *          little sooner than that interval after the last one. A virtual display refreshes on a
 *          timer, so with the interval at one refresh period many frames come a hair early and
 *          are dropped: a 120 Hz stream of a 120 Hz virtual display got 60 to 100 frames a second.
 *          The capture asks ScreenCaptureKit for twice the stream's rate and paces here instead.
 *          A frame may come up to a quarter period early; one that comes sooner waits for its
 *          turn rather than being dropped; and over time no more frames go out than the stream's
 *          rate. Plain C, so the Objective-C capture and the C++ tests can both use it.
 */
#pragma once

// standard includes
#include <stdint.h>

/**
 * @brief Pacing state for one capture.
 */
typedef struct {
  uint64_t period;  ///< Nanoseconds per frame at the stream's frame rate; 0 lets every frame through at once.
  uint64_t due;  ///< When the next frame is due, in nanoseconds of the capture's clock; 0 before the first frame.
} frame_pacer_t;

/**
 * @brief Make a pacer for a frame rate.
 *
 * @param period Nanoseconds per frame at the stream's frame rate, or 0 for no limit.
 * @return A pacer that lets its first frame through at once.
 */
static inline frame_pacer_t frame_pacer_make(uint64_t period) {
  frame_pacer_t pacer = {period, 0};
  return pacer;
}

/**
 * @brief How long a frame that is ready now has to wait before it may be sent.
 *
 * @param pacer The capture's pacer.
 * @param now The current time, in nanoseconds of the capture's clock.
 * @return 0 if the frame may be sent now, else the nanoseconds to wait.
 */
static inline uint64_t frame_pacer_wait(const frame_pacer_t *pacer, uint64_t now) {
  const uint64_t early = pacer->period / 4;
  if (pacer->due <= now + early) {
    return 0;
  }
  return pacer->due - early - now;
}

/**
 * @brief Record that a frame was sent.
 * @details The next frame is due one period after this one was due, so frames that come a little
 *          early or late keep their places. After an idle stretch it is due one period after now
 *          instead, so idle time doesn't save up a burst of frames.
 *
 * @param pacer The capture's pacer.
 * @param now The time the frame was sent, in nanoseconds of the capture's clock.
 */
static inline void frame_pacer_sent(frame_pacer_t *pacer, uint64_t now) {
  pacer->due = (pacer->due > now ? pacer->due : now) + pacer->period;
}
