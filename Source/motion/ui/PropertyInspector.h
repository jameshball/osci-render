#pragma once

#include <set>

#include "MotionIcons.h"
#include "PropertyEditing.h"
#include "Chip.h"
#include "KeyframeButton.h"
#include "TileGrid.h"
#include "PropertyRow.h"

#include "../MotionProcessor.h"
#include "PropertyHelp.h"
#include "ScrubField.h"
#include "../model/PropertyList.h"
#include "../model/ColourSpace.h"
#include "../model/SpatialMotion.h"
#include "../model/Drawing.h"

// Scrolling transform/appearance inspector for one property target (object,
// group, audio clip or camera). Rows group related axes; each row keys all of
// its axes at once and navigates between its keys. Values edit at the key
// under the playhead (frame-aligned) or, for animated curves, create one.
class MotionPropertyInspector final : public juce::Component, public juce::DragAndDropTarget {
public:
    explicit MotionPropertyInspector(MotionProcessor& owner);

    // How its rows edit, as effects' parameters and search do (its owner
    // says what an edit selects and where a selected key is).
    motion::ui::PropertyEditing editing;
    // The row's modulation chip: open the graph (oscillator, routes, link) for this property.
    std::function<void(motion::Id, const std::string&)> onModulate;
    // Opens a popover pointing at `anchor` (the colour picker).
    std::function<void(std::unique_ptr<juce::Component>, juce::Component& anchor)> onShowPopover;
    // Double-clicking a camera's name renames it.
    std::function<void(motion::Id, const juce::String&)> onRename;

    // A section above the property rows (the clip's timing), sized by
    // `height`; 0 hides it.
    void setLead(juce::Component* component, std::function<int()> height);
    // A section below the property rows (the owner's effects).
    // `title` heads it as a section of its own (Effects).
    // A full-width trail draws its own sections, edge to edge like these.
    void setTrail(juce::Component* component, std::function<int()> height, juce::String title = {}, bool fullWidth = false);
    // What the header says when the target has no properties of its own (a
    // track or the composition, shown for their effects).
    void setHeading(std::optional<std::pair<juce::String, juce::String>> value);
    void relayout() { layoutContent(); }
    // Scrolls so `component` (inside the inspector) is fully in view.
    // Scrolled to and marked, as osci::reveal does, once laid out.
    void reveal(juce::Component& component, osci::RevealOptions options);
    void setTarget(motion::Id id);
    void setSelectionCount(std::size_t count);

    // Rebuilds rows only when the target's property set changes, updates the
    // header and modes, then the values.
    void refresh();
    // Only the values and key states at the playhead, for playback ticks.
    void refreshValues();

