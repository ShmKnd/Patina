// ============================================================================
// FetCompressor (FET compressor) unit tests
// ============================================================================
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <cmath>
#include <complex>
#include <vector>
#include "dsp/circuits/dynamics/FetCompressor.h"
#include "dsp/core/Oversampler.h"
#include "dsp/core/ProcessSpec.h"

using Catch::Approx;
static constexpr double kSR = 44100.0;

TEST_CASE("FET: prepare and reset without crash", "[FET]") {
    FetCompressor fc;
    fc.prepare(2, kSR);
    fc.reset();
    REQUIRE(true);
}

TEST_CASE("FET: prepare with ProcessSpec", "[FET]") {
    FetCompressor fc;
    patina::ProcessSpec spec;
    spec.sampleRate = kSR;
    spec.numChannels = 2;
    spec.maxBlockSize = 512;
    fc.prepare(spec);
    REQUIRE(true);
}

TEST_CASE("FET: silence in -> silence out", "[FET]") {
    FetCompressor fc;
    fc.prepare(1, kSR);
    FetCompressor::Params p;
    float out = 0.0f;
    for (int i = 0; i < 1000; ++i)
        out = fc.process(0, 0.0f, p);
    REQUIRE(std::fabs(out) < 1e-6f);
}

TEST_CASE("FET: 4:1 ratio compresses loud signal", "[FET]") {
    FetCompressor fc;
    fc.prepare(1, kSR);
    FetCompressor::Params p;
    p.inputGain = 0.7f;
    p.outputGain = 0.5f;
    p.attack = 0.3f;
    p.release = 0.3f;
    p.ratio = 0;  // 4:1
    p.mix = 1.0f;

    for (int i = 0; i < 8000; ++i) {
        float in = 0.8f * std::sin(2.0 * M_PI * 440.0 * i / kSR);
        fc.process(0, in, p);
    }

    float gr = fc.getGainReductionDb(0);
    REQUIRE(gr < 0.0f);
}

TEST_CASE("FET: higher ratio compresses more", "[FET]") {
    const int N = 8000;

    auto runAndGetGR = [&](int ratio) {
        FetCompressor fc;
        fc.prepare(1, kSR);
        FetCompressor::Params p;
        p.inputGain = 0.7f;
        p.outputGain = 0.5f;
        p.attack = 0.3f;
        p.release = 0.3f;
        p.ratio = ratio;
        p.mix = 1.0f;
        for (int i = 0; i < N; ++i) {
            float in = 0.8f * std::sin(2.0 * M_PI * 440.0 * i / kSR);
            fc.process(0, in, p);
        }
        return fc.getGainReductionDb(0);
    };

    float gr4  = runAndGetGR(0);   // 4:1
    float gr20 = runAndGetGR(3);   // 20:1
    REQUIRE(gr20 < gr4);
}

TEST_CASE("FET: All-Buttons mode applies extreme compression", "[FET]") {
    FetCompressor fc;
    fc.prepare(1, kSR);
    FetCompressor::Params p;
    p.inputGain = 0.8f;
    p.outputGain = 0.5f;
    p.attack = 0.1f;
    p.release = 0.3f;
    p.ratio = 4;  // All-Buttons
    p.mix = 1.0f;

    for (int i = 0; i < 8000; ++i) {
        float in = 0.8f * std::sin(2.0 * M_PI * 440.0 * i / kSR);
        fc.process(0, in, p);
    }

    float gr = fc.getGainReductionDb(0);
    REQUIRE(gr < -3.0f);
}

TEST_CASE("FET: fast attack responds quickly", "[FET]") {
    FetCompressor::Params p;
    p.inputGain = 0.8f;
    p.outputGain = 0.5f;
    p.attack = 0.0f;  // fastest (20us)
    p.release = 0.5f;
    p.ratio = 2;  // 12:1
    p.mix = 1.0f;

    const auto gainReductionAfter = [&](int samples) {
        FetCompressor fc;
        fc.prepare(1, kSR);
        for (int i = 0; i < samples; ++i)
            fc.process(0, 0.9f, p);
        return fc.getGainReductionDb(0);
    };

    const float grAtFiveMs = gainReductionAfter(221);
    const float steadyGr = gainReductionAfter(44100);
    REQUIRE(grAtFiveMs <= steadyGr * 0.75f);
}

TEST_CASE("FET: input gain drives into compression", "[FET]") {
    const int N = 8000;

    auto runAndGetGR = [&](float inputG) {
        FetCompressor fc;
        fc.prepare(1, kSR);
        FetCompressor::Params p;
        p.inputGain = inputG;
        p.outputGain = 0.5f;
        p.attack = 0.3f;
        p.release = 0.3f;
        p.ratio = 0;
        p.mix = 1.0f;
        for (int i = 0; i < N; ++i) {
            float in = 0.5f * std::sin(2.0 * M_PI * 440.0 * i / kSR);
            fc.process(0, in, p);
        }
        return fc.getGainReductionDb(0);
    };

    float grLow  = runAndGetGR(0.2f);
    float grHigh = runAndGetGR(0.9f);
    REQUIRE(grHigh < grLow);
}

