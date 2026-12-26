// Lapisan GPU di atas Vulkan (MesaBO2/NVK): bagian API perintah grafis yang dipakai renderer GX libdol-nx
// (src/platform/gpu/dk_*.cpp), dengan nama dan arti yang sama. deko3d dan UAM tidak ditautkan lagi.
#pragma once

#include <cstddef>
#include <cstdint>

struct DkVkDevice; struct DkVkQueue; struct DkVkCmdBuf; struct DkVkMemBlock; struct DkVkImage; struct DkVkSampler;
struct DkVkSwapchain; struct DkVkShader;
typedef DkVkDevice* DkDevice;
typedef DkVkQueue* DkQueue;
typedef DkVkCmdBuf* DkCmdBuf;
typedef DkVkMemBlock* DkMemBlock;
typedef DkVkSwapchain* DkSwapchain;
typedef uint64_t DkGpuAddr;    // (nomor blok << 32) | letak
typedef uint64_t DkCmdList;
typedef uint32_t DkResHandle;  // sampler << 20 | gambar

constexpr uint32_t DK_MEMBLOCK_ALIGNMENT = 0x1000, DK_CMDMEM_ALIGNMENT = 4, DK_UNIFORM_BUF_ALIGNMENT = 0x100;

enum DkResult { DkResult_Success, DkResult_Fail };
typedef void (*DkDebugFunc)(void*, const char* context, DkResult, const char* message);

enum : uint32_t { DkDeviceFlags_DepthZeroToOne = 1, DkDeviceFlags_OriginUpperLeft = 2 };
struct DkDeviceMaker { DkDebugFunc cbDebug; uint32_t flags; };
enum : uint32_t { DkQueueFlags_Graphics = 1, DkQueueFlags_Compute = 2 };
struct DkQueueMaker { DkDevice device; uint32_t flags, commandMemorySize, flushThreshold; };
struct DkCmdBufMaker { DkDevice device; void* userData; void (*cbAddMem)(void*, DkCmdBuf, size_t); };

enum : uint32_t {
  DkMemBlockFlags_CpuUncached = 1, DkMemBlockFlags_CpuCached = 2, DkMemBlockFlags_GpuCached = 4,
  DkMemBlockFlags_Image = 8,
};
struct DkMemBlockMaker { DkDevice device; uint32_t size, flags; };

struct DkFence { uint64_t serial = 0; };

enum DkImageFormat {
  DkImageFormat_None, DkImageFormat_R8_Unorm, DkImageFormat_RG8_Unorm, DkImageFormat_RGBA8_Unorm,
  DkImageFormat_RGBA16_Float, DkImageFormat_Z16, DkImageFormat_Z24S8, DkImageFormat_ZF32,
};
enum DkImageType { DkImageType_2D, DkImageType_2DArray };
enum : uint32_t {
  DkImageFlags_UsageRender = 1, DkImageFlags_UsageLoadStore = 2, DkImageFlags_UsagePresent = 4,
  DkImageFlags_Usage2DEngine = 8, DkImageFlags_HwCompression = 16,
};
struct DkImageLayoutMaker {
  DkDevice device; uint32_t flags; DkImageType type; DkImageFormat format; uint32_t dimensions[3]; uint32_t mipLevels;
};
struct DkImageLayout { DkImageLayoutMaker make; };
struct DkImage { DkVkImage* object = nullptr; };
struct DkImageView {
  DkImage const* pImage = nullptr;
  DkImageType type = DkImageType_2D;
  DkImageFormat format = DkImageFormat_None;
  uint8_t mipLevelOffset = 0, mipLevelCount = 0;
  uint16_t layerOffset = 0, layerCount = 0;
};
struct DkImageRect { uint32_t x, y, z, width, height, depth; };
struct DkCopyBuf { DkGpuAddr addr; uint32_t rowLength, imageHeight; };
enum : uint32_t { DkBlitFlag_FilterNearest = 0, DkBlitFlag_FilterLinear = 1 };

enum DkFilter { DkFilter_Nearest, DkFilter_Linear };
enum DkMipFilter { DkMipFilter_None, DkMipFilter_Nearest, DkMipFilter_Linear };
enum DkWrapMode { DkWrapMode_Repeat, DkWrapMode_MirroredRepeat, DkWrapMode_ClampToEdge };
struct DkSampler {
  DkFilter minFilter, magFilter; DkMipFilter mipFilter; DkWrapMode wrapMode[3];
  float lodClampMin, lodClampMax, lodBias, maxAnisotropy;
};
struct DkImageDescriptor { uint64_t view; };
struct DkSamplerDescriptor { uint64_t sampler; };

