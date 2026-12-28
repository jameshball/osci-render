#pragma once

#include "../import/SourceDecoding.h"
#include "../model/Document.h"
#include "../model/PropertySchema.h"
#include "../model/LightPresets.h"
#include <vector>

// What can be set, keyed or driven in a recipe, written out from the app's own
// definitions, so it lists exactly what this version has.
namespace motion::cli {
class PropertyReference {
public:
    // Everything there is, by the names a recipe gives it.
    static juce::String list() {
        juce::String text = "What a recipe can use. \"osci-motion properties <name>\" lists what one has: its range, what it starts at, and what the app calls it.\n";
        text << "\nObjects (\"generator\")\n";
        for (const auto category : {GeneratorCategory::shape, GeneratorCategory::curve, GeneratorCategory::grid, GeneratorCategory::solid, GeneratorCategory::particles, GeneratorCategory::music, GeneratorCategory::light}) {
            juce::StringArray names;
            for (const auto& generator : generatorDefinitions) {
                if (generator.category == category) { names.add(string(generator.id)); }
            }
            text << "  " << string(generatorCategoryName(category)).paddedRight(' ', nameWidth) << names.joinIntoString(", ") << "\n";
        }
        text << "\nEverything else with properties\n";
        for (const auto& other : others()) { text << "  " << other.name.paddedRight(' ', nameWidth) << other.about << "\n"; }
        juce::StringArray effects, presets;
        for (const auto& effect : effectCatalog()) { effects.add(juce::String(effect.id)); }
        for (const auto preset : lightPresets) { presets.add("\"" + string(lightPresetName(preset)).toLowerCase() + "\""); }
        text << "\nEffects (\"type\")\n  " << effects.joinIntoString(", ") << "\n";
        text << "\nLight presets (\"preset\")\n  " << presets.joinIntoString(", ") << "\n";
        return text;
    }

    // What is called `name` (an object and an effect can share one), or
    // nothing if nothing is.
    static juce::String of(const juce::String& name) {
        juce::StringArray found;
        for (const auto& generator : generatorDefinitions) {
            if (!name.equalsIgnoreCase(string(generator.id))) { continue; }
            const auto surface = generator.category != GeneratorCategory::curve;
            Rows rows;
            add(rows, generator.parameters, string(generator.name));
            for (const auto& spec : objectInspectorSpecs) {
                if (hasProperty(&generator, spec.id, surface)) { rows.push_back({spec, string(sectionOfGroup(spec.group))}); }
            }
            // As one made now starts: a solid turned, a light off to one side.
            const auto made = madeBy(generator);
            for (auto& row : rows) { row.spec.defaultValue = curveOrDefault(made.properties, row.spec).base; }
            found.add(string(generator.name) + ", an object: \"generator\": \"" + string(generator.id) + "\"\n" + table(rows));
        }
        for (const auto& other : others()) {
            if (name.equalsIgnoreCase(other.name)) { found.add(other.name + ", " + other.about + "\n" + table(other.rows)); }
        }
        for (const auto& effect : effectCatalog()) {
            if (!name.equalsIgnoreCase(juce::String(effect.id))) { continue; }
            Rows rows;
            for (const auto& parameter : effect.parameters) { rows.push_back({effectPropertySpec(parameter), "Effect"}); }
            found.add(juce::String(effect.name) + ", an effect: \"type\": \"" + juce::String(effect.id) + "\"\n" + table(rows));
        }
        return found.joinIntoString("\n");
    }

private:
    static constexpr int nameWidth = 10;

    // Properties, each with the heading it goes under: the app's own, or for
    // what only this has, one given.
    struct Row { PropertySpec spec; juce::String heading, startsNote; };
    using Rows = std::vector<Row>;
    static void add(Rows& rows, std::span<const PropertySpec> specs, const juce::String& heading = {}) {
        for (const auto& spec : specs) { rows.push_back({spec, heading.isNotEmpty() ? heading : string(sectionOfGroup(spec.group))}); }
    }

