// Pelaksana dkvk.h di atas Vulkan (MesaBO2/NVK). Tidak memakai libnx, jadi bisa diuji di PC (sim/render_uji.cpp).
//
// - Semua gambar tetap di layout GENERAL; penghalang memori hanya dipasang saat renderer memintanya.
// - Keadaan gambar disimpan di CPU dan dipasang saat menggambar, jadi tetap berlaku lintas command buffer.
// - Pipeline dibuat saat pertama kali dipakai dan disimpan di cache/pipelines_vk.bin.
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include "dkvk.h"

#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define VK_INSTANCE_FUNCS(X)                                                                                         \
  X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceQueueFamilyProperties)          \
  X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceFeatures2) X(vkGetPhysicalDeviceFormatProperties)       \
  X(vkEnumerateDeviceExtensionProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr)                                    \
  X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) X(vkGetPhysicalDeviceSurfaceFormatsKHR)                                \
  X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkDestroySurfaceKHR) X(vkDestroyInstance)
#define VK_DEVICE_FUNCS(X)                                                                                           \
  X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkDeviceWaitIdle) X(vkQueueSubmit) X(vkCreateFence) X(vkDestroyFence)      \
  X(vkWaitForFences) X(vkResetFences) X(vkCreateSemaphore) X(vkDestroySemaphore) X(vkCreateCommandPool)               \
  X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer)                   \
  X(vkAllocateMemory) X(vkFreeMemory) X(vkMapMemory) X(vkCreateBuffer) X(vkDestroyBuffer)                             \
  X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkCreateImage) X(vkDestroyImage)                           \
  X(vkGetImageMemoryRequirements) X(vkBindImageMemory) X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateSampler)  \
  X(vkDestroySampler) X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreateDescriptorSetLayout)                 \
  X(vkDestroyDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) X(vkCreateDescriptorPool)      \
  X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkCreateGraphicsPipelines)       \
  X(vkDestroyPipeline) X(vkCreatePipelineCache) X(vkDestroyPipelineCache) X(vkGetPipelineCacheData)                   \
  X(vkCmdPipelineBarrier) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdBindVertexBuffers)                   \
  X(vkCmdBindIndexBuffer) X(vkCmdDraw) X(vkCmdDrawIndexed) X(vkCmdSetViewport) X(vkCmdSetScissor)                     \
  X(vkCmdSetLineWidth) X(vkCmdPushConstants) X(vkCmdClearAttachments) X(vkCmdCopyBuffer) X(vkCmdCopyBufferToImage)    \
  X(vkCmdCopyImageToBuffer) X(vkCmdCopyImage) X(vkCmdBlitImage) X(vkCreateSwapchainKHR) X(vkDestroySwapchainKHR)      \
  X(vkGetSwapchainImagesKHR) X(vkAcquireNextImageKHR) X(vkQueuePresentKHR) X(vkCmdPushDescriptorSetKHR)
// inti di Vulkan 1.3, atau dari ekstensinya
#define VK_SUFFIX_FUNCS(X)                                                                                           \
  X(vkCmdBeginRendering, "KHR") X(vkCmdEndRendering, "KHR") X(vkCmdSetCullMode, "EXT") X(vkCmdSetFrontFace, "EXT")    \
  X(vkCmdSetPrimitiveTopology, "EXT") X(vkCmdSetDepthTestEnable, "EXT") X(vkCmdSetDepthWriteEnable, "EXT")            \
  X(vkCmdSetDepthCompareOp, "EXT")

// Untuk simulasi dan uji (sim/pcrun.cpp menulisnya lewat tabel simbol):
// dkvkLukis 0 = tidak ada yang digambar atau disalin antargambar (isi tekstur tetap dikirim); dkvkPotret = berkas PPM untuk frame berikutnya.
extern "C" {
__attribute__((used)) volatile int dkvkLukis = 1;
__attribute__((used)) volatile char dkvkPotret[256] = {};
__attribute__((used)) volatile uint32_t dkvkTampil = 0;  // frame yang sudah ditampilkan
}

namespace {

#define DECL(n) PFN_##n n##_;
#define DECL2(n, s) PFN_##n n##_;
VK_INSTANCE_FUNCS(DECL) VK_DEVICE_FUNCS(DECL) VK_SUFFIX_FUNCS(DECL2)
PFN_vkCmdSetColorBlendEnableEXT vkCmdSetColorBlendEnable_;
PFN_vkCmdSetColorBlendEquationEXT vkCmdSetColorBlendEquation_;
PFN_vkCmdSetColorWriteMaskEXT vkCmdSetColorWriteMask_;
#undef DECL
#undef DECL2

constexpr uint32_t kUniformRange = 4096;       // blok terbesar: XF 3184 byte
constexpr VkDeviceSize kChunk = 8u << 20;      // potongan memori gambar
constexpr uint32_t kQuadIndices = 16384;       // segi empat per gambar sebelum dipecah

}  // namespace

struct DkVkMemBlock {
  uint32_t id = 0, size = 0;
  bool image = false;
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  uint8_t* map = nullptr;
  std::vector<DkVkImage*> images;
};

struct DkVkImage {
  VkImage image = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
  uint32_t width = 0, height = 0, layers = 1, mips = 1;
  bool ready = false;  // sudah di layout GENERAL
  bool screen = false;
  uint32_t chunk = ~0u;
  VkDeviceSize at = 0, size = 0;
  std::unordered_map<uint64_t, VkImageView> views;
};

struct DkVkShader {
  VkShaderModule module = VK_NULL_HANDLE;
  bool fragment = false;
  uint64_t hash = 0;
};
struct DkVkDevice {};
struct DkVkQueue {};

struct DkVkSwapchain {
  void* window = nullptr;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  VkSwapchainKHR chain = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
  std::vector<DkImage*> images;
  std::vector<VkSemaphore> done, acquired;
  uint32_t width = 0, height = 0, next = 0, current = 0;
  bool stale = true;
};

struct DkVkCmdBuf {
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  bool inPass = false, barrier = false;
  uint32_t* words = nullptr;  // sedang merekam (dkCmdBufBeginCaptureCmds)
  uint32_t wordCount = 0, wordMax = 0;

  struct Target { DkVkImage* image = nullptr; VkImageView view = VK_NULL_HANDLE; uint32_t width = 0, height = 0; };
  Target color, depth;
  DkViewport viewport{0, 0, 1, 1, 0, 1};
  DkScissor scissor{0, 0, 1, 1};
  DkVkShader *vertex = nullptr, *fragment = nullptr;
  DkGpuAddr uniform[2] = {};
  VkDescriptorImageInfo textures[8] = {};
  DkVkImage* textureImages[8] = {};
  DkGpuAddr vtx = 0, idx = 0;
  bool attribs = false;
  DkRasterizerState raster{DkFace_None, DkFrontFace_CW};
  DkColorState colorState{0, DkLogicOp_Copy};
  DkColorWriteState writeState{~0u};
  DkBlendState blend{};
  DkDepthStencilState depthState{false, false, false, DkCompareOp_Less};
  float line = 1, point = 1;

  // yang terakhir dipasang di `cmd`
  enum : uint32_t {
    kPipeline = 1, kViewport = 2, kScissor = 4, kUniform = 8, kTextures = 16, kVertex = 32, kRaster = 64, kBlend = 128,
    kDepth = 256, kIndex = 512, kLine = 1024, kPoint = 2048, kAll = 4095,
  };
  uint32_t dirty = kAll;
  VkPipeline bound = VK_NULL_HANDLE;
  VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;
  DkGpuAddr boundIdx = ~0ull;
};

