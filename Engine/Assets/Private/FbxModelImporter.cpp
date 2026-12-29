#include "ModelFileStamp.hpp"
#include <LuxEngine/Assets/ModelAsset.hpp>
#include <ufbx.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <variant>

namespace LuxEngine {
namespace {

constexpr size_t MaxFileBytes = 64 * 1024 * 1024;
constexpr size_t MaxParserBytes = 128 * 1024 * 1024;
constexpr size_t MaxVertices = 1'000'000;
constexpr size_t MaxIndices = 3'000'000;
constexpr size_t MaxWeights = 8'000'000;
constexpr size_t MaxFaceVertices = 1024;
constexpr size_t MaxNodes = 100'000;
constexpr size_t MaxMaterials = 8192;
constexpr size_t MaxTextures = 8192;
constexpr size_t MaxAnimations = 4096;
constexpr double DegreesToRadians = 0.017453292519943295;

using ScenePtr = std::shared_ptr<ufbx_scene>;

std::string String(ufbx_string value) {
    return value.length ? std::string(value.data, value.length) : std::string{};
}

void Require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

bool ValidPath(const std::string& value) {
    if (value.empty() || value.size() > 4096 || value.find('\0') != std::string::npos)
        return false;
    for (size_t index = 0; index < value.size();) {
        const auto first = static_cast<unsigned char>(value[index++]);
        if (first < 0x80)
            continue;
        uint32 codepoint;
        size_t remaining;
        uint32 minimum;
        if (first >= 0xc2 && first <= 0xdf) {
            codepoint = first & 0x1f;
            remaining = 1;
            minimum = 0x80;
        } else if (first >= 0xe0 && first <= 0xef) {
            codepoint = first & 0x0f;
            remaining = 2;
            minimum = 0x800;
        } else if (first >= 0xf0 && first <= 0xf4) {
            codepoint = first & 0x07;
            remaining = 3;
            minimum = 0x10000;
        } else {
            return false;
        }
        if (remaining > value.size() - index)
            return false;
        while (remaining--) {
            const auto next = static_cast<unsigned char>(value[index++]);
            if ((next & 0xc0) != 0x80)
                return false;
            codepoint = (codepoint << 6) | (next & 0x3f);
        }
        if (codepoint < minimum || codepoint > 0x10ffff ||
            (codepoint >= 0xd800 && codepoint <= 0xdfff))
            return false;
    }
    return true;
}

double Scalar(double value) {
    Require(std::isfinite(value) && std::abs(value) <= std::numeric_limits<float>::max(),
            "FBX 값이 유효한 실수 범위를 벗어났습니다.");
    return static_cast<double>(value);
}

Vec3 Vector(ufbx_vec3 value) {
    return {Scalar(value.x), Scalar(value.y), Scalar(value.z)};
}

Mat4 Matrix(const ufbx_matrix& value) {
    Mat4 result;
    for (size_t column = 0; column < 4; ++column)
        for (size_t row = 0; row < 3; ++row)
            result.elements[column * 4 + row] = Scalar(value.cols[column].v[row]);
    return result;
}

ModelTransform Transform(const ufbx_node& node) {
    ModelTransform result;
    result.position = Vector(node.local_transform.translation);
    const auto rotation =
        ufbx_quat_to_euler(node.local_transform.rotation, UFBX_ROTATION_ORDER_XYZ);
    result.rotation = Vector({rotation.x * DegreesToRadians, rotation.y * DegreesToRadians,
                              rotation.z * DegreesToRadians});
    result.scale = Vector(node.local_transform.scale);
    result.matrix = Matrix(node.node_to_parent);
    return result;
}

Vec3 Normal(const ufbx_matrix& matrix, ufbx_vec3 normal) {
    normal = ufbx_transform_direction(&matrix, normal);
    const double length = std::hypot(normal.x, normal.y, normal.z);
    Require(std::isfinite(length) && length > 1e-30, "FBX 법선을 정규화할 수 없습니다.");
    return Vector({normal.x / length, normal.y / length, normal.z / length});
}

void Invertible(const ufbx_matrix& matrix) {
    Matrix(matrix);
    const auto determinant = ufbx_matrix_determinant(&matrix);
    Require(std::isfinite(determinant) && std::abs(determinant) > 1e-30,
            "FBX 메시 변환의 역행렬을 계산할 수 없습니다.");
}

template <typename Attribute> auto AttributeValue(const Attribute& attribute, uint32 corner) {
    Require(attribute.exists && corner < attribute.indices.count,
            "FBX 정점 속성 인덱스가 올바르지 않습니다.");
    const auto index = attribute.indices.data[corner];
    Require(index < attribute.values.count, "FBX 정점 속성 데이터가 올바르지 않습니다.");
    return attribute.values.data[index];
}

std::vector<uint8> ReadSnapshot(const ModelFiles::FileStamp& stamp) {
    const auto size = stamp.size;
    Require(size > 0 && size <= MaxFileBytes,
            "FBX 파일은 비어 있지 않아야 하며 64 MiB 이하여야 합니다.");
    std::ifstream input(stamp.resolved, std::ios::binary);
    Require(static_cast<bool>(input), "FBX 파일을 열 수 없습니다.");
    std::vector<uint8> bytes(static_cast<size_t>(size));
    input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
    Require(static_cast<bool>(input) && input.peek() == std::char_traits<char>::eof(),
            "FBX 파일을 읽지 못했습니다.");
    Require(ModelFiles::Current(stamp), "읽는 동안 FBX 파일이 변경되었습니다.");
    return bytes;
}

struct SubmeshSource {
    uint32 node;
    std::vector<uint32> corners;
};

struct CachedModel {
    std::weak_ptr<ModelAsset> model;
    ModelFiles::FileStamp stamp;
};

std::mutex cacheMutex;
std::unordered_map<std::string, CachedModel> modelCache;
std::unordered_map<std::string, std::weak_ptr<std::mutex>> fileLoadLocks;

std::shared_ptr<std::mutex> FileLoadLock(const std::string& key) {
    const std::lock_guard lock(cacheMutex);
    if (const auto found = fileLoadLocks.find(key); found != fileLoadLocks.end())
        if (auto active = found->second.lock())
            return active;
    if (fileLoadLocks.size() >= 128)
        std::erase_if(fileLoadLocks, [](const auto& entry) { return entry.second.expired(); });
    auto active = std::make_shared<std::mutex>();
    fileLoadLocks.insert_or_assign(key, active);
    return active;
}

struct Corner {
    uint32 position;
    uint32 normal;
    uint32 uv;
    bool operator==(const Corner&) const = default;
};

struct CornerHash {
    size_t operator()(const Corner& corner) const {
        size_t hash = corner.position;
        hash ^= size_t(corner.normal) + size_t{0x9e3779b9} + (hash << 6) + (hash >> 2);
        hash ^= size_t(corner.uv) + size_t{0x9e3779b9} + (hash << 6) + (hash >> 2);
        return hash;
    }
};

void SetBounds(ModelSubmesh& mesh) {
    if (mesh.vertices.empty())
        return;
    mesh.boundsMin = mesh.boundsMax = mesh.vertices.front().position;
    for (const auto& vertex : mesh.vertices) {
        mesh.boundsMin.x = std::min(mesh.boundsMin.x, vertex.position.x);
        mesh.boundsMin.y = std::min(mesh.boundsMin.y, vertex.position.y);
        mesh.boundsMin.z = std::min(mesh.boundsMin.z, vertex.position.z);
        mesh.boundsMax.x = std::max(mesh.boundsMax.x, vertex.position.x);
        mesh.boundsMax.y = std::max(mesh.boundsMax.y, vertex.position.y);
        mesh.boundsMax.z = std::max(mesh.boundsMax.z, vertex.position.z);
    }
}

int32 TextureIndex(const ufbx_material_map& map,
                   const std::unordered_map<uint32, int32>& textureIndices) {
    if (!map.texture || !map.texture_enabled || map.feature_disabled)
        return -1;
    const auto* texture = map.texture;
    if (texture->type != UFBX_TEXTURE_FILE) {
        if (texture->file_textures.count != 1)
            return -1;
        texture = texture->file_textures.data[0];
    }
    const auto found = textureIndices.find(texture->typed_id);
    return found != textureIndices.end() ? found->second : -1;
}

void ReadMaterials(const ufbx_scene& scene, ModelAsset& model) {
    Require(scene.materials.count <= MaxMaterials && scene.textures.count <= MaxTextures,
            "FBX 재질·텍스처 수가 가져오기 한도를 초과했습니다.");
    std::unordered_map<uint32, int32> textureIndices;
    size_t embeddedBytes = 0;
    for (const auto* source : scene.textures) {
        if (source->type != UFBX_TEXTURE_FILE) {
            model.warnings.emplace_back("레이어·절차적 텍스처는 원본 파일 참조만 가져옵니다.");
            continue;
        }
        ModelTexture texture;
        texture.name = String(source->name);
        texture.path = String(source->filename);
        texture.relativePath = String(source->relative_filename);
        Require((texture.path.empty() || ValidPath(texture.path)) &&
                    (texture.relativePath.empty() || ValidPath(texture.relativePath)),
                "FBX 텍스처 경로가 유효한 UTF-8 경로가 아닙니다.");
        const auto content = source->content;
        Require(content.size <= MaxFileBytes - embeddedBytes,
                "FBX 내장 텍스처의 총 크기가 64 MiB를 초과했습니다.");
        embeddedBytes += content.size;
        if (content.size) {
            const auto* bytes = static_cast<const uint8*>(content.data);
            texture.embedded.assign(bytes, bytes + content.size);
        }
        textureIndices.emplace(source->typed_id, static_cast<int32>(model.textures.size()));
        model.textures.push_back(std::move(texture));
        if (source->has_uv_transform ||
            (source->uv_set.length && String(source->uv_set) != "UVMap"))
            model.warnings.emplace_back(
                "사용자 정의 텍스처 UV 변환·추가 UV 채널은 렌더러에서 지원하지 않습니다.");
    }
    for (const auto* source : scene.materials) {
        ModelMaterial material;
        material.name = String(source->name);
        const auto& pbr = source->pbr;
        const auto& color = pbr.base_color.has_value ? pbr.base_color : source->fbx.diffuse_color;
        if (color.has_value) {
            material.baseColor = {static_cast<float>(Scalar(color.value_vec3.x)),
                                  static_cast<float>(Scalar(color.value_vec3.y)),
                                  static_cast<float>(Scalar(color.value_vec3.z)), 1.0f};
        }
        const double factor = pbr.base_factor.has_value ? pbr.base_factor.value_real : 1.0;
        material.baseColor.x = Scalar(material.baseColor.x * factor);
        material.baseColor.y = Scalar(material.baseColor.y * factor);
        material.baseColor.z = Scalar(material.baseColor.z * factor);
        material.baseColor.w = pbr.opacity.has_value ? Scalar(pbr.opacity.value_real) : 1.0f;
        material.metallic = pbr.metalness.has_value ? Scalar(pbr.metalness.value_real) : 0.0f;
        material.roughness = pbr.roughness.has_value ? Scalar(pbr.roughness.value_real) : 1.0f;
        material.baseColorTexture = TextureIndex(pbr.base_color, textureIndices);
        if (material.baseColorTexture < 0)
            material.baseColorTexture = TextureIndex(source->fbx.diffuse_color, textureIndices);
        material.normalTexture = TextureIndex(pbr.normal_map, textureIndices);
        material.metallicTexture = TextureIndex(pbr.metalness, textureIndices);
        material.roughnessTexture = TextureIndex(pbr.roughness, textureIndices);
        material.emissiveTexture = TextureIndex(pbr.emission_color, textureIndices);
        if (material.emissiveTexture < 0)
            material.emissiveTexture = TextureIndex(source->fbx.emission_color, textureIndices);
        const auto& emission =
            pbr.emission_color.has_value ? pbr.emission_color : source->fbx.emission_color;
        const auto& emissionFactor =
            pbr.emission_factor.has_value ? pbr.emission_factor : source->fbx.emission_factor;
        if (emission.has_value)
            material.emissive = Vector(emission.value_vec3);
        else if (material.emissiveTexture >= 0)
            material.emissive = {1, 1, 1};
        const double strength =
            emissionFactor.has_value ? std::max(0.0, Scalar(emissionFactor.value_real)) : 1.0;
        for (auto* channel : {&material.emissive.x, &material.emissive.y, &material.emissive.z})
            *channel = std::clamp(*channel * strength, 0.0, MaxEmissiveRadiance);
        material.occlusionTexture = TextureIndex(pbr.ambient_occlusion, textureIndices);
        material.doubleSided = source->features.double_sided.enabled;
        model.materials.push_back(std::move(material));
    }
    std::sort(model.warnings.begin(), model.warnings.end());
    model.warnings.erase(std::unique(model.warnings.begin(), model.warnings.end()),
                         model.warnings.end());
}

void ReadBones(const ufbx_mesh& mesh, const ufbx_node& node, ModelSubmesh& result) {
    const auto nodeToGeometry = ufbx_matrix_invert(&node.geometry_to_node);
    for (const auto* skin : mesh.skin_deformers) {
        Require(result.bones.size() + skin->clusters.count <= 4096,
                "FBX 메시의 본 수가 가져오기 한도를 초과했습니다.");
        for (const auto* cluster : skin->clusters) {
            Require(cluster->bone_node != nullptr, "FBX 스킨에 연결되지 않은 본이 있습니다.");
            ModelBone bone;
            bone.name = String(cluster->bone_node->name);
            bone.node = cluster->bone_node->typed_id;
            bone.inverseBind = Matrix(ufbx_matrix_mul(&cluster->geometry_to_bone, &nodeToGeometry));
            result.bones.push_back(std::move(bone));
        }
    }
}

void ReadWeights(const ufbx_mesh& mesh, uint32 vertex, ModelVertex& result, size_t& totalWeights) {
    uint32 offset = 0;
    for (const auto* skin : mesh.skin_deformers) {
        if (vertex < skin->vertices.count) {
            const auto info = skin->vertices.data[vertex];
            Require(info.weight_begin <= skin->weights.count &&
                        info.num_weights <= skin->weights.count - info.weight_begin,
                    "FBX 스킨 가중치 범위가 올바르지 않습니다.");
            Require(info.num_weights <= MaxWeights - totalWeights,
                    "FBX 스킨 가중치 수가 가져오기 한도를 초과했습니다.");
            totalWeights += info.num_weights;
            for (uint32 index = 0; index < info.num_weights; ++index) {
                const auto weight = skin->weights.data[info.weight_begin + index];
                Require(weight.cluster_index < skin->clusters.count && weight.weight >= 0,
                        "FBX 스킨 가중치가 올바르지 않습니다.");
                result.weights.push_back(
                    {offset + weight.cluster_index, static_cast<float>(Scalar(weight.weight))});
            }
        }
        offset += static_cast<uint32>(skin->clusters.count);
    }
}

void ReadNodeMesh(const ufbx_node& node, ModelAsset& model, std::vector<SubmeshSource>& sources,
                  size_t& totalVertices, size_t& totalIndices, size_t& totalWeights) {
    const auto& mesh = *node.mesh;
    Require(mesh.num_vertices <= MaxVertices && mesh.num_indices <= MaxIndices &&
                mesh.num_triangles <= MaxIndices / 3,
            "FBX 메시의 크기가 가져오기 한도를 초과했습니다.");
    if (!mesh.num_triangles)
        return;
    Invertible(node.geometry_to_node);
    const auto normalMatrix = ufbx_matrix_for_normals(&node.geometry_to_node);
    const bool mirrored = ufbx_matrix_determinant(&node.geometry_to_node) < 0;
    std::unordered_map<int32, size_t> materialMeshes;
    std::vector<std::unordered_map<Corner, uint32, CornerHash>> corners;
    std::array<uint32, (MaxFaceVertices - 2) * 3> triangles;
    for (size_t faceIndex = 0; faceIndex < mesh.faces.count; ++faceIndex) {
        const auto face = mesh.faces.data[faceIndex];
        Require(face.num_indices <= MaxFaceVertices && face.index_begin <= mesh.num_indices &&
                    face.num_indices <= mesh.num_indices - face.index_begin,
                "FBX 다각형 크기·인덱스가 올바르지 않습니다.");
        if (face.num_indices < 3)
            continue;
        int32 material = -1;
        if (faceIndex < mesh.face_material.count) {
            const auto slot = mesh.face_material.data[faceIndex];
            if (slot < node.materials.count)
                material = static_cast<int32>(node.materials.data[slot]->typed_id);
        }
        auto found = materialMeshes.find(material);
        if (found == materialMeshes.end()) {
            Require(model.submeshes.size() < MaxNodes,
                    "FBX 서브메시 수가 가져오기 한도를 초과했습니다.");
            const auto index = model.submeshes.size();
            ModelSubmesh submesh;
            submesh.name = String(node.name);
            submesh.node = node.typed_id;
            submesh.material = material;
            submesh.hasTexCoords = mesh.vertex_uv.exists;
            submesh.skinned = mesh.skin_deformers.count != 0;
            submesh.morphTargets = mesh.blend_deformers.count != 0;
            ReadBones(mesh, node, submesh);
            model.nodes.at(node.typed_id).submeshes.push_back(static_cast<uint32>(index));
            model.submeshes.push_back(std::move(submesh));
            sources.push_back({node.typed_id, {}});
            corners.emplace_back();
            found = materialMeshes.emplace(material, corners.size() - 1).first;
        }
        const auto localIndex = found->second;
        const auto index = model.nodes.at(node.typed_id).submeshes.at(localIndex);
        auto& target = model.submeshes.at(index);
        auto& source = sources.at(index);
        auto& unique = corners.at(localIndex);
        const size_t triangleCount =
            ufbx_triangulate_face(triangles.data(), triangles.size(), &mesh, face);
        Require(triangleCount > 0 && triangleCount <= MaxIndices / 3 &&
                    triangleCount * 3 <= MaxIndices - totalIndices,
                "FBX 삼각형 수가 가져오기 한도를 초과했습니다.");
        totalIndices += triangleCount * 3;
        for (size_t triangle = 0; triangle < triangleCount; ++triangle) {
            for (size_t cornerIndex = 0; cornerIndex < 3; ++cornerIndex) {
                const auto corner =
                    triangles[triangle * 3 + (mirrored ? 2 - cornerIndex : cornerIndex)];
                Require(corner < mesh.vertex_indices.count &&
                            corner < mesh.vertex_position.indices.count &&
                            corner < mesh.vertex_normal.indices.count &&
                            (!mesh.vertex_uv.exists || corner < mesh.vertex_uv.indices.count),
                        "FBX 다각형의 정점 인덱스가 올바르지 않습니다.");
                const Corner key{mesh.vertex_indices.data[corner],
                                 mesh.vertex_normal.indices.data[corner],
                                 mesh.vertex_uv.exists ? mesh.vertex_uv.indices.data[corner] : 0};
                auto vertex = unique.find(key);
                if (vertex == unique.end()) {
                    Require(totalVertices++ < MaxVertices,
                            "FBX 정점 수가 1,000,000개를 초과했습니다.");
                    ModelVertex value;
                    value.position = Vector(ufbx_transform_position(
                        &node.geometry_to_node, AttributeValue(mesh.vertex_position, corner)));
                    value.normal = Normal(normalMatrix, AttributeValue(mesh.vertex_normal, corner));
                    if (mesh.vertex_uv.exists) {
                        const auto uv = AttributeValue(mesh.vertex_uv, corner);
                        value.texCoords = {Scalar(uv.x), Scalar(1.0 - uv.y)};
                    }
                    ReadWeights(mesh, key.position, value, totalWeights);
                    const auto vertexIndex = static_cast<uint32>(target.vertices.size());
                    target.vertices.push_back(std::move(value));
                    source.corners.push_back(corner);
                    vertex = unique.emplace(key, vertexIndex).first;
                }
                target.indices.push_back(vertex->second);
            }
        }
    }
    if (mesh.cache_deformers.count)
        model.warnings.emplace_back(
            "외부 정점 캐시의 자동 로딩은 지원하지 않습니다. 스킨·모프 애니메이션을 사용하십시오.");
}

bool CanReuseNormalMapping(const ufbx_scene& scene) {
    bool hasSkin = false;
    for (const auto* mesh : scene.meshes) {
        if (mesh->blend_deformers.count || mesh->cache_deformers.count ||
            mesh->skin_deformers.count > 1)
            return false;
        if (!mesh->skin_deformers.count)
            continue;
        if (!mesh->instances.count || !mesh->num_vertices || !mesh->num_indices ||
            !mesh->generated_normals || mesh->skinned_is_local ||
            mesh->vertices.count != mesh->num_vertices ||
            mesh->skinned_position.values.count != mesh->num_vertices ||
            mesh->skinned_position.indices.count != mesh->num_indices ||
            mesh->skinned_normal.indices.count != mesh->num_indices ||
            !mesh->skinned_normal.values.count)
            return false;
        hasSkin = true;
    }
    return hasSkin;
}

std::vector<uint32> SkinRunEnds(const ufbx_mesh& mesh) {
    if (!mesh.skin_deformers.count || mesh.num_vertices > MaxVertices)
        return {};
    const auto& skin = *mesh.skin_deformers.data[0];
    if (skin.vertices.count < mesh.num_vertices)
        return {};
    const auto same = [&](const ufbx_skin_vertex& a, const ufbx_skin_vertex& b) {
        if (a.num_weights != b.num_weights || a.dq_weight != b.dq_weight ||
            size_t(a.weight_begin) + a.num_weights > skin.weights.count ||
            size_t(b.weight_begin) + b.num_weights > skin.weights.count)
            return false;
        for (size_t w = 0; w < a.num_weights; ++w) {
            const auto& x = skin.weights.data[a.weight_begin + w];
            const auto& y = skin.weights.data[b.weight_begin + w];
            if (x.cluster_index != y.cluster_index || x.weight != y.weight)
                return false;
        }
        return true;
    };
    std::vector<uint32> ends;
    for (uint32 i = 1; i < mesh.num_vertices; ++i) {
        if (!same(skin.vertices.data[i - 1], skin.vertices.data[i])) {
            ends.push_back(i);
            if (ends.size() >= mesh.num_vertices / 2)
                return {};
        }
    }
    ends.push_back(static_cast<uint32>(mesh.num_vertices));
    return ends;
}

ufbx_vec3 SkinPosition(const ufbx_matrix& m, const ufbx_vec3& v) {
    return {m.m00 * v.x + m.m01 * v.y + m.m02 * v.z + m.m03,
            m.m10 * v.x + m.m11 * v.y + m.m12 * v.z + m.m13,
            m.m20 * v.x + m.m21 * v.y + m.m22 * v.z + m.m23};
}

ufbx_matrix SkinMatrix(const ufbx_skin_deformer& skin, size_t index, const ufbx_matrix& fallback) {
    const auto& vertex = skin.vertices.data[index];
    if (vertex.dq_weight != 0)
        return ufbx_get_skin_vertex_matrix(&skin, index, &fallback);
    if (!vertex.num_weights)
        return fallback;
    Require(size_t(vertex.weight_begin) + vertex.num_weights <= skin.weights.count,
            "FBX 스킨 가중치 범위가 올바르지 않습니다.");
    ufbx_matrix matrix{};
    ufbx_real total = 0;
    for (size_t i = 0; i < vertex.num_weights; ++i) {
        const auto& influence = skin.weights.data[vertex.weight_begin + i];
        Require(influence.cluster_index < skin.clusters.count,
                "FBX 스킨 가중치가 올바르지 않습니다.");
        const auto* cluster = skin.clusters.data[influence.cluster_index];
        if (!cluster->bone_node)
            continue;
        total += influence.weight;
        for (size_t c = 0; c < 12; ++c)
            matrix.v[c] += cluster->geometry_to_world.v[c] * influence.weight;
    }
    if (total == 1)
        return matrix;
    if (!(total > std::numeric_limits<ufbx_real>::epsilon() && std::isfinite(total)))
        return ufbx_get_skin_vertex_matrix(&skin, index, &fallback);
    const ufbx_real scale = 1 / total;
    for (auto& coefficient : matrix.v)
        coefficient *= scale;
    return matrix;
}

ufbx_vec3 SkinPoint(const ufbx_skin_deformer& skin, size_t index, const ufbx_matrix& fallback,
                    const ufbx_vec3& position) {
    const auto& vertex = skin.vertices.data[index];
    if (vertex.dq_weight == 0 && vertex.num_weights == 2 &&
        size_t(vertex.weight_begin) + 2 <= skin.weights.count) {
        const auto* weights = skin.weights.data + vertex.weight_begin;
        const auto& a = weights[0];
        const auto& b = weights[1];
        if (a.cluster_index < skin.clusters.count && b.cluster_index < skin.clusters.count) {
            const auto* first = skin.clusters.data[a.cluster_index];
            const auto* second = skin.clusters.data[b.cluster_index];
            const ufbx_real sum = a.weight + b.weight;
            if (first->bone_node && second->bone_node &&
                sum > std::numeric_limits<ufbx_real>::epsilon() && std::isfinite(sum)) {
                const auto scale = 1 / sum;
                ufbx_matrix matrix;
                for (size_t c = 0; c < 12; ++c)
                    matrix.v[c] = (first->geometry_to_world.v[c] * a.weight +
                                   second->geometry_to_world.v[c] * b.weight) *
                                  scale;
                return SkinPosition(matrix, position);
            }
        }
    }
    return SkinPosition(SkinMatrix(skin, index, fallback), position);
}

struct SkinSample {
    const ufbx_mesh* source = nullptr;
    std::vector<ufbx_vec3> positions, normals;

