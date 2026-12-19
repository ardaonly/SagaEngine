// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/SceneEditing/SceneDocument.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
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
    [[nodiscard]] std::size_t ObjectsPerCopy() const noexcept { return parts_.size(); }

protected:
    PropPlacement(const SceneDocument& scene, std::string_view sourceId);
    ~PropPlacement() = default;
    [[nodiscard]] const SceneEntityReadModel& Source() const { return parts_.front().object; }
    [[nodiscard]] std::optional<std::string> CommitCopies(SceneDocument& scene,
        UndoRedoStack& journal, const std::vector<SceneTransformReadModel>& copies,
        std::string_view suffix, std::string& error) const;

private:
    struct Part
    {
        SceneEntityReadModel object;
        std::size_t parentIndex;
    };
    DocumentSnapshot snapshot_;
    std::vector<Part> parts_;
    std::string error_;
};
}
