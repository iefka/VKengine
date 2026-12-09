#pragma once
#include"DE_MeshBaker.hpp"
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include"glm_config.hpp"
#include"Utility/DE_Utility.hpp"

namespace de::mesh_baker {
    struct VertexKey {
        glm::vec3 position{ 0.0f };
        glm::vec3 normal{ 0.0f };
        glm::vec2 uv{ 0.0f };
        bool operator==(const VertexKey&) const = default;
    };

    using BakeFn = std::expected<BakedMesh, std::string>(*)(const std::filesystem::path&);

    struct MeshImporter {
        std::string_view extension;
        BakeFn           bake;
        std::string_view name; 
    };

     inline void copyToFixed(std::array<char, 64>& dst, const std::string& src) {
        std::memset(dst.data(), 0, dst.size());
        std::memcpy(dst.data(), src.data(), std::min(src.size(), dst.size() - 1));
    }
    inline void copyToFixed(std::array<char, 128>& dst, const std::string& src) {
        std::memset(dst.data(), 0, dst.size());
        std::memcpy(dst.data(), src.data(), std::min(src.size(), dst.size() - 1));
    }

    namespace importers{
        std::expected<BakedMesh, std::string> bakeMeshFromObj (const std::filesystem::path&);
        std::expected<BakedMesh, std::string> bakeMeshFromGltf(const std::filesystem::path&);
        std::expected<BakedMesh, std::string> bakeMeshFromGlb (const std::filesystem::path&);
    }
}

namespace std {
    template<>
    struct hash<de::mesh_baker::VertexKey> {
        size_t operator()(const de::mesh_baker::VertexKey& k) const {
            size_t seed{};
            de::utl::hashCombine(seed, k.position, k.normal, k.uv);
            return seed;
        }
    };
}