struct DkShader { DkVkShader* object = nullptr; };
enum DkStage { DkStage_Vertex, DkStage_Fragment };
enum : uint32_t { DkStageFlag_GraphicsMask = 0x1F };

struct DkViewport { float x, y, width, height, near, far; };
struct DkScissor { uint32_t x, y, width, height; };

enum DkPrimitive {
  DkPrimitive_Points, DkPrimitive_Lines, DkPrimitive_LineStrip, DkPrimitive_Triangles, DkPrimitive_TriangleStrip,
  DkPrimitive_TriangleFan, DkPrimitive_Quads,
};
enum DkFace { DkFace_None, DkFace_Front, DkFace_Back, DkFace_FrontAndBack };  // = VkCullModeFlagBits
enum DkFrontFace { DkFrontFace_CW, DkFrontFace_CCW };
struct DkRasterizerState { DkFace cullMode; DkFrontFace frontFace; };
typedef uint32_t DkLogicOp;    // urutan GX = VkLogicOp
constexpr DkLogicOp DkLogicOp_Copy = 3;
typedef uint32_t DkCompareOp;  // VkCompareOp + 1
constexpr DkCompareOp DkCompareOp_Less = 2;
enum : uint32_t { DkColorMask_RGB = 7, DkColorMask_A = 8, DkColorMask_RGBA = 15 };  // = VkColorComponentFlagBits
struct DkColorState { uint32_t blendEnableMask; DkLogicOp logicOp; };
struct DkColorWriteState { uint32_t masks; };
enum DkBlendOp { DkBlendOp_Add, DkBlendOp_Sub, DkBlendOp_RevSub };  // = VkBlendOp
enum DkBlendFactor {  // = VkBlendFactor
  DkBlendFactor_Zero, DkBlendFactor_One, DkBlendFactor_SrcColor, DkBlendFactor_InvSrcColor, DkBlendFactor_DstColor,
  DkBlendFactor_InvDstColor, DkBlendFactor_SrcAlpha, DkBlendFactor_InvSrcAlpha, DkBlendFactor_DstAlpha,
  DkBlendFactor_InvDstAlpha,
};
struct DkBlendState {
  DkBlendOp colorBlendOp; DkBlendFactor srcColorBlendFactor, dstColorBlendFactor;
  DkBlendOp alphaBlendOp; DkBlendFactor srcAlphaBlendFactor, dstAlphaBlendFactor;
};
struct DkDepthStencilState { bool depthTestEnable, depthWriteEnable, stencilTestEnable; DkCompareOp depthCompareOp; };

enum DkVtxAttribSize { DkVtxAttribSize_1x32 = 1, DkVtxAttribSize_2x32, DkVtxAttribSize_3x32, DkVtxAttribSize_4x32 };
enum DkVtxAttribType { DkVtxAttribType_Float };
struct DkVtxAttribState { uint32_t bufferId, isFixed, offset; DkVtxAttribSize size; DkVtxAttribType type; uint32_t isBgra; };
struct DkVtxBufferState { uint32_t stride, divisor; };
enum DkIdxFormat { DkIdxFormat_Uint32 };

enum DkBarrier { DkBarrier_None, DkBarrier_Tiles, DkBarrier_Fragments, DkBarrier_Primitives, DkBarrier_Full };
enum : uint32_t {
  DkInvalidateFlags_Image = 1, DkInvalidateFlags_Shader = 2, DkInvalidateFlags_Descriptors = 4,
  DkInvalidateFlags_L2Cache = 16,
};
enum DkCounter {
  DkCounter_ClipperInputPrimitives, DkCounter_ClipperOutputPrimitives, DkCounter_FragmentShaderInvocations,
  DkCounter_SamplesPassed,
};
struct DkSwapchainMaker { DkDevice device; void* nativeWindow; DkImage* const* pImages; uint32_t numImages; };

