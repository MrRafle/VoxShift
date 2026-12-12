/* FormantShifter.h */

#pragma once

#include <JuceHeader.h>
#include "FormantWarp.h"
#include <array>
#include <vector>
#include <atomic>
#include <cmath>
#include <algorithm>

class FormantShifter
{
public:
    static constexpr int fftOrder = 11;
    static constexpr int fftSize = 1 << fftOrder;
    static constexpr int hopSize = 512;
    static constexpr int numBins = fftSize / 2 + 1;
    static constexpr int outputBufferSize = fftSize * 2;
    static constexpr int lifterCutoff = 50;
    static constexpr int envelopeIterations = 4;
    static constexpr float maxGainDb = 24.0f;

    FormantShifter()
        : fft(fftOrder)
    {
        for (int i = 0; i < fftSize; ++i)
        {
            window[i] = 0.5f - 0.5f * std::cos(
                juce::MathConstants<float>::twoPi
                * static_cast<float>(i)
                / static_cast<float>(fftSize));
        }

        // Hann, 75% overlap.
        overlapNormalization = 1.0f / 1.5f;
    }

    void prepare(int numChannels, double sampleRate)
    {
        currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
        channels.resize(juce::jlimit(1, 2, numChannels));

        constexpr double smoothingTime = 0.03;

        if (sampleRate > 0.0)
        {
            smoothingCoefficient = static_cast<float>(
                std::exp(
                    -static_cast<double>(hopSize)
                    / (sampleRate * smoothingTime)));
        }
        else
        {
            smoothingCoefficient = 0.0f;
        }

        current = loadTargets();

        reset();
    }

    void reset()
    {
        inputWritePosition = 0;
        outputReadPosition = 0;
        samplesSinceLastFrame = 0;

        for (auto& channel : channels)
        {
            channel.inputRing.fill(0.0f);
            channel.outputRing.fill(0.0f);
        }

        fftData.fill(0.0f);
        cepstrumData.fill(0.0f);
        logSpectrum.fill(0.0f);
        logEnvelope.fill(0.0f);
    }

    // Общий сдвиг формант относительно ИСХОДНОГО голоса.
    void setShiftSemitones(float semitones)
    {
        shiftSemitones.store(
            juce::jlimit(-24.0f, 24.0f, semitones),
            std::memory_order_relaxed);
    }

    // Насколько питч-шифтер перед нами уже сдвинул спектр.
    void setPitchSemitones(float semitones)
    {
        pitchSemitones.store(
            juce::jlimit(-12.0f, 12.0f, semitones),
            std::memory_order_relaxed);
    }

    void setZone(int zone, float center, float semitones, float gainDb)
    {
        zoneCenter[zone].store(
            juce::jlimit(FormantWarp::minCenter[zone],
                         FormantWarp::maxCenter[zone], center),
            std::memory_order_relaxed);
        zoneSemitones[zone].store(
            juce::jlimit(-FormantWarp::maxZoneShift,
                         FormantWarp::maxZoneShift, semitones),
            std::memory_order_relaxed);
        zoneGain[zone].store(
            juce::jlimit(-FormantWarp::maxZoneGain,
                         FormantWarp::maxZoneGain, gainDb),
            std::memory_order_relaxed);
    }

    void processBlock(juce::AudioBuffer<float>& buffer)
    {
        const int numSamples = buffer.getNumSamples();

        const int activeChannels = juce::jmin(
            2,
            juce::jmin(
                buffer.getNumChannels(),
                static_cast<int>(channels.size())));

        if (activeChannels == 0)
            return;

        std::array<float*, 2> channelPointers {};

        for (int channel = 0; channel < activeChannels; ++channel)
            channelPointers[channel] = buffer.getWritePointer(channel);

        for (int sample = 0; sample < numSamples; ++sample)
        {
            // 1. Записываем входные отсчёты.

            for (int channel = 0; channel < activeChannels; ++channel)
            {
                channels[channel].inputRing[inputWritePosition] =
                    channelPointers[channel][sample];
            }

            inputWritePosition =
                (inputWritePosition + 1) % fftSize;

            ++samplesSinceLastFrame;

            // 2. Обрабатываем новый FFT-фрейм.

            if (samplesSinceLastFrame >= hopSize)
            {
                samplesSinceLastFrame = 0;
                smoothParameters(); // один раз на кадр, общий для каналов

                for (int channel = 0; channel < activeChannels; ++channel)
                    processFrame(channels[channel]);
            }

            // 3. Считываем выходной сигнал.

            for (int channel = 0; channel < activeChannels; ++channel)
            {
                auto& outputRing = channels[channel].outputRing;

                channelPointers[channel][sample] =
                    outputRing[outputReadPosition];

                outputRing[outputReadPosition] = 0.0f;
            }

            outputReadPosition =
                (outputReadPosition + 1) % outputBufferSize;
        }
    }

private:

    struct ChannelState
    {
        std::array<float, fftSize> inputRing {};
        std::array<float, outputBufferSize> outputRing {};
    };

    juce::dsp::FFT fft;

    std::vector<ChannelState> channels;

    std::array<float, fftSize> window {};
    std::array<float, fftSize * 2> fftData {};
    std::array<float, fftSize * 2> cepstrumData {};

    std::array<float, numBins> logSpectrum {};
    std::array<float, numBins> logEnvelope {};

    struct Settings
    {
        float total = 0.0f;
        float pitch = 0.0f;
        FormantWarp::Zones zones {};
    };

    std::atomic<float> shiftSemitones { 0.0f };
    std::atomic<float> pitchSemitones { 0.0f };
    std::array<std::atomic<float>, FormantWarp::numZones> zoneCenter {
        FormantWarp::defaultCenter[0],
        FormantWarp::defaultCenter[1],
        FormantWarp::defaultCenter[2] };
    std::array<std::atomic<float>, FormantWarp::numZones> zoneSemitones {};
    std::array<std::atomic<float>, FormantWarp::numZones> zoneGain {};

