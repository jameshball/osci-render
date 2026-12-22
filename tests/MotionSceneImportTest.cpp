#include <JuceHeader.h>
#include <mutex>
#include <set>
#include "../Source/motion/import/FbxReader.h"
#include "../Source/motion/import/MeshAnimation.h"
#include "../Source/motion/import/MeshSimplifier.h"
#include "../Source/motion/import/SceneBuilder.h"
#include "../Source/motion/import/SceneFile.h"
#include "../Source/motion/import/SceneKeys.h"
#include "../Source/motion/import/SourceDecoding.h"
#include "../Source/motion/render/HiddenLineBaker.h"
#include "../Source/motion/render/HiddenLines.h"
#include "RepositoryRoot.h"

// 3D scenes: objects, motion and cameras as they were in the file, whatever
// it is, and nothing worse than a message for a file that is damaged.
class MotionSceneImportTest : public juce::UnitTest {
public:
    MotionSceneImportTest() : juce::UnitTest("Motion 3D scene import", "Motion") {}

    using Mesh = motion::scene3d::Mesh;
    using Scene = motion::scene3d::Scene;
    using Place = motion::scene3d::Place;

    void runTest() override {
        beginTest("A box draws its edges, not the lines that divide its faces");
        {
            const auto box = boxMesh(1);
            const auto edges = motion::meshanimation::sharpEdges(box, 30, .035);
            expectEquals(static_cast<int>(edges.edges.size()), 12);
            expectWithinAbsoluteError(edges.kept, 1.0, 1.0e-9);
            expect(!motion::meshanimation::isRough(box));
            // Each face with points of its own, as many formats write them.
            auto split = box;
            split.points.clear();
            for (auto& triangle : split.triangles) {
                for (auto& corner : triangle) {
                    split.points.push_back(box.points[corner]);
                    corner = static_cast<std::uint32_t>(split.points.size()) - 1;
                }
            }
            expectEquals(static_cast<int>(motion::meshanimation::sharpEdges(split, 30, .035).edges.size()), 12, "the same with a point for every corner");
            motion::scene3d::Poses poses {split};
            motion::scene3d::weld(poses);
            motion::scene3d::simplify(poses, 0, 100000);
            expectEquals(static_cast<int>(poses[0].points.size()), 8, "welded, a box has eight corners");
        }

        beginTest("A crumpled surface has no edges to speak of; a smooth one has none");
        {
            expect(motion::meshanimation::isRough(ballMesh(80, .06)), "a crumpled ball is rough");
            expect(!motion::meshanimation::isRough(ballMesh(24, 0)), "a ball isn't");
            expect(motion::meshanimation::sharpEdges(ballMesh(24, 0), 30, .035).edges.empty());
        }

        beginTest("An object's file gives back its meshes, to a 65535th of its size");
        {
            motion::meshanimation::Animation written;
            written.frameRate = 25;
            written.frames = {0, 1, 1, -1, 2};
            written.meshes = {boxMesh(1), boxMesh(1.5f), ballMesh(12, .2)};
            written.meshes[2].lines = {{0, 5}, {5, 9}};
            written.same = {false, true, false};
            motion::meshanimation::Animation read;
            expect(motion::meshanimation::read(motion::meshanimation::write(written), read).wasOk());
            expect(read.frames == written.frames && read.same == written.same);
            expectEquals(read.frameRate, 25.0);
            expectEquals(static_cast<int>(read.meshes.size()), 3);
            for (std::size_t mesh = 0; mesh < read.meshes.size(); ++mesh) {
                expect(read.meshes[mesh].triangles == written.meshes[mesh].triangles && read.meshes[mesh].lines == written.meshes[mesh].lines);
                double worst = 0;
                for (std::size_t point = 0; point < read.meshes[mesh].points.size(); ++point) {
                    for (std::size_t axis = 0; axis < 3; ++axis) { worst = std::max(worst, std::abs(static_cast<double>(read.meshes[mesh].points[point][axis]) - written.meshes[mesh].points[point][axis])); }
                }
                expect(worst < 4.0 / 65535, juce::String(worst));
            }
        }

        beginTest("Damaged files say so, however they are damaged");
        {
            motion::meshanimation::Animation animation;
            animation.frameRate = 24;
            animation.frames = {0, 1};
            animation.meshes = {ballMesh(10, .1), ballMesh(12, .2)};
            animation.same = {false, false};
            const auto whole = motion::meshanimation::write(animation);
            auto random = getRandom();
            for (int attempt = 0; attempt < 400; ++attempt) {
                auto damaged = whole;
                damage(damaged, random, attempt);
                motion::Asset asset;
                asset.extension = motion::meshanimation::extension;
                asset.data = damaged;
                const auto result = motion::decodeAsset(asset, nullptr);
                expect(result.failed() || asset.source != nullptr);
            }
            for (const auto* name : {"cuts.osciscene", "changing.osciscene", "toy.fbx"}) {
                juce::MemoryBlock file;
                expect(fixture(name).loadFileAsData(file));
                for (int attempt = 0; attempt < (juce::String(name).endsWith("fbx") ? 60 : 120); ++attempt) {
                    auto damaged = file;
                    damage(damaged, random, attempt);
                    const juce::TemporaryFile temporary(juce::File(name).getFileExtension());
                    temporary.getFile().replaceWithData(damaged.getData(), damaged.getSize());
                    Scene scene;
                    motion::scene3d::BuiltScene built;
                    const auto read = open(temporary.getFile(), scene);
                    if (read.wasOk()) { juce::ignoreUnused(motion::scene3d::build(scene, "Damaged", built)); }
                    expect(read.wasOk() || read.getErrorMessage().isNotEmpty());
                }
            }
            // A place that is a number, but no sum can be done with.
            auto scene = sceneOf({object("Far", boxMesh(1))}, 2);
            scene.objects[0].places = {Place {}, Place {{1, 0, 0, 1.0e300, 0, 1, 0, 0, 0, 0, 1, 0}}};
            motion::scene3d::BuiltScene built;
            expect(motion::scene3d::build(scene, "Far", built).getErrorMessage().contains("damaged"));
        }

        beginTest("Motion comes in as the keys that made it");
        {
            // Eased from one place to another and back, and turning steadily.
            constexpr int frames = 97;
            auto scene = sceneOf({object("Box", boxMesh(1))}, frames);
            std::vector<Place> places;
            for (int frame = 0; frame < frames; ++frame) {
                const auto share = frame <= 48 ? frame / 48.0 : (96 - frame) / 48.0;
                const auto eased = share * share * (3 - 2 * share);
                places.push_back(turned(frame * 2 * std::numbers::pi / 96, {eased * 5, 1, 0}));
            }
            scene.objects[0].places = places;
            const auto built = build(scene);
            const auto& properties = built.objects[0].properties;
            expectEquals(static_cast<int>(properties.at("position.x").keyframes().size()), 3);
            expectEquals(static_cast<int>(properties.at("rotation.y").keyframes().size()), 2);
            expect(!properties.at("scale.x").animated(), "what doesn't change has no keys");
            expectWithinAbsoluteError(properties.at("rotation.y").evaluate(4), 360.0, .1);
            expectWithinAbsoluteError(properties.at("rotation.y").evaluate(1), 90.0, .1);
            const auto unit = built.frame->unit;
            expectWithinAbsoluteError(properties.at("position.x").evaluate(1) - properties.at("position.x").evaluate(0), 2.5 * unit, 2.0e-3);
        }

        beginTest("However it was turned, scaled or mirrored in its file, an object starts as it was made");
        {
            const Place upside {{0, 0, -30, 4, 0, 20, 0, 5, 10, 0, 0, 6}};
            auto scene = sceneOf({object("Mirrored", ballMesh(8, .3)), object("Skewed", boxMesh(1))}, 1);
            scene.objects[0].places = {upside};
            scene.objects[1].places = {Place {{1, .8, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}}};
            const auto built = build(scene);
            expectEquals(static_cast<int>(built.objects.size()), 2);
            for (const auto& made : built.objects) {
                for (const auto* property : {"rotation.x", "rotation.y", "rotation.z"}) { expectWithinAbsoluteError(made.properties.at(property).base, 0.0, 1.0e-6); }
                for (const auto* property : {"scale.x", "scale.y", "scale.z"}) { expectWithinAbsoluteError(made.properties.at(property).base, 1.0, 1.0e-6); }
            }
            // Each corner is where the file has it.
            const auto unit = built.frame->unit;
            expect(sits(built.objects[0], ballMesh(8, .3), upside, *built.frame, 2.0 * unit), "mirrored and stretched");
            expect(sits(built.objects[1], boxMesh(1), scene.objects[1].places[0], *built.frame, 1.0e-3), "skewed");
        }

        beginTest("A box that only cuts the scene to its camera's view is left out");
        {
            auto scene = sceneOf({object("Thing", boxMesh(1)), object("Cutter", boxMesh(6))}, 12);
            motion::scene3d::Camera camera;
            camera.name = "Eye";
            camera.fieldOfView = {40};
            camera.width = {0};
            std::vector<Place> cutter;
            for (int frame = 0; frame < 12; ++frame) {
                const auto place = turned(frame * .2, {std::sin(frame * .2) * 5, 0, std::cos(frame * .2) * 5});
                camera.places.push_back(place);
                auto box = place;
                // In front of the camera, about the middle of the scene.
                for (std::size_t row = 0; row < 3; ++row) { box.m[row * 4 + 3] -= place.m[row * 4 + 2] * 5; }
                cutter.push_back(box);
            }
            scene.objects[1].places = cutter;
            scene.cameras = {camera};
            scene.camera = 0;
            const auto built = build(scene);
            expectEquals(static_cast<int>(built.objects.size()), 1);
            expectEquals(built.leftOut.joinIntoString(","), juce::String("Cutter"));
            // The same box standing still is part of the scene.
            scene.objects[1].places = {Place {}};
            expectEquals(static_cast<int>(build(scene).objects.size()), 2);
        }

        beginTest("An object that comes and goes is a clip as long as it shows");
        {
            auto scene = sceneOf({object("Brief", boxMesh(1)), object("Always", boxMesh(2))}, 48);
            scene.objects[0].shown.assign(48, -1);
            for (int frame = 12; frame < 24; ++frame) { scene.objects[0].shown[static_cast<std::size_t>(frame)] = 0; }
            const auto built = build(scene);
            expectWithinAbsoluteError(built.objects[0].start, .5, 1.0e-9);
            expectWithinAbsoluteError(built.objects[0].duration, .5, 1.0e-9);
        }

        beginTest("FBX: each thing's own take, together, its cameras and colours");
        {
            Scene scene;
            expect(motion::scene3d::readFbx(fixture("toy.fbx"), scene).wasOk());
            expectEquals(scene.frames, 48);
            expectEquals(static_cast<int>(scene.objects.size()), 4);
            expectEquals(static_cast<int>(scene.cameras.size()), 1);
            const auto built = build(scene);
            for (const auto& made : built.objects) {
                expectEquals(static_cast<int>(made.properties.at("position.x").keyframes().size()), 2, made.asset->name);
                if (made.asset->name.startsWith("Wheel")) { expect(made.properties.at("rotation.z").animated() || made.properties.at("rotation.x").animated(), "wheels turn"); }
            }
            expect(built.cameras[0].properties.at("position.x").animated(), "the camera moves with them");
            // Saved, opened and brought up to date with the same file, nothing
            // in it seems to have been moved by hand.
            for (const auto* name : {"toy.fbx", "cuts.osciscene", "changing.osciscene"}) {
                Scene again;
                expect(open(fixture(name), again).wasOk());
                auto file = build(again);
                file.file = "/scenes/file";
                motion::Project project, opened;
                motion::Id next = 100;
                const auto newId = [&next] { return next++; };
                const auto group = motion::scene3d::addTo(project, file, 1.3, newId);
                expect(motion::Document::prepareLoad(motion::Document::save(project), opened).wasOk());
                const auto result = motion::scene3d::update(opened, group, build(again, file.frame), newId);
                expect(result.kept.isEmpty() && result.added.isEmpty() && result.missing.isEmpty() && !result.keptCuts, juce::String(name) + " kept " + result.kept.joinIntoString(", "));
                expect(motion::findGroup(opened, group)->scene.cuts == motion::findGroup(project, group)->scene.cuts);
            }
        }

        beginTest("Cuts and a camera without perspective");
        {
            Scene scene;
            expect(open(fixture("cuts.osciscene"), scene).wasOk());
            expectEquals(static_cast<int>(scene.cuts.size()), 3);
            const auto built = build(scene);
            motion::Project project;
            motion::Id next = 100;
            const auto group = motion::scene3d::addTo(project, built, 0, [&next] { return next++; });
            expect(group != 0 && static_cast<bool>(motion::findGroup(project, group)->scene) == false, "no file was named");
            expectEquals(static_cast<int>(project.cameraCuts.size()), 3);
            expectWithinAbsoluteError(project.duration, 2.0, 1.0e-9);
            for (std::size_t cut = 1; cut < project.cameraCuts.size(); ++cut) { expect(project.cameraCuts[cut].start >= project.cameraCuts[cut - 1].end(), "cuts never overlap"); }
            for (const auto& camera : project.cameras) { expect(camera.valid()); }
            // Again from just before the last cut ends: as much of its first
            // as is free.
            const auto end = project.cameraCuts.back().end();
            motion::scene3d::addTo(project, built, end - .1, [&next] { return next++; });
            expectEquals(static_cast<int>(project.cameraCuts.size()), 6);
            expectWithinAbsoluteError(project.cameraCuts[3].start, end, 1.0e-9);
            expectWithinAbsoluteError(project.cameraCuts[3].end(), end - .1 + built.cuts[0].duration, 1.0e-9);
            for (std::size_t cut = 1; cut < project.cameraCuts.size(); ++cut) { expect(project.cameraCuts[cut].start >= project.cameraCuts[cut - 1].end(), "nor when some of one is taken"); }
        }

        beginTest("A scene brought in is saved and opened with all it had, and updates in place");
        {
            auto scene = sceneOf({object("Stays", boxMesh(1)), object("Moved", boxMesh(1)), object("Goes", boxMesh(1))}, 24);
            scene.objects[1].places = {Place {{1, 0, 0, 4, 0, 1, 0, 0, 0, 0, 1, 0}}};
            scene.objects[2].places = {Place {{1, 0, 0, 8, 0, 1, 0, 0, 0, 0, 1, 0}}};
            auto built = build(scene);
            built.file = "/scenes/first.blend";
            built.modified = 1000;
            motion::Project project;
            motion::Id next = 100;
            const auto newId = [&next] { return next++; };
            const auto group = motion::scene3d::addTo(project, built, 2, newId);
            motion::Project opened;
            const auto loaded = motion::Document::prepareLoad(motion::Document::save(project), opened);
            expect(loaded.wasOk(), loaded.getErrorMessage());
            expect(motion::findGroup(opened, group)->scene == motion::findGroup(project, group)->scene);
            // What is done to it here: a look, and one object moved by hand.
            const auto clipOf = [&](const char* name) -> motion::Clip* {
                for (auto& track : opened.tracks) { if (track.name == name) { return &opened.tracks.changeById(track.id)->clips.front(); } }
                return nullptr;
            };
            clipOf("Stays")->properties["spiral"].base = 60;
            clipOf("Moved")->properties["position.y"].base += .5;
            const auto byHand = clipOf("Moved")->properties["position.y"].base;
            // The file changes: one goes further, one is gone, one is new.
            auto changed = sceneOf({object("Stays", boxMesh(2)), object("Moved", boxMesh(1)), object("New", boxMesh(1))}, 24);
            changed.objects[0].places = {Place {{1, 0, 0, -3, 0, 1, 0, 0, 0, 0, 1, 0}}};
            changed.objects[1].places = scene.objects[1].places;
            changed.objects[2].places = scene.objects[2].places;
            auto again = build(changed, built.frame);
            again.file = "/scenes/second.blend";
            again.modified = 2000;
            const auto was = clipOf("Stays")->properties["position.x"].base;
            const auto result = motion::scene3d::update(opened, group, again, newId);
            expectEquals(result.added.joinIntoString(","), juce::String("New"));
            expectEquals(result.missing.joinIntoString(","), juce::String("Goes"));
            expectEquals(result.kept.joinIntoString(","), juce::String("Moved"));
            expectEquals(clipOf("Stays")->properties["spiral"].base, 60.0, "its look stays");
            expectWithinAbsoluteError(clipOf("Stays")->properties["position.x"].base - was, -3 * built.frame->unit, 1.0e-6, "it goes where the file now has it");
            expectEquals(clipOf("Moved")->properties["position.y"].base, byHand, "what was moved by hand stays there");
            expect(clipOf("Goes") != nullptr && clipOf("New") != nullptr);
            expectEquals(juce::String(motion::findGroup(opened, group)->scene.file), juce::String("/scenes/second.blend"));
            motion::Project twice;
            expect(motion::Document::prepareLoad(motion::Document::save(opened), twice).wasOk());
        }

        beginTest("What shrinks to nothing has keys as anything does, and what is nothing is left out");
        {
            auto scene = sceneOf({object("Grows", boxMesh(1)), object("Hidden", boxMesh(1)), object("Point", boxMesh(0)), object("Stays", boxMesh(1))}, 25);
            const auto sized = [](double size) { return Place {{size, 0, 0, 0, 0, size, 0, 0, 0, 0, size, 0}}; };
            scene.objects[0].places.clear();
            for (int frame = 0; frame < 25; ++frame) { scene.objects[0].places.push_back(sized(std::max(0, frame - 4) / 20.0)); }
            scene.objects[1].places = {sized(0)};
            // Hidden in full size, and then shown growing from nothing.
            auto late = scene.objects[0];
            late.name = "Late";
            late.shown.assign(25, 0);
            for (int frame = 0; frame < 5; ++frame) {
                late.places[static_cast<std::size_t>(frame)] = sized(1);
                late.shown[static_cast<std::size_t>(frame)] = -1;
            }
            late.places[5] = sized(0);
            scene.objects.push_back(late);
            const auto all = build(scene);
            expectEquals(static_cast<int>(all.objects.size()), 3);
            expectEquals(all.objects[2].asset->name, juce::String("Late"));
            scene.objects.pop_back();
            const auto built = build(scene);
            expectEquals(static_cast<int>(built.objects.size()), 2, "what draws nothing is left out");
            const auto& grows = built.objects[0];
            expectEquals(grows.asset->source->frameCount() > 1 ? 1 : 0, 0, "one mesh, not one a frame");
            expectWithinAbsoluteError(grows.properties.at("scale.x").evaluate(0), 0.0, 1.0e-9);
            expect(grows.properties.at("scale.x").evaluate(1) > grows.properties.at("scale.x").evaluate(.5) && grows.properties.at("scale.x").evaluate(.5) > 0);
        }

        beginTest("How far it is goes on while one object that changes takes most of the time");
        {
            auto scene = sceneOf({object("Still", boxMesh(1)), object("Smoke", ballMesh(12, .1))}, 200);
            auto& smoke = scene.objects[1];
            smoke.meshCount = 200;
            smoke.shown.clear();
            for (int frame = 0; frame < 200; ++frame) { smoke.shown.push_back(frame); }
            std::atomic<double> progress {0};
            std::mutex lock;
            std::set<double> told;
            smoke.mesh = [&](std::size_t index, Mesh& mesh) {
                mesh = ballMesh(6 + static_cast<int>(index % 7), .1);
                const std::lock_guard guard(lock);
                told.insert(progress.load());
                return juce::Result::ok();
            };
            motion::scene3d::BuiltScene built;
            expect(motion::scene3d::build(scene, "Smoke", built, nullptr, &progress).wasOk());
            expect(told.size() > 8, juce::String(static_cast<int>(told.size())) + " steps while its meshes are read");
            expect(*told.rbegin() < .35, "leaving room for what comes after");
            expectWithinAbsoluteError(progress.load(), 1.0, 1.0e-9);
        }

        beginTest("Updating keeps what was done here, whatever it was");
        {
            const auto at = [](double x) { return Place {{1, 0, 0, x, 0, 1, 0, 0, 0, 0, 1, 0}}; };
            const auto moving = [&](double to) {
                std::vector<Place> places;
                for (int frame = 0; frame < 48; ++frame) { places.push_back(at(to * frame / 47)); }
                return places;
            };
            // Two things with one name, as an FBX may have.
            const auto make = [&](double shift, int cut) {
                auto scene = sceneOf({object("Same", boxMesh(1)), object("Same", boxMesh(2)), object("Trimmed", boxMesh(1)), object("Eased", boxMesh(1)), object("Deleted", boxMesh(1))}, 48);
                scene.objects[0].places = {at(shift)};
                scene.objects[1].places = {at(10 + shift)};
                scene.objects[3].places = moving(5 + shift);
                motion::scene3d::Camera camera;
                camera.places = {Place {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 40}}};
                camera.fieldOfView = {50};
                camera.width = {0};
                for (const auto* name : {"One", "Two"}) {
                    camera.name = name;
                    scene.cameras.push_back(camera);
                }
                scene.cuts = {{0, 0}, {cut, 1}};
                scene.camera = 0;
                return scene;
            };
            auto built = build(make(0, 24));
            built.file = "/scenes/a.fbx";
            const auto imported = [&](double time, motion::Id& group) {
                motion::Project project;
                motion::Id next = 100;
                group = motion::scene3d::addTo(project, built, time, [&next] { return next++; });
                // As it is once saved and opened.
                motion::Project opened;
                expect(motion::Document::prepareLoad(motion::Document::save(project), opened).wasOk());
                return opened;
            };
            motion::Id next = 1000, group = 0;
            const auto newId = [&next] { return next++; };
            const auto clipOf = [](motion::Project& project, const std::string& link) -> motion::Clip* {
                for (auto& track : project.tracks) {
                    const auto asset = motion::findAsset(project.assets, track.clips.front().asset);
                    if (asset != nullptr && asset->sceneObject.name == link) { return &project.tracks.changeById(track.id)->clips.front(); }
                }
                return nullptr;
            };
            const auto unit = built.frame->unit;
            {
                auto scene = sceneOf({object("Cube", boxMesh(1)), object("Cube", boxMesh(1)), object("Cube 2", boxMesh(1))}, 1);
                const auto named = build(scene);
                expectEquals(juce::String(named.objects[0].asset->sceneObject.name), juce::String("Cube"));
                expectEquals(juce::String(named.objects[1].asset->sceneObject.name), juce::String("Cube 3"));
                expectEquals(juce::String(named.objects[2].asset->sceneObject.name), juce::String("Cube 2"), "one with a name of its own keeps it");
            }
            {
                // A source another composition has too stays as it is there.
                auto project = imported(0, group);
                const auto shared = clipOf(project, "Trimmed")->asset;
                const auto count = project.assets.size();
                motion::scene3d::update(project, group, build(make(1, 12), built.frame), newId, {shared});
                expect(clipOf(project, "Trimmed")->asset != shared && motion::findAsset(project.assets, shared) != nullptr && project.assets.size() == count + 1);
            }
            {
                auto project = imported(1, group);
                clipOf(project, "Trimmed")->duration = .5;
                auto& curve = clipOf(project, "Eased")->properties["position.x"];
                auto key = curve.keyframes().front();
                key.outgoingSlope += 1;
                curve.setKey(key);
                const auto eased = curve.keyframes();
                project.tracks.eraseIf([&](const motion::Track& track) { return motion::findAsset(project.assets, track.clips.front().asset)->sceneObject.name == "Deleted"; });
                const auto before = std::pair(clipOf(project, "Same")->properties["position.x"].base, clipOf(project, "Same 2")->properties["position.x"].base);
                const auto result = motion::scene3d::update(project, group, build(make(1, 12), built.frame), newId);
                expectWithinAbsoluteError(clipOf(project, "Same")->properties["position.x"].base - before.first, unit, 1.0e-5, "each of two with one name is its own");
                expectWithinAbsoluteError(clipOf(project, "Same 2")->properties["position.x"].base - before.second, unit, 1.0e-5);
                expectEquals(clipOf(project, "Trimmed")->duration, .5, "a trim stays");
                expect(clipOf(project, "Eased")->properties["position.x"].keyframes() == eased, "so does how a key eases");
                expectEquals(result.kept.joinIntoString(","), juce::String("Eased"));
                expect(clipOf(project, "Deleted") == nullptr && result.added.isEmpty(), "what was deleted doesn't come back");
                expectEquals(static_cast<int>(project.cameraCuts.size()), 2);
                expectWithinAbsoluteError(project.cameraCuts[1].start, 1.5, 1.0e-9, "the file's new cut");
                expect(!result.keptCuts);
                expectWithinAbsoluteError(project.duration, 3.0, 1.0e-9);
            }
            {
                // A cut changed here stays; and a scene moved later is
                // updated where it now is.
                auto project = imported(0, group);
                project.cameraCuts[0].duration = .75;
                project.cameraCuts[1].start = .75;
                project.cameraCuts[1].duration = 1.25;
                for (const auto& track : std::vector<motion::Track>(project.tracks.begin(), project.tracks.end())) { project.tracks.changeById(track.id)->clips.front().start += 4; }
                auto changed = make(0, 12);
                changed.objects.push_back(object("New", boxMesh(1)));
                const auto result = motion::scene3d::update(project, group, build(changed, built.frame), newId);
                expect(result.keptCuts);
                expectWithinAbsoluteError(project.cameraCuts[1].start, .75, 1.0e-9);
                expectWithinAbsoluteError(clipOf(project, "New")->start, 4.0, 1.0e-6, "with the rest of it");
                expectWithinAbsoluteError(clipOf(project, "Same")->start, 4.0, 1.0e-6);
            }
        }

