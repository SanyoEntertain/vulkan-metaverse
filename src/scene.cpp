#include "assets.hpp"

#include <cgltf.h>
#include <stb_image.h>

#include <algorithm>
#include <atomic>
#include <future>
#include <fstream>
#include <thread>
#include <climits>
#include <cctype>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <numbers>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace {
void check(cgltf_result result, std::string_view action) {
    if (result == cgltf_result_success) return;
    const char* reason = "unknown error";
    switch (result) {
    case cgltf_result_data_too_short: reason = "data is too short or out of bounds"; break;
    case cgltf_result_unknown_format: reason = "unknown format"; break;
    case cgltf_result_invalid_json: reason = "invalid JSON"; break;
    case cgltf_result_invalid_gltf: reason = "invalid glTF"; break;
    case cgltf_result_invalid_options: reason = "invalid options"; break;
    case cgltf_result_file_not_found: reason = "file not found"; break;
    case cgltf_result_io_error: reason = "I/O error"; break;
    case cgltf_result_out_of_memory: reason = "out of memory"; break;
    case cgltf_result_legacy_gltf: reason = "legacy glTF"; break;
    default: break;
    }
    throw std::runtime_error(std::string(action) + ": " + reason);
}

void addTransformedBounds(Bounds& bounds, const Bounds& local, const Mat4& world) {
    for (int i = 0; i < 8; ++i) {
        const Vec3 corner{i & 1 ? local.high.x : local.low.x, i & 2 ? local.high.y : local.low.y,
                          i & 4 ? local.high.z : local.low.z};
        const Vec3 point = transformPoint(world, corner);
        if (!finite(point)) throw std::runtime_error("Non-finite world-space bounds");
        bounds.add(point);
    }
}

const cgltf_accessor* attribute(const cgltf_primitive& primitive, cgltf_attribute_type type, int set = 0) {
    for (size_t i = 0; i < primitive.attributes_count; ++i) {
        const auto& a = primitive.attributes[i];
        if (a.type == type && a.index == set) return a.data;
    }
    return nullptr;
}

// An accessor's base may be interleaved. Sparse replacement values are always
// tightly packed, so read them separately rather than reusing the base stride.
template<class Read>
void overlaySparse(const cgltf_accessor& accessor, Read read) {
    if (!accessor.is_sparse) return;
    const auto& sparse = accessor.sparse;
    if (sparse.count > accessor.count) throw std::runtime_error("Too many sparse entries");
    const cgltf_accessor offsets{
        .component_type = sparse.indices_component_type, .type = cgltf_type_scalar,
        .offset = sparse.indices_byte_offset, .count = sparse.count,
        .stride = cgltf_component_size(sparse.indices_component_type), .buffer_view = sparse.indices_buffer_view,
    };
    auto values = accessor;
    values.is_sparse = false;
    values.offset = sparse.values_byte_offset;
    values.count = sparse.count;
    values.stride = cgltf_calc_size(accessor.type, accessor.component_type);
    values.buffer_view = sparse.values_buffer_view;
    read(offsets, values);
}

std::vector<float> unpack(const cgltf_accessor& accessor, cgltf_type type) {
    if (accessor.type != type) throw std::runtime_error("Unexpected vertex attribute shape");
    const size_t components = cgltf_num_components(type);
    if (accessor.count > static_cast<size_t>(INT32_MAX)) throw std::runtime_error("Too many vertices");
    std::vector<float> output(accessor.count * components);
    auto base = accessor;
    base.is_sparse = false;
    if (cgltf_accessor_unpack_floats(&base, output.data(), output.size()) != output.size())
        throw std::runtime_error("Cannot unpack vertex attribute");
    overlaySparse(accessor, [&](const auto& offsets, const auto& values) {
        std::vector<float> replacements(values.count * components);
        if (cgltf_accessor_unpack_floats(&values, replacements.data(), replacements.size()) != replacements.size())
            throw std::runtime_error("Cannot unpack sparse vertex attribute");
        for (size_t i = 0; i < offsets.count; ++i) {
            const size_t at = cgltf_accessor_read_index(&offsets, i);
            if (at >= accessor.count) throw std::runtime_error("Sparse vertex index is out of bounds");
            std::copy_n(replacements.data() + i * components, components, output.data() + at * components);
        }
    });
    if (!std::all_of(output.begin(), output.end(), [](float v) { return std::isfinite(v); }))
        throw std::runtime_error("Non-finite vertex attribute");
    return output;
}

