#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
cd "$(dirname "$0")"

traktor="/Applications/Native Instruments/Traktor Pro 4/Traktor Pro 4.app"
agent="/Library/Application Support/Native Instruments/Hardware/NIHardwareAgent.app"
app="S4 MK1 Launcher.app"
driver=/Library/Audio/Plug-Ins/HAL/S4MK1.driver
label=org.s4mk1.playback
service=/Library/LaunchDaemons/$label.plist

fail() { printf '\nError: %s\n' "$*" >&2; exit 1; }
step() { printf '\n%s\n' "$*"; }
note() { printf '  %s\n' "$*"; }

usage() {
  cat <<'HELP'
S4 MK1 Silicon for macOS

Run ./build.sh in Terminal for guided setup. Press Return to build locally only.

  ./build.sh check     Check this Mac and show the next step
  ./build.sh install   Build and install the audio driver for the first time
  ./build.sh update    Rebuild and replace an existing installation
  ./build.sh remove    Remove the driver and service, keeping local files
  ./build.sh build     Build only, without prompts
  ./build.sh test      Run offline tests without Traktor or an S4

Install, update and remove require administrator access and restart Mac audio.
HELP
}

installation_state() {
  if [ ! -e "$driver" ] && [ ! -e "$service" ]; then
    echo absent
  elif [ -e "$driver" ] && [ "$(plutil -extract CFBundleIdentifier raw "$driver/Contents/Info.plist" 2>/dev/null)" != org.s4mk1.audio ]; then
    echo unknown
  elif [ -e "$service" ] && [ "$(plutil -extract Label raw "$service" 2>/dev/null)" != "$label" ]; then
    echo unknown
  elif [ -f "$service" ] && [ "$(plutil -extract UserName raw "$service" 2>/dev/null)" != "$(id -un)" ]; then
    echo other
  elif [ -x "$driver/Contents/MacOS/S4" ] && [ -x "$driver/Contents/Resources/broker" ] && [ -f "$service" ]; then
    echo installed
  else
    echo incomplete
  fi
}

check_tools() {
  [ "$(uname -s)" = Darwin ] || fail "This project requires macOS on Apple Silicon."
  [ "$(uname -m)" = arm64 ] || fail "Use an Apple Silicon Mac. If Terminal uses Rosetta, reopen it in native mode."
  if ! xcode-select -p >/dev/null 2>&1 || ! xcrun --find clang >/dev/null 2>&1; then
    fail "Run xcode-select --install in Terminal. Finish installing Apple's tools, then run this command again."
  fi
  note "macOS $(sw_vers -productVersion) · Apple Silicon · build tools available"
}

check_environment() {
  step "Checking your Mac"
  check_tools
  if [ -x "$agent/Contents/MacOS/NIHardwareAgent" ]; then
    version=$(plutil -extract CFBundleShortVersionString raw "$agent/Contents/Info.plist")
    note "NIHardwareAgent $version"
    [ "$version" = 2.8.2 ] || note "This agent version is untested. Check controls and cue before a set."
  else
    note "NIHardwareAgent is missing. You can build now. Install Controller Editor from Native Instruments before playing."
  fi
  if [ -f "$traktor/Contents/Info.plist" ]; then
    version=$(plutil -extract CFBundleShortVersionString raw "$traktor/Contents/Info.plist")
    note "Traktor Pro $(printf "%s" "$version" | sed -E 's/ ([0-9]+)$/ build \1/')"
    [ "$version" = "4.5.0 7" ] || note "This Traktor version is untested. Check controls and cue before a set."
  else
    note "Traktor Pro 4 is outside its default location or missing. Install it via Native Access before playing."
  fi
  if ioreg -p IOUSB -w0 | grep -q 'Traktor Kontrol S4@'; then
    note "S4 detected over USB"
  else
    note "S4 offline. You only need it when you play."
  fi
}

check_idle() {
  if pgrep -x S4Launcher >/dev/null || pgrep -x 'Traktor( Pro [0-9]+)?' >/dev/null; then
    fail "Quit Traktor and S4 MK1 Launcher with Command-Q, then try again."
  fi
}

