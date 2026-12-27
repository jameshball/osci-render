#pragma once

#include "../import/TimedTextFiles.h"
#include "../import/SourceDecoding.h"
#include "../import/SceneBuilder.h"
#include "../import/FbxReader.h"
#include "../import/SceneFile.h"
#include "../model/EnumNames.h"
#include "../model/ProjectFile.h"
#include "../model/LightPresets.h"
#include "../model/ModulationGraph.h"
#include "../model/Particles.h"
#include "../model/PropertySchema.h"
#include "../model/Vec3.h"
#include "../../video/InstalledFFmpeg.h"
#include <map>
#include <set>

namespace motion::cli {
// FFmpeg as the app has it: its own, or one this computer had already, which
// reads a video source as the app does.
inline juce::File appFFmpeg() {
#if JUCE_WINDOWS
    const juce::String name = "ffmpeg.exe";
#else
    const juce::String name = "ffmpeg";
#endif
#if JUCE_MAC
    const juce::String folder = "Application Support/osci-render";
#else
    const juce::String folder = "osci-render";
#endif
    const auto own = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile(folder).getChildFile(name);
    if (own.existsAsFile()) { return own; }
    static const auto installed = [] {
        auto settings = osci::SettingsStore::forProductGlobals("osci-motion");
        return osci::video::installed::find(settings);
    }();
    return installed != juce::File() ? installed : own;
}

// A project described in JSON, built as it would be built by hand in the app:
// each object a clip on its own track, from a generator (a box, a sphere, a
// light) or a file, with its properties set and keyed ("solid": 0 makes a
// solid or a grid a wireframe; "solid": 100 makes a flat shape hide what is
// behind it). Kept as text, a scene is made again exactly whatever the
// project format comes to be.
// "description": what it is, shown under its name on the start screen;
// "picture": a time whose frame `make` has the app draw as its picture.
//
//   {
//     "name": "Ball", "duration": 8, "fps": 60, "bpm": 120, "sampleRate": 192000, "beam": {"intensity": 20},
//     "camera": {"lookAt": "Ball",
//                "properties": {"position.z": 4}, "keys": {"position.x": [[0, -1], [8, 1, "linear"]]}},
//     "objects": [
//       {"name": "Ball", "generator": "sphere", "properties": {"generator.radius": 0.3, "solid": 0}},
//       {"name": "Teapot", "file": "teapot.obj", "start": 2, "duration": 4},
//       {"name": "Flame", "generator": "pointLight", "preset": "fire", "properties": {"position.y": 1}}
//     ]
//   }
//
// Keys are [time, value] with an optional interpolation: hold, linear,
// smooth (the default), cubic, spring (with its wobble in % and the seconds
// it settles in: [2, 30, "spring", 25, 0.5]) or, on position.y, hop (with its
// height in %: [2, 0, "hop", 100]); or a curve as an expression of t (seconds
// into the clip), keyed every so often with its slope:
//   "keys": {"position.x": {"expression": "1.2 * cos(2 * pi * t / 8)", "every": 0.5}}
// Expressions have + - * /, sin cos tan asin acos atan2 sqrt pow exp abs
// min max floor clamp smoothstep, pi, t, and the recipe's own names:
//   "define": {"turn": "2 * pi * t / 16"}
// A camera can follow a path, looking at a point, both expressions of t:
//   "camera": {"path": {"position": ["4 * cos(turn)", "2", "4 * sin(turn)"], "look": ["0", "0", "0"], "every": 0.05}}
// Steady motion is better a modulator than keys: an LFO (sine, triangle,
// saw, square, smooth noise or held noise) at a rate in Hz, or a cycle every
// so many "beats" of the recipe's tempo, starting `phase` of a cycle in,
// routed to properties of objects or the camera, each by its own amount
// (added, or multiplied with "mode": "multiply"):
//   "modulators": [{"name": "Spin", "waveform": "saw", "rate": 0.125, "phase": 0.5,
//                   "routes": [{"to": "Box", "property": "rotation.y", "amount": 180}]}]
// A modulator with "waveform": "soundtrack" follows the soundtrack's loudness
// (0 to 1), or with "band": "bass", "mids" or "highs" that band's; with
// "hits": true it jumps to 1 at each drum or stab instead ("sensitivity" 0 to
// 100; "rise" before it, "hold" at the top and "fall", in seconds; "even":
// true for all of them as high), or with "steps": true goes on by 1 at each,
// in "settle" seconds, and stays; with "track": "Drums" it listens to that track of sound by itself,
// even muted; and "scope" drives the Scope's beam (intensity, glow...). A route
// with an "effect" ("Ripple") drives that effect on what it's to, and one
// with no "amount" has the one the app would give it.
// More, object by object:
//   {"name": "Title", "text": "Title", "typography": {"family": "", "bold": true, "align": "centre",
//    "tracking": 0.05, "animation": "rise", "characterDelay": 0.05, "characterDuration": 0.4, "hold": 30,
//    "words": [{"text": "Title", "family": "Georgia", "bold": true, "size": 160}]}}   (words of it set their own way; size in percent)
//   {"name": "Song", "file": "song.wav"}                      (an audio file: a soundtrack track)
//   {"name": "Words", "file": "song.lrc", "typography": {"align": "centre", "wrap": 24}}   (lyrics or subtitles: .lrc, .srt, .vtt, .ass;
//    "lines": "cut", "type", "draw", "morph" or "fade" is how one gives way to the next;
//    "lyrics.unsung" is how bright words are before they are sung, in percent)
//   {"name": "Willow", "generator": "particles", "particles": {"way": "burst", "look": "dot", "from": "Another", "seed": 3}, "properties": {"particles.weight": 22}}
//    ("way" is "burst", "jet", "fall" or "drift"; "look" "dot", "glitter", "snowflake", "circle" or "ripple"; "from" an object of particles before it)
//   {"name": "Sketch", "file": "sketch.lua", "bake": {"duration": 4, "pointsPerFrame": 2048}}
//   {"name": "Dragon 5", "file": "dragon.lsystem", "fractalDepth": 5, "track": "Dragon", "start": 4, "duration": 1}
//   {"name": "Loop", "file": "loop.mp4", "raster": {"mode": "hilbert", "shading": "density", "threshold": 0.1, "invert": false,
//    "resolution": 256, "pointsPerFrame": 4096, "frameRate": 30}}   (an image or a video, traced as Import does)
//   (objects naming the same "track" share it, one after another, and blend where they overlap: "blend" is "morph",
//   "fade", "draw" or {"kind": "morph", "pieces": 24}; "offset" starts one that far into its
//   source, "rate" plays it faster or slower)
//   {"name": "Star", "generator": "star", "in": 0.5, "out": {"kind": "morph", "seconds": 1}}   (comes in out of nothing, and goes to
//   nothing: "fade", "draw", or "morph", which opens out of a dot, in "pieces")
//   "effects": [{"type": "vortex", "properties": {"strength": 1}, "keys": {"strength": [[0, 1], [2, 0]]}}]
// "effects" on the recipe itself apply to everything. Several cameras, cut
// between in time (each cut {"camera", "start", "duration"}):
//   "cameras": [{"name": "Wide", ...as "camera"...}, {"name": "Close", ...}],
//   "cuts": [{"camera": "Wide", "start": 0, "duration": 2}, {"camera": "Close", "start": 2, "duration": 2}]
// Groups move what is in them together, as the app's do: each has its own
// properties, keys and effects (keyed in the project's time), sits in an
// earlier group if it names a "parent", and an object or a camera joins one
// by naming it. Modulators drive a group, and cameras look at one, by name:
//   "groups": [{"name": "Car", "properties": {"position.y": -0.3}, "keys": {"rotation.z": [[0, 0], [2, 3]]}},
//              {"name": "Body", "parent": "Car"}],
//   "objects": [{"name": "Shell", "file": "car.obj", "group": "Body"}, ...]
// A whole 3D scene, an FBX file or as osci-motion's Blender extension writes it, brings its
// objects, motion and cameras; "looks" set the properties of its objects, by
// name ("*" is all of them), and its duration is the recipe's if none is given:
//   "scene": {"file": "launch.osciscene", "skip": ["Cube"], "looks": {"*": {"simplify": 50}, "Smoke": {"edges": 0}}}
// It's centred and sized to fit, as the app does it, by where its points are.
// "place" fixes that instead, so that whatever is in it, what's beside it stays
// beside it: the point of the file (Y up) that is put in the middle, and how
// many times bigger it's made ({"unit": 1} keeps the file's own measurements):
//   "scene": {"file": "launch.osciscene", "place": {"x": 0, "y": 1, "z": 0, "unit": 0.5}}
// Files are found beside the recipe.
// A field or a property that doesn't exist, a value outside the property's
// range, or a name two things share where one is meant, is a mistake that
// would draw something else without saying so: it fails, naming it.
class Recipe {
public:
    // Recipes are named <scene>.recipe.json.
    static bool isRecipe(const juce::File& file) { return file.getFileName().endsWithIgnoreCase(".recipe.json"); }

