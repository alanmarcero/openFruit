#pragma once

#include "Engine/Engine.h"

#include <juce_data_structures/juce_data_structures.h>

#include <vector>

namespace openfruit::plugin {

struct StepChange {
    int track = 0;
    engine::Page page = engine::Page::A;
    int index = 0;
    engine::StepData before;
    engine::StepData after;
};

// One undoable set of step edits. perform() applies `after`, undo() restores `before`,
// both inside one pattern batch.
class StepEditAction : public juce::UndoableAction {
public:
    StepEditAction(engine::Engine& engine, std::vector<StepChange> changes);
    bool perform() override;
    bool undo() override;
    int getSizeInUnits() override;

private:
    engine::Engine& engine_;
    std::vector<StepChange> changes_;
};

using RowClipboard = std::vector<engine::PageSteps>;

enum class RowsCommand { Paste, Clear, ShiftLeft, ShiftRight };

// Copies `count` rows starting at firstTrack from one page.
[[nodiscard]] RowClipboard copyRows(const engine::Engine& engine, engine::Page page, int firstTrack, int count);

// The changes a row/pattern command would make (empty when nothing changes). Paste needs a
// clipboard with exactly `count` rows. Shifts rotate within the 16 steps.
[[nodiscard]] std::vector<StepChange> rowsCommandChanges(const engine::Engine& engine, engine::Page page,
                                                         int firstTrack, int count, RowsCommand command,
                                                         const RowClipboard& clipboard);

} // namespace openfruit::plugin
