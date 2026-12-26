#include <JuceHeader.h>
#include "../Source/motion/live/LiveTextureController.h"

namespace {
using namespace motion::camera;

// Cameras with no camera: what's plugged in, what the system says, and
// pictures sent when a test asks.
class MadeUpCameras final : public System {
public:
    struct Open {
        juce::String id;
        Receive receive;
        std::atomic<State>* state;
    };
    std::vector<Device> plugged {{"Front", "front"}, {"Side", "side"}};
    std::map<juce::String, std::unique_ptr<std::atomic<State>>> states;
    std::vector<Open> opened;
    int openedEver = 0;
    // What one that was unplugged is as it's opened again: a real one takes a while.
    State again = State::running;

    std::vector<Device> devices() override { return plugged; }
    std::unique_ptr<Stream> open(const juce::String& id, Receive receive) override {
        class Held final : public Stream {
        public:
            Held(MadeUpCameras& cameras, juce::String device) : owner(cameras), id(std::move(device)) {}
            ~Held() override { std::erase_if(owner.opened, [this](const auto& open) { return open.id == id; }); }
            State state() const override { return owner.of(id).load(); }
        private:
            MadeUpCameras& owner;
            const juce::String id;
        };
        ++openedEver;
        const auto there = std::any_of(plugged.begin(), plugged.end(), [&](const auto& device) { return device.id == id; });
        if (!there) { of(id).store(State::unplugged); } else if (of(id).load() == State::unplugged) { of(id).store(again); }
        opened.push_back({id, std::move(receive), &of(id)});
        return std::make_unique<Held>(*this, id);
    }
    std::atomic<State>& of(const juce::String& id) {
        auto& state = states[id];
        if (state == nullptr) { state = std::make_unique<std::atomic<State>>(State::running); }
        return *state;
    }
    bool isOpen(const juce::String& id) const { return std::any_of(opened.begin(), opened.end(), [&](const auto& open) { return open.id == id; }); }
    // A light wall with a dark bar down it, at `across` of the way.
    void send(const juce::String& id, double across) {
        constexpr int width = 320, height = 240;
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width * height * 4), 200);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                if (std::abs(x - across * width) < 6) { std::fill_n(pixels.data() + (y * width + x) * 4, 3, std::uint8_t {20}); }
            }
        }
        for (const auto& open : opened) { if (open.id == id) { open.receive({pixels.data(), width, height, static_cast<std::size_t>(width) * 4}); } }
    }
};
}

// The app's own cameras aren't built into the tests.
motion::camera::System& motion::camera::System::native() {
    static MadeUpCameras none;
    return none;
}

// A webcam as a live source: on only when asked, shared between sources, and
// what happens as cameras come and go. No camera is used.
class MotionWebcamTest : public juce::UnitTest {
public:
    MotionWebcamTest() : juce::UnitTest("Motion webcam", "Motion") {}

