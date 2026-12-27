#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <limits>
#include "NoiseRating.h"

using Catch::Approx;
using namespace noiserating;

namespace
{
    Bands ncCurve (int nc, float offset = 0.0f)
    {
        Bands b {};
        b[0] = -50.0f;   // 31.5 Hz is not part of NC
        for (int i = kNcFirstBand; i < kNumBands; ++i)
            b[(size_t) i] = ncCurveLevel (nc, i) + offset;
        return b;
    }

    Bands nrCurve (float nr, float offset = 0.0f)
    {
        Bands b {};
        for (int i = 0; i < kNumBands; ++i)
            b[(size_t) i] = nrCurveLevel (nr, i) + offset;
        return b;
    }

    Bands flat (float level)
    {
        Bands b {};
        b.fill (level);
        return b;
    }
}

//==============================================================================
TEST_CASE ("NC: a spectrum exactly on a tabulated curve rates as that curve", "[noiserating][nc]")
{
    for (int nc = kNcMin; nc <= kNcMax; nc += kNcStep)
    {
        const auto r = computeNC (ncCurve (nc));
        INFO ("NC-" << nc);
        REQUIRE (r.range == Result::Range::InRange);
        REQUIRE (r.rating == nc);
        REQUIRE (r.exact == Approx ((float) nc).margin (1.0e-3));
    }
}

TEST_CASE ("NC: exceeding a curve in one band rounds up to the next integer", "[noiserating][nc]")
{
    auto b = ncCurve (40);
    b[4] += 0.5f;   // 500 Hz: 45 → 45.5, a tenth of the way to NC-45 (49)
    const auto r = computeNC (b);
    REQUIRE (r.governingBand == 4);
    REQUIRE (r.exact == Approx (40.0f + 0.5f / 4.0f * 5.0f).margin (1.0e-3));
    REQUIRE (r.rating == 41);
}

TEST_CASE ("NC: halfway between two curves interpolates linearly", "[noiserating][nc]")
{
    Bands b = flat (-50.0f);
    b[2] = 0.5f * (ncCurveLevel (30, 2) + ncCurveLevel (35, 2));   // 125 Hz: 48 / 52 → 50
    const auto r = computeNC (b);
    REQUIRE (r.governingBand == 2);
    REQUIRE (r.exact == Approx (32.5f).margin (1.0e-3));
    REQUIRE (r.rating == 33);
}

TEST_CASE ("NC: the highest band sets the rating", "[noiserating][nc]")
{
    auto b = ncCurve (25);
    b[1] = ncCurveLevel (50, 1);   // 63 Hz rumble at NC-50
    const auto r = computeNC (b);
    REQUIRE (r.governingBand == 1);
    REQUIRE (r.rating == 50);
}

TEST_CASE ("NC: 31.5 Hz is ignored", "[noiserating][nc]")
{
    auto b = ncCurve (30);
    b[0] = 120.0f;
    const auto r = computeNC (b);
    REQUIRE (r.rating == 30);
    REQUIRE (r.governingBand != 0);
}

TEST_CASE ("NC: out-of-range spectra are flagged", "[noiserating][nc]")
{
    const auto quiet = computeNC (flat (0.0f));
    REQUIRE (quiet.range == Result::Range::Below);
    REQUIRE (quiet.rating == kNcMin);
    REQUIRE (quiet.exact < (float) kNcMin);

    const auto loud = computeNC (ncCurve (70, 3.0f));
    REQUIRE (loud.range == Result::Range::Above);
    REQUIRE (loud.rating == kNcMax);
    REQUIRE (loud.exact > (float) kNcMax);
}

TEST_CASE ("NC: silence and NaN", "[noiserating][nc]")
{
    REQUIRE (computeNC (flat (-999.0f)).range == Result::Range::Below);

    auto b = ncCurve (40);
    b[5] = std::numeric_limits<float>::quiet_NaN();
    REQUIRE (computeNC (b).range == Result::Range::Invalid);
    b[5] = -std::numeric_limits<float>::infinity();
    REQUIRE (computeNC (b).range == Result::Range::Invalid);
}

TEST_CASE ("NC: table is monotonic in every band", "[noiserating][nc]")
{
    for (int b = 0; b < kNcNumBands; ++b)
        for (int c = 1; c < kNcNumCurves; ++c)
            REQUIRE (kNcTable[c][b] > kNcTable[c - 1][b]);
}

//==============================================================================
TEST_CASE ("NR: a spectrum exactly on a curve rates as that curve", "[noiserating][nr]")
{
    for (int nr : { 0, 15, 25, 35, 50, 80, 130 })
    {
        const auto r = computeNR (nrCurve ((float) nr));
        INFO ("NR " << nr);
        REQUIRE (r.range == Result::Range::InRange);
        REQUIRE (r.rating == nr);
        REQUIRE (r.exact == Approx ((float) nr).margin (1.0e-3));
    }
}

