#include "MotionEditor.h"
#include "search/Vocabulary.h"
#include "ui/StartScreen.h"

// Search: everything osci-motion does, found by typing. The menus as they
// stand (their items, paths, keys, state and greyed items), what Add source
// adds, effects and modulators, the project's own objects and their
// properties, the selection's properties and effects, the Scope's and the
// composition's settings and their choices, the tools, places to go, and
// a few goals in plain words ("make it spin").

namespace {
using motion::search::Entry;
using motion::search::Kind;
using motion::search::State;
namespace vocabulary = motion::search::vocabulary;
const auto& separator = motion::search::pathSeparator;

// The singular of an Add source › Examples kind ("Lua scripts").
juce::String exampleKind(const juce::String& plural) {
    if (plural == "Text") {
        return plural;
    }
    return plural.endsWithChar('s') ? plural.dropLastCharacters(1) : plural;
}

juce::String capitalised(const juce::String& text) { return text.substring(0, 1).toUpperCase() + text.substring(1); }

juce::String quoted(const juce::String& text) { return juce::String::fromUTF8("\xe2\x80\x9c") + text + juce::String::fromUTF8("\xe2\x80\x9d"); }

// An item's name out of its menu, saying what it does: "Colour" in Clip ›
// Key is "Keyframe colour", a generator is "Add Spiral".
juce::String titleIn(const juce::String& path, const juce::String& text) {
    const auto submenu = path.fromLastOccurrenceOf(separator, false, false);
    const auto addSource = juce::String("Add source") + separator;
    if (path == addSource + "Generate" || path.startsWith(addSource + "Generate" + separator)) {
        return "Add " + text;
    }
    if (path == addSource + "Light" || path == addSource + "Mirror" || path == addSource + "Music" || (path == "Add source" && text == "Particles")) {
        return "Add " + text;
    }
    if (path == addSource + "Light" + separator + "Presets") {
        return "Add " + text + " light";
    }
    if (path == addSource + "Webcam") {
        return "Add " + text + (text.containsIgnoreCase("cam") ? "" : " webcam");
    }
    if (path == addSource + "Live sound") { return "Add " + text + " as live sound"; }
    if (path == addSource + motion::texture::technology()) {
        return "Add " + text;
    }
    if (path == "Add source" && text == "Blender") {
        return "Add Blender source";
    }
    if (path.startsWith(addSource + "Examples" + separator)) {
        return "Add example: " + capitalised(text) + " (" + exampleKind(submenu).toLowerCase() + ")";
    }
    if (path == "File" + separator + "Examples") {
        return "Open example: " + text;
    }
    if (submenu == "Open recent" && juce::File::isAbsolutePath(text)) {
        return "Open " + juce::File(text).getFileNameWithoutExtension();
    }
    if (submenu == "Key") {
        return "Keyframe " + text.toLowerCase();
    }
    if (submenu == "View from") {
        return "View from " + text.toLowerCase();
    }
    if (submenu == "Easy ease") {
        return text == "In and out" ? submenu : submenu + " " + text.toLowerCase();
    }
    if (submenu == "Interface size" || submenu == "Beat grid") {
        return submenu + " " + text;
    }
    if (path == "Timing" && (text == "Seconds" || text == "Frames" || text.startsWith("Bars"))) {
        return "Show time in " + text.toLowerCase().replace(" / ", " and ");
    }
    // Right-click menus': a track's label and group, a light's preset, an
    // effect's own moves, a source's name.
    if (submenu == "Label colour" || submenu == "Move to group" || submenu == "Light preset") {
        return submenu + ": " + text;
    }
    if (submenu.endsWith(" effect") && (text == "Remove effect" || text.startsWith("Move "))) {
        return text == "Remove effect" ? "Remove " + submenu : "Move " + submenu + text.fromFirstOccurrenceOf("Move", false, false);
    }
    if (path.startsWith("Source" + separator) && text == "Rename...") {
        return "Rename source...";
    }
    return text;
}

// Alike items of a menu, so a search shows a few: the examples, a key's
// channels, light presets, the choices of a submenu.
juce::String familyIn(const juce::String& path, const juce::String& title) {
    if (path.contains("Examples")) {
        return "example";
    }
    if (title.startsWith("Keyframe ")) {
        return "keyframe";
    }
    if (path.endsWith("Presets")) {
        return "light preset";
    }
    if (title.startsWith("Show time in") || title.startsWith("Beat grid") || title.startsWith("Interface size") || title.startsWith("View from")) {
        return title.upToLastOccurrenceOf(" ", false, false);
    }
    if (title.startsWith("Label colour:") || title.startsWith("Move to group:") || title.startsWith("Light preset:")) {
        return title.upToFirstOccurrenceOf(":", false, false);
    }
    return {};
}

// Whether an item is one choice of several (a tick for the one chosen) or
// a switch (on or off).
enum class Choosing { neither, choice, toggle };
Choosing choosingOf(const juce::String& title, const juce::String& path) {
    if (title.startsWith("Show time in") || title.startsWith("Beat grid") || title.startsWith("Interface size") || title.startsWith("Label colour:") || title.startsWith("Move to group:")) {
        return Choosing::choice;
    }
    static const juce::StringArray toggles {"Snap to grid", "Follow playhead", "Full screen", "Draw for screen capture (OBS)"};
    if (toggles.contains(title) || path.startsWith("View" + separator + "Interface")) {
        return Choosing::toggle;
    }
    return Choosing::neither;
}

// Where an item of a menu sits, as its path says it.
Kind kindOf(const juce::String& path) {
    if (path.contains("Open recent") || path == "File" + separator + "Examples") {
        return Kind::place;
    }
    if (path.startsWith("Add source")) {
        return Kind::add;
    }
    if (path.startsWith("Help")) {
        return Kind::help;
    }
    return Kind::action;
}

// The id an item keeps whatever its words now (Undo names its step).
juce::String stableName(const juce::String& title, const juce::String& text) {
    if (title.startsWith("Undo")) {
        return "Undo";
    }
    if (title.startsWith("Redo")) {
        return "Redo";
    }
    if (title.endsWith("looking through camera")) {
        return "Look through camera";
    }
    if (title.startsWith("Detecting tempo")) {
        return "Detect tempo from audio";
    }
    return text;
}

// An id worth remembering in another session: not an object's, which
// another project numbers differently.
bool lastsBetweenProjects(const juce::String& id) {
    for (const auto* prefix : {"object:", "object property:", "tile:", "effect setting:", "track:", "context:", "effect instance:"}) {
        if (id.startsWith(prefix)) {
            return false;
        }
    }
    return true;
}

// Marks the items of a greyed submenu that say why for themselves.
const juce::String greyedSubmenu = "greyed";

// The window's own component named `name`, inside `root`.
juce::Component* findNamed(juce::Component& root, const juce::String& name) {
    if (root.getName() == name) {
        return &root;
    }
    for (auto* child : root.getChildren()) {
        auto* found = findNamed(*child, name);
        if (found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

// Those inside `root` whose name starts `prefix`.
void findAllStarting(juce::Component& root, const juce::String& prefix, juce::Array<juce::Component*>& found) {
    if (root.getName().startsWith(prefix)) {
        found.add(&root);
    }
    for (auto* child : root.getChildren()) {
        findAllStarting(*child, prefix, found);
    }
}

// Effect keywords: parameters only when they say something an effect
// alone does, and the names the effect goes by elsewhere.
juce::StringArray effectKeywords(const motion::EffectDefinition& definition) {
    static const juce::StringArray generic {"Strength", "Rotation", "Amount", "Depth", "Phase", "Zoom", "Density", "Twist"};
    juce::StringArray words {"effect"};
    for (const auto& parameter : definition.parameters) {
        const auto name = juce::String(parameter.name.data(), parameter.name.size());
        if (!generic.contains(name)) {
            words.addIfNotAlreadyThere(name);
        }
    }
    words.addArray(vocabulary::effectAliases(juce::String(definition.id.data(), definition.id.size())));
    return words;
}

// The sections of Properties a group sits in, for paths.
juce::String sectionOfGroup(const juce::String& group) {
    if (group == "Position" || group == "Rotation" || group == "Scale" || group == "Anchor") {
        return "Transform";
    }
    if (group == "Field of view") {
        return "Lens";
    }
    if (group == "Solid" || group == "Mirror" || group == "Simplify") {
        return "Surface";
    }
    return "Appearance";
}

// A field's value as it shows it: an editable label (the tempo, a clip's
// timing, the playhead's time), a scrub field, or a list's choice.
juce::String textOf(juce::Component* field) {
    auto* label = dynamic_cast<juce::Label*>(field);
    if (label != nullptr) {
        return label->getText();
    }
    auto* scrub = dynamic_cast<motion::ui::ScrubField*>(field);
    if (scrub != nullptr) {
        return scrub->text();
    }
    auto* combo = dynamic_cast<juce::ComboBox*>(field);
    return combo != nullptr ? combo->getText() : juce::String();
}

// Types `text` into a field as the person would, Return and all; false when
// it can't be typed into or doesn't take it.
bool typeInto(juce::Component* field, const juce::String& text) {
    auto* scrub = dynamic_cast<motion::ui::ScrubField*>(field);
    if (scrub != nullptr) {
        return scrub->type(text);
    }
    auto* label = dynamic_cast<juce::Label*>(field);
    if (label == nullptr || !label->isEditable() || !label->isEnabled()) {
        return false;
    }
    // What its editor does on opening and on Return, without taking the keys.
    if (label->onEditorShow != nullptr) {
        label->onEditorShow();
    }
    label->setText(text, juce::sendNotificationSync);
    return true;
}

// An entry's value is the field's, and a value typed for it is typed there.
void showsValueOf(Entry& entry, juce::Component* field, bool typed) {
    if (field == nullptr) {
        return;
    }
    const juce::Component::SafePointer<juce::Component> safe(field);
    entry.value = [safe] { return safe != nullptr ? textOf(safe.getComponent()) : juce::String(); };
    if (typed) {
        entry.setTo = [safe](const juce::String& text) { return safe != nullptr && typeInto(safe.getComponent(), text); };
    }
    if (typed && dynamic_cast<motion::ui::ScrubField*>(field) != nullptr) {
        entry.reading = [safe](const juce::String& text) {
            const auto* scrub = dynamic_cast<motion::ui::ScrubField*>(safe.getComponent());
            return scrub != nullptr ? scrub->reading(text) : juce::String();
        };
    }
}

// Whether `menu` (or a submenu) has the item `id` ticked.
bool tickedIn(const juce::PopupMenu& menu, int id) {
    for (juce::PopupMenu::MenuItemIterator items(menu, true); items.next();) {
        const auto& item = items.getItem();
        if (item.itemID == id && item.subMenu == nullptr) {
            return item.isTicked;
        }
    }
    return false;
}
}

void MotionEditor::setUpSearch() {
    searchField.shortcut = "Cmd+F";
    searchField.onFocusGained = [this] {
        if (searchPopup == nullptr) {
            openSearch();
        }
    };
    searchField.onFocusLost = [this] {
        // The keys gone to something else close it; the window losing them
        // (another app in front) doesn't.
        juce::MessageManager::callAsync([owner = juce::Component::SafePointer<MotionEditor>(this)] {
            if (owner != nullptr && !owner->searchField.hasFocus() && juce::Component::getCurrentlyFocusedComponent() != nullptr) {
                owner->closeSearch();
            }
        });
    };
    // Typing opens it too, wherever the keys came from; keys typed quickly
    // search once, when they pause.
    searchField.onQuery = [this](const juce::String&) {
        if (searchPopup == nullptr) {
            openSearch();
            return;
        }
        if (searchRefreshPending) {
            return;
        }
        searchRefreshPending = true;
        juce::MessageManager::callAsync([owner = juce::Component::SafePointer<MotionEditor>(this)] {
            if (owner == nullptr) {
                return;
            }
            owner->searchRefreshPending = false;
            owner->refreshSearch();
        });
    };
    searchField.onMove = [this](int delta) {
        if (searchPopup != nullptr) {
            searchPopup->results.move(delta);
        }
    };
    searchField.onPage = [this](int delta) {
        if (searchPopup != nullptr) {
            searchPopup->results.page(delta);
        }
    };
    searchField.onRun = [this] {
        if (searchPopup == nullptr) {
            return;
        }
        // Return pressed before the last keys were searched runs what they find.
        if (searchField.text() != searchedText) {
            refreshSearch();
        }
        const auto* chosen = searchPopup->results.current();
        if (chosen != nullptr) {
            runSearchResult(*chosen);
        }
    };
    searchField.onClose = [this] {
        closeSearch();
        restoreFocusAfterSearch();
    };
    addAndMakeVisible(searchField);
    searchIndex.recent = juce::StringArray::fromLines(processor.globalSettings.getString("motion.search.recent"));
    searchIndex.recent.removeEmptyStrings();
    searchMisses.setFile(searchMissFile(processor));
}

juce::File MotionEditor::searchMissFile(MotionProcessor& owner) {
    return owner.globalSettings.getFile().getSiblingFile("osci-motion search misses.jsonl");
}

void MotionEditor::followSearchMiss() {
    const auto now = juce::Time::getCurrentTime();
    if (!searchMisses.waiting(now) || processor.document.revision() == searchMissRevision) {
        return;
    }
    const auto step = processor.getUndoManager().getUndoDescription();
    if (step.isNotEmpty()) {
        searchMisses.followed(step, "edit", now);
    }
}

juce::String MotionEditor::searchBlocked() {
    if (startScreen != nullptr) {
        return "Choose a project on the start screen first";
    }
    const auto sheetUp = std::any_of(activeOverlays.begin(), activeOverlays.end(), [](const auto& overlay) { return !overlay->isDismissing(); });
    if (sheetUp || popover != nullptr) {
        return "Finish with the open window first";
    }
    if (sceneEditorOpen()) {
        return "Finish or cancel the editor over the Scene first";
    }
    return {};
}

void MotionEditor::openSearch(const juce::String& query) {
    const auto blocked = searchBlocked();
    if (blocked.isNotEmpty()) {
        if (searchField.hasFocus()) {
            restoreFocusAfterSearch();
        }
        sayAfterSearch(blocked);
        return;
    }
    // The Scope full screen covers the field and Properties.
    if (scopeFullScreen) {
        setScopeFullScreen(false);
    }
    if (query.isNotEmpty()) {
        searchField.setText(query, false);
    }
    if (!searchField.hasFocus()) {
        searchField.focus();
    }
    // Words brought from elsewhere are refined, not replaced.
    if (query.isNotEmpty()) {
        searchField.editor().setCaretPosition(query.length());
    }
    if (searchPopup != nullptr) {
        refreshSearch();
        return;
    }
    buildSearchIndex();
    // One still going turns back from where it has got to.
    if (searchPopupClosing != nullptr) {
        searchPopup = std::move(searchPopupClosing);
    } else {
        searchPopup = std::make_unique<motion::ui::SearchPopup>(searchField);
    }
    searchPopup->results.onRun = [this](const motion::search::Result& result, bool byMouse) { runSearchResult(result, byMouse); };
    searchPopup->onClickedAway = [this] {
        // After the click has gone where it was meant to.
        juce::MessageManager::callAsync([owner = juce::Component::SafePointer<MotionEditor>(this)] {
            if (owner == nullptr) {
                return;
            }
            owner->closeSearch();
            // A click on something that doesn't take the keys leaves them with
            // the field: they go back to where work was.
            if (owner->searchField.hasFocus()) {
                owner->restoreFocusAfterSearch();
            }
        });
    };
    refreshSearch();
    searchPopup->show();
}

void MotionEditor::closeSearch(bool byMouse) {
    if (searchPopup != nullptr) {
        // It fades out where it is, kept until gone; closed by a click, the
        // chosen row stays lit a moment first, as a menu's does, so a second
        // click of a double-click lands on it.
        searchPopupClosing = std::move(searchPopup);
        searchPopupClosing->onClickedAway = nullptr;
        searchPopupClosing->results.onRun = nullptr;
        auto* closing = searchPopupClosing.get();
        const auto owner = juce::Component::SafePointer<MotionEditor>(this);
        const auto gone = [owner, closing] {
            if (owner != nullptr && owner->searchPopupClosing.get() == closing) {
                owner->searchPopupClosing.reset();
            }
        };
        if (byMouse) {
            juce::Timer::callAfterDelay(200, [owner, closing, gone] {
                if (owner != nullptr && owner->searchPopupClosing.get() == closing) {
                    closing->hide(gone);
                }
            });
        } else {
            closing->hide(gone);
        }
    }
    // Closed with nothing run: the words that found nothing to run, and the
    // words searched last.
    if (!searchRan) {
        const auto now = juce::Time::getCurrentTime();
        if (searchDeadEnd.isNotEmpty() && searchDeadEnd != searchLastWords) {
            searchMisses.missed(searchDeadEnd, searchDeadEndResults, 0, now);
        }
        if (searchLastWords.isNotEmpty()) {
            searchMisses.missed(searchLastWords, searchLastResults, searchLastRunnable, now);
        }
        searchMissRevision = processor.document.revision();
    }
    searchRan = false;
    searchDeadEnd = searchLastWords = {};
    if (searchField.text().isNotEmpty()) {
        searchField.setText({}, false);
    }
    searchedText = {};
}

void MotionEditor::refreshSearch() {
    if (searchPopup == nullptr) {
        return;
    }
    using Group = motion::ui::SearchResults::Group;
    const auto query = searchField.text();
    searchedText = query;
    std::vector<Group> groups;
    juce::String note;
    bool nothingFound = false;
    if (motion::search::Index::wordsOf(query).isEmpty()) {
        // Browsing: the last few picked, what suits the selection, then what
        // can run, by kind: one of a family at most (they are found by
        // typing), and a few of the project's objects.
        const auto browse = searchIndex.search({}).results;
        std::set<const Entry*> shown;
        Group recent {"Recent", {}};
        for (const auto& result : browse) {
            if (recent.results.size() >= 5 || !searchIndex.recent.contains(result.entry->id)) {
                continue;
            }
            recent.results.push_back(result);
            shown.insert(result.entry);
        }
        Group suggested {selection != 0 && !selectedSearchName.isEmpty() ? "For " + selectedSearchName : juce::String("Suggested"), {}};
        for (const auto& id : suggestedSearchIds) {
            const auto found = std::find_if(browse.begin(), browse.end(), [&](const auto& result) { return result.entry->id == id; });
            if (found != browse.end() && !shown.contains(found->entry) && found->unavailable.isEmpty()) {
                suggested.results.push_back(*found);
                shown.insert(found->entry);
            }
        }
        // Goals, which only typing their words would find otherwise.
        Group goals {"Try", {}};
        for (const auto& result : browse) {
            if (result.entry->id.startsWith("goal:") && !shown.contains(result.entry) && result.unavailable.isEmpty() && goals.results.size() < 6) {
                goals.results.push_back(result);
                shown.insert(result.entry);
            }
        }
        groups.push_back(std::move(recent));
        groups.push_back(std::move(suggested));
        groups.push_back(std::move(goals));
        for (const auto kind : {Kind::action, Kind::add, Kind::property, Kind::setting, Kind::object, Kind::place, Kind::help}) {
            Group group {motion::search::kindHeading(kind), {}};
            for (const auto& result : browse) {
                const auto* entry = result.entry;
                const auto listed = entry->kind == kind && !shown.contains(entry) && result.unavailable.isEmpty() && entry->family.isEmpty();
                if (listed && (kind != Kind::object || group.results.size() < 8)) {
                    group.results.push_back(result);
                }
            }
            groups.push_back(std::move(group));
        }
    } else {
        auto found = searchIndex.search(query);
        note = found.note;
        // Alike entries beyond a few: say how to find the rest.
        if (found.folded > 0 && note.isEmpty() && found.foldedExample != nullptr) {
            const auto* example = found.foldedExample;
            if (example->id.startsWith("object property:")) {
                const auto what = example->family.fromFirstOccurrenceOf(":", false, false).toLowerCase();
                note = "More objects have " + what + ": add a name, as in " + quoted(example->path.upToFirstOccurrenceOf(separator, false, false).toLowerCase() + " " + what);
            } else {
                note = juce::String(found.folded) + " more like these: add a word to narrow them";
            }
        }
        if (found.results.empty()) {
            // Never a dead end: ways on.
            nothingFound = true;
            Group ways {"Nothing matches " + quoted(query.trim()) + ". Try", {}};
            note = "Or say it another way: one word for what to change";
            for (const auto* id : {"place:library:Effects", "menu:File/Import source...", "place:library:Sources", "menu:Help/Keyboard shortcuts..."}) {
                const auto entry = std::find_if(searchIndex.entries.begin(), searchIndex.entries.end(), [&](const Entry& candidate) { return candidate.id == id; });
                if (entry != searchIndex.entries.end()) {
                    motion::search::Result result;
                    result.entry = &*entry;
                    ways.results.push_back(result);
                }
            }
            groups.push_back(std::move(ways));
        } else {
            groups.push_back({{}, std::move(found.results)});
        }
    }
    // The words and what they found, for the miss log.
    if (motion::search::Index::wordsOf(query).size() > 0) {
        searchLastWords = query.trim();
        searchLastResults = searchLastRunnable = 0;
        for (const auto& group : groups) {
            for (const auto& result : group.results) {
                ++searchLastResults;
                searchLastRunnable += result.unavailable.isEmpty() ? 1 : 0;
            }
        }
        if (nothingFound) {
            searchLastResults = searchLastRunnable = 0;
        }
        if (searchLastRunnable == 0) {
            searchDeadEnd = searchLastWords;
            searchDeadEndResults = searchLastResults;
        }
    }
    searchPopup->results.setGroups(std::move(groups), query, note);
    searchPopup->place();
}

void MotionEditor::runSearchResult(const motion::search::Result& result, bool byMouse) {
    const auto* entry = result.entry;
    if (result.unavailable.isNotEmpty()) {
        // Said where the eyes are: in the list, which stays open.
        if (searchPopup != nullptr) {
            searchPopup->results.setNote(entry->title + ": " + result.unavailable);
        }
        return;
    }
    const auto blocked = searchBlocked();
    if (blocked.isNotEmpty()) {
        if (searchPopup != nullptr) {
            searchPopup->results.setNote(blocked);
        }
        return;
    }
    // What was run after words that found nothing, or soon after a miss.
    searchRan = true;
    {
        const auto now = juce::Time::getCurrentTime();
        if (searchDeadEnd.isNotEmpty()) {
            searchMisses.missed(searchDeadEnd, searchDeadEndResults, 0, now);
        }
        searchMisses.followed(entry->title, "search", now);
    }
    if (lastsBetweenProjects(entry->id)) {
        searchIndex.used(entry->id);
        processor.globalSettings.set("motion.search.recent", searchIndex.recent.joinIntoString("\n"));
    }
    // The list closes, and the keys go back where they were, once whatever
    // chose it has returned; then it runs, on the window as the user left it.
    // A value typed after its words is typed into its field instead.
    auto run = entry->run;
    if (result.typedValue.isNotEmpty() && entry->setTo != nullptr) {
        run = [owner = juce::Component::SafePointer<MotionEditor>(this), setTo = entry->setTo, typed = result.typedValue, title = entry->title] {
            const auto taken = setTo(typed);
            if (owner == nullptr) {
                return;
            }
            // A field typed into had the keys a moment: they go back.
            owner->restoreFocusAfterSearch();
            if (!taken) {
                const auto unclear = juce::String(motion::DecimalComma::help(typed.toStdString()));
                owner->sayAfterSearch(title + " doesn't take " + quoted(typed) + (unclear.isNotEmpty() ? ". " + unclear : juce::String()));
            }
        };
    }
    juce::MessageManager::callAsync([owner = juce::Component::SafePointer<MotionEditor>(this), run, title = entry->title, state = entry->state, shortcut = entry->shortcut, byMouse] {
        if (owner == nullptr) {
            return;
        }
        owner->closeSearch(byMouse);
        owner->restoreFocusAfterSearch();
        const auto revision = owner->processor.document.revision();
        const auto said = owner->searchNotesSaid;
        if (run != nullptr) {
            run();
        }
        // What came of it, once what it set off (a button's click comes as a
        // message of its own) has happened: a switch's state, or the change
        // made, with Undo; and its keys, for next time. A note the run gave
        // itself (where it went, how to go on) says more and stays.
        juce::MessageManager::callAsync([owner, title, state, shortcut, revision, said] {
            if (owner == nullptr || owner->searchNotesSaid != said) {
                return;
            }
            const auto changed = owner->processor.document.revision() != revision;
            const auto now = state != nullptr ? state() : State::none;
            juce::String text;
            if (now == State::on || now == State::off) {
                text = title + (now == State::on ? ": on" : ": off");
            } else if (now == State::chosen) {
                text = title;
            } else if (changed) {
                text = owner->processor.getUndoManager().getUndoDescription();
            }
            if (text.isEmpty()) {
                return;
            }
            // Once a session for each: the keys teach, then stop saying so.
            if (shortcut.isNotEmpty() && !owner->searchTaught.contains(title)) {
                owner->searchTaught.add(title);
                text += motion::style::dot() + "next time " + motion::style::shortcutText(shortcut);
            }
            if (!changed) {
                owner->sayAfterSearch(text);
                return;
            }
            owner->sayAfterSearch(text, "Undo", [owner] {
                if (owner != nullptr) {
                    owner->processor.getUndoManager().undo();
                }
            });
        });
    });
}

void MotionEditor::sayAfterSearch(const juce::String& text, const juce::String& actionLabel, std::function<void()> act) {
    ++searchNotesSaid;
    if (searchNote == nullptr) {
        searchNote = std::make_unique<motion::ui::SearchNote>(searchField);
    }
    searchNote->say(text, actionLabel, std::move(act));
}

void MotionEditor::goToForSearch(motion::Id target, const juce::String& what, std::function<void(MotionEditor&)> then) {
    const auto before = selection;
    const auto beforeName = before == 0 ? juce::String("the composition") : selectedSearchName;
    if (before != target) {
        select(target);
    }
    juce::MessageManager::callAsync([owner = juce::Component::SafePointer<MotionEditor>(this), before, beforeName, target, what, then] {
        if (owner == nullptr) {
            return;
        }
        if (then != nullptr) {
            then(*owner);
        }
        // A way back to what was selected, when going there changed it.
        if (before != target && beforeName.isNotEmpty()) {
            owner->sayAfterSearch("Showing " + what, "Back to " + beforeName, [owner, before] {
                if (owner != nullptr) {
                    owner->select(before);
                }
            });
        }
    });
}

void MotionEditor::revealForSearch(const std::string& property, const juce::String& what) {
    const auto shown = propertyInspector.revealProperty(property);
    if (!shown) {
        sayAfterSearch("Properties doesn't show " + what + " for this selection");
    }
}

void MotionEditor::globalFocusChanged(juce::Component* focused) {
    repaint();
    // Where work was: what to give the keys back to when search closes.
    if (focused != nullptr && isParentOf(focused) && focused != &searchField && !searchField.isParentOf(focused)) {
        lastWorkFocus = focused;
    }
    // The window gets the keys itself when what had them went while another
    // window was in front (a sheet that closes once a file is chosen), and
    // knows none of the editor's: they go to what is open here.
    if (focused != nullptr && focused->isParentOf(this)) {
        juce::MessageManager::callAsync([owner = juce::Component::SafePointer<MotionEditor>(this)] {
            const auto* now = juce::Component::getCurrentlyFocusedComponent();
            if (owner == nullptr || now == nullptr || !now->isParentOf(owner)) { return; }
            if (auto* overlay = owner->findActiveOverlay<osci::OverlayComponent>()) {
                overlay->grabKeyboardFocus();
            } else {
                owner->grabKeyboardFocus();
            }
        });
    }
}

void MotionEditor::restoreFocusAfterSearch() {
    auto* before = lastWorkFocus.getComponent();
    if (before != nullptr && before->isShowing() && before->isEnabled()) {
        before->grabKeyboardFocus();
    } else {
        // The window itself, never nothing: its keys still work.
        grabKeyboardFocus();
    }
}

void MotionEditor::menuOpened() {
    menuOpenings.push_back(juce::Time::getMillisecondCounterHiRes());
}

void MotionEditor::menusActivated(bool active) {
    if (active) {
        menuOpenings.clear();
        return;
    }
    // Menus held open long enough to read count as looked in; one swept
    // past on the way to another doesn't.
    const auto now = juce::Time::getMillisecondCounterHiRes();
    for (std::size_t index = 0; index < menuOpenings.size(); ++index) {
        const auto until = index + 1 < menuOpenings.size() ? menuOpenings[index + 1] : now;
        if (until - menuOpenings[index] >= 600) {
            menusLookedIn.push_back(menuOpenings[index]);
        }
    }
    menuOpenings.clear();
    std::erase_if(menusLookedIn, [now](double opened) { return now - opened > 30000; });
    const auto shown = processor.globalSettings.getInt("motion.search.hints", 0);
    if (menusLookedIn.size() < 4 || searchHintShown || shown >= 3 || !searchIndex.recent.isEmpty() || searchPopup != nullptr) {
        return;
    }
    searchHintShown = true;
    processor.globalSettings.set("motion.search.hints", shown + 1);
    searchField.pulse();
    sayAfterSearch("Looking for something? Search finds any action, setting or property.", "Search", [this] { openSearch(); });
}

bool MotionEditor::menuItemTicked(int index, int id) {
    const juce::ScopedValueSetter<bool> indexing(indexingMenus, true);
    auto& model = static_cast<juce::MenuBarModel&>(menus);
    const auto names = model.getMenuBarNames();
    if (index < 0 || index >= names.size()) {
        return false;
    }
    return tickedIn(model.getMenuForIndex(index, names[index]), id);
}

void MotionEditor::addMenuEntries(const juce::PopupMenu& menu, const juce::String& path, std::function<void(int)> choose, std::function<bool(int)> ticked, const juce::String& unavailable) {
    juce::String section;
    for (juce::PopupMenu::MenuItemIterator items(menu); items.next();) {
        const auto& item = items.getItem();
        if (item.isSeparator) {
            continue;
        }
        if (item.isSectionHeader) {
            section = item.text;
            continue;
        }
        const auto where = section.isNotEmpty() ? path + separator + section : path;
        if (item.subMenu != nullptr) {
            // A greyed submenu greys what it holds, saying why (or each item
            // says why for itself).
            auto reason = unavailable;
            if (reason.isEmpty() && !item.isEnabled) {
                reason = vocabulary::reasonForSubmenu(item.text);
                if (reason.isEmpty()) {
                    reason = greyedSubmenu;
                }
            }
            addMenuEntries(*item.subMenu, where + separator + item.text, choose, ticked, reason);
            continue;
        }
        if (item.itemID == 0 && item.action == nullptr) {
            continue;
        }
        // A placeholder ("No recent projects"), search itself, and Import
        // source again (it is File's too).
        const auto again = path == "Add source" && item.text == "Import source...";
        if ((!item.isEnabled && item.text.startsWith("No ")) || item.text == "Search..." || again) {
            continue;
        }
        Entry entry;
        entry.title = titleIn(where, item.text);
        entry.id = "menu:" + where.replace(separator, "/") + "/" + stableName(entry.title, item.text);
        entry.kind = kindOf(where);
        entry.path = where;
        entry.keywords = vocabulary::menuKeywords(entry.title);
        if (entry.title != item.text && !juce::File::isAbsolutePath(item.text)) {
            entry.keywords.add(item.text);
        }
        entry.keywords.addArray(vocabulary::generatorKeywords(item.text));
        // A camera's own name seldom says what it is.
        if (where.endsWith(separator + "Webcam")) { entry.keywords.addArray(juce::StringArray {"webcam", "camera", "facecam", "selfie", "live video"}); }
        if (where.endsWith(separator + "Live sound")) { entry.keywords.addArray(juce::StringArray {"live sound", "live music", "microphone", "mic", "line in", "audio input", "sound card", "listen"}); }
        entry.relevance = vocabulary::relevanceFor(entry.title);
        entry.literal = entry.kind == Kind::place || where.contains("Examples");
        entry.family = familyIn(where, entry.title);
        // An example is found by name, below what the app itself does.
        if (entry.family == "example") {
            entry.relevance -= 70;
            entry.keywords.add("example");
        }
        entry.shortcut = item.shortcutKeyDescription;
        if (unavailable.isNotEmpty() || !item.isEnabled) {
            const auto reason = vocabulary::reasonFor(entry.title, where, unavailable == greyedSubmenu ? juce::String() : unavailable);
            entry.unavailable = [reason] { return reason; };
        }
        // State asked as it is shown: the menu as it stands then.
        const auto choosing = choosingOf(entry.title, where);
        const auto id = item.itemID;
        if (choosing != Choosing::neither && ticked != nullptr && id != 0) {
            const auto toggle = choosing == Choosing::toggle;
            entry.state = [ticked, id, toggle] {
                const auto on = ticked(id);
                return toggle ? (on ? State::on : State::off) : (on ? State::chosen : State::other);
            };
        }
        if (item.action != nullptr) {
            entry.run = item.action;
        } else if (choose != nullptr) {
            entry.run = [choose, id] { choose(id); };
        } else {
            continue;
        }
        // An item already found under the same name and path (a menu shown twice).
        const auto duplicate = std::any_of(searchIndex.entries.begin(), searchIndex.entries.end(), [&](const Entry& other) { return other.id == entry.id; });
        if (!duplicate) {
            searchIndex.entries.push_back(std::move(entry));
        }
    }
}

void MotionEditor::buildSearchIndex() {
    searchIndexGeneration = processor.document.generation();
    searchIndexRevision = processor.document.revision();
    searchIndex.entries.clear();
    suggestedSearchIds.clear();
    const auto& project = processor.document.project();
    const auto target = motion::findPropertyTarget(project, selection);
    selectedSearchName = target.has_value() ? juce::String::fromUTF8(target->name.data(), static_cast<int>(target->name.size())) : juce::String();
    for (const auto& track : project.tracks) {
        if (track.id == selection) {
            selectedSearchName = juce::String(track.name);
        }
    }
    indexMenus();
    indexAdding();
    indexSelection();
    indexSettings();
    indexObjects();
    indexTools();
    indexContext();
    indexGoals();
    // For a clip, what's done to it rather than the rows Properties shows
    // beside the list anyway.
    const auto clipSelected = target.has_value() && (target->kind == motion::TargetKind::clip || target->kind == motion::TargetKind::audio) && motion::findClip(project, selection) != nullptr;
    if (clipSelected) {
        suggestedSearchIds = {"menu:Clip/Split at playhead", "menu:Clip/Duplicate", "menu:Clip/Key/Position", "goal:fade-in", "goal:spin", "track:Rename", "menu:Clip/Show key lanes"};
    } else if (selectionIsCamera()) {
        suggestedSearchIds.insert(0, "goal:shake");
        suggestedSearchIds.insert(1, "menu:Scene/Look through camera");
    }
    // What browsing suggests when nothing suits the selection.
    if (suggestedSearchIds.isEmpty()) {
        for (const auto* id : {"menu:File/Import source...", "menu:Add source/Draw a shape...", "menu:File/Export video...", "place:scope", "setting:output", "menu:Help/Keyboard shortcuts..."}) {
            suggestedSearchIds.add(id);
        }
    } else {
        suggestedSearchIds.add("place:library:Effects");
    }
    searchIndex.changed();
}

void MotionEditor::indexMenus() {
    const juce::Component::SafePointer<MotionEditor> owner(this);
    // The menus as they stand: building them is what keeps their items' state.
    const juce::ScopedValueSetter<bool> indexing(indexingMenus, true);
    auto& model = static_cast<juce::MenuBarModel&>(menus);
    const auto names = model.getMenuBarNames();
    for (int index = 0; index < names.size(); ++index) {
        const auto choose = [owner, index](int id) {
            if (owner != nullptr) {
                static_cast<juce::MenuBarModel&>(owner->menus).menuItemSelected(id, index);
            }
        };
        const auto ticked = [owner, index](int id) { return owner != nullptr && owner->menuItemTicked(index, id); };
        addMenuEntries(model.getMenuForIndex(index, names[index]), names[index], choose, ticked);
    }
    addMenuEntries(addSourceMenu(), "Add source", {}, {});
    const auto chooseInScene = [owner](int id) {
        if (owner != nullptr) {
            owner->sceneMenuChosen(id);
        }
    };
    const auto tickedInScene = [owner](int id) { return owner != nullptr && tickedIn(owner->sceneMenu(true), id); };
    addMenuEntries(sceneMenu(true), "Scene", chooseInScene, tickedInScene);
    // Live switches whose menu items aren't ticked.
    for (auto& entry : searchIndex.entries) {
        if (entry.title == "Loop playback") {
            entry.state = [owner] { return owner != nullptr && owner->processor.document.project().looping ? State::on : State::off; };
        }
    }
}

void MotionEditor::indexAdding() {
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto acting = [owner](std::function<void(MotionEditor&)> act) {
        return [owner, act = std::move(act)] {
            if (owner != nullptr) {
                act(*owner);
            }
        };
    };
    auto& entries = searchIndex.entries;
    const auto& project = processor.document.project();
    // Effects, added to what Properties shows.
    const auto effectsOwner = effectStack.effectOwner();
    const auto effectsTo = !effectsOwner.has_value() ? juce::String() : *effectsOwner == 0 ? juce::String("to the composition") : "to " + selectedSearchName;
    juce::String noEffects = "Audio takes no effects";
    if (selectionIsCamera()) {
        noEffects = "A camera takes no effects";
    } else if (selection == project.beam.id) {
        noEffects = "The Scope takes no effects";
    }
    for (const auto& definition : motion::effectCatalog()) {
        Entry entry {
            .id = "effect:" + juce::String(definition.id.data(), definition.id.size()),
            .title = "Add " + juce::String(definition.name.data(), definition.name.size()) + " effect",
            .kind = Kind::add,
            .path = effectsTo.isNotEmpty() ? effectsTo : juce::String("Effects"),
            .keywords = effectKeywords(definition),
            .run = acting([type = std::string(definition.id)](MotionEditor& editor) { editor.effectStack.addEffect(type); }),
        };
        if (!effectsOwner.has_value()) {
            entry.unavailable = [noEffects] { return noEffects; };
        }
        entries.push_back(std::move(entry));
    }
    // Modulators, of each kind.
    for (const auto& kind : MotionModulatorLibrary::kinds()) {
        entries.push_back({
            .id = juce::String("modulator:") + kind.name,
            // "Add music" is for importing a song.
            .title = kind.waveform == motion::ModulationWaveform::soundtrack ? juce::String("Add modulator that follows the music") : juce::String("Add ") + kind.name + " modulator",
            .kind = Kind::add,
            .path = "Modulators",
            .keywords = vocabulary::modulatorKeywords(kind.name),
            .run = acting([waveform = kind.waveform](MotionEditor& editor) {
                editor.modulatorLibrary.add(waveform);
            }),
        });
    }
    entries.push_back({.id = "modulator:Music hits", .title = "Add modulator that jumps on the music's hits", .kind = Kind::add, .path = "Modulators", .keywords = vocabulary::modulatorKeywords("Music hits"),
        .run = acting([](MotionEditor& editor) {
            editor.modulatorLibrary.add(motion::ModulationWaveform::soundtrack, motion::MusicFollows::hits);
        })});
    entries.push_back({.id = "modulator:Music steps", .title = "Add modulator that steps on at each of the music's hits", .kind = Kind::add, .path = "Modulators", .keywords = vocabulary::modulatorKeywords("Music steps"),
        .run = acting([](MotionEditor& editor) {
            editor.modulatorLibrary.add(motion::ModulationWaveform::soundtrack, motion::MusicFollows::steps);
        })});
    entries.push_back({.id = "add:track", .title = "Add track", .kind = Kind::add, .path = "Timeline", .keywords = {"new track", "layer", "lane"},
        .run = acting([](MotionEditor& editor) { editor.timeline.addNewTrack(); })});
}

void MotionEditor::indexSelection() {
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto acting = [owner](std::function<void(MotionEditor&)> act) {
        return [owner, act = std::move(act)] {
            if (owner != nullptr) {
                act(*owner);
            }
        };
    };
    auto& entries = searchIndex.entries;
    const auto& project = processor.document.project();
    const auto target = motion::findPropertyTarget(project, selection);
    const auto selectedPath = selectedSearchName.isNotEmpty() ? selectedSearchName : juce::String("Properties");

    // Its properties as Properties shows them: going to one scrolls to it
    // and marks it.
    for (const auto& row : propertyInspector.searchableRows()) {
        Entry entry {
            .id = "property:" + juce::String(row.property),
            .title = row.group,
            .kind = Kind::property,
            .path = selectedPath + separator + row.section,
            .keywords = row.labels,
            .run = acting([property = row.property, group = row.group](MotionEditor& editor) { editor.revealForSearch(property, group.toLowerCase()); }),
            .relevance = 15,
        };
        entry.keywords.add(row.section);
        entry.keywords.addArray(vocabulary::propertyKeywords(row.group));
        if (row.unavailable.isNotEmpty()) {
            entry.unavailable = [reason = row.unavailable] { return reason; };
        } else {
            // Its values as its fields show them; a single one takes a typed value.
            entry.value = [owner, id = row.target, properties = row.properties] {
                juce::StringArray texts;
                for (const auto& property : properties) {
                    texts.add(owner != nullptr ? owner->propertyInspector.editing.text(id, property) : juce::String());
                }
                return texts.joinIntoString(", ");
            };
            if (row.properties.size() == 1) {
                entry.setTo = [owner, id = row.target, property = row.properties.front()](const juce::String& text) {
                    return owner != nullptr && owner->propertyInspector.editing.type(id, property, text);
                };
                entry.reading = [owner, id = row.target, property = row.properties.front()](const juce::String& text) {
                    return owner != nullptr ? owner->propertyInspector.editing.reading(id, property, text) : juce::String();
                };
            }
        }
        if (suggestedSearchIds.size() < 5 && row.unavailable.isEmpty()) {
            suggestedSearchIds.add(entry.id);
        }
        entries.push_back(std::move(entry));
    }

    // Its timing: greyed, saying why, when it isn't a clip.
    const auto isClip = target.has_value() && (target->kind == motion::TargetKind::clip || target->kind == motion::TargetKind::audio) && findNamed(clipTimingPanel, "Clip speed") != nullptr;
    for (const auto& [title, name, words] : std::initializer_list<std::tuple<const char*, const char*, juce::StringArray>> {
             {"Start", "Clip start", {"in point", "begin", "clip"}},
             {"Duration", "Clip duration", {"length", "how long", "trim", "clip"}},
             {"Offset", "Clip source offset", {"slip", "source offset", "clip"}},
             {"Speed", "Clip speed", {"retime", "time stretch", "slow motion", "slow down", "speed up", "faster", "slower", "playback rate", "clip"}},
         }) {
        Entry entry {
            .id = "timing:" + juce::String(name),
            .title = title,
            .kind = Kind::property,
            .path = (isClip ? selectedPath : juce::String("Clip")) + separator + "Timing",
            .keywords = words,
            .run = acting([name = juce::String(name)](MotionEditor& editor) {
                auto* found = findNamed(editor.clipTimingPanel, name);
                if (found == nullptr) {
                    editor.sayAfterSearch("Select a clip first");
                    return;
                }
                osci::RevealOptions options;
                options.align = osci::RevealOptions::Align::centre;
                options.focus = true;
                editor.propertyInspector.reveal(*found, std::move(options));
            }),
            .relevance = isClip ? 15 : 0,
        };
        if (!isClip) {
            entry.unavailable = [] { return juce::String("Select a clip first"); };
        } else {
            showsValueOf(entry, findNamed(clipTimingPanel, name), true);
        }
        entries.push_back(std::move(entry));
    }

    // The effects on it: their settings, not another effect.
    juce::Array<juce::Component*> cards;
    findAllStarting(effectStack, "", cards);
    for (auto* component : cards) {
        if (!component->getName().endsWith(" effect") || !component->isShowing()) {
            continue;
        }
        const auto card = component->getName();
        juce::Array<juce::Component*> fields;
        findAllStarting(*component, "Effect ", fields);
        for (auto* field : fields) {
            if (!field->isShowing() || field->getTitle().isEmpty()) {
                continue;
            }
            const juce::Component::SafePointer<juce::Component> safe(field);
            Entry setting {
                .id = "effect setting:" + card + "/" + field->getTitle(),
                .title = field->getTitle(),
                .kind = Kind::property,
                .path = selectedPath + separator + capitalised(card),
                .keywords = {card},
                .run = acting([safe](MotionEditor& editor) {
                    if (safe == nullptr) {
                        return;
                    }
                    osci::RevealOptions options;
                    options.align = osci::RevealOptions::Align::centre;
                    editor.propertyInspector.reveal(*safe, std::move(options));
                }),
                .relevance = 12,
            };
            showsValueOf(setting, field, true);
            entries.push_back(std::move(setting));
        }
    }

    // Tiles in Properties as the choices they are: a surface style, wireframe
    // or solid, how a camera shades, a light's preset.
    juce::Array<juce::Component*> tiles;
    for (const auto* grid : {"Surface styles: ", "Solidity: ", "Shading: ", "Light presets: "}) {
        findAllStarting(propertyInspector, grid, tiles);
    }
    for (auto* component : tiles) {
        auto* tile = dynamic_cast<juce::Button*>(component);
        if (tile == nullptr || !tile->isShowing()) {
            continue;
        }
        const auto grid = tile->getName().upToFirstOccurrenceOf(": ", false, false), choice = tile->getName().fromFirstOccurrenceOf(": ", false, false);
        juce::String title, section = "Surface";
        if (grid == "Surface styles") {
            title = "Surface: " + choice;
        } else if (grid == "Solidity") {
            title = choice == "Solid" ? juce::String("Make solid") : juce::String("Make wireframe");
        } else if (grid == "Shading") {
            title = "Shade by " + choice.toLowerCase();
            section = "Shading";
        } else {
            title = "Light preset: " + choice;
            section = "Presets";
        }
        const juce::Component::SafePointer<juce::Button> safe(tile);
        // Solidity, shading and presets are one of several; each surface style is a switch.
        const auto oneOf = grid != "Surface styles";
        entries.push_back({
            .id = "tile:" + tile->getName(),
            .title = title,
            .kind = Kind::setting,
            .path = selectedPath + separator + section,
            .keywords = {choice, grid},
            .state = [safe, oneOf] {
                const auto on = safe != nullptr && safe->getToggleState();
                return oneOf ? (on ? State::chosen : State::other) : (on ? State::on : State::off);
            },
            .run = [safe] {
                if (safe != nullptr) {
                    safe->triggerClick();
                }
            },
            .relevance = 12,
            .family = oneOf ? grid : juce::String(),
        });
    }

    // Its track: mute, solo, lock, rename; greyed, saying why, without one.
    const motion::Track* track = nullptr;
    for (const auto& candidate : project.tracks) {
        const auto holds = std::any_of(candidate.clips.begin(), candidate.clips.end(), [this](const auto& clip) { return clip.id == selection; });
        if (candidate.id == selection || holds) {
            track = &candidate;
        }
    }
    const auto trackName = track != nullptr ? juce::String(track->name) : juce::String("track");
    // Every track's switches, the selection's first; greyed, saying why,
    // when there is none.
    for (const auto& [verb, chip, words] : std::initializer_list<std::tuple<const char*, const char*, juce::StringArray>> {
             {"Mute", "Mute track ", {"silence", "hide", "disable"}},
             {"Solo", "Solo track ", {"isolate", "only this"}},
             {"Lock", "Lock track ", {"protect", "freeze"}},
         }) {
        auto any = false;
        for (const auto& each : project.tracks) {
            auto* button = dynamic_cast<juce::Button*>(findNamed(timeline, juce::String(chip) + juce::String(each.id)));
            if (button == nullptr) {
                continue;
            }
            any = true;
            const juce::Component::SafePointer<juce::Button> safe(button);
            entries.push_back({
                .id = "track:" + juce::String(verb) + " " + juce::String(each.id),
                .title = juce::String(verb) + " " + juce::String(each.name),
                .kind = Kind::action,
                .path = "Track",
                .keywords = words,
                .state = [safe] { return safe != nullptr && safe->getToggleState() ? State::on : State::off; },
                .run = [safe] {
                    if (safe != nullptr) {
                        safe->triggerClick();
                    }
                },
                .relevance = &each == track ? 10 : 0,
                .family = "track:" + juce::String(verb),
            });
        }
        if (!any) {
            entries.push_back({.id = "track:" + juce::String(verb), .title = juce::String(verb) + " track", .kind = Kind::action, .path = "Track", .keywords = words,
                .unavailable = [] { return juce::String("Add a source first"); }, .run = [] {}});
        }
    }
    {
        auto* label = track != nullptr ? dynamic_cast<juce::Label*>(findNamed(timeline, "Track name " + juce::String(track->id))) : nullptr;
        const juce::Component::SafePointer<juce::Label> safe(label);
        Entry rename {
            .id = "track:Rename",
            .title = "Rename " + trackName,
            .kind = Kind::action,
            .path = "Track",
            .keywords = {"rename", "name", "label", "title"},
            .run = [safe] {
                if (safe != nullptr) {
                    safe->showEditor();
                }
            },
        };
        if (label == nullptr) {
            rename.unavailable = [] { return juce::String("Select a clip or track first"); };
        }
        entries.push_back(std::move(rename));
    }

    // The selected keys' interpolation, in the timeline or the Graph.
    const auto keysSelected = graphShown() ? curveEditor.keySelection().count > 0 : timeline.hasSelectedKeys();
    for (const auto& [title, shape, words] : std::initializer_list<std::tuple<const char*, motion::Interpolation, juce::StringArray>> {
             {"Hold interpolation", motion::Interpolation::hold, {"constant", "step", "stepped"}},
             {"Linear interpolation", motion::Interpolation::linear, {"straight"}},
             {"Auto interpolation", motion::Interpolation::smooth, {"smooth", "auto bezier"}},
             {"Bezier interpolation", motion::Interpolation::cubic, {"handles", "curve"}},
             {"Spring interpolation", motion::Interpolation::spring, {"bounce", "bouncy", "elastic", "overshoot", "wobble", "settle"}},
             {"Hop interpolation", motion::Interpolation::hop, {"bounce", "throw", "jump", "gravity", "arc", "fall"}},
         }) {
        Entry entry {
            .id = "keys:" + juce::String(title),
            .title = title,
            .kind = Kind::action,
            .path = "Keys",
            .keywords = words,
            .run = acting([shape](MotionEditor& editor) {
                if (editor.graphShown()) {
                    editor.curveEditor.setSelectedInterpolation(shape);
                } else {
                    editor.timeline.setSelectedInterpolation(shape);
                }
            }),
            .family = "interpolation",
        };
        if (!keysSelected) {
            entry.unavailable = [] { return juce::String("Select keys first"); };
        } else if (shape == motion::Interpolation::hop && !(graphShown() ? curveEditor.keySelection().hops : timeline.canHop())) {
            entry.unavailable = [] { return juce::String("Only keys on Position Y hop"); };
        }
        entries.push_back(std::move(entry));
    }
}

void MotionEditor::indexSettings() {
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto acting = [owner](std::function<void(MotionEditor&)> act) {
        return [owner, act = std::move(act)] {
            if (owner != nullptr) {
                act(*owner);
            }
        };
    };
    auto& entries = searchIndex.entries;
    const auto& project = processor.document.project();
    const auto selectedPath = selectedSearchName.isNotEmpty() ? selectedSearchName : juce::String("Properties");
    const auto revealIn = [](juce::Component& root, const juce::String& name, bool focus) {
        const juce::Component::SafePointer<juce::Component> safeRoot(&root);
        return [safeRoot, name, focus](MotionEditor& editor) {
            auto* found = safeRoot != nullptr ? findNamed(*safeRoot, name) : nullptr;
            jassert(found != nullptr);
            if (found == nullptr) {
                return;
            }
            osci::RevealOptions options;
            options.align = osci::RevealOptions::Align::centre;
            options.focus = focus;
            editor.propertyInspector.reveal(*found, std::move(options));
        };
    };

    // Choices in settings, set directly: "Canvas: Square · 1024 × 1024".
    const auto beam = project.beam.id;
    const auto addChoices = [&](juce::Component& root, const juce::String& name, const juce::String& label, const juce::String& path) {
        auto* combo = dynamic_cast<juce::ComboBox*>(findNamed(root, name));
        if (combo == nullptr) {
            return;
        }
        const juce::Component::SafePointer<juce::ComboBox> safe(combo);
        for (int index = 0; index < combo->getNumItems(); ++index) {
            const auto id = combo->getItemId(index);
            const auto text = combo->getItemText(index);
            if (id == 0 || text.isEmpty() || !combo->isItemEnabled(id)) {
                continue;
            }
            entries.push_back({
                .id = "choice:" + name + "/" + text,
                .title = label + ": " + text,
                .kind = Kind::setting,
                .path = path,
                .keywords = {name},
                .state = [safe, id] { return safe != nullptr && safe->getSelectedId() == id ? State::chosen : State::other; },
                // Set where it is, leaving the selection as it was.
                .run = [safe, id] {
                    if (safe != nullptr) {
                        safe->setSelectedId(id, juce::sendNotificationSync);
                    }
                },
                // Below the setting itself ("fps" is Frame rate first).
                .relevance = -10,
                .family = label,
            });
        }
    };
    addChoices(compositionSettings, "Composition canvas", "Canvas", "Composition" + separator + "Format");
    addChoices(compositionSettings, "Composition frame rate", "Frame rate", "Composition" + separator + "Timing");
    addChoices(compositionSettings, "Composition sample rate", "Sample rate", "Composition" + separator + "Format");
    addChoices(compositionSettings, "Composition meter", "Meter", "Composition" + separator + "Timing");
    addChoices(scopePanel, "Scope overlay", "Scope overlay", "Scope" + separator + "Display");
    addChoices(scopePanel, "Scope kind", "Scope", "Scope" + separator + "Display");
    // What particles are drawn as, and what they come out of.
    const auto* drawnAs = findNamed(propertyInspector, "Drawn as");
    if (drawnAs != nullptr && drawnAs->isShowing()) {
        for (const auto* name : {"Drawn as", "Come out of"}) { addChoices(propertyInspector, name, name, selectedPath + separator + "Particles"); }
    }
    // A text clip's animation; greyed, saying why, for anything else.
    if (findNamed(propertyInspector, "Text animation") != nullptr && textAnimation.isShowing()) {
        addChoices(textAnimation, "Text animation", "Text animation", selectedPath + separator + "Text");
    } else {
        entries.push_back({.id = "setting:text animation", .title = "Text animation", .kind = Kind::setting, .path = "Text clip", .keywords = {"typewriter", "type on", "letters", "animate text"},
            .unavailable = [] { return juce::String("Select a text clip first"); }, .run = [] {}});
    }
    // An image or video's trace settings, where its clip shows them; greyed,
    // saying why, for anything else.
    {
        const auto shown = sourceSettings.isShowing();
        const auto section = selectedPath + separator + (shown ? findNamed(sourceSettings, "Video frame rate")->isVisible() ? "Video" : "Image" : "");
        for (const auto& [title, name, words] : std::initializer_list<std::tuple<const char*, const char*, juce::StringArray>> {
                 {"Trace", "Image trace mode", {"sketch", "outlines", "scanlines", "hilbert", "trace mode", "tracing", "vectorise", "vectorize"}},
                 {"Lines", "Sketch lines", {"sketch detail", "how much", "strokes"}},
                 {"Threshold", "Image threshold", {"dark", "cutoff", "trace threshold", "blank"}},
                 {"Detail", "Image detail", {"resolution", "trace detail", "simplify"}},
                 {"Points per frame", "Image points per frame", {"points", "samples", "complex", "trace points"}},
                 {"Smooth", "Smooth outlines", {"smooth lines", "pixel steps", "jagged", "staircase", "anti-alias"}},
                 {"Invert", "Invert image", {"dark artwork", "negative", "light background"}},
                 {"Video frame rate", "Video frame rate", {"video fps", "trace rate", "frames traced"}},
                 {"Shading", "Image shading", {"density", "brightness", "hilbert shading"}},
             }) {
            auto* field = shown ? findNamed(sourceSettings, name) : nullptr;
            const auto video = juce::String(name).startsWith("Video");
            Entry entry {.id = "source:" + juce::String(name), .title = title, .kind = Kind::setting, .path = shown ? section : video ? "Video clip" : "Image or video clip", .keywords = words, .run = [] {}};
            if (field != nullptr && field->isVisible()) {
                entry.run = acting(revealIn(sourceSettings, name, false));
            } else if (shown && !video) {
                entry.unavailable = [field = juce::String(name)] { return juce::String(field == "Image shading" ? "Choose Hilbert under Trace first" : field == "Smooth outlines" ? "Choose Outlines under Trace first" : field == "Sketch lines" ? "Choose Sketch under Trace first" : "Sketch works this out by itself; choose another Trace first"); };
            } else {
                entry.unavailable = [video] { return juce::String(video ? "Select a video clip first" : "Select an image or video clip first"); };
            }
            entries.push_back(std::move(entry));
        }
        if (shown) {
            addChoices(sourceSettings, "Image detail", "Detail", section);
            addChoices(sourceSettings, "Image points per frame", "Points per frame", section);
            // Each trace, and each Hilbert shading, set where it is.
            for (const auto& [name, label, index, text] : std::initializer_list<std::tuple<const char*, const char*, int, const char*>> {
                     {"Image trace mode", "Trace", 0, "Sketch"}, {"Image trace mode", "Trace", 1, "Outlines"}, {"Image trace mode", "Trace", 2, "Scanlines"}, {"Image trace mode", "Trace", 3, "Hilbert"},
                     {"Image shading", "Shading", 0, "Density"}, {"Image shading", "Shading", 1, "Brightness"}}) {
                auto* control = dynamic_cast<motion::ui::SegmentedControl*>(findNamed(sourceSettings, name));
                if (control == nullptr || !control->isVisible()) { continue; }
                const juce::Component::SafePointer<motion::ui::SegmentedControl> safe(control);
                entries.push_back({.id = "choice:" + juce::String(name) + "/" + juce::String(text), .title = juce::String(label) + ": " + juce::String(text), .kind = Kind::setting, .path = section, .keywords = {name},
                    .state = [safe, index] { return safe != nullptr && safe->getSelected() == index ? State::chosen : State::other; },
                    .run = [safe, index] {
                        if (safe != nullptr) { safe->setSelected(index, juce::sendNotificationSync); }
                    },
                    .relevance = -10, .family = label});
            }
        }
    }

    // The Scope's settings: its picture, then how it shows and jumps.
    const auto inScope = [acting, beam](std::function<void(MotionEditor&)> then) {
        return acting([beam, then](MotionEditor& editor) { editor.goToForSearch(beam, "the Scope's settings", then); });
    };
    if (selection != beam) {
        for (const auto& spec : motion::beamPropertySpecs) {
            const auto label = juce::String(spec.label.data(), spec.label.size());
            entries.push_back({
                .id = "scope:" + juce::String(spec.id.data(), spec.id.size()),
                .title = label,
                .kind = Kind::setting,
                .path = "Scope" + separator + "Picture",
                .keywords = vocabulary::scopeKeywords(label),
                .run = inScope([property = std::string(spec.id), label](MotionEditor& editor) { editor.revealForSearch(property, label.toLowerCase()); }),
                // Its value, and a typed one set as its field would take it,
                // without leaving what is selected.
                .value = [owner, beam, property = std::string(spec.id)] { return owner != nullptr ? owner->propertyInspector.editing.text(beam, property) : juce::String(); },
                .setTo = [owner, beam, property = std::string(spec.id)](const juce::String& text) { return owner != nullptr && owner->propertyInspector.editing.type(beam, property, text); },
                .reading = [owner, beam, property = std::string(spec.id)](const juce::String& text) { return owner != nullptr ? owner->propertyInspector.editing.reading(beam, property, text) : juce::String(); },
            });
        }
    }
    for (const auto& [title, name, section, words] : std::initializer_list<std::tuple<const char*, const char*, const char*, juce::StringArray>> {
             {"Upsample", "Upsample audio", "Display", {"resample", "smoother"}},
             {"Scope", "Scope kind", "Display", {"analog", "laser", "galvo", "vector", "xy only", "z input", "blanking", "two channels", "presets"}},
         }) {
        entries.push_back({.id = "scope:" + juce::String(name), .title = title, .kind = Kind::setting, .path = "Scope" + separator + section, .keywords = words, .run = inScope(revealIn(scopePanel, name, false))});
    }
    // Custom's timings: revealing one shows them.
    for (const auto& [title, name, words] : std::initializer_list<std::tuple<const char*, const char*, juce::StringArray>> {
             {"Dwell", "Scope dwell", {"blank", "wait", "jump"}},
             {"Travel per unit", "Scope travel per unit", {"jump", "slew"}},
             {"Settle", "Scope settle", {"jump"}},
         }) {
        const auto reveal = revealIn(scopePanel, name, false);
        entries.push_back({.id = "scope:" + juce::String(name), .title = title, .kind = Kind::setting, .path = "Scope" + separator + "Display", .keywords = words,
            .run = inScope([reveal](MotionEditor& editor) { editor.scopePanel.showTimings(); reveal(editor); })});
    }
    entries.push_back({.id = "place:scope", .title = "Scope settings", .kind = Kind::place, .path = "Scope", .keywords = {"oscilloscope settings", "monitor"},
        .run = acting([beam](MotionEditor& editor) { editor.goToForSearch(beam, "the Scope's settings", {}); })});

    // The composition's settings, by the names their fields go by.
    for (const auto& [title, name, section, words] : std::initializer_list<std::tuple<const char*, const char*, const char*, juce::StringArray>> {
             {"Duration", "Composition duration", "Timing", {"length", "how long"}},
             {"Frame rate", "Composition frame rate", "Timing", {"frames", "fps", "frames per second"}},
             {"Meter", "Composition meter", "Timing", {"time signature", "beats per bar"}},
             {"Canvas", "Composition canvas", "Format", {"size", "aspect", "square", "landscape", "portrait", "resolution", "vertical", "9:16", "16:9", "instagram", "reels"}},
             {"Sample rate", "Composition sample rate", "Format", {"samples", "khz", "flicker", "detail"}},
         }) {
        Entry entry {.id = "composition:" + juce::String(name), .title = title, .kind = Kind::setting, .path = "Composition" + separator + section, .keywords = words,
            .run = acting([reveal = revealIn(compositionSettings, name, false)](MotionEditor& editor) { editor.goToForSearch(0, "the composition", reveal); })};
        // Its value; Duration, a typed field, takes one typed.
        showsValueOf(entry, findNamed(compositionSettings, name), juce::String(name) == "Composition duration");
        entries.push_back(std::move(entry));
    }
    entries.push_back({.id = "composition:Project description", .title = "Description", .kind = Kind::setting, .path = "Composition" + separator + "About", .keywords = {"about", "notes", "start screen"},
        .run = acting([reveal = revealIn(propertyInspector, "Project description", false)](MotionEditor& editor) { editor.goToForSearch(0, "the composition", reveal); })});
    entries.push_back({.id = "place:composition", .title = "Composition settings", .kind = Kind::place, .path = "Composition", .keywords = {"project settings", "format", "timing"},
        .run = acting([](MotionEditor& editor) { editor.goToForSearch(0, "the composition", {}); })});
    entries.push_back({.id = "setting:output", .title = "Output", .kind = Kind::setting, .path = "Top bar",
        .keywords = {"routing", "channels", "device", "sound outputs", "beam outputs", "beam form", "audio tracks", "scope signal", "output channels", "channel mapping", "xy mode", "xyz", "xyrgb", "z input", "laser", "speakers", "stereo",
                      "flip x", "flip y", "invert", "invert x", "invert y", "swap x and y", "swap channels", "polarity", "upside down", "mirrored", "wiring", "invert z", "z delay", "rgb delay", "brightness delay", "silent when paused", "stop when paused", "buzz", "no sound"},
        .run = acting([](MotionEditor& editor) { editor.showOutputPanel(); })});
    {
        Entry tempo {.id = "setting:tempo", .title = "Tempo", .kind = Kind::setting, .path = "Transport", .keywords = {"bpm", "beats per minute"},
            .run = acting([](MotionEditor& editor) { editor.tempoValue.showEditor(); }), .relevance = 6};
        showsValueOf(tempo, &tempoValue, true);
        tempo.reading = [](const juce::String& text) {
            const auto typed = motion::ui::parseNumber(text, "BPM");
            return typed.has_value() && *typed >= 1 && *typed <= 1000 ? motion::style::bpm(*typed) : juce::String();
        };
        entries.push_back(std::move(tempo));
    }
    // Where the playhead is, and a time typed (alone too) to go to: as the
    // ruler shows it, or minutes and seconds with a colon.
    {
        Entry seek {.id = "action:go to time", .title = "Go to time", .kind = Kind::action, .path = "Transport", .keywords = {"seek", "jump to", "playhead", "time", "position"},
            .run = acting([](MotionEditor& editor) { editor.timeLabel.showEditor(); })};
        showsValueOf(seek, &timeLabel, true);
        // Minutes and seconds with a colon are seconds.
        const auto asTyped = [](const juce::String& text) {
            auto typed = text.trim();
            if (typed.containsChar(':') && !typed.endsWithIgnoreCase("s")) {
                typed += "s";
            }
            return typed;
        };
        seek.setTo = [owner, asTyped](const juce::String& text) { return owner != nullptr && typeInto(&owner->timeLabel, asTyped(text)); };
        seek.reading = [owner, asTyped](const juce::String& text) {
            if (owner == nullptr) {
                return juce::String();
            }
            const auto& project = owner->processor.document.project();
            const auto grid = project.timeGrid();
            const auto time = grid.parsePosition(asTyped(text).toStdString());
            return time.has_value() && *time <= project.duration ? juce::String(grid.positionLabel(*time)) : juce::String();
        };
        seek.takesBareValue = true;
        entries.push_back(std::move(seek));
    }
    entries.push_back({.id = "action:tap tempo", .title = "Tap tempo", .kind = Kind::action, .path = "Transport", .keywords = {"tap", "bpm", "beat"},
        .run = acting([](MotionEditor& editor) { editor.sayAfterSearch("Press Tap, beside the tempo, on the beat four times or more"); })});
    // A cut to the selected camera, as the Cameras row's menu makes one.
    {
        Entry cut {.id = "action:cut to camera", .title = "Cut to camera at the playhead", .kind = Kind::action, .path = "Timeline" + separator + "Cameras", .keywords = {"switch camera", "camera cut", "change camera", "show camera"},
            .run = acting([](MotionEditor& editor) {
                auto& document = editor.processor.document;
                motion::Id made = 0;
                const auto result = document.cutToCamera(editor.selection, document.project().frameTime(editor.processor.position.load()), made);
                if (result.failed()) { editor.sayAfterSearch(result.getErrorMessage()); }
            })};
        if (!selectionIsCamera()) {
            cut.unavailable = [] { return juce::String("Select a camera first (the Cameras row)"); };
        }
        entries.push_back(std::move(cut));
    }
    entries.push_back({.id = "action:auto-key", .title = "Auto-key", .kind = Kind::action, .path = "Transport", .keywords = {"record keys", "auto keyframe", "animate mode", "record"},
        .state = [owner] { return owner != nullptr && owner->autoKeyButton.getToggleState() ? State::on : State::off; },
        .run = acting([](MotionEditor& editor) { editor.setAutoKey(!editor.autoKeyButton.getToggleState()); })});
    {
        Entry history {.id = "action:undo history", .title = "Undo history", .kind = Kind::action, .path = "Edit", .keywords = {"history", "steps", "go back", "revert"},
            .run = acting([](MotionEditor& editor) { osci::showUndoHistory(editor.processor.getUndoManager(), false, editor.undoButton, [&editor] { editor.refreshUndo(); }); })};
        if (!processor.getUndoManager().canUndo()) {
            history.unavailable = [] { return juce::String("Nothing to undo"); };
        }
        entries.push_back(std::move(history));
    }
}

void MotionEditor::indexObjects() {
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto acting = [owner](std::function<void(MotionEditor&)> act) {
        return [owner, act = std::move(act)] {
            if (owner != nullptr) {
                act(*owner);
            }
        };
    };
    auto& entries = searchIndex.entries;
    const auto& project = processor.document.project();
    const auto selectedGroups = [this] {
        std::set<juce::String> groups;
        for (const auto& row : propertyInspector.searchableRows()) {
            groups.insert(row.group);
        }
        return groups;
    }();
    // Another object's property: going there selects it.
    std::set<juce::String> groupsSomewhere;
    const auto addProperty = [&](motion::Id id, const juce::String& name, const juce::String& group, const std::string& property) {
        groupsSomewhere.insert(group);
        entries.push_back({
            .id = "object property:" + juce::String(id) + "/" + group,
            .title = name + "'s " + group.toLowerCase(),
            .kind = Kind::property,
            .path = name + separator + sectionOfGroup(group),
            .keywords = vocabulary::propertyKeywords(group),
            .run = acting([id, property, name, group](MotionEditor& editor) {
                editor.goToForSearch(id, name + "'s " + group.toLowerCase(), [property, group](MotionEditor& shown) { shown.revealForSearch(property, group.toLowerCase()); });
            }),
            .family = "object property:" + group,
        });
    };
    const auto selectClip = [](motion::Id id) {
        return [id](MotionEditor& editor) {
            editor.select(id);
            editor.timelineTabs.setSelectedIndex(0);
            editor.timeline.revealSelection();
        };
    };
    // The project's own objects, by name: going to one selects it.
    for (const auto& track : project.tracks) {
        entries.push_back({.id = "object:" + juce::String(track.id), .title = juce::String(track.name), .kind = Kind::object, .path = "Track", .keywords = {"track"}, .run = acting(selectClip(track.id)), .literal = true});
        for (const auto& clip : track.clips) {
            const auto name = juce::String(clip.name);
            entries.push_back({.id = "object:" + juce::String(clip.id), .title = name, .kind = Kind::object, .path = "Clip on " + juce::String(track.name), .keywords = {"clip"}, .run = acting(selectClip(clip.id)), .literal = true});
            if (clip.id == selection || track.kind != motion::TrackKind::visual) {
                continue;
            }
            std::set<juce::String> done;
            for (const auto& [spec, section, makes, relevant] : motion::propertiesOf(project, clip.id, true)) {
                const auto group = juce::String(spec.group.data(), spec.group.size());
                const auto wanted = section == "Transform" || group == "Colour" || group == "Opacity";
                if (!wanted || !relevant || done.contains(group)) {
                    continue;
                }
                done.insert(group);
                addProperty(clip.id, name, group, std::string(spec.id));
            }
        }
    }
    for (const auto& camera : project.cameras) {
        const auto name = juce::String(camera.name);
        entries.push_back({.id = "object:" + juce::String(camera.id), .title = name, .kind = Kind::object, .path = "Camera", .keywords = {"camera"},
            .run = acting([id = camera.id](MotionEditor& editor) { editor.select(id); }), .literal = true});
        if (camera.id == selection) {
            continue;
        }
        for (const auto& [group, property] : std::initializer_list<std::pair<const char*, const char*>> {{"Position", "position.x"}, {"Rotation", "rotation.x"}, {"Orbit", "orbit"}, {"Field of view", "fov"}}) {
            addProperty(camera.id, name, group, property);
        }
    }
    for (const auto& marker : project.markers) {
        entries.push_back({.id = "object:" + juce::String(marker.id), .title = marker.name, .kind = Kind::object, .path = "Marker" + motion::style::dot() + motion::style::trimmed(marker.time, 2) + "s",
            .keywords = {"marker"}, .run = acting([time = marker.time](MotionEditor& editor) { editor.seekAndReveal(time); }), .literal = true});
    }
    for (const auto& modulator : project.modulators) {
        entries.push_back({.id = "object:" + juce::String(modulator.id), .title = juce::String(modulator.name), .kind = Kind::object, .path = "Modulator", .keywords = {"modulator"},
            .run = acting([id = modulator.id](MotionEditor& editor) {
                editor.libraryTabs.setSelectedIndex(2);
                editor.modulatorLibrary.reveal(id);
            }),
            .literal = true});
    }
    for (const auto& asset : project.assets) {
        if (asset == nullptr) {
            continue;
        }
        entries.push_back({.id = "object:" + juce::String(asset->id), .title = asset->name, .kind = Kind::object, .path = "Source", .keywords = {"source"},
            .run = acting([id = asset->id](MotionEditor& editor) {
                editor.libraryTabs.setSelectedIndex(0);
                editor.assetLibrary.revealAsset(id);
            }),
            .literal = true});
    }
    // Every effect in the project, by what it is on: going to one selects
    // that and shows the effect in Properties.
    const auto addEffects = [&](const std::vector<motion::EffectInstance>& effects, motion::Id on, const juce::String& onName) {
        for (const auto& effect : effects) {
            const auto name = juce::String(effect.name) + " effect";
            auto keywords = vocabulary::effectAliases(juce::String(effect.type));
            keywords.add("effect");
            entries.push_back({.id = "effect instance:" + juce::String(effect.id), .title = name, .kind = Kind::object, .path = "On " + onName, .keywords = keywords,
                .run = acting([on, id = effect.id, what = onName + "'s " + name.toLowerCase()](MotionEditor& editor) {
                    editor.goToForSearch(on, what, [id, what](MotionEditor& shown) {
                        if (!shown.effectStack.revealEffect(id)) {
                            shown.sayAfterSearch("Properties doesn't show " + what);
                        }
                    });
                }),
                .literal = true, .family = "effect instance"});
        }
    };
    addEffects(project.effects, 0, "the composition");
    for (const auto& group : project.groups) {
        addEffects(group.effects, group.id, juce::String(group.name));
    }
    for (const auto& track : project.tracks) {
        addEffects(track.effects, track.id, juce::String(track.name));
        for (const auto& clip : track.clips) {
            addEffects(clip.effects, clip.id, juce::String(clip.name));
        }
    }
    // Properties nothing in the project has: found, with what to do.
    for (const auto* group : {"Position", "Rotation", "Scale", "Colour", "Opacity"}) {
        if (selectedGroups.contains(group) || groupsSomewhere.contains(group)) {
            continue;
        }
        entries.push_back({.id = "property:any:" + juce::String(group), .title = group, .kind = Kind::property, .path = "Properties", .keywords = vocabulary::propertyKeywords(group),
            .unavailable = [] { return juce::String("Add a source first"); }, .run = [] {}});
    }
    // A source's own surface and light, which only the selection's
    // Properties show: found, saying to select one.
    for (const auto* group : {"Solid", "Lit by lights", "Mirror", "Beam share"}) {
        if (selectedGroups.contains(group)) {
            continue;
        }
        const auto reason = "Select a clip to change its " + juce::String(group).toLowerCase();
        entries.push_back({.id = "property:any:" + juce::String(group), .title = group, .kind = Kind::property, .path = "Clip" + separator + sectionOfGroup(group), .keywords = vocabulary::propertyKeywords(group),
            .unavailable = [reason] { return reason; }, .run = [] {}});
    }
}

void MotionEditor::indexTools() {
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto acting = [owner](std::function<void(MotionEditor&)> act) {
        return [owner, act = std::move(act)] {
            if (owner != nullptr) {
                act(*owner);
            }
        };
    };
    auto& entries = searchIndex.entries;
    const auto click = [](juce::Button& button) {
        return [safe = juce::Component::SafePointer<juce::Button>(&button)] {
            if (safe != nullptr) {
                safe->triggerClick();
            }
        };
    };
    const auto toggled = [](juce::Button& button) {
        return [safe = juce::Component::SafePointer<juce::Button>(&button)] { return safe != nullptr && safe->getToggleState() ? State::on : State::off; };
    };
    // The library's tabs.
    for (const auto& [title, index, words] : std::initializer_list<std::tuple<const char*, int, juce::StringArray>> {
             {"Show Sources", 0, {"library", "assets", "files", "media"}},
             {"Show Effects", 1, {"library", "effect list", "browse effects"}},
             {"Show Modulators", 2, {"library", "lfo"}},
         }) {
        entries.push_back({.id = "place:library:" + juce::String(title).fromFirstOccurrenceOf(" ", false, false), .title = title, .kind = Kind::place, .path = "Library", .keywords = words,
            .run = acting([index](MotionEditor& editor) { editor.libraryTabs.setSelectedIndex(index); })});
    }
    // The Scene's tools, as its strip has them (its menu has the rest).
    for (auto* tool : std::initializer_list<juce::Button*> {&sceneTools.move, &sceneTools.rotate, &sceneTools.scale, &sceneTools.anchor, &sceneTools.path, &sceneTools.faces, &sceneTools.fly}) {
        Entry entry {.id = "scene:" + tool->getName(), .title = tool->getName(), .kind = Kind::action, .path = "Scene", .state = toggled(*tool), .run = click(*tool)};
        entry.shortcut = sceneTools.keyFor(*tool);
        if (!tool->isEnabled()) {
            const auto reason = selectionIsCamera() ? juce::String("A camera has no scale or anchor") : juce::String("Not for the selection");
            entry.unavailable = [reason] { return reason; };
        }
        entries.push_back(std::move(entry));
    }
    // The timeline's tools.
    using Tool = MotionTimelineView::Tool;
    for (const auto& [title, tool, key, words] : std::initializer_list<std::tuple<const char*, Tool, const char*, juce::StringArray>> {
             {"Select tool", Tool::move, "V", {"move clips", "arrow"}},
             {"Slip tool", Tool::slip, "S", {"slip content"}},
             {"Stretch tool", Tool::stretch, "R", {"time stretch"}},
             {"Ripple trim tool", Tool::ripple, "B", {"ripple edit"}},
         }) {
        entries.push_back({.id = "timeline:" + juce::String(title), .title = title, .kind = Kind::action, .path = "Timeline", .keywords = words, .shortcut = key,
            .state = [owner, tool] { return owner != nullptr && owner->timeline.currentTool() == tool ? State::chosen : State::other; },
            .run = acting([tool](MotionEditor& editor) { editor.timeline.setTool(tool); })});
    }
    // The Preview's own controls.
    entries.push_back({.id = "scope:" + scopeTools.textureOutput.getName(), .title = scopeTools.textureOutput.getName(), .kind = Kind::action, .path = "Preview",
        .keywords = {"syphon", "spout", "stream", "obs", "send"}, .state = toggled(scopeTools.textureOutput), .run = click(scopeTools.textureOutput)});
    for (auto* tool : std::initializer_list<juce::Button*> {&scopeTools.popout, &scopeTools.fullScreen}) {
        entries.push_back({.id = "scope:" + tool->getName(), .title = tool->getName(), .kind = Kind::action, .path = "Preview", .keywords = {"scope"}, .run = click(*tool)});
    }
}

void MotionEditor::addContextEntries(const juce::PopupMenu& menu, const juce::String& path, std::function<void(int)> choose, std::function<bool(int)> ticked) {
    auto& entries = searchIndex.entries;
    const auto before = static_cast<std::ptrdiff_t>(entries.size());
    std::set<juce::String> titles, keys;
    for (const auto& entry : entries) {
        titles.insert(entry.title.toLowerCase());
        if (entry.shortcut.isNotEmpty()) {
            keys.insert(entry.shortcut);
        }
    }
    addMenuEntries(menu, path, std::move(choose), std::move(ticked));
    // What the menus or keys already give is found there.
    entries.erase(std::remove_if(entries.begin() + before, entries.end(), [&](const Entry& entry) {
        return titles.contains(entry.title.toLowerCase()) || (entry.shortcut.isNotEmpty() && keys.contains(entry.shortcut));
    }), entries.end());
    for (auto entry = entries.begin() + before; entry != entries.end(); ++entry) {
        entry->id = "context:" + entry->id.fromFirstOccurrenceOf("menu:", false, false);
        entry->keywords.add("right-click");
        entry->relevance += 8;
    }
}

void MotionEditor::indexContext() {
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto& project = processor.document.project();
    // The selected clip's menu, as a right-click on it shows it.
    const auto* clip = motion::findClip(project, selection);
    if (clip != nullptr) {
        addContextEntries(timeline.clipMenu(selection), "Clip" + separator + juce::String(clip->name), [owner, id = selection](int result) {
            if (owner != nullptr) {
                owner->timeline.clipMenuChosen(id, result);
            }
        });
    }
    // Its track's, or the selected track's or group's.
    for (const auto& track : project.tracks) {
        const auto holds = std::any_of(track.clips.begin(), track.clips.end(), [this](const auto& candidate) { return candidate.id == selection; });
        if (track.id != selection && !holds) {
            continue;
        }
        addContextEntries(timeline.trackMenu(track.id), "Track" + separator + juce::String(track.name), [owner, id = track.id](int result) {
            if (owner != nullptr) {
                owner->timeline.trackMenuChosen(id, result);
            }
        }, [owner, id = track.id](int item) { return owner != nullptr && tickedIn(owner->timeline.trackMenu(id), item); });
    }
    const auto* group = motion::findGroup(project, selection);
    if (group != nullptr) {
        addContextEntries(timeline.groupMenu(group->id), "Group" + separator + juce::String(group->name), [owner, id = group->id](int result) {
            if (owner != nullptr) {
                owner->timeline.groupMenuChosen(id, result);
            }
        });
    }
    // The selected clip's source, or the one picked in Sources, shown there
    // as it is acted on.
    const auto source = clip != nullptr ? clip->asset : assetLibrary.selectedSource();
    for (const auto& asset : project.assets) {
        if (asset == nullptr || asset->id != source || source == 0) {
            continue;
        }
        addContextEntries(assetLibrary.sourceMenu(source), "Source" + separator + asset->name, [owner, source](int result) {
            if (owner != nullptr) {
                owner->libraryTabs.setSelectedIndex(0);
                owner->assetLibrary.revealAsset(source);
                owner->assetLibrary.sourceMenuChosen(source, result);
            }
        });
    }
    // Each effect Properties shows: its moves and removal.
    const auto on = selectedSearchName.isNotEmpty() ? selectedSearchName : juce::String("Composition");
    for (const auto& [id, name] : effectStack.listedEffects()) {
        addContextEntries(effectStack.effectMenu(id), on + separator + name, [owner, id](int result) {
            if (owner != nullptr) {
                owner->effectStack.effectMenuChosen(id, result);
            }
        });
    }
}

void MotionEditor::indexGoals() {
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto acting = [owner](std::function<void(MotionEditor&)> act) {
        return [owner, act = std::move(act)] {
            if (owner != nullptr) {
                act(*owner);
            }
        };
    };
    const auto& project = processor.document.project();
    const auto target = motion::findPropertyTarget(project, selection);
    const auto visual = target.has_value() && target->kind == motion::TargetKind::clip;
    const auto hasSoundtrack = motion::hasSound(project);
    auto& entries = searchIndex.entries;
    // Goals lead the rows they go to; one for a clip waits, greyed, for one.
    const auto goal = [&](juce::String id, juce::String title, juce::String path, juce::StringArray words, std::function<void()> run, juce::String needs = {}) {
        Entry entry {.id = "goal:" + id, .title = title, .kind = Kind::action, .path = "How to" + (path.isEmpty() ? juce::String() : separator + path), .keywords = words, .run = std::move(run), .relevance = 15};
        if (needs.isNotEmpty()) {
            entry.unavailable = [needs] { return needs; };
        }
        entries.push_back(std::move(entry));
    };
    const auto clipNeeded = visual ? juce::String() : juce::String("Select a clip first");
    const auto noted = [](MotionEditor& editor, const juce::String& text) {
        const juce::Component::SafePointer<MotionEditor> safe(&editor);
        editor.sayAfterSearch(text, "Undo", [safe] {
            if (safe != nullptr) {
                safe->processor.getUndoManager().undo();
            }
        });
    };

    // Keyed goals: keys at the clip's start or end, as one undo step, the
    // property shown in the Graph. `at` is in project seconds from the start
    // (or, below 0, back from the end); `value` is the property's own value
    // there now times `scale`, plus `offset`.
    struct GoalKey {
        std::string property;
        double at;
        double scale, offset;
    };
    const auto keyed = [acting, noted](juce::String name, juce::String done, std::function<std::vector<GoalKey>(double length)> keys) {
        return acting([name, done, keys, noted](MotionEditor& editor) {
            auto& document = editor.processor.document;
            const auto id = editor.selection;
            const auto found = motion::findPropertyTarget(document.project(), id);
            if (!found.has_value() || found->locked) {
                editor.sayAfterSearch(found.has_value() ? "Unlock its track first" : "Select a clip first");
                return;
            }
            // A beat, or a third of a short clip.
            const auto beat = 60.0 / std::max(1.0, document.project().tempo().bpmAt(found->start));
            const auto length = std::min(beat, found->duration / 3);
            // Each key's time in the clip, and its value: the property's own
            // value there now, scaled and offset.
            struct Placed {
                std::string property;
                double local, value;
            };
            std::vector<Placed> placed;
            const auto planned = keys(length);
            for (const auto& key : planned) {
                const auto time = key.at >= 0 ? found->start + key.at : found->end() + key.at;
                const auto local = found->localTime(std::clamp(time, found->start, found->end()));
                const auto* curve = found->curve(key.property);
                const auto spec = motion::specFor(document.project(), id, key.property);
                const auto now = curve != nullptr ? curve->evaluateBase(local) : spec.has_value() ? spec->defaultValue : 0.0;
                placed.push_back({key.property, local, now * key.scale + key.offset});
            }
            const auto changed = !placed.empty() && document.tryEdit(name, [&](motion::Project& updated) {
                for (const auto& key : placed) {
                    auto* curve = motion::ensurePropertyCurve(updated, id, key.property);
                    if (curve == nullptr) {
                        return false;
                    }
                    curve->setKeyValue(key.local, key.value);
                }
                return true;
            });
            if (!changed) {
                editor.sayAfterSearch("Couldn't key that here");
                return;
            }
            editor.modulate(id, planned.front().property, editor.selectionIsCamera());
            noted(editor, done);
        });
    };
    // The value of a property where a key lands, as it will end: the same
    // time's value now (scale 1) or nothing (scale 0).
    const auto fade = [](double from, double to, std::string property, double length, bool atEnd) {
        const auto start = atEnd ? -length : 0.0, end = atEnd ? -1.0e-6 : length;
        return std::vector<GoalKey> {{property, start, from, 0}, {property, end, to, 0}};
    };
    using Waveform = motion::ModulationWaveform;
    using Mode = motion::ModulationMode;
    struct Drive {
        std::string property;
        double amount;
        Mode mode;
    };
    // Modulated goals: a modulator (named for the goal, numbered after the
    // first) driving `drives`, as one undo step, its curve in the Graph.
    // With `whole`, nothing selected drives the Scope's picture instead.
    const auto drive = [acting, noted](juce::String name, motion::Modulation shape, std::vector<Drive> drivesOnClip, juce::String doneOnClip, bool camera, std::vector<Drive> whole = {}, juce::String doneWhole = {}) {
        return acting([name, shape, drivesOnClip, doneOnClip, camera, whole, doneWhole, noted](MotionEditor& editor) {
            auto id = editor.selection;
            auto& document = editor.processor.document;
            const auto drivable = [&document](motion::Id target, const std::vector<Drive>& drives) {
                return std::all_of(drives.begin(), drives.end(), [&](const Drive& each) { return motion::drivableProperty(document.project(), target, each.property); });
            };
            auto drives = drivesOnClip;
            auto done = doneOnClip;
            const auto beam = document.project().beam.id;
            if (!drivable(id, drives) && !whole.empty() && (id == 0 || id == beam) && drivable(beam, whole)) {
                id = beam;
                drives = whole;
                done = doneWhole;
            }
            if (!drivable(id, drives)) {
                editor.sayAfterSearch(camera ? "Select a camera first" : "Select a clip first");
                return;
            }
            motion::Modulator modulator;
            modulator.id = document.newId();
            modulator.name = motion::numberedName(document.project(), name.toStdString(), false);
            modulator.shape = shape;
            std::vector<motion::ModulationRoute> routes;
            for (const auto& each : drives) {
                routes.push_back({document.newId(), modulator.id, id, each.property, each.amount, each.mode});
            }
            document.edit(name, [modulator, routes](motion::Project& project) {
                project.modulators.push_back(modulator);
                project.routes.insert(project.routes.end(), routes.begin(), routes.end());
            });
            editor.modulatorLibrary.refresh();
            editor.modulate(id, drives.front().property, editor.selectionIsCamera());
            noted(editor, done + ": its modulator is in Modulators, its curve in the Graph");
        });
    };
    const auto synced = [](Waveform waveform, double beats) {
        motion::Modulation shape;
        shape.waveform = waveform;
        shape.tempoSync = true;
        shape.beatsPerCycle = beats;
        return shape;
    };
    motion::Modulation loudness;
    loudness.waveform = Waveform::soundtrack;
    auto kick = loudness;
    kick.band = motion::ModulationBand::bass;
    motion::Modulation jitter;
    jitter.waveform = Waveform::noiseSmooth;
    jitter.rateHz = 4;

    // Entrances and exits, keyed at the clip's ends.
    goal("fade-in", "Fade in", "Entrance", {"fade in", "fade up", "appear", "fading in", "dissolve in"},
        keyed("Fade in", "Fades in over its first beat", [fade](double length) { return fade(0, 1, "opacity", length, false); }), clipNeeded);
    goal("fade-out", "Fade out", "Exit", {"fade out", "fade away", "disappear", "fading out", "dissolve out"},
        keyed("Fade out", "Fades out over its last beat", [fade](double length) { return fade(1, 0, "opacity", length, true); }), clipNeeded);
    goal("pop-in", "Pop in", "Entrance", {"pop", "pop up", "bounce in", "scale in", "spring"},
        keyed("Pop in", "Pops in over its first beat", [](double length) {
            std::vector<GoalKey> keys;
            for (const auto* axis : {"scale.x", "scale.y", "scale.z"}) {
                keys.push_back({axis, 0, 0, 0});
                keys.push_back({axis, length * .7, 1.12, 0});
                keys.push_back({axis, length, 1, 0});
            }
            return keys;
        }), clipNeeded);
    goal("grow-in", "Grow in", "Entrance", {"grow", "scale up", "zoom in", "expand"},
        keyed("Grow in", "Grows in over its first beat", [](double length) {
            std::vector<GoalKey> keys;
            for (const auto* axis : {"scale.x", "scale.y", "scale.z"}) {
                keys.push_back({axis, 0, 0, 0});
                keys.push_back({axis, length, 1, 0});
            }
            return keys;
        }), clipNeeded);
    goal("shrink-away", "Shrink away", "Exit", {"shrink", "scale down", "zoom out", "vanish"},
        keyed("Shrink away", "Shrinks away over its last beat", [](double length) {
            std::vector<GoalKey> keys;
            for (const auto* axis : {"scale.x", "scale.y", "scale.z"}) {
                keys.push_back({axis, -length, 1, 0});
                keys.push_back({axis, -1.0e-6, 0, 0});
            }
            return keys;
        }), clipNeeded);
    for (const auto& [side, property, offset] : std::initializer_list<std::tuple<const char*, const char*, double>> {
             {"left", "position.x", -2.2}, {"right", "position.x", 2.2}, {"top", "position.y", 2.2}, {"bottom", "position.y", -2.2}}) {
        const juce::String from(side);
        goal("slide-" + from, "Slide in from the " + from, "Entrance", {"slide", "slide in", "fly in", "swipe in", "enter from " + from},
            keyed("Slide in", "Slides in from the " + from + " over its first beat", [property = std::string(property), offset](double length) {
                return std::vector<GoalKey> {{property, 0, 1, offset}, {property, length, 1, 0}};
            }), clipNeeded);
        entries.back().family = "slide in";
    }

    // Movement that keeps going, from a modulator.
    goal("spin", "Make it spin", "Movement", {"spin", "rotate forever", "keep turning", "revolve", "spinning"},
        drive("Spin", synced(Waveform::saw, 4), {{"rotation.z", 180, Mode::add}}, "Spins once every 4 beats", false), clipNeeded);
    goal("spin-3d", "Spin in 3D", "Movement", {"turntable", "spin around", "rotate in 3d", "revolve"},
        drive("Spin in 3D", synced(Waveform::saw, 8), {{"rotation.y", 180, Mode::add}}, "Turns round once every 8 beats", false), clipNeeded);
    goal("swing", "Swing back and forth", "Movement", {"swing", "sway", "rock", "pendulum", "wobble"},
        drive("Swing", synced(Waveform::sine, 4), {{"rotation.z", 15, Mode::add}}, "Swings 15° each way every 4 beats", false), clipNeeded);
    goal("bob", "Bob up and down", "Movement", {"bob", "float", "hover", "bounce", "up and down"},
        drive("Bob", synced(Waveform::sine, 2), {{"position.y", .08, Mode::add}}, "Bobs up and down every 2 beats", false), clipNeeded);
    goal("breathe", "Breathe", "Movement", {"breathe", "breathing", "throb", "grow and shrink"},
        drive("Breathe", synced(Waveform::sine, 4), {{"scale.x", .08, Mode::multiply}, {"scale.y", .08, Mode::multiply}}, "Breathes in and out every 4 beats", false), clipNeeded);
    goal("flash", "Flash on the beat", "Music", {"flash", "strobe", "blink", "flicker on the beat", "beat flash"},
        drive("Flash", synced(Waveform::square, 1), {{"opacity", 1, Mode::multiply}}, "Flashes on every beat", false), clipNeeded);
    goal("pulse-beat", "Pulse on the beat", "Music", {"pulse", "beat", "throb", "pump", "on the beat"},
        drive("Beat pulse", synced(Waveform::sine, 1), {{"scale.x", .1, Mode::multiply}, {"scale.y", .1, Mode::multiply}}, "Pulses with every beat", false), clipNeeded);
    // With nothing selected, the whole picture brightens with the music.
    const auto wholePicture = selection == 0 || selection == project.beam.id;
    const auto pulseNeeds = !hasSoundtrack ? juce::String("Add a song first") : !visual && !wholePicture ? clipNeeded : juce::String();
    goal("pulse", "Pulse to the music", "Music", {"audio reactive", "react to music", "bounce to the music", "sidechain", "loudness"},
        drive("Pulse", loudness, {{"scale.x", .3, Mode::multiply}, {"scale.y", .3, Mode::multiply}}, "Grows with the music's loudness", false,
            {{"intensity", 1, Mode::multiply}}, "The whole picture brightens with the music's loudness"), pulseNeeds);
    goal("pulse-kick", "Pulse to the kick", "Music", {"kick", "kick drum", "bass drum", "pulse to the bass", "react to the kick", "thump"},
        drive("Kick pulse", kick, {{"scale.x", .3, Mode::multiply}, {"scale.y", .3, Mode::multiply}}, "Grows with the music's bass", false,
            {{"intensity", 1, Mode::multiply}}, "The whole picture brightens with the music's bass"), pulseNeeds);
    const auto* made = motion::generatorFor(project, selection);
    goal("particles-hits", "Burst on the music's hits", "Music", {"fireworks to the music", "burst on the beat", "explode on the kick", "sparks on the drums", "on every hit", "set off"},
        acting([noted](MotionEditor& editor) {
            const auto set = motion::ui::burstWithMusic(editor.processor.document, editor.selection, 0);
            if (set.failed()) {
                editor.sayAfterSearch(set.getErrorMessage());
                return;
            }
            noted(editor, "Bursts at each of the music's hits");
        }),
        made == nullptr || made->kind != motion::GeneratorKind::particles ? juce::String("Select some particles first") : !hasSoundtrack ? juce::String("Add a song first") : juce::String());
    // A colour cycle needs a Colour effect to turn: both go in, one step.
    goal("colour-cycle", "Colour cycle", "Look", {"rainbow", "cycle colours", "hue cycle", "colour shift", "color cycle"},
        acting([noted](MotionEditor& editor) {
            const auto id = editor.selection;
            auto& document = editor.processor.document;
            const auto* definition = motion::effectDefinition("colour");
            if (definition == nullptr || motion::findClip(document.project(), id) == nullptr) {
                editor.sayAfterSearch("Select a clip first");
                return;
            }
            auto effect = motion::makeEffect(document.newId(), *definition);
            motion::Modulator modulator;
            modulator.id = document.newId();
            modulator.name = "Colour cycle";
            modulator.shape.waveform = Waveform::saw;
            modulator.shape.tempoSync = true;
            modulator.shape.beatsPerCycle = 8;
            const motion::ModulationRoute route {document.newId(), modulator.id, effect.id, "hue", 180, Mode::add}; // All the way round.
            const auto made = document.tryEdit("Colour cycle", [&](motion::Project& updated) {
                auto* clip = motion::changeClip(updated, id);
                if (clip == nullptr) {
                    return false;
                }
                clip->effects.push_back(effect);
                updated.modulators.push_back(modulator);
                updated.routes.push_back(route);
                return true;
            });
            if (!made) {
                editor.sayAfterSearch("Couldn't add a Colour effect there");
                return;
            }
            editor.modulatorLibrary.refresh();
            editor.modulate(effect.id, "hue", false);
            noted(editor, "Cycles through every hue each 8 beats, with a Colour effect");
        }),
        clipNeeded);

    // The camera's.
    {
        auto shake = drive("Shake", jitter, {{"rotation.x", .8, Mode::add}, {"rotation.y", .8, Mode::add}}, "Shakes the camera", true);
        goal("shake", "Shake the camera", "Camera", {"camera shake", "shake", "handheld", "jitter"}, std::move(shake),
            selectionIsCamera() ? juce::String() : juce::String("Select a camera first (the Cameras row)"));
    }

    // Guides for what is set by hand.
    goal("path", "Move it along a path", "Movement", {"motion path", "travel", "animate position", "move over time"},
        acting([](MotionEditor& editor) {
            editor.revealForSearch("position.x", "position");
            editor.sayAfterSearch("Key Position at two times or more; Show motion path draws the way it goes in the Scene");
        }),
        clipNeeded);

    // Format, export and the scope itself.
    for (const auto& [name, words, width, height] : std::initializer_list<std::tuple<const char*, juce::StringArray, int, int>> {
             {"vertical", {"portrait", "9:16", "reels", "tiktok", "shorts", "phone"}, 1080, 1920},
             {"square", {"1:1", "instagram post"}, 1024, 1024},
             {"landscape", {"16:9", "widescreen", "youtube", "horizontal"}, 1920, 1080}}) {
        const juce::String shape(name);
        const auto size = juce::String(width) + juce::String::fromUTF8(" \xc3\x97 ") + juce::String(height);
        const auto& settings = project.exportSettings;
        goal("canvas-" + shape, "Make it " + shape, "Format", words,
            acting([noted, width, height, shape, size](MotionEditor& editor) {
                editor.processor.document.edit("Make it " + shape, [width, height](motion::Project& updated) {
                    updated.exportSettings.width = width;
                    updated.exportSettings.height = height;
                });
                noted(editor, "The canvas is " + shape + ": " + size);
            }),
            settings.width == width && settings.height == height ? "It's " + shape + " already (" + size + ")" : juce::String());
        entries.back().family = "canvas goal";
    }
    goal("instagram", "Export for Instagram", "Format", {"instagram", "reels", "tiktok", "social", "phone video", "vertical video"},
        acting([](MotionEditor& editor) {
            const auto& settings = editor.processor.document.mainProject().exportSettings;
            if (settings.width != 1080 || settings.height != 1920) {
                editor.processor.document.edit("Make it vertical", [](motion::Project& updated) {
                    updated.exportSettings.width = 1080;
                    updated.exportSettings.height = 1920;
                });
            }
            editor.exportVideo();
        }));
    goal("oscilloscope", "Set up my oscilloscope", "Scope", {"connect scope", "oscilloscope", "hardware", "real scope", "xy mode", "wiring", "audio interface"},
        acting([](MotionEditor& editor) {
            // Said in the panel, where it is done, rather than over it.
            editor.showOutputPanel("Set Scope signal to XY, then connect X to your scope's horizontal input and Y to its vertical one, in XY mode.");
        }));
}
