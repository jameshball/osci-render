#pragma once

#include <type_traits>

#include <JuceHeader.h>
#include "../../LookAndFeel.h"
#include "../model/KeyEasing.h"
#include <array>

// One place for osci-motion's visual language: a restrained dark palette built
// on the shared osci theme, four type styles and a 4 px spacing grid.
namespace motion::style {
inline constexpr int gap = 4;
inline constexpr int padding = 8;
inline constexpr int controlHeight = 24;
// The three corner radii: small for swatches, key glyphs and the segments
// inside a control; control for buttons, fields, combos, chips, menu items
// and library rows; panel for panels, popovers and floating strips.
inline constexpr float radiusSmall = 2.0f, radiusControl = 4.0f, radiusPanel = 6.0f;
// The three icon sizes: toolbars and row actions, labelled buttons, and
// chips. A badge or a lock in a narrow column may be smaller, and an empty
// state's illustration larger.
inline constexpr float iconLarge = 18.0f, iconMedium = 16.0f, iconSmall = 14.0f;

// osci-motion's own green, as in its icon and logo (osci-render's and
// sosci's too).
inline juce::Colour brand() { return juce::Colour(0xff56d836); }
// Green means one thing: what is selected or focused, and the one action a
// panel exists for. A switch, tool or toggle that is on is neutral. It is
// the brand's green, so there is one green in the editing UI.
inline juce::Colour accent() { return brand(); }
// The wash behind a selected row, region or choice.
inline juce::Colour accentFill() { return accent().withAlpha(.12f); }
// The primary action's fill.
inline juce::Colour accentStrong() { return accent().withAlpha(.5f); }
// A toggle, tool or switch that is on.
inline juce::Colour onFill() { return juce::Colours::white.withAlpha(.16f); }
// Neutral washes over the dark surfaces, faintest first: what the pointer is
// over; a control at rest, or a neutral selection; a hairline (a rule, a
// separator, a border); and a control pressed.
inline juce::Colour hoverFill() { return juce::Colours::white.withAlpha(.05f); }
inline juce::Colour restFill() { return juce::Colours::white.withAlpha(.07f); }
inline juce::Colour hairline() { return juce::Colours::white.withAlpha(.08f); }
inline juce::Colour pressFill() { return juce::Colours::white.withAlpha(.12f); }
// Every button's wash: the hover fill as the pointer fades in (`hover`
// from 0 to 1), the press fill while held.
inline juce::Colour wash(float hover, bool down) { return down ? pressFill() : hoverFill().withMultipliedAlpha(hover); }
// The time and value grids behind the timeline and the Graph: the snap
// grid's fine lines, the labelled ticks', and the Graph's zero.
inline juce::Colour gridMinor() { return juce::Colours::white.withAlpha(.03f); }
inline juce::Colour gridMajor() { return juce::Colours::white.withAlpha(.055f); }
inline juce::Colour gridZero() { return juce::Colours::white.withAlpha(.12f); }

// The only type styles in osci-motion. All UI text uses one of these;
// MotionTypographyTest fails if code anywhere else asks for a font.
// title: panel and tab names, the inspector heading, group names.
// body: values, names, menus, buttons, pickers and editors.
// caption: field labels, hints, secondary details and the ruler.
// heading: section headings in Properties, popovers and forms.
// mono: the position readout and code; monoCaption: the full-screen
// Scope's time, at caption size.
// display: the app's name on the start screen, and nothing else.
// The separator between short facts, as in the status bar.
inline juce::String dot() { return juce::String::fromUTF8(" \xc2\xb7 "); }
// How a typed time or length reads, for every field that takes one.
inline juce::String timeHint() { return "a time as the ruler shows it, or with s for seconds, f for frames or b for bars.beats (5.1b)"; }
inline juce::String lengthHint() { return "a length as the ruler shows it, or with s for seconds, f for frames or b for bars.beats (1.2b is a bar and two beats)"; }
// A number without decimals when it is whole, else with this many.
inline juce::String trimmed(double value, int decimals) { return juce::String(value, value == std::round(value) ? 0 : decimals); }
inline juce::String hertz(double value) { return trimmed(value, 2) + " Hz"; }
// A sample rate: 48 kHz, 44.1 kHz.
inline juce::String kilohertz(double rate) { return juce::String(rate / 1000.0, rate == std::floor(rate / 1000.0) * 1000.0 ? 0 : 1) + " kHz"; }
inline juce::String bpm(double value) { return trimmed(value, 2) + " BPM"; }
inline juce::Font title() { return juce::Font(juce::FontOptions(13.0f, juce::Font::bold)); }
inline juce::Font body() { return juce::Font(juce::FontOptions(13.0f)); }
inline juce::Font caption() { return juce::Font(juce::FontOptions(11.0f)); }
// A text button set with this property true is lettered in caption() rather
// than body(): one sitting in a line of caption text.
inline const juce::Identifier captionButton {"motionCaptionButton"};
// How wide a caption laid over a field is, set on the field, so its value
// keeps clear of it.
inline const juce::Identifier captionWidth {"motionCaptionWidth"};
// A short muted note a section's heading carries at its right, set on what
// the section shows (Effects, when there are none: where they come from).
inline const juce::Identifier headingNote {"motionHeadingNote"};
inline juce::Font buttonFont(const juce::Button& button) { return button.getProperties()[captionButton] ? caption() : body(); }
// A label's whole text as its tooltip, only while its bounds cut it short
// (roughly, for a label tall enough to wrap onto more lines).
inline void tooltipWhenCut(juce::Label& label) {
    auto& look = label.getLookAndFeel();
    const auto font = look.getLabelFont(label);
    const auto area = look.getLabelBorderSize(label).subtractedFrom(label.getLocalBounds());
    const auto lines = std::max(1, static_cast<int>(static_cast<float>(area.getHeight()) / font.getHeight()));
    const auto cut = juce::TextLayout::getStringWidth(font, label.getText()) > static_cast<float>(area.getWidth() * lines);
    label.setTooltip(cut ? label.getText() : juce::String());
}
inline juce::Font heading() { return juce::Font(juce::FontOptions(11.0f, juce::Font::bold)); }
inline juce::Font display() { return juce::Font(juce::FontOptions(19.0f, juce::Font::bold)); }
inline juce::Font mono() { return juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 13.0f, juce::Font::plain)); }
inline juce::Font monoCaption() { return juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.0f, juce::Font::plain)); }
// A shortcut written "Cmd+Shift+F9" as the platform shows it: ⇧⌘F9 on macOS,
// Ctrl+Shift+F9 elsewhere, with arrow keys as arrows (⇧←) and Delete as ⌫.
// Mouse gestures ("Alt+wheel") keep their words.
inline juce::String shortcutText(const juce::String& raw) {
   #if JUCE_MAC
    if (raw.containsIgnoreCase("wheel") || raw.containsIgnoreCase("drag") || raw.containsIgnoreCase("click") || raw.contains(" ")) { return raw.replace("Cmd", juce::String::fromUTF8("\u2318")); }
    const auto arrow = [](const juce::String& key) {
        for (const auto& [word, glyph] : std::initializer_list<std::pair<const char*, const char*>> {{"Left", "\u2190"}, {"Right", "\u2192"}, {"Up", "\u2191"}, {"Down", "\u2193"}, {"Delete", "\u232b"}}) {
            if (key == word) { return juce::String::fromUTF8(glyph); }
        }
        return key;
    };
    auto parts = juce::StringArray::fromTokens(raw, "+", "");
    if (raw.endsWith("+")) { parts.removeEmptyStrings(); parts.add("+"); }
    if (parts.size() < 2) { return arrow(raw); }
    const auto key = arrow(parts[parts.size() - 1]);
    parts.remove(parts.size() - 1);
    juce::String result;
    for (const auto& [name, glyph] : std::initializer_list<std::pair<const char*, const char*>> {{"Ctrl", "\u2303"}, {"Alt", "\u2325"}, {"Shift", "\u21e7"}, {"Cmd", "\u2318"}}) {
        if (parts.contains(name)) { result << juce::String::fromUTF8(glyph); }
    }
    return result + key;
   #else
    return raw.replace("Cmd", "Ctrl");
   #endif
}
// A menu item showing its shortcut on the right.
inline juce::PopupMenu::Item menuItem(const juce::String& text, int id, const juce::String& shortcut) {
    juce::PopupMenu::Item item(text);
    item.itemID = id;
    item.shortcutKeyDescription = shortcutText(shortcut);
    return item;
}

