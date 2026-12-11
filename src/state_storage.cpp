#include "state_storage.h"
#include "state_storage_policy.h"
#include "state_storage_migration.h"

#include "config.h"
#include "crypto.h"
#include "paired_state_policy.h"
#include "file_handler.h"
#include "logging.h"
#include "utility.h"

#include <algorithm>
#include <atomic>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>
#include <string>
#include <string_view>

using namespace std::literals;

namespace statefile {
  namespace {
    namespace fs = std::filesystem;
    namespace pt = boost::property_tree;

    std::once_flag migration_once;
    // Protected by state_mutex. Recovery may retry, while legacy metadata
    // migration remains a startup-only operation.
    bool auxiliary_startup_recovery_pending = false;

    using policy_load_result_e = policy::load_result_e;

    void write_json_atomic_direct(const std::string &path, const nlohmann::json &tree);

    fs::path corrupt_snapshot_path(const fs::path &path) {
      static std::atomic<unsigned> sequence {0};
      const auto stamp = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::system_clock::now().time_since_epoch()
      )
                           .count();
      fs::path quarantine = path;
      // Include a process-unique counter so two corrupt-detections in the same
      // wall-clock second cannot overwrite each other's forensic copy.
      quarantine += ".corrupt-" + std::to_string(stamp) + "-" + std::to_string(sequence.fetch_add(1));
      return quarantine;
    }

    /** Best-effort rename for generic state while the caller holds state_mutex(). */
    void quarantine_corrupt_state(const fs::path &path) {
      std::error_code ec;
      const auto quarantine = corrupt_snapshot_path(path);
      fs::rename(path, quarantine, ec);
      if (ec) {
        // The subsequent atomic write replaces the file in place anyway, so this is non-fatal.
        BOOST_LOG(warning) << "statefile: could not quarantine corrupt file "sv << path.string()
                           << " (will overwrite in place): "sv << ec.message();
      } else {
        BOOST_LOG(warning) << "statefile: quarantined corrupt state file to "sv << quarantine.string();
      }
    }

    pt::ptree &ensure_root(pt::ptree &tree) {
      auto it = tree.find("root");
      if (it == tree.not_found()) {
        auto inserted = tree.insert(tree.end(), std::make_pair(std::string("root"), pt::ptree {}));
        return inserted->second;
      }
      return it->second;
    }

    policy::read_result_t read_state_file(const std::string &path_string) {
      const fs::path path(path_string);
      if (path.empty()) {
        BOOST_LOG(error) << "statefile: refusing to update empty state path";
        return {policy::read_status_e::failed, {}};
      }

      std::error_code ec;
      if (!fs::exists(path, ec)) {
        if (ec) {
          BOOST_LOG(error) << "statefile: unable to inspect "sv << path.string() << ": "sv << ec.message();
          return {policy::read_status_e::failed, {}};
        }
        return {policy::read_status_e::missing, {}};
      }
      if (!fs::is_regular_file(path, ec) || ec) {
        BOOST_LOG(error) << "statefile: refusing to update non-file state path "sv << path.string();
        return {policy::read_status_e::failed, {}};
      }

      std::ifstream in(path, std::ios::binary);
      if (!in.is_open()) {
        BOOST_LOG(error) << "statefile: refusing to update "sv << path.string() << " - could not open it for reading"sv;
        return {policy::read_status_e::failed, {}};
      }
      in.seekg(0, std::ios::end);
      const std::streamoff size = in.tellg();
      if (size < 0) {
        BOOST_LOG(error) << "statefile: refusing to update "sv << path.string() << " - could not determine file size"sv;
        return {policy::read_status_e::failed, {}};
      }

      std::string contents;
      if (size > 0) {
        in.seekg(0, std::ios::beg);
        contents.resize(static_cast<size_t>(size));
        in.read(contents.data(), size);
        if (in.bad() || in.gcount() != size) {
          BOOST_LOG(error) << "statefile: refusing to update "sv << path.string() << " - read error or short read"sv;
          return {policy::read_status_e::failed, {}};
        }
      }
      return {policy::read_status_e::loaded, std::move(contents)};
    }

    bool is_primary_state_path(const std::string &path) {
      return !path.empty() && (path == sunshine_state_path() ||
        (path == vibeshine_state_path() && share_state_file()));
    }

