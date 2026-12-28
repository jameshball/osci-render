#pragma once

#include "../live/SoundSource.h"
#include "MotionStyle.h"
#include <functional>

namespace motion::ui {
// A sound card's inputs, each with its number and how loud it is now, so that
// whoever plugged something in can see where: one is listened to with a click,
// several by dragging across them, and Shift or Cmd adds or takes away one.
class InputChannels final : public juce::Component, private juce::Timer {
public:
    InputChannels(int count, std::vector<int> channels) : chosen(std::move(channels)) {
        setName("Inputs to listen to");
        for (int channel = 0; channel < count; ++channel) {
            auto& cell = cells.emplace_back(std::make_unique<Cell>(*this, channel));
            // Pressed by a screen reader; a pointer's are taken here, to drag.
            cell->onClick = [this, channel] { choose({channel}); };
            addAndMakeVisible(*cell);
        }
        hint.setText(count == 2 ? "Click one, or drag across both." : "Click one, or drag across several.", juce::dontSendNotification);
        hint.setFont(style::caption());
        hint.setColour(juce::Label::textColourId, osci::Colours::textSubtle());
        hint.setBorderSize({});
        hint.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(hint);
        const auto rows = (count + across() - 1) / across();
        setSize(2 * inset + across() * cellWidth() + (across() - 1) * style::gap, 2 * inset + rows * (cellHeight + style::gap) - style::gap + hintGap + hintHeight);
        show();
        startTimerHz(30);
    }

    // How loud a channel has been since it was last asked.
    std::function<float(int)> level;
    std::function<void(const std::vector<int>&)> onChoose;
    // Those listened to now, which an undo can change while this is open.
    std::function<std::vector<int>()> listened;

    void resized() override {
        for (std::size_t index = 0; index < cells.size(); ++index) {
            const auto column = static_cast<int>(index) % across(), row = static_cast<int>(index) / across();
            cells[index]->setBounds(inset + column * (cellWidth() + style::gap), inset + row * (cellHeight + style::gap), cellWidth(), cellHeight);
        }
        hint.setBounds(getLocalBounds().reduced(inset).removeFromBottom(hintHeight));
    }
    void mouseMove(const juce::MouseEvent& event) override { setOver(at(event)); }
    void mouseExit(const juce::MouseEvent&) override { setOver(-1); }
    void mouseDown(const juce::MouseEvent& event) override {
        const auto cell = at(event);
        if (cell < 0) { return; }
        if (event.mods.isShiftDown() || event.mods.isCommandDown()) {
            auto next = chosen;
            const auto found = std::find(next.begin(), next.end(), cell);
            if (found == next.end()) { next.push_back(cell); } else if (next.size() > 1) { next.erase(found); }
            std::sort(next.begin(), next.end());
            choose(next);
            return;
        }
        dragging = true;
        from = cell;
        drag(cell);
    }
    void mouseDrag(const juce::MouseEvent& event) override {
        const auto cell = at(event);
        if (dragging && cell >= 0) { drag(cell); }
    }
    void mouseUp(const juce::MouseEvent&) override {
        if (std::exchange(dragging, false)) { choose(chosen); }
    }

private:
    class Cell final : public juce::Button {
    public:
        Cell(InputChannels& all, int index) : juce::Button("Input " + juce::String(index + 1)), channel(index), owner(all) {
            setTitle(getName());
            setWantsKeyboardFocus(false);
        }
        void paintButton(juce::Graphics& g, bool, bool) override {
            const auto area = getLocalBounds().toFloat();
            const auto on = getToggleState();
            g.setColour(on ? style::accent().withAlpha(.16f) : over ? osci::Colours::surfaceRaised() : style::fieldFill(*this));
            g.fillRoundedRectangle(area, style::radiusControl);
            if (on) {
                g.setColour(style::accent().withAlpha(.75f));
                g.drawRoundedRectangle(area.reduced(.5f), style::radiusControl, 1.0f);
            }
            g.setColour(on ? osci::Colours::text() : osci::Colours::textMuted());
            g.setFont(style::body());
            g.drawText(juce::String(channel + 1), getLocalBounds().withTrimmedBottom(14), juce::Justification::centred, false);
            const auto bar = area.reduced(4, 0).withTop(area.getBottom() - 10).withHeight(4);
            g.setColour(osci::Colours::textMuted().withAlpha(.2f));
            g.fillRoundedRectangle(bar, 2);
            if (loud > 0) {
                g.setColour(on ? style::accent() : osci::Colours::textMuted());
                g.fillRoundedRectangle(bar.withWidth(std::max(4.0f, bar.getWidth() * loud)), 2);
            }
        }
        void mouseMove(const juce::MouseEvent& event) override { owner.mouseMove(event.getEventRelativeTo(&owner)); }
        void mouseEnter(const juce::MouseEvent& event) override { mouseMove(event); }
        void mouseExit(const juce::MouseEvent& event) override { owner.mouseExit(event.getEventRelativeTo(&owner)); }
        void mouseDown(const juce::MouseEvent& event) override { owner.mouseDown(event.getEventRelativeTo(&owner)); }
        void mouseDrag(const juce::MouseEvent& event) override { owner.mouseDrag(event.getEventRelativeTo(&owner)); }
        void mouseUp(const juce::MouseEvent& event) override { owner.mouseUp(event.getEventRelativeTo(&owner)); }
        const int channel;
        float loud = 0;
        bool over = false;

    private:
        InputChannels& owner;
    };

    static constexpr int inset = 8, cellHeight = 40, hintGap = 8, hintHeight = 16;
    int across() const { return std::min(8, static_cast<int>(cells.size())); }
    int cellWidth() const { return cells.size() >= 6 ? 30 : cells.size() > 2 ? 44 : 94; }
    int at(const juce::MouseEvent& event) const {
        for (std::size_t index = 0; index < cells.size(); ++index) {
            if (cells[index]->getBounds().contains(event.getPosition())) { return static_cast<int>(index); }
        }
        return -1;
    }
    void setOver(int cell) {
        for (std::size_t index = 0; index < cells.size(); ++index) {
            const auto over = static_cast<int>(index) == cell;
            if (std::exchange(cells[index]->over, over) != over) { cells[index]->repaint(); }
        }
    }
    void drag(int to) {
        chosen.clear();
        for (int channel = std::min(from, to); channel <= std::max(from, to); ++channel) { chosen.push_back(channel); }
        show();
    }
    void choose(const std::vector<int>& channels) {
        chosen = channels;
        show();
        if (onChoose) { onChoose(chosen); }
    }
    void show() {
        for (auto& cell : cells) { cell->setToggleState(std::find(chosen.begin(), chosen.end(), cell->channel) != chosen.end(), juce::dontSendNotification); }
    }
    void timerCallback() override {
        const auto now = listened && !dragging ? listened() : chosen;
        if (now != chosen) {
            chosen = now;
            show();
        }
        for (auto& cell : cells) {
            const auto next = style::levelShown(level ? level(cell->channel) : 0.0f, cell->loud);
            if (std::abs(next - cell->loud) < .002f) { continue; }
            cell->loud = next;
            cell->repaint();
        }
    }

    std::vector<std::unique_ptr<Cell>> cells;
    std::vector<int> chosen;
    juce::Label hint;
    int from = 0;
    bool dragging = false;
};
}
