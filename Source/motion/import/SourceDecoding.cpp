#include "SourceDecoding.h"
#include "TextLayout.h"
#include "TimedTextFiles.h"
#include "../model/GeneratorDrawing.h"
#include "BakedSourceArchive.h"
#include "LuaBaker.h"
#include "RasterSourcePreparer.h"
#include "VideoLines.h"
#include "VideoSourcePreparer.h"
#include "../live/BlenderCaptureArchive.h"
#include "../live/PreparedBlenderFrame.h"
#include "../model/Cancellation.h"
#include "../model/Drawing.h"
#include "../model/SourceParts.h"
#include "../model/MeshFaces.h"
#include "MeshAnimation.h"
#include "../model/DrawingFill.h"
#include "FractalPreparation.h"
#include "../../../modules/osci_file_import/third_party/chinese_postman/ParallelWork.h"
#include "../../../modules/osci_file_import/third_party/tinyobjloader/tiny_obj_loader.h"
#include <cstring>
#include <map>
#include <new>
#include <numeric>
#include "../../parser/lottie/LottieParser.h"
#include "../../parser/lottie/DotLottieArchive.h"
#include "SvgSequence.h"
#include "../live/TextureSource.h"

namespace motion {
// Lines set in their source's font, and what was drawn from them.
struct LyricSheet {
    struct Line {
        std::vector<juce::GlyphArrangement> rows;
        // Each letter drawn, in order.
        std::vector<textlayout::Place> places;
        // How tall each row is, beside a plain one; and how wide and how many
        // they would be with every word plain, which the size of all is by.
        std::vector<float> heights;
        float widest = 0;
        std::size_t plainRows = 0;
    };
    std::vector<std::shared_ptr<const Line>> lines;
    float scale = 0, widest = 0;
    // What is drawn for each few lines that show at once, and its letters.
    struct Drawn {
        std::shared_ptr<const PreparedDrawing> drawing;
        std::shared_ptr<const PreparedSource> alone;
        std::shared_ptr<const std::vector<juce::Rectangle<float>>> letters;
    };
    std::map<std::vector<const Line*>, Drawn> drawings;
};

namespace {
using ImportShapes = std::vector<std::unique_ptr<osci::Shape>>;

// What a baked cache was made from: the settings `write` records, then the
// source bytes (a linked file's place, size and time instead: it may be too
// large to read through each time), hashed. A cache with another key is stale.
juce::String bakeKey(const Asset& asset, const std::function<void(juce::MemoryOutputStream&)>& write) {
    juce::MemoryOutputStream metadata;
    metadata.writeInt(1); // Bake algorithm/context version, separate from cache wire version.
    write(metadata);
    if (asset.isLinked()) {
        metadata.writeString(asset.linked.getFullPathName());
        metadata.writeInt64(asset.linked.getSize());
        metadata.writeInt64(asset.linked.getLastModificationTime().toMilliseconds());
    } else {
        metadata.write(asset.data.getData(), asset.data.getSize());
    }
    return juce::SHA256(metadata.getData(), metadata.getDataSize()).toHexString();
}

juce::String sourceBakeKey(const Asset& asset) {
    return bakeKey(asset, [&settings = asset.bakeSettings](juce::MemoryOutputStream& metadata) {
        metadata.writeDouble(settings.duration);
        metadata.writeDouble(settings.frameRate);
        metadata.writeDouble(settings.bpm);
        metadata.writeInt64(static_cast<juce::int64>(settings.pointsPerFrame));
        metadata.writeInt64(settings.seed);
    });
}

juce::String videoBakeKey(const Asset& asset) {
    return bakeKey(asset, [&settings = asset.rasterSettings](juce::MemoryOutputStream& metadata) {
        metadata.writeInt(static_cast<int>(settings.mode));
        metadata.writeDouble(settings.threshold);
        metadata.writeBool(settings.invert);
        metadata.writeInt(settings.resolution);
        metadata.writeDouble(settings.videoFrameRate);
        metadata.writeInt64(static_cast<juce::int64>(settings.pointsPerFrame));
        if (settings.mode == RasterSettings::Mode::hilbert) { metadata.writeInt(static_cast<int>(settings.shading)); }
        if (settings.mode == RasterSettings::Mode::sketch) { metadata.writeDouble(settings.lines); }
        if (settings.mode == RasterSettings::Mode::contours && settings.smooth) { metadata.writeBool(true); }
    });
}

juce::Result keepMissing(Asset& asset, std::atomic<double>* progress);

// More than this much traced video plays from disk rather than from memory
// (and the project).
constexpr std::uint64_t mostVideoInMemory = 64 * 1024 * 1024;

// A video played from disk, by the frames kept for `key` or made for it. Not
// one short enough to keep in memory: `asset.source` is left as it was.
juce::Result streamVideo(Asset& asset, const juce::String& key, const juce::File& decoder, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    const auto& settings = asset.rasterSettings;
    auto frames = VideoLines::framesKept(key);
    if (frames == 0) {
        std::unique_ptr<juce::TemporaryFile> copy;
        if (!asset.isLinked()) {
            copy = std::make_unique<juce::TemporaryFile>(".mov");
            if (!copy->getFile().replaceWithData(asset.data.getData(), asset.data.getSize())) { return juce::Result::fail("Couldn't create a temporary copy of the video."); }
        }
        const auto seconds = VideoSourcePreparer::duration(copy != nullptr ? copy->getFile() : asset.linked, decoder);
        frames = static_cast<std::uint64_t>(std::max(0.0, std::ceil(seconds * settings.videoFrameRate - 1.0e-3)));
        if (frames * settings.pointsPerFrame * sizeof(PointSample) <= mostVideoInMemory) { return juce::Result::ok(); }
        // Some broken recordings say they're days long.
        if (frames > PreparedPointFrames::mostStreamed) { return juce::Result::fail("This video says it lasts " + juce::String(juce::roundToInt(seconds / 3600)) + " hours, more than osci-motion can play. If it doesn't, its file is damaged: converting it may mend it."); }
    }
    auto opened = VideoLines::open({.key = key, .file = asset.linked, .data = asset.isLinked() ? nullptr : std::make_shared<const juce::MemoryBlock>(asset.data), .decoder = decoder, .settings = settings, .frames = frames});
    if (opened.lines == nullptr) { return juce::Result::fail(opened.error); }
    // Its first frame, so that one that can't be decoded says so now.
    std::vector<PointSample> first(settings.pointsPerFrame);
    for (int waited = 0; !opened.lines->read(0, first.data()); ++waited) {
        if (cancelled(cancel)) { return juce::Result::fail("Video preparation cancelled."); }
        if (opened.lines->failed() || waited > 3000) {
            return juce::Result::fail(opened.lines->whyFailed());
        }
        opened.lines->want(0);
        juce::Thread::sleep(10);
    }
    const auto streamed = PreparedPointFrames::stream(settings.videoFrameRate, frames, settings.pointsPerFrame, std::move(opened.lines));
    if (!streamed) { return juce::Result::fail(juce::String(streamed.error)); }
    asset.source = std::make_shared<const PreparedSource>(streamed.source);
    asset.audio.reset();
    asset.bakedData.reset();
    asset.bakeKey = key;
    if (progress != nullptr) { progress->store(1); }
    return juce::Result::ok();
}

// A source kept with a baked cache: the saved cache when its key matches,
// or `bake()` run afresh and archived. Either way the frames must have the
// shape the asset's settings ask for.
juce::Result prepareBaked(Asset& asset, const juce::String& key, const std::function<PreparedPointFrames::Result()>& bake, const std::function<bool(const PreparedPointFrames&)>& matches,
        const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    PreparedPointFrames::Result prepared;
    juce::MemoryBlock archive;
    if (asset.bakedData.getSize() > 0) {
        // A linked file changed since (touched or copied, so its time or
        // size is new): kept with the frames the project holds, as if
        // missing, until it's found and prepared again.
        if (asset.bakeKey != key && asset.isLinked()) { return keepMissing(asset, progress); }
        if (asset.bakeKey != key) { return juce::Result::fail("The source's cache does not match its contents and settings. Prepare it again."); }
        prepared = BakedSourceArchive::decode(asset.bakedData);
    } else {
        prepared = bake();
        if (prepared) {
            // Making the frames took the first half of the way (see madeShare).
            auto encoded = BakedSourceArchive::encode(*prepared.source, [&](double share) {
                if (progress != nullptr) { progress->store(PreparedPointFrames::madeShare + (1 - PreparedPointFrames::madeShare) * share); }
                return !cancelled(cancel);
            });
            if (!encoded) { return juce::Result::fail(encoded.error); }
            archive = std::move(encoded.data);
        }
    }
    if (!prepared) { return juce::Result::fail(prepared.error); }
    if (!matches(*prepared.source)) { return juce::Result::fail("The source's cache does not have the frames its settings ask for."); }
    if (cancelled(cancel)) { return juce::Result::fail("Source preparation cancelled."); }
    asset.source = std::make_shared<const PreparedSource>(prepared.source);
    asset.audio.reset();
    if (archive.getSize() > 0) { asset.bakedData = std::move(archive); }
    asset.bakeKey = key;
    if (progress != nullptr) { progress->store(1); }
    return juce::Result::ok();
}

// Silence for sound, an empty drawing for anything else.
void drawNothing(Asset& asset) {
    asset.source.reset();
    asset.audio.reset();
    if (osci::files::isAudio(asset.extension)) {
        const auto silence = PreparedAudio::create(48000, 1, 1, [](float* const* destination, std::size_t, std::size_t, std::size_t frames) {
            std::fill(destination[0], destination[0] + frames, 0.0f);
            return true;
        });
        asset.audio = silence.audio;
        return;
    }
    std::vector<std::shared_ptr<const PreparedDrawing>> blank;
    blank.push_back(std::make_shared<const PreparedDrawing>(std::vector<std::unique_ptr<osci::Shape>> {}));
    asset.source = std::make_shared<const PreparedSource>(std::move(blank), 1.0);
}

// A linked file not where the project says: kept, so its clips stay as they
// were and are saved, silent and drawing nothing (or a video's frames the
// project holds) until it's back or replaced.
juce::Result keepMissing(Asset& asset, std::atomic<double>* progress) {
    asset.missing = true;
    drawNothing(asset);
    if (progress != nullptr) { progress->store(1); }
    if (osci::files::isAudio(asset.extension)) { return asset.audio != nullptr ? juce::Result::ok() : juce::Result::fail("Not enough memory to keep a missing sound's place."); }
    if (asset.bakedData.getSize() == 0 && osci::files::isVideo(asset.extension) && VideoLines::framesKept(asset.bakeKey) > 0) {
        // Played from disk before: by the frames this computer still has.
        const auto key = asset.bakeKey;
        streamVideo(asset, key, VideoSourcePreparer::usualDecoder(), nullptr, progress);
        return juce::Result::ok();
    }
    if (asset.bakedData.getSize() > 0) {
        const auto frames = BakedSourceArchive::decode(asset.bakedData);
        if (frames && frames.source->frameRate() == asset.rasterSettings.videoFrameRate && frames.source->pointsPerFrame() == asset.rasterSettings.pointsPerFrame) {
            asset.source = std::make_shared<const PreparedSource>(frames.source);
        }
    }
    return juce::Result::ok();
}

// An OBJ's faces as triangles (polygons fanned), in the normalised space its
// edges are drawn in: the vertices WorldObject centred and scaled.
PreparedDrawing::Mesh meshFaces(const std::string& content, const std::vector<float>& vertices) {
    tinyobj::ObjReaderConfig config;
    config.triangulate = false;
    config.vertex_color = false;
    tinyobj::ObjReader reader;
    PreparedDrawing::Mesh mesh;
    if (!reader.ParseFromString(content, "", config)) { return mesh; }
    const auto count = static_cast<int>(vertices.size() / 3);
    mesh.vertices.reserve(static_cast<std::size_t>(count));
    for (std::size_t index = 0; index + 2 < vertices.size(); index += 3) { mesh.vertices.emplace_back(vertices[index], vertices[index + 1], vertices[index + 2]); }
    for (const auto& shape : reader.GetShapes()) {
        std::size_t offset = 0;
        for (const auto corners : shape.mesh.num_face_vertices) {
            for (std::size_t corner = 2; corner < corners; ++corner) {
                const auto a = shape.mesh.indices[offset].vertex_index, b = shape.mesh.indices[offset + corner - 1].vertex_index, c = shape.mesh.indices[offset + corner].vertex_index;
                if (a >= 0 && b >= 0 && c >= 0 && a < count && b < count && c < count) { mesh.triangles.push_back({static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(b), static_cast<std::uint32_t>(c)}); }
            }
            offset += corners;
        }
    }
    return mesh;
}

// repeatsPrevious(frame) lets identical frames share one drawing (and count
// once against the geometry budget).
juce::Result prepareSourceFrames(Asset& asset, int frameCount, double frameRate, const std::function<juce::Result(int, ImportShapes&)>& draw, const std::atomic<bool>* cancel, std::atomic<double>* progress, const std::function<bool(int)>& repeatsPrevious = {}, PreparedDrawing::Mesh faces = {}, bool fills = false) {
    if (frameCount <= 0 || static_cast<std::size_t>(frameCount) > maximumSourceFrames
        || !std::isfinite(frameRate) || frameRate <= 0.0 || frameRate > 1000.0
        || !std::isfinite(frameCount / frameRate)) {
        return juce::Result::fail("Animation must contain 1-3600 frames with a frame rate between 0 and 1000 fps.");
    }
    std::vector<std::shared_ptr<const motion::PreparedDrawing>> frames;
    frames.reserve(static_cast<std::size_t>(frameCount));
    std::size_t totalShapes = 0;
    bool hasGeometry = false;
    for (int frame = 0; frame < frameCount; ++frame) {
        if (cancelled(cancel)) {
            return juce::Result::fail("Source import cancelled.");
        }
        if (frame > 0 && repeatsPrevious && repeatsPrevious(frame)) {
            frames.push_back(frames.back());
            continue;
        }
        ImportShapes shapes;
        const auto result = draw(frame, shapes);
        if (result.failed()) {
            return result;
        }
        totalShapes += shapes.size();
        if (shapes.size() > maximumShapesPerFrame || totalShapes > maximumSourceShapes) {
            return juce::Result::fail("Animation exceeds the geometry budget (100000 shapes per frame or 1000000 total). Simplify or shorten the source.");
        }
        auto drawing = std::make_shared<motion::PreparedDrawing>(std::move(shapes));
        // A mesh's faces, or a flat drawing's fill, hide what is behind them.
        if (frame == 0 && !faces.empty()) {
            drawing->setFaces(std::move(faces));
        } else if (fills) {
            drawing->setFaces(fill::of(*drawing));
        }
        hasGeometry = hasGeometry || !drawing->empty();
        frames.push_back(std::move(drawing));
        if (progress != nullptr) {
            progress->store(static_cast<double>(frame + 1) / (frameCount + 1), std::memory_order_relaxed);
        }
    }
    if (cancelled(cancel)) {
        return juce::Result::fail("Source import cancelled.");
    }
    if (!hasGeometry) {
        return juce::Result::fail("The source contains no drawable geometry.");
    }
    auto prepared = std::make_shared<PreparedSource>(std::move(frames), frameRate);
    asset.source = std::move(prepared);
    asset.audio.reset();
    if (progress != nullptr) {
        progress->store(1.0, std::memory_order_relaxed);
    }
    return juce::Result::ok();
}

// An animated 3D object: each of its meshes made a drawing once, shared by
// every frame that shows it.
juce::Result prepareMeshAnimation(Asset& asset, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    meshanimation::Animation animation;
    const auto read = meshanimation::read(asset.data, animation);
    if (read.failed()) { return read; }
    if (animation.frames.size() > maximumSourceFrames) { return juce::Result::fail("An animated model can have up to 3600 frames. Shorten it or export fewer frames a second."); }
    std::vector<std::shared_ptr<const PreparedDrawing>> drawings(animation.meshes.size());
    std::atomic<std::size_t> made {0};
    ParallelWork work(std::min(8, juce::SystemStats::getNumPhysicalCpus()));
    work.forEach(drawings.size(), [&](std::size_t index) {
        if (cancelled(cancel)) { return; }
        drawings[index] = meshanimation::drawingOf(animation.meshes[index]);
        animation.meshes[index] = {};
        if (progress != nullptr) { progress->store(static_cast<double>(++made) / static_cast<double>(drawings.size() + 1), std::memory_order_relaxed); }
    }, drawings.size() > 1);
    if (cancelled(cancel)) { return juce::Result::fail("Source import cancelled."); }
    const auto nothing = std::make_shared<const PreparedDrawing>(std::vector<std::unique_ptr<osci::Shape>> {});
    std::vector<std::shared_ptr<const PreparedDrawing>> frames;
    for (const auto mesh : animation.frames) { frames.push_back(mesh < 0 ? nothing : drawings[static_cast<std::size_t>(mesh)]); }
    asset.source = std::make_shared<PreparedSource>(std::move(frames), animation.frameRate);
    asset.audio.reset();
    if (progress != nullptr) { progress->store(1.0, std::memory_order_relaxed); }
    return juce::Result::ok();
}

// Per-character animation: each glyph is posed per frame about its own centre,
// and every frame shares the resting layout's normalisation, so the finished
// text matches the static source exactly.
juce::Result prepareAnimatedText(Asset& asset, const juce::GlyphArrangement& glyphs, float em, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    std::vector<juce::Path> paths;
    for (int index = 0; index < glyphs.getNumGlyphs(); ++index) {
        juce::Path glyph;
        glyphs.getGlyph(index).createPath(glyph);
        if (!glyph.isEmpty()) { paths.push_back(std::move(glyph)); }
    }
    if (paths.empty()) { return juce::Result::fail("The source contains no drawable geometry."); }
    juce::Path rest;
    for (const auto& glyph : paths) { rest.addPath(glyph); }
    ImportShapes restShapes;
    SvgParser::pathToShapes(rest, restShapes, false);
    float minX = std::numeric_limits<float>::max(), minY = minX, maxX = std::numeric_limits<float>::lowest(), maxY = maxX;
    for (const auto& shape : restShapes) {
        for (const auto t : {0.0f, 1.0f}) {
            const auto point = shape->nextVector(t);
            minX = std::min(minX, point.x);
            maxX = std::max(maxX, point.x);
            minY = std::min(minY, point.y);
            maxY = std::max(maxY, point.y);
        }
    }
    const auto centreX = (minX + maxX) / 2, centreY = (minY + maxY) / 2;
    const auto scale = 1.8f / std::max(maxX - minX, maxY - minY);
    constexpr double frameRate = 60;
    const auto& settings = asset.textSettings;
    const auto characters = static_cast<int>(paths.size());
    const auto length = std::ceil(settings.animationLength(characters) * frameRate);
    if (length > static_cast<double>(maximumSourceFrames)) {
        return juce::Result::fail("This text animation lasts over 60 seconds. Shorten the stagger or hold, or split the text.");
    }
    const auto frames = static_cast<int>(std::max(1.0, length));
    // Once every character has arrived, the remaining (hold) frames repeat.
    const auto settled = settings.animation == TextSettings::Animation::wave ? frames
        : static_cast<int>(std::ceil((settings.characterDelay * std::max(0, characters - 1) + settings.characterDuration) * frameRate));
    return prepareSourceFrames(asset, frames, frameRate, [&](int frame, ImportShapes& shapes) {
        juce::Path posed;
        const auto time = frame / frameRate;
        for (std::size_t index = 0; index < paths.size(); ++index) {
            const auto pose = settings.pose(static_cast<int>(index), time);
            if (!pose.visible || pose.scale <= 0) { continue; }
            const auto bounds = paths[index].getBounds();
            // Glyph space is y-down; a positive pose offset moves up the screen.
            const auto transform = juce::AffineTransform::translation(-bounds.getCentreX(), -bounds.getCentreY())
                .scaled(static_cast<float>(pose.scale))
                .rotated(static_cast<float>(-pose.rotation * std::numbers::pi / 180))
                .translated(bounds.getCentreX() + static_cast<float>(pose.x) * em, bounds.getCentreY() - static_cast<float>(pose.y) * em);
            posed.addPath(paths[index], transform);
        }
        SvgParser::pathToShapes(posed, shapes, false);
        for (auto& shape : shapes) {
            shape->translate(-centreX, -centreY, 0);
            shape->scale(scale, scale, 1);
        }
        return cancelled(cancel) ? juce::Result::fail("Source preparation cancelled.") : juce::Result::ok();
    }, cancel, progress, [settled](int frame) { return frame > settled; }, {}, true);
}

// Lyrics or subtitles as frames: one for every stretch the same lines show,
// blank between, each as long as it lasts. All are one size, set by the widest
// row and the tallest line, and rows sit on the same places, so nothing jumps
// or grows as one line gives way to the next. `sheet` has the lines' rows, and
// drawings made before, used again where they still fit.
juce::Result drawLyrics(Asset& asset, TimedText text, LyricSheet sheet, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    const auto& lines = text.lines;
    const auto& settings = asset.textSettings;
    const auto font = settings.font(30);
    const auto rowHeight = font.getHeight() * static_cast<float>(settings.lineSpacing);
    float widest = 0;
    for (const auto& line : sheet.lines) { widest = std::max(widest, line->widest); }
    if (!(widest > 0)) { return juce::Result::fail(asset.missingLetters.isNotEmpty() ? textlayout::missingMessage(asset.missingLetters) : juce::String("These lyrics have no letters that can be drawn.")); }
    // Every moment what shows changes, and what shows from each.
    std::vector<double> moments {0};
    for (const auto& line : lines) {
        moments.push_back(line.start);
        moments.push_back(line.end);
    }
    std::sort(moments.begin(), moments.end());
    moments.erase(std::unique(moments.begin(), moments.end(), [](double a, double b) { return b - a < 1.0e-6; }), moments.end());
    std::vector<std::vector<const LyricSheet::Line*>> showing(moments.size());
    std::vector<LyricPicture> pictures(moments.size());
    std::size_t tallest = 1;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        for (auto moment = static_cast<std::size_t>(std::lower_bound(moments.begin(), moments.end(), lines[index].start - 1.0e-6) - moments.begin()); moment < moments.size() && moments[moment] < lines[index].end - 1.0e-6; ++moment) {
            showing[moment].push_back(sheet.lines[index].get());
            pictures[moment].lines.push_back(index);
        }
    }
    const auto rowsIn = [](const auto& shown) { return std::accumulate(shown.begin(), shown.end(), std::size_t {0}, [](auto sum, const auto* line) { return sum + line->plainRows; }); };
    for (const auto& shown : showing) { tallest = std::max(tallest, rowsIn(shown)); }
    const auto scale = 1.8f / std::max(widest, rowHeight * static_cast<float>(tallest));
    if (scale != sheet.scale || widest != sheet.widest) { sheet.drawings.clear(); }
    sheet.scale = scale;
    sheet.widest = widest;
    std::vector<std::shared_ptr<const PreparedDrawing>> frames;
    std::vector<double> ends;
    std::size_t shapesMade = 0;
    for (std::size_t moment = 0; moment < moments.size(); ++moment) {
        if (cancelled(cancel)) { return juce::Result::fail("Source preparation cancelled."); }
        // Past the last line it stays blank, for as long as a source can last,
        // rather than starting over.
        ends.push_back(moment + 1 < moments.size() ? moments[moment + 1] : 86400.0);
        auto& made = sheet.drawings[showing[moment]];
        if (made.drawing == nullptr) {
            // Down from the first row's top, all of them about the middle.
            float down = 0;
            for (const auto* line : showing[moment]) { down -= std::accumulate(line->heights.begin(), line->heights.end(), 0.0f) / 2; }
            juce::Path path;
            std::vector<juce::Rectangle<float>> letters;
            for (const auto* line : showing[moment]) {
                for (std::size_t index = 0; index < line->rows.size(); ++index) {
                    auto glyphs = line->rows[index];
                    const auto height = line->heights[index];
                    const auto side = settings.alignment == 0 ? -widest / 2 : settings.alignment == 2 ? widest / 2 : 0.0f;
                    // Capitals' middles about the middle.
                    const auto baseline = (down + height / 2) * rowHeight + font.getAscent() * .36f * height;
                    down += height;
                    glyphs.moveRangeOfGlyphs(0, glyphs.getNumGlyphs(), side + textlayout::offset(glyphs, settings.alignment), baseline);
                    for (int letter = 0; letter < glyphs.getNumGlyphs(); ++letter) {
                        juce::Path outline;
                        glyphs.getGlyph(letter).createPath(outline);
                        if (outline.isEmpty()) { continue; }
                        // Type runs down the page, and what is drawn up it.
                        const auto box = outline.getBounds() * scale;
                        letters.push_back(box.withY(-box.getBottom()));
                        path.addPath(outline);
                    }
                }
            }
            ImportShapes shapes;
            if (!showing[moment].empty()) { SvgParser::pathToShapes(path, shapes, false); }
            shapesMade += shapes.size();
            if (shapesMade > maximumSourceShapes) { return juce::Result::fail("This is more lettering than one source can hold. Split it into shorter files."); }
            for (auto& shape : shapes) { shape->scale(scale, scale, 1); }
            const auto blank = shapes.empty();
            auto drawing = std::make_shared<PreparedDrawing>(std::move(shapes));
            if (!blank) { drawing->setFaces(fill::of(*drawing)); }
            made.drawing = std::move(drawing);
            made.alone = std::make_shared<const PreparedSource>(std::vector {made.drawing}, 1.0);
            made.letters = std::make_shared<const std::vector<juce::Rectangle<float>>>(std::move(letters));
        }
        frames.push_back(made.drawing);
        auto& picture = pictures[moment];
        picture.start = moments[moment];
        picture.end = ends.back();
        picture.source = made.alone;
        picture.letters = made.letters;
        auto sung = std::make_shared<std::vector<double>>();
        for (const auto line : picture.lines) {
            const auto& timed = lines[line];
            const auto letters = timed.text.length();
            for (const auto& place : sheet.lines[line]->places) { sung->push_back(timed.sungAt(place.letter, place.word, letters)); }
        }
        picture.sung = std::move(sung);
        if (progress != nullptr) { progress->store(static_cast<double>(moment + 1) / static_cast<double>(moments.size() + 1)); }
    }
    auto timing = FrameTiming::createFromEndSeconds(std::move(ends));
    if (!timing) { return juce::Result::fail("These times can't be used: lyrics last a day at most."); }
    asset.source = std::make_shared<const PreparedSource>(std::move(frames), timing.timing);
    asset.lyrics = std::make_shared<const TimedText>(std::move(text));
    std::erase_if(pictures, [](const auto& picture) { return picture.lines.empty(); });
    asset.lyricPictures = std::move(pictures);
    asset.lyricSheet = std::make_shared<const LyricSheet>(std::move(sheet));
    asset.audio.reset();
    if (progress != nullptr) { progress->store(1.0); }
    return juce::Result::ok();
}

juce::Result prepareLyrics(Asset& asset, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    const auto invalid = asset.textSettings.validate();
    if (invalid.isNotEmpty()) { return juce::Result::fail(invalid); }
    auto read = timedtext::readPlain(asset.data.toString());
    if (!read) { return juce::Result::fail(read.error); }
    if (read.unread > 0) { return juce::Result::fail("Start each line with its times, like [0:12.500 - 0:15.000]."); }
    const auto font = asset.textSettings.font(30);
    asset.missingLetters.clear();
    LyricSheet sheet;
    for (const auto& line : read.text.lines) {
        if (cancelled(cancel)) { return juce::Result::fail("Source preparation cancelled."); }
        auto set = std::make_shared<LyricSheet::Line>();
        // The lyrics are sized as if every word were plain, so a bigger one
        // is, and no other line changes.
        const auto measure = [&](const juce::GlyphArrangement& glyphs) {
            ++set->plainRows;
            if (glyphs.getNumGlyphs() > 0) { set->widest = std::max(set->widest, glyphs.getBoundingBox(0, glyphs.getNumGlyphs(), true).getWidth()); }
        };
        if (!line.parts.empty()) {
            textlayout::eachRow(line.text, {}, asset.textSettings.wrap, textlayout::balanced, [&](const juce::String& row, const StyledParts&) { measure(textlayout::row(font, row)); });
        }
        int from = 0;
        textlayout::eachRow(line.text, line.parts, asset.textSettings.wrap, textlayout::balanced, [&](const juce::String& row, const StyledParts& parts) {
            auto glyphs = textlayout::row(asset.textSettings, 30, row, parts, &asset.missingLetters);
            if (line.parts.empty()) { measure(glyphs); }
            for (const auto& place : textlayout::placesOf(glyphs, row, line.text, from)) { set->places.push_back(place); }
            set->heights.push_back(textlayout::tallness(row, parts));
            set->rows.push_back(std::move(glyphs));
        });
        sheet.lines.push_back(std::move(set));
    }
    return drawLyrics(asset, std::move(read.text), std::move(sheet), cancel, progress);
}

bool finiteNumber(const juce::var& value) {
    return (value.isInt() || value.isInt64() || value.isDouble()) && std::isfinite(static_cast<double>(value));
}

juce::Result validateGplaFrame(const juce::var& frame, std::size_t& totalVertices) {
    const auto focalLength = frame.getProperty("focalLength", {});
    const auto objectsValue = frame.getProperty("objects", {});
    const auto* objects = objectsValue.getArray();
    if (!finiteNumber(focalLength) || objects == nullptr) {
        return juce::Result::fail("GPLA frames require a finite focalLength and an objects array.");
    }
    std::size_t frameVertices = 0;
    for (const auto& object : *objects) {
        const auto matrixValue = object.getProperty("matrix", {});
        const auto strokesValue = object.getProperty("vertices", {});
        const auto* matrix = matrixValue.getArray();
        const auto* strokes = strokesValue.getArray();
        if (matrix == nullptr || matrix->size() != 16 || strokes == nullptr || strokes->size() > 4096) {
            return juce::Result::fail("GPLA objects require a 16-value matrix and at most 4096 strokes.");
        }
        for (const auto& value : *matrix) {
            if (!finiteNumber(value)) {
                return juce::Result::fail("GPLA matrices must contain finite numbers.");
            }
        }
        for (const auto& strokeValue : *strokes) {
            const auto* stroke = strokeValue.getArray();
            if (stroke == nullptr || stroke->size() < 2) {
                return juce::Result::fail("GPLA strokes must contain at least two vertices.");
            }
            frameVertices += static_cast<std::size_t>(stroke->size());
            totalVertices += static_cast<std::size_t>(stroke->size());
            if (frameVertices > maximumShapesPerFrame || totalVertices > maximumSourceShapes) {
                return juce::Result::fail("GPLA exceeds the preparation budget (100000 vertices per frame or 1000000 total). Simplify the source.");
            }
            for (const auto& vertex : *stroke) {
                for (const auto* axis : { "x", "y", "z" }) {
                    if (!finiteNumber(vertex.getProperty(axis, {}))) {
                        return juce::Result::fail("GPLA vertices must contain finite X, Y and Z values.");
                    }
                }
            }
        }
    }
    return juce::Result::ok();
}

void addLines(const std::vector<osci::Line>& lines, ImportShapes& shapes) {
    shapes.reserve(shapes.size() + lines.size());
    for (const auto& line : lines) { shapes.push_back(std::make_unique<osci::Line>(line)); }
}

// Structural preflight protects the shared binary parser's unchecked matrix
// and stroke assumptions, and finds each frame for LineArtParser to decode.
struct GplaBinaryLayout {
    explicit GplaBinaryLayout(const juce::MemoryBlock& data) : bytes(static_cast<const char*>(data.getData())), size(data.getSize()) {}

