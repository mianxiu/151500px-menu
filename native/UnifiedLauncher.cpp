// Unified single-EXE launcher for 151500px-menu.
// Dispatches --hotkey-host and --menu-host directly to pure C++ DLLs with zero
// Python overhead, while running the frozen Python backend in-process under the
// same 151500px-menu.exe image so Windows Task Manager groups all child
// processes into one expandable entry with the application icon.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>

#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

namespace {

void writeStderr(const std::string& text) {
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (!err || err == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(err, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}

std::wstring modulePath() {
    std::wstring buf(512, L'\0');
    for (;;) {
        DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) return {};
        if (len < buf.size() - 1) {
            buf.resize(len);
            return buf;
        }
        if (buf.size() >= 32768) {
            buf.resize(len);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

std::wstring parentDir(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

bool fileExists(const std::wstring& path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::string wideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring findPythonDll(const std::wstring& internalDir) {
    const std::wstring preferred = internalDir + L"\\python311.dll";
    if (fileExists(preferred)) return preferred;
    WIN32_FIND_DATAW fd{};
    HANDLE find = FindFirstFileW((internalDir + L"\\python3*.dll").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return {};
    std::wstring matched;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring name(fd.cFileName);
        if (_wcsicmp(name.c_str(), L"python3.dll") == 0) continue;
        matched = internalDir + L"\\" + name;
        break;
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    return matched;
}

std::wstring locateNativeDll(const std::wstring& exeDir, const std::wstring& internalDir, const wchar_t* filename) {
    const std::wstring primary = internalDir + L"\\native\\" + filename;
    if (fileExists(primary)) return primary;
    const std::wstring fallback = exeDir + L"\\native\\" + filename;
    if (fileExists(fallback)) return fallback;
    return primary;
}

template <typename Fn>
Fn loadProc(HMODULE mod, const char* name) {
    return reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(mod, name)));
}

int runHotkeyHost(const std::wstring& exeDir, const std::wstring& internalDir, int argc, wchar_t** argv) {
    using EntryFn = int(__cdecl*)(int, char**);
    const std::wstring dllPath = locateNativeDll(exeDir, internalDir, L"HotkeyHost.dll");
    HMODULE mod = LoadLibraryW(dllPath.c_str());
    if (!mod) {
        writeStderr("Failed to load HotkeyHost.dll: " + wideToUtf8(dllPath) + "\n");
        return 126;
    }
    auto entry = loadProc<EntryFn>(mod, "RunHotkeyHost");
    if (!entry) {
        writeStderr("HotkeyHost.dll missing RunHotkeyHost export\n");
        return 127;
    }
    std::vector<std::string> storage;
    storage.reserve(static_cast<size_t>(argc));
    storage.push_back(wideToUtf8(argv[0]));
    for (int i = 2; i < argc; ++i) {
        storage.push_back(wideToUtf8(argv[i]));
    }
    std::vector<char*> subArgv;
    subArgv.reserve(storage.size() + 1);
    for (auto& s : storage) subArgv.push_back(s.data());
    subArgv.push_back(nullptr);
    return entry(static_cast<int>(storage.size()), subArgv.data());
}

int runMenuHost(const std::wstring& exeDir, const std::wstring& internalDir, int argc, wchar_t** argv) {
    using EntryFn = int(__cdecl*)(int, wchar_t**);
    const std::wstring dllPath = locateNativeDll(exeDir, internalDir, L"MenuHost.dll");
    HMODULE mod = LoadLibraryW(dllPath.c_str());
    if (!mod) {
        writeStderr("Failed to load MenuHost.dll: " + wideToUtf8(dllPath) + "\n");
        return 126;
    }
    auto entry = loadProc<EntryFn>(mod, "RunMenuHostW");
    if (!entry) {
        writeStderr("MenuHost.dll missing RunMenuHostW export\n");
        return 127;
    }
    std::vector<wchar_t*> subArgv;
    subArgv.reserve(static_cast<size_t>(argc));
    subArgv.push_back(argv[0]);
    for (int i = 2; i < argc; ++i) {
        subArgv.push_back(argv[i]);
    }
    return entry(static_cast<int>(subArgv.size()), subArgv.data());
}

struct PyObject;

int runPythonBackend(const std::wstring& exePath, const std::wstring& internalDir, int argc, wchar_t** argv) {
    SetDllDirectoryW(internalDir.c_str());
    const std::wstring pyDllPath = findPythonDll(internalDir);
    if (pyDllPath.empty()) {
        writeStderr("Missing Python runtime DLL in _internal\n");
        return 126;
    }
    HMODULE py = LoadLibraryW(pyDllPath.c_str());
    if (!py) {
        writeStderr("Failed to load Python runtime DLL: " + wideToUtf8(pyDllPath) + "\n");
        return 126;
    }

    auto setFlag = [py](const char* name) {
        if (auto* flag = reinterpret_cast<int*>(GetProcAddress(py, name))) {
            *flag = 1;
        }
    };
    setFlag("Py_IgnoreEnvironmentFlag");
    setFlag("Py_NoSiteFlag");
    setFlag("Py_NoUserSiteDirectory");
    setFlag("Py_DontWriteBytecodeFlag");

    using SetWideFn = void(__cdecl*)(const wchar_t*);
    using InitExFn = void(__cdecl*)(int);
    using SetArgvExFn = void(__cdecl*)(int, wchar_t**, int);
    using ImportModFn = PyObject*(__cdecl*)(const char*);
    using SetAttrFn = int(__cdecl*)(PyObject*, const char*, PyObject*);
    using CallMethodFn = PyObject*(__cdecl*)(PyObject*, const char*, const char*, ...);
    using UnicodeWideFn = PyObject*(__cdecl*)(const wchar_t*, ptrdiff_t);
    using BoolFromLongFn = PyObject*(__cdecl*)(long);
    using LongAsLongFn = long(__cdecl*)(PyObject*);
    using ErrOccurredFn = PyObject*(__cdecl*)();
    using ErrPrintFn = void(__cdecl*)();
    using DecRefFn = void(__cdecl*)(PyObject*);
    using FinalizeExFn = int(__cdecl*)();

    auto fnSetProgramName = loadProc<SetWideFn>(py, "Py_SetProgramName");
    auto fnSetPythonHome = loadProc<SetWideFn>(py, "Py_SetPythonHome");
    auto fnSetPath = loadProc<SetWideFn>(py, "Py_SetPath");
    auto fnInitEx = loadProc<InitExFn>(py, "Py_InitializeEx");
    auto fnSetArgvEx = loadProc<SetArgvExFn>(py, "PySys_SetArgvEx");
    auto fnImportModule = loadProc<ImportModFn>(py, "PyImport_ImportModule");
    auto fnSetAttr = loadProc<SetAttrFn>(py, "PyObject_SetAttrString");
    auto fnCallMethod = loadProc<CallMethodFn>(py, "PyObject_CallMethod");
    auto fnUnicodeWide = loadProc<UnicodeWideFn>(py, "PyUnicode_FromWideChar");
    auto fnBoolFromLong = loadProc<BoolFromLongFn>(py, "PyBool_FromLong");
    auto fnLongAsLong = loadProc<LongAsLongFn>(py, "PyLong_AsLong");
    auto fnErrOccurred = loadProc<ErrOccurredFn>(py, "PyErr_Occurred");
    auto fnErrPrint = loadProc<ErrPrintFn>(py, "PyErr_Print");
    auto fnDecRef = loadProc<DecRefFn>(py, "Py_DecRef");
    auto fnFinalizeEx = loadProc<FinalizeExFn>(py, "Py_FinalizeEx");

    if (!fnSetProgramName || !fnSetPythonHome || !fnSetPath || !fnInitEx || !fnSetArgvEx ||
        !fnImportModule || !fnSetAttr || !fnCallMethod || !fnUnicodeWide || !fnBoolFromLong ||
        !fnLongAsLong || !fnErrOccurred || !fnErrPrint || !fnDecRef || !fnFinalizeEx) {
        writeStderr("Python runtime DLL missing required C-API exports\n");
        return 127;
    }

    const std::wstring modulePathList =
        internalDir + L"\\base_library.zip;" +
        internalDir + L"\\pyi_boot.zip;" +
        internalDir;
    fnSetProgramName(exePath.c_str());
    fnSetPythonHome(internalDir.c_str());
    fnSetPath(modulePathList.c_str());
    fnInitEx(0);
    fnSetArgvEx(argc, argv, 0);

    int exitCode = 1;
    PyObject* sysMod = fnImportModule("sys");
    if (sysMod) {
        auto setSysStr = [&](const char* attr, const std::wstring& value) {
            PyObject* obj = fnUnicodeWide(value.c_str(), static_cast<ptrdiff_t>(value.size()));
            if (obj) {
                fnSetAttr(sysMod, attr, obj);
                fnDecRef(obj);
            }
        };
        if (PyObject* frozenTrue = fnBoolFromLong(1)) {
            fnSetAttr(sysMod, "frozen", frozenTrue);
            fnDecRef(frozenTrue);
        }
        setSysStr("_MEIPASS", internalDir);
        setSysStr("executable", exePath);
        setSysStr("_pyinstaller_pyz", internalDir + L"\\PYZ.pyz");
        fnDecRef(sysMod);

        PyObject* boot = fnImportModule("_pyi_unified_boot");
        if (boot) {
            PyObject* result = fnCallMethod(boot, "run", nullptr);
            if (result) {
                const long code = fnLongAsLong(result);
                if (!fnErrOccurred()) {
                    exitCode = static_cast<int>(code);
                } else {
                    fnErrPrint();
                    exitCode = 1;
                }
                fnDecRef(result);
            } else if (fnErrOccurred()) {
                fnErrPrint();
                exitCode = 1;
            }
            fnDecRef(boot);
        } else if (fnErrOccurred()) {
            fnErrPrint();
            exitCode = 1;
        }
    } else if (fnErrOccurred()) {
        fnErrPrint();
        exitCode = 1;
    }

    fnFinalizeEx();
    return exitCode;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc <= 0) {
        if (argv) LocalFree(argv);
        return 1;
    }

    const std::wstring exePath = modulePath();
    const std::wstring exeDir = parentDir(exePath);
    const std::wstring internalDir = exeDir + L"\\_internal";

    int code = 1;
    if (argc >= 2 && std::wcscmp(argv[1], L"--hotkey-host") == 0) {
        code = runHotkeyHost(exeDir, internalDir, argc, argv);
    } else if (argc >= 2 && std::wcscmp(argv[1], L"--menu-host") == 0) {
        code = runMenuHost(exeDir, internalDir, argc, argv);
    } else {
        code = runPythonBackend(exePath, internalDir, argc, argv);
    }

    LocalFree(argv);
    return code;
}
