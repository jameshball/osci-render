#include "MotionEditor.h"
#include "import/SceneReader.h"
#include "model/SourceParts.h"
#include "import/SourceDecoding.h"
#include "import/TextLayout.h"
#include "import/TimedTextFiles.h"
#include "live/BlenderCaptureArchive.h"
#include "import/BakedSourceArchive.h"
#include "ui/DrawingEditor.h"
#include "ui/LuaSourceEditor.h"
#include "ui/TextSourceEditor.h"
#include "ui/SvgSequencePanel.h"

namespace {
// A chosen file as it is meant: a typed "~/..." some file dialogs hand back
// under the folder they were in ("/home/me/~/song.wav") is the home folder's.
juce::File chosenFile(const juce::File& file) {
    if (file.existsAsFile()) { return file; }
    const auto path = file.getFullPathName();
    const auto tilde = path.lastIndexOf("/~/");
    if (tilde < 0) { return file; }
    const auto home = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile(path.substring(tilde + 3));
    return home.existsAsFile() ? home : file;
}

// What to say when a chosen path names no file.
juce::String noFileAt(const juce::File& file) {
    return "There's no file at " + file.getFullPathName() + ". Pick it in the list, or check the path.";
}

// A file written for importing or opening, in a folder of its own under the
// temporary folder ("osci-motion drawings"...), so another of the same name,
// written before this one is read, can't replace it. Text is written as it
// is held, as UTF-8.
// Those a day old are read long since, and go when the next is written.
std::optional<juce::File> writeTemporary(const juce::String& purpose, const juce::String& fileName, const void* data, std::size_t size) {
    const auto parent = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("osci-motion " + purpose);
    const auto dayAgo = juce::Time::getCurrentTime() - juce::RelativeTime::days(1);
    for (const auto& old : parent.findChildFiles(juce::File::findDirectories, false)) {
        if (old.getLastModificationTime() < dayAgo) { old.deleteRecursively(); }
    }
    const auto folder = parent.getChildFile(juce::Uuid().toString());
    const auto file = folder.getChildFile(fileName);
    if (!folder.createDirectory().wasOk() || !file.replaceWithData(data, size)) { return std::nullopt; }
    return file;
}
std::optional<juce::File> writeTemporary(const juce::String& purpose, const juce::String& fileName, const juce::String& text) {
    return writeTemporary(purpose, fileName, text.toRawUTF8(), text.getNumBytesAsUTF8());
}
// A shipped example, copied out to be read as any file is.
std::optional<juce::File> writeExample(const juce::String& resource) {
    int size = 0;
    const auto* data = BinaryData::getNamedResource(resource.toRawUTF8(), size);
    if (data == nullptr || size < 0) { return std::nullopt; }
    return writeTemporary("examples", motion::ui::examples::fileName(resource), data, static_cast<std::size_t>(size));
}
}

// Files dropped on the timeline land where they were dropped (time and
// track, as in Premiere); anywhere else they go in at the playhead.
void MotionEditor::filesDropped(const juce::StringArray& files, int x, int y) {
    std::optional<std::pair<double, motion::Id>> placement;
    if (timeline.isShowing()) { placement = timeline.dropTarget(timeline.getLocalPoint(this, juce::Point<int>(x, y))); }
    juce::Array<juce::File> chosen;
    for (const auto& file : files) {
        // A dropped project opens, as it would from Finder or Explorer.
        if (juce::File(file).hasFileExtension(".osci-motion")) {
            openProject(juce::File(file));
            return;
        }
        chosen.add(juce::File(file));
    }
    importSourceFiles(chosen, placement);
}

// Several SVGs together may be an animation's frames: asked which.
void MotionEditor::importSourceFiles(juce::Array<juce::File> files, std::optional<std::pair<double, motion::Id>> placement) {
    juce::Array<juce::File> svgs;
    for (const auto& file : files) {
        if (file.hasFileExtension(".svg")) { svgs.add(file); }
    }
    for (const auto& file : files) {
        if (svgs.size() < 2 || !svgs.contains(file)) { importSourceFile(file, 0, placement); }
    }
    if (svgs.size() < 2) { return; }
    motion::svgsequence::sortByName(svgs);
    auto sheet = std::make_unique<MotionSvgSequencePanel>(svgs);
    const juce::Component::SafePointer<MotionEditor> owner(this);
    sheet->onImport = [owner, svgs, placement, sheet = sheet.get()](bool animation, double frameRate) {
        sheet->close();
        if (owner == nullptr) { return; }
        if (!animation) {
            for (const auto& file : svgs) { owner->importSourceFile(file, 0, placement); }
            return;
        }
        motion::svgsequence::Frames frames;
        frames.frameRate = frameRate;
        for (const auto& file : svgs) { frames.svgs.push_back(file.loadFileAsString()); }
        // Named for what the files share ("walk_001.svg"...: walk).
        const auto shared = motion::svgsequence::sharedName(svgs);
        const auto name = shared.isNotEmpty() ? shared : svgs.getFirst().getFileNameWithoutExtension();
        const auto data = motion::svgsequence::encode(frames);
        const auto file = writeTemporary("sequences", juce::File::createLegalFileName(name) + motion::svgsequence::extension, data.getData(), data.getSize());
        if (!file.has_value()) {
            owner->statusBar.show("Couldn't prepare the SVG sequence.");
            return;
        }
        SourceRequest request {*file, placement.has_value() ? placement->first : owner->processor.position.load(), owner->processor.document.generation(), {}};
        if (placement.has_value()) { request.track = placement->second; }
        owner->beginSourceImport(std::move(request));
    };
    motion::ui::Sheet::show(*this, std::move(sheet));
}

bool MotionEditor::openSourceFile(const juce::File& file) {
    return importSourceFile(file, 0);
}

void MotionEditor::replaceSourceFile(motion::Id asset) {
    chooser = std::make_unique<juce::FileChooser>("Replace source", processor.getLastOpenedDirectory(), osci::files::sourceWildcard() + ";" + motion::timedtext::wildcard());
    const juce::Component::SafePointer<MotionEditor> owner(this);
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [owner, asset](const juce::FileChooser& chosen) {
        if (owner == nullptr || chosen.getResult() == juce::File()) { return; }
        const auto file = chosenFile(chosen.getResult());
        if (!file.existsAsFile()) {
            owner->statusBar.show(noFileAt(file));
            return;
        }
        owner->importSourceFile(file, asset);
    });
}

bool MotionEditor::importSourceFile(const juce::File& file, motion::Id relink, std::optional<std::pair<double, motion::Id>> placement) {
    const auto extension = file.getFileExtension().toLowerCase();
    if (motion::scene3d::isScene(file)) {
        // A scene is many sources: it can't stand in for one.
        if (relink != 0) {
            statusBar.show("A 3D scene can't replace a single source. Add it instead.");
            return false;
        }
        importScene(file, placement.has_value() ? placement->first : processor.position.load());
        return true;
    }
    if (extension == ".sub" || extension == ".sbv" || extension == ".ttml") {
        statusBar.show("osci-motion reads .lrc, .srt, .vtt and .ass subtitles. Convert this one to .srt to use it.");
        return false;
    }
    if (!osci::files::isSupportedSource(extension) && !motion::timedtext::isFile(extension)) {
        statusBar.show("This kind of file can't be used as a source.");
        return false;
    }
    SourceRequest request {file, placement.has_value() ? placement->first : processor.position.load(), processor.document.generation(), {}};
    request.relink = relink;
    if (placement.has_value()) { request.track = placement->second; }
    if (extension == ".lua" || extension == ".lsystem" || osci::files::isImage(extension)) {
        preparationRequests.push_back(std::move(request));
        showNextPreparationSettings();
    } else {
        beginSourceImport(std::move(request));
    }
    return true;
}

void MotionEditor::afterDiscarding(const juce::String& doing, std::function<void()> then) {
    if (!processor.document.unsaved()) {
        then();
        return;
    }
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto name = processor.currentProjectFile.isEmpty() ? juce::String("This project") : juce::File(processor.currentProjectFile).getFileNameWithoutExtension();
    motion::ui::MessageSheet::show(*this, "Discard unsaved changes?", name + " has changes that are not saved. " + doing + " and lose them?", "Discard",
        [owner, then = std::move(then)] {
            if (owner != nullptr) { then(); }
        }, {}, true);
}

void MotionEditor::openProject(const juce::File& chosen) {
    if (chosen == juce::File()) { return; }
    const auto file = chosenFile(chosen);
    if (!file.existsAsFile()) {
        statusBar.show(noFileAt(file));
        return;
    }
    const juce::Component::SafePointer<MotionEditor> owner(this);
    afterDiscarding("Open " + file.getFileName(), [owner, file] {
        if (owner != nullptr) { owner->loadProject(file); }
    });
}

void MotionEditor::prepareVideos(motion::Id only) {
    for (const auto& asset : processor.document.project().assets) {
        if (asset->unprepared.isEmpty() || !osci::files::isVideo(asset->extension) || (only != 0 && asset->id != only)) { continue; }
        SourceRequest request {{}, processor.position.load(), processor.document.generation(), asset};
        request.undoName = "Prepare video";
        preparationRequests.push_back(std::move(request));
    }
    showNextPreparationSettings();
}

void MotionEditor::resetToDefault() {
    const juce::Component::SafePointer<MotionEditor> owner(this);
    afterDiscarding("Start a new project", [owner] {
        if (owner != nullptr) { owner->CommonPluginEditor::resetToDefault(); }
    });
}

void MotionEditor::projectNotLoaded(const juce::File& file) {
    if (commandLineProject == CommandLineProject::waiting && file == commandLineProjectFile) { commandLineProject = CommandLineProject::failed; }
}

