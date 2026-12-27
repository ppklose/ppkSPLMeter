#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <string>

//==============================================================================
// Noise Criterion (NC) and Noise Rating (NR) from octave-band levels.
//
// Input: nine octave-band levels in dB SPL, 31.5 Hz … 8 kHz (kBandCentres).
// Both ratings follow the "lowest curve not exceeded in any band" (tangent)
// rule. Each band's level is mapped to the (fractional) curve number that passes
// through it, the highest band wins, and the integer rating is that value
// rounded up. Pure functions, no JUCE dependency, so the unit tests can use them.
namespace noiserating
{

constexpr int kNumBands = 9;
constexpr std::array<float, kNumBands> kBandCentres { 31.5f, 63.0f, 125.0f, 250.0f, 500.0f,
                                                      1000.0f, 2000.0f, 4000.0f, 8000.0f };
using Bands = std::array<float, kNumBands>;

struct Result
{
    enum class Range { Invalid, Below, InRange, Above };

    Range range         = Range::Invalid;
    float exact         = 0.0f;   // fractional curve number set by the governing band
    int   rating        = 0;      // exact rounded up, clamped to [minRating, maxRating]
    int   governingBand = -1;     // index into kBandCentres, -1 when invalid
};

//==============================================================================
// NC curves, 63 Hz … 8 kHz, NC-15 … NC-70 in steps of 5. Values are the classic
// Beranek (1957) table as reproduced in ANSI S12.2-1995. ANSI S12.2-2008/2019
// tabulate slightly different values and add the 16/31.5 Hz bands. Swap the
// table here if a particular edition must be matched.
constexpr int kNcFirstBand = 1;   // 63 Hz: NC ignores 31.5 Hz
constexpr int kNcNumBands  = kNumBands - kNcFirstBand;
constexpr int kNcMin       = 15;
constexpr int kNcMax       = 70;
constexpr int kNcStep      = 5;
constexpr int kNcNumCurves = (kNcMax - kNcMin) / kNcStep + 1;

//                                                        63  125  250  500   1k   2k   4k   8k
constexpr float kNcTable[kNcNumCurves][kNcNumBands] = { { 47,  36,  29,  22,  17,  14,  12,  11 },   // NC-15
                                                        { 51,  40,  33,  26,  22,  19,  17,  16 },   // NC-20
                                                        { 54,  44,  37,  31,  27,  24,  22,  21 },   // NC-25
                                                        { 57,  48,  41,  35,  31,  29,  28,  27 },   // NC-30
                                                        { 60,  52,  45,  40,  36,  34,  33,  32 },   // NC-35
                                                        { 64,  56,  50,  45,  41,  39,  38,  37 },   // NC-40
                                                        { 67,  60,  54,  49,  46,  44,  43,  42 },   // NC-45
                                                        { 71,  64,  58,  54,  51,  49,  48,  47 },   // NC-50
                                                        { 74,  67,  62,  58,  56,  54,  53,  52 },   // NC-55
                                                        { 77,  71,  67,  63,  61,  59,  58,  57 },   // NC-60
                                                        { 80,  75,  71,  68,  66,  64,  63,  62 },   // NC-65
                                                        { 83,  79,  75,  72,  71,  70,  69,  68 } }; // NC-70

// NR curves (ISO R 1996:1971, Kosten & van Os): L_band = a + b * NR
constexpr int kNrMin = 0;
constexpr int kNrMax = 130;
constexpr std::array<float, kNumBands> kNrA { 55.4f, 35.5f, 22.0f, 12.0f, 4.8f, 0.0f, -3.5f, -6.1f, -8.0f };
constexpr std::array<float, kNumBands> kNrB { 0.681f, 0.790f, 0.870f, 0.930f, 0.974f, 1.000f, 1.015f, 1.025f, 1.030f };

//==============================================================================
namespace detail
{
    // Fractional NC curve through `level` in NC band `nb`. Linear between the
    // tabulated curves, extrapolated with the end segment's slope outside them.
    inline float ncForBand (int nb, float level) noexcept
    {
        int seg = 0;   // segment [seg, seg+1]
        while (seg < kNcNumCurves - 2 && level > kNcTable[seg + 1][nb])
            ++seg;
        const float lo = kNcTable[seg][nb], hi = kNcTable[seg + 1][nb];
        const float t  = (level - lo) / (hi - lo);
        return (float) (kNcMin + kNcStep * seg) + t * (float) kNcStep;
    }

