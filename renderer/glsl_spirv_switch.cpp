// GLSL renderer (gaya OpenGL: layout (binding = N)) menjadi SPIR-V untuk Vulkan, dengan glslang.
#include "dkvk.h"

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <SPIRV/GlslangToSpv.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace {

void Replace(std::string& s, const char* from, const char* to) {
  const size_t n = std::strlen(from), m = std::strlen(to);
  for (size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += m) s.replace(at, n, to);
}

// himpunan 0: blok uniform (0 fragment, 1 vertex); himpunan 1: delapan tekstur
std::string Vulkanize(bool fragment, const char* glsl) {
  std::string s = glsl;
  Replace(s, "layout (std140, binding", "layout (std140, set = 0, binding");
  Replace(s, "layout (binding", "layout (set = 1, binding");
  if (!fragment) {
    Replace(s, "gl_VertexID", "gl_VertexIndex");
    // ukuran titik GX: keadaan tetap di GX, tulisan shader di Vulkan. main() fungsi terakhir di setiap shader.
    const size_t version = s.find('\n'), end = s.rfind('}');
    if (version != std::string::npos && end != std::string::npos) {
      s.insert(end, "    gl_PointSize = dkvkTitik;\n");
      s.insert(version + 1, "layout (push_constant) uniform DkvkTitik { float dkvkTitik; };\n");
    }
  }
  return s;
}

}  // namespace

bool dkvkCompileGlsl(bool fragment, const char* glsl, const uint32_t** words, size_t* size) {
  static std::mutex lock;
  const std::lock_guard<std::mutex> guard(lock);
  static const bool ready = glslang::InitializeProcess();
  *words = nullptr, *size = 0;
  if (!ready) return false;
  const EShLanguage stage = fragment ? EShLangFragment : EShLangVertex;
  const std::string source = Vulkanize(fragment, glsl);
  const char* text = source.c_str();
  glslang::TShader shader(stage);
  shader.setStrings(&text, 1);
  shader.setEnvInput(glslang::EShSourceGlsl, stage, glslang::EShClientVulkan, 100);
  shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_1);
  shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_3);
  const EShMessages messages = EShMessages(EShMsgSpvRules | EShMsgVulkanRules);
  if (!shader.parse(GetDefaultResources(), 460, false, messages)) {
    std::fprintf(stderr, "[vulkan] GLSL gagal: %s\n", shader.getInfoLog());
    return false;
  }
  glslang::TProgram program;
  program.addShader(&shader);
  if (!program.link(messages)) {
    std::fprintf(stderr, "[vulkan] GLSL gagal ditautkan: %s\n", program.getInfoLog());
    return false;
  }
  std::vector<uint32_t> spirv;
  glslang::SpvOptions options;
  options.disableOptimizer = true;
  glslang::GlslangToSpv(*program.getIntermediate(stage), spirv, &options);
  if (spirv.empty()) return false;
  *size = spirv.size() * 4;
  auto* copy = static_cast<uint32_t*>(std::malloc(*size));
  if (!copy) return *size = 0, false;
  std::memcpy(copy, spirv.data(), *size);
  *words = copy;
  return true;
}