// The beam's phosphor green: traces, previews and the playhead. Keys are
// neutral (or their axis' colour) so they never read as selected.
inline juce::Colour key() { return juce::Colour(0xff72de98); }
inline juce::Colour playhead() { return key(); }
inline juce::Colour keyTick() { return juce::Colours::white.withAlpha(.7f); }
// Orange, apart from solo's yellow and the tangent handles' gold.
inline juce::Colour marker() { return juce::Colour(0xffeb9a5c); }
inline juce::Colour tempo() { return juce::Colour(0xff8fb6e8); }
// The selected stroke or point, brighter than the key green.
inline juce::Colour selection() { return juce::Colour(0xff9affb3); }
// A modulated property's value after its drivers, beside its keys: a hue
// no axis uses, so a channel's keys and its result never look alike.
inline juce::Colour result() { return juce::Colour(0xffbfa6ff); }
inline juce::Colour tangent() { return juce::Colour(0xffe7bc6c); }
inline juce::Colour motionPath() { return juce::Colour(0xffb8d4ea); }
inline juce::Colour waveform() { return juce::Colour(0xff97c7df); }
// Softer than osci::Colours::danger() for text and refusals on dark panels.
inline juce::Colour error() { return juce::Colour(0xffe98080); }
inline juce::Colour axisX() { return juce::Colour(0xffe07a7a); }
inline juce::Colour axisY() { return juce::Colour(0xff7ad69a); }
inline juce::Colour axisZ() { return juce::Colour(0xff7aa6e0); }
// A spec's axis (X/Y/Z) as its colour; anything else (a colour's H/S/B)
// takes the fallback.
inline juce::Colour axisColour(std::string_view axis, juce::Colour fallback = key()) {
    const auto letter = axis.empty() ? ' ' : axis[0];
    if (letter == 'X') { return axisX(); }
    if (letter == 'Y') { return axisY(); }
    if (letter == 'Z') { return axisZ(); }
    return fallback;
}

// Clip families are distinguished by hue at equal, low saturation.
inline juce::Colour visualClip() { return juce::Colour(0xff2e5a63); }
inline juce::Colour audioClip() { return juce::Colour(0xff2f4657); }
// A neutral slate: lilac means modulation.
inline juce::Colour compositionClip() { return juce::Colour(0xff464b58); }
// A track's mute, solo and lock switches when on.
inline juce::Colour trackMute() { return juce::Colour(0xff8b6434); }
// Solo is yellow and mute amber, as in Ableton and Logic: green stays for
// selection.
inline juce::Colour trackSolo() { return juce::Colour(0xff8a7a26); }
inline juce::Colour trackLock() { return juce::Colour(0xff5c5f6b); }
// Track label colours (After Effects / Premiere style), muted for clip fills.
// Index 0 means "automatic" (by clip kind).
struct TrackLabel { const char* name; std::uint32_t argb; };
inline const std::array<TrackLabel, 9>& trackLabels() {
    static const std::array<TrackLabel, 9> labels {{
        {"Automatic", 0}, {"Red", 0xff6e3a3a}, {"Orange", 0xff735033}, {"Yellow", 0xff6b6331}, {"Green", 0xff34524a},
        {"Aqua", 0xff2f5a5e}, {"Blue", 0xff2f4657}, {"Purple", 0xff4a4260}, {"Pink", 0xff66405a}}};
    return labels;
}

// The clock animations run on, in milliseconds.
inline double animationClock() { return juce::Time::getMillisecondCounterHiRes(); }

// A short eased fade for hover feedback. It runs only while changing.
class Fade final {
public:
    explicit Fade(juce::Component& owner) : animation(&owner) {
        animation.setValueChangedCallback([&owner](float) { owner.repaint(); });
    }
    void setTarget(bool on) {
        if (on != animation.getTargetState()) { animation.animateTo(on, 120, juce::Easings::createEaseOut()); }
    }
    // Buttons call this from buttonStateChanged(): lit while hovered and enabled.
    void follow(const juce::Button& button) { setTarget(button.isOver() && button.isEnabled()); }
    float value() const { return animation.getProgress(); }
private:
    osci::ToggleAnimationController animation;
};

