#include "render3d/GltfModel.hpp"

#define TINYGLTF_IMPLEMENTATION
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "tiny_gltf.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>

namespace sheriff::render3d {

namespace {
constexpr float kPi = 3.14159265359f;
constexpr float kTwoPi = 6.28318530718f;

std::string ToLowerAscii(std::string s) {
  for (char& c : s) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return s;
}

glm::mat4 ExtractNodeLocalMatrix(const tinygltf::Node& node) {
  if (node.matrix.size() == 16) {
    glm::mat4 m(1.0f);
    for (int i = 0; i < 16; ++i) {
      glm::value_ptr(m)[i] = static_cast<float>(node.matrix[i]);
    }
    return m;
  }

  glm::vec3 t(0.0f);
  if (node.translation.size() == 3) {
    t = glm::vec3(
        static_cast<float>(node.translation[0]),
        static_cast<float>(node.translation[1]),
        static_cast<float>(node.translation[2]));
  }

  glm::quat q(1.0f, 0.0f, 0.0f, 0.0f);
  if (node.rotation.size() == 4) {
    q = glm::quat(
        static_cast<float>(node.rotation[3]),
        static_cast<float>(node.rotation[0]),
        static_cast<float>(node.rotation[1]),
        static_cast<float>(node.rotation[2]));
  }

  glm::vec3 s(1.0f);
  if (node.scale.size() == 3) {
    s = glm::vec3(
        static_cast<float>(node.scale[0]),
        static_cast<float>(node.scale[1]),
        static_cast<float>(node.scale[2]));
  }

  return glm::translate(glm::mat4(1.0f), t) * glm::mat4_cast(q) * glm::scale(glm::mat4(1.0f), s);
}

void AppendBox(
    std::vector<Vertex3D>& verts,
    std::vector<unsigned int>& inds,
    glm::vec3 center,
    glm::vec3 half_extents) {
  const glm::vec3 c = center;
  const glm::vec3 h = half_extents;

  struct Face {
    glm::vec3 n;
    glm::vec3 p0, p1, p2, p3;
  };

  const Face faces[6] = {
      {{0, 0, 1},  {c.x - h.x, c.y - h.y, c.z + h.z}, {c.x + h.x, c.y - h.y, c.z + h.z}, {c.x + h.x, c.y + h.y, c.z + h.z}, {c.x - h.x, c.y + h.y, c.z + h.z}},
      {{0, 0, -1}, {c.x + h.x, c.y - h.y, c.z - h.z}, {c.x - h.x, c.y - h.y, c.z - h.z}, {c.x - h.x, c.y + h.y, c.z - h.z}, {c.x + h.x, c.y + h.y, c.z - h.z}},
      {{1, 0, 0},  {c.x + h.x, c.y - h.y, c.z + h.z}, {c.x + h.x, c.y - h.y, c.z - h.z}, {c.x + h.x, c.y + h.y, c.z - h.z}, {c.x + h.x, c.y + h.y, c.z + h.z}},
      {{-1, 0, 0}, {c.x - h.x, c.y - h.y, c.z - h.z}, {c.x - h.x, c.y - h.y, c.z + h.z}, {c.x - h.x, c.y + h.y, c.z + h.z}, {c.x - h.x, c.y + h.y, c.z - h.z}},
      {{0, 1, 0},  {c.x - h.x, c.y + h.y, c.z + h.z}, {c.x + h.x, c.y + h.y, c.z + h.z}, {c.x + h.x, c.y + h.y, c.z - h.z}, {c.x - h.x, c.y + h.y, c.z - h.z}},
      {{0, -1, 0}, {c.x - h.x, c.y - h.y, c.z - h.z}, {c.x + h.x, c.y - h.y, c.z - h.z}, {c.x + h.x, c.y - h.y, c.z + h.z}, {c.x - h.x, c.y - h.y, c.z + h.z}},
  };

  for (const auto& f : faces) {
    const unsigned int base = static_cast<unsigned int>(verts.size());
    verts.push_back({f.p0, f.n, {0.0f, 0.0f}});
    verts.push_back({f.p1, f.n, {1.0f, 0.0f}});
    verts.push_back({f.p2, f.n, {1.0f, 1.0f}});
    verts.push_back({f.p3, f.n, {0.0f, 1.0f}});
    inds.push_back(base + 0);
    inds.push_back(base + 1);
    inds.push_back(base + 2);
    inds.push_back(base + 0);
    inds.push_back(base + 2);
    inds.push_back(base + 3);
  }
}

void AppendCylinderX(
    std::vector<Vertex3D>& verts,
    std::vector<unsigned int>& inds,
    glm::vec3 center,
    float radius,
    float half_width,
    int segments = 24) {
  for (int i = 0; i < segments; ++i) {
    const float a0 = (static_cast<float>(i) / segments) * kTwoPi;
    const float a1 = (static_cast<float>(i + 1) / segments) * kTwoPi;
    const glm::vec3 n0(0.0f, std::cos(a0), std::sin(a0));
    const glm::vec3 n1(0.0f, std::cos(a1), std::sin(a1));

    const glm::vec3 p0l(center.x - half_width, center.y + n0.y * radius, center.z + n0.z * radius);
    const glm::vec3 p0r(center.x + half_width, center.y + n0.y * radius, center.z + n0.z * radius);
    const glm::vec3 p1r(center.x + half_width, center.y + n1.y * radius, center.z + n1.z * radius);
    const glm::vec3 p1l(center.x - half_width, center.y + n1.y * radius, center.z + n1.z * radius);

    // Side wall
    const unsigned int sb = static_cast<unsigned int>(verts.size());
    verts.push_back({p0l, n0, {0.0f, 0.0f}});
    verts.push_back({p0r, n0, {1.0f, 0.0f}});
    verts.push_back({p1r, n1, {1.0f, 1.0f}});
    verts.push_back({p1l, n1, {0.0f, 1.0f}});
    inds.push_back(sb + 0); inds.push_back(sb + 1); inds.push_back(sb + 2);
    inds.push_back(sb + 0); inds.push_back(sb + 2); inds.push_back(sb + 3);

    // Left cap (-X)
    const unsigned int lb = static_cast<unsigned int>(verts.size());
    verts.push_back({{center.x - half_width, center.y, center.z}, {-1.0f, 0.0f, 0.0f}, {0.5f, 0.5f}});
    verts.push_back({p0l, {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}});
    verts.push_back({p1l, {-1.0f, 0.0f, 0.0f}, {1.0f, 0.0f}});
    inds.push_back(lb + 0); inds.push_back(lb + 1); inds.push_back(lb + 2);

    // Right cap (+X)
    const unsigned int rb = static_cast<unsigned int>(verts.size());
    verts.push_back({{center.x + half_width, center.y, center.z}, {1.0f, 0.0f, 0.0f}, {0.5f, 0.5f}});
    verts.push_back({p1r, {1.0f, 0.0f, 0.0f}, {1.0f, 0.0f}});
    verts.push_back({p0r, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}});
    inds.push_back(rb + 0); inds.push_back(rb + 1); inds.push_back(rb + 2);
  }
}

// Extrudes a 2D (z, y) side profile along X from -half_x to +half_x with outward normals
void AppendExtrudedProfileX(
    std::vector<Vertex3D>& verts,
    std::vector<unsigned int>& inds,
    const std::vector<glm::vec2>& profile_zy,
    float half_x) {
  const std::size_t n = profile_zy.size();
  if (n < 3) return;

  glm::vec2 centroid(0.0f);
  for (const auto& p : profile_zy) centroid += p;
  centroid /= static_cast<float>(n);

  // Left (-X) and Right (+X) faces
  for (int side = -1; side <= 1; side += 2) {
    const float x = static_cast<float>(side) * half_x;
    const glm::vec3 normal(static_cast<float>(side), 0.0f, 0.0f);
    const unsigned int center_idx = static_cast<unsigned int>(verts.size());
    verts.push_back({{x, centroid.y, centroid.x}, normal, {0.5f, 0.5f}});
    for (std::size_t i = 0; i < n; ++i) {
      verts.push_back({{x, profile_zy[i].y, profile_zy[i].x}, normal, {0.0f, 0.0f}});
    }
    for (std::size_t i = 0; i < n; ++i) {
      const unsigned int a = center_idx + 1 + static_cast<unsigned int>(i);
      const unsigned int b = center_idx + 1 + static_cast<unsigned int>((i + 1) % n);
      inds.push_back(center_idx);
      inds.push_back(a);
      inds.push_back(b);
    }
  }

  // Perimeter roof/hood/bumper/belly quads
  for (std::size_t i = 0; i < n; ++i) {
    const glm::vec2 p0 = profile_zy[i];
    const glm::vec2 p1 = profile_zy[(i + 1) % n];
    const float dz = p1.x - p0.x;
    const float dy = p1.y - p0.y;
    glm::vec2 n_zy(dy, -dz);
    const glm::vec2 mid = 0.5f * (p0 + p1) - centroid;
    if (glm::dot(n_zy, mid) < 0.0f) {
      n_zy = -n_zy;
    }
    const glm::vec3 edge_normal = glm::normalize(glm::vec3(0.0f, n_zy.y, n_zy.x));

    const unsigned int base = static_cast<unsigned int>(verts.size());
    verts.push_back({{-half_x, p0.y, p0.x}, edge_normal, {0.0f, 0.0f}});
    verts.push_back({{+half_x, p0.y, p0.x}, edge_normal, {1.0f, 0.0f}});
    verts.push_back({{+half_x, p1.y, p1.x}, edge_normal, {1.0f, 1.0f}});
    verts.push_back({{-half_x, p1.y, p1.x}, edge_normal, {0.0f, 1.0f}});
    inds.push_back(base + 0); inds.push_back(base + 1); inds.push_back(base + 2);
    inds.push_back(base + 0); inds.push_back(base + 2); inds.push_back(base + 3);
  }
}

void AppendRotatedBoxX(
    std::vector<Vertex3D>& verts,
    std::vector<unsigned int>& inds,
    glm::vec3 center,
    glm::vec3 half_extents,
    float angle_x_rad) {
  const std::size_t start_v = verts.size();
  AppendBox(verts, inds, {0.0f, 0.0f, 0.0f}, half_extents);
  const float c = std::cos(angle_x_rad);
  const float s = std::sin(angle_x_rad);
  for (std::size_t i = start_v; i < verts.size(); ++i) {
    const glm::vec3 p = verts[i].pos;
    const glm::vec3 n = verts[i].normal;
    verts[i].pos = glm::vec3(p.x, p.y * c - p.z * s, p.y * s + p.z * c) + center;
    verts[i].normal = glm::vec3(n.x, n.y * c - n.z * s, n.y * s + n.z * c);
  }
}

void BuildRobotWheelNode(
    ModelNode& node,
    const char* name,
    glm::vec3 pos,
    GpuPrimitive (*upload_fn)(const std::vector<Vertex3D>&, const std::vector<unsigned int>&, glm::vec4, GLuint)) {
  node.name = name;
  node.base_local = glm::translate(glm::mat4(1.0f), pos);

  // 1. Black rubber tire (r = 34 mm, width = 26 mm)
  std::vector<Vertex3D> tire_v;
  std::vector<unsigned int> tire_i;
  AppendCylinderX(tire_v, tire_i, {0.0f, 0.0f, 0.0f}, 0.034f, 0.013f, 24);
  for (const auto& vt : tire_v) node.local_positions.push_back(vt.pos);
  node.primitives.push_back(upload_fn(tire_v, tire_i, {0.11f, 0.12f, 0.14f, 1.0f}, 0));

  // 2. Dark recessed inner rim dish (adds visual contrast for spokes)
  std::vector<Vertex3D> dish_v;
  std::vector<unsigned int> dish_i;
  AppendCylinderX(dish_v, dish_i, {0.0f, 0.0f, 0.0f}, 0.022f, 0.0133f, 20);
  node.primitives.push_back(upload_fn(dish_v, dish_i, {0.18f, 0.19f, 0.21f, 1.0f}, 0));

  // 3. Bright yellow 5-spoke rim + center hub (matches real yellow 4WD robot kit wheels)
  std::vector<Vertex3D> rim_v;
  std::vector<unsigned int> rim_i;
  AppendCylinderX(rim_v, rim_i, {0.0f, 0.0f, 0.0f}, 0.007f, 0.0142f, 16);
  for (int k = 0; k < 5; ++k) {
    const float ang = (static_cast<float>(k) / 5.0f) * kTwoPi;
    AppendRotatedBoxX(rim_v, rim_i, {0.0f, 0.0f, 0.0f}, {0.0138f, 0.024f, 0.0038f}, ang);
  }
  node.primitives.push_back(upload_fn(rim_v, rim_i, {0.96f, 0.80f, 0.08f, 1.0f}, 0));
}
}  // namespace

