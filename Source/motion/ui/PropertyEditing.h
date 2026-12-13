#pragma once

#include "DocumentMenu.h"
#include "KeyframeButton.h"
#include "PreviewGesture.h"
#include "TypedNumber.h"

#include "../model/KeyEdit.h"
#include "../model/ModulationGraph.h"
#include "../model/PropertySchema.h"
#include <set>

namespace motion::ui {
// How a property is edited wherever it shows: a row of Properties, an
// effect's parameter, a value typed into search. Edits land at one time, the
// selected key's when there is one, else the playhead's frame; a drag or a
// picker is one undo step named for what it changed; keys are added, removed
// and stepped between the same way. A row may be several properties edited
// together (Position's X, Y and Z).
class PropertyEditing {
public:
    using Values = std::vector<std::pair<std::string, double>>;
    using RowOf = std::function<std::vector<std::string>(const std::string&)>;

    PropertyEditing(Document& owner, std::function<double()> playheadTime, std::function<void(double)> seekTo)
        : document(owner), playhead(std::move(playheadTime)), seek(std::move(seekTo)) {}

    // A key selected elsewhere (a motion-path key) in a target's own time.
    std::function<std::optional<double>(Id)> selectedKeyTime;
    // After an edit at that time, so a selected key stays selected.
    std::function<void()> onKeyTimeEdited;
    // An edited or keyed property, whose curve the Graph shows.
    std::function<void(Id, const std::string&)> onPropertySelected;
    // The properties of the row `property` is edited in, itself included;
    // unset, each value is its own.
    RowOf rowOf;

    // Where in a target's own time its edits land: a drag's, while one is
    // under way; else the selected key's; else the playhead's frame.
    double editTime(const PropertyTarget& target) const {
        if (gesture.active() && target.id == gestureTarget) { return gestureTime; }
        if (selectedKeyTime) {
            const auto selected = selectedKeyTime(target.id);
            if (selected.has_value()) { return *selected; }
        }
        return target.localTime(document.project().frameTime(playhead()));
    }
    // What edits start from: the project as a drag began, else as it is.
    const Project& basis() const { return gesture.active() ? gesture.start() : document.project(); }

    // A property's value at its edit time before what drives it; `fallback`
    // (its default) when the project never stored it.
    double value(Id target, std::string_view property, double fallback) const {
        const auto found = findPropertyTarget(document.project(), target);
        const auto* curve = found.has_value() ? found->curve(property) : nullptr;
        return curve != nullptr ? curve->evaluateBase(editTime(*found)) : fallback;
    }

    // How a row shows at its edit time: its diamond (filled when every
    // property it edits has a key there), whether there are keys to step to,
    // and whether something drives it.
    struct State {
        KeyframeButton::State key = KeyframeButton::State::unanimated;
        bool animated = false, earlier = false, later = false, driven = false, locked = false;
    };
    State state(Id target, const std::vector<std::string>& properties) const {
        State shown;
        const auto& project = document.project();
        const auto found = findPropertyTarget(project, target);
        if (!found.has_value()) { return shown; }
        const auto time = editTime(*found);
        auto allKeyed = true;
        for (const auto& property : properties) {
            shown.driven = shown.driven || isDriven(project, target, property);
            const auto* curve = found->curve(property);
            if (curve == nullptr) { continue; }
            shown.animated = shown.animated || curve->animated();
            allKeyed = allKeyed && curve->hasKeyAt(time);
        }
        shown.key = allKeyed && shown.animated ? KeyframeButton::State::keyed : shown.animated ? KeyframeButton::State::animated : KeyframeButton::State::unanimated;
        shown.earlier = neighbourKey(*found, properties, time, false).has_value();
        shown.later = neighbourKey(*found, properties, time, true).has_value();
        shown.locked = found->locked;
        return shown;
    }

