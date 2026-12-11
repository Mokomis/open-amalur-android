/* Qualcomm SGSR v1 and AMD FSR 1.0 presentation upscalers. Included in place by oa_vk_fullscreen.c. */
#include "oa_upscale_shaders.h"
#include "veil_native_scaling.h"

enum { UPSCALE_FORMAT_SLOTS = 4 };

typedef struct {
    VkDescriptorSet pass1_set, pass2_set;
    oa_tex fsr_inter;
    VkImageView fsr_inter_view;
} OaUpscaleFrame;

typedef struct {
    VkFormat format;
    VkPipeline sgsr;
    VkPipeline rcas;
} OaUpscalePipelines;

typedef struct {
    float srcInvSize[2];
    float srcOrigin[2];
    float srcSpan[2];
    float sharpness;
    float pad;
} OaUpscalePush;

static OaUpscaleFrame upscale_frames[FRAMES];
static VkDescriptorSetLayout upscale_set_layout;
static VkPipelineLayout upscale_layout;
static VkDescriptorPool upscale_pool;
static VkSampler upscale_sampler;
static VkShaderModule upscale_vertex;
static VkShaderModule upscale_sgsr_frag;
static VkShaderModule upscale_fsr_easu_frag;
static VkShaderModule upscale_fsr_rcas_frag;
static VkPipeline upscale_easu_pipeline;
static OaUpscalePipelines upscale_formats[UPSCALE_FORMAT_SLOTS];
static int upscale_init_result;

static int upscale_initialize(void)
{
    if (upscale_init_result) return upscale_init_result > 0;
    const VkDescriptorSetLayoutBinding binding = {
        0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL,
    };
    const VkDescriptorSetLayoutCreateInfo set = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1, .pBindings = &binding,
    };
    if (pvkCreateDescriptorSetLayout(g_dev, &set, NULL, &upscale_set_layout) != VK_SUCCESS)
        goto fail;
    const VkPushConstantRange push = {
        VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(OaUpscalePush),
    };
    const VkPipelineLayoutCreateInfo layout = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &upscale_set_layout,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &push,
    };
    if (pvkCreatePipelineLayout(g_dev, &layout, NULL, &upscale_layout) != VK_SUCCESS)
        goto fail;
    const VkDescriptorPoolSize pool_size = {
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, FRAMES * 2,
    };
    const VkDescriptorPoolCreateInfo pool = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = FRAMES * 2, .poolSizeCount = 1, .pPoolSizes = &pool_size,
    };
    if (pvkCreateDescriptorPool(g_dev, &pool, NULL, &upscale_pool) != VK_SUCCESS)
        goto fail;
    const VkDescriptorSetAllocateInfo alloc = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = upscale_pool, .descriptorSetCount = 1, .pSetLayouts = &upscale_set_layout,
    };
    for (unsigned i = 0; i < FRAMES; ++i) {
        if (pvkAllocateDescriptorSets(g_dev, &alloc, &upscale_frames[i].pass1_set) != VK_SUCCESS ||
            pvkAllocateDescriptorSets(g_dev, &alloc, &upscale_frames[i].pass2_set) != VK_SUCCESS)
            goto fail;
    }
    const VkSamplerCreateInfo sampler = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    if (pvkCreateSampler(g_dev, &sampler, NULL, &upscale_sampler) != VK_SUCCESS)
        goto fail;
    upscale_vertex = hdr_module(oa_hdr_vertex, sizeof(oa_hdr_vertex));
    upscale_sgsr_frag = hdr_module(oa_upscale_sgsr_fragment, sizeof(oa_upscale_sgsr_fragment));
    upscale_fsr_easu_frag = hdr_module(oa_upscale_fsr_easu_fragment, sizeof(oa_upscale_fsr_easu_fragment));
    upscale_fsr_rcas_frag = hdr_module(oa_upscale_fsr_rcas_fragment, sizeof(oa_upscale_fsr_rcas_fragment));
    if (!upscale_vertex || !upscale_sgsr_frag || !upscale_fsr_easu_frag || !upscale_fsr_rcas_frag)
        goto fail;
    upscale_init_result = 1;
    return 1;
fail:
    upscale_init_result = -1;
    logf_("UPSCALE pipeline initialization failed");
    return 0;
}

static OaUpscalePipelines *upscale_slot(VkFormat format)
{
    for (int i = 0; i < UPSCALE_FORMAT_SLOTS; ++i) {
        if (upscale_formats[i].format == format) return &upscale_formats[i];
        if (!upscale_formats[i].format) {
            upscale_formats[i].format = format;
            return &upscale_formats[i];
        }
    }
    return NULL;
}

