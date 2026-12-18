#include "probes.hpp"
#include "surface.hpp"
#include <fstream>
#include <stdexcept>

namespace {
Vec3 mul(Vec3 a,Vec3 b) { return {a.x*b.x,a.y*b.y,a.z*b.z}; }
Vec3 rgb(Vec4 a) { return {a.x,a.y,a.z}; }
Vec4 texel(const Texture& t,Vec2 uv,bool linear=false) {
    if (t.encoding!=Texture::Encoding::rgba8) throw std::runtime_error("Bake probes from uncompressed source maps");
    auto coord=[](float x,Texture::Wrap mode,uint32_t size){
        if (mode==Texture::Wrap::mirroredRepeat) x=1-std::abs(2*(x*.5f-std::floor(x*.5f))-1);
        if (mode==Texture::Wrap::repeat) x-=std::floor(x);
        return std::min(uint32_t(std::clamp(x,0.f,1.f)*size),size-1);
    };
    const auto* p=&t.rgba[4*(coord(uv.y,t.wrapV,t.height)*t.width+coord(uv.x,t.wrapU,t.width))];
    auto value=[&](int i){ float x=p[i]/255.f; return linear?x:x*x; };
    return {value(0),value(1),value(2),p[3]/255.f};
}
struct Cell { Vec3 n, diffuse, emission, radiance; float weight{}; };
struct Volume {
    static constexpr int size=112;
    std::vector<Cell> cells=std::vector<Cell>(size*size*size);
    Vec3 origin;
    float pitch;
    explicit Volume(const Bounds& b) {
        const auto d=b.high-b.low;
        pitch=std::max({d.x,d.y,d.z,.001f})/(size-4);
        origin=b.low-Vec3{2,2,2}*pitch;
    }
    int index(Vec3 p) const {
        if (!(p.x>=0 && p.y>=0 && p.z>=0 && p.x<size && p.y<size && p.z<size)) return -1;
        return (int(p.z)*size+int(p.y))*size+int(p.x);
    }
    const Cell* trace(Vec3 p,Vec3 dir,float& distance) const {
        for (float t=.75f;t<distance;t+=.75f) {
            int i=index(p+dir*t);
            if (i<0) break;
            if (cells[i].weight>0) { distance=t; return &cells[i]; }
        }
        return nullptr;
    }
    void fill(const Scene& scene,const ModelRegistry& models) {
        for (const auto& d:scene.draws) {
            if (!models.forLayer(d.layer).tag.environment) continue;
            const auto& p=scene.primitives[d.primitive];
            const auto& m=p.material;
            if (m.blend) continue;
            MeshView mesh(scene.vertices,scene.indices,p);
            for (size_t i=0;i<mesh.indices.size();i+=3) {
                const auto &a=mesh.at(i), &b=mesh.at(i+1), &c=mesh.at(i+2);
                auto local=[&](Vec3 v){return (transformPoint(d.world,v)-origin)*(1/pitch);};
                const auto o=local(a.position), e=local(b.position)-o, f=local(c.position)-o;
                Vec3 n=cross(e,f);
                const auto area=length(n);
                if (!(area>0)) continue;
                n=n*((d.mirrored?-1.f:1.f)/area);
                // Sample along both edges so large floors don't turn into a sparse set of centroids.
                const int steps=std::clamp(int(std::ceil(std::max(length(e),length(f))*1.5f)),1,320);
                const float weight=area/(steps*(steps+1));
                for (int j=0;j<steps;++j) for (int k=0;k<steps-j;++k) {
                    float u=(j+.333333f)/steps,v=(k+.333333f)/steps;
                    const int slot=index(o+e*u+f*v);
                    if (slot<0) continue;
                    auto chart=[&](Vec2 Vertex::*field){
                        auto x=a.*field,y=b.*field,z=c.*field;
                        return Vec2{x.x*(1-u-v)+y.x*u+z.x*v,x.y*(1-u-v)+y.y*u+z.y*v};
                    };
                    const auto base=texel(scene.textures[m.texture],chart(&Vertex::uv));
                    if (base.w*m.baseColor.w<m.alphaCutoff) continue;
                    const auto mr=texel(scene.textures[m.metalRough],chart(&Vertex::metalUV),true);
                    auto& cell=cells[slot];
                    cell.n=cell.n+n*weight;
                    const auto color=rgb(a.color)*(1-u-v)+rgb(b.color)*u+rgb(c.color)*v;
                    cell.diffuse=cell.diffuse+mul(mul(rgb(m.baseColor),rgb(base)),color)*(weight*(1-m.metallic*mr.z));
                    cell.emission=cell.emission+mul(m.emission,rgb(texel(scene.textures[m.emissive],chart(&Vertex::emissiveUV))))*weight;
                    cell.weight+=weight;
                }
            }
        }
    }
    void light(const Lighting& l,std::span<const Vec3> lamps) {
        const auto az=l.azimuth*.017453293f,el=l.elevation*.017453293f;
        const Vec3 sun{std::cos(az)*std::cos(el),std::sin(el),std::sin(az)*std::cos(el)};
        for (size_t i=0;i<cells.size();++i) {
            auto& c=cells[i];
            if (c.weight<=0) continue;
            const Vec3 p{float(i%size)+.5f,float(i/size%size)+.5f,float(i/(size*size))+.5f};
            const Vec3 n=normalized(c.n);
            Vec3 incoming=l.skyColor*(l.sky*.18f*(.5f+.5f*n.y));
            float t=size*2;
            if (dot(n,sun)>0 && !trace(p+n,sun,t)) incoming=incoming+l.sunColor*(l.power*dot(n,sun));
            if (l.lamps>0) for (auto lamp:lamps) {
                const auto delta=lamp-origin-p*pitch;
                const float r=length(delta);
                if (r>=lampRange || r<.001f) continue;
                const auto dir=delta*(1/r);
                t=r/pitch-1;
                if (dot(dir,n)>0 && !trace(p+n,dir,t)) incoming=incoming+lampTint(l.lampKelvin)*(l.lamps*dot(dir,n)/(.05f+r*r));
            }
            c.radiance=(mul(c.diffuse,incoming)*.31831f+c.emission)*(1/c.weight);
        }
    }
};
void bakeField(ProbeField& field,const Scene& scene,const RenderSettings& settings) {
    const auto& bounds=settings.models.environmentBounds;
    Volume grid(bounds);
    grid.fill(scene,settings.models);
    using F=ProbeField;
    const Vec3 pad=Vec3{1,1,1}*grid.pitch, origin=bounds.low-pad;
    const auto span=bounds.high+pad-origin;
    const Vec3 step{span.x/(F::nx-1),span.y/(F::ny-1),span.z/(F::nz-1)};
    field.origin={origin.x,origin.y,origin.z,grid.pitch};
    field.step={step.x,step.y,step.z,0};
    for (int preset=0;preset<3;++preset) {
        grid.light(presets[preset],settings.lamps);
        for (int i=0;i<F::count;++i) {
            const Vec3 at{float(i%F::nx),float(i/F::nx%F::ny),float(i/(F::nx*F::ny))};
            const auto pos=(origin+mul(step,at)-grid.origin)*(1/grid.pitch);
            auto& probe=field.probes[preset*F::count+i];
            constexpr int rays=128;
            int counts[6]{};
            for (int j=0;j<rays;++j) {
                const float y=1-(2*j+1.f)/rays,r=std::sqrt(1-y*y),phi=j*2.39996323f;
                const Vec3 d{std::cos(phi)*r,y,std::sin(phi)*r};
                float distance=Volume::size*2;
                const auto* hit=grid.trace(pos,d,distance);
                const Vec3 color=hit?hit->radiance:Vec3{};
                int axis=std::abs(d.x)>std::abs(d.y)?(std::abs(d.x)>std::abs(d.z)?0:2):(std::abs(d.y)>std::abs(d.z)?1:2);
                int face=axis*2+((axis==0?d.x:axis==1?d.y:d.z)<0);
                auto& cone=probe.cones[face];
                ++counts[face];
                cone.x+=color.x; cone.y+=color.y; cone.z+=color.z; cone.w+=distance*grid.pitch;
                const float coeff[]{1,2*d.x,2*d.y,2*d.z};
                for (int k=0;k<4;++k) {
                    auto& v=probe.sh[k];
                    auto a=color*(coeff[k]/rays);
                    v.x+=a.x; v.y+=a.y; v.z+=a.z;
                }
            }
            for (int k=0;k<6;++k) {
                auto& v=probe.cones[k];
                float a=1.f/std::max(counts[k],1);
                v={v.x*a,v.y*a,v.z*a,v.w*a};
            }
        }
    }
}
}