GltfModel::~GltfModel() {
  Destroy();
}

void GltfModel::Destroy() {
  for (auto& node : nodes_) {
    for (auto& prim : node.primitives) {
      if (prim.ebo) gl::DeleteBuffers(1, &prim.ebo);
      if (prim.vbo) gl::DeleteBuffers(1, &prim.vbo);
      if (prim.vao) gl::DeleteVertexArrays(1, &prim.vao);
    }
  }
  if (!owned_textures_.empty()) {
    glDeleteTextures(static_cast<GLsizei>(owned_textures_.size()), owned_textures_.data());
    owned_textures_.clear();
  }
  nodes_.clear();
  root_nodes_.clear();
  normalization_matrix_ = glm::mat4(1.0f);
  turret_anchor_local_ = glm::vec3(0.0f, 0.205f, -0.020f);
  wheel_fl_ = WheelRig{};
  wheel_bl_ = WheelRig{};
  wheel_fr_ = WheelRig{};
  wheel_br_ = WheelRig{};
  turret_node_ = -1;
  loaded_from_glb_ = false;
}

GpuPrimitive GltfModel::UploadPrimitive(
    const std::vector<Vertex3D>& vertices,
    const std::vector<unsigned int>& indices,
    glm::vec4 base_color,
    GLuint texture) {
  GpuPrimitive prim;
  prim.base_color = base_color;
  prim.base_texture = texture;
  prim.vertex_count = static_cast<GLsizei>(vertices.size());
  prim.index_count = static_cast<GLsizei>(indices.size());
  prim.indexed = !indices.empty();

  gl::GenVertexArrays(1, &prim.vao);
  gl::GenBuffers(1, &prim.vbo);
  gl::BindVertexArray(prim.vao);

  gl::BindBuffer(GL_ARRAY_BUFFER, prim.vbo);
  gl::BufferData(
      GL_ARRAY_BUFFER,
      static_cast<GLsizeiptr>(vertices.size() * sizeof(Vertex3D)),
      vertices.data(),
      GL_STATIC_DRAW);

  if (prim.indexed) {
    gl::GenBuffers(1, &prim.ebo);
    gl::BindBuffer(GL_ELEMENT_ARRAY_BUFFER, prim.ebo);
    gl::BufferData(
        GL_ELEMENT_ARRAY_BUFFER,
        static_cast<GLsizeiptr>(indices.size() * sizeof(unsigned int)),
        indices.data(),
        GL_STATIC_DRAW);
  }

  gl::EnableVertexAttribArray(0);
  gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex3D), reinterpret_cast<void*>(offsetof(Vertex3D, pos)));
  gl::EnableVertexAttribArray(1);
  gl::VertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex3D), reinterpret_cast<void*>(offsetof(Vertex3D, normal)));
  gl::EnableVertexAttribArray(2);
  gl::VertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex3D), reinterpret_cast<void*>(offsetof(Vertex3D, uv)));

  gl::BindVertexArray(0);
  return prim;
}

