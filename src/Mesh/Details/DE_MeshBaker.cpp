

#include<fastgltf>

#include "DE_MeshBaker.hpp"
#include"DE_BinaryIO.hpp"
#include"Utility/DE_Utility.hpp"

#include<filesystem>
#include<unordered_map>
#include<map>
#include<fstream>
#include<cstring>
#include<optional>
#include<format>
#include<string_view>
#include<string>
#include<ranges>
#include<algorithm>
#include<cstddef>
#include<cstdint>
#include<expected>
#include<iostream>
#include<stdexcept>
#include<cmath>


namespace de {
    namespace{
        constexpr uint32_t kMatCacheMagic = 0x4154414Du;
        constexpr uint32_t kMatCacheVersion = 3;

        struct MaterialCacheHeader {
            uint32_t magic;
            uint32_t version;
        };

        struct MaterialCacheData {
            std::vector<MaterialRecord> materials;
            std::vector<int32_t> defaultMaterialIDs;
        };

        void copyToFixed(std::array<char, 64>& dst, const std::string& src) {
            std::memset(dst.data(), 0, dst.size());
            std::memcpy(dst.data(), src.data(), std::min(src.size(), dst.size() - 1));
        }
        void copyToFixed(std::array<char, 128>& dst, const std::string& src) {
            std::memset(dst.data(), 0, dst.size());
            std::memcpy(dst.data(), src.data(), std::min(src.size(), dst.size() - 1));
        }

        std::expected<MaterialCacheData, std::string> loadMaterialCache(const std::filesystem::path& path) {
            std::ifstream in(path, std::ios::binary);

            if (!in) {
                return std::unexpected("material cache not found" + path.string());
            }

            MaterialCacheHeader header{};
            in.read(reinterpret_cast<char*>(&header), sizeof(header));

            if (!in || header.magic != kMatCacheMagic) {
                return std::unexpected("bad material cache" + path.string());
            }
            if (header.version != kMatCacheVersion) {
                return std::unexpected("outdated material cache version" + path.string());
            }
            try {
                MaterialCacheData data;
                data.materials = io::readVector<MaterialRecord>(in);
                data.defaultMaterialIDs = io::readVector<int32_t>(in);
                return data;
            }
            catch (const std::runtime_error& error) {
                return std::unexpected(std::string("failed to write ") + error.what());
            }

        }

        std::expected<void, std::string> saveMaterialCache(const std::filesystem::path& path,
            const MaterialCacheData& data) {

            std::ofstream out(path, std::ios::binary);
            if (!out) {
                return std::unexpected("failed to open " + path.string() + "for writing");
            }

            const MaterialCacheHeader header{ kMatCacheMagic,kMatCacheVersion };
            out.write(reinterpret_cast<const char*>(&header), sizeof(header));
            io::writeVector(out, data.materials);
            io::writeVector(out, data.defaultMaterialIDs);

            if (!out) {
                return std::unexpected("failed to write" + path.string());
            }
            return{};
        }

        bool cacheIsFresh(
            const std::filesystem::path& objPath,
            const std::filesystem::path& matCachePath,
            const std::filesystem::path& meshCachePath) {

            std::error_code ec;

            if (!std::filesystem::exists(objPath)
                || !std::filesystem::exists(matCachePath)
                || !std::filesystem::exists(meshCachePath)) {
                return false;
            }
            const auto objTime = std::filesystem::last_write_time(objPath, ec);
            const auto matTime = std::filesystem::last_write_time(matCachePath, ec);
            const auto meshTime = std::filesystem::last_write_time(meshCachePath, ec);

            if (ec) {
                return false;
            }

            return
                matTime > objTime && meshTime > objTime;
        }

       

        std::expected<BakedMesh, std::string> bakeMeshFromGltf(const std::filesystem::path& objFilepath) {


        }
         std::expected<BakedMesh, std::string> bakeMeshFromGlb(const std::filesystem::path& objFilepath) {}
            
        using BakeFn = std::expected<BakedMesh, std::string>(*)(const std::filesystem::path&);

        struct MeshImporter{
            std::string_view extension;
            BakeFn bake;
            std::string_view nameTwo;
        };

        constexpr char* kExtentionObj = ".obj";
        constexpr char* kExtensionGltf = ".gltf";
        constexpr char* kExtensionGlb = ".glb";

        constexpr MeshImporter kSuportedImportFormats[]{
            {.extension = kExtentionObj, .bake = &bakeMeshFromObj, .nameTwo = "WawefrontObj"},
            {.extension = kExtensionGltf, .bake = &bakeMeshFromGltf, .nameTwo = "glTF 2.0"},
            {.extension = kExtensionGlb, .bake = &bakeMeshFromGlb, .nameTwo = "GLB"}
        };

        std::string lowercaseExtension(const std::filesystem::path& path){
            auto ext = path.extension().string();
            std::ranges::transform(ext, ext.begin, [](unsigned char c)){
                   return static_cast<char>(std::tolower(c); )
                }
            );
            return ext;
        }

        std::optional<MeshImporter> findImporter(const std::filesystem::path& path){
            const auto ext = lowercaseExtension(path);
            for(const auto& importer : kSuportedImportFormats){
                if(importer.extention == ext) {return importer;}
            }
            return std::nullopt;
        }

        std::sting materialBaseDir(const std::filesystem::path& path){
            
        }
}

    std::expected<BakedMesh, std::string> loadOrBakeMesh(const std::filesystem::path& filepath) {
        
        auto importer = findImporter(filepath);
        if(!importer){
            return std::unexpected(std::format("unsupported mesh format : \"{0}\", file: {1}",
                filepath.extension().string(), filepath.string()) )
        }

        const std::filesystem::path meshCachePath = filepath.string() + ".mesh";
        const std::filesystem::path matCachePath = filepath.string() + ".matCache";

        if (cacheIsFresh(filepath, matCachePath, meshCachePath)) {

            auto geometry = loadMeshData(meshCachePath);
            auto matCache = loadMaterialCache(matCachePath);

            if (geometry && matCache) {
                return BakedMesh{
                    .geometry = std::move(*geometry),
                    .materials = std::move(matCache->materials),
                    .defaultMaterialsIds = std::move(matCache->defaultMaterialIDs),
                    .mtlBaseDir = filepath.parent_path().string()
                };
            }
        }
        auto baked = bakeMeshFromObj(filepath);
        if (!baked) return baked;

        if (auto r = saveMeshData(meshCachePath, baked->geometry)) {}

        saveMaterialCache(matCachePath, MaterialCacheData{
                .materials = baked->materials,
                .defaultMaterialIDs = baked->defaultMaterialsIds
            });

        return baked;


    }
}