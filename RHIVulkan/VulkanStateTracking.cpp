#include <VulkanBackend.hpp>

#include <Common/Miscellaneous.hpp>

#include <assert.h>

namespace RHI::Vulkan
{
    void CommandList::setResourceStatesForBindingSet(IBindingSet *bindingSet) {
        if (!bindingSet) {
            return;
        }

        BindingSet *binding = dynamic_cast<BindingSet *>(bindingSet);
        if (!binding) {
            return;
        }

        const auto shaderResourceState = [binding](const uint32_t slot) {
            const BindingLayoutDesc *layoutDesc = binding->layout ? binding->layout->getDesc() : nullptr;
            if (!layoutDesc) {
                return ResourceStates::ShaderResource;
            }

            ShaderStageFlagBits visibility = ShaderStageFlagBits::ALL;
            for (const BindingLayoutItem &layoutItem : layoutDesc->bindings) {
                if (layoutItem.slot == slot) {
                    visibility = layoutItem.visibility;
                    break;
                }
            }

            const uint32_t visibilityBits = static_cast<uint32_t>(visibility);
            ResourceStates state = ResourceStates::Unknown;
            if ((visibilityBits & static_cast<uint32_t>(ShaderStageFlagBits::FRAGMENT_BIT)) != 0) {
                state = state | ResourceStates::PixelShaderResource;
            }
            if ((visibilityBits & ~static_cast<uint32_t>(ShaderStageFlagBits::FRAGMENT_BIT)) != 0) {
                state = state | ResourceStates::NonPixelShaderResource;
            }
            return state;
        };

        const auto trackItems = [this, &shaderResourceState](const auto &items) {
            for (const BindingSetItem &item : items) {
                if (item.buffer) {
                    if (item.type == DescriptorType::STORAGE_BUFFER_UAV) {
                        requireBufferState(item.buffer, ResourceStates::UnorderedAccess);
                    } else if (item.type == DescriptorType::STORAGE_BUFFER_SRV) {
                        requireBufferState(item.buffer, shaderResourceState(item.slot));
                    } else if (item.type == DescriptorType::UNIFORM_BUFFER) {
                        requireBufferState(item.buffer, ResourceStates::ConstantBuffer);
                    }
                    continue;
                }
                if (!item.texture) {
                    continue;
                }

                if (item.type == DescriptorType::STORAGE_IMAGE) {
                    requireTextureState(item.texture, item.subresource, ResourceStates::UnorderedAccess);
                } else if (item.type == DescriptorType::COMBINED_IMAGE_SAMPLER ||
                           item.type == DescriptorType::SAMPLED_IMAGE ||
                           item.type == DescriptorType::INPUT_ATTACHMENT) {
                    ResourceStates state = shaderResourceState(item.slot);
                    if (isDepthFormat(convertFormat(item.texture->getDesc().format))) {
                        state = state | ResourceStates::DepthRead;
                    }
                    requireTextureState(item.texture, item.subresource, state);
                }
            }
        };

        trackItems(binding->desc.bindings);
    }

    void CommandList::trackResourcesAndBarriers(const GraphicsState &state) {
        assert(m_EnableAutoBarriers);

        if (m_BindingStatesDirty || arraysAreDifferent(state.bindingSets, m_CurrentGraphicsState.bindingSets)) {
            for (size_t i = 0; i < state.bindingSets.size(); i++) {
                setResourceStatesForBindingSet(state.bindingSets[i]);
            }
        }

        if (m_CurrentGraphicsState.framebuffer != state.framebuffer) {
            setTextureStatesForFramebuffer(state.framebuffer);
        }

        if (state.indexBufferBinding.buffer) {
            requireBufferState(state.indexBufferBinding.buffer, ResourceStates::IndexBuffer);
        }
        for (const VertexBufferBinding &binding : state.vertexBufferBindings) {
            if (binding.buffer) {
                requireBufferState(binding.buffer, ResourceStates::VertexBuffer);
            }
        }

        if (state.indirectParams) {
            requireBufferState(state.indirectParams, ResourceStates::IndirectArgument);
        }

        m_BindingStatesDirty = false;
    }

    void CommandList::transitionBufferLayout(IBuffer *buffer, ImageLayout oldLayout, ImageLayout newLayout) {
        Buffer *buf = dynamic_cast<Buffer *>(buffer);
        transitionBufferLayoutCmd(buf->buffer, convertFormat(buf->desc.format), VkImageLayout{}, VkImageLayout{}, 0, 0);
    }

