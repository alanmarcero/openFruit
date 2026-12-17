#include "FactoryKits.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace openfruit::engine {

namespace {

constexpr double kFactorySampleRate = 44100.0;
constexpr float kFactorySampleRateF = 44100.0f;
constexpr float kTwoPi = 6.28318530717958647692f;

enum class CitrusVoice { drum, snare, clap, metal, wood, shaker, bass, chord, zap };

struct CitrusSoundSpec {
    const char* name;
    CitrusVoice voice;
    double hz;
    double sweep;
    double length;
    double air;
    double level;
};

constexpr std::array<CitrusSoundSpec, kMaxTracks> kCitrusSpecs {{
    {"Navel kick",   CitrusVoice::drum,   47.0,    152.0,  0.39,  0.12, 0.91},
    {"Rind snare",   CitrusVoice::snare,  192.0,   80.0,   0.23,  0.68, 0.75},
    {"Palm clap",    CitrusVoice::clap,   940.0,   0.0,    0.21,  1.0,  0.71},
    {"Pip hat",      CitrusVoice::metal,  2730.0,  0.0,    0.095, 0.62, 0.54},
    {"Peel hat",     CitrusVoice::metal,  2060.0,  0.0,    0.29,  0.83, 0.62},
    {"Bamboo rim",   CitrusVoice::wood,   718.0,   88.0,   0.11,  0.13, 0.66},
    {"Clay tom",     CitrusVoice::drum,   99.0,    69.0,   0.28,  0.06, 0.74},
    {"Glass tom",    CitrusVoice::drum,   157.0,   124.0,  0.21,  0.08, 0.70},
    {"Seed shaker",  CitrusVoice::shaker, 3640.0,  0.0,    0.14,  1.0,  0.52},
    {"Pulp sub",     CitrusVoice::bass,   43.654,  0.0,    0.53,  0.0,  0.84},
    {"Brass bell",   CitrusVoice::wood,   554.0,   14.0,   0.30,  0.04, 0.60},
    {"Citrus stab",  CitrusVoice::chord,  220.0,   0.0,    0.34,  0.02, 0.64},
    {"Pith pluck",   CitrusVoice::wood,   329.63,  50.0,   0.21,  0.06, 0.65},
    {"Steel seed",   CitrusVoice::metal,  967.0,   0.0,    0.31,  0.21, 0.57},
    {"Ribbon zap",   CitrusVoice::zap,    93.0,    1580.0, 0.22,  0.04, 0.59},
    {"Orchard ride", CitrusVoice::metal,  1279.0,  0.0,    0.65,  0.48, 0.62}
}};

std::vector<float> synthesizeSweptSine(double durationSec,
                                       float envRate,
                                       float baseFreq,
                                       float sweepFreq,
                                       float sweepRate,
                                       float gain,
                                       bool wrapPhase) {
    const int len = static_cast<int>(kFactorySampleRate * durationSec);
    std::vector<float> data(static_cast<size_t>(len));
    float phase = 0.0f;
    for (int i = 0; i < len; ++i) {
        const float t = static_cast<float>(i) / kFactorySampleRateF;
        const float env = std::exp(envRate * t);
        const float freq = baseFreq + sweepFreq * std::exp(sweepRate * t);
        phase += kTwoPi * freq / kFactorySampleRateF;
        if (wrapPhase && phase >= kTwoPi) {
            phase -= kTwoPi;
        }
        data[static_cast<size_t>(i)] = std::sin(phase) * env * gain;
    }
    return data;
}

std::vector<float> synthesizeLegacyHighpassNoise(double durationSec,
                                               float envRate,
                                               float prevWeight,
                                               float gain,
                                               std::mt19937& rng,
                                               std::uniform_real_distribution<float>& noiseDist) {
    const int len = static_cast<int>(kFactorySampleRate * durationSec);
    std::vector<float> data(static_cast<size_t>(len));
    float prev = 0.0f;
    for (int i = 0; i < len; ++i) {
        const float t = static_cast<float>(i) / kFactorySampleRateF;
        const float env = std::exp(envRate * t);
        const float white = noiseDist(rng);
        const float hp = white - prev * prevWeight;
        prev = white;
        data[static_cast<size_t>(i)] = hp * env * gain;
    }
    return data;
}

} // namespace

