#version 450
#include "frame.glsl"
layout(location=0) in vec3 position;
layout(location=2) in vec2 uv;
layout(location=3) in vec4 color;
layout(location=0) out vec3 uvAlpha;
void main() {
    uint view = draw.flags >> 8;
    vec4 p = draw.model * vec4(position,1);
    gl_Position = view == 0u ? frame.lightProjection*p : frame.skyProjection[view-1u]*p;
    uvAlpha = vec3(uv,color.a*draw.baseColor.a);
}