    void Evaluate(const ufbx_mesh& mesh, ufbx_vertex_vec3& position, ufbx_vertex_vec3* normal,
                  const std::vector<uint32>& runEnds) {
        const bool changed = source != &mesh;
        if (changed) {
            source = &mesh;
            positions.clear();
            positions.reserve(mesh.num_vertices);
            const auto* skin = mesh.skin_deformers.data[0];
            const auto* fallback = &mesh.instances.data[0]->geometry_to_world;
            Require(skin->vertices.count >= mesh.num_vertices,
                    "FBX 스킨과 원본 메시의 정점 수가 일치하지 않습니다.");
            if (runEnds.empty()) {
                for (size_t i = 0; i < mesh.num_vertices; ++i)
                    positions.push_back(SkinPoint(*skin, i, *fallback, mesh.vertices.data[i]));
            } else {
                size_t i = 0;
                for (const auto end : runEnds) {
                    const auto matrix = SkinMatrix(*skin, i, *fallback);
                    for (; i < end; ++i)
                        positions.push_back(SkinPosition(matrix, mesh.vertices.data[i]));
                }
            }
        }
        position.values.data = positions.data();
        if (!normal)
            return;
        if (changed) {
            normals.resize(normal->values.count);
            ufbx_compute_normals(&mesh, &position, normal->indices.data, normal->indices.count,
                                 normals.data(), normals.size());
        }
        normal->values.data = normals.data();
    }
};

constexpr size_t MaxPoseHistoryBytes = 128ull << 20;
std::atomic<size_t> poseHistoryBytes{0};

class PoseHistory {
    struct Sample {
        int32 clip;
        double time;
        std::variant<std::weak_ptr<const ModelPose>, std::weak_ptr<const ModelSkinningPose>>
            observed;
        Ref<const void> retained;
        size_t bytes = 0;
        bool includeNormals = false;
    };

