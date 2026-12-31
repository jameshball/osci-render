#include "MotionEditor.h"

#include "import/SceneBuilder.h"
#include "import/SceneReader.h"
#include "ui/NeedsBlenderSheet.h"
#include <numeric>
#include <set>

// Bringing 3D scenes in, and up to date with their files.

namespace {
constexpr const char* blenderSetting = "blenderProgram";

juce::String counted(std::size_t count, const juce::String& one, const juce::String& many) { return count == 1 ? "1 " + one : juce::String(static_cast<int>(count)) + " " + many; }

// "A", "A and B", or "A, B and 3 others".
juce::String listed(juce::StringArray names) {
    names.removeDuplicates(false);
    if (names.size() > 3) {
        const auto others = names.size() - 2;
        names.removeRange(2, others);
        return names.joinIntoString(", ") + " and " + juce::String(others) + " others";
    }
    if (names.size() < 2) { return names.joinIntoString({}); }
    const auto last = names[names.size() - 1];
    names.remove(names.size() - 1);
    return names.joinIntoString(", ") + " and " + last;
}

// What of a scene was too much to bring.
juce::String shortOf(const motion::scene3d::BuiltScene& built) {
    juce::String said;
    if (!built.tooLarge.isEmpty()) { said << " Left out " << listed(built.tooLarge) << ": too detailed to keep in a project."; }
    if (!built.limited.isEmpty()) { said << " " << listed(built.limited) << (built.limited.size() == 1 ? " scatters" : " scatter") << " too many copies to bring them all."; }
    return said;
}

juce::String imported(const motion::scene3d::BuiltScene& built) {
    auto said = "Imported " + counted(built.objects.size(), "object", "objects");
    if (!built.cameras.empty()) { said << " and " << (built.cameras.size() == 1 ? juce::String("a camera") : juce::String(static_cast<int>(built.cameras.size())) + " cameras"); }
    said << ".";
    if (!built.leftOut.isEmpty()) { said << " Left out " << listed(built.leftOut) << ", which only cut them to the camera's view."; }
    return said + shortOf(built);
}

juce::String updated(const juce::File& file, const motion::scene3d::BuiltScene& built, const motion::scene3d::Updated& result) {
    auto said = "Updated from " + file.getFileName() + ".";
    if (!result.added.isEmpty()) { said << " New: " << listed(result.added) << "."; }
    if (!result.kept.isEmpty()) { said << " " << listed(result.kept) << (result.kept.size() == 1 ? " keeps" : " keep") << " the motion you gave " << (result.kept.size() == 1 ? "it." : "them."); }
    if (!result.missing.isEmpty()) { said << " No longer in the file: " << listed(result.missing) << "."; }
    if (result.keptCuts) { said << " The camera cuts you changed stay as they are."; }
    return said + shortOf(built);
}
}

// What a message about where a scene's file is, or its changes, is about.
static juce::String sceneAt(motion::Id group) { return "scene " + juce::String(group); }