TEST_CASE ("NR: 1 kHz band level equals the NR number", "[noiserating][nr]")
{
    Bands b = flat (-50.0f);
    b[5] = 42.3f;
    const auto r = computeNR (b);
    REQUIRE (r.governingBand == 5);
    REQUIRE (r.exact == Approx (42.3f).margin (1.0e-3));
    REQUIRE (r.rating == 43);
}

TEST_CASE ("NR: low-frequency band governs with its own slope", "[noiserating][nr]")
{
    Bands b = flat (-50.0f);
    b[1] = 63.15f;   // 63 Hz: (63.15 - 35.5) / 0.79 = 35.0
    const auto r = computeNR (b);
    REQUIRE (r.governingBand == 1);
    REQUIRE (r.exact == Approx (35.0f).margin (1.0e-3));
    REQUIRE (r.rating == 35);
}

TEST_CASE ("NR: 31.5 Hz counts", "[noiserating][nr]")
{
    auto b = nrCurve (20.0f);
    b[0] = nrCurveLevel (40.0f, 0);
    const auto r = computeNR (b);
    REQUIRE (r.governingBand == 0);
    REQUIRE (r.rating == 40);
}

TEST_CASE ("NR: out-of-range spectra are flagged", "[noiserating][nr]")
{
    const auto quiet = computeNR (flat (-20.0f));
    REQUIRE (quiet.range == Result::Range::Below);
    REQUIRE (quiet.rating == kNrMin);

    const auto loud = computeNR (nrCurve (135.0f));
    REQUIRE (loud.range == Result::Range::Above);
    REQUIRE (loud.rating == kNrMax);

    auto nan = nrCurve (30.0f);
    nan[3] = std::numeric_limits<float>::quiet_NaN();
    REQUIRE (computeNR (nan).range == Result::Range::Invalid);
}

TEST_CASE ("NC and NR of a typical office spectrum", "[noiserating]")
{
    // Pink-ish HVAC background: falls ~5 dB per octave from 63 Hz
    const Bands b { 58.0f, 55.0f, 50.0f, 45.0f, 40.0f, 35.0f, 30.0f, 25.0f, 20.0f };
    const auto nc = computeNC (b);
    const auto nr = computeNR (b);
    // NC: 250 Hz (45) and 500 Hz (40) both sit exactly on NC-35, 125 Hz (50) on
    // NC-32.5, 1 kHz (35) on NC-34; the first of the tied bands is reported
    REQUIRE (nc.governingBand == 3);
    REQUIRE (nc.exact == Approx (35.0f).margin (1.0e-3));
    REQUIRE (nc.rating == 35);
    // NR: 500 Hz (40 - 4.8) / 0.974 = 36.1 beats 250 Hz (45 - 12) / 0.93 = 35.5
    REQUIRE (nr.governingBand == 4);
    REQUIRE (nr.exact == Approx (35.2f / 0.974f).margin (1.0e-3));
    REQUIRE (nr.rating == 37);
}

//==============================================================================
TEST_CASE ("RunningLeq: energy average per band", "[noiserating][leq]")
{
    RunningLeq acc;
    REQUIRE (acc.count() == 0);
    REQUIRE (acc.leq()[3] == Approx (-200.0f));

    acc.add (flat (60.0f));
    REQUIRE (acc.leq()[5] == Approx (60.0f).margin (1.0e-4));

    // 60 dB and 70 dB → 10·log10((10^6 + 10^7) / 2) = 67.40 dB
    acc.add (flat (70.0f));
    REQUIRE (acc.count() == 2);
    for (int b = 0; b < kNumBands; ++b)
        REQUIRE (acc.leq()[(size_t) b] == Approx (67.4036f).margin (1.0e-3));

    // Bands average independently; a -200 dB band stays far below
    Bands mixed = flat (50.0f);
    mixed[8] = -200.0f;
    RunningLeq m;
    m.add (mixed);
    m.add (mixed);
    REQUIRE (m.leq()[0] == Approx (50.0f).margin (1.0e-4));
    REQUIRE (m.leq()[8] < -150.0f);
}

TEST_CASE ("csvCell: numbers in range, marked text outside, empty when invalid", "[noiserating][csv]")
{
    REQUIRE (csvCell (computeNC (ncCurve (35))) == "35");
    REQUIRE (csvCell (computeNC (flat (0.0f))) == "<15");
    REQUIRE (csvCell (computeNC (ncCurve (70, 5.0f))) == ">70");
    REQUIRE (csvCell (computeNR (nrCurve (42.0f))) == "42");
    REQUIRE (csvCell (computeNR (flat (-30.0f))) == "<0");
    REQUIRE (csvCell (Result {}) == "");
}
