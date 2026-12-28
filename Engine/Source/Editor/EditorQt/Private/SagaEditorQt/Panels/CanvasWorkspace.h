// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QIcon>
#include <QScrollArea>
#include <QString>
#include <functional>
#include <initializer_list>

class QDialog;
class QHBoxLayout;
class QLabel;
class QWidget;

namespace SagaEditor::Canvas
{
enum class Symbol
{
    Canvas, Focus, FullScreen, Pen, Pencil, Curve, Rectangle, Ellipse, Mirror,
    Select, Move, Rotate, Scale, Cube, Sphere, Cylinder,
    Pull, Inset, Taper, Panel, Star, Bolt, Shield, Bot, Tower, Rocket
};
QIcon Icon(Symbol symbol);

// Shared presentation only. The owning dialog retains its draft and save contract.
QLabel* Begin(QDialog& dialog, QHBoxLayout& top, const QString& mode);
void AddViewActions(QDialog& dialog, QHBoxLayout& top);
QScrollArea* Inspector(QWidget* content, int width);
QWidget* Starters(QWidget* parent, std::initializer_list<std::pair<Symbol,QString>> choices,
                  const std::function<void(Symbol)>& select);
} // namespace SagaEditor::Canvas