    // The project a recipe file makes, read back as a saved project would be:
    // what is drawn from a recipe is what is drawn from the file it writes.
    static juce::Result read(const juce::File& file, Project& project) {
        juce::var recipe;
        const auto parsed = juce::JSON::parse(file.loadFileAsString(), recipe);
        if (parsed.failed()) { return juce::Result::fail("It isn't JSON: " + parsed.getErrorMessage()); }
        Project built;
        const auto made = build(recipe, file.getParentDirectory(), built);
        if (made.failed()) { return made; }
        return Document::prepareLoad(Document::save(built), project);
    }
    static juce::Result build(const juce::var& recipe, const juce::File& folder, Project& project) {
        Recipe builder(folder, project);
        return builder.make(recipe);
    }

private:
    Recipe(const juce::File& folder, Project& project) : folder(folder), project(project) {}

    juce::Result make(const juce::var& recipe) {
        if (!recipe.isObject()) { return juce::Result::fail("A recipe is a JSON object."); }
        const auto known = onlyHas(recipe, {"name", "description", "picture", "duration", "fps", "bpm", "beatsPerBar", "timeDisplay", "sampleRate", "export", "define", "beam", "groups", "scene", "objects", "camera", "cameras", "cuts", "effects", "modulators"});
        if (known.failed()) { return known; }
        if (recipe.hasProperty("name")) { project.name = recipe["name"].toString(); }
        // What it is, under its name on the start screen.
        project.description = recipe["description"].toString().trim();
        if (project.description.length() > Project::longestDescription) { return juce::Result::fail("A description is up to " + juce::String(Project::longestDescription) + " characters."); }
        project.duration = number(recipe, "duration", 8);
        project.frameRate = number(recipe, "fps", 60);
        project.bpm = number(recipe, "bpm", 120);
        project.beatsPerBar = static_cast<int>(number(recipe, "beatsPerBar", 4));
        // "beats": the timeline in bars and beats, where a new tempo moves
        // cuts, markers and clips with the music.
        const auto display = recipe["timeDisplay"].toString();
        if (display.isNotEmpty() && display != "seconds" && display != "frames" && display != "beats") { return juce::Result::fail("Time shows as seconds, frames or beats."); }
        project.timeDisplay = display == "beats" ? TimeDisplay::beats : display == "frames" ? TimeDisplay::frames : TimeDisplay::seconds;
        // The rate the beam is drawn at (192 kHz unless said).
        project.sampleRate = number(recipe, "sampleRate", Project::defaultSampleRate);
        if (!Project::validSampleRate(project.sampleRate)) { return juce::Result::fail("A sample rate is 22050 to 768000 Hz."); }
        // How it exports: {"width", "height", "codec", "crf", "soundtrack", "transparent"}.
        const auto& exporting = recipe["export"];
        if (exporting.isObject()) {
            const auto exportKnown = onlyHas(exporting, {"width", "height", "codec", "crf", "soundtrack", "transparent"});
            if (exportKnown.failed()) { return juce::Result::fail("export: " + exportKnown.getErrorMessage()); }
            auto& settings = project.exportSettings;
            settings.width = static_cast<int>(number(exporting, "width", settings.width));
            settings.height = static_cast<int>(number(exporting, "height", settings.height));
            settings.codec = static_cast<int>(number(exporting, "codec", settings.codec));
            settings.crf = static_cast<int>(number(exporting, "crf", settings.crf));
            settings.soundtrack = exporting.hasProperty("soundtrack") ? static_cast<bool>(exporting["soundtrack"]) : settings.soundtrack;
            settings.transparent = static_cast<bool>(exporting["transparent"]);
            if (!settings.valid()) { return juce::Result::fail("Export settings are a frame of 64 to 8192 px, a codec 0-4 and a CRF of 0-51."); }
        }
        // Names for parts of expressions, used by any expression after.
        const auto* defined = recipe["define"].getDynamicObject();
        if (defined != nullptr) {
            for (const auto& [name, text] : defined->getProperties()) {
                juce::String error;
                const juce::Expression expression(text.toString(), error);
                if (error.isNotEmpty()) { return juce::Result::fail("define " + name.toString() + ": " + error); }
                definitions[name.toString()] = expression;
            }
        }
        // The beam's settings (intensity, persistence...), steady.
        const auto* beamSettings = recipe["beam"].getDynamicObject();
        if (beamSettings != nullptr) {
            for (const auto& [name, value] : beamSettings->getProperties()) { project.beam.properties[name.toString().toStdString()] = Curve(static_cast<double>(value)); }
        }
        const auto* groups = recipe["groups"].getArray();
        if (groups != nullptr) {
            for (const auto& group : *groups) {
                const auto added = addGroup(group);
                if (added.failed()) { return juce::Result::fail(group["name"].toString() + ": " + added.getErrorMessage()); }
            }
        }
        if (recipe.hasProperty("scene")) {
            const auto added = addScene(recipe["scene"], recipe.hasProperty("duration"));
            if (added.failed()) { return juce::Result::fail("scene: " + added.getErrorMessage()); }
        }
        const auto* objects = recipe["objects"].getArray();
        if (!recipe.hasProperty("scene") && (objects == nullptr || objects->isEmpty())) { return juce::Result::fail("A recipe needs \"objects\" to draw."); }
        for (int index = 0; objects != nullptr && index < objects->size(); ++index) {
            const auto& object = objects->getReference(index);
            const auto added = addObject(object);
            if (added.failed()) { return juce::Result::fail(juce::String(object["name"].toString()) + ": " + added.getErrorMessage()); }
        }
        if (recipe.hasProperty("camera")) {
            const auto added = addCamera(recipe["camera"]);
            if (added.failed()) { return juce::Result::fail("camera: " + added.getErrorMessage()); }
        }
        const auto* cameras = recipe["cameras"].getArray();
        if (cameras != nullptr) {
            for (const auto& camera : *cameras) {
                const auto added = addCamera(camera);
                if (added.failed()) { return juce::Result::fail(camera["name"].toString() + ": " + added.getErrorMessage()); }
            }
        }
        const auto* cuts = recipe["cuts"].getArray();
        if (cuts != nullptr) {
            for (const auto& item : *cuts) {
                const auto cutKnown = onlyHas(item, {"camera", "start", "duration"});
                if (cutKnown.failed()) { return juce::Result::fail("cuts: " + cutKnown.getErrorMessage()); }
                const auto missing = "A cut is to a camera by its name, not \"" + item["camera"].toString() + "\".";
                Id camera = 0;
                const auto found = meant(item["camera"].toString(), missing, camera);
                if (found.failed()) { return found; }
                if (std::none_of(project.cameras.begin(), project.cameras.end(), [&](const Camera& candidate) { return candidate.id == camera; })) { return juce::Result::fail(missing); }
                CameraCut cut;
                cut.id = next++;
                cut.camera = camera;
                cut.start = number(item, "start", 0);
                cut.duration = number(item, "duration", 1);
                if (!(cut.duration > 0) || cut.start < 0) { return juce::Result::fail("A cut starts at 0 or later and lasts a while."); }
                project.cameraCuts.push_back(cut);
            }
            // Cuts that meet are written as a start and a duration, which can
            // end a rounding error after the next cut starts. The app's cuts
            // meet exactly, and a project whose cuts overlap loses one when
            // it's read, so a cut that runs that little over is trimmed to
            // meet the next; one that overlaps it more is a mistake.
            constexpr double roundingError = 1.0e-6;
            std::sort(project.cameraCuts.begin(), project.cameraCuts.end(), [](const auto& left, const auto& right) { return left.start < right.start; });
            for (std::size_t index = 1; index < project.cameraCuts.size(); ++index) {
                auto& previous = project.cameraCuts[index - 1];
                const auto start = project.cameraCuts[index].start;
                if (previous.end() <= start) { continue; }
                if (previous.end() - start > roundingError || start <= previous.start) {
                    return juce::Result::fail("Cuts can't overlap: the cut at " + juce::String(start) + " s starts before the one at " + juce::String(previous.start) + " s ends.");
                }
                previous.duration = spanUntil(previous.start, start);
            }
        }
        if (recipe.hasProperty("effects")) {
            const auto added = addEffects(project.effects, recipe["effects"], project.duration);
            if (added.failed()) { return juce::Result::fail("effects: " + added.getErrorMessage()); }
        }
        const auto* modulators = recipe["modulators"].getArray();
        if (modulators != nullptr) {
            for (const auto& modulator : *modulators) {
                const auto added = addModulator(modulator);
                if (added.failed()) { return juce::Result::fail(modulator["name"].toString() + ": " + added.getErrorMessage()); }
            }
        }
        return checkProperties();
    }

