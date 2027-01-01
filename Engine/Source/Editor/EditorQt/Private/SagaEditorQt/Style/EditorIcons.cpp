// SPDX-License-Identifier: MPL-2.0
/// @file EditorIcons.cpp
/// @brief Draws the Saga 16 icons and the logo from their SVG files.
///
/// Qt's SVG module is not part of Saga's Qt build, and the icon files are
/// deliberately simple: filled paths with absolute M L H V C S A Z commands,
/// optionally one <rect> and one <g transform="translate() scale()">. This
/// file reads exactly that subset.

#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"

#include <QColor>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QRegularExpression>
#include <QTransform>

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace SagaEditor
{
namespace
{
enum class IconKind { Tool, Object, Status };

struct IconEntry
{
    IconKind kind;
    const char* file;
};

IconEntry Entry(EditorIcon icon) noexcept
{
    switch (icon)
    {
    case EditorIcon::Add: return {IconKind::Tool, "add"};
    case EditorIcon::Close: return {IconKind::Tool, "close"};
    case EditorIcon::Collapse: return {IconKind::Tool, "collapse"};
    case EditorIcon::Delete: return {IconKind::Tool, "delete"};
    case EditorIcon::Duplicate: return {IconKind::Tool, "duplicate"};
    case EditorIcon::ExitFullScreen: return {IconKind::Tool, "exit-full-screen"};
    case EditorIcon::Expand: return {IconKind::Tool, "expand"};
    case EditorIcon::Export: return {IconKind::Tool, "export"};
    case EditorIcon::FullScreen: return {IconKind::Tool, "full-screen"};
    case EditorIcon::Hidden: return {IconKind::Tool, "hidden"};
    case EditorIcon::Import: return {IconKind::Tool, "import"};
    case EditorIcon::Learn: return {IconKind::Tool, "learn"};
    case EditorIcon::Lock: return {IconKind::Tool, "lock"};
    case EditorIcon::Move: return {IconKind::Tool, "move"};
    case EditorIcon::OpenFolder: return {IconKind::Tool, "open-folder"};
    case EditorIcon::Pause: return {IconKind::Tool, "pause"};
    case EditorIcon::Play: return {IconKind::Tool, "play"};
    case EditorIcon::Redo: return {IconKind::Tool, "redo"};
    case EditorIcon::Rotate: return {IconKind::Tool, "rotate"};
    case EditorIcon::Save: return {IconKind::Tool, "save"};
    case EditorIcon::Scale: return {IconKind::Tool, "scale"};
    case EditorIcon::ScriptDelete: return {IconKind::Tool, "script-delete"};
    case EditorIcon::ScriptNew: return {IconKind::Tool, "script-new"};
    case EditorIcon::Search: return {IconKind::Tool, "search"};
    case EditorIcon::Select: return {IconKind::Tool, "select"};
    case EditorIcon::Settings: return {IconKind::Tool, "settings"};
    case EditorIcon::SnapGrid: return {IconKind::Tool, "snap-grid"};
    case EditorIcon::Stop: return {IconKind::Tool, "stop"};
    case EditorIcon::Undo: return {IconKind::Tool, "undo"};
    case EditorIcon::Visible: return {IconKind::Tool, "visible"};
    case EditorIcon::Animation: return {IconKind::Object, "animation"};
    case EditorIcon::BlockBehavior: return {IconKind::Object, "block-behavior"};
    case EditorIcon::Camera: return {IconKind::Object, "camera"};
    case EditorIcon::Character: return {IconKind::Object, "character"};
    case EditorIcon::Client: return {IconKind::Object, "client"};
    case EditorIcon::Event: return {IconKind::Object, "event"};
    case EditorIcon::Folder: return {IconKind::Object, "folder"};
    case EditorIcon::Hinge: return {IconKind::Object, "hinge"};
    case EditorIcon::Light: return {IconKind::Object, "light"};
    case EditorIcon::Material: return {IconKind::Object, "material"};
    case EditorIcon::Model: return {IconKind::Object, "model"};
    case EditorIcon::Package: return {IconKind::Object, "package"};
    case EditorIcon::PackagePhysics: return {IconKind::Object, "package-physics"};
    case EditorIcon::Part: return {IconKind::Object, "part"};
    case EditorIcon::Particles: return {IconKind::Object, "particles"};
    case EditorIcon::PhysicsBody: return {IconKind::Object, "physics-body"};
    case EditorIcon::Player: return {IconKind::Object, "player"};
    case EditorIcon::PlayerTemplate: return {IconKind::Object, "player-template"};
    case EditorIcon::ScriptCSharp: return {IconKind::Object, "script-csharp"};
    case EditorIcon::Server: return {IconKind::Object, "server"};
    case EditorIcon::ServerStorage: return {IconKind::Object, "server-storage"};
    case EditorIcon::Sound: return {IconKind::Object, "sound"};
    case EditorIcon::SpawnPoint: return {IconKind::Object, "spawn-point"};
    case EditorIcon::SpotLight: return {IconKind::Object, "spot-light"};
    case EditorIcon::Terrain: return {IconKind::Object, "terrain"};
    case EditorIcon::Text: return {IconKind::Object, "text"};
    case EditorIcon::Tilemap: return {IconKind::Object, "tilemap"};
    case EditorIcon::World: return {IconKind::Object, "world"};
    case EditorIcon::TriggerArea: return {IconKind::Object, "trigger-area"};
    case EditorIcon::UserInterface: return {IconKind::Object, "ui"};
    case EditorIcon::Error: return {IconKind::Status, "error"};
    case EditorIcon::Info: return {IconKind::Status, "info"};
    case EditorIcon::Success: return {IconKind::Status, "success"};
    case EditorIcon::Warning: return {IconKind::Status, "warning"};
    }
    return {IconKind::Tool, "add"};
}

// ─── Content root ────────────────────────────────────────────────────────────

struct ContentState
{
    std::mutex mutex;
    std::filesystem::path icons;
    std::filesystem::path brand;
    std::filesystem::path sagaAssets;
    std::filesystem::path packageArt;
};

ContentState& Content()
{
    static ContentState state;
    return state;
}

std::filesystem::path ChildDirectory(const std::filesystem::path& root, const char* lower,
                                     const char* capitalized)
{
    std::error_code error;
    for (const char* name : {lower, capitalized})
        if (std::filesystem::is_directory(root / name, error))
            return root / name;
    return {};
}

// ─── SVG subset ──────────────────────────────────────────────────────────────

struct Shape
{
    QPainterPath path;
    QColor fill;
};

struct VectorImage
{
    QRectF viewBox;
    std::vector<Shape> shapes;
};

class PathParser
{
public:
    explicit PathParser(const QString& data) : text_(data.toStdString()) {}

    std::optional<QPainterPath> Parse()
    {
        QPainterPath path;
        path.setFillRule(Qt::OddEvenFill);
        char command = 0;
        QPointF current;
        QPointF start;
        QPointF lastControl;
        bool lastWasCubic = false;
        while (true)
        {
            SkipSeparators();
            if (position_ >= text_.size())
                break;
            const char next = text_[position_];
            if (std::isalpha(static_cast<unsigned char>(next)))
            {
                command = next;
                ++position_;
                if (command == 'Z')
                {
                    path.closeSubpath();
                    current = start;
                    lastWasCubic = false;
                    continue;
                }
            }
            else if (command == 0 || command == 'Z')
            {
                return std::nullopt;
            }

            double values[7] = {};
            const auto read = [&](int count)
            {
                for (int i = 0; i < count; ++i)
                    if (!Number(values[i]))
                        return false;
                return true;
            };
            switch (command)
            {
            case 'M':
                if (!read(2)) return std::nullopt;
                current = start = QPointF(values[0], values[1]);
                path.moveTo(current);
                command = 'L';  // further pairs are line-tos
                lastWasCubic = false;
                break;
            case 'L':
                if (!read(2)) return std::nullopt;
                current = QPointF(values[0], values[1]);
                path.lineTo(current);
                lastWasCubic = false;
                break;
            case 'H':
                if (!read(1)) return std::nullopt;
                current.setX(values[0]);
                path.lineTo(current);
                lastWasCubic = false;
                break;
            case 'V':
                if (!read(1)) return std::nullopt;
                current.setY(values[0]);
                path.lineTo(current);
                lastWasCubic = false;
                break;
            case 'C':
            {
                if (!read(6)) return std::nullopt;
                const QPointF c1(values[0], values[1]);
                lastControl = QPointF(values[2], values[3]);
                current = QPointF(values[4], values[5]);
                path.cubicTo(c1, lastControl, current);
                lastWasCubic = true;
                break;
            }
            case 'S':
            {
                if (!read(4)) return std::nullopt;
                const QPointF c1 = lastWasCubic ? 2 * current - lastControl : current;
                lastControl = QPointF(values[0], values[1]);
                current = QPointF(values[2], values[3]);
                path.cubicTo(c1, lastControl, current);
                lastWasCubic = true;
                break;
            }
            case 'A':
            {
                if (!read(7)) return std::nullopt;
                const QPointF to(values[5], values[6]);
                ArcTo(path, current, values[0], values[1], values[2],
                      values[3] != 0.0, values[4] != 0.0, to);
                current = to;
                lastWasCubic = false;
                break;
            }
            default:
                return std::nullopt;  // relative or unsupported command
            }
        }
        return path;
    }

private:
    void SkipSeparators()
    {
        while (position_ < text_.size() &&
               (std::isspace(static_cast<unsigned char>(text_[position_])) || text_[position_] == ','))
            ++position_;
    }

    bool Number(double& out)
    {
        SkipSeparators();
        if (position_ >= text_.size())
            return false;
        const char* begin = text_.c_str() + position_;
        char* end = nullptr;
        out = std::strtod(begin, &end);
        if (end == begin)
            return false;
        position_ += static_cast<std::size_t>(end - begin);
        return true;
    }

    // SVG endpoint arc to cubic Béziers (SVG 1.1, appendix F.6).
    static void ArcTo(QPainterPath& path, QPointF from, double rx, double ry, double rotation,
                      bool largeArc, bool sweep, QPointF to)
    {
        constexpr double pi = 3.14159265358979323846;
        if (from == to)
            return;
        rx = std::abs(rx);
        ry = std::abs(ry);
        if (rx == 0.0 || ry == 0.0)
        {
            path.lineTo(to);
            return;
        }
        const double phi = rotation * pi / 180.0;
        const double cosPhi = std::cos(phi);
        const double sinPhi = std::sin(phi);
        const double dx = (from.x() - to.x()) / 2.0;
        const double dy = (from.y() - to.y()) / 2.0;
        const double x1 = cosPhi * dx + sinPhi * dy;
        const double y1 = -sinPhi * dx + cosPhi * dy;
        const double lambda = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
        if (lambda > 1.0)
        {
            rx *= std::sqrt(lambda);
            ry *= std::sqrt(lambda);
        }
        const double numerator = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
        const double denominator = rx * rx * y1 * y1 + ry * ry * x1 * x1;
        const double factor = (largeArc != sweep ? 1.0 : -1.0) *
            std::sqrt(std::max(0.0, numerator / denominator));
        const double cxp = factor * rx * y1 / ry;
        const double cyp = -factor * ry * x1 / rx;
        const double cx = cosPhi * cxp - sinPhi * cyp + (from.x() + to.x()) / 2.0;
        const double cy = sinPhi * cxp + cosPhi * cyp + (from.y() + to.y()) / 2.0;
        const auto angle = [](double ux, double uy, double vx, double vy)
        {
            return std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
        };
        const double ux = (x1 - cxp) / rx;
        const double uy = (y1 - cyp) / ry;
        const double vx = (-x1 - cxp) / rx;
        const double vy = (-y1 - cyp) / ry;
        const double theta = angle(1.0, 0.0, ux, uy);
        double delta = angle(ux, uy, vx, vy);
        if (!sweep && delta > 0) delta -= 2 * pi;
        if (sweep && delta < 0) delta += 2 * pi;

        const int segments = std::max(1, static_cast<int>(std::ceil(std::abs(delta) / (pi / 2) - 1e-9)));
        const double step = delta / segments;
        const double t = 4.0 / 3.0 * std::tan(step / 4.0);
        const auto map = [&](double x, double y)
        {
            return QPointF(cx + rx * x * cosPhi - ry * y * sinPhi,
                           cy + rx * x * sinPhi + ry * y * cosPhi);
        };
        for (int i = 0; i < segments; ++i)
        {
            const double a1 = theta + i * step;
            const double a2 = a1 + step;
            const double c1 = std::cos(a1), s1 = std::sin(a1);
            const double c2 = std::cos(a2), s2 = std::sin(a2);
            path.cubicTo(map(c1 - t * s1, s1 + t * c1), map(c2 + t * s2, s2 - t * c2), map(c2, s2));
        }
    }

    std::string text_;
    std::size_t position_ = 0;
};

QString Attribute(const QString& element, const char* name)
{
    const QRegularExpression pattern(
        QStringLiteral("\\b%1=\"([^\"]*)\"").arg(QString::fromLatin1(name)));
    const auto match = pattern.match(element);
    return match.hasMatch() ? match.captured(1) : QString();
}

QTransform ParseTransform(const QString& value)
{
    QTransform transform;
    static const QRegularExpression part(
        QStringLiteral("(translate|scale)\\(([-0-9.eE\\s,]+)\\)"));
    auto it = part.globalMatch(value);
    while (it.hasNext())
    {
        const auto match = it.next();
        const QStringList numbers =
            match.captured(2).split(QRegularExpression(QStringLiteral("[\\s,]+")), Qt::SkipEmptyParts);
        const double a = numbers.value(0).toDouble();
        const double b = numbers.size() > 1 ? numbers.value(1).toDouble()
                                            : (match.captured(1) == QLatin1String("scale") ? a : 0.0);
        if (match.captured(1) == QLatin1String("translate"))
            transform.translate(a, b);
        else
            transform.scale(a, b);
    }
    return transform;
}

std::shared_ptr<const VectorImage> ParseSvg(const QString& text)
{
    auto image = std::make_shared<VectorImage>();
    const QRegularExpression rootPattern(QStringLiteral("<svg\\b[^>]*>"));
    const QString root = rootPattern.match(text).captured(0);
    const QStringList box =
        Attribute(root, "viewBox").split(QRegularExpression(QStringLiteral("[\\s,]+")), Qt::SkipEmptyParts);
    if (box.size() != 4)
        return nullptr;
    image->viewBox = QRectF(box[0].toDouble(), box[1].toDouble(), box[2].toDouble(), box[3].toDouble());

    std::vector<QTransform> stack{QTransform()};
    static const QRegularExpression elementPattern(QStringLiteral("<(/?)(g|path|rect)\\b([^>]*)>"));
    auto it = elementPattern.globalMatch(text);
    while (it.hasNext())
    {
        const auto match = it.next();
        const bool closing = !match.captured(1).isEmpty();
        const QString tag = match.captured(2);
        const QString body = match.captured(3);
        if (tag == QLatin1String("g"))
        {
            if (closing)
            {
                if (stack.size() > 1) stack.pop_back();
            }
            else
            {
                stack.push_back(ParseTransform(Attribute(body, "transform")) * stack.back());
                if (body.trimmed().endsWith(QLatin1Char('/'))) stack.pop_back();
            }
            continue;
        }
        if (closing)
            continue;
        Shape shape;
        shape.fill = QColor(Attribute(body, "fill"));
        if (!shape.fill.isValid())
            return nullptr;
        QPainterPath path;
        if (tag == QLatin1String("rect"))
        {
            path.addRect(QRectF(Attribute(body, "x").toDouble(), Attribute(body, "y").toDouble(),
                                Attribute(body, "width").toDouble(), Attribute(body, "height").toDouble()));
        }
        else
        {
            const auto parsed = PathParser(Attribute(body, "d")).Parse();
            if (!parsed)
                return nullptr;
            path = *parsed;
        }
        shape.path = stack.back().map(path);
        image->shapes.push_back(std::move(shape));
    }
    if (image->shapes.empty())
        return nullptr;
    return image;
}

std::shared_ptr<const VectorImage> LoadSvg(const std::filesystem::path& file)
{
    static std::mutex mutex;
    static std::unordered_map<std::string, std::shared_ptr<const VectorImage>> cache;
    const std::string key = file.generic_string();
    std::lock_guard lock(mutex);
    if (const auto found = cache.find(key); found != cache.end())
        return found->second;
    QFile input(QString::fromStdWString(file.wstring()));
    std::shared_ptr<const VectorImage> image;
    if (input.open(QIODevice::ReadOnly))
        image = ParseSvg(QString::fromUtf8(input.readAll()));
    cache.emplace(key, image);
    return image;
}

/// Mono object icons exist only for light surfaces; on dark surfaces the
/// two tones become the dark tool tones (#E6E6E3 outline, #4A4C51 fill).
QColor MonoOnDark(const QColor& color)
{
    if (color == QColor(0x11, 0x11, 0x11)) return QColor(0xE6, 0xE6, 0xE3);
    if (color == QColor(0xD9, 0xD9, 0xD4)) return QColor(0x4A, 0x4C, 0x51);
    return color;
}

QPixmap Render(const VectorImage& image, int pixelSize, qreal ratio, bool monoOnDark)
{
    const int side = static_cast<int>(std::lround(pixelSize * ratio));
    QPixmap pixmap(side, side);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.scale(side / image.viewBox.width(), side / image.viewBox.height());
    painter.translate(-image.viewBox.topLeft());
    for (const Shape& shape : image.shapes)
    {
        painter.setBrush(monoOnDark ? MonoOnDark(shape.fill) : shape.fill);
        painter.drawPath(shape.path);
    }
    painter.end();
    pixmap.setDevicePixelRatio(ratio);
    return pixmap;
}
} // namespace

void SetEditorContentRoot(const std::filesystem::path& contentRoot)
{
    ContentState& state = Content();
    std::lock_guard lock(state.mutex);
    state.icons = ChildDirectory(contentRoot, "icons", "Icons");
    state.brand = ChildDirectory(contentRoot, "brand", "Brand");
    state.sagaAssets = ChildDirectory(contentRoot, "sagaassets", "SagaAssets");
    state.packageArt = ChildDirectory(contentRoot, "packageart", "PackageArt");
}

std::filesystem::path EditorSagaAssetsFolder()
{
    ContentState& state = Content();
    std::lock_guard lock(state.mutex);
    return state.sagaAssets;
}

const char* EditorIconName(EditorIcon icon) noexcept
{
    return Entry(icon).file;
}

QPainterPath ParseSvgPathData(const QString& data)
{
    return PathParser(data).Parse().value_or(QPainterPath{});
}

bool IsDarkTheme()
{
    return QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
}

QIcon MakeEditorIcon(EditorIcon icon, EditorIconSurface surface, EditorIconColor color, int pixelSize)
{
    std::filesystem::path icons;
    {
        ContentState& state = Content();
        std::lock_guard lock(state.mutex);
        icons = state.icons;
    }
    if (icons.empty())
        return {};

    const bool dark = surface == EditorIconSurface::Dark ||
        (surface == EditorIconSurface::Theme && IsDarkTheme()) ||
        (surface == EditorIconSurface::Inverse && !IsDarkTheme());
    const char* variant = dark ? "dark" : "light";
    const IconEntry entry = Entry(icon);
    std::filesystem::path file;
    bool monoOnDark = false;
    switch (entry.kind)
    {
    case IconKind::Tool: file = icons / "tools" / variant; break;
    case IconKind::Status: file = icons / "status" / variant; break;
    case IconKind::Object:
        if (color == EditorIconColor::Mono)
        {
            file = icons / "objects" / "mono";
            monoOnDark = dark;
        }
        else
        {
            file = icons / "objects" / variant;
        }
        break;
    }
    file /= std::string(entry.file) + ".svg";

    const auto image = LoadSvg(file);
    if (!image)
        return {};
    QIcon result;
    for (const qreal ratio : {1.0, 2.0})
        result.addPixmap(Render(*image, pixelSize, ratio, monoOnDark));
    return result;
}

QImage EditorPackageArt(const std::string& packageId, bool onDarkSurface)
{
    std::filesystem::path folder;
    {
        ContentState& state = Content();
        std::lock_guard lock(state.mutex);
        folder = state.packageArt;
    }
    // A package id names the file, so it may hold only what an id holds.
    if (folder.empty() || packageId.empty() ||
        packageId.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-_") != std::string::npos ||
        packageId.front() == '.')
        return {};
    const auto file = folder / (packageId + (onDarkSurface ? ".dark.png" : ".png"));
    static std::mutex mutex;
    static std::unordered_map<std::string, QImage> cache;
    const std::string key = file.generic_string();
    std::lock_guard lock(mutex);
    if (const auto found = cache.find(key); found != cache.end())
        return found->second;
    QImage image(QString::fromStdWString(file.wstring()), "PNG");
    cache.emplace(key, image);
    return image;
}

QPixmap MakeSagaLogo(bool onDarkSurface, int pixelSize, qreal devicePixelRatio)
{
    std::filesystem::path brand;
    {
        ContentState& state = Content();
        std::lock_guard lock(state.mutex);
        brand = state.brand;
    }
    if (brand.empty())
        return {};
    const auto image = LoadSvg(brand / (onDarkSurface ? "saga-logo-dark.svg" : "saga-logo-light.svg"));
    if (!image)
        return {};
    return Render(*image, pixelSize, devicePixelRatio, false);
}

} // namespace SagaEditor
