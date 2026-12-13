/**
 * @file tests/unit/test_foundation_display_request.cpp
 * @brief Tests for reading the display a Foundation Sunshine client (VoidLink) asks for.
 */
// test includes
#include "../tests_common.h"

// local includes
#include "src/foundation_display_request.h"

using foundation_display::target_e;
using layout_e = config::video_t::virtual_display_layout_e;

TEST(FoundationDisplayRequest, NothingAskedLeavesEverythingToTheHost) {
  const auto request = foundation_display::parse("", "", "");
  EXPECT_EQ(request.target, target_e::inherit);
  EXPECT_TRUE(request.physical_display.empty());
  EXPECT_FALSE(request.layout);
  EXPECT_FALSE(request.invalid_display);
  EXPECT_FALSE(foundation_display::wants_virtual_display(request));
}

TEST(FoundationDisplayRequest, VoidLinksAutoIsNoRequest) {
  // VoidLink sends this to every host while its strategy and target are Auto.
  const auto request = foundation_display::parse("", "", "-1");
  EXPECT_EQ(request.target, target_e::inherit);
  EXPECT_FALSE(request.layout);
}

TEST(FoundationDisplayRequest, UseVddAsksForTheVirtualDisplay) {
  const auto request = foundation_display::parse("1", "", "");
  EXPECT_EQ(request.target, target_e::virtual_display);
  EXPECT_EQ(foundation_display::wants_virtual_display(request), true);
}

TEST(FoundationDisplayRequest, UseVddWinsOverADisplayName) {
  const auto request = foundation_display::parse("1", "69733382", "");
  EXPECT_EQ(request.target, target_e::virtual_display);
  EXPECT_TRUE(request.physical_display.empty());
}

TEST(FoundationDisplayRequest, ADisplayIdAsksForThatPhysicalDisplay) {
  const auto request = foundation_display::parse("0", "69733382", "");
  EXPECT_EQ(request.target, target_e::physical);
  EXPECT_EQ(request.physical_display, "69733382");
  EXPECT_EQ(foundation_display::wants_virtual_display(request), false);
}

TEST(FoundationDisplayRequest, UseVddZeroAloneIsNoRequest) {
  // Foundation reads a missing useVdd as 0, so 0 can't mean "physical" by itself.
  EXPECT_EQ(foundation_display::parse("0", "", "").target, target_e::inherit);
}

TEST(FoundationDisplayRequest, ANameThisHostDoesntGiveOutIsIgnored) {
  for (const auto *name : {"\\\\.\\DISPLAY1", "ZakoHDR", "0", "-1", "4294967296", "12 34", " 1"}) {
    const auto request = foundation_display::parse("0", name, "");
    EXPECT_EQ(request.target, target_e::inherit) << name;
    EXPECT_TRUE(request.invalid_display) << name;
  }
}

TEST(FoundationDisplayRequest, TheLargestDisplayIdIsAccepted) {
  EXPECT_TRUE(foundation_display::is_display_id("4294967295"));
  EXPECT_TRUE(foundation_display::is_display_id("1"));
}

TEST(FoundationDisplayRequest, StrategiesBecomeVirtualDisplayLayouts) {
  EXPECT_EQ(foundation_display::parse("", "", "2").layout, layout_e::extended_primary);
  EXPECT_EQ(foundation_display::parse("", "", "3").layout, layout_e::exclusive);
  EXPECT_EQ(foundation_display::parse("", "", "4").layout, layout_e::extended);
}

TEST(FoundationDisplayRequest, OtherStrategiesLeaveTheLayoutToTheHost) {
  for (const auto *mode : {"0", "1", "5", "02", "primary", " 3"}) {
    EXPECT_FALSE(foundation_display::parse("", "", mode).layout) << mode;
  }
}

TEST(FoundationDisplayRequest, TheMarkerEndsWhatVoidLinkReads) {
  const std::string version = std::string {"SunshineEnhanced 1.0.0."} + std::string {foundation_display::compatibility_marker};
  EXPECT_TRUE(version.ends_with("杂鱼"));
}