std::vector<uint32_t> unpackIndices(const cgltf_accessor* accessor, size_t vertexCount) {
    const size_t count = accessor ? accessor->count : vertexCount;
    if (count == 0 || count % 3 || count > UINT32_MAX) throw std::runtime_error("Invalid triangle index count");
    std::vector<uint32_t> indices(count);
    if (!accessor) {
        std::iota(indices.begin(), indices.end(), 0u);
        return indices;
    }
    auto base = *accessor;
    base.is_sparse = false;
    if (base.buffer_view && cgltf_accessor_unpack_indices(&base, indices.data(), sizeof(uint32_t), count) != count)
        throw std::runtime_error("Cannot unpack triangle indices");
    overlaySparse(*accessor, [&](const auto& offsets, const auto& values) {
        for (size_t i = 0; i < offsets.count; ++i) {
            const size_t at = cgltf_accessor_read_index(&offsets, i);
            if (at >= count) throw std::runtime_error("Sparse triangle index is out of bounds");
            indices[at] = static_cast<uint32_t>(cgltf_accessor_read_index(&values, i));
        }
    });
    if (std::any_of(indices.begin(), indices.end(), [=](uint32_t i) { return i >= vertexCount; }))
        throw std::runtime_error("Triangle index is out of bounds");
    return indices;
}

Texture::Wrap wrap(cgltf_wrap_mode mode) {
    if (mode == cgltf_wrap_mode_clamp_to_edge) return Texture::Wrap::clamp;
    if (mode == cgltf_wrap_mode_mirrored_repeat) return Texture::Wrap::mirroredRepeat;
    return Texture::Wrap::repeat;
}

std::span<const uint8_t> imageBytes(const cgltf_image& image, const std::filesystem::path& folder,
                                    std::vector<uint8_t>& storage) {
    if (image.buffer_view) {
        const auto* bytes = cgltf_buffer_view_data(image.buffer_view);
        if (!bytes || image.buffer_view->size > INT_MAX) throw std::runtime_error("Invalid image buffer view");
        return {bytes,image.buffer_view->size};
    }
    if (!image.uri) throw std::runtime_error("Texture image has no data");
    const std::string_view uri(image.uri);
    if (uri.starts_with("data:")) {
        const auto comma = uri.find(',');
        if (comma == uri.npos || !uri.substr(0, comma).ends_with(";base64"))
            throw std::runtime_error("Texture data URI must be base64");
        const auto encoded = uri.substr(comma + 1);
        if (encoded.empty() || encoded.size() % 4 != 0) throw std::runtime_error("Invalid base64 image length");
        const size_t size = encoded.size() / 4 * 3 - (encoded.ends_with("==") ? 2 : encoded.ends_with('=') ? 1 : 0);
        if (size > INT_MAX) throw std::runtime_error("Texture data URI is too large");
        void* bytes{};
        const cgltf_options options{};
        check(cgltf_load_buffer_base64(&options, size, encoded.data(), &bytes), "Decode texture data URI");
        const std::unique_ptr<void, decltype(&std::free)> owned(bytes, std::free);
        storage.assign(static_cast<const uint8_t*>(bytes),static_cast<const uint8_t*>(bytes)+size);
        return storage;
    }
    if (uri.starts_with('/') || uri.find(':') != uri.npos) throw std::runtime_error("Expected a relative texture URI");
    std::string file(uri);
    file.resize(cgltf_decode_uri(file.data()));
    if (file.starts_with('/') || file.find('\0') != file.npos) throw std::runtime_error("Invalid texture path");
    std::ifstream input(folder/file,std::ios::binary|std::ios::ate);
    const auto bytes = input.tellg();
    if (bytes <= 0 || bytes > INT_MAX) throw std::runtime_error("Missing or invalid texture: "+file);
    storage.resize(size_t(bytes));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(storage.data()),bytes)) throw std::runtime_error("Cannot read texture: "+file);
    return storage;
}

struct LoadedPrimitive {
    uint32_t index;
    Bounds bounds;
};

struct Loader {
    const std::filesystem::path folder;
    const bool cutout;
    const AssetCache& cache;
    Scene scene;
    using TextureKey = std::tuple<const cgltf_texture*, Texture::Role, float>;
    std::map<TextureKey, uint32_t> textures;
    std::unordered_map<const cgltf_mesh*, std::vector<LoadedPrimitive>> meshes;
    std::set<std::string_view> warnings;

    void warn(std::string_view message) {
        if (warnings.insert(message).second) std::cerr << "Warning: " << message << '\n';
    }

