/* PluginProcessor.cpp */

#include "PluginProcessor.h"
#include "PluginEditor.h"

VoxShiftAudioProcessor::VoxShiftAudioProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "VoxShift", createParameterLayout())
{
    pitchValue = parameters.getRawParameterValue("pitch");
    formantValue = parameters.getRawParameterValue("formant");
    preserveValue = parameters.getRawParameterValue("preserve");

    for (int zone = 0; zone < FormantWarp::numZones; ++zone)
    {
        const juce::String n(zone + 1);
        centerValues[zone] = parameters.getRawParameterValue("c" + n);
        shiftValues[zone] = parameters.getRawParameterValue("f" + n);
        gainValues[zone] = parameters.getRawParameterValue("g" + n);
    }
	
	formatManager.registerBasicFormats();
	readAheadThread.startThread();
}

juce::AudioProcessorValueTreeState::ParameterLayout
VoxShiftAudioProcessor::createParameterLayout()
{
    const juce::NormalisableRange<float> range(-12.0f, 12.0f, 0.01f);

    using Float = juce::AudioParameterFloat;
    using ID = juce::ParameterID;
    using Range = juce::NormalisableRange<float>;

    const Range zoneRange(
        -FormantWarp::maxZoneShift, FormantWarp::maxZoneShift, 0.01f);
    const Range gainRange(
        -FormantWarp::maxZoneGain, FormantWarp::maxZoneGain, 0.1f);

    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add(
        std::make_unique<Float>(ID { "pitch", 1 }, "Pitch Shift", range, 0.0f),
        std::make_unique<Float>(ID { "formant", 1 }, "Formant Shift", range, 0.0f),
        std::make_unique<juce::AudioParameterBool>(
            ID { "preserve", 1 }, "Preserve Formants", false));

    for (int zone = 0; zone < FormantWarp::numZones; ++zone)
    {
        const juce::String n(zone + 1);
        const juce::String name = "F" + n;

        layout.add(
            std::make_unique<Float>(
                ID { "c" + n, 1 }, name + " Center",
                Range(FormantWarp::minCenter[zone],
                      FormantWarp::maxCenter[zone], 1.0f),
                FormantWarp::defaultCenter[zone]),
            std::make_unique<Float>(
                ID { "f" + n, 1 }, name + " Shift", zoneRange, 0.0f),
            std::make_unique<Float>(
                ID { "g" + n, 1 }, name + " Gain", gainRange, 0.0f));
    }

    return layout;
}

VoxShiftAudioProcessor::~VoxShiftAudioProcessor()
{
    fileLoaded.store(false, std::memory_order_relaxed);

    transportSource.stop();
    transportSource.setSource(nullptr);

    readerSource.reset();

    readAheadThread.stopThread(1000);
}

FormantWarp::Zones VoxShiftAudioProcessor::getZones() const
{
    FormantWarp::Zones zones;

    for (int zone = 0; zone < FormantWarp::numZones; ++zone)
    {
        zones.center[zone] = centerValues[zone]->load();
        zones.shift[zone] = shiftValues[zone]->load();
        zones.gain[zone] = gainValues[zone]->load();
    }

    return zones;
}

// Без Preserve форманты едут вместе с высотой.
float VoxShiftAudioProcessor::getTotalFormantShift() const
{
    const float formant = formantValue->load();

    return preserveValue->load() > 0.5f
        ? formant
        : formant + pitchValue->load();
}

void VoxShiftAudioProcessor::updateShifters(bool bypassed)
{
    const float pitch = bypassed ? 0.0f : pitchValue->load();
    const auto zones = getZones();

    pitchShifter.setShiftSemitones(pitch);
    formantShifter.setPitchSemitones(pitch);
    formantShifter.setShiftSemitones(
        bypassed ? 0.0f : getTotalFormantShift());

    for (int zone = 0; zone < FormantWarp::numZones; ++zone)
        formantShifter.setZone(
            zone,
            zones.center[zone],
            bypassed ? 0.0f : zones.shift[zone],
            bypassed ? 0.0f : zones.gain[zone]);
}

float VoxShiftAudioProcessor::getShiftedEnvelope(int bin) const
{
    const float binWidth = static_cast<float>(
        getSampleRate() / FFTAnalyzer::fftSize);
    const float ratio = std::pow(2.0f, getTotalFormantShift() / 12.0f);
    const float frequency = bin * binWidth / ratio;
    const auto zones = getZones();

    return fftAnalyzer.getEnvelopeAt(
               FormantWarp::sourceFrequency(frequency, zones) / binWidth)
        * juce::Decibels::decibelsToGain(
               FormantWarp::gainDb(frequency, zones));
}

float VoxShiftAudioProcessor::getZoneFrequency(int zone) const
{
    return FormantWarp::movedAnchors(getZones())[zone]
        * std::pow(2.0f, getTotalFormantShift() / 12.0f);
}

