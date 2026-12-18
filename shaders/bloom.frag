#version 450
#include "frame.glsl"
layout(location=0) in vec2 uv;
layout(binding=1) uniform sampler2D source;
layout(location=0) out vec4 result;

vec3 tap(vec2 st, bool extract) {
    vec3 c = textureLod(source,st,0).rgb;
    if (!extract) return c;
    // Soft knee in exposed HDR. Keep the ratios between color channels and
    // cap isolated highlights before they can pollute the coarser levels.
    float peak = max(max(c.r,c.g),c.b)*frame.eye.w;
    float knee = clamp(peak-.5,0.,1.);
    float excess = max(peak-1.,.5*knee*knee);
    return c*(min(excess,12.)/max(peak,1e-5));
}

void main() {
    ivec2 size = textureSize(source,0);
    bool extract = all(equal(size,ivec2(frame.screen.xy)));
    vec2 px = 1./vec2(size);
    vec3 c = 4.*tap(uv,extract);
    c += tap(uv+px,extract)+tap(uv-px,extract);
    c += tap(uv+vec2(px.x,-px.y),extract)+tap(uv+vec2(-px.x,px.y),extract);
    result = vec4(c*.125,1);
}
