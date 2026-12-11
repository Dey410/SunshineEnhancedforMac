#include "src/steam_integration.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <optional>
#include <random>
#include <vector>

namespace fs = std::filesystem;
using namespace platf::steam;

namespace {

  void append_u32(std::vector<std::uint8_t> &data, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
      data.push_back(static_cast<std::uint8_t>(value >> shift));
    }
  }

  void append_u64(std::vector<std::uint8_t> &data, std::uint64_t value) {
    for (unsigned shift = 0; shift < 64; shift += 8) {
      data.push_back(static_cast<std::uint8_t>(value >> shift));
    }
  }

  void append_string(std::vector<std::uint8_t> &data, std::string_view value) {
    data.insert(data.end(), value.begin(), value.end());
    data.push_back(0);
  }

  void append_object(std::vector<std::uint8_t> &data, std::uint32_t key) {
    data.push_back(0x00);
    append_u32(data, key);
  }

  void append_value(std::vector<std::uint8_t> &data, std::uint32_t key, std::string_view value) {
    data.push_back(0x01);
    append_u32(data, key);
    append_string(data, value);
  }

  struct test_launch_entry {
    std::string_view executable;
    std::optional<std::string_view> oslist;
    std::string_view working_dir;
    std::string_view arguments;
  };

  void write_test_appinfo(const fs::path &path, std::uint32_t app_id, std::string_view name, const std::vector<test_launch_entry> &launches, bool include_official_tool = false) {
    std::vector<std::string> keys {
      "appinfo",
      "config",
      "launch",
      "0",
      "executable",
      "arguments",
      "workingdir",
      "type",
      "oslist",
      "common",
      "name",
      "1",
      "extended",
      "compat_tools",
      "proton_fixture",
      "appid",
      "from_oslist",
      "to_oslist",
      "aliases"
    };
    std::vector<std::uint8_t> blob;
    append_object(blob, 0);
    append_object(blob, 9);
    append_value(blob, 10, name);
    append_value(blob, 7, "game");
    blob.push_back(0x08);
    append_object(blob, 1);
    append_object(blob, 2);
    for (std::size_t index = 0; index < launches.size(); ++index) {
      const auto &launch = launches[index];
      append_object(blob, static_cast<std::uint32_t>(keys.size()));
      keys.push_back(std::to_string(index));
      append_value(blob, 4, launch.executable);
      append_value(blob, 5, launch.arguments);
      if (!launch.working_dir.empty()) {
        append_value(blob, 6, launch.working_dir);
      }
      append_value(blob, 7, "default");
      if (launch.oslist) {
        append_object(blob, 1);
        append_value(blob, 8, *launch.oslist);
        blob.push_back(0x08);
      }
      blob.push_back(0x08);
    }
    blob.insert(blob.end(), {0x08, 0x08, 0x08, 0x08});

    std::vector<std::uint8_t> data;
    append_u32(data, 0x07564429);
    append_u32(data, 1);
    append_u64(data, 0);  // Patched after the entry is assembled.
    append_u32(data, app_id);
    append_u32(data, static_cast<std::uint32_t>(60 + blob.size()));
    data.resize(data.size() + 60, 0);
    data.insert(data.end(), blob.begin(), blob.end());
    if (include_official_tool) {
      std::vector<std::uint8_t> manifest;
      append_object(manifest, 0);
      append_object(manifest, 12);
      append_object(manifest, 13);
      append_object(manifest, 14);
      append_value(manifest, 15, "199");
      append_value(manifest, 16, "windows");
      append_value(manifest, 17, "linux");
      append_value(manifest, 18, "proton-fixture-alias");
      manifest.insert(manifest.end(), {0x08, 0x08, 0x08, 0x08, 0x08});
      append_u32(data, 891390);
      append_u32(data, static_cast<std::uint32_t>(60 + manifest.size()));
      data.resize(data.size() + 60, 0);
      data.insert(data.end(), manifest.begin(), manifest.end());
    }
    append_u32(data, 0);  // App-entry sentinel.
    const auto table_offset = data.size();
    for (unsigned shift = 0; shift < 64; shift += 8) {
      data[8 + shift / 8] = static_cast<std::uint8_t>(table_offset >> shift);
    }
    append_u32(data, static_cast<std::uint32_t>(keys.size()));
    for (const auto &key : keys) {
      append_string(data, key);
    }

    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
  }

  void write_test_appinfo(const fs::path &path, std::uint32_t app_id, std::string_view name = "Example", bool include_linux = false, bool include_windows = true, bool include_official_tool = false) {
    std::vector<test_launch_entry> launches;
    if (include_windows) {
      launches.push_back({"Game.exe", "windows", "bin", "-from-appinfo"});
    }
    if (include_linux) {
      launches.push_back({"Game.sh", "linux", {}, "-native-from-appinfo"});
    }
    write_test_appinfo(path, app_id, name, launches, include_official_tool);
  }

  class synthetic_steam_install final {
  public:
    synthetic_steam_install() {
      const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count() ^ static_cast<long long>(std::random_device {}());
      root = fs::temp_directory_path() / ("vibeshine-steam-launch-os-test-" + std::to_string(nonce));
      install = root / "steamapps/common/DualGame";
      fs::create_directories(install);
      fs::create_directories(root / "appcache");
      std::ofstream(root / "steamapps/appmanifest_42.acf")
        << R"VDF("AppState" { "appid" "42" "name" "Dual Game" "installdir" "DualGame" })VDF";
    }

    ~synthetic_steam_install() {
      std::error_code ec;
      fs::remove_all(root, ec);
    }

    void appinfo(const std::vector<test_launch_entry> &launches) const {
      write_test_appinfo(root / "appcache/appinfo.vdf", 42, "Dual Game", launches);
    }

    fs::path root;
    fs::path install;
  };
}  // namespace