namespace {

struct Chunk {
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize size = 0;
  uint32_t type = 0;
  std::vector<std::pair<VkDeviceSize, VkDeviceSize>> free;  // letak, ukuran; terurut
};

struct Fence { VkFence fence; uint64_t serial; };

struct {
  DkDebugFunc debug = nullptr;
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  uint32_t family = 0;
  VkPhysicalDeviceMemoryProperties memory{};
  VkPhysicalDeviceLimits limits{};
  bool wideLines = false, largePoints = false, logicOp = false, anisotropy = false, dynamicBlend = false;
  VkFormat depthFormat = VK_FORMAT_D24_UNORM_S8_UINT;
  VkDescriptorSetLayout uniformLayout = VK_NULL_HANDLE, textureLayout = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE, clearLayout = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  std::unordered_map<uint64_t, VkDescriptorSet> uniformSets;
  std::vector<DkVkMemBlock*> blocks;  // menurut nomor
  std::vector<Chunk> chunks;
  std::unordered_map<uint64_t, VkPipeline> pipelines;
  VkPipelineCache cache = VK_NULL_HANDLE;
  DkVkShader clearVertex, clearFragment;
  DkMemBlock quads = nullptr, whiteBlock = nullptr, whiteData = nullptr;
  DkImage white;
  VkSampler whiteSampler = VK_NULL_HANDLE;
  std::unordered_map<std::string, VkSampler> samplers;
  // pengiriman
  VkCommandPool commandPool = VK_NULL_HANDLE;
  std::vector<VkCommandBuffer> freeCommands;
  std::deque<std::pair<VkCommandBuffer, uint64_t>> running;  // dipakai GPU sampai nomor itu selesai
  std::vector<VkCommandBuffer> queued;
  std::vector<VkSemaphore> waits;
  std::vector<VkFence> freeFences;
  std::deque<Fence> fences;
  uint64_t serial = 0, finished = 0;  // nomor pagar terakhir dikirim, terakhir selesai
  bool lost = false;
  // penjaga: pipeline yang belum pernah berhasil dibuat ditandai di SD selama kompilasi
  std::unordered_set<uint64_t> known, bad;
  std::vector<uint64_t> fresh;
  std::chrono::steady_clock::time_point saved{};
  bool saving = false;
  std::mutex saveLock;
  std::thread saver;
  uint32_t made = 0;
  std::vector<DkVkCmdBuf*> commandBuffers;
  std::unordered_map<uint64_t, DkVkImage*> viewOwner;  // pandangan -> gambarnya
  // renderer hanya punya satu susunan titik (vertex_stream.hpp)
  DkVtxAttribState attribs[16];
  uint32_t attribCount = 0, stride = 0;
  const DkImageDescriptor* imageDescriptors = nullptr;
  const DkSamplerDescriptor* samplerDescriptors = nullptr;
} g;

void Say(DkResult result, const char* format, ...) __attribute__((format(printf, 2, 3)));
void Say(DkResult result, const char* format, ...) {
  char text[400];
  va_list args;
  va_start(args, format);
  std::vsnprintf(text, sizeof text, format, args);
  va_end(args);
  if (g.debug) g.debug(nullptr, "vulkan", result, text);
}
bool Check(VkResult r, const char* what) {
  if (r == VK_SUCCESS) return true;
  Say(DkResult_Fail, "%s gagal: %d", what, static_cast<int>(r));
  if (r == VK_ERROR_DEVICE_LOST) g.lost = true;
  return false;
}

uint32_t MemoryType(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags better) {
  uint32_t found = ~0u;
  for (uint32_t i = 0; i < g.memory.memoryTypeCount; i++) {
    const VkMemoryPropertyFlags f = g.memory.memoryTypes[i].propertyFlags;
    if (!(bits >> i & 1) || (f & want) != want) continue;
    if ((f & better) == better) return i;
    if (found == ~0u) found = i;
  }
  return found;
}

// ---- memori gambar: potongan 8 MB dibagi, yang besar sendiri
bool ImageMemory(DkVkImage& o, const VkMemoryRequirements& need) {
  const uint32_t type = MemoryType(need.memoryTypeBits, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (type == ~0u) return false;
  const bool own = need.size > kChunk / 4;
  for (uint32_t pass = 0; pass < 2; pass++) {
    if (!own || pass == 1) {
      for (uint32_t c = 0; c < g.chunks.size(); c++) {
        Chunk& k = g.chunks[c];
        if (!k.memory || k.type != type) continue;
        for (size_t f = 0; f < k.free.size(); f++) {
          const auto [at, size] = k.free[f];
          const VkDeviceSize start = (at + need.alignment - 1) & ~(need.alignment - 1);
          if (start + need.size > at + size) continue;
          k.free.erase(k.free.begin() + f);
          if (start + need.size < at + size)
            k.free.insert(k.free.begin() + f, {start + need.size, at + size - start - need.size});
          if (start > at) k.free.insert(k.free.begin() + f, {at, start - at});
          o.chunk = c, o.at = start, o.size = need.size;
          return true;
        }
      }
    }
    if (pass == 1) return false;
    Chunk k;
    k.type = type;
    k.size = own ? need.size : kChunk;
    const VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, k.size, type};
    if (vkAllocateMemory_(g.device, &a, nullptr, &k.memory) != VK_SUCCESS) return false;
    k.free = {{0, k.size}};
    size_t c = 0;
    while (c < g.chunks.size() && g.chunks[c].memory) c++;
    if (c == g.chunks.size()) g.chunks.push_back(k); else g.chunks[c] = k;
  }
  return false;
}
void ReleaseImageMemory(DkVkImage& o) {
  if (o.chunk == ~0u) return;
  Chunk& k = g.chunks[o.chunk];
  auto it = std::lower_bound(k.free.begin(), k.free.end(), std::make_pair(o.at, VkDeviceSize(0)));
  it = k.free.insert(it, {o.at, o.size});
  if (it + 1 != k.free.end() && it->first + it->second == (it + 1)->first) {
    it->second += (it + 1)->second;
    k.free.erase(it + 1);
  }
  if (it != k.free.begin() && (it - 1)->first + (it - 1)->second == it->first) {
    (it - 1)->second += it->second;
    k.free.erase(it);
  }
  o.chunk = ~0u;
  if (k.free.size() == 1 && k.free[0].second == k.size) {
    vkFreeMemory_(g.device, k.memory, nullptr);
    k = Chunk{};
  }
}

VkFormat FormatOf(DkImageFormat f) {
  switch (f) {
  case DkImageFormat_R8_Unorm: return VK_FORMAT_R8_UNORM;
  case DkImageFormat_RG8_Unorm: return VK_FORMAT_R8G8_UNORM;
  case DkImageFormat_RGBA16_Float: return VK_FORMAT_R16G16B16A16_SFLOAT;
  case DkImageFormat_Z16: return VK_FORMAT_D16_UNORM;
  case DkImageFormat_Z24S8: return g.depthFormat;
  case DkImageFormat_ZF32: return VK_FORMAT_D32_SFLOAT;
  default: return VK_FORMAT_R8G8B8A8_UNORM;
  }
}
bool IsDepth(VkFormat f) {
  return f == VK_FORMAT_D16_UNORM || f == VK_FORMAT_D32_SFLOAT || f == VK_FORMAT_D24_UNORM_S8_UINT ||
         f == VK_FORMAT_D32_SFLOAT_S8_UINT;
}
bool HasStencil(VkFormat f) { return f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT_S8_UINT; }

// pandangan gambar; dimiliki gambarnya
VkImageView ViewOf(const DkImageView& v, bool target) {
  DkVkImage* o = v.pImage ? v.pImage->object : nullptr;
  if (!o || !o->image) return VK_NULL_HANDLE;
  const VkImageAspectFlags aspect = target ? o->aspect
                                  : o->aspect & VK_IMAGE_ASPECT_DEPTH_BIT ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT)
                                                                          : o->aspect;
  const uint32_t mips = target ? 1 : v.mipLevelCount ? v.mipLevelCount : o->mips - v.mipLevelOffset;
  const uint64_t key = uint64_t(v.mipLevelOffset) | uint64_t(mips) << 8 | uint64_t(v.layerOffset) << 16 |
                       uint64_t(v.layerCount) << 32 | uint64_t(aspect) << 48 | uint64_t(v.type) << 60;
  auto [it, made] = o->views.try_emplace(key, VkImageView(VK_NULL_HANDLE));
  if (!made) return it->second;
  VkImageViewCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  ci.image = o->image;
  ci.viewType = v.type == DkImageType_2DArray ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
  ci.format = o->format;
  ci.subresourceRange = {aspect, v.mipLevelOffset, mips, v.layerOffset, v.layerCount ? v.layerCount : 1u};
  if (!Check(vkCreateImageView_(g.device, &ci, nullptr, &it->second), "vkCreateImageView")) it->second = VK_NULL_HANDLE;
  return it->second;
}

// ---- pengiriman perintah
void Recycle(uint64_t finished) {
  g.finished = std::max(g.finished, finished);
  while (!g.running.empty() && g.running.front().second <= g.finished) {
    g.freeCommands.push_back(g.running.front().first);
    g.running.pop_front();
  }
}
VkCommandBuffer NewCommands() {
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  if (!g.freeCommands.empty()) {
    cmd = g.freeCommands.back();
    g.freeCommands.pop_back();
  } else {
    const VkCommandBufferAllocateInfo a{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, g.commandPool,
                                        VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    if (!Check(vkAllocateCommandBuffers_(g.device, &a, &cmd), "vkAllocateCommandBuffers")) std::abort();
  }
  const VkCommandBufferBeginInfo b{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                   VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
  Check(vkBeginCommandBuffer_(cmd, &b), "vkBeginCommandBuffer");
  return cmd;
}
void Submit(VkSemaphore signal, VkFence fence) {
  if (g.queued.empty() && !signal && !fence && g.waits.empty()) return;
  static std::vector<VkPipelineStageFlags> stages;
  stages.assign(g.waits.size(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  s.waitSemaphoreCount = uint32_t(g.waits.size());
  s.pWaitSemaphores = g.waits.data();
  s.pWaitDstStageMask = stages.data();
  s.commandBufferCount = uint32_t(g.queued.size());
  s.pCommandBuffers = g.queued.data();
  s.signalSemaphoreCount = signal ? 1 : 0;
  s.pSignalSemaphores = &signal;
  Check(vkQueueSubmit_(g.queue, 1, &s, fence), "vkQueueSubmit");
  for (VkCommandBuffer c : g.queued) g.running.emplace_back(c, g.serial + 1);
  g.queued.clear();
  g.waits.clear();
}

void Barrier(VkCommandBuffer cmd) {
  const VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT,
                          VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
  vkCmdPipelineBarrier_(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &m, 0,
                        nullptr, 0, nullptr);
}
void Layout(VkCommandBuffer cmd, DkVkImage* o, VkImageLayout from, VkImageLayout to) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
  b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  b.oldLayout = from, b.newLayout = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = o->image;
  b.subresourceRange = {o->aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
  vkCmdPipelineBarrier_(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                        nullptr, 1, &b);
}

VkCommandBuffer Open(DkCmdBuf c) {
  if (!c->cmd) {
    c->cmd = NewCommands();
    c->dirty = DkVkCmdBuf::kAll;
    c->bound = VK_NULL_HANDLE;
    c->topology = VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;
    c->inPass = false;
    c->boundIdx = ~0ull;
  }
  return c->cmd;
}
void Leave(DkCmdBuf c) {
  if (c->inPass) {
    vkCmdEndRendering_(c->cmd);
    c->inPass = false;
  }
}
// di luar pass, dengan penghalang yang diminta sudah terpasang
VkCommandBuffer Outside(DkCmdBuf c) {
  VkCommandBuffer cmd = Open(c);
  Leave(c);
  if (c->barrier) {
    Barrier(cmd);
    c->barrier = false;
  }
  return cmd;
}
void Use(DkCmdBuf c, DkVkImage* o) {
  if (o && !o->ready && o->image) {
    Open(c);
    Leave(c);
    Layout(c->cmd, o, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    o->ready = true;
  }
}
bool Enter(DkCmdBuf c) {
  if (!c->color.view && !c->depth.view) return false;
  Open(c);
  Use(c, c->color.image);
  Use(c, c->depth.image);
  if (c->barrier) Outside(c);
  if (c->inPass) return true;
  VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}, depth = color;
  color.imageView = c->color.view;
  color.imageLayout = depth.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
  color.loadOp = depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  color.storeOp = depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  depth.imageView = c->depth.view;
  VkRenderingInfo r{VK_STRUCTURE_TYPE_RENDERING_INFO};
  const DkVkCmdBuf::Target& size = c->color.view ? c->color : c->depth;
  uint32_t w = size.width, h = size.height;
  if (c->color.view && c->depth.view) w = std::min(w, c->depth.width), h = std::min(h, c->depth.height);
  r.renderArea = {{0, 0}, {w, h}};
  r.layerCount = 1;
  r.colorAttachmentCount = c->color.view ? 1 : 0;
  r.pColorAttachments = &color;
  r.pDepthAttachment = c->depth.view ? &depth : nullptr;
  r.pStencilAttachment = c->depth.view && HasStencil(c->depth.image->format) ? &depth : nullptr;
  vkCmdBeginRendering_(c->cmd, &r);
  c->inPass = true;
  return true;
}

// ---- cache pipeline dan penjaga
std::string CacheFile(const char* name) { return std::string(dkvkWindow().cachePath) + "/" + name; }
template <class T>
std::vector<T> ReadFile(const std::string& path) {
  std::vector<T> out;
  if (FILE* f = std::fopen(path.c_str(), "rb")) {
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size > 0) {
      out.resize(size_t(size) / sizeof(T));
      out.resize(std::fread(out.data(), sizeof(T), out.size(), f));
    }
    std::fclose(f);
  }
  return out;
}
void SaveCache(std::vector<uint64_t> fresh) {
  size_t size = 0;
  std::vector<uint8_t> data;
  if (vkGetPipelineCacheData_(g.device, g.cache, &size, nullptr) == VK_SUCCESS && size) {
    data.resize(size);
    // (bisa bertambah di antaranya: VK_INCOMPLETE tetap berisi data yang sah)
    if (vkGetPipelineCacheData_(g.device, g.cache, &size, data.data()) < VK_SUCCESS) size = 0;
  }
  if (size) {
    const std::string path = CacheFile("pipelines_vk.bin"), part = path + ".tmp";
    if (FILE* f = std::fopen(part.c_str(), "wb")) {
      const bool ok = std::fwrite(data.data(), 1, size, f) == size;
      if (std::fclose(f) == 0 && ok) {
        std::remove(path.c_str());
        std::rename(part.c_str(), path.c_str());
      } else {
        std::remove(part.c_str());
      }
    }
  }
  if (!fresh.empty())
    if (FILE* f = std::fopen(CacheFile("pipelines_ok.bin").c_str(), "ab")) {
      std::fwrite(fresh.data(), sizeof(uint64_t), fresh.size(), f);
      std::fclose(f);
    }
  std::lock_guard<std::mutex> lock(g.saveLock);
  g.saving = false;
}
void MaybeSave(bool now) {
  if (!dkvkWindow().cachePath || g.fresh.empty()) return;
  const auto t = std::chrono::steady_clock::now();
  if (!now && t - g.saved < std::chrono::seconds(10)) return;
  {
    std::lock_guard<std::mutex> lock(g.saveLock);
    if (g.saving && !now) return;
    g.saving = true;
  }
  if (g.saver.joinable()) g.saver.join();
  g.saved = t;
  std::vector<uint64_t> fresh;
  fresh.swap(g.fresh);
  if (now) SaveCache(std::move(fresh)); else g.saver = std::thread(SaveCache, std::move(fresh));
}
void LoadCache() {
  std::vector<uint8_t> data;
  if (dkvkWindow().cachePath) {
    data = ReadFile<uint8_t>(CacheFile("pipelines_vk.bin"));
    for (uint64_t k : ReadFile<uint64_t>(CacheFile("pipelines_ok.bin"))) g.known.insert(k);
    // tanda yang tertinggal: program mati saat mengompilasi pipeline itu
    for (uint64_t k : ReadFile<uint64_t>(CacheFile("pipeline_sedang.bin"))) {
      if (FILE* f = std::fopen(CacheFile("pipelines_buruk.bin").c_str(), "ab")) {
        std::fwrite(&k, sizeof k, 1, f);
        std::fclose(f);
      }
      Say(DkResult_Fail, "pipeline %016llx membuat program mati sebelumnya: dilewati", (unsigned long long)k);
    }
    std::remove(CacheFile("pipeline_sedang.bin").c_str());
    for (uint64_t k : ReadFile<uint64_t>(CacheFile("pipelines_buruk.bin"))) g.bad.insert(k);
  }
  VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO, nullptr, 0, data.size(), data.data()};
  if (vkCreatePipelineCache_(g.device, &ci, nullptr, &g.cache) != VK_SUCCESS) {
    ci.initialDataSize = 0;
    Check(vkCreatePipelineCache_(g.device, &ci, nullptr, &g.cache), "vkCreatePipelineCache");
  }
  Say(DkResult_Success, "cache pipeline: %zu byte, %zu dikenal, %zu dilewati", data.size(), g.known.size(), g.bad.size());
}

uint64_t Fnv(const void* data, size_t size, uint64_t h = 0xcbf29ce484222325ull) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < size; i++) h = (h ^ p[i]) * 0x100000001b3ull;
  return h;
}

