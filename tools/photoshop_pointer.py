"""Move-only helper for foreground Photoshop acceptance tests (physical pixels)."""


def absolute(pixel, origin, extent):
    """Aim at the centre of the pixel on the entire virtual desktop."""
    if not 0 <= pixel - origin < extent <= 65536:
        raise ValueError("unreachable desktop pixel")
    return ((pixel - origin) * 65536 + 32768) // extent


def crossing(source, destination, target):
    """Use a short step across one shared edge. Never sweep through a third app."""
    if source == destination:
        return []
    x, y = target
    for axis, along in ((0, y), (1, x)):
        other = 1 - axis
        if not (max(source[other], destination[other]) + 2 <= along <
                min(source[other + 2], destination[other + 2]) - 2):
            continue
        if source[axis + 2] == destination[axis]:
            start, direction = destination[axis], 1
        elif source[axis] == destination[axis + 2]:
            start, direction = destination[axis + 2] - 1, -1
        else:
            continue
        return [(v, y) if axis == 0 else (x, v)
                for v in (start - 8 * direction, start + 2 * direction)]
    raise ValueError("no safe shared edge at the requested coordinate")


def move_to(target, *, foreground, allowed, mouse, desktop, monitor, send, clip, pause):
    """The caller has already verified the session, test document and HWNDs.

    Only cross a seam inside the verified workspace. Never clear ClipCursor,
    retry an action or fall back to a posted click when the landing is wrong.
    """
    def check(point):
        if not foreground() or not allowed(point):
            raise RuntimeError(f"unexpected foreground, button down or window at {point}")

    def move(previous, point):
        check(point)
        if mouse() != previous or clip() not in (desktop, monitor(previous)):
            raise RuntimeError("pointer moved or desktop confinement changed")
        send(absolute(point[0], desktop[0], desktop[2] - desktop[0]),
             absolute(point[1], desktop[1], desktop[3] - desktop[1]))
        pause()
        actual = mouse()
        check(actual)
        return actual

    check(target)
    previous = mouse()
    dest = monitor(target)
    # A shortcut may have already warped the OS pointer without a mouse
    # sample. In that case the first sample can be confined to the old
    # monitor. Only recover a verified edge, before any button is sent.
    if previous == target:
        previous = move(previous, target)
        if previous != target:
            bounds = monitor(previous)
            x, y = previous
            horizontal = x in (bounds[0], bounds[2] - 1) and abs(y - target[1]) <= 32
            vertical = y in (bounds[1], bounds[3] - 1) and abs(x - target[0]) <= 32
            if clip() != bounds or not (horizontal or vertical):
                raise RuntimeError(f"pointer moved away from {target} to {previous}")
            if bounds == dest:
                # Repeating the warp coordinate can be coalesced. Move
                # inside the new screen first so the mapper sees a new point.
                inset = ((x + (2 if x == bounds[0] else -2), target[1]) if horizontal else
                         (target[0], y + (2 if y == bounds[1] else -2)))
                if inset == target or move(previous, inset) != inset or clip() != desktop:
                    raise RuntimeError("destination edge still confined")
                previous = inset
        elif clip() == desktop:
            return
    steps = crossing(monitor(previous), dest, target)
    for point in steps:
        check(point)
    for index, point in enumerate([*steps, target]):
        actual = move(previous, point)
        if steps and index == 1:
            # Monitor mapping can change the parallel coordinate on entry.
            if monitor(actual) != dest or max(abs(a - b) for a, b in zip(point, actual)) > 32:
                raise RuntimeError(f"unexpected seam landing {actual}")
        elif actual != point:
            raise RuntimeError(f"wanted {point}, landed at {actual}")
        previous = actual
    if clip() != desktop or mouse() != target:
        raise RuntimeError("pointer still clipped or displaced")
    check(target)


def move_in_photoshop(target, owner, menu=None, panel=None):
    """Use in a per-monitor-aware test after validating Photoshop and MenuHost."""
    import ctypes
    import time
    from ctypes import wintypes

    import win32api as api
    import win32gui as gui
    import win32process as process

    if gui.GetClassName(owner) != "Photoshop":
        raise RuntimeError("expected the verified Photoshop main window")
    windows = {owner}
    if menu:
        windows.add(menu)
    if panel:
        if (gui.GetAncestor(panel, 3) != owner or not gui.IsWindowVisible(panel) or
                process.GetWindowThreadProcessId(panel)[1] != process.GetWindowThreadProcessId(owner)[1]):
            raise RuntimeError("unexpected Photoshop panel")
        windows.add(panel)
    front = gui.GetForegroundWindow()
    hit = gui.WindowFromPoint(target)

    def active():
        return (front in windows and gui.GetForegroundWindow() == front and
                gui.IsWindowEnabled(front) and gui.WindowFromPoint(target) == hit and
                not any(api.GetAsyncKeyState(k) & 0x8000 for k in (1, 2, 4, 5, 6)))

    def allowed(point):
        hwnd = gui.WindowFromPoint(point)
        return hwnd and any(hwnd == w or gui.IsChild(w, hwnd) for w in windows)

    def clip():
        rc = wintypes.RECT()
        if not ctypes.windll.user32.GetClipCursor(ctypes.byref(rc)):
            raise RuntimeError("cursor confinement unavailable")
        return rc.left, rc.top, rc.right, rc.bottom

    x, y, w, h = (api.GetSystemMetrics(i) for i in range(76, 80))
    move_to(target, foreground=active, allowed=allowed, mouse=api.GetCursorPos,
            desktop=(x, y, x + w, y + h), clip=clip,
            monitor=lambda pt: api.GetMonitorInfo(api.MonitorFromPoint(pt, 0))["Monitor"],
            send=lambda dx, dy: api.mouse_event(0xC001, dx, dy, 0, 0),
            pause=lambda: time.sleep(.016))