void GltfModel::BuildRealSheriff() {
  Destroy();
  nodes_.resize(7);

  // Node 0: Lower blue acrylic deck + matte black faceted armored shell + ToF ports + vents + switches
  nodes_[0].name = "sheriff_body";
  {
    // 1) Blue acrylic lower chassis deck + front/rear plates + side tabs
    std::vector<Vertex3D> blue_v;
    std::vector<unsigned int> blue_i;
    AppendBox(blue_v, blue_i, {0.0f, 0.028f, 0.0f}, {0.068f, 0.0035f, 0.122f});
    AppendBox(blue_v, blue_i, {0.0f, 0.028f, -0.128f}, {0.056f, 0.0035f, 0.010f});
    AppendBox(blue_v, blue_i, {0.0f, 0.028f, +0.128f}, {0.056f, 0.0035f, 0.010f});
    AppendBox(blue_v, blue_i, {-0.080f, 0.028f, 0.0f}, {0.014f, 0.0035f, 0.026f});
    AppendBox(blue_v, blue_i, {+0.080f, 0.028f, 0.0f}, {0.014f, 0.0035f, 0.026f});
    nodes_[0].primitives.push_back(UploadPrimitive(blue_v, blue_i, {0.04f, 0.54f, 0.86f, 1.0f}));

    // 2) Brass standoffs
    std::vector<Vertex3D> brass_v;
    std::vector<unsigned int> brass_i;
    const float sx[2] = {-0.052f, 0.052f};
    const float sz[2] = {-0.106f, 0.106f};
    for (float x : sx) {
      for (float z : sz) {
        AppendBox(brass_v, brass_i, {x, 0.040f, z}, {0.0035f, 0.011f, 0.0035f});
      }
    }
    nodes_[0].primitives.push_back(UploadPrimitive(brass_v, brass_i, {0.82f, 0.64f, 0.16f, 1.0f}));

    // 3) Matte black 3D-printed armored shell (exact side profile from real SHERIFF)
    std::vector<Vertex3D> shell_v;
    std::vector<unsigned int> shell_i;
    const std::vector<glm::vec2> profile_zy = {
        {-0.126f, 0.048f},  // front bumper bottom
        {-0.126f, 0.086f},  // front bumper top
        {-0.108f, 0.106f},  // sloped nose
        {-0.068f, 0.118f},  // hood to windshield
        {-0.026f, 0.156f},  // windshield to roof
        {+0.092f, 0.156f},  // flat roof back
        {+0.128f, 0.114f},  // angled rear hatch
        {+0.118f, 0.050f},  // rear bottom
    };
    AppendExtrudedProfileX(shell_v, shell_i, profile_zy, 0.072f);
    // Roof rear electronics/buzzer block
    AppendBox(shell_v, shell_i, {0.0f, 0.163f, 0.056f}, {0.042f, 0.008f, 0.016f});
    for (const auto& vt : shell_v) nodes_[0].local_positions.push_back(vt.pos);
    nodes_[0].primitives.push_back(UploadPrimitive(shell_v, shell_i, {0.16f, 0.17f, 0.19f, 1.0f}));

    // 4) Side cooling vents (4 diagonal slots per side) + front ToF sensor cutouts
    std::vector<Vertex3D> detail_v;
    std::vector<unsigned int> detail_i;
    for (int side = -1; side <= 1; side += 2) {
      const float x = static_cast<float>(side) * 0.0725f;
      for (int k = 0; k < 4; ++k) {
        const float z = 0.046f + static_cast<float>(k) * 0.013f;
        AppendRotatedBoxX(detail_v, detail_i, {x, 0.098f, z}, {0.002f, 0.014f, 0.0028f}, 0.25f);
      }
    }
    // 3 front VL53L0X ToF modules (Left, Center, Right)
    AppendBox(detail_v, detail_i, {-0.044f, 0.066f, -0.127f}, {0.013f, 0.010f, 0.004f});
    AppendBox(detail_v, detail_i, {0.000f,  0.066f, -0.127f}, {0.013f, 0.010f, 0.004f});
    AppendBox(detail_v, detail_i, {+0.044f, 0.066f, -0.127f}, {0.013f, 0.010f, 0.004f});
    nodes_[0].primitives.push_back(UploadPrimitive(detail_v, detail_i, {0.08f, 0.10f, 0.16f, 1.0f}));

    // 5) Rear red power switch
    std::vector<Vertex3D> sw_v;
    std::vector<unsigned int> sw_i;
    AppendBox(sw_v, sw_i, {0.0f, 0.080f, 0.126f}, {0.011f, 0.012f, 0.005f});
    nodes_[0].primitives.push_back(UploadPrimitive(sw_v, sw_i, {0.82f, 0.15f, 0.15f, 1.0f}));
  }

  // Nodes 1..4: Four yellow-rimmed 4WD robot kit wheels
  BuildRobotWheelNode(nodes_[1], "wheel_fr_l", {-0.092f, 0.034f, -0.078f}, UploadPrimitive);
  BuildRobotWheelNode(nodes_[2], "wheel_ba_l", {-0.092f, 0.034f, +0.078f}, UploadPrimitive);
  BuildRobotWheelNode(nodes_[3], "wheel_fr_r", {+0.092f, 0.034f, -0.078f}, UploadPrimitive);
  BuildRobotWheelNode(nodes_[4], "wheel_ba_r", {+0.092f, 0.034f, +0.078f}, UploadPrimitive);

  // Node 5: Rotating Camera Pan Turret (MG90S servo with pink label + vertical black bracket + lens)
  nodes_[5].name = "camera";
  nodes_[5].base_local = glm::translate(glm::mat4(1.0f), {0.0f, 0.156f, -0.018f});
  {
    std::vector<Vertex3D> servo_v, label_v, lens_v;
    std::vector<unsigned int> servo_i, label_i, lens_i;

    // Servo mounting collar + MG90S body + vertical black camera cradle
    AppendBox(servo_v, servo_i, {0.0f, 0.004f, 0.0f}, {0.022f, 0.004f, 0.022f});
    AppendBox(servo_v, servo_i, {0.0f, 0.018f, 0.0f}, {0.011f, 0.013f, 0.013f});
    AppendBox(servo_v, servo_i, {0.0f, 0.035f, 0.0f}, {0.016f, 0.004f, 0.010f});
    AppendBox(servo_v, servo_i, {0.0f, 0.052f, 0.005f}, {0.017f, 0.016f, 0.004f});
    AppendBox(servo_v, servo_i, {0.0f, 0.068f, -0.002f}, {0.017f, 0.003f, 0.009f});
    nodes_[5].primitives.push_back(UploadPrimitive(servo_v, servo_i, {0.14f, 0.15f, 0.17f, 1.0f}));

    // Pink TowerPro MG90S sticker band
    AppendBox(label_v, label_i, {0.0f, 0.018f, -0.0132f}, {0.0095f, 0.0065f, 0.001f});
    nodes_[5].primitives.push_back(UploadPrimitive(label_v, label_i, {0.88f, 0.24f, 0.52f, 1.0f}));

    // Forward-facing Pi camera lens barrel (-Z)
    AppendBox(lens_v, lens_i, {0.0f, 0.052f, -0.004f}, {0.008f, 0.008f, 0.007f});
    GpuPrimitive lens_prim = UploadPrimitive(lens_v, lens_i, {0.28f, 0.72f, 0.96f, 1.0f});
    lens_prim.emissive_color = glm::vec3(0.08f, 0.25f, 0.40f);
    nodes_[5].primitives.push_back(lens_prim);
  }

  // Node 6: Roof Police Red/Blue Strobe Lightbar
  nodes_[6].name = "lightbar";
  {
    std::vector<Vertex3D> vr, vb;
    std::vector<unsigned int> ir, ib;
    AppendBox(vr, ir, {-0.023f, 0.164f, 0.024f}, {0.020f, 0.0075f, 0.009f});
    AppendBox(vb, ib, {+0.023f, 0.164f, 0.024f}, {0.020f, 0.0075f, 0.009f});

    GpuPrimitive pr = UploadPrimitive(vr, ir, {0.95f, 0.20f, 0.20f, 1.0f});
    pr.is_red_light = true;
    GpuPrimitive pb = UploadPrimitive(vb, ib, {0.18f, 0.48f, 0.98f, 1.0f});
    pb.is_blue_light = true;

    nodes_[6].primitives.push_back(pr);
    nodes_[6].primitives.push_back(pb);
  }

  root_nodes_ = {0, 1, 2, 3, 4, 5, 6};
  turret_anchor_local_ = glm::vec3(0.0f, 0.208f, -0.022f);
  UpdateWorldMatrices(glm::mat4(1.0f));
  BindRigNodes();
  RefreshWheelAxles();
  loaded_from_glb_ = false;
}

