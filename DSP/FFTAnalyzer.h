/* FFTAnalyzer.h */

#pragma once

#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <vector>
#include <cmath>

class FFTAnalyzer
{
public:
    static constexpr int fftOrder = 11;
    static constexpr int fftSize = 1 << fftOrder;
    static constexpr int hopSize = 512;
    static constexpr int numBins = fftSize / 2 + 1;
	static constexpr int lpcOrder = 16;
	
    // Максимальное количество кепстральных коэффициентов,
    // сохраняемых при liftering.
    static constexpr int lifterCutoff = 30;

    FFTAnalyzer()
        : fft(fftOrder),
          fifo(fftSize, 0.0f),
          fftData(fftSize * 2, 0.0f),
          cepstrumData(fftSize * 2, 0.0f)
    {
        for (auto& value : magnitudes)
            value.store(0.0f);

        for (auto& value : envelope)
            value.store(0.0f);
		for (auto& value : lpcEnvelope)
			value.store(0.0f);
    }

    void process(const float* samples, int numSamples)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            fifo[writePosition] = samples[i];

            writePosition = (writePosition + 1) % fftSize;

            if (samplesCollected < fftSize)
                ++samplesCollected;

            ++samplesSinceLastFFT;

            if (samplesCollected == fftSize
                && samplesSinceLastFFT >= hopSize)
            {
                samplesSinceLastFFT = 0;
                performFFT();
            }
        }
    }

    float getMagnitude(int bin) const
    {
        if (bin < 0 || bin >= numBins)
            return 0.0f;

        return magnitudes[bin].load(
            std::memory_order_relaxed);
    }

    float getEnvelope(int bin) const
    {
        if (bin < 0 || bin >= numBins)
            return 0.0f;

        return envelope[bin].load(
            std::memory_order_relaxed);
    }
	
	float getLpcEnvelope(int bin) const
	{
		if (bin < 0 || bin >= numBins)
			return 0.0f;

		return lpcEnvelope[bin].load(
			std::memory_order_relaxed);
	}

	// Огибающая в дробном бине.
	float getEnvelopeAt(float bin) const
	{
		const float limited = juce::jlimit(
			0.0f, static_cast<float>(numBins - 1), bin);
		const int index0 = static_cast<int>(limited);
		const int index1 = juce::jmin(index0 + 1, numBins - 1);
		const float value0 = getEnvelope(index0);

		return value0
			+ (getEnvelope(index1) - value0) * (limited - index0);
	}

