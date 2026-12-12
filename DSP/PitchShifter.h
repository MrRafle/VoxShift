/* PitchShifter.h */

#pragma once

#include <JuceHeader.h>
#include "StreamingPhaseVocoder.h"

#include <atomic>
#include <cmath>

class PitchShifter
{
public:
    // Постоянная задержка для любого сдвига в пределах +-12 полутонов
    // (запас под худший случай, ratio = 0.5).
    static constexpr int latencySamples =
        PhaseVocoder::fftSize * 3 / 2 - 1;

    PitchShifter() = default;

    void prepare(int numChannels, double sampleRate)
    {
        vocoder.setTimeStretch(getTargetRatio());
        vocoder.prepare(numChannels, sampleRate);
    }

    void reset()
    {
        vocoder.reset();
    }

    void setShiftSemitones(float semitones)
    {
        shiftSemitones.store(
            juce::jlimit(-12.0f, 12.0f, semitones),
            std::memory_order_relaxed);

        vocoder.setTimeStretch(getTargetRatio());
    }

    float getShiftSemitones() const
    {
        return shiftSemitones.load(
            std::memory_order_relaxed);
    }

    void processBlock(juce::AudioBuffer<float>& buffer)
    {
        vocoder.processBlock(buffer);
    }

private:
    StreamingPhaseVocoder vocoder;

    std::atomic<float> shiftSemitones { 0.0f };

    float getTargetRatio() const
    {
        return std::pow(
            2.0f,
            shiftSemitones.load(
                std::memory_order_relaxed) / 12.0f);
    }
};
