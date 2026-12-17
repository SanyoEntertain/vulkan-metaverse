layout(set=0,binding=0,std140) uniform Frame {
    mat4 viewProjection, lightProjection;
    vec4 eye, viewRight, viewUp, viewForward;
    vec4 sun, sunColor, sky, ground, effects, projection;
    mat4 skyProjection[5];
    vec4 lampInfo, lamps[24];
} frame;

layout(push_constant) uniform Draw {
    mat4 model;
    vec4 baseColor;
    vec4 emission; // w: normal strength
    vec4 factors;  // metallic, roughness, occlusion strength, alpha cutoff
    uint flags;
} draw;

const float PI = 3.14159265;
int channel() { return int(frame.viewForward.w); }
vec3 horizon() { return mix(frame.sky.rgb, vec3(dot(frame.sky.rgb,vec3(.3,.6,.1))), .65)*1.5; }
vec3 safeUnit(vec3 v, vec3 fallback) {
    float m = max(abs(v.x),max(abs(v.y),abs(v.z)));
    return m > 1e-12 ? normalize(v/m) : fallback;
}
