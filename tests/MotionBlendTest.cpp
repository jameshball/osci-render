#include <JuceHeader.h>
#include "../Source/motion/model/Document.h"
#include "../Source/motion/import/SourceDecoding.h"
#include "../Source/motion/render/BeamRenderer.h"
#include "../Source/motion/render/BlendDrawing.h"
#include "../Source/motion/render/HiddenLineBaker.h"
#include "../Source/motion/render/HiddenLines.h"
#include "motion/TestProjects.h"

// Two clips that overlap on a track: one turns into the other, fades into it
// or is rubbed out as it is drawn.
class MotionBlendTest : public juce::UnitTest {
public:
    MotionBlendTest() : juce::UnitTest("Motion blends", "Motion") {}

    void runTest() override {
        beginTest("A clip may overlap the one either side of it, no more");
        {
            const motion::Tempo tempo(120);
            motion::Track track;
            expect(track.insert(clipAt(1, 0, 4), tempo) && track.insert(clipAt(2, 4, 4), tempo));
            expect(!track.insert(clipAt(3, 7, 4), tempo), "adding a clip never overlaps by accident");
            expect(track.insertBlending(clipAt(3, 7, 4), tempo), "but a drag may put it over the end of another");
            expect(!track.insertBlending(clipAt(4, 5, 1), tempo), "not inside one");
            expect(!track.insertBlending(clipAt(4, 7.5, 6), tempo), "nor with three at once");
            expect(!track.insertBlending(clipAt(4, 7, 9), tempo), "nor starting with another");
            const auto overlaps = track.overlaps(tempo);
            expect(overlaps.size() == 1 && overlaps[0].from == 2 && overlaps[0].to == 3 && overlaps[0].start == 7 && overlaps[0].end == 8);
            expect(track.sortClips(tempo) == std::optional(11.0));
            const std::vector<motion::Id> others {9};
            expect(!track.insertBlending(clipAt(5, 10, 4), tempo, &others) && track.insertBlending(clipAt(5, 10, 4), tempo), "or only with clips named");
            expect(motion::rippleTrim(track, 2, false, 1, tempo), "a ripple trim carries what blends along");
            expect(nearly(track.overlaps(tempo)[0].end - track.overlaps(tempo)[0].start, 1), "for as long");
        }

        beginTest("Two videos blend with each waiting on its own end, not coming round to its other");
        {
            auto project = blending(motion::BlendKind::morph);
            std::vector<motion::PointSample> points(60 * 16);
            for (std::size_t index = 0; index < points.size(); ++index) { points[index] = {static_cast<float>(index % 16) / 16, static_cast<float>(index / 16) / 60, 0, 1, 1, 1}; }
            const auto video = std::make_shared<const motion::PreparedSource>(motion::PreparedPointFrames::create(30, 60, 16, std::move(points)).source);
            for (auto& asset : project.assets) {
                auto playing = std::make_shared<motion::Asset>(*asset);
                playing->extension = ".mp4";
                playing->source = video;
                asset = playing;
            }
            // Each two seconds long, meeting at 2 with a second's blend.
            auto& clips = project.tracks.change(0).clips;
            clips[0].start = clips[0].offset = 0;
            clips[0].duration = 2.5;
            clips[1].start = 1.5;
            clips[1].offset = -.5;
            clips[1].duration = 2.5;
            const motion::PreparedComposition prepared(project, 48000);
            expectEquals(static_cast<int>(prepared.clips.size()), 2);
            const auto frame = [&](std::size_t clip, double time) { return static_cast<int>(video->frameIndex(prepared.clips[clip].sourceTime(time))); };
            expect(frame(1, 1.6) == 0 && frame(1, 1.95) == 0 && frame(1, 2.51) == 15, "the second waits on its first frame");
            expect(frame(0, 1.51) == 45 && frame(0, 2.05) == 59 && frame(0, 2.45) == 59, "and the first on its last");
        }

        beginTest("Clips blend at a join, change how, part again, and undo");
        {
            Made made;
            auto& document = made.document;
            std::vector<motion::Id> blended;
            expect(document.blendClips({made.first}, 1, blended).failed(), "both clips of a join");
            expect(document.blendClips({made.first, made.second}, 1, blended).wasOk());
            expect(blended == std::vector<motion::Id> {made.second});
            const auto overlap = only(document);
            expect(nearly(overlap.start, 2.5) && nearly(overlap.end, 3.5), "half either side of the join");
            const auto timing = motion::findClip(document.project(), made.second)->timing(document.project().tempo());
            expect(nearly(timing.localTime(3), 0), "what the second clip shows stays where it was");
            expect(document.setClipBlend(made.second, {motion::BlendKind::draw, 900}).wasOk());
            expect(motion::findClip(document.project(), made.second)->blend == (motion::ClipBlend {motion::BlendKind::draw, motion::ClipBlend::mostPieces}), "pieces kept in range");

            juce::UndoManager other;
            motion::Document reopened(other);
            expect(reopened.load(document.save()).wasOk());
            expect(only(reopened).to == made.second && motion::findClip(reopened.project(), made.second)->blend.kind == motion::BlendKind::draw, "saved and opened again");

            expect(document.removeBlend(made.second).wasOk() && overlaps(document).empty());
            expect(nearly(motion::findClip(document.project(), made.first)->timing(document.project().tempo()).end(), 3), "they meet halfway through it");
            expect(made.undo.undo());
            expect(overlaps(document).size() == 1);

            // One of them split: what is left goes on blending.
            const auto end = motion::findClip(document.project(), made.first)->timing(document.project().tempo()).end();
            expect(document.splitClip(made.first, 1).wasOk() && document.project().tracks[0].clips.size() == 3);
            const auto after = only(document);
            expect(after.to == made.second && after.from != made.first && nearly(after.end, end), "the half after the cut blends as the whole did");
            expect(document.splitClip(made.second, 2.8).failed() && document.project().tracks[0].clips.size() == 3, "not in the blend itself");
            expect(made.undo.undo() && document.project().tracks[0].clips.size() == 2);

            std::vector<motion::Id> copies;
            expect(document.duplicateClips({made.first, made.second}, copies).wasOk() && overlaps(document).size() == 2, "copies of both blend too");
            expect(document.removeClips({made.first, made.second}, true).wasOk() && overlaps(document).size() == 1, "and closing up after them leaves the copies blending");
        }

        beginTest("A morph starts as the first picture and ends as the second");
        {
            const auto project = blending(motion::BlendKind::morph);
            const motion::PreparedComposition prepared(project);
            expect(prepared.hiddenLines != nullptr && prepared.blends.size() == 1);
            const auto first = pictureOf(prepared, 0, 1.5), second = pictureOf(prepared, 1, 3.5);
            const auto starting = blendAt(prepared, 2.0001), ending = blendAt(prepared, 3.9999), middle = blendAt(prepared, 3);
            expect(starting.size() > 100 && ending.size() > 100 && middle.size() > 100);
            // Points are up to a hundredth apart along the lines.
            expect(farthest(starting, first) < .006 && farthest(first, starting) < .006, "all of the first, and nothing else");
            expect(farthest(ending, second) < .006 && farthest(second, ending) < .006, "all of the second, and nothing else");
            expect(farthest(middle, first) > .03 && farthest(middle, second) > .03, "and neither half way");
            // Nothing jumps from one frame to the next.
            auto before = blendAt(prepared, 2.0001);
            for (double time = 2.0 + 1.0 / 60; time < 4; time += 1.0 / 60) {
                auto now = blendAt(prepared, time);
                expect(farthest(now, before) < .05, "steady at " + juce::String(time));
                before = std::move(now);
            }
        }

        beginTest("The beam draws the blend in place of both clips");
        {
            for (const auto kind : {motion::BlendKind::morph, motion::BlendKind::draw}) {
                motion::PreparedComposition prepared(blending(kind));
                std::atomic<bool> cancel {false};
                motion::hidden::Baker::bakeAll(*prepared.hiddenLines, 48000, cancel);
                motion::BeamRenderer beam;
                beam.planCycle(prepared, 3, 192000);
                expectEquals(static_cast<int>(beam.plannedLayers()), 1, "one picture");
                beam.planCycle(prepared, 1, 192000);
                expectEquals(static_cast<int>(beam.plannedLayers()), 1, "the first alone before it");
            }
        }

        beginTest("A fade dims one clip as it brightens the other");
        {
            const motion::PreparedComposition prepared(blending(motion::BlendKind::fade));
            expect(prepared.blends.size() == 1);
            const auto first = pictureOf(prepared, 0, 3), second = pictureOf(prepared, 1, 3), middle = blendAt(prepared, 3);
            expect(farthest(first, middle) < .006 && farthest(second, middle) < .006, "both are there half way, where they are");
            expect(farthest(blendAt(prepared, 2.0001), first) < .006, "the second shows nothing as it starts");
        }

        beginTest("A solid turning into another bends into it, neither hiding the other nor jumping");
        {
            for (const auto kind : {motion::BlendKind::fade, motion::BlendKind::morph}) {
                const motion::PreparedComposition prepared(turningSolids(kind));
                expect(prepared.blends.size() == 1);
                const auto starting = blendAt(prepared, 2.0001), ending = blendAt(prepared, 3.9999);
                expect(starting.size() > 100 && ending.size() > 100);
                expect(widest(starting) > .4 && widest(ending) < .3, "from the big one to the small one inside it");
                const auto middle = blendAt(prepared, 3);
                if (kind == motion::BlendKind::fade) {
                    expect(within(middle, .3) > within(starting, .3) + 50, "the one inside shows half way, not only once the other has gone");
                } else {
                    expect(widest(middle) < widest(starting) - .05 && widest(middle) > widest(ending) + .02, "in between half way");
                    // The Scene shows every line, hidden ones too: the same shape, not another. All it lacks is the ball's own outline.
                    const auto whole = motion::hidden::BlendDrawer(prepared).draw(prepared.blends[0], motion::hidden::Frame(), 3);
                    Points all;
                    addPoints(all, *whole, [](const osci::Point& point) { return motion::Vec3 {point.x, point.y, point.z}; });
                    const auto strays = std::count_if(middle.begin(), middle.end(), [&all](const motion::Vec3& point) { return farthest({point}, all) > .02; });
                    const auto apart = juce::String(static_cast<int>(strays)) + " of " + juce::String(static_cast<int>(middle.size())) + " points aren't in the " + juce::String(static_cast<int>(all.size())) + " drawn with nothing hidden";
                    expect(all.size() > middle.size() && strays * 10 < static_cast<int>(middle.size()), apart);
                }
            }
        }

        beginTest("Clips of a composition placed in another blend there");
        {
            juce::UndoManager undo;
            motion::Document document(undo);
            const auto project = blending(motion::BlendKind::morph);
            document.reset(project);
            motion::Id instance = 0;
            expect(document.createComposition({project.tracks[0].clips[0].id, project.tracks[0].clips[1].id}, "Inside", instance).wasOk());
            const motion::PreparedComposition prepared(document.project());
            expect(prepared.blends.size() == 1 && nearly(prepared.blends[0].start, 2) && nearly(prepared.blends[0].end, 4));
            expect(blendAt(prepared, 3).size() > 100);
        }

        beginTest("A blend is as long as it's told to be, about its middle, as far as its clips go");
        {
            Made made;
            std::vector<motion::Id> blended;
            expect(made.document.blendClips({made.first, made.second}, 1, blended).wasOk());
            expect(made.document.setBlendLength(made.second, 2).wasOk());
            expect(nearly(only(made.document).start, 2) && nearly(only(made.document).end, 4));
            expect(made.document.setBlendLength(made.second, .5).wasOk());
            expect(nearly(only(made.document).start, 2.75) && nearly(only(made.document).end, 3.25));
            expect(made.document.setBlendLength(made.second, 100).wasOk());
            const auto most = only(made.document);
            expect(nearly((most.start + most.end) / 2, 3) && most.start > 0 && most.end < 6 && most.end - most.start > 5);
            expect(made.document.setBlendLength(made.first, 1).failed(), "nothing blends into it");
        }

        beginTest("A clip comes out of nothing and goes to nothing, for as long as there's room, where it doesn't blend");
        {
            Made made;
            auto& document = made.document;
            const auto fades = [&] { return document.project().tracks[0].fades(document.project().tempo()); };
            expect(fades().empty());
            expect(document.setClipFade(made.first, true, 1, {motion::BlendKind::draw}).wasOk() && document.setClipFade(made.first, false, 5, {motion::BlendKind::fade}).wasOk());
            expect(fades().size() == 2 && fades()[0].in && nearly(fades()[0].start, 0) && nearly(fades()[0].end, 1) && nearly(fades()[1].start, 1) && nearly(fades()[1].end, 3), "as much as the other end leaves");
            expect(document.setClipFade(made.first, true, .5, {motion::BlendKind::draw}).wasOk() && document.setClipFade(made.first, true, .75, {motion::BlendKind::draw}).wasOk());
            expect(made.undo.undo() && nearly(fades()[0].end, 1), "changing how long is one step");
            expect(made.undo.redo() && nearly(fades()[0].end, .75));

            juce::UndoManager other;
            motion::Document reopened(other);
            expect(reopened.load(document.save()).wasOk());
            expect(motion::findClip(reopened.project(), made.first)->fadeIn == motion::findClip(document.project(), made.first)->fadeIn && motion::findClip(reopened.project(), made.first)->fadeOut == motion::findClip(document.project(), made.first)->fadeOut, "saved and opened again");

            // Blending there, it does that instead, and has its own back after.
            std::vector<motion::Id> blended;
            expect(document.blendClips({made.first, made.second}, 1, blended).wasOk());
            expect(fades().size() == 1 && fades()[0].in);
            expect(document.setClipFade(made.first, false, 1, {}).failed() && document.setClipFade(made.second, true, 1, {}).failed());
            expect(document.removeBlend(made.second).wasOk() && fades().size() == 2);

            // Cut in two, each half keeps the end it has.
            expect(document.splitClip(made.first, 1.5).wasOk());
            const auto halves = fades();
            expect(halves.size() == 2 && halves[0].clip == made.first && halves[0].in && halves[1].clip != made.first && !halves[1].in);
            expect(document.setClipFade(made.first, true, 0, {}).wasOk() && fades().size() == 1, "no length is none");
        }

        beginTest("Fades with no room left share what there is, and keep it when one changes");
        {
            Made made;
            auto& document = made.document;
            const auto fades = [](const motion::Document& of) { return of.project().tracks[0].fades(of.project().tempo()); };
            document.edit("Fade", [&](motion::Project& project) {
                auto& clip = *motion::changeClip(project, made.first);
                clip.fadeIn.length = clip.fadeOut.length = 6;
            });
            expect(fades(document).size() == 2 && nearly(fades(document)[0].end, 1.5) && nearly(fades(document)[1].start, 1.5));
            juce::UndoManager other;
            motion::Document reopened(other);
            expect(reopened.load(document.save()).wasOk() && nearly(motion::findClip(reopened.project(), made.first)->fadeIn.length, 6), "as they were, saved and opened again");
            expect(document.setClipFade(made.first, true, 1, {}).wasOk());
            expect(nearly(fades(document)[0].end, 1) && nearly(fades(document)[1].start, 1.5), "the other stays where it was");
            expect(made.undo.undo() && nearly(fades(document)[0].end, 1.5));
        }

        beginTest("Musical clips come and go in beats");
        {
            // A beat that isn't exact in seconds: no fade is still none.
            Made made;
            for (const auto start : {1.6180339887, 1.7071067812, 1.9318516526}) {
                made.document.edit("Musical", [&](motion::Project& project) {
                    project.bpm = 90;
                    auto& musical = *motion::changeClip(project, made.first);
                    musical.timeBase = motion::ClipTimeBase::beats;
                    musical.start = start;
                    musical.duration = 1.3;
                });
                for (const auto in : {true, false}) {
                    expect(made.document.setClipFade(made.first, in, .3, {}).wasOk() && made.document.setClipFade(made.first, in, 0, {}).wasOk());
                    const auto* clip = motion::findClip(made.document.project(), made.first);
                    expect(clip->valid() && clip->fadeIn.length == 0 && clip->fadeOut.length == 0);
                }
            }
        }
        {
            motion::Track track;
            auto clip = clipAt(1, 2, 4);
            clip.fadeIn.length = clip.fadeOut.length = 1;
            expect(clip.anchorToBeats(motion::Tempo(120)));
            expect(nearly(clip.fadeIn.length, 2) && nearly(clip.fadeOut.length, 2));
            track.clips = {clip};
            const auto slower = track.fades(motion::Tempo(60));
            expect(slower.size() == 2 && nearly(slower[0].start, 4) && nearly(slower[0].end, 6) && nearly(slower[1].start, 10) && nearly(slower[1].end, 12), "twice as long at half the tempo");
        }

        beginTest("Out of nothing: nothing at first, all of it once it's there");
        {
            for (const auto solid : {false, true}) {
                for (const auto kind : {motion::BlendKind::morph, motion::BlendKind::fade, motion::BlendKind::draw}) {
                    auto project = solid ? turningSolids(kind) : blending(kind);
                    auto& clips = project.tracks.change(0).clips;
                    clips.pop_back();
                    clips[0].fadeIn = clips[0].fadeOut = {1, {kind}};
                    const motion::PreparedComposition prepared(project);
                    expectEquals(static_cast<int>(prepared.blends.size()), 2);
                    const auto name = juce::String(motion::blendKindNames[static_cast<std::size_t>(kind)]) + (solid ? ", solid" : "");
                    const auto whole = blendAt(prepared, .9999), leaving = blendAt(prepared, 3.0001);
                    expect(blendAt(prepared, .001).size() < 20 && blendAt(prepared, 3.999).size() < 20, name + " starts and ends with nothing");
                    expect(whole.size() > 100 && leaving.size() > 100 && blendAt(prepared, 2).empty(), name + " is itself in between");
                    if (!solid) { expect(farthest(pictureOf(prepared, 0, 1), whole) < .012 && farthest(whole, pictureOf(prepared, 0, 1)) < .012, name + " is all there, where it belongs"); }
                    if (kind == motion::BlendKind::morph) { expect(widest(blendAt(prepared, .3)) < widest(whole) * .6, name + " opens out"); }
                    for (double time = 1.0 / 60; kind == motion::BlendKind::morph && !solid && time < 1; time += 1.0 / 60) {
                        const auto before = blendAt(prepared, time), now = blendAt(prepared, time + 1.0 / 60);
                        if (time > .2 && time < .97) { expect(farthest(now, before) < .12, "steady at " + juce::String(time)); }
                    }
                }
            }
        }

        beginTest("A composition comes and goes with all that's in it");
        {
            juce::UndoManager undo;
            motion::Document document(undo);
            document.reset(blending(motion::BlendKind::morph));
            const auto& clips = document.project().tracks[0].clips;
            motion::Id instance = 0;
            expect(document.createComposition({clips[0].id, clips[1].id}, "Inside", instance).wasOk());
            // Over the blend inside it.
            expect(document.setClipFade(instance, true, 3, {motion::BlendKind::fade}).wasOk());
            const motion::PreparedComposition prepared(document.project());
            expectEquals(static_cast<int>(prepared.blends.size()), 2);
            expect(blendAt(prepared, .001).size() < 20 && blendAt(prepared, 2.5).size() > 100 && blendAt(prepared, 3.5).size() > 100);
        }

        beginTest("A tempo change can't make clips blend that didn't");
        {
            juce::UndoManager undo;
            motion::Document document(undo);
            {
                motion::Project project;
                project.assets = {motion::test::generatorAsset(1, "rose")};
                project.duration = 12;
                project.bpm = 120;
                motion::Track track;
                track.id = 50;
                auto beats = clipAt(51, 0, 4);
                beats.timeBase = motion::ClipTimeBase::beats;
                beats.duration = 8;
                track.clips = {beats, clipAt(52, 4, 4)};
                project.tracks = {track};
                document.reset(std::move(project));
            }
            expect(document.changeTempo(100).failed());
            expect(document.changeTempo(140).wasOk());
        }
    }

private:
    static bool nearly(double a, double b) { return std::abs(a - b) < 1.0e-6; }
    static motion::Clip clipAt(motion::Id id, double start, double duration) {
        motion::Clip clip;
        clip.id = id;
        clip.asset = 1;
        clip.name = "Clip " + std::to_string(id);
        clip.start = start;
        clip.duration = duration;
        clip.properties = motion::defaultProperties(motion::objectPropertySpecs);
        return clip;
    }
    // A rose for two seconds, two turning into a star, and the star.
    static motion::Project blending(motion::BlendKind kind) {
        motion::Project project;
        project.duration = 6;
        project.assets = {motion::test::generatorAsset(1, "rose"), motion::test::generatorAsset(2, "star")};
        auto first = clipAt(11, 0, 4), second = clipAt(12, 2, 4);
        second.asset = 2;
        second.blend.kind = kind;
        motion::Track track;
        track.id = 10;
        track.name = "Shapes";
        track.clips = {first, second};
        project.tracks = {track};
        return project;
    }
    // A turning ball becoming a small box inside it, both solid.
    static motion::Project turningSolids(motion::BlendKind kind) {
        auto project = blending(kind);
        project.assets = {motion::test::generatorAsset(1, "sphere"), motion::test::generatorAsset(2, "box")};
        for (auto& clip : project.tracks.change(0).clips) {
            clip.properties["solid"] = motion::Curve(100.0);
            motion::Curve turning(0.0);
            turning.setKey({.time = 0, .value = 0});
            turning.setKey({.time = 4, .value = 120});
            clip.properties["rotation.y"] = turning;
        }
        for (const auto* axis : {"scale.x", "scale.y", "scale.z"}) { project.tracks.change(0).clips[1].properties[axis] = motion::Curve(.25); }
        return project;
    }
    // The two end to end, in a document.
    struct Made {
        juce::UndoManager undo;
        motion::Document document {undo};
        motion::Id first = 11, second = 12;
        Made() {
            auto project = blending(motion::BlendKind::morph);
            project.duration = 12;
            project.tracks.change(0).clips[0].duration = 3;
            project.tracks.change(0).clips[1].start = 3;
            project.tracks.change(0).clips[1].duration = 3;
            document.reset(std::move(project));
        }
    };
    static std::vector<motion::Track::Overlap> overlaps(const motion::Document& document) { return document.project().tracks[0].overlaps(document.project().tempo()); }
    motion::Track::Overlap only(const motion::Document& document) {
        const auto found = overlaps(document);
        expectEquals(static_cast<int>(found.size()), 1);
        return found.empty() ? motion::Track::Overlap {} : found.front();
    }

