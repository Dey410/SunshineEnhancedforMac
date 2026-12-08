/**
 * @file src/platform/macos/touch_feedback.mm
 * @brief Definitions for the touch feedback overlay.
 */
// local includes
#include "touch_feedback.h"

// standard includes
#include <algorithm>
#include <cstdint>
#include <mutex>

// platform includes
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

namespace platf::macos_touch_feedback {
  namespace {
    using macos_touch_gesture::config_t;
    using macos_touch_gesture::feedback_t;
    using kind_e = feedback_t::kind_e;

    constexpr CGFloat window_side = 40;  ///< The overlay window's width and height, in points.
    constexpr CGFloat contact_radius = 7;  ///< The circle under the finger.
    constexpr CGFloat ring_radius = 12;  ///< The ring that fills while the finger holds.
    constexpr CGFloat square_side = 22;  ///< The square that says lifting right-clicks.
    constexpr CGFloat line_width = 2;
    constexpr CFTimeInterval appear_delay = 0.1;  ///< A touch shows nothing until it outlasts this, so a swipe shows nothing.
    constexpr CFTimeInterval change = 0.08;  ///< How long each stage takes to appear.
    constexpr CFTimeInterval fade = 0.15;  ///< How long the feedback takes to fade after a lift.
    constexpr CFTimeInterval flash = 0.25;  ///< How long a tap too quick to show the circle flashes it.

    /// Feedback waiting for the main thread, which draws only the latest.
    struct pending_t {
      std::mutex mutex;
      feedback_t feedback;
      config_t config;
      cause_e cause {cause_e::touch};
      bool scheduled {};
    };

    pending_t &pending() {
      static pending_t instance;
      return instance;
    }

    /// The overlay window and its layers. Only the main thread touches it.
    struct overlay_t {
      NSPanel *panel {};
      CALayer *root {};  ///< Holds the shapes, and fades them together.
      CAShapeLayer *contact {};
      CAShapeLayer *ring {};
      CAShapeLayer *square {};
      feedback_t shown;  ///< What the overlay draws now.
      std::uint64_t generation {};  ///< Counts shows, so a fade that ends late doesn't hide a newer one.
    };

    overlay_t &overlay() {
      static overlay_t instance;
      return instance;
    }

    // Colors are CGColors that ARC owns, so a temporary one lives until the layer retains it.
    id gray(const CGFloat white, const CGFloat alpha) {
      return (__bridge_transfer id) CGColorCreateSRGB(white, white, white, alpha);
    }

    id white(const CGFloat alpha) {
      return gray(1, alpha);
    }

    id black(const CGFloat alpha) {
      return gray(0, alpha);
    }

    /// The accent color the user picked in System Settings.
    id accent(const CGFloat alpha) {
      NSColor *color = [[NSColor.controlAccentColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace] colorWithAlphaComponent:alpha];
      return (__bridge_transfer id) CGColorRetain(color.CGColor);
    }

    CAShapeLayer *shape_layer(CALayer *parent, CGPathRef path) {
      CAShapeLayer *layer = [CAShapeLayer layer];
      layer.frame = parent.bounds;
      layer.path = path;
      // A dark edge keeps the light shapes visible on light content.
      layer.shadowColor = (__bridge CGColorRef) black(1);
      layer.shadowOpacity = 0.75f;
      layer.shadowRadius = 1.5;
      layer.shadowOffset = CGSizeZero;
      layer.opacity = 0;
      [parent addSublayer:layer];
      return layer;
    }

    bool make_overlay(overlay_t &o) {
      if (o.panel) {
        return true;
      }
      if (NSApp == nil) {
        return false;  // No AppKit session to draw in.
      }
      NSPanel *panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, window_side, window_side)
                                                  styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
      panel.opaque = NO;
      panel.backgroundColor = NSColor.clearColor;
      panel.hasShadow = NO;
      panel.ignoresMouseEvents = YES;
      panel.hidesOnDeactivate = NO;  // Sunshine Enhanced is never the active app.
      panel.releasedWhenClosed = NO;
      panel.animationBehavior = NSWindowAnimationBehaviorNone;
      // Above menus and full-screen apps, on every Space.
      panel.level = NSScreenSaverWindowLevel;
      panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorStationary |
                                 NSWindowCollectionBehaviorIgnoresCycle | NSWindowCollectionBehaviorFullScreenAuxiliary;

      NSView *view = panel.contentView;
      view.wantsLayer = YES;
      // AppKit manages the view's own layer, so the shapes live in a layer of ours.
      CALayer *root = [CALayer layer];
      root.frame = view.layer.bounds;
      [view.layer addSublayer:root];
      o.root = root;
      const CGPoint center {window_side / 2, window_side / 2};

