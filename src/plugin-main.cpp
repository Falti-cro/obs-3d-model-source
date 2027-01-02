#include <obs-module.h>
#include <obs.h>
#include <graphics/graphics.h>
#include <graphics/matrix4.h>
#include <util/bmem.h>

#include <QApplication>
#include <QWidget>
#include <QPushButton>
#include <QComboBox>
#include <QScrollArea>
#include <QKeyEvent>
#include <QSlider>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QPainter>
#include <QTimer>
#include <QPointer>
#include <QMessageBox>
#include <QFileInfo>
#include <QFileDialog>
#include <QDateTime>
#include <QCursor>
#include <QImageReader>
#include <QBuffer>
#include <QImage>
#include <QMouseEvent>
#include <QToolTip>
#include <QWheelEvent>

#include <QCoreApplication>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <utility>
#include <mutex>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <map>
#include <limits>
#include <memory>

#include "obj-loader.hpp"
#include "glb-loader.hpp"
#include "lightmap-diagnostics.hpp"
#include "view-pose.hpp"
#include "depth-range.hpp"
#include "scene-planes.hpp"
#include "walk-input.hpp"
#include "walk-focus.hpp"
#include "properties-accordion.hpp"

namespace {
void show_message_async(const QString &title, const QString &message, QMessageBox::Icon icon)
{
    // OBS may call source_update while its properties dialog is processing
    // settings. Never enter a nested modal event loop from that callback.
    // Queue the dialog until OBS has returned from the update operation.
    auto *app = qobject_cast<QApplication *>(QCoreApplication::instance());
    if (!app)
        return;

    QTimer::singleShot(0, app, [app, title, message, icon]() {
        QMessageBox box(icon, title, message, QMessageBox::Ok, QApplication::activeWindow());
        box.setTextFormat(Qt::PlainText);
        box.exec();
    });
}

}

OBS_DECLARE_MODULE()

namespace {
struct ModelQuaternion {
    double w = 1.0, x = 0.0, y = 0.0, z = 0.0;
};

static ModelQuaternion normalize_quaternion(const ModelQuaternion &q)
{
    const double n = std::sqrt(q.w*q.w + q.x*q.x + q.y*q.y + q.z*q.z);
    return n > 1e-12 ? ModelQuaternion{q.w/n, q.x/n, q.y/n, q.z/n}
                     : ModelQuaternion{};
}

static ModelQuaternion multiply_quaternion(const ModelQuaternion &a, const ModelQuaternion &b)
{
    return normalize_quaternion({
        a.w*b.w - a.x*b.x - a.y*b.y - a.z*b.z,
        a.w*b.x + a.x*b.w + a.y*b.z - a.z*b.y,
        a.w*b.y - a.x*b.z + a.y*b.w + a.z*b.x,
        a.w*b.z + a.x*b.y - a.y*b.x + a.z*b.w
    });
}

static ModelQuaternion quaternion_from_euler_degrees(const float rotation[3])
{
    constexpr double toRadians = 0.01745329251994329577;
    const double hx = rotation[0] * toRadians * 0.5;
    const double hy = rotation[1] * toRadians * 0.5;
    const double hz = rotation[2] * toRadians * 0.5;
    const ModelQuaternion qx{std::cos(hx), std::sin(hx), 0.0, 0.0};
    const ModelQuaternion qy{std::cos(hy), 0.0, std::sin(hy), 0.0};
    const ModelQuaternion qz{std::cos(hz), 0.0, 0.0, std::sin(hz)};
    return multiply_quaternion(qz, multiply_quaternion(qy, qx));
}


template<typename T>
static void rotate_vector_by_quaternion(T &x, T &y, T &z, const ModelQuaternion &input)
{
    const ModelQuaternion q = normalize_quaternion(input);
    const T tx = static_cast<T>(2.0 * (q.y*z - q.z*y));
    const T ty = static_cast<T>(2.0 * (q.z*x - q.x*z));
    const T tz = static_cast<T>(2.0 * (q.x*y - q.y*x));
    const T cx = static_cast<T>(q.y*tz - q.z*ty);
    const T cy = static_cast<T>(q.z*tx - q.x*tz);
    const T cz = static_cast<T>(q.x*ty - q.y*tx);
    x += static_cast<T>(q.w)*tx + cx;
    y += static_cast<T>(q.w)*ty + cy;
    z += static_cast<T>(q.w)*tz + cz;
}

static ModelQuaternion quaternion_from_settings(obs_data_t *settings, const float legacyRotation[3])
{
    const char *keys[] = {"orientation_w", "orientation_x", "orientation_y", "orientation_z"};
    bool stored = true;
    for (const char *key : keys)
        stored = stored && obs_data_has_user_value(settings, key);
    if (!stored)
        return quaternion_from_euler_degrees(legacyRotation);
    return normalize_quaternion({
        obs_data_get_double(settings, keys[0]),
        obs_data_get_double(settings, keys[1]),
        obs_data_get_double(settings, keys[2]),
        obs_data_get_double(settings, keys[3])
    });
}

static void write_quaternion_settings(obs_data_t *settings, const ModelQuaternion &input)
{
    const ModelQuaternion q = normalize_quaternion(input);
    obs_data_set_double(settings, "orientation_w", q.w);
    obs_data_set_double(settings, "orientation_x", q.x);
    obs_data_set_double(settings, "orientation_y", q.y);
    obs_data_set_double(settings, "orientation_z", q.z);
}

static constexpr double kLightPi = 3.14159265358979323846;

static void light_angles_from_xyz(double x, double y, double z,
                                  double &azimuth, double &elevation)
{
    // The UI describes the direction FROM WHICH light arrives (toward the
    // light source). The renderer's legacy XYZ vector describes ray travel,
    // so convert from its opposite when deriving the user-facing angles.
    x = -x;
    y = -y;
    z = -z;
    const double length = std::sqrt(x*x + y*y + z*z);
    if (length < 1.0e-8) {
        azimuth = 0.0;
        elevation = 0.0;
        return;
    }
    azimuth = std::atan2(x, z) * 180.0 / kLightPi;
    elevation = std::asin(std::clamp(y / length, -1.0, 1.0)) * 180.0 / kLightPi;
}

static void ensure_light_angles(obs_data_t *settings)
{
    // Version 2 changes the UI convention from ray-travel direction to the
    // intuitive direction toward the light source. Migrate saved v1 angles
    // once, preserving the exact existing lighting vector.
    const int angleVersion = static_cast<int>(
        obs_data_get_int(settings, "light_direction_angles_version"));
    if (angleVersion >= 2)
        return;

    double azimuth = 0.0, elevation = 0.0;
    if (obs_data_has_user_value(settings, "light_azimuth") &&
        obs_data_has_user_value(settings, "light_elevation")) {
        azimuth = std::remainder(obs_data_get_double(settings, "light_azimuth") + 180.0, 360.0);
        elevation = -obs_data_get_double(settings, "light_elevation");
    } else {
        light_angles_from_xyz(obs_data_get_double(settings, "light_x"),
                              obs_data_get_double(settings, "light_y"),
                              obs_data_get_double(settings, "light_z"),
                              azimuth, elevation);
    }
    obs_data_set_double(settings, "light_azimuth", azimuth);
    obs_data_set_double(settings, "light_elevation", elevation);
    obs_data_set_int(settings, "light_direction_angles_version", 2);
}

static void set_light_angles_from_xyz(obs_data_t *settings,
                                      double x, double y, double z)
{
    double azimuth = 0.0, elevation = 0.0;
    light_angles_from_xyz(x, y, z, azimuth, elevation);
    obs_data_set_double(settings, "light_azimuth", azimuth);
    obs_data_set_double(settings, "light_elevation", elevation);
    obs_data_set_int(settings, "light_direction_angles_version", 2);
}

static void light_direction_from_settings(obs_data_t *settings, float direction[3])
{
    ensure_light_angles(settings);
    const double azimuth = obs_data_get_double(settings, "light_azimuth") * kLightPi / 180.0;
    const double elevation = std::clamp(obs_data_get_double(settings, "light_elevation"),
                                        -90.0, 90.0) * kLightPi / 180.0;
    const double horizontal = std::cos(elevation);
    // Convert intuitive source direction back to the renderer's established
    // light-ray direction. The shader continues to use its original convention.
    direction[0] = static_cast<float>(-std::sin(azimuth) * horizontal);
    direction[1] = static_cast<float>(-std::sin(elevation));
    direction[2] = static_cast<float>(-std::cos(azimuth) * horizontal);
}

struct ModelSource {
    obs_source_t *source = nullptr;
    std::string source_name;
    std::string path;
    std::string environment_path;
    obj::Mesh mesh;
    std::string error;
    gs_effect_t *effect = nullptr;
    gs_eparam_t *param_target_tex = nullptr;
    gs_eparam_t *param_edge_softening = nullptr;
    gs_eparam_t *param_width = nullptr;
    gs_eparam_t *param_height = nullptr;
    gs_eparam_t *param_scale_x = nullptr;
    gs_eparam_t *param_scale_y = nullptr;
    gs_eparam_t *param_scale_z = nullptr;
    gs_eparam_t *param_position_x = nullptr;
    gs_eparam_t *param_position_y = nullptr;
    gs_eparam_t *param_position_z = nullptr;
    gs_eparam_t *param_model_orientation = nullptr;
    gs_eparam_t *param_walk_mode = nullptr;
    gs_eparam_t *param_walk_x = nullptr;
    gs_eparam_t *param_walk_y = nullptr;
    gs_eparam_t *param_walk_z = nullptr;
    gs_eparam_t *param_walk_yaw = nullptr;
    gs_eparam_t *param_walk_pitch = nullptr;
    gs_eparam_t *param_walk_fov = nullptr;
    gs_eparam_t *param_camera_orbit_x = nullptr;
    gs_eparam_t *param_camera_orbit_y = nullptr;
    gs_eparam_t *param_camera_zoom = nullptr;
    gs_eparam_t *param_camera_height = nullptr;
    gs_eparam_t *param_camera_tilt = nullptr;
    gs_eparam_t *param_camera_fov = nullptr;
    gs_eparam_t *param_camera_pan_x = nullptr;
    gs_eparam_t *param_camera_pan_y = nullptr;
    gs_eparam_t *param_light_x = nullptr;
    gs_eparam_t *param_light_y = nullptr;
    gs_eparam_t *param_light_z = nullptr;
    gs_eparam_t *param_light_intensity = nullptr;
    gs_eparam_t *param_ambient_intensity = nullptr;
    gs_eparam_t *param_specular_intensity = nullptr;
    gs_eparam_t *param_environment_tex = nullptr;
    gs_eparam_t *param_environment_intensity = nullptr;
    gs_eparam_t *param_studio_reflection_intensity = nullptr;
    gs_eparam_t *param_use_environment = nullptr;
    gs_eparam_t *param_reflection_probe_tex = nullptr;
    gs_eparam_t *param_use_reflection_probe = nullptr;
    gs_eparam_t *param_probe_capture = nullptr;
    gs_eparam_t *param_probe_filter_roughness = nullptr;
    gs_eparam_t *param_diffuse_tex = nullptr;
    gs_eparam_t *param_normal_tex = nullptr;
    gs_eparam_t *param_use_normal_map = nullptr;
    gs_eparam_t *param_ambient_color = nullptr;
    gs_eparam_t *param_specular_color = nullptr;
    gs_eparam_t *param_emissive_color = nullptr;
    gs_eparam_t *param_emissive_tex = nullptr;
    gs_eparam_t *param_occlusion_tex = nullptr;
    gs_eparam_t *param_use_occlusion = nullptr;
    gs_eparam_t *param_occlusion_strength = nullptr;
    gs_eparam_t *param_lightmap_tex = nullptr;
    gs_eparam_t *param_use_lightmap = nullptr;
    gs_eparam_t *param_lightmap_scale = nullptr;
    gs_eparam_t *param_lightmap_add = nullptr;
    gs_eparam_t *param_use_lightmap_directionality = nullptr;
    gs_eparam_t *param_lightmap_directionality_scale = nullptr;
    gs_eparam_t *param_lightmap_directionality_add = nullptr;
    gs_eparam_t *param_lightmap_intensity = nullptr;
    gs_eparam_t *param_use_emissive_map = nullptr;
    gs_eparam_t *param_gltf_alpha_mode = nullptr;
    gs_eparam_t *param_alpha_cutoff = nullptr;
    gs_eparam_t *param_shininess = nullptr;
    gs_eparam_t *param_optical_density = nullptr;
    gs_eparam_t *param_illumination_model = nullptr;
    gs_eparam_t *param_force_lighting = nullptr;
    gs_eparam_t *param_has_ambient = nullptr;
    gs_eparam_t *param_has_specular = nullptr;
    gs_eparam_t *param_has_emissive = nullptr;
    gs_eparam_t *param_has_shininess = nullptr;
    gs_eparam_t *param_has_optical_density = nullptr;
    gs_eparam_t *param_has_roughness = nullptr;
    gs_eparam_t *param_diffuse_color = nullptr;
    gs_eparam_t *param_opacity = nullptr;
    gs_eparam_t *param_use_texture = nullptr;
    gs_eparam_t *param_metallic = nullptr;
    gs_eparam_t *param_roughness = nullptr;
    gs_eparam_t *param_metallic_tex = nullptr;
    gs_eparam_t *param_roughness_tex = nullptr;
    gs_eparam_t *param_use_metallic_map = nullptr;
    gs_eparam_t *param_use_roughness_map = nullptr;
    gs_eparam_t *param_scene_tex = nullptr;
    gs_eparam_t *param_cached_model_depth_tex = nullptr;
    gs_eparam_t *param_use_cached_model_depth = nullptr;
    gs_eparam_t *param_scene_plane_width = nullptr;
    gs_eparam_t *param_scene_plane_height = nullptr;
    gs_eparam_t *param_scene_plane_x = nullptr;
    gs_eparam_t *param_scene_plane_y = nullptr;
    gs_eparam_t *param_scene_plane_z = nullptr;
    gs_eparam_t *param_scene_plane_yaw = nullptr;
    gs_eparam_t *param_scene_plane_pitch = nullptr;
    gs_eparam_t *param_scene_plane_roll = nullptr;
    gs_eparam_t *param_scene_plane_debug_mode = nullptr;
    struct RenderMaterial {
        obj::Material material;
        gs_vertbuffer_t *vertex_buffer = nullptr;
        gs_texture_t *texture = nullptr;
        gs_texture_t *normal_texture = nullptr;
        gs_texture_t *metallic_texture = nullptr;
        gs_texture_t *roughness_texture = nullptr;
        gs_texture_t *emissive_texture = nullptr;
        gs_texture_t *occlusion_texture = nullptr;
        gs_texture_t *lightmap_texture = nullptr;
        obj::Lightmap lightmap;
        uint32_t vertex_count = 0;
    };
    std::vector<RenderMaterial> render_materials;
    // GLB draw batches can share materials and atlases; own each uploaded GPU image once.
    std::vector<gs_texture_t *> glb_owned_textures;
    struct GuideEdge { std::array<float, 3> a{}, b{}; };
    std::vector<GuideEdge> guide_edges[3];
    bool guide_axis_enabled[3] = {false, false, false};
    std::array<float, 3> model_bounds_min{{0.0f, 0.0f, 0.0f}};
    std::array<float, 3> model_bounds_max{{0.0f, 0.0f, 0.0f}};
    bool model_bounds_valid = false;
    gs_texture_t *fallback_texture = nullptr;
    gs_texture_t *environment_texture = nullptr;
    gs_texrender_t *reflection_probe_target = nullptr;
    gs_texrender_t *reflection_probe_filtered = nullptr;
    bool reflection_probe_valid = false;
    bool reflection_probe_attempted = false;
    std::array<float,14> reflection_probe_state{};
    std::chrono::steady_clock::time_point reflection_probe_time{};
    float environment_intensity = 1.0f;
    float studio_reflection_intensity = 1.0f;
    gs_texrender_t *target = nullptr;
    gs_texrender_t *model_color_cache = nullptr;
    gs_texrender_t *model_depth_cache = nullptr;
    bool model_cache_valid = false;
    bool model_cache_failed = false;
    uint32_t model_cache_width = 0, model_cache_height = 0;
    float model_cache_depth_range = 0.0f;
    std::atomic<uint64_t> model_cache_revision{1};
    uint64_t model_cache_built_revision = 0;
    uint64_t reflection_probe_generation = 0, model_cache_probe_generation = 0;
    uint64_t model_cache_reuses = 0;
    // Graphics-thread motion gate: model/probe rebuilds are deferred while input is active.
    uint64_t motion_observed_revision = 0;
    bool motion_render_active = false;
    uint64_t motion_render_frames = 0;
    std::chrono::steady_clock::time_point motion_last_change{}, motion_begin{};
    // Graphics-thread-owned targets, allocated once per distinct live scene.
    std::unordered_map<std::string, gs_texrender_t *> scene_targets;
    gs_vertbuffer_t *scene_plane_vertices = nullptr;
    std::mutex scene_mutex;
    std::vector<scene_planes::Plane> scene_planes;
    std::mutex scene_capture_mutex;
    std::unordered_map<std::string, obs_source_t *> scene_capture_refs;
    std::unordered_map<std::string, std::string> scene_capture_statuses;
    gs_stagesurf_t *readback = nullptr;
    std::shared_ptr<std::atomic<bool>> properties_open =
        std::make_shared<std::atomic<bool>>(false);
    std::atomic<bool> snapshot_valid{false};
    std::atomic<int> rendering_mode{0}; // 0 = continuous, 1 = static snapshot
    std::chrono::steady_clock::time_point last_snapshot_time{};
    uint32_t width = 1920;
    uint32_t height = 1080;
    uint32_t vertex_count = 0;
    float position[3] = {0.0f, 0.0f, 0.0f};
    float rotation[3] = {0.0f, 0.0f, 0.0f};
    ModelQuaternion orientation{};
    ModelQuaternion settings_orientation{};
    float settings_rotation[3] = {0.0f, 0.0f, 0.0f};
    float scale[3] = {1.0f, 1.0f, 1.0f};
    std::atomic<bool> autorotate_enabled[3] = {false, false, false};
    float autorotate_speed[3] = {1.0f, 1.0f, 1.0f};
    std::chrono::steady_clock::time_point last_render_time{};
    bool has_last_render_time = false;
    struct HotkeyContext { ModelSource *source; int axis; };
    HotkeyContext hotkey_contexts[3]{};
    obs_hotkey_id autorotate_hotkeys[3] = {OBS_INVALID_HOTKEY_ID, OBS_INVALID_HOTKEY_ID, OBS_INVALID_HOTKEY_ID};
    struct ViewHotkeyContext { ModelSource *source; int slot; };
    ViewHotkeyContext view_hotkey_contexts[3]{};
    obs_hotkey_id view_hotkeys[3] = {OBS_INVALID_HOTKEY_ID, OBS_INVALID_HOTKEY_ID, OBS_INVALID_HOTKEY_ID};
    view_pose::Pose view_transition_start{};
    view_pose::Pose view_transition_target{};
    std::chrono::steady_clock::time_point view_transition_time{};
    double view_transition_seconds = 1.0;
    bool view_transition_active = false;
    std::atomic<int> pending_view_slot{-1};
    int navigation_mode = 0;
    walk_camera::Pose walk;
    std::atomic<bool> skip_walk_fov_dolly{false};
    // Video updates only publish a revision. The editor consumes it on the
    // GUI thread and updates existing widgets without rebuilding Properties.
    std::shared_ptr<std::atomic<uint64_t>> camera_ui_revision=std::make_shared<std::atomic<uint64_t>>(0);
    std::vector<walk_focus::Bounds> walk_focus_bounds;
    bool walk_focus_valid=false;
    float camera_orbit_x = 0.0f;
    float camera_orbit_y = 0.0f;
    float camera_zoom = 1.0f;
    float camera_height = 0.0f;
    float camera_tilt = 0.0f;
    float camera_fov = 30.0f;
    float camera_pan_x = 0.0f;
    float camera_pan_y = 0.0f;
    std::atomic<float> edge_softening_pixels{0.0f};
    bool preview_show_floor = false;
    float light_direction[3] = {-0.63f, -0.36f, 0.78f};
    float light_intensity = 4.0f;
    float ambient_intensity = 0.9f;
    float specular_intensity = 2.0f;
    std::atomic<bool> force_lighting{true};
    std::atomic<bool> use_unreal_lightmaps{true};
    std::atomic<float> unreal_lightmap_intensity{1.0f};
    bool render_attempt_logged = false;
    bool render_success_logged = false;
    bool render_blocked_logged = false;
    bool texrender_failure_logged = false;
    bool effect_no_pass_logged = false;
    bool target_readback_logged = false;
    bool coordinate_diagnostics_logged = false;
    bool lighting_diagnostics_logged = false;
    bool lm_diag_seen=false, lm_diag_pending=false;
    std::array<float,8> lm_diag_state{};
    std::chrono::steady_clock::time_point lm_diag_changed{};
    bool shader_materials_logged = false;
    bool texture_missing_logged = false;
    bool caller_state_logged = false;
    gs_rect last_caller_viewport{};
    matrix4 last_caller_matrix{};
    obs_data_t *undo_snapshot = nullptr;
};

// Properties-only software 3D viewport. The gizmo is built from live 3D
// triangles (axes, sphere, cylinder shafts and cone arrowheads) every paint;
// it is not a bitmap and never enters source_render().
void begin_slider_edit(const std::string &source_name);
void finish_slider_edit(const std::string &source_name);
double automatic_walk_focus(ModelSource *data,const walk_camera::Pose&camera);

walk_camera::Pose read_walk_settings(obs_data_t *settings) {
    walk_camera::Pose p;
    p.position[0]=obs_data_get_double(settings,"walk_x");
    p.position[1]=obs_data_get_double(settings,"walk_y");
    p.position[2]=(obs_data_has_user_value(settings,"walk_z")||obs_data_has_default_value(settings,"walk_z"))?obs_data_get_double(settings,"walk_z"):-3.0;
    p.yaw=obs_data_get_double(settings,"walk_yaw");
    p.pitch=obs_data_get_double(settings,"walk_pitch");
    p.fov=obs_data_get_double(settings,"walk_fov");
    p.zoom=obs_data_get_double(settings,"walk_zoom");
    p.focus=obs_data_get_double(settings,"walk_dolly_focus");
    if(p.fov<=0.0)p.fov=60.0;
    return walk_camera::sanitized(p);
}
void write_walk_settings(obs_data_t *settings,const walk_camera::Pose &p) {
    obs_data_set_double(settings,"walk_x",p.position[0]);
    obs_data_set_double(settings,"walk_y",p.position[1]);
    obs_data_set_double(settings,"walk_z",p.position[2]);
    obs_data_set_double(settings,"walk_yaw",p.yaw);
    obs_data_set_double(settings,"walk_pitch",p.pitch);
    obs_data_set_double(settings,"walk_fov",p.fov);
    obs_data_set_double(settings,"walk_zoom",p.zoom);
    obs_data_set_double(settings,"walk_dolly_focus",p.focus);
}

class LightDirectionOverlay final : public QWidget {
    struct V3 {
        double x, y, z;
        V3 operator+(const V3 &b) const { return {x+b.x,y+b.y,z+b.z}; }
        V3 operator-(const V3 &b) const { return {x-b.x,y-b.y,z-b.z}; }
        V3 operator*(double k) const { return {x*k,y*k,z*k}; }
    };
    struct Triangle { V3 a,b,c; QColor color; double depth; };