    bool tag(const char* value) {
        if (!peek(value)) {
            return false;
        }
        position += 8;
        return true;
    }
    bool peek(const char* value) const {
        return size - position >= 8 && std::memcmp(bytes + position, value, 8) == 0;
    }
    bool integer(juce::int64& value) {
        if (size - position < 8) {
            return false;
        }
        value = static_cast<juce::int64>(juce::ByteOrder::littleEndianInt64(bytes + position));
        position += 8;
        return true;
    }
    bool number() {
        juce::int64 bits = 0;
        if (!integer(bits)) {
            return false;
        }
        double value;
        std::memcpy(&value, &bits, sizeof(value));
        return std::isfinite(value);
    }

    bool validate(const std::atomic<bool>* cancel) {
        juce::int64 ignored = 0;
        if (size % 8 != 0 || !tag("GPLA    ") || !integer(ignored) || !integer(ignored) || !integer(ignored) || !tag("FILE    ")) {
            return false;
        }
        juce::int64 reportedFrames = 0;
        while (!peek("DONE    ")) {
            const bool count = peek("fCount  ");
            const bool rate = peek("fRate   ");
            if (!integer(ignored) || !integer(ignored)) {
                return false;
            }
            if (count) {
                reportedFrames = ignored;
            }
            if (rate) {
                frameRate = static_cast<double>(ignored);
            }
        }
        if (!tag("DONE    ") || reportedFrames <= 0 || reportedFrames > static_cast<juce::int64>(maximumSourceFrames)
            || frameRate <= 0.0 || frameRate > 1000.0) {
            return false;
        }
        std::size_t totalVertices = 0;
        while (!peek("END GPLA")) {
            if (cancelled(cancel) || frames.size() >= maximumSourceFrames) {
                return false;
            }
            const auto start = position;
            if (!tag("FRAME   ")) {
                return false;
            }
            bool hasFocalLength = false;
            while (!peek("OBJECTS ")) {
                const bool focal = peek("focalLen");
                if (!integer(ignored) || (focal ? !number() : !integer(ignored))) {
                    return false;
                }
                hasFocalLength = hasFocalLength || focal;
            }
            if (!hasFocalLength || !tag("OBJECTS ")) {
                return false;
            }
            std::size_t frameVertices = 0;
            while (!peek("DONE    ")) {
                if (!tag("OBJECT  ") || !tag("MATRIX  ")) {
                    return false;
                }
                for (int index = 0; index < 16; ++index) {
                    if (!number()) {
                        return false;
                    }
                }
                if (!tag("DONE    ") || !tag("STROKES ")) {
                    return false;
                }
                int strokes = 0;
                while (!peek("DONE    ")) {
                    juce::int64 count = 0;
                    if (++strokes > 4096 || !tag("STROKE  ") || !tag("vertexCt") || !integer(count)
                        || count < 2 || count > static_cast<juce::int64>(maximumShapesPerFrame) || !tag("VERTICES")) {
                        return false;
                    }
                    frameVertices += static_cast<std::size_t>(count);
                    totalVertices += static_cast<std::size_t>(count);
                    if (frameVertices > maximumShapesPerFrame || totalVertices > maximumSourceShapes) {
                        return false;
                    }
                    for (juce::int64 index = 0; index < count * 3; ++index) {
                        if (!number()) {
                            return false;
                        }
                    }
                    if (!tag("DONE    ") || !tag("DONE    ")) {
                        return false;
                    }
                }
                if (!tag("DONE    ") || !tag("DONE    ")) {
                    return false;
                }
            }
            if (!tag("DONE    ")) {
                return false;
            }
            frames.push_back({ start, position - start });
        }
        return tag("END GPLA") && position == size && frames.size() == static_cast<std::size_t>(reportedFrames);
    }

