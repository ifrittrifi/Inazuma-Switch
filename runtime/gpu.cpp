// Renderer Vulkan: perintah GX digambar ke EFB (640x528 dikali skala), disalin ke tekstur bila diminta game,
// lalu gambar layar (XFB) dibentangkan ke layar Switch.
#include "gpu.h"
#include "host.h"
#include "shader_gx.h"
#include "shaders.h"
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <stdio.h>
#include <string.h>
#include <string>
#include <sys/stat.h>

#define FUNCS(X) \
    X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindImageMemory) \
    X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) \
    X(vkBindBufferMemory) X(vkMapMemory) X(vkCreateRenderPass) X(vkCreateFramebuffer) X(vkDestroyFramebuffer) X(vkCreateShaderModule) \
    X(vkCreateDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkCreateGraphicsPipelines) X(vkCreateDescriptorPool) \
    X(vkResetDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkCreateSampler) X(vkCmdPipelineBarrier) \
    X(vkCmdCopyBufferToImage) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) \
    X(vkCmdBindVertexBuffers) X(vkCmdBindIndexBuffer) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdDraw) X(vkCmdDrawIndexed) \
    X(vkCmdBlitImage) X(vkCmdClearColorImage) X(vkCmdClearDepthStencilImage) X(vkCmdClearAttachments) X(vkCmdPushConstants) \
    X(vkCreatePipelineCache) X(vkGetPipelineCacheData) X(vkDestroyShaderModule) \
    X(vkCreateQueryPool) X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp) X(vkGetQueryPoolResults)