    void decode(const TextureKey& key, Texture& texture, uint32_t maxSize) const {
        const auto& [sourcePtr, role, cutoff] = key;
        const auto& source = *sourcePtr;
        if (!source.image) throw std::runtime_error("Texture has no PNG/JPEG source (compressed textures are unsupported)");
        texture.role = role;
        if (const auto* sampler = source.sampler) {
            texture.useMips = sampler->min_filter != cgltf_filter_type_nearest && sampler->min_filter != cgltf_filter_type_linear;
            texture.linearMips = sampler->min_filter != cgltf_filter_type_nearest_mipmap_nearest &&
                                 sampler->min_filter != cgltf_filter_type_linear_mipmap_nearest;
            texture.wrapU = wrap(sampler->wrap_s);
            texture.wrapV = wrap(sampler->wrap_t);
            texture.linearMag = sampler->mag_filter != cgltf_filter_type_nearest;
            texture.linearMin = sampler->min_filter != cgltf_filter_type_nearest &&
                                sampler->min_filter != cgltf_filter_type_nearest_mipmap_nearest &&
                                sampler->min_filter != cgltf_filter_type_nearest_mipmap_linear;
        }
        std::vector<uint8_t> storage;
        const auto bytes = imageBytes(*source.image,folder,storage);
        int width{}, height{};
        const auto id = texture.sourceKey = textureKey(bytes,role,cutoff);
        if (!cache.directory.empty()) {
            if (!stbi_info_from_memory(bytes.data(),int(bytes.size()),&width,&height,nullptr) || width<=0 || height<=0)
                throw std::runtime_error("Cannot read texture dimensions");
            texture.width = uint32_t(width);
            texture.height = uint32_t(height);
            // Build once at source size, regardless of the runtime sampler or resolution.
            if (cache.cook) texture.useMips = true;
            if (readCooked(cache.directory,id,texture,cache.cook ? UINT32_MAX : maxSize,cutoff>0)) return;
        }
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
            stbi_load_from_memory(bytes.data(),int(bytes.size()),&width,&height,nullptr,4), stbi_image_free);
        if (!pixels) {
            const char* reason = stbi_failure_reason();
            throw std::runtime_error(std::string("Cannot decode PNG/JPEG texture: ") + (reason ? reason : "unknown error"));
        }
        texture.width = uint32_t(width);
        texture.height = uint32_t(height);
        texture.rgba.assign(pixels.get(),pixels.get()+size_t(width)*height*4);
        pixels.reset();
        prepareTexture(texture,cache.cook ? UINT32_MAX : maxSize,cutoff);
        if (cache.cook) writeCooked(cache.directory,id,texture,cutoff>0);
    }

    void decodeTextures(uint32_t maxSize) {
        // No scene vectors or cgltf data change while the workers run.
        std::vector<std::pair<TextureKey, uint32_t>> jobs(textures.begin(), textures.end());
        std::atomic_size_t next{};
        std::vector<std::future<void>> workers;
        const size_t count = std::min<size_t>(jobs.size(), std::clamp(std::thread::hardware_concurrency(), 1u, 6u));
        for (size_t i = 0; i < count; ++i) workers.push_back(std::async(std::launch::async, [&] {
            for (;;) {
                const size_t index = next++;
                if (index >= jobs.size()) return;
                const auto& [key, slot] = jobs[index];
                auto& texture = scene.textures[slot];
                decode(key,texture,maxSize);
                if (cache.cook) texture = {}; // Do not retain all uncompressed 4K maps.
            }
        }));
        for (auto& worker : workers) worker.get();
    }

    uint32_t bindMap(const cgltf_primitive& src, std::vector<Vertex>& vertices, const cgltf_texture_view& map,
                     Vec2 Vertex::* field, Texture::Role role, float cutoff = -1) {
        if (!map.texture) return 0;
        const auto& t = map.transform;
        const int set = map.has_transform && t.has_texcoord ? t.texcoord : map.texcoord;
        const auto* uvs = attribute(src, cgltf_attribute_type_texcoord, set);
        if (!uvs || uvs->count != vertices.size()) throw std::runtime_error("Missing or invalid texture coordinates");
        const auto values = unpack(*uvs, cgltf_type_vec2);
        const float c = std::cos(t.rotation), s = std::sin(t.rotation);
        for (size_t i = 0; i < vertices.size(); ++i) {
            Vec2 uv{values[i*2], values[i*2+1]};
            if (map.has_transform) {
                const float u = uv.x*t.scale[0], v = uv.y*t.scale[1];
                uv = {t.offset[0]+c*u-s*v, t.offset[1]+s*u+c*v};
            }
            vertices[i].*field = uv;
        }
        if (scene.textures.size() == UINT32_MAX) throw std::runtime_error("Too many textures");
        const auto [it, added] = textures.try_emplace(TextureKey{map.texture, role, cutoff}, uint32_t(scene.textures.size()));
        if (added) scene.textures.emplace_back();
        return it->second;
    }

    std::vector<LoadedPrimitive> loadMesh(const cgltf_mesh& mesh) {
        std::vector<LoadedPrimitive> result;
        for (size_t p = 0; p < mesh.primitives_count; ++p) {
            const auto& src = mesh.primitives[p];
            if (src.type != cgltf_primitive_type_triangles) { warn("Skipping non-triangle-list primitives"); continue; }
            if (src.has_draco_mesh_compression && !attribute(src, cgltf_attribute_type_position)) {
                warn("Skipping Draco primitives without a fallback"); continue;
            }
            const std::string_view name = src.material && src.material->name ? src.material->name : "";
            if (src.targets_count) warn("Ignoring morph targets and drawing the base mesh");

            const auto* positions = attribute(src, cgltf_attribute_type_position);
            if (!positions) throw std::runtime_error("Triangle primitive has no POSITION attribute");
            const auto xyz = unpack(*positions, cgltf_type_vec3);
            std::vector<Vertex> vertices(positions->count);
            for (size_t i = 0; i < vertices.size(); ++i) vertices[i].position = {xyz[i*3], xyz[i*3+1], xyz[i*3+2]};
            const auto* normals = attribute(src, cgltf_attribute_type_normal);
            if (normals) {
                const auto values = unpack(*normals, cgltf_type_vec3);
                for (size_t i = 0; i < vertices.size(); ++i) vertices[i].normal = {values[i*3], values[i*3+1], values[i*3+2]};
            }
            if (const auto* tangent = attribute(src, cgltf_attribute_type_tangent)) {
                const auto values = unpack(*tangent, cgltf_type_vec4);
                for (size_t i = 0; i < vertices.size(); ++i)
                    vertices[i].tangent = {values[i*4], values[i*4+1], values[i*4+2], values[i*4+3]};
            }
            if (const auto* colors = attribute(src, cgltf_attribute_type_color)) {
                const size_t n = colors->type == cgltf_type_vec3 ? 3 : 4;
                const auto values = unpack(*colors, n == 3 ? cgltf_type_vec3 : cgltf_type_vec4);
                for (size_t i = 0; i < vertices.size(); ++i)
                    vertices[i].color = {values[i*n], values[i*n+1], values[i*n+2], n == 4 ? values[i*n+3] : 1.0f};
            }

            Primitive primitive;
            if (const auto* material = src.material) {
                primitive.material.doubleSided = material->double_sided;
                primitive.material.unlit = material->unlit;
                if (material->alpha_mode == cgltf_alpha_mode_mask)
                    primitive.material.alphaCutoff = std::max(0.0f, material->alpha_cutoff);
                else if (material->alpha_mode == cgltf_alpha_mode_blend) {
                    if (cutout) primitive.material.alphaCutoff = 0.5f;
                    else primitive.material.blend = true;
                }
                auto& m = primitive.material;
                m.foliage = name == "LeafSpring" || name == "IvyLeaf";
                m.fabric = name.starts_with("curtain_");
                const auto* e = material->emissive_factor;
                m.name = name;
                const float strength = material->has_emissive_strength ? material->emissive_strength.emissive_strength : 1.f;
                m.emission = Vec3{e[0], e[1], e[2]} * strength;
                if (strength < 0 || !finite(m.emission)) throw std::runtime_error("Invalid glTF emission");
                using Role = Texture::Role;
                m.normal = bindMap(src, vertices, material->normal_texture, &Vertex::normalUV, Role::normal);
                m.normalScale = material->normal_texture.scale;
                m.emissive = bindMap(src, vertices, material->emissive_texture, &Vertex::emissiveUV, Role::color);
                m.occlusion = bindMap(src, vertices, material->occlusion_texture, &Vertex::occlusionUV, Role::data);
                m.occlusionStrength = material->occlusion_texture.scale;
                if (material->has_pbr_metallic_roughness) {
                    const auto& pbr = material->pbr_metallic_roughness;
                    const auto* f = pbr.base_color_factor;
                    primitive.material.baseColor = {f[0], f[1], f[2], f[3]};
                    m.metallic = pbr.metallic_factor;
                    m.roughness = pbr.roughness_factor;
                    const float cutoff = f[3] > 0 ? std::clamp(m.alphaCutoff / f[3], -1.f, 1.f) : -1.f;
                    m.texture = bindMap(src, vertices, pbr.base_color_texture, &Vertex::uv, Role::color, cutoff);
                    m.metalRough = bindMap(src, vertices, pbr.metallic_roughness_texture, &Vertex::metalUV, Role::data);
                }
            }
            auto indices = unpackIndices(src.indices, vertices.size());
            Bounds bounds;
            for (const uint32_t i : indices) bounds.add(vertices[i].position);
            if (!normals && !primitive.material.unlit) {
                if (indices.size() > static_cast<size_t>(INT32_MAX)) throw std::runtime_error("Too many flat-shaded vertices");
                std::vector<Vertex> flat;
                flat.reserve(indices.size());
                for (size_t i = 0; i < indices.size(); i += 3) {
                    auto a = vertices[indices[i]], b = vertices[indices[i+1]], c = vertices[indices[i+2]];
                    a.normal = b.normal = c.normal = normalized(cross(normalized(b.position-a.position), normalized(c.position-a.position)));
                    flat.insert(flat.end(), {a, b, c});
                }
                vertices = std::move(flat);
                std::iota(indices.begin(), indices.end(), 0u);
            }
            if (scene.vertices.size() + vertices.size() > static_cast<size_t>(INT32_MAX) ||
                scene.indices.size() + indices.size() > UINT32_MAX || scene.primitives.size() == UINT32_MAX)
                throw std::runtime_error("Scene exceeds draw index limits");
            primitive.bounds = bounds;
            primitive.firstIndex = static_cast<uint32_t>(scene.indices.size());
            primitive.indexCount = static_cast<uint32_t>(indices.size());
            primitive.vertexOffset = static_cast<int32_t>(scene.vertices.size());
            result.push_back({static_cast<uint32_t>(scene.primitives.size()), bounds});
            scene.vertices.insert(scene.vertices.end(), vertices.begin(), vertices.end());
            scene.indices.insert(scene.indices.end(), indices.begin(), indices.end());
            scene.primitives.push_back(primitive);
        }
        return result;
    }

    void addNode(const cgltf_node& node, const Mat4& world) {
        if (node.camera && node.camera->type == cgltf_camera_type_perspective) {
            const auto& p = node.camera->data.perspective;
            const char* name = node.camera->name ? node.camera->name : node.name;
            const Vec3 position{world.data[12], world.data[13], world.data[14]};
            // glTF cameras look down their local -Z axis.
            const Vec3 forward = normalized({-world.data[8], -world.data[9], -world.data[10]});
            if (name && finite(position) && finite(forward) && length(forward) > 0 &&
                p.yfov > 0 && p.yfov < 3.14159265f && p.znear > 0 && std::isfinite(p.znear) &&
                (!p.has_zfar || (p.zfar > p.znear && std::isfinite(p.zfar))))
                scene.cameras.push_back({name, position, forward, p.yfov, p.znear, p.has_zfar ? p.zfar : 0.0f});
        }
        if (const auto* l = node.light) {
            Light light{transformPoint(world, {}), normalized({-world.data[8],-world.data[9],-world.data[10]}),
                        {l->color[0],l->color[1],l->color[2]}, l->intensity, l->range};
            light.directional = l->type == cgltf_light_type_directional;
            if (l->type == cgltf_light_type_spot) {
                light.innerCos = std::cos(l->spot_inner_cone_angle);
                light.outerCos = std::cos(l->spot_outer_cone_angle);
            }
            if (!finite(light.position) || !finite(light.direction) || !finite(light.color) ||
                !std::isfinite(light.intensity) || !std::isfinite(light.range) || light.range < 0 ||
                light.intensity < 0 || l->type == cgltf_light_type_invalid)
                throw std::runtime_error("Invalid punctual light");
            scene.lights.push_back(light);
        }
        // The Sponza preset can supply its own lighting at the disabled lamp markers.
        if (node.light && node.light->type == cgltf_light_type_point && node.light->intensity == 0 &&
            node.name && std::string_view(node.name).starts_with("lamp_light_")) {
            const Vec3 anchor = transformPoint(world, {});
            if (finite(anchor)) scene.lampAnchors.push_back(anchor);
        }
        if (!node.mesh) return;
        if (node.skin) { warn("Skipping skinned mesh nodes"); return; }
        const auto [it, inserted] = meshes.try_emplace(node.mesh);
        if (inserted) it->second = loadMesh(*node.mesh);
        const bool flip = mirrored(world);
        const auto group = uint32_t(scene.draws.size());
        for (const auto& primitive : it->second) {
            scene.draws.push_back({world, primitive.index, flip, 0, group});
            addTransformedBounds(scene.bounds, primitive.bounds, world);
        }
    }
};