// A borderless chevron for compact previous/next navigation.
class ChevronButton final : public juce::Button {
public:
    ChevronButton(const juce::String& name, bool pointsRight) : juce::Button(name), right(pointsRight) { setWantsKeyboardFocus(false); }
    void paintButton(juce::Graphics& g, bool highlighted, bool down) override {
        const auto centre = getLocalBounds().toFloat().getCentre();
        const auto size = 3.5f;
        juce::Path chevron;
        const auto direction = right ? 1.0f : -1.0f;
        chevron.startNewSubPath(centre.x - size * .5f * direction, centre.y - size);
        chevron.lineTo(centre.x + size * .5f * direction, centre.y);
        chevron.lineTo(centre.x - size * .5f * direction, centre.y + size);
        const auto alpha = !isEnabled() ? .25f : (down ? 1.0f : highlighted ? .9f : .6f);
        g.setColour(osci::Colours::text().withAlpha(alpha));
        g.strokePath(chevron, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
private:
    bool right;
};

// A fold's chevron in `arrow` (8 px square): down when open, right when folded.
// A picture of what `component` shows on screen now (the part not scrolled
// or clipped out of view), so a closing fold can keep drawing what it hid.
struct Snapshot {
    juce::Image image;
    juce::Rectangle<int> area; // where it was taken, in the component

    static Snapshot of(juce::Component& component) {
        auto area = component.getLocalBounds();
        for (auto* parent = component.getParentComponent(); parent != nullptr; parent = parent->getParentComponent()) { area = area.getIntersection(component.getLocalArea(parent, parent->getLocalBounds())); }
        if (area.isEmpty() || !component.isShowing()) { return {}; }
        const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(component.getScreenBounds());
        const auto scale = display != nullptr ? static_cast<float>(display->scale) : 1.0f;
        return {component.createComponentSnapshot(area, true, scale), area};
    }
};

// What a fold closes, still drawn from a Snapshot while what is below slides
// up over it: shown only above cover() (in its parent), so it is covered
// rather than overlapped, and never in the way of the pointer.
class FoldGhost final : public juce::Component {
public:
    FoldGhost(juce::Component& parent, Snapshot taken, juce::Rectangle<int> band, std::function<int()> coverTop) : picture(std::move(taken)), cover(std::move(coverTop)) {
        setInterceptsMouseClicks(false, false);
        setBounds(band);
        parent.addAndMakeVisible(this);
        toFront(false);
    }
    void paint(juce::Graphics& g) override {
        const auto shown = juce::jlimit(0, getHeight(), cover() - getY());
        if (shown <= 0 || !picture.image.isValid()) { return; }
        g.reduceClipRegion(0, 0, getWidth(), shown);
        g.drawImage(picture.image, picture.area.toFloat().translated(static_cast<float>(-getX()), static_cast<float>(-getY())));
    }

private:
    Snapshot picture;
    std::function<int()> cover;
};

// Folds open and close like a drawer, wherever something folds between
// other content. Opening, what was below slides down to its new place
// (180 ms) and what the fold brings in shows as it is uncovered; closing,
// what is below slides up (150 ms) over what the fold hid, which stays drawn
// until covered. Nothing jumps and nothing shows through. Call before() just
// before the change and after() once laid out again; a panel that paints
// things itself (headings, hairlines) says where with setPainted() and draws
// each at offsetAt(its y). A fold nested deeper (a card in a stack in a
// panel) finds the panel's with around(). With Reduce motion on, new content
// only fades in and closing is instant.
//
// It also holds room open under a field for what it says of what was typed in
// it (FieldNote): open() and close(). Everything laid out below the field then
// rests that much lower, whatever panel it is in, by its transform, and what
// holds the field is that much taller; so panels lay themselves out as ever,
// and only what holds the Unfold takes part: it makes the panel room() taller
// and ends its layout with settle().
class Unfold final {
public:
    static constexpr double openTime = 180.0, closeTime = 150.0, fadeTime = 120.0;

    // `lay` lays the panel out again, for a panel with fields in it.
    explicit Unfold(juce::Component& area, std::function<void()> lay = {}) : owner(area), layOut(std::move(lay)) { owner.getProperties().set(key(), juce::var(static_cast<juce::int64>(reinterpret_cast<juce::pointer_sized_int>(this)))); }
    ~Unfold() {
        stop();
        owner.getProperties().remove(key());
    }

    // The Unfold of the nearest panel holding `component`, if any.
    static Unfold* around(juce::Component& component) {
        for (auto* parent = component.getParentComponent(); parent != nullptr; parent = parent->getParentComponent()) {
            const auto found = parent->getProperties()[key()];
            if (!found.isVoid()) { return reinterpret_cast<Unfold*>(static_cast<juce::pointer_sized_int>(static_cast<juce::int64>(found))); }
        }
        return nullptr;
    }

    // How tall a note is, laid out for what it is under being at `at` in a
    // panel `width` wide.
    using Arrange = std::function<int(juce::Point<int> at, int width)>;
    // Shows `note` in the panel under `under`, what is below sliding down to
    // make room; again for the same note, once it needs more or less.
    void open(juce::Component& under, juce::Component& note, Arrange arrange) {
        change(true, [&] {
            if (held.note != nullptr && held.note != &note) { held.note->setVisible(false); }
            held = {&under, &note, std::move(arrange), 0};
            owner.addAndMakeVisible(note);
        });
    }
    void close(juce::Component& note) {
        if (held.note != &note) {
            note.setVisible(false);
            return;
        }
        change(false, [this] { forget(*held.note); });
    }
    // The note is going away, and what it is under with it: the layout to
    // come closes its room.
    void forget(juce::Component& note) {
        note.setVisible(false);
        if (held.note == &note) { held = {}; }
    }
    // The room a note takes in the panel as it is being laid out, `width` wide.
    int room(int width) {
        if (held.note == nullptr) { return 0; }
        auto shown = held.under != nullptr && owner.isParentOf(held.under);
        for (auto* part = held.under.getComponent(); shown && part != &owner; part = part->getParentComponent()) { shown = part->isVisible(); }
        if (!shown) {
            forget(*held.note);
            return 0;
        }
        held.height = held.arrange({leftOf(*held.under), topOf(*held.under)}, width);
        return held.height;
    }
    // The panel is laid out: what is under a note rests below it.
    void settle() {
        for (const auto& [component, by] : rests) { if (component != nullptr) { component->setTransform({}); } }
        rests.clear();
        resting = owner.getHeight();
        if (held.note == nullptr || held.under == nullptr) { return; }
        lower(owner, 0, topOf(*held.under) + held.under->getHeight());
    }

    // Where everything shows now, from wherever a running fold has got to.
    void before() {
        was.clear();
        visit([this](juce::Component& component) {
            const auto area = shownArea(component);
            was[&component] = {area.getY(), area.getBottom(), component.getParentComponent()};
        });
        picture = osci::reduceMotion() ? Snapshot() : Snapshot::of(owner);
        height = owner.getHeight();
        auto* viewport = scroller();
        view = viewport != nullptr ? viewport->getViewPositionY() : 0;
    }
    // Moves what moved back to where it was and starts it towards its new
    // place: opening, what is new shows as that uncovers it; closing, what
    // went stays drawn until what slides up covers it.
    void after() {
        if (was.empty()) { return; }
        std::vector<juce::Component::SafePointer<juce::Component>> carried;
        for (auto& item : newcomers) {
            if (item.component != nullptr) { carried.push_back(item.component); }
        }
        stop();
        std::map<juce::Component*, int> now;
        visit([&now, this](juce::Component& component) { now[&component] = shownArea(component).getY(); });
        std::map<juce::Component*, int> shifts;
        for (const auto& [component, y] : now) {
            const auto found = was.find(component);
            if (found != was.end() && found->second.top != y) { shifts[component] = found->second.top - y; }
        }
        // What went: the outermost of it, and the band it showed in.
        std::optional<juce::Range<int>> gone;
        juce::Component* holder = nullptr;
        for (const auto& [component, old] : was) {
            if (now.contains(component) || !(old.parent == &owner || now.contains(old.parent))) { continue; }
            gone = gone.has_value() ? gone->getUnionWith({old.top, old.bottom}) : juce::Range<int>(old.top, old.bottom);
            holder = old.parent;
        }
        for (const auto& [component, y] : now) {
            const auto isNew = !was.contains(component) || std::any_of(carried.begin(), carried.end(), [component](const auto& item) { return item.getComponent() == component; });
            // Only the outermost of what is new: its children come with it.
            if (isNew && (component->getParentComponent() == &owner || was.contains(component->getParentComponent()))) { newcomers.push_back({component, y, component->getHeight(), boundsOfHolders(*component->getParentComponent(), now)}); }
        }
        const auto shiftOf = [&shifts](juce::Component* component) {
            const auto found = shifts.find(component);
            return found != shifts.end() ? found->second : 0;
        };
        for (const auto& [component, y] : now) {
            if (std::any_of(newcomers.begin(), newcomers.end(), [component](const auto& item) { return item.component.getComponent() == component; }) || !was.contains(component)) { continue; }
            const auto shift = shiftOf(component);
            places.push_back({component, y, shift, shift - shiftOf(component->getParentComponent())});
        }
        std::sort(places.begin(), places.end(), [](const auto& a, const auto& b) { return a.top < b.top; });
        was.clear();
        if (noting) { scroll(); }
        if (gone.has_value()) {
            newcomers.clear();
            if (osci::reduceMotion() || still(shifts) || !picture.image.isValid()) {
                places.clear();
                rest();
                return;
            }
            // What held it (an effect's card) shrinks as the rest slides, so
            // what went shows only within that too.
            const auto band = gone->getStart();
            const auto holders = holder != nullptr && holder != &owner && now.contains(holder) ? boundsOfHolders(*holder, now) : std::vector<int>();
            const auto coverNow = [this, band, holders] {
                auto cover = coverFrom(band);
                for (const auto bottom : holders) { cover = std::min(cover, static_cast<float>(bottom + moved(bottom))); }
                return cover;
            };
            // Where what covers it comes to rest may leave a gap (the space
            // under the fold's own row): it is cut off that much higher, so
            // it is all covered as the slide ends.
            const auto lift = std::max(0.0f, coverNow() - static_cast<float>(band));
            ghost = std::make_unique<FoldGhost>(owner, std::move(picture), juce::Rectangle<int>(0, band, owner.getWidth(), gone->getLength()), [coverNow, lift] { return juce::roundToInt(coverNow() - lift); });
            duration = closeTime;
            run();
            return;
        }
        picture = {};
        // Nothing below to slide (or Reduce motion on): what is new fades in.
        if (osci::reduceMotion() || still(shifts)) {
            places.clear();
            rest();
            if (newcomers.empty()) { return; }
            for (auto& item : newcomers) { item.component->setAlpha(0.0f); }
            fadeOnly = true;
            run();
            return;
        }
        duration = openTime;
        run();
    }

    // Where the panel paints things of its own (headings, hairlines) in its
    // new layout, so what a fold brings in shows only once uncovered by them
    // too, and what it hides stays until they cover it. Set with each layout.
    void setPainted(std::vector<int> tops) { painted = std::move(tops); }

    // How far from its laid-out `y` something the panel paints itself shows
    // now: with whatever is laid out next below it.
    int offsetAt(int y) const {
        const auto lowered = lowerAt(y);
        return lowered + moved(y + lowered);
    }
    // The same for something `painter` (inside a panel) paints at its own `y`:
    // how much further that is than `painter` itself.
    static int offsetAt(juce::Component& painter, int y) {
        const auto* unfold = around(painter);
        if (unfold == nullptr) { return 0; }
        const auto top = unfold->topOf(painter);
        return unfold->offsetAt(top + y) - (unfold->shownArea(painter).getY() - top);
    }
    // Where the foot of `painter`, inside a panel, shows now, in it.
    static int footOf(juce::Component& painter) {
        const auto* unfold = around(painter);
        if (unfold == nullptr) { return painter.getHeight(); }
        const auto top = unfold->topOf(painter);
        const auto resting = top + unfold->lowerAt(top);
        return painter.getHeight() + unfold->moved(resting + painter.getHeight()) - (unfold->shownArea(painter).getY() - resting);
    }
    bool moving() const { return frames.has_value(); }

private:
    struct Old {
        int top = 0, bottom = 0;
        juce::Component* parent = nullptr;
    };
    // Each thing laid out before and after: its new top, how far it moved
    // (shift) and how far within its parent (own, which its transform takes).
    struct Place {
        juce::Component::SafePointer<juce::Component> component;
        int top = 0, shift = 0, own = 0;
    };
    // A note open under something in the panel.
    struct Held {
        juce::Component::SafePointer<juce::Component> under, note;
        Arrange arrange;
        int height = 0;
    };
    struct Newcomer {
        juce::Component::SafePointer<juce::Component> component;
        int top = 0, height = 0;
        std::vector<int> within; // the bottoms of what holds it
    };
    static juce::Identifier key() {
        static const juce::Identifier name("motionUnfold");
        return name;
    }
    template <typename Visit> void visit(Visit&& each) {
        std::function<void(juce::Component&)> walk = [&](juce::Component& parent) {
            for (auto* child : parent.getChildren()) {
                if (!child->isVisible() || child == ghost.get()) { continue; }
                each(*child);
                walk(*child);
            }
        };
        walk(owner);
    }
    // A note opened, changed or gone: the panel laid out again, sliding.
    template <typename Change> void change(bool opening, Change&& apply) {
        const auto slides = owner.isShowing();
        if (slides) { before(); }
        apply();
        if (layOut) { layOut(); }
        noting = true;
        revealing = opening;
        if (slides) { after(); }
        noting = false;
    }
    // Laid-out places in the panel, whatever transforms there are.
    int topOf(const juce::Component& component) const {
        auto y = 0;
        for (auto* part = &component; part != nullptr && part != &owner; part = part->getParentComponent()) { y += part->getY(); }
        return y;
    }
    int leftOf(const juce::Component& component) const {
        auto x = 0;
        for (auto* part = &component; part != nullptr && part != &owner; part = part->getParentComponent()) { x += part->getX(); }
        return x;
    }
    // How much lower something laid out at `y` rests for the note open.
    int lowerAt(int y) const { return held.note != nullptr && held.under != nullptr && y >= topOf(*held.under) + held.under->getHeight() ? held.height : 0; }
    // Lowers what is laid out below `line`, and makes what the line runs
    // through taller, so what is lowered inside it still shows.
    void lower(juce::Component& parent, int top, int line) {
        for (auto* child : parent.getChildren()) {
            if (child == held.note || child == ghost.get()) { continue; }
            const auto y = top + child->getY();
            if (y >= line) {
                rests.emplace_back(child, held.height);
                child->setTransform(juce::AffineTransform::translation(0.0f, static_cast<float>(held.height)));
            } else if (child->isParentOf(held.under) && y + child->getHeight() > line + 1) {
                child->setSize(child->getWidth(), child->getHeight() + held.height);
                lower(*child, y, line);
            }
        }
    }
    int restOf(const juce::Component* component) const {
        const auto found = std::find_if(rests.begin(), rests.end(), [component](const auto& item) { return item.first.getComponent() == component; });
        return found != rests.end() ? found->second : 0;
    }
    juce::Viewport* scroller() const {
        auto* viewport = owner.findParentComponentOfClass<juce::Viewport>();
        return viewport != nullptr && viewport->getViewedComponent() == &owner ? viewport : nullptr;
    }
    // The panel grows or shrinks as the rows slide, rather than all at once,
    // and a note opened out of view is scrolled to.
    void scroll() {
        tail = height - resting;
        auto* viewport = scroller();
        if (viewport == nullptr) { return; }
        auto wanted = view;
        if (revealing && held.note != nullptr) {
            // Clear of the fade over the panel's foot, the field still in view.
            wanted = std::max(wanted, held.note->getBottom() + noteMargin - viewport->getViewHeight());
            wanted = std::min(wanted, topOf(*held.under));
        }
        viewFrom = view;
        viewTo = juce::jlimit(0, std::max(0, resting - viewport->getViewHeight()), wanted);
        viewAt = view;
        following = true;
    }
    // Whether nothing slides: nothing is below.
    bool still(const std::map<juce::Component*, int>& shifts) const { return shifts.empty() && tail == 0 && !following; }
    // The panel's height and scroll at this moment of a note's slide.
    void follow() {
        if (tail != 0) { owner.setSize(owner.getWidth(), resting + juce::roundToInt(static_cast<float>(tail) * (1.0f - eased))); }
        auto* viewport = following ? scroller() : nullptr;
        if (viewport == nullptr) { return; }
        // Scrolled by hand meanwhile, it is left there.
        if (eased > 0.0f && viewport->getViewPositionY() != viewAt) {
            following = false;
            return;
        }
        viewport->setViewPosition(viewport->getViewPositionX(), juce::roundToInt(static_cast<float>(viewFrom) + static_cast<float>(viewTo - viewFrom) * eased));
        viewAt = viewport->getViewPositionY();
    }
    // Where it shows in the panel, its fold's own move included.
    juce::Rectangle<int> shownArea(juce::Component& component) const { return owner.getLocalArea(&component, component.getLocalBounds()); }
    // The laid-out bottoms of `holder` and what holds it, inside the panel.
    std::vector<int> boundsOfHolders(juce::Component& holder, const std::map<juce::Component*, int>& now) const {
        std::vector<int> bottoms;
        for (auto* parent = &holder; parent != nullptr && parent != &owner; parent = parent->getParentComponent()) {
            const auto found = now.find(parent);
            if (found != now.end()) { bottoms.push_back(found->second + parent->getHeight()); }
        }
        return bottoms;
    }
    // How far from where it rests, `y`, something shows now.
    int moved(int y) const {
        for (const auto& place : places) {
            if (place.top >= y) { return juce::roundToInt(static_cast<float>(place.shift) * (1.0f - eased)); }
        }
        return juce::roundToInt(static_cast<float>(tail) * (1.0f - eased));
    }
    // The top of what shows next at or below `y`, where it is now.
    float coverFrom(int y) const {
        auto cover = std::numeric_limits<float>::max();
        for (const auto& place : places) {
            if (place.top >= y) { cover = std::min(cover, static_cast<float>(place.top) + static_cast<float>(place.shift) * (1.0f - eased)); }
        }
        for (const auto top : painted) {
            if (top + lowerAt(top) >= y) { cover = std::min(cover, static_cast<float>(top + offsetAt(top))); }
        }
        return cover;
    }

    void run() {
        start = animationClock();
        eased = 0.0f;
        frames.emplace(&owner, [this] { step(); });
        step();
    }
    void step() {
        static const auto curve = juce::Easings::createCubicBezier(.22f, .8f, .25f, 1.0f);
        const auto elapsed = animationClock() - start;
        const auto t = static_cast<float>(juce::jlimit(0.0, 1.0, elapsed / duration));
        eased = curve(t);
        for (const auto& place : places) {
            if (place.component == nullptr || place.own == 0) { continue; }
            place.component->setTransform(juce::AffineTransform::translation(0.0f, static_cast<float>(restOf(place.component)) + static_cast<float>(place.own) * (1.0f - eased)));
        }
        follow();
        fade = static_cast<float>(juce::jlimit(0.0, 1.0, elapsed / fadeTime));
        for (const auto& item : newcomers) {
            if (item.component == nullptr) { continue; }
            item.component->setAlpha(fadeOnly ? fade : revealed(item));
        }
        owner.repaint();
        if (t >= 1.0f && (!fadeOnly || fade >= 1.0f)) { stop(); }
    }
    // As the rows below slide off it: it fades in over the last 20% of
    // being uncovered, so nothing shows through what slides over it.
    float revealed(const Newcomer& item) const {
        auto cover = coverFrom(item.top);
        for (const auto bottom : item.within) { cover = std::min(cover, static_cast<float>(bottom + moved(bottom))); }
        // Nothing below to slide off it.
        if (cover == std::numeric_limits<float>::max()) { return tail != 0 || following ? fade : 1.0f; }
        const auto uncovered = item.height > 0 ? (cover - static_cast<float>(item.top)) / static_cast<float>(item.height) : 1.0f;
        return juce::jlimit(0.0f, 1.0f, uncovered * 5.0f - 4.0f);
    }
    void stop() {
        frames.reset();
        for (const auto& place : places) {
            if (place.component != nullptr && place.own != 0) { place.component->setTransform(juce::AffineTransform::translation(0.0f, static_cast<float>(restOf(place.component)))); }
        }
        for (const auto& item : newcomers) {
            if (item.component != nullptr) { item.component->setAlpha(1.0f); }
        }
        places.clear();
        newcomers.clear();
        ghost.reset();
        fadeOnly = false;
        rest();
        owner.repaint();
    }
    // At rest: the panel its own height, scrolled where it was going.
    void rest() {
        eased = 1.0f;
        follow();
        tail = 0;
        following = false;
    }

    static constexpr int noteMargin = 32;
    juce::Component& owner;
    std::function<void()> layOut;
    Held held;
    std::vector<std::pair<juce::Component::SafePointer<juce::Component>, int>> rests;
    // The panel's laid-out height; and a note's slide: its height and scroll before it, how much taller
    // it still shows, and where it is scrolled from and to.
    int resting = 0, height = 0, view = 0, tail = 0, viewFrom = 0, viewTo = 0, viewAt = 0;
    bool noting = false, revealing = false, following = false;
    std::map<juce::Component*, Old> was;
    std::vector<Place> places;
    std::vector<Newcomer> newcomers;
    std::vector<int> painted;
    Snapshot picture;
    std::unique_ptr<FoldGhost> ghost;
    std::optional<juce::VBlankAttachment> frames;
    double start = 0.0, duration = openTime;
    float eased = 1.0f, fade = 1.0f;
    bool fadeOnly = false;
    JUCE_DECLARE_WEAK_REFERENCEABLE(Unfold)
};

// Brings `component` in: from `offset` pixels away to its place (150 ms)
// while it fades in from nothing (90 ms), so new content reads as arriving
// rather than swapped. It moves by its transform, so nothing is laid out
// again; a second entrance on it takes over from the first. With Reduce
// motion on, it only fades.
class Entrance final : private juce::ComponentListener {
public:
    static void start(juce::Component& component, juce::Point<float> offset) {
        auto& running = all();
        const auto found = running.find(&component);
        if (found != running.end()) { delete found->second; }
        running[&component] = new Entrance(component, osci::reduceMotion() ? juce::Point<float>() : offset);
    }

private:
    static std::map<juce::Component*, Entrance*>& all() {
        static std::map<juce::Component*, Entrance*> running;
        return running;
    }
    Entrance(juce::Component& entering, juce::Point<float> from) : component(entering), offset(from), started(animationClock()) {
        component.addComponentListener(this);
        frames.emplace(&component, [this] { step(); });
        step();
    }
    ~Entrance() override {
        all().erase(&component);
        component.removeComponentListener(this);
        component.setTransform({});
        component.setAlpha(1.0f);
    }
    void step() {
        static const auto curve = juce::Easings::createCubicBezier(.22f, .8f, .25f, 1.0f);
        const auto elapsed = animationClock() - started;
        const auto moved = curve(static_cast<float>(juce::jlimit(0.0, 1.0, elapsed / 150.0)));
        const auto shown = curve(static_cast<float>(juce::jlimit(0.0, 1.0, elapsed / 90.0)));
        component.setTransform(juce::AffineTransform::translation(offset * (1.0f - moved)));
        component.setAlpha(shown);
        if (elapsed >= 150.0) { delete this; }
    }
    void componentBeingDeleted(juce::Component&) override {
        frames.reset();
        delete this;
    }
    juce::Component& component;
    juce::Point<float> offset;
    double started;
    std::optional<juce::VBlankAttachment> frames;
};
inline void enter(juce::Component& component, juce::Point<float> offset) { Entrance::start(component, offset); }

// `open` 0 points right (folded), 1 down; between, it is turning.
inline void drawFold(juce::Graphics& g, juce::Rectangle<float> arrow, float open, juce::Colour colour) {
    juce::Path chevron;
    chevron.startNewSubPath(arrow.getX() + 2, arrow.getY());
    chevron.lineTo(arrow.getRight() - 2, arrow.getCentreY());
    chevron.lineTo(arrow.getX() + 2, arrow.getBottom());
    chevron.applyTransform(juce::AffineTransform::rotation(open * juce::MathConstants<float>::halfPi, arrow.getCentreX(), arrow.getCentreY()));
    g.setColour(colour);
    g.strokePath(chevron, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}
inline void drawFold(juce::Graphics& g, juce::Rectangle<float> arrow, bool open, juce::Colour colour) { drawFold(g, arrow, open ? 1.0f : 0.0f, colour); }

// A fold's chevron turning: clicked, it turns from right to down (150 ms)
// from wherever it had got to; set from elsewhere (a panel rebuilt open), it
// simply points the new way, as it does with Reduce motion on. Its owner
// paints it with drawFold(…, at(open), …).
class FoldTurn final {
public:
    static constexpr double turnTime = 150.0;
    explicit FoldTurn(juce::Component& component) : owner(component) {}

    void turnTo(bool open) {
        const auto now = animationClock();
        turnFrom = turn(now);
        target = open ? 1.0f : 0.0f;
        turnStart = osci::reduceMotion() ? now - turnTime : now;
        if (osci::reduceMotion()) {
            owner.repaint();
            return;
        }
        turning.emplace(&owner, [this] {
            owner.repaint();
            if (animationClock() - turnStart >= turnTime) { turning.reset(); }
        });
    }
    float at(bool open) {
        if (target != (open ? 1.0f : 0.0f)) {
            turnFrom = target = open ? 1.0f : 0.0f;
            turning.reset();
        }
        return turn(animationClock());
    }

private:
    float turn(double now) const {
        static const auto curve = juce::Easings::createCubicBezier(.22f, .8f, .25f, 1.0f);
        const auto t = static_cast<float>(juce::jlimit(0.0, 1.0, (now - turnStart) / turnTime));
        return turnFrom + (target - turnFrom) * curve(t);
    }
    juce::Component& owner;
    float turnFrom = 0.0f, target = 0.0f;
    double turnStart = 0.0;
    std::optional<juce::VBlankAttachment> turning;
};

// "More" / "Less" (or its own words): a caption with a chevron that folds a
// section open.
class Disclosure final : public juce::Button {
public:
    explicit Disclosure(const juce::String& name, juce::String closedText = "More", juce::String openText = "Less") : juce::Button(name), closed(std::move(closedText)), opened(std::move(openText)) {
        setClickingTogglesState(true);
        setWantsKeyboardFocus(false);
    }
    // One text, open or closed.
    void setText(const juce::String& text) {
        if (closed == text && opened == text) { return; }
        closed = opened = text;
        repaint();
    }
    // The fold, a gap, then its longer text, with a little room after.
    int idealWidth() const { return 14 + juce::roundToInt(std::ceil(std::max(juce::TextLayout::getStringWidth(caption(), closed), juce::TextLayout::getStringWidth(caption(), opened)))) + 6; }
    void paintButton(juce::Graphics& g, bool highlighted, bool) override {
        auto area = getLocalBounds().toFloat();
        const auto turned = fold.at(getToggleState());
        drawFold(g, area.removeFromLeft(12).withSizeKeepingCentre(8, 8), turned, highlighted ? osci::Colours::text() : osci::Colours::textMuted());
        g.setFont(caption());
        // Its words change as the chevron passes halfway, so they agree.
        g.drawText(turned > .5f ? opened : closed, area.withTrimmedLeft(2), juce::Justification::centredLeft, false);
    }

private:
    void clicked() override { fold.turnTo(getToggleState()); }
    juce::String closed, opened;
    FoldTurn fold {*this};
};

// Properties' rows share one grid: three value columns, then a gutter
// with the modulation glyph and the previous, key and next buttons, so
// "is this animated or driven?" reads down one column. One-value rows put
// the value in the last column.
struct PropertyGrid {
    static constexpr int keyButtons = 12 + 18 + 12, modulateWidth = 18;
    static constexpr int gutter = modulateWidth + gap + keyButtons;
    explicit PropertyGrid(int width) {
        const auto line = width - gutter - gap;
        column = std::min(110, (line - gap * 2) / 3);
        value = 2 * (column + gap);
        modulate = width - gutter;
        keys = width - keyButtons;
    }
    int column = 0, value = 0, modulate = 0, keys = 0;
};

inline void fillPanel(juce::Graphics& g, juce::Rectangle<int> bounds) {
    g.setColour(osci::Colours::surface());
    g.fillRoundedRectangle(bounds.toFloat(), radiusPanel);
}
// A panel floating over a page, outlined like the popovers.
inline void fillFloatingPanel(juce::Graphics& g, juce::Rectangle<float> bounds, juce::Colour fill) {
    g.setColour(fill);
    g.fillRoundedRectangle(bounds, radiusPanel);
    g.setColour(hairline());
    g.drawRoundedRectangle(bounds.reduced(.5f), radiusPanel, 1.0f);
}
// A level bar's length, 0 to 1, from how loud it was since the last frame: from
// -54 dB up, evenly by ear, falling slowly from its loudest.
inline float levelShown(float gain, float before) {
    const auto now = juce::jlimit(0.0f, 1.0f, 1 + juce::Decibels::gainToDecibels(gain, -54.0f) / 54);
    return std::max({0.0f, now, before - .04f});
}
// The dark well behind a thumbnail or preview.
inline void fillWell(juce::Graphics& g, juce::Rectangle<float> bounds) {
    g.setColour(juce::Colours::black.withAlpha(.35f));
    g.fillRoundedRectangle(bounds, radiusControl);
}
// Every scrolling view: a thin quiet scrollbar, and its content fading out
// into the surface behind it at an edge with more beyond it.
inline void fadeScrolling(osci::ScrollFadeViewport& viewport, juce::Colour behind = osci::Colours::surface()) {
    viewport.setScrollBarsShown(true, false);
    viewport.setScrollBarThickness(6);
    viewport.setFadeHeight(32);
    viewport.setColour(osci::scrollFadeOverlayBackgroundColourId, behind);
}
// Popovers sit a step above the panel they point at.
inline juce::Colour popoverSurface() { return juce::Colour(0xff202126); }

// A card: a picture tile, or a library's card (Sources, Effects,
// Modulators). At rest a dark box with a neutral hairline, washed and its
// edge brightened as the pointer fades in (`hover` 0 to 1), pressed while
// held; on (chosen, selected) lit in the accent, as green means selection.
inline void paintCard(juce::Graphics& g, juce::Rectangle<float> bounds, float hover, bool on, bool down = false) {
    g.setColour(on ? accentFill().withMultipliedAlpha(1 + hover) : osci::Colours::veryDark());
    g.fillRoundedRectangle(bounds, radiusControl);
    // Every button's wash; an on card's own fill brightens instead.
    g.setColour(wash(on ? 0.0f : hover, down));
    g.fillRoundedRectangle(bounds, radiusControl);
    g.setColour(on ? accentStrong().withMultipliedAlpha(1.2f + .6f * hover) : juce::Colours::white.withAlpha(.06f + .1f * hover));
    g.drawRoundedRectangle(bounds.reduced(.5f), radiusControl, on ? 1.2f : 1.0f);
}
// Many diamonds share one path, filled once.
inline void addDiamond(juce::Path& path, juce::Point<float> centre, float radius) {
    path.startNewSubPath(centre.x, centre.y - radius);
    path.lineTo(centre.x + radius, centre.y);
    path.lineTo(centre.x, centre.y + radius);
    path.lineTo(centre.x - radius, centre.y);
    path.closeSubPath();
}
// After Effects' key glyphs: square hold, diamond linear, hourglass eased,
// circle smooth or Bezier.
enum class KeyShape { hold, linear, eased, smooth };
inline juce::Path keyShapePath(juce::Point<float> centre, float radius, KeyShape shape) {
    juce::Path path;
    if (shape == KeyShape::hold) {
        path.addRoundedRectangle(juce::Rectangle<float>(radius * 1.6f, radius * 1.6f).withCentre(centre), radius * .2f);
    } else if (shape == KeyShape::smooth) {
        path.addEllipse(juce::Rectangle<float>(radius * 1.8f, radius * 1.8f).withCentre(centre));
    } else if (shape == KeyShape::eased) {
        path.addTriangle(centre.x - radius, centre.y - radius, centre.x + radius, centre.y - radius, centre.x, centre.y);
        path.addTriangle(centre.x - radius, centre.y + radius, centre.x + radius, centre.y + radius, centre.x, centre.y);
    } else {
        addDiamond(path, centre, radius);
    }
    return path;
}
inline void drawKeyShape(juce::Graphics& g, juce::Point<float> centre, float radius, KeyShape shape) { g.fillPath(keyShapePath(centre, radius, shape)); }
inline void strokeKeyShape(juce::Graphics& g, juce::Point<float> centre, float radius, KeyShape shape, float thickness) {
    g.strokePath(keyShapePath(centre, radius, shape), juce::PathStrokeType(thickness, juce::PathStrokeType::mitered));
}
// The shape names the key's outgoing interpolation.
inline KeyShape keyShapeOf(const motion::Keyframe& key) {
    if (key.interpolation == motion::Interpolation::hold) { return KeyShape::hold; }
    if (key.interpolation == motion::Interpolation::linear) { return KeyShape::linear; }
    return motion::isEased(key) ? KeyShape::eased : KeyShape::smooth;
}
// A key as the Graph and the Timeline draw it: cut out of what is behind it
// so it never merges with a line, grown a little on hover, and white with a
// ring in its colour when selected.
inline void drawKey(juce::Graphics& g, juce::Point<float> centre, float radius, const motion::Keyframe& key, juce::Colour colour, bool selected, bool hovered, juce::Colour behind) {
    const auto shape = keyShapeOf(key);
    const auto size = hovered ? radius + 1.0f : radius;
    g.setColour(behind);
    drawKeyShape(g, centre, size + 1.75f, shape);
    if (selected) {
        g.setColour(colour);
        strokeKeyShape(g, centre, size + 3.25f, shape, 1.5f);
    }
    g.setColour(selected ? juce::Colours::white : hovered ? colour.brighter(.3f) : colour);
    drawKeyShape(g, centre, size, shape);
}
inline void drawDiamond(juce::Graphics& g, juce::Point<float> centre, float radius, bool filled, float stroke = 1.2f) {
    juce::Path diamond;
    addDiamond(diamond, centre, radius);
    if (filled) { g.fillPath(diamond); } else { g.strokePath(diamond, juce::PathStrokeType(stroke)); }
}
// A field's edge: a quiet outline fading in under the pointer and the accent
// fading in with keyboard focus, each eased (osci::HoverFade).
inline void paintFieldEdge(juce::Graphics& g, juce::Component& field, juce::Rectangle<float> bounds, bool hovered, bool focused, juce::Colour quiet = osci::Colours::outlineSubtle().withAlpha(.8f), juce::Colour rest = juce::Colours::transparentBlack) {
    const auto hover = osci::HoverFade::amount(field, hovered, 0);
    const auto focus = osci::HoverFade::amount(field, focused, 1);
    const auto edge = rest.interpolatedWith(quiet, hover).interpolatedWith(accent().withAlpha(.8f), focus);
    if (edge.getAlpha() == 0) { return; }
    g.setColour(edge);
    g.drawRoundedRectangle(bounds.reduced(.5f), radiusControl, 1.0f);
}

// The ring that shows which of several choices is under the pointer, as it
// glides between them (osci::Glide): the Scene's tools, tiles, segments.
inline void paintLens(juce::Graphics& g, juce::Rectangle<float> ring, float alpha, float radius = radiusControl) {
    g.setColour(juce::Colours::white.withAlpha(.04f * alpha));
    g.fillRoundedRectangle(ring, radius);
    g.setColour(juce::Colours::white.withAlpha(.26f * alpha));
    g.drawRoundedRectangle(ring.reduced(.5f), radius, 1.0f);
}

// A dropdown: the field fill with a small stroked chevron, quiet until
// hovered, like the rest of the field-style controls.
inline void paintComboBox(juce::Graphics& g, int width, int height, juce::ComboBox& box) {
    const auto bounds = juce::Rectangle<float>(0, 0, static_cast<float>(width), static_cast<float>(height));
    g.setColour(box.findColour(juce::ComboBox::backgroundColourId));
    g.fillRoundedRectangle(bounds, radiusControl);
    const auto hovered = box.isEnabled() && box.isMouseOver(true);
    paintFieldEdge(g, box, bounds, hovered, box.hasKeyboardFocus(true));
    const auto hover = osci::HoverFade::amount(box, hovered, 0);
    const auto centre = juce::Point<float>(static_cast<float>(width) - 12.0f, static_cast<float>(height) * .5f);
    juce::Path chevron;
    chevron.startNewSubPath(centre.x - 3.5f, centre.y - 1.75f);
    chevron.lineTo(centre.x, centre.y + 1.75f);
    chevron.lineTo(centre.x + 3.5f, centre.y - 1.75f);
    g.setColour(osci::Colours::text().withAlpha(!box.isEnabled() ? .25f : .55f + .3f * hover));
    g.strokePath(chevron, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

// A button's fill: one radius everywhere. A disabled button is only an
// outline, so it never reads as available nor as a twin of the buttons
// beside it; a quiet button (no fill) shows its shape under the pointer.
inline void paintButtonBackground(juce::Graphics& g, juce::Button& button, juce::Colour colour, bool highlighted, bool down) {
    // Full bounds, so a button is exactly as tall and wide as a field beside it.
    const auto bounds = button.getLocalBounds().toFloat();
    if (!button.isEnabled()) {
        if (colour.isTransparent()) { return; }
        g.setColour(hairline());
        g.drawRoundedRectangle(bounds.reduced(.5f), radiusControl, 1.0f);
        return;
    }
    // Hover eases in and out; a press shows at once.
    const auto hover = osci::HoverFade::amount(button, highlighted);
    if (colour.isTransparent()) {
        if (!down && hover <= 0.0f) { return; }
        g.setColour(wash(hover, down));
    } else {
        g.setColour(down ? colour.brighter(.25f) : colour.brighter(.12f * hover));
    }
    g.fillRoundedRectangle(bounds, radiusControl);
}

// Routes the editor's menus, buttons and pickers through the type styles.
// A list whose value can be typed too makes the field it is typed into
// itself (ui::TypedCombo).
struct TextFieldMaker {
    virtual ~TextFieldMaker() = default;
    virtual std::unique_ptr<juce::Label> textField() = 0;
};

class LookAndFeel final : public PluginLookAndFeel {
public:
    // One button fill everywhere unless a button says otherwise.
    LookAndFeel() {
        setColour(juce::TextButton::buttonColourId, osci::Colours::surfaceRaised());
        // Selected text: a muted accent behind white, not bright green.
        setColour(juce::TextEditor::highlightColourId, accent().withAlpha(.35f));
        setColour(juce::TextEditor::highlightedTextColourId, juce::Colours::white);
        // Focus and progress in motion's green, not the shared accent.
        setColour(juce::TextEditor::focusedOutlineColourId, accent());
        setColour(juce::ProgressBar::foregroundColourId, accent());
        // A menu's gliding highlight is motion's green, as it always was.
        setColour(juce::PopupMenu::highlightedBackgroundColourId, accent().withAlpha(.6f));
        // Scroll thumbs are quiet grey everywhere, never as bright as text.
        setColour(juce::ScrollBar::thumbColourId, juce::Colours::white.withAlpha(.16f));
    }
    juce::Font getMenuBarFont(juce::MenuBarComponent&, int, const juce::String&) override { return body(); }
    // The menus sit on the window like the transport beside them, with no
    // bar of their own.
    void drawMenuBarBackground(juce::Graphics&, int, int, bool, juce::MenuBarComponent&) override {}
    static constexpr int menuPadding = 8;
    int getMenuBarItemWidth(juce::MenuBarComponent&, int, const juce::String& text) override { return juce::roundToInt(std::ceil(juce::TextLayout::getStringWidth(body(), text))) + 2 * menuPadding; }
    // Quiet like the transport's icons until hovered; an open menu lifts.
    void drawMenuBarItem(juce::Graphics& g, int width, int height, int item, const juce::String& text, bool over, bool open, bool, juce::MenuBarComponent& bar) override {
        // Hover eases in and out item by item; an open menu shows at once.
        const auto hover = osci::HoverFade::amount(bar, over && bar.isEnabled(), item);
        if (open || hover > 0.0f) {
            g.setColour(wash(hover, open));
            g.fillRoundedRectangle(juce::Rectangle<float>(static_cast<float>(width), static_cast<float>(height)).reduced(0.0f, 4.0f), radiusControl);
        }
        g.setColour(osci::Colours::text().withAlpha(bar.isEnabled() ? (open ? 1.0f : .72f + .28f * hover) : .4f));
        g.setFont(body());
        g.drawFittedText(text, 0, 0, width, height, juce::Justification::centred, 1);
    }
    juce::Font getPopupMenuFont() override { return body(); }
    // Room for an icon beside any menu item's name (the width a menu measures
    // is its text's alone), so a name beside one never squeezes to fit.
    void getIdealPopupMenuItemSize(const juce::String& text, bool separator, int standardHeight, int& width, int& height) override {
        PluginLookAndFeel::getIdealPopupMenuItemSize(text, separator, standardHeight, width, height);
        if (!separator) { width += 22; }
    }
    juce::Font getTextButtonFont(juce::TextButton& button, int) override { return buttonFont(button); }
    juce::Font getComboBoxFont(juce::ComboBox&) override { return body(); }
    void drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& colour, bool highlighted, bool down) override { paintButtonBackground(g, button, colour, highlighted, down); }
    juce::Label* createComboBoxTextBox(juce::ComboBox& box) override {
        auto* maker = dynamic_cast<TextFieldMaker*>(&box);
        return maker != nullptr ? maker->textField().release() : PluginLookAndFeel::createComboBoxTextBox(box);
    }
    // Popovers float a step above the panels they point at, with a shadow.
    void drawCallOutBoxBackground(juce::CallOutBox& box, juce::Graphics& g, const juce::Path& path, juce::Image& cachedImage) override {
        if (cachedImage.isNull()) {
            cachedImage = juce::Image(juce::Image::ARGB, box.getWidth(), box.getHeight(), true);
            juce::Graphics shadow(cachedImage);
            juce::DropShadow(juce::Colours::black.withAlpha(.5f), 24, {0, 8}).drawForPath(shadow, path);
        }
        g.drawImageAt(cachedImage, 0, 0);
        g.setColour(popoverSurface());
        g.fillPath(path);
        g.setColour(hairline());
        g.strokePath(path, juce::PathStrokeType(1.0f));
    }
    int getCallOutBoxBorderSize(const juce::CallOutBox&) override { return 16; }
    float getCallOutBoxCornerSize(const juce::CallOutBox&) override { return radiusPanel; }
    void drawComboBox(juce::Graphics& g, int width, int height, bool, int, int, int, int, juce::ComboBox& box) override { paintComboBox(g, width, height, box); }
    // Combo text keeps the field inset, starts clear of a caption laid over
    // it (see captionWidth) and stops clear of the chevron, as a dialog's does.
    void positionComboBoxText(juce::ComboBox& box, juce::Label& label) override {
        PluginLookAndFeel::positionComboBoxText(box, label);
        const auto caption = static_cast<int>(box.getProperties()[motion::style::captionWidth]);
        const auto left = (caption > 0 ? 6 + caption : 8) - getLabelBorderSize(label).getLeft();
        label.setBounds(left, 1, juce::jmax(1, box.getWidth() - chevronClearance - left), box.getHeight() - 2);
    }
    // Where combo text ends, short of the box's right edge.
    static constexpr int chevronClearance = 24;
    // Tick boxes keep body text and one tick size at any height.
    void drawToggleButton(juce::Graphics& g, juce::ToggleButton& button, bool highlighted, bool down) override {
        constexpr float tick = 14.0f;
        drawTickBox(g, button, 4.0f, (static_cast<float>(button.getHeight()) - tick) * 0.5f, tick, tick, button.getToggleState(), button.isEnabled(), highlighted, down);
        g.setColour(button.findColour(juce::ToggleButton::textColourId).withMultipliedAlpha(button.isEnabled() ? 1.0f : 0.5f));
        g.setFont(body());
        g.drawFittedText(button.getButtonText(), button.getLocalBounds().withTrimmedLeft(4 + static_cast<int>(tick) + 8).withTrimmedRight(2), juce::Justification::centredLeft, 2);
    }
    // Plain labels align with the controls around them; labels drawn as
    // fields keep their inner margin.
    juce::BorderSize<int> getLabelBorderSize(juce::Label& label) override {
        const auto border = label.getBorderSize();
        if (label.findColour(juce::Label::backgroundColourId).isTransparent() && !label.isBeingEdited()) { return {border.getTop(), 0, border.getBottom(), 0}; }
        return border;
    }
};
}

namespace motion::style {
// Dialogs keep the overlay's look but use the editor's type sizes.
class DialogLookAndFeel final : public osci::OverlayLookAndFeel {
public:
    DialogLookAndFeel() {
        setColour(juce::TextEditor::highlightColourId, accent().withAlpha(.35f));
        setColour(juce::TextEditor::focusedOutlineColourId, accent().withAlpha(.9f));
        setColour(juce::PopupMenu::highlightedBackgroundColourId, accent().withAlpha(.6f));
        setColour(juce::TextEditor::highlightedTextColourId, juce::Colours::white);
        setColour(juce::ScrollBar::thumbColourId, juce::Colours::white.withAlpha(.16f));
    }
    juce::Font getPopupMenuFont() override { return body(); }
    juce::Font getTextButtonFont(juce::TextButton& button, int) override { return buttonFont(button); }
    juce::Font getComboBoxFont(juce::ComboBox&) override { return body(); }
    void drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& colour, bool highlighted, bool down) override { paintButtonBackground(g, button, colour, highlighted, down); }
    void drawComboBox(juce::Graphics& g, int width, int height, bool, int, int, int, int, juce::ComboBox& box) override { paintComboBox(g, width, height, box); }
    // Combo text starts where a dialog field's text does.
    void positionComboBoxText(juce::ComboBox& box, juce::Label& label) override {
        osci::OverlayLookAndFeel::positionComboBoxText(box, label);
        label.setBounds(fieldIndent - label.getBorderSize().getLeft(), 1, juce::jmax(1, box.getWidth() - style::LookAndFeel::chevronClearance - fieldIndent + label.getBorderSize().getLeft()), box.getHeight() - 2);
    }
    static constexpr int fieldIndent = 8;
};

// The one action a panel exists for (Save, Add, Bake) stands out in the accent.
inline void makePrimary(juce::Button& button) { button.setColour(juce::TextButton::buttonColourId, accentStrong()); }
// An action that loses something (Discard, Remove): red, not the accent.
inline void makeDestructive(juce::Button& button) { button.setColour(juce::TextButton::buttonColourId, osci::Colours::danger().darker(.35f)); }
// A minor action beside the main ones: text only until hovered, red when
// it throws something away.
inline void makeQuiet(juce::Button& button, bool destructive = false) {
    button.setColour(juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
    button.setColour(juce::TextButton::textColourOffId, destructive ? error() : osci::Colours::textMuted());
}

// The Scene while a source is written in it (Lua, text, drawing) is a
// mode: a raised header names it ("Editing Orbit.lua", "New Lua source")
// and holds Cancel and the one action (Add for a new source, Apply
// otherwise), over a dark page. A problem turns the header's dot red.
namespace sceneEditor {
inline constexpr int headerHeight = 30, buttonWidth = 72, inset = 12;
// Places the header's buttons and returns the room left for the name.
inline juce::Rectangle<int> layoutHeader(juce::Rectangle<int> bounds, juce::Component& primary, juce::Component& cancel) {
    auto header = bounds.removeFromTop(headerHeight).reduced(inset, 4);
    primary.setBounds(header.removeFromRight(buttonWidth));
    header.removeFromRight(gap + 2);
    cancel.setBounds(header.removeFromRight(buttonWidth));
    header.removeFromRight(padding);
    return header;
}
// Whether a key pressed in the editor, but on none of its words, stops there:
// any but Save, Play and Tab would act on the timeline behind it.
inline bool keeps(const juce::KeyPress& key) {
    return key.getKeyCode() != juce::KeyPress::spaceKey && key.getKeyCode() != juce::KeyPress::tabKey && !(key.getModifiers().isCommandDown() && osci::shortcutKey(key) == 'S');
}
inline juce::Rectangle<int> page(juce::Rectangle<int> bounds) { return bounds.withTrimmedTop(headerHeight + 1); }
// Where the source's name goes, after the mode.
inline int modeWidth(const juce::String& mode = "Editing") { return juce::roundToInt(juce::TextLayout::getStringWidth(body(), mode)) + 6; }
inline juce::Rectangle<int> nameArea(juce::Rectangle<int> titleArea, const juce::String& mode = "Editing") { return titleArea.withTrimmedLeft(modeWidth(mode)); }
// `titleArea` is what layoutHeader returned; `name` is drawn after the
// mode unless the editor shows its own (an editable name).
inline void paint(juce::Graphics& g, juce::Rectangle<int> bounds, juce::Rectangle<int> titleArea, const juce::String& name = {}, const juce::String& mode = "Editing", bool problem = false) {
    auto header = bounds.removeFromTop(headerHeight);
    g.setColour(osci::Colours::surfaceRaised());
    g.fillRect(header);
    g.setColour(juce::Colours::white.withAlpha(.08f));
    g.fillRect(bounds.removeFromTop(1));
    g.setColour(osci::Colours::veryDark());
    g.fillRect(bounds);
    auto line = titleArea.withY(header.getY()).withHeight(header.getHeight());
    if (problem) {
        g.setColour(error());
        g.fillEllipse(juce::Rectangle<float>(6, 6).withCentre({static_cast<float>(line.getX()) + 3.0f, static_cast<float>(header.getCentreY())}));
        line.removeFromLeft(12);
    }
    g.setFont(body());
    g.setColour(osci::Colours::textMuted());
    g.drawText(mode, line.removeFromLeft(modeWidth(mode)), juce::Justification::centredLeft, false);
    if (name.isEmpty()) { return; }
    g.setFont(title());
    g.setColour(osci::Colours::text());
    g.drawText(name, line, juce::Justification::centredLeft, true);
}
}

// The sections under an object's properties (timing, composition, text
// animation): a muted heading, then four captioned fields two to a row.
namespace inspector {
inline constexpr int headingHeight = 16;
inline constexpr int row = 28;
inline void styleCaption(juce::Label& label, const juce::String& text) {
    label.setText(text, juce::dontSendNotification);
    label.setFont(caption());
    label.setColour(juce::Label::textColourId, osci::Colours::textMuted());
}
// Section headings (Timing, Characters) read like Properties' own
// (Transform, Effects): bold caption, brighter than a field's label.
inline void styleHeading(juce::Label& label, const juce::String& text) {
    label.setText(text, juce::dontSendNotification);
    label.setFont(heading());
    label.setColour(juce::Label::textColourId, osci::Colours::text());
    label.setBorderSize({});
}
// A label's editor fills the label from its left edge, under a caption laid
// over the field; this keeps the typed text where the shown text sits.
inline void editInPlace(juce::Label& label) {
    struct Placer : juce::Label::Listener {
        void labelTextChanged(juce::Label*) override {}
        void editorShown(juce::Label* shown, juce::TextEditor& editor) override {
            editor.setJustification(shown->getJustificationType());
            editor.setIndents(0, 0);
            // An editor keeps 2 at the right for its caret.
            auto border = shown->getBorderSize();
            if (shown->getJustificationType().testFlags(juce::Justification::right)) { border.setRight(std::max(0, border.getRight() - 2)); }
            editor.setBorder(border);
        }
    };
    static Placer placer;
    // Adding a listener twice is a no-op, so this is safe on every layout.
    label.addListener(&placer);
}
// Two fields to a row, each with its caption inside on the left as X, Y
// and Z carry their axis, and the value on the right. They share the left
// and right edges of Properties' value columns, clear of the keys' gutter;
// fields that can't be keyed (`keyless`) take that gutter too.
// Visible fields only, two to a line in order.
template <std::size_t count>
inline void layoutFields(juce::Rectangle<int>& area, std::array<juce::Label, count>& captions, const std::type_identity_t<std::array<juce::Component*, count>>& fields, bool keyless = false) {
    const PropertyGrid grid(area.getWidth());
    const auto right = keyless ? area.getWidth() : grid.value + grid.column;
    const auto half = (right - gap) / 2;
    std::vector<std::size_t> shown;
    for (std::size_t index = 0; index < fields.size(); ++index) {
        if (fields[index]->isVisible()) { shown.push_back(index); }
    }
    for (std::size_t line = 0; line * 2 < shown.size(); ++line) {
        auto bounds = area.removeFromTop(row).withWidth(right);
        for (std::size_t column = 0; column < 2 && line * 2 + column < shown.size(); ++column) {
            const auto index = shown[line * 2 + column];
            // A field alone on the last line takes the whole line.
            const auto alone = line * 2 + 1 >= shown.size();
            const auto cell = (alone ? bounds : column == 0 ? bounds.withWidth(half) : bounds.withLeft(bounds.getRight() - half)).reduced(0, 3);
            auto* combo = dynamic_cast<juce::ComboBox*>(fields[index]);
            if (combo != nullptr) { combo->setJustificationType(juce::Justification::centredRight); }
            auto& caption = captions[index];
            caption.setInterceptsMouseClicks(false, false);
            const auto width = juce::roundToInt(juce::TextLayout::getStringWidth(caption.getFont(), caption.getText())) + 2;
            // Known before the field is placed: a combo puts its text clear of it then.
            fields[index]->getProperties().set(captionWidth, width + 4);
            fields[index]->setBounds(cell);
            caption.setBounds(cell.withTrimmedLeft(6).withWidth(width));
            auto* label = dynamic_cast<juce::Label*>(fields[index]);
            if (label != nullptr) {
                label->setBorderSize({0, 6 + width + 4, 0, 6});
                editInPlace(*label);
            }
            caption.toFront(false);
        }
    }
}
}

// One form layout for every dialog: captions beside or above fields, and
// the action buttons right-aligned on the last line.
namespace dialog {
inline constexpr int margin = 12;
inline constexpr int row = 28;
inline constexpr int rowGap = 10;
inline constexpr int buttonHeight = 30;
inline constexpr int buttonWidth = 120;
inline void caption(juce::Label& label) {
    label.setFont(body());
    label.setColour(juce::Label::textColourId, osci::Colours::textMuted());
    label.setBorderSize({});
    label.setJustificationType(juce::Justification::centredLeft);
}
// Lays the buttons out right to left and returns the rest of the line.
inline juce::Rectangle<int> footer(juce::Rectangle<int>& area, std::initializer_list<juce::Component*> buttons, int width = buttonWidth) {
    auto line = area.removeFromBottom(buttonHeight);
    for (auto* button : buttons) {
        button->setBounds(line.removeFromRight(width));
        line.removeFromRight(8);
    }
    area.removeFromBottom(rowGap);
    return line;
}
// A caption beside its field.
inline void formRow(juce::Rectangle<int>& area, juce::Label& label, juce::Component& field, int captionWidth) {
    auto bounds = area.removeFromTop(row);
    label.setBounds(bounds.removeFromLeft(captionWidth));
    field.setBounds(bounds);
    area.removeFromTop(rowGap);
}
}

// Fields recess into the panel they sit on. Sheets (marked with this
// property) sit on a darker panel than the editor's, so theirs go darker.
inline constexpr const char* sheetProperty = "motionSheet";
inline bool inSheet(const juce::Component& component) {
    for (auto* parent = &component; parent != nullptr; parent = parent->getParentComponent()) {
        if (parent->getProperties().contains(sheetProperty)) { return true; }
    }
    return false;
}
inline juce::Colour fieldFill(const juce::Component& component) { return inSheet(component) ? osci::Colours::surfaceSunken() : osci::Colours::veryDark(); }
// One field look for dialogs and popovers: dark, borderless, text 8 px in.
inline void styleField(juce::Component& component) {
    auto* editor = dynamic_cast<juce::TextEditor*>(&component);
    auto* combo = dynamic_cast<juce::ComboBox*>(&component);
    if (editor != nullptr) {
        // A single line sits on the same baseline as the caption beside it.
        if (!editor->isMultiLine()) { editor->setJustification(editor->getJustificationType().getOnlyHorizontalFlags() | juce::Justification::verticallyCentred); }
        // A centred field centres its text below the top indent, so the
        // indent would push single lines low.
        const auto centred = (editor->getJustificationType().getFlags() & juce::Justification::verticallyCentred) != 0;
        editor->setIndents(DialogLookAndFeel::fieldIndent - editor->getBorder().getLeft(), centred ? 0 : editor->getTopIndent());
        editor->setColour(juce::TextEditor::backgroundColourId, fieldFill(component));
        editor->setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    }
    if (combo != nullptr) {
        combo->setColour(juce::ComboBox::backgroundColourId, fieldFill(component));
        combo->setColour(juce::ComboBox::outlineColourId, juce::Colours::transparentBlack);
    }
}
inline void styleFields(juce::Component& root) {
    styleField(root);
    for (auto* child : root.getChildren()) { styleFields(*child); }
}
// Gives a dialog's controls the editor's type sizes, including any that set
// the overlay's look themselves (the audio settings do). Sheets recess their
// fields; shared dialogs keep the overlay's, as in osci-render.
inline void restyleDialog(juce::Component& component, DialogLookAndFeel& look) {
    auto* current = &component.getLookAndFeel();
    if (current != &look && dynamic_cast<osci::OverlayLookAndFeel*>(current) != nullptr) { component.setLookAndFeel(&look); }
    if (&component.getLookAndFeel() == &look && inSheet(component)) { styleField(component); }
    for (auto* child : component.getChildren()) { restyleDialog(*child, look); }
}
// Releases the look before it is destroyed.
inline void unstyleDialogs(juce::Component& component, DialogLookAndFeel& look) {
    if (&component.getLookAndFeel() == &look) { component.setLookAndFeel(nullptr); }
    for (auto* child : component.getChildren()) { unstyleDialogs(*child, look); }
}
}