void MotionEditor::openExample(const juce::String& resource) {
    const auto name = motion::ui::examples::fileName(resource);
    if (name.isEmpty()) { return; }
    const juce::Component::SafePointer<MotionEditor> owner(this);
    afterDiscarding("Open the " + motion::ui::examples::displayName(resource) + " example", [owner, resource, name] {
        if (owner == nullptr) { return; }
        // Read from a copy, as any project is.
        const auto file = writeExample(resource);
        if (!file.has_value()) {
            owner->statusBar.show("Couldn't prepare the example " + name + ".");
            return;
        }
        owner->loadProject(*file, true);
    });
}

void MotionEditor::loadProject(const juce::File& file, bool example) {
    // Opened another way (dropped, or from the Finder): the start screen goes.
    if (startScreenOverlay != nullptr) { startScreenOverlay->requestDismiss(); }
    if (projectLoad != nullptr) { projectLoad->cancelled.store(true); }
    if (projectLoadOverlay != nullptr) { dismissOverlay(projectLoadOverlay.getComponent()); }
    auto task = std::make_shared<ProjectLoad>();
    projectLoad = task;
    const auto generation = processor.document.generation();
    const auto revision = processor.document.revision();
    const juce::Component::SafePointer<MotionEditor> owner(this);
    auto cancel = [owner, task, file] {
        task->cancelled.store(true);
        if (owner != nullptr && owner->projectLoad == task) {
            owner->projectNotLoaded(file);
            const auto editor = owner;
            auto* overlay = editor->projectLoadOverlay.getComponent();
            editor->projectLoadOverlay = nullptr;
            editor->projectLoad.reset();
            // Dismissal destroys this button and its callback: no captures may
            // be accessed after it returns.
            if (overlay != nullptr) { editor->dismissOverlay(overlay); }
        }
    };
    auto sheet = std::make_unique<motion::ui::ProgressSheet>("Opening project", file.getFileName(), "Preparing sources. Your current project stays open until loading succeeds.", nullptr, cancel, "Cancel loading");
    projectLoadOverlay = motion::ui::Sheet::show(*this, std::move(sheet), [owner, task, file] {
        task->cancelled.store(true);
        if (owner != nullptr && owner->projectLoad == task) {
            owner->projectNotLoaded(file);
            owner->projectLoadOverlay = nullptr;
            owner->projectLoad.reset();
        }
    });
    // Its own thread: a load never waits behind imports into the current project.
    projectLoads.addJob([owner, task, file, generation, revision, example] {
        auto result = juce::Result::fail("Project loading cancelled.");
        if (!task->cancelled.load()) {
            try {
                result = motion::ProjectFile::read(file, task->file, &task->cancelled);
            } catch (const std::exception& error) {
                result = juce::Result::fail("Couldn't open the project: " + juce::String(error.what()));
            }
        }
        juce::MessageManager::callAsync([owner, task, file, generation, revision, result, example] {
            if (owner == nullptr || owner->projectLoad != task || task->cancelled.load()) { return; }
            auto* overlay = owner->projectLoadOverlay.getComponent();
            owner->projectLoadOverlay = nullptr;
            owner->projectLoad.reset();
            if (overlay != nullptr) { owner->dismissOverlay(overlay); }
            if (result.failed()) {
                owner->projectNotLoaded(file);
                motion::ui::MessageSheet::show(*owner, "Couldn't open the project", result.getErrorMessage(), "OK", {}, file.getFileName());
                return;
            }
            if (owner->processor.document.generation() != generation || owner->processor.document.revision() != revision) {
                owner->projectNotLoaded(file);
                motion::ui::MessageSheet::show(*owner, "Project changed", "The current project changed while loading. Open the file again to replace it.");
                return;
            }
            const auto notes = task->file.notes;
            owner->processor.applyPreparedProject(std::move(task->file.project), *task->file.xml);
            if (owner->commandLineProject == CommandLineProject::waiting && file == owner->commandLineProjectFile) { owner->commandLineProject = CommandLineProject::loaded; }
            // An example is a new project: saving it asks where.
            if (example) {
                owner->processor.currentProjectFile = {};
            } else {
                owner->processor.currentProjectFile = file.getFullPathName();
                owner->processor.setLastOpenedDirectory(file.getParentDirectory());
                owner->processor.addRecentProjectFile(file);
            }
            owner->updateTitle();
            // What couldn't be used as it was (from another version, or a linked file not found): left out, kept or reset.
            if (!notes.empty()) {
                juce::String message = "Some of it couldn't be used as it was:\n";
                for (const auto& line : notes.lines()) { message << juce::String(juce::CharPointer_UTF8("\xe2\x80\xa2 ")) << line << "\n"; }
                message << "\nSaving keeps the project as it opened now.";
                // Videos wait only for FFmpeg, usually: it is fetched if so.
                motion::ui::MessageSheet::show(*owner, "Opened, with some changes", message, "OK", [owner] { if (owner != nullptr) { owner->prepareVideos(); } }, file.getFileName());
            }
        });
    });
}

void MotionEditor::chooseSourceFile() {
    chooser = std::make_unique<juce::FileChooser>("Import source", processor.getLastOpenedDirectory(), osci::files::sourceWildcard() + ";" + motion::timedtext::wildcard() + ";" + motion::scene3d::sceneWildcard());
    const juce::Component::SafePointer<MotionEditor> owner(this);
    // Several at once: SVGs among them may be an animation's frames.
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectMultipleItems, [owner](const juce::FileChooser& chosen) {
        if (owner == nullptr) { return; }
        juce::Array<juce::File> files;
        std::optional<juce::File> missing;
        for (const auto& result : chosen.getResults()) {
            const auto file = chosenFile(result);
            if (file.existsAsFile()) {
                files.add(file);
            } else if (!missing.has_value()) {
                missing = file;
            }
        }
        if (missing.has_value()) { owner->statusBar.show(noFileAt(*missing)); }
        if (!files.isEmpty()) { owner->importSourceFiles(files, std::nullopt); }
    });
}

void MotionEditor::chooseMusicFor(motion::Id particles) {
    chooser = std::make_unique<juce::FileChooser>("Choose some music", processor.getLastOpenedDirectory(), osci::files::audioWildcard());
    const juce::Component::SafePointer<MotionEditor> owner(this);
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [owner, particles](const juce::FileChooser& chosen) {
        if (owner == nullptr || chosen.getResult() == juce::File()) { return; }
        const auto file = chosenFile(chosen.getResult());
        if (!file.existsAsFile()) {
            owner->statusBar.show(noFileAt(file));
            return;
        }
        // From the start, where a song goes.
        SourceRequest request {file, 0, owner->processor.document.generation(), {}};
        request.bursts = particles;
        owner->beginSourceImport(std::move(request));
    });
}

void MotionEditor::addBlenderSource() {
    auto& document = processor.document;
    // The add-on's own port, or the first no other Blender source uses.
    motion::BlenderSourceSettings settings;
    const auto& assets = document.mainProject().assets;
    const auto taken = [&assets](int port) {
        return std::any_of(assets.begin(), assets.end(), [port](const auto& asset) { return asset->extension.equalsIgnoreCase(".blender") && asset->blenderSettings.port == port; });
    };
    for (auto port = 51600; taken(settings.port) && port <= 51699; ++port) { settings.port = port; }
    if (taken(settings.port)) {
        statusBar.show("Every Blender port (51600 to 51699) is in use. Remove a Blender source to add another.");
        return;
    }
    motion::Id id = 0;
    const auto added = document.addBlenderSource(motion::Document::uniqueAssetName(document.mainProject(), "Blender"), settings, id);
    if (added.failed()) {
        statusBar.show(added.getErrorMessage());
        return;
    }
    assetLibrary.refresh();
    assetLibrary.selectAsset(id);
    libraryTabs.setSelectedIndex(0);
    timeline.insertAsset(id, -1, -1);
    const auto listening = processor.blenderInputs().listen(id, true);
    if (listening.failed()) {
        statusBar.show(listening.getErrorMessage());
        return;
    }
    statusBar.show("Blender source added, listening on port " + juce::String(settings.port) + ". Its settings are in Properties.", MotionStatusBar::Kind::notice);
}

void MotionEditor::showLiveSettings(motion::Id id) {
    if (assetLibrary.onSelectUses) { assetLibrary.onSelectUses(id); }
    if (liveSource.isShowing()) {
        osci::RevealOptions options;
        options.margin = motion::style::padding;
        propertyInspector.reveal(liveSource, options);
    }
}

void MotionEditor::addTextureSource(const motion::texture::Sender& sender) {
    motion::RasterSettings settings;
    // As an image starts: a Hilbert curve shades as the scope can show.
    settings.shading = processor.document.project().scope.xyOnly ? motion::RasterSettings::Shading::density : motion::RasterSettings::Shading::colour;
    // A webcam starts as a sketch, which draws a face in any light.
    const auto webcam = sender.camera.isNotEmpty();
    if (webcam) { settings.mode = motion::RasterSettings::Mode::sketch; }
    motion::Id id = 0;
    const auto added = processor.document.addTextureSource(motion::texture::encode(sender), webcam ? juce::String("Webcam") : sender.name.isNotEmpty() ? sender.name : sender.application, settings, id);
    if (added.failed()) {
        statusBar.show(added.getErrorMessage());
        return;
    }
    assetLibrary.refresh();
    assetLibrary.selectAsset(id);
    libraryTabs.setSelectedIndex(0);
    timeline.insertAsset(id, -1, -1);
    if (webcam) { processor.textureInputs().turn(id, true); }
    statusBar.show(motion::findAsset(processor.document.mainProject().assets, id)->name + " added. Its settings are in Properties.", MotionStatusBar::Kind::notice);
}

