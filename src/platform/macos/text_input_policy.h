/**
 * @file src/platform/macos/text_input_policy.h
 * @brief Framework-free parts of typing a client's text on the Mac.
 * @details Clients send text that has no key of its own, such as Chinese from an iPad's on-screen
 *          keyboard, as UTF-8. The host types it with keyboard events that carry the text.
 */
#pragma once

// standard includes
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace platf::macos_text_input {
  /**
   * @brief UTF-16 code units one keyboard event carries.
   * @details `CGEventKeyboardSetUnicodeString` keeps no more than this, so longer text is split.
   */
  constexpr std::size_t max_event_units = 20;

  /**
   * @brief Splits text into pieces short enough for one keyboard event each.
   * @details A surrogate pair stays in one piece, so no piece ends with half a character.
   * @param text The text, in UTF-16.
   * @param max_units Code units per piece. Anything below 2 counts as 2, the size of a surrogate pair.
   * @return The pieces in order, which join back into `text`. None for empty text.
   */
  std::vector<std::u16string> event_pieces(std::u16string_view text, std::size_t max_units = max_event_units);
}  // namespace platf::macos_text_input
