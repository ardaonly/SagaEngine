// SPDX-License-Identifier: MPL-2.0
/// @file ProjectSettingsDialog.cpp
/// @brief Project Settings window.

#include "SagaEditorQt/ProjectSettingsDialog.h"

#include "GameIcon.h"
#include "SagaEditor/Host/EditorHost.h"
#include "SagaEditor/Standalone/GameExportSettings.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/EditorStyle.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cstdlib>
#include <cstdint>
#include <numeric>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace SagaEditor
{
namespace
{
using SagaRuntime::Play::GameScreenScaling;
using SagaRuntime::Play::GameScreenSettings;
using SagaRuntime::Play::GameWindowMode;

struct ScreenSize
{
    int width;
    int height;
    const char* note;
};

/// The shapes games are made in, with the sizes that are common for each.
struct ScreenShape
{
    const char* id;
    const char* label;
    int across;
    int down;
    std::vector<ScreenSize> sizes;
};

const std::vector<ScreenShape>& Shapes()
{
    static const std::vector<ScreenShape> shapes = {
        {"16:9", "Wide 16:9, like most screens", 16, 9,
         {{1280, 720, "HD"}, {1920, 1080, "Full HD"}, {2560, 1440, "QHD"},
          {3840, 2160, "4K"}, {640, 360, "pixel art"}, {320, 180, "pixel art"}}},
        {"16:10", "Laptop 16:10", 16, 10,
         {{1280, 800, ""}, {1440, 900, ""}, {1680, 1050, ""}, {1920, 1200, ""}}},
        {"4:3", "Classic 4:3", 4, 3,
         {{640, 480, ""}, {800, 600, ""}, {1024, 768, ""}, {1600, 1200, ""}}},
        {"21:9", "Ultrawide 21:9", 21, 9, {{2560, 1080, ""}, {3440, 1440, ""}}},
        {"1:1", "Square 1:1", 1, 1, {{720, 720, ""}, {1080, 1080, ""}}},
        {"9:16", "Phone held upright 9:16", 9, 16,
         {{720, 1280, ""}, {1080, 1920, ""}, {360, 640, "pixel art"}}},
        {"3:4", "Tablet held upright 3:4", 3, 4, {{768, 1024, ""}, {1536, 2048, ""}}},
    };
    return shapes;
}

constexpr const char* kCustomShape = "custom";

QString SizeText(int width, int height)
{
    return QStringLiteral("%1 \u00d7 %2").arg(width).arg(height);
}

/// "16:9" for 1920 by 1080; the reduced fraction for any other size.
QString ShapeText(int width, int height)
{
    if (width <= 0 || height <= 0) return {};
    for (const auto& shape : Shapes())
        if (static_cast<long long>(width) * shape.down == static_cast<long long>(height) * shape.across)
            return QString::fromLatin1(shape.id);
    const int common = std::gcd(width, height);
    return QStringLiteral("%1:%2").arg(width / common).arg(height / common);
}

QLabel* Note(const QString& text, const char* role, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setWordWrap(true);
    SetStyleRole(label, role);
    return label;
}

/// A page with a title and a scrolling column, as in Customize Editor.
QVBoxLayout* MakePage(QStackedWidget* stack, const char* id, const QString& title,
                      const QString& subtitle)
{
    auto* scroll = new QScrollArea(stack);
    scroll->setObjectName(QStringLiteral("SagaProjectSettingsPage.%1").arg(QString::fromLatin1(id)));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* page = new QWidget(scroll);
    auto* column = new QVBoxLayout(page);
    column->setContentsMargins(24, 20, 24, 20);
    column->setSpacing(8);
    auto* heading = new QLabel(title, page);
    SetStyleRole(heading, "sectionTitle");
    column->addWidget(heading);
    if (!subtitle.isEmpty()) column->addWidget(Note(subtitle, "muted", page));
    column->addSpacing(8);
    scroll->setWidget(page);
    stack->addWidget(scroll);
    return column;
}

/// A screen of another shape with the game drawn on it the way Play draws
/// it: kept in its own shape between black bars, or filling the screen with
/// the game's own frame marked.
class ScreenPreview final : public QWidget
{
public:
    explicit ScreenPreview(QWidget* parent) : QWidget(parent)
    {
        setObjectName(QStringLiteral("SagaProjectScreenPreview"));
        setMinimumSize(260, 170);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void Show(const GameScreenSettings& screen)
    {
        screen_ = screen;
        update();
    }

    /// The shape of the screen the preview draws on: 16:9, or 4:3 for a
    /// game that is already 16:9, so the difference shows.
    [[nodiscard]] std::pair<int, int> ScreenShapeShown() const
    {
        if (static_cast<long long>(screen_.width) * 9 == static_cast<long long>(screen_.height) * 16)
            return {4, 3};
        return {16, 9};
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const auto [across, down] = ScreenShapeShown();
        const QRectF room = QRectF(rect()).adjusted(8, 6, -8, -30);
        const double scale = std::min(room.width() / across, room.height() / down);
        QRectF display(0, 0, across * scale, down * scale);
        display.moveCenter(room.center());
        const auto& colors = palette();
        // The screen's frame.
        painter.setPen(QPen(colors.color(QPalette::Mid), 2));
        painter.setBrush(QColor(20, 20, 24));
        painter.drawRoundedRect(display.adjusted(-4, -4, 4, 4), 6, 6);
        const double screenAspect = static_cast<double>(across) / down;
        const double game = screen_.Aspect();
        QRectF frame = display;
        if (game > screenAspect) frame.setHeight(display.width() / game);
        else frame.setWidth(display.height() * game);
        frame.moveCenter(display.center());
        QColor picture = colors.color(QPalette::Highlight);
        if (screen_.scaling == GameScreenScaling::KeepAspect)
        {
            painter.fillRect(display, Qt::black);
            painter.fillRect(frame, picture);
            painter.setPen(QPen(colors.color(QPalette::Mid), 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(frame.adjusted(0.5, 0.5, -0.5, -0.5));
        }
        else
        {
            // The world goes on past the game's own frame, a shade apart.
            painter.fillRect(display, picture.darker(125));
            painter.fillRect(frame, picture);
            painter.setPen(QPen(colors.color(QPalette::HighlightedText), 1.5, Qt::DashLine));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(frame.adjusted(1, 1, -1, -1));
        }
        painter.setPen(colors.color(QPalette::HighlightedText));
        const QString size = SizeText(static_cast<int>(screen_.width), static_cast<int>(screen_.height));
        if (painter.fontMetrics().horizontalAdvance(size) + 8 < frame.width())
            painter.drawText(frame, Qt::AlignCenter, size);
        painter.setPen(colors.color(QPalette::WindowText));
        const QString caption = screen_.scaling == GameScreenScaling::KeepAspect
            ? QStringLiteral("On a %1:%2 screen, with black bars").arg(across).arg(down)
            : QStringLiteral("On a %1:%2 screen, showing more").arg(across).arg(down);
        painter.drawText(QRectF(0, display.bottom() + 8, width(), 20), Qt::AlignHCenter, caption);
    }

private:
    GameScreenSettings screen_;
};

} // namespace

struct ProjectSettingsDialog::Impl
{
    explicit Impl(EditorHost& editorHost) : host(editorHost) {}

    EditorHost& host;
    QListWidget* navigation = nullptr;
    QStackedWidget* pages = nullptr;
    std::vector<QString> pageIds;

    // Game
    GameExportSettings exportSettings;
    std::string exportProblem;
    std::string iconPng;
    QLineEdit* gameName = nullptr;
    QLineEdit* windowTitle = nullptr;
    QLineEdit* version = nullptr;
    QLineEdit* company = nullptr;
    QLabel* icon = nullptr;
    QPushButton* removeIcon = nullptr;

    // Screen
    std::string screenProblem;
    QComboBox* shape = nullptr;
    QComboBox* size = nullptr;
    QSpinBox* width = nullptr;
    QSpinBox* height = nullptr;
    QLabel* shapeOfSize = nullptr;
    QButtonGroup* scaling = nullptr;
    QButtonGroup* window = nullptr;
    QCheckBox* resizable = nullptr;
    ScreenPreview* preview = nullptr;

    // Start
    QComboBox* startScene = nullptr;
    std::string startedIn;

    void AddPage(const char* id, const QString& label)
    {
        pageIds.push_back(QString::fromLatin1(id));
        auto* item = new QListWidgetItem(label, navigation);
        item->setData(Qt::UserRole, QString::fromLatin1(id));
    }

    [[nodiscard]] GameScreenSettings ChosenScreen() const
    {
        GameScreenSettings screen;
        screen.width = static_cast<std::uint32_t>(width->value());
        screen.height = static_cast<std::uint32_t>(height->value());
        screen.scaling = scaling->checkedId() == static_cast<int>(GameScreenScaling::KeepAspect)
            ? GameScreenScaling::KeepAspect : GameScreenScaling::Fill;
        screen.window = window->checkedId() == static_cast<int>(GameWindowMode::Fullscreen)
            ? GameWindowMode::Fullscreen : GameWindowMode::Windowed;
        screen.resizable = resizable->isChecked();
        return screen;
    }

    // ── Game ────────────────────────────────────────────────────────────────

    void ShowIcon()
    {
        const auto image = DecodeGameIcon(iconPng);
        if (image.isNull())
        {
            icon->setPixmap({});
            icon->setText(QStringLiteral("No icon"));
        }
        else
        {
            icon->setText({});
            icon->setPixmap(QPixmap::fromImage(image).scaled(
                64, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        }
        removeIcon->setEnabled(!iconPng.empty());
    }

    // ── Screen ──────────────────────────────────────────────────────────────

    /// Picks the shape and size lists for a width and height.
    void ShowSize(int w, int h)
    {
        const QSignalBlocker blockShape(shape);
        const QSignalBlocker blockSize(size);
        const QSignalBlocker blockWidth(width);
        const QSignalBlocker blockHeight(height);
        width->setValue(w);
        height->setValue(h);
        QString found = QString::fromLatin1(kCustomShape);
        for (const auto& candidate : Shapes())
            for (const auto& common : candidate.sizes)
                if (common.width == w && common.height == h) found = QString::fromLatin1(candidate.id);
        shape->setCurrentIndex(std::max(0, shape->findData(found)));
        FillSizes();
        const int index = size->findData(QSize(w, h));
        size->setCurrentIndex(std::max(0, index));
        const bool custom = found == QString::fromLatin1(kCustomShape);
        width->setEnabled(custom);
        height->setEnabled(custom);
        size->setEnabled(!custom);
        shapeOfSize->setText(QStringLiteral("Shape %1").arg(ShapeText(w, h)));
    }

    void FillSizes()
    {
        const QSignalBlocker block(size);
        size->clear();
        const auto id = shape->currentData().toString();
        for (const auto& candidate : Shapes())
        {
            if (id != QString::fromLatin1(candidate.id)) continue;
            for (const auto& common : candidate.sizes)
            {
                QString label = SizeText(common.width, common.height);
                if (*common.note) label += QStringLiteral(" (%1)").arg(QString::fromLatin1(common.note));
                size->addItem(label, QSize(common.width, common.height));
            }
        }
        if (size->count() == 0)
            size->addItem(QStringLiteral("Type the size below"), QSize());
    }

    void OnShapeChosen()
    {
        const auto id = shape->currentData().toString();
        if (id == QString::fromLatin1(kCustomShape))
        {
            FillSizes();
            width->setEnabled(true);
            height->setEnabled(true);
            size->setEnabled(false);
            Preview();
            return;
        }
        for (const auto& candidate : Shapes())
            if (id == QString::fromLatin1(candidate.id) && !candidate.sizes.empty())
            {
                // The size closest to the one the game had, so 1280 by 720
                // becomes 1024 by 768 rather than the smallest classic size.
                const auto pixels = static_cast<long long>(width->value()) * height->value();
                const ScreenSize* chosen = &candidate.sizes.front();
                const auto distance = [pixels](const ScreenSize& size)
                { return std::llabs(static_cast<long long>(size.width) * size.height - pixels); };
                for (const auto& common : candidate.sizes)
                    if (distance(common) < distance(*chosen)) chosen = &common;
                ShowSize(chosen->width, chosen->height);
            }
        Preview();
    }

    void Preview()
    {
        shapeOfSize->setText(QStringLiteral("Shape %1").arg(ShapeText(width->value(), height->value())));
        preview->Show(ChosenScreen());
    }

    // ── Start ───────────────────────────────────────────────────────────────

    void FillScenes()
    {
        auto& workspace = host.GetDocumentWorkspace();
        const QSignalBlocker block(startScene);
        startScene->clear();
        for (const auto& scene : workspace.Scenes())
        {
            auto name = scene->Snapshot().canonicalSourcePath.stem();
            if (name.extension() == ".scene") name = name.stem();
            QString label = QString::fromStdString(SagaEngine::Core::PathToUtf8(name));
            label += scene->Dimension() == SceneDimension::TwoD ? QStringLiteral(" (2D)")
                                                                : QStringLiteral(" (3D)");
            startScene->addItem(label, QString::fromStdString(scene->SceneId()));
        }
        if (const auto* start = workspace.StartScene()) startedIn = start->SceneId();
        startScene->setCurrentIndex(std::max(0, startScene->findData(QString::fromStdString(startedIn))));
        startScene->setEnabled(startScene->count() > 1);
    }
};

ProjectSettingsDialog::ProjectSettingsDialog(EditorHost& host, QWidget* parent)
    : QDialog(parent), m_impl(std::make_unique<Impl>(host))
{
    setObjectName(QStringLiteral("SagaProjectSettings"));
    setWindowTitle(QStringLiteral("Project Settings"));
    resize(820, 600);
    Impl& d = *m_impl;
    auto& workspace = host.GetDocumentWorkspace();
    const auto* project = workspace.Project();
    const std::string projectName = project ? project->name : std::string{};
    if (project)
        d.exportProblem = ReadGameExportSettings(
            SagaEngine::Core::PathFromUtf8(project->rootPath), projectName, d.exportSettings);
    else d.exportProblem = "Open a project first.";
    d.iconPng = d.exportSettings.options.identity.iconPng;
    const auto screen = workspace.ScreenSettings(&d.screenProblem).value_or(GameScreenSettings{});

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 12);
    auto* body = new QHBoxLayout();
    body->setSpacing(0);
    outer->addLayout(body, 1);
    d.navigation = new QListWidget(this);
    d.navigation->setObjectName(QStringLiteral("SagaProjectSettingsNav"));
    d.navigation->setFixedWidth(180);
    SetStyleRole(d.navigation, "settingsNav");
    body->addWidget(d.navigation);
    d.pages = new QStackedWidget(this);
    body->addWidget(d.pages, 1);

    const auto field = [](QVBoxLayout* column, QWidget* page, const QString& label,
                          const char* objectName, const std::string& text)
    {
        column->addWidget(MakeKickerLabel(label, page));
        auto* input = new QLineEdit(QString::fromStdString(text), page);
        input->setObjectName(QString::fromLatin1(objectName));
        input->setClearButtonEnabled(true);
        column->addWidget(input);
        return input;
    };

    // ── Game ────────────────────────────────────────────────────────────────
    d.AddPage(kGamePage, QStringLiteral("Game"));
    {
        QVBoxLayout* column = MakePage(d.pages, kGamePage, QStringLiteral("Game"),
            QStringLiteral("What players see: the game's name, its window's title and its icon. "
                           "Export Game uses the same settings."));
        QWidget* page = column->parentWidget();
        if (!d.exportProblem.empty())
            column->addWidget(Note(QStringLiteral("These can't be changed until the build settings "
                "can be read: %1").arg(QString::fromStdString(d.exportProblem)), "danger", page));
        const auto& options = d.exportSettings.options;
        d.gameName = field(column, page, QStringLiteral("Game name"), "SagaProjectGameName",
                           options.gameName);
        column->addWidget(Note(QStringLiteral("Names the exported game's folder and ZIP. "
            "The project keeps its own name."), "faint", page));
        column->addSpacing(8);
        d.windowTitle = field(column, page, QStringLiteral("Window title"), "SagaProjectWindowTitle",
                              options.identity.title);
        d.windowTitle->setPlaceholderText(QStringLiteral("Same as the game name"));
        column->addSpacing(8);
        auto* row = new QHBoxLayout;
        auto* left = new QVBoxLayout;
        auto* right = new QVBoxLayout;
        d.version = field(left, page, QStringLiteral("Version"), "SagaProjectVersion",
                          options.identity.version);
        d.version->setPlaceholderText(QStringLiteral("1.0.0"));
        d.company = field(right, page, QStringLiteral("Studio or publisher"), "SagaProjectCompany",
                          options.identity.company);
        d.company->setPlaceholderText(QStringLiteral("Optional"));
        row->addLayout(left, 1);
        row->addSpacing(12);
        row->addLayout(right, 1);
        column->addLayout(row);
        column->addSpacing(12);
        column->addWidget(MakeKickerLabel(QStringLiteral("Icon"), page));
        auto* iconRow = new QHBoxLayout;
        d.icon = new QLabel(page);
        d.icon->setObjectName(QStringLiteral("SagaProjectIcon"));
        d.icon->setFixedSize(64, 64);
        d.icon->setAlignment(Qt::AlignCenter);
        SetStyleRole(d.icon, "card");
        iconRow->addWidget(d.icon);
        auto* choose = new QPushButton(QStringLiteral("Choose image\u2026"), page);
        choose->setObjectName(QStringLiteral("SagaProjectChooseIcon"));
        choose->setAutoDefault(false);
        d.removeIcon = new QPushButton(QStringLiteral("Remove"), page);
        d.removeIcon->setObjectName(QStringLiteral("SagaProjectRemoveIcon"));
        d.removeIcon->setAutoDefault(false);
        iconRow->addWidget(choose);
        iconRow->addWidget(d.removeIcon);
        iconRow->addStretch(1);
        column->addLayout(iconRow);
        column->addWidget(Note(QStringLiteral("A square PNG or ICO. Exported Windows games show it on "
            "the game's file and its window."), "faint", page));
        column->addStretch(1);
        for (QWidget* input : std::initializer_list<QWidget*>{d.gameName, d.windowTitle, d.version,
                                                              d.company, choose, d.removeIcon})
            input->setEnabled(d.exportProblem.empty());
        QObject::connect(choose, &QPushButton::clicked, this, [this]
        {
            const auto path = QFileDialog::getOpenFileName(this, QStringLiteral("Choose game icon"), {},
                QStringLiteral("Game icons (*.png *.ico)"));
            if (path.isEmpty()) return;
            const auto icon = ImportGameIcon(path);
            if (icon.isEmpty())
            {
                QMessageBox::warning(this, QStringLiteral("Can't use this icon"),
                    QStringLiteral("Choose a square PNG or ICO between 16 and 4096 pixels wide."));
                return;
            }
            m_impl->iconPng = icon.toStdString();
            m_impl->ShowIcon();
        });
        QObject::connect(d.removeIcon, &QPushButton::clicked, this, [this]
        {
            m_impl->iconPng.clear();
            m_impl->ShowIcon();
        });
        d.ShowIcon();
        d.removeIcon->setEnabled(d.exportProblem.empty() && !d.iconPng.empty());
    }

    // ── Screen ──────────────────────────────────────────────────────────────
    d.AddPage(kScreenPage, QStringLiteral("Screen"));
    {
        QVBoxLayout* column = MakePage(d.pages, kScreenPage, QStringLiteral("Screen"),
            QStringLiteral("The size and shape your game is made for. Play and exported games "
                           "open their window this way."));
        QWidget* page = column->parentWidget();
        if (!d.screenProblem.empty())
            column->addWidget(Note(QString::fromStdString(d.screenProblem) +
                QStringLiteral(" Save to put these settings in its place."), "danger", page));
        // Shape and size on the left, the picture they make on the right.
        auto* top = new QHBoxLayout;
        auto* sizing = new QVBoxLayout;
        sizing->setSpacing(8);
        top->addLayout(sizing, 1);
        column->addLayout(top);
        sizing->addWidget(MakeKickerLabel(QStringLiteral("Shape"), page));
        d.shape = new QComboBox(page);
        d.shape->setObjectName(QStringLiteral("SagaProjectScreenShape"));
        d.shape->setAccessibleName(QStringLiteral("Screen shape"));
        for (const auto& shape : Shapes())
            d.shape->addItem(QString::fromLatin1(shape.label), QString::fromLatin1(shape.id));
        d.shape->addItem(QStringLiteral("Custom size"), QString::fromLatin1(kCustomShape));
        sizing->addWidget(d.shape, 0, Qt::AlignLeft);
        sizing->addSpacing(8);
        sizing->addWidget(MakeKickerLabel(QStringLiteral("Size"), page));
        d.size = new QComboBox(page);
        d.size->setObjectName(QStringLiteral("SagaProjectScreenSize"));
        d.size->setAccessibleName(QStringLiteral("Screen size"));
        sizing->addWidget(d.size, 0, Qt::AlignLeft);
        auto* exact = new QHBoxLayout;
        const auto spin = [page](const char* name, const QString& accessible)
        {
            auto* input = new QSpinBox(page);
            input->setObjectName(QString::fromLatin1(name));
            input->setAccessibleName(accessible);
            input->setRange(static_cast<int>(GameScreenSettings::kMinimumSize),
                            static_cast<int>(GameScreenSettings::kMaximumSize));
            input->setSuffix(QStringLiteral(" px"));
            input->setGroupSeparatorShown(false);
            return input;
        };
        d.width = spin("SagaProjectScreenWidth", QStringLiteral("Width in pixels"));
        d.height = spin("SagaProjectScreenHeight", QStringLiteral("Height in pixels"));
        exact->addWidget(d.width);
        exact->addWidget(new QLabel(QStringLiteral("\u00d7"), page));
        exact->addWidget(d.height);
        exact->addStretch(1);
        sizing->addLayout(exact);
        d.shapeOfSize = Note({}, "faint", page);
        sizing->addWidget(d.shapeOfSize);
        sizing->addStretch(1);
        d.preview = new ScreenPreview(page);
        top->addSpacing(16);
        top->addWidget(d.preview, 1);
        column->addSpacing(12);

        column->addWidget(MakeKickerLabel(QStringLiteral("On a screen of another shape"), page));
        d.scaling = new QButtonGroup(this);
        auto* keep = new QRadioButton(QStringLiteral("Keep the game's shape, with black bars"), page);
        keep->setObjectName(QStringLiteral("SagaProjectScreenKeepAspect"));
        auto* fill = new QRadioButton(QStringLiteral("Fill the window and show more of the world"), page);
        fill->setObjectName(QStringLiteral("SagaProjectScreenFill"));
        d.scaling->addButton(keep, static_cast<int>(GameScreenScaling::KeepAspect));
        d.scaling->addButton(fill, static_cast<int>(GameScreenScaling::Fill));
        column->addWidget(keep);
        column->addWidget(Note(QStringLiteral("Every player sees exactly the same picture. "
            "Good for puzzles, pixel art and games with fixed rooms."), "faint", page));
        column->addWidget(fill);
        column->addWidget(Note(QStringLiteral("The camera keeps its height and a wider window shows "
            "more to the sides. Good for open worlds."), "faint", page));
        column->addSpacing(12);

        column->addWidget(MakeKickerLabel(QStringLiteral("Window"), page));
        d.window = new QButtonGroup(this);
        auto* windowed = new QRadioButton(QStringLiteral("Start in a window"), page);
        windowed->setObjectName(QStringLiteral("SagaProjectScreenWindowed"));
        auto* fullscreen = new QRadioButton(QStringLiteral("Start filling the whole screen"), page);
        fullscreen->setObjectName(QStringLiteral("SagaProjectScreenFullscreen"));
        d.window->addButton(windowed, static_cast<int>(GameWindowMode::Windowed));
        d.window->addButton(fullscreen, static_cast<int>(GameWindowMode::Fullscreen));
        column->addWidget(windowed);
        column->addWidget(fullscreen);
        d.resizable = new QCheckBox(QStringLiteral("Players can change the window's size"), page);
        d.resizable->setObjectName(QStringLiteral("SagaProjectScreenResizable"));
        column->addWidget(d.resizable);
        column->addWidget(Note(QStringLiteral("A window too big for the player's screen opens smaller, "
            "in the same shape. Once a player chooses fullscreen or a window themselves, "
            "their choice stays."), "faint", page));
        column->addStretch(1);

        keep->setChecked(screen.scaling == GameScreenScaling::KeepAspect);
        fill->setChecked(screen.scaling == GameScreenScaling::Fill);
        windowed->setChecked(screen.window == GameWindowMode::Windowed);
        fullscreen->setChecked(screen.window == GameWindowMode::Fullscreen);
        d.resizable->setChecked(screen.resizable);
        d.ShowSize(static_cast<int>(screen.width), static_cast<int>(screen.height));
        d.Preview();

        QObject::connect(d.shape, &QComboBox::currentIndexChanged, this,
                         [this](int) { m_impl->OnShapeChosen(); });
        QObject::connect(d.size, &QComboBox::currentIndexChanged, this, [this](int)
        {
            const auto chosen = m_impl->size->currentData().toSize();
            if (!chosen.isValid()) return;
            m_impl->ShowSize(chosen.width(), chosen.height());
            m_impl->Preview();
        });
        for (QSpinBox* input : {d.width, d.height})
            QObject::connect(input, &QSpinBox::valueChanged, this, [this](int) { m_impl->Preview(); });
        QObject::connect(d.scaling, &QButtonGroup::idClicked, this, [this](int) { m_impl->Preview(); });
    }

    // ── Start ───────────────────────────────────────────────────────────────
    d.AddPage(kStartPage, QStringLiteral("Start"));
    {
        QVBoxLayout* column = MakePage(d.pages, kStartPage, QStringLiteral("Start"),
            QStringLiteral("Where a player's game begins."));
        QWidget* page = column->parentWidget();
        column->addWidget(MakeKickerLabel(QStringLiteral("The game starts in"), page));
        d.startScene = new QComboBox(page);
        d.startScene->setObjectName(QStringLiteral("SagaProjectStartScene"));
        d.startScene->setAccessibleName(QStringLiteral("Start scene"));
        column->addWidget(d.startScene, 0, Qt::AlignLeft);
        column->addWidget(Note(QStringLiteral("Exported games open this scene first. Play starts in "
            "the scene you have open, so you can try any scene. Scripts switch scenes with "
            "World.LoadScene."), "faint", page));
        column->addStretch(1);
        d.FillScenes();
    }

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    buttons->setObjectName(QStringLiteral("SagaProjectSettingsButtons"));
    buttons->setContentsMargins(24, 0, 24, 0);
    if (auto* save = buttons->button(QDialogButtonBox::Save)) SetButtonKind(save, "primary");
    outer->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    QObject::connect(d.navigation, &QListWidget::currentRowChanged, d.pages,
                     &QStackedWidget::setCurrentIndex);
    d.navigation->setCurrentRow(0);
}

ProjectSettingsDialog::~ProjectSettingsDialog() = default;

void ProjectSettingsDialog::ShowPage(const QString& pageId)
{
    const auto found = std::find(m_impl->pageIds.begin(), m_impl->pageIds.end(), pageId);
    if (found != m_impl->pageIds.end())
        m_impl->navigation->setCurrentRow(static_cast<int>(found - m_impl->pageIds.begin()));
}

std::string ProjectSettingsDialog::Save()
{
    Impl& d = *m_impl;
    auto& workspace = d.host.GetDocumentWorkspace();
    const auto* project = workspace.Project();
    if (!project) return "Open a project first.";
    const auto screen = d.ChosenScreen();
    std::string problem;
    if (!SagaRuntime::Play::ParseGameScreenSettings(
            SagaRuntime::Play::GameScreenSettingsJson(screen), problem))
    {
        ShowPage(QString::fromLatin1(kScreenPage));
        return problem;
    }
    if (d.exportProblem.empty())
    {
        auto settings = d.exportSettings;
        auto& options = settings.options;
        options.gameName = d.gameName->text().trimmed().toStdString();
        options.identity.title = d.windowTitle->text().trimmed().toStdString();
        options.identity.version = d.version->text().trimmed().toStdString();
        if (options.identity.version.empty()) options.identity.version = "1.0.0";
        options.identity.company = d.company->text().trimmed().toStdString();
        options.identity.iconPng = d.iconPng;
        if (auto failed = SaveGameExportSettings(
                SagaEngine::Core::PathFromUtf8(project->rootPath), settings); !failed.empty())
        {
            ShowPage(QString::fromLatin1(kGamePage));
            return failed;
        }
        d.exportSettings = std::move(settings);
    }
    if (auto failed = workspace.SetScreenSettings(screen); !failed.empty())
    {
        ShowPage(QString::fromLatin1(kScreenPage));
        return failed;
    }
    d.screenProblem.clear();
    const auto start = d.startScene->currentData().toString().toStdString();
    if (!start.empty() && start != d.startedIn)
    {
        if (auto failed = workspace.SetStartScene(start); !failed.empty())
        {
            ShowPage(QString::fromLatin1(kStartPage));
            return failed;
        }
        d.startedIn = start;
    }
    return {};
}

void ProjectSettingsDialog::accept()
{
    const auto problem = Save();
    if (problem.empty())
    {
        QDialog::accept();
        return;
    }
    QMessageBox::warning(this, QStringLiteral("Project Settings"), QString::fromStdString(problem));
}

} // namespace SagaEditor
