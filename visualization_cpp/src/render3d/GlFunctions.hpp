#pragma once

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <GL/gl.h>
#include <GLFW/glfw3.h>
#include <cstddef>
#include <cstdint>

using GLchar = char;
using GLsizeiptr = std::ptrdiff_t;
using GLintptr = std::ptrdiff_t;

#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_STATIC_DRAW 0x88E4
#define GL_DYNAMIC_DRAW 0x88E8
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_INFO_LOG_LENGTH 0x8B84
#define GL_FRAMEBUFFER 0x8D40
#define GL_RENDERBUFFER 0x8D41
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#define GL_DEPTH24_STENCIL8 0x88F0
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_TEXTURE0 0x84C0
#endif

namespace sheriff::gl {

using PFN_glGenFramebuffers = void(APIENTRY*)(GLsizei, GLuint*);
using PFN_glBindFramebuffer = void(APIENTRY*)(GLenum, GLuint);
using PFN_glDeleteFramebuffers = void(APIENTRY*)(GLsizei, const GLuint*);
using PFN_glFramebufferTexture2D = void(APIENTRY*)(GLenum, GLenum, GLenum, GLuint, GLint);
using PFN_glGenRenderbuffers = void(APIENTRY*)(GLsizei, GLuint*);
using PFN_glBindRenderbuffer = void(APIENTRY*)(GLenum, GLuint);
using PFN_glDeleteRenderbuffers = void(APIENTRY*)(GLsizei, const GLuint*);
using PFN_glRenderbufferStorage = void(APIENTRY*)(GLenum, GLenum, GLsizei, GLsizei);
using PFN_glFramebufferRenderbuffer = void(APIENTRY*)(GLenum, GLenum, GLenum, GLuint);
using PFN_glCheckFramebufferStatus = GLenum(APIENTRY*)(GLenum);

using PFN_glGenVertexArrays = void(APIENTRY*)(GLsizei, GLuint*);
using PFN_glBindVertexArray = void(APIENTRY*)(GLuint);
using PFN_glDeleteVertexArrays = void(APIENTRY*)(GLsizei, const GLuint*);
using PFN_glGenBuffers = void(APIENTRY*)(GLsizei, GLuint*);
using PFN_glBindBuffer = void(APIENTRY*)(GLenum, GLuint);
using PFN_glDeleteBuffers = void(APIENTRY*)(GLsizei, const GLuint*);
using PFN_glBufferData = void(APIENTRY*)(GLenum, GLsizeiptr, const void*, GLenum);
using PFN_glBufferSubData = void(APIENTRY*)(GLenum, GLintptr, GLsizeiptr, const void*);
using PFN_glEnableVertexAttribArray = void(APIENTRY*)(GLuint);
using PFN_glVertexAttribPointer = void(APIENTRY*)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*);

using PFN_glCreateShader = GLuint(APIENTRY*)(GLenum);
using PFN_glShaderSource = void(APIENTRY*)(GLuint, GLsizei, const GLchar* const*, const GLint*);
using PFN_glCompileShader = void(APIENTRY*)(GLuint);
using PFN_glGetShaderiv = void(APIENTRY*)(GLuint, GLenum, GLint*);
using PFN_glGetShaderInfoLog = void(APIENTRY*)(GLuint, GLsizei, GLsizei*, GLchar*);
using PFN_glDeleteShader = void(APIENTRY*)(GLuint);

using PFN_glCreateProgram = GLuint(APIENTRY*)();
using PFN_glAttachShader = void(APIENTRY*)(GLuint, GLuint);
using PFN_glLinkProgram = void(APIENTRY*)(GLuint);
using PFN_glGetProgramiv = void(APIENTRY*)(GLuint, GLenum, GLint*);
using PFN_glGetProgramInfoLog = void(APIENTRY*)(GLuint, GLsizei, GLsizei*, GLchar*);
using PFN_glUseProgram = void(APIENTRY*)(GLuint);
using PFN_glDeleteProgram = void(APIENTRY*)(GLuint);

using PFN_glGetUniformLocation = GLint(APIENTRY*)(GLuint, const GLchar*);
using PFN_glUniformMatrix4fv = void(APIENTRY*)(GLint, GLsizei, GLboolean, const GLfloat*);
using PFN_glUniform3fv = void(APIENTRY*)(GLint, GLsizei, const GLfloat*);
using PFN_glUniform4fv = void(APIENTRY*)(GLint, GLsizei, const GLfloat*);
using PFN_glUniform1f = void(APIENTRY*)(GLint, GLfloat);
using PFN_glUniform1i = void(APIENTRY*)(GLint, GLint);
using PFN_glActiveTexture = void(APIENTRY*)(GLenum);
using PFN_glGenerateMipmap = void(APIENTRY*)(GLenum);

extern PFN_glGenFramebuffers GenFramebuffers;
extern PFN_glBindFramebuffer BindFramebuffer;
extern PFN_glDeleteFramebuffers DeleteFramebuffers;
extern PFN_glFramebufferTexture2D FramebufferTexture2D;
extern PFN_glGenRenderbuffers GenRenderbuffers;
extern PFN_glBindRenderbuffer BindRenderbuffer;
extern PFN_glDeleteRenderbuffers DeleteRenderbuffers;
extern PFN_glRenderbufferStorage RenderbufferStorage;
extern PFN_glFramebufferRenderbuffer FramebufferRenderbuffer;
extern PFN_glCheckFramebufferStatus CheckFramebufferStatus;

extern PFN_glGenVertexArrays GenVertexArrays;
extern PFN_glBindVertexArray BindVertexArray;
extern PFN_glDeleteVertexArrays DeleteVertexArrays;
extern PFN_glGenBuffers GenBuffers;
extern PFN_glBindBuffer BindBuffer;
extern PFN_glDeleteBuffers DeleteBuffers;
extern PFN_glBufferData BufferData;
extern PFN_glBufferSubData BufferSubData;
extern PFN_glEnableVertexAttribArray EnableVertexAttribArray;
extern PFN_glVertexAttribPointer VertexAttribPointer;

extern PFN_glCreateShader CreateShader;
extern PFN_glShaderSource ShaderSource;
extern PFN_glCompileShader CompileShader;
extern PFN_glGetShaderiv GetShaderiv;
extern PFN_glGetShaderInfoLog GetShaderInfoLog;
extern PFN_glDeleteShader DeleteShader;

extern PFN_glCreateProgram CreateProgram;
extern PFN_glAttachShader AttachShader;
extern PFN_glLinkProgram LinkProgram;
extern PFN_glGetProgramiv GetProgramiv;
extern PFN_glGetProgramInfoLog GetProgramInfoLog;
extern PFN_glUseProgram UseProgram;
extern PFN_glDeleteProgram DeleteProgram;

extern PFN_glGetUniformLocation GetUniformLocation;
extern PFN_glUniformMatrix4fv UniformMatrix4fv;
extern PFN_glUniform3fv Uniform3fv;
extern PFN_glUniform4fv Uniform4fv;
extern PFN_glUniform1f Uniform1f;
extern PFN_glUniform1i Uniform1i;
extern PFN_glActiveTexture ActiveTexture;
extern PFN_glGenerateMipmap GenerateMipmap;

bool LoadOpenGLFunctions();

}  // namespace sheriff::gl