void GltfModel::BuildRealOutlaw() {
  Destroy();
  nodes_.resize(5);

  // Node 0: Orange 2-tier 4WD acrylic chassis + brass standoffs + 18650 battery pack + rear red rocker switch
  nodes_[0].name = "outlaw_chassis";
  {
    // 1) Lower & upper vibrant orange acrylic decks
    std::vector<Vertex3D> orange_v;
    std::vector<unsigned int> orange_i;
    const float deck_ys[2] = {0.028f, 0.058f};
    for (float dy : deck_ys) {
      AppendBox(orange_v, orange_i, {0.0f, dy, 0.0f}, {0.068f, 0.003f, 0.118f});
      AppendBox(orange_v, orange_i, {0.0f, dy, -0.124f}, {0.055f, 0.003f, 0.010f});
      AppendBox(orange_v, orange_i, {0.0f, dy, +0.124f}, {0.055f, 0.003f, 0.010f});
      AppendBox(orange_v, orange_i, {-0.080f, dy, 0.0f}, {0.014f, 0.003f, 0.024f});
      AppendBox(orange_v, orange_i, {+0.080f, dy, 0.0f}, {0.014f, 0.003f, 0.024f});
    }
    for (const auto& vt : orange_v) nodes_[0].local_positions.push_back(vt.pos);
    nodes_[0].primitives.push_back(UploadPrimitive(orange_v, orange_i, {0.94f, 0.38f, 0.07f, 1.0f}));

    // 2) Brass standoffs + yellow TT motor gearboxes between decks
    std::vector<Vertex3D> brass_v;
    std::vector<unsigned int> brass_i;
    const float sx[2] = {-0.052f, 0.052f};
    const float sz[2] = {-0.102f, 0.102f};
    for (float x : sx) {
      for (float z : sz) {
        AppendBox(brass_v, brass_i, {x, 0.043f, z}, {0.0035f, 0.014f, 0.0035f});
      }
    }
    // Internal TT gearbox blocks
    AppendBox(brass_v, brass_i, {-0.050f, 0.042f, -0.068f}, {0.015f, 0.011f, 0.022f});
    AppendBox(brass_v, brass_i, {+0.050f, 0.042f, -0.068f}, {0.015f, 0.011f, 0.022f});
    AppendBox(brass_v, brass_i, {-0.050f, 0.042f, +0.068f}, {0.015f, 0.011f, 0.022f});
    AppendBox(brass_v, brass_i, {+0.050f, 0.042f, +0.068f}, {0.015f, 0.011f, 0.022f});
    nodes_[0].primitives.push_back(UploadPrimitive(brass_v, brass_i, {0.86f, 0.68f, 0.14f, 1.0f}));

    // 3) Black 2-cell 18650 battery holder + rear rocker switch housing
    std::vector<Vertex3D> black_v;
    std::vector<unsigned int> black_i;
    AppendBox(black_v, black_i, {0.0f, 0.072f, 0.004f}, {0.022f, 0.011f, 0.039f});
    AppendBox(black_v, black_i, {-0.040f, 0.074f, 0.088f}, {0.010f, 0.013f, 0.014f});
    nodes_[0].primitives.push_back(UploadPrimitive(black_v, black_i, {0.14f, 0.15f, 0.17f, 1.0f}));

    // 4) White/silver rechargeable 18650 battery cells inside holder
    std::vector<Vertex3D> cell_v;
    std::vector<unsigned int> cell_i;
    AppendBox(cell_v, cell_i, {-0.009f, 0.078f, 0.004f}, {0.0075f, 0.0075f, 0.032f});
    AppendBox(cell_v, cell_i, {+0.009f, 0.078f, 0.004f}, {0.0075f, 0.0075f, 0.032f});
    nodes_[0].primitives.push_back(UploadPrimitive(cell_v, cell_i, {0.86f, 0.88f, 0.90f, 1.0f}));

    // 5) Red toggle rocker switch on rear
    std::vector<Vertex3D> red_v;
    std::vector<unsigned int> red_i;
    AppendBox(red_v, red_i, {-0.040f, 0.088f, 0.091f}, {0.007f, 0.006f, 0.008f});
    nodes_[0].primitives.push_back(UploadPrimitive(red_v, red_i, {0.88f, 0.18f, 0.16f, 1.0f}));
  }

  // Nodes 1..4: Four yellow-rimmed 4WD wheels
  BuildRobotWheelNode(nodes_[1], "wheel_fr_l", {-0.092f, 0.034f, -0.076f}, UploadPrimitive);
  BuildRobotWheelNode(nodes_[2], "wheel_ba_l", {-0.092f, 0.034f, +0.076f}, UploadPrimitive);
  BuildRobotWheelNode(nodes_[3], "wheel_fr_r", {+0.092f, 0.034f, -0.076f}, UploadPrimitive);
  BuildRobotWheelNode(nodes_[4], "wheel_ba_r", {+0.092f, 0.034f, +0.076f}, UploadPrimitive);

  root_nodes_ = {0, 1, 2, 3, 4};
  UpdateWorldMatrices(glm::mat4(1.0f));
  BindRigNodes();
  RefreshWheelAxles();
  loaded_from_glb_ = false;
}