TEST_CASE("FET: output stays bounded", "[FET]") {
    FetCompressor fc;
    fc.prepare(1, kSR);
    FetCompressor::Params p;
    p.inputGain = 1.0f;
    p.outputGain = 1.0f;
    p.attack = 0.0f;
    p.release = 0.0f;
    p.ratio = 4;
    p.mix = 1.0f;

    float maxAbs = 0.0f;
    for (int i = 0; i < 16000; ++i) {
        float in = 0.9f * std::sin(2.0 * M_PI * 440.0 * i / kSR);
        float out = fc.process(0, in, p);
        maxAbs = std::max(maxAbs, std::fabs(out));
    }
    REQUIRE(maxAbs < 50.0f);  // bounded, not infinite
    REQUIRE(std::isfinite(maxAbs));
}

TEST_CASE("FET: processBlock matches per-sample", "[FET]") {
    FetCompressor f1, f2;
    f1.prepare(1, kSR);
    f2.prepare(1, kSR);

    FetCompressor::Params p;
    p.inputGain = 0.5f;
    p.outputGain = 0.5f;
    p.attack = 0.3f;
    p.release = 0.3f;
    p.ratio = 0;
    p.mix = 1.0f;

    const int N = 256;
    std::vector<float> buf(N);
    for (int i = 0; i < N; ++i)
        buf[i] = 0.5f * std::sin(2.0 * M_PI * 440.0 * i / kSR);

    std::vector<float> ref(N);
    for (int i = 0; i < N; ++i)
        ref[i] = f1.process(0, buf[i], p);

    float* ptr = buf.data();
    f2.processBlock(&ptr, 1, N, p);

    for (int i = 0; i < N; ++i)
        REQUIRE(buf[i] == Approx(ref[i]).margin(1e-6f));
}

TEST_CASE("FET: getGainReductionDb returns valid range", "[FET]") {
    FetCompressor fc;
    fc.prepare(1, kSR);
    FetCompressor::Params p;
    p.inputGain = 0.5f;
    p.outputGain = 0.5f;
    p.ratio = 0;
    p.mix = 1.0f;

    float gr0 = fc.getGainReductionDb(0);
    REQUIRE(gr0 <= 0.0f);

    for (int i = 0; i < 8000; ++i) {
        float in = 0.8f * std::sin(2.0 * M_PI * 440.0 * i / kSR);
        fc.process(0, in, p);
    }
    float gr1 = fc.getGainReductionDb(0);
    REQUIRE(gr1 >= -60.0f);
    REQUIRE(gr1 <= 0.0f);
}

TEST_CASE("FET: multichannel independence", "[FET]") {
    FetCompressor fc;
    fc.prepare(2, kSR);
    FetCompressor::Params p;
    p.inputGain = 0.7f;
    p.outputGain = 0.5f;
    p.ratio = 0;
    p.mix = 1.0f;

    for (int i = 0; i < 8000; ++i) {
        float in = 0.8f * std::sin(2.0 * M_PI * 440.0 * i / kSR);
        fc.process(0, in, p);
        fc.process(1, 0.0f, p);
    }

    float gr0 = fc.getGainReductionDb(0);
    float gr1 = fc.getGainReductionDb(1);
    REQUIRE(gr0 < gr1);
}

TEST_CASE("FET: external gain uses modelled gain cell", "[FET]") {
    FetCompressor fc;
    fc.prepare(2, kSR);
    FetCompressor::Params p;
    p.outputGain = 0.5f;
    p.mix = 1.0f;
    const float out = fc.processWithGain(1, 0.5f, 0.5f, p);
    REQUIRE(std::isfinite(out));
    REQUIRE(fc.getGainReductionDb(1) == Approx(-6.0206f).margin(0.01f));
}

TEST_CASE("FET: gain-cell drive adds colour without changing GR", "[FET][drive]") {
    FetCompressor clean;
    FetCompressor driven;
    clean.prepare(1, 48000.0);
    driven.prepare(1, 48000.0);

    FetCompressor::Params cleanParams;
    cleanParams.outputGain = 0.5f;
    cleanParams.mix = 1.0f;
    auto drivenParams = cleanParams;
    drivenParams.driveDb = 18.0f;

    double differenceEnergy = 0.0;
    for (int i = 0; i < 4800; ++i)
    {
        const float input = 0.18f * std::sin(2.0 * M_PI * 1000.0 * i / 48000.0);
        const float cleanOutput = clean.processWithGain(0, input, 0.5f, cleanParams);
        const float drivenOutput = driven.processWithGain(0, input, 0.5f, drivenParams);
        const double difference = (double)drivenOutput - (double)cleanOutput;
        differenceEnergy += difference * difference;
        REQUIRE(std::isfinite(drivenOutput));
    }

    REQUIRE(differenceEnergy > 1.0e-7);
    REQUIRE(clean.getGainReductionDb(0) == Approx(driven.getGainReductionDb(0)).margin(1.0e-6f));
}

