#!/usr/bin/env bash
# Builds FritzMonitor.app for Apple silicon and Intel Macs, runs the tests, and zips
# the app as a release needs it. Used by GitHub Actions; needs CMake and full Xcode.
#
# Usage: src/macos/build-release.sh [OUTPUT_DIR] [CMAKE_OPTION...]
#        (default: dist/macos)
set -euo pipefail

repo_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
output_dir="${1:-"$repo_dir/dist/macos"}"
[ $# -eq 0 ] || shift
mkdir -p "$output_dir"

cmake -S "$repo_dir" -B "$output_dir/build" -DCMAKE_BUILD_TYPE=Release \
    "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64" "$@"
cmake --build "$output_dir/build" --parallel
ctest --test-dir "$output_dir/build" --output-on-failure

app="$output_dir/build/FritzMonitor.app"
codesign --verify --deep --strict --verbose "$app"
lipo "$app/Contents/MacOS/FritzMonitor" -verify_arch arm64 x86_64
version="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleVersion' "$app/Contents/Info.plist")"
zip="$output_dir/FritzMonitor-$version-macos.zip"
rm -f "$zip"
# ditto keeps the framework's symlinks, which the signature covers.
ditto -c -k --sequesterRsrc --keepParent "$app" "$zip"
echo "Wrote $zip"
