// SPDX-License-Identifier: MPL-2.0
#include "BatchKernels.h"
#include "SagaEngine/Math/MathSimd.h"

#include <algorithm>
#include <functional>
#if defined(SAGA_MATH_HAS_AVX2) && defined(_MSC_VER)
#include <intrin.h>
#endif

namespace SagaEngine::Math
{
namespace
{
struct Scalar
{
    using Value = float;
    static constexpr std::size_t width = 1;
    static float Load(const float* p) noexcept { return *p; }
    static float Fill(float v) noexcept { return v; }
    static float Add(float a, float b) noexcept { return a + b; }
    static float Sub(float a, float b) noexcept { return a - b; }
    static float Mul(float a, float b) noexcept { return a * b; }
    static float Min(float a, float b) noexcept { return std::min(a, b); }
    static float Max(float a, float b) noexcept { return std::max(a, b); }
    static void Store(float* p, float v) noexcept { *p = v; }
    static void StoreLessEqual(std::uint32_t* p, float a, float b) noexcept { *p = a <= b; }
};

#if !defined(SAGA_SIMD_SCALAR)
struct Four
{
    using Value = Simd::Simd4f;
    static constexpr std::size_t width = 4;
    static Value Load(const float* p) noexcept { return Simd::LoadU(p); }
    static Value Fill(float v) noexcept { return Simd::Splat(v); }
    static Value Add(Value a, Value b) noexcept { return Simd::Add(a, b); }
    static Value Sub(Value a, Value b) noexcept { return Simd::Sub(a, b); }
    static Value Mul(Value a, Value b) noexcept { return Simd::Mul(a, b); }
    static Value Min(Value a, Value b) noexcept { return Simd::Min(a, b); }
    static Value Max(Value a, Value b) noexcept { return Simd::Max(a, b); }
    static void Store(float* p, Value v) noexcept { Simd::StoreU(p, v); }
    static void StoreLessEqual(std::uint32_t* p, Value a, Value b) noexcept
    {
#if defined(SAGA_SIMD_NEON)
        vst1q_u32(p, vshrq_n_u32(vcleq_f32(a, b), 31));
#else
        const auto mask = _mm_castps_si128(_mm_cmple_ps(a, b));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(p), _mm_srli_epi32(mask, 31));
#endif
    }
};
#if defined(SAGA_SIMD_NEON)
constexpr auto fourBackend = BatchBackend::Neon;
#else
constexpr auto fourBackend = BatchBackend::SSE2;
#endif
#endif

BatchBackend DetectBackend() noexcept
{
#if defined(SAGA_MATH_HAS_AVX2) && !defined(SAGA_SIMD_SCALAR)
#if defined(_MSC_VER)
    int cpu[4]{};
    __cpuid(cpu, 0);
    if (cpu[0] >= 7)
    {
        __cpuidex(cpu, 1, 0);
        // Check AVX, OSXSAVE and FMA before entering MSVC /arch:AVX2 code.
        // XGETBV is legal only when the OS has enabled extended state.
        constexpr int required = (1 << 28) | (1 << 27) | (1 << 12);
        if ((cpu[2] & required) == required && (_xgetbv(0) & 6) == 6)
        {
            __cpuidex(cpu, 7, 0);
            if ((cpu[1] & (1 << 5)) != 0) return BatchBackend::AVX2;
        }
    }
#else
    if (__builtin_cpu_supports("avx2")) return BatchBackend::AVX2;
#endif
#endif
#if defined(SAGA_SIMD_SCALAR)
    return BatchBackend::Scalar;
#else
    return fourBackend;
#endif
}

using Detail::BatchFunctions;
using Detail::BatchKernels;
constexpr auto& scalar = BatchKernels<Scalar>::table;

const BatchFunctions* Functions(BatchBackend backend) noexcept
{
    if (backend == BatchBackend::Auto) backend = NativeBatchBackend();
    if (backend == BatchBackend::Scalar) return &scalar;
#if !defined(SAGA_SIMD_SCALAR)
    if (backend == fourBackend) return &BatchKernels<Four>::table;
#if defined(SAGA_MATH_HAS_AVX2)
    if (backend == BatchBackend::AVX2 && NativeBatchBackend() == BatchBackend::AVX2)
        return &Detail::Avx2Functions();
#endif
#endif
    return nullptr;
}

bool Run(BatchBackend backend, std::size_t count, const auto& execute) noexcept
{
    const auto* kernels = Functions(backend);
    if (!kernels) return false;
    const auto end = count - count % kernels->width;
    if (end) execute(*kernels, 0, end);
    std::size_t next = end;
#if !defined(SAGA_SIMD_SCALAR)
    if (count - next >= 4)
    {
        execute(BatchKernels<Four>::table, next, next + 4);
        next += 4;
    }
#endif
    if (next < count) execute(scalar, next, count);
    return true;
}

bool SameSize(Batch3 p, std::size_t n) noexcept
{
    return p.x.size() == n && p.y.size() == n && p.z.size() == n;
}

bool Aliases(const auto& a, const auto& b) noexcept
{
    if (a.empty() || b.empty()) return false;
    const std::less<const void*> before;
    return before(a.data(), b.data() + b.size()) && before(b.data(), a.data() + a.size());
}

bool Disjoint(Batch3 p, const auto& out) noexcept
{
    return !Aliases(p.x, out) && !Aliases(p.y, out) && !Aliases(p.z, out);
}

bool TransformBatch(const Mat4& m, Batch3 p, BatchOutput3 out, BatchBackend backend, bool point) noexcept
{
    const auto n = p.x.size();
    if (!SameSize(p, n) || !SameSize({out.x, out.y, out.z}, n) ||
        Aliases(out.x, out.y) || Aliases(out.y, out.z) || Aliases(out.z, out.x)) return false;
    const bool inPlace = p.x.data() == out.x.data() && p.y.data() == out.y.data() && p.z.data() == out.z.data();
    if (!inPlace && (!Disjoint(p, out.x) || !Disjoint(p, out.y) || !Disjoint(p, out.z))) return false;
    return Run(backend, n, [&](const BatchFunctions& f, std::size_t i, std::size_t end) {
        (point ? f.points : f.directions)(m, p, out, i, end);
    });
}
} // namespace