        beginTest("Simplify joins lines into strokes, and draws no more than the beam can");
        {
            namespace strokes = motion::hidden::strokes;
            // A long line in ten pieces out of order, some end to start, with
            // a scrap beside it.
            std::vector<strokes::Piece> pieces;
            const auto point = [](double x, double y) { return osci::Point(static_cast<float>(x), static_cast<float>(y), 0); };
            for (const auto index : {3, 7, 1, 9, 0, 5, 2, 8, 6, 4}) {
                auto from = index * .1 - .5, to = from + .1;
                if (index % 2 == 0) { std::swap(from, to); }
                pieces.push_back({point(from, 0), point(to, 0), {from, 0, 1}, {to, 0, 1}});
            }
            pieces.push_back({point(0, .5), point(.004, .5), {0, .5, 1}, {.004, .5, 1}});
            const auto limits = strokes::Limits::of(.4);
            const auto joined = strokes::join(pieces, limits);
            expectEquals(static_cast<int>(joined.size()), 1, "one stroke, the scrap left out");
            expectEquals(static_cast<int>(joined[0].stretches.size()), 1, "drawn as one straight line");
            expectWithinAbsoluteError(joined[0].length, 1.0, 1.0e-6);
            // Turned round or shuffled, it is the same picture.
            // The beam's time goes to what is worth most; of a great many
            // worth the same, to as many as it goes round, and always those.
            const auto shares = [&](const std::vector<double>& worths, double samples) {
                std::vector<strokes::Stroke> found;
                for (std::size_t index = 0; index < worths.size(); ++index) {
                    strokes::Stroke stroke;
                    stroke.worth = worths[index];
                    const auto at = static_cast<double>((index * 7) % worths.size());
                    stroke.stretches.push_back({point(at, 0), point(at, 1)});
                    found.push_back(std::move(stroke));
                }
                std::vector<strokes::Stroke*> all;
                for (auto& stroke : found) { all.push_back(&stroke); }
                strokes::shareOut(all, samples);
                std::vector<double> given;
                for (const auto& stroke : found) { given.push_back(stroke.share); }
                return given;
            };
            const auto fits = shares({.3, .2}, 8);
            expect(fits[0] == 1 && fits[1] == 1, "all in full when it all fits");
            const auto over = shares({.1, .3, .2}, 8);
            expect(over[1] > 0 && over[0] == 0, "what is worth least goes first");
            const auto tied = shares(std::vector<double>(1001, .45), 2560);
            const auto full = std::count(tied.begin(), tied.end(), 1.0), none = std::count(tied.begin(), tied.end(), 0.0);
            expect(full > 400 && none > 300 && full + none < 1001, "many worth the same: " + juce::String(static_cast<int>(full)) + " in full, " + juce::String(static_cast<int>(none)) + " not at all");
            // One that alone takes longer than there is, and small ones.
            {
                strokes::Stroke spiral;
                spiral.worth = .45;
                for (int turn = 0; turn < 3000; ++turn) { spiral.stretches.push_back({point(turn, 0), point(turn, turn % 2)}); }
                strokes::Stroke edge;
                edge.worth = .2;
                edge.stretches.push_back({point(0, 0), point(0, 1)});
                auto small1 = edge, small2 = edge;
                small2.stretches.front().from.x = 1;
                strokes::shareOut({&small1, &spiral, &small2}, 100);
                expect(spiral.share == 1 && small1.share > 0 && small2.share > 0, "a long one is drawn, and leaves some of the beam to others");
                auto second = spiral;
                second.worth = .3;
                spiral = edge;
                spiral.worth = .45;
                strokes::shareOut({&spiral, &second, &small1}, 100);
                expect(spiral.share == 1 && second.share == 0 && small1.share > 0, "one that doesn't fit leaves its time to the next");
            }
            const auto justOver = shares(std::vector<double>(641, .45), 2560);
            expect(std::count(justOver.begin(), justOver.end(), 1.0) >= 639, "only just over, only the last goes");

            // A corner: an edge's stays, a pattern's laid on a surface is cut
            // close to it, and takes the beam little longer.
            const auto turning = [&](bool laid) {
                std::vector<strokes::Piece> corner;
                corner.push_back({point(-.5, 0), point(0, 0), {-.5, 0, 1}, {0, 0, 1}});
                corner.push_back({point(0, 0), point(0, .5), {0, 0, 1}, {0, .5, 1}});
                for (auto& piece : corner) { piece.laid = laid; }
                return strokes::join(corner, limits).front();
            };
            const auto edge = turning(false), laid = turning(true);
            expectEquals(static_cast<int>(edge.stretches.size()), 2, "an edge turns at its corner");
            expect(laid.stretches.size() > 2, "a laid line curves round it");
            double furthest = 0;
            for (const auto& stretch : laid.stretches) { furthest = std::max(furthest, std::min(std::abs(static_cast<double>(stretch.from.x)), .5 - std::abs(static_cast<double>(stretch.from.x)))); }
            expect(furthest < .03, "and only near it");
            expect(laid.samples() < edge.samples() + 2, "for few more samples");
        }