// ---- perangkat, antrean, memori
void dkDeviceMakerDefaults(DkDeviceMaker*);
DkDevice dkDeviceCreate(DkDeviceMaker const*);
void dkDeviceDestroy(DkDevice);
void dkQueueMakerDefaults(DkQueueMaker*, DkDevice);
DkQueue dkQueueCreate(DkQueueMaker const*);
void dkQueueDestroy(DkQueue);
void dkQueueWaitIdle(DkQueue);
void dkQueueSubmitCommands(DkQueue, DkCmdList);
void dkQueueFlush(DkQueue);
void dkQueueSignalFence(DkQueue, DkFence*, bool flush);
DkResult dkFenceWait(DkFence*, int64_t timeout);
void dkMemBlockMakerDefaults(DkMemBlockMaker*, DkDevice, uint32_t size);
DkMemBlock dkMemBlockCreate(DkMemBlockMaker const*);
void dkMemBlockDestroy(DkMemBlock);
void* dkMemBlockGetCpuAddr(DkMemBlock);
DkGpuAddr dkMemBlockGetGpuAddr(DkMemBlock);

// ---- gambar, sampler, shader
void dkImageLayoutMakerDefaults(DkImageLayoutMaker*, DkDevice);
void dkImageLayoutInitialize(DkImageLayout*, DkImageLayoutMaker const*);
uint64_t dkImageLayoutGetSize(DkImageLayout const*);
uint32_t dkImageLayoutGetAlignment(DkImageLayout const*);
bool dkImageInitialize(DkImage*, DkImageLayout const*, DkMemBlock, uint32_t offset);  // false: memori GPU habis
void dkImageViewDefaults(DkImageView*, DkImage const*);
void dkImageDescriptorInitialize(DkImageDescriptor*, DkImageView const*, bool, bool);
void dkSamplerDefaults(DkSampler*);
void dkSamplerDescriptorInitialize(DkSamplerDescriptor*, DkSampler const*);
inline DkResHandle dkMakeTextureHandle(uint32_t image, uint32_t sampler) { return image | sampler << 20; }
bool dkvkShaderCreate(DkShader*, DkStage, const void* spirv, size_t size);
void dkvkShaderDestroy(DkShader*);

// ---- layar
void dkSwapchainMakerDefaults(DkSwapchainMaker*, DkDevice, void* window, DkImage* const* images, uint32_t count);
DkSwapchain dkSwapchainCreate(DkSwapchainMaker const*);
void dkSwapchainDestroy(DkSwapchain);
void dkSwapchainSetCrop(DkSwapchain, int32_t left, int32_t top, int32_t right, int32_t bottom);
int dkQueueAcquireImage(DkQueue, DkSwapchain);
void dkQueuePresentImage(DkQueue, DkSwapchain, int slot);

// ---- perintah
void dkCmdBufMakerDefaults(DkCmdBufMaker*, DkDevice);
DkCmdBuf dkCmdBufCreate(DkCmdBufMaker const*);
void dkCmdBufDestroy(DkCmdBuf);
void dkCmdBufClear(DkCmdBuf);
DkCmdList dkCmdBufFinishList(DkCmdBuf);
void dkCmdBufBeginCaptureCmds(DkCmdBuf, uint32_t* words, uint32_t max);
uint32_t dkCmdBufEndCaptureCmds(DkCmdBuf);
void dkCmdBufReplayCmds(DkCmdBuf, const uint32_t* words, uint32_t count);
void dkCmdBufBarrier(DkCmdBuf, DkBarrier, uint32_t invalidate);
void dkCmdBufBindRenderTargets(DkCmdBuf, DkImageView const* const colors[], uint32_t count, DkImageView const* depth);
void dkCmdBufSetViewports(DkCmdBuf, uint32_t first, DkViewport const*, uint32_t count);
void dkCmdBufSetScissors(DkCmdBuf, uint32_t first, DkScissor const*, uint32_t count);
void dkCmdBufClearColorFloat(DkCmdBuf, uint32_t target, uint32_t mask, float r, float g, float b, float a);
void dkCmdBufClearDepthStencil(DkCmdBuf, bool depth, float value, uint8_t stencilMask, uint8_t stencil);
void dkCmdBufBindShaders(DkCmdBuf, uint32_t stages, DkShader const* const shaders[], uint32_t count);
void dkCmdBufBindUniformBuffer(DkCmdBuf, DkStage, uint32_t id, DkGpuAddr, uint32_t size);
void dkCmdBufBindTexture(DkCmdBuf, DkStage, uint32_t id, DkResHandle);
void dkCmdBufBindImageDescriptorSet(DkCmdBuf, DkGpuAddr, uint32_t count);
void dkCmdBufBindSamplerDescriptorSet(DkCmdBuf, DkGpuAddr, uint32_t count);
void dkCmdBufBindVtxAttribState(DkCmdBuf, DkVtxAttribState const*, uint32_t count);
void dkCmdBufBindVtxBufferState(DkCmdBuf, DkVtxBufferState const*, uint32_t count);
void dkCmdBufBindVtxBuffer(DkCmdBuf, uint32_t id, DkGpuAddr, uint32_t size);
void dkCmdBufBindIdxBuffer(DkCmdBuf, DkIdxFormat, DkGpuAddr);
void dkCmdBufBindRasterizerState(DkCmdBuf, DkRasterizerState const*);
void dkCmdBufBindColorState(DkCmdBuf, DkColorState const*);
void dkCmdBufBindColorWriteState(DkCmdBuf, DkColorWriteState const*);
void dkCmdBufBindBlendStates(DkCmdBuf, uint32_t first, DkBlendState const*, uint32_t count);
void dkCmdBufBindDepthStencilState(DkCmdBuf, DkDepthStencilState const*);
void dkCmdBufSetLineWidth(DkCmdBuf, float);
void dkCmdBufSetPointSize(DkCmdBuf, float);
void dkCmdBufDraw(DkCmdBuf, DkPrimitive, uint32_t vertices, uint32_t instances, uint32_t first, uint32_t firstInstance);
void dkCmdBufDrawIndexed(DkCmdBuf, DkPrimitive, uint32_t indices, uint32_t instances, uint32_t first, int32_t vertexOffset,
                         uint32_t firstInstance);