    static double dot(const V3 &a,const V3 &b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
    static V3 cross(const V3 &a,const V3 &b) {
        return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
    }
    static V3 norm(const V3 &v) {
        const double n=std::sqrt(dot(v,v));
        return n>1e-8 ? v*(1.0/n) : V3{0,0,1};
    }

public:
    LightDirectionOverlay(ModelSource *source,QWidget *preview,QWidget *dialog)
        : QWidget(dialog),source_(source),preview_(preview)
    {
        // OBSQTDisplay is a native child surface. A normal QWidget child of
        // OBSBasicProperties can be composited underneath that surface, so
        // use a frameless Qt tool window owned by the properties dialog.
        setWindowFlags(Qt::Tool | Qt::FramelessWindowHint |
                       Qt::WindowDoesNotAcceptFocus);
        setObjectName(QStringLiteral("3dModelLightDirectionOverlay"));
        setMouseTracking(true);
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setStyleSheet(QStringLiteral("background: transparent;"));
        setCursor(Qt::ArrowCursor);
        toggle_=new QPushButton(this);
        toggle_->setFocusPolicy(Qt::NoFocus);
        toggle_->setCursor(Qt::PointingHandCursor);
        toggle_->setStyleSheet(QStringLiteral(
            "QPushButton { background: #24354a; color: white; border: 1px solid #71839a; border-radius: 4px; padding: 3px; }"
            "QPushButton:hover { background: #395a82; }"));
        connect(toggle_,&QPushButton::clicked,this,[this]() { setExpanded(!expanded_); });
        setExpanded(false);
        auto *timer=new QTimer(this);
        connect(timer,&QTimer::timeout,this,[this]() {
            positionOverlay();
            if(expanded_) update();
        });
        timer->start(33);
    }

private:
    // The logical pixel dimensions and projection match 70% of the former
    // 291-pixel tool. Both visual geometry and ring picking use this factor.
    static constexpr double instrumentScale_=0.70;
    static constexpr int expandedSize_=204;

    void positionOverlay() {
        if(preview_ && preview_->isVisible()) {
            const QPoint topRight=preview_->mapToGlobal(
                QPoint(preview_->width()-width()-8,8));
            if(pos()!=topRight) move(topRight);
        }
    }

    void setExpanded(bool expanded) {
        expanded_=expanded;
        hoverRing_=Ring::None;
        setToolTip(QString());
        setCursor(Qt::ArrowCursor);
        if(expanded_) {
            setFixedSize(expandedSize_,expandedSize_);
            toggle_->setText(QStringLiteral("Hide"));
            toggle_->setToolTip(QStringLiteral("Collapse light instrument"));
            toggle_->setGeometry(width()-51,height()-28,47,24);
        } else {
            setFixedSize(128,28);
            toggle_->setText(QStringLiteral("Light instrument"));
            toggle_->setToolTip(QStringLiteral("Expand light instrument"));
            toggle_->setGeometry(rect());
        }
        positionOverlay();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(rect(),Qt::transparent);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        if(!expanded_) return;
        // Derive frame hover from the actual global cursor position. Enter/leave
        // delivery can be unreliable for this translucent overlay above OBS preview.
        mouseInside_ = rect().contains(mapFromGlobal(QCursor::pos()));
        if(!source_) return;
        std::vector<Triangle> tris;
        auto tri=[&](V3 a,V3 b,V3 c,QColor color) {
            tris.push_back({a,b,c,color,0.0});
        };
        auto cylinder=[&](V3 from,V3 to,double radius,QColor color,int sides) {
            V3 axis=norm(to-from);
            V3 helper=std::abs(axis.y)<0.88 ? V3{0,1,0}:V3{1,0,0};
            V3 u=norm(cross(axis,helper)),v=norm(cross(axis,u));
            for(int i=0;i<sides;++i) {
                double a0=6.283185307179586*i/sides;
                double a1=6.283185307179586*(i+1)/sides;
                V3 r0=(u*std::cos(a0)+v*std::sin(a0))*radius;
                V3 r1=(u*std::cos(a1)+v*std::sin(a1))*radius;
                V3 p0=from+r0,p1=from+r1,q0=to+r0,q1=to+r1;
                tri(p0,p1,q1,color); tri(p0,q1,q0,color);
            }
        };
        auto cone=[&](V3 base,V3 tip,double radius,QColor color,int sides) {
            V3 axis=norm(tip-base);
            V3 helper=std::abs(axis.y)<0.88 ? V3{0,1,0}:V3{1,0,0};
            V3 u=norm(cross(axis,helper)),v=norm(cross(axis,u));
            for(int i=0;i<sides;++i) {
                double a0=6.283185307179586*i/sides;
                double a1=6.283185307179586*(i+1)/sides;
                V3 p0=base+(u*std::cos(a0)+v*std::sin(a0))*radius;
                V3 p1=base+(u*std::cos(a1)+v*std::sin(a1))*radius;
                tri(p0,p1,tip,color);
            }
        };
        auto sphere=[&](V3 center,double radius,QColor color) {
            constexpr int rings=8,sides=16;
            for(int r=0;r<rings;++r) {
                double p0=-1.57079632679+3.14159265359*r/rings;
                double p1=-1.57079632679+3.14159265359*(r+1)/rings;
                for(int i=0;i<sides;++i) {
                    double t0=6.28318530718*i/sides,t1=6.28318530718*(i+1)/sides;
                    auto point=[&](double p,double t) {
                        return center+V3{std::cos(p)*std::cos(t),std::sin(p),std::cos(p)*std::sin(t)}*radius;
                    };
                    V3 a=point(p0,t0),b=point(p0,t1),c=point(p1,t1),d=point(p1,t0);
                    tri(a,b,c,color); tri(a,c,d,color);
                }
            }
        };

        const V3 origin{0,0,0};

        // The blue ring is the elevation plane at the current azimuth.
        // The violet ring is the horizontal azimuth circle.
        double azimuth=0.0, elevation=0.0;
        if (source_->source) {
            obs_data_t *settings=obs_source_get_settings(source_->source);
            if (settings) {
                ensure_light_angles(settings);
                azimuth=obs_data_get_double(settings,"light_azimuth");
                elevation=obs_data_get_double(settings,"light_elevation");
                obs_data_release(settings);
            }
        }
        const double azRad=azimuth*kLightPi/180.0;
        const V3 horizontal{std::sin(azRad),0.0,std::cos(azRad)};
        const V3 vertical{0.0,1.0,0.0};
        const V3 worldX{1.0,0.0,0.0}, worldZ{0.0,0.0,1.0};
        V3 ray=norm({source_->light_direction[0],-source_->light_direction[1],
                     source_->light_direction[2]});

        const double ringRadius=0.86;
        const double ringHalfWidth=0.052;
        const QColor blueFace(15,105,205,255);
        const QColor blueEdge(75,190,255,255);
        const QColor goldFace(112,35,205,255);
        const QColor goldEdge(190,125,255,255);

        // Four flat faces swept around a circular path: a rectangular band,
        // not a round tube.
        auto rectangularRing=[&](V3 axisA,V3 axisB,QColor face,QColor edge) {
            const V3 normal=norm(cross(axisA,axisB));
            constexpr int segments=96;
            for(int i=0;i<segments;++i) {
                const double a0=6.28318530718*i/segments;
                const double a1=6.28318530718*(i+1)/segments;
                const V3 radial0=axisA*std::cos(a0)+axisB*std::sin(a0);
                const V3 radial1=axisA*std::cos(a1)+axisB*std::sin(a1);
                const V3 center0=radial0*ringRadius;
                const V3 center1=radial1*ringRadius;
                const V3 r0=radial0*ringHalfWidth;
                const V3 r1=radial1*ringHalfWidth;
                const V3 n=normal*ringHalfWidth;
                const V3 a=center0-r0-n, b=center0+r0-n;
                const V3 c=center0+r0+n, d=center0-r0+n;
                const V3 e=center1-r1-n, f=center1+r1-n;
                const V3 g=center1+r1+n, h=center1-r1+n;
                tri(a,b,f,face); tri(a,f,e,face);
                tri(d,h,g,face); tri(d,g,c,face);
                tri(a,e,h,edge); tri(a,h,d,edge);
                tri(b,c,g,edge); tri(b,g,f,edge);
            }
        };

        // Orthogonal circular rings, identical radii, both planes containing
        // the light-direction axis so the pair follows the arrow.
        rectangularRing(horizontal,vertical,blueFace,blueEdge);
        rectangularRing(worldZ,worldX,goldFace,goldEdge);

        // Incandescent Sun: layered amber corona, bright molten-gold inner glow.
        sphere(origin,0.43,QColor(255,105,0,34));
        sphere(origin,0.37,QColor(255,135,0,105));
        sphere(origin,0.32,QColor(255,190,20,180));
        for(int i=0;i<40;++i) {
            const double y=-1.0+2.0*(i+0.5)/40.0;
            const double radial=std::sqrt(std::max(0.0,1.0-y*y));
            const double angle=2.399963229728653*i;
            V3 direction{radial*std::cos(angle),y,radial*std::sin(angle)};
            const double length=0.055+0.065*(0.5+0.5*std::sin(i*2.17));
            cone(direction*0.205,direction*(0.205+length),
                 0.018+(i%3)*0.004,
                 (i%2)==0 ? QColor(255,145,0,255) : QColor(255,238,105,255),8);
        }

        constexpr int sunRings=20,sunSegments=40;
        for(int r=0;r<sunRings;++r) {
            const double p0=-1.57079632679+3.14159265359*r/sunRings;
            const double p1=-1.57079632679+3.14159265359*(r+1)/sunRings;
            for(int i=0;i<sunSegments;++i) {
                const double t0=6.28318530718*i/sunSegments;
                const double t1=6.28318530718*(i+1)/sunSegments;
                auto point=[&](double p,double t) {
                    return V3{std::cos(p)*std::cos(t),std::sin(p),
                              std::cos(p)*std::sin(t)}*0.205;
                };
                const V3 a=point(p0,t0),b=point(p0,t1);
                const V3 c=point(p1,t1),d=point(p1,t0);
                const double turbulence=0.5+0.5*
                    std::sin(8.0*t0+3.0*std::sin(5.0*p0))*
                    std::cos(13.0*p0-4.0*t0);
                const QColor solar(255,150+int(95*turbulence),
                                   8+int(42*turbulence),255);
                tri(a,b,c,solar); tri(a,c,d,solar);
            }
        }

        // One continuous polished molten-gold arrow: matching shaft and
        // spearhead, with a bright narrow specular highlight on both.
        const V3 arrowStart=ray*0.17;
        const V3 arrowBase=ray*1.13;
        const V3 arrowTip=ray*1.58;
        cylinder(arrowStart,arrowBase,0.050,QColor(255,174,0,255),16);
        cylinder(arrowStart,arrowBase,0.026,QColor(255,240,160,255),16);
        cone(arrowBase,arrowTip,0.132,QColor(255,174,0,255),20);
        cone(arrowBase,arrowTip,0.070,QColor(255,226,95,255),20);

        // Fixed isometric camera looking at the origin.
        const V3 camera=norm({3.4,2.7,4.2});
        const V3 right=norm(cross({0,1,0},camera));
        const V3 up=norm(cross(camera,right));
        const double focal=126.0*instrumentScale_;
        auto project=[&](V3 p,double &depth) {
            V3 view=p-camera*dot(p,camera);
            depth=dot(p,camera);
            const double denom=3.0-depth;
            return QPointF(width()*0.5+focal*dot(p,right)/denom,
                           height()*0.54-focal*dot(p,up)/denom);
        };
        for(auto &t:tris) t.depth=(dot(t.a,camera)+dot(t.b,camera)+dot(t.c,camera))/3.0;
        // Painter's algorithm: draw distant triangles first, near triangles last.
        std::sort(tris.begin(),tris.end(),[](const Triangle&a,const Triangle&b){return a.depth<b.depth;});

        painter.translate(width()*0.5,height()*0.5);
        painter.scale(1.95,1.95);
        painter.translate(-width()*0.5,-height()*0.5);
        painter.setRenderHint(QPainter::Antialiasing,true);
        painter.setRenderHint(QPainter::SmoothPixmapTransform,true);
        for(const auto &t:tris) {
            double da,db,dc;
            QPolygonF polygon;
            polygon << project(t.a,da) << project(t.b,db) << project(t.c,dc);
            V3 normal=norm(cross(t.b-t.a,t.c-t.a));
            V3 viewDir=norm(camera*1.0);
            double shade=0.48+0.52*std::abs(dot(normal,viewDir));
            QColor color=t.color;
            color.setRed(std::min(255,int(color.red()*shade)));
            color.setGreen(std::min(255,int(color.green()*shade)));
            color.setBlue(std::min(255,int(color.blue()*shade)));
            painter.setPen(QPen(color.darker(145),0.7));
            painter.setBrush(color);
            painter.drawPolygon(polygon);
        }
        const Ring outlineRing = activeRing_ != Ring::None ? activeRing_ : hoverRing_;
        if (mouseInside_) {
            const QColor outlineColor = outlineRing == Ring::Elevation
                ? QColor(0,125,255)
                : outlineRing == Ring::Azimuth ? QColor(255,0,255) : QColor(255,255,255);
            painter.resetTransform();
            painter.setPen(QPen(outlineColor, 4.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(rect().adjusted(2,2,-2,-2),8,8);
        }
        if (outlineRing != Ring::None) {
            const QString label = outlineRing == Ring::Elevation ? QStringLiteral("Elevation") : QStringLiteral("Azimuth");
            const double value = outlineRing == Ring::Elevation ? elevation : azimuth;
            setToolTip(QStringLiteral("%1: %2° — drag to adjust").arg(label).arg(value,0,'f',1));
        }
    }

    enum class Ring { None, Elevation, Azimuth };
    QPointF projectGizmoPoint(const V3 &p) const {
        const V3 camera=norm({3.4,2.7,4.2});
        const V3 right=norm(cross({0,1,0},camera));
        const V3 up=norm(cross(camera,right));
        const double depth=dot(p,camera);
        const double denom=3.0-depth;
        const double focal=126.0*instrumentScale_;
        const double x=width()*0.5+focal*dot(p,right)/denom;
        const double y=height()*0.54-focal*dot(p,up)/denom;
        return QPointF(width()*0.5+(x-width()*0.5)*1.30,
                       height()*0.5+(y-height()*0.5)*1.95);
    }
    double nearestRingParameter(const QPointF &pos, Ring ring, double azimuth,
                                 double *distanceSquared = nullptr) const {
        const double az=azimuth*kLightPi/180.0;
        const V3 horizontal{std::sin(az),0.0,std::cos(az)};
        const V3 vertical{0.0,1.0,0.0};
        const V3 x{1.0,0.0,0.0}, z{0.0,0.0,1.0};
        double best=1.0e30, parameter=0.0;
        for(int i=0;i<360;++i) {
            const double t=2.0*kLightPi*i/360.0;
            const V3 p=ring==Ring::Elevation
                ? (horizontal*std::cos(t)+vertical*std::sin(t))*0.86
                : (x*std::sin(t)+z*std::cos(t))*0.86;
            const QPointF q=projectGizmoPoint(p);
            const double dx=q.x()-pos.x(),dy=q.y()-pos.y();
            const double d=dx*dx+dy*dy;
            if(d<best){best=d;parameter=t*180.0/kLightPi;}
        }
        if (distanceSquared) *distanceSquared = best;
        const double tolerance=36.0*instrumentScale_;
        return best<=tolerance*tolerance ? parameter : std::numeric_limits<double>::quiet_NaN();
    }
    void mousePressEvent(QMouseEvent *event) override {
        if(!expanded_) { event->accept(); return; }
        // The entire overlay rectangle is an input shield over OBSQTDisplay.
        // Grab even when the pointer misses both rings so no gesture can fall
        // through to the underlying model-orbit/pan interaction.
        if (event->button() != Qt::LeftButton || !source_ || !source_->source) {
            grabMouse();
            areaMouseGrabbed_ = true;
            event->accept();
            return;
        }
        obs_data_t *settings=obs_source_get_settings(source_->source);
        if(!settings) {
            grabMouse();
            areaMouseGrabbed_ = true;
            event->accept();
            return;
        }
        ensure_light_angles(settings);
        const double az=obs_data_get_double(settings,"light_azimuth");
        const double el=obs_data_get_double(settings,"light_elevation");
        obs_data_release(settings);
        const double blue=nearestRingParameter(event->position(),Ring::Elevation,az);
        const double violet=nearestRingParameter(event->position(),Ring::Azimuth,az);
        activeRing_=Ring::None;
        if(std::isfinite(blue) || std::isfinite(violet)) {
            activeRing_ = (!std::isfinite(violet) || (std::isfinite(blue) &&
                std::abs(blue-el)<std::abs(violet-az))) ? Ring::Elevation : Ring::Azimuth;
            if(activeRing_==Ring::Elevation && !std::isfinite(blue)) activeRing_=Ring::Azimuth;
            if(activeRing_==Ring::Azimuth && !std::isfinite(violet)) activeRing_=Ring::Elevation;
            dragStartAngle_=activeRing_==Ring::Elevation ? el : az;
            dragLastParameter_=activeRing_==Ring::Elevation ? blue : violet;
            begin_slider_edit(source_->source_name);
        }
        grabMouse();
        areaMouseGrabbed_ = true;
        event->accept();
    }
    void enterEvent(QEnterEvent *event) override {
        mouseInside_ = true;
        update();
        QWidget::enterEvent(event);
    }
    void leaveEvent(QEvent *event) override {
        mouseInside_ = false;
        if (activeRing_ == Ring::None)
            hoverRing_ = Ring::None;
        update();
        QWidget::leaveEvent(event);
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        if(!expanded_) { event->accept(); return; }
        mouseInside_ = rect().contains(event->position().toPoint());
        if(!source_ || !source_->source) { update(); event->accept(); return; }
        if(activeRing_==Ring::None) {
            obs_data_t *settings=obs_source_get_settings(source_->source);
            double az=0.0;
            if(settings){ensure_light_angles(settings);az=obs_data_get_double(settings,"light_azimuth");obs_data_release(settings);}
            double blueDistance=0.0, magentaDistance=0.0;
            const double b=nearestRingParameter(event->position(),Ring::Elevation,az,&blueDistance);
            const double v=nearestRingParameter(event->position(),Ring::Azimuth,az,&magentaDistance);
            hoverRing_=!std::isfinite(b) && !std::isfinite(v) ? Ring::None
                : (!std::isfinite(v) || (std::isfinite(b) && blueDistance<=magentaDistance))
                    ? Ring::Elevation : Ring::Azimuth;
            setCursor(hoverRing_==Ring::None?Qt::ArrowCursor:Qt::OpenHandCursor);
            update();
            event->accept();
            return;
        }
        obs_data_t *settings=obs_source_get_settings(source_->source);
        if(!settings) return;
        ensure_light_angles(settings);
        const double az=obs_data_get_double(settings,"light_azimuth");
        const double parameter=nearestRingParameter(event->position(),activeRing_,az);
        if(std::isfinite(parameter)) {
            double delta=parameter-dragLastParameter_;
            if(delta>180.0)delta-=360.0; else if(delta<-180.0)delta+=360.0;
            // Elevation ring intentionally rotates opposite to its geometric
            // cursor travel, as requested; azimuth keeps the current direction.
            if(activeRing_==Ring::Elevation) delta=-delta;
            dragStartAngle_+=delta;
            dragLastParameter_=parameter;
            const char *key=activeRing_==Ring::Elevation?"light_elevation":"light_azimuth";
            const double value=activeRing_==Ring::Elevation?std::clamp(dragStartAngle_,-90.0,90.0):std::remainder(dragStartAngle_,360.0);
            obs_data_set_double(settings,key,value);
            obs_data_set_int(settings,"light_direction_angles_version",2);
            obs_source_update(source_->source,settings);
            refreshLightSliders();
        }
        obs_data_release(settings);
        event->accept();
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton && activeRing_ != Ring::None) {
            const std::string name=source_?source_->source_name:std::string();
            activeRing_=Ring::None;
            finish_slider_edit(name);
            update();
        }
        if (areaMouseGrabbed_) {
            areaMouseGrabbed_=false;
            releaseMouse();
        }
        event->accept();
    }
    void refreshLightSliders() {
        if(!source_ || !source_->source)return;
        obs_data_t *settings=obs_source_get_settings(source_->source);
        if(!settings)return;
        const double az=obs_data_get_double(settings,"light_azimuth");
        const double el=obs_data_get_double(settings,"light_elevation");
        obs_data_release(settings);
        QWidget *dialog=preview_?preview_->window():nullptr;
        if(!dialog)return;
        for(QWidget *view:dialog->findChildren<QWidget *>()) {
            if(std::strcmp(view->metaObject()->className(),"OBSPropertiesView")!=0)continue;
            const auto forms=view->findChildren<QFormLayout *>();
            for(QFormLayout *form:forms) {
                for(int row=0;row<form->rowCount();++row) {
                    QLayoutItem *labelItem=form->itemAt(row,QFormLayout::LabelRole);
                    auto *label=labelItem?qobject_cast<QLabel *>(labelItem->widget()):nullptr;
                    if(!label)continue;
                    double value=0.0;
                    if(label->text()==QStringLiteral("Azimuth (°)")) value=az;
                    else if(label->text()==QStringLiteral("Elevation (°)")) value=el;
                    else continue;
                    QLayoutItem *fieldItem=form->itemAt(row,QFormLayout::FieldRole);
                    if(!fieldItem)continue;
                    QDoubleSpinBox *spin=nullptr;
                    QWidget *doubleSlider=nullptr;
                    if(QLayout *fieldLayout=fieldItem->layout()) {
                        for(int i=0;i<fieldLayout->count();++i) {
                            QWidget *fieldWidget=fieldLayout->itemAt(i)->widget();
                            if(auto *spinWidget=qobject_cast<QDoubleSpinBox *>(fieldWidget))
                                spin=spinWidget;
                            else if(fieldWidget && std::strcmp(fieldWidget->metaObject()->className(),"DoubleSlider")==0)
                                doubleSlider=fieldWidget;
                        }
                    } else {
                        spin=qobject_cast<QDoubleSpinBox *>(fieldItem->widget());
                    }
                    if(spin) {
                        const bool blocked=spin->blockSignals(true);
                        spin->setValue(value);
                        spin->blockSignals(blocked);
                    }
                    if(doubleSlider) {
                        const bool blocked=doubleSlider->blockSignals(true);
                        QMetaObject::invokeMethod(doubleSlider,"setDoubleVal",
                                                  Qt::DirectConnection,Q_ARG(double,value));
                        doubleSlider->blockSignals(blocked);
                    }
                }
            }
        }
    }

private:
    QPushButton *toggle_=nullptr;
    bool expanded_=false;
    Ring hoverRing_=Ring::None;
    Ring activeRing_=Ring::None;
    bool mouseInside_=false;
    double dragStartAngle_=0.0;
    double dragLastParameter_=0.0;
    bool areaMouseGrabbed_=false;
    ModelSource *source_=nullptr;
    QPointer<QWidget> preview_;
};

// Properties-only two-button navigation selector. Like the light instrument,
 // use an owned, non-activating tool window over the native OBSQTDisplay.
class NavigationModeOverlay final : public QWidget {
public:
    NavigationModeOverlay(obs_source_t *source,QWidget *preview,QWidget *dialog)
        :QWidget(dialog),weak_(source?obs_source_get_weak_source(source):nullptr),preview_(preview) {
        setObjectName(QStringLiteral("3dModelNavigationModeOverlay"));
        setWindowFlags(Qt::Tool|Qt::FramelessWindowHint|Qt::WindowDoesNotAcceptFocus);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setFixedSize(132,28);
        setStyleSheet(QStringLiteral(
            "QPushButton { background: #24354a; color: #d7dfe9; border: 1px solid #71839a; padding: 3px; }"
            "QPushButton:hover { background: #395a82; color: white; }"
            "QPushButton:checked { background: #367cc1; color: white; font-weight: bold; }"));
        orbit_=new QPushButton(QStringLiteral("Orbit"),this);
        walk_=new QPushButton(QStringLiteral("Walk"),this);
        orbit_->setGeometry(0,0,66,28);
        walk_->setGeometry(66,0,66,28);
        for(auto *button:{orbit_,walk_}) {
            button->setCheckable(true);
            button->setAutoExclusive(true);
            button->setFocusPolicy(Qt::NoFocus);
            button->setCursor(Qt::PointingHandCursor);
        }
        orbit_->setStyleSheet(QStringLiteral("border-top-left-radius:4px; border-bottom-left-radius:4px;"));
        walk_->setStyleSheet(QStringLiteral("border-top-right-radius:4px; border-bottom-right-radius:4px;"));
        orbit_->setToolTip(QStringLiteral("Orbit: inspect the model"));
        walk_->setToolTip(QStringLiteral("Walk: WASD, Q/E height, Alt + mouse orbit"));
        connect(orbit_,&QPushButton::clicked,this,[this]{selectMode(0);});
        connect(walk_,&QPushButton::clicked,this,[this]{selectMode(1);});
        auto *timer=new QTimer(this);
        connect(timer,&QTimer::timeout,this,[this]{reposition();syncMode();});
        timer->start(100);
        syncMode();
    }
    ~NavigationModeOverlay() override {
        if(weak_)obs_weak_source_release(weak_);
    }
    void reposition() {
        if(!preview_||!preview_->isVisible()) {hide();return;}
        QWidget *dialog=preview_->window();
        QPoint offset(8,8);
        // If a narrow preview cannot fit both tools side by side, use
        // the next row rather than overlaying the light instrument.
        if(auto *light=dialog->findChild<LightDirectionOverlay *>(
                QStringLiteral("3dModelLightDirectionOverlay"),Qt::FindDirectChildrenOnly)) {
            if(light->isVisible() && preview_->width()<width()+light->width()+24)
                offset.setY(light->height()+12);
        }
        if(preview_->width()<width()+16||preview_->height()<offset.y()+height()+8) {
            hide();return;
        }
        const QPoint topLeft=preview_->mapToGlobal(offset);
        if(pos()!=topLeft)move(topLeft);
        if(!isVisible()){show();raise();}
    }
private:
    obs_weak_source_t *weak_=nullptr;
    QPointer<QWidget> preview_;
    QPushButton *orbit_=nullptr,*walk_=nullptr;
    int shownMode_=-1;

    void highlightMode(int mode) {
        (mode==1?walk_:orbit_)->setChecked(true);
        shownMode_=mode;
    }
    // A native dropdown change already refreshes its own controls. External
    // mode changes (e.g. Recall or Undo) can leave that combo stale, so ask
    // OBS itself to reload the Properties exactly once on a mismatch.
    bool nativeModeDiffers(int mode) const {
        if(!preview_)return false;
        for(auto *combo:preview_->window()->findChildren<QComboBox *>()) {
            if(combo->count()==2 &&
               combo->itemText(0)==QStringLiteral("Orbit (original)") &&
               combo->itemText(1)==QStringLiteral("Walk (first person)"))
                return combo->currentIndex()!=mode;
        }
        return false;
    }
    void syncMode() {
        if(!preview_||!preview_->isVisible()||!weak_)return;
        obs_source_t *source=obs_weak_source_get_source(weak_);
        if(!source){setEnabled(false);return;}
        if(auto *settings=obs_source_get_settings(source)) {
            const int mode=obs_data_get_int(settings,"navigation_mode")==1?1:0;
            obs_data_release(settings);
            if(mode!=shownMode_) {
                highlightMode(mode);
                if(nativeModeDiffers(mode))obs_source_update_properties(source);
            }
        }
        obs_source_release(source);
    }
    void selectMode(int mode) {
        if(!weak_)return;
        obs_source_t *source=obs_weak_source_get_source(weak_);
        if(!source){setEnabled(false);return;}
        if(auto *settings=obs_source_get_settings(source)) {
            if(obs_data_get_int(settings,"navigation_mode")!=mode) {
                const std::string name=obs_source_get_name(source);
                begin_slider_edit(name);
                // Do not touch the camera poses, FOV, transforms or saved
                // slots. This is solely a switch of the active projection.
                obs_data_set_int(settings,"navigation_mode",mode);
                obs_source_update(source,settings);
                finish_slider_edit(name);
                highlightMode(mode);
                obs_source_update_properties(source);
            } else highlightMode(mode);
            obs_data_release(settings);
        }
        obs_source_release(source);
        // OBS reloads the controls; return keyboard focus to the preview
        // so Walk movement can start immediately after this button click.
        QTimer::singleShot(0,this,[this]{
            if(preview_&&preview_->isVisible())preview_->setFocus(Qt::OtherFocusReason);
        });
    }
};

// Handles camera gestures on the actual OBS preview widget. Using an event
// filter avoids a separate transparent top-level window competing with the
// native OBSQTDisplay for mouse input.
class CameraInteractionEventFilter final : public QObject {
public:
    CameraInteractionEventFilter(ModelSource *source, QWidget *preview, QObject *parent)
        : QObject(parent), source_(source), obsQtDisplay_(preview)
    {
        setObjectName(QStringLiteral("3dModelCameraInteractionEventFilter"));
        if(preview) {preview->setFocusPolicy(Qt::StrongFocus);preview->setMouseTracking(true);}
        movement_timer_=new QTimer(this);
        movement_timer_->setInterval(16);
        movement_timer_->setTimerType(Qt::PreciseTimer);
        connect(movement_timer_,&QTimer::timeout,this,[this]() { moveCameraKeys(); });
        if(source && source->source) {
            camera_ui_weak_=obs_source_get_weak_source(source->source);
            camera_ui_revision_=source->camera_ui_revision;
            camera_ui_seen_=camera_ui_revision_->load(std::memory_order_acquire);
            auto *refresh_timer=new QTimer(this);
            connect(refresh_timer,&QTimer::timeout,this,[this]{refreshDollyControls();});
            refresh_timer->start(100);
        }
    }
    ~CameraInteractionEventFilter() override {
        if(camera_ui_weak_)obs_weak_source_release(camera_ui_weak_);
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched != obsQtDisplay_ || !obsQtDisplay_ || !source_ || !source_->source)
            return QObject::eventFilter(watched, event);

        // Keyboard navigation is local to the preview. Property controls keep
        // their ordinary keyboard input; no new global OBS hotkeys are used.
        const bool walkMode=source_->navigation_mode==1;
        // OBSQTDisplay is a native window. A native mouse grab can move
        // keyboard focus away from the Qt widget while the Properties dialog
        // stays foreground. Do not terminate an active Walk drag on that.
        if (event->type() == QEvent::Hide ||
            (event->type() == QEvent::Leave && alt_orbit_active_ && active_button_==Qt::NoButton) ||
            (event->type() == QEvent::FocusOut &&
             (!walkMode || active_button_==Qt::NoButton))) {
            finishKeys();
            if(walkMode && active_button_!=Qt::NoButton)finishInteraction();
        }
        if (event->type() == QEvent::ShortcutOverride && walkMode) {
            auto *key=static_cast<QKeyEvent*>(event);
            if(key->key()==Qt::Key_Alt && walkInputEligible()) {key->accept();return true;}
            if(isMovementKey(key->key()) && walkInputEligible() &&
               !(key->modifiers() & (Qt::ControlModifier|Qt::AltModifier|Qt::MetaModifier))) {
                key->accept();
                return true;
            }
        }
        // WASD belongs solely to Walk mode. Let Orbit and the rest of OBS
        // receive ordinary keyboard events without intercepting them.
        if (walkMode && (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease)) {
            auto *key=static_cast<QKeyEvent*>(event);
            if(key->key()==Qt::Key_Alt && walkInputEligible()) {
                if(event->type()==QEvent::KeyRelease) {
                    alt_orbit_active_=false;
                    if(active_button_==Qt::NoButton)finishKeys();
                }
                return true;
            }
            if(isMovementKey(key->key())) {
                if(!walkInputEligible() ||
                   (key->modifiers() & (Qt::ControlModifier|Qt::AltModifier|Qt::MetaModifier)))
                    return QObject::eventFilter(watched,event);
                // While captured, Qt can omit both press and release
                // events. The timer samples physical WASD independently.
                if(event->type()==QEvent::KeyPress && !movement_timer_->isActive()) {
                    if(active_button_==Qt::NoButton)begin_slider_edit(source_->source_name);
                    startMovementTimer();
                    moveCameraKeys();
                }
                return true;
            }
        }

        if (event->type() == QEvent::MouseButtonPress) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            // The gizmo owns its entire rectangular area, including transparent
            // corners and gaps between rings. Never start a camera drag there.
            if (isInsideLightGizmo(mouse->globalPosition()) || isInsideNavigationSwitch(mouse->globalPosition()))
                return true;
            if (mouse->button() != Qt::LeftButton &&
                mouse->button() != Qt::RightButton &&
                mouse->button() != Qt::MiddleButton)
                return QObject::eventFilter(watched, event);

            // Orbit interaction is defined by the OBSQTDisplay widget,
            // not by the model image rectangle inside it. Mouse events
            // received here are already in OBSQTDisplay-local coordinates.
            const QPointF localPosition = mouse->position();

            if(!walkMode)finishKeys();
            alt_orbit_active_=false;
            obsQtDisplay_->setFocus(Qt::MouseFocusReason);
            active_button_ = mouse->button();
            last_widget_position_ = localPosition;
            drag_yaw_ = source_->camera_orbit_y;
            drag_pitch_ = source_->camera_orbit_x;
            if (active_button_ == Qt::RightButton || active_button_ == Qt::MiddleButton) {
                // Start from the latest requested pan, not from the render
                // thread's potentially still pending source update.
                drag_pan_x_ = source_->camera_pan_x;
                drag_pan_y_ = source_->camera_pan_y;
                if (obs_data_t *settings = obs_source_get_settings(source_->source)) {
                    drag_pan_x_ = obs_data_get_double(settings, "camera_pan_x");
                    drag_pan_y_ = obs_data_get_double(settings, "camera_pan_y");
                    obs_data_release(settings);
                }
            }

            const int displayWidth = std::max(1, obsQtDisplay_->width());
            const int displayHeight = std::max(1, obsQtDisplay_->height());
            const double yawDegreesPerDisplayPixel =
                180.0 / (0.45 * displayWidth);
            const double pitchDegreesPerDisplayPixel =
                85.0 / (0.375 * displayHeight);

            if(!walkMode||!movement_timer_->isActive())begin_slider_edit(source_->source_name);
            obsQtDisplay_->grabMouse();
            // Start the independent key poll even if no key was held when
            // the drag began. Keys pressed later must work with capture held.
            if(walkMode && !movement_timer_->isActive())startMovementTimer();
            return true;
        }

        if (event->type() == QEvent::MouseMove) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            const bool panning = active_button_ == Qt::RightButton ||
                                 active_button_ == Qt::MiddleButton;
            if (!panning && (!walkMode || active_button_==Qt::NoButton) &&
                (isInsideLightGizmo(mouse->globalPosition()) ||
                 (active_button_==Qt::NoButton && isInsideNavigationSwitch(mouse->globalPosition())))) {
                // Preserve the existing gizmo/orbit interaction. A pan that
                // began outside the gizmo owns the mouse until release, so
                // crossing the gizmo cannot swallow part of the pan.
                last_widget_position_ = mouse->position();
                if(alt_orbit_active_ && active_button_==Qt::NoButton)finishKeys();
                return true;
            }
            // Alt moves around the centered focus point in the current Walk
            // projection. It also works without a held mouse button, only in
            // the focused preview, and never starts inside either overlay.
            const bool altOrbit=walkMode && walkInputEligible() &&
                (mouse->modifiers().testFlag(Qt::AltModifier)||physicalDown(VK_MENU)) &&
                !physicalDown(VK_CONTROL)&&!physicalDown(VK_LWIN)&&!physicalDown(VK_RWIN) &&
                (active_button_==Qt::LeftButton ||
                 (active_button_==Qt::NoButton&&getPreviewImageRect().contains(mouse->position())&&
                  !isInsideNavigationSwitch(mouse->globalPosition())));
            if(altOrbit && !alt_orbit_active_) {
                if(auto *settings=obs_source_get_settings(source_->source)) {
                    const auto p=read_walk_settings(settings);
                    obs_data_release(settings);
                    // Model reloads and the mesh read share the graphics
                    // context. Pick only once at the beginning of a gesture.
                    obs_enter_graphics();
                    alt_orbit_distance_=automatic_walk_focus(source_,p);
                    obs_leave_graphics();
                    alt_orbit_active_=true;
                    last_widget_position_=mouse->position();
                    if(!movement_timer_->isActive()) {
                        if(active_button_==Qt::NoButton)begin_slider_edit(source_->source_name);
                        startMovementTimer();
                    }
                }
                return true; // First sample only establishes an anchor.
            }
            if(!altOrbit && alt_orbit_active_) {
                alt_orbit_active_=false;
                last_widget_position_=mouse->position();
                if(active_button_==Qt::NoButton)finishKeys();
                return true; // Transition back without a jump.
            }
            if (active_button_ == Qt::NoButton && !altOrbit) {
                last_widget_position_=mouse->position();
                return QObject::eventFilter(watched, event);
            }
            // Keep orbit sensitivity in OBSQTDisplay widget pixels. The
            // model's rendered size and the source render-target resolution
            // must not change the number of degrees per mouse pixel.
            const QPointF currentWidgetPosition = mouse->position();
            const QPointF previousWidgetPosition = last_widget_position_;
            const QPointF widgetDelta = currentWidgetPosition - previousWidgetPosition;
            last_widget_position_ = currentWidgetPosition;

            // Convert both points with the same current aspect-fit image
            // rectangle. This compensates for preview scaling/letterboxing
            // without treating a change of preview size as mouse movement.
            const QPointF imageDelta = mapToImageCoordinates(currentWidgetPosition) -
                                       mapToImageCoordinates(previousWidgetPosition);

            if (qFuzzyIsNull(widgetDelta.x()) && qFuzzyIsNull(widgetDelta.y()))
                return true;
            if(walkMode) {
                obs_data_t *settings=obs_source_get_settings(source_->source);
                if(!settings)return true;
                auto p=read_walk_settings(settings);
                if(altOrbit) {
                    p=walk_camera::orbit_focus(p,
                        widgetDelta.x()*180.0/std::max(1,obsQtDisplay_->width()),
                        -widgetDelta.y()*90.0/std::max(1,obsQtDisplay_->height()),
                        alt_orbit_distance_);
                } else if(active_button_==Qt::LeftButton) {
                    p.yaw+=widgetDelta.x()*180.0/std::max(1,obsQtDisplay_->width());
                    p.pitch-=widgetDelta.y()*90.0/std::max(1,obsQtDisplay_->height());
                    p=walk_camera::sanitized(p);
                } else {
                    // Real camera-local strafe and vertical translation, no image pan.
                    p=walk_camera::pan_drag(p,widgetDelta.x(),widgetDelta.y(),
                        obsQtDisplay_->width(),obsQtDisplay_->height(),
                        mouse->modifiers().testFlag(Qt::ShiftModifier));
                }
                write_walk_settings(settings,p);
                obs_source_update(source_->source,settings);
                obs_data_release(settings);
                return true;
            }

            const double imageWidth = static_cast<double>(
                std::max<uint32_t>(1u, source_->width));
            const double imageHeight = static_cast<double>(
                std::max<uint32_t>(1u, source_->height));

            if (active_button_ == Qt::LeftButton) {
                // Both sensitivity factors and mouse deltas use OBSQTDisplay
                // logical pixels. Do not use the Properties dialog or image size.
                const int displayWidth = std::max(1, obsQtDisplay_->width());
                const int displayHeight = std::max(1, obsQtDisplay_->height());
                const double yawDegreesPerDisplayPixel =
                    180.0 / (0.45 * displayWidth);
                const double pitchDegreesPerDisplayPixel =
                    85.0 / (0.375 * displayHeight);
                constexpr double maxPitch = 85.0;
                const double pitchBefore = drag_pitch_;
                const double pitch = std::clamp(
                    pitchBefore + widgetDelta.y() * pitchDegreesPerDisplayPixel,
                    -maxPitch, maxPitch);
                const double yawBefore = drag_yaw_;
                const double yawDelta = -widgetDelta.x() * yawDegreesPerDisplayPixel;
                const double yaw = std::remainder(yawBefore + yawDelta, 360.0);

                // Keep the drag's accumulated camera angles locally. OBS may
                // update ModelSource asynchronously, so reading its cached
                // values for every mouse event can discard intermediate motion.
                drag_pitch_ = pitch;
                drag_yaw_ = yaw;

                applyValues({{"camera_orbit_x", pitch},
                             {"camera_orbit_y", yaw}});
            } else if (active_button_ == Qt::RightButton ||
                       active_button_ == Qt::MiddleButton) {
                // Accumulate every mouse event locally, just as the orbit
                // gesture does. Reading the render-thread cache at each event
                // drops deltas when OBS coalesces asynchronous source updates.
                // Pan is added after projection in the shader, so no extra
                // zoom, FOV or perspective multiplier is needed.
                drag_pan_x_ = std::clamp(drag_pan_x_ + imageDelta.x(),
                                         -imageWidth, imageWidth);
                drag_pan_y_ = std::clamp(drag_pan_y_ + imageDelta.y(),
                                         -imageHeight, imageHeight);
                applyValues({{"camera_pan_x", drag_pan_x_}, {"camera_pan_y", drag_pan_y_}});
            }
            return true;
        }

        if (event->type() == QEvent::MouseButtonRelease) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() == active_button_) {
                finishInteraction();
                if(walkMode && foregroundProperties())obsQtDisplay_->setFocus(Qt::MouseFocusReason);
                return true;
            }
        }

        if (event->type() == QEvent::Wheel) {
            auto *wheel = static_cast<QWheelEvent *>(event);
            if (isInsideLightGizmo(wheel->globalPosition()) || isInsideNavigationSwitch(wheel->globalPosition()))
                return true;
            const QPointF localPosition = wheel->position();
            if (!getPreviewImageRect().contains(localPosition) ||
                wheel->angleDelta().y() == 0)
                return QObject::eventFilter(watched, event);
            if(walkMode) {
                const bool standalone=!movement_timer_->isActive()&&active_button_==Qt::NoButton;
                if(standalone)begin_slider_edit(source_->source_name);
                if(auto *settings=obs_source_get_settings(source_->source)) {
                    const double fast=(wheel->modifiers()&Qt::ShiftModifier)?3.0:1.0;
                    const auto p=walk_camera::move(read_walk_settings(settings),0.0,
                                      wheel->angleDelta().y()/120.0*0.18*fast,0.0);
                    write_walk_settings(settings,p);
                    obs_source_update(source_->source,settings);
                    obs_data_release(settings);
                }
                if(standalone){refreshCameraSliders();finish_slider_edit(source_->source_name);}
                return true;
            }
            finishKeys();
            begin_slider_edit(source_->source_name);
            const double factor = std::pow(1.0015, wheel->angleDelta().y());
            const double zoom = std::clamp(
                static_cast<double>(source_->camera_zoom) * factor, 0.10, 5.0);
            applyValues({{"camera_zoom", zoom}});
            finish_slider_edit(source_->source_name);
            return true;
        }

        return QObject::eventFilter(watched, event);
    }

