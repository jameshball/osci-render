#pragma once

namespace motion::ui {
// What an editor that takes over the Scene (of text, a script or a drawing) says
// of its work, so that saving the project takes it along.
class SceneEditing {
public:
    virtual ~SceneEditing() = default;
    // Whether there is anything in it that the project doesn't have yet.
    virtual bool edited() const = 0;
    // As its own button: into the project, if it can be used as it is.
    virtual void finish() = 0;
};
}
