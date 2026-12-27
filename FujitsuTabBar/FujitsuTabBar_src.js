ObjC.import("Cocoa");
ObjC.import("AppKit");
ObjC.import("CoreGraphics");
ObjC.import("ApplicationServices");
ObjC.import("stdlib");

function getHelperPath() {
    try {
        var res = ObjC.unwrap($.NSBundle.mainBundle.resourcePath);
        if (res && res.length > 0) {
            var p = res + "/sys_helper.py";
            if ($.NSFileManager.defaultManager.fileExistsAtPath($(p))) {
                return p;
            }
        }
    } catch (e) {}
    return "/Applications/FujitsuTabBar.app/Contents/Resources/sys_helper.py";
}

function getDaemonPath() {
    try {
        var bp = ObjC.unwrap($.NSBundle.mainBundle.bundlePath);
        if (bp && bp.length > 0) {
            var p = bp + "/Contents/MacOS/fujitsu_daemon";
            if ($.NSFileManager.defaultManager.fileExistsAtPath($(p))) {
                return p;
            }
        }
    } catch (e) {}
    return "/Applications/FujitsuTabBar.app/Contents/MacOS/fujitsu_daemon";
}

function startNativeDaemon() {
    try {
        var dp = getDaemonPath();
        if (!$.NSFileManager.defaultManager.fileExistsAtPath($(dp))) return;
        // Terminate any stale instance first
        runTask("/usr/bin/killall", ["fujitsu_daemon"], true);
        var task = $.NSTask.alloc.init;
        task.executableURL = $.NSURL.fileURLWithPath($(dp));
        task.launchAndReturnError($());
        ui.daemonTask = task;
    } catch (e) {}
}

function stopNativeDaemon() {
    try {
        if (ui.daemonTask) {
            ui.daemonTask.terminate;
            ui.daemonTask = null;
        }
        runTask("/usr/bin/killall", ["fujitsu_daemon"], false);
    } catch (e) {}
}

function readIshOrientationFast() {
    // Zero-fork in-memory read of /tmp/fujitsu_ish_rot written by native fujitsu_daemon
    try {
        var s = $.NSString.stringWithContentsOfFileEncodingError($("/tmp/fujitsu_ish_rot"), $.NSUTF8StringEncoding, $());
        if (s && !s.isNil) return ObjC.unwrap(s).trim();
    } catch (e) {}
    return "";
}

// Pure Cocoa NSTask runner (100% safe inside ObjC NSButton callbacks!)
function runTask(bin, args, waitForOutput) {
    try {
        var task = $.NSTask.alloc.init;
        task.executableURL = $.NSURL.fileURLWithPath($(bin));
        var nsArgs = $.NSMutableArray.array;
        for (var i = 0; i < args.length; i++) {
            nsArgs.addObject($(String(args[i])));
        }
        task.arguments = nsArgs;
        var pipe = null;
        if (waitForOutput) {
            pipe = $.NSPipe.pipe;
            task.standardOutput = pipe;
        }
        task.launchAndReturnError($());
        if (waitForOutput) {
            task.waitUntilExit;
            var data = pipe.fileHandleForReading.readDataToEndOfFile;
            var s = $.NSString.alloc.initWithDataEncoding(data, $.NSUTF8StringEncoding);
            return s ? ObjC.unwrap(s).trim() : "";
        }
        return "";
    } catch (e) {
        return "";
    }
}

// CoreGraphics CGEventFlags
var FLAG_SHIFT = 0x00020000;
var FLAG_CTRL  = 0x00040000;
var FLAG_ALT   = 0x00080000;
var FLAG_CMD   = 0x00100000;

// Window style masks
var STYLE_DOCK = (1 << 7);              // NSWindowStyleMaskNonactivatingPanel
var STYLE_KB   = (1 << 7) | (1 << 3);   // NonactivatingPanel | Resizable
var FLOAT_LEVEL = 25;
var JOIN_SPACES = (1 << 0) | (1 << 8) | (1 << 4);

var state = {
    initialized: false,
    shift: false,
    ctrl: false,
    alt: false,
    cmd: false,
    caps: false,
    fnMode: false,
    dockCollapsed: false,
    kbVisible: true,
    dockVisible: true,
    rotation: 0,
    lastTrusted: null,
    kbSizePreset: "M",         // "S" | "M" | "L" (persisted in NSUserDefaults)
    physBtnAction: "keyboard", // "keyboard" | "rotate" | "dock" (persisted)
    autoSwapMacOSK: true,      // Desktop=Fujitsu KB, LockScreen=Mac OSK (persisted)
    autoRotate: true,          // Auto-Rotate via IntelISH.kext (persisted)
    dockSize: "M",             // Button bar size: "S" | "M" | "L" | "XL" (persisted)
    penBtn1Action: "rightclick", // Wacom Pen Side Button 1: rightclick | undo | keyboard | escape
    penBtn2Action: "undo",       // Wacom Pen Side Button 2: undo | rightclick | keyboard | screenshot
    ishPendingRot: -1,
    ishStableCount: 0,
    lastPhysTs: 0
};

var ui = {
    statusItem: null,
    menuItems: {},
    dockPanel: null,
    kbPanel: null,
    kbTitleLbl: null,
    kbHeaderBtns: {},
    kbButtons: [],
    dockToggleKbBtn: null,
    dockRotateBtn: null,
    dockMuteBtn: null,
    dockCollapseBtn: null,
    dockInnerBtns: [],
    dockScroll: null,
    dockDoc: null,
    dockLeftBtn: null,
    dockRightBtn: null,
    axStatusBtn: null,
    axTimer: null,
    daemonTask: null
};

function loadPreferences() {
    try {
        var defs = $.NSUserDefaults.standardUserDefaults;
        var sz = defs.stringForKey($("defaultKeyboardSize"));
        if (sz && !sz.isNil) {
            var s = ObjC.unwrap(sz);
            if (s === "S" || s === "M" || s === "L" || s === "F") state.kbSizePreset = s;
        }
        var ds = defs.stringForKey($("dockSize"));
        if (ds && !ds.isNil) {
            var dss = ObjC.unwrap(ds);
            if (dss === "S" || dss === "M" || dss === "L" || dss === "XL") state.dockSize = dss;
        }
        var p1 = defs.stringForKey($("penBtn1Action"));
        if (p1 && !p1.isNil) state.penBtn1Action = ObjC.unwrap(p1);
        var p2 = defs.stringForKey($("penBtn2Action"));
        if (p2 && !p2.isNil) state.penBtn2Action = ObjC.unwrap(p2);
        var pa = defs.stringForKey($("physBtnAction"));
        if (pa && !pa.isNil) {
            var p = ObjC.unwrap(pa);
            if (p === "keyboard" || p === "rotate" || p === "dock") state.physBtnAction = p;
        }
        var asw = defs.objectForKey($("autoSwapMacOSK"));
        if (asw && !asw.isNil) {
            state.autoSwapMacOSK = !!defs.boolForKey($("autoSwapMacOSK"));
        }
        var arot = defs.objectForKey($("autoRotate"));
        if (arot && !arot.isNil) {
            state.autoRotate = !!defs.boolForKey($("autoRotate"));
        }
    } catch (e) {}
}

function savePreference(key, val) {
    try {
        var defs = $.NSUserDefaults.standardUserDefaults;
        defs.setObjectForKey($(String(val)), $(key));
        defs.synchronize;
    } catch (e) {}
}

