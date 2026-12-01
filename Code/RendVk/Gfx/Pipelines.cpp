// rend-rewrite: pipelines made from descriptions, cached by description (Device.h, Commands.h).
//
// Every pipeline uses the device's one layout (the bindless table and 128 bytes of push
// constants) and dynamic rendering. Viewport, scissor, stencil reference and masks and blend
// constants are dynamic state, so one pipeline serves every target size and mask level.
#include "DeviceImpl.h"

#include "ShaderPack.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace rendvk {
namespace gfx {

namespace {

VkPrimitiveTopology vkTopology(Topology t)
{
    switch (t)
    {
    case Topology::triangleList: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    case Topology::triangleStrip: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    case Topology::lineList: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    case Topology::lineStrip: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    case Topology::pointList: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    }
    return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

VkFormat vkVertexFormat(VertexFormat f)
{
    switch (f)
    {
    case VertexFormat::float1: return VK_FORMAT_R32_SFLOAT;
    case VertexFormat::float2: return VK_FORMAT_R32G32_SFLOAT;
    case VertexFormat::float3: return VK_FORMAT_R32G32B32_SFLOAT;
    case VertexFormat::float4: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case VertexFormat::rgba8Unorm: return VK_FORMAT_R8G8B8A8_UNORM;
    case VertexFormat::bgra8Unorm: return VK_FORMAT_B8G8R8A8_UNORM;
    case VertexFormat::short2: return VK_FORMAT_R16G16_SINT;
    case VertexFormat::short4: return VK_FORMAT_R16G16B16A16_SINT;
    }
    return VK_FORMAT_UNDEFINED;
}

VkBlendFactor vkBlend(BlendFactor f)
{
    switch (f)
    {
    case BlendFactor::zero: return VK_BLEND_FACTOR_ZERO;
    case BlendFactor::one: return VK_BLEND_FACTOR_ONE;
    case BlendFactor::srcColour: return VK_BLEND_FACTOR_SRC_COLOR;
    case BlendFactor::invSrcColour: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case BlendFactor::srcAlpha: return VK_BLEND_FACTOR_SRC_ALPHA;
    case BlendFactor::invSrcAlpha: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case BlendFactor::dstAlpha: return VK_BLEND_FACTOR_DST_ALPHA;
    case BlendFactor::invDstAlpha: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case BlendFactor::dstColour: return VK_BLEND_FACTOR_DST_COLOR;
    case BlendFactor::invDstColour: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case BlendFactor::srcAlphaSaturate: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    case BlendFactor::constant: return VK_BLEND_FACTOR_CONSTANT_COLOR;
    case BlendFactor::invConstant: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case BlendFactor::src1Colour: return VK_BLEND_FACTOR_SRC1_COLOR;
    case BlendFactor::invSrc1Colour: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
    case BlendFactor::src1Alpha: return VK_BLEND_FACTOR_SRC1_ALPHA;
    case BlendFactor::invSrc1Alpha: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
    }
    return VK_BLEND_FACTOR_ONE;
}

VkBlendOp vkBlendOp(BlendOp op)
{
    switch (op)
    {
    case BlendOp::add: return VK_BLEND_OP_ADD;
    case BlendOp::subtract: return VK_BLEND_OP_SUBTRACT;
    case BlendOp::reverseSubtract: return VK_BLEND_OP_REVERSE_SUBTRACT;
    case BlendOp::min: return VK_BLEND_OP_MIN;
    case BlendOp::max: return VK_BLEND_OP_MAX;
    }
    return VK_BLEND_OP_ADD;
}

// CompareOp and StencilOp list their values in Vulkan's order.
VkCompareOp vkCompare(CompareOp op)
{
    return static_cast<VkCompareOp>(op);
}
static_assert(static_cast<int>(CompareOp::always) == VK_COMPARE_OP_ALWAYS, "CompareOp order");

VkStencilOp vkStencil(StencilOp op)
{
    return static_cast<VkStencilOp>(op);
}
static_assert(static_cast<int>(StencilOp::decrementWrap) == VK_STENCIL_OP_DECREMENT_AND_WRAP, "StencilOp order");

VkStencilOpState vkStencilFace(const StencilFace& f)
{
    VkStencilOpState s{};
    s.failOp = vkStencil(f.fail);
    s.passOp = vkStencil(f.pass);
    s.depthFailOp = vkStencil(f.depthFail);
    s.compareOp = vkCompare(f.compare);
    s.compareMask = s.writeMask = 0xFF;  // dynamic; set while drawing
    return s;
}

// The cache key: every field that makes a pipeline different, in a fixed order. The name is left
// out.
std::string keyOf(const PipelineDesc& d)
{
    std::string k;
    auto add = [&k](const void* p, size_t n) { k.append(static_cast<const char*>(p), n); };
    auto addString = [&](const char* s) {
        if (s)
            k.append(s);
        k.push_back('\0');
    };
    auto addValue = [&](auto v) { add(&v, sizeof(v)); };
    addString(d.module);
    addString(d.vertexEntry);
    addString(d.fragmentEntry);
    addValue(d.bindingCount);
    for (uint32_t i = 0; i < d.bindingCount && i < kMaxVertexBindings; ++i)
    {
        addValue(d.bindings[i].stride);
        addValue(d.bindings[i].perInstance);
    }
    addValue(d.attributeCount);
    for (uint32_t i = 0; i < d.attributeCount && i < kMaxVertexAttributes; ++i)
    {
        const VertexAttribute& a = d.attributes[i];
        addValue(a.location);
        addValue(a.binding);
        addValue(a.format);
        addValue(a.offset);
    }
    addValue(d.topology);
    addValue(d.cull);
    addValue(d.frontFace);
    addValue(d.colourCount);
    for (uint32_t i = 0; i < d.colourCount && i < kMaxColourTargets; ++i)
    {
        const BlendState& b = d.blend[i];
        addValue(d.colourFormats[i]);
        addValue(b.enable);
        addValue(b.writeMask);
        if (b.enable)
        {
            addValue(b.srcColour);
            addValue(b.dstColour);
            addValue(b.colourOp);
            addValue(b.srcAlpha);
            addValue(b.dstAlpha);
            addValue(b.alphaOp);
        }
    }
    addValue(d.depthFormat);
    const DepthStencilState& ds = d.depthStencil;
    addValue(ds.depthTest);
    addValue(ds.depthWrite);
    addValue(ds.depthCompare);
    addValue(ds.stencilTest);
    for (const StencilFace* f : {&ds.front, &ds.back})
    {
        addValue(f->fail);
        addValue(f->depthFail);
        addValue(f->pass);
        addValue(f->compare);
    }
    return k;
}

} // namespace

VkShaderModule Device::Impl::module(const char* name)
{
    auto found = modules.find(name);
    if (found != modules.end())
        return found->second;
    const ShaderModuleData* data = pack ? pack->find(name) : nullptr;
    if (!data)
    {
        logf("shader pack %s has no module '%s'", pack ? pack->path().c_str() : "(none)", name);
        return VK_NULL_HANDLE;
    }
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = data->wordCount * sizeof(uint32_t);
    info.pCode = data->words;
    VkShaderModule m = VK_NULL_HANDLE;
    if (!check(vkCreateShaderModule(device, &info, nullptr, &m), "vkCreateShaderModule"))
        return VK_NULL_HANDLE;
    modules.emplace(name, m);
    return m;
}

void Device::Impl::destroyPipelines()
{
    for (VkPipeline p : pipelines)
        vkDestroyPipeline(device, p, nullptr);
    pipelines.clear();
    pipelineIsCompute.clear();
    pipelineKeys.clear();
    for (auto& m : modules)
        vkDestroyShaderModule(device, m.second, nullptr);
    modules.clear();
}

Pipeline Device::createPipeline(const PipelineDesc& desc)
{
    Impl& d = *impl_;
    const char* name = desc.name ? desc.name : "(unnamed)";
    auto refuse = [name](const char* why) {
        logf("createPipeline %s: %s", name, why);
        return Pipeline();
    };
    if (!desc.module || !desc.vertexEntry)
        return refuse("no module or vertex entry point");
    if (desc.bindingCount > kMaxVertexBindings || desc.attributeCount > kMaxVertexAttributes ||
        desc.colourCount > kMaxColourTargets)
        return refuse("more bindings, attributes or colour targets than the layer allows");
    for (uint32_t i = 0; i < desc.attributeCount; ++i)
        if (desc.attributes[i].binding >= desc.bindingCount)
            return refuse("an attribute of a binding that is not described");
    for (uint32_t i = 0; i < desc.colourCount; ++i)
        if (!formatInfo(desc.colourFormats[i]) || formatInfo(desc.colourFormats[i])->depth)
            return refuse("a colour target without a colour format");
    if (desc.depthFormat != Format::undefined && !formatInfo(desc.depthFormat)->depth)
        return refuse("a depth format that is not one");

    const std::string key = keyOf(desc);
    auto cached = d.pipelineKeys.find(key);
    if (cached != d.pipelineKeys.end())
        return Pipeline{cached->second};

    const VkShaderModule module = d.module(desc.module);
    if (!module)
        return refuse("no shader module");

    VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                 {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = module;
    stages[0].pName = desc.vertexEntry;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = module;
    stages[1].pName = desc.fragmentEntry;

    VkVertexInputBindingDescription bindings[kMaxVertexBindings];
    for (uint32_t i = 0; i < desc.bindingCount; ++i)
        bindings[i] = {i, desc.bindings[i].stride,
                       desc.bindings[i].perInstance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attributes[kMaxVertexAttributes];
    for (uint32_t i = 0; i < desc.attributeCount; ++i)
    {
        const VertexAttribute& a = desc.attributes[i];
        attributes[i] = {a.location, a.binding, vkVertexFormat(a.format), a.offset};
    }
    VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertexInput.vertexBindingDescriptionCount = desc.bindingCount;
    vertexInput.pVertexBindingDescriptions = bindings;
    vertexInput.vertexAttributeDescriptionCount = desc.attributeCount;
    vertexInput.pVertexAttributeDescriptions = attributes;

    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = vkTopology(desc.topology);
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = desc.cull == CullMode::front  ? VK_CULL_MODE_FRONT_BIT
                      : desc.cull == CullMode::back ? VK_CULL_MODE_BACK_BIT
                                                    : VK_CULL_MODE_NONE;
    raster.frontFace = desc.frontFace == FrontFace::clockwise ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    if (desc.depthBiasConstant != 0.0f || desc.depthBiasSlope != 0.0f)
    {
        raster.depthBiasEnable = VK_TRUE;
        raster.depthBiasConstantFactor = desc.depthBiasConstant;
        raster.depthBiasSlopeFactor = desc.depthBiasSlope;
        raster.depthBiasClamp = desc.depthBiasClamp;
    }
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    const DepthStencilState& ds = desc.depthStencil;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = ds.depthTest;
    depth.depthWriteEnable = ds.depthWrite;
    depth.depthCompareOp = vkCompare(ds.depthCompare);
    depth.stencilTestEnable = ds.stencilTest;
    depth.front = vkStencilFace(ds.front);
    depth.back = vkStencilFace(ds.back);
    depth.maxDepthBounds = 1.0f;

    VkPipelineColorBlendAttachmentState blendStates[kMaxColourTargets];
    for (uint32_t i = 0; i < desc.colourCount; ++i)
    {
        const BlendState& b = desc.blend[i];
        VkPipelineColorBlendAttachmentState& s = blendStates[i];
        s = VkPipelineColorBlendAttachmentState{};
        s.blendEnable = b.enable;
        s.srcColorBlendFactor = vkBlend(b.srcColour);
        s.dstColorBlendFactor = vkBlend(b.dstColour);
        s.colorBlendOp = vkBlendOp(b.colourOp);
        s.srcAlphaBlendFactor = vkBlend(b.srcAlpha);
        s.dstAlphaBlendFactor = vkBlend(b.dstAlpha);
        s.alphaBlendOp = vkBlendOp(b.alphaOp);
        s.colorWriteMask = b.writeMask & kWriteAll;  // the same bits as VK_COLOR_COMPONENT_*
    }
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = desc.colourCount;
    blend.pAttachments = blendStates;

    const VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                                            VK_DYNAMIC_STATE_STENCIL_REFERENCE,
                                            VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
                                            VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_BLEND_CONSTANTS};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = sizeof(dynamicStates) / sizeof(dynamicStates[0]);
    dynamic.pDynamicStates = dynamicStates;

    VkFormat colourFormats[kMaxColourTargets];
    for (uint32_t i = 0; i < desc.colourCount; ++i)
        colourFormats[i] = vkFormat(desc.colourFormats[i]);
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = desc.colourCount;
    rendering.pColorAttachmentFormats = colourFormats;
    if (desc.depthFormat != Format::undefined)
    {
        rendering.depthAttachmentFormat = vkFormat(desc.depthFormat);
        if (formatInfo(desc.depthFormat)->stencil)
            rendering.stencilAttachmentFormat = rendering.depthAttachmentFormat;
    }

    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &rendering;
    info.stageCount = desc.fragmentEntry ? 2 : 1;
    info.pStages = stages;
    info.pVertexInputState = &vertexInput;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = d.pipelineLayout;
    if (d.executableStatistics)
        info.flags |= VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR;
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (!check(vkCreateGraphicsPipelines(d.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline),
               "vkCreateGraphicsPipelines"))
        return refuse("Vulkan refused it");
    d.logPipelineStatistics(pipeline, name);
    d.nameObject(VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<uint64_t>(pipeline), desc.name);
    d.pipelines.push_back(pipeline);
    d.pipelineIsCompute.push_back(0);
    const uint32_t index = static_cast<uint32_t>(d.pipelines.size());
    d.pipelineKeys.emplace(key, index);
    if (d.presented)
        logf("pipeline %s made after the first present (%zu pipelines)", name, d.pipelines.size());
    return Pipeline{index};
}

Pipeline Device::createComputePipeline(const ComputePipelineDesc& desc)
{
    Impl& d = *impl_;
    const char* name = desc.name ? desc.name : "(unnamed)";
    if (!desc.module || !desc.entry)
    {
        logf("createComputePipeline %s: no module or entry point", name);
        return Pipeline();
    }
    // Graphics keys start with the module and two entry names; a leading 'c' and a NUL keep the
    // two kinds apart.
    std::string key = "c";
    key.push_back('\0');
    key.append(desc.module);
    key.push_back('\0');
    key.append(desc.entry);
    auto cached = d.pipelineKeys.find(key);
    if (cached != d.pipelineKeys.end())
        return Pipeline{cached->second};

    const VkShaderModule module = d.module(desc.module);
    if (!module)
    {
        logf("createComputePipeline %s: no shader module", name);
        return Pipeline();
    }
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = module;
    info.stage.pName = desc.entry;
    info.layout = d.pipelineLayout;
    if (d.executableStatistics)
        info.flags |= VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR;
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (!check(vkCreateComputePipelines(d.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline),
               "vkCreateComputePipelines"))
    {
        logf("createComputePipeline %s: Vulkan refused it", name);
        return Pipeline();
    }
    d.logPipelineStatistics(pipeline, name);
    d.nameObject(VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<uint64_t>(pipeline), desc.name);
    d.pipelines.push_back(pipeline);
    d.pipelineIsCompute.push_back(1);
    const uint32_t index = static_cast<uint32_t>(d.pipelines.size());
    d.pipelineKeys.emplace(key, index);
    if (d.presented)
        logf("pipeline %s made after the first present (%zu pipelines)", name, d.pipelines.size());
    return Pipeline{index};
}

void Device::Impl::logPipelineStatistics(VkPipeline pipeline, const char* name)
{
    if (!executableStatistics || !executableProperties)
        return;
    VkPipelineInfoKHR pinfo{VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR};
    pinfo.pipeline = pipeline;
    uint32_t count = 0;
    if (executableProperties(device, &pinfo, &count, nullptr) != VK_SUCCESS)
        return;
    std::vector<VkPipelineExecutablePropertiesKHR> props(count, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR});
    executableProperties(device, &pinfo, &count, props.data());
    for (uint32_t i = 0; i < count; ++i)
    {
        VkPipelineExecutableInfoKHR einfo{VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR};
        einfo.pipeline = pipeline;
        einfo.executableIndex = i;
        uint32_t statCount = 0;
        if (executableStatistics(device, &einfo, &statCount, nullptr) != VK_SUCCESS)
            continue;
        std::vector<VkPipelineExecutableStatisticKHR> stats(statCount, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR});
        executableStatistics(device, &einfo, &statCount, stats.data());
        std::string line;
        for (const VkPipelineExecutableStatisticKHR& st : stats)
        {
            char value[64];
            switch (st.format)
            {
            case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR:
                std::snprintf(value, sizeof(value), "%s", st.value.b32 ? "yes" : "no");
                break;
            case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR:
                std::snprintf(value, sizeof(value), "%lld", static_cast<long long>(st.value.i64));
                break;
            case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR:
                std::snprintf(value, sizeof(value), "%llu", static_cast<unsigned long long>(st.value.u64));
                break;
            default:
                std::snprintf(value, sizeof(value), "%g", st.value.f64);
                break;
            }
            line += line.empty() ? "" : ", ";
            line += st.name;
            line += " ";
            line += value;
        }
        logf("pipeline stats %s %s: %s", name, props[i].name, line.c_str());
    }
}

} // namespace gfx
} // namespace rendvk