void dkCmdBufCopyBuffer(DkCmdBuf, DkGpuAddr from, DkGpuAddr to, uint32_t size);
void dkCmdBufCopyBufferToImage(DkCmdBuf, DkCopyBuf const*, DkImageView const*, DkImageRect const*, uint32_t flags);
void dkCmdBufCopyImageToBuffer(DkCmdBuf, DkImageView const*, DkImageRect const*, DkCopyBuf const*, uint32_t flags);
void dkCmdBufCopyImage(DkCmdBuf, DkImageView const*, DkImageRect const*, DkImageView const*, DkImageRect const*, uint32_t);
void dkCmdBufBlitImage(DkCmdBuf, DkImageView const*, DkImageRect const*, DkImageView const*, DkImageRect const*,
                       uint32_t flags, uint32_t factor);
inline bool dkQueueIsInErrorState(DkQueue) { return false; }  // (kesalahan antrean menghentikan dkFenceWait)
inline void dkCmdBufReportCounter(DkCmdBuf, DkCounter, DkGpuAddr) {}

inline void dkRasterizerStateDefaults(DkRasterizerState* s) { *s = {DkFace_Back, DkFrontFace_CCW}; }
inline void dkColorStateDefaults(DkColorState* s) { *s = {0, DkLogicOp_Copy}; }
inline void dkColorStateSetBlendEnable(DkColorState* s, uint32_t id, bool on) {
  s->blendEnableMask = (s->blendEnableMask & ~(1u << id)) | (on ? 1u << id : 0u);
}
inline void dkColorWriteStateDefaults(DkColorWriteState* s) { s->masks = ~0u; }
inline void dkColorWriteStateSetMask(DkColorWriteState* s, uint32_t id, uint32_t mask) {
  s->masks = (s->masks & ~(15u << id * 4)) | mask << id * 4;
}
inline void dkBlendStateDefaults(DkBlendState* s) {
  *s = {DkBlendOp_Add, DkBlendFactor_SrcAlpha, DkBlendFactor_InvSrcAlpha, DkBlendOp_Add, DkBlendFactor_One,
        DkBlendFactor_Zero};
}
inline void dkDepthStencilStateDefaults(DkDepthStencilState* s) { *s = {true, true, false, DkCompareOp_Less}; }

// GLSL (gaya renderer: layout (binding = N)) menjadi SPIR-V; kosong bila gagal
bool dkvkCompileGlsl(bool fragment, const char* glsl, const uint32_t** words, size_t* size);  // *words: free()

// ---- jendela dan catatan, disediakan pemakai lapisan ini
struct DkVkWindow {
  // ekstensi instance dan pembuatan permukaan (VkInstance, PFN_vkGetInstanceProcAddr) -> VkSurfaceKHR
  const char* surfaceExtension;
  uint64_t (*createSurface)(void* instance, void* gipa, void* window);
  void* (*gipa)(void* instance, const char* name);
  void (*resize)(void* window, uint32_t width, uint32_t height);  // sebelum swapchain dibuat; boleh null
  const char* cachePath;  // folder; cache pipeline di sini; null = tidak disimpan
};
const DkVkWindow& dkvkWindow();