confirm_change() {
  step "This will $1 the S4 audio driver and its on-demand service."
  note "Quit audio apps first. Restarting Core Audio briefly interrupts all sound on this Mac."
  if [ -t 0 ]; then
    if [ "$action" = guided ]; then
      note "Type y to $1, or press Return to build locally only."
    fi
    printf '  Continue with %s? [y/N] ' "$1"
    read -r answer || return 1
    case "$answer" in y|Y|yes|YES|Yes) return 0 ;; *) return 1 ;; esac
  fi
}

compile() { clang -arch arm64 -Wall -Wextra -Werror "$@"; }

run_tests() (
  step "Running offline tests with simulated data"
  check_tools
  mkdir -p build
  stage=$(mktemp -d build/.tests.XXXXXX)
  trap 'rm -rf "$stage"' EXIT
  compile -O2 tests/control_reports.c -o "$stage/controls"
  compile -O2 tests/ring_buffer.c -o "$stage/ring"
  compile -O2 tests/usb_playback.c -framework CoreFoundation -framework IOKit -o "$stage/usb"
  compile -O2 -fblocks -Wno-unused-parameter tests/core_audio.c \
    -framework CoreFoundation -framework CoreAudio -o "$stage/hal"
  compile -O2 -fobjc-arc tests/handshake.m -framework Foundation -o "$stage/launcher"
  for suite in controls ring usb hal launcher; do
    "$stage/$suite"
  done
)

sign_bundle() {
  if ! codesign --force --sign - "$1" 2>"$stage/sign.log"; then
    cat "$stage/sign.log" >&2
    fail "Could not sign ${1##*/}. Check the error above."
  fi
}

build_launcher() {
  contents="$stage/$app/Contents"
  icons="$stage/S4.iconset"
  mkdir -p "$contents/MacOS" "$contents/Resources" "$contents/Frameworks" "$icons"
  cp src/launcher/Info.plist "$contents/"
  for n in 16 32 128 256 512; do
    sips -z "$n" "$n" src/launcher/S4-MK1.png --out "$icons/icon_${n}x${n}.png" >/dev/null
    sips -z "$((2*n))" "$((2*n))" src/launcher/S4-MK1.png --out "$icons/icon_${n}x${n}@2x.png" >/dev/null
  done
  iconutil -c icns "$icons" -o "$contents/Resources/S4.icns"
  compile -dynamiclib -O1 src/shim/agent_shim.c src/usb/s4usb.c src/audio/usb_playback.c \
    -framework IOKit -framework CoreFoundation -o "$contents/Frameworks/shim.dylib"
  compile -fobjc-arc -O2 src/launcher/launcher.m src/launcher/agent_copy.m src/usb/s4usb.c \
    -framework IOKit -framework Cocoa -framework Security -o "$contents/MacOS/S4Launcher"
  note "[2/4] Signing the launcher without Native Instruments software"
  sign_bundle "$contents/Frameworks/shim.dylib"
  sign_bundle "$stage/$app"
  codesign --verify --deep --strict "$stage/$app"
}

build_driver() {
  contents="$stage/S4MK1.driver/Contents"
  mkdir -p "$contents/MacOS" "$contents/Resources"
  cp src/audio/Info.plist "$contents/"
  compile -fblocks -O2 src/audio/broker.c -o "$contents/Resources/broker"
  compile -fblocks -O2 -Wno-unused-parameter -bundle src/audio/core_audio.c \
    -framework CoreFoundation -framework CoreAudio -o "$contents/MacOS/S4"
  sign_bundle "$stage/S4MK1.driver"
  codesign --verify --strict "$stage/S4MK1.driver"
}

