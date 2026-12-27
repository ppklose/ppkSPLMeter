#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "ProcessorTestHelpers.h"
#include "NoiseRating.h"

// NC/NR step 3: the processor feeds the octave bank with the calibrated mono
// mic mix and records the band levels in every log entry.

using namespace ProcTest;
using Catch::Approx;

namespace
{
std::unique_ptr<SPLMeterAudioProcessor> makeProcessor (int numInputs)
{
    auto proc = std::make_unique<SPLMeterAudioProcessor>();
    auto layout = proc->getBusesLayout();
    layout.inputBuses.getReference (0) = juce::AudioChannelSet::discreteChannels (numInputs);
    REQUIRE (proc->setBusesLayout (layout));
    proc->setRateAndBufferSizeDetails (kSampleRate, kBlockSize);
    proc->prepareToPlay (kSampleRate, kBlockSize);
    return proc;
}

void runSignal (SPLMeterAudioProcessor& proc, int numInputs, double seconds, const SignalFn& sig, int& n)
{
    juce::AudioBuffer<float> buffer (juce::jmax (proc.getTotalNumInputChannels(),
                                                 proc.getTotalNumOutputChannels()), kBlockSize);
    juce::MidiBuffer midi;
    const int blocks = (int) (seconds * kSampleRate) / kBlockSize;
    for (int b = 0; b < blocks; ++b, n += kBlockSize)
    {
        buffer.clear();
        for (int ch = 0; ch < numInputs; ++ch)
            for (int s = 0; s < kBlockSize; ++s)
                buffer.setSample (ch, s, sig (ch, n + s));
        proc.processBlock (buffer, midi);
    }
}
} // namespace

TEST_CASE ("Octave levels: a calibrated 1 kHz tone reads in the 1 kHz band at its SPL", "[octave][processor]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    auto proc = makeProcessor (1);
    setParam (*proc, "calOffset", 120.0f);

    int n = 0;
    runSignal (*proc, 1, 2.0, [] (int, int i) { return sine (1000.0, 0.1, i); }, n);

    const auto log = proc->copyLog();
    REQUIRE (! log.empty());
    const auto& e = log.back();
    // 0.1 peak → -23.01 dBFS RMS → 96.99 dB SPL
    REQUIRE (e.rmsSPL == Approx (96.99f).margin (0.05f));
    REQUIRE (e.octDb[5] == Approx (e.rmsSPL).margin (0.1f));
    REQUIRE (e.octDb[4] < e.octDb[5] - 17.5f);
    REQUIRE (e.octDb[6] < e.octDb[5] - 17.5f);
    for (int b : { 0, 1, 2, 8 })
        REQUIRE (e.octDb[(size_t) b] < e.octDb[5] - 40.0f);

    // NR at 1 kHz equals the band level; NC: 97 dB at 1 kHz is far above NC-70
    noiserating::Bands bands {};
    std::copy (e.octDb.begin(), e.octDb.end(), bands.begin());
    const auto nr = noiserating::computeNR (bands);
    REQUIRE (nr.governingBand == 5);
    REQUIRE (nr.rating == (int) std::ceil (e.octDb[5] - 1.0e-3f));
    REQUIRE (noiserating::computeNC (bands).range == noiserating::Result::Range::Above);
}

TEST_CASE ("Octave levels: two inputs are mixed like the SPL readout", "[octave][processor]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    auto proc = makeProcessor (2);

    int n = 0;
    // 125 Hz on input 1, 4 kHz on input 2: each lands in its own band, 6 dB below
    // its single-input level because the mix divides by the active channel count
    runSignal (*proc, 2, 2.0, [] (int ch, int i) { return ch == 0 ? sine (125.0, 0.2, i)
                                                                  : sine (4000.0, 0.2, i); }, n);
    const auto& e = proc->copyLog().back();
    const float calOffset = proc->apvts.getRawParameterValue ("calOffset")->load();
    const float expected  = 20.0f * std::log10 (0.1f / std::sqrt (2.0f)) + calOffset;
    REQUIRE (e.octDb[2] == Approx (expected).margin (0.1f));
    REQUIRE (e.octDb[7] == Approx (expected).margin (0.1f));
    REQUIRE (e.octDb[5] < expected - 30.0f);
}

