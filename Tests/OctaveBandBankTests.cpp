#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <cmath>
#include <random>
#include "OctaveBandBank.h"

using Catch::Approx;

namespace
{
    constexpr double kPi = 3.14159265358979323846;

    double toDb (double linearMag) { return 20.0 * std::log10 (std::max (linearMag, 1.0e-30)); }

    // Mean square of each band after feeding `seconds` of a sine (amplitude 1),
    // measured with a plain average over the second half (no smoothing bias).
    std::array<double, OctaveBandBank::kNumBands> sineBandMs (double fs, double f, double seconds)
    {
        OctaveBandBank bank;
        bank.prepare (fs);
        const int n = (int) (fs * seconds);
        std::array<double, OctaveBandBank::kNumBands> sum {};
        // alpha = 1: meanSquare holds the latest y², which we average ourselves
        for (int i = 0; i < n; ++i)
        {
            bank.processSample (std::sin (2.0 * kPi * f * i / fs), 1.0);
            if (i >= n / 2)
                for (int b = 0; b < OctaveBandBank::kNumBands; ++b)
                    sum[(size_t) b] += bank.meanSquare (b);
        }
        for (auto& s : sum) s /= (double) (n - n / 2);
        return sum;
    }
}

//==============================================================================
TEST_CASE ("Octave bank: exact centres and edges follow IEC 61260 base 10", "[octave]")
{
    REQUIRE (OctaveBandBank::exactCentre (0) == Approx (31.623).margin (0.001));
    REQUIRE (OctaveBandBank::exactCentre (5) == Approx (1000.0));
    REQUIRE (OctaveBandBank::exactCentre (8) == Approx (7943.28).margin (0.01));
    for (int b = 0; b < OctaveBandBank::kNumBands; ++b)
        REQUIRE (OctaveBandBank::upperEdge (b) / OctaveBandBank::lowerEdge (b) == Approx (std::pow (10.0, 0.3)));
}

TEST_CASE ("Octave bank: unity gain at fm and -3 dB at the band edges", "[octave]")
{
    for (double fs : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        OctaveBandBank bank;
        bank.prepare (fs);
        for (int b = 0; b < OctaveBandBank::kNumBands; ++b)
        {
            INFO ("fs " << fs << " band " << b);
            REQUIRE (bank.isActive (b));
            REQUIRE (toDb (bank.magnitudeAt (b, OctaveBandBank::exactCentre (b))) == Approx (0.0).margin (0.01));
            REQUIRE (toDb (bank.magnitudeAt (b, OctaveBandBank::lowerEdge (b))) == Approx (-3.01).margin (0.05));
            REQUIRE (toDb (bank.magnitudeAt (b, OctaveBandBank::upperEdge (b))) == Approx (-3.01).margin (0.05));
        }
    }
}

TEST_CASE ("Octave bank: stopband meets IEC 61260-1 class 1 octave limits", "[octave]")
{
    // Minimum relative attenuation at fm·G^±1 and fm·G^±2 (G = 10^0.3).
    // Known exception: the 8 kHz band below 96 kHz reaches only ~41 dB at fm/G²
    // (bilinear compression near Nyquist), see OctaveBandBank.h.
    const double G = std::pow (10.0, 0.3);
    for (double fs : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        OctaveBandBank bank;
        bank.prepare (fs);
        for (int b = 0; b < OctaveBandBank::kNumBands; ++b)
        {
            const double fm = OctaveBandBank::exactCentre (b);
            INFO ("fs " << fs << " band " << b);
            REQUIRE (toDb (bank.magnitudeAt (b, fm / G))      <= -17.5);
            const bool nearNyquist = b == 8 && fs < 96000.0;
            REQUIRE (toDb (bank.magnitudeAt (b, fm / (G * G))) <= (nearNyquist ? -40.5 : -42.5));
            if (fm * G < 0.45 * fs)
                REQUIRE (toDb (bank.magnitudeAt (b, fm * G)) <= -17.5);
            if (fm * G * G < 0.45 * fs)
                REQUIRE (toDb (bank.magnitudeAt (b, fm * G * G)) <= -42.5);
        }
    }
}

