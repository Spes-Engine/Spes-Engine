#pragma once

#include "spes/platform/input.h"
#include "spes/render/camera.h"

namespace spes::editor {

// Runs the minimal editor:
//   spes_editor [--scene=<path>] [--gameplay=<path to spes_gameplay>] [--frames=N] [--validation]
//
// `updateCamera` is provided by the executable (samples/common/fly_camera.h) so the editor module does
// not depend on samples. It is not called in --frames=N mode.
// Exit codes: 0 success, 1 failure, 77 skipped (no window system / Vulkan device unless
// SPES_REQUIRE_GPU=1).
int runEditor(int argc, char** argv, void (*updateCamera)(render::Camera&, const InputState&, f32));

}  // namespace spes::editor
