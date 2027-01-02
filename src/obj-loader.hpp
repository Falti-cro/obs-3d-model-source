#pragma once
#include <array>
#include <string>
#include <vector>

namespace obj {
struct Vertex {
    std::array<float, 3> position{};
    std::array<float, 3> normal{};
    std::array<float, 2> uv{};
    // Unreal lightmap atlas coordinate, in top-left glTF texture space.
    std::array<float, 2> lightmap_uv{};
};
struct Material {
    std::string name;
    std::string diffuse_map;
    std::string normal_map;
    std::string metallic_map;
    std::string roughness_map;
    // Embedded GLB image indices, -1 for no image. OBJ path maps stay unchanged.
    int base_image = -1, normal_image = -1, metallic_roughness_image = -1, emissive_image = -1, occlusion_image = -1;
    float occlusion_strength = 1.0f;
    float normal_scale = 1.0f;
    int gltf_alpha_mode = 0; // 0 legacy OBJ, 1 opaque, 2 mask, 3 blend
    float alpha_cutoff = 0.5f;
    bool double_sided = false;
    std::array<float, 3> ambient{0.0f, 0.0f, 0.0f};
    std::array<float, 3> diffuse{1.0f, 1.0f, 1.0f};
    std::array<float, 3> specular{0.0f, 0.0f, 0.0f};
    std::array<float, 3> emissive{0.0f, 0.0f, 0.0f};
    float shininess = 0.0f;
    float optical_density = 1.0f;
    int illumination_model = 2;
    bool has_ambient = false, has_specular = false, has_emissive = false;
    bool has_shininess = false, has_optical_density = false, has_roughness = false;
    float metallic = 0.0f;
    float roughness = 0.5f;
    float opacity = 1.0f;
};
struct Lightmap {
    int image = -1;
    std::array<float, 4> scale{}, add{};
    bool has_directionality = false;
    std::array<float, 4> directionality_scale{}, directionality_add{};
    int diagnostic_index=-1, diagnostic_texcoord=-1;
    std::array<float,4> diagnostic_atlas{};
    std::string diagnostic_node;
};
struct Submesh {
    std::string material_name;
    std::vector<Vertex> vertices;
    Lightmap lightmap;
};
struct Mesh {
    std::vector<Vertex> vertices; // retained for compatibility/diagnostics
    std::string material_library;
    std::vector<Material> materials;
    std::vector<Submesh> submeshes;
    std::vector<std::vector<unsigned char>> embedded_images;
    std::vector<std::string> warnings;
};
bool load(const std::string &path, Mesh &mesh, std::string &error);
}
