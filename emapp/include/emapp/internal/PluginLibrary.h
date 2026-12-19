/*
   This file is part of emapp component and is licensed under Mozilla Public License. See LICENSE.md.
 */
#pragma once

#include "emapp/StringUtils.h"
#include "bx/os.h"

namespace nanoem {
namespace internal {

inline void *
openPluginLibrary(const char *path)
{
    if (!path || !*path) {
        return nullptr;
    }
#if BX_PLATFORM_WINDOWS
    // Plugin URIs are UTF-8. bx::dlopen uses the system ANSI code page.
    MutableWideString widePath;
    StringUtils::getWideCharString(path, widePath);
    // Resolve bundled dependencies beside the plugin even outside the desktop launcher.
    for (wchar_t &c : widePath) {
        if (c == L'/') {
            c = L'\\';
        }
    }
    if (widePath.size() > 3 && ((widePath[1] == L':' && widePath[2] == L'\\') ||
            (widePath[0] == L'\\' && widePath[1] == L'\\'))) {
        return LoadLibraryExW(
            widePath.data(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    }
    return LoadLibraryW(widePath.data());
#else
    return bx::dlopen(path);
#endif
}

} /* namespace internal */
} /* namespace nanoem */
