/**
 * @file tests/unit/platform/macos/test_text_input_policy.cpp
 * @brief Tests for splitting a client's text into keyboard events.
 */
// test includes
#include "../../../tests_common.h"

// standard includes
#include <string>
#include <vector>

// local includes
#include <src/platform/macos/text_input_policy.h>

using namespace platf::macos_text_input;

namespace {
  const std::u16string grinning = u"\U0001F600";  // One character, two UTF-16 units.

  std::u16string joined(const std::vector<std::u16string> &pieces) {
    std::u16string text;
    for (const auto &piece : pieces) {
      text += piece;
    }
    return text;
  }
}  // namespace

TEST(MacosTextInput, EmptyTextNeedsNoEvents) {
  EXPECT_TRUE(event_pieces(u"").empty());
}

TEST(MacosTextInput, ShortTextFitsInOneEvent) {
  EXPECT_EQ(event_pieces(u"你好，世界"), (std::vector<std::u16string> {u"你好，世界"}));
}

TEST(MacosTextInput, TextExactlyAtTheLimitFitsInOneEvent) {
  const std::u16string text(max_event_units, u'字');
  EXPECT_EQ(event_pieces(text), (std::vector<std::u16string> {text}));
}

TEST(MacosTextInput, LongTextSplitsAtTheLimit) {
  const std::u16string text(45, u'字');
  const auto pieces = event_pieces(text);
  ASSERT_EQ(pieces.size(), 3u);
  EXPECT_EQ(pieces[0].size(), 20u);
  EXPECT_EQ(pieces[1].size(), 20u);
  EXPECT_EQ(pieces[2].size(), 5u);
  EXPECT_EQ(joined(pieces), text);
}

TEST(MacosTextInput, SurrogatePairAcrossTheLimitMovesToTheNextEvent) {
  const std::u16string text = std::u16string(19, u'a') + grinning + u"b";
  EXPECT_EQ(event_pieces(text), (std::vector<std::u16string> {std::u16string(19, u'a'), grinning + u"b"}));
}

TEST(MacosTextInput, SurrogatePairEndingAtTheLimitStaysInTheEvent) {
  const std::u16string text = std::u16string(18, u'a') + grinning + u"b";
  EXPECT_EQ(event_pieces(text), (std::vector<std::u16string> {std::u16string(18, u'a') + grinning, u"b"}));
}

TEST(MacosTextInput, EmojiOnlyTextSplitsBetweenCharacters) {
  std::u16string text;
  for (int i = 0; i < 15; ++i) {
    text += grinning;
  }
  const auto pieces = event_pieces(text);
  ASSERT_EQ(pieces.size(), 2u);
  EXPECT_EQ(pieces[0].size(), 20u);
  EXPECT_EQ(pieces[1].size(), 10u);
  EXPECT_EQ(joined(pieces), text);
}

TEST(MacosTextInput, TextEndingInAHighSurrogateKeepsIt) {
  // Only a pair that runs past the piece moves; a lone first half at the very end stays.
  const std::u16string text = u"ab" + grinning.substr(0, 1);
  EXPECT_EQ(event_pieces(text), (std::vector<std::u16string> {text}));
}

TEST(MacosTextInput, LimitBelowAPairStillKeepsPairsWhole) {
  const auto text = grinning + grinning;
  EXPECT_EQ(event_pieces(text, 0), (std::vector<std::u16string> {grinning, grinning}));
  EXPECT_EQ(event_pieces(text, 1), (std::vector<std::u16string> {grinning, grinning}));
}

TEST(MacosTextInput, PairAfterOneUnitAtTheSmallestLimitMovesWhole) {
  const std::u16string text = u"a" + grinning;
  EXPECT_EQ(event_pieces(text, 2), (std::vector<std::u16string> {u"a", grinning}));
}