        beginTest("A dense scene fits the beam");
        {
            auto scene = sceneOf({}, 1);
            for (int ball = 0; ball < 12; ++ball) {
                scene.objects.push_back(object("Ball " + juce::String(ball), ballMesh(40, .3)));
                scene.objects.back().places = {Place {{1, 0, 0, (ball % 4) * 2.0, 0, 1, 0, (ball / 4) * 2.0, 0, 0, 1, 0}}};
            }
            const auto built = build(scene);
            motion::Project project;
            motion::Id next = 100;
            motion::scene3d::addTo(project, built, 0, [&next] { return next++; });
            project.duration = 1;
            const motion::PreparedComposition prepared(project);
            motion::hidden::Workspace workspace;
            const auto frame = motion::hidden::cull(prepared, 0, workspace);
            std::int64_t needed = 0;
            for (std::size_t clip = 0; clip < prepared.clips.size(); ++clip) {
                const auto* drawing = frame->drawing(clip);
                needed += drawing != nullptr ? drawing->minimumTraversalSamples() : 0;
            }
            const auto cycle = prepared.sampleRate / prepared.beamRate;
            expect(needed > 0 && static_cast<double>(needed) <= cycle, juce::String(static_cast<int>(needed)) + " samples of " + juce::String(cycle));
        }
    }