// Reads a 3D scene and adds it from `time`, or brings `group`, the scene it
// was before, up to date with it.
void MotionEditor::importScene(const juce::File& file, double time, motion::Id group) {
    std::optional<juce::File> program;
    if (motion::scene3d::needsBlender(file)) {
        const auto known = processor.globalSettings.getString(blenderSetting);
        program = motion::blender::find(juce::File::isAbsolutePath(known) ? juce::File(known) : juce::File());
        if (!program.has_value()) {
            askForBlender(file, time, group);
            return;
        }
        if (program->getFullPathName() != known) {
            processor.globalSettings.set(blenderSetting, program->getFullPathName());
            processor.globalSettings.save();
        }
    }
    statusBar.clearNotice();
    messages.settle(importing(file));
    std::optional<motion::SceneFrame> frame;
    if (group != 0) {
        const auto* existing = motion::findGroup(processor.document.project(), group);
        if (existing == nullptr || !existing->scene) { return; }
        frame = existing->scene.frame;
    }
    auto task = std::make_shared<ImportState>();
    task->name = file.getFileNameWithoutExtension();
    task->scene = true;
    task->slow = program.has_value();
    task->generation = processor.document.generation();
    const auto within = processor.document.editingComposition();
    pendingImports.push_back(task);
    showImportProgress();
    const juce::Component::SafePointer<MotionEditor> owner(this);
    imports.addJob([owner, file, time, group, program, frame, task, within] {
        auto built = std::make_shared<motion::scene3d::BuiltScene>();
        auto result = juce::Result::fail("Import cancelled.");
        const auto modified = file.getLastModificationTime();
        if (!task->cancelled.load()) {
            try {
                const juce::TemporaryFile converted(motion::scene3d::sceneFileExtension);
                motion::scene3d::Scene scene;
                result = motion::scene3d::read(file, program, converted.getFile(), scene, task->cancelled, [&task](int done, int frames) {
                    task->frame.store(done);
                    task->frames.store(frames);
                });
                if (result.wasOk()) {
                    task->building.store(true);
                    result = motion::scene3d::build(scene, file.getFileNameWithoutExtension(), *built, &task->cancelled, &task->progress, frame);
                }
            } catch (const std::bad_alloc&) {
                result = juce::Result::fail("Not enough memory to read this 3D scene. Export fewer frames, or simpler meshes.");
            } catch (const std::exception& error) {
                result = juce::Result::fail("Couldn't read this 3D scene: " + juce::String(error.what()));
            }
        }
        built->file = file.getFullPathName();
        built->modified = modified.toMilliseconds();
        juce::MessageManager::callAsync([owner, file, time, group, task, built, result, within] {
            if (owner == nullptr) { return; }
            owner->importEnded(task);
            owner->showImportProgress();
            auto& document = owner->processor.document;
            if (task->cancelled.load() || document.generation() != task->generation) { return; }
            if (result.failed()) {
                owner->sayNotImported(file, file.getFileName(), result.getErrorMessage());
                return;
            }
            // It goes where it was dropped, not wherever is being worked on now.
            if (document.editingComposition() != within) {
                owner->say(Message::failed("Another composition was opened while " + file.getFileName() + " was being read, so it wasn't added. Add it again where you want it.").named(file.getFileName()).about(importing(file)));
                return;
            }
            // Past this a project may be too large a file to open again.
            const auto held = std::accumulate(document.mainProject().assets.begin(), document.mainProject().assets.end(), std::uint64_t {0}, [](std::uint64_t sum, const auto& asset) { return sum + (asset != nullptr ? asset->data.getSize() : 0); });
            const auto coming = std::accumulate(built->objects.begin(), built->objects.end(), std::uint64_t {0}, [](std::uint64_t sum, const auto& object) { return sum + object.asset->data.getSize(); });
            if (held + coming > (std::uint64_t {1} << 30) * 5 / 4) {
                owner->say(Message::failed(file.getFileName() + " would make this project too large to open again. Simplify its meshes, or start a new project for it.").named(file.getFileName()).about(importing(file)));
                return;
            }
            const auto newId = [&document] { return document.newId(); };
            if (group != 0) {
                if (motion::findGroup(document.project(), group) == nullptr) {
                    owner->say(Message::failed("The scene was removed while its file was being read, so it wasn't updated.").about(importing(file)));
                    return;
                }
                // Sources other compositions have too.
                std::set<motion::Id> elsewhere;
                const auto uses = [&elsewhere](const motion::Composition& other) {
                    for (const auto& track : other.tracks) {
                        for (const auto& clip : track.clips) { elsewhere.insert(clip.asset); }
                    }
                };
                if (within != 0) { uses(document.mainProject()); }
                for (const auto& definition : document.mainProject().definitions) {
                    if (definition->id != within) { uses(*definition); }
                }
                motion::scene3d::Updated changes;
                document.edit("Update 3D scene", [&](motion::Project& project) { changes = motion::scene3d::update(project, group, *built, newId, elsewhere); });
                owner->assetLibrary.refresh();
                owner->select(group);
                owner->statusBar.show(updated(file, *built, changes));
                return;
            }
            motion::Id made = 0;
            document.edit("Import 3D scene", [&](motion::Project& project) { made = motion::scene3d::addTo(project, *built, time, newId); });
            owner->assetLibrary.refresh();
            owner->select(made);
            owner->statusBar.show(imported(*built));
        });
    });
}

