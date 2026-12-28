#include "MotionEditor.h"
#include "import/SourceDecoding.h"
#include "live/BlenderCaptureArchive.h"

// Sources drawn as they arrive: Blender, webcams and pictures other apps
// share. Added, watched, and captured to files an export can use.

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

void MotionEditor::addLiveSound(const motion::livesound::Input& input) {
    motion::Id id = 0;
    const auto added = processor.document.addLiveSound(motion::livesound::encode(input), "Live sound", id);
    if (added.failed()) {
        statusBar.show(added.getErrorMessage());
        return;
    }
    assetLibrary.refresh();
    assetLibrary.selectAsset(id);
    libraryTabs.setSelectedIndex(0);
    timeline.insertAsset(id, -1, -1);
    processor.soundInputs().turn(id, true);
    statusBar.show(motion::findAsset(processor.document.mainProject().assets, id)->name + " added. Music modulators follow it while the playhead is over its clip.", MotionStatusBar::Kind::notice);
}

// How a live sound is, in the words a webcam has.
MotionLiveSourcePanel::Picture MotionEditor::liveSoundPicture(const motion::LiveSoundController::Sound& sound) {
    using Picture = MotionLiveSourcePanel::Picture;
    using State = motion::soundinput::State;
    Picture picture;
    picture.name = sound.name;
    if (!sound.on) {
        picture.turnsOn = sound.connected;
        if (!sound.connected) { picture.detail = "not connected"; }
        return picture;
    }
    picture.turnsOff = true;
    picture.is = Picture::Is::waiting;
    switch (sound.state) {
        case State::running:
            picture.is = Picture::Is::live;
            picture.hears = true;
            picture.records = true;
            break;
        case State::starting: picture.detail = "starting"; break;
        case State::asking:
            picture.name = sound.app ? "Waiting for you to allow this" : "Waiting for you to allow the microphone";
            picture.chooses = false;
            break;
        case State::refused:
#if JUCE_MAC
            picture.name = sound.app ? "macOS is blocking other apps' sound" : "macOS is blocking the microphone";
#elif JUCE_WINDOWS
            picture.name = "Windows is blocking the microphone";
#else
            picture.name = "You don't have permission to use the input";
#endif
            picture.is = Picture::Is::problem;
            picture.chooses = false;
#if !JUCE_LINUX
            picture.turnsOff = false;
            picture.allows = true;
#endif
            break;
        case State::unplugged: picture.detail = sound.app ? "not open" : "unplugged"; break;
        case State::busy: picture.detail = "in use by another app"; break;
        case State::asleep:
        case State::failed:
            picture.is = Picture::Is::problem;
            picture.detail = sound.app ? "couldn't be listened to" : "couldn't be opened";
            break;
    }
    return picture;
}

MotionLiveSourcePanel::Picture MotionEditor::livePicture(motion::Id id) {
    const auto sound = processor.soundInputs().sound(id);
    if (sound.has_value()) { return liveSoundPicture(*sound); }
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
            picture.name = "You don't have permission to use the camera";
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
    if (motion::livesound::isSource(asset->extension)) {
        const juce::Component::SafePointer<MotionEditor> editor(this);
        const auto chosen = motion::livesound::decode(asset->data);
        auto inputs = processor.soundInputs().inputs();
        if (motion::soundinput::System::current().hearsApps()) {
            for (auto& app : motion::soundinput::System::current().apps()) { inputs.push_back(std::move(app)); }
            inputs.push_back({"Everything playing", motion::soundinput::apps::everything});
            // The one it has, though it isn't playing now.
            if (chosen.has_value() && motion::soundinput::apps::isOne(chosen->id) && std::none_of(inputs.begin(), inputs.end(), [&](const auto& each) { return each.id == chosen->id; })) { inputs.push_back({chosen->name, chosen->id}); }
        }
        for (const auto& input : inputs) {
            choices.push_back({input.name, chosen.has_value() && chosen->id == input.id, [editor, id, input] {
                if (editor == nullptr) { return; }
                const auto changed = editor->processor.document.setLiveSoundInput(id, motion::livesound::encode({input.name, input.id}));
                if (changed.failed()) { editor->statusBar.show(changed.getErrorMessage()); }
                editor->processor.soundInputs().follow();
                editor->liveSource.refresh();
            }});
        }
        return choices;
    }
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
    return processor.blenderInputs().capturing(id) || processor.textureInputs().capturing(id) || processor.soundInputs().capturing(id);
}