    // Every property set, keyed or driven is one its target has, and every
    // value is in its range (the app would hold it to the nearest end).
    juce::Result checkProperties() const {
        juce::StringArray problems;
        const auto check = [&](Id id, const juce::String& name, const PropertyMap& properties) {
            for (const auto& [property, curve] : properties) {
                const auto spec = specFor(project, id, property);
                if (!spec.has_value()) { problems.addIfNotAlreadyThere(name + " has no \"" + juce::String(property) + "\""); continue; }
                const auto outside = [&](double value) { return !spec->contains(value); };
                const auto& keys = curve.keyframes();
                const auto key = std::find_if(keys.begin(), keys.end(), [&](const auto& candidate) { return outside(candidate.value); });
                const auto wrong = key != keys.end() ? std::optional(key->value) : keys.empty() && outside(curve.evaluateBase(0)) ? std::optional(curve.evaluateBase(0)) : std::nullopt;
                if (wrong.has_value()) { problems.add(name + "'s " + juce::String(property) + " is " + juce::String(spec->minimum) + " to " + juce::String(spec->maximum) + ", not " + juce::String(*wrong)); }
            }
        };
        const auto checkEffects = [&](const juce::String& owner, const std::vector<EffectInstance>& effects) {
            for (const auto& effect : effects) { check(effect.id, (owner.isEmpty() ? juce::String() : owner + ": ") + juce::String(effect.name), effect.properties); }
        };
        check(beamIdentity, "The beam", project.beam.properties);
        checkEffects({}, project.effects);
        for (const auto& group : project.groups) { check(group.id, group.name, group.properties); checkEffects(group.name, group.effects); }
        for (const auto& track : project.tracks) {
            for (const auto& clip : track.clips) { check(clip.id, clip.name, clip.properties); checkEffects(clip.name, clip.effects); }
        }
        for (const auto& camera : project.cameras) { check(camera.id, camera.name, camera.properties); }
        for (const auto& route : project.routes) {
            if (!specFor(project, route.target, route.property).has_value()) { problems.addIfNotAlreadyThere("A modulator drives \"" + juce::String(route.property) + "\", which its target hasn't got"); }
        }
        return problems.isEmpty() ? juce::Result::ok() : juce::Result::fail(problems.joinIntoString("; ") + ". \"osci-motion properties <name>\" lists what something has.");
    }

    // What a name is given to: only one thing, if anything is to be meant by it.
    void call(const juce::String& name, Id id) {
        if (name.isNotEmpty() && !named.try_emplace(name, id).second) { repeated.insert(name); }
    }
    juce::Result meant(const juce::String& name, const juce::String& missing, Id& id) const {
        if (repeated.contains(name)) { return juce::Result::fail("More than one thing is called \"" + name + "\"."); }
        const auto found = named.find(name);
        if (found == named.end()) { return juce::Result::fail(missing); }
        id = found->second;
        return juce::Result::ok();
    }

    // A field nothing reads would be left out of what is drawn without saying
    // so (a misspelt "keys"), so it is a mistake.
    static juce::Result onlyHas(const juce::var& given, std::initializer_list<const char*> fields) {
        const auto* object = given.getDynamicObject();
        if (object == nullptr) { return juce::Result::ok(); }
        juce::StringArray known;
        for (const auto* field : fields) { known.add(field); }
        for (const auto& [name, value] : object->getProperties()) {
            if (!known.contains(name.toString())) { return juce::Result::fail("There is no \"" + name.toString() + "\" here. It can have " + known.joinIntoString(", ") + "."); }
        }
        return juce::Result::ok();
    }

    static double number(const juce::var& object, const char* name, double otherwise) {
        return object.hasProperty(name) ? static_cast<double>(object[name]) : otherwise;
    }

    juce::Result addScene(const juce::var& settings, bool timed) {
        const auto known = onlyHas(settings, {"file", "skip", "looks", "place"});
        if (known.failed()) { return known; }
        const auto file = folder.getChildFile(settings["file"].toString());
        scene3d::Scene scene;
        const auto read = file.hasFileExtension("fbx") ? scene3d::readFbx(file, scene) : scene3d::SceneFile::read(file, scene);
        if (read.failed()) { return read; }
        if (const auto* skipped = settings["skip"].getArray()) {
            std::erase_if(scene.objects, [&](const auto& object) { return skipped->contains(object.name); });
        }
        scene3d::BuiltScene built;
        std::optional<SceneFrame> place;
        if (settings.hasProperty("place")) {
            const auto& wanted = settings["place"];
            const auto placeKnown = onlyHas(wanted, {"x", "y", "z", "unit"});
            if (placeKnown.failed()) { return juce::Result::fail("place: " + placeKnown.getErrorMessage()); }
            place = SceneFrame {number(wanted, "x", 0), number(wanted, "y", 0), number(wanted, "z", 0), number(wanted, "unit", 1)};
            if (!place->valid()) { return juce::Result::fail("A scene's \"unit\" is more than 0."); }
        }
        const auto made = scene3d::build(scene, file.getFileNameWithoutExtension(), built, nullptr, nullptr, place);
        if (made.failed()) { return made; }
        if (!timed) { project.duration = built.duration; }
        const auto& looks = settings["looks"];
        for (auto& object : built.objects) {
            for (const auto& name : {juce::String("*"), object.asset->name}) {
                const auto* values = looks[juce::Identifier(name)].getDynamicObject();
                if (values == nullptr) { continue; }
                for (const auto& value : values->getProperties()) {
                    const auto found = object.properties.find(value.name.toString().toStdString());
                    if (found == object.properties.end()) { return juce::Result::fail(object.asset->name + " has no \"" + value.name.toString() + "\"."); }
                    found->second = Curve(static_cast<double>(value.value));
                }
            }
        }
        const auto before = project.tracks.size();
        const auto group = scene3d::addTo(project, built, 0, [this] { return next++; });
        named[built.name] = group;
        for (auto track = before; track < project.tracks.size(); ++track) { named.try_emplace(juce::String(project.tracks[track].name), project.tracks[track].clips.front().id); }
        for (const auto& camera : project.cameras) { named.try_emplace(juce::String(camera.name), camera.id); }
        return juce::Result::ok();
    }