    void CommandList::transitionBufferLayoutCmd(
        VkBuffer buffer, VkFormat format, VkAccessFlags oldAccess, VkAccessFlags newAccess, uint32_t offset, uint32_t size
    ) {
        VkBufferMemoryBarrier barrier{};

        VkPipelineStageFlags sourceStage{};
        VkPipelineStageFlags destinationStage{};

        barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        barrier.pNext = nullptr;
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = 0;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.offset = offset;
        barrier.size = size;

        vkCmdPipelineBarrier(
            m_CurrentCommandBuffer->commandBuffer, sourceStage, destinationStage, 0, 0, nullptr, 1, &barrier, 0, nullptr
        );
    }

    void CommandList::requireTextureState(ITexture *texture, const TextureSubresource &subresource, ResourceStates requiredState) {
        Texture *tex = dynamic_cast<Texture *>(texture);

        m_StateTracker.requireTextureState(tex, subresource, requiredState);
    }

    void CommandList::beginTrackingTextureState(
        ITexture *texture, TextureSubresource subresources, ResourceStates stateBits
    ) {
        Texture *tex = dynamic_cast<Texture *>(texture);

        m_StateTracker.beginTrackingTextureState(tex, subresources, stateBits);
    }

    void CommandList::setTextureState(ITexture *texture, TextureSubresource subresource, ResourceStates states) {
        Texture *tex = dynamic_cast<Texture *>(texture);

        m_StateTracker.requireTextureState(tex, subresource, states);

        if (m_CurrentCommandBuffer) {
            m_CurrentCommandBuffer->trackResource(tex);
        }
    }

    void CommandList::setPermanentTextureState(ITexture *texture, ResourceStates states) {
        Texture *tex = dynamic_cast<Texture *>(texture);

        m_StateTracker.setPermanentTextureState(
            tex, TextureSubresource{ 0, tex->desc.mipLevels, 0, tex->desc.layerCount }, states
        );

        if (m_CurrentCommandBuffer) {
            m_CurrentCommandBuffer->trackResource(tex);
        }
    }

    void CommandList::setEnableUavBarriersForTexture(ITexture *texture, bool enableBarriers) {
        Texture *tex = dynamic_cast<Texture *>(texture);
        if (tex) {
            m_StateTracker.setEnableUavBarriersForTexture(tex, enableBarriers);
        }
    }

    void CommandList::requireBufferState(IBuffer *buffer, ResourceStates requiredState) {
        Buffer *buf = dynamic_cast<Buffer *>(buffer);
        if (buf) {
            m_StateTracker.requireBufferState(buf, requiredState);
        }
    }

    void CommandList::beginTrackingBufferState(IBuffer *buffer, ResourceStates states) {
        Buffer *buf = dynamic_cast<Buffer *>(buffer);
        if (buf) {
            m_StateTracker.beginTrackingBufferState(buf, states);
        }
    }

    void CommandList::setBufferState(IBuffer *buffer, ResourceStates states) {
        Buffer *buf = dynamic_cast<Buffer *>(buffer);
        if (!buf) {
            return;
        }
        m_StateTracker.requireBufferState(buf, states);
        if (m_CurrentCommandBuffer) {
            m_CurrentCommandBuffer->trackResource(buf);
        }
    }

    void CommandList::setPermanentBufferState(IBuffer *buffer, ResourceStates states) {
        Buffer *buf = dynamic_cast<Buffer *>(buffer);
        if (!buf) {
            return;
        }
        m_StateTracker.setPermanentBufferState(buf, states);
        if (m_CurrentCommandBuffer) {
            m_CurrentCommandBuffer->trackResource(buf);
        }
    }

    void CommandList::setEnableUavBarriersForBuffer(IBuffer *buffer, bool enableBarriers) {
        Buffer *buf = dynamic_cast<Buffer *>(buffer);
        if (buf) {
            m_StateTracker.setEnableUavBarriersForBuffer(buf, enableBarriers);
        }
    }