    const char* bytes;
    const std::size_t size;
    std::size_t position = 0;
    double frameRate = 30.0;
    std::vector<std::pair<std::size_t, std::size_t>> frames;
};

juce::Result decodeGpla(Asset& asset, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    const bool binary = asset.data.getSize() >= 8 && std::memcmp(asset.data.getData(), "GPLA    ", 8) == 0;
    if (binary) {
        GplaBinaryLayout layout(asset.data);
        if (!layout.validate(cancel)) {
            return juce::Result::fail(cancelled(cancel) ? "Source import cancelled."
                : "Invalid or unsupported binary GPLA structure, or animation exceeds the 3600-frame / 1000000-vertex preparation budget.");
        }
        return prepareSourceFrames(asset, static_cast<int>(layout.frames.size()), layout.frameRate,
            [&](int frame, ImportShapes& shapes) {
                const auto [start, length] = layout.frames[static_cast<std::size_t>(frame)];
                addLines(LineArtParser::parseBinaryFrame(layout.bytes + start, static_cast<int>(length)), shapes);
                return juce::Result::ok();
            }, cancel, progress);
    }
    const auto text = asset.data.toString();
    const auto parsed = juce::JSON::parse(text);
    const auto framesValue = parsed.getProperty("frames", {});
    const auto* frames = framesValue.getArray();
    if (frames == nullptr || frames->isEmpty() || static_cast<std::size_t>(frames->size()) > maximumSourceFrames) {
        return juce::Result::fail("GPLA JSON requires a frames array containing 1-3600 frames.");
    }
    std::size_t totalVertices = 0;
    return prepareSourceFrames(asset, frames->size(), 30.0,
        [&](int frame, ImportShapes& shapes) {
            const auto& item = frames->getReference(frame);
            const auto validated = validateGplaFrame(item, totalVertices);
            if (validated.failed()) {
                return validated;
            }
            const auto objects = item.getProperty("objects", {});
            addLines(LineArtParser::generateFrame(*objects.getArray(), static_cast<double>(item.getProperty("focalLength", {}))), shapes);
            return juce::Result::ok();
        }, cancel, progress);
}
}

