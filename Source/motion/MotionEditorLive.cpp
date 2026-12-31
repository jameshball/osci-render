#include "MotionEditor.h"
#include "import/SourceDecoding.h"
#include "live/BlenderCaptureArchive.h"
#include "ui/InputChannels.h"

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
        say(Message::failed("Every Blender port (51600 to 51699) is in use. Remove a Blender source to add another."));
        return;
    }
    motion::Id id = 0;
    const auto added = document.addBlenderSource(motion::Document::uniqueAssetName(document.mainProject(), "Blender"), settings, id);
    if (added.failed()) {
        say(Message::failed(added.getErrorMessage()));
        return;
    }
    assetLibrary.refresh();
    assetLibrary.selectAsset(id);
    libraryTabs.setSelectedIndex(0);
    timeline.insertAsset(id, -1, -1);
    if (!listenToBlender(id, true)) { return; }
    statusBar.show("Blender source added, listening on port " + juce::String(settings.port) + ". Its settings are in Properties.");
}

// Says so, until it does, when it can't listen.
bool MotionEditor::listenToBlender(motion::Id id, bool on) {
    const auto result = processor.blenderInputs().listen(id, on);
    if (result.failed()) {
        say(Message::failed(result.getErrorMessage()).about("listening " + juce::String(id)).whilst([this, id] {
            return motion::findAsset(processor.document.mainProject().assets, id) != nullptr && !processor.blenderInputs().listening(id);
        }));
    }
    return result.wasOk();
}

void MotionEditor::showLiveSettings(motion::Id id) {
    if (assetLibrary.onSelectUses) { assetLibrary.onSelectUses(id); }
    if (liveSource.isShowing()) {
        osci::RevealOptions options;
        options.margin = motion::style::padding;
        propertyInspector.reveal(liveSource, options);
    }
}

void MotionEditor::beginRecording(motion::Id id) {
    const auto begun = recordLiveCapture(id);
    if (begun.failed()) { say(Message::failed(begun.getErrorMessage()).about("record")); } else { messages.settle("record"); }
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
        say(Message::failed(added.getErrorMessage()));
        return;
    }
    assetLibrary.refresh();
    assetLibrary.selectAsset(id);
    libraryTabs.setSelectedIndex(0);
    timeline.insertAsset(id, -1, -1);
    if (webcam) { processor.textureInputs().turn(id, true); }
    statusBar.show(motion::findAsset(processor.document.mainProject().assets, id)->name + " added. Its settings are in Properties.");
}

void MotionEditor::addLiveSound(const motion::livesound::Input& input) {
    motion::Id id = 0;
    const auto added = processor.document.addLiveSound(motion::livesound::encode(input), "Live sound", id);
    if (added.failed()) {
        say(Message::failed(added.getErrorMessage()));
        return;
    }
    assetLibrary.refresh();
    assetLibrary.selectAsset(id);
    libraryTabs.setSelectedIndex(0);
    timeline.insertAsset(id, -1, -1);
    processor.soundInputs().turn(id, true);
    const auto name = motion::findAsset(processor.document.mainProject().assets, id)->name;
    // By itself it moves nothing: what follows it is one step away.
    if (followsTheMusic(processor.document.project())) {
        statusBar.show(name + " added. What follows the music follows it while the playhead is over its clip.");
        return;
    }
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto stillSo = [this, id] { return processor.document.assetUses(id) > 0 && !followsTheMusic(processor.document.project()); };
    say(Message::offer(name + " added. A Music modulator makes things follow it.").named(name).within(processor.document.editingComposition()).whilst(stillSo).with("Add one", [owner] {
        if (owner == nullptr) { return; }
        owner->libraryTabs.setSelectedIndex(2);
        owner->modulatorLibrary.add(motion::ModulationWaveform::soundtrack, motion::MusicFollows::hits);
        // With something to drop it on in Properties, where the live sound was.
        const auto& project = owner->processor.document.project();
        const auto now = owner->processor.position.load();
        for (const auto& track : project.tracks) {
            if (track.kind != motion::TrackKind::visual || track.locked || !motion::trackIsAudible(project, track)) { continue; }
            const auto here = std::find_if(track.clips.begin(), track.clips.end(), [&](const auto& clip) {
                const auto* generator = motion::generatorFor(project, clip.id);
                return clip.contains(now, project.tempo()) && (generator == nullptr || generator->category != motion::GeneratorCategory::light);
            });
            if (here != track.clips.end()) { return owner->timeline.selectClips({here->id}); }
        }
    }));
}

