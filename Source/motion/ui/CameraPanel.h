#pragma once

#include "MotionStyle.h"
#include "KeyframeButton.h"
#include "EditorTransformFrame.h"

#include "../MotionProcessor.h"
#include "../model/KeyEdit.h"

// A camera's rig, shown above its transform and lens in Properties: what it
// aims at, what carries it, and its shot (position, rotation and lens) keyed
// at the playhead in one click. Cuts live in the timeline's Cameras band.
class MotionCameraRig final : public juce::Component {
public:
    explicit MotionCameraRig(MotionProcessor& owner) : processor(owner) {
        setName("Camera rig");
        for (auto* box : {&lookAt, &parent}) {
            box->setTextWhenNothingSelected("None");
            addAndMakeVisible(box);
        }
        lookAt.setName("Camera look at");
        lookAt.setTitle("Camera look at");
        lookAt.setTooltip("Aim this camera at an object or group; its Z rotation becomes roll");
        parent.setName("Camera parent");
        parent.setTitle("Camera parent");
        // Circling what it looks at is one click from where it's chosen.
        orbit.setButtonText("Orbit");
        orbit.setName("Orbit camera");
        orbit.setTitle("Orbit camera");
        orbit.onClick = [this] { makeOrbit(); };
        addAndMakeVisible(orbit);
        lookAt.onChange = [this] { applyRig(); };
        parent.onChange = [this] { applyRig(); };
        motion::style::inspector::styleHeading(title, "Rig");
        addAndMakeVisible(title);
        for (auto [label, text] : {std::pair {&lookAtLabel, "Look at"}, std::pair {&parentLabel, "Parent"}, std::pair {&shotLabel, "Shot"}}) {
            motion::style::inspector::styleCaption(*label, text);
            addAndMakeVisible(label);
        }
        // What the shot's diamond keys: caption-sized and muted.
        covers.setFont(motion::style::caption());
        covers.setColour(juce::Label::textColourId, osci::Colours::textMuted());
        covers.setBorderSize({});
        covers.setText("Position, rotation and lens", juce::dontSendNotification);
        covers.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(covers);
        // The shot's keys as any property's: a diamond between the previous
        // and next key, in the column the property rows keep theirs.
        keyButton.setName("Key camera shot");
        keyButton.setTitle("Key camera shot");
        keyButton.setColour(motion::ui::KeyframeButton::keyColourId, osci::Colours::text());
        keyButton.setWantsKeyboardFocus(false);
        keyButton.onClick = [this] { toggleKey(); };
        previousKey.setTooltip("Go to the camera's previous key");
        nextKey.setTooltip("Go to the camera's next key");
        previousKey.onClick = [this] { jumpToKey(false); };
        nextKey.onClick = [this] { jumpToKey(true); };
        for (auto* button : std::initializer_list<juce::Component*> {&keyButton, &previousKey, &nextKey}) { addAndMakeVisible(button); }
    }

    // What an orbit did, or why it couldn't, for the status bar.
    std::function<void(const juce::String&)> onOrbit;

    void setCamera(motion::Id id) {
        camera = id;
        refresh();
    }
    // Rows, then the same room under them as a section of properties leaves.
    int preferredHeight() const { return camera == 0 ? 0 : motion::style::inspector::headingHeight + 3 * motion::style::controlHeight + 3 * motion::style::gap + motion::style::padding; }

