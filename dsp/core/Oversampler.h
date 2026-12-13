/*
  ==============================================================================

    Oversampler.h
    Created: April 2026
    Author:  Patina Team

    High-quality polyphase oversampler with anti-aliasing filters
    - Supports 2x, 4x, 8x, 16x oversampling
    - Kaiser-windowed sinc FIR filter design
    - Zero JUCE dependency (pure C++17)
    - Efficient polyphase implementation
    
  ==============================================================================
*/

#pragma once

#include <array>
#include <cmath>
#include <vector>
#include <algorithm>
#include <functional>
#include <cassert>
#include <type_traits>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif
#include "AudioCompat.h"

namespace patina {

// ============================================================================
// Kaiser Window Functions
// ============================================================================

namespace detail {

// Modified Bessel function of the first kind, order 0
// Used for Kaiser window computation
inline double besselI0(double x) noexcept
{
    // Polynomial approximation
    const double ax = std::abs(x);
    
    if (ax < 3.75)
    {
        const double y = (x / 3.75) * (x / 3.75);
        return 1.0 + y * (3.5156229 
                       + y * (3.0899424 
                            + y * (1.2067492 
                                 + y * (0.2659732 
                                      + y * (0.0360768 
                                           + y * 0.0045813)))));
    }
    else
    {
        const double y = 3.75 / ax;
        return (std::exp(ax) / std::sqrt(ax)) 
             * (0.39894228 
              + y * (0.01328592 
                   + y * (0.00225319 
                        + y * (-0.00157565 
                             + y * (0.00916281 
                                  + y * (-0.02057706 
                                       + y * (0.02635537 
                                            + y * (-0.01647633 
                                                 + y * 0.00392377))))))));
    }
}

// Kaiser window coefficient
inline double kaiserWindow(int n, int N, double beta) noexcept
{
    const double alpha = 0.5 * (N - 1);
    const double ratio = (n - alpha) / alpha;
    const double arg = beta * std::sqrt(1.0 - ratio * ratio);
    return besselI0(arg) / besselI0(beta);
}

// Normalized sinc function: sin(pi*x) / (pi*x)
inline double sinc(double x) noexcept
{
    if (std::abs(x) < 1e-10)
        return 1.0;
    
    const double pi_x = compat::MathConstants<double>::pi * x;
    return std::sin(pi_x) / pi_x;
}

} // namespace detail

// ============================================================================
// FIR Filter Coefficient Generator
// ============================================================================

class FIRDesigner
{
public:
    // Design lowpass FIR filter using Kaiser window
    // cutoffNormalized: normalized cutoff frequency (0 to 0.5, where 0.5 = Nyquist)
    // numTaps: filter order (odd recommended for linear phase)
    // beta: Kaiser window shape parameter (larger = steeper rolloff, more ripple)
    //       β ≈ 5-6 for audio anti-aliasing, β ≈ 8-10 for high stopband attenuation
    static std::vector<double> designLowpass(double cutoffNormalized, 
                                              int numTaps, 
                                              double beta = 7.0) noexcept
    {
        std::vector<double> coeffs(static_cast<size_t>(numTaps));
        const int M = numTaps - 1;
        const double alpha = 0.5 * M;
        
        double sum = 0.0;
        
        for (int n = 0; n < numTaps; ++n)
        {
            // Ideal lowpass impulse response (sinc)
            const double sincVal = detail::sinc(2.0 * cutoffNormalized * (n - alpha));
            
            // Apply Kaiser window
            const double window = detail::kaiserWindow(n, numTaps, beta);
            
            coeffs[static_cast<size_t>(n)] = sincVal * window;
            sum += coeffs[static_cast<size_t>(n)];
        }
        
        // Normalize for unity DC gain
        if (sum != 0.0)
        {
            for (auto& c : coeffs)
                c /= sum;
        }
        
        return coeffs;
    }
    
