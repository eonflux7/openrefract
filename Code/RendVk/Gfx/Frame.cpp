// rend-rewrite: frames, passes and the command list (Device.h, Commands.h).
//
// A frame is one command buffer, recorded from beginFrame to present and submitted after the
// uploads recorded meanwhile. The swapchain image is acquired when the first pass that draws into
// it begins, so a frame that only draws offscreen never waits for the display. Layouts are tracked
// per texture (TextureRecord::layout) and changed with conservative barriers at pass and copy
// boundaries.
#include "DeviceImpl.h"
#include "Timing.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

namespace rendvk {
namespace gfx {

namespace {

bool isDepthLayout(VkImageLayout layout)
{
    return layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
}

VkAttachmentLoadOp vkLoad(LoadOp op)
{
    switch (op)
    {
    case LoadOp::load: return VK_ATTACHMENT_LOAD_OP_LOAD;
    case LoadOp::clear: return VK_ATTACHMENT_LOAD_OP_CLEAR;
    case LoadOp::discard: return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    }
    return VK_ATTACHMENT_LOAD_OP_LOAD;
}

// A barrier from every earlier command to every later one, changing the layout. Conservative on
// purpose: the menu and the first maps do not need finer synchronisation, and the validation
// layer's synchronisation checks accept it.
VkImageMemoryBarrier2 fullBarrier(VkImage image, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to)
{
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
    return b;
}

void cmdImageBarrier(VkCommandBuffer cmd, const VkImageMemoryBarrier2& b)
{
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &dep);
}

// The part of `r` inside a `width` x `height` area; empty if none is.
VkRect2D clip(const Rect& r, VkExtent2D area)
{
    const int64_t x0 = std::max<int64_t>(r.x, 0);
    const int64_t y0 = std::max<int64_t>(r.y, 0);
    const int64_t x1 = std::min<int64_t>(int64_t(r.x) + r.width, area.width);
    const int64_t y1 = std::min<int64_t>(int64_t(r.y) + r.height, area.height);
    VkRect2D out{{0, 0}, {0, 0}};
    if (x1 > x0 && y1 > y0)
        out = {{int32_t(x0), int32_t(y0)}, {uint32_t(x1 - x0), uint32_t(y1 - y0)}};
    return out;
}

} // namespace

bool Device::Impl::warnOnce(const std::string& text)
{
    if (std::find(warned.begin(), warned.end(), text) != warned.end())
        return false;
    warned.push_back(text);
    logf("%s (logged once)", text.c_str());
    return true;
}

void Device::Impl::transition(TextureRecord& t, VkImageLayout layout)
{
    if (t.layout == layout && layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && !isDepthLayout(layout))
        return;
    // Attachment to attachment still needs the barrier: it orders the earlier pass's writes before
    // the next pass's loads.
    const FormatInfo& fi = *formatInfo(t.desc.format);
    cmdImageBarrier(frames[frameIndex].cmd, fullBarrier(t.image, aspectOf(fi), t.layout, layout));
    t.layout = layout;
}

VkImageView Device::Impl::attachmentView(TextureRecord& t, uint32_t mip, uint32_t layer)
{
    // The sampled view, if any, spans every mip level and shows one aspect; an attachment is one
    // mip level and layer with every aspect.
    const uint32_t index = mip * t.desc.layers + layer;
    if (t.attachmentViews.size() <= index)
        t.attachmentViews.resize(t.desc.mipLevels * t.desc.layers, VK_NULL_HANDLE);
    VkImageView& view = t.attachmentViews[index];
    if (view)
        return view;
    VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    v.image = t.image;
    v.viewType = VK_IMAGE_VIEW_TYPE_2D;
    v.format = vkFormat(t.desc.format);
    v.subresourceRange = {aspectOf(*formatInfo(t.desc.format)), mip, 1, layer, 1};
    if (!check(vkCreateImageView(device, &v, nullptr, &view), "vkCreateImageView (target)"))
        view = VK_NULL_HANDLE;
    return view;
}

bool Device::Impl::acquire()
{
    if (image != UINT32_MAX)
        return true;
    if (acquireTried)
        return false;
    acquireTried = true;
    if (rebuild)
    {
        if (!buildSwapchain())
            return false;
        rebuild = false;
    }
    if (!swapchain)
    {
        rebuild = true;  // minimised: look again next frame
        return false;
    }
    uint32_t index = 0;
    VkResult r;
    {
        TimerWait wait(timer);
        r = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, frames[frameIndex].acquired, VK_NULL_HANDLE,
                                  &index);
    }
    if (r == VK_ERROR_OUT_OF_DATE_KHR)
    {
        rebuild = true;
        return false;
    }
    if (r == VK_SUBOPTIMAL_KHR)
        rebuild = true;  // the image is still usable this frame
    else if (!check(r, "vkAcquireNextImageKHR"))
        return false;
    image = index;
    imageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    return true;
}

