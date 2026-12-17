#include "PatternEdits.h"

#include <algorithm>
#include <ranges>

namespace openfruit::plugin {

StepEditAction::StepEditAction(engine::Engine& engine, std::vector<StepChange> changes)
    : engine_(engine), changes_(std::move(changes)) {}

bool StepEditAction::perform() {
    engine_.beginPatternBatch();
    std::ranges::for_each(changes_, [this](const StepChange& change) {
        engine_.setStep(change.track, change.page, change.index, change.after);
    });
    engine_.endPatternBatch();
    return true;
}

bool StepEditAction::undo() {
    engine_.beginPatternBatch();
    std::ranges::for_each(changes_ | std::views::reverse, [this](const StepChange& change) {
        engine_.setStep(change.track, change.page, change.index, change.before);
    });
    engine_.endPatternBatch();
    return true;
}

int StepEditAction::getSizeInUnits() {
    return std::max(1, static_cast<int>(changes_.size()));
}

RowClipboard copyRows(const engine::Engine& engine, engine::Page page, int firstTrack, int count) {
    if (firstTrack < 0 || firstTrack >= engine::kMaxTracks || count <= 0)
        return {};

    const int clampedCount = std::min(count, engine::kMaxTracks - firstTrack);
    RowClipboard rows(static_cast<size_t>(clampedCount));
    for (int row = 0; row < clampedCount; ++row) {
        for (int step = 0; step < engine::kStepsPerPage; ++step)
            rows[static_cast<size_t>(row)][static_cast<size_t>(step)] = engine.step(firstTrack + row, page, step);
    }
    return rows;
}

std::vector<StepChange> rowsCommandChanges(const engine::Engine& engine, engine::Page page,
                                           int firstTrack, int count, RowsCommand command,
                                           const RowClipboard& clipboard) {
    if (firstTrack < 0 || firstTrack >= engine::kMaxTracks || count <= 0)
        return {};

    const int clampedCount = std::min(count, engine::kMaxTracks - firstTrack);
    if (command == RowsCommand::Paste && static_cast<int>(clipboard.size()) != clampedCount)
        return {};

    const auto rows = copyRows(engine, page, firstTrack, clampedCount);
    std::vector<StepChange> changes;
    for (int row = 0; row < clampedCount; ++row) {
        const auto& before = rows[static_cast<size_t>(row)];
        auto after = before;
        if (command == RowsCommand::Paste) {
            std::ranges::transform(clipboard[static_cast<size_t>(row)], after.begin(),
                                   [](const engine::StepData& s) { return engine::sanitized(s); });
        }
        if (command == RowsCommand::Clear)
            after.fill({});
        if (command == RowsCommand::ShiftLeft)
            std::rotate(after.begin(), after.begin() + 1, after.end());
        if (command == RowsCommand::ShiftRight)
            std::rotate(after.rbegin(), after.rbegin() + 1, after.rend());

        for (int step = 0; step < engine::kStepsPerPage; ++step) {
            if (before[static_cast<size_t>(step)] != after[static_cast<size_t>(step)]) {
                changes.push_back({ firstTrack + row, page, step,
                                    before[static_cast<size_t>(step)], after[static_cast<size_t>(step)] });
            }
        }
    }
    return changes;
}

} // namespace openfruit::plugin