MotionLiveSourcePanel::Picture MotionEditor::livePicture(motion::Id id) {
    using Picture = MotionLiveSourcePanel::Picture;
    using State = motion::camera::State;
    auto& inputs = processor.textureInputs();
    Picture picture;
    const auto webcam = inputs.webcam(id);
    if (!webcam.has_value()) {
        const auto asset = motion::findAsset(processor.document.mainProject().assets, id);
        const auto sender = asset != nullptr ? motion::texture::decode(asset->data) : std::nullopt;
        picture.name = sender.has_value() ? sender->describe() : juce::String();
        picture.records = inputs.live(id);
        picture.is = picture.records ? Picture::Is::live : Picture::Is::waiting;
        if (!motion::LiveTextureController::available()) {
            picture.is = Picture::Is::off;
            picture.detail = "not on this computer";
            picture.chooses = false;
        } else if (!picture.records) {
            picture.detail = "not shared now";
        }
        return picture;
    }
    picture.name = webcam->name;
    if (!webcam->on) {
        picture.turnsOn = webcam->connected;
        if (!webcam->connected) { picture.detail = "not connected"; }
        return picture;
    }
    picture.turnsOff = true;
    picture.is = Picture::Is::waiting;
    switch (webcam->state) {
        case State::running:
            picture.is = Picture::Is::live;
            picture.records = true;
            break;
        case State::starting: picture.detail = "starting"; break;
        case State::asking:
            picture.name = "Waiting for you to allow the camera";
            picture.chooses = false;
            break;
        case State::refused:
#if JUCE_MAC
            picture.name = "macOS is blocking the camera";
#elif JUCE_WINDOWS
            picture.name = "Windows is blocking the camera";
#else
            picture.name = "You don't have permission to use it";
#endif
            picture.is = Picture::Is::problem;
            picture.chooses = false;
#if !JUCE_LINUX
            // Linux has no page of settings to send anyone to.
            picture.turnsOff = false;
            picture.allows = true;
#endif
            break;
        case State::unplugged: picture.detail = "unplugged"; break;
        case State::busy: picture.detail = "in use by another app"; break;
        case State::asleep: picture.detail = "paused while the lid is closed"; break;
        case State::failed:
            picture.is = Picture::Is::problem;
            picture.detail = "couldn't be opened";
            break;
    }
    return picture;
}

std::vector<MotionLiveSourcePanel::Choice> MotionEditor::livePictureChoices(motion::Id id) {
    std::vector<MotionLiveSourcePanel::Choice> choices;
    const auto asset = motion::findAsset(processor.document.mainProject().assets, id);
    if (asset == nullptr) { return choices; }
    const auto current = motion::texture::decode(asset->data);
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto add = [&](const motion::texture::Sender& sender) {
        choices.push_back({sender.describe(), current == sender, [owner, id, sender] {
            if (owner == nullptr) { return; }
            const auto chosen = owner->processor.document.setTextureSender(id, motion::texture::encode(sender));
            if (chosen.failed()) { owner->statusBar.show(chosen.getErrorMessage()); }
            owner->liveSource.refresh();
        }});
    };
    if (motion::texture::isWebcam(asset->extension)) {
        for (const auto& camera : processor.textureInputs().cameras()) { add({camera.name, {}, camera.id}); }
    } else {
        for (const auto& sender : motion::LiveTextureController::senders()) { add(sender); }
    }
    return choices;
}

bool MotionEditor::liveCapturing(motion::Id id) {
    return processor.blenderInputs().capturing(id) || processor.textureInputs().capturing(id);
}

juce::Result MotionEditor::recordLiveCapture(motion::Id id) {
    if (liveCapturing(id)) { return keepLiveCapture(id); }
    if (std::any_of(pendingImports.begin(), pendingImports.end(), [](const auto& task) { return task->capture; })) {
        return juce::Result::fail("Wait for the previous capture to finish preparing.");
    }
    const auto source = motion::findAsset(processor.document.mainProject().assets, id);
    if (source == nullptr || source->liveIdentity == nullptr) { return juce::Result::fail("The source changed. Reopen its settings."); }
    return motion::texture::isSource(source->extension) ? recordLivePicture(id) : processor.blenderInputs().beginCapture(id);
}

// A webcam or shared picture, recorded along with the timeline: played from
// the playhead if it wasn't playing, and placed so the video starts where its
// clip does, for the two to line up.
juce::Result MotionEditor::recordLivePicture(motion::Id id) {
    const juce::Component::SafePointer<MotionEditor> owner(this);
    if (!ffmpegReady([owner, id] {
            if (owner == nullptr) { return; }
            const auto begun = owner->recordLivePicture(id);
            if (begun.failed()) { owner->statusBar.show(begun.getErrorMessage()); }
        })) { return juce::Result::ok(); }
    const auto& project = processor.document.project();
    const auto time = processor.position.load();
    // Its clip at the playhead, or else the next one.
    std::optional<motion::ClipTiming> place;
    for (const auto& track : project.tracks) {
        for (const auto& clip : track.clips) {
            if (clip.asset != id) { continue; }
            const auto timing = clip.timing(project.tempo());
            if (timing.end() <= time) { continue; }
            if (!place.has_value() || timing.start < place->start) { place = timing; }
        }
    }
    motion::LiveRecording::Place where;
    if (place.has_value() && processor.playbackSpeed.load() == 1) {
        where.blank = std::max(0.0, time - place->start);
        where.skip = std::max(0.0, place->start - time);
    }
    const auto begun = processor.textureInputs().beginCapture(id, processor.getFFmpegFile(), where);
    if (begun.wasOk() && !processor.playing.load()) {
        togglePlayback();
        recordingPlays = true;
    }
    return begun;
}

void MotionEditor::stopPlayingWithRecording() {
    if (std::exchange(recordingPlays, false) && processor.playing.load()) { togglePlayback(); }
}

void MotionEditor::cancelLiveCapture(motion::Id id) {
    processor.blenderInputs().cancelCapture(id);
    processor.textureInputs().cancelCapture(id);
    stopPlayingWithRecording();
}

juce::Result MotionEditor::keepLiveCapture(motion::Id id) {
    const auto source = motion::findAsset(processor.document.mainProject().assets, id);
    if (source == nullptr || source->liveIdentity == nullptr) { return juce::Result::fail("There is no capture to keep."); }
    // Each kind of source makes its capture's file its own way, on a worker;
    // the rest is the same for all.
    std::function<juce::Result(motion::Asset&, const std::atomic<bool>&)> make;
    juce::String extension;
    auto ending = motion::CaptureEnding::none;
    if (motion::texture::isSource(source->extension)) {
        auto recording = processor.textureInputs().finishCapture(id);
        stopPlayingWithRecording();
        if (recording == nullptr) { return juce::Result::fail("There is no recording to keep."); }
        if (recording->empty()) { return juce::Result::fail("Nothing arrived while recording."); }
        ending = recording->ending();
        // A video like any other from here on, traced as the live picture is.
        extension = ".mp4";
        make = [recording, settings = source->rasterSettings](motion::Asset& asset, const std::atomic<bool>&) {
            asset.rasterSettings = settings;
            asset.rasterSettings.videoFrameRate = motion::LiveRecording::frameRate;
            return recording->finish(asset.data);
        };
    } else {
        auto recording = processor.blenderInputs().finishCapture(id);
        if (recording == nullptr) { return juce::Result::fail("There is no capture to keep."); }
        if (recording->failure != motion::BlenderCapture::Failure::none) { return juce::Result::fail(recording->error()); }
        ending = recording->ending;
        extension = ".blender-capture";
        make = [capture = std::shared_ptr<const motion::BlenderCapture>(std::move(recording))](motion::Asset& asset, const std::atomic<bool>& cancelled) {
            auto archive = motion::BlenderCaptureArchive::encode(*capture, &cancelled);
            if (!archive) { return juce::Result::fail(archive.error); }
            asset.data.replaceAll(archive.bytes.data(), archive.bytes.size());
            return juce::Result::ok();
        };
    }
    const juce::String why = motion::captureEndedBecause(ending, source->name.toStdString());
    const auto identity = source->liveIdentity;
    const auto generation = processor.document.generation();
    auto task = std::make_shared<ImportState>();
    task->capture = true;
    task->name = source->name + (motion::texture::isSource(source->extension) ? " recording" : " capture");
    task->generation = generation;
    pendingImports.push_back(task);
    const juce::Component::SafePointer<MotionEditor> owner(this);
    imports.addJob([owner, id, identity, generation, task, extension, make, why] {
        auto asset = std::make_shared<motion::Asset>();
        asset->name = task->name;
        asset->extension = extension;
        auto result = juce::Result::fail("Capture cancelled.");
        try {
            result = make(*asset, task->cancelled);
            if (result.wasOk()) { result = motion::decodeAsset(*asset, &task->cancelled, &task->progress); }
        } catch (const std::exception& error) { result = juce::Result::fail("Couldn't keep the capture: " + juce::String(error.what())); }
        juce::MessageManager::callAsync([owner, id, identity, generation, task, asset, result, why] {
            if (owner == nullptr) { return; }
            owner->importEnded(task);
            if (task->cancelled.load() || owner->processor.document.generation() != generation) { return; }
            auto& document = owner->processor.document;
            const auto& sources = document.mainProject().assets;
            if (std::none_of(sources.begin(), sources.end(), [&](const auto& source) { return source->liveIdentity == identity; })) { return; }
            if (result.failed()) { owner->statusBar.show(result.getErrorMessage()); return; }
            asset->id = document.newId();
            document.edit("Capture live source", [&](motion::Project& project) { project.assets.push_back(asset); });
            owner->assetLibrary.refresh();
            owner->assetLibrary.selectAsset(asset->id);
            owner->libraryTabs.setSelectedIndex(0);
            owner->captured(id, asset->id, why);
        });
    });
    return juce::Result::ok();
}

// A capture that ended by itself (its sender gone, or full) is kept, open
// settings or not.
void MotionEditor::keepEndedCaptures() {
    std::vector<motion::Id> ended;
    for (const auto& asset : processor.document.mainProject().assets) {
        if (asset->liveIdentity != nullptr && (processor.blenderInputs().captureEnded(asset->id) || processor.textureInputs().captureEnded(asset->id))) { ended.push_back(asset->id); }
    }
    for (const auto id : ended) {
        const auto kept = keepLiveCapture(id);
        if (kept.failed()) { statusBar.show(kept.getErrorMessage()); }
    }
}

