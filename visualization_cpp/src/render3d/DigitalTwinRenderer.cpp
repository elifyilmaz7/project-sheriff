#include "render3d/DigitalTwinRenderer.hpp"
#include "ui/Theme.hpp"
#include "imgui.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vector>

namespace sheriff::render3d {

namespace {
constexpr float kPi = 3.14159265359f;
constexpr int kTofMaxMm = 2000;

const char* kLitVertSrc = R"(
#version 330 core
layout (location = 0) in vec3 aPos;
layout (location = 1) in vec3 aNormal;
layout (location = 2) in vec2 aTexCoord;

uniform mat4 uVp;
uniform mat4 uModel;

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vTexCoord;

void main() {
  vec4 wp = uModel * vec4(aPos, 1.0);
  vWorldPos = wp.xyz;
  vNormal = mat3(transpose(inverse(uModel))) * aNormal;
  vTexCoord = aTexCoord;
  gl_Position = uVp * wp;
}
)";

const char* kLitFragSrc = R"(
#version 330 core
in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vTexCoord;

uniform vec4 uBaseColor;
uniform vec3 uEmissive;
uniform int uHasTex;
uniform sampler2D uDiffuseTex;
uniform vec3 uFogColor;
uniform vec3 uCamPos;

out vec4 FragColor;

void main() {
  vec4 albedo = uBaseColor;
  if (uHasTex == 1) {
    albedo *= texture(uDiffuseTex, vTexCoord);
  }
  albedo.rgb = max(albedo.rgb, vec3(0.09, 0.10, 0.12));

  vec3 N = normalize(vNormal);
  vec3 V = normalize(uCamPos - vWorldPos);
  vec3 keyDir = normalize(vec3(0.45, 0.85, 0.35));
  vec3 fillDir = normalize(vec3(-0.55, 0.45, -0.65));

  float hemi = 0.5 + 0.5 * N.y;
  vec3 ambient = mix(vec3(0.38, 0.40, 0.44), vec3(0.86, 0.88, 0.92), hemi) * 0.68;
  float diffKey = max(dot(N, keyDir), 0.0) * 0.85;
  float diffFill = max(dot(N, fillDir), 0.0) * 0.34;
  float rim = pow(1.0 - max(dot(N, V), 0.0), 3.0) * 0.12;

  vec3 lit = albedo.rgb * (ambient + diffKey + diffFill) + vec3(0.55, 0.58, 0.62) * rim + uEmissive;

  float dist = length(vWorldPos - uCamPos);
  float fogFactor = clamp((dist - 5.5) / (13.0 - 5.5), 0.0, 1.0);
  vec3 finalRgb = mix(lit, uFogColor, fogFactor);

  FragColor = vec4(finalRgb, albedo.a);
}
)";

const char* kUnlitVertSrc = R"(
#version 330 core
layout (location = 0) in vec3 aPos;
uniform mat4 uMvp;
void main() {
  gl_Position = uMvp * vec4(aPos, 1.0);
}
)";

const char* kUnlitFragSrc = R"(
#version 330 core
uniform vec4 uColor;
out vec4 FragColor;
void main() {
  FragColor = uColor;
}
)";

GLuint CompileShader(GLenum type, const char* src) {
  GLuint shader = gl::CreateShader(type);
  gl::ShaderSource(shader, 1, &src, nullptr);
  gl::CompileShader(shader);
  GLint ok = 0;
  gl::GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    gl::DeleteShader(shader);
    return 0;
  }
  return shader;
}

GLuint LinkProgram(const char* vs_src, const char* fs_src) {
  GLuint vs = CompileShader(GL_VERTEX_SHADER, vs_src);
  GLuint fs = CompileShader(GL_FRAGMENT_SHADER, fs_src);
  if (!vs || !fs) {
    if (vs) gl::DeleteShader(vs);
    if (fs) gl::DeleteShader(fs);
    return 0;
  }
  GLuint prog = gl::CreateProgram();
  gl::AttachShader(prog, vs);
  gl::AttachShader(prog, fs);
  gl::LinkProgram(prog);
  gl::DeleteShader(vs);
  gl::DeleteShader(fs);

  GLint ok = 0;
  gl::GetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (!ok) {
    gl::DeleteProgram(prog);
    return 0;
  }
  return prog;
}

bool ProjectToViewport(
    const glm::vec3& world_pos,
    const glm::mat4& vp,
    const ImVec2& canvas_min,
    float width,
    float height,
    ImVec2& out_screen) {
  const glm::vec4 clip = vp * glm::vec4(world_pos, 1.0f);
  if (clip.w <= 0.001f) return false;
  const glm::vec3 ndc = glm::vec3(clip) / clip.w;
  if (ndc.x < -0.98f || ndc.x > 0.98f || ndc.y < -0.98f || ndc.y > 0.98f || ndc.z < -1.0f || ndc.z > 1.0f) {
    return false;
  }
  out_screen.x = canvas_min.x + (ndc.x * 0.5f + 0.5f) * width;
  out_screen.y = canvas_min.y + (1.0f - (ndc.y * 0.5f + 0.5f)) * height;
  return true;
}

void DrawWorldLabel(
    ImDrawList* dl,
    const glm::vec3& world_pos,
    const glm::mat4& vp,
    const ImVec2& canvas_min,
    float width,
    float height,
    const char* text,
    ImU32 color) {
  ImVec2 p;
  if (!ProjectToViewport(world_pos, vp, canvas_min, width, height, p)) return;
  const ImVec2 sz = ImGui::CalcTextSize(text);
  const ImVec2 box_min(p.x - sz.x * 0.5f - 4.0f, p.y - sz.y * 0.5f - 1.5f);
  const ImVec2 box_max(p.x + sz.x * 0.5f + 4.0f, p.y + sz.y * 0.5f + 1.5f);
  dl->AddRectFilled(box_min, box_max, IM_COL32(252, 253, 255, 225), 2.0f);
  dl->AddRect(box_min, box_max, IM_COL32(195, 202, 214, 220), 2.0f);
  dl->AddText(ImVec2(p.x - sz.x * 0.5f, p.y - sz.y * 0.5f), color, text);
}
}  // namespace

