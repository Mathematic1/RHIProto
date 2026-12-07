#pragma once

#include <Vulkan.hpp>

#include <Common/ResourcesStateTracking.hpp>

#include <vector>
#include <functional>

#include <map>
#include <array>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>

namespace RHI::Vulkan
{
	class Buffer;
	class Device;
	class CommandList;
	class Texture;

        struct ResourceStateMapping {
            ResourceStates state;
            VkImageLayout layout;
            VkAccessFlags accessMask;
            VkPipelineStageFlags stages;
        };

        VkSamplerAddressMode convertSamplerAddressMode(SamplerAddressMode mode);

        ResourceStateMapping convertResourceState(ResourceStates state);

        VkPrimitiveTopology convertPrimitiveTopology(PrimitiveType type);

        VkMemoryPropertyFlags pickMemoryProperties(const MemoryPropertiesBits &memoryProperties);

        VkDescriptorType convertDescriptorType(DescriptorType type);

        TextureDimension getDimensionForFramebuffer(TextureDimension dimension, bool isArray);

        VkShaderStageFlags pickShaderStage(ShaderStageFlagBits stages);

        VkBlendFactor convertBlendFactor(const BlendFactor &blendState);

        VkBlendOp convertBlendOp(const BlendOp &blendOp);

        VkPolygonMode convertFillMode(const RasterizerFillMode &mode);

        VkCullModeFlags convertCullMode(const RasterizerCullMode &mode);

        VkCompareOp convertCompareOp(const CompareOp &op);

        VkStencilOp convertStencilOp(const StencilOp &op);

        VkStencilOpState convertStencilState(
            const DepthStencilState &depthStencilState, const DepthStencilState::StencilFaceState &stencilFaceState
        );

        VkPipelineColorBlendAttachmentState convertBlendState(const ColorBlendState::RenderTargetBlendState &blendState
        );

        VkImageAspectFlags pickImageAspect(Format format);

        void countShaders(IShader* shader, uint32_t& numShaders);

	// Features we need for our Vulkan context
	struct VulkanContextFeatures
	{
		bool supportsScreenshots = false;

		/* for sampler anisotropy */
		bool samplerAnisotropy = false;

		/* for shadow maps: RenderState::depthClipEnable = false */
		bool depthClamp = false;

		/* for wireframe outlines */
		bool geometryShader_ = true;
		/* for tesselation experiments */
		bool tessellationShader = false;

		/* for indirect instanced rendering */
		bool multiDrawIndirect = false;
		bool drawIndirectFirstInstance = false;

		/* for OIT and general atomic operations */
		bool vertexPipelineStoresAndAtomics = false;
		bool fragmentStoresAndAtomics = false;

		/* for arrays of textures */
		bool shaderSampledImageArrayDynamicIndexing = false;

		/* for GL <-> VK material shader compatibility */
		bool shaderInt64 = false;

		bool deviceDescriptorIndexing = false;

		bool timelineSemaphore = false;

		/* for multiview rendering */
		bool multiview = false;
	};

	struct VulkanContextExtensions
	{
		bool KHR_swapchain = true;//false;
		bool KHR_maintenance3 = false;
		bool EXT_discriptor_indexing = false;
		bool EXT_draw_indirect_count = false;
#if defined (__APPLE__)
		bool KHR_portability_subset = false; // either KHR_ or Vulkan 1.2 versions
#endif
	};

	struct VulkanInstance final
	{
		VkInstance instance = VK_NULL_HANDLE;
		VkSurfaceKHR surface = VK_NULL_HANDLE;
		VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
		VkDebugReportCallbackEXT reportCallback = VK_NULL_HANDLE;
	};

	struct VulkanContext
	{
		VulkanContext(VkInstance instance, VkPhysicalDevice physicalDevice, VkDevice device, VulkanContextExtensions contextExtensions, VulkanContextFeatures contextFeatures)
			: instance(instance)
			, physicalDevice(physicalDevice)
			, device(device)
			, ctxExtensions(contextExtensions)
			, ctxFeatures(contextFeatures)
	                , pipelineCache(nullptr)
		{
		}

		void updateBuffers(uint32_t imageIndex);
		void composeFrame(VkCommandBuffer commandBuffer, uint32_t imageIndex);

		// For Chapter 8 & 9
		// TODO: fixe pipeline issue
		/*inline GraphicsPipelineInfo pipelineParametersForOutputs(const std::vector<Texture>& outputs) const
		{
			GraphicsPipelineInfo pInfo{};
			pInfo.width = outputs.empty() ? vkDev.framebufferWidth : outputs[0].width;
			pInfo.height = outputs.empty() ? vkDev.framebufferHeight : outputs[0].height;
			pInfo.useBlending = false;
			return pInfo;
		}*/

		std::vector<VkFramebuffer> swapchainFramebuffers;
		std::vector<VkFramebuffer> swapchainFramebuffers_NoDepth;

		void beginRenderPass(VkCommandBuffer cmdBuffer, VkRenderPass pass, size_t currentImage, const VkRect2D area,
			VkFramebuffer fb = VK_NULL_HANDLE,
			uint32_t clearValueCount = 0, const VkClearValue* clearValues = nullptr)
		{
			VkRenderPassBeginInfo renderPassInfo{};
			renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
			renderPassInfo.renderPass = pass;
			renderPassInfo.framebuffer = (fb != VK_NULL_HANDLE) ? fb : swapchainFramebuffers[currentImage];
			renderPassInfo.renderArea = area;
			renderPassInfo.clearValueCount = clearValueCount;
			renderPassInfo.pClearValues = clearValues;

			vkCmdBeginRenderPass(cmdBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
		}

		bool setVkObjectName(void* object, VkObjectType objectType, const char* name);

		inline bool setVkImageName(void* object, const char* name)
		{
			return setVkObjectName(object, VK_OBJECT_TYPE_IMAGE, name);
		}

		VkInstance instance;
		VkPhysicalDevice physicalDevice;
		VkDevice device;
		VkQueue graphicsQueue;
		VkDescriptorPool descriptorPool;
	        VkPipelineCache pipelineCache;

		VulkanContextExtensions ctxExtensions;
		VulkanContextFeatures ctxFeatures;
	};

