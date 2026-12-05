#!/bin/sh
# Build "LUT Converter.app" (drag-and-drop .cube -> FUJIMOD/LUTS/LUT<n>.BIN) with the Xcode command-line tools.
#   sh tools/lut/mac/build_app.sh [OUT_DIR]     (default: build/mac)
# The app is signed ad hoc (no developer identity). First launch: right-click the app, Open.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-build/mac}
APP="$OUT/LUT Converter.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
swiftc -O -swift-version 5 -target arm64-apple-macos13 -o "$OUT/LUTConverter-arm64" \
    -file-prefix-map "$HERE=." "$HERE/LUTConverter.swift"
swiftc -O -swift-version 5 -target x86_64-apple-macos13 -o "$OUT/LUTConverter-x86_64" \
    -file-prefix-map "$HERE=." "$HERE/LUTConverter.swift"
lipo -create -output "$APP/Contents/MacOS/LUTConverter" "$OUT/LUTConverter-arm64" "$OUT/LUTConverter-x86_64"
rm -f "$OUT/LUTConverter-arm64" "$OUT/LUTConverter-x86_64"
cp "$HERE/AppIcon.icns" "$APP/Contents/Resources/AppIcon.icns"   # made by make_icon.py
cat > "$APP/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleName</key><string>LUT Converter</string>
    <key>CFBundleDisplayName</key><string>LUT Converter</string>
    <key>CFBundleIdentifier</key><string>local.mods.lutconverter</string>
    <key>CFBundleExecutable</key><string>LUTConverter</string>
    <key>CFBundleIconFile</key><string>AppIcon</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleShortVersionString</key><string>1.0</string>
    <key>CFBundleVersion</key><string>1</string>
    <key>LSMinimumSystemVersion</key><string>13.0</string>
    <key>NSHighResolutionCapable</key><true/>
    <key>NSPrincipalClass</key><string>NSApplication</string>
</dict>
</plist>
PLIST
codesign --force --sign - "$APP" >/dev/null
echo "built: $APP"