CommandList* Device::beginFrame()
{
    Impl& d = *impl_;
    if (d.recording)
        return &d.commands;
    if (!d.openFrame())
        return nullptr;
    Impl::Frame& f = d.frames[d.frameIndex];
    vkResetCommandPool(d.device, f.pool, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (!check(vkBeginCommandBuffer(f.cmd, &begin), "vkBeginCommandBuffer"))
        return nullptr;
    d.bindTable(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS);
    d.bindTable(f.cmd, VK_PIPELINE_BIND_POINT_COMPUTE);
    if (d.timer)
        d.timer->beginCommands(f.cmd, d.frameIndex, true);
    d.recording = true;
    d.image = UINT32_MAX;
    d.acquireTried = false;
    d.acquireWaited = false;
    d.pass = Impl::PassState();
    return &d.commands;
}

void Device::Impl::endPass()
{
    if (!pass.open)
        return;
    Frame& f = frames[frameIndex];
    if (!pass.skipped)
    {
        vkCmdEndRendering(f.cmd);
        if (timer)
            timer->endPass(f.cmd, frameIndex);
        // Sampled targets go back to their resting layout, so any later draw can sample them.
        for (uint32_t i = 0; i < pass.colourCount; ++i)
            if (!pass.colourIsSwapchain[i])
                if (TextureRecord* t = textures.get(pass.colour[i]))
                    if (has(t->desc.usage, TextureUsage::sampled))
                        transition(*t, restLayout(t->desc));
        if (TextureRecord* t = textures.get(pass.depth))
            if (has(t->desc.usage, TextureUsage::sampled))
                transition(*t, restLayout(t->desc));
    }
    pass = PassState();
}

uint64_t Device::Impl::submitFrame(bool present)
{
    Frame& f = frames[frameIndex];
    if (timer)
        timer->endCommands(f.cmd, frameIndex);
    if (!check(vkEndCommandBuffer(f.cmd), "vkEndCommandBuffer"))
        return 0;
    // Uploads recorded since the last submission go first, so this one sees them.
    if (!submitUploads())
        return 0;

    const uint64_t serial = submitted + 1;
    const bool waitAcquire = image != UINT32_MAX && !acquireWaited;
    VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    wait.semaphore = f.acquired;
    wait.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    // The present waits on the binary semaphore; the timeline marks the submission's serial.
    VkSemaphoreSubmitInfo signal[2] = {{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO},
                                       {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}};
    signal[0].semaphore = timeline;
    signal[0].value = serial;
    signal[0].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    if (present)
    {
        signal[1].semaphore = rendered[image];
        signal[1].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    }
    VkCommandBufferSubmitInfo cmd{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cmd.commandBuffer = f.cmd;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.waitSemaphoreInfoCount = waitAcquire ? 1 : 0;
    submit.pWaitSemaphoreInfos = &wait;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &cmd;
    submit.signalSemaphoreInfoCount = present ? 2 : 1;
    submit.pSignalSemaphoreInfos = signal;
    if (!check(vkQueueSubmit2(queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit2"))
        return 0;
    acquireWaited = acquireWaited || waitAcquire;
    submitted = serial;
    f.serial = serial;
    // Garbage released while the frame was recorded waits for this submission.
    for (Garbage& g : garbage)
        if (g.serial == kPendingFrameSerial)
            g.serial = serial;
    return serial;
}

void Device::Impl::swapchainTransition(VkImageLayout layout)
{
    VkImageMemoryBarrier2 b = fullBarrier(images[image], VK_IMAGE_ASPECT_COLOR_BIT, imageLayout, layout);
    if (layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)
    {
        b.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
        b.dstAccessMask = VK_ACCESS_2_NONE;
    }
    else if (imageLayout == VK_IMAGE_LAYOUT_UNDEFINED)
        b.srcAccessMask = VK_ACCESS_2_NONE;  // the acquire semaphore is waited at all commands
    cmdImageBarrier(frames[frameIndex].cmd, b);
    imageLayout = layout;
}

bool Device::present()
{
    Impl& d = *impl_;
    if (!d.recording)
    {
        // Nothing to show. Transient memory taken without a frame is dropped.
        if (d.frameOpen)
            d.discardFrame();
        if (!d.submitUploads())
            return false;
        d.collect();
        return true;
    }
    d.endPass();
    const bool show = d.image != UINT32_MAX;
    if (show)
        d.swapchainTransition(VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    d.recording = false;
    const uint32_t slot = d.frameIndex;
    const uint64_t serial = d.submitFrame(show);
    if (!serial)
        return false;
    d.frameOpen = false;
    d.frameIndex = (d.frameIndex + 1) % kFramesInFlight;
    d.collect();

    if (!show)
    {
        if (d.timer)
            d.timer->presented(slot);
        return true;
    }
    const uint32_t image = d.image;
    d.image = UINT32_MAX;
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &d.rendered[image];
    present.swapchainCount = 1;
    present.pSwapchains = &d.swapchain;
    present.pImageIndices = &image;
    VkResult r;
    {
        TimerWait wait(d.timer);
        r = vkQueuePresentKHR(d.queue, &present);
    }
    if (d.timer)
        d.timer->presented(slot);
    if (r == VK_ERROR_OUT_OF_DATE_KHR)
    {
        d.rebuild = true;
        return true;
    }
    if (r == VK_SUBOPTIMAL_KHR)
        d.rebuild = true;  // presented, but rebuild before the next acquire
    else if (!check(r, "vkQueuePresentKHR"))
        return false;
    ++d.presented;
    return true;
}

bool Device::finish()
{
    Impl& d = *impl_;
    if (!d.recording)
    {
        waitIdle();
        return true;
    }
    d.endPass();
    const uint64_t serial = d.submitFrame(false);
    if (!serial)
        return false;
    {
        TimerWait wait(d.timer);
        if (!d.waitFor(serial))
            return false;
    }
    d.collect();
    // Recording goes on in the same slot: its command buffer is done, so it can be reset.
    Impl::Frame& f = d.frames[d.frameIndex];
    vkResetCommandPool(d.device, f.pool, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (!check(vkBeginCommandBuffer(f.cmd, &begin), "vkBeginCommandBuffer"))
    {
        d.recording = false;
        return false;
    }
    d.bindTable(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS);
    d.bindTable(f.cmd, VK_PIPELINE_BIND_POINT_COMPUTE);
    if (d.timer)
        d.timer->beginCommands(f.cmd, d.frameIndex, false);
    return true;
}

Format Device::swapchainFormat() const
{
    return formatFromVk(impl_->format);
}

void Device::swapchainExtent(uint32_t& width, uint32_t& height) const
{
    width = impl_->swapchain ? impl_->extent.width : 0;
    height = impl_->swapchain ? impl_->extent.height : 0;
}

// ------------------------------------------------------------------------------- CommandList

bool CommandList::beginPass(const PassDesc& desc)
{
    Device::Impl& d = d_;
    const std::string name = desc.name ? desc.name : "(unnamed)";
    if (d.pass.open)
    {
        d.warnOnce("beginPass " + name + ": a pass is open; ending it first");
        d.endPass();
    }
    auto refuse = [&](const char* why) {
        d.warnOnce("beginPass " + name + ": " + why + "; the pass is skipped");
        d.pass.open = true;
        d.pass.skipped = true;
        return false;
    };
    if (desc.colourCount > kMaxColourTargets)
        return refuse("too many colour targets");
    if (desc.colourCount == 0 && !desc.depth.texture)
        return refuse("no attachments");

    // Resolve the attachments and the render area before recording anything.
    bool usesSwapchain = false;
    for (uint32_t i = 0; i < desc.colourCount; ++i)
        usesSwapchain = usesSwapchain || desc.colour[i].swapchain;
    if (usesSwapchain && !d.acquire())
    {
        d.pass.open = true;
        d.pass.skipped = true;  // minimised or out of date: not an error
        return false;
    }
    TextureRecord* colour[kMaxColourTargets] = {};
    VkExtent2D sizes[kMaxColourTargets + 1] = {};
    for (uint32_t i = 0; i < desc.colourCount; ++i)
    {
        if (desc.colour[i].swapchain)
        {
            sizes[i] = d.extent;
            continue;
        }
        colour[i] = d.textures.get(desc.colour[i].texture);
        if (!colour[i])
            return refuse("a stale colour target");
        const TextureDesc& td = colour[i]->desc;
        if (!has(td.usage, TextureUsage::colorTarget) || td.type == TextureType::tex3D)
            return refuse("a colour target that is not a 2D or cube texture made with colorTarget");
        if (desc.colour[i].mip >= td.mipLevels || desc.colour[i].layer >= td.layers)
            return refuse("a colour target's mip level or layer outside the texture");
        sizes[i] = {std::max(td.width >> desc.colour[i].mip, 1u), std::max(td.height >> desc.colour[i].mip, 1u)};
    }
    TextureRecord* depth = nullptr;
    if (desc.depth.texture)
    {
        depth = d.textures.get(desc.depth.texture);
        if (!depth)
            return refuse("a stale depth target");
        if (!has(depth->desc.usage, TextureUsage::depthTarget))
            return refuse("a depth target that was not made with depthTarget");
        if (desc.depth.readOnly && (desc.depth.depthLoad != LoadOp::load || desc.depth.stencilLoad != LoadOp::load))
            return refuse("a read-only depth target that is not loaded");
        if (desc.depth.layer >= depth->desc.layers)
            return refuse("a depth target's layer outside the texture");
        sizes[desc.colourCount] = {depth->desc.width, depth->desc.height};
    }
    const VkExtent2D area = sizes[0];  // the first colour target's, else the depth target's
    for (uint32_t i = 0; i < desc.colourCount + (depth ? 1u : 0u); ++i)
        if (sizes[i].width < area.width || sizes[i].height < area.height)
            return refuse("an attachment smaller than the render area");

    VkCommandBuffer cmd = d.frames[d.frameIndex].cmd;
    VkRenderingAttachmentInfo colourInfo[kMaxColourTargets];
    for (uint32_t i = 0; i < desc.colourCount; ++i)
    {
        const ColourAttachment& a = desc.colour[i];
        VkRenderingAttachmentInfo& info = colourInfo[i];
        info = VkRenderingAttachmentInfo{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        if (a.swapchain)
        {
            d.swapchainTransition(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            info.imageView = d.views[d.image];
        }
        else
        {
            const VkImageView view = d.attachmentView(*colour[i], a.mip, a.layer);
            if (!view)
                return refuse("no view for a colour target");
            d.transition(*colour[i], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            info.imageView = view;
        }
        info.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        info.loadOp = vkLoad(a.load);
        info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        info.clearValue.color = {{a.clear.r, a.clear.g, a.clear.b, a.clear.a}};
        d.pass.colour[i] = a.texture;
        d.pass.colourIsSwapchain[i] = a.swapchain;
    }

    VkRenderingAttachmentInfo depthInfo{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    VkRenderingAttachmentInfo stencilInfo{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    bool stencil = false;
    if (depth)
    {
        const FormatInfo& fi = *formatInfo(depth->desc.format);
        stencil = fi.stencil;
        const VkImageView view = d.attachmentView(*depth, 0, desc.depth.layer);
        if (!view)
            return refuse("no view for a depth target");
        // A read-only target is bound in the layout a sampled depth target rests in (restLayout), so
        // the pass's draws can sample it; the barrier at the end of the pass that wrote it made those
        // writes visible.
        const VkImageLayout layout = desc.depth.readOnly ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                                         : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        d.transition(*depth, layout);
        depthInfo.imageView = view;
        depthInfo.imageLayout = layout;
        depthInfo.loadOp = vkLoad(desc.depth.depthLoad);
        depthInfo.storeOp = desc.depth.readOnly ? VK_ATTACHMENT_STORE_OP_NONE : VK_ATTACHMENT_STORE_OP_STORE;
        depthInfo.clearValue.depthStencil = {desc.depth.clearDepth, desc.depth.clearStencil};
        stencilInfo = depthInfo;
        stencilInfo.loadOp = vkLoad(desc.depth.stencilLoad);
        d.pass.depth = desc.depth.texture;
    }

    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea = {{0, 0}, area};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = desc.colourCount;
    rendering.pColorAttachments = colourInfo;
    rendering.pDepthAttachment = depth ? &depthInfo : nullptr;
    rendering.pStencilAttachment = stencil ? &stencilInfo : nullptr;
    if (d.timer)
        d.timer->beginPass(cmd, d.frameIndex, name);
    vkCmdBeginRendering(cmd, &rendering);

    d.pass.open = true;
    d.pass.skipped = false;
    d.pass.area = area;
    d.pass.colourCount = desc.colourCount;
    d.pass.stencil = stencil;
    d.pass.name = name;
    const VkViewport viewport{0.0f, 0.0f, float(area.width), float(area.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, area};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    return true;
}

void CommandList::endPass()
{
    d_.endPass();
}

bool CommandList::inPass() const
{
    return d_.pass.open;
}

void CommandList::renderArea(uint32_t& width, uint32_t& height) const
{
    const bool live = d_.pass.open && !d_.pass.skipped;
    width = live ? d_.pass.area.width : 0;
    height = live ? d_.pass.area.height : 0;
}

namespace {

// True if draw state may be recorded now: a pass is open and not skipped.
bool drawable(Device::Impl& d, const char* what)
{
    if (!d.pass.open)
    {
        d.warnOnce(std::string(what) + " outside a pass; skipped");
        return false;
    }
    return !d.pass.skipped;
}

} // namespace

void CommandList::clear(const ClearValues& values, const Rect* rects, uint32_t rectCount)
{
    Device::Impl& d = d_;
    if (!drawable(d, "clear"))
        return;
    VkClearAttachment attachments[kMaxColourTargets + 1];
    uint32_t count = 0;
    if (values.colour)
        for (uint32_t i = 0; i < d.pass.colourCount; ++i)
        {
            VkClearAttachment& a = attachments[count++];
            a.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            a.colorAttachment = i;
            a.clearValue.color = {{values.colourValue.r, values.colourValue.g, values.colourValue.b,
                                   values.colourValue.a}};
        }
    VkImageAspectFlags ds = 0;
    if (values.depth && d.pass.depth)
        ds |= VK_IMAGE_ASPECT_DEPTH_BIT;
    if (values.stencil && d.pass.stencil)
        ds |= VK_IMAGE_ASPECT_STENCIL_BIT;
    if (ds)
    {
        VkClearAttachment& a = attachments[count++];
        a.aspectMask = ds;
        a.colorAttachment = 0;
        a.clearValue.depthStencil = {values.depthValue, values.stencilValue};
    }
    if (!count)
        return;

    std::vector<VkClearRect> clipped;
    if (rectCount == 0)
        clipped.push_back({{{0, 0}, d.pass.area}, 0, 1});
    for (uint32_t i = 0; i < rectCount; ++i)
    {
        const VkRect2D r = clip(rects[i], d.pass.area);
        if (r.extent.width && r.extent.height)
            clipped.push_back({r, 0, 1});
    }
    if (!clipped.empty())
        vkCmdClearAttachments(d.frames[d.frameIndex].cmd, count, attachments, uint32_t(clipped.size()),
                              clipped.data());
}

void CommandList::setViewport(const Viewport& v)
{
    Device::Impl& d = d_;
    if (!drawable(d, "setViewport"))
        return;
    if (!(v.width > 0.0f) || v.height == 0.0f)
    {
        d.warnOnce("setViewport: an empty viewport; skipped");
        return;
    }
    const VkViewport viewport{v.x, v.y, v.width, v.height, v.minDepth, v.maxDepth};
    vkCmdSetViewport(d.frames[d.frameIndex].cmd, 0, 1, &viewport);
}

void CommandList::setScissor(const Rect& rect)
{
    Device::Impl& d = d_;
    if (!drawable(d, "setScissor"))
        return;
    const VkRect2D r = clip(rect, d.pass.area);
    vkCmdSetScissor(d.frames[d.frameIndex].cmd, 0, 1, &r);
}

void CommandList::setPipeline(Pipeline pipeline)
{
    Device::Impl& d = d_;
    if (!pipeline || pipeline.index > d.pipelines.size() || d.pipelineIsCompute[pipeline.index - 1])
    {
        d.warnOnce("setPipeline: not a graphics pipeline handle; skipped");
        return;
    }
    vkCmdBindPipeline(d.frames[d.frameIndex].cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, d.pipelines[pipeline.index - 1]);
}

void CommandList::setStencil(uint8_t reference, uint8_t compareMask, uint8_t writeMask)
{
    VkCommandBuffer cmd = d_.frames[d_.frameIndex].cmd;
    vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, reference);
    vkCmdSetStencilCompareMask(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, compareMask);
    vkCmdSetStencilWriteMask(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, writeMask);
}

void CommandList::setBlendConstants(const Colour& c)
{
    const float values[4] = {c.r, c.g, c.b, c.a};
    vkCmdSetBlendConstants(d_.frames[d_.frameIndex].cmd, values);
}

void CommandList::pushConstants(const void* data, uint32_t size, uint32_t offset)
{
    Device::Impl& d = d_;
    if (!data || size == 0 || (size | offset) % 4 != 0 || offset + size > kPushConstantBytes)
    {
        d.warnOnce("pushConstants: a range outside the 128 bytes or not in whole words; skipped");
        return;
    }
    vkCmdPushConstants(d.frames[d.frameIndex].cmd, d.pipelineLayout, kPushStages, offset, size, data);
}

void CommandList::setVertexBuffer(uint32_t binding, Buffer buffer, uint64_t offset)
{
    Device::Impl& d = d_;
    const BufferRecord* r = d.buffers.get(buffer);
    if (!r || binding >= kMaxVertexBindings)
    {
        d.warnOnce("setVertexBuffer: a stale buffer or a binding past the last; skipped");
        return;
    }
    const VkDeviceSize at = offset;
    vkCmdBindVertexBuffers(d.frames[d.frameIndex].cmd, binding, 1, &r->buffer, &at);
}

void CommandList::setIndexBuffer(Buffer buffer, uint64_t offset, IndexType type)
{
    Device::Impl& d = d_;
    const BufferRecord* r = d.buffers.get(buffer);
    if (!r)
    {
        d.warnOnce("setIndexBuffer: a stale buffer; skipped");
        return;
    }
    vkCmdBindIndexBuffer(d.frames[d.frameIndex].cmd, r->buffer, offset,
                         type == IndexType::uint16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
}

void CommandList::draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance)
{
    if (drawable(d_, "draw") && vertexCount && instanceCount)
        vkCmdDraw(d_.frames[d_.frameIndex].cmd, vertexCount, instanceCount, firstVertex, firstInstance);
}

void CommandList::drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset,
                              uint32_t firstInstance)
{
    if (drawable(d_, "drawIndexed") && indexCount && instanceCount)
        vkCmdDrawIndexed(d_.frames[d_.frameIndex].cmd, indexCount, instanceCount, firstIndex, vertexOffset,
                         firstInstance);
}

void CommandList::drawIndexedIndirect(Buffer args, uint64_t argsOffset, Buffer count, uint64_t countOffset,
                                      uint32_t maxDraws)
{
    Device::Impl& d = d_;
    if (!drawable(d, "drawIndexedIndirect") || !maxDraws)
        return;
    const BufferRecord* a = d.buffers.get(args);
    const BufferRecord* c = d.buffers.get(count);
    if (!a || !c || argsOffset % 4 || countOffset % 4 || countOffset + 4 > c->size ||
        argsOffset + uint64_t(maxDraws) * sizeof(DrawIndexedArgs) > a->size)
    {
        d.warnOnce("drawIndexedIndirect: a stale buffer or a range outside it; skipped");
        return;
    }
    vkCmdDrawIndexedIndirectCount(d.frames[d.frameIndex].cmd, a->buffer, argsOffset, c->buffer, countOffset, maxDraws,
                                  sizeof(DrawIndexedArgs));
}

void CommandList::drawIndirect(Buffer args, uint64_t argsOffset, Buffer count, uint64_t countOffset, uint32_t maxDraws)
{
    Device::Impl& d = d_;
    if (!drawable(d, "drawIndirect") || !maxDraws)
        return;
    const BufferRecord* a = d.buffers.get(args);
    const BufferRecord* c = d.buffers.get(count);
    if (!a || !c || argsOffset % 4 || countOffset % 4 || countOffset + 4 > c->size ||
        argsOffset + uint64_t(maxDraws) * sizeof(DrawArgs) > a->size)
    {
        d.warnOnce("drawIndirect: a stale buffer or a range outside it; skipped");
        return;
    }
    vkCmdDrawIndirectCount(d.frames[d.frameIndex].cmd, a->buffer, argsOffset, c->buffer, countOffset, maxDraws,
                           sizeof(DrawArgs));
}

namespace {

// Everything earlier, of any stage, before everything later: the layer's conservative barrier for
// buffers that compute, fills and copies write (M3.9).
void memoryBarrier(VkCommandBuffer cmd)
{
    VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_2_HOST_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &dep);
}

} // namespace

void CommandList::dispatch(Pipeline pipeline, const void* push, uint32_t pushSize, uint32_t x, uint32_t y, uint32_t z,
                           const char* name)
{
    Device::Impl& d = d_;
    if (d.pass.open)
    {
        d.warnOnce("dispatch inside a pass; skipped");
        return;
    }
    if (!pipeline || pipeline.index > d.pipelines.size() || !d.pipelineIsCompute[pipeline.index - 1])
    {
        d.warnOnce("dispatch: not a compute pipeline handle; skipped");
        return;
    }
    if (pushSize > kPushConstantBytes || pushSize % 4 || (pushSize && !push))
    {
        d.warnOnce("dispatch: push constants past the 128 bytes or not in whole words; skipped");
        return;
    }
    if (!x || !y || !z)
        return;
    VkCommandBuffer cmd = d.frames[d.frameIndex].cmd;
    memoryBarrier(cmd);
    if (d.timer)
        d.timer->beginPass(cmd, d.frameIndex, name ? name : "dispatch");
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d.pipelines[pipeline.index - 1]);
    if (pushSize)
        vkCmdPushConstants(cmd, d.pipelineLayout, kPushStages, 0, pushSize, push);
    vkCmdDispatch(cmd, x, y, z);
    if (d.timer)
        d.timer->endPass(cmd, d.frameIndex);
    memoryBarrier(cmd);
}

void CommandList::beginTiming(const char* name)
{
    Device::Impl& d = d_;
    if (d.timer && !d.pass.skipped)
        d.timer->beginSpan(d.frames[d.frameIndex].cmd, d.frameIndex, name ? name : "span");
}

void CommandList::endTiming()
{
    Device::Impl& d = d_;
    if (d.timer && !d.pass.skipped)
        d.timer->endSpan(d.frames[d.frameIndex].cmd, d.frameIndex);
}

bool CommandList::fill(Buffer buffer, uint64_t offset, uint64_t size, uint32_t value)
{
    Device::Impl& d = d_;
    if (d.pass.open)
    {
        d.warnOnce("fill inside a pass; skipped");
        return false;
    }
    const BufferRecord* b = d.buffers.get(buffer);
    if (!b || offset % 4 || size % 4 || offset > b->size || size > b->size - offset)
    {
        logf("fill: a stale buffer or a range outside it or not in whole words");
        return false;
    }
    if (!size)
        return true;
    VkCommandBuffer cmd = d.frames[d.frameIndex].cmd;
    memoryBarrier(cmd);
    vkCmdFillBuffer(cmd, b->buffer, offset, size, value);
    memoryBarrier(cmd);
    return true;
}

bool CommandList::copy(Buffer src, uint64_t srcOffset, Buffer dst, uint64_t dstOffset, uint64_t size)
{
    Device::Impl& d = d_;
    if (d.pass.open)
    {
        d.warnOnce("copy inside a pass; skipped");
        return false;
    }
    const BufferRecord* s = d.buffers.get(src);
    const BufferRecord* t = d.buffers.get(dst);
    if (!s || !t || srcOffset > s->size || size > s->size - srcOffset || dstOffset > t->size ||
        size > t->size - dstOffset)
    {
        logf("copy: a stale buffer or a range outside one");
        return false;
    }
    if (!size)
        return true;
    VkCommandBuffer cmd = d.frames[d.frameIndex].cmd;
    memoryBarrier(cmd);
    const VkBufferCopy region{srcOffset, dstOffset, size};
    vkCmdCopyBuffer(cmd, s->buffer, t->buffer, 1, &region);
    memoryBarrier(cmd);
    return true;
}

bool CommandList::copyToBuffer(Texture texture, uint32_t mip, uint32_t layer, Buffer buffer, uint64_t offset)
{
    Device::Impl& d = d_;
    if (d.pass.open)
    {
        d.warnOnce("copyToBuffer inside a pass; skipped");
        return false;
    }
    TextureRecord* t = d.textures.get(texture);
    const BufferRecord* b = d.buffers.get(buffer);
    if (!t || !b)
    {
        logf("copyToBuffer: stale texture or buffer handle");
        return false;
    }
    const TextureDesc& desc = t->desc;
    const FormatInfo& fi = *formatInfo(desc.format);
    if (!has(desc.usage, TextureUsage::copySource) || mip >= desc.mipLevels || layer >= desc.layers || fi.depth)
    {
        logf("copyToBuffer: texture %u is not a colour copy source with mip %u layer %u", texture.index, mip, layer);
        return false;
    }
    const uint32_t w = std::max(desc.width >> mip, 1u);
    const uint32_t h = std::max(desc.height >> mip, 1u);
    const uint32_t depth = desc.type == TextureType::tex3D ? std::max(desc.depth >> mip, 1u) : 1u;
    const uint64_t size = uint64_t((w + fi.blockWidth - 1) / fi.blockWidth) * fi.blockBytes *
                          ((h + fi.blockHeight - 1) / fi.blockHeight) * depth;
    if (offset > b->size || size > b->size - offset)
    {
        logf("copyToBuffer: %llu bytes do not fit buffer %u at %llu", static_cast<unsigned long long>(size),
             buffer.index, static_cast<unsigned long long>(offset));
        return false;
    }
    const VkImageLayout rest = t->layout;
    d.transition(*t, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy region{};
    region.bufferOffset = offset;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, layer, 1};
    region.imageExtent = {w, h, depth};
    VkCommandBuffer cmd = d.frames[d.frameIndex].cmd;
    vkCmdCopyImageToBuffer(cmd, t->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b->buffer, 1, &region);
    // Back to where it rested; a readback buffer is visible to the host once the frame is done.
    d.transition(*t, rest == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : rest);
    VkMemoryBarrier2 host{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    host.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT | VK_ACCESS_2_MEMORY_READ_BIT;
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &host;
    vkCmdPipelineBarrier2(cmd, &dep);
    return true;
}

bool CommandList::copyToTexture(Buffer buffer, uint64_t offset, Texture texture, uint32_t mip, uint32_t layer)
{
    Device::Impl& d = d_;
    if (d.pass.open)
    {
        d.warnOnce("copyToTexture inside a pass; skipped");
        return false;
    }
    TextureRecord* t = d.textures.get(texture);
    const BufferRecord* b = d.buffers.get(buffer);
    if (!t || !b)
    {
        logf("copyToTexture: stale texture or buffer handle");
        return false;
    }
    const TextureDesc& desc = t->desc;
    const FormatInfo& fi = *formatInfo(desc.format);
    if (!has(desc.usage, TextureUsage::sampled) || mip >= desc.mipLevels || layer >= desc.layers || fi.depth)
    {
        logf("copyToTexture: texture %u is not a sampled colour texture with mip %u layer %u", texture.index, mip,
             layer);
        return false;
    }
    const uint32_t w = std::max(desc.width >> mip, 1u);
    const uint32_t h = std::max(desc.height >> mip, 1u);
    const uint32_t depth = desc.type == TextureType::tex3D ? std::max(desc.depth >> mip, 1u) : 1u;
    const uint64_t size = uint64_t((w + fi.blockWidth - 1) / fi.blockWidth) * fi.blockBytes *
                          ((h + fi.blockHeight - 1) / fi.blockHeight) * depth;
    if (offset > b->size || size > b->size - offset)
    {
        logf("copyToTexture: %llu bytes are not in buffer %u at %llu", static_cast<unsigned long long>(size),
             buffer.index, static_cast<unsigned long long>(offset));
        return false;
    }
    VkCommandBuffer cmd = d.frames[d.frameIndex].cmd;
    memoryBarrier(cmd);
    d.transition(*t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy region{};
    region.bufferOffset = offset;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, layer, 1};
    region.imageExtent = {w, h, depth};
    vkCmdCopyBufferToImage(cmd, b->buffer, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    d.transition(*t, restLayout(desc));
    return true;
}

bool CommandList::blit(const BlitRegion& src, const BlitRegion& dst, Filter filter)
{
    Device::Impl& d = d_;
    if (d.pass.open)
    {
        d.warnOnce("blit inside a pass; skipped");
        return false;
    }
    if ((src.swapchain || dst.swapchain) && !d.acquire())
        return false;  // no swapchain image this frame (minimised)
    if (src.swapchain && (d.imageLayout == VK_IMAGE_LAYOUT_UNDEFINED || !d.swapchainCopyable))
    {
        d.warnOnce(d.swapchainCopyable ? "blit from the swapchain before anything drew into it; skipped"
                                       : "blit: the surface does not allow copies from its images; skipped");
        return false;
    }
    if (src.swapchain && dst.swapchain)
    {
        logf("blit: source and destination are both the swapchain image");
        return false;
    }

    // Resolves one side: its image, format, extent and the texture record (null for the swapchain).
    struct Side
    {
        TextureRecord* t = nullptr;
        VkImage image = VK_NULL_HANDLE;
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkExtent2D extent{0, 0};
    };
    auto resolve = [&](const BlitRegion& r, bool source, Side& side) {
        if (r.swapchain)
        {
            side.image = d.images[d.image];
            side.format = d.format;
            side.extent = d.extent;
            return true;
        }
        side.t = d.textures.get(r.texture);
        if (!side.t)
        {
            logf("blit: stale texture handle %u/%u", r.texture.index, r.texture.generation);
            return false;
        }
        const TextureDesc& desc = side.t->desc;
        if (formatInfo(desc.format)->depth || desc.type == TextureType::tex3D || r.mip >= desc.mipLevels ||
            r.layer >= desc.layers)
        {
            logf("blit: texture %u is not a 2D colour texture with mip %u layer %u", r.texture.index, r.mip, r.layer);
            return false;
        }
        if (!has(desc.usage, source ? TextureUsage::copySource : TextureUsage::sampled))
        {
            logf("blit: texture %u was not made with %s", r.texture.index, source ? "copySource" : "sampled");
            return false;
        }
        side.image = side.t->image;
        side.format = vkFormat(desc.format);
        side.extent = {std::max(desc.width >> r.mip, 1u), std::max(desc.height >> r.mip, 1u)};
        return true;
    };
    Side s, t;
    if (!resolve(src, true, s) || !resolve(dst, false, t))
        return false;
    if (s.image == t.image)
    {
        logf("blit: source and destination are the same image");
        return false;
    }
    auto inside = [](const Rect& r, VkExtent2D e) {
        return r.x >= 0 && r.y >= 0 && r.width && r.height && uint64_t(r.x) + r.width <= e.width &&
               uint64_t(r.y) + r.height <= e.height;
    };
    if (!inside(src.rect, s.extent) || !inside(dst.rect, t.extent))
    {
        logf("blit: a rectangle is empty or reaches outside its image");
        return false;
    }
    VkFormatProperties sp, tp;
    vkGetPhysicalDeviceFormatProperties(d.gpu, s.format, &sp);
    vkGetPhysicalDeviceFormatProperties(d.gpu, t.format, &tp);
    const VkFormatFeatureFlags needSrc =
        VK_FORMAT_FEATURE_BLIT_SRC_BIT |
        (filter == Filter::linear ? VkFormatFeatureFlags(VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) : VkFormatFeatureFlags(0));
    if ((sp.optimalTilingFeatures & needSrc) != needSrc || !(tp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT))
    {
        d.warnOnce("blit between formats " + std::to_string(s.format) + " and " + std::to_string(t.format) +
                   " that this GPU cannot blit with this filter; skipped");
        return false;
    }

    const VkImageLayout srcRest = s.t ? s.t->layout : d.imageLayout;
    const VkImageLayout dstRest = t.t ? t.t->layout : d.imageLayout;
    if (s.t)
        d.transition(*s.t, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    else
        d.swapchainTransition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    if (t.t)
        d.transition(*t.t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    else
        d.swapchainTransition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    VkImageBlit region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, src.swapchain ? 0u : src.mip, src.swapchain ? 0u : src.layer, 1};
    region.srcOffsets[0] = {src.rect.x, src.rect.y, 0};
    region.srcOffsets[1] = {src.rect.x + int32_t(src.rect.width), src.rect.y + int32_t(src.rect.height), 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, dst.swapchain ? 0u : dst.mip, dst.swapchain ? 0u : dst.layer, 1};
    region.dstOffsets[0] = {dst.rect.x, dst.rect.y, 0};
    region.dstOffsets[1] = {dst.rect.x + int32_t(dst.rect.width), dst.rect.y + int32_t(dst.rect.height), 1};
    vkCmdBlitImage(d.frames[d.frameIndex].cmd, s.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t.image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region,
                   filter == Filter::linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);

    // Back to where each rested. A swapchain image that had not been drawn into stays a copy
    // destination; the next pass or the present moves it on.
    if (s.t)
        d.transition(*s.t, srcRest == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : srcRest);
    else
        d.swapchainTransition(srcRest);
    if (t.t)
        d.transition(*t.t, dstRest == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : dstRest);
    else if (dstRest != VK_IMAGE_LAYOUT_UNDEFINED)
        d.swapchainTransition(dstRest);
    return true;
}

bool CommandList::copySwapchainToBuffer(Buffer buffer, uint64_t offset)
{
    Device::Impl& d = d_;
    if (d.pass.open)
    {
        d.warnOnce("copySwapchainToBuffer inside a pass; skipped");
        return false;
    }
    if (d.image == UINT32_MAX || d.imageLayout == VK_IMAGE_LAYOUT_UNDEFINED)
        return false;
    if (!d.swapchainCopyable)
    {
        d.warnOnce("copySwapchainToBuffer: the surface does not allow copies from its images; skipped");
        return false;
    }
    const BufferRecord* b = d.buffers.get(buffer);
    const uint64_t size = uint64_t(d.extent.width) * d.extent.height * 4;
    if (!b || offset > b->size || size > b->size - offset)
    {
        logf("copySwapchainToBuffer: a stale buffer or one smaller than %llu bytes", static_cast<unsigned long long>(size));
        return false;
    }
    const VkImageLayout rest = d.imageLayout;
    d.swapchainTransition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy region{};
    region.bufferOffset = offset;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {d.extent.width, d.extent.height, 1};
    VkCommandBuffer cmd = d.frames[d.frameIndex].cmd;
    vkCmdCopyImageToBuffer(cmd, d.images[d.image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b->buffer, 1, &region);
    d.swapchainTransition(rest);
    VkMemoryBarrier2 host{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    host.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &host;
    vkCmdPipelineBarrier2(cmd, &dep);
    return true;
}

} // namespace gfx
} // namespace rendvk
