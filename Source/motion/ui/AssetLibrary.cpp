#include "AssetLibrary.h"
#include "../search/SearchIndex.h"
#include "../../parser/FileFormatRegistry.h"
#include "SourcePreview.h"
#include "../import/TimedTextFiles.h"
#include "GeneratorIcons.h"
#include "SourceKind.h"
#include "MenuIcons.h"

MotionAssetLibrary::MotionAssetLibrary(motion::Document& document) : document(document), list("Motion assets", this) {
    setName("Asset library");
    list.setComponentID("motion.assets");
    list.setRowHeight(motion::ui::LibraryCard::pitch);
    list.setMultipleSelectionEnabled(false);
    list.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    list.setOutlineThickness(0);
    fades.setBackground(osci::Colours::surface());
    addAndMakeVisible(list);
    list.addMouseListener(this, true);
    status.setJustificationType(juce::Justification::topLeft);
    status.setFont(motion::style::body());
    addAndMakeVisible(status);
    edit.iconSize = motion::style::iconLarge;
    edit.onClick = [this] {
        const auto row = hoveredRow;
        list.selectRow(row);
        editRow(row);
    };
    // Leaving the button off its row hides it with the +.
    edit.addMouseListener(this, false);
    addChildComponent(edit);
    list.getVerticalScrollBar().addListener(this);
    search.setName("Search sources");
    search.setTextToShowWhenEmpty("Search sources", osci::Colours::textMuted());
    search.setFont(motion::style::body());
    motion::style::styleField(search);
    search.onTextChange = [this] { refresh(); };
    search.onEscapeKey = [this] { search.clear(); refresh(); };
    search.onReturnKey = [this] {
        if (searchEverywhere.isVisible() && onSearchEverywhere) { onSearchEverywhere(search.getText().trim()); }
    };
    searchEverywhere.onClick = [this] {
        if (onSearchEverywhere) { onSearchEverywhere(search.getText().trim()); }
    };
    addChildComponent(searchEverywhere);
    addAndMakeVisible(search);
    rename.setName("Rename source");
    rename.setFont(motion::style::body());
    motion::style::styleField(rename);
    rename.onReturnKey = [this] { finishRename(true); };
    rename.onEscapeKey = [this] { finishRename(false); };
    rename.onFocusLost = [this] { finishRename(true); };
    addChildComponent(rename);
    updateStatus();
    refresh();
}

void MotionAssetLibrary::updateLiveStatus() {
    const auto row = list.getSelectedRow();
    if (validAssetRow(row) && assets[static_cast<std::size_t>(row)]->liveIdentity != nullptr) { updateStatus(); list.repaint(); }
}

void MotionAssetLibrary::refresh() {
    builtFrom = shownInputs();
    const auto selectedId = assetId(list.getSelectedRow());
    // A search field only once there is more than the list shows at once.
    if (wantsSearch() != search.isVisible()) { resized(); }
    const auto filter = search.getText().trim();
    assets.clear();
    definitions.clear();
    for (const auto& asset : document.project().assets) {
        // Matched as search matches: another word for it, or a near miss.
        if (asset != nullptr && (filter.isEmpty() || motion::search::Index::matches(filter, asset->name))) { assets.push_back(asset); }
    }
    for (const auto& definition : document.mainProject().definitions) {
        if (definition != nullptr && (filter.isEmpty() || motion::search::Index::matches(filter, juce::String(definition->name)))) { definitions.push_back(definition); }
    }
    std::erase_if(thumbnails, [&](const Thumbnail& thumbnail) {
        return std::none_of(document.project().assets.begin(), document.project().assets.end(), [&](const auto& asset) { return asset != nullptr && asset->source == thumbnail.source; });
    });
    list.updateContent();
    list.deselectAllRows();
    selectAsset(selectedId);
    // Nothing here: search the rest.
    const auto nothing = filter.isNotEmpty() && assets.empty() && definitions.empty();
    searchEverywhere.setQuery(filter);
    if (nothing != searchEverywhere.isVisible()) {
        searchEverywhere.setVisible(nothing);
        resized();
    }
    repaint();
}