bool GltfModel::LoadFromGlb(const std::string& path, float yaw_offset_rad, bool force_flip_180) {
  Destroy();

  tinygltf::Model model;
  tinygltf::TinyGLTF loader;
  std::string err;
  std::string warn;

  if (!loader.LoadBinaryFromFile(&model, &err, &warn, path)) {
    return false;
  }

  std::vector<GLuint> gl_textures(model.textures.size(), 0);
  for (std::size_t i = 0; i < model.textures.size(); ++i) {
    const int src = model.textures[i].source;
    if (src < 0 || static_cast<std::size_t>(src) >= model.images.size()) continue;
    const tinygltf::Image& img = model.images[src];
    if (img.image.empty() || img.width <= 0 || img.height <= 0) continue;

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    const GLenum fmt = (img.component == 3) ? GL_RGB : GL_RGBA;
    glTexImage2D(GL_TEXTURE_2D, 0, fmt, img.width, img.height, 0, fmt, GL_UNSIGNED_BYTE, img.image.data());
    gl::GenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    gl_textures[i] = tex;
    owned_textures_.push_back(tex);
  }

  nodes_.resize(model.nodes.size());
  for (std::size_t i = 0; i < model.nodes.size(); ++i) {
    const tinygltf::Node& src_node = model.nodes[i];
    ModelNode& dst = nodes_[i];
    dst.name = src_node.name;
    dst.base_local = ExtractNodeLocalMatrix(src_node);
    dst.children = src_node.children;

    for (int child_idx : src_node.children) {
      if (child_idx >= 0 && static_cast<std::size_t>(child_idx) < nodes_.size()) {
        nodes_[child_idx].parent = static_cast<int>(i);
      }
    }

    if (src_node.mesh < 0 || static_cast<std::size_t>(src_node.mesh) >= model.meshes.size()) {
      continue;
    }

    const std::string lower_name = ToLowerAscii(dst.name);
    const tinygltf::Mesh& mesh = model.meshes[src_node.mesh];
    for (const tinygltf::Primitive& prim : mesh.primitives) {
      if (prim.mode != TINYGLTF_MODE_TRIANGLES && prim.mode != -1) continue;
      auto pos_it = prim.attributes.find("POSITION");
      if (pos_it == prim.attributes.end()) continue;

      const tinygltf::Accessor& pos_acc = model.accessors[pos_it->second];
      const tinygltf::BufferView& pos_bv = model.bufferViews[pos_acc.bufferView];
      const tinygltf::Buffer& pos_buf = model.buffers[pos_bv.buffer];
      const unsigned char* pos_base = pos_buf.data.data() + pos_bv.byteOffset + pos_acc.byteOffset;
      const std::size_t pos_stride = pos_acc.ByteStride(pos_bv) ? pos_acc.ByteStride(pos_bv) : sizeof(float) * 3;

      const unsigned char* norm_base = nullptr;
      std::size_t norm_stride = 0;
      auto norm_it = prim.attributes.find("NORMAL");
      if (norm_it != prim.attributes.end()) {
        const tinygltf::Accessor& norm_acc = model.accessors[norm_it->second];
        const tinygltf::BufferView& norm_bv = model.bufferViews[norm_acc.bufferView];
        const tinygltf::Buffer& norm_buf = model.buffers[norm_bv.buffer];
        norm_base = norm_buf.data.data() + norm_bv.byteOffset + norm_acc.byteOffset;
        norm_stride = norm_acc.ByteStride(norm_bv) ? norm_acc.ByteStride(norm_bv) : sizeof(float) * 3;
      }

      const unsigned char* uv_base = nullptr;
      std::size_t uv_stride = 0;
      auto uv_it = prim.attributes.find("TEXCOORD_0");
      if (uv_it != prim.attributes.end()) {
        const tinygltf::Accessor& uv_acc = model.accessors[uv_it->second];
        const tinygltf::BufferView& uv_bv = model.bufferViews[uv_acc.bufferView];
        const tinygltf::Buffer& uv_buf = model.buffers[uv_bv.buffer];
        uv_base = uv_buf.data.data() + uv_bv.byteOffset + uv_acc.byteOffset;
        uv_stride = uv_acc.ByteStride(uv_bv) ? uv_acc.ByteStride(uv_bv) : sizeof(float) * 2;
      }

      std::vector<Vertex3D> vertices(pos_acc.count);
      dst.local_positions.reserve(dst.local_positions.size() + pos_acc.count);
      for (std::size_t v = 0; v < pos_acc.count; ++v) {
        const float* p = reinterpret_cast<const float*>(pos_base + v * pos_stride);
        vertices[v].pos = glm::vec3(p[0], p[1], p[2]);
        dst.local_positions.push_back(vertices[v].pos);
        if (norm_base) {
          const float* n = reinterpret_cast<const float*>(norm_base + v * norm_stride);
          vertices[v].normal = glm::vec3(n[0], n[1], n[2]);
        }
        if (uv_base) {
          const float* uv = reinterpret_cast<const float*>(uv_base + v * uv_stride);
          vertices[v].uv = glm::vec2(uv[0], uv[1]);
        }
      }

      std::vector<unsigned int> indices;
      if (prim.indices >= 0) {
        const tinygltf::Accessor& idx_acc = model.accessors[prim.indices];
        const tinygltf::BufferView& idx_bv = model.bufferViews[idx_acc.bufferView];
        const tinygltf::Buffer& idx_buf = model.buffers[idx_bv.buffer];
        const unsigned char* idx_base = idx_buf.data.data() + idx_bv.byteOffset + idx_acc.byteOffset;
        indices.resize(idx_acc.count);
        for (std::size_t k = 0; k < idx_acc.count; ++k) {
          if (idx_acc.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT) {
            indices[k] = reinterpret_cast<const std::uint16_t*>(idx_base)[k];
          } else if (idx_acc.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT) {
            indices[k] = reinterpret_cast<const std::uint32_t*>(idx_base)[k];
          } else if (idx_acc.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE) {
            indices[k] = idx_base[k];
          }
        }
      }

      glm::vec4 base_color(0.24f, 0.28f, 0.36f, 1.0f);
      GLuint tex_id = 0;
      if (prim.material >= 0 && static_cast<std::size_t>(prim.material) < model.materials.size()) {
        const tinygltf::Material& mat = model.materials[prim.material];
        const auto& f = mat.pbrMetallicRoughness.baseColorFactor;
        if (f.size() == 4) {
          base_color = glm::vec4(static_cast<float>(f[0]), static_cast<float>(f[1]),
                                 static_cast<float>(f[2]), static_cast<float>(f[3]));
        }
        const int tex_idx = mat.pbrMetallicRoughness.baseColorTexture.index;
        if (tex_idx >= 0 && static_cast<std::size_t>(tex_idx) < gl_textures.size()) {
          tex_id = gl_textures[tex_idx];
        }
      }

      GpuPrimitive gpu_prim = UploadPrimitive(vertices, indices, base_color, tex_id);
      if (lower_name.find("light_red") != std::string::npos) gpu_prim.is_red_light = true;
      else if (lower_name.find("light_blue") != std::string::npos) gpu_prim.is_blue_light = true;
      dst.primitives.push_back(gpu_prim);
    }
  }

  for (std::size_t i = 0; i < nodes_.size(); ++i) {
    if (nodes_[i].parent < 0) root_nodes_.push_back(static_cast<int>(i));
  }

  BindRigNodes();
  NormalizeHierarchy(yaw_offset_rad, force_flip_180);
  loaded_from_glb_ = true;
  return true;
}

