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
    return LoadLibraryW(widePath.data());
#else
    return bx::dlopen(path);
#endif
}

} /* namespace internal */
} /* namespace nanoem */
