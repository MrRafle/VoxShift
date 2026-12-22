/* PluginEditor.cpp */

#include "PluginEditor.h"

VoxShiftAudioProcessorEditor::VoxShiftAudioProcessorEditor(
    VoxShiftAudioProcessor& p)
    : AudioProcessorEditor(&p), audioProcessor(p)
{
    setSize(500, 760);
    startTimerHz(30);
	
    auto setupSlider = [this](juce::Slider& slider,
                              juce::Label& label,
                              const juce::String& name)
    {
        slider.setSliderStyle(juce::Slider::LinearHorizontal);
        slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 60, 20);
        label.setText(name, juce::dontSendNotification);
        addAndMakeVisible(slider);
        addAndMakeVisible(label);
    };

    setupSlider(pitchShiftSlider, pitchShiftLabel, "Pitch Shift");
    setupSlider(formantShiftSlider, formantShiftLabel, "Formant Shift");
    addAndMakeVisible(preserveButton);

	// Управление WAV доступно только в standalone.
	const bool standalone = audioProcessor.isStandaloneMode();

	addAndMakeVisible(loadFileButton);
	addAndMakeVisible(playButton);
	addAndMakeVisible(stopButton);

	loadFileButton.setVisible(standalone);
	playButton.setVisible(standalone);
	stopButton.setVisible(standalone);

	playButton.setEnabled(false);
	stopButton.setEnabled(false);

	loadFileButton.onClick = [this]
	{
		chooseAudioFile();
	};

	playButton.onClick = [this]
	{
		audioProcessor.startFilePlayback();
	};

	stopButton.onClick = [this]
	{
		audioProcessor.stopFilePlayback();
	};

    auto& state = audioProcessor.parameters;

    pitchAttachment = std::make_unique<SliderAttachment>(
        state, "pitch", pitchShiftSlider);
    formantAttachment = std::make_unique<SliderAttachment>(
        state, "formant", formantShiftSlider);
    preserveAttachment = std::make_unique<ButtonAttachment>(
        state, "preserve", preserveButton);

    const char* rowNames[] { "Center", "Shift", "Gain" };
    const char* ids[] { "c", "f", "g" };
    const char* suffixes[] { " Hz", " st", " dB" };

    for (int row = 0; row < 3; ++row)
    {
        rowLabels[row].setText(rowNames[row], juce::dontSendNotification);
        addAndMakeVisible(rowLabels[row]);
    }

    for (int zone = 0; zone < FormantWarp::numZones; ++zone)
    {
        zoneLabels[zone].setText(
            "F" + juce::String(zone + 1), juce::dontSendNotification);
        zoneLabels[zone].setJustificationType(juce::Justification::centred);
        addAndMakeVisible(zoneLabels[zone]);

        for (int row = 0; row < 3; ++row)
        {
            const int i = zone * 3 + row;
            auto& knob = zoneKnobs[i];

            knob.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            knob.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 70, 18);
            knob.setTextValueSuffix(suffixes[row]);
            addAndMakeVisible(knob);

            zoneAttachments[i] = std::make_unique<SliderAttachment>(
                state, juce::String(ids[row]) + juce::String(zone + 1), knob);
        }
    }

    // Center показывает реальную частоту с учётом общего сдвига.
    // Задаётся после attachment, иначе он перезапишет функции.
    for (int zone = 0; zone < FormantWarp::numZones; ++zone)
    {
        auto& knob = zoneKnobs[zone * 3];
        knob.setTextValueSuffix({});

        knob.textFromValueFunction = [this](double value)
        {
            return juce::String(juce::roundToInt(
                       value * audioProcessor.getFormantRatio()))
                + " Hz";
        };

        // Введённое вручную число тоже считается реальной частотой.
        knob.valueFromTextFunction = [this](const juce::String& text)
        {
            return text.getDoubleValue()
                / audioProcessor.getFormantRatio();
        };
    }

    updateZoneTexts();
    resized();
}

void VoxShiftAudioProcessorEditor::updateZoneTexts()
{
    const float ratio = audioProcessor.getFormantRatio();

    // Крутилки обновляем только при изменении, иначе таймер
    // будет сбивать ввод числа с клавиатуры.
    const bool ratioChanged = ratio != shownRatio;
    shownRatio = ratio;

    for (int zone = 0; zone < FormantWarp::numZones; ++zone)
    {
        if (ratioChanged)
            zoneKnobs[zone * 3].updateText();

        // В заголовке: где точка стоит после сдвига самой зоны.
        zoneLabels[zone].setText(
            "F" + juce::String(zone + 1) + ": "
                + juce::String(juce::roundToInt(
                      audioProcessor.getZoneFrequency(zone)))
                + " Hz",
            juce::dontSendNotification);
    }
}