    juce::Result addGroup(const juce::var& settings) {
        const auto known = onlyHas(settings, {"name", "parent", "properties", "keys", "effects"});
        if (known.failed()) { return known; }
        Group group;
        group.id = next++;
        const auto name = settings["name"].toString();
        if (name.isEmpty()) { return juce::Result::fail("A group needs a \"name\"."); }
        if (named.contains(name)) { return juce::Result::fail("Something else is already called \"" + name + "\"."); }
        group.name = name.toStdString();
        if (settings.hasProperty("parent")) {
            const auto parent = groupNamed(settings["parent"].toString());
            if (parent == 0) { return juce::Result::fail("A group's parent is a group named before it, not \"" + settings["parent"].toString() + "\"."); }
            group.parent = parent;
        }
        const auto set = setProperties(group.properties, settings, project.duration);
        if (set.failed()) { return set; }
        if (settings.hasProperty("effects")) {
            const auto added = addEffects(group.effects, settings["effects"], project.duration);
            if (added.failed()) { return juce::Result::fail("effects: " + added.getErrorMessage()); }
        }
        project.groups.push_back(group);
        named[name] = group.id;
        return juce::Result::ok();
    }
    // The group of a name (0 if no group has it).
    Id groupNamed(const juce::String& name) const {
        const auto found = named.find(name);
        return found != named.end() && findGroup(project, found->second) != nullptr ? found->second : 0;
    }
    // The group an object or a camera names to join (0 for none).
    juce::Result joinedGroup(const juce::var& settings, Id& group) const {
        group = 0;
        if (!settings.hasProperty("group")) { return juce::Result::ok(); }
        group = groupNamed(settings["group"].toString());
        return group != 0 ? juce::Result::ok() : juce::Result::fail("There is no group \"" + settings["group"].toString() + "\".");
    }

