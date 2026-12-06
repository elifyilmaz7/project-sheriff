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

void AppendWheelCylinderX(
    std::vector<Vertex3D>& verts,
    std::vector<unsigned int>& inds,
    float radius,
    float half_width,
    int segments = 20) {
  constexpr float kTwoPi = 6.28318530718f;
  for (int i = 0; i < segments; ++i) {
    const float a0 = (static_cast<float>(i) / segments) * kTwoPi;
    const float a1 = (static_cast<float>(i + 1) / segments) * kTwoPi;
    const glm::vec3 n0(0.0f, std::cos(a0), std::sin(a0));
    const glm::vec3 n1(0.0f, std::cos(a1), std::sin(a1));

    const unsigned int base = static_cast<unsigned int>(verts.size());
    verts.push_back({{-half_width, n0.y * radius, n0.z * radius}, n0, {0.0f, 0.0f}});
    verts.push_back({{half_width, n0.y * radius, n0.z * radius}, n0, {1.0f, 0.0f}});
    verts.push_back({{half_width, n1.y * radius, n1.z * radius}, n1, {1.0f, 1.0f}});
    verts.push_back({{-half_width, n1.y * radius, n1.z * radius}, n1, {0.0f, 1.0f}});
    inds.push_back(base + 0);
    inds.push_back(base + 1);
    inds.push_back(base + 2);
    inds.push_back(base + 0);
    inds.push_back(base + 2);
    inds.push_back(base + 3);
  }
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
  turret_anchor_local_ = glm::vec3(0.0f, 0.115f, -0.025f);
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
    const bool is_camera_node =
        (lower_name.find("cam") != std::string::npos || lower_name.find("turret") != std::string::npos);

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

      if (!norm_base) {
        const std::size_t tri_count = indices.empty() ? (vertices.size() / 3) : (indices.size() / 3);
        for (std::size_t t = 0; t < tri_count; ++t) {
          const unsigned int i0 = indices.empty() ? static_cast<unsigned int>(t * 3 + 0) : indices[t * 3 + 0];
          const unsigned int i1 = indices.empty() ? static_cast<unsigned int>(t * 3 + 1) : indices[t * 3 + 1];
          const unsigned int i2 = indices.empty() ? static_cast<unsigned int>(t * 3 + 2) : indices[t * 3 + 2];
          if (i0 < vertices.size() && i1 < vertices.size() && i2 < vertices.size()) {
            const glm::vec3 e1 = vertices[i1].pos - vertices[i0].pos;
            const glm::vec3 e2 = vertices[i2].pos - vertices[i0].pos;
            const glm::vec3 fn = glm::normalize(glm::cross(e1, e2));
            if (std::isfinite(fn.x)) {
              vertices[i0].normal = vertices[i1].normal = vertices[i2].normal = fn;
            }
          }
        }
      }

      glm::vec4 base_color(0.24f, 0.28f, 0.36f, 1.0f);
      GLuint tex_id = 0;
      if (prim.material >= 0 && static_cast<std::size_t>(prim.material) < model.materials.size()) {
        const tinygltf::Material& mat = model.materials[prim.material];
        const auto& f = mat.pbrMetallicRoughness.baseColorFactor;
        if (f.size() == 4) {
          base_color = glm::vec4(
              static_cast<float>(f[0]),
              static_cast<float>(f[1]),
              static_cast<float>(f[2]),
              static_cast<float>(f[3]));
        }
        const int tex_idx = mat.pbrMetallicRoughness.baseColorTexture.index;
        if (tex_idx >= 0 && static_cast<std::size_t>(tex_idx) < gl_textures.size()) {
          tex_id = gl_textures[tex_idx];
        }
      }

      if (is_camera_node && tex_id == 0) {
        base_color = glm::vec4(0.22f, 0.74f, 0.97f, 1.0f);
      }

      GpuPrimitive gpu_prim = UploadPrimitive(vertices, indices, base_color, tex_id);
      if (lower_name.find("light_red") != std::string::npos) {
        gpu_prim.is_red_light = true;
        gpu_prim.base_color = glm::vec4(0.94f, 0.27f, 0.27f, 1.0f);
      } else if (lower_name.find("light_blue") != std::string::npos) {
        gpu_prim.is_blue_light = true;
        gpu_prim.base_color = glm::vec4(0.23f, 0.51f, 0.96f, 1.0f);
      }
      dst.primitives.push_back(gpu_prim);
    }
  }

  for (std::size_t i = 0; i < nodes_.size(); ++i) {
    if (nodes_[i].parent < 0) {
      root_nodes_.push_back(static_cast<int>(i));
    }
  }

  BindRigNodes();
  NormalizeHierarchy(yaw_offset_rad, force_flip_180);
  loaded_from_glb_ = true;
  return true;
}

