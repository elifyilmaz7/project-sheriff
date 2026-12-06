#include "render3d/GlFunctions.hpp"

namespace sheriff::gl {

PFN_glGenFramebuffers GenFramebuffers = nullptr;
PFN_glBindFramebuffer BindFramebuffer = nullptr;
PFN_glDeleteFramebuffers DeleteFramebuffers = nullptr;
PFN_glFramebufferTexture2D FramebufferTexture2D = nullptr;
PFN_glGenRenderbuffers GenRenderbuffers = nullptr;
PFN_glBindRenderbuffer BindRenderbuffer = nullptr;
PFN_glDeleteRenderbuffers DeleteRenderbuffers = nullptr;
PFN_glRenderbufferStorage RenderbufferStorage = nullptr;
PFN_glFramebufferRenderbuffer FramebufferRenderbuffer = nullptr;
PFN_glCheckFramebufferStatus CheckFramebufferStatus = nullptr;

PFN_glGenVertexArrays GenVertexArrays = nullptr;
PFN_glBindVertexArray BindVertexArray = nullptr;
PFN_glDeleteVertexArrays DeleteVertexArrays = nullptr;
PFN_glGenBuffers GenBuffers = nullptr;
PFN_glBindBuffer BindBuffer = nullptr;
PFN_glDeleteBuffers DeleteBuffers = nullptr;
PFN_glBufferData BufferData = nullptr;
PFN_glBufferSubData BufferSubData = nullptr;
PFN_glEnableVertexAttribArray EnableVertexAttribArray = nullptr;
PFN_glVertexAttribPointer VertexAttribPointer = nullptr;

PFN_glCreateShader CreateShader = nullptr;
PFN_glShaderSource ShaderSource = nullptr;
PFN_glCompileShader CompileShader = nullptr;
PFN_glGetShaderiv GetShaderiv = nullptr;
PFN_glGetShaderInfoLog GetShaderInfoLog = nullptr;
PFN_glDeleteShader DeleteShader = nullptr;

PFN_glCreateProgram CreateProgram = nullptr;
PFN_glAttachShader AttachShader = nullptr;
PFN_glLinkProgram LinkProgram = nullptr;
PFN_glGetProgramiv GetProgramiv = nullptr;
PFN_glGetProgramInfoLog GetProgramInfoLog = nullptr;
PFN_glUseProgram UseProgram = nullptr;
PFN_glDeleteProgram DeleteProgram = nullptr;

PFN_glGetUniformLocation GetUniformLocation = nullptr;
PFN_glUniformMatrix4fv UniformMatrix4fv = nullptr;
PFN_glUniform3fv Uniform3fv = nullptr;
PFN_glUniform4fv Uniform4fv = nullptr;
PFN_glUniform1f Uniform1f = nullptr;
PFN_glUniform1i Uniform1i = nullptr;
PFN_glActiveTexture ActiveTexture = nullptr;
PFN_glGenerateMipmap GenerateMipmap = nullptr;

namespace {
template <typename Fn>
bool LoadProc(Fn& out_fn, const char* name) {
  out_fn = reinterpret_cast<Fn>(glfwGetProcAddress(name));
  return out_fn != nullptr;
}
}  // namespace

bool LoadOpenGLFunctions() {
  bool ok = true;
  ok &= LoadProc(GenFramebuffers, "glGenFramebuffers");
  ok &= LoadProc(BindFramebuffer, "glBindFramebuffer");
  ok &= LoadProc(DeleteFramebuffers, "glDeleteFramebuffers");
  ok &= LoadProc(FramebufferTexture2D, "glFramebufferTexture2D");
  ok &= LoadProc(GenRenderbuffers, "glGenRenderbuffers");
  ok &= LoadProc(BindRenderbuffer, "glBindRenderbuffer");
  ok &= LoadProc(DeleteRenderbuffers, "glDeleteRenderbuffers");
  ok &= LoadProc(RenderbufferStorage, "glRenderbufferStorage");
  ok &= LoadProc(FramebufferRenderbuffer, "glFramebufferRenderbuffer");
  ok &= LoadProc(CheckFramebufferStatus, "glCheckFramebufferStatus");

  ok &= LoadProc(GenVertexArrays, "glGenVertexArrays");
  ok &= LoadProc(BindVertexArray, "glBindVertexArray");
  ok &= LoadProc(DeleteVertexArrays, "glDeleteVertexArrays");
  ok &= LoadProc(GenBuffers, "glGenBuffers");
  ok &= LoadProc(BindBuffer, "glBindBuffer");
  ok &= LoadProc(DeleteBuffers, "glDeleteBuffers");
  ok &= LoadProc(BufferData, "glBufferData");
  ok &= LoadProc(BufferSubData, "glBufferSubData");
  ok &= LoadProc(EnableVertexAttribArray, "glEnableVertexAttribArray");
  ok &= LoadProc(VertexAttribPointer, "glVertexAttribPointer");

  ok &= LoadProc(CreateShader, "glCreateShader");
  ok &= LoadProc(ShaderSource, "glShaderSource");
  ok &= LoadProc(CompileShader, "glCompileShader");
  ok &= LoadProc(GetShaderiv, "glGetShaderiv");
  ok &= LoadProc(GetShaderInfoLog, "glGetShaderInfoLog");
  ok &= LoadProc(DeleteShader, "glDeleteShader");

  ok &= LoadProc(CreateProgram, "glCreateProgram");
  ok &= LoadProc(AttachShader, "glAttachShader");
  ok &= LoadProc(LinkProgram, "glLinkProgram");
  ok &= LoadProc(GetProgramiv, "glGetProgramiv");
  ok &= LoadProc(GetProgramInfoLog, "glGetProgramInfoLog");
  ok &= LoadProc(UseProgram, "glUseProgram");
  ok &= LoadProc(DeleteProgram, "glDeleteProgram");

  ok &= LoadProc(GetUniformLocation, "glGetUniformLocation");
  ok &= LoadProc(UniformMatrix4fv, "glUniformMatrix4fv");
  ok &= LoadProc(Uniform3fv, "glUniform3fv");
  ok &= LoadProc(Uniform4fv, "glUniform4fv");
  ok &= LoadProc(Uniform1f, "glUniform1f");
  ok &= LoadProc(Uniform1i, "glUniform1i");
  ok &= LoadProc(ActiveTexture, "glActiveTexture");
  ok &= LoadProc(GenerateMipmap, "glGenerateMipmap");
  return ok;
}

}  // namespace sheriff::gl