Scene loadImpl(const std::filesystem::path& path, bool cutout, uint32_t maxSize,
               bool addon = false, const AssetCache& cache = {}) {
    cgltf_data* parsed{};
    const cgltf_options options{};
    check(cgltf_parse_file(&options, path.c_str(), &parsed), "Parse " + path.string());
    const std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(parsed, cgltf_free);
    if (!data->asset.version || std::string_view(data->asset.version) != "2.0")
        throw std::runtime_error("Expected a glTF 2.0 asset");
    for (size_t i = 0; i < data->extensions_required_count; ++i) {
        const std::string_view ext(data->extensions_required[i]);
        if (ext != "KHR_materials_unlit" && ext != "KHR_texture_transform" && ext != "KHR_lights_punctual" &&
            ext != "KHR_materials_emissive_strength")
            throw std::runtime_error("Unsupported required glTF extension: " + std::string(ext));
    }
    check(cgltf_validate(data.get()), "Validate glTF structure");
    check(cgltf_load_buffers(&options, data.get(), path.c_str()), "Load glTF buffers");
    check(cgltf_validate(data.get()), "Validate loaded glTF");
    const cgltf_scene* selected = data->scene ? data->scene : data->scenes_count ? &data->scenes[0] : nullptr;
    if (!selected) throw std::runtime_error("glTF contains no scenes");

    Loader loader{path.parent_path(),cutout,cache};
    loader.scene.textures.push_back({1, 1, {255, 255, 255, 255}});
    using Pending = std::pair<const cgltf_node*, Mat4>;
    std::vector<Pending> pending;
    for (size_t i = selected->nodes_count; i > 0; --i) pending.emplace_back(selected->nodes[i-1], Mat4::identity());
    while (!pending.empty()) {
        const auto [node, parent] = pending.back();
        pending.pop_back();
        Mat4 local;
        cgltf_node_transform_local(node, local.data);
        const Mat4 world = parent * local;
        loader.addNode(*node, world);
        for (size_t i = node->children_count; i > 0; --i) pending.emplace_back(node->children[i-1], world);
    }
    if (loader.scene.draws.empty() && (!addon || loader.scene.lights.empty()))
        throw std::runtime_error("Selected glTF scene has no supported mesh primitives");
    loader.decodeTextures(maxSize);
    loader.scene.layerNames.push_back(path.stem().string());
    return std::move(loader.scene);
}

} // namespace

