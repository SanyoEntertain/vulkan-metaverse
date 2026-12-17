#version 450
#include "frame.glsl"
layout(location=0) in vec3 uvAlpha;
layout(binding=1) uniform sampler2D baseMap;
void main() {
    if (draw.factors.w >= 0 && texture(baseMap,uvAlpha.xy).a * uvAlpha.z < draw.factors.w) discard;
}