private:
    QTimer *movement_timer_=nullptr;
    bool alt_orbit_active_=false;
    double alt_orbit_distance_=walk_camera::default_focus;
    std::chrono::steady_clock::time_point last_move_{};
    obs_weak_source_t *camera_ui_weak_=nullptr;
    std::shared_ptr<std::atomic<uint64_t>> camera_ui_revision_;
    uint64_t camera_ui_seen_=0;

    void refreshDollyControls() {
        if(!camera_ui_revision_||!obsQtDisplay_||!obsQtDisplay_->isVisible())return;
        const auto revision=camera_ui_revision_->load(std::memory_order_acquire);
        if(revision==camera_ui_seen_||QApplication::mouseButtons()!=Qt::NoButton)return;
        // The dialog holds a source ref; take another strong ref so timer
        // callbacks cannot touch released ModelSource data during teardown.
        auto *source=obs_weak_source_get_source(camera_ui_weak_);
        if(!source)return;
        refreshCameraSliders();
        camera_ui_seen_=revision;
        obs_source_release(source);
    }

    static bool isMovementKey(int key) {
        return key==Qt::Key_W||key==Qt::Key_A||key==Qt::Key_S||key==Qt::Key_D||key==Qt::Key_Q||key==Qt::Key_E;
    }
    static bool physicalDown(int vk) {
        return (GetAsyncKeyState(vk)&0x8000)!=0;
    }
    bool foregroundProperties() const {
        if(!obsQtDisplay_||!obsQtDisplay_->isVisible())return false;
        QWidget *dialog=obsQtDisplay_->window();
        return dialog && GetForegroundWindow()==reinterpret_cast<HWND>(dialog->winId());
    }
    bool walkInputEligible() const {
        return walk_input::eligible(foregroundProperties(),
            obsQtDisplay_ && obsQtDisplay_->hasFocus(),active_button_!=Qt::NoButton);
    }
    void startMovementTimer() {
        last_move_=std::chrono::steady_clock::now()-std::chrono::milliseconds(8);
        movement_timer_->start();
    }
    void finishKeys() {
        alt_orbit_active_=false;
        if(!movement_timer_||!movement_timer_->isActive())return;
        movement_timer_->stop();
        if(source_) { refreshCameraSliders();if(active_button_==Qt::NoButton)finish_slider_edit(source_->source_name); }
    }
    void moveCameraKeys() {
        // Recheck the mode even if it changes while the timer is running.
        if(!source_||!source_->source||!obsQtDisplay_||source_->navigation_mode!=1) {
            finishKeys();return;
        }
        if(!walkInputEligible()) {
            finishKeys();
            if(active_button_!=Qt::NoButton)finishInteraction();
            return;
        }
        // Recover from a lost mouse-up (e.g. native capture cancellation).
        if(active_button_!=Qt::NoButton) {
            const int vk=active_button_==Qt::LeftButton?VK_LBUTTON:
                active_button_==Qt::RightButton?VK_RBUTTON:VK_MBUTTON;
            if(!physicalDown(vk))finishInteraction();
        }
        if(!walkInputEligible()) {finishKeys();return;}
        const auto now=std::chrono::steady_clock::now();
        const double seconds=walk_input::step_seconds(std::chrono::duration<double>(now-last_move_).count());
        last_move_=now;
        // Poll only the controls of this focused/dragging foreground preview,
        // never other applications, and never store or log key samples.
        const bool modified=physicalDown(VK_CONTROL)||physicalDown(VK_MENU)||
            physicalDown(VK_LWIN)||physicalDown(VK_RWIN);
        const bool w=physicalDown('W'),a=physicalDown('A'),s=physicalDown('S'),d=physicalDown('D');
        const bool q=physicalDown('Q'),e=physicalDown('E');
        if(!physicalDown(VK_MENU))alt_orbit_active_=false;
        const auto keys=walk_input::directions(w,a,s,d,q,e,modified);
        const int horizontal=keys.horizontal,forward=keys.forward,vertical=keys.vertical;
        if(!horizontal&&!forward&&!vertical) {
            // Keep polling throughout the drag, even if all keys are up.
            // Opposing keys cancel motion without ending a held-key gesture.
            if(!walk_input::keepPolling(active_button_!=Qt::NoButton,w||a||s||d||q||e,alt_orbit_active_))
                finishKeys();
            return;
        }
        obs_data_t *settings=obs_source_get_settings(source_->source);
        if(!settings)return;
        // The requested settings can be newer than the renderer's mode.
        if(obs_data_get_int(settings,"navigation_mode")!=1) {
            obs_data_release(settings);
            finishKeys();return;
        }
        const double speed=walk_input::speed(obs_data_get_double(settings,"walk_speed"),physicalDown(VK_SHIFT));
        const double norm=walk_input::direction_norm(keys);
        const auto pose=walk_camera::move(read_walk_settings(settings),-horizontal*seconds*speed/norm,forward*seconds*speed/norm,vertical*seconds*speed/norm);
        write_walk_settings(settings,pose);
        obs_source_update(source_->source,settings);
        obs_data_release(settings);
    }

    bool isInsideNavigationSwitch(const QPointF &globalPosition) const {
        if(!obsQtDisplay_)return false;
        auto *tool=obsQtDisplay_->window()->findChild<NavigationModeOverlay *>(
            QStringLiteral("3dModelNavigationModeOverlay"),Qt::FindDirectChildrenOnly);
        return tool && tool->isVisible() &&
            QRect(tool->mapToGlobal(QPoint(0,0)),tool->size()).contains(globalPosition.toPoint());
    }

    bool isInsideLightGizmo(const QPointF &globalPosition) const
    {
        if (!obsQtDisplay_)
            return false;
        QWidget *dialog = obsQtDisplay_->window();
        if (!dialog)
            return false;
        auto *overlay = dialog->findChild<LightDirectionOverlay *>(
            QStringLiteral("3dModelLightDirectionOverlay"),
            Qt::FindDirectChildrenOnly);
        if (!overlay || !overlay->isVisible())
            return false;
        const QRect globalRect(overlay->mapToGlobal(QPoint(0, 0)),
                               overlay->size());
        return globalRect.contains(globalPosition.toPoint());
    }

    void applyValues(const std::vector<std::pair<const char *, double>> &values)
    {
        if (!source_ || !source_->source)
            return;
        obs_data_t *settings = obs_source_get_settings(source_->source);
        if (!settings)
            return;
        for (const auto &value : values)
            obs_data_set_double(settings, value.first, value.second);
        obs_source_update(source_->source, settings);
        obs_data_release(settings);
    }

    void refreshCameraSliders()
    {
        if (!source_ || !source_->source || !obsQtDisplay_)
            return;

        QWidget *dialog = obsQtDisplay_->window();
        if (!dialog)
            return;

        obs_data_t *settings = obs_source_get_settings(source_->source);
        if (!settings)
            return;

        const auto views = dialog->findChildren<QWidget *>();
        for (QWidget *view : views) {
            if (std::strcmp(view->metaObject()->className(), "OBSPropertiesView") != 0)
                continue;

            const auto forms = view->findChildren<QFormLayout *>();
            for (QFormLayout *form : forms) {
                for (int row = 0; row < form->rowCount(); ++row) {
                    QLayoutItem *labelItem = form->itemAt(row, QFormLayout::LabelRole);
                    auto *label = labelItem ? qobject_cast<QLabel *>(labelItem->widget()) : nullptr;
                    if (!label)
                        continue;

                    const char *setting = nullptr;
                    if (label->text() == QStringLiteral("Orbit Pitch (°)"))
                        setting = "camera_orbit_x";
                    else if (label->text() == QStringLiteral("Orbit Yaw (°)"))
                        setting = "camera_orbit_y";
                    else if (label->text() == QStringLiteral("Zoom"))
                        setting = "camera_zoom";
                    else if (label->text() == QStringLiteral("Pan X"))
                        setting = "camera_pan_x";
                    else if (label->text() == QStringLiteral("Pan Y"))
                        setting = "camera_pan_y";
                    else if (label->text() == QStringLiteral("Walk X"))setting="walk_x";
                    else if (label->text() == QStringLiteral("Walk Y (height)"))setting="walk_y";
                    else if (label->text() == QStringLiteral("Walk Z"))setting="walk_z";
                    else if (label->text() == QStringLiteral("Walk Yaw (°)"))setting="walk_yaw";
                    else if (label->text() == QStringLiteral("Walk Pitch (°)"))setting="walk_pitch";
                    else if (label->text() == QStringLiteral("Field of View (Walk, °)"))setting="walk_fov";
                    else if (label->text() == QStringLiteral("Zoom (Walk)"))setting="walk_zoom";
                    else if (label->text() == QStringLiteral("Field of View (Orbit, °)"))setting="camera_fov";
                    else if (label->text() == QStringLiteral("Camera Height"))setting="camera_height";
                    else if (label->text() == QStringLiteral("Camera Tilt (degrees)"))setting="camera_tilt";
                    else if (label->text() == QStringLiteral("Position X"))setting="position_x";
                    else if (label->text() == QStringLiteral("Position Y"))setting="position_y";
                    else if (label->text() == QStringLiteral("Position Z"))setting="position_z";
                    else if (label->text() == QStringLiteral("Rotate X (local axis, relative °)"))setting="rotation_x";
                    else if (label->text() == QStringLiteral("Rotate Y (local axis, relative °)"))setting="rotation_y";
                    else if (label->text() == QStringLiteral("Rotate Z (local axis, relative °)"))setting="rotation_z";
                    if (!setting)
                        continue;

                    QLayoutItem *fieldItem = form->itemAt(row, QFormLayout::FieldRole);
                    if (!fieldItem)
                        continue;

                    const double value = obs_data_get_double(settings, setting);
                    QDoubleSpinBox *spin = nullptr;
                    QWidget *doubleSlider = nullptr;
                    if (QLayout *fieldLayout = fieldItem->layout()) {
                        for (int i = 0; i < fieldLayout->count(); ++i) {
                            QWidget *fieldWidget = fieldLayout->itemAt(i)->widget();
                            if (auto *spinWidget = qobject_cast<QDoubleSpinBox *>(fieldWidget))
                                spin = spinWidget;
                            else if (fieldWidget &&
                                     std::strcmp(fieldWidget->metaObject()->className(),
                                                 "DoubleSlider") == 0)
                                doubleSlider = fieldWidget;
                        }
                    } else {
                        spin = qobject_cast<QDoubleSpinBox *>(fieldItem->widget());
                    }

                    // Update the two existing controls without emitting
                    // ControlChanged: the source settings were already saved
                    // during the drag, and must not be overwritten by the
                    // properties view's older settings snapshot.
                    properties_ui::syncNumericControl(spin,doubleSlider,value);
                }
            }
        }

        obs_data_release(settings);
    }

    void finishInteraction()
    {
        if (active_button_ == Qt::NoButton)
            return;
        const std::string sourceName = source_ ? source_->source_name : std::string();
        refreshCameraSliders();
        active_button_ = Qt::NoButton;
        if (obsQtDisplay_ && QWidget::mouseGrabber() == obsQtDisplay_)
            obsQtDisplay_->releaseMouse();
        if(!movement_timer_->isActive())finish_slider_edit(sourceName);
    }

    QRectF getPreviewImageRect() const
    {
        // The plugin's OBSQTDisplay belongs to its Properties dialog, but may
        // contain letterboxing around the actual render target. Compute the
        // centered aspect-fit image rectangle in display-local coordinates.
        const double widgetWidth = std::max(1, obsQtDisplay_ ? obsQtDisplay_->width() : 1);
        const double widgetHeight = std::max(1, obsQtDisplay_ ? obsQtDisplay_->height() : 1);
        const double renderWidth = static_cast<double>(
            std::max<uint32_t>(1u, source_ ? source_->width : 1u));
        const double renderHeight = static_cast<double>(
            std::max<uint32_t>(1u, source_ ? source_->height : 1u));
        const double scale = std::min(widgetWidth / renderWidth,
                                      widgetHeight / renderHeight);
        const double imageWidth = renderWidth * scale;
        const double imageHeight = renderHeight * scale;
        return QRectF((widgetWidth - imageWidth) * 0.5,
                      (widgetHeight - imageHeight) * 0.5,
                      imageWidth, imageHeight);
    }

    QPointF mapToImageCoordinates(const QPointF &previewPosition) const
    {
        const QRectF imageRect = getPreviewImageRect();
        const double imageWidth = static_cast<double>(
            std::max<uint32_t>(1u, source_ ? source_->width : 1u));
        const double imageHeight = static_cast<double>(
            std::max<uint32_t>(1u, source_ ? source_->height : 1u));
        if (imageRect.width() <= 0.0 || imageRect.height() <= 0.0)
            return {};

        return QPointF(
            (previewPosition.x() - imageRect.left()) * imageWidth / imageRect.width(),
            (previewPosition.y() - imageRect.top()) * imageHeight / imageRect.height());
    }

    ModelSource *source_ = nullptr;
    QPointer<QWidget> obsQtDisplay_;
    Qt::MouseButton active_button_ = Qt::NoButton;
    double drag_yaw_ = 0.0;
    double drag_pitch_ = 0.0;
    double drag_pan_x_ = 0.0;
    double drag_pan_y_ = 0.0;
    QPointF last_widget_position_;
};

// OBS recreates the native property widgets after list changes, mode
// switches, and Defaults. Follow the actual scroll-area content, not stale
// children scheduled for deletion. Only decorate new property containers.
class PropertiesAccordionController final : public QObject {
public:
    PropertiesAccordionController(QWidget *dialog,const std::string &name)
        :QObject(dialog),dialog_(dialog),state_(stateFor(name)) {
        setObjectName(QStringLiteral("3dModelPropertiesAccordion"));
        auto *timer=new QTimer(this);
        connect(timer,&QTimer::timeout,this,[this]{refresh();});
        timer->start(100);
        refresh();
    }
private:
    QPointer<QWidget> dialog_;
    QPointer<QWidget> container_;
    std::shared_ptr<properties_ui::AccordionState> state_;
    static std::shared_ptr<properties_ui::AccordionState> stateFor(const std::string &name) {
        // GUI-thread only, separate from source settings and undo history.
        static std::unordered_map<std::string,std::shared_ptr<properties_ui::AccordionState>> states;
        auto &state=states[name];
        if(!state)state=std::make_shared<properties_ui::AccordionState>();
        return state;
    }
    void refresh() {
        if(!dialog_||!dialog_->isVisible())return;
        for(auto *view:dialog_->findChildren<QScrollArea *>()) {
            if(std::strcmp(view->metaObject()->className(),"OBSPropertiesView")!=0)continue;
            QWidget *content=view->widget();
            if(!content||content==container_)return;
            container_=content;
            properties_ui::decorate(content,state_);
            return;
        }
    }
};

class PropertiesVisibilityTracker final : public QObject {
public:
    explicit PropertiesVisibilityTracker(
        std::shared_ptr<std::atomic<bool>> state, QObject *parent = nullptr)
        : QObject(parent), state_(std::move(state)) {}

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Show)
            state_->store(true);
        else if (event->type() == QEvent::Hide || event->type() == QEvent::Close)
            state_->store(false);
        return QObject::eventFilter(watched, event);
    }

private:
    std::shared_ptr<std::atomic<bool>> state_;
};

void install_light_direction_overlay(ModelSource *source)
{
    if (!source || !QApplication::instance()) return;
    QTimer::singleShot(0, QApplication::instance(), [source]() {
        QWidget *dialog = nullptr;
        for (QWidget *candidate : QApplication::topLevelWidgets()) {
            if (std::strcmp(candidate->metaObject()->className(), "OBSBasicProperties") != 0)
                continue;
            if (candidate->windowTitle().contains(
                    QString::fromUtf8(source->source_name.c_str()), Qt::CaseSensitive)) {
                dialog = candidate;
                break;
            }
        }
        if (!dialog) return;
        const auto propertiesOpen = source->properties_open;
        auto *visibilityTracker = dialog->findChild<PropertiesVisibilityTracker *>(
            QStringLiteral("3dModelPropertiesVisibilityTracker"),
            Qt::FindDirectChildrenOnly);
        if (!visibilityTracker) {
            visibilityTracker = new PropertiesVisibilityTracker(propertiesOpen, dialog);
            visibilityTracker->setObjectName(
                QStringLiteral("3dModelPropertiesVisibilityTracker"));
            dialog->installEventFilter(visibilityTracker);
        }
        propertiesOpen->store(dialog->isVisible());
        if(!dialog->findChild<PropertiesAccordionController *>(
            QStringLiteral("3dModelPropertiesAccordion"),Qt::FindDirectChildrenOnly))
            new PropertiesAccordionController(dialog,source->source_name);
        const auto children = dialog->findChildren<QWidget *>();
        for (QWidget *display : children) {
            if (std::strcmp(display->metaObject()->className(), "OBSQTDisplay") != 0)
                continue;
            // Parent the overlay to the ordinary properties dialog, not the
            // native OBSQTDisplay surface. This lets Qt composite its alpha
            // over the live preview instead of showing an opaque black child.
            auto *overlay = dialog->findChild<LightDirectionOverlay *>(
                QStringLiteral("3dModelLightDirectionOverlay"), Qt::FindDirectChildrenOnly);
            if (!overlay) overlay = new LightDirectionOverlay(source, display, dialog);
            const QPoint topRight = display->mapToGlobal(
                QPoint(display->width() - overlay->width() - 8, 8));
            overlay->move(topRight);
            overlay->show();
            overlay->raise();

            auto *modeSwitch=dialog->findChild<NavigationModeOverlay *>(
                QStringLiteral("3dModelNavigationModeOverlay"),Qt::FindDirectChildrenOnly);
            if(!modeSwitch)modeSwitch=new NavigationModeOverlay(source->source,display,dialog);
            modeSwitch->reposition();

            auto *cameraFilter = dialog->findChild<CameraInteractionEventFilter *>(
                QStringLiteral("3dModelCameraInteractionEventFilter"));
            if (!cameraFilter) {
                cameraFilter = new CameraInteractionEventFilter(source, display, dialog);
                display->installEventFilter(cameraFilter);
            }
            return;
        }
    });
}

struct SettingsHistoryEntry {
    std::string source_name;
    std::string before_json;
    std::string after_json;
};

std::mutex history_mutex;
std::vector<SettingsHistoryEntry> undo_history;
std::vector<SettingsHistoryEntry> redo_history;

// Slider edits are held open from mouse-down to mouse-up. The history receives
// exactly one full-state transition when the drag finishes.
std::mutex interaction_mutex;
std::unordered_map<std::string, std::string> active_slider_edits;

// A restore marker survives until source_update consumes it. This deliberately
// does not rely on a thread-local flag around obs_source_update(), because OBS
// may deliver the plugin update callback after that call has returned.
std::mutex restore_mutex;
std::unordered_set<std::string> pending_restore_sources;
std::mutex source_names_mutex;
std::vector<std::string> plugin_source_names;
class UndoRedoEventFilter final : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
};

UndoRedoEventFilter *undo_redo_event_filter = nullptr;

obs_data_t *create_settings_snapshot(obs_data_t *settings)
{
    if (!settings)
        return obs_data_create();

    // obs_data_get_json() serializes user values, not inherited defaults.
    // Undo must store the effective value of every property, otherwise a
    // missing default (for example autorotate_speed_x=1.0) is restored as 0.
    obs_data_t *snapshot = obs_data_create();
    obs_data_t *defaults = obs_data_get_defaults(settings);
    if (defaults) {
        obs_data_apply(snapshot, defaults);
        obs_data_release(defaults);
    }
    obs_data_apply(snapshot, settings);
    return snapshot;
}

std::string serialize_settings(obs_data_t *settings)
{
    obs_data_t *snapshot = create_settings_snapshot(settings);
    const char *json = obs_data_get_json(snapshot);
    const std::string result = json ? json : "{}";
    obs_data_release(snapshot);
    return result;
}

void register_plugin_source(const char *name)
{
    if (!name || !*name) return;
    std::lock_guard<std::mutex> lock(source_names_mutex);
    if (std::find(plugin_source_names.begin(), plugin_source_names.end(), name) == plugin_source_names.end())
        plugin_source_names.emplace_back(name);
}

void unregister_plugin_source(const char *name)
{
    if (!name) return;
    {
        std::lock_guard<std::mutex> lock(source_names_mutex);
        plugin_source_names.erase(std::remove(plugin_source_names.begin(), plugin_source_names.end(), name),
                                  plugin_source_names.end());
    }
    {
        std::lock_guard<std::mutex> lock(history_mutex);
        auto remove_source_entries = [name](std::vector<SettingsHistoryEntry> &history) {
        history.erase(std::remove_if(history.begin(), history.end(),
                                     [name](const SettingsHistoryEntry &entry) {
                                         return entry.source_name == name;
                                     }),
                      history.end());
    };
        remove_source_entries(undo_history);
        remove_source_entries(redo_history);
    }
    {
        std::lock_guard<std::mutex> lock(interaction_mutex);
        active_slider_edits.erase(name);
    }
    {
        std::lock_guard<std::mutex> lock(restore_mutex);
        pending_restore_sources.erase(name);
    }
}

void source_renamed(void *opaque, calldata_t *params)
{
    auto *data = static_cast<ModelSource *>(opaque);
    if (!data || !params) return;
    const char *new_name = calldata_string(params, "new_name");
    if (!new_name || !*new_name || data->source_name == new_name) return;

    const std::string old_name = data->source_name;
    const std::string updated_name = new_name;
    {
        std::lock_guard<std::mutex> lock(source_names_mutex);
        plugin_source_names.erase(std::remove(plugin_source_names.begin(), plugin_source_names.end(), old_name),
                                  plugin_source_names.end());
        plugin_source_names.push_back(updated_name);
    }
    {
        std::lock_guard<std::mutex> lock(history_mutex);
        for (auto &entry : undo_history)
            if (entry.source_name == old_name) entry.source_name = updated_name;
        for (auto &entry : redo_history)
            if (entry.source_name == old_name) entry.source_name = updated_name;
    }
    {
        std::lock_guard<std::mutex> lock(interaction_mutex);
        auto it = active_slider_edits.find(old_name);
        if (it != active_slider_edits.end()) {
            active_slider_edits[updated_name] = std::move(it->second);
            active_slider_edits.erase(it);
        }
    }
    {
        std::lock_guard<std::mutex> lock(restore_mutex);
        if (pending_restore_sources.erase(old_name))
            pending_restore_sources.insert(updated_name);
    }
    data->source_name = updated_name;
}

void record_settings_change(ModelSource *data, obs_data_t *before, obs_data_t *after)
{
    if (!data || !data->source || !before || !after || data->source_name.empty())
        return;

    SettingsHistoryEntry entry;
    entry.source_name = data->source_name;
    entry.before_json = serialize_settings(before);
    entry.after_json = serialize_settings(after);
    if (entry.before_json == entry.after_json)
        return;

    const std::string name = data->source_name;
    std::lock_guard<std::mutex> lock(history_mutex);
    undo_history.push_back(std::move(entry));
    if (undo_history.size() > 1000)
        undo_history.erase(undo_history.begin());

    // A new edit invalidates only this source's redo branch.
    redo_history.erase(std::remove_if(redo_history.begin(), redo_history.end(),
                                      [&name](const SettingsHistoryEntry &item) {
                                          return item.source_name == name;
                                      }),
                       redo_history.end());

}

bool slider_edit_active(const std::string &source_name)
{
    std::lock_guard<std::mutex> lock(interaction_mutex);
    return active_slider_edits.find(source_name) != active_slider_edits.end();
}

void begin_slider_edit(const std::string &source_name)
{
    if (source_name.empty())
        return;
    obs_source_t *source = obs_get_source_by_name(source_name.c_str());
    if (!source)
        return;
    obs_data_t *settings = obs_source_get_settings(source);
    const std::string before = serialize_settings(settings);
    if (settings)
        obs_data_release(settings);
    obs_source_release(source);

    std::lock_guard<std::mutex> lock(interaction_mutex);
    active_slider_edits.emplace(source_name, before);
}

void finish_slider_edit(const std::string &source_name)
{
    if (source_name.empty())
        return;
    std::string before;
    {
        std::lock_guard<std::mutex> lock(interaction_mutex);
        auto it = active_slider_edits.find(source_name);
        if (it == active_slider_edits.end())
            return;
        before = std::move(it->second);
        active_slider_edits.erase(it);
    }

    obs_source_t *source = obs_get_source_by_name(source_name.c_str());
    if (!source)
        return;
    obs_data_t *settings = obs_source_get_settings(source);
    const std::string after = serialize_settings(settings);
    if (settings)
        obs_data_release(settings);
    obs_source_release(source);

    if (before == after)
        return;

    SettingsHistoryEntry entry;
    entry.source_name = source_name;
    entry.before_json = std::move(before);
    entry.after_json = after;
    std::lock_guard<std::mutex> lock(history_mutex);
    undo_history.push_back(std::move(entry));
    if (undo_history.size() > 1000)
        undo_history.erase(undo_history.begin());
    redo_history.erase(std::remove_if(redo_history.begin(), redo_history.end(),
                                      [&source_name](const SettingsHistoryEntry &item) {
                                          return item.source_name == source_name;
                                      }),
                       redo_history.end());

}

void mark_pending_restore(const std::string &source_name)
{
    std::lock_guard<std::mutex> lock(restore_mutex);
    pending_restore_sources.insert(source_name);
}

bool consume_pending_restore(const std::string &source_name)
{
    std::lock_guard<std::mutex> lock(restore_mutex);
    return pending_restore_sources.erase(source_name) != 0;
}

bool apply_history_entry(const SettingsHistoryEntry &entry, bool use_after)
{
    obs_source_t *source = obs_get_source_by_name(entry.source_name.c_str());
    if (!source) return false;
    const std::string &json = use_after ? entry.after_json : entry.before_json;
    obs_data_t *settings = obs_data_create_from_json(json.c_str());
    if (!settings) {
        obs_source_release(source);
        return false;
    }
    mark_pending_restore(entry.source_name);
    obs_source_update(source, settings);
    obs_data_release(settings);
    obs_source_release(source);
    return true;
}

void perform_history_step(const std::string &source_name, bool redo)
{
    SettingsHistoryEntry entry;
    {
        std::lock_guard<std::mutex> lock(history_mutex);
        auto &from = redo ? redo_history : undo_history;
        auto it = std::find_if(from.rbegin(), from.rend(),
                               [&source_name](const SettingsHistoryEntry &item) {
                                   return item.source_name == source_name;
                               });
        if (it == from.rend()) return;
        auto forward = std::prev(it.base());
        entry = std::move(*forward);
        from.erase(forward);
    }

    if (!apply_history_entry(entry, redo)) {
        std::lock_guard<std::mutex> lock(history_mutex);
        (redo ? redo_history : undo_history).push_back(std::move(entry));
        return;
    }

    std::lock_guard<std::mutex> lock(history_mutex);
    (redo ? undo_history : redo_history).push_back(std::move(entry));
}

std::string plugin_properties_source_for_window(QWidget *widget)
{
    if (!widget)
        return {};

    QWidget *dialog = widget->window();
    if (!dialog || std::strcmp(dialog->metaObject()->className(), "OBSBasicProperties") != 0)
        return {};

    const QString title = dialog->windowTitle();
    std::lock_guard<std::mutex> lock(source_names_mutex);
    for (const auto &name : plugin_source_names) {
        if (name.empty())
            continue;

        // OBS encloses the source name in single quotes in this dialog title.
        // Match the complete quoted name: an instance named "Model 2" must
        // never be mistaken for another instance named "Model".
        const QString quoted_name = QStringLiteral("'") +
                                    QString::fromUtf8(name.c_str()) +
                                    QStringLiteral("'");
        if (title.contains(quoted_name, Qt::CaseSensitive))
            return name;
    }
    return {};
}

std::string active_plugin_properties_source(QWidget *focus)
{
    // RefreshProperties() destroys the focused control. After that, focus may
    // temporarily be on OBSBasicProperties itself rather than inside the
    // OBSPropertiesView subtree. Route shortcuts by the active properties
    // dialog, not by the lifetime of an individual child widget.
    QWidget *active_window = QApplication::activeWindow();
    if (active_window)
        return plugin_properties_source_for_window(active_window);

    return plugin_properties_source_for_window(focus);
}

bool is_obs_properties_slider(QObject *object)
{
    if (!object)
        return false;

    // OBS 28 uses QSlider for integer sliders and its private DoubleSlider
    // widget for floating-point sliders.
    return qobject_cast<QSlider *>(object) != nullptr ||
           std::strcmp(object->metaObject()->className(), "DoubleSlider") == 0;
}

bool UndoRedoEventFilter::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::MouseButtonPress ||
        event->type() == QEvent::MouseButtonRelease) {
        if (is_obs_properties_slider(watched)) {
            QWidget *slider = qobject_cast<QWidget *>(watched);
            const std::string source_name = plugin_properties_source_for_window(slider);
            if (!source_name.empty()) {
                if (event->type() == QEvent::MouseButtonPress)
                    begin_slider_edit(source_name);
                else
                    finish_slider_edit(source_name);
            }
        }
        return QObject::eventFilter(watched, event);
    }

    if (event->type() != QEvent::KeyPress)
        return QObject::eventFilter(watched, event);

    auto *key_event = static_cast<QKeyEvent *>(event);
    if (key_event->isAutoRepeat())
        return QObject::eventFilter(watched, event);

    const Qt::KeyboardModifiers modifiers = key_event->modifiers();
    if (!(modifiers & Qt::ControlModifier) ||
        (modifiers & (Qt::AltModifier | Qt::MetaModifier)))
        return QObject::eventFilter(watched, event);

    const bool shift = (modifiers & Qt::ShiftModifier) != 0;
    const int key = key_event->key();
    const bool undo = key == Qt::Key_Z && !shift;
    const bool redo = (key == Qt::Key_Z && shift) || (key == Qt::Key_Y && !shift);
    if (!undo && !redo)
        return QObject::eventFilter(watched, event);

    QWidget *focus = QApplication::focusWidget();
    QWidget *window = focus ? focus->window() : nullptr;
    const std::string source_name = active_plugin_properties_source(focus);


    if (source_name.empty())
        return QObject::eventFilter(watched, event);

    size_t undo_before = 0, redo_before = 0;
    {
        std::lock_guard<std::mutex> lock(history_mutex);
        undo_before = static_cast<size_t>(std::count_if(undo_history.begin(), undo_history.end(),
            [&source_name](const SettingsHistoryEntry &item) { return item.source_name == source_name; }));
        redo_before = static_cast<size_t>(std::count_if(redo_history.begin(), redo_history.end(),
            [&source_name](const SettingsHistoryEntry &item) { return item.source_name == source_name; }));
    }
    perform_history_step(source_name, redo);
    size_t undo_after = 0, redo_after = 0;
    {
        std::lock_guard<std::mutex> lock(history_mutex);
        undo_after = static_cast<size_t>(std::count_if(undo_history.begin(), undo_history.end(),
            [&source_name](const SettingsHistoryEntry &item) { return item.source_name == source_name; }));
        redo_after = static_cast<size_t>(std::count_if(redo_history.begin(), redo_history.end(),
            [&source_name](const SettingsHistoryEntry &item) { return item.source_name == source_name; }));
    }


    // obs_source_update() changes the shared OBS settings object, but existing
    // OBSPropertiesView widgets are not data-bound. Rebuild the visible controls
    // after every successful history step. Do not walk up from focus here:
    // RefreshProperties() destroys the focused control, so subsequent Undo
    // presses may leave focus outside the OBSPropertiesView subtree.
    if (undo_after != undo_before || redo_after != redo_before) {
        QWidget *dialog = QApplication::activeWindow();
        bool refresh_scheduled = false;
        if (dialog &&
            std::strcmp(dialog->metaObject()->className(), "OBSBasicProperties") == 0) {
            const auto views = dialog->findChildren<QWidget *>();
            for (QWidget *widget : views) {
                if (std::strcmp(widget->metaObject()->className(), "OBSPropertiesView") == 0) {
                    refresh_scheduled =
                        QMetaObject::invokeMethod(widget, "RefreshProperties", Qt::QueuedConnection);
                    break;
                }
            }
        }

    }

    return true; // Consume only Ctrl+Z / Ctrl+Y while our properties view has focus.
}

void install_plugin_undo_redo_filter()
{
    if (undo_redo_event_filter || !QApplication::instance())
        return;

    undo_redo_event_filter = new UndoRedoEventFilter(QApplication::instance());
    QApplication::instance()->installEventFilter(undo_redo_event_filter);

}

void remove_plugin_undo_redo_filter()
{
    if (!undo_redo_event_filter)
        return;

    if (QApplication::instance())
        QApplication::instance()->removeEventFilter(undo_redo_event_filter);
    delete undo_redo_event_filter;
    undo_redo_event_filter = nullptr;
}

const char *source_name(void *) { return "3D Model"; }

view_pose::Pose current_view_pose(const ModelSource *data)
{
    view_pose::Pose p;
    p.orientation = {data->orientation.w, data->orientation.x,
                    data->orientation.y, data->orientation.z};
    p.has_rotation_controls=true;
    for (int i = 0; i < 3; ++i) {
        p.position[i]=data->position[i];
        p.rotation_controls[i]=data->rotation[i];
    }
    p.pan[0] = data->camera_pan_x; p.pan[1] = data->camera_pan_y;
    p.zoom = data->camera_zoom;
    p.orbit[0] = data->camera_orbit_x; p.orbit[1] = data->camera_orbit_y;
    p.height = data->camera_height; p.tilt = data->camera_tilt; p.fov = data->camera_fov;
    p.navigation_mode=data->navigation_mode;
    p.walk=data->walk;
    return p;
}

void apply_view_pose(ModelSource *data, const view_pose::Pose &p)
{
    data->orientation = normalize_quaternion({p.orientation.w, p.orientation.x,
                                               p.orientation.y, p.orientation.z});
    for (int i = 0; i < 3; ++i) {
        data->position[i]=static_cast<float>(p.position[i]);
        if(p.has_rotation_controls) {
            // Saved relative slider readouts, not Euler rotations.
            data->rotation[i]=static_cast<float>(p.rotation_controls[i]);
        }
    }
    data->camera_pan_x = static_cast<float>(p.pan[0]);
    data->camera_pan_y = static_cast<float>(p.pan[1]);
    data->camera_zoom = static_cast<float>(p.zoom);
    data->camera_orbit_x = static_cast<float>(p.orbit[0]);
    data->camera_orbit_y = static_cast<float>(p.orbit[1]);
    data->camera_height = static_cast<float>(p.height);
    data->camera_tilt = static_cast<float>(p.tilt);
    data->camera_fov = static_cast<float>(p.fov);
    data->navigation_mode=p.navigation_mode;
    if(p.navigation_mode==1) data->walk=walk_camera::sanitized(p.walk);
}

view_pose::Pose read_view_slot(obs_data_t *settings, int slot)
{
    const std::string prefix = "view" + std::to_string(slot + 1) + "_";
    auto number = [settings, &prefix](const char *key) {
        return obs_data_get_double(settings, (prefix + key).c_str());
    };
    view_pose::Pose p;
    p.orientation = {number("qw"), number("qx"), number("qy"), number("qz")};
    p.position[0] = number("px"); p.position[1] = number("py"); p.position[2] = number("pz");
    p.has_rotation_controls=obs_data_has_user_value(settings,(prefix+"rx_control").c_str())&&
        obs_data_has_user_value(settings,(prefix+"ry_control").c_str())&&
        obs_data_has_user_value(settings,(prefix+"rz_control").c_str());
    p.rotation_controls[0]=number("rx_control");p.rotation_controls[1]=number("ry_control");p.rotation_controls[2]=number("rz_control");
    p.pan[0] = number("panx"); p.pan[1] = number("pany");
    p.zoom = number("zoom"); p.orbit[0] = number("orbitx"); p.orbit[1] = number("orbity");
    p.height = number("height"); p.tilt = number("tilt"); p.fov = number("fov");
    p.navigation_mode=number("navigation_mode")==1.0?1:0;
    if(p.navigation_mode==1) {
        p.walk.position={{number("walk_x"),number("walk_y"),number("walk_z")}};
        p.walk.yaw=number("walk_yaw");p.walk.pitch=number("walk_pitch");p.walk.fov=number("walk_fov");
        p.walk.zoom=number("walk_zoom"); // legacy saved views have zero; sanitized to 1x
        p.walk.focus=number("walk_dolly_focus"); // legacy slots default to 0.5
        p.walk=walk_camera::sanitized(p.walk);
    }
    return p;
}

void write_view_slot(obs_data_t *settings, int slot, const view_pose::Pose &p)
{
    const std::string prefix = "view" + std::to_string(slot + 1) + "_";
    auto put = [settings, &prefix](const char *key, double value) {
        obs_data_set_double(settings, (prefix + key).c_str(), value);
    };
    put("qw", p.orientation.w); put("qx", p.orientation.x);
    put("qy", p.orientation.y); put("qz", p.orientation.z);
    put("px", p.position[0]); put("py", p.position[1]); put("pz", p.position[2]);
    if(p.has_rotation_controls) {
        put("rx_control",p.rotation_controls[0]);put("ry_control",p.rotation_controls[1]);put("rz_control",p.rotation_controls[2]);
    }
    put("panx", p.pan[0]); put("pany", p.pan[1]); put("zoom", p.zoom);
    put("orbitx", p.orbit[0]); put("orbity", p.orbit[1]);
    put("height", p.height); put("tilt", p.tilt); put("fov", p.fov);
    put("navigation_mode",p.navigation_mode);
    put("walk_x",p.walk.position[0]);put("walk_y",p.walk.position[1]);put("walk_z",p.walk.position[2]);
    put("walk_yaw",p.walk.yaw);put("walk_pitch",p.walk.pitch);put("walk_fov",p.walk.fov);
    put("walk_zoom",p.walk.zoom);
    put("walk_dolly_focus",p.walk.focus);
    obs_data_set_bool(settings, (prefix + "valid").c_str(), true);
}

bool save_view_clicked(obs_properties_t *, obs_property_t *, void *opaque)
{
    auto *context = static_cast<ModelSource::ViewHotkeyContext *>(opaque);
    if (!context || !context->source || !context->source->source) return false;
    obs_data_t *settings = obs_source_get_settings(context->source->source);
    write_view_slot(settings, context->slot, current_view_pose(context->source));
    obs_source_update(context->source->source, settings);
    obs_data_release(settings);
    return false;
}

void view_hotkey(void *opaque, obs_hotkey_id, obs_hotkey_t *, bool pressed);

bool recall_view_clicked(obs_properties_t *, obs_property_t *, void *opaque)
{
    // Use the same atomic queue as OBS hotkeys. source_render consumes the
    // request and starts the existing smooth transition from the live pose.
    view_hotkey(opaque, OBS_INVALID_HOTKEY_ID, nullptr, true);
    return false;
}

void view_hotkey(void *opaque, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
    auto *context = static_cast<ModelSource::ViewHotkeyContext *>(opaque);
    if (!pressed || !context || !context->source || !context->source->source) return;
    // OBS's hotkey callback can be on another thread. Consume the request in
    // source_render, where the current interpolated pose is authoritative.
    context->source->pending_view_slot.store(context->slot);
}

