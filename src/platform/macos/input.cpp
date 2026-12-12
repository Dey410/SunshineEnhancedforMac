/**
 * @file src/platform/macos/input.cpp
 * @brief Definitions for macOS input handling.
 */
// standard includes
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <dispatch/dispatch.h>
#include <cstdint>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <pthread.h>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>
#include <vector>

// platform includes
#include <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <IOKit/hidsystem/IOLLEvent.h>
#include <mach/mach.h>

// local includes
#include "src/config.h"
#include "src/input.h"
#include "src/logging.h"
#include "src/platform/common.h"
#include "src/platform/macos/display_policy.h"
#include "src/platform/macos/text_input_policy.h"
#include "src/platform/macos/touch_feedback.h"
#include "src/platform/macos/touch_gesture.h"
#include "src/platform/macos/touchscreen.h"
#include "src/platform/macos/touchscreen_policy.h"
#include "src/platform/macos/virtual_display.h"
#include "src/utility.h"
#include "src/voidlink_input.h"

/**
 * @brief Delay for a double click, in milliseconds.
 * @todo Make this configurable.
 */
constexpr std::chrono::milliseconds MULTICLICK_DELAY_MS(500);

namespace platf {
  using namespace std::literals;

  constexpr int WHEEL_DELTA = 120;
  constexpr double DEFAULT_SCROLLWHEEL_SCALING = 0.3125;
  constexpr int DEFAULT_SCROLL_LINES_PER_DETENT = 5;

  struct macos_input_t {
  public:
    CGDirectDisplayID configured_display {};  ///< Chosen at startup from output_name.
    CGDirectDisplayID display {};  ///< Display input currently targets; see current_display().
    std::uint64_t displayScaleGeneration {};
    CGFloat displayScaling {};
    CGEventSourceRef source {};

    // keyboard related stuff
    CGEventSourceRef keyboard_source {};
    CGEventFlags kb_flags {};

    // mouse related stuff
    CGEventRef mouse_event {};  // mouse event source
    double scrollwheel_scaling {DEFAULT_SCROLLWHEEL_SCALING};
    int scroll_lines_per_detent {DEFAULT_SCROLL_LINES_PER_DETENT};
    bool mouse_down[3] {};  // mouse button status
    std::chrono::steady_clock::steady_clock::time_point last_mouse_event[3][2];  // timestamp of last mouse events
  };

  namespace touch_cursor {
    constexpr std::int64_t event_tag = 0x56505443;  ///< 'VPTC' in kCGEventSourceUserData: posted by the touch emulation.
    constexpr std::int64_t client_tag = 0x5650434D;  ///< 'VPCM' in kCGEventSourceUserData: the client's mouse or wheel.
  }  // namespace touch_cursor

  // Input coordinates are based on the display's points, not its pixels (Retina is 2 pixels per point).
  CGFloat display_scaling(const CGDirectDisplayID display) {
    const CGDisplayModeRef mode = CGDisplayCopyDisplayMode(display);
    if (!mode) {
      return 1;
    }
    const auto pixel_width = CGDisplayModeGetPixelWidth(mode);
    CGDisplayModeRelease(mode);
    return pixel_width ? ((CGFloat) CGDisplayPixelsWide(display)) / ((CGFloat) pixel_width) : 1;
  }

  // The streamed display can change while input is running (the per-client virtual display comes
  // and goes with streams), so resolve it per event and refresh the scaling when it changes.
  CGDirectDisplayID current_display(macos_input_t *macos_input) {
    const CGDirectDisplayID display = macos_virtual_display::active_display_id().value_or(macos_input->configured_display);
    const auto scale_gen = macos_virtual_display::scale_generation();
    if (display != macos_input->display || scale_gen != macos_input->displayScaleGeneration) {
      macos_input->display = display;
      macos_input->displayScaleGeneration = scale_gen;
      macos_input->displayScaling = display_scaling(display);
    }
    return display;
  }

  // A Remote Monitor stream's pointer belongs to its own display, which display() names in the
  // stream's touch port. Every other stream's goes to the streamed display.
  CGDirectDisplayID pointer_display(macos_input_t *macos_input, const touch_port_t &touch_port) {
    static std::atomic<CGDirectDisplayID> last_remote {kCGNullDirectDisplay};
    const auto stream_display = macos_display_policy::parse_display_identity(touch_port.output_name);
    const auto streamed = current_display(macos_input);
    const auto display = macos_display_policy::pointer_display(stream_display, macos_virtual_display::is_remote_display, streamed);
    if (display != streamed && last_remote.exchange(display) != display) {
      BOOST_LOG(info) << "Remote Monitor pointer: moving on display "sv << display;
    }
    return display;
  }

  // A struct to hold a Windows keycode to Mac virtual keycode mapping.
  struct KeyCodeMap {
    int win_keycode;
    int mac_keycode;
  };

  // Customized less operator for using std::lower_bound() on a KeyCodeMap array.
  bool operator<(const KeyCodeMap &a, const KeyCodeMap &b) {
    return a.win_keycode < b.win_keycode;
  }

  // clang-format off
const KeyCodeMap kKeyCodesMap[] = {
  { 0x08 /* VKEY_BACK */,                      kVK_Delete              },
  { 0x09 /* VKEY_TAB */,                       kVK_Tab                 },
  { 0x0A /* VKEY_BACKTAB */,                   0x21E4                  },
  { 0x0C /* VKEY_CLEAR */,                     kVK_ANSI_KeypadClear    },
  { 0x0D /* VKEY_RETURN */,                    kVK_Return              },
  { 0x10 /* VKEY_SHIFT */,                     kVK_Shift               },
  { 0x11 /* VKEY_CONTROL */,                   kVK_Control             },
  { 0x12 /* VKEY_MENU */,                      kVK_Option              },
  { 0x13 /* VKEY_PAUSE */,                     -1                      },
  { 0x14 /* VKEY_CAPITAL */,                   kVK_CapsLock            },
  { 0x15 /* VKEY_KANA */,                      kVK_JIS_Kana            },
  { 0x15 /* VKEY_HANGUL */,                    -1                      },
  { 0x17 /* VKEY_JUNJA */,                     -1                      },
  { 0x18 /* VKEY_FINAL */,                     -1                      },
  { 0x19 /* VKEY_HANJA */,                     -1                      },
  { 0x19 /* VKEY_KANJI */,                     -1                      },
  { 0x1B /* VKEY_ESCAPE */,                    kVK_Escape              },
  { 0x1C /* VKEY_CONVERT */,                   -1                      },
  { 0x1D /* VKEY_NONCONVERT */,                -1                      },
  { 0x1E /* VKEY_ACCEPT */,                    -1                      },
  { 0x1F /* VKEY_MODECHANGE */,                -1                      },
  { 0x20 /* VKEY_SPACE */,                     kVK_Space               },
  { 0x21 /* VKEY_PRIOR */,                     kVK_PageUp              },
  { 0x22 /* VKEY_NEXT */,                      kVK_PageDown            },
  { 0x23 /* VKEY_END */,                       kVK_End                 },
  { 0x24 /* VKEY_HOME */,                      kVK_Home                },
  { 0x25 /* VKEY_LEFT */,                      kVK_LeftArrow           },
  { 0x26 /* VKEY_UP */,                        kVK_UpArrow             },
  { 0x27 /* VKEY_RIGHT */,                     kVK_RightArrow          },
  { 0x28 /* VKEY_DOWN */,                      kVK_DownArrow           },
  { 0x29 /* VKEY_SELECT */,                    -1                      },
  { 0x2A /* VKEY_PRINT */,                     -1                      },
  { 0x2B /* VKEY_EXECUTE */,                   -1                      },
  { 0x2C /* VKEY_SNAPSHOT */,                  -1                      },
  { 0x2D /* VKEY_INSERT */,                    kVK_Help                },
  { 0x2E /* VKEY_DELETE */,                    kVK_ForwardDelete       },
  { 0x2F /* VKEY_HELP */,                      kVK_Help                },
  { 0x30 /* VKEY_0 */,                         kVK_ANSI_0              },
  { 0x31 /* VKEY_1 */,                         kVK_ANSI_1              },
  { 0x32 /* VKEY_2 */,                         kVK_ANSI_2              },
  { 0x33 /* VKEY_3 */,                         kVK_ANSI_3              },
  { 0x34 /* VKEY_4 */,                         kVK_ANSI_4              },
  { 0x35 /* VKEY_5 */,                         kVK_ANSI_5              },
  { 0x36 /* VKEY_6 */,                         kVK_ANSI_6              },
  { 0x37 /* VKEY_7 */,                         kVK_ANSI_7              },
  { 0x38 /* VKEY_8 */,                         kVK_ANSI_8              },
  { 0x39 /* VKEY_9 */,                         kVK_ANSI_9              },
  { 0x41 /* VKEY_A */,                         kVK_ANSI_A              },
  { 0x42 /* VKEY_B */,                         kVK_ANSI_B              },
  { 0x43 /* VKEY_C */,                         kVK_ANSI_C              },
  { 0x44 /* VKEY_D */,                         kVK_ANSI_D              },
  { 0x45 /* VKEY_E */,                         kVK_ANSI_E              },
  { 0x46 /* VKEY_F */,                         kVK_ANSI_F              },
  { 0x47 /* VKEY_G */,                         kVK_ANSI_G              },
  { 0x48 /* VKEY_H */,                         kVK_ANSI_H              },
  { 0x49 /* VKEY_I */,                         kVK_ANSI_I              },
  { 0x4A /* VKEY_J */,                         kVK_ANSI_J              },
  { 0x4B /* VKEY_K */,                         kVK_ANSI_K              },
  { 0x4C /* VKEY_L */,                         kVK_ANSI_L              },
  { 0x4D /* VKEY_M */,                         kVK_ANSI_M              },
  { 0x4E /* VKEY_N */,                         kVK_ANSI_N              },
  { 0x4F /* VKEY_O */,                         kVK_ANSI_O              },
  { 0x50 /* VKEY_P */,                         kVK_ANSI_P              },
  { 0x51 /* VKEY_Q */,                         kVK_ANSI_Q              },
  { 0x52 /* VKEY_R */,                         kVK_ANSI_R              },
  { 0x53 /* VKEY_S */,                         kVK_ANSI_S              },
  { 0x54 /* VKEY_T */,                         kVK_ANSI_T              },
  { 0x55 /* VKEY_U */,                         kVK_ANSI_U              },
  { 0x56 /* VKEY_V */,                         kVK_ANSI_V              },
  { 0x57 /* VKEY_W */,                         kVK_ANSI_W              },
  { 0x58 /* VKEY_X */,                         kVK_ANSI_X              },
  { 0x59 /* VKEY_Y */,                         kVK_ANSI_Y              },
  { 0x5A /* VKEY_Z */,                         kVK_ANSI_Z              },
  { 0x5B /* VKEY_LWIN */,                      kVK_Command             },
  { 0x5C /* VKEY_RWIN */,                      kVK_RightCommand        },
  { 0x5D /* VKEY_APPS */,                      kVK_RightCommand        },
  { 0x5F /* VKEY_SLEEP */,                     -1                      },
  { 0x60 /* VKEY_NUMPAD0 */,                   kVK_ANSI_Keypad0        },
  { 0x61 /* VKEY_NUMPAD1 */,                   kVK_ANSI_Keypad1        },
  { 0x62 /* VKEY_NUMPAD2 */,                   kVK_ANSI_Keypad2        },
  { 0x63 /* VKEY_NUMPAD3 */,                   kVK_ANSI_Keypad3        },
  { 0x64 /* VKEY_NUMPAD4 */,                   kVK_ANSI_Keypad4        },
  { 0x65 /* VKEY_NUMPAD5 */,                   kVK_ANSI_Keypad5        },
  { 0x66 /* VKEY_NUMPAD6 */,                   kVK_ANSI_Keypad6        },
  { 0x67 /* VKEY_NUMPAD7 */,                   kVK_ANSI_Keypad7        },
  { 0x68 /* VKEY_NUMPAD8 */,                   kVK_ANSI_Keypad8        },
  { 0x69 /* VKEY_NUMPAD9 */,                   kVK_ANSI_Keypad9        },
  { 0x6A /* VKEY_MULTIPLY */,                  kVK_ANSI_KeypadMultiply },
  { 0x6B /* VKEY_ADD */,                       kVK_ANSI_KeypadPlus     },
  { 0x6C /* VKEY_SEPARATOR */,                 -1                      },
  { 0x6D /* VKEY_SUBTRACT */,                  kVK_ANSI_KeypadMinus    },
  { 0x6E /* VKEY_DECIMAL */,                   kVK_ANSI_KeypadDecimal  },
  { 0x6F /* VKEY_DIVIDE */,                    kVK_ANSI_KeypadDivide   },
  { 0x70 /* VKEY_F1 */,                        kVK_F1                  },
  { 0x71 /* VKEY_F2 */,                        kVK_F2                  },
  { 0x72 /* VKEY_F3 */,                        kVK_F3                  },
  { 0x73 /* VKEY_F4 */,                        kVK_F4                  },
  { 0x74 /* VKEY_F5 */,                        kVK_F5                  },
  { 0x75 /* VKEY_F6 */,                        kVK_F6                  },
  { 0x76 /* VKEY_F7 */,                        kVK_F7                  },
  { 0x77 /* VKEY_F8 */,                        kVK_F8                  },
  { 0x78 /* VKEY_F9 */,                        kVK_F9                  },
  { 0x79 /* VKEY_F10 */,                       kVK_F10                 },
  { 0x7A /* VKEY_F11 */,                       kVK_F11                 },
  { 0x7B /* VKEY_F12 */,                       kVK_F12                 },
  { 0x7C /* VKEY_F13 */,                       kVK_F13                 },
  { 0x7D /* VKEY_F14 */,                       kVK_F14                 },
  { 0x7E /* VKEY_F15 */,                       kVK_F15                 },
  { 0x7F /* VKEY_F16 */,                       kVK_F16                 },
  { 0x80 /* VKEY_F17 */,                       kVK_F17                 },
  { 0x81 /* VKEY_F18 */,                       kVK_F18                 },
  { 0x82 /* VKEY_F19 */,                       kVK_F19                 },
  { 0x83 /* VKEY_F20 */,                       kVK_F20                 },
  { 0x84 /* VKEY_F21 */,                       -1                      },
  { 0x85 /* VKEY_F22 */,                       -1                      },
  { 0x86 /* VKEY_F23 */,                       -1                      },
  { 0x87 /* VKEY_F24 */,                       -1                      },
  { 0x90 /* VKEY_NUMLOCK */,                   -1                      },
  { 0x91 /* VKEY_SCROLL */,                    -1                      },
  { 0xA0 /* VKEY_LSHIFT */,                    kVK_Shift               },
  { 0xA1 /* VKEY_RSHIFT */,                    kVK_RightShift          },
  { 0xA2 /* VKEY_LCONTROL */,                  kVK_Control             },
  { 0xA3 /* VKEY_RCONTROL */,                  kVK_RightControl        },
  { 0xA4 /* VKEY_LMENU */,                     kVK_Option              },
  { 0xA5 /* VKEY_RMENU */,                     kVK_RightOption         },
  { 0xA6 /* VKEY_BROWSER_BACK */,              -1                      },
  { 0xA7 /* VKEY_BROWSER_FORWARD */,           -1                      },
  { 0xA8 /* VKEY_BROWSER_REFRESH */,           -1                      },
  { 0xA9 /* VKEY_BROWSER_STOP */,              -1                      },
  { 0xAA /* VKEY_BROWSER_SEARCH */,            -1                      },
  { 0xAB /* VKEY_BROWSER_FAVORITES */,         -1                      },
  { 0xAC /* VKEY_BROWSER_HOME */,              -1                      },
  { 0xAD /* VKEY_VOLUME_MUTE */,               -1                      },
  { 0xAE /* VKEY_VOLUME_DOWN */,               -1                      },
  { 0xAF /* VKEY_VOLUME_UP */,                 -1                      },
  { 0xB0 /* VKEY_MEDIA_NEXT_TRACK */,          -1                      },
  { 0xB1 /* VKEY_MEDIA_PREV_TRACK */,          -1                      },
  { 0xB2 /* VKEY_MEDIA_STOP */,                -1                      },
  { 0xB3 /* VKEY_MEDIA_PLAY_PAUSE */,          -1                      },
  { 0xB4 /* VKEY_MEDIA_LAUNCH_MAIL */,         -1                      },
  { 0xB5 /* VKEY_MEDIA_LAUNCH_MEDIA_SELECT */, -1                      },
  { 0xB6 /* VKEY_MEDIA_LAUNCH_APP1 */,         -1                      },
  { 0xB7 /* VKEY_MEDIA_LAUNCH_APP2 */,         -1                      },
  { 0xBA /* VKEY_OEM_1 */,                     kVK_ANSI_Semicolon      },
  { 0xBB /* VKEY_OEM_PLUS */,                  kVK_ANSI_Equal          },
  { 0xBC /* VKEY_OEM_COMMA */,                 kVK_ANSI_Comma          },
  { 0xBD /* VKEY_OEM_MINUS */,                 kVK_ANSI_Minus          },
  { 0xBE /* VKEY_OEM_PERIOD */,                kVK_ANSI_Period         },
  { 0xBF /* VKEY_OEM_2 */,                     kVK_ANSI_Slash          },
  { 0xC0 /* VKEY_OEM_3 */,                     kVK_ANSI_Grave          },
  { 0xDB /* VKEY_OEM_4 */,                     kVK_ANSI_LeftBracket    },
  { 0xDC /* VKEY_OEM_5 */,                     kVK_ANSI_Backslash      },
  { 0xDD /* VKEY_OEM_6 */,                     kVK_ANSI_RightBracket   },
  { 0xDE /* VKEY_OEM_7 */,                     kVK_ANSI_Quote          },
  { 0xDF /* VKEY_OEM_8 */,                     -1                      },
  { 0xE2 /* VKEY_OEM_102 */,                   -1                      },
  { 0xE5 /* VKEY_PROCESSKEY */,                -1                      },
  { 0xE7 /* VKEY_PACKET */,                    -1                      },
  { 0xF6 /* VKEY_ATTN */,                      -1                      },
  { 0xF7 /* VKEY_CRSEL */,                     -1                      },
  { 0xF8 /* VKEY_EXSEL */,                     -1                      },
  { 0xF9 /* VKEY_EREOF */,                     -1                      },
  { 0xFA /* VKEY_PLAY */,                      -1                      },
  { 0xFB /* VKEY_ZOOM */,                      -1                      },
  { 0xFC /* VKEY_NONAME */,                    -1                      },
  { 0xFD /* VKEY_PA1 */,                       -1                      },
  { 0xFE /* VKEY_OEM_CLEAR */,                 kVK_ANSI_KeypadClear    }
};
  // clang-format on