void MotionEditor::captured(motion::Id live, motion::Id capture, const juce::String& why) {
    auto& document = processor.document;
    const auto source = motion::findAsset(document.mainProject().assets, live);
    if (source == nullptr || document.assetUses(live) == 0) {
        captureForExport = 0;
        if (why.isNotEmpty()) { statusBar.show(why + " It's in the library.", MotionStatusBar::Kind::notice); }
        return;
    }
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto name = source->name;
    const auto first = why.isNotEmpty() ? why + " " : juce::String();
    // Recorded to export with: its clips draw the capture straight away.
    if (captureForExport == live && captureForExportGeneration == document.generation()) {
        captureForExport = 0;
        const auto used = document.drawSourceInstead(live, capture);
        if (used.failed()) { statusBar.show(used.getErrorMessage()); return; }
        const auto video = captureForVideo;
        const auto mode = captureForSignal;
        const auto stretches = captureForSignalStretches;
        statusBar.show(first + "The capture now draws in place of " + name, MotionStatusBar::Kind::notice, video ? "Export video" : "Export audio", [owner, video, mode, stretches] {
            if (owner == nullptr) { return; }
            if (video) { owner->exportVideo(); } else { owner->exportSignal(mode, false, stretches); }
        });
        return;
    }
    statusBar.show(first + "Captured " + name, MotionStatusBar::Kind::notice, "Use in its clips", [owner, live, capture] {
        if (owner == nullptr) { return; }
        const auto used = owner->processor.document.drawSourceInstead(live, capture);
        if (used.failed()) { owner->statusBar.show(used.getErrorMessage()); }
    });
}

void MotionEditor::showNextPreparationSettings() {
    // Queued sources wait while a dialog or a Scene editor is open.
    if (preparationSettingsOpen || sceneEditor != nullptr) { return; }
    while (!preparationRequests.empty() && preparationRequests.front().generation != processor.document.generation()) { preparationRequests.pop_front(); }
    if (preparationRequests.empty()) { return; }
    auto request = std::move(preparationRequests.front());
    preparationRequests.pop_front();
    const auto extension = request.replacement != nullptr ? request.replacement->extension : request.file.getFileExtension();
    const bool raster = osci::files::isImage(extension);
    const bool video = osci::files::isVideo(extension);
    const bool text = extension.equalsIgnoreCase(".txt") || extension == motion::timedtext::extension;
    const bool fractal = extension.equalsIgnoreCase(".lsystem");
    // Text and Lua are written in the Scene. Images, videos and fractals
    // are added at once, their settings in Properties.
    if (text) {
        showTextEditor(std::move(request));
        return;
    }
    if (!raster && !fractal) {
        showLuaEditor(std::move(request));
        return;
    }
    // A video is traced with FFmpeg, so it waits for it. Until it's here,
    // the queued videos wait aside (asked about once), so the sources
    // behind them go on; FFmpeg arriving brings them back.
    if (video) {
        const juce::Component::SafePointer<MotionEditor> owner(this);
        if (!ffmpegReady([owner] { if (owner != nullptr) { owner->showNextPreparationSettings(); } })) {
            videosAwaitingFFmpeg.push_back(std::move(request));
            const auto isVideo = [](const SourceRequest& queued) { return osci::files::isVideo(queued.replacement != nullptr ? queued.replacement->extension : queued.file.getFileExtension()); };
            std::copy_if(preparationRequests.begin(), preparationRequests.end(), std::back_inserter(videosAwaitingFFmpeg), isVideo);
            std::erase_if(preparationRequests, isVideo);
            showNextPreparationSettings();
            return;
        }
    }
    // A source relinked to this file keeps its settings; a new one starts
    // from the defaults, a video traced as often as the composition draws.
    const auto previous = request.relink != 0 ? motion::findAsset(processor.document.mainProject().assets, request.relink) : request.replacement;
    auto settings = previous != nullptr ? previous->rasterSettings : motion::RasterSettings();
    if (previous == nullptr) {
        settings.shading = MotionSourceSettingsPanel::defaultShading(processor.document.project().scope.xyOnly);
        settings.videoFrameRate = std::clamp(processor.document.project().frameRate, 1.0, 120.0);
    }
    beginSourceImport(std::move(request), {}, settings);
    showNextPreparationSettings();
}