juce::Result MotionEditor::recordLiveCapture(motion::Id id) {
    if (liveCapturing(id)) { return keepLiveCapture(id); }
    if (std::any_of(pendingImports.begin(), pendingImports.end(), [](const auto& task) { return task->capture; })) {
        return juce::Result::fail("Wait for the last recording to finish preparing.");
    }
    const auto source = motion::findAsset(processor.document.mainProject().assets, id);
    if (source == nullptr || source->liveIdentity == nullptr) { return juce::Result::fail("The source changed. Reopen its settings."); }
    return motion::livesound::isSource(source->extension) ? recordLiveSound(id) : motion::texture::isSource(source->extension) ? recordLivePicture(id) : processor.blenderInputs().beginCapture(id);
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
    const auto begun = processor.textureInputs().beginCapture(id, processor.getFFmpegFile(), recordingPlace(id));
    if (begun.wasOk() && !processor.playing.load()) {
        togglePlayback();
        recordingPlays = true;
    }
    return begun;
}

// Likewise a live sound, which needs no FFmpeg.
juce::Result MotionEditor::recordLiveSound(motion::Id id) {
    const auto place = recordingPlace(id);
    const auto begun = processor.soundInputs().beginCapture(id, place.blank, place.skip);
    if (begun.wasOk() && !processor.playing.load()) {
        togglePlayback();
        recordingPlays = true;
    }
    return begun;
}

motion::LiveRecording::Place MotionEditor::recordingPlace(motion::Id id) const {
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
    return where;
}

void MotionEditor::stopPlayingWithRecording() {
    if (std::exchange(recordingPlays, false) && processor.playing.load()) { togglePlayback(); }
}

void MotionEditor::withRecordings(std::function<void()> then) {
    std::vector<motion::Id> recording;
    juce::String name;
    for (const auto& asset : processor.document.mainProject().assets) {
        if (!liveCapturing(asset->id)) { continue; }
        recording.push_back(asset->id);
        name = asset->name;
    }
    // One that has stopped is still being made into a video.
    const auto preparing = std::any_of(pendingImports.begin(), pendingImports.end(), [](const auto& task) { return task->capture; });
    if (recording.empty()) {
        if (preparing) { afterImporting(std::move(then), true); } else { then(); }
        return;
    }
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto one = recording.size() == 1;
    auto sheet = std::make_unique<motion::ui::MessageSheet>("You're still recording " + (one ? name : juce::String(static_cast<int>(recording.size())) + " sources"),
        one ? "Keep it to add the recording to your project first." : "Keep them to add the recordings to your project first.", one ? "Keep it" : "Keep them",
        [owner, recording, then] {
            if (owner == nullptr) { return; }
            for (const auto id : recording) {
                // It may have ended by itself, and be kept already.
                const auto kept = owner->liveCapturing(id) ? owner->keepLiveCapture(id) : juce::Result::ok();
                if (kept.failed()) {
                    owner->statusBar.show(kept.getErrorMessage());
                    return;
                }
            }
            owner->afterImporting(then, true);
        });
    sheet->addAlternative(one ? "Discard it" : "Discard them", [owner, recording, then] {
        if (owner == nullptr) { return; }
        for (const auto id : recording) { owner->cancelLiveCapture(id); }
        then();
    });
    // Asked again (Quit twice), only the latest question shows.
    if (recordingQuestion != nullptr) { recordingQuestion->requestDismiss(); }
    recordingQuestion = motion::ui::Sheet::show(*this, std::move(sheet));
}

