#define TINYOBJLOADER_USE_MULTITHREADING
#define TINYOBJLOADER_USE_SIMD
#define TINYOBJLOADER_IMPLEMENTATION
#define TINYOBJLOADER_USE_EXTENSION
#include<tiny_obj_loader.h>

#include"../DE_ImportersGeneral.hpp"
#include<expected>
#include<filesystem>
#include<vector>
#include<algorithm>
#include<cmath>
#include<ranges>
#include<unordered_map>
#include<map>

#include<iostream>
#include"glm_config.hpp"

namespace de::mesh_baker::importers{

     struct GeneratedNormals {
        std::vector<glm::vec3> values;
        std::size_t generatedPositions = 0;
        std::size_t skippedDegenerateTriangles = 0;
    };

    // Compute area-weighted smooth normals keyed by OBJ position index, not
    // by the final deduplicated vertex. That shares normals across UV seams.
    std::expected<GeneratedNormals, std::string> generateSmoothNormals(
        const tinyobj::basic_attrib_t<>& attrib,
        const std::vector<tinyobj::basic_shape_t<>>& shapes) {

        if (attrib.vertices.size() % 3 != 0) {
            return std::unexpected("[normal-fallback] malformed position array");
        }

        const std::size_t positionCount = attrib.vertices.size() / 3;
        std::vector<glm::dvec3> sums(positionCount, glm::dvec3{ 0.0 });
        std::vector<std::uint8_t> referenced(positionCount, 0);
        std::size_t skippedDegenerate = 0;

        for (const auto& shape : shapes) {
            std::size_t faceOffset = 0;
            for (std::size_t face = 0; face < shape.mesh.num_face_vertices.size(); ++face) {
                const std::size_t faceVertexCount = shape.mesh.num_face_vertices[face];
                if (faceVertexCount != 3) {
                    return std::unexpected("[normal-fallback] expected triangulated faces: " + shape.name);
                }
                if (faceOffset > shape.mesh.indices.size() ||
                    faceVertexCount > shape.mesh.indices.size() - faceOffset) {
                    return std::unexpected("[normal-fallback] face indices out of range: " + shape.name);
                }

                std::size_t posIndices[3]{};
                glm::dvec3 p[3]{};
                for (std::size_t corner = 0; corner < 3; ++corner) {
                    const auto rawIndex = shape.mesh.indices[faceOffset + corner].vertex_index;
                    if (rawIndex < 0 || static_cast<std::size_t>(rawIndex) >= positionCount) {
                        return std::unexpected("[normal-fallback] invalid position index: " + shape.name);
                    }
                    const auto positionIndex = static_cast<std::size_t>(rawIndex);
                    posIndices[corner] = positionIndex;
                    referenced[positionIndex] = 1;
                    const auto base = positionIndex * 3;
                    p[corner] = glm::dvec3{
                        static_cast<double>(attrib.vertices[base]),
                        static_cast<double>(attrib.vertices[base + 1]),
                        static_cast<double>(attrib.vertices[base + 2])
                    };
                    if (!std::isfinite(p[corner].x) || !std::isfinite(p[corner].y) ||
                        !std::isfinite(p[corner].z)) {
                        return std::unexpected("[normal-fallback] non-finite position: " + shape.name);
                    }
                }

                // The unnormalized cross product contributes by triangle area.
                const glm::dvec3 faceNormal = glm::cross(p[1] - p[0], p[2] - p[0]);
                const double faceLen2 = glm::dot(faceNormal, faceNormal);
                if (!std::isfinite(faceLen2)) {
                    return std::unexpected("[normal-fallback] non-finite face normal: " + shape.name);
                }
                if (faceLen2 == 0.0) {
                    ++skippedDegenerate;
                }
                else {
                    for (const auto positionIndex : posIndices) {
                        sums[positionIndex] += faceNormal;
                    }
                }
                faceOffset += faceVertexCount;
            }
            if (faceOffset != shape.mesh.indices.size()) {
                return std::unexpected("[normal-fallback] face/index count mismatch: " + shape.name);
            }
        }

        GeneratedNormals result{};
        result.values.resize(positionCount, glm::vec3{ 0.0f });
        result.skippedDegenerateTriangles = skippedDegenerate;
        for (std::size_t i = 0; i < positionCount; ++i) {
            if (!referenced[i]) continue;
            const double len2 = glm::dot(sums[i], sums[i]);
            if (!(len2 > 0.0) || !std::isfinite(len2)) {
                return std::unexpected(
                    "[normal-fallback] cannot compute a smooth normal for OBJ position " +
                    std::to_string(i) + " (degenerate or cancelling adjacent faces)");
            }
            result.values[i] = glm::vec3(sums[i] / std::sqrt(len2));
            ++result.generatedPositions;
        }
        return result;
    }


