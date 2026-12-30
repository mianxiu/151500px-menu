"""Stable ctypes definitions for repeated Windows observations.

ctypes retains POINTER(T) by type identity. Defining T inside a poll creates
a permanently retained pair on each call. Only share the ABI, never the
contents of a window observation or a process snapshot.
"""
import ctypes
from ctypes import wintypes as W
from functools import lru_cache


class GuiThreadInfo(ctypes.Structure):
    _fields_ = [
        ('cbSize', W.DWORD), ('flags', W.DWORD),
        ('active', W.HWND), ('focus', W.HWND), ('capture', W.HWND),
        ('menu', W.HWND), ('move', W.HWND), ('caret', W.HWND), ('rect', W.RECT),
    ]


def read_gui_thread(user, thread):
    info = GuiThreadInfo(cbSize=ctypes.sizeof(GuiThreadInfo))
    return info if user.GetGUIThreadInfo(thread, ctypes.byref(info)) else None


class ProcessEntry32W(ctypes.Structure):
    _fields_ = [
        ('size', W.DWORD), ('usage', W.DWORD), ('pid', W.DWORD),
        ('heap', ctypes.c_size_t), ('module', W.DWORD), ('threads', W.DWORD),
        ('parent', W.DWORD), ('priority', W.LONG), ('flags', W.DWORD), ('name', W.WCHAR * 260),
    ]


@lru_cache(maxsize=1)
def process_api():
    api = ctypes.WinDLL('kernel32', use_last_error=True)
    api.CreateToolhelp32Snapshot.argtypes = [W.DWORD, W.DWORD]
    api.CreateToolhelp32Snapshot.restype = W.HANDLE
    for method in (api.Process32FirstW, api.Process32NextW):
        method.argtypes = [W.HANDLE, ctypes.POINTER(ProcessEntry32W)]
        method.restype = W.BOOL
    api.CloseHandle.argtypes = [W.HANDLE]
    api.CloseHandle.restype = W.BOOL
    return api, ProcessEntry32W
