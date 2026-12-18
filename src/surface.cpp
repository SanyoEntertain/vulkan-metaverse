#include "surface.hpp"
#include <fstream>
#include <stdexcept>

uint64_t hashBytes(std::span<const std::byte> bytes, uint64_t seed) {
    for (auto b : bytes) seed = (seed ^ uint8_t(b)) * 1099511628211ull;
    return seed;
}
MeshView::MeshView(std::span<const Vertex> vs,std::span<const uint32_t> is,const Primitive& p)
    : vertices(vs.subspan(p.vertexOffset)), indices(is.subspan(p.firstIndex,p.indexCount)) {
    if (!indices.empty()) vertices = vertices.first(size_t(*std::ranges::max_element(indices))+1);
}
uint64_t MeshView::key() const {
    return hashBytes(std::as_bytes(vertices),hashBytes(std::as_bytes(indices)));
}

namespace {
uint64_t checksum(const Surface& surface,uint64_t key) {
    return hashBytes(std::as_bytes(std::span(surface.samples)),
                     hashBytes(std::as_bytes(std::span(surface.counts)),key));
}

// Split the reference triangle into n² equal cells. Every cell's three
// corners are on its circumellipse, so at scale 1 even the tips are covered.
void appendCells(std::vector<Splat>& samples,const uint32_t* face,uint8_t n) {
    for (uint8_t j=0;j<n;++j) for (uint8_t i=0;i+j<n;++i) {
        samples.push_back({face[0],face[1],face[2],i,j,n,0});
        if (i+j+1<n) samples.push_back({face[0],face[1],face[2],i,j,n,1});
    }
}
}

Surface surface(MeshView mesh,const std::filesystem::path& directory,bool cook) {
    const size_t faces=mesh.indices.size()/3;
    const auto high=uint32_t(std::clamp(96.*std::sqrt(double(faces)),2048.,65536.));
    const std::array budgets{high,high/4,high/16};
    const auto key=directory.empty()?0:mesh.key();
    const auto file=directory/("surface-v2-"+std::to_string(key)+".bin");
    if (!directory.empty() && !cook) {
        std::ifstream in(file,std::ios::binary);
        Surface cached;
        uint64_t expected{};
        if (in.read(reinterpret_cast<char*>(&expected),sizeof(expected)) &&
            in.read(reinterpret_cast<char*>(cached.counts.data()),sizeof(cached.counts))) {
            size_t total=0;
            bool valid=true;
            for (size_t i=0;i<budgets.size();++i) {
                valid &= cached.counts[i]<=faces+budgets[i];
                total+=cached.counts[i];
            }
            if (valid) {
                cached.samples.resize(total);
                auto bytes=std::as_writable_bytes(std::span(cached.samples));
                if (in.read(reinterpret_cast<char*>(bytes.data()),bytes.size()) && in.peek()==EOF &&
                    expected==checksum(cached,key) && std::ranges::all_of(cached.samples,[&](const Splat& s){
                        return std::max({s.a,s.b,s.c})<mesh.vertices.size() && s.inverted<=1 && s.i+s.j+s.inverted<s.divisions;
                    })) {
                    cached.cached=true;
                    return cached;
                }
            }
        }
    }

    std::vector<float> area(faces);
    double sum=0;
    for (size_t t=0;t<faces;++t) {
        const auto a=mesh.at(3*t).position;
        const float w=length(cross(mesh.at(3*t+1).position-a,mesh.at(3*t+2).position-a));
        if (w>0 && std::isfinite(w)) sum+=area[t]=w;
    }
    if (!(sum>0)) return {};
    Surface out;
    out.samples.reserve(3*faces+high+high/4+high/16);
    for (size_t level=0;level<budgets.size();++level) {
        const auto start=out.samples.size();
        const double density=budgets[level]/sum;
        for (size_t t=0;t<faces;++t) if (area[t]>0) {
            // A density budget controls refinement, never whether a thin leaf,
            // disconnected island or small fold is represented at all.
            const auto n=uint8_t(std::clamp(std::sqrt(area[t]*density),1.,255.));
            appendCells(out.samples,mesh.indices.data()+3*t,n);
        }
        out.counts[level]=uint32_t(out.samples.size()-start);
    }
    if (cook) {
        std::filesystem::create_directories(directory);
        std::ofstream stream(file,std::ios::binary);
        auto bytes=std::as_bytes(std::span(out.samples));
        auto hash=checksum(out,key);
        stream.write(reinterpret_cast<const char*>(&hash),sizeof(hash));
        stream.write(reinterpret_cast<const char*>(out.counts.data()),sizeof(out.counts));
        stream.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
        stream.close();
        if (!stream) throw std::runtime_error("Cannot write "+file.string());
    }
    return out;
}
