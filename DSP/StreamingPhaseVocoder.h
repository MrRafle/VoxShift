/* StreamingPhaseVocoder.h */

#pragma once

#include <JuceHeader.h>
#include "PhaseVocoder.h"

#include <array>
#include <vector>
#include <cmath>
#include <cstdint>

class StreamingPhaseVocoder
{
public:
    static constexpr int fftSize = PhaseVocoder::fftSize;
    static constexpr int hopSize = PhaseVocoder::hopSize;

    static constexpr int outputBufferSize = fftSize * 8;

    void prepare(int numChannels, double sampleRate)
    {
        const int safeChannels =
            juce::jlimit(1, 2, numChannels);

        channels.clear();
        channels.resize(static_cast<size_t>(safeChannels));

        smoothingCoefficient = static_cast<float>(
            std::exp(-1.0 / (sampleRate * 0.03)));

        reset();
    }

    void reset()
    {
        inputWritePosition = 0;
        samplesReceived = 0;

        outputReadPosition = 0.0;
        lastClearedPosition = -1;

        currentStretch = targetStretch.load(
            std::memory_order_relaxed);

        previousFramePosition = 0;

        for (auto& channel : channels)
        {
            channel.inputRing.fill(0.0f);
            channel.inputFrame.fill(0.0f);
            channel.outputFrame.fill(0.0f);

            channel.outputRing.fill(0.0f);
            channel.normalizationRing.fill(0.0f);

            channel.vocoder.reset();
        }
    }

    void setTimeStretch(float ratio)
    {
        targetStretch.store(
            juce::jlimit(0.5f, 2.0f, ratio),
            std::memory_order_relaxed);
    }

    void processBlock(juce::AudioBuffer<float>& buffer)
    {
        const int numSamples = buffer.getNumSamples();

        const int activeChannels = juce::jmin(
            buffer.getNumChannels(),
            static_cast<int>(channels.size()));

        if (activeChannels == 0)
            return;

        std::array<float*, 2> pointers {};

        for (int ch = 0; ch < activeChannels; ++ch)
            pointers[ch] = buffer.getWritePointer(ch);

        for (int sample = 0; sample < numSamples; ++sample)
        {
            const float target =
                targetStretch.load(std::memory_order_relaxed);

            currentStretch =
                target + smoothingCoefficient
                * (currentStretch - target);

            // Сглаживание во float само до цели не доходит: доводим.
            if (std::abs(currentStretch - target) < 1.0e-4f)
                currentStretch = target;

            // При ratio = 1 убираем дробную часть позиции чтения.
            if (currentStretch == 1.0f)
                outputReadPosition = std::round(outputReadPosition);

            // 1. Write input sample into the input ring.

            for (int ch = 0; ch < activeChannels; ++ch)
            {
                channels[ch].inputRing[inputWritePosition] =
                    pointers[ch][sample];
            }

            inputWritePosition =
                (inputWritePosition + 1) % fftSize;

            ++samplesReceived;

            // 2. Generate a new analysis/synthesis frame.
            //
            // The first frame is generated only after
            // fftSize input samples have arrived.

            if (samplesReceived >= fftSize
                && (samplesReceived - fftSize) % hopSize == 0)
            {
                // Целая позиция кадра + смещение, делающее задержку постоянной.
                const int64_t framePosition = std::llround(
                    outputReadPosition + fftSize * (currentStretch - 0.5));

                const float synthesisHop = static_cast<float>(
                    framePosition - previousFramePosition);
                previousFramePosition = framePosition;

                for (int ch = 0; ch < activeChannels; ++ch)
                    processFrame(channels[ch], framePosition, synthesisHop);
            }

            // 3. Read the stretched output at the appropriate
            // playback speed.

            if (samplesReceived >= fftSize)
            {
                for (int ch = 0; ch < activeChannels; ++ch)
                {
                    pointers[ch][sample] =
                        readOutput(channels[ch], outputReadPosition);
                }

                outputReadPosition += currentStretch;

                clearConsumedSamples();
            }
            else
            {
                for (int ch = 0; ch < activeChannels; ++ch)
                    pointers[ch][sample] = 0.0f;
            }
        }
    }

private:
    struct ChannelState
    {
        PhaseVocoder vocoder;

