#include <JuceHeader.h>

namespace {

// Builds a binary .gpla file word by word: tags are eight characters, values are 64-bit.
class GplaWriter {
public:
    GplaWriter& tag(const char* name) {
        char chars[8] = { ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ' };
        std::memcpy(chars, name, std::min<std::size_t>(std::strlen(name), 8));
        std::int64_t word = 0;
        for (int i = 0; i < 8; i++) {
            word |= static_cast<std::int64_t>(static_cast<unsigned char>(chars[i])) << (i * 8);
        }
        words.push_back(word);
        return *this;
    }

    GplaWriter& integer(std::int64_t value) {
        words.push_back(value);
        return *this;
    }

    GplaWriter& number(double value) {
        std::int64_t word = 0;
        std::memcpy(&word, &value, sizeof(word));
        words.push_back(word);
        return *this;
    }

    GplaWriter& header() {
        return tag("GPLA").integer(1).integer(0).integer(0).tag("FILE").tag("fCount").integer(1).tag("fRate").integer(24).tag("DONE");
    }

    GplaWriter& frameStart() {
        return tag("FRAME").tag("focalLen").number(1.0).tag("OBJECTS");
    }

    GplaWriter& identityMatrix() {
        tag("MATRIX");
        for (int i = 0; i < 16; i++) {
            number(i % 5 == 0 ? 1.0 : 0.0);
        }
        return tag("DONE");
    }

    GplaWriter& stroke(std::initializer_list<std::array<double, 3>> points) {
        tag("STROKE");
        if (points.size() > 0) {
            tag("vertexCt").integer(static_cast<std::int64_t>(points.size())).tag("VERTICES");
            for (const auto& point : points) {
                number(point[0]).number(point[1]).number(point[2]);
            }
            tag("DONE");
        }
        return tag("DONE");
    }

    std::vector<std::vector<osci::Line>> parse() const {
        int frameRate = 0;
        return LineArtParser::parseBinaryFrames(reinterpret_cast<const char*>(words.data()), static_cast<int>(words.size() * sizeof(std::int64_t)), frameRate);
    }

private:
    std::vector<std::int64_t> words;
};

} // namespace

class LineArtParserTests : public juce::UnitTest {
public:
    LineArtParserTests() : juce::UnitTest("Line art parser", "LineArt") {}

    void runTest() override {
        beginTest("A binary file draws its stroke");
        {
            GplaWriter file;
            file.header().frameStart().tag("OBJECT").identityMatrix().tag("STROKES").stroke({ { 0.0, 0.0, -1.0 }, { 0.5, 0.5, -1.0 } }).tag("DONE").tag("DONE").tag("DONE").tag("END GPLA");
            const auto frames = file.parse();
            expectEquals(static_cast<int>(frames.size()), 1);
            expectEquals(frames.empty() ? -1 : static_cast<int>(frames[0].size()), 1);
        }

        beginTest("An empty stroke is skipped, not read");
        {
            GplaWriter file;
            file.header().frameStart().tag("OBJECT").identityMatrix().tag("STROKES").stroke({}).stroke({ { 0.0, 0.0, -1.0 }, { 0.5, 0.5, -1.0 } }).tag("DONE").tag("DONE").tag("DONE").tag("END GPLA");
            const auto frames = file.parse();
            expectEquals(static_cast<int>(frames.size()), 1);
            expectEquals(frames.empty() ? -1 : static_cast<int>(frames[0].size()), 1);
        }

        beginTest("An object with only empty strokes draws nothing");
        {
            GplaWriter file;
            file.header().frameStart().tag("OBJECT").identityMatrix().tag("STROKES").stroke({}).tag("DONE").tag("DONE").tag("DONE").tag("END GPLA");
            const auto frames = file.parse();
            expectEquals(static_cast<int>(frames.size()), 1);
            expect(frames.empty() || frames[0].empty());
        }

        beginTest("An object without a matrix is skipped");
        {
            GplaWriter file;
            file.header().frameStart().tag("OBJECT").tag("STROKES").stroke({ { 0.0, 0.0, -1.0 }, { 0.5, 0.5, -1.0 } }).tag("DONE").tag("DONE").tag("DONE").tag("END GPLA");
            const auto frames = file.parse();
            expectEquals(static_cast<int>(frames.size()), 1);
            expect(frames.empty() || frames[0].empty());
        }

        beginTest("JSON whose fields are the wrong type falls back instead of crashing");
        {
            for (const juce::String json : {
                     juce::String(R"json({"frames": 3})json"),
                     juce::String(R"json({"frames": [{"objects": 5, "focalLength": 1}]})json"),
                     juce::String(R"json({"frames": [{"objects": [{"vertices": 5, "matrix": "x"}], "focalLength": 1}]})json"),
                     juce::String(R"json({"frames": [{"objects": [{"vertices": [7, []], "matrix": [1, 0]}], "focalLength": 1}]})json"),
                     juce::String(R"json([1, 2])json"),
                 }) {
                const auto frames = LineArtParser::parseJsonFrames(json);
                expect(!frames.empty(), json);
            }
        }

        beginTest("JSON with a short matrix is skipped");
        {
            const auto objects = juce::JSON::parse(R"json([{"vertices": [[{"x": 0, "y": 0, "z": -1}, {"x": 1, "y": 1, "z": -1}]], "matrix": [1, 0, 0]}])json");
            expect(objects.isArray());
            if (objects.isArray()) {
                expect(LineArtParser::generateFrame(*objects.getArray(), 1.0).empty());
            }
        }
    }
};

static LineArtParserTests lineArtParserTests;