    static constexpr size_t MaxSamples = 64;
    static constexpr size_t ModelBudget = 32ull << 20;
    std::vector<Sample> samples_;

    struct FrameSkin {
        int32 clip;
        double time;
        std::weak_ptr<const ModelSkinningPose> pose;
        bool includeNormals;
    };

    std::vector<FrameSkin> frameSkins_;
    size_t nextFrameSkin_ = 0;
    size_t next_ = 0;
    size_t reserved_ = 0;

public:
    PoseHistory() = default;
    PoseHistory(const PoseHistory&) = delete;
    PoseHistory& operator=(const PoseHistory&) = delete;

    ~PoseHistory() {
        poseHistoryBytes.fetch_sub(reserved_, std::memory_order_relaxed);
    }

    Ref<const ModelSkinningPose> FindFrameSkin(int32 clip, double time, bool normals) const {
        for (const auto& skin : frameSkins_)
            if (skin.clip == clip && skin.time == time && (!normals || skin.includeNormals))
                if (auto pose = skin.pose.lock())
                    return pose;
        return {};
    }

    template <class T>
    Ref<const T> Find(int32 clip, double time, bool includeNormals = false) const {
        for (const auto& sample : samples_) {
            if (sample.clip == clip && sample.time == time &&
                sample.includeNormals == includeNormals) {
                if (const auto* observed = std::get_if<std::weak_ptr<const T>>(&sample.observed))
                    return observed->lock();
            }
        }
        return {};
    }

