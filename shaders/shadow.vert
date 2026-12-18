#version 450
#include "frame.glsl"
layout(location=0) in vec3 position;
layout(location=2) in vec2 uv;
layout(location=3) in vec4 color;
layout(location=0) out vec3 uvAlpha;
void main() {
    // Shadow draws supply the complete light-space transform.
    gl_Position = draw.model * vec4(position,1);
    uvAlpha = vec3(uv,color.a*draw.baseColor.a);
}
