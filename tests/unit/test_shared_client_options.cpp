/**
 * @file tests/unit/test_shared_client_options.cpp
 * @brief Test which options paired devices share, and which stay their own.
 */

#include "../tests_common.h"

#include <src/paired_state_policy.h>
#include <src/shared_client_options.h>

namespace shared_options = nvhttp::shared_options;
using crypto::PERM;

namespace {
  constexpr PERM operator|(PERM a, PERM b) {
    return static_cast<PERM>(static_cast<std::uint32_t>(a) | static_cast<std::uint32_t>(b));
  }

  crypto::named_cert_t device(const std::string &name, PERM perm) {
    crypto::named_cert_t device {};
    device.name = name;
    device.uuid = name + "-uuid";
    device.perm = perm;
    return device;
  }
}  // namespace

TEST(SharedClientOptions, CopiesOptionsAndLeavesTheRest) {
  auto from = device("desk", PERM::_all);
  from.display_mode = "2560x1440x60";
  from.virtual_display_layout_override = "extended";
  from.prefer_10bit_sdr = true;
  from.allow_sleep = true;
  from.config_overrides = {{"dd_virtual_display_scale", "150"}, {"hevc_mode", "2"}};
  from.do_cmds = {{"open -a Music", false}};

  auto to = device("guest", PERM::_default);
  to.enabled = false;
  to.config_overrides = {{"av1_mode", "1"}};
  EXPECT_TRUE(shared_options::copy(from, to));
  EXPECT_EQ(to.display_mode, "2560x1440x60");
  EXPECT_EQ(to.virtual_display_layout_override, "extended");
  EXPECT_TRUE(to.prefer_10bit_sdr && to.allow_sleep);

  EXPECT_EQ(to.name, "guest");
  EXPECT_FALSE(to.enabled);
  EXPECT_TRUE(to.do_cmds.empty());
  EXPECT_EQ(to.config_overrides, (std::unordered_map<std::string, std::string> {{"av1_mode", "1"}, {"dd_virtual_display_scale", "150"}}));

  // The same again changes nothing, and a device back on the default scale takes the others along.
  EXPECT_FALSE(shared_options::copy(from, to));
  from.config_overrides.erase("dd_virtual_display_scale");
  EXPECT_TRUE(shared_options::copy(from, to));
  EXPECT_EQ(to.config_overrides, (std::unordered_map<std::string, std::string> {{"av1_mode", "1"}}));
}

TEST(SharedClientOptions, OnlySharesPermissionsShownAsOptions) {
  auto to = device("guest", PERM::_default);
  EXPECT_TRUE(shared_options::copy(device("desk", PERM::_all), to));
  // It may control this Mac now, but not move files or run server commands.
  EXPECT_EQ(to.perm, PERM::_default | PERM::input_touch | PERM::input_pen | PERM::input_mouse | PERM::input_kbd |
                       PERM::clipboard_set | PERM::clipboard_read | PERM::launch);

  auto full = device("desk", PERM::_all);
  EXPECT_TRUE(shared_options::copy(device("guest", PERM::_default), full));
  EXPECT_EQ(full.perm, PERM::_default | PERM::input_controller | PERM::file_upload | PERM::file_dwnload | PERM::server_cmd);
}

TEST(SharedClientOptions, RevokedDevicesNeitherGainNorGivePermissions) {
  const auto revoked = device("old", PERM::_no);
  auto to = revoked;
  shared_options::copy(device("desk", PERM::_all), to);
  EXPECT_EQ(to.perm, PERM::_no);

  auto other = device("desk", PERM::_all);
  shared_options::copy(revoked, other);
  EXPECT_EQ(other.perm, PERM::_all);

  const auto first = std::make_shared<crypto::named_cert_t>(revoked);
  const auto second = std::make_shared<crypto::named_cert_t>(other);
  EXPECT_EQ(shared_options::source({first, second}), second);
  EXPECT_EQ(shared_options::source({first}), nullptr);
  EXPECT_EQ(shared_options::source({}), nullptr);
}

TEST(SharedClientOptions, SavedStateKeepsTheSwitch) {
  const auto normalize = [](nlohmann::json value) -> nlohmann::json {
    nlohmann::json state = {{"root", {{"uniqueid", "4D7BB2DD-5704-A405-B41C-891A022932E1"}}}};
    if (!value.is_null()) state["root"]["shared_client_options"] = std::move(value);
    if (!nvhttp::state_policy::normalize_snapshot(state)) return "refused";
    return state["root"].value("shared_client_options", nlohmann::json {});
  };
  EXPECT_EQ(normalize(nullptr), nullptr);
  EXPECT_EQ(normalize(true), true);
  EXPECT_EQ(normalize(false), false);
  // A property-tree copy of the state writes every value as text.
  EXPECT_EQ(normalize("true"), true);
  EXPECT_EQ(normalize("false"), false);
  EXPECT_EQ(normalize("maybe"), "refused");
}
