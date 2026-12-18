#version 450
layout(binding=1) uniform sampler2D directMap;
layout(binding=2) uniform sampler2D indirectMap;
layout(binding=3) uniform sampler2D normalMap;
layout(binding=4) uniform sampler2D diffuseMap;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 direct;
layout(location=1) out vec4 indirect;
layout(location=2) out vec4 normal;
layout(location=3) out vec4 diffuse;
void main() {
    vec4 d=texture(directMap,uv);
    if (d.w<=0.) discard;
    direct=vec4(d.rgb/d.w,1);
    indirect=vec4(texture(indirectMap,uv).rgb/d.w,1);
    normal=vec4(texture(normalMap,uv).rgb/d.w,1);
    diffuse=vec4(texture(diffuseMap,uv).rgb/d.w,1);
}
