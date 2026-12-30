#include "TimelineView.h"
#include "MenuIcons.h"
#include "../model/KeyEdit.h"

// Key lanes: the keys a clip's properties have, selected, dragged, eased,
// added and deleted in place.

namespace {
// Each key's owner (a clip, an effect...) and its clock, through which its
// content time maps to the timeline's.
template <typename ProjectType>
auto ownerOf(ProjectType& project, motion::Id owner) { return motion::findPropertyTarget(project, owner); }
// Calls change(curve, key) for each of `keys` whose curve exists; true if any did.
template <typename Keys, typename Change>
bool changeKeys(motion::Project& project, const Keys& keys, Change&& change) {
    bool any = false;
    for (const auto& key : keys) {
        auto* curve = motion::findPropertyCurve(project, key.owner, key.property);
        if (curve != nullptr) { any = change(*curve, key) || any; }
    }
    return any;
}
}

std::optional<MotionTimelineView::KeyRef> MotionTimelineView::keyAt(juce::Point<int> point) const {
    const auto* lane = laneAtY(point.y);
    if (lane == nullptr || point.x < namesWidth) { return std::nullopt; }
    const auto& project = processor.document.project();
    std::optional<KeyRef> best;
    auto bestDistance = 7.0;
    for (const auto owner : lane->owners) {
        const auto target = ownerOf(project, owner);
        const auto* curve = target.has_value() ? target->curve(lane->property) : nullptr;
        if (curve == nullptr || target->clock().rate == 0) { continue; }
        for (const auto& key : curve->keyframes()) {
            const auto distance = std::abs(timeX(target->projectTime(key.time)) - point.x);
            if (distance < bestDistance) { bestDistance = distance; best = KeyRef{owner, lane->property, key.time}; }
        }
    }
    return best;
}

// Every key on every lane shown, scrolled into view or not.
std::vector<MotionTimelineView::KeyRef> MotionTimelineView::allLaneKeys() const {
    std::vector<KeyRef> result;
    const auto& project = processor.document.project();
    for (const auto& row : rows) {
        if (!row.isLane()) { continue; }
        for (const auto owner : row.owners) {
            const auto target = ownerOf(project, owner);
            const auto* curve = target.has_value() ? target->curve(row.property) : nullptr;
            if (curve == nullptr || target->clock().rate == 0) { continue; }
            for (const auto& key : curve->keyframes()) { result.push_back({owner, row.property, key.time}); }
        }
    }
    return result;
}

std::vector<MotionTimelineView::KeyRef> MotionTimelineView::keysInside(juce::Rectangle<int> area) const {
    std::vector<KeyRef> result;
    const auto& project = processor.document.project();
    for (int visible = firstVisibleRow(); visible < static_cast<int>(rows.size()); ++visible) {
        const auto& row = rows[static_cast<std::size_t>(visible)];
        const auto y = rowY(visible);
        if (!row.isLane() || y + laneHeight / 2 < area.getY() || y + laneHeight / 2 > area.getBottom()) { continue; }
        for (const auto owner : row.owners) {
            const auto target = ownerOf(project, owner);
            const auto* curve = target.has_value() ? target->curve(row.property) : nullptr;
            if (curve == nullptr || target->clock().rate == 0) { continue; }
            for (const auto& key : curve->keyframes()) {
                const auto x = timeX(target->projectTime(key.time));
                if (x >= area.getX() && x <= area.getRight()) { result.push_back({owner, row.property, key.time}); }
            }
        }
    }
    return result;
}

void MotionTimelineView::dragKeys(int x, juce::ModifierKeys modifiers) {
    auto* keyDrag = active<KeyDrag>();
    if (keyDrag == nullptr) { return; }
    if (edit.stale()) { gesture = {}; edit.reset(); return; }
    // Pressed and not yet moved: nothing is picked that wasn't.
    if (x == keyDrag->downX && !edit.changed()) { return; }
    const auto& before = edit.start();
    const auto grabbed = ownerOf(before, keyDrag->grabbed.owner);
    if (!grabbed.has_value()) { return; }
    const auto timing = grabbed->clock();
    if (timing.rate == 0) { return; }
    const auto grabbedTime = timing.projectTime(keyDrag->grabbed.time);
    auto delta = (x - keyDrag->downX) / pixelsPerSecond;
    if (delta != 0) {
        const auto wanted = snapEdge(grabbedTime + delta, modifiers, before, {}, &keyDrag->keys);
        const auto landing = keyDrag->within.has_value() ? keyDrag->within->clipValue(wanted) : wanted;
        if (landing != wanted) { snapGuide.reset(); }
        delta = landing - grabbedTime;
    }
    auto updated = before;
    if (delta != 0 && !motion::moveKeys(updated, keyDrag->keys, delta)) { return; }
    selectedKeys = keyDrag->keys;
    for (auto& key : selectedKeys) {
        const auto owner = ownerOf(before, key.owner);
        if (owner.has_value()) { key.time = motion::movedKeyTime(owner->clock(), key.time, delta); }
    }
    edit.show(std::move(updated), delta != 0);
    repaint();
}