function syncPreferenceIndicators() {
    // Highlight active S/M/L button on keyboard header
    if (ui.kbHeaderBtns.sizeS) styleButton(ui.kbHeaderBtns.sizeS, state.kbSizePreset === "S", false);
    if (ui.kbHeaderBtns.sizeM) styleButton(ui.kbHeaderBtns.sizeM, state.kbSizePreset === "M", false);
    if (ui.kbHeaderBtns.sizeL) styleButton(ui.kbHeaderBtns.sizeL, state.kbSizePreset === "L", false);
    if (ui.kbHeaderBtns.sizeF) styleButton(ui.kbHeaderBtns.sizeF, state.kbSizePreset === "F", false);
    if (ui.menuItems.sizeF) ui.menuItems.sizeF.state = (state.kbSizePreset === "F") ? 1 : 0;
    if (ui.menuItems.dockS) ui.menuItems.dockS.state = (state.dockSize === "S") ? 1 : 0;
    if (ui.menuItems.dockM) ui.menuItems.dockM.state = (state.dockSize === "M") ? 1 : 0;
    if (ui.menuItems.dockL) ui.menuItems.dockL.state = (state.dockSize === "L") ? 1 : 0;
    if (ui.menuItems.dockXL) ui.menuItems.dockXL.state = (state.dockSize === "XL") ? 1 : 0;
    if (ui.menuItems.pen1RC) ui.menuItems.pen1RC.state = (state.penBtn1Action === "rightclick") ? 1 : 0;
    if (ui.menuItems.pen1Undo) ui.menuItems.pen1Undo.state = (state.penBtn1Action === "undo") ? 1 : 0;
    if (ui.menuItems.pen1KB) ui.menuItems.pen1KB.state = (state.penBtn1Action === "keyboard") ? 1 : 0;
    if (ui.menuItems.pen2Undo) ui.menuItems.pen2Undo.state = (state.penBtn2Action === "undo") ? 1 : 0;
    if (ui.menuItems.pen2RC) ui.menuItems.pen2RC.state = (state.penBtn2Action === "rightclick") ? 1 : 0;
    if (ui.menuItems.pen2KB) ui.menuItems.pen2KB.state = (state.penBtn2Action === "keyboard") ? 1 : 0;

    // Checkmarks in menu bar
    if (ui.menuItems.sizeS) ui.menuItems.sizeS.state = (state.kbSizePreset === "S") ? 1 : 0;
    if (ui.menuItems.sizeM) ui.menuItems.sizeM.state = (state.kbSizePreset === "M") ? 1 : 0;
    if (ui.menuItems.sizeL) ui.menuItems.sizeL.state = (state.kbSizePreset === "L") ? 1 : 0;
    if (ui.menuItems.physKB) ui.menuItems.physKB.state = (state.physBtnAction === "keyboard") ? 1 : 0;
    if (ui.menuItems.physRot) ui.menuItems.physRot.state = (state.physBtnAction === "rotate") ? 1 : 0;
    if (ui.menuItems.physDock) ui.menuItems.physDock.state = (state.physBtnAction === "dock") ? 1 : 0;
    if (ui.menuItems.autoSwapOSK) ui.menuItems.autoSwapOSK.state = state.autoSwapMacOSK ? 1 : 0;
    if (ui.menuItems.autoRotate) ui.menuItems.autoRotate.state = state.autoRotate ? 1 : 0;
}

var KB_ROWS = [
    [
        { l: "Esc", s: "Esc", f: "Esc", c: 53, w: 1.2 },
        { l: "1", s: "!", f: "F1",  c: 18, fc: 122, w: 1 },
        { l: "2", s: "@", f: "F2",  c: 19, fc: 120, w: 1 },
        { l: "3", s: "#", f: "F3",  c: 20, fc: 99,  w: 1 },
        { l: "4", s: "$", f: "F4",  c: 21, fc: 118, w: 1 },
        { l: "5", s: "%", f: "F5",  c: 23, fc: 96,  w: 1 },
        { l: "6", s: "^", f: "F6",  c: 22, fc: 97,  w: 1 },
        { l: "7", s: "&", f: "F7",  c: 26, fc: 98,  w: 1 },
        { l: "8", s: "*", f: "F8",  c: 28, fc: 100, w: 1 },
        { l: "9", s: "(", f: "F9",  c: 25, fc: 101, w: 1 },
        { l: "0", s: ")", f: "F10", c: 29, fc: 109, w: 1 },
        { l: "-", s: "_", f: "F11", c: 27, fc: 103, w: 1 },
        { l: "=", s: "+", f: "F12", c: 24, fc: 111, w: 1 },
        { l: "⌫", s: "⌫", f: "⌦",  c: 51, fc: 117, w: 1.8 }
    ],
    [
        { l: "Tab", s: "Tab", f: "Tab", c: 48, w: 1.5 },
        { l: "q", s: "Q", c: 12, w: 1 },
        { l: "w", s: "W", c: 13, w: 1 },
        { l: "e", s: "E", c: 14, w: 1 },
        { l: "r", s: "R", c: 15, w: 1 },
        { l: "t", s: "T", c: 17, w: 1 },
        { l: "y", s: "Y", c: 16, w: 1 },
        { l: "u", s: "U", c: 32, w: 1 },
        { l: "i", s: "I", c: 34, w: 1 },
        { l: "o", s: "O", c: 31, w: 1 },
        { l: "p", s: "P", c: 35, w: 1 },
        { l: "[", s: "{", f: "Home", c: 33, fc: 115, w: 1 },
        { l: "]", s: "}", f: "End",  c: 30, fc: 119, w: 1 },
        { l: "\\", s: "|", f: "`",   c: 42, fc: 50,  w: 1.5 }
    ],
    [
        { l: "Caps", s: "Caps", mod: "caps", w: 1.8 },
        { l: "a", s: "A", c: 0,  w: 1 },
        { l: "s", s: "S", c: 1,  w: 1 },
        { l: "d", s: "D", c: 2,  w: 1 },
        { l: "f", s: "F", c: 3,  w: 1 },
        { l: "g", s: "G", c: 5,  w: 1 },
        { l: "h", s: "H", c: 4,  w: 1 },
        { l: "j", s: "J", c: 38, w: 1 },
        { l: "k", s: "K", c: 40, w: 1 },
        { l: "l", s: "L", c: 37, w: 1 },
        { l: ";", s: ":", f: "PgUp", c: 41, fc: 116, w: 1 },
        { l: "'", s: '"', f: "PgDn", c: 39, fc: 121, w: 1 },
        { l: "⏎ Return", s: "⏎ Return", c: 36, w: 2.2 }
    ],
    [
        { l: "⇧ Shift", s: "⇧ Shift", mod: "shift", w: 2.2 },
        { l: "z", s: "Z", c: 6,  w: 1 },
        { l: "x", s: "X", c: 7,  w: 1 },
        { l: "c", s: "C", c: 8,  w: 1 },
        { l: "v", s: "V", c: 9,  w: 1 },
        { l: "b", s: "B", c: 11, w: 1 },
        { l: "n", s: "N", c: 45, w: 1 },
        { l: "m", s: "M", c: 46, w: 1 },
        { l: ",", s: "<", c: 43, w: 1 },
        { l: ".", s: ">", c: 47, w: 1 },
        { l: "/", s: "?", c: 44, w: 1 },
        { l: "↑", s: "↑", c: 126, w: 1.1 },
        { l: "⇧", s: "⇧", mod: "shift", w: 1.7 }
    ],
    [
        { l: "fn",     s: "fn",     mod: "fnMode", w: 1.2 },
        { l: "⌃ Ctrl", s: "⌃ Ctrl", mod: "ctrl",   w: 1.4 },
        { l: "⌥ Opt",  s: "⌥ Opt",  mod: "alt",    w: 1.4 },
        { l: "⌘ Cmd",  s: "⌘ Cmd",  mod: "cmd",    w: 1.5 },
        { l: "Space",  s: "Space",  c: 49,         w: 4.9 },
        { l: "`/~",    s: "~",      c: 50,         w: 1.1 },
        { l: "←",      s: "←",      c: 123,        w: 1.15 },
        { l: "↓",      s: "↓",      c: 125,        w: 1.15 },
        { l: "→",      s: "→",      c: 124,        w: 1.2 }
    ]
];

var flatKeys = [];

function getScreenFrame() {
    var sc = $.NSScreen.mainScreen;
    if (!sc || sc.isNil) {
        sc = $.NSScreen.screens.objectAtIndex(0);
    }
    return sc.visibleFrame;
}

function runHelper(cmd, arg, waitForOutput) {
    return runTask("/usr/bin/python3", [getHelperPath(), cmd, String(arg)], waitForOutput !== false);
}

