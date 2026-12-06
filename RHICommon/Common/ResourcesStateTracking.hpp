#pragma once

#include <RHICommon.hpp>
#include <memory>
#include <unordered_map>

namespace RHI
{

struct TextureStateInfo {
    const TextureDesc &descReference;
    ResourceStates permanentState = ResourceStates::Unknown;
    bool stateInitialized = false;

    explicit TextureStateInfo(const TextureDesc &desc)
        : descReference(desc) {
    }
};

struct TextureState {
    std::vector<ResourceStates> subresourceStates;
    ResourceStates state = ResourceStates::Unknown;
    bool enableUavBarriers = true;
    bool firstUavBarrierPlaced = false;
    bool permanentTransition = false;
};

struct TextureBarrier {
    TextureStateInfo *texture = nullptr;
    uint32_t mipLevel = 0;
    uint32_t arraySlice = 0;
    bool entireTexture = false;
    ResourceStates stateBefore = ResourceStates::Unknown;
    ResourceStates stateAfter = ResourceStates::Unknown;
};

struct BufferStateInfo {
    ResourceStates initialState = ResourceStates::Common;
    bool keepInitialState = false;
    ResourceStates permanentState = ResourceStates::Unknown;

    BufferStateInfo() = default;
    explicit BufferStateInfo(const BufferDesc &desc)
        : initialState(desc.initialState), keepInitialState(desc.keepInitialState) {
    }
};

struct BufferState {
    ResourceStates state = ResourceStates::Unknown;
    bool enableUavBarriers = true;
    bool firstUavBarrierPlaced = false;
    bool permanentTransition = false;
};

struct BufferBarrier {
    BufferStateInfo *buffer = nullptr;
    ResourceStates stateBefore = ResourceStates::Unknown;
    ResourceStates stateAfter = ResourceStates::Unknown;
};

class CommandListStateTracker {
  public:
    CommandListStateTracker() = default;

    void beginTrackingTextureState(TextureStateInfo *texture, TextureSubresource subresources, ResourceStates states);

    void setPermanentTextureState(TextureStateInfo *texture, TextureSubresource subresources, ResourceStates states);
    void setEnableUavBarriersForTexture(TextureStateInfo *texture, bool enableBarriers);

    ResourceStates getTextureSubresourceState(TextureStateInfo *texture, uint32_t arraySlice, uint32_t mipLevel);

    TextureState *getTextureStateTracking(TextureStateInfo *texture, bool allowCreate);
    BufferState *getBufferStateTracking(BufferStateInfo *buffer, bool allowCreate);

    void requireTextureState(TextureStateInfo *texture, const TextureSubresource &subresources, ResourceStates requiredState);

    void beginTrackingBufferState(BufferStateInfo *buffer, ResourceStates state);
    void setPermanentBufferState(BufferStateInfo *buffer, ResourceStates state);
    void setEnableUavBarriersForBuffer(BufferStateInfo *buffer, bool enableBarriers);
    ResourceStates getBufferState(BufferStateInfo *buffer);
    void requireBufferState(BufferStateInfo *buffer, ResourceStates requiredState);

    void keepBufferInitialStates();
    void keepTextureInitialStates();
    void commandListSubmitted();

    const std::vector<TextureBarrier> &getTextureBarriers() const {
        return m_TextureBarriers;
    }

    const std::vector<BufferBarrier> &getBufferBarriers() const {
        return m_BufferBarriers;
    }

    void clearBarriers() {
        m_TextureBarriers.clear();
        m_BufferBarriers.clear();
    }

  private:
    std::unordered_map<TextureStateInfo *, std::unique_ptr<TextureState>> m_TextureStates;

    std::vector<std::pair<TextureStateInfo *, ResourceStates>> m_PermanentTextureStates;
    std::unordered_map<BufferStateInfo *, std::unique_ptr<BufferState>> m_BufferStates;
    std::vector<std::pair<BufferStateInfo *, ResourceStates>> m_PermanentBufferStates;

    std::vector<TextureBarrier> m_TextureBarriers;
    std::vector<BufferBarrier> m_BufferBarriers;
};

}
