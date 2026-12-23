#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "GlyphOutlines.h"

int main(int argc, char** argv) {
    if (argc != 2 || (std::string_view(argv[1]) != "--glyph-outlines" &&
                      std::string_view(argv[1]) != "--glyph-outlines-daemon")) return 2;
    const bool daemon = std::string_view(argv[1]) == "--glyph-outlines-daemon";
    const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(initialized)) return 1;
    const int result = GlyphOutlines::run(daemon);
    CoUninitialize();
    return result;
}