    std::optional<std::string> primary_certificate_identity(const std::string &pem) {
      auto parsed = crypto::x509(pem);
      if (!parsed) return std::nullopt;
      return crypto::pem(parsed);
    }

    bool valid_primary_snapshot(const pt::ptree &tree, bool allow_bootstrap) {
      auto normalized = tree;
      return policy::normalize_legacy_pairing_state(normalized, primary_certificate_identity) &&
             nvhttp::state_policy::valid_primary_tree(normalized, allow_bootstrap);
    }

    std::string primary_snapshot_diagnostic(const pt::ptree &tree) {
      auto normalized = tree;
      std::string reason;
      (void) policy::normalize_legacy_pairing_state(normalized, primary_certificate_identity, &reason);
      return reason;
    }

    bool is_auxiliary_state(const std::string &path) {
      return !path.empty() && path == vibeshine_state_path() && !share_state_file();
    }

    bool is_unlinked_snapshot_or_missing(const fs::path &path) {
      std::error_code ec;
      const auto status = fs::symlink_status(path, ec);
      if (status.type() == fs::file_type::not_found) {
        return true;
      }
      if (ec || !fs::is_regular_file(status)) {
        return false;
      }
      const auto links = fs::hard_link_count(path, ec);
      return !ec && links == 1;
    }

    bool has_standard_separate_auxiliary_paths(const fs::path &path) {
      const fs::path pairing = sunshine_state_path();
      auto backup = path;
      backup += ".bak";
      // Only the standard, colocated files are unambiguous enough to reset
      // without operator confirmation. Shared/custom paths still fail closed.
      return path.filename() == "vibeshine_state.json" && pairing.filename() == "sunshine_state.json" &&
             path.parent_path() == pairing.parent_path() &&
             config::sunshine.credentials_file == sunshine_state_path() &&
             is_unlinked_snapshot_or_missing(path) && is_unlinked_snapshot_or_missing(backup);
    }

    bool archive_zeroed_snapshot(const std::string &path, const std::string &contents) {
      // Recovery retries run under state_mutex. Reuse verified archives so a
      // temporary failure to publish the replacement does not consume space on every save.
      static std::map<std::string, fs::path> archived;
      if (const auto previous = archived.find(path); previous != archived.end()) {
        const auto stored = read_state_file(previous->second.string());
        if (stored.status == policy::read_status_e::failed) {
          return false;
        }
        if (stored.status == policy::read_status_e::loaded && stored.contents == contents) {
          return true;
        }
      }
      // Reserve a new directory so the atomic writer cannot replace an
      // earlier archive. It removes its temporary file on an ordinary failure.
      const auto directory = corrupt_snapshot_path(path);
      std::error_code ec;
      if (!fs::create_directory(directory, ec)) {
        BOOST_LOG(error) << "statefile: could not preserve damaged auxiliary snapshot " << path << ": " << ec.message();
        return false;
      }
      const auto archive = directory / fs::path(path).filename();
      if (file_handler::write_file(archive.string().c_str(), contents) != 0) {
        (void) fs::remove(directory, ec);  // Only remove our directory if empty.
        BOOST_LOG(error) << "statefile: could not archive damaged auxiliary snapshot " << path;
        return false;
      }
      archived.insert_or_assign(path, archive);
      const auto stored = read_state_file(archive.string());
      return stored.status == policy::read_status_e::loaded && stored.contents == contents;
    }

    policy_load_result_e load_auxiliary_state(const std::string &path, pt::ptree &out, bool reset_zeroed_at_startup = false) {
      const auto write_file = [](const std::string &target, const std::string &contents) {
        return file_handler::write_file(target.c_str(), contents) == 0;
      };
      auto result = policy::load_vibeshine_state(path, out, read_state_file, write_file);
      const bool allow_zero_reset = reset_zeroed_at_startup || auxiliary_startup_recovery_pending;
      if (result == policy::load_result_e::failed && allow_zero_reset &&
          has_standard_separate_auxiliary_paths(path) &&
          policy::reset_zeroed_auxiliary(path, read_state_file, archive_zeroed_snapshot, write_file)) {
        BOOST_LOG(warning) << "statefile: reset zero-filled auxiliary state and preserved damaged snapshots beside " << path
                           << "; sign in again and recreate API tokens. Pairing state and credentials were preserved.";
        result = policy::load_vibeshine_state(path, out, read_state_file, write_file);
      }
      if (allow_zero_reset) {
        auxiliary_startup_recovery_pending = result == policy::load_result_e::failed;
      }
      if (result == policy::load_result_e::failed) {
        BOOST_LOG(error) << "statefile: refusing to replace unavailable auxiliary state " << path
                         << "; preserve both files. See auxiliary-state recovery in the troubleshooting guide for an offline reset or backup recovery. Do not replace pairing state or credentials.";
      }
      return result;
    }