void MotionEditor::cancelLiveCapture(motion::Id id) {
    processor.blenderInputs().cancelCapture(id);
    processor.textureInputs().cancelCapture(id);
    processor.soundInputs().cancelCapture(id);
    stopPlayingWithRecording();
}

juce::Result MotionEditor::keepLiveCapture(motion::Id id) {
    const auto source = motion::findAsset(processor.document.mainProject().assets, id);
    if (source == nullptr || source->liveIdentity == nullptr) { return juce::Result::fail("There is no recording to keep."); }
    // Each kind of source makes its capture's file its own way, on a worker;
    // the rest is the same for all.
    std::function<juce::Result(motion::Asset&, const std::atomic<bool>&)> make;
    juce::String extension;
    auto ending = motion::CaptureEnding::none;
    if (motion::livesound::isSource(source->extension)) {
        auto recording = processor.soundInputs().finishCapture(id);
        stopPlayingWithRecording();
        if (recording == nullptr) { return juce::Result::fail("There is no recording to keep."); }
        if (recording->empty()) { return juce::Result::fail("Nothing arrived while recording."); }
        ending = recording->ending();
        // A song like any other from here on.
        extension = ".flac";
        make = [recording](motion::Asset& asset, const std::atomic<bool>&) { return recording->finish(asset.data); };
    } else if (motion::texture::isSource(source->extension)) {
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
        if (recording == nullptr) { return juce::Result::fail("There is no recording to keep."); }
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
    task->name = source->name + " recording";
    task->generation = generation;
    pendingImports.push_back(task);
    const juce::Component::SafePointer<MotionEditor> owner(this);
    imports.addJob([owner, id, identity, generation, task, extension, make, why] {
        auto asset = std::make_shared<motion::Asset>();
        asset->name = task->name;
        asset->extension = extension;
        auto result = juce::Result::fail("Recording cancelled.");
        try {
            result = make(*asset, task->cancelled);
            if (result.wasOk()) { result = motion::decodeAsset(*asset, &task->cancelled, &task->progress); }
        } catch (const std::exception& error) { result = juce::Result::fail("Couldn't keep the recording: " + juce::String(error.what())); }
        juce::MessageManager::callAsync([owner, id, identity, generation, task, asset, result, why] {
            if (owner == nullptr) { return; }
            owner->importEnded(task);
            if (task->cancelled.load() || owner->processor.document.generation() != generation) { return; }
            auto& document = owner->processor.document;
            const auto& sources = document.mainProject().assets;
            if (std::none_of(sources.begin(), sources.end(), [&](const auto& source) { return source->liveIdentity == identity; })) { return; }
            if (result.failed()) {
                // Whatever was waiting for it doesn't go on without it.
                std::erase_if(owner->afterImports, [](const auto& waiting) { return waiting.kept; });
                owner->statusBar.show(owner->videoFailure(asset->extension, result.getErrorMessage()));
                return;
            }
            asset->id = document.newId();
            document.edit("Add " + task->name, [&](motion::Project& project) { project.assets.push_back(asset); });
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
        if (asset->liveIdentity != nullptr && (processor.blenderInputs().captureEnded(asset->id) || processor.textureInputs().captureEnded(asset->id) || processor.soundInputs().captureEnded(asset->id))) { ended.push_back(asset->id); }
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
        statusBar.show(first + "The recording is now used in place of " + name, MotionStatusBar::Kind::notice, video ? "Export video" : "Export audio", [owner, video, mode, stretches] {
            if (owner == nullptr) { return; }
            if (video) { owner->exportVideo(); } else { owner->exportSignal(mode, false, stretches); }
        });
        return;
    }
    statusBar.show(first + "Recorded " + name, MotionStatusBar::Kind::notice, "Use in its clips", [owner, live, capture] {
        if (owner == nullptr) { return; }
        const auto used = owner->processor.document.drawSourceInstead(live, capture);
        if (used.failed()) { owner->statusBar.show(used.getErrorMessage()); }
    });
}