void persist_current_view(ModelSource *data)
{
    obs_data_t *settings = obs_source_get_settings(data->source);
    if (!settings) return;
    const auto target = current_view_pose(data);
    obs_data_set_double(settings, "position_x", target.position[0]);
    obs_data_set_double(settings, "position_y", target.position[1]);
    obs_data_set_double(settings, "position_z", target.position[2]);
    obs_data_set_double(settings, "orientation_w", target.orientation.w);
    obs_data_set_double(settings, "orientation_x", target.orientation.x);
    obs_data_set_double(settings, "orientation_y", target.orientation.y);
    obs_data_set_double(settings, "orientation_z", target.orientation.z);
    // Synchronize the relative controls and their quaternion baseline together.
    // Never derive Euler angles or change the proven rotation math.
    obs_data_set_double(settings,"rotation_x",target.rotation_controls[0]);
    obs_data_set_double(settings,"rotation_y",target.rotation_controls[1]);
    obs_data_set_double(settings,"rotation_z",target.rotation_controls[2]);
    for(int i=0;i<3;++i)data->settings_rotation[i]=static_cast<float>(target.rotation_controls[i]);
    data->settings_orientation=data->orientation;
    obs_data_set_double(settings, "camera_pan_x", target.pan[0]);
    obs_data_set_double(settings, "camera_pan_y", target.pan[1]);
    obs_data_set_double(settings, "camera_zoom", target.zoom);
    obs_data_set_double(settings, "camera_orbit_x", target.orbit[0]);
    obs_data_set_double(settings, "camera_orbit_y", target.orbit[1]);
    obs_data_set_double(settings, "camera_height", target.height);
    obs_data_set_double(settings, "camera_tilt", target.tilt);
    obs_data_set_double(settings, "camera_fov", target.fov);
    obs_data_set_int(settings,"navigation_mode",target.navigation_mode);
    if(target.navigation_mode==1)write_walk_settings(settings,target.walk);
    // This is the source's retained settings object. Don't schedule a
    // deferred source_update that would cancel or jump a camera flight.
    obs_data_release(settings);
    data->walk_focus_valid=false;
    data->camera_ui_revision->fetch_add(1,std::memory_order_release);
}

void autorotate_hotkey(void *opaque, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
    if (!pressed || !opaque) return;
    auto *context = static_cast<ModelSource::HotkeyContext *>(opaque);
    ModelSource *data = context->source;
    const int axis = context->axis;
    const bool enabled = !data->autorotate_enabled[axis].load();
    data->autorotate_enabled[axis].store(enabled);

    // Keep the checkbox in the source properties synchronized with the hotkey.
    obs_data_t *settings = obs_source_get_settings(data->source);
    if (settings) {
        const char *keys[] = {"autorotate_x", "autorotate_y", "autorotate_z"};
        const char *rotation_keys[] = {"rotation_x", "rotation_y", "rotation_z"};
        obs_data_set_bool(settings, keys[axis], enabled);
        obs_data_set_double(settings, rotation_keys[axis], data->rotation[axis]);
        obs_source_update(data->source, settings);
        obs_data_release(settings);
    }
    const char *axis_names[] = {"X", "Y", "Z"};

}

void release_render_materials(ModelSource *data)
{
    if(data->model_color_cache) {
        gs_texrender_destroy(data->model_color_cache);
        data->model_color_cache=nullptr;
    }
    if(data->model_depth_cache) {
        gs_texrender_destroy(data->model_depth_cache);
        data->model_depth_cache=nullptr;
    }
    data->model_cache_valid=false;
    data->model_cache_failed=false;
    if(data->reflection_probe_target) {
        gs_texrender_destroy(data->reflection_probe_target);
        data->reflection_probe_target=nullptr;
    }
    if(data->reflection_probe_filtered) {
        gs_texrender_destroy(data->reflection_probe_filtered);
        data->reflection_probe_filtered=nullptr;
    }
    data->reflection_probe_valid=false;
    data->reflection_probe_attempted=false;
    for (auto &material : data->render_materials) {
        if (material.vertex_buffer) gs_vertexbuffer_destroy(material.vertex_buffer);
        if (material.material.gltf_alpha_mode==0) {
            if (material.texture) gs_texture_destroy(material.texture);
            if (material.normal_texture) gs_texture_destroy(material.normal_texture);
            if (material.metallic_texture) gs_texture_destroy(material.metallic_texture);
            if (material.roughness_texture) gs_texture_destroy(material.roughness_texture);
            if (material.emissive_texture) gs_texture_destroy(material.emissive_texture);
        }
    }
    data->render_materials.clear();
    for(auto *t:data->glb_owned_textures) gs_texture_destroy(t);
    data->glb_owned_textures.clear();
}

void release_gpu(ModelSource *data)
{
    if (!data) return;
    release_render_materials(data);
    if (data->fallback_texture) { gs_texture_destroy(data->fallback_texture); data->fallback_texture = nullptr; }
    if (data->environment_texture) { gs_texture_destroy(data->environment_texture); data->environment_texture = nullptr; }
    if (data->target) {
        gs_texrender_destroy(data->target);
        data->target = nullptr;
    }
    for (const auto &entry : data->scene_targets)
        if (entry.second) gs_texrender_destroy(entry.second);
    data->scene_targets.clear();
    if (data->scene_plane_vertices) {
        gs_vertexbuffer_destroy(data->scene_plane_vertices);
        data->scene_plane_vertices = nullptr;
    }
    if (data->readback) {
        gs_stagesurface_destroy(data->readback);
        data->readback = nullptr;
    }
    if (data->effect) {
        gs_effect_destroy(data->effect);
        data->effect = nullptr;
    }
    data->vertex_count = 0;
}

// Decode GLB image buffers directly, no temporary files. Metallic/roughness
// use blue/green channels in glTF; split them into the existing scalar maps.
gs_texture_t *upload_glb_image(const obj::Mesh &mesh, int index, int scalar_channel=-1,
                               float factor=1.0f, bool normal=false, bool require_alpha=false,
                               QImage *diagnostic_image=nullptr)
{
    if(index<0||static_cast<size_t>(index)>=mesh.embedded_images.size()) return nullptr;
    const auto &bytes=mesh.embedded_images[static_cast<size_t>(index)];
    if(bytes.empty())return nullptr;
    if(!std::isfinite(factor))factor=1.0f;
    factor=std::clamp(factor,0.0f,100.0f);
    QByteArray encoded=QByteArray::fromRawData(reinterpret_cast<const char*>(bytes.data()),
                                               static_cast<qsizetype>(bytes.size()));
    QBuffer buffer(&encoded);
    if(!buffer.open(QIODevice::ReadOnly))return nullptr;
    QImageReader reader(&buffer);
    const QSize size=reader.size();
    if(!size.isValid()||size.width()>8192||size.height()>8192) {
        blog(LOG_WARNING,"[3D Model] Embedded GLB image %d exceeds supported dimensions or is invalid",index);
        return nullptr;
    }
    QImage decoded=reader.read();
    if(require_alpha && !decoded.hasAlphaChannel()) {
        blog(LOG_WARNING,"[3D Model] Unreal lightmap image %d has no alpha channel; use PNG export",index);
        return nullptr;
    }
    QImage image=decoded.convertToFormat(QImage::Format_RGBA8888);
    if(image.isNull()) {
        blog(LOG_WARNING,"[3D Model] Embedded GLB image %d could not be decoded",index);
        return nullptr;
    }
    if(scalar_channel>=0||normal)for(int y=0;y<image.height();++y) {
        auto *row=image.scanLine(y);
        for(int x=0;x<image.width();++x) {
            auto *p=row+4*x;
            if(scalar_channel>=0) {
                const auto v=static_cast<uint8_t>(std::lround(std::clamp(p[scalar_channel]*factor,0.0f,255.0f)));
                p[0]=p[1]=p[2]=v;p[3]=255;
            } else if(normal) {
                float nx=(p[0]/127.5f-1.0f)*factor,ny=(p[1]/127.5f-1.0f)*factor,nz=p[2]/127.5f-1.0f;
                const float len=std::sqrt(nx*nx+ny*ny+nz*nz);
                if(len>1e-8f) {nx/=len;ny/=len;nz/=len;}
                p[0]=static_cast<uint8_t>(std::lround(std::clamp(nx*127.5f+127.5f,0.0f,255.0f)));
                p[1]=static_cast<uint8_t>(std::lround(std::clamp(ny*127.5f+127.5f,0.0f,255.0f)));
                p[2]=static_cast<uint8_t>(std::lround(std::clamp(nz*127.5f+127.5f,0.0f,255.0f)));
                p[3]=255;
            }
        }
    }
    const uint8_t *pixels[]={image.constBits()};
    auto *texture=gs_texture_create(static_cast<uint32_t>(image.width()),static_cast<uint32_t>(image.height()),
                                    GS_RGBA,1,pixels,0);
    if(!texture)blog(LOG_WARNING,"[3D Model] Embedded GLB image %d GPU upload failed",index);
    if(require_alpha) {
        blog(LOG_INFO,"[3D Model][LM] atlas image=%d decoded=%dx%d alpha=%d GPU=%s",
             index,image.width(),image.height(),int(decoded.hasAlphaChannel()),texture?"OK":"FAILED");
        if(diagnostic_image) *diagnostic_image=image;
    }
    return texture;
}

// Only on model upload: sample real triangle centroids from each baked batch.
// This is a CPU reference, not a GPU readback; it does not change rendering.
void log_baked_batch(const obj::Submesh &sub,const obj::Material &mat,const QImage *atlas,bool gpu_ok)
{
    const auto &lm=sub.lightmap;
    if(lm.image<0) {
        blog(LOG_INFO,"[3D Model][LM] no map material='%s' triangles=%zu illum=%d alpha=%d baseImage=%d mode=%s",
             mat.name.c_str(),sub.vertices.size()/3,mat.illumination_model,mat.gltf_alpha_mode,
             mat.base_image,mat.illumination_model==0?"unlit":"fallback");
        return;
    }
    const auto &a=lm.diagnostic_atlas;
    const auto &s=lm.scale;
    const auto &d=lm.add;
    std::array<double,2> lo{{1e30,1e30}},hi{{-1e30,-1e30}};
    for(const auto &v:sub.vertices) for(size_t c=0;c<2;++c) {
        lo[c]=std::min(lo[c],static_cast<double>(v.lightmap_uv[c]));
        hi[c]=std::max(hi[c],static_cast<double>(v.lightmap_uv[c]));
    }
    blog(LOG_INFO,"[3D Model][LM] mapping=%d node='%s' material='%s' triangles=%zu image=%d TEXCOORD_%d GPU=%s",
         lm.diagnostic_index,lm.diagnostic_node.c_str(),mat.name.c_str(),sub.vertices.size()/3,lm.image,
         lm.diagnostic_texcoord,gpu_ok?"OK":"FAILED");
    blog(LOG_INFO,"[3D Model][LM] map=%d atlasScaleBias=(%.6f %.6f %.6f %.6f) UV=(%.6f %.6f)..(%.6f %.6f) scale=(%.6f %.6f %.6f %.6f) add=(%.6f %.6f %.6f %.6f)",
         lm.diagnostic_index,a[0],a[1],a[2],a[3],lo[0],lo[1],hi[0],hi[1],s[0],s[1],s[2],s[3],d[0],d[1],d[2],d[3]);
    if(lm.has_directionality)
        blog(LOG_INFO,"[3D Model][LM] map=%d directional HQ coefficients present; CPU reference below uses original mesh normals (no normal map)",lm.diagnostic_index);
    if(lo[0]<-0.001||hi[0]>1.001||lo[1]<-0.001||hi[1]>0.501)
        blog(LOG_WARNING,"[3D Model][LM] map=%d UV exceeds upper-half HQ atlas bounds",lm.diagnostic_index);
    if(!atlas||atlas->isNull()||atlas->height()<2||atlas->height()%2) {
        blog(LOG_WARNING,"[3D Model][LM] map=%d missing or invalid two-half atlas",lm.diagnostic_index);
        return;
    }
    double minimum=std::numeric_limits<double>::infinity(),maximum=0,sum=0;
    std::array<double,3> rgb_sum{};
    double alpha_min=1,alpha_max=0,res_min=1,res_max=0;
    size_t sampled=0,clipped=0,near_zero=0;
    const size_t triangles=sub.vertices.size()/3,stride=std::max<size_t>(1,(triangles+255)/256);
    for(size_t t=0;t<triangles;t+=stride) {
        const auto &v0=sub.vertices[t*3].lightmap_uv;
        const auto &v1=sub.vertices[t*3+1].lightmap_uv;
        const auto &v2=sub.vertices[t*3+2].lightmap_uv;
        const double u=(v0[0]+v1[0]+v2[0])/3.0,v=(v0[1]+v1[1]+v2[1])/3.0;
        if(u<0||u>=1||v<0||v>=0.5) {++clipped;continue;}
        const int x=std::clamp(static_cast<int>(u*atlas->width()),0,atlas->width()-1);
        const int y=std::clamp(static_cast<int>(v*atlas->height()),0,atlas->height()/2-1);
        const auto *p=atlas->constScanLine(y)+4*x;
        const auto *q=atlas->constScanLine(y+atlas->height()/2)+4*x;
        const std::array<double,4> coeff{{p[0]/255.0,p[1]/255.0,p[2]/255.0,p[3]/255.0}};
        const double residual=q[3]/255.0;
        double directionality=0.6;
        if(lm.has_directionality) {
            const std::array<double,4> second{{q[0]/255.0,q[1]/255.0,q[2]/255.0,q[3]/255.0}};
            std::array<double,3> normal{};
            for(size_t c=0;c<3;++c)
                for(size_t k=0;k<3;++k) normal[c]+=sub.vertices[t*3+k].normal[c];
            directionality=lightmap_diag::directional_factor(second,lm.directionality_scale,lm.directionality_add,normal);
        }
        const auto rgb=lightmap_diag::decode(coeff,residual,s,d,directionality);
        const double l=lightmap_diag::luminance(rgb);
        minimum=std::min(minimum,l);maximum=std::max(maximum,l);sum+=l;
        for(size_t c=0;c<3;++c)rgb_sum[c]+=rgb[c];
        alpha_min=std::min(alpha_min,coeff[3]);alpha_max=std::max(alpha_max,coeff[3]);
        res_min=std::min(res_min,residual);res_max=std::max(res_max,residual);
        if(l<0.001)++near_zero;
        ++sampled;
    }
    const double n=static_cast<double>(std::max<size_t>(1,sampled));
    blog(LOG_INFO,"[3D Model][LM] map=%d CPU-nearest irradiance@1x min/mean/max=%.6f/%.6f/%.6f RGBmean=(%.6f %.6f %.6f) alpha=%.4f..%.4f residual=%.4f..%.4f samples=%zu nearZero=%zu invalid=%zu baseRGB=(%.3f %.3f %.3f) baseImage=%d",
         lm.diagnostic_index,sampled?minimum:0.0,sum/n,maximum,rgb_sum[0]/n,rgb_sum[1]/n,rgb_sum[2]/n,
         alpha_min,alpha_max,res_min,res_max,sampled,near_zero,clipped,mat.diffuse[0],mat.diffuse[1],mat.diffuse[2],mat.base_image);
}

bool upload_mesh(ModelSource *data)
{
    if (!data || data->mesh.vertices.empty()) {
        
        return false;
    }
    

    const uint8_t white_pixel[4] = {255, 255, 255, 255};
    const uint8_t *white_data[1] = {white_pixel};
    data->fallback_texture = gs_texture_create(1, 1, GS_RGBA, 1, white_data, 0);
    if (!data->fallback_texture) {
        
        return false;
    }

    auto find_material = [&](const std::string &name) -> obj::Material {
        for (const auto &m : data->mesh.materials)
            if (m.name == name) return m;
        obj::Material fallback;
        fallback.name = name.empty() ? "(default)" : name;
        return fallback;
    };

    // Cache per original material channel and per atlas. Splitting a material
    // into many lightmapped objects must not duplicate its textures in VRAM.
    std::unordered_map<std::string,gs_texture_t *> material_cache;
    std::unordered_map<int,gs_texture_t *> atlas_cache;
    std::unordered_map<int,QImage> diagnostic_atlases;
    size_t logged_batches=0, skipped_batches=0;
    auto cached_material=[&](const std::string &key,auto upload) {
        auto [it,inserted]=material_cache.emplace(key,nullptr);
        if(inserted) {
            it->second=upload();
            if(it->second) data->glb_owned_textures.push_back(it->second);
        }
        return it->second;
    };
    auto cached_atlas=[&](int image) {
        if(image<0) return static_cast<gs_texture_t *>(nullptr);
        auto [it,inserted]=atlas_cache.emplace(image,nullptr);
        if(inserted) {
            it->second=upload_glb_image(data->mesh,image,-1,1.0f,false,true,&diagnostic_atlases[image]);
            if(it->second) data->glb_owned_textures.push_back(it->second);
        }
        return it->second;
    };
    for (const auto &submesh : data->mesh.submeshes) {
        if (submesh.vertices.empty()) continue;
        ModelSource::RenderMaterial item;
        item.material = find_material(submesh.material_name);
        item.lightmap = submesh.lightmap;
        item.vertex_count = static_cast<uint32_t>(submesh.vertices.size());

        


        gs_vb_data *vb = gs_vbdata_create();
        const size_t count = submesh.vertices.size();
        vb->num = count;
        vb->points = static_cast<vec3 *>(bzalloc(sizeof(vec3) * count));
        vb->normals = static_cast<vec3 *>(bzalloc(sizeof(vec3) * count));
        vb->num_tex = 2;
        vb->tvarray = static_cast<gs_tvertarray *>(bzalloc(sizeof(gs_tvertarray)*2));
        vb->tvarray[0].width = 2;
        vb->tvarray[0].array = bzalloc(sizeof(vec2) * count);
        auto *uv = static_cast<vec2 *>(vb->tvarray[0].array);
        vb->tvarray[1].width = 2;
        vb->tvarray[1].array = bzalloc(sizeof(vec2) * count);
        auto *lightmap_uv = static_cast<vec2 *>(vb->tvarray[1].array);
        for (size_t i = 0; i < count; ++i) {
            const auto &v = submesh.vertices[i];
            vec3_set(&vb->points[i], v.position[0], v.position[1], v.position[2]);
            vec3_set(&vb->normals[i], v.normal[0], v.normal[1], v.normal[2]);
            vec2_set(&uv[i], v.uv[0], v.uv[1]);
            vec2_set(&lightmap_uv[i], v.lightmap_uv[0], v.lightmap_uv[1]);
        }
        item.vertex_buffer = gs_vertexbuffer_create(vb, GS_DUP_BUFFER);
        gs_vbdata_destroy(vb);
        if (!item.vertex_buffer) {
            
            release_render_materials(data);
            gs_texture_destroy(data->fallback_texture);
            data->fallback_texture = nullptr;
            return false;
        }

        if (!item.material.normal_map.empty()) item.normal_texture = gs_texture_create_from_file(item.material.normal_map.c_str());
        if (!item.material.diffuse_map.empty()) {

            item.texture = gs_texture_create_from_file(item.material.diffuse_map.c_str());
            if (!item.texture) {

            } else {

            }
        } else {

        }
        auto load_scalar_map = [&](const std::string &path, const char *label) -> gs_texture_t * {
            if (path.empty()) {

                return nullptr;
            }

            gs_texture_t *map = gs_texture_create_from_file(path.c_str());
            if (map) {

            } else {

            }
            return map;
        };
        item.metallic_texture = load_scalar_map(item.material.metallic_map, "Metallic");
        item.roughness_texture = load_scalar_map(item.material.roughness_map, "Roughness");
        if(item.material.gltf_alpha_mode!=0) {
            const auto &key=item.material.name;
            item.texture=cached_material(key+"/base",[&]{return upload_glb_image(data->mesh,item.material.base_image);});
            item.normal_texture=cached_material(key+"/normal",[&]{return upload_glb_image(data->mesh,item.material.normal_image,-1,item.material.normal_scale,true);});
            item.metallic_texture=cached_material(key+"/metallic",[&]{return upload_glb_image(data->mesh,item.material.metallic_roughness_image,2,item.material.metallic);});
            item.roughness_texture=cached_material(key+"/roughness",[&]{return upload_glb_image(data->mesh,item.material.metallic_roughness_image,1,item.material.roughness);});
            item.emissive_texture=cached_material(key+"/emissive",[&]{return upload_glb_image(data->mesh,item.material.emissive_image);});
            item.occlusion_texture=cached_material(key+"/occlusion",[&]{return upload_glb_image(data->mesh,item.material.occlusion_image);});
            item.lightmap_texture=cached_atlas(item.lightmap.image);
            if(logged_batches<512) {
                const auto it=diagnostic_atlases.find(item.lightmap.image);
                log_baked_batch(submesh,item.material,it==diagnostic_atlases.end()?nullptr:&it->second,item.lightmap_texture!=nullptr);
                ++logged_batches;
            } else ++skipped_batches;
        }

        
        data->render_materials.push_back(std::move(item));
    }
    data->vertex_count = 0;
    for (const auto &m : data->render_materials) data->vertex_count += m.vertex_count;
    if(logged_batches||skipped_batches) {
        size_t mapped=0,batches=0,atlases=0,unlit=0;
        for(const auto &m:data->render_materials) {
            if(m.lightmap.image>=0) ++mapped;
            if(m.lightmap_texture) ++batches;
            if(m.material.illumination_model==0) ++unlit;
        }
        for(const auto &entry:atlas_cache) if(entry.second) ++atlases;
        blog(LOG_INFO,"[3D Model] Unreal baked lighting: %zu draw batches, %zu unique atlases uploaded",batches,atlases);
        size_t normal_mapped=0,ao_mapped=0;
        for(const auto &m:data->render_materials) {if(m.normal_texture)++normal_mapped;if(m.occlusion_texture)++ao_mapped;}
        blog(LOG_INFO,"[3D Model][LM] material detail normalBatches=%zu occlusionBatches=%zu; baked GLB linear color, energy-limited reflections, highlight shoulder",normal_mapped,ao_mapped);
        blog(LOG_INFO,"[3D Model][LM] upload summary total=%zu mapped=%zu GPU_mapped=%zu atlases=%zu/%zu unlit=%zu fallback=%zu detailOmitted=%zu",
             data->render_materials.size(),mapped,batches,atlases,atlas_cache.size(),unlit,data->render_materials.size()-batches-unlit,skipped_batches);
    }

    
    return !data->render_materials.empty();
}
bool is_supported_environment_image(const std::string &path, QString &reason)
{
    const QFileInfo fileInfo(QString::fromStdString(path));
    const QString extension = fileInfo.suffix().toLower();
    if (extension != QStringLiteral("png") &&
        extension != QStringLiteral("jpg") &&
        extension != QStringLiteral("jpeg") &&
        extension != QStringLiteral("bmp")) {
        reason = QStringLiteral("Supported formats are PNG, JPG, JPEG and BMP.");
        return false;
    }

    QImageReader reader(fileInfo.filePath());
    if (!reader.canRead()) {
        reason = QStringLiteral("The selected file is not a readable image: %1")
                     .arg(reader.errorString());
        return false;
    }
    const QImage image = reader.read();
    if (image.isNull()) {
        reason = QStringLiteral("The selected file could not be decoded as an image: %1")
                     .arg(reader.errorString());
        return false;
    }
    return true;
}

void load_environment_map(ModelSource *data)
{
    if (!data) return;
    if (data->environment_path.empty()) {
        if (data->environment_texture) {
            gs_texture_destroy(data->environment_texture);
            data->environment_texture = nullptr;
        }

        return;
    }


    gs_texture_t *new_texture = gs_texture_create_from_file(data->environment_path.c_str());
    if (!new_texture) {

        return;
    }

    if (data->environment_texture)
        gs_texture_destroy(data->environment_texture);
    data->environment_texture = new_texture;

}


void build_guide_edges(ModelSource *data)
{
    if (!data) return;
    for (auto &edges : data->guide_edges) edges.clear();

    struct EdgeInfo {
        std::array<float, 3> a{}, b{};
        std::array<float, 3> first_normal{};
        bool crease = false;
        size_t occurrences = 0;
        float length = 0.0f;
    };
    std::map<std::array<int, 6>, EdgeInfo> unique_edges;
    std::array<float, 3> bounds_min{{ 1.0e30f, 1.0e30f, 1.0e30f }};
    std::array<float, 3> bounds_max{{-1.0e30f,-1.0e30f,-1.0e30f}};

    auto quantize = [](const std::array<float, 3> &p) {
        return std::array<int, 3>{{
            static_cast<int>(std::lround(p[0] * 10000.0f)),
            static_cast<int>(std::lround(p[1] * 10000.0f)),
            static_cast<int>(std::lround(p[2] * 10000.0f))
        }};
    };

    // Recover topological edges from the triangle-expanded OBJ mesh. Shared
    // coplanar triangle edges are tessellation diagonals, not useful guides.
    for (size_t i = 0; i + 2 < data->mesh.vertices.size(); i += 3) {
        const auto &v0 = data->mesh.vertices[i].position;
        const auto &v1 = data->mesh.vertices[i + 1].position;
        const auto &v2 = data->mesh.vertices[i + 2].position;
        for (int k = 0; k < 3; ++k) {
            bounds_min[k] = std::min(bounds_min[k], std::min(v0[k], std::min(v1[k], v2[k])));
            bounds_max[k] = std::max(bounds_max[k], std::max(v0[k], std::max(v1[k], v2[k])));
        }

        const float ux = v1[0] - v0[0], uy = v1[1] - v0[1], uz = v1[2] - v0[2];
        const float vx = v2[0] - v0[0], vy = v2[1] - v0[1], vz = v2[2] - v0[2];
        const float nx = uy * vz - uz * vy;
        const float ny = uz * vx - ux * vz;
        const float nz = ux * vy - uy * vx;
        const float nl = std::sqrt(nx*nx + ny*ny + nz*nz);
        if (nl < 1.0e-8f) continue;
        const std::array<float, 3> normal{{nx/nl, ny/nl, nz/nl}};

        const std::array<std::pair<const std::array<float, 3> *, const std::array<float, 3> *>, 3> tri_edges{{
            {&v0, &v1}, {&v1, &v2}, {&v2, &v0}
        }};
        for (const auto &edge : tri_edges) {
            auto qa = quantize(*edge.first);
            auto qb = quantize(*edge.second);
            if (qb < qa) std::swap(qa, qb);
            const std::array<int, 6> key{{qa[0], qa[1], qa[2], qb[0], qb[1], qb[2]}};
            auto &info = unique_edges[key];
            if (info.occurrences == 0) {
                info.a = *edge.first;
                info.b = *edge.second;
                info.first_normal = normal;
                const float dx = info.b[0]-info.a[0], dy = info.b[1]-info.a[1], dz = info.b[2]-info.a[2];
                info.length = std::sqrt(dx*dx + dy*dy + dz*dz);
            } else {
                const float dot = std::abs(info.first_normal[0]*normal[0] +
                                           info.first_normal[1]*normal[1] +
                                           info.first_normal[2]*normal[2]);
                if (dot < 0.995f) info.crease = true;
            }
            ++info.occurrences;
        }
    }

    data->model_bounds_min = bounds_min;
    data->model_bounds_max = bounds_max;
    data->model_bounds_valid = !data->mesh.vertices.empty();

    const float ex = bounds_max[0] - bounds_min[0];
    const float ey = bounds_max[1] - bounds_min[1];
    const float ez = bounds_max[2] - bounds_min[2];
    const float model_diagonal = std::sqrt(ex*ex + ey*ey + ez*ez);
    const float separation = std::max(model_diagonal * 0.08f, 0.01f);
    constexpr float alignment_tolerance = 0.035f;
    constexpr float minimum_length = 0.025f;

    std::vector<EdgeInfo> candidates[3];
    for (const auto &entry : unique_edges) {
        const auto &edge = entry.second;
        // Keep open boundaries and genuine hard creases; discard internal
        // edges between coplanar triangles.
        if (edge.occurrences > 1 && !edge.crease) continue;
        if (edge.length < minimum_length) continue;
        const float dx = edge.b[0]-edge.a[0];
        const float dy = edge.b[1]-edge.a[1];
        const float dz = edge.b[2]-edge.a[2];
        int axis = 0;
        if (std::abs(dy) > std::abs(dx)) axis = 1;
        if (std::abs(dz) > std::abs(axis == 0 ? dx : dy)) axis = 2;
        const float off_axis = axis == 0 ? std::sqrt(dy*dy + dz*dz) :
                               axis == 1 ? std::sqrt(dx*dx + dz*dz) :
                                           std::sqrt(dx*dx + dy*dy);
        if (off_axis > edge.length * alignment_tolerance) continue;
        candidates[axis].push_back(edge);
    }

    // At most nine spatially distinct, long, meaningful edges per axis.
    // The total guide count is therefore capped at twenty-seven.
    for (int axis = 0; axis < 3; ++axis) {
        auto &list = candidates[axis];
        std::sort(list.begin(), list.end(), [](const EdgeInfo &a, const EdgeInfo &b) {
            return a.length > b.length;
        });
        std::array<std::array<float, 3>, 9> selected_midpoints{};
        size_t selected = 0;
        for (const auto &edge : list) {
            const std::array<float, 3> midpoint{{
                (edge.a[0]+edge.b[0])*0.5f,
                (edge.a[1]+edge.b[1])*0.5f,
                (edge.a[2]+edge.b[2])*0.5f
            }};
            bool separated = true;
            for (size_t j = 0; j < selected; ++j) {
                const float dx = midpoint[0]-selected_midpoints[j][0];
                const float dy = midpoint[1]-selected_midpoints[j][1];
                const float dz = midpoint[2]-selected_midpoints[j][2];
                if (dx*dx + dy*dy + dz*dz < separation*separation) {
                    separated = false;
                    break;
                }
            }
            if (!separated) continue;
            data->guide_edges[axis].push_back({edge.a, edge.b});
            selected_midpoints[selected++] = midpoint;
            if (selected == 9) break;
        }
    }
}

