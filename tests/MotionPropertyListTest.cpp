#include <JuceHeader.h>
#include "../Source/motion/import/SourceDecoding.h"
#include "../Source/motion/model/PropertyList.h"

// A target's properties, listed once for Properties, the Graph, timeline
// lanes and search: what makes it first, each under its heading, and what
// does nothing here marked so.
class MotionPropertyListTest : public juce::UnitTest {
public:
    MotionPropertyListTest() : juce::UnitTest("Motion property list", "Motion") {}

    // A generator's clip on a track of its own, with a Bulge effect when
    // `effect` is set; returns the clip's id.
    static motion::Id addGenerator(motion::Project& project, const char* kind, motion::Id id, motion::Id effect = 0) {
        auto asset = std::make_shared<motion::Asset>();
        asset->id = id;
        asset->name = motion::findGenerator(kind)->name.data();
        asset->extension = ".generator";
        asset->data.append(kind, std::strlen(kind));
        const auto decoded = motion::decodeAsset(*asset);
        jassert(decoded.wasOk());
        project.assets.push_back(asset);
        auto clip = motion::Document::makeClip(id + 1, *asset, 0);
        clip.duration = 2;
        if (effect != 0) { clip.effects.push_back(motion::makeEffect(effect, *motion::effectDefinition("bulge"))); }
        motion::Track track;
        track.id = id + 2;
        track.insert(clip, project.tempo());
        project.tracks.push_back(track);
        return id + 1;
    }

    static const motion::ListedProperty* find(const std::vector<motion::ListedProperty>& listed, std::string_view id) {
        const auto found = std::find_if(listed.begin(), listed.end(), [&](const auto& property) { return property.spec.id == id; });
        return found != listed.end() ? &*found : nullptr;
    }

    void runTest() override {
        beginTest("A generator's own numbers come first, under its name; the rest under their headings");
        motion::Project project;
        project.duration = 10;
        const auto sphere = addGenerator(project, "sphere", 100, 300);
        expect(!motion::projectHasLight(project));
        const auto listed = motion::propertiesOf(project, sphere, false);
        const auto* generator = motion::findGenerator("sphere");
        expect(!listed.empty() && listed.size() > generator->parameters.size());
        for (std::size_t index = 0; index < generator->parameters.size(); ++index) {
            expect(listed[index].spec.id == generator->parameters[index].id && listed[index].makes && listed[index].section == generator->name);
        }
        for (std::size_t index = generator->parameters.size(); index < listed.size(); ++index) {
            expect(!listed[index].makes && !listed[index].section.empty(), juce::String(listed[index].spec.id.data()));
        }
        expect(find(listed, "position.x")->section == "Transform" && find(listed, "opacity")->section == "Appearance" && find(listed, "edges")->section == "Surface");

        beginTest("Lit by lights does something only with a light in the project");
        expect(!find(listed, "lit")->relevant && find(motion::propertiesOf(project, sphere, true), "lit")->relevant);

        beginTest("A light lists only what it has: its colour with what makes it, its opacity as doing nothing");
        const auto light = addGenerator(project, "pointLight", 200);
        expect(motion::projectHasLight(project));
        const auto lit = motion::propertiesOf(project, light, true);
        expect(find(lit, "scale.x") == nullptr && find(lit, "anchor.x") == nullptr && find(lit, "beam") == nullptr && find(lit, "lit") == nullptr && find(lit, "rotation.x") == nullptr);
        expect(find(lit, "position.x") != nullptr && find(lit, "red")->makes && find(lit, "red")->section == "Point light");
        expect(!find(lit, "opacity")->relevant);
        const auto firstOther = std::find_if(lit.begin(), lit.end(), [](const auto& property) { return !property.makes; });
        expect(std::all_of(firstOther, lit.end(), [](const auto& property) { return !property.makes; }), "what makes it is listed first");

        beginTest("An effect lists its parameters; the Scope its picture");
        const auto effect = motion::propertiesOf(project, 300, true);
        expectEquals(static_cast<int>(effect.size()), static_cast<int>(motion::effectDefinition("bulge")->parameters.size()));
        expect(std::all_of(effect.begin(), effect.end(), [](const auto& property) { return property.section == "Effect"; }));
        const auto scope = motion::propertiesOf(project, project.beam.id, true);
        expectEquals(static_cast<int>(scope.size()), static_cast<int>(motion::beamPropertySpecs.size()));
        expect(scope.front().section == "Picture");
        expect(motion::propertiesOf(project, 999999, true).empty());
    }
};

static MotionPropertyListTest motionPropertyListTest;