ModelRegistry registerModels(const Scene& scene, std::span<const SceneLayer> addons, ModelTag base) {
    if (scene.layerNames.size()!=addons.size()+1) throw std::runtime_error("Layer metadata mismatch");
    ModelRegistry result;
    std::map<std::string,size_t> ids;
    for (size_t layer=0;layer<scene.layerNames.size();++layer) {
        auto tag=layer ? addons[layer-1].tag : base;
        if (tag.id.empty()) {
            tag.label=scene.layerNames[layer];
            tag.id="asset-"+tag.label;
            for (auto& c:tag.id) if (!std::isalnum(static_cast<unsigned char>(c)) && c!='_') c='-';
        }
        if (tag.id=="all" || tag.id=="tests" || tag.id=="environment" ||
            tag.id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")!=std::string::npos ||
            tag.label.empty() || tag.label.find_first_of("\t\r\n")!=std::string::npos)
            throw std::runtime_error("Invalid or reserved group ID/label: "+tag.id);
        auto [it,inserted]=ids.try_emplace(tag.id,result.groups.size());
        if (inserted) result.groups.push_back({tag});
        auto& group=result.groups[it->second];
        if (group.tag.environment!=tag.environment || group.tag.label!=tag.label)
            throw std::runtime_error("Conflicting definitions for group "+tag.id);
        ++group.count;
        result.instances.push_back({it->second});
    }
    for (const auto& d:scene.draws) {
        auto& instance=result.instances.at(d.layer);
        ++result.groups[instance.group].draws;
        addTransformedBounds(instance.bounds,scene.primitives[d.primitive].bounds,d.world);
    }
    for (const auto& instance:result.instances) {
        const auto& b=instance.bounds;
        if (!finite(b.low)) continue; // Light-only layer.
        auto& group=result.groups[instance.group];
        group.bounds.add(b.low); group.bounds.add(b.high);
        // Pick a repeatable central placement, not the union of every copy, for close-ups.
        if (!finite(group.representative.low) || length(b.center())<length(group.representative.center()))
            group.representative=b;
        if (group.tag.environment) {
            result.environmentBounds.add(b.low);
            result.environmentBounds.add(b.high);
        }
    }
    return result;
}