void draw_perspective_guides(ModelSource *data, float depth_range)
{
    if (!data) return;
    bool any_axis = false;
    for (bool enabled : data->guide_axis_enabled) any_axis = any_axis || enabled;
    if (!any_axis || !data->model_bounds_valid) return;

    gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
    if (!solid) return;
    gs_eparam_t *color_param = gs_effect_get_param_by_name(solid, "color");
    if (!color_param) return;
    vec4 magenta;
    vec4_set(&magenta, 1.0f, 0.0f, 1.0f, 1.0f);
    vec4 cyan;
    vec4_set(&cyan, 0.0f, 1.0f, 1.0f, 1.0f);

    const float radians = 0.01745329251994329577f;
    const float cox = std::sin(data->camera_orbit_x * radians);
    const float coxc = std::cos(data->camera_orbit_x * radians);
    const float coy = std::sin(data->camera_orbit_y * radians);
    const float coyc = std::cos(data->camera_orbit_y * radians);
    const float st = std::sin(data->camera_tilt * radians);
    const float ct = std::cos(data->camera_tilt * radians);
    const float focal = (static_cast<float>(data->height) * 0.5f) /
        std::max(std::tan(data->camera_fov * 0.00872664625997f), 0.0001f);
    const float guide_depth_limit = std::max(1.0f, depth_range - 1.0f);

    // Match VSModel in model.effect exactly: quaternion, world-up yaw (Y),
    // orbit pitch (X), then camera tilt (X). Use one transform for guide
    // anchors and axis directions so the vanishing points follow the model.
    auto rotate_into_view = [&](float &px, float &py, float &pz) {
        rotate_vector_by_quaternion(px, py, pz, data->orientation);

        const float qx = px * coyc + pz * coy;
        const float qz_yaw = -px * coy + pz * coyc;
        px = qx; pz = qz_yaw;

        const float qy_pitch = py * coxc - pz * cox;
        const float qz_pitch = py * cox + pz * coxc;
        py = qy_pitch; pz = qz_pitch;

        const float qy_tilt = py * ct - pz * st;
        const float qz_tilt = py * st + pz * ct;
        py = qy_tilt; pz = qz_tilt;
    };

    auto project = [&](const std::array<float, 3> &v, float &x, float &y, float &view_x, float &view_y, float &view_z) {
        float px = v[0] * (180.0f * data->scale[0]);
        float py = v[1] * (180.0f * data->scale[1]);
        float pz = v[2] * (180.0f * data->scale[2]);

        rotate_into_view(px, py, pz);
        py -= data->camera_height;

        px *= data->camera_zoom;
        py *= data->camera_zoom;
        pz = pz * data->camera_zoom + data->position[2];
        view_x = px; view_y = py; view_z = pz;
        const float depth = std::max(focal + pz, focal * 0.1f);
        const float perspective = focal / depth;
        x = data->width * 0.5f + data->position[0] + data->camera_pan_x + px * perspective;
        y = data->height * 0.5f + data->position[1] + data->camera_pan_y + py * perspective;
    };

    // Directions have no camera translation. The uniform factor 180*zoom
    // is applied by draw_depth_line; it cancels in the vanishing-point ratio.
    auto transform_direction = [&](int axis) {
        float px = axis == 0 ? data->scale[0] : 0.0f;
        float py = axis == 1 ? data->scale[1] : 0.0f;
        float pz = axis == 2 ? data->scale[2] : 0.0f;
        rotate_into_view(px, py, pz);
        return std::array<float, 3>{{px, py, pz}};
    };

    const float center_x = data->width * 0.5f + data->position[0] + data->camera_pan_x;
    const float center_y = data->height * 0.5f + data->position[1] + data->camera_pan_y;

    auto ray_endpoint = [&](float x, float y, float dx, float dy, bool finite_vp,
                             float vp_x, float vp_y, float &end_x, float &end_y) {
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len < 1.0e-5f) return false;
        dx /= len; dy /= len;
        float distance = 1.0e20f;
        if (dx > 1.0e-6f) distance = std::min(distance, (static_cast<float>(data->width) - x) / dx);
        else if (dx < -1.0e-6f) distance = std::min(distance, -x / dx);
        if (dy > 1.0e-6f) distance = std::min(distance, (static_cast<float>(data->height) - y) / dy);
        else if (dy < -1.0e-6f) distance = std::min(distance, -y / dy);
        if (finite_vp) {
            const float vp_distance = std::sqrt((vp_x - x) * (vp_x - x) + (vp_y - y) * (vp_y - y));
            distance = std::min(distance, vp_distance);
        }
        if (!(distance > 0.5f) || !std::isfinite(distance)) return false;
        end_x = x + dx * distance;
        end_y = y + dy * distance;
        return true;
    };

    // Preserve the original screen-space line exactly; reconstruct only its
    // per-vertex camera-space depth from the corresponding axis-parallel ray.
    auto draw_depth_line = [&](float anchor_x, float anchor_y,
                               float view_x, float view_y, float view_z,
                               const std::array<float, 3> &axis_direction,
                               float x1, float y1, float x2, float y2,
                               int first_offset, int last_offset) {
        const float line_dx = x2 - x1;
        const float line_dy = y2 - y1;
        const float line_length = std::sqrt(line_dx * line_dx + line_dy * line_dy);
        if (line_length < 0.5f) return;
        const float ux = line_dx / line_length;
        const float uy = line_dy / line_length;
        const float d0 = std::max(focal + view_z, focal * 0.1f);
        const float dz = axis_direction[2] * 180.0f * data->camera_zoom;
        const float dx = axis_direction[0] * 180.0f * data->camera_zoom;
        const float dy = axis_direction[1] * 180.0f * data->camera_zoom;
        const float ax = focal * (dx * d0 - view_x * dz) / d0;
        const float ay = focal * (dy * d0 - view_y * dz) / d0;
        const float projected_axis_rate = ax * ux + ay * uy;
        if (std::abs(projected_axis_rate) < 1.0e-5f) return;

        constexpr float step_pixels = 8.0f;
        const int steps = static_cast<int>(std::ceil(line_length / step_pixels));
        for (int offset = first_offset; offset <= last_offset; ++offset) {
            const float ox = -uy * static_cast<float>(offset);
            const float oy = ux * static_cast<float>(offset);
            gs_render_start(true);
            for (int i = 0; i < steps; ++i) {
                const float f0 = static_cast<float>(i) / static_cast<float>(steps);
                const float f1 = static_cast<float>(i + 1) / static_cast<float>(steps);
                const float px0 = x1 + line_dx * f0 + ox;
                const float py0 = y1 + line_dy * f0 + oy;
                const float px1 = x1 + line_dx * f1 + ox;
                const float py1 = y1 + line_dy * f1 + oy;
                const float s0 = (px0 - anchor_x) * ux + (py0 - anchor_y) * uy;
                const float s1 = (px1 - anchor_x) * ux + (py1 - anchor_y) * uy;
                const float den0 = projected_axis_rate - s0 * dz;
                const float den1 = projected_axis_rate - s1 * dz;
                // The projected axis ray approaches infinite depth at its
                // vanishing point. Clamp only the depth value to the render
                // range; keep the exact 2D endpoint so the guide reaches VP.
                auto depth_at = [&](float distance, float denominator) {
                    if (std::abs(denominator) < 1.0e-4f)
                        return std::copysign(guide_depth_limit, (distance * d0) * dz *
                                             (denominator < 0.0f ? -1.0f : 1.0f));
                    const float t = distance * d0 / denominator;
                    return std::clamp(view_z + t * dz, -guide_depth_limit, guide_depth_limit);
                };
                const float z0 = depth_at(s0, den0);
                const float z1 = depth_at(s1, den1);
                gs_vertex3f(px0, py0, z0);
                gs_vertex3f(px1, py1, z1);
            }
            gs_render_stop(GS_LINES);
        }
    };
    // Keep the model depth buffer active while drawing guides.

    // Draw the four envelope edges in cyan, separately from the
    // nine model-derived guides, which remain magenta.
    gs_effect_set_vec4(color_param, &cyan);
    for (int axis = 0; axis < 3; ++axis) {
        if (!data->guide_axis_enabled[axis]) continue;
        for (int side_a = 0; side_a < 2; ++side_a) {
            for (int side_b = 0; side_b < 2; ++side_b) {
                std::array<float, 3> a = data->model_bounds_min;
                std::array<float, 3> b = data->model_bounds_min;
                const int other_a = (axis + 1) % 3;
                const int other_b = (axis + 2) % 3;
                a[other_a] = b[other_a] = side_a
                    ? data->model_bounds_max[other_a] : data->model_bounds_min[other_a];
                a[other_b] = b[other_b] = side_b
                    ? data->model_bounds_max[other_b] : data->model_bounds_min[other_b];
                a[axis] = data->model_bounds_min[axis];
                b[axis] = data->model_bounds_max[axis];

                float ax, ay, bx, by, avx, avy, avz, bvx, bvy, bvz;
                project(a, ax, ay, avx, avy, avz);
                project(b, bx, by, bvx, bvy, bvz);
                const auto axis_view = transform_direction(axis);
                const bool finite_vp = std::abs(axis_view[2]) > 1.0e-5f;
                const float vp_x = finite_vp ? center_x + focal * axis_view[0] / axis_view[2] : center_x;
                const float vp_y = finite_vp ? center_y + focal * axis_view[1] / axis_view[2] : center_y;
                // Start at the nearer endpoint and stop at the vanishing point
                // (or the preview boundary when the point is off-screen).
                const bool use_a = avz <= bvz;
                const float anchor_x = use_a ? ax : bx;
                const float anchor_y = use_a ? ay : by;
                const float depth_view_x = use_a ? avx : bvx;
                const float depth_view_y = use_a ? avy : bvy;
                const float depth_view_z = use_a ? avz : bvz;
                float ray_dx = finite_vp ? vp_x - anchor_x : axis_view[0];
                float ray_dy = finite_vp ? vp_y - anchor_y : axis_view[1];
                float end_x, end_y;
                if (!ray_endpoint(anchor_x, anchor_y, ray_dx, ray_dy, finite_vp, vp_x, vp_y, end_x, end_y))
                    continue;
                const float x1 = anchor_x, y1 = anchor_y, x2 = end_x, y2 = end_y;

                // Nine parallel one-pixel strokes make each box-edge guide
                // three times thicker than the existing three-pixel guides.
                while (gs_effect_loop(solid, "Solid")) {
                    gs_effect_set_vec4(color_param, &cyan);
                    draw_depth_line(anchor_x, anchor_y, depth_view_x, depth_view_y, depth_view_z,
                                    axis_view, x1, y1, x2, y2, -4, 4);
                }
            }
        }
    }

    gs_effect_set_vec4(color_param, &magenta);
    for (int axis = 0; axis < 3; ++axis) {
        if (!data->guide_axis_enabled[axis] || data->guide_edges[axis].empty()) continue;

        const auto direction = transform_direction(axis);
        const bool finite_vanishing_point = std::abs(direction[2]) > 1.0e-5f;
        const float vanishing_x = finite_vanishing_point
            ? center_x + focal * direction[0] / direction[2] : center_x;
        const float vanishing_y = finite_vanishing_point
            ? center_y + focal * direction[1] / direction[2] : center_y;

        while (gs_effect_loop(solid, "Solid")) {
            gs_effect_set_vec4(color_param, &magenta);
            for (const auto &edge : data->guide_edges[axis]) {
                const std::array<float, 3> midpoint{{
                    (edge.a[0] + edge.b[0]) * 0.5f,
                    (edge.a[1] + edge.b[1]) * 0.5f,
                    (edge.a[2] + edge.b[2]) * 0.5f
                }};
                float anchor_x, anchor_y, view_x, view_y, view_z;
                project(midpoint, anchor_x, anchor_y, view_x, view_y, view_z);

                const float ray_dx = finite_vanishing_point
                    ? vanishing_x - anchor_x : direction[0];
                const float ray_dy = finite_vanishing_point
                    ? vanishing_y - anchor_y : direction[1];
                float end_x, end_y;
                if (!ray_endpoint(anchor_x, anchor_y, ray_dx, ray_dy,
                                  finite_vanishing_point, vanishing_x, vanishing_y, end_x, end_y))
                    continue;
                // Three parallel one-pixel strokes, ending at the vanishing
                // point instead of continuing beyond it.
                draw_depth_line(anchor_x, anchor_y, view_x, view_y, view_z,
                                direction, anchor_x, anchor_y, end_x, end_y, -1, 1);
            }
        }
    }
}


bool load_model(ModelSource *data)
{
    
    if (data) {
        data->lighting_diagnostics_logged = false;
        data->lm_diag_seen=false;
        data->lm_diag_pending=false;
        data->shader_materials_logged = false;
        data->texture_missing_logged = false;
    }
    data->mesh = {};
    data->walk_focus_bounds.clear();
    data->walk_focus_valid=false;
    data->error.clear();
    data->vertex_count = 0;
    if (data->path.empty()) {
        data->error = "No OBJ or GLB file has been selected.";
        return false;
    }



    const bool is_glb=QFileInfo(QString::fromUtf8(data->path.c_str())).suffix().compare(QStringLiteral("glb"),Qt::CaseInsensitive)==0;
    if (!(is_glb ? glb::load(data->path,data->mesh,data->error) : obj::load(data->path,data->mesh,data->error))) {
        
        return false;
    }

    

    if(is_glb) {
        blog(LOG_INFO,"[3D Model][LM] diagnostic load='%s' bytes=%lld",data->path.c_str(),
             static_cast<long long>(QFileInfo(QString::fromUtf8(data->path.c_str())).size()));
        blog(LOG_INFO,"[3D Model] GLB: %zu triangles, %zu materials, %zu embedded images",data->mesh.vertices.size()/3,data->mesh.submeshes.size(),data->mesh.embedded_images.size());
        for(const auto &warning:data->mesh.warnings)blog(LOG_WARNING,"[3D Model] %s",warning.c_str());
    }
    data->walk_focus_bounds=walk_focus::build_bounds(data->mesh);
    build_guide_edges(data);
    

    if (!upload_mesh(data)) {
        data->error = "The model was parsed, but its GPU buffers or material textures could not be created.";
        
        return false;
    }
    
    return true;
}

// Must be called while the OBS graphics context is entered.
bool reload_model_gpu(ModelSource *data)
{
    if (!data)
        return false;

    release_render_materials(data);
    if (data->fallback_texture) {
        gs_texture_destroy(data->fallback_texture);
        data->fallback_texture = nullptr;
    }
    data->vertex_count = 0;
    return load_model(data);
}

bool obj_path_modified(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
    const char *path = obs_data_get_string(settings, "obj_path");
    const bool hasSelectedFile = path && *path && QFileInfo::exists(QString::fromUtf8(path));
    if (obs_property_t *saveButton = obs_properties_get(props, "save_snapshot_png"))
        obs_property_set_enabled(saveButton, hasSelectedFile);
    return true;
}

struct SceneScanContext {
    const char *target_name;
    std::unordered_set<obs_scene_t *> visited;
    bool found = false;
};
bool scan_scene_tree(obs_scene_t *scene, SceneScanContext &scan);
bool scan_scene_item(obs_scene_t *, obs_sceneitem_t *item, void *opaque)
{
    auto &scan = *static_cast<SceneScanContext *>(opaque);
    obs_source_t *child = obs_sceneitem_get_source(item);
    const char *name = child ? obs_source_get_name(child) : nullptr;
    if (name && std::strcmp(name, scan.target_name) == 0) {
        scan.found = true;
        return false;
    }
    obs_scene_t *nested = obs_sceneitem_is_group(item)
        ? obs_sceneitem_group_get_scene(item)
        : (child && obs_source_get_type(child) == OBS_SOURCE_TYPE_SCENE
            ? obs_scene_from_source(child) : nullptr);
    if (nested && scan_scene_tree(nested, scan)) {
        scan.found = true;
        return false;
    }
    return true;
}
bool scan_scene_tree(obs_scene_t *scene, SceneScanContext &scan)
{
    if (!scene) return false;
    if (scan.visited.count(scene)) return false;
    // Fail closed on pathological nested graphs.
    if (scan.visited.size() >= 64) return true;
    scan.visited.insert(scene);
    obs_scene_enum_items(scene, scan_scene_item, &scan);
    return scan.found;
}
bool scene_contains_model(obs_scene_t *scene, const char *model_name)
{
    if (!model_name) return true;
    SceneScanContext scan{model_name, {}, false};
    return scan_scene_tree(scene, scan);
}

thread_local std::array<const ModelSource *,64> render_stack{};
thread_local size_t render_stack_depth = 0;
struct SourceRenderGuard {
    bool entered = false;
    explicit SourceRenderGuard(const ModelSource *source)
    {
        for (size_t i = 0; i < render_stack_depth; ++i)
            if (render_stack[i] == source) return;
        if (render_stack_depth == render_stack.size()) return;
        render_stack[render_stack_depth++] = source;
        entered = true;
    }
    ~SourceRenderGuard() { if (entered) --render_stack_depth; }
};

struct SceneListContext {
    obs_property_t *property;
    const char *model_name;
};

bool add_scene_to_list(void *opaque, obs_source_t *source)
{
    auto *context = static_cast<SceneListContext *>(opaque);
    if (!context || !source || obs_source_get_type(source) != OBS_SOURCE_TYPE_SCENE)
        return true;
    obs_scene_t *scene = obs_scene_from_source(source);
    if (scene && context->model_name &&
        scene_contains_model(scene, context->model_name))
        return true;
    const char *name = obs_source_get_name(source);
    if (name && *name)
        obs_property_list_add_string(context->property, name, name);
    return true;
}

bool reload_obj_clicked(obs_properties_t *, obs_property_t *, void *priv)
{
    auto *data = static_cast<ModelSource *>(priv);
    if (!data)
        return false;

    if (data->mesh.vertices.empty() || data->render_materials.empty()) {
        show_message_async(QStringLiteral("3D Model"),
            QStringLiteral("No model is currently loaded.\n\nSelect a valid OBJ or GLB model before using Reload Model."),
            QMessageBox::Warning);
        return false;
    }

    obs_enter_graphics();
    const bool loaded = reload_model_gpu(data);
    obs_leave_graphics();
    if (!loaded) {
        const QString message = QStringLiteral("The model could not be reloaded.\n\nFile: %1\n\nReason: %2")
            .arg(QString::fromStdString(data->path),
                 QString::fromStdString(data->error.empty() ? "Unknown model loading error." : data->error));
        show_message_async(QStringLiteral("3D Model – Model Load Error"), message,
                            QMessageBox::Critical);
    }
    return false;
}

bool save_snapshot_png_clicked(obs_properties_t *, obs_property_t *, void *priv)
{
    auto *data = static_cast<ModelSource *>(priv);
    if (!data || !data->target)
        return false;

    QString sourceName = QString::fromStdString(data->source_name);
    for (const QChar ch : QStringLiteral("<>:\"/\\|?*"))
        sourceName.replace(ch, QLatin1Char('_'));
    if (sourceName.trimmed().isEmpty())
        sourceName = QStringLiteral("3D-Model-Source");
    const QString timestamp = QDateTime::currentDateTime().toString(
        QStringLiteral("yyyyMMdd-HHmmss"));
    const QString defaultName = QStringLiteral("%1-snap-%2.png").arg(sourceName, timestamp);

    QString path = QFileDialog::getSaveFileName(
        QApplication::activeWindow(),
        QStringLiteral("Save 3D Model Snapshot"),
        defaultName,
        QStringLiteral("PNG Image (*.png)"));
    if (path.isEmpty())
        return false;
    if (QFileInfo(path).suffix().isEmpty())
        path += QStringLiteral(".png");

    QImage image;
    obs_enter_graphics();
    gs_texture_t *texture = gs_texrender_get_texture(data->target);
    gs_stagesurf_t *surface = texture
        ? gs_stagesurface_create(data->width, data->height, GS_RGBA) : nullptr;
    if (surface) {
        gs_stage_texture(surface, texture);
        uint8_t *pixels = nullptr;
        uint32_t linesize = 0;
        if (gs_stagesurface_map(surface, &pixels, &linesize)) {
            image = QImage(static_cast<int>(data->width),
                           static_cast<int>(data->height),
                           QImage::Format_RGBA8888);
            const size_t rowBytes = static_cast<size_t>(data->width) * 4;
            for (uint32_t y = 0; y < data->height; ++y)
                std::memcpy(image.scanLine(static_cast<int>(y)),
                            pixels + static_cast<size_t>(y) * linesize,
                            rowBytes);
            gs_stagesurface_unmap(surface);
        }
        gs_stagesurface_destroy(surface);
    }
    obs_leave_graphics();

    if (image.isNull()) {
        show_message_async(QStringLiteral("3D Model"),
            QStringLiteral("The current model snapshot could not be read from the GPU."),
            QMessageBox::Warning);
        return false;
    }
    if (!image.save(path, "PNG")) {
        show_message_async(QStringLiteral("3D Model"),
            QStringLiteral("The PNG file could not be saved to:\n%1").arg(path),
            QMessageBox::Critical);
        return false;
    }
    show_message_async(QStringLiteral("3D Model"),
        QStringLiteral("Snapshot saved:\n%1").arg(path),
        QMessageBox::Information);
    return false;
}

bool reset_camera_view_clicked(obs_properties_t *, obs_property_t *, void *priv)
{
    auto *data = static_cast<ModelSource *>(priv);
    if (!data || !data->source)
        return false;

    begin_slider_edit(data->source_name);
    obs_data_t *settings = obs_source_get_settings(data->source);
    if (!settings) {
        finish_slider_edit(data->source_name);
        return false;
    }

    // Walk has its own reset; it must not change the orbit/model pose.
    if(obs_data_get_int(settings,"navigation_mode")==1) {
        data->skip_walk_fov_dolly.store(true);
        obs_data_set_double(settings,"walk_dolly_focus",walk_camera::default_focus);
        write_walk_settings(settings,walk_camera::Pose{});
        obs_source_update(data->source,settings);
        obs_data_release(settings);
        finish_slider_edit(data->source_name);
        return true;
    }
    // Restore the source's initial model orientation and camera framing.
    obs_data_set_double(settings, "orientation_w", 0.0);
    obs_data_set_double(settings, "orientation_x", 1.0);
    obs_data_set_double(settings, "orientation_y", 0.0);
    obs_data_set_double(settings, "orientation_z", 0.0);
    obs_data_set_double(settings, "rotation_x", 0.0);
    obs_data_set_double(settings, "rotation_y", 0.0);
    obs_data_set_double(settings, "rotation_z", 0.0);
    obs_data_set_double(settings, "camera_orbit_x", 0.0);
    obs_data_set_double(settings, "camera_orbit_y", 0.0);
    obs_data_set_double(settings, "camera_zoom", 2.0);
    obs_data_set_double(settings, "camera_height", 0.0);
    obs_data_set_double(settings, "camera_tilt", 0.0);
    obs_data_set_double(settings, "camera_fov", 30.0);
    obs_data_set_double(settings, "camera_pan_x", 0.0);
    obs_data_set_double(settings, "camera_pan_y", 0.0);
    obs_source_update(data->source, settings);
    obs_data_release(settings);
    finish_slider_edit(data->source_name);
    return false;
}

void read_scene_planes(ModelSource *data, obs_data_t *settings)
{
    const auto count = scene_planes::clamp_count(obs_data_get_int(settings, "scene_plane_count"));
    std::vector<scene_planes::Plane> planes;
    planes.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const auto key = [i](const char *name) { return scene_planes::key(i, name); };
        const auto read = [&](const char *name) {
            return static_cast<float>(obs_data_get_double(settings, key(name).c_str()));
        };
        scene_planes::Plane p;
        const char *name = obs_data_get_string(settings, key("name").c_str());
        p.name = name ? name : "";
        p.enabled = obs_data_get_bool(settings, key("enabled").c_str());
        p.position = {{read("x"), read("y"), read("z")}};
        const auto dimensions = scene_planes::scaled_dimensions(read("width"), read("height"),
            obs_data_get_int(settings, key("scale_percent").c_str()));
        p.width = dimensions[0];
        p.height = dimensions[1];
        p.yaw = read("yaw");
        p.pitch = read("pitch");
        p.roll = read("roll");
        p.debug_mode = std::clamp((int)obs_data_get_int(settings, key("debug_mode").c_str()), 0, 3);
        planes.push_back(std::move(p));
    }
    std::lock_guard<std::mutex> lock(data->scene_mutex);
    bool changed=planes.size()!=data->scene_planes.size();
    if(!changed)for(size_t i=0;i<planes.size();++i) {
        const auto&a=planes[i];const auto&b=data->scene_planes[i];
        if(a.name!=b.name||a.enabled!=b.enabled||a.position!=b.position||
           a.width!=b.width||a.height!=b.height||a.yaw!=b.yaw||a.pitch!=b.pitch||
           a.roll!=b.roll||a.debug_mode!=b.debug_mode){changed=true;break;}
    }
    if(changed)data->walk_focus_valid=false;
    data->scene_planes = std::move(planes);
}

void *source_create(obs_data_t *settings, obs_source_t *source)
{
    auto *data = new ModelSource();
    data->source = source;
    data->source_name = obs_source_get_name(source) ? obs_source_get_name(source) : "";
    register_plugin_source(data->source_name.c_str());
    signal_handler_connect(obs_source_get_signal_handler(source), "rename", source_renamed, data);
    const char *path = obs_data_get_string(settings, "obj_path");
    if (path) data->path = path;
    const char *environment_path = obs_data_get_string(settings, "environment_path");
    if (environment_path) data->environment_path = environment_path;
    data->environment_intensity = static_cast<float>(obs_data_get_double(settings, "environment_intensity"));
    data->studio_reflection_intensity = static_cast<float>(obs_data_get_double(settings, "studio_reflection_intensity"));

    data->camera_orbit_x = static_cast<float>(obs_data_get_double(settings, "camera_orbit_x"));
    data->camera_orbit_y = static_cast<float>(obs_data_get_double(settings, "camera_orbit_y"));
    data->camera_zoom = static_cast<float>(obs_data_get_double(settings, "camera_zoom"));
    if (data->camera_zoom <= 0.0f) data->camera_zoom = 1.0f;
    data->camera_height = static_cast<float>(obs_data_get_double(settings, "camera_height"));
    data->camera_tilt = static_cast<float>(obs_data_get_double(settings, "camera_tilt"));
    data->camera_height = static_cast<float>(obs_data_get_double(settings, "camera_height"));
    data->camera_tilt = static_cast<float>(obs_data_get_double(settings, "camera_tilt"));
    data->camera_fov = static_cast<float>(obs_data_get_double(settings, "camera_fov"));
    if (data->camera_fov < 20.0f || data->camera_fov > 100.0f) data->camera_fov = 30.0f;
    data->camera_pan_x = static_cast<float>(obs_data_get_double(settings, "camera_pan_x"));
    data->camera_pan_y = static_cast<float>(obs_data_get_double(settings, "camera_pan_y"));
    data->navigation_mode=obs_data_get_int(settings,"navigation_mode")==1?1:0;
    data->walk=read_walk_settings(settings);
    data->edge_softening_pixels.store(static_cast<float>(
        std::clamp(obs_data_get_double(settings, "edge_softening_pixels"), 0.0, 5.0)));
    read_scene_planes(data, settings);
    data->preview_show_floor = obs_data_get_bool(settings, "preview_show_floor");
    data->rendering_mode.store(static_cast<int>(obs_data_get_int(settings, "rendering_mode")));
    data->camera_height = static_cast<float>(obs_data_get_double(settings, "camera_height"));
    data->camera_tilt = static_cast<float>(obs_data_get_double(settings, "camera_tilt"));
    light_direction_from_settings(settings, data->light_direction);
    data->light_intensity = static_cast<float>(obs_data_get_double(settings, "light_intensity"));
    data->ambient_intensity = static_cast<float>(obs_data_get_double(settings, "ambient_intensity"));
    data->specular_intensity = static_cast<float>(obs_data_get_double(settings, "specular_intensity"));
    data->force_lighting.store(obs_data_get_bool(settings, "force_lighting"));
    data->use_unreal_lightmaps.store(obs_data_get_bool(settings,"use_unreal_lightmaps"));
    data->unreal_lightmap_intensity.store(static_cast<float>(std::clamp(obs_data_get_double(settings,"unreal_lightmap_intensity"),0.0,10.0)));
    data->guide_axis_enabled[0] = obs_data_get_bool(settings, "guide_axis_x");
    data->guide_axis_enabled[1] = obs_data_get_bool(settings, "guide_axis_y");
    data->guide_axis_enabled[2] = obs_data_get_bool(settings, "guide_axis_z");
    for (int i = 0; i < 3; ++i) {
        const char *p = i == 0 ? "position_x" : i == 1 ? "position_y" : "position_z";
        const char *r = i == 0 ? "rotation_x" : i == 1 ? "rotation_y" : "rotation_z";
        const char *sc = i == 0 ? "scale_x" : i == 1 ? "scale_y" : "scale_z";
        const char *enabled_key = i == 0 ? "autorotate_x" : i == 1 ? "autorotate_y" : "autorotate_z";
        const char *speed_key = i == 0 ? "autorotate_speed_x" : i == 1 ? "autorotate_speed_y" : "autorotate_speed_z";
        data->position[i] = static_cast<float>(obs_data_get_double(settings, p));
        data->rotation[i] = static_cast<float>(obs_data_get_double(settings, r));
        const double value = obs_data_get_double(settings, sc);
        data->scale[i] = value == 0.0 ? 1.0f : static_cast<float>(value);
        data->autorotate_enabled[i].store(obs_data_get_bool(settings, enabled_key));
        data->autorotate_speed[i] = static_cast<float>(obs_data_get_double(settings, speed_key));
    }
    const bool rotation_controls_versioned =
        obs_data_has_user_value(settings, "rotation_controls_version");
    const char *legacy_rotation_keys[] = {"rotation_x", "rotation_y", "rotation_z"};
    const char *saved_orientation_keys[] = {
        "orientation_w", "orientation_x", "orientation_y", "orientation_z"
    };
    bool has_legacy_rotation = false;
    bool has_saved_orientation = true;
    for (const char *key : legacy_rotation_keys)
        has_legacy_rotation = has_legacy_rotation || obs_data_has_user_value(settings, key);
    for (const char *key : saved_orientation_keys)
        has_saved_orientation = has_saved_orientation && obs_data_has_user_value(settings, key);

    if (has_saved_orientation) {
        data->orientation = quaternion_from_settings(settings, data->rotation);
    } else if (has_legacy_rotation) {
        data->orientation = quaternion_from_euler_degrees(data->rotation);
    } else {
        // Fresh source: use the default 180-degree X orientation, even though
        // these quaternion values are defaults rather than saved user values.
        data->orientation = normalize_quaternion({
            obs_data_get_double(settings, "orientation_w"),
            obs_data_get_double(settings, "orientation_x"),
            obs_data_get_double(settings, "orientation_y"),
            obs_data_get_double(settings, "orientation_z")
        });
    }
    if (!rotation_controls_versioned) {
        // Older profiles stored absolute Euler angles. Preserve that pose in
        // the quaternion, then start the new relative-axis controls at zero.
        for (int axis = 0; axis < 3; ++axis) {
            data->rotation[axis] = 0.0f;
            const char *key = axis == 0 ? "rotation_x" : axis == 1 ? "rotation_y" : "rotation_z";
            obs_data_set_double(settings, key, 0.0);
        }
        obs_data_set_int(settings, "rotation_controls_version", 2);
    }
    data->settings_orientation = data->orientation;
    for (int axis = 0; axis < 3; ++axis)
        data->settings_rotation[axis] = data->rotation[axis];
    write_quaternion_settings(settings, data->orientation);

    const char *hotkey_names[] = {"obs_3d_model_source.autorotate_x", "obs_3d_model_source.autorotate_y", "obs_3d_model_source.autorotate_z"};
    const char *hotkey_descriptions[] = {"Toggle 3D Model Autorotate X", "Toggle 3D Model Autorotate Y", "Toggle 3D Model Autorotate Z"};
    for (int i = 0; i < 3; ++i) {
        data->hotkey_contexts[i] = {data, i};
        data->autorotate_hotkeys[i] = obs_hotkey_register_source(source, hotkey_names[i], hotkey_descriptions[i], autorotate_hotkey, &data->hotkey_contexts[i]);
    }
    const char *view_names[] = {"obs_3d_model_source.view_1", "obs_3d_model_source.view_2", "obs_3d_model_source.view_3"};
    const char *view_descriptions[] = {"Recall 3D Model Shot 1", "Recall 3D Model Shot 2", "Recall 3D Model Shot 3"};
    for (int i = 0; i < 3; ++i) {
        data->view_hotkey_contexts[i] = {data, i};
        data->view_hotkeys[i] = obs_hotkey_register_source(source, view_names[i], view_descriptions[i], view_hotkey, &data->view_hotkey_contexts[i]);
    }

    obs_enter_graphics();
    data->target = gs_texrender_create(GS_RGBA, GS_Z24_S8);

    gs_vb_data *scene_vb = gs_vbdata_create();
    scene_vb->num = 6;
    scene_vb->points = static_cast<vec3 *>(bzalloc(sizeof(vec3) * 6));
    scene_vb->num_tex = 1;
    scene_vb->tvarray = static_cast<gs_tvertarray *>(bzalloc(sizeof(gs_tvertarray)));
    scene_vb->tvarray[0].width = 2;
    scene_vb->tvarray[0].array = bzalloc(sizeof(vec2) * 6);
    const float plane_positions[6][3] = {
        {-0.5f,-0.5f,0.0f}, {-0.5f,0.5f,0.0f}, {0.5f,0.5f,0.0f},
        {-0.5f,-0.5f,0.0f}, {0.5f,0.5f,0.0f}, {0.5f,-0.5f,0.0f}
    };
    const float plane_uvs[6][2] = {
        {0,0}, {0,1}, {1,1}, {0,0}, {1,1}, {1,0}
    };
    auto *scene_uv = static_cast<vec2 *>(scene_vb->tvarray[0].array);
    for (size_t i = 0; i < 6; ++i) {
        vec3_set(&scene_vb->points[i], plane_positions[i][0], plane_positions[i][1], plane_positions[i][2]);
        vec2_set(&scene_uv[i], plane_uvs[i][0], plane_uvs[i][1]);
    }
    data->scene_plane_vertices = gs_vertexbuffer_create(scene_vb, GS_DUP_BUFFER);
    gs_vbdata_destroy(scene_vb);


    char *effect_path = obs_module_file("effects/model.effect");
    char *error = nullptr;

    data->effect = effect_path ? gs_effect_create_from_file(effect_path, &error) : nullptr;
    bfree(effect_path);
    if (error) {

        bfree(error);
    }
    if (!data->target || !data->effect) {

    } else {
        data->param_target_tex = gs_effect_get_param_by_name(data->effect, "target_tex");
        data->param_edge_softening = gs_effect_get_param_by_name(data->effect, "edge_softening_pixels");
        data->param_width = gs_effect_get_param_by_name(data->effect, "width");
        data->param_height = gs_effect_get_param_by_name(data->effect, "height");
        data->param_scale_x = gs_effect_get_param_by_name(data->effect, "scale_x");
        data->param_scale_y = gs_effect_get_param_by_name(data->effect, "scale_y");
        data->param_scale_z = gs_effect_get_param_by_name(data->effect, "scale_z");
        data->param_position_x = gs_effect_get_param_by_name(data->effect, "position_x");
        data->param_position_y = gs_effect_get_param_by_name(data->effect, "position_y");
        data->param_position_z = gs_effect_get_param_by_name(data->effect, "position_z");
        data->param_model_orientation = gs_effect_get_param_by_name(data->effect, "model_orientation");
        data->param_walk_mode=gs_effect_get_param_by_name(data->effect,"walk_mode");
        data->param_walk_x=gs_effect_get_param_by_name(data->effect,"walk_x");
        data->param_walk_y=gs_effect_get_param_by_name(data->effect,"walk_y");
        data->param_walk_z=gs_effect_get_param_by_name(data->effect,"walk_z");
        data->param_walk_yaw=gs_effect_get_param_by_name(data->effect,"walk_yaw");
        data->param_walk_pitch=gs_effect_get_param_by_name(data->effect,"walk_pitch");
        data->param_walk_fov=gs_effect_get_param_by_name(data->effect,"walk_fov");
        data->param_camera_orbit_x = gs_effect_get_param_by_name(data->effect, "camera_orbit_x");
        data->param_camera_orbit_y = gs_effect_get_param_by_name(data->effect, "camera_orbit_y");
        data->param_camera_zoom = gs_effect_get_param_by_name(data->effect, "camera_zoom");
        data->param_camera_height = gs_effect_get_param_by_name(data->effect, "camera_height");
        data->param_camera_tilt = gs_effect_get_param_by_name(data->effect, "camera_tilt");
        data->param_camera_fov = gs_effect_get_param_by_name(data->effect, "camera_fov");
        data->param_camera_pan_x = gs_effect_get_param_by_name(data->effect, "camera_pan_x");
        data->param_camera_pan_y = gs_effect_get_param_by_name(data->effect, "camera_pan_y");
        data->param_light_x = gs_effect_get_param_by_name(data->effect, "light_x");
        data->param_light_y = gs_effect_get_param_by_name(data->effect, "light_y");
        data->param_light_z = gs_effect_get_param_by_name(data->effect, "light_z");
        data->param_light_intensity = gs_effect_get_param_by_name(data->effect, "light_intensity");
        data->param_ambient_intensity = gs_effect_get_param_by_name(data->effect, "ambient_intensity");
        data->param_specular_intensity = gs_effect_get_param_by_name(data->effect, "specular_intensity");
        data->param_environment_tex = gs_effect_get_param_by_name(data->effect, "environment_tex");
        data->param_environment_intensity = gs_effect_get_param_by_name(data->effect, "environment_intensity");
        data->param_studio_reflection_intensity = gs_effect_get_param_by_name(data->effect, "studio_reflection_intensity");
        data->param_use_environment = gs_effect_get_param_by_name(data->effect, "use_environment");
        data->param_reflection_probe_tex=gs_effect_get_param_by_name(data->effect,"reflection_probe_tex");
        data->param_use_reflection_probe=gs_effect_get_param_by_name(data->effect,"use_reflection_probe");
        data->param_probe_capture=gs_effect_get_param_by_name(data->effect,"probe_capture");
        data->param_probe_filter_roughness=gs_effect_get_param_by_name(data->effect,"probe_filter_roughness");
        data->param_diffuse_tex = gs_effect_get_param_by_name(data->effect, "diffuse_tex");
        data->param_normal_tex = gs_effect_get_param_by_name(data->effect, "normal_tex");
        data->param_use_normal_map = gs_effect_get_param_by_name(data->effect, "use_normal_map");
        data->param_ambient_color = gs_effect_get_param_by_name(data->effect, "ambient_color");
        data->param_specular_color = gs_effect_get_param_by_name(data->effect, "specular_color");
        data->param_emissive_color = gs_effect_get_param_by_name(data->effect, "emissive_color");
        data->param_emissive_tex = gs_effect_get_param_by_name(data->effect, "emissive_tex");
        data->param_occlusion_tex = gs_effect_get_param_by_name(data->effect,"occlusion_tex");
        data->param_use_occlusion = gs_effect_get_param_by_name(data->effect,"use_occlusion");
        data->param_occlusion_strength = gs_effect_get_param_by_name(data->effect,"occlusion_strength");
        data->param_lightmap_tex = gs_effect_get_param_by_name(data->effect,"lightmap_tex");
        data->param_use_lightmap = gs_effect_get_param_by_name(data->effect,"use_lightmap");
        data->param_lightmap_scale = gs_effect_get_param_by_name(data->effect,"lightmap_scale");
        data->param_lightmap_add = gs_effect_get_param_by_name(data->effect,"lightmap_add");
        data->param_use_lightmap_directionality = gs_effect_get_param_by_name(data->effect,"use_lightmap_directionality");
        data->param_lightmap_directionality_scale = gs_effect_get_param_by_name(data->effect,"lightmap_directionality_scale");
        data->param_lightmap_directionality_add = gs_effect_get_param_by_name(data->effect,"lightmap_directionality_add");
        data->param_lightmap_intensity = gs_effect_get_param_by_name(data->effect,"lightmap_intensity");
        data->param_use_emissive_map = gs_effect_get_param_by_name(data->effect, "use_emissive_map");
        data->param_gltf_alpha_mode = gs_effect_get_param_by_name(data->effect, "gltf_alpha_mode");
        data->param_alpha_cutoff = gs_effect_get_param_by_name(data->effect, "alpha_cutoff");
        data->param_shininess = gs_effect_get_param_by_name(data->effect, "shininess");
        data->param_optical_density = gs_effect_get_param_by_name(data->effect, "optical_density");
        data->param_illumination_model = gs_effect_get_param_by_name(data->effect, "illumination_model");
        data->param_force_lighting = gs_effect_get_param_by_name(data->effect, "force_lighting");
        data->param_has_ambient = gs_effect_get_param_by_name(data->effect, "has_ambient");
        data->param_has_specular = gs_effect_get_param_by_name(data->effect, "has_specular");
        data->param_has_emissive = gs_effect_get_param_by_name(data->effect, "has_emissive");
        data->param_has_shininess = gs_effect_get_param_by_name(data->effect, "has_shininess");
        data->param_has_optical_density = gs_effect_get_param_by_name(data->effect, "has_optical_density");
        data->param_has_roughness = gs_effect_get_param_by_name(data->effect, "has_roughness");
        data->param_diffuse_color = gs_effect_get_param_by_name(data->effect, "diffuse_color");
        data->param_opacity = gs_effect_get_param_by_name(data->effect, "opacity");
        data->param_use_texture = gs_effect_get_param_by_name(data->effect, "use_texture");
        data->param_metallic = gs_effect_get_param_by_name(data->effect, "metallic");
        data->param_roughness = gs_effect_get_param_by_name(data->effect, "roughness");
        data->param_metallic_tex = gs_effect_get_param_by_name(data->effect, "metallic_tex");
        data->param_roughness_tex = gs_effect_get_param_by_name(data->effect, "roughness_tex");
        data->param_use_metallic_map = gs_effect_get_param_by_name(data->effect, "use_metallic_map");
        data->param_use_roughness_map = gs_effect_get_param_by_name(data->effect, "use_roughness_map");
        data->param_scene_tex = gs_effect_get_param_by_name(data->effect, "scene_tex");
        data->param_cached_model_depth_tex=gs_effect_get_param_by_name(data->effect,"cached_model_depth_tex");
        data->param_use_cached_model_depth=gs_effect_get_param_by_name(data->effect,"use_cached_model_depth");
        data->param_scene_plane_width = gs_effect_get_param_by_name(data->effect, "scene_plane_width");
        data->param_scene_plane_height = gs_effect_get_param_by_name(data->effect, "scene_plane_height");
        data->param_scene_plane_x = gs_effect_get_param_by_name(data->effect, "scene_plane_x");
        data->param_scene_plane_y = gs_effect_get_param_by_name(data->effect, "scene_plane_y");
        data->param_scene_plane_z = gs_effect_get_param_by_name(data->effect, "scene_plane_z");
        data->param_scene_plane_yaw = gs_effect_get_param_by_name(data->effect, "scene_plane_yaw");
        data->param_scene_plane_pitch = gs_effect_get_param_by_name(data->effect, "scene_plane_pitch");
        data->param_scene_plane_roll = gs_effect_get_param_by_name(data->effect, "scene_plane_roll");
        data->param_scene_plane_debug_mode = gs_effect_get_param_by_name(data->effect, "scene_plane_debug_mode");
        if (!data->param_target_tex || !data->param_edge_softening || !data->param_width || !data->param_height ||
            !data->param_scale_x || !data->param_scale_y || !data->param_scale_z ||
            !data->param_position_x || !data->param_position_y || !data->param_position_z ||
            !data->param_model_orientation ||
            !data->param_walk_mode || !data->param_walk_x || !data->param_walk_y || !data->param_walk_z ||
            !data->param_walk_yaw || !data->param_walk_pitch || !data->param_walk_fov ||
            !data->param_camera_orbit_x || !data->param_camera_orbit_y ||
            !data->param_camera_zoom || !data->param_camera_height || !data->param_camera_tilt ||
            !data->param_camera_fov || !data->param_camera_pan_x || !data->param_camera_pan_y ||
            !data->param_light_x || !data->param_light_y || !data->param_light_z ||
            !data->param_light_intensity || !data->param_ambient_intensity || !data->param_specular_intensity ||
            !data->param_environment_tex || !data->param_environment_intensity ||
            !data->param_studio_reflection_intensity || !data->param_use_environment ||
            !data->param_reflection_probe_tex || !data->param_use_reflection_probe || !data->param_probe_capture || !data->param_probe_filter_roughness ||
            !data->param_diffuse_tex || !data->param_normal_tex || !data->param_use_normal_map || !data->param_ambient_color || !data->param_specular_color ||
            !data->param_emissive_color || !data->param_emissive_tex || !data->param_use_emissive_map ||
            !data->param_occlusion_tex || !data->param_use_occlusion || !data->param_occlusion_strength ||
            !data->param_lightmap_tex || !data->param_use_lightmap || !data->param_lightmap_scale ||
            !data->param_lightmap_add || !data->param_lightmap_intensity ||
            !data->param_use_lightmap_directionality || !data->param_lightmap_directionality_scale ||
            !data->param_lightmap_directionality_add ||
            !data->param_gltf_alpha_mode || !data->param_alpha_cutoff || !data->param_shininess || !data->param_optical_density ||
            !data->param_illumination_model || !data->param_force_lighting || !data->param_has_ambient || !data->param_has_specular ||
            !data->param_has_emissive || !data->param_has_shininess || !data->param_has_optical_density ||
            !data->param_has_roughness || !data->param_diffuse_color || !data->param_opacity || !data->param_use_texture ||
            !data->param_metallic || !data->param_roughness || !data->param_metallic_tex ||
            !data->param_roughness_tex || !data->param_use_metallic_map || !data->param_use_roughness_map ||
            !data->param_scene_tex || !data->param_cached_model_depth_tex || !data->param_use_cached_model_depth ||
            !data->param_scene_plane_width || !data->param_scene_plane_height ||
            !data->param_scene_plane_x || !data->param_scene_plane_y || !data->param_scene_plane_z ||
            !data->param_scene_plane_yaw || !data->param_scene_plane_pitch || !data->param_scene_plane_roll ||
            !data->param_scene_plane_debug_mode || !data->scene_plane_vertices) {

        } else {

            load_environment_map(data);
            load_model(data);
        }
    }
    obs_leave_graphics();
    data->undo_snapshot = create_settings_snapshot(settings);
    return data;
}

