// Sisi konsol lapisan Vulkan: driver NVK statis dari MesaBO2-Switch dan jendela libnx.
// Tiga fungsi extern "C" di bawah diganti sim/pcrun.cpp saat simulasi (driver perangkat lunak di server).
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include "dkvk.h"
#include "switch_layout.h"

#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_vi.h>

#include <switch.h>
#include <sys/stat.h>

#include <cstdlib>

extern "C" PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance, const char*);

extern "C" __attribute__((noinline, used)) void* dkvkAmbilFungsi(void* instance, const char* name) {
  return reinterpret_cast<void*>(vkGetInstanceProcAddr(static_cast<VkInstance>(instance), name));
}

extern "C" __attribute__((noinline, used)) uint64_t dkvkBuatPermukaan(void* instance, void*, void* window) {
  const auto create = reinterpret_cast<PFN_vkCreateViSurfaceNN>(dkvkAmbilFungsi(instance, "vkCreateViSurfaceNN"));
  if (!create) return 0;
  VkViSurfaceCreateInfoNN ci{};
  ci.sType = VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN;
  ci.window = window;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  return create(static_cast<VkInstance>(instance), &ci, nullptr, &surface) == VK_SUCCESS ? reinterpret_cast<uint64_t>(surface) : 0;
}

extern "C" __attribute__((noinline, used)) const char* dkvkEkstensiPermukaan() { return "VK_NN_vi_surface"; }

namespace {
void Ukuran(void* window, uint32_t width, uint32_t height) {
  nwindowSetDimensions(static_cast<NWindow*>(window), width, height);
}
}  // namespace

const DkVkWindow& dkvkWindow() {
  static const DkVkWindow window = [] {
    setenv("NVK_I_WANT_A_BROKEN_VULKAN_DRIVER", "1", 0);
    // (cache shader bawaan Mesa mati: pipeline disimpan sendiri di bawah)
    setenv("MESA_SHADER_CACHE_DISABLE", "true", 0);
    mkdir(WIINX_GAME_PATH("cache"), 0777);
    return DkVkWindow{dkvkEkstensiPermukaan(), dkvkBuatPermukaan, dkvkAmbilFungsi, Ukuran, WIINX_GAME_PATH("cache")};
  }();
  return window;
}
