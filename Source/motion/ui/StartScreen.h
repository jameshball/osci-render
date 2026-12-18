#pragma once

#include "MotionStyle.h"
#include "MotionIcons.h"
#include "FormControls.h"
#include <osci_gui/osci_gui.h>

namespace motion::ui {
// A project on the start screen: one opened lately, or an example.
struct StartCard {
    // `detail`: a line about it, under its name; `when`: when it was last
    // saved, beside the name.
    juce::String name, detail, when;
    juce::Image picture;
    juce::File file;
    juce::String resource;
    // The project open now, in a tile of its own: choosing it carries on.
    bool open = false;
    bool isExample() const { return resource.isNotEmpty(); }
};

// What the start screen shows first: the projects opened lately and the
// examples, as pictures in a grid, beside the ways to begin. It sits over the
// project open now, which Escape, a click outside or Continue go back to.
class StartScreen final : public juce::Component, private juce::KeyListener {
public:
    struct Actions {
        std::function<void()> newProject, openProject, showShortcuts;
        std::function<void(const juce::File&)> openRecent, revealRecent, forgetRecent;
        std::function<void(const juce::String&)> openExample;
        std::function<void(bool)> showAtStartup;
    };
    static constexpr int width = 896, height = 556;

    // The project open now, when it has anything in it to go back to, leads
    // `recentCards` as a card marked `open`.
    StartScreen(std::vector<StartCard> recentCards, std::vector<StartCard> exampleCards, bool atStartup, const juce::String& version, Actions toTake)
        : actions(std::move(toTake)), versionText(version), grid(*this) {
        setName("Start screen");
        setWantsKeyboardFocus(false);
        railLens.repaintOnlyItsArea();
        grid.recents = std::move(recentCards);
        grid.examples = std::move(exampleCards);
        rows.add(new RailRow("New project", icons::Icon::newProject, "Cmd+N", true));
        rows.getLast()->onClick = [this] { finish(actions.newProject); };
        rows.add(new RailRow("Open...", icons::Icon::folder, "Cmd+O"));
        rows.getLast()->onClick = [this] { finish(actions.openProject); };
        rows.add(new RailRow("Keyboard shortcuts", icons::Icon::keyboard, "Cmd+/"));
        rows.getLast()->onClick = [this] { finish(actions.showShortcuts); };
        for (auto* row : rows) {
            addAndMakeVisible(row);
            row->onPointer = [this, row](bool over) {
                if (over) {
                    railLens.aim(row->getBounds().toFloat());
                } else {
                    railLens.leave(railRows());
                }
            };
        }
        startup.setToggleState(atStartup, juce::dontSendNotification);
        startup.onClick = [this] {
            if (actions.showAtStartup != nullptr) { actions.showAtStartup(startup.getToggleState()); }
        };
        addAndMakeVisible(startup);
        startupLabel.setText("Show at startup", juce::dontSendNotification);
        startupLabel.setFont(style::caption());
        startupLabel.setColour(juce::Label::textColourId, osci::Colours::textMuted());
        startupLabel.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(startupLabel);

        search.setName("Search projects");
        search.setTitle("Search projects");
        search.setFont(style::body());
        search.setTextToShowWhenEmpty("Search", osci::Colours::textMuted().withAlpha(.6f));
        search.setColour(juce::TextEditor::backgroundColourId, osci::Colours::surfaceSunken());
        search.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        search.setColour(juce::TextEditor::focusedOutlineColourId, style::accent().withAlpha(.5f));
        search.setJustification(juce::Justification::centredLeft);
        search.setIndents(28, 0);
        search.onTextChange = [this] { grid.setFilter(search.getText()); };
        search.onEscapeKey = [this] {
            if (search.isEmpty()) {
                finish({});
            } else {
                search.clear();
                grid.setFilter({});
            }
        };
        search.onReturnKey = [this] { grid.openSelectedOrFirst(); };
        search.addKeyListener(this);
        addAndMakeVisible(search);

        viewport.setViewedComponent(&grid, false);
        motion::style::fadeScrolling(viewport, osci::OverlayComponent::panelColour());
        addAndMakeVisible(viewport);
        addAndMakeVisible(logo);
        setSize(width, height);
    }
    ~StartScreen() override {
        if (host != nullptr) { host->removeKeyListener(this); }
        search.removeKeyListener(this);
    }

    // Keys heard elsewhere while the screen is up: the editor can hold the
    // focus as the window opens.
    bool handleKey(const juce::KeyPress& key) { return keyPressed(key); }
    static osci::ComponentOverlay* show(juce::Component& owner, std::unique_ptr<StartScreen> screen) {
        auto overlay = std::make_unique<osci::ComponentOverlay>(std::move(screen), juce::String(), juce::Point<int>(width, height), false);
        auto* raw = overlay.get();
        osci::OverlayComponent::show(owner, std::move(overlay));
        return raw;
    }

    // The overlay holds the keyboard while it animates in, so its keys are
    // heard too.
    void parentHierarchyChanged() override {
        auto* overlay = findParentComponentOfClass<osci::OverlayComponent>();
        if (overlay == host) {
            return;
        }
        if (host != nullptr) { host->removeKeyListener(this); }
        host = overlay;
        if (host != nullptr) { host->addKeyListener(this); }
    }
    void visibilityChanged() override {
        if (!isShowing()) {
            return;
        }
        grid.appear();
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<juce::Component>(&grid)] {
            if (safe != nullptr && safe->isShowing()) { safe->grabKeyboardFocus(); }
        });
    }

    void paint(juce::Graphics& g) override {
        const auto header = getLocalBounds().removeFromTop(headerHeight);
        g.setFont(style::caption());
        g.setColour(osci::Colours::textMuted().withAlpha(.7f));
        g.drawText(versionText, header.withTrimmedLeft(logo.getRight() + 10).withTrimmedTop(4), juce::Justification::centredLeft, false);
        // The rail and the grid, set apart by a rule.
        g.setColour(style::hairline());
        g.fillRect(railWidth + railGap / 2, header.getBottom() + headerGap, 1, getHeight() - header.getBottom() - headerGap);
        g.fillRect(0, startup.getY() - 12, railWidth, 1);
    }
    // The search field's glass, over its fill; the ring under the pointer
    // over the ways to begin, as over the Scene's tools.
    void paintOverChildren(juce::Graphics& g) override {
        if (railLens.alpha() > 0.0f) { style::paintLens(g, railLens.bounds(), railLens.alpha()); }
        icons::draw(g, icons::Icon::search, search.getBounds().toFloat().removeFromLeft(28).translated(2, 0), osci::Colours::textMuted().withAlpha(.8f), style::iconMedium);
    }
    void resized() override {
        auto area = getLocalBounds();
        auto header = area.removeFromTop(headerHeight);
        const auto logoWidth = juce::roundToInt(logoHeight * logo.aspect());
        logo.setBounds(header.removeFromLeft(logoWidth).withSizeKeepingCentre(logoWidth, logoHeight));
        // Clear of the overlay's close button.
        header.removeFromRight(40);
        search.setBounds(header.removeFromRight(232).withSizeKeepingCentre(232, 28));
        area.removeFromTop(headerGap);
        auto rail = area.removeFromLeft(railWidth);
        area.removeFromLeft(railGap);
        auto bottom = rail.removeFromBottom(24);
        startup.setBounds(bottom.removeFromLeft(Switch::width + 4).withTrimmedLeft(4));
        bottom.removeFromLeft(8);
        startupLabel.setBounds(bottom);
        for (auto* row : rows) {
            // Shortcuts stand apart from the ways to begin.
            if (row->getButtonText() == "Keyboard shortcuts") {
                rail.removeFromTop(13);
            }
            row->setBounds(rail.removeFromTop(row->detail.isNotEmpty() ? 46 : 36));
            rail.removeFromTop(2);
        }
        // The grid reaches into the gap by the rule, so a card's ring isn't cut.
        viewport.setBounds(area.withTrimmedLeft(-Grid::ringPad));
        grid.layOut(area.getWidth() - scrollGutter + Grid::ringPad);
    }

private:
    static constexpr int headerHeight = 32, headerGap = 22, railWidth = 196, railGap = 25, scrollGutter = 10, logoHeight = 36;
    juce::Rectangle<int> railRows() const {
        juce::Rectangle<int> all;
        for (auto* row : rows) { all = all.isEmpty() ? row->getBounds() : all.getUnion(row->getBounds()); }
        return all;
    }

    // Runs `action` once the screen has gone: one closing animation, and
    // what comes next (a sheet asking to keep changes) not under it.
    void finish(std::function<void()> action) {
        auto* overlay = findParentComponentOfClass<osci::OverlayComponent>();
        if (overlay == nullptr) {
            if (action != nullptr) { action(); }
            return;
        }
        if (finishing) {
            return;
        }
        finishing = true;
        auto previous = std::move(overlay->onDismissRequested);
        overlay->onDismissRequested = [previous = std::move(previous), action = std::move(action)]() mutable {
            // Run from copies: dismissing destroys this callback.
            auto before = std::move(previous);
            auto then = std::move(action);
            if (before != nullptr) { before(); }
            if (then != nullptr) { then(); }
        };
        overlay->requestDismiss();
    }
    void choose(const StartCard& card) {
        if (card.open) {
            finish({});
        } else if (card.isExample()) {
            finish([open = actions.openExample, resource = card.resource] { if (open != nullptr) { open(resource); } });
        } else {
            finish([open = actions.openRecent, file = card.file] { if (open != nullptr) { open(file); } });
        }
    }

    bool keyPressed(const juce::KeyPress& key, juce::Component* origin) override {
        if (origin == &search) {
            if (key == juce::KeyPress::downKey) {
                grid.grabKeyboardFocus();
                grid.moveSelection(0, 0);
                return true;
            }
            // The field would type the letter of a shortcut.
            return key.getModifiers().isCommandDown() && keyPressed(key);
        }
        return keyPressed(key);
    }
    bool keyPressed(const juce::KeyPress& key) override {
        const auto command = juce::ModifierKeys::commandModifier;
        if (key == juce::KeyPress::escapeKey) {
            finish({});
            return true;
        }
        if (key == juce::KeyPress('n', command, 0)) {
            finish(actions.newProject);
            return true;
        }
        if (key == juce::KeyPress('o', command, 0)) {
            finish(actions.openProject);
            return true;
        }
        if (key == juce::KeyPress::leftKey || key == juce::KeyPress::rightKey || key == juce::KeyPress::upKey || key == juce::KeyPress::downKey) {
            const auto across = key == juce::KeyPress::leftKey ? -1 : key == juce::KeyPress::rightKey ? 1 : 0;
            const auto down = key == juce::KeyPress::upKey ? -1 : key == juce::KeyPress::downKey ? 1 : 0;
            grid.moveSelection(across, down);
            return true;
        }
        if (key == juce::KeyPress::returnKey || key == juce::KeyPress::spaceKey) {
            grid.openSelectedOrFirst();
            return true;
        }
        // Typing searches.
        const auto character = key.getTextCharacter();
        if (character > ' ' && !key.getModifiers().isCommandDown() && !key.getModifiers().isCtrlDown()) {
            search.grabKeyboardFocus();
            search.insertTextAtCaret(juce::String::charToString(character));
            return true;
        }
        return false;
    }

    // A way to begin: an icon, its name (with a line about it), and its keys.
    class RailRow final : public juce::Button {
    public:
        RailRow(const juce::String& name, icons::Icon glyph, const juce::String& keys, bool primary = false) : juce::Button(name), icon(glyph), shortcut(style::shortcutText(keys)), lead(primary) {
            setButtonText(name);
            setTitle(name);
            setWantsKeyboardFocus(false);
            setMouseCursor(juce::MouseCursor::PointingHandCursor);
        }
        juce::String detail;
        // The pointer reached the row or left it: the screen's ring follows.
        std::function<void(bool)> onPointer;
        void buttonStateChanged() override {
            fade.follow(*this);
            const auto over = isOver();
            if (over != pointerOver) {
                pointerOver = over;
                if (onPointer != nullptr) { onPointer(over); }
            }
        }
        void paintButton(juce::Graphics& g, bool, bool down) override {
            auto area = getLocalBounds().toFloat();
            const auto hover = fade.value();
            if (lead) {
                g.setColour(style::accentFill().withMultipliedAlpha(1.0f + hover));
                g.fillRoundedRectangle(area, style::radiusControl);
            }
            if (down) {
                g.setColour(style::pressFill());
                g.fillRoundedRectangle(area, style::radiusControl);
            }
            auto content = area.reduced(12, 0);
            const auto glyph = content.removeFromLeft(18);
            icons::draw(g, icon, glyph.withHeight(36.0f).withY(area.getY() + (detail.isNotEmpty() ? 5.0f : 0.0f)), lead ? style::accent() : osci::Colours::text().withAlpha(.6f + .3f * hover), style::iconLarge);
            content.removeFromLeft(12);
            g.setFont(style::caption());
            g.setColour(osci::Colours::textMuted().withAlpha(.55f + .35f * hover));
            const auto keysWidth = juce::TextLayout::getStringWidth(style::caption(), shortcut) + 2;
            g.drawText(shortcut, content.removeFromRight(keysWidth).withHeight(36.0f).withY(area.getY() + (detail.isNotEmpty() ? 5.0f : 0.0f)), juce::Justification::centredRight, false);
            content.removeFromRight(6);
            g.setFont(style::body());
            g.setColour(osci::Colours::text().withAlpha(lead ? 1.0f : .88f + .12f * hover));
            if (detail.isEmpty()) {
                g.drawText(getButtonText(), content, juce::Justification::centredLeft, true);
                return;
            }
            g.drawText(getButtonText(), content.withHeight(18).withY(area.getY() + 7), juce::Justification::centredLeft, true);
            g.setFont(style::caption());
            g.setColour(osci::Colours::textMuted());
            g.drawText(detail, content.withHeight(16).withY(area.getY() + 24), juce::Justification::centredLeft, true);
        }
    private:
        icons::Icon icon;
        juce::String shortcut;
        bool lead = false, pointerOver = false;
        style::Fade fade {*this};
    };

    // osci-motion's logo, its mark and its name, drawn from the brand's
    // picture: made once at the size it shows at, halving as it goes so its
    // lines stay smooth.
    class Logo final : public juce::Component {
    public:
        Logo() {
            setInterceptsMouseClicks(false, false);
            setTitle("osci-motion");
            const auto image = juce::ImageCache::getFromMemory(BinaryData::motion_logo_png, BinaryData::motion_logo_pngSize);
            if (!image.isValid()) {
                return;
            }
            // Without the empty margin at its right.
            const juce::Image::BitmapData pixels(image, juce::Image::BitmapData::readOnly);
            auto right = image.getWidth();
            while (right > 1) {
                bool empty = true;
                for (int y = 0; y < image.getHeight() && empty; ++y) { empty = pixels.getPixelColour(right - 1, y).getAlpha() == 0; }
                if (!empty) {
                    break;
                }
                --right;
            }
            source = image.getClippedImage(image.getBounds().withWidth(right));
        }
        float aspect() const { return source.isValid() ? static_cast<float>(source.getWidth()) / static_cast<float>(source.getHeight()) : 5.0f; }
        void paint(juce::Graphics& g) override {
            if (!source.isValid()) {
                return;
            }
            const auto scale = g.getInternalContext().getPhysicalPixelScaleFactor();
            const auto width = juce::roundToInt(static_cast<float>(getWidth()) * scale), height = juce::roundToInt(static_cast<float>(getHeight()) * scale);
            if (width <= 0 || height <= 0) {
                return;
            }
            if (shown.getWidth() != width || shown.getHeight() != height) {
                auto image = source;
                while (image.getWidth() / 2 >= width) { image = image.rescaled(image.getWidth() / 2, image.getHeight() / 2, juce::Graphics::highResamplingQuality); }
                shown = image.rescaled(width, height, juce::Graphics::highResamplingQuality);
            }
            g.drawImage(shown, getLocalBounds().toFloat());
        }
    private:
        juce::Image source, shown;
    };

    // The cards: projects opened lately, then the examples, each a picture
    // with its name and a line about it.
    class Grid final : public juce::Component, private juce::Timer {
    public:
        // How far a card's ring stands out from it, all round.
        static constexpr int ringPad = 7;
        explicit Grid(StartScreen& screen) : owner(screen) {
            setWantsKeyboardFocus(true);
            setMouseClickGrabsKeyboardFocus(false);
            setName("Projects");
            setTitle("Projects");
            pointerRing.onFrame = [this] { ringFrame(pointerRing, pointerPainted); };
            chosenRing.onFrame = [this] { ringFrame(chosenRing, chosenPainted); };
        }
        std::vector<StartCard> recents, examples;

        void setFilter(const juce::String& text) {
            query = text.trim();
            selected = -1;
            hovered = -1;
            layOut(getWidth());
            if (auto* viewport = findParentComponentOfClass<juce::Viewport>()) { viewport->setViewPosition(0, 0); }
        }
        // The cards rise in from the first time the grid is drawn.
        void appear() {
            if (appearedAt == 0) {
                appearedAt = juce::Time::getMillisecondCounterHiRes() + 140;
                startTimerHz(60);
                // The keys come here, wherever the window's focus was.
                juce::MessageManager::callAsync([safe = juce::Component::SafePointer<Grid>(this)] {
                    if (safe != nullptr && !safe->owner.search.hasKeyboardFocus(false)) { safe->grabKeyboardFocus(); }
                });
            }
        }
        void layOut(int fullWidth) {
            placed.clear();
            headings.clear();
            emptyRecents = {};
            // Everything sits ringPad in from either side, the room a card's ring takes.
            const auto width = fullWidth - 2 * ringPad;
            const auto cardWidth = (width - gutter * (columns - 1)) / columns;
            const auto pictureHeight = cardWidth * 3 / 4;
            const auto cardHeight = pictureHeight + textHeight;
            int y = 0;
            const auto section = [&](const juce::String& title, const std::vector<StartCard>& cards) {
                std::vector<const StartCard*> shown;
                for (const auto& card : cards) {
                    if (query.isEmpty() || card.name.containsIgnoreCase(query) || card.detail.containsIgnoreCase(query)) { shown.push_back(&card); }
                }
                // Two rows of recent projects keep the examples in view; a
                // search looks through them all.
                if (&cards == &recents && query.isEmpty() && shown.size() > maxRecents) { shown.resize(maxRecents); }
                if (shown.empty() && (query.isNotEmpty() || &cards != &recents)) {
                    return;
                }
                headings.push_back({title, juce::Rectangle<int>(ringPad, y, width, headingHeight)});
                y += headingHeight;
                if (shown.empty()) {
                    emptyRecents = juce::Rectangle<int>(ringPad, y, width, 84);
                    y += 84 + sectionGap;
                    return;
                }
                for (std::size_t index = 0; index < shown.size(); ++index) {
                    const auto column = static_cast<int>(index) % columns, row = static_cast<int>(index) / columns;
                    placed.push_back({shown[index], juce::Rectangle<int>(ringPad + column * (cardWidth + gutter), y + row * (cardHeight + rowGap), cardWidth, cardHeight), pictureHeight});
                }
                const auto rowCount = (static_cast<int>(shown.size()) + columns - 1) / columns;
                y += rowCount * cardHeight + (rowCount - 1) * rowGap + sectionGap;
            };
            section("Recent", recents);
            section("Examples", examples);
            pointerRing.snap(hovered >= 0 && hovered < static_cast<int>(placed.size()) ? std::optional(ringOf(hovered)) : std::nullopt);
            chosenRing.snap(selected >= 0 && selected < static_cast<int>(placed.size()) ? std::optional(ringOf(selected)) : std::nullopt);
            setSize(fullWidth, std::max(y, 120));
            repaint();
        }
        void moveSelection(int across, int down) {
            if (placed.empty()) {
                return;
            }
            if (selected < 0) {
                selected = 0;
            } else if (across != 0) {
                selected = juce::jlimit(0, static_cast<int>(placed.size()) - 1, selected + across);
            } else if (down != 0) {
                // The card above or below: the nearest in the next row.
                const auto from = placed[static_cast<std::size_t>(selected)].bounds;
                int best = -1;
                for (int index = 0; index < static_cast<int>(placed.size()); ++index) {
                    const auto& bounds = placed[static_cast<std::size_t>(index)].bounds;
                    const auto beyond = down > 0 ? bounds.getY() > from.getY() : bounds.getY() < from.getY();
                    if (!beyond) {
                        continue;
                    }
                    const auto rowDistance = std::abs(bounds.getY() - from.getY()), columnDistance = std::abs(bounds.getX() - from.getX());
                    if (best < 0) {
                        best = index;
                        continue;
                    }
                    const auto& current = placed[static_cast<std::size_t>(best)].bounds;
                    const auto currentRow = std::abs(current.getY() - from.getY()), currentColumn = std::abs(current.getX() - from.getX());
                    if (rowDistance < currentRow || (rowDistance == currentRow && columnDistance < currentColumn)) { best = index; }
                }
                if (best >= 0) { selected = best; }
            }
            // A key moves the choice at once; only the pointer's ring glides.
            chosenRing.snap(ringOf(selected));
            const auto bounds = placed[static_cast<std::size_t>(selected)].bounds;
            if (auto* viewport = findParentComponentOfClass<juce::Viewport>()) {
                const auto view = viewport->getViewArea();
                if (bounds.getY() - headingHeight < view.getY()) {
                    viewport->setViewPosition(0, std::max(0, bounds.getY() - headingHeight));
                } else if (bounds.getBottom() > view.getBottom()) {
                    viewport->setViewPosition(0, bounds.getBottom() - view.getHeight() + 4);
                }
            }
            repaint();
        }
        void openSelectedOrFirst() {
            if (placed.empty()) {
                return;
            }
            owner.choose(*placed[static_cast<std::size_t>(std::max(0, selected))].card);
        }

        void mouseMove(const juce::MouseEvent& event) override { setHovered(cardAt(event.getPosition())); }
        void mouseExit(const juce::MouseEvent&) override {
            hovered = -1;
            pointerRing.aim(std::nullopt);
        }
        void mouseDown(const juce::MouseEvent& event) override {
            const auto index = cardAt(event.getPosition());
            pressed = index;
            if (index < 0 || !event.mods.isPopupMenu()) {
                return;
            }
            const auto& card = *placed[static_cast<std::size_t>(index)].card;
            juce::PopupMenu menu;
            menu.addItem(1, card.open ? "Continue" : "Open");
            if (!card.isExample() && !card.open) {
#if JUCE_MAC
                menu.addItem(2, "Show in Finder");
#elif JUCE_WINDOWS
                menu.addItem(2, "Show in Explorer");
#else
                menu.addItem(2, "Show in folder");
#endif
                menu.addSeparator();
                menu.addItem(3, "Remove from recent projects");
            }
            const juce::Component::SafePointer<Grid> safe(this);
            const auto chosenCard = card;
            menu.setLookAndFeel(&getLookAndFeel());
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea({event.getScreenX(), event.getScreenY(), 1, 1}), [safe, chosenCard](int choice) {
                if (safe == nullptr) {
                    return;
                }
                if (choice == 1) { safe->owner.choose(chosenCard); }
                if (choice == 2 && safe->owner.actions.revealRecent != nullptr) { safe->owner.actions.revealRecent(chosenCard.file); }
                if (choice == 3) { safe->forget(chosenCard.file); }
            });
        }
        void mouseUp(const juce::MouseEvent& event) override {
            const auto index = cardAt(event.getPosition());
            if (index >= 0 && index == pressed && !event.mods.isPopupMenu() && event.getDistanceFromDragStart() < 6) {
                selected = index;
                owner.choose(*placed[static_cast<std::size_t>(index)].card);
            }
            pressed = -1;
        }

        void paint(juce::Graphics& g) override {
            appear();
            const auto now = juce::Time::getMillisecondCounterHiRes();
            for (const auto& heading : headings) {
                g.setFont(style::heading());
                g.setColour(osci::Colours::textMuted());
                g.drawText(heading.first, heading.second.withTrimmedBottom(10), juce::Justification::bottomLeft, false);
            }
            if (!emptyRecents.isEmpty()) {
                const auto box = emptyRecents.toFloat().reduced(.5f);
                juce::Path outline;
                outline.addRoundedRectangle(box, style::radiusPanel);
                juce::Path dashed;
                const float dashes[] {4.0f, 4.0f};
                juce::PathStrokeType(1.0f).createDashedStroke(dashed, outline, dashes, 2);
                g.setColour(juce::Colours::white.withAlpha(.12f));
                g.fillPath(dashed);
                g.setFont(style::body());
                g.setColour(osci::Colours::text().withAlpha(.8f));
                g.drawText("Projects you open and save will appear here", box.withTrimmedBottom(18), juce::Justification::centred, false);
                g.setFont(style::caption());
                g.setColour(osci::Colours::textMuted());
                g.drawText("each with a picture of how it looks. Start from an example below.", box.withTrimmedTop(22), juce::Justification::centred, false);
            }
            if (placed.empty() && query.isNotEmpty()) {
                g.setFont(style::body());
                g.setColour(osci::Colours::textMuted());
                g.drawText("No project matches \"" + query + "\".", getLocalBounds().removeFromTop(80), juce::Justification::centred, true);
            }
            // The pointer's ring, then the chosen card's: each one thing that
            // glides from card to card, behind the cards.
            if (pointerRing.alpha() > 0.0f) { style::paintLens(g, pointerRing.bounds(), pointerRing.alpha(), ringRadius); }
            if (chosenRing.alpha() > 0.0f) {
                g.setColour(style::accentFill().withMultipliedAlpha(chosenRing.alpha()));
                g.fillRoundedRectangle(chosenRing.bounds(), ringRadius);
                g.setColour(style::accent().withMultipliedAlpha(.8f * chosenRing.alpha()));
                g.drawRoundedRectangle(chosenRing.bounds().reduced(.5f), ringRadius, 1.0f);
            }
            for (std::size_t index = 0; index < placed.size(); ++index) {
                // Cards rise into place one after another as the screen opens.
                const auto delay = static_cast<double>(std::min<std::size_t>(index, 9)) * 32.0;
                const auto raw = appearedAt == 0 ? 0.0 : juce::jlimit(0.0, 1.0, (now - appearedAt - delay) / 300.0);
                const auto appear = static_cast<float>(1.0 - std::pow(1.0 - raw, 3.0));
                if (appear <= 0) {
                    continue;
                }
                paintCard(g, placed[index], coverage(static_cast<int>(index)), appear);
            }
        }

    private:
        static constexpr std::size_t maxRecents = 6;
        static constexpr int columns = 3, gutter = 18, rowGap = 18, textHeight = 58, headingHeight = 30, sectionGap = 18;
        static constexpr float ringRadius = style::radiusPanel + 3.0f;
        struct Placed {
            const StartCard* card;
            juce::Rectangle<int> bounds;
            int pictureHeight;
        };

        int cardAt(juce::Point<int> point) const {
            for (std::size_t index = 0; index < placed.size(); ++index) {
                if (placed[index].bounds.contains(point)) { return static_cast<int>(index); }
            }
            return -1;
        }
        // A card and the margin its ring takes; its text ends at its foot.
        juce::Rectangle<float> ringOf(int index) const {
            return placed[static_cast<std::size_t>(index)].bounds.toFloat().expanded(static_cast<float>(ringPad)).withTrimmedBottom(2.0f);
        }
        // How much of a card the pointer's ring covers now, 0 to 1, so the
        // card brightens with the ring rather than with the pointer.
        float coverage(int index) const {
            if (pointerRing.alpha() <= 0.0f) { return 0.0f; }
            const auto ring = ringOf(index);
            const auto overlap = ring.getIntersection(pointerRing.bounds());
            return pointerRing.alpha() * (overlap.getWidth() * overlap.getHeight()) / (ring.getWidth() * ring.getHeight());
        }
        // Between cards the ring waits over the gap, and glides on to the
        // next one; leaving the grid, it fades where it is.
        void setHovered(int index) {
            if (index == hovered) {
                return;
            }
            hovered = index;
            if (index >= 0) {
                pointerRing.aim(ringOf(index));
            } else {
                pointerRing.leave(getLocalBounds());
            }
            setMouseCursor(index >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        }
        void forget(const juce::File& file) {
            if (owner.actions.forgetRecent != nullptr) { owner.actions.forgetRecent(file); }
            recents.erase(std::remove_if(recents.begin(), recents.end(), [&file](const StartCard& card) { return card.file == file; }), recents.end());
            selected = -1;
            hovered = -1;
            layOut(getWidth());
        }

        // A scope's graticule with a faint figure of the project's own (its
        // name chooses the ratio and phase): a project not yet pictured.
        static void paintPlaceholder(juce::Graphics& g, juce::Rectangle<float> area, const juce::String& name) {
            g.setColour(juce::Colours::white.withAlpha(.03f));
            for (int line = 1; line < 8; ++line) {
                const auto x = area.getX() + area.getWidth() * static_cast<float>(line) / 8;
                g.fillRect(x, area.getY(), 1.0f, area.getHeight());
            }
            for (int line = 1; line < 6; ++line) {
                const auto y = area.getY() + area.getHeight() * static_cast<float>(line) / 6;
                g.fillRect(area.getX(), y, area.getWidth(), 1.0f);
            }
            static constexpr std::array<std::pair<float, float>, 8> ratios {{{1, 2}, {2, 3}, {3, 4}, {3, 5}, {4, 5}, {1, 3}, {5, 6}, {2, 5}}};
            const auto hash = static_cast<std::uint32_t>(name.hashCode());
            const auto [a, b] = ratios[hash % ratios.size()];
            const auto phase = static_cast<float>((hash >> 8) % 628) / 100.0f;
            juce::Path trace;
            const auto box = area.withSizeKeepingCentre(area.getHeight() * .56f, area.getHeight() * .56f);
            constexpr int steps = 360;
            for (int step = 0; step <= steps; ++step) {
                const auto t = juce::MathConstants<float>::twoPi * static_cast<float>(step) / steps;
                const auto x = box.getCentreX() + box.getWidth() * .5f * std::sin(a * t + phase), y = box.getCentreY() + box.getHeight() * .5f * std::sin(b * t);
                if (step == 0) { trace.startNewSubPath(x, y); } else { trace.lineTo(x, y); }
            }
            g.setColour(style::key().withAlpha(.05f));
            g.strokePath(trace, juce::PathStrokeType(5.0f));
            g.setColour(style::key().withAlpha(.2f));
            g.strokePath(trace, juce::PathStrokeType(1.1f));
        }
        void paintCard(juce::Graphics& g, const Placed& place, float lit, float appear) {
            const auto& card = *place.card;
            constexpr float corner = style::radiusPanel;
            auto area = place.bounds.toFloat().translated(0, (1.0f - appear) * 12.0f);
            const auto picture = area.removeFromTop(static_cast<float>(place.pictureHeight));
            if (appear < 1.0f) { g.beginTransparencyLayer(appear); }
            {
                juce::Graphics::ScopedSaveState saved(g);
                juce::Path clip;
                clip.addRoundedRectangle(picture, corner);
                g.reduceClipRegion(clip);
                g.setColour(juce::Colour(0xff030504));
                g.fillRect(picture);
                if (card.picture.isValid()) {
                    // Brighter as the ring reaches it.
                    g.setOpacity(.84f + .16f * lit);
                    g.drawImage(scaledPicture(card, picture, g.getInternalContext().getPhysicalPixelScaleFactor()), picture);
                    g.setOpacity(1.0f);
                } else {
                    paintPlaceholder(g, picture, card.name);
                }
                // A faint sheen along the top edge, as on glass.
                g.setGradientFill(juce::ColourGradient(juce::Colours::white.withAlpha(.05f), picture.getX(), picture.getY(), juce::Colours::transparentWhite, picture.getX(), picture.getY() + picture.getHeight() * .45f, false));
                g.fillRect(picture);
                if (card.open) {
                    const auto badge = juce::Rectangle<float>(picture.getX() + 8, picture.getY() + 8, juce::TextLayout::getStringWidth(style::caption(), "Open now") + 26, 20);
                    g.setColour(juce::Colours::black.withAlpha(.6f));
                    g.fillRoundedRectangle(badge, 10.0f);
                    g.setColour(style::accent());
                    g.fillEllipse(badge.getX() + 7, badge.getCentreY() - 2.5f, 5, 5);
                    g.setFont(style::caption());
                    g.setColour(osci::Colours::text());
                    g.drawText("Open now", badge.withTrimmedLeft(16), juce::Justification::centredLeft, false);
                }
            }
            g.setColour(juce::Colours::white.withAlpha(.09f + .1f * lit));
            g.drawRoundedRectangle(picture.reduced(.5f), corner, 1.0f);
            auto text = area.withTrimmedTop(10).withTrimmedLeft(2);
            auto nameLine = text.removeFromTop(17);
            if (card.when.isNotEmpty()) {
                g.setFont(style::caption());
                g.setColour(osci::Colours::textMuted().withAlpha(.75f));
                const auto whenWidth = juce::TextLayout::getStringWidth(style::caption(), card.when) + 2;
                g.drawText(card.when, nameLine.removeFromRight(whenWidth), juce::Justification::centredRight, false);
                nameLine.removeFromRight(8);
            }
            g.setFont(style::body());
            g.setColour(osci::Colours::text().withAlpha(.9f + .1f * lit));
            g.drawText(card.name, nameLine, juce::Justification::centredLeft, true);
            g.setFont(style::caption());
            g.setColour(osci::Colours::textMuted());
            g.drawFittedText(card.detail, text.removeFromTop(30).toNearestInt(), juce::Justification::topLeft, 2, 1.0f);
            if (appear < 1.0f) { g.endTransparencyLayer(); }
        }

        StartScreen& owner;
        juce::String query;
        std::vector<Placed> placed;
        std::vector<std::pair<juce::String, juce::Rectangle<int>>> headings;
        juce::Rectangle<int> emptyRecents;
        int hovered = -1, pressed = -1, selected = -1;
        double appearedAt = 0;
        osci::Glide pointerRing {*this}, chosenRing {*this};
        juce::Rectangle<int> pointerPainted, chosenPainted;
        // Each card's picture, cut to fill its card and scaled to its pixels
        // once, not resampled from the whole picture on every frame.
        struct Scaled { juce::Image source, image; };
        std::map<const StartCard*, Scaled> scaledPictures;
        const juce::Image& scaledPicture(const StartCard& card, juce::Rectangle<float> area, float scale) {
            const auto width = std::max(1, juce::roundToInt(area.getWidth() * scale)), height = std::max(1, juce::roundToInt(area.getHeight() * scale));
            auto& cached = scaledPictures[&card];
            if (cached.source == card.picture && cached.image.getWidth() == width && cached.image.getHeight() == height) { return cached.image; }
            // The middle of the picture, as filling the card shows it.
            const auto source = card.picture.getBounds().toFloat();
            const auto fit = std::max(area.getWidth() / source.getWidth(), area.getHeight() / source.getHeight());
            const auto shown = juce::Rectangle<float>(area.getWidth() / fit, area.getHeight() / fit).withCentre(source.getCentre()).toNearestInt().getIntersection(card.picture.getBounds());
            auto image = card.picture.getClippedImage(shown);
            // Halved first, so the last step loses nothing.
            while (image.getWidth() / 2 >= width && image.getHeight() / 2 >= height) { image = image.rescaled(image.getWidth() / 2, image.getHeight() / 2, juce::Graphics::highResamplingQuality); }
            cached = {card.picture, image.rescaled(width, height, juce::Graphics::highResamplingQuality)};
            return cached.image;
        }
        // A frame of a ring repaints where it was and is, and all of each card
        // it touches, as a card lights as far as the ring covers it.
        void ringFrame(const osci::Glide& ring, juce::Rectangle<int>& painted) {
            const auto now = ring.alpha() > 0.0f ? ring.bounds().expanded(2.0f).getSmallestIntegerContainer() : juce::Rectangle<int>();
            auto area = painted.isEmpty() ? now : now.isEmpty() ? painted : painted.getUnion(now);
            painted = now;
            if (area.isEmpty()) { return; }
            const auto swept = area;
            for (int index = 0; index < static_cast<int>(placed.size()); ++index) {
                const auto card = ringOf(index).getSmallestIntegerContainer();
                if (card.intersects(swept)) { area = area.getUnion(card); }
            }
            repaint(area);
        }
        // The cards rise in once; runs only while they do.
        void timerCallback() override {
            repaint();
            if (juce::Time::getMillisecondCounterHiRes() > appearedAt + 300.0 + 9 * 32.0 + 50.0) { stopTimer(); }
        }
    };

    Actions actions;
    juce::String versionText;
    // Before the rows, which tell it where the pointer is until they go.
    osci::Glide railLens {*this};
    juce::OwnedArray<RailRow> rows;
    Switch startup {"Show at startup"};
    juce::Label startupLabel;
    juce::TextEditor search;
    osci::ScrollFadeViewport viewport;
    Logo logo;
    Grid grid;
    osci::OverlayComponent* host = nullptr;
    bool finishing = false;
};
}