	// command buffer with resource tracking
	class TrackedCommandBuffer
	{
	public:

		// the command buffer itself
		VkCommandBuffer commandBuffer = VkCommandBuffer();
		VkCommandPool commandPool = VkCommandPool();

		std::vector<ResourceHandle> referencedResources; // to keep them alive
		std::vector<BufferHandle> referencedStagingBuffers; // to allow synchronous mapBuffer

		uint64_t recordingID = 0;
		uint64_t submissionID = 0;

		explicit TrackedCommandBuffer(const VulkanContext& context)
			: m_Context(context)
		{
		}

		void trackResource(IResource *resource)
		{
			if (resource)
			{
				if (ResourceHandle handle = resource->weak_from_this().lock())
				{
					referencedResources.push_back(std::move(handle));
				}
			}
		}

		~TrackedCommandBuffer();

	private:
		const VulkanContext& m_Context;
	};

	typedef std::shared_ptr<TrackedCommandBuffer> TrackedCommandBufferPtr;

	class Queue
	{
	public:
		Queue(const VulkanContext& context, CommandQueue queueID, VkQueue queue, uint32_t queueFamilyIndex);
		~Queue();

		VkSemaphore trackingSemaphore;

		TrackedCommandBufferPtr createCommandBuffer();

		TrackedCommandBufferPtr getOrCreateCommandBuffer();

		void addWaitSemaphore(VkSemaphore semaphore, uint64_t value);
		void addSignalSemaphore(VkSemaphore semaphore, uint64_t value);

		// submits a command buffer to this queue, returns submissionID
		uint64_t submit(std::vector<IRHICommandList*>& commandLists, size_t numCommandLists);

		// retire any command buffers that have finished execution from the pending execution list
		void retireCommandBuffers();

		uint64_t updateLastFinishedID();
		CommandQueue getQueueID() const { return m_QueueID; }
		uint32_t getQueueFamilyIndex() const { return m_QueueFamilyIndex; }
		VkQueue getVkQueue() const { return m_Queue; }

	private:
		const VulkanContext& m_Context;

		VkQueue m_Queue;
		CommandQueue m_QueueID;
		uint32_t m_QueueFamilyIndex = uint32_t(-1);

		std::mutex m_Mutex;

		std::vector<VkSemaphore> m_WaitSemaphores;
		std::vector<uint64_t> m_WaitSemaphoreValues;
		std::vector<VkSemaphore> m_SignalSemaphores;
		std::vector<uint64_t> m_SignalSemaphoreValues;

		uint64_t m_LastSubmittedID = 0;
		uint64_t m_LastFinishedID = 0;

		// tracks the list of command buffers in flight on this queue
		std::list<TrackedCommandBufferPtr> m_CommandBuffersInFlight;
		std::list<TrackedCommandBufferPtr> m_CommandBuffersPool;
	};

	class VulkanRHIModule : public IRHIModule
	{
	public:
		VulkanRHIModule();
		virtual ~VulkanRHIModule() override;

		virtual IDynamicRHI* createRHI(const DeviceParams& deviceParams) override;
		virtual void* getWindowInterface() override { return nullptr; }

	private:
	};

	struct DeviceDesc
	{
		uint32_t framebufferWidth;
		uint32_t framebufferHeight;

		VkInstance instance;
		VkPhysicalDevice physicalDevice;
		VkDevice device;

		VulkanContextExtensions* ctxExtensions;
		VulkanContextFeatures* ctxFeatures;

		uint32_t graphicsFamily;
		VkQueue graphicsQueue;
		bool useGraphicsQueue = false;

		uint32_t computeFamily;
		VkQueue computeQueue;
		bool useComputeQueue = false;

		uint32_t transferFamily;
		VkQueue transferQueue;
		bool useTransferQueue;
	};

	class VulkanDynamicRHI : public IDynamicRHI
	{
	public:
		using VkErrorHandler = void (*)(VkResult error);

		VulkanDynamicRHI(const DeviceParams& deviceParams);
		~VulkanDynamicRHI() override;

		void setWindowSurface(VkSurfaceKHR surface);
		GraphicsAPI getGraphicsAPI() const override;
		VkResult createDevice(std::unordered_set<uint32_t> &uniqueQueueFamilies);
		RHI::DeviceHandle getDevice() const override;
		const VulkanInstance& getVulkanInstance() const;
		const NativeContext& getNativeContext() const;
		bool Shutdown() noexcept override;
		bool BeginFrame() override;
		bool Present() override;

		uint32_t GetBackBufferCount() override;
		uint32_t GetCurrentBackBufferIndex() override;
		RHI::ITexture *GetCurrentBackBuffer() override;
		RHI::ITexture *GetBackBuffer(uint32_t index) override;
		RHI::ITexture *GetDepthBuffer() override;
		RHI::IFramebuffer *GetCurrentFramebuffer() override;
		RHI::IFramebuffer *GetFramebuffer(uint32_t index) override;

		static void setErrorHandler(VkErrorHandler handler);
		static VulkanContextFeatures initializeContextFeatures();
		static VulkanContextExtensions initializeContextExtensions();

	protected:
		void createDeviceInternal() override;
		void ResizeSwapChain() override;

	private:
		void createInstance();
		bool destroyDevice() noexcept;
		void destroyVulkanInstance() noexcept;
		bool createSwapChain();
		void destroySwapChain() noexcept;
		size_t createSwapchainImages();
		void createDepthSwapchainImage();

	private:
		VulkanInstance m_VulkanInstance;