TEST(SteamDiscovery, CatalogIncludesPlayedUninstalledGamesWithNames) {
  const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count() ^ static_cast<long long>(std::random_device {}());
  const auto base = fs::temp_directory_path() / ("sunshine-enhanced-steam-catalog-test-" + std::to_string(nonce));
  std::error_code ec;
  fs::create_directories(base / "steamapps", ec);
  fs::create_directories(base / "appcache", ec);
  fs::create_directories(base / "userdata/123/config", ec);
  {
    std::ofstream out(base / "steamapps/libraryfolders.vdf");
    out << R"VDF("libraryfolders" { "0" { "path" ")VDF" << base.string() << R"VDF(" } })VDF";
  }
  {
    std::ofstream out(base / "userdata/123/config/localconfig.vdf");
    out << R"VDF("UserLocalConfigStore" { "Software" { "Valve" { "Steam" { "apps" {
      "4242" { "LastPlayed" "1700000000" "Playtime" "321" }
    } } } } })VDF";
  }
  write_test_appinfo(base / "appcache/appinfo.vdf", 4242, "History Game");

  const auto games = discover_catalog({base});
  ASSERT_EQ(games.size(), 1U);
  EXPECT_EQ(games[0].app_id, 4242U);
  EXPECT_EQ(games[0].name, "History Game");
  EXPECT_FALSE(games[0].installed);
  EXPECT_EQ(games[0].last_played, 1700000000U);
  EXPECT_EQ(games[0].playtime_minutes, 321U);
  fs::remove_all(base, ec);
}

TEST(SteamVdf, ParsesNestedEscapesAndComments) {
  const auto doc = parse_vdf(R"VDF(
    // comment
    "AppState" { "appid" "123" "name" "A \"Game\"" "apps" { "123" "1" } }
  )VDF");
  ASSERT_NE(doc.find("AppState"), nullptr);
  EXPECT_EQ(doc.find("AppState")->find("appid")->value, "123");
  EXPECT_EQ(doc.find("AppState")->find("name")->value, "A \"Game\"");
}

TEST(SteamVdf, IgnoresStrayRootBracesWithoutStalling) {
  const auto doc = parse_vdf(R"VDF("root" { "value" "ok" } })VDF");
  ASSERT_NE(doc.find("root"), nullptr);
  EXPECT_EQ(doc.find("root")->find("value")->value, "ok");
}

