// Perender Vulkan untuk daftar perintah dari gx.cpp. Tidak bergantung pada Switch: device diberikan dari luar.
#pragma once
#include <vulkan/vulkan.h>
#include "gx_frame.h"

#define GPU_SLOTS 3                 // frame yang boleh masih dikerjakan GPU bersamaan
struct GpuDevice {
    VkInstance instance;
    VkPhysicalDevice physical;
    VkDevice device;
    PFN_vkGetInstanceProcAddr gipa;
    PFN_vkGetDeviceProcAddr gdpa;
    // penjaga kompiler shader (boleh kosong): pipeline yang pernah mematikan driver dilewati
    int (*terblokir)(const char *kunci);
    void (*mulai)(const char *kunci);
    void (*selesai)(void);
};
bool gpu_init(const GpuDevice &d, int skala, const char *berkas_cache);
// Rekam satu frame ke `cmd`; `frame` null = tampilkan ulang gambar terakhir.
// `target` (layar) harus sudah bertata letak TRANSFER_DST_OPTIMAL. false = belum ada gambar.
bool gpu_record(VkCommandBuffer cmd, unsigned slot, VkImage target, VkExtent2D ext, bool lebar, const GxFrame *frame);
void gpu_simpan_cache();
