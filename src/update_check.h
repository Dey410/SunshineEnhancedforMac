/**
 * @file src/update_check.h
 * @brief What the last update check learned.
 */
#pragma once

// What the last update check learned, as GET /api/updates/status reports it.
namespace update_check {
  enum class result_e {
    none,  ///< No check has finished yet.
    ok,  ///< The releases were read.
    unavailable,  ///< GitHub has no releases to show: the repository is private, renamed or gone.
    failed,  ///< GitHub couldn't be reached, or answered with an error worth retrying.
  };

  inline result_e result_for_http_status(const long code) {
    if (code >= 200 && code < 300) return result_e::ok;
    // GitHub answers 404, not 403, for a private repository it won't show this client.
    if (code == 404) return result_e::unavailable;
    return result_e::failed;
  }

  inline const char *name(const result_e result) {
    switch (result) {
      case result_e::ok: return "ok";
      case result_e::unavailable: return "unavailable";
      case result_e::failed: return "failed";
      case result_e::none: break;
    }
    return "none";
  }
}  // namespace update_check