void MotionAssetLibrary::selectAsset(motion::Id id) {
    for (std::size_t row = 0; row < assets.size() + definitions.size(); ++row) {
        if (assetId(static_cast<int>(row)) == id) {
            list.selectRow(static_cast<int>(row));
            return;
        }
    }
    // Not listed (or nothing): no row stays lit as though it were.
    list.deselectAllRows();
}

void MotionAssetLibrary::revealAsset(motion::Id id) {
    for (std::size_t row = 0; row < assets.size() + definitions.size(); ++row) {
        if (assetId(static_cast<int>(row)) == id) {
            list.selectRow(static_cast<int>(row), true);
            osci::RevealOptions options;
            options.colour = motion::style::accent();
            osci::revealRow(list, static_cast<int>(row), options);
            return;
        }
    }
}

void MotionAssetLibrary::updateStatus() {
    status.setColour(juce::Label::textColourId, osci::Colours::text().withAlpha(0.6f));
    const auto row = list.getSelectedRow();
    // Only say something the row does not already show.
    juce::String help;
    if (validAssetRow(row) && assets[static_cast<std::size_t>(row)]->liveIdentity != nullptr && liveStatus) { help = liveStatus(assetId(row)); }
    if (definitionRow(row) && !document.canReferenceComposition(assetId(row))) { help = "It contains the composition you're editing, so it can't go inside it."; }
    status.setText(help, juce::dontSendNotification);
    // Laid out once the event that changed it is over: resizing the list
    // rebuilds its rows, and a click on one is still being handled.
    triggerAsyncUpdate();
}

void MotionAssetLibrary::handleAsyncUpdate() {
    resized();
}

juce::String MotionAssetLibrary::getTooltipForRow(int row) {
    if (definitionRow(row) && !document.canReferenceComposition(assetId(row))) { return "Open it to edit it; it can't go inside the composition you're editing"; }
    const auto position = list.getRowPosition(row, true);
    const auto at = list.getMouseXYRelative() - position.getPosition();
    if (addable(row) && addArea(position.getWidth(), position.getHeight()).contains(at)) { return "Add to the timeline at the playhead"; }
    if (validAssetRow(row) && assets[static_cast<std::size_t>(row)]->unprepared.isNotEmpty()) { return assets[static_cast<std::size_t>(row)]->unprepared; }
    // Over a linked source's badge: where its file is.
    if (validAssetRow(row) && assets[static_cast<std::size_t>(row)]->isLinked()) {
        if (linkBadge(position.getWidth(), position.getHeight()).expanded(2).contains(at.toFloat())) {
            return "Linked from disk, not kept in the project: " + assets[static_cast<std::size_t>(row)]->linked.getFullPathName();
        }
    }
    return {};
}

bool MotionAssetLibrary::wantsSearch() const {
    // Kept while it filters or is typed in, so filtering can't hide it.
    if (search.getText().isNotEmpty() || search.hasKeyboardFocus(false)) { return true; }
    const auto rows = static_cast<int>(document.project().assets.size() + document.mainProject().definitions.size());
    // The list's room without the field: the panel less what sits at its foot.
    const auto room = getHeight() - status.getHeight();
    return rows * list.getRowHeight() > room;
}

void MotionAssetLibrary::resized() {
    auto area = getLocalBounds();
    search.setVisible(wantsSearch());
    if (search.isVisible()) {
        // Lined up with Add source above it and the rows below.
        search.setBounds(area.removeFromTop(motion::style::controlHeight).reduced(4, 0));
        area.removeFromTop(motion::style::gap);
    }
    const auto row = list.getSelectedRow();
    const bool live = validAssetRow(row) && assets[static_cast<std::size_t>(row)]->liveIdentity != nullptr;
    // The status line takes room only when it has something to say.
    const auto statusHeight = status.getText().isEmpty() ? 0 : live ? 48 : 52;
    status.setBounds(area.removeFromBottom(statusHeight).reduced(6, statusHeight > 0 ? 4 : 0));
    list.setBounds(area);
    // Under the words saying nothing matches.
    const auto width = searchEverywhere.idealWidth(area.getWidth() - 16);
    searchEverywhere.setBounds(area.withSizeKeepingCentre(width, motion::style::controlHeight).translated(0, 22));
    placeEdit();
}

// Words and code mend where they're edited, not by another file.
static bool written(const motion::Asset& asset) { return asset.extension.equalsIgnoreCase(".txt") || asset.extension.equalsIgnoreCase(".lua") || asset.extension == motion::timedtext::extension; }