DigitalTwinRenderer::~DigitalTwinRenderer() {
  cam_client_.Disconnect();
  if (cam_tex_) glDeleteTextures(1, &cam_tex_);

  sheriff_model_.Destroy();
  outlaw_model_.Destroy();

  if (ground_vbo_) gl::DeleteBuffers(1, &ground_vbo_);
  if (ground_vao_) gl::DeleteVertexArrays(1, &ground_vao_);
  if (shadow_vbo_) gl::DeleteBuffers(1, &shadow_vbo_);
  if (shadow_vao_) gl::DeleteVertexArrays(1, &shadow_vao_);
  if (grid_vbo_) gl::DeleteBuffers(1, &grid_vbo_);
  if (grid_vao_) gl::DeleteVertexArrays(1, &grid_vao_);
  if (ring_vbo_) gl::DeleteBuffers(1, &ring_vbo_);
  if (ring_vao_) gl::DeleteVertexArrays(1, &ring_vao_);
  if (axes_vbo_) gl::DeleteBuffers(1, &axes_vbo_);
  if (axes_vao_) gl::DeleteVertexArrays(1, &axes_vao_);
  if (cone_vbo_) gl::DeleteBuffers(1, &cone_vbo_);
  if (cone_vao_) gl::DeleteVertexArrays(1, &cone_vao_);

  if (bearing_vbo_) gl::DeleteBuffers(1, &bearing_vbo_);
  if (bearing_vao_) gl::DeleteVertexArrays(1, &bearing_vao_);
  if (tof_lines_vbo_) gl::DeleteBuffers(1, &tof_lines_vbo_);
  if (tof_lines_vao_) gl::DeleteVertexArrays(1, &tof_lines_vao_);
  if (tof_planes_vbo_) gl::DeleteBuffers(1, &tof_planes_vbo_);
  if (tof_planes_vao_) gl::DeleteVertexArrays(1, &tof_planes_vao_);
  if (tof_edges_vbo_) gl::DeleteBuffers(1, &tof_edges_vbo_);
  if (tof_edges_vao_) gl::DeleteVertexArrays(1, &tof_edges_vao_);

  if (fbo_depth_rbo_) gl::DeleteRenderbuffers(1, &fbo_depth_rbo_);
  if (fbo_color_tex_) glDeleteTextures(1, &fbo_color_tex_);
  if (fbo_) gl::DeleteFramebuffers(1, &fbo_);

  if (lit_program_) gl::DeleteProgram(lit_program_);
  if (unlit_program_) gl::DeleteProgram(unlit_program_);
}

bool DigitalTwinRenderer::EnsureInitialized() {
  if (initialized_) return true;
  if (init_failed_) return false;

  if (!gl::LoadOpenGLFunctions()) {
    init_failed_ = true;
    return false;
  }

  lit_program_ = LinkProgram(kLitVertSrc, kLitFragSrc);
  unlit_program_ = LinkProgram(kUnlitVertSrc, kUnlitFragSrc);
  if (!lit_program_ || !unlit_program_) {
    init_failed_ = true;
    return false;
  }

  loc_vp_ = gl::GetUniformLocation(lit_program_, "uVp");
  loc_model_ = gl::GetUniformLocation(lit_program_, "uModel");
  loc_base_color_ = gl::GetUniformLocation(lit_program_, "uBaseColor");
  loc_emissive_ = gl::GetUniformLocation(lit_program_, "uEmissive");
  loc_has_tex_ = gl::GetUniformLocation(lit_program_, "uHasTex");
  loc_fog_color_ = gl::GetUniformLocation(lit_program_, "uFogColor");
  loc_cam_pos_ = gl::GetUniformLocation(lit_program_, "uCamPos");

  loc_unlit_mvp_ = gl::GetUniformLocation(unlit_program_, "uMvp");
  loc_unlit_color_ = gl::GetUniformLocation(unlit_program_, "uColor");

  BuildStaticGeometries();

  sheriff_model_.BuildRealSheriff();
  outlaw_model_.BuildRealOutlaw();

  glGenTextures(1, &cam_tex_);
  glBindTexture(GL_TEXTURE_2D, cam_tex_);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D, 0);

  initialized_ = true;
  return true;
}