    // Calculate recommended filter order based on transition bandwidth
    // transitionWidth: normalized transition bandwidth (e.g., 0.1 means 10% of Nyquist)
    // attenuation: desired stopband attenuation in dB (e.g., 96 dB)
    static int estimateFilterOrder(double transitionWidth, double attenuationDb) noexcept
    {
        // Kaiser formula for filter order
        int order = static_cast<int>(std::ceil((attenuationDb - 8.0) / (2.285 * compat::MathConstants<double>::twoPi * transitionWidth)));
        
        // Ensure odd number for symmetric linear phase
        if (order % 2 == 0)
            order++;
        
        // Minimum sensible order
        return std::max(order, 15);
    }
    
    // Calculate Kaiser beta from desired attenuation
    static double estimateKaiserBeta(double attenuationDb) noexcept
    {
        if (attenuationDb > 50.0)
            return 0.1102 * (attenuationDb - 8.7);
        else if (attenuationDb >= 21.0)
            return 0.5842 * std::pow(attenuationDb - 21.0, 0.4) + 0.07886 * (attenuationDb - 21.0);
        else
            return 0.0;
    }
};

// ============================================================================
// SIMD convolution helpers
// ============================================================================

namespace detail {

template<typename FloatType>
inline FloatType dotProduct(const FloatType* samples, const FloatType* coefficients,
                            int count) noexcept
{
    int i = 0;
    FloatType result = FloatType(0);

    if constexpr (std::is_same_v<FloatType, float>)
    {
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
        float32x4_t sum = vdupq_n_f32(0.0f);
        for (; i + 4 <= count; i += 4)
            sum = vmlaq_f32(sum, vld1q_f32(samples + i), vld1q_f32(coefficients + i));
#if defined(__aarch64__)
        result = vaddvq_f32(sum);
#else
        const float32x2_t pair = vadd_f32(vget_low_f32(sum), vget_high_f32(sum));
        const float32x2_t reduced = vpadd_f32(pair, pair);
        result = vget_lane_f32(reduced, 0);
#endif
#elif defined(__SSE2__)
        __m128 sum = _mm_setzero_ps();
        for (; i + 4 <= count; i += 4)
            sum = _mm_add_ps(sum, _mm_mul_ps(_mm_loadu_ps(samples + i),
                                             _mm_loadu_ps(coefficients + i)));
        alignas(16) float lanes[4];
        _mm_store_ps(lanes, sum);
        result = lanes[0] + lanes[1] + lanes[2] + lanes[3];
#endif
    }

    for (; i < count; ++i)
        result += samples[i] * coefficients[i];
    return result;
}

template<typename FloatType>
class MirroredHistory
{
public:
    void prepare(int samples)
    {
        size_ = std::max(1, samples);
        data_.assign(static_cast<size_t>(size_ * 2), FloatType(0));
        writePosition_ = 0;
    }

    void reset(FloatType value = FloatType(0)) noexcept
    {
        std::fill(data_.begin(), data_.end(), value);
        writePosition_ = 0;
    }

    void push(FloatType sample) noexcept
    {
        data_[static_cast<size_t>(writePosition_)] = sample;
        data_[static_cast<size_t>(writePosition_ + size_)] = sample;
        if (++writePosition_ >= size_)
            writePosition_ = 0;
    }

    FloatType delayed(int samples) const noexcept
    {
        const int delay = std::clamp(samples, 0, size_ - 1);
        return data_[static_cast<size_t>(writePosition_ + size_ - 1 - delay)];
    }

    FloatType dotNewestFirst(const std::vector<FloatType>& reversedCoefficients) const noexcept
    {
        const int count = static_cast<int>(reversedCoefficients.size());
        const auto* oldestSample = data_.data() + writePosition_ + size_ - count;
        return dotProduct(oldestSample, reversedCoefficients.data(), count);
    }

private:
    std::vector<FloatType> data_;
    int size_ = 1;
    int writePosition_ = 0;
};

} // namespace detail

// ============================================================================
// Polyphase FIR Filter for Efficient Resampling (Upsample)
// ============================================================================

template<typename FloatType = float>
class PolyphaseFilter
{
public:
    PolyphaseFilter() = default;
    