const Kit& citrusKit() {
    static const Kit kit = [] {
        Kit built {};
        std::mt19937 random(18723);
        std::uniform_real_distribution<double> noise(-1.0, 1.0);

        const double slowPole = 1.0 - std::exp(-kTwoPi * 650.0 / kFactorySampleRate);
        const double fastPole = 1.0 - std::exp(-kTwoPi * 5100.0 / kFactorySampleRate);

        for (size_t track = 0; track < kCitrusSpecs.size(); ++track) {
            const auto& sound = kCitrusSpecs[track];
            std::vector<float> pcm(static_cast<size_t>(kFactorySampleRate * sound.length));
            double slow = 0.0;
            double fast = 0.0;
            double peak = 0.0;

            for (size_t index = 0; index < pcm.size(); ++index) {
                const double t = static_cast<double>(index) / kFactorySampleRate;
                const double raw = noise(random);
                slow += slowPole * (raw - slow);
                fast += fastPole * (raw - fast);
                const double high = raw - fast;
                const double band = fast - slow;
                const double phase = kTwoPi * sound.hz * t;
                const double body = std::exp(-6.0 * t / sound.length);
                const double strike = std::exp(-t / 0.0045);
                double value = 0.0;

                switch (sound.voice) {
                    case CitrusVoice::drum:
                    case CitrusVoice::zap: {
                        const double bend = (sound.voice == CitrusVoice::zap) ? 0.044 : 0.018;
                        const double swept = phase + kTwoPi * sound.sweep * bend * -std::expm1(-t / bend);
                        value = std::tanh(1.35 * std::sin(swept)
                                          + 0.24 * std::sin(2.0 * swept) * std::exp(-38.0 * t)) * body
                              + sound.air * high * strike;
                        break;
                    }
                    case CitrusVoice::snare:
                        value = (0.40 * std::sin(phase + 0.65 * -std::expm1(-75.0 * t))
                                 + 0.16 * std::sin(1.58 * phase)) * std::exp(-56.0 * t)
                              + sound.air * (band + 0.35 * high) * body;
                        break;
                    case CitrusVoice::clap: {
                        double burst = 0.0;
                        for (const double onset : { 0.0, 0.009, 0.021, 0.035 }) {
                            if (t >= onset) {
                                const double tau = (onset > 0.03) ? 0.034 : 0.0028;
                                burst += std::exp(-(t - onset) / tau);
                            }
                        }
                        value = (band + 0.15 * high) * burst;
                        break;
                    }
                    case CitrusVoice::metal:
                        value = ((0.44 * std::sin(phase) + 0.32 * std::sin(1.51 * phase)
                                  + 0.24 * std::sin(2.037 * phase)) * (1.0 - sound.air)
                                 + sound.air * (high + 0.17 * band)) * body;
                        break;
                    case CitrusVoice::wood:
                        value = (std::sin(phase) + 0.54 * std::sin(1.48 * phase)
                                 + 0.32 * std::sin(2.73 * phase) * std::exp(-45.0 * t)) * body
                              + sound.air * high * strike;
                        break;
                    case CitrusVoice::shaker:
                        value = high * (1.0 - std::exp(-170.0 * t)) * body * (0.78 + 0.22 * std::sin(715.0 * t));
                        break;
                    case CitrusVoice::bass:
                        value = (std::sin(phase) + 0.19 * std::sin(2.0 * phase)
                                 + 0.09 * std::sin(3.0 * phase) * std::exp(-16.0 * t)) * body;
                        break;
                    case CitrusVoice::chord:
                        for (const double ratio : { 1.0, 1.189207, 1.498307 }) {
                            value += (std::sin(ratio * phase)
                                      + 0.33 * std::sin(2.0 * ratio * phase) * std::exp(-24.0 * t)) * body;
                        }
                        break;
                }

                value *= std::min(1.0, t / 0.0007) * std::min(1.0, (sound.length - t) / 0.006);
                pcm[index] = static_cast<float>(value);
                peak = std::max(peak, std::abs(value));
            }

            const float scale = static_cast<float>(sound.level / std::max(0.001, peak));
            for (float& sample : pcm) {
                sample *= scale;
            }
            built[track] = makeSample(sound.name, std::string("[Factory] ") + sound.name, kFactorySampleRate,
                                      { std::move(pcm) });
        }

        return built;
    }();
    return kit;
}