  int keysym(int keycode) {
    KeyCodeMap key_map {};

    key_map.win_keycode = keycode;
    const KeyCodeMap *temp_map = std::lower_bound(
      kKeyCodesMap,
      kKeyCodesMap + sizeof(kKeyCodesMap) / sizeof(kKeyCodesMap[0]),
      key_map
    );

    if (temp_map >= kKeyCodesMap + sizeof(kKeyCodesMap) / sizeof(kKeyCodesMap[0]) ||
        temp_map->win_keycode != keycode || temp_map->mac_keycode == -1) {
      return -1;
    }

    return temp_map->mac_keycode;
  }

  struct modifier_flags_t {
    CGEventFlags generic {};
    CGEventFlags device {};
    CGEventFlags all_devices {};
  };

  bool modifier_flags_for_key(int key, modifier_flags_t &flags) {
    switch (key) {
      case kVK_Shift:
        flags = {kCGEventFlagMaskShift, NX_DEVICELSHIFTKEYMASK, NX_DEVICELSHIFTKEYMASK | NX_DEVICERSHIFTKEYMASK};
        return true;
      case kVK_RightShift:
        flags = {kCGEventFlagMaskShift, NX_DEVICERSHIFTKEYMASK, NX_DEVICELSHIFTKEYMASK | NX_DEVICERSHIFTKEYMASK};
        return true;
      case kVK_Command:
        flags = {kCGEventFlagMaskCommand, NX_DEVICELCMDKEYMASK, NX_DEVICELCMDKEYMASK | NX_DEVICERCMDKEYMASK};
        return true;
      case kVK_RightCommand:
        flags = {kCGEventFlagMaskCommand, NX_DEVICERCMDKEYMASK, NX_DEVICELCMDKEYMASK | NX_DEVICERCMDKEYMASK};
        return true;
      case kVK_Option:
        flags = {kCGEventFlagMaskAlternate, NX_DEVICELALTKEYMASK, NX_DEVICELALTKEYMASK | NX_DEVICERALTKEYMASK};
        return true;
      case kVK_RightOption:
        flags = {kCGEventFlagMaskAlternate, NX_DEVICERALTKEYMASK, NX_DEVICELALTKEYMASK | NX_DEVICERALTKEYMASK};
        return true;
      case kVK_Control:
        flags = {kCGEventFlagMaskControl, NX_DEVICELCTLKEYMASK, NX_DEVICELCTLKEYMASK | NX_DEVICERCTLKEYMASK};
        return true;
      case kVK_RightControl:
        flags = {kCGEventFlagMaskControl, NX_DEVICERCTLKEYMASK, NX_DEVICELCTLKEYMASK | NX_DEVICERCTLKEYMASK};
        return true;
      default:
        return false;
    }
  }

  /**
   * @brief The flags a key carries by itself on a real keyboard, apart from held modifiers.
   * @details Function, arrow, and navigation keys set the secondary-function flag, and arrows
   *          and the keypad set the numeric-pad flag. System shortcuts match on them: Control-F2
   *          (focus the menu bar), Control-F3 (focus the Dock), and Control-Up (Mission Control)
   *          are stored with the function flag and don't fire without it.
   */
  CGEventFlags intrinsic_key_flags(const int key) {
    switch (key) {
      case kVK_LeftArrow:
      case kVK_RightArrow:
      case kVK_UpArrow:
      case kVK_DownArrow:
        return kCGEventFlagMaskSecondaryFn | kCGEventFlagMaskNumericPad;
      case kVK_F1:
      case kVK_F2:
      case kVK_F3:
      case kVK_F4:
      case kVK_F5:
      case kVK_F6:
      case kVK_F7:
      case kVK_F8:
      case kVK_F9:
      case kVK_F10:
      case kVK_F11:
      case kVK_F12:
      case kVK_F13:
      case kVK_F14:
      case kVK_F15:
      case kVK_F16:
      case kVK_F17:
      case kVK_F18:
      case kVK_F19:
      case kVK_F20:
      case kVK_Home:
      case kVK_End:
      case kVK_PageUp:
      case kVK_PageDown:
      case kVK_ForwardDelete:
      case kVK_Help:
        return kCGEventFlagMaskSecondaryFn;
      case kVK_ANSI_Keypad0:
      case kVK_ANSI_Keypad1:
      case kVK_ANSI_Keypad2:
      case kVK_ANSI_Keypad3:
      case kVK_ANSI_Keypad4:
      case kVK_ANSI_Keypad5:
      case kVK_ANSI_Keypad6:
      case kVK_ANSI_Keypad7:
      case kVK_ANSI_Keypad8:
      case kVK_ANSI_Keypad9:
      case kVK_ANSI_KeypadDecimal:
      case kVK_ANSI_KeypadMultiply:
      case kVK_ANSI_KeypadPlus:
      case kVK_ANSI_KeypadClear:
      case kVK_ANSI_KeypadDivide:
      case kVK_ANSI_KeypadEnter:
      case kVK_ANSI_KeypadMinus:
      case kVK_ANSI_KeypadEquals:
        return kCGEventFlagMaskNumericPad;
      default:
        return 0;
    }
  }

  /**
   * @brief Switches between the Mac's Roman layout (ABC or U.S.) and its input methods (such as
   *        Pinyin), for the client's Chinese/English key.
   * @details A Caps Lock key set to switch input sources only works from real keyboards, and the
   *          client's arrives as a posted event, so the switch is made through Text Input Source
   *          Services, which run on the main thread.
   */
  namespace input_source {
    /// Windows virtual key VoidLink sends for the Globe key of iPad keyboards.
    constexpr uint16_t VK_GLOBE = 0xFF;
    /// A Caps Lock press shorter than this switches the input source; a longer one is Caps Lock.
    constexpr std::chrono::milliseconds CAPS_LOCK_HOLD {300};