    // Initialize with FIR coefficients and oversampling factor
    void initialize(const std::vector<double>& coefficients, int oversampleFactor) noexcept
    {
        factor_ = oversampleFactor;
        
        // Pad coefficients to be divisible by factor
        size_t paddedSize = coefficients.size();
        while (paddedSize % static_cast<size_t>(factor_) != 0)
            paddedSize++;
        
        // Calculate number of taps per phase
        tapsPerPhase_ = static_cast<int>(paddedSize / static_cast<size_t>(factor_));
        
        // Decompose into polyphase components
        phases_.resize(static_cast<size_t>(factor_));
        for (int p = 0; p < factor_; ++p)
        {
            phases_[static_cast<size_t>(p)].resize(static_cast<size_t>(tapsPerPhase_), FloatType(0));
            
            for (int t = 0; t < tapsPerPhase_; ++t)
            {
                const size_t idx = static_cast<size_t>(p + t * factor_);
                if (idx < coefficients.size())
                    phases_[static_cast<size_t>(p)][static_cast<size_t>(t)] = static_cast<FloatType>(coefficients[idx]);
            }
        }
        
        // Initialize delay line
        delayLine_.resize(static_cast<size_t>(tapsPerPhase_), FloatType(0));
        delayIndex_ = 0;
    }
    
    void reset() noexcept
    {
        std::fill(delayLine_.begin(), delayLine_.end(), FloatType(0));
        delayIndex_ = 0;
    }
    
    // Push a new sample into the delay line
    void push(FloatType sample) noexcept
    {
        delayLine_[static_cast<size_t>(delayIndex_)] = sample;
        if (--delayIndex_ < 0)
            delayIndex_ = tapsPerPhase_ - 1;
    }
    
    // Compute output for a specific polyphase
    FloatType computePhase(int phase) const noexcept
    {
        const auto& phaseCoeffs = phases_[static_cast<size_t>(phase)];
        FloatType sum = FloatType(0);
        
        int idx = delayIndex_;
        for (int t = 0; t < tapsPerPhase_; ++t)
        {
            sum += delayLine_[static_cast<size_t>(idx)] * phaseCoeffs[static_cast<size_t>(t)];
            if (++idx >= tapsPerPhase_)
                idx = 0;
        }
        
        return sum;
    }
    
    int getFactor() const noexcept { return factor_; }
    int getTapsPerPhase() const noexcept { return tapsPerPhase_; }
    
private:
    int factor_ = 1;
    int tapsPerPhase_ = 0;
    std::vector<std::vector<FloatType>> phases_;
    std::vector<FloatType> delayLine_;
    int delayIndex_ = 0;
};

// ============================================================================
// Direct-form FIR Decimator (for downsampling)
// Accepts every input sample, outputs 1 sample per `factor` inputs.
// ============================================================================

template<typename FloatType = float>
class FIRDecimator
{
public:
    FIRDecimator() = default;

    void initialize(const std::vector<double>& coefficients, int decimateFactor) noexcept
    {
        factor_   = decimateFactor;
        numTaps_  = static_cast<int>(coefficients.size());
        coeffs_.resize(static_cast<size_t>(numTaps_));
        for (int i = 0; i < numTaps_; ++i)
            coeffs_[static_cast<size_t>(i)] = static_cast<FloatType>(coefficients[static_cast<size_t>(i)]);
        delayLine_.assign(static_cast<size_t>(numTaps_), FloatType(0));
        delayIndex_ = 0;
        inputCount_ = 0;
    }

    void reset() noexcept
    {
        std::fill(delayLine_.begin(), delayLine_.end(), FloatType(0));
        delayIndex_ = 0;
        inputCount_ = 0;
    }