build() (
  mkdir -p build
  if pgrep -x S4Launcher >/dev/null; then fail "Quit S4 MK1 Launcher before rebuilding."; fi
  stage=$(mktemp -d build/.stage.XXXXXX)
  trap 'result=$?; rm -rf "$stage"; if [ "$result" -ne 0 ]; then note "Build stopped. Your previous build and system audio are unchanged." >&2; fi' EXIT
  step "Building in $PWD/build"
  note "[1/4] Creating the launcher and native controller support"
  plutil -lint -s src/launcher/Info.plist src/audio/*.plist
  build_launcher
  note "[3/4] Building the four-channel Core Audio driver"
  build_driver
  note "[4/4] Saving the verified app and driver"
  if [ -n "$(find "$stage" -iname 'NIHardwareAgent*' -print -quit)" ]; then
    fail "Unexpected NIHardwareAgent files in the build. Nothing was published."
  fi
  # Validate existing destinations before replacing any bundle.
  for bundle in "$app" S4MK1.driver; do
    target="build/$bundle"
    [ -e "$target" ] || continue
    [ "$(plutil -extract CFBundleIdentifier raw "$target/Contents/Info.plist")" = \
      "$(plutil -extract CFBundleIdentifier raw "$stage/$bundle/Contents/Info.plist")" ] ||
      fail "Unexpected bundle at $target."
  done

  # Migrate the original launcher only when it belongs to this project.
  legacy="build/S4 MK1 Silicon.app"
  if [ ! -e "build/$app" ] && [ -d "$legacy" ] && [ ! -L "$legacy" ] &&
     [ "$(plutil -extract CFBundleIdentifier raw "$legacy/Contents/Info.plist" 2>/dev/null)" = org.s4mk1.silicon ]; then
    mv "$legacy" "build/$app"
    note "Renamed the app to $app. Update your Dock shortcut if needed."
  fi

  # Preserve the old copies if publication is interrupted.
  trap - EXIT
  for bundle in "$app" S4MK1.driver; do
    target="build/$bundle"
    if [ -e "$target" ]; then mv "$target" "$stage/old-$bundle"; fi
    mv "$stage/$bundle" "$target"
  done
  rm -rf "$stage"
  note "Build complete. You can move build/$app to Applications."
)

# Only this part runs as administrator. The broker runs as the original user.
manage_driver() {
  [ "$(id -u)" -eq 0 ] || fail "Administrator access required."
  if [ -e "$driver" ]; then
    [ "$(plutil -extract CFBundleIdentifier raw "$driver/Contents/Info.plist")" = org.s4mk1.audio ] ||
      fail "Unrecognized driver at $driver."
  fi
  if [ -e "$service" ]; then
    [ "$(plutil -extract Label raw "$service")" = "$label" ] || fail "Unrecognized service."
  fi
  if [ "$1" = remove ]; then
    note "Removing the S4 service and driver"
    if [ -f "$service" ]; then
      launchctl bootout system "$service" || ! launchctl print "system/$label" >/dev/null 2>&1 || fail "Service still running."
      rm "$service"
    fi
    if [ -d "$driver" ]; then
      mv "$driver" "$(mktemp -d /private/tmp/s4-removed.XXXXXX)/"
    fi
  else
    [ "$(id -u "$2")" -ne 0 ] || fail "Run as your regular user."
    case "$1" in
      install) [ ! -e "$driver" ] && [ ! -e "$service" ] || fail "Already installed. Use ./build.sh update." ;;
      update) [ -d "$driver" ] && [ "$(plutil -extract UserName raw "$service")" = "$2" ] ||
        fail "No matching installation for $2." ;;
      *) exit 2 ;;
    esac
    note "Verifying the driver and preparing the audio service"
    staging=$(mktemp -d /private/tmp/s4-install.XXXXXX)
    ditto build/S4MK1.driver "$staging/new"
    chown -R root:wheel "$staging/new"
    chmod -R go-w "$staging/new"
    codesign --verify --strict "$staging/new"
    install -o root -g wheel -m 644 "src/audio/$label.plist" "$staging/new.plist"
    plutil -replace UserName -string "$2" "$staging/new.plist"
    rollback() {
      note "Setup failed. Attempting to restore the previous installation." >&2
      if [ ! -e "$staging/new" ]; then mv "$driver" "$staging/failed.driver"; fi
      if [ ! -e "$staging/new.plist" ]; then mv "$service" "$staging/failed.plist"; fi
      if [ -d "$staging/previous.driver" ]; then mv "$staging/previous.driver" "$driver"; fi
      if [ -f "$staging/previous.plist" ]; then mv "$staging/previous.plist" "$service"; fi
      if [ -f "$service" ]; then launchctl bootstrap system "$service"; fi
    }
    if [ "$1" = update ]; then launchctl bootout system "$service"; fi
    trap rollback EXIT
    if [ "$1" = update ]; then
      mv "$driver" "$staging/previous.driver"
      mv "$service" "$staging/previous.plist"
    fi
    mv "$staging/new" "$driver"
    mv "$staging/new.plist" "$service"
    launchctl bootstrap system "$service"
    trap - EXIT
  fi
  note "Restarting Core Audio"
  killall -TERM coreaudiod || fail "Driver files changed, but Core Audio did not restart. Restart your Mac."
}

if [ "${1:-}" = --system ]; then
  [ "$#" -eq 3 ] || fail "Run ./build.sh --help for the available commands."
  manage_driver "$2" "$3"
  exit
fi

[ "$#" -le 1 ] || fail "Use one command at a time. Run ./build.sh --help for options."
action=${1:-guided}
case "$action" in
  -h|--help|help) usage; exit ;;
  check|build|test|install|update|remove|guided) ;;
  *) usage; fail "Unknown command '$action'." ;;
esac
[ "$(id -u)" -ne 0 ] || fail "Run ./build.sh without sudo. It asks for permission when needed."
step "S4 MK1 Silicon"
if [ "$action" = test ]; then
  run_tests
  step "All five offline tests passed."
  exit
fi

state=$(installation_state)
if [ "$action" != remove ]; then check_environment; fi
case "$state" in
  absent) note "Audio driver not installed."; suggested=install ;;
  installed) note "Audio driver and service installed for this account."; suggested=update ;;
  other) note "The driver belongs to another account. Use the account that installed it."; suggested= ;;
  unknown) fail "Unrecognized files in the S4 installation paths. Check the locations in README.md before making changes." ;;
  incomplete) note "Incomplete installation. Run ./build.sh remove, then ./build.sh install."; suggested= ;;
esac

case "$action:$state" in
  check:*)
    if [ -n "$suggested" ]; then note "To $suggested, run ./build.sh $suggested"; fi
    exit ;;
  remove:absent) note "Nothing to remove."; exit ;;
  install:installed) fail "Already installed. Run ./build.sh update to replace the driver." ;;
  update:absent) fail "Run ./build.sh install first." ;;
  install:other|update:other|remove:other) fail "Switch to the installing account." ;;
  install:incomplete|update:incomplete) exit 1 ;;
  guided:*)
    if [ -t 0 ] && [ -n "$suggested" ] && confirm_change "$suggested"; then
      action=$suggested
    else
      action=build
    fi ;;
  install:*|update:*|remove:*)
    if ! confirm_change "$action"; then note "Cancelled. No changes made."; exit; fi ;;
esac

if [ "$action" != build ]; then check_idle; fi
if [ "$action" != remove ]; then build; fi
if [ "$action" = build ]; then
  note "No system changes. Your launcher is in build/$app"
  if [ -n "$suggested" ]; then note "To $suggested the audio driver, run ./build.sh $suggested"; fi
  exit
fi

step "macOS requires administrator access to $action the S4 driver and audio service."
if [ "$action" = remove ]; then
  note "This removes the S4 audio device from macOS. The launcher app is left untouched."
else
  note "These let Traktor send separate mixes to the S4 Master and headphone outputs."
fi
note "The script will $action these two items in protected system folders."
note "  $driver"
note "  $service"
note "It will then restart Core Audio. Sound will briefly stop across your Mac."
note "If prompted, type your Mac login password and press Return. Nothing appears as you type."
sudo /bin/sh "$PWD/build.sh" --system "$action" "$(id -un)" ||
  fail "Could not complete the $action step. Review the message above and run ./build.sh check."
if [ "$action" = remove ]; then
  step "Driver and service removed. You can delete the launcher and project folder."
else
  step "Ready to play"
  note "Connect and power on the S4. Leave Traktor closed."
  note "Open $PWD/build/$app"
  note "In Traktor choose Traktor Kontrol S4 MK1. Master uses 1–2 and Monitor uses 3–4."
fi