    // Modulators dragged from the library route to the field or row dropped on.
    std::function<void(motion::Id modulator, motion::Id target, std::vector<std::string> properties)> onRouteModulator;
    // Bursts of particles are to follow the music, and there isn't any.
    std::function<void(motion::Id particles)> onMusicWanted;
    // While a modulator hovers a field or row, the route it would make (none
    // when it leaves), so its effect shows before the drop.
    struct RouteRequest { motion::Id modulator = 0, target = 0; std::vector<std::string> properties; };
    std::function<void(std::optional<RouteRequest>)> onRoutePreview;
    // The Anchor row's centre button.
    std::function<void(motion::Id)> onCentreAnchor;
    // The share of the beam's time an object gets at the playhead, beside
    // its Beam; none when it isn't drawn there.
    std::function<std::optional<double>(motion::Id)> beamShare;
    void setModulatorDrag(bool active);
    // An effect from the library dropped on Properties outside its effects:
    // added after them, when the selection takes effects.
    std::function<bool()> acceptsEffects;
    std::function<void(const std::string& type)> onEffectDropped;
    std::function<void(bool)> onEffectHover;
    bool isInterestedInDragSource(const SourceDetails& details) override {
        const auto description = details.description.toString();
        return description.startsWith("motion-modulator:") || (isEffect(details) && acceptsEffects && acceptsEffects());
    }
    static bool isEffect(const SourceDetails& details) { return details.description.toString().startsWith("motion-effect:"); }
    void itemDragMove(const SourceDetails& details) override;
    std::optional<RouteRequest> routeRequest(const SourceDetails& details, juce::Component* found) const;
    bool previewingRoute = false;
    void itemDragExit(const SourceDetails&) override;
    void itemDropped(const SourceDetails& details) override;
    void paintOverChildren(juce::Graphics& g) override;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    struct Field {
        explicit Field(const motion::PropertySpec& value) : spec(value) {}
        motion::PropertySpec spec;
        motion::ui::ScrubField editor;
    };
    // The Colour row's swatch: the colour at the playhead; a click opens the picker.
    struct Swatch : juce::Button {
        Swatch();
        void paintButton(juce::Graphics& g, bool highlighted, bool) override;
        void setColour(juce::Colour value);
        juce::Colour colour = juce::Colours::white;
    };
    // A group of a property's axes (Position: X, Y, Z), on the shared row's
    // gutter: its name above them, or beside a single value.
    struct Row : motion::ui::PropertyRow {
        juce::String group, section;
        // What makes it (a generator's numbers, a fractal's depth, a
        // script's sliders, a light's colour), so it comes first, above the
        // clip's timing.
        bool first = false;
        // Whether it does anything as the clip is now (Particles' own rows).
        bool applies = true;
        std::vector<std::unique_ptr<Field>> fields;
        std::unique_ptr<Swatch> swatch;
        // Position: one spatial path; Rotation: quaternion orientation.
        std::unique_ptr<motion::ui::Chip> mode;
        bool misaligned = false; // mode on, but axes no longer share key times
        juce::String note; // beside a single value: what it amounts to (Beam's share)
        // A single value sits on one line: its name, then the value in the
        // grid's last column, beside its keys.
        bool compact() const { return (fields.size() == 1 || pair()) && mode == nullptr && swatch == nullptr; }
        // Two that are one thing (how far and how wide), side by side.
        bool pair() const { return fields.size() == 2 && group == "Throw"; }
        int preferredHeight() const { return compact() ? motion::style::controlHeight : 17 + motion::style::controlHeight; }
        void paint(juce::Graphics& g) override;
        void resized() override;
    };
    // The scrolled page: rows, and between groups of them a hairline and the
    // group's heading (Transform, Appearance, ...), which may carry a muted
    // note at its right (Effects, when there are none: where they come from).
    struct Content : juce::Component {
        explicit Content(MotionPropertyInspector& inspector) : unfold(*this, [&inspector] { inspector.layoutContent(); }) {}
        struct Section {
            int y = 0;
            juce::String title, note;
        };
        std::vector<Section> sections;
        void paint(juce::Graphics& g) override;
        // Opening a fold (Advanced, an effect's card) slides what is below, as
        // a message under a field does.
        motion::style::Unfold unfold;
    };
    static constexpr int sectionGap = 10, sectionHeading = 26;
    // How a surface draws itself, as tiles: its edges, outline and patterns,
    // each on or off at a click, its rows below only for those on.
    std::unique_ptr<motion::ui::TileGrid> surfaceTiles;
    // Wireframe or solid: whether its faces hide what is behind them.
    std::unique_ptr<motion::ui::TileGrid> solidTiles;
    // A light's presets, as tiles: steady, or moving on its own.
    std::unique_ptr<motion::ui::TileGrid> presetTiles;
    // How lyrics change from line to line.
    std::unique_ptr<motion::ui::TileGrid> lineTiles;
    // How particles come out; or, where they come out of others, where from.
    std::unique_ptr<motion::ui::TileGrid> wayTiles, whenTiles, outTiles;
    void burstWithMusic();
    // A choice from a list, on a row like any other's.
    struct ListRow : juce::Component {
        ListRow(const juce::String& name, const juce::String& tooltip);
        void paint(juce::Graphics& g) override;
        void resized() override;
        juce::ComboBox list;
    };
    std::unique_ptr<ListRow> lookList, sourceList;
    std::vector<motion::Id> sources;
    // The clips they can be drawn as, listed after the looks there always are.
    std::vector<motion::Id> figures;
    static constexpr int firstFigure = static_cast<int>(motion::particles::lookLabels.size());
    void addParticleChoices();
    bool refreshParticles(const motion::PropertyTarget& found, double time);
    // How a camera shades: by brightness, or by hatching.
    std::unique_ptr<motion::ui::TileGrid> shadingTiles;
    // Fills `slot` with two chips for a property that is off (0) or on (100),
    // as Shading's and Solidity's are; picking one records undoLabels' entry.
    void addChoiceTiles(std::unique_ptr<motion::ui::TileGrid>& slot, const juce::String& title, const char* property, std::vector<motion::ui::TileGrid::Choice> choices, std::array<juce::String, 2> undoLabels);
    // Under Surface's or Shading's tiles, the numbers behind them, folded
    // away until asked for; shown only when opening it would show some.
    motion::style::Disclosure advanced {"More settings", "More", "More"};
    bool advancedAvailable = false;
    // A row of those numbers (Mirror is no style, and always shows).
    bool isAdvanced(const Row& row) const;
    bool holdsModels() const;
    // Puts the tiles in step with the target at `time`, and shows the
    // Surface rows that are on; true when which show changed.
    bool refreshTiles(const motion::PropertyTarget& found, double time);

