#include "surface.hpp"
#include "probes.hpp"
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
void expect(bool condition,const char* what) {
    if (!condition) throw std::runtime_error(what);
}
struct Temporary {
    std::filesystem::path path=std::filesystem::temp_directory_path()/
        ("viewer-surface-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ~Temporary() { std::error_code ec; std::filesystem::remove_all(path,ec); }
};
void checkGroups(const std::filesystem::path& path) {
    SceneLayer layers[]{{path,{3,0,0}},{path,{0,1,0}},{path,{-4,0,0}}};
    layers[0].tag=layers[2].tag={"camera","Camera",false};
    layers[1].tag={"crate","Crate",false};
    auto scene=loadComposition(path,layers);
    RenderSettings settings;
    auto& models=settings.models;
    models=registerModels(scene,layers);
    auto& groups=models.groups;
    expect(groups.size()==3 && groups[1].count==2 && groups[1].draws==8,"group placements and multi-node draws");
    expect(models.sweepTargets()==std::vector<size_t>{1,2},"sweep only test models, once per group");
    expect(scene.draws.at(4).primitive==scene.draws[0].primitive,"primitive shared across layers");
    expect(std::abs(models.instances[1].bounds.center().x-models.instances[3].bounds.center().x-7)<.0001f,"world bounds");
    expect(groups[1].representative.radius()<groups[1].bounds.radius(),"focus on one placement");
    groups[1].gaussian=true;
    groups[1].shown=false;
    for (auto& d:scene.draws) {
        const bool camera=d.layer==1 || d.layer==3;
        expect(settings.shown(d)!=camera && settings.gaussian(d)==camera,"group mode survives hiding every part");
    }
    expect(models.environmentVisible(),"test visibility preserves GI");
    models.solo(1);
    expect(groups[0].shown && groups[1].shown && !groups[2].shown,"solo retains environment");
    models.solo(2);
    models.restore();
    expect(groups[0].shown && !groups[1].shown && groups[2].shown && groups[1].gaussian,"restore initial visibility only");
    groups[0].shown=false;
    expect(!models.environmentVisible(),"hidden environment invalidates GI");
    models.reset();
    for (auto& g:groups) expect(g.shown && !g.gaussian,"reset groups");
    layers[2].tag.environment=true;
    bool rejected=false;
    try { (void)registerModels(scene,layers); } catch (const std::runtime_error&) { rejected=true; }
    expect(rejected,"reject ambiguous group definitions");
}
void checkSamples(Scene& scene,const std::filesystem::path& dir) {
    MeshView mesh(scene.vertices,scene.indices,scene.primitives[0]);
    auto a=surface(mesh,dir,true),b=surface(mesh,dir),c=surface(mesh,{});
    expect(b.cached && !c.cached && a.counts==b.counts && a.counts==c.counts,"cache and LOD counts");
    expect(a.counts[0]>a.counts[1] && a.counts[1]>a.counts[2],"large face refinement");
    expect(!a.samples.empty() && a.samples.size()==b.samples.size() && b.samples.size()==c.samples.size(),"nonempty cloud");
    expect(!std::memcmp(b.samples.data(),c.samples.data(),b.samples.size()*sizeof(Splat)),"deterministic cache");
    size_t first=0;
    for (auto count:a.counts) {
        const unsigned n=a.samples.at(first).divisions;
        expect(n*n==count,"one ellipse per cell");
        std::vector<bool> visited(2*n*n);
        for (const auto& s:std::span(a.samples).subspan(first,count)) {
            expect(s.a==mesh.indices[0] && s.b==mesh.indices[1] && s.c==mesh.indices[2],"preserve chart winding and UV indices");
            expect(s.divisions==n && s.inverted<=1 && unsigned(s.i+s.j+s.inverted)<n,"cell inside source face");
            const auto k=2*(s.j*n+s.i)+s.inverted;
            expect(!visited.at(k),"no duplicate or missing cells");
            visited[k]=true;
        }
        first+=count;
    }
    expect(first==a.samples.size(),"all LOD ranges contiguous");
    // A disconnected needle with far less than one sample's share of area
    // must survive at every LOD, unlike a zero-area face.
    Vertex vertices[6]{};
    vertices[1].position={100,0,0}; vertices[2].position={0,100,0};
    vertices[3].position={0,0,1}; vertices[4].position={1,0,1}; vertices[5].position={0,.00001f,1};
    const uint32_t indices[]{0,1,2, 3,4,5, 0,0,2};
    const auto thin=surface({vertices,indices,Primitive{.indexCount=9}},{});
    first=0;
    for (auto count:thin.counts) {
        auto level=std::span(thin.samples).subspan(first,count);
        expect(std::ranges::count(level,3u,&Splat::a)==1,"thin island survives");
        expect(std::ranges::none_of(level,[](auto s){return s.a==s.b;}),"skip degenerate face");
        first+=count;
    }
    for (auto& file:std::filesystem::directory_iterator(dir)) std::filesystem::resize_file(file.path(),32);
    expect(!surface(mesh,dir).cached,"reject truncated cache");
    auto copy=scene.vertices;
    for (auto& v:copy) v.position={};
    expect(surface({copy,scene.indices,scene.primitives[0]},dir).samples.empty(),"no proxy samples for degenerate geometry");
}
void checkProbes(Scene& scene,const std::filesystem::path& dir) {
    RenderSettings s;
    s.giCache=dir;
    s.models=registerModels(scene);
    auto a=std::make_unique<ProbeField>(), b=std::make_unique<ProbeField>();
    expect(!probeCache(*a,scene,s,false),"missing GI cache");
    expect(probeCache(*a,scene,s,true) && probeCache(*b,scene,s,false),"GI cache round trip");
    expect(!std::memcmp(a.get(),b.get(),sizeof(ProbeField)),"preserve probe layout");
    bool lit=false;
    for (auto& p:b->probes) {
        lit |= p.sh[0].z>0;
        for (auto v:p.cones) expect(std::isfinite(v.x) && v.w>0,"finite cone visibility");
    }
    expect(lit,"collect emissive radiance");
    auto copy=scene;
    copy.layerNames.push_back("prop");
    auto extra=copy.draws.front();
    extra.layer=1;
    extra.world.at(0,3)+=100;
    copy.draws.push_back(extra);
    copy.bounds.add({101,100,100});
    SceneLayer addon;
    addon.tag={"prop","Prop",false};
    s.models=registerModels(copy,std::span(&addon,1));
    expect(probeCache(*b,copy,s,false),"test placement must not affect GI key");
    expect(probeCache(*b,copy,s,true) && !std::memcmp(a.get(),b.get(),sizeof(ProbeField)),"environment-only voxelization and bounds");
    s.models=registerModels(scene);
    scene.draws[0].world.at(0,3)+=1;
    expect(!probeCache(*b,scene,s,false),"reject changed scene");
}
}
int main(int argc,char** argv) try {
    if (argc!=2) return 2;
    Temporary tmp;
    const std::filesystem::path root=argv[1];
    checkGroups(root/"lamp.gltf");
    auto scene=loadScene(root/"pbr.gltf");
    checkSamples(scene,tmp.path/"surfaces");
    checkProbes(scene,tmp.path/"probes");
    return 0;
} catch (const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
