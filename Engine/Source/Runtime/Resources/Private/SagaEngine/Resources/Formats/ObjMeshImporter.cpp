// SPDX-License-Identifier: MPL-2.0

#include "SagaEngine/Resources/Formats/StaticModel.h"

#include <charconv>
#include <cmath>
#include <map>

namespace SagaEngine::Resources
{
namespace
{
using Vec3 = std::array<float, 3>;
using UV = std::array<float, 2>;
using Corner = std::array<int, 3>; // Position, UV, normal. -1 means absent.
constexpr std::size_t kMaxVertices = 262144;
constexpr std::size_t kMaxIndices = 1572864;

std::string_view Word(std::string_view& line)
{
    constexpr auto spaces = " \t\r";
    const auto start = line.find_first_not_of(spaces);
    if (start == line.npos) return {};
    line.remove_prefix(start);
    const auto token = line.substr(0, line.find_first_of(spaces));
    line.remove_prefix(token.size());
    return token;
}

template<class T>
bool Number(std::string_view token, T& value)
{
    if (token.starts_with('+'))
    {
        token.remove_prefix(1);
        if (token.starts_with('-')) return false;
    }
    if (token.empty() || token.size() > 64) return false;
    const auto end = token.data() + token.size();
    const auto result = std::from_chars(token.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end && std::isfinite(static_cast<double>(value));
}

bool Index(std::string_view token, std::size_t count, int& index)
{
    int raw = 0;
    if (!Number(token, raw) || !raw) return false;
    // Negative indices are relative to the list at this face, not at EOF.
    index = raw < 0 ? static_cast<int>(count) + raw : raw - 1;
    return index >= 0 && static_cast<std::size_t>(index) < count;
}

bool ReadCorner(std::string_view token, const std::array<std::size_t, 3>& counts, Corner& c)
{
    c = {-1, -1, -1};
    const auto slash = token.find('/');
    if (!Index(token.substr(0, slash), counts[0], c[0])) return false;
    if (slash == token.npos) return true;
    token.remove_prefix(slash + 1);
    const auto next = token.find('/');
    if (next != 0 && !Index(token.substr(0, next), counts[1], c[1])) return false;
    return next == token.npos || Index(token.substr(next + 1), counts[2], c[2]);
}

bool Normalize(Vec3& result, double x, double y, double z)
{
    const double length = std::sqrt(x*x + y*y + z*z);
    if (!std::isfinite(length) || length == 0) return false;
    result = {static_cast<float>(x / length), static_cast<float>(y / length), static_cast<float>(z / length)};
    return true;
}

bool FaceNormal(const Vec3& a, const Vec3& b, const Vec3& c, Vec3& normal)
{
    const double x = double(b[0]) - a[0], y = double(b[1]) - a[1], z = double(b[2]) - a[2];
    const double u = double(c[0]) - a[0], v = double(c[1]) - a[1], w = double(c[2]) - a[2];
    return Normalize(normal, y*w - z*v, z*u - x*w, x*v - y*u);
}
} // namespace

std::optional<StaticModel> ImportObjModel(std::string_view text, std::string& problem)
{
    problem.clear();
    std::size_t lineNumber = 0;
    const auto fail = [&](const char* reason) -> std::optional<StaticModel>
    {
        problem = lineNumber ? "OBJ line " + std::to_string(lineNumber) + ": " + reason : reason;
        return std::nullopt;
    };
    if (text.size() > 32U * 1024U * 1024U || text.find('\0') != text.npos)
        return fail("Expected a text OBJ file up to 32 MiB.");
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);

    StaticModel model;
    model.metallic = 0;
    std::vector<Vec3> positions, normals;
    std::vector<UV> uvs;
    std::map<Corner, std::uint32_t> shared;
    while (!text.empty())
    {
        ++lineNumber;
        const auto end = text.find('\n');
        auto line = text.substr(0, end);
        text.remove_prefix(end == text.npos ? text.size() : end + 1);
        line = line.substr(0, line.find('#'));
        const auto op = Word(line);
        if (op.empty() || op == "o" || op == "g" || op == "s" || op == "mtllib" || op == "usemtl")
            continue;
        if (op == "v" || op == "vn" || op == "vt")
        {
            Vec3 v{};
            if (!Number(Word(line), v[0]) || !Number(Word(line), v[1]) ||
                (op != "vt" && !Number(Word(line), v[2])) || !Word(line).empty())
                return fail("Expected XYZ positions or normals, or two UV coordinates.");
            if (op == "vt")
            {
                if (uvs.size() >= kMaxVertices) return fail("Too many UVs.");
                uvs.push_back({v[0], 1.0f - v[1]});
            }
            else
            {
                auto& list = op == "v" ? positions : normals;
                if (list.size() >= kMaxVertices) return fail("Too many positions or normals.");
                if (op == "vn" && !Normalize(v, v[0], v[1], v[2])) return fail("Invalid normal.");
                list.push_back(v);
            }
            continue;
        }
        if (op != "f") return fail("Unsupported OBJ record. Export a triangle or quad mesh.");
        std::array<Corner, 4> corners{};
        std::size_t count = 0;
        for (auto token = Word(line); !token.empty(); token = Word(line))
        {
            if (count == 4) return fail("Triangulate faces with more than four corners before importing.");
            auto& c = corners[count++];
            if (!ReadCorner(token, {positions.size(), uvs.size(), normals.size()}, c))
                return fail("Missing or invalid face index.");
            if ((c[1] < 0) != (corners[0][1] < 0) || (c[2] < 0) != (corners[0][2] < 0))
                return fail("Use the same attributes for all corners of a face.");
        }
        if (count < 3) return fail("A face needs at least three corners.");
        const auto point = [&](std::size_t i) -> const Vec3& { return positions[corners[i % count][0]]; };
        Vec3 normal{};
        if (!FaceNormal(point(0), point(1), point(2), normal)) return fail("Degenerate face.");
        if (count == 4)
        {
            for (std::size_t i = 1; i < 4; ++i)
            {
                Vec3 n{};
                if (!FaceNormal(point(i), point(i+1), point(i+2), n) ||
                    n[0]*normal[0] + n[1]*normal[1] + n[2]*normal[2] < 0.9999f)
                    return fail("Triangulate concave or non-planar quads before importing.");
            }
        }
        if (model.indices.size() + (count - 2) * 3 > kMaxIndices) return fail("Too many triangles.");
        std::array<std::uint32_t, 4> indices{};
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto& c = corners[i];
            indices[i] = static_cast<std::uint32_t>(model.vertices.size());
            // Do not weld across a UV seam, a hard edge or a generated flat normal.
            if (c[2] >= 0)
            {
                const auto [it, added] = shared.try_emplace(c, indices[i]);
                if (!added) { indices[i] = it->second; continue; }
            }
            if (model.vertices.size() >= kMaxVertices) return fail("Too many vertices after splitting seams.");
            const auto& p = point(i);
            const auto& n = c[2] < 0 ? normal : normals[c[2]];
            const auto uv = c[1] < 0 ? UV{} : uvs[c[1]];
            model.vertices.push_back({p[0], p[1], p[2], n[0], n[1], n[2], uv[0], uv[1]});
        }
        model.indices.insert(model.indices.end(), {indices[0], indices[1], indices[2]});
        if (count == 4) model.indices.insert(model.indices.end(), {indices[0], indices[2], indices[3]});
    }
    if (model.indices.empty()) return fail("The OBJ contains no faces.");
    return model;
}
} // namespace SagaEngine::Resources
