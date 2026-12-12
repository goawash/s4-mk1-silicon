#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
cd "$(dirname "$0")"

agent="/Library/Application Support/Native Instruments/Hardware/NIHardwareAgent.app"
app="S4 MK1 Silicon.app"
driver=/Library/Audio/Plug-Ins/HAL/S4MK1.driver
label=org.s4mk1.playback
service=/Library/LaunchDaemons/$label.plist

fail() { echo "$*" >&2; exit 1; }

check_environment() {
  [ "$(uname -m)" = arm64 ] || fail "Use an Apple Silicon Mac and a native Terminal."
  xcode-select -p >/dev/null 2>&1 || fail "Run xcode-select --install first."
  [ -x "$agent/Contents/MacOS/NIHardwareAgent" ] || fail "NIHardwareAgent is missing. See README.md."
  echo "macOS $(sw_vers -productVersion), NIHardwareAgent $(plutil -extract CFBundleShortVersionString raw "$agent/Contents/Info.plist")"
  csrutil status
  if ! ioreg -p IOUSB -w0 | grep -q 'Traktor Kontrol S4@'; then
    echo "S4 is offline. You can still build and install."
  fi
}

compile() { clang -arch arm64 -Wall -Wextra -Werror "$@"; }

run_tests() (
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
  compile -fobjc-arc -O2 src/launcher/launcher.m src/usb/s4usb.c \
    -framework IOKit -framework Cocoa -o "$contents/MacOS/S4Launcher"
  codesign --force --sign - "$contents/Frameworks/shim.dylib"
  codesign --force --sign - "$stage/$app"
  codesign --verify --deep --strict "$stage/$app"
}

build_driver() {
  contents="$stage/S4MK1.driver/Contents"
  mkdir -p "$contents/MacOS" "$contents/Resources"
  cp src/audio/Info.plist "$contents/"
  compile -fblocks -O2 src/audio/broker.c -o "$contents/Resources/broker"
  compile -fblocks -O2 -Wno-unused-parameter -bundle src/audio/core_audio.c \
    -framework CoreFoundation -framework CoreAudio -o "$contents/MacOS/S4"
  codesign --force --sign - "$stage/S4MK1.driver"
  codesign --verify --strict "$stage/S4MK1.driver"
}

build() (
  check_environment
  mkdir -p build/agent
  if pgrep -x S4Launcher >/dev/null; then fail "Quit Traktor and S4 MK1 Silicon before rebuilding."; fi
  stage=$(mktemp -d build/.stage.XXXXXX)
  trap 'rm -rf "$stage"' EXIT
  plutil -lint src/launcher/Info.plist src/audio/*.plist
  build_launcher
  build_driver
  ditto "$agent" "$stage/NIHardwareAgent.app"
  codesign --force --sign - "$stage/NIHardwareAgent.app"
  codesign --verify --strict "$stage/NIHardwareAgent.app"

  # Validate existing destinations before replacing any bundle.
  for bundle in "$app" S4MK1.driver agent/NIHardwareAgent.app; do
    target="build/$bundle"
    [ -e "$target" ] || continue
    [ "$(plutil -extract CFBundleIdentifier raw "$target/Contents/Info.plist")" = \
      "$(plutil -extract CFBundleIdentifier raw "$stage/${bundle##*/}/Contents/Info.plist")" ] ||
      fail "Unexpected bundle at $target."
  done

  # Preserve the old copies if publication is interrupted.
  trap - EXIT
  for bundle in "$app" S4MK1.driver agent/NIHardwareAgent.app; do
    target="build/$bundle"
    name=${bundle##*/}
    if [ -e "$target" ]; then mv "$target" "$stage/old-$name"; fi
    mv "$stage/$name" "$target"
  done
  rm -rf "$stage"
  echo "Built build/$app"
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
    staging=$(mktemp -d /private/tmp/s4-install.XXXXXX)
    ditto build/S4MK1.driver "$staging/new"
    chown -R root:wheel "$staging/new"
    chmod -R go-w "$staging/new"
    codesign --verify --strict "$staging/new"
    install -o root -g wheel -m 644 "src/audio/$label.plist" "$staging/new.plist"
    plutil -replace UserName -string "$2" "$staging/new.plist"
    rollback() {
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
  killall -TERM coreaudiod
}

if [ "${1:-}" = --system ]; then
  manage_driver "$2" "$3"
  exit
fi
[ "$(id -u)" -ne 0 ] || fail "Run ./build.sh without sudo."
case "${1:-build}" in
  test) run_tests; exit ;;
  check) check_environment; exit ;;
  build) build; exit ;;
  install|update) build ;;
  remove) ;;
  *) fail "Usage: ./build.sh [check|test|build|install|update|remove]" ;;
esac
echo "Administrator access is required. Core Audio will restart."
sudo "$PWD/build.sh" --system "$1" "$(id -un)"