        std::array<float, fftSize> inputRing {};
        std::array<float, fftSize> inputFrame {};
        std::array<float, fftSize> outputFrame {};

        std::array<float, outputBufferSize> outputRing {};
        std::array<float, outputBufferSize> normalizationRing {};
    };

    std::vector<ChannelState> channels;

    std::atomic<float> targetStretch { 1.0f };

    float currentStretch = 1.0f;
    float smoothingCoefficient = 0.0f;

    int inputWritePosition = 0;
    int64_t samplesReceived = 0;

    double outputReadPosition = 0.0;
    int64_t lastClearedPosition = -1;
    int64_t previousFramePosition = 0;

    static int wrapIndex(int64_t position)
    {
        const int64_t size = outputBufferSize;

        int64_t result = position % size;

        if (result < 0)
            result += size;

        return static_cast<int>(result);
    }

    static float windowValue(int index)
    {
        return 0.5f - 0.5f * std::cos(
            juce::MathConstants<float>::twoPi
            * static_cast<float>(index)
            / static_cast<float>(fftSize));
    }

    void processFrame(ChannelState& channel,
                      int64_t framePosition,
                      float synthesisHop)
    {
        for (int i = 0; i < fftSize; ++i)
            channel.inputFrame[i] =
                channel.inputRing[(inputWritePosition + i) % fftSize];

        channel.vocoder.processFrame(
            channel.inputFrame.data(),
            channel.outputFrame.data(),
            synthesisHop,
            currentStretch == 1.0f);

        // Place the synthesis frame at the current output
        // timeline position.
        //
        // Fractional frame positions are distributed between
        // neighbouring samples to avoid hop-size rounding jitter.

        for (int i = 0; i < fftSize; ++i)
        {
            const int index = wrapIndex(framePosition + i);
            const float window = windowValue(i);

            channel.outputRing[index] += channel.outputFrame[i];
            channel.normalizationRing[index] += window * window;
        }
    }

    float readOutput(
        const ChannelState& channel,
        double position) const
    {
        const int64_t basePosition =
            static_cast<int64_t>(std::floor(position));

        const float fraction =
            static_cast<float>(position - basePosition);

        const int index0 = wrapIndex(basePosition);
        const int index1 = wrapIndex(basePosition + 1);

        // Кубическая (Hermite) интерполяция вместо линейной.
        auto at = [&](int64_t p)
        {
            const int i = wrapIndex(p);
            const float n = channel.normalizationRing[i];
            return n > 1.0e-3f ? channel.outputRing[i] / n : 0.0f;
        };

        juce::ignoreUnused(index0, index1);
        const float ym = at(basePosition - 1), y0 = at(basePosition);
        const float y1 = at(basePosition + 1), y2 = at(basePosition + 2);

        const float c1 = 0.5f * (y1 - ym);
        const float c2 = ym - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
        const float c3 = 0.5f * (y2 - ym) + 1.5f * (y0 - y1);

        return ((c3 * fraction + c2) * fraction + c1) * fraction + y0;
    }

    void clearConsumedSamples()
    {
        // Keep two samples behind the read head for interpolation.

        const int64_t safePosition =
            static_cast<int64_t>(
                std::floor(outputReadPosition)) - 2;

        while (lastClearedPosition < safePosition)
        {
            ++lastClearedPosition;

            const int index =
                wrapIndex(lastClearedPosition);

            for (auto& channel : channels)
            {
                channel.outputRing[index] = 0.0f;
                channel.normalizationRing[index] = 0.0f;
            }
        }
    }
};