bool ModelRegistry::environmentVisible() const {
    return std::ranges::all_of(groups,[](const auto& g){ return !g.tag.environment || g.shown; });
}

void ModelRegistry::solo(size_t index) {
    const auto& selected=groups.at(index);
    if (beforeSolo.empty()) for (const auto& g:groups) beforeSolo.push_back(g.shown);
    for (size_t i=0;i<groups.size();++i)
        if (groups[i].tag.environment==selected.tag.environment) groups[i].shown=i==index;
}

void ModelRegistry::restore() {
    for (size_t i=0;i<beforeSolo.size();++i) groups[i].shown=beforeSolo[i];
    beforeSolo.clear();
}

void ModelRegistry::reset() {
    beforeSolo.clear();
    for (auto& g:groups) { g.shown=true; g.gaussian=false; }
}

std::vector<size_t> ModelRegistry::sweepTargets() const {
    std::vector<size_t> tests, environment;
    for (size_t i=0;i<groups.size();++i) if (groups[i].draws)
        (groups[i].tag.environment ? environment : tests).push_back(i);
    return tests.empty() ? environment : tests;
}

Scene loadScene(const std::filesystem::path& path, bool cutout, uint32_t maxSize) {
    return loadImpl(path, cutout, maxSize);
}

std::vector<Vec3> bindSponzaLamps(Scene& scene) {
    // Markers are up to 15 cm from the bulb in the Intel asset. Associate a
    // whole mesh instance, not every primitive sharing its metal material.
    const auto count = std::min(maxLamps, scene.lampAnchors.size());
    std::vector<Vec3> sources(scene.lampAnchors.begin(), scene.lampAnchors.begin()+count);
    for (const auto& bulb : scene.draws) {
        const auto& p = scene.primitives[bulb.primitive];
        if (bulb.layer || p.material.name != "light_bulb") continue;
        const auto center = transformPoint(bulb.world, p.bounds.center());
        float closest = .25f;
        size_t marker = count;
        for (size_t i = 0; i < count; ++i) {
            const float d = length(center-scene.lampAnchors[i]);
            if (d >= closest) continue;
            closest = d;
            marker = i;
        }
        if (marker == count) continue;
        sources[marker] = center;
        for (size_t i=bulb.nodeGroup; i<scene.draws.size(); ++i) {
            auto& part = scene.draws[i];
            if (part.layer || part.nodeGroup != bulb.nodeGroup) break;
            const auto& name = scene.primitives[part.primitive].material.name;
            part.lampIndex = uint32_t(marker);
            part.fixture = name == "light_bulb" ? Draw::Fixture::bulb :
                           name == "lamp_glass_01" ? Draw::Fixture::glass : Draw::Fixture::housing;
        }
    }
    return sources;
}