void VoxShiftAudioProcessor::prepareToPlay(
    double sampleRate,
    int samplesPerBlock)
{
	updateShifters(false);

	pitchShifter.prepare(
		getTotalNumOutputChannels(),
		sampleRate);

	formantShifter.prepare(
		getTotalNumOutputChannels(),
		sampleRate);

	// Combined processing latency.
	setLatencySamples(
		PitchShifter::latencySamples
		+ FormantShifter::fftSize - 1);
	
	transportSource.prepareToPlay(samplesPerBlock, sampleRate);
}

void VoxShiftAudioProcessor::releaseResources()
{
	transportSource.releaseResources();
}

void VoxShiftAudioProcessor::processBlock(
    juce::AudioBuffer<float>& buffer,
    juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

	// В standalone используем загруженный файл вместо входного сигнала.
	if (isStandaloneMode() && isAudioFileLoaded())
	{
		buffer.clear();

		juce::AudioSourceChannelInfo info(
			&buffer,
			0,
			buffer.getNumSamples());

		transportSource.getNextAudioBlock(info);
	}

    float peak = 0.0f;

    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
    {
        peak = juce::jmax(
            peak,
            buffer.getMagnitude(channel, 0, buffer.getNumSamples())
        );
    }

    inputPeak.store(peak, std::memory_order_relaxed);

	if (buffer.getNumChannels() > 0)
	{
		fftAnalyzer.process(
			buffer.getReadPointer(0),
			buffer.getNumSamples());
	}
	
	updateShifters(false);

	pitchShifter.processBlock(buffer);
    formantShifter.processBlock(buffer);
}

juce::AudioProcessorEditor* VoxShiftAudioProcessor::createEditor()
{
    return new VoxShiftAudioProcessorEditor(*this);
}

bool VoxShiftAudioProcessor::hasEditor() const { return true; }

const juce::String VoxShiftAudioProcessor::getName() const { return "VoxShift"; }

bool VoxShiftAudioProcessor::acceptsMidi() const { return false; }
bool VoxShiftAudioProcessor::producesMidi() const { return false; }
bool VoxShiftAudioProcessor::isMidiEffect() const { return false; }

double VoxShiftAudioProcessor::getTailLengthSeconds() const { return 0.0; }

int VoxShiftAudioProcessor::getNumPrograms() { return 1; }
int VoxShiftAudioProcessor::getCurrentProgram() { return 0; }
void VoxShiftAudioProcessor::setCurrentProgram(int index) {}
const juce::String VoxShiftAudioProcessor::getProgramName(int index) { return {}; }
void VoxShiftAudioProcessor::changeProgramName(int index, const juce::String& newName) {}

// Bypass: те же шифтеры с нулевым сдвигом, чтобы задержка не менялась.
void VoxShiftAudioProcessor::processBlockBypassed(
    juce::AudioBuffer<float>& buffer,
    juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    updateShifters(true);
    pitchShifter.processBlock(buffer);
    formantShifter.processBlock(buffer);
}

void VoxShiftAudioProcessor::getStateInformation(
    juce::MemoryBlock& destData)
{
    if (auto xml = parameters.copyState().createXml())
        copyXmlToBinary(*xml, destData);
}

void VoxShiftAudioProcessor::setStateInformation(
    const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary(data, sizeInBytes))
        if (xml->hasTagName(parameters.state.getType()))
            parameters.replaceState(juce::ValueTree::fromXml(*xml));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new VoxShiftAudioProcessor();
}

bool VoxShiftAudioProcessor::loadAudioFile(const juce::File& file)
{
    if (!isStandaloneMode() || !file.existsAsFile())
        return false;

    std::unique_ptr<juce::AudioFormatReader> reader(
        formatManager.createReaderFor(file));

    if (reader == nullptr)
        return false;

    fileLoaded.store(false, std::memory_order_relaxed);

    transportSource.stop();
    transportSource.setSource(nullptr);

    readerSource.reset();

    const double sourceSampleRate = reader->sampleRate;

    readerSource = std::make_unique<juce::AudioFormatReaderSource>(
        reader.release(), true);

    transportSource.setSource(
        readerSource.get(),
        32768,
        &readAheadThread,
        sourceSampleRate,
        2);

    transportSource.setPosition(0.0);

    fileLoaded.store(true, std::memory_order_relaxed);

    return true;
}

void VoxShiftAudioProcessor::startFilePlayback()
{
    if (!isAudioFileLoaded())
        return;

    if (transportSource.getCurrentPosition()
        >= transportSource.getLengthInSeconds())
    {
        transportSource.setPosition(0.0);
    }

    transportSource.start();
}

void VoxShiftAudioProcessor::stopFilePlayback()
{
    transportSource.stop();
    transportSource.setPosition(0.0);
}