juce::Result arrangeLyrics(Asset& asset, const ArrangedLines& arranged) {
    if (asset.lyricSheet == nullptr || arranged.from.size() != arranged.text.lines.size()) { return juce::Result::fail("These lyrics aren't ready yet."); }
    if (arranged.text.empty()) { return juce::Result::fail("It's the only line. Delete the clip instead."); }
    auto sheet = *asset.lyricSheet;
    sheet.lines.clear();
    for (const auto line : arranged.from) { sheet.lines.push_back(asset.lyricSheet->lines.at(line)); }
    const auto written = timedtext::writePlain(arranged.text);
    const auto result = drawLyrics(asset, arranged.text, std::move(sheet), nullptr, nullptr);
    if (result.wasOk()) { asset.data.replaceAll(written.toRawUTF8(), written.getNumBytesAsUTF8()); }
    return result;
}

juce::Result lyricsFromFile(Asset& asset, int* unread) {
    const auto read = timedtext::read(asset.data, asset.extension);
    if (unread != nullptr) { *unread = read.unread; }
    if (!read) { return juce::Result::fail(read.error); }
    const auto plain = timedtext::writePlain(read.text);
    asset.data.replaceAll(plain.toRawUTF8(), plain.getNumBytesAsUTF8());
    asset.extension = timedtext::extension;
    if (asset.textSettings == TextSettings()) {
        asset.textSettings.alignment = 1;
        asset.textSettings.wrap = timedtext::usualWrap;
    }
    return juce::Result::ok();
}