    template <class T>
    void Record(int32 clip, double time, const Ref<T>& pose, size_t bytes,
                bool includeNormals = false) {
        using Weak = std::weak_ptr<const T>;
        // Hold a strong reference only after an exact phase recurs.
        for (auto& sample : samples_) {
            if (sample.clip != clip || sample.time != time ||
                sample.includeNormals != includeNormals ||
                !std::holds_alternative<Weak>(sample.observed))
                continue;
            sample.observed = Weak{pose};
            if (sample.retained || bytes > ModelBudget / 2 || reserved_ + bytes > ModelBudget)
                return;
            auto used = poseHistoryBytes.load(std::memory_order_relaxed);
            while (used + bytes <= MaxPoseHistoryBytes) {
                if (poseHistoryBytes.compare_exchange_weak(used, used + bytes,
                                                           std::memory_order_relaxed)) {
                    reserved_ += bytes;
                    sample.retained = pose;
                    sample.bytes = bytes;
                    return;
                }
            }
            return;
        }
        if (samples_.size() < MaxSamples) {
            samples_.push_back({clip, time, Weak{pose}, {}, 0, includeNormals});
            return;
        }
        auto& oldest = samples_[next_];
        // A scene can still own this frame's poses after the 64-entry history wraps.
        if (const auto* skin =
                std::get_if<std::weak_ptr<const ModelSkinningPose>>(&oldest.observed);
            skin && skin->use_count() > (oldest.retained ? 1 : 0)) {
            const FrameSkin entry{oldest.clip, oldest.time, *skin, oldest.includeNormals};
            if (frameSkins_.size() < ModelSkinningPose::MaxFrameSamples)
                frameSkins_.push_back(entry);
            else {
                frameSkins_[nextFrameSkin_] = entry;
                nextFrameSkin_ = (nextFrameSkin_ + 1) % frameSkins_.size();
            }
        }
        if (oldest.retained) {
            reserved_ -= oldest.bytes;
            poseHistoryBytes.fetch_sub(oldest.bytes, std::memory_order_relaxed);
        }
        oldest = {clip, time, Weak{pose}, {}, 0, includeNormals};
        next_ = (next_ + 1) % MaxSamples;
    }
};

} // namespace

struct ModelAsset::Impl {
    ScenePtr scene;
    bool reuseNormalMapping = false;
    std::vector<std::vector<uint32>> skinRuns;
    std::vector<SubmeshSource> sources;
    ModelPose ReadPose(const ModelAsset& model, const ufbx_scene& scene, bool evaluated) const;
    mutable std::mutex poseMutex;

