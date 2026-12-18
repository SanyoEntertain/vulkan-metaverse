#ifndef SPLAT
#include "frame.glsl"
layout(location=0) in vec3 inPosition;
layout(location=1) in vec3 inNormal;
layout(location=2) in vec2 inUV;
layout(location=3) in vec4 inColor;
layout(location=4) in vec4 inTangent;
layout(location=5) in vec2 inNormalUV;
layout(location=6) in vec2 inMetalUV;
layout(location=7) in vec2 inEmissiveUV;
layout(location=8) in vec2 inOcclusionUV;
#endif

layout(location=0) out vec3 world;
layout(location=1) out vec3 normal;
layout(location=2) out vec2 uv;
layout(location=3) out vec4 color;
layout(location=4) out vec4 tangent;
layout(location=5) out vec4 normalMetalUV;
layout(location=6) out vec4 emissionOcclusionUV;

void main() {
#ifdef SPLAT
    Vertex s=sampleSplat();
    vec3 inPosition=s.position, inNormal=s.normal;
    vec4 inTangent=s.tangent;
    uv=s.uv;
    color=s.color;
    normalMetalUV=s.normalMetal;
    emissionOcclusionUV=s.emissionOcclusion;
#else
    uv = inUV;
    color = inColor;
    normalMetalUV = vec4(inNormalUV,inMetalUV);
    emissionOcclusionUV = vec4(inEmissiveUV,inOcclusionUV);
#endif
    world = (draw.model * vec4(inPosition,1)).xyz;
    gl_Position = frame.viewProjection * vec4(world,1);
    mat3 m = mat3(draw.model);
    float signDet = (draw.flags & 4u) != 0u ? -1 : 1;
    mat3 cofactors = mat3(cross(m[1],m[2]), cross(m[2],m[0]), cross(m[0],m[1]));
    normal = cofactors * inNormal * signDet;
    tangent = vec4(m*inTangent.xyz, inTangent.w*signDet);
}