void GltfModel::ComputeVertexBounds(glm::vec3& out_min, glm::vec3& out_max) const {
  out_min = glm::vec3(std::numeric_limits<float>::max());
  out_max = glm::vec3(std::numeric_limits<float>::lowest());
  bool any_vertex = false;

  for (const auto& node : nodes_) {
    for (const glm::vec3& lp : node.local_positions) {
      const glm::vec3 wp = glm::vec3(node.cached_world * glm::vec4(lp, 1.0f));
      out_min = glm::min(out_min, wp);
      out_max = glm::max(out_max, wp);
      any_vertex = true;
    }
  }
  if (!any_vertex) {
    out_min = glm::vec3(-0.10f, 0.0f, -0.12f);
    out_max = glm::vec3(0.10f, 0.12f, 0.12f);
  }
}

void GltfModel::NormalizeHierarchy(float yaw_offset_rad, bool force_flip_180) {
  UpdateWorldMatrices(glm::mat4(1.0f));
  glm::vec3 raw_min(0.0f), raw_max(0.0f);
  ComputeVertexBounds(raw_min, raw_max);

  const glm::vec3 raw_size = raw_max - raw_min;
  const float max_dim = glm::max(raw_size.x, glm::max(raw_size.y, raw_size.z));
  const float unit_scale = (max_dim > 2.0f) ? 0.001f : 1.0f;

  glm::mat4 xform = glm::scale(glm::mat4(1.0f), glm::vec3(unit_scale));
  if (force_flip_180) {
    xform = glm::rotate(glm::mat4(1.0f), kPi, glm::vec3(0.0f, 0.0f, 1.0f)) * xform;
  }
  xform = glm::rotate(glm::mat4(1.0f), yaw_offset_rad, glm::vec3(0.0f, 1.0f, 0.0f)) * xform;
  UpdateWorldMatrices(xform);

  glm::vec3 v_min(0.0f), v_max(0.0f);
  ComputeVertexBounds(v_min, v_max);
  const glm::vec3 center = 0.5f * (v_min + v_max);
  normalization_matrix_ = glm::translate(glm::mat4(1.0f), glm::vec3(-center.x, -v_min.y, -center.z)) * xform;
  UpdateWorldMatrices(normalization_matrix_);

  glm::vec3 n_min(0.0f), n_max(0.0f);
  ComputeVertexBounds(n_min, n_max);
  turret_anchor_local_ = glm::vec3(0.0f, n_max.y * 0.96f, -0.015f);
  RefreshWheelAxles();
}