static VkPipeline upscale_sgsr_pipeline(VkFormat swap_fmt)
{
    if (!upscale_initialize()) return VK_NULL_HANDLE;
    OaUpscalePipelines *slot = upscale_slot(swap_fmt);
    if (!slot) return VK_NULL_HANDLE;
    if (!slot->sgsr)
        slot->sgsr = fullscreen_pipeline(swap_fmt, upscale_vertex, upscale_sgsr_frag, upscale_layout);
    return slot->sgsr;
}

static VkPipeline upscale_fsr_easu_pipeline(void)
{
    if (!upscale_initialize()) return VK_NULL_HANDLE;
    if (!upscale_easu_pipeline)
        upscale_easu_pipeline = fullscreen_pipeline(VK_FORMAT_R8G8B8A8_UNORM, upscale_vertex,
                                                    upscale_fsr_easu_frag, upscale_layout);
    return upscale_easu_pipeline;
}

static VkPipeline upscale_fsr_rcas_pipeline(VkFormat swap_fmt)
{
    if (!upscale_initialize()) return VK_NULL_HANDLE;
    OaUpscalePipelines *slot = upscale_slot(swap_fmt);
    if (!slot) return VK_NULL_HANDLE;
    if (!slot->rcas)
        slot->rcas = fullscreen_pipeline(swap_fmt, upscale_vertex, upscale_fsr_rcas_frag, upscale_layout);
    return slot->rcas;
}

static int upscale_ensure_inter(OaUpscaleFrame *frame, uint32_t width, uint32_t height)
{
    oa_tex *image = &frame->fsr_inter;
    if (image->w == width && image->h == height && frame->fsr_inter_view)
        return 1;
    if (frame->fsr_inter_view) pvkDestroyImageView(g_dev, frame->fsr_inter_view, NULL);
    if (image->image) pvkDestroyImage(g_dev, image->image, NULL);
    if (image->mem) pvkFreeMemory(g_dev, image->mem, NULL);
    frame->fsr_inter_view = VK_NULL_HANDLE;
    *image = (oa_tex){
        .w = width, .h = height, .depth = 1, .mips = 1, .layers = 1,
        .vkfmt = VK_FORMAT_R8G8B8A8_UNORM,
    };
    if (!make_image(image, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                    0, VK_IMAGE_TYPE_2D))
        return 0;
    frame->fsr_inter_view = make_view(image, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM,
                                      VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1, 0);
    return frame->fsr_inter_view != VK_NULL_HANDLE;
}

static void upscale_write_descriptor(VkDescriptorSet set, VkImageView view, VkImageLayout layout)
{
    const VkDescriptorImageInfo info = {upscale_sampler, view, layout};
    const VkWriteDescriptorSet write = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .pImageInfo = &info,
    };
    pvkUpdateDescriptorSets(g_dev, 1, &write, 0, NULL);
}

static void upscale_draw(VkCommandBuffer cmd, VkPipeline pipeline, VkDescriptorSet set,
                         VkImageView target, VkImageLayout image_layout,
                         VkExtent2D area, VkRect2D rect, VkAttachmentLoadOp load_op,
                         const OaUpscalePush *push)
{
    const VkRenderingAttachmentInfo color = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = target, .imageLayout = image_layout,
        .loadOp = load_op, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue.color.float32 = {0, 0, 0, 1},
    };
    const VkRenderingInfo rendering = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea.extent = area, .layerCount = 1,
        .colorAttachmentCount = 1, .pColorAttachments = &color,
    };
    const VkViewport viewport = {
        (float)rect.offset.x, (float)rect.offset.y,
        (float)rect.extent.width, (float)rect.extent.height, 0.0f, 1.0f,
    };
    pvkCmdBeginRendering(cmd, &rendering);
    pvkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    pvkCmdSetViewport(cmd, 0, 1, &viewport);
    pvkCmdSetScissor(cmd, 0, 1, &rect);
    pvkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, upscale_layout, 0, 1, &set, 0, NULL);
    pvkCmdPushConstants(cmd, upscale_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(*push), push);
    pvkCmdDraw(cmd, 3, 1, 0, 0);
    pvkCmdEndRendering(cmd);
}

