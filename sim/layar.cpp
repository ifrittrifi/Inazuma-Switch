// Layar tiruan untuk simulasi: frame game digambar gpu.cpp di driver Vulkan perangkat lunak, disimpan sebagai PPM.
#include "layar.h"
#include "gpu.h"
#include "host.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>

namespace {
VkDevice dev;
VkQueue antre;
VkImage target;
VkBuffer out;
uint8_t *map;
VkCommandBuffer cmd;
unsigned slot;
bool siap;
const VkExtent2D ext{1280, 720};
#define D(n) PFN_##n n##_;
D(vkBeginCommandBuffer) D(vkEndCommandBuffer) D(vkQueueSubmit) D(vkQueueWaitIdle) D(vkCmdPipelineBarrier) D(vkCmdCopyImageToBuffer)
#undef D
}

bool layar_init(int skala) {
    void *lib = dlopen("libvulkan.so.1", RTLD_NOW);
    if (!lib) { host_log("[layar] tidak ada libvulkan"); return false; }
    auto gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
    VkInstance inst = VK_NULL_HANDLE;
#define I(n) auto n = (PFN_##n)gipa(inst, #n);
#define CHECK(x) do { VkResult r = (x); if (r) { host_log("[layar] vk %d baris %d", r, __LINE__); return false; } } while (0)
    I(vkCreateInstance)
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ic{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ic.pApplicationInfo = &app;
    CHECK(vkCreateInstance(&ic, nullptr, &inst));
    I(vkEnumeratePhysicalDevices) I(vkCreateDevice) I(vkGetDeviceProcAddr) I(vkGetPhysicalDeviceMemoryProperties)
    uint32_t n = 1; VkPhysicalDevice pd = VK_NULL_HANDLE;
    vkEnumeratePhysicalDevices(inst, &n, &pd);
    if (!pd) { host_log("[layar] tidak ada GPU"); return false; }
    float pr = 1; VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qi.queueCount = 1; qi.pQueuePriorities = &pr;
    VkPhysicalDeviceFeatures fitur{}; fitur.textureCompressionBC = fitur.dualSrcBlend = VK_TRUE;
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; dc.queueCreateInfoCount = 1; dc.pQueueCreateInfos = &qi; dc.pEnabledFeatures = &fitur;
    CHECK(vkCreateDevice(pd, &dc, nullptr, &dev));
#define L(n) n##_ = (PFN_##n)vkGetDeviceProcAddr(dev, #n);
#define F(n) auto n = (PFN_##n)vkGetDeviceProcAddr(dev, #n);
    L(vkBeginCommandBuffer) L(vkEndCommandBuffer) L(vkQueueSubmit) L(vkQueueWaitIdle) L(vkCmdPipelineBarrier) L(vkCmdCopyImageToBuffer)
    F(vkGetDeviceQueue) F(vkCreateCommandPool) F(vkAllocateCommandBuffers) F(vkCreateImage) F(vkGetImageMemoryRequirements) F(vkAllocateMemory)
    F(vkBindImageMemory) F(vkCreateBuffer) F(vkGetBufferMemoryRequirements) F(vkBindBufferMemory) F(vkMapMemory)
    if (!gpu_init({inst, pd, dev, gipa, vkGetDeviceProcAddr}, skala, getenv("SIM_DIR") ? (std::string(getenv("SIM_DIR")) + "/shaders").c_str() : nullptr)) return false;
    VkImageCreateInfo im{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; im.imageType = VK_IMAGE_TYPE_2D; im.format = VK_FORMAT_R8G8B8A8_UNORM;
    im.extent = {ext.width, ext.height, 1}; im.mipLevels = 1; im.arrayLayers = 1; im.samples = VK_SAMPLE_COUNT_1_BIT;
    im.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    CHECK(vkCreateImage(dev, &im, nullptr, &target));
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    auto type = [&](uint32_t bits, VkMemoryPropertyFlags w) { for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits >> i & 1) && (mp.memoryTypes[i].propertyFlags & w) == w) return i; return 0u; };
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, target, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, mr.size, type(mr.memoryTypeBits, 0)};
    VkDeviceMemory m1, m2; CHECK(vkAllocateMemory(dev, &ai, nullptr, &m1)); vkBindImageMemory(dev, target, m1, 0);
    VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bc.size = ext.width * ext.height * 4; bc.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    CHECK(vkCreateBuffer(dev, &bc, nullptr, &out)); vkGetBufferMemoryRequirements(dev, out, &mr);
    ai.allocationSize = mr.size; ai.memoryTypeIndex = type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkAllocateMemory(dev, &ai, nullptr, &m2)); vkBindBufferMemory(dev, out, m2, 0); vkMapMemory(dev, m2, 0, VK_WHOLE_SIZE, 0, (void **)&map);
    vkGetDeviceQueue(dev, 0, 0, &antre);
    VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pc.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    VkCommandPool pool; CHECK(vkCreateCommandPool(dev, &pc, nullptr, &pool));
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    CHECK(vkAllocateCommandBuffers(dev, &ca, &cmd));
    return siap = true;
}

bool layar_gambar(const GxFrame *fr, const char *simpan) {
    if (!siap) return false;
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; vkBeginCommandBuffer_(cmd, &bi);
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.image = target;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    b.dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier_(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    const bool ok = gpu_record(cmd, slot, target, ext, fr);
    slot = (slot + 1) % GPU_SLOTS;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    vkCmdPipelineBarrier_(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    VkBufferImageCopy rg{}; rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; rg.imageExtent = {ext.width, ext.height, 1};
    if (simpan && ok) vkCmdCopyImageToBuffer_(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, out, 1, &rg);
    vkEndCommandBuffer_(cmd);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
    vkQueueSubmit_(antre, 1, &si, VK_NULL_HANDLE);
    vkQueueWaitIdle_(antre);
    if (!simpan || !ok) return ok;
    FILE *f = fopen(simpan, "wb");
    if (!f) return false;
    fprintf(f, "P6 %u %u 255\n", ext.width, ext.height);
    std::vector<uint8_t> px(ext.width * ext.height * 3);
    for (uint32_t i = 0; i < ext.width * ext.height; i++) for (int k = 0; k < 3; k++) px[i * 3 + k] = map[i * 4 + k];
    fwrite(px.data(), 1, px.size(), f);
    fclose(f);
    return true;
}