function postHardwareKey(keyCode, flags) {
    var src = $.CGEventSourceCreate(1); // kCGEventSourceStateHIDSystemState
    var down = $.CGEventCreateKeyboardEvent(src, keyCode, true);
    var up   = $.CGEventCreateKeyboardEvent(src, keyCode, false);
    $.CGEventSetFlags(down, flags);
    $.CGEventSetFlags(up, flags);
    $.CGEventPost(0, down); // kCGHIDEventTap
    $.CGEventPost(0, up);
}

function sendKey(keyCode, extraFlags) {
    var flags = extraFlags || 0;
    if (state.shift || state.caps) flags |= FLAG_SHIFT;
    if (state.ctrl)  flags |= FLAG_CTRL;
    if (state.alt)   flags |= FLAG_ALT;
    if (state.cmd)   flags |= FLAG_CMD;

    postHardwareKey(keyCode, flags);

    if (state.shift || state.ctrl || state.alt || state.cmd) {
        state.shift = false;
        state.ctrl = false;
        state.alt = false;
        state.cmd = false;
        refreshKeyboardVisuals();
    }
}

// Real macOS media keys (NX_SYSDEFINED) -> native volume / brightness HUD pop-up, identical to physical keys
var NX_SOUND_UP = 0, NX_SOUND_DOWN = 1, NX_BRIGHT_UP = 2, NX_BRIGHT_DOWN = 3, NX_MUTE = 7;

function postMediaKey(key) {
    try {
        var seq = [0xa, 0xb]; // key down, key up
        for (var i = 0; i < 2; i++) {
            var fl = seq[i] << 8;
            var ev = $.NSEvent.otherEventWithTypeLocationModifierFlagsTimestampWindowNumberContextSubtypeData1Data2(
                14, $.NSMakePoint(0, 0), fl, 0, 0, $(), 8, (key << 16) | fl, -1
            );
            $.CGEventPost(0, ev.CGEvent);
        }
        return true;
    } catch (e) {
        return false;
    }
}

function scheduleMuteRefresh() {
    $.NSTimer.scheduledTimerWithTimeIntervalTargetSelectorUserInfoRepeats(
        0.45, handler, "refreshMuteVisual:", $(), false
    );
}

function adjustVolume(direction) {
    if (postMediaKey(direction === "up" ? NX_SOUND_UP : NX_SOUND_DOWN)) {
        scheduleMuteRefresh();
        return;
    }
    runHelper("volume", direction, true);
    updateMuteVisual(false);
}

function adjustBrightness(direction) {
    if (postMediaKey(direction === "up" ? NX_BRIGHT_UP : NX_BRIGHT_DOWN)) return;
    runHelper("brightness", direction, false);
}

function toggleMute() {
    if (postMediaKey(NX_MUTE)) {
        scheduleMuteRefresh();
        return;
    }
    var out = runHelper("volume", "mute", true);
    var isMuted = out.indexOf("true") !== -1;
    updateMuteVisual(isMuted);
}

function updateMuteVisual(muted) {
    if (!ui.dockMuteBtn) return;
    ui.dockMuteBtn.title = $(muted ? "🔇" : "🔈");
    styleButton(ui.dockMuteBtn, muted, false);
}

function doRotate(target) {
    var out = runHelper("rotate", target, true);
    var parsed = parseInt(out, 10);
    if (!isNaN(parsed)) {
        state.rotation = parsed;
    } else {
        var cur = parseInt(runHelper("rotate", "get", true), 10);
        if (!isNaN(cur)) state.rotation = cur;
    }
    if (ui.dockRotateBtn) {
        ui.dockRotateBtn.title = $("🔄 " + state.rotation + "°");
    }
    $.NSTimer.scheduledTimerWithTimeIntervalTargetSelectorUserInfoRepeats(
        0.6, handler, "repositionPanels:", $(), false
    );
}

function openAccessibilitySettings() {
    $.NSWorkspace.sharedWorkspace.openURL(
        $.NSURL.URLWithString($("x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility"))
    );
}

function openMacOSAccessibilityKeyboard() {
    runTask("/usr/bin/defaults", ["write", "com.apple.universalaccess", "virtualKeyboardOnOff", "-bool", "true"], true);
    runTask("/usr/bin/open", ["/System/Library/Input Methods/AssistiveControl.app"], false);
}

function hideMacOSAccessibilityKeyboard() {
    runTask("/usr/bin/defaults", ["write", "com.apple.universalaccess", "virtualKeyboardOnOff", "-bool", "false"], true);
    runTask("/usr/bin/killall", ["AssistiveControl"], false);
}

function lockScreenWithMacOSK() {
    if (state.autoSwapMacOSK) {
        openMacOSAccessibilityKeyboard();
        $.NSTimer.scheduledTimerWithTimeIntervalTargetSelectorUserInfoRepeats(
            0.65, handler, "doLockNow:", $(), false
        );
    } else {
        postHardwareKey(12, FLAG_CTRL | FLAG_CMD);
    }
}

function setupLockScreenObservers() {
    try {
        var nc = $.NSDistributedNotificationCenter.defaultCenter;
        nc.addObserverSelectorNameObject(handler, "onScreenLocked:", $("com.apple.screenIsLocked"), $());
        nc.addObserverSelectorNameObject(handler, "onScreenUnlocked:", $("com.apple.screenIsUnlocked"), $());
    } catch (e) {}
}

// Adaptive styling: follows macOS Light/Dark Mode & System Accent Color automatically
function styleButton(btn, active, warnStyle) {
    btn.bordered = true;
    btn.bezelStyle = $.NSBezelStyleRegularSquare;
    if (warnStyle) {
        btn.bezelColor = $.NSColor.systemOrangeColor;
    } else if (active) {
        btn.bezelColor = $.NSColor.controlAccentColor;
    } else {
        btn.bezelColor = $(); // ObjC nil -> native adaptive Light/Dark control bezel
    }
}

function createStyledButton(frame, title, fontSize, tag, actionName) {
    var btn = $.NSButton.alloc.initWithFrame(frame);
    btn.title = $(title);
    btn.font = $.NSFont.systemFontOfSizeWeight(fontSize, $.NSFontWeightMedium);
    btn.tag = tag;
    btn.target = handler;
    btn.action = actionName;
    btn.focusRingType = $.NSFocusRingTypeNone;
    styleButton(btn, false, false);
    return btn;
}

function createAdaptivePanel(frame, styleMask) {
    var panel = $.NSPanel.alloc.initWithContentRectStyleMaskBackingDefer(
        frame,
        styleMask,
        $.NSBackingStoreBuffered,
        false
    );
    // Do NOT force appearance -> inherits macOS Light/Dark Mode live!
    panel.level = FLOAT_LEVEL;
    panel.collectionBehavior = JOIN_SPACES;
    panel.opaque = false;
    panel.backgroundColor = $.NSColor.clearColor;
    panel.hasShadow = true;
    panel.movableByWindowBackground = true;
    panel.hidesOnDeactivate = false;
    panel.becomesKeyOnlyIfNeeded = true;

    var vfx = $.NSVisualEffectView.alloc.initWithFrame($.NSMakeRect(0, 0, frame.size.width, frame.size.height));
    vfx.material = $.NSVisualEffectMaterialPopover; // Adaptive Light & Dark frosted glass
    vfx.blendingMode = $.NSVisualEffectBlendingModeBehindWindow;
    vfx.state = $.NSVisualEffectStateActive;
    vfx.wantsLayer = true;
    vfx.layer.cornerRadius = 14;
    vfx.layer.masksToBounds = true;
    vfx.autoresizingMask = $.NSViewWidthSizable | $.NSViewHeightSizable;
    panel.contentView = vfx;
    return panel;
}

function updateAccessibilityBadge() {
    var trusted = !!$.AXIsProcessTrusted();
    if (!ui.axStatusBtn) return;
    if (trusted) {
        ui.axStatusBtn.title = $("● Aktif");
        styleButton(ui.axStatusBtn, false, false);
        ui.axStatusBtn.toolTip = $("Izin Aksesibilitas aktif — tombol siap digunakan");
    } else {
        ui.axStatusBtn.title = $("⚠ Izinkan Aksesibilitas");
        styleButton(ui.axStatusBtn, false, true);
        ui.axStatusBtn.toolTip = $("Klik untuk membuka Privacy & Security → Accessibility lalu aktifkan FujitsuTabBar");
    }
    state.lastTrusted = trusted;
}

