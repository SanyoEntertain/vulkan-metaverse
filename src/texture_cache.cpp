#include "assets.hpp"
#include <bc7enc/bc7enc.h>

#include <bit>
#include <cstring>
#include <fstream>
#include <random>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;
using Words = std::vector<uint32_t>;
static_assert(std::endian::native == std::endian::little);

// Non-cryptographic content fingerprint for invalidation and accidental damage.
uint64_t fingerprint(std::span<const uint8_t> data) {
    uint64_t h = 14695981039346656037ull ^ data.size();
    while (data.size() >= 8) {
        uint64_t word;
        std::memcpy(&word,data.data(),8);
        h = (h^word)*1099511628211ull;
        h ^= h>>32;
        data = data.subspan(8);
    }
    for (auto byte : data) h = (h^byte)*1099511628211ull;
    return h;
}

fs::path filename(const fs::path& directory, uint64_t key) {
    return directory / (std::to_string(key)+".ktx2");
}

// A BC5 block is two independent BC4_UNORM endpoint palettes, R then G.
void encodeChannel(uint8_t* out, const color_rgba* pixels, int channel) {
    int lo = 255, hi = 0;
    for (int i=0; i<16; ++i) {
        int v = pixels[i].m_c[channel];
        lo = std::min(lo,v);
        hi = std::max(hi,v);
    }
    uint64_t bits = uint64_t(hi | (lo<<8));
    const int range = hi-lo;
    if (range) for (int i=0; i<16; ++i) {
        const int step = ((hi-pixels[i].m_c[channel])*7 + range/2)/range;
        const int index = step == 0 ? 0 : step == 7 ? 1 : step+1;
        bits |= uint64_t(index) << (16+3*i);
    }
    std::memcpy(out,&bits,8);
}

size_t levelSize(uint32_t w, uint32_t h) { return size_t((w+3)/4)*((h+3)/4)*16; }

Bytes compress(const Bytes& input, uint32_t w, uint32_t h, Texture::Role role) {
    if (input.size() != size_t(w)*h*4) throw std::runtime_error("Invalid mip dimensions");
    static const bool initialized = [] { bc7enc_compress_block_init(); return true; }();
    (void)initialized;
    bc7enc_compress_block_params params{};
    bc7enc_compress_block_params_init(&params);
    if (role == Texture::Role::data) bc7enc_compress_block_params_init_linear_weights(&params);
    Bytes output(levelSize(w,h));
    uint8_t* out = output.data();
    for (uint32_t y=0; y<h; y+=4) for (uint32_t x=0; x<w; x+=4, out+=16) {
        color_rgba pixels[16];
        for (unsigned j=0; j<4; ++j) {
            const auto* row = input.data()+4*(size_t(std::min(y+j,h-1))*w+x);
            if (x+4<=w) std::memcpy(pixels+j*4,row,16);
            else for (unsigned i=0; i<4; ++i) std::memcpy(pixels+j*4+i,row+4*std::min(i,w-x-1),4);
        }
        if (role == Texture::Role::normal) {
            encodeChannel(out,pixels,0);
            encodeChannel(out+8,pixels,1);
        } else bc7enc_compress_block(out,pixels,&params);
    }
    return output;
}

// Build the exact expected KTX2 layout from trusted source image dimensions.
// No file-supplied size or offset is ever used to allocate or seek.
struct Layout {
    Words header;
    size_t checksumStart{};
    uint64_t length{};
    unsigned levels{};
    explicit Layout(const Texture& t, uint64_t key, bool cutout) {
        const bool normal = t.role == Texture::Role::normal, srgb = t.role == Texture::Role::color;
        // VK_FORMAT_R8G8B8A8_SRGB, BC5_UNORM, BC7_SRGB or BC7_UNORM.
        const uint32_t format = cutout ? 43 : normal ? 141 : srgb ? 146 : 145;
        levels = std::bit_width(std::max(t.width,t.height));
        const uint32_t dfd = 80+24*levels, dfdSize = cutout ? 92 : normal ? 60 : 44;
        const uint32_t kvd = dfd+dfdSize, kvdSize = 40+8*levels;
        header = {0x58544bab,0xbb303220,0x0a1a0a0d,format,1,t.width,t.height,0,0,1,levels,0,
                  dfd,dfdSize,kvd,kvdSize,0,0,0,0};
        header.resize(dfd/4);
        // Khronos basic data format descriptor, BT.709 primaries. Preserve
        // alpha-tested coverage exactly; BC7 error can flip the discard test.
        header.insert(header.end(),{dfdSize,0,((dfdSize-4)<<16)|2u});
        if (cutout) {
            header.insert(header.end(),{0x20101,0,4,0});
            for (uint32_t channel : {0x00070000,0x01070008,0x02070010,0x1f070018})
                header.insert(header.end(),{channel,0,0,255});
        } else {
            header.insert(header.end(),{normal ? 0x10184u : srgb ? 0x20186u : 0x10186u,
                          0x303,16,0,normal ? 0x3f0000u : 0x7f0000u,0,0,UINT32_MAX});
            if (normal) header.insert(header.end(),{0x013f0040,0,0,UINT32_MAX});
        }
        // Sorted KTXwriter and vmcache key/value pairs. The latter contains
        // the source key followed by a checksum for each compressed level.
        header.insert(header.end(),{13,0x7758544b,0x65746972,0x6d760072,0,16+8*levels,
                                    0x61636d76,0x00656863,uint32_t(key),uint32_t(key>>32)});
        checksumStart = header.size();
        const uint32_t alignment = cutout ? 4 : 16;
        header.resize(((kvd+kvdSize+alignment-1)/alignment)*alignment/4);
        length = header.size()*4;
        for (unsigned level=levels; level-- > 0;) {
            const auto w = std::max(1u,t.width>>level), h = std::max(1u,t.height>>level);
            const uint64_t bytes = cutout ? uint64_t(w)*h*4 : levelSize(w,h);
            const uint64_t entry[] = {length,bytes,bytes};
            std::memcpy(header.data()+20+level*6,entry,sizeof(entry));
            length += bytes;
        }
    }
};
}