void DigitalTwinRenderer::BuildStaticGeometries() {
  const Vertex3D ground_verts[6] = {
      {{-9.0f, 0.0f, -9.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}},
      {{-9.0f, 0.0f, 9.0f},  {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f}},
      {{9.0f, 0.0f, 9.0f},   {0.0f, 1.0f, 0.0f}, {1.0f, 1.0f}},
      {{-9.0f, 0.0f, -9.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}},
      {{9.0f, 0.0f, 9.0f},   {0.0f, 1.0f, 0.0f}, {1.0f, 1.0f}},
      {{9.0f, 0.0f, -9.0f},  {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f}},
  };
  gl::GenVertexArrays(1, &ground_vao_);
  gl::GenBuffers(1, &ground_vbo_);
  gl::BindVertexArray(ground_vao_);
  gl::BindBuffer(GL_ARRAY_BUFFER, ground_vbo_);
  gl::BufferData(GL_ARRAY_BUFFER, sizeof(ground_verts), ground_verts, GL_STATIC_DRAW);
  gl::EnableVertexAttribArray(0);
  gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex3D), reinterpret_cast<void*>(offsetof(Vertex3D, pos)));
  gl::EnableVertexAttribArray(1);
  gl::VertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex3D), reinterpret_cast<void*>(offsetof(Vertex3D, normal)));
  gl::EnableVertexAttribArray(2);
  gl::VertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex3D), reinterpret_cast<void*>(offsetof(Vertex3D, uv)));

  const glm::vec3 shadow_verts[6] = {
      {-0.115f, 0.0025f, -0.145f}, {-0.115f, 0.0025f, +0.145f}, {+0.115f, 0.0025f, +0.145f},
      {-0.115f, 0.0025f, -0.145f}, {+0.115f, 0.0025f, +0.145f}, {+0.115f, 0.0025f, -0.145f},
  };
  gl::GenVertexArrays(1, &shadow_vao_);
  gl::GenBuffers(1, &shadow_vbo_);
  gl::BindVertexArray(shadow_vao_);
  gl::BindBuffer(GL_ARRAY_BUFFER, shadow_vbo_);
  gl::BufferData(GL_ARRAY_BUFFER, sizeof(shadow_verts), shadow_verts, GL_STATIC_DRAW);
  gl::EnableVertexAttribArray(0);
  gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);

  std::vector<glm::vec3> grid_pts;
  for (int i = -10; i <= 10; ++i) {
    const float p = static_cast<float>(i) * 0.5f;
    grid_pts.emplace_back(p, 0.0018f, -5.0f);
    grid_pts.emplace_back(p, 0.0018f, 5.0f);
    grid_pts.emplace_back(-5.0f, 0.0018f, p);
    grid_pts.emplace_back(5.0f, 0.0018f, p);
  }
  grid_vertex_count_ = static_cast<GLsizei>(grid_pts.size());
  gl::GenVertexArrays(1, &grid_vao_);
  gl::GenBuffers(1, &grid_vbo_);
  gl::BindVertexArray(grid_vao_);
  gl::BindBuffer(GL_ARRAY_BUFFER, grid_vbo_);
  gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(grid_pts.size() * sizeof(glm::vec3)), grid_pts.data(), GL_STATIC_DRAW);
  gl::EnableVertexAttribArray(0);
  gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);

  constexpr int kRingSegs = 64;
  std::vector<glm::vec3> ring_pts;
  for (int i = 0; i < kRingSegs; ++i) {
    const float a0 = (static_cast<float>(i) / kRingSegs) * 2.0f * kPi;
    const float a1 = (static_cast<float>(i + 1) / kRingSegs) * 2.0f * kPi;
    ring_pts.emplace_back(std::cos(a0), 0.004f, std::sin(a0));
    ring_pts.emplace_back(std::cos(a1), 0.004f, std::sin(a1));
  }
  ring_vertex_count_ = static_cast<GLsizei>(ring_pts.size());
  gl::GenVertexArrays(1, &ring_vao_);
  gl::GenBuffers(1, &ring_vbo_);
  gl::BindVertexArray(ring_vao_);
  gl::BindBuffer(GL_ARRAY_BUFFER, ring_vbo_);
  gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(ring_pts.size() * sizeof(glm::vec3)), ring_pts.data(), GL_STATIC_DRAW);
  gl::EnableVertexAttribArray(0);
  gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);

  const float ay = 0.014f;
  const std::array<glm::vec3, 18> axes_pts = {{
      {0.0f, ay, 0.0f},         {0.0f, ay, -0.55f},
      {0.0f, ay, -0.55f},       {-0.045f, ay, -0.46f},
      {0.0f, ay, -0.55f},       {0.045f, ay, -0.46f},
      {0.0f, ay, 0.0f},         {-0.42f, ay, 0.0f},
      {-0.42f, ay, 0.0f},       {-0.34f, ay, -0.038f},
      {-0.42f, ay, 0.0f},       {-0.34f, ay, 0.038f},
      {0.0f, ay, 0.0f},         {0.0f, ay + 0.30f, 0.0f},
      {0.0f, ay + 0.30f, 0.0f}, {-0.025f, ay + 0.24f, 0.0f},
      {0.0f, ay + 0.30f, 0.0f}, {0.025f, ay + 0.24f, 0.0f},
  }};
  gl::GenVertexArrays(1, &axes_vao_);
  gl::GenBuffers(1, &axes_vbo_);
  gl::BindVertexArray(axes_vao_);
  gl::BindBuffer(GL_ARRAY_BUFFER, axes_vbo_);
  gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(axes_pts.size() * sizeof(glm::vec3)), axes_pts.data(), GL_STATIC_DRAW);
  gl::EnableVertexAttribArray(0);
  gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);

  constexpr float kFovLen = 1.65f;
  const float fov_rad = std::tan(glm::radians(30.0f)) * kFovLen;
  constexpr int kConeSegs = 28;
  std::vector<glm::vec3> cone_tris;
  for (int i = 0; i < kConeSegs; ++i) {
    const float a0 = (static_cast<float>(i) / kConeSegs) * 2.0f * kPi;
    const float a1 = (static_cast<float>(i + 1) / kConeSegs) * 2.0f * kPi;
    cone_tris.emplace_back(0.0f, 0.0f, 0.0f);
    cone_tris.emplace_back(std::cos(a0) * fov_rad, std::sin(a0) * fov_rad, -kFovLen);
    cone_tris.emplace_back(std::cos(a1) * fov_rad, std::sin(a1) * fov_rad, -kFovLen);
  }
  cone_vertex_count_ = static_cast<GLsizei>(cone_tris.size());
  gl::GenVertexArrays(1, &cone_vao_);
  gl::GenBuffers(1, &cone_vbo_);
  gl::BindVertexArray(cone_vao_);
  gl::BindBuffer(GL_ARRAY_BUFFER, cone_vbo_);
  gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(cone_tris.size() * sizeof(glm::vec3)), cone_tris.data(), GL_STATIC_DRAW);
  gl::EnableVertexAttribArray(0);
  gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);

  gl::GenVertexArrays(1, &bearing_vao_);
  gl::GenBuffers(1, &bearing_vbo_);
  gl::BindVertexArray(bearing_vao_);
  gl::BindBuffer(GL_ARRAY_BUFFER, bearing_vbo_);
  gl::BufferData(GL_ARRAY_BUFFER, sizeof(glm::vec3) * 2, nullptr, GL_DYNAMIC_DRAW);
  gl::EnableVertexAttribArray(0);
  gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);

  gl::GenVertexArrays(1, &tof_lines_vao_);
  gl::GenBuffers(1, &tof_lines_vbo_);
  gl::BindVertexArray(tof_lines_vao_);
  gl::BindBuffer(GL_ARRAY_BUFFER, tof_lines_vbo_);
  gl::BufferData(GL_ARRAY_BUFFER, sizeof(glm::vec3) * 6, nullptr, GL_DYNAMIC_DRAW);
  gl::EnableVertexAttribArray(0);
  gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);

  gl::GenVertexArrays(1, &tof_planes_vao_);
  gl::GenBuffers(1, &tof_planes_vbo_);
  gl::BindVertexArray(tof_planes_vao_);
  gl::BindBuffer(GL_ARRAY_BUFFER, tof_planes_vbo_);
  gl::BufferData(GL_ARRAY_BUFFER, sizeof(glm::vec3) * 18, nullptr, GL_DYNAMIC_DRAW);
  gl::EnableVertexAttribArray(0);
  gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);

  gl::GenVertexArrays(1, &tof_edges_vao_);
  gl::GenBuffers(1, &tof_edges_vbo_);
  gl::BindVertexArray(tof_edges_vao_);
  gl::BindBuffer(GL_ARRAY_BUFFER, tof_edges_vbo_);
  gl::BufferData(GL_ARRAY_BUFFER, sizeof(glm::vec3) * 24, nullptr, GL_DYNAMIC_DRAW);
  gl::EnableVertexAttribArray(0);
  gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);

  gl::BindVertexArray(0);
}

void DigitalTwinRenderer::EnsureFramebufferSize(int width, int height) {
  if (width == fbo_width_ && height == fbo_height_ && fbo_ != 0) return;

  fbo_width_ = width;
  fbo_height_ = height;

  if (fbo_depth_rbo_) gl::DeleteRenderbuffers(1, &fbo_depth_rbo_);
  if (fbo_color_tex_) glDeleteTextures(1, &fbo_color_tex_);
  if (fbo_) gl::DeleteFramebuffers(1, &fbo_);

  gl::GenFramebuffers(1, &fbo_);
  gl::BindFramebuffer(GL_FRAMEBUFFER, fbo_);

  glGenTextures(1, &fbo_color_tex_);
  glBindTexture(GL_TEXTURE_2D, fbo_color_tex_);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fbo_color_tex_, 0);

  gl::GenRenderbuffers(1, &fbo_depth_rbo_);
  gl::BindRenderbuffer(GL_RENDERBUFFER, fbo_depth_rbo_);
  gl::RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, width, height);
  gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, fbo_depth_rbo_);

  gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
}