VkPrimitiveTopology TopologyOf(DkPrimitive p) {
  switch (p) {
  case DkPrimitive_Points: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
  case DkPrimitive_Lines: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
  case DkPrimitive_LineStrip: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
  case DkPrimitive_TriangleStrip: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
  case DkPrimitive_TriangleFan: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
  default: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  }
}

struct Key {  // tanpa celah: di-hash per byte
  uint64_t vertex = 0, fragment = 0;
  uint32_t color = 0, depth = 0;
  uint32_t kind = 0;     // 0 titik, 1 garis, 2 segitiga
  uint32_t attribs = 0;
  uint32_t logicOp = 3;
  uint32_t clear = 0;
  uint32_t blend[8] = {};  // hanya bila blend tidak dinamis
};

VkPipelineColorBlendAttachmentState BlendOf(uint32_t enable, const DkBlendState& b, uint32_t mask) {
  VkPipelineColorBlendAttachmentState a{};
  a.blendEnable = enable & 1;
  a.srcColorBlendFactor = VkBlendFactor(b.srcColorBlendFactor);
  a.dstColorBlendFactor = VkBlendFactor(b.dstColorBlendFactor);
  a.colorBlendOp = VkBlendOp(b.colorBlendOp);
  a.srcAlphaBlendFactor = VkBlendFactor(b.srcAlphaBlendFactor);
  a.dstAlphaBlendFactor = VkBlendFactor(b.dstAlphaBlendFactor);
  a.alphaBlendOp = VkBlendOp(b.alphaBlendOp);
  a.colorWriteMask = mask & 15;
  return a;
}

VkPipeline MakePipeline(const Key& key, const DkVkShader& vs, const DkVkShader& fs,
                        const VkPipelineColorBlendAttachmentState& attachment) {
  VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                           {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
  st[0].stage = VK_SHADER_STAGE_VERTEX_BIT, st[0].module = vs.module, st[0].pName = "main";
  st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT, st[1].module = fs.module, st[1].pName = "main";
  static const VkFormat formats[5] = {VK_FORMAT_UNDEFINED, VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT,
                                      VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT};
  VkVertexInputAttributeDescription attr[16];
  for (uint32_t i = 0; i < g.attribCount; i++) attr[i] = {i, 0, formats[g.attribs[i].size], g.attribs[i].offset};
  const VkVertexInputBindingDescription bind{0, g.stride, VK_VERTEX_INPUT_RATE_VERTEX};
  VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  if (key.attribs) {
    vi.vertexBindingDescriptionCount = 1, vi.pVertexBindingDescriptions = &bind;
    vi.vertexAttributeDescriptionCount = g.attribCount, vi.pVertexAttributeDescriptions = attr;
  }
  VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  ia.topology = key.kind == 0 ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST
              : key.kind == 1 ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  vp.viewportCount = vp.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rs.lineWidth = 1;
  VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  cb.logicOpEnable = key.logicOp != DkLogicOp_Copy && g.logicOp;
  cb.logicOp = VkLogicOp(key.logicOp);
  cb.attachmentCount = key.color ? 1 : 0, cb.pAttachments = &attachment;
  VkDynamicState dyn[12] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_LINE_WIDTH,
                            VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE, VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY,
                            VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
                            VK_DYNAMIC_STATE_DEPTH_COMPARE_OP, VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT,
                            VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT, VK_DYNAMIC_STATE_COLOR_WRITE_MASK_EXT};
  VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dy.dynamicStateCount = g.dynamicBlend ? 12 : 9, dy.pDynamicStates = dyn;
  const VkFormat color = VkFormat(key.color), depth = VkFormat(key.depth);
  VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  ri.colorAttachmentCount = key.color ? 1 : 0, ri.pColorAttachmentFormats = &color;
  ri.depthAttachmentFormat = depth;
  ri.stencilAttachmentFormat = HasStencil(depth) ? depth : VK_FORMAT_UNDEFINED;
  VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri};
  pi.stageCount = 2, pi.pStages = st, pi.pVertexInputState = &vi, pi.pInputAssemblyState = &ia, pi.pViewportState = &vp;
  pi.pRasterizationState = &rs, pi.pMultisampleState = &ms, pi.pDepthStencilState = &ds, pi.pColorBlendState = &cb;
  pi.pDynamicState = &dy, pi.layout = key.clear ? g.clearLayout : g.layout;
  VkPipeline p = VK_NULL_HANDLE;
  Check(vkCreateGraphicsPipelines_(g.device, g.cache, 1, &pi, nullptr, &p), "vkCreateGraphicsPipelines");
  return p;
}

VkPipeline PipelineFor(const Key& key, const DkVkShader& vs, const DkVkShader& fs,
                       const VkPipelineColorBlendAttachmentState& attachment) {
  const uint64_t hash = Fnv(&key, sizeof key);
  auto [it, made] = g.pipelines.try_emplace(hash, VkPipeline(VK_NULL_HANDLE));
  if (!made) return it->second;
  if (g.bad.count(hash)) return VK_NULL_HANDLE;
  const bool guard = dkvkWindow().cachePath && !g.known.count(hash);
  if (guard)
    if (FILE* f = std::fopen(CacheFile("pipeline_sedang.bin").c_str(), "wb")) {
      std::fwrite(&hash, sizeof hash, 1, f);
      std::fclose(f);
    }
  const auto t = std::chrono::steady_clock::now();
  it->second = MakePipeline(key, vs, fs, attachment);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count();
  if (guard) {
    std::remove(CacheFile("pipeline_sedang.bin").c_str());
    if (it->second) g.known.insert(hash), g.fresh.push_back(hash);
  }
  ++g.made;
  if (ms >= 5 || g.made % 50 == 0) Say(DkResult_Success, "pipeline ke-%u: %lld ms", g.made, static_cast<long long>(ms));
  return it->second;
}

DkMemBlock BlockOf(DkGpuAddr a) { return g.blocks[a >> 32]; }