function refreshKeyboardVisuals() {
    var upper = state.shift || state.caps;
    for (var i = 0; i < ui.kbButtons.length; i++) {
        var entry = ui.kbButtons[i];
        var def = entry.def;
        var label = def.l;
        if (state.fnMode && def.f) {
            label = def.f;
        } else if (upper && def.s) {
            label = def.s;
        }
        entry.btn.title = $(label);
        var isActive = def.mod ? !!state[def.mod] : false;
        styleButton(entry.btn, isActive, false);
    }
    updateAccessibilityBadge();
}

function layoutKeyboardControls() {
    if (!ui.kbPanel) return;
    var bounds = ui.kbPanel.contentView.bounds;
    var kbW = bounds.size.width;
    var kbH = bounds.size.height;

    var headerH = Math.max(34, Math.min(44, Math.round(kbH * 0.12)));
    var pad = Math.max(8, Math.min(16, Math.round(kbW * 0.011)));
    var gap = Math.max(4, Math.min(8, Math.round(kbW / 160)));
    var rows = KB_ROWS.length;
    var availH = Math.max(120, kbH - headerH - pad * 2 - (rows - 1) * gap);
    var rowH = availH / rows;
    var innerW = Math.max(300, kbW - pad * 2);
    var baseFont = Math.max(11, Math.min(23, Math.round(Math.min(rowH * 0.36, kbW / 54))));

    // Header layout
    var btnH = Math.max(24, Math.min(30, headerH - 10));
    var hy = kbH - headerH + Math.round((headerH - btnH) / 2);
    if (ui.kbTitleLbl) {
        ui.kbTitleLbl.frame = $.NSMakeRect(pad + 2, hy + 2, Math.max(60, kbW - 480), 20);
    }
    var rx = kbW - pad;
    function placeHeaderBtn(key, w) {
        var b = ui.kbHeaderBtns[key];
        if (!b) return;
        rx -= w;
        b.frame = $.NSMakeRect(rx, hy, w, btnH);
        rx -= 5;
    }
    placeHeaderBtn("close", 30);
    placeHeaderBtn("center", 30);
    placeHeaderBtn("sizeF", 44);
    placeHeaderBtn("sizeL", 28);
    placeHeaderBtn("sizeM", 28);
    placeHeaderBtn("sizeS", 28);
    placeHeaderBtn("osk", 68);
    placeHeaderBtn("ax", 150);

    // Keys grid layout
    var btnIdx = 0;
    for (var r = 0; r < rows; r++) {
        var rowDef = KB_ROWS[r];
        var sumW = 0;
        for (var k = 0; k < rowDef.length; k++) sumW += rowDef[k].w;

        var totalGaps = (rowDef.length - 1) * gap;
        var unitW = (innerW - totalGaps) / sumW;
        var curX = pad;
        var curY = kbH - headerH - pad - (r + 1) * rowH - r * gap;

        for (var k2 = 0; k2 < rowDef.length; k2++) {
            var def = rowDef[k2];
            var kw = def.w * unitW;
            var entry = ui.kbButtons[btnIdx++];
            if (entry) {
                entry.btn.frame = $.NSMakeRect(curX, curY, kw, rowH);
                var fs = def.l.length > 2 ? Math.max(10, baseFont - 3) : baseFont;
                entry.btn.font = $.NSFont.systemFontOfSizeWeight(fs, $.NSFontWeightMedium);
            }
            curX += kw + gap;
        }
    }
}

function resizeKeyboardPreset(preset, persist) {
    if (!ui.kbPanel) return;
    if (preset === "S" || preset === "M" || preset === "L" || preset === "F") {
        state.kbSizePreset = preset;
        if (persist !== false) {
            savePreference("defaultKeyboardSize", preset);
        }
    }
    var sf = getScreenFrame();
    var full = state.kbSizePreset === "F";
    var ratioMap = { S: 0.48, M: 0.62, L: 0.80, F: 1.0 };
    var aspectMap = { S: 0.33, M: 0.315, L: 0.305, F: 0.29 };
    var ratioW = ratioMap[state.kbSizePreset] || 0.62;
    var aspect = aspectMap[state.kbSizePreset] || 0.315;

    var targetW = Math.max(520, Math.round(sf.size.width * ratioW));
    targetW = Math.min(targetW, Math.round(full ? sf.size.width : sf.size.width - 16));

    var targetH = Math.round(targetW * aspect);
    targetH = Math.max(195, Math.min(targetH, Math.round(sf.size.height * 0.46)));

    ui.kbPanel.maxSize = $.NSMakeSize(sf.size.width, Math.round(sf.size.height * 0.65));
    var x = sf.origin.x + Math.round((sf.size.width - targetW) / 2);
    var y = sf.origin.y + (full ? 0 : 12);
    ui.kbPanel.setFrameDisplayAnimate($.NSMakeRect(x, y, targetW, targetH), true, true);
    layoutKeyboardControls();
    syncPreferenceIndicators();
}

function triggerPhysicalFujitsuButton() {
    var now = Date.now();
    if (now - state.lastPhysTs < 200) return;
    state.lastPhysTs = now;
    if (state.physBtnAction === "rotate") {
        doRotate("next");
    } else if (state.physBtnAction === "dock") {
        toggleDockVisible();
    } else {
        toggleKeyboard();
    }
}

function setupPhysicalButtonListener() {
    try {
        // NSEventMaskKeyDown = 1 << 10 = 1024; HID F18 = macOS keyCode 79
        $.NSEvent.addGlobalMonitorForEventsMatchingMaskHandler(1024, function (ev) {
            if (Number(ev.keyCode) === 79) {
                triggerPhysicalFujitsuButton();
            }
        });
        $.NSEvent.addLocalMonitorForEventsMatchingMaskHandler(1024, function (ev) {
            if (Number(ev.keyCode) === 79) {
                triggerPhysicalFujitsuButton();
                return $();
            }
            return ev;
        });
    } catch (e) {}
}

// ---------------- Event & Window Delegate Subclass ----------------