void MotionEditor::askForBlender(const juce::File& file, double time, motion::Id group) {
    auto sheet = std::make_unique<MotionNeedsBlenderSheet>(file);
    const juce::Component::SafePointer<MotionEditor> owner(this);
    sheet->onFind = [owner, file, time, group, sheet = juce::Component::SafePointer<MotionNeedsBlenderSheet>(sheet.get())] {
        if (owner == nullptr) { return; }
        // The system's own dialog, which on Windows takes files or folders,
        // not either.
#if JUCE_MAC
        const auto start = juce::File("/Applications");
        const juce::String program;
        const auto folders = juce::FileBrowserComponent::canSelectDirectories;
#elif JUCE_WINDOWS
        const auto start = juce::File::getSpecialLocation(juce::File::globalApplicationsDirectory);
        const juce::String program("blender.exe");
        const auto folders = 0;
#else
        const auto start = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
        const juce::String program("blender");
        const auto folders = 0;
#endif
        owner->chooser = std::make_unique<juce::FileChooser>("Find Blender", start, program);
        owner->chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | folders, [owner, file, time, group, sheet](const juce::FileChooser& chosen) {
            if (owner == nullptr || chosen.getResult() == juce::File()) { return; }
            const auto found = motion::blender::programIn(chosen.getResult());
            if (!found.has_value()) {
                if (sheet != nullptr) { sheet->notBlender(chosen.getResult()); }
                return;
            }
            owner->processor.globalSettings.set(blenderSetting, found->getFullPathName());
            owner->processor.globalSettings.save();
            if (sheet != nullptr) { sheet->close(); }
            owner->importScene(file, time, group);
        });
    };
    motion::ui::Sheet::show(*this, std::move(sheet));
}

// Reads a scene's file again, asking where it went if it isn't there.
void MotionEditor::updateScene(motion::Id group) {
    const auto* found = motion::findGroup(processor.document.project(), group);
    if (found == nullptr || !found->scene) { return; }
    const auto file = juce::File::createFileWithoutCheckingPath(found->scene.file);
    if (!file.existsAsFile()) {
        say(Message::needsYou(file.getFileName() + " isn't where it was.").named(file.getFileName()).about(sceneAt(group)).within(processor.document.editingComposition()).whilst([this, group, file] {
            const auto* scene = motion::findGroup(processor.document.project(), group);
            return scene != nullptr && scene->scene && scene->scene.file == file.getFullPathName() && !file.existsAsFile();
        }).with("Find it...", [owner = juce::Component::SafePointer<MotionEditor>(this), group] {
            if (owner != nullptr) { owner->replaceSceneFile(group); }
        }));
        return;
    }
    if (std::any_of(pendingImports.begin(), pendingImports.end(), [](const auto& task) { return task->scene; })) {
        say(Message::hint("A 3D scene is already being read. Update once it's done."));
        return;
    }
    importScene(file, found->scene.start, group);
}

void MotionEditor::replaceSceneFile(motion::Id group) {
    const auto* found = motion::findGroup(processor.document.project(), group);
    if (found == nullptr || !found->scene) { return; }
    const auto file = juce::File::createFileWithoutCheckingPath(found->scene.file);
    chooser = std::make_unique<juce::FileChooser>("Replace 3D scene file", file.getParentDirectory().isDirectory() ? file.getParentDirectory() : processor.getLastOpenedDirectory(), motion::scene3d::sceneWildcard());
    const juce::Component::SafePointer<MotionEditor> owner(this);
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [owner, group](const juce::FileChooser& chosen) {
        if (owner == nullptr || !chosen.getResult().existsAsFile()) { return; }
        const auto* now = motion::findGroup(owner->processor.document.project(), group);
        if (now == nullptr || !motion::scene3d::isScene(chosen.getResult())) { return; }
        owner->importScene(chosen.getResult(), now->scene.start, group);
    });
}

