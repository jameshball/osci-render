#include <JuceHeader.h>
#include "../Source/motion/model/Document.h"
#include "../Source/motion/import/SourceDecoding.h"
#include "../Source/motion/render/CompositionRenderer.h"

class MotionCameraRigTest : public juce::UnitTest {
public:
    MotionCameraRigTest() : juce::UnitTest("Motion camera track, look-at and parenting", "Motion") {}

    struct Fixture {
        juce::UndoManager undo;
        motion::Document document{undo};
        motion::Id clip = 0, group = 0, first = 0, second = 0;
        void initialise() {
            auto asset = std::make_shared<motion::Asset>();
            asset->id = document.newId(); asset->name = "point.obj"; asset->extension = ".obj";
            const juce::String obj("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
            asset->data.append(obj.toRawUTF8(), obj.getNumBytesAsUTF8());
            motion::decodeAsset(*asset);
            auto item = motion::Document::makeClip(document.newId(), *asset, 0);
            item.duration = 10;
            item.properties["position.x"].base = 2;
            clip = item.id;
            motion::Group parent;
            parent.id = group = document.newId();
            parent.properties["position.x"].base = 1;
            motion::Track track;
            track.id = document.newId(); track.name = "Object"; track.insert(item, motion::Tempo(120));
            motion::Camera a, b;
            a.id = first = document.newId(); a.name = "Front";
            b.id = second = document.newId(); b.name = "Side";
            motion::Project project;
            project.duration = 10; project.assets = {asset}; project.tracks = {track}; project.groups = {parent}; project.cameras = {a, b};
            document.reset(std::move(project));
        }
        motion::PreparedComposition prepare() const { return motion::PreparedComposition(document.project(), 48000, nullptr, motion::CompositionPurpose::editorGeometry); }
    };