    void CommandList::commitBarriers() {
        const auto &textureBarriers = m_StateTracker.getTextureBarriers();
        const auto &bufferBarriers = m_StateTracker.getBufferBarriers();
        if (textureBarriers.empty() && bufferBarriers.empty()) {
            return;
        }

        // A buffer bound in two roles (vertices and indices, a vertex buffer that a shader also reads)
        // is required in each of them on every draw; the tracker merges that into a barrier between
        // equal states. Unless it is a UAV barrier it synchronises nothing and must not end the pass.
        const auto synchronises = [](const BufferBarrier &barrier) {
            return barrier.stateBefore != barrier.stateAfter ||
                   (barrier.stateAfter & ResourceStates::UnorderedAccess) != ResourceStates::Unknown;
        };
        bool anyBufferBarrier = false;
        for (const BufferBarrier &barrier : bufferBarriers) {
            anyBufferBarrier = anyBufferBarrier || synchronises(barrier);
        }
        if (textureBarriers.empty() && !anyBufferBarrier) {
            m_StateTracker.clearBarriers();
            return;
        }

        endRenderPass();

        std::vector<VkImageMemoryBarrier> imageBarriers;
        //imageBarriers.reserve(barriers.size());

        VkPipelineStageFlags srcStages = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        VkPipelineStageFlags dstStages = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;

        for (const TextureBarrier &barrier : textureBarriers) {
            ResourceStateMapping before = convertResourceState(barrier.stateBefore);
            ResourceStateMapping after = convertResourceState(barrier.stateAfter);

            if ((before.stages != srcStages || after.stages != dstStages) && !imageBarriers.empty()) {
                vkCmdPipelineBarrier(
                    m_CurrentCommandBuffer->commandBuffer,
                    srcStages,
                    dstStages,
                    0,
                    0,
                    nullptr,
                    0,
                    nullptr,
                    imageBarriers.size(),
                    imageBarriers.data()
                );

                imageBarriers.clear();
            }

            srcStages = before.stages;
            dstStages = after.stages;

            Texture *texture = static_cast<Texture *>(barrier.texture);
            const VkFormat format = convertFormat(texture->desc.format);

            VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            if (isDepthFormat(format)) {
                aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;

                if (hasStencilComponent(format)) {
                    aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
                }
            } else {
                aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            }

            VkImageMemoryBarrier imageBarrier{};
            imageBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            imageBarrier.pNext = nullptr;
            imageBarrier.srcAccessMask = before.accessMask;
            imageBarrier.dstAccessMask = after.accessMask;
            imageBarrier.oldLayout = before.layout;
            imageBarrier.newLayout = after.layout;
            imageBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            imageBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            imageBarrier.image = texture->image;
            imageBarrier.subresourceRange.aspectMask = aspectMask;
            imageBarrier.subresourceRange.baseMipLevel = barrier.entireTexture ? 0 : barrier.mipLevel;
            imageBarrier.subresourceRange.levelCount = barrier.entireTexture ? texture->getDesc().mipLevels : 1;
            imageBarrier.subresourceRange.baseArrayLayer = barrier.entireTexture ? 0 : barrier.arraySlice;
            imageBarrier.subresourceRange.layerCount = barrier.entireTexture ? texture->getDesc().layerCount : 1;

            imageBarriers.push_back(imageBarrier);

            texture->currentLayout = after.layout;
        }

        if (!imageBarriers.empty()) {
            vkCmdPipelineBarrier(
                m_CurrentCommandBuffer->commandBuffer,
                srcStages,
                dstStages,
                0,
                0,
                nullptr,
                0,
                nullptr,
                imageBarriers.size(),
                imageBarriers.data()
            );
        }
        imageBarriers.clear();

        for (const BufferBarrier &barrier : bufferBarriers) {
            if (!synchronises(barrier)) {
                continue;
            }
            const ResourceStateMapping before = convertResourceState(barrier.stateBefore);
            const ResourceStateMapping after = convertResourceState(barrier.stateAfter);
            Buffer *buffer = static_cast<Buffer *>(barrier.buffer);

            const VkBufferMemoryBarrier bufferBarrier{
                .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                .pNext = nullptr,
                .srcAccessMask = before.accessMask,
                .dstAccessMask = after.accessMask,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .buffer = buffer->buffer,
                .offset = 0,
                .size = VK_WHOLE_SIZE,
            };
            vkCmdPipelineBarrier(
                m_CurrentCommandBuffer->commandBuffer,
                before.stages,
                after.stages,
                0,
                0,
                nullptr,
                1,
                &bufferBarrier,
                0,
                nullptr
            );
        }

        m_StateTracker.clearBarriers();
    }

    void CommandList::setTextureStatesForFramebuffer(IFramebuffer *framebuffer) {
        const FramebufferDesc &desc = framebuffer->getDesc();

        for (const auto &attachment : desc.colorAttachments) {
            setTextureState(attachment.texture, attachment.subresource, ResourceStates::RenderTarget);
        }

        if (desc.depthAttachment.texture) {
            setTextureState(desc.depthAttachment.texture, desc.depthAttachment.subresource, ResourceStates::DepthWrite);
        }
    }

}