namespace {
#define DECL(n) PFN_##n n##_;
FUNCS(DECL)
#undef DECL
GpuDevice gd;
VkPhysicalDeviceMemoryProperties mem_props;
bool ready;
int skala = 2;
std::string folder;                         // berkas shader; kosong = tidak disimpan

struct Image { VkImage image; VkDeviceMemory mem; VkImageView view; };
struct Buffer { VkBuffer buf; VkDeviceMemory mem; uint8_t *map; VkDeviceSize size; };
struct Tex { Image img; uint64_t used; };
struct Salinan { Image img; VkFramebuffer fb; int w, h; uint64_t used; };
struct UrutPipa { bool operator()(const GxPipe &a, const GxPipe &b) const { return memcmp(&a, &b, sizeof a) < 0; } };

Image color, depth;
VkRenderPass pass_efb, pass_salin, pass_layar;
VkFramebuffer fb_efb;
VkDescriptorSetLayout set_ubo, set_tex, set_salin;
VkPipelineLayout layout, layout_salin;
VkShaderModule sh_svert, sh_sfrag;
VkPipeline pipa_salin, pipa_layar;
VkPipelineCache cache;
VkDescriptorPool pool[GPU_SLOTS];
std::map<uint32_t, VkSampler> samplers;
std::map<GxPipe, VkPipeline, UrutPipa> pipelines;
std::vector<GxPipe> daftar;                 // susunan yang pernah dipakai, disimpan agar disiapkan di awal sesi berikutnya
std::mutex kunci_pipa;                      // pipelines dan daftar: dipakai thread tampilan dan thread penyiap shader
std::atomic<bool> berubah;
VkQueryPool waktu;                          // lama kerja GPU per frame
float ns_per_tik;
bool waktu_ada[GPU_SLOTS];
std::map<uint64_t, Tex> textures;           // id 0 = putih 1x1 (tanpa tekstur)
std::map<uint32_t, Salinan> salinan;
Salinan layar{};                            // XFB terakhir
struct Sampah { Image img; VkFramebuffer fb; uint64_t sejak; };
std::vector<Sampah> sampah;                 // dibuang setelah GPU pasti selesai memakainya
struct Slot { Buffer vertex, indeks, reg, staging; } slots[GPU_SLOTS];
uint64_t tick;
bool efb_siap, have_image;

#define OK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { host_log("[gpu] gagal %d di baris %d", (int)r_, __LINE__); return false; } } while (0)

uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < mem_props.memoryTypeCount; i++)
        if ((bits >> i & 1) && (mem_props.memoryTypes[i].propertyFlags & want) == want) return i;
    for (uint32_t i = 0; i < mem_props.memoryTypeCount; i++)
        if (bits >> i & 1) return i;
    return 0;
}
bool make_image(Image &o, int w, int h, int mip, VkFormat fmt, VkImageUsageFlags usage, VkImageAspectFlags aspect) {
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D; ci.format = fmt; ci.extent = {uint32_t(w), uint32_t(h), 1};
    ci.mipLevels = mip; ci.arrayLayers = 1; ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.usage = usage;
    OK(vkCreateImage_(gd.device, &ci, nullptr, &o.image));
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements_(gd.device, o.image, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, mr.size, mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    OK(vkAllocateMemory_(gd.device, &ai, nullptr, &o.mem));
    OK(vkBindImageMemory_(gd.device, o.image, o.mem, 0));
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = o.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = fmt; vi.subresourceRange = {aspect, 0, uint32_t(mip), 0, 1};
    OK(vkCreateImageView_(gd.device, &vi, nullptr, &o.view));
    return true;
}
void buang(const Image &img, VkFramebuffer fb = VK_NULL_HANDLE) { sampah.push_back({img, fb, tick}); }
void kosongkan_sampah() {
    for (size_t i = 0; i < sampah.size();) {
        if (tick - sampah[i].sejak <= GPU_SLOTS + 1) { i++; continue; }
        if (sampah[i].fb) vkDestroyFramebuffer_(gd.device, sampah[i].fb, nullptr);
        vkDestroyImageView_(gd.device, sampah[i].img.view, nullptr);
        vkDestroyImage_(gd.device, sampah[i].img.image, nullptr);
        vkFreeMemory_(gd.device, sampah[i].img.mem, nullptr);
        sampah[i] = sampah.back();
        sampah.pop_back();
    }
}
// buffer host-visible yang membesar sesuai kebutuhan (slot-nya sudah tidak dipakai GPU)
bool grow(Buffer &b, VkDeviceSize need, VkBufferUsageFlags usage) {
    if (b.size >= need) return true;
    if (b.buf) { vkDestroyBuffer_(gd.device, b.buf, nullptr); vkFreeMemory_(gd.device, b.mem, nullptr); b = Buffer{}; }
    VkDeviceSize size = 1 << 20;
    while (size < need) size *= 2;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size; bi.usage = usage;
    OK(vkCreateBuffer_(gd.device, &bi, nullptr, &b.buf));
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements_(gd.device, b.buf, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, mr.size,
                            mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    OK(vkAllocateMemory_(gd.device, &ai, nullptr, &b.mem));
    OK(vkBindBufferMemory_(gd.device, b.buf, b.mem, 0));
    void *p;
    OK(vkMapMemory_(gd.device, b.mem, 0, VK_WHOLE_SIZE, 0, &p));
    b.map = static_cast<uint8_t *>(p);
    b.size = size;
    return true;
}
bool isi(Buffer &b, const void *p, size_t n, VkBufferUsageFlags usage) {
    if (!grow(b, std::max<size_t>(n, 256), usage)) return false;
    if (n) memcpy(b.map, p, n);
    return true;
}

// Di luar pass, EFB selalu siap dibaca shader; ketergantungan pass mengurus sinkronisasinya.
bool make_pass(VkRenderPass &out, bool efb, VkImageLayout awal, VkImageLayout akhir) {
    VkAttachmentDescription at[2]{};
    at[0].format = VK_FORMAT_R8G8B8A8_UNORM;
    at[1].format = VK_FORMAT_D32_SFLOAT;
    for (auto &a : at) {
        a.samples = VK_SAMPLE_COUNT_1_BIT;
        a.loadOp = efb ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
    at[0].initialLayout = awal; at[0].finalLayout = akhir;
    at[1].initialLayout = at[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    VkAttachmentReference c{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, d{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1; sub.pColorAttachments = &c; sub.pDepthStencilAttachment = efb ? &d : nullptr;
    VkSubpassDependency dep[2] = {
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT,
         VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, 0},
        {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
         VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, 0}};
    VkRenderPassCreateInfo ci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    ci.attachmentCount = efb ? 2 : 1; ci.pAttachments = at; ci.subpassCount = 1; ci.pSubpasses = &sub;
    ci.dependencyCount = 2; ci.pDependencies = dep;
    OK(vkCreateRenderPass_(gd.device, &ci, nullptr, &out));
    return true;
}
VkFramebuffer make_fb(VkRenderPass pass, const VkImageView *v, uint32_t n, int w, int h) {
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fi.renderPass = pass; fi.attachmentCount = n; fi.pAttachments = v; fi.width = w; fi.height = h; fi.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    if (vkCreateFramebuffer_(gd.device, &fi, nullptr, &fb) != VK_SUCCESS) return VK_NULL_HANDLE;
    return fb;
}

// bagian pipeline yang sama untuk semua
struct Dasar {
    VkPipelineShaderStageCreateInfo st[2]{};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendAttachmentState ba{};
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    Dasar(VkShaderModule v, VkShaderModule f, VkPipelineLayout l, VkRenderPass pass) {
        for (int i = 0; i < 2; i++) {
            st[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            st[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
            st[i].module = i ? f : v;
            st[i].pName = "main";
        }
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        vp.viewportCount = 1; vp.scissorCount = 1;
        rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.frontFace = VK_FRONT_FACE_CLOCKWISE; rs.lineWidth = 1.0f;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        ba.colorWriteMask = 0xF;
        cb.attachmentCount = 1; cb.pAttachments = &ba;
        dy.dynamicStateCount = 2; dy.pDynamicStates = dyn;
        pi.stageCount = 2; pi.pStages = st; pi.pVertexInputState = &vi; pi.pInputAssemblyState = &ia; pi.pViewportState = &vp;
        pi.pRasterizationState = &rs; pi.pMultisampleState = &ms; pi.pDepthStencilState = &ds; pi.pColorBlendState = &cb;
        pi.pDynamicState = &dy; pi.layout = l; pi.renderPass = pass;
    }
};

VkShaderModule modul(const std::vector<uint32_t> &kode) {
    VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    si.codeSize = kode.size() * 4; si.pCode = kode.data();
    VkShaderModule m = VK_NULL_HANDLE;
    return vkCreateShaderModule_(gd.device, &si, nullptr, &m) == VK_SUCCESS ? m : VK_NULL_HANDLE;
}
VkPipeline buat_pipeline(const GxPipe &k) {
    const uint64_t t0 = host_us();
    const VkShaderModule sv = modul(shader_vertex(k)), sf = modul(shader_fragment(k));
    Dasar d(sv, sf, layout, pass_efb);
    const VkVertexInputBindingDescription bind{0, k.stride, VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attr[15];
    uint32_t n = 0, at = 0;
    auto tambah = [&](bool ada, uint32_t lokasi, VkFormat f, uint32_t size) {
        if (!ada) return;
        attr[n++] = {lokasi, 0, f, at};
        at += size;
    };
    tambah(true, 0, VK_FORMAT_R32G32B32_SFLOAT, 12);
    tambah(k.vfmt & 1, 1, VK_FORMAT_R32G32B32_SFLOAT, 12);
    tambah(k.vfmt & 2, 2, VK_FORMAT_R8G8B8A8_UNORM, 4);
    tambah(k.vfmt & 4, 3, VK_FORMAT_R8G8B8A8_UNORM, 4);
    for (uint32_t i = 0; i < 3; i++) tambah(k.vfmt & 8, 4 + i, VK_FORMAT_R8G8B8A8_UINT, 4);
    for (uint32_t i = 0; i < 8; i++) tambah(i < k.vfmt >> 4, 7 + i, VK_FORMAT_R32G32_SFLOAT, 8);
    d.vi.vertexBindingDescriptionCount = 1; d.vi.pVertexBindingDescriptions = &bind;
    d.vi.vertexAttributeDescriptionCount = n; d.vi.pVertexAttributeDescriptions = attr;
    d.ia.topology = (k.bentuk & 3) == 1 ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : (k.bentuk & 3) == 2 ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    d.rs.cullMode = (k.bentuk >> 4 & 1 ? VK_CULL_MODE_BACK_BIT : 0) | (k.bentuk >> 5 & 1 ? VK_CULL_MODE_FRONT_BIT : 0);   // register GX: 1 belakang, 2 depan
    d.ds.depthTestEnable = k.dalam & 1;
    d.ds.depthWriteEnable = (k.dalam & 1) && (k.dalam >> 4 & 1);
    d.ds.depthCompareOp = VkCompareOp((k.dalam >> 1) & 7);   // urutan GX sama dengan VkCompareOp
    static const VkBlendFactor src_f[8] = {VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_DST_COLOR,
        VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA};
    static const VkBlendFactor dst_f[8] = {VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_SRC_COLOR,
        VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA};
    const bool sub = k.campur >> 7 & 1;
    d.ba.blendEnable = k.campur & 1;
    d.ba.srcColorBlendFactor = d.ba.srcAlphaBlendFactor = sub ? VK_BLEND_FACTOR_ONE : src_f[(k.campur >> 1) & 7];
    d.ba.dstColorBlendFactor = d.ba.dstAlphaBlendFactor = sub ? VK_BLEND_FACTOR_ONE : dst_f[(k.campur >> 4) & 7];
    if (k.campur >> 10 & 1) {      // alfa asli ada di keluaran kedua; yang disimpan alfa keluaran pertama
        auto kedua = [](VkBlendFactor &f) {
            if (f == VK_BLEND_FACTOR_SRC_ALPHA) f = VK_BLEND_FACTOR_SRC1_ALPHA;
            else if (f == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA) f = VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
        };
        kedua(d.ba.srcColorBlendFactor); kedua(d.ba.dstColorBlendFactor);
        d.ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        d.ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    }
    d.ba.colorBlendOp = d.ba.alphaBlendOp = sub ? VK_BLEND_OP_REVERSE_SUBTRACT : VK_BLEND_OP_ADD;
    d.ba.colorWriteMask = (k.campur >> 8 & 1 ? 7 : 0) | (k.campur >> 9 & 1 ? 8 : 0);
    VkPipeline p = VK_NULL_HANDLE;
    VkResult r = VK_ERROR_UNKNOWN;
    if (sv && sf) r = vkCreateGraphicsPipelines_(gd.device, cache, 1, &d.pi, nullptr, &p);
    if (sv) vkDestroyShaderModule_(gd.device, sv, nullptr);
    if (sf) vkDestroyShaderModule_(gd.device, sf, nullptr);
    const uint64_t lama = host_us() - t0;
    if (lama > 30000 || r != VK_SUCCESS)
        host_log("[gpu] pipeline: %u tahap TEV, %llu ms, hasil %d", k.spek[GX_SPEK_VERT], (unsigned long long)(lama / 1000), (int)r);
    return r == VK_SUCCESS ? p : VK_NULL_HANDLE;
}
VkPipeline pipeline(const GxPipe &k) {
    std::lock_guard<std::mutex> l(kunci_pipa);
    const auto it = pipelines.find(k);
    if (it != pipelines.end()) return it->second;
    daftar.push_back(k);
    berubah = true;
    return pipelines[k] = buat_pipeline(k);
}
VkSampler sampler(uint32_t key) {
    VkSampler &s = samplers[key];
    if (s) return s;
    const VkSamplerAddressMode mode[4] = {VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_REPEAT,
                                          VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    const uint32_t mip = key >> 6 & 3;
    VkSamplerCreateInfo ci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    ci.magFilter = key & 16 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    ci.minFilter = key & 32 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    ci.mipmapMode = mip == 2 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ci.addressModeU = mode[key & 3]; ci.addressModeV = mode[(key >> 2) & 3]; ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (mip) {
        ci.minLod = float(key >> 8 & 255) / 16.0f;
        ci.maxLod = std::max(ci.minLod, float(key >> 16 & 255) / 16.0f);
        ci.mipLodBias = float(int8_t(key >> 24)) / 32.0f;
    } else ci.maxLod = 0.0f;
    if (vkCreateSampler_(gd.device, &ci, nullptr, &s) != VK_SUCCESS) s = VK_NULL_HANDLE;
    return s;
}
void barrier(VkCommandBuffer cmd, VkImage img, VkImageLayout from, VkImageLayout to, VkImageAspectFlags aspek = VK_IMAGE_ASPECT_COLOR_BIT) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = from; b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img; b.subresourceRange = {aspek, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
    vkCmdPipelineBarrier_(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}
// buat tekstur yang belum ada di GPU dan rekam penyalinannya
bool upload(VkCommandBuffer cmd, unsigned slot, const GxFrame &f) {
    static const GxTexture white{0, 1, 1, 1, 0, 0, false, {255, 255, 255, 255}};
    std::vector<const GxTexture *> todo;
    auto want = [&](const GxTexture *t) {
        const auto it = textures.find(t->id);
        if (it != textures.end()) { it->second.used = tick; return; }
        textures[t->id] = Tex{{}, tick};
        todo.push_back(t);
    };
    want(&white);
    for (const GxPerintah &p : f.perintah)
        if (p.jenis == GX_GAMBAR)
            for (const GxBind &b : p.ikat)
                if (b.tex) want(b.tex.get());
    VkDeviceSize total = 0;
    for (const GxTexture *t : todo) total += (t->px.size() + 15) & ~size_t(15);
    Buffer &sb = slots[slot].staging;
    if (total && !grow(sb, total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) return false;
    VkDeviceSize at = 0;
    for (const GxTexture *t : todo) {
        Tex &x = textures[t->id];
        if (!make_image(x.img, t->w, t->h, t->tingkat, t->bc1 ? VK_FORMAT_BC1_RGBA_UNORM_BLOCK : VK_FORMAT_R8G8B8A8_UNORM,
                        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT)) return false;
        memcpy(sb.map + at, t->px.data(), t->px.size());
        barrier(cmd, x.img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy region[12]{};
        VkDeviceSize p = at;
        int n = 0;
        for (; n < t->tingkat && n < 12; n++) {
            const int w = std::max(1, t->w >> n), h = std::max(1, t->h >> n);
            region[n].bufferOffset = p;
            region[n].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, uint32_t(n), 0, 1};
            region[n].imageExtent = {uint32_t(w), uint32_t(h), 1};
            p += t->bc1 ? VkDeviceSize((w + 3) / 4) * ((h + 3) / 4) * 8 : VkDeviceSize(w) * h * 4;
        }
        vkCmdCopyBufferToImage_(cmd, sb.buf, x.img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, n, region);
        barrier(cmd, x.img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        at += (t->px.size() + 15) & ~size_t(15);
    }
    for (auto it = textures.begin(); it != textures.end();) {   // buang yang lama tidak dipakai
        if (it->first && tick - it->second.used > 240) { buang(it->second.img); it = textures.erase(it); }
        else ++it;
    }
    return true;
}

VkDescriptorSet set_baru(unsigned slot, VkDescriptorSetLayout l) {
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool[slot], 1, &l};
    VkDescriptorSet s = VK_NULL_HANDLE;
    return vkAllocateDescriptorSets_(gd.device, &ai, &s) == VK_SUCCESS ? s : VK_NULL_HANDLE;
}
void rekt(VkCommandBuffer cmd, int w, int h) {
    const VkViewport v{0, 0, float(w), float(h), 0, 1};
    const VkRect2D s{{0, 0}, {uint32_t(w), uint32_t(h)}};
    vkCmdSetViewport_(cmd, 0, 1, &v);
    vkCmdSetScissor_(cmd, 0, 1, &s);
}
// EFB (warna atau kedalaman) -> gambar tujuan, lewat shader salin
bool salin(VkCommandBuffer cmd, unsigned slot, Salinan &s, bool xfb, const GxPerintah &p, int w, int h) {
    if (!s.img.image || s.w != w || s.h != h) {
        if (s.img.image) buang(s.img, s.fb);
        s = Salinan{};
        if (!make_image(s.img, w, h, 1, VK_FORMAT_R8G8B8A8_UNORM,
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT)) return false;
        s.fb = make_fb(xfb ? pass_layar : pass_salin, &s.img.view, 1, w, h);
        s.w = w; s.h = h;
        if (!s.fb) return false;
    }
    s.used = tick;
    const VkDescriptorSet set = set_baru(slot, set_salin);
    if (!set) return false;
    const bool dalam = !xfb && (p.format & 32);
    const bool kecil = w < p.asal[2] * skala;
    const VkDescriptorImageInfo ii{sampler(kecil && !dalam ? 0x30 : 0), dalam ? depth.view : color.view,
                                   dalam ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    wr.dstSet = set; wr.descriptorCount = 1; wr.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; wr.pImageInfo = &ii;
    vkUpdateDescriptorSets_(gd.device, 1, &wr, 0, nullptr);
    VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = xfb ? pass_layar : pass_salin; rb.framebuffer = s.fb; rb.renderArea.extent = {uint32_t(w), uint32_t(h)};
    vkCmdBeginRenderPass_(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline_(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, xfb ? pipa_layar : pipa_salin);
    vkCmdBindDescriptorSets_(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_salin, 0, 1, &set, 0, nullptr);
    rekt(cmd, w, h);
    struct { float asal[4]; uint32_t fmt; } pc = {{p.asal[0] / float(GX_WIDTH), p.asal[1] / float(GX_HEIGHT), p.asal[2] / float(GX_WIDTH),
                                                   p.asal[3] / float(GX_HEIGHT)}, xfb ? 4u : p.format};
    vkCmdPushConstants_(cmd, layout_salin, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
    vkCmdDraw_(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass_(cmd);
    return true;
}

bool draw(VkCommandBuffer cmd, unsigned slot, const GxFrame &f) {
    Slot &sl = slots[slot];
    if (!upload(cmd, slot, f)) return false;
    if (!isi(sl.vertex, f.vertex.data(), f.vertex.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
        !isi(sl.indeks, f.indeks.data(), f.indeks.size() * 2, VK_BUFFER_USAGE_INDEX_BUFFER_BIT) ||
        !isi(sl.reg, f.reg.data(), f.reg.size(), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)) return false;
    OK(vkResetDescriptorPool_(gd.device, pool[slot], 0));
    if (!efb_siap) {
        efb_siap = true;
        const VkClearColorValue hitam{{0, 0, 0, 1}};
        const VkClearDepthStencilValue jauh{1.0f, 0};
        const VkImageSubresourceRange rc{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}, rd{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        barrier(cmd, color.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        barrier(cmd, depth.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT);
        vkCmdClearColorImage_(cmd, color.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &hitam, 1, &rc);
        vkCmdClearDepthStencilImage_(cmd, depth.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &jauh, 1, &rd);
        barrier(cmd, color.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        barrier(cmd, depth.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT);
    }
    VkDescriptorSet ubo = VK_NULL_HANDLE;
    if (!f.reg.empty()) {
        if (!(ubo = set_baru(slot, set_ubo))) return false;
        const VkDescriptorBufferInfo bi[2] = {{sl.reg.buf, 0, sizeof(BlokXf)}, {sl.reg.buf, 0, sizeof(BlokTev)}};
        VkWriteDescriptorSet w[2]{};
        for (int i = 0; i < 2; i++) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = ubo; w[i].dstBinding = i; w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC; w[i].pBufferInfo = &bi[i];
        }
        vkUpdateDescriptorSets_(gd.device, 2, w, 0, nullptr);
    }
    bool dalam_pass = false;
    VkPipeline terpasang = VK_NULL_HANDLE;
    const GxPerintah *lalu = nullptr;
    VkDescriptorSet tekstur = VK_NULL_HANDLE;
    auto buka = [&] {
        if (dalam_pass) return;
        VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rb.renderPass = pass_efb; rb.framebuffer = fb_efb; rb.renderArea.extent = {uint32_t(GX_WIDTH * skala), uint32_t(GX_HEIGHT * skala)};
        vkCmdBeginRenderPass_(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
        rekt(cmd, GX_WIDTH * skala, GX_HEIGHT * skala);
        vkCmdBindIndexBuffer_(cmd, sl.indeks.buf, 0, VK_INDEX_TYPE_UINT16);
        dalam_pass = true;
        terpasang = VK_NULL_HANDLE;
        lalu = nullptr;
    };
    auto tutup = [&] { if (dalam_pass) vkCmdEndRenderPass_(cmd); dalam_pass = false; };
    for (const GxPerintah &p : f.perintah) {
        if (p.jenis == GX_SALIN) {
            tutup();
            if (!salin(cmd, slot, salinan[p.kunci], false, p, p.w * skala, p.h * skala)) return false;
            continue;
        }
        if (p.jenis == GX_TAMPIL) {
            tutup();
            if (!salin(cmd, slot, layar, true, p, p.asal[2] * skala, p.asal[3] * skala)) return false;
            have_image = true;
            continue;
        }
        buka();
        if (p.jenis == GX_HAPUS) {
            VkClearAttachment a[2]{};
            uint32_t n = 0;
            if (p.bagian & 3) {
                a[n].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                for (int i = 0; i < 4; i++) a[n].clearValue.color.float32[i] = float(p.warna >> (8 * i) & 255) / 255.0f;
                n++;
            }
            if (p.bagian & 4) { a[n].aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT; a[n].clearValue.depthStencil.depth = p.kedalaman; n++; }
            const int w = std::min<int>(p.asal[2], GX_WIDTH - p.asal[0]), h = std::min<int>(p.asal[3], GX_HEIGHT - p.asal[1]);
            if (w <= 0 || h <= 0) continue;
            const VkClearRect r{{{p.asal[0] * skala, p.asal[1] * skala}, {uint32_t(w * skala), uint32_t(h * skala)}}, 0, 1};
            vkCmdClearAttachments_(cmd, n, a, 1, &r);
            continue;
        }
        const GxPipe &kunci = f.pipa[p.pipa];
        const VkPipeline pipa = pipeline(kunci);
        if (!pipa || !p.jumlah || p.gunting[2] <= 0 || p.gunting[3] <= 0) continue;
        if (pipa != terpasang) { vkCmdBindPipeline_(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipa); terpasang = pipa; }
        bool sama = lalu != nullptr;
        for (int i = 0; sama && i < 8; i++)
            sama = lalu->ikat[i].tex == p.ikat[i].tex && lalu->ikat[i].salinan == p.ikat[i].salinan && lalu->ikat[i].sampler == p.ikat[i].sampler;
        if (!sama) {
            if (!(tekstur = set_baru(slot, set_tex))) { host_log("[gpu] descriptor habis"); break; }
            VkDescriptorImageInfo ii[8];
            for (int i = 0; i < 8; i++) {
                VkImageView v = textures[0].img.view;
                if (p.ikat[i].salinan) {
                    const auto it = salinan.find(p.ikat[i].salinan);
                    if (it != salinan.end() && it->second.img.view) { v = it->second.img.view; it->second.used = tick; }
                } else if (p.ikat[i].tex) v = textures[p.ikat[i].tex->id].img.view;
                ii[i] = {sampler(p.ikat[i].sampler), v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            }
            VkWriteDescriptorSet w[8]{};
            for (int i = 0; i < 8; i++) {
                w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                w[i].dstSet = tekstur; w[i].dstBinding = i; w[i].descriptorCount = 1;
                w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[i].pImageInfo = &ii[i];
            }
            vkUpdateDescriptorSets_(gd.device, 8, w, 0, nullptr);
            vkCmdBindDescriptorSets_(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1, &tekstur, 0, nullptr);
        }
        if (!lalu || lalu->xf != p.xf || lalu->tev != p.tev) {
            const uint32_t off[2] = {p.xf, p.tev};
            vkCmdBindDescriptorSets_(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &ubo, 2, off);
        }
        if (!lalu || memcmp(lalu->gunting, p.gunting, sizeof p.gunting)) {
            const VkRect2D s{{p.gunting[0] * skala, p.gunting[1] * skala}, {uint32_t(p.gunting[2] * skala), uint32_t(p.gunting[3] * skala)}};
            vkCmdSetScissor_(cmd, 0, 1, &s);
        }
        const VkDeviceSize vo = p.vertex;
        vkCmdBindVertexBuffers_(cmd, 0, 1, &sl.vertex.buf, &vo);
        vkCmdDrawIndexed_(cmd, p.jumlah, 1, p.indeks, 0, 0);
        lalu = &p;
    }
    tutup();
    for (auto it = salinan.begin(); it != salinan.end();) {
        if (tick - it->second.used > 1800) { if (it->second.img.image) buang(it->second.img, it->second.fb); it = salinan.erase(it); }
        else ++it;
    }
    return true;
}
}  // namespace

bool gpu_init(const GpuDevice &d, int n, const char *folder_shader) {
    gd = d;
    skala = n < 1 ? 1 : n > 3 ? 3 : n;
    folder = folder_shader ? folder_shader : "";
    bool ok = true;
#define LOAD(fn) if (!(fn##_ = reinterpret_cast<PFN_##fn>(d.gdpa(d.device, #fn)))) { host_log("[gpu] tidak ada %s", #fn); ok = false; }
    FUNCS(LOAD)
#undef LOAD
    if (!ok) return false;
    reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(d.gipa(d.instance, "vkGetPhysicalDeviceMemoryProperties"))(d.physical, &mem_props);
    const int W = GX_WIDTH * skala, H = GX_HEIGHT * skala;
    if (!make_image(color, W, H, 1, VK_FORMAT_R8G8B8A8_UNORM,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT) ||
        !make_image(depth, W, H, 1, VK_FORMAT_D32_SFLOAT,
                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_DEPTH_BIT) ||
        !make_pass(pass_efb, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) ||
        !make_pass(pass_salin, false, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) ||
        !make_pass(pass_layar, false, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)) return false;
    const VkImageView v[2] = {color.view, depth.view};
    if (!(fb_efb = make_fb(pass_efb, v, 2, W, H))) return false;

    VkDescriptorSetLayoutBinding bu[2] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
                                          {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    VkDescriptorSetLayoutBinding bt[8];
    for (uint32_t i = 0; i < 8; i++) bt[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 2; li.pBindings = bu;
    OK(vkCreateDescriptorSetLayout_(d.device, &li, nullptr, &set_ubo));
    li.bindingCount = 8; li.pBindings = bt;
    OK(vkCreateDescriptorSetLayout_(d.device, &li, nullptr, &set_tex));
    li.bindingCount = 1;
    OK(vkCreateDescriptorSetLayout_(d.device, &li, nullptr, &set_salin));
    const VkDescriptorSetLayout sets[2] = {set_ubo, set_tex};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 2; pl.pSetLayouts = sets;
    OK(vkCreatePipelineLayout_(d.device, &pl, nullptr, &layout));
    const VkPushConstantRange pr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 20};
    pl.setLayoutCount = 1; pl.pSetLayouts = &set_salin; pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &pr;
    OK(vkCreatePipelineLayout_(d.device, &pl, nullptr, &layout_salin));

    const struct { const uint32_t *c; size_t n; VkShaderModule *o; } mod[2] = {{k_salin_vert, sizeof k_salin_vert, &sh_svert}, {k_salin_frag, sizeof k_salin_frag, &sh_sfrag}};
    for (const auto &m : mod) {
        VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        si.codeSize = m.n; si.pCode = m.c;
        OK(vkCreateShaderModule_(d.device, &si, nullptr, m.o));
    }
    std::vector<uint8_t> lama;
    if (FILE *f = folder.empty() ? nullptr : fopen((folder + "/pipeline.bin").c_str(), "rb")) {
        uint8_t b[65536];
        for (size_t k; (k = fread(b, 1, sizeof b, f)) > 0;) lama.insert(lama.end(), b, b + k);
        fclose(f);
    }
    VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    ci.initialDataSize = lama.size(); ci.pInitialData = lama.data();
    if (vkCreatePipelineCache_(d.device, &ci, nullptr, &cache) != VK_SUCCESS) {
        ci.initialDataSize = 0;
        OK(vkCreatePipelineCache_(d.device, &ci, nullptr, &cache));
    }
    for (int i = 0; i < 2; i++) {
        Dasar k(sh_svert, sh_sfrag, layout_salin, i ? pass_layar : pass_salin);
        OK(vkCreateGraphicsPipelines_(d.device, cache, 1, &k.pi, nullptr, i ? &pipa_layar : &pipa_salin));
    }
    const VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4096 * 8}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 4}};
    VkDescriptorPoolCreateInfo pc{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pc.maxSets = 4200; pc.poolSizeCount = 2; pc.pPoolSizes = ps;
    for (VkDescriptorPool &p : pool) OK(vkCreateDescriptorPool_(d.device, &pc, nullptr, &p));
    VkPhysicalDeviceProperties sifat;
    reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(d.gipa(d.instance, "vkGetPhysicalDeviceProperties"))(d.physical, &sifat);
    ns_per_tik = sifat.limits.timestampComputeAndGraphics ? sifat.limits.timestampPeriod : 0;
    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = 2 * GPU_SLOTS;
    if (ns_per_tik > 0 && vkCreateQueryPool_(d.device, &qi, nullptr, &waktu) != VK_SUCCESS) waktu = VK_NULL_HANDLE;
    host_log("[gpu] EFB %dx%d, cache pipeline %zu byte", W, H, lama.size());
    return ready = true;
}

namespace {
constexpr uint32_t kTanda = 0x31584749;     // "IGX1": ganti bila arti GxPipe berubah
bool simpan(const char *nama, std::initializer_list<std::pair<const void *, size_t>> isi) {
    mkdir(folder.c_str(), 0777);
    const std::string tujuan = folder + "/" + nama, baru = tujuan + ".baru";
    FILE *f = fopen(baru.c_str(), "wb");
    if (!f) return false;
    bool utuh = true;
    for (const auto &x : isi) utuh = utuh && fwrite(x.first, 1, x.second, f) == x.second;
    utuh = !fclose(f) && utuh;
    if (utuh) { remove(tujuan.c_str()); utuh = !rename(baru.c_str(), tujuan.c_str()); }
    return utuh;
}
std::vector<GxPipe> baca_daftar(const std::string &path) {
    std::vector<GxPipe> v;
    uint32_t kepala[2] = {};
    if (FILE *f = fopen(path.c_str(), "rb")) {
        GxPipe p;
        if (fread(kepala, 4, 2, f) == 2 && kepala[0] == kTanda && kepala[1] == sizeof(GxPipe))
            while (v.size() < 4096 && fread(&p, sizeof p, 1, f) == 1) v.push_back(p);
        fclose(f);
    }
    return v;
}
}  // namespace

void gpu_siapkan_shader(const char *bawaan) {
    if (!ready) return;
    std::vector<GxPipe> semua;
    if (!folder.empty()) semua = baca_daftar(folder + "/daftar.bin");
    const size_t sendiri = semua.size();
    if (bawaan) for (const GxPipe &p : baca_daftar(bawaan)) semua.push_back(p);
    const uint64_t t0 = host_us();
    unsigned dibuat = 0;
    for (size_t i = 0; i < semua.size(); i++) {
        const GxPipe &k = semua[i];
        {
            std::lock_guard<std::mutex> l(kunci_pipa);
            if (pipelines.count(k)) continue;
        }
        const VkPipeline p = buat_pipeline(k);          // di luar kunci: thread tampilan tidak ikut menunggu
        std::lock_guard<std::mutex> l(kunci_pipa);
        if (!pipelines.emplace(k, p).second) continue;  // keduluan thread tampilan; yang ini dibiarkan
        daftar.push_back(k);
        if (i >= sendiri) berubah = true;
        dibuat++;
    }
    host_log("[gpu] %u shader disiapkan di awal dalam %llu ms", dibuat, (unsigned long long)((host_us() - t0) / 1000));
}
void gpu_catat_shader(const GxFrame &f) { if (ready) for (const GxPipe &k : f.pipa) pipeline(k); }
void gpu_simpan_shader() {
    if (!ready || folder.empty() || !berubah.exchange(false)) return;
    std::vector<GxPipe> d;
    {
        std::lock_guard<std::mutex> l(kunci_pipa);
        d = daftar;
    }
    const uint32_t kepala[2] = {kTanda, sizeof(GxPipe)};
    bool ok = simpan("daftar.bin", {{kepala, sizeof kepala}, {d.data(), d.size() * sizeof(GxPipe)}});
    size_t n = 0;
    std::vector<uint8_t> b;
    if (vkGetPipelineCacheData_(gd.device, cache, &n, nullptr) == VK_SUCCESS && n > 32) {   // 32 = hanya kepala, driver tidak menyimpan apa pun
        b.resize(n);
        if (vkGetPipelineCacheData_(gd.device, cache, &n, b.data()) == VK_SUCCESS) ok = simpan("pipeline.bin", {{b.data(), n}}) && ok;
    }
    static bool dicatat;
    if (!dicatat || !ok) host_log("[gpu] shader disimpan: %zu susunan, cache driver %zu byte, %s", d.size(), n, ok ? "ok" : "GAGAL");
    dicatat = true;
}

bool gpu_record(VkCommandBuffer cmd, unsigned slot, VkImage target, VkExtent2D ext, const GxFrame *frame) {
    if (!ready || slot >= GPU_SLOTS) return false;
    tick++;
    kosongkan_sampah();
    if (waktu) {
        if (waktu_ada[slot]) {
            uint64_t t[2];
            if (vkGetQueryPoolResults_(gd.device, waktu, 2 * slot, 2, sizeof t, t, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && t[1] > t[0])
                g_perf[PERF_GPU] += uint64_t(double(t[1] - t[0]) * ns_per_tik / 1000.0);
        }
        waktu_ada[slot] = true;
        vkCmdResetQueryPool_(cmd, waktu, 2 * slot, 2);
        vkCmdWriteTimestamp_(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, waktu, 2 * slot);
    }
    struct Tutup { VkCommandBuffer c; unsigned s; ~Tutup() { if (waktu) vkCmdWriteTimestamp_(c, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, waktu, 2 * s + 1); } } akhir{cmd, slot};
    if (frame && !draw(cmd, slot, *frame)) return false;
    if (!have_image) return false;
    VkImageBlit b{};
    b.srcSubresource = b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    b.srcOffsets[1] = {layar.w, layar.h, 1};
    b.dstOffsets[1] = {int32_t(ext.width), int32_t(ext.height), 1};
    vkCmdBlitImage_(cmd, layar.img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR);
    return true;
}
