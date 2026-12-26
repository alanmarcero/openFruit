/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "PatchBankManager.h"
#include "SuiteToolbar.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <array>
#include <functional>
#include <ranges>
#include <vector>

namespace suite
{

// Unified 3-pane Commercial Patch & Bank Browser overlay/drawer.
// Left: All/Favorites/Recents + Banks (drag-reorder via Move Up/Down & drag) + Cartridges + Playlists.
// Center: Multi-axis Search + Category + Style Tags + ★ Favs + Hide Dups + Auto-Audition + Patch List.
// Right: Metadata Inspector (Author, Notes, Tags) + Full CRUD (Save, Save As, Revert, Init, Mutate,
//        Copy/Paste Patch, Set Default, Import/Export .syx/.mid/.fxp/.zip).
class PatchBrowserComponent final : public juce::Component,
                                    private juce::ListBoxModel
{
public:
    struct Callbacks
    {
        std::function<void(const PatchRecord &)> onLoadPatch;
        std::function<void()> onAutoAudition;
        std::function<void(const juce::String &name, const juce::String &category)> onSavePatch;
        std::function<void(const juce::String &name, const juce::String &category)> onSavePatchAs;
        std::function<void()> onRevertPatch;
        std::function<void()> onInitPatch;
        std::function<void(float amount01)> onMutatePatch;
        std::function<void()> onCopyPatch;
        std::function<void()> onPastePatch;
        std::function<void()> onImportFiles;
        std::function<void()> onExportSyx;
        std::function<void()> onExportZip;
        std::function<void(const juce::String &bankName)> onCreateUserBank;
        std::function<void(const juce::String &bankId, const juce::String &newName)> onRenameUserBank;
        std::function<void(const juce::String &bankId)> onDuplicateUserBank;
        std::function<void(const juce::String &bankId)> onDeleteUserBank;
        std::function<void(const juce::String &slotId)> onLoadCartridge;
        std::function<void()> onClose;
    };

    PatchBrowserComponent(PatchBankManager &manager, Callbacks cb)
        : manager_(manager), cb_(std::move(cb))
    {
        setTitle("Patch and Bank Browser");
        setDescription("Browse, search, favorite, tag, organize, import, and export instrument patches and banks");

        addAndMakeVisible(closeBtn_);
        closeBtn_.setButtonText("Close");
        closeBtn_.setTitle("Close");
        closeBtn_.setTooltip("Close the Patch and Bank Browser");
        closeBtn_.onClick = [this]() {
            setVisible(false);
            if (cb_.onClose)
                cb_.onClose();
        };

        // Search & Filter controls
        searchBox_.setTitle("Search patches");
        searchBox_.setTooltip("Filter patches by name, tag, author, or notes");
        searchBox_.setTextToShowWhenEmpty("Search name, tag, author, notes...", juce::Colours::grey);
        searchBox_.onTextChange = [this]() {
            filter_.searchText = searchBox_.getText();
            refreshFilteredList();
        };
        searchBox_.onEscapeKey = [this]() {
            if (clearSearchIfNotEmpty())
                return;
            closeBtn_.onClick();
        };
        addAndMakeVisible(searchBox_);

        int cid = 1;
        for (const auto &cat : standardCategories())
            catBox_.addItem(cat, cid++);
        catBox_.setSelectedId(1, juce::dontSendNotification);
        catBox_.setTitle("Category filter");
        catBox_.setTooltip("Filter patches by category");
        catBox_.onChange = [this]() {
            filter_.category = catBox_.getText();
            refreshFilteredList();
        };
        addAndMakeVisible(catBox_);

        tagBox_.addItem("All Tags", 1);
        int tid = 2;
        for (const auto &tag : standardStyleTags())
            tagBox_.addItem(tag, tid++);
        tagBox_.setSelectedId(1, juce::dontSendNotification);
        tagBox_.setTitle("Style tag filter");
        tagBox_.setTooltip("Filter patches by style tag");
        tagBox_.onChange = [this]() {
            filter_.requiredTags.clear();
            if (tagBox_.getSelectedId() > 1)
                filter_.requiredTags.add(tagBox_.getText());
            refreshFilteredList();
        };
        addAndMakeVisible(tagBox_);

        favOnlyBtn_.setButtonText("Favs Only");
        favOnlyBtn_.setTitle("Favorites only");
        favOnlyBtn_.setTooltip("Show only starred favorite patches");
        favOnlyBtn_.setClickingTogglesState(true);
        favOnlyBtn_.onClick = [this]() {
            filter_.favoritesOnly = favOnlyBtn_.getToggleState();
            refreshFilteredList();
        };
        addAndMakeVisible(favOnlyBtn_);

        hideDupBtn_.setButtonText("Hide Dups");
        hideDupBtn_.setTitle("Hide duplicates");
        hideDupBtn_.setTooltip("Hide duplicate patches across banks");
        hideDupBtn_.setClickingTogglesState(true);
        hideDupBtn_.onClick = [this]() {
            filter_.hideDuplicates = hideDupBtn_.getToggleState();
            refreshFilteredList();
        };
        addAndMakeVisible(hideDupBtn_);

        auditionBtn_.setButtonText("Auto-Audition");
        auditionBtn_.setTitle("Auto-Audition");
        auditionBtn_.setTooltip("Trigger an audition note automatically when selecting a patch");
        auditionBtn_.setClickingTogglesState(true);
        addAndMakeVisible(auditionBtn_);

        // Left pane: Bank & Playlist list
        bankModel_.owner = this;
        bankList_.setModel(&bankModel_);
        bankList_.setRowHeight(24);
        addAndMakeVisible(bankList_);

        bankUpBtn_.setButtonText("Up");
        bankUpBtn_.setTitle("Move bank up");
        bankUpBtn_.setTooltip("Move selected bank up (reorder persisted)");
        bankUpBtn_.onClick = [this]() { reorderSelectedBank(-1); };
        addAndMakeVisible(bankUpBtn_);

        bankDownBtn_.setButtonText("Dn");
        bankDownBtn_.setTitle("Move bank down");
        bankDownBtn_.setTooltip("Move selected bank down (reorder persisted)");
        bankDownBtn_.onClick = [this]() { reorderSelectedBank(1); };
        addAndMakeVisible(bankDownBtn_);

        addBankBtn_.setButtonText("+Bank");
        addBankBtn_.setTitle("New user bank");
        addBankBtn_.setTooltip("Create a new user patch bank");
        addBankBtn_.onClick = [this]() { promptNewBank(); };
        addAndMakeVisible(addBankBtn_);

        addPlaylistBtn_.setButtonText("+List");
        addPlaylistBtn_.setTitle("New playlist");
        addPlaylistBtn_.setTooltip("Create a new stage setlist or playlist");
        addPlaylistBtn_.onClick = [this]() { promptNewPlaylist(); };
        addAndMakeVisible(addPlaylistBtn_);

        // Center pane: Patch list
        patchList_.setModel(this);
        patchList_.setRowHeight(26);
        addAndMakeVisible(patchList_);

        // Right pane: Metadata & Actions
        nameEdit_.setTitle("Patch name");
        nameEdit_.setTooltip("Name for saving or inspecting the selected patch");
        nameEdit_.setTextToShowWhenEmpty("Patch Name", juce::Colours::grey);
        authorEdit_.setTitle("Patch author");
        authorEdit_.setTooltip("Author metadata for the selected patch");
        authorEdit_.setTextToShowWhenEmpty("Author", juce::Colours::grey);
        notesEdit_.setMultiLine(true);
        notesEdit_.setTitle("Patch notes");
        notesEdit_.setTooltip("Notes metadata for the selected patch");
        notesEdit_.setTextToShowWhenEmpty("Notes...", juce::Colours::grey);
        tagsEdit_.setTitle("Patch tags");
        tagsEdit_.setTooltip("Comma-separated style tags for the selected patch");
        tagsEdit_.setTextToShowWhenEmpty("Tags (comma separated: Warm, Poly...)", juce::Colours::grey);
        addAndMakeVisible(nameEdit_);
        addAndMakeVisible(authorEdit_);
        addAndMakeVisible(notesEdit_);
        addAndMakeVisible(tagsEdit_);

        auto wireBtn = [this](juce::TextButton &b, const juce::String &txt, const juce::String &tip, std::function<void()> fn) {
            b.setButtonText(txt);
            b.setTitle(txt);
            b.setTooltip(tip);
            b.onClick = std::move(fn);
            addAndMakeVisible(b);
        };

        wireBtn(saveMetaBtn_, "Save Meta", "Save author, notes, and tags for the selected patch", [this]() { commitInspectorMeta(); });
        wireBtn(favToggleBtn_, "Star Fav", "Toggle favorite star on the selected patch", [this]() { toggleSelectedFavorite(); });
        wireBtn(setDefaultBtn_, "Set Default", "Use the selected patch as the default startup patch", [this]() {
            if (selectedPatch_.uri.isNotEmpty())
                manager_.setDefaultPatchUri(selectedPatch_.uri);
        });
        wireBtn(addToPlBtn_, "+To Setlist", "Add the selected patch to the active stage setlist", [this]() { addSelectedToFirstPlaylist(); });
        wireBtn(saveBtn_, "Save", "Save the current sound into the user bank", [this]() {
            if (cb_.onSavePatch)
                cb_.onSavePatch(nameEdit_.getText().trim(), catBox_.getText());
        });
        wireBtn(saveAsBtn_, "Save As", "Save the current sound as a new user patch", [this]() {
            if (cb_.onSavePatchAs)
                cb_.onSavePatchAs(nameEdit_.getText().trim(), catBox_.getText());
        });
        wireBtn(revertBtn_, "Revert", "Revert unsaved edits back to the stored patch", [this]() { if (cb_.onRevertPatch) cb_.onRevertPatch(); });
        wireBtn(initBtn_, "Init", "Initialize all parameters to a clean starting patch", [this]() { if (cb_.onInitPatch) cb_.onInitPatch(); });
        wireBtn(mutSubtleBtn_, "Mut 10%", "Subtly vary patch parameters by 10%", [this]() { if (cb_.onMutatePatch) cb_.onMutatePatch(0.10f); });
        wireBtn(mutMedBtn_, "Mut 25%", "Moderately vary patch parameters by 25%", [this]() { if (cb_.onMutatePatch) cb_.onMutatePatch(0.25f); });
        wireBtn(mutFullBtn_, "Rand", "Randomize patch parameters", [this]() { if (cb_.onMutatePatch) cb_.onMutatePatch(1.00f); });
        wireBtn(copyBtn_, "Copy", "Copy current patch state to the clipboard", [this]() { if (cb_.onCopyPatch) cb_.onCopyPatch(); });
        wireBtn(pasteBtn_, "Paste", "Paste patch state from the clipboard", [this]() { if (cb_.onPastePatch) cb_.onPastePatch(); });
        wireBtn(importBtn_, "Import", "Import patch or bank files from disk", [this]() { if (cb_.onImportFiles) cb_.onImportFiles(); });
        wireBtn(exportSyxBtn_, "Exp .syx", "Export bank in SysEx format", [this]() { if (cb_.onExportSyx) cb_.onExportSyx(); });
        wireBtn(exportZipBtn_, "Exp .zip", "Export user bank archive (.zip)", [this]() { if (cb_.onExportZip) cb_.onExportZip(); });
        importBtn_.setVisible(static_cast<bool>(cb_.onImportFiles));
        exportSyxBtn_.setVisible(static_cast<bool>(cb_.onExportSyx));
        exportZipBtn_.setVisible(static_cast<bool>(cb_.onExportZip));

        reload();
    }

    void setTheme(const ToolbarTheme &t)
    {
        theme_ = t;
        repaint();
    }

    void setCurrentPatchUri(const juce::String &uri, bool dirty)
    {
        currentUri_ = uri;
        currentDirty_ = dirty;
        patchList_.repaint();
    }

    void reload()
    {
        rebuildBankRows();
        refreshFilteredList();
    }

    bool autoAuditionEnabled() const noexcept { return auditionBtn_.getToggleState(); }

    bool clearSearchIfNotEmpty()
    {
        if (searchBox_.getText().isEmpty())
            return false;
        searchBox_.clear();
        filter_.searchText.clear();
        refreshFilteredList();
        return true;
    }

    bool keyPressed(const juce::KeyPress &key) override
    {
        if (key == juce::KeyPress::escapeKey && clearSearchIfNotEmpty())
            return true;
        return false;
    }

    void paint(juce::Graphics &g) override
    {
        const auto b = getLocalBounds().toFloat();
        g.fillAll(theme_.bg.withAlpha(0.97f));
        g.setColour(theme_.border);
        g.drawRect(b, 1.5f);

        g.setColour(theme_.ink);
        g.setFont(juce::FontOptions(14.0f, juce::Font::bold));
        g.drawText("PATCH & BANK BROWSER", 12, 8, 280, 24, juce::Justification::centredLeft);

        g.setColour(theme_.muted);
        g.setFont(juce::FontOptions(11.0f));
        const juce::String countTxt = juce::String(static_cast<int>(filtered_.size())) + " patches";
        g.drawText(countTxt, 250, 10, 140, 20, juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(10);
        auto header = r.removeFromTop(28);
        closeBtn_.setBounds(header.removeFromRight(68));
        r.removeFromTop(6);

        // Filter bar
        auto filterRow = r.removeFromTop(26);
        constexpr int kFilterControlsWidth = 6 + 110 + 4 + 94 + 4 + 74 + 4 + 78 + 4 + 112;
        const int searchW = std::clamp(filterRow.getWidth() - kFilterControlsWidth,
                                       120, std::max(140, filterRow.getWidth() / 3));
        searchBox_.setBounds(filterRow.removeFromLeft(searchW));
        filterRow.removeFromLeft(6);
        catBox_.setBounds(filterRow.removeFromLeft(110));
        filterRow.removeFromLeft(4);
        tagBox_.setBounds(filterRow.removeFromLeft(94));
        filterRow.removeFromLeft(4);
        favOnlyBtn_.setBounds(filterRow.removeFromLeft(74));
        filterRow.removeFromLeft(4);
        hideDupBtn_.setBounds(filterRow.removeFromLeft(78));
        filterRow.removeFromLeft(4);
        auditionBtn_.setBounds(filterRow.removeFromLeft(112));
        r.removeFromTop(8);

        // 3 panes
        const int leftW = std::clamp(r.getWidth() / 4, 150, 220);
        const int rightW = std::clamp(r.getWidth() / 4, 180, 250);
        auto left = r.removeFromLeft(leftW);
        r.removeFromLeft(8);
        auto right = r.removeFromRight(rightW);
        r.removeFromRight(8);
        auto center = r;

        auto leftFoot = left.removeFromBottom(24);
        left.removeFromBottom(4);
        bankList_.setBounds(left);
        const int bw = (leftFoot.getWidth() - 9) / 4;
        bankUpBtn_.setBounds(leftFoot.removeFromLeft(bw));
        leftFoot.removeFromLeft(3);
        bankDownBtn_.setBounds(leftFoot.removeFromLeft(bw));
        leftFoot.removeFromLeft(3);
        addBankBtn_.setBounds(leftFoot.removeFromLeft(bw));
        leftFoot.removeFromLeft(3);
        addPlaylistBtn_.setBounds(leftFoot);

        patchList_.setBounds(center);

        // Right inspector
        nameEdit_.setBounds(right.removeFromTop(24));
        right.removeFromTop(4);
        authorEdit_.setBounds(right.removeFromTop(22));
        right.removeFromTop(4);
        tagsEdit_.setBounds(right.removeFromTop(22));
        right.removeFromTop(4);
        notesEdit_.setBounds(right.removeFromTop(54));
        right.removeFromTop(6);

        auto row2 = [&](juce::Component &a, juce::Component &b) {
            auto row = right.removeFromTop(24);
            const int half = (row.getWidth() - 4) / 2;
            a.setBounds(row.removeFromLeft(half));
            row.removeFromLeft(4);
            b.setBounds(row);
            right.removeFromTop(4);
        };
        auto row3 = [&](juce::Component &a, juce::Component &b, juce::Component &c) {
            auto row = right.removeFromTop(24);
            const int w3 = (row.getWidth() - 8) / 3;
            a.setBounds(row.removeFromLeft(w3));
            row.removeFromLeft(4);
            b.setBounds(row.removeFromLeft(w3));
            row.removeFromLeft(4);
            c.setBounds(row);
            right.removeFromTop(4);
        };

        row2(saveMetaBtn_, favToggleBtn_);
        row2(setDefaultBtn_, addToPlBtn_);
        row2(saveBtn_, saveAsBtn_);
        row2(revertBtn_, initBtn_);
        row3(mutSubtleBtn_, mutMedBtn_, mutFullBtn_);
        row2(copyBtn_, pasteBtn_);
        std::vector<juce::Component *> ioButtons;
        std::ranges::for_each(std::array<juce::Component *, 3>{&importBtn_, &exportSyxBtn_, &exportZipBtn_},
                              [&](juce::Component *btn) {
                                  if (btn->isVisible())
                                      ioButtons.push_back(btn);
                              });
        if (!ioButtons.empty()) {
            auto ioRow = right.removeFromTop(24);
            const int count = static_cast<int>(ioButtons.size());
            const int eachW = (ioRow.getWidth() - 4 * (count - 1)) / count;
            std::ranges::for_each(std::views::iota(0, count), [&](int idx) {
                const bool isLast = idx == count - 1;
                ioButtons[static_cast<size_t>(idx)]->setBounds(isLast ? ioRow : ioRow.removeFromLeft(eachW));
                if (!isLast)
                    ioRow.removeFromLeft(4);
            });
        }
    }

private:
    class PopupGuardButton final : public juce::TextButton
    {
    public:
        using juce::TextButton::TextButton;

        void mouseDown(const juce::MouseEvent &e) override
        {
            popupClick_ = e.mods.isPopupMenu() || e.mods.isAltDown();
            if (popupClick_)
                return;
            juce::TextButton::mouseDown(e);
        }

        void mouseDrag(const juce::MouseEvent &e) override
        {
            if (popupClick_ || e.mods.isPopupMenu() || e.mods.isAltDown())
                return;
            juce::TextButton::mouseDrag(e);
        }

        void mouseUp(const juce::MouseEvent &e) override
        {
            const bool blocked = popupClick_ || e.mods.isPopupMenu() || e.mods.isAltDown();
            popupClick_ = false;
            if (blocked)
                return;
            juce::TextButton::mouseUp(e);
        }

        void mouseDoubleClick(const juce::MouseEvent &e) override
        {
            if (e.mods.isPopupMenu() || e.mods.isAltDown())
                return;
            juce::TextButton::mouseDoubleClick(e);
        }

    private:
        bool popupClick_ = false;
    };
    struct BankNavRow
    {
        enum class Kind { All, Favorites, Recents, Bank, Cartridge, Playlist };
        Kind kind = Kind::All;
        juce::String label;
        juce::String id;
        int bankVecIndex = -1;
    };

    struct BankListModel final : public juce::ListBoxModel
    {
        PatchBrowserComponent *owner = nullptr;

        int getNumRows() override { return owner ? static_cast<int>(owner->bankRows_.size()) : 0; }

        void paintListBoxItem(int row, juce::Graphics &g, int w, int h, bool selected) override
        {
            if (owner == nullptr || row < 0 || row >= static_cast<int>(owner->bankRows_.size()))
                return;
            const auto &item = owner->bankRows_[static_cast<size_t>(row)];
            g.fillAll(selected ? owner->theme_.accent.withAlpha(0.35f) : owner->theme_.surface);
            g.setColour(owner->theme_.ink);
            g.setFont(juce::FontOptions(12.0f, selected ? juce::Font::bold : juce::Font::plain));
            g.drawText(item.label, 8, 0, w - 12, h, juce::Justification::centredLeft, true);
        }

        void selectedRowsChanged(int lastRow) override
        {
            if (owner != nullptr)
                owner->onBankRowSelected(lastRow);
        }

        void listBoxItemDoubleClicked(int row, const juce::MouseEvent &e) override
        {
            if (e.mods.isPopupMenu() || e.mods.isAltDown())
                return;
            if (owner == nullptr || row < 0 || row >= static_cast<int>(owner->bankRows_.size()))
                return;
            const auto &item = owner->bankRows_[static_cast<size_t>(row)];
            if (item.kind == BankNavRow::Kind::Cartridge && owner->cb_.onLoadCartridge)
                owner->cb_.onLoadCartridge(item.id);
        }
    };

    void rebuildBankRows()
    {
        bankRows_.clear();
        bankRows_.push_back({BankNavRow::Kind::All, "All Banks", {}, -1});
        bankRows_.push_back({BankNavRow::Kind::Favorites, "* Favorites", {}, -1});
        bankRows_.push_back({BankNavRow::Kind::Recents, "Recents", {}, -1});

        const auto &banks = manager_.banks();
        for (size_t i = 0; i < banks.size(); ++i) {
            const auto &b = banks[i];
            const juce::String tag = (b.kind == BankKind::User) ? "[U] "
                                   : (b.kind == BankKind::HardwareRom) ? "[ROM] "
                                   : (b.kind == BankKind::Cartridge) ? "[CART] " : "[F] ";
            bankRows_.push_back({
                BankNavRow::Kind::Bank,
                tag + b.name + " (" + juce::String(static_cast<int>(b.patches.size())) + ")",
                b.id,
                static_cast<int>(i)
            });
        }
        for (const auto &c : manager_.cartridgeSlots()) {
            const auto fileLabel = c.loadedPath.isEmpty() ? juce::String("(Empty)") : juce::File(c.loadedPath).getFileName();
            bankRows_.push_back({BankNavRow::Kind::Cartridge, "[SLOT] " + c.label + ": " + fileLabel, c.slotId, -1});
        }
        for (const auto &pl : manager_.playlists()) {
            bankRows_.push_back({
                BankNavRow::Kind::Playlist,
                "[LIST] " + pl.name + " (" + juce::String(static_cast<int>(pl.entries.size())) + ")",
                pl.id,
                -1
            });
        }
        bankList_.updateContent();
    }

    void onBankRowSelected(int row)
    {
        if (row < 0 || row >= static_cast<int>(bankRows_.size()))
            return;
        const auto &item = bankRows_[static_cast<size_t>(row)];
        filter_.bankId.clear();
        filter_.playlistId.clear();
        filter_.recentsOnly = false;
        if (item.kind == BankNavRow::Kind::Favorites) {
            filter_.favoritesOnly = true;
            favOnlyBtn_.setToggleState(true, juce::dontSendNotification);
        } else {
            if (item.kind == BankNavRow::Kind::Recents)
                filter_.recentsOnly = true;
            else if (item.kind == BankNavRow::Kind::Bank)
                filter_.bankId = item.id;
            else if (item.kind == BankNavRow::Kind::Playlist)
                filter_.playlistId = item.id;
        }
        refreshFilteredList();
    }

    void reorderSelectedBank(int delta)
    {
        const int row = bankList_.getSelectedRow();
        if (row < 0 || row >= static_cast<int>(bankRows_.size()))
            return;
        const int idx = bankRows_[static_cast<size_t>(row)].bankVecIndex;
        if (idx < 0)
            return;
        const int nextIdx = idx + delta;
        if (manager_.moveBank(idx, nextIdx)) {
            rebuildBankRows();
            bankList_.selectRow(row + delta);
        }
    }

    void refreshFilteredList()
    {
        filtered_ = manager_.query(filter_);
        patchList_.updateContent();
        patchList_.repaint();
        repaint();
    }

    // Patch ListBoxModel
    int getNumRows() override { return static_cast<int>(filtered_.size()); }

    void paintListBoxItem(int row, juce::Graphics &g, int w, int h, bool selected) override
    {
        if (row < 0 || row >= static_cast<int>(filtered_.size()))
            return;
        const auto &p = filtered_[static_cast<size_t>(row)];
        const bool isCurrent = (p.uri == currentUri_);
        const bool isFav = manager_.isFavorite(p.uri);

        g.fillAll(selected ? theme_.accent.withAlpha(0.35f)
                           : (row % 2 == 0 ? theme_.surface : theme_.bg));
        g.setColour(isFav ? theme_.warn : theme_.muted);
        g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
        g.drawText(isFav ? "*" : ".", 6, 0, 18, h, juce::Justification::centred);

        g.setColour(theme_.ink);
        g.setFont(juce::FontOptions(12.0f, isCurrent ? juce::Font::bold : juce::Font::plain));
        const juce::String disp = (isCurrent && currentDirty_ ? "* " : "") + p.name;
        g.drawText(disp, 26, 0, w - 120, h, juce::Justification::centredLeft, true);

        const auto meta = manager_.metadataFor(p.uri);
        const juce::String cat = meta.customCategory.isNotEmpty() ? meta.customCategory : p.stdCategory;
        g.setColour(theme_.muted);
        g.setFont(juce::FontOptions(10.5f));
        g.drawText(cat, w - 92, 0, 86, h, juce::Justification::centredRight, true);
    }

    void listBoxItemClicked(int row, const juce::MouseEvent &e) override
    {
        if (e.mods.isPopupMenu() || e.mods.isAltDown())
            return;
        if (row < 0 || row >= static_cast<int>(filtered_.size()))
            return;
        selectedPatch_ = filtered_[static_cast<size_t>(row)];
        populateInspector(selectedPatch_);

        // Click on star column (x < 24) toggles favorite directly
        if (e.x < 24) {
            manager_.toggleFavorite(selectedPatch_.uri);
            refreshFilteredList();
            return;
        }
        if (cb_.onLoadPatch)
            cb_.onLoadPatch(selectedPatch_);
        manager_.recordRecent(selectedPatch_.uri);
        if (auditionBtn_.getToggleState() && cb_.onAutoAudition)
            cb_.onAutoAudition();
    }

    void listBoxItemDoubleClicked(int row, const juce::MouseEvent &e) override
    {
        if (e.mods.isPopupMenu() || e.mods.isAltDown())
            return;
        if (row < 0 || row >= static_cast<int>(filtered_.size()))
            return;
        selectedPatch_ = filtered_[static_cast<size_t>(row)];
        if (cb_.onLoadPatch)
            cb_.onLoadPatch(selectedPatch_);
        manager_.recordRecent(selectedPatch_.uri);
        setVisible(false);
        if (cb_.onClose)
            cb_.onClose();
    }

    void populateInspector(const PatchRecord &p)
    {
        const auto meta = manager_.metadataFor(p.uri);
        nameEdit_.setText(p.name, false);
        authorEdit_.setText(meta.author, false);
        notesEdit_.setText(meta.notes, false);
        tagsEdit_.setText(meta.tags.joinIntoString(", "), false);
    }

    void commitInspectorMeta()
    {
        if (selectedPatch_.uri.isEmpty())
            return;
        auto meta = manager_.metadataFor(selectedPatch_.uri);
        meta.author = authorEdit_.getText().trim();
        meta.notes = notesEdit_.getText().trim();
        meta.tags = juce::StringArray::fromTokens(tagsEdit_.getText(), ",", "");
        meta.tags.trim();
        meta.tags.removeEmptyStrings();
        manager_.setMetadata(selectedPatch_.uri, meta);
        refreshFilteredList();
    }

    void toggleSelectedFavorite()
    {
        if (selectedPatch_.uri.isEmpty())
            return;
        manager_.toggleFavorite(selectedPatch_.uri);
        refreshFilteredList();
    }

    void addSelectedToFirstPlaylist()
    {
        if (selectedPatch_.uri.isEmpty())
            return;
        juce::String plId;
        if (manager_.playlists().empty())
            plId = manager_.createPlaylist("Stage Setlist 1");
        else
            plId = manager_.playlists().front().id;
        manager_.addToPlaylist(plId, selectedPatch_.uri, -1);
        rebuildBankRows();
    }

    void promptNewBank()
    {
        if (!cb_.onCreateUserBank)
            return;
        auto *aw = new juce::AlertWindow("New User Bank", "Enter folder name for the new user bank:",
                                         juce::MessageBoxIconType::NoIcon, this);
        aw->addTextEditor("name", "My Bank", "Bank Name:");
        aw->addButton("Create", 1);
        aw->addButton("Cancel", 0);
        aw->enterModalState(true, juce::ModalCallbackFunction::create([aw, safe = juce::Component::SafePointer<PatchBrowserComponent>(this)](int res) {
            if (res == 1 && safe != nullptr && safe->cb_.onCreateUserBank) {
                safe->cb_.onCreateUserBank(aw->getTextEditorContents("name").trim());
                safe->reload();
            }
        }), true);
    }

    void promptNewPlaylist()
    {
        auto *aw = new juce::AlertWindow("New Stage Setlist / Playlist", "Enter playlist name:",
                                         juce::MessageBoxIconType::NoIcon, this);
        aw->addTextEditor("name", "Live Set 1", "Name:");
        aw->addButton("Create", 1);
        aw->addButton("Cancel", 0);
        aw->enterModalState(true, juce::ModalCallbackFunction::create([aw, safe = juce::Component::SafePointer<PatchBrowserComponent>(this)](int res) {
            if (res == 1 && safe != nullptr) {
                safe->manager_.createPlaylist(aw->getTextEditorContents("name").trim());
                safe->rebuildBankRows();
            }
        }), true);
    }

    PatchBankManager &manager_;
    Callbacks cb_;
    ToolbarTheme theme_;
    PatchQueryFilter filter_;
    std::vector<BankNavRow> bankRows_;
    std::vector<PatchRecord> filtered_;
    PatchRecord selectedPatch_;
    juce::String currentUri_;
    bool currentDirty_ = false;

    BankListModel bankModel_;
    juce::ListBox bankList_{"Banks"}, patchList_{"Patches"};
    PopupGuardButton closeBtn_, favOnlyBtn_, hideDupBtn_, auditionBtn_;
    PopupGuardButton bankUpBtn_, bankDownBtn_, addBankBtn_, addPlaylistBtn_;
    juce::TextEditor searchBox_, nameEdit_, authorEdit_, notesEdit_, tagsEdit_;
    juce::ComboBox catBox_, tagBox_;
    PopupGuardButton saveMetaBtn_, favToggleBtn_, setDefaultBtn_, addToPlBtn_;
    PopupGuardButton saveBtn_, saveAsBtn_, revertBtn_, initBtn_;
    PopupGuardButton mutSubtleBtn_, mutMedBtn_, mutFullBtn_;
    PopupGuardButton copyBtn_, pasteBtn_, importBtn_, exportSyxBtn_, exportZipBtn_;
};

} // namespace suite