    // Rounds up, tolerating float noise (a level exactly on a curve rates as that curve)
    inline int ceilRating (float exact) noexcept
    {
        return (int) std::ceil (exact - 1.0e-3f);
    }

    inline Result finish (float exact, int band, int minRating, int maxRating) noexcept
    {
        Result r;
        r.exact         = exact;
        r.governingBand = band;
        const int up    = ceilRating (exact);
        if      (up < minRating) { r.range = Result::Range::Below; r.rating = minRating; }
        else if (up > maxRating) { r.range = Result::Range::Above; r.rating = maxRating; }
        else                     { r.range = Result::Range::InRange; r.rating = up; }
        return r;
    }
}

//==============================================================================
// Noise Criterion over 63 Hz … 8 kHz. Below NC-15 → Range::Below, above NC-70 → Range::Above.
inline Result computeNC (const Bands& bandDb) noexcept
{
    float worst = -1.0e30f;
    int   band  = -1;
    for (int b = kNcFirstBand; b < kNumBands; ++b)
    {
        if (! std::isfinite (bandDb[(size_t) b]))
            return {};
        const float nc = detail::ncForBand (b - kNcFirstBand, bandDb[(size_t) b]);
        if (nc > worst) { worst = nc; band = b; }
    }
    return detail::finish (worst, band, kNcMin, kNcMax);
}

// Noise Rating over 31.5 Hz … 8 kHz. Below NR 0 → Range::Below, above NR 130 → Range::Above.
inline Result computeNR (const Bands& bandDb) noexcept
{
    float worst = -1.0e30f;
    int   band  = -1;
    for (int b = 0; b < kNumBands; ++b)
    {
        if (! std::isfinite (bandDb[(size_t) b]))
            return {};
        const float nr = (bandDb[(size_t) b] - kNrA[(size_t) b]) / kNrB[(size_t) b];
        if (nr > worst) { worst = nr; band = b; }
    }
    return detail::finish (worst, band, kNrMin, kNrMax);
}

// Band level of NC curve `nc` (multiple of 5 within 15…70) at band index b (1…8)
inline float ncCurveLevel (int nc, int b) noexcept
{
    return kNcTable[(nc - kNcMin) / kNcStep][b - kNcFirstBand];
}

// Band level of NR curve `nr` at band index b (0…8)
inline float nrCurveLevel (float nr, int b) noexcept
{
    return kNrA[(size_t) b] + kNrB[(size_t) b] * nr;
}

//==============================================================================
// Running energy average of band levels (Leq per band), as used for the
// cumulative LAeq/LCeq columns of the CSV export and the windowed readout.
class RunningLeq
{
public:
    void add (const Bands& bandDb) noexcept
    {
        for (int b = 0; b < kNumBands; ++b)
            sum_[(size_t) b] += std::pow (10.0, (double) bandDb[(size_t) b] / 10.0);
        ++count_;
    }

    int count() const noexcept { return count_; }

    // Leq per band in dB; -200 dB for every band while empty
    Bands leq() const noexcept
    {
        Bands out;
        for (int b = 0; b < kNumBands; ++b)
            out[(size_t) b] = count_ == 0 ? -200.0f
                : (float) (10.0 * std::log10 (std::max (sum_[(size_t) b] / count_, 1.0e-20)));
        return out;
    }

private:
    std::array<double, kNumBands> sum_ {};
    int count_ = 0;
};

// CSV cell for a rating: "34" in range, "<15" / ">70" outside the curves,
// empty when invalid. Text outside the range keeps spreadsheets from reading a
// clamped value as a real rating.
inline std::string csvCell (const Result& r)
{
    switch (r.range)
    {
        case Result::Range::InRange: return std::to_string (r.rating);
        case Result::Range::Below:   return "<" + std::to_string (r.rating);
        case Result::Range::Above:   return ">" + std::to_string (r.rating);
        default:                     return {};
    }
}

} // namespace noiserating