namespace {
// A composed scene may refer to byte-identical images in different source
// directories. Merge only verified cache hits with matching sampler states.
void shareTextures(Scene& scene) {
    using Key = std::tuple<uint64_t,Texture::Wrap,Texture::Wrap,bool,bool,bool,bool>;
    std::map<Key,uint32_t> seen;
    std::vector<uint32_t> remap;
    std::vector<Texture> unique;
    for (auto& t : scene.textures) {
        uint32_t index = uint32_t(unique.size());
        if (t.cacheKey) {
            Key key{t.cacheKey,t.wrapU,t.wrapV,t.linearMin,t.linearMag,t.useMips,t.linearMips};
            index = seen.try_emplace(key,index).first->second;
        }
        if (index == unique.size()) unique.push_back(std::move(t));
        remap.push_back(index);
    }
    for (auto& p : scene.primitives) {
        auto& m = p.material;
        for (auto* slot : {&m.texture,&m.normal,&m.metalRough,&m.emissive,&m.occlusion}) *slot = remap[*slot];
    }
    scene.textures = std::move(unique);
}

struct LayerGeometry {
    std::vector<Draw> draws;
    Bounds bounds;
    std::vector<Light> lights;
};

LayerGeometry appendGeometry(Scene& destination, Scene source) {
    if (destination.vertices.size() + source.vertices.size() > static_cast<size_t>(INT32_MAX) ||
        destination.indices.size() + source.indices.size() > UINT32_MAX ||
        destination.primitives.size() + source.primitives.size() > UINT32_MAX ||
        destination.textures.size() + source.textures.size() - 1 > UINT32_MAX)
        throw std::runtime_error("Composed scene exceeds draw index limits");

    const auto vertexBase = static_cast<int32_t>(destination.vertices.size());
    const auto indexBase = static_cast<uint32_t>(destination.indices.size());
    const auto primitiveBase = static_cast<uint32_t>(destination.primitives.size());
    const auto textureBase = static_cast<uint32_t>(destination.textures.size() - 1);
    destination.vertices.insert(destination.vertices.end(), source.vertices.begin(), source.vertices.end());
    destination.indices.insert(destination.indices.end(), source.indices.begin(), source.indices.end());
    // Keep the shared white texture at slot zero; only move real textures.
    for (size_t i = 1; i < source.textures.size(); ++i)
        destination.textures.push_back(std::move(source.textures[i]));
    for (auto primitive : source.primitives) {
        primitive.firstIndex += indexBase;
        primitive.vertexOffset += vertexBase;
        auto& m = primitive.material;
        for (auto* slot : {&m.texture, &m.normal, &m.metalRough, &m.emissive, &m.occlusion})
            if (*slot) *slot += textureBase;
        destination.primitives.push_back(primitive);
    }
    for (auto& draw : source.draws) draw.primitive += primitiveBase;
    return {std::move(source.draws), source.bounds, std::move(source.lights)};
}

void placeLayer(Scene& destination, const LayerGeometry& layer, const SceneLayer& placement) {
    if (!finite(placement.offset) || !std::isfinite(placement.yawDegrees) ||
        !std::isfinite(placement.scale) || placement.scale <= 0)
        throw std::runtime_error("Expected a finite add-on transform with positive scale");
    if (placement.groundAnchor && layer.draws.empty())
        throw std::runtime_error("Ground-anchored add-ons need mesh bounds; use --addon-at for lights alone");

    const float angle = std::remainder(placement.yawDegrees, 360.0f) * (std::numbers::pi_v<float> / 180.0f);
    const float c = std::cos(angle), s = std::sin(angle);
    const auto rotate = [&](Vec3 v) { return Vec3{c*v.x + s*v.z, v.y, -s*v.x + c*v.z}; };
    Mat4 transform = Mat4::identity();
    transform.at(0, 0) = transform.at(2, 2) = c * placement.scale;
    transform.at(0, 2) = s * placement.scale;
    transform.at(2, 0) = -transform.at(0, 2);
    transform.at(1, 1) = placement.scale;
    Vec3 translation = placement.offset;
    if (placement.groundAnchor) {
        const auto center = layer.bounds.center();
        translation = translation - transformPoint(transform, {center.x, layer.bounds.low.y, center.z});
    }
    if (!finite(translation)) throw std::runtime_error("Non-finite add-on translation");
    transform.at(0, 3) = translation.x;
    transform.at(1, 3) = translation.y;
    transform.at(2, 3) = translation.z;
    const auto layerIndex = uint32_t(destination.layerNames.size()-1);
    for (auto light : layer.lights) {
        light.position = transformPoint(transform, light.position);
        light.direction = rotate(light.direction); // Photometric intensity and range remain in world units.
        if (!finite(light.position)) throw std::runtime_error("Non-finite transformed light");
        light.layer = layerIndex;
        destination.lights.push_back(light);
    }
    for (auto draw : layer.draws) {
        draw.world = transform * draw.world;
        // Positive uniform scale and a rotation do not change the original winding.
        draw.layer = layerIndex;
        addTransformedBounds(destination.bounds, destination.primitives[draw.primitive].bounds, draw.world);
        destination.draws.push_back(draw);
    }
}
} // namespace

