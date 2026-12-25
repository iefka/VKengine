
#include "DE_Application.hpp"
#include "DE_Memory.hpp"
#include "DE_Shaders.hpp"
#include "DE_Pipeline.hpp"
#include "DE_Renderer.hpp"
#include "DE_CommandBuffers.hpp"
#include "DE_PushConstants.hpp"
#include "Utility/DE_Debug.hpp"
#include"DE_MaterialBuffer.hpp"
#include"DE_BindlessTextureRegistry.hpp"
#include"DE_IndirectCommandBuffer.hpp"
#include"SSBO/DE_TransformBuffer.hpp"
#include "Utility/DE_Utility.hpp"
#include "Material.hpp"
#include "DE_MaterialData.hpp"
#include"gpu/DE_UploadContext.hpp"
#include"Scene/DE_SceneLoader.hpp"

#include"third_party/imgui/imgui.h"
#include"third_party/imgui/backends/imgui_impl_vulkan.h"
#include"third_party/imgui/backends/imgui_impl_glfw.h"


#include <array>
#include <stdexcept>
#include <unordered_map>
#include <filesystem>
#include <expected>
#include <cstdint>
#include <random>
#include <print>


// ============================================================================
// AppTimer Implementation
// ============================================================================

AppTimer::AppTimer() { reset(); }

void AppTimer::reset() {
	startTime_ = std::chrono::steady_clock::now();
	lastFrameTime_ = startTime_;
	totalTime_ = 0.0f;
	deltaTime_ = 0.0f;
}

float AppTimer::getDeltaTime() {
	auto currentTime = std::chrono::steady_clock::now();
	deltaTime_ = std::chrono::duration<float>(currentTime - lastFrameTime_).count();
	totalTime_ = std::chrono::duration<float>(currentTime - startTime_).count();
	lastFrameTime_ = currentTime;
	return deltaTime_;
}

float AppTimer::getTotalTime() const { return totalTime_; }


void FrameCounter::tick(float deltaTime){

	++numFrames_;
	accumulatedTime_ += deltaTime;

	if (accumulatedTime_ < avgIntervalSec_){return;}

	currentFPS_ = static_cast<float>(
		numFrames_ / accumulatedTime_
		);
	numFrames_ = 0;
	accumulatedTime_ = 0;
}

// ============================================================================
// Application Implementation
// ============================================================================

Application::Application(const ApplicationConfig& config)
	: config_(config), window_(config.windowWidth, config.windowHeight, config.windowTitle) {
	initVulkan();
	initResources();
}

Application::~Application() {}


void Application::initVulkan() {
	auto extensions = getRequiredExtensions();
	std::vector<const char*> layers{};

	instance_ = std::make_unique<de::Instance>(
		config_.applicationName,
		config_.applicationVersion,
		config_.engineName,
		config_.engineVersion,
		extensions,
		layers
	);

	window_.createSurface(*instance_);

	std::vector<const char*> deviceExtensions{VK_KHR_SWAPCHAIN_EXTENSION_NAME};
	device_ = std::make_unique<de::Device>(*instance_, *window_.getSurface(), deviceExtensions);

	window_.selectSurfaceFormat(*device_,{vk::Format::eR8G8B8A8Srgb,vk::ColorSpaceKHR::eSrgbNonlinear});
}

void Application::initResources() {
	
	initDescriptorSets();
	initCommandPool();
	initGameObjects();
	initRenderer();
	initSystems();
	preparePasses();
}

void Application::initDescriptorSets() {

	constexpr uint32_t maxUniqueTextures = 64;

	globalPool_ = std::make_unique<de::DescriptorPool>(
		de::DescriptorPool::Builder(*device_)
		.setMaxSets(maxUniqueTextures)
		.addPoolSize(vk::DescriptorType::eCombinedImageSampler, maxUniqueTextures)
		.build()
	);

	//set 0
	descriptorLayouts_.try_emplace("ubo",de::DescriptorSetLayout::Builder{*device_}
		.addBinding(0, vk::DescriptorType::eUniformBuffer, vk::ShaderStageFlagBits::eAllGraphics)
		.build()
	);	

}

