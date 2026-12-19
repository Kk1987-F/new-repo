// GL 函数装载 + RHI 枚举到 GL 常量的唯一转换点（I1：GL 符号不越出 rhi/gl）。
#include "gl_private.h"

namespace stratum::rhi::gl {
namespace {

GLApi g_api;

}  // namespace

GLApi& Api() { return g_api; }

bool LoadGLApi(GLProcLoader loader, std::string* missing) {
  if (loader == nullptr) return false;
  const auto load = [&](const char* name, void** out) {
    *out = loader(name);
    if (*out == nullptr) {
      if (missing != nullptr) {
        missing->append(name);
        missing->append(" ");
      }
    }
  };

#define STRATUM_GL_LOAD(name) load("gl" #name, reinterpret_cast<void**>(&g_api.name))
  STRATUM_GL_LOAD(Viewport);
  STRATUM_GL_LOAD(ClearColor);
  STRATUM_GL_LOAD(ClearDepth);
  STRATUM_GL_LOAD(Clear);
  STRATUM_GL_LOAD(Enable);
  STRATUM_GL_LOAD(Disable);
  STRATUM_GL_LOAD(DepthFunc);
  STRATUM_GL_LOAD(DepthMask);
  STRATUM_GL_LOAD(DepthRange);
  STRATUM_GL_LOAD(CullFace);
  STRATUM_GL_LOAD(FrontFace);
  STRATUM_GL_LOAD(BlendFunc);
  STRATUM_GL_LOAD(GetError);
  STRATUM_GL_LOAD(GetString);
  STRATUM_GL_LOAD(GetIntegerv);
  STRATUM_GL_LOAD(PixelStorei);
  STRATUM_GL_LOAD(Finish);
  STRATUM_GL_LOAD(ReadBuffer);
  STRATUM_GL_LOAD(ReadPixels);
  STRATUM_GL_LOAD(GenBuffers);
  STRATUM_GL_LOAD(BindBuffer);
  STRATUM_GL_LOAD(BufferData);
  STRATUM_GL_LOAD(BufferSubData);
  STRATUM_GL_LOAD(DeleteBuffers);
  STRATUM_GL_LOAD(GenVertexArrays);
  STRATUM_GL_LOAD(BindVertexArray);
  STRATUM_GL_LOAD(DeleteVertexArrays);
  STRATUM_GL_LOAD(EnableVertexAttribArray);
  STRATUM_GL_LOAD(DisableVertexAttribArray);
  STRATUM_GL_LOAD(VertexAttribPointer);
  STRATUM_GL_LOAD(CreateShader);
  STRATUM_GL_LOAD(ShaderSource);
  STRATUM_GL_LOAD(CompileShader);
  STRATUM_GL_LOAD(GetShaderiv);
  STRATUM_GL_LOAD(GetShaderInfoLog);
  STRATUM_GL_LOAD(DeleteShader);
  STRATUM_GL_LOAD(CreateProgram);
  STRATUM_GL_LOAD(AttachShader);
  STRATUM_GL_LOAD(LinkProgram);
  STRATUM_GL_LOAD(GetProgramiv);
  STRATUM_GL_LOAD(GetProgramInfoLog);
  STRATUM_GL_LOAD(UseProgram);
  STRATUM_GL_LOAD(DeleteProgram);
  STRATUM_GL_LOAD(GetUniformLocation);
  STRATUM_GL_LOAD(Uniform1i);
  STRATUM_GL_LOAD(GenTextures);
  STRATUM_GL_LOAD(BindTexture);
  STRATUM_GL_LOAD(TexImage2D);
  STRATUM_GL_LOAD(TexParameteri);
  STRATUM_GL_LOAD(GenerateMipmap);
  STRATUM_GL_LOAD(DeleteTextures);
  STRATUM_GL_LOAD(ActiveTexture);
  STRATUM_GL_LOAD(GenSamplers);
  STRATUM_GL_LOAD(BindSampler);
  STRATUM_GL_LOAD(SamplerParameteri);
  STRATUM_GL_LOAD(DeleteSamplers);
  STRATUM_GL_LOAD(BindBufferBase);
  STRATUM_GL_LOAD(DrawElements);
  STRATUM_GL_LOAD(DrawElementsBaseVertex);
  STRATUM_GL_LOAD(GenFramebuffers);
  STRATUM_GL_LOAD(BindFramebuffer);
  STRATUM_GL_LOAD(FramebufferTexture2D);
  STRATUM_GL_LOAD(CheckFramebufferStatus);
  STRATUM_GL_LOAD(DeleteFramebuffers);
  STRATUM_GL_LOAD(GenRenderbuffers);
  STRATUM_GL_LOAD(BindRenderbuffer);
  STRATUM_GL_LOAD(RenderbufferStorage);
  STRATUM_GL_LOAD(FramebufferRenderbuffer);
  STRATUM_GL_LOAD(DeleteRenderbuffers);
  STRATUM_GL_LOAD(GenQueries);
  STRATUM_GL_LOAD(DeleteQueries);
  STRATUM_GL_LOAD(BeginQuery);
  STRATUM_GL_LOAD(EndQuery);
  STRATUM_GL_LOAD(GetQueryObjectui64v);
  STRATUM_GL_LOAD(QueryCounter);
#undef STRATUM_GL_LOAD
  return missing == nullptr || missing->empty();
}

GLenum ToGLCompare(CompareOp op) {
  switch (op) {
    case CompareOp::Never: return kNever;
    case CompareOp::Less: return kLess;
    case CompareOp::LEqual: return kLEqual;
    case CompareOp::Greater: return kGreater;
    case CompareOp::GEqual: return kGEqual;
    case CompareOp::Always: return kAlways;
  }
  return kLess;
}

GLenum ToGLTopology(Topology topology) {
  switch (topology) {
    case Topology::TriangleList: return kTriangles;
    case Topology::LineList: return kLines;
  }
  return kTriangles;
}

GLenum ToGLBufferTarget(BufferUsage usage) {
  if (usage == BufferUsage::Index) return kElementArrayBuffer;
  if (usage == BufferUsage::Uniform) return kUniformBuffer;
  return kArrayBuffer;
}

GLenum ToGLBufferUsageHint(BufferUsage usage, MemoryUsage memory) {
  if (usage == BufferUsage::Uniform) return kDynamicDraw;
  return memory == MemoryUsage::CpuVisible ? kDynamicDraw : kStaticDraw;
}

GLint ToGLInternalFormat(TextureFormat format) {
  switch (format) {
    case TextureFormat::RGBA8_UNorm: return static_cast<GLint>(kRgba8);
    case TextureFormat::RGBA8_sRGB: return static_cast<GLint>(kSrgb8Alpha8);
    case TextureFormat::R8_UNorm: return static_cast<GLint>(kR8);
    case TextureFormat::D24S8: return static_cast<GLint>(kDepthComponent24);
  }
  return static_cast<GLint>(kRgba8);
}

GLenum ToGLFormat(TextureFormat format) {
  switch (format) {
    case TextureFormat::RGBA8_UNorm:
    case TextureFormat::RGBA8_sRGB: return kRgba;
    case TextureFormat::R8_UNorm: return 0x1903;  // GL_RED
    case TextureFormat::D24S8: return kDepthComponent;
  }
  return kRgba;
}

GLenum ToGLType(TextureFormat format) {
  switch (format) {
    case TextureFormat::D24S8: return kUnsignedInt;
    default: return kUnsignedByte;
  }
}

}  // namespace stratum::rhi::gl
