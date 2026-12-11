// SPDX-License-Identifier: MPL-2.0
/// @file CustomizeEditorDialog.cpp
/// @brief Customize Editor window.

#include "SagaEditorQt/CustomizeEditorDialog.h"

#include "SagaEditor/Authoring/AuthoringMode.h"
#include "SagaEditor/Commands/CommandDispatcher.h"
#include "SagaEditor/Host/EditorHost.h"
#include "SagaEditor/Panels/ShortcutPreferencesPanel.h"
#include "SagaEditor/Preferences/EditorPreferences.h"
#include "SagaEditor/Themes/BuiltinThemes.h"
#include "SagaEditor/Themes/ThemeRegistry.h"
#include "SagaEditor/Workspaces/UserWorkspace.h"
#include "SagaEditorQt/EditorStyle.h"
#include "SagaEditorQt/WorkModeWidgets.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace SagaEditor
{
namespace
{
constexpr const char* kApplyWorkspaceCommand = "saga.command.workspace.apply";
constexpr const char* kCaptureWorkspaceCommand = "saga.command.workspace.capture";
constexpr const char* kLayoutFileFilter = "Saga layout (*.sagalayout)";

struct ThemeChoice
{
    const char* key;
    const char* themeName;
    const char* label;
};

constexpr ThemeChoice kThemeChoices[] = {
    {"system", kSystemThemeName, "Same as my computer"},
    {"light", kSwissLightThemeName, "Light"},
    {"dark", kSwissDarkThemeName, "Dark"},
};

struct DensityChoice
{
    const char* value;
    const char* label;
};

constexpr DensityChoice kDensityChoices[] = {
    {"system", "Standard"},
    {"compact", "Compact"},
    {"comfortable", "Roomy"},
};

struct ViewChoice
{
    const char* value;
    const char* label;
};

constexpr ViewChoice kCodeBoxViews[] = {
    {"blocks", "Blocks"},
    {"split", "Blocks and C# side by side"},
    {"code", "C#"},
};

QLabel* Note(const QString& text, const char* role, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setWordWrap(true);
    SetStyleRole(label, role);
    return label;
}

/// A page with a title and a scrolling column.
QVBoxLayout* MakePage(QStackedWidget* stack, const char* id, const QString& title,
                      const QString& subtitle)
{
    auto* scroll = new QScrollArea(stack);
    scroll->setObjectName(QStringLiteral("SagaCustomizeEditorPage.%1")
                              .arg(QString::fromLatin1(id)));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* page = new QWidget(scroll);
    auto* column = new QVBoxLayout(page);
    column->setContentsMargins(24, 20, 24, 20);
    column->setSpacing(8);
    auto* heading = new QLabel(title, page);
    SetStyleRole(heading, "sectionTitle");
    column->addWidget(heading);
    if (!subtitle.isEmpty())
        column->addWidget(Note(subtitle, "muted", page));
    column->addSpacing(8);
    scroll->setWidget(page);
    stack->addWidget(scroll);
    return column;
}

QString ModeShortName(const EditorWorkMode& mode)
{
    return QString::fromStdString(mode.shortName.empty() ? mode.displayName
                                                         : mode.shortName);
}
} // namespace

struct CustomizeEditorDialog::Impl
{
    explicit Impl(EditorHost& editorHost) : host(editorHost) {}

    EditorHost& host;
    QListWidget* navigation = nullptr;
    QStackedWidget* pages = nullptr;
    std::vector<QString> pageIds;

    // Appearance
    QButtonGroup* themes = nullptr;
    QComboBox* textSize = nullptr;
    QComboBox* density = nullptr;

    // Work modes
    std::string editedMode;
    QButtonGroup* modeButtons = nullptr;
    QLabel* modeScope = nullptr;
    QButtonGroup* codeBoxViews = nullptr;
    QLabel* codeBoxDefault = nullptr;
    QCheckBox* technicalDetails = nullptr;
    std::map<std::string, QCheckBox*> toolbarChecks;

    // Panels
    QLabel* panelsScope = nullptr;
    QWidget* panelList = nullptr;
    QVBoxLayout* panelRows = nullptr;

    // Shortcuts
    std::unique_ptr<ShortcutPreferencesPanel> shortcuts;

    // Layouts
    QListWidget* layouts = nullptr;
    QPushButton* useLayout = nullptr;
    QPushButton* renameLayout = nullptr;
    QPushButton* deleteLayout = nullptr;
    QPushButton* exportLayout = nullptr;
    QLabel* layoutStatus = nullptr;

    void AddPage(const char* id, const QString& label)
    {
        pageIds.push_back(QString::fromLatin1(id));
        auto* item = new QListWidgetItem(label, navigation);
        item->setData(Qt::UserRole, QString::fromLatin1(id));
    }

    const EditorWorkMode* FindMode(const std::string& id) const
    {
        for (const EditorWorkMode& mode : host.GetEditorWorkModeService().Modes())
            if (mode.id == id)
                return &mode;
        return nullptr;
    }

    // ── Appearance ──────────────────────────────────────────────────────────

    void ApplyAppearance()
    {
        AppearanceSettings appearance = host.GetUserWorkspaceService().Appearance();
        if (auto* checked = themes->checkedButton())
            appearance.theme = checked->property("themeName").toString().toStdString();
        appearance.density = density->currentData().toString().toStdString();
        if (!host.GetUserWorkspaceService().SetAppearance(appearance))
            return;
        (void)host.GetEditorPreferences().SetTextScale(textSize->currentData().toInt());
        ThemeRegistry& registry = host.GetThemeRegistry();
        (void)registry.Apply(appearance.theme);
        registry.SetPresentation(host.GetEditorPreferences().TextScale(), appearance.density);
    }

    void RefreshAppearance()
    {
        const AppearanceSettings& appearance = host.GetUserWorkspaceService().Appearance();
        const std::string theme = CanonicalThemeName(appearance.theme);
        for (QAbstractButton* button : themes->buttons())
        {
            const QSignalBlocker block(button);
            button->setChecked(button->property("themeName").toString().toStdString() == theme);
        }
        {
            const QSignalBlocker block(textSize);
            const int index = textSize->findData(host.GetEditorPreferences().TextScale());
            textSize->setCurrentIndex(index < 0 ? textSize->findData(100) : index);
        }
        {
            const QSignalBlocker block(density);
            const int index = density->findData(QString::fromStdString(appearance.density));
            density->setCurrentIndex(index < 0 ? 0 : index);
        }
    }

    // ── Work modes ──────────────────────────────────────────────────────────

    void RefreshWorkMode()
    {
        const EditorWorkMode* mode = FindMode(editedMode);
        if (!mode)
        {
            editedMode = host.GetEditorWorkModeService().Active().id;
            mode = FindMode(editedMode);
            if (!mode)
                return;
        }
        for (QAbstractButton* button : modeButtons->buttons())
        {
            const QSignalBlocker block(button);
            button->setChecked(button->property("modeId").toString().toStdString() == editedMode);
        }
        const bool active = host.GetEditorWorkModeService().Active().id == editedMode;
        modeScope->setText(active
            ? QStringLiteral("%1 is on now, so you see each change straight away.")
                  .arg(ModeShortName(*mode))
            : QStringLiteral("These choices apply the next time you switch to %1.")
                  .arg(ModeShortName(*mode)));

        const EffectiveWorkModePresentation effective =
            host.GetEditorPreferences().Effective(*mode);
        for (QAbstractButton* button : codeBoxViews->buttons())
        {
            const QSignalBlocker block(button);
            button->setChecked(button->property("view").toString().toStdString() ==
                               effective.codeBoxView);
        }
        QString defaultView = QString::fromStdString(mode->codeBoxView);
        for (const ViewChoice& view : kCodeBoxViews)
            if (mode->codeBoxView == view.value)
                defaultView = QString::fromLatin1(view.label);
        codeBoxDefault->setText(QStringLiteral("%1 starts on %2.")
                                    .arg(ModeShortName(*mode), defaultView));
        {
            const QSignalBlocker block(technicalDetails);
            technicalDetails->setChecked(effective.technicalDetails);
        }
        for (const auto& [command, check] : toolbarChecks)
        {
            const QSignalBlocker block(check);
            check->setChecked(std::find(effective.toolbarCommands.begin(),
                                        effective.toolbarCommands.end(), command) !=
                              effective.toolbarCommands.end());
        }
    }

    void ApplyToolbar()
    {
        std::vector<std::string> commands;
        for (const std::string& command : EditorPreferencesService::ToolbarCandidates())
        {
            const auto found = toolbarChecks.find(command);
            if (found != toolbarChecks.end() && found->second->isChecked())
                commands.push_back(command);
        }
        (void)host.GetEditorPreferences().SetToolbarCommands(editedMode, commands);
    }

    // ── Panels ──────────────────────────────────────────────────────────────

    void RefreshPanels()
    {
        const EditorWorkMode& active = host.GetEditorWorkModeService().Active();
        panelsScope->setText(QStringLiteral(
            "Panels shown in %1. Hide what you don't use; the mode itself stays the same.")
                .arg(ModeShortName(active)));
        while (QLayoutItem* item = panelRows->takeAt(0))
        {
            delete item->widget();
            delete item;
        }
        const EffectiveWorkspacePresentation presentation =
            host.GetUserWorkspaceService().Effective();
        for (const WorkspaceDockDefinition& dock : presentation.docks)
        {
            if (dock.panelId == "saga.panel.viewport" ||
                dock.panelId == "saga.panel.customize_workspace")
                continue;
            auto* check = new QCheckBox(
                QString::fromStdString(WorkModePanelDisplayName(dock.panelId)), panelList);
            check->setObjectName(QStringLiteral("SagaCustomizePanel.%1")
                                     .arg(QString::fromStdString(dock.panelId)));
            check->setChecked(dock.visible);
            QObject::connect(check, &QCheckBox::toggled, check,
                [this, panelId = dock.panelId](bool visible)
                {
                    if (host.GetUserWorkspaceService().SetPanelVisible(panelId, visible))
                        (void)host.GetCommandDispatcher().Dispatch(kApplyWorkspaceCommand);
                });
            panelRows->addWidget(check);
        }
    }

    // ── Layouts ─────────────────────────────────────────────────────────────

    void RefreshLayouts(const std::string& select = {})
    {
        const std::string current = select.empty()
            ? (layouts->currentItem()
                   ? layouts->currentItem()->data(Qt::UserRole).toString().toStdString()
                   : std::string{})
            : select;
        const QSignalBlocker block(layouts);
        layouts->clear();
        const UserWorkspaceState& state = host.GetUserWorkspaceService().State();
        for (const WorkspaceDefinition& workspace : state.namedWorkspaces)
        {
            const EditorWorkMode* mode = FindMode(workspace.modeId);
            QString text = QString::fromStdString(workspace.displayName);
            if (mode)
                text += QStringLiteral("  ·  Based on %1").arg(ModeShortName(*mode));
            if (workspace.id == state.currentWorkspaceId)
                text += QStringLiteral("  ·  In use");
            auto* item = new QListWidgetItem(text, layouts);
            item->setData(Qt::UserRole, QString::fromStdString(workspace.id));
            if (mode)
                item->setIcon(MakeEditorIcon(WorkModeIcon(mode->iconRole)));
            if (workspace.id == current)
                layouts->setCurrentItem(item);
        }
        UpdateLayoutButtons();
    }

    void UpdateLayoutButtons()
    {
        const bool selected = layouts->currentItem() != nullptr;
        useLayout->setEnabled(selected);
        renameLayout->setEnabled(selected);
        deleteLayout->setEnabled(selected);
        exportLayout->setEnabled(selected);
    }

    std::string SelectedLayout() const
    {
        return layouts->currentItem()
            ? layouts->currentItem()->data(Qt::UserRole).toString().toStdString()
            : std::string{};
    }

    const WorkspaceDefinition* FindLayout(const std::string& id) const
    {
        for (const WorkspaceDefinition& workspace :
             host.GetUserWorkspaceService().State().namedWorkspaces)
            if (workspace.id == id)
                return &workspace;
        return nullptr;
    }

    void UseLayout(const std::string& id)
    {
        const WorkspaceDefinition* workspace = FindLayout(id);
        if (!workspace)
            return;
        const std::string modeId = workspace->modeId;
        // A layout belongs to the mode it was saved in; switch to that mode
        // first, so the layout opens with the mode's own blocks and tools.
        if (host.GetEditorWorkModeService().Active().id != modeId)
            (void)host.GetCommandDispatcher().Dispatch("saga.command.authoring." + modeId);
        if (host.GetUserWorkspaceService().Load(id))
        {
            (void)host.GetCommandDispatcher().Dispatch(kApplyWorkspaceCommand);
            layoutStatus->setText(QStringLiteral("Using %1.")
                .arg(QString::fromStdString(FindLayout(id)->displayName)));
        }
        else
            layoutStatus->setText(QStringLiteral("That layout could not be opened."));
    }
};

CustomizeEditorDialog::CustomizeEditorDialog(EditorHost& host, QWidget* parent)
    : QDialog(parent), m_impl(std::make_unique<Impl>(host))
{
    setObjectName(QStringLiteral("SagaCustomizeEditor"));
    setWindowTitle(QStringLiteral("Customize Editor"));
    resize(820, 560);
    Impl& d = *m_impl;

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 12);
    auto* body = new QHBoxLayout();
    body->setSpacing(0);
    outer->addLayout(body, 1);

    d.navigation = new QListWidget(this);
    d.navigation->setObjectName(QStringLiteral("SagaCustomizeEditorNav"));
    d.navigation->setFixedWidth(180);
    SetStyleRole(d.navigation, "settingsNav");
    body->addWidget(d.navigation);
    d.pages = new QStackedWidget(this);
    body->addWidget(d.pages, 1);

    // ── Appearance ──────────────────────────────────────────────────────────
    d.AddPage(kAppearancePage, QStringLiteral("Appearance"));
    {
        QVBoxLayout* column = MakePage(d.pages, kAppearancePage, QStringLiteral("Appearance"),
            QStringLiteral("How the editor looks. Saga keeps one accent color, so buttons "
                           "and focus look the same in every project."));
        QWidget* page = column->parentWidget();
        column->addWidget(MakeKickerLabel(QStringLiteral("Theme"), page));
        d.themes = new QButtonGroup(this);
        d.themes->setExclusive(true);
        for (const ThemeChoice& choice : kThemeChoices)
        {
            auto* radio = new QRadioButton(QString::fromLatin1(choice.label), page);
            radio->setObjectName(QStringLiteral("SagaCustomizeTheme.%1")
                                     .arg(QString::fromLatin1(choice.key)));
            radio->setProperty("themeName", QString::fromLatin1(choice.themeName));
            d.themes->addButton(radio);
            column->addWidget(radio);
        }
        column->addSpacing(12);
        column->addWidget(MakeKickerLabel(QStringLiteral("Text size"), page));
        d.textSize = new QComboBox(page);
        d.textSize->setObjectName(QStringLiteral("SagaCustomizeTextSize"));
        for (int scale : EditorPreferencesService::TextScales())
            d.textSize->addItem(scale == 100 ? QStringLiteral("100% (standard)")
                                             : QStringLiteral("%1%").arg(scale), scale);
        column->addWidget(d.textSize, 0, Qt::AlignLeft);
        column->addSpacing(12);
        column->addWidget(MakeKickerLabel(QStringLiteral("Spacing"), page));
        d.density = new QComboBox(page);
        d.density->setObjectName(QStringLiteral("SagaCustomizeDensity"));
        for (const DensityChoice& choice : kDensityChoices)
            d.density->addItem(QString::fromLatin1(choice.label),
                               QString::fromLatin1(choice.value));
        column->addWidget(d.density, 0, Qt::AlignLeft);
        column->addWidget(Note(QStringLiteral(
            "Compact fits more on a small screen. Roomy gives buttons more space."),
            "faint", page));
        column->addStretch(1);

        QObject::connect(d.themes, &QButtonGroup::buttonClicked, this,
                         [this](QAbstractButton*) { m_impl->ApplyAppearance(); });
        QObject::connect(d.textSize, &QComboBox::currentIndexChanged, this,
                         [this](int) { m_impl->ApplyAppearance(); });
        QObject::connect(d.density, &QComboBox::currentIndexChanged, this,
                         [this](int) { m_impl->ApplyAppearance(); });
    }

    // ── Work modes ──────────────────────────────────────────────────────────
    d.AddPage(kWorkModesPage, QStringLiteral("Work modes"));
    {
        QVBoxLayout* column = MakePage(d.pages, kWorkModesPage, QStringLiteral("Work modes"),
            QStringLiteral("Tune what each mode shows. Quick, Balanced and Full Control "
                           "keep their own blocks and tools; this only changes what you see."));
        QWidget* page = column->parentWidget();
        auto* modeRow = new QHBoxLayout();
        modeRow->setSpacing(8);
        d.modeButtons = new QButtonGroup(this);
        d.modeButtons->setExclusive(true);
        for (const EditorWorkMode& mode : host.GetEditorWorkModeService().Modes())
        {
            auto* button = new QToolButton(page);
            button->setObjectName(QStringLiteral("SagaCustomizeMode.%1")
                                      .arg(QString::fromStdString(mode.id)));
            button->setProperty("modeId", QString::fromStdString(mode.id));
            button->setText(ModeShortName(mode));
            button->setToolTip(QString::fromStdString(mode.tagline));
            button->setCheckable(true);
            button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            button->setIconSize(QSize(20, 20));
            SetButtonKind(button, "mode");
            BindThemedIcon(button, [button](const QIcon& icon) { button->setIcon(icon); },
                           WorkModeIcon(mode.iconRole), EditorIconSurface::Theme,
                           EditorIconColor::Category, 20);
            d.modeButtons->addButton(button);
            modeRow->addWidget(button);
        }
        modeRow->addStretch(1);
        column->addLayout(modeRow);
        d.modeScope = Note({}, "faint", page);
        d.modeScope->setObjectName(QStringLiteral("SagaCustomizeModeScope"));
        column->addWidget(d.modeScope);
        column->addSpacing(12);

        column->addWidget(MakeKickerLabel(QStringLiteral("Code Box opens on"), page));
        d.codeBoxViews = new QButtonGroup(this);
        d.codeBoxViews->setExclusive(true);
        for (const ViewChoice& view : kCodeBoxViews)
        {
            auto* radio = new QRadioButton(QString::fromLatin1(view.label), page);
            radio->setObjectName(QStringLiteral("SagaCustomizeCodeBoxView.%1")
                                     .arg(QString::fromLatin1(view.value)));
            radio->setProperty("view", QString::fromLatin1(view.value));
            d.codeBoxViews->addButton(radio);
            column->addWidget(radio);
        }
        d.codeBoxDefault = Note({}, "faint", page);
        column->addWidget(d.codeBoxDefault);
        column->addSpacing(12);

        column->addWidget(MakeKickerLabel(QStringLiteral("Technical details"), page));
        d.technicalDetails = new QCheckBox(QStringLiteral(
            "Show code navigation tools in the Code Box (definition, references, symbols)"),
            page);
        d.technicalDetails->setObjectName(QStringLiteral("SagaCustomizeTechnicalDetails"));
        column->addWidget(d.technicalDetails);
        column->addSpacing(12);

        column->addWidget(MakeKickerLabel(QStringLiteral("Toolbar"), page));
        for (const std::string& command : EditorPreferencesService::ToolbarCandidates())
        {
            const bool required = command == EditorPreferencesService::RequiredToolbarCommand;
            QString label = QString::fromStdString(
                EditorPreferencesService::ToolbarCommandLabel(command));
            if (required)
                label += QStringLiteral(" (always shown)");
            auto* check = new QCheckBox(label, page);
            check->setObjectName(QStringLiteral("SagaCustomizeToolbar.%1")
                                     .arg(QString::fromStdString(command)));
            check->setEnabled(!required);
            d.toolbarChecks[command] = check;
            column->addWidget(check);
            QObject::connect(check, &QCheckBox::toggled, this,
                             [this](bool) { m_impl->ApplyToolbar(); });
        }
        column->addSpacing(12);
        auto* resetMode = new QPushButton(QStringLiteral("Use this mode's defaults"), page);
        resetMode->setObjectName(QStringLiteral("SagaCustomizeResetMode"));
        column->addWidget(resetMode, 0, Qt::AlignLeft);
        column->addStretch(1);

        QObject::connect(d.modeButtons, &QButtonGroup::buttonClicked, this,
            [this](QAbstractButton* button)
            {
                m_impl->editedMode = button->property("modeId").toString().toStdString();
                m_impl->RefreshWorkMode();
            });
        QObject::connect(d.codeBoxViews, &QButtonGroup::buttonClicked, this,
            [this](QAbstractButton* button)
            {
                (void)m_impl->host.GetEditorPreferences().SetCodeBoxView(
                    m_impl->editedMode, button->property("view").toString().toStdString());
            });
        QObject::connect(d.technicalDetails, &QCheckBox::toggled, this,
            [this](bool visible)
            {
                (void)m_impl->host.GetEditorPreferences().SetTechnicalDetails(
                    m_impl->editedMode, visible);
            });
        QObject::connect(resetMode, &QPushButton::clicked, this, [this]
        {
            m_impl->host.GetEditorPreferences().ResetMode(m_impl->editedMode);
            m_impl->RefreshWorkMode();
        });
    }

    // ── Panels ──────────────────────────────────────────────────────────────
    d.AddPage(kPanelsPage, QStringLiteral("Panels"));
    {
        QVBoxLayout* column = MakePage(d.pages, kPanelsPage, QStringLiteral("Panels"), {});
        QWidget* page = column->parentWidget();
        d.panelsScope = Note({}, "muted", page);
        column->addWidget(d.panelsScope);
        d.panelList = new QWidget(page);
        d.panelRows = new QVBoxLayout(d.panelList);
        d.panelRows->setContentsMargins(0, 4, 0, 4);
        column->addWidget(d.panelList);
        column->addSpacing(12);
        auto* resetPanels = new QPushButton(QStringLiteral("Put panels back where the mode has them"),
                                            page);
        resetPanels->setObjectName(QStringLiteral("SagaCustomizeResetPanels"));
        column->addWidget(resetPanels, 0, Qt::AlignLeft);
        column->addStretch(1);
        QObject::connect(resetPanels, &QPushButton::clicked, this, [this]
        {
            (void)m_impl->host.GetUserWorkspaceService().ResetModeDefaults();
            (void)m_impl->host.GetCommandDispatcher().Dispatch(kApplyWorkspaceCommand);
            m_impl->RefreshPanels();
            m_impl->RefreshLayouts();
        });
    }

    // ── Shortcuts ───────────────────────────────────────────────────────────
    d.AddPage(kShortcutsPage, QStringLiteral("Shortcuts"));
    {
        QVBoxLayout* column = MakePage(d.pages, kShortcutsPage, QStringLiteral("Shortcuts"),
            QStringLiteral("Change the keys for any command."));
        d.shortcuts = std::make_unique<ShortcutPreferencesPanel>(host);
        d.shortcuts->OnInit();
        if (QWidget* widget = d.shortcuts->Widget())
            column->addWidget(widget, 1);
    }

    // ── My layouts ──────────────────────────────────────────────────────────
    d.AddPage(kLayoutsPage, QStringLiteral("My layouts"));
    {
        QVBoxLayout* column = MakePage(d.pages, kLayoutsPage, QStringLiteral("My layouts"),
            QStringLiteral("Save where your panels are and come back to it. Each layout "
                           "keeps the mode it was made in."));
        QWidget* page = column->parentWidget();
        d.layouts = new QListWidget(page);
        d.layouts->setObjectName(QStringLiteral("SagaCustomizeLayouts"));
        d.layouts->setMinimumHeight(180);
        column->addWidget(d.layouts);
        auto* buttons = new QHBoxLayout();
        buttons->setSpacing(6);
        auto* save = new QPushButton(QStringLiteral("Save current layout…"), page);
        save->setObjectName(QStringLiteral("SagaCustomizeLayoutSave"));
        d.useLayout = new QPushButton(QStringLiteral("Use"), page);
        d.useLayout->setObjectName(QStringLiteral("SagaCustomizeLayoutUse"));
        d.renameLayout = new QPushButton(QStringLiteral("Rename…"), page);
        d.renameLayout->setObjectName(QStringLiteral("SagaCustomizeLayoutRename"));
        d.deleteLayout = new QPushButton(QStringLiteral("Delete"), page);
        d.deleteLayout->setObjectName(QStringLiteral("SagaCustomizeLayoutDelete"));
        d.exportLayout = new QPushButton(QStringLiteral("Export…"), page);
        d.exportLayout->setObjectName(QStringLiteral("SagaCustomizeLayoutExport"));
        auto* importButton = new QPushButton(QStringLiteral("Import…"), page);
        importButton->setObjectName(QStringLiteral("SagaCustomizeLayoutImport"));
        for (QPushButton* button : {save, d.useLayout, d.renameLayout, d.deleteLayout,
                                    d.exportLayout, importButton})
            buttons->addWidget(button);
        buttons->addStretch(1);
        column->addLayout(buttons);
        d.layoutStatus = Note({}, "faint", page);
        d.layoutStatus->setObjectName(QStringLiteral("SagaCustomizeLayoutStatus"));
        column->addWidget(d.layoutStatus);
        column->addStretch(1);

        QObject::connect(d.layouts, &QListWidget::currentItemChanged, this,
                         [this] { m_impl->UpdateLayoutButtons(); });
        QObject::connect(d.layouts, &QListWidget::itemActivated, this,
                         [this] { m_impl->UseLayout(m_impl->SelectedLayout()); Refresh(); });
        QObject::connect(save, &QPushButton::clicked, this, [this]
        {
            bool accepted = false;
            const QString name = QInputDialog::getText(this, QStringLiteral("Save layout"),
                QStringLiteral("Name"), QLineEdit::Normal, {}, &accepted).trimmed();
            if (!accepted || name.isEmpty())
                return;
            Impl& impl = *m_impl;
            (void)impl.host.GetCommandDispatcher().Dispatch(kCaptureWorkspaceCommand);
            if (impl.host.GetUserWorkspaceService().SaveAs(name.toStdString()))
            {
                (void)impl.host.GetCommandDispatcher().Dispatch(kApplyWorkspaceCommand);
                impl.layoutStatus->setText(QStringLiteral("Saved %1.").arg(name));
            }
            else
                impl.layoutStatus->setText(QStringLiteral(
                    "Couldn't save. Try a short name with letters or numbers that isn't used yet."));
            impl.RefreshLayouts(impl.host.GetUserWorkspaceService().State().currentWorkspaceId);
        });
        QObject::connect(d.useLayout, &QPushButton::clicked, this, [this]
        {
            m_impl->UseLayout(m_impl->SelectedLayout());
            Refresh();
        });
        QObject::connect(d.renameLayout, &QPushButton::clicked, this, [this]
        {
            Impl& impl = *m_impl;
            const std::string id = impl.SelectedLayout();
            const WorkspaceDefinition* workspace = impl.FindLayout(id);
            if (!workspace)
                return;
            bool accepted = false;
            const QString name = QInputDialog::getText(this, QStringLiteral("Rename layout"),
                QStringLiteral("Name"), QLineEdit::Normal,
                QString::fromStdString(workspace->displayName), &accepted).trimmed();
            if (!accepted || name.isEmpty())
                return;
            if (!impl.host.GetUserWorkspaceService().Rename(id, name.toStdString()))
                impl.layoutStatus->setText(QStringLiteral("Couldn't rename that layout."));
            impl.RefreshLayouts(id);
        });
        QObject::connect(d.deleteLayout, &QPushButton::clicked, this, [this]
        {
            Impl& impl = *m_impl;
            const std::string id = impl.SelectedLayout();
            const WorkspaceDefinition* workspace = impl.FindLayout(id);
            if (!workspace)
                return;
            const auto answer = QMessageBox::question(this, QStringLiteral("Delete layout?"),
                QStringLiteral("Delete %1? Your project is not changed.")
                    .arg(QString::fromStdString(workspace->displayName)));
            if (answer != QMessageBox::Yes)
                return;
            if (impl.host.GetUserWorkspaceService().Delete(id))
                (void)impl.host.GetCommandDispatcher().Dispatch(kApplyWorkspaceCommand);
            impl.RefreshLayouts();
        });
        QObject::connect(d.exportLayout, &QPushButton::clicked, this, [this]
        {
            Impl& impl = *m_impl;
            const std::string id = impl.SelectedLayout();
            const WorkspaceDefinition* workspace = impl.FindLayout(id);
            if (!workspace)
                return;
            const QString path = QFileDialog::getSaveFileName(this,
                QStringLiteral("Export layout"),
                QString::fromStdString(workspace->id) + QStringLiteral(".sagalayout"),
                QString::fromLatin1(kLayoutFileFilter));
            if (path.isEmpty())
                return;
            impl.layoutStatus->setText(
                impl.host.GetUserWorkspaceService().Export(id, path.toStdString())
                    ? QStringLiteral("Exported to %1.").arg(path)
                    : QStringLiteral("Couldn't write that file."));
        });
        QObject::connect(importButton, &QPushButton::clicked, this, [this]
        {
            Impl& impl = *m_impl;
            const QString path = QFileDialog::getOpenFileName(this,
                QStringLiteral("Import layout"), {}, QString::fromLatin1(kLayoutFileFilter));
            if (path.isEmpty())
                return;
            const auto imported = impl.host.GetUserWorkspaceService().Import(path.toStdString());
            impl.layoutStatus->setText(imported
                ? QStringLiteral("Imported. Select it and press Use to open it.")
                : QStringLiteral("That file isn't a Saga layout this editor can read."));
            impl.RefreshLayouts(imported.value_or(std::string{}));
        });
    }

    auto* close = new QDialogButtonBox(QDialogButtonBox::Close, this);
    close->setContentsMargins(24, 0, 24, 0);
    outer->addWidget(close);
    QObject::connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);
    QObject::connect(d.navigation, &QListWidget::currentRowChanged, d.pages,
                     &QStackedWidget::setCurrentIndex);

    Refresh();
    d.navigation->setCurrentRow(0);
}

CustomizeEditorDialog::~CustomizeEditorDialog()
{
    // The shortcut page's widget points into its panel: remove it first.
    if (m_impl->shortcuts)
        delete m_impl->shortcuts->Widget();
}

void CustomizeEditorDialog::ShowPage(const QString& pageId)
{
    const auto found = std::find(m_impl->pageIds.begin(), m_impl->pageIds.end(), pageId);
    if (found != m_impl->pageIds.end())
        m_impl->navigation->setCurrentRow(static_cast<int>(found - m_impl->pageIds.begin()));
}

void CustomizeEditorDialog::Refresh()
{
    m_impl->RefreshAppearance();
    m_impl->RefreshWorkMode();
    m_impl->RefreshPanels();
    m_impl->RefreshLayouts();
}

} // namespace SagaEditor