// Whether anything here moves with the music already: a modulator, or a shape
// made of it.
bool MotionEditor::followsTheMusic(const motion::Project& project) {
    if (std::any_of(project.modulators.begin(), project.modulators.end(), [](const auto& each) { return each.shape.waveform == motion::ModulationWaveform::soundtrack; })) { return true; }
    return std::any_of(project.assets.begin(), project.assets.end(), [](const auto& asset) {
        const auto* generator = motion::generatorOf(*asset);
        return generator != nullptr && generator->category == motion::GeneratorCategory::music;
    });
}

// "Webcam, Desk Microphone and Scarlett".
static juce::String listed(const juce::StringArray& names) { return names.size() < 2 ? names[0] : names.joinIntoString(", ", 0, names.size() - 1) + " and " + names[names.size() - 1]; }

// What stands for a live source beside words about it.
static motion::icons::Icon pictureOf(const juce::String& extension) { return motion::livesound::isSource(extension) ? motion::icons::Icon::note : motion::icons::Icon::videocam; }

std::optional<MotionEditor::UsedInput> MotionEditor::usedInput(motion::Id id) const {
    if (processor.document.assetUses(id) == 0) { return std::nullopt; }
    const auto sound = processor.soundInputs().sound(id);
    if (sound.has_value()) { return UsedInput {sound->name, sound->on, sound->connected}; }
    const auto webcam = processor.textureInputs().webcam(id);
    return webcam.has_value() ? std::optional(UsedInput {webcam->name, webcam->on, webcam->connected}) : std::nullopt;
}

static constexpr const char* inputsOff = "inputs off";
static constexpr const char* inputsMissing = "inputs missing";

// A microphone or camera is never on just because a project opened, which can
// look as if it's broken: says so, with the way to turn it on, or that it isn't
// plugged in, and then again once it is.
void MotionEditor::offerInputs() {
    awaitedInputs.clear();
    offeredInputs.clear();
    juce::StringArray names, missing;
    auto picture = motion::icons::Icon::note;
    for (const auto& asset : processor.document.mainProject().assets) {
        const auto input = asset->liveIdentity != nullptr ? usedInput(asset->id) : std::nullopt;
        if (!input.has_value() || input->on) { continue; }
        if (!input->connected) {
            awaitedInputs.push_back(asset->id);
            missing.addIfNotAlreadyThere(input->name);
            continue;
        }
        if (offeredInputs.empty()) { picture = pictureOf(asset->extension); }
        offeredInputs.emplace_back(asset->id, input->name);
        names.addIfNotAlreadyThere(input->name);
    }
    if (missing.isEmpty()) {
        messages.settle(inputsMissing);
    } else {
        say(Message::needsYou("This project uses " + listed(missing) + (missing.size() == 1 ? ", which isn't connected." : ", which aren't connected.")).named(listed(missing)).about(inputsMissing));
    }
    if (names.isEmpty()) {
        messages.settle(inputsOff);
        return;
    }
    const auto one = names.size() == 1;
    const juce::Component::SafePointer<MotionEditor> owner(this);
    say(Message::offer("This project uses " + listed(names) + (one ? ", which is off." : ", which are off.")).named(listed(names)).about(inputsOff).drawn(picture).with(one ? "Turn it on" : "Turn them on", [owner, off = offeredInputs] {
        if (owner == nullptr) { return; }
        auto& sounds = owner->processor.soundInputs();
        // Those that are still as it said.
        for (const auto& [id, name] : off) {
            const auto now = owner->usedInput(id);
            if (!now.has_value() || now->on || now->name != name) { continue; }
            if (sounds.sound(id).has_value()) { sounds.turn(id, true); } else { owner->processor.textureInputs().turn(id, true); }
        }
    }));
}

