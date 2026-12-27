#!/bin/zsh
set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
SRC_APP="$SCRIPT_DIR/../Prebuilt/FujitsuTabBar.app"
DST_APP="/Applications/FujitsuTabBar.app"
AGENT_DIR="$HOME/Library/LaunchAgents"
AGENT_PLIST="$AGENT_DIR/com.fujitsu.tabbar.plist"

# Quit any running instance cleanly
osascript -e 'tell application "FujitsuTabBar" to quit' 2>/dev/null || true
sleep 0.5

# Install canonical copy into /Applications
rm -rf "$DST_APP"
cp -R "$SRC_APP" "$DST_APP"
codesign --verify --deep --strict "$DST_APP"

# Create LaunchAgent so FujitsuTabBar starts automatically right after login/restart
mkdir -p "$AGENT_DIR"
cat > "$AGENT_PLIST" << 'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>Label</key>
    <string>com.fujitsu.tabbar</string>
    <key>ProgramArguments</key>
    <array>
        <string>/Applications/FujitsuTabBar.app/Contents/MacOS/applet</string>
    </array>
    <key>RunAtLoad</key>
    <true/>
    <key>KeepAlive</key>
    <dict>
        <key>SuccessfulExit</key>
        <false/>
    </dict>
    <key>ProcessType</key>
    <string>Interactive</string>
</dict>
</plist>
EOF

plutil -lint "$AGENT_PLIST"

# Reload LaunchAgent immediately
launchctl bootout "gui/$(id -u)" "$AGENT_PLIST" 2>/dev/null || true
launchctl bootstrap "gui/$(id -u)" "$AGENT_PLIST"

echo "OK: /Applications/FujitsuTabBar.app terpasang & auto-start LaunchAgent aktif!"
