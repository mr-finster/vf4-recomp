#!/bin/sh
# Builds the Mac download: build/package/VirtuaFighter4Recomp-mac.zip with the app (Apple silicon and Intel, macOS 11+,
# ad-hoc signed: players open it once from System Settings > Privacy & Security), README.txt and LICENSES.txt.
# As VF3 Recomp's tools/mac/package.sh. Nothing from the ROMs goes in it: the player chooses their own sets at the
# first launch, and the icon is drawn from scratch (tools/release/make_icon.py).
#   tools/mac/package.sh                      (VF4_VERSION=v0.1.0 for a release: the menu's footer and the app's)
set -e
cd "$(dirname "$0")/../.."
VERSION=${VF4_VERSION:-$(git describe --tags --always --dirty 2>/dev/null || echo dev)}
export VF4_VERSION=$VERSION
NAME="Virtua Fighter 4 Recomp"
# (its own folder, made again each time: never build/release, where the app may be played from with its saves beside it)
OUT=${VF4_PACKAGE_OUT:-build/package}   # (VF4_PACKAGE_OUT: another folder, a check's, the one played from left alone)
APP="$OUT/$NAME.app"
# (nor any folder with more in it than a package: the app played from there has its saves and settings beside it, and
# they'd go with the old package)
MORE=$(/bin/ls -A "$OUT" 2>/dev/null | /usr/bin/grep -vxE "$NAME\.app|pkg|VirtuaFighter4Recomp-mac.*\.zip|README\.txt|LICENSES\.txt|\.DS_Store" | head -5 | tr '\n' ' ' || true)
[ -z "$MORE" ] || { echo "package.sh: $OUT has more in it than a package ($MORE): not touched. Name another folder with VF4_PACKAGE_OUT" >&2; exit 1; }
tools/mac/build_release.sh
rm -rf "$OUT" && mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources/assets"
cp build/rel/bin/vf4play "$APP/Contents/MacOS/$NAME"
strip -S -x "$APP/Contents/MacOS/$NAME"   # (no debug info: it holds the build's own paths)
cp -R assets/ui assets/fonts "$APP/Contents/Resources/assets/"
cp assets/icon/VF4.icns "$APP/Contents/Resources/VF4.icns"
cat > "$APP/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleName</key><string>$NAME</string>
	<key>CFBundleDisplayName</key><string>$NAME</string>
	<key>CFBundleExecutable</key><string>$NAME</string>
	<key>CFBundleIdentifier</key><string>recomp.vf4.unofficial</string>
	<key>CFBundlePackageType</key><string>APPL</string>
	<key>CFBundleIconFile</key><string>VF4</string>
	<key>CFBundleShortVersionString</key><string>$VERSION</string>
	<key>CFBundleVersion</key><string>$VERSION</string>
	<key>LSMinimumSystemVersion</key><string>${VF4_MACOS_MIN:-11.0}</string>
	<key>NSHighResolutionCapable</key><true/>
	<key>LSApplicationCategoryType</key><string>public.app-category.arcade-games</string>
	<key>GCSupportsControllerUserInteraction</key><true/>
	<key>NSLocalNetworkUsageDescription</key><string>Online play: to host a match or join one on your network.</string>
	<key>CFBundleURLTypes</key><array><dict>
		<key>CFBundleURLName</key><string>recomp.vf4.unofficial.room</string>
		<key>CFBundleURLSchemes</key><array><string>vf4recomp</string></array>
	</dict></array>
</dict>
</plist>
PLIST
plutil -lint "$APP/Contents/Info.plist"
codesign --force --deep -s - "$APP"
codesign --verify --strict "$APP"
cp tools/release/README.txt "$OUT/README.txt"
tools/release/licenses.sh "$OUT/LICENSES.txt"
# one zip holding the app folder and the two text files
(cd "$OUT" && rm -f VirtuaFighter4Recomp-mac.zip && mkdir -p "pkg/$NAME" && \
 cp -R "$NAME.app" README.txt LICENSES.txt "pkg/$NAME"/ && \
 ditto -c -k --norsrc --keepParent "pkg/$NAME" VirtuaFighter4Recomp-mac.zip && rm -rf pkg)
# (the version is in the program: the menu's footer shows it)
unzip -p "$OUT/VirtuaFighter4Recomp-mac.zip" | grep -ac -- "$VERSION" >/dev/null || { echo "the zip's program isn't $VERSION's" >&2; exit 1; }
ls -la "$OUT"