void GltfModel::BuildFallbackSheriff() {
  Destroy();
  nodes_.resize(7);

  {
    std::vector<Vertex3D> v;
    std::vector<unsigned int> idx;
    AppendBox(v, idx, {0.0f, 0.075f, 0.0f}, {0.082f, 0.032f, 0.127f});
    nodes_[0].name = "sheriff_chassis";
    for (const auto& vt : v) nodes_[0].local_positions.push_back(vt.pos);
    nodes_[0].primitives.push_back(UploadPrimitive(v, idx, {0.18f, 0.23f, 0.32f, 1.0f}));
  }

  const char* wheel_names[4] = {"wheel_fr_l", "wheel_ba_l", "wheel_fr_r", "wheel_ba_r"};
  const glm::vec3 wheel_pos[4] = {
      {-0.095f, 0.036f, -0.085f},
      {-0.095f, 0.036f, 0.085f},
      {0.095f, 0.036f, -0.085f},
      {0.095f, 0.036f, 0.085f},
  };
  for (int i = 0; i < 4; ++i) {
    std::vector<Vertex3D> v;
    std::vector<unsigned int> idx;
    AppendWheelCylinderX(v, idx, 0.036f, 0.014f);
    nodes_[1 + i].name = wheel_names[i];
    nodes_[1 + i].base_local = glm::translate(glm::mat4(1.0f), wheel_pos[i]);
    for (const auto& vt : v) nodes_[1 + i].local_positions.push_back(vt.pos);
    nodes_[1 + i].primitives.push_back(UploadPrimitive(v, idx, {0.09f, 0.11f, 0.16f, 1.0f}));
  }

  {
    std::vector<Vertex3D> v;
    std::vector<unsigned int> idx;
    AppendBox(v, idx, {0.0f, 0.0f, 0.0f}, {0.025f, 0.018f, 0.022f});
    nodes_[5].name = "camera";
    nodes_[5].base_local = glm::translate(glm::mat4(1.0f), {0.0f, 0.125f, -0.045f});
    for (const auto& vt : v) nodes_[5].local_positions.push_back(vt.pos);
    nodes_[5].primitives.push_back(UploadPrimitive(v, idx, {0.22f, 0.74f, 0.97f, 1.0f}));
  }

  {
    std::vector<Vertex3D> vr, vb;
    std::vector<unsigned int> ir, ib;
    AppendBox(vr, ir, {-0.025f, 0.115f, 0.065f}, {0.020f, 0.009f, 0.010f});
    AppendBox(vb, ib, {0.025f, 0.115f, 0.065f}, {0.020f, 0.009f, 0.010f});
    GpuPrimitive pr = UploadPrimitive(vr, ir, {0.94f, 0.27f, 0.27f, 1.0f});
    pr.is_red_light = true;
    GpuPrimitive pb = UploadPrimitive(vb, ib, {0.23f, 0.51f, 0.96f, 1.0f});
    pb.is_blue_light = true;
    nodes_[6].name = "lightbar";
    nodes_[6].primitives.push_back(pr);
    nodes_[6].primitives.push_back(pb);
  }

  root_nodes_ = {0, 1, 2, 3, 4, 5, 6};
  UpdateWorldMatrices(glm::mat4(1.0f));
  BindRigNodes();
  RefreshWheelAxles();
  loaded_from_glb_ = false;
}

void GltfModel::BuildFallbackOutlaw() {
  Destroy();
  nodes_.resize(1);
  std::vector<Vertex3D> v;
  std::vector<unsigned int> idx;
  AppendBox(v, idx, {0.0f, 0.055f, 0.0f}, {0.082f, 0.036f, 0.125f});
  nodes_[0].name = "outlaw_body";
  for (const auto& vt : v) nodes_[0].local_positions.push_back(vt.pos);
  nodes_[0].primitives.push_back(UploadPrimitive(v, idx, {0.97f, 0.45f, 0.09f, 1.0f}));
  root_nodes_ = {0};
  UpdateWorldMatrices(glm::mat4(1.0f));
  loaded_from_glb_ = false;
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
  UpdateWorldMatrices(xform);

  glm::vec3 v_min(0.0f), v_max(0.0f);
  ComputeVertexBounds(v_min, v_max);
  const glm::vec3 mid = 0.5f * (v_min + v_max);

  double wheel_vert_y_sum = 0.0;
  std::size_t wheel_vert_count = 0;
  for (const auto& node : nodes_) {
    const std::string lower = ToLowerAscii(node.name);
    if (lower.find("wheel") != std::string::npos || lower.find("teker") != std::string::npos) {
      for (const glm::vec3& lp : node.local_positions) {
        const glm::vec3 wp = glm::vec3(node.cached_world * glm::vec4(lp, 1.0f));
        wheel_vert_y_sum += static_cast<double>(wp.y);
        ++wheel_vert_count;
      }
    }
  }

  bool flip_needed = force_flip_180;
  if (!flip_needed && wheel_vert_count > 0) {
    const float avg_wheel_y = static_cast<float>(wheel_vert_y_sum / static_cast<double>(wheel_vert_count));
    flip_needed = (avg_wheel_y > mid.y);
  }

  if (flip_needed) {
    xform = glm::rotate(glm::mat4(1.0f), kPi, glm::vec3(0.0f, 0.0f, 1.0f)) * xform;
  }

  // Align vehicle nose onto -Z forward axis
  xform = glm::rotate(glm::mat4(1.0f), yaw_offset_rad, glm::vec3(0.0f, 1.0f, 0.0f)) * xform;
  UpdateWorldMatrices(xform);
  ComputeVertexBounds(v_min, v_max);

  // Center horizontally and rest bottom of tires on y = 0.000m
  const glm::vec3 center = 0.5f * (v_min + v_max);
  normalization_matrix_ = glm::translate(glm::mat4(1.0f), glm::vec3(-center.x, -v_min.y, -center.z)) * xform;
  UpdateWorldMatrices(normalization_matrix_);

  glm::vec3 n_min(0.0f), n_max(0.0f);
  ComputeVertexBounds(n_min, n_max);
  turret_anchor_local_ = glm::vec3(0.0f, n_max.y * 0.96f, -0.015f);

  RefreshWheelAxles();
}