     std::expected<BakedMesh, std::string> bakeMeshFromObj(const std::filesystem::path& objFilepath) {

            tinyobj::basic_attrib_t<> attrib;
            std::vector<tinyobj::basic_shape_t<>> shapes;
            std::vector<tinyobj::material_t> rawMaterials;
            std::string warn, error;

            const std::string mtlBaseDir = objFilepath.parent_path().string();

            tinyobj::OptLoadConfig optLoadCongig{};
            // -1 = hardware_concurrency
            optLoadCongig.num_threads = -1;
            optLoadCongig.triangulate = true;

            if (!tinyobj::LoadObjOpt(&attrib, &shapes, &rawMaterials, &warn, &error,
                objFilepath.string().c_str(), mtlBaseDir.c_str(), optLoadCongig)) {
                return std::unexpected(error);
            }

    

            bool hasReferencedNormals = false;
            bool hasMissingNormals = false;
            for (const auto& shape : shapes) {
                for (const auto& index : shape.mesh.indices) {
                    if (index.normal_index >= 0) hasReferencedNormals = true;
                    else hasMissingNormals = true;
                }
            }

            std::vector<glm::vec3> generatedNormals;
            bool useGeneratedNormals = false;
            if (hasMissingNormals && !hasReferencedNormals) {
                auto generated = generateSmoothNormals(attrib, shapes);
                if (!generated) return std::unexpected(generated.error());
                std::cout << "[normal-fallback] " << objFilepath.filename().string()
                    << " generatedPositions=" << generated->generatedPositions
                    << " skippedDegenerateTriangles=" << generated->skippedDegenerateTriangles
                    << '\n';
                generatedNormals = std::move(generated->values);
                useGeneratedNormals = true;
            }
            else if (hasMissingNormals && hasReferencedNormals) {
                std::cerr << "[normal-fallback] " << objFilepath.filename().string()
                    << ": mixed provided/missing normals; existing normals preserved, "
                    "missing corners are not generated in this version\n";
            }

            MeshData geometry;

            std::unordered_map<VertexKey, uint32_t> uniqueVertices;
            std::map<int, std::vector<uint32_t>> indicesByMaterial;

            // Temporary diagnostics: these count OBJ corners, not unique vertices.
            std::size_t checkedCorners = 0;
            std::size_t missingNormals = 0;
            std::size_t missingUVs = 0;


            for (const auto& shape : shapes) {
                if (!shape.mesh.material_ids.empty() &&
                    shape.mesh.material_ids.size() < shape.mesh.num_face_vertices.size()) {
                    throw std::runtime_error("[mesh-check] material_ids shorter than faces: " + shape.name);
                }
                size_t faceOffset = 0;

                for (size_t face = 0; face < shape.mesh.num_face_vertices.size(); ++face) {
                    const uint32_t faceVertexCount = shape.mesh.num_face_vertices[face];
                    const int materialID = shape.mesh.material_ids.empty() ? -1 :
                        shape.mesh.material_ids[face];

                    auto& bucket = indicesByMaterial[materialID];

                    for (uint32_t vertex = 0; vertex < faceVertexCount; ++vertex) {
                        if (faceOffset > shape.mesh.indices.size() ||
                            vertex >= shape.mesh.indices.size() - faceOffset) {
                            throw std::runtime_error("[mesh-check] face index out of range: " + shape.name);
                        }
                        const auto& idx = shape.mesh.indices[faceOffset + vertex];

                        if (idx.vertex_index < 0 ||
                            static_cast<std::size_t>(idx.vertex_index) >= attrib.vertices.size() / 3) {
                            throw std::runtime_error("[mesh-check] invalid position index: " + shape.name);
                        }
                        if (idx.normal_index >= 0 &&
                            static_cast<std::size_t>(idx.normal_index) >= attrib.normals.size() / 3) {
                            throw std::runtime_error("[mesh-check] normal index out of range: " + shape.name);
                        }
                        if (idx.texcoord_index >= 0 &&
                            static_cast<std::size_t>(idx.texcoord_index) >= attrib.texcoords.size() / 2) {
                            throw std::runtime_error("[mesh-check] UV index out of range: " + shape.name);
                        }
                        if (idx.normal_index < 0) ++missingNormals;
                        if (idx.texcoord_index < 0) ++missingUVs;

                        VertexKey key;
                        if (idx.vertex_index >= 0) {
                            key.position = {
                                attrib.vertices[3 * idx.vertex_index + 0],
                                attrib.vertices[3 * idx.vertex_index + 1],
                                attrib.vertices[3 * idx.vertex_index + 2]
                            };
                        }
                        if (idx.normal_index >= 0) {
                            key.normal = {
                                attrib.normals[3 * idx.normal_index + 0],
                                attrib.normals[3 * idx.normal_index + 1],
                                attrib.normals[3 * idx.normal_index + 2]
                            };
                        }
                        else if (useGeneratedNormals) {
                            key.normal = generatedNormals[static_cast<std::size_t>(idx.vertex_index)];
                        }
                        if (idx.texcoord_index >= 0) {
                            key.uv = {
                                attrib.texcoords[2 * idx.texcoord_index + 0],
                                1.f - attrib.texcoords[2 * idx.texcoord_index + 1]
                            };
                        }

                        auto [it, inserted] = uniqueVertices.try_emplace(key,
                            static_cast<uint32_t>(geometry.positions.size()));

                        if (inserted) {
                            geometry.positions.push_back(key.position);
                            geometry.normals.push_back(key.normal);
                            geometry.colors.push_back({ 1.f,1.f,1.f });
                            geometry.UVs.push_back(key.uv);
                        }

                        const auto outIndex = static_cast<std::size_t>(it->second);
                        if (outIndex >= geometry.positions.size() ||
                            outIndex >= geometry.normals.size() ||
                            outIndex >= geometry.UVs.size() ||
                            geometry.positions[outIndex] != key.position ||
                            geometry.normals[outIndex] != key.normal ||
                            geometry.UVs[outIndex] != key.uv) {
                            throw std::runtime_error(
                                "[mesh-check] dedup mismatch: shape=" + shape.name +
                                " face=" + std::to_string(face) +
                                " corner=" + std::to_string(vertex));
                        }
                        ++checkedCorners;
                        bucket.push_back(it->second);
                    } //vertices
                    faceOffset += faceVertexCount;
                }//faces
            }//shapes

            std::vector<int32_t> defaultMaterialIDs;

            for (const auto& [materialID, bucket] : indicesByMaterial) {
                MeshDesc desc{};
                desc.lodCount = 1;
                desc.indexOffset = static_cast<uint32_t>(geometry.indices.size());
                desc.vertexOffset = 0;
                desc.vertexCount = static_cast<uint32_t>(geometry.positions.size());
                desc.lodOffset[0] = 0;
                desc.lodOffset[1] = static_cast<uint32_t>(bucket.size());

                geometry.indices.insert(geometry.indices.end(), bucket.begin(), bucket.end());
                geometry.meshes.push_back(desc);
                defaultMaterialIDs.push_back(materialID);
            }

            std::cout << "[mesh-check] " << objFilepath.filename().string()
                << " corners=" << checkedCorners
                << " uniqueVertices=" << geometry.positions.size()
                << " missingNormals=" << missingNormals
                << " missingUVs=" << missingUVs
                << " dedupMismatches=0" << '\n';

            recalculateBoundingBoxes(geometry);

            auto materials = rawMaterials
                | std::views::transform([](const auto& raw) {
                MaterialRecord rec{};
                copyToFixed(rec.name, raw.name);
                copyToFixed(rec.diffuseTexturePath, raw.diffuse_texname);
                rec.diffuseColor = { raw.diffuse[0],raw.diffuse[1],raw.diffuse[2] };
                rec.dissolve = raw.dissolve;
                rec.specularColor = { raw.specular[0],raw.specular[1],raw.specular[2] };
                rec.shininess = raw.shininess;
                return rec;
                    }) | std::ranges::to<std::vector>();

            return BakedMesh{
                .geometry = std::move(geometry),
                .materials = std::move(materials),
                .defaultMaterialsIds = std::move(defaultMaterialIDs),
                .mtlBaseDir = mtlBaseDir
            };
        }
}