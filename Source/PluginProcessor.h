/* PluginProcessor.h */

#pragma once

#include <JuceHeader.h>
#include "../DSP/FFTAnalyzer.h"
#include "../DSP/FormantShifter.h"
#include "../DSP/PitchShifter.h"

class VoxShiftAudioProcessor : public juce::AudioProcessor
{
public:
    VoxShiftAudioProcessor();
    ~VoxShiftAudioProcessor() override = default;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    void processBlock(
        juce::AudioBuffer<float>& buffer,
        juce::MidiBuffer& midiMessages) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    void processBlockBypassed(
        juce::AudioBuffer<float>& buffer,
        juce::MidiBuffer& midiMessages) override;

    // Все параметры, которые видит DAW.
    juce::AudioProcessorValueTreeState parameters;

	float getInputLevel() const
	{
		return inputPeak.load(std::memory_order_relaxed);
	}
	
	float getSpectrumMagnitude(int bin) const
	{
		return fftAnalyzer.getMagnitude(bin);
	}
	
	float getSpectrumEnvelope(int bin) const
	{
		return fftAnalyzer.getEnvelope(bin);
	}
	
	float getLpcEnvelope(int bin) const
	{
		return fftAnalyzer.getLpcEnvelope(bin);
	}

	// Ожидаемая огибающая на выходе (для графика).
	float getShiftedEnvelope(int bin) const;

	// Во сколько раз все точки сейчас уехали от исходных частот.
	float getFormantRatio() const
	{
		return std::pow(2.0f, getTotalFormantShift() / 12.0f);
	}

	// Где на графике сейчас находится центр зоны.
	float getZoneFrequency(int zone) const;

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VoxShiftAudioProcessor)

    static juce::AudioProcessorValueTreeState::ParameterLayout
        createParameterLayout();

    void updateShifters(bool bypassed);

    FormantWarp::Zones getZones() const;
    float getTotalFormantShift() const;

    std::array<std::atomic<float>*, FormantWarp::numZones> centerValues {};
    std::array<std::atomic<float>*, FormantWarp::numZones> shiftValues {};
    std::array<std::atomic<float>*, FormantWarp::numZones> gainValues {};

    std::atomic<float>* pitchValue = nullptr;
    std::atomic<float>* formantValue = nullptr;
    std::atomic<float>* preserveValue = nullptr;

    std::atomic<float> inputPeak { 0.0f };

    FFTAnalyzer fftAnalyzer;
    FormantShifter formantShifter;
	PitchShifter pitchShifter;
};
