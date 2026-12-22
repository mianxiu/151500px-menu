"""Read-only Photoshop panel detection. Never called from a low-level hook."""
import ctypes
from ctypes import wintypes as W
import threading
import time
import logging
import re
import unicodedata
from .photoshop_windows import workspace_root

LABELS = {'generic': '通用操作', 'canvas': '画布', 'layers': '图层', 'home': 'Photoshop 首页',
          'text': '输入控件'}
PANEL_IDS = {'generic': 0, 'canvas': 1, 'layers': 2, 'text': 3, 'home': 4}
# Native IDs measured together on the real Layers palette. These distinguish
# the blend/filter selectors and opacity/fill inputs from similar palettes;
# counts or empty localized labels alone must never enable layer operations.
LAYER_CONTROLS = frozenset({('PSViewC',0), ('ComboBox',2490), ('ComboBox',2493),
                            ('Edit',6093), ('Edit',6097), ('ScrollBar',6098)})
# Photoshop 24.0.1 also instantiates this complete signature after a fresh launch.
LAYER_CONTROLS_RESTARTED_PS24 = frozenset({('PSViewC',0), ('ComboBox',2490), ('ComboBox',2493),
                                            ('Edit',6037), ('Edit',6038), ('ScrollBar',6039)})
# Complete identity from the user's PS 25.5.1 diagnostic. Keep signatures
# separate: mixing IDs from different palettes/versions must not match.
LAYER_CONTROLS_PS25 = frozenset({('PSViewC',0), ('ComboBox',2490), ('ComboBox',2493),
                               ('Edit',6092), ('Edit',6093), ('ScrollBar',6094)})
LAYER_SIGNATURES = (LAYER_CONTROLS,LAYER_CONTROLS_RESTARTED_PS24,LAYER_CONTROLS_PS25)


def panel_flags(panel, context=False, hold=False):
    # Reserve bit 5 for Home without changing the existing input/layout bits.
    return (PANEL_IDS[panel['kind']] & 3) | (32 if panel['kind'] == 'home' else 0) | (int(bool(panel.get('input_focused'))) << 2) | (int(context) << 3) | (int(hold) << 4)


def panel_label(text):
    # Native localized labels can contain full-width punctuation, access keys,
    # nonbreaking spaces or directional marks. Match labels, never substrings.
    text = unicodedata.normalize('NFKC', text)
    text = ''.join(c for c in text if unicodedata.category(c) != 'Cf')
    text = re.sub(r'\(&?[A-Za-z]\)', '', text).replace('&', '')
    return ''.join(text.split()).rstrip(':').casefold()


def classify_chain(chain, layer_labels=(), layer_controls=()):
    """Nearest control first; require multiple layer-specific controls."""
    classes = [item[0] for item in chain]
    if classes and classes[0] in ('Edit', 'RichEdit20W', 'RichEdit50W', 'ComboBox'):
        return 'text'
    if 'OWL.WelcomeScreenView' in classes:
        return 'home'
    if 'OWL.Document' in classes:
        return 'canvas'
    labels = {panel_label(text) for text in layer_labels}
    if 'OWL.Palette' in classes and (
        {'fill', 'lock', 'opacity'} <= labels or
        {'填充', '锁定', '不透明度'} <= labels or
        any(signature <= set(layer_controls) for signature in LAYER_SIGNATURES)
    ):
        return 'layers'
    return 'generic'