ObjC.registerSubclass({
    name: "FujitsuTabHandler",
    superclass: "NSObject",
    methods: {
        "windowDidResize:": {
            types: ["void", ["id"]],
            implementation: function () {
                layoutKeyboardControls();
                layoutDock();
            }
        },
        "refreshMuteVisual:": {
            types: ["void", ["id"]],
            implementation: function () {
                var volInfo = runHelper("volume", "get", true);
                if (volInfo) updateMuteVisual(volInfo.indexOf("true") !== -1);
            }
        },
        "onScreenChanged:": {
            types: ["void", ["id"]],
            implementation: function () {
                $.NSTimer.scheduledTimerWithTimeIntervalTargetSelectorUserInfoRepeats(
                    0.6, handler, "reapplyLayout:", $(), false
                );
            }
        },
        "reapplyLayout:": {
            types: ["void", ["id"]],
            implementation: function () {
                reapplyLayout();
            }
        },
        "menuDockS:":  { types: ["void", ["id"]], implementation: function () { applyDockSize("S", true); } },
        "menuDockM:":  { types: ["void", ["id"]], implementation: function () { applyDockSize("M", true); } },
        "menuDockL:":  { types: ["void", ["id"]], implementation: function () { applyDockSize("L", true); } },
        "menuDockXL:": { types: ["void", ["id"]], implementation: function () { applyDockSize("XL", true); } },
        "menuSizeF:":  { types: ["void", ["id"]], implementation: function () { resizeKeyboardPreset("F", true); } },
        "onAxTick:": {
            types: ["void", ["id"]],
            implementation: function () {
                var t = !!$.AXIsProcessTrusted();
                if (t !== state.lastTrusted) {
                    updateAccessibilityBadge();
                }
                // Zero-fork IntelISH orientation check (reads /tmp/fujitsu_ish_rot from native fujitsu_daemon)
                if (state.autoRotate) {
                    var info = readIshOrientationFast();
                    if (info) {
                        var parts = info.split(":");
                        var samples = parseInt(parts[0], 10);
                        var targetRot = parseInt(parts[1], 10);
                        if (!isNaN(samples) && samples > 0 && !isNaN(targetRot) && targetRot >= 0) {
                            if (targetRot !== state.rotation) {
                                if (targetRot === state.ishPendingRot) {
                                    state.ishStableCount++;
                                    if (state.ishStableCount >= 2) {
                                        state.ishStableCount = 0;
                                        doRotate(targetRot);
                                    }
                                } else {
                                    state.ishPendingRot = targetRot;
                                    state.ishStableCount = 1;
                                }
                            } else {
                                state.ishPendingRot = -1;
                                state.ishStableCount = 0;
                            }
                        }
                    }
                }
            }
        },
        "onKeyPress:": {
            types: ["void", ["id"]],
            implementation: function (sender) {
                var idx = Number(sender.tag);
                var def = flatKeys[idx];
                if (!def) return;
                if (def.mod) {
                    state[def.mod] = !state[def.mod];
                    refreshKeyboardVisuals();
                    return;
                }
                var code = (state.fnMode && def.fc !== undefined) ? def.fc : def.c;
                sendKey(code, 0);
            }
        },
        "onDockAction:": {
            types: ["void", ["id"]],
            implementation: function (sender) {
                var tag = Number(sender.tag);
                switch (tag) {
                    case 1:  toggleDockCollapse(); break;
                    case 2:  toggleKeyboard(); break;
                    case 3:  doRotate("next"); break;
                    case 4:  adjustVolume("up"); break;
                    case 5:  adjustVolume("down"); break;
                    case 6:  toggleMute(); break;
                    case 7:  adjustBrightness("up"); break;
                    case 8:  adjustBrightness("down"); break;
                    case 9:  postHardwareKey(53, 0); break;                    // Esc
                    case 10: postHardwareKey(8, FLAG_CMD); break;              // Cmd+C
                    case 11: postHardwareKey(9, FLAG_CMD); break;              // Cmd+V
                    case 12: postHardwareKey(6, FLAG_CMD); break;              // Cmd+Z
                    case 13: runTask("/usr/bin/open", ["-a", "Mission Control"], false); break;
                    case 14: postHardwareKey(49, FLAG_CMD); break;             // Spotlight
                    case 15: postHardwareKey(23, FLAG_CMD | FLAG_SHIFT); break;// Screenshot UI
                    case 16: lockScreenWithMacOSK(); break;                    // Lock Screen (+ Mac OSK)
                    case 20: openMacOSAccessibilityKeyboard(); break;
                    case 21: repositionPanelsNow(); break;
                    case 22: hideKeyboard(); break;
                    case 23: openAccessibilitySettings(); break;
                    case 24: resizeKeyboardPreset("S"); break;
                    case 25: resizeKeyboardPreset("M"); break;
                    case 26: resizeKeyboardPreset("L"); break;
                    case 27: resizeKeyboardPreset("F"); break;
                    case 17: cycleDockSize(); break;
                    case 30: scrollDock(-1); break;
                    case 31: scrollDock(1); break;
                }
            }
        },
        "doLockNow:": {
            types: ["void", ["id"]],
            implementation: function () {
                postHardwareKey(12, FLAG_CTRL | FLAG_CMD);
            }
        },
        "onScreenLocked:": {
            types: ["void", ["id"]],
            implementation: function () {
                if (state.autoSwapMacOSK) {
                    openMacOSAccessibilityKeyboard();
                }
            }
        },
        "onScreenUnlocked:": {
            types: ["void", ["id"]],
            implementation: function () {
                if (state.autoSwapMacOSK) {
                    hideMacOSAccessibilityKeyboard();
                }
                if (state.dockVisible && ui.dockPanel) {
                    ui.dockPanel.orderFrontRegardless;
                }
                updateAccessibilityBadge();
            }
        },
        "menuToggleAutoRotate:": {
            types: ["void", ["id"]],
            implementation: function () {
                state.autoRotate = !state.autoRotate;
                try {
                    var defs = $.NSUserDefaults.standardUserDefaults;
                    defs.setBoolForKey(state.autoRotate, $("autoRotate"));
                    defs.synchronize;
                } catch (e) {}
                syncPreferenceIndicators();
            }
        },
        "menuToggleAutoOSK:": {
            types: ["void", ["id"]],
            implementation: function () {
                state.autoSwapMacOSK = !state.autoSwapMacOSK;
                try {
                    var defs = $.NSUserDefaults.standardUserDefaults;
                    defs.setBoolForKey(state.autoSwapMacOSK, $("autoSwapMacOSK"));
                    defs.synchronize;
                } catch (e) {}
                syncPreferenceIndicators();
            }
        },
        "menuToggleKB:":     { types: ["void", ["id"]], implementation: function () { toggleKeyboard(); } },
        "menuToggleDock:":   { types: ["void", ["id"]], implementation: function () { toggleDockVisible(); } },
        "menuSizeS:":        { types: ["void", ["id"]], implementation: function () { resizeKeyboardPreset("S", true); } },
        "menuSizeM:":        { types: ["void", ["id"]], implementation: function () { resizeKeyboardPreset("M", true); } },
        "menuSizeL:":        { types: ["void", ["id"]], implementation: function () { resizeKeyboardPreset("L", true); } },
        "menuPhysKB:":       { types: ["void", ["id"]], implementation: function () { state.physBtnAction = "keyboard"; savePreference("physBtnAction", "keyboard"); syncPreferenceIndicators(); } },
        "menuPhysRot:":      { types: ["void", ["id"]], implementation: function () { state.physBtnAction = "rotate"; savePreference("physBtnAction", "rotate"); syncPreferenceIndicators(); } },
        "menuPhysDock:":     { types: ["void", ["id"]], implementation: function () { state.physBtnAction = "dock"; savePreference("physBtnAction", "dock"); syncPreferenceIndicators(); } },
        "menuPen1RC:":       { types: ["void", ["id"]], implementation: function () { state.penBtn1Action = "rightclick"; savePreference("penBtn1Action", "rightclick"); syncPreferenceIndicators(); } },
        "menuPen1Undo:":     { types: ["void", ["id"]], implementation: function () { state.penBtn1Action = "undo"; savePreference("penBtn1Action", "undo"); syncPreferenceIndicators(); } },
        "menuPen1KB:":       { types: ["void", ["id"]], implementation: function () { state.penBtn1Action = "keyboard"; savePreference("penBtn1Action", "keyboard"); syncPreferenceIndicators(); } },
        "menuPen2Undo:":     { types: ["void", ["id"]], implementation: function () { state.penBtn2Action = "undo"; savePreference("penBtn2Action", "undo"); syncPreferenceIndicators(); } },
        "menuPen2RC:":       { types: ["void", ["id"]], implementation: function () { state.penBtn2Action = "rightclick"; savePreference("penBtn2Action", "rightclick"); syncPreferenceIndicators(); } },
        "menuPen2KB:":       { types: ["void", ["id"]], implementation: function () { state.penBtn2Action = "keyboard"; savePreference("penBtn2Action", "keyboard"); syncPreferenceIndicators(); } },
        "menuRotate0:":      { types: ["void", ["id"]], implementation: function () { doRotate(0); } },
        "menuRotate90:":     { types: ["void", ["id"]], implementation: function () { doRotate(90); } },
        "menuRotate180:":    { types: ["void", ["id"]], implementation: function () { doRotate(180); } },
        "menuRotate270:":    { types: ["void", ["id"]], implementation: function () { doRotate(270); } },
        "menuMacOSK:":       { types: ["void", ["id"]], implementation: function () { openMacOSAccessibilityKeyboard(); } },
        "menuOpenAx:":       { types: ["void", ["id"]], implementation: function () { openAccessibilitySettings(); } },
        "menuReposition:":   { types: ["void", ["id"]], implementation: function () { repositionPanelsNow(); } },
        "repositionPanels:": { types: ["void", ["id"]], implementation: function () { repositionPanelsNow(); } },
        "menuQuit:":         { types: ["void", ["id"]], implementation: function () { stopNativeDaemon(); $.NSApplication.sharedApplication.terminate($()); } }
    }
});

var handler = $.FujitsuTabHandler.alloc.init;

// ---------------- Build Floating Software Button Dock ----------------

