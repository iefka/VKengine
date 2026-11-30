#include"DE_RenderSystem.hpp"
#include"core/DE_RenderContext.hpp"
#include"core/DE_PassContext.hpp"
#include"core/DE_Assert.hpp"
#include"DE_GeometryPool.hpp"
#include"DE_Descriptors.hpp"
#include"DE_Device.hpp"
#include"DE_Camera.hpp"
#include"DE_GameObject.hpp"
#include"DE_FrameData.hpp"
#include"Material.hpp"
#include"SSBO/DE_TransformBuffer.hpp"
#include"DE_IndirectCommandBuffer.hpp"

#include"third_party/imgui/imgui.h"
#include<ranges>
#include<numeric>
#include<vector>

namespace de {

	RenderSystem::RenderSystem (const RenderContext& renderContext, const PassContext& passContext) 
		:device_{renderContext.device}{

		vertexShader_ = std::make_unique<de::Shader>(*device_, "Shaders/bin/vertex.vert.spv");
		fragmentShader_ = std::make_unique<de::Shader>(*device_, "Shaders/bin/fragment.frag.spv");

		gridData.vertexShader = std::make_unique<de::Shader>(*device_, "Shaders/bin/gridVertex.vert.spv");
		gridData.fragmentShader = std::make_unique<de::Shader>(*device_, "Shaders/bin/gridFragment.frag.spv");


		auto layouts = kSlots
		|std::views::transform([&](auto slot){
			return renderContext.descriptorLayouts->get(slot);
		})
		|std::ranges::to<std::vector>();

		auto gridLayout = renderContext.descriptorLayouts->get(SetSlot::eGlobal);

		createPipeline(passContext.extent, layouts, renderContext.pipelinesCache,
		passContext.colorFormat, passContext.depthFormat);

		createGridPipeline(passContext.extent, std::span(&gridLayout, 1), renderContext.pipelinesCache,
		passContext.colorFormat, passContext.depthFormat);
	}

	void RenderSystem::setGeometryPool(const GeometryPool& geometryPool){
		geometryPool_ = &geometryPool;
	}


	void RenderSystem::drawGrid(const FrameInfo& frameInfo){
		if(!gridData.drawGrid){return;}

		const auto pipelineLayout = *gridData.pipeline->getLayout();
		const auto pipeline = *gridData.pipeline->getPipeline();
		const auto cmd = frameInfo.commandBuffer;

		cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
		std::array<vk::DescriptorSet, 1> sets{};
		sets[std::to_underlying(SetSlot::eGlobal)]      = frameInfo.descriptorSet;
		bindSets(cmd, pipelineLayout, sets);
		cmd.draw(6,1,0,0);
	}

