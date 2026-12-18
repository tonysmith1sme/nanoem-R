/*
   This file is part of emapp component and is licensed under Mozilla Public License. See LICENSE.md.
 */
#include "GraphicsAdapters.h"

#include "emapp/internal/Win32RendererPreference.h"

#include <cstdio>
#include <cstring>

namespace nanoem {
namespace win32 {
namespace {

bool
sameLuid(const LUID &a, const LUID &b)
{
    return a.HighPart == b.HighPart && a.LowPart == b.LowPart;
}

} /* namespace anonymous */

GraphicsAdapters::GraphicsAdapters()
{
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())))) {
        return;
    }
    factory.As(&m_factory6);
    for (UINT i = 0;; ++i) {
        Entry item = {};
        if (FAILED(factory->EnumAdapters1(i, item.adapter.GetAddressOf()))) {
            break;
        }
        DXGI_ADAPTER_DESC1 &desc = item.desc;
        if (FAILED(item.adapter->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            continue;
        }
        // A LUID is meaningful within a boot. Persist PCI identifiers instead,
        // with an ordinal only among cards that share the same identifiers.
        unsigned int ordinal = 0;
        for (const Entry &other : m_entries) {
            const DXGI_ADAPTER_DESC1 &d = other.desc;
            if (d.VendorId == desc.VendorId && d.DeviceId == desc.DeviceId &&
                d.SubSysId == desc.SubSysId && d.Revision == desc.Revision) {
                ++ordinal;
            }
        }
        char id[64], name[512] = {};
        std::snprintf(id, sizeof(id), "%04x-%04x-%08x-%02x-%u",
            desc.VendorId, desc.DeviceId, desc.SubSysId, desc.Revision, ordinal);
        item.id = id;
        WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr);
        item.name = name[0] ? name : id;
        for (const Entry &other : m_entries) {
            if (item.name == other.name) {
                item.name += " (" + std::to_string(i + 1) + ")";
                break;
            }
        }
        m_entries.push_back(item);
    }
}

int
GraphicsAdapters::firstHardwareAdapter(DXGI_GPU_PREFERENCE preference) const
{
    if (m_factory6) {
        for (UINT i = 0;; ++i) {
            Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
            if (FAILED(m_factory6->EnumAdapterByGpuPreference(i, preference, IID_PPV_ARGS(adapter.GetAddressOf())))) {
                break;
            }
            DXGI_ADAPTER_DESC1 desc = {};
            if (SUCCEEDED(adapter->GetDesc1(&desc))) {
                for (size_t j = 0; j < m_entries.size(); ++j) {
                    if (sameLuid(desc.AdapterLuid, m_entries[j].desc.AdapterLuid)) {
                        return static_cast<int>(j);
                    }
                }
            }
        }
    }
    return -1;
}

IDXGIAdapter *
GraphicsAdapters::select(const char *requested) const
{
    using namespace internal::win32renderer;
    if (!requested || std::strcmp(requested, kSystem) == 0 || m_entries.empty()) {
        return nullptr;
    }
    if (std::strcmp(requested, kHighPerformance) == 0) {
        int index = firstHardwareAdapter(DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE);
        if (index < 0) {
            // Older DXGI versions do not expose the Windows performance order.
            index = 0;
            for (size_t i = 1; i < m_entries.size(); ++i) {
                if (m_entries[i].desc.DedicatedVideoMemory > m_entries[index].desc.DedicatedVideoMemory) {
                    index = static_cast<int>(i);
                }
            }
        }
        return m_entries[index].adapter.Get();
    }
    for (const Entry &entry : m_entries) {
        if (entry.id == requested) {
            return entry.adapter.Get();
        }
    }
    return nullptr;
}

bool
GraphicsAdapters::isLowPower(const LUID &active) const
{
    const int index = firstHardwareAdapter(DXGI_GPU_PREFERENCE_MINIMUM_POWER);
    return index < 0 || sameLuid(active, m_entries[index].desc.AdapterLuid);
}

} /* namespace win32 */
} /* namespace nanoem */
