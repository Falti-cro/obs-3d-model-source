#pragma once
#include "obj-loader.hpp"
namespace glb {
// Static, self-contained glTF 2.0 binary. Converts to the same CPU mesh and
// normalized bounds used by the legacy OBJ renderer.
bool load(const std::string &path, obj::Mesh &mesh, std::string &error);
}