		VkPhysicalDevice m_VulkanPhysicalDevice = VK_NULL_HANDLE;
		uint32_t m_GraphicsQueueFamily = -1;
		uint32_t m_ComputeQueueFamily = -1;
		uint32_t m_TransferQueueFamily = -1;
		uint32_t m_PresentQueueFamily = -1;

		VkDevice m_VulkanDevice = VK_NULL_HANDLE;
		VkQueue m_GraphicsQueue = VK_NULL_HANDLE;
		VkQueue m_ComputeQueue = VK_NULL_HANDLE;
		VkQueue m_TransferQueue = VK_NULL_HANDLE;
		VkQueue m_PresentQueue = VK_NULL_HANDLE;

		std::vector<VkImage> m_SwapchainImages;
		std::vector<VkImageView> m_SwapchainImageViews;
		std::vector<TextureHandle> m_SwapchainTextures;
		uint32_t m_SwapChainIndex = -1;
		TextureHandle m_DepthSwapChainTexture = nullptr;

		std::vector<VkSemaphore> m_AcquireSemaphores;
		std::vector<VkSemaphore> m_PresentSemaphores;
		uint32_t m_AcquireSemaphoreIndex = 0;
		uint32_t m_PresentSemaphoreIndex = 0;

		VkSurfaceKHR m_WindowSurface = VK_NULL_HANDLE;

		VkSurfaceFormatKHR m_SwapChainFormat{};
		VkSwapchainKHR m_SwapChain = VK_NULL_HANDLE;

		VulkanContextExtensions m_VulkanExtensions;
		VulkanContextFeatures m_VulkanFeatures;

		NativeContext m_NativeContext;

		Vulkan::DeviceHandle m_Device;
		bool m_ShutdownComplete = false;
	};

	struct SwapchainSupportDetails final
	{
		VkSurfaceCapabilitiesKHR capabilities = {};
		std::vector<VkSurfaceFormatKHR> formats;
		std::vector<VkPresentModeKHR> presentModes;
	};

	class MemoryResource
	{
	public:
		bool managed = true;
		VkDeviceMemory memory = VK_NULL_HANDLE;
	};

	class Shader final : public IShader
	{
	public:
		explicit Shader(const VulkanContext &context)
		: m_Context(context)
		{}
		~Shader() override;

		std::vector<unsigned int> SPIRV;
		VkShaderModule shaderModule = VK_NULL_HANDLE;

		VkShaderStageFlagBits stage{};

	private:
		const VulkanContext &m_Context;
	};

	class Buffer : public IBuffer, public MemoryResource, public BufferStateInfo
	{
	public:
		Buffer(const VulkanContext& context, const BufferDesc &description)
			: BufferStateInfo(description), desc(description), m_Context(context)
		{}
		virtual ~Buffer() override;

		BufferDesc		desc = {};

		VkBuffer		buffer = VK_NULL_HANDLE;
		VkDeviceSize	size = 0u;

		/* Permanent mapping to CPU address space (see VulkanResources::addBuffer) */
		void* ptr = nullptr;

		virtual const BufferDesc& getDesc() const override
		{
			return desc;
		}

	private:
		const VulkanContext& m_Context;
	};

	class Sampler : public ISampler
	{
	public:
		Sampler(const VulkanContext& context)
			: m_Context(context)
		{}
		virtual ~Sampler() override;

		SamplerDesc desc;

		virtual const SamplerDesc& getDesc() const override
		{
			return desc;
		}

		VkSampler sampler = VK_NULL_HANDLE;

	private:
		const VulkanContext& m_Context;
	};

        inline bool operator==(const VkImageSubresourceRange &a, const VkImageSubresourceRange &b) noexcept {
            return a.aspectMask == b.aspectMask && a.baseMipLevel == b.baseMipLevel && a.levelCount == b.levelCount &&
                   a.baseArrayLayer == b.baseArrayLayer && a.layerCount == b.layerCount;
        }

        struct TextureView {
            Texture &texture;
            TextureSubresource subresource;

            VkImageView imageView = nullptr;
            VkImageSubresourceRange subresourceRange;

            TextureView(Texture &texture)
                : texture(texture) {
            }

            TextureView(const TextureView &) = delete;

            bool operator==(const TextureView &other) const {
                return &texture == &other.texture && subresource == other.subresource && imageView == other.imageView &&
                       subresourceRange == other.subresourceRange;
            }
        };

	// Aggregate structure for passing around the texture data
	class Texture : public ITexture, public MemoryResource, public TextureStateInfo
	{
	public:
            struct SubresourceViewKey {
                TextureSubresource subresource;
                TextureDimension dimension;

                bool operator==(const SubresourceViewKey &other) const {
                    return subresource == other.subresource && dimension == other.dimension;
                }
            };

            struct SubresourceViewKeyHash {
                size_t operator()(const SubresourceViewKey &k) const noexcept {
                    return (k.subresource.mipLevel << 0) | (k.subresource.mipLevelCount << 8) |
                           (k.subresource.baseArrayLayer << 16) | (k.subresource.layerCount << 24) |
                           (static_cast<size_t>(k.dimension) << 28);
                }
            };

	    Texture(const VulkanContext& context)
	    : TextureStateInfo(desc), m_Context(context)
	    {}
	    ~Texture() override;

	    TextureDesc desc;

	    VkFormat format;

	    VkImageCreateInfo imageInfo;
	    VkImage image = nullptr;
	    std::unordered_map<SubresourceViewKey, TextureView, SubresourceViewKeyHash> subresourceViews;

	    // Offscreen buffers require VK_IMAGE_LAYOUT_GENERAL && static textures have VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
	    VkImageLayout currentLayout = VkImageLayout::VK_IMAGE_LAYOUT_UNDEFINED;

	    const TextureDesc& getDesc() const override
	    {
	        return desc;
	    }

	    TextureView *GetOrCreateSubresourceView(const TextureSubresource &subresource, TextureDimension dimensionOverride = TextureDimension::Unknown);

