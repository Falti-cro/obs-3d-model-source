#include "../src/scene-planes.hpp"
#include <cstdlib>
#include <cmath>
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
        for (auto field : {"name","enabled","x","y","z","width","height","scale_percent","yaw","pitch","roll","debug_mode"})
            check(keys.insert(key(i, field)).second);
    const auto near = [](float a, float b) { return std::abs(a - b) < 0.0001f; };
    for (auto percent : {0, 10, 100, 175, 800, 900}) {
        const auto d = scaled_dimensions(0.8f, 0.45f, percent);
        const float factor = std::clamp(percent == 0 ? 100 : percent, 10, 800) / 100.0f;
        check(near(d[0], 0.8f * factor) && near(d[1], 0.45f * factor));
        check(near(d[0] / d[1], 16.0f / 9.0f));
    }
    const auto arbitrary = scaled_dimensions(1.0f, 2.0f, 800);
    check(near(arbitrary[0], 8.0f) && near(arbitrary[1], 16.0f));
    const auto min = scaled_dimensions(0.0f, 0.0f, 10);
    check(near(min[0], 0.005f) && near(min[1], 0.005f));
    Plane plane;
    check(plane.yaw == 180.0f);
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
