#pragma once

#include "core/TelemetryStore.hpp"
#include "net/CameraStreamClient.hpp"
#include "render3d/GlFunctions.hpp"
#include "render3d/GltfModel.hpp"
#include "imgui.h"

#include <glm/glm.hpp>
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace sheriff::render3d {

enum class CameraPreset {
  Chase,
  Top,
  Free
};

class DigitalTwinRenderer {
 public:
  DigitalTwinRenderer() = default;
  ~DigitalTwinRenderer();

  DigitalTwinRenderer(const DigitalTwinRenderer&) = delete;
  DigitalTwinRenderer& operator=(const DigitalTwinRenderer&) = delete;

  void SetCaptureRangeM(float range_m) {
    capture_range_m_ = std::clamp(range_m, 0.20f, 3.00f);
  }
  void RenderPanel(const core::TelemetrySnapshot& snap, float dt);

 private:
  bool EnsureInitialized();
  void EnsureFramebufferSize(int width, int height);
  void BuildStaticGeometries();
  void RenderScene(const core::TelemetrySnapshot& snap, float dt, int width, int height);
  void UpdateAndDrawCameraPip(const core::TelemetrySnapshot& snap, ImVec2 canvas_min, float fw, float fh);

  bool initialized_ = false;
  bool init_failed_ = false;
  float capture_range_m_ = 0.60f;

  GLuint fbo_ = 0;
  GLuint fbo_color_tex_ = 0;
  GLuint fbo_depth_rbo_ = 0;
  int fbo_width_ = 0;
  int fbo_height_ = 0;

  // Live Camera PiP OpenGL Texture
  net::CameraStreamClient cam_client_;
  GLuint cam_tex_ = 0;
  int cam_tex_w_ = 0;
  int cam_tex_h_ = 0;
  std::vector<std::uint8_t> cam_rgba_scratch_;
  bool show_cam_pip_ = true;
  bool expand_cam_pip_ = false;
  char cam_ws_url_[160] = "ws://localhost:8000/ws/camera";
  core::TelemetrySource last_telemetry_source_ = core::TelemetrySource::Sim;

  GLuint lit_program_ = 0;
  GLint loc_vp_ = -1;
  GLint loc_model_ = -1;
  GLint loc_base_color_ = -1;
  GLint loc_emissive_ = -1;
  GLint loc_has_tex_ = -1;
  GLint loc_fog_color_ = -1;
  GLint loc_cam_pos_ = -1;

  GLuint unlit_program_ = 0;
  GLint loc_unlit_mvp_ = -1;
  GLint loc_unlit_color_ = -1;

  GLuint ground_vao_ = 0, ground_vbo_ = 0;
  GLuint shadow_vao_ = 0, shadow_vbo_ = 0;
  GLuint grid_vao_ = 0, grid_vbo_ = 0;
  GLsizei grid_vertex_count_ = 0;
  GLuint ring_vao_ = 0, ring_vbo_ = 0;
  GLsizei ring_vertex_count_ = 0;
  GLuint axes_vao_ = 0, axes_vbo_ = 0;
  GLuint cone_vao_ = 0, cone_vbo_ = 0;
  GLsizei cone_vertex_count_ = 0;

  GLuint bearing_vao_ = 0, bearing_vbo_ = 0;
  GLuint tof_lines_vao_ = 0, tof_lines_vbo_ = 0;
  GLuint tof_planes_vao_ = 0, tof_planes_vbo_ = 0;
  GLuint tof_edges_vao_ = 0, tof_edges_vbo_ = 0;

  GltfModel sheriff_model_;
  GltfModel outlaw_model_;

  CameraPreset preset_ = CameraPreset::Chase;
  glm::vec3 cam_target_{0.0f, 0.12f, -0.65f};
  float cam_yaw_ = 0.28f;
  float cam_pitch_ = 0.52f;
  float cam_distance_ = 1.95f;

  glm::mat4 last_vp_{1.0f};
  glm::vec3 last_outlaw_pos_{0.0f, 0.0f, -1.25f};
  bool last_has_target_ = false;

  double rate_ref_t_ = -1.0;
  double rate_ref_dist_ = 0.0;
  std::optional<double> dist_rate_mps_ = std::nullopt;
};

}  // namespace sheriff::render3d