static int oa_upscale_present(oa_chain *s, oa_frame *f, uint32_t idx,
                              int src_x, int src_y, int src_w, int src_h,
                              OaViewport viewport, int mode)
{
    if (!s->present.current || !s->present.current->views ||
        viewport.width <= 0 || viewport.height <= 0 || src_w <= 0 || src_h <= 0)
        return 0;
    VkImageView back_view = hdr_texture_view(s->back);
    VkImageView swap_view = s->present.current->views[idx];
    VkImage swap_img = s->present.current->images[idx];
    if (!back_view || !swap_view)
        return 0;

    OaUpscaleFrame *uf = &upscale_frames[f - g_f];
    const OaUpscalePush pass1_push = {
        .srcInvSize = {1.0f / (float)s->w, 1.0f / (float)s->h},
        .srcOrigin = {(float)src_x / (float)s->w, (float)src_y / (float)s->h},
        .srcSpan = {(float)src_w / (float)s->w, (float)src_h / (float)s->h},
        .sharpness = mode == OA_UPSCALE_SGSR ? 0.5f : 0.0f,
        .pad = 0.0f,
    };
    const VkRect2D dst_rect = {
        {viewport.x, viewport.y}, {(uint32_t)viewport.width, (uint32_t)viewport.height},
    };

    if (mode == OA_UPSCALE_SGSR) {
        VkPipeline sgsr = upscale_sgsr_pipeline(s->swap_fmt);
        if (!sgsr) return 0;
        upscale_write_descriptor(uf->pass1_set, back_view, VK_IMAGE_LAYOUT_GENERAL);
        transition_tex(f->cmd, s->back, VK_IMAGE_LAYOUT_GENERAL);
        barrier_all(f->cmd);
        image_layout(f->cmd, swap_img, VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        upscale_draw(f->cmd, sgsr, uf->pass1_set, swap_view, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     s->extent, dst_rect, VK_ATTACHMENT_LOAD_OP_CLEAR, &pass1_push);
        image_layout(f->cmd, swap_img, VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    } else if (mode == OA_UPSCALE_FSR1) {
        VkPipeline easu = upscale_fsr_easu_pipeline();
        VkPipeline rcas = upscale_fsr_rcas_pipeline(s->swap_fmt);
        if (!easu || !rcas ||
            !upscale_ensure_inter(uf, (uint32_t)viewport.width, (uint32_t)viewport.height))
            return 0;
        upscale_write_descriptor(uf->pass1_set, back_view, VK_IMAGE_LAYOUT_GENERAL);
        upscale_write_descriptor(uf->pass2_set, uf->fsr_inter_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        transition_tex(f->cmd, s->back, VK_IMAGE_LAYOUT_GENERAL);
        barrier_all(f->cmd);

        const VkExtent2D inter_extent = {(uint32_t)viewport.width, (uint32_t)viewport.height};
        const VkRect2D inter_rect = {{0, 0}, inter_extent};
        image_layout(f->cmd, uf->fsr_inter.image, VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        upscale_draw(f->cmd, easu, uf->pass1_set, uf->fsr_inter_view,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, inter_extent, inter_rect,
                     VK_ATTACHMENT_LOAD_OP_DONT_CARE, &pass1_push);
        image_layout(f->cmd, uf->fsr_inter.image, VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        uf->fsr_inter.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier_all(f->cmd);

        const OaUpscalePush pass2_push = {
            .srcInvSize = {1.0f / (float)viewport.width, 1.0f / (float)viewport.height},
            .srcOrigin = {0.0f, 0.0f},
            .srcSpan = {1.0f, 1.0f},
            .sharpness = 0.8f,
            .pad = 0.0f,
        };
        image_layout(f->cmd, swap_img, VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        upscale_draw(f->cmd, rcas, uf->pass2_set, swap_view, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     s->extent, dst_rect, VK_ATTACHMENT_LOAD_OP_CLEAR, &pass2_push);
        image_layout(f->cmd, swap_img, VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    } else {
        return 0;
    }

    static int logged_mode, logged_sw, logged_sh, logged_dw, logged_dh;
    if (logged_mode != mode || logged_sw != src_w || logged_sh != src_h ||
        logged_dw != viewport.width || logged_dh != viewport.height) {
        logged_mode = mode;
        logged_sw = src_w;
        logged_sh = src_h;
        logged_dw = viewport.width;
        logged_dh = viewport.height;
        logf_("UPSCALE active mode=%s src=%dx%d dst=%dx%d",
              mode == OA_UPSCALE_SGSR ? "SGSR" : "FSR1",
              src_w, src_h, viewport.width, viewport.height);
    }
    return 1;
}