var DOCK_SPECS = [
    { tag: 1,  t: "◀",     tip: "Ciutkan / Perluas Bar" },
    { tag: 2,  t: "⌨ KB",  tip: "Buka / Tutup Keyboard Virtual" },
    { tag: 3,  t: "🔄 0°", tip: "Putar Layar (0°/90°/180°/270°)" },
    { tag: 4,  t: "🔊+",   tip: "Volume Naik" },
    { tag: 5,  t: "🔉-",   tip: "Volume Turun" },
    { tag: 6,  t: "🔈",    tip: "Mute / Unmute" },
    { tag: 7,  t: "☀️+",   tip: "Kecerahan Naik" },
    { tag: 8,  t: "🔅-",   tip: "Kecerahan Turun" },
    { tag: 9,  t: "Esc",   tip: "Tombol Escape" },
    { tag: 10, t: "⌘C",    tip: "Salin (Copy)" },
    { tag: 11, t: "⌘V",    tip: "Tempel (Paste)" },
    { tag: 12, t: "⌘Z",    tip: "Undo" },
    { tag: 13, t: "⊞",     tip: "Mission Control" },
    { tag: 14, t: "🔍",    tip: "Spotlight" },
    { tag: 15, t: "📸",    tip: "Screenshot" },
    { tag: 16, t: "🔒",    tip: "Kunci Layar" },
    { tag: 17, t: "A⁺",    tip: "Ganti Ukuran Button Bar (S/M/L/XL)" }
];

var DOCK_SIZES = {
    S:  { w: 54,  h: 38, f: 12 },
    M:  { w: 72,  h: 50, f: 15 },
    L:  { w: 92,  h: 64, f: 19 },
    XL: { w: 116, h: 80, f: 23 }
};
var DOCK_GAP = 5;
var DOCK_PAD = 8;

function dockMetrics() {
    return DOCK_SIZES[state.dockSize] || DOCK_SIZES.M;
}

function dockPanelHeight() {
    return DOCK_PAD * 2 + dockMetrics().h;
}

function dockScrollContentW() {
    var m = dockMetrics();
    var n = ui.dockInnerBtns.length;
    return n * m.w + Math.max(0, n - 1) * DOCK_GAP;
}

// Width needed to show [collapse][<][all buttons][>] without scrolling
function dockFullPanelW() {
    var m = dockMetrics();
    return DOCK_PAD * 2 + m.w + DOCK_GAP + dockScrollContentW();
}

function dockCollapsedW() {
    return DOCK_PAD * 2 + dockMetrics().w;
}

function setDockSizeLimits() {
    if (!ui.dockPanel) return;
    var sf = getScreenFrame();
    var h = dockPanelHeight();
    if (state.dockCollapsed) {
        var cw = dockCollapsedW();
        ui.dockPanel.minSize = $.NSMakeSize(cw, h);
        ui.dockPanel.maxSize = $.NSMakeSize(cw, h);
    } else {
        var m = dockMetrics();
        ui.dockPanel.minSize = $.NSMakeSize(DOCK_PAD * 2 + m.w * 3, h);
        ui.dockPanel.maxSize = $.NSMakeSize(Math.max(300, sf.size.width), h);
    }
}

function layoutDock() {
    if (!ui.dockPanel || !ui.dockScroll || !ui.dockCollapseBtn) return;
    var m = dockMetrics();
    var b = ui.dockPanel.contentView.bounds;
    var W = b.size.width;
    var by = DOCK_PAD;

    ui.dockCollapseBtn.frame = $.NSMakeRect(DOCK_PAD, by, m.w, m.h);
    ui.dockCollapseBtn.font = $.NSFont.systemFontOfSizeWeight(m.f, $.NSFontWeightMedium);

    var fullW = dockScrollContentW();
    // Buttons inside the scrolling document
    ui.dockDoc.frame = $.NSMakeRect(0, 0, fullW, m.h);
    for (var i = 0; i < ui.dockInnerBtns.length; i++) {
        var bt = ui.dockInnerBtns[i];
        bt.frame = $.NSMakeRect(i * (m.w + DOCK_GAP), 0, m.w, m.h);
        bt.font = $.NSFont.systemFontOfSizeWeight(m.f, $.NSFontWeightMedium);
    }

    if (state.dockCollapsed) {
        ui.dockScroll.hidden = true;
        ui.dockLeftBtn.hidden = true;
        ui.dockRightBtn.hidden = true;
        return;
    }

    var startX = DOCK_PAD + m.w + DOCK_GAP;
    var availW = Math.max(40, W - startX - DOCK_PAD);
    var needScroll = fullW > availW;
    var arrowW = Math.round(m.w * 0.6);
    var aw = needScroll ? (arrowW + DOCK_GAP) : 0;

    ui.dockLeftBtn.hidden = !needScroll;
    ui.dockRightBtn.hidden = !needScroll;
    ui.dockLeftBtn.font = $.NSFont.systemFontOfSizeWeight(m.f + 2, $.NSFontWeightBold);
    ui.dockRightBtn.font = $.NSFont.systemFontOfSizeWeight(m.f + 2, $.NSFontWeightBold);
    ui.dockLeftBtn.frame = $.NSMakeRect(startX, by, arrowW, m.h);
    ui.dockRightBtn.frame = $.NSMakeRect(W - DOCK_PAD - arrowW, by, arrowW, m.h);

    var scrollX = startX + aw;
    var scrollW = Math.max(40, availW - 2 * aw);
    ui.dockScroll.hidden = false;
    ui.dockScroll.frame = $.NSMakeRect(scrollX, by, scrollW, m.h);

    // Keep scroll offset inside valid range after resize
    var clip = ui.dockScroll.contentView;
    var vw = clip.bounds.size.width;
    var maxX = Math.max(0, fullW - vw);
    var ox = clip.bounds.origin.x;
    var nx = Math.max(0, Math.min(maxX, ox));
    clip.scrollToPoint($.NSMakePoint(nx, 0));
    ui.dockScroll.reflectScrolledClipView(clip);
}

function scrollDock(dir) {
    if (!ui.dockScroll) return;
    var clip = ui.dockScroll.contentView;
    var vw = clip.bounds.size.width;
    var maxX = Math.max(0, dockScrollContentW() - vw);
    var ox = clip.bounds.origin.x;
    var nx = Math.max(0, Math.min(maxX, ox + dir * vw * 0.7));
    clip.scrollToPoint($.NSMakePoint(nx, 0));
    ui.dockScroll.reflectScrolledClipView(clip);
}

function applyDockSize(preset, persist) {
    if (!ui.dockPanel) return;
    if (preset === "S" || preset === "M" || preset === "L" || preset === "XL") {
        state.dockSize = preset;
        if (persist !== false) savePreference("dockSize", preset);
    }
    var sf = getScreenFrame();
    var h = dockPanelHeight();
    var f = ui.dockPanel.frame;
    var newW;
    if (state.dockCollapsed) {
        newW = dockCollapsedW();
    } else {
        newW = Math.min(dockFullPanelW(), Math.round(sf.size.width - 16));
    }
    var nx = Math.max(sf.origin.x + 8, Math.min(f.origin.x, sf.origin.x + sf.size.width - newW - 8));
    if (persist === false) {
        nx = sf.origin.x + Math.round((sf.size.width - newW) / 2);
    }
    var ny = sf.origin.y + sf.size.height - h - 8;
    setDockSizeLimits();
    ui.dockPanel.setFrameDisplayAnimate($.NSMakeRect(nx, ny, newW, h), true, false);
    layoutDock();
    syncPreferenceIndicators();
}

function cycleDockSize() {
    var order = ["S", "M", "L", "XL"];
    var idx = order.indexOf(state.dockSize);
    applyDockSize(order[(idx + 1) % order.length], true);
}

function reapplyLayout() {
    resizeKeyboardPreset(state.kbSizePreset, false);
    applyDockSize(state.dockSize, false);
    if (state.dockVisible && ui.dockPanel) ui.dockPanel.orderFrontRegardless;
    if (state.kbVisible && ui.kbPanel) ui.kbPanel.orderFrontRegardless;
}

