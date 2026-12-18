/*
   This file is part of emapp component and is licensed under Mozilla Public License. See LICENSE.md.
 */
#pragma once

#include <windows.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace nanoem {
namespace win32 {

class GraphicsAdapters final {
public:
    struct Entry {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        DXGI_ADAPTER_DESC1 desc;
        std::string id;
        std::string name;
    };

    GraphicsAdapters();
    const std::vector<Entry> &entries() const { return m_entries; }
    IDXGIAdapter *select(const char *requested) const;
    bool isLowPower(const LUID &active) const;

private:
    int firstHardwareAdapter(DXGI_GPU_PREFERENCE preference) const;

    Microsoft::WRL::ComPtr<IDXGIFactory6> m_factory6;
    std::vector<Entry> m_entries;
};

} /* namespace win32 */
} /* namespace nanoem */