Scene loadComposition(const std::filesystem::path& base, std::span<const SceneLayer> addons, uint32_t maxSize,
                      const AssetCache& cache) {
    if (!maxSize || (cache.cook && cache.directory.empty())) throw std::runtime_error("Invalid asset settings");
    auto scene = loadImpl(base, false, maxSize, false, cache);
    // Rendering options are part of the key: normal and cutout versions of
    // the same asset may contain different primitives.
    using Key = std::pair<std::filesystem::path, bool>;
    auto key = [](const std::filesystem::path& path, bool cutout) -> Key {
        return {std::filesystem::absolute(path).lexically_normal(), cutout};
    };
    std::map<Key, LayerGeometry> loaded;
    loaded.emplace(key(base, false), LayerGeometry{scene.draws, scene.bounds, scene.lights});
    for (const auto& addon : addons) {
        try {
            const auto [it, fresh] = loaded.try_emplace(key(addon.path, addon.cutout));
            if (fresh) it->second = appendGeometry(scene, loadImpl(addon.path, addon.cutout, maxSize, true, cache));
            scene.layerNames.push_back(addon.path.stem().string());
            placeLayer(scene, it->second, addon);
        } catch (const std::exception& error) {
            throw std::runtime_error("Add-on " + addon.path.string() + ": " + error.what());
        }
    }
    if (!cache.directory.empty() && !cache.cook) shareTextures(scene);
    return scene;
}