TEST_CASE ("Octave bank: a sine at fm lands in its band at full level", "[octave]")
{
    for (double fs : { 48000.0, 192000.0 })
        for (int b : { 0, 3, 5, 8 })
        {
            const double fm = OctaveBandBank::exactCentre (b);
            const auto ms = sineBandMs (fs, fm, 4.0);
            INFO ("fs " << fs << " band " << b);
            // Sine of amplitude 1: mean square 0.5
            REQUIRE (10.0 * std::log10 (ms[(size_t) b] / 0.5) == Approx (0.0).margin (0.05));
            for (int o = 0; o < OctaveBandBank::kNumBands; ++o)
                if (std::abs (o - b) == 1)
                    REQUIRE (10.0 * std::log10 (ms[(size_t) o] / 0.5) <= -17.5);
        }
}

TEST_CASE ("Octave bank: white noise rises 3 dB per octave band", "[octave]")
{
    const double fs = 48000.0;
    OctaveBandBank bank;
    bank.prepare (fs);
    std::mt19937 rng (12345);
    std::normal_distribution<double> noise (0.0, 1.0);
    const int n = (int) (fs * 30.0);
    std::array<double, OctaveBandBank::kNumBands> sum {};
    for (int i = 0; i < n; ++i)
    {
        bank.processSample (noise (rng), 1.0);
        if (i >= (int) fs)   // skip 1 s settling
            for (int b = 0; b < OctaveBandBank::kNumBands; ++b)
                sum[(size_t) b] += bank.meanSquare (b);
    }
    // Effective noise bandwidth of a 3rd-order Butterworth BP: B · (π/6) / sin(π/6)
    for (int b = 1; b < OctaveBandBank::kNumBands - 1; ++b)   // 8 kHz band is compressed by warping
    {
        const double ms       = sum[(size_t) b] / (double) (n - (int) fs);
        const double bw       = OctaveBandBank::upperEdge (b) - OctaveBandBank::lowerEdge (b);
        const double expected = (kPi / 3.0) * bw / (fs / 2.0);
        INFO ("band " << b);
        REQUIRE (10.0 * std::log10 (ms / expected) == Approx (0.0).margin (0.4));
        if (b > 1)
            REQUIRE (10.0 * std::log10 (sum[(size_t) b] / sum[(size_t) b - 1]) == Approx (3.01).margin (0.4));
    }
}

TEST_CASE ("Octave bank: smoothing, alpha = 0 hold and reset", "[octave]")
{
    const double fs = 48000.0;
    OctaveBandBank bank;
    bank.prepare (fs);
    const double alpha = 1.0 - std::exp (-1.0 / (0.125 * fs));   // FAST
    for (int i = 0; i < (int) fs * 2; ++i)
        bank.processSample (std::sin (2.0 * kPi * 1000.0 * i / fs), alpha);
    REQUIRE (10.0 * std::log10 (bank.meanSquare (5) / 0.5) == Approx (0.0).margin (0.1));

    const double held = bank.meanSquare (5);
    for (int i = 0; i < 1000; ++i)
        bank.processSample (0.0, 0.0);
    REQUIRE (bank.meanSquare (5) == held);

    bank.reset();
    for (int b = 0; b < OctaveBandBank::kNumBands; ++b)
        REQUIRE (bank.meanSquare (b) == 0.0);
}

TEST_CASE ("Octave bank: bands above 0.45 fs are inactive", "[octave]")
{
    OctaveBandBank bank;
    bank.prepare (22050.0);
    REQUIRE (bank.isActive (7));          // 4 kHz: upper edge 5.6 kHz
    REQUIRE_FALSE (bank.isActive (8));    // 8 kHz: upper edge 11.2 kHz > 9.9 kHz
    bank.processSample (1.0, 1.0);
    REQUIRE (bank.meanSquare (8) == 0.0);
}