void MotionEditor::followInputs() {
    if (awaitedInputs.empty() && offeredInputs.empty()) { return; }
    // Closed, there is nothing to keep true.
    if (!messages.saying(inputsOff)) { offeredInputs.clear(); }
    const auto changed = std::any_of(offeredInputs.begin(), offeredInputs.end(), [this](const auto& offered) {
        const auto now = usedInput(offered.first);
        return !now.has_value() || now->on || now->name != offered.second;
    });
    const auto waiting = messages.saying(inputsMissing);
    const auto arrived = std::any_of(awaitedInputs.begin(), awaitedInputs.end(), [this, waiting](motion::Id id) {
        const auto now = usedInput(id);
        return now.has_value() ? now->connected && !now->on : waiting;
    });
    if (changed || arrived) { offerInputs(); }
}

// One that stops by itself, whatever is selected: nothing else would say why
// the picture has stopped moving.
void MotionEditor::watchInputs() {
    const auto gone = [](const juce::String& name, bool app, bool busy, bool failed) {
        return name + (busy ? " is in use by another app." : failed ? " stopped working." : app ? " has closed." : " was unplugged.") + " It carries on once it's back.";
    };
    const auto about = [](motion::Id id) { return "input " + juce::String(id); };
    // Until it is back, or isn't wanted any more.
    const auto lost = [this, about](motion::Id id, const juce::String& name, const juce::String& what) {
        say(Message::needsYou(what).named(name).about(about(id)).whilst([this, id] {
            const auto input = usedInput(id);
            return input.has_value() && input->on;
        }));
    };
    const auto back = [this, about](motion::Id id, const juce::String& name) {
        messages.settle(about(id));
        statusBar.show(name + " is back.");
    };
    processor.soundInputs().onLost = [lost, gone](motion::Id id, const auto& sound) {
        using State = motion::soundinput::State;
        lost(id, sound.name, gone(sound.name, sound.app, sound.state == State::busy, sound.state == State::failed));
    };
    processor.textureInputs().onLost = [lost, gone](motion::Id id, const auto& webcam) {
        using State = motion::camera::State;
        lost(id, webcam.name, gone(webcam.name, false, webcam.state == State::busy, webcam.state == State::failed));
    };
    processor.soundInputs().onReturned = [this] { offerInputs(); };
    processor.soundInputs().onBack = [back](motion::Id id, const auto& sound) { back(id, sound.name); };
    processor.textureInputs().onBack = [back](motion::Id id, const auto& webcam) { back(id, webcam.name); };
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
            // Nothing at all is coming in: a muted input, or an app that has paused.
            picture.hears = !sound.silent;
            if (sound.silent) { picture.detail = sound.app ? "nothing playing" : "silent"; }
            picture.records = true;
            if (sound.channels > 1) { picture.inputs = motion::livesound::said(sound.listenedTo); }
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
            // Another app's sound is allowed apart from the microphone, so another
            // can still be chosen.
            picture.is = Picture::Is::problem;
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

// A sound card's inputs, to choose which a live sound listens to.
void MotionEditor::chooseInputs(motion::Id id, juce::Component& anchor) {
    const auto sound = processor.soundInputs().sound(id);
    if (!sound.has_value() || sound->channels < 2) { return; }
    auto panel = std::make_unique<motion::ui::InputChannels>(sound->channels, sound->listenedTo);
    const juce::Component::SafePointer<MotionEditor> owner(this);
    panel->level = [owner, id](int channel) { return owner != nullptr ? owner->processor.soundInputs().loudest(id, channel) : 0.0f; };
    panel->listened = [owner, id, before = sound->listenedTo] {
        const auto now = owner != nullptr ? owner->processor.soundInputs().sound(id) : std::nullopt;
        return now.has_value() && now->channels > 0 ? now->listenedTo : before;
    };
    panel->onChoose = [owner, id](const std::vector<int>& channels) {
        if (owner == nullptr) { return; }
        const auto asset = motion::findAsset(owner->processor.document.mainProject().assets, id);
        auto input = asset != nullptr ? motion::livesound::decode(asset->data) : std::nullopt;
        if (!input.has_value()) { return; }
        input->channels = channels;
        const auto changed = owner->processor.document.setLiveSoundInput(id, motion::livesound::encode(*input));
        if (changed.failed()) { owner->say(Message::hint(changed.getErrorMessage())); }
        owner->processor.soundInputs().follow();
        owner->liveSource.refresh();
    };
    showPopover(std::move(panel), getLocalArea(&anchor, anchor.getLocalBounds()), Placement::below);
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
                if (changed.failed()) { editor->say(Message::hint(changed.getErrorMessage())); }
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
            if (chosen.failed()) { owner->say(Message::hint(chosen.getErrorMessage())); }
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

// What Record records: a sound, webcam or shared picture along with every
// other that is on and in use, so they line up. Blender's goes by itself, as
// it plays by Blender's time and not the timeline's.
std::vector<motion::Id> MotionEditor::recordedWith(motion::Id id) {
    std::vector<motion::Id> result {id};
    const auto alongside = [](const motion::Asset& asset) { return asset.liveIdentity != nullptr && (motion::livesound::isSource(asset.extension) || motion::texture::isSource(asset.extension)); };
    const auto& assets = processor.document.mainProject().assets;
    const auto source = motion::findAsset(assets, id);
    if (source == nullptr || !alongside(*source)) { return result; }
    for (const auto& asset : assets) {
        if (asset->id != id && alongside(*asset) && processor.document.assetUses(asset->id) > 0 && livePicture(asset->id).records) { result.push_back(asset->id); }
    }
    return result;
}

void MotionEditor::goToRecord() {
    if (const auto on = processor.soundInputs().on(); !on.empty()) { showLiveSettings(on.front()); }
}

juce::Result MotionEditor::recordLiveCapture(motion::Id id) {
    if (liveCapturing(id)) {
        for (const auto each : take.has_value() ? take->recording : std::vector<motion::Id> {id}) {
            const auto kept = liveCapturing(each) ? keepLiveCapture(each) : juce::Result::fail({});
            if (kept.failed()) { tookOne(each, 0, kept.getErrorMessage()); }
        }
        return juce::Result::ok();
    }
    if (std::any_of(pendingImports.begin(), pendingImports.end(), [](const auto& task) { return task->capture; })) {
        return juce::Result::fail("Wait for the last recording to finish preparing.");
    }
    const auto& assets = processor.document.mainProject().assets;
    const auto source = motion::findAsset(assets, id);
    if (source == nullptr || source->liveIdentity == nullptr) { return juce::Result::fail("The source changed. Reopen its settings."); }
    const auto together = recordedWith(id);
    const auto isPicture = [&](motion::Id each) { return motion::texture::isSource(motion::findAsset(assets, each)->extension); };
    const juce::Component::SafePointer<MotionEditor> owner(this);
    if (std::any_of(together.begin(), together.end(), isPicture) && !ffmpegReady([owner, id] {
            if (owner == nullptr) { return; }
            owner->beginRecording(id);
        })) { return juce::Result::ok(); }
    // Recorded along with the timeline: played from the playhead if it wasn't
    // playing, and each placed so it starts where its clip does.
    auto withTimeline = false;
    for (const auto each : together) {
        auto begun = juce::Result::ok();
        if (processor.soundInputs().sound(each).has_value()) {
            const auto place = recordingPlace(each);
            begun = processor.soundInputs().beginCapture(each, place.blank, place.skip);
            withTimeline = true;
        } else if (isPicture(each)) {
            begun = processor.textureInputs().beginCapture(each, processor.getFFmpegFile(), recordingPlace(each));
            withTimeline = true;
        } else {
            begun = processor.blenderInputs().beginCapture(each);
        }
        if (begun.failed()) {
            for (const auto one : together) { cancelCapture(one); }
            return begun;
        }
    }
    take = Take {processor.document.generation(), together};
    if (withTimeline && !processor.playing.load()) {
        togglePlayback();
        recordingPlays = true;
    }
    return juce::Result::ok();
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
    // Or inside a composition that's there.
    if (!place.has_value()) {
        for (const auto& [start, end] : processor.soundInputs().spansOf(id)) {
            if (end > time && (!place.has_value() || start < place->start)) { place = motion::ClipTiming(start, end); }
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
    // The rest of what is being recorded goes on.
    if (take.has_value() && std::any_of(take->recording.begin(), take->recording.end(), [this](motion::Id id) { return liveCapturing(id); })) { return; }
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
                    owner->tookOne(id, 0, kept.getErrorMessage());
                    owner->say(Message::failed(kept.getErrorMessage()).about("record"));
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

void MotionEditor::cancelCapture(motion::Id id) {
    processor.blenderInputs().cancelCapture(id);
    processor.textureInputs().cancelCapture(id);
    processor.soundInputs().cancelCapture(id);
}

void MotionEditor::cancelLiveCapture(motion::Id id) {
    const auto together = std::exchange(take, std::nullopt);
    cancelCapture(id);
    if (together.has_value()) { for (const auto each : together->recording) { cancelCapture(each); } }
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
    if (take.has_value() && std::erase(take->recording, id) > 0) { take->preparing.push_back(id); }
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
            if (task->cancelled.load() || owner->processor.document.generation() != generation) {
                owner->tookOne(id, 0, {});
                return;
            }
            auto& document = owner->processor.document;
            const auto& sources = document.mainProject().assets;
            if (std::none_of(sources.begin(), sources.end(), [&](const auto& source) { return source->liveIdentity == identity; })) {
                owner->tookOne(id, 0, {});
                return;
            }
            if (result.failed()) {
                // Whatever was waiting for it doesn't go on without it.
                std::erase_if(owner->afterImports, [](const auto& waiting) { return waiting.kept; });
                owner->tookOne(id, 0, owner->videoFailure(asset->extension, result.getErrorMessage()));
                return;
            }
            asset->id = document.newId();
            document.edit("Add " + task->name, [&](motion::Project& project) { project.assets.push_back(asset); });
            owner->assetLibrary.refresh();
            owner->assetLibrary.selectAsset(asset->id);
            owner->libraryTabs.setSelectedIndex(0);
            owner->tookOne(id, asset->id, why);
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
        if (kept.failed()) { tookOne(id, 0, kept.getErrorMessage()); }
    }
    // One whose clip has gone, and its recording with it, isn't waited for.
    if (!take.has_value()) { return; }
    for (const auto id : std::vector<motion::Id>(take->recording)) {
        if (!liveCapturing(id)) { tookOne(id, 0, {}); }
    }
}

// Recordings in their live sources' clips. One that went on past the end of
// the composition is asked about: cut to fit, the rest would be lost without a
// word.
void MotionEditor::useRecordings(const motion::Document::Replacements& recordings, std::function<void()> then) {
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto use = [owner, recordings, then](bool whole) {
        if (owner == nullptr) { return; }
        const auto used = owner->processor.document.drawSourcesInstead(recordings, whole);
        if (used.failed()) {
            owner->say(Message::hint(used.getErrorMessage()));
            return;
        }
        if (then) { then(); }
    };
    std::optional<double> longer;
    for (const auto& [live, capture] : recordings) { longer = std::max(longer, processor.document.longerThanItsClip(live, capture)); }
    if (!longer.has_value()) {
        use(false);
        return;
    }
    const auto length = juce::String(motion::recordedFor(*longer)), now = juce::String(motion::recordedFor(processor.document.project().duration));
    auto sheet = std::make_unique<motion::ui::MessageSheet>("The recording is longer than the composition",
        "It lasts to " + length + ", and the composition ends at " + now + ". Make the composition longer, and what's on screen at the end stays for the rest of it.", "Make it " + length, [use] { use(true); });
    sheet->addAlternative("Keep it at " + now, [use] { use(false); });
    motion::ui::Sheet::show(*this, std::move(sheet));
}

void MotionEditor::tookOne(motion::Id live, motion::Id capture, const juce::String& why) {
    auto& document = processor.document;
    if (!take.has_value() || take->generation != document.generation()) {
        take.reset();
        return;
    }
    std::erase(take->recording, live);
    std::erase(take->preparing, live);
    if (capture != 0) { take->kept.emplace_back(live, capture); }
    if (why.isNotEmpty()) { take->why << (take->why.isEmpty() ? "" : " ") << why; }
    // Said once the last of them is done, so one click uses them all.
    if (!take->recording.empty() || !take->preparing.empty()) { return; }
    const auto done = *std::exchange(take, std::nullopt);
    if (done.kept.empty()) {
        if (done.why.isNotEmpty()) { say(Message::failed(done.why).about("record")); }
        return;
    }
    motion::Document::Replacements used;
    juce::StringArray names;
    auto picture = motion::icons::Icon::note;
    for (const auto& [source, recording] : done.kept) {
        const auto asset = motion::findAsset(document.mainProject().assets, source);
        if (asset == nullptr || document.assetUses(source) == 0) { continue; }
        if (used.empty()) { picture = pictureOf(asset->extension); }
        used.emplace_back(source, recording);
        names.add(asset->name);
    }
    if (used.empty()) {
        captureForExport = 0;
        if (done.why.isNotEmpty()) { say(Message::needsYou(done.why + " It's in the library.")); }
        return;
    }
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto first = done.why.isNotEmpty() ? done.why + " " : juce::String();
    const auto name = listed(names);
    // One that stopped by itself is a problem, for full screen to tell of too.
    const auto saying = [first, name, picture](const juce::String& words) {
        auto message = first.isEmpty() ? Message::offer(words + name).named(name) : Message::needsYou(first + words + name);
        return std::move(message).drawn(picture);
    };
    // Recorded to export with: their clips draw them straight away.
    if (std::any_of(used.begin(), used.end(), [this](const auto& each) { return each.first == captureForExport; }) && captureForExportGeneration == document.generation()) {
        captureForExport = 0;
        const auto video = captureForVideo;
        const auto mode = captureForSignal;
        const auto stretches = captureForSignalStretches;
        useRecordings(used, [this, owner, saying, used, video, mode, stretches] {
            // Until they aren't (undone), or an export has begun.
            const auto stillSo = [this, used] {
                return exportState == nullptr && std::all_of(used.begin(), used.end(), [this](const auto& each) { return processor.document.assetUses(each.first) == 0 && processor.document.assetUses(each.second) > 0; });
            };
            say(saying(used.size() == 1 ? "The recording is now used in place of " : "The recordings are now used in place of ").whilst(stillSo).with(video ? "Export video" : "Export audio", [owner, video, mode, stretches] {
                if (owner == nullptr) { return; }
                if (video) { owner->exportVideo(); } else { owner->exportSignal(mode, false, stretches); }
            }));
        });
        return;
    }
    // Those whose clips still draw the live source, and whose recording is
    // still here.
    const auto left = [this, used] {
        auto still = used;
        std::erase_if(still, [this](const auto& each) { return processor.document.assetUses(each.first) == 0 || motion::findAsset(processor.document.mainProject().assets, each.second) == nullptr; });
        return still;
    };
    say(saying("Recorded ").whilst([left] { return !left().empty(); }).with(used.size() == 1 ? "Use in its clips" : "Use in their clips", [owner, left] {
        if (owner != nullptr) { owner->useRecordings(left(), {}); }
    }));
}