void MotionEditor::beginSourceImport(SourceRequest request, motion::BakeSettings settings, motion::RasterSettings rasterSettings) {
    if (request.generation != processor.document.generation()) { return; }
    const auto extension = request.replacement != nullptr ? request.replacement->extension : request.file.getFileExtension();
    if (osci::files::isVideo(extension) && request.uniqueClip == 0) {
        const juce::Component::SafePointer<MotionEditor> owner(this);
        if (!ffmpegReady([owner, request, settings, rasterSettings] { if (owner != nullptr) { owner->beginSourceImport(request, settings, rasterSettings); } })) { return; }
    }
    statusBar.clear();
    auto asset = std::make_shared<motion::Asset>();
    asset->name = request.replacement != nullptr ? request.replacement->name : request.file.getFileName();
    // A sequence goes by the name its SVGs share, not a file of its own.
    if (request.replacement == nullptr && request.file.hasFileExtension(motion::svgsequence::extension)) { asset->name = request.file.getFileNameWithoutExtension(); }
    asset->extension = request.replacement != nullptr ? request.replacement->extension : request.file.getFileExtension().toLowerCase();
    asset->bakeSettings = settings;
    asset->rasterSettings = rasterSettings;
    // A source relinked to another file keeps its settings, as an edited one does.
    const auto previous = request.replacement != nullptr ? request.replacement : request.relink != 0 ? motion::findAsset(processor.document.mainProject().assets, request.relink) : nullptr;
    asset->fractalDepth = previous != nullptr ? previous->fractalDepth : 3;
    asset->originalSize = request.originalSize.value_or(previous != nullptr && previous->originalSize);
    asset->textSettings = request.textSettings.value_or(previous != nullptr ? previous->textSettings : motion::TextSettings());
    const auto time = request.time;
    const auto generation = request.generation;
    auto task = std::make_shared<ImportState>();
    task->name = asset->name;
    task->generation = generation;
    task->changes = request.replacement != nullptr ? request.replacement->id : 0;
    task->settingsOf = request.settingsChange ? task->changes : 0;
    pendingImports.push_back(task);
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto videoDecoder = processor.getFFmpegFile();
    // The points per frame asked for, which a long video may be drawn with fewer of.
    const auto wanted = rasterSettings.pointsPerFrame;
    imports.addJob([owner, request, asset, time, generation, task, videoDecoder, wanted] {
        auto result = juce::Result::fail("Import cancelled.");
        if (!task->cancelled.load()) {
            try {
                if (request.replacement != nullptr) {
                    if (request.uniqueClip != 0) {
                        *asset = *request.replacement;
                    } else if (request.editedText.has_value()) {
                        const auto& text = *request.editedText;
                        asset->data.replaceAll(text.toRawUTF8(), text.getNumBytesAsUTF8());
                    } else {
                        asset->data = request.replacement->data;
                        asset->linked = request.replacement->linked;
                    }
                    result = request.uniqueClip != 0 ? juce::Result::ok() : motion::decodeAsset(*asset, &task->cancelled, &task->progress, videoDecoder);
                } else if (motion::linksFromDisk(request.file)) {
                    // Large sound or video: linked where it is, not read in.
                    asset->linked = request.file;
                    result = motion::decodeAsset(*asset, &task->cancelled, &task->progress, videoDecoder);
                } else if (request.file.getSize() > static_cast<juce::int64>(motion::maximumSourceBytes)) {
                    result = juce::Result::fail("This source exceeds the 64 MiB preparation limit.");
                } else {
                    if (request.file.loadFileAsData(asset->data)) {
                        result = motion::timedtext::isFile(asset->extension) ? motion::lyricsFromFile(*asset, &task->unread) : juce::Result::ok();
                        if (result.wasOk()) { result = motion::decodeAsset(*asset, &task->cancelled, &task->progress, videoDecoder); }
                    } else {
                        result = juce::Result::fail("Couldn't read the source file.");
                    }
                }
            } catch (const std::exception& error) {
                result = juce::Result::fail("Couldn't import this source: " + juce::String(error.what()));
            }
        }
        juce::MessageManager::callAsync([owner, request, asset, time, result, generation, task, wanted] {
            if (owner == nullptr) {
                return;
            }
            owner->importEnded(task);
            // A change that won't be applied stops showing, unless a newer
            // one is waiting.
            const auto unapplied = [&owner] {
                if (!owner->queuedTextAnimation.has_value()) { owner->textAnimation.clearPending(); }
                if (!owner->queuedSourceSettings.has_value()) { owner->sourceSettings.clearPending(); }
            };
            if (task->cancelled.load() || owner->processor.document.generation() != generation) {
                unapplied();
                return;
            }
            if (result.failed()) {
                unapplied();
                // A new script that fails reopens with its code, as an edit
                // does; the editor shows the error where it is.
                const auto& assets = owner->processor.document.project().assets;
                const auto newScript = request.replacement == nullptr && request.relink == 0 && request.file.hasFileExtension("lua");
                const auto editedScript = request.uniqueClip == 0 && request.replacement != nullptr && (request.replacement->extension.equalsIgnoreCase(".lua") || request.replacement->extension.equalsIgnoreCase(".txt") || request.replacement->extension == motion::timedtext::extension)
                    && std::find(assets.begin(), assets.end(), request.replacement) != assets.end();
                if (newScript || editedScript) {
                    auto retry = request;
                    retry.retrySettings = asset->bakeSettings;
                    retry.preparationError = result.getErrorMessage();
                    owner->preparationRequests.push_front(std::move(retry));
                    owner->showNextPreparationSettings();
                    return;
                }
                owner->statusBar.show(result.getErrorMessage());
                return;
            }
            auto& document = owner->processor.document;
            if (request.uniqueClip != 0) {
                motion::Id made = 0;
                const auto separated = document.makeSourceUnique(request.uniqueClip, request.replacement, *asset, made);
                if (separated.failed()) { owner->statusBar.show(separated.getErrorMessage()); return; }
                owner->assetLibrary.refresh();
                owner->assetLibrary.selectAsset(made);
                owner->libraryTabs.setSelectedIndex(0);
                owner->select(request.uniqueClip);
                return;
            }
            if (request.replacement != nullptr) {
                const auto& assets = document.project().assets;
                if (std::find(assets.begin(), assets.end(), request.replacement) == assets.end()) {
                    // Gone (removed or undone) or changed by another edit meanwhile.
                    const auto gone = std::none_of(assets.begin(), assets.end(), [&](const auto& item) { return item->id == request.replacement->id; });
                    owner->statusBar.show(gone ? "The source was removed while it was being edited, so the edit wasn't applied."
                                               : "The source changed while baking. Its previous result has been kept.", MotionStatusBar::Kind::warning);
                    unapplied();
                    return;
                }
                asset->id = request.replacement->id;
                const auto label = request.undoName.isNotEmpty() ? request.undoName
                    : request.editedText.has_value() ? juce::String(asset->extension.equalsIgnoreCase(".lua") ? "Edit Lua source" : asset->lyrics != nullptr ? "Edit lyrics" : "Edit text source")
                    : request.textSettings.has_value() ? juce::String("Animate text")
                    : request.originalSize.has_value() ? juce::String(*request.originalSize ? "Keep original size" : "Fit to the screen")
                    : "Change " + motion::ui::sourceKindInSentence(*asset) + " settings";
                document.edit(label, [&](motion::Project& project) {
                    for (auto& item : project.assets) {
                        if (item == request.replacement) { item = asset; }
                    }
                });
                owner->assetLibrary.refresh();
                owner->assetLibrary.selectAsset(asset->id);
                owner->sayMissingLetters(*asset);
                if (osci::files::isVideo(asset->extension) && asset->rasterSettings.pointsPerFrame < wanted) {
                    owner->statusBar.show("Drawn with " + juce::String(static_cast<juce::int64>(asset->rasterSettings.pointsPerFrame)) + " points per frame, so all of the video fits", MotionStatusBar::Kind::notice);
                }
                return;
            }
            if (request.relink != 0) {
                asset->id = request.relink;
                const auto replaced = document.replaceAsset(request.relink, asset);
                if (replaced.failed()) { owner->statusBar.show(replaced.getErrorMessage()); return; }
                owner->assetLibrary.refresh();
                owner->assetLibrary.selectAsset(asset->id);
                owner->statusBar.show("Replaced the source; its clips kept their timing, keys and effects.", MotionStatusBar::Kind::notice);
                return;
            }
            asset->id = document.newId();
            asset->name = motion::Document::uniqueAssetName(document.mainProject(), asset->name);
            // Words start where the song does, wherever they are dropped.
            const auto song = asset->lyrics != nullptr ? owner->firstSound() : std::nullopt;
            const auto starts = song.has_value() ? song->second : asset->lyrics != nullptr ? 0.0 : time;
            auto clip = motion::Document::makeClip(document.newId(), *asset, starts, document.project().openUntil(starts, request.track));
            motion::Track track;
            track.id = document.newId();
            track.name = asset->name.toStdString();
            track.kind = asset->audio != nullptr ? motion::TrackKind::audio : motion::TrackKind::visual;
            track.insert(clip, document.project().tempo());
            // A drop on a free spot of a matching, unlocked track goes there.
            const auto& tracks = document.project().tracks;
            const auto target = std::find_if(tracks.begin(), tracks.end(), [&](const auto& item) { return item.id == request.track; });
            const auto onTrack = request.track != 0 && target != tracks.end() && !target->locked && target->kind == track.kind && target->canPlace(clip, 0, document.project().tempo());
            const auto trackId = onTrack ? request.track : 0;
            const auto bursting = asset->audio != nullptr && motion::findClip(document.project(), request.bursts) != nullptr;
            auto burst = juce::Result::ok();
            document.asOneStep([&] {
                document.edit(asset->audio != nullptr ? "Import audio" : "Import source", [&](motion::Project& project) {
                    project.assets.push_back(asset);
                    auto* existing = trackId != 0 ? project.tracks.changeById(trackId) : nullptr;
                    if (existing != nullptr) { existing->insert(clip, project.tempo()); } else { project.tracks.push_back(track); }
                    project.duration = std::max(project.duration, clip.timing(project.tempo()).end());
                });
                if (bursting) { burst = motion::ui::burstWithMusic(document, request.bursts, 0); }
            });
            if (burst.failed()) { owner->statusBar.show(burst.getErrorMessage()); }
            owner->assetLibrary.refresh();
            owner->assetLibrary.selectAsset(asset->id);
            owner->select(clip.id);
            if (bursting) {
                owner->select(request.bursts);
            }
            if (asset->audio != nullptr) { owner->offerTempoFrom(clip.id, asset->audio); }
            if (asset->lyrics != nullptr) {
                const auto count = static_cast<int>(asset->lyrics->lines.size());
                auto said = asset->name + " added: " + juce::String(count) + (count == 1 ? " line" : " lines") + (song.has_value() ? ", starting with " + song->first : juce::String()) + ".";
                if (task->unread > 0) { said << " " << task->unread << (task->unread == 1 ? " more had no time it could read." : " more had no times it could read."); }
                owner->statusBar.show(said, task->unread > 0 ? MotionStatusBar::Kind::warning : MotionStatusBar::Kind::notice);
            }
            owner->sayMissingLetters(*asset);
            // A picture is added as it comes; how it's traced is changed
            // where its clip's other settings are.
            if (MotionSourceSettingsPanel::holds(*asset)) {
                const auto fitted = osci::files::isVideo(asset->extension) && asset->rasterSettings.pointsPerFrame < wanted;
                owner->statusBar.show(asset->name + " added" + (fitted ? " with " + juce::String(static_cast<juce::int64>(asset->rasterSettings.pointsPerFrame)) + " points per frame, so all of it fits" : juce::String())
                    + ". Its settings are in Properties.", MotionStatusBar::Kind::notice);
            }
        });
    });
}

// The first sound on the timeline, by its name and where it starts.
std::optional<std::pair<juce::String, double>> MotionEditor::firstSound() const {
    std::optional<std::pair<juce::String, double>> first;
    const auto& project = processor.document.project();
    for (const auto& track : project.tracks) {
        for (const auto& clip : track.clips) {
            const auto asset = clip.composition == 0 ? motion::findAsset(processor.document.mainProject().assets, clip.asset) : nullptr;
            if (asset == nullptr || asset->audio == nullptr) { continue; }
            const auto start = clip.timing(project.tempo()).start;
            if (!first.has_value() || start < first->second) { first = std::pair {asset->name, start}; }
        }
    }
    return first;
}

// Letters no font here can draw as lines, said once each time they change: a
// text never loses some without a word.
void MotionEditor::sayMissingLetters(const motion::Asset& asset) {
    if (asset.missingLetters == saidMissing) { return; }
    saidMissing = asset.missingLetters;
    if (saidMissing.isNotEmpty()) { statusBar.show(motion::textlayout::missingMessage(saidMissing), MotionStatusBar::Kind::warning); }
}

void MotionEditor::applySourceSettings(motion::Id id, motion::RasterSettings settings) {
    const auto found = motion::findAsset(processor.document.project().assets, id);
    if (found == nullptr) {
        sourceSettings.clearPending();
        return;
    }
    // A shared picture is traced as it arrives: the change is made at once.
    if (motion::texture::isSource(found->extension)) {
        const auto changed = processor.document.setTextureSettings(id, settings);
        if (changed.failed()) { statusBar.show(changed.getErrorMessage()); }
        sourceSettings.clearPending();
        return;
    }
    // One preparation at a time: a newer change stops one of the same
    // source's, and otherwise waits for what is under way.
    if (!pendingImports.empty()) {
        for (const auto& task : pendingImports) {
            if (task->settingsOf == id) {
                task->superseded = true;
                task->cancelled.store(true);
            }
        }
        queuedSourceSettings = QueuedSourceSettings {id, settings, processor.document.generation()};
        return;
    }
    SourceRequest request {{}, processor.position.load(), processor.document.generation(), found};
    request.settingsChange = true;
    request.undoName = MotionSourceSettingsPanel::changeName(*found, found->rasterSettings, settings);
    beginSourceImport(request, found->bakeSettings, settings);
}

void MotionEditor::importEnded(const std::shared_ptr<ImportState>& task) {
    std::erase(pendingImports, task);
    const juce::Component::SafePointer<MotionEditor> owner(this);
    juce::MessageManager::callAsync([owner] {
        if (owner == nullptr || !owner->pendingImports.empty()) { return; }
        if (owner->queuedSourceSettings.has_value()) {
            const auto queued = *owner->queuedSourceSettings;
            owner->queuedSourceSettings.reset();
            if (queued.generation != owner->processor.document.generation()) {
                owner->sourceSettings.clearPending();
            } else {
                owner->applySourceSettings(queued.asset, queued.settings);
            }
        }
        // A text animation change waiting too follows, once nothing else prepares.
        if (!owner->pendingImports.empty() || !owner->queuedTextAnimation.has_value()) { return; }
        const auto queued = *owner->queuedTextAnimation;
        owner->queuedTextAnimation.reset();
        if (queued.generation != owner->processor.document.generation()) { owner->textAnimation.clearPending(); return; }
        if (owner->textAnimation.onApply) { owner->textAnimation.onApply(queued.asset, queued.settings); }
    });
}

void MotionEditor::cancelImports() {
    // A change to a source that waits for these still follows them, unless it
    // is to one being stopped.
    const auto stopping = [this](motion::Id source) { return std::any_of(pendingImports.begin(), pendingImports.end(), [source](const auto& task) { return task->changes == source; }); };
    if (queuedTextAnimation.has_value() && stopping(queuedTextAnimation->asset)) {
        queuedTextAnimation.reset();
        textAnimation.clearPending();
    }
    if (queuedSourceSettings.has_value() && stopping(queuedSourceSettings->asset)) { queuedSourceSettings.reset(); }
    if (!queuedSourceSettings.has_value()) { sourceSettings.clearPending(); }
    for (const auto& task : pendingImports) {
        task->superseded = false;
        task->cancelled.store(true);
    }
}