    policy_load_result_e load_tree_for_update(const fs::path &path, pt::ptree &out) {
      if (is_primary_state_path(path.string())) {
        const auto &primary_path = sunshine_state_path();
        std::string failure_reason;
        const auto result = policy::load_primary_state_for_update(primary_path, out, read_state_file, [](const std::string &target, const std::string &contents) {
          return file_handler::write_file(target.c_str(), contents) == 0;
        },
                                                                  valid_primary_snapshot,
                                                                  [](const std::string &contents) {
                                                                    return nvhttp::state_policy::valid_primary_json_with_certificates(contents, primary_certificate_identity);
                                                                  },
                                                                  &failure_reason,
                                                                  primary_snapshot_diagnostic);
        if (result == policy::load_result_e::failed) {
          BOOST_LOG(error) << "statefile: could not select pairing state " << primary_path
                           << " or recovery copy " << primary_path + ".bak" << ": " << failure_reason;
        }
        return result;
      }
      if (is_auxiliary_state(path.string())) {
        return load_auxiliary_state(path.string(), out);
      }
      return policy::load_json_for_update(
        path.string(),
        out,
        read_state_file,
        [](const std::string &corrupt_path) {
          BOOST_LOG(error) << "statefile: "sv << corrupt_path
                           << " contains malformed JSON; quarantining it and recreating from current state"sv;
          quarantine_corrupt_state(fs::path(corrupt_path));
        });
    }

    bool load_tree_if_exists(const fs::path &path, pt::ptree &out) {
      if (is_auxiliary_state(path.string())) {
        return load_auxiliary_state(path.string(), out) == policy::load_result_e::loaded;
      }
      if (!fs::exists(path)) {
        return false;
      }
      try {
        pt::read_json(path.string(), out);
        return true;
      } catch (const std::exception &e) {
        BOOST_LOG(warning) << "statefile: failed to read "sv << path.string() << ": "sv << e.what();
        return false;
      }
    }

    void write_tree(const fs::path &path, const pt::ptree &tree) {
      if (path.string() == sunshine_state_path()) {
        write_sunshine_state_atomic(tree);
      } else {
        write_json_atomic(path.string(), tree);
      }
    }

    void write_json_atomic_direct(const std::string &path, const pt::ptree &tree) {
      policy::write_json_atomic(
        path,
        tree,
        [](const std::string &target, const std::string &contents) {
          return file_handler::write_file(target.c_str(), contents) == 0;
        },
        read_state_file);
    }

