#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "ProcessorTestHelpers.h"
#include "KWeightingFilter.h"

// K-weighted SPL: LogEntry::rmsDBKSPL from the calibrated mono mic mix,
// FAST/SLOW weighted like rmsSPL / rmsDBASPL / rmsDBCSPL.

using namespace ProcTest;
using Catch::Approx;

namespace
{
std::unique_ptr<SPLMeterAudioProcessor> makeProc()
{
    auto proc = std::make_unique<SPLMeterAudioProcessor>();
    auto layout = proc->getBusesLayout();
    layout.inputBuses.getReference (0) = juce::AudioChannelSet::discreteChannels (1);
    REQUIRE (proc->setBusesLayout (layout));
    proc->setRateAndBufferSizeDetails (kSampleRate, kBlockSize);
    proc->prepareToPlay (kSampleRate, kBlockSize);
    return proc;
}

LogEntry lastEntryForTone (double freq, double seconds = 2.0)
{
    auto proc = makeProc();
    juce::AudioBuffer<float> buffer (juce::jmax (proc->getTotalNumInputChannels(),
                                                 proc->getTotalNumOutputChannels()), kBlockSize);
    juce::MidiBuffer midi;
    const int blocks = (int) (seconds * kSampleRate) / kBlockSize;
    for (int b = 0; b < blocks; ++b)
    {
        buffer.clear();
        for (int s = 0; s < kBlockSize; ++s)
            buffer.setSample (0, s, sine (freq, 0.1, b * kBlockSize + s));
        proc->processBlock (buffer, midi);
    }
    const auto log = proc->copyLog();
    REQUIRE (! log.empty());
    return log.back();
}
} // namespace

TEST_CASE ("dBK SPL: a 1 kHz tone reads the same as dB SPL", "[kweight][processor]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    const auto e = lastEntryForTone (1000.0);
    REQUIRE (e.rmsDBKSPL == Approx (e.rmsSPL).margin (0.02f));
    REQUIRE (e.rmsDBKSPL == Approx (e.rmsDBASPL).margin (0.05f));   // A is 0 dB at 1 kHz too
}

TEST_CASE ("dBK SPL: follows the K curve at low and high frequencies", "[kweight][processor]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    KWeightingFilter k;
    k.prepare (kSampleRate);
    for (double f : { 50.0, 100.0, 4000.0, 10000.0 })
    {
        const auto e = lastEntryForTone (f);
        const float expected = e.rmsSPL + (float) (20.0 * std::log10 (k.magnitudeAt (f)));
        INFO ("f " << f);
        REQUIRE (e.rmsDBKSPL == Approx (expected).margin (0.1f));
    }
}
