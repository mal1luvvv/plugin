#pragma once
#include <JuceHeader.h>
#include <vector>
#include <cmath>
#include <algorithm>

struct AnalysisResult
{
    double bpm = 0.0;
    int keyRoot = -1;       // 0 = C ... 11 = B
    bool minor = false;

    static juce::String noteName (int n)
    {
        static const char* names[] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" };
        return names[((n % 12) + 12) % 12];
    }
    juce::String camelot (int shift = 0) const
    {
        static const int maj[12] = { 8,3,10,5,12,7,2,9,4,11,6,1 };   // by pitch class, B-ring
        static const int mnr[12] = { 5,12,7,2,9,4,11,6,1,8,3,10 };   // A-ring
        if (keyRoot < 0) return "...";
        int pc = ((keyRoot + shift) % 12 + 12) % 12;
        return juce::String (minor ? mnr[pc] : maj[pc]) + (minor ? "A" : "B");
    }
    juce::String relativeKey (int shift = 0) const
    {
        if (keyRoot < 0) return "...";
        int pc = keyRoot + shift;
        return noteName (minor ? pc + 3 : pc - 3) + (minor ? " major" : " minor");
    }
    juce::String keyName (int shiftSemitones = 0) const
    {
        if (keyRoot < 0) return "...";
        return noteName (keyRoot + shiftSemitones) + (minor ? " minor" : " major");
    }
};

namespace Analyzer
{
    inline std::vector<float> toMono (const juce::AudioBuffer<float>& b)
    {
        std::vector<float> m ((size_t) b.getNumSamples(), 0.0f);
        for (int c = 0; c < b.getNumChannels(); ++c)
            for (int i = 0; i < b.getNumSamples(); ++i)
                m[(size_t) i] += b.getSample (c, i) / (float) b.getNumChannels();
        return m;
    }

    // onset-strength envelope (positive RMS change), hop = 512
    inline std::vector<float> onsetEnvelope (const std::vector<float>& x, int hop = 512, int win = 1024)
    {
        std::vector<float> env;
        if ((int) x.size() < win * 4) return env;
        const int frames = ((int) x.size() - win) / hop;
        env.assign ((size_t) frames, 0.0f);
        float prev = 0.0f;
        for (int f = 0; f < frames; ++f)
        {
            double s = 0.0;
            const float* p = x.data() + (size_t) f * hop;
            for (int i = 0; i < win; ++i) s += (double) p[i] * p[i];
            float e = std::sqrt ((float) (s / win));
            env[(size_t) f] = std::max (0.0f, e - prev);
            prev = e;
        }
        return env;
    }

    inline double detectBpm (const std::vector<float>& mono, double sr)
    {
        const int hop = 512;
        const size_t maxSamples = (size_t) (sr * 120.0);           // analyse first 2 minutes
        std::vector<float> x (mono.begin(), mono.begin() + (long) std::min (mono.size(), maxSamples));
        auto env = onsetEnvelope (x, hop);
        if (env.size() < 200) return 0.0;

        double mean = 0; for (auto v : env) mean += v; mean /= (double) env.size();
        for (auto& v : env) v -= (float) mean;

        const double fps = sr / hop;
        auto at = [&] (double pos) -> double
        {
            int i = (int) pos; if (i < 0 || i + 1 >= (int) env.size()) return 0.0;
            double fr = pos - i; return env[(size_t) i] * (1.0 - fr) + env[(size_t) i + 1] * fr;
        };
        auto score = [&] (double lag)
        {
            double s = 0; const int n = (int) env.size() - (int) lag - 1;
            for (int i = 0; i < n; ++i) s += env[(size_t) i] * at (i + lag);
            return s / std::max (1, n);
        };

        double bestBpm = 0, best = -1e30;
        for (double bpm = 70.0; bpm <= 180.0; bpm += 0.25)
        {
            double lag = 60.0 * fps / bpm;
            double sc = score (lag) + 0.5 * score (lag * 2.0);
            if (sc > best) { best = sc; bestBpm = bpm; }
        }
        return bestBpm;
    }

