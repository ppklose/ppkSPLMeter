#pragma once
#include <JuceHeader.h>
#include "NoiseRating.h"

//==============================================================================
/**
    Draws a horizontal peak meter bar on a 20-130 dB SPL scale.
    Clicking one of the three readout labels (dB SPL / dBA SPL / dBC SPL)
    selects which value drives the bar and hold indicator.
*/
class MeterComponent  : public juce::Component,
                        public juce::TooltipClient
{
public:
    enum class Band { SPL = 0, DBA, DBC };

    MeterComponent();

    void paint   (juce::Graphics&) override;
    void resized () override {}
    void mouseDown (const juce::MouseEvent&) override;
    juce::String getTooltip () override;

    void setValues (float peakSPL, float peakDBASPL, float peakDBCSPL,
                    float roughness, float fluctuation,
                    float sharpness, float sone, float psychoAnnoyance,
                    float impulsiveness, float tonality);

    void setLeq (float laeq, float lceq) noexcept { laeq_ = laeq; lceq_ = lceq; }

    // NC / NR from the octave-band Leq over the log window (bandLeq in dB SPL,
    // NoiseRating.h band order). Pass default Results to show "--".
    void setNoiseRatings (const noiserating::Result& nc, const noiserating::Result& nr,
                          const noiserating::Bands& bandLeq) noexcept
    {
        nc_ = nc; nr_ = nr; bandLeq_ = bandLeq;
    }

    // Width at the right edge of the readout row taken by the editor's hold-time
    // label and FAST/SLOW buttons; NC/NR are hidden when they would run into it.
    void setReservedRight (int px) noexcept { reservedRight_ = px; }

    // Unweighted (Z) instantaneous peak hold, dB SPL
    void setPeak (float peakZ) noexcept { peakZ_ = peakZ; }

    // DIN 15905-5: sliding 30-min LAeq and session-long LCpeak
    void setDinValues (float laeq30, float lcpeak) noexcept
    {
        laeq30Min_ = laeq30;
        lcPeak_    = lcpeak;
    }

    // NIOSH REL: cumulative 8-h noise-dose percentage
    void setNioshDose (float dosePct) noexcept { noiseDosePct_ = dosePct; }

    // TA Lärm: Beurteilungspegel Lr (≈ LAeq), wall-clock day/night, category limits.
    // categoryShort is a short label (e.g. "WA", "WR", "MI"); pass empty to draw "--".
    void setTaLaerm (float lr, bool isNight,
                     float dayLimit, float nightLimit,
                     juce::String categoryShort) noexcept
    {
        taLr_           = lr;
        taIsNight_      = isNight;
        taDayLimit_     = dayLimit;
        taNightLimit_   = nightLimit;
        taCategoryShort_ = std::move (categoryShort);
    }

    void setPsychoVisible (bool v) noexcept
    {
        if (psychoVisible_ != v) { psychoVisible_ = v; repaint(); }
    }

    void setDinVisible (bool v) noexcept
    {
        if (dinVisible_ != v) { dinVisible_ = v; repaint(); }
    }

    void reset() noexcept
    {
        peakSPL_ = peakDBASPL_ = peakDBCSPL_ = kMin;
        roughness_ = fluctuation_ = sharpness_ = sone_ = psychoAnnoyance_ = 0.0f;
        impulsiveness_ = tonality_ = 0.0f;
        laeq_ = lceq_ = 0.0f;
        peakZ_ = kMin;
        laeq30Min_ = lcPeak_ = -999.0f;
        noiseDosePct_ = 0.0f;
        taLr_ = -999.0f;
        nc_ = nr_ = {};
        bandLeq_.fill (-200.0f);
        holdVal_ = kMin;
        holdTimestampMs_ = 0.0;
        repaint();
    }

    void setHoldDuration (double ms) noexcept { holdDurationMs_ = ms; }

    void setLightMode (bool light) noexcept
    {
        if (lightMode_ != light) { lightMode_ = light; repaint(); }
    }

    // All inputs are accelerometers or off: the SPL readout has no signal
    void setNoMicInput (bool v) noexcept
    {
        if (noMicInput_ != v) { noMicInput_ = v; repaint(); }
    }

private:
    float peakSPL_    = 0.0f;
    float peakDBASPL_ = 0.0f;
    float peakDBCSPL_ = 0.0f;
    float roughness_        = 0.0f;
    float fluctuation_      = 0.0f;
    float sharpness_        = 0.0f;
    float sone_             = 0.0f;
    float psychoAnnoyance_  = 0.0f;
    float impulsiveness_    = 0.0f;
    float tonality_         = 0.0f;
    float laeq_             = 0.0f;
    float lceq_             = 0.0f;
    float peakZ_            = 0.0f;   // unweighted (Z) instantaneous peak hold
    float laeq30Min_        = -999.0f;
    float lcPeak_           = -999.0f;
    float noiseDosePct_     = 0.0f;
    float taLr_             = -999.0f;
    bool  taIsNight_        = false;
    float taDayLimit_       = 55.0f;
    float taNightLimit_     = 40.0f;
    juce::String taCategoryShort_ { "WA" };
    noiserating::Result nc_, nr_;
    noiserating::Bands  bandLeq_ {};
    int                 reservedRight_ = 0;

    bool  lightMode_        = false;
    bool  noMicInput_       = false;
    bool  psychoVisible_    = true;
    bool  dinVisible_       = true;
    Band  selectedBand_     = Band::SPL;
    float holdVal_          = 0.0f;
    double holdTimestampMs_ = 0.0;
    double holdDurationMs_  = 2000.0;

    // hit-test rects for the three readout labels (set during paint)
    juce::Rectangle<int> readoutRects_[3];
    // hit-test rects for the DIN / NIOSH / TA Laerm sections of the bottom strip
    juce::Rectangle<int> dinSectionRect_;
    juce::Rectangle<int> nioshSectionRect_;
    juce::Rectangle<int> taLaermSectionRect_;
    // hit-test rects for the NC / NR readouts (empty while hidden)
    juce::Rectangle<int> ncRect_, nrRect_;

    juce::String noiseRatingTooltip (bool nc) const;

    static constexpr float kMin = 20.0f;
    static constexpr float kMax = 130.0f;

    float selectedValue() const noexcept
    {
        switch (selectedBand_)
        {
            case Band::DBA: return peakDBASPL_;
            case Band::DBC: return peakDBCSPL_;
            default:        return peakSPL_;
        }
    }

    float splToX (float spl, float totalWidth) const noexcept;
    juce::Colour colourForSPL (float spl) const noexcept;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MeterComponent)
};
