#include <VulkanBackend.hpp>
#include <algorithm>
#include <map>
#include <unordered_set>

namespace RHI::Vulkan {

namespace {

bool IsSupportedDescriptorType(const DescriptorType type) {
    switch (type) {
    case DescriptorType::SAMPLER:
    case DescriptorType::COMBINED_IMAGE_SAMPLER:
    case DescriptorType::SAMPLED_IMAGE:
    case DescriptorType::STORAGE_IMAGE:
    case DescriptorType::UNIFORM_BUFFER:
    case DescriptorType::STORAGE_BUFFER_SRV:
    case DescriptorType::STORAGE_BUFFER_UAV:
    case DescriptorType::INPUT_ATTACHMENT:
        return true;
    default:
        return false;
    }
}

template <typename LayoutDesc>
bool ValidateLayout(const LayoutDesc &desc) {
    std::unordered_set<uint32_t> slots;
    for (const BindingLayoutItem &item : desc.bindings) {
        if (!IsSupportedDescriptorType(item.type) || item.count == 0 || !slots.insert(item.slot).second) {
            return false;
        }
    }
    return true;
}

template <typename LayoutDesc>
const BindingLayoutItem *FindLayoutItem(const LayoutDesc &desc, const uint32_t slot) {
    const auto it = std::find_if(desc.bindings.begin(), desc.bindings.end(), [slot](const BindingLayoutItem &item) {
        return item.slot == slot;
    });
    return it == desc.bindings.end() ? nullptr : &*it;
}

template <typename LayoutDesc>
bool HaveCompatibleBindings(const LayoutDesc &left, const LayoutDesc &right) {
    if (left.registerSpace != right.registerSpace || left.bindings.size() != right.bindings.size()) {
        return false;
    }

    for (const BindingLayoutItem &leftItem : left.bindings) {
        const BindingLayoutItem *rightItem = FindLayoutItem(right, leftItem.slot);
        if (!rightItem || *rightItem != leftItem) {
            return false;
        }
    }
    return true;
}

bool AreBindingLayoutsCompatible(const IBindingLayout &left, const IBindingLayout &right) {
    if (const BindingLayoutDesc *leftDesc = left.getDesc()) {
        const BindingLayoutDesc *rightDesc = right.getDesc();
        return rightDesc && HaveCompatibleBindings(*leftDesc, *rightDesc);
    }

    const BindlessLayoutDesc *leftDesc = left.getBindlessDesc();
    const BindlessLayoutDesc *rightDesc = right.getBindlessDesc();
    return leftDesc && rightDesc && leftDesc->mutableBindingSlot == rightDesc->mutableBindingSlot &&
           HaveCompatibleBindings(*leftDesc, *rightDesc);
}

template <typename LayoutDesc>
VkDescriptorPool CreateDescriptorPool(
    const VulkanContext &context, const LayoutDesc &desc, const uint32_t setCount
) {
    std::map<VkDescriptorType, uint32_t> counts;
    for (const BindingLayoutItem &item : desc.bindings) {
        counts[convertDescriptorType(item.type)] += item.count * setCount;
    }

    std::vector<VkDescriptorPoolSize> poolSizes;
    poolSizes.reserve(counts.size());
    for (const auto &[type, count] : counts) {
        poolSizes.push_back(VkDescriptorPoolSize{ type, count });
    }

    const VkDescriptorPoolCreateInfo poolInfo{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .maxSets = setCount,
        .poolSizeCount = static_cast<uint32_t>(poolSizes.size()),
        .pPoolSizes = poolSizes.empty() ? nullptr : poolSizes.data(),
    };

    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    if (vkCreateDescriptorPool(context.device, &poolInfo, nullptr, &descriptorPool) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return descriptorPool;
}

template <typename LayoutDesc>
VkDescriptorSetLayout CreateDescriptorSetLayout(const VulkanContext &context, const LayoutDesc &desc) {
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    bindings.reserve(desc.bindings.size());
    for (const BindingLayoutItem &item : desc.bindings) {
        bindings.push_back(descriptorSetLayoutBinding(
            item.slot, convertDescriptorType(item.type), pickShaderStage(item.visibility), item.count
        ));
    }

    const VkDescriptorSetLayoutCreateInfo layoutInfo{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .bindingCount = static_cast<uint32_t>(bindings.size()),
        .pBindings = bindings.empty() ? nullptr : bindings.data(),
    };

    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    if (vkCreateDescriptorSetLayout(context.device, &layoutInfo, nullptr, &layout) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return layout;
}

VkDescriptorSet AllocateDescriptorSet(
    const VulkanContext &context, const VkDescriptorPool pool, const VkDescriptorSetLayout layout
) {
    const VkDescriptorSetAllocateInfo allocInfo{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .pNext = nullptr,
        .descriptorPool = pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &layout,
    };

    VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    if (vkAllocateDescriptorSets(context.device, &allocInfo, &descriptorSet) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return descriptorSet;
}

template <typename LayoutDesc>
bool ValidateBindingItems(const LayoutDesc &layout, const std::span<const BindingSetItem> items) {
    std::unordered_set<uint64_t> locations;
    for (const BindingSetItem &item : items) {
        const BindingLayoutItem *layoutItem = FindLayoutItem(layout, item.slot);
        if (!layoutItem || layoutItem->type != item.type || item.arrayElement >= layoutItem->count) {
            return false;
        }
        const uint64_t location = (static_cast<uint64_t>(item.slot) << 32u) | item.arrayElement;
        if (!locations.insert(location).second) {
            return false;
        }
    }
    return true;
}

bool IsBufferDescriptor(const DescriptorType type) {
    switch (type) {
    case DescriptorType::UNIFORM_BUFFER:
    case DescriptorType::STORAGE_BUFFER_SRV:
    case DescriptorType::STORAGE_BUFFER_UAV:
    case DescriptorType::UNIFORM_BUFFER_DYNAMIC:
    case DescriptorType::STORAGE_BUFFER_DYNAMIC:
        return true;
    default:
        return false;
    }
}

bool IsImageDescriptor(const DescriptorType type) {
    switch (type) {
    case DescriptorType::SAMPLER:
    case DescriptorType::COMBINED_IMAGE_SAMPLER:
    case DescriptorType::SAMPLED_IMAGE:
    case DescriptorType::STORAGE_IMAGE:
    case DescriptorType::INPUT_ATTACHMENT:
        return true;
    default:
        return false;
    }
}

bool WriteBindings(
    const VulkanContext &context, const VkDescriptorSet descriptorSet, const std::span<const BindingSetItem> items
) {
    std::vector<VkDescriptorBufferInfo> bufferInfos;
    std::vector<VkDescriptorImageInfo> imageInfos;
    std::vector<VkWriteDescriptorSet> writes;
    bufferInfos.reserve(items.size());
    imageInfos.reserve(items.size());
    writes.reserve(items.size());

    for (const BindingSetItem &item : items) {
        if (IsBufferDescriptor(item.type)) {
            Buffer *buffer = dynamic_cast<Buffer *>(item.buffer);
            if (!buffer) {
                return false;
            }

            bufferInfos.push_back(VkDescriptorBufferInfo{
                .buffer = buffer->buffer,
                .offset = item.offset,
                .range = item.size > 0 ? item.size : VK_WHOLE_SIZE,
            });
            writes.push_back(VkWriteDescriptorSet{
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .pNext = nullptr,
                .dstSet = descriptorSet,
                .dstBinding = item.slot,
                .dstArrayElement = item.arrayElement,
                .descriptorCount = 1,
                .descriptorType = convertDescriptorType(item.type),
                .pImageInfo = nullptr,
                .pBufferInfo = &bufferInfos.back(),
                .pTexelBufferView = nullptr,
            });
            continue;
        }

        if (IsImageDescriptor(item.type)) {
            Texture *texture = dynamic_cast<Texture *>(item.texture);
            Sampler *sampler = dynamic_cast<Sampler *>(item.sampler);
            VkImageView imageView = VK_NULL_HANDLE;
            VkImageLayout imageLayout = VK_IMAGE_LAYOUT_UNDEFINED;

            if (item.type != DescriptorType::SAMPLER) {
                if (!texture) {
                    return false;
                }
                const TextureSubresource subresource = item.subresource.resolveTextureSubresource(texture->getDesc());
                imageView = texture->GetOrCreateSubresourceView(subresource)->imageView;
                const bool useGeneralLayout = item.type == DescriptorType::STORAGE_IMAGE ||
                                              (texture->permanentState & ResourceStates::UnorderedAccess) !=
                                                  ResourceStates::Unknown;
                // a permanent state is not transitioned on binding: without DepthRead in it
                // a depth texture stays in the shader read layout
                const bool keepsShaderReadLayout =
                    texture->permanentState != ResourceStates::Unknown &&
                    (texture->permanentState & ResourceStates::DepthRead) == ResourceStates::Unknown;
                if (useGeneralLayout) {
                    imageLayout = VK_IMAGE_LAYOUT_GENERAL;
                } else if (isDepthFormat(convertFormat(texture->desc.format)) && !keepsShaderReadLayout) {
                    imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
                } else {
                    imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                }
            }

            imageInfos.push_back(VkDescriptorImageInfo{
                .sampler = sampler ? sampler->sampler : VK_NULL_HANDLE,
                .imageView = imageView,
                .imageLayout = imageLayout,
            });
            writes.push_back(VkWriteDescriptorSet{
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .pNext = nullptr,
                .dstSet = descriptorSet,
                .dstBinding = item.slot,
                .dstArrayElement = item.arrayElement,
                .descriptorCount = 1,
                .descriptorType = convertDescriptorType(item.type),
                .pImageInfo = &imageInfos.back(),
                .pBufferInfo = nullptr,
                .pTexelBufferView = nullptr,
            });
            continue;
        }

        return false;
    }

    if (!writes.empty()) {
        vkUpdateDescriptorSets(context.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
    }
    return true;
}

bool RetainBindingResources(
    std::vector<ResourceHandle> &resources, const std::span<const BindingSetItem> items
) {
    resources.clear();
    resources.reserve(items.size() * 2);

    for (const BindingSetItem &item : items) {
        IResource *itemResources[] = { item.buffer, item.texture, item.sampler };
        for (IResource *resource : itemResources) {
            if (!resource) {
                continue;
            }

            ResourceHandle handle = resource->weak_from_this().lock();
            if (!handle) {
                resources.clear();
                return false;
            }
            resources.push_back(std::move(handle));
        }
    }

    return true;
}

} // namespace

InputLayoutHandle Device::createInputLayout(
    const VertexInputAttributeDesc *attributes, const uint32_t attributeCount,
    const VertexInputBindingDesc *bindings, const uint32_t bindingCount
) {
    InputLayout *inputLayout = new InputLayout();
    inputLayout->inputAttributeDesc.assign(attributes, attributes + attributeCount);
    inputLayout->inputBindingDesc.assign(bindings, bindings + bindingCount);
    return InputLayoutHandle(inputLayout);
}

VkDescriptorPool Device::createDescriptorPool(const BindingLayoutDesc &desc, const uint32_t setCount) {
    return CreateDescriptorPool(m_Context, desc, setCount);
}

VkDescriptorPool Device::createDescriptorPool(const BindlessLayoutDesc &desc, const uint32_t setCount) {
    return CreateDescriptorPool(m_Context, desc, setCount);
}

BindingLayoutHandle Device::createBindingLayout(const BindingLayoutDesc &desc) {
    if (!ValidateLayout(desc)) {
        return nullptr;
    }

    std::unique_ptr<BindingLayout> layout = std::make_unique<BindingLayout>(m_Context);
    layout->descriptorSetLayout = CreateDescriptorSetLayout(m_Context, desc);
    if (!layout->descriptorSetLayout) {
        return nullptr;
    }
    layout->desc = desc;
    return BindingLayoutHandle(layout.release());
}

BindingLayoutHandle Device::createBindlessLayout(const BindlessLayoutDesc &desc) {
    if (!ValidateLayout(desc) || !FindLayoutItem(desc, desc.mutableBindingSlot)) {
        return nullptr;
    }

    std::unique_ptr<BindingLayout> layout = std::make_unique<BindingLayout>(m_Context);
    layout->descriptorSetLayout = CreateDescriptorSetLayout(m_Context, desc);
    if (!layout->descriptorSetLayout) {
        return nullptr;
    }
    layout->bindlessDesc = desc;
    layout->isBindless = true;
    return BindingLayoutHandle(layout.release());
}

BindingSetHandle Device::createBindingSet(
    const BindingSetDesc &desc, const BindingLayoutHandle &bindingLayout
) {
    BindingLayout *layout = dynamic_cast<BindingLayout *>(bindingLayout.get());
    if (!layout || layout->isBindless || !ValidateBindingItems(layout->desc, desc.bindings)) {
        return nullptr;
    }

    for (const BindingLayoutItem &layoutItem : layout->desc.bindings) {
        uint32_t count = 0;
        for (const BindingSetItem &item : desc.bindings) {
            count += item.slot == layoutItem.slot ? 1u : 0u;
        }
        if (count != layoutItem.count) {
            return nullptr;
        }
    }

    std::unique_ptr<BindingSet> bindingSet = std::make_unique<BindingSet>(m_Context);
    bindingSet->descriptorPool = createDescriptorPool(layout->desc);
    if (!bindingSet->descriptorPool) {
        return nullptr;
    }
    bindingSet->descriptorSet = AllocateDescriptorSet(m_Context, bindingSet->descriptorPool, layout->descriptorSetLayout);
    if (!bindingSet->descriptorSet) {
        return nullptr;
    }
    if (!RetainBindingResources(bindingSet->resources, desc.bindings) ||
        !WriteBindings(m_Context, bindingSet->descriptorSet, desc.bindings)) {
        return nullptr;
    }
    bindingSet->desc = desc;
    bindingSet->layout = bindingLayout;
    return BindingSetHandle(bindingSet.release());
}

bool Device::updateBindingSet(IBindingSet *bindingSet, const BindingSetDesc &desc) {
    BindingSet *set = dynamic_cast<BindingSet *>(bindingSet);
    BindingLayout *layout = set ? dynamic_cast<BindingLayout *>(set->layout.get()) : nullptr;
    if (!layout || layout->isBindless || !ValidateBindingItems(layout->desc, desc.bindings)) {
        return false;
    }

    for (const BindingLayoutItem &layoutItem : layout->desc.bindings) {
        uint32_t count = 0;
        for (const BindingSetItem &item : desc.bindings) {
            count += item.slot == layoutItem.slot ? 1u : 0u;
        }
        if (count != layoutItem.count) {
            return false;
        }
    }

    std::vector<ResourceHandle> resources;
    if (!RetainBindingResources(resources, desc.bindings) ||
        !WriteBindings(m_Context, set->descriptorSet, desc.bindings)) {
        return false;
    }
    set->resources = std::move(resources);
    set->desc = desc;
    return true;
}

DescriptorTableHandle Device::createDescriptorTable(const BindingLayoutHandle &bindingLayout) {
    BindingLayout *layout = dynamic_cast<BindingLayout *>(bindingLayout.get());
    if (!layout || !layout->isBindless) {
        return nullptr;
    }

    std::unique_ptr<DescriptorTable> table = std::make_unique<DescriptorTable>(m_Context);
    table->descriptorPool = createDescriptorPool(layout->bindlessDesc);
    if (!table->descriptorPool) {
        return nullptr;
    }
    table->descriptorSet = AllocateDescriptorSet(m_Context, table->descriptorPool, layout->descriptorSetLayout);
    if (!table->descriptorSet) {
        return nullptr;
    }
    table->layout = bindingLayout;
    table->capacity = FindLayoutItem(layout->bindlessDesc, layout->bindlessDesc.mutableBindingSlot)->count;
    return DescriptorTableHandle(table.release());
}

void Device::resizeDescriptorTable(IDescriptorTable *descriptorTable, const uint32_t newSize) {
    DescriptorTable *table = dynamic_cast<DescriptorTable *>(descriptorTable);
    BindingLayout *layout = table ? dynamic_cast<BindingLayout *>(table->layout.get()) : nullptr;
    if (!layout) {
        return;
    }
    const BindingLayoutItem *item = FindLayoutItem(layout->bindlessDesc, layout->bindlessDesc.mutableBindingSlot);
    if (item && newSize <= item->count) {
        table->capacity = newSize;
    }
}

bool Device::writeDescriptorTable(IDescriptorTable *descriptorTable, const BindingSetItem &item) {
    return writeDescriptorTable(descriptorTable, std::span<const BindingSetItem>(&item, 1));
}

bool Device::writeDescriptorTable(
    IDescriptorTable *descriptorTable, const std::span<const BindingSetItem> items
) {
    DescriptorTable *table = dynamic_cast<DescriptorTable *>(descriptorTable);
    BindingLayout *layout = table ? dynamic_cast<BindingLayout *>(table->layout.get()) : nullptr;
    if (!layout || !ValidateBindingItems(layout->bindlessDesc, items)) {
        return false;
    }

    for (const BindingSetItem &item : items) {
        if (item.slot == layout->bindlessDesc.mutableBindingSlot && item.arrayElement >= table->capacity) {
            return false;
        }
    }
    return WriteBindings(m_Context, table->descriptorSet, items);
}

bool CommandList::validateBindingSets(
    const BindingSetVector &bindingSets, const std::vector<BindingLayoutHandle> &bindingLayouts
) const {
    if (bindingSets.size() != bindingLayouts.size()) {
        return false;
    }

    for (size_t index = 0; index < bindingSets.size(); ++index) {
        if (!bindingSets[index] || !bindingLayouts[index]) {
            return false;
        }
        IBindingLayout *bindingSetLayout = bindingSets[index]->getLayout();
        if (!bindingSetLayout || !AreBindingLayoutsCompatible(*bindingSetLayout, *bindingLayouts[index])) {
            return false;
        }
    }
    return true;
}

void CommandList::bindBindingSets(
    const VkPipelineBindPoint bindPoint, const VkPipelineLayout pipelineLayout,
    const BindingSetVector &bindingSets
) {
    VkDescriptorSet descriptorSets[kMaxBindingSets] = {};
    uint32_t descriptorCount = 0;
    for (IBindingSet *bindingSet : bindingSets) {
        if (BindingSet *set = dynamic_cast<BindingSet *>(bindingSet)) {
            descriptorSets[descriptorCount++] = set->descriptorSet;
            m_CurrentCommandBuffer->trackResource(set);
        } else if (DescriptorTable *table = dynamic_cast<DescriptorTable *>(bindingSet)) {
            descriptorSets[descriptorCount++] = table->descriptorSet;
            m_CurrentCommandBuffer->trackResource(table);
        } else {
            return;
        }
    }

    if (descriptorCount > 0) {
        vkCmdBindDescriptorSets(
            m_CurrentCommandBuffer->commandBuffer, bindPoint, pipelineLayout, 0, descriptorCount, descriptorSets, 0,
            nullptr
        );
    }
}

BindingLayout::~BindingLayout() {
    if (descriptorSetLayout) {
        vkDestroyDescriptorSetLayout(m_Context.device, descriptorSetLayout, nullptr);
    }
}

BindingSet::BindingSet(const VulkanContext &context)
    : m_Context(context) {}

BindingSet::~BindingSet() {
    if (descriptorPool) {
        vkDestroyDescriptorPool(m_Context.device, descriptorPool, nullptr);
    }
}

DescriptorTable::~DescriptorTable() {
    if (descriptorPool) {
        vkDestroyDescriptorPool(m_Context.device, descriptorPool, nullptr);
    }
}

} // namespace RHI::Vulkan