void keepUnprepared(Asset& asset, const juce::String& why) {
    asset.unprepared = why;
    drawNothing(asset);
}

juce::Result decodeAsset(Asset& asset, const std::atomic<bool>* cancel, std::atomic<double>* progress, const juce::File& videoDecoder) try {
    if (progress != nullptr) {
        progress->store(0.0, std::memory_order_relaxed);
    }
    if (cancelled(cancel)) {
        return juce::Result::fail("Source import cancelled.");
    }
    const bool blender = asset.extension.equalsIgnoreCase(".blender");
    if (blender || texture::isSource(asset.extension)) {
        if (blender) {
            if (!asset.blenderSettings.valid() || asset.data.getSize() != 0) { return juce::Result::fail("Invalid Blender source settings."); }
        } else {
            // A picture another app shares: traced as it arrives, never ahead.
            if (!texture::decode(asset.data).has_value()) { return juce::Result::fail("This shared picture's settings are damaged."); }
            const auto error = asset.rasterSettings.validate();
            if (!error.empty()) { return juce::Result::fail(juce::String(error)); }
        }
        asset.liveIdentity = std::make_shared<const LiveSourceIdentity>();
        asset.source.reset();
        asset.audio.reset();
        if (progress != nullptr) { progress->store(1); }
        return juce::Result::ok();
    }
    asset.missing = false;
    asset.unprepared.clear();
    if (asset.isLinked()) {
        if (!asset.linked.existsAsFile()) { return keepMissing(asset, progress); }
    } else if (asset.data.getSize() == 0 || asset.data.getSize() > maximumSourceBytes) {
        return juce::Result::fail("Source files must contain data and be no larger than 64 MiB.");
    }
    if (asset.extension.equalsIgnoreCase(texture::captureExtension)) {
        // A capture of a shared picture: its traced frames, kept as they came.
        const auto frames = BakedSourceArchive::decode(asset.data);
        if (!frames) { return juce::Result::fail(juce::String(frames.error)); }
        asset.source = std::make_shared<const PreparedSource>(frames.source);
        asset.audio.reset();
        if (progress != nullptr) { progress->store(1); }
        return juce::Result::ok();
    }
    const auto extension = asset.extension.toLowerCase();
    if (extension == juce::String(generatorExtension.data(), generatorExtension.size())) {
        // A generator at its defaults: each clip draws it from its own values.
        const auto* definition = generatorOf(asset);
        if (definition == nullptr) { return juce::Result::fail("Unknown generator: " + asset.data.toString().trim()); }
        std::vector<double> defaults;
        for (const auto& spec : definition->parameters) { defaults.push_back(spec.defaultValue); }
        asset.source = generator::clipSource(*definition, 0, 60, [&](double) { return defaults; });
        asset.liveIdentity.reset();
        asset.audio.reset();
        if (progress != nullptr) { progress->store(1); }
        return juce::Result::ok();
    }
    if (extension == ".blender-capture") {
        auto capture = BlenderCaptureArchive::decode({static_cast<const std::uint8_t*>(asset.data.getData()), asset.data.getSize()}, cancel);
        if (!capture) { return juce::Result::fail(capture.error); }
        std::vector<std::shared_ptr<const motion::PreparedDrawing>> drawings;
        drawings.reserve(capture.frames.size());
        for (const auto& frame : capture.frames) {
            if (cancelled(cancel)) { return juce::Result::fail("Capture preparation cancelled."); }
            drawings.push_back(blenderDrawing(*frame));
            if (progress != nullptr) { progress->store(static_cast<double>(drawings.size()) / capture.frames.size()); }
        }
        asset.source = std::make_shared<const PreparedSource>(std::move(drawings), std::move(capture.timing));
        asset.liveIdentity.reset();
        asset.audio.reset();
        return juce::Result::ok();
    }
    if (osci::files::isVideo(extension)) {
        const auto invalid = asset.rasterSettings.validate();
        if (!invalid.empty()) { return juce::Result::fail(invalid); }
        const auto& settings = asset.rasterSettings;
        const auto decoder = videoDecoder != juce::File() ? videoDecoder : VideoSourcePreparer::usualDecoder();
        if (asset.bakedData.getSize() == 0) {
            asset.source.reset();
            const auto streamed = streamVideo(asset, videoBakeKey(asset), decoder, cancel, progress);
            if (streamed.failed() || asset.source != nullptr) { return streamed; }
        }
        // Traced now, a video too long for its points per frame keeps the
        // fewer it was drawn with, so its settings and cache say what it is.
        if (asset.bakedData.getSize() == 0) {
            auto traced = asset.isLinked() ? VideoSourcePreparer::prepare(asset.linked, decoder, settings, cancel, progress) : VideoSourcePreparer::prepare(asset.data, decoder, settings, cancel, progress);
            if (traced) { asset.rasterSettings.pointsPerFrame = traced.source->pointsPerFrame(); }
            return prepareBaked(asset, videoBakeKey(asset), [&] { return std::move(traced); },
                [&settings](const PreparedPointFrames& frames) { return frames.frameRate() == settings.videoFrameRate && frames.pointsPerFrame() == settings.pointsPerFrame; }, cancel, progress);
        }
        return prepareBaked(asset, videoBakeKey(asset), [] { return PreparedPointFrames::Result {nullptr, "The video's cache is missing."}; },
            [&settings](const PreparedPointFrames& frames) { return frames.frameRate() == settings.videoFrameRate && frames.pointsPerFrame() == settings.pointsPerFrame; }, cancel, progress);
    }
    if (osci::files::isImage(extension)) {
        const auto prepared = RasterSourcePreparer::prepare(asset.data.getData(), asset.data.getSize(), asset.rasterSettings, cancel, progress);
        if (!prepared) { return juce::Result::fail(prepared.error); }
        if (cancelled(cancel)) { return juce::Result::fail("Image preparation cancelled."); }
        asset.source = prepared.source;
        asset.audio.reset();
        if (progress != nullptr) { progress->store(1); }
        return juce::Result::ok();
    }
    if (extension == ".lua") {
        const auto settingsError = asset.bakeSettings.validate();
        if (!settingsError.empty()) { return juce::Result::fail(settingsError); }
        const auto& settings = asset.bakeSettings;
        const auto script = asset.data.toString();
        return prepareBaked(asset, sourceBakeKey(asset), [&] { return LuaBaker::bake(asset.name, script, settings, cancel, progress); },
            [&settings](const PreparedPointFrames& frames) {
                return frames.frameCount() == settings.frameCount() && frames.frameRate() == settings.frameRate && frames.pointsPerFrame() == settings.pointsPerFrame;
            }, cancel, progress);
    }
    if (osci::files::isAudio(extension)) {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        // A linked file is read where it is, never all in memory at once.
        std::unique_ptr<juce::AudioFormatReader> reader(asset.isLinked() ? formats.createReaderFor(asset.linked) : formats.createReaderFor(std::make_unique<juce::MemoryInputStream>(asset.data, false)));
        if (reader == nullptr || reader->lengthInSamples <= 0) {
            return juce::Result::fail("Couldn't decode this audio file. Check its contents and whether its codec is enabled in this build.");
        }
        const auto prepared = PreparedAudio::create(reader->sampleRate, reader->numChannels, static_cast<std::uint64_t>(reader->lengthInSamples),
            [&](float* const* channels, std::size_t channelCount, std::size_t first, std::size_t frames) {
                if (cancelled(cancel)) {
                    return false;
                }
                const bool read = reader->read(channels, static_cast<int>(channelCount), static_cast<juce::int64>(first), static_cast<int>(frames));
                if (read && progress != nullptr) {
                    progress->store(0.9 * static_cast<double>(first + frames) / reader->lengthInSamples, std::memory_order_relaxed);
                }
                return read;
            });
        if (cancelled(cancel)) {
            return juce::Result::fail("Source import cancelled.");
        }
        if (!prepared) {
            return juce::Result::fail(juce::String(prepared.error));
        }
        asset.audio = prepared.audio;
        asset.source.reset();
        if (progress != nullptr) {
            progress->store(1.0, std::memory_order_relaxed);
        }
        return juce::Result::ok();
    }
    if (extension == timedtext::extension) { return prepareLyrics(asset, cancel, progress); }
    if (extension == meshanimation::extension) { return prepareMeshAnimation(asset, cancel, progress); }
    if (extension == ".gpla") {
        return decodeGpla(asset, cancel, progress);
    }
    if (extension == svgsequence::extension) {
        const auto sequence = svgsequence::decode(asset.data);
        if (!sequence.has_value()) { return juce::Result::fail("This SVG sequence is damaged."); }
        const auto sharedPage = svgsequence::page(sequence->svgs.front());
        if (sharedPage.isEmpty()) { return juce::Result::fail("The first SVG of the sequence draws nothing."); }
        return prepareSourceFrames(asset, static_cast<int>(sequence->svgs.size()), sequence->frameRate,
            [&](int frame, ImportShapes& shapes) {
                return svgsequence::frameShapes(sequence->svgs[static_cast<std::size_t>(frame)], sharedPage, shapes)
                    ? juce::Result::ok() : juce::Result::fail("Frame " + juce::String(frame + 1) + " of the sequence isn't an SVG.");
            }, cancel, progress, {}, {}, true);
    }
    if (osci::files::isLottie(extension)) {
        const auto content = extension == ".lottie" ? osci::lottie::extractAnimationJsonFromDotLottie(asset.data)
            : asset.data.toString();
        if (content.isEmpty() || static_cast<std::size_t>(content.getNumBytesAsUTF8()) > maximumSourceBytes) {
            return juce::Result::fail("The Lottie source must contain an animation JSON no larger than 64 MiB.");
        }
        const auto json = juce::JSON::parse(content);
        const auto frameRate = json.getProperty("fr", {});
        const auto firstFrame = json.getProperty("ip", {});
        const auto lastFrame = json.getProperty("op", {});
        if (json.getDynamicObject() == nullptr || !json.getProperty("layers", {}).isArray()
            || !finiteNumber(frameRate) || !finiteNumber(firstFrame) || !finiteNumber(lastFrame)) {
            return juce::Result::fail("The JSON file is not a valid Lottie animation.");
        }
        const auto count = std::round(static_cast<double>(lastFrame) - static_cast<double>(firstFrame));
        if (count < 1.0 || count > maximumSourceFrames || static_cast<double>(frameRate) <= 0.0 || static_cast<double>(frameRate) > 1000.0) {
            return juce::Result::fail("Lottie animations must contain 1-3600 frames with a frame rate between 0 and 1000 fps.");
        }
        if (cancelled(cancel)) {
            return juce::Result::fail("Source import cancelled.");
        }
        juce::String error;
        OsciLottieParser parser(content, [&](juce::String message) { error = std::move(message); });
        if (error.isNotEmpty()) {
            return juce::Result::fail(error);
        }
        return prepareSourceFrames(asset, parser.getNumFrames(), parser.getFrameRate(),
            [&](int frame, ImportShapes& shapes) {
                parser.setFrame(frame);
                shapes = parser.draw();
                return error.isEmpty() ? juce::Result::ok() : juce::Result::fail(error);
            }, cancel, progress, {}, {}, true);
    }
    ImportShapes shapes;
    PreparedDrawing::Mesh faces;
    const auto content = asset.data.toString();
    if (extension == ".lsystem") {
        const auto prepared = motion::fractal::prepare(content, asset.fractalDepth, cancel);
        if (!prepared) { return juce::Result::fail(prepared.error); }
        shapes.reserve(prepared.segments.size());
        for (const auto& segment : prepared.segments) {
            shapes.push_back(std::make_unique<osci::Line>(osci::Point(segment[0], segment[1], 0), osci::Point(segment[2], segment[3], 0)));
        }
    } else if (extension == ".obj" && parts::isLineSet(content)) {
        // Parts split from another source keep their place and size, and
        // their faces are the ones their lines enclose.
        shapes = parts::lineSetShapes(content);
        faces = mesh::facesOfLines(shapes);
    } else if (extension == ".obj") {
        WorldObject object(content.toStdString(), !asset.originalSize);
        asset.fittedScale = object.fitScale;
        shapes = object.draw();
        faces = meshFaces(content.toStdString(), object.vs);
        // An OBJ of lines alone: the faces they enclose.
        if (faces.empty()) { faces = mesh::facesOfLines(shapes); }
    } else if (extension == ".svg" && drawing::isDrawing(content)) {
        // Drawings keep the place and size they were drawn at.
        for (auto [path, smooth] : drawing::paths(content)) {
            path.applyTransform(juce::AffineTransform::scale(1.0f, -1.0f));
            SvgParser::pathToShapes(path, shapes, false);
        }
    } else if (extension == ".svg") {
        SvgParser svg(content, false);
        if (!svg.loaded()) {
            return juce::Result::fail(SvgParser::readable(content) ? "This file isn't an SVG osci-motion can read."
                                                                   : "This SVG nests its elements too deeply to read: over 256 levels.");
        }
        shapes = svg.draw();
    } else if (extension == ".txt") {
        if (content.length() > TextSettings::mostLetters) {
            return juce::Result::fail("Text sources support up to 16,384 characters. Split longer text into separate sources.");
        }
        const auto error = asset.textSettings.validate();
        if (error.isNotEmpty()) { return juce::Result::fail(error); }
        // Motion titles retain their natural proportions and explicit line breaks.
        // The synth's fitted two-line text box is unsuitable for composition work.
        constexpr float height = 30;
        asset.missingLetters.clear();
        const auto glyphs = textlayout::rows(asset.textSettings, content, height, &asset.missingLetters);
        if (cancelled(cancel)) { return juce::Result::fail("Source preparation cancelled."); }
        if (glyphs.getNumGlyphs() == 0 && asset.missingLetters.isNotEmpty()) { return juce::Result::fail(textlayout::missingMessage(asset.missingLetters)); }
        if (asset.textSettings.animated()) { return prepareAnimatedText(asset, glyphs, asset.textSettings.font(height).getHeight(), cancel, progress); }
        juce::Path path;
        glyphs.createPath(path);
        SvgParser::pathToShapes(path, shapes, true);
    } else {
        return juce::Result::fail("This source type is not connected to the Motion importer yet.");
    }
    return prepareSourceFrames(asset, 1, 30.0, [&](int, ImportShapes& frame) {
        frame = std::move(shapes);
        return juce::Result::ok();
    }, cancel, progress, {}, std::move(faces), extension == ".svg" || extension == ".txt");
} catch (const std::bad_alloc&) {
    return juce::Result::fail("Not enough memory to prepare this source. Simplify or shorten it.");
} catch (const std::exception& error) {
    return juce::Result::fail("Source preparation failed: " + juce::String::fromUTF8(error.what()));
} catch (...) {
    return juce::Result::fail("Source preparation failed. Check that the file is valid and try a simpler source.");
}
}
