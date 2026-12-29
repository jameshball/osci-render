#include "StlReader.h"

#include "third_party/microstl/microstl.h"
#include <cmath>
#include <cstring>

namespace motion::scene3d {
namespace {
constexpr std::size_t headerBytes = 84, facetBytes = 50;

// A file that isn't text says how many facets it has, whatever its header
// says: some programs start those with "solid" too.
bool isText(const juce::MemoryBlock& data) {
    const auto* bytes = static_cast<const char*>(data.getData());
    if (data.getSize() >= headerBytes) {
        std::uint32_t facets = 0;
        std::memcpy(&facets, bytes + headerBytes - sizeof(facets), sizeof(facets));
        if (data.getSize() == headerBytes + facets * facetBytes) { return false; }
    }
    const juce::String start = juce::String::fromUTF8(bytes, static_cast<int>(std::min<std::size_t>(data.getSize(), 1024))).trimStart();
    return start.startsWithIgnoreCase("solid") && start.containsIgnoreCase("facet");
}

// A number too small to be kept as one stops microstl: it's nothing.
void dropTiny(std::string& text, std::size_t from) {
    for (auto at = text.find("e-", from); at != std::string::npos; at = text.find("e-", at)) {
        auto end = at + 2;
        auto power = 0;
        while (end < text.size() && text[end] >= '0' && text[end] <= '9') { power = std::min(1000, power * 10 + (text[end++] - '0')); }
        if (power < 30) {
            at = end;
            continue;
        }
        while (at > from && text[at - 1] != ' ' && text[at - 1] != '\t') { --at; }
        text.replace(at, end - at, "0");
    }
}

// Its text as microstl takes it: small letters, and one solid, where a file
// may hold several, one for each part. One cut short stays cut short. Which
// way a facet faces isn't used, so whatever is said of it can't be wrong.
std::string asOneSolid(const juce::MemoryBlock& data) {
    std::string text("solid\nfacet normal 0 0 0\nouter loop\nvertex 0 0 0\nvertex 0 0 0\nvertex 0 0 0\nendloop\nendfacet\n");
    text.reserve(text.size() + data.getSize() + 16);
    const auto* at = static_cast<const char*>(data.getData());
    const auto* const end = at + data.getSize();
    auto closed = false;
    while (at < end) {
        const auto* stop = std::find_if(at, end, [](char letter) { return letter == '\n' || letter == '\r'; });
        while (at < stop && (*at == ' ' || *at == '\t')) { ++at; }
        const auto from = text.size();
        std::transform(at, stop, std::back_inserter(text), [](char letter) { return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter; });
        const auto line = std::string_view(text).substr(from);
        const auto ends = line.starts_with("endsolid");
        if (!line.empty()) { closed = ends; }
        const auto faces = line.starts_with("facet"), corner = line.starts_with("vertex");
        if (ends || line.starts_with("solid")) {
            text.resize(from);
        } else {
            if (faces) { text.replace(from, std::string::npos, "facet normal 0 0 0"); }
            if (corner) { dropTiny(text, from); }
            text += '\n';
        }
        at = stop == end ? end : stop + 1;
    }
    if (closed) { text += "endsolid\n"; }
    return text;
}

struct Gathered final : microstl::Reader::Handler {
    Mesh mesh;
    bool disableRecalculateNormals() override { return true; }
    void onFacet(const float first[3], const float second[3], const float third[3], const float[3]) override {
        // Z is up in the programs that write these: y is, here.
        const std::array<std::array<float, 3>, 3> corners {{{first[0], first[2], -first[1]}, {second[0], second[2], -second[1]}, {third[0], third[2], -third[1]}}};
        for (const auto& corner : corners) {
            if (!std::all_of(corner.begin(), corner.end(), [](float value) { return std::isfinite(value); })) { return; }
        }
        if (corners[0] == corners[1] || corners[1] == corners[2] || corners[0] == corners[2]) { return; }
        const auto at = static_cast<std::uint32_t>(mesh.points.size());
        mesh.points.insert(mesh.points.end(), corners.begin(), corners.end());
        mesh.triangles.push_back({at, at + 1, at + 2});
    }
};
}

juce::Result readStl(const juce::File& file, Scene& scene) {
    juce::MemoryBlock data;
    if (file.getSize() > (juce::int64 {1} << 31)) { return juce::Result::fail("This STL file is too large to read, over 2 GB. Export it with less detail."); }
    if (!file.loadFileAsData(data)) { return juce::Result::fail("Couldn't read " + file.getFileName() + "."); }
    auto gathered = std::make_shared<Gathered>();
    microstl::Result read;
    if (isText(data)) {
        const auto text = asOneSolid(data);
        data.reset();
        read = microstl::Reader::readStlBuffer(text.data(), text.size(), *gathered);
    } else {
        // Nor is it microstl's to take what the header says for text.
        std::memset(data.getData(), 0, std::min(data.getSize(), headerBytes - sizeof(std::uint32_t)));
        read = microstl::Reader::readStlBuffer(static_cast<const char*>(data.getData()), data.getSize(), *gathered);
    }
    if (read != microstl::Result::Success) { return juce::Result::fail("This STL file is damaged or incomplete. Export it again."); }
    if (gathered->mesh.triangles.empty()) { return juce::Result::fail("There is nothing in this STL file."); }
    Object object;
    object.name = file.getFileNameWithoutExtension();
    object.places = {Place {}};
    object.shown = {0};
    object.meshCount = 1;
    object.mesh = [gathered](std::size_t, Mesh& mesh) {
        mesh = gathered->mesh;
        return juce::Result::ok();
    };
    scene.frames = 1;
    scene.objects.push_back(std::move(object));
    return juce::Result::ok();
}
}