bool probeCache(ProbeField& field,const Scene& scene,const RenderSettings& settings,bool bake) {
    if (settings.giCache.empty()) return false;
    if (!finite(settings.models.environmentBounds.low)) throw std::runtime_error("No environment geometry for GI");
    // Never key the bake on composition-wide offsets, test materials or placements.
    uint64_t key=14695981039346656037ull;
    auto add=[&](const auto& value){ key=hashBytes(std::as_bytes(std::span(&value,1)),key); };
    std::vector<uint64_t> meshes(scene.primitives.size());
    for (const auto& d:scene.draws) {
        if (!settings.models.forLayer(d.layer).tag.environment) continue;
        const auto& p=scene.primitives[d.primitive];
        const auto& m=p.material;
        auto& hash=meshes[d.primitive];
        if (!hash) hash=MeshView(scene.vertices,scene.indices,p).key();
        add(d.world); add(hash); add(p.indexCount);
        add(m.baseColor); add(m.emission); add(m.metallic); add(m.alphaCutoff); add(m.blend);
        for (auto i:{m.texture,m.metalRough,m.emissive}) {
            const auto& tex=scene.textures[i];
            add(tex.sourceKey); add(tex.wrapU); add(tex.wrapV);
        }
    }
    for (auto& lamp:settings.lamps) add(lamp);
    auto path=settings.giCache/("environment-v2-"+std::to_string(key)+".bin");
    auto data=std::as_writable_bytes(std::span(&field,1));
    if (!bake) {
        std::ifstream in(path,std::ios::binary);
        uint64_t check{};
        return in.read(reinterpret_cast<char*>(&check),sizeof(check)) && in.read(reinterpret_cast<char*>(data.data()),data.size()) &&
               in.peek()==EOF && check==hashBytes(data,key);
    }
    field={};
    bakeField(field,scene,settings);
    std::filesystem::create_directories(settings.giCache);
    std::ofstream out(path,std::ios::binary);
    const auto check=hashBytes(data,key);
    out.write(reinterpret_cast<const char*>(&check),sizeof(check));
    out.write(reinterpret_cast<const char*>(data.data()),data.size());
    out.close();
    if (!out) throw std::runtime_error("Cannot write "+path.string());
    return true;
}
