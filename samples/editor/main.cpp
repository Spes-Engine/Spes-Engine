// Minimal editor executable: viewport, hierarchy, properties, log and C++ gameplay hot reload.
//
//   spes_editor [--scene=<path>] [--gameplay=<path to spes_gameplay>] [--frames=N] [--validation]
//
// Exit code 77 means "skipped" (no window system or Vulkan device; SPES_REQUIRE_GPU=1 makes that a
// failure). All editor logic lives in spes::editor; the fly camera comes from samples/common.
#include "../common/fly_camera.h"

#include "spes/editor/editor_app.h"

int main(int argc, char** argv) {
    return spes::editor::runEditor(argc, argv, &spes::sample::updateFlyCamera);
}