TEST_CASE ("Octave levels: band levels follow the meter's SLOW weighting and reset on a switch", "[octave][processor]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    auto proc = makeProcessor (1);
    setParam (*proc, "splTimeWeight", 1.0f);   // SLOW before prepare: alpha set in prepareToPlay
    proc->prepareToPlay (kSampleRate, kBlockSize);

    int n = 0;
    auto tone = [] (int, int i) { return sine (500.0, 0.1, i); };
    runSignal (*proc, 1, 3.0, tone, n);
    const float settled = proc->copyLog().back().octDb[4];
    REQUIRE (settled == Approx (proc->copyLog().back().rmsSPL).margin (0.15f));

    // Silence after SLOW: the band decays like the broadband RMS,
    // 10·log10(e) / τ = 4.34 dB/s → about 2.2 dB in 0.5 s
    runSignal (*proc, 1, 0.5, [] (int, int) { return 0.0f; }, n);
    const auto& d = proc->copyLog().back();
    REQUIRE (settled - d.octDb[4] == Approx (2.17f).margin (0.2f));
    REQUIRE (d.octDb[4] == Approx (d.rmsSPL).margin (0.1f));

    // Switching back to FAST resets the smoothing: after the switch only the
    // filters' brief ringing is integrated (measured ~27 dB below the tone).
    // Without the reset the band would read ~9 dB below after 250 ms of FAST decay.
    runSignal (*proc, 1, 1.0, tone, n);
    const size_t entriesBefore = proc->copyLog().size();
    const float  beforeSwitch  = proc->copyLog().back().octDb[4];
    setParam (*proc, "splTimeWeight", 0.0f);
    runSignal (*proc, 1, 0.25, [] (int, int) { return 0.0f; }, n);
    REQUIRE (proc->copyLog().size() > entriesBefore);
    REQUIRE (proc->copyLog().back().octDb[4] < beforeSwitch - 20.0f);
}

TEST_CASE ("Octave levels: band levels hold while paused", "[octave][processor]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    auto proc = makeProcessor (1);

    int n = 0;
    runSignal (*proc, 1, 1.0, [] (int, int i) { return sine (250.0, 0.1, i); }, n);
    const size_t entries = proc->copyLog().size();
    const float before   = proc->copyLog().back().octDb[3];

    proc->setPaused (true);
    runSignal (*proc, 1, 1.0, [] (int, int) { return 0.0f; }, n);
    REQUIRE (proc->copyLog().size() == entries);   // no entries while paused

    proc->setPaused (false);
    runSignal (*proc, 1, 0.13, [] (int, int i) { return sine (250.0, 0.1, i); }, n);
    // FAST smoothing resumed from the held value instead of decaying through the pause
    REQUIRE (proc->copyLog().back().octDb[3] == Approx (before).margin (0.3f));
}

//==============================================================================
#include "LogComponent.h"

TEST_CASE ("Log metric selection: saved by name, legacy integer key still loads", "[octave][processor][log]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    auto selectionAfterLoad = [] (std::function<void (juce::ValueTree&)> setUi)
    {
        auto proc = makeProcessor (1);
        auto ui = proc->getUiState();
        setUi (ui);
        LogComponent log (*proc);
        return log.selectedMetricId();
    };

    // Before NC/NR the integer key held 0…7 for the metrics and 8 for Off;
    // 8 must stay Off and not turn into NC
    REQUIRE (selectionAfterLoad ([] (juce::ValueTree& ui) { ui.setProperty ("logPsychoMetric", 8, nullptr); }) == "off");
    REQUIRE (selectionAfterLoad ([] (juce::ValueTree& ui) { ui.setProperty ("logPsychoMetric", 7, nullptr); }) == "bassComfort");
    REQUIRE (selectionAfterLoad ([] (juce::ValueTree& ui) { ui.setProperty ("logPsychoMetric", 0, nullptr); }) == "roughness");
    REQUIRE (selectionAfterLoad ([] (juce::ValueTree&) {}) == "off");

    // The name key wins over the legacy key
    REQUIRE (selectionAfterLoad ([] (juce::ValueTree& ui)
    {
        ui.setProperty ("logPsychoMetric", 2, nullptr);
        ui.setProperty ("logPsychoMetricId", "nc", nullptr);
    }) == "nc");
    REQUIRE (selectionAfterLoad ([] (juce::ValueTree& ui) { ui.setProperty ("logPsychoMetricId", "nr", nullptr); }) == "nr");
    REQUIRE (selectionAfterLoad ([] (juce::ValueTree& ui)
    {
        ui.setProperty ("logPsychoMetric", 3, nullptr);
        ui.setProperty ("logPsychoMetricId", "off", nullptr);
    }) == "off");
    REQUIRE (selectionAfterLoad ([] (juce::ValueTree& ui) { ui.setProperty ("logPsychoMetricId", "bogus", nullptr); }) == "off");
}

TEST_CASE ("NC/NR log metrics have Y-range parameters", "[octave][processor][log]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    auto proc = makeProcessor (1);
    for (const char* id : { "ncYMin", "ncYMax", "nrYMin", "nrYMax" })
        REQUIRE (proc->apvts.getParameter (id) != nullptr);
    REQUIRE (proc->apvts.getRawParameterValue ("ncYMax")->load() == 70.0f);
    REQUIRE (proc->apvts.getRawParameterValue ("nrYMax")->load() == 80.0f);
}