void MotionEditor::addGenerator(const motion::GeneratorDefinition& definition, std::optional<motion::LightPreset> preset, std::string_view named, const motion::PropertyMap& settings) {
    auto& document = processor.document;
    auto asset = std::make_shared<motion::Asset>();
    asset->id = document.newId();
    if (named.empty()) { named = preset.has_value() ? motion::lightPresetName(*preset) : definition.name; }
    asset->name = motion::Document::uniqueAssetName(document.mainProject(), juce::String(named.data(), named.size()));
    asset->extension = juce::String(motion::generatorExtension.data(), motion::generatorExtension.size());
    asset->data.append(definition.id.data(), definition.id.size());
    // Drawn at its defaults at once: there is nothing to read or wait for.
    const auto decoded = motion::decodeAsset(*asset);
    if (decoded.failed()) {
        statusBar.show(decoded.getErrorMessage(), MotionStatusBar::Kind::error);
        return;
    }
    const auto at = document.project().frameTime(processor.position.load());
    auto clip = motion::Document::makeClip(document.newId(), *asset, at, document.project().openUntil(at, 0));
    for (const auto& [property, curve] : settings) { clip.properties[property] = curve; }
    motion::Track track;
    track.id = document.newId();
    track.name = asset->name.toStdString();
    track.insert(clip, document.project().tempo());
    // A preset's modulators and routes in the same edit, their ids made first.
    std::vector<motion::Id> ids;
    for (std::size_t index = 0; preset.has_value() && index < motion::lightPresetIds; ++index) { ids.push_back(document.newId()); }
    document.edit("Add " + juce::String(named.data(), named.size()).toLowerCase(), [&](motion::Project& project) {
        project.assets.push_back(asset);
        project.tracks.push_back(track);
        project.duration = std::max(project.duration, clip.timing(project.tempo()).end());
        std::size_t used = 0;
        if (preset.has_value()) { motion::applyLightPreset(project, clip.id, *preset, [&] { return ids[used++]; }); }
    });
    assetLibrary.refresh();
    assetLibrary.selectAsset(asset->id);
    select(clip.id);
}

template <typename Editor>
Editor& MotionEditor::openSceneEditor(std::unique_ptr<Editor> editor) {
    closeSearch();
    auto& opened = *editor;
    sceneEditor = std::move(editor);
    sceneEditorGeneration = processor.document.generation();
    assetLibrary.setEditingSource(true);
    addAndMakeVisible(opened);
    // It fades in where the Scene was; its Cancel and Done stay put.
    motion::style::enter(opened, {});
    opened.onCancel = [this] { juce::MessageManager::callAsync([owner = juce::Component::SafePointer<MotionEditor>(this)] { if (owner != nullptr) { owner->closeSceneEditor(); } }); };
    return opened;
}

void MotionEditor::closeSceneEditor() {
    if (sceneEditor == nullptr) { return; }
    // Text and Lua editors are the import queue's settings for their source.
    if (sceneEditorAs<MotionDrawingEditor>() == nullptr) { preparationSettingsOpen = false; }
    // A new text closed any other way (another project) keeps what it made.
    if (newTextOpen) {
        processor.document.endHeld();
        newTextOpen = false;
    }
    removeChildComponent(sceneEditor.get());
    sceneEditor.reset();
    assetLibrary.setEditingSource(false);
    textPreviewDue = 0;
    luaPreviewDue = 0;
    ++luaPreviewGeneration;
    if (luaStartedPlayback) { processor.playing.store(false); }
    luaStartedPlayback = false;
    if (luaPreviewCancel != nullptr) { luaPreviewCancel->store(true); }
    for (auto* component : std::initializer_list<juce::Component*> {&composition, &viewportHeader}) { component->setVisible(true); }
    // Drop the preview of what was being edited.
    processor.prepareComposition(processor.document.project());
    resized();
    // The Scene and its tools come back down into place.
    for (auto* view : std::initializer_list<juce::Component*> {&composition, &sceneTools, &partPickTools}) {
        if (view->isVisible()) { motion::style::enter(*view, {0.0f, -6.0f}); }
    }
    showNextPreparationSettings();
}

bool MotionEditor::sceneEditorOpen() {
    if (sceneEditor == nullptr) { return false; }
    statusBar.show("An editor is open in the Scene: finish it or cancel it first.", MotionStatusBar::Kind::warning);
    sceneEditor->grabKeyboardFocus();
    return true;
}

// Draw a new source, or edit a drawn one (`asset`). The drawing is saved as
// SVG in a temporary folder and imported like any file, relinking an edit.
void MotionEditor::showDrawingEditor(motion::Id asset) {
    if (sceneEditorOpen()) { return; }
    motion::drawing::Drawing initial;
    juce::String name;
    const auto& assets = processor.document.mainProject().assets;
    if (asset != 0) {
        // Only an existing drawing opens; anything else would relink to nothing.
        const auto found = std::find_if(assets.begin(), assets.end(), [asset](const auto& item) { return item->id == asset; });
        if (found == assets.end()) { return; }
        const auto parsed = motion::drawing::fromSvg((*found)->data.toString());
        if (!parsed.has_value()) { return; }
        initial = *parsed;
        name = (*found)->name.upToLastOccurrenceOf(".", false, false);
    } else {
        const auto drawings = std::count_if(assets.begin(), assets.end(), [](const auto& item) { return item->name.startsWith("Drawing"); });
        name = "Drawing " + juce::String(static_cast<int>(drawings) + 1);
    }
    // The drawing takes over the Scene; the Scope shows it live as a beam.
    drawingAsset = asset;
    drawingMade.reset();
    auto& editor = openSceneEditor(std::make_unique<MotionDrawingEditor>(initial, name, asset != 0));
    editor.onChanged = [this] {
        if (drawingAsset == 0) { addDrawingSource(); }
        previewDrawing();
    };
    // Cancelling a new drawing takes away the source and clip it made.
    editor.onCancel = [this] {
        juce::MessageManager::callAsync([owner = juce::Component::SafePointer<MotionEditor>(this)] {
            if (owner == nullptr) { return; }
            const auto made = owner->drawingMade;
            owner->closeSceneEditor();
            if (!made.has_value()) { return; }
            owner->processor.document.edit("Discard drawing", [made](motion::Project& project) {
                project.tracks.eraseIf([&](const auto& track) { return track.id == made->second; });
                std::erase_if(project.assets, [&](const auto& item) { return item->id == made->first; });
            });
            owner->assetLibrary.refresh();
        });
    };
    // Done keeps the drawing in its source, renamed as its header says.
    editor.onDone = [this](const motion::drawing::Drawing& drawing, const juce::String& text) {
        const auto found = motion::findAsset(processor.document.project().assets, drawingAsset);
        if (found == nullptr) { return; }
        auto asset = std::make_shared<motion::Asset>(*found);
        const auto svg = motion::drawing::toSvg(drawing);
        asset->data.reset();
        asset->data.append(svg.toRawUTF8(), svg.getNumBytesAsUTF8());
        if (text != found->name.upToLastOccurrenceOf(".", false, false)) { asset->name = motion::Document::uniqueAssetName(processor.document.mainProject(), text + ".svg"); }
        if (motion::decodeAsset(*asset).failed()) {
            statusBar.show("Couldn't keep the drawing.");
            return;
        }
        juce::MessageManager::callAsync([owner = juce::Component::SafePointer<MotionEditor>(this), asset = std::shared_ptr<const motion::Asset>(asset)] {
            if (owner == nullptr) { return; }
            owner->closeSceneEditor();
            owner->processor.document.edit("Edit drawing", [asset](motion::Project& project) {
                for (auto& item : project.assets) {
                    if (item->id == asset->id) { item = asset; }
                }
            });
            owner->assetLibrary.refresh();
        });
    };
    resized();
    previewDrawing();
    editor.grabKeyboardFocus();
}

void MotionEditor::showTextEditor(SourceRequest request) {
    if (request.replacement == nullptr || sceneEditorOpen()) { return; }
    const auto& asset = *request.replacement;
    // With one sort of line ending, as the text box has them.
    auto draft = request.editedText.value_or(asset.data.toString()).replace("\r\n", "\n").replaceCharacter('\r', '\n');
    auto settings = request.textSettings.value_or(asset.textSettings);
    // Lyrics say how their words are set among them; here it shows instead.
    if (asset.lyrics != nullptr) {
        auto words = motion::timedtext::wordsOf(draft);
        draft = std::move(words.text);
        settings.parts = std::move(words.parts);
    }
    textRequest = request;
    // Other queued sources wait until the text is saved or cancelled.
    preparationSettingsOpen = true;
    auto& editor = openSceneEditor(std::make_unique<MotionTextSourceEditor>(draft, asset.name.upToLastOccurrenceOf(".", false, false), settings, request.preparationError, false,
        asset.lyrics != nullptr ? motion::timedtext::timesIn : std::function<std::vector<juce::Range<int>>(const juce::String&)>()));
    if (asset.lyrics != nullptr) { editor.setFileKind(asset.name.fromLastOccurrenceOf(".", true, false)); }
    editor.onChanged = [this] { textPreviewDue = juce::Time::getMillisecondCounterHiRes() + 120; };
    editor.onDone = [this, opened = &editor](const juce::String& text, const motion::TextSettings& chosen) {
        juce::MessageManager::callAsync([owner = juce::Component::SafePointer<MotionEditor>(this), opened, text, chosen] {
            // A second Save before this runs finds the editor already gone.
            if (owner == nullptr || owner->sceneEditor.get() != opened) { return; }
            auto next = owner->textRequest;
            owner->closeSceneEditor();
            if (owner->processor.document.generation() != next.generation) { return; }
            // The source may have changed while the editor was open (its
            // animation, an undo): build on what it is now.
            const auto& assets = owner->processor.document.project().assets;
            const auto id = next.replacement->id;
            const auto found = motion::findAsset(assets, id);
            if (found == nullptr) { owner->statusBar.show("The text source was removed while it was being edited.", MotionStatusBar::Kind::warning); return; }
            auto settings = found->textSettings;
            settings.family = chosen.family;
            settings.style = chosen.style;
            settings.alignment = chosen.alignment;
            settings.lineSpacing = chosen.lineSpacing;
            settings.tracking = chosen.tracking;
            settings.wrap = chosen.wrap;
            settings.parts = found->lyrics != nullptr ? motion::StyledParts() : chosen.parts;
            next.replacement = found;
            next.editedText = found->lyrics != nullptr ? motion::timedtext::plainFrom({text, chosen.parts}) : text;
            next.textSettings = settings;
            next.preparationError.clear();
            owner->beginSourceImport(next);
        });
    };
    resized();
    previewText();
    editor.focusText();
}