    juce::Result addObject(const juce::var& object) {
        const auto known = onlyHas(object, {"name", "generator", "file", "text", "typography", "preset", "start", "duration", "offset", "rate", "track", "blend", "in", "out", "lines", "particles", "group", "properties", "keys", "effects", "fractalDepth", "bake", "raster"});
        if (known.failed()) { return known; }
        auto asset = std::make_shared<Asset>();
        asset->id = next++;
        const auto generator = object["generator"].toString();
        const auto file = object["file"].toString();
        if (object.hasProperty("text")) {
            const auto text = object["text"].toString();
            asset->data.append(text.toRawUTF8(), text.getNumBytesAsUTF8());
            asset->name = (object["name"].toString().isNotEmpty() ? object["name"].toString() : juce::String("Text")) + ".txt";
            asset->extension = ".txt";
            const auto typed = typography(object["typography"], asset->textSettings);
            if (typed.failed()) { return typed; }
            const auto styled = styledWords(object["typography"]["words"], text, asset->textSettings);
            if (styled.failed()) { return styled; }
        } else if (generator.isNotEmpty()) {
            const auto* definition = findGenerator(generator.toStdString());
            if (definition == nullptr) { return juce::Result::fail("There is no generator \"" + generator + "\"."); }
            asset->name = juce::String(definition->name.data(), definition->name.size());
            asset->extension = juce::String(generatorExtension.data(), generatorExtension.size());
            asset->data.append(definition->id.data(), definition->id.size());
        } else if (file.isNotEmpty()) {
            const auto source = folder.getChildFile(file);
            if (linksFromDisk(source)) {
                asset->linked = source;
            } else if (!source.loadFileAsData(asset->data)) {
                return juce::Result::fail("Couldn't read " + source.getFullPathName() + ".");
            }
            asset->name = source.getFileName();
            asset->extension = source.getFileExtension().toLowerCase();
            if (timedtext::isFile(asset->extension)) {
                const auto kept = lyricsFromFile(*asset);
                if (kept.failed()) { return kept; }
                const auto typed = typography(object["typography"], asset->textSettings);
                if (typed.failed()) { return typed; }
            }
        } else {
            return juce::Result::fail("An object needs a \"generator\", a \"file\" or \"text\".");
        }
        // How deep an L-system grows.
        if (object.hasProperty("fractalDepth")) {
            asset->fractalDepth = static_cast<int>(object["fractalDepth"]);
            if (asset->fractalDepth < 0 || asset->fractalDepth > 15) { return juce::Result::fail("A fractal's depth is 0 to 15."); }
        }
        // How a script is run to draw it.
        const auto& bake = object["bake"];
        if (bake.isObject()) {
            const auto bakeKnown = onlyHas(bake, {"duration", "frameRate", "pointsPerFrame"});
            if (bakeKnown.failed()) { return juce::Result::fail("bake: " + bakeKnown.getErrorMessage()); }
            asset->bakeSettings.duration = number(bake, "duration", asset->bakeSettings.duration);
            asset->bakeSettings.frameRate = number(bake, "frameRate", asset->bakeSettings.frameRate);
            asset->bakeSettings.pointsPerFrame = static_cast<int>(number(bake, "pointsPerFrame", asset->bakeSettings.pointsPerFrame));
            const auto invalid = asset->bakeSettings.validate();
            if (!invalid.empty()) { return juce::Result::fail(juce::String(invalid)); }
        }
        // How an image or a video is traced.
        const auto& raster = object["raster"];
        if (raster.isObject()) {
            const auto rasterKnown = onlyHas(raster, {"mode", "shading", "lines", "smooth", "threshold", "invert", "resolution", "pointsPerFrame", "frameRate"});
            if (rasterKnown.failed()) { return juce::Result::fail("raster: " + rasterKnown.getErrorMessage()); }
            auto& settings = asset->rasterSettings;
            const auto mode = raster.getProperty("mode", "contours").toString();
            const auto known = enumNamed<RasterSettings::Mode>(RasterSettings::modeNames, mode.toStdString());
            if (!known.has_value()) { return juce::Result::fail("A raster's mode is sketch, contours, scanlines or hilbert."); }
            settings.mode = *known;
            settings.lines = number(raster, "lines", settings.lines);
            settings.smooth = static_cast<bool>(raster.getProperty("smooth", settings.smooth));
            const auto shading = raster.getProperty("shading", "density").toString();
            if (shading != "density" && shading != "colour") { return juce::Result::fail("A raster's shading is density or colour."); }
            settings.shading = shading == "colour" ? RasterSettings::Shading::colour : RasterSettings::Shading::density;
            settings.threshold = number(raster, "threshold", settings.threshold);
            settings.invert = static_cast<bool>(raster.getProperty("invert", settings.invert));
            settings.resolution = static_cast<int>(number(raster, "resolution", settings.resolution));
            settings.pointsPerFrame = static_cast<std::size_t>(number(raster, "pointsPerFrame", static_cast<double>(settings.pointsPerFrame)));
            settings.videoFrameRate = number(raster, "frameRate", settings.videoFrameRate);
            const auto invalid = settings.validate();
            if (!invalid.empty()) { return juce::Result::fail(juce::String(invalid)); }
        }
        const auto decoded = decodeAsset(*asset, nullptr, nullptr, appFFmpeg());
        if (decoded.failed()) { return decoded; }
        auto clip = Document::makeClip(next++, *asset, number(object, "start", 0));
        const auto name = object["name"].toString();
        if (name.isNotEmpty()) { clip.name = name.toStdString(); }
        // A sound plays as long as it is unless told otherwise.
        clip.duration = number(object, "duration", asset->audio != nullptr ? std::min(clip.duration, project.duration - clip.start) : project.duration - clip.start);
        // Where in its source it starts playing, and how fast.
        clip.offset = number(object, "offset", clip.offset);
        clip.rate = number(object, "rate", clip.rate);
        if (!std::isfinite(clip.offset) || clip.offset < 0) { return juce::Result::fail("A clip's offset is 0 or more seconds."); }
        if (!std::isfinite(clip.rate) || clip.rate <= 0) { return juce::Result::fail("A clip's rate is more than 0."); }
        // How it comes in where it overlaps the clip before it on its track:
        // "morph", "fade" or "draw", or {"kind": "morph", "pieces": 24}.
        if (object.hasProperty("blend")) {
            const auto read = blendFrom(object["blend"], "blend", {"kind", "pieces"}, clip.blend);
            if (read.failed()) { return read; }
        }
        for (const auto& [name, fade] : {std::pair("in", &clip.fadeIn), std::pair("out", &clip.fadeOut)}) {
            if (!object.hasProperty(name)) { continue; }
            const auto& given = object[name];
            if (given.isObject()) {
                const auto read = blendFrom(given, name, {"kind", "seconds", "pieces"}, fade->how);
                if (read.failed()) { return read; }
            }
            fade->length = given.isObject() ? number(given, "seconds", 1) : number(object, name, 0);
            if (!std::isfinite(fade->length) || fade->length < 0) { return juce::Result::fail("How long a clip takes to come in or go out is 0 or more seconds."); }
        }
        if (object.hasProperty("particles")) {
            const auto& chosen = object["particles"];
            const auto* kind = generatorOf(*asset);
            if (kind == nullptr || kind->kind != GeneratorKind::particles) { return juce::Result::fail("Only the particles generator has \"particles\"."); }
            const auto particlesKnown = onlyHas(chosen, {"way", "look", "from", "seed"});
            if (particlesKnown.failed()) { return juce::Result::fail("particles: " + particlesKnown.getErrorMessage()); }
            const auto way = enumNamed<particles::Way>(particles::wayNames, chosen.getProperty("way", "burst").toString().toStdString());
            const auto look = enumNamed<particles::Look>(particles::lookNames, chosen.getProperty("look", "dot").toString().toStdString());
            if (!way.has_value()) { return juce::Result::fail("Particles burst, jet, fall or drift."); }
            const auto before = [this](const juce::String& name) {
                Id id = 0;
                for (const auto& track : project.tracks) {
                    for (const auto& other : track.clips) {
                        if (juce::String(other.name) == name) { id = other.id; }
                    }
                }
                return id;
            };
            // Any other word is the name of what they are drawn as.
            const auto asObject = look.value_or(particles::Look::clip) == particles::Look::clip;
            const auto* drawnAs = asObject ? findClip(project, before(chosen["look"].toString())) : nullptr;
            if (asObject && (drawnAs == nullptr || !hasOwnLines(project.assets, *drawnAs))) { return juce::Result::fail("Particles are drawn as a dot, glitter, snowflake, circle or ripple, or by name as an object before this one."); }
            const auto from = chosen.getProperty("from", {}).toString();
            if (from.isNotEmpty()) {
                clip.particles.from = before(from);
                if (clip.particles.from == 0) { return juce::Result::fail("There is no object \"" + from + "\" before this one for particles to come out of."); }
            }
            Document::startParticles(clip, particles::startOf(*way, comesOutOfParticles(project.assets, project, clip)));
            if (drawnAs != nullptr) {
                Document::drawParticlesAs(clip, drawnAs->id);
            } else {
                clip.particles.look = *look;
            }
            clip.particles.seed = static_cast<int>(number(chosen, "seed", clip.particles.seed));
        }
        if (object.hasProperty("lines")) {
            const auto lines = enumNamed<LineChange>(lineChangeNames, object["lines"].toString().toStdString());
            if (asset->lyrics == nullptr) { return juce::Result::fail("Only lyrics and subtitles have lines."); }
            if (!lines.has_value()) { return juce::Result::fail("Lines cut, type, draw, morph or fade."); }
            clip.lines = *lines;
        }
        const auto set = setProperties(clip.properties, object, clip.duration);
        if (set.failed()) { return set; }
        if (object.hasProperty("effects")) {
            if (asset->audio != nullptr) { return juce::Result::fail("A sound has no effects."); }
            const auto added = addEffects(clip.effects, object["effects"], clip.duration);
            if (added.failed()) { return juce::Result::fail("effects: " + added.getErrorMessage()); }
        }
        Id group = 0;
        const auto joined = joinedGroup(object, group);
        if (joined.failed()) { return joined; }
        project.assets.push_back(asset);
        call(name, clip.id);
        // Objects naming the same "track" share it, one after another.
        const auto trackName = object["track"].toString();
        const auto shared = trackName.isEmpty() ? project.tracks.end() : std::find_if(project.tracks.begin(), project.tracks.end(), [&](const Track& candidate) { return candidate.name == trackName.toStdString(); });
        if (shared != project.tracks.end()) {
            auto& track = itemAt(project.tracks, static_cast<std::size_t>(std::distance(project.tracks.begin(), shared)));
            if (track.kind != (asset->audio != nullptr ? TrackKind::audio : TrackKind::visual) || !track.insertBlending(clip, project.tempo())) { return juce::Result::fail("It doesn't fit on the track \"" + trackName + "\" (it covers another clip, or it's another kind)."); }
            if (object.hasProperty("group") && track.group != group) { return juce::Result::fail("Clips on the track \"" + trackName + "\" are in one group."); }
        } else {
            Track track;
            track.id = next++;
            track.name = trackName.isNotEmpty() ? trackName.toStdString() : clip.name;
            track.kind = asset->audio != nullptr ? TrackKind::audio : TrackKind::visual;
            track.group = group;
            track.insert(clip, project.tempo());
            project.tracks.push_back(track);
        }
        const auto preset = object["preset"].toString();
        if (preset.isEmpty()) { return juce::Result::ok(); }
        for (const auto candidate : lightPresets) {
            if (preset.equalsIgnoreCase(juce::String(lightPresetName(candidate).data()))) {
                applyLightPreset(project, clip.id, candidate, [this] { return next++; });
                return juce::Result::ok();
            }
        }
        return juce::Result::fail("There is no light preset \"" + preset + "\".");
    }

    juce::Result addCamera(const juce::var& settings) {
        const auto known = onlyHas(settings, {"name", "lookAt", "group", "path", "properties", "keys"});
        if (known.failed()) { return known; }
        Camera camera;
        camera.id = next++;
        const auto target = settings["lookAt"].toString();
        if (target.isNotEmpty()) {
            const auto found = meant(target, "There is no object \"" + target + "\" to look at.", camera.target);
            if (found.failed()) { return found; }
        }
        const auto set = setProperties(camera.properties, settings, project.duration);
        if (set.failed()) { return set; }
        const auto joined = joinedGroup(settings, camera.parent);
        if (joined.failed()) { return joined; }
        if (settings.hasProperty("path")) {
            const auto followed = cameraPath(camera, settings["path"]);
            if (followed.failed()) { return juce::Result::fail("path: " + followed.getErrorMessage()); }
        }
        const auto name = settings["name"].toString();
        if (name.isNotEmpty()) { camera.name = name.toStdString(); }
        project.cameras.push_back(camera);
        call(name.isNotEmpty() ? name : juce::String("camera"), camera.id);
        return juce::Result::ok();
    }

