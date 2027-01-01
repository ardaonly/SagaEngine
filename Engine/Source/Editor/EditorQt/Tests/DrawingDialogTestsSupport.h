// SPDX-License-Identifier: MPL-2.0
/// @file DrawingDialogTestsSupport.h
/// @brief The fixtures and helpers the tests split out of DrawingDialogTests.cpp share.

#pragma once

#include "SagaEditorQt/Panels/DrawingDialog.h"
#include "SagaEditorQt/Panels/DrawingPreview.h"
#include "SagaEditorQt/Panels/AssemblyDialog.h"
#include "SagaEditorQt/Panels/AssemblyGizmo.h"
#include "SagaEditor/Kit/PartPicture.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/Project/SagaProjectKitClient.h"
#include <gtest/gtest.h>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QMouseEvent>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QWheelEvent>
#include <cmath>

namespace DrawingDialogTestsSupport
{
using SagaEditor::DrawingDialog;

inline void EnsureDrawingApplication()
{
    if (QCoreApplication::instance()) return;
    qputenv("QT_QPA_PLATFORM", "offscreen");
    static int argc = 1;
    static char name[] = "SagaDrawingTests";
    static char* argv[] = {name, nullptr};
    static QApplication app(argc, argv);
}

struct DrawingTest : testing::Test
{
    void SetUp() override { EnsureDrawingApplication(); }
    std::string saved, id, error;
    DrawingDialog::Save save = [this](const std::string& key, const std::string& bytes)
    {
        if (error.empty()) { saved = bytes; id = key; }
        return error;
    };

    QWidget* Show(DrawingDialog& dialog)
    {
        dialog.show();
        QApplication::processEvents();
        return dialog.findChild<QWidget*>("SagaDrawingSurface");
    }

    void Mouse(QWidget* surface, QEvent::Type type, double x, double y,
               Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        const auto scale = std::min(surface->width(), surface->height()) / 4.0;
        const QPointF at(surface->width() / 2.0 + x * scale, surface->height() / 2.0 - y * scale);
        QMouseEvent event(type, at, surface->mapToGlobal(at),
            type == QEvent::MouseMove ? Qt::NoButton : button,
            type == QEvent::MouseButtonRelease ? Qt::NoButton : button, modifiers);
        QApplication::sendEvent(surface, &event);
    }

    void Key(QWidget* surface, int key, QEvent::Type type = QEvent::KeyPress)
    {
        QKeyEvent event(type, key, Qt::NoModifier);
        QApplication::sendEvent(surface, &event);
    }

    void Point(QWidget* surface, double x, double y)
    {
        Mouse(surface, QEvent::MouseButtonPress, x, y);
        Mouse(surface, QEvent::MouseButtonRelease, x, y);
    }

    void Drag(QWidget* surface, double x, double y, double toX, double toY)
    {
        Mouse(surface, QEvent::MouseButtonPress, x, y);
        Mouse(surface, QEvent::MouseMove, toX, toY);
        Mouse(surface, QEvent::MouseButtonRelease, toX, toY);
    }

    QJsonObject Model() const { return QJsonDocument::fromJson(QByteArray::fromStdString(saved)).object(); }
    QJsonArray Points() const
    {
        return Model()["geometry"].toObject()["profile"].toObject()["points"].toArray();
    }
};

} // namespace DrawingDialogTestsSupport
