#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <cmath>
#include "dsp/circuits/dynamics/VcaCompressor.h"

using Catch::Approx;
static constexpr double kSampleRate = 44100.0;

TEST_CASE("VCA: external gain uses Blackmer cell", "[VCA]")
{
    VcaCompressor vca;
    vca.prepare(1, kSampleRate);
    VcaCompressor::Params p;
    p.outputGain = 0.5f;
    p.mix = 1.0f;
    const float out = vca.processWithGain(0, 0.5f, 0.5f, p);
    REQUIRE(std::isfinite(out));
    REQUIRE(vca.getGainReductionDb(0) == Approx(-6.0206f).margin(0.01f));
}

TEST_CASE("VCA: knee width is continuous", "[VCA]")
{
    const auto measure = [](float kneeDb)
    {
        VcaCompressor vca;
        vca.prepare(1, kSampleRate);
        VcaCompressor::Params p;
        p.threshold = 0.5f; // -20 dBFS
        p.ratio = 0.4f;
        p.attack = 0.0f;
        p.release = 0.0f;
        p.outputGain = 0.5f;
        p.kneeDb = kneeDb;
        for (int i = 0; i < 100000; ++i)
            vca.processWithSidechain(0, 0.0f, 0.1f, p);
        return vca.getGainReductionDb(0);
    };

    const float hard = measure(0.0f);
    const float medium = measure(6.0f);
    const float wide = measure(18.0f);
    REQUIRE(std::isfinite(hard));
    REQUIRE(std::isfinite(medium));
    REQUIRE(std::isfinite(wide));
    REQUIRE(std::fabs(wide - hard) > 0.001f);
    REQUIRE(std::fabs(medium - wide) > 0.001f);
}
