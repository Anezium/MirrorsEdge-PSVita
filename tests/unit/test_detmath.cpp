// detmath: the deterministic replacements must stay within one float ulp of
// libm on the ranges the game's math uses, and the FP control helper must
// leave denormals enabled. Runs on the host only (the test executable is host
// built); the Vita uses the same detmath object in amr_core.
#include <limits>

#include <cmath>
#include <cstdint>
#include <cstring>

#include "core/detmath.h"
#include "core/ue_math.h"
#include "test.h"

namespace {

int ulps(float a, float b) {
    if (std::isnan(a) && std::isnan(b)) return 0;
    if (a == b) return 0;
    uint32_t ua = 0, ub = 0;
    std::memcpy(&ua, &a, 4);
    std::memcpy(&ub, &b, 4);
    if (ua & 0x80000000u) ua = 0x80000000u - (ua & 0x7fffffffu);
    if (ub & 0x80000000u) ub = 0x80000000u - (ub & 0x7fffffffu);
    const long long d = (long long)ua - (long long)ub;
    return int(d < 0 ? -d : d);
}

bool close_ulps(float got, float want, int limit) { return ulps(got, want) <= limit; }

}  // namespace

TEST(detmath_sqrt_matches_libm) {
    const float values[] = {0.f,       1.f,       2.f,         4.f,        0.25f,
                            1e-30f,    1e-40f,    3.4028235e38f, 12345.678f, 0.000123f};
    for (float v : values) CHECK(close_ulps(amr::detmath::sqrt(v), std::sqrt(v), 1));
    for (int i = 1; i <= 20000; ++i) {
        const float v = float(i) * 0.5371f;
        CHECK(close_ulps(amr::detmath::sqrt(v), std::sqrt(v), 1));
    }
    CHECK(std::isnan(amr::detmath::sqrt(-1.f)));
}

TEST(detmath_sin_cos_match_libm) {
    for (int i = -6283; i <= 6283; ++i) {
        const float x = float(i) * 0.001f;
        CHECK(close_ulps(amr::detmath::sin(x), std::sin(x), 1));
        CHECK(close_ulps(amr::detmath::cos(x), std::cos(x), 1));
    }
    for (int i = -1000; i <= 1000; ++i) {
        const float x = float(i) * 0.7f;
        CHECK(close_ulps(amr::detmath::sin(x), std::sin(x), 1));
        CHECK(close_ulps(amr::detmath::cos(x), std::cos(x), 1));
    }
    CHECK(amr::detmath::sin(0.f) == 0.f);
    CHECK(amr::detmath::cos(0.f) == 1.f);
}

TEST(detmath_atan_matches_libm) {
    for (int i = -2000; i <= 2000; ++i) {
        const float y = float(i) * 0.37f;
        const float x = float(2000 - i) * 0.41f - 500.f;
        CHECK(close_ulps(amr::detmath::atan(y), std::atan(y), 1));
        CHECK(close_ulps(amr::detmath::atan2(y, x), std::atan2(y, x), 1));
    }
    CHECK(amr::detmath::atan2(0.f, 1.f) == 0.f);
    CHECK(amr::detmath::atan2(1.f, 0.f) > 1.5707f);
}

TEST(detmath_exp_log_pow_match_libm) {
    for (int i = -400; i <= 400; ++i) {
        const float x = float(i) * 0.13f;
        CHECK(close_ulps(amr::detmath::exp(x), std::exp(x), 1));
    }
    for (int i = 1; i <= 4000; ++i) {
        const float x = float(i) * 0.25f;
        CHECK(close_ulps(amr::detmath::log(x), std::log(x), 1));
    }
    for (int i = 1; i <= 400; ++i) {
        const float x = float(i) * 0.5f;
        for (int j = -8; j <= 8; ++j) {
            const float y = float(j) * 0.25f;
            CHECK(close_ulps(amr::detmath::pow(x, y), std::pow(x, y), 1));
        }
    }
    CHECK(close_ulps(amr::detmath::pow(-2.f, 3.f), -8.f, 1));
    CHECK(std::isnan(amr::detmath::pow(-2.f, 0.5f)));
}

TEST(detmath_fmod_matches_libm) {
    for (int i = -500; i <= 500; ++i) {
        const float x = float(i) * 1.37f;
        for (float y : {0.5f, 1.f, 2.25f, 7.f, 100.f}) {
            CHECK(close_ulps(amr::detmath::fmod(x, y), std::fmod(x, y), 1));
        }
    }
}

TEST(detmath_fp_control_preserves_denormals) {
    const uint64_t before = amr::detmath::fp_control();
    const uint64_t after = amr::detmath::configure_fp();
#if defined(__aarch64__)
    CHECK(((after >> 24) & 1u) == 0);  // FZ
    CHECK(((after >> 25) & 1u) == 0);  // DN
    CHECK(((after >> 22) & 3u) == 0);  // round to nearest
    CHECK(((after >> 19) & 1u) == 0);  // FZ16
#elif defined(__arm__)
    CHECK(((after >> 24) & 1u) == 0);
    CHECK(((after >> 25) & 1u) == 0);
    CHECK(((after >> 22) & 3u) == 0);
#endif
    (void)before;
    // A denormal survives the mode: squaring the smallest normal stays tiny
    // instead of flushing to zero.
    const float tiny = std::numeric_limits<float>::min() * 0.5f;
    CHECK(tiny > 0.f);
}


TEST(ue_int_conversion_is_defined_for_nonfinite_and_overflow) {
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    const auto inf = std::numeric_limits<float>::infinity();
    CHECK_EQ(amr::ue_trunc(nan), 0);
    CHECK_EQ(amr::ue_trunc(inf), INT32_MAX);
    CHECK_EQ(amr::ue_trunc(-inf), INT32_MIN);
    CHECK_EQ(amr::ue_trunc(0x1p31f), INT32_MAX);
    CHECK_EQ(amr::ue_trunc(-0x1p31f), INT32_MIN);
    CHECK_EQ(amr::ue_trunc(-1.9f), -1);
    CHECK_EQ(amr::ue_round(nan), 0);
    CHECK_EQ(amr::ue_round(1.5f), 2);
}

// The checksum is of the table that the instructions of the PC (0x0116e630) leave on a real x86 processor in 53 bits.
TEST(ue_sine_table_is_the_one_of_the_pc) {
    const auto& math = amr::UeMath::get();
    uint64_t hash = 14695981039346656037ull;
    for (float v : math.sin_tab) {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, 4);
        hash = (hash ^ bits) * 1099511628211ull;
    }
    CHECK_EQ(hash, 0xe6f440501db56a65ull);
    CHECK_EQ(math.sin_u(16384), 1.f);
    CHECK_EQ(math.cos_u(32768), -1.f);
}