    // Push one sample. Returns true when an output sample is ready (every `factor` inputs).
    bool push(FloatType sample) noexcept
    {
        delayLine_[static_cast<size_t>(delayIndex_)] = sample;
        if (++delayIndex_ >= numTaps_)
            delayIndex_ = 0;
        ++inputCount_;
        return (inputCount_ % factor_) == 0;
    }

    // Call after push() returns true to get the decimated output.
    FloatType compute() const noexcept
    {
        FloatType sum = FloatType(0);
        int idx = delayIndex_;
        for (int t = 0; t < numTaps_; ++t)
        {
            if (--idx < 0) idx = numTaps_ - 1;
            sum += delayLine_[static_cast<size_t>(idx)] * coeffs_[static_cast<size_t>(t)];
        }
        return sum;
    }

    int getFactor()  const noexcept { return factor_; }
    int getNumTaps() const noexcept { return numTaps_; }

private:
    int factor_   = 1;
    int numTaps_  = 0;
    int delayIndex_ = 0;
    int inputCount_ = 0;
    std::vector<FloatType> coeffs_;
    std::vector<FloatType> delayLine_;
};

// ============================================================================
// Main Oversampler Class
// ============================================================================

enum class OversamplingFactor
{
    None = 1,
    x2   = 2,
    x4   = 4,
    x8   = 8,
    x16  = 16
};

enum class FilterQuality
{
    Low,      // ~48 dB stopband attenuation, lower latency
    Medium,   // ~72 dB stopband attenuation
    High,     // ~96 dB stopband attenuation
    Ultra     // ~120 dB stopband attenuation, highest quality
};

namespace detail {

inline double attenuationForQuality(FilterQuality quality) noexcept
{
    switch (quality)
    {
        case FilterQuality::Low:    return 48.0;
        case FilterQuality::Medium: return 72.0;
        case FilterQuality::High:   return 96.0;
        case FilterQuality::Ultra:  return 120.0;
    }
    return 96.0;
}

inline std::vector<double> designHalfBand(FilterQuality quality)
{
    const double attenuation = attenuationForQuality(quality);
    int taps = FIRDesigner::estimateFilterOrder(0.05, attenuation);

    // 4m+1 taps puts the 0.5 centre coefficient in the even polyphase arm.
    while ((taps - 1) % 4 != 0)
        taps += 2;

    auto coefficients = FIRDesigner::designLowpass(
        0.25, taps, FIRDesigner::estimateKaiserBeta(attenuation));
    const int centre = (taps - 1) / 2;

    double oddSum = 0.0;
    for (int i = 0; i < taps; ++i)
    {
        if (i == centre)
            coefficients[static_cast<size_t>(i)] = 0.5;
        else if ((i & 1) == 0)
            coefficients[static_cast<size_t>(i)] = 0.0;
        else
            oddSum += coefficients[static_cast<size_t>(i)];
    }

    const double oddScale = oddSum != 0.0 ? 0.5 / oddSum : 1.0;
    for (int i = 1; i < taps; i += 2)
        coefficients[static_cast<size_t>(i)] *= oddScale;
    return coefficients;
}

template<typename FloatType>
class HalfBand2xStage
{
public:
    void prepare(int numChannels, FilterQuality quality)
    {
        const auto coefficients = designHalfBand(quality);
        const int taps = static_cast<int>(coefficients.size());
        centreDelay_ = (taps - 1) / 4;
        const int oddCount = (taps - 1) / 2;

        std::vector<FloatType> interpolateNewest(static_cast<size_t>(oddCount));
        std::vector<FloatType> decimateNewest(static_cast<size_t>(oddCount));
        for (int i = 0; i < oddCount; ++i)
        {
            const auto coefficient = static_cast<FloatType>(coefficients[static_cast<size_t>(2 * i + 1)]);
            interpolateNewest[static_cast<size_t>(i)] = FloatType(2) * coefficient;
            decimateNewest[static_cast<size_t>(i)] = coefficient;
        }
        interpolateReversed_.assign(interpolateNewest.rbegin(), interpolateNewest.rend());
        decimateReversed_.assign(decimateNewest.rbegin(), decimateNewest.rend());

        channels_.resize(static_cast<size_t>(std::max(1, numChannels)));
        for (auto& channel : channels_)
        {
            channel.upsample.prepare(oddCount);
            channel.downsampleEven.prepare(oddCount);
            channel.downsampleOdd.prepare(oddCount);
        }
        reset();
    }

