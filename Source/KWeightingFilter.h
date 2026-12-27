#pragma once
#include <cmath>
#include <complex>

//==============================================================================
/**
    K-weighting filter (ITU-R BS.1770): a high-shelf "pre-filter" (+4 dB above
    ~1.7 kHz, head acoustics) followed by the RLB high-pass (~38 Hz).

    BS.1770 tabulates the coefficients for 48 kHz only. Both stages are designed
    here for any sample rate from the analog parameters that reproduce that table
    (shelf f0 = 1681.97 Hz, G = 4.00 dB, Q = 0.7072; high-pass f0 = 38.135 Hz,
    Q = 0.5003). At 48 kHz the unnormalised coefficients match BS.1770 Table 1/2.

    Unlike BS.1770 (which leaves ~+0.69 dB at 1 kHz and subtracts 0.691 in LKFS),
    the overall gain is normalised to 0 dB at 1 kHz like the A and C filters, so
    a 1 kHz calibrator reads the same in dB SPL and dBK SPL.
*/
class KWeightingFilter
{
public:
    struct Biquad { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };

    KWeightingFilter() { reset(); }

    void reset() noexcept { s[0][0] = s[0][1] = s[1][0] = s[1][1] = 0.0; }

    // normaliseAt1k = false gives the plain BS.1770 filter (for tests)
    void prepare (double sampleRate, bool normaliseAt1k = true)
    {
        const double pi = 3.14159265358979323846;

        // Stage 1: high shelf
        {
            const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
            const double K  = std::tan (pi * f0 / sampleRate);
            const double Vh = std::pow (10.0, G / 20.0);
            const double Vb = std::pow (Vh, 0.4996667741545416);
            const double a0 = 1.0 + K / Q + K * K;
            st[0].b0 = (Vh + Vb * K / Q + K * K) / a0;
            st[0].b1 = 2.0 * (K * K - Vh) / a0;
            st[0].b2 = (Vh - Vb * K / Q + K * K) / a0;
            st[0].a1 = 2.0 * (K * K - 1.0) / a0;
            st[0].a2 = (1.0 - K / Q + K * K) / a0;
        }
        // Stage 2: RLB high-pass (numerator 1, -2, 1 as in BS.1770)
        {
            const double f0 = 38.13547087602444, Q = 0.5003270373238773;
            const double K  = std::tan (pi * f0 / sampleRate);
            const double a0 = 1.0 + K / Q + K * K;
            st[1].b0 = 1.0;
            st[1].b1 = -2.0;
            st[1].b2 = 1.0;
            st[1].a1 = 2.0 * (K * K - 1.0) / a0;
            st[1].a2 = (1.0 - K / Q + K * K) / a0;
        }

        fs = sampleRate;
        if (normaliseAt1k)
        {
            const double g = magnitudeAt (1000.0);
            st[0].b0 /= g; st[0].b1 /= g; st[0].b2 /= g;
        }
        reset();
    }

    float processSample (float x) noexcept
    {
        double y = static_cast<double> (x);
        for (int i = 0; i < 2; ++i)
        {
            const auto& q = st[i];
            const double out = q.b0 * y + s[i][0];
            s[i][0] = q.b1 * y - q.a1 * out + s[i][1];
            s[i][1] = q.b2 * y - q.a2 * out;
            y = out;
        }
        return static_cast<float> (y);
    }

    double magnitudeAt (double f) const noexcept
    {
        const std::complex<double> z1 = std::polar (1.0, -2.0 * 3.14159265358979323846 * f / fs);
        const std::complex<double> z2 = z1 * z1;
        std::complex<double> h (1.0, 0.0);
        for (const auto& q : st)
            h *= (q.b0 + q.b1 * z1 + q.b2 * z2) / (1.0 + q.a1 * z1 + q.a2 * z2);
        return std::abs (h);
    }

    const Biquad& stage (int i) const noexcept { return st[i]; }

private:
    Biquad st[2];
    double s[2][2] {};
    double fs = 48000.0;
};