    using Points = std::vector<motion::Vec3>;
    static void addPoints(Points& points, const motion::PreparedDrawing& drawing, const std::function<motion::Vec3(const osci::Point&)>& place) {
        for (std::size_t index = 0; index < drawing.shapeCount(); ++index) {
            auto* shape = drawing.shape(index);
            const auto steps = std::max(1, static_cast<int>(std::ceil(shape->length() / .01)));
            for (int step = 0; step <= steps; ++step) { points.push_back(place(shape->nextVector(static_cast<float>(step) / static_cast<float>(steps)))); }
        }
    }
    static Points pictureOf(const motion::PreparedComposition& prepared, std::size_t index, double time) {
        Points points;
        const auto& clip = prepared.clips[index];
        addPoints(points, *clip.source->drawingAt(clip.source->frameIndex(clip.localTime(time))), [&](const osci::Point& point) { return *prepared.worldPoint(clip, point, time); });
        return points;
    }
    static Points blendAt(const motion::PreparedComposition& prepared, double time) {
        motion::hidden::Workspace workspace;
        const auto frame = motion::hidden::cull(prepared, time, workspace);
        Points points;
        for (const auto& blend : frame->blends) {
            addPoints(points, *blend.drawing, [](const osci::Point& point) { return motion::Vec3 {point.x, point.y, point.z}; });
        }
        return points;
    }
    static int within(const Points& points, double reach) {
        return static_cast<int>(std::count_if(points.begin(), points.end(), [reach](const motion::Vec3& point) { return point.length() < reach; }));
    }
    static double widest(const Points& points) {
        double most = 0;
        for (const auto& point : points) { most = std::max(most, std::abs(point.x)); }
        return most;
    }
    // How far any point of `from` is from the nearest of `to`.
    static double farthest(const Points& from, const Points& to) {
        double worst = 0;
        for (const auto& point : from) {
            auto nearest = 1.0e9;
            for (const auto& other : to) { nearest = std::min(nearest, (point - other).length()); }
            worst = std::max(worst, nearest);
        }
        return worst;
    }
};

static MotionBlendTest motionBlendTest;