uint64_t textureKey(std::span<const uint8_t> image, Texture::Role role, float cutoff) {
    // Increment the recipe when filtering, alpha coverage or the encoder changes.
    const uint32_t recipe[] = {1,uint32_t(role),std::bit_cast<uint32_t>(cutoff)};
    const auto key = fingerprint(image) ^ fingerprint({reinterpret_cast<const uint8_t*>(recipe),sizeof(recipe)});
    return key ? key : 1;
}

bool readCooked(const fs::path& directory, uint64_t key, Texture& t, uint32_t maxSize, bool cutout) {
    if (!maxSize || !t.width || !t.height) return false;
    std::ifstream file(filename(directory,key),std::ios::binary|std::ios::ate);
    if (!file) return false;
    const Layout expected(t,key,cutout);
    if (file.tellg() != std::streamoff(expected.length)) return false;
    file.seekg(0);
    Words actual(expected.header.size());
    if (!file.read(reinterpret_cast<char*>(actual.data()),actual.size()*4)) return false;
    if (!std::equal(expected.header.begin(),expected.header.begin()+expected.checksumStart,actual.begin())) return false;
    uint32_t first = 0;
    while ((std::max(t.width,t.height)>>first)>maxSize) ++first;
    const auto end = t.useMips ? expected.levels : first+1;
    std::vector<Bytes> levels(end-first);
    // The smallest mip comes first on disk. Reading just the desired levels
    // avoids touching any 4K payload when running at 2K or below.
    for (unsigned level=expected.levels; level-- > first;) {
        const auto w = std::max(1u,t.width>>level), h = std::max(1u,t.height>>level);
        const auto bytes = cutout ? size_t(w)*h*4 : levelSize(w,h);
        if (level>=end) { file.seekg(bytes,std::ios::cur); continue; }
        auto& data = levels[level-first];
        data.resize(bytes);
        if (!file.read(reinterpret_cast<char*>(data.data()),bytes)) return false;
        uint64_t checksum;
        std::memcpy(&checksum,actual.data()+expected.checksumStart+level*2,8);
        if (fingerprint(data)!=checksum) return false;
    }
    t.width = std::max(1u,t.width>>first);
    t.height = std::max(1u,t.height>>first);
    t.cacheKey = key;
    t.encoding = cutout ? Texture::Encoding::rgba8 : t.role == Texture::Role::normal ? Texture::Encoding::bc5 : Texture::Encoding::bc7;
    t.rgba = std::move(levels.front());
    levels.erase(levels.begin());
    t.mips = std::move(levels);
    return true;
}

void writeCooked(const fs::path& directory, uint64_t key, const Texture& t, bool cutout) {
    Layout layout(t,key,cutout);
    if (layout.levels != 1+t.mips.size()) throw std::runtime_error("Cooking needs a full mip chain");
    fs::create_directories(directory);
    const auto dest = filename(directory,key);
    const auto temp = dest.string()+"."+std::to_string(std::random_device{}())+".tmp";
    try {
        std::ofstream file;
        file.exceptions(std::ios::badbit|std::ios::failbit);
        file.open(temp,std::ios::binary|std::ios::trunc);
        file.seekp(layout.header.size()*4);
        for (unsigned level=layout.levels; level-- > 0;) {
            const auto& image = level ? t.mips[level-1] : t.rgba;
            Bytes compressed;
            if (!cutout) compressed = compress(image,std::max(1u,t.width>>level),std::max(1u,t.height>>level),t.role);
            const auto& data = cutout ? image : compressed;
            const auto checksum = fingerprint(data);
            std::memcpy(layout.header.data()+layout.checksumStart+level*2,&checksum,8);
            file.write(reinterpret_cast<const char*>(data.data()),data.size());
        }
        file.seekp(0);
        file.write(reinterpret_cast<const char*>(layout.header.data()),layout.header.size()*4);
        file.close();
        fs::rename(temp,dest);
    } catch (...) {
        std::error_code ignored;
        fs::remove(temp,ignored);
        throw;
    }
}