void GltfModel::EnsureVisibleCameraTurret() {
  for (const auto& node : nodes_) {
    const std::string lower = ToLowerAscii(node.name);
    if (!node.primitives.empty() &&
        (lower.find("cam") != std::string::npos || lower.find("turret") != std::string::npos)) {
      return;
    }
  }
}

void GltfModel::BindRigNodes() {
  for (std::size_t i = 0; i < nodes_.size(); ++i) {
    const std::string lower = ToLowerAscii(nodes_[i].name);
    if (lower == "wheel_fr_l") wheel_fl_.node_idx = static_cast<int>(i);
    else if (lower == "wheel_ba_l") wheel_bl_.node_idx = static_cast<int>(i);
    else if (lower == "wheel_fr_r") wheel_fr_.node_idx = static_cast<int>(i);
    else if (lower == "wheel_ba_r") wheel_br_.node_idx = static_cast<int>(i);
    else if (turret_node_ < 0 && !nodes_[i].primitives.empty() &&
             (lower.find("cam") != std::string::npos || lower.find("turret") != std::string::npos)) {
      turret_node_ = static_cast<int>(i);
    }
  }
}

void GltfModel::RefreshWheelAxles() {
  auto update_axle = [&](WheelRig& rig) {
    if (rig.node_idx < 0 || static_cast<std::size_t>(rig.node_idx) >= nodes_.size()) return;
    const glm::mat3 rot_part(nodes_[rig.node_idx].cached_world);
    const glm::vec3 local_x = glm::inverse(rot_part) * glm::vec3(1.0f, 0.0f, 0.0f);
    rig.local_axle = (glm::length(local_x) > 1e-5f) ? glm::normalize(local_x) : glm::vec3(1.0f, 0.0f, 0.0f);
  };
  update_axle(wheel_fl_);
  update_axle(wheel_bl_);
  update_axle(wheel_fr_);
  update_axle(wheel_br_);
}

