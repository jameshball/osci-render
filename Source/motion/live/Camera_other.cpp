#include "Camera.h"

// Systems osci-motion can't take a camera's picture from yet.
#if !JUCE_MAC
namespace motion::camera {
namespace {
class NoSystem final : public System {
public:
    bool available() const override { return false; }
    std::vector<Device> devices() override { return {}; }
    std::unique_ptr<Stream> open(const juce::String&, Receive) override { return nullptr; }
};
}

System& System::native() {
    static NoSystem system;
    return system;
}
}
#endif