    void reset() noexcept
    {
        for (auto& channel : channels_)
        {
            channel.upsample.reset();
            channel.downsampleEven.reset();
            channel.downsampleOdd.reset();
        }
    }

    void resetChannel(int channel, FloatType value) noexcept
    {
        if (channel < 0 || channel >= static_cast<int>(channels_.size()))
            return;
        auto& state = channels_[static_cast<size_t>(channel)];
        state.upsample.reset(value);
        state.downsampleEven.reset(value);
        state.downsampleOdd.reset(value);
    }

    void upsample(const compat::AudioBuffer<FloatType>& input,
                  compat::AudioBuffer<FloatType>& output,
                  int numInputSamples) noexcept
    {
        const int channels = std::min(input.getNumChannels(), output.getNumChannels());
        for (int ch = 0; ch < channels; ++ch)
        {
            const auto* source = input.getReadPointer(ch);
            auto* destination = output.getWritePointer(ch);
            auto& history = channels_[static_cast<size_t>(ch)].upsample;
            for (int i = 0; i < numInputSamples; ++i)
            {
                history.push(source[i]);
                destination[2 * i] = history.delayed(centreDelay_);
                destination[2 * i + 1] = history.dotNewestFirst(interpolateReversed_);
            }
        }
    }

    void downsample(const compat::AudioBuffer<FloatType>& input,
                    compat::AudioBuffer<FloatType>& output,
                    int numOutputSamples) noexcept
    {
        const int channels = std::min(input.getNumChannels(), output.getNumChannels());
        for (int ch = 0; ch < channels; ++ch)
        {
            const auto* source = input.getReadPointer(ch);
            auto* destination = output.getWritePointer(ch);
            auto& state = channels_[static_cast<size_t>(ch)];
            for (int i = 0; i < numOutputSamples; ++i)
            {
                state.downsampleEven.push(source[2 * i]);
                state.downsampleOdd.push(source[2 * i + 1]);
                destination[i] = state.downsampleEven.dotNewestFirst(decimateReversed_)
                               + FloatType(0.5) * state.downsampleOdd.delayed(centreDelay_);
            }
        }
    }

    // Decimation emits after the odd sample in each pair, which advances the
    // base-rate impulse peak by one sample relative to the FIR group delay.
    int getRoundTripLatency() const noexcept { return centreDelay_ * 2 - 1; }

private:
    struct ChannelState
    {
        MirroredHistory<FloatType> upsample;
        MirroredHistory<FloatType> downsampleEven;
        MirroredHistory<FloatType> downsampleOdd;
    };

    std::vector<ChannelState> channels_;
    std::vector<FloatType> interpolateReversed_;
    std::vector<FloatType> decimateReversed_;
    int centreDelay_ = 0;
};

} // namespace detail

template<typename FloatType = float>
class Oversampler
{
public:
    Oversampler() = default;