    // A new object from a generator, as a recipe or the app makes one.
    static Clip madeBy(const GeneratorDefinition& generator) {
        Asset asset;
        asset.name = string(generator.name);
        asset.extension = string(generatorExtension);
        asset.data.append(generator.id.data(), generator.id.size());
        decodeAsset(asset, nullptr, nullptr);
        return Document::makeClip(1, asset, 0);
    }

    // What has properties and isn't a generator or an effect.
    struct Other { juce::String name, about; Rows rows; };
    static std::vector<Other> others() {
        Rows object, script, fractal, lyrics, sound, camera, scope;
        add(object, objectInspectorSpecs);
        auto drawn = object, text = object;
        // What is flat starts see-through, and what has depth solid.
        for (auto& row : drawn) { row.startsNote = row.spec.id == "solid" ? " (0 if flat)" : ""; }
        for (auto& row : text) { row.spec.defaultValue = row.spec.id == "solid" ? 0 : row.spec.defaultValue; }
        add(script, luaSliderSpecs, "Sliders");
        script.insert(script.end(), drawn.begin(), drawn.end());
        add(fractal, fractalPropertySpecs, "Fractal");
        fractal.insert(fractal.end(), drawn.begin(), drawn.end());
        add(lyrics, lyricPropertySpecs, "Lyrics");
        lyrics.insert(lyrics.end(), text.begin(), text.end());
        add(sound, audioPropertySpecs);
        add(camera, cameraPropertySpecs);
        add(scope, beamPropertySpecs, "Picture");
        return {
            {"text", "an object: \"text\": \"Hello\"", text},
            {"file", "an object from a file that draws (a 3D model, an SVG, an image, a video...): \"file\": \"teapot.obj\"", drawn},
            {"lua", "an object from a script, with its sliders: \"file\": \"sketch.lua\"", script},
            {"lsystem", "an object from an L-system: \"file\": \"dragon.lsystem\"", fractal},
            {"lyrics", "an object from lyrics or subtitles: \"file\": \"song.lrc\"", lyrics},
            {"sound", "an object from an audio file: \"file\": \"song.wav\"", sound},
            {"group", "what moves everything in it together: \"groups\"", object},
            {"camera", "\"camera\", or each of \"cameras\"", camera},
            {"scope", "how the beam looks: \"beam\", or \"to\": \"scope\" in a modulator's route", scope},
        };
    }

    static juce::String table(const Rows& rows) {
        int ids = 0, ranges = 0, starts = 0;
        for (const auto& row : rows) {
            ids = std::max(ids, string(row.spec.id).length());
            ranges = std::max(ranges, range(row.spec).length());
            starts = std::max(starts, start(row).length());
        }
        juce::String text, heading;
        for (const auto& row : rows) {
            if (row.heading != heading) { text << "\n" << row.heading << "\n"; }
            heading = row.heading;
            text << "  " << string(row.spec.id).paddedRight(' ', ids + 2) << range(row.spec).paddedRight(' ', ranges + 2) << start(row).paddedRight(' ', starts + 2) << string(row.spec.label) << "\n";
        }
        return text;
    }
    static juce::String range(const PropertySpec& spec) {
        const auto unit = string(spec.unit).trim();
        if (spec.maximum >= unbounded) { return "any" + (unit.isEmpty() ? juce::String() : " " + unit); }
        return value(spec.minimum) + " to " + value(spec.maximum) + (unit.isEmpty() ? juce::String() : " " + unit);
    }
    static juce::String start(const Row& row) { return "starts at " + value(row.spec.defaultValue) + row.startsNote; }
    // A number as short as it can be written: 0.5, not 0.500.
    static juce::String value(double number) {
        const auto text = juce::String(number, 3);
        return text.containsChar('.') ? text.trimCharactersAtEnd("0").trimCharactersAtEnd(".") : text;
    }
    static juce::String string(std::string_view text) { return juce::String::fromUTF8(text.data(), static_cast<int>(text.size())); }
};
}
