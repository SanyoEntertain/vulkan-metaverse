#version 450

layout(set = 0, binding = 1) uniform sampler2D baseColorTexture;
layout(push_constant) uniform Draw { mat4 model; vec4 baseColor; uint flags; float alphaCutoff; } draw;

layout(location = 0) in vec3 normal;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec4 color;
layout(location = 0) out vec4 outColor;

vec3 linearToSrgb(vec3 value) {
    value = clamp(value, 0.0, 1.0);
    return mix(1.055 * pow(value, vec3(1.0 / 2.4)) - 0.055, 12.92 * value,
               lessThanEqual(value, vec3(0.0031308)));
}

void main() {
    vec4 sampleColor = draw.baseColor * color * texture(baseColorTexture, uv);
    if (draw.alphaCutoff >= 0.0 && sampleColor.a < draw.alphaCutoff) discard;
    vec3 base = sampleColor.rgb;
    if ((draw.flags & 1u) == 0u) {
        float normalScale = max(abs(normal.x), max(abs(normal.y), abs(normal.z)));
        vec3 n = normalScale > 0.0 ? normalize(normal / normalScale) : vec3(0.0, 1.0, 0.0);
        if (!gl_FrontFacing) n = -n;
        vec3 light = normalize(vec3(0.4, 0.8, 0.65));
        base *= 0.42 + 0.58 * max(dot(n, light), 0.0);
    }
    if ((draw.flags & 2u) != 0u) base = linearToSrgb(base);
    outColor = vec4(base, 1.0);
}
