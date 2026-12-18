layout(set=0,binding=0,std140) uniform Frame {
    mat4 viewProjection, lightProjection;
    vec4 eye, viewRight, viewUp, viewForward;
    vec4 sun, sunColor, sky, ground, postParams, projection;
    mat4 skyProjection[5];
    vec4 lampInfo, lamps[24], lampColor, horizon;
    vec4 screen; // xy resolution, z splat scale, w history valid
    vec4 gi; // probe strength, reflection strength, SSGI strength, preset
    mat4 previous;
} frame;

layout(push_constant) uniform Draw {
    mat4 model;
    vec4 baseColor;
    vec4 emission; // w: normal strength
    vec4 factors;  // metallic, roughness, occlusion strength, alpha cutoff
    uint flags;
    uint splatBase, splatStride;
    float splatDepthTolerance;
} draw;

const float PI = 3.14159265;
int channel() { return int(frame.viewForward.w); }
vec3 horizon() { return frame.horizon.rgb; }
vec3 safeUnit(vec3 v, vec3 fallback) {
    float m = max(abs(v.x),max(abs(v.y),abs(v.z)));
    return m > 1e-12 ? normalize(v/m) : fallback;
}