    struct PoseEntry {
        int32 clip = -2;
        double time = 0;
        Ref<const ModelPose> pose;
        Ref<const ModelSkinningPose> skinning;
    };

    PoseEntry latest, previous;
    PoseHistory history;
    size_t poseBytes = 0;
    size_t skinJobBytes = 0;
    size_t skinVertices = 0;

    void Remember(PoseEntry entry) {
        const size_t bytes = latest.skinning ? latest.skinning->bytes : poseBytes;
        previous = bytes <= 4 * 1024 * 1024 ? std::move(latest) : PoseEntry{};
        latest = std::move(entry);
    }

    Ref<const ModelPose> FindPose(int32 clip, double time) const {
        for (const auto* entry : {&latest, &previous})
            if (entry->clip == clip && entry->time == time && entry->pose)
                return entry->pose;
        return history.Find<ModelPose>(clip, time);
    }

    Ref<const ModelSkinningPose> FindSkinning(int32 clip, double time, bool normals) const {
        for (const auto* entry : {&latest, &previous})
            if (entry->clip == clip && entry->time == time && entry->skinning &&
                (!normals || !entry->skinning->normals.empty()))
                return entry->skinning;
        if (auto pose = history.Find<ModelSkinningPose>(clip, time, normals))
            return pose;
        return history.FindFrameSkin(clip, time, normals);
    }
};

size_t ModelAsset::FbxPoseBytes() const noexcept {
    return impl_ ? impl_->poseBytes : 0;
}

size_t ModelAsset::SkinJobBytes() const noexcept {
    return impl_ ? impl_->skinJobBytes : 0;
}

Ref<ModelAsset> ModelAsset::LoadFbx(const std::string& filepath, std::string& error) {
    return ReadFbx(filepath, error, false, -1, false);
}

Ref<ModelAsset> ModelAsset::LoadFbxAnimation(const std::string& filepath, std::string& error) {
    auto model = ReadFbx(filepath, error, false, -1, false, true);
    if (model && model->animations.empty()) {
        error = "FBX 파일에 애니메이션 클립이 없습니다.";
        return nullptr;
    }
    return model;
}

Ref<ModelAsset> ModelAsset::ReloadFbx(const std::string& filepath, std::string& error,
                                      int32 requiredSubmesh, bool requireUv) {
    return ReadFbx(filepath, error, true, requiredSubmesh, requireUv);
}

Ref<ModelAsset> ModelAsset::ReadFbx(const std::string& filepath, std::string& error, bool reload,
                                    int32 requiredSubmesh, bool requireUv,
                                    bool allowAnimationOnly) {
    error.clear();
    try {
        Require(ValidPath(filepath), "FBX 파일 경로가 비어 있거나 유효한 UTF-8 경로가 아닙니다.");
        const auto requested = std::filesystem::absolute(
            std::filesystem::path(std::u8string(filepath.begin(), filepath.end())));
        auto stamp = ModelFiles::ProbeFile(requested);
        Require(stamp.has_value(), "FBX 원본 경로를 확인할 수 없습니다.");
        const auto key = stamp->resolved.generic_u8string();
        const std::string cacheKey(key.begin(), key.end());
        const auto loadLock = FileLoadLock(cacheKey);
        std::unique_lock lockFile(*loadLock, std::try_to_lock);
        if (!lockFile.owns_lock()) {
            lockFile.lock();
            auto current = ModelFiles::ProbeFile(requested);
            Require(current && current->resolved == stamp->resolved,
                    "대기 중 FBX 원본 경로가 변경되었습니다.");
            stamp = std::move(current);
        }
        {
            const std::lock_guard lock(cacheMutex);
            const auto found = modelCache.find(cacheKey);
            if (!reload && found != modelCache.end() &&
                ModelFiles::SameFileStamp(found->second.stamp, *stamp))
                if (auto cached = found->second.model.lock();
                    cached && (allowAnimationOnly || !cached->submeshes.empty()))
                    return cached;
        }
        const auto bytes = ReadSnapshot(*stamp);
        ufbx_load_opts options{};
        options.temp_allocator.memory_limit = MaxParserBytes;
        options.result_allocator.memory_limit = MaxParserBytes;
        options.temp_allocator.allocation_limit = 1'000'000;
        options.result_allocator.allocation_limit = 1'000'000;
        options.node_depth_limit = 256;
        options.file_format = UFBX_FILE_FORMAT_FBX;
        options.index_error_handling = UFBX_INDEX_ERROR_HANDLING_ABORT_LOADING;
        options.generate_missing_normals = true;
        options.evaluate_skinning = true;
        options.normalize_normals = true;
        options.target_axes = ufbx_axes_right_handed_y_up;
        options.target_unit_meters = 1.0;
        options.space_conversion = UFBX_SPACE_CONVERSION_ADJUST_TRANSFORMS;
        options.inherit_mode_handling = UFBX_INHERIT_MODE_HANDLING_HELPER_NODES;
        options.load_external_files = false;
        options.filename = {cacheKey.data(), cacheKey.size()};
        ufbx_error parserError{};
        ScenePtr scene(ufbx_load_memory(bytes.data(), bytes.size(), &options, &parserError),
                       ufbx_free_scene);
        if (!scene) {
            std::array<char, 2048> detail{};
            ufbx_format_error(detail.data(), detail.size(), &parserError);
            throw std::runtime_error(std::string("FBX 파일을 해석할 수 없습니다: ") +
                                     detail.data());
        }
        Require(scene->nodes.count <= MaxNodes && scene->anim_stacks.count <= MaxAnimations,
                "FBX 노드·애니메이션 수가 가져오기 한도를 초과했습니다.");
        Ref<ModelAsset> model(new ModelAsset);
        model->sourcePath = cacheKey;
        model->sourceUnitMeters = scene->settings.unit_meters;
        model->framesPerSecond = scene->settings.frames_per_second;
        model->impl_ = std::make_shared<Impl>();
        model->impl_->scene = scene;
        model->impl_->reuseNormalMapping = CanReuseNormalMapping(*scene);
        if (model->impl_->reuseNormalMapping) {
            model->impl_->skinRuns.resize(scene->meshes.count);
            for (const auto* mesh : scene->meshes)
                model->impl_->skinRuns.at(mesh->typed_id) = SkinRunEnds(*mesh);
        }
        model->nodes.resize(scene->nodes.count);
        for (const auto* node : scene->nodes) {
            auto& target = model->nodes.at(node->typed_id);
            target.name = String(node->name);
            target.parent = node->parent ? static_cast<int32>(node->parent->typed_id) : -1;
            target.localTransform = Transform(*node);
            target.worldTransform = Matrix(node->node_to_world);
            target.bone = node->bone != nullptr;
        }
        ReadMaterials(*scene, *model);
        size_t totalVertices = 0, totalIndices = 0, totalWeights = 0;
        for (const auto* node : scene->nodes)
            if (node->mesh)
                ReadNodeMesh(*node, *model, model->impl_->sources, totalVertices, totalIndices,
                             totalWeights);
        model->impl_->poseBytes =
            sizeof(ModelPose) + model->nodes.size() * (sizeof(Mat4) + sizeof(ModelTransform)) +
            model->submeshes.size() *
                (sizeof(std::vector<ModelVertex>) + sizeof(std::vector<Vec3>)) +
            totalVertices * (sizeof(ModelVertex) + sizeof(Vec3)) +
            totalWeights * sizeof(ModelWeight);
        model->impl_->skinJobBytes =
            sizeof(ModelSkinningPose) +
            model->nodes.size() * (sizeof(Mat4) + sizeof(ModelTransform)) +
            model->submeshes.size() * (2 * sizeof(std::vector<Vec3>) + sizeof(ModelSkinPalette));
        size_t maxPositions = 0, maxNormals = 0;
        for (const auto* mesh : scene->meshes) {
            if (!mesh->skin_deformers.count)
                continue;
            maxPositions = std::max(maxPositions, mesh->num_vertices);
            maxNormals = std::max(maxNormals, mesh->skinned_normal.values.count);
        }
        model->impl_->skinJobBytes += (maxPositions + maxNormals) * sizeof(ufbx_vec3);
        for (auto& submesh : model->submeshes) {
            SetBounds(submesh);
            if (submesh.skinned) {
                model->impl_->skinVertices += submesh.vertices.size();
                model->impl_->skinJobBytes += submesh.bones.size() * sizeof(Mat4) +
                                              submesh.vertices.size() * 2 * sizeof(Vec3);
            }
            for (const auto& bone : submesh.bones)
                model->nodes.at(bone.node).bone = true;
        }
        for (const auto* stack : scene->anim_stacks) {
            Require(std::isfinite(stack->time_begin) && std::isfinite(stack->time_end) &&
                        stack->time_end >= stack->time_begin,
                    "FBX 애니메이션 시간 범위가 올바르지 않습니다.");
            model->animations.push_back(
                {String(stack->name), stack->time_begin, stack->time_end - stack->time_begin});
            Require(std::isfinite(model->animations.back().duration),
                    "FBX 애니메이션 길이가 유효한 실수 범위를 벗어났습니다.");
        }
        std::sort(model->warnings.begin(), model->warnings.end());
        model->warnings.erase(std::unique(model->warnings.begin(), model->warnings.end()),
                              model->warnings.end());
        Require(!model->submeshes.empty() || (allowAnimationOnly && !model->animations.empty()),
                "FBX 파일에 렌더링할 다각형 메시지가 없습니다.");
        if (requiredSubmesh >= 0) {
            const auto index = static_cast<size_t>(requiredSubmesh);
            Require(index < model->submeshes.size(),
                    "갱신한 FBX에서 선택한 하위 메시를 찾을 수 없습니다.");
            Require(!requireUv || model->submeshes[index].hasTexCoords,
                    "갱신한 FBX 하위 메시에는 텍스처 UV가 없습니다.");
        }
        Require(ModelFiles::Current(*stamp), "FBX를 처리하는 동안 파일이 변경되었습니다.");
        {
            const std::lock_guard lock(cacheMutex);
            if (modelCache.size() >= 128)
                std::erase_if(modelCache,
                              [](const auto& item) { return item.second.model.expired(); });
            if (modelCache.size() >= 128)
                modelCache.erase(modelCache.begin());
            modelCache[cacheKey] = {model, std::move(*stamp)};
        }
        return model;
    } catch (const std::exception& exception) {
        error = exception.what();
        return nullptr;
    }
}

namespace {
template <class Pose>
void ReadPoseNodes(const ModelAsset& model, const ufbx_scene& sampled, Pose& result) {
    Require(sampled.nodes.count == model.nodes.size(),
            "FBX 노드 메타데이터와 원본 계층이 일치하지 않습니다.");
    result.nodeLocalTransforms.reserve(model.nodes.size());
    result.nodeWorldTransforms.reserve(model.nodes.size());
    for (const auto* node : sampled.nodes) {
        result.nodeLocalTransforms.push_back(Transform(*node));
        result.nodeWorldTransforms.push_back(Matrix(node->node_to_world));
    }
}

ufbx_matrix SkinToNode(const ufbx_node& node) {
    if (node.mesh->skinned_is_local)
        return node.geometry_to_node;
    Invertible(node.node_to_world);
    return ufbx_matrix_invert(&node.node_to_world);
}

Vec3 SkinNormal(const ufbx_matrix& matrix, ufbx_vec3 normal, const Vec3& bindNormal) {
    const auto transformed = ufbx_transform_direction(&matrix, normal);
    const double length = std::hypot(transformed.x, transformed.y, transformed.z);
    Require(std::isfinite(length), "FBX 스킨 법선이 유효하지 않습니다.");
    if (length <= 1e-30)
        return bindNormal;
    return Vector({transformed.x / length, transformed.y / length, transformed.z / length});
}
} // namespace

ModelPose ModelAsset::Impl::ReadPose(const ModelAsset& model, const ufbx_scene& sampled,
                                     bool evaluated) const {
    ModelPose result;
    ReadPoseNodes(model, sampled, result);
    SkinSample sample;
    result.submeshes.reserve(model.submeshes.size());
    for (size_t index = 0; index < model.submeshes.size(); ++index) {
        const auto& mapping = sources.at(index);
        Require(mapping.node < sampled.nodes.count,
                "FBX 서브메시의 노드 인덱스가 올바르지 않습니다.");
        const auto* node = sampled.nodes.data[mapping.node];
        const auto& mesh = *node->mesh;
        auto vertices = model.submeshes[index].vertices;
        if (evaluated || model.submeshes[index].skinned || model.submeshes[index].morphTargets) {
            auto position = mesh.skinned_position;
            auto normal = mesh.skinned_normal;
            if (evaluated && reuseNormalMapping && mesh.skin_deformers.count)
                sample.Evaluate(mesh, position, &normal, skinRuns.at(mesh.typed_id));
            const auto transform = SkinToNode(*node);
            const auto normalMatrix = ufbx_matrix_for_normals(&transform);
            for (size_t vertex = 0; vertex < vertices.size(); ++vertex) {
                const auto corner = mapping.corners.at(vertex);
                vertices[vertex].position =
                    Vector(ufbx_transform_position(&transform, AttributeValue(position, corner)));
                vertices[vertex].normal = SkinNormal(normalMatrix, AttributeValue(normal, corner),
                                                     vertices[vertex].normal);
            }
        }
        std::vector<Vec3> inputs;
        inputs.reserve(vertices.size());
        for (size_t vertex = 0; vertex < vertices.size(); ++vertex) {
            const auto corner = mapping.corners.at(vertex);
            const auto control = mesh.vertex_indices.data[corner];
            ufbx_vec3 offset{};
            for (const auto* blend : mesh.blend_deformers) {
                const auto value = ufbx_get_blend_vertex_offset(blend, control);
                offset.x += value.x;
                offset.y += value.y;
                offset.z += value.z;
            }
            const auto deformed = ufbx_transform_direction(&node->geometry_to_node, offset);
            inputs.push_back(model.submeshes[index].vertices[vertex].position + Vector(deformed));
        }
        result.deformationPositions.push_back(std::move(inputs));
        result.submeshes.push_back(std::move(vertices));
    }
    return result;
}

namespace {
ScenePtr EvaluateScene(const ufbx_scene& source, const ufbx_anim* animation, double time,
                       bool reuseNormalMapping) {
    ufbx_evaluate_opts options{};
    options.temp_allocator.memory_limit = MaxParserBytes;
    options.result_allocator.memory_limit = MaxParserBytes;
    options.temp_allocator.allocation_limit = 1'000'000;
    options.result_allocator.allocation_limit = 1'000'000;
    options.evaluate_skinning = !reuseNormalMapping;
    ufbx_error parserError{};
    ScenePtr result(ufbx_evaluate_scene(&source, animation, time, &options, &parserError),
                    ufbx_free_scene);
    if (!result) {
        std::array<char, 2048> detail{};
        ufbx_format_error(detail.data(), detail.size(), &parserError);
        throw std::runtime_error(std::string("FBX 애니메이션을 평가할 수 없습니다: ") +
                                 detail.data());
    }
    return result;
}

std::string_view NodeName(const ufbx_node& node) {
    if (node.name.length == 0)
        return {};
    return {node.name.data, node.name.length};
}

ModelPose StaticGltfPose(const ModelAsset& model, double seconds, int32 clip) {
    Require(std::isfinite(seconds) && clip == -1, "정적 glTF 모델은 기본 자세만 지원합니다.");
    ModelPose pose;
    pose.nodeLocalTransforms.reserve(model.nodes.size());
    pose.nodeWorldTransforms.reserve(model.nodes.size());
    pose.submeshes.reserve(model.submeshes.size());
    pose.deformationPositions.resize(model.submeshes.size());
    for (const auto& node : model.nodes) {
        pose.nodeLocalTransforms.push_back(node.localTransform);
        pose.nodeWorldTransforms.push_back(node.worldTransform);
    }
    for (size_t index = 0; index < model.submeshes.size(); ++index) {
        const auto& mesh = model.submeshes[index];
        pose.submeshes.push_back(mesh.vertices);
        auto& positions = pose.deformationPositions[index];
        positions.reserve(mesh.vertices.size());
        for (const auto& vertex : mesh.vertices)
            positions.push_back(vertex.position);
    }
    return pose;
}
} // namespace

bool ModelAsset::Evaluate(double seconds, int32 clip, ModelPose& output, std::string& error) const {
    error.clear();
    try {
        if (staticGltf_) {
            output = StaticGltfPose(*this, seconds, clip);
            return true;
        }
        const auto pose = EvaluateShared(seconds, clip, error);
        if (!pose)
            return false;
        output = ModelPose(*pose);
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}

size_t ModelAsset::PendingSkinVertices(double time, int32 clip, bool includeNormals) const {
    if (!impl_ || !impl_->reuseNormalMapping || !ufbx_is_thread_safe() || !std::isfinite(time) ||
        clip < 0 || static_cast<size_t>(clip) >= animations.size() ||
        static_cast<size_t>(clip) >= impl_->scene->anim_stacks.count || time < 0 ||
        time > animations[clip].duration)
        return 0;
    const std::lock_guard lock(impl_->poseMutex);
    if (impl_->FindSkinning(clip, time, includeNormals) || impl_->FindPose(clip, time))
        return 0;
    return impl_->skinVertices;
}

Ref<ModelSkinningPose> ModelAsset::ComputeSkinningPose(double time, int32 clip,
                                                       bool includeNormals) const {
    const auto& source = *impl_->scene;
    const auto scene = EvaluateScene(source, source.anim_stacks.data[clip]->anim,
                                     animations[clip].start + time, true);
    auto result = CreateRef<ModelSkinningPose>();
    ReadPoseNodes(*this, *scene, *result);
    if (includeNormals) {
        result->positions.resize(submeshes.size());
        result->normals.resize(submeshes.size());
    } else {
        result->palettes.resize(submeshes.size());
    }
    result->bytes = sizeof(ModelSkinningPose) + result->palettes.size() * sizeof(ModelSkinPalette) +
                    nodes.size() * (sizeof(Mat4) + sizeof(ModelTransform)) +
                    (result->positions.size() + result->normals.size()) * sizeof(std::vector<Vec3>);
    SkinSample sample;
    std::vector<Vec3> validationPositions;
    for (size_t i = 0; i < submeshes.size(); ++i) {
        if (!submeshes[i].skinned)
            continue;
        const auto& mapping = impl_->sources.at(i);
        Require(mapping.node < scene->nodes.count &&
                    mapping.corners.size() == submeshes[i].vertices.size(),
                "FBX 스킨과 원본 메시의 정점 매핑이 일치하지 않습니다.");
        const auto& node = *scene->nodes.data[mapping.node];
        Require(node.mesh && node.mesh->skin_deformers.count == 1 && node.mesh->instances.count,
                "FBX 스킨 연결이 유효하지 않습니다.");
        const auto& mesh = *node.mesh;
        auto position = mesh.skinned_position;
        auto normal = mesh.skinned_normal;
        sample.Evaluate(mesh, position, includeNormals ? &normal : nullptr,
                        impl_->skinRuns.at(mesh.typed_id));
        const auto transform = SkinToNode(node);
        auto& positions = includeNormals ? result->positions[i] : validationPositions;
        positions.clear();
        positions.reserve(mapping.corners.size());
        for (const auto corner : mapping.corners)
            positions.push_back(Vector(SkinPosition(transform, AttributeValue(position, corner))));
        if (includeNormals) {
            result->bytes += positions.capacity() * sizeof(Vec3);
            const auto normalMatrix = ufbx_matrix_for_normals(&transform);
            auto& normals = result->normals[i];
            normals.reserve(mapping.corners.size());
            for (const auto corner : mapping.corners)
                normals.push_back(SkinNormal(normalMatrix, AttributeValue(normal, corner),
                                             submeshes[i].vertices[normals.size()].normal));
            result->bytes += normals.capacity() * sizeof(Vec3);
        } else {
            auto& palette = result->palettes[i];
            palette = ValidateSkin(submeshes[i], result->nodeWorldTransforms, submeshes[i].vertices,
                                   &positions);
            palette.vertexCount = positions.size();
            result->bytes += palette.matrices.capacity() * sizeof(Mat4);
        }
    }
    return result;
}

Ref<const ModelSkinningPose>
ModelAsset::EvaluateSkinningPose(double seconds, int32 clip, bool includeNormals,
                                 std::string& error, Ref<ModelSkinningPose> prepared) const {
    error.clear();
    if (!impl_ || !impl_->reuseNormalMapping || clip < 0)
        return {};
    try {
        const auto& source = *impl_->scene;
        Require(std::isfinite(seconds) && static_cast<size_t>(clip) < animations.size() &&
                    static_cast<size_t>(clip) < source.anim_stacks.count,
                "FBX 애니메이션 시간·클립 인덱스가 올바르지 않습니다.");
        const double time = std::clamp(seconds, 0., animations[clip].duration);
        const std::lock_guard lock(impl_->poseMutex);
        if (auto cached = impl_->FindSkinning(clip, time, includeNormals))
            return cached;
        if (impl_->FindPose(clip, time))
            return {};
        auto result =
            prepared ? std::move(prepared) : ComputeSkinningPose(time, clip, includeNormals);
        impl_->history.Record(clip, time, result, result->bytes, includeNormals);
        impl_->Remember({clip, time, {}, result});
        return result;
    } catch (const std::exception& exception) {
        error = exception.what();
        return {};
    }
}

Ref<const ModelPose> ModelAsset::EvaluateShared(double seconds, int32 clip,
                                                std::string& error) const {
    error.clear();
    try {
        if (staticGltf_)
            return CreateRef<ModelPose>(StaticGltfPose(*this, seconds, clip));
        Require(impl_ && impl_->scene, "FBX 모델이 로딩되지 않았습니다.");
        Require(std::isfinite(seconds) && clip >= -1 &&
                    (clip == -1 || static_cast<size_t>(clip) < animations.size()),
                "FBX 애니메이션 시간·클립 인덱스가 올바르지 않습니다.");
        const std::lock_guard poseLock(impl_->poseMutex);
        const double clipTime =
            clip >= 0 ? std::clamp(seconds, 0.0, animations[clip].duration) : 0.0;
        if (auto cached = impl_->FindPose(clip, clipTime))
            return cached;
        const auto& sourceScene = *impl_->scene;
        Require(clip == -1 || static_cast<size_t>(clip) < sourceScene.anim_stacks.count,
                "FBX 애니메이션 메타데이터와 원본 클립이 일치하지 않습니다.");
        ScenePtr evaluated;
        const ufbx_scene* scene = &sourceScene;
        if (clip >= 0) {
            const auto* animation = sourceScene.anim_stacks.data[clip]->anim;
            evaluated = EvaluateScene(sourceScene, animation, animations[clip].start + clipTime,
                                      impl_->reuseNormalMapping);
            scene = evaluated.get();
        }
        auto result = impl_->ReadPose(*this, *scene, bool(evaluated));
        auto snapshot = CreateRef<ModelPose>(std::move(result));
        impl_->history.Record(clip, clipTime, snapshot, impl_->poseBytes);
        impl_->Remember({clip, clipTime, snapshot, {}});
        return snapshot;
    } catch (const std::exception& exception) {
        error = exception.what();
        return nullptr;
    }
}

bool ModelAsset::EvaluateAnimation(const ModelAsset& source, double seconds, int32 clip,
                                   ModelPose& output, std::string& error) const {
    if (&source == this)
        return Evaluate(seconds, clip, output, error);
    error.clear();
    try {
        Require(impl_ && impl_->scene && source.impl_ && source.impl_->scene,
                "FBX 모델 또는 애니메이션이 로딩되지 않았습니다.");
        const auto& target = *impl_->scene;
        const auto& animation = *source.impl_->scene;
        Require(std::isfinite(seconds) && clip >= 0 &&
                    static_cast<size_t>(clip) < animation.anim_stacks.count,
                "외부 FBX 애니메이션 시간·클립 인덱스가 올바르지 않습니다.");
        Require(!submeshes.empty(), "외부 FBX 애니메이션을 적용할 메시가 없습니다.");
        const auto& stack = *animation.anim_stacks.data[clip];
        const double time =
            std::clamp(seconds, 0., stack.time_end - stack.time_begin) + stack.time_begin;

        std::vector<bool> required(target.nodes.count, false);
        bool skinned = false;
        for (const auto& part : submeshes) {
            for (const auto& bone : part.bones) {
                Require(bone.node < target.nodes.count, "FBX 본 인덱스가 올바르지 않습니다.");
                skinned = true;
                for (const auto* node = target.nodes.data[bone.node];
                     node && !required[node->typed_id]; node = node->parent)
                    required[node->typed_id] = true;
            }
        }
        Require(skinned, "외부 FBX 애니메이션을 적용할 스킨 본이 없습니다.");

        using Match = std::pair<const ufbx_node*, const ufbx_node*>;
        std::vector<Match> pending{{target.root_node, animation.root_node}};
        std::vector<ufbx_transform_override> transforms;
        for (size_t i = 0; i < pending.size(); ++i) {
            const auto [destination, origin] = pending[i];
            if (destination != target.root_node)
                transforms.push_back(
                    {destination->typed_id, ufbx_evaluate_transform(stack.anim, origin, time)});
            std::unordered_map<std::string_view, const ufbx_node*> siblings;
            for (const auto* child : origin->children) {
                auto [entry, inserted] = siblings.try_emplace(NodeName(*child), child);
                if (!inserted)
                    entry->second = nullptr;
            }
            for (const auto* child : destination->children) {
                if (!required[child->typed_id])
                    continue;
                const auto name = NodeName(*child);
                const auto found = siblings.find(name);
                if (found == siblings.end() || !found->second)
                    throw std::runtime_error("외부 FBX에서 고유한 본 경로를 찾을 수 없습니다: " +
                                             std::string(name));
                pending.emplace_back(child, found->second);
                found->second = nullptr;
            }
        }

        ufbx_anim_opts options{};
        options.transform_overrides = {transforms.data(), transforms.size()};
        options.result_allocator.memory_limit = MaxParserBytes;
        using AnimPtr = std::unique_ptr<ufbx_anim, decltype(&ufbx_free_anim)>;
        AnimPtr pose(ufbx_create_anim(&target, &options, nullptr), ufbx_free_anim);
        Require(bool(pose), "외부 FBX 본 변환을 적용할 수 없습니다.");
        const auto scene = EvaluateScene(target, pose.get(), 0, impl_->reuseNormalMapping);
        output = impl_->ReadPose(*this, *scene, true);
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}

} // namespace LuxEngine