    std::string last_method;  ///< The input method last switched away from; main thread only.

    std::string id_of(const TISInputSourceRef source) {
      const auto id = static_cast<CFStringRef>(TISGetInputSourceProperty(source, kTISPropertyInputSourceID));
      char buffer[256] {};
      return id && CFStringGetCString(id, buffer, sizeof(buffer), kCFStringEncodingUTF8) ? std::string {buffer} : std::string {};
    }

    // A layout that types Latin letters directly, such as ABC or U.S.
    bool is_roman(const TISInputSourceRef source) {
      const auto type = static_cast<CFStringRef>(TISGetInputSourceProperty(source, kTISPropertyInputSourceType));
      const auto ascii = static_cast<CFBooleanRef>(TISGetInputSourceProperty(source, kTISPropertyInputSourceIsASCIICapable));
      return type && CFEqual(type, kTISTypeKeyboardLayout) && ascii && CFBooleanGetValue(ascii);
    }

    // Goes from a Roman layout to the input method used last (or the first one), and from an
    // input method to the first Roman layout, as macOS's Caps Lock switching does.
    void toggle(void *) {
      const auto current = TISCopyCurrentKeyboardInputSource();
      if (!current) {
        return;
      }
      const void *keys[] = {kTISPropertyInputSourceCategory, kTISPropertyInputSourceIsSelectCapable};
      const void *values[] = {kTISCategoryKeyboardInputSource, kCFBooleanTrue};
      const auto filter = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
      const auto sources = TISCreateInputSourceList(filter, false);
      CFRelease(filter);

      const bool roman = is_roman(current);
      if (!roman) {
        last_method = id_of(current);
      }
      TISInputSourceRef target = nullptr;
      TISInputSourceRef first = nullptr;
      for (CFIndex i = 0; sources && i < CFArrayGetCount(sources); ++i) {
        const auto source = static_cast<TISInputSourceRef>(const_cast<void *>(CFArrayGetValueAtIndex(sources, i)));
        if (is_roman(source) == roman) {
          continue;
        }
        if (!first) {
          first = source;
        }
        if (!roman || id_of(source) == last_method) {
          target = source;
          break;
        }
      }
      if (!target) {
        target = first;
      }
      if (target) {
        BOOST_LOG(info) << "Keyboard: switching the input source to "sv << id_of(target);
        TISSelectInputSource(target);
      } else {
        BOOST_LOG(info) << "Keyboard: no other input source to switch to"sv;
      }
      if (sources) {
        CFRelease(sources);
      }
      CFRelease(current);
    }

    /// Switches the input source on the main thread.
    void switch_soon() {
      dispatch_async_f(dispatch_get_main_queue(), nullptr, toggle);
    }
  }  // namespace input_source

  void post_key(input_t &input, const int key, const bool release) {
    auto macos_input = ((macos_input_t *) input.get());
    CGEventRef event = nullptr;
    modifier_flags_t modifier_flags;

    if (modifier_flags_for_key(key, modifier_flags)) {
      event = CGEventCreateKeyboardEvent(macos_input->keyboard_source, key, !release);
      if (!event) {
        return;
      }

      CGEventSetIntegerValueField(event, kCGKeyboardEventKeycode, key);

      if (release) {
        macos_input->kb_flags &= ~modifier_flags.device;
        if ((macos_input->kb_flags & modifier_flags.all_devices) == 0) {
          macos_input->kb_flags &= ~modifier_flags.generic;
        }
      } else {
        macos_input->kb_flags |= modifier_flags.generic | modifier_flags.device;
      }

      CGEventSetType(event, kCGEventFlagsChanged);
    } else {
      event = CGEventCreateKeyboardEvent(macos_input->keyboard_source, key, !release);
      if (!event) {
        return;
      }

      CGEventSetType(event, release ? kCGEventKeyUp : kCGEventKeyDown);
    }

    CGEventSetFlags(event, macos_input->kb_flags | intrinsic_key_flags(key));
    CGEventPost(kCGSessionEventTap, event);
    CFRelease(event);
  }

  /**
   * @brief Posts a modifier change with the given flags, without touching the client's modifier
   *        state.
   * @param input The platform input.
   * @param key The modifier key that changed.
   * @param flags Every modifier held after the change.
   */
  void post_flags(input_t &input, const int key, const CGEventFlags flags) {
    auto macos_input = ((macos_input_t *) input.get());
    const auto event = CGEventCreateKeyboardEvent(macos_input->keyboard_source, key, true);
    if (!event) {
      return;
    }
    CGEventSetIntegerValueField(event, kCGKeyboardEventKeycode, key);
    CGEventSetType(event, kCGEventFlagsChanged);
    CGEventSetFlags(event, flags);
    CGEventPost(kCGSessionEventTap, event);
    CFRelease(event);
  }

  /**
   * @brief Posts Space with Command held in place of the client's Option, for Spotlight.
   * @details iPadOS keeps Command-Space for itself, so the client never sends it; Option-Space
   *          stands in. Option is released around the Space, and held again after, so the Mac
   *          sees Command-Space and not Command-Option-Space, which opens a Finder search.
   * @param input The platform input.
   * @param release Whether Space was released.
   */
  void post_option_space(input_t &input, const bool release) {
    auto macos_input = ((macos_input_t *) input.get());
    constexpr CGEventFlags option = kCGEventFlagMaskAlternate | NX_DEVICELALTKEYMASK | NX_DEVICERALTKEYMASK;
    constexpr CGEventFlags command = kCGEventFlagMaskCommand | NX_DEVICELCMDKEYMASK;
    const auto others = macos_input->kb_flags & ~option;
    const auto post_space = [&](const bool down) {
      const auto event = CGEventCreateKeyboardEvent(macos_input->keyboard_source, kVK_Space, down);
      if (!event) {
        return;
      }
      CGEventSetFlags(event, others | command);
      CGEventPost(kCGSessionEventTap, event);
      CFRelease(event);
    };
    if (!release) {
      BOOST_LOG(info) << "Keyboard: Option-Space as Command-Space"sv;
      post_flags(input, kVK_Option, others);
      post_flags(input, kVK_Command, others | command);
      post_space(true);
      return;
    }
    post_space(false);
    post_flags(input, kVK_Command, others);
    if (macos_input->kb_flags & kCGEventFlagMaskAlternate) {
      post_flags(input, kVK_Option, macos_input->kb_flags);
    }
  }

  void keyboard_update(input_t &input, uint16_t modcode, bool release, uint8_t flags) {
    auto key = keysym(modcode);

    BOOST_LOG(debug) << "got keycode: 0x"sv << std::hex << modcode << ", translated to: 0x" << std::hex << key << ", release:" << release;

    // The Globe key switches the input source, as it does on a Mac set to.
    if (modcode == input_source::VK_GLOBE) {
      if (!release) {
        input_source::switch_soon();
      }
      return;
    }

    // Caps Lock is the Chinese/English key of Chinese keyboards: a tap switches the input source,
    // and holding it is Caps Lock, as on a Mac set to switch with Caps Lock.
    if (key == kVK_CapsLock) {
      static bool caps_down = false;
      static std::chrono::steady_clock::time_point caps_down_time;
      const auto now = std::chrono::steady_clock::now();
      if (!release) {
        if (!caps_down) {
          caps_down = true;
          caps_down_time = now;
        }
        return;
      }
      caps_down = false;
      BOOST_LOG(info) << "Keyboard: Caps Lock held for "sv << std::chrono::duration_cast<std::chrono::milliseconds>(now - caps_down_time).count() << " ms"sv;
      if (now - caps_down_time < input_source::CAPS_LOCK_HOLD) {
        input_source::switch_soon();
      } else {
        post_key(input, key, false);
        post_key(input, key, true);
      }
      return;
    }

    if (key < 0) {
      return;
    }

    // Option-Space, with no other modifier, opens Spotlight, as iPadOS keeps Command-Space.
    if (key == kVK_Space) {
      static bool option_space = false;
      constexpr CGEventFlags other_modifiers = kCGEventFlagMaskCommand | kCGEventFlagMaskControl | kCGEventFlagMaskShift;
      const auto held = ((macos_input_t *) input.get())->kb_flags;
      if (!release && (held & kCGEventFlagMaskAlternate) && !(held & other_modifiers)) {
        option_space = true;
      }
      if (option_space) {
        post_option_space(input, release);
        option_space = !release;
        return;
      }
    }
    post_key(input, key, release);
  }

  void unicode(input_t &input, char *utf8, int size) {
    auto macos_input = ((macos_input_t *) input.get());
    if (size <= 0) {
      return;
    }
    const auto text = CFStringCreateWithBytes(kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(utf8), size, kCFStringEncodingUTF8, false);
    if (!text) {
      BOOST_LOG(warning) << "Keyboard: dropped text that isn't valid UTF-8"sv;
      return;
    }
    const auto length = CFStringGetLength(text);
    std::u16string units(static_cast<std::size_t>(length), u'\0');
    CFStringGetCharacters(text, CFRangeMake(0, length), reinterpret_cast<UniChar *>(units.data()));
    CFRelease(text);

    // Each piece is typed as a Space key that carries the text, as Chrome Remote Desktop does. Apps
    // insert the text the event carries, an input method such as Pinyin lets a Space through when
    // nothing is being composed, and an app that ignores the text sees a Space. No modifiers, so a
    // held Command doesn't turn the text into shortcuts. The text itself isn't logged: it may be a
    // password.
    const auto pieces = macos_text_input::event_pieces(units);
    BOOST_LOG(debug) << "Keyboard: typing "sv << units.size() << " UTF-16 units of text in "sv << pieces.size() << " events"sv;
    for (const auto &piece : pieces) {
      for (const bool down : {true, false}) {
        const auto event = CGEventCreateKeyboardEvent(macos_input->keyboard_source, kVK_Space, down);
        if (!event) {
          return;
        }
        CGEventKeyboardSetUnicodeString(event, piece.size(), reinterpret_cast<const UniChar *>(piece.data()));
        CGEventSetFlags(event, 0);
        CGEventPost(kCGSessionEventTap, event);
        CFRelease(event);
      }
    }
  }

  int alloc_gamepad(input_t &input, const gamepad_id_t &id, const gamepad_arrival_t &metadata, feedback_queue_t feedback_queue) {
    BOOST_LOG(info) << "alloc_gamepad: Gamepad not yet implemented for MacOS."sv;
    return -1;
  }

  void free_gamepad(input_t &input, int nr) {
    BOOST_LOG(info) << "free_gamepad: Gamepad not yet implemented for MacOS."sv;
  }

  void gamepad_update(input_t &input, int nr, const gamepad_state_t &gamepad_state) {
    BOOST_LOG(info) << "gamepad: Gamepad not yet implemented for MacOS."sv;
  }

  // returns current mouse location:
  util::point_t get_mouse_loc(input_t &input) {
    // Creating a new event every time to avoid any reuse risk
    const auto macos_input = static_cast<macos_input_t *>(input.get());
    const auto snapshot_event = CGEventCreate(macos_input->source);
    const auto current = CGEventGetLocation(snapshot_event);
    CFRelease(snapshot_event);
    return util::point_t {
      current.x,
      current.y
    };
  }