TEST(SteamDiscovery, ReadsManifestsAndLibraryFolders) {
  const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count() ^ static_cast<long long>(std::random_device {}());
  const auto base = fs::temp_directory_path() / ("sunshine-enhanced-steam-test-" + std::to_string(nonce));
  std::error_code ec;
  fs::remove_all(base, ec);
  fs::create_directories(base / "steamapps", ec);
  fs::create_directories(base / "library" / "steamapps" / "common" / "Example", ec);
  {
    std::ofstream out(base / "steamapps/libraryfolders.vdf");
    out << R"VDF("libraryfolders" { "0" { "path" ")VDF" << (base / "library").generic_string() << R"VDF(" } })VDF";
  }
  {
    std::ofstream out(base / "library/steamapps/appmanifest_42.acf");
    out << R"VDF("AppState" { "appid" "42" "name" "Example" "installdir" "Example" "StateFlags" "4" })VDF";
  }
  const auto games = discover({base});
  ASSERT_EQ(games.size(), 1U);
  EXPECT_EQ(games[0].stable_id, "steam:42");
  EXPECT_EQ(games[0].name, "Example");
  EXPECT_EQ(games[0].install_dir.filename(), "Example");
  fs::remove_all(base, ec);
}

TEST(SteamDiscovery, FindsModernCentralPortraitForExternalLibrary) {
  const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count() ^ static_cast<long long>(std::random_device {}());
  const auto base = fs::temp_directory_path() / ("sunshine-enhanced-steam-art-test-" + std::to_string(nonce));
  const auto library = base / "external";
  std::error_code ec;
  fs::create_directories(base / "steamapps", ec);
  fs::create_directories(library / "steamapps" / "common" / "CoverGame", ec);
  fs::create_directories(base / "appcache/librarycache/42", ec);
  fs::create_directories(base / "userdata/123/config/grid", ec);
  {
    std::ofstream out(base / "steamapps/libraryfolders.vdf");
    out << R"VDF("libraryfolders" { "0" { "path" ")VDF" << library.generic_string() << R"VDF(" } })VDF";
  }
  {
    std::ofstream out(library / "steamapps/appmanifest_42.acf");
    out << R"VDF("AppState" { "appid" "42" "name" "Cover Game" "type" "game" "installdir" "CoverGame" })VDF";
  }
  std::ofstream(base / "appcache/librarycache/42/library_600x900.jpg") << "jpg";
  std::ofstream(base / "appcache/librarycache/42_library_600x900_2x.jpg") << "2x";
  std::ofstream(base / "appcache/librarycache/42/header.jpg") << "jpg";
  std::ofstream(base / "userdata/123/config/grid/42p.png") << "png";

  const auto games = discover({base});
  ASSERT_EQ(games.size(), 1U);
  EXPECT_EQ(games[0].portrait_path.filename(), "42_library_600x900_2x.jpg");
  EXPECT_EQ(games[0].artwork_path, games[0].portrait_path);
  EXPECT_EQ(games[0].artwork_format, "jpg");
  EXPECT_EQ(games[0].header_path.filename(), "header.jpg");
  fs::remove_all(base, ec);
}

TEST(SteamDiscovery, FindsContentHashedLibraryCapsule) {
  const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count() ^ static_cast<long long>(std::random_device {}());
  const auto base = fs::temp_directory_path() / ("sunshine-enhanced-steam-hashed-art-test-" + std::to_string(nonce));
  std::error_code ec;
  fs::create_directories(base / "steamapps/common/HashedCoverGame", ec);
  fs::create_directories(base / "appcache/librarycache/84/capsule-hash", ec);
  fs::create_directories(base / "appcache/librarycache/84/header-hash", ec);
  {
    std::ofstream out(base / "steamapps/appmanifest_84.acf");
    out << R"VDF("AppState" { "appid" "84" "name" "Hashed Cover Game" "type" "game" "installdir" "HashedCoverGame" })VDF";
  }
  std::ofstream(base / "appcache/librarycache/84/capsule-hash/library_capsule.jpg") << "capsule";
  std::ofstream(base / "appcache/librarycache/84/header-hash/library_header.jpg") << "header";

  const auto games = discover({base});
  ASSERT_EQ(games.size(), 1U);
  EXPECT_EQ(games[0].portrait_path.filename(), "library_capsule.jpg");
  EXPECT_EQ(games[0].artwork_path, games[0].portrait_path);
  EXPECT_EQ(games[0].artwork_format, "jpg");
  EXPECT_EQ(games[0].header_path.filename(), "library_header.jpg");
  fs::remove_all(base, ec);
}

