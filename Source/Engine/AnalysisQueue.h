#pragma once

#include "Sample.h"
#include "ToneCache.h"

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace openfruit::engine {

// One background worker that estimates the tone of browsed files. Results come back on the
// worker thread; the caller marshals them to the UI.
class AnalysisQueue {
public:
    using Callback = std::function<void(const std::string& path, const ToneAnalysis& tone)>;

    explicit AnalysisQueue(ToneCache& cache);
    ~AnalysisQueue();

    // Replaces anything still pending.
    void queue(std::vector<std::string> paths, Callback onResult);
    void clear();
    void stop();
    [[nodiscard]] bool isIdle() const;

private:
    void run();

    ToneCache& cache_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::vector<std::string> pending_;
    Callback callback_;
    bool stopping_ = false;
    bool busy_ = false;
    // Bumped by queue(), clear() and stop() so a running batch drops superseded work.
    uint64_t generation_ = 0;
    std::thread worker_;
};

} // namespace openfruit::engine