  void post_mouse(
    input_t &input,
    const CGMouseButton button,
    const CGEventType type,
    const util::point_t raw_location,
    const util::point_t previous_location,
    const int click_count
  ) {
    BOOST_LOG(debug) << "mouse_event: "sv << button << ", type: "sv << type << ", location:"sv << raw_location.x << ":"sv << raw_location.y << " click_count: "sv << click_count;

    const auto macos_input = static_cast<macos_input_t *>(input.get());
    const auto event = macos_input->mouse_event;

    // Keep the pointer on the streamed display, or on a Remote Monitor display, which someone is
    // also watching.
    auto display = current_display(macos_input);
    CGDirectDisplayID display_at_point = kCGNullDirectDisplay;
    uint32_t count = 0;
    if (CGGetDisplaysWithPoint(CGPointMake(raw_location.x, raw_location.y), 1, &display_at_point, &count) == kCGErrorSuccess && count == 1 &&
        macos_virtual_display::is_remote_display(display_at_point)) {
      display = display_at_point;
    }
    const CGRect display_bounds = CGDisplayBounds(display);
    const auto location = CGPoint {
      std::clamp(raw_location.x, display_bounds.origin.x, display_bounds.origin.x + display_bounds.size.width - 1),
      std::clamp(raw_location.y, display_bounds.origin.y, display_bounds.origin.y + display_bounds.size.height - 1)
    };

    CGEventSetType(event, type);
    CGEventSetLocation(event, location);
    CGEventSetIntegerValueField(event, kCGMouseEventButtonNumber, button);
    CGEventSetIntegerValueField(event, kCGMouseEventClickState, click_count);

    // Include deltas so some 3D applications can consume changes (game cameras, etc)
    const double deltaX = raw_location.x - previous_location.x;
    const double deltaY = raw_location.y - previous_location.y;
    CGEventSetDoubleValueField(event, kCGMouseEventDeltaX, deltaX);
    CGEventSetDoubleValueField(event, kCGMouseEventDeltaY, deltaY);

    // Inject modifier flags into mouse events so that shift+click and similar combinations work correctly.
    CGEventSetFlags(event, macos_input->kb_flags);
    // The client's mouse brings back a pointer that touch hid.
    CGEventSetIntegerValueField(event, kCGEventSourceUserData, touch_cursor::client_tag);
    CGEventPost(kCGHIDEventTap, event);
    // For why this is here, see:
    // https://stackoverflow.com/questions/15194409/simulated-mouseevent-not-working-properly-osx
    CGWarpMouseCursorPosition(location);
  }

  inline CGEventType event_type_mouse(input_t &input) {
    const auto macos_input = static_cast<macos_input_t *>(input.get());

    if (macos_input->mouse_down[0]) {
      return kCGEventLeftMouseDragged;
    }
    if (macos_input->mouse_down[1]) {
      return kCGEventOtherMouseDragged;
    }
    if (macos_input->mouse_down[2]) {
      return kCGEventRightMouseDragged;
    }
    return kCGEventMouseMoved;
  }

  void move_mouse(
    input_t &input,
    const int deltaX,
    const int deltaY
  ) {
    const auto current = get_mouse_loc(input);

    const auto location = util::point_t {current.x + deltaX, current.y + deltaY};
    post_mouse(input, kCGMouseButtonLeft, event_type_mouse(input), location, current, 0);
  }

  // Maps a point in the stream's touch port to a global screen point on the display it belongs to.
  CGPoint stream_location(macos_input_t *macos_input, const touch_port_t &touch_port, const float x, const float y) {
    const auto display = pointer_display(macos_input, touch_port);
    const auto scaling = display == macos_input->display ? macos_input->displayScaling : display_scaling(display);

    // in order to get the correct mouse location for capturing display , we need to add the display bounds to the location
    const CGRect display_bounds = CGDisplayBounds(display);
    return CGPointMake(x * scaling + display_bounds.origin.x, y * scaling + display_bounds.origin.y);
  }

  void abs_mouse(
    input_t &input,
    const touch_port_t &touch_port,
    const float x,
    const float y
  ) {
    const auto macos_input = static_cast<macos_input_t *>(input.get());
    const auto location = stream_location(macos_input, touch_port, x, y);

    post_mouse(input, kCGMouseButtonLeft, event_type_mouse(input), util::point_t {location.x, location.y}, get_mouse_loc(input), 0);
  }

  void button_mouse(input_t &input, const int button, const bool release) {
    CGMouseButton mac_button;
    CGEventType event;

    const auto macos_input = static_cast<macos_input_t *>(input.get());

    switch (button) {
      case 1:
        mac_button = kCGMouseButtonLeft;
        event = release ? kCGEventLeftMouseUp : kCGEventLeftMouseDown;
        break;
      case 2:
        mac_button = kCGMouseButtonCenter;
        event = release ? kCGEventOtherMouseUp : kCGEventOtherMouseDown;
        break;
      case 3:
        mac_button = kCGMouseButtonRight;
        event = release ? kCGEventRightMouseUp : kCGEventRightMouseDown;
        break;
      default:
        BOOST_LOG(warning) << "Unsupported mouse button for MacOS: "sv << button;
        return;
    }

    macos_input->mouse_down[mac_button] = !release;

    // if the last mouse down was less than MULTICLICK_DELAY_MS, we send a double click event
    const auto now = std::chrono::steady_clock::now();
    const auto mouse_position = get_mouse_loc(input);

    if (now < macos_input->last_mouse_event[mac_button][release] + MULTICLICK_DELAY_MS) {
      post_mouse(input, mac_button, event, mouse_position, mouse_position, 2);
    } else {
      post_mouse(input, mac_button, event, mouse_position, mouse_position, 1);
    }

    macos_input->last_mouse_event[mac_button][release] = now;
  }

  int get_scroll_lines_per_detent(double &scrollwheel_scaling) {
    double scale = DEFAULT_SCROLLWHEEL_SCALING;
    const auto value = CFPreferencesCopyValue(CFSTR("com.apple.scrollwheel.scaling"), kCFPreferencesAnyApplication, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
    if (value) {
      if (CFGetTypeID(value) == CFNumberGetTypeID()) {
        CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberDoubleType, &scale);
      } else if (CFGetTypeID(value) == CFStringGetTypeID()) {
        scale = CFStringGetDoubleValue(static_cast<CFStringRef>(value));
      }
      CFRelease(value);
    }

    if (!std::isfinite(scale)) {
      scale = DEFAULT_SCROLLWHEEL_SCALING;
    }

    scrollwheel_scaling = scale;

    // com.apple.scrollwheel.scaling stores the Mouse scroll speed slider position, not
    // the scroll multiplier itself. The slider is 0..1 and Apple's default is 0.3125,
    // so anchor 0 at one line per wheel detent and 0.3125 at five lines.
    const auto scroll_scale = std::clamp(scale, 0.0, 1.0);
    constexpr double lines_per_scroll_scale = (DEFAULT_SCROLL_LINES_PER_DETENT - 1.0) / DEFAULT_SCROLLWHEEL_SCALING;

    return std::max(1, static_cast<int>(std::ceil(1.0 + scroll_scale * lines_per_scroll_scale)));
  }

  int scroll_pixels(const macos_input_t *macos_input, const int high_res_distance) {
    const auto source_pixels_per_line = CGEventSourceGetPixelsPerLine(macos_input->source);
    const auto pixels_per_line = source_pixels_per_line > 0 ? static_cast<int>(source_pixels_per_line + 0.5) : 10;
    const auto scaled_pixels = static_cast<int64_t>(high_res_distance) * std::max(1, pixels_per_line) * std::max(1, macos_input->scroll_lines_per_detent);

    return static_cast<int>(scaled_pixels / WHEEL_DELTA);
  }

  void post_scroll(macos_input_t *macos_input, const int wheelY, const int wheelX) {
    if (wheelY == 0 && wheelX == 0) {
      return;
    }

    CGEventRef event = CGEventCreateScrollWheelEvent(macos_input->source, kCGScrollEventUnitPixel, 2, wheelY, wheelX);
    if (!event) {
      return;
    }

    CGEventSetIntegerValueField(event, kCGScrollWheelEventIsContinuous, 1);
    CGEventSetIntegerValueField(event, kCGEventSourceUserData, touch_cursor::client_tag);
    CGEventPost(kCGHIDEventTap, event);
    CFRelease(event);
  }

  void post_scroll(input_t &input, const int wheelY, const int wheelX) {
    post_scroll(static_cast<macos_input_t *>(input.get()), wheelY, wheelX);
  }

  void scroll(input_t &input, const int high_res_distance) {
    post_scroll(input, scroll_pixels(static_cast<macos_input_t *>(input.get()), high_res_distance), 0);
  }

  void hscroll(input_t &input, int high_res_distance) {
    post_scroll(input, 0, scroll_pixels(static_cast<macos_input_t *>(input.get()), high_res_distance));
  }

  /**
   * @brief Hides the pointer while fingers drive it, as an iPad does, and shows it again where it
   *        was as soon as a mouse or trackpad moves, on the Mac or on the client.
   * @details The emulated touch still moves the pointer, since scrolls and gestures go to the
   *          window under it. A listen-only event tap tells the emulation's own events (event_tag,
   *          or posted here without a tag) from the client's mouse (client_tag) and from a mouse on
   *          this Mac, and brings the pointer back for the last two.
   */
  namespace touch_cursor {
    std::mutex mutex;  ///< Guards hiding, showing, and the saved position.
    std::atomic<bool> hidden {false};  ///< The touch emulation hid the pointer.
    int hide_count = 0;  ///< Hides not matched by a show yet.
    CGPoint saved {};  ///< Where the pointer was before touch hid it.
    bool tap_started = false;  ///< The event tap that shows the pointer again was started.
    std::atomic<CFMachPortRef> tap {nullptr};  ///< That event tap, once it runs.

    /**
     * @brief Lets this process hide the pointer while another app is in front.
     * @details CGDisplayHideCursor only works for the frontmost app unless the connection sets
     *          the private SetsCursorInBackground property, which cursor-hiding utilities use.
     * @return Whether hiding can work.
     */
    bool allow_in_background() {
      static const bool allowed = [] {
        using default_connection_fn = int (*)();
        using set_property_fn = CGError (*)(int, int, CFStringRef, CFTypeRef);
        const auto default_connection = reinterpret_cast<default_connection_fn>(dlsym(RTLD_DEFAULT, "_CGSDefaultConnection"));
        const auto set_property = reinterpret_cast<set_property_fn>(dlsym(RTLD_DEFAULT, "CGSSetConnectionProperty"));
        if (!default_connection || !set_property) {
          BOOST_LOG(warning) << "Touch: can't hide the pointer during touch, this macOS has no SetsCursorInBackground"sv;
          return false;
        }
        const auto connection = default_connection();
        return set_property(connection, connection, CFSTR("SetsCursorInBackground"), kCFBooleanTrue) == kCGErrorSuccess;
      }();
      return allowed;
    }

    /// Whether macOS shows the pointer; false when it can't tell, so a hide isn't repeated.
    bool visible() {
      using is_visible_fn = boolean_t (*)();
      static const auto is_visible = reinterpret_cast<is_visible_fn>(dlsym(RTLD_DEFAULT, "CGCursorIsVisible"));
      return is_visible && is_visible();
    }

    // Hides the pointer once more when macOS showed it while touch had it hidden. Call with the
    // mutex held.
    void hide_again() {
      if (!hidden.load() || !visible()) {
        return;
      }
      static int reshown = 0;
      if (reshown++ < 5) {
        BOOST_LOG(info) << "Touch: macOS showed the pointer during touch; hiding it again"sv;
      }
      if (CGDisplayHideCursor(kCGNullDirectDisplay) == kCGErrorSuccess) {
        ++hide_count;
      }
    }

    // macOS shows the pointer on its own at times, such as when an app opens a window or a tab,
    // so check about every frame while it's hidden; it then flickers at most.
    void on_timer(CFRunLoopTimerRef, void *) {
      if (!hidden.load()) {
        return;
      }
      std::lock_guard lock {mutex};
      hide_again();
    }

    CGPoint pointer_location() {
      const auto event = CGEventCreate(nullptr);
      const auto location = event ? CGEventGetLocation(event) : CGPoint {};
      if (event) {
        CFRelease(event);
      }
      return location;
    }

    /**
     * @brief Shows the pointer if the touch emulation hid it.
     * @param restore Put it back where it was before touch, for a mouse on this Mac.
     */
    void show(const bool restore) {
      if (!hidden.load()) {
        return;
      }
      std::lock_guard lock {mutex};
      if (!hidden.exchange(false)) {
        return;
      }
      if (restore) {
        CGWarpMouseCursorPosition(saved);
        // A warp holds back local mouse movement for a moment; this lets it through at once.
        CGAssociateMouseAndMouseCursorPosition(true);
      }
      for (; hide_count > 0; --hide_count) {
        CGDisplayShowCursor(kCGNullDirectDisplay);
      }
    }