VkDescriptorSet UniformSet(DkMemBlock fragment, DkMemBlock vertex) {
  const uint64_t key = uint64_t(fragment->id) << 32 | vertex->id;
  auto [it, made] = g.uniformSets.try_emplace(key, VkDescriptorSet(VK_NULL_HANDLE));
  if (!made) return it->second;
  const VkDescriptorSetAllocateInfo a{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, g.pool, 1, &g.uniformLayout};
  if (!Check(vkAllocateDescriptorSets_(g.device, &a, &it->second), "vkAllocateDescriptorSets")) return VK_NULL_HANDLE;
  const VkDescriptorBufferInfo b[2] = {{fragment->buffer, 0, kUniformRange}, {vertex->buffer, 0, kUniformRange}};
  VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
  for (uint32_t i = 0; i < 2; i++) {
    w[i].dstSet = it->second, w[i].dstBinding = i, w[i].descriptorCount = 1;
    w[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, w[i].pBufferInfo = &b[i];
  }
  vkUpdateDescriptorSets_(g.device, 2, w, 0, nullptr);
  return it->second;
}

// semua keadaan dipasang; false: gambar ini dilewati
bool Prepare(DkCmdBuf c, DkPrimitive primitive) {
  using C = DkVkCmdBuf;
  if (!dkvkLukis || !c->vertex || !c->fragment || (!c->uniform[0] && !c->uniform[1])) return false;
  Open(c);
  for (uint32_t i = 0; i < 8; i++) Use(c, c->textureImages[i]);
  Use(c, g.white.object);
  if (!Enter(c)) return false;
  VkCommandBuffer cmd = c->cmd;
  const VkPrimitiveTopology topology = TopologyOf(primitive);
  const uint32_t kind = topology == VK_PRIMITIVE_TOPOLOGY_POINT_LIST ? 0 : topology <= VK_PRIMITIVE_TOPOLOGY_LINE_STRIP ? 1 : 2;
  const bool kindChanged = c->topology == VK_PRIMITIVE_TOPOLOGY_MAX_ENUM ||
      kind != (c->topology == VK_PRIMITIVE_TOPOLOGY_POINT_LIST ? 0u : c->topology <= VK_PRIMITIVE_TOPOLOGY_LINE_STRIP ? 1u : 2u);
  if (kindChanged) c->dirty |= C::kPipeline;
  if (!g.dynamicBlend && (c->dirty & C::kBlend)) c->dirty |= C::kPipeline;
  const uint32_t enable = c->colorState.logicOp != DkLogicOp_Copy ? 0 : c->colorState.blendEnableMask & 1;
  if (c->dirty & C::kPipeline) {
    Key key;
    key.vertex = c->vertex->hash, key.fragment = c->fragment->hash;
    key.color = c->color.view ? c->color.image->format : 0;
    key.depth = c->depth.view ? c->depth.image->format : 0;
    key.kind = kind, key.attribs = c->attribs, key.logicOp = c->colorState.logicOp;
    const auto attachment = BlendOf(enable, c->blend, c->writeState.masks);
    if (!g.dynamicBlend) std::memcpy(key.blend, &attachment, sizeof key.blend);
    const VkPipeline p = PipelineFor(key, *c->vertex, *c->fragment, attachment);
    if (!p) return false;
    if (p != c->bound) {
      vkCmdBindPipeline_(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
      c->bound = p;
    }
  }
  if (topology != c->topology) {
    vkCmdSetPrimitiveTopology_(cmd, topology);
    c->topology = topology;
  }
  if (c->dirty & C::kViewport) {
    const DkViewport& v = c->viewport;  // y ke atas di ruang klip: tinggi negatif
    const VkViewport out{v.x, v.y + v.height, v.width, -v.height, std::clamp(v.near, 0.0f, 1.0f), std::clamp(v.far, 0.0f, 1.0f)};
    vkCmdSetViewport_(cmd, 0, 1, &out);
  }
  if (c->dirty & C::kScissor) {
    const VkRect2D s{{int32_t(c->scissor.x), int32_t(c->scissor.y)}, {c->scissor.width, c->scissor.height}};
    vkCmdSetScissor_(cmd, 0, 1, &s);
  }
  if (c->dirty & C::kUniform) {
    const DkGpuAddr f = c->uniform[0] ? c->uniform[0] : c->uniform[1], v = c->uniform[1] ? c->uniform[1] : f;
    const VkDescriptorSet set = UniformSet(BlockOf(f), BlockOf(v));
    if (!set) return false;
    const uint32_t offsets[2] = {uint32_t(f), uint32_t(v)};
    vkCmdBindDescriptorSets_(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &set, 2, offsets);
  }
  if (c->dirty & C::kTextures) {
    VkDescriptorImageInfo info[8];
    const VkDescriptorImageInfo white{g.whiteSampler, g.white.object->views.begin()->second, VK_IMAGE_LAYOUT_GENERAL};
    for (uint32_t i = 0; i < 8; i++) info[i] = c->textures[i].imageView ? c->textures[i] : white;
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.descriptorCount = 8, w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w.pImageInfo = info;
    vkCmdPushDescriptorSetKHR_(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 1, 1, &w);
  }
  if ((c->dirty & C::kVertex) && c->attribs && c->vtx) {
    const VkDeviceSize at = uint32_t(c->vtx);
    vkCmdBindVertexBuffers_(cmd, 0, 1, &BlockOf(c->vtx)->buffer, &at);
  }
  if (c->dirty & C::kRaster) {
    vkCmdSetCullMode_(cmd, VkCullModeFlags(c->raster.cullMode));
    vkCmdSetFrontFace_(cmd, c->raster.frontFace == DkFrontFace_CW ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE);
  }
  if ((c->dirty & C::kBlend) && g.dynamicBlend) {
    const auto a = BlendOf(enable, c->blend, c->writeState.masks);
    const VkColorBlendEquationEXT e{a.srcColorBlendFactor, a.dstColorBlendFactor, a.colorBlendOp,
                                    a.srcAlphaBlendFactor, a.dstAlphaBlendFactor, a.alphaBlendOp};
    vkCmdSetColorBlendEnable_(cmd, 0, 1, &a.blendEnable);
    vkCmdSetColorBlendEquation_(cmd, 0, 1, &e);
    vkCmdSetColorWriteMask_(cmd, 0, 1, &a.colorWriteMask);
  }
  if (c->dirty & C::kDepth) {
    const bool test = c->depthState.depthTestEnable && c->depth.view;
    vkCmdSetDepthTestEnable_(cmd, test);
    vkCmdSetDepthWriteEnable_(cmd, test && c->depthState.depthWriteEnable);
    vkCmdSetDepthCompareOp_(cmd, VkCompareOp((c->depthState.depthCompareOp - 1) & 7));
  }
  if (c->dirty & C::kLine)
    vkCmdSetLineWidth_(cmd, g.wideLines ? std::clamp(c->line, g.limits.lineWidthRange[0], g.limits.lineWidthRange[1]) : 1.0f);
  if (c->dirty & C::kPoint) {
    const float size = g.largePoints ? std::min(c->point, g.limits.pointSizeRange[1]) : 1.0f;
    vkCmdPushConstants_(cmd, g.layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof size, &size);
  }
  c->dirty = 0;
  return true;
}

// pandangan gambar dihancurkan, dan tidak ada command buffer yang masih mengingatnya
void Forget(DkVkImage* o) {
  for (DkVkCmdBuf* c : g.commandBuffers) {
    for (uint32_t i = 0; i < 8; i++)
      if (c->textureImages[i] == o) {
        c->textureImages[i] = nullptr, c->textures[i] = {};
        c->dirty |= DkVkCmdBuf::kTextures;
      }
    if (c->color.image == o || c->depth.image == o) {
      Leave(c);
      if (c->color.image == o) c->color = {};
      if (c->depth.image == o) c->depth = {};
      c->dirty |= DkVkCmdBuf::kPipeline | DkVkCmdBuf::kDepth;
    }
  }
  for (auto& [k, v] : o->views)
    if (v) {
      g.viewOwner.erase(reinterpret_cast<uint64_t>(v));
      vkDestroyImageView_(g.device, v, nullptr);
    }
  o->views.clear();
}

void BindIndices(DkCmdBuf c, DkGpuAddr a) {
  if (c->boundIdx == a) return;
  vkCmdBindIndexBuffer_(c->cmd, BlockOf(a)->buffer, uint32_t(a), VK_INDEX_TYPE_UINT32);
  c->boundIdx = a;
}

constexpr char kClearVertex[] = R"(#version 460
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";
constexpr char kClearFragment[] = R"(#version 460
layout (push_constant) uniform Warna { layout (offset = 16) vec4 warna; };
layout (location = 0) out vec4 keluar;
void main() { keluar = warna; }
)";

bool CreateInstance() {
  const DkVkWindow& w = dkvkWindow();
  const auto create = reinterpret_cast<PFN_vkCreateInstance>(w.gipa(nullptr, "vkCreateInstance"));
  if (!create) return Say(DkResult_Fail, "vkCreateInstance tidak ada"), false;
  const auto version = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(w.gipa(nullptr, "vkEnumerateInstanceVersion"));
  uint32_t api = VK_API_VERSION_1_1;
  if (version) version(&api);
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.pApplicationName = "Inazuma-Switch", app.pEngineName = "MesaBO2-Switch";
  app.apiVersion = std::min<uint32_t>(api, VK_API_VERSION_1_3);
  const char* ext[2] = {"VK_KHR_surface", w.surfaceExtension};
  VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  ci.pApplicationInfo = &app, ci.enabledExtensionCount = 2, ci.ppEnabledExtensionNames = ext;
  if (!Check(create(&ci, nullptr, &g.instance), "vkCreateInstance")) return false;
#define LOAD(n)                                                               \
  n##_ = reinterpret_cast<PFN_##n>(w.gipa(g.instance, #n));                   \
  if (!n##_) return Say(DkResult_Fail, "%s tidak ada", #n), false;
  VK_INSTANCE_FUNCS(LOAD)
#undef LOAD
  uint32_t count = 1;
  const VkResult r = vkEnumeratePhysicalDevices_(g.instance, &count, &g.physical);
  if (count == 0 || r < VK_SUCCESS) return Say(DkResult_Fail, "tidak ada GPU Vulkan (%d)", int(r)), false;
  return true;
}

bool CreateDevice() {
  VkPhysicalDeviceProperties props;
  vkGetPhysicalDeviceProperties_(g.physical, &props);
  vkGetPhysicalDeviceMemoryProperties_(g.physical, &g.memory);
  g.limits = props.limits;
  uint32_t count = 0;
  vkGetPhysicalDeviceQueueFamilyProperties_(g.physical, &count, nullptr);
  std::vector<VkQueueFamilyProperties> families(count);
  vkGetPhysicalDeviceQueueFamilyProperties_(g.physical, &count, families.data());
  for (g.family = 0; g.family < count && !(families[g.family].queueFlags & VK_QUEUE_GRAPHICS_BIT);) g.family++;
  if (g.family == count) return Say(DkResult_Fail, "tidak ada antrean grafis"), false;
  vkEnumerateDeviceExtensionProperties_(g.physical, nullptr, &count, nullptr);
  std::vector<VkExtensionProperties> have(count);
  vkEnumerateDeviceExtensionProperties_(g.physical, nullptr, &count, have.data());
  const auto has = [&](const char* name) {
    return std::any_of(have.begin(), have.end(), [&](const auto& e) { return !std::strcmp(e.extensionName, name); });
  };
  const bool core13 = props.apiVersion >= VK_API_VERSION_1_3;
  std::vector<const char*> ext = {"VK_KHR_swapchain", "VK_KHR_push_descriptor"};
  if (!core13) ext.insert(ext.end(), {"VK_KHR_dynamic_rendering", "VK_KHR_depth_stencil_resolve", "VK_KHR_create_renderpass2",
                                      "VK_EXT_extended_dynamic_state"});
  for (const char* e : ext)
    if (!has(e)) return Say(DkResult_Fail, "ekstensi %s tidak ada (API %u.%u)", e, VK_API_VERSION_MAJOR(props.apiVersion),
                            VK_API_VERSION_MINOR(props.apiVersion)), false;
  VkPhysicalDeviceExtendedDynamicState3FeaturesEXT eds3{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT};
  VkPhysicalDeviceExtendedDynamicStateFeaturesEXT eds1{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT};
  VkPhysicalDeviceDynamicRenderingFeatures rendering{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES};
  VkPhysicalDeviceFeatures2 f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &rendering};
  const bool hasEds3 = has("VK_EXT_extended_dynamic_state3");
  if (hasEds3) rendering.pNext = &eds3;
  if (!core13) (hasEds3 ? eds3.pNext : rendering.pNext) = &eds1;
  vkGetPhysicalDeviceFeatures2_(g.physical, &f);
  if (!rendering.dynamicRendering || (!core13 && !eds1.extendedDynamicState))
    return Say(DkResult_Fail, "dynamic rendering atau extended dynamic state tidak didukung"), false;
  g.dynamicBlend = hasEds3 && eds3.extendedDynamicState3ColorBlendEnable && eds3.extendedDynamicState3ColorBlendEquation &&
                   eds3.extendedDynamicState3ColorWriteMask;
  VkPhysicalDeviceExtendedDynamicState3FeaturesEXT want3{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT};
  want3.extendedDynamicState3ColorBlendEnable = want3.extendedDynamicState3ColorBlendEquation =
      want3.extendedDynamicState3ColorWriteMask = VK_TRUE;
  rendering.pNext = nullptr, eds1.pNext = nullptr;
  if (!core13) rendering.pNext = &eds1;
  if (g.dynamicBlend) {
    ext.push_back("VK_EXT_extended_dynamic_state3");
    want3.pNext = rendering.pNext;
    rendering.pNext = &want3;
  }
  VkPhysicalDeviceFeatures2 want{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &rendering};
  g.wideLines = want.features.wideLines = f.features.wideLines;
  g.largePoints = want.features.largePoints = f.features.largePoints;
  g.logicOp = want.features.logicOp = f.features.logicOp;
  g.anisotropy = want.features.samplerAnisotropy = f.features.samplerAnisotropy;
  const float priority = 1;
  const VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, g.family, 1, &priority};
  VkDeviceCreateInfo ci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &want};
  ci.queueCreateInfoCount = 1, ci.pQueueCreateInfos = &q;
  ci.enabledExtensionCount = uint32_t(ext.size()), ci.ppEnabledExtensionNames = ext.data();
  if (!Check(vkCreateDevice_(g.physical, &ci, nullptr, &g.device), "vkCreateDevice")) return false;