    // Whether a property is driven, by a modulator or a link.
    bool isDriven(std::string_view property) const;
    void build();
    void layoutContent();

    // A property's value at `time` before its drivers: its curve's, or its default.
    double baseValue(const motion::PropertyTarget& found, std::string_view property, double time) const;
    // A field's edit: with Scale linked, the other axes keep their proportions
    // to the edited one (all take its value when it was zero).
    motion::ui::PropertyEditing::Values edited(const std::string& property, double value) const;
    bool scaleLinked() const;
    // A row's properties, and each with its default (a fractal's depth is its source's).
    static std::vector<std::string> propertiesOf(const Row& row);
    static motion::ui::PropertyEditing::Values defaultsOf(const Row& row);
    // The row's red, green and blue as shown (0..1).
    static motion::Hsb colourOf(const Row& row);
    // The picker edits all three channels as one gesture and one undo step.
    void openColourPicker(Row& row);
public:
    // Alt+Shift+P/R/S/T, as in After Effects: key a group at the playhead.
    bool toggleGroupKeys(const juce::String& group);
    // A row Properties shows for its target, as search finds it: its group
    // (Position), its fields' names (Position X...), the section it sits in,
    // and whether it is folded under Advanced.
    struct SearchableRow {
        std::string property;
        juce::String group, section;
        juce::StringArray labels;
        bool advanced = false;
        // Why it isn't shown now (Noise phase while there is no noise).
        juce::String unavailable;
        // Whose it is, and the properties whose values it shows and takes
        // (none for a colour, which its picker sets).
        motion::Id target = 0;
        std::vector<std::string> properties;
    };
    std::vector<SearchableRow> searchableRows() const;
    // Scrolls to the row holding `property` and marks it, opening Advanced
    // first when it is folded there, with its first field taking the keys;
    // false when no row shows it.
    bool revealProperty(const std::string& property);
    // Whether what it shows has `group` (Position, Colour...) to key.
    bool showsGroup(const juce::String& group) const;
private:

    // What a clip shows, named by its source rather than "Object"; a
    // generator's by the generator (Sphere, Point light).
    juce::String sourceKind(motion::Id clip) const;
    // What generates the target clip, whose parameters open its page.
    const motion::GeneratorDefinition* targetGenerator() const;
    // (spatial path, quaternion rotation) of the target clip or group.
    std::optional<std::pair<bool, bool>> currentModes() const;
    // Turning a mode on keys every axis wherever any axis has a key, so the
    // three curves share key times and the path or orientation applies.
    void setMotionMode(bool path, bool enabled);

    MotionProcessor& processor;
    // Home and End go to the composition's start and end, as they do with the
    // focus anywhere else, rather than scrolling the rows.
    struct Viewport final : osci::ScrollFadeViewport {
        bool keyPressed(const juce::KeyPress& key) override {
            if (key == juce::KeyPress::homeKey || key == juce::KeyPress::endKey) { return false; }
            return osci::ScrollFadeViewport::keyPressed(key);
        }
    };
    Viewport viewport;
    // Scrolled, the rows slide under the heading: a rule marks where.
    Content content {*this};
    // The panel's header: what is edited (renamed by double-click for a
    // camera), and its kind at the right; "Properties" with nothing to edit.
    juce::Label title, kind;
    // Why a shape made from the soundtrack lies flat, when there is none.
    juce::Label noSong;
    static constexpr int headerHeight = osci::PanelHeader::height;
    void layoutHeader();
    std::vector<std::unique_ptr<Row>> rows;
    // The innermost field or row under `point` that a modulator can drive.
    juce::Component* routeTargetAt(juce::Point<int> point);
    bool modulatorDrag = false;
    juce::Component::SafePointer<juce::Component> dropTarget;
    juce::Component* lead = nullptr;
    juce::Component* trail = nullptr;
    std::function<int()> trailHeight;
    juce::String trailTitle;
    bool trailFullWidth = false;
    std::optional<std::pair<juce::String, juce::String>> heading;
    std::size_t selectionCount = 1;
    std::function<int()> leadHeight;
    // The target's properties as shown: those that do something here, and
    // any others in use.
    std::vector<motion::ListedProperty> listed;
    motion::Id target = 0;
    // Rows shown only while in use that have been shown for `keptFor`.
    std::set<std::string> keptRows;
    motion::Id keptFor = 0;
    juce::String layoutSignature = "none";
    bool empty = true, motionModes = false;
};