class PanelContext:
    def __init__(self, gui):
        self.gui = gui
        self.lock = threading.Lock()
        self.read_serial = 0
        self.click_revision = 0
        self.clicked = None
        self.previous_focus = None
        self.current = self.result('generic', 'fallback')
        self.topology_scope = None
        self.topology = {}

    @staticmethod
    def result(kind, source, hwnd=0):
        return {'kind': kind, 'label': LABELS[kind], 'source': source, 'hwnd': hwnd}

    def record_click(self, hwnd, root):
        # A click is the active editor in Photoshop even when OWL keeps the
        # keyboard focus on its document view. Never use mouse hover as focus.
        with self.lock:
            self.click_revision += 1
            self.clicked = (hwnd, workspace_root(self.gui, root) or root)
            self.previous_focus = None
            self.topology.clear()

    def _child_topology(self, root, parent, classes, *, cached=True):
        gui=self.gui
        scope=(gui.GetForegroundWindow(),root) if cached else None
        now=time.monotonic()
        if cached:
            with self.lock:
                if scope!=self.topology_scope:
                    self.topology_scope=scope
                    self.topology.clear()
                revision=self.click_revision
                entry=self.topology.get((parent,classes))
                if entry and now<entry[0]:
                    return entry[1]
        children=[]
        def collect(hwnd, _):
            if gui.GetClassName(hwnd) in classes:
                children.append(hwnd)
        gui.EnumChildWindows(parent,collect,None)
        if cached:
            with self.lock:
                if scope==self.topology_scope and revision==self.click_revision:
                    if len(self.topology)>=8:
                        self.topology.clear()
                    # A focus or click change expires topology immediately.
                    # A short bound covers same-window keyboard layout changes.
                    self.topology[parent,classes]=(now+.15,tuple(children))
        return children

    def _palette_children(self, root, palette, classes, *, cached=True):
        gui=self.gui
        for child in self._child_topology(root,palette,classes,cached=cached):
            if not gui.IsWindow(child) or not gui.IsWindowVisible(child):
                continue
            parent, seen = gui.GetParent(child), set()
            while parent and parent != palette and parent not in seen and len(seen)<32:
                seen.add(parent)
                if gui.GetClassName(parent)=='OWL.Palette':
                    break
                parent=gui.GetParent(parent)
            if parent==palette:
                yield child,gui.GetClassName(child)

    def describe(self, hwnd, root):
        gui = self.gui
        root = workspace_root(gui, root) or root
        if not hwnd or not gui.IsWindow(hwnd):
            return 'generic'
        chain, palette, seen = [], None, set()
        while hwnd and hwnd != root and hwnd not in seen and len(chain) < 32:
            seen.add(hwnd)
            name = gui.GetClassName(hwnd)
            chain.append((name, ''))
            if name == 'OWL.Palette' and palette is None:
                palette = hwnd
            # A floating dock is owned by Photoshop but its parent is the
            # desktop. Validate that owner via the same workspace gate as
            # hover/focus; never accept an arbitrary owned modal dialog.
            if name == 'OWL.Dock' and workspace_root(gui, hwnd) == root:
                hwnd = root
                break
            hwnd = gui.GetParent(hwnd)
        if hwnd != root:
            return 'generic'
        labels, controls = [], []
        if palette and chain[0][0] not in ('Edit','RichEdit20W','RichEdit50W','ComboBox'):
            classes=('Static','ComboBox','Edit','ScrollBar','PSViewC')
            for child,name in self._palette_children(root,palette,classes):
                if name=='Static':
                    labels.append(gui.GetWindowText(child))
                elif name in classes:
                    controls.append((name,gui.GetDlgCtrlID(child)))
        return classify_chain(chain, labels, controls)

    def focus_window(self, root):
        import win32process
        class Info(ctypes.Structure):
            _fields_ = [('cbSize', W.DWORD), ('flags', W.DWORD),
                        ('hwndActive', W.HWND), ('hwndFocus', W.HWND),
                        ('hwndCapture', W.HWND), ('hwndMenuOwner', W.HWND),
                        ('hwndMoveSize', W.HWND), ('hwndCaret', W.HWND),
                        ('rcCaret', W.RECT)]
        info = Info(cbSize=ctypes.sizeof(Info))
        user = ctypes.WinDLL('user32', use_last_error=True)
        user.GetGUIThreadInfo.argtypes = [W.DWORD, ctypes.POINTER(Info)]
        user.GetGUIThreadInfo.restype = W.BOOL
        thread = win32process.GetWindowThreadProcessId(root)[0]
        return info.hwndFocus if user.GetGUIThreadInfo(thread, ctypes.byref(info)) else 0

    def layer_list_window(self, hwnd, root):
        """Freeze only the verified Layers list, outside any input callback."""
        gui=self.gui
        if self.describe(hwnd,root)!='layers':return 0
        palette=hwnd
        for _ in range(32):
            if not palette or palette==root:return 0
            if gui.GetClassName(palette)=='OWL.Palette':break
            palette=gui.GetParent(palette)
        else:return 0
        found=[]
        def collect(child,_):
            if (gui.GetClassName(child)!='PSViewC' or gui.GetDlgCtrlID(child)!=0
                    or not gui.IsWindowVisible(child)):return
            parent=gui.GetParent(child)
            for _ in range(32):
                if parent==palette:found.append(child);return
                if not parent or gui.GetClassName(parent)=='OWL.Palette':return
                parent=gui.GetParent(parent)
        gui.EnumChildWindows(palette,collect,None)
        return found[0] if len(found)==1 else 0

    def docked_layer_list_window(self, root):
        candidates=[]
        def collect(child,_):
            if (self.gui.GetClassName(child)=='PSViewC' and self.gui.IsWindowVisible(child)
                    and self.gui.GetDlgCtrlID(child)==0):
                candidates.append(child)
        self.gui.EnumChildWindows(root,collect,None)
        matches=[child for child in candidates if self.layer_list_window(child,root)==child]
        return matches[0] if len(matches)==1 else 0

    def home_visible(self, root, *, cached=False):
        window_class='OWL.WelcomeScreenView'
        for hwnd in self._child_topology(root,root,(window_class,),cached=cached):
            if (self.gui.IsChild(root,hwnd) and self.gui.GetClassName(hwnd)==window_class and
                    self.gui.IsWindowVisible(hwnd)):
                left,top,right,bottom=self.gui.GetWindowRect(hwnd)
                if right>left and bottom>top:
                    return True
        return False

    def _floating_layers_hover(self, hwnd, root):
        # Photoshop 24.0.1's undocked Layers list uses a FrameDrawer root.
        # This is solely a read-only hover classification, not a workspace.
        import win32process

        gui=self.gui
        if gui.GetForegroundWindow()!=root or not gui.IsWindow(hwnd):
            return False
        frame=gui.GetAncestor(hwnd,2)
        if not frame or gui.GetClassName(frame)!='OWL.FrameDrawer' or gui.GetAncestor(frame,3)!=root:
            return False
        pid=win32process.GetWindowThreadProcessId(root)[1]
        if not pid:
            return False

        def owned_visible(window, name):
            return (window and gui.IsWindow(window) and gui.GetClassName(window)==name and
                    not gui.IsIconic(window) and gui.IsWindowVisible(window) and gui.IsWindowEnabled(window) and
                    win32process.GetWindowThreadProcessId(window)[1]==pid)

        if not owned_visible(hwnd,'PSViewC') or gui.GetDlgCtrlID(hwnd)!=0:
            return False
        palette=gui.GetParent(hwnd)
        if not owned_visible(palette,'OWL.Palette'):
            return False
        tabs=gui.GetParent(palette)
        if not owned_visible(tabs,'OWL.TabGroup') or gui.GetParent(tabs)!=frame or not owned_visible(frame,'OWL.FrameDrawer'):
            return False
        shadow=gui.GetParent(frame)
        if not owned_visible(shadow,'OWL.ShadowView') or gui.GetParent(shadow)!=root or not owned_visible(root,'Photoshop'):
            return False

        classes=('PSViewC','ComboBox','Edit','ScrollBar')
        controls={(name,gui.GetDlgCtrlID(child))
                  for child,name in self._palette_children(root,palette,classes,cached=False)
                  if name in classes and gui.GetAncestor(child,2)==frame and
                  win32process.GetWindowThreadProcessId(child)[1]==pid}
        chain=(hwnd,palette,tabs,frame,shadow)
        return (LAYER_CONTROLS <= controls and gui.GetForegroundWindow()==root and
                gui.GetAncestor(hwnd,2)==frame and gui.GetAncestor(frame,3)==root and
                tuple(gui.GetParent(window) for window in chain)==(palette,tabs,frame,shadow,root) and
                owned_visible(hwnd,'PSViewC') and owned_visible(frame,'OWL.FrameDrawer') and
                owned_visible(root,'Photoshop'))

    def hover_window(self, root):
        import pywintypes
        import win32api
        user = ctypes.WinDLL('user32', use_last_error=True)
        user.SetThreadDpiAwarenessContext.argtypes = [W.HANDLE]
        user.SetThreadDpiAwarenessContext.restype = W.HANDLE
        previous = user.SetThreadDpiAwarenessContext(W.HANDLE(-4))
        try:
            hwnd = self.gui.WindowFromPoint(win32api.GetCursorPos())
            if hwnd:
                root=workspace_root(self.gui,root) or root
                if workspace_root(self.gui,hwnd)==root:
                    return hwnd,self.describe(hwnd,root)
                # Keep the strict result with the hit instead of asking the
                # generic classifier to infer a floating palette from labels.
                try:
                    if (self._floating_layers_hover(hwnd,root) and
                            self.gui.WindowFromPoint(win32api.GetCursorPos())==hwnd):
                        return hwnd,'layers'
                except (OSError,pywintypes.error):
                    # The floating hierarchy can disappear between Win32 reads.
                    pass
            return 0,None
        finally:
            if previous:
                user.SetThreadDpiAwarenessContext(previous)

    def snapshot(self, root, accept=None):
        """Fresh native reads never hold the state lock or serialize opening.

        A newer reader/click fences late background publication. The caller
        still receives its own fresh read; no old cached eligibility is used.
        """
        for attempt in range(2):
            with self.lock:
                self.read_serial += 1
                serial,revision=self.read_serial,self.click_revision
                clicked,previous=self.clicked,self.previous_focus
            try:
                value,clicked,focus=self._read_snapshot(root,clicked,previous)
            except Exception:
                logging.debug('Panel context unavailable', exc_info=True)
                value,clicked,focus=self.result('generic','fallback'),clicked,previous
            with self.lock:
                if revision!=self.click_revision:continue
                if serial==self.read_serial and (accept is None or accept()):
                    self.current=value
                    self.clicked,self.previous_focus=clicked,focus
                return dict(value)
        # Repeated click changes cannot safely identify the editor. Fail
        # closed for this invocation; the next fresh snapshot can recover.
        return {**self.result('generic','changed'),'input_focused':True}

    def _read_snapshot(self, root, clicked, previous_focus):
        root = workspace_root(self.gui, root) or root
        focus = self.focus_window(root)
        focused = self.describe(focus, root)
        if previous_focus is not None and focus != previous_focus and focused != 'generic':
            clicked = None
        kind, source, hwnd = focused, 'keyboard-focus', focus
        if clicked and clicked[1] == root and self.gui.IsWindow(clicked[0]):
            clicked_kind = self.describe(clicked[0], root)
            # Inputs with real keyboard focus win; otherwise the last clicked
            # editor is more informative than OWL's retained document focus.
            if focused != 'text':
                kind, source, hwnd = clicked_kind, 'last-click', clicked[0]
        hovered, hovered_kind = self.hover_window(root)
        # Tab can finish the edit without moving the pointer. Its old
        # numeric field no longer owns keyboard focus.
        if (hovered and hovered_kind=='text' and focused=='layers' and
                self.gui.GetParent(hovered)==focus and self.gui.GetClassName(hovered)=='Edit' and
                self.gui.GetDlgCtrlID(hovered) in (6093,6097,6092,6037,6038)):
            kind,source,hwnd=focused,'keyboard-focus',focus
        elif hovered:
            kind, source, hwnd = hovered_kind, 'hover', hovered
        # Home can be shown even with documents open, and floating palettes
        # can remain above it. Visible Home wins over retained editor context.
        if kind != 'text' and self.home_visible(root,cached=True):
            kind, source = 'home', 'visible-home'
        if kind == 'generic':
            source = 'fallback'
        value = self.result(kind, source, hwnd or 0)
        value['input_focused'] = focused == 'text'
        return value,clicked,focus
