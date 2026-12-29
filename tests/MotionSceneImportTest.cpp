#include <JuceHeader.h>
#include <mutex>
#include <set>
#include "../Source/motion/import/FbxReader.h"
#include "../Source/motion/import/MeshAnimation.h"
#include "../Source/motion/import/MeshSimplifier.h"
#include "../Source/motion/import/SceneBuilder.h"
#include "../Source/motion/import/SceneFile.h"
#include "../Source/motion/import/SceneKeys.h"
#include "../Source/motion/import/SceneReader.h"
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
            for (const auto* name : {"cuts.osciscene", "changing.osciscene", "toy.fbx", "character.glb", "tetrahedron.stl", "text.stl", "skinned.gltf"}) {
                juce::MemoryBlock file;
                if (juce::String(name) == "tetrahedron.stl") {
                    file = facetsOf(tetrahedron());
                } else if (juce::String(name) == "text.stl") {
                    file = blockOf(textOf(tetrahedron(), "Part"));
                } else if (juce::String(name) == "skinned.gltf") {
                    file = blockOf(skinnedGltf());
                } else {
                    expect(fixture(name).loadFileAsData(file));
                }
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

        beginTest("What has no animation shows for as long as there's room, and still does once updated");
        {
            auto scene = sceneOf({object("Model", boxMesh(1))}, 1);
            motion::scene3d::Camera camera;
            camera.name = "Camera";
            camera.places = {Place {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 8}}};
            camera.fieldOfView = {40};
            camera.width = {0};
            scene.cameras = {camera};
            scene.camera = 0;
            auto built = build(scene);
            built.file = "/scenes/file";
            for (const auto& [length, at, expected] : {std::tuple {12.0, 0.0, 12.0}, std::tuple {12.0, 4.0, 8.0}, std::tuple {4.0, 4.0, 5.0}}) {
                motion::Project project;
                project.duration = length;
                motion::Id next = 100;
                const auto newId = [&next] { return next++; };
                const auto group = motion::scene3d::addTo(project, built, at, newId);
                const auto clip = [&] { return project.tracks[0].clips[0]; };
                expectWithinAbsoluteError(clip().duration, expected, 1.0e-9);
                expectWithinAbsoluteError(project.duration, std::max(length, at + expected), 1.0e-9);
                expectWithinAbsoluteError(project.cameraCuts.back().end(), at + expected, 1.0e-9, "seen by its camera all the while");
                motion::Project opened;
                expect(motion::Document::prepareLoad(motion::Document::save(project), opened).wasOk());
                const auto result = motion::scene3d::update(opened, group, build(scene, built.frame), newId);
                expect(result.kept.isEmpty() && !result.keptCuts);
                expectWithinAbsoluteError(opened.tracks[0].clips[0].duration, expected, 1.0e-9);
                expectWithinAbsoluteError(opened.duration, project.duration, 1.0e-9);
            }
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

        beginTest("STL: one still object, y up, in every way they are written");
        {
            const auto mesh = tetrahedron();
            // Some programs start one that isn't text with "solid" as well.
            auto solid = facetsOf(mesh);
            std::memcpy(solid.getData(), "solid facet normal\n", 19);
            // An empty facet, and bytes past the last.
            auto longer = facetsOf(mesh);
            longer.append("extra", 5);
            const auto windows = textOf(mesh, "Part").replace("\n", "\r\n");
            const auto shouted = textOf(mesh, "Part").toUpperCase();
            // Next to nothing, as some programs write nothing.
            const auto tiny = textOf(mesh, "Part").replace("normal 0 0 0", "normal -5.670684515957532e-45 nan 1").replace("vertex 0 ", "vertex -1.5e-45 ");
            const auto parts = textOf(mesh, "One part") + textOf(mesh, "Another");
            const std::vector<std::pair<const char*, juce::MemoryBlock>> files {{"not text", facetsOf(mesh)}, {"says solid", solid}, {"longer", longer},
                {"text", blockOf(textOf(mesh, "Part"))}, {"Windows", blockOf(windows)}, {"capitals", blockOf(shouted)}, {"next to nothing", blockOf(tiny)}, {"two parts", blockOf(parts)}};
            for (const auto& [name, data] : files) {
                const auto folder = juce::File::createTempFile("stl");
                folder.createDirectory();
                const auto file = folder.getChildFile("My model.STL");
                file.replaceWithData(data.getData(), data.getSize());
                Scene scene;
                expect(motion::scene3d::isScene(file) && !motion::scene3d::needsBlender(file));
                const auto read = open(file, scene);
                folder.deleteRecursively();
                expect(read.wasOk(), juce::String(name) + ": " + read.getErrorMessage());
                if (read.failed()) { continue; }
                expectEquals(scene.objects[0].name, juce::String("My model"));
                Mesh had;
                expect(scene.objects[0].mesh(0, had).wasOk());
                expectEquals(static_cast<int>(had.triangles.size()), juce::String(name) == "two parts" ? 8 : 4, name);
                // The one corner that is up in z, and only that, is up in y.
                expectEquals(static_cast<int>(std::count(had.points.begin(), had.points.end(), std::array<float, 3> {0, 3, 0})), juce::String(name) == "two parts" ? 6 : 3, name);
                const auto built = build(scene);
                expectEquals(static_cast<int>(built.objects[0].asset->source->drawingAt(0)->faces().vertices.size()), 4, "corners are joined");
            }
            for (const auto& text : {juce::String(), juce::String("solid nothing\nendsolid nothing\n"), textOf(mesh, "Part").upToLastOccurrenceOf("endfacet", false, false)}) {
                const juce::TemporaryFile temporary(".stl");
                temporary.getFile().replaceWithText(text);
                Scene scene;
                expect(open(temporary.getFile(), scene).failed());
            }
        }

        beginTest("glTF: what is inside what, joints, shapes, keys and cameras");
        {
            const juce::TemporaryFile temporary(".gltf");
            temporary.getFile().replaceWithText(skinnedGltf());
            Scene scene;
            expect(!motion::scene3d::needsBlender(temporary.getFile()));
            const auto read = open(temporary.getFile(), scene);
            expect(read.wasOk(), read.getErrorMessage());
            // A key a second says nothing of frames.
            expectEquals(scene.frameRate, 30.0);
            expectEquals(scene.frames, 31);
            expectEquals(static_cast<int>(scene.objects.size()), 2);
            const auto called = [&](const char* name) -> const motion::scene3d::Object& {
                return *std::find_if(scene.objects.begin(), scene.objects.end(), [name](const auto& object) { return object.name == name; });
            };
            // Twice the size inside something that goes from 0 to 4 along x.
            const auto& child = called("Child");
            expectEquals(static_cast<int>(child.places.size()), 31);
            expectEquals(static_cast<int>(child.meshCount), 31, "its shape changes on every frame");
            expect(near3(motion::scene3d::moved(child.places[15], {1, 0, 0}), {4, 1, 0}));
            expectWithinAbsoluteError(child.colour[0], .25f, 1.0e-6f);
            Mesh halfway;
            expect(child.mesh(15, halfway).wasOk());
            expect(near3(motion::meshanimation::at(halfway.points[2]), {0, 1.5, 0}), "half of a shape that moves it by one");
            // Its joint turns a quarter about z in a second, at (1, 0, 0).
            const auto& skinned = called("Skinned");
            expectEquals(static_cast<int>(skinned.places.size()), 1, "it follows its joints, not its node");
            Mesh bent;
            expect(skinned.mesh(30, bent).wasOk());
            expect(near3(motion::meshanimation::at(bent.points[0]), {1, -1, 0}));
            expect(skinned.mesh(15, bent).wasOk());
            expect(near3(motion::meshanimation::at(bent.points[0]), {1 - std::sqrt(.5), -std::sqrt(.5), 0}), "an eighth, halfway");
            expectEquals(static_cast<int>(scene.cameras.size()), 1);
            expectWithinAbsoluteError(scene.cameras[0].fieldOfView[0], juce::radiansToDegrees(2 * std::atan(std::tan(.5) * 2)), 1.0e-4);
            juce::ignoreUnused(build(scene));
        }

        beginTest("GLB: a character as Blender writes it, and what can't be read says why");
        {
            Scene scene;
            const auto read = open(fixture("character.glb"), scene);
            expect(read.wasOk(), read.getErrorMessage());
            expect(!motion::scene3d::needsBlender(fixture("character.glb")));
            expectEquals(scene.frameRate, 30.0, "a key for each of its frames");
            expectEquals(scene.frames, 60);
            expect(std::any_of(scene.objects.begin(), scene.objects.end(), [](const auto& object) { return object.meshCount > 1; }));
            juce::ignoreUnused(build(scene));
            const auto says = [&](const juce::String& text, const char* expected, bool blender) {
                const juce::TemporaryFile temporary(".gltf");
                temporary.getFile().replaceWithText(text);
                Scene none;
                const auto result = open(temporary.getFile(), none);
                expect(result.getErrorMessage().contains(expected), result.getErrorMessage());
                expect(motion::scene3d::needsBlender(temporary.getFile()) == blender, expected);
            };
            says(skinnedGltf().replace("\"asset\"", "\"extensionsRequired\": [\"KHR_draco_mesh_compression\"], \"asset\""), "only Blender", true);
            says(skinnedGltf().replace("data:application/octet-stream;base64,", "elsewhere/"), ".bin", false);
            says("{\"asset\": {\"version\": \"1.0\"}}", "old kind", false);
            says("{\"asset\": {\"version\": \"2.0\"}}", "no meshes", false);
            says("Not one", "damaged", false);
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
    static juce::Result open(const juce::File& file, Scene& scene) { return motion::scene3d::readAlone(file, scene); }

    static bool near3(motion::Vec3 one, motion::Vec3 other) { return (one - other).length() < 1.0e-4; }
    static juce::MemoryBlock blockOf(const juce::String& text) { return {text.toRawUTF8(), text.getNumBytesAsUTF8()}; }
    // Z up, as these files are.
    static Mesh tetrahedron() { return {{{0, 0, 0}, {1, 0, 0}, {0, 2, 0}, {0, 0, 3}}, {{0, 2, 1}, {0, 1, 3}, {1, 2, 3}, {2, 0, 3}}, {}}; }
    static juce::MemoryBlock facetsOf(const Mesh& mesh) {
        juce::MemoryOutputStream data;
        data.writeRepeatedByte(0, 80);
        data.writeInt(static_cast<int>(mesh.triangles.size()));
        for (const auto& triangle : mesh.triangles) {
            data.writeRepeatedByte(0, 12);
            for (const auto corner : triangle) {
                for (const auto value : mesh.points[corner]) { data.writeFloat(value); }
            }
            data.writeShort(0);
        }
        return data.getMemoryBlock();
    }
    static juce::String textOf(const Mesh& mesh, const char* name) {
        juce::String text;
        text << "solid " << name << "\n";
        for (const auto& triangle : mesh.triangles) {
            text << "  facet normal 0 0 0\n    outer loop\n";
            for (const auto corner : triangle) { text << "      vertex " << mesh.points[corner][0] << " " << mesh.points[corner][1] << "e+00 " << mesh.points[corner][2] << "\n"; }
            text << "    endloop\n  endfacet\n";
        }
        return text << "endsolid " << name << "\n";
    }
    // A triangle inside something that moves, which changes shape; another
    // that follows a joint; and a camera.
    static juce::String skinnedGltf() {
        juce::MemoryOutputStream data;
        juce::String views, accessors;
        auto count = 0;
        const auto add = [&](const std::vector<float>& values, const char* type, int width, bool whole = false) {
            const auto from = data.getDataSize();
            for (const auto value : values) {
                if (whole) { data.writeByte(static_cast<char>(value)); } else { data.writeFloat(value); }
            }
            views << (views.isEmpty() ? "" : ", ") << "{\"buffer\": 0, \"byteOffset\": " << static_cast<int>(from) << ", \"byteLength\": " << static_cast<int>(data.getDataSize() - from) << "}";
            accessors << (accessors.isEmpty() ? "" : ", ") << "{\"bufferView\": " << count++ << ", \"componentType\": " << (whole ? 5121 : 5126) << ", \"count\": " << static_cast<int>(values.size()) / width << ", \"type\": \"" << type << "\"}";
        };
        const auto half = static_cast<float>(std::sqrt(.5));
        add({0, 0, 0, 1, 0, 0, 0, 1, 0}, "VEC3", 3);                                         // 0: points
        add({0, 0, 0, 0, 0, 0, 0, 1, 0}, "VEC3", 3);                                         // 1: a shape
        add({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, "VEC4", 4, true);                          // 2: joints
        add({1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, "VEC4", 4);                                // 3: weights
        add({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -1, 0, 0, 1}, "MAT4", 16);                  // 4: bound at (1, 0, 0)
        add({0, 1}, "SCALAR", 1);                                                            // 5: times
        add({0, 0, 0, 4, 0, 0}, "VEC3", 3);                                                  // 6: along x
        add({0, 0, 0, 1, 0, 0, half, half}, "VEC4", 4);                                      // 7: a quarter turn
        add({0, 1}, "SCALAR", 1);                                                            // 8: how much of the shape
        juce::String text;
        text << R"({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0, 2, 3, 4]}],
            "nodes": [{"name": "Parent", "children": [1]}, {"name": "Child", "mesh": 0, "scale": [2, 2, 2], "translation": [0, 1, 0]},
                {"name": "Joint", "translation": [1, 0, 0]}, {"name": "Skinned", "mesh": 1, "skin": 0, "translation": [50, 0, 0]}, {"name": "Eye", "camera": 0, "translation": [0, 0, 10]}],
            "cameras": [{"type": "perspective", "perspective": {"yfov": 1, "aspectRatio": 2, "znear": 0.1}}],
            "materials": [{"pbrMetallicRoughness": {"baseColorFactor": [0.25, 0.5, 1, 1]}}],
            "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "targets": [{"POSITION": 1}], "material": 0}]}, {"primitives": [{"attributes": {"POSITION": 0, "JOINTS_0": 2, "WEIGHTS_0": 3}}]}],
            "skins": [{"joints": [2], "inverseBindMatrices": 4}],
            "animations": [{"samplers": [{"input": 5, "output": 6}, {"input": 5, "output": 7}, {"input": 5, "output": 8}],
                "channels": [{"sampler": 0, "target": {"node": 0, "path": "translation"}}, {"sampler": 1, "target": {"node": 2, "path": "rotation"}}, {"sampler": 2, "target": {"node": 1, "path": "weights"}}]}],
            "accessors": [)" << accessors << "], \"bufferViews\": [" << views << "], \"buffers\": [{\"byteLength\": " << static_cast<int>(data.getDataSize())
             << ", \"uri\": \"data:application/octet-stream;base64," << juce::Base64::toBase64(data.getData(), data.getDataSize()) << "\"}]}";
        return text;
    }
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
