#include "../DE_ImportersGeneral.hpp"
#include "glm_config.hpp"

#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/uri.hpp>
#include <fastgltf/glm_element_traits.hpp>  

#include <glm/gtc/matrix_transform.hpp>    
#include <glm/gtc/quaternion.hpp>          
#include <glm/gtc/type_ptr.hpp>            

#include <algorithm>
#include <array>
#include <cstddef>                           
#include <cstdint>
#include <cstring>                         
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <numeric>                          
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace de::mesh_baker::importers{

    namespace{
        constexpr std::string_view kAttrPosition = "POSITION";
        constexpr std::string_view kAttrNormal = "NORMAL";
        constexpr std::string_view kAttrTexCoord = "TEXCOORD_";
        constexpr std::string_view kAttrColor = "COLOR_0";

        struct PrimitiveStreams{
            uint32_t count = 0;
            std::vector<glm::vec3> positions;
            std::vector<glm::vec3> normals;
            std::vector<glm::vec2> uvs;
            std::vector<glm::vec4> colors;
            std::vector<uint32_t> indices;
        };

        template<typename T>
        std::vector<T> loadAttribute(const fastgltf::Asset& asset,
            const fastgltf::Primitive& prim,
            const std::string_view name){

            const auto it = prim.findAttribute(name);
            if(it == prim.attributes.end()){
                return {};
            }
            return fastgltf::iterateAccessor<T>(asset, asset.accessors[it->accessorIndex])
            |std::ranges::to<std::vector>();
        }

        std::expected<PrimitiveStreams, std::string> loadStreams(
            const fastgltf::Asset& asset, 
            const fastgltf::Primitive& prim,
            const std::string& meshName){
                

             auto diffuseUvSet = [&](const fastgltf::Primitive& prim) -> std::size_t{
                    if(!prim.materialIndex || *prim.materialIndex >= asset.materials.size()){
                        return 0;
                    }
                    const auto& m = asset.materials[*prim.materialIndex];
                    std::size_t set = 0;
                    if(m.specularGlossiness && m.specularGlossiness->diffuseTexture){
                        set = m.specularGlossiness->diffuseTexture->texCoordIndex;
                    }else if(m.pbrData.baseColorTexture){
                        set = m.pbrData.baseColorTexture->texCoordIndex;
                    }
                    return set;
                };

            PrimitiveStreams stream{};
            stream.positions = loadAttribute<glm::vec3>(asset, prim, kAttrPosition);
            if(stream.positions.empty()){
                return std::unexpected(std::format(
                    "primitive without POSITION in mesh: {0}", meshName)
                );
            }
                
            const std::string uvSetNum = std::string(kAttrTexCoord) 
                + std::to_string(diffuseUvSet(prim));
            stream.count = static_cast<uint32_t>(stream.positions.size());
            stream.normals = loadAttribute<glm::vec3>(asset, prim, kAttrNormal);
            stream.uvs =  loadAttribute<glm::vec2>(asset, prim, uvSetNum);
            stream.colors = loadAttribute<glm::vec4>(asset, prim, kAttrColor);

            auto checkCount = [&](const std::string_view name, const std::size_t actual) ->
            std::string{
                if(actual !=  0 && actual != stream.count){
                    return std::format("Mesh '{0}' : {1} count {2} != POSITION count {3}",
                        meshName, name, actual, stream.count);
                }
                return {};
            };

            for(const auto& [name, actual]:{
                std::pair{kAttrNormal, stream.normals.size()}
                ,std::pair{kAttrTexCoord, stream.uvs.size()}
                ,std::pair{kAttrColor, stream.colors.size()}    
            }){
                if(auto error = checkCount(name, actual); !error.empty()){
                    return std::unexpected(std::move(error));
                }
            }

            if(prim.indicesAccessor){
                stream.indices = fastgltf::iterateAccessor<uint32_t>(asset,
                    asset.accessors[*prim.indicesAccessor])
                    |std::ranges::to<std::vector>();
                if(stream.indices.empty() ||  stream.indices.size() % 3 != 0){
                    return std::unexpected(std::format(
                        "Mesh '{0}': index count {1} in not multiple of 3",
                        meshName, stream.indices.size())
                    );
                }
            }else{
                stream.indices.resize(stream.count);
                std::ranges::iota(stream.indices,0);
            }
            return stream;
        }

        std::vector<glm::vec3> computeSmoothNormals(
            const std::vector<glm::vec3>& positions, const std::vector<uint32_t>& indices){

            std::vector<glm::dvec3> sums(positions.size(), glm::dvec3{ 0.0 });

            for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
                const uint32_t a = indices[i + 0];
                const uint32_t b = indices[i + 1];
                const uint32_t c = indices[i + 2];
                if (a >= positions.size() || b >= positions.size() || c >= positions.size()) {
                    continue;   // bad index dont kill all loading
                }
                const glm::dvec3 n = glm::cross(
                    glm::dvec3(positions[b]) - glm::dvec3(positions[a]),
                    glm::dvec3(positions[c]) - glm::dvec3(positions[a]));
                
                sums[a] += n;
                sums[b] += n;
                sums[c] += n;
            }

            std::vector<glm::vec3> out(positions.size(), glm::vec3{ 0.f, 1.f, 0.f });
            for (std::size_t i = 0; i < sums.size(); ++i) {
                const double length = glm::length(sums[i]);
                if (length > 1e-12) {
                    out[i] = glm::vec3(sums[i] / length);
                }
            }
            return out;
        }

        glm::mat4 toLocalMatrix(const fastgltf::Node& node){
            if(const auto* trs = std::get_if<fastgltf::TRS>(&node.transform)){
                const glm::vec3 translation(trs->translation.x(), trs->translation.y(),
                    trs->translation.z());
                const glm::quat rotation(trs->rotation.w(), trs->rotation.x(),
                    trs->rotation.y(), trs->rotation.z());
                const glm::vec3 scale(trs->scale.x(), trs->scale.y(),
                    trs->scale.z());
                return glm::translate(glm::mat4{1.f}, translation)
                    * glm::mat4_cast(rotation)
                    * glm::scale(glm::mat4{1.f}, scale);
            }
            return glm::make_mat4(std::get<fastgltf::math::nmat4x4>(node.transform).data());  
        }
        
        std::span<const std::byte> bufferBytes(const fastgltf::Asset& asset, 
            std::size_t bufferIndex){
            
            if(bufferIndex >= asset.buffers.size()){
                return {};
            }
            const auto& data = asset.buffers[bufferIndex].data;
            if(const auto* array = std::get_if<fastgltf::sources::Array>(&data)){
                return {array->bytes.data(), array->bytes.size()};
            }
            if(const auto* view = std::get_if<fastgltf::sources::ByteView>(&data)){
                return view->bytes;
            }
            return {};
        }
        std::string_view imageExtension(fastgltf::MimeType mime, 
            std::span<const std::byte> bytes){
        
            switch(mime){
                case fastgltf::MimeType::PNG:  return ".png";
                case fastgltf::MimeType::JPEG: return ".jpg";
                case fastgltf::MimeType::WEBP: return ".webp";
                case fastgltf::MimeType::KTX2: return ".ktx2";
                case fastgltf::MimeType::DDS:  return ".dds";
                case fastgltf::MimeType::AVIF: return ".avif";
                default: break;
            }
            if (bytes.size() >= 8 && std::memcmp(bytes.data(), "\x89PNG\r\n\x1a\n", 8) == 0) return ".png";
            if (bytes.size() >= 2
                && std::to_integer<unsigned>(bytes[0]) == 0xFF
                && std::to_integer<unsigned>(bytes[1]) == 0xD8) return ".jpg";
            if (bytes.size() >= 4 && std::memcmp(bytes.data(), "RIFF", 4) == 0) return ".webp";
            if (bytes.size() >= 4 && std::memcmp(bytes.data(), "\xABKTX", 4) == 0) return ".ktx2";
            return ".bin";
        }
    
        std::expected<std::vector<std::string>, std::string> prepareImages(
            const fastgltf::Asset& asset, const std::filesystem::path& gltfPath){
        
           std::vector<std::string> result(asset.images.size());
           if(asset.images.empty()){
                return result;
           } 
           
           const std::filesystem::path textureDirName = gltfPath.stem().string() +"_textures";
           const std::filesystem::path textureDir = gltfPath.parent_path() / textureDirName;
           bool isTextureDirCreated = false;

           for(std::size_t i = 0; i < asset.images.size(); ++i){
                const auto& image = asset.images[i];

                std::string relativePath;
                std::span<const std::byte> embeddedBytes{};
                auto mime = fastgltf::MimeType::None;

                const bool ok = std::visit([&](const auto& source) -> bool{
                    using SourceType = std::decay_t<decltype(source)>;

                    if constexpr(std::is_same_v<SourceType, fastgltf::sources::URI>){
                        if(!source.uri->isLocalPath()){
                            return false;
                        }
                        relativePath = source.uri->fspath().generic_string();
                        return true;
                    }
                    else if constexpr(std::is_same_v<SourceType, fastgltf::sources::Array>){
                        embeddedBytes = {source.bytes.data(), source.bytes.size()};
                        mime = source.mimeType;
                        return true;
                    }
                    else if constexpr(std::is_same_v<SourceType, fastgltf::sources::BufferView>){
                        const auto& view = asset.bufferViews[source.bufferViewIndex];
                        const auto buffer = bufferBytes(asset, view.bufferIndex);
                        if(buffer.empty() || view.byteOffset + view.byteLength > buffer.size()){
                            return false;
                        }
                        embeddedBytes = buffer.subspan(view.byteOffset,view.byteLength);
                        mime = source.mimeType;
                        return true;
                    }
                    else{
                        return false;
                    }
                },image.data);

                if(!ok){
                    std::println("(gltf) image #{0} '{1}' : unsupported source, skipped", i, image.name);
                    continue;
                }
                if(embeddedBytes.empty()){
                    result[i] = std::move(relativePath);
                    continue;
                }
                const std::string fileName = std::format("img_{0}{1}", i, imageExtension(mime, embeddedBytes));
                const std::filesystem::path filePath = textureDir / fileName;
                
                std::error_code ec;
                const auto isExsist = std::filesystem::exists(filePath, ec);
                const auto exsistingSize = isExsist ? std::filesystem::file_size(filePath,ec) : 0u;

                if(!isExsist || ec || exsistingSize != embeddedBytes.size()){
                    if(!isTextureDirCreated){
                        std::filesystem::create_directories(textureDir, ec);
                        isTextureDirCreated = true;
                    }
                    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
                    if(!out){
                        return std::unexpected(std::format(
                            "cannot write texture '{0}'", filePath.string()));
                    }
                    out.write(reinterpret_cast<const char*>(embeddedBytes.data()),
                        static_cast<std::streamsize>(embeddedBytes.size()));
                    if(!out){
                        return std::unexpected(std::format(
                            "truncated write of texture '{0}'",filePath.string()));
                    }
                }
                result[i] = (textureDirName / fileName).generic_string();
           }
            return result;
        }

        std::vector<MaterialRecord> buildMaterials(const fastgltf::Asset& asset,
            const std::vector<std::string>& imagePaths){
            
            auto texturePath = [&](const std::optional<fastgltf::TextureInfo>& info)->
                std::string{
            
                if(!info || info->textureIndex >= asset.textures.size()){
                    return{};
                }
                const auto& texture = asset.textures[info->textureIndex];
                if(!texture.imageIndex || *texture.imageIndex >= imagePaths.size()){
                    return {};
                }
                return imagePaths[*texture.imageIndex];
            };

            std::vector<MaterialRecord> result;
            result.reserve(asset.materials.size());

            for(const auto& material : asset.materials){
                MaterialRecord record{};
                copyToFixed(record.name, material.name);

                if(material.specularGlossiness){
                    const auto& sg = *material.specularGlossiness;
                    record.diffuseColor  = { sg.diffuseFactor.x(), sg.diffuseFactor.y(),
                                            sg.diffuseFactor.z() };
                    record.dissolve      = sg.diffuseFactor.w();
                    record.specularColor = { sg.specularFactor.x(), sg.specularFactor.y(),
                                            sg.specularFactor.z() };
                    record.shininess     = sg.glossinessFactor * 512.f;   // Ns, как в .mtl-ветке
                    copyToFixed(record.diffuseTexturePath, texturePath(sg.diffuseTexture));
                }
                else{
                    const auto& pbr = material.pbrData;
                    record.diffuseColor = {pbr.baseColorFactor.x(),pbr.baseColorFactor.y(),
                        pbr.baseColorFactor.z()};
                    record.dissolve = pbr.baseColorFactor.w();
                    record.specularColor = {1.f, 1.f, 1.f};
                    record.shininess = std::clamp(1.f - pbr.roughnessFactor, 0.f, 1.f);
                    copyToFixed(record.diffuseTexturePath, texturePath(pbr.baseColorTexture));
                }
                if(material.normalTexture){
                    copyToFixed(record.normalTexturePath,
                        texturePath(static_cast<const fastgltf::TextureInfo&>
                            (*material.normalTexture))
                    );
                }
                result.push_back(std::move(record));
            }
            return result;
        }

    }

    std::expected<BakedMesh, std::string> bakeMeshFromGltf(const std::filesystem::path& path){
        auto fileData = fastgltf::GltfDataBuffer::FromPath(path);
        if(!fileData){
            return std::unexpected(std::format("{0}",fastgltf::getErrorMessage(fileData.error())));
        }

        fastgltf::Parser parser{ 
            fastgltf::Extensions::KHR_materials_pbrSpecularGlossiness
            |fastgltf::Extensions::KHR_materials_transmission};
        constexpr auto fGltfOptions = 
        fastgltf::Options::LoadExternalBuffers;

        auto load = parser.loadGltf(fileData.get(), path.parent_path(), fGltfOptions);
        if(!load){
            return std::unexpected(std::format("{0}",fastgltf::getErrorMessage(load.error())));
        }
        auto& asset = load.get();
        const auto mtlBaseDir = path.parent_path().string();

        for (const auto& mesh : asset.meshes) {
            for (const auto& prim : mesh.primitives) {
                if (prim.dracoCompression) {
                    return std::unexpected(std::format(
                        "mesh '{0}': KHR_draco_mesh_compression is not supported", mesh.name));
                }
            }
        }


        auto imagePaths = prepareImages(asset, path);
        if(!imagePaths){
            return std::unexpected(imagePaths.error());
        }
        auto materials = buildMaterials(asset, *imagePaths);

        MeshData geometry;
        std::unordered_map<VertexKey, uint32_t> uniqueVertices;
        std::map<int, std::vector<uint32_t>> indicesByMaterial;

        std::size_t visitedNodes = 0;
        std::size_t processedPrimitives = 0;
        std::size_t skippedPrimitives = 0;
        std::size_t generatedNormalPrimitives = 0;

        std::vector<std::size_t> roots;
        if(asset.defaultScene && *asset.defaultScene < asset.scenes.size()){
            roots = asset.scenes[*asset.defaultScene].nodeIndices;
        }
        else if(!asset.scenes.empty()){
            roots = asset.scenes.front().nodeIndices;
        }
        else{
            // just check by index, no other usage
            std::vector<bool> isChild(asset.nodes.size(), false);
            for(const auto& node : asset.nodes){
                for(const std::size_t child : node.children){
                    if(child < isChild.size()) {isChild[child] = true;}
                }
            }
            for(std::size_t i = 0; i < asset.nodes.size(); ++i){
                if(!isChild[i]){roots.push_back(i);}
            }
        }
        
        struct StackEntry{std::size_t nodeIndex; glm::mat4 parentMatrix;};
        std::vector<StackEntry> stack;
        stack.reserve(roots.size());
        for(const std::size_t root : roots){
            stack.push_back({root, glm::mat4{1.f}});
        }
        
        while(!stack.empty()){
            const auto entry = stack.back();
            stack.pop_back();

            if(entry.nodeIndex >= asset.nodes.size()){
                return std::unexpected((std::format("node index {0} out of range", entry.nodeIndex)));
            }
            
            const auto& node = asset.nodes[entry.nodeIndex];
            ++visitedNodes;

            const glm::mat4 world = entry.parentMatrix * toLocalMatrix(node);

            for(const std::size_t child : node.children){
                stack.push_back({child, world});
            }
            if(!node.meshIndex){
                continue;
            }

            const auto& mesh = asset.meshes[*node.meshIndex];

            const glm::mat3 normalMatrix = glm::transpose(glm::inverse(glm::mat3(world)));

            for(const auto& prim : mesh.primitives){
                if(prim.type != fastgltf::PrimitiveType::Triangles){
                    ++skippedPrimitives;
                    continue;
                }

                auto streams = loadStreams(asset, prim, mesh.name);
                if(!streams){
                    return std::unexpected(streams.error());
                }

                const int materialIndex = prim.materialIndex.has_value() 
                ? static_cast<int>(*prim.materialIndex)
                : -1;

                auto normals = streams->normals;
                if(normals.empty()){
                    normals = computeSmoothNormals(streams->positions, streams->indices);
                    ++generatedNormalPrimitives;
                }

                std::vector<uint32_t> cornerVertex(streams->count);
                for(uint32_t corner = 0; corner < streams->count; ++corner){
                    VertexKey key{};
                    key.position = glm::vec3(world * glm::vec4(streams->positions[corner], 1.f));
                    key.normal = glm::normalize(normalMatrix * normals[corner]);
                    key.uv = streams->uvs.empty() ? glm::vec2{0.f} : streams->uvs[corner];

                    auto [it, inserted] = uniqueVertices.try_emplace(
                        key, static_cast<uint32_t>(geometry.positions.size()));

                    if(inserted){
                        geometry.positions.push_back(key.position);
                        geometry.normals.push_back(key.normal);
                        geometry.colors.push_back(streams->colors.empty()
                            ? glm::vec3{ 1.f }
                            : glm::vec3(streams->colors[corner]));
                        geometry.UVs.push_back(key.uv);
                    }
                    cornerVertex[corner] = it->second;
                }

                auto& bucket = indicesByMaterial[materialIndex];
                bucket.reserve(bucket.size() + streams->indices.size());
                for(const uint32_t index : streams->indices){
                    if(index >= streams->count){
                        return std::unexpected(std::format(
                            "mesh '{0}': index {1} out of range (vertex count {2})",
                            mesh.name, index, streams->count));
                    }
                    bucket.push_back(cornerVertex[index]);
                }
                ++processedPrimitives;
            }
        }

        std::vector<int32_t> defaultMaterialIDs;
        for(auto& [materialID, bucket] : indicesByMaterial){
            if(bucket.empty()){
                continue;
            }
            MeshDesc desc{};
            desc.lodCount = 1;
            desc.indexOffset = static_cast<uint32_t>
                (geometry.indices.size());
            desc.vertexOffset = 0;
            desc.vertexCount = static_cast<uint32_t>
                (geometry.positions.size());
            desc.lodOffset[0] = 0;
            desc.lodOffset[1] = static_cast<uint32_t>(bucket.size());
            geometry.indices.insert(geometry.indices.end(), bucket.begin(), bucket.end());
            geometry.meshes.push_back(desc);
            defaultMaterialIDs.push_back(materialID);
        }
        recalculateBoundingBoxes(geometry);
        
        std::println("(gltf) {0}: nodes={1} primitives={2} skipped={3} generatedNormals={4}"
            "vertices={5} indices={6} materials={7} drawBatches={8}",
            path.filename().string(), visitedNodes, processedPrimitives, skippedPrimitives,
            generatedNormalPrimitives, geometry.positions.size(), geometry.indices.size(),
            materials.size(), geometry.meshes.size()
        );

        return BakedMesh{
            .geometry = std::move(geometry),
            .materials = std::move(materials),
            .defaultMaterialsIds = std::move(defaultMaterialIDs),
            .mtlBaseDir = mtlBaseDir
        };

    }
}