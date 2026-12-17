#include "AnalysisQueue.h"
#include "AudioDecoder.h"
#include "PitchAnalyzer.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace openfruit::engine {

namespace {

constexpr size_t kBatchSize = 5;
constexpr int64_t kAnalysisDecodeFrames = 65536;

} // namespace

AnalysisQueue::AnalysisQueue(ToneCache& cache)
    : cache_(cache), worker_(&AnalysisQueue::run, this) {}

AnalysisQueue::~AnalysisQueue() {
    stop();
}

void AnalysisQueue::queue(std::vector<std::string> paths, Callback onResult) {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) {
            return;
        }
        ++generation_;
        pending_ = std::move(paths);
        callback_ = std::move(onResult);
    }
    wake_.notify_one();
}

void AnalysisQueue::clear() {
    const std::lock_guard<std::mutex> lock(mutex_);
    ++generation_;
    pending_.clear();
    callback_ = {};
}

void AnalysisQueue::stop() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        ++generation_;
        pending_.clear();
        callback_ = {};
    }
    wake_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

bool AnalysisQueue::isIdle() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return pending_.empty() && !busy_;
}

void AnalysisQueue::run() {
    for (;;) {
        std::vector<std::string> batch;
        Callback callback;
        uint64_t batchGeneration = 0;

        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (pending_.empty()) {
                busy_ = false;
            }
            wake_.wait(lock, [this] {
                return stopping_ || !pending_.empty();
            });

            if (stopping_) {
                busy_ = false;
                return;
            }

            const size_t count = std::min(kBatchSize, pending_.size());
            batch.reserve(count);
            auto splitEnd = pending_.begin() + static_cast<ptrdiff_t>(count);
            std::move(pending_.begin(), splitEnd, std::back_inserter(batch));
            pending_.erase(pending_.begin(), splitEnd);
            callback = callback_;
            batchGeneration = generation_;
            busy_ = true;
        }

        for (const auto& path : batch) {
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                if (stopping_) {
                    busy_ = false;
                    return;
                }
                if (generation_ != batchGeneration) {
                    break;
                }
            }

            const auto stamp = fileStamp(path);
            if (!stamp.has_value()) {
                continue;
            }

            const auto cached = cache_.get(path, *stamp);
            ToneAnalysis result {};
            if (cached.has_value()) {
                result = *cached;
            }
            if (!cached.has_value()) {
                const auto decoded = decodeAudioFile(path, kAnalysisDecodeFrames);
                if (decoded.has_value() && !decoded->channels.empty()) {
                    const auto mono = analysisMono(decoded->channels);
                    result = analyzeTone(mono.data(), static_cast<int64_t>(mono.size()), decoded->sampleRate);
                    result.durationSamples = decoded->totalFrames;
                    if (decoded->sampleRate > 0.0) {
                        result.durationSeconds = static_cast<double>(decoded->totalFrames) / decoded->sampleRate;
                    }
                    cache_.put(path, *stamp, result);
                }
            }

            {
                const std::lock_guard<std::mutex> lock(mutex_);
                if (stopping_) {
                    busy_ = false;
                    return;
                }
                if (generation_ != batchGeneration) {
                    break;
                }
            }

            if (callback) {
                callback(path, result);
            }
        }
    }
}

} // namespace openfruit::engine