	void RenderSystem::renderGameObjects(const FrameInfo& frameInfo) {
		DE_ASSERT(transformBuffer_ && indirectBuffer_ && defaultMaterial_);

		drawGrid(frameInfo);

		const auto pipelineLayout = *graphicsPipeline_->getLayout();
		const auto pipeline = *graphicsPipeline_->getPipeline();
		const auto cmd = frameInfo.commandBuffer;

		transforms_.clear();
		indirectCommands_.clear();
		meshToBatch_.clear();
		batchObjects_.clear();

		//mesh group
		for (auto& kv : frameInfo.gameObjects) {
			auto& object = kv.second;
			if (!object.mesh) continue;

			auto [it, inserted] = meshToBatch_.try_emplace(object.mesh.get(),
				static_cast<uint32_t>(batchObjects_.size()));
			if (inserted) batchObjects_.emplace_back();
			batchObjects_[it->second].push_back(&object);
		}

		// -instance and command
		for (auto& [meshPtr, batchIndex] : meshToBatch_) {
			Mesh& mesh = *const_cast<Mesh*>(meshPtr);      
			const auto& objects = batchObjects_[batchIndex];

			const uint32_t subMeshCount = static_cast<uint32_t>(mesh.getSubMeshes().size());
			if (subMeshCount == 0) continue;

			//once per obj
			scratch_.clear();
			scratch_.reserve(objects.size());
			for (const GameObject* object : objects) {
			
				const glm::mat4 modelMatrix = object->transform.mat4();
				scratch_.push_back(GPUTransformData{
					.modelMatrix  = modelMatrix,
					.normalMatrix = glm::mat4{ object->transform.normalMatrix(modelMatrix) }
				});
			}

			for (uint32_t s = 0; s < subMeshCount; ++s) {
				const uint32_t firstInstance = static_cast<uint32_t>(transforms_.size());

				for (size_t i = 0; i < objects.size(); ++i) {
					const GameObject* object = objects[i];
					const Material* material =
						(s < object->materialsByMesh_.size() && object->materialsByMesh_[s])
							? object->materialsByMesh_[s].get()
							: defaultMaterial_.get();

					GPUTransformData t = scratch_[i];
					t.materialIndex = material->getMaterialIndex(frameInfo.frameIndex);
					transforms_.push_back(t);
				}

				auto command = mesh.getIndirectCommand(s, firstInstance);
				command.setInstanceCount(static_cast<uint32_t>(objects.size()));
				indirectCommands_.push_back(command);
			}
		}

		DE_ASSERT(std::accumulate(indirectCommands_.begin(), indirectCommands_.end(), 0u,
			[](uint32_t sum, const vk::DrawIndexedIndirectCommand& c) { return sum + c.instanceCount; })
			== transforms_.size());

		cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
		if (geometryPool_) geometryPool_->bind(frameInfo.commandBuffer);

		transformBuffer_->upload(frameInfo.frameIndex, transforms_);
		indirectBuffer_->upload(frameInfo.frameIndex, indirectCommands_);

		std::array<vk::DescriptorSet, kSlots.size()> sets{};
		sets[std::to_underlying(SetSlot::eGlobal)]      = frameInfo.descriptorSet;
		sets[std::to_underlying(SetSlot::eTextures)]    = materialDescriptorSet_;
		sets[std::to_underlying(SetSlot::eMaterialData)] = materialBufferDescriptorSet_;
		sets[std::to_underlying(SetSlot::eTransforms)]  = transformBuffer_->getDescriptorSet(frameInfo.frameIndex);
		for (uint32_t i = 0; i < kSlots.size(); ++i) DE_ASSERT(sets[i]);
		bindSets(cmd, pipelineLayout, sets);

		if (!indirectCommands_.empty()) {
			cmd.drawIndexedIndirect(indirectBuffer_->getBuffer(frameInfo.frameIndex),
				0, static_cast<uint32_t>(indirectCommands_.size()),
				sizeof(vk::DrawIndexedIndirectCommand));
		}
	}

	void RenderSystem::createPipeline(const vk::Extent2D extent, 
		const std::span<const vk::DescriptorSetLayout> descriptorSetLayouts,
	 	const	vk::PipelineCache& cache,
		vk::Format colorFormat, vk::Format depthFormat) {

		const auto& vertexAttributes = de::Mesh::Vertex::getAttributes();
		const auto& bindingDescription = de::Mesh::Vertex::getBindings();

		auto vertexInputState = vk::PipelineVertexInputStateCreateInfo{}
			.setVertexAttributeDescriptions(vertexAttributes)
			.setVertexBindingDescriptions(bindingDescription);

		const auto rasterizationState = vk::PipelineRasterizationStateCreateInfo{}
			.setDepthClampEnable(false)
			.setRasterizerDiscardEnable(false)
			.setCullMode(vk::CullModeFlagBits::eBack)
			.setFrontFace(vk::FrontFace::eCounterClockwise)
			.setLineWidth(1.f);

		auto colorBlendAttachment = vk::PipelineColorBlendAttachmentState{}
			.setBlendEnable(false)
			.setColorWriteMask(vk::ColorComponentFlagBits::eR |
				vk::ColorComponentFlagBits::eG |
				vk::ColorComponentFlagBits::eB |
				vk::ColorComponentFlagBits::eA);
		auto colorBlendState = vk::PipelineColorBlendStateCreateInfo{}
		.setAttachments(colorBlendAttachment);

		const auto depthStencil = vk::PipelineDepthStencilStateCreateInfo{}
			.setDepthTestEnable(true)
			.setDepthWriteEnable(true)
			.setDepthCompareOp(vk::CompareOp::eLess)
			.setDepthBoundsTestEnable(false);

		auto multisampleInfo = vk::PipelineMultisampleStateCreateInfo{}
		.setRasterizationSamples(vk::SampleCountFlagBits::e1);


		std::vector<vk::DynamicState> dynamicStates{                                         
			vk::DynamicState::eViewport,
			vk::DynamicState::eScissor
		};

		auto builder = de::GraphicsBuilder()
			.addFragmentShader("main", fragmentShader_->getShaderModule())
			.addVertexShader("main", vertexShader_->getShaderModule())
			.setRenderingFormat(colorFormat, depthFormat)
			.setInputAssemblyState(vk::PrimitiveTopology::eTriangleList)
			.setViewportState(extent)
			.setRasterizationState(rasterizationState)
			.setMultisampleState(multisampleInfo)
			.setDynamicStates(dynamicStates)
			.setPipelineCache(cache)
			.setDsLayouts(descriptorSetLayouts)
			.setVertexInputState(vertexInputState)
			.setColorBlendState(colorBlendState)
			.setDepthStencilState(depthStencil);

		graphicsPipeline_ = std::make_unique<de::GraphicsPipeline>(*device_, builder);
	}