    void refresh() {
        const auto& project = processor.document.project();
        const auto* found = findCamera(project, camera);
        refreshRig(project, found);
        // One click keys position, rotation and lens together; on a key, it
        // takes it away again.
        const auto keyed = isKeyed(found);
        bool animated = false, earlier = false, later = false;
        const auto now = frameTime();
        forEachShotCurve(found, [&](const motion::Curve& curve) {
            animated = animated || curve.animated();
            for (const auto& key : curve.keyframes()) {
                earlier = earlier || key.time < now - 1.0e-6;
                later = later || key.time > now + 1.0e-6;
            }
        });
        keyButton.setEnabled(found != nullptr);
        keyButton.setState(keyed ? motion::ui::KeyframeButton::State::keyed : animated ? motion::ui::KeyframeButton::State::animated : motion::ui::KeyframeButton::State::unanimated);
        keyButton.setTooltip(keyed ? "Remove the shot's keys at the playhead" : "Key position, rotation and field of view at the playhead");
        previousKey.setVisible(animated);
        nextKey.setVisible(animated);
        previousKey.setEnabled(earlier);
        nextKey.setEnabled(later);
    }
    void resized() override {
        auto area = getLocalBounds();
        title.setBounds(area.removeFromTop(motion::style::inspector::headingHeight));
        area.removeFromTop(motion::style::gap);
        // Choices span the Y and Z columns, like the Scope's overlay.
        const motion::style::PropertyGrid grid(area.getWidth());
        const auto right = grid.value + grid.column, left = grid.column + motion::style::gap;
        for (auto [label, box] : {std::pair<juce::Label*, juce::Component*> {&lookAtLabel, &lookAt}, {&parentLabel, &parent}}) {
            auto row = area.removeFromTop(motion::style::controlHeight);
            area.removeFromTop(motion::style::gap);
            if (box == &lookAt) { orbit.setBounds(row.withTrimmedLeft(right + motion::style::gap)); }
            row = row.withWidth(right);
            label->setBounds(row.removeFromLeft(left));
            box->setBounds(row);
        }
        auto row = area.removeFromTop(motion::style::controlHeight);
        area.removeFromTop(motion::style::gap);
        nextKey.setBounds(row.removeFromRight(12));
        keyButton.setBounds(row.removeFromRight(18));
        previousKey.setBounds(row.removeFromRight(12));
        row = row.withWidth(right);
        shotLabel.setBounds(row.removeFromLeft(left));
        covers.setBounds(row);
    }

private:
    static const motion::Camera* findCamera(const motion::Project& project, motion::Id id) {
        const auto found = std::find_if(project.cameras.begin(), project.cameras.end(), [id](const auto& item) { return item.id == id; });
        return found == project.cameras.end() ? nullptr : &*found;
    }
    double frameTime() const { return processor.document.project().frameTime(processor.position.load()); }
    // Look-at choices: visual clips and groups; parents: groups only.
    void refreshRig(const motion::Project& project, const motion::Camera* found) {
        std::vector<std::pair<motion::Id, juce::String>> targets, parents;
        for (const auto& group : project.groups) {
            targets.emplace_back(group.id, "Group: " + juce::String(group.name));
            parents.emplace_back(group.id, juce::String(group.name));
        }
        for (const auto& track : project.tracks) {
            if (track.kind != motion::TrackKind::visual) { continue; }
            // A composition's instance has no one place to aim at.
            for (const auto& clip : track.clips) {
                if (clip.composition == 0) { targets.emplace_back(clip.id, juce::String(clip.name)); }
            }
        }
        const auto fill = [](juce::ComboBox& box, std::vector<std::pair<motion::Id, juce::String>>& listed, std::vector<std::pair<motion::Id, juce::String>> items, motion::Id current) {
            // Filled at first even when there is nothing to list, so None is
            // a choice drawn as any other, not the empty box's placeholder.
            if (items != listed || box.getNumItems() == 0) {
                listed = std::move(items);
                box.clear(juce::dontSendNotification);
                box.addItem("None", 1);
                for (std::size_t index = 0; index < listed.size(); ++index) { box.addItem(listed[index].second, static_cast<int>(index) + 2); }
            }
            const auto at = std::find_if(listed.begin(), listed.end(), [current](const auto& item) { return item.first == current; });
            box.setSelectedId(at == listed.end() ? 1 : static_cast<int>(at - listed.begin()) + 2, juce::dontSendNotification);
        };
        fill(lookAt, listedTargets, std::move(targets), found != nullptr ? found->target : 0);
        const auto aims = found != nullptr && found->target != 0;
        orbit.setEnabled(aims);
        orbit.setTooltip(aims ? "Circle what it looks at, once every " + juce::String(orbitBeats) + " beats, from where it is now" : "Choose what to look at, then orbit it");
        fill(parent, listedParents, std::move(parents), found != nullptr ? found->parent : 0);
        parent.setEnabled(!listedParents.empty());
    }
    void applyRig() {
        const auto choice = [](const juce::ComboBox& box, const std::vector<std::pair<motion::Id, juce::String>>& listed) {
            const auto index = box.getSelectedId() - 2;
            return index >= 0 && index < static_cast<int>(listed.size()) ? listed[static_cast<std::size_t>(index)].first : motion::Id(0);
        };
        processor.document.setCameraRig(camera, choice(lookAt, listedTargets), choice(parent, listedParents));
        refresh();
    }

