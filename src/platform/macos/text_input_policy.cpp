/**
 * @file src/platform/macos/text_input_policy.cpp
 * @brief Definitions for the framework-free parts of typing a client's text.
 */
// standard includes
#include <algorithm>

// local includes
#include "text_input_policy.h"

namespace platf::macos_text_input {
  namespace {
    bool is_high_surrogate(const char16_t unit) {
      return unit >= 0xD800 && unit <= 0xDBFF;
    }
  }  // namespace

  std::vector<std::u16string> event_pieces(const std::u16string_view text, const std::size_t max_units) {
    const auto limit = std::max<std::size_t>(max_units, 2);
    std::vector<std::u16string> pieces;
    std::size_t start = 0;
    while (start < text.size()) {
      auto end = std::min(start + limit, text.size());
      // Leave a surrogate pair's first half for the next piece, with its second half.
      if (end < text.size() && is_high_surrogate(text[end - 1])) {
        --end;
      }
      pieces.emplace_back(text.substr(start, end - start));
      start = end;
    }
    return pieces;
  }
}  // namespace platf::macos_text_input