void Application::preparePasses(){

	mainPass_ = std::make_unique<de::MainRenderPass>(*device_,
		*renderer_,
		*skyboxSystem_,
		*renderSystem_,
		*pointLightSystem_,
		*controlledCamera_,
		gameObjects,
		descriptorLayouts_.at("ubo")
		);

	guiPass_ = std::make_unique<de::GUIRenderPass>(
		*instance_,
		renderContext_,
		window_,
		*renderer_
	);

	renderer_->registerPass(mainPass_.get());
	renderer_->registerPass(guiPass_.get());
	renderer_->registerCompute(computeTexture_.get());
	renderer_->registerCompute(computeGeometry_.get());


}

namespace {
	std::string meshErrorMessage(const std::string& path, const std::string& error) {
		std::error_code ec;
		return std::format("'{}' (resolved: '{}'): {}",
			path, std::filesystem::absolute(path, ec).string(), error);
	}
}

void Application::initGameObjects() {

	constexpr uint32_t kMaxTextures = 1024u;
	constexpr uint32_t kMaterialInitialCapacity = 256u;

	upload_ = std::make_unique<de::UploadContext>(*device_);
	upload_->begin();
	bindlessRegistry_ = std::make_unique<de::BindlessTextureRegistry>(*device_, kMaxTextures);
	materialBuffer_ = std::make_unique<de::MaterialBuffer>(*device_, kMaterialInitialCapacity);
	materialManager_ = std::make_unique<de::MaterialManager>(*device_,*upload_, *bindlessRegistry_, *materialBuffer_);
	transformBuffer_ = std::make_unique<de::TransformBuffer>(*device_, config_.framesInFlight);
	indirectBuffer_ = std::make_unique<de::IndirectCommandBuffer>(*device_, config_.framesInFlight);
	geometryPool = std::make_unique<de::GeometryPool>(*device_, *upload_);
	computeTexture_ = std::make_unique<de::ComputeTextureTarget>(*device_, vk::Extent2D{ 2048, 2048 },
		config_.framesInFlight, "Shaders/bin/compute.comp.spv");
	std::vector<de::Material::FrameBinding> computeFrames;
	computeFrames.reserve(computeTexture_->getFramesInFlight());

	
	auto grid = de::Mesh::GridDesc{
		.resolutionU = 1024,
		.resolutionV = 1024};
	auto computeTorusKnotModel = de::Mesh::prepareForComputeMesh(*geometryPool,grid);
	computeGeometry_ = std::make_unique<de::RuntimeComputeGeometry>(*device_,
		*geometryPool,computeTorusKnotModel->getPositionInPool(),grid);

	for (uint32_t frame = 0; frame < computeTexture_->getFramesInFlight(); ++frame) {
		const de::ITextureSource& view = computeTexture_->getTextureSource(frame);

		de::GPUMaterialData gpuMaterial{};
		gpuMaterial.diffuseColor = glm::vec4{ 1.0f };
		gpuMaterial.specularColor = glm::vec4{ 0.0f, 0.0f, 0.0f, 1.0f };
		gpuMaterial.diffuseTexIndex = bindlessRegistry_->registerTexture(view);

		const uint32_t materialIndex = materialBuffer_->upload(*upload_,gpuMaterial);
		computeFrames.push_back(de::Material::FrameBinding
			{ .materialIndex = materialIndex});
	}

	auto computeMaterial = std::make_shared<de::Material>(
		std::move(computeFrames));
	controlledCamera_ = std::make_unique<de::ControlledCamera>(window_);

	auto scene = de::loadSceneFile("Scenes/main.scene.json");
	if(!scene){
		std::println("[scene] loading skipped: {0}", scene.error());
		return;
	}

	struct LoadedMesh{
		std::shared_ptr<de::Mesh> mesh;
		std::vector<std::shared_ptr<de::Material>> materials; 
	};
	std::unordered_map<std::string, LoadedMesh> meshCache;

	auto loadMesh = [&](const std::string& meshPath)
		-> std::expected<const LoadedMesh*, std::string>{

		if(auto it = meshCache.find(meshPath); it != meshCache.end()){
			return &it->second;
		}
		auto model = de::Mesh::loadFromFile(*geometryPool, meshPath);
		if(!model){
			std::error_code ec;
			return std::unexpected( meshErrorMessage(meshPath, model.error()));
		}
		auto materials = materialManager_->resolveMaterials(
			model->materials, model->defaultMaterialIDs, model->mtlBaseDir
		);
		auto[it, inserted] = meshCache.try_emplace(meshPath, LoadedMesh{
			.mesh = std::shared_ptr<de::Mesh>(std::move(model->mesh)),
			.materials = std::move(materials)
		});
		return &it->second;
	};

	for(const auto& desc : scene->objects){
		auto loaded = loadMesh(desc.meshPath);
		if(!loaded){
			std::println("[scene] object skipped '{0}': {1}",
				desc.name, loaded.error()
			);
			continue;
		}
		
		auto object = de::GameObject::createGameObject();
		object.mesh = (*loaded)->mesh;
		object.materialsByMesh_ = desc.hasComputeMaterial ?
			std::vector<std::shared_ptr<de::Material>>(
				object.mesh->getSubMeshes().size(), computeMaterial)
			:(*loaded)->materials;

		object.transform.translation = desc.transform.translation;
		object.transform.rotation = glm::radians(desc.transform.rotationDeg);
		object.transform.scale = desc.transform.scale;
		gameObjects.emplace(object.getId(), std::move(object));
	}

	std::println("[scene] objects={} fields={} uniqueMeshes={}",
    	scene->objects.size(), scene->fields.size(), meshCache.size());

	std::vector<glm::vec3> lightColors{
	  {1.f, .1f, .1f},
	  {.1f, .1f, 1.f},
	  {.1f, 1.f, .1f},
	  {1.f, 1.f, .1f},
	  {.1f, 1.f, 1.f},
	  {1.f, 1.f, 1.f} 
	};

	for (size_t i = 0; i < lightColors.size(); i++) {
		auto pointLight = de::GameObject::makePointLight(1.f,0.1f);
		pointLight.color = lightColors[i];
		auto rotateLight = glm::rotate(
			glm::mat4(1.f),
			(i * glm::two_pi<float>()) / lightColors.size(),
			{ 0.f, 1.f, 0.f });
		pointLight.transform.translation = glm::vec3(rotateLight * glm::vec4(1.f, 3.f, 1.f, 1.f));
		gameObjects.emplace(pointLight.getId(), std::move(pointLight));
	}
	upload_->flush();
}

