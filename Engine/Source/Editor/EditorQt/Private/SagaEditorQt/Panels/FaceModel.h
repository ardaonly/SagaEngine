// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QWidget>
#include <functional>
#include <string>

namespace SagaEditor
{
struct PictureMesh;
// An editable solid lives in the same draft, save and copy workflow as a drawing.
class FaceModel final : public QWidget
{
public:
    // Create the Kit preview and the editable source from the very same faces.
    enum class Primitive { Cube, Sphere, Cylinder };
    static std::string MakePrimitive(Primitive kind, const std::string& id, QColor color, PictureMesh& picture);
    explicit FaceModel(QWidget* parent, const std::string& source);
    [[nodiscard]] bool Supported() const;
    [[nodiscard]] bool Dirty() const;
    [[nodiscard]] bool Busy() const;
    [[nodiscard]] bool CanUndo() const;
    [[nodiscard]] bool CanRedo() const;
    [[nodiscard]] std::string Source(const std::string& id) const;
    void Step(bool undo);
    bool CancelGesture();
    std::function<void()> changed;

private:
    class View;
    View* view_;
};
} // namespace SagaEditor
