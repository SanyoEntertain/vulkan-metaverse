#version 450
#include "frame.glsl"
layout(location=0) in vec2 uv;
layout(binding=1) uniform sampler2D directMap;
layout(binding=2) uniform sampler2D normalMap;
layout(binding=3) uniform sampler2D depthMap;
layout(binding=4) uniform sampler2D historyMap;
layout(location=0) out vec4 result;
float depth(vec2 st) {
    return -frame.projection.y/max(-textureLod(depthMap,st,0).r-frame.projection.x,1.e-7);
}
vec3 position(vec2 st,float z) {
    vec2 a=(2.*st-1.)*vec2(frame.viewRight.w,frame.viewUp.w);
    return frame.eye.xyz+z*(frame.viewForward.xyz+frame.viewRight.xyz*a.x+frame.viewUp.xyz*a.y);
}
void main() {
    if (texture(depthMap,uv).r>=1.) { result=vec4(0); return; }
    float z=depth(uv);
    vec3 p=position(uv,z);
    vec3 n=safeUnit(texture(normalMap,uv).xyz,vec3(0));
    float radius=max(.1,frame.postParams.x*2.);
    float pixels=clamp(radius*frame.screen.y/(2.*abs(frame.viewUp.w)*z),4.,96.);
    vec3 sum=vec3(0);
    float rotation=6.283185*fract(52.982*fract(dot(gl_FragCoord.xy,vec2(.06711,.00584))));
    for (int i=0;i<16;++i) {
        float phi=rotation+float(i)*2.399963;
        float t=(float(i)+.5)/16.;
        vec2 st=uv+vec2(cos(phi),sin(phi))*(2.+pixels*t*t)/frame.screen.xy;
        if (any(notEqual(clamp(st,0.,1.),st)) || textureLod(depthMap,st,0).r>=1.) continue;
        vec3 delta=position(st,depth(st))-p;
        float d=length(delta);
        vec3 l=delta/max(1.e-5,d);
        vec3 other=textureLod(normalMap,st,0).xyz;
        float weight=max(0.,dot(n,l)-.025)*max(0.,-dot(other,l))*(1.-smoothstep(.05*radius,radius,d));
        sum+=min(textureLod(directMap,st,0).rgb,vec3(8.))*weight;
    }
    sum*=.25;
    vec4 old=frame.previous*vec4(p,1);
    if (frame.screen.w>0. && old.w>0.) {
        vec2 st=old.xy/old.w*.5+.5;
        vec4 h=textureLod(historyMap,st,0);
        if (all(equal(st,clamp(st,0.,1.))) && abs(h.w-old.w)<.012*old.w)
            sum=mix(sum,clamp(h.rgb,sum*.25,sum*2.+.025),.75);
    }
    result=vec4(sum,min(z,65000.));
}
