#!/usr/bin/env bash
# Installs the virtual audio devices from Sunshine Enhanced for Mac.app into /Library/Audio/Plug-Ins/HAL, or removes
# them, then restarts Core Audio so the change shows:
# - the virtual speaker, the "iPad (Sunshine Enhanced)" output device. Choosing it in the Mac's Sound
#   settings sends audio to the client; any other device keeps audio on the Mac.
# - the virtual microphone, the "iPad Microphone (Sunshine Enhanced)" input device, which plays the
#   client's microphone while a stream uses it.
# Needs administrator rights: run it with sudo.
set -euo pipefail

script_dir="$(cd "$(dirname "$0")" && pwd)"
candidate_app="$(cd "$script_dir/../../.." 2>/dev/null && pwd || true)"
if [[ -n "$candidate_app" && "$candidate_app" == *.app && -d "$candidate_app/Contents/Library/Audio/Plug-Ins/HAL" ]]; then
  app="$candidate_app"
else
  app="/Applications/Sunshine Enhanced for Mac.app"
fi
action="install"
drivers=("SunshineEnhancedSpeaker.driver" "SunshineEnhancedMicrophone.driver")
hal_dir="/Library/Audio/Plug-Ins/HAL"

usage() {
  cat <<EOF
Usage: sudo $0 [--app PATH] [--uninstall]

  --app PATH    The Sunshine Enhanced for Mac.app to install the drivers from (default: $app).
  --uninstall   Remove the drivers instead.
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --app)
      app="$2"
      shift 2
      ;;
    --uninstall)
      action="uninstall"
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      usage >&2
      exit 2
      ;;
  esac
done

if [[ $EUID -ne 0 ]]; then
  echo "Run this with sudo: it writes to $hal_dir and restarts Core Audio." >&2
  exit 1
fi

for driver_name in "${drivers[@]}"; do
  target="$hal_dir/$driver_name"
  if [[ "$action" == "install" ]]; then
    source="$app/Contents/Library/Audio/Plug-Ins/HAL/$driver_name"
    if [[ ! -d "$source" ]]; then
      echo "No $driver_name in $app; build or install Sunshine Enhanced first." >&2
      exit 1
    fi
    codesign --verify --strict "$source"
    mkdir -p "$hal_dir"
    rm -rf "$target"
    ditto "$source" "$target"
    chown -R root:wheel "$target"
    echo "Installed $target"
  else
    rm -rf "$target"
    echo "Removed $target"
  fi
done

# launchd starts Core Audio again right away; audio stops for a moment.
killall coreaudiod
echo "Restarted Core Audio."
