#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Prepare a local, ad hoc signed package. Official signing uses release.yml.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
build="${1:-$root/build}"
output="${2:-$root/build/packages}"
mkdir -p "$output"
output="$(cd "$output" && pwd)"
version="$(sed -n 's/^project(OpenCiM VERSION \([^ ]*\).*/\1/p' "$root/CMakeLists.txt")"
test "$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build/CMakeCache.txt")" = "$version"
arch="$(lipo -archs "$build/opencim")"
case "$arch" in
  arm64) platform=AppleSilicon ;;
  x86_64) platform=Intel ;;
  *) echo "Expected a single macOS architecture, got: $arch" >&2; exit 1 ;;
esac
for executable in opencim opencim-cli; do
  test "$(lipo -archs "$build/$executable")" = "$arch"
  otool -l "$build/$executable" | awk '/LC_BUILD_VERSION/{found=1} found && /minos/{if ($2 != "15.0") exit 1; ok=1; exit} END {if (!ok) exit 1}'
  "$build/$executable" --help >/dev/null
done
stage="$(mktemp -d "$output/package.XXXXXX")"
trap 'rm -rf "$stage"' EXIT
app="$stage/OpenCiM.app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources" "$stage/third-party-licenses"
cp "$build/opencim" "$build/opencim-cli" "$app/Contents/MacOS/"
cp -R "$root/content" "$app/Contents/Resources/content"
cp "$root/src/app/assets/opencim.icns" "$app/Contents/Resources/OpenCiM.icns"
for notice in SDL DearImGui miniaudio zlib; do
  test -s "$build/third-party-licenses/$notice.txt"
  cp "$build/third-party-licenses/$notice.txt" "$stage/third-party-licenses/"
done
cp "$root/README.md" "$root/LICENSE" "$root/THIRD_PARTY.md" "$root/COMPATIBILITY.md" "$stage/"
extras=(README.md LICENSE THIRD_PARTY.md COMPATIBILITY.md third-party-licenses docs)
mkdir -p "$stage/docs"
cp -R "$root/docs/MODDING.md" "$root/docs/CAMPAIGN-VALIDATION.md" "$root/docs/NATIVE-SAVE-VALIDATION.md" "$root/docs/RELEASE-1.0.0.md" "$root/docs/formats" "$stage/docs/"
if [[ -f "$root/docs/RELEASE-$version.md" ]]; then
  cp "$root/docs/RELEASE-$version.md" "$stage/docs/"
fi
cat > "$app/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleName</key><string>OpenCiM</string>
<key>CFBundleDisplayName</key><string>OpenCiM</string>
<key>CFBundleIdentifier</key><string>io.github.vhsmodding.opencim</string>
<key>CFBundleExecutable</key><string>opencim</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleIconFile</key><string>OpenCiM</string>
<key>CFBundleShortVersionString</key><string>$version</string>
<key>CFBundleVersion</key><string>$version</string>
<key>LSMinimumSystemVersion</key><string>15.0</string>
<key>NSHighResolutionCapable</key><true/>
</dict></plist>
PLIST
plutil -lint "$app/Contents/Info.plist"
xattr -cr "$app"
codesign --force --deep --sign - "$app"
codesign --verify --deep --strict "$app"
archive="$output/OpenCiM-$version-macOS-$platform-local.zip"
# ditto preserves bundle metadata. Add notices beside the application.
ditto -c -k --sequesterRsrc --keepParent "$app" "$archive"
(cd "$stage" && zip -q -r "$archive" "${extras[@]}")
printf '%s\n' "$archive"