    juce::Result addModulator(const juce::var& settings) {
        const auto known = onlyHas(settings, {"name", "waveform", "rate", "beats", "phase", "band", "hits", "steps", "sensitivity", "rise", "hold", "fall", "even", "settle", "track", "routes"});
        if (known.failed()) { return known; }
        Modulator modulator;
        modulator.id = next++;
        modulator.name = settings["name"].toString().toStdString();
        if (modulator.name.empty()) { return juce::Result::fail("A modulator needs a \"name\"."); }
        const auto waveform = settings["waveform"].toString();
        const std::array<std::pair<const char*, ModulationWaveform>, 7> waveforms {{{"sine", ModulationWaveform::sine}, {"triangle", ModulationWaveform::triangle},
            {"saw", ModulationWaveform::saw}, {"square", ModulationWaveform::square}, {"smooth noise", ModulationWaveform::noiseSmooth}, {"held noise", ModulationWaveform::noiseHold},
            {"soundtrack", ModulationWaveform::soundtrack}}};
        const auto found = std::find_if(waveforms.begin(), waveforms.end(), [&](const auto& entry) { return waveform.isEmpty() ? entry.second == ModulationWaveform::sine : waveform.equalsIgnoreCase(entry.first); });
        if (found == waveforms.end()) { return juce::Result::fail("A waveform is sine, triangle, saw, square, smooth noise, held noise or soundtrack, not \"" + waveform + "\"."); }
        modulator.shape.waveform = found->second;
        modulator.shape.rateHz = number(settings, "rate", 1);
        if (settings.hasProperty("beats")) {
            modulator.shape.tempoSync = true;
            modulator.shape.beatsPerCycle = number(settings, "beats", 1);
        }
        modulator.shape.phase = number(settings, "phase", 0);
        const auto band = settings["band"].toString();
        if (band.isNotEmpty()) {
            const auto named = std::find_if(modulationBandNames.begin(), modulationBandNames.end(), [&](const char* name) { return band.equalsIgnoreCase(name); });
            if (named == modulationBandNames.end()) { return juce::Result::fail("A band is all, bass, mids or highs, not \"" + band + "\"."); }
            modulator.shape.band = static_cast<ModulationBand>(named - modulationBandNames.begin());
        }
        modulator.shape.follows = settings.getProperty("steps", false) ? MusicFollows::steps : settings.getProperty("hits", false) ? MusicFollows::hits : MusicFollows::loudness;
        modulator.shape.sensitivity = number(settings, "sensitivity", modulator.shape.sensitivity);
        modulator.shape.fall = number(settings, "fall", modulator.shape.fall);
        modulator.shape.rise = number(settings, "rise", modulator.shape.rise);
        modulator.shape.hold = number(settings, "hold", modulator.shape.hold);
        modulator.shape.even = settings.getProperty("even", false);
        modulator.shape.settle = number(settings, "settle", modulator.shape.settle);
        if ((settings.hasProperty("rise") || settings.hasProperty("hold") || settings.hasProperty("even")) && modulator.shape.follows != MusicFollows::hits) { return juce::Result::fail("Only a modulator with \"hits\" has a \"rise\", a \"hold\" or \"even\"."); }
        if (settings.hasProperty("settle") && modulator.shape.follows != MusicFollows::steps) { return juce::Result::fail("Only a modulator with \"steps\" has a \"settle\"."); }
        if (modulator.shape.follows != MusicFollows::loudness && modulator.shape.waveform != ModulationWaveform::soundtrack) { return juce::Result::fail("Only a \"soundtrack\" modulator has \"hits\" or \"steps\"."); }
        const auto track = settings["track"].toString();
        if (track.isNotEmpty()) {
            if (modulator.shape.waveform != ModulationWaveform::soundtrack) { return juce::Result::fail("Only a \"soundtrack\" modulator listens to a \"track\"."); }
            const auto tracks = audioTracks(project);
            const auto named = std::find_if(tracks.begin(), tracks.end(), [&track](const auto& item) { return track == juce::String(item.second); });
            if (named == tracks.end()) { return juce::Result::fail("There is no track of sound called \"" + track + "\" to listen to."); }
            modulator.shape.track = named->first;
        }
        if (!modulator.shape.valid()) { return juce::Result::fail("Its rate is 0.001-1000 Hz, or a cycle every 0.0625-64 \"beats\", its phase is 0-1 of a cycle, its \"fall\" 0.02-10 seconds, and its \"rise\", \"hold\" and \"settle\" 0-5."); }
        const auto* routes = settings["routes"].getArray();
        if (routes == nullptr || routes->isEmpty()) { return juce::Result::fail("A modulator needs \"routes\" to drive."); }
        for (const auto& item : *routes) {
            const auto routeKnown = onlyHas(item, {"to", "effect", "property", "amount", "mode"});
            if (routeKnown.failed()) { return juce::Result::fail("routes: " + routeKnown.getErrorMessage()); }
            const auto to = item["to"].toString();
            ModulationRoute route;
            const auto target = meant(to, "There is no object \"" + to + "\" to drive (or a camera, or \"scope\").", route.target);
            if (target.failed()) { return target; }
            const auto effect = item["effect"].toString();
            if (effect.isNotEmpty()) {
                const auto* effects = findEffectOwner(std::as_const(project), route.target);
                const auto is = [&effect](const EffectInstance& candidate) { return effect.equalsIgnoreCase(juce::String(candidate.name)) || effect.equalsIgnoreCase(juce::String(candidate.type)); };
                const auto on = effects != nullptr ? std::count_if(effects->begin(), effects->end(), is) : 0;
                if (on != 1) { return juce::Result::fail(on == 0 ? "\"" + to + "\" has no effect \"" + effect + "\"." : "\"" + to + "\" has more than one effect \"" + effect + "\"."); }
                route.target = std::find_if(effects->begin(), effects->end(), is)->id;
            }
            route.id = next++;
            route.modulator = modulator.id;
            route.property = item["property"].toString().toStdString();
            route.amount = item.hasProperty("amount") ? number(item, "amount", 1) : Document::routeAmount(project, route.target, route.property, modulator.shape);
            route.mode = item["mode"].toString().equalsIgnoreCase("multiply") ? ModulationMode::multiply : ModulationMode::add;
            if (!route.valid()) { return juce::Result::fail("A route is {\"to\", \"property\", \"amount\"}."); }
            project.routes.push_back(route);
        }
        project.modulators.push_back(modulator);
        return juce::Result::ok();
    }

    // "morph", "fade" or "draw", or an object with that as its "kind" and how
    // many "pieces".
    static juce::Result blendFrom(const juce::var& given, const juce::String& name, std::initializer_list<const char*> fields, ClipBlend& blend) {
        if (given.isObject()) {
            const auto known = onlyHas(given, fields);
            if (known.failed()) { return juce::Result::fail(name + ": " + known.getErrorMessage()); }
        }
        const auto kind = enumNamed<BlendKind>(blendKindNames, (given.isObject() ? given.getProperty("kind", blendKindNames[static_cast<std::size_t>(blend.kind)]) : given).toString().toStdString());
        if (!kind.has_value()) { return juce::Result::fail("\"" + name + "\" is by morph, fade or draw."); }
        blend.kind = *kind;
        blend.pieces = static_cast<int>(number(given, "pieces", blend.pieces));
        if (blend.pieces < 1 || blend.pieces > ClipBlend::mostPieces) { return juce::Result::fail("A morph has 1 to 200 pieces."); }
        return juce::Result::ok();
    }

