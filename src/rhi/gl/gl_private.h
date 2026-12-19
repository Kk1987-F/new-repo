#pragma once
// 仅 src/rhi/gl 内部使用：GL 4.6 core 所需函数表与常量。
// 刻意不 include 任何 GL 头文件：GLuint/GLenum 等符号不会越过本目录（I1）。
#include <cstddef>
#include <cstdint>
#include <string>

#include "stratum/rhi/types.h"

namespace stratum::rhi::gl {

using GLenum = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLintptr = std::ptrdiff_t;
using GLsizeiptr = std::ptrdiff_t;
using GLfloat = float;
using GLboolean = unsigned char;
using GLbitfield = unsigned int;
using GLchar = char;

inline constexpr GLenum kFalse = 0;
inline constexpr GLenum kTrue = 1;

inline constexpr GLenum kTriangles = 0x0004;
inline constexpr GLenum kLines = 0x0001;
inline constexpr GLenum kColorBufferBit = 0x00004000;
inline constexpr GLenum kDepthBufferBit = 0x00000100;

inline constexpr GLenum kDepthTest = 0x0B71;
inline constexpr GLenum kCullFace = 0x0B44;
inline constexpr GLenum kBlend = 0x0BE2;

inline constexpr GLenum kNever = 0x0200;
inline constexpr GLenum kLess = 0x0201;
inline constexpr GLenum kLEqual = 0x0203;
inline constexpr GLenum kGreater = 0x0204;
inline constexpr GLenum kGEqual = 0x0206;
inline constexpr GLenum kAlways = 0x0207;

inline constexpr GLenum kBack = 0x0405;
inline constexpr GLenum kFront = 0x0404;
inline constexpr GLenum kCCW = 0x0901;
inline constexpr GLenum kCW = 0x0900;

inline constexpr GLenum kZero = 0;
inline constexpr GLenum kOne = 1;
inline constexpr GLenum kSrcAlpha = 0x0302;
inline constexpr GLenum kOneMinusSrcAlpha = 0x0303;

inline constexpr GLenum kArrayBuffer = 0x8892;
inline constexpr GLenum kElementArrayBuffer = 0x8893;
inline constexpr GLenum kStreamDraw = 0x88E0;
inline constexpr GLenum kStaticDraw = 0x88E4;
inline constexpr GLenum kDynamicDraw = 0x88E8;

inline constexpr GLenum kVertexShader = 0x8B31;
inline constexpr GLenum kFragmentShader = 0x8B30;
inline constexpr GLenum kCompileStatus = 0x8B81;
inline constexpr GLenum kLinkStatus = 0x8B82;
inline constexpr GLenum kInfoLogLength = 0x8B84;

inline constexpr GLenum kTexture2D = 0x0DE1;
inline constexpr GLenum kTexture0 = 0x84C0;
inline constexpr GLenum kRgba = 0x1908;
inline constexpr GLenum kRgba8 = 0x8058;
inline constexpr GLenum kR8 = 0x8229;
inline constexpr GLenum kSrgb8Alpha8 = 0x8C43;
inline constexpr GLenum kUnsignedByte = 0x1401;
inline constexpr GLenum kUnsignedInt = 0x1405;
inline constexpr GLenum kFloat = 0x1406;
inline constexpr GLenum kTextureMinFilter = 0x2801;
inline constexpr GLenum kTextureMagFilter = 0x2800;
inline constexpr GLenum kTextureWrapS = 0x2802;
inline constexpr GLenum kTextureWrapT = 0x2803;
inline constexpr GLenum kLinear = 0x2601;
inline constexpr GLenum kNearest = 0x2600;
inline constexpr GLenum kRepeat = 0x2901;
inline constexpr GLenum kClampToEdge = 0x812F;
inline constexpr GLenum kUnpackAlignment = 0x0CF5;
inline constexpr GLenum kPackAlignment = 0x0D05;

inline constexpr GLenum kUniformBuffer = 0x8A11;
inline constexpr GLenum kMaxTextureSize = 0x0D33;
inline constexpr GLenum kTimeElapsed = 0x88BF;
inline constexpr GLenum kTimestamp = 0x8E28;
inline constexpr GLenum kQueryResult = 0x8866;inline constexpr GLenum kMaxUniformBlockSize = 0x8A30;
inline constexpr GLenum kMaxUniformBufferBindings = 0x8A2F;
inline constexpr GLenum kVendor = 0x1F00;
inline constexpr GLenum kRenderer = 0x1F01;
inline constexpr GLenum kVersion = 0x1F02;
inline constexpr GLenum kDepthComponent = 0x1902;
inline constexpr GLenum kDepthComponent24 = 0x81A6;
inline constexpr GLenum kBackBuffer = 0x0405;

inline constexpr GLenum kFramebuffer = 0x8D40;
inline constexpr GLenum kColorAttachment0 = 0x8CE0;
inline constexpr GLenum kDepthAttachment = 0x8D00;
inline constexpr GLenum kRenderbuffer = 0x8D41;
inline constexpr GLenum kFramebufferComplete = 0x8CD5;

using GLProcLoader = void* (*)(const char*);

struct GLApi {
  void (*Viewport)(GLint, GLint, GLsizei, GLsizei) = nullptr;
  void (*ClearColor)(GLfloat, GLfloat, GLfloat, GLfloat) = nullptr;
  void (*ClearDepth)(double) = nullptr;
  void (*Clear)(GLbitfield) = nullptr;
  void (*Enable)(GLenum) = nullptr;
  void (*Disable)(GLenum) = nullptr;
  void (*DepthFunc)(GLenum) = nullptr;
  void (*DepthMask)(GLboolean) = nullptr;
  void (*DepthRange)(double, double) = nullptr;
  void (*CullFace)(GLenum) = nullptr;
  void (*FrontFace)(GLenum) = nullptr;
  void (*BlendFunc)(GLenum, GLenum) = nullptr;
  GLenum (*GetError)() = nullptr;
  const unsigned char* (*GetString)(GLenum) = nullptr;
  void (*GetIntegerv)(GLenum, GLint*) = nullptr;
  void (*PixelStorei)(GLenum, GLint) = nullptr;
  void (*Finish)() = nullptr;
  void (*ReadBuffer)(GLenum) = nullptr;
  void (*ReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*) = nullptr;

