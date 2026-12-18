#version 450
#include "frame.glsl"
layout(binding=1) uniform sampler2D baseMap;
layout(location=2) in vec2 uv;
layout(location=3) in vec4 color;
layout(location=7) in vec2 disk;
layout(location=8) in vec3 barycentric;
void main() {
    float alpha=texture(baseMap,uv).a*draw.baseColor.a*color.a;
    if (dot(disk,disk)>1. || any(lessThan(barycentric,vec3(-1.e-5))) || alpha<draw.factors.w) discard;
}
