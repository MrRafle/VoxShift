/* PhaseVocoder.h */

#pragma once

#include <JuceHeader.h>
#include <array>
#include <cmath>
#include <algorithm>

class PhaseVocoder
{
public:
    static constexpr int fftOrder = 11;
    static constexpr int fftSize = 1 << fftOrder;
    static constexpr int hopSize = 256;
    static constexpr int numBins = fftSize / 2 + 1;

    PhaseVocoder()
        : fft(fftOrder)
    {
        for (int i = 0; i < fftSize; ++i)
        {
            window[i] = 0.5f - 0.5f * std::cos(
                juce::MathConstants<float>::twoPi
                * static_cast<float>(i)
                / static_cast<float>(fftSize));
        }

        reset();
    }

    void reset()
    {
        previousPhase.fill(0.0f);
        synthesisPhase.fill(0.0f);
        inputMagnitude.fill(0.0f);
        inputPhase.fill(0.0f);
        trueAngularFrequency.fill(0.0f);
        peakForBin.fill(0);
        peakIndices.fill(0);

        firstFrame = true;
    }

    // synthesisHop = hopSize: original duration
    // synthesisHop > hopSize: time stretching
    // synthesisHop < hopSize: time compression
    void processFrame(
        const float* input,
        float* output,
        float synthesisHop,
        bool unityPitch = false)
    {
        if (input == nullptr || output == nullptr)
            return;

        synthesisHop = juce::jlimit(
            1.0f, 2048.0f, synthesisHop);

        // 1. Prepare FFT input.
        for (int i = 0; i < fftSize; ++i)
            fftData[i] = input[i] * window[i];

        for (int i = fftSize; i < fftSize * 2; ++i)
            fftData[i] = 0.0f;

        // 2. Forward FFT.
        fft.performRealOnlyForwardTransform(
            fftData.data(), true);

        // JUCE packed real spectrum:
        // [0] = DC
        // [1] = Nyquist
        // [2*k] = real part of bin k
        // [2*k+1] = imaginary part of bin k

        const float dc = fftData[0];
        const float nyquist = fftData[1];

        constexpr int lastBin = fftSize / 2 - 1;

        float maximumMagnitude = 0.0f;

        // 3. Analyse magnitudes and phases.
        for (int bin = 1; bin <= lastBin; ++bin)
        {
            const float real = fftData[2 * bin];
            const float imag = fftData[2 * bin + 1];

            const float magnitude =
                std::sqrt(real * real + imag * imag);

            const float phase = std::atan2(imag, real);

            inputMagnitude[bin] = magnitude;
            inputPhase[bin] = phase;

            maximumMagnitude =
                juce::jmax(maximumMagnitude, magnitude);

            const float nominalFrequency =
                juce::MathConstants<float>::twoPi
                * static_cast<float>(bin)
                / static_cast<float>(fftSize);

            if (firstFrame)
            {
                previousPhase[bin] = phase;
                synthesisPhase[bin] = phase;
                trueAngularFrequency[bin] = nominalFrequency;
            }
            else
            {
                const float expectedAdvance =
                    nominalFrequency
                    * static_cast<float>(hopSize);

                float phaseDifference =
                    phase
                    - previousPhase[bin]
                    - expectedAdvance;

                phaseDifference = wrapPhase(phaseDifference);

                const float frequencyDeviation =
                    phaseDifference
                    / static_cast<float>(hopSize);

                trueAngularFrequency[bin] =
                    nominalFrequency + frequencyDeviation;

                synthesisPhase[bin] = wrapPhase(synthesisPhase[bin]
                    + trueAngularFrequency[bin] * synthesisHop);

                previousPhase[bin] = phase;
            }
        }

        // Без сдвига постепенно возвращаем фазы синтеза к входным,
        // иначе накопленное смещение останется навсегда.
        if (unityPitch)
        {
            for (int bin = 1; bin <= lastBin; ++bin)
                synthesisPhase[bin] = wrapPhase(
                    inputPhase[bin]
                    + 0.8f * wrapPhase(
                        synthesisPhase[bin] - inputPhase[bin]));
        }

        // 4. Detect spectral peaks.
        //
        // A peak is a local magnitude maximum.
        // Very quiet bins are ignored.

        int peakCount = 0;

        const float peakThreshold =
            maximumMagnitude * 1.0e-4f;

        for (int bin = 1; bin < lastBin; ++bin)
        {
            const float magnitude = inputMagnitude[bin];

            const bool isPeak =
                magnitude >= inputMagnitude[bin - 1]
                && magnitude > inputMagnitude[bin + 1]
                && magnitude > peakThreshold;

            if (isPeak)
            {
                peakIndices[peakCount] = bin;
                ++peakCount;
            }
        }

        // Fallback: at least one peak must exist.
        if (peakCount == 0)
        {
            int strongestBin = 1;

            for (int bin = 2; bin <= lastBin; ++bin)
            {
                if (inputMagnitude[bin]
                    > inputMagnitude[strongestBin])
                {
                    strongestBin = bin;
                }
            }

            peakIndices[0] = strongestBin;
            peakCount = 1;
        }

        // 5. Assign every bin to its nearest peak.
        //
        // Peak indices are already sorted by frequency,
        // so we can do this with a single forward scan.

        int currentPeak = 0;

        for (int bin = 1; bin <= lastBin; ++bin)
        {
            while (currentPeak + 1 < peakCount)
            {
                const int current =
                    peakIndices[currentPeak];

                const int next =
                    peakIndices[currentPeak + 1];

                const int currentDistance =
                    std::abs(bin - current);

                const int nextDistance =
                    std::abs(bin - next);

                if (nextDistance < currentDistance)
                    ++currentPeak;
                else
                    break;
            }

            peakForBin[bin] =
                peakIndices[currentPeak];
        }

        // 6. Identity Phase Locking.
        //
        // Each bin preserves its input phase difference
        // relative to the nearest spectral peak.

        for (int bin = 1; bin <= lastBin; ++bin)
        {
            const int peak = peakForBin[bin];

            const float relativePhase =
                wrapPhase(
                    inputPhase[bin] - inputPhase[peak]);

            const float lockedPhase =
                synthesisPhase[peak] + relativePhase;

            const float magnitude =
                inputMagnitude[bin];

            synthesisPhase[bin] = wrapPhase(lockedPhase);

            fftData[2 * bin] =
                magnitude * std::cos(lockedPhase);

            fftData[2 * bin + 1] =
                magnitude * std::sin(lockedPhase);
        }

        firstFrame = false;

        // Preserve DC and Nyquist.
        fftData[0] = dc;
        fftData[1] = nyquist;

        // 7. Inverse FFT.
        fft.performRealOnlyInverseTransform(
            fftData.data());

        // 8. Apply synthesis window.
        // Overlap-add and normalization are handled
        // by the streaming processor.

        for (int i = 0; i < fftSize; ++i)
            output[i] = fftData[i] * window[i];
    }

private:
    juce::dsp::FFT fft;

    std::array<float, fftSize> window {};
    std::array<float, fftSize * 2> fftData {};

    std::array<float, numBins> previousPhase {};
    std::array<float, numBins> synthesisPhase {};

    std::array<float, numBins> inputMagnitude {};
    std::array<float, numBins> inputPhase {};
    std::array<float, numBins> trueAngularFrequency {};

    std::array<int, numBins> peakForBin {};
    std::array<int, numBins> peakIndices {};

    bool firstFrame = true;

    static float wrapPhase(float phase)
    {
        return phase
            - juce::MathConstants<float>::twoPi
            * std::round(
                phase
                / juce::MathConstants<float>::twoPi);
    }
};