    Settings current;
    double currentSampleRate = 44100.0;
    float smoothingCoefficient = 0.0f;

    int inputWritePosition = 0;
    int outputReadPosition = 0;
    int samplesSinceLastFrame = 0;

    float overlapNormalization = 1.0f;

    Settings loadTargets() const
    {
        Settings target;
        target.total = shiftSemitones.load(std::memory_order_relaxed);
        target.pitch = pitchSemitones.load(std::memory_order_relaxed);

        for (int zone = 0; zone < FormantWarp::numZones; ++zone)
        {
            target.zones.center[zone] =
                zoneCenter[zone].load(std::memory_order_relaxed);
            target.zones.shift[zone] =
                zoneSemitones[zone].load(std::memory_order_relaxed);
            target.zones.gain[zone] =
                zoneGain[zone].load(std::memory_order_relaxed);
        }

        return target;
    }

    void smoothParameters()
    {
        const Settings target = loadTargets();

        auto smooth = [this](float& value, float goal)
        {
            value = goal + smoothingCoefficient * (value - goal);

            if (std::abs(value - goal) < 1.0e-3f)
                value = goal;
        };

        smooth(current.total, target.total);
        smooth(current.pitch, target.pitch);

        for (int zone = 0; zone < FormantWarp::numZones; ++zone)
        {
            smooth(current.zones.center[zone], target.zones.center[zone]);
            smooth(current.zones.shift[zone], target.zones.shift[zone]);
            smooth(current.zones.gain[zone], target.zones.gain[zone]);
        }
    }

    // Нечего менять, если форманты и так там, где нужно.
    bool isNeutral() const
    {
        if (std::abs(current.total - current.pitch) >= 1.0e-3f)
            return false;

        for (int zone = 0; zone < FormantWarp::numZones; ++zone)
            if (std::abs(current.zones.shift[zone]) >= 1.0e-3f
                || std::abs(current.zones.gain[zone]) >= 1.0e-3f)
                return false;

        return true;
    }

    // --------------------------------------------------
    // Обработка одного FFT-фрейма
    // --------------------------------------------------

    void processFrame(ChannelState& channel)
    {
        for (int i = 0; i < fftSize; ++i)
        {
            const int index = (inputWritePosition + i) % fftSize;
            fftData[i] = channel.inputRing[index] * window[i];
        }

        for (int i = fftSize; i < fftSize * 2; ++i)
            fftData[i] = 0.0f;

        fft.performRealOnlyForwardTransform(fftData.data(), true);

        if (! isNeutral())
        {
            estimateEnvelope();
            applySpectralCorrection();
        }

        fft.performRealOnlyInverseTransform(fftData.data());

        for (int i = 0; i < fftSize; ++i)
        {
            const int outputIndex =
                (outputReadPosition + i) % outputBufferSize;

            channel.outputRing[outputIndex] +=
                fftData[i] * window[i] * overlapNormalization;
        }
    }

    // Кепстральная огибающая с уточнением (true envelope):
    // несколько проходов подтягивают её к вершинам гармоник.
    void estimateEnvelope()
    {
        for (int bin = 0; bin < numBins; ++bin)
        {
            const float real = fftData[2 * bin];
            const float imag = fftData[2 * bin + 1];

            logSpectrum[bin] =
                std::log(std::sqrt(real * real + imag * imag) + 1.0e-9f);
        }

        std::array<float, numBins> target = logSpectrum;

        for (int iteration = 0; iteration <= envelopeIterations; ++iteration)
        {
            cepstrumData.fill(0.0f);

            for (int bin = 0; bin < numBins; ++bin)
                cepstrumData[2 * bin] = target[bin];

            fft.performRealOnlyInverseTransform(cepstrumData.data());

            for (int i = lifterCutoff + 1; i < fftSize - lifterCutoff; ++i)
                cepstrumData[i] = 0.0f;

            fft.performRealOnlyForwardTransform(cepstrumData.data(), true);

            for (int bin = 0; bin < numBins; ++bin)
            {
                logEnvelope[bin] = cepstrumData[2 * bin];
                target[bin] = juce::jmax(logSpectrum[bin], logEnvelope[bin]);
            }
        }
    }

    void applySpectralCorrection()
    {
        const float ratio = std::pow(2.0f, current.total / 12.0f);
        const float pitchRatio = std::pow(2.0f, current.pitch / 12.0f);
        const float binWidth =
            static_cast<float>(currentSampleRate) / fftSize;
        const float maxLogGain = maxGainDb * 0.1151293f; // дБ -> ln

        for (int bin = 0; bin < numBins; ++bin)
        {
            const float frequency = bin * binWidth;

            const float source = pitchRatio
                * FormantWarp::sourceFrequency(
                    frequency / ratio, current.zones);

            const float sourceBin = juce::jlimit(
                0.0f, static_cast<float>(numBins - 1), source / binWidth);

            const int index0 = static_cast<int>(sourceBin);
            const int index1 = juce::jmin(index0 + 1, numBins - 1);

            const float sourceLog = logEnvelope[index0]
                + (logEnvelope[index1] - logEnvelope[index0])
                * (sourceBin - index0);

            const float zoneGainLog = 0.1151293f
                * FormantWarp::gainDb(frequency / ratio, current.zones);

            const float gain = std::exp(juce::jlimit(
                -maxLogGain, maxLogGain, sourceLog - logEnvelope[bin])
                + zoneGainLog);

            fftData[2 * bin] *= gain;
            fftData[2 * bin + 1] *= gain;
        }
    }
};