#define LOAD(n)                                                                 \
  n##_ = reinterpret_cast<PFN_##n>(vkGetDeviceProcAddr_(g.device, #n));         \
  if (!n##_) return Say(DkResult_Fail, "%s tidak ada", #n), false;
#define LOAD2(n, s)                                                             \
  n##_ = reinterpret_cast<PFN_##n>(vkGetDeviceProcAddr_(g.device, #n));         \
  if (!n##_) n##_ = reinterpret_cast<PFN_##n>(vkGetDeviceProcAddr_(g.device, #n s)); \
  if (!n##_) return Say(DkResult_Fail, "%s tidak ada", #n), false;
  VK_DEVICE_FUNCS(LOAD) VK_SUFFIX_FUNCS(LOAD2)
#undef LOAD
#undef LOAD2
  vkCmdSetColorBlendEnable_ = reinterpret_cast<PFN_vkCmdSetColorBlendEnableEXT>(vkGetDeviceProcAddr_(g.device, "vkCmdSetColorBlendEnableEXT"));
  vkCmdSetColorBlendEquation_ = reinterpret_cast<PFN_vkCmdSetColorBlendEquationEXT>(vkGetDeviceProcAddr_(g.device, "vkCmdSetColorBlendEquationEXT"));
  vkCmdSetColorWriteMask_ = reinterpret_cast<PFN_vkCmdSetColorWriteMaskEXT>(vkGetDeviceProcAddr_(g.device, "vkCmdSetColorWriteMaskEXT"));
  vkGetDeviceQueue_(g.device, g.family, 0, &g.queue);
  const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
  VkFormatProperties fp;
  vkGetPhysicalDeviceFormatProperties_(g.physical, VK_FORMAT_D24_UNORM_S8_UINT, &fp);
  g.depthFormat = (fp.optimalTilingFeatures & need) == need ? VK_FORMAT_D24_UNORM_S8_UINT : VK_FORMAT_D32_SFLOAT_S8_UINT;
  Say(DkResult_Success, "%s, API %u.%u.%u, kedalaman %s, blend %s, garis tebal %d, logika %d", props.deviceName,
      VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion), VK_API_VERSION_PATCH(props.apiVersion),
      g.depthFormat == VK_FORMAT_D24_UNORM_S8_UINT ? "D24S8" : "D32S8", g.dynamicBlend ? "dinamis" : "di pipeline",
      g.wideLines, g.logicOp);
  return true;
}

bool CreateObjects() {
  const VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                   VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, g.family};
  if (!Check(vkCreateCommandPool_(g.device, &cp, nullptr, &g.commandPool), "vkCreateCommandPool")) return false;
  VkDescriptorSetLayoutBinding u[2] = {
      {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
      {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr}};
  VkDescriptorSetLayoutBinding t[8];
  for (uint32_t i = 0; i < 8; i++) t[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
  VkDescriptorSetLayoutCreateInfo l{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 2, u};
  if (!Check(vkCreateDescriptorSetLayout_(g.device, &l, nullptr, &g.uniformLayout), "layout uniform")) return false;
  l.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, l.bindingCount = 8, l.pBindings = t;
  if (!Check(vkCreateDescriptorSetLayout_(g.device, &l, nullptr, &g.textureLayout), "layout tekstur")) return false;
  const VkDescriptorSetLayout sets[2] = {g.uniformLayout, g.textureLayout};
  const VkPushConstantRange point{VK_SHADER_STAGE_VERTEX_BIT, 0, 4}, color{VK_SHADER_STAGE_FRAGMENT_BIT, 16, 16};
  VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 2, sets, 1, &point};
  if (!Check(vkCreatePipelineLayout_(g.device, &pl, nullptr, &g.layout), "layout pipeline")) return false;
  const VkPushConstantRange both[2] = {point, color};
  pl.setLayoutCount = 0, pl.pushConstantRangeCount = 2, pl.pPushConstantRanges = both;
  if (!Check(vkCreatePipelineLayout_(g.device, &pl, nullptr, &g.clearLayout), "layout hapus")) return false;
  const VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 128};
  const VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 64, 1, &ps};
  if (!Check(vkCreateDescriptorPool_(g.device, &dp, nullptr, &g.pool), "vkCreateDescriptorPool")) return false;
  LoadCache();

  const char* source[2] = {kClearVertex, kClearFragment};
  for (int i = 0; i < 2; i++) {
    const uint32_t* words = nullptr;
    size_t size = 0;
    DkShader s;
    if (!dkvkCompileGlsl(i == 1, source[i], &words, &size) || !dkvkShaderCreate(&s, i ? DkStage_Fragment : DkStage_Vertex, words, size))
      return Say(DkResult_Fail, "shader penghapus gagal"), false;
    std::free(const_cast<uint32_t*>(words));
    (i ? g.clearFragment : g.clearVertex) = *s.object;
    delete s.object;
  }
  // segi empat GX sebagai dua segitiga
  DkMemBlockMaker m;
  dkMemBlockMakerDefaults(&m, nullptr, kQuadIndices * 6 * 4);
  m.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
  g.quads = dkMemBlockCreate(&m);
  if (!g.quads) return false;
  uint32_t* q = reinterpret_cast<uint32_t*>(g.quads->map);
  for (uint32_t i = 0; i < kQuadIndices; i++)
    for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u}) *q++ = i * 4 + k;
  // teksel putih untuk tempat tekstur yang kosong
  dkMemBlockMakerDefaults(&m, nullptr, DK_MEMBLOCK_ALIGNMENT);
  m.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
  g.whiteData = dkMemBlockCreate(&m);
  m.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
  g.whiteBlock = dkMemBlockCreate(&m);
  DkImageLayoutMaker lm;
  DkImageLayout layout;
  dkImageLayoutMakerDefaults(&lm, nullptr);
  lm.format = DkImageFormat_RGBA8_Unorm;
  lm.dimensions[0] = lm.dimensions[1] = 1;
  dkImageLayoutInitialize(&layout, &lm);
  if (!g.whiteData || !dkImageInitialize(&g.white, &layout, g.whiteBlock, 0)) return false;
  std::memset(g.whiteData->map, 255, 4);
  DkSampler sampler;
  DkSamplerDescriptor descriptor;
  dkSamplerDefaults(&sampler);
  dkSamplerDescriptorInitialize(&descriptor, &sampler);
  g.whiteSampler = reinterpret_cast<VkSampler>(descriptor.sampler);
  DkImageView view;
  dkImageViewDefaults(&view, &g.white);
  if (!ViewOf(view, false)) return false;
  DkVkCmdBuf c;
  const DkCopyBuf from{dkMemBlockGetGpuAddr(g.whiteData), 4, 1};
  const DkImageRect one{0, 0, 0, 1, 1, 1};
  dkCmdBufCopyBufferToImage(&c, &from, &view, &one, 0);
  dkCmdBufBarrier(&c, DkBarrier_Full, 0);
  Outside(&c);
  dkQueueSubmitCommands(nullptr, dkCmdBufFinishList(&c));
  return true;
}

}  // namespace

// ==== perangkat, antrean, memori

void dkDeviceMakerDefaults(DkDeviceMaker* m) { *m = {}; }
DkDevice dkDeviceCreate(DkDeviceMaker const* m) {
  g.debug = m->cbDebug;
  g.blocks.assign(1, nullptr);  // alamat 0 = tidak ada
  if (!CreateInstance() || !CreateDevice() || !CreateObjects()) return nullptr;
  return new DkVkDevice;
}
void dkDeviceDestroy(DkDevice d) {
  vkDeviceWaitIdle_(g.device);
  MaybeSave(true);
  if (g.saver.joinable()) g.saver.join();
  for (auto& [k, p] : g.pipelines) if (p) vkDestroyPipeline_(g.device, p, nullptr);
  g.pipelines.clear();
  for (auto& [k, s] : g.samplers) vkDestroySampler_(g.device, s, nullptr);
  g.samplers.clear();
  vkDestroyShaderModule_(g.device, g.clearVertex.module, nullptr);
  vkDestroyShaderModule_(g.device, g.clearFragment.module, nullptr);
  // (semua yang masih ada, juga EFB milik renderer: tidak boleh ada memori GPU tertinggal saat kembali ke hbmenu)
  for (size_t i = 1; i < g.blocks.size(); i++) if (g.blocks[i]) dkMemBlockDestroy(g.blocks[i]);
  vkDestroyPipelineCache_(g.device, g.cache, nullptr);
  vkDestroyDescriptorPool_(g.device, g.pool, nullptr);
  vkDestroyPipelineLayout_(g.device, g.layout, nullptr);
  vkDestroyPipelineLayout_(g.device, g.clearLayout, nullptr);
  vkDestroyDescriptorSetLayout_(g.device, g.uniformLayout, nullptr);
  vkDestroyDescriptorSetLayout_(g.device, g.textureLayout, nullptr);
  for (const Fence& f : g.fences) vkDestroyFence_(g.device, f.fence, nullptr);
  for (VkFence f : g.freeFences) vkDestroyFence_(g.device, f, nullptr);
  g.fences.clear(), g.freeFences.clear(), g.running.clear(), g.freeCommands.clear(), g.uniformSets.clear();
  vkDestroyCommandPool_(g.device, g.commandPool, nullptr);
  vkDestroyDevice_(g.device, nullptr);
  vkDestroyInstance_(g.instance, nullptr);
  g.device = VK_NULL_HANDLE;
  delete d;
}
void dkQueueMakerDefaults(DkQueueMaker* m, DkDevice d) { *m = {d, 0, 0, 0}; }
DkQueue dkQueueCreate(DkQueueMaker const*) { return new DkVkQueue; }
void dkQueueDestroy(DkQueue q) { delete q; }
void dkQueueWaitIdle(DkQueue) {
  Submit(VK_NULL_HANDLE, VK_NULL_HANDLE);
  Check(vkDeviceWaitIdle_(g.device), "vkDeviceWaitIdle");
  // (juga yang dikirim sesudah pagar terakhir: semuanya sudah selesai)
  for (const auto& [cmd, serial] : g.running) g.freeCommands.push_back(cmd);
  g.running.clear();
}
void dkQueueSubmitCommands(DkQueue, DkCmdList list) {
  if (!list) return;
  g.queued.push_back(reinterpret_cast<VkCommandBuffer>(list));
  // (GPU mulai bekerja sebelum satu frame selesai direkam)
  if (g.queued.size() >= 8) Submit(VK_NULL_HANDLE, VK_NULL_HANDLE);
}
void dkQueueFlush(DkQueue) { Submit(VK_NULL_HANDLE, VK_NULL_HANDLE); }
void dkQueueSignalFence(DkQueue, DkFence* fence, bool) {
  VkFence f = VK_NULL_HANDLE;
  if (!g.freeFences.empty()) {
    f = g.freeFences.back();
    g.freeFences.pop_back();
  } else {
    const VkFenceCreateInfo ci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    Check(vkCreateFence_(g.device, &ci, nullptr, &f), "vkCreateFence");
  }
  Submit(VK_NULL_HANDLE, f);
  g.fences.push_back({f, ++g.serial});
  fence->serial = g.serial;
  MaybeSave(false);
}
DkResult dkFenceWait(DkFence* fence, int64_t) {
  while (!g.fences.empty() && g.fences.front().serial <= fence->serial) {
    const Fence f = g.fences.front();
    if (!g.lost) Check(vkWaitForFences_(g.device, 1, &f.fence, VK_TRUE, UINT64_MAX), "vkWaitForFences");
    vkResetFences_(g.device, 1, &f.fence);
    g.freeFences.push_back(f.fence);
    g.fences.pop_front();
    Recycle(f.serial);
  }
  if (g.lost) {
    Say(DkResult_Fail, "GPU berhenti (device lost)");
    std::abort();
  }
  return DkResult_Success;
}

