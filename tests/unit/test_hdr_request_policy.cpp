#include "../tests_common.h"

#include "src/hdr_request_policy.h"

namespace policy = rtsp_stream::hdr_request_policy;

TEST(AppSdrPreference, UnsetApplicationInheritsEachDevicePreference) {
  EXPECT_FALSE(policy::resolve_prefer_10bit_sdr(false, std::nullopt));
  EXPECT_TRUE(policy::resolve_prefer_10bit_sdr(true, std::nullopt));
}

TEST(AppSdrPreference, ApplicationCanChooseSdrOrHdrRegardlessOfDeviceDefault) {
  for (const bool client_preference : {false, true}) {
    EXPECT_TRUE(policy::resolve_prefer_10bit_sdr(client_preference, true));
    EXPECT_FALSE(policy::resolve_prefer_10bit_sdr(client_preference, false));
  }
}
