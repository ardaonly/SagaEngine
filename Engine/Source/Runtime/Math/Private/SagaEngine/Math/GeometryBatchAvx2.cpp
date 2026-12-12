// SPDX-License-Identifier: MPL-2.0
#if defined(SAGA_MATH_HAS_AVX2)
#include "BatchKernels.h"
#include <immintrin.h>

namespace SagaEngine::Math::Detail
{
namespace
{
struct Eight
{
    using Value = __m256;
    static constexpr std::size_t width = 8;
    static Value Load(const float* p) noexcept { return _mm256_loadu_ps(p); }
    static Value Fill(float v) noexcept { return _mm256_set1_ps(v); }
    static Value Add(Value a, Value b) noexcept { return _mm256_add_ps(a, b); }
    static Value Sub(Value a, Value b) noexcept { return _mm256_sub_ps(a, b); }
    static Value Mul(Value a, Value b) noexcept { return _mm256_mul_ps(a, b); }
    static Value Min(Value a, Value b) noexcept { return _mm256_min_ps(a, b); }
    static Value Max(Value a, Value b) noexcept { return _mm256_max_ps(a, b); }
    static void Store(float* p, Value v) noexcept { _mm256_storeu_ps(p, v); }
    static void StoreLessEqual(std::uint32_t* p, Value a, Value b) noexcept
    {
        const auto mask = _mm256_castps_si256(_mm256_cmp_ps(a, b, _CMP_LE_OQ));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(p), _mm256_srli_epi32(mask, 31));
    }
};
} // namespace

const BatchFunctions& Avx2Functions() noexcept
{
    return BatchKernels<Eight>::table;
}
} // namespace SagaEngine::Math::Detail
#endif