void dkMemBlockMakerDefaults(DkMemBlockMaker* m, DkDevice d, uint32_t size) {
  *m = {d, size, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached};
}
DkMemBlock dkMemBlockCreate(DkMemBlockMaker const* m) {
  auto* b = new DkVkMemBlock;
  b->size = m->size;
  b->image = (m->flags & DkMemBlockFlags_Image) != 0;
  if (!b->image) {
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = VkDeviceSize(m->size) + kUniformRange;  // (jendela uniform di ujung blok tetap di dalam buffer)
    ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
               VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    VkMemoryRequirements need;
    bool ok = vkCreateBuffer_(g.device, &ci, nullptr, &b->buffer) == VK_SUCCESS;
    if (ok) {
      vkGetBufferMemoryRequirements_(g.device, b->buffer, &need);
      const bool cached = (m->flags & DkMemBlockFlags_CpuCached) != 0;
      const uint32_t type = MemoryType(need.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                       cached ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
      const VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, need.size, type};
      void* p = nullptr;
      ok = type != ~0u && vkAllocateMemory_(g.device, &a, nullptr, &b->memory) == VK_SUCCESS &&
           vkBindBufferMemory_(g.device, b->buffer, b->memory, 0) == VK_SUCCESS &&
           vkMapMemory_(g.device, b->memory, 0, VK_WHOLE_SIZE, 0, &p) == VK_SUCCESS;
      b->map = static_cast<uint8_t*>(p);
    }
    if (!ok) {
      Say(DkResult_Fail, "memori %u KB tidak didapat", m->size / 1024);
      if (b->buffer) vkDestroyBuffer_(g.device, b->buffer, nullptr);
      if (b->memory) vkFreeMemory_(g.device, b->memory, nullptr);
      delete b;
      return nullptr;
    }
  }
  uint32_t id = 1;
  while (id < g.blocks.size() && g.blocks[id]) id++;
  if (id == g.blocks.size()) g.blocks.push_back(b); else g.blocks[id] = b;
  b->id = id;
  return b;
}
void dkMemBlockDestroy(DkMemBlock b) {
  if (!b) return;
  for (DkVkImage* o : b->images) {
    Forget(o);
    if (!o->screen && o->image) vkDestroyImage_(g.device, o->image, nullptr);
    ReleaseImageMemory(*o);
    delete o;
  }
  if (b->buffer) {
    // (himpunan uniform yang menunjuk buffer ini tidak dipakai lagi)
    for (auto it = g.uniformSets.begin(); it != g.uniformSets.end();)
      it = (it->first >> 32) == b->id || uint32_t(it->first) == b->id ? g.uniformSets.erase(it) : std::next(it);
    vkDestroyBuffer_(g.device, b->buffer, nullptr);
    vkFreeMemory_(g.device, b->memory, nullptr);
  }
  g.blocks[b->id] = nullptr;
  delete b;
}
void* dkMemBlockGetCpuAddr(DkMemBlock b) { return b->map; }
DkGpuAddr dkMemBlockGetGpuAddr(DkMemBlock b) { return uint64_t(b->id) << 32; }

// ==== gambar, sampler, shader

void dkImageLayoutMakerDefaults(DkImageLayoutMaker* m, DkDevice d) {
  *m = {d, 0, DkImageType_2D, DkImageFormat_None, {1, 1, 1}, 1};
}
void dkImageLayoutInitialize(DkImageLayout* l, DkImageLayoutMaker const* m) { l->make = *m; }
uint64_t dkImageLayoutGetSize(DkImageLayout const*) { return DK_MEMBLOCK_ALIGNMENT; }  // (memorinya dari potongan gambar)
uint32_t dkImageLayoutGetAlignment(DkImageLayout const*) { return DK_MEMBLOCK_ALIGNMENT; }

bool dkImageInitialize(DkImage* image, DkImageLayout const* l, DkMemBlock block, uint32_t) {
  const DkImageLayoutMaker& m = l->make;
  auto* o = new DkVkImage;
  o->format = FormatOf(m.format);
  o->aspect = !IsDepth(o->format) ? VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT)
            : VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT) | (HasStencil(o->format) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
  o->width = m.dimensions[0], o->height = m.dimensions[1], o->mips = m.mipLevels;
  o->layers = m.type == DkImageType_2DArray ? m.dimensions[2] : 1;
  block->images.push_back(o);
  image->object = o;
  if (m.flags & DkImageFlags_UsagePresent) {
    o->screen = true;  // gambarnya dari swapchain
    return true;
  }
  VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  ci.imageType = VK_IMAGE_TYPE_2D, ci.format = o->format, ci.extent = {o->width, o->height, 1};
  ci.mipLevels = o->mips, ci.arrayLayers = o->layers, ci.samples = VK_SAMPLE_COUNT_1_BIT;
  ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (m.flags & DkImageFlags_UsageRender)
    ci.usage |= IsDepth(o->format) ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  VkMemoryRequirements need;
  if (Check(vkCreateImage_(g.device, &ci, nullptr, &o->image), "vkCreateImage")) {
    vkGetImageMemoryRequirements_(g.device, o->image, &need);
    if (ImageMemory(*o, need) &&
        Check(vkBindImageMemory_(g.device, o->image, g.chunks[o->chunk].memory, o->at), "vkBindImageMemory"))
      return true;
    vkDestroyImage_(g.device, o->image, nullptr);
    o->image = VK_NULL_HANDLE;
  }
  Say(DkResult_Fail, "gambar %ux%u: memori GPU habis", o->width, o->height);
  return false;
}
void dkImageViewDefaults(DkImageView* v, DkImage const* image) {
  *v = DkImageView{};
  v->pImage = image;
  if (const DkVkImage* o = image->object) {
    v->mipLevelCount = uint8_t(o->mips), v->layerCount = uint16_t(o->layers);
    v->type = o->layers > 1 ? DkImageType_2DArray : DkImageType_2D;
  }
}
void dkImageDescriptorInitialize(DkImageDescriptor* d, DkImageView const* v, bool, bool) {
  d->view = reinterpret_cast<uint64_t>(ViewOf(*v, false));
  g.viewOwner[d->view] = v->pImage->object;
}

void dkSamplerDefaults(DkSampler* s) {
  *s = {DkFilter_Nearest, DkFilter_Nearest, DkMipFilter_None,
        {DkWrapMode_Repeat, DkWrapMode_Repeat, DkWrapMode_Repeat}, -1000, 1000, 0, 1};
}
void dkSamplerDescriptorInitialize(DkSamplerDescriptor* d, DkSampler const* s) {
  const std::string key(reinterpret_cast<const char*>(s), sizeof *s);
  auto [it, made] = g.samplers.try_emplace(key, VkSampler(VK_NULL_HANDLE));
  if (made) {
    static const VkSamplerAddressMode mode[3] = {VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
                                                 VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkSamplerCreateInfo ci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    ci.magFilter = VkFilter(s->magFilter), ci.minFilter = VkFilter(s->minFilter);
    ci.mipmapMode = s->mipFilter == DkMipFilter_Linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ci.addressModeU = mode[s->wrapMode[0]], ci.addressModeV = mode[s->wrapMode[1]], ci.addressModeW = mode[s->wrapMode[2]];
    ci.mipLodBias = std::clamp(s->lodBias, -g.limits.maxSamplerLodBias, g.limits.maxSamplerLodBias);
    ci.minLod = std::max(s->lodClampMin, 0.0f), ci.maxLod = std::max(s->lodClampMax, ci.minLod);
    // tanpa mip: tingkat 0 saja, tetapi pilihan kecil/besar tetap terjadi
    if (s->mipFilter == DkMipFilter_None) ci.minLod = 0, ci.maxLod = 0.25f;
    ci.anisotropyEnable = g.anisotropy && s->maxAnisotropy > 1;
    ci.maxAnisotropy = std::min(s->maxAnisotropy, g.limits.maxSamplerAnisotropy);
    Check(vkCreateSampler_(g.device, &ci, nullptr, &it->second), "vkCreateSampler");
  }
  d->sampler = reinterpret_cast<uint64_t>(it->second);
}

bool dkvkShaderCreate(DkShader* s, DkStage stage, const void* spirv, size_t size) {
  const VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, size,
                                    static_cast<const uint32_t*>(spirv)};
  auto* o = new DkVkShader;
  if (!Check(vkCreateShaderModule_(g.device, &ci, nullptr, &o->module), "vkCreateShaderModule")) {
    delete o;
    return false;
  }
  o->fragment = stage == DkStage_Fragment;
  o->hash = Fnv(spirv, size);
  s->object = o;
  return true;
}
void dkvkShaderDestroy(DkShader* s) {
  if (!s->object) return;
  vkDestroyShaderModule_(g.device, s->object->module, nullptr);
  delete s->object;
  s->object = nullptr;
}

// ==== layar

