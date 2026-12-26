#include "PropertyInspector.h"
#include "SourceKind.h"
#include "../model/KeyEdit.h"
#include "DocumentMenu.h"
#include "ModulatorPanels.h"
#include "../model/LightPresets.h"
#include "../../parser/FileFormatRegistry.h"

namespace {
// How a surface can draw itself: a tile each, turning its property on.
struct SurfaceStyle {
    std::string_view property, name, tooltip;
    motion::ui::pictures::SurfaceLook look;
};
using Look = motion::ui::pictures::SurfaceLook;
constexpr std::array<SurfaceStyle, 6> surfaceStyles {{
    {"edges", "Edges", "Its own edges, as it is made", Look::edges},
    {"outline", "Outline", "Its outline, where it turns away from the eye", Look::outline},
    {"spiral", "Spiral", "A spiral winding round it from bottom to top, or in from its edge when it is flat", Look::spiral},
    {"noise", "Noise", "Contours of noise, which can morph as it plays (Noise flow)", Look::noise},
    {"slices", "Slices", "Level slices through it", Look::slices},
    {"rings", "Rings", "Rings centred on its front", Look::rings},
}};

}

MotionPropertyInspector::MotionPropertyInspector(MotionProcessor& owner)
    : editing(owner.document, [this] { return processor.position.load(); }, [this](double time) { processor.seek(time); }), processor(owner) {
    setName("Property inspector");
    // A typed value keys its whole row (Rotation's X, Y and Z) together.
    editing.rowOf = [this](const std::string& property) {
        for (const auto& row : rows) {
            const auto properties = propertiesOf(*row);
            if (std::find(properties.begin(), properties.end(), property) != properties.end()) { return properties; }
        }
        return std::vector<std::string> {property};
    };
    viewport.setViewedComponent(&content, false);
    motion::style::fadeScrolling(viewport);
    addAndMakeVisible(viewport);
    // Title and kind sit in the panel's 30 px header, on the Scene's and
    // Scope's baseline.
    title.setFont(motion::style::title());
    title.setName("Inspector title");
    title.setBorderSize({});
    kind.setBorderSize({});
    title.onTextChange = [this] {
        const auto text = title.getText().trim();
        if (onRename && text.isNotEmpty()) { onRename(target, text); }
        refresh();
    };
    kind.setFont(motion::style::caption());
    kind.setColour(juce::Label::textColourId, osci::Colours::textMuted());
    kind.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(title);
    addAndMakeVisible(kind);
}

void MotionPropertyInspector::setLead(juce::Component* component, std::function<int()> height) {
    if (component == lead) { return; }
    if (lead != nullptr) { content.removeChildComponent(lead); }
    lead = component;
    leadHeight = std::move(height);
    if (lead != nullptr) { content.addChildComponent(lead); }
    layoutContent();
}

void MotionPropertyInspector::setTrail(juce::Component* component, std::function<int()> height, juce::String title, bool fullWidth) {
    trailTitle = std::move(title);
    trailFullWidth = fullWidth;
    if (component == trail) { layoutContent(); return; }
    if (trail != nullptr) { content.removeChildComponent(trail); }
    trail = component;
    trailHeight = std::move(height);
    if (trail != nullptr) { content.addChildComponent(trail); }
    layoutContent();
}

void MotionPropertyInspector::setHeading(std::optional<std::pair<juce::String, juce::String>> value) {
    if (value == heading) { return; }
    heading = std::move(value);
    refresh();
}

void MotionPropertyInspector::reveal(juce::Component& component, osci::RevealOptions options) {
    layoutContent();
    // Marked in motion's green, not the shared accent.
    if (!options.colour.has_value()) {
        options.colour = motion::style::accent();
    }
    osci::reveal(component, std::move(options));
}

void MotionPropertyInspector::setTarget(motion::Id id) {
    if (id != target) {
        title.hideEditor(true);
        target = id;
        editing.cancel();
    }
    refresh();
}

void MotionPropertyInspector::setSelectionCount(std::size_t count) {
    if (count == selectionCount) { return; }
    selectionCount = count;
    refresh();
}

void MotionPropertyInspector::refresh() {
    const auto found = motion::findPropertyTarget(processor.document.project(), target);
    const bool editable = found.has_value() && found->kind != motion::TargetKind::effect;

    listed.clear();
    if (editable) {
        // In use: away from its default, keyed, or driven.
        const auto inUse = [&](const motion::PropertySpec& spec) {
            const std::string id(spec.id);
            if (isDriven(id)) { return true; }
            const auto* curve = found->curve(id);
            return curve != nullptr && (curve->animated() || std::abs(curve->evaluateBase(0) - spec.defaultValue) > 1.0e-9);
        };
        // A property that does nothing here (Lit by lights with no light, a
        // light's opacity) shows only while in use. The Graph still lists it.
        // Once shown, such a row stays while the same thing is selected: a
        // drag back to the default must not take the field from under it.
        if (keptFor != target) {
            keptRows.clear();
            keptFor = target;
        }
        const auto used = [&](const motion::PropertySpec& spec) {
            const std::string id(spec.id);
            if (keptRows.contains(id) || inUse(spec)) {
                keptRows.insert(id);
                return true;
            }
            return false;
        };
        const auto& document = processor.document;
        for (const auto& property : motion::propertiesOf(document.project(), target, motion::projectHasLight(document.mainProject()))) {
            if (property.relevant || used(property.spec)) { listed.push_back(property); }
        }
    }
    const auto modes = currentModes();
    motionModes = modes.has_value();
    auto signature = editable ? juce::String(static_cast<int>(found->kind)) + juce::String(static_cast<int>(motionModes)) : juce::String();
    // Every spec, not only how many: two Lua clips can read different sliders,
    // and each fractal has its own default depth.
    for (const auto& [spec, section, makes, relevant] : listed) {
        signature << ":" << juce::String(spec.id.data(), spec.id.size()) << "=" << spec.minimum << "," << spec.maximum << "," << spec.defaultValue << "," << spec.step;
    }
    // Two generators with as many parameters still differ.
    if (editable) {
        const auto* generator = targetGenerator();
        if (generator != nullptr) { signature << ":" << juce::String(generator->id.data(), generator->id.size()); }
    }
    if (signature != layoutSignature) {
        layoutSignature = signature;
        build();
    }
    for (auto& row : rows) {
        if (row->mode == nullptr || !modes.has_value() || (row->group != "Position" && row->group != "Rotation")) { continue; }
        const bool path = row->group == "Position";
        const bool on = path ? modes->first : modes->second;
        const std::string prefix = path ? "position." : "rotation.";
        const auto* x = found->curve(prefix + "x");
        const auto* y = found->curve(prefix + "y");
        const auto* z = found->curve(prefix + "z");
        const bool keyed = x != nullptr && y != nullptr && z != nullptr && (x->animated() || y->animated() || z->animated());
        const auto times = [](const motion::Curve& curve) {
            std::vector<double> result;
            for (const auto& key : curve.keyframes()) { result.push_back(key.time); }
            return result;
        };
        row->misaligned = on && keyed && (times(*x) != times(*y) || times(*x) != times(*z));
        row->mode->setToggleState(on, juce::dontSendNotification);
        row->mode->setOnColour(row->misaligned ? osci::Colours::warning().withAlpha(.6f) : motion::style::onFill());
        const juce::String base = path ? "One smooth path through the keyed positions, at constant speed." : "Rotate along the shortest arc, free of gimbal lock.";
        row->mode->setTooltip(row->misaligned ? "Paused: X, Y and Z no longer share key times. Click to key every axis at each key time." : base + " Keys all three axes together.");
    }
    title.setEditable(false, editable && found->kind == motion::TargetKind::camera);
    title.setTooltip(editable && found->kind == motion::TargetKind::camera ? "Double-click to rename" : juce::String());
    // With nothing to name, the panel's own name, quietly.
    const auto unnamed = !editable && !heading.has_value();
    title.setColour(juce::Label::textColourId, unnamed ? osci::Colours::textMuted() : osci::Colours::text());
    if (!title.isBeingEdited()) { title.setText(editable ? juce::String::fromUTF8(found->name.data(), static_cast<int>(found->name.size())) : heading.has_value() ? heading->first : juce::String("Properties"), juce::dontSendNotification); }
    // With several clips selected the header says so; edits apply to the
    // one named.
    auto kindText = !editable ? (heading.has_value() ? heading->second : juce::String()) : found->kind == motion::TargetKind::scope ? juce::String() : found->kind == motion::TargetKind::clip ? sourceKind(target)
        : found->kind == motion::TargetKind::group && holdsModels() ? juce::String("3D scene") : juce::String(motion::kindName(found->kind));
    // Never the same word twice: a camera named Camera is just Camera.
    if (kindText.equalsIgnoreCase(title.getText().trim())) { kindText.clear(); }
    const auto shownKind = editable && selectionCount > 1 ? "Editing 1 of " + juce::String(selectionCount) : kindText;
    if (shownKind != kind.getText()) {
        kind.setText(shownKind, juce::dontSendNotification);
        layoutHeader();
    }
    // Children repaint their own changes; only the empty message is painted here.
    const auto wasEmpty = std::exchange(empty, unnamed);
    if (empty != wasEmpty) { repaint(); }
    refreshValues();
}