void DigitalTwinRenderer::RenderPanel(const core::TelemetrySnapshot& snap, float dt) {
  // Auto-manage camera stream lifecycle when switching between SIM and LIVE WS
  if (snap.source != last_telemetry_source_) {
    last_telemetry_source_ = snap.source;
    if (snap.source == core::TelemetrySource::WebSocket && show_cam_pip_) {
      cam_client_.Connect(cam_ws_url_);
    } else if (snap.source == core::TelemetrySource::Sim) {
      cam_client_.Disconnect();
    }
  }

  if (snap.latest && snap.latest->target_dist_m.has_value()) {
    const double cur_t = snap.latest->t;
    const double cur_d = *snap.latest->target_dist_m;
    if (rate_ref_t_ < 0.0 || cur_t < rate_ref_t_) {
      rate_ref_t_ = cur_t;
      rate_ref_dist_ = cur_d;
      dist_rate_mps_ = std::nullopt;
    } else if (cur_t - rate_ref_t_ >= 0.25) {
      dist_rate_mps_ = (cur_d - rate_ref_dist_) / (cur_t - rate_ref_t_);
      rate_ref_t_ = cur_t;
      rate_ref_dist_ = cur_d;
    }
  } else {
    rate_ref_t_ = -1.0;
    dist_rate_mps_ = std::nullopt;
  }

  ImGui::TextColored(ui::Palette::kTextSecondary, "EGO FRAME (0,0)  |  MODELS: HW-CAD");

  const float controls_w = 276.0f;
  const float right_x = ImGui::GetWindowWidth() - controls_w - 10.0f;
  if (right_x > ImGui::GetCursorPosX() + 10.0f) {
    ImGui::SameLine(right_x);
  } else {
    ImGui::SameLine();
  }

  if (show_cam_pip_) {
    ImGui::PushStyleColor(ImGuiCol_Button, ui::Palette::kStatusOk);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 1.00f, 1.00f, 1.00f));
  }
  if (ImGui::Button("CAM PiP", ImVec2(72.0f, 0.0f))) {
    show_cam_pip_ = !show_cam_pip_;
    if (show_cam_pip_ && snap.source == core::TelemetrySource::WebSocket && !cam_client_.IsActive()) {
      cam_client_.Connect(cam_ws_url_);
    } else if (!show_cam_pip_) {
      cam_client_.Disconnect();
    }
  }
  if (show_cam_pip_) ImGui::PopStyleColor(2);
  ImGui::SameLine();

  auto preset_btn = [&](const char* label, CameraPreset target) {
    const bool active = (preset_ == target);
    if (active) {
      ImGui::PushStyleColor(ImGuiCol_Button, ui::Palette::kAccentPrimary);
      ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 1.00f, 1.00f, 1.00f));
    }
    if (ImGui::Button(label, ImVec2(56.0f, 0.0f))) preset_ = target;
    if (active) ImGui::PopStyleColor(2);
  };

  preset_btn("CHASE", CameraPreset::Chase);
  ImGui::SameLine();
  preset_btn("TOP", CameraPreset::Top);
  ImGui::SameLine();
  preset_btn("FREE", CameraPreset::Free);

  ImVec2 avail = ImGui::GetContentRegionAvail();
  const int w = std::max(64, static_cast<int>(avail.x));
  const int h = std::max(64, static_cast<int>(avail.y));

  if (!EnsureInitialized()) {
    ImGui::TextColored(ui::Palette::kStatusDanger, "OpenGL 3.3 3D context initialization failed.");
    return;
  }

  EnsureFramebufferSize(w, h);
  RenderScene(snap, dt, w, h);

  const ImVec2 canvas_min = ImGui::GetCursorScreenPos();
  ImGui::Image(
      static_cast<ImTextureID>(static_cast<std::intptr_t>(fbo_color_tex_)),
      ImVec2(static_cast<float>(w), static_cast<float>(h)),
      ImVec2(0.0f, 1.0f),
      ImVec2(1.0f, 0.0f));

  if (ImGui::IsItemHovered()) {
    const ImGuiIO& io = ImGui::GetIO();
    if (std::abs(io.MouseWheel) > 1e-4f) {
      cam_distance_ = std::clamp(cam_distance_ * (1.0f - io.MouseWheel * 0.12f), 0.35f, 9.0f);
    }
    if (ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
      if (preset_ != CameraPreset::Free) preset_ = CameraPreset::Free;
      cam_yaw_ -= io.MouseDelta.x * 0.0075f;
      cam_pitch_ = std::clamp(cam_pitch_ + io.MouseDelta.y * 0.0065f, 0.06f, 1.50f);
    }
    if (ImGui::IsMouseDragging(ImGuiMouseButton_Right) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
      if (preset_ != CameraPreset::Free) preset_ = CameraPreset::Free;
      const glm::vec3 right(std::cos(cam_yaw_), 0.0f, -std::sin(cam_yaw_));
      const glm::vec3 fwd(-std::sin(cam_yaw_), 0.0f, -std::cos(cam_yaw_));
      const float pan_scale = cam_distance_ * 0.0016f;
      cam_target_ -= right * (io.MouseDelta.x * pan_scale);
      cam_target_ += fwd * (io.MouseDelta.y * pan_scale);
    }
  }

  ImDrawList* dl = ImGui::GetWindowDrawList();
  const float fw = static_cast<float>(w);
  const float fh = static_cast<float>(h);

  char cap_label[32];
  std::snprintf(cap_label, sizeof(cap_label), "%.2fm CAP", capture_range_m_);

  DrawWorldLabel(dl, {0.0f, 0.05f, -0.62f}, last_vp_, canvas_min, fw, fh, "+X FWD", IM_COL32(195, 35, 35, 255));
  DrawWorldLabel(dl, {-0.50f, 0.05f, 0.0f}, last_vp_, canvas_min, fw, fh, "+Y LEFT", IM_COL32(14, 135, 82, 255));
  DrawWorldLabel(dl, {0.16f, 0.02f, -capture_range_m_}, last_vp_, canvas_min, fw, fh, cap_label, IM_COL32(14, 135, 82, 255));
  DrawWorldLabel(dl, {0.14f, 0.02f, -1.0f}, last_vp_, canvas_min, fw, fh, "1.0m", IM_COL32(72, 80, 94, 240));
  DrawWorldLabel(dl, {0.14f, 0.02f, -1.5f}, last_vp_, canvas_min, fw, fh, "1.5m", IM_COL32(72, 80, 94, 240));
  DrawWorldLabel(dl, {0.18f, 0.02f, -2.0f}, last_vp_, canvas_min, fw, fh, "2.0m ToF", IM_COL32(72, 80, 94, 240));

  if (last_has_target_) {
    DrawWorldLabel(
        dl,
        last_outlaw_pos_ + glm::vec3(0.0f, 0.16f, 0.0f),
        last_vp_,
        canvas_min,
        fw,
        fh,
        "OUTLAW (REL)",
        IM_COL32(185, 105, 10, 255));
  }

  const ImU32 hud_bg = IM_COL32(252, 253, 255, 235);
  const ImU32 hud_border = ImGui::ColorConvertFloat4ToU32(ui::Palette::kBorderSubtle);

  const std::string lock_str = (snap.status == core::LinkStatus::LinkLost)
                                   ? "LINK_LOST"
                                   : (snap.latest ? snap.latest->lock_state : "SEARCH");
  const ImVec4 lock_col = (snap.status == core::LinkStatus::LinkLost)
                              ? ui::Palette::kStatusDanger
                              : (lock_str == "LOCKED")
                                    ? ui::Palette::kStatusOk
                                    : (lock_str == "KALMAN")
                                          ? ui::Palette::kStatusWarn
                                          : ui::Palette::kTextSecondary;

  const double drive_mag = snap.latest
                               ? std::max(std::abs(snap.latest->vl), std::abs(snap.latest->vr))
                               : 1.0;
  const bool in_range = snap.latest && snap.latest->target_dist_m.has_value() &&
                        (*snap.latest->target_dist_m <= static_cast<double>(capture_range_m_) + 0.05);
  const bool drive_zero = (drive_mag < 0.05);
  const bool rate_zero = dist_rate_mps_.has_value() && (std::abs(*dist_rate_mps_) < 0.06);
  const bool stop_verified = in_range && drive_zero && rate_zero;

  char range_line[80] = "RANGE: -- m  |  dd/dt: -- m/s";
  char pan_line[80]   = "PAN: 0.0 deg  |  ERR_X: -- px";
  char tof_line[120]  = "ToF [-35/0/+35]: CLR / CLR / CLR mm   |   DRIVE [L/R]: 0.00 / 0.00";

  if (snap.latest) {
    const auto& p = *snap.latest;
    if (p.target_dist_m.has_value() && dist_rate_mps_.has_value()) {
      std::snprintf(range_line, sizeof(range_line), "RANGE: %.2f m  |  dd/dt: %+.2f m/s", *p.target_dist_m, *dist_rate_mps_);
    } else if (p.target_dist_m.has_value()) {
      std::snprintf(range_line, sizeof(range_line), "RANGE: %.2f m  |  dd/dt: -- m/s", *p.target_dist_m);
    }

    if (p.err_x.has_value()) {
      std::snprintf(pan_line, sizeof(pan_line), "PAN: %.1f deg  |  ERR_X: %.0f px", p.pan_deg, *p.err_x);
    } else {
      std::snprintf(pan_line, sizeof(pan_line), "PAN: %.1f deg  |  ERR_X: -- px", p.pan_deg);
    }

    auto fmt_tof = [](int mm, char* buf, std::size_t sz) {
      if (mm <= 0 || mm > kTofMaxMm) std::snprintf(buf, sz, "CLR");
      else std::snprintf(buf, sz, "%d", mm);
    };
    char t0[12], t1[12], t2[12];
    fmt_tof(p.tof_mm[0], t0, sizeof(t0));
    fmt_tof(p.tof_mm[1], t1, sizeof(t1));
    fmt_tof(p.tof_mm[2], t2, sizeof(t2));
    std::snprintf(
        tof_line,
        sizeof(tof_line),
        "ToF [-35/0/+35]: %s / %s / %s mm   |   DRIVE [L/R]: %.2f / %.2f",
        t0, t1, t2, p.vl, p.vr);
  }

  const ImVec2 tl_min(canvas_min.x + 10.0f, canvas_min.y + 10.0f);
  const ImVec2 tl_max(tl_min.x + 266.0f, tl_min.y + 84.0f);
  dl->AddRectFilled(tl_min, tl_max, hud_bg, 3.0f);
  dl->AddRect(tl_min, tl_max, hud_border, 3.0f);
  dl->AddText(ImVec2(tl_min.x + 9.0f, tl_min.y + 7.0f), ImGui::ColorConvertFloat4ToU32(ui::Palette::kTextSecondary), "TRACK:");
  dl->AddText(ImVec2(tl_min.x + 56.0f, tl_min.y + 7.0f), ImGui::ColorConvertFloat4ToU32(lock_col), lock_str.c_str());
  dl->AddText(ImVec2(tl_min.x + 9.0f, tl_min.y + 24.0f), ImGui::ColorConvertFloat4ToU32(ui::Palette::kTextPrimary), range_line);
  dl->AddText(ImVec2(tl_min.x + 9.0f, tl_min.y + 41.0f), ImGui::ColorConvertFloat4ToU32(ui::Palette::kTextPrimary), pan_line);
  dl->AddLine(ImVec2(tl_min.x + 8.0f, tl_min.y + 60.0f), ImVec2(tl_max.x - 8.0f, tl_min.y + 60.0f), hud_border);
  dl->AddText(ImVec2(tl_min.x + 9.0f, tl_min.y + 65.0f), ImGui::ColorConvertFloat4ToU32(ui::Palette::kTextSecondary), "STOP PROOF:");
  dl->AddText(
      ImVec2(tl_min.x + 88.0f, tl_min.y + 65.0f),
      ImGui::ColorConvertFloat4ToU32(stop_verified ? ui::Palette::kStatusOk : ui::Palette::kTextSecondary),
      stop_verified ? "VERIFIED (u=0, dd/dt=0)" : "NOT STOPPED");

  const float bl_w = std::min(fw - 20.0f, 465.0f);
  const ImVec2 bl_min(canvas_min.x + 10.0f, canvas_min.y + fh - 34.0f);
  const ImVec2 bl_max(bl_min.x + bl_w, bl_min.y + 24.0f);
  dl->AddRectFilled(bl_min, bl_max, hud_bg, 3.0f);
  dl->AddRect(bl_min, bl_max, hud_border, 3.0f);
  dl->AddText(ImVec2(bl_min.x + 9.0f, bl_min.y + 5.0f), ImGui::ColorConvertFloat4ToU32(ui::Palette::kTextPrimary), tof_line);

  // Live Camera PiP Window (Bottom-Right Corner)
  if (show_cam_pip_) {
    UpdateAndDrawCameraPip(snap, canvas_min, fw, fh);
  }
}

