#include "../src/glb-loader.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

static void check(bool ok,const char *message) {
    if(!ok){std::cerr<<message<<"\n";std::exit(1);}
}
static void u32(std::vector<unsigned char>& b,uint32_t v) {
    for(int i=0;i<4;++i)b.push_back(static_cast<unsigned char>(v>>(8*i)));
}
template<class T> void raw(std::vector<unsigned char>& b,const T& a) {
    const auto *p=reinterpret_cast<const unsigned char*>(&a);b.insert(b.end(),p,p+sizeof(a));
}
static void glb_fixture(const std::filesystem::path &path) {
    std::vector<unsigned char> bin;
    const float positions[9]={0,0,0,1,0,0,0,1,0};
    const float normals[9]={0,0,1,0,0,1,0,0,1};
    const float uv[6]={0,0,1,0,0,1};
    const uint16_t indices[3]={0,1,2};
    raw(bin,positions);raw(bin,normals);raw(bin,uv);raw(bin,indices);bin.resize(104,0);
    // Tiny 1x1 PNG, embedded as a real bufferView.
    const unsigned char png[]={137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,8,2,0,0,0,144,119,83,222,0,0,0,12,73,68,65,84,8,215,99,248,207,192,0,0,3,1,1,0,24,221,141,176,0,0,0,0,73,69,78,68,174,66,96,130};
    bin.insert(bin.end(),png,png+sizeof(png));
    const auto len=bin.size();while(bin.size()%4)bin.push_back(0);
    std::string json=R"({"asset":{"version":"2.0"},"extensionsUsed":["KHR_materials_unlit","KHR_texture_transform"],"extensionsRequired":["KHR_materials_unlit"],"scene":0,"scenes":[{"nodes":[0,1]},{"nodes":[2]}],"nodes":[{"mesh":0},{"children":[3],"translation":[3,0,0]},{"mesh":0,"translation":[100,0,0]},{"mesh":0,"scale":[-1,2,1]}],"meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}],"materials":[{"name":"Baked","extensions":{"KHR_materials_unlit":{}},"alphaMode":"MASK","alphaCutoff":0.4,"doubleSided":true,"pbrMetallicRoughness":{"baseColorTexture":{"index":0,"extensions":{"KHR_texture_transform":{"offset":[0.25,0.125]}}},"baseColorFactor":[1,1,1,0.8]}}],"textures":[{"source":0}],"images":[{"bufferView":4,"mimeType":"image/png"}],"buffers":[{"byteLength":)" + std::to_string(len)+ R"(}],"bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":36},{"buffer":0,"byteOffset":72,"byteLength":24},{"buffer":0,"byteOffset":96,"byteLength":6},{"buffer":0,"byteOffset":104,"byteLength":)"+std::to_string(sizeof(png))+R"(}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},{"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},{"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"},{"bufferView":3,"componentType":5123,"count":3,"type":"SCALAR"}]})";
    while(json.size()%4)json.push_back(' ');
    std::vector<unsigned char> bytes;
    u32(bytes,0x46546c67);u32(bytes,2);u32(bytes,static_cast<uint32_t>(28+json.size()+bin.size()));
    u32(bytes,static_cast<uint32_t>(json.size()));u32(bytes,0x4e4f534a);bytes.insert(bytes.end(),json.begin(),json.end());
    u32(bytes,static_cast<uint32_t>(bin.size()));u32(bytes,0x004e4942);bytes.insert(bytes.end(),bin.begin(),bin.end());
    std::ofstream out(path,std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
}

// Distinct node-level decode parameters on one shared material and atlas.
// A third instance has no lightmap and a fourth references a missing UV set.
static void epic_fixture(const std::filesystem::path &path,bool enhanced=true) {
    std::vector<unsigned char> bin;
    const float positions[9]={0,0,0,1,0,0,0,1,0};
    const float uv0[6]={0,0,1,0,0,1};
    const float uv1[6]={0.2f,0.4f,0.8f,0.4f,0.2f,0.8f};
    raw(bin,positions);raw(bin,uv0);raw(bin,uv1);
    // The CPU loader only checks embedded bytes. GPU decode is exercised
    // separately with the official PNG atlases in the real Epic fixture.
    bin.insert(bin.end(),{137,80,78,71});
    std::string json=R"({"asset":{"version":"2.0"},"extensionsUsed":["EPIC_lightmap_textures"],"extensionsRequired":["EPIC_lightmap_textures"],"extensions":{"EPIC_lightmap_textures":{"lightmaps":[{"texture":{"index":0,"texCoord":1},"lightmapScale":[1,2,3,4],"lightmapAdd":[0,0,0,-1],"directionalityScale":[1,2,3,0],"directionalityAdd":[-0.25,0,0.5,0.8],"coordinateScaleBias":[0.5,0.5,0.1,0.2]},{"texture":{"index":0,"texCoord":1},"lightmapScale":[2,3,4,5],"lightmapAdd":[0,0,0,-2],"directionalityScale":[1,2,3],"coordinateScaleBias":[0.25,0.5,0.6,0.3]},{"texture":{"index":0,"texCoord":2},"lightmapScale":[1,1,1,1],"lightmapAdd":[0,0,0,0],"coordinateScaleBias":[1,1,0,0]}]}},"scene":0,"scenes":[{"nodes":[0,1,2,3]}],"nodes":[{"mesh":0,"extensions":{"EPIC_lightmap_textures":{"lightmap":0}}},{"mesh":0,"translation":[2,0,0],"extensions":{"EPIC_lightmap_textures":{"lightmap":1}}},{"mesh":0,"translation":[4,0,0]},{"mesh":0,"translation":[6,0,0],"extensions":{"EPIC_lightmap_textures":{"lightmap":2}}}],"meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1,"TEXCOORD_1":2},"material":0}]}],"materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}},"occlusionTexture":{"index":0,"strength":0.65}}],"textures":[{"source":0}],"images":[{"bufferView":3,"mimeType":"image/png"}],"buffers":[{"byteLength":88}],"bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":24},{"buffer":0,"byteOffset":60,"byteLength":24},{"buffer":0,"byteOffset":84,"byteLength":4}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},{"bufferView":1,"componentType":5126,"count":3,"type":"VEC2"},{"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"}]})";
    if(!enhanced) {
        const std::string fields[]={",\"directionalityScale\":[1,2,3,0],\"directionalityAdd\":[-0.25,0,0.5,0.8]",",\"directionalityScale\":[1,2,3]"};
        for(const auto &fields_to_remove:fields) {
            const auto offset=json.find(fields_to_remove);
            check(offset!=std::string::npos,"Old GLB test fixture");
            json.erase(offset,fields_to_remove.size());
        }
    }
    while(json.size()%4)json.push_back(' ');
    std::vector<unsigned char> bytes;
    u32(bytes,0x46546c67);u32(bytes,2);u32(bytes,static_cast<uint32_t>(28+json.size()+bin.size()));
    u32(bytes,static_cast<uint32_t>(json.size()));u32(bytes,0x4e4f534a);bytes.insert(bytes.end(),json.begin(),json.end());
    u32(bytes,static_cast<uint32_t>(bin.size()));u32(bytes,0x004e4942);bytes.insert(bytes.end(),bin.begin(),bin.end());
    std::ofstream out(path,std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
}