TEST_CASE("Oversampler: half-band latency matches impulse peak", "[oversampling]") {
    constexpr int N = 512;
    const auto verify = [](patina::OversamplingFactor factor, int expectedLatency) {
        patina::Oversampler<float> oversampler;
        oversampler.prepare(N, 1, factor, patina::FilterQuality::Medium);
        patina::compat::AudioBuffer<float> buffer(1, N);
        buffer.clear();
        buffer.setSample(0, 0, 1.0f);
        oversampler.process(buffer, N, [](auto&, int) noexcept {});

        int peakIndex = 0;
        for (int i = 1; i < N; ++i)
            if (std::abs(buffer.getSample(0, i)) > std::abs(buffer.getSample(0, peakIndex)))
                peakIndex = i;

        REQUIRE(oversampler.getLatency() == expectedLatency);
        REQUIRE(peakIndex == expectedLatency);
    };

    verify(patina::OversamplingFactor::x2, 45);
    verify(patina::OversamplingFactor::x4, 68);
    verify(patina::OversamplingFactor::x8, 80);
    verify(patina::OversamplingFactor::x16, 85);
}

TEST_CASE("Oversampler: 2x half-band suppresses nonlinear aliasing", "[oversampling]") {
    constexpr int N = 8192;
    constexpr double sampleRate = 48000.0;
    constexpr double inputFrequency = 18000.0;
    constexpr double aliasFrequency = 12000.0;
    patina::compat::AudioBuffer<float> native(1, N);
    patina::compat::AudioBuffer<float> oversampled(1, N);

    for (int i = 0; i < N; ++i)
    {
        const float input = 0.7f * std::sin(2.0 * M_PI * inputFrequency * i / sampleRate);
        native.setSample(0, i, input * input);
        oversampled.setSample(0, i, input);
    }

    patina::Oversampler<float> oversampler;
    oversampler.prepare(N, 1, patina::OversamplingFactor::x2,
                        patina::FilterQuality::Medium);
    oversampler.process(oversampled, N, [](auto& buffer, int samples) noexcept {
        auto* data = buffer.getWritePointer(0);
        for (int i = 0; i < samples; ++i)
            data[i] *= data[i];
    });

    const auto magnitudeAt = [](const float* data, int samples, double frequency) {
        std::complex<double> sum {};
        for (int i = 0; i < samples; ++i)
        {
            const double phase = -2.0 * M_PI * frequency * i / sampleRate;
            sum += static_cast<double>(data[i])
                 * std::complex<double>(std::cos(phase), std::sin(phase));
        }
        return 2.0 * std::abs(sum) / samples;
    };

    const int latency = oversampler.getLatency();
    const int measuredSamples = N - latency;
    const double nativeAlias = magnitudeAt(native.getReadPointer(0), measuredSamples,
                                           aliasFrequency);
    const double oversampledAlias = magnitudeAt(oversampled.getReadPointer(0) + latency,
                                                measuredSamples, aliasFrequency);
    REQUIRE(20.0 * std::log10(oversampledAlias / nativeAlias) < -68.0);
}

TEST_CASE("Oversampler: control channels can reset to unity", "[oversampling]") {
    constexpr int N = 128;
    for (const auto factor : { patina::OversamplingFactor::x2,
                               patina::OversamplingFactor::x4 })
    {
        patina::Oversampler<float> oversampler;
        oversampler.prepare(N, 2, factor, patina::FilterQuality::Medium);
        oversampler.resetChannel(1, 1.0f);

        patina::compat::AudioBuffer<float> buffer(2, N);
        for (int i = 0; i < N; ++i)
        {
            buffer.setSample(0, i, 0.0f);
            buffer.setSample(1, i, 1.0f);
        }
        oversampler.process(buffer, N, [](auto&, int) noexcept {});

        for (int i = 0; i < N; ++i)
        {
            REQUIRE(buffer.getSample(0, i) == Approx(0.0f).margin(1.0e-7f));
            REQUIRE(buffer.getSample(1, i) == Approx(1.0f).margin(1.0e-6f));
        }
    }
}

TEST_CASE("FET: soft knee is continuous at its upper boundary", "[FET]") {
    const auto steadyGrAt = [](double inputDb) {
        FetCompressor compressor;
        compressor.prepare({ 48000.0, 512, 1 });
        FetCompressor::Params params;
        params.inputGain = 0.0f;
        params.attack = 0.0f;
        params.release = 0.5f;
        params.ratio = 0;
        const float sample = (float)std::pow(10.0, inputDb / 20.0);
        for (int i = 0; i < 96000; ++i)
            (void)compressor.process(0, sample, params);
        return compressor.getGainReductionDb(0);
    };

    const float below = steadyGrAt(-18.05);
    const float above = steadyGrAt(-17.95);
    REQUIRE(std::abs(above - below) < 0.25f);
}