TEST(SteamDiscovery, FindsContentHashedLibrary600x900) {
  const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count() ^ static_cast<long long>(std::random_device {}());
  const auto base = fs::temp_directory_path() / ("sunshine-enhanced-steam-hashed-600x900-test-" + std::to_string(nonce));
  std::error_code ec;
  fs::create_directories(base / "steamapps/common/NewCoverGame", ec);
  fs::create_directories(base / "appcache/librarycache/85/portrait-hash", ec);
  fs::create_directories(base / "appcache/librarycache/85/header-hash", ec);
  {
    std::ofstream out(base / "steamapps/appmanifest_85.acf");
    out << R"VDF("AppState" { "appid" "85" "name" "New Cover Game" "type" "game" "installdir" "NewCoverGame" })VDF";
  }
  std::ofstream(base / "appcache/librarycache/85/portrait-hash/library_600x900.jpg") << "portrait";
  std::ofstream(base / "appcache/librarycache/85/header-hash/library_header.jpg") << "header";

  const auto games = discover({base});
  ASSERT_EQ(games.size(), 1U);
  EXPECT_EQ(games[0].portrait_path.filename(), "library_600x900.jpg");
  EXPECT_EQ(games[0].artwork_path, games[0].portrait_path);
  fs::remove_all(base, ec);
}

TEST(SteamDiscovery, IgnoresManifestWithoutInstalledDirectory) {
  const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count() ^ static_cast<long long>(std::random_device {}());
  const auto base = fs::temp_directory_path() / ("sunshine-enhanced-steam-stale-test-" + std::to_string(nonce));
  std::error_code ec;
  fs::create_directories(base / "steamapps", ec);
  {
    std::ofstream out(base / "steamapps/appmanifest_84.acf");
    out << R"VDF("AppState" { "appid" "84" "name" "Removed Game" "installdir" "Missing" "StateFlags" "4" })VDF";
  }
  EXPECT_TRUE(discover({base}).empty());
  fs::remove_all(base, ec);
}

TEST(SteamLaunch, RejectsZeroAndBuildsValidatedUri) {
  EXPECT_TRUE(launch_uri(480).ends_with("steam://rungameid/480"));
  EXPECT_TRUE(launch_uri(0).empty());
  EXPECT_TRUE(launch_command(0).empty());
  EXPECT_EQ(launch_command(480), "open steam://rungameid/480");
  EXPECT_FALSE(launch(0));
}

TEST(SteamLaunch, StreamOwnedEnvironmentFeaturesRequireDirectLaunch) {
  EXPECT_TRUE(requires_direct_environment_launch(true, false, false));
  EXPECT_TRUE(requires_direct_environment_launch(false, true, false));
  EXPECT_TRUE(requires_direct_environment_launch(false, false, true));
  EXPECT_TRUE(requires_direct_environment_launch(true, true, true));
  EXPECT_FALSE(requires_direct_environment_launch(false, false, false));
}

TEST(SteamLaunch, GamingModeReplacesCachedDesktopProtonCommand) {
  const std::string cached = "/bin/sh -c 'old-release/sunshine-enhanced-mangohud --appid 1145350 -- proton waitforexitandrun Hades2.exe'";
  EXPECT_EQ(runtime_launch_command("1145350", cached, true), launch_command(1145350));
  EXPECT_EQ(runtime_launch_command("1145350", cached, false), cached);
  EXPECT_EQ(runtime_launch_command("", "custom-game", true), "custom-game");
  for (const auto invalid : {"0", "-1", "1145350; touch /tmp/unwanted", "4294967296"}) {
    EXPECT_TRUE(runtime_launch_command(invalid, cached, true).empty());
  }
}

TEST(SteamDiscovery, ReadsLastPlayedFromLocalUserData) {
  const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto base = fs::temp_directory_path() / ("vibeshine-steam-recent-test-" + std::to_string(nonce));
  fs::create_directories(base / "steamapps/common/Game");
  fs::create_directories(base / "userdata/123/config");
  { std::ofstream out(base / "steamapps/appmanifest_42.acf");
    out << R"("AppState" { "appid" "42" "name" "Game" "installdir" "Game" "LastUpdated" "999" })"; }
  { std::ofstream out(base / "userdata/123/config/localconfig.vdf");
    out << R"("UserLocalConfigStore" { "Software" { "Valve" { "Steam" { "apps" { "42" { "LastPlayed" "123456" } } } } } })"; }
  const auto games = platf::steam::discover_catalog({base});
  ASSERT_EQ(games.size(), 1);
  EXPECT_EQ(games[0].last_played, 123456);
  EXPECT_EQ(games[0].last_updated, 999);
  fs::remove_all(base);
}