void MotionEditor::showLuaEditor(SourceRequest request) {
    if (sceneEditorOpen()) { return; }
    const auto editing = request.replacement != nullptr;
    const auto code = editing ? request.editedText.value_or(request.replacement->data.toString())
                              : request.file.loadFileAsString();
    motion::BakeSettings initial;
    initial.frameRate = processor.document.project().frameRate;
    if (editing) { initial = request.replacement->bakeSettings; }
    initial = request.retrySettings.value_or(initial);
    // The script's bpm is the project's tempo, as it is when baked.
    initial.bpm = processor.document.project().bpm;
    const auto title = (editing ? request.replacement->name : request.file.getFileName()).upToLastOccurrenceOf(".", false, false);
    luaRequest = request;
    luaSubmitted = false;
    preparationSettingsOpen = true;
    auto& editor = openSceneEditor(std::make_unique<MotionLuaSourceEditor>(code, title, initial, editing, request.preparationError));
    editor.onDone = [this, original = code](motion::BakeSettings settings, const juce::String& written) {
        if (luaSubmitted) { return; }
        auto next = luaRequest;
        next.preparationError.clear();
        if (next.replacement != nullptr) {
            next.editedText = written == original ? std::optional<juce::String>() : std::optional<juce::String>(written);
        } else if (written != original) {
            // A new file edited before it is added imports from a copy.
            const auto copy = writeTemporary("lua", next.file.getFileName(), written);
            if (!copy.has_value()) {
                statusBar.show("Couldn't save the edited script.");
                return;
            }
            next.file = *copy;
        }
        luaSubmitted = true;
        juce::MessageManager::callAsync([owner = juce::Component::SafePointer<MotionEditor>(this), next, settings] {
            if (owner == nullptr) { return; }
            owner->closeSceneEditor();
            if (owner->processor.document.generation() == next.generation) { owner->beginSourceImport(next, settings); }
        });
    };
    editor.onChanged = [this] { luaPreviewDue = juce::Time::getMillisecondCounterHiRes() + 300; };
    resized();
    editor.focusCode();
    previewLua();
    // A script shows running, as osci-render plays it, while it is written.
    luaStartedPlayback = !processor.playing.load();
    processor.playing.store(true);
}

void MotionEditor::previewLua() {
    luaPreviewDue = 0;
    const auto* editor = sceneEditorAs<MotionLuaSourceEditor>();
    if (editor == nullptr) { return; }
    if (luaPreviewCancel != nullptr) { luaPreviewCancel->store(true); }
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    luaPreviewCancel = cancel;
    auto asset = std::make_shared<motion::Asset>();
    asset->name = luaRequest.replacement != nullptr ? luaRequest.replacement->name : luaRequest.file.getFileName();
    asset->extension = ".lua";
    const auto code = editor->code();
    asset->data.append(code.toRawUTF8(), code.getNumBytesAsUTF8());
    asset->bakeSettings = editor->settings();
    const auto generation = ++luaPreviewGeneration;
    luaPreviews.addJob([owner = juce::Component::SafePointer<MotionEditor>(this), asset, cancel, generation] {
        const auto result = motion::decodeAsset(*asset, cancel.get());
        if (cancel->load()) { return; }
        juce::MessageManager::callAsync([owner, asset, result, generation] {
            if (owner == nullptr || generation != owner->luaPreviewGeneration) { return; }
            auto* editor = owner->sceneEditorAs<MotionLuaSourceEditor>();
            if (editor == nullptr) { return; }
            // A problem shows as it is found; the Scope keeps the last that ran.
            editor->showLiveProblem(result.failed() ? result.getErrorMessage() : juce::String());
            if (result.wasOk()) { owner->showLuaPreview(asset); }
        });
    });
}

// In place of the source being edited, or a new one on a track of its own
// for the whole project, as a drawing previews.
void MotionEditor::showLuaPreview(std::shared_ptr<motion::Asset> asset) {
    previewSource(asset, luaRequest.replacement != nullptr ? luaRequest.replacement->id : 0, "Script");
}

void MotionEditor::previewSource(std::shared_ptr<motion::Asset> asset, motion::Id replacing, const juce::String& trackName) {
    auto project = processor.document.project();
    if (replacing != 0) {
        asset->id = replacing;
        for (auto& item : project.assets) {
            if (item->id == replacing) { item = asset; }
        }
    } else {
        asset->id = PreviewId::asset;
        project.assets.push_back(asset);
        motion::Track track;
        track.id = PreviewId::track;
        track.name = trackName.toStdString();
        auto clip = motion::Document::makeClip(PreviewId::clip, *asset, 0);
        clip.duration = project.duration;
        track.insert(clip, project.tempo());
        project.tracks.push_back(track);
    }
    processor.prepareComposition(project);
}

// The words being written, on the output: the source is swapped in place,
// still, so typing stays quick; its animation plays once saved.
void MotionEditor::previewText() {
    textPreviewDue = 0;
    const auto* editor = sceneEditorAs<MotionTextSourceEditor>();
    if (editor == nullptr || textRequest.replacement == nullptr) { return; }
    auto asset = std::make_shared<motion::Asset>(*textRequest.replacement);
    auto text = editor->currentText();
    asset->textSettings = editor->currentSettings();
    if (asset->lyrics != nullptr) {
        text = motion::timedtext::plainFrom({text, asset->textSettings.parts});
        asset->textSettings.parts.clear();
    }
    asset->data.reset();
    asset->data.append(text.toRawUTF8(), text.getNumBytesAsUTF8());
    asset->textSettings.animation = motion::TextSettings::Animation::none;
    if (text.trim().isEmpty() || (asset->lyrics == nullptr && text.length() > motion::TextSettings::mostLetters) || motion::decodeAsset(*asset).failed()) {
        processor.prepareComposition(processor.document.project());
        return;
    }
    previewSource(asset, asset->id, {});
}

// A name for a text from its words: its first line, short ("Text" for none).
static juce::String nameForText(const juce::String& text) {
    auto line = juce::StringArray::fromLines(text.trim())[0].trim().removeCharacters("/\\:*?\"<>|");
    if (line.length() > 32) {
        line = line.substring(0, 32).trimEnd() + juce::String::fromUTF8("\xe2\x80\xa6");
    }
    return line.isEmpty() ? juce::String("Text") : line;
}

void MotionEditor::showNewTextEditor() {
    if (sceneEditorOpen()) {
        return;
    }
    newTextAsset = 0;
    newTextTrack = 0;
    newTextOpen = true;
    newTextHeld = false;
    // Centred, as a title most often is.
    motion::TextSettings settings;
    settings.alignment = 1;
    auto& editor = openSceneEditor(std::make_unique<MotionTextSourceEditor>(juce::String(), "Text", settings, juce::String(), true));
    editor.onChanged = [this] { textPreviewDue = juce::Time::getMillisecondCounterHiRes() + 120; };
    const juce::Component::SafePointer<MotionTextSourceEditor> opened(&editor);
    editor.onDone = [this, opened](const juce::String&, const motion::TextSettings&) {
        juce::MessageManager::callAsync([owner = juce::Component::SafePointer<MotionEditor>(this), opened] {
            if (owner == nullptr || opened == nullptr || owner->sceneEditor.get() != opened.getComponent()) {
                return;
            }
            owner->updateNewText();
            owner->processor.document.endHeld();
            owner->newTextOpen = false;
            owner->closeSceneEditor();
        });
    };
    editor.onCancel = [this, opened] {
        juce::MessageManager::callAsync([owner = juce::Component::SafePointer<MotionEditor>(this), opened] {
            if (owner == nullptr || opened == nullptr || owner->sceneEditor.get() != opened.getComponent()) {
                return;
            }
            // Whatever it typed goes, as one step.
            owner->processor.document.cancelHeld();
            owner->newTextOpen = false;
            owner->closeSceneEditor();
            owner->assetLibrary.refresh();
        });
    };
    resized();
    editor.focusText();
}

