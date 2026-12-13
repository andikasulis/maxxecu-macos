# Sourced by install.sh. (Same as in link-ecu-macos.)
#
# make_app APP_PATH BUNDLE_ID ICNS BODY
# Writes a minimal macOS app bundle whose executable is a zsh script running
# BODY (already-quoted shell lines). It has no Dock icon (LSUIElement): it
# starts the launcher in the background and exits; Wine shows its own window.
# Double-click it, or find it with Spotlight / Launchpad.
make_app() {
    local app=$1 id=$2 icns=$3 body=$4 name=${1:t:r}
    local contents=$app/Contents
    rm -rf "$app"
    mkdir -p "$contents/MacOS" "$contents/Resources"
    {
        print -r -- '#!/bin/zsh'
        print -r -- "# $name launcher, created by maxxecu-macos"
        print -r -- "$body"
    } >"$contents/MacOS/launch"
    chmod +x "$contents/MacOS/launch"
    [[ -f $icns ]] && cp "$icns" "$contents/Resources/app.icns"
    cat >"$contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleExecutable</key><string>launch</string>
  <key>CFBundleIdentifier</key><string>$id</string>
  <key>CFBundleName</key><string>${name//&/&amp;}</string>
  <key>CFBundleDisplayName</key><string>${name//&/&amp;}</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>1.0</string>
  <key>CFBundleIconFile</key><string>app</string>
  <key>LSUIElement</key><true/>
</dict>
</plist>
EOF
    # Let Spotlight and Launchpad pick it up right away.
    /System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister \
        -f "$app" >/dev/null 2>&1 || true
}