    // A 2x half-band stage is the common building block. 4x is two stages,
    // while 8x and 16x reuse the same path for API compatibility.
    void prepare(int maxBlockSize,
                 int numChannels,
                 OversamplingFactor factor = OversamplingFactor::x2,
                 FilterQuality quality = FilterQuality::High) noexcept
    {
        factor_ = static_cast<int>(factor);
        numChannels_ = std::max(1, numChannels);
        maxBlockSize_ = std::max(1, maxBlockSize);
        stages_.clear();
        intermediateBuffers_.clear();
        latency_ = 0;

        if (factor_ <= 1)
        {
            factor_ = 1;
            oversampledBuffer_.setSize(numChannels_, maxBlockSize_);
            return;
        }

        int remaining = factor_;
        while (remaining > 1 && (remaining & 1) == 0)
        {
            stages_.emplace_back();
            stages_.back().prepare(numChannels_, quality);
            remaining /= 2;
        }
        if (remaining != 1)
        {
            factor_ = 1;
            stages_.clear();
            oversampledBuffer_.setSize(numChannels_, maxBlockSize_);
            return;
        }

        int stageSamples = maxBlockSize_;
        double latency = 0.0;
        double stageRate = 1.0;
        for (size_t i = 0; i < stages_.size(); ++i)
        {
            stageSamples *= 2;
            latency += static_cast<double>(stages_[i].getRoundTripLatency()) / stageRate;
            stageRate *= 2.0;
            if (i + 1 < stages_.size())
            {
                intermediateBuffers_.emplace_back();
                intermediateBuffers_.back().setSize(numChannels_, stageSamples);
            }
        }
        latency_ = static_cast<int>(std::lround(latency));
        if (stages_.size() >= 3)
            ++latency_; // accumulated decimation phase for the legacy 8x/16x API
        oversampledBuffer_.setSize(numChannels_, maxBlockSize_ * factor_);
        reset();
    }

    void reset() noexcept
    {
        for (auto& stage : stages_)
            stage.reset();
        for (auto& buffer : intermediateBuffers_)
            buffer.clear();
        oversampledBuffer_.clear();
    }

    // Control streams such as gain envelopes often have a neutral value other
    // than zero. Priming those channels avoids a startup ramp without changing
    // the reset behaviour of ordinary audio channels.
    void resetChannel(int channel, FloatType value) noexcept
    {
        if (channel < 0 || channel >= numChannels_)
            return;
        for (auto& stage : stages_)
            stage.resetChannel(channel, value);
        for (auto& buffer : intermediateBuffers_)
            std::fill_n(buffer.getWritePointer(channel), buffer.getNumSamples(), value);
        std::fill_n(oversampledBuffer_.getWritePointer(channel),
                    oversampledBuffer_.getNumSamples(), value);
    }

    compat::AudioBuffer<FloatType>& getOversampledBuffer() noexcept
    {
        return oversampledBuffer_;
    }

    int getFactor() const noexcept { return factor_; }
    int getLatency() const noexcept { return latency_; }

    int upsample(const compat::AudioBuffer<FloatType>& input, int numSamples) noexcept
    {
        if (factor_ <= 1)
        {
            copyBuffer(input, oversampledBuffer_, numSamples);
            return numSamples;
        }

        const compat::AudioBuffer<FloatType>* source = &input;
        int currentSamples = numSamples;
        for (size_t i = 0; i < stages_.size(); ++i)
        {
            auto& destination = i + 1 == stages_.size()
                ? oversampledBuffer_ : intermediateBuffers_[i];
            stages_[i].upsample(*source, destination, currentSamples);
            currentSamples *= 2;
            source = &destination;
        }
        return currentSamples;
    }

    void downsample(compat::AudioBuffer<FloatType>& output, int numOutputSamples) noexcept
    {
        if (factor_ <= 1)
        {
            copyBuffer(oversampledBuffer_, output, numOutputSamples);
            return;
        }

        const compat::AudioBuffer<FloatType>* source = &oversampledBuffer_;
        for (int i = static_cast<int>(stages_.size()) - 1; i >= 0; --i)
        {
            const int outputSamples = numOutputSamples * (1 << i);
            auto& destination = i == 0 ? output : intermediateBuffers_[static_cast<size_t>(i - 1)];
            stages_[static_cast<size_t>(i)].downsample(*source, destination, outputSamples);
            source = &destination;
        }
    }

