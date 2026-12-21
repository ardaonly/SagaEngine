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
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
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

constexpr ViewChoice kBlockDepths[] = {
    {"high", "High blocks: plain sentences"},
    {"mixed", "Mixed: sentences, with the exact engine blocks beside them"},
    {"low", "Low blocks: the exact engine calls"},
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
    QComboBox* blockLook = nullptr;
    QCheckBox* blockValuePanel = nullptr;

    // Work modes
    std::string editedMode;
    QButtonGroup* modeButtons = nullptr;
    QLabel* modeScope = nullptr;
    QButtonGroup* codeBoxViews = nullptr;
    QButtonGroup* blockDepths = nullptr;
    QLabel* blockDepthDefault = nullptr;
    QLabel* codeBoxDefault = nullptr;
    QCheckBox* technicalDetails = nullptr;
    QComboBox* networkCost = nullptr;
    std::map<std::string, QCheckBox*> toolbarChecks;

    // Panels
    QLabel* panelsScope = nullptr;
    QWidget* panelList = nullptr;
    QVBoxLayout* panelRows = nullptr;

    // Shortcuts
    std::unique_ptr<ShortcutPreferencesPanel> shortcuts;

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
        {
            const QSignalBlocker block(blockLook);
            const int index = blockLook->findData(
                QString::fromStdString(host.GetEditorPreferences().BlockLook()));
            blockLook->setCurrentIndex(index < 0 ? 0 : index);
        }
        {
            const QSignalBlocker block(blockValuePanel);
            blockValuePanel->setChecked(host.GetEditorPreferences().BlockValuePanel());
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
        for (QAbstractButton* button : blockDepths->buttons())
        {
            const QSignalBlocker block(button);
            button->setChecked(button->property("depth").toString().toStdString() ==
                               effective.blockDepth);
        }
        QString defaultDepth = QString::fromStdString(mode->blockDepth);
        for (const ViewChoice& depth : kBlockDepths)
            if (mode->blockDepth == depth.value)
                defaultDepth = QString::fromLatin1(depth.label).section(QLatin1Char(':'), 0, 0);
        blockDepthDefault->setText(QStringLiteral(
            "%1 starts on %2. The Code Box can switch level at any time.")
                                       .arg(ModeShortName(*mode), defaultDepth));
        {
            const QSignalBlocker block(technicalDetails);
            technicalDetails->setChecked(effective.technicalDetails);
        }
        {
            const QSignalBlocker block(networkCost);
            const int index = networkCost->findData(QString::fromStdString(effective.networkCost));
            networkCost->setCurrentIndex(index < 0 ? 0 : index);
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
        column->addSpacing(12);
        column->addWidget(MakeKickerLabel(QStringLiteral("Blocks"), page));
        d.blockLook = new QComboBox(page);
        d.blockLook->setObjectName(QStringLiteral("SagaCustomizeBlockLook"));
        d.blockLook->setAccessibleName(QStringLiteral("Block look"));
        d.blockLook->addItem(QStringLiteral("Match the theme (Saga Day, Saga Night)"), QString());
        d.blockLook->addItem(QStringLiteral("Swiss label"), QStringLiteral("swiss"));
        d.blockLook->addItem(QStringLiteral("Code line"), QStringLiteral("code"));
        d.blockLook->addItem(QStringLiteral("Soft puzzle"), QStringLiteral("puzzle"));
        column->addWidget(d.blockLook, 0, Qt::AlignLeft);
        column->addWidget(Note(QStringLiteral(
            "How behavior blocks look in the Code Box. Saga Day draws labels on a light "
            "theme, Saga Night draws code lines on a dark one."),
            "faint", page));
        column->addSpacing(8);
        d.blockValuePanel = new QCheckBox(QStringLiteral("Open a dial or slider for turns, distances and times"), page);
        d.blockValuePanel->setObjectName(QStringLiteral("SagaCustomizeBlockValuePanel"));
        column->addWidget(d.blockValuePanel, 0, Qt::AlignLeft);
        column->addWidget(Note(QStringLiteral(
            "In Quick's blocks, choosing such a number opens a panel beside it. "
            "Off, every number is typed where it stands."),
            "faint", page));
        column->addStretch(1);
        QObject::connect(d.blockValuePanel, &QCheckBox::toggled, this, [this](bool shown)
        { (void)m_impl->host.GetEditorPreferences().SetBlockValuePanel(shown); });
        QObject::connect(d.blockLook, &QComboBox::currentIndexChanged, this, [this](int)
        {
            (void)m_impl->host.GetEditorPreferences().SetBlockLook(
                m_impl->blockLook->currentData().toString().toStdString());
        });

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

        column->addWidget(MakeKickerLabel(QStringLiteral("Blocks show"), page));
        d.blockDepths = new QButtonGroup(this);
        d.blockDepths->setExclusive(true);
        for (const ViewChoice& depth : kBlockDepths)
        {
            auto* radio = new QRadioButton(QString::fromLatin1(depth.label), page);
            radio->setObjectName(QStringLiteral("SagaCustomizeBlockDepth.%1")
                                     .arg(QString::fromLatin1(depth.value)));
            radio->setProperty("depth", QString::fromLatin1(depth.value));
            d.blockDepths->addButton(radio);
            column->addWidget(radio);
        }
        d.blockDepthDefault = Note({}, "faint", page);
        column->addWidget(d.blockDepthDefault);
        column->addSpacing(12);

        column->addWidget(MakeKickerLabel(QStringLiteral("Technical details"), page));
        d.technicalDetails = new QCheckBox(QStringLiteral(
            "Show code navigation tools in the Code Box (definition, references, symbols)"),
            page);
        d.technicalDetails->setObjectName(QStringLiteral("SagaCustomizeTechnicalDetails"));
        column->addWidget(d.technicalDetails);
        column->addSpacing(12);

        // Real numbers from the running game, never a guess, so a creator
        // can see when the simple way costs too much.
        column->addWidget(MakeKickerLabel(QStringLiteral("Network cost in Play"), page));
        d.networkCost = new QComboBox(page);
        d.networkCost->setObjectName(QStringLiteral("SagaCustomizeNetworkCost"));
        d.networkCost->setAccessibleName(QStringLiteral("When to show network cost"));
        d.networkCost->addItem(QStringLiteral("Only where it is expensive"),
                               QStringLiteral("expensive"));
        d.networkCost->addItem(QStringLiteral("For every object that sends"),
                               QStringLiteral("always"));
        d.networkCost->addItem(QStringLiteral("Never"), QStringLiteral("off"));
        column->addWidget(d.networkCost, 0, Qt::AlignLeft);
        column->addWidget(Note(QStringLiteral(
            "When you play with players, the Hierarchy shows what each object really sends "
            "each second, and warns when something goes to every player every frame."),
            "faint", page));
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
        QObject::connect(d.blockDepths, &QButtonGroup::buttonClicked, this,
            [this](QAbstractButton* button)
            {
                (void)m_impl->host.GetEditorPreferences().SetBlockDepth(
                    m_impl->editedMode, button->property("depth").toString().toStdString());
            });
        QObject::connect(d.technicalDetails, &QCheckBox::toggled, this,
            [this](bool visible)
            {
                (void)m_impl->host.GetEditorPreferences().SetTechnicalDetails(
                    m_impl->editedMode, visible);
                // Network cost follows technical details until chosen.
                m_impl->RefreshWorkMode();
            });
        QObject::connect(d.networkCost, &QComboBox::currentIndexChanged, this, [this](int)
        {
            (void)m_impl->host.GetEditorPreferences().SetNetworkCost(
                m_impl->editedMode, m_impl->networkCost->currentData().toString().toStdString());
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
}

} // namespace SagaEditor