    // A drag (or a picker): begun on `property`, shown live as it moves, and
    // one undo step named `label` as it ends; cancelled, nothing changed.
    void begin(Id target, const std::string& property) {
        cancel();
        const auto found = findPropertyTarget(document.project(), target);
        if (!found.has_value() || found->locked) { return; }
        gestureTime = editTime(*found);
        gesture.begin();
        gestureTarget = target;
        if (onPropertySelected) { onPropertySelected(target, property); }
    }
    void preview(const Values& values) {
        if (!gesture.active()) { return; }
        // The project changed under the drag (an undo, a finished import):
        // the drag ends rather than rebuild from what it started on.
        if (gesture.stale()) {
            gesture.reset();
            return;
        }
        auto updated = gesture.start();
        const auto changed = write(updated, gestureTarget, values, gestureTime, rowOf);
        gesture.show(std::move(updated), changed);
    }
    void end(const juce::String& label) {
        if (gesture.commit(label) && onKeyTimeEdited) { onKeyTimeEdited(); }
    }
    void cancel() { gesture.cancel(); }

    // A typed or stepped value: one edit named `label`; steps in a row are
    // one undo step. Nothing is recorded when nothing changed.
    void commit(Id target, const Values& values, const juce::String& label) {
        const auto found = findPropertyTarget(document.project(), target);
        if (!found.has_value() || found->locked || values.empty()) { return; }
        const auto time = editTime(*found);
        document.tryEditCoalesced(label, "property:" + juce::String(target) + ":" + juce::String(values.front().first),
            [&](Project& project) { return write(project, target, values, time, rowOf); });
        if (onPropertySelected) { onPropertySelected(target, values.front().first); }
        if (onKeyTimeEdited) { onKeyTimeEdited(); }
    }
    // A property's value as its field shows it ("0.50", "-6.0 dB"); and how
    // `typed` would read once taken, empty when it isn't a value it takes.
    juce::String text(Id target, std::string_view property) const {
        const auto spec = specFor(document.project(), target, property);
        return spec.has_value() ? formatValue(*spec, value(target, property, spec->defaultValue)) : juce::String();
    }
    juce::String reading(Id target, std::string_view property, const juce::String& typed) const {
        const auto spec = specFor(document.project(), target, property);
        const auto parsed = spec.has_value() ? parseValue(*spec, typed) : std::nullopt;
        return parsed.has_value() ? formatValue(*spec, spec->clamp(*parsed)) : juce::String();
    }
    // `typed` into `property` as its field would take it; false when it
    // isn't a value it takes, or the target is locked.
    bool type(Id target, const std::string& property, const juce::String& typed) {
        const auto spec = specFor(document.project(), target, property);
        const auto parsed = spec.has_value() ? parseValue(*spec, typed) : std::nullopt;
        const auto found = findPropertyTarget(document.project(), target);
        if (!parsed.has_value() || !found.has_value() || found->locked) { return false; }
        commit(target, {{property, spec->clamp(*parsed)}}, "Change " + juce::String(spec->label.data(), spec->label.size()));
        return true;
    }
    // A click's edit (a tile): an undo step of its own.
    void set(Id target, const Values& values, const juce::String& label) {
        const auto found = findPropertyTarget(document.project(), target);
        if (!found.has_value() || found->locked) { return; }
        const auto time = editTime(*found);
        document.edit(label, [&](Project& project) { write(project, target, values, time, rowOf); });
        if (onKeyTimeEdited) { onKeyTimeEdited(); }
    }

    // Keys every property of a row at its edit time, or removes their keys
    // there when each has one: "Key position", "Remove opacity key".
    void toggleKeys(Id target, const std::vector<std::string>& properties, const juce::String& what) {
        cancel();
        const auto found = findPropertyTarget(document.project(), target);
        if (!found.has_value() || found->locked || properties.empty()) { return; }
        const auto time = editTime(*found);
        const auto allKeyed = std::all_of(properties.begin(), properties.end(), [&](const auto& property) {
            const auto* curve = found->curve(property);
            return curve != nullptr && curve->hasKeyAt(time);
        });
        const auto keys = properties.size() > 1 ? " keys" : " key";
        document.edit(allKeyed ? "Remove " + what + keys : "Key " + what, [&](Project& project) {
            for (const auto& property : properties) {
                auto* curve = editableCurve(project, target, property);
                if (curve != nullptr) { keyedit::setKeyed(*curve, time, !allKeyed); }
            }
        });
        if (onPropertySelected) { onPropertySelected(target, properties.front()); }
        if (onKeyTimeEdited) { onKeyTimeEdited(); }
    }

