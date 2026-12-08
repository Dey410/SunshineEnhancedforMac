#!/usr/bin/env bash
# Builds Sunshine Enhanced for Mac.app in a local build tree, installs it to /Applications and
# relaunches it, for quick test cycles on your own Mac. Not used by CI.
#
# Usage:
#   scripts/macos_dev_install.sh [--build-dir <dir>] [--identity <name>] [--no-build] [--no-launch]
#
# Configure the build tree first with -DAPPLE_CODESIGN_IDENTITY set to a stable identity, such as
# a self-signed code signing certificate in your login keychain. macOS keeps Screen Recording and
# Accessibility permissions for a stable identity across builds, but asks again after every build
# signed ad hoc ("-"). Grant both once after the first install signed with a new identity.
set -euo pipefail

usage() {
  sed -n '2,11p' "$0" | sed 's/^# \{0,1\}//'
  exit 64
}

repo_root="$(cd "$(dirname "$0")/.." && pwd)"
build_dir="${repo_root}/cmake-build-dev.noindex"
identity=""
do_build=true
do_launch=true
while [[ $# -gt 0 ]]; do
  case "$1" in
    --build-dir) build_dir="$(cd "${2:?}" && pwd)"; shift 2 ;;
    --identity) identity="${2:?}"; shift 2 ;;
    --no-build) do_build=false; shift ;;
    --no-launch) do_launch=false; shift ;;
    -h|--help) usage ;;
    *) echo "Unknown option: $1" >&2; usage ;;
  esac
done

if [[ -z "${identity}" && -f "${build_dir}/CMakeCache.txt" ]]; then
  identity="$(sed -n 's/^APPLE_CODESIGN_IDENTITY:STRING=//p' "${build_dir}/CMakeCache.txt" | head -n 1)"
fi
identity="${identity:-Sunshine Enhanced Local Dev}"

app_name="Sunshine Enhanced for Mac"
# The bundle's main executable, the native app, runs the service (${app_name}) as its child.
native_app_name="SunshineEnhanced"
built_app="${build_dir}/${app_name}.app"
installed_app="/Applications/${app_name}.app"
lsregister="/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister"

if [[ "${do_build}" == true ]]; then
  cmake --build "${build_dir}" --target sunshine
fi

if [[ ! -d "${built_app}" ]]; then
  echo "No app at ${built_app}; build the sunshine target first." >&2
  exit 1
fi

# The build signs the bundle with APPLE_CODESIGN_IDENTITY; refuse to install anything else, since
# another identity would drop the permissions granted to this one.
authority="$(codesign -dvv "${built_app}" 2>&1 | sed -n 's/^Authority=//p' | head -n 1)"
if [[ "${authority}" != "${identity}" ]]; then
  echo "${built_app} is signed by '${authority:-ad hoc}', not '${identity}'." >&2
  echo "Configure ${build_dir} with -DAPPLE_CODESIGN_IDENTITY=\"${identity}\", or pass --identity." >&2
  exit 1
fi
codesign --verify --strict "${built_app}"

# Keep the build tree's copy out of Launchpad and Spotlight, so only the installed app shows.
"${lsregister}" -u "${built_app}" >/dev/null 2>&1 || true

# Wait up to 10 seconds for no process with one of the given names to run.
wait_for_exit() {
  for _ in $(seq 1 50); do
    pgrep -xq "$(IFS='|'; echo "$*")" || return 0
    sleep 0.2
  done
  return 1
}

# Quit the running host, waiting for it to restore displays and close streams. The native app
# quits on SIGTERM the way it does from its menu: it stops the service, then itself.
if pgrep -xq "${native_app_name}"; then
  echo "Quitting ${native_app_name}..."
  pkill -TERM -x "${native_app_name}" || true
  if ! wait_for_exit "${native_app_name}" "${app_name}" && ! wait_for_exit "${native_app_name}" "${app_name}"; then
    echo "${native_app_name} or ${app_name} is still running; quit it and try again." >&2
    exit 1
  fi
fi

# A build from before the native app, or a service started on its own.
if pgrep -xq "${app_name}"; then
  echo "Quitting ${app_name}..."
  osascript -e "tell application id \"$(defaults read "${built_app}/Contents/Info" CFBundleIdentifier)\" to quit" >/dev/null 2>&1 || true
  for _ in $(seq 1 50); do
    pgrep -xq "${app_name}" || break
    sleep 0.2
  done
  if pgrep -xq "${app_name}"; then
    pkill -TERM -x "${app_name}" || true
    for _ in $(seq 1 50); do
      pgrep -xq "${app_name}" || break
      sleep 0.2
    done
  fi
  if pgrep -xq "${app_name}"; then
    echo "${app_name} is still running; quit it and try again." >&2
    exit 1
  fi
fi

echo "Installing ${installed_app}..."
rm -rf "${installed_app}"
ditto "${built_app}" "${installed_app}"
# ditto keeps the build's dates. When Info.plist didn't change, LaunchServices takes the new copy for
# the old one and doesn't announce an install, so macOS keeps the old main executable's UUID for Local
# Network access, and the new app loses it. A fresh date makes the registration count as an install.
touch "${installed_app}" "${installed_app}/Contents" "${installed_app}/Contents/Info.plist"
"${lsregister}" -f "${installed_app}" >/dev/null 2>&1 || true

# Open at Login is a launchd agent. Without a developer team's signature, launchd runs only the build
# that registered it and refuses this one ("Launch Constraint Violation") until the app, once opened,
# registers it again.
bundle_id="$(defaults read "${installed_app}/Contents/Info" CFBundleIdentifier)"
team="$(codesign -dvv "${installed_app}" 2>&1 | sed -n 's/^TeamIdentifier=//p')"
if [[ "${team}" == "not set" ]] && launchctl print "gui/$(id -u)/${bundle_id}" >/dev/null 2>&1; then
  if [[ "${do_launch}" == true ]]; then
    echo "Open at Login is on: the app registers it again for this build within half a minute."
  else
    echo "Open at Login is on: open the app once, so it registers it again for this build;"
    echo "until then launchd won't start it at login."
  fi
fi

if [[ "${do_launch}" == true ]]; then
  open "${installed_app}"
  echo "Launched ${installed_app}. Logs: ~/.config/sunshine-enhanced/logs/"
fi