// Each distinct source owns exactly one balanced showing reference, even if
// selected on several planes. The map is guarded independently of settings.
void update_capture_showing(ModelSource *data, const std::string &name, obs_source_t *scene)
{
    obs_source_t *previous = nullptr;
    {
        std::lock_guard<std::mutex> lock(data->scene_capture_mutex);
        auto it = data->scene_capture_refs.find(name);
        if (it != data->scene_capture_refs.end()) {
            if (it->second == scene) return;
            previous = it->second;
            data->scene_capture_refs.erase(it);
        }
        if (scene) {
            obs_source_t *ref = obs_source_get_ref(scene);
            if (ref) {
                obs_source_inc_showing(ref);
                data->scene_capture_refs.emplace(name, ref);
            }
        }
    }
    if (previous) {
        obs_source_dec_showing(previous);
        obs_source_release(previous);
    }
}

void clear_capture_showing(ModelSource *data)
{
    std::unordered_map<std::string, obs_source_t *> previous;
    {
        std::lock_guard<std::mutex> lock(data->scene_capture_mutex);
        previous.swap(data->scene_capture_refs);
    }
    for (const auto &entry : previous) {
        obs_source_dec_showing(entry.second);
        obs_source_release(entry.second);
    }
}

void source_hide(void *opaque)
{
    auto *data = static_cast<ModelSource *>(opaque);
    if (data) clear_capture_showing(data);
}

void scene_capture_status(ModelSource *data, const std::string &name,
                          const std::string &message)
{
    std::lock_guard<std::mutex> lock(data->scene_capture_mutex);
    auto &previous = data->scene_capture_statuses[name];
    if (previous == message) return;
    previous = message;
    blog(LOG_INFO, "[3D Model] Live scene: %s", message.c_str());
}

// Must run from the render thread with graphics available. Release disabled,
// removed, and renamed scene resources instead of retaining hidden captures.
void prune_scene_captures(ModelSource *data, const std::unordered_set<std::string> &wanted)
{
    std::vector<std::string> stale;
    {
        std::lock_guard<std::mutex> lock(data->scene_capture_mutex);
        for (const auto &entry : data->scene_capture_refs)
            if (!wanted.count(entry.first)) stale.push_back(entry.first);
        for (auto it = data->scene_capture_statuses.begin(); it != data->scene_capture_statuses.end();) {
            if (!wanted.count(it->first)) it = data->scene_capture_statuses.erase(it);
            else ++it;
        }
    }
    for (const auto &name : stale) update_capture_showing(data, name, nullptr);
    for (auto it = data->scene_targets.begin(); it != data->scene_targets.end();) {
        if (!wanted.count(it->first)) {
            if (it->second) gs_texrender_destroy(it->second);
            it = data->scene_targets.erase(it);
        } else ++it;
    }
}

void source_destroy(void *opaque)
{
    auto *data = static_cast<ModelSource *>(opaque);
    if (!data) return;
    clear_capture_showing(data);
    obs_enter_graphics();
    release_gpu(data);

    obs_leave_graphics();
    if (data->source) {
        signal_handler_disconnect(obs_source_get_signal_handler(data->source), "rename", source_renamed, data);
        unregister_plugin_source(data->source_name.c_str());
    }
    if (data->undo_snapshot)
        obs_data_release(data->undo_snapshot);
    delete data;
}

// The shader maps normalized model vertices by scale, then persistent
// quaternion, then model translation. Transform a unit world ray inversely
// into the same local coordinates. Its parameter remains world/model units.
double automatic_walk_focus(ModelSource *data,const walk_camera::Pose&camera) {
    constexpr double S=walk_camera::world_scale;
    const auto forward=walk_camera::sightline(camera);
    walk_focus::Ray r{{{camera.position[0]-data->position[0]/S,
                       -camera.position[1]-data->position[1]/S,
                        camera.position[2]-data->position[2]/S}},
                     {{forward[0],-forward[1],forward[2]}}};
    const auto&q=data->orientation;
    const ModelQuaternion inverse{q.w,-q.x,-q.y,-q.z};
    rotate_vector_by_quaternion(r.origin[0],r.origin[1],r.origin[2],inverse);
    rotate_vector_by_quaternion(r.direction[0],r.direction[1],r.direction[2],inverse);
    for(int i=0;i<3;++i) {
        const double scale=data->scale[i];
        if(!std::isfinite(scale)||std::abs(scale)<1e-8)return camera.focus;
        r.origin[i]/=scale;r.direction[i]/=scale;
    }
    std::vector<scene_planes::Plane> planes;
    {std::lock_guard<std::mutex> lock(data->scene_mutex);planes=data->scene_planes;}
    if(auto picked=walk_focus::pick(r,data->mesh,data->walk_focus_bounds,planes))
        return walk_camera::focus_distance(*picked);
    return walk_camera::focus_distance(camera.focus);
}

void source_update(void *opaque, obs_data_t *settings)
{
    auto *data = static_cast<ModelSource *>(opaque);
    // Applying a fresh settings state interrupts an in-flight recall.
    // Never reinterpret a recall/undo or simultaneous pose edit as a lens gesture.
    const bool was_transitioning=data->view_transition_active;
    data->view_transition_active = false;
    data->view_transition_seconds = std::clamp(
        obs_data_get_double(settings, "view_transition_seconds"), 0.1, 10.0);
    ensure_light_angles(settings);
    const bool restoring_snapshot = consume_pending_restore(data->source_name);
    const char *path = obs_data_get_string(settings, "obj_path");
    std::string new_path = path ? path : "";

    // OBS' built-in Defaults button resets every setting, including obj_path.
    // Preserve the loaded model for a normal Defaults reset, but never override
    // an explicit Undo/Redo snapshot: restoring an empty path must unload it.
    if (!restoring_snapshot && new_path.empty() && !data->path.empty()) {
        new_path = data->path;
        obs_data_set_string(settings, "obj_path", data->path.c_str());
    }

    // Keep the currently selected model as the Defaults value as well.
    // OBS' built-in Defaults action applies per-source defaults before calling
    // source_update; without this, the file selector is visually cleared.
    if (!new_path.empty())
        obs_data_set_default_string(settings, "obj_path", new_path.c_str());

    const bool path_changed = new_path != data->path;

    // A genuinely new OBJ path starts with clean source parameters. A reload
    // of the same path never enters this branch, and Undo/Redo restores its
    // exact historical settings without applying defaults.
    if (path_changed && !restoring_snapshot && !new_path.empty()) {
        obs_data_set_double(settings, "position_x", 0.0);
        obs_data_set_double(settings, "position_y", 0.0);
        obs_data_set_double(settings, "position_z", 0.0);
        obs_data_set_double(settings, "rotation_x", 0.0);
        obs_data_set_double(settings, "rotation_y", 0.0);
        obs_data_set_double(settings, "rotation_z", 0.0);
        obs_data_set_int(settings, "rotation_controls_version", 2);
        obs_data_set_double(settings, "orientation_w", 0.0);
        obs_data_set_double(settings, "orientation_x", 1.0);
        obs_data_set_double(settings, "orientation_y", 0.0);
        obs_data_set_double(settings, "orientation_z", 0.0);
        obs_data_set_bool(settings, "autorotate_x", false);
        obs_data_set_bool(settings, "autorotate_y", false);
        obs_data_set_bool(settings, "autorotate_z", false);
        obs_data_set_double(settings, "autorotate_speed_x", 1.0);
        obs_data_set_double(settings, "autorotate_speed_y", 1.0);
        obs_data_set_double(settings, "autorotate_speed_z", 1.0);
        obs_data_set_double(settings, "scale_x", 1.0);
        obs_data_set_double(settings, "scale_y", 1.0);
        obs_data_set_double(settings, "scale_z", 1.0);
        obs_data_set_double(settings, "camera_orbit_x", 0.0);
        obs_data_set_double(settings, "camera_orbit_y", 0.0);
        obs_data_set_double(settings, "camera_zoom", 2.0);
        obs_data_set_double(settings, "camera_height", 0.0);
        obs_data_set_double(settings, "camera_tilt", 0.0);
        obs_data_set_double(settings, "camera_fov", 30.0);
        obs_data_set_double(settings, "camera_pan_x", 0.0);
        obs_data_set_double(settings, "camera_pan_y", 0.0);
        write_walk_settings(settings,walk_camera::Pose{});
        obs_data_set_double(settings,"walk_dolly_focus",walk_camera::default_focus);
        // Ray-travel direction calibrated from the tested light-gizmo
        // orientation so the default main light points toward the model.
        obs_data_set_double(settings, "light_x", -0.63);
        obs_data_set_double(settings, "light_y", -0.36);
        obs_data_set_double(settings, "light_z", 0.78);
        set_light_angles_from_xyz(settings, -0.63, -0.36, 0.78);
        obs_data_set_double(settings, "light_intensity", 4.0);
        obs_data_set_double(settings, "ambient_intensity", 0.9);
        obs_data_set_double(settings, "specular_intensity", 2.0);
        // Do not let an MTL illum=0 flag silently disable the main light.
        obs_data_set_bool(settings, "force_lighting", true);
        obs_data_set_bool(settings, "guide_axis_x", false);
        obs_data_set_bool(settings, "guide_axis_y", false);
        obs_data_set_bool(settings, "guide_axis_z", false);
        obs_data_set_string(settings, "environment_path", "");
        obs_data_set_double(settings, "environment_intensity", 1.0);
        obs_data_set_double(settings, "studio_reflection_intensity", 1.0);
    }

    // Reject invalid environment-map selections before changing the active path.
    // Keep the previous valid map selected and loaded if the user picks a non-image.
    const char *requested_environment = obs_data_get_string(settings, "environment_path");
    const std::string requested_environment_path = requested_environment ? requested_environment : "";
    if (!restoring_snapshot && requested_environment_path != data->environment_path &&
        !requested_environment_path.empty()) {
        QString validation_error;
        if (!is_supported_environment_image(requested_environment_path, validation_error)) {
            const QString message = QStringLiteral("The Environment Map was not changed.\n\nFile: %1\n\n%2")
                .arg(QString::fromStdString(requested_environment_path), validation_error);
            show_message_async(QStringLiteral("3D Model – Invalid Environment Map"), message,
                                QMessageBox::Warning);
            obs_data_set_string(settings, "environment_path", data->environment_path.c_str());
        }
    }

    // Rendering mode is a live source setting; source_create only reads its initial value.
    // Keep the runtime mode synchronized whenever OBS applies Properties or Undo/Redo settings.
    data->rendering_mode.store(static_cast<int>(obs_data_get_int(settings, "rendering_mode")));

    // Settings changes require one fresh frame even when the editor is closed.
    data->snapshot_valid.store(false);

    // Zoom moves the camera with fixed lens. FOV changes both the lens and
    // physical camera distance to preserve the reference plane, just as Orbit
    // does. Saved/explicit poses, Reset, mode switches and Undo remain exact.
    bool dolly_changed=false;
    const bool reset_walk=data->skip_walk_fov_dolly.exchange(false);
    const auto requested_walk=read_walk_settings(settings);
    if(reset_walk||path_changed||restoring_snapshot||was_transitioning||
       data->navigation_mode!=obs_data_get_int(settings,"navigation_mode")||
       !walk_camera::same_viewpoint(data->walk,requested_walk))
        data->walk_focus_valid=false;
    if(!reset_walk&&!path_changed&&!restoring_snapshot&&!was_transitioning&&
       data->navigation_mode==1&&obs_data_get_int(settings,"navigation_mode")==1&&
       walk_camera::same_viewpoint(data->walk,requested_walk)&&
       (std::abs(requested_walk.fov-data->walk.fov)>1e-8 ||
        std::abs(requested_walk.zoom-data->walk.zoom)>1e-8)) {
        // One center-ray pick after independent camera/model movement. During
        // repeated lens edits the updated reference distance stays attached
        // to the chosen point; never recast on every slider tick.
        const double focus=data->walk_focus_valid?data->walk.focus:automatic_walk_focus(data,data->walk);
        const auto zoomed=walk_camera::distance_zoom(data->walk,requested_walk.zoom,focus);
        const auto result=walk_camera::dolly_zoom(zoomed.pose,requested_walk.fov,zoomed.focus);
        write_walk_settings(settings,result.pose);
        data->walk_focus_valid=true;
        dolly_changed=true;
    }
    // Snapshot after new-file defaults and any dolly compensation were applied.
    // Undo restores the previous model and its exact parameters.
    obs_data_t *new_snapshot = create_settings_snapshot(settings);
    if (data->undo_snapshot && !restoring_snapshot &&
        !slider_edit_active(data->source_name))
        record_settings_change(data, data->undo_snapshot, new_snapshot);

    data->path = new_path;
    const char *environment_setting = obs_data_get_string(settings, "environment_path");
    const std::string new_environment_path = environment_setting ? environment_setting : "";
    const bool environment_path_changed = new_environment_path != data->environment_path;
    data->environment_path = new_environment_path;
    data->environment_intensity = static_cast<float>(obs_data_get_double(settings, "environment_intensity"));
    data->studio_reflection_intensity = static_cast<float>(obs_data_get_double(settings, "studio_reflection_intensity"));
    const float old_position[3] = {data->position[0], data->position[1], data->position[2]};
    const float old_rotation[3] = {data->rotation[0], data->rotation[1], data->rotation[2]};
    const float old_settings_rotation[3] = {
        data->settings_rotation[0], data->settings_rotation[1], data->settings_rotation[2]
    };
    const ModelQuaternion old_orientation = data->settings_orientation;
    const float old_scale[3] = {data->scale[0], data->scale[1], data->scale[2]};
    const float old_camera[8] = {data->camera_orbit_x, data->camera_orbit_y, data->camera_zoom, data->camera_fov, data->camera_pan_x, data->camera_pan_y, data->camera_height, data->camera_tilt};
    data->camera_orbit_x = static_cast<float>(obs_data_get_double(settings, "camera_orbit_x"));
    data->camera_orbit_y = static_cast<float>(obs_data_get_double(settings, "camera_orbit_y"));
    data->camera_zoom = static_cast<float>(obs_data_get_double(settings, "camera_zoom"));
    if (data->camera_zoom <= 0.0f) data->camera_zoom = 1.0f;
    data->camera_height = static_cast<float>(obs_data_get_double(settings, "camera_height"));
    data->camera_tilt = static_cast<float>(obs_data_get_double(settings, "camera_tilt"));
    data->camera_fov = static_cast<float>(obs_data_get_double(settings, "camera_fov"));
    if (data->camera_fov < 20.0f || data->camera_fov > 100.0f) data->camera_fov = 30.0f;
    data->camera_pan_x = static_cast<float>(obs_data_get_double(settings, "camera_pan_x"));
    data->camera_pan_y = static_cast<float>(obs_data_get_double(settings, "camera_pan_y"));
    data->navigation_mode=obs_data_get_int(settings,"navigation_mode")==1?1:0;
    data->walk=read_walk_settings(settings);
    data->edge_softening_pixels.store(static_cast<float>(
        std::clamp(obs_data_get_double(settings, "edge_softening_pixels"), 0.0, 5.0)));
    read_scene_planes(data, settings);
    data->preview_show_floor = obs_data_get_bool(settings, "preview_show_floor");
    light_direction_from_settings(settings, data->light_direction);
    data->light_intensity = static_cast<float>(obs_data_get_double(settings, "light_intensity"));
    data->ambient_intensity = static_cast<float>(obs_data_get_double(settings, "ambient_intensity"));
    data->specular_intensity = static_cast<float>(obs_data_get_double(settings, "specular_intensity"));
    const bool next_lightmaps=obs_data_get_bool(settings,"use_unreal_lightmaps");
    const float next_lm_intensity=static_cast<float>(std::clamp(obs_data_get_double(settings,"unreal_lightmap_intensity"),0.0,10.0));
    if(data->use_unreal_lightmaps.exchange(next_lightmaps)!=next_lightmaps)
        data->snapshot_valid.store(false);
    if(data->unreal_lightmap_intensity.exchange(next_lm_intensity)!=next_lm_intensity)
        data->snapshot_valid.store(false);
    const bool next_force_lighting = obs_data_get_bool(settings, "force_lighting");
    if (data->force_lighting.exchange(next_force_lighting) != next_force_lighting)
        data->snapshot_valid.store(false);
    data->lighting_diagnostics_logged = false;
    data->target_readback_logged = false;
    
    data->guide_axis_enabled[0] = obs_data_get_bool(settings, "guide_axis_x");
    data->guide_axis_enabled[1] = obs_data_get_bool(settings, "guide_axis_y");
    data->guide_axis_enabled[2] = obs_data_get_bool(settings, "guide_axis_z");
    for (int i = 0; i < 3; ++i) {
        const char *p = i == 0 ? "position_x" : i == 1 ? "position_y" : "position_z";
        const char *r = i == 0 ? "rotation_x" : i == 1 ? "rotation_y" : "rotation_z";
        const char *sc = i == 0 ? "scale_x" : i == 1 ? "scale_y" : "scale_z";
        const char *enabled_key = i == 0 ? "autorotate_x" : i == 1 ? "autorotate_y" : "autorotate_z";
        const char *speed_key = i == 0 ? "autorotate_speed_x" : i == 1 ? "autorotate_speed_y" : "autorotate_speed_z";
        data->position[i] = static_cast<float>(obs_data_get_double(settings, p));
        data->rotation[i] = static_cast<float>(obs_data_get_double(settings, r));
        data->scale[i] = static_cast<float>(obs_data_get_double(settings, sc));
        if (std::abs(data->scale[i]) < 0.001f) data->scale[i] = 0.001f;
        data->autorotate_enabled[i].store(obs_data_get_bool(settings, enabled_key));
        data->autorotate_speed[i] = static_cast<float>(obs_data_get_double(settings, speed_key));
    }

    const bool euler_changed =
        old_settings_rotation[0] != data->rotation[0] ||
        old_settings_rotation[1] != data->rotation[1] ||
        old_settings_rotation[2] != data->rotation[2];
    const char *orientation_keys[] = {
        "orientation_w", "orientation_x", "orientation_y", "orientation_z"
    };
    bool has_saved_orientation = true;
    for (const char *key : orientation_keys)
        has_saved_orientation = has_saved_orientation && obs_data_has_user_value(settings, key);

    const ModelQuaternion incoming_orientation =
        quaternion_from_settings(settings, data->rotation);
    const bool quaternion_changed = has_saved_orientation &&
        (std::abs(incoming_orientation.w - old_orientation.w) > 1e-8 ||
         std::abs(incoming_orientation.x - old_orientation.x) > 1e-8 ||
         std::abs(incoming_orientation.y - old_orientation.y) > 1e-8 ||
         std::abs(incoming_orientation.z - old_orientation.z) > 1e-8);

    if (quaternion_changed || path_changed || restoring_snapshot || !has_saved_orientation) {
        data->orientation = incoming_orientation;
    } else if (euler_changed) {
        // These controls are relative rotations around the model's own axes.
        // Post-multiplication keeps the axes orthogonal at every orientation,
        // including the positions where an Euler representation would lock.
        constexpr double degreesToRadians = 0.01745329251994329577;
        for (int axis = 0; axis < 3; ++axis) {
            double deltaDegrees = std::remainder(
                static_cast<double>(data->rotation[axis] - old_settings_rotation[axis]), 360.0);
            if (std::abs(deltaDegrees) < 1e-10)
                continue;
            const double halfAngle = deltaDegrees * degreesToRadians * 0.5;
            const double sine = std::sin(halfAngle);
            ModelQuaternion delta;
            delta.w = std::cos(halfAngle);
            if (axis == 0) delta.x = sine;
            else if (axis == 1) delta.y = sine;
            else delta.z = sine;
            data->orientation = multiply_quaternion(data->orientation, delta);
        }
    } else {
        // No rotation control changed. Keep the live quaternion (which may
        // have advanced through autorotation) during unrelated settings updates.
        data->rotation[0] = old_rotation[0];
        data->rotation[1] = old_rotation[1];
        data->rotation[2] = old_rotation[2];
    }
    write_quaternion_settings(settings, data->orientation);
    for (int axis = 0; axis < 3; ++axis)
        data->settings_rotation[axis] = static_cast<float>(
            obs_data_get_double(settings, axis == 0 ? "rotation_x" :
                                         axis == 1 ? "rotation_y" : "rotation_z"));
    data->settings_orientation = data->orientation;

    bool transform_changed = quaternion_changed || euler_changed;
    const char *axis[] = {"X", "Y", "Z"};
    for (int i = 0; i < 3; ++i) {
        if (old_position[i] != data->position[i]) {

            transform_changed = true;
        }
        if (old_rotation[i] != data->rotation[i]) {

            transform_changed = true;
        }
        if (old_scale[i] != data->scale[i]) {

            transform_changed = true;
        }
    }
    const char *camera_names[] = {"Orbit X", "Orbit Y", "Zoom", "Field of View", "Pan X", "Pan Y", "Height", "Tilt"};
    const float new_camera[8] = {data->camera_orbit_x, data->camera_orbit_y, data->camera_zoom, data->camera_fov, data->camera_pan_x, data->camera_pan_y, data->camera_height, data->camera_tilt};
    for (int i = 0; i < 8; ++i) {
        if (old_camera[i] != new_camera[i]) {
            transform_changed = true;
        }
    }
    if (transform_changed) {
        data->walk_focus_valid=false;
        //      "[3D Model] Active transform: position=(%.4f, %.4f, %.4f) px, rotation=(%.4f, %.4f, %.4f) deg, scale=(%.4f, %.4f, %.4f).",
        //      data->position[0], data->position[1], data->position[2],
        //      data->rotation[0], data->rotation[1], data->rotation[2],
        //      data->scale[0], data->scale[1], data->scale[2]);
    }
    if (environment_path_changed) {
        obs_enter_graphics();
        load_environment_map(data);
        obs_leave_graphics();
    }
    if (path_changed) {

        obs_enter_graphics();
        const bool loaded = reload_model_gpu(data);
        obs_leave_graphics();
        if (!loaded) {
            const QString message = QStringLiteral("The selected model could not be loaded.\n\nFile: %1\n\nReason: %2")
                .arg(QString::fromStdString(data->path),
                     QString::fromStdString(data->error.empty() ? "Unknown model loading error." : data->error));
            show_message_async(QStringLiteral("3D Model – Model Load Error"), message,
                                QMessageBox::Critical);
        }
    }

    if (data->undo_snapshot)
        obs_data_release(data->undo_snapshot);
    data->undo_snapshot = new_snapshot;
    // Do not call obs_source_update_properties in the video update. A full
    // native dialog reload can race the active FOV widget and freeze OBS.
    // The GUI event loop observes this revision after the source update.
    if(dolly_changed)
        data->camera_ui_revision->fetch_add(1,std::memory_order_release);
    // Publish invalidation after all source settings have been applied.
    data->model_cache_revision.fetch_add(1,std::memory_order_release);
}

uint32_t source_width(void *opaque) { return static_cast<ModelSource *>(opaque)->width; }
uint32_t source_height(void *opaque) { return static_cast<ModelSource *>(opaque)->height; }

// CPU-side mirror of the shader's normal/light transforms. This is diagnostic only:
// it samples the loaded vertex normals and does not change rendering state or geometry.
void log_lighting_normal_diagnostics(ModelSource *data)
{
    if (!data || data->mesh.vertices.empty()) return;

    const float radians = 0.01745329251994329577f;
    auto rotate_axis = [](float &x, float &y, float &z, float angle, int axis) {
        const float sn = std::sin(angle), cs = std::cos(angle);
        if (axis == 0) { const float ny = y * cs - z * sn; z = y * sn + z * cs; y = ny; }
        else if (axis == 1) { const float nx = x * cs + z * sn; z = -x * sn + z * cs; x = nx; }
        else { const float nx = x * cs - y * sn; y = x * sn + y * cs; x = nx; }
    };
    float lx = data->light_direction[0];
    float ly = data->light_direction[1];
    float lz = data->light_direction[2];
    rotate_axis(lx, ly, lz, data->camera_orbit_y * radians, 1);
    rotate_axis(lx, ly, lz, data->camera_orbit_x * radians, 0);
    rotate_axis(lx, ly, lz, data->camera_tilt * radians, 0);
    const float light_length = std::sqrt(lx * lx + ly * ly + lz * lz);
    if (light_length > 1.0e-6f) { lx = -lx / light_length; ly = -ly / light_length; lz = -lz / light_length; }

    const size_t stride = std::max<size_t>(1, data->mesh.vertices.size() / 4096);
    size_t sampled = 0, lit = 0, unlit = 0, camera_front = 0, camera_back = 0, zero_normals = 0;
    double sum_ndotl = 0.0, sum_ndotv = 0.0;
    float min_ndotl = 1.0f, max_ndotl = -1.0f;
    for (size_t i = 0; i < data->mesh.vertices.size(); i += stride) {
        const auto &source = data->mesh.vertices[i].normal;
        float nx = source[0] / std::max(std::abs(data->scale[0]), 0.0001f);
        float ny = source[1] / std::max(std::abs(data->scale[1]), 0.0001f);
        float nz = source[2] / std::max(std::abs(data->scale[2]), 0.0001f);
        rotate_vector_by_quaternion(nx, ny, nz, data->orientation);
        rotate_axis(nx, ny, nz, data->camera_orbit_y * radians, 1);
        rotate_axis(nx, ny, nz, data->camera_orbit_x * radians, 0);
        rotate_axis(nx, ny, nz, data->camera_tilt * radians, 0);
        const float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (nl < 1.0e-6f) { ++zero_normals; continue; }
        nx /= nl; ny /= nl; nz /= nl;
        const float ndotl = std::clamp(nx * lx + ny * ly + nz * lz, 0.0f, 1.0f);
        const float ndotv = std::clamp(nz, 0.0f, 1.0f);
        ++sampled;
        if (ndotl > 0.001f) ++lit; else ++unlit;
        if (ndotv > 0.001f) ++camera_front; else ++camera_back;
        sum_ndotl += ndotl;
        sum_ndotv += ndotv;
        min_ndotl = std::min(min_ndotl, ndotl);
        max_ndotl = std::max(max_ndotl, ndotl);
    }

    
    data->lighting_diagnostics_logged = true;
}

gs_texture_t *render_selected_scene(ModelSource *data, const std::string &scene_name)
{
    if (!data || scene_name.empty()) return nullptr;
    obs_source_t *scene_source = obs_get_source_by_name(scene_name.c_str());
    if (!scene_source) {
        update_capture_showing(data, scene_name, nullptr);
        scene_capture_status(data, scene_name, "Scene not found: " + scene_name);
        return nullptr;
    }
    if (obs_source_get_type(scene_source) != OBS_SOURCE_TYPE_SCENE ||
        obs_source_removed(scene_source)) {
        update_capture_showing(data, scene_name, nullptr);
        scene_capture_status(data, scene_name, "Removed or non-scene source: " + scene_name);
        obs_source_release(scene_source);
        return nullptr;
    }

    obs_scene_t *scene = obs_scene_from_source(scene_source);
    const char *model_name = data->source ? obs_source_get_name(data->source) : nullptr;
    if (!scene || !model_name || scene_contains_model(scene, model_name)) {
        update_capture_showing(data, scene_name, nullptr);
        scene_capture_status(data, scene_name, "Scene recursion rejected: " + scene_name);
        obs_source_release(scene_source);
        return nullptr;
    }

    update_capture_showing(data, scene_name, scene_source);
    const uint32_t scene_width = obs_source_get_width(scene_source);
    const uint32_t scene_height = obs_source_get_height(scene_source);
    if (!scene_width || !scene_height || scene_width > 8192 || scene_height > 8192) {
        update_capture_showing(data, scene_name, nullptr);
        scene_capture_status(data, scene_name, "Invalid scene dimensions: " + scene_name);
        obs_source_release(scene_source);
        return nullptr;
    }

    auto &target = data->scene_targets[scene_name];
    if (!target) target = gs_texrender_create(GS_RGBA, GS_Z24_S8);
    if (!target) {
        scene_capture_status(data, scene_name, "Render target allocation failed: " + scene_name);
        obs_source_release(scene_source);
        return nullptr;
    }
    gs_texrender_reset(target);
    if (!gs_texrender_begin(target, scene_width, scene_height)) {
        scene_capture_status(data, scene_name, "Render target begin failed: " + scene_name);
        obs_source_release(scene_source);
        return nullptr;
    }
    vec4 clear;
    vec4_zero(&clear);
    gs_clear(GS_CLEAR_COLOR | GS_CLEAR_DEPTH, &clear, 0.0f, 0);
    gs_ortho(0.0f, static_cast<float>(scene_width),
             0.0f, static_cast<float>(scene_height), -2000.0f, 2000.0f);
    // Scene output is composited into a freshly cleared transparent RGBA target
    // each frame. Scene rendering itself remains entirely on the GPU.
    const gs_cull_mode old_cull = gs_get_cull_mode();
    gs_set_cull_mode(GS_NEITHER);
    gs_enable_depth_test(false);
    gs_blend_state_push();
    gs_reset_blend_state();
    gs_enable_blending(true);
    obs_source_video_render(scene_source);
    gs_blend_state_pop();
    gs_set_cull_mode(old_cull);
    gs_texrender_end(target);
    obs_source_release(scene_source);
    gs_texture_t *texture = gs_texrender_get_texture(target);
    scene_capture_status(data, scene_name, texture ? ("Captured '" + scene_name + "' at " +
        std::to_string(scene_width) + "x" + std::to_string(scene_height)) :
        ("No render texture: " + scene_name));
    return texture;
}

