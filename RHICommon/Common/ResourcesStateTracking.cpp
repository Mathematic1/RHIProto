#include <Common/ResourcesStateTracking.hpp>

#include <cassert>

namespace RHI {
namespace {
uint32_t calcSubresource(uint32_t mipLevel, uint32_t arraySlice, uint32_t mipCount) {
    return arraySlice * mipCount + mipLevel;
}

bool isEntireTexture(const TextureSubresource &sub, const TextureDesc &desc) {
    if (sub.mipLevel != 0 || sub.mipLevelCount != desc.mipLevels) {
        return false;
    }

    switch (desc.dimension) {
    case TextureDimension::Texture1DArray:
    case TextureDimension::Texture2DArray:
    case TextureDimension::TextureCube:
    case TextureDimension::TextureCubeArray:
    case TextureDimension::Texture2DMSArray:
        if (sub.baseArrayLayer != 0 || sub.layerCount != desc.layerCount) {
            return false;
        }
        break;

    default:
        break;
    }

    return true;
}
}

void CommandListStateTracker::beginTrackingTextureState(
    TextureStateInfo *texture, TextureSubresource subresources, ResourceStates states
) {
    const TextureDesc &desc = texture->descReference;

    TextureState *tracking = getTextureStateTracking(texture, true);

    subresources = subresources.resolveTextureSubresource(desc);

    if (isEntireTexture(subresources, desc)) {
        tracking->state = states;
        tracking->subresourceStates.clear();
    } else {
        tracking->subresourceStates.resize(desc.mipLevels * desc.layerCount, tracking->state);
        tracking->state = ResourceStates::Unknown;

        for (uint32_t mipLevel = subresources.mipLevel; mipLevel < subresources.mipLevel + subresources.mipLevelCount;
             mipLevel++) {
            for (uint32_t arraySlice = subresources.baseArrayLayer;
                 arraySlice < subresources.baseArrayLayer + subresources.layerCount;
                 arraySlice++) {
                uint32_t subresource = calcSubresource(mipLevel, arraySlice, desc.mipLevels);
                tracking->subresourceStates[subresource] = states;
            }
        }
    }
}

void CommandListStateTracker::setPermanentTextureState(TextureStateInfo *texture, TextureSubresource subresources, ResourceStates states) {
    const TextureDesc &desc = texture->descReference;

    subresources = subresources.resolveTextureSubresource(desc);

    bool permanent = true;
    if (!isEntireTexture(subresources, desc)) {
        permanent = false;
    }

    requireTextureState(texture, subresources, states);

    if (permanent) {
        m_PermanentTextureStates.emplace_back(texture, states);
        getTextureStateTracking(texture, true)->permanentTransition = true;
    }
}

void CommandListStateTracker::setEnableUavBarriersForTexture(
    TextureStateInfo *texture, bool enableBarriers
) {
    TextureState *tracking = getTextureStateTracking(texture, true);
    tracking->enableUavBarriers = enableBarriers;
    tracking->firstUavBarrierPlaced = false;
}

TextureState *CommandListStateTracker::getTextureStateTracking(TextureStateInfo *texture, bool allowCreate) {
    auto it = m_TextureStates.find(texture);

    if (it != m_TextureStates.end()) {
        return it->second.get();
    }

    if (!allowCreate) {
        return nullptr;
    }

    std::unique_ptr<TextureState> tracking = std::make_unique<TextureState>();

    TextureState *trackingState = tracking.get();
    m_TextureStates.insert(std::make_pair(texture, std::move(tracking)));

    if (texture->descReference.keepInitialState) {
        trackingState->state = texture->stateInitialized ? texture->descReference.initialState : ResourceStates::Common;
    }

    return trackingState;
}

BufferState *CommandListStateTracker::getBufferStateTracking(BufferStateInfo *buffer, bool allowCreate) {
    auto it = m_BufferStates.find(buffer);
    if (it != m_BufferStates.end()) {
        return it->second.get();
    }
    if (!allowCreate) {
        return nullptr;
    }

    std::unique_ptr<BufferState> tracking = std::make_unique<BufferState>();
    BufferState *trackingState = tracking.get();
    m_BufferStates.emplace(buffer, std::move(tracking));

    if (buffer->keepInitialState) {
        trackingState->state = buffer->initialState;
    }

    return trackingState;
}

ResourceStates CommandListStateTracker::getTextureSubresourceState(
    TextureStateInfo *texture, uint32_t arraySlice, uint32_t mipLevel
) {
    TextureState *tracking = getTextureStateTracking(texture, false);

    if (!tracking) {
        return ResourceStates::Unknown;
    }

    // tracked as a whole texture: subresourceStates is empty
    if (tracking->subresourceStates.empty()) {
        return tracking->state;
    }

    uint32_t subresource = calcSubresource(mipLevel, arraySlice, texture->descReference.mipLevels);
    return tracking->subresourceStates[subresource];
}

void CommandListStateTracker::requireTextureState(
    TextureStateInfo *texture, const TextureSubresource &subresources, ResourceStates requiredState
) {
    if (texture->permanentState != 0) {
        return;
    }

    TextureState *tracking = getTextureStateTracking(texture, true);
    const TextureDesc &desc = texture->descReference;

    TextureSubresource resolved = subresources.resolveTextureSubresource(desc);

    const bool entireTexture = isEntireTexture(resolved, desc);

    if (entireTexture && tracking->subresourceStates.empty()) {
        const ResourceStates before = tracking->state;
        const bool transitionNecessary = before != requiredState;
        const bool uavNecessary = (requiredState & ResourceStates::UnorderedAccess) != ResourceStates::Unknown &&
                                  (tracking->enableUavBarriers || !tracking->firstUavBarrierPlaced);

        if (transitionNecessary || uavNecessary) {
            TextureBarrier barrier{};
            barrier.texture = texture;
            barrier.entireTexture = true;
            barrier.stateBefore = before;
            barrier.stateAfter = requiredState;

            m_TextureBarriers.push_back(barrier);
        }

        tracking->state = requiredState;
        if (uavNecessary && !transitionNecessary) {
            tracking->firstUavBarrierPlaced = true;
        }
    } else {
        if (tracking->subresourceStates.empty()) {
            tracking->subresourceStates.resize(desc.mipLevels * desc.layerCount, tracking->state);
            tracking->state = ResourceStates::Unknown;
        }

        bool anyUavBarrier = false;
        for (uint32_t layer = resolved.baseArrayLayer; layer < resolved.baseArrayLayer + resolved.layerCount; ++layer) {
            for (uint32_t mip = resolved.mipLevel; mip < resolved.mipLevel + resolved.mipLevelCount; ++mip) {
                const uint32_t idx = layer * desc.mipLevels + mip;

                const ResourceStates before = tracking->subresourceStates[idx];
                const bool transitionNecessary = before != requiredState;
                const bool uavNecessary =
                    (requiredState & ResourceStates::UnorderedAccess) != ResourceStates::Unknown && !anyUavBarrier &&
                    (tracking->enableUavBarriers || !tracking->firstUavBarrierPlaced);
                if (transitionNecessary || uavNecessary) {
                    TextureBarrier barrier{};
                    barrier.texture = texture;
                    barrier.entireTexture = false;
                    barrier.arraySlice = layer;
                    barrier.mipLevel = mip;
                    barrier.stateBefore = before;
                    barrier.stateAfter = requiredState;

                    m_TextureBarriers.push_back(barrier);
                }

                tracking->subresourceStates[idx] = requiredState;
                if (uavNecessary && !transitionNecessary) {
                    anyUavBarrier = true;
                    tracking->firstUavBarrierPlaced = true;
                }
            }
        }
    }
}

void CommandListStateTracker::beginTrackingBufferState(BufferStateInfo *buffer, ResourceStates state) {
    getBufferStateTracking(buffer, true)->state = state;
}

void CommandListStateTracker::setPermanentBufferState(BufferStateInfo *buffer, ResourceStates state) {
    requireBufferState(buffer, state);
    m_PermanentBufferStates.emplace_back(buffer, state);
    getBufferStateTracking(buffer, true)->permanentTransition = true;
}

void CommandListStateTracker::setEnableUavBarriersForBuffer(BufferStateInfo *buffer, bool enableBarriers) {
    BufferState *tracking = getBufferStateTracking(buffer, true);
    tracking->enableUavBarriers = enableBarriers;
    tracking->firstUavBarrierPlaced = false;
}

ResourceStates CommandListStateTracker::getBufferState(BufferStateInfo *buffer) {
    // requireBufferState does not track buffers in a permanent state
    if (buffer->permanentState != ResourceStates::Unknown) {
        return buffer->permanentState;
    }

    const BufferState *tracking = getBufferStateTracking(buffer, false);
    if (!tracking) {
        return buffer->keepInitialState ? buffer->initialState : ResourceStates::Unknown;
    }
    return tracking->state;
}

void CommandListStateTracker::requireBufferState(BufferStateInfo *buffer, ResourceStates requiredState) {
    if (buffer->permanentState != ResourceStates::Unknown) {
        assert((buffer->permanentState & requiredState) == requiredState);
        return;
    }

    BufferState *tracking = getBufferStateTracking(buffer, true);
    const bool transitionNecessary = tracking->state != requiredState;
    const bool uavNecessary = (requiredState & ResourceStates::UnorderedAccess) != ResourceStates::Unknown &&
                              (tracking->enableUavBarriers || !tracking->firstUavBarrierPlaced);

    if (transitionNecessary) {
        for (BufferBarrier &barrier : m_BufferBarriers) {
            if (barrier.buffer == buffer) {
                barrier.stateAfter = barrier.stateAfter | requiredState;
                tracking->state = barrier.stateAfter;
                return;
            }
        }
    }

    if (transitionNecessary || uavNecessary) {
        m_BufferBarriers.push_back({ buffer, tracking->state, requiredState });
    }
    if (uavNecessary && !transitionNecessary) {
        tracking->firstUavBarrierPlaced = true;
    }
    tracking->state = requiredState;
}

void CommandListStateTracker::keepBufferInitialStates() {
    for (auto &[buffer, tracking] : m_BufferStates) {
        if (buffer->keepInitialState && buffer->permanentState == ResourceStates::Unknown &&
            !tracking->permanentTransition) {
            requireBufferState(buffer, buffer->initialState);
        }
    }
}

void CommandListStateTracker::keepTextureInitialStates() {
    for (auto &[texture, tracking] : m_TextureStates) {
        if (texture->descReference.keepInitialState && !texture->permanentState && !tracking->permanentTransition) {
            requireTextureState(texture, kAllSubresources, texture->descReference.initialState);
        }
    }
}

void CommandListStateTracker::commandListSubmitted() {
    for (auto [texture, state] : m_PermanentTextureStates) {
        if (texture->permanentState != 0 && texture->permanentState != state) {

            continue;
        }

        texture->permanentState = state;
    }
    m_PermanentTextureStates.clear();

    for (auto [buffer, state] : m_PermanentBufferStates) {
        if (buffer->permanentState != ResourceStates::Unknown && buffer->permanentState != state) {
            assert(false && "Attempted to change a permanent buffer state");
            continue;
        }
        buffer->permanentState = state;
    }
    m_PermanentBufferStates.clear();

    for (const auto &[texture, stateTracking] : m_TextureStates) {
        if (texture->descReference.keepInitialState && !texture->stateInitialized) {
            texture->stateInitialized = true;
        }
    }

    m_TextureStates.clear();
    m_BufferStates.clear();
}

}