    template<typename ProcessFunc>
    void process(compat::AudioBuffer<FloatType>& buffer,
                 int numSamples,
                 ProcessFunc&& processFunc) noexcept
    {
        if (factor_ <= 1)
        {
            processFunc(buffer, numSamples);
            return;
        }

        const int oversampledSamples = upsample(buffer, numSamples);
        processFunc(oversampledBuffer_, oversampledSamples);
        downsample(buffer, numSamples);
    }

private:
    void copyBuffer(const compat::AudioBuffer<FloatType>& source,
                    compat::AudioBuffer<FloatType>& destination,
                    int samples) noexcept
    {
        const int channels = std::min(source.getNumChannels(), destination.getNumChannels());
        for (int ch = 0; ch < channels; ++ch)
            std::copy_n(source.getReadPointer(ch), samples, destination.getWritePointer(ch));
    }

    int factor_ = 1;
    int numChannels_ = 0;
    int maxBlockSize_ = 0;
    int latency_ = 0;
    std::vector<detail::HalfBand2xStage<FloatType>> stages_;
    std::vector<compat::AudioBuffer<FloatType>> intermediateBuffers_;
    compat::AudioBuffer<FloatType> oversampledBuffer_;
};

// ============================================================================
// Multi-stage Oversampler (for very high ratios like 16x or 32x)
// More efficient than single-stage for high ratios
// ============================================================================

template<typename FloatType = float>
class MultistageOversampler
{
public:
    MultistageOversampler() = default;
    
    // Initialize with total oversampling factor
    // Will automatically split into 2x stages
    void prepare(int maxBlockSize, 
                 int numChannels, 
                 int totalFactor,
                 FilterQuality quality = FilterQuality::High) noexcept
    {
        numChannels_ = numChannels;
        maxBlockSize_ = maxBlockSize;
        totalFactor_ = totalFactor;
        
        // Determine number of 2x stages needed
        int remaining = totalFactor;
        stages_.clear();
        stageBuffers_.clear();
        
        int currentBlockSize = maxBlockSize;
        
        while (remaining > 1)
        {
            stages_.emplace_back();
            stages_.back().prepare(currentBlockSize, numChannels, OversamplingFactor::x2, quality);
            
            currentBlockSize *= 2;
            remaining /= 2;
        }
        
        // Allocate intermediate buffers
        currentBlockSize = maxBlockSize;
        for (size_t i = 0; i < stages_.size(); ++i)
        {
            currentBlockSize *= 2;
            stageBuffers_.emplace_back();
            stageBuffers_.back().setSize(numChannels, currentBlockSize);
        }
        
        // Calculate total latency
        double totalLatency = 0.0;
        double stageRate = 1.0;
        for (auto& stage : stages_)
        {
            totalLatency += static_cast<double>(stage.getLatency()) / stageRate;
            stageRate *= 2.0;
        }
        totalLatency_ = static_cast<int>(std::lround(totalLatency));
        if (stages_.size() >= 3)
            ++totalLatency_;
    }
    
    void reset() noexcept
    {
        for (auto& stage : stages_)
            stage.reset();
        for (auto& buf : stageBuffers_)
            buf.clear();
    }
    
    int getTotalFactor() const noexcept { return totalFactor_; }
    int getTotalLatency() const noexcept { return totalLatency_; }
    int getNumStages() const noexcept { return static_cast<int>(stages_.size()); }
    
    // Get final oversampled buffer
    compat::AudioBuffer<FloatType>& getOversampledBuffer() noexcept
    {
        if (stageBuffers_.empty())
        {
            static compat::AudioBuffer<FloatType> dummy;
            return dummy;
        }
        return stageBuffers_.back();
    }
    