    // A new group at what it looks at carries it round, turned by a saw,
    // starting from where it is at the playhead.
    static constexpr double orbitBeats = 16;
    void makeOrbit() {
        auto& document = processor.document;
        const auto& project = document.project();
        const auto* found = findCamera(project, camera);
        if (found == nullptr || found->target == 0) { return; }
        const auto time = frameTime();
        const auto pose = motion::editor::gizmoFrameForCamera(project, camera, time);
        auto centre = motion::editor::clipTransformFrame(project, found->target, time);
        if (!centre.has_value()) { centre = motion::editor::groupTransformFrame(project, found->target, time); }
        if (!pose.has_value() || !centre.has_value()) {
            report(juce::Result::fail("Couldn't find where the camera or what it looks at is right now."));
            return;
        }
        // The saw is at 0 (no turn) at the playhead, so the camera starts where it is.
        const auto beats = project.tempo().beats(time) / orbitBeats;
        const auto phase = 0.5 - (beats - std::floor(beats));
        const auto keyed = std::any_of(found->properties.begin(), found->properties.end(), [](const auto& item) { return juce::String(item.first).startsWith("position.") && item.second.animated(); });
        // The edit replaces the project, and `found` with it.
        const auto said = juce::String(found->name) + " orbits " + lookAt.getText() + " once every " + juce::String(orbitBeats) + " beats" + (keyed ? ". Its position keys made way; Undo brings them back." : ".");
        motion::Id group = 0;
        const auto made = document.orbitCamera(camera, found->target, centre->worldOrigin, pose->parent.worldOrigin - centre->worldOrigin, orbitBeats, phase, group);
        if (made.failed()) {
            report(made);
            return;
        }
        if (onOrbit) { onOrbit(said); }
    }
    void report(const juce::Result& result) {
        if (onOrbit && result.failed()) { onOrbit(result.getErrorMessage()); }
    }

    // A key on every camera property at the playhead (linked ones follow
    // their source and are left alone).
    // The shot: where the camera is, which way it looks and its lens; not
    // what it hides or how it shades, which are keyed on their own.
    static bool isShot(std::string_view property) { return property.starts_with("position.") || property.starts_with("rotation.") || property == "fov"; }
    template <typename Visit>
    static void forEachShotCurve(const motion::Camera* found, Visit&& visit) {
        if (found == nullptr) { return; }
        for (const auto& [property, curve] : found->properties) {
            if (isShot(property)) { visit(curve); }
        }
    }
    bool isKeyed(const motion::Camera* found) const {
        if (found == nullptr) { return false; }
        const auto time = frameTime();
        return std::all_of(motion::cameraPropertySpecs.begin(), motion::cameraPropertySpecs.end(), [&](const auto& spec) {
            if (!isShot(spec.id)) { return true; }
            const auto curve = found->properties.find(spec.id);
            return curve != found->properties.end() && (curve->second.link.has_value() || curve->second.hasKeyAt(time));
        });
    }
    void jumpToKey(bool forward) {
        const auto now = frameTime();
        std::optional<double> best;
        forEachShotCurve(findCamera(processor.document.project(), camera), [&](const motion::Curve& curve) {
            for (const auto& key : curve.keyframes()) {
                const bool candidate = forward ? key.time > now + 1.0e-6 : key.time < now - 1.0e-6;
                if (candidate && (!best.has_value() || (forward ? key.time < *best : key.time > *best))) { best = key.time; }
            }
        });
        if (best.has_value()) { processor.seek(std::clamp(*best, 0.0, processor.document.project().duration)); }
    }
    void toggleKey() {
        const auto* found = findCamera(processor.document.project(), camera);
        if (found == nullptr) { return; }
        const auto time = frameTime();
        const auto keyed = isKeyed(found);
        const auto id = camera;
        processor.document.edit(keyed ? "Remove camera keys" : "Key camera", [id, time, keyed](motion::Project& project) {
            for (auto& item : project.cameras) {
                if (item.id != id) { continue; }
                for (const auto& spec : motion::cameraPropertySpecs) {
                    if (!isShot(spec.id)) { continue; }
                    auto& curve = item.properties[std::string(spec.id)];
                    // Without keys the camera keeps the pose it had here.
                    if (!curve.link.has_value()) { motion::keyedit::setKeyed(curve, time, !keyed); }
                }
            }
        });
        refresh();
    }

    MotionProcessor& processor;
    motion::Id camera = 0;
    juce::ComboBox lookAt, parent;
    juce::TextButton orbit;
    juce::Label title, lookAtLabel, parentLabel, shotLabel, covers;
    std::vector<std::pair<motion::Id, juce::String>> listedTargets, listedParents;
    motion::ui::KeyframeButton keyButton;
    motion::style::ChevronButton previousKey {"Previous camera key", false}, nextKey {"Next camera key", true};
};