const Kit& legacyKit() {
    static const Kit kit = [] {
        std::mt19937 rng(1337);
        std::uniform_real_distribution<float> noiseDist(-1.0f, 1.0f);

        std::array<std::pair<const char*, std::vector<float>>, kMaxTracks> rawSounds;

        rawSounds[0] = { "808 kick", synthesizeSweptSine(0.45, -7.0f, 48.0f, 160.0f, -35.0f, 1.0f, true) };

        {
            const int len = static_cast<int>(kFactorySampleRate * 0.25);
            std::vector<float> data(static_cast<size_t>(len));
            float phase = 0.0f;
            for (int i = 0; i < len; ++i) {
                const float t = static_cast<float>(i) / kFactorySampleRateF;
                const float envTone = std::exp(-22.0f * t);
                const float envNoise = std::exp(-15.0f * t);
                const float freq = 180.0f + 120.0f * std::exp(-40.0f * t);
                phase += kTwoPi * freq / kFactorySampleRateF;
                if (phase >= kTwoPi) phase -= kTwoPi;
                const float tone = std::sin(phase) * envTone * 0.5f;
                const float noise = noiseDist(rng) * envNoise * 0.5f;
                data[static_cast<size_t>(i)] = tone + noise;
            }
            rawSounds[1] = { "Snare", std::move(data) };
        }

        {
            const int len = static_cast<int>(kFactorySampleRate * 0.3);
            std::vector<float> data(static_cast<size_t>(len), 0.0f);
            for (int burst = 0; burst < 3; ++burst) {
                const int offset = burst * static_cast<int>(kFactorySampleRate * 0.012);
                for (int i = 0; i < len - offset; ++i) {
                    const float t = static_cast<float>(i) / kFactorySampleRateF;
                    const float env = std::exp(-30.0f * t);
                    data[static_cast<size_t>(offset + i)] += noiseDist(rng) * env * 0.35f;
                }
            }
            rawSounds[2] = { "Clap", std::move(data) };
        }

        rawSounds[3] = { "Closed hat", synthesizeLegacyHighpassNoise(0.06, -60.0f, 1.0f, 0.7f, rng, noiseDist) };
        rawSounds[4] = { "Open hat", synthesizeLegacyHighpassNoise(0.35, -9.0f, 1.0f, 0.6f, rng, noiseDist) };

        {
            const int len = static_cast<int>(kFactorySampleRate * 0.08);
            std::vector<float> data(static_cast<size_t>(len));
            float phase = 0.0f;
            for (int i = 0; i < len; ++i) {
                const float t = static_cast<float>(i) / kFactorySampleRateF;
                const float env = std::exp(-50.0f * t);
                phase += kTwoPi * 420.0f / kFactorySampleRateF;
                data[static_cast<size_t>(i)] = (std::sin(phase) + 0.3f * noiseDist(rng)) * env * 0.8f;
            }
            rawSounds[5] = { "Rimshot", std::move(data) };
        }

        rawSounds[6] = { "Low tom", synthesizeSweptSine(0.4, -8.0f, 65.0f, 70.0f, -25.0f, 0.85f, false) };
        rawSounds[7] = { "High tom", synthesizeSweptSine(0.35, -10.0f, 110.0f, 90.0f, -25.0f, 0.85f, false) };

        {
            const int len = static_cast<int>(kFactorySampleRate * 0.1);
            std::vector<float> data(static_cast<size_t>(len));
            for (int i = 0; i < len; ++i) {
                const float t = static_cast<float>(i) / kFactorySampleRateF;
                const float env = std::exp(-35.0f * t);
                data[static_cast<size_t>(i)] = noiseDist(rng) * env * 0.5f;
            }
            rawSounds[8] = { "Shaker", std::move(data) };
        }

        {
            const int len = static_cast<int>(kFactorySampleRate * 0.6);
            std::vector<float> data(static_cast<size_t>(len));
            float phase = 0.0f;
            for (int i = 0; i < len; ++i) {
                const float t = static_cast<float>(i) / kFactorySampleRateF;
                const float env = std::exp(-3.5f * t);
                phase += kTwoPi * 43.65f / kFactorySampleRateF;
                if (phase >= kTwoPi) phase -= kTwoPi;
                data[static_cast<size_t>(i)] = std::sin(phase) * env * 0.9f;
            }
            rawSounds[9] = { "Sub bass F1", std::move(data) };
        }

        {
            const int len = static_cast<int>(kFactorySampleRate * 0.2);
            std::vector<float> data(static_cast<size_t>(len));
            float p1 = 0.0f;
            float p2 = 0.0f;
            for (int i = 0; i < len; ++i) {
                const float t = static_cast<float>(i) / kFactorySampleRateF;
                const float env = std::exp(-15.0f * t);
                p1 += kTwoPi * 540.0f / kFactorySampleRateF;
                p2 += kTwoPi * 800.0f / kFactorySampleRateF;
                const float s1 = std::sin(p1);
                const float s2 = std::sin(p2);
                const float square1 = (s1 > 0.0f) ? 1.0f : -1.0f;
                const float square2 = (s2 > 0.0f) ? 1.0f : -1.0f;
                data[static_cast<size_t>(i)] = (square1 + square2) * 0.35f * env;
            }
            rawSounds[10] = { "Cowbell", std::move(data) };
        }

        {
            const int len = static_cast<int>(kFactorySampleRate * 0.3);
            std::vector<float> data(static_cast<size_t>(len));
            float p1 = 0.0f;
            float p2 = 0.0f;
            for (int i = 0; i < len; ++i) {
                const float t = static_cast<float>(i) / kFactorySampleRateF;
                const float env = std::exp(-11.0f * t);
                p1 += kTwoPi * 220.0f / kFactorySampleRateF;
                p2 += kTwoPi * 220.7f / kFactorySampleRateF;
                data[static_cast<size_t>(i)] = (std::sin(p1) + 0.6f * std::sin(p2)) * env * 0.5f;
            }
            rawSounds[11] = { "Stab A3", std::move(data) };
        }

        rawSounds[12] = { "Perc E4", synthesizeSweptSine(0.12, -35.0f, 329.6f, 300.0f, -60.0f, 0.8f, false) };

        {
            const int len = static_cast<int>(kFactorySampleRate * 0.25);
            std::vector<float> data(static_cast<size_t>(len));
            float p1 = 0.0f;
            float p2 = 0.0f;
            for (int i = 0; i < len; ++i) {
                const float t = static_cast<float>(i) / kFactorySampleRateF;
                const float env = std::exp(-18.0f * t);
                p1 += kTwoPi * 1150.0f / kFactorySampleRateF;
                p2 += kTwoPi * 1740.0f / kFactorySampleRateF;
                data[static_cast<size_t>(i)] = (std::sin(p1) * std::sin(p2) + 0.2f * noiseDist(rng)) * env * 0.6f;
            }
            rawSounds[13] = { "Metal hit", std::move(data) };
        }

        rawSounds[14] = { "Zap", synthesizeSweptSine(0.15, -25.0f, 120.0f, 1400.0f, -40.0f, 0.85f, false) };
        rawSounds[15] = { "Crash", synthesizeLegacyHighpassNoise(0.7, -4.5f, 0.8f, 0.45f, rng, noiseDist) };

        Kit built {};
        for (size_t track = 0; track < kMaxTracks; ++track) {
            const char* name = rawSounds[track].first;
            built[track] = makeSample(name, std::string("[Factory] ") + name, kFactorySampleRate,
                                      { std::move(rawSounds[track].second) });
        }
        return built;
    }();
    return kit;
}

} // namespace openfruit::engine