void MotionPropertyInspector::refreshValues() {
    const auto found = motion::findPropertyTarget(processor.document.project(), target);
    if (!found.has_value() || found->kind == motion::TargetKind::effect) { return; }
    const auto time = editing.editTime(*found);
    // A camera aimed by Look at turns to face its target, so only Z (roll)
    // of its rotation does anything.
    const auto& cameras = processor.document.project().cameras;
    const auto camera = std::find_if(cameras.begin(), cameras.end(), [this](const auto& item) { return item.id == target; });
    const auto aimed = found->kind == motion::TargetKind::camera && camera != cameras.end() && camera->target != 0;
    const auto camerasRow = found->kind == motion::TargetKind::camera;
    for (auto& row : rows) {
        const auto shown = editing.state(target, propertiesOf(*row));
        for (auto& field : row->fields) {
            const auto property = std::string(field->spec.id);
            // Orbit turns it round what it looks at, so it needs Look at.
            const auto unaimedOrbit = camerasRow && !aimed && property == "orbit";
            const auto overridden = (aimed && (property == "rotation.x" || property == "rotation.y")) || unaimedOrbit;
            // A driven value says so down its left edge, in the Graph's lilac.
            field->editor.setAccent(isDriven(property) ? std::optional<juce::Colour>(motion::style::result()) : std::nullopt);
            // A property the project never stored shows its default; the colour
            // particles end in, the one they start in.
            const auto starts = property.starts_with("particles.ends.") ? editing.value(target, "colour." + property.substr(15), field->spec.defaultValue) : field->spec.defaultValue;
            field->editor.setValue(editing.value(target, property, starts));
            // A locked track's values show but do not edit.
            field->editor.setEnabled(!shown.locked && !overridden);
            if (property == "rotation.x" || property == "rotation.y") { field->editor.setTooltip(overridden ? "Look at aims this camera, so it ignores this. Z still rolls it." : juce::String()); }
            if (property == "orbit") { field->editor.setTooltip(unaimedOrbit ? "Orbit turns this camera round what it looks at. Choose Look at first." : "How far round what it looks at this camera has turned"); }
        }
        row->key.setEnabled(!shown.locked);
        if (row->swatch != nullptr) { row->swatch->setEnabled(!shown.locked); }
        if (row->mode != nullptr) { row->mode->setEnabled(!shown.locked); }
        row->showState(shown.key, target);
        // Key navigation shows only once there are keys, lit towards them.
        row->previous.setVisible(shown.animated);
        row->next.setVisible(shown.animated);
        row->previous.setEnabled(shown.earlier);
        row->next.setEnabled(shown.later);
        row->modulate.setToggleState(shown.driven, juce::dontSendNotification);
        if (row->group == "Beam share") {
            const auto share = beamShare ? beamShare(target) : std::nullopt;
            const auto note = !share.has_value() ? juce::String() : *share > .999 ? juce::String("all of the beam")
                : *share <= 0 ? juce::String("not drawn here") : juce::String(std::max(1, juce::roundToInt(*share * 100))) + "% of the beam";
            if (note != row->note) { row->note = note; row->repaint(); }
        }
        if (row->swatch != nullptr) {
            const auto rgb = motion::hsbToRgb(colourOf(*row));
            row->swatch->setColour(juce::Colour::fromFloatRGBA(static_cast<float>(rgb[0]), static_cast<float>(rgb[1]), static_cast<float>(rgb[2]), 1.0f));
        }
    }
    if (refreshTiles(*found, time)) { layoutContent(); }
}

void MotionPropertyInspector::setModulatorDrag(bool active) {
    modulatorDrag = active;
    // Its own rows and its effects' rows alike.
    std::function<void(juce::Component&)> visit = [&](juce::Component& parent) {
        for (auto* child : parent.getChildren()) {
            auto* row = dynamic_cast<motion::ui::PropertyRow*>(child);
            if (row != nullptr) {
                row->setModulatorDrag(active);
            } else {
                visit(*child);
            }
        }
    };
    visit(content);
    if (!active) {
        dropTarget = nullptr;
        if (previewingRoute && onRoutePreview) { onRoutePreview(std::nullopt); }
        previewingRoute = false;
    }
    repaint();
}

std::optional<MotionPropertyInspector::RouteRequest> MotionPropertyInspector::routeRequest(const SourceDetails& details, juce::Component* found) const {
    if (found == nullptr) { return std::nullopt; }
    RouteRequest request;
    request.modulator = static_cast<motion::Id>(details.description.toString().fromFirstOccurrenceOf(":", false, false).getLargeIntValue());
    const auto& properties = found->getProperties();
    request.target = properties.contains("routeTarget") ? static_cast<motion::Id>(properties["routeTarget"].toString().getLargeIntValue()) : target;
    for (const auto& name : juce::StringArray::fromTokens(properties["routeProperties"].toString(), ",", "")) { request.properties.push_back(name.toStdString()); }
    return request;
}

void MotionPropertyInspector::itemDragMove(const SourceDetails& details) {
    if (isEffect(details)) {
        if (onEffectHover) { onEffectHover(true); }
        return;
    }
    auto* found = routeTargetAt(details.localPosition);
    if (found != dropTarget.getComponent()) {
        dropTarget = found;
        // The route plays as it would once dropped.
        const auto request = routeRequest(details, found);
        if ((request.has_value() || previewingRoute) && onRoutePreview) { onRoutePreview(request); }
        previewingRoute = request.has_value();
        repaint();
    }
}

void MotionPropertyInspector::itemDragExit(const SourceDetails& details) {
    if (isEffect(details)) {
        if (onEffectHover) { onEffectHover(false); }
        return;
    }
    dropTarget = nullptr;
    if (previewingRoute && onRoutePreview) { onRoutePreview(std::nullopt); }
    previewingRoute = false;
    repaint();
}

void MotionPropertyInspector::itemDropped(const SourceDetails& details) {
    if (isEffect(details)) {
        if (onEffectHover) { onEffectHover(false); }
        if (onEffectDropped) { onEffectDropped(details.description.toString().fromFirstOccurrenceOf(":", false, false).toStdString()); }
        return;
    }
    const auto request = routeRequest(details, routeTargetAt(details.localPosition));
    dropTarget = nullptr;
    if (previewingRoute && onRoutePreview) { onRoutePreview(std::nullopt); }
    previewingRoute = false;
    repaint();
    if (!request.has_value() || !onRouteModulator) { return; }
    onRouteModulator(request->modulator, request->target, request->properties);
}

void MotionPropertyInspector::paintOverChildren(juce::Graphics& g) {
    if (!modulatorDrag) { return; }
    g.reduceClipRegion(viewport.getBounds());
    std::function<void(juce::Component&)> outline = [&](juce::Component& parent) {
        for (auto* child : parent.getChildren()) {
            if (!child->isVisible()) { continue; }
            if (child->getProperties().contains("routeProperties") && dynamic_cast<motion::ui::ScrubField*>(child) != nullptr) {
                const auto area = getLocalArea(child, child->getLocalBounds()).toFloat();
                g.setColour(motion::style::accent().withAlpha(child == dropTarget.getComponent() ? .95f : .35f));
                g.drawRoundedRectangle(area.reduced(.5f), motion::style::radiusControl, child == dropTarget.getComponent() ? 2.0f : 1.0f);
            }
            outline(*child);
        }
    };
    outline(content);
    auto* row = dropTarget.getComponent();
    if (row != nullptr && dynamic_cast<motion::ui::ScrubField*>(row) == nullptr) {
        g.setColour(motion::style::accent().withAlpha(.9f));
        g.drawRoundedRectangle(getLocalArea(row, row->getLocalBounds()).toFloat().expanded(2), motion::style::radiusControl, 2.0f);
    }
}

void MotionPropertyInspector::paint(juce::Graphics& g) {
    if (!empty) { return; }
    g.setColour(osci::Colours::textMuted());
    g.setFont(motion::style::body());
    g.drawFittedText("Select an object, group, audio clip or camera to edit its properties.",
        getLocalBounds().withTrimmedTop(headerHeight + 6).reduced(motion::style::padding * 2, 0).removeFromTop(60), juce::Justification::topLeft, 3);
}

void MotionPropertyInspector::resized() {
    layoutHeader();
    viewport.setBounds(getLocalBounds().withTrimmedTop(headerHeight));
    layoutContent();
}

// The kind as wide as its text; the title has the rest.
void MotionPropertyInspector::layoutHeader() {
    auto header = getLocalBounds().removeFromTop(headerHeight).reduced(motion::style::padding, 3);
    const auto kindWidth = kind.getText().isEmpty() ? 0 : juce::roundToInt(std::ceil(juce::TextLayout::getStringWidth(motion::style::caption(), kind.getText())));
    kind.setBounds(header.removeFromRight(std::min(kindWidth, header.getWidth() / 2)));
    header.removeFromRight(kindWidth > 0 ? motion::style::padding : 0);
    title.setBounds(header);
}