	private:
	    const VulkanContext& m_Context;
	};

	inline TextureAttachment makeTextureAttachment(ITexture* tex, ShaderStageFlagBits shaderStageFlags)
	{
		TextureAttachment textureAttachment{};
		textureAttachment.dInfo.type = DescriptorType::COMBINED_IMAGE_SAMPLER;
		textureAttachment.dInfo.shaderStageFlags = shaderStageFlags;
		textureAttachment.texture = tex;

		return textureAttachment;
	}

	inline TextureAttachment fsTextureAttachment(ITexture* tex)
	{
		return makeTextureAttachment(tex, ShaderStageFlagBits::FRAGMENT_BIT);
	}

	inline TextureArrayAttachment fsTextureArrayAttachment(const std::vector<ITexture*>& textures)
	{
		TextureArrayAttachment textureArrayAttachment{};
		textureArrayAttachment.dInfo.type = DescriptorType::COMBINED_IMAGE_SAMPLER;
		textureArrayAttachment.dInfo.shaderStageFlags = ShaderStageFlagBits::FRAGMENT_BIT;
		textureArrayAttachment.textures = textures;

		return textureArrayAttachment;
	}

	inline BufferAttachment makeBufferAttachment(IBuffer* buffer, uint32_t offset, uint32_t size, DescriptorType type, ShaderStageFlagBits shaderStageFlags)
	{
		BufferAttachment bufferAttachment{};
		bufferAttachment.dInfo = { type, shaderStageFlags };
		bufferAttachment.buffer = buffer;//{ buffer.buffer, buffer.size, buffer.memory, buffer.memory };
		bufferAttachment.offset = offset;
		bufferAttachment.size = size;
		return bufferAttachment;
	}

	inline BufferAttachment uniformBufferAttachment(IBuffer* buffer, uint32_t offset, uint32_t size, ShaderStageFlagBits shaderStageFlags)
	{
		return makeBufferAttachment(buffer, offset, size, DescriptorType::UNIFORM_BUFFER, shaderStageFlags);
	}

	inline BufferAttachment storageBufferAttachment(Buffer* buffer, uint32_t offset, uint32_t size, ShaderStageFlagBits shaderStageFlags)
	{
		return makeBufferAttachment(buffer, offset, size, DescriptorType::STORAGE_BUFFER_SRV, shaderStageFlags);
	}

	bool checkSuccess(VkResult result);

	bool setupDebugCallbacks(VkInstance instance, VkDebugUtilsMessengerEXT* messenger, VkDebugReportCallbackEXT* reportCallback);

	inline VkPipelineShaderStageCreateInfo shaderStageInfo(VkShaderStageFlagBits shaderStage, Shader& shader, const char* entryPoint)
	{
		VkPipelineShaderStageCreateInfo createInfo{};
		createInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		createInfo.pNext = nullptr;
		createInfo.flags = 0;
		createInfo.stage = shaderStage;
		createInfo.module = shader.shaderModule;
		createInfo.pName = entryPoint;
		createInfo.pSpecializationInfo = nullptr;
		return createInfo;
	}

	inline VkDescriptorSetLayoutBinding descriptorSetLayoutBinding(uint32_t binding, VkDescriptorType descriptorType, VkShaderStageFlags stageFlags, uint32_t descriptorCount = 1)
	{
		return VkDescriptorSetLayoutBinding{
			binding,
			descriptorType,
			descriptorCount,
			stageFlags,
			nullptr
		};
	}

	inline VkWriteDescriptorSet bufferWriteDescriptorSet(VkDescriptorSet ds, const VkDescriptorBufferInfo* bi, uint32_t bindIdx, VkDescriptorType dType)
	{
		VkWriteDescriptorSet descriptorSet{};
		descriptorSet.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		descriptorSet.pNext = nullptr;
		descriptorSet.dstSet = ds;
		descriptorSet.dstBinding = bindIdx;
		descriptorSet.dstArrayElement = 0;
		descriptorSet.descriptorCount = 1;
		descriptorSet.descriptorType = dType;
		descriptorSet.pImageInfo = nullptr;
		descriptorSet.pBufferInfo = bi;
		descriptorSet.pTexelBufferView = nullptr;
		return descriptorSet;
	}