void VoxShiftAudioProcessorEditor::timerCallback()
{
    const float targetLevel = audioProcessor.getInputLevel();

    if (targetLevel > displayedLevel)
        displayedLevel = targetLevel;
    else
        displayedLevel = displayedLevel * 0.85f + targetLevel * 0.15f;

    updateZoneTexts();
    repaint();
}


void VoxShiftAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(30, 30, 34));

    g.setColour(juce::Colours::white);
    g.setFont(28.0f);
    g.drawText(
        "VoxShift",
        0, 25, getWidth(), 40,
        juce::Justification::centred);

    // Input level

    g.setColour(juce::Colours::lightgrey);
    g.setFont(14.0f);
    g.drawText(
        "INPUT LEVEL",
        50, 90, 400, 20,
        juce::Justification::centredLeft);

    juce::Rectangle<int> meterBounds(50, 120, 400, 20);

    g.setColour(juce::Colour(55, 55, 62));
    g.fillRect(meterBounds);

    const float level = juce::jlimit(
        0.0f, 1.0f, displayedLevel);

    g.setColour(juce::Colours::limegreen);
    g.fillRect(
        meterBounds.withWidth(
            juce::roundToInt(meterBounds.getWidth() * level)));

    const float db = juce::Decibels::gainToDecibels(
        displayedLevel, -100.0f);

    g.setColour(juce::Colours::white);
    g.drawText(
        juce::String(db, 1) + " dB",
        50, 145, 400, 20,
        juce::Justification::centred);

    // Spectrum and spectral envelope

    g.setColour(juce::Colours::lightgrey);
    g.drawText(
        "SPECTRUM / CEPSTRAL ENVELOPE",
        50, 195, 400, 20,
        juce::Justification::centredLeft);

    juce::Rectangle<float> bounds(
        50.0f, 220.0f, 400.0f, 150.0f);

    g.setColour(juce::Colour(45, 45, 52));
    g.fillRect(bounds);

    g.setColour(juce::Colour(75, 75, 85));

    for (int i = 1; i < 4; ++i)
    {
        const float y = bounds.getY()
            + bounds.getHeight() * i / 4.0f;

        g.drawHorizontalLine(
            juce::roundToInt(y),
            bounds.getX(),
            bounds.getRight());
    }

    const double sampleRate = audioProcessor.getSampleRate();

    if (sampleRate <= 0.0)
        return;

    constexpr float minFrequency = 20.0f;

    const float maxFrequency = juce::jmin(
        20000.0f,
        static_cast<float>(sampleRate * 0.5));

    juce::Path rawSpectrum;
    juce::Path spectralEnvelope;
	juce::Path lpcSpectrum;
	juce::Path shiftedEnvelope;
	
	const int referenceBin = juce::jlimit(
		1,
		FFTAnalyzer::numBins - 1,
		juce::roundToInt(
			1000.0f * FFTAnalyzer::fftSize
			/ static_cast<float>(sampleRate)));

	const float referenceCepstral =
		audioProcessor.getSpectrumEnvelope(referenceBin);

	const float referenceLpc =
		audioProcessor.getLpcEnvelope(referenceBin);

	const float lpcScale = juce::jlimit(
		0.01f,
		100.0f,
		referenceCepstral / juce::jmax(referenceLpc, 1.0e-9f)
	);
	
    for (int x = 0; x < juce::roundToInt(bounds.getWidth()); ++x)
    {
        const float proportion =
            static_cast<float>(x) / bounds.getWidth();

        const float frequency = minFrequency * std::pow(
            maxFrequency / minFrequency,
            proportion);

        const int bin = juce::roundToInt(
            frequency * FFTAnalyzer::fftSize
            / static_cast<float>(sampleRate));

        const float magnitude =
            audioProcessor.getSpectrumMagnitude(bin);

        const float envelopeValue =
            audioProcessor.getSpectrumEnvelope(bin);

		const float lpcValue =
			audioProcessor.getLpcEnvelope(bin) * lpcScale;
			
		const float lpcDb =
			juce::Decibels::gainToDecibels(lpcValue, -90.0f);
			
		const float lpcNormalized = juce::jlimit(
			0.0f, 1.0f,
			(lpcDb + 90.0f) / 90.0f);

		const float lpcY = bounds.getBottom()
			- lpcNormalized * bounds.getHeight();
			
        const float magnitudeDb =
            juce::Decibels::gainToDecibels(
                magnitude, -90.0f);

        const float envelopeDb =
            juce::Decibels::gainToDecibels(
                envelopeValue, -90.0f);

        const float rawNormalized = juce::jlimit(
            0.0f, 1.0f,
            (magnitudeDb + 90.0f) / 90.0f);

        const float envelopeNormalized = juce::jlimit(
            0.0f, 1.0f,
            (envelopeDb + 90.0f) / 90.0f);

        const float rawY = bounds.getBottom()
            - rawNormalized * bounds.getHeight();

        const float envelopeY = bounds.getBottom()
            - envelopeNormalized * bounds.getHeight();

        const float px = bounds.getX() + x;

		const float shiftedValue =
			audioProcessor.getShiftedEnvelope(bin);

		const float shiftedDb =
			juce::Decibels::gainToDecibels(shiftedValue, -90.0f);

		const float shiftedNormalized = juce::jlimit(
			0.0f,
			1.0f,
			(shiftedDb + 90.0f) / 90.0f
		);

		const float shiftedY =
			bounds.getBottom() - shiftedNormalized * bounds.getHeight();

		if (x == 0)
		{
			rawSpectrum.startNewSubPath(px, rawY);
			spectralEnvelope.startNewSubPath(px, envelopeY);
			lpcSpectrum.startNewSubPath(px, lpcY);
			shiftedEnvelope.startNewSubPath(px, shiftedY);
		}
		else
		{
			rawSpectrum.lineTo(px, rawY);
			spectralEnvelope.lineTo(px, envelopeY);
			lpcSpectrum.lineTo(px, lpcY);
			shiftedEnvelope.lineTo(px, shiftedY);
		}
    }

    juce::Graphics::ScopedSaveState state(g);

    g.reduceClipRegion(bounds.toNearestInt());

    // Центры формантных зон.
    g.setFont(11.0f);

    for (int zone = 0; zone < FormantWarp::numZones; ++zone)
    {
        const float frequency = juce::jlimit(
            minFrequency, maxFrequency,
            audioProcessor.getZoneFrequency(zone));

        const float x = bounds.getX() + bounds.getWidth()
            * std::log(frequency / minFrequency)
            / std::log(maxFrequency / minFrequency);

        g.setColour(juce::Colour(150, 150, 170));
        g.drawVerticalLine(
            juce::roundToInt(x), bounds.getY(), bounds.getBottom());
        g.drawText("F" + juce::String(zone + 1),
            juce::roundToInt(x) + 3, juce::roundToInt(bounds.getY()) + 2,
            24, 12, juce::Justification::left);
    }

    g.setColour(juce::Colour(235, 130, 90));
    g.strokePath(
        shiftedEnvelope,
        juce::PathStrokeType(1.5f));

    g.setColour(juce::Colour(105, 125, 155));
    g.strokePath(
        rawSpectrum,
        juce::PathStrokeType(1.0f));

    g.setColour(juce::Colour(80, 210, 135));
    g.strokePath(
        spectralEnvelope,
        juce::PathStrokeType(2.5f));

    g.setColour(juce::Colour(235, 190, 85));
    g.strokePath(
        lpcSpectrum,
        juce::PathStrokeType(2.0f));
		
    g.setColour(juce::Colours::lightgrey);
    g.setFont(11.0f);

    g.drawText("20 Hz", 50, 375, 60, 20,
        juce::Justification::left);

    g.drawText("1 kHz", 220, 375, 60, 20,
        juce::Justification::centred);

    g.drawText("20 kHz", 390, 375, 60, 20,
        juce::Justification::right);

}

void VoxShiftAudioProcessorEditor::resized()
{
	loadFileButton.setBounds(50, 65, 200, 22);
	playButton.setBounds(260, 65, 90, 22);
	stopButton.setBounds(360, 65, 90, 22);
	
    pitchShiftLabel.setBounds(50, 395, 110, 25);
    pitchShiftSlider.setBounds(160, 395, 290, 25);

    formantShiftLabel.setBounds(50, 430, 110, 25);
    formantShiftSlider.setBounds(160, 430, 290, 25);
    preserveButton.setBounds(160, 462, 290, 25);

    for (int row = 0; row < 3; ++row)
        rowLabels[row].setBounds(50, 515 + row * 78, 60, 75);

    for (int zone = 0; zone < FormantWarp::numZones; ++zone)
    {
        const int x = 120 + zone * 110;
        zoneLabels[zone].setBounds(x, 492, 100, 22);

        for (int row = 0; row < 3; ++row)
            zoneKnobs[zone * 3 + row].setBounds(x, 515 + row * 78, 100, 75);
    }
}

void VoxShiftAudioProcessorEditor::chooseAudioFile()
{
    fileChooser = std::make_unique<juce::FileChooser>(
        "Select WAV file",
        juce::File{},
        "*.wav");

    fileChooser->launchAsync(
        juce::FileBrowserComponent::openMode
            | juce::FileBrowserComponent::canSelectFiles,

        [this](const juce::FileChooser& chooser)
        {
            const juce::File file = chooser.getResult();

            if (!file.existsAsFile())
                return;

            if (audioProcessor.loadAudioFile(file))
            {
                loadFileButton.setButtonText(file.getFileName());
                playButton.setEnabled(true);
                stopButton.setEnabled(true);
            }
            else
            {
                juce::AlertWindow::showMessageBoxAsync(
                    juce::MessageBoxIconType::WarningIcon,
                    "VoxShift",
                    "Could not load the selected audio file.");
            }
        });
}