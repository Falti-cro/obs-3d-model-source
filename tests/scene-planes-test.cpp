#include "../src/scene-planes.hpp"
#include <cstdlib>
#include <iostream>
#include <set>

static void check(bool result)
{
    if (!result) { std::cerr << "Scene planes regression\n"; std::exit(1); }
}

int main()
{
    using namespace scene_planes;
    check(clamp_count(-1) == 0);
    check(clamp_count(4) == 4);
    check(clamp_count(100000) == max_count);
    check(key(0, "name") == "scene_name");
    check(key(0, "enabled") == "scene_plane_enabled");
    check(key(0, "yaw") == "scene_plane_yaw");
    check(key(3, "name") == "scene_plane_4_name");
    std::set<std::string> keys;
    for (size_t i = 0; i < max_count; ++i)
        for (auto field : {"name","enabled","x","y","z","width","height","yaw","pitch","roll","debug_mode"})
            check(keys.insert(key(i, field)).second);
    Plane plane;
    check(!plane.active());
    plane.name = "Presenter";
    check(!plane.active());
    plane.enabled = true;
    check(plane.active());
    plane.name.clear();
    check(!plane.active());
    plane.debug_mode = 2;
    check(plane.active());
}
