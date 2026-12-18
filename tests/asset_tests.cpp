#include "assets.hpp"

#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using Encoding = Texture::Encoding;
using Role = Texture::Role;

void expect(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

struct Scratch {
    fs::path dir = fs::temp_directory_path() / ("viewer-assets-"+std::to_string(std::random_device{}()));
    Scratch() { if (!fs::create_directory(dir)) throw std::runtime_error("Test directory exists"); }
    ~Scratch() { std::error_code ignored; fs::remove_all(dir,ignored); }
};

void vertices(const fs::path& fixtures) {
    auto scene = loadScene(fixtures/"pbr.gltf");
    expect(packVertices(scene).empty(),"A transformed MR UV must keep the original layout");
    for (auto& v : scene.vertices) v.metalUV = v.uv;
    const auto packed = packVertices(scene);
    expect(packed.size()==scene.vertices.size() && packed.at(1).uv.x==1,"Shared UV layout");
    expect((packed[1].tangent>>30)==3 && (packed[1].tangent&1023u)==511,"Preserve negative tangent sign and +X");
    auto& m = scene.primitives[0].material;
    m.texture = m.metalRough = m.emissive = m.occlusion = 0;
    auto& first = scene.vertices[0];
    first.normalUV = {333.003f,-.25f};
    first.normal = {0,-1,0};
    first.tangent = {};
    first.color = {0,.5f,1,1};
    const auto v = packVertices(scene).at(0);
    expect(v.uv.x==first.normalUV.x && v.uv.y==-.25f && v.tangent==0,"Normal-only UV and missing tangent");
    expect(v.normal==(513u<<10) && v.color==0xffff8000u,"SNORM10 normal and UNORM8 color");
    first.color.x = 2;
    expect(packVertices(scene).empty(),"Out-of-range colors must not be clamped");
}

void mips(const fs::path& dir) {
    Texture source{7,5,std::vector<uint8_t>(7*5*4,128)};
    source.role = Role::normal;
    for (size_t i=2; i<source.rgba.size(); i+=4) source.rgba[i]=255;
    prepareTexture(source,7);
    const auto key = textureKey(source.rgba,source.role,-1);
    expect(key!=textureKey(source.rgba,Role::color,-1) && key!=textureKey(source.rgba,source.role,.5f),"Role and cutoff isolation");
    writeCooked(dir,key,source,false);
    auto read = [&](uint32_t limit, bool mipmaps) {
        Texture result{7,5};
        result.role = source.role;
        result.useMips = mipmaps;
        expect(readCooked(dir,key,result,limit,false),"Read non-power-of-two KTX2");
        return result;
    };
    const auto full = read(7,true);
    expect(full.encoding==Encoding::bc5 && full.rgba.size()==64 && full.mips.size()==2 &&
           full.mips[0].size()==16 && full.mips[1].size()==16,"BC5 partial blocks and mip tail");
    expect(full.rgba[0]==128 && full.rgba[8]==128,"Constant normal XY endpoints");
    const auto smaller = read(4,false);
    expect(smaller.width==3 && smaller.height==2 && smaller.rgba==full.mips[0] && smaller.mips.empty(),"Limit with non-mip sampler");
    const auto tiny = read(1,true);
    expect(tiny.width==1 && tiny.height==1 && tiny.rgba==full.mips.back(),"Select smallest mip");
}

void pipeline(const fs::path& fixtures, const fs::path& dir) {
    const auto base = fixtures/"pbr.gltf";
    const auto copy = dir/"copy.gltf";
    fs::copy_file(base,copy);
    const SceneLayer addons[] = {{copy,{1,0,0}}, {fixtures/"cutout-addon.gltf",{},true}};
    const auto original = loadComposition(base,addons);
    const auto miss = loadComposition(base,addons,2048,{dir});
    expect(miss.textures.size()==original.textures.size() && !miss.textures[1].cacheKey,"Missing cache falls back to PNG");
    auto cook = [&] { loadComposition(base,addons,1,{dir,true}); };
    cook();
    const auto cached = loadComposition(base,addons,2048,{dir});
    expect(cached.textures.size()==5 && cached.primitives[1].material.texture==cached.primitives[0].material.texture,
           "Merge verified textures across files");
    const auto& m = cached.primitives.at(0).material;
    const auto& color = cached.textures.at(m.texture);
    expect(color.cacheKey && color.encoding==Encoding::bc7 && color.width==2 && color.rgba.size()==16 &&
           cached.textures.at(m.normal).encoding==Encoding::bc5 && cached.textures.at(m.metalRough).encoding==Encoding::bc7,
           "Cook full resolution, respecting texture roles");
    const auto& mask = cached.textures.at(cached.primitives.at(2).material.texture);
    const auto& raw = original.textures.at(original.primitives.at(2).material.texture);
    expect(mask.cacheKey && mask.encoding==Encoding::rgba8 && mask.rgba==raw.rgba && mask.mips==raw.mips,
           "Preserve cutout color and alpha at every level");
    const auto path = dir/(std::to_string(color.cacheKey)+".ktx2");
    {
        std::fstream file(path,std::ios::binary|std::ios::in|std::ios::out);
        file.seekp(-1,std::ios::end);
        file.put(char(color.rgba.back()^1));
    }
    const auto fallback = loadComposition(base,{},2048,{dir});
    const auto& restored = fallback.textures.at(fallback.primitives.at(0).material.texture);
    expect(!restored.cacheKey && restored.rgba==original.textures[original.primitives[0].material.texture].rgba,
           "Reject corrupted payload without mutating the source");
    fs::resize_file(path,64);
    const auto truncated = loadComposition(base,{},2048,{dir});
    expect(!truncated.textures[truncated.primitives[0].material.texture].cacheKey && fs::file_size(path)==64,
           "Runtime never repairs a truncated cache implicitly");
    cook();
    const auto repaired = loadComposition(base,{},2048,{dir});
    expect(repaired.textures.at(repaired.primitives.at(0).material.texture).cacheKey==color.cacheKey,"Explicit rebuild repairs the cache");
}
}

int main(int argc,char** argv) try {
    if (argc!=2) throw std::runtime_error("Expected fixture directory");
    Scratch temp;
    vertices(argv[1]);
    mips(temp.dir);
    pipeline(argv[1],temp.dir);
    std::cout << "Asset tests passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