    CGEventRef on_event(CGEventTapProxy, const CGEventType type, const CGEventRef event, void *) {
      if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        if (const auto port = tap.load()) {
          CGEventTapEnable(port, true);
        }
        return event;
      }
      if (!hidden.load()) {
        return event;
      }
      const auto tag = CGEventGetIntegerValueField(event, kCGEventSourceUserData);
      if (tag == event_tag) {
        return event;
      }
      const bool posted_here = CGEventGetIntegerValueField(event, kCGEventSourceUnixProcessID) == getpid();
      if (posted_here && tag != client_tag) {
        return event;  // One of the emulation's own events, which lost its tag on the way.
      }
      BOOST_LOG(info) << "Touch: showing the pointer for "sv << (posted_here ? "the client's mouse"sv : "a mouse on this Mac"sv) << " (event type "sv << type << ')';
      show(!posted_here);
      return event;
    }

    // Starts the listen-only tap that watches for pointer movement other than the emulation's.
    void start_tap() {
      if (tap_started) {
        return;
      }
      tap_started = true;
      std::thread([] {
        pthread_setname_np("sunshine-enhanced.touch-cursor");
        const CGEventMask mask = CGEventMaskBit(kCGEventMouseMoved) | CGEventMaskBit(kCGEventLeftMouseDragged) |
                                 CGEventMaskBit(kCGEventRightMouseDragged) | CGEventMaskBit(kCGEventOtherMouseDragged) |
                                 CGEventMaskBit(kCGEventLeftMouseDown) | CGEventMaskBit(kCGEventRightMouseDown) |
                                 CGEventMaskBit(kCGEventOtherMouseDown) | CGEventMaskBit(kCGEventScrollWheel);
        const auto port = CGEventTapCreate(kCGSessionEventTap, kCGTailAppendEventTap, kCGEventTapOptionListenOnly, mask, on_event, nullptr);
        if (!port) {
          BOOST_LOG(warning) << "Touch: can't watch the mouse, so the pointer stays visible during touch"sv;
          return;
        }
        tap = port;
        const auto source = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, port, 0);
        CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopCommonModes);
        CFRelease(source);
        constexpr CFTimeInterval interval = 0.016;
        const auto timer = CFRunLoopTimerCreate(kCFAllocatorDefault, CFAbsoluteTimeGetCurrent() + interval, interval, 0, 0, on_timer, nullptr);
        CFRunLoopAddTimer(CFRunLoopGetCurrent(), timer, kCFRunLoopCommonModes);
        CFRelease(timer);
        CGEventTapEnable(port, true);
        CFRunLoopRun();
      }).detach();
    }

    /// Starts watching the mouse ahead of the first touch, so that touch can hide the pointer.
    void prepare() {
      std::lock_guard lock {mutex};
      start_tap();
    }

    /**
     * @brief Hides the pointer for touch, until a mouse or trackpad moves.
     * @details Called for every finger down and move: macOS shows the pointer again on its own
     *          at times, such as when a tap brings another app forward, so a hidden state isn't
     *          trusted without checking.
     */
    void hide() {
      std::lock_guard lock {mutex};
      if (!allow_in_background()) {
        return;
      }
      // Without the tap nothing would bring the pointer back, so hide only once it runs.
      start_tap();
      if (!tap.load()) {
        return;
      }
      if (hidden.load()) {
        hide_again();
        return;
      }
      saved = pointer_location();
      if (CGDisplayHideCursor(kCGNullDirectDisplay) == kCGErrorSuccess) {
        ++hide_count;
        hidden = true;
      }
    }
  }  // namespace touch_cursor

  /**
   * @brief Finds what an Accessibility role means for one finger moving right away.
   * @param role The element's role.
   * @return Scroll for scrolling content; drag for controls, window chrome, menus, the menu bar,
   *         and the Dock; nothing when the element's parent decides.
   */
  std::optional<macos_touch_gesture::target_e> role_target(const CFStringRef role) {
    static const CFStringRef scrolling[] = {
      CFSTR("AXScrollArea"),
      CFSTR("AXWebArea"),
      CFSTR("AXTextArea"),
      CFSTR("AXTable"),
      CFSTR("AXOutline"),
      CFSTR("AXList"),
      CFSTR("AXBrowser"),
      CFSTR("AXGrid"),
    };
    // A window reached without passing scrolling content means its chrome: the title bar,
    // toolbar, sidebar header, or status bar, which drag.
    static const CFStringRef dragging[] = {
      CFSTR("AXSlider"),
      CFSTR("AXScrollBar"),
      CFSTR("AXSplitter"),
      CFSTR("AXValueIndicator"),
      CFSTR("AXIncrementor"),
      CFSTR("AXDockItem"),
      CFSTR("AXMenuBar"),
      CFSTR("AXMenuBarItem"),
      CFSTR("AXMenu"),
      CFSTR("AXMenuItem"),
      CFSTR("AXToolbar"),
      CFSTR("AXWindow"),
    };
    for (const auto candidate : dragging) {
      if (CFEqual(role, candidate)) {
        return macos_touch_gesture::target_e::drag;
      }
    }
    for (const auto candidate : scrolling) {
      if (CFEqual(role, candidate)) {
        return macos_touch_gesture::target_e::scroll;
      }
    }
    return std::nullopt;
  }

  /**
   * @brief Whether an Accessibility element has a role.
   * @param element The element.
   * @param role The role to look for.
   * @return Whether the element's role is that role.
   */
  bool has_role(const AXUIElementRef element, const CFStringRef role) {
    CFTypeRef value = nullptr;
    if (AXUIElementCopyAttributeValue(element, kAXRoleAttribute, &value) != kAXErrorSuccess || !value) {
      return false;
    }
    const bool same = CFGetTypeID(value) == CFStringGetTypeID() && CFEqual(value, role);
    CFRelease(value);
    return same;
  }

  /**
   * @brief Whether scrolling content scrolls only up and down.
   * @details Finds the scroll area holding the content, the content itself included, and
   *          looks for a horizontal scroll bar. Content without a scroll area nearby counts as
   *          vertical, as text and lists are.
   * @param content The scrolling content; this doesn't release it.
   * @return Whether it scrolls only vertically.
   */
  bool scrolls_only_vertically(const AXUIElementRef content) {
    auto element = static_cast<AXUIElementRef>(CFRetain(content));
    bool vertical = true;
    for (int depth = 0; element && depth < 6; ++depth) {
      if (has_role(element, kAXScrollAreaRole)) {
        CFTypeRef bar = nullptr;
        if (AXUIElementCopyAttributeValue(element, kAXHorizontalScrollBarAttribute, &bar) == kAXErrorSuccess && bar) {
          vertical = false;
          CFRelease(bar);
        }
        break;
      }
      CFTypeRef parent = nullptr;
      if (AXUIElementCopyAttributeValue(element, kAXParentAttribute, &parent) != kAXErrorSuccess) {
        parent = nullptr;
      }
      CFRelease(element);
      element = static_cast<AXUIElementRef>(parent);
    }
    if (element) {
      CFRelease(element);
    }
    return vertical;
  }

  /**
   * @brief Finds whether one finger moving right away scrolls or drags where it lands.
   * @details Asks Accessibility for the element at the point and walks up its parents until a
   *          role decides, as an iPad scrolls content but drags controls. Content that scrolls
   *          only up and down, such as text and lists, drags when the finger moves sideways, as
   *          on Windows. Anything undecided, or an app that doesn't answer in time, scrolls.
   * @param point Where the finger landed, in global points.
   * @return What the finger does.
   */
  macos_touch_gesture::target_e touch_target(const macos_touch_gesture::point_t point) {
    static const AXUIElementRef system_wide = [] {
      const auto element = AXUIElementCreateSystemWide();
      // A busy app mustn't stall touch input. On the system-wide element this sets the timeout
      // of every Accessibility call this process makes.
      AXUIElementSetMessagingTimeout(element, 0.05F);
      return element;
    }();

    AXUIElementRef element = nullptr;
    if (AXUIElementCopyElementAtPosition(system_wide, static_cast<float>(point.x), static_cast<float>(point.y), &element) != kAXErrorSuccess) {
      return macos_touch_gesture::target_e::scroll;
    }

    auto target = macos_touch_gesture::target_e::scroll;
    for (int depth = 0; element && depth < 16; ++depth) {
      std::optional<macos_touch_gesture::target_e> found;
      CFTypeRef role = nullptr;
      if (AXUIElementCopyAttributeValue(element, kAXRoleAttribute, &role) == kAXErrorSuccess && role) {
        if (CFGetTypeID(role) == CFStringGetTypeID()) {
          found = role_target(static_cast<CFStringRef>(role));
        }
        CFRelease(role);
      }
      if (found) {
        target = *found;
        if (target == macos_touch_gesture::target_e::scroll && scrolls_only_vertically(element)) {
          target = macos_touch_gesture::target_e::scroll_vertical;
        }
        break;
      }

      CFTypeRef parent = nullptr;
      if (AXUIElementCopyAttributeValue(element, kAXParentAttribute, &parent) != kAXErrorSuccess) {
        parent = nullptr;
      }
      CFRelease(element);
      element = static_cast<AXUIElementRef>(parent);
    }
    if (element) {
      CFRelease(element);
    }
    return target;
  }

  /**
   * @brief Per-client pen and touch state.
   *
   * The pen is posted as a tablet device: proximity events as it enters, leaves, or changes tool,
   * and mouse events carrying the tablet fields (pressure, tilt, rotation, buttons) while it is
   * in range.
   *
   * On macOS 27, with the touch helper installed and signed, fingers go to a virtual HID
   * touchscreen on the client's display (see touchscreen.h), so macOS sees direct touches.
   * Otherwise touch is emulated: macos_touch_gesture::recognizer_t turns the fingers into the
   * clicks, phased scrolls with momentum, drags, and pinch, rotate, and system swipe gestures a
   * trackpad would make, and a thread ticks it for momentum. An overlay shows where the fingers
   * land and what holding them does (see touch_feedback.h). Each gesture keeps the route it
   * started with.
   */
  class macos_client_input_t: public client_input_t {
  public:
    explicit macos_client_input_t(macos_input_t *macos_input):
        macos_input {macos_input} {
      // Make the streamed display's touchscreen now, so it's ready before the first touch. A
      // Remote Monitor stream's own display isn't known until a touch names it, and is made then.
      macos_touchscreen::prepare(this, current_display(macos_input));
      touch_cursor::prepare();
      ticker = std::thread([this] {
        tick_loop();
      });
    }

    ~macos_client_input_t() override {
      {
        std::lock_guard lock {events_mutex};
        stopping = true;
      }
      ticker_wake.notify_all();
      if (ticker.joinable()) {
        ticker.join();
      }
      cancel_trackpad();
      pen_release();
      // Release a held button and stop scrolling.
      execute(gestures.cancel_all(std::chrono::steady_clock::now()));
      update_feedback(macos_touch_feedback::cause_e::touch);
      touch_cursor::show(false);
      // The client is gone: lift its fingers, and remove the touchscreen if it was the last
      // client on that display.
      macos_touchscreen::release(this);
    }

    void trackpad_update(bool rotate, voidlink::phase_e phase, float delta);
    void pen_update(const touch_port_t &touch_port, const pen_input_t &pen);
    void touch_update(const touch_port_t &touch_port, const touch_input_t &touch);

  private:
    enum class touch_route_e {
      none,  ///< No finger is down.
      emulation,  ///< This gesture is emulated with mouse and scroll events.
      touchscreen,  ///< This gesture goes to the virtual touchscreen.
    };

    bool touchscreen_update(const touch_port_t &touch_port, const touch_input_t &touch);
    void touchscreen_end();

    // Pen buttons, in the order used for the pressed state: tip, then the barrel buttons.
    enum pen_button_e {
      PEN_TIP,
      PEN_PRIMARY,
      PEN_SECONDARY,
      PEN_TERTIARY,
      PEN_BUTTON_COUNT
    };

    static constexpr double MULTICLICK_DISTANCE = 6;

    // Private CGEvent fields of trackpad gestures, which WindowServer and AppKit read (NSEvent's
    // magnification, rotation, and phase come from them). macOS has no public API to post these.
    static constexpr auto FIELD_EVENT_TYPE = static_cast<CGEventField>(55);  ///< The event type, for types CGEventType doesn't name.
    static constexpr auto FIELD_GESTURE_HID_TYPE = static_cast<CGEventField>(110);  ///< The gesture's IOHIDEventType.
    static constexpr auto FIELD_ZOOM_VALUE = static_cast<CGEventField>(113);  ///< Magnification change.
    static constexpr auto FIELD_ROTATION_VALUE = static_cast<CGEventField>(114);  ///< Rotation in degrees, counter-clockwise.
    static constexpr auto FIELD_GESTURE_PHASE = static_cast<CGEventField>(132);  ///< IOHIDEventPhaseBits.
    static constexpr std::int64_t EVENT_TYPE_GESTURE = 29;  ///< NSEventTypeGesture.
    static constexpr std::int64_t HID_ROTATION = 5;  ///< kIOHIDEventTypeRotation.
    static constexpr std::int64_t HID_ZOOM = 8;  ///< kIOHIDEventTypeZoom.
    /// System swipe progress, a share of config_t::swipe_distance, that switches Spaces or opens Mission Control.
    static constexpr double SWIPE_TRIGGER = 0.12;
    /// A shorter system swipe still counts when the fingers lift this fast, in progress per second.
    static constexpr double SWIPE_FLICK_SPEED = 1.0;
    static constexpr double SWIPE_FLICK = 0.05;
    static constexpr int POINTER_PEN = 1;  // NX_TABLET_POINTER_PEN
    static constexpr int POINTER_ERASER = 3;  // NX_TABLET_POINTER_ERASER
    // NX_TABLET_CAPABILITY_ DEVICEID, BUTTONS, TILTX, TILTY, PRESSURE, and ROTATION.
    static constexpr int TABLET_CAPABILITIES = 0x0001 | 0x0040 | 0x0080 | 0x0100 | 0x0400 | 0x2000;

    static CGMouseButton mouse_button(const int pen_button) {
      switch (pen_button) {
        case PEN_TIP:
          return kCGMouseButtonLeft;
        case PEN_PRIMARY:
          return kCGMouseButtonRight;
        case PEN_SECONDARY:
          return kCGMouseButtonCenter;
        default:
          return static_cast<CGMouseButton>(3);
      }
    }

    static CGEventType button_event(const int pen_button, const bool down, const bool dragged) {
      switch (pen_button) {
        case PEN_TIP:
          return dragged ? kCGEventLeftMouseDragged : (down ? kCGEventLeftMouseDown : kCGEventLeftMouseUp);
        case PEN_PRIMARY:
          return dragged ? kCGEventRightMouseDragged : (down ? kCGEventRightMouseDown : kCGEventRightMouseUp);
        default:
          return dragged ? kCGEventOtherMouseDragged : (down ? kCGEventOtherMouseDown : kCGEventOtherMouseUp);
      }
    }

    CGPoint clamp_to_display(const CGPoint &point) const {
      CGDirectDisplayID display = current_display(macos_input);
      CGDirectDisplayID display_at_point = kCGNullDirectDisplay;
      uint32_t count = 0;
      if (CGGetDisplaysWithPoint(point, 1, &display_at_point, &count) == kCGErrorSuccess && count == 1 &&
          macos_virtual_display::is_remote_display(display_at_point)) {
        display = display_at_point;
      }
      const CGRect bounds = CGDisplayBounds(display);
      return CGPointMake(
        std::clamp(point.x, bounds.origin.x, bounds.origin.x + bounds.size.width - 1),
        std::clamp(point.y, bounds.origin.y, bounds.origin.y + bounds.size.height - 1)
      );
    }

    void post_event(CGEventRef event) const {
      CGEventSetFlags(event, macos_input->kb_flags);
      // Marks the event as ours, so the pointer stays hidden through touch.
      CGEventSetIntegerValueField(event, kCGEventSourceUserData, touch_cursor::event_tag);
      CGEventPost(kCGHIDEventTap, event);
      CFRelease(event);
    }

    // Posts a mouse event at location; pressure and tilt are set for pen events only.
    void post_mouse_event(const CGEventType type, const CGMouseButton button, const CGPoint &location, const int click_count, const pen_input_t *pen = nullptr) {
      const auto event = CGEventCreateMouseEvent(macos_input->source, type, location, button);
      if (!event) {
        return;
      }

      CGEventSetIntegerValueField(event, kCGMouseEventClickState, click_count);
      if (have_location) {
        CGEventSetDoubleValueField(event, kCGMouseEventDeltaX, location.x - last_location.x);
        CGEventSetDoubleValueField(event, kCGMouseEventDeltaY, location.y - last_location.y);
      }

      if (pen) {
        double tilt_x = 0;
        double tilt_y = 0;
        // Convert the tilt from vertical and the direction it leans into X and Y tilt, from -1 to 1.
        if (pen->tilt != LI_TILT_UNKNOWN && pen->rotation != LI_ROT_UNKNOWN) {
          const auto rotation = pen->rotation * (M_PI / 180);
          const auto tilt = pen->tilt * (M_PI / 180);
          const auto r = std::sin(tilt);
          const auto z = std::cos(tilt);
          tilt_x = std::atan2(std::sin(-rotation) * r, z) / (M_PI / 2);
          tilt_y = std::atan2(std::cos(-rotation) * r, z) / (M_PI / 2);
        }

        int buttons = 0;
        for (int i = 0; i < PEN_BUTTON_COUNT; ++i) {
          if (pen_down[i]) {
            buttons |= 1 << i;
          }
        }

        // The subtype has to be set before the other tablet fields.
        CGEventSetIntegerValueField(event, kCGMouseEventSubtype, kCGEventMouseSubtypeTabletPoint);
        CGEventSetIntegerValueField(event, kCGTabletEventPointButtons, buttons);
        const double pressure = pen_down[PEN_TIP] ? pen->pressureOrDistance : 0.0;
        CGEventSetDoubleValueField(event, kCGTabletEventPointPressure, pressure);
        // NSEvent.pressure on mouse events reads this field instead of the tablet one.
        CGEventSetDoubleValueField(event, kCGMouseEventPressure, pressure);
        CGEventSetDoubleValueField(event, kCGTabletEventTiltX, tilt_x);
        CGEventSetDoubleValueField(event, kCGTabletEventTiltY, tilt_y);
        CGEventSetDoubleValueField(event, kCGTabletEventRotation, voidlink::tablet_rotation(pen->rotation, pen->barrel_roll));
        CGEventSetIntegerValueField(event, kCGTabletEventDeviceID, pen_pointer);
      }

      post_event(event);
      // See post_mouse(): keeps the cursor where the event was posted.
      CGWarpMouseCursorPosition(location);
      last_location = location;
      have_location = true;
    }

    void post_proximity(const bool enter) const {
      const auto event = CGEventCreate(macos_input->source);
      if (!event) {
        return;
      }

      CGEventSetType(event, kCGEventTabletProximity);
      CGEventSetIntegerValueField(event, kCGTabletProximityEventEnterProximity, enter);
      CGEventSetIntegerValueField(event, kCGTabletProximityEventPointerType, pen_pointer);
      CGEventSetIntegerValueField(event, kCGTabletProximityEventDeviceID, pen_pointer);
      CGEventSetIntegerValueField(event, kCGTabletProximityEventPointerID, pen_pointer);
      CGEventSetIntegerValueField(event, kCGTabletProximityEventSystemTabletID, 1);
      CGEventSetIntegerValueField(event, kCGTabletProximityEventTabletID, 1);
      CGEventSetIntegerValueField(event, kCGTabletProximityEventCapabilityMask, TABLET_CAPABILITIES);
      post_event(event);
    }

    // Lifts every pen button and leaves proximity, so nothing stays pressed.
    void pen_release() {
      if (!pen_in_proximity) {
        return;
      }

      pen_input_t pen {};
      pen.tilt = LI_TILT_UNKNOWN;
      pen.rotation = LI_ROT_UNKNOWN;
      for (int i = PEN_BUTTON_COUNT - 1; i >= 0; --i) {
        if (pen_down[i]) {
          pen_down[i] = false;
          post_mouse_event(button_event(i, false, false), mouse_button(i), last_location, i == PEN_TIP ? pen_click_count : 1, &pen);
        }
      }
      post_proximity(false);
      pen_in_proximity = false;
    }

    static std::int64_t phase_bits(const macos_touch_gesture::phase_e phase) {
      switch (phase) {
        case macos_touch_gesture::phase_e::may_begin:
          return kCGScrollPhaseMayBegin;
        case macos_touch_gesture::phase_e::began:
          return kCGScrollPhaseBegan;
        case macos_touch_gesture::phase_e::changed:
          return kCGScrollPhaseChanged;
        case macos_touch_gesture::phase_e::ended:
          return kCGScrollPhaseEnded;
        case macos_touch_gesture::phase_e::cancelled:
          return kCGScrollPhaseCancelled;
      }
      return kCGScrollPhaseChanged;
    }

    static std::int64_t momentum_phase(const macos_touch_gesture::phase_e phase) {
      switch (phase) {
        case macos_touch_gesture::phase_e::began:
          return kCGMomentumScrollPhaseBegin;
        case macos_touch_gesture::phase_e::changed:
          return kCGMomentumScrollPhaseContinue;
        case macos_touch_gesture::phase_e::ended:
        case macos_touch_gesture::phase_e::cancelled:
          return kCGMomentumScrollPhaseEnd;
        default:
          return kCGMomentumScrollPhaseNone;
      }
    }

    // Posts a phased, pixel-precise scroll, as a trackpad does, so apps follow the fingers,
    // rubber-band at the edges, and treat momentum as momentum. Fractions of a point carry over.
    void post_touch_scroll(const macos_touch_gesture::action_t &action) {
      const bool momentum = action.kind == macos_touch_gesture::action_t::kind_e::momentum;
      if (action.phase == macos_touch_gesture::phase_e::began || action.phase == macos_touch_gesture::phase_e::may_begin) {
        scroll_remainder_x = 0;
        scroll_remainder_y = 0;
      }
      scroll_remainder_x += action.delta.x;
      scroll_remainder_y += action.delta.y;
      const auto whole_x = std::trunc(scroll_remainder_x);
      const auto whole_y = std::trunc(scroll_remainder_y);
      scroll_remainder_x -= whole_x;
      scroll_remainder_y -= whole_y;
      if (action.phase == macos_touch_gesture::phase_e::changed && whole_x == 0 && whole_y == 0) {
        return;  // Less than a point so far.
      }

      const auto event = CGEventCreateScrollWheelEvent(macos_input->source, kCGScrollEventUnitPixel, 2, static_cast<int32_t>(whole_y), static_cast<int32_t>(whole_x));
      if (!event) {
        return;
      }
      CGEventSetIntegerValueField(event, kCGScrollWheelEventIsContinuous, 1);
      CGEventSetIntegerValueField(event, kCGScrollWheelEventScrollPhase, momentum ? 0 : phase_bits(action.phase));
      CGEventSetIntegerValueField(event, kCGScrollWheelEventMomentumPhase, momentum ? momentum_phase(action.phase) : kCGMomentumScrollPhaseNone);
      post_event(event);
    }

    // Posts a synthesized gesture the way projects that get them accepted do: made with no event
    // source and posted at the session tap, with no flags or user data added.
    static void post_gesture_event(const CGEventRef event) {
      CGEventPost(kCGSessionEventTap, event);
      CFRelease(event);
    }

    // Posts a magnify or rotate gesture, which apps see as NSEventTypeMagnify or NSEventTypeRotate.
    bool post_gesture(const std::int64_t hid_type, const CGEventField value_field, const macos_touch_gesture::action_t &action, bool at_cursor = false) {
      const auto event = CGEventCreate(nullptr);
      if (!event) return false;
      // VoidLink supplies increments at the current cursor, not a touchscreen centroid.
      if (!at_cursor) CGEventSetLocation(event, CGPointMake(action.point.x, action.point.y));
      CGEventSetIntegerValueField(event, FIELD_EVENT_TYPE, EVENT_TYPE_GESTURE);
      CGEventSetIntegerValueField(event, FIELD_GESTURE_HID_TYPE, hid_type);
      CGEventSetIntegerValueField(event, FIELD_GESTURE_PHASE, phase_bits(action.phase));
      CGEventSetDoubleValueField(event, value_field, action.value);
      post_gesture_event(event);
      return true;
    }

    auto trackpad_sender() {
      return [this](bool rotate, voidlink::phase_e phase, float delta) {
        using macos_touch_gesture::phase_e;
        macos_touch_gesture::action_t action;
        switch (phase) {
          case voidlink::begin: action.phase = phase_e::began; break;
          case voidlink::change: action.phase = phase_e::changed; break;
          case voidlink::end: action.phase = phase_e::ended; break;
          case voidlink::cancel: action.phase = phase_e::cancelled; break;
          default: return false;
        }
        action.value = delta;
        return rotate ? post_gesture(HID_ROTATION, FIELD_ROTATION_VALUE, action, true) :
                        post_gesture(HID_ZOOM, FIELD_ZOOM_VALUE, action, true);
      };
    }

    void cancel_trackpad() {
      trackpad.cancel_all(trackpad_sender());
    }

    // Presses a Mission Control shortcut: the key with Control, and the Fn and keypad flags
    // arrow keys carry, which the shortcuts are registered with.
    static void post_shortcut(const CGKeyCode key) {
      constexpr auto flags = kCGEventFlagMaskControl | kCGEventFlagMaskSecondaryFn | kCGEventFlagMaskNumericPad;
      for (const bool down : {true, false}) {
        const auto event = CGEventCreateKeyboardEvent(nullptr, key, down);
        if (!event) {
          continue;
        }
        CGEventSetFlags(event, flags);
        CGEventPost(kCGHIDEventTap, event);
        CFRelease(event);
      }
    }

    // Three or more fingers switch Spaces and open Mission Control through their keyboard
    // shortcuts, once per swipe: macOS 27 ignores synthesized Dock swipes, which would follow
    // the fingers.
    void system_swipe(const macos_touch_gesture::action_t &action) {
      using phase_e = macos_touch_gesture::phase_e;
      if (action.phase == phase_e::began) {
        swipe_fired = false;
      }
      if (swipe_fired || action.phase == phase_e::cancelled) {
        return;
      }
      const bool far = std::abs(action.value) >= SWIPE_TRIGGER;
      const bool flick = action.phase == phase_e::ended && std::abs(action.value) >= SWIPE_FLICK &&
                         std::abs(action.velocity) >= SWIPE_FLICK_SPEED && (action.velocity > 0) == (action.value > 0);
      if (!far && !flick) {
        return;
      }
      swipe_fired = true;

      // Progress grows as the fingers move left or up, like a trackpad swipe to the next Space.
      const bool forward = action.value > 0;
      CGKeyCode key;
      std::string_view name;
      if (action.motion == macos_touch_gesture::swipe_motion_e::horizontal) {
        key = forward ? kVK_RightArrow : kVK_LeftArrow;
        name = forward ? "the next Space"sv : "the previous Space"sv;
      } else if (forward || mission_control) {
        // Up opens Mission Control and closes it again; down also closes it, as on a trackpad.
        key = kVK_UpArrow;
        name = mission_control ? "closing Mission Control"sv : "Mission Control"sv;
        mission_control = !mission_control;
      } else {
        key = kVK_DownArrow;
        name = "App Exposé"sv;
      }
      BOOST_LOG(info) << "Touch: system swipe to "sv << name;
      post_shortcut(key);
    }

    // Logs where a scroll or gesture begins and ends, to show what the fingers were taken for.
    static void log_gesture(const macos_touch_gesture::action_t &action) {
      using kind_e = macos_touch_gesture::action_t::kind_e;
      using phase_e = macos_touch_gesture::phase_e;
      if (action.phase != phase_e::began && action.phase != phase_e::ended && action.phase != phase_e::cancelled) {
        return;
      }
      std::string_view kind;
      switch (action.kind) {
        case kind_e::scroll:
          kind = "scroll"sv;
          break;
        case kind_e::momentum:
          kind = "momentum"sv;
          break;
        case kind_e::magnify:
          kind = "magnify"sv;
          break;
        case kind_e::rotate:
          kind = "rotate"sv;
          break;
        case kind_e::swipe:
          kind = action.motion == macos_touch_gesture::swipe_motion_e::horizontal ? "horizontal system swipe"sv : "vertical system swipe"sv;
          break;
        default:
          return;
      }
      const auto phase = action.phase == phase_e::began ? "began"sv : action.phase == phase_e::ended ? "ended"sv : "cancelled"sv;
      BOOST_LOG(info) << "Touch: "sv << kind << ' ' << phase << (action.kind == kind_e::swipe ? " at progress "s + std::to_string(action.value) : ""s);
    }

    // Posts what the gesture recognizer decided, in order. Call with events_mutex held.
    void execute(const std::vector<macos_touch_gesture::action_t> &actions) {
      using kind_e = macos_touch_gesture::action_t::kind_e;
      for (const auto &action : actions) {
        log_gesture(action);
        const auto point = CGPointMake(action.point.x, action.point.y);
        const bool right = action.button == macos_touch_gesture::button_e::right;
        const auto button = right ? kCGMouseButtonRight : kCGMouseButtonLeft;
        switch (action.kind) {
          case kind_e::move:
            post_mouse_event(kCGEventMouseMoved, kCGMouseButtonLeft, point, 0);
            break;
          case kind_e::button_down:
            // A click in Mission Control picks a window and closes it.
            mission_control = false;
            post_mouse_event(right ? kCGEventRightMouseDown : kCGEventLeftMouseDown, button, point, action.clicks);
            break;
          case kind_e::button_drag:
            post_mouse_event(right ? kCGEventRightMouseDragged : kCGEventLeftMouseDragged, button, point, action.clicks);
            break;
          case kind_e::button_up:
            post_mouse_event(right ? kCGEventRightMouseUp : kCGEventLeftMouseUp, button, point, action.clicks);
            break;
          case kind_e::scroll:
          case kind_e::momentum:
            post_touch_scroll(action);
            break;
          case kind_e::magnify:
            post_gesture(HID_ZOOM, FIELD_ZOOM_VALUE, action);
            break;
          case kind_e::rotate:
            post_gesture(HID_ROTATION, FIELD_ROTATION_VALUE, action);
            break;
          case kind_e::swipe:
            system_swipe(action);
            break;
        }
      }
    }

    // Shows what the fingers do, when that changed. Call with events_mutex held.
    void update_feedback(const macos_touch_feedback::cause_e cause) {
      const auto feedback = gestures.feedback();
      if (feedback != shown_feedback) {
        shown_feedback = feedback;
        macos_touch_feedback::show(feedback, gestures.config(), cause);
      }
    }

    // Ticks the recognizer when it asks, so momentum keeps scrolling without new touches.
    void tick_loop() {
      pthread_setname_np("sunshine-enhanced.touch-gestures");
      std::unique_lock lock {events_mutex};
      while (!stopping) {
        const auto deadline = gestures.next_deadline();
        if (!deadline) {
          ticker_wake.wait(lock);
          continue;
        }
        ticker_wake.wait_until(lock, *deadline);
        if (stopping) {
          break;
        }
        // Woken early by a touch: the recognizer may have a new deadline.
        const auto now = std::chrono::steady_clock::now();
        if (now >= *deadline) {
          execute(gestures.tick(now));
        }
      }
    }

    macos_input_t *macos_input;
    CGPoint last_location {};
    bool have_location {};

    bool pen_in_proximity {};
    int pen_pointer {POINTER_PEN};
    bool pen_down[PEN_BUTTON_COUNT] {};
    int pen_click_count {1};
    CGPoint last_pen_down {};
    std::chrono::steady_clock::time_point last_pen_down_time {};

    touch_route_e touch_route {touch_route_e::none};
    bool logged_route {};  ///< The first gesture's route has been logged.
    std::set<std::uint32_t> screen_pointers;  ///< Fingers down on the touchscreen.
    CGDirectDisplayID screen_display {kCGNullDirectDisplay};  ///< The touchscreen's display for this gesture.

    /// Serializes posting and the recognizer between the input thread and the ticker.
    std::mutex events_mutex;
    voidlink::trackpad_t trackpad;
    macos_touch_gesture::recognizer_t gestures {{}, touch_target};  ///< The emulated touch gestures.
    macos_touch_gesture::feedback_t shown_feedback;  ///< What the touch feedback last showed.
    double scroll_remainder_x {};  ///< Movement too small to scroll a whole pixel yet.
    double scroll_remainder_y {};
    bool swipe_fired {};  ///< This system swipe already pressed its shortcut.
    bool mission_control {};  ///< A system swipe opened Mission Control, so the next one closes it.
    std::condition_variable ticker_wake;  ///< Wakes the ticker for a new deadline or to stop.
    bool stopping {};  ///< The client is going away, so the ticker stops.
    std::thread ticker;  ///< Ticks the recognizer; started last, after everything it uses.
  };

  bool can_post_trackpad_events() {
    return CGPreflightPostEventAccess();
  }

  void macos_client_input_t::trackpad_update(bool rotate, voidlink::phase_e phase, float delta) {
    std::lock_guard lock {events_mutex};
    trackpad.update(rotate, phase, delta, trackpad_sender());
  }

  void trackpad_update(client_input_t *input, bool rotate, std::uint8_t phase, float delta) {
    if (auto client = static_cast<macos_client_input_t *>(input)) {
      client->trackpad_update(rotate, static_cast<voidlink::phase_e>(phase), delta);
    }
  }

  void macos_client_input_t::pen_update(const touch_port_t &touch_port, const pen_input_t &pen) {
    // Pen events share the pointer state that touch gestures post from the ticker too.
    std::lock_guard lock {events_mutex};
    // The pen points at things, so the pointer shows.
    touch_cursor::show(false);
    switch (pen.eventType) {
      case LI_TOUCH_EVENT_CANCEL:
      case LI_TOUCH_EVENT_CANCEL_ALL:
      case LI_TOUCH_EVENT_HOVER_LEAVE:
        pen_release();
        return;
      case LI_TOUCH_EVENT_HOVER:
      case LI_TOUCH_EVENT_DOWN:
      case LI_TOUCH_EVENT_UP:
      case LI_TOUCH_EVENT_MOVE:
      case LI_TOUCH_EVENT_BUTTON_ONLY:
        break;
      default:
        return;
    }

    // Pen and touch coordinates are 0..1 across the stream; touch_port gives its size.
    const auto location = clamp_to_display(stream_location(macos_input, touch_port, pen.x * touch_port.width, pen.y * touch_port.height));

    // A tool change (pen to eraser) is a new device coming into range.
    const int pointer = pen.toolType == LI_TOOL_TYPE_ERASER ? POINTER_ERASER : POINTER_PEN;
    if (pen_in_proximity && pointer != pen_pointer) {
      pen_release();
    }
    if (!pen_in_proximity) {
      pen_pointer = pointer;
      pen_in_proximity = true;
      post_proximity(true);
    }

    bool wanted[PEN_BUTTON_COUNT] {};
    switch (pen.eventType) {
      case LI_TOUCH_EVENT_DOWN:
      case LI_TOUCH_EVENT_MOVE:
      case LI_TOUCH_EVENT_BUTTON_ONLY:
        wanted[PEN_TIP] = pen.eventType == LI_TOUCH_EVENT_DOWN || pen_down[PEN_TIP];
        break;
      default:
        break;  // Hover and up leave the tip off the surface.
    }
    wanted[PEN_PRIMARY] = pen.penButtons & LI_PEN_BUTTON_PRIMARY;
    wanted[PEN_SECONDARY] = pen.penButtons & LI_PEN_BUTTON_SECONDARY;
    wanted[PEN_TERTIARY] = pen.penButtons & LI_PEN_BUTTON_TERTIARY;

    // Move first, so a press lands where the pen is.
    int held = -1;
    for (int i = 0; i < PEN_BUTTON_COUNT && held < 0; ++i) {
      if (pen_down[i]) {
        held = i;
      }
    }
    // A move is posted even when the pen holds still, since pressure and tilt can change.
    const bool moved = !have_location || location.x != last_location.x || location.y != last_location.y;
    if (pen.eventType == LI_TOUCH_EVENT_MOVE || (pen.eventType != LI_TOUCH_EVENT_BUTTON_ONLY && moved)) {
      post_mouse_event(held < 0 ? kCGEventMouseMoved : button_event(held, true, true), held < 0 ? kCGMouseButtonLeft : mouse_button(held), location, 1, &pen);
    }

    for (int i = 0; i < PEN_BUTTON_COUNT; ++i) {
      if (wanted[i] == pen_down[i]) {
        continue;
      }
      pen_down[i] = wanted[i];

      int clicks = 1;
      if (i == PEN_TIP && wanted[i]) {
        // Taps close together in time and place are a double or triple click.
        const auto now = std::chrono::steady_clock::now();
        const bool near = std::hypot(location.x - last_pen_down.x, location.y - last_pen_down.y) <= MULTICLICK_DISTANCE;
        pen_click_count = (now - last_pen_down_time < MULTICLICK_DELAY_MS && near) ? pen_click_count + 1 : 1;
        last_pen_down = location;
        last_pen_down_time = now;
      }
      if (i == PEN_TIP) {
        clicks = pen_click_count;
      }
      post_mouse_event(button_event(i, wanted[i], false), mouse_button(i), location, clicks, &pen);
    }
  }

  void macos_client_input_t::touchscreen_end() {
    screen_pointers.clear();
    screen_display = kCGNullDirectDisplay;
    touch_route = touch_route_e::none;
  }

  // Sends a finger to the touchscreen. Returns false when the event belongs to the emulation.
  bool macos_client_input_t::touchscreen_update(const touch_port_t &touch_port, const touch_input_t &touch) {
    // Cancelling all is sent on every session end; it lifts fingers but never starts the helper
    // or makes a device.
    if (touch.eventType == LI_TOUCH_EVENT_CANCEL_ALL) {
      if (touch_route == touch_route_e::touchscreen) {
        macos_touchscreen::lift_owner(this);
        touchscreen_end();
      }
      return false;  // The emulation lifts its own state too.
    }

    if (touch_route == touch_route_e::none) {
      if (!macos_touchscreen::event_may_create(touch.eventType)) {
        return false;
      }
      // A gesture picks its route when its first finger lands, on the display this client's
      // touches belong to: the streamed display, or a Remote Monitor stream's own display.
      const auto display = pointer_display(macos_input, touch_port);
      const bool screen = macos_touchscreen::begin_gesture(this, display);
      if (!logged_route) {
        // Once per client, so it's clear which route touch takes without logging every gesture.
        logged_route = true;
        BOOST_LOG(info) << "Touchscreen: this client's touches on display "sv << display << " go to "sv
                        << (screen ? "the touchscreen"sv : macos_touchscreen::supported() ? "the emulation until the touch helper is ready"sv : "the emulation (direct touch needs macOS 27 and native_pen_touch)"sv);
      }
      if (screen) {
        touch_route = touch_route_e::touchscreen;
        screen_display = display;
      } else {
        touch_route = touch_route_e::emulation;
        return false;
      }
    }
    if (touch_route != touch_route_e::touchscreen) {
      return false;
    }

    bool alive = true;
    switch (touch.eventType) {
      case LI_TOUCH_EVENT_DOWN:
      case LI_TOUCH_EVENT_MOVE: {
        if (touch.eventType == LI_TOUCH_EVENT_MOVE && !screen_pointers.contains(touch.pointerId)) {
          return true;
        }
        const auto location = clamp_to_display(stream_location(macos_input, touch_port, touch.x * touch_port.width, touch.y * touch_port.height));
        screen_pointers.insert(touch.pointerId);
        alive = macos_touchscreen::touch(this, screen_display, touch.pointerId, location.x, location.y);
        break;
      }
      case LI_TOUCH_EVENT_UP:
      case LI_TOUCH_EVENT_CANCEL:
        if (screen_pointers.erase(touch.pointerId) > 0) {
          alive = macos_touchscreen::lift(this, screen_display, touch.pointerId);
        }
        break;
      default:
        return true;  // Hover and button-only events have no touch equivalent.
    }

    // When the last finger lifts, or the touchscreen went away mid-gesture, the next gesture
    // picks its route again.
    if (!alive || screen_pointers.empty()) {
      touchscreen_end();
    }
    return true;
  }

  void macos_client_input_t::touch_update(const touch_port_t &touch_port, const touch_input_t &touch) {
    if (touch.eventType == LI_TOUCH_EVENT_CANCEL_ALL) {
      std::lock_guard lock {events_mutex};
      cancel_trackpad();
    }
    if (touchscreen_update(touch_port, touch)) {
      return;
    }

    const auto now = std::chrono::steady_clock::now();
    std::lock_guard lock {events_mutex};
    std::vector<macos_touch_gesture::action_t> actions;
    switch (touch.eventType) {
      case LI_TOUCH_EVENT_CANCEL:
        BOOST_LOG(info) << "Touch: the client cancelled finger "sv << touch.pointerId << " of "sv << gestures.fingers();
        actions = gestures.cancel(touch.pointerId, now);
        break;
      case LI_TOUCH_EVENT_CANCEL_ALL:
        if (gestures.fingers() > 0) {
          BOOST_LOG(info) << "Touch: the client cancelled all "sv << gestures.fingers() << " fingers"sv;
        }
        actions = gestures.cancel_all(now);
        break;
      case LI_TOUCH_EVENT_DOWN:
      case LI_TOUCH_EVENT_UP:
      case LI_TOUCH_EVENT_MOVE: {
        const auto location = clamp_to_display(stream_location(macos_input, touch_port, touch.x * touch_port.width, touch.y * touch_port.height));
        const macos_touch_gesture::point_t point {location.x, location.y};
        if (touch.eventType == LI_TOUCH_EVENT_DOWN) {
          // Fingers need no pointer, as on an iPad; it shows again when a mouse moves.
          touch_cursor::hide();
          actions = gestures.down(touch.pointerId, point, now);
          if (gestures.fingers() >= 3) {
            BOOST_LOG(info) << "Touch: "sv << gestures.fingers() << " fingers down"sv;
          }
        } else if (touch.eventType == LI_TOUCH_EVENT_MOVE) {
          touch_cursor::hide();
          actions = gestures.move(touch.pointerId, point, now);
        } else {
          actions = gestures.up(touch.pointerId, point, now);
        }
        break;
      }
      default:
        return;  // Hover and button-only events have no touch equivalent.
    }
    execute(actions);
    update_feedback(touch.eventType == LI_TOUCH_EVENT_UP ? macos_touch_feedback::cause_e::lift : macos_touch_feedback::cause_e::touch);
    if (gestures.fingers() == 0) {
      touch_route = touch_route_e::none;
    }
    // The recognizer may keep momentum going now.
    ticker_wake.notify_one();
  }

  /**
   * @brief Allocates a context to store per-client input data.
   * @param input The global input context.
   * @return A unique pointer to a per-client input data context.
   */
  std::unique_ptr<client_input_t> allocate_client_input_context(input_t &input) {
    return std::make_unique<macos_client_input_t>(static_cast<macos_input_t *>(input.get()));
  }

  /**
   * @brief Sends a touch event to the OS.
   * @param input The client-specific input context.
   * @param touch_port The current viewport for translating to screen coordinates.
   * @param touch The touch event.
   */
  void touch_update(client_input_t *input, const touch_port_t &touch_port, const touch_input_t &touch) {
    if (const auto client = static_cast<macos_client_input_t *>(input)) {
      client->touch_update(touch_port, touch);
    }
  }

  /**
   * @brief Sends a pen event to the OS.
   * @param input The client-specific input context.
   * @param touch_port The current viewport for translating to screen coordinates.
   * @param pen The pen event.
   */
  void pen_update(client_input_t *input, const touch_port_t &touch_port, const pen_input_t &pen) {
    if (const auto client = static_cast<macos_client_input_t *>(input)) {
      client->pen_update(touch_port, pen);
    }
  }

  /**
   * @brief Sends a gamepad touch event to the OS.
   * @param input The global input context.
   * @param touch The touch event.
   */
  void gamepad_touch(input_t &input, const gamepad_touch_t &touch) {
    // Unimplemented feature - platform_caps::controller_touch
  }

  /**
   * @brief Sends a gamepad motion event to the OS.
   * @param input The global input context.
   * @param motion The motion event.
   */
  void gamepad_motion(input_t &input, const gamepad_motion_t &motion) {
    // Unimplemented
  }

  /**
   * @brief Sends a gamepad battery event to the OS.
   * @param input The global input context.
   * @param battery The battery event.
   */
  void gamepad_battery(input_t &input, const gamepad_battery_t &battery) {
    // Unimplemented
  }

  /**
   * @brief Hands the real Steam Controller's firmware attributes to the virtual controller.
   * @param input The global input context.
   * @param attributes The attributes.
   */
  void gamepad_attributes(input_t &input, const steam_controller_attributes_t &attributes) {
    // Unimplemented: no virtual gamepad on this platform
  }

  input_t input() {
    input_t result {new macos_input_t()};

    const auto macos_input = static_cast<macos_input_t *>(result.get());

    // Default to main display
    macos_input->display = CGMainDisplayID();

    auto output_name = config::get_active_output_name();
    // If output_name is set, try to find the display with that display id
    if (!output_name.empty()) {
      const int MAX_DISPLAYS = 32;
      uint32_t max_display = MAX_DISPLAYS;
      uint32_t display_count;
      CGDirectDisplayID displays[MAX_DISPLAYS];
      if (CGGetActiveDisplayList(max_display, displays, &display_count) != kCGErrorSuccess) {
        BOOST_LOG(error) << "Unable to get active display list , error: "sv << std::endl;
      } else {
        for (int i = 0; i < display_count; i++) {
          CGDirectDisplayID display_id = displays[i];
          if (display_id == std::atoi(output_name.c_str())) {
            macos_input->display = display_id;
          }
        }
      }
    }

    macos_input->configured_display = macos_input->display;
    macos_input->displayScaling = display_scaling(macos_input->display);

    macos_input->source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    macos_input->keyboard_source = CGEventSourceCreate(kCGEventSourceStatePrivate);
    macos_input->scroll_lines_per_detent = get_scroll_lines_per_detent(macos_input->scrollwheel_scaling);

    macos_input->kb_flags = 0;

    macos_input->mouse_event = CGEventCreate(macos_input->source);
    macos_input->mouse_down[0] = false;
    macos_input->mouse_down[1] = false;
    macos_input->mouse_down[2] = false;

    BOOST_LOG(debug) << "macOS scroll speed: com.apple.scrollwheel.scaling="sv << macos_input->scrollwheel_scaling << ", lines per detent="sv << macos_input->scroll_lines_per_detent << ", pixels per line="sv << CGEventSourceGetPixelsPerLine(macos_input->source);
    BOOST_LOG(debug) << "Display "sv << macos_input->display << ", pixel dimension: " << CGDisplayPixelsWide(macos_input->display) << "x"sv << CGDisplayPixelsHigh(macos_input->display);

    return result;
  }

  void freeInput(void *p) {
    const auto *input = static_cast<macos_input_t *>(p);

    CFRelease(input->source);
    CFRelease(input->keyboard_source);
    CFRelease(input->mouse_event);

    delete input;
  }

  std::vector<supported_gamepad_t> &supported_gamepads(input_t *input) {
    static std::vector gamepads {
      supported_gamepad_t {"", false, "gamepads.macos_not_implemented"}
    };

    return gamepads;
  }

  /**
   * @brief Returns the supported platform capabilities to advertise to the client.
   * @return Capability flags.
   */
  platform_caps::caps_t get_capabilities() {
    platform_caps::caps_t caps = 0;

    // Pen and touch are posted as ordinary input events, so they need only the permission that
    // mouse and keyboard input already do. On macOS 27 fingers go to the touch helper's
    // touchscreen when it's signed and running (touchscreen.h), and otherwise to the emulation,
    // so the capability is the same either way.
    if (config::input.native_pen_touch) {
      caps |= platform_caps::pen_touch;
    }

    return caps;
  }
}  // namespace platf
