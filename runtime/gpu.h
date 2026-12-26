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
};
bool gpu_init(const GpuDevice &d, int skala, const char *folder_shader);
// Rekam satu frame ke `cmd`; `frame` null = tampilkan ulang gambar terakhir.
// `target` (layar) harus sudah bertata letak TRANSFER_DST_OPTIMAL. false = belum ada gambar.
bool gpu_record(VkCommandBuffer cmd, unsigned slot, VkImage target, VkExtent2D ext, const GxFrame *frame);
// Dipanggil dari thread sendiri: siapkan shader yang pernah dipakai (daftar bawaan + folder shader), lalu simpan yang baru.
void gpu_siapkan_shader(const char *bawaan);
void gpu_simpan_shader();
void gpu_catat_shader(const GxFrame &f);        // hanya siapkan shadernya, tanpa menggambar (simulasi)