private:
    static juce::File fixture(const char* name) { return repositoryRoot().getChildFile("tests/motion/scenes3d").getChildFile(name); }
    static juce::Result open(const juce::File& file, Scene& scene) { return file.hasFileExtension("fbx") ? motion::scene3d::readFbx(file, scene) : motion::scene3d::SceneFile::read(file, scene); }

    static Mesh boxMesh(float size) {
        Mesh mesh;
        for (int corner = 0; corner < 8; ++corner) { mesh.points.push_back({(corner & 1) != 0 ? size : -size, (corner & 2) != 0 ? size : -size, (corner & 4) != 0 ? size : -size}); }
        mesh.triangles = {{0, 2, 1}, {1, 2, 3}, {4, 5, 6}, {5, 7, 6}, {0, 1, 4}, {1, 5, 4}, {2, 6, 3}, {3, 6, 7}, {0, 4, 2}, {2, 4, 6}, {1, 3, 5}, {3, 7, 5}};
        return mesh;
    }
    static bool pole(int ring, int rings) { return ring == 0 || ring == rings; }
    // A ball of `rings` rings, each point in or out by up to `rough`.
    static Mesh ballMesh(int rings, double rough) {
        Mesh mesh;
        juce::Random random(7);
        const auto across = rings * 2;
        for (int ring = 0; ring <= rings; ++ring) {
            for (int step = 0; step < across; ++step) {
                const auto down = pole(ring, rings) ? 0.0 : ring * std::numbers::pi / rings, round = step * 2 * std::numbers::pi / across;
                const auto out = 1 + (pole(ring, rings) ? 0 : (random.nextDouble() * 2 - 1) * rough);
                mesh.points.push_back({static_cast<float>(std::sin(down) * std::cos(round) * out), static_cast<float>(ring == rings ? -1 : std::cos(down) * out), static_cast<float>(std::sin(down) * std::sin(round) * out)});
            }
        }
        const auto at = [across](int ring, int step) { return static_cast<std::uint32_t>(ring * across + step % across); };
        for (int ring = 0; ring < rings; ++ring) {
            for (int step = 0; step < across; ++step) {
                if (ring > 0) { mesh.triangles.push_back({at(ring, step), at(ring, step + 1), at(ring + 1, step)}); }
                if (ring < rings - 1) { mesh.triangles.push_back({at(ring, step + 1), at(ring + 1, step + 1), at(ring + 1, step)}); }
            }
        }
        return mesh;
    }
    static motion::scene3d::Object object(const juce::String& name, Mesh mesh) {
        motion::scene3d::Object made;
        made.name = name;
        made.places = {Place {}};
        made.shown = {0};
        made.meshCount = 1;
        made.mesh = [held = std::make_shared<const Mesh>(std::move(mesh))](std::size_t, Mesh& into) {
            into = *held;
            return juce::Result::ok();
        };
        return made;
    }
    static Scene sceneOf(std::vector<motion::scene3d::Object> objects, int frames) {
        Scene scene;
        scene.frameRate = 24;
        scene.frames = frames;
        scene.objects = std::move(objects);
        return scene;
    }
    // Turned about y, then moved.
    static Place turned(double angle, motion::Vec3 to) {
        const auto c = std::cos(angle), s = std::sin(angle);
        return Place {{c, 0, s, to.x, 0, 1, 0, to.y, -s, 0, c, to.z}};
    }
    motion::scene3d::BuiltScene build(const Scene& scene, const std::optional<motion::SceneFrame>& frame = std::nullopt) {
        motion::scene3d::BuiltScene built;
        const auto result = motion::scene3d::build(scene, "Scene", built, nullptr, nullptr, frame);
        expect(result.wasOk(), result.getErrorMessage());
        return built;
    }
    // Whether each of an object's corners is one of the file's, where it has it.
    static bool sits(const motion::scene3d::BuiltObject& made, const Mesh& mesh, const Place& place, const motion::SceneFrame& frame, double within) {
        const auto& vertices = made.asset->source->drawingAt(0)->faces().vertices;
        const auto offset = [&](const char* property) { return made.properties.at(property).base; };
        for (const auto& vertex : vertices) {
            const motion::Vec3 at {vertex.x + offset("position.x"), vertex.y + offset("position.y"), vertex.z + offset("position.z")};
            auto nearest = 1.0e9;
            for (const auto& point : mesh.points) {
                const auto from = (motion::scene3d::moved(place, motion::meshanimation::at(point)) - motion::Vec3 {frame.x, frame.y, frame.z}) * frame.unit;
                nearest = std::min(nearest, (from - at).length());
            }
            if (nearest > within) { return false; }
        }
        return !vertices.empty();
    }
    // Cut short, a few bytes changed, a run of it zeroed, or a part repeated.
    static void damage(juce::MemoryBlock& data, juce::Random& random, int attempt) {
        const auto size = static_cast<int>(data.getSize());
        auto* bytes = static_cast<char*>(data.getData());
        switch (attempt % 4) {
            case 0: data.setSize(static_cast<std::size_t>(random.nextInt(size))); break;
            case 1:
                for (int change = 0; change < 1 + attempt / 40; ++change) { bytes[random.nextInt(size)] = static_cast<char>(random.nextInt(256)); }
                break;
            case 2: {
                const auto from = random.nextInt(size), length = std::min(size - from, 1 + random.nextInt(64));
                std::fill(bytes + from, bytes + from + length, attempt % 8 == 2 ? '\0' : '\xff');
                break;
            }
            default: {
                const auto from = random.nextInt(size), to = random.nextInt(size), length = std::min({size - from, size - to, 1 + random.nextInt(256)});
                std::memmove(bytes + to, bytes + from, static_cast<std::size_t>(length));
            }
        }
    }
};

static MotionSceneImportTest motionSceneImportTest;
