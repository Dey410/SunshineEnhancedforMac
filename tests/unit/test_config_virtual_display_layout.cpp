/**
 * @file tests/unit/test_config_virtual_display_layout.cpp
 * @brief Tests for reading a virtual display layout's name.
 */
// test includes
#include "../tests_common.h"

// local includes
#include "src/config_virtual_display_layout.h"

using layout_e = config::video_t::virtual_display_layout_e;

TEST(ConfigVirtualDisplayLayout, ReadsEveryLayoutIgnoringCase) {
  EXPECT_EQ(config::parse_virtual_display_layout("exclusive"), layout_e::exclusive);
  EXPECT_EQ(config::parse_virtual_display_layout("Extended"), layout_e::extended);
  EXPECT_EQ(config::parse_virtual_display_layout("EXTENDED_PRIMARY"), layout_e::extended_primary);
  EXPECT_EQ(config::parse_virtual_display_layout("extended_isolated"), layout_e::extended_isolated);
  EXPECT_EQ(config::parse_virtual_display_layout("extended_primary_isolated"), layout_e::extended_primary_isolated);
}

TEST(ConfigVirtualDisplayLayout, AutomaticIsMacOSsOwn) {
#ifdef __APPLE__
  EXPECT_EQ(config::parse_virtual_display_layout("Automatic"), layout_e::automatic);
#else
  EXPECT_EQ(config::parse_virtual_display_layout("Automatic"), layout_e::exclusive);
#endif
}

TEST(ConfigVirtualDisplayLayout, AnUnknownNameIsNoLayout) {
  EXPECT_FALSE(config::parse_virtual_display_layout(""));
  EXPECT_FALSE(config::parse_virtual_display_layout("future-layout"));
  EXPECT_FALSE(config::parse_virtual_display_layout(" extended"));
}