	inline VkWriteDescriptorSet imageWriteDescriptorSet(VkDescriptorSet ds, const VkDescriptorImageInfo* ii, uint32_t bindIdx, VkDescriptorType type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
	{
		VkWriteDescriptorSet descriptorSet{};
		descriptorSet.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		descriptorSet.pNext = nullptr;
		descriptorSet.dstSet = ds;
		descriptorSet.dstBinding = bindIdx;
		descriptorSet.dstArrayElement = 0;
		descriptorSet.descriptorCount = 1;
		descriptorSet.descriptorType = type;
		descriptorSet.pImageInfo = ii;
		descriptorSet.pBufferInfo = nullptr;
		descriptorSet.pTexelBufferView = nullptr;
		return descriptorSet;
	}

	int32_t rateDeviceSuitability(VkPhysicalDevice device);

	SwapchainSupportDetails querySwapchainSupport(VkPhysicalDevice device, VkSurfaceKHR surface);

	VkPresentModeKHR chooseSwapPresentMode(const std::vector<VkPresentModeKHR>& availablePresentModes);

	uint32_t chooseSwapImageCount(const VkSurfaceCapabilitiesKHR& caps);

	VkResult findBestSuitablePhysicalDevice(VkInstance instance, std::function<int32_t(VkPhysicalDevice)> selector, VkPhysicalDevice* physicalDevice);

	uint32_t findQueueFamilies(VkPhysicalDevice device, VkQueueFlags desiredFlags);

	bool downloadImageData(Device& vkDev, VkImage& textureImage, uint32_t texWidth, uint32_t texHeight, VkFormat texFormat, uint32_t layerCount, void* imageData, VkImageLayout sourceImageLayout);

	bool createDepthResources(Device& vkDev, uint32_t width, uint32_t height, Texture& depth);

	bool createTexturedVertexBuffer(Device& vkDev, const char* filename, VkBuffer* storageBuffer, VkDeviceMemory* storageBufferMemory, size_t* vertexBufferSize, size_t* indexBufferSize);

	bool createPBRVertexBuffer(Device& vkDev, const char* filename, VkBuffer* storageBuffer, VkDeviceMemory* storageBufferMemory, size_t* vertexBufferSize, size_t* indexBufferSize);

	bool executeComputeShader(Device& vkDev,
		VkPipeline computePipeline, VkPipelineLayout pl, VkDescriptorSet ds,
		uint32_t xsize, uint32_t ysize, uint32_t zsize);

	bool createComputeDescriptorSetLayout(VkDevice device, VkDescriptorSetLayout* descriptorSetLayout);

	void insertComputedImageBarrier(VkCommandBuffer commandBuffer, VkImage image);


	/* Check if the texture is used as a depth buffer */
	inline bool isDepthFormat(VkFormat fmt) {
		return
			(fmt == VK_FORMAT_D16_UNORM) ||
			(fmt == VK_FORMAT_X8_D24_UNORM_PACK32) ||
			(fmt == VK_FORMAT_D32_SFLOAT) ||
			(fmt == VK_FORMAT_D16_UNORM_S8_UINT) ||
			(fmt == VK_FORMAT_D24_UNORM_S8_UINT) ||
			(fmt == VK_FORMAT_D32_SFLOAT_S8_UINT);
	}

	/* This routine updates one texture discriptor in one descriptor set */
	void updateTextureInDescriptorSetArray(Device& vkDev, VkDescriptorSet ds, Texture t, uint32_t textureIndex, uint32_t bindingIdx);

	bool hasStencilComponent(VkFormat format);

	struct VulkanResources
	{
		VulkanResources(Device* device)
			: m_Device(device)
		{}
		~VulkanResources() {};

		std::vector<Texture> allTextures;
		std::vector<Buffer> allBuffers;

		std::vector<VkFramebuffer> allFramebuffers;
		std::vector<VkRenderPass> allRenderPasses;

		std::vector<VkPipelineLayout> allPipelineLayouts;
		std::vector<VkPipeline> allPipelines;

		std::vector<VkDescriptorSetLayout> allDSLayouts;
		std::vector<VkDescriptorPool> allDPools;

		std::vector<Shader> shaderModules;
		std::map<std::string, uint32_t> shaderMap;

		std::vector<VkImageView> swapchainImageViews;

		VkCommandBuffer computeCommandBuffer;
		VkCommandPool computeCommandPool;

	private:
		Device* m_Device;
	};

	class RenderPass : public IRenderPass
	{
	public:
		explicit RenderPass(const VulkanContext& context, const RenderPassCreateInfo& ci = RenderPassCreateInfo())
			: m_Context(context), info(ci)
		{}

		virtual ~RenderPass() override;

		RenderPassCreateInfo info;
		VkRenderPass handle = VK_NULL_HANDLE;

		bool isMultiview() const { return info.viewMask != 0; }

	private:
		const VulkanContext& m_Context;
	};

	class Framebuffer : public IFramebuffer
	{
	public:
		explicit Framebuffer(const VulkanContext& context)
			: m_Context(context)
		{}

		~Framebuffer() override;

		const FramebufferDesc& getDesc() const override { return desc; }

		FramebufferDesc desc;
		VkRenderPass renderPass = VkRenderPass();
		VkFramebuffer framebuffer = VkFramebuffer();
		RenderPassHandle renderPassOwner;
	private:
		const VulkanContext& m_Context;
	};

	class InputLayout : public IInputLayout
	{
	public:
		std::vector<VertexInputAttributeDesc> inputAttributeDesc;
		std::vector<VertexInputBindingDesc> inputBindingDesc;

		std::vector <VkVertexInputBindingDescription> bindingDescriptions = {};
		std::vector<VkVertexInputAttributeDescription> attributeDescriptions = {};

		virtual uint32_t getNumAttributes() const override;
		virtual const VertexInputAttributeDesc* getVertexAttributeDesc(uint32_t index) const override;

		virtual uint32_t getNumBindings() const override;
		virtual const VertexInputBindingDesc* getVertexBindingDesc(uint32_t index) const override;
	};

	class BindingLayout : public IBindingLayout
	{
	public:
		VkDescriptorSetLayout descriptorSetLayout = VK_NULL_HANDLE;
		BindingLayoutDesc desc{};
		BindlessLayoutDesc bindlessDesc{};
		bool isBindless = false;

		explicit BindingLayout(const VulkanContext &context)
		: m_Context(context)
		{}
		~BindingLayout() override;

		const BindingLayoutDesc *getDesc() const override { return isBindless ? nullptr : &desc; }
		const BindlessLayoutDesc *getBindlessDesc() const override { return isBindless ? &bindlessDesc : nullptr; }

	private:
		const VulkanContext &m_Context;
	};

	class BindingSet : public IBindingSet
	{
	public:
		VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
		VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
		BindingSetDesc desc{};
		BindingLayoutHandle layout;
		std::vector<ResourceHandle> resources;

		BindingSet(const VulkanContext& context);
		virtual ~BindingSet();

		const BindingSetDesc *getDesc() const override { return &desc; }
		IBindingLayout *getLayout() const override { return layout.get(); }

	private:
		const VulkanContext& m_Context;
	};

	class DescriptorTable : public IDescriptorTable
	{
	public:
		VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
		VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
		BindingLayoutHandle layout;
		uint32_t capacity = 0;

		explicit DescriptorTable(const VulkanContext &context)
			: m_Context(context) {}
		~DescriptorTable() override;

		const BindingSetDesc *getDesc() const override { return nullptr; }
		IBindingLayout *getLayout() const override { return layout.get(); }
		uint32_t getCapacity() const override { return capacity; }

	private:
		const VulkanContext &m_Context;
	};

	class GraphicsPipeline : public IGraphicsPipeline
	{
	public:
		GraphicsPipelineDesc desc = {};
		VkPipeline pipeline;
		VkPipelineLayout pipelineLayout;
		VkShaderStageFlags pushConstantsVisibility;
		bool usesBlendConstants = false;

		explicit GraphicsPipeline(const VulkanContext& context)
			: m_Context(context)
		{}

		~GraphicsPipeline() override;
		const GraphicsPipelineDesc& getDesc() const override { return desc; }
	private:
		const VulkanContext& m_Context;
	};

        class ComputePipeline : public IComputePipeline {
        public:
            ComputePipelineDesc desc = {};

            std::vector<BindingLayout*> pipelineBindingLayouts;
            VkPipeline pipeline;
            VkPipelineLayout pipelineLayout;
            VkShaderStageFlags pushConstantsVisibility;
            bool usesBlendConstants = false;

            explicit ComputePipeline(const VulkanContext& context)
                        : m_Context(context)
            {}

            ~ComputePipeline() override;
            const ComputePipelineDesc& getDesc() const override { return desc; }
        private:
            const VulkanContext& m_Context;
        };

	class Device : public IDevice
	{
	public:
		Device(const DeviceDesc& desc);
		virtual ~Device() override;

		Queue* getQueue(CommandQueue queue) const { return m_Queues[int(queue)].get(); }
		VulkanResources* getResources() { return &m_Resources; }

		virtual GraphicsAPI getGraphicsAPI() const override;

		virtual TextureHandle createImage(const TextureDesc& desc) override;

		virtual SamplerHandle createTextureSampler(const SamplerDesc& desc = SamplerDesc()) override;

		virtual SamplerHandle createDepthSampler() override;

		virtual TextureHandle createTextureForNative(VkImage image, VkImageView imageView, const TextureDesc& desc) override;

		VkFormat findSupportedFormat(const std::vector<VkFormat>& candidates, VkImageTiling tiling, VkFormatFeatureFlags features);

		uint32_t findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties);

		virtual Format findDepthFormat() override;

		BufferHandle createUniformBuffer(VkDeviceSize bufferSize);

		virtual BufferHandle createBuffer(const BufferDesc& desc) override;

		virtual BufferHandle createSharedBuffer(const BufferDesc& desc) override;

		virtual BufferHandle addBuffer(const BufferDesc& desc, bool createMapping = false) override;

		inline BufferHandle addUniformBuffer(uint64_t bufferSize, bool createMapping = false)
		{
			BufferDesc desc = BufferDesc{}
				.setSize(bufferSize)
				.setIsUniformBuffer(true)
				.setMemoryProperties(MemoryPropertiesBits::HOST_VISIBLE_BIT | MemoryPropertiesBits::HOST_COHERENT_BIT); /* for debugging we make it host-visible */
			return addBuffer(desc, createMapping);
		}

		inline BufferHandle addIndirectBuffer(VkDeviceSize bufferSize, bool createMapping = false) {
			BufferDesc desc = BufferDesc{}
				.setSize(bufferSize)
				.setIsDrawIndirectBuffer(true) // | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
				.setMemoryProperties(MemoryPropertiesBits::HOST_VISIBLE_BIT | MemoryPropertiesBits::HOST_COHERENT_BIT); /* for debugging we make it host-visible */
			return addBuffer(desc, createMapping);
		}

		inline BufferHandle addStorageBuffer(VkDeviceSize bufferSize, bool createMapping = false)
		{
			BufferDesc desc = BufferDesc{}
				.setSize(bufferSize)
				.setIsStorageBuffer(true)
				.setMemoryProperties(MemoryPropertiesBits::HOST_VISIBLE_BIT | MemoryPropertiesBits::HOST_COHERENT_BIT); /* for debugging we make it host-visible */
			return addBuffer(desc, createMapping); /* for debugging we make it host-visible */
		}

		inline BufferHandle addLocalDeviceStorageBuffer(VkDeviceSize bufferSize, bool createMapping = false)
		{
			BufferDesc desc = BufferDesc{}
				.setSize(bufferSize)
				.setIsStorageBuffer(true)
				.setMemoryProperties(MemoryPropertiesBits::DEVICE_LOCAL_BIT);
			return addBuffer(desc, createMapping);
		}

		/** Copy [data] to GPU device buffer */
		virtual void uploadBufferData(IBuffer* buffer, size_t deviceOffset, const void* data, const size_t dataSize) override;
		virtual void uploadVertexIndexBufferData(IBuffer* buffer, size_t deviceOffset, size_t vertexDataSize, const void* vertexData,
			size_t indexDataSize, const void* indexData, const size_t dataSize) override;
		virtual void uploadMipLevelToStagingBuffer(IBuffer *stagingBuffer, size_t deviceOffset, const void *imageData, const size_t imageSize,
			uint32_t deviceNumRows, uint32_t deviceNumColumns, uint32_t mipDepth, uint32_t layerCount,
			size_t rowPitch,          // from source
			size_t depthPitch,        // from source
			size_t deviceRowSize) override; // GPU expected row size

		/** Copy GPU device buffer data to [outData] */
		void downloadBufferData(const VkDeviceMemory& bufferMemory, VkDeviceSize deviceOffset, void* outData, size_t dataSize);

		virtual void* mapBufferMemory(IBuffer* buffer, size_t offset, size_t size) override;
		virtual void* mapStagingTextureMemory(ITexture* texture, size_t offset, size_t size) override;
		virtual void unmapBufferMemory(IBuffer* buffer) override;
		virtual void unmapStagingTextureMemory(ITexture* texture) override;

		inline uint32_t getVulkanBufferAlignment()
		{
			VkPhysicalDeviceProperties devProps;
			vkGetPhysicalDeviceProperties(m_Context.physicalDevice, &devProps);
			return static_cast<uint32_t>(devProps.limits.minStorageBufferOffsetAlignment);
		}

		bool createColorAndDepthRenderPass(VkRenderPass* renderPass, const RenderPassCreateInfo& ci, const FramebufferDesc& framebufferDesc);
		bool createDepthOnlyRenderPass(VkRenderPass* renderPass, const RenderPassCreateInfo& ci);

		RenderPassHandle addFullScreenPass(const RenderPassCreateInfo ci = RenderPassCreateInfo());

		RenderPassHandle createRenderPass(const FramebufferDesc& framebufferDesc, const RenderPassCreateInfo& ci = {
			true, true, true, eRenderPassBit_Offscreen | eRenderPassBit_First }) override;

		RenderPassHandle addDepthRenderPass(const RenderPassCreateInfo ci = {
			false, true, true, eRenderPassBit_Offscreen | eRenderPassBit_First });

		bool createPipelineLayout(
			std::vector<VkDescriptorSetLayout> &dsLayouts, const PushConstantsDesc &constantsDesc, VkPipelineLayout *pipelineLayout,
			VkShaderStageFlags pushConstantStages);

		bool createPipelineLayoutWithConstants(VkDescriptorSetLayout dsLayout, VkPipelineLayout* pipelineLayout, uint32_t vtxConstSize, uint32_t fragConstSize);

		VkPipelineLayout addPipelineLayout(VkDescriptorSetLayout dsLayout, uint32_t vtxConstSize = 0, uint32_t fragConstSize = 0);

		VkPipeline addPipeline(const GraphicsPipelineDesc& desc, IFramebuffer* framebuffer);

		VkDescriptorPool createDescriptorPool(const BindingLayoutDesc &desc, uint32_t setCount = 1);
		VkDescriptorPool createDescriptorPool(const BindlessLayoutDesc &desc, uint32_t setCount = 1);

		virtual BindingLayoutHandle createBindingLayout(const BindingLayoutDesc &desc) override;
		virtual BindingLayoutHandle createBindlessLayout(const BindlessLayoutDesc &desc) override;
		virtual BindingSetHandle createBindingSet(
			const BindingSetDesc &desc, const BindingLayoutHandle &bindingLayout
		) override;
		virtual bool updateBindingSet(IBindingSet *bindingSet, const BindingSetDesc &desc) override;
		virtual DescriptorTableHandle createDescriptorTable(const BindingLayoutHandle &bindingLayout) override;
		virtual void resizeDescriptorTable(IDescriptorTable *descriptorTable, uint32_t newSize) override;
		virtual bool writeDescriptorTable(
			IDescriptorTable *descriptorTable, const BindingSetItem &item
		) override;
		virtual bool writeDescriptorTable(
			IDescriptorTable *descriptorTable, std::span<const BindingSetItem> items
		) override;

		virtual InputLayoutHandle createInputLayout(
			const VertexInputAttributeDesc* attributes, uint32_t attributeCount,
			const VertexInputBindingDesc* bindings, uint32_t bindingCount) override;

		bool createColorAndDepthFramebuffers(VkRenderPass renderPass, VkImageView depthImageView, std::vector<VkFramebuffer>& swapchainFramebuffers);

		virtual FramebufferHandle createFramebuffer(const RenderPassHandle& renderPass, const FramebufferDesc& desc) override;

		std::vector<VkFramebuffer> addFramebuffers(VkRenderPass renderPass, VkImageView depthView = VK_NULL_HANDLE);

		virtual ShaderHandle createShaderModule(const char* fileName, const std::vector<unsigned int>& SPIRV) override;

		virtual CommandListHandle createCommandList(const CommandListParameters& params) override;
		virtual uint64_t executeCommandLists(std::vector<IRHICommandList*>& commandLists, size_t numCommandLists, CommandQueue executionQueue) override;

		virtual bool waitForIdle() override;
		virtual void runGarbageCollection() override;

		// vulkan::IDevice implementation
		VkSemaphore getQueueSemaphore(CommandQueue queueID) override;
		void queueWaitForSemaphore(CommandQueue waitQueueID, VkSemaphore semaphore, uint64_t value) override;
		void queueSignalSemaphore(CommandQueue executionQueueID, VkSemaphore semaphore, uint64_t value) override;

		// Pipeline cache
		void initPipelineCache(const std::vector<uint8_t>& initialData = {}) override;
		std::vector<uint8_t> getPipelineCacheData() const override;

	private:
		VulkanContext m_Context;
		DeviceDesc m_DeviceDesc;
		VulkanResources m_Resources;

		// array of submission queues
		std::array<std::unique_ptr<Queue>, uint32_t(CommandQueue::Count)> m_Queues;

		// a list of all queues indices (for shared buffer allocations)
		std::vector<uint32_t> m_DeviceQueueIndices;

		virtual GraphicsPipelineHandle createGraphicsPipeline(const GraphicsPipelineDesc& desc, IFramebuffer* framebuffer) override;
	        virtual ComputePipelineHandle createComputePipeline(const ComputePipelineDesc& desc) override;
	};