juce::String MotionAssetLibrary::editLabel(int row) const {
    if (definitionRow(row)) { return "Open composition"; }
    if (!validAssetRow(row)) { return {}; }
    const auto& asset = *assets[static_cast<std::size_t>(row)];
    const auto extension = asset.extension.toLowerCase();
    if (asset.missing) { return "Find its file..."; }
    if (asset.unprepared.isNotEmpty() && !written(asset)) { return osci::files::isVideo(asset.extension) ? "Prepare it..." : "Find its file..."; }
    if (extension == ".txt") { return "Edit text..."; }
    if (extension == motion::timedtext::extension) { return "Edit lyrics..."; }
    if (extension == ".lua") { return "Edit Lua..."; }
    if (motion::ui::isDrawing(asset)) { return "Edit drawing..."; }
    return {};
}

void MotionAssetLibrary::editRow(int row) {
    if (definitionRow(row)) {
        if (onOpenComposition) { onOpenComposition(assetId(row)); }
        return;
    }
    if (!validAssetRow(row)) { return; }
    const auto& asset = *assets[static_cast<std::size_t>(row)];
    const auto stuck = asset.unprepared.isNotEmpty() && !written(asset), video = osci::files::isVideo(asset.extension);
    if (asset.missing || (stuck && !video)) {
        if (onReplace) { onReplace(assetId(row)); }
    } else if (stuck) {
        if (onPrepare) { onPrepare(assetId(row)); }
    } else if (motion::ui::isDrawing(asset)) {
        if (onEditDrawing) { onEditDrawing(assetId(row)); }
    } else if (onBake) {
        onBake(assetId(row));
    }
}

// Over the hovered row's end, beside the +, while that row is in view.
void MotionAssetLibrary::placeEdit() {
    const auto row = hoveredRow;
    const auto label = editLabel(row);
    auto bounds = label.isEmpty() ? juce::Rectangle<int>() : list.getRowPosition(row, true).translated(list.getX(), list.getY());
    const auto inView = !bounds.isEmpty() && list.getBounds().contains(bounds.getCentre());
    edit.setVisible(inView);
    if (!inView) { return; }
    edit.setName(label);
    edit.setTitle(label);
    edit.setTooltip(label.trimCharactersAtEnd("."));
    edit.setBounds(bounds.getRight() - 4 - 64, bounds.getCentreY() - 14, 28, 28);
    edit.toFront(false);
}

// An empty list says where sources come from (the search field hides
// then); a search that finds nothing says so.
void MotionAssetLibrary::paint(juce::Graphics& graphics) {
    if (!assets.empty() || !definitions.empty() || expecting) { return; }
    const auto filter = search.getText().trim();
    if (filter.isEmpty()) {
        graphics.setColour(osci::Colours::textMuted());
        graphics.setFont(motion::style::caption());
        graphics.drawFittedText("Drop files here", list.getBounds().reduced(12), juce::Justification::centred, 2);
        return;
    }
    graphics.setColour(osci::Colours::text().withAlpha(0.6f));
    graphics.setFont(motion::style::body());
    graphics.drawFittedText("No sources match " + juce::String::fromUTF8("\xe2\x80\x9c") + filter + juce::String::fromUTF8("\xe2\x80\x9d"), list.getBounds().reduced(12).translated(0, -16), juce::Justification::centred, 3);
}

void MotionAssetLibrary::selectedRowsChanged(int row) {
    updateStatus();
    juce::ignoreUnused(row);
    list.repaint();
}

bool MotionAssetLibrary::modelRow(int row) const {
    return validAssetRow(row) && motion::ui::isModel(*assets[static_cast<std::size_t>(row)]);
}

juce::String MotionAssetLibrary::getNameForRow(int row) {
    return definitionRow(row) ? definitions[static_cast<std::size_t>(row) - assets.size()]->name
        : validAssetRow(row) ? assets[static_cast<std::size_t>(row)]->name : juce::String();
}