void MotionEditor::updateNewText() {
    textPreviewDue = 0;
    auto* editor = sceneEditorAs<MotionTextSourceEditor>();
    if (editor == nullptr || !newTextOpen) {
        return;
    }
    const auto text = editor->currentText();
    auto& document = processor.document;
    const juce::String held = "new text";
    // Every letter gone: the text goes too, in the same step (the next
    // letter brings it back).
    if (text.trim().isEmpty() && newTextAsset != 0) {
        const auto asset = newTextAsset, track = newTextTrack;
        document.editCoalesced("Add text", held, [asset, track](motion::Project& project) {
            std::erase_if(project.assets, [asset](const auto& each) { return each != nullptr && each->id == asset; });
            project.tracks.eraseIf([track](const motion::Track& each) { return each.id == track; });
        });
        newTextAsset = 0;
        newTextTrack = 0;
        assetLibrary.refresh();
        editor->repaint();
        return;
    }
    if (text.trim().isEmpty() || text.length() > motion::TextSettings::mostLetters) {
        return;
    }
    const auto stem = nameForText(text);
    editor->setSourceName(stem);
    // Its name, unique among the other sources.
    const auto taken = [&document, this](const juce::String& candidate) {
        const auto& assets = document.mainProject().assets;
        return std::any_of(assets.begin(), assets.end(), [&](const auto& asset) { return asset != nullptr && asset->id != newTextAsset && asset->name == candidate; });
    };
    auto name = stem + ".txt";
    for (int number = 2; taken(name); ++number) {
        name = stem + " " + juce::String(number) + ".txt";
    }
    auto asset = std::make_shared<motion::Asset>();
    asset->id = newTextAsset != 0 ? newTextAsset : document.newId();
    asset->name = name;
    asset->extension = ".txt";
    asset->data.append(text.toRawUTF8(), text.getNumBytesAsUTF8());
    asset->textSettings = editor->currentSettings();
    asset->textSettings.animation = motion::TextSettings::Animation::none;
    if (motion::decodeAsset(*asset).failed()) {
        sayMissingLetters(*asset);
        return;
    }
    // Undone while typing: it starts again.
    const auto& assets = document.project().assets;
    if (newTextAsset != 0 && std::none_of(assets.begin(), assets.end(), [this](const auto& each) { return each != nullptr && each->id == newTextAsset; })) {
        newTextAsset = 0;
        newTextTrack = 0;
        asset->id = document.newId();
    }
    if (newTextAsset == 0) {
        const auto at = document.project().frameTime(processor.position.load());
        auto clip = motion::Document::makeClip(document.newId(), *asset, at, document.project().openUntil(at, 0));
        motion::Track track;
        track.id = document.newId();
        track.name = stem.toStdString();
        clip.name = stem.toStdString();
        track.insert(clip, document.project().tempo());
        if (!newTextHeld) {
            document.beginHeld(held);
            newTextHeld = true;
        }
        document.editCoalesced("Add text", held, [&](motion::Project& project) {
            project.assets.push_back(asset);
            project.tracks.push_back(track);
            project.duration = std::max(project.duration, clip.timing(project.tempo()).end());
        });
        newTextAsset = asset->id;
        newTextTrack = track.id;
        assetLibrary.refresh();
        assetLibrary.selectAsset(asset->id);
        select(clip.id);
        sayMissingLetters(*asset);
        // Selecting it shows its Properties; the typing carries on here.
        editor = sceneEditorAs<MotionTextSourceEditor>();
        if (editor != nullptr) {
            editor->focusText();
        }
        return;
    }
    sayMissingLetters(*asset);
    // The words, and the names that follow them.
    document.editCoalesced("Add text", held, [&](motion::Project& project) {
        for (auto& each : project.assets) {
            if (each != nullptr && each->id == asset->id) {
                each = asset;
            }
        }
        if (project.tracks.findById(newTextTrack) != nullptr) {
            auto* track = project.tracks.changeById(newTextTrack);
            track->name = stem.toStdString();
            for (auto& clip : track->clips) {
                clip.name = stem.toStdString();
            }
        }
    });
    assetLibrary.refresh();
}

void MotionEditor::addDrawingSource() {
    const auto* editor = sceneEditorAs<MotionDrawingEditor>();
    if (editor == nullptr || editor->current().empty()) { return; }
    auto& document = processor.document;
    auto asset = std::make_shared<motion::Asset>();
    asset->id = document.newId();
    asset->name = motion::Document::uniqueAssetName(document.mainProject(), editor->currentName() + ".svg");
    asset->extension = ".svg";
    const auto svg = motion::drawing::toSvg(editor->current());
    asset->data.append(svg.toRawUTF8(), svg.getNumBytesAsUTF8());
    if (motion::decodeAsset(*asset).failed()) { return; }
    const auto at = document.project().frameTime(processor.position.load());
    auto clip = motion::Document::makeClip(document.newId(), *asset, at, document.project().openUntil(at, 0));
    motion::Track track;
    track.id = document.newId();
    track.name = editor->currentName().toStdString();
    track.insert(clip, document.project().tempo());
    document.edit("Add drawing", [&](motion::Project& project) {
        project.assets.push_back(asset);
        project.tracks.push_back(track);
        project.duration = std::max(project.duration, clip.timing(project.tempo()).end());
    });
    drawingAsset = asset->id;
    drawingMade = std::pair {asset->id, track.id};
    assetLibrary.refresh();
    assetLibrary.selectAsset(asset->id);
    select(clip.id);
}

// The drawing in progress on the output: an edited source is swapped in place;
// a new one plays on a track of its own for the whole project.
void MotionEditor::previewDrawing() {
    const auto* editor = sceneEditorAs<MotionDrawingEditor>();
    if (editor == nullptr) { return; }
    auto asset = std::make_shared<motion::Asset>();
    asset->name = "Drawing.svg";
    asset->extension = ".svg";
    const auto svg = motion::drawing::toSvg(editor->current());
    asset->data.append(svg.toRawUTF8(), svg.getNumBytesAsUTF8());
    if (editor->current().empty() || motion::decodeAsset(*asset).failed()) {
        processor.prepareComposition(processor.document.project());
        return;
    }
    previewSource(asset, drawingAsset, "Drawing");
}

void MotionEditor::extractParts(const std::map<motion::Id, MotionCompositionView::Picked>& picks, const juce::String& name) {
    const auto& project = processor.document.project();
    std::vector<motion::Document::PartSplit> splits;
    for (const auto& [clipId, chosen] : picks) {
        const auto* clip = motion::findClip(project, clipId);
        const auto asset = clip != nullptr ? motion::findAsset(project.assets, clip->asset) : nullptr;
        if (asset == nullptr) {
            statusBar.show("The clip no longer exists.", MotionStatusBar::Kind::warning);
            return;
        }
        // A generator or L-system draws each clip from the clip's own values,
        // so its parts are the ones the Scene drew; any other source's are its own.
        const auto drawnByClip = motion::generatorOf(*asset) != nullptr || motion::isFractal(asset->extension);
        const auto* drawing = drawnByClip ? composition.partDrawingOf(clipId) : motion::parts::drawingOf(*asset);
        if (drawing == nullptr && !drawnByClip && motion::parts::unavailableReason(*asset).isNotEmpty()) {
            statusBar.show(motion::parts::unavailableReason(*asset), MotionStatusBar::Kind::warning);
            return;
        }
        // The picks index the shapes the Scene showed; a drawing made since
        // then may hold others.
        if (drawing == nullptr || chosen.source == nullptr || chosen.source->drawingAt(0) != drawing) {
            statusBar.show("The object changed. Pick its parts again.", MotionStatusBar::Kind::warning);
            return;
        }
        const auto split = motion::parts::split(*drawing, chosen.shapes);
        if (!split.has_value()) {
            statusBar.show("Pick some of the object's parts, not all of them.", MotionStatusBar::Kind::warning);
            return;
        }
        // Both halves are small vector sources, prepared here so the split
        // is one step.
        const auto prepare = [&split](const juce::String& content) {
            auto made = std::make_shared<motion::Asset>();
            made->extension = split->extension;
            made->data.append(content.toRawUTF8(), content.getNumBytesAsUTF8());
            return motion::decodeAsset(*made).wasOk() ? made : nullptr;
        };
        auto part = prepare(split->part), rest = prepare(split->rest);
        if (part == nullptr || rest == nullptr) {
            statusBar.show("Couldn't prepare the parts.");
            return;
        }
        splits.push_back({clipId, std::move(part), std::move(rest), name});
    }
    std::vector<motion::Id> created;
    const auto result = processor.document.extractParts(splits, created);
    if (result.failed()) {
        statusBar.show(result.getErrorMessage());
        return;
    }
    composition.setPartMode(false);
    selectionBeforeExtract.clear();
    for (const auto& split : splits) { selectionBeforeExtract.push_back(split.clip); }
    timeline.selectClips(created);
    // The library shows the new part's source, as importing does.
    const auto* made = created.empty() ? nullptr : motion::findClip(processor.document.project(), created.front());
    assetLibrary.refresh();
    if (made != nullptr) { assetLibrary.selectAsset(made->asset); }
}

void MotionEditor::newScript() {
    static constexpr const char* script =
        "-- Runs for every point the beam draws.\n"
        "-- Return {x, y} or {x, y, z}, each -1 to 1.\n"
        "--\n"
        "-- phase      0 to 2 pi across each frame\n"
        "-- play_time  seconds since the clip began\n"
        "-- slider_a   0 to 1, animated in Properties\n"
        "--            (slider_b to slider_z too)\n"
        "\n"
        "local petals = 3 + math.floor(slider_a * 6)\n"
        "local turn = play_time * 0.5\n"
        "local r = 0.45 + 0.4 * math.cos(petals * phase)\n"
        "\n"
        "local x = r * math.cos(phase + turn)\n"
        "local y = r * math.sin(phase + turn)\n"
        "return {x, y}\n";
    // Its editor opens now or not at all: never queued behind one open.
    if (sceneEditorOpen()) { return; }
    // Named Script, or Script 2 and on beside others.
    juce::String name = "Script";
    for (int number = 2; std::any_of(processor.document.project().assets.begin(), processor.document.project().assets.end(), [&](const auto& asset) { return asset->name.upToLastOccurrenceOf(".", false, false) == name; }); ++number) {
        name = "Script " + juce::String(number);
    }
    const auto file = writeTemporary("scripts", name + ".lua", juce::String(script));
    if (!file.has_value()) {
        statusBar.show("Couldn't start a new script.");
        return;
    }
    importSourceFile(*file, 0);
}

// Examples are written to a temporary folder and imported like any file;
// the project keeps its own copy of the data.
void MotionEditor::importExample(const juce::String& resource) {
    const auto name = motion::ui::examples::fileName(resource);
    if (name.isEmpty()) { return; }
    const auto file = writeExample(resource);
    if (!file.has_value()) {
        statusBar.show("Couldn't prepare the example " + name + ".");
        return;
    }
    importSourceFile(*file, 0);
}

// The project with an effect of `type` added to `owner`, on the output.