    void runTest() override {
        auto made = std::make_unique<MadeUpCameras>();
        auto& cameras = *made;
        System::replacement() = std::move(made);
        const juce::ScopeGuard restore {[] { System::replacement() = nullptr; }};

        beginTest("A webcam's picture fills the square and is mirrored, its blue where it belongs");
        {
            // 6 by 2: blue at the far left, then green, red, white, and cut sides.
            std::vector<std::uint8_t> pixels(6 * 2 * 4, 255);
            const auto paint = [&](int x, std::array<std::uint8_t, 3> bgr) { for (int y = 0; y < 2; ++y) { std::copy(bgr.begin(), bgr.end(), pixels.begin() + (y * 6 + x) * 4); } };
            paint(0, {1, 1, 1}); paint(1, {1, 1, 1}); paint(2, {255, 0, 0}); paint(3, {0, 0, 255}); paint(4, {1, 1, 1}); paint(5, {1, 1, 1});
            std::vector<std::uint8_t> square;
            motion::texture::fit({pixels.data(), 6, 2, 24, false, true}, true, 2, square);
            const std::vector<std::uint8_t> expected {255, 0, 0, 255, 0, 0, 255, 255, 255, 0, 0, 255, 0, 0, 255, 255};
            expect(square == expected, "red on the left, blue on the right, as in a mirror, in red, green, blue order");
        }

        juce::UndoManager undo;
        motion::Document document(undo);
        std::vector<motion::LiveSourceFrames::Entry> published;
        motion::LiveTextureController controller(document, [&](auto entries) { published = std::move(entries); });
        const auto add = [&](const char* name, const char* id) {
            motion::RasterSettings settings;
            settings.mode = motion::RasterSettings::Mode::sketch;
            motion::Id asset = 0;
            expect(document.addTextureSource(motion::texture::encode({name, {}, id}), "Webcam", settings, asset).wasOk());
            place(document, asset);
            return asset;
        };

        beginTest("It draws once it's turned on, in its trace, and nothing once it's off");
        const auto first = add("Front", "front");
        {
            controller.poll();
            expect(cameras.openedEver == 0, "adding the source alone opens nothing");
            const auto off = controller.webcam(first);
            expect(off.has_value() && !off->on && off->connected && off->name == "Front");
            controller.turn(first, true);
            expect(cameras.isOpen("front"));
            expect(controller.webcam(first)->on && controller.webcam(first)->state == State::running);
            expect(controller.webcamsOn() == std::vector<motion::Id> {first});
            expect(waitForPicture(controller, cameras, "front", first, .4), "its picture is traced");
            const auto source = controller.frame(first);
            // The bar 0.4 of the way across a 4:3 picture, mirrored: right of the middle.
            double sum = 0, count = 0;
            for (int index = 0; index < 4096; ++index) {
                const auto point = source->sampleFrame(0, index / 4096.0);
                if (point.r > 0) { sum += point.x; ++count; }
            }
            expect(count > 100);
            expectWithinAbsoluteError(sum / count, .1 * 4 / 3 * 2, .03);
            controller.turn(first, false);
            expect(!cameras.isOpen("front") && !controller.webcam(first)->on);
            expect(document.project().tracks[0].clips[0].properties.at("colour.saturation").base == 0, "drawn in the picture's own colours");
            expect(controller.frame(first) == nullptr, "off, so nothing: never a picture that only looks live");
        }

        beginTest("Two sources of one camera open it once, and it closes with the last");
        {
            const auto second = add("Front", "front");
            const auto before = cameras.openedEver;
            controller.turn(first, true);
            controller.turn(second, true);
            expectEquals(cameras.openedEver, before + 1);
            controller.turn(first, false);
            expect(cameras.isOpen("front"));
            controller.turn(second, false);
            expect(!cameras.isOpen("front"));
        }

        beginTest("Unplugged it says so, and carries on when it's back; another app's, it waits its turn");
        {
            controller.turn(first, true);
            cameras.of("front").store(State::unplugged);
            cameras.plugged.erase(cameras.plugged.begin());
            juce::Thread::sleep(1100);
            controller.poll();
            const auto gone = controller.webcam(first);
            expect(gone->on && gone->state == State::unplugged && !gone->connected);
            expect(controller.webcamsOn().empty(), "nothing is seeing anyone");
            cameras.plugged.insert(cameras.plugged.begin(), {"Front", "front"});
            cameras.again = State::starting;
            const auto before = cameras.openedEver;
            for (int look = 0; look < 3; ++look) {
                juce::Thread::sleep(600);
                controller.poll();
            }
            expect(cameras.openedEver == before + 1, "left to open, however long it takes");
            expect(controller.webcam(first)->state == State::unplugged, "still why there's no picture");
            cameras.of("front").store(State::running);
            cameras.again = State::running;
            controller.poll();
            expect(controller.webcam(first)->state == State::running, "plugged back in");
        }

        beginTest("Another camera chosen carries on if it was on; undo takes it back");
        {
            expect(document.setTextureSender(first, motion::texture::encode({"Side", {}, "side"})).wasOk());
            controller.poll();
            expect(cameras.isOpen("side") && !cameras.isOpen("front"));
            expect(controller.webcam(first)->name == "Side" && controller.webcam(first)->on);
            undo.undo();
            controller.poll();
            expect(cameras.isOpen("front") && !cameras.isOpen("side"));
            expect(document.setTextureSender(first, motion::texture::encode({"Composition", "Resolume Arena", {}})).failed(), "a webcam doesn't become a shared picture");
        }

        beginTest("Nothing drawing it turns it off, and a project never opens with one on");
        {
            const auto saved = document.save();
std::vector<motion::Id> clips;
            for (const auto& track : document.project().tracks) { for (const auto& clip : track.clips) { clips.push_back(clip.id); } }
            expect(document.removeClips(clips).wasOk());
            controller.poll();
            expect(!cameras.isOpen("front") && !controller.webcam(first)->on);
            undo.undo();
            controller.poll();
            expect(!cameras.isOpen("front"), "bringing the clip back doesn't turn it on");
            controller.turn(first, true);
            expect(cameras.isOpen("front"));
            expect(document.load(saved).wasOk());
            controller.poll();
            expect(cameras.opened.empty(), "another project, or this one opened again, starts with its cameras off");
            const auto& assets = document.mainProject().assets;
            expect(!assets.empty());
            for (const auto& asset : assets) {
                expect(motion::texture::isWebcam(asset->extension) && asset->rasterSettings.mode == motion::RasterSettings::Mode::sketch);
                expect(!controller.webcam(asset->id)->on);
            }
        }
    }

private:
    static void place(motion::Document& document, motion::Id asset) {
        document.edit("Add clip", [&](motion::Project& project) {
            const auto found = motion::findAsset(project.assets, asset);
            motion::Track track;
            track.id = document.newId();
            track.clips.push_back(motion::Document::makeClip(document.newId(), *found, 0));
            project.tracks.push_back(track);
        });
    }
    static bool waitForPicture(motion::LiveTextureController& controller, MadeUpCameras& cameras, const juce::String& id, motion::Id asset, double across) {
        for (int tries = 0; tries < 100; ++tries) {
            cameras.send(id, across);
            juce::Thread::sleep(20);
            controller.poll();
            if (controller.frame(asset) != nullptr) { return true; }
        }
        return false;
    }
};

static MotionWebcamTest motionWebcamTest;
