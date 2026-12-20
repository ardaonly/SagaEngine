// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/SceneEditing/SceneDocument.h"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace SagaEditor
{
class UndoRedoStack;

/// A scene prop snapshot shared by tools that place copies as a single group.
class PropPlacement
{
public:
    static constexpr std::size_t MaxEntities = 1024;
    [[nodiscard]] const std::string& Error() const noexcept { return error_; }
    [[nodiscard]] std::size_t ObjectsPerCopy() const noexcept
    { return palette_.empty() ? 0 : palette_.front().size(); }
    [[nodiscard]] bool Is2D() const noexcept { return flat_; }

protected:
    PropPlacement(const SceneDocument& scene, std::string_view sourceId);
    PropPlacement(const SceneDocument& scene, std::span<const std::string_view> sources);
    ~PropPlacement() = default;
    [[nodiscard]] const SceneEntityReadModel& Source(std::size_t index = 0) const
    { return palette_[index].front().object; }
    [[nodiscard]] std::size_t PartCount(std::size_t index) const { return palette_[index].size(); }
    [[nodiscard]] std::optional<std::string> CommitCopies(SceneDocument& scene,
        UndoRedoStack& journal, const std::vector<SceneTransformReadModel>& copies,
        std::string_view suffix, std::string& error,
        std::span<const std::size_t> choices = {}) const;

    void RefusePlacement(std::string message) { error_ = std::move(message); }

private:
    struct Part
    {
        SceneEntityReadModel object;
        std::size_t parentIndex;
    };
    DocumentSnapshot snapshot_;
    bool flat_;
    std::vector<std::vector<Part>> palette_;
    std::string error_;
};
}
