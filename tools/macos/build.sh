#!/bin/bash
# Build a local, ad-hoc signed Mac app. Run from any directory.
set -euo pipefail
cd "$(dirname "$0")/../.."
if [[ $# -gt 1 || (${1:-} != "" && ${1:-} != --cli-only) ]]; then
    echo "Usage: tools/macos/build.sh [--cli-only]" >&2
    exit 2
fi
if [[ $(uname -s) != Darwin ]]; then
    echo "Run this build on macOS with Rust and Xcode Command Line Tools." >&2
    exit 1
fi
build="$PWD/artifacts/macos-build"
app="$PWD/artifacts/macos/Z7II Tools.app"
bin="$PWD/artifacts/macos/bin"
contents="$app/Contents"
mkdir -p "$build" "$bin"
export MACOSX_DEPLOYMENT_TARGET=13.0
# Stripping build-time proc macros can leave a misaligned Mach-O string pool
# on macOS 27. This setting doesn't change the shipped executable profiles.
export CARGO_PROFILE_RELEASE_BUILD_OVERRIDE_STRIP=none

helper() {
    cargo build --release --locked --manifest-path "tools/$1/Cargo.toml" \
        --target-dir "$build/rust" --bin "$2"
    install -m 755 "$build/rust/release/$2" "$bin/$2"
    codesign --force --sign - "$bin/$2"
    codesign --verify --strict "$bin/$2"
    commands+=("$bin/$2")
}
commands=()
helper build-master build-master
helper cube_to_lut cube-to-lut
helper parsek_nefx parsek-nefx
helper ibis_nefx_repair ibis-nefx-repair
helper zrv_cinemadng zrv-cinemadng
echo "$bin"
if [[ ${1:-} == --cli-only ]]; then exit 0; fi

release="releases/latest"
(cd "$release" && shasum -a 256 -c SHA256SUMS)
version=$(cat "$release/VERSION")
[[ "$version" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Expected a stable module release" >&2; exit 1; }
mkdir -p "$contents/MacOS" "$contents/Helpers" "$contents/Resources/Card"
install -m 755 "${commands[@]}" "$contents/Helpers/"
install -m 644 "$release"/{Z72APP.BIN,Z72MAIN.BIN,Z72SLV.BIN,Z72SMAIN.BIN,Z72NPCAL.BIN,SHA256SUMS,VERSION} "$contents/Resources/Card/"
install -m 644 LICENSE releases/menu-font-license.txt "$contents/Resources/"
plutil -lint tools/macos/zh-Hans.lproj/Localizable.strings
mkdir -p "$contents/Resources/zh-Hans.lproj"
install -m 644 tools/macos/zh-Hans.lproj/Localizable.strings "$contents/Resources/zh-Hans.lproj/"
cp tools/macos/Info.plist "$contents/Info.plist"
plutil -replace CFBundleShortVersionString -string "${version#v}" "$contents/Info.plist"
xcrun swift -module-cache-path "$build/modules" tools/macos/support/icon.swift \
    tools/macos/AppIcon.svg "$build/AppIcon.iconset"
iconutil -c icns -o "$contents/Resources/AppIcon.icns" "$build/AppIcon.iconset"
xcrun swiftc -parse-as-library -O -module-cache-path "$build/modules" \
    -target "$(uname -m)-apple-macosx$MACOSX_DEPLOYMENT_TARGET" \
    tools/macos/*.swift -o "$contents/MacOS/Z7IITools"
codesign --force --sign - "$app"
codesign --verify --deep --strict "$app"
echo "$app"