bool MotionTimelineView::nudgeSelectedKeys(int frames) {
    if (active<KeyDrag>() != nullptr) { return true; }
    const auto& project = processor.document.project();
    const auto delta = frames / (project.frameRate > 0 ? project.frameRate : 30.0);
    const auto keys = selectedKeys;
    // Where each selected key lands, through its clip's own timing.
    auto moved = keys;
    for (auto& key : moved) {
        const auto owner = ownerOf(project, key.owner);
        if (owner.has_value()) { key.time = motion::movedKeyTime(owner->clock(), key.time, delta); }
    }
    // Nothing moves onto another key, nor when a key's track is locked.
    const auto nudged = processor.document.tryEditCoalesced(keys.size() > 1 ? "Nudge keys" : "Nudge key", "timeline.nudge.keys", [&keys, delta](motion::Project& updated) { return motion::moveKeys(updated, keys, delta); });
    if (nudged) { selectedKeys = std::move(moved); }
    repaint();
    return true;
}

bool MotionTimelineView::nudgeSelectedClips(int frames) {
    if (gesture.index() != 0) { return true; }
    const auto& project = processor.document.project();
    const auto delta = frames / (project.frameRate > 0 ? project.frameRate : 30.0);
    report(processor.document.nudgeClips({selectedClips.begin(), selectedClips.end()}, delta));
    repaint();
    return true;
}

bool MotionTimelineView::easeSelectedKeys(bool in, bool out) {
    if (selectedKeys.empty()) { return false; }
    const auto keys = selectedKeys;
    const auto eased = processor.document.tryEdit(in && out ? "Easy ease" : (in ? "Easy ease in" : "Easy ease out"), [&keys, in, out](motion::Project& project) {
        if (motion::keysLocked(project, keys)) { return false; }
        return changeKeys(project, keys, [in, out](motion::Curve& curve, const KeyRef& key) { return motion::easeKey(curve, key.time, in, out); });
    });
    repaint();
    return eased;
}

void MotionTimelineView::deleteSelectedKeys() {
    const auto keys = selectedKeys;
    const auto removed = processor.document.tryEdit(keys.size() > 1 ? "Delete keys" : "Delete key", [&keys](motion::Project& project) {
        if (motion::keysLocked(project, keys)) { return false; }
        return changeKeys(project, keys, [](motion::Curve& curve, const KeyRef& key) { return curve.removeKey(key.time); });
    });
    if (removed) { selectedKeys.clear(); }
    repaint();
}

void MotionTimelineView::addKeyAt(const Row& lane, int x, juce::ModifierKeys modifiers) {
    const auto& project = processor.document.project();
    const auto time = snapTime(timeAt(x), modifiers);
    // The owner whose span holds the time (a later one wins, as it draws on top).
    std::optional<motion::Id> owner;
    double local = 0;
    for (const auto candidate : lane.owners) {
        const auto target = ownerOf(project, candidate);
        if (!target.has_value() || target->locked || time < target->start || time > target->end()) { continue; }
        owner = candidate;
        local = target->localTime(time);
    }
    if (!owner.has_value()) { return; }
    const auto id = *owner;
    const auto property = lane.property;
    const auto added = processor.document.tryEdit("Add key", [&](motion::Project& updated) {
        auto* curve = motion::findPropertyCurve(updated, id, property);
        if (curve == nullptr) { return false; }
        curve->setKeyValue(local, curve->evaluateBase(local));
        return true;
    });
    if (added) { selectedKeys = {{id, property, local}}; }
    repaint();
}

void MotionTimelineView::showKeyMenu() {
    if (selectedKeys.empty()) { return; }
    juce::PopupMenu menu;
    for (std::size_t index = 0; index < motion::interpolationCount; ++index) {
        const auto interpolation = static_cast<motion::Interpolation>(index);
        if (interpolation == motion::Interpolation::hop && !canHop()) { continue; }
        juce::PopupMenu::Item item(motion::interpolationLabels[index]);
        item.itemID = static_cast<int>(index) + 1;
        item.image = motion::ui::menu_icons::interpolation(interpolation);
        menu.addItem(std::move(item));
    }
    menu.addSeparator();
    // In line with the shapes' names.
    juce::PopupMenu::Item remove("Delete");
    remove.itemID = 10;
    remove.image = motion::ui::menu_icons::blank();
    menu.addItem(std::move(remove));
    motion::ui::showDocumentMenu(menu, *this, processor.document, juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(), [this](int result) {
        if (result == 10) { deleteSelectedKeys(); return; }
        setSelectedInterpolation(static_cast<motion::Interpolation>(result - 1));
    });
}

bool MotionTimelineView::setSelectedInterpolation(motion::Interpolation shape) {
    const auto keys = selectedKeys;
    return processor.document.tryEdit("Change key interpolation", [&](motion::Project& project) {
        // Keys on locked tracks keep theirs; the others change.
        std::vector<KeyRef> open;
        std::copy_if(keys.begin(), keys.end(), std::back_inserter(open), [&project](const auto& key) { return !motion::keysLocked(project, std::array {key}); });
        bool any = false;
        for (const auto& key : open) { any = motion::setKeyInterpolation(project, key.owner, key.property, key.time, shape) || any; }
        return any;
    });
}
