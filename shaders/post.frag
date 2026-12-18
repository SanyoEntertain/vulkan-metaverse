#version 450
#include "frame.glsl"
layout(location=0) in vec2 uv;
layout(binding=1) uniform sampler2D hdrMap;
layout(binding=2) uniform sampler2D bloom2;
layout(binding=3) uniform sampler2D bloom4;
layout(binding=4) uniform sampler2D bloom8;
layout(binding=5) uniform sampler2D bloom16;
layout(binding=6) uniform sampler2D bloom32;
layout(location=0) out vec4 outColor;

vec3 tone(vec3 x) {
    x = clamp(x*frame.eye.w,0.,256.);
    // Retain shadow detail at night without raising black or re-exposing the sky.
    vec3 toe = .03 + .11*frame.horizon.w/(1.+60.*x);
    return clamp((x*(2.51*x+toe))/(x*(2.43*x+.59)+.14),0.,1.);
}
vec3 sampleTone(vec2 st) { return tone(textureLod(hdrMap,st,0).rgb); }
float luma(vec3 rgb) { return dot(rgb,vec3(.299,.587,.114)); }
vec3 fxaa(vec3 center, vec2 px) {
    float nw = luma(sampleTone(uv+px*vec2(-1,-1)));
    float ne = luma(sampleTone(uv+px*vec2(1,-1)));
    float sw = luma(sampleTone(uv+px*vec2(-1,1)));
    float se = luma(sampleTone(uv+px*vec2(1,1)));
    float low = min(luma(center),min(min(nw,ne),min(sw,se)));
    float high = max(luma(center),max(max(nw,ne),max(sw,se)));
    if (high-low < max(.035,.12*high)) return center;
    vec2 edge = vec2(sw+se-nw-ne,nw+sw-ne-se);
    float scale = min(abs(edge.x),abs(edge.y))+max(.0078125,(nw+ne+sw+se)*.03125);
    vec2 stepUV = clamp(edge/scale,-8.,8.)*px;
    vec3 a = .5*(sampleTone(uv-stepUV/6.)+sampleTone(uv+stepUV/6.));
    vec3 b = a*.5+.25*(sampleTone(uv-stepUV*.5)+sampleTone(uv+stepUV*.5));
    return luma(b)<low || luma(b)>high ? a : b;
}
vec3 bloom() {
    return frame.postParams.z*(.30*textureLod(bloom2,uv,0).rgb + .24*textureLod(bloom4,uv,0).rgb +
        .19*textureLod(bloom8,uv,0).rgb + .15*textureLod(bloom16,uv,0).rgb + .12*textureLod(bloom32,uv,0).rgb);
}
void main() {
    vec2 px = 1./vec2(textureSize(hdrMap,0));
    vec3 hdr = max(texture(hdrMap,uv).rgb,vec3(0));
    vec3 color = clamp(hdr,0.,1.);
    if (channel() == 0) {
        vec3 center = tone(hdr);
        color = frame.postParams.w > 0 ? fxaa(center,px) : center;
        if (frame.postParams.z > 0) color += tone(hdr+bloom())-center;
    }
    if (frame.projection.z > 0) color = mix(1.055*pow(max(color,0.),vec3(1./2.4))-.055,12.92*color,lessThanEqual(color,vec3(.0031308)));
    outColor = vec4(color,1);
}
