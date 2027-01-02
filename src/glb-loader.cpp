#include "glb-loader.hpp"
#define CGLTF_IMPLEMENTATION
#include "third_party/cgltf.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <map>
#include <cstdlib>
#include <stdexcept>
#include <unordered_set>

namespace glb {
namespace {
using V3 = std::array<float,3>;
constexpr size_t max_file = 512u*1024u*1024u;
constexpr size_t max_vertices = 6000000;
V3 cross(const V3 &a,const V3 &b) { return {{a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]}}; }
V3 sub(const V3 &a,const V3 &b) { return {{a[0]-b[0],a[1]-b[1],a[2]-b[2]}}; }
float dot(const V3 &a,const V3 &b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
V3 normalized(const V3 &v) {
    const float len=std::sqrt(dot(v,v));
    if(!std::isfinite(len)||len<1e-12f) return {{0,0,0}};
    return {{v[0]/len,v[1]/len,v[2]/len}};
}
bool finite(const V3 &v) { return std::all_of(v.begin(),v.end(),[](float f){return std::isfinite(f);}); }
std::string status(cgltf_result r) { return std::to_string(static_cast<int>(r)); }

struct UVTransform {
    int index=0;
    float ox=0,oy=0,sx=1,sy=1,rot=0;
    explicit UVTransform(const cgltf_texture_view *v=nullptr) {
        if(!v) return;
        index=v->texcoord;
        if(v->has_transform) {
            const auto &t=v->transform;
            if(t.has_texcoord) index=t.texcoord;
            ox=t.offset[0]; oy=t.offset[1]; sx=t.scale[0]; sy=t.scale[1]; rot=t.rotation;
        }
    }
    bool same(const UVTransform &b) const {
        return index==b.index && std::abs(ox-b.ox)<1e-6f && std::abs(oy-b.oy)<1e-6f &&
            std::abs(sx-b.sx)<1e-6f && std::abs(sy-b.sy)<1e-6f && std::abs(rot-b.rot)<1e-6f;
    }
    std::array<float,2> apply(float u,float v) const {
        const float c=std::cos(rot), s=std::sin(rot);
        // glTF UV origin is top-left; our existing OBJ shader flips V.
        return {{ox+c*(u*sx)-s*(v*sy), 1.0f-(oy+s*(u*sx)+c*(v*sy))}};
    }
};
// cgltf preserves unknown extension JSON. Reuse its JSON tokenizer, while
// checking every numeric field and array shape before interpreting the data.
constexpr const char *epic_lightmap_extension = "EPIC_lightmap_textures";
const char *find_extension(const cgltf_extension *extensions, size_t count) {
    for(size_t i=0;i<count;++i)
        if(extensions[i].name && std::strcmp(extensions[i].name,epic_lightmap_extension)==0)
            return extensions[i].data;
    return nullptr;
}
class ExtensionJson {
    const char *json;
    std::vector<jsmntok_t> tokens;
public:
    explicit ExtensionJson(const char *source):json(source?source:"") {
        jsmn_parser parser; jsmn_init(&parser);
        const size_t len=std::strlen(json);
        const int count=jsmn_parse(&parser,json,len,nullptr,0);
        if(count<=0 || count>1000000) return;
        tokens.resize(static_cast<size_t>(count));
        jsmn_init(&parser);
        if(jsmn_parse(&parser,json,len,tokens.data(),tokens.size())!=count) tokens.clear();
    }
    bool type(int i,jsmntype_t t) const {
        return i>=0 && static_cast<size_t>(i)<tokens.size() && tokens[i].type==t;
    }
    int field(int i,const char *name) const {
        if(!type(i,JSMN_OBJECT)) return -1;
        const int count=tokens[i].size;
        ++i;
        for(int k=0;k<count;++k) {
            if(!type(i,JSMN_STRING)) return -1;
            const auto &t=tokens[i];
            if(static_cast<size_t>(t.end-t.start)==std::strlen(name) &&
               std::strncmp(json+t.start,name,std::strlen(name))==0) return i+1;
            i=next(i+1);
            if(i<0) return -1;
        }
        return -1;
    }
    int next(int i) const {
        if(i<0 || static_cast<size_t>(i)>=tokens.size()) return -1;
        const auto end=tokens[i].end;
        do { ++i; } while(static_cast<size_t>(i)<tokens.size() && tokens[i].start<end);
        return i;
    }
    int count(int i) const {return type(i,JSMN_ARRAY)?tokens[i].size:0;}
    bool number(int i,double &value) const {
        if(!type(i,JSMN_PRIMITIVE)) return false;
        const auto &t=tokens[i];
        if(t.end-t.start>127 || t.end<=t.start) return false;
        const std::string str(json+t.start,static_cast<size_t>(t.end-t.start));
        char *end=nullptr;
        value=std::strtod(str.c_str(),&end);
        return end==str.c_str()+str.size() && end!=str.c_str() && std::isfinite(value);
    }
    bool index(int i,int &value) const {
        double n=0;
        if(!number(i,n)||n<0||n>std::numeric_limits<int>::max()||std::floor(n)!=n) return false;
        value=static_cast<int>(n); return true;
    }
    bool vec4(int i,std::array<float,4> &v) const {
        if(count(i)!=4) return false;
        for(int k=0;k<4;++k) {
            double n=0;
            if(!number(i+k+1,n)||std::abs(n)>1000000) return false;
            v[k]=static_cast<float>(n);
        }
        return true;
    }
};
struct EpicLightmap {
    obj::Lightmap map;
    int texcoord=0;
    std::array<float,4> atlas{};
};

struct ConvertedMaterial { obj::Material material; UVTransform uv; bool textured=false; };
struct Importer {
    const cgltf_data &data;
    obj::Mesh &mesh;
    std::vector<int> image_indices;
    std::vector<ConvertedMaterial> materials;
    std::unordered_set<std::string> warning_set;
    std::vector<EpicLightmap> lightmaps;
    std::map<std::pair<size_t,int>,size_t> lightmap_batches;
    void warn(const std::string &s) {
        if(warning_set.insert(s).second && mesh.warnings.size()<64) mesh.warnings.push_back(s);
    }
    int image(const cgltf_texture_view &view) {
        if(!view.texture) return -1;
        const cgltf_image *im=view.texture->image;
        if(!im || !im->buffer_view) {
            warn("A GLB texture is external or uses an unsupported compressed image; export embedded PNG/JPEG.");
            return -1;
        }
        size_t in=static_cast<size_t>(im-data.images);
        if(in>=image_indices.size()) return -1;
        if(image_indices[in]>=0) return image_indices[in];
        const auto *v=im->buffer_view;
        const auto *p=cgltf_buffer_view_data(v);
        if(!p||!v->size||v->size>max_file) {
            warn("A GLB image buffer is missing or invalid.");
            return -1;
        }
        const int idx=static_cast<int>(mesh.embedded_images.size());
        mesh.embedded_images.emplace_back(p,p+v->size);
        image_indices[in]=idx;
        return idx;
    }
    void read_lightmaps() {
        const auto *ext=find_extension(data.data_extensions,data.data_extensions_count);
        if(!ext) return;
        ExtensionJson j(ext);
        const int array=j.field(0,"lightmaps");
        const int count=j.count(array);
        if(count<=0) {warn("Unreal lightmap extension has no valid lightmaps.");return;}
        lightmaps.resize(static_cast<size_t>(count));
        int token=array+1;
        for(auto &lm:lightmaps) {
            const int t=j.field(token,"texture");
            const int tc=j.field(t,"texCoord");
            int texture=-1;
            const bool valid=j.index(j.field(t,"index"),texture) &&
                static_cast<size_t>(texture)<data.textures_count &&
                (tc<0 || j.index(tc,lm.texcoord)) &&
                j.vec4(j.field(token,"coordinateScaleBias"),lm.atlas) &&
                j.vec4(j.field(token,"lightmapScale"),lm.map.scale) &&
                j.vec4(j.field(token,"lightmapAdd"),lm.map.add) &&
                lm.atlas[0]>0 && lm.atlas[1]>0 &&
                lm.atlas[0]+lm.atlas[2]<=1.001f && lm.atlas[1]+lm.atlas[3]<=1.001f &&
                lm.atlas[2]>=0 && lm.atlas[3]>=0;
            // The original extension exports only HQ coefficient 0. Enhanced
            // exporters also preserve both coefficient 1 range vectors.
            const int dir_scale=j.field(token,"directionalityScale");
            const int dir_add=j.field(token,"directionalityAdd");
            lm.map.has_directionality=j.vec4(dir_scale,lm.map.directionality_scale) &&
                                      j.vec4(dir_add,lm.map.directionality_add);
            if(!lm.map.has_directionality && (dir_scale>=0 || dir_add>=0))
                warn("Invalid Unreal lightmap directionality metadata; using scalar lighting for affected surfaces.");
            lm.map.diagnostic_index=static_cast<int>(&lm-lightmaps.data());
            lm.map.diagnostic_texcoord=lm.texcoord;
            lm.map.diagnostic_atlas=lm.atlas;
            if(valid) {
                cgltf_texture_view view{};
                view.texture=&data.textures[texture];
                lm.map.image=image(view);
            }
            if(lm.map.image<0) warn("Invalid or unavailable Unreal lightmap; affected surfaces use normal lighting.");
            token=j.next(token);
        }
    }
    int node_lightmap(const cgltf_node &node) {
        const auto *ext=find_extension(node.extensions,node.extensions_count);
        if(!ext) return -1;
        ExtensionJson j(ext);
        int index=-1;
        if(!j.index(j.field(0,"lightmap"),index) ||
            static_cast<size_t>(index)>=lightmaps.size() || lightmaps[index].map.image<0) {
            warn("A GLB node references an unavailable Unreal lightmap.");
            return -1;
        }
        return index;
    }
    ConvertedMaterial convert(const cgltf_material *g,size_t i) {
        ConvertedMaterial result;
        auto &m=result.material;
        m.name="GLB#"+std::to_string(i);
        m.gltf_alpha_mode=1;
        m.metallic=1.0f; m.roughness=1.0f; m.has_roughness=true;
        if(!g) return result;
        if(g->name) m.name+=": "+std::string(g->name);
        m.double_sided=g->double_sided!=0;
        m.gltf_alpha_mode=g->alpha_mode==cgltf_alpha_mode_mask?2:g->alpha_mode==cgltf_alpha_mode_blend?3:1;
        m.alpha_cutoff=g->alpha_cutoff;
        m.illumination_model=g->unlit?0:2;
        const auto &p=g->pbr_metallic_roughness;
        if(g->has_pbr_metallic_roughness) {
            std::copy_n(p.base_color_factor,3,m.diffuse.begin());
            m.opacity=p.base_color_factor[3];
            m.metallic=p.metallic_factor; m.roughness=p.roughness_factor;
        }
        // Select the UV set/transform of the primary layer. The compact
        // renderer currently has one UV stream; mismatched secondary maps
        // are reported instead of being assigned visibly wrong coordinates.
        const cgltf_texture_view *primary=nullptr;
        for(const auto *v:{&p.base_color_texture,&g->emissive_texture,&g->normal_texture,&p.metallic_roughness_texture,&g->occlusion_texture}) {
            if(v->texture) {primary=v;break;}
        }
        if(primary) {result.uv=UVTransform(primary);result.textured=true;}
        const auto mapped=[&](const cgltf_texture_view &v) {
            if(!v.texture)return -1;
            if(!result.uv.same(UVTransform(&v))) {warn("A secondary GLB texture uses a different UV set or transform and was skipped.");return -1;}
            if(v.texture->sampler && (v.texture->sampler->wrap_s!=cgltf_wrap_mode_repeat || v.texture->sampler->wrap_t!=cgltf_wrap_mode_repeat))
                warn("GLB texture wrapping is approximated with repeating UVs in this test build.");
            return image(v);
        };
        m.base_image=mapped(p.base_color_texture);
        if(!g->unlit) {
            m.normal_image=mapped(g->normal_texture);
            m.normal_scale=g->normal_texture.scale;
            m.metallic_roughness_image=mapped(p.metallic_roughness_texture);
            m.emissive_image=mapped(g->emissive_texture);
            std::copy_n(g->emissive_factor,3,m.emissive.begin());
            if(g->has_emissive_strength)for(auto &v:m.emissive)v*=g->emissive_strength.emissive_strength;
            m.has_emissive=std::any_of(m.emissive.begin(),m.emissive.end(),[](float f){return f>0;});
            m.occlusion_image=mapped(g->occlusion_texture);
            m.occlusion_strength=std::clamp(g->occlusion_texture.scale,0.0f,1.0f);
        }
        if(g->has_transmission || g->has_volume) warn("GLB transmission/volume glass is approximated; no refraction.");
        if(m.gltf_alpha_mode==3)warn("GLB blend transparency uses the existing renderer's depth ordering; overlapping transparent geometry may be approximate.");
        return result;
    }
    std::vector<float> unpack(const cgltf_accessor *a, size_t components, size_t expected) {
        if(!a || a->count!=expected || cgltf_num_components(a->type)!=components || expected>max_vertices)
            throw std::runtime_error("GLB attribute dimensions are invalid.");
        std::vector<float> values(expected*components);
        if(cgltf_accessor_unpack_floats(a,values.data(),values.size())!=values.size())
            throw std::runtime_error("Could not decode GLB vertex attributes.");
        if(!std::all_of(values.begin(),values.end(),[](float f){return std::isfinite(f);}))
            throw std::runtime_error("GLB contains non-finite vertex attributes.");
        return values;
    }
    void primitive(const cgltf_primitive &p,const float *matrix,int lightmap,const char *node_name) {
        if(p.type!=cgltf_primitive_type_triangles && p.type!=cgltf_primitive_type_triangle_strip && p.type!=cgltf_primitive_type_triangle_fan) {
            warn("Skipped non-triangle GLB primitive."); return;
        }
        const auto *pos=cgltf_find_accessor(&p,cgltf_attribute_type_position,0);
        if(p.has_draco_mesh_compression && (!pos||!pos->buffer_view))
            throw std::runtime_error("Draco-compressed GLB requires an uncompressed export.");
        if(!pos||pos->count==0||pos->count>max_vertices)throw std::runtime_error("Missing or oversized GLB positions.");
        const auto n=pos->count;
        const auto positions=unpack(pos,3,n);
        const auto *normal=cgltf_find_accessor(&p,cgltf_attribute_type_normal,0);
        const auto normals=normal?unpack(normal,3,n):std::vector<float>{};
        const size_t mi=p.material?cgltf_material_index(&data,p.material):data.materials_count;
        const auto &mat=materials[mi];
        const auto *uv=cgltf_find_accessor(&p,cgltf_attribute_type_texcoord,mat.uv.index);
        const auto uvs=uv?unpack(uv,2,n):std::vector<float>{};
        if(mat.textured&&!uv)warn("A textured GLB primitive has no requested UV attribute.");
        std::vector<float> lm_uvs;
        if(lightmap>=0) {
            const auto *lm_uv=cgltf_find_accessor(&p,cgltf_attribute_type_texcoord,lightmaps[lightmap].texcoord);
            if(lm_uv) lm_uvs=unpack(lm_uv,2,n);
            else {
                warn("Unreal lightmap UV attribute is missing; using normal lighting for this primitive.");
                lightmap=-1;
            }
        }
        // Unlit materials (such as photographic sky panoramas) are not lightmapped.
        if(mat.material.illumination_model==0) lightmap=-1;

        if(p.targets_count)warn("Morph targets are ignored (static base mesh).");
        if(cgltf_find_accessor(&p,cgltf_attribute_type_color,0))warn("Vertex colors are not separately applied in this first GLB build.");
        const V3 c0{{matrix[0],matrix[1],matrix[2]}},c1{{matrix[4],matrix[5],matrix[6]}},c2{{matrix[8],matrix[9],matrix[10]}};
        const V3 cof0=cross(c1,c2),cof1=cross(c2,c0),cof2=cross(c0,c1);
        const float det=dot(c0,cof0);
        const bool validNormal=std::isfinite(det)&&std::abs(det)>1e-20f&&!normals.empty();
        const auto vertex=[&](size_t k) {
            obj::Vertex v;
            const float x=positions[3*k],y=positions[3*k+1],z=positions[3*k+2];
            for(int j=0;j<3;++j) v.position[j]=matrix[j]*x+matrix[j+4]*y+matrix[j+8]*z+matrix[j+12];
            if(!finite(v.position))throw std::runtime_error("Invalid GLB node transform.");
            if(validNormal) {
                V3 a{};
                for(int j=0;j<3;++j) a[j]=(cof0[j]*normals[3*k]+cof1[j]*normals[3*k+1]+cof2[j]*normals[3*k+2])/det;
                v.normal=normalized(a);
            }
            if(!uvs.empty())v.uv=mat.uv.apply(uvs[2*k],uvs[2*k+1]);
            if(lightmap>=0) {
                const auto &a=lightmaps[lightmap].atlas;
                v.lightmap_uv={{lm_uvs[2*k]*a[0]+a[2],(lm_uvs[2*k+1]*a[1]+a[3])*0.5f}};
                if(!std::isfinite(v.lightmap_uv[0])||!std::isfinite(v.lightmap_uv[1]))
                    throw std::runtime_error("Invalid Unreal lightmap UV transform.");
            }
            if(!std::isfinite(v.uv[0])||!std::isfinite(v.uv[1]))throw std::runtime_error("Invalid GLB UV transform.");
            return v;
        };
        size_t batch=mi;
        if(lightmap>=0) {
            const auto key=std::make_pair(mi,lightmap);
            const auto inserted=lightmap_batches.emplace(key,mesh.submeshes.size());
            batch=inserted.first->second;
            if(inserted.second) {
                obj::Submesh sub;
                sub.material_name=mat.material.name;
                sub.lightmap=lightmaps[lightmap].map;
                sub.lightmap.diagnostic_node=node_name?node_name:"(unnamed)";
                mesh.submeshes.push_back(std::move(sub));
            }
        }
        auto &submesh=mesh.submeshes[batch];
        const size_t count=p.indices?p.indices->count:n;
        if(count>max_vertices || (p.indices && (p.indices->is_sparse||!p.indices->buffer_view)))
            throw std::runtime_error("Unsupported or oversized GLB index buffer.");
        if(p.type==cgltf_primitive_type_triangles && count%3)
            throw std::runtime_error("GLB triangle index count is not divisible by three.");
        auto index=[&](size_t k) {
            const size_t i=p.indices?cgltf_accessor_read_index(p.indices,k):k;
            if(i>=n)throw std::runtime_error("GLB index is outside vertex array.");
            return i;
        };
        auto triangle=[&](size_t a,size_t b,size_t c) {
            if(mesh.vertices.size()>max_vertices-3)throw std::runtime_error("GLB expanded geometry exceeds the test-build limit.");
            a=index(a);b=index(b);c=index(c);
            if(a==b||b==c||a==c)return;
            if(det<0)std::swap(b,c);
            obj::Vertex v[3]={vertex(a),vertex(b),vertex(c)};
            const auto fallback=normalized(cross(sub(v[1].position,v[0].position),sub(v[2].position,v[0].position)));
            for(auto &e:v) {
                if(dot(e.normal,e.normal)<1e-8f)e.normal=fallback;
                mesh.vertices.push_back(e);submesh.vertices.push_back(e);
            }
        };
        if(p.type==cgltf_primitive_type_triangles)for(size_t k=0;k+2<count;k+=3)triangle(k,k+1,k+2);
        else if(p.type==cgltf_primitive_type_triangle_strip)for(size_t k=2;k<count;++k) {if(k%2)triangle(k-1,k-2,k);else triangle(k-2,k-1,k);}
        else for(size_t k=2;k<count;++k)triangle(0,k-1,k);
    }
    void run() {
        image_indices.assign(data.images_count,-1);
        read_lightmaps();
        materials.reserve(data.materials_count+1);
        for(size_t i=0;i<data.materials_count;++i)materials.push_back(convert(&data.materials[i],i));
        materials.push_back(convert(nullptr,data.materials_count));
        mesh.submeshes.resize(materials.size());
        for(size_t i=0;i<materials.size();++i) {
            mesh.materials.push_back(materials[i].material);
            mesh.submeshes[i].material_name=materials[i].material.name;
        }
        const auto *scene=data.scene?data.scene:(data.scenes_count?data.scenes:nullptr);
        std::vector<const cgltf_node*> stack;
        if(scene)for(size_t i=scene->nodes_count;i>0;--i)stack.push_back(scene->nodes[i-1]);
        else for(size_t i=0;i<data.nodes_count;++i)if(!data.nodes[i].parent)stack.push_back(&data.nodes[i]);
        std::unordered_set<const cgltf_node*> seen;
        while(!stack.empty()) {
            const auto *node=stack.back();stack.pop_back();
            if(!seen.insert(node).second)continue;
            for(size_t i=node->children_count;i>0;--i)stack.push_back(node->children[i-1]);
            if(!node->mesh)continue;
            if(node->skin)warn("Skinning is ignored (static bind-pose geometry).");
            if(node->has_mesh_gpu_instancing)throw std::runtime_error("GLB GPU instancing requires a flattened export.");
            float matrix[16];cgltf_node_transform_world(node,matrix);
            const int lm=node_lightmap(*node);
            for(size_t i=0;i<node->mesh->primitives_count;++i)primitive(node->mesh->primitives[i],matrix,lm,node->name);
        }
        if(data.animations_count)warn("GLB animations are ignored; static geometry only.");
        mesh.submeshes.erase(std::remove_if(mesh.submeshes.begin(),mesh.submeshes.end(),[](const auto &s){return s.vertices.empty();}),mesh.submeshes.end());
        if(mesh.vertices.empty())throw std::runtime_error("GLB contains no renderable triangle geometry.");
        std::unordered_set<std::string> blended;
        for(const auto &m:mesh.materials)if(m.gltf_alpha_mode==3)blended.insert(m.name);
        std::stable_partition(mesh.submeshes.begin(),mesh.submeshes.end(),[&](const auto &s){return !blended.count(s.material_name);});
        // Same shared center and normalized longest extent as OBJ.
        V3 lo=mesh.vertices.front().position,hi=lo;
        for(const auto &v:mesh.vertices)for(int k=0;k<3;++k){lo[k]=std::min(lo[k],v.position[k]);hi[k]=std::max(hi[k],v.position[k]);}
        V3 center{};float extent=0;
        for(int k=0;k<3;++k){center[k]=lo[k]*0.5f+hi[k]*0.5f;extent=std::max(extent,hi[k]-lo[k]);}
        if(!std::isfinite(extent))throw std::runtime_error("Invalid GLB model bounds.");
        const float factor=extent>1e-6f?2.0f/extent:1.0f;
        auto normalize=[&](obj::Vertex &v){for(int k=0;k<3;++k)v.position[k]=(v.position[k]-center[k])*factor;};
        for(auto &v:mesh.vertices)normalize(v);
        for(auto &sub:mesh.submeshes)for(auto &v:sub.vertices)normalize(v);
    }
};
} // namespace

bool load(const std::string &path,obj::Mesh &mesh,std::string &error) {
    mesh={};error.clear();
    try {
        std::ifstream in(std::filesystem::u8path(path),std::ios::binary|std::ios::ate);
        if(!in)throw std::runtime_error("Cannot open GLB file.");
        const auto end=in.tellg();
        if(end<=0||end>static_cast<std::streamoff>(max_file))throw std::runtime_error("GLB is empty or over 512 MiB.");
        std::vector<unsigned char> bytes(static_cast<size_t>(end));
        in.seekg(0);if(!in.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(bytes.size())))throw std::runtime_error("Cannot read GLB.");
        cgltf_options opt{};opt.type=cgltf_file_type_glb;
        cgltf_data *raw=nullptr;
        const auto result=cgltf_parse(&opt,bytes.data(),bytes.size(),&raw);
        std::unique_ptr<cgltf_data,decltype(&cgltf_free)> data(raw,&cgltf_free);
        if(result!=cgltf_result_success||!data||data->file_type!=cgltf_file_type_glb)
            throw std::runtime_error("Invalid GLB 2.0 file (code "+status(result)+").");
        for(size_t i=0;i<data->extensions_required_count;++i) {
            const std::string e=data->extensions_required[i];
            if(e!="KHR_materials_unlit"&&e!="KHR_texture_transform"&&e!="KHR_mesh_quantization"&&e!="KHR_materials_emissive_strength"&&e!=epic_lightmap_extension)
                throw std::runtime_error("Unsupported required GLB extension: "+e+". Export without compression or unsupported features.");
        }
        for(size_t i=0;i<data->buffers_count;++i)
            if(data->buffers[i].uri)throw std::runtime_error("GLB has an external buffer; export self-contained GLB.");
        const auto br=cgltf_load_buffers(&opt,data.get(),nullptr);
        if(br!=cgltf_result_success)throw std::runtime_error("GLB binary buffer unavailable (code "+status(br)+").");
        for(size_t i=0;i<data->buffers_count;++i)if(!data->buffers[i].data)throw std::runtime_error("Missing embedded buffer.");
        for(size_t i=0;i<data->buffer_views_count;++i)if(data->buffer_views[i].has_meshopt_compression)throw std::runtime_error("Compressed Meshopt GLB is not supported; export uncompressed.");
        for(size_t i=0;i<data->accessors_count;++i)if(!data->accessors[i].count||data->accessors[i].count>max_vertices)throw std::runtime_error("Invalid or oversized GLB accessor.");
        const auto vr=cgltf_validate(data.get());
        if(vr!=cgltf_result_success)throw std::runtime_error("GLB validation failed (code "+status(vr)+").");
        Importer importer{*data,mesh,{},{},{},{},{}};importer.run();
        return true;
    } catch(const std::exception &e) {mesh={};error=e.what();return false;}
}
} // namespace glb