bool MotionEditor::sceneFileChanged(motion::Id group) const {
    const auto found = sceneFilesSeen.find(group);
    const auto* scene = motion::findGroup(processor.document.project(), group);
    return scene != nullptr && scene->scene && found != sceneFilesSeen.end() && found->second > scene->scene.modified;
}

// Now and then, whether the files of the scenes here have been saved again:
// said once for each time they are.
void MotionEditor::watchSceneFiles() {
    const auto now = juce::Time::getMillisecondCounter();
    if (now - sceneFilesLookedAt < 2000) { return; }
    sceneFilesLookedAt = now;
    std::map<motion::Id, juce::int64> seen;
    std::vector<std::pair<motion::Id, juce::String>> changed;
    for (const auto& group : processor.document.project().groups) {
        if (!group.scene) { continue; }
        const auto file = juce::File::createFileWithoutCheckingPath(group.scene.file);
        const auto modified = file.getLastModificationTime().toMilliseconds();
        seen[group.id] = modified;
        const auto before = sceneFilesSeen.find(group.id);
        const auto known = before != sceneFilesSeen.end() ? std::max<juce::int64>(before->second, group.scene.modified) : group.scene.modified;
        if (modified <= known) { continue; }
        changed.emplace_back(group.id, file.getFileName());
    }
    if (seen == sceneFilesSeen) { return; }
    sceneFilesSeen = std::move(seen);
    for (const auto& [group, name] : changed) {
        say(Message::offer(name + " has changed on disk.").named(name).about(sceneAt(group)).within(processor.document.editingComposition()).whilst([this, group] { return sceneFileChanged(group); })
            .drawn(motion::icons::Icon::box).with("Update", [owner = juce::Component::SafePointer<MotionEditor>(this), group] {
                if (owner != nullptr) { owner->updateScene(group); }
            }));
    }
    sceneFile.refresh();
}

// The strip under the timeline: the source being prepared, and how far it is.
void MotionEditor::showImportProgress() {
    const auto busy = !pendingImports.empty();
    if (expectingImport != busy) {
        // Where files are asked for says nothing while one is on its way.
        expectingImport = busy;
        timeline.setExpecting(busy);
        composition.setExpecting(busy);
        assetLibrary.setExpecting(busy);
    }
    const auto shown = importPatience.update(busy, busy && pendingImports.front()->slow, juce::Time::getMillisecondCounterHiRes());
    if (importStrip.isVisible() != shown) {
        importStrip.setVisible(shown);
        resized();
    }
    if (!busy) {
        importStrip.finished();
        return;
    }
    const auto& task = *pendingImports.front();
    if (task.cancelled.load()) {
        // Stopped for a newer change to the same source: that comes next.
        if (!task.superseded) { importStrip.stopping(); }
        return;
    }
    const auto waiting = static_cast<int>(pendingImports.size()) - 1;
    const auto progress = task.progress.load();
    const auto frame = task.frame.load(), frames = task.frames.load();
    if (!task.scene) {
        importStrip.show(task.name, "Preparing", progress > 0 ? progress : -1, waiting);
    } else if (task.building.load()) {
        // Reading in Blender takes about two thirds of it, when it does.
        const auto from = frames > 0 ? .66 : 0.0;
        importStrip.show(task.name, "Preparing its lines", from + (1 - from) * progress, waiting);
    } else if (frames > 0) {
        importStrip.show(task.name, "Reading frame " + juce::String(frame) + " of " + juce::String(frames), .66 * frame / frames, waiting);
    } else {
        importStrip.show(task.name, "Starting", -1, waiting);
    }
}