void bind_walk_uniforms(ModelSource *data,float radians) {
    gs_effect_set_float(data->param_walk_mode,data->navigation_mode==1?1.0f:0.0f);
    gs_effect_set_float(data->param_walk_x,static_cast<float>(data->walk.position[0]*walk_camera::world_scale));
    gs_effect_set_float(data->param_walk_y,static_cast<float>(data->walk.position[1]*walk_camera::world_scale));
    gs_effect_set_float(data->param_walk_z,static_cast<float>(data->walk.position[2]*walk_camera::world_scale));
    gs_effect_set_float(data->param_walk_yaw,static_cast<float>(data->walk.yaw*radians));
    gs_effect_set_float(data->param_walk_pitch,static_cast<float>(data->walk.pitch*radians));
    gs_effect_set_float(data->param_walk_fov,static_cast<float>(data->walk.fov));
}
void bind_shared_model_uniforms(ModelSource *data, float radians, bool force_lighting)
{
    bind_walk_uniforms(data,radians);
    gs_effect_set_float(data->param_width, static_cast<float>(data->width));
    gs_effect_set_float(data->param_height, static_cast<float>(data->height));
    gs_effect_set_float(data->param_scale_x, 180.0f * data->scale[0]);
    gs_effect_set_float(data->param_scale_y, 180.0f * data->scale[1]);
    gs_effect_set_float(data->param_scale_z, 180.0f * data->scale[2]);
    gs_effect_set_float(data->param_position_x, data->position[0]);
    gs_effect_set_float(data->param_position_y, data->position[1]);
    gs_effect_set_float(data->param_position_z, data->position[2]);
    const ModelQuaternion q = normalize_quaternion(data->orientation);
    vec4 orientation;
    vec4_set(&orientation, static_cast<float>(q.w), static_cast<float>(q.x),
             static_cast<float>(q.y), static_cast<float>(q.z));
    gs_effect_set_vec4(data->param_model_orientation, &orientation);
    gs_effect_set_float(data->param_camera_orbit_x, data->camera_orbit_x * radians);
    gs_effect_set_float(data->param_camera_orbit_y, data->camera_orbit_y * radians);
    gs_effect_set_float(data->param_camera_zoom, data->camera_zoom);
    gs_effect_set_float(data->param_camera_height, data->camera_height);
    gs_effect_set_float(data->param_camera_tilt, data->camera_tilt * radians);
    gs_effect_set_float(data->param_camera_fov, data->camera_fov);
    gs_effect_set_float(data->param_camera_pan_x, data->camera_pan_x);
    gs_effect_set_float(data->param_camera_pan_y, data->camera_pan_y);
    gs_effect_set_float(data->param_light_x, data->light_direction[0]);
    gs_effect_set_float(data->param_light_y, data->light_direction[1]);
    gs_effect_set_float(data->param_light_z, data->light_direction[2]);
    gs_effect_set_float(data->param_light_intensity, data->light_intensity);
    gs_effect_set_float(data->param_ambient_intensity, data->ambient_intensity);
    gs_effect_set_float(data->param_specular_intensity, data->specular_intensity);
    gs_effect_set_float(data->param_force_lighting,
                        force_lighting ? 1.0f : 0.0f);
    gs_effect_set_texture(data->param_environment_tex,
                          data->environment_texture ? data->environment_texture : data->fallback_texture);
    gs_effect_set_float(data->param_use_environment, data->environment_texture ? 1.0f : 0.0f);
    gs_effect_set_float(data->param_environment_intensity, data->environment_intensity);
    gs_effect_set_float(data->param_studio_reflection_intensity, data->studio_reflection_intensity);
}

// A low-resolution, cached scene reflection probe. Captures six directions
// into an ordinary 2D atlas (OBS 28-compatible), without external assets.
struct ProbeFace {
    std::array<float,3> center;
    float yaw;
    float pitch;
};
bool draw_model_materials(ModelSource *data,float radians,bool frame_force_lighting,
                          bool frame_lightmaps,float frame_lightmap_intensity,
                          const ProbeFace *capture=nullptr)
{
    bool model_pass = false;
    for (const auto &material : data->render_materials) {
        // OBS clears effect parameter values at technique end; rebind the
        // shared model state before each material technique.
        if(capture && material.material.gltf_alpha_mode==3) continue;
        bind_shared_model_uniforms(data, radians, frame_force_lighting);
        auto *probe_texture=(!capture&&frame_lightmaps&&data->reflection_probe_valid&&data->reflection_probe_filtered)
            ? gs_texrender_get_texture(data->reflection_probe_filtered) : nullptr;
        gs_effect_set_float(data->param_probe_capture,capture?1.0f:0.0f);
        gs_effect_set_float(data->param_use_reflection_probe,probe_texture?1.0f:0.0f);
        gs_effect_set_texture(data->param_reflection_probe_tex,probe_texture?probe_texture:data->fallback_texture);
        if(capture) {
            // The six cameras see the very same scene geometry and baked
            // textures, with no view-dependent secondary specular or recursion.
            gs_effect_set_float(data->param_width,256.0f);
            gs_effect_set_float(data->param_height,256.0f);
            gs_effect_set_float(data->param_walk_mode,1.0f);
            gs_effect_set_float(data->param_walk_x,capture->center[0]);
            gs_effect_set_float(data->param_walk_y,capture->center[1]);
            gs_effect_set_float(data->param_walk_z,capture->center[2]);
            gs_effect_set_float(data->param_walk_yaw,capture->yaw);
            gs_effect_set_float(data->param_walk_pitch,capture->pitch);
            gs_effect_set_float(data->param_walk_fov,90.0f);
            gs_effect_set_float(data->param_specular_intensity,0.0f);
            gs_effect_set_float(data->param_studio_reflection_intensity,0.0f);
            gs_effect_set_float(data->param_use_environment,0.0f);
            gs_effect_set_texture(data->param_environment_tex,data->fallback_texture);
        }
        vec4 diffuse;
        vec4_set(&diffuse, material.material.diffuse[0], material.material.diffuse[1],
                 material.material.diffuse[2], 1.0f);
        vec4 ambient_color, specular_color, emissive_color;
        vec4_set(&ambient_color, material.material.ambient[0], material.material.ambient[1], material.material.ambient[2], 1.0f);
        vec4_set(&specular_color, material.material.specular[0], material.material.specular[1], material.material.specular[2], 1.0f);
        vec4_set(&emissive_color, material.material.emissive[0], material.material.emissive[1], material.material.emissive[2], 1.0f);
        gs_effect_set_vec4(data->param_ambient_color, &ambient_color);
        gs_effect_set_vec4(data->param_specular_color, &specular_color);
        gs_effect_set_vec4(data->param_emissive_color, &emissive_color);
        gs_effect_set_texture(data->param_emissive_tex, material.emissive_texture ? material.emissive_texture : data->fallback_texture);
        gs_effect_set_float(data->param_use_emissive_map, material.emissive_texture ? 1.0f : 0.0f);
        gs_effect_set_texture(data->param_occlusion_tex,material.occlusion_texture?material.occlusion_texture:data->fallback_texture);
        gs_effect_set_float(data->param_use_occlusion,material.occlusion_texture?1.0f:0.0f);
        gs_effect_set_float(data->param_occlusion_strength,material.material.occlusion_strength);
        gs_effect_set_texture(data->param_lightmap_tex,material.lightmap_texture?material.lightmap_texture:data->fallback_texture);
        gs_effect_set_float(data->param_use_lightmap,frame_lightmaps&&material.lightmap_texture?1.0f:0.0f);
        gs_effect_set_float(data->param_lightmap_intensity,frame_lightmap_intensity);
        vec4 lm_scale,lm_add;
        vec4_set(&lm_scale,material.lightmap.scale[0],material.lightmap.scale[1],material.lightmap.scale[2],material.lightmap.scale[3]);
        vec4_set(&lm_add,material.lightmap.add[0],material.lightmap.add[1],material.lightmap.add[2],material.lightmap.add[3]);
        gs_effect_set_vec4(data->param_lightmap_scale,&lm_scale);
        gs_effect_set_vec4(data->param_lightmap_add,&lm_add);
        const auto &ds=material.lightmap.directionality_scale;
        const auto &da=material.lightmap.directionality_add;
        vec4 dir_scale,dir_add;
        vec4_set(&dir_scale,ds[0],ds[1],ds[2],ds[3]);
        vec4_set(&dir_add,da[0],da[1],da[2],da[3]);
        gs_effect_set_vec4(data->param_lightmap_directionality_scale,&dir_scale);
        gs_effect_set_vec4(data->param_lightmap_directionality_add,&dir_add);
        gs_effect_set_float(data->param_use_lightmap_directionality,
            frame_lightmaps&&material.lightmap_texture&&material.lightmap.has_directionality?1.0f:0.0f);
        gs_effect_set_float(data->param_gltf_alpha_mode, static_cast<float>(material.material.gltf_alpha_mode));
        gs_effect_set_float(data->param_alpha_cutoff, material.material.alpha_cutoff);
        gs_set_cull_mode(material.material.double_sided ? GS_NEITHER : GS_BACK);
        gs_effect_set_float(data->param_shininess, material.material.shininess);
        gs_effect_set_float(data->param_optical_density, material.material.optical_density);
        gs_effect_set_float(data->param_illumination_model, static_cast<float>(material.material.illumination_model));
        gs_effect_set_float(data->param_has_ambient, material.material.has_ambient ? 1.0f : 0.0f);
        gs_effect_set_float(data->param_has_specular, material.material.has_specular ? 1.0f : 0.0f);
        gs_effect_set_float(data->param_has_emissive, material.material.has_emissive ? 1.0f : 0.0f);
        gs_effect_set_float(data->param_has_shininess, material.material.has_shininess ? 1.0f : 0.0f);
        gs_effect_set_float(data->param_has_optical_density, material.material.has_optical_density ? 1.0f : 0.0f);
        gs_effect_set_float(data->param_has_roughness, material.material.has_roughness ? 1.0f : 0.0f);
        gs_effect_set_vec4(data->param_diffuse_color, &diffuse);
        gs_effect_set_float(data->param_opacity, material.material.opacity);
        gs_effect_set_float(data->param_use_texture, material.texture ? 1.0f : 0.0f);
        gs_effect_set_texture(data->param_diffuse_tex,
                              material.texture ? material.texture : data->fallback_texture);
        gs_effect_set_float(data->param_use_normal_map, material.normal_texture ? 1.0f : 0.0f);
        gs_effect_set_texture(data->param_normal_tex, material.normal_texture ? material.normal_texture : data->fallback_texture);
        gs_effect_set_float(data->param_metallic, material.material.metallic);
        gs_effect_set_float(data->param_roughness, material.material.roughness);
        gs_effect_set_float(data->param_use_metallic_map, material.metallic_texture ? 1.0f : 0.0f);
        gs_effect_set_float(data->param_use_roughness_map, material.roughness_texture ? 1.0f : 0.0f);
        if (!data->shader_materials_logged) {
            
        }
        gs_effect_set_texture(data->param_metallic_tex,
                              material.metallic_texture ? material.metallic_texture : data->fallback_texture);
        gs_effect_set_texture(data->param_roughness_tex,
                              material.roughness_texture ? material.roughness_texture : data->fallback_texture);
        while (gs_effect_loop(data->effect, "Custom1")) {
            gs_load_vertexbuffer(material.vertex_buffer);
            gs_draw(GS_TRIS, 0, material.vertex_count);
            model_pass = true;
        }
    }
    return model_pass;
}

// Build seam-aware GGX roughness levels on the GPU only when the scene
// probe changes. Never sample the atlas while writing to it.
bool prefilter_reflection_probe(ModelSource *data)
{
    auto *raw=gs_texrender_get_texture(data->reflection_probe_target);
    if(!raw) return false;
    if(!data->reflection_probe_filtered)
        data->reflection_probe_filtered=gs_texrender_create(GS_RGBA,GS_ZS_NONE);
    if(!data->reflection_probe_filtered) return false;
    gs_texrender_reset(data->reflection_probe_filtered);
    if(!gs_texrender_begin(data->reflection_probe_filtered,384,496)) return false;
    auto old_cull=gs_get_cull_mode();
    gs_set_cull_mode(GS_NEITHER);
    gs_blend_state_push();
    gs_enable_blending(false);
    gs_enable_depth_test(false);
    vec4 clear;
    vec4_zero(&clear);
    gs_clear(GS_CLEAR_COLOR,&clear,0.0f,0);
    const int sizes[5]={128,64,32,16,8};
    const float roughness[5]={0.16f,0.35f,0.55f,0.75f,1.0f};
    int offset=0;
    bool complete=true;
    for(int i=0;i<5;++i) {
        const int w=sizes[i]*3,h=sizes[i]*2;
        gs_set_viewport(0,offset,w,h);
        gs_ortho(0.0f,static_cast<float>(w),0.0f,static_cast<float>(h),-1.0f,1.0f);
        gs_effect_set_texture(data->param_reflection_probe_tex,raw);
        gs_effect_set_float(data->param_probe_filter_roughness,roughness[i]);
        bool pass=false;
        while(gs_effect_loop(data->effect,"ProbeFilter")) {
            gs_draw_sprite(raw,0,static_cast<uint32_t>(w),static_cast<uint32_t>(h));
            pass=true;
        }
        complete=complete&&pass;
        offset+=h;
    }
    gs_blend_state_pop();
    gs_set_cull_mode(old_cull);
    gs_texrender_end(data->reflection_probe_filtered);
    return complete&&gs_texrender_get_texture(data->reflection_probe_filtered)!=nullptr;
}

void update_reflection_probe(ModelSource *data,float radians,bool frame_lightmaps,float intensity,
                             std::chrono::steady_clock::time_point now, bool settled_after_motion)
{
    if(!frame_lightmaps||data->studio_reflection_intensity<=0.0f||
       !std::any_of(data->render_materials.begin(),data->render_materials.end(),
                    [](const auto &m){return m.lightmap_texture!=nullptr;})) return;
    std::array<float,3> center{{data->position[0],-data->position[1],data->position[2]}};
    if(data->navigation_mode==1) {
        for(size_t i=0;i<3;++i)
            center[i]=static_cast<float>(data->walk.position[i]*walk_camera::world_scale);
    }
    const auto q=normalize_quaternion(data->orientation);
    const std::array<float,14> state{{center[0],center[1],center[2],data->scale[0],data->scale[1],data->scale[2],
        data->position[0],data->position[1],data->position[2],static_cast<float>(q.w),static_cast<float>(q.x),
        static_cast<float>(q.y),static_cast<float>(q.z),intensity}};
    bool dirty=!data->reflection_probe_valid;
    if(data->reflection_probe_valid) {
        float motion=0;
        for(size_t i=0;i<3;++i) {
            const float d=state[i]-data->reflection_probe_state[i];motion+=d*d;
        }
        dirty=motion>64.0f;
        for(size_t i=3;i<state.size();++i)
            dirty=dirty||std::abs(state[i]-data->reflection_probe_state[i])>0.001f;
    }
    if(!dirty) return;
    // At most one 6-face capture per 750 ms, only when position, model
    // transform, or baked exposure changes. No captures on pure look/orbit.
    if(!settled_after_motion && data->reflection_probe_attempted &&
       now-data->reflection_probe_time<std::chrono::milliseconds(750)) return;
    data->reflection_probe_attempted=true;
    data->reflection_probe_time=now;
    if(!data->reflection_probe_target)
        data->reflection_probe_target=gs_texrender_create(GS_RGBA,GS_Z24_S8);
    if(!data->reflection_probe_target) return;
    gs_texrender_reset(data->reflection_probe_target);
    constexpr int face=256;
    if(!gs_texrender_begin(data->reflection_probe_target,face*3,face*2)) return;
    data->reflection_probe_valid=false;
    const auto old_cull=gs_get_cull_mode();
    gs_blend_state_push();
    gs_enable_blending(false);
    gs_enable_depth_test(true);
    gs_depth_function(GS_GREATER);
    vec4 clear;
    vec4_zero(&clear);
    gs_clear(GS_CLEAR_COLOR|GS_CLEAR_DEPTH,&clear,0.0f,0);
    constexpr float halfpi=1.5707963267948966f;
    const float yaws[6]={0.0f,halfpi,2.0f*halfpi,-halfpi,0.0f,0.0f};
    const float pitches[6]={0.0f,0.0f,0.0f,0.0f,-halfpi,halfpi};
    bool complete=true;
    for(int i=0;i<6;++i) {
        gs_set_viewport((i%3)*face,(i/3)*face,face,face);
        ProbeFace camera{center,yaws[i],pitches[i]};
        if(!draw_model_materials(data,radians,false,true,intensity,&camera)) complete=false;
    }
    gs_blend_state_pop();
    gs_set_cull_mode(old_cull);
    gs_texrender_end(data->reflection_probe_target);
    data->reflection_probe_valid=complete&&prefilter_reflection_probe(data);
    ++data->reflection_probe_generation;
    data->reflection_probe_state=state;
    if(data->reflection_probe_valid)
        blog(LOG_INFO,"[3D Model][Reflection] Scene probe 6x256 captured and 5 GGX roughness levels filtered, position=(%.2f %.2f %.2f)",center[0],center[1],center[2]);
    else
        blog(LOG_WARNING,"[3D Model][Reflection] Scene probe/prefilter unavailable; using studio fallback");
}

// Model depth must be generated using the exact same mesh projection,
// culling, alpha coverage, reversed depth function and depth range as the
// shaded color. Never draw the live plane into either static cache.
bool draw_static_model_depth(ModelSource *data,float radians)
{
    bool drew=false;
    gs_blend_state_push();
    gs_enable_blending(false);
    for(const auto &material:data->render_materials) {
        bind_shared_model_uniforms(data,radians,false);
        vec4 diffuse;
        vec4_set(&diffuse,material.material.diffuse[0],material.material.diffuse[1],material.material.diffuse[2],1.0f);
        gs_effect_set_vec4(data->param_diffuse_color,&diffuse);
        gs_effect_set_float(data->param_opacity,material.material.opacity);
        gs_effect_set_float(data->param_gltf_alpha_mode,static_cast<float>(material.material.gltf_alpha_mode));
        gs_effect_set_float(data->param_alpha_cutoff,material.material.alpha_cutoff);
        gs_effect_set_float(data->param_use_texture,material.texture?1.0f:0.0f);
        gs_effect_set_texture(data->param_diffuse_tex,material.texture?material.texture:data->fallback_texture);
        gs_set_cull_mode(material.material.double_sided?GS_NEITHER:GS_BACK);
        while(gs_effect_loop(data->effect,"ModelDepth")) {
            gs_load_vertexbuffer(material.vertex_buffer);
            gs_draw(GS_TRIS,0,material.vertex_count);
            drew=true;
        }
    }
    gs_blend_state_pop();
    return drew;
}

bool begin_static_model_target(gs_texrender_t *target,ModelSource *data,float depth_range)
{
    if(!target) return false;
    gs_texrender_reset(target);
    if(!gs_texrender_begin(target,data->width,data->height)) return false;
    vec4 clear;
    vec4_zero(&clear);
    gs_clear(GS_CLEAR_COLOR|GS_CLEAR_DEPTH,&clear,0.0f,0);
    gs_ortho(0.0f,static_cast<float>(data->width),0.0f,static_cast<float>(data->height),-depth_range,depth_range);
    gs_enable_depth_test(true);
    gs_depth_function(GS_GREATER);
    gs_set_cull_mode(GS_BACK);
    return true;
}

bool prepare_static_model_cache(ModelSource *data,float radians,bool force,bool baked,float intensity,float depth_range)
{
    const uint64_t revision=data->model_cache_revision.load(std::memory_order_acquire);
    if(data->model_cache_valid && data->model_cache_built_revision==revision &&
       data->model_cache_probe_generation==data->reflection_probe_generation &&
       data->model_cache_width==data->width && data->model_cache_height==data->height &&
       data->model_cache_depth_range==depth_range && data->snapshot_valid.load()) {
        ++data->model_cache_reuses;
        if(data->model_cache_reuses==1||data->model_cache_reuses%300==0)
            blog(LOG_INFO,"[3D Model][StaticCache] Reused model RGB/depth for %llu frames; only live scene planes rendered",
                 static_cast<unsigned long long>(data->model_cache_reuses));
        return true;
    }
    if(data->model_cache_failed) return false; // no repeated allocation failure this model
    data->model_cache_valid=false;
    if(!data->model_color_cache) data->model_color_cache=gs_texrender_create(GS_RGBA,GS_Z24_S8);
    if(!data->model_depth_cache) data->model_depth_cache=gs_texrender_create(GS_R32F,GS_Z24_S8);
    bool color_ok=false,depth_ok=false;
    auto cull=gs_get_cull_mode();
    if(begin_static_model_target(data->model_color_cache,data,depth_range)) {
        color_ok=draw_model_materials(data,radians,force,baked,intensity);
        gs_texrender_end(data->model_color_cache);
    }
    if(color_ok && begin_static_model_target(data->model_depth_cache,data,depth_range)) {
        depth_ok=draw_static_model_depth(data,radians);
        gs_texrender_end(data->model_depth_cache);
    }
    gs_set_cull_mode(cull);
    gs_enable_depth_test(false);
    data->model_cache_valid=color_ok&&depth_ok&&gs_texrender_get_texture(data->model_color_cache)&&
        gs_texrender_get_texture(data->model_depth_cache);
    if(!data->model_cache_valid) {
        data->model_cache_failed=true;
        blog(LOG_WARNING,"[3D Model][StaticCache] RGB/depth cache unavailable; using original full scene renderer");
        return false;
    }
    data->model_cache_width=data->width;
    data->model_cache_height=data->height;
    data->model_cache_depth_range=depth_range;
    data->model_cache_built_revision=revision;
    data->model_cache_probe_generation=data->reflection_probe_generation;
    data->model_cache_reuses=0;
    blog(LOG_INFO,"[3D Model][StaticCache] Model color + depth rasterized once (%ux%u); %zu batches cached; live planes remain per-frame",
         data->width,data->height,data->render_materials.size());
    return true;
}

bool copy_static_model_color(ModelSource *data)
{
    auto *tex=gs_texrender_get_texture(data->model_color_cache);
    if(!tex) return false;
    gs_enable_depth_test(false);
    gs_set_cull_mode(GS_NEITHER);
    gs_blend_state_push();
    gs_enable_blending(false);
    gs_effect_set_texture(data->param_target_tex,tex);
    bool copied=false;
    while(gs_effect_loop(data->effect,"ModelCacheCopy")) {
        gs_draw_sprite(tex,0,data->width,data->height);
        copied=true;
    }
    gs_blend_state_pop();
    gs_enable_depth_test(true);
    gs_depth_function(GS_GREATER);
    gs_set_cull_mode(GS_BACK);
    return copied;
}