	class CommandList : public IRHICommandList
	{
	public:
		CommandList(Device* device, VulkanContext& context, const CommandListParameters& parameters);
		virtual ~CommandList() override;

		void executed(Queue &queue, uint64_t submissionID);

		virtual void beginSingleTimeCommands() override;
		virtual void endSingleTimeCommands() override;
		virtual void clearState() override;
		virtual void queueWaitIdle() override;

		virtual void copyBuffer(IBuffer* srcBuffer, IBuffer* dstBuffer, size_t size) override;
		virtual void writeBuffer(IBuffer* srcBuffer, size_t size, const void* data) override;
		void clearBufferUInt(IBuffer *buffer, uint32_t clearValue) override;
		virtual void transitionBufferLayout(IBuffer* texture, ImageLayout oldLayout, ImageLayout newLayout) override;
		void transitionBufferLayoutCmd(VkBuffer buffer, VkFormat format, VkAccessFlags oldAccess, VkAccessFlags newAccess, uint32_t offset = 0, uint32_t size = 0);

		/* VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL for real update of an existing texture */
                virtual bool updateTextureImage(
                    ITexture *texture, uint32_t mipLevel, uint32_t baseArrayLayer, const void *imageData,
                    size_t rowPitch = 0, size_t depthPitch = 0
                ) override;