// A row's card: the source's picture (a linked file's badge in its corner),
// its name and what the picture and name don't already say; on the row
// under the pointer, a + that adds it at the playhead, its edit button
// (the library's own, laid over it) beside that.
class MotionAssetLibrary::SourceCard final : public motion::ui::LibraryCard {
public:
    explicit SourceCard(MotionAssetLibrary& library) : owner(library) {
        setMargin(rowMargin());
        // The row under it takes the pointer, and is what screen readers read.
        setInterceptsMouseClicks(false, false);
        setAccessible(false);
    }
    void show(int newRow, bool selected) {
        if (row != newRow) {
            row = newRow;
            repaint();
        }
        setSelected(selected);
        setHovered(row == owner.hoveredRow);
        const auto [caption, colour] = owner.captionFor(row);
        // The name as the timeline and renaming show it, file extension and all.
        setText(owner.getNameForRow(row), caption, colour);
    }
    int row = -1;

private:
    void paintPicture(juce::Graphics& g, juce::Rectangle<float> well, float) override { owner.paintThumbnail(g, row, well); }
    int textClearance() const override {
        if (row != owner.hoveredRow) { return 0; }
        // The edit button covers the hovered row's end, and the + its very end.
        if (owner.editLabel(row).isNotEmpty()) { return 72; }
        return owner.addable(row) ? getWidth() - addArea(getWidth(), getHeight()).getX() + 4 : 0;
    }
    void paintOver(juce::Graphics& g, float) override {
        // A file linked rather than held: a link in the picture's corner.
        if (owner.validAssetRow(row) && owner.assets[static_cast<std::size_t>(row)]->isLinked()) {
            const auto badge = linkBadge(getWidth(), getHeight());
            g.setColour(osci::Colours::surface());
            g.fillEllipse(badge.expanded(1));
            // A badge's glyph, smaller than any button's.
            motion::icons::draw(g, motion::icons::Icon::link, badge, osci::Colours::text().withAlpha(.8f), 12.0f);
        }
        if (row == owner.hoveredRow && owner.addable(row)) {
            // Drawn as the edit button beside it is drawn when hovered.
            const auto add = addArea(getWidth(), getHeight()).toFloat();
            g.setColour(motion::style::hoverFill());
            g.fillRoundedRectangle(add.reduced(1.0f), motion::style::radiusControl);
            motion::icons::draw(g, motion::icons::Icon::add, add, osci::Colours::text().withAlpha(.72f), motion::style::iconLarge);
        }
    }
    MotionAssetLibrary& owner;
};

juce::Component* MotionAssetLibrary::refreshComponentForRow(int row, bool selected, juce::Component* existing) {
    if (!validRow(row)) {
        delete existing;
        return nullptr;
    }
    auto* card = dynamic_cast<SourceCard*>(existing);
    if (card == nullptr) {
        delete existing;
        card = new SourceCard(*this);
    }
    card->show(row, selected);
    return card;
}

std::pair<juce::String, juce::Colour> MotionAssetLibrary::captionFor(int row) const {
    // Only what the picture and the name don't already say.
    juce::StringArray detail;
    auto colour = osci::Colours::text().withAlpha(0.55f);
    if (definitionRow(row)) {
        const auto& definition = *definitions[static_cast<std::size_t>(row) - assets.size()];
        const auto clip = motion::Document::makeCompositionClip(0, definition, 0);
        detail.add("Composition");
        detail.add(juce::String(clip.duration, 1) + " s");
    } else if (validAssetRow(row)) {
        const auto& asset = *assets[static_cast<std::size_t>(row)];
        // A generator's picture shows what it is.
        const auto kind = motion::generatorOf(asset) != nullptr ? juce::String() : motion::ui::sourceKind(asset);
        if (kind.isNotEmpty() && !kind.equalsIgnoreCase(asset.name)) { detail.add(kind); }
        // Which camera a webcam draws.
        const auto sender = motion::texture::isWebcam(asset.extension) ? motion::texture::decode(asset.data) : std::nullopt;
        if (sender.has_value()) { detail.add(sender->name); }
        const auto input = motion::livesound::isSource(asset.extension) ? motion::livesound::decode(asset.data) : std::nullopt;
        if (input.has_value()) { detail.add(input->name); }
        // A model kept at its file's size says so (its settings say how
        // much fitting it would scale it).
        if (asset.originalSize && modelRow(row)) { detail.add("unscaled"); }
        // Animated sources say how long they run.
        if (asset.lyrics != nullptr) {
            const auto lines = static_cast<juce::int64>(asset.lyrics->lines.size());
            detail.add(juce::String(lines) + (lines == 1 ? " line" : " lines"));
        } else if (asset.source != nullptr && (asset.source->frameCount() > 1 || asset.extension.equalsIgnoreCase(".blender-capture"))) {
            detail.add(juce::String(asset.source->duration(), 1) + " s");
        }
        // Its linked file wasn't found, or changed: its edit button finds it again.
        if (asset.missing) {
            detail.clearQuick();
            detail.add(asset.linked.existsAsFile() ? "File changed" : "File missing");
            colour = motion::style::error();
        } else if (asset.unprepared.isNotEmpty()) {
            detail.clearQuick();
            detail.add("Not prepared");
            colour = motion::style::error();
        }
    }
    return {detail.joinIntoString(motion::style::dot()), colour};
}