void dkSwapchainMakerDefaults(DkSwapchainMaker* m, DkDevice d, void* window, DkImage* const* images, uint32_t count) {
  *m = {d, window, images, count};
}
DkSwapchain dkSwapchainCreate(DkSwapchainMaker const* m) {
  const DkVkWindow& w = dkvkWindow();
  auto* s = new DkVkSwapchain;
  s->window = m->nativeWindow;
  s->images.assign(m->pImages, m->pImages + m->numImages);
  s->surface = reinterpret_cast<VkSurfaceKHR>(w.createSurface(g.instance, reinterpret_cast<void*>(w.gipa), s->window));
  VkBool32 can = VK_FALSE;
  if (s->surface) vkGetPhysicalDeviceSurfaceSupportKHR_(g.physical, g.family, s->surface, &can);
  if (!can) {
    Say(DkResult_Fail, "permukaan layar tidak bisa dipakai");
    delete s;
    return nullptr;
  }
  const VkSemaphoreCreateInfo ci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  s->acquired.resize(m->numImages + 2);
  for (VkSemaphore& v : s->acquired) Check(vkCreateSemaphore_(g.device, &ci, nullptr, &v), "vkCreateSemaphore");
  return s;
}
static void DropImages(DkSwapchain s) {
  for (DkImage* i : s->images) {
    Forget(i->object);
    i->object->image = VK_NULL_HANDLE;
    i->object->ready = false;
  }
}
void dkSwapchainDestroy(DkSwapchain s) {
  dkQueueWaitIdle(nullptr);
  DropImages(s);
  if (s->chain) vkDestroySwapchainKHR_(g.device, s->chain, nullptr);
  for (VkSemaphore v : s->acquired) vkDestroySemaphore_(g.device, v, nullptr);
  for (VkSemaphore v : s->done) vkDestroySemaphore_(g.device, v, nullptr);
  vkDestroySurfaceKHR_(g.instance, s->surface, nullptr);
  delete s;
}
void dkSwapchainSetCrop(DkSwapchain s, int32_t left, int32_t top, int32_t right, int32_t bottom) {
  const uint32_t w = uint32_t(right - left), h = uint32_t(bottom - top);
  if (w == s->width && h == s->height) return;
  s->width = w, s->height = h, s->stale = true;
}
static bool Rebuild(DkSwapchain s) {
  dkQueueWaitIdle(nullptr);
  DropImages(s);
  if (s->chain) vkDestroySwapchainKHR_(g.device, s->chain, nullptr);
  s->chain = VK_NULL_HANDLE;
  if (dkvkWindow().resize) dkvkWindow().resize(s->window, s->width, s->height);
  VkSurfaceCapabilitiesKHR caps;
  if (!Check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR_(g.physical, s->surface, &caps), "surface capabilities")) return false;
  uint32_t n = 0;
  vkGetPhysicalDeviceSurfaceFormatsKHR_(g.physical, s->surface, &n, nullptr);
  std::vector<VkSurfaceFormatKHR> formats(n);
  vkGetPhysicalDeviceSurfaceFormatsKHR_(g.physical, s->surface, &n, formats.data());
  if (formats.empty()) return Say(DkResult_Fail, "tidak ada format layar"), false;
  VkSurfaceFormatKHR format = formats[0];
  for (VkFormat f : {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM})  // (yang terakhir ditemukan yang dipakai)
    for (const auto& x : formats) if (x.format == f) format = x;
  VkExtent2D extent{s->width, s->height};
  if (caps.currentExtent.width != 0xFFFFFFFFu) extent = caps.currentExtent;
  extent.width = std::clamp(extent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
  extent.height = std::clamp(extent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
  VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
  ci.surface = s->surface, ci.minImageCount = std::max<uint32_t>(3, caps.minImageCount);
  if (caps.maxImageCount) ci.minImageCount = std::min(ci.minImageCount, caps.maxImageCount);
  ci.imageFormat = format.format, ci.imageColorSpace = format.colorSpace, ci.imageExtent = extent;
  ci.imageArrayLayers = 1;
  ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                  (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
  ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE, ci.preTransform = caps.currentTransform;
  ci.compositeAlpha = VkCompositeAlphaFlagBitsKHR(caps.supportedCompositeAlpha & (~caps.supportedCompositeAlpha + 1));
  if (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  ci.presentMode = VK_PRESENT_MODE_FIFO_KHR, ci.clipped = VK_TRUE;
  if (!Check(vkCreateSwapchainKHR_(g.device, &ci, nullptr, &s->chain), "vkCreateSwapchainKHR")) return false;
  vkGetSwapchainImagesKHR_(g.device, s->chain, &n, nullptr);
  std::vector<VkImage> images(n);
  vkGetSwapchainImagesKHR_(g.device, s->chain, &n, images.data());
  if (n > s->images.size()) return Say(DkResult_Fail, "swapchain memberi %u gambar", n), false;
  for (uint32_t i = 0; i < n; i++) {
    DkVkImage* o = s->images[i]->object;
    o->image = images[i], o->format = format.format, o->width = extent.width, o->height = extent.height;
    o->ready = false;
  }
  const VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  while (s->done.size() < n) {
    s->done.push_back(VK_NULL_HANDLE);
    Check(vkCreateSemaphore_(g.device, &si, nullptr, &s->done.back()), "vkCreateSemaphore");
  }
  s->format = format.format, s->stale = false;
  Say(DkResult_Success, "swapchain %ux%u x%u, format %d", extent.width, extent.height, n, int(format.format));
  return true;
}
int dkQueueAcquireImage(DkQueue, DkSwapchain s) {
  for (int attempt = 0; attempt < 8; attempt++) {
    if (s->stale && !Rebuild(s)) break;
    const VkSemaphore semaphore = s->acquired[s->next];
    const VkResult r = vkAcquireNextImageKHR_(g.device, s->chain, UINT64_MAX, semaphore, VK_NULL_HANDLE, &s->current);
    if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) {
      s->next = (s->next + 1) % uint32_t(s->acquired.size());
      g.waits.push_back(semaphore);
      s->images[s->current]->object->ready = false;  // (isi lama tidak dipakai)
      return int(s->current);
    }
    Check(r, "vkAcquireNextImageKHR");
    s->stale = true;
  }
  Say(DkResult_Fail, "layar tidak bisa dipakai");
  std::abort();
}
static void Potret(DkVkImage* o) {
  char path[sizeof dkvkPotret];
  for (size_t i = 0; i < sizeof path; i++) path[i] = dkvkPotret[i];
  dkvkPotret[0] = 0;
  DkMemBlockMaker m;
  dkMemBlockMakerDefaults(&m, nullptr, o->width * o->height * 4);
  m.flags = DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached;
  const DkMemBlock b = dkMemBlockCreate(&m);
  if (!b || !o->ready) return dkMemBlockDestroy(b);
  const VkCommandBuffer cmd = NewCommands();
  Barrier(cmd);
  const VkBufferImageCopy r{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {o->width, o->height, 1}};
  vkCmdCopyImageToBuffer_(cmd, o->image, VK_IMAGE_LAYOUT_GENERAL, b->buffer, 1, &r);
  Barrier(cmd);
  Check(vkEndCommandBuffer_(cmd), "vkEndCommandBuffer");
  g.queued.push_back(cmd);
  dkQueueWaitIdle(nullptr);
  if (FILE* f = std::fopen(path, "wb")) {
    std::fprintf(f, "P6\n%u %u\n255\n", o->width, o->height);
    const bool bgra = o->format == VK_FORMAT_B8G8R8A8_UNORM;
    std::vector<uint8_t> row(o->width * 3);
    for (uint32_t y = 0; y < o->height; y++) {
      const uint8_t* p = b->map + size_t(y) * o->width * 4;
      for (uint32_t x = 0; x < o->width; x++, p += 4) {
        row[x * 3] = p[bgra ? 2 : 0], row[x * 3 + 1] = p[1], row[x * 3 + 2] = p[bgra ? 0 : 2];
      }
      std::fwrite(row.data(), 1, row.size(), f);
    }
    std::fclose(f);
    Say(DkResult_Success, "potret %s", path);
  }
  dkMemBlockDestroy(b);
}
void dkQueuePresentImage(DkQueue, DkSwapchain s, int slot) {
  DkVkImage* o = s->images[slot]->object;
  if (dkvkPotret[0]) Potret(o);
  dkvkTampil = dkvkTampil + 1;
  const VkCommandBuffer cmd = NewCommands();
  Layout(cmd, o, o->ready ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
  o->ready = false;
  Check(vkEndCommandBuffer_(cmd), "vkEndCommandBuffer");
  g.queued.push_back(cmd);
  Submit(s->done[slot], VK_NULL_HANDLE);
  const uint32_t index = uint32_t(slot);
  VkPresentInfoKHR p{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
  p.waitSemaphoreCount = 1, p.pWaitSemaphores = &s->done[slot], p.swapchainCount = 1, p.pSwapchains = &s->chain;
  p.pImageIndices = &index;
  const VkResult r = vkQueuePresentKHR_(g.queue, &p);
  if (r == VK_ERROR_OUT_OF_DATE_KHR) s->stale = true;
  else if (r != VK_SUBOPTIMAL_KHR) Check(r, "vkQueuePresentKHR");
}

// ==== perintah

void dkCmdBufMakerDefaults(DkCmdBufMaker* m, DkDevice d) { *m = {d, nullptr, nullptr}; }
DkCmdBuf dkCmdBufCreate(DkCmdBufMaker const*) {
  g.commandBuffers.push_back(new DkVkCmdBuf);
  return g.commandBuffers.back();
}
void dkCmdBufDestroy(DkCmdBuf c) {
  std::erase(g.commandBuffers, c);
  delete c;
}
void dkCmdBufClear(DkCmdBuf) {}
DkCmdList dkCmdBufFinishList(DkCmdBuf c) {
  if (!c->cmd) return 0;
  Leave(c);
  Check(vkEndCommandBuffer_(c->cmd), "vkEndCommandBuffer");
  const DkCmdList list = reinterpret_cast<DkCmdList>(c->cmd);
  c->cmd = VK_NULL_HANDLE;
  return list;
}

void dkCmdBufBeginCaptureCmds(DkCmdBuf c, uint32_t* words, uint32_t max) { c->words = words, c->wordCount = 0, c->wordMax = max; }
uint32_t dkCmdBufEndCaptureCmds(DkCmdBuf c) {
  c->words = nullptr;
  return c->wordCount;
}
static bool Captured(DkCmdBuf c, uint32_t op, DkGpuAddr a) {
  if (!c->words) return false;
  if (c->wordCount + 3 <= c->wordMax) {
    c->words[c->wordCount++] = op;
    c->words[c->wordCount++] = uint32_t(a);
    c->words[c->wordCount++] = uint32_t(a >> 32);
  }
  return true;
}
void dkCmdBufReplayCmds(DkCmdBuf c, const uint32_t* w, uint32_t count) {
  for (uint32_t i = 0; i + 3 <= count; i += 3) {
    const DkGpuAddr a = uint64_t(w[i + 2]) << 32 | w[i + 1];
    if (w[i] == 1) dkCmdBufBindVtxBuffer(c, 0, a, 0); else dkCmdBufBindIdxBuffer(c, DkIdxFormat_Uint32, a);
  }
}
void dkCmdBufBarrier(DkCmdBuf c, DkBarrier b, uint32_t) { if (b != DkBarrier_None) c->barrier = true; }

void dkCmdBufBindRenderTargets(DkCmdBuf c, DkImageView const* const colors[], uint32_t count, DkImageView const* depth) {
  const auto target = [](DkImageView const* v) {
    DkVkCmdBuf::Target t;
    if (v && (t.view = ViewOf(*v, true)) != VK_NULL_HANDLE) {
      t.image = v->pImage->object;
      t.width = std::max(1u, t.image->width >> v->mipLevelOffset);
      t.height = std::max(1u, t.image->height >> v->mipLevelOffset);
    }
    return t;
  };
  const auto color = target(count ? colors[0] : nullptr), z = target(depth);
  if (color.view == c->color.view && z.view == c->depth.view) return;
  Leave(c);
  const auto format = [](const DkVkCmdBuf::Target& t) { return t.image ? t.image->format : VK_FORMAT_UNDEFINED; };
  if (format(color) != format(c->color) || format(z) != format(c->depth)) c->dirty |= DkVkCmdBuf::kPipeline;
  if (!z.view != !c->depth.view) c->dirty |= DkVkCmdBuf::kDepth;
  c->color = color, c->depth = z;
}
void dkCmdBufSetViewports(DkCmdBuf c, uint32_t, DkViewport const* v, uint32_t) {
  if (!std::memcmp(&c->viewport, v, sizeof *v)) return;
  c->viewport = *v, c->dirty |= DkVkCmdBuf::kViewport;
}
void dkCmdBufSetScissors(DkCmdBuf c, uint32_t, DkScissor const* s, uint32_t) {
  if (!std::memcmp(&c->scissor, s, sizeof *s)) return;
  c->scissor = *s, c->dirty |= DkVkCmdBuf::kScissor;
}
// bagian gunting yang ada di dalam sasaran; false bila kosong
static bool ClearArea(DkCmdBuf c, const DkVkCmdBuf::Target& t, VkClearRect* r) {
  const uint32_t x1 = std::min(c->scissor.x + c->scissor.width, t.width), y1 = std::min(c->scissor.y + c->scissor.height, t.height);
  if (x1 <= c->scissor.x || y1 <= c->scissor.y) return false;
  *r = {{{int32_t(c->scissor.x), int32_t(c->scissor.y)}, {x1 - c->scissor.x, y1 - c->scissor.y}}, 0, 1};
  return true;
}
void dkCmdBufClearColorFloat(DkCmdBuf c, uint32_t, uint32_t mask, float r, float green, float b, float a) {
  VkClearRect area;
  if (!dkvkLukis || !(mask & 15) || !c->color.view || !Enter(c) || !ClearArea(c, c->color, &area)) return;
  const float value[4] = {r, green, b, a};
  if ((mask & 15) == 15) {
    VkClearAttachment at{VK_IMAGE_ASPECT_COLOR_BIT, 0, {}};
    std::memcpy(at.clearValue.color.float32, value, sizeof value);
    vkCmdClearAttachments_(c->cmd, 1, &at, 1, &area);
    return;
  }
  // sebagian saluran saja: segitiga penuh dengan mask tulis
  Key key;
  key.vertex = g.clearVertex.hash, key.fragment = g.clearFragment.hash, key.kind = 2, key.clear = 1;
  key.color = c->color.image->format, key.depth = c->depth.view ? c->depth.image->format : 0;
  const auto attachment = BlendOf(0, DkBlendState{}, mask);
  if (!g.dynamicBlend) std::memcpy(key.blend, &attachment, sizeof key.blend);
  const VkPipeline p = PipelineFor(key, g.clearVertex, g.clearFragment, attachment);
  if (!p) return;
  const VkCommandBuffer cmd = c->cmd;
  vkCmdBindPipeline_(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
  const VkViewport v{0, 0, float(c->color.width), float(c->color.height), 0, 1};
  vkCmdSetViewport_(cmd, 0, 1, &v);
  vkCmdSetScissor_(cmd, 0, 1, &area.rect);
  vkCmdSetPrimitiveTopology_(cmd, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
  vkCmdSetCullMode_(cmd, VK_CULL_MODE_NONE);
  vkCmdSetFrontFace_(cmd, VK_FRONT_FACE_CLOCKWISE);
  vkCmdSetDepthTestEnable_(cmd, VK_FALSE);
  vkCmdSetDepthWriteEnable_(cmd, VK_FALSE);
  vkCmdSetDepthCompareOp_(cmd, VK_COMPARE_OP_ALWAYS);
  vkCmdSetLineWidth_(cmd, 1);
  if (g.dynamicBlend) {
    const VkColorBlendEquationEXT e{};
    vkCmdSetColorBlendEnable_(cmd, 0, 1, &attachment.blendEnable);
    vkCmdSetColorBlendEquation_(cmd, 0, 1, &e);
    vkCmdSetColorWriteMask_(cmd, 0, 1, &attachment.colorWriteMask);
  }
  const float point = 1;
  vkCmdPushConstants_(cmd, g.clearLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof point, &point);
  vkCmdPushConstants_(cmd, g.clearLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 16, sizeof value, value);
  vkCmdDraw_(cmd, 3, 1, 0, 0);
  c->dirty = DkVkCmdBuf::kAll;
  c->bound = VK_NULL_HANDLE;
  c->topology = VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;
}
void dkCmdBufClearDepthStencil(DkCmdBuf c, bool depth, float value, uint8_t stencilMask, uint8_t stencil) {
  VkClearRect area;
  if (!dkvkLukis || !c->depth.view || !Enter(c) || !ClearArea(c, c->depth, &area)) return;
  VkClearAttachment at{};
  if (depth) at.aspectMask |= VK_IMAGE_ASPECT_DEPTH_BIT;
  if (stencilMask && HasStencil(c->depth.image->format)) at.aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
  if (!at.aspectMask) return;
  if (c->color.view) {  // (tidak keluar dari daerah gambar pass)
    const uint32_t w = std::min(c->color.width, c->depth.width), h = std::min(c->color.height, c->depth.height);
    const uint32_t x = uint32_t(area.rect.offset.x), y = uint32_t(area.rect.offset.y);
    if (x >= w || y >= h) return;
    area.rect.extent = {std::min(area.rect.extent.width, w - x), std::min(area.rect.extent.height, h - y)};
  }
  at.clearValue.depthStencil = {std::clamp(value, 0.0f, 1.0f), stencil};
  vkCmdClearAttachments_(c->cmd, 1, &at, 1, &area);
}

void dkCmdBufBindShaders(DkCmdBuf c, uint32_t, DkShader const* const shaders[], uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    DkVkShader* s = shaders[i]->object;
    (s->fragment ? c->fragment : c->vertex) = s;
  }
  c->dirty |= DkVkCmdBuf::kPipeline;
}
void dkCmdBufBindUniformBuffer(DkCmdBuf c, DkStage stage, uint32_t, DkGpuAddr a, uint32_t size) {
  if (size > kUniformRange) Say(DkResult_Fail, "blok uniform %u byte lebih besar dari jendelanya", size);
  c->uniform[stage == DkStage_Vertex] = a, c->dirty |= DkVkCmdBuf::kUniform;
}
void dkCmdBufBindImageDescriptorSet(DkCmdBuf, DkGpuAddr a, uint32_t) {
  g.imageDescriptors = reinterpret_cast<const DkImageDescriptor*>(BlockOf(a)->map + uint32_t(a));
}
void dkCmdBufBindSamplerDescriptorSet(DkCmdBuf, DkGpuAddr a, uint32_t) {
  g.samplerDescriptors = reinterpret_cast<const DkSamplerDescriptor*>(BlockOf(a)->map + uint32_t(a));
}
void dkCmdBufBindTexture(DkCmdBuf c, DkStage, uint32_t id, DkResHandle handle) {
  if (id >= 8) return;
  const uint64_t view = g.imageDescriptors[handle & 0xFFFFF].view;
  c->textures[id] = {reinterpret_cast<VkSampler>(g.samplerDescriptors[handle >> 20].sampler),
                     reinterpret_cast<VkImageView>(view), VK_IMAGE_LAYOUT_GENERAL};
  c->textureImages[id] = view ? g.viewOwner[view] : nullptr;
  c->dirty |= DkVkCmdBuf::kTextures;
}
void dkCmdBufBindVtxAttribState(DkCmdBuf c, DkVtxAttribState const* a, uint32_t count) {
  if (count) std::copy(a, a + std::min(count, 16u), g.attribs), g.attribCount = std::min(count, 16u);
  if (c->attribs != (count != 0)) c->attribs = count != 0, c->dirty |= DkVkCmdBuf::kPipeline | DkVkCmdBuf::kVertex;
}
void dkCmdBufBindVtxBufferState(DkCmdBuf, DkVtxBufferState const* s, uint32_t count) { if (count) g.stride = s->stride; }
void dkCmdBufBindVtxBuffer(DkCmdBuf c, uint32_t, DkGpuAddr a, uint32_t) {
  if (Captured(c, 1, a) || c->vtx == a) return;
  c->vtx = a, c->dirty |= DkVkCmdBuf::kVertex;
}
void dkCmdBufBindIdxBuffer(DkCmdBuf c, DkIdxFormat, DkGpuAddr a) { if (!Captured(c, 2, a)) c->idx = a; }
void dkCmdBufBindRasterizerState(DkCmdBuf c, DkRasterizerState const* s) { c->raster = *s, c->dirty |= DkVkCmdBuf::kRaster; }
void dkCmdBufBindColorState(DkCmdBuf c, DkColorState const* s) {
  if (c->colorState.logicOp != s->logicOp) c->dirty |= DkVkCmdBuf::kPipeline;
  c->colorState = *s, c->dirty |= DkVkCmdBuf::kBlend;
}
void dkCmdBufBindColorWriteState(DkCmdBuf c, DkColorWriteState const* s) { c->writeState = *s, c->dirty |= DkVkCmdBuf::kBlend; }
void dkCmdBufBindBlendStates(DkCmdBuf c, uint32_t, DkBlendState const* s, uint32_t) { c->blend = *s, c->dirty |= DkVkCmdBuf::kBlend; }
void dkCmdBufBindDepthStencilState(DkCmdBuf c, DkDepthStencilState const* s) { c->depthState = *s, c->dirty |= DkVkCmdBuf::kDepth; }
void dkCmdBufSetLineWidth(DkCmdBuf c, float w) { if (c->line != w) c->line = w, c->dirty |= DkVkCmdBuf::kLine; }
void dkCmdBufSetPointSize(DkCmdBuf c, float w) { if (c->point != w) c->point = w, c->dirty |= DkVkCmdBuf::kPoint; }

void dkCmdBufDraw(DkCmdBuf c, DkPrimitive p, uint32_t vertices, uint32_t instances, uint32_t first, uint32_t firstInstance) {
  if (!vertices || !Prepare(c, p)) return;
  if (p != DkPrimitive_Quads) {
    vkCmdDraw_(c->cmd, vertices, instances, first, firstInstance);
    return;
  }
  BindIndices(c, dkMemBlockGetGpuAddr(g.quads));
  for (uint32_t done = 0, count = vertices / 4; done < count; done += kQuadIndices)
    vkCmdDrawIndexed_(c->cmd, std::min(count - done, kQuadIndices) * 6, instances, 0, int32_t(first + done * 4), firstInstance);
}
void dkCmdBufDrawIndexed(DkCmdBuf c, DkPrimitive p, uint32_t indices, uint32_t instances, uint32_t first, int32_t vertexOffset,
                         uint32_t firstInstance) {
  if (!indices || !c->idx || !Prepare(c, p)) return;
  if (p == DkPrimitive_Quads) {
    static bool said = false;
    if (!said) said = true, Say(DkResult_Fail, "segi empat berindeks tidak didukung");
    return;
  }
  BindIndices(c, c->idx);
  vkCmdDrawIndexed_(c->cmd, indices, instances, first, vertexOffset, firstInstance);
}

// ---- salinan

void dkCmdBufCopyBuffer(DkCmdBuf c, DkGpuAddr from, DkGpuAddr to, uint32_t size) {
  const VkBufferCopy r{uint32_t(from), uint32_t(to), size};
  vkCmdCopyBuffer_(Outside(c), BlockOf(from)->buffer, BlockOf(to)->buffer, 1, &r);
}
static uint32_t TexelBytes(VkFormat f) {
  return f == VK_FORMAT_R8_UNORM ? 1 : f == VK_FORMAT_R8G8_UNORM || f == VK_FORMAT_D16_UNORM ? 2 : f == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4;
}
static VkBufferImageCopy Region(DkCopyBuf const* b, DkImageView const* v, DkImageRect const* r, const DkVkImage& o) {
  VkBufferImageCopy c{};
  c.bufferOffset = uint32_t(b->addr);
  c.bufferRowLength = b->rowLength / TexelBytes(o.format);
  c.bufferImageHeight = 0;
  c.imageSubresource = {o.aspect & VK_IMAGE_ASPECT_DEPTH_BIT ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT) : o.aspect,
                        v->mipLevelOffset, v->layerOffset + r->z, 1};
  c.imageOffset = {int32_t(r->x), int32_t(r->y), 0};
  c.imageExtent = {r->width, r->height, 1};
  return c;
}
void dkCmdBufCopyBufferToImage(DkCmdBuf c, DkCopyBuf const* from, DkImageView const* to, DkImageRect const* r, uint32_t) {
  DkVkImage* o = to->pImage->object;
  if (!o || !o->image) return;
  Use(c, o);
  const VkBufferImageCopy region = Region(from, to, r, *o);
  vkCmdCopyBufferToImage_(Outside(c), BlockOf(from->addr)->buffer, o->image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
}
void dkCmdBufCopyImageToBuffer(DkCmdBuf c, DkImageView const* from, DkImageRect const* r, DkCopyBuf const* to, uint32_t) {
  DkVkImage* o = from->pImage->object;
  if (!o || !o->image) return;
  Use(c, o);
  const VkBufferImageCopy region = Region(to, from, r, *o);
  vkCmdCopyImageToBuffer_(Outside(c), o->image, VK_IMAGE_LAYOUT_GENERAL, BlockOf(to->addr)->buffer, 1, &region);
}
void dkCmdBufCopyImage(DkCmdBuf c, DkImageView const* from, DkImageRect const* a, DkImageView const* to, DkImageRect const* b,
                       uint32_t) {
  dkCmdBufBlitImage(c, from, a, to, b, DkBlitFlag_FilterNearest, 0);
}
void dkCmdBufBlitImage(DkCmdBuf c, DkImageView const* from, DkImageRect const* a, DkImageView const* to, DkImageRect const* b,
                       uint32_t flags, uint32_t) {
  DkVkImage *s = from->pImage->object, *d = to->pImage->object;
  if (!dkvkLukis || !s || !d || !s->image || !d->image) return;
  Use(c, s);
  Use(c, d);
  const VkImageSubresourceLayers sl{s->aspect, from->mipLevelOffset, from->layerOffset + a->z, 1};
  const VkImageSubresourceLayers dl{d->aspect, to->mipLevelOffset, to->layerOffset + b->z, 1};
  if (a->width == b->width && a->height == b->height && s->format == d->format) {
    const VkImageCopy r{sl, {int32_t(a->x), int32_t(a->y), 0}, dl, {int32_t(b->x), int32_t(b->y), 0}, {a->width, a->height, 1}};
    vkCmdCopyImage_(Outside(c), s->image, VK_IMAGE_LAYOUT_GENERAL, d->image, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    return;
  }
  const VkImageBlit r{sl, {{int32_t(a->x), int32_t(a->y), 0}, {int32_t(a->x + a->width), int32_t(a->y + a->height), 1}},
                      dl, {{int32_t(b->x), int32_t(b->y), 0}, {int32_t(b->x + b->width), int32_t(b->y + b->height), 1}}};
  vkCmdBlitImage_(Outside(c), s->image, VK_IMAGE_LAYOUT_GENERAL, d->image, VK_IMAGE_LAYOUT_GENERAL, 1, &r,
                  (flags & DkBlitFlag_FilterLinear) && !IsDepth(s->format) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
}