  void (*GenBuffers)(GLsizei, GLuint*) = nullptr;
  void (*BindBuffer)(GLenum, GLuint) = nullptr;
  void (*BufferData)(GLenum, GLsizeiptr, const void*, GLenum) = nullptr;
  void (*BufferSubData)(GLenum, GLintptr, GLsizeiptr, const void*) = nullptr;
  void (*DeleteBuffers)(GLsizei, const GLuint*) = nullptr;

  void (*GenVertexArrays)(GLsizei, GLuint*) = nullptr;
  void (*BindVertexArray)(GLuint) = nullptr;
  void (*DeleteVertexArrays)(GLsizei, const GLuint*) = nullptr;
  void (*EnableVertexAttribArray)(GLuint) = nullptr;
  void (*DisableVertexAttribArray)(GLuint) = nullptr;
  void (*VertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*) = nullptr;

  GLuint (*CreateShader)(GLenum) = nullptr;
  void (*ShaderSource)(GLuint, GLsizei, const GLchar* const*, const GLint*) = nullptr;
  void (*CompileShader)(GLuint) = nullptr;
  void (*GetShaderiv)(GLuint, GLenum, GLint*) = nullptr;
  void (*GetShaderInfoLog)(GLuint, GLsizei, GLsizei*, GLchar*) = nullptr;
  void (*DeleteShader)(GLuint) = nullptr;

  GLuint (*CreateProgram)() = nullptr;
  void (*AttachShader)(GLuint, GLuint) = nullptr;
  void (*LinkProgram)(GLuint) = nullptr;
  void (*GetProgramiv)(GLuint, GLenum, GLint*) = nullptr;
  void (*GetProgramInfoLog)(GLuint, GLsizei, GLsizei*, GLchar*) = nullptr;
  void (*UseProgram)(GLuint) = nullptr;
  void (*DeleteProgram)(GLuint) = nullptr;
  GLint (*GetUniformLocation)(GLuint, const GLchar*) = nullptr;
  void (*Uniform1i)(GLint, GLint) = nullptr;

  void (*GenTextures)(GLsizei, GLuint*) = nullptr;
  void (*BindTexture)(GLenum, GLuint) = nullptr;
  void (*TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*) = nullptr;
  void (*TexParameteri)(GLenum, GLenum, GLint) = nullptr;
  void (*GenerateMipmap)(GLenum) = nullptr;
  void (*DeleteTextures)(GLsizei, const GLuint*) = nullptr;
  void (*ActiveTexture)(GLenum) = nullptr;

  void (*GenSamplers)(GLsizei, GLuint*) = nullptr;
  void (*BindSampler)(GLuint, GLuint) = nullptr;
  void (*SamplerParameteri)(GLuint, GLenum, GLint) = nullptr;
  void (*DeleteSamplers)(GLsizei, const GLuint*) = nullptr;

  void (*BindBufferBase)(GLenum, GLuint, GLuint) = nullptr;
  void (*DrawElements)(GLenum, GLsizei, GLenum, const void*) = nullptr;
  void (*DrawElementsBaseVertex)(GLenum, GLsizei, GLenum, const void*, GLint) = nullptr;

  void (*GenFramebuffers)(GLsizei, GLuint*) = nullptr;
  void (*BindFramebuffer)(GLenum, GLuint) = nullptr;
  void (*FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint) = nullptr;
  GLenum (*CheckFramebufferStatus)(GLenum) = nullptr;
  void (*DeleteFramebuffers)(GLsizei, const GLuint*) = nullptr;
  void (*GenRenderbuffers)(GLsizei, GLuint*) = nullptr;
  void (*BindRenderbuffer)(GLenum, GLuint) = nullptr;
  void (*RenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei) = nullptr;
  void (*FramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint) = nullptr;
  void (*DeleteRenderbuffers)(GLsizei, const GLuint*) = nullptr;

  // P2 GPU timer（GL_TIME_ELAPSED 整帧 + GL_TIMESTAMP 分段）。
  void (*GenQueries)(GLsizei, GLuint*) = nullptr;
  void (*DeleteQueries)(GLsizei, const GLuint*) = nullptr;
  void (*BeginQuery)(GLenum, GLuint) = nullptr;
  void (*EndQuery)(GLenum) = nullptr;
  void (*GetQueryObjectui64v)(GLuint, GLenum, unsigned long long*) = nullptr;
  void (*QueryCounter)(GLuint, GLenum) = nullptr;
};

GLApi& Api();

// 由 GLBackend 传入 glfwGetProcAddress 的包装；失败时把缺失函数名写入 missing。
bool LoadGLApi(GLProcLoader loader, std::string* missing);

// 枚举转换：RHI 枚举 → GL 常量，只在本目录可见。
GLenum ToGLCompare(CompareOp op);
GLenum ToGLTopology(Topology topology);
GLenum ToGLBufferTarget(BufferUsage usage);
GLenum ToGLBufferUsageHint(BufferUsage usage, MemoryUsage memory);
GLint ToGLInternalFormat(TextureFormat format);
GLenum ToGLFormat(TextureFormat format);
GLenum ToGLType(TextureFormat format);

}  // namespace stratum::rhi::gl
