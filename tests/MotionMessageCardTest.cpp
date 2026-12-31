#include <JuceHeader.h>
#include "../Source/motion/ui/MessageCard.h"

// What the person needs to see waits its turn on the card under the timeline,
// and goes once it is no longer so.
class MotionMessageCardTest final : public juce::UnitTest {
public:
    MotionMessageCardTest() : juce::UnitTest("Motion message card", "Motion") {}

    using Message = motion::ui::Message;
    using Queue = motion::ui::MessageQueue;

    static juce::Component* named(juce::Component& root, const juce::String& name) {
        for (auto* child : root.getChildren()) {
            if (child->getName() == name && child->isVisible()) { return child; }
            auto* found = child->isVisible() ? named(*child, name) : nullptr;
            if (found != nullptr) { return found; }
        }
        return nullptr;
    }
    static juce::String saidOn(juce::Component& card) {
        auto* words = named(card, "Message");
        return words != nullptr ? words->getTitle() : juce::String();
    }
    static void press(juce::Component& card, const juce::String& name) { dynamic_cast<juce::Button*>(named(card, name))->onClick(); }

    void runTest() override {
        juce::MessageManager::getInstance();
        const auto first = [](const Queue& queue) { return queue.first() != nullptr ? queue.first()->message.text : juce::String(); };

        beginTest("Problems come before offers, the newest of each first");
        {
            Queue queue;
            const auto close = [&] { queue.remove(queue.first()->id); };
            queue.add(Message::offer("Offer 1"));
            queue.add(Message::offer("Offer 2"));
            expectEquals(first(queue), juce::String("Offer 2"));
            queue.add(Message::failed("Failed"));
            queue.add(Message::needsYou("Needs you"));
            queue.add(Message::offer("Offer 3"));
            expectEquals(first(queue), juce::String("Needs you"));
            expectEquals(queue.others(), 4);
            close();
            expectEquals(first(queue), juce::String("Failed"));
            close();
            expectEquals(first(queue), juce::String("Offer 3"));
            close();
            expectEquals(first(queue), juce::String("Offer 2"));
            close();
            expectEquals(queue.others(), 0);
            close();
            expect(queue.first() == nullptr && queue.others() == 0);
        }

        beginTest("Said again it is one message, and one about the same thing takes its place");
        {
            Queue queue;
            const auto once = queue.add(Message::failed("Disk full"));
            queue.add(Message::failed("No such file"));
            expect(queue.add(Message::failed("Disk full")) == once, "the same one, and now the newest");
            expectEquals(first(queue), juce::String("Disk full"));
            expectEquals(queue.others(), 1);
            queue.add(Message::needsYou("lights.blend isn't where it was.").about("scene 4"));
            queue.add(Message::offer("lights.blend has changed on disk.").about("scene 4"));
            expectEquals(queue.others(), 2, "found again, it isn't missing");
            queue.settle("scene 4");
            expectEquals(queue.others(), 1);
        }

        beginTest("A hint is for now: anything else takes its place, and it never counts");
        {
            Queue queue;
            queue.add(Message::hint("Select clips."));
            queue.add(Message::hint("Select keys."));
            expectEquals(first(queue), juce::String("Select keys."));
            expectEquals(queue.others(), 0);
            queue.add(Message::offer("Offer"));
            expectEquals(first(queue), juce::String("Offer"));
            expectEquals(queue.others(), 0);
            motion::ui::MessageCard card;
            card.setBounds(0, 0, 900, 44);
            expect(card.freeForHint());
            card.say(Message::hint("Select clips."));
            expect(card.freeForHint(), "one hint takes another's place");
            card.say(Message::offer("Offer"));
            expect(!card.freeForHint(), "but never an offer's");
        }

        beginTest("What is no longer so goes, and its button does nothing");
        {
            Queue queue;
            auto there = true;
            auto done = 0;
            const auto id = queue.add(Message::offer("Song is at 128 BPM.").whilst([&] { return there; }).with("Use 128 BPM", [&] { ++done; }));
            queue.check();
            expect(queue.first() != nullptr);
            there = false;
            const auto act = queue.take(id);
            expect(act == nullptr && queue.first() == nullptr, "gone before it was pressed");
            there = true;
            queue.check();
            expect(queue.first() == nullptr, "and it doesn't come back");
            motion::ui::MessageCard card;
            card.setBounds(0, 0, 900, 44);
            card.say(Message::offer("Song is at 128 BPM.").whilst([&] { return there; }).with("Use 128 BPM", [&] { ++done; }));
            there = false;
            press(card, "Message action");
            expectEquals(done, 0);
            expectEquals(saidOn(card), juce::String());
            there = true;
            card.say(Message::offer("Song is at 128 BPM.").whilst([&] { return there; }).with("Use 128 BPM", [&] { ++done; }));
            press(card, "Message action");
            expectEquals(done, 1);
            expectEquals(saidOn(card), juce::String(), "used, it goes");
        }

        beginTest("One about another composition waits for it");
        {
            Queue queue;
            auto asked = 0;
            queue.add(Message::offer("Offer").within(7).whilst([&] { ++asked; return true; }));
            queue.add(Message::needsYou("Anywhere"));
            queue.check();
            expectEquals(asked, 0, "what it is about can't be looked at from here");
            expectEquals(queue.others(), 0);
            queue.setScope(7);
            queue.check();
            expectEquals(asked, 1);
            expectEquals(queue.others(), 1);
        }

        beginTest("The card takes its room, says what is first and how many more, and closing it shows the next");
        {
            motion::ui::MessageCard card;
            card.setBounds(0, 0, 900, 44);
            auto laid = 0;
            card.onRoom = [&] { ++laid; };
            expectEquals(card.room(), 0);
            card.say(Message::offer("Recorded Live sound").named("Live sound").with("Use in its clips", [] {}));
            expectEquals(card.room(), motion::ui::MessageCard::height);
            expectEquals(laid, 1);
            auto* plain = named(card, "Message card");
            const auto alone = plain->getWidth();
            card.say(Message::failed("street lamp.obj has no lines or faces to draw.").named("street lamp.obj"));
            expectEquals(saidOn(card), juce::String("street lamp.obj has no lines or faces to draw."));
            expect(named(card, "Message action") == nullptr, "nothing to do about it");
            expect(card.problem() != nullptr);
            press(card, "Close message");
            expectEquals(saidOn(card), juce::String("Recorded Live sound"));
            expectEquals(plain->getWidth(), alone, "no more to count");
            card.say(Message::offer("Song is at 128 BPM."));
            expect(plain->getWidth() != alone);
            press(card, "Close message");
            press(card, "Close message");
            expectEquals(card.room(), 0);
            expectEquals(laid, 2);
            expect(named(card, "Message card") == nullptr);
        }

        beginTest("In full screen nothing new comes until it is over, and a problem can be answered from there");
        {
            motion::ui::MessageCard card;
            card.setBounds(0, 0, 900, 44);
            card.setAway(true);
            auto found = false;
            card.say(Message::offer("Offer").with("Take it", [] {}));
            card.say(Message::needsYou("lights.blend isn't where it was.").with("Find it...", [&] { found = true; }));
            expectEquals(card.room(), 0);
            expectEquals(card.problem()->message.action, juce::String("Find it..."));
            card.use(card.problem()->id);
            expect(found && card.problem() == nullptr);
            expectEquals(card.room(), 0);
            card.setAway(false);
            expectEquals(saidOn(card), juce::String("Offer"));
        }

        beginTest("A long name gives way in its middle, and the button and the way to close it stay");
        {
            motion::ui::MessageCard card;
            card.setBounds(0, 0, 1094, 44);
            const juce::String name = "Night drive through the city, the long version with the second verse, final mix 3 (2).wav";
            card.say(Message::offer(name + " is at 128 BPM.").named(name).with("Use 128 BPM", [] {}));
            auto* words = named(card, "Message");
            expectEquals(words->getTitle(), name + " is at 128 BPM.", "read out whole");
            expect(dynamic_cast<juce::SettableTooltipClient*>(words)->getTooltip() == words->getTitle());
            expect(words->getWidth() > 320 && words->getWidth() < 450);
            card.setBounds(0, 0, 300, 44);
            auto* plain = named(card, "Message card");
            expect(plain->getWidth() <= 300, "no wider than the timeline");
            expect(plain->getLocalBounds().contains(named(card, "Close message")->getBounds()));
        }
    }
};

static MotionMessageCardTest motionMessageCardTest;
