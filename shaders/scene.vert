#version 450

layout(set = 0, binding = 0) uniform Frame { mat4 viewProjection; } frame;
layout(push_constant) uniform Draw { mat4 model; vec4 baseColor; uint flags; float alphaCutoff; } draw;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inColor;

layout(location = 0) out vec3 normal;
layout(location = 1) out vec2 uv;
layout(location = 2) out vec4 color;

void main() {
    gl_Position = frame.viewProjection * draw.model * vec4(inPosition, 1.0);
    // Cofactors give the inverse transpose up to a scale, without dividing by a
    // possibly zero determinant. A mirrored transform also reverses that scale.
    mat3 m = mat3(draw.model);
    mat3 cofactors = mat3(cross(m[1], m[2]), cross(m[2], m[0]), cross(m[0], m[1]));
    normal = cofactors * inNormal * ((draw.flags & 4u) != 0u ? -1.0 : 1.0);
    uv = inUV;
    color = inColor;
}