      CGMutablePathRef contact_path = CGPathCreateMutable();
      CGPathAddEllipseInRect(contact_path, nullptr, CGRectMake(center.x - contact_radius, center.y - contact_radius, contact_radius * 2, contact_radius * 2));
      o.contact = shape_layer(root, contact_path);
      o.contact.lineWidth = 1;
      CGPathRelease(contact_path);

      // The ring starts at the top and fills clockwise; the view's layer has Y growing upward.
      CGMutablePathRef ring_path = CGPathCreateMutable();
      CGPathAddArc(ring_path, nullptr, center.x, center.y, ring_radius, M_PI_2, M_PI_2 - 2 * M_PI, true);
      o.ring = shape_layer(root, ring_path);
      o.ring.fillColor = nil;
      o.ring.lineWidth = line_width;
      o.ring.lineCap = kCALineCapRound;
      CGPathRelease(ring_path);

      CGPathRef square_path = CGPathCreateWithRoundedRect(CGRectMake(center.x - square_side / 2, center.y - square_side / 2, square_side, square_side), 4, 4, nullptr);
      o.square = shape_layer(root, square_path);
      o.square.fillColor = nil;
      o.square.strokeColor = (__bridge CGColorRef) white(0.95);
      o.square.lineWidth = line_width;
      CGPathRelease(square_path);

      o.panel = panel;
      return true;
    }

    /// An animation of one property that holds its starting value until it begins.
    CABasicAnimation *step(NSString *key, id from, id to, const CFTimeInterval begin, const CFTimeInterval duration) {
      CABasicAnimation *animation = [CABasicAnimation animationWithKeyPath:key];
      animation.fromValue = from;
      animation.toValue = to;
      animation.beginTime = begin;
      animation.duration = duration;
      animation.fillMode = kCAFillModeBackwards;
      return animation;
    }

    void move_to(const overlay_t &o, const macos_touch_gesture::point_t point) {
      // Touch points are global display points with Y growing downward from the top of the main
      // display; windows count Y upward from its bottom.
      const auto main_height = CGDisplayBounds(CGMainDisplayID()).size.height;
      [o.panel setFrameOrigin:NSMakePoint(point.x - window_side / 2, main_height - point.y - window_side / 2)];
      const CGFloat scale = o.panel.backingScaleFactor;
      for (CALayer *layer in @[o.contact, o.ring, o.square]) {
        layer.contentsScale = scale;
      }
    }

    void bring_in(overlay_t &o) {
      ++o.generation;
      [o.root removeAllAnimations];
      o.root.opacity = 1;
      [o.panel orderFrontRegardless];
    }

    // Plays a press from when the finger touched, so a press shown late joins its timeline where
    // it is now: the stages are animations, and each layer's final state is its model value.
    void show_press(overlay_t &o, const feedback_t &feedback, const config_t &config) {
      bring_in(o);
      for (CALayer *layer in @[o.contact, o.ring, o.square]) {
        [layer removeAllAnimations];
      }
      const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - feedback.since).count();
      const CFTimeInterval touched = [o.contact convertTime:CACurrentMediaTime() fromLayer:nil] - std::max(elapsed, 0.0);
      const auto drag = std::chrono::duration<double>(config.drag_hold).count();
      const auto menu = std::max(std::chrono::duration<double>(config.menu_hold).count(), std::max(drag, appear_delay) + change);

      // The circle appears once the finger has stayed put a moment, so a swipe shows nothing.
      o.contact.fillColor = (__bridge CGColorRef) white(0.35);
      o.contact.strokeColor = (__bridge CGColorRef) black(0.35);
      o.contact.opacity = 1;
      [o.contact addAnimation:step(@"opacity", @0, @1, touched + appear_delay, change) forKey:@"appear"];
      [o.contact addAnimation:step(@"transform.scale", @0.6, @1, touched + appear_delay, 0.1) forKey:@"pop"];

      // The ring appears with the circle, fills until moving would drag, turns the accent color
      // then, and gives way to the square once lifting would right-click.
      o.ring.strokeColor = (__bridge CGColorRef) accent(1);
      o.ring.strokeEnd = 1;
      o.ring.opacity = 0;
      CAKeyframeAnimation *ring_opacity = [CAKeyframeAnimation animationWithKeyPath:@"opacity"];
      const auto span = menu + change;
      ring_opacity.values = @[@0, @0, @1, @1, @0];
      ring_opacity.keyTimes = @[@0, @(appear_delay / span), @((appear_delay + change) / span), @(menu / span), @1];
      ring_opacity.beginTime = touched;
      ring_opacity.duration = span;
      ring_opacity.fillMode = kCAFillModeBackwards;
      [o.ring addAnimation:ring_opacity forKey:@"opacity"];
      [o.ring addAnimation:step(@"strokeEnd", @0, @1, touched, drag) forKey:@"fill"];
      [o.ring addAnimation:step(@"strokeColor", white(0.95), accent(1), touched + drag, change) forKey:@"ready"];
      CAKeyframeAnimation *pulse = [CAKeyframeAnimation animationWithKeyPath:@"transform.scale"];
      pulse.values = @[@1, @1.15, @1];
      pulse.beginTime = touched + drag;
      pulse.duration = 0.18;
      [o.ring addAnimation:pulse forKey:@"pulse"];