    // Effects in order, each of a type with its parameters set and keyed.
    juce::Result addEffects(std::vector<EffectInstance>& effects, const juce::var& list, double duration) {
        const auto* items = list.getArray();
        if (items == nullptr) { return juce::Result::fail("Effects are a list of {\"type\", \"properties\", \"keys\"}."); }
        for (const auto& item : *items) {
            const auto effectKnown = onlyHas(item, {"type", "name", "properties", "keys"});
            if (effectKnown.failed()) { return effectKnown; }
            const auto type = item["type"].toString();
            const auto* definition = effectDefinition(type.toStdString());
            if (definition == nullptr) { return juce::Result::fail("There is no effect \"" + type + "\"."); }
            auto effect = makeEffect(next++, *definition);
            if (item.hasProperty("name")) { effect.name = item["name"].toString().toStdString(); }
            for (const auto* key : {"properties", "keys"}) {
                const auto* given = item[key].getDynamicObject();
                if (given != nullptr) {
                    for (const auto& [property, value] : given->getProperties()) {
                        if (!effect.properties.contains(property.toString().toStdString())) { return juce::Result::fail(type + " has no \"" + property.toString() + "\"."); }
                    }
                }
            }
            const auto set = setProperties(effect.properties, item, duration);
            if (set.failed()) { return juce::Result::fail(type + ": " + set.getErrorMessage()); }
            effects.push_back(std::move(effect));
        }
        return juce::Result::ok();
    }
    // Words of a text set their own way: each wherever it first is.
    static juce::Result styledWords(const juce::var& list, const juce::String& text, TextSettings& settings) {
        const auto* items = list.getArray();
        if (items == nullptr) { return juce::Result::ok(); }
        for (const auto& item : *items) {
            const auto known = onlyHas(item, {"text", "family", "bold", "italic", "size"});
            if (known.failed()) { return juce::Result::fail("words: " + known.getErrorMessage()); }
            const auto words = item["text"].toString();
            const auto start = words.isEmpty() ? -1 : text.indexOf(words);
            if (start < 0) { return juce::Result::fail("The text hasn't got the words \"" + words + "\"."); }
            settings.parts = styled::restyled(settings.parts, start, start + words.length(), [&](LetterStyle& look) {
                if (item.hasProperty("family")) { look.family = item["family"].toString(); }
                if (item.hasProperty("bold") || item.hasProperty("italic")) { look.style = (static_cast<bool>(item["bold"]) ? TextSettings::bold : 0) | (static_cast<bool>(item["italic"]) ? TextSettings::italic : 0); }
                look.size = number(item, "size", look.size * 100) / 100;
            });
        }
        return styled::valid(settings.parts) ? juce::Result::ok() : juce::Result::fail("Words are 25 to 400% of the size of the rest.");
    }
    // A text's type: its font, style, alignment and how it animates in.
    static juce::Result typography(const juce::var& given, TextSettings& settings) {
        if (!given.isObject()) {
            return juce::Result::ok();
        }
        const auto known = onlyHas(given, {"family", "bold", "italic", "align", "lineSpacing", "tracking", "wrap", "animation", "characterDelay", "characterDuration", "hold", "amount", "words"});
        if (known.failed()) { return juce::Result::fail("typography: " + known.getErrorMessage()); }
        settings.family = given["family"].toString();
        settings.style = (static_cast<bool>(given["bold"]) ? TextSettings::bold : 0) | (static_cast<bool>(given["italic"]) ? TextSettings::italic : 0);
        const auto align = given["align"].toString();
        settings.alignment = align == "centre" || align == "center" ? 1 : align == "right" ? 2 : 0;
        settings.lineSpacing = number(given, "lineSpacing", settings.lineSpacing);
        settings.tracking = number(given, "tracking", settings.tracking);
        settings.wrap = static_cast<int>(number(given, "wrap", settings.wrap));
        const std::array<std::pair<const char*, TextSettings::Animation>, 6> animations {{{"none", TextSettings::Animation::none}, {"typewriter", TextSettings::Animation::typeOn},
            {"rise", TextSettings::Animation::rise}, {"pop", TextSettings::Animation::pop}, {"wave", TextSettings::Animation::wave}, {"scatter", TextSettings::Animation::scatter}}};
        const auto animation = given["animation"].toString();
        const auto found = std::find_if(animations.begin(), animations.end(), [&](const auto& entry) { return animation.isEmpty() ? entry.second == TextSettings::Animation::none : animation.equalsIgnoreCase(entry.first); });
        if (found == animations.end()) { return juce::Result::fail("Text animates by none, typewriter, rise, pop, wave or scatter, not \"" + animation + "\"."); }
        settings.animation = found->second;
        settings.characterDelay = number(given, "characterDelay", settings.characterDelay);
        settings.characterDuration = number(given, "characterDuration", settings.characterDuration);
        settings.hold = number(given, "hold", settings.hold);
        settings.amount = number(given, "amount", settings.amount);
        const auto invalid = settings.validate();
        return invalid.isEmpty() ? juce::Result::ok() : juce::Result::fail(invalid);
    }

