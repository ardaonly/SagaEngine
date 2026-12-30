// SPDX-License-Identifier: MPL-2.0
/// @file BuiltinThemes.cpp
/// @brief Swiss light/dark themes: palette → stylesheet.

#include "SagaEditor/Themes/BuiltinThemes.h"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <utility>

namespace SagaEditor
{
namespace
{
std::string Lower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

// Rules are written once with {token} placeholders and filled from the
// palette, so both themes always style exactly the same widgets.
// Spacing follows the 4 px grid; every corner is square and nothing has
// a shadow or gradient.
// Keep each literal below MSVC's 16,380-byte limit. Adjacent literals
// form a single stylesheet at compile time.
constexpr std::string_view kTemplate = R"QSS(
* { outline: 0; }
QWidget { color: {text}; font-size: 13px; }
QMainWindow, QDialog, QStackedWidget, QWidget[role="page"] { background: {background}; }
QMainWindow::separator { background: {line}; width: 1px; height: 1px; }
QToolTip { background: {text}; color: {onText}; border: 0; padding: 4px 8px; }

QLabel { background: transparent; }
QLabel[role="pageTitle"] { font-size: 22px; font-weight: 600; }
QLabel[role="sectionTitle"] { font-size: 15px; font-weight: 600; }
QLabel[role="kicker"] { color: {muted}; font-size: 11px; font-weight: 700; }
QLabel[role="muted"] { color: {muted}; font-size: 12px; }
QLabel[role="faint"] { color: {faint}; font-size: 12px; }
QLabel[role="danger"] { color: {danger}; font-size: 12px; }

QFrame[role="card"], QFrame[role="clickableCard"] { background: {surface}; border: 1px solid {line}; }
QFrame[role="clickableCard"]:hover { border-color: {lineStrong}; }
QFrame[role="separator"] { background: {line}; border: 0; min-height: 1px; max-height: 1px; }

QWidget[role="sidebar"] { background: {sidebar}; }
QWidget[role="sidebar"] QLabel { color: {sidebarText}; }
QWidget[role="sidebar"] QLabel[role="sidebarBrand"] { color: #ffffff; font-size: 15px; font-weight: 600; }
QWidget[role="sidebar"] QLabel[role="sidebarMuted"] { color: {faint}; font-size: 11px; }
QPushButton[kind="sidebar"] { background: transparent; color: {sidebarText}; border: 0;
    border-left: 3px solid transparent; padding: 8px 16px 8px 13px; text-align: left; font-weight: 500; }
QPushButton[kind="sidebar"]:hover { background: {sidebarActive}; color: #ffffff; }
QPushButton[kind="sidebar"]:checked { background: {sidebarActive}; color: #ffffff; border-left-color: {accent}; }

QFrame[role="callout"] { background: {sidebar}; border: 0; }
QFrame[role="callout"] QLabel { color: #ffffff; }
QFrame[role="callout"] QLabel[role="onDarkMuted"] { color: {sidebarText}; font-size: 12px; }

QPushButton { background: {surface}; color: {text}; border: 1px solid {lineStrong};
    padding: 6px 12px; font-weight: 500; min-height: 18px; }
QPushButton:hover { border-color: {text}; }
QPushButton:pressed { background: {background}; }
QPushButton:disabled { color: {faint}; border-color: {line}; }
QPushButton:focus { border-color: {accent}; }
QPushButton[kind="primary"] { background: {text}; color: {onText}; border-color: {text}; }
QPushButton[kind="primary"]:hover { background: {muted}; border-color: {muted}; }
QPushButton[kind="accent"] { background: {accent}; color: {onAccent}; border-color: {accent}; }
QPushButton[kind="accent"]:hover { background: {text}; border-color: {text}; }
QPushButton[kind="ghost"] { background: transparent; color: {muted}; border-color: transparent; }
QPushButton[kind="ghost"]:hover { color: {text}; border-color: {line}; }
QPushButton[kind="chip"] { background: {surface}; color: {text}; border: 1px solid {line}; padding: 4px 10px; }
QPushButton[kind="chip"]:hover { border-color: {text}; }
QPushButton[kind="chip"]:checked { background: {text}; color: {onText}; border-color: {text}; }

QToolBar { background: {surface}; border: 0; border-bottom: 1px solid {line}; padding: 4px; spacing: 4px; }
QToolBar::separator { background: {line}; width: 1px; margin: 4px 4px; }
QToolButton { background: transparent; color: {muted}; border: 1px solid transparent; padding: 4px 8px; }
QToolButton:hover { color: {text}; border-color: {line}; }
QToolButton:checked { color: {text}; background: {accentSoft}; }
QToolButton:pressed { background: {background}; }
QToolButton[kind="primary"] { background: {text}; color: {onText}; border-color: {text}; font-weight: 500; }
QToolButton[kind="primary"]:hover { background: {muted}; border-color: {muted}; }
QToolButton[kind="primary"]:disabled { background: {line}; color: {faint}; border-color: {line}; }
QToolButton:disabled { color: {faint}; }

QMenuBar { background: {surface}; border-bottom: 1px solid {line}; }
QMenuBar::item { background: transparent; padding: 4px 8px; }
QMenuBar::item:selected { background: {background}; }
QMenu { background: {surface}; border: 1px solid {lineStrong}; padding: 4px 0; }
QMenu::item { padding: 6px 24px 6px 12px; }
QMenu::item:selected { background: {accentSoft}; color: {text}; }
QMenu::item:disabled { color: {faint}; }
QMenu::separator { height: 1px; background: {line}; margin: 4px 0; }
)QSS"
    R"QSS(
QLineEdit, QPlainTextEdit, QTextEdit, QComboBox, QSpinBox, QDoubleSpinBox {
    background: {surface}; color: {text}; border: 1px solid {lineStrong};
    padding: 5px 7px; selection-background-color: {accentSoft}; selection-color: {text}; }
QLineEdit:focus, QPlainTextEdit:focus, QTextEdit:focus, QComboBox:focus,
QSpinBox:focus, QDoubleSpinBox:focus { border-color: {accent}; }
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled { color: {faint}; border-color: {line}; }
QLineEdit[readOnly="true"] { background: {background}; }
QComboBox::drop-down { border: 0; width: 20px; }
QComboBox QAbstractItemView { background: {surface}; border: 1px solid {lineStrong};
    selection-background-color: {accentSoft}; selection-color: {text}; }

QAbstractItemView { background: {surface}; alternate-background-color: {background};
    border: 1px solid {line}; selection-background-color: {accentSoft}; selection-color: {text}; }
QAbstractItemView::item { padding: 3px 4px; }
QAbstractItemView::item:hover { background: {background}; }
QAbstractItemView::item:selected { background: {accentSoft}; color: {text}; }
QAbstractItemView::item:disabled { color: {faint}; }
QHeaderView::section { background: {surface}; color: {muted}; border: 0;
    border-bottom: 1px solid {line}; border-right: 1px solid {line};
    padding: 4px 8px; font-size: 11px; font-weight: 700; }

QDockWidget::title { background: {surface}; border-bottom: 1px solid {line}; padding: 6px 8px; text-align: left; }
QDockWidget > QWidget { background: {surface}; }
QWidget[role="dockTitle"] { background: {surface}; border-bottom: 1px solid {line}; }
QWidget[role="dockTitle"] QToolButton { padding: 2px; }

QTabWidget::pane { border: 1px solid {line}; background: {surface}; top: -1px; }
QTabBar::tab { background: transparent; color: {muted}; border: 0; border-bottom: 2px solid transparent;
    padding: 6px 12px; font-weight: 500; }
QTabBar::tab:hover { color: {text}; }
QTabBar::tab:selected { color: {text}; border-bottom-color: {accent}; }

QCheckBox, QRadioButton { spacing: 8px; background: transparent; }
QCheckBox::indicator, QRadioButton::indicator { width: 12px; height: 12px;
    border: 1px solid {lineStrong}; background: {surface}; }
QCheckBox::indicator:hover, QRadioButton::indicator:hover { border-color: {text}; }
QCheckBox::indicator:checked, QRadioButton::indicator:checked { background: {accent}; border-color: {accent}; }

QGroupBox { border: 1px solid {line}; margin-top: 16px; padding: 12px 8px 8px 8px; }
QGroupBox::title { subcontrol-origin: margin; left: 8px; padding: 0 4px;
    color: {muted}; font-size: 11px; font-weight: 700; }

QProgressBar { background: {line}; border: 0; max-height: 4px; text-align: center; color: transparent; }
QProgressBar::chunk { background: {text}; }

QSplitter::handle { background: {line}; }
QSplitter::handle:horizontal { width: 1px; }
QSplitter::handle:vertical { height: 1px; }

QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; }
QScrollBar::handle { background: {lineStrong}; border: 2px solid transparent; }
QScrollBar::handle:hover { background: {faint}; }
QScrollBar::handle:vertical { min-height: 24px; }
QScrollBar::handle:horizontal { min-width: 24px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

QStatusBar { background: {surface}; color: {muted}; border-top: 1px solid {line}; font-size: 12px; }
QStatusBar::item { border: 0; }
QStatusBar QLabel { color: {muted}; font-size: 12px; }
QLabel[role="statusState"] { color: {text}; font-weight: 600; }
QLabel#SagaStatusContext { color: {text}; }
QFrame[role="statusDivider"] { background: {line}; border: 0; }
QLabel[role="keycap"] { color: {text}; background: {surface}; border: 1px solid {lineStrong}; padding: 0 5px; min-width: 10px; font-weight: 600; font-size: 11px; }
QFrame[role="playProblem"] { background: {surface}; border: 0; border-bottom: 1px solid {line}; border-left: 3px solid #D92D20; }
QLabel[role="playProblemTitle"] { color: {text}; font-weight: 600; }
QFrame[role="sceneBehaviorLine"] { background: {surface}; border: 0; border-top: 1px solid {line}; }
QProgressBar#SagaModelImportProgress { background: {line}; border: 0; }
QProgressBar#SagaModelImportProgress::chunk { background: {accent}; }
QLabel#SagaModelImportStage { color: {text}; font-weight: 600; }
QToolButton#SagaModelImportAction { color: {text}; border: 1px solid {line}; padding: 3px 10px; }
QToolButton#SagaModelImportAction:hover { border-color: {lineStrong}; }
QFrame#SagaProblemsRunCard { background: {surface}; border: 1px solid {line}; border-left: 3px solid #D92D20; }
QLabel#SagaProblemsRunCode { font-family: "JetBrains Mono"; font-size: 12px; }
QToolButton#SagaProblemsOpenLog { color: {text}; border: 1px solid {line}; padding: 4px 10px; }
QToolButton#SagaProblemsOpenLog:hover { border-color: {lineStrong}; }
QToolButton#SagaInspectorFindReferences { color: {text}; border: 1px solid {line}; padding: 6px 10px; }
QToolButton#SagaInspectorFindReferences:hover { border-color: {lineStrong}; }
QToolButton#SagaInspectorFindReferences:disabled { color: {faint}; }
QFrame#SagaInspectorByObjectRow { border: 0; border-top: 1px solid {line}; }
QToolButton#SagaInspectorByObjectName { color: {text}; border: 0; padding: 0; background: transparent; }
QToolButton#SagaInspectorByObjectName:hover { color: {accent}; }
QLabel#SagaInspectorByObjectValue { font-family: "JetBrains Mono"; }
)QSS"
    R"QSS(
QToolBar#SagaEditorWorkspaceToolbar { padding: 0 8px 0 4px; spacing: 0px; min-height: 48px; }
QToolBar#SagaEditorWorkspaceToolbar::separator { margin: 14px 6px; }
QLabel[role="brand"] { font-size: 17px; font-weight: 700; }
QToolButton[kind="project"] { color: {text}; font-weight: 600; padding: 4px 8px; }
QToolButton[kind="project"]::menu-indicator { image: none; width: 0; }
QMenuBar#SagaHeaderMenus { background: transparent; border: 0; }
QMenuBar#SagaHeaderMenus::item { padding: 6px 10px; color: {text}; }
QToolButton[kind="saveState"] { color: {text}; border: 0; padding: 4px 8px; }
QToolButton[kind="saveState"][dirty="true"] { font-weight: 600; }
QToolButton[kind="saveState"][dirty="true"]:hover { border: 1px solid {line}; padding: 3px 7px; }
QToolButton#SagaPlayButton { padding: 6px 18px 6px 14px; margin-left: 8px; margin-right: 0; }
QToolButton[kind="primaryArrow"] { background: {text}; border: 0; border-left: 1px solid {muted}; padding: 6px 8px; margin-right: 6px; }
QToolButton[kind="primaryArrow"]:hover { background: {muted}; }
QToolButton[kind="primaryArrow"]:disabled { background: {line}; }
QToolButton[kind="primaryArrow"]::menu-indicator { image: none; width: 0; }
QFrame[role="kitDivider"] { background: {line}; border: 0; }
QWidget#CodeBoxSymbols { background: {surface}; border-right: 1px solid {line}; }
QWidget#PanelStage { background: {surface}; }
QWidget#PanelStageHeader { background: {surface}; border-bottom: 1px solid {line}; }
QLabel#PanelStageDetail { color: {muted}; }
QFrame#PanelStageDivider { background: {line}; border: 0; }
QLabel#PanelStageEscHint { color: {muted}; border: 1px solid {line}; padding: 1px 6px; font-size: 11px; }
QPushButton#PanelStageExit { padding: 5px 12px; }
QWidget#CodeBoxStatusBar { background: {accent}; }
QWidget#CodeBoxStatusBar QLabel { color: {onAccent}; font-size: 12px; }
QWidget#PanelResizeGrip { background: transparent; border-top: 1px solid {line}; }
QWidget#PanelResizeGrip:hover { background: {line}; }
QWidget#SagaProjectPanel { background: {surface}; }
QLabel#SagaHomeProjectsTitle { font-size: 30px; font-weight: 600; }
QLabel#SagaHomeNewProjectTitle { font-size: 22px; font-weight: 600; }
QListWidget#SagaHomeRecentProjects { border: 1px solid {line}; border-bottom: 0; background: {surface}; }
QFrame#SagaHomeRecentRow { background: {surface}; border: 0; border-bottom: 1px solid {line}; }
QLabel#SagaHomeRecentTile { background: {accentSoft}; }
QTreeWidget#SagaProjectTree { border: 0; background: {surface}; outline: 0; }
QTreeWidget#SagaProjectTree::item { padding: 4px 2px; border: 0; }
QListWidget#CodeBoxSymbolList { border: 0; background: {surface}; outline: 0; }
QListWidget#CodeBoxSymbolList::item { border: 0; }
QListWidget#CodeBoxSymbolList::item:hover, QListWidget#CodeBoxSymbolList::item:selected { background: transparent; color: {text}; }
QLabel[role="pageTitle"] { color: {text}; font-size: 16px; font-weight: 600; }
QWidget#SagaKit QListWidget#SagaKitCards { background: {surface}; border: 0; }
QToolButton#SagaKitPackages { color: {text}; }
QLabel#SagaHierarchySessionName { font-weight: 600; }
QFrame#SagaLocalSessionBar { background: {surface}; border-bottom: 1px solid {line}; }
QFrame#SagaLocalSessionProcess { background: {background}; border: 1px solid {line}; }
QFrame#SagaLocalSessionProcess[ready="true"] { border-color: {lineStrong}; }
QLabel#SagaLocalSessionProcessName { font-weight: 600; }
QTabWidget#SagaLocalSessionTabs::pane { border: 0; }
QTreeWidget#SagaLocalSessionEvents, QTreeWidget#SagaLocalSessionNetwork { border: 0; }
QTreeWidget#SagaLocalSessionEvents QHeaderView::section,
QTreeWidget#SagaLocalSessionNetwork QHeaderView::section { border-right: 0; padding: 6px 12px; }
QLabel#SagaLocalSessionEventsNote, QLabel#SagaLocalSessionNetworkNote { padding: 4px 10px; }
QWidget#PackageHeader { border-bottom: 1px solid {line}; }
QLabel#PackageTitle, QLabel#PackageHeading { font-size: 20px; font-weight: 600; }
QSplitter#PackageColumns::handle { background: {line}; }
QWidget#PackageNav { background: {background}; }
QListWidget#PackageKinds { background: transparent; border: 0; }
QListWidget#PackageKinds::item { padding: 7px 14px; border-left: 3px solid transparent; color: {text}; }
QListWidget#PackageKinds::item:selected { background: {accentSoft}; border-left-color: {accent}; color: {text}; }
QListWidget#PackageBrowser { background: {surface}; border: 0; }
QLabel#PackageCount { border-top: 1px solid {line}; }
QScrollArea#PackageDetails, QWidget#PackagePreview { background: {surface}; }
QFrame#PackageRule { background: {line}; border: 0; }
QLabel#PackageBlock { font-weight: 600; }
QFrame#PackageDeeper { border: 1px solid {lineStrong}; border-radius: 8px; background: {background}; }
QLabel#PackageDeeperTitle { font-size: 15px; font-weight: 600; }
QLabel#PackageDeeperTag { font-family: "JetBrains Mono"; font-size: 11px; color: {muted};
    border: 1px solid {lineStrong}; border-radius: 4px; padding: 1px 6px; }
QLabel#PackageDeeperMethod { font-family: "JetBrains Mono"; font-size: 12px; color: {text};
    background: {surface}; border: 1px solid {line}; border-radius: 4px; padding: 3px 8px; }
QToolButton#PackageDeeperToggle { padding: 4px 12px; color: {text}; background: {surface};
    border: 1px solid {lineStrong}; border-radius: 6px; }
QToolButton#PackageDeeperToggle:hover { border-color: {accent}; }
QToolButton#PackageDeeperToggle:checked { background: {accentSoft}; border-color: {accent}; }
QLabel#PackageSectionTitle { font-weight: 600; }
QFrame#PackageRemovalReview { border: 1px solid {lineStrong}; background: {background}; }
QLabel#PackageRemovalTitle { font-size: 15px; font-weight: 600; }
QTreeWidget#PackageUsageTable, QTreeWidget#PackageUsageList, QTreeWidget#PackageModuleList,
QTreeWidget#PackageHistoryList { border: 0; background: transparent; }
QLabel#PackageIdentity { font-family: "JetBrains Mono"; font-size: 12px; }
QWidget#CodeBoxSource { border-top: 1px solid {line}; }
QLabel#CodeBoxSourceKind { font-weight: 600; }
QFrame#SagaKitAssetPreview { border: 0; border-left: 1px solid {line}; }
QLabel#SagaKitPreviewPicture { background: {background}; border: 1px solid {line}; }
QLabel#SagaKitPreviewTitle { font-size: 18px; font-weight: 600; }
QLabel#SagaKitPreviewUse { font-weight: 600; }
QFrame#SagaKitPreviewChoice { border: 1px solid {line}; background: {surface}; }
QFrame#SagaKitPreviewChoice[chosen="true"] { border-color: {accent}; background: {accentSoft}; }
QFrame#SagaKitPreviewChoice QRadioButton { font-weight: 600; }
QToolButton#SagaKitPlaceModel { padding: 7px 12px; }
QWidget#SagaKit QListWidget#SagaHierarchyCards { background: {surface}; border: 0; }
QTreeWidget#SagaHierarchyTree[sagaGrouped="true"] { border: 0; background: {surface}; outline: 0; }
QTreeWidget#SagaHierarchyTree[sagaGrouped="true"]::item { padding: 4px 6px; border: 0; }
QTreeWidget#SagaHierarchyTree[sagaGrouped="true"]::item:hover,
QTreeWidget#SagaHierarchyTree[sagaGrouped="true"]::item:selected { background: transparent; color: {text}; }
QWidget#SagaHierarchyStripActions QToolButton { color: {text}; padding: 4px 6px; }
QGroupBox[role="plainGroup"] { border: 0; margin-top: 0; padding: 0; }
QLineEdit[role="inspectorName"] { border: 1px solid transparent; background: transparent; font-size: 16px; font-weight: 600; padding: 0 2px; }
QLineEdit[role="inspectorName"]:focus { border-color: {accent}; background: {surface}; }
QLabel[role="inspectorSection"] { font-size: 14px; font-weight: 600; }
QFrame[role="inspectorRule"] { background: {line}; border: 0; }
QToolButton[kind="inspectorTab"] { color: {muted}; border: 0; border-bottom: 2px solid transparent; padding: 6px 0; background: transparent; }
QToolButton[kind="inspectorTab"]:hover { color: {text}; }
QToolButton[kind="inspectorTab"]:checked { color: {text}; border-bottom-color: {accent}; font-weight: 600; }
QScrollArea#SagaInspectorScroll, QWidget#SagaInspectorBody { background: {surface}; }
QToolButton[kind="link"] { color: {accent}; border: 0; background: transparent; padding: 0 2px; }
QToolButton[kind="link"]:hover { text-decoration: underline; }
QWidget#SagaInspectorBody QSlider::groove:horizontal { height: 2px; background: {line}; }
QWidget#SagaInspectorBody QSlider::sub-page:horizontal { background: {accent}; }
QWidget#SagaInspectorBody QSlider::handle:horizontal { width: 8px; height: 16px; margin: -7px 0; background: {surface}; border: 2px solid {accent}; }
QToolButton[kind="inspectorAdd"] { color: {text}; border: 1px solid {lineStrong}; background: {surface}; padding: 6px 10px; }
QToolButton[kind="inspectorAdd"]:hover { border-color: {accent}; }
QFrame[role="sceneToolbar"] { background: {surface}; border: 0; border-bottom: 1px solid {line}; }
QFrame[role="sceneDivider"] { background: {line}; border: 0; }
QToolButton[kind="sceneTool"] { color: {text}; border: 1px solid transparent; padding: 4px 10px; font-weight: 500; }
QToolButton[kind="sceneTool"]:hover { border-color: {line}; }
QToolButton[kind="sceneTool"]:checked { background: {accentSoft}; color: {accent}; }
QToolButton[kind="sceneTool"]:disabled { color: {faint}; }
QToolButton[kind="sceneTool"][dropdown="true"]::menu-indicator { image: none; width: 0; }
QToolButton[kind="sceneTool"]::menu-button { border: 0; border-left: 1px solid {line}; width: 16px; }
QPushButton[kind="templateCard"] { background: {surface}; border: 1px solid {line}; padding: 16px; text-align: left; }
QPushButton[kind="templateCard"]:hover { border-color: {lineStrong}; }
QPushButton[kind="templateCard"]:checked { border: 2px solid {accent}; padding: 15px; }
QLabel[role="badge"] { color: {muted}; border: 1px solid {line}; padding: 1px 6px; font-size: 11px; }
QFrame[role="toast"] { background: {text}; border: 0; }
QFrame[role="toast"] QLabel { color: {onText}; font-size: 13px; }
QListWidget[role="settingsNav"] { background: {background}; border: 0; border-right: 1px solid {line}; }
QListWidget[role="settingsNav"]::item { padding: 8px 16px; }
)QSS";

std::string Fill(std::string_view source, const ColorPalette& p)
{
    const std::pair<std::string_view, Color> tokens[] = {
        {"{background}", p.background}, {"{surface}", p.surface},
        {"{line}", p.line}, {"{lineStrong}", p.lineStrong},
        {"{text}", p.text}, {"{muted}", p.muted}, {"{faint}", p.faint},
        {"{onText}", p.onText}, {"{accent}", p.accent},
        {"{accentSoft}", p.accentSoft}, {"{onAccent}", p.onAccent},
        {"{sidebar}", p.sidebar}, {"{sidebarText}", p.sidebarText},
        {"{sidebarActive}", p.sidebarActive},
        {"{warnForeground}", p.warnForeground},
        {"{warnBackground}", p.warnBackground}, {"{danger}", p.danger},
    };
    std::string out;
    out.reserve(source.size() + 1024);
    std::size_t position = 0;
    while (position < source.size())
    {
        const std::size_t open = source.find('{', position);
        if (open == std::string_view::npos)
        {
            out.append(source.substr(position));
            break;
        }
        out.append(source.substr(position, open - position));
        bool replaced = false;
        for (const auto& [name, color] : tokens)
        {
            if (source.substr(open, name.size()) == name)
            {
                out += ToHex(color);
                position = open + name.size();
                replaced = true;
                break;
            }
        }
        if (!replaced)
        {
            out += '{'; // a rule block, not a token
            position = open + 1;
        }
    }
    return out;
}

EditorTheme MakeSwissTheme(const char* name, const char* description, ColorPalette palette)
{
    EditorTheme theme;
    theme.name = name;
    theme.description = description;
    theme.stylesheet = BuildSwissStyleSheet(palette);
    theme.palette = palette;
    theme.uiFont = FontDescriptor{"Inter", 10, false, false};
    theme.codeFont = FontDescriptor{"JetBrains Mono", 10, false, false};
    theme.builtin = true;
    return theme;
}
} // namespace