juce::Path MotionAssetLibrary::traceThumbnail(const motion::Asset& asset) {
    // A generator shows its picture, a solid turned to show its sides.
    if (const auto* generator = motion::generatorOf(asset)) { return motion::ui::generatorPicture(*generator, 1, 0); }
    // Enough samples for text's many small outlines; traced once per source.
    if (asset.source == nullptr || asset.source->frameCount() == 0) { return {}; }
    // Partway through, or the frame nearest that with something to show.
    const auto count = asset.source->frameCount();
    // Of lyrics, their first line.
    if (asset.lyrics != nullptr) { return motion::ui::traceSource(*asset.source, asset.source->frameIndex(asset.lyrics->lines.front().start + 1.0e-4), 2000); }
    auto frame = count / 2;
    const auto* points = asset.source->pointFrames();
    if (points != nullptr && points->isStreamed()) {
        // A long video is traced as it's needed, from the start: a second in.
        frame = std::min(frame, static_cast<std::size_t>(points->frameRate()));
        return motion::ui::traceSource(*asset.source, frame, 2000);
    }
    for (std::size_t away = 0; away <= count / 2; ++away) {
        const auto shows = [&](std::size_t at) {
            const auto* drawing = at < count ? asset.source->drawingAt(at) : nullptr;
            return drawing != nullptr && !drawing->empty();
        };
        if (shows(count / 2 + away)) { frame = count / 2 + away; break; }
        if (shows(count / 2 - away)) { frame = count / 2 - away; break; }
    }
    return motion::ui::traceSource(*asset.source, frame, 2000);
}

void MotionAssetLibrary::paintThumbnail(juce::Graphics& graphics, int row, juce::Rectangle<float> well) const {
    if (!validRow(row)) { return; }
    const auto area = well.reduced(4);
    graphics.setColour(motion::style::key().withAlpha(.85f));
    if (definitionRow(row)) {
        // A composition: stacked layers.
        for (int layer = 0; layer < 3; ++layer) {
            graphics.drawRoundedRectangle(area.withHeight(area.getHeight() * .3f).translated(0, area.getHeight() * .35f * static_cast<float>(layer)), 1.5f, 1.0f);
        }
        return;
    }
    const auto& asset = *assets[static_cast<std::size_t>(row)];
    if (asset.audio != nullptr && asset.liveIdentity == nullptr) {
        graphics.setColour(motion::style::waveform().withAlpha(.6f));
        const auto columns = static_cast<int>(area.getWidth());
        for (int x = 0; x < columns; ++x) {
            const auto from = asset.audio->duration() * x / columns, to = asset.audio->duration() * (x + 1) / columns;
            const auto peak = asset.audio->querySeconds(0, from, to);
            const auto high = std::clamp(peak.maximum, -1.0f, 1.0f), low = std::clamp(peak.minimum, -1.0f, 1.0f);
            graphics.drawVerticalLine(juce::roundToInt(area.getX()) + x, area.getCentreY() - high * area.getHeight() * .4f, area.getCentreY() - low * area.getHeight() * .4f + 1);
        }
        return;
    }
    // A live source has no frames of its own to picture: what kind it is.
    if (asset.liveIdentity != nullptr) {
        namespace icons = motion::ui::menu_icons;
        const auto glyph = motion::texture::isWebcam(asset.extension) ? icons::glyph::webcam() : motion::livesound::isSource(asset.extension) ? icons::glyph::microphone() : motion::texture::isSource(asset.extension) ? icons::glyph::screen() : icons::glyph::live();
        graphics.setColour(motion::style::key().withAlpha(.85f));
        graphics.strokePath(glyph, juce::PathStrokeType(1.4f), glyph.getTransformToScaleToFit(area.reduced(5), true));
        return;
    }
    // Traced once per source (a unit-square path), then scaled to the row.
    auto found = std::find_if(thumbnails.begin(), thumbnails.end(), [&](const Thumbnail& thumbnail) { return thumbnail.source == asset.source; });
    if (found == thumbnails.end()) {
        const auto lateBefore = motion::PreparedPointFrames::late();
        auto traced = traceThumbnail(asset);
        // A video's frame still being traced: tried again until it's here.
        if (motion::PreparedPointFrames::late() != lateBefore) {
            juce::Timer::callAfterDelay(200, [library = juce::Component::SafePointer<juce::Component>(const_cast<juce::ListBox*>(&list))] {
                if (library != nullptr) { library->repaint(); }
            });
            return;
        }
        thumbnails.push_back({asset.source, std::move(traced)});
        found = std::prev(thumbnails.end());
    }
    auto path = found->path;
    path.applyTransform(juce::AffineTransform::scale(area.getWidth(), area.getHeight()).translated(area.getX(), area.getY()));
    graphics.strokePath(path, juce::PathStrokeType(1.0f));
}

