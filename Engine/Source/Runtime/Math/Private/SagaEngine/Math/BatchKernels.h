// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/GeometryBatch.h"

namespace SagaEngine::Math::Detail
{
// Only spans, scalar values and references cross the ISA boundary.
struct BatchFunctions
{
    std::size_t width;
    void (*dot)(Batch3, Batch3, float*, std::size_t, std::size_t) noexcept;
    void (*distance)(Aabb3, Batch3, float*, std::size_t, std::size_t) noexcept;
    void (*overlap)(Aabb3, Batch3, const float*, std::uint32_t*, std::size_t, std::size_t) noexcept;
    using TransformFn = void (*)(const Mat4&, Batch3, BatchOutput3, std::size_t, std::size_t) noexcept;
    TransformFn points, directions;
};

#if defined(SAGA_MATH_HAS_AVX2)
const BatchFunctions& Avx2Functions() noexcept;
#endif

// One expression per operation, shared by scalar, four- and eight-lane paths.
// The dispatcher always supplies a whole number of vectors.
template<class L>
struct BatchKernels
{
    using V = typename L::Value;

    static inline V SumProducts(V ax, V ay, V az, V bx, V by, V bz) noexcept
    {
        return L::Add(L::Add(L::Mul(ax, bx), L::Mul(ay, by)), L::Mul(az, bz));
    }

    static void Dot(Batch3 a, Batch3 b, float* out, std::size_t i, std::size_t end) noexcept
    {
        for (; i < end; i += L::width)
            L::Store(out + i, SumProducts(L::Load(a.x.data()+i), L::Load(a.y.data()+i), L::Load(a.z.data()+i),
                                          L::Load(b.x.data()+i), L::Load(b.y.data()+i), L::Load(b.z.data()+i)));
    }

    static inline V Delta(V value, V low, V high) noexcept
    {
        return L::Sub(value, L::Max(low, L::Min(high, value)));
    }

    template<bool overlap>
    static void Box(Aabb3 box, Batch3 p, float* distances, const float* radii,
                    std::uint32_t* flags, std::size_t i, std::size_t end) noexcept
    {
        const V lx = L::Fill(box.min.x), hx = L::Fill(box.max.x);
        const V ly = L::Fill(box.min.y), hy = L::Fill(box.max.y);
        const V lz = L::Fill(box.min.z), hz = L::Fill(box.max.z);
        for (; i < end; i += L::width)
        {
            const V x = Delta(L::Load(p.x.data()+i), lx, hx);
            const V y = Delta(L::Load(p.y.data()+i), ly, hy);
            const V z = Delta(L::Load(p.z.data()+i), lz, hz);
            const V d2 = SumProducts(x, y, z, x, y, z);
            if constexpr (overlap)
            {
                const V r = L::Load(radii+i);
                L::StoreLessEqual(flags+i, d2, L::Mul(r, r));
            }
            else L::Store(distances+i, d2);
        }
    }

    static void Distance(Aabb3 box, Batch3 p, float* out, std::size_t i, std::size_t end) noexcept
    {
        Box<false>(box, p, out, nullptr, nullptr, i, end);
    }

    static void Overlap(Aabb3 box, Batch3 p, const float* radii, std::uint32_t* flags,
                        std::size_t i, std::size_t end) noexcept
    {
        Box<true>(box, p, nullptr, radii, flags, i, end);
    }

    template<bool translate>
    static inline V Row(const Mat4& m, int row, V x, V y, V z) noexcept
    {
        const V r = SumProducts(x, y, z, L::Fill(m.At(row, 0)), L::Fill(m.At(row, 1)), L::Fill(m.At(row, 2)));
        if constexpr (translate) return L::Add(r, L::Fill(m.At(row, 3)));
        else return r;
    }

    template<bool translate>
    static void Transform(const Mat4& m, Batch3 p, BatchOutput3 out,
                          std::size_t i, std::size_t end) noexcept
    {
        for (; i < end; i += L::width)
        {
            // Load the whole vector before in-place writes.
            const V x = L::Load(p.x.data()+i), y = L::Load(p.y.data()+i), z = L::Load(p.z.data()+i);
            L::Store(out.x.data()+i, Row<translate>(m, 0, x, y, z));
            L::Store(out.y.data()+i, Row<translate>(m, 1, x, y, z));
            L::Store(out.z.data()+i, Row<translate>(m, 2, x, y, z));
        }
    }

    static constexpr BatchFunctions table{L::width, Dot, Distance, Overlap, Transform<true>, Transform<false>};
};
} // namespace SagaEngine::Math::Detail