    // Upsample through all stages
    int upsample(const compat::AudioBuffer<FloatType>& input, int numSamples) noexcept
    {
        if (stages_.empty())
            return numSamples;
        
        // First stage uses input
        int currentSamples = stages_[0].upsample(input, numSamples);
        
        // Copy to first stage buffer
        copyBuffer(stages_[0].getOversampledBuffer(), stageBuffers_[0], currentSamples);
        
        // Subsequent stages
        for (size_t i = 1; i < stages_.size(); ++i)
        {
            currentSamples = stages_[i].upsample(stageBuffers_[i - 1], currentSamples);
            copyBuffer(stages_[i].getOversampledBuffer(), stageBuffers_[i], currentSamples);
        }
        
        return currentSamples;
    }
    
    // Downsample through all stages (reverse order)
    void downsample(compat::AudioBuffer<FloatType>& output, int numOutputSamples) noexcept
    {
        if (stages_.empty())
            return;
        
        int currentSamples = numOutputSamples * totalFactor_;
        
        // Process stages in reverse
        for (int i = static_cast<int>(stages_.size()) - 1; i >= 0; --i)
        {
            currentSamples /= 2;
            
            if (i > 0)
            {
                stages_[static_cast<size_t>(i)].downsample(stageBuffers_[static_cast<size_t>(i) - 1], currentSamples);
                // Copy the decimated result into the previous stage's internal buffer
                // so that stage (i-1) downsamples the *processed* signal, not the
                // original upsampled data that was stored there during upsample().
                copyBuffer(stageBuffers_[static_cast<size_t>(i) - 1],
                           stages_[static_cast<size_t>(i) - 1].getOversampledBuffer(),
                           currentSamples);
            }
            else
            {
                stages_[0].downsample(output, currentSamples);
            }
        }
    }
    
    // Process with callback
    template<typename ProcessFunc>
    void process(compat::AudioBuffer<FloatType>& buffer, 
                 int numSamples, 
                 ProcessFunc&& processFunc) noexcept
    {
        if (stages_.empty())
        {
            processFunc(buffer, numSamples);
            return;
        }
        
        const int oversampledSamples = upsample(buffer, numSamples);

        // processFunc writes into stageBuffers_.back() (the public oversampled buffer).
        // After processing we must copy the result back into stages_.back().oversampledBuffer_
        // so that downsample() — which reads from that internal buffer — sees the DSP output.
        processFunc(getOversampledBuffer(), oversampledSamples);

        // Write processed stageBuffer back into the last stage's internal oversampledBuffer_
        {
            auto& lastStage  = stages_.back();
            auto& stageBuf   = stageBuffers_.back();
            auto& internalBuf = lastStage.getOversampledBuffer();
            for (int ch = 0; ch < numChannels_; ++ch)
            {
                const FloatType* src = stageBuf.getReadPointer(ch);
                FloatType*       dst = internalBuf.getWritePointer(ch);
                if (src && dst)
                    std::copy(src, src + oversampledSamples, dst);
            }
        }

        downsample(buffer, numSamples);
    }
    
private:
    void copyBuffer(const compat::AudioBuffer<FloatType>& src,
                    compat::AudioBuffer<FloatType>& dst,
                    int numSamples) noexcept
    {
        for (int ch = 0; ch < numChannels_; ++ch)
        {
            const FloatType* srcPtr = src.getReadPointer(ch);
            FloatType* dstPtr = dst.getWritePointer(ch);
            if (srcPtr && dstPtr)
            {
                for (int i = 0; i < numSamples; ++i)
                    dstPtr[i] = srcPtr[i];
            }
        }
    }
    
    int numChannels_ = 0;
    int maxBlockSize_ = 0;
    int totalFactor_ = 1;
    int totalLatency_ = 0;
    
    std::vector<Oversampler<FloatType>> stages_;
    std::vector<compat::AudioBuffer<FloatType>> stageBuffers_;
};

} // namespace patina