// The + under the pointer is a button: it points. The rest of a row is a
// card to drag.
void MotionAssetLibrary::mouseMove(const juce::MouseEvent& event) {
    hover(event.getEventRelativeTo(&list).getPosition());
    auto* under = event.eventComponent;
    if (under == nullptr || !list.isParentOf(under)) { return; }
    const auto onAdd = addable(hoveredRow) && addArea(under->getWidth(), under->getHeight()).contains(event.getPosition());
    under->setMouseCursor(onAdd ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::DraggingHandCursor);
}

void MotionAssetLibrary::hover(juce::Point<int> inList) {
    const auto row = list.getLocalBounds().contains(inList) ? list.getRowContainingPosition(inList.x, inList.y) : -1;
    if (row == hoveredRow) { return; }
    const auto previous = std::exchange(hoveredRow, row);
    for (const auto changed : {previous, row}) {
        if (changed < 0) { continue; }
        auto* card = dynamic_cast<SourceCard*>(list.getComponentForRowNumber(changed));
        if (card != nullptr) { card->setHovered(changed == hoveredRow); }
        list.repaintRow(changed);
    }
    placeEdit();
}

void MotionAssetLibrary::listBoxItemClicked(int row, const juce::MouseEvent& event) {
    if (!event.mods.isPopupMenu() && addable(row) && event.eventComponent != nullptr && addArea(event.eventComponent->getWidth(), event.eventComponent->getHeight()).contains(event.getPosition())) {
        insert(row);
        return;
    }
    if (event.mods.isPopupMenu() && validAssetRow(row)) { showSourceMenu(row); return; }
    // A source clicked selects its clips, so Properties shows them.
    if (!event.mods.isPopupMenu() && validAssetRow(row) && onSelectUses) {
        onSelectUses(assetId(row));
        return;
    }
    if (!event.mods.isPopupMenu() || !definitionRow(row)) { return; }
    const auto id = assetId(row);
    const auto references = document.compositionReferenceCount(id);
    const bool open = id == document.editingComposition();
    juce::PopupMenu menu;
    menu.addItem(1, "Open composition");
    menu.addItem(2, "Insert instance", document.canReferenceComposition(id));
    menu.addSeparator();
    menu.addItem(3, references != 0 ? "Remove composition (in use)" : open ? "Remove composition (open)" : "Remove unused composition", references == 0 && !open);
    motion::ui::showDocumentMenu(menu, *this, document, juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(), [this, id](int result) {
        if (result == 1 && onOpenComposition) { onOpenComposition(id); }
        if (result == 2 && onInsert) { onInsert(id); }
        if (result == 3 && onRemoveComposition) { onRemoveComposition(id); }
    });
}