const char* ThemeForSystemColorScheme(SystemColorScheme scheme) noexcept
{
    return scheme == SystemColorScheme::Dark ? kSwissDarkThemeName : kSwissLightThemeName;
}

std::string CanonicalThemeName(const std::string& name)
{
    const std::string id = Lower(name);
    if (id == "system")
        return kSystemThemeName;
    if (id == "light" || id == "swisslight")
        return kSwissLightThemeName;
    if (id == "dark" || id == "midnight" || id == "nord" ||
        id == "solarizeddark" || id == "swissdark")
        return kSwissDarkThemeName;
    return name;
}

std::string BuildSwissStyleSheet(const ColorPalette& palette)
{
    return Fill(kTemplate, palette);
}

namespace
{
// Scales every "<number>px" inside the declarations named `property`
// (e.g. "font-size:" or "padding:"), rounding to whole pixels.
std::string ScalePixels(const std::string& source, std::string_view property,
                        int numerator, int denominator, int minimum)
{
    if (numerator == denominator)
        return source;
    std::string out;
    out.reserve(source.size());
    std::size_t position = 0;
    while (position < source.size())
    {
        const std::size_t found = source.find(property, position);
        if (found == std::string::npos)
        {
            out.append(source, position, std::string::npos);
            break;
        }
        // Only whole property names: "padding:" must not match "x-padding:".
        const bool startsName = found == 0 ||
            !(std::isalnum(static_cast<unsigned char>(source[found - 1])) ||
              source[found - 1] == '-');
        std::size_t end = source.find_first_of(";}", found);
        if (end == std::string::npos) end = source.size();
        out.append(source, position, found - position);
        if (!startsName)
        {
            out.append(source, found, property.size());
            position = found + property.size();
            continue;
        }
        const std::string declaration = source.substr(found, end - found);
        std::string scaled;
        std::size_t index = 0;
        while (index < declaration.size())
        {
            if (std::isdigit(static_cast<unsigned char>(declaration[index])) &&
                (index == 0 || !std::isalnum(static_cast<unsigned char>(declaration[index - 1]))))
            {
                std::size_t digits = index;
                while (digits < declaration.size() &&
                       std::isdigit(static_cast<unsigned char>(declaration[digits])))
                    ++digits;
                if (declaration.compare(digits, 2, "px") == 0)
                {
                    const int value = std::stoi(declaration.substr(index, digits - index));
                    int result = (value * numerator + denominator / 2) / denominator;
                    if (value > 0) result = std::max(result, minimum);
                    scaled += std::to_string(result);
                    index = digits;
                    continue;
                }
            }
            scaled += declaration[index++];
        }
        out += scaled;
        position = end;
    }
    return out;
}
} // namespace

std::string ScaleStyleSheet(const std::string& stylesheet, int textScalePercent,
                            const std::string& density)
{
    const int text = std::clamp(textScalePercent, 50, 200);
    std::string result = ScalePixels(stylesheet, "font-size:", text, 100, 8);
    const std::string mode = Lower(density);
    if (mode == "compact")
        result = ScalePixels(result, "padding:", 2, 3, 1);
    else if (mode == "comfortable")
        result = ScalePixels(result, "padding:", 4, 3, 1);
    return result;
}

EditorTheme MakeSwissLightTheme()
{
    return MakeSwissTheme(kSwissLightThemeName,
        "Light gray background, white panels, one blue accent.",
        MakeSwissLightPalette());
}

EditorTheme MakeSwissDarkTheme()
{
    return MakeSwissTheme(kSwissDarkThemeName,
        "Near-black background, dark panels, one blue accent.",
        MakeSwissDarkPalette());
}

} // namespace SagaEditor
