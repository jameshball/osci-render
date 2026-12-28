#include "SourceDecoding.h"
#include "../model/PlainText.h"
#include "TextLayout.h"
#include "TimedTextFiles.h"
#include "../model/Cancellation.h"
#include "../model/DrawingFill.h"
#include <map>
#include <numeric>

// Lyrics and subtitles: read, set in their font, and drawn a few lines at a time.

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
    // Files keep thousandths, so a time meant for a frame can be written just
    // after it: half of one sooner, or it would show a frame late.
    const auto shown = [](double time) { return std::max(time - .0005, time / 2); };
    // Every moment what shows changes, and what shows from each.
    std::vector<double> moments {0};
    for (const auto& line : lines) {
        moments.push_back(shown(line.start));
        moments.push_back(shown(line.end));
    }
    std::sort(moments.begin(), moments.end());
    moments.erase(std::unique(moments.begin(), moments.end(), [](double a, double b) { return b - a < 1.0e-6; }), moments.end());
    std::vector<std::vector<const LyricSheet::Line*>> showing(moments.size());
    std::vector<LyricPicture> pictures(moments.size());
    std::size_t tallest = 1;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        for (auto moment = static_cast<std::size_t>(std::lower_bound(moments.begin(), moments.end(), shown(lines[index].start) - 1.0e-6) - moments.begin()); moment < moments.size() && moments[moment] < shown(lines[index].end) - 1.0e-6; ++moment) {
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
            std::vector<std::unique_ptr<osci::Shape>> shapes;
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
            for (const auto& place : sheet.lines[line]->places) { sung->push_back(shown(timed.sungAt(place.letter, place.word, letters))); }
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
}

juce::Result prepareLyrics(Asset& asset, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    const auto invalid = asset.textSettings.validate();
    if (invalid.isNotEmpty()) { return juce::Result::fail(invalid); }
    auto read = timedtext::readPlain(plainText(asset.data));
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
}