    // "properties" as steady values, then "keys" as keyframes.
    juce::Result setProperties(PropertyMap& properties, const juce::var& settings, double duration) const {
        const auto* values = settings["properties"].getDynamicObject();
        if (values != nullptr) {
            for (const auto& [name, value] : values->getProperties()) { properties[name.toString().toStdString()] = Curve(static_cast<double>(value)); }
        }
        const auto* keyed = settings["keys"].getDynamicObject();
        if (keyed == nullptr) { return juce::Result::ok(); }
        for (const auto& [name, keys] : keyed->getProperties()) {
            auto& curve = properties[name.toString().toStdString()];
            if (keys.hasProperty("expression")) {
                const auto made = expressionKeys(curve, keys, duration);
                if (made.failed()) { return juce::Result::fail(name.toString() + ": " + made.getErrorMessage()); }
                continue;
            }
            const auto* list = keys.getArray();
            if (list == nullptr) { return juce::Result::fail("Keys of " + name.toString() + " are a list of [time, value]."); }
            for (const auto& key : *list) {
                const auto* parts = key.getArray();
                if (parts == nullptr || parts->size() < 2) { return juce::Result::fail("A key of " + name.toString() + " is [time, value] or [time, value, interpolation]."); }
                Keyframe keyframe;
                keyframe.time = (*parts)[0];
                keyframe.value = (*parts)[1];
                if (parts->size() > 2) {
                    const auto interpolation = enumNamed<Interpolation>(interpolationNames, (*parts)[2].toString().toLowerCase().toStdString());
                    if (!interpolation.has_value()) { return juce::Result::fail("Keys interpolate by hold, linear, smooth, cubic, spring or hop, not \"" + (*parts)[2].toString() + "\"."); }
                    if (*interpolation == Interpolation::hop && !keyedit::hops(name.toString().toStdString())) { return juce::Result::fail("Only position.y hops, not " + name.toString() + "."); }
                    keyframe.interpolation = *interpolation;
                    const auto setting = [parts](int index, double usual) { return parts->size() > index ? static_cast<double>((*parts)[index]) : usual; };
                    if (*interpolation == Interpolation::spring) {
                        keyframe.wobble = setting(3, keyframe.wobble * 100) / 100;
                        keyframe.settle = setting(4, keyframe.settle);
                    } else if (*interpolation == Interpolation::hop) {
                        keyframe.height = setting(3, keyframe.height * 100) / 100;
                    }
                    if (!keyframe.valid()) { return juce::Result::fail(name.toString() + ": a spring wobbles 0 to 90% and settles in 0.05 to 5 s, and a hop is -400 to 400% high."); }
                }
                curve.setKey(keyframe);
            }
        }
        return juce::Result::ok();
    }
    // A curve over time from an expression of t, knowing the recipe's
    // definitions; not a number where it can't be worked out.
    using Formula = std::function<double(double)>;
    juce::Result formula(const juce::String& text, Formula& made) const {
        juce::String error;
        const juce::Expression expression(text, error);
        if (error.isNotEmpty()) { return juce::Result::fail(error); }
        made = [expression, this](double t) {
            juce::String failed;
            const auto value = expression.evaluate(Variables(t, definitions), failed);
            return failed.isEmpty() ? value : std::numeric_limits<double>::quiet_NaN();
        };
        if (!std::isfinite(made(0))) { return juce::Result::fail("Can't work out \"" + text + "\" (unknown name, or not a number)."); }
        return juce::Result::ok();
    }
    // An expression of t keyed every so often from 0 to `duration`, each key
    // with the curve's slope there.
    juce::Result expressionKeys(Curve& curve, const juce::var& keys, double duration) const {
        const auto known = onlyHas(keys, {"expression", "every"});
        if (known.failed()) { return known; }
        Formula at;
        const auto parsed = formula(keys["expression"].toString(), at);
        if (parsed.failed()) { return parsed; }
        const auto every = keys.hasProperty("every") ? static_cast<double>(keys["every"]) : .25;
        if (!(every > 0)) { return juce::Result::fail("\"every\" is how many seconds apart its keys are."); }
        constexpr double nudge = 1.0e-4;
        const auto count = static_cast<int>(std::ceil(duration / every - 1.0e-9));
        for (int index = 0; index <= count; ++index) {
            Keyframe key;
            key.time = std::min(duration, index * every);
            key.value = at(key.time);
            key.incomingSlope = key.outgoingSlope = (at(key.time + nudge) - at(key.time - nudge)) / (2 * nudge);
            if (!std::isfinite(key.value) || !std::isfinite(key.incomingSlope)) { return juce::Result::fail("It isn't a number at " + juce::String(key.time) + " s."); }
            curve.setKey(key);
        }
        return juce::Result::ok();
    }
    // A camera's path: where it is and the point it looks at, each three
    // expressions of t, keyed every so often as its position and the turn
    // that faces it there (its yaw unwound, so a whole turn goes round).
    juce::Result cameraPath(Camera& camera, const juce::var& path) const {
        const auto known = onlyHas(path, {"position", "look", "every"});
        if (known.failed()) { return known; }
        const auto* position = path["position"].getArray();
        const auto* look = path["look"].getArray();
        if (position == nullptr || look == nullptr || position->size() != 3 || look->size() != 3) { return juce::Result::fail("A path has \"position\" and \"look\", each three expressions (x, y, z)."); }
        std::array<Formula, 6> axes;
        for (std::size_t axis = 0; axis < axes.size(); ++axis) {
            const auto& text = axis < 3 ? (*position)[static_cast<int>(axis)] : (*look)[static_cast<int>(axis - 3)];
            const auto parsed = formula(text.toString(), axes[axis]);
            if (parsed.failed()) { return parsed; }
        }
        const auto every = path.hasProperty("every") ? static_cast<double>(path["every"]) : .05;
        if (!(every > 0)) { return juce::Result::fail("\"every\" is how many seconds apart its keys are."); }
        const auto duration = project.duration;
        constexpr double degrees = 180 / juce::MathConstants<double>::pi;
        // Where it is, and its pitch and yaw facing the look point.
        const auto pose = [&](double t) {
            const motion::Vec3 at {axes[0](t), axes[1](t), axes[2](t)};
            const motion::Vec3 toward {axes[3](t), axes[4](t), axes[5](t)};
            const auto d = (toward - at).normalized().value_or(motion::Vec3 {0, 0, -1});
            return std::array<double, 5> {at.x, at.y, at.z, std::asin(d.y) * degrees, std::atan2(-d.x, -d.z) * degrees};
        };
        std::array<Curve, 5> curves;
        constexpr double nudge = 1.0e-3;
        double yaw = 0;
        const auto count = static_cast<int>(std::ceil(duration / every - 1.0e-9));
        for (int index = 0; index <= count; ++index) {
            const auto t = std::min(duration, index * every);
            const auto now = pose(t), before = pose(std::max(0.0, t - nudge)), after = pose(std::min(duration, t + nudge));
            const auto span = std::min(duration, t + nudge) - std::max(0.0, t - nudge);
            yaw = index == 0 ? now[4] : yaw + std::remainder(now[4] - yaw, 360.0);
            for (std::size_t axis = 0; axis < curves.size(); ++axis) {
                Keyframe key;
                key.time = t;
                key.value = axis == 4 ? yaw : now[axis];
                const auto change = axis == 4 ? std::remainder(after[axis] - before[axis], 360.0) : after[axis] - before[axis];
                key.incomingSlope = key.outgoingSlope = change / span;
                if (!std::isfinite(key.value) || !std::isfinite(key.incomingSlope)) { return juce::Result::fail("The path isn't a number at " + juce::String(t) + " s."); }
                curves[axis].setKey(key);
            }
        }
        const std::array<const char*, 5> names {"position.x", "position.y", "position.z", "rotation.x", "rotation.y"};
        for (std::size_t axis = 0; axis < curves.size(); ++axis) { camera.properties[names[axis]] = curves[axis]; }
        return juce::Result::ok();
    }
    // What an expression knows: t, pi, the recipe's definitions, and
    // functions past JUCE's own.
    struct Variables final : juce::Expression::Scope {
        Variables(double time, const std::map<juce::String, juce::Expression>& definitions) : time(time), definitions(definitions) {}
        juce::Expression getSymbolValue(const juce::String& symbol) const override {
            if (symbol == "t") { return juce::Expression(time); }
            if (symbol == "pi") { return juce::Expression(juce::MathConstants<double>::pi); }
            const auto defined = definitions.find(symbol);
            if (defined != definitions.end()) { return defined->second; }
            return juce::Expression::Scope::getSymbolValue(symbol);
        }
        double evaluateFunction(const juce::String& name, const double* parameters, int count) const override {
            if (count == 1 && name == "sqrt") { return std::sqrt(parameters[0]); }
            if (count == 1 && name == "asin") { return std::asin(parameters[0]); }
            if (count == 1 && name == "acos") { return std::acos(parameters[0]); }
            if (count == 1 && name == "exp") { return std::exp(parameters[0]); }
            if (count == 1 && name == "floor") { return std::floor(parameters[0]); }
            if (count == 1 && name == "smoothstep") {
                const auto x = std::clamp(parameters[0], 0.0, 1.0);
                return x * x * (3 - 2 * x);
            }
            if (count == 2 && name == "pow") { return std::pow(parameters[0], parameters[1]); }
            if (count == 2 && name == "atan2") { return std::atan2(parameters[0], parameters[1]); }
            if (count == 3 && name == "clamp") { return std::clamp(parameters[0], std::min(parameters[1], parameters[2]), std::max(parameters[1], parameters[2])); }
            return juce::Expression::Scope::evaluateFunction(name, parameters, count);
        }
        double time;
        const std::map<juce::String, juce::Expression>& definitions;
    };
    static constexpr std::array<const char*, interpolationCount> interpolationNames {"hold", "linear", "smooth", "cubic", "spring", "hop"};

    const juce::File folder;
    Project& project;
    Id next = 100;
    // Objects and cameras by name, for cameras to look at, cuts to show and
    // modulators to drive; "scope" is the Scope's beam.
    std::map<juce::String, Id> named {{"scope", beamIdentity}};
    std::set<juce::String> repeated;     // the names more than one thing has
    std::map<juce::String, juce::Expression> definitions;
};
}
