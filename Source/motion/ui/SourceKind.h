#pragma once

#include <JuceHeader.h>
#include "../model/Document.h"
#include "../model/Drawing.h"
#include "../model/SourceParts.h"
#include "../../parser/FileFormatRegistry.h"
#include "../live/SoundSource.h"
#include "../live/TextureSource.h"
#include <string_view>

namespace motion::ui {
// A source's file as it is held, read in place: rows paint often, and a model
// or SVG file can run to megabytes.
inline std::string_view fileText(const Asset& asset) { return {static_cast<const char*>(asset.data.getData()), asset.data.getSize()}; }
// An SVG drawn in osci-motion's drawing editor, which edits it again.
inline bool isDrawing(const Asset& asset) { return asset.extension.equalsIgnoreCase(".svg") && fileText(asset).find(drawing::marker) != std::string_view::npos; }
// A 3D object as imported, not parts split from one (which keep their place).
inline bool isModel(const Asset& asset) { return asset.extension.equalsIgnoreCase(".obj") && !fileText(asset).starts_with(parts::lineSetMarker); }
// What kind of source an asset is, as the library and Properties both name it.
inline juce::String sourceKind(const Asset& asset) {
    const auto extension = asset.extension.toLowerCase();
    if (texture::isWebcam(extension)) { return "Webcam"; }
    if (texture::isSource(extension)) { return texture::technology(); }
    if (livesound::isSource(extension)) { return "Live sound"; }
    if (asset.liveIdentity != nullptr) { return "Blender source"; }
    if (extension == ".blender-capture" || extension == texture::captureExtension) { return "Capture"; }
    const auto* generator = generatorOf(asset);
    if (generator != nullptr) { return juce::String(generatorCategoryLabel(generator->category).data()); }
    if (asset.audio != nullptr) { return "Audio"; }
    if (extension == ".txt") { return "Text"; }
    if (asset.lyrics != nullptr) { return "Lyrics"; }
    if (extension == ".lua") { return "Lua"; }
    if (extension == ".lsystem") { return "Fractal"; }
    if (osci::files::isVideo(extension)) { return "Video"; }
    if (osci::files::isImage(extension)) { return "Image"; }
    if (extension == ".svg") { return isDrawing(asset) ? "Drawing" : "Vector"; }
    if (extension == ".json" || extension == ".lottie") { return "Lottie"; }
    if (extension == ".svgs") { return "SVG sequence"; }
    if (extension == ".obj" || extension == ".oscimesh") { return "3D object"; }
    // Anything else by its file type.
    return asset.extension.trimCharactersAtStart(".").toUpperCase();
}
// The kind within a sentence ("Change image settings"): a name (Lua, Lottie,
// Blender, Syphon) or an acronym (SVG) keeps its capitals.
inline juce::String sourceKindInSentence(const Asset& asset) {
    const auto kind = sourceKind(asset);
    const auto named = asset.extension.equalsIgnoreCase(".lua") || kind == "Lottie" || (asset.liveIdentity != nullptr && !livesound::isSource(asset.extension)) || texture::isSource(asset.extension.toLowerCase());
    const auto acronym = kind.length() > 1 && juce::CharacterFunctions::isUpperCase(kind[1]);
    return named || acronym ? kind : kind.substring(0, 1).toLowerCase() + kind.substring(1);
}
}