void DigitalTwinRenderer::UpdateAndDrawCameraPip(
    const core::TelemetrySnapshot& snap,
    ImVec2 canvas_min,
    float fw,
    float fh) {
  if (snap.source == core::TelemetrySource::Sim) {
    cam_client_.RenderSimPreview(snap, ImGui::GetTime());
  }

  const net::CameraFrameView view = cam_client_.ConsumeLatestRgba(cam_rgba_scratch_);
  if (view.has_new_frame && view.width > 0 && view.height > 0 && cam_tex_ != 0) {
    glBindTexture(GL_TEXTURE_2D, cam_tex_);
    if (view.width != cam_tex_w_ || view.height != cam_tex_h_) {
      cam_tex_w_ = view.width;
      cam_tex_h_ = view.height;
      glTexImage2D(
          GL_TEXTURE_2D,
          0,
          GL_RGBA8,
          cam_tex_w_,
          cam_tex_h_,
          0,
          GL_RGBA,
          GL_UNSIGNED_BYTE,
          cam_rgba_scratch_.data());
    } else {
      glTexSubImage2D(
          GL_TEXTURE_2D,
          0,
          0,
          0,
          cam_tex_w_,
          cam_tex_h_,
          GL_RGBA,
          GL_UNSIGNED_BYTE,
          cam_rgba_scratch_.data());
    }
    glBindTexture(GL_TEXTURE_2D, 0);
  }

  const float max_pip_w = expand_cam_pip_ ? std::min(380.0f, fw * 0.56f) : std::min(248.0f, fw * 0.42f);
  const float pip_w = std::max(160.0f, max_pip_w);
  const float img_h = pip_w * (9.0f / 16.0f);
  const bool is_live_ws = (snap.source == core::TelemetrySource::WebSocket);
  const float header_h = 22.0f;
  const float footer_h = is_live_ws ? 26.0f : 0.0f;
  const float pip_h = header_h + img_h + footer_h;

  // Keep above bottom-left ToF bar on narrow viewports
  const float bottom_margin = (fw < 760.0f) ? 42.0f : 10.0f;
  const ImVec2 pip_pos(canvas_min.x + fw - pip_w - 10.0f, canvas_min.y + fh - pip_h - bottom_margin);

  ImGui::SetCursorScreenPos(pip_pos);
  ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.985f, 0.988f, 0.994f, 0.96f));
  ImGui::PushStyleColor(ImGuiCol_Border, ui::Palette::kBorderActive);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.0f, 3.0f));
  ImGui::BeginChild("CameraPipCard", ImVec2(pip_w, pip_h), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

  char cam_hdr[64];
  std::snprintf(cam_hdr, sizeof(cam_hdr), "VISION [%s %.0ffps]", view.status_text.c_str(), view.fps);
  ImGui::TextColored(view.connected ? ui::Palette::kStatusOk : ui::Palette::kTextSecondary, "%s", cam_hdr);

  const float zoom_btn_w = 32.0f;
  const float zoom_x = pip_w - zoom_btn_w - 6.0f;
  if (zoom_x > ImGui::GetCursorPosX() + 6.0f) {
    ImGui::SameLine(zoom_x);
  } else {
    ImGui::SameLine();
  }
  if (ImGui::SmallButton(expand_cam_pip_ ? "1X" : "2X")) {
    expand_cam_pip_ = !expand_cam_pip_;
  }

  const float inner_w = pip_w - 8.0f;
  const float inner_h = img_h - 4.0f;
  if (cam_tex_w_ > 0 && cam_tex_h_ > 0 && cam_tex_ != 0) {
    ImGui::Image(
        static_cast<ImTextureID>(static_cast<std::intptr_t>(cam_tex_)),
        ImVec2(inner_w, inner_h),
        ImVec2(0.0f, 0.0f),
        ImVec2(1.0f, 1.0f));
  } else {
    ImGui::Dummy(ImVec2(inner_w, inner_h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 rmin = ImGui::GetItemRectMin();
    const ImVec2 rmax = ImGui::GetItemRectMax();
    dl->AddRectFilled(rmin, rmax, IM_COL32(236, 240, 246, 255));
    dl->AddText(ImVec2(rmin.x + 10.0f, (rmin.y + rmax.y) * 0.5f - 7.0f), IM_COL32(95, 104, 118, 255), "Waiting for JPEG stream...");
  }

  if (is_live_ws) {
    const float btn_w = 46.0f;
    ImGui::SetNextItemWidth(std::max(80.0f, inner_w - btn_w - 4.0f));
    ImGui::InputTextWithHint("##cam_url", "ws://localhost:8000/ws/camera", cam_ws_url_, sizeof(cam_ws_url_));
    ImGui::SameLine();
    if (ImGui::Button("Link", ImVec2(btn_w, 0.0f))) {
      cam_client_.Connect(cam_ws_url_);
    }
  }

  ImGui::EndChild();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(2);
}

void DigitalTwinRenderer::RenderScene(const core::TelemetrySnapshot& snap, float dt, int width, int height) {
  if (preset_ == CameraPreset::Chase) {
    cam_yaw_ += (0.28f - cam_yaw_) * 0.12f;
    cam_pitch_ += (0.52f - cam_pitch_) * 0.12f;
    cam_distance_ += (1.95f - cam_distance_) * 0.12f;
    cam_target_ += (glm::vec3(0.0f, 0.12f, -0.65f) - cam_target_) * 0.12f;
  } else if (preset_ == CameraPreset::Top) {
    cam_yaw_ += (0.0f - cam_yaw_) * 0.12f;
    cam_pitch_ += (1.48f - cam_pitch_) * 0.12f;
    cam_distance_ += (2.85f - cam_distance_) * 0.12f;
    cam_target_ += (glm::vec3(0.0f, 0.05f, -0.75f) - cam_target_) * 0.12f;
  }

  const glm::vec3 cam_pos = cam_target_ + glm::vec3(
      cam_distance_ * std::cos(cam_pitch_) * std::sin(cam_yaw_),
      cam_distance_ * std::sin(cam_pitch_),
      cam_distance_ * std::cos(cam_pitch_) * std::cos(cam_yaw_));

  const float aspect = static_cast<float>(width) / static_cast<float>(std::max(1, height));
  const glm::mat4 proj = glm::perspective(glm::radians(46.0f), aspect, 0.05f, 40.0f);
  const glm::mat4 view = glm::lookAt(cam_pos, cam_target_, glm::vec3(0.0f, 1.0f, 0.0f));
  const glm::mat4 vp = proj * view;
  last_vp_ = vp;

  const double default_motors[4] = {0.0, 0.0, 0.0, 0.0};
  const double* motors = snap.latest ? snap.latest->motors_m4.data() : default_motors;
  const float pan_deg = snap.latest ? static_cast<float>(snap.latest->pan_deg) : 0.0f;
  const bool strobe_active = snap.latest && (snap.latest->phase == "NOTIFY" || snap.latest->alert);
  const int strobe_tick = static_cast<int>(ImGui::GetTime() * 9.0);
  const bool strobe_red = strobe_active && ((strobe_tick % 2) == 0);
  const bool strobe_blue = strobe_active && ((strobe_tick % 2) != 0);

  sheriff_model_.UpdateKinematics(dt, motors, pan_deg, strobe_red, strobe_blue, strobe_active);

  const bool has_target = snap.latest && snap.latest->target_dist_m.has_value();
  last_has_target_ = has_target;

  glm::vec3 outlaw_pos(0.0f, 0.0f, -1.25f);
  glm::mat4 outlaw_world(1.0f);
  if (has_target) {
    const float target_dist = static_cast<float>(*snap.latest->target_dist_m);
    const float err_x = snap.latest->err_x.has_value() ? static_cast<float>(*snap.latest->err_x) : 0.0f;
    const float bearing_rad = glm::radians(pan_deg + err_x * 0.045f);
    outlaw_pos = glm::vec3(std::sin(bearing_rad) * target_dist, 0.0f, -std::cos(bearing_rad) * target_dist);
    outlaw_world =
        glm::translate(glm::mat4(1.0f), outlaw_pos) *
        glm::rotate(glm::mat4(1.0f), -bearing_rad * 0.35f, glm::vec3(0.0f, 1.0f, 0.0f));
    last_outlaw_pos_ = outlaw_pos;

    const double outlaw_spin = (snap.latest->phase == "NOTIFY") ? 0.0 : 0.45;
    const double outlaw_m4[4] = {outlaw_spin, outlaw_spin, outlaw_spin, outlaw_spin};
    outlaw_model_.UpdateKinematics(dt, outlaw_m4, 0.0f, false, false, false);
  }

  gl::BindFramebuffer(GL_FRAMEBUFFER, fbo_);
  glViewport(0, 0, width, height);
  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_TRUE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  const glm::vec3 bg_color(0.915f, 0.925f, 0.942f);
  glClearColor(bg_color.r, bg_color.g, bg_color.b, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  // 1. Lit meshes
  gl::UseProgram(lit_program_);
  gl::UniformMatrix4fv(loc_vp_, 1, GL_FALSE, glm::value_ptr(vp));
  gl::Uniform3fv(loc_fog_color_, 1, glm::value_ptr(bg_color));
  gl::Uniform3fv(loc_cam_pos_, 1, glm::value_ptr(cam_pos));

  const glm::mat4 identity(1.0f);
  const glm::vec4 ground_col(0.955f, 0.962f, 0.973f, 1.0f);
  const glm::vec3 zero_emissive(0.0f);
  gl::UniformMatrix4fv(loc_model_, 1, GL_FALSE, glm::value_ptr(identity));
  gl::Uniform4fv(loc_base_color_, 1, glm::value_ptr(ground_col));
  gl::Uniform3fv(loc_emissive_, 1, glm::value_ptr(zero_emissive));
  gl::Uniform1i(loc_has_tex_, 0);
  gl::BindVertexArray(ground_vao_);
  glDrawArrays(GL_TRIANGLES, 0, 6);

  sheriff_model_.Draw(lit_program_, identity, loc_model_, loc_base_color_, loc_emissive_, loc_has_tex_);

  if (has_target) {
    outlaw_model_.Draw(lit_program_, outlaw_world, loc_model_, loc_base_color_, loc_emissive_, loc_has_tex_);
  }

  // 2. Unlit overlays
  gl::UseProgram(unlit_program_);

  glDepthMask(GL_FALSE);
  const glm::vec4 shadow_col(0.12f, 0.15f, 0.20f, 0.22f);
  gl::BindVertexArray(shadow_vao_);
  gl::Uniform4fv(loc_unlit_color_, 1, glm::value_ptr(shadow_col));
  gl::UniformMatrix4fv(loc_unlit_mvp_, 1, GL_FALSE, glm::value_ptr(vp));
  glDrawArrays(GL_TRIANGLES, 0, 6);
  if (has_target) {
    const glm::mat4 outlaw_shadow_mvp = vp * outlaw_world;
    gl::UniformMatrix4fv(loc_unlit_mvp_, 1, GL_FALSE, glm::value_ptr(outlaw_shadow_mvp));
    glDrawArrays(GL_TRIANGLES, 0, 6);
  }
  glDepthMask(GL_TRUE);

  // Grid
  gl::UniformMatrix4fv(loc_unlit_mvp_, 1, GL_FALSE, glm::value_ptr(vp));
  const glm::vec4 grid_col(0.76f, 0.79f, 0.84f, 0.85f);
  gl::Uniform4fv(loc_unlit_color_, 1, glm::value_ptr(grid_col));
  gl::BindVertexArray(grid_vao_);
  glDrawArrays(GL_LINES, 0, grid_vertex_count_);

  // Concentric range rings
  gl::BindVertexArray(ring_vao_);
  const std::array<float, 4> ring_radii = {capture_range_m_, 1.0f, 1.5f, 2.0f};
  for (std::size_t r_idx = 0; r_idx < ring_radii.size(); ++r_idx) {
    const float r = ring_radii[r_idx];
    const glm::mat4 rmvp = vp * glm::scale(glm::mat4(1.0f), glm::vec3(r, 1.0f, r));
    const glm::vec4 rcol = (r_idx == 0)
                               ? glm::vec4(0.06f, 0.56f, 0.35f, 0.90f)
                               : glm::vec4(0.64f, 0.68f, 0.75f, 0.65f);
    gl::UniformMatrix4fv(loc_unlit_mvp_, 1, GL_FALSE, glm::value_ptr(rmvp));
    gl::Uniform4fv(loc_unlit_color_, 1, glm::value_ptr(rcol));
    glDrawArrays(GL_LINES, 0, ring_vertex_count_);
  }

  // Body axes
  gl::UniformMatrix4fv(loc_unlit_mvp_, 1, GL_FALSE, glm::value_ptr(vp));
  gl::BindVertexArray(axes_vao_);
  const glm::vec4 ax_x(0.82f, 0.18f, 0.18f, 1.0f);
  const glm::vec4 ax_y(0.06f, 0.56f, 0.34f, 1.0f);
  const glm::vec4 ax_z(0.14f, 0.42f, 0.84f, 1.0f);
  gl::Uniform4fv(loc_unlit_color_, 1, glm::value_ptr(ax_x));
  glDrawArrays(GL_LINES, 0, 6);
  gl::Uniform4fv(loc_unlit_color_, 1, glm::value_ptr(ax_y));
  glDrawArrays(GL_LINES, 6, 6);
  gl::Uniform4fv(loc_unlit_color_, 1, glm::value_ptr(ax_z));
  glDrawArrays(GL_LINES, 12, 6);

  // Outlaw target ring & bearing line
  if (has_target) {
    glm::vec4 target_col(0.45f, 0.50f, 0.58f, 0.85f);
    if (snap.status == core::LinkStatus::LinkLost) {
      target_col = glm::vec4(0.82f, 0.18f, 0.18f, 0.92f);
    } else if (snap.latest->lock_state == "LOCKED") {
      target_col = glm::vec4(0.06f, 0.56f, 0.35f, 0.92f);
    } else if (snap.latest->lock_state == "KALMAN") {
      target_col = glm::vec4(0.80f, 0.48f, 0.04f, 0.92f);
    }

    const glm::mat4 target_ring_mvp =
        vp * glm::translate(glm::mat4(1.0f), outlaw_pos) * glm::scale(glm::mat4(1.0f), glm::vec3(0.17f, 1.0f, 0.17f));
    gl::UniformMatrix4fv(loc_unlit_mvp_, 1, GL_FALSE, glm::value_ptr(target_ring_mvp));
    gl::Uniform4fv(loc_unlit_color_, 1, glm::value_ptr(target_col));
    gl::BindVertexArray(ring_vao_);
    glDrawArrays(GL_LINES, 0, ring_vertex_count_);

    const glm::vec3 b_verts[2] = {
        {0.0f, 0.02f, 0.0f},
        {outlaw_pos.x, 0.02f, outlaw_pos.z},
    };
    gl::BindBuffer(GL_ARRAY_BUFFER, bearing_vbo_);
    gl::BufferSubData(GL_ARRAY_BUFFER, 0, sizeof(b_verts), b_verts);
    gl::UniformMatrix4fv(loc_unlit_mvp_, 1, GL_FALSE, glm::value_ptr(vp));
    const glm::vec4 b_col(target_col.r, target_col.g, target_col.b, 0.65f);
    gl::Uniform4fv(loc_unlit_color_, 1, glm::value_ptr(b_col));
    gl::BindVertexArray(bearing_vao_);
    glDrawArrays(GL_LINES, 0, 2);
  }

  // 3x VL53L0X ToF rays
  const std::array<int, 3> tof_mm = snap.latest ? snap.latest->tof_mm : std::array<int, 3>{0, 0, 0};
  const float ray_angles[3] = {glm::radians(-35.0f), 0.0f, glm::radians(35.0f)};
  const float ray_x_offsets[3] = {-0.044f, 0.0f, +0.044f};

  glm::vec3 line_verts[6];
  glm::vec3 plane_verts[18];
  glm::vec3 edge_verts[24];
  bool ray_hit[3] = {false, false, false};

  for (int i = 0; i < 3; ++i) {
    const bool valid_hit = (tof_mm[i] > 0 && tof_mm[i] <= kTofMaxMm);
    ray_hit[i] = valid_hit;
    const float dist_m = valid_hit ? std::clamp(static_cast<float>(tof_mm[i]) / 1000.0f, 0.05f, 2.0f) : 2.0f;
    const float ang = ray_angles[i];
    const glm::vec3 start(ray_x_offsets[i], 0.066f, -0.128f);
    const glm::vec3 end(start.x + std::sin(ang) * dist_m, 0.066f, start.z - std::cos(ang) * dist_m);

    line_verts[i * 2 + 0] = start;
    line_verts[i * 2 + 1] = end;

    const glm::vec3 right(std::cos(ang) * 0.055f, 0.0f, std::sin(ang) * 0.055f);
    const glm::vec3 up(0.0f, 0.0375f, 0.0f);
    const glm::vec3 p0 = end - right - up;
    const glm::vec3 p1 = end + right - up;
    const glm::vec3 p2 = end + right + up;
    const glm::vec3 p3 = end - right + up;

    plane_verts[i * 6 + 0] = p0; plane_verts[i * 6 + 1] = p1; plane_verts[i * 6 + 2] = p2;
    plane_verts[i * 6 + 3] = p0; plane_verts[i * 6 + 4] = p2; plane_verts[i * 6 + 5] = p3;

    edge_verts[i * 8 + 0] = p0; edge_verts[i * 8 + 1] = p1;
    edge_verts[i * 8 + 2] = p1; edge_verts[i * 8 + 3] = p2;
    edge_verts[i * 8 + 4] = p2; edge_verts[i * 8 + 5] = p3;
    edge_verts[i * 8 + 6] = p3; edge_verts[i * 8 + 7] = p0;
  }

  gl::BindBuffer(GL_ARRAY_BUFFER, tof_lines_vbo_);
  gl::BufferSubData(GL_ARRAY_BUFFER, 0, sizeof(line_verts), line_verts);
  gl::BindBuffer(GL_ARRAY_BUFFER, tof_planes_vbo_);
  gl::BufferSubData(GL_ARRAY_BUFFER, 0, sizeof(plane_verts), plane_verts);
  gl::BindBuffer(GL_ARRAY_BUFFER, tof_edges_vbo_);
  gl::BufferSubData(GL_ARRAY_BUFFER, 0, sizeof(edge_verts), edge_verts);

  auto tof_rgb = [](int mm) {
    if (mm < 300) return glm::vec3(0.82f, 0.18f, 0.18f);
    if (mm < 600) return glm::vec3(0.80f, 0.48f, 0.04f);
    return glm::vec3(0.06f, 0.56f, 0.35f);
  };

  gl::UniformMatrix4fv(loc_unlit_mvp_, 1, GL_FALSE, glm::value_ptr(vp));
  for (int i = 0; i < 3; ++i) {
    if (!ray_hit[i]) {
      const glm::vec4 clr_col(0.55f, 0.60f, 0.68f, 0.32f);
      gl::Uniform4fv(loc_unlit_color_, 1, glm::value_ptr(clr_col));
      gl::BindVertexArray(tof_lines_vao_);
      glDrawArrays(GL_LINES, i * 2, 2);
      continue;
    }

    const glm::vec3 rgb = tof_rgb(tof_mm[i]);
    const glm::vec4 ray_col(rgb, 0.92f);
    gl::Uniform4fv(loc_unlit_color_, 1, glm::value_ptr(ray_col));
    gl::BindVertexArray(tof_lines_vao_);
    glDrawArrays(GL_LINES, i * 2, 2);

    gl::BindVertexArray(tof_edges_vao_);
    glDrawArrays(GL_LINES, i * 8, 8);
  }

  glDepthMask(GL_FALSE);
  for (int i = 0; i < 3; ++i) {
    if (!ray_hit[i]) continue;
    const glm::vec4 plane_col(tof_rgb(tof_mm[i]), 0.36f);
    gl::Uniform4fv(loc_unlit_color_, 1, glm::value_ptr(plane_col));
    gl::BindVertexArray(tof_planes_vao_);
    glDrawArrays(GL_TRIANGLES, i * 6, 6);
  }

  const glm::vec3 turret_pos = sheriff_model_.GetTurretAnchorWorld(identity);
  const glm::mat4 fov_mvp =
      vp *
      glm::translate(glm::mat4(1.0f), turret_pos) *
      glm::rotate(glm::mat4(1.0f), -glm::radians(pan_deg), glm::vec3(0.0f, 1.0f, 0.0f));
  gl::UniformMatrix4fv(loc_unlit_mvp_, 1, GL_FALSE, glm::value_ptr(fov_mvp));
  const glm::vec4 fov_col(0.12f, 0.42f, 0.85f, 0.10f);
  gl::Uniform4fv(loc_unlit_color_, 1, glm::value_ptr(fov_col));
  gl::BindVertexArray(cone_vao_);
  glDrawArrays(GL_TRIANGLES, 0, cone_vertex_count_);

  glDepthMask(GL_TRUE);
  gl::BindVertexArray(0);
  gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
}

}  // namespace sheriff::render3d