void GltfModel::EnsureVisibleCameraTurret() {
  bool has_camera_mesh = false;
  for (const auto& node : nodes_) {
    const std::string lower = ToLowerAscii(node.name);
    if (!node.primitives.empty() &&
        (lower.find("cam") != std::string::npos || lower.find("turret") != std::string::npos)) {
      has_camera_mesh = true;
      break;
    }
  }

  if (has_camera_mesh) return;

  // Build a visible pan-tilt camera turret assembly on the roof socket
  std::vector<Vertex3D> body_v, lens_v;
  std::vector<unsigned int> body_i, lens_i;

  // Pedestal + camera housing
  AppendBox(body_v, body_i, {0.0f, 0.007f, 0.0f}, {0.014f, 0.007f, 0.014f});
  AppendBox(body_v, body_i, {0.0f, 0.022f, 0.002f}, {0.022f, 0.012f, 0.018f});
  // Forward-pointing lens barrel (-Z)
  AppendBox(lens_v, lens_i, {0.0f, 0.022f, -0.020f}, {0.010f, 0.009f, 0.008f});

  GpuPrimitive body_prim = UploadPrimitive(body_v, body_i, {0.22f, 0.74f, 0.97f, 1.0f});
  GpuPrimitive lens_prim = UploadPrimitive(lens_v, lens_i, {0.92f, 0.98f, 1.00f, 1.0f});
  lens_prim.emissive_color = glm::vec3(0.20f, 0.65f, 0.90f);

  ModelNode turret;
  turret.name = "procedural_camera_turret";
  turret.base_local = glm::inverse(normalization_matrix_) * glm::translate(glm::mat4(1.0f), turret_anchor_local_);
  turret.primitives.push_back(body_prim);
  turret.primitives.push_back(lens_prim);

  const int new_idx = static_cast<int>(nodes_.size());
  nodes_.push_back(std::move(turret));
  root_nodes_.push_back(new_idx);
  turret_node_ = new_idx;
  UpdateWorldMatrices(normalization_matrix_);
}

void GltfModel::BindRigNodes() {
  for (std::size_t i = 0; i < nodes_.size(); ++i) {
    const std::string lower = ToLowerAscii(nodes_[i].name);
    if (lower == "wheel_fr_l") {
      wheel_fl_.node_idx = static_cast<int>(i);
    } else if (lower == "wheel_ba_l") {
      wheel_bl_.node_idx = static_cast<int>(i);
    } else if (lower == "wheel_fr_r") {
      wheel_fr_.node_idx = static_cast<int>(i);
    } else if (lower == "wheel_ba_r") {
      wheel_br_.node_idx = static_cast<int>(i);
    } else if (turret_node_ < 0 && !nodes_[i].primitives.empty() &&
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
    bool notify_strobe_red,
    bool notify_strobe_blue,
    bool is_notify_phase) {
  auto spin_wheel = [&](WheelRig& rig, double cmd) {
    if (rig.node_idx < 0 || static_cast<std::size_t>(rig.node_idx) >= nodes_.size()) return;
    rig.angle_rad -= static_cast<float>(cmd) * dt * 8.0f;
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
        const float glow = is_notify_phase ? (notify_strobe_red ? 1.0f : 0.15f) : 0.12f;
        prim.emissive_color = glm::vec3(0.95f, 0.22f, 0.22f) * glow;
      } else if (prim.is_blue_light) {
        const float glow = is_notify_phase ? (notify_strobe_blue ? 1.0f : 0.15f) : 0.12f;
        prim.emissive_color = glm::vec3(0.22f, 0.50f, 0.98f) * glow;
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