int main() {
    namespace fs=std::filesystem;
    const fs::path file=fs::current_path()/"glb-loader-fixture.glb";
    glb_fixture(file);
    obj::Mesh m;std::string err;
    const bool loaded=glb::load(file.u8string(),m,err);
    check(loaded,err.c_str());
    check(m.vertices.size()==6&&m.submeshes.size()==1,"GLB scene selection/instances");
    check(m.embedded_images.size()==1&&m.embedded_images[0][0]==137,"GLB embedded image");
    const auto &mat=m.materials[0];
    check(mat.illumination_model==0&&mat.base_image==0&&mat.gltf_alpha_mode==2&&mat.double_sided,"GLB material flags");
    const auto near=[](float a,float b){return std::abs(a-b)<0.0001f;};
    check(near(mat.alpha_cutoff,.4f)&&near(mat.opacity,.8f),"GLB alpha factors");
    check(near(m.vertices[0].position[0],-1)&&near(m.vertices[3].position[0],1),"GLB shared bounds / parent transform");
    check(near(m.vertices[0].uv[0],.25f)&&near(m.vertices[0].uv[1],.875f),"GLB UV origin and texture transform");
    for(const auto &v:m.vertices)check(near(v.normal[2],1),"GLB inverse-transpose normal transform");
    for(size_t i=0;i<m.vertices.size();i+=3) {
        const auto &a=m.vertices[i].position,&b=m.vertices[i+1].position,&c=m.vertices[i+2].position;
        check((b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0])>0,"GLB mirror winding");
    }
    fs::remove(file);
    epic_fixture(file);
    check(glb::load(file.u8string(),m,err),err.c_str());
    check(m.vertices.size()==12&&m.submeshes.size()==3,"Unreal lightmap batches and missing UV fallback");
    check(m.embedded_images.size()==1,"Unreal atlas image deduplication");
    check(m.materials[0].occlusion_image==0&&near(m.materials[0].occlusion_strength,.65f),"Baked GLB AO sampler and strength");
    int baked=0,unbaked=0;
    for(const auto &sub:m.submeshes) {
        if(sub.lightmap.image<0) {
            check(sub.vertices.size()==6,"Unlightmapped instances preserve material batch");
            ++unbaked;continue;
        }
        check(sub.vertices.size()==3&&sub.lightmap.image==0,"One draw per node-level lightmap");
        check(near(sub.vertices[0].uv[0],0)&&near(sub.vertices[0].uv[1],1),"Base map UV unchanged");
        const auto first=sub.vertices[0].lightmap_uv;
        if(near(sub.lightmap.scale[3],4)) {
            check(near(first[0],.2f)&&near(first[1],.2f)&&near(sub.lightmap.add[3],-1),"First atlas scale/bias & decode");
            check(sub.lightmap.has_directionality&&near(sub.lightmap.directionality_scale[2],3)&&near(sub.lightmap.directionality_add[3],.8f),"Valid directional metadata retained per lightmap");
            check(sub.lightmap.diagnostic_index==0&&sub.lightmap.diagnostic_texcoord==1&&near(sub.lightmap.diagnostic_atlas[0],.5f),"First diagnostic mapping metadata");
        } else {
            check(near(sub.lightmap.scale[3],5)&&near(first[0],.65f)&&near(first[1],.25f)&&near(sub.lightmap.add[3],-2),"Second atlas scale/bias & decode");
            check(!sub.lightmap.has_directionality,"Incomplete/malformed directional metadata retains valid scalar map");
            check(sub.lightmap.diagnostic_index==1&&sub.lightmap.diagnostic_texcoord==1&&near(sub.lightmap.diagnostic_atlas[0],.25f),"Second diagnostic mapping metadata");
        }
        ++baked;
    }
    check(baked==2&&unbaked==1,"Unreal mixed static/dynamic geometry");
    check(std::any_of(m.warnings.begin(),m.warnings.end(),[](const auto &w){return w.find("lightmap UV attribute is missing")!=std::string::npos;}),"Missing lightmap UV warning");
    check(std::any_of(m.warnings.begin(),m.warnings.end(),[](const auto &w){return w.find("directionality metadata")!=std::string::npos;}),"Malformed directional lightmap warning");
    fs::remove(file);
    epic_fixture(file,false);
    check(glb::load(file.u8string(),m,err),err.c_str());
    baked=0;
    for(const auto &sub:m.submeshes) if(sub.lightmap.image>=0) {++baked;check(!sub.lightmap.has_directionality,"Old GLB remains scalar");}
    check(baked==2,"Legacy lightmap integrity");
    fs::remove(file);
    {std::ofstream invalid(file,std::ios::binary);invalid<<"not a glb";}
    check(!glb::load(file.u8string(),m,err)&&m.vertices.empty()&&!err.empty(),"GLB invalid-file handling");
    fs::remove(file);
    std::cout<<"GLB static scene, embedded image, transforms, UV, alpha, error checks passed\n";
}