		virtual void copyBufferToImage(IBuffer* buffer, ITexture* texture, uint32_t mipLevel = 0, uint32_t baseArrayLayer = 0) override;
		virtual void copyMIPBufferToImage(IBuffer* buffer, ITexture* texture) override;
		void copyImageToBuffer(VkImage image, VkBuffer buffer, uint32_t width, uint32_t height, uint32_t layerCount = 1);
		virtual void copyTexture(ITexture *srcTexture, const TextureSubresource &srcSubresource, const TextureRegion &srcRegion,
			ITexture *dstTexture, const TextureSubresource &dstSubresource, const TextureRegion &dstRegion) override;
		virtual void copyTextureToBuffer(ITexture *srcTexture, const TextureSubresource &srcSubresource,
			const TextureRegion &srcRegion, IBuffer *dstBuffer) override;
		virtual void blitTexture(ITexture *srcTexture, const TextureSubresource &srcSubresource, const TextureRegion &srcRegion,
			ITexture *dstTexture, const TextureSubresource &dstSubresource, const TextureRegion &dstRegion, RHI::SamplerFilter filter) override;
		virtual void resolveTexture(ITexture* srcTexture, const TextureSubresource& srcSubresource, ITexture* dstTexture, const TextureSubresource dstSubresource) override;
		virtual void clearColorTexture(ITexture* texture, const TextureSubresource& subresource, const Color& color) override;
                virtual void clearDepthStencilTexture(
                    ITexture *texture, TextureSubresource subresources, bool clearDepth, bool clearStencil,
                    float depthValue, uint32_t stencilValue
                ) override;
		virtual void clearAttachments(std::vector<ITexture*> colorAttachments, ITexture* depthAttachment, const std::vector<Rect>& rects) override;

