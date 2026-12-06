#pragma once

#include "render3d/GlFunctions.hpp"
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace sheriff::render3d {

struct Vertex3D {
  glm::vec3 pos{0.0f};
  glm::vec3 normal{0.0f, 1.0f, 0.0f};
  glm::vec2 uv{0.0f};
};

struct GpuPrimitive {
  GLuint vao = 0;
  GLuint vbo = 0;
  GLuint ebo = 0;
  GLsizei index_count = 0;
  GLsizei vertex_count = 0;
  bool indexed = false;

  glm::vec4 base_color{0.25f, 0.30f, 0.40f, 1.0f};
  glm::vec3 emissive_color{0.0f};
  GLuint base_texture = 0;
  bool is_red_light = false;
  bool is_blue_light = false;
};

struct ModelNode {
  std::string name;
  int parent = -1;
  glm::mat4 base_local{1.0f};
  glm::mat4 dynamic_local{1.0f};
  glm::mat4 cached_world{1.0f};
  std::vector<glm::vec3> local_positions;
  std::vector<GpuPrimitive> primitives;
  std::vector<int> children;
};

struct WheelRig {
  int node_idx = -1;
  glm::vec3 local_axle{1.0f, 0.0f, 0.0f};
  float angle_rad = 0.0f;
};

class GltfModel {
 public:
  GltfModel() = default;
  ~GltfModel();

  GltfModel(const GltfModel&) = delete;
  GltfModel& operator=(const GltfModel&) = delete;

  bool LoadFromGlb(
      const std::string& path,
      float yaw_offset_rad = -1.57079632679f,
      bool force_flip_180 = false);

  // Exact procedural 3D hardware models matching physical SHERIFF & OUTLAW robots
  void BuildRealSheriff();
  void BuildRealOutlaw();
  void BuildFallbackSheriff() { BuildRealSheriff(); }
  void BuildFallbackOutlaw() { BuildRealOutlaw(); }
  void Destroy();
  void EnsureVisibleCameraTurret();

  void UpdateKinematics(
      float dt,
      const double motors_m4[4],
      float pan_deg,
      bool strobe_red,
      bool strobe_blue,
      bool strobe_active);

  void Draw(
      GLuint shader_program,
      const glm::mat4& parent_transform,
      GLint loc_model,
      GLint loc_base_color,
      GLint loc_emissive,
      GLint loc_has_tex) const;

  bool IsLoadedFromGlb() const { return loaded_from_glb_; }
  glm::vec3 GetTurretAnchorWorld(const glm::mat4& parent_transform) const;

 private:
  void NormalizeHierarchy(float yaw_offset_rad, bool force_flip_180);
  void BindRigNodes();
  void RefreshWheelAxles();
  void ComputeVertexBounds(glm::vec3& out_min, glm::vec3& out_max) const;
  void UpdateWorldMatrices(const glm::mat4& root_transform);
  static GpuPrimitive UploadPrimitive(
      const std::vector<Vertex3D>& vertices,
      const std::vector<unsigned int>& indices,
      glm::vec4 base_color,
      GLuint texture = 0);

  std::vector<ModelNode> nodes_;
  std::vector<int> root_nodes_;
  std::vector<GLuint> owned_textures_;
  glm::mat4 normalization_matrix_{1.0f};
  glm::vec3 turret_anchor_local_{0.0f, 0.205f, -0.020f};

  WheelRig wheel_fl_{};
  WheelRig wheel_bl_{};
  WheelRig wheel_fr_{};
  WheelRig wheel_br_{};
  int turret_node_ = -1;
  bool loaded_from_glb_ = false;
};

}  // namespace sheriff::render3d