// SPDX-License-Identifier: MPL-2.0
/// @file SagaNewProjectDialog.cpp
/// @brief Single-window new project form.

#include "Launcher/SagaNewProjectDialog.h"

#include "SagaEditorQt/EditorStyle.h"

#include "SagaEngine/Core/Platform/ErrorText.h"

#include <QButtonGroup>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStandardPaths>
#include <QVBoxLayout>

#include <span>

namespace SagaProduct
{
namespace
{
struct TemplateChoice
{
    SagaEditor::ProjectTemplateId id;
    const char* key;
    const char* label;
    const char* description;
};

constexpr TemplateChoice kTemplates[] = {
    {SagaEditor::ProjectTemplateId::Empty, "3d", "3D",
     "Build with 3D models on a ground plane. Orbit the camera to see depth."},
    {SagaEditor::ProjectTemplateId::Empty2D, "2d", "2D",
     "Start with a flat camera and a Sagox sprite. Arrange images in the 2D view."},
};

// Learn creates a new project from one specific example.
constexpr TemplateChoice kTutorial[] = {
    {SagaEditor::ProjectTemplateId::StarterArena, "starter-arena", "First game",
     "Press Play, walk with WASD and press E to open the door. You can edit your copy."},
    {SagaEditor::ProjectTemplateId::CoinRushArena, "coin-rush-arena", "Coin Rush Arena",
     "Choose Server + 2 Players beside Play, then press Play. Press Space in a player window to race."},
};

QString FolderNameProblem(const QString& name)
{
    if (name.isEmpty())
        return QStringLiteral("Enter a project name.");
    if (name.size() > 64)
        return QStringLiteral("Use a name of 64 characters or fewer.");
    static const QString forbidden = QStringLiteral("<>:\"/\\|?*");
    for (const QChar c : name)
        if (forbidden.contains(c) || c.unicode() < 32)
            return QStringLiteral("A project name cannot contain < > : \" / \\ | ? *");
    if (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' ')))
        return QStringLiteral("A project name cannot end with a dot or a space.");
    return {};
}

QLabel* FieldLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    SagaEditor::SetStyleRole(label, "muted");
    return label;
}
} // namespace

std::filesystem::path SagaNewProjectDialog::DefaultLocation()
{
    const QString documents =
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    return std::filesystem::path(documents.toStdWString()) / "Saga Projects";
}

