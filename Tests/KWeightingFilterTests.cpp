#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <cmath>
#include "KWeightingFilter.h"

using Catch::Approx;

namespace
{
    double db (double mag) { return 20.0 * std::log10 (mag); }
}

TEST_CASE ("K-weighting: 48 kHz coefficients match ITU-R BS.1770 Tables 1 and 2", "[kweight]")
{
    KWeightingFilter k;
    k.prepare (48000.0, false);
    const auto& s = k.stage (0);
    REQUIRE (s.b0 == Approx ( 1.53512485958697).margin (1.0e-9));
    REQUIRE (s.b1 == Approx (-2.69169618940638).margin (1.0e-9));
    REQUIRE (s.b2 == Approx ( 1.19839281085285).margin (1.0e-9));
    REQUIRE (s.a1 == Approx (-1.69065929318241).margin (1.0e-9));
    REQUIRE (s.a2 == Approx ( 0.73248077421585).margin (1.0e-9));
    const auto& h = k.stage (1);
    REQUIRE (h.b0 == 1.0);
    REQUIRE (h.b1 == -2.0);
    REQUIRE (h.b2 == 1.0);
    REQUIRE (h.a1 == Approx (-1.99004745483398).margin (1.0e-9));
    REQUIRE (h.a2 == Approx ( 0.99007225036621).margin (1.0e-9));
}

TEST_CASE ("K-weighting: plain BS.1770 filter has +0.691 dB at 997 Hz", "[kweight]")
{
    // The -0.691 constant of LKFS cancels the filter gain at 997 Hz (BS.1770 test tone);
    // at exactly 1000 Hz it is 0.698 dB
    KWeightingFilter k;
    k.prepare (48000.0, false);
    REQUIRE (db (k.magnitudeAt (997.0))  == Approx (0.691).margin (0.002));
    REQUIRE (db (k.magnitudeAt (1000.0)) == Approx (0.698).margin (0.002));
}

TEST_CASE ("K-weighting: normalised to 0 dB at 1 kHz at every rate", "[kweight]")
{
    for (double fs : { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
    {
        KWeightingFilter k;
        k.prepare (fs);
        INFO ("fs " << fs);
        REQUIRE (db (k.magnitudeAt (1000.0)) == Approx (0.0).margin (1.0e-6));
    }
}

TEST_CASE ("K-weighting: response shape is rate independent", "[kweight]")
{
    // Relative to 1 kHz: shelf ~+3.3 dB at 10 kHz; at 100 Hz -1.83 dB (two
    // high-pass poles near 38 Hz ≈ -1.1 dB, plus the shelf's 0.7 dB at 1 kHz); steep below
    KWeightingFilter ref;
    ref.prepare (48000.0);
    for (double fs : { 44100.0, 96000.0, 192000.0 })
    {
        KWeightingFilter k;
        k.prepare (fs);
        for (double f : { 20.0, 38.0, 100.0, 500.0, 2000.0, 5000.0, 10000.0 })
        {
            INFO ("fs " << fs << " f " << f);
            REQUIRE (db (k.magnitudeAt (f)) == Approx (db (ref.magnitudeAt (f))).margin (0.05));
        }
    }
    REQUIRE (db (ref.magnitudeAt (10000.0)) == Approx (3.3).margin (0.2));
    REQUIRE (db (ref.magnitudeAt (100.0))   == Approx (-1.83).margin (0.05));
    REQUIRE (db (ref.magnitudeAt (20.0))    < -10.0);
}

TEST_CASE ("K-weighting: processing a 1 kHz sine keeps its RMS", "[kweight]")
{
    const double fs = 48000.0, pi = 3.14159265358979323846;
    KWeightingFilter k;
    k.prepare (fs);
    double sumIn = 0.0, sumOut = 0.0;
    for (int i = 0; i < (int) fs * 2; ++i)
    {
        const float x = (float) std::sin (2.0 * pi * 1000.0 * i / fs);
        const float y = k.processSample (x);
        if (i >= (int) fs) { sumIn += x * x; sumOut += y * y; }
    }
    REQUIRE (10.0 * std::log10 (sumOut / sumIn) == Approx (0.0).margin (0.01));
}
