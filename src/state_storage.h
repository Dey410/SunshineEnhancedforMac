#pragma once

#include <boost/property_tree/ptree_fwd.hpp>
#include <nlohmann/json_fwd.hpp>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace statefile {

  enum class json_load_result_e {
    loaded,
    missing,
    corrupt,
    failed,
  };

  const std::string &sunshine_state_path();

  std::string sunshine_state_backup_path();

  const std::string &vibeshine_state_path();

  std::mutex &state_mutex();

  bool share_state_file();

  enum class auxiliary_backup_policy_e {
    required,
    best_effort,
  };

  /**
   * @brief Write a property-tree JSON file through a temporary file and atomic replace.
   *
   * Callers that are updating shared Sunshine Enhanced state should still hold state_mutex()
   * around their read/modify/write transaction; this helper only prevents partial or
   * interleaved on-disk writes from leaving malformed JSON behind. Configured
   * primary and auxiliary state writes also refresh their .bak recovery copy.
   */
  void write_json_atomic(
    const std::string &path,
    const boost::property_tree::ptree &tree,
    auxiliary_backup_policy_e backup_policy = auxiliary_backup_policy_e::required
  );

  /**
   * @brief Persist the primary Sunshine state and refresh its recovery copy.
   *
   * The backup is written only after the primary has been atomically replaced,
   * so it remains a last-known-good snapshot if a later primary write is
   * interrupted or the primary is found unreadable.
   */
  void write_sunshine_state_atomic(const boost::property_tree::ptree &tree);

  // Preserve Sunshine Enhanced JSON types in paired-client permissions and commands.
  void write_sunshine_state_atomic(const nlohmann::json &tree);
  void write_json_atomic(const std::string &path, const nlohmann::json &tree);

  /**
   * @brief Read a state file while preserving enough detail for recovery.
   *
   * Malformed or blank content is reported without changing the source; failed
   * inspection or reads are never treated as an empty state. The auxiliary state
   * is validated and recovered from its .bak copy before returning; callers hold
   * state_mutex() around reads as well as read/modify/write transactions.
   */
  json_load_result_e load_json(const std::string &path, boost::property_tree::ptree &tree);
  json_load_result_e load_json(const std::string &path, nlohmann::json &tree);

  /** Authoritative primary snapshot selection for startup and saves. Caller holds state_mutex(). */
  json_load_result_e load_primary_state(boost::property_tree::ptree &tree);
  json_load_result_e load_primary_state(nlohmann::json &tree);

  /**
   * @brief Load an existing JSON file before a read/modify/write update.
   *
   * Primary and auxiliary state recover from validated backups first and fail closed
   * when damaged state has no usable snapshot. The rules below apply to other files.
   * Returns true (with @p tree populated, or empty when there is nothing usable to
   * preserve) when it is safe for the caller to proceed and rewrite the file:
   *   - Missing or blank files yield an empty tree.
   *   - A readable-but-malformed file is quarantined (renamed aside) and yields an
   *     empty tree, so a single corrupt file can no longer permanently wedge a
   *     writer (the bad content was already unrecoverable).
   *
   * Returns false only when the file cannot be inspected or opened (I/O, permission,
   * or a non-regular path) so the caller does not overwrite state it could not read.
   */
  bool load_json_for_update(const std::string &path, boost::property_tree::ptree &tree);

  /** Restore the configured credential file before HTTP initialization. Locks state_mutex(). */
  bool recover_credentials(const std::string &path);

  void migrate_recent_state_keys();

  /**
   * @brief Apply a restrictive, non-inherited ACL to a directory holding private key
   *        material (LocalSystem + Administrators full control, inheritance disabled).
   *
   * This is the runtime backstop for the credentials directory: it ensures the host
   * TLS private key is never left world-readable even if the installer's ACL-hardening
   * step is skipped or fails. Returns whether the restrictive ACL was applied and
   * verified; always succeeds without changing permissions on non-Windows.
   */
  [[nodiscard]] bool secure_private_directory(const std::string &path);

}  // namespace statefile