function buildDockPanel() {
    var m = dockMetrics();
    var sf = getScreenFrame();
    var totalH = dockPanelHeight();
    var w = Math.min(dockFullPanelW_Pre(), Math.round(sf.size.width - 16));
    var x = sf.origin.x + (sf.size.width - w) / 2;
    var y = sf.origin.y + sf.size.height - totalH - 8;

    ui.dockPanel = createAdaptivePanel($.NSMakeRect(x, y, w, totalH), STYLE_KB);
    ui.dockPanel.delegate = handler;
    var content = ui.dockPanel.contentView;

    ui.dockInnerBtns = [];
    ui.dockDoc = $.NSView.alloc.initWithFrame($.NSMakeRect(0, 0, 100, m.h));

    ui.dockScroll = $.NSScrollView.alloc.initWithFrame($.NSMakeRect(0, 0, 100, m.h));
    ui.dockScroll.hasHorizontalScroller = false;
    ui.dockScroll.hasVerticalScroller = false;
    ui.dockScroll.drawsBackground = false;
    ui.dockScroll.borderType = 0;
    ui.dockScroll.documentView = ui.dockDoc;

    for (var i = 0; i < DOCK_SPECS.length; i++) {
        var sp = DOCK_SPECS[i];
        var btn = createStyledButton($.NSMakeRect(0, 0, m.w, m.h), sp.t, m.f, sp.tag, "onDockAction:");
        btn.toolTip = $(sp.tip);
        if (sp.tag === 1) {
            content.addSubview(btn);
            ui.dockCollapseBtn = btn;
        } else {
            ui.dockDoc.addSubview(btn);
            ui.dockInnerBtns.push(btn);
        }
        if (sp.tag === 2) ui.dockToggleKbBtn = btn;
        if (sp.tag === 3) ui.dockRotateBtn = btn;
        if (sp.tag === 6) ui.dockMuteBtn = btn;
    }

    ui.dockLeftBtn = createStyledButton($.NSMakeRect(0, 0, 40, m.h), "\u2039", m.f + 2, 30, "onDockAction:");
    ui.dockLeftBtn.toolTip = $("Geser ke kiri");
    ui.dockRightBtn = createStyledButton($.NSMakeRect(0, 0, 40, m.h), "\u203A", m.f + 2, 31, "onDockAction:");
    ui.dockRightBtn.toolTip = $("Geser ke kanan");
    content.addSubview(ui.dockScroll);
    content.addSubview(ui.dockLeftBtn);
    content.addSubview(ui.dockRightBtn);

    setDockSizeLimits();
    layoutDock();

    var rot = parseInt(runHelper("rotate", "get", true), 10);
    if (!isNaN(rot)) {
        state.rotation = rot;
        ui.dockRotateBtn.title = $("\uD83D\uDD04 " + state.rotation + "\u00B0");
    }
    var volInfo = runHelper("volume", "get", true);
    if (volInfo) {
        updateMuteVisual(volInfo.indexOf("true") !== -1);
    }

    styleButton(ui.dockToggleKbBtn, state.kbVisible, false);
    ui.dockPanel.orderFrontRegardless;
}

// Panel width estimate before buttons are created (all DOCK_SPECS except collapse btn)
function dockFullPanelW_Pre() {
    var m = dockMetrics();
    var n = DOCK_SPECS.length - 1;
    return DOCK_PAD * 2 + m.w + DOCK_GAP + n * m.w + (n - 1) * DOCK_GAP;
}

function toggleDockCollapse() {
    state.dockCollapsed = !state.dockCollapsed;
    if (state.dockCollapsed) {
        ui.dockCollapseBtn.title = $("\u25B6 \u2328");
        styleButton(ui.dockCollapseBtn, true, false);
    } else {
        ui.dockCollapseBtn.title = $("\u25C0");
        styleButton(ui.dockCollapseBtn, false, false);
    }
    var f = ui.dockPanel.frame;
    var sf = getScreenFrame();
    var h = dockPanelHeight();
    var newW = state.dockCollapsed ? dockCollapsedW() : Math.min(dockFullPanelW(), Math.round(sf.size.width - 16));
    var nx = Math.max(sf.origin.x + 8, Math.min(f.origin.x, sf.origin.x + sf.size.width - newW - 8));
    // Unlock limits before animating, then re-lock for the new mode
    ui.dockPanel.minSize = $.NSMakeSize(60, h);
    ui.dockPanel.maxSize = $.NSMakeSize(sf.size.width, h);
    ui.dockPanel.setFrameDisplayAnimate($.NSMakeRect(nx, f.origin.y, newW, h), true, false);
    setDockSizeLimits();
    layoutDock();
}

function toggleDockVisible() {
    state.dockVisible = !state.dockVisible;
    if (state.dockVisible) {
        ui.dockPanel.orderFrontRegardless;
    } else {
        ui.dockPanel.orderOut($());
    }
}

// ---------------- Build Resizable Virtual Keyboard Panel ----------------

function buildKeyboardPanel() {
    var sf = getScreenFrame();
    var kbW = Math.min(880, sf.size.width - 20);
    var kbH = 280;
    var x = sf.origin.x + (sf.size.width - kbW) / 2;
    var y = sf.origin.y + 12;

    ui.kbPanel = createAdaptivePanel($.NSMakeRect(x, y, kbW, kbH), STYLE_KB);
    ui.kbPanel.minSize = $.NSMakeSize(520, 195);
    ui.kbPanel.maxSize = $.NSMakeSize(sf.size.width, Math.round(sf.size.height * 0.65));
    ui.kbPanel.delegate = handler;

    var content = ui.kbPanel.contentView;

    ui.kbTitleLbl = $.NSTextField.labelWithString($("⌨ Fujitsu Keyboard  (seret tepi/sudut untuk resize)"));
    ui.kbTitleLbl.textColor = $.NSColor.secondaryLabelColor;
    ui.kbTitleLbl.font = $.NSFont.systemFontOfSizeWeight(11, $.NSFontWeightMedium);
    content.addSubview(ui.kbTitleLbl);

    ui.axStatusBtn = createStyledButton($.NSMakeRect(0, 0, 148, 24), "⚠ Izinkan Aksesibilitas", 11, 23, "onDockAction:");
    ui.kbHeaderBtns.ax = ui.axStatusBtn;
    content.addSubview(ui.axStatusBtn);

    ui.kbHeaderBtns.osk = createStyledButton($.NSMakeRect(0, 0, 66, 24), "Mac OSK", 11, 20, "onDockAction:");
    ui.kbHeaderBtns.osk.toolTip = $("Buka Accessibility Keyboard bawaan macOS");
    content.addSubview(ui.kbHeaderBtns.osk);

    ui.kbHeaderBtns.sizeS = createStyledButton($.NSMakeRect(0, 0, 26, 24), "S", 11, 24, "onDockAction:");
    ui.kbHeaderBtns.sizeS.toolTip = $("Ukuran Kecil");
    content.addSubview(ui.kbHeaderBtns.sizeS);

    ui.kbHeaderBtns.sizeM = createStyledButton($.NSMakeRect(0, 0, 26, 24), "M", 11, 25, "onDockAction:");
    ui.kbHeaderBtns.sizeM.toolTip = $("Ukuran Sedang");
    content.addSubview(ui.kbHeaderBtns.sizeM);

    ui.kbHeaderBtns.sizeL = createStyledButton($.NSMakeRect(0, 0, 26, 24), "L", 11, 26, "onDockAction:");
    ui.kbHeaderBtns.sizeL.toolTip = $("Ukuran Besar");
    content.addSubview(ui.kbHeaderBtns.sizeL);

    ui.kbHeaderBtns.sizeF = createStyledButton($.NSMakeRect(0, 0, 42, 24), "100%", 10, 27, "onDockAction:");
    ui.kbHeaderBtns.sizeF.toolTip = $("Lebar Penuh 100% Layar");
    content.addSubview(ui.kbHeaderBtns.sizeF);

    ui.kbHeaderBtns.center = createStyledButton($.NSMakeRect(0, 0, 28, 24), "⌖", 12, 21, "onDockAction:");
    ui.kbHeaderBtns.center.toolTip = $("Tengahkan Posisi");
    content.addSubview(ui.kbHeaderBtns.center);

    ui.kbHeaderBtns.close = createStyledButton($.NSMakeRect(0, 0, 28, 24), "✕", 11, 22, "onDockAction:");
    content.addSubview(ui.kbHeaderBtns.close);

    flatKeys = [];
    ui.kbButtons = [];
    for (var r = 0; r < KB_ROWS.length; r++) {
        var rowDef = KB_ROWS[r];
        for (var k = 0; k < rowDef.length; k++) {
            var def = rowDef[k];
            var tag = flatKeys.length;
            flatKeys.push(def);
            var btn = createStyledButton($.NSMakeRect(0, 0, 40, 40), def.l, 13, tag, "onKeyPress:");
            content.addSubview(btn);
            ui.kbButtons.push({ btn: btn, def: def });
        }
    }

    layoutKeyboardControls();
    resizeKeyboardPreset(state.kbSizePreset, false);
    refreshKeyboardVisuals();
    syncPreferenceIndicators();
    if (state.kbVisible) {
        ui.kbPanel.orderFrontRegardless;
    }
}

