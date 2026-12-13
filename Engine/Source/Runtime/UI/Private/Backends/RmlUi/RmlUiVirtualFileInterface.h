// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/UI/UiTypes.h"
#include <RmlUi/Core/FileInterface.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <utility>

namespace SagaEngine::UI::Backends
{
/// RmlUi needs independent seekable cursors. Resources owns lookup and storage.
/// No native path resolution or fallback is permitted on this interface.
class RmlUiVirtualFileInterface final : public Rml::FileInterface
{
public:
    RmlUiVirtualFileInterface(const UiBackendConfig& config,
        std::vector<UiDiagnostic>& diagnostics)
        : config_(config), diagnostics_(diagnostics) {}

    Rml::FileHandle Open(const Rml::String& path) override
    {
        Cursor cursor;
        std::string error;
        if (!config_.ReadVirtualResource(path, cursor.bytes, error))
        {
            diagnostics_.push_back({UiDiagnosticCode::ResourceReadFailed,
                UiDiagnosticSeverity::Error, std::move(error), path});
            return {};
        }
        const auto handle = next_++;
        files_.emplace(handle, std::move(cursor));
        return handle;
    }

    void Close(Rml::FileHandle file) override { files_.erase(file); }

    std::size_t Read(void* buffer, std::size_t size, Rml::FileHandle file) override
    {
        const auto it = files_.find(file);
        if (!buffer || it == files_.end()) return 0;
        auto& cursor = it->second;
        const auto count = (std::min)(size, cursor.bytes.size() - cursor.position);
        if (count) std::memcpy(buffer, cursor.bytes.data() + cursor.position, count);
        cursor.position += count;
        return count;
    }

    bool Seek(Rml::FileHandle file, long offset, int origin) override
    {
        const auto it = files_.find(file);
        if (it == files_.end()) return false;
        auto& cursor = it->second;
        std::size_t base = 0;
        switch (origin)
        {
        case SEEK_SET: break;
        case SEEK_CUR: base = cursor.position; break;
        case SEEK_END: base = cursor.bytes.size(); break;
        default: return false;
        }
        // Compute the magnitude without negating LONG_MIN.
        if (offset < 0)
        {
            const auto distance = static_cast<std::size_t>(-(offset + 1)) + 1;
            if (distance > base) return false;
            cursor.position = base - distance;
        }
        else
        {
            const auto distance = static_cast<std::size_t>(offset);
            if (distance > cursor.bytes.size() - base) return false;
            cursor.position = base + distance;
        }
        return true;
    }

    std::size_t Tell(Rml::FileHandle file) override
    {
        const auto it = files_.find(file);
        return it == files_.end() ? 0 : it->second.position;
    }

private:
    struct Cursor
    {
        std::vector<std::uint8_t> bytes;
        std::size_t position = 0;
    };
    const UiBackendConfig& config_;
    std::vector<UiDiagnostic>& diagnostics_;
    std::unordered_map<Rml::FileHandle, Cursor> files_;
    Rml::FileHandle next_ = 1;
};
} // namespace SagaEngine::UI::Backends
