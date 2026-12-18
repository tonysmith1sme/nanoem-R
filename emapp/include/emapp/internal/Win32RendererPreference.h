/*
   This file is part of emapp component and is licensed under Mozilla Public License. See LICENSE.md.
 */
#pragma once

#include "nanoem/ext/parson/parson.h"

namespace nanoem {
namespace internal {
namespace win32renderer {

// Only the requested adapter is persisted. The inventory and actual device
// describe this launch, even after the user changes the selection.
static const char kHighPerformance[] = "high-performance";
static const char kSystem[] = "system";
static const char kRequested[] = "win32.renderer.requestedAdapter";
static const char kAdapters[] = "win32.renderer.adapters";
static const char kActive[] = "win32.renderer.activeAdapter";
static const char kFallback[] = "win32.renderer.fallback";

inline const char *
requestedAdapter(const JSON_Object *pending)
{
    const char *id = json_object_dotget_string(pending, kRequested);
    return id && *id ? id : kHighPerformance;
}

} /* namespace win32renderer */
} /* namespace internal */
} /* namespace nanoem */