		void beginRenderPass(Framebuffer* framebuffer);
		void endRenderPass();

		void setGraphicsState(const GraphicsState& state) override;
		void draw(const DrawArguments& args) override;
		void drawIndexed(const DrawArguments& args) override;
		void drawIndirect(uint32_t offsetBytes, uint32_t drawCount = 1) override;
		void drawIndexedIndirect(uint32_t offsetBytes, uint32_t drawCount = 1) override;
		void drawIndirectCount(
                    uint32_t indirectOffsetBytes, IBuffer *countBuffer, uint32_t countOffsetBytes,
                    uint32_t maxDrawCount, uint32_t stride = sizeof(DrawIndirectArguments)
                ) override;
		void drawIndexedIndirectCount(
                    uint32_t indirectOffsetBytes, IBuffer *countBuffer, uint32_t countOffsetBytes,
                    uint32_t maxDrawCount, uint32_t stride = sizeof(DrawIndexedIndirectArguments)
                ) override;

	        void setComputeState(const ComputeState& state) override;
	        void dispatch(uint32_t groupsX, uint32_t groupsY = 1, uint32_t groupsZ = 1) override;

		void bindBindingSets(VkPipelineBindPoint bindPoint, VkPipelineLayout pipelineLayout, const BindingSetVector& bindings);
		bool validateBindingSets(
			const BindingSetVector &bindingSets, const std::vector<BindingLayoutHandle> &bindingLayouts
		) const;
		void setPushConstants(const void* data, size_t byteSize) override;

                void beginTrackingTextureState(ITexture *texture, TextureSubresource subresource, ResourceStates states) override;
	        void setTextureState(ITexture *texture, TextureSubresource subresource, ResourceStates states) override;
	        void setPermanentTextureState(ITexture *texture, ResourceStates states) override;
                void setEnableUavBarriersForTexture(ITexture *texture, bool enableBarriers) override;
                void beginTrackingBufferState(IBuffer *buffer, ResourceStates states) override;
                void setBufferState(IBuffer *buffer, ResourceStates states) override;
                void setPermanentBufferState(IBuffer *buffer, ResourceStates states) override;
                void setEnableUavBarriersForBuffer(IBuffer *buffer, bool enableBarriers) override;
                void setTextureStatesForFramebuffer(IFramebuffer *framebuffer);
                void setResourceStatesForBindingSet(IBindingSet *bindingSet);
                void commitBarriers() override;

		TrackedCommandBufferPtr getCurrentCommandBuffer() const { return m_CurrentCommandBuffer; }

	private:
		Device* m_Device;
		const VulkanContext& m_Context;
		CommandListParameters m_CommandListParameters;

                CommandListStateTracker m_StateTracker;
                bool m_EnableAutoBarriers = true;

		TrackedCommandBufferPtr m_CurrentCommandBuffer;

		VkCommandPool m_CommandPool;
		VkCommandBuffer m_CommandBuffer;

		VkPipelineLayout m_CurrentPipelineLayout;
		VkShaderStageFlags m_CurrentPushConstantsVisibility;

		GraphicsState m_CurrentGraphicsState{};
	        ComputeState m_CurrentComputeState{};
	        bool m_BindingStatesDirty = false;

	        void requireTextureState(ITexture *texture, const TextureSubresource &subresource, ResourceStates requiredState);
                void requireBufferState(IBuffer *buffer, ResourceStates requiredState);
                void trackResourcesAndBarriers(const GraphicsState &state);
	};
}
