#!/usr/bin/env python3
"""Helper for Intel macOS display rotation (IOKit), brightness, and volume."""
import ctypes
import subprocess
import sys

cg = ctypes.CDLL("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics")
iokit = ctypes.CDLL("/System/Library/Frameworks/IOKit.framework/IOKit")

cg.CGMainDisplayID.restype = ctypes.c_uint32
cg.CGDisplayRotation.argtypes = [ctypes.c_uint32]
cg.CGDisplayRotation.restype = ctypes.c_double
cg.CGDisplayIOServicePort.argtypes = [ctypes.c_uint32]
cg.CGDisplayIOServicePort.restype = ctypes.c_uint32

iokit.IOServiceRequestProbe.argtypes = [ctypes.c_uint32, ctypes.c_uint32]
iokit.IOServiceRequestProbe.restype = ctypes.c_int

K_IOFB_SET_TRANSFORM = 0x00000400
ROT_FLAGS = {
    0:   0x00,  # kIOScaleRotate0
    90:  0x30,  # kIOScaleRotate90  (SwapAxes | InvertX)
    180: 0x60,  # kIOScaleRotate180 (InvertX  | InvertY)
    270: 0x50,  # kIOScaleRotate270 (SwapAxes | InvertY)
}


def get_rotation():
    did = cg.CGMainDisplayID()
    return int(round(cg.CGDisplayRotation(did))) % 360


def set_rotation(target):
    did = cg.CGMainDisplayID()
    if target == "next":
        cur = get_rotation()
        order = [0, 90, 180, 270]
        idx = order.index(cur) if cur in order else 0
        angle = order[(idx + 1) % 4]
    elif target == "get":
        print(get_rotation())
        return
    else:
        angle = int(target) % 360
        if angle not in ROT_FLAGS:
            angle = 0

    port = cg.CGDisplayIOServicePort(did)
    if not port:
        print(f"ERR:no_port:{get_rotation()}")
        sys.exit(1)

    options = K_IOFB_SET_TRANSFORM | (ROT_FLAGS[angle] << 16)
    rc = iokit.IOServiceRequestProbe(port, options)
    if rc != 0:
        print(f"ERR:probe_{rc}:{get_rotation()}")
        sys.exit(1)
    print(angle)


def adjust_brightness(direction):
    did = cg.CGMainDisplayID()
    step = 0.08 if direction == "up" else -0.08
    try:
        ds = ctypes.CDLL("/System/Library/PrivateFrameworks/DisplayServices.framework/DisplayServices")
        ds.DisplayServicesGetBrightness.argtypes = [ctypes.c_uint32, ctypes.POINTER(ctypes.c_float)]
        ds.DisplayServicesGetBrightness.restype = ctypes.c_int
        ds.DisplayServicesSetBrightness.argtypes = [ctypes.c_uint32, ctypes.c_float]
        ds.DisplayServicesSetBrightness.restype = ctypes.c_int

        cur = ctypes.c_float(0.5)
        rc = ds.DisplayServicesGetBrightness(did, ctypes.byref(cur))
        if rc == 0:
            nxt = max(0.05, min(1.0, cur.value + step))
            rc2 = ds.DisplayServicesSetBrightness(did, ctypes.c_float(nxt))
            if rc2 == 0:
                print(f"OK:{nxt:.2f}")
                return
    except Exception:
        pass

    # Fallback: synthetic brightness key (F15 = 113 / F14 = 107)
    keycode = 113 if direction == "up" else 107
    cg.CGEventCreateKeyboardEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint16, ctypes.c_bool]
    cg.CGEventCreateKeyboardEvent.restype = ctypes.c_void_p
    cg.CGEventPost.argtypes = [ctypes.c_uint32, ctypes.c_void_p]
    cf = ctypes.CDLL("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation")
    cf.CFRelease.argtypes = [ctypes.c_void_p]

    for down in (True, False):
        ev = cg.CGEventCreateKeyboardEvent(None, keycode, down)
        if ev:
            cg.CGEventPost(0, ev)
            cf.CFRelease(ev)
    print("OK:key")


def handle_volume(action):
    def osa(expr):
        return subprocess.check_output(
            ["/usr/bin/osascript", "-l", "AppleScript", "-e", expr],
            text=True,
            stderr=subprocess.DEVNULL,
        ).strip()

    try:
        if action == "get":
            vol = osa("output volume of (get volume settings)")
            muted = osa("output muted of (get volume settings)")
            print(f"{vol}:{muted}")
        elif action == "up":
            vol = int(osa("output volume of (get volume settings)"))
            nxt = min(100, vol + 6)
            osa(f"set volume output volume {nxt} without output muted")
            print(f"{nxt}:false")
        elif action == "down":
            vol = int(osa("output volume of (get volume settings)"))
            nxt = max(0, vol - 6)
            osa(f"set volume output volume {nxt} without output muted")
            print(f"{nxt}:false")
        elif action == "mute":
            muted = osa("output muted of (get volume settings)") == "true"
            nxt = "false" if muted else "true"
            osa(f"set volume output muted {nxt}")
            print(f"mute:{nxt}")
    except Exception:
        print("err")


def read_ish_orientation():
    try:
        out = subprocess.check_output(
            ["/usr/sbin/ioreg", "-r", "-c", "IntelISH", "-l", "-w0"],
            text=True,
            stderr=subprocess.DEVNULL,
        )
        import re
        sc = re.search(r'"SampleCount"\s*=\s*(\d+)', out)
        sr = re.search(r'"SuggestedRotation"\s*=\s*(\d+)', out)
        st = re.search(r'"ISHState"\s*=\s*"([^"]+)"', out)
        samples = int(sc.group(1)) if sc else 0
        rot = int(sr.group(1)) if sr else -1
        state = st.group(1) if st else "NONE"
        # Optional user calibration: ~/.fujitsutabbar_rot containing "invert" (swap 90<->270)
        # and/or "flip" (swap 0<->180)
        try:
            import os
            with open(os.path.expanduser("~/.fujitsutabbar_rot")) as f:
                opt = f.read().lower()
            if "invert" in opt and rot in (90, 270):
                rot = 360 - rot
            if "flip" in opt and rot in (0, 180):
                rot = 180 - rot
        except Exception:
            pass
        print(f"{samples}:{rot}:{state}")
    except Exception:
        print("0:-1:ERR")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(1)
    cmd = sys.argv[1]
    arg = sys.argv[2] if len(sys.argv) > 2 else ""
    if cmd == "rotate":
        set_rotation(arg or "next")
    elif cmd == "brightness":
        adjust_brightness(arg or "up")
    elif cmd == "volume":
        handle_volume(arg or "get")
    elif cmd == "ish":
        read_ish_orientation()
