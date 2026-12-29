#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace openfruit::engine::dsp {

// Exponential RC ADSR envelope with slight overshoot/undershoot so finite times hit targets cleanly.
class AdsrEnvelope {
public:
    enum class Stage : uint8_t { Attack = 0, Decay = 1, Sustain = 2, Release = 3 };

    void reset(float attackSec, float decaySec, float sustain, float releaseSec, double sampleRate) noexcept {
        const float safeAttack = std::isfinite(attackSec) ? attackSec : 0.0f;
        const float safeDecay = std::isfinite(decaySec) ? decaySec : 0.0f;
        const float safeSustain = std::isfinite(sustain) ? sustain : 1.0f;
        const float safeRelease = std::isfinite(releaseSec) ? releaseSec : 0.0f;

        const float clampedAttack = std::clamp(safeAttack, 0.0f, 10.0f);
        const float clampedDecay = std::clamp(safeDecay, 0.0f, 10.0f);
        sustainLevel_ = std::clamp(safeSustain, 0.0f, 1.0f);
        const float clampedRelease = std::clamp(safeRelease, 0.0f, 20.0f);

        const double attackSamples = static_cast<double>(clampedAttack) * sampleRate;
        const double decaySamples = static_cast<double>(clampedDecay) * sampleRate;
        const double releaseSamples = static_cast<double>(clampedRelease) * sampleRate;

        attackCoeff_ = 0.0;
        if (attackSamples > 0.5) {
            attackCoeff_ = std::exp(std::log(kAttackOvershoot / (1.0 + kAttackOvershoot)) / attackSamples);
        }
        decayCoeff_ = 0.0;
        if (decaySamples > 0.5) {
            decayCoeff_ = std::exp(std::log(kDecayUndershoot / (1.0 + kDecayUndershoot)) / decaySamples);
        }
        releaseCoeff_ = 0.0;
        if (releaseSamples > 0.5) {
            releaseCoeff_ = std::exp(std::log(kReleaseUndershoot / (1.0 + kReleaseUndershoot)) / releaseSamples);
        }

        stage_ = Stage::Sustain;
        level_ = static_cast<double>(sustainLevel_);
        target_ = level_;
        if (decayCoeff_ > 0.0 && sustainLevel_ < 0.9999f) {
            stage_ = Stage::Decay;
            level_ = 1.0;
            target_ = static_cast<double>(sustainLevel_) - kDecayUndershoot * (1.0 - static_cast<double>(sustainLevel_));
        }
        if (attackCoeff_ > 0.0) {
            stage_ = Stage::Attack;
            level_ = 0.0;
            target_ = 1.0 + kAttackOvershoot;
        }
    }

    void advance() noexcept {
        if (stage_ == Stage::Attack) {
            level_ = target_ + attackCoeff_ * (level_ - target_);
            if (level_ >= 1.0) {
                level_ = 1.0;
                if (decayCoeff_ > 0.0 && sustainLevel_ < 0.9999f) {
                    stage_ = Stage::Decay;
                    target_ = static_cast<double>(sustainLevel_)
                            - kDecayUndershoot * (1.0 - static_cast<double>(sustainLevel_));
                    return;
                }
                stage_ = Stage::Sustain;
                level_ = static_cast<double>(sustainLevel_);
                target_ = level_;
            }
            return;
        }

        if (stage_ == Stage::Decay) {
            level_ = target_ + decayCoeff_ * (level_ - target_);
            if (level_ <= static_cast<double>(sustainLevel_)) {
                level_ = static_cast<double>(sustainLevel_);
                stage_ = Stage::Sustain;
            }
            return;
        }

        if (stage_ == Stage::Release) {
            if (releaseCoeff_ <= 0.0) {
                level_ = 0.0;
                return;
            }
            level_ = target_ + releaseCoeff_ * (level_ - target_);
            if (level_ <= 0.0) {
                level_ = 0.0;
            }
        }
    }

    void startRelease() noexcept {
        stage_ = Stage::Release;
        target_ = -kReleaseUndershoot * level_;
    }

    [[nodiscard]] float level() const noexcept { return static_cast<float>(std::clamp(level_, 0.0, 1.0)); }
    [[nodiscard]] double rawLevel() const noexcept { return level_; }
    [[nodiscard]] bool hasReleaseTail() const noexcept { return releaseCoeff_ > 0.0; }
    [[nodiscard]] bool isReleasing() const noexcept { return stage_ == Stage::Release; }
    [[nodiscard]] bool isConstantSustain() const noexcept { return stage_ == Stage::Sustain; }
    [[nodiscard]] bool isFinished() const noexcept { return stage_ == Stage::Release && level_ <= 0.0; }

private:
    static constexpr double kAttackOvershoot = 0.35;
    static constexpr double kDecayUndershoot = 0.02;
    static constexpr double kReleaseUndershoot = 0.002;

    Stage stage_ = Stage::Sustain;
    double level_ = 1.0;
    double target_ = 1.0;
    double attackCoeff_ = 0.0;
    double decayCoeff_ = 0.0;
    double releaseCoeff_ = 0.0;
    float sustainLevel_ = 1.0f;
};

} // namespace openfruit::engine::dsp