    void runTest() override {
        beginTest("A camera aimed at an object centres it, with Z rotation as roll");
        {
            Fixture f; f.initialise();
            expect(f.document.setCameraRig(f.first, f.clip, 0).wasOk());
            auto composition = f.prepare();
            const auto centre = composition.projectPoint({2, 0, 0}, 1);
            expectWithinAbsoluteError(centre.x, 0.0f, 1.0e-5f);
            expectWithinAbsoluteError(centre.y, 0.0f, 1.0e-5f);
            const auto above = composition.projectPoint({2, 0.5f, 0}, 1);
            expect(above.y > 0.05f && std::abs(above.x) < 1.0e-4f);
            f.document.edit("Roll", [&](motion::Project& project) { project.cameras[0].properties["rotation.z"].base = 90; });
            auto rolled = f.prepare();
            const auto turned = rolled.projectPoint({2, 0.5f, 0}, 1);
            expect(std::abs(turned.x) > 0.05f && std::abs(turned.y) < 1.0e-4f, "roll turns the image about the view axis");
        }
        beginTest("A parented camera moves with its group");
        {
            Fixture f; f.initialise();
            const auto free = f.prepare().projectPoint({0, 0, 0}, 1);
            expectWithinAbsoluteError(free.x, 0.0f, 1.0e-6f);
            expect(f.document.setCameraRig(f.first, 0, f.group).wasOk());
            const auto carried = f.prepare().projectPoint({0, 0, 0}, 1);
            // Moving the camera 1 unit right shifts the world origin left.
            expect(carried.x < -0.05f);
            f.document.edit("Move camera", [&](motion::Project& project) { project.cameras[0].properties["position.x"].base = 1; });
            f.document.setCameraRig(f.first, 0, 0);
            const auto equivalent = f.prepare().projectPoint({0, 0, 0}, 1);
            f.document.edit("Reset camera", [&](motion::Project& project) { project.cameras[0].properties["position.x"].base = 0; });
            expectWithinAbsoluteError(carried.x, equivalent.x, 1.0e-5f);
            expect(f.document.setCameraRig(f.first, 0, f.clip).failed(), "only groups can parent a camera");
        }
        beginTest("Orbit turns a camera round what it looks at");
        {
            Fixture f; f.initialise();
            expect(f.document.setCameraRig(f.first, f.clip, 0).wasOk());
            // From (0, 0, 4), half way to the object at (2, 0, 0) is on the view's axis.
            const auto before = f.prepare().projectPoint({1, 0, 2}, 1);
            expectWithinAbsoluteError(before.x, 0.0f, 1.0e-5f);
            f.document.edit("Orbit", [&](motion::Project& project) { project.cameras[0].properties["orbit"].base = 90; });
            auto turned = f.prepare();
            // A quarter turn round the object puts the camera at (6, 0, 2).
            const auto between = turned.projectPoint({4, 0, 1}, 1);
            expectWithinAbsoluteError(between.x, 0.0f, 1.0e-5f);
            expectWithinAbsoluteError(between.y, 0.0f, 1.0e-5f);
            const auto object = turned.projectPoint({2, 0, 0}, 1);
            expectWithinAbsoluteError(object.x, 0.0f, 1.0e-5f);
            expect(std::abs(turned.projectPoint({1, 0, 2}, 1).x) > 0.05f, "the old view's axis is off centre");
            // Without Look at there is nothing to go round.
            expect(f.document.setCameraRig(f.first, 0, 0).wasOk());
            const auto free = f.prepare().projectPoint({0, 0, 0}, 1);
            expectWithinAbsoluteError(free.x, 0.0f, 1.0e-6f);
        }
        beginTest("Orbiting adds a saw on the camera's Orbit, and stopping takes it away");
        {
            Fixture f; f.initialise();
            motion::Id modulator = 0;
            expect(f.document.orbitCamera(f.first, 16, 0.5, modulator).failed(), "a camera that looks at nothing can't orbit");
            expect(f.document.setCameraRig(f.first, f.clip, 0).wasOk());
            const auto groups = f.document.project().groups.size();
            expect(f.document.orbitCamera(f.first, 16, 0.5, modulator).wasOk());
            const auto& project = f.document.project();
            expectEquals(project.groups.size(), groups, "no group is made");
            expectEquals(static_cast<int>(project.modulators.size()), 1);
            expect(project.modulators[0].id == modulator && project.modulators[0].name == "Orbit" && project.modulators[0].shape.waveform == motion::ModulationWaveform::saw);
            expectEquals(static_cast<int>(project.routes.size()), 1);
            expect(project.routes[0].target == f.first && project.routes[0].property == "orbit" && project.routes[0].amount == 180.0);
            expect(motion::Document::orbits(project, f.first) && !motion::Document::orbits(project, f.second));
            expect(f.document.orbitCamera(f.first, 16, 0.5, modulator).failed(), "one orbit at a time");
            // Turning, it still looks straight at what it circles.
            const auto at = f.prepare().projectPoint({2, 0, 0}, 3);
            expectWithinAbsoluteError(at.x, 0.0f, 1.0e-5f);
            expect(f.document.stopOrbit(f.first).wasOk());
            expect(f.document.project().routes.empty() && f.document.project().modulators.empty());
            expect(f.document.stopOrbit(f.first).failed());
            // A modulator that drives something else as well stays.
            expect(f.document.orbitCamera(f.first, 16, 0.5, modulator).wasOk());
            motion::Id other = 0;
            expect(f.document.addRoute({0, modulator, f.clip, "rotation.z", 45.0, motion::ModulationMode::add}, other).wasOk());
            expect(f.document.stopOrbit(f.first).wasOk());
            expectEquals(static_cast<int>(f.document.project().modulators.size()), 1);
            expectEquals(static_cast<int>(f.document.project().routes.size()), 1);
        }
        beginTest("Camera cuts split, move, trim, change camera and delete without overlap");
        {
            Fixture f; f.initialise();
            motion::Id cut = 0, later = 0;
            expect(f.document.cutToCamera(f.second, 2, cut).wasOk());
            expect(f.document.cutToCamera(f.first, 6, later).wasOk());
            const auto& cuts = f.document.project().cameraCuts;
            expectEquals(static_cast<int>(cuts.size()), 2);
            expect(cuts[0].start == 2 && cuts[0].end() == 6 && cuts[1].start == 6 && cuts[1].end() == 10);
            expect(f.document.setCutRange(cut, 1, 6.5).failed(), "cuts cannot overlap");
            expect(f.document.setCutRange(cut, 1, 5).wasOk());
            expect(f.document.project().cameraCuts[0].start == 1 && f.document.project().cameraCuts[0].end() == 5);
            expect(f.document.setCutRange(cut, 1, 1.01).failed(), "at least one frame");
            expect(f.document.setCutCamera(cut, f.first).wasOk());
            expect(f.document.project().cameraCuts[0].camera == f.first);
            expect(f.document.removeCut(later).wasOk());
            expectEquals(static_cast<int>(f.document.project().cameraCuts.size()), 1);
            expect(f.undo.undo());
            expectEquals(static_cast<int>(f.document.project().cameraCuts.size()), 2);
        }
        beginTest("Adding a camera frames like the shot it takes over, as one undo step");
        {
            Fixture f; f.initialise();
            f.document.edit("Frame side", [&](motion::Project& project) {
                project.cameras[1].properties["position.x"].base = .5;
                project.cameras[1].properties["fov"].base = 40;
            });
            motion::Id cut = 0;
            expect(f.document.cutToCamera(f.second, 2, cut).wasOk());
            const auto before = f.prepare().projectPoint({.3f, .2f, 0}, 4);
            motion::Id added = 0;
            expect(f.document.addCamera(4, added).wasOk());
            const auto& project = f.document.project();
            expectEquals(static_cast<int>(project.cameras.size()), 3);
            expect(project.cameras.back().id == added && project.cameras.back().name == "Camera 3");
            // The new camera takes over from the playhead to the end of the shot.
            expect(project.cameraCuts.back().camera == added && project.cameraCuts.back().start == 4 && project.cameraCuts.back().end() == 10);
            expect(project.cameraCuts.front().end() == 4);
            const auto after = f.prepare().projectPoint({.3f, .2f, 0}, 4);
            expectWithinAbsoluteError(after.x, before.x, 1.0e-5f);
            expectWithinAbsoluteError(after.y, before.y, 1.0e-5f);
            expect(f.undo.undo());
            expectEquals(static_cast<int>(f.document.project().cameras.size()), 2);
            expectEquals(static_cast<int>(f.document.project().cameraCuts.size()), 1);
        }
        beginTest("The first camera becomes the default view; deleting one removes its cuts");
        {
            juce::UndoManager undo;
            motion::Document document(undo);
            motion::Project project;
            project.duration = 10;
            document.reset(std::move(project));
            motion::Id first = 0, second = 0;
            expect(document.addCamera(3, first).wasOk());
            expect(document.project().cameraCuts.empty(), "the first camera needs no cut");
            expect(document.addCamera(5, second).wasOk());
            expectEquals(static_cast<int>(document.project().cameraCuts.size()), 1);
            expect(document.removeCamera(second).wasOk());
            expect(document.project().cameraCuts.empty() && document.project().cameras.size() == 1);
            expect(document.removeCamera(second).failed());
            expect(document.removeCamera(first).failed(), "the last camera stays");
            expect(document.addCamera(11, second).failed(), "cameras are added inside the project");
        }
        beginTest("Targets and parents save, reload, and are cleared with their objects");
        {
            Fixture f; f.initialise();
            expect(f.document.setCameraRig(f.first, f.clip, f.group).wasOk());
            motion::Project loaded;
            const auto result = motion::Document::prepareLoad(f.document.save(), loaded);
            expect(result.wasOk(), result.getErrorMessage());
            expect(loaded.cameras[0].target == f.clip && loaded.cameras[0].parent == f.group);
            expect(f.document.removeClips({f.clip}).wasOk());
            expect(f.document.project().cameras[0].target == 0 && f.document.project().cameras[0].parent == f.group);
            f.document.edit("Remove group", [&](motion::Project& project) { project.groups.clear(); });
            expect(f.document.project().cameras[0].parent == 0);
            auto broken = f.document.save();
            broken.getChildByName("camera")->setAttribute("target", "987654");
            motion::LoadNotes notes;
            expect(motion::Document::prepareLoad(broken, loaded, nullptr, &notes).wasOk() && !notes.empty());
            expect(loaded.cameras[0].target == 0, "a camera aimed at something missing looks ahead");
        }
    }
};

static MotionCameraRigTest motionCameraRigTest;