void source_render(void *opaque, gs_effect_t *)
{
    auto *data = static_cast<ModelSource *>(opaque);
    if (!data) return;
    if (!data->target || !data->effect || data->render_materials.empty() || !data->vertex_count) {
        prune_scene_captures(data, {});
        return;
    }

    // OBS output always samples the last completed model render. While the
    // Properties dialog is open, refresh that render at 30 FPS; otherwise keep
    // the cached image indefinitely. The editor and OBS output share this
    // callback, so whichever render call arrives first performs the refresh.
    SourceRenderGuard render_guard(data);
    if (!render_guard.entered) return;
    const gs_cull_mode caller_cull_mode = gs_get_cull_mode();
    const float frame_softening = data->edge_softening_pixels.load(std::memory_order_relaxed);
    const auto now = std::chrono::steady_clock::now();
    const int requested_view = data->pending_view_slot.exchange(-1);
    if (requested_view >= 0 && requested_view < 3) {
        obs_data_t *settings = obs_source_get_settings(data->source);
        if (settings) {
            if (obs_data_get_bool(settings, ("view" + std::to_string(requested_view + 1) + "_valid").c_str())) {
                data->view_transition_start = current_view_pose(data);
                data->view_transition_target = read_view_slot(settings, requested_view);
                data->view_transition_time = now;
                data->view_transition_seconds = std::clamp(obs_data_get_double(settings, "view_transition_seconds"), 0.1, 10.0);
                data->view_transition_active = true;
                if(data->view_transition_start.navigation_mode!=data->view_transition_target.navigation_mode) {
                    apply_view_pose(data,data->view_transition_target);
                    data->view_transition_active=false;
                    data->snapshot_valid.store(false);
                    persist_current_view(data);
                }
            }
            obs_data_release(settings);
        }
    }
    constexpr auto snapshotInterval = std::chrono::milliseconds(33);
    const bool editorOpen = data->properties_open &&
        data->properties_open->load();
    const bool continuousMode = data->rendering_mode.load() == 0;
    std::vector<scene_planes::Plane> planes;
    {
        std::lock_guard<std::mutex> lock(data->scene_mutex);
        planes = data->scene_planes;
    }
    planes.erase(std::remove_if(planes.begin(), planes.end(),
        [](const scene_planes::Plane &p) { return !p.active(); }), planes.end());
    const bool liveScene = !planes.empty();
    const bool model_animated=data->autorotate_enabled[0].load()||data->autorotate_enabled[1].load()||data->autorotate_enabled[2].load()||data->view_transition_active;
    // The revision also covers mouse drags, WASD/QE, sliders and undo.  Flights
    // and autorotation may change the pose without a settings update.
    const uint64_t motion_revision=data->model_cache_revision.load(std::memory_order_acquire);
    const bool revision_changed=data->motion_observed_revision!=0 &&
        data->motion_observed_revision!=motion_revision;
    data->motion_observed_revision=motion_revision;
    if(revision_changed||model_animated) data->motion_last_change=now;
    const bool motion_active=model_animated||
        (data->motion_last_change.time_since_epoch().count()!=0 &&
         now-data->motion_last_change<std::chrono::milliseconds(200));
    const bool settled_after_motion=data->motion_render_active&&!motion_active;
    if(motion_active&&!data->motion_render_active) {
        data->motion_render_frames=0;
        data->motion_begin=now;
        blog(LOG_INFO,"[3D Model][Motion] Interactive rendering: single model pass; cache/probe refresh deferred");
    }
    if(settled_after_motion) {
        const double seconds=std::chrono::duration<double>(now-data->motion_begin).count();
        blog(LOG_INFO,"[3D Model][Motion] Settled after %.2fs; %llu interactive render calls; rebuilding full-quality cache/probe if dirty",
             seconds,static_cast<unsigned long long>(data->motion_render_frames));
    }
    data->motion_render_active=motion_active;
    if(motion_active) ++data->motion_render_frames;
    std::unordered_set<std::string> wanted;
    for (const auto &plane : planes) {
        if (!plane.name.empty() && plane.debug_mode != 2) wanted.insert(plane.name);
    }
    prune_scene_captures(data, wanted);
    const bool refreshSnapshot = !data->snapshot_valid.load() || continuousMode || liveScene || model_animated || motion_active || settled_after_motion ||
        (editorOpen && (data->last_snapshot_time.time_since_epoch().count() == 0 ||
         now - data->last_snapshot_time >= snapshotInterval));
    if (!refreshSnapshot) {
        gs_texture_t *cachedTexture = gs_texrender_get_texture(data->target);
        if (cachedTexture) {
            gs_set_cull_mode(GS_NEITHER);
            gs_effect_set_float(data->param_width, static_cast<float>(data->width));
            gs_effect_set_float(data->param_height, static_cast<float>(data->height));
            gs_effect_set_float(data->param_edge_softening, frame_softening);
            gs_effect_set_texture(data->param_target_tex, cachedTexture);
            gs_blend_state_push();
            if (frame_softening > 0.0f) {
                gs_enable_blending(true);
                gs_blend_function_separate(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA,
                                           GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
            }
            while (gs_effect_loop(data->effect, "Draw"))
                gs_draw_sprite_subregion(cachedTexture, 0, 0, 0,
                                         data->width, data->height);
            gs_blend_state_pop();
        }
        gs_set_cull_mode(caller_cull_mode);
        return;
    }
    data->last_snapshot_time = now;

    // Capture each distinct live scene once, even when used on multiple planes.
    std::unordered_map<std::string, gs_texture_t *> frame_scenes;
    for (const auto &name : wanted)
        frame_scenes.emplace(name, render_selected_scene(data, name));

    if (data->has_last_render_time) {
        double elapsed = std::chrono::duration<double>(now - data->last_render_time).count();
        // Avoid a large angle jump after OBS has stopped rendering this source.
        elapsed = std::clamp(elapsed, 0.0, 0.25);
        constexpr double degreesToRadians = 0.01745329251994329577;
        for (int axis = 0; axis < 3; ++axis) {
            if (!data->autorotate_enabled[axis].load())
                continue;
            const double angle = data->autorotate_speed[axis] * 360.0 *
                                 (elapsed / 60.0) * degreesToRadians * 0.5;
            ModelQuaternion delta;
            delta.w = std::cos(angle);
            const double sine = std::sin(angle);
            if (axis == 0) delta.x = sine;
            else if (axis == 1) delta.y = sine;
            else delta.z = sine;
            // Autorotation is around fixed world axes, composed onto the
            // current orientation. It never decomposes through Euler angles.
            data->orientation = multiply_quaternion(delta, data->orientation);
        }

    }
    if (data->view_transition_active) {
        const double elapsed = std::chrono::duration<double>(now - data->view_transition_time).count();
        const double linear = std::clamp(elapsed / std::max(data->view_transition_seconds, 0.1), 0.0, 1.0);
        const double eased = linear * linear * (3.0 - 2.0 * linear);
        apply_view_pose(data, view_pose::interpolate(data->view_transition_start,
                                                      data->view_transition_target, eased));
        if (linear >= 1.0) {
            apply_view_pose(data, data->view_transition_target);
            data->view_transition_active = false;
            persist_current_view(data);
        }
    }
    data->last_render_time = now;
    data->has_last_render_time = true;

    gs_rect caller_viewport{};
    matrix4 caller_matrix{};
    gs_get_viewport(&caller_viewport);
    gs_matrix_get(&caller_matrix);
    const bool caller_state_changed = !data->caller_state_logged ||
        std::memcmp(&caller_viewport, &data->last_caller_viewport, sizeof(gs_rect)) != 0 ||
        std::memcmp(&caller_matrix, &data->last_caller_matrix, sizeof(matrix4)) != 0;
    if (caller_state_changed) {
        
        data->last_caller_viewport = caller_viewport;
        data->last_caller_matrix = caller_matrix;
        data->caller_state_logged = true;
    }

    const bool frame_force_lighting = data->force_lighting.load(std::memory_order_relaxed);
    const bool frame_lightmaps=data->use_unreal_lightmaps.load(std::memory_order_relaxed);
    const float frame_lightmap_intensity=data->unreal_lightmap_intensity.load(std::memory_order_relaxed);
    if(!motion_active)
        update_reflection_probe(data,0.01745329251994329577f,frame_lightmaps,frame_lightmap_intensity,now,settled_after_motion);
    scene_depth::Bounds depth_bounds;
    depth_bounds.minimum = {{data->model_bounds_min[0], data->model_bounds_min[1], data->model_bounds_min[2]}};
    depth_bounds.maximum = {{data->model_bounds_max[0], data->model_bounds_max[1], data->model_bounds_max[2]}};
    depth_bounds.scale = {{data->scale[0], data->scale[1], data->scale[2]}};
    depth_bounds.zoom = data->camera_zoom;
    depth_bounds.position_z = data->position[2];
    depth_bounds.camera_height = data->camera_height;
    double max_depth = scene_depth::half_range(depth_bounds);
    for (const auto &plane : planes) {
        depth_bounds.plane_enabled = true;
        depth_bounds.plane_position = {{plane.position[0], plane.position[1], plane.position[2]}};
        depth_bounds.plane_width = plane.width;
        depth_bounds.plane_height = plane.height;
        depth_bounds.plane_yaw_degrees = plane.yaw;
        depth_bounds.plane_pitch_degrees = plane.pitch;
        depth_bounds.plane_roll_degrees = plane.roll;
        max_depth = std::max(max_depth, scene_depth::half_range(depth_bounds));
    }
    const float depth_range = static_cast<float>(max_depth);
    // Only the static snapshot + live-plane case opts in. Camera flights,
    // autorotation and Continuous Rendering retain the original renderer.
    const bool cache_requested=!continuousMode&&liveScene&&!model_animated&&!motion_active;
    const float radians = 0.01745329251994329577f;
    bool use_cached_model=false;
    if(cache_requested)
        use_cached_model=prepare_static_model_cache(data,radians,frame_force_lighting,frame_lightmaps,frame_lightmap_intensity,depth_range);
    else
        data->model_cache_valid=false;

    gs_texrender_reset(data->target);
    if (!gs_texrender_begin(data->target, data->width, data->height)) {
        if (!data->texrender_failure_logged) {
            
            data->texrender_failure_logged = true;
        }
        return;
    }

    if (caller_state_changed) {
        gs_rect internal_viewport{};
        gs_get_viewport(&internal_viewport);
        
    }

    // Keep the pixel-space target; VSModel now applies perspective before this orthographic canvas mapping.
    vec4 clear;
    vec4_zero(&clear);
    gs_clear(GS_CLEAR_COLOR | GS_CLEAR_DEPTH, &clear, 0.0f, 0);
    gs_ortho(0.0f, static_cast<float>(data->width),
             0.0f, static_cast<float>(data->height), -depth_range, depth_range);
    gs_enable_depth_test(true);
    gs_depth_function(GS_GREATER);
    gs_set_cull_mode(GS_BACK);

    if (!motion_active && !data->lighting_diagnostics_logged) {
        
        log_lighting_normal_diagnostics(data);
    }

    // Log the first effective state, then only settled changes after sliders stop.
    // Frequent camera changes and ordinary video frames produce no LM log spam.
    const std::array<float,8> lm_state{{frame_lightmaps?1.0f:0.0f,frame_force_lighting?1.0f:0.0f,
        frame_lightmap_intensity,data->light_intensity,data->ambient_intensity,data->specular_intensity,
        data->studio_reflection_intensity,data->environment_intensity}};
    const auto lm_now=std::chrono::steady_clock::now();
    if(!data->lm_diag_seen || lm_state!=data->lm_diag_state) {
        data->lm_diag_state=lm_state;
        data->lm_diag_changed=lm_now;
        data->lm_diag_pending=true;
    }
    if(data->lm_diag_pending && (!data->lm_diag_seen ||
       lm_now-data->lm_diag_changed>=std::chrono::milliseconds(250))) {
        size_t active=0,unlit=0,fallback=0;
        for(const auto &m:data->render_materials) {
            if(m.material.illumination_model==0 && !frame_force_lighting) ++unlit;
            else if(frame_lightmaps&&m.lightmap_texture) ++active;
            else ++fallback;
        }
        blog(LOG_INFO,"[3D Model][LM] render state Baked=%d Force=%d intensity=%.3f main=%.3f ambient=%.3f specular=%.3f studio=%.3f environment=%.3f activeBatches=%zu unlit=%zu fallback=%zu",
             int(frame_lightmaps),int(frame_force_lighting),frame_lightmap_intensity,data->light_intensity,
             data->ambient_intensity,data->specular_intensity,data->studio_reflection_intensity,data->environment_intensity,active,unlit,fallback);
        data->lm_diag_seen=true;
        data->lm_diag_pending=false;
    }
    bool model_pass=false;
    if(use_cached_model) {
        model_pass=copy_static_model_color(data);
        if(!model_pass) {
            use_cached_model=false;
            data->model_cache_valid=false;
            data->model_cache_failed=true;
            blog(LOG_WARNING,"[3D Model][StaticCache] Color blit failed; using original model pass");
        }
    }
    if(!use_cached_model)
        model_pass=draw_model_materials(data,radians,frame_force_lighting,frame_lightmaps,frame_lightmap_intensity);
    gs_set_cull_mode(GS_BACK);
    // Draw distant centres first for overlapping translucent scene textures.
    // The existing per-pixel depth test still determines desk/model occlusion.
    const auto center_depth = [&](const scene_planes::Plane &p) {
        float x = p.position[0] * data->scale[0] * 180.0f;
        float y = p.position[1] * data->scale[1] * 180.0f;
        float z = p.position[2] * data->scale[2] * 180.0f;
        rotate_vector_by_quaternion(x, y, z, data->orientation);
        if(data->navigation_mode==1) {
            const auto v=walk_camera::view(data->walk,x+data->position[0],y+data->position[1],z+data->position[2]);
            return static_cast<float>(-v[2]); // far-to-near in reversed-depth Walk mode
        }
        const auto rotate_x = [&](float angle) {
            const float c = std::cos(angle), sn = std::sin(angle);
            const float ny = y * c - z * sn;
            z = y * sn + z * c; y = ny;
        };
        const float orbit_y = data->camera_orbit_y * radians;
        z = -x * std::sin(orbit_y) + z * std::cos(orbit_y);
        rotate_x(data->camera_orbit_x * radians);
        rotate_x(data->camera_tilt * radians);
        return z;
    };
    std::stable_sort(planes.begin(), planes.end(), [&](const auto &a, const auto &b) {
        if ((a.debug_mode != 0) != (b.debug_mode != 0))
            return a.debug_mode == 0;
        // Existing reversed ordering (GS_GREATER) treats larger projected Z as front.
        return center_depth(a) < center_depth(b);
    });
    for (const auto &plane : planes) {
        bind_walk_uniforms(data,radians);
        auto it = frame_scenes.find(plane.name);
        gs_texture_t *live_scene_texture = it == frame_scenes.end() ? nullptr : it->second;
        if ((!live_scene_texture && plane.debug_mode != 2) || !data->scene_plane_vertices) continue;
        const auto &scene_position = plane.position;
        const auto scene_plane_width = plane.width, scene_plane_height = plane.height;
        const auto scene_plane_yaw = plane.yaw;
        const auto scene_plane_debug_mode = plane.debug_mode;
        gs_effect_set_texture(data->param_scene_tex, live_scene_texture ? live_scene_texture : data->fallback_texture);
        auto *cached_depth=use_cached_model?gs_texrender_get_texture(data->model_depth_cache):nullptr;
        gs_effect_set_texture(data->param_cached_model_depth_tex,cached_depth?cached_depth:data->fallback_texture);
        gs_effect_set_float(data->param_use_cached_model_depth,cached_depth?1.0f:0.0f);
        gs_effect_set_float(data->param_scene_plane_debug_mode, (float)scene_plane_debug_mode);
        gs_effect_set_float(data->param_scene_plane_width, scene_plane_width);
        gs_effect_set_float(data->param_scene_plane_height, scene_plane_height);
        gs_effect_set_float(data->param_scene_plane_x, scene_position[0]);
        gs_effect_set_float(data->param_scene_plane_y, scene_position[1]);
        gs_effect_set_float(data->param_scene_plane_z, scene_position[2]);
        gs_effect_set_float(data->param_scene_plane_yaw,
                            scene_plane_yaw * radians);
        gs_effect_set_float(data->param_scene_plane_pitch, plane.pitch * radians);
        gs_effect_set_float(data->param_scene_plane_roll, plane.roll * radians);
        gs_effect_set_float(data->param_width, static_cast<float>(data->width));
        gs_effect_set_float(data->param_height, static_cast<float>(data->height));
        // libobs gs_technique_end clears all effect parameter current values.
        // ScenePlane has a different vertex shader from Custom1, so explicitly
        // bind its complete model transform after the preceding OBJ pass.
        gs_effect_set_float(data->param_scale_x, 180.0f * data->scale[0]);
        gs_effect_set_float(data->param_scale_y, 180.0f * data->scale[1]);
        gs_effect_set_float(data->param_scale_z, 180.0f * data->scale[2]);
        gs_effect_set_float(data->param_position_x, data->position[0]);
        gs_effect_set_float(data->param_position_y, data->position[1]);
        gs_effect_set_float(data->param_position_z, data->position[2]);
        gs_effect_set_float(data->param_camera_orbit_x, data->camera_orbit_x * radians);
        gs_effect_set_float(data->param_camera_orbit_y, data->camera_orbit_y * radians);
        gs_effect_set_float(data->param_camera_zoom, data->camera_zoom);
        gs_effect_set_float(data->param_camera_height, data->camera_height);
        gs_effect_set_float(data->param_camera_tilt, data->camera_tilt * radians);
        gs_effect_set_float(data->param_camera_fov, data->camera_fov);
        gs_effect_set_float(data->param_camera_pan_x, data->camera_pan_x);
        gs_effect_set_float(data->param_camera_pan_y, data->camera_pan_y);
        const ModelQuaternion q = normalize_quaternion(data->orientation);
        vec4 orientation;
        vec4_set(&orientation, static_cast<float>(q.w), static_cast<float>(q.x),
                 static_cast<float>(q.y), static_cast<float>(q.z));
        gs_effect_set_vec4(data->param_model_orientation, &orientation);

        // OBS 28 scene textures are premultiplied by normal scene blending.
        // Composite that texture with the matching ONE / INVSRCalpha factors.
        gs_blend_state_push();
        gs_enable_blending(true);
        gs_blend_function_separate(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA,
                                   GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
        if (scene_plane_debug_mode != 0) gs_enable_depth_test(false);
        gs_set_cull_mode(GS_NEITHER);
        while (gs_effect_loop(data->effect, "ScenePlane")) {
            gs_load_vertexbuffer(data->scene_plane_vertices);
            gs_draw(GS_TRIS, 0, 6);
        }
        gs_set_cull_mode(GS_BACK);
        if (scene_plane_debug_mode != 0) gs_enable_depth_test(true);
        gs_blend_state_pop();
    }
    data->shader_materials_logged = true;
    if(data->navigation_mode==0) draw_perspective_guides(data, depth_range);
    gs_enable_depth_test(false);
    gs_set_cull_mode(GS_BACK);
    gs_texrender_end(data->target);
    data->snapshot_valid.store(true);

    if (caller_state_changed) {
        gs_rect restored_viewport{};
        matrix4 restored_matrix{};
        gs_get_viewport(&restored_viewport);
        gs_matrix_get(&restored_matrix);
        const bool matrix_restored = std::memcmp(&caller_matrix, &restored_matrix, sizeof(matrix4)) == 0;

    }

    if (!model_pass && !data->effect_no_pass_logged) {
        
        data->effect_no_pass_logged = true;
    }

    gs_texture_t *texture = gs_texrender_get_texture(data->target);
    if (!texture) {
        if (!data->texture_missing_logged) {
            
            data->texture_missing_logged = true;
        }
        gs_set_cull_mode(caller_cull_mode);
        return;
    }

    if (!data->coordinate_diagnostics_logged) {
        
        data->coordinate_diagnostics_logged = true;
    }

    // One-shot GPU readback: establish whether Custom1 wrote visible pixels
    // into the render target before the final Draw pass samples it.
    // The live-scene path intentionally has no staging/readback. Its target
    // remains GPU-only; the existing one-shot diagnostic remains available
    // for ordinary model-only rendering.
    if (liveScene || motion_active)
        data->target_readback_logged = true;
    if (!data->target_readback_logged) {
        if (!data->readback ||
            gs_stagesurface_get_width(data->readback) != data->width ||
            gs_stagesurface_get_height(data->readback) != data->height) {
            if (data->readback)
                gs_stagesurface_destroy(data->readback);
            data->readback = gs_stagesurface_create(data->width, data->height, GS_RGBA);
        }

        if (!data->readback) {
            
            data->target_readback_logged = true;
        } else {
            gs_stage_texture(data->readback, texture);
            uint8_t *pixels = nullptr;
            uint32_t linesize = 0;
            if (!gs_stagesurface_map(data->readback, &pixels, &linesize)) {
                
                data->target_readback_logged = true;
            } else {
                uint64_t nonzero_alpha = 0;
                uint64_t nonzero_rgb = 0;
                uint64_t sum_r = 0, sum_g = 0, sum_b = 0;
                uint64_t object_sum_r = 0, object_sum_g = 0, object_sum_b = 0;
                uint8_t min_r = 255, min_g = 255, min_b = 255;
                uint8_t max_r = 0, max_g = 0, max_b = 0;
                uint8_t object_min_r = 255, object_min_g = 255, object_min_b = 255;
                uint8_t object_max_r = 0, object_max_g = 0, object_max_b = 0;
                uint32_t min_x = data->width, min_y = data->height;
                uint32_t max_x = 0, max_y = 0;
                for (uint32_t y = 0; y < data->height; ++y) {
                    const uint8_t *row = pixels + static_cast<size_t>(y) * linesize;
                    for (uint32_t x = 0; x < data->width; ++x) {
                        const uint8_t *px = row + static_cast<size_t>(x) * 4;
                        if (px[0] || px[1] || px[2]) ++nonzero_rgb;
                        sum_r += px[0]; sum_g += px[1]; sum_b += px[2];
                        min_r = std::min(min_r, px[0]); min_g = std::min(min_g, px[1]); min_b = std::min(min_b, px[2]);
                        max_r = std::max(max_r, px[0]); max_g = std::max(max_g, px[1]); max_b = std::max(max_b, px[2]);
                        if (px[3]) {
                            ++nonzero_alpha;
                            object_sum_r += px[0]; object_sum_g += px[1]; object_sum_b += px[2];
                            object_min_r = std::min(object_min_r, px[0]);
                            object_min_g = std::min(object_min_g, px[1]);
                            object_min_b = std::min(object_min_b, px[2]);
                            object_max_r = std::max(object_max_r, px[0]);
                            object_max_g = std::max(object_max_g, px[1]);
                            object_max_b = std::max(object_max_b, px[2]);
                            min_x = std::min(min_x, x);
                            min_y = std::min(min_y, y);
                            max_x = std::max(max_x, x);
                            max_y = std::max(max_y, y);
                        }
                    }
                }
                gs_stagesurface_unmap(data->readback);
                const uint64_t pixel_count = static_cast<uint64_t>(data->width) * data->height;
                
                data->target_readback_logged = true;
            }
        }
    }

    // The model pass uses back-face culling. The screen-space sprite has its
    // own winding and must not inherit that state, or the whole quad can be
    // culled on backends whose projection flips the screen-space orientation.
    gs_set_cull_mode(GS_NEITHER);

    // FXAA also consumes the render-target dimensions. Set them explicitly
    // immediately before Draw so the post-process pass never inherits stale
    // or unset effect parameters from the model pass.
    gs_effect_set_float(data->param_width, static_cast<float>(data->width));
    gs_effect_set_float(data->param_height, static_cast<float>(data->height));
    gs_effect_set_float(data->param_edge_softening, frame_softening);
    gs_effect_set_texture(data->param_target_tex, texture);
    bool output_pass = false;
    // The softening pass returns premultiplied RGBA. Avoid multiplying
    // transparent edge colors by coverage again on OBS' default blend.
    gs_blend_state_push();
    if (frame_softening > 0.0f) {
        gs_enable_blending(true);
        gs_blend_function_separate(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA,
                                   GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
    }
    while (gs_effect_loop(data->effect, "Draw")) {
        gs_draw_sprite_subregion(texture, 0, 0, 0, data->width, data->height);
        output_pass = true;
    }
    gs_blend_state_pop();

    if (output_pass && !data->render_success_logged) {
        
        data->render_success_logged = true;
    } else if (!output_pass && !data->effect_no_pass_logged) {
        
        data->effect_no_pass_logged = true;
    }

    // Restore the exact state OBS had before calling this source. In
    // particular, do not force GS_BACK here: OBS may still need to draw its
    // own cropped intermediate-texture quad after this callback returns.
    gs_set_cull_mode(caller_cull_mode);
}
std::string plane_group_key(size_t i)
{
    return "scene_plane_group_" + std::to_string(i + 1);
}

void add_scene_plane_group(obs_properties_t *parent, ModelSource *data, size_t i)
{
    auto *group = obs_properties_create();
    const auto key = [i](const char *name) { return scene_planes::key(i, name); };
    obs_properties_add_bool(group, key("enabled").c_str(), "Enable");
    auto *list = obs_properties_add_list(group, key("name").c_str(), "OBS Scene",
                                        OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
    obs_property_list_add_string(list, "(select a scene)", "");
    SceneListContext scene_context{list, data ? data->source_name.c_str() : nullptr};
    obs_enum_scenes(add_scene_to_list, &scene_context);
    auto *debug = obs_properties_add_list(group, key("debug_mode").c_str(), "Placement / test mode",
                                          OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(debug, "Normal (depth occlusion)", 0);
    obs_property_list_add_int(debug, "Place live plane in front", 1);
    obs_property_list_add_int(debug, "Place test grid in front", 2);
    obs_property_list_add_int(debug, "Test live RGB (ignore alpha)", 3);
    obs_properties_add_float_slider(group, key("x").c_str(), "Plane X", -3.0, 3.0, 0.01);
    obs_properties_add_float_slider(group, key("y").c_str(), "Plane Y", -3.0, 3.0, 0.01);
    obs_properties_add_float_slider(group, key("z").c_str(), "Plane Depth (Z)", -3.0, 3.0, 0.01);
    obs_properties_add_int_slider(group, key("scale_percent").c_str(), "Plane Scale (%)", 10, 800, 1);
    obs_properties_add_float_slider(group, key("width").c_str(), "Plane Width", 0.05, 4.0, 0.01);
    obs_properties_add_float_slider(group, key("height").c_str(), "Plane Height", 0.05, 4.0, 0.01);
    obs_properties_add_float_slider(group, key("yaw").c_str(), "Plane Yaw (°)", -180.0, 180.0, 0.1);
    obs_properties_add_float_slider(group, key("pitch").c_str(), "Plane Pitch (°)", -180.0, 180.0, 0.1);
    obs_properties_add_float_slider(group, key("roll").c_str(), "Plane Roll (°)", -180.0, 180.0, 0.1);
    const auto label = "Scene Plane " + std::to_string(i + 1);
    obs_properties_add_group(parent, plane_group_key(i).c_str(), label.c_str(), OBS_GROUP_NORMAL, group);
}

bool rebuild_scene_plane_groups(obs_properties_t *parent, ModelSource *data, size_t count)
{
    bool changed = false;
    for (size_t i = 0; i < scene_planes::max_count; ++i) {
        const auto name = plane_group_key(i);
        const bool exists = obs_properties_get(parent, name.c_str()) != nullptr;
        if (i < count && !exists) {
            add_scene_plane_group(parent, data, i);
            changed = true;
        } else if (i >= count && exists) {
            obs_properties_remove_by_name(parent, name.c_str());
            changed = true;
        }
    }
    return changed;
}

bool scene_plane_count_changed(void *priv, obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
    // libobs delivers the top-level properties on modified callbacks; also
    // tolerate a callback invoked directly on the containing group.
    auto *group = obs_properties_get(props, "scene_plane_group");
    auto *parent = group ? obs_property_group_content(group) : props;
    return rebuild_scene_plane_groups(parent, static_cast<ModelSource *>(priv),
        scene_planes::clamp_count(obs_data_get_int(settings, "scene_plane_count")));
}

bool navigation_mode_changed(obs_properties_t *props,obs_property_t *,obs_data_t *settings) {
    const bool walk=obs_data_get_int(settings,"navigation_mode")==1;
    auto *orbit=obs_properties_get(props,"orbit_camera_controls");
    auto *walking=obs_properties_get(props,"walk_camera_controls");
    if(orbit)obs_property_set_visible(orbit,!walk);
    if(walking)obs_property_set_visible(walking,walk);
    return true;
}

obs_properties_t *source_properties(void *opaque)
{
    auto *data = static_cast<ModelSource *>(opaque);
    install_light_direction_overlay(data);
    obs_properties_t *props = obs_properties_create();

    obs_properties_t *views = obs_properties_create();
    const char *view_labels[] = {"Shot 1", "Shot 2", "Shot 3"};
    for (int i = 0; i < 3; ++i) {
        if (data) data->view_hotkey_contexts[i] = {data, i};
        const std::string id = "save_view_" + std::to_string(i + 1);
        const std::string label = std::string("Store Current as ") + view_labels[i];
        obs_properties_add_button2(views, id.c_str(), label.c_str(), save_view_clicked,
                                   data ? &data->view_hotkey_contexts[i] : nullptr);
        const std::string recall_id = "recall_view_" + std::to_string(i + 1);
        const std::string recall_label = std::string("Recall Shot ") + std::to_string(i + 1);
        obs_properties_add_button2(views, recall_id.c_str(), recall_label.c_str(),
                                   recall_view_clicked,
                                   data ? &data->view_hotkey_contexts[i] : nullptr);
    }
    auto *travel=obs_properties_add_float_slider(views, "view_transition_seconds", "Travel Time (seconds)", 0.1, 10.0, 0.1);
    obs_property_set_long_description(travel,
        "Set three recall hotkeys in OBS Settings > Hotkeys. Each view stores model orientation, position and camera mode/pose. Flights within a mode are smooth; switching projection modes is a cut.");
    obs_properties_add_group(props, "saved_views", "Camera Flights", OBS_GROUP_NORMAL, views);

    // Camera section: direct mouse orbit plus a reliable return to the
    // initial view. Orbit pitch/yaw remain available for precise adjustments.
    obs_properties_t *camera = obs_properties_create();
    auto *nav=obs_properties_add_list(camera,"navigation_mode","Navigation Mode",OBS_COMBO_TYPE_LIST,OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(nav,"Orbit (original)",0);
    obs_property_list_add_int(nav,"Walk (first person)",1);
    obs_property_set_modified_callback(nav,navigation_mode_changed);
    obs_property_set_long_description(nav,"Walk: click preview to focus. WASD moves relative to view, Q/E lowers/raises the camera, Shift accelerates. Left drag looks around; Alt + mouse movement temporarily orbits the centered subject without changing mode; right/middle drag pans; wheel moves forward/back. Orbit uses mouse and sliders.");
    auto *orbit=obs_properties_create();
    obs_properties_add_float_slider(orbit, "camera_zoom", "Zoom", 0.10, 5.0, 0.01);
    obs_properties_add_float_slider(orbit,"camera_fov","Field of View (Orbit, °)",20.0,100.0,0.1);
    obs_properties_add_float_slider(orbit, "camera_orbit_x", "Orbit Pitch (°)", -85.0, 85.0, 0.1);
    obs_properties_add_float_slider(orbit, "camera_orbit_y", "Orbit Yaw (°)", -180.0, 180.0, 0.1);
    obs_properties_add_float_slider(orbit, "camera_height", "Camera Height", -500.0, 500.0, 1.0);
    obs_properties_add_float_slider(orbit, "camera_tilt", "Camera Tilt (degrees)", -90.0, 90.0, 0.5);
    obs_properties_add_float_slider(orbit, "camera_pan_x", "Pan X", -1920.0, 1920.0, 1.0);
    obs_properties_add_float_slider(orbit, "camera_pan_y", "Pan Y", -1080.0, 1080.0, 1.0);
    auto *orbit_props=obs_properties_add_group(camera,"orbit_camera_controls","Orbit Camera",OBS_GROUP_NORMAL,orbit);
    auto *walking=obs_properties_create();
    auto *walk_zoom=obs_properties_add_float_slider(walking,"walk_zoom","Zoom (Walk)",0.10,5.0,0.01);
    obs_property_set_long_description(walk_zoom,"Move the camera closer to or farther from the centered subject at a fixed lens angle, with the same zoom-distance relationship as Orbit. Default: 1.0.");
    auto *walk_fov=obs_properties_add_float_slider(walking,"walk_fov","Field of View (Walk, °)",20.0,110.0,0.1);
    obs_property_set_long_description(walk_fov,"Change perspective while retaining framing of the automatically chosen centered subject. Lens angle and actual camera distance change together. Default: 60 degrees.");
    auto *walk_speed=obs_properties_add_float_slider(walking,"walk_speed","Walk Speed",walk_input::min_speed,walk_input::max_speed,0.001);
    obs_property_set_long_description(walk_speed,"Keyboard travel speed in model units per second. Default 0.025; Shift accelerates up to 8x. Useful for large panorama models.");
    // FOV reference is picked at the center automatically and kept internal.
    obs_properties_add_float_slider(walking,"walk_x","Walk X",-30.0,30.0,0.001);
    obs_properties_add_float_slider(walking,"walk_y","Walk Y (height)",-30.0,30.0,0.001);
    obs_properties_add_float_slider(walking,"walk_z","Walk Z",-30.0,30.0,0.001);
    obs_properties_add_float_slider(walking,"walk_yaw","Walk Yaw (°)",-180.0,180.0,0.1);
    obs_properties_add_float_slider(walking,"walk_pitch","Walk Pitch (°)",-89.0,89.0,0.1);
    auto *walk_props=obs_properties_add_group(camera,"walk_camera_controls","Walk Camera",OBS_GROUP_NORMAL,walking);
    obs_properties_add_button2(camera, "reset_camera_view", "Reset View",reset_camera_view_clicked,data);
    bool walking_selected=data&&data->navigation_mode==1;
    // The source's requested mode may be newer than its render-thread cache,
    // particularly when the preview selector requests a Properties reload.
    if(data&&data->source) {
        if(auto *settings=obs_source_get_settings(data->source)) {
            walking_selected=obs_data_get_int(settings,"navigation_mode")==1;
            obs_data_release(settings);
        }
    }
    obs_property_set_visible(orbit_props,!walking_selected);
    obs_property_set_visible(walk_props,walking_selected);
    obs_properties_add_group(props, "camera_section", "Camera", OBS_GROUP_NORMAL, camera);

    // Model file and reload.
    obs_properties_t *file_group = obs_properties_create();
    obs_property_t *obj_path = obs_properties_add_path(
        file_group, "obj_path", "Model File (OBJ / GLB)", OBS_PATH_FILE,
        "3D models (*.obj *.glb);;Wavefront OBJ (*.obj);;Binary glTF (*.glb);;All files (*.*)", nullptr);
    obs_property_set_modified_callback(obj_path, obj_path_modified);
    // Selecting an unchanged path does not generate an OBS settings update.
    obs_properties_add_button2(file_group, "reload_obj", "Reload Model",
                               reload_obj_clicked, data);
    obs_properties_add_group(props, "file_section", "Model & File", OBS_GROUP_NORMAL, file_group);


    obs_properties_t *scene_plane = obs_properties_create();
    auto *count = obs_properties_add_int(scene_plane, "scene_plane_count", "Number of scene planes",
                                         0, scene_planes::max_count, 1);
    obs_property_set_modified_callback2(count, scene_plane_count_changed, data);
    obs_property_set_long_description(count,
        "Set the number of planes, enable each one, and choose its scene. Reducing the count keeps settings for later. Scenes containing this source are excluded to prevent recursion.");
    size_t initial_count = 1;
    if (data) {
        std::lock_guard<std::mutex> lock(data->scene_mutex);
        initial_count = data->scene_planes.size();
    }
    rebuild_scene_plane_groups(scene_plane, data, initial_count);
    obs_properties_add_group(props, "scene_plane_group", "Live OBS Scene Planes", OBS_GROUP_NORMAL, scene_plane);

    obs_properties_t *guides = obs_properties_create();
    obs_properties_add_bool(guides, "guide_axis_x", "X-axis guides");
    obs_properties_add_bool(guides, "guide_axis_y", "Y-axis guides");
    obs_properties_add_bool(guides, "guide_axis_z", "Z-axis guides");


    // Transform controls share one section; existing setting keys stay unchanged.
    obs_properties_t *transform=obs_properties_create();
    const char *axes[] = {"X", "Y", "Z"};
    const char *rot[] = {"rotation_x", "rotation_y", "rotation_z"};
    const char *scale[] = {"scale_x", "scale_y", "scale_z"};
    const char *pos[] = {"position_x", "position_y", "position_z"};
    const char *autorotate_enabled[] = {"autorotate_x", "autorotate_y", "autorotate_z"};
    const char *autorotate_speed[] = {"autorotate_speed_x", "autorotate_speed_y", "autorotate_speed_z"};

    obs_properties_t *rotation_group = obs_properties_create();
    for (int i = 0; i < 3; ++i) {
        const std::string label = std::string("Rotate ") + axes[i] + " (local axis, relative °)";
        obs_properties_add_float_slider(rotation_group, rot[i], label.c_str(), 0.0, 359.0, 1.0);
    }
    obs_properties_add_group(transform, "rotation_group", "Rotation", OBS_GROUP_NORMAL, rotation_group);

    obs_properties_t *autorotate_group = obs_properties_create();
    for (int i = 0; i < 3; ++i) {
        const std::string label = std::string("Autorotate ") + axes[i];
        obs_properties_add_bool(autorotate_group, autorotate_enabled[i], label.c_str());
        obs_properties_add_float(autorotate_group, autorotate_speed[i], "RPM", -60.0, 60.0, 0.1);
    }
    obs_properties_add_group(transform, "autorotate_group", "Auto-Rotate", OBS_GROUP_NORMAL, autorotate_group);

    obs_properties_t *scale_group = obs_properties_create();
    for (int i = 0; i < 3; ++i) {
        const std::string label = std::string("Scale ") + axes[i];
        obs_properties_add_float_slider(scale_group, scale[i], label.c_str(), 0.01, 10.0, 0.01);
    }
    obs_properties_add_group(transform, "scale_group", "Scale", OBS_GROUP_NORMAL, scale_group);

    obs_properties_t *position_group = obs_properties_create();
    for (int i = 0; i < 3; ++i) {
        const std::string label = std::string("Position ") + axes[i];
        obs_properties_add_float_slider(position_group, pos[i], label.c_str(), -100.0, 100.0, 0.1);
    }
    obs_properties_add_group(transform, "position_group", "Position", OBS_GROUP_NORMAL, position_group);

    obs_properties_add_group(props,"transform_section","Model Transform",OBS_GROUP_NORMAL,transform);

    // Lighting and environment belong to the same section.
    obs_properties_t *lighting = obs_properties_create();
    obs_properties_add_path(lighting, "environment_path", "Environment Map", OBS_PATH_FILE,
                            "Image files (*.png *.jpg *.jpeg *.bmp);;All files (*.*)", nullptr);
    auto *baked=obs_properties_add_bool(lighting,"use_unreal_lightmaps","Use Unreal Baked Lightmaps");
    obs_property_set_long_description(baked,"Use embedded EPIC_lightmap_textures for baked diffuse illumination. Disable to use the normal OBS lights instead. Reflections remain adjustable. Requires Unreal Build Lighting and GLB Export Lightmaps.");
    obs_properties_add_float_slider(lighting,"unreal_lightmap_intensity","Baked Light Intensity",0.0,10.0,0.01);
    obs_properties_add_bool(lighting, "force_lighting", "Override MTL Illumination (Force Lighting)");
    obs_properties_add_float_slider(lighting, "light_intensity", "Main Light Intensity", 0.0, 10.0, 0.01);
    obs_properties_add_float_slider(lighting, "light_azimuth", "Azimuth (°)", -180.0, 180.0, 0.1);
    obs_properties_add_float_slider(lighting, "light_elevation", "Elevation (°)", -90.0, 90.0, 0.1);
    obs_properties_add_float_slider(lighting, "ambient_intensity", "Ambient Intensity", 0.0, 3.0, 0.01);
    obs_properties_add_float_slider(lighting, "specular_intensity", "Specular Intensity", 0.0, 20.0, 0.01);
    auto *studio_reflection=obs_properties_add_float_slider(lighting, "studio_reflection_intensity", "Studio Reflection Intensity", 0.0, 10.0, 0.01);
    obs_property_set_long_description(studio_reflection,"For baked GLB: reflection probe captured from the model itself. Zero disables scene probe reflections. Other models retain the procedural studio lighting.");
    obs_properties_add_float_slider(lighting, "environment_intensity", "Environment Map Intensity", 0.0, 10.0, 0.01);
    obs_properties_add_group(props, "lighting_section", "Lighting & Environment", OBS_GROUP_NORMAL, lighting);

    // Rendering and perspective guides go last.
    obs_properties_t *rendering=obs_properties_create();
    obs_property_t *rendering_mode = obs_properties_add_list(
        rendering, "rendering_mode", "Rendering Mode",
        OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
    obs_property_list_add_int(rendering_mode, "Continuous Rendering (live 3D)", 0);
    obs_property_list_add_int(rendering_mode, "Static Snapshot (low GPU usage)", 1);
    obs_property_set_long_description(rendering_mode,
        "Continuous Rendering: the 3D model is rendered continuously in OBS. "
        "Autorotation continues after this window closes.\n\n"
        "Static Snapshot: the preview updates at approximately 30 FPS while "
        "this window is open. When it closes, OBS keeps the last image; "
        "3D rendering and autorotation pause until the window is opened again "
        "or a setting changes. An active live scene plane keeps rendering live.");
    auto *softening=obs_properties_add_float_slider(rendering, "edge_softening_pixels", "Edge Softening (pixels)", 0.0, 5.0, 0.1);
    obs_property_set_long_description(softening,"0 keeps the legacy output exact. Start around 0.7–0.8 pixels for gentle edge softening.");
    obs_property_t *save_snapshot_button = obs_properties_add_button2(
        rendering, "save_snapshot_png", "Save Snapshot as PNG…",
        save_snapshot_png_clicked, data);
    obs_property_set_enabled(save_snapshot_button,
        data && data->vertex_count > 0 && !data->render_materials.empty());

    obs_properties_add_group(rendering, "perspective_guides", "Perspective Guides", OBS_GROUP_NORMAL, guides);
    obs_properties_add_group(props,"rendering_section","Rendering & Guides",OBS_GROUP_NORMAL,rendering);

    return props;
}

void source_defaults(obs_data_t *settings)
{

    // Continuous rendering is the default to preserve live 3D and autorotation.
    obs_data_set_default_int(settings, "rendering_mode", 0);
    obs_data_set_default_double(settings, "edge_softening_pixels", 0.0);

    // Resettable transform defaults. The OBJ path is intentionally not
    // defaulted: OBS' Defaults button must not discard the selected model.
    obs_data_set_default_double(settings, "position_x", 0.0);
    obs_data_set_default_double(settings, "position_y", 0.0);
    obs_data_set_default_double(settings, "position_z", 0.0);
    obs_data_set_default_double(settings, "rotation_x", 0.0);
    obs_data_set_default_double(settings, "rotation_y", 0.0);
    obs_data_set_default_double(settings, "rotation_z", 0.0);
    obs_data_set_default_int(settings, "rotation_controls_version", 2);
    obs_data_set_default_double(settings, "orientation_w", 0.0);
    obs_data_set_default_double(settings, "orientation_x", 1.0);
    obs_data_set_default_double(settings, "orientation_y", 0.0);
    obs_data_set_default_double(settings, "orientation_z", 0.0);
    obs_data_set_default_bool(settings, "autorotate_x", false);
    obs_data_set_default_bool(settings, "autorotate_y", false);
    obs_data_set_default_bool(settings, "autorotate_z", false);
    obs_data_set_default_double(settings, "autorotate_speed_x", 1.0);
    obs_data_set_default_double(settings, "autorotate_speed_y", 1.0);
    obs_data_set_default_double(settings, "autorotate_speed_z", 1.0);
    obs_data_set_default_double(settings, "scale_x", 1.0);
    obs_data_set_default_double(settings, "scale_y", 1.0);
    obs_data_set_default_double(settings, "scale_z", 1.0);
    obs_data_set_default_double(settings, "camera_orbit_x", 0.0);
    obs_data_set_default_double(settings, "camera_orbit_y", 0.0);
    obs_data_set_default_double(settings, "camera_zoom", 2.0);
    obs_data_set_default_double(settings, "camera_height", 0.0);
    obs_data_set_default_double(settings, "camera_tilt", 0.0);
    obs_data_set_default_double(settings, "camera_fov", 30.0);
    obs_data_set_default_double(settings, "camera_pan_x", 0.0);
    obs_data_set_default_double(settings, "camera_pan_y", 0.0);
    obs_data_set_default_int(settings,"navigation_mode",0);
    obs_data_set_default_double(settings,"walk_speed",walk_input::default_speed);
    obs_data_set_default_double(settings,"walk_x",0.0);
    obs_data_set_default_double(settings,"walk_y",0.0);
    obs_data_set_default_double(settings,"walk_z",-3.0);
    obs_data_set_default_double(settings,"walk_yaw",0.0);
    obs_data_set_default_double(settings,"walk_pitch",0.0);
    obs_data_set_default_double(settings,"walk_fov",60.0);
    obs_data_set_default_double(settings,"walk_zoom",1.0);
    obs_data_set_default_double(settings,"walk_dolly_focus",walk_camera::default_focus);
    obs_data_set_default_double(settings, "view_transition_seconds", 1.0);
    obs_data_set_default_int(settings, "scene_plane_count", 1);
    for (size_t i = 0; i < scene_planes::max_count; ++i) {
        const auto key = [i](const char *name) { return scene_planes::key(i, name); };
        obs_data_set_default_bool(settings, key("enabled").c_str(), false);
        obs_data_set_default_string(settings, key("name").c_str(), "");
        for (const auto *name : {"x", "y", "z", "pitch", "roll"})
            obs_data_set_default_double(settings, key(name).c_str(), 0.0);
        // The default front-facing orientation should read as in the OBS scene.
        obs_data_set_default_double(settings, key("yaw").c_str(), 180.0);
        obs_data_set_default_int(settings, key("scale_percent").c_str(), 100);
        obs_data_set_default_double(settings, key("width").c_str(), 0.8);
        obs_data_set_default_double(settings, key("height").c_str(), 0.45);
        obs_data_set_default_int(settings, key("debug_mode").c_str(), 0);
    }
    obs_data_set_default_bool(settings, "preview_show_floor", false);
    // Match the tested studio-light direction used for new sources.
    obs_data_set_default_double(settings, "light_x", -0.63);
    obs_data_set_default_double(settings, "light_y", -0.36);
    obs_data_set_default_double(settings, "light_z", 0.78);
    // Migration initializes these from the stored XYZ direction on first load.
    obs_data_set_default_double(settings, "light_azimuth", 0.0);
    obs_data_set_default_double(settings, "light_elevation", 0.0);
    obs_data_set_default_double(settings, "light_intensity", 4.0);
    obs_data_set_default_double(settings, "ambient_intensity", 0.9);
    obs_data_set_default_double(settings, "specular_intensity", 2.0);
    obs_data_set_default_bool(settings, "force_lighting", true);
    obs_data_set_default_bool(settings,"use_unreal_lightmaps",true);
    obs_data_set_default_double(settings,"unreal_lightmap_intensity",1.0);
    obs_data_set_default_bool(settings, "guide_axis_x", false);
    obs_data_set_default_bool(settings, "guide_axis_y", false);
    obs_data_set_default_bool(settings, "guide_axis_z", false);
    obs_data_set_default_string(settings, "environment_path", "");
    obs_data_set_default_double(settings, "studio_reflection_intensity", 1.0);
    obs_data_set_default_double(settings, "environment_intensity", 1.0);
}
}

#undef blog

bool obs_module_load(void)
{
    blog(LOG_INFO, "[3D Model] loaded version %s", PLUGIN_BUILD_VERSION);
    install_plugin_undo_redo_filter();
    static obs_source_info info = {};
    info.id = "obs_3d_model_source";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
    info.get_name = source_name;
    info.create = source_create;
    info.destroy = source_destroy;
    info.hide = source_hide;
    info.update = source_update;
    info.get_width = source_width;
    info.get_height = source_height;
    info.get_defaults = source_defaults;
    info.get_properties = source_properties;
    info.video_render = source_render;
    obs_register_source(&info);
    return true;
}

void obs_module_unload(void)
{
    remove_plugin_undo_redo_filter();
}