SagaNewProjectDialog::SagaNewProjectDialog(
    SagaEditor::ProjectTemplateId initialTemplate, QWidget* parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("SagaNewProjectDialog"));
    setWindowTitle(QStringLiteral("New project"));
    setModal(true);
    setMinimumWidth(520);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(24, 24, 24, 24);
    root->setSpacing(4);

    root->addWidget(SagaEditor::MakeKickerLabel(QStringLiteral("New project"), this));
    auto* title = new QLabel(QStringLiteral("Name your game and choose where it lives."), this);
    SagaEditor::SetStyleRole(title, "sectionTitle");
    root->addWidget(title);
    root->addSpacing(16);

    root->addWidget(FieldLabel(QStringLiteral("Kind of game"), this));
    auto* templateRow = new QHBoxLayout();
    templateRow->setSpacing(8);
    templates_ = new QButtonGroup(this);
    templates_->setExclusive(true);
    auto* templateDescription = new QLabel(this);
    SagaEditor::SetStyleRole(templateDescription, "muted");
    templateDescription->setWordWrap(true);
    const bool tutorial = initialTemplate == SagaEditor::ProjectTemplateId::StarterArena ||
                          initialTemplate == SagaEditor::ProjectTemplateId::CoinRushArena;
    const std::span<const TemplateChoice> choices = tutorial ?
        std::span<const TemplateChoice>(kTutorial) : std::span<const TemplateChoice>(kTemplates);
    for (const auto& choice : choices)
    {
        if (tutorial && choice.id != initialTemplate)
            continue;
        auto* chip = new QPushButton(QString::fromLatin1(choice.label), this);
        chip->setObjectName(QStringLiteral("SagaNewProjectTemplate.%1")
            .arg(QString::fromLatin1(choice.key)));
        chip->setCheckable(true);
        SagaEditor::SetButtonKind(chip, "chip");
        templates_->addButton(chip, static_cast<int>(choice.id));
        templateRow->addWidget(chip);
        if (choice.id == initialTemplate)
            chip->setChecked(true);
    }
    if (!templates_->checkedButton())
        templates_->buttons().front()->setChecked(true);
    templateRow->addStretch();
    root->addLayout(templateRow);
    root->addSpacing(4);
    root->addWidget(templateDescription);
    root->addSpacing(16);

    root->addWidget(FieldLabel(QStringLiteral("Name"), this));
    const auto base = tutorial ? templates_->checkedButton()->text() : QStringLiteral("My Game");
    name_ = new QLineEdit(SuggestedName(base, DefaultLocation()), this);
    name_->setObjectName(QStringLiteral("SagaNewProjectName"));
    name_->selectAll();
    root->addWidget(name_);
    root->addSpacing(12);

    root->addWidget(FieldLabel(QStringLiteral("Location"), this));
    auto* locationRow = new QHBoxLayout();
    locationRow->setSpacing(8);
    location_ = new QLineEdit(QString::fromStdWString(DefaultLocation().wstring()), this);
    location_->setObjectName(QStringLiteral("SagaNewProjectLocation"));
    auto* browse = new QPushButton(QStringLiteral("Browse…"), this);
    browse->setObjectName(QStringLiteral("SagaNewProjectBrowse"));
    locationRow->addWidget(location_, 1);
    locationRow->addWidget(browse);
    root->addLayout(locationRow);
    root->addSpacing(4);

    destination_ = new QLabel(this);
    destination_->setObjectName(QStringLiteral("SagaNewProjectDestination"));
    SagaEditor::SetStyleRole(destination_, "faint");
    destination_->setWordWrap(true);
    root->addWidget(destination_);
    problem_ = new QLabel(this);
    problem_->setObjectName(QStringLiteral("SagaNewProjectProblem"));
    SagaEditor::SetStyleRole(problem_, "danger");
    problem_->setWordWrap(true);
    root->addWidget(problem_);

    root->addSpacing(20);
    auto* buttons = new QHBoxLayout();
    buttons->addStretch();
    auto* cancel = new QPushButton(QStringLiteral("Cancel"), this);
    create_ = new QPushButton(QStringLiteral("Create project"), this);
    create_->setObjectName(QStringLiteral("SagaNewProjectCreate"));
    SagaEditor::SetButtonKind(create_, "primary");
    create_->setDefault(true);
    buttons->addWidget(cancel);
    buttons->addWidget(create_);
    root->addLayout(buttons);

    const auto describeTemplate = [this, templateDescription, choices]
    {
        for (const auto& choice : choices)
            if (templates_->checkedId() == static_cast<int>(choice.id))
                templateDescription->setText(QString::fromLatin1(choice.description));
    };
    describeTemplate();

    QObject::connect(templates_, &QButtonGroup::idClicked, this, describeTemplate);
    QObject::connect(name_, &QLineEdit::textChanged, this, [this] { Validate(); });
    QObject::connect(location_, &QLineEdit::textChanged, this, [this] { Validate(); });
    QObject::connect(browse, &QPushButton::clicked, this, [this]
    {
        const QString chosen = QFileDialog::getExistingDirectory(
            this, QStringLiteral("Choose where to keep the project"), location_->text());
        if (!chosen.isEmpty())
            location_->setText(QDir::toNativeSeparators(chosen));
    });
    QObject::connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    QObject::connect(create_, &QPushButton::clicked, this, [this]
    {
        Validate();
        if (!create_->isEnabled())
            return;
        // The parent folder (e.g. Documents\Saga Projects) may not exist yet.
        std::error_code error;
        std::filesystem::create_directories(
            std::filesystem::path(location_->text().trimmed().toStdWString()), error);
        if (error)
        {
            problem_->setText(QStringLiteral("Could not create the folder: %1. Choose another location.")
                .arg(QString::fromStdString(SagaEngine::Core::ErrorText(error))));
            return;
        }
        accept();
    });
    Validate();
}

QString SagaNewProjectDialog::SuggestedName(const QString& base, const std::filesystem::path& folder)
{
    for (int number = 1; number <= 100; ++number)
    {
        const auto name = number == 1 ? base : QStringLiteral("%1 %2").arg(base).arg(number);
        std::error_code error;
        if (!std::filesystem::exists(folder / name.toStdWString(), error))
            return name;
    }
    return base; // Validation will ask the user to pick another name.
}

QString SagaNewProjectDialog::DestinationProblem(const QString& name, const std::filesystem::path& location)
{
    QString problem = FolderNameProblem(name);
    if (!problem.isEmpty()) return problem;
    if (location.empty()) return QStringLiteral("Choose a location.");
    std::error_code error;
    if (std::filesystem::exists(location / name.toStdWString(), error))
        return QStringLiteral("A folder with this name already exists here. Choose another name.");
    return {};
}

void SagaNewProjectDialog::Validate()
{
    const QString name = name_->text().trimmed();
    const QString location = location_->text().trimmed();
    const std::filesystem::path folder(location.toStdWString());
    const QString problem = DestinationProblem(name, folder);
    std::filesystem::path destination;
    if (FolderNameProblem(name).isEmpty() && !location.isEmpty())
        destination = folder / name.toStdWString();
    destination_->setText(destination.empty() ? QString() :
        QStringLiteral("Saga creates %1").arg(QString::fromStdWString(destination.wstring())));
    problem_->setText(problem);
    create_->setEnabled(problem.isEmpty());
}

SagaEditor::ProjectCreationPrompt SagaNewProjectDialog::Prompt() const
{
    const QString name = name_->text().trimmed();
    SagaEditor::ProjectCreationPrompt prompt;
    prompt.displayName = name.toStdString();
    prompt.destination =
        std::filesystem::path(location_->text().trimmed().toStdWString()) / name.toStdWString();
    prompt.templateId = static_cast<SagaEditor::ProjectTemplateId>(templates_->checkedId());
    return prompt;
}

std::optional<SagaEditor::ProjectCreationPrompt> SagaNewProjectDialog::Ask(
    QWidget* parent, SagaEditor::ProjectTemplateId initialTemplate)
{
    SagaNewProjectDialog dialog(initialTemplate, parent);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return dialog.Prompt();
}

} // namespace SagaProduct