BatchBackend NativeBatchBackend() noexcept
{
    static const auto selected = DetectBackend();
    return selected;
}

bool BatchBackendAvailable(BatchBackend backend) noexcept
{
    return Functions(backend) != nullptr;
}

const char* BatchBackendName(BatchBackend backend) noexcept
{
    switch (backend)
    {
        case BatchBackend::Auto: return "Auto";
        case BatchBackend::Scalar: return "Scalar";
        case BatchBackend::SSE2: return "SSE2";
        case BatchBackend::AVX2: return "AVX2";
        case BatchBackend::Neon: return "NEON";
    }
    return "Unknown";
}

bool DotBatch(Batch3 a, Batch3 b, std::span<float> output, BatchBackend backend) noexcept
{
    const auto n = output.size();
    if (!SameSize(a, n) || !SameSize(b, n) || !Disjoint(a, output) || !Disjoint(b, output)) return false;
    return Run(backend, n, [&](const BatchFunctions& f, std::size_t i, std::size_t end) {
        f.dot(a, b, output.data(), i, end);
    });
}

bool DistanceSquaredBatch(Aabb3 box, Batch3 p, std::span<float> output, BatchBackend backend) noexcept
{
    if (!SameSize(p, output.size()) || !Disjoint(p, output)) return false;
    return Run(backend, output.size(), [&](const BatchFunctions& f, std::size_t i, std::size_t end) {
        f.distance(box, p, output.data(), i, end);
    });
}

bool OverlapSpheresBatch(Aabb3 box, Batch3 p, std::span<const float> radii,
                         std::span<std::uint32_t> flags, BatchBackend backend) noexcept
{
    const auto n = flags.size();
    if (!SameSize(p, n) || radii.size() != n || !Disjoint(p, flags) || Aliases(flags, radii)) return false;
    return Run(backend, n, [&](const BatchFunctions& f, std::size_t i, std::size_t end) {
        f.overlap(box, p, radii.data(), flags.data(), i, end);
    });
}

bool TransformPointsBatch(const Mat4& m, Batch3 p, BatchOutput3 out, BatchBackend backend) noexcept
{
    return TransformBatch(m, p, out, backend, true);
}

bool TransformDirectionsBatch(const Mat4& m, Batch3 p, BatchOutput3 out, BatchBackend backend) noexcept
{
    return TransformBatch(m, p, out, backend, false);
}
} // namespace SagaEngine::Math
