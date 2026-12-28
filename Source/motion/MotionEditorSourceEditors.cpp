#include "MotionEditor.h"
#include "model/PlainText.h"
#include "import/SourceDecoding.h"
#include "import/TemporaryFile.h"
#include "import/TimedTextFiles.h"
#include "ui/DrawingEditor.h"
#include "ui/LuaSourceEditor.h"
#include "ui/SceneEditing.h"
#include "ui/TextSourceEditor.h"

// The editors that open in the Scene, for drawings, text and scripts, and what
// they draw on the output as they are used.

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

bool MotionEditor::sceneEditsLeft() const {
    const auto* editing = dynamic_cast<const motion::ui::SceneEditing*>(sceneEditor.get());
    return editing != nullptr && editing->edited();
}

void MotionEditor::afterImporting(std::function<void()> then, bool kept) {
    afterImports.push_back({processor.document.generation(), std::move(then), kept});
    const juce::Component::SafePointer<MotionEditor> owner(this);
    juce::Timer::callAfterDelay(100, [owner] { if (owner != nullptr) { owner->continueAfterImports(); } });
}

void MotionEditor::continueAfterImports() {
    if (afterImports.empty() || !pendingImports.empty()) { return; }
    const auto next = std::move(afterImports.front());
    afterImports.erase(afterImports.begin());
    // What it does (a new project) may take this editor away.
    const juce::Component::SafePointer<MotionEditor> owner(this);
    if (next.generation == processor.document.generation()) { next.then(); }
    if (owner != nullptr) { owner->continueAfterImports(); }
}

bool MotionEditor::mayQuit() {
    const auto recording = std::any_of(processor.document.mainProject().assets.begin(), processor.document.mainProject().assets.end(), [this](const auto& asset) { return liveCapturing(asset->id); })
        || std::any_of(pendingImports.begin(), pendingImports.end(), [](const auto& task) { return task->capture; });
    if (quitting || (!recording && !sceneEditsLeft() && afterImports.empty())) { return true; }
    const juce::Component::SafePointer<MotionEditor> owner(this);
    const auto leave = [owner] {
        if (owner == nullptr || owner->quitting) { return; }
        if (owner->sceneEditsLeft() && !owner->justToldEditsLeft()) {
            owner->toldEditsLeft = juce::Time::getMillisecondCounterHiRes();
            owner->statusBar.show("What you're editing in the Scene can't be used as it is. Quit again to leave without it.", MotionStatusBar::Kind::warning);
            return;
        }
        owner->withRecordings([owner] {
            auto* app = juce::JUCEApplicationBase::getInstance();
            if (owner == nullptr || app == nullptr) { return; }
            owner->quitting = true;
            app->systemRequestedQuit();
        });
    };
    withSceneEdits(leave);
    return false;
}

void MotionEditor::withSceneEdits(std::function<void()> then) {
    if (!sceneEditsLeft()) {
        // A save still waiting for its edits comes first.
        if (afterImports.empty()) { then(); } else { afterImporting(std::move(then)); }
        return;
    }
    // It closes and is put in the project in calls of their own, and text and
    // scripts are then prepared.
    dynamic_cast<motion::ui::SceneEditing*>(sceneEditor.get())->finish();
    const juce::Component::SafePointer<MotionEditor> owner(this);
    afterImporting([owner, then = std::move(then)] {
        if (owner == nullptr) { return; }
        then();
        // Not after another project has opened, nor where quitting has said so.
        if (owner != nullptr && owner->sceneEditsLeft() && !owner->justToldEditsLeft()) { owner->sayEditsLeft(); }
    });
}

void MotionEditor::sayEditsLeft() {
    statusBar.show("What you're editing in the Scene can't be used as it is, so the project doesn't have it yet.", MotionStatusBar::Kind::warning);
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
        const auto parsed = motion::drawing::fromSvg(motion::plainText((*found)->data));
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
    auto draft = request.editedText.value_or(motion::plainText(asset.data)).replace("\r\n", "\n").replaceCharacter('\r', '\n');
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
    const auto code = editing ? request.editedText.value_or(motion::plainText(request.replacement->data))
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
            const auto copy = motion::writeTemporary("lua", next.file.getFileName(), written);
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