      o.square.opacity = 1;
      [o.square addAnimation:step(@"opacity", @0, @1, touched + menu, change) forKey:@"appear"];
      [o.square addAnimation:step(@"transform.scale", @1.25, @1, touched + menu, 0.12) forKey:@"settle"];
    }

    void show_drag(overlay_t &o) {
      bring_in(o);
      for (CALayer *layer in @[o.contact, o.ring, o.square]) {
        [layer removeAllAnimations];
      }
      o.ring.opacity = 0;
      o.square.opacity = 0;
      o.contact.fillColor = (__bridge CGColorRef) accent(0.5);
      o.contact.strokeColor = (__bridge CGColorRef) white(0.9);
      o.contact.opacity = 1;
    }

    // A swipe started, or a finger was cancelled: nothing it showed stays.
    void hide_now(overlay_t &o) {
      [o.root removeAllAnimations];
      o.root.opacity = 0;
      [o.panel orderOut:nil];
    }

    // A finger lifted: what showed fades. A tap lifted before its circle appeared flashes it, so
    // every tap shows where it landed.
    void hide_after_lift(overlay_t &o, const feedback_t &previous) {
      CALayer *root = o.root;
      const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - previous.since).count();
      CFTimeInterval duration = fade;
      if (previous.kind == kind_e::press && elapsed < appear_delay + change) {
        for (CALayer *layer in @[o.contact, o.ring, o.square]) {
          [layer removeAllAnimations];
        }
        o.ring.opacity = 0;
        o.square.opacity = 0;
        o.contact.opacity = 1;
        [o.contact addAnimation:step(@"transform.scale", @0.6, @1, 0, 0.1) forKey:@"pop"];
        [root removeAllAnimations];
        root.opacity = 0;
        CAKeyframeAnimation *blink = [CAKeyframeAnimation animationWithKeyPath:@"opacity"];
        blink.values = @[@1, @1, @0];
        blink.keyTimes = @[@0, @0.4, @1];
        blink.duration = flash;
        [root addAnimation:blink forKey:@"fade"];
        duration = flash;
      } else {
        const float from = root.presentationLayer ? root.presentationLayer.opacity : root.opacity;
        root.opacity = 0;
        [root addAnimation:step(@"opacity", @(from), @0, 0, fade) forKey:@"fade"];
      }
      const auto generation = o.generation;
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>((duration + 0.05) * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        auto &later = overlay();
        if (later.generation == generation && later.shown.kind == kind_e::none) {
          [later.panel orderOut:nil];
        }
      });
    }

    void apply(const feedback_t &feedback, const config_t &config, const cause_e cause) {
      auto &o = overlay();
      if (feedback == o.shown || !make_overlay(o)) {
        return;
      }
      const auto previous = o.shown;
      o.shown = feedback;
      [CATransaction begin];
      [CATransaction setDisableActions:YES];
      switch (feedback.kind) {
        case kind_e::none:
          // Something showed: a repeated none returned above.
          if (cause == cause_e::lift) {
            hide_after_lift(o, previous);
          } else {
            hide_now(o);
          }
          break;
        case kind_e::press:
          move_to(o, feedback.point);
          show_press(o, feedback, config);
          break;
        case kind_e::drag:
          move_to(o, feedback.point);
          if (previous.kind != kind_e::drag) {
            show_drag(o);
          }
          break;
      }
      [CATransaction commit];
    }
  }  // namespace

  void show(const feedback_t &feedback, const config_t &config, const cause_e cause) {
    auto &state = pending();
    {
      std::lock_guard lock {state.mutex};
      state.feedback = feedback;
      state.config = config;
      state.cause = cause;
      if (state.scheduled) {
        return;
      }
      state.scheduled = true;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
      auto &latest = pending();
      feedback_t latest_feedback;
      config_t latest_config;
      cause_e latest_cause;
      {
        std::lock_guard lock {latest.mutex};
        latest_feedback = latest.feedback;
        latest_config = latest.config;
        latest_cause = latest.cause;
        latest.scheduled = false;
      }
      apply(latest_feedback, latest_config, latest_cause);
    });
  }

  feedback_t shown() {
    return overlay().shown;
  }

  bool visible() {
    const auto &o = overlay();
    return o.panel && o.panel.visible;
  }
}  // namespace platf::macos_touch_feedback
