// SPDX-License-Identifier: MPL-2.0
/// @file SagaProjectsPage.cpp
/// @brief Home's Projects page.

#include "Launcher/SagaProjectsPage.h"

#include "Launcher/SagaNewProjectDialog.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <system_error>

namespace SagaProduct
{
namespace
{
QLabel* RoleText(const QString& text, const char* role, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    SagaEditor::SetStyleRole(label, role);
    return label;
}

struct TemplateChoice
{
    SagaEditor::ProjectTemplateId id;
    const char* objectName;
    const char* title;
    const char* description;
    SagaEditor::EditorIcon icon;
};

constexpr TemplateChoice kTemplates[] = {
    {SagaEditor::ProjectTemplateId::Empty, "SagaHomeTemplate3D", "3D",
     "Orbit the camera and place 3D models around Sagox.", SagaEditor::EditorIcon::Part},
    {SagaEditor::ProjectTemplateId::Empty2D, "SagaHomeTemplate2D", "2D",
     "Arrange sprites on a flat canvas with Sagox.", SagaEditor::EditorIcon::Player},
};

/// A template's picture: the theme's soft accent with the template's icon
/// on a floor of tiles, drawn so it follows light and dark.
class TemplatePicture final : public QWidget
{
public:
    TemplatePicture(const TemplateChoice& choice, QWidget* parent)
        : QWidget(parent), icon_(choice.icon), flat_(choice.id == SagaEditor::ProjectTemplateId::Empty2D)
    {
        setFixedHeight(120);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const auto colors = palette();
        painter.fillRect(rect(), colors.color(QPalette::Highlight));
        auto grid = colors.color(QPalette::Link);
        grid.setAlpha(40);
        painter.setPen(QPen(grid, 1));
        if (flat_)
        {
            // Flat grid and side-on platforms distinguish the 2D view at a glance.
            for (int x = width() / 2 % 20; x < width(); x += 20)
                painter.drawLine(x, 0, x, height());
            for (int y = 8; y < height(); y += 20)
                painter.drawLine(0, y, width(), y);
            auto platform = colors.color(QPalette::Link);
            platform.setAlpha(150);
            painter.fillRect(width() / 2 - 40, 88, 80, 6, platform);
            painter.fillRect(0, 68, width() / 2 - 60, 6, platform);
            painter.fillRect(width() / 2 + 60, 48, width() / 2 - 60, 6, platform);
        }
        else
        {
            const QPointF far(width() / 2.0, -height() * 0.6);
            for (int step = -8; step <= 8; ++step)
                painter.drawLine(QPointF(width() / 2.0 + step * width() / 8.0, height()), far);
            for (int row = 1; row < 6; ++row)
            {
                const double y = height() * (0.35 + 0.13 * row);
                painter.drawLine(QPointF(0, y), QPointF(width(), y));
            }
        }
        const int size = 44;
        const QRect place((width() - size) / 2, (height() - size) / 2 + 6, size, size);
        SagaEditor::MakeEditorIcon(icon_, SagaEditor::EditorIconSurface::Theme,
                                   SagaEditor::EditorIconColor::Category, size)
            .paint(&painter, place);
    }

private:
    SagaEditor::EditorIcon icon_;
    bool flat_;
};
} // namespace

QString ProjectPlace(const std::filesystem::path& manifest, const std::filesystem::path& home)
{
    const auto folder = manifest.parent_path();
    std::error_code error;
    auto shown = home.empty() ? folder : std::filesystem::relative(folder, home, error);
    if (error || shown.empty() || *shown.begin() == "..") shown = folder;
    QStringList parts;
    for (const auto& part : shown)
    {
        const auto text = QString::fromStdWString(part.wstring());
        if (!text.isEmpty() && text != QLatin1String("/") && text != QLatin1String("\\")) parts << text;
    }
    while (parts.size() > 3) parts.removeFirst();
    return parts.join(QStringLiteral(" / "));
}

SagaProjectsPage::SagaProjectsPage(QWidget* parent)
    : QWidget(parent), folder_(SagaNewProjectDialog::DefaultLocation())
{
    setObjectName(QStringLiteral("SagaProjectsPage"));
    SagaEditor::SetStyleRole(this, "page");
    setAttribute(Qt::WA_StyledBackground);
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(40, 32, 40, 32);
    column->setSpacing(0);

    // Projects, with Open project at the right.
    auto* header = new QHBoxLayout();
    auto* title = RoleText(QStringLiteral("Projects"), "pageTitle", this);
    title->setObjectName(QStringLiteral("SagaHomeProjectsTitle"));
    header->addWidget(title, 1);
    auto* open = new QPushButton(QStringLiteral("Open project"), this);
    open->setObjectName(QStringLiteral("SagaHomeOpenProject"));
    open->setIcon(SagaEditor::MakeEditorIcon(SagaEditor::EditorIcon::OpenFolder));
    header->addWidget(open, 0, Qt::AlignTop);
    column->addLayout(header);
    column->addSpacing(24);

    // Recent projects come first: most days the creator carries on.
    recentTitle_ = SagaEditor::MakeKickerLabel(QStringLiteral("Recent"), this);
    column->addWidget(recentTitle_);
    column->addSpacing(8);
    recents_ = new QListWidget(this);
    recents_->setObjectName(QStringLiteral("SagaHomeRecentProjects"));
    recents_->setSpacing(0);
    recents_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    recents_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    recents_->setFrameShape(QFrame::NoFrame);
    recents_->setSelectionMode(QAbstractItemView::NoSelection);
    column->addWidget(recents_);
    recentsEmpty_ = new QFrame(this);
    recentsEmpty_->setObjectName(QStringLiteral("SagaHomeRecentEmpty"));
    SagaEditor::SetStyleRole(recentsEmpty_, "card");
    auto* welcome = new QHBoxLayout(recentsEmpty_);
    welcome->setContentsMargins(20, 16, 20, 16);
    welcome->setSpacing(12);
    auto* words = new QVBoxLayout();
    words->setSpacing(4);
    words->addWidget(RoleText(QStringLiteral("Your first game"), "sectionTitle", recentsEmpty_));
    auto* description = RoleText(QStringLiteral(
        "Open a door, change its speed and play again. Start with your own copy of a small arena."),
        "muted", recentsEmpty_);
    description->setWordWrap(true);
    words->addWidget(description);
    welcome->addLayout(words, 1);
    auto* guide = new QPushButton(QStringLiteral("View guide"), recentsEmpty_);
    guide->setObjectName(QStringLiteral("SagaHomeViewGuide"));
    QObject::connect(guide, &QPushButton::clicked, this, [this] { if (onLearn) onLearn(); });
    welcome->addWidget(guide);
    firstGame_ = new QPushButton(QStringLiteral("Start first game"), recentsEmpty_);
    firstGame_->setObjectName(QStringLiteral("SagaHomeStartFirstGame"));
    SagaEditor::SetButtonKind(firstGame_, "accent");
    QObject::connect(firstGame_, &QPushButton::clicked, this, [this] { if (onFirstGame) onFirstGame(); });
    welcome->addWidget(firstGame_);
    column->addWidget(recentsEmpty_);
    column->addSpacing(32);

    // New project: a template, a name and where it goes.
    auto* newTitle = RoleText(QStringLiteral("New project"), "pageTitle", this);
    newTitle->setObjectName(QStringLiteral("SagaHomeNewProjectTitle"));
    column->addWidget(newTitle);
    column->addSpacing(12);
    auto* card = new QFrame(this);
    card->setObjectName(QStringLiteral("SagaHomeNewProjectCard"));
    SagaEditor::SetStyleRole(card, "card");
    auto* cardRow = new QHBoxLayout(card);
    cardRow->setContentsMargins(20, 20, 20, 20);
    cardRow->setSpacing(20);
    auto* templatesRow = new QHBoxLayout();
    templatesRow->setSpacing(12);
    templates_ = new QButtonGroup(card);
    templates_->setExclusive(true);
    for (const auto& choice : kTemplates)
    {
        auto* tile = new QPushButton(card);
        tile->setObjectName(QString::fromLatin1(choice.objectName));
        tile->setCheckable(true);
        tile->setCursor(Qt::PointingHandCursor);
        tile->setAccessibleName(QString::fromLatin1(choice.title));
        tile->setAccessibleDescription(QString::fromLatin1(choice.description));
        tile->setMinimumSize(210, 200);
        tile->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        SagaEditor::SetButtonKind(tile, "templateCard");
        auto* layout = new QVBoxLayout(tile);
        // Inside the card's border, which turns blue when it is picked.
        layout->setContentsMargins(2, 2, 2, 12);
        layout->setSpacing(4);
        layout->addWidget(new TemplatePicture(choice, tile));
        layout->addSpacing(8);
        auto* title = RoleText(QString::fromLatin1(choice.title), "sectionTitle", tile);
        title->setContentsMargins(12, 0, 12, 0);
        title->setAttribute(Qt::WA_TransparentForMouseEvents);
        layout->addWidget(title);
        auto* description = RoleText(QString::fromLatin1(choice.description), "muted", tile);
        description->setContentsMargins(12, 0, 12, 0);
        description->setWordWrap(true);
        description->setAttribute(Qt::WA_TransparentForMouseEvents);
        layout->addWidget(description);
        layout->addStretch(1);
        templates_->addButton(tile, static_cast<int>(choice.id));
        templatesRow->addWidget(tile, 1);
    }
    templates_->buttons().front()->setChecked(true);
    cardRow->addLayout(templatesRow, 3);
    auto* rule = new QFrame(card);
    rule->setFrameShape(QFrame::VLine);
    SagaEditor::SetStyleRole(rule, "separator");
    cardRow->addWidget(rule);

    auto* form = new QVBoxLayout();
    form->setSpacing(8);
    form->addWidget(RoleText(QStringLiteral("Project name"), "sectionTitle", card));
    name_ = new QLineEdit(SagaNewProjectDialog::SuggestedName(QStringLiteral("My game"), folder_), card);
    name_->setObjectName(QStringLiteral("SagaHomeProjectName"));
    name_->setAccessibleName(QStringLiteral("Project name"));
    form->addWidget(name_);
    form->addSpacing(8);
    auto* placeRow = new QHBoxLayout();
    location_ = RoleText({}, "faint", card);
    location_->setObjectName(QStringLiteral("SagaHomeProjectLocation"));
    location_->setWordWrap(true);
    placeRow->addWidget(location_, 1);
    auto* change = new QToolButton(card);
    change->setObjectName(QStringLiteral("SagaHomeChangeLocation"));
    change->setText(QStringLiteral("Change"));
    SagaEditor::SetButtonKind(change, "link");
    placeRow->addWidget(change);
    form->addLayout(placeRow);
    form->addStretch(1);
    problem_ = RoleText({}, "danger", card);
    problem_->setObjectName(QStringLiteral("SagaHomeProjectProblem"));
    problem_->setWordWrap(true);
    form->addWidget(problem_);
    create_ = new QPushButton(QStringLiteral("Create project"), card);
    create_->setObjectName(QStringLiteral("SagaHomeNewProject"));
    create_->setIcon(SagaEditor::MakeEditorIcon(SagaEditor::EditorIcon::Add,
                                                SagaEditor::EditorIconSurface::Dark,
                                                SagaEditor::EditorIconColor::Mono));
    create_->setMinimumHeight(40);
    SagaEditor::SetButtonKind(create_, "accent");
    form->addWidget(create_);
    cardRow->addLayout(form, 2);
    column->addWidget(card);
    column->addStretch(1);

    QObject::connect(open, &QPushButton::clicked, this, [this] { if (onOpenFile) onOpenFile(); });
    QObject::connect(recents_, &QListWidget::itemActivated, this, [this](QListWidgetItem* item)
    {
        if (!item) return;
        const std::filesystem::path manifest(item->data(Qt::UserRole).toString().toStdWString());
        if (item->data(Qt::UserRole + 1).toBool()) { if (onOpen) onOpen(manifest); }
        else if (onLocate) onLocate(manifest);
    });
    QObject::connect(name_, &QLineEdit::textChanged, this, [this] { Validate(); });
    QObject::connect(name_, &QLineEdit::returnPressed, create_, &QPushButton::click);
    QObject::connect(change, &QToolButton::clicked, this, [this]
    {
        const QString chosen = QFileDialog::getExistingDirectory(
            this, QStringLiteral("Choose where to keep new projects"), QString::fromStdWString(folder_.wstring()));
        if (!chosen.isEmpty()) SetLocation(std::filesystem::path(QDir::toNativeSeparators(chosen).toStdWString()));
    });
    QObject::connect(create_, &QPushButton::clicked, this, [this]
    {
        Validate();
        if (!create_->isEnabled()) return;
        // The folder that holds projects (Documents\Saga Projects) may not exist yet.
        std::error_code error;
        std::filesystem::create_directories(folder_, error);
        if (error)
        {
            ShowCreateProblem(QStringLiteral("Saga could not make the folder for new projects. Choose another one."));
            return;
        }
        if (onCreate) onCreate(Prompt());
    });
    SetLocation(folder_);
    SetRecents({});
}

void SagaProjectsPage::SetFirstGameAvailable(bool available)
{
    firstGame_->setEnabled(available);
    firstGame_->setText(available ? QStringLiteral("Start first game") : QStringLiteral("Sample missing"));
}

void SagaProjectsPage::SetRecents(const std::vector<SagaProjectsPageRecent>& recents)
{
    recents_->clear();
    const auto home = std::filesystem::path(QDir::homePath().toStdWString());
    for (std::size_t index = 0; index < recents.size(); ++index)
    {
        const auto& recent = recents[index];
        const QString manifest = QString::fromStdWString(recent.manifest.wstring());
        auto* item = new QListWidgetItem(recents_);
        item->setData(Qt::UserRole, manifest);
        item->setData(Qt::UserRole + 1, recent.exists);
        item->setToolTip(manifest);
        item->setData(Qt::AccessibleTextRole, recent.name);

        auto* row = new QFrame(recents_);
        row->setObjectName(QStringLiteral("SagaHomeRecentRow"));
        row->setAttribute(Qt::WA_StyledBackground);
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(12, 10, 16, 10);
        layout->setSpacing(16);
        auto* tile = new QLabel(row);
        tile->setObjectName(QStringLiteral("SagaHomeRecentTile"));
        tile->setFixedSize(72, 48);
        tile->setAlignment(Qt::AlignCenter);
        tile->setPixmap(SagaEditor::MakeEditorIcon(SagaEditor::EditorIcon::Folder, SagaEditor::EditorIconSurface::Theme,
            recent.exists ? SagaEditor::EditorIconColor::Category : SagaEditor::EditorIconColor::Mono, 24)
                            .pixmap(24, 24));
        layout->addWidget(tile);
        auto* words = new QVBoxLayout();
        words->setSpacing(2);
        auto* name = RoleText(recent.name, "sectionTitle", row);
        words->addWidget(name);
        words->addWidget(RoleText(recent.exists ? ProjectPlace(recent.manifest, home)
                                                : QStringLiteral("Project file moved or renamed"),
                                  "muted", row));
        layout->addLayout(words, 1);
        auto* when = RoleText(recent.lastOpened, "muted", row);
        when->setMinimumWidth(90);
        layout->addWidget(when);
        auto* action = new QPushButton(recent.exists ? QStringLiteral("Open") : QStringLiteral("Locate"), row);
        action->setObjectName(recent.exists ? QStringLiteral("SagaHomeRecentOpen") : QStringLiteral("SagaHomeRecentLocate"));
        action->setMinimumWidth(110);
        // The project last worked on is the one to carry on with.
        if (index == 0 && recent.exists) SagaEditor::SetButtonKind(action, "primary");
        layout->addWidget(action);
        const auto path = recent.manifest;
        const bool exists = recent.exists;
        QObject::connect(action, &QPushButton::clicked, this, [this, path, exists]
        {
            if (exists) { if (onOpen) onOpen(path); }
            else if (onLocate) onLocate(path);
        });
        item->setSizeHint(QSize(0, row->sizeHint().height()));
        recents_->setItemWidget(item, row);
    }
    const bool empty = recents.empty();
    recentTitle_->setText(empty ? QStringLiteral("START HERE") : QStringLiteral("RECENT"));
    recents_->setVisible(!empty);
    recentsEmpty_->setVisible(empty);
    int height = 0;
    for (int row = 0; row < recents_->count(); ++row) height += recents_->sizeHintForRow(row);
    recents_->setFixedHeight(std::min(height, 5 * 72) + 2);
}

void SagaProjectsPage::SetLocation(const std::filesystem::path& location)
{
    folder_ = location;
    const auto home = std::filesystem::path(QDir::homePath().toStdWString());
    location_->setText(QStringLiteral("Saved in %1").arg(ProjectPlace(folder_ / "x", home)));
    location_->setToolTip(QString::fromStdWString(folder_.wstring()));
    Validate();
}

SagaEditor::ProjectCreationPrompt SagaProjectsPage::Prompt() const
{
    const QString name = name_->text().trimmed();
    SagaEditor::ProjectCreationPrompt prompt;
    prompt.displayName = name.toStdString();
    prompt.destination = folder_ / name.toStdWString();
    prompt.templateId = static_cast<SagaEditor::ProjectTemplateId>(templates_->checkedId());
    return prompt;
}

void SagaProjectsPage::ShowCreateProblem(const QString& problem)
{
    problem_->setText(problem);
    problem_->setVisible(!problem.isEmpty());
}

void SagaProjectsPage::Validate()
{
    const auto problem = SagaNewProjectDialog::DestinationProblem(name_->text().trimmed(), folder_);
    ShowCreateProblem(problem);
    create_->setEnabled(problem.isEmpty());
}

} // namespace SagaProduct
