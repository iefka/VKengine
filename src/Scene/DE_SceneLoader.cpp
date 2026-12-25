#include"DE_SceneLoader.hpp"

#include"third_party/json.hpp"

#include<format>
#include<fstream>
#include<stdexcept>
#include<string_view>

namespace de{
    namespace{
        using json = nlohmann::json;

        //key konstants
        constexpr std::string_view kVersion        = "version";
        constexpr std::string_view kObjects        = "objects";
        constexpr std::string_view kInstanceFields = "instanceFields";

        constexpr std::string_view kName     = "name";
        constexpr std::string_view kMesh     = "mesh";
        constexpr std::string_view kEnabled  = "enabled";
        constexpr std::string_view kMaterial = "material";

        constexpr std::string_view kTransform   = "transform";
        constexpr std::string_view kTranslation = "translation";
        constexpr std::string_view kRotationDeg = "rotationDeg";
        constexpr std::string_view kScale       = "scale";

        constexpr std::string_view kCount      = "count";
        constexpr std::string_view kSeed       = "seed";
        constexpr std::string_view kBounds     = "bounds";
        constexpr std::string_view kScaleRange = "scaleRange";

        // avaliable field values
        constexpr std::string_view kMaterialAuto    = "auto";
        constexpr std::string_view kMaterialCompute = "compute";

       // other
        constexpr std::uint32_t kSupportedVersion = 1;
        constexpr std::uint32_t kDefaultSeed      = 1337;
        constexpr std::size_t   kVec2Components   = 2;
        constexpr std::size_t   kVec3Components   = 3;

        glm::vec3 readVec3(const json& node, std::string_view key, glm::vec3 fallback){
            if(!node.contains(key)) {return fallback;}
            const auto& value = node.at(key);
            if(value.is_number()){return glm::vec3(value.get<float>());}
            if(!value.is_array() || value.size() != kVec3Components){
                throw std::runtime_error(std::format("'{0}' must be a number or [x, y, z]",key));
            }
            return{value[0].get<float>(), value[1].get<float>(), value[2].get<float>()};
        }
        glm::vec2 readVec2(const json& node, std::string_view key, glm::vec2 fallback){
            if(!node.contains(key)) {return fallback;}
            const auto& value = node.at(key);
            if(value.is_number()){return glm::vec2(value.get<float>());}
            if(!value.is_array() || value.size() != kVec2Components){
                throw std::runtime_error(std::format("'{0}' must be a number or [x, y]",key));
            }
            return{value[0].get<float>(), value[1].get<float>()};
        }

        SceneTransformDescription readTransform(const json& node){
            SceneTransformDescription transform{};
            if(!node.contains(kTransform)){return transform;}
            const auto& src = node.at(kTransform);
            transform.translation = readVec3(src, kTranslation, glm::vec3{0.f});
            transform.rotationDeg = readVec3(src, kRotationDeg, glm::vec3{0.f});
            transform.scale       = readVec3(src, kScale, glm::vec3{1.f});
            return transform;
        }

        bool readHasComputeMaterial(const json& node){
            const std::string material = node.value(kMaterial, std::string{kMaterialAuto});
            if(material == kMaterialAuto){return false;}
            if(material == kMaterialCompute){return true;}
            throw std::runtime_error(std::format(
                "unknow material '{0}' (expected)\"{1}\" or \"{2}\") ",
                material, kMaterialAuto, kMaterialCompute
            ));
        }
    }

    std::expected<SceneDescription, std::string> loadSceneFile(const std::filesystem::path& sceneFile){

        std::ifstream in(sceneFile);
        if(!in){
            std::error_code ec;
            return std::unexpected(std::format("scene file not found '{0}' (cwd: '{1}')",
                sceneFile.string(), std::filesystem::current_path(ec).string()
            ));
        }
        try{
            json root;
            in >> root;
            if(!root.is_object()){return std::unexpected("scene: root must be an object");}

            SceneDescription scene{};
            scene.version = root.value(kVersion, 0u);
            if(scene.version != kSupportedVersion){
                return std::unexpected(std::format(
                    "scene: unsupported version {0} (expected{1})",
                    scene.version, kSupportedVersion 
                ));
            }
            if(!root.contains(kObjects)){
                return std::unexpected(std::format("scene: '{0}' array is requied",
                    kObjects
                ));
            }

            for(const auto& item : root.at(kObjects)){
                if(!item.value(kEnabled, true)){continue;}

                SceneObjectDescription desc{};
                desc.name               = item.at(kName).get<std::string>();
                desc.meshPath           = item.at(kMesh).get<std::string>();
                desc.transform          = readTransform(item);
                desc.hasComputeMaterial = readHasComputeMaterial(item);
                scene.objects.push_back(std::move(desc));
            }
            if(root.contains(kInstanceFields)){
             
                for(const auto& item : root.at(kInstanceFields)){
                    if(!item.value(kEnabled, true)){continue;}

                    SceneFieldDescription field{};
                    field.name               = item.at(kName).get<std::string>();
                    field.meshPath           = item.at(kMesh).get<std::string>();
                    field.hasComputeMaterial = readHasComputeMaterial(item);
                    field.count              = item.at(kCount).get<uint32_t>();
                    field.bounds             = readVec3(item, kBounds, glm::vec3{0.f});
                    field.scaleRange         = readVec2(item, kScaleRange, glm::vec2{0.f});
                    field.seed               = item.value(kSeed, kDefaultSeed);
                    field.hasComputeMaterial = readHasComputeMaterial(item);
                    scene.fields.push_back(std::move(field));
                }
            }
            return scene;
        }catch(const json::exception& error){
            return std::unexpected(std::format("scene '{}': {}",
                sceneFile.filename().string(), error.what()));
        }catch(const std::runtime_error& error){
            return std::unexpected(std::format("scene '{}': {}",
                sceneFile.filename().string(), error.what()));
        }
    }
}