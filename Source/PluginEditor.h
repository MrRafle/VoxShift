/* PluginEditor.h */

#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"

class VoxShiftAudioProcessorEditor
    : public juce::AudioProcessorEditor,
      private juce::Timer
{
public:
    explicit VoxShiftAudioProcessorEditor(VoxShiftAudioProcessor&);
    ~VoxShiftAudioProcessorEditor() override = default;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void updateZoneTexts();

    float shownRatio = 0.0f; // 0 = ещё не показывали

    VoxShiftAudioProcessor& audioProcessor;

    float displayedLevel = 0.0f;

    // Formant Shift controls
    juce::Slider formantShiftSlider;
    juce::Label formantShiftLabel;
	
	juce::Slider pitchShiftSlider;
	juce::Label pitchShiftLabel;

    // 3 зоны x (центр, сдвиг, усиление).
    static constexpr int numKnobs = FormantWarp::numZones * 3;

    std::array<juce::Slider, numKnobs> zoneKnobs;
    std::array<juce::Label, FormantWarp::numZones> zoneLabels;
    std::array<juce::Label, 3> rowLabels;

    juce::ToggleButton preserveButton { "Preserve formants" };

    // Связь с параметрами. Объявлены после контролов,
    // чтобы уничтожаться раньше них.
    using SliderAttachment =
        juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment =
        juce::AudioProcessorValueTreeState::ButtonAttachment;

    std::unique_ptr<SliderAttachment> pitchAttachment;
    std::unique_ptr<SliderAttachment> formantAttachment;
    std::unique_ptr<ButtonAttachment> preserveAttachment;
    std::array<std::unique_ptr<SliderAttachment>, numKnobs>
        zoneAttachments;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(
        VoxShiftAudioProcessorEditor)
	
	// WAV playback controls.
	juce::TextButton loadFileButton { "Load WAV" };
	juce::TextButton playButton { "Play" };
	juce::TextButton stopButton { "Stop" };

	std::unique_ptr<juce::FileChooser> fileChooser;

	void chooseAudioFile();
};
