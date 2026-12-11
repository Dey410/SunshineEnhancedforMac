/**
 * @file src/build_info.h
 * @brief The git commit a build was made from.
 * @details Recorded on every build by cmake/scripts/write_build_info.cmake, unlike the version, which
 *          is fixed when the build tree is configured. CI's COMMIT, BRANCH and RELEASE_DATE win over git.
 */
#pragma once

// standard includes
#include <string_view>

namespace build_info {
  /// The full hash of the commit built, or empty if it isn't known.
  std::string_view commit();

  /// The branch built, or "unknown".
  std::string_view branch();

  /// The commit's date in ISO 8601, or the configure time when git couldn't tell.
  std::string_view release_date();

  /// Whether tracked files differed from the commit when it was built.
  bool modified();
}  // namespace build_info