private:
    juce::dsp::FFT fft;

    std::vector<float> fifo;
    std::vector<float> fftData;
    std::vector<float> cepstrumData;

    std::array<std::atomic<float>, numBins> magnitudes;
    std::array<std::atomic<float>, numBins> envelope;
	std::array<std::atomic<float>, numBins> lpcEnvelope;
	std::array<float, fftSize> lpcFrame {};
	
    int writePosition = 0;
    int samplesCollected = 0;
    int samplesSinceLastFFT = 0;

	void performFFT()
	{
		// 1. Подготавливаем окно и временной сигнал.

		for (int i = 0; i < fftSize; ++i)
		{
			const int index = (writePosition + i) % fftSize;

			const float window =
				0.5f - 0.5f * std::cos(
					juce::MathConstants<float>::twoPi
					* static_cast<float>(i)
					/ static_cast<float>(fftSize - 1));

			lpcFrame[i] = fifo[index] * window;
			fftData[i] = lpcFrame[i];
		}

		for (int i = fftSize; i < fftSize * 2; ++i)
			fftData[i] = 0.0f;

		// 2. Прямое FFT.

		fft.performRealOnlyForwardTransform(
			fftData.data(), true);

		constexpr float normalization =
			2.0f / static_cast<float>(fftSize);

		// 3. Извлекаем амплитуды.
		// DC хранится отдельно.

		const float edgeNormalization =
			1.0f / static_cast<float>(fftSize);

		const float dcMagnitude =
			std::abs(fftData[0]) * edgeNormalization;

		magnitudes[0].store(
			dcMagnitude, std::memory_order_relaxed);

		// Обычные комплексные бины.

		for (int i = 1; i < fftSize / 2; ++i)
		{
			const float real = fftData[2 * i];
			const float imag = fftData[2 * i + 1];

			const float magnitude =
				std::sqrt(real * real + imag * imag)
				* normalization;

			magnitudes[i].store(
				magnitude, std::memory_order_relaxed);
		}

		// Nyquist хранится отдельно.

		const float nyquistMagnitude =
			std::abs(fftData[fftSize]) * normalization;

		magnitudes[fftSize / 2].store(
			nyquistMagnitude, std::memory_order_relaxed);

		// 4. Упаковываем логарифмический спектр
		// для обратного real FFT.

		std::fill(
			cepstrumData.begin(),
			cepstrumData.end(),
			0.0f);

		cepstrumData[0] = std::log(
			dcMagnitude + 1.0e-9f);

		for (int i = 1; i < fftSize / 2; ++i)
		{
			const float magnitude =
				magnitudes[i].load(std::memory_order_relaxed);

			cepstrumData[2 * i] =
				std::log(magnitude + 1.0e-9f);
		}

		cepstrumData[fftSize] = std::log(
			nyquistMagnitude + 1.0e-9f);

		// 5. Обратное FFT: получаем кепстр.

		fft.performRealOnlyInverseTransform(
			cepstrumData.data());

		// 6. Liftering.

		for (int i = 0; i < fftSize; ++i)
		{
			if (i > lifterCutoff
				&& i < fftSize - lifterCutoff)
			{
				cepstrumData[i] = 0.0f;
			}
		}

		// 7. Возвращаемся в частотную область.

		fft.performRealOnlyForwardTransform(
			cepstrumData.data(), true);

		// 8. Экспоненцируем логарифмическую огибающую.

		envelope[0].store(
			std::exp(juce::jlimit(-20.0f, 5.0f, cepstrumData[0])),
			std::memory_order_relaxed);

		for (int i = 1; i < fftSize / 2; ++i)
		{
			const float logEnvelope = cepstrumData[2 * i];

			envelope[i].store(
				std::exp(juce::jlimit(-20.0f, 5.0f, logEnvelope)),
				std::memory_order_relaxed);
		}

		envelope[fftSize / 2].store(
			std::exp(juce::jlimit(-20.0f, 5.0f, cepstrumData[fftSize])),
			std::memory_order_relaxed);

		// 9. LPC-анализ.

		calculateLpcEnvelope();
	}
	
    void calculateLpcEnvelope()
    {
        std::array<float, lpcOrder + 1> autocorrelation {};
        std::array<float, lpcOrder + 1> coefficients {};
        std::array<float, lpcOrder + 1> nextCoefficients {};

        // 1. Вычисляем автокорреляцию.

        for (int lag = 0; lag <= lpcOrder; ++lag)
        {
            float sum = 0.0f;

            for (int i = 0; i < fftSize - lag; ++i)
            {
                sum += lpcFrame[i] * lpcFrame[i + lag];
            }

            autocorrelation[lag] = sum;
        }

        if (autocorrelation[0] < 1.0e-12f)
        {
            for (auto& value : lpcEnvelope)
                value.store(0.0f, std::memory_order_relaxed);

            return;
        }

        // 2. Алгоритм Levinson-Durbin.

        coefficients[0] = 1.0f;

        float predictionError = autocorrelation[0];

        for (int i = 1; i <= lpcOrder; ++i)
        {
            float sum = autocorrelation[i];

            for (int j = 1; j < i; ++j)
                sum += coefficients[j] * autocorrelation[i - j];

            float reflection = -sum / predictionError;

            reflection = juce::jlimit(
                -0.98f, 0.98f, reflection);

            nextCoefficients = coefficients;
            nextCoefficients[i] = reflection;

            for (int j = 1; j < i; ++j)
            {
                nextCoefficients[j] =
                    coefficients[j]
                    + reflection * coefficients[i - j];
            }

            coefficients = nextCoefficients;

            predictionError *= 1.0f - reflection * reflection;

            if (predictionError < 1.0e-12f)
                break;
        }

        // 3. Вычисляем частотную характеристику
        // LPC-модели.

        const float gain = std::sqrt(
            juce::jmax(predictionError, 1.0e-12f));

        for (int bin = 0; bin < numBins; ++bin)
        {
            const float omega =
                juce::MathConstants<float>::twoPi
                * static_cast<float>(bin)
                / static_cast<float>(fftSize);

            float real = 1.0f;
            float imag = 0.0f;

            for (int k = 1; k <= lpcOrder; ++k)
            {
                real += coefficients[k] * std::cos(omega * k);
                imag -= coefficients[k] * std::sin(omega * k);
            }

            const float denominator = std::sqrt(
                real * real + imag * imag);

            const float magnitude =
                gain / juce::jmax(denominator, 1.0e-6f);

            lpcEnvelope[bin].store(
                magnitude,
                std::memory_order_relaxed);
        }
    }
};