	void RenderSystem::createGridPipeline(const vk::Extent2D extent, 
		const std::span<const vk::DescriptorSetLayout> descriptorSetLayouts,
		const vk::PipelineCache& cache,
		vk::Format colorFormat, vk::Format depthFormat){

		auto vertexInputState = vk::PipelineVertexInputStateCreateInfo{};

		const auto rasterizationState = vk::PipelineRasterizationStateCreateInfo{}
			.setDepthClampEnable(false)
			.setRasterizerDiscardEnable(false)
			.setCullMode(vk::CullModeFlagBits::eNone)
			.setFrontFace(vk::FrontFace::eCounterClockwise)
			.setLineWidth(1.f);

		auto colorBlendAttachment = vk::PipelineColorBlendAttachmentState{}
			.setBlendEnable(true)
			.setSrcColorBlendFactor(vk::BlendFactor::eSrcAlpha)
			.setDstColorBlendFactor(vk::BlendFactor::eOneMinusSrcAlpha)
			.setColorWriteMask(vk::ColorComponentFlagBits::eR |
				vk::ColorComponentFlagBits::eG |
				vk::ColorComponentFlagBits::eB |
				vk::ColorComponentFlagBits::eA);
		auto colorBlendState = vk::PipelineColorBlendStateCreateInfo{}
			.setAttachments(colorBlendAttachment);

		const auto depthStencil = vk::PipelineDepthStencilStateCreateInfo{}
			.setDepthTestEnable(true)
			.setDepthWriteEnable(false)
			.setDepthCompareOp(vk::CompareOp::eLess)
			.setDepthBoundsTestEnable(false);

		auto multisampleInfo = vk::PipelineMultisampleStateCreateInfo{}
		.setRasterizationSamples(vk::SampleCountFlagBits::e1);


		std::vector<vk::DynamicState> dynamicStates{                                         
			vk::DynamicState::eViewport,
			vk::DynamicState::eScissor
		};

		auto builder = de::GraphicsBuilder()
			.addFragmentShader("main", gridData.fragmentShader->getShaderModule())
			.addVertexShader("main", gridData.vertexShader->getShaderModule())
			.setRenderingFormat(colorFormat, depthFormat)
			.setInputAssemblyState(vk::PrimitiveTopology::eTriangleList)
			.setViewportState(extent)
			.setRasterizationState(rasterizationState)
			.setMultisampleState(multisampleInfo)
			.setDynamicStates(dynamicStates)
			.setPipelineCache(cache)
			.setDsLayouts(descriptorSetLayouts)
			.setVertexInputState(vertexInputState)
			.setColorBlendState(colorBlendState)
			.setDepthStencilState(depthStencil);

		gridData.pipeline = std::make_unique<de::GraphicsPipeline>(*device_, builder);
	}
	void RenderSystem::drawControlUI(){
		ImGui::Checkbox("Show grid", &gridData.drawGrid);
	}
}