    inline AnalysisResult detectKey (const std::vector<float>& mono, double sr)
    {
        AnalysisResult r;
        constexpr int order = 13, N = 1 << order, hop = N / 2;
        if ((int) mono.size() < N * 2) return r;

        juce::dsp::FFT fft (order);
        std::vector<float> buf ((size_t) N * 2);
        std::vector<float> win ((size_t) N);
        for (int i = 0; i < N; ++i) win[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * i / (N - 1));

        double chroma[12] = {};
        // analyse up to 90 s from the middle of the file
        size_t start = mono.size() > (size_t) (sr * 90) ? (mono.size() - (size_t) (sr * 90)) / 2 : 0;
        size_t end = std::min (mono.size(), start + (size_t) (sr * 90));

        for (size_t pos = start; pos + N < end; pos += (size_t) hop)
        {
            std::fill (buf.begin(), buf.end(), 0.0f);
            for (int i = 0; i < N; ++i) buf[(size_t) i] = mono[pos + (size_t) i] * win[(size_t) i];
            fft.performRealOnlyForwardTransform (buf.data());
            for (int k = 1; k < N / 2; ++k)
            {
                double f = k * sr / N;
                if (f < 65.0 || f > 2100.0) continue;
                double mag = std::hypot (buf[(size_t) k * 2], buf[(size_t) k * 2 + 1]);
                double midi = 69.0 + 12.0 * std::log2 (f / 440.0);
                int pc = ((int) std::lround (midi) % 12 + 12) % 12;
                chroma[pc] += std::log1p (mag);
            }
        }

        // Krumhansl-Kessler profiles
        static const double maj[12] = { 6.35,2.23,3.48,2.33,4.38,4.09,2.52,5.19,2.39,3.66,2.29,2.88 };
        static const double mnr[12] = { 6.33,2.68,3.52,5.38,2.60,3.53,2.54,4.75,3.98,2.69,3.34,3.17 };
        auto corr = [&] (const double* prof, int rot)
        {
            double mc = 0, mp = 0; for (int i = 0; i < 12; ++i) { mc += chroma[i]; mp += prof[i]; }
            mc /= 12; mp /= 12; double num = 0, dc = 0, dp = 0;
            for (int i = 0; i < 12; ++i)
            {
                double c = chroma[(i + rot) % 12] - mc, p = prof[i] - mp;
                num += c * p; dc += c * c; dp += p * p;
            }
            return num / std::sqrt (dc * dp + 1e-12);
        };
        double best = -2;
        for (int rot = 0; rot < 12; ++rot)
        {
            double a = corr (maj, rot), b = corr (mnr, rot);
            if (a > best) { best = a; r.keyRoot = rot; r.minor = false; }
            if (b > best) { best = b; r.keyRoot = rot; r.minor = true; }
        }
        return r;
    }

    // returns sample positions of slice starts (always begins with 0)
    inline std::vector<int> detectOnsets (const std::vector<float>& mono, double sr, float sensitivity /*0..1*/)
    {
        const int hop = 512;
        std::vector<int> out { 0 };
        auto env = onsetEnvelope (mono, hop);
        if (env.empty()) return out;

        double mean = 0, var = 0; for (auto v : env) mean += v; mean /= (double) env.size();
        for (auto v : env) var += (v - mean) * (v - mean);
        double sd = std::sqrt (var / (double) env.size());
        double thr = mean + (3.0 - 2.5 * sensitivity) * sd;
        int minGap = (int) (0.12 * sr / hop), last = -minGap;

        for (int i = 2; i + 2 < (int) env.size(); ++i)
        {
            bool peak = env[(size_t) i] > thr && env[(size_t) i] >= env[(size_t) i - 1] && env[(size_t) i] > env[(size_t) i + 1];
            if (peak && i - last >= minGap) { out.push_back (std::max (0, i - 1) * hop); last = i; }
        }
        return out;
    }
}