MotionPropertyInspector::Swatch::Swatch() : juce::Button("Colour swatch") {
    setTitle("Colour swatch");
    setWantsKeyboardFocus(false);
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

void MotionPropertyInspector::Swatch::paintButton(juce::Graphics& g, bool highlighted, bool) {
    const auto bounds = getLocalBounds().toFloat().reduced(.5f);
    g.setColour(colour);
    g.fillRoundedRectangle(bounds, motion::style::radiusSmall);
    g.setColour(juce::Colours::white.withAlpha(highlighted ? .5f : .22f));
    g.drawRoundedRectangle(bounds, motion::style::radiusSmall, 1.0f);
}

void MotionPropertyInspector::Swatch::setColour(juce::Colour value) {
    if (value != colour) {
        colour = value;
        repaint();
    }
}

void MotionPropertyInspector::Row::paint(juce::Graphics& g) {
    g.setFont(motion::style::caption());
    g.setColour(osci::Colours::textMuted());
    const motion::style::PropertyGrid grid(getWidth());
    g.drawText(group, compact() ? getLocalBounds().withRight(grid.value - motion::style::gap) : getLocalBounds().removeFromTop(16), juce::Justification::centredLeft);
    if (compact() && note.isNotEmpty()) {
        g.setColour(osci::Colours::textMuted().withMultipliedAlpha(.8f));
        g.drawText(note, getLocalBounds().withRight(grid.value - motion::style::gap), juce::Justification::centredRight);
    }
}

void MotionPropertyInspector::Row::resized() {
    const motion::style::PropertyGrid grid(getWidth());
    auto area = getLocalBounds();
    if (!compact()) {
        auto heading = area.removeFromTop(16);
        if (swatch != nullptr) {
            // Beside the heading, as After Effects places a colour's swatch.
            const auto label = juce::roundToInt(juce::TextLayout::getStringWidth(motion::style::caption(), group));
            swatch->setBounds(heading.getX() + label + 6, heading.getY() + 2, 24, 12);
        }
        // A mode sits over the row's modulation glyph, in the same column.
        if (mode != nullptr) { mode->setBounds(juce::Rectangle<int>(grid.modulate, heading.getY(), motion::style::PropertyGrid::modulateWidth + 2, heading.getHeight()).translated(-1, 0)); }
        area.removeFromTop(1);
    }
    auto line = area.removeFromTop(motion::style::controlHeight);
    layoutGutter(line, grid);
    if (compact()) {
        fields.back()->editor.setBounds(line.withX(grid.value).withWidth(grid.column));
        if (pair()) { fields.front()->editor.setBounds(line.withX(grid.column + motion::style::gap).withWidth(grid.column)); }
        return;
    }
    for (std::size_t index = 0; index < fields.size(); ++index) {
        fields[index]->editor.setBounds(line.withX(static_cast<int>(index % 3) * (grid.column + motion::style::gap)).withWidth(grid.column));
    }
}

void MotionPropertyInspector::Content::paint(juce::Graphics& g) {
    for (const auto& section : sections) {
        // With the rows below it while a fold opens above.
        const auto y = section.y + unfold.offsetAt(section.y);
        // The first opens the page, under its rounded top: no rule there.
        if (y > 0) {
            g.setColour(motion::style::hairline());
            g.fillRect(0, y, getWidth(), 1);
        }
        auto line = juce::Rectangle<int>(motion::style::padding, y + sectionGap, getWidth() - motion::style::padding * 2, sectionHeading - sectionGap);
        g.setFont(motion::style::heading());
        g.setColour(osci::Colours::text());
        const auto titleWidth = juce::roundToInt(std::ceil(juce::TextLayout::getStringWidth(motion::style::heading(), section.title)));
        g.drawText(section.title, line, juce::Justification::centredLeft, true);
        if (section.note.isEmpty()) { continue; }
        g.setFont(motion::style::caption());
        g.setColour(osci::Colours::textMuted().withAlpha(.6f));
        g.drawText(section.note, line.withTrimmedLeft(titleWidth + motion::style::padding), juce::Justification::centredRight, true);
    }
}

// Whether the target is a model made of many faces, or a 3D scene's group.
bool MotionPropertyInspector::holdsModels() const {
    const auto& project = processor.document.project();
    const auto* group = motion::findGroup(project, target);
    if (group != nullptr) { return static_cast<bool>(group->scene); }
    const auto* clip = motion::findClip(project, target);
    const auto asset = clip != nullptr ? motion::findAsset(project.assets, clip->asset) : nullptr;
    return asset != nullptr && (asset->extension.equalsIgnoreCase(".oscimesh") || asset->extension.equalsIgnoreCase(".obj"));
}

bool MotionPropertyInspector::isAdvanced(const Row& row) const {
    if (row.section == "Shading") { return true; }
    if (row.section == "Particles") { return row.group == "Ends as" || row.group == "Hollow" || row.group == "Swirl" || row.group == "Floor" || row.group == "Bounce"; }
    // The Scope's rarely used rows.
    if (row.section == "Picture") {
        if (row.fields.empty()) { return false; }
        const auto& id = row.fields.front()->spec.id;
        return id == "afterglow" || id == "ambient" || id == "visualiserSmoothing";
    }
    if (row.section != "Surface" || row.fields.size() != 1) { return row.section == "Surface"; }
    // Mirror always shows; Simplify where there is a model to simplify.
    const auto& id = row.fields.front()->spec.id;
    return !(id == "reflects" || (id == "simplify" && holdsModels()));
}

bool MotionPropertyInspector::isDriven(std::string_view property) const {
    return motion::isDriven(processor.document.project(), target, property);
}

void MotionPropertyInspector::build() {
    rows.clear();
    content.removeAllChildren();
    if (lead != nullptr) { content.addChildComponent(lead); }
    if (trail != nullptr) { content.addChildComponent(trail); }
    for (const auto& [spec, section, makes, relevant] : listed) {
        // A generator's own Rings is not the Rings pattern.
        if (rows.empty() || rows.back()->group != juce::String(spec.group.data(), spec.group.size()) || rows.back()->first != makes) {
            auto row = std::make_unique<Row>();
            row->group = juce::String(spec.group.data(), spec.group.size());
            row->section = juce::String(section.data(), section.size());
            row->first = makes;
            row->key.setName("Key " + row->group.toLowerCase());
            row->key.setTitle(row->key.getName());
            row->previous.setName("Previous " + row->group.toLowerCase() + " key");
            row->next.setName("Next " + row->group.toLowerCase() + " key");
            row->modulate.setName("Modulate " + row->group.toLowerCase());
            row->modulate.setTitle(row->modulate.getName());
            row->modulate.setTooltip("Modulate " + row->group.toLowerCase() + " in the Graph");
            auto* raw = row.get();
            row->modulate.onClick = [this, raw] {
                if (raw->fields.empty() || !onModulate) { return; }
                // Open the first axis that is actually driven.
                auto property = std::string(raw->fields.front()->spec.id);
                for (const auto& field : raw->fields) {
                    const auto id = std::string(field->spec.id);
                    if (isDriven(id)) { property = id; break; }
                }
                onModulate(target, property);
            };
            row->key.onClick = [this, raw] { editing.toggleKeys(target, propertiesOf(*raw), raw->group.toLowerCase()); };
            row->key.onPopupMenu = [this, raw] { editing.showMenu(raw->key, false, target, defaultsOf(*raw), raw->group.toLowerCase()); };
            row->onContextMenu = [this, raw] { editing.showMenu(raw->key, true, target, defaultsOf(*raw), raw->group.toLowerCase()); };
            if (motionModes && (row->group == "Position" || row->group == "Rotation")) {
                const bool path = row->group == "Position";
                row->mode = std::make_unique<motion::ui::Chip>(path ? "Spatial path" : "Quaternion rotation", path ? motion::icons::Icon::path : motion::icons::Icon::rotate);
                row->mode->setName(path ? "Spatial path" : "Quaternion rotation");
                row->mode->setTitle(row->mode->getName());
                // A glyph until hovered or on, so it never reads as a second gutter.
                row->mode->quiet = true;
                // A misaligned mode stays on and realigns its keys.
                row->mode->onClick = [this, raw, path] { setMotionMode(path, raw->mode->getToggleState() || raw->misaligned); };
                row->addAndMakeVisible(*row->mode);
            }
            // Scale's axes linked: one changed, the others follow in proportion,
            // as linked width and height do in other editors. Remembered for
            // every object, as a preference.
            if (row->group == "Scale") {
                row->mode = std::make_unique<motion::ui::Chip>("Link scale", motion::icons::Icon::link);
                row->mode->setName("Link scale");
                row->mode->setTitle("Link scale");
                row->mode->setTooltip("Link X, Y and Z: changing one scales the others in proportion");
                row->mode->offIcon = motion::icons::Icon::linkOff;
                row->mode->quiet = true;
                row->mode->setToggleState(scaleLinked(), juce::dontSendNotification);
                row->mode->onClick = [this, raw] {
                    processor.globalSettings.set("linkScale", raw->mode->getToggleState());
                    processor.globalSettings.save();
                };
                row->addAndMakeVisible(*row->mode);
            }
            // The anchor: the point rotation and scale turn about.
            if (row->group == "Anchor" && onCentreAnchor) {
                row->mode = std::make_unique<motion::ui::Chip>("Centre anchor", motion::icons::Icon::centre);
                row->mode->setName("Centre anchor");
                row->mode->setTitle("Centre anchor");
                row->mode->setTooltip("Centre the anchor, keeping the object in place");
                row->mode->quiet = true;
                row->mode->setClickingTogglesState(false);
                row->mode->onClick = [this] { onCentreAnchor(target); };
                row->addAndMakeVisible(*row->mode);
            }
            if (row->group == "Colour" || row->group == "Ends as") {
                row->swatch = std::make_unique<Swatch>();
                row->swatch->onClick = [this, raw] { openColourPicker(*raw); };
                row->addAndMakeVisible(*row->swatch);
            }
            row->previous.onClick = [this, raw] { editing.jump(target, propertiesOf(*raw), false); };
            row->next.onClick = [this, raw] { editing.jump(target, propertiesOf(*raw), true); };
            content.addAndMakeVisible(*row);
            rows.push_back(std::move(row));
        }
        auto field = std::make_unique<Field>(spec);
        auto& editor = field->editor;
        editor.setSpec(spec);
        editor.setName(juce::String(spec.id.data(), spec.id.size()));
        editor.setTitle(juce::String(spec.label.data(), spec.label.size()));
        editor.setComponentID("motion." + juce::String(spec.id.data(), spec.id.size()));
        if (spec.id == "beam") {
            editor.setTooltip("This object's share of the beam's time, as a multiple of its even share: more draws it slower and brighter; 0 leaves it out");
        }
        if (spec.id == "simplify") {
            const auto scene = motion::findGroup(processor.document.project(), target) != nullptr;
            editor.setTooltip(scene ? "Joins lines and leaves out small ones, so the rest are brighter: at least this much for every object in the group" : "Joins lines and leaves out small ones, so the rest are brighter");
        }
        if (spec.id == "particles.floor") { editor.setNotation({[](double value) { return value <= motion::generator_specs::noFloor ? juce::String("None") : juce::String(value, 2); }, [](const juce::String& text) -> std::optional<double> {
            if (text.trim().equalsIgnoreCase("none") || text.trim().isEmpty()) { return motion::generator_specs::noFloor; }
            return text.getDoubleValue();
        }}); }
        if (spec.axis.size() > 1) { editor.setPrefix(juce::String(spec.axis.data(), spec.axis.size())); }
        if (spec.axis.size() == 1) {
            editor.setPrefix(juce::String(spec.axis.data(), spec.axis.size()));
            editor.setAxisColour(motion::style::axisColour(spec.axis, osci::Colours::textMuted()));
        }
        const std::string property(spec.id);
        // Undo names the property: "Undo Change Position X".
        const auto change = "Change " + juce::String(spec.label.data(), spec.label.size());
        editor.onBegin = [this, property] { editing.begin(target, property); };
        editor.onChange = [this, property](double value) { editing.preview(edited(property, value)); };
        editor.onEnd = [this, change] { editing.end(change); refresh(); };
        editor.onCancel = [this] { editing.cancel(); refresh(); };
        editor.onCommit = [this, property, change](double value) { editing.commit(target, edited(property, value), change); };
        // A modulator dropped here drives this axis; on the row, all of them.
        editor.getProperties().set("routeProperties", juce::String(property));
        auto& routes = rows.back()->getProperties();
        routes.set("routeProperties", routes["routeProperties"].toString() + (routes["routeProperties"].toString().isEmpty() ? "" : ",") + juce::String(property));
        rows.back()->addAndMakeVisible(editor);
        rows.back()->fields.push_back(std::move(field));
    }
    // One order for every target: what makes it, then how it draws
    // (Surface, its pictures a reference to play with, in view without
    // scrolling), then (after the lead's timing) the specs' order:
    // Transform, Lens or Audio, Appearance, and Shading last. Mirror (and a
    // model's Simplify) lead Surface's rows, above its advanced ones.
    const auto surfaceBegin = std::find_if(rows.begin(), rows.end(), [](const auto& row) { return row->section == "Surface"; });
    const auto surfaceEnd = std::find_if(surfaceBegin, rows.end(), [](const auto& row) { return row->section != "Surface"; });
    std::stable_partition(surfaceBegin, surfaceEnd, [this](const auto& row) { return !isAdvanced(*row); });
    // The Scope's folded rows after the rest, under a fold that names them.
    const auto pictureBegin = std::find_if(rows.begin(), rows.end(), [](const auto& row) { return row->section == "Picture"; });
    const auto pictureEnd = std::find_if(pictureBegin, rows.end(), [](const auto& row) { return row->section != "Picture"; });
    std::stable_partition(pictureBegin, pictureEnd, [this](const auto& row) { return !isAdvanced(*row); });
    if (pictureBegin != pictureEnd) {
        advanced.setText("Afterglow, background, smoothing");
    } else {
        advanced.setText(std::any_of(rows.begin(), rows.end(), [](const auto& row) { return row->section == "Particles"; }) ? "More" : "Advanced");
    }
    const auto making = std::find_if(rows.begin(), rows.end(), [](const auto& row) { return !row->first; });
    if (making <= surfaceBegin) { std::rotate(making, surfaceBegin, surfaceEnd); }
    advanced.onClick = [this] {
        content.unfold.before();
        refreshValues();
        layoutContent();
        content.unfold.after();
    };
    content.addChildComponent(advanced);
    noSong.setText("It lies flat until there's a song to follow. Import one, and it stands up.", juce::dontSendNotification);
    noSong.setFont(motion::style::caption());
    noSong.setColour(juce::Label::textColourId, osci::Colours::textMuted());
    noSong.setBorderSize({});
    noSong.setMinimumHorizontalScale(1);
    content.addChildComponent(noSong);
    surfaceTiles.reset();
    solidTiles.reset();
    presetTiles.reset();
    lineTiles.reset();
    wayTiles.reset();
    whenTiles.reset();
    outTiles.reset();
    lookList.reset();
    sourceList.reset();
    shadingTiles.reset();
    const auto lists = [this](std::string_view property) { return std::any_of(listed.begin(), listed.end(), [&](const auto& shown) { return shown.spec.id == property; }); };
    if (lists("hatching")) {
        using motion::ui::pictures::Shading;
        addChoiceTiles(shadingTiles, "Shading", "hatching", {
            {"Brightness", "Light shows as how bright each line is drawn", motion::ui::pictures::shadingPicture(Shading::brightness)},
            {"Hatching", "Light shows as how densely a curve over the frame covers what it falls on", motion::ui::pictures::shadingPicture(Shading::hatching)}},
            {"Shade by brightness", "Shade by hatching"});
    }
    if (lists("solid")) {
        using motion::ui::pictures::solidityPicture;
        addChoiceTiles(solidTiles, "Solidity", "solid", {
            {"Wireframe", "Seen through: everything behind it shows", solidityPicture(false)},
            {"Solid", "Its faces hide what's behind them, its own far side too", solidityPicture(true)}},
            {"Make wireframe", "Make solid"});
    }
    if (std::any_of(listed.begin(), listed.end(), [](const auto& shown) { return motion::isLinesProperty(shown.spec.id); })) {
        std::vector<motion::ui::TileGrid::Choice> choices;
        for (const auto& style : surfaceStyles) {
            choices.push_back({juce::String(style.name.data(), style.name.size()), juce::String(style.tooltip.data(), style.tooltip.size()) + ". Shift-click to combine styles", motion::ui::pictures::surfacePicture(style.look)});
        }
        // One row of pictures, so Surface stays near the top without
        // pushing Transform far down; three columns of them when the panel
        // is too narrow for six.
        surfaceTiles = std::make_unique<motion::ui::TileGrid>("Surface styles", std::move(choices), 6);
        surfaceTiles->setCompact(46, 40, 3);
        surfaceTiles->onClick = [this](std::size_t index) {
            const auto found = motion::findPropertyTarget(processor.document.project(), target);
            if (!found.has_value() || found->locked) { return; }
            // A click is a step of its own; on a keyed style it keys it on
            // or off at the playhead. A click picks one style, as a choice
            // reads; Shift-click (or Advanced's rows) combines them.
            const std::string property(surfaceStyles[index].property);
            const auto on = surfaceTiles->tile(index).getToggleState();
            const auto time = editing.editTime(*found);
            const auto name = surfaceTiles->nameOf(index);
            const auto combining = juce::ModifierKeys::currentModifiers.isShiftDown();
            std::vector<std::string> others;
            for (std::size_t other = 0; other < surfaceStyles.size() && !combining; ++other) {
                const std::string id(surfaceStyles[other].property);
                if (other != index && baseValue(*found, id, time) > 0) { others.push_back(id); }
            }
            const auto* curve = found->curve(property);
            const auto keyed = curve != nullptr && curve->animated();
            juce::String label;
            if (combining) {
                label = keyed ? "Key " + name + (on ? " off" : " on") : (on ? "Turn off " : "Turn on ") + name;
            } else if (on && others.empty()) {
                // Already its only style: the click just shows its curve.
                if (editing.onPropertySelected) { editing.onPropertySelected(target, property); }
                return;
            } else {
                label = "Draw as " + name;
            }
            motion::ui::PropertyEditing::Values values {{property, combining && on ? 0.0 : 100.0}};
            for (const auto& other : others) { values.push_back({other, 0.0}); }
            editing.set(target, values, label);
            if (editing.onPropertySelected) { editing.onPropertySelected(target, property); }
        };
        content.addAndMakeVisible(*surfaceTiles);
    }
    if (lists("particles.many")) { addParticleChoices(); }
    if (lists("lyrics.in")) {
        using motion::LineChange;
        using motion::ui::pictures::linePicture;
        lineTiles = std::make_unique<motion::ui::TileGrid>("Lines", std::vector<motion::ui::TileGrid::Choice> {
            {"Cut", "Each line shows at once", linePicture(LineChange::cut)},
            {"Type", "A letter at a time", linePicture(LineChange::type)},
            {"Draw", "Each is drawn on, as the one before is rubbed out", linePicture(LineChange::draw)},
            {"Morph", "Each line's strokes move to become the next's", linePicture(LineChange::morph)},
            {"Fade", "One dims as the next brightens", linePicture(LineChange::fade)}}, 5, motion::ui::TileGrid::Look::pictures, true);
        lineTiles->setCompact(46, 0, 0);
        lineTiles->onClick = [this](std::size_t index) { processor.document.setLineChange(target, static_cast<LineChange>(index)); };
        content.addAndMakeVisible(*lineTiles);
    }
    const auto* generator = targetGenerator();
    if (generator != nullptr && generator->category == motion::GeneratorCategory::light) {
        std::vector<motion::ui::TileGrid::Choice> choices {{"Steady", "No preset: it shines as you set it", {motion::ui::pictures::lightPresetPicture(std::nullopt), {}}}};
        for (const auto preset : motion::lightPresets) {
            const auto& definition = motion::lightPresetDefinition(preset);
            const juce::String name(definition.name.data(), definition.name.size());
            choices.push_back({motion::ui::pictures::lightPresetShortName(preset), name + ": " + juce::String(definition.description.data(), definition.description.size()) + ". Sets its colour; its modulators are in the Graph.", {motion::ui::pictures::lightPresetPicture(preset), {}}});
        }
        // One at a time, in a row.
        presetTiles = std::make_unique<motion::ui::TileGrid>("Light presets", std::move(choices), 3, motion::ui::TileGrid::Look::chips, true);
        presetTiles->onClick = [this](std::size_t index) {
            const auto preset = index == 0 ? std::nullopt : std::optional(motion::lightPresets[index - 1]);
            if (preset == motion::currentLightPreset(processor.document.project(), target)) { return; }
            motion::editLightPreset(processor.document, target, preset);
        };
        content.addAndMakeVisible(*presetTiles);
    }
    layoutContent();
}

double MotionPropertyInspector::baseValue(const motion::PropertyTarget& found, std::string_view property, double time) const {
    const auto* curve = found.curve(std::string(property));
    if (curve != nullptr) { return curve->evaluateBase(time); }
    const auto shown = std::find_if(listed.begin(), listed.end(), [&](const auto& candidate) { return candidate.spec.id == property; });
    return shown != listed.end() ? shown->spec.defaultValue : 0.0;
}

bool MotionPropertyInspector::refreshTiles(const motion::PropertyTarget& found, double time) {
    bool changed = false;
    const auto wasAvailable = advancedAvailable;
    advancedAvailable = false;
    const auto& project = processor.document.project();
    const auto valueOf = [&](std::string_view property) { return baseValue(found, property, time); };
    // How a property's value moves: driven by a modulator or a link, keyed, or neither.
    const auto movesOf = [&](std::string_view property) {
        using Moves = motion::ui::TileGrid::Moves;
        const std::string id(property);
        if (isDriven(id)) { return Moves::driven; }
        const auto* curve = found.curve(id);
        return curve != nullptr && curve->animated() ? Moves::keyed : Moves::no;
    };
    // How much, when part-way.
    const auto partly = [](double value) { return value > 0 && value < 99.5 ? juce::String(juce::roundToInt(value)) + "%" : juce::String(); };
    if (shadingTiles != nullptr) {
        const auto amount = valueOf("hatching");
        const auto moves = movesOf("hatching");
        shadingTiles->setState(0, !(amount > 0));
        shadingTiles->setState(1, amount > 0, partly(amount), moves);
        shadingTiles->setLocked(found.locked);
        // An XY-only scope shows brightness as the beam's time.
        shadingTiles->tile(0).setTooltip(project.scope.xyOnly ? "Light shows as how bright each line is: on this XY-only scope, by how slowly the beam draws it"
            : "Light shows as how bright each line is drawn");
        // Hatching's rows only while it hatches, or is keyed or driven to.
        const auto hatched = amount > 0 || moves != motion::ui::TileGrid::Moves::no;
        advancedAvailable = hatched;
        const auto shown = hatched && advanced.getToggleState();
        for (auto& row : rows) {
            if (row->section != "Shading" || row->isVisible() == shown) { continue; }
            row->setVisible(shown);
            changed = true;
        }
    }
    if (solidTiles != nullptr) {
        const auto amount = valueOf("solid");
        solidTiles->setState(0, !(amount > 0));
        solidTiles->setState(1, amount > 0, partly(amount), movesOf("solid"));
        solidTiles->setLocked(found.locked);
    }
    if (presetTiles != nullptr) {
        const auto current = motion::currentLightPreset(project, target);
        presetTiles->setState(0, !current.has_value());
        for (std::size_t index = 0; index < motion::lightPresets.size(); ++index) { presetTiles->setState(index + 1, current == motion::lightPresets[index]); }
        presetTiles->setLocked(found.locked);
    }
    {
        const auto* generator = targetGenerator();
        const auto& song = processor.document.project();
        const auto silent = generator != nullptr && generator->category == motion::GeneratorCategory::music && song.definitions.empty()
            && std::none_of(song.tracks.begin(), song.tracks.end(), [](const auto& track) { return track.kind == motion::TrackKind::audio && !track.clips.empty(); });
        if (noSong.isVisible() != silent) {
            noSong.setVisible(silent);
            changed = true;
        }
    }
    if (lineTiles != nullptr) {
        const auto* clip = motion::findClip(project, target);
        const auto change = clip != nullptr ? clip->lines : motion::LineChange::cut;
        for (std::size_t index = 0; index < motion::lineChangeNames.size(); ++index) { lineTiles->setState(index, index == static_cast<std::size_t>(change)); }
        lineTiles->setLocked(found.locked);
        for (auto& row : rows) {
            const auto shown = change != motion::LineChange::cut;
            if (row->section != "Lyrics" || row->fields.front()->spec.id == "lyrics.unsung" || row->isVisible() == shown) { continue; }
            row->setVisible(shown);
            changed = true;
        }
    }
    if (wayTiles != nullptr) { changed = refreshParticles(found, time) || changed; }
    // The Scope's folded rows; one keyed or driven stays out.
    for (auto& row : rows) {
        if (row->section != "Picture" || !isAdvanced(*row)) { continue; }
        advancedAvailable = true;
        const auto shown = advanced.getToggleState() || movesOf(row->fields.front()->spec.id) != motion::ui::TileGrid::Moves::no;
        if (row->isVisible() != shown) {
            row->setVisible(shown);
            changed = true;
        }
    }
    if (surfaceTiles == nullptr) { return changed || wasAvailable != advancedAvailable; }
    for (std::size_t index = 0; index < surfaceStyles.size(); ++index) {
        const auto value = valueOf(surfaceStyles[index].property);
        surfaceTiles->setState(index, value > 0, partly(value), movesOf(surfaceStyles[index].property));
    }
    surfaceTiles->setLocked(found.locked);
    for (auto& row : rows) {
        if (row->section != "Surface" || row->fields.empty()) { continue; }
        // Mirror always shows: it is no style, but how much it reflects.
        // Every style's amount is there to mix styles, the tiles picking one,
        // and how solid it is, to fade between wireframe and solid; the
        // pattern's detail and the noise's motion wait on what they shape.
        const auto inPlay = !motion::waitsOn(project, found, row->fields.front()->spec.id, time).has_value();
        if (isAdvanced(*row)) { advancedAvailable = advancedAvailable || inPlay; }
        const auto shown = !isAdvanced(*row) || (inPlay && advanced.getToggleState());
        if (row->isVisible() != shown) {
            row->setVisible(shown);
            changed = true;
        }
    }
    return changed || wasAvailable != advancedAvailable;
}

MotionPropertyInspector::ListRow::ListRow(const juce::String& name, const juce::String& tooltip) {
    setName(name);
    list.setName(name);
    list.setTitle(name);
    list.setTooltip(tooltip);
    list.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(list);
}
void MotionPropertyInspector::ListRow::paint(juce::Graphics& g) {
    g.setFont(motion::style::caption());
    g.setColour(osci::Colours::textMuted());
    g.drawText(getName(), getLocalBounds(), juce::Justification::centredLeft);
}
void MotionPropertyInspector::ListRow::resized() {
    const motion::style::PropertyGrid grid(getWidth());
    list.setBounds(getLocalBounds().withLeft(grid.column + motion::style::gap).withRight(grid.value + grid.column));
}

void MotionPropertyInspector::addParticleChoices() {
    using motion::particles::Way;
    using motion::ui::pictures::particlePicture;
    wayTiles = std::make_unique<motion::ui::TileGrid>("Particles", std::vector<motion::ui::TileGrid::Choice> {
        {"Burst", "All at once, from a point", particlePicture(Way::burst)},
        {"Jet", "Steadily, from a point", particlePicture(Way::jet)},
        {"Fall", "Steadily down, through an area", particlePicture(Way::fall)},
        {"Drift", "Hanging about in an area", particlePicture(Way::drift)}}, 4, motion::ui::TileGrid::Look::pictures, true);
    wayTiles->setCompact(46, 0, 0);
    wayTiles->onClick = [this](std::size_t index) { processor.document.setParticleWay(target, static_cast<Way>(index)); };
    auto note = motion::icons::path(motion::icons::Icon::note);
    note.applyTransform(note.getTransformToScaleToFit(-.8f, -.8f, 1.6f, 1.6f, true));
    whenTiles = std::make_unique<motion::ui::TileGrid>("Bursts", std::vector<motion::ui::TileGrid::Choice> {
        {"Once", "As the clip starts", particlePicture(Way::burst)},
        {"With the music", "At each of the music's hits", {note, {}, true}}}, 2, motion::ui::TileGrid::Look::chips, true);
    whenTiles->onClick = [this](std::size_t index) {
        if (index == 1) {
            burstWithMusic();
            return;
        }
        const auto* clip = motion::findClip(processor.document.project(), target);
        if (clip != nullptr && !motion::burstsSetOffBy(processor.document.project(), *clip).empty()) { processor.document.burstOnce(target); }
    };
    outTiles = std::make_unique<motion::ui::TileGrid>("Come out", std::vector<motion::ui::TileGrid::Choice> {
        {"Where each ends", "All at once, where each of those lands or goes out", particlePicture(Way::burst)},
        {"All along its way", "Steadily, along the way each of those goes", particlePicture(Way::jet)}}, 2, motion::ui::TileGrid::Look::chips, true);
    outTiles->onClick = [this](std::size_t index) { processor.document.setParticleWay(target, index == 0 ? Way::burst : Way::jet); };
    lookList = std::make_unique<ListRow>("Drawn as", "What each one is drawn as");
    lookList->list.addItemList({"Dot", "Glitter", "Snowflake", "Circle", "Ripple"}, 1);
    lookList->list.onChange = [this] {
        const auto id = lookList->list.getSelectedId();
        if (id > firstFigure) {
            processor.document.setParticlesDrawnAs(target, figures[static_cast<std::size_t>(id - firstFigure - 1)]);
        } else {
            processor.document.setParticleLook(target, static_cast<motion::particles::Look>(id - 1));
        }
    };
    sourceList = std::make_unique<ListRow>("Come out of", "A drawing for these to come off the lines of, or other particles for them to come out of");
    sourceList->list.onChange = [this] {
        const auto index = sourceList->list.getSelectedItemIndex();
        if (index >= 0 && index < static_cast<int>(sources.size())) { processor.document.setParticleSource(target, sources[static_cast<std::size_t>(index)]); }
    };
    for (auto* child : std::initializer_list<juce::Component*> {wayTiles.get(), whenTiles.get(), outTiles.get(), lookList.get(), sourceList.get()}) { content.addAndMakeVisible(child); }
}

// One song: it follows that. Several tracks of sound: which. None: one is chosen first.
void MotionPropertyInspector::burstWithMusic() {
    const auto& document = processor.document;
    const auto tracks = motion::audioTracks(document.project());
    if (tracks.empty()) {
        if (onMusicWanted) { onMusicWanted(target); }
        return;
    }
    if (tracks.size() == 1) {
        motion::ui::burstWithMusic(processor.document, target, 0);
        return;
    }
    const auto* clip = motion::findClip(document.project(), target);
    if (clip == nullptr) { return; }
    const auto setOff = motion::burstsSetOffBy(document.project(), *clip);
    const auto now = setOff.empty() ? std::nullopt : std::optional(setOff.front()->shape.track);
    juce::PopupMenu menu;
    menu.addItem(1, "All the music", true, now == motion::Id(0));
    for (std::size_t index = 0; index < tracks.size(); ++index) { menu.addItem(static_cast<int>(index) + 2, juce::String(tracks[index].second), true, now == tracks[index].first); }
    motion::ui::showDocumentMenu(menu, *this, document, juce::PopupMenu::Options().withTargetComponent(&whenTiles->tile(1)).withMinimumWidth(whenTiles->tile(1).getWidth()), [this, tracks, particles = target](int result) {
        motion::ui::burstWithMusic(processor.document, particles, result == 1 ? motion::Id(0) : tracks[static_cast<std::size_t>(result) - 2].first);
    });
}

bool MotionPropertyInspector::refreshParticles(const motion::PropertyTarget& found, double time) {
    using motion::particles::Look;
    using motion::particles::Way;
    const auto& project = processor.document.project();
    const auto* clip = motion::findClip(project, target);
    if (clip == nullptr) { return false; }
    const auto& chosen = clip->particles;
    const auto out = motion::comesOutOfParticles(project.assets, project, *clip), lined = chosen.from != 0 && !out;
    bool changed = false;
    const auto show = [&changed](juce::Component& component, bool shown) {
        if (component.isVisible() == shown) { return; }
        component.setVisible(shown);
        changed = true;
    };
    show(*wayTiles, !out);
    show(*outTiles, out);
    // What sets a burst off shows here however it was connected.
    show(*whenTiles, !out && chosen.way == Way::burst);
    if (whenTiles->isVisible()) {
        const auto setOff = motion::burstsSetOffBy(project, *clip);
        const auto song = !motion::audioTracks(processor.document.project()).empty();
        const auto listened = setOff.empty() ? juce::String() : motion::ui::trackListenedTo(processor.document.project(), setOff.front()->shape);
        whenTiles->setState(0, setOff.empty());
        whenTiles->setState(1, !setOff.empty());
        whenTiles->rename(1, listened.isNotEmpty() ? "With " + listened : song ? juce::String("With the music") : juce::String(juce::CharPointer_UTF8("With the music\xe2\x80\xa6")),
            song ? "At each of the music's hits" : "Choose some music, and burst at each of its hits");
        whenTiles->setLocked(found.locked);
    }
    for (std::size_t index = 0; index < motion::particles::wayNames.size(); ++index) { wayTiles->setState(index, index == static_cast<std::size_t>(chosen.way)); }
    outTiles->setState(0, chosen.way != Way::jet);
    outTiles->setState(1, chosen.way == Way::jet);
    wayTiles->setLocked(found.locked);
    outTiles->setLocked(found.locked);
    lookList->list.setEnabled(!found.locked);
    // Every drawing here, and every other clip of particles that doesn't come
    // out of these.
    std::vector<motion::Id> others {0}, drawings;
    juce::StringArray names {"Nothing"}, drawingNames;
    for (const auto& track : project.tracks) {
        for (const auto& other : track.clips) {
            if (motion::hasOwnLines(project.assets, other)) {
                drawings.push_back(other.id);
                drawingNames.add(juce::String(other.name));
                others.push_back(other.id);
                names.add(juce::String(other.name));
                continue;
            }
            const auto asset = other.id != target && other.composition == 0 ? motion::findAsset(project.assets, other.asset) : nullptr;
            const auto* generator = asset != nullptr ? motion::generatorOf(*asset) : nullptr;
            if (generator == nullptr || generator->category != motion::GeneratorCategory::particles) { continue; }
            auto next = other.particles.from;
            for (int deep = 0; next != 0 && next != target && deep < 16; ++deep) {
                const auto* source = motion::findClip(project, next);
                next = source != nullptr ? source->particles.from : 0;
            }
            if (next == target) { continue; }
            others.push_back(other.id);
            names.add(juce::String(other.name));
        }
    }
    juce::StringArray listedNames;
    for (int index = 0; index < sourceList->list.getNumItems(); ++index) { listedNames.add(sourceList->list.getItemText(index)); }
    if (others != sources || names != listedNames) {
        sources = others;
        sourceList->list.clear(juce::dontSendNotification);
        sourceList->list.addItemList(names, 1);
    }
    juce::StringArray listedFigures;
    for (int index = firstFigure; index < lookList->list.getNumItems(); ++index) { listedFigures.add(lookList->list.getItemText(index)); }
    if (drawings != figures || drawingNames != listedFigures) {
        figures = drawings;
        lookList->list.clear(juce::dontSendNotification);
        lookList->list.addItemList({"Dot", "Glitter", "Snowflake", "Circle", "Ripple"}, 1);
        if (!figures.empty()) { lookList->list.addSeparator(); }
        lookList->list.addItemList(drawingNames, firstFigure + 1);
    }
    const auto figure = std::find(figures.begin(), figures.end(), chosen.drawnAs);
    lookList->list.setSelectedId(chosen.look == Look::clip && figure != figures.end() ? firstFigure + 1 + static_cast<int>(figure - figures.begin()) : static_cast<int>(chosen.look) + 1, juce::dontSendNotification);
    const auto from = std::find(sources.begin(), sources.end(), chosen.from);
    sourceList->list.setSelectedItemIndex(from != sources.end() ? static_cast<int>(from - sources.begin()) : 0, juce::dontSendNotification);
    sourceList->list.setEnabled(!found.locked && sources.size() > 1);
    // Only what does something shows.
    advancedAvailable = true;
    const auto open = advanced.getToggleState();
    show(*sourceList, open || chosen.from != 0);
    const auto still = chosen.look == Look::ripple, area = chosen.way == Way::fall || chosen.way == Way::drift;
    const auto floored = baseValue(found, "particles.floor", time) > motion::generator_specs::noFloor;
    for (auto& row : rows) {
        if (row->section != "Particles") { continue; }
        const auto& group = row->group;
        auto shown = true;
        if (group == "How many") {
            shown = !(still && out);
            const juce::String when = motion::burstsSetOffBy(project, *clip).empty() ? "" : "at each hit";
            if (row->note != when) {
                row->note = when;
                row->repaint();
            }
        } else if (group == "Area") {
            // Off lines, only how far they fall is left of it.
            shown = lined ? chosen.way == Way::fall : area;
        } else if (group == "Throw") {
            shown = chosen.way != Way::fall && !still;
        } else if (group == "Weight") {
            shown = !still;
            const auto weight = baseValue(found, "particles.weight", time);
            const juce::String feels = weight < 0 ? "floats up" : weight < 3 ? "hangs" : weight < 18 ? "like a feather" : weight < 41 ? "like a leaf" : weight < 80 ? "like a spark" : "like a stone";
            if (row->note != feels) {
                row->note = feels;
                row->repaint();
            }
        } else if (group == "Lasts") {
            shown = chosen.way != Way::fall;
        } else if (group == "Tail") {
            shown = chosen.look == Look::dot;
        } else if (group == "Size") {
            shown = chosen.look != Look::dot;
        } else if (group == "Hollow") {
            shown = open && !still && !area;
        } else if (group == "Swirl") {
            shown = open && !still;
        } else if (group == "Floor") {
            shown = open && !still && chosen.way != Way::fall;
        } else if (group == "Bounce") {
            shown = open && !still && floored && chosen.way != Way::fall;
        } else if (group == "Ends as") {
            shown = open;
        }
        show(*row, shown);
    }
    return changed;
}

void MotionPropertyInspector::layoutContent() {
    const auto width = viewport.getWidth() - (viewport.isVerticalScrollBarShown() ? 8 : 0);
    content.sections.clear();
    int y = 0;
    // Rows from `from` up to `to`, each group opening with a hairline and its
    // heading (unless `headed` is false); `after` when something is above them.
    const auto inner = width - motion::style::padding * 2;
    const auto place = [&](std::size_t from, std::size_t to, bool after, bool headed) {
        for (auto index = from; index < to; ++index) {
            auto& row = rows[index];
            if (index == from || row->section != rows[index - 1]->section) {
                if (index > from || after) { y += motion::style::gap; }
                if (headed) {
                    content.sections.push_back({y, row->section, {}});
                    y += sectionHeading + motion::style::gap;
                }
                // Surface (whether it is solid, then how it draws itself) and
                // Shading open with their tiles; their rows below are those on.
                const auto openWith = [&](motion::ui::TileGrid* tiles) {
                    if (tiles == nullptr) { return; }
                    const auto height = tiles->heightFor(inner);
                    tiles->setBounds(motion::style::padding, y, inner, height);
                    y += height + motion::style::padding;
                };
                if (row->section == "Surface") {
                    openWith(solidTiles.get());
                    openWith(surfaceTiles.get());
                } else if (row->section == "Shading") {
                    openWith(shadingTiles.get());
                }
            }
            // What particles are drawn as, then its size and colour, under a rule.
            const auto listed = [&](ListRow* list) {
                if (list == nullptr || !list->isVisible()) { return; }
                list->setBounds(motion::style::padding, y, inner, motion::style::controlHeight);
                y += motion::style::controlHeight + motion::style::gap;
            };
            if (lookList != nullptr && row->group == "Size" && row->section == "Particles") {
                content.sections.push_back({y, {}, {}});
                y += sectionGap;
                listed(lookList.get());
            }
            // Before a tiled section's first advanced row, the fold that shows them.
            if (isAdvanced(*row) && (index == from || !isAdvanced(*rows[index - 1]) || row->section != rows[index - 1]->section)) {
                advanced.setVisible(advancedAvailable);
                if (advancedAvailable) {
                    advanced.setBounds(motion::style::padding, y, advanced.idealWidth(), 20);
                    y += 20 + motion::style::gap;
                }
                if (row->section == "Particles") { listed(sourceList.get()); }
            }
            if (!row->isVisible()) { continue; }
            row->setBounds(motion::style::padding, y, inner, row->preferredHeight());
            // One-line values stack closer, as a list.
            auto next = index + 1;
            while (next < to && !rows[next]->isVisible() && rows[next]->section == row->section) { ++next; }
            const auto nextCompact = next < to && rows[next]->compact() && rows[next]->section == row->section;
            y += row->preferredHeight() + (row->compact() && nextCompact ? motion::style::gap : motion::style::padding);
        }
    };
    advanced.setVisible(false);
    std::size_t first = 0;
    while (first < rows.size() && rows[first]->first) { ++first; }
    // What makes it opens the page under the panel's header, which already
    // names it (Sphere, Point light), so with no heading of its own.
    if (first > 0) { y = motion::style::padding; }
    if (noSong.isVisible()) {
        noSong.setBounds(motion::style::padding, y, inner, 32);
        y += 32 + motion::style::padding;
    }
    for (auto* tiles : {wayTiles.get(), whenTiles.get(), outTiles.get()}) {
        if (tiles == nullptr || !tiles->isVisible()) { continue; }
        const auto height = tiles->heightFor(inner);
        tiles->setBounds(motion::style::padding, y, inner, height);
        y += height + motion::style::padding;
    }
    if (lineTiles != nullptr) {
        const auto height = lineTiles->heightFor(inner);
        lineTiles->setBounds(motion::style::padding, y, inner, height);
        y += height + motion::style::padding;
    }
    place(0, first, false, false);
    // A light's presets, under what it is.
    if (presetTiles != nullptr) {
        if (first > 0) { y += motion::style::gap; }
        content.sections.push_back({y, "Presets", {}});
        y += sectionHeading + motion::style::gap;
        const auto height = presetTiles->heightFor(inner);
        presetTiles->setBounds(motion::style::padding, y, inner, height);
        y += height + motion::style::padding;
    }
    // How it draws, straight under what makes it.
    auto surfaceTo = first;
    while (surfaceTo < rows.size() && rows[surfaceTo]->section == "Surface") { ++surfaceTo; }
    place(first, surfaceTo, first > 0, true);
    const auto above = first > 0 || surfaceTo > first;
    const auto leading = lead != nullptr && leadHeight ? leadHeight() : 0;
    if (leading > 0) {
        // A rule, then the lead's own heading on the same rhythm as the
        // sections around it.
        if (above) { y += motion::style::gap; }
        content.sections.push_back({y, {}, {}});
        y += sectionGap;
    }
    if (lead != nullptr) {
        lead->setBounds(motion::style::padding, y, width - motion::style::padding * 2, leading);
        lead->setVisible(leading > 0);
        y += leading > 0 ? leading + motion::style::gap : 0;
    }
    place(surfaceTo, rows.size(), above && leading == 0, true);
    const auto trailing = trail != nullptr && trailHeight ? trailHeight() : 0;
    if (trail != nullptr) {
        // An empty trail can still say something beside its heading (no
        // effects: where they come from), on one line.
        // (or one of its parts', when the trail is a stack of them).
        auto note = trail->getProperties()[motion::style::headingNote].toString();
        for (auto* part : trail->getChildren()) {
            if (note.isEmpty()) { note = part->getProperties()[motion::style::headingNote].toString(); }
        }
        if ((trailing > 0 || note.isNotEmpty()) && trailTitle.isNotEmpty()) {
            if (!rows.empty()) { y += motion::style::gap; }
            content.sections.push_back({y, trailTitle, note});
            y += sectionHeading + (trailing > 0 ? motion::style::gap : 0);
        }
        const auto inset = trailFullWidth ? 0 : motion::style::padding;
        trail->setBounds(inset, y, width - inset * 2, trailing);
        trail->setVisible(trailing > 0);
        y += trailing > 0 ? trailing + motion::style::padding : 0;
    }
    content.setSize(std::max(0, width), y + motion::style::padding);
    std::vector<int> headings;
    for (const auto& section : content.sections) { headings.push_back(section.y); }
    content.unfold.setPainted(std::move(headings));
    content.repaint();
}

bool MotionPropertyInspector::scaleLinked() const {
    return processor.globalSettings.getBool("linkScale", false);
}

motion::ui::PropertyEditing::Values MotionPropertyInspector::edited(const std::string& property, double value) const {
    // The first change to the colour particles end in takes the rest of it
    // from the one they start in.
    if (property.starts_with("particles.ends.")) {
        const auto own = motion::findPropertyTarget(editing.basis(), target);
        motion::ui::PropertyEditing::Values values {{property, value}};
        for (const auto* channel : {"hue", "saturation", "brightness"}) {
            const auto other = std::string("particles.ends.") + channel;
            if (own.has_value() && other != property && own->curve(other) == nullptr) { values.emplace_back(other, baseValue(*own, std::string("colour.") + channel, editing.editTime(*own))); }
        }
        return values;
    }
    const auto found = scaleLinked() && property.starts_with("scale.") ? motion::findPropertyTarget(editing.basis(), target) : std::nullopt;
    if (!found.has_value()) { return {{property, value}}; }
    // From the values before the edit, so a drag keeps the proportions it started with.
    const auto time = editing.editTime(*found);
    const auto from = baseValue(*found, property, time);
    motion::ui::PropertyEditing::Values values;
    for (const auto* axis : {"scale.x", "scale.y", "scale.z"}) {
        if (std::none_of(listed.begin(), listed.end(), [&](const auto& shown) { return shown.spec.id == axis; })) { continue; }
        const auto other = baseValue(*found, axis, time);
        values.emplace_back(axis, axis == property ? value : std::abs(from) > 1.0e-12 ? other * value / from : value);
    }
    return values;
}

std::vector<std::string> MotionPropertyInspector::propertiesOf(const Row& row) {
    std::vector<std::string> properties;
    for (const auto& field : row.fields) { properties.emplace_back(field->spec.id); }
    return properties;
}

motion::ui::PropertyEditing::Values MotionPropertyInspector::defaultsOf(const Row& row) {
    motion::ui::PropertyEditing::Values defaults;
    for (const auto& field : row.fields) { defaults.emplace_back(field->spec.id, field->spec.defaultValue); }
    return defaults;
}

void MotionPropertyInspector::addChoiceTiles(std::unique_ptr<motion::ui::TileGrid>& slot, const juce::String& title, const char* property, std::vector<motion::ui::TileGrid::Choice> choices, std::array<juce::String, 2> undoLabels) {
    slot = std::make_unique<motion::ui::TileGrid>(title, std::move(choices), 2, motion::ui::TileGrid::Look::chips, true);
    slot->onClick = [this, &slot, property, undoLabels](std::size_t index) {
        if (slot->tile(index).getToggleState()) { return; }
        editing.set(target, {{property, index == 0 ? 0.0 : 100.0}}, undoLabels[index]);
    };
    content.addAndMakeVisible(*slot);
}

motion::Hsb MotionPropertyInspector::colourOf(const Row& row) {
    motion::Hsb colour;
    for (const auto& field : row.fields) {
        const auto id = std::string_view(field->spec.id);
        const auto value = field->editor.getValue();
        if (id.ends_with(".hue")) { colour.hue = value; }
        if (id.ends_with(".saturation")) { colour.saturation = value; }
        if (id.ends_with(".brightness")) { colour.brightness = value; }
    }
    return colour;
}

void MotionPropertyInspector::openColourPicker(Row& row) {
    if (row.swatch == nullptr || !onShowPopover) { return; }
    const auto shown = colourOf(row);
    auto picker = std::make_unique<osci::ColourPicker>(osci::ColourPicker::Rgb {1.0, 1.0, 1.0});
    picker->setHsb({shown.hue / 360.0, shown.saturation / 100.0, shown.brightness / 100.0});
    const auto first = std::string(row.fields.front()->spec.id);
    const auto owner = first.substr(0, first.rfind('.') + 1);
    picker->onBegin = [this, owner] { editing.begin(target, owner + "hue"); };
    // The hue stays as near the one shown as it can, whole turns kept, so
    // a key at 370° picks up from there rather than jumping back a turn.
    picker->onChangeHsb = [this, owner, shownHue = shown.hue](osci::ColourPicker::Hsb hsb) {
        editing.preview({{owner + "hue", motion::nearestHue(hsb[0] * 360.0, shownHue)}, {owner + "saturation", hsb[1] * 100.0}, {owner + "brightness", hsb[2] * 100.0}});
    };
    picker->onEnd = [this] {
        editing.end("Change colour");
        refresh();
    };
    // Beside the whole row, so its hue, saturation and brightness stay in view.
    onShowPopover(std::move(picker), row);
}

std::vector<MotionPropertyInspector::SearchableRow> MotionPropertyInspector::searchableRows() const {
    std::vector<SearchableRow> found;
    const auto& project = processor.document.project();
    const auto shown = motion::findPropertyTarget(project, target);
    for (const auto& row : rows) {
        if (row->fields.empty()) { continue; }
        SearchableRow made {std::string(row->fields.front()->spec.id), row->group, row->section, {}, isAdvanced(*row), {}, target, {}};
        // A colour's channels are set by its picker, not typed.
        if (row->swatch == nullptr) { made.properties = propertiesOf(*row); }
        const auto waits = shown.has_value() ? motion::waitsOn(project, *shown, made.property, editing.editTime(*shown)) : std::nullopt;
        if (waits.has_value()) { made.unavailable = juce::String(waits->data(), waits->size()); }
        for (const auto& field : row->fields) { made.labels.addIfNotAlreadyThere(juce::String(field->spec.label.data(), field->spec.label.size())); }
        // Folded under Advanced, or there only while in use.
        if (row->isVisible() || made.advanced) { found.push_back(std::move(made)); }
    }
    return found;
}

bool MotionPropertyInspector::revealProperty(const std::string& property) {
    const auto found = std::find_if(rows.begin(), rows.end(), [&](const auto& row) {
        return std::any_of(row->fields.begin(), row->fields.end(), [&](const auto& field) { return field->spec.id == property; });
    });
    if (found == rows.end()) { return false; }
    auto& row = **found;
    if (isAdvanced(row) && !advanced.getToggleState()) { advanced.setToggleState(true, juce::sendNotification); }
    if (!row.isVisible()) { return false; }
    osci::RevealOptions options;
    options.align = osci::RevealOptions::Align::centre;
    juce::Component::SafePointer<juce::Component> first(&row.fields.front()->editor);
    options.onArrived = [first] {
        if (first != nullptr && first->isShowing()) { first->grabKeyboardFocus(); }
    };
    reveal(row, std::move(options));
    return true;
}

bool MotionPropertyInspector::showsGroup(const juce::String& group) const {
    return std::any_of(rows.begin(), rows.end(), [&](const auto& row) { return row->group == group && row->isVisible(); });
}

bool MotionPropertyInspector::toggleGroupKeys(const juce::String& group) {
    for (auto& row : rows) {
        if (row->group == group && row->isVisible()) {
            editing.toggleKeys(target, propertiesOf(*row), row->group.toLowerCase());
            return true;
        }
    }
    return false;
}

juce::String MotionPropertyInspector::sourceKind(motion::Id clip) const {
    const auto& project = processor.document.project();
    const auto* item = motion::findClip(project, clip);
    if (item == nullptr) { return "Object"; }
    if (item->composition != 0) { return "Composition"; }
    const auto found = motion::findAsset(project.assets, item->asset);
    if (found == nullptr) { return "Object"; }
    // A generator by its own name (Point light, not Light): renamed, the
    // clip still says what it is.
    const auto* generator = motion::generatorOf(*found);
    return generator != nullptr ? juce::String(generator->name.data(), generator->name.size()) : motion::ui::sourceKind(*found);
}

const motion::GeneratorDefinition* MotionPropertyInspector::targetGenerator() const {
    return motion::generatorFor(processor.document.project(), target);
}

std::optional<std::pair<bool, bool>> MotionPropertyInspector::currentModes() const {
    const auto& project = processor.document.project();
    const auto* group = motion::findGroup(project, target);
    if (group != nullptr) { return std::make_pair(group->spatialPath, group->quaternionRotation); }
    const auto* track = motion::findClipTrack(project, target);
    if (track == nullptr || track->kind != motion::TrackKind::visual) { return std::nullopt; }
    const auto* clip = motion::findClip(project, target);
    return std::make_pair(clip->spatialPath, clip->quaternionRotation);
}

void MotionPropertyInspector::setMotionMode(bool path, bool enabled) {
    const auto id = target;
    const auto found = motion::findPropertyTarget(processor.document.project(), id);
    if (!found.has_value() || found->locked) { return; }
    const std::string prefix = path ? "position." : "rotation.";
    processor.document.edit(path ? (enabled ? "Use spatial path" : "Use separate position axes") : (enabled ? "Use quaternion rotation" : "Use Euler rotation"),
        [id, path, enabled, prefix](motion::Project& project) {
        const auto apply = [&](auto& owner) {
            (path ? owner.spatialPath : owner.quaternionRotation) = enabled;
            if (!enabled) { return; }
            std::set<double> times;
            for (const auto axis : {"x", "y", "z"}) {
                for (const auto& key : owner.properties[prefix + axis].keyframes()) { times.insert(key.time); }
            }
            for (const auto axis : {"x", "y", "z"}) {
                auto& curve = owner.properties[prefix + axis];
                const auto copy = curve;
                for (const auto time : times) {
                    if (std::none_of(copy.keyframes().begin(), copy.keyframes().end(), [time](const auto& key) { return key.time == time; })) {
                        curve.setKeyValue(time, copy.evaluateBase(time));
                    }
                }
            }
        };
        for (auto& group : project.groups) { if (group.id == id) { apply(group); } }
        auto* clip = motion::changeClip(project, id);
        if (clip != nullptr) { apply(*clip); }
    });
}

juce::Component* MotionPropertyInspector::routeTargetAt(juce::Point<int> point) {
    auto* component = getComponentAt(point);
    while (component != nullptr && component != this) {
        if (component->getProperties().contains("routeProperties")) { return component; }
        component = component->getParentComponent();
    }
    return nullptr;
}