void GltfModel::UpdateWorldMatrices(const glm::mat4& root_transform) {
  auto traverse = [&](auto& self, int idx, const glm::mat4& parent_mat) -> void {
    if (idx < 0 || static_cast<std::size_t>(idx) >= nodes_.size()) return;
    ModelNode& node = nodes_[idx];
    node.cached_world = parent_mat * node.base_local * node.dynamic_local;
    for (int child : node.children) {
      self(self, child, node.cached_world);
    }
  };
  for (int root_idx : root_nodes_) {
    traverse(traverse, root_idx, root_transform);
  }
}

void GltfModel::UpdateKinematics(
    float dt,
    const double motors_m4[4],
    float pan_deg,
    bool strobe_red,
    bool strobe_blue,
    bool strobe_active) {
  auto spin_wheel = [&](WheelRig& rig, double cmd_percent) {
    if (rig.node_idx < 0 || static_cast<std::size_t>(rig.node_idx) >= nodes_.size()) return;
    const float norm = static_cast<float>(cmd_percent / 100.0);
    rig.angle_rad -= norm * dt * 10.0f;
    nodes_[rig.node_idx].dynamic_local = glm::rotate(glm::mat4(1.0f), rig.angle_rad, rig.local_axle);
  };

  spin_wheel(wheel_fl_, motors_m4[0]);
  spin_wheel(wheel_bl_, motors_m4[1]);
  spin_wheel(wheel_fr_, motors_m4[2]);
  spin_wheel(wheel_br_, motors_m4[3]);

  if (turret_node_ >= 0 && static_cast<std::size_t>(turret_node_) < nodes_.size()) {
    const float pan_rad = -glm::radians(pan_deg);
    nodes_[turret_node_].dynamic_local = glm::rotate(glm::mat4(1.0f), pan_rad, glm::vec3(0.0f, 1.0f, 0.0f));
  }

  for (auto& node : nodes_) {
    for (auto& prim : node.primitives) {
      if (prim.is_red_light) {
        const float glow = strobe_active ? (strobe_red ? 1.80f : 0.12f) : 0.18f;
        prim.emissive_color = glm::vec3(1.00f, 0.14f, 0.14f) * glow;
      } else if (prim.is_blue_light) {
        const float glow = strobe_active ? (strobe_blue ? 1.80f : 0.12f) : 0.18f;
        prim.emissive_color = glm::vec3(0.16f, 0.48f, 1.00f) * glow;
      }
    }
  }

  UpdateWorldMatrices(normalization_matrix_);
}

glm::vec3 GltfModel::GetTurretAnchorWorld(const glm::mat4& parent_transform) const {
  return glm::vec3(parent_transform * glm::vec4(turret_anchor_local_, 1.0f));
}

void GltfModel::Draw(
    GLuint shader_program,
    const glm::mat4& parent_transform,
    GLint loc_model,
    GLint loc_base_color,
    GLint loc_emissive,
    GLint loc_has_tex) const {
  gl::UseProgram(shader_program);

  for (const auto& node : nodes_) {
    if (node.primitives.empty()) continue;
    const glm::mat4 world_m = parent_transform * node.cached_world;
    gl::UniformMatrix4fv(loc_model, 1, GL_FALSE, glm::value_ptr(world_m));

    for (const auto& prim : node.primitives) {
      gl::Uniform4fv(loc_base_color, 1, glm::value_ptr(prim.base_color));
      gl::Uniform3fv(loc_emissive, 1, glm::value_ptr(prim.emissive_color));

      if (prim.base_texture != 0) {
        gl::ActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, prim.base_texture);
        gl::Uniform1i(loc_has_tex, 1);
      } else {
        gl::Uniform1i(loc_has_tex, 0);
      }

      gl::BindVertexArray(prim.vao);
      if (prim.indexed) {
        glDrawElements(GL_TRIANGLES, prim.index_count, GL_UNSIGNED_INT, nullptr);
      } else {
        glDrawArrays(GL_TRIANGLES, 0, prim.vertex_count);
      }
    }
  }

  gl::BindVertexArray(0);
}

}  // namespace sheriff::render3d