void MotionAssetLibrary::showSourceMenu(int row) {
    list.selectRow(row);
    const auto id = assetId(row);
    motion::ui::showDocumentMenu(sourceMenu(id), *this, document, juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(), [this, id](int result) { sourceMenuChosen(id, result); });
}

juce::PopupMenu MotionAssetLibrary::sourceMenu(motion::Id id) const {
    const auto uses = document.assetUses(id);
    juce::PopupMenu menu;
    menu.addItem(1, "Insert at playhead");
    // What its edit button does, as the first thing to change.
    int row = -1;
    for (int candidate = 0; candidate < static_cast<int>(assets.size()); ++candidate) {
        if (assetId(candidate) == id) { row = candidate; }
    }
    const auto label = row >= 0 ? editLabel(row) : juce::String();
    if (label.isNotEmpty()) { menu.addItem(8, label); }
    menu.addItem(2, "Rename...");
    menu.addItem(6, "Replace with file...");
    menu.addSeparator();
    menu.addItem(4, uses == 0 ? "Remove source" : "Remove source and its " + (uses == 1 ? juce::String("clip") : juce::String(static_cast<int>(uses)) + " clips"));
    menu.addItem(5, "Remove all unused sources");
    return menu;
}

void MotionAssetLibrary::sourceMenuChosen(motion::Id id, int result) {
    if (result == 1 && onInsert) { onInsert(id); }
    if (result == 2) { beginRename(id); }
    if (result == 6 && onReplace) { onReplace(id); }
    if (result == 8) {
        for (int candidate = 0; candidate < static_cast<int>(assets.size()); ++candidate) {
            if (assetId(candidate) == id) { editRow(candidate); }
        }
    }
    if (result == 4 && onRemoveSource) { onRemoveSource(id); }
    if (result == 5) {
        int removed = 0;
        const auto outcome = document.removeUnusedAssets({}, removed);
        if (onMessage) {
            onMessage(outcome.failed() ? outcome.getErrorMessage() : "Removed " + juce::String(removed) + (removed == 1 ? " unused source." : " unused sources."), outcome.failed());
        }
    }
}

void MotionAssetLibrary::deleteKeyPressed(int row) {
    if (definitionRow(row)) {
        if (onRemoveComposition) { onRemoveComposition(assetId(row)); }
        return;
    }
    if (validAssetRow(row) && onRemoveSource) { onRemoveSource(assetId(row)); }
}

motion::Id MotionAssetLibrary::selectedSource() const {
    const auto row = list.getSelectedRow();
    return validAssetRow(row) ? assetId(row) : 0;
}

void MotionAssetLibrary::beginRename(motion::Id id) {
    int row = -1;
    for (int candidate = 0; candidate < static_cast<int>(assets.size()); ++candidate) {
        if (assetId(candidate) == id) { row = candidate; }
    }
    if (!validAssetRow(row)) { return; }
    renaming = id;
    rename.setText(assets[static_cast<std::size_t>(row)]->name, juce::dontSendNotification);
    rename.setBounds(list.getRowPosition(row, true).translated(list.getX(), list.getY()).reduced(8, (motion::ui::LibraryCard::pitch - 24) / 2));
    rename.setVisible(true);
    rename.grabKeyboardFocus();
    rename.selectAll();
}

void MotionAssetLibrary::finishRename(bool accept) {
    if (!rename.isVisible()) { return; }
    rename.setVisible(false);
    const auto id = std::exchange(renaming, 0);
    if (!accept) { return; }
    const auto result = document.renameAsset(id, rename.getText());
    if (result.failed() && onMessage) { onMessage(result.getErrorMessage(), true); }
}

juce::var MotionAssetLibrary::getDragSourceDescription(const juce::SparseSet<int>& rows) {
    if (rows.size() == 0 || !validRow(rows[0])) {
        return {};
    }
    return "motion-asset:" + juce::String(static_cast<juce::uint64>(assetId(rows[0])));
}

motion::Id MotionAssetLibrary::assetId(int row) const {
    return definitionRow(row) ? definitions[static_cast<std::size_t>(row) - assets.size()]->id
        : validAssetRow(row) ? assets[static_cast<std::size_t>(row)]->id : 0;
}

void MotionAssetLibrary::insert(int row) {
    if (validRow(row) && onInsert) {
        onInsert(assetId(row));
    }
}