    policy_load_result_e load_tree_for_read(const fs::path &path, pt::ptree &out, bool reset_zeroed_at_startup = false) {
      if (is_auxiliary_state(path.string())) {
        return load_auxiliary_state(path.string(), out, reset_zeroed_at_startup);
      }
      return policy::load_json_for_read(path.string(), out, read_state_file);
    }
  }  // namespace

  std::mutex &state_mutex() {
    static std::mutex mutex;
    return mutex;
  }

  void write_json_atomic(const std::string &path, const pt::ptree &tree, auxiliary_backup_policy_e backup_policy) {
    // All callers use this entry point for JSON updates, including credentials
    // and API-token persistence. Route the primary through the paired-state
    // writer so those updates refresh the recovery copy too.
    if (is_primary_state_path(path)) {
      write_sunshine_state_atomic(tree);
      return;
    }
    if (is_auxiliary_state(path)) {
      try {
        policy::write_vibeshine_state(
          path, tree,
          [](const std::string &target, const std::string &contents) {
            return file_handler::write_file(target.c_str(), contents) == 0;
          }, read_state_file);
      } catch (const policy::auxiliary_backup_error &error) {
        if (backup_policy == auxiliary_backup_policy_e::required) {
          throw;
        }
        BOOST_LOG(warning) << "statefile: primary auxiliary state saved, but could not refresh " << path << ".bak: " << error.what();
      }
      return;
    }
    write_json_atomic_direct(path, tree);
    if (!path.empty() && path == config::sunshine.credentials_file) {
      // A custom credential path must have its own recovery copy; never use
      // the host-state credentials when the administrator selected another file.
      try {
        write_json_atomic_direct(path + ".bak", tree);
      } catch (const std::exception &e) {
        BOOST_LOG(error) << "statefile: failed to refresh custom credential backup: " << e.what();
      }
    }
  }

  std::string sunshine_state_backup_path() {
    const auto &path = sunshine_state_path();
    return path.empty() ? std::string {} : path + ".bak";
  }

  void write_sunshine_state_atomic(const pt::ptree &tree) {
    const auto &path = sunshine_state_path();
    pt::ptree backup;
    const auto backup_status = policy::load_json_for_read(sunshine_state_backup_path(), backup, read_state_file);
    if (!policy::primary_write_allowed(tree, backup_status, backup, valid_primary_snapshot)) {
      throw std::runtime_error("refusing to replace primary state with an invalid or partial snapshot");
    }
    nlohmann::json typed;
    if (!nvhttp::state_policy::primary_tree_json(tree, typed)) {
      throw std::runtime_error("refusing to replace primary state with an invalid timestamp");
    }
    write_json_atomic_direct(path, typed);

    const auto backup_path = sunshine_state_backup_path();
    if (backup_path.empty()) {
      return;
    }
    try {
      write_json_atomic_direct(backup_path, typed);
    } catch (const std::exception &e) {
      // The primary snapshot is already durable. Keep serving it, but report
      // that the recovery copy could not be refreshed so the next save can
      // retry it.
      BOOST_LOG(error) << "statefile: failed to refresh Sunshine Enhanced state backup "sv
                       << backup_path << ": "sv << e.what();
    }
  }

  json_load_result_e load_json(const std::string &path, pt::ptree &tree) {
    const auto result = load_tree_for_read(fs::path {path}, tree);
    switch (result) {
      case policy::load_result_e::loaded:
        return json_load_result_e::loaded;
      case policy::load_result_e::missing:
        return json_load_result_e::missing;
      case policy::load_result_e::corrupt:
        return json_load_result_e::corrupt;
      case policy::load_result_e::failed:
        return json_load_result_e::failed;
    }
    return json_load_result_e::failed;
  }

  json_load_result_e load_json(const std::string &path, nlohmann::json &tree) {
    tree = nlohmann::json::object();
    const auto result = read_state_file(path);
    if (result.status == policy::read_status_e::missing) return json_load_result_e::missing;
    if (result.status == policy::read_status_e::failed) return json_load_result_e::failed;
    try {
      tree = nlohmann::json::parse(result.contents);
      return json_load_result_e::loaded;
    } catch (...) {
      tree = nlohmann::json::object();
      return json_load_result_e::corrupt;
    }
  }

  namespace {
    void write_json_atomic_direct(const std::string &path, const nlohmann::json &tree) {
      if (path.empty() || file_handler::write_file(path.c_str(), tree.dump(4)) != 0) {
        throw std::runtime_error("atomic paired state write failed");
      }
      nlohmann::json written;
      if (load_json(path, written) != json_load_result_e::loaded || written != tree) {
        throw std::runtime_error("atomic paired state write verification failed");
      }
    }
  }

  void write_sunshine_state_atomic(const nlohmann::json &tree) {
    if (!nvhttp::state_policy::valid_primary_json(tree.dump())) {
      throw std::runtime_error("refusing to replace primary state with invalid client field types");
    }
    pt::ptree candidate;
    std::istringstream input(tree.dump());
    pt::read_json(input, candidate);
    pt::ptree backup;
    const auto backup_status = policy::load_json_for_read(sunshine_state_backup_path(), backup, read_state_file);
    if (!policy::primary_write_allowed(candidate, backup_status, backup, valid_primary_snapshot)) {
      throw std::runtime_error("refusing to replace primary state with an invalid or partial snapshot");
    }
    write_json_atomic_direct(sunshine_state_path(), tree);
    try {
      write_json_atomic_direct(sunshine_state_backup_path(), tree);
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "statefile: failed to refresh Sunshine Enhanced paired state backup: " << e.what();
    }
  }

  void write_json_atomic(const std::string &path, const nlohmann::json &tree) {
    if (is_primary_state_path(path)) {
      write_sunshine_state_atomic(tree);
    } else {
      write_json_atomic_direct(path, tree);
    }
  }

  json_load_result_e load_primary_state(pt::ptree &tree) {
    const auto result = load_tree_for_update(fs::path {sunshine_state_path()}, tree);
    switch (result) {
      case policy::load_result_e::loaded: return json_load_result_e::loaded;
      case policy::load_result_e::missing: return json_load_result_e::missing;
      case policy::load_result_e::corrupt: return json_load_result_e::corrupt;
      case policy::load_result_e::failed: return json_load_result_e::failed;
    }
    return json_load_result_e::failed;
  }

  json_load_result_e load_primary_state(nlohmann::json &tree) {
    pt::ptree selected;
    const auto result = load_primary_state(selected);
    tree = nlohmann::json::object();
    if (result != json_load_result_e::loaded) return result;
    // The selector restored/validated the canonical file while the caller
    // holds state_mutex(). Re-read those bytes to preserve Apollo JSON types.
    const auto loaded = load_json(sunshine_state_path(), tree);
    if (loaded == json_load_result_e::loaded && tree.contains("root") && tree["root"] == "") {
      tree["root"] = nlohmann::json::object();  // Historical empty ptree bootstrap.
    }
    return loaded;
  }

  bool load_json_for_update(const std::string &path, pt::ptree &tree) {
    return load_tree_for_update(fs::path(path), tree) != policy::load_result_e::failed;
  }

  const std::string &sunshine_state_path() {
    return config::nvhttp.file_state;
  }

  const std::string &vibeshine_state_path() {
    if (!config::nvhttp.vibeshine_file_state.empty()) {
      return config::nvhttp.vibeshine_file_state;
    }
    return config::nvhttp.file_state;
  }

  bool recover_credentials(const std::string &path) {
    std::lock_guard<std::mutex> lock(state_mutex());
    const auto result = policy::recover_credentials(path, read_state_file,
      [](const std::string &target, const std::string &contents) {
        return file_handler::write_file(target.c_str(), contents) == 0;
      }, !is_primary_state_path(path) && path != vibeshine_state_path());
    // Managed state seeds its backup only after full pairing/auxiliary-state
    // validation. Custom credential files have no later startup validator.
    return result == policy::load_result_e::loaded || result == policy::load_result_e::missing;
  }

  bool secure_private_directory(const std::string &path) {
    (void) path;
    return true;
  }

  void repair_config_permissions() {
  }

  void migrate_recent_state_keys() {
    std::call_once(migration_once, [] {
      const fs::path old_path = sunshine_state_path();
      const fs::path new_path = vibeshine_state_path();

      if (old_path.empty() || new_path.empty() || old_path == new_path) {
        return;
      }

      std::lock_guard<std::mutex> guard(state_mutex());

      pt::ptree old_tree;
      // Recover the primary before moving shared keys, without quarantining it
      // or ever turning malformed host state into an empty metadata snapshot.
      const auto old_load_result = load_tree_for_update(old_path, old_tree);
      if (old_load_result == policy::load_result_e::failed) {
        auxiliary_startup_recovery_pending = true;
        return;
      }

      pt::ptree new_tree;
      const auto new_load_result = load_tree_for_read(new_path, new_tree, true);
      if (new_load_result == policy::load_result_e::failed) {
        return;
      }

      (void) migration::migrate_recent_keys(
        old_tree, new_tree, old_load_result == policy::load_result_e::loaded,
        [&](const pt::ptree &tree) {
          try {
            write_tree(new_path, tree);
            return true;
          } catch (const std::exception &e) {
            BOOST_LOG(error) << "statefile: failed to write "sv << new_path.string() << ": "sv << e.what();
            return false;
          }
        },
        [&](const pt::ptree &tree) {
          try {
            write_tree(old_path, tree);
            return true;
          } catch (const std::exception &e) {
            BOOST_LOG(error) << "statefile: failed to write "sv << old_path.string() << ": "sv << e.what();
            return false;
          }
        }
      );
    });
  }

  bool share_state_file() {
    const auto &sunshine = sunshine_state_path();
    const auto &vibeshine = vibeshine_state_path();

    if (sunshine.empty() || vibeshine.empty()) {
      return false;
    }

    if (sunshine == vibeshine) {
      return true;
    }

    try {
      const fs::path sunshine_path {sunshine};
      const fs::path vibeshine_path {vibeshine};

      if (
        fs::exists(sunshine_path) &&
        fs::exists(vibeshine_path) &&
        fs::equivalent(sunshine_path, vibeshine_path)
      ) {
        return true;
      }

      if (sunshine_path.lexically_normal() == vibeshine_path.lexically_normal()) {
        return true;
      }
    } catch (const std::exception &) {
    }

    return false;
  }
  void save_snapshot_exclude_devices(const std::vector<std::string> &devices) {
    migrate_recent_state_keys();
    const auto &path_str = vibeshine_state_path();
    if (path_str.empty()) {
      BOOST_LOG(warning) << "statefile: cannot save snapshot exclusions - vibeshine state path is empty";
      return;
    }

    std::lock_guard<std::mutex> guard(state_mutex());
    const fs::path path(path_str);

    pt::ptree root;
    if (load_tree_for_update(path, root) == policy::load_result_e::failed) {
      return;
    }

    // Build the exclusion list as a property tree array
    pt::ptree exclusions_pt;
    for (const auto &device_id : devices) {
      if (!device_id.empty()) {
        pt::ptree item;
        item.put_value(device_id);
        exclusions_pt.push_back({"", item});
      }
    }

    auto &root_node = ensure_root(root);
    root_node.put_child("snapshot_exclude_devices", exclusions_pt);

    try {
      write_tree(path, root);
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "statefile: failed to write "sv << path.string() << ": "sv << e.what();
      return;
    }
    BOOST_LOG(info) << "statefile: persisted " << devices.size() << " snapshot exclusion device(s) to vibeshine state";
  }

  std::vector<std::string> load_snapshot_exclude_devices() {
    migrate_recent_state_keys();
    const auto &path_str = vibeshine_state_path();
    if (path_str.empty()) {
      return {};
    }

    std::lock_guard<std::mutex> guard(state_mutex());
    const fs::path path(path_str);

    pt::ptree root;
    if (!load_tree_if_exists(path, root)) {
      return {};
    }

    std::vector<std::string> devices;
    try {
      auto root_node_opt = root.get_child_optional("root");
      if (!root_node_opt) {
        return {};
      }
      auto exclusions_opt = root_node_opt->get_child_optional("snapshot_exclude_devices");
      if (!exclusions_opt) {
        return {};
      }
      for (const auto &item : *exclusions_opt) {
        const auto device_id = item.second.get_value<std::string>("");
        if (!device_id.empty()) {
          devices.push_back(device_id);
        }
      }
    } catch (const std::exception &e) {
      BOOST_LOG(warning) << "statefile: failed to parse snapshot exclusions: " << e.what();
    }
    return devices;
  }

  void remember_virtual_display_device(const std::string &device_id) {
    if (device_id.empty()) {
      return;
    }
    migrate_recent_state_keys();
    const auto &path_str = vibeshine_state_path();
    if (path_str.empty()) {
      return;
    }

    std::lock_guard<std::mutex> guard(state_mutex());
    const fs::path path(path_str);

    pt::ptree root;
    if (load_tree_for_update(path, root) == policy::load_result_e::failed) {
      return;
    }

    auto &root_node = ensure_root(root);
    std::vector<std::string> devices;
    if (auto devices_opt = root_node.get_child_optional("virtual_display_devices")) {
      for (const auto &item : *devices_opt) {
        const auto id = item.second.get_value<std::string>("");
        if (!id.empty()) {
          devices.push_back(id);
        }
      }
    }

    const auto ascii_lower = [](char ch) {
      return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
    };
    const auto equals_ci = [&](const std::string &lhs, const std::string &rhs) {
      return lhs.size() == rhs.size() &&
             std::equal(lhs.begin(), lhs.end(), rhs.begin(), [&](char a, char b) {
               return ascii_lower(a) == ascii_lower(b);
             });
    };
    for (const auto &existing : devices) {
      if (equals_ci(existing, device_id)) {
        return;  // already remembered; avoid rewriting the state file
      }
    }

    devices.push_back(device_id);
    constexpr size_t kMaxRememberedVirtualDisplays = 16;
    if (devices.size() > kMaxRememberedVirtualDisplays) {
      devices.erase(devices.begin(), devices.end() - kMaxRememberedVirtualDisplays);
    }

    pt::ptree devices_pt;
    for (const auto &id : devices) {
      pt::ptree item;
      item.put_value(id);
      devices_pt.push_back({"", item});
    }
    root_node.put_child("virtual_display_devices", devices_pt);

    try {
      write_tree(path, root);
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "statefile: failed to write "sv << path.string() << ": "sv << e.what();
      return;
    }
    BOOST_LOG(info) << "statefile: remembered virtual display device " << device_id
                    << " (" << devices.size() << " total) in vibeshine state";
  }

  std::vector<std::string> load_virtual_display_devices() {
    migrate_recent_state_keys();
    const auto &path_str = vibeshine_state_path();
    if (path_str.empty()) {
      return {};
    }

    std::lock_guard<std::mutex> guard(state_mutex());
    const fs::path path(path_str);

    pt::ptree root;
    if (!load_tree_if_exists(path, root)) {
      return {};
    }

    std::vector<std::string> devices;
    try {
      auto root_node_opt = root.get_child_optional("root");
      if (!root_node_opt) {
        return {};
      }
      auto devices_opt = root_node_opt->get_child_optional("virtual_display_devices");
      if (!devices_opt) {
        return {};
      }
      for (const auto &item : *devices_opt) {
        const auto device_id = item.second.get_value<std::string>("");
        if (!device_id.empty()) {
          devices.push_back(device_id);
        }
      }
    } catch (const std::exception &e) {
      BOOST_LOG(warning) << "statefile: failed to parse virtual display devices: " << e.what();
    }
    return devices;
  }

  void save_display_restore_preference(const bool always_restore_from_golden) {
    migrate_recent_state_keys();
    const auto &path_str = vibeshine_state_path();
    if (path_str.empty()) {
      return;
    }

    std::lock_guard<std::mutex> guard(state_mutex());
    const fs::path path(path_str);
    pt::ptree root;
    if (load_tree_for_update(path, root) == policy::load_result_e::failed) {
      return;
    }

    auto &root_node = ensure_root(root);
    const auto previous = root_node.get_child_optional("display_restore_prefer_golden");
    if (previous && previous->empty() &&
        previous->data() == (always_restore_from_golden ? "true" : "false")) {
      return;
    }
    root_node.put("display_restore_prefer_golden", always_restore_from_golden);
    try {
      write_tree(path, root);
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "statefile: failed to write "sv << path.string() << ": "sv << e.what();
    }
  }

  void save_display_helper_engine(const std::string &engine) {
    if (engine.empty()) {
      return;
    }
    migrate_recent_state_keys();
    const auto &path_str = vibeshine_state_path();
    if (path_str.empty()) {
      return;
    }

    std::lock_guard<std::mutex> guard(state_mutex());
    const fs::path path(path_str);

    pt::ptree root;
    if (load_tree_for_update(path, root) == policy::load_result_e::failed) {
      return;
    }

    auto &root_node = ensure_root(root);
    if (root_node.get<std::string>("display_helper_engine", "") == engine) {
      return;  // unchanged; avoid rewriting the state file
    }
    root_node.put("display_helper_engine", engine);

    try {
      write_tree(path, root);
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "statefile: failed to write "sv << path.string() << ": "sv << e.what();
      return;
    }
    BOOST_LOG(info) << "statefile: persisted display helper engine '" << engine << "' to vibeshine state";
  }

  namespace {
    constexpr std::size_t kMaxVirtualDisplayScales = 32;

    bool valid_virtual_display_scale(const double scale) {
      return std::isfinite(scale) && scale >= 0.25 && scale <= 5.0;
    }
  }  // namespace

  void save_virtual_display_scale(const std::string &identity, const double scale) {
    if (identity.empty() || !valid_virtual_display_scale(scale)) {
      return;
    }
    migrate_recent_state_keys();
    const auto &path_str = vibeshine_state_path();
    if (path_str.empty()) {
      return;
    }

    std::lock_guard<std::mutex> guard(state_mutex());
    const fs::path path(path_str);
    pt::ptree root;
    if (load_tree_for_update(path, root) == policy::load_result_e::failed) {
      return;
    }

    auto &root_node = ensure_root(root);
    std::vector<std::pair<std::string, double>> scales;
    if (auto scales_node = root_node.get_child_optional("virtual_display_scales")) {
      for (const auto &item : *scales_node) {
        const auto saved_identity = item.second.get_optional<std::string>("identity");
        const auto saved_scale = item.second.get_optional<double>("scale");
        if (saved_identity && saved_scale && !saved_identity->empty() &&
            valid_virtual_display_scale(*saved_scale) && *saved_identity != identity) {
          scales.emplace_back(*saved_identity, *saved_scale);
        }
      }
    }
    scales.emplace_back(identity, scale);
    if (scales.size() > kMaxVirtualDisplayScales) {
      scales.erase(scales.begin(), scales.end() - kMaxVirtualDisplayScales);
    }

    pt::ptree scales_node;
    for (const auto &[saved_identity, saved_scale] : scales) {
      pt::ptree item;
      item.put("identity", saved_identity);
      item.put("scale", saved_scale);
      scales_node.push_back({"", item});
    }
    root_node.put_child("virtual_display_scales", scales_node);
    try {
      write_tree(path, root);
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "statefile: failed to persist virtual display scale: " << e.what();
    }
  }

  std::optional<double> load_virtual_display_scale(const std::string &identity) {
    if (identity.empty()) {
      return std::nullopt;
    }
    migrate_recent_state_keys();
    const auto &path_str = vibeshine_state_path();
    if (path_str.empty()) {
      return std::nullopt;
    }

    std::lock_guard<std::mutex> guard(state_mutex());
    pt::ptree root;
    if (!load_tree_if_exists(fs::path(path_str), root)) {
      return std::nullopt;
    }
    try {
      const auto scales_node = root.get_child_optional("root.virtual_display_scales");
      if (!scales_node) {
        return std::nullopt;
      }
      for (auto item = scales_node->rbegin(); item != scales_node->rend(); ++item) {
        const auto saved_identity = item->second.get_optional<std::string>("identity");
        if (!saved_identity || *saved_identity != identity) {
          continue;
        }
        const auto scale = item->second.get_optional<double>("scale");
        return scale && valid_virtual_display_scale(*scale) ?
                 std::make_optional(*scale) :
                 std::nullopt;
      }
    } catch (const std::exception &e) {
      BOOST_LOG(warning) << "statefile: failed to read virtual display scale: " << e.what();
    }
    return std::nullopt;
  }

  bool save_linux_display_snapshot(const std::optional<std::string> &snapshot) {
    if (snapshot && (snapshot->empty() || snapshot->size() > 1024 * 1024)) {
      return false;
    }
    migrate_recent_state_keys();
    const auto &path = vibeshine_state_path();
    if (path.empty()) {
      return false;
    }
    std::lock_guard guard {state_mutex()};
    pt::ptree tree;
    if (load_tree_for_update(fs::path {path}, tree) == policy::load_result_e::failed) {
      return false;
    }
    auto &root = ensure_root(tree);
    if (snapshot) {
      root.put("linux_display_topology", *snapshot);
    } else {
      root.erase("linux_display_topology");
    }
    try {
      write_tree(fs::path {path}, tree);
      return true;
    } catch (const std::exception &storage_error) {
      BOOST_LOG(error) << "statefile: failed to persist Linux display topology: " << storage_error.what();
      return false;
    }
  }

  std::optional<std::string> load_linux_display_snapshot() {
    migrate_recent_state_keys();
    const auto &path = vibeshine_state_path();
    if (path.empty()) {
      return std::nullopt;
    }
    std::lock_guard guard {state_mutex()};
    pt::ptree tree;
    if (!load_tree_if_exists(fs::path {path}, tree)) {
      return std::nullopt;
    }
    const auto snapshot = tree.get_optional<std::string>("root.linux_display_topology");
    return snapshot && !snapshot->empty() && snapshot->size() <= 1024 * 1024 ?
             std::make_optional(*snapshot) :
             std::nullopt;
  }

  void clear_virtual_display_scales() {
    migrate_recent_state_keys();
    const auto &path_str = vibeshine_state_path();
    if (path_str.empty()) {
      return;
    }

    std::lock_guard<std::mutex> guard(state_mutex());
    const fs::path path(path_str);
    pt::ptree root;
    if (load_tree_for_update(path, root) == policy::load_result_e::failed) {
      return;
    }
    auto &root_node = ensure_root(root);
    root_node.erase("virtual_display_scales");
    try {
      write_tree(path, root);
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "statefile: failed to clear virtual display scales: " << e.what();
    }
  }

}  // namespace statefile
