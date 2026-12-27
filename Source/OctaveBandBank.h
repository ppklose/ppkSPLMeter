#pragma once
#include <array>
#include <cmath>
#include <complex>

//==============================================================================
// Octave-band filter bank, 31.5 Hz … 8 kHz (nine bands, base-10 exact centres
// fm = 1000 · 10^(3k/10), as IEC 61260-1). Each band is a 3rd-order Butterworth
// bandpass (6 poles, three biquads) designed by the analog lowpass→bandpass
// transform and the bilinear transform with both band edges prewarped, so the
// -3 dB points land on the IEC band edges fm · 10^(±3/20) at any sample rate.
// Gain is unity at fm. Processing runs in double precision: at 192 kHz the
// 31.5 Hz poles sit very close to the unit circle.
//
// Each band also keeps an exponentially smoothed mean square (the meter's
// FAST/SLOW time weighting); the caller passes the smoothing coefficient.
// Bands whose upper edge does not fit below 0.45 · fs are inactive and read 0.
//
// IEC 61260-1 class 1 octave stopband limits are met at every band and rate,
// except the 8 kHz band below 96 kHz: at fm/4 (2 kHz) it attenuates ~41 dB
// instead of 42.5 dB, as the bilinear transform compresses the response near
// Nyquist. That matters only for spectra with 2 kHz > 40 dB above 8 kHz.
class OctaveBandBank
{
public:
    static constexpr int kNumBands = 9;

    static double exactCentre (int band) noexcept
    {
        return 1000.0 * std::pow (10.0, 0.3 * (band - 5));   // band 5 = 1 kHz
    }
    static double lowerEdge (int band) noexcept { return exactCentre (band) * std::pow (10.0, -0.15); }
    static double upperEdge (int band) noexcept { return exactCentre (band) * std::pow (10.0,  0.15); }

    void prepare (double sampleRate)
    {
        fs_ = sampleRate;
        for (int b = 0; b < kNumBands; ++b)
            design (b);
        reset();
    }

    void reset() noexcept
    {
        for (auto& band : bands_)
        {
            for (auto& s : band.sec)
                s.z1 = s.z2 = 0.0;
            band.meanSquare = 0.0;
        }
    }

    // Restart the smoothed mean squares only; filter states keep running
    void resetMeanSquares() noexcept
    {
        for (auto& band : bands_)
            band.meanSquare = 0.0;
    }

    // Filter one sample through all bands and update each band's smoothed mean
    // square with coefficient alpha (0 < alpha <= 1). Pass alpha = 0 to keep the
    // filters running without changing the mean squares (e.g. while paused).
    void processSample (double x, double alpha) noexcept
    {
        for (auto& band : bands_)
        {
            if (! band.active) continue;
            double y = x;
            for (auto& s : band.sec)
            {
                const double out = s.b0 * y + s.z1;
                s.z1 = s.b1 * y - s.a1 * out + s.z2;
                s.z2 = s.b2 * y - s.a2 * out;
                y = out;
            }
            band.meanSquare += alpha * (y * y - band.meanSquare);
        }
    }

    double meanSquare (int band) const noexcept { return bands_[(size_t) band].meanSquare; }
    bool   isActive   (int band) const noexcept { return bands_[(size_t) band].active; }

    // Magnitude response of one band at frequency f (for tests and plots)
    double magnitudeAt (int band, double f) const noexcept
    {
        const auto& bd = bands_[(size_t) band];
        if (! bd.active) return 0.0;
        const std::complex<double> z1 = std::polar (1.0, -2.0 * kPi * f / fs_);
        const std::complex<double> z2 = z1 * z1;
        std::complex<double> h (1.0, 0.0);
        for (const auto& s : bd.sec)
            h *= (s.b0 + s.b1 * z1 + s.b2 * z2) / (1.0 + s.a1 * z1 + s.a2 * z2);
        return std::abs (h);
    }

private:
    static constexpr double kPi    = 3.14159265358979323846;
    static constexpr int    kOrder = 3;   // lowpass prototype order → 2·kOrder poles

    struct Biquad { double b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0; };
    struct Band
    {
        std::array<Biquad, kOrder> sec {};
        double meanSquare = 0.0;
        bool   active     = false;
    };

    void design (int b)
    {
        auto& band = bands_[(size_t) b];
        band.active = upperEdge (b) < 0.45 * fs_;
        if (! band.active) return;

        // Prewarped analog band edges
        const double w1 = 2.0 * fs_ * std::tan (kPi * lowerEdge (b) / fs_);
        const double w2 = 2.0 * fs_ * std::tan (kPi * upperEdge (b) / fs_);
        const double bw = w2 - w1;
        const double w0sq = w1 * w2;

        // Butterworth LP poles in the upper half plane: the real pole (k = 1) and
        // one of the conjugate pair (k = 0). Each maps to two BP poles; with their
        // conjugates that gives three conjugate pairs.
        std::complex<double> bpPoles[kOrder];
        int n = 0;
        {
            const std::complex<double> pPair = std::polar (1.0, kPi * (2.0 + kOrder - 1.0) / (2.0 * kOrder)); // 120°
            const std::complex<double> pReal (-1.0, 0.0);
            for (auto p : { pReal, pPair })
            {
                const std::complex<double> pb = p * bw * 0.5;
                const std::complex<double> d  = std::sqrt (pb * pb - w0sq);
                const std::complex<double> s1 = pb + d, s2 = pb - d;
                if (p.imag() == 0.0)
                    bpPoles[n++] = s1.imag() >= 0.0 ? s1 : s2;   // s1, s2 are conjugates: keep one
                else
                {
                    bpPoles[n++] = s1;
                    bpPoles[n++] = s2;
                }
            }
        }

        // Each biquad: one conjugate pole pair, zeros at z = +1 (s = 0) and z = -1 (s = ∞)
        const std::complex<double> zc = std::polar (1.0, -2.0 * kPi * exactCentre (b) / fs_);
        for (int i = 0; i < kOrder; ++i)
        {
            const std::complex<double> s = bpPoles[i];
            const std::complex<double> zp = (2.0 * fs_ + s) / (2.0 * fs_ - s);
            auto& q = band.sec[(size_t) i];
            q.a1 = -2.0 * zp.real();
            q.a2 = std::norm (zp);
            // Normalise each section to unity gain at fm
            const std::complex<double> num = 1.0 - zc * zc;
            const std::complex<double> den = 1.0 + q.a1 * zc + q.a2 * zc * zc;
            const double g = std::abs (den) / std::abs (num);
            q.b0 = g; q.b1 = 0.0; q.b2 = -g;
        }
    }

    double fs_ = 48000.0;
    std::array<Band, kNumBands> bands_ {};
};