    // A row's menu, at `anchor` (or the pointer): Reset to `defaults`, keys
    // gone, and removing its keyframes, the value at the playhead kept.
    void showMenu(juce::Component& anchor, bool atPointer, Id target, const Values& defaults, const juce::String& what) {
        const auto& project = document.project();
        const auto found = findPropertyTarget(project, target);
        if (!found.has_value()) { return; }
        std::vector<std::string> properties;
        bool animated = false, changed = false, driven = false;
        for (const auto& [property, initial] : defaults) {
            properties.push_back(property);
            const auto* curve = found->curve(property);
            animated = animated || (curve != nullptr && curve->animated());
            changed = changed || (curve != nullptr && (curve->animated() || std::abs(curve->base - initial) > 1.0e-9));
            driven = driven || isDriven(project, target, property);
        }
        juce::PopupMenu menu;
        menu.addItem(2, "Reset " + what, changed && !found->locked);
        menu.addItem(1, "Remove " + what + " keyframes", animated && !found->locked);
        // Reset keeps what drives it: said, so a value still moving isn't a surprise.
        if (driven) {
            menu.addSeparator();
            menu.addItem(3, "Modulation stays (remove it in the Graph)", false);
        }
        auto options = juce::PopupMenu::Options().withTargetComponent(&anchor);
        if (atPointer) { options = options.withMousePosition(); }
        showDocumentMenu(menu, anchor, document, options, [this, target, properties, defaults, what](int result) {
            if (result == 1) { document.removeKeyframes(target, properties, playhead(), what); }
            if (result == 2) { document.resetProperties(target, defaults, what); }
        });
    }

    // Moves the playhead to a row's nearest key after (or before) its edit time.
    void jump(Id target, const std::vector<std::string>& properties, bool forward) {
        const auto found = findPropertyTarget(document.project(), target);
        if (!found.has_value() || found->rate == 0) { return; }
        const auto best = neighbourKey(*found, properties, editTime(*found), forward);
        if (best.has_value()) { seek(std::clamp(found->projectTime(*best), 0.0, document.project().duration)); }
    }

private:
    // The nearest key of any of `properties` after (or before) `time`, never one at it.
    static std::optional<double> neighbourKey(const PropertyTarget& target, const std::vector<std::string>& properties, double time, bool forward) {
        std::optional<double> best;
        for (const auto& property : properties) {
            const auto* curve = target.curve(property);
            if (curve == nullptr) { continue; }
            for (const auto& key : curve->keyframes()) {
                const auto beyond = !sameTime(key.time, time) && (forward ? key.time > time : key.time < time);
                if (beyond && (!best.has_value() || (forward ? key.time < *best : key.time > *best))) { best = key.time; }
            }
        }
        return best;
    }
    // Writes `values` at `time`, making curves the project never stored;
    // true when any changed. Each row written (`rowOf`) then keys together,
    // as the Scene keys a drag (keyedit::keyTogether).
    static bool write(Project& project, Id target, const Values& values, double time, const RowOf& rowOf) {
        auto changed = false;
        for (const auto& [property, value] : values) {
            auto* curve = editableCurve(project, target, property);
            if (curve == nullptr) { continue; }
            const auto before = *curve;
            keyedit::setValue(*curve, time, value);
            changed = changed || !before.sameAuthoring(*curve);
        }
        if (!rowOf) { return changed; }
        std::set<std::vector<std::string>> rows;
        for (const auto& [property, value] : values) { rows.insert(rowOf(property)); }
        for (const auto& row : rows) {
            // Only a row with something animated: a still row stays unstored.
            const auto found = findPropertyTarget(project, target);
            const auto animated = found.has_value() && std::any_of(row.begin(), row.end(), [&](const std::string& property) {
                const auto* curve = found->curve(property);
                return curve != nullptr && curve->animated();
            });
            if (!animated) { continue; }
            std::vector<Curve*> curves;
            for (const auto& property : row) { curves.push_back(editableCurve(project, target, property)); }
            changed = keyedit::keyTogether(curves, time) || changed;
        }
        return changed;
    }

    Document& document;
    std::function<double()> playhead;
    std::function<void(double)> seek;
    PreviewGesture gesture {document};
    Id gestureTarget = 0;
    double gestureTime = 0;
};
}
