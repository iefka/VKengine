#pragma once
#include"glm_config.hpp"

#include<cstdint>
#include<expected>
#include<filesystem>
#include<string>
#include<vector>

namespace de{

    struct SceneTransformDescription{
        glm::vec3 translation{0.f};
        glm::vec3 rotationDeg{0.f};
        glm::vec3 scale{1.f};
    };

    struct SceneObjectDescription{
        std::string name;
        std::string meshPath;
        SceneTransformDescription transform;
        bool hasComputeMaterial = false;
    };

    struct SceneFieldDescription{
        std::string name;
        std::string meshPath;
        uint32_t count = 0;
        uint32_t seed = 1337;
        glm::vec3 bounds{0.f};
        glm::vec2 scaleRange{1.f, 1.f};
        bool hasComputeMaterial;
    };

    struct SceneDescription{
        uint32_t version = 0;
        std::vector<SceneObjectDescription> objects;
        std::vector<SceneFieldDescription> fields;
    };

    std::expected<SceneDescription, std::string> loadSceneFile(const std::filesystem::path&
        sceneFile);
}