function toggleKeyboard() {
    state.kbVisible = !state.kbVisible;
    if (state.kbVisible) {
        refreshKeyboardVisuals();
        ui.kbPanel.orderFrontRegardless;
    } else {
        ui.kbPanel.orderOut($());
    }
    if (ui.dockToggleKbBtn) {
        styleButton(ui.dockToggleKbBtn, state.kbVisible, false);
    }
}

function hideKeyboard() {
    state.kbVisible = false;
    ui.kbPanel.orderOut($());
    if (ui.dockToggleKbBtn) styleButton(ui.dockToggleKbBtn, false, false);
}

function repositionPanelsNow() {
    var sf = getScreenFrame();
    if (ui.dockPanel) {
        var df = ui.dockPanel.frame;
        var dx = sf.origin.x + Math.max(8, (sf.size.width - df.size.width) / 2);
        var dy = sf.origin.y + sf.size.height - df.size.height - 8;
        ui.dockPanel.setFrameOrigin($.NSMakePoint(dx, dy));
    }
    if (ui.kbPanel) {
        var kf = ui.kbPanel.frame;
        var nw = Math.min(kf.size.width, sf.size.width - 16);
        var nh = Math.min(kf.size.height, sf.size.height - 90);
        var kx = sf.origin.x + (sf.size.width - nw) / 2;
        var ky = sf.origin.y + 12;
        ui.kbPanel.setFrameDisplayAnimate($.NSMakeRect(kx, ky, nw, nh), true, true);
        layoutKeyboardControls();
    }
}

// ---------------- Menu Bar Status Item ----------------

function buildStatusMenu() {
    var statusBar = $.NSStatusBar.systemStatusBar;
    ui.statusItem = statusBar.statusItemWithLength($.NSVariableStatusItemLength);
    ui.statusItem.button.title = $("⌨ FJ");

    var menu = $.NSMenu.alloc.init;
    function addItem(title, sel, key) {
        var it = $.NSMenuItem.alloc.initWithTitleActionKeyEquivalent($(title), sel, $(""));
        it.target = handler;
        menu.addItem(it);
        if (key) ui.menuItems[key] = it;
        return it;
    }

    addItem("Toggle Virtual Keyboard", "menuToggleKB:");
    addItem("Toggle Software Button Bar", "menuToggleDock:");
    menu.addItem($.NSMenuItem.separatorItem);
    addItem("Default Ukuran Keyboard: Kecil (48%)", "menuSizeS:", "sizeS");
    addItem("Default Ukuran Keyboard: Sedang (62%)", "menuSizeM:", "sizeM");
    addItem("Default Ukuran Keyboard: Besar (80%)", "menuSizeL:", "sizeL");
    addItem("Default Ukuran Keyboard: Penuh (100%)", "menuSizeF:", "sizeF");
    menu.addItem($.NSMenuItem.separatorItem);
    addItem("Ukuran Button Bar: Kecil", "menuDockS:", "dockS");
    addItem("Ukuran Button Bar: Sedang", "menuDockM:", "dockM");
    addItem("Ukuran Button Bar: Besar", "menuDockL:", "dockL");
    addItem("Ukuran Button Bar: Sangat Besar", "menuDockXL:", "dockXL");
    menu.addItem($.NSMenuItem.separatorItem);
    addItem("Tombol Fisik Fujitsu → Toggle Keyboard", "menuPhysKB:", "physKB");
    addItem("Tombol Fisik Fujitsu → Putar Layar (+90°)", "menuPhysRot:", "physRot");
    addItem("Tombol Fisik Fujitsu → Toggle Button Bar", "menuPhysDock:", "physDock");
    menu.addItem($.NSMenuItem.separatorItem);
    addItem("Tombol Pen 1 → Klik Kanan", "menuPen1RC:", "pen1RC");
    addItem("Tombol Pen 1 → Undo (⌘Z)", "menuPen1Undo:", "pen1Undo");
    addItem("Tombol Pen 1 → Toggle Keyboard", "menuPen1KB:", "pen1KB");
    addItem("Tombol Pen 2 → Undo (⌘Z)", "menuPen2Undo:", "pen2Undo");
    addItem("Tombol Pen 2 → Klik Kanan", "menuPen2RC:", "pen2RC");
    addItem("Tombol Pen 2 → Toggle Keyboard", "menuPen2KB:", "pen2KB");
    menu.addItem($.NSMenuItem.separatorItem);
    addItem("Auto-Rotate Otomatis (Intel ISH)", "menuToggleAutoRotate:", "autoRotate");
    addItem("Rotasi 0° (Landscape)", "menuRotate0:");
    addItem("Rotasi 90° (Portrait)", "menuRotate90:");
    addItem("Rotasi 180° (Terbalik)", "menuRotate180:");
    addItem("Rotasi 270° (Portrait Balik)", "menuRotate270:");
    menu.addItem($.NSMenuItem.separatorItem);
    addItem("Tengahkan Posisi Panel", "menuReposition:");
    addItem("Auto-Ganti Mac OSK (Lock=OSK, Desktop=Fujitsu)", "menuToggleAutoOSK:", "autoSwapOSK");
    addItem("Buka macOS Accessibility Keyboard", "menuMacOSK:");
    addItem("Buka Pengaturan Izin Aksesibilitas...", "menuOpenAx:");
    menu.addItem($.NSMenuItem.separatorItem);
    addItem("Keluar FujitsuTabBar", "menuQuit:");

    ui.statusItem.menu = menu;
}

function initApp() {
    if (state.initialized) return;
    state.initialized = true;

    loadPreferences();

    var nsApp = $.NSApplication.sharedApplication;
    nsApp.setActivationPolicy($.NSApplicationActivationPolicyAccessory);

    buildStatusMenu();
    buildDockPanel();
    buildKeyboardPanel();
    syncPreferenceIndicators();
    setupPhysicalButtonListener();
    setupLockScreenObservers();
    startNativeDaemon();
    try {
        $.NSNotificationCenter.defaultCenter.addObserverSelectorNameObject(
            handler, "onScreenChanged:", $("NSApplicationDidChangeScreenParametersNotification"), $()
        );
    } catch (e) {}
    // Re-apply saved default sizes once the display has settled after login / wake
    $.NSTimer.scheduledTimerWithTimeIntervalTargetSelectorUserInfoRepeats(1.0, handler, "reapplyLayout:", $(), false);
    $.NSTimer.scheduledTimerWithTimeIntervalTargetSelectorUserInfoRepeats(4.0, handler, "reapplyLayout:", $(), false);

    // Right after login, replace Mac OSK with Fujitsu Virtual Keyboard automatically
    if (state.autoSwapMacOSK) {
        hideMacOSAccessibilityKeyboard();
    }

    // Poll Accessibility trust & IntelISH Auto-Rotate every 1.0s
    ui.axTimer = $.NSTimer.scheduledTimerWithTimeIntervalTargetSelectorUserInfoRepeats(
        1.0, handler, "onAxTick:", $(), true
    );
}

// Stay-open applet entry points (used by osacompile -s Mach-O binary)
function run() {
    initApp();
}

function reopen() {
    initApp();
    state.dockVisible = true;
    ui.dockPanel.orderFrontRegardless;
    state.kbVisible = true;
    refreshKeyboardVisuals();
    ui.kbPanel.orderFrontRegardless;
}