void Application::initSystems(){

	layoutCache_ = std::make_unique<de::DescriptorSetLayoutCache>();
	pipelineCache_ = std::make_unique<de::PipelineCache>(device_.get());

	layoutCache_->ensure(de::SetSlot::eGlobal,       descriptorLayouts_.at("ubo").getLayout());
	layoutCache_->ensure(de::SetSlot::eTextures,     bindlessRegistry_->getDescriptorLayout());
	layoutCache_->ensure(de::SetSlot::eMaterialData, materialBuffer_->getDescriptorLayout().getLayout());
	layoutCache_->ensure(de::SetSlot::eTransforms,    transformBuffer_->getDescriptorLayout().getLayout());

	renderContext_ = {
		.device = device_.get(),
		.descriptorLayouts = layoutCache_.get(),
		.descriptors = nullptr,
		.pipelinesCache = pipelineCache_->getCache()
	};

	passContext_ = {
		.colorFormat = window_.getSurfaceFormat().format,
		.extent = window_.getExtent()
	};

	renderSystem_ = std::make_unique<de::RenderSystem>(renderContext_, passContext_);
	renderSystem_->setGeometryPool(*geometryPool);
	renderSystem_->setDefaultMaterial(materialManager_->getDefaultMaterial());
	renderSystem_->setMaterialDescriptorSet(bindlessRegistry_->getDescriptorSet());
	renderSystem_->setMaterialBufferDescriptorSet(materialBuffer_->getDescriptorSet());
	renderSystem_->setIndirectBuffer(*indirectBuffer_);
	renderSystem_->setTransformBuffer(*transformBuffer_);

	pointLightSystem_ = std::make_unique<de::PointLightSystem>(renderContext_, passContext_);

	skyboxSystem_ = std::make_unique<de::SkyBoxSystem>(
		renderContext_, passContext_,
		*globalPool_, "Materials/Textures/Cubemap_Sky_01.png"
	);
}

