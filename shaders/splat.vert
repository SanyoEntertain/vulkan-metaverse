#version 450
#define SPLAT
#include "frame.glsl"

layout(location=0) in uvec3 face;
layout(location=1) in uvec4 cell; // i, j, subdivisions, inverted
layout(binding=13,std430) readonly buffer Source { uvec4 blocks[]; };
layout(location=7) out vec2 disk;
layout(location=8) out vec3 barycentric;

struct Vertex {
    vec3 position, normal;
    vec4 color, tangent;
    vec2 uv;
    vec4 normalMetal, emissionOcclusion;
};

// Match the A2B10G10R10_SNORM vertex fetch used by the polygon pipeline.
vec4 direction(uint bits) {
    int x=int(bits);
    return vec4(ivec4(x<<22,x<<12,x<<2,x) >> ivec4(22,22,22,30)) / vec4(511,511,511,1);
}

Vertex readVertex(uint index) {
    uint k=draw.splatBase+index*draw.splatStride;
    vec4 p=uintBitsToFloat(blocks[k]);
    uvec4 q=blocks[k+1];
    if (draw.splatStride==2) {
        vec2 uv=vec2(p.w,uintBitsToFloat(q.x));
        return Vertex(p.xyz,direction(q.z).xyz,unpackUnorm4x8(q.y),direction(q.w),uv,uv.xyxy,uv.xyxy);
    }
    vec4 n=uintBitsToFloat(q);
    return Vertex(p.xyz,vec3(p.w,n.xy),uintBitsToFloat(blocks[k+2]),uintBitsToFloat(blocks[k+3]),
                  n.zw,uintBitsToFloat(blocks[k+4]),uintBitsToFloat(blocks[k+5]));
}

Vertex sampleSplat() {
    const vec2 quad[4]=vec2[](vec2(-1,-1),vec2(1,-1),vec2(-1,1),vec2(1,1));
    disk=quad[gl_VertexIndex];
    // Map a circular Gaussian from an equilateral reference cell into its
    // actual tangent plane. The small overlap margin covers cell corners.
    vec2 center=vec2(cell.xy)+(cell.w==0u ? 1./3. : 2./3.);
    vec2 delta=-disk.x/3.+vec2(1,-1)*(disk.y/sqrt(3.));
    vec2 bc=(center+delta*(1.04*frame.screen.z))/float(cell.z);
    barycentric=vec3(1.-bc.x-bc.y,bc);
    // BLEND writes directly, without the opaque normalization pass. Give
    // each cell its own domain so overlapping lobes don't multiply opacity.
    if ((draw.flags & 8u)!=0u) {
        vec2 local=bc*float(cell.z)-vec2(cell.xy);
        if (cell.w!=0u) local=1.-local;
        barycentric=vec3(1.-local.x-local.y,local);
    }
    Vertex a=readVertex(face.x), b=readVertex(face.y), c=readVertex(face.z);
    // Use the same affine differential for position and all five UV charts.
    // Evaluate as differences to keep small splats stable far from the origin.
    #define AT(field) (a.field+(b.field-a.field)*bc.x+(c.field-a.field)*bc.y)
    return Vertex(AT(position),AT(normal),AT(color),AT(tangent),AT(uv),AT(normalMetal),AT(emissionOcclusion));
    #undef AT
}
#include "surface.glsl"