void Application::initRenderer() {
	renderer_ = 
		std::make_unique<de::Renderer>(
			*device_,
			window_,
			*commandPool_,
			config_.swapchainImageCount,
			config_.framesInFlight
	);
}

void Application::initCommandPool () {
	const auto& graphicsQueue = device_->getGraphicsQueue();
	commandPool_ = std::make_unique<de::CommandPool>(*device_, graphicsQueue.queuFamilyIndex, vk::CommandPoolCreateFlagBits::eResetCommandBuffer);
}

void Application::drawUI(){

	ImGui_ImplVulkan_NewFrame();
	ImGui_ImplGlfw_NewFrame();
	ImGui::NewFrame();
	
	//there my ui
	std::string fps("FPS: " + std::to_string(fpsCounter.getFPS()));

	ImGui::StyleColorsClassic();
	ImGui::TextUnformatted(fps.c_str());
	renderSystem_->drawControlUI();
	computeGeometry_->drawControlUI();

	//end
	ImGui::Render();

}

std::vector<const char*> Application::getRequiredExtensions() {
	std::vector<const char*> extensions;
	uint32_t extCount;
	const char** glfwExtensions = glfwGetRequiredInstanceExtensions(&extCount);
	for (uint32_t i = 0; i < extCount; ++i) 
		extensions.push_back(glfwExtensions[i]);
	return extensions;
}

std::pair<vk::Viewport, vk::Rect2D> getViewportState(const vk::Extent2D& viewportExtent) {

	auto viewport = vk::Viewport{}
		.setX(0.f)
		.setY(0.f)
		.setWidth(static_cast<float>(viewportExtent.width))
		.setHeight(static_cast<float>(viewportExtent.height))
		.setMinDepth(0.0f)
		.setMaxDepth(1.f);

	auto scissors = vk::Rect2D{ {0,0},viewportExtent };

	return std::pair<vk::Viewport, vk::Rect2D>(viewport, scissors);
};


void Application::renderFrame() {

	drawUI();
	renderer_->renderFrame();
}


void Application::mainLoop() {
	bool wasMinimized = false;

	while (!window_.shouldClose()) {
		glfwPollEvents();

#pragma region minimize_skip
		bool minimized = window_.isMinimized();

		if (minimized) {
			if (!wasMinimized) {           
				std::cout << "frame skipped" << std::endl;
				wasMinimized = true;
			}
			continue;                       
		}
		else {
			wasMinimized = false;           
		}
#pragma endregion skip frame while window minimized

		float deltaTime = timer_.getDeltaTime();
		float totalTime = timer_.getTotalTime();

		handleInputs(deltaTime);
		updateScene(deltaTime, totalTime);
		renderFrame();
		fpsCounter.tick(deltaTime);

	}
	cleanup();
}

void Application::cleanup() { if (device_) device_->getLogicalDevice().waitIdle(); }

void Application::run() { 
	timer_.reset(); 
	mainLoop(); 
}

void Application::handleInputs(float deltaTime) {
	
	controlledCamera_->handleInputs(deltaTime, GLFW_KEY_C);
}

void Application::updateScene(float deltaTime, float totalTime) {
	
	computeGeometry_->updateTime(deltaTime);
	computeTexture_->updateTime(totalTime);
	controlledCamera_->updateCamera();
	mainPass_->updateTime(deltaTime, totalTime);

}


