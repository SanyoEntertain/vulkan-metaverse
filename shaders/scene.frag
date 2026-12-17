#version 450
#include "frame.glsl"
layout(binding=1) uniform sampler2D baseMap;
layout(binding=2) uniform sampler2D normalMap;
layout(binding=3) uniform sampler2D metalMap;
layout(binding=4) uniform sampler2D emissionMap;
layout(binding=5) uniform sampler2D occlusionMap;
layout(binding=6) uniform sampler2D shadowMap;
layout(binding=7) uniform sampler2D skyLut;
layout(binding=8) uniform sampler2D skyDepth;

layout(location=0) in vec3 world;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
layout(location=3) in vec4 color;
layout(location=4) in vec4 tangent;
layout(location=5) in vec4 normalMetalUV;
layout(location=6) in vec4 emissionOcclusionUV;
layout(location=0) out vec4 direct;
layout(location=1) out vec4 indirect;

vec3 surfaceNormal(vec3 n) {
    if ((draw.flags & 2u) == 0u) return n;
    vec2 st = normalMetalUV.xy;
    vec3 t = tangent.xyz;
    float handed = tangent.w;
    if (abs(handed) < .5) {
        vec2 a = dFdx(st), b = dFdy(st);
        vec3 dx = dFdx(world), dy = dFdy(world);
        float det = a.x*b.y-a.y*b.x;
        t = (dx*b.y-dy*a.y)*sign(det);
        handed = sign(det*dot(cross(dx,dy),n));
    }
    t = safeUnit(t-n*dot(n,t),vec3(0));
    vec3 map = texture(normalMap,st).xyz*2-1;
    map.xy *= draw.emission.w;
    return safeUnit(mat3(t,cross(n,t)*handed,n)*map,n);
}

// Tent-filtered depth comparisons, also valid on devices without linear depth filtering.
float visibility() {
    if (frame.sunColor.w == 0) return 1;
    vec3 p = (frame.lightProjection*vec4(world,1)).xyz;
    vec2 dim = vec2(textureSize(shadowMap,0));
    vec2 texel = (p.xy*.5+.5)*dim-.5;
    vec2 center = floor(texel+.5);
    float sum = 0, weight = 0;
    for (int y=-1; y<=1; y++) for (int x=-1; x<=1; x++) {
        vec2 q = center+vec2(x,y);
        vec2 tent = 1.5-abs(q-texel);
        float w = tent.x*tent.y;
        sum += w * step(p.z-.000035, textureLod(shadowMap,(q+.5)/dim,0).r);
        weight += w;
    }
    return sum/weight;
}

vec3 environment(float elevation, float row) {
    vec2 coeff = texture(skyLut,vec2(.5*elevation+.5,(row+.5)/64.)).rg;
    return frame.sky.w * (mix(frame.ground.rgb,horizon(),coeff.x) + (frame.sky.rgb-horizon())*coeff.y);
}
// Static directional sky visibility, not a multi-bounce GI solution. Keep a
// warm residual in covered areas rather than tinting every corridor sky blue.
vec3 skylight(vec3 n) {
    if (frame.projection.w == 0) return vec3(1);
    float open = 0, sum = 0;
    for (int i=0; i<5; ++i) {
        mat4 m = frame.skyProjection[i];
        vec3 p = (m*vec4(world,1)).xyz;
        vec3 dir = -normalize(vec3(m[0].z,m[1].z,m[2].z));
        float weight = .2 + max(dot(dir,n),0.);
        vec2 cell = vec2(i%3,i/3);
        vec2 at = (cell + p.xy*.5 + .5)/vec2(3,2);
        vec4 depths = textureGather(skyDepth,at,0);
        open += weight*dot(step(vec4(p.z-.00045),depths),vec4(.25));
        sum += weight;
    }
    return mix(vec3(.58,.53,.50),vec3(1.08),smoothstep(0.,.82,open/sum));
}
float pow5(float x) { return x*x*x*x*x; }

void main() {
    vec4 albedo = texture(baseMap,uv)*draw.baseColor*color;
    if (albedo.a < draw.factors.w) discard;
    float alpha = (draw.flags & 8u) != 0u ? albedo.a : 1;
    vec3 base = albedo.rgb;
    vec3 geom = safeUnit(normal,vec3(0,1,0));
    vec3 n = surfaceNormal(geom) * (gl_FrontFacing ? 1 : -1);
    vec2 mr = texture(metalMap,normalMetalUV.zw).bg*draw.factors.xy;
    float metal = mr.x, rough = clamp(mr.y,.06,1);
    vec3 emission = texture(emissionMap,emissionOcclusionUV.xy).rgb * draw.emission.rgb;
    float ao = mix(1,texture(occlusionMap,emissionOcclusionUV.zw).r,draw.factors.z);
    vec3 v = safeUnit(frame.eye.xyz-world,n), l = frame.sun.xyz, h = safeUnit(l+v,n);
    float nl = max(dot(n,l),0), nv = max(dot(n,v),.0001), nh = max(dot(n,h),0);
    vec3 f0 = mix(vec3(.04),base,metal);
    vec3 F = f0 + (1-f0)*pow5(1-clamp(dot(v,h),0,1));
    float a = rough*rough, a2 = a*a;
    float d = nh*nh*(a2-1)+1;
    float D = a2/(PI*d*d);
    // Height-correlated Smith visibility includes the 1/(4 NoL NoV) denominator.
    float G = .5/max(nl*sqrt(nv*nv*(1-a2)+a2)+nv*sqrt(nl*nl*(1-a2)+a2),1e-5);
    vec3 diffuse = base*(1-metal);
    float shadow = visibility();
    vec3 sun = ((1-F)*diffuse/PI + D*G*F)*nl;
    if ((draw.flags & 16u) != 0u) sun += .34*base*max(0,-dot(n,l))/PI;
    if ((draw.flags & 32u) != 0u) sun += .22*sqrt(base)*pow5(1-nv)*nl;
    sun *= frame.sunColor.rgb*frame.sun.w*shadow;
    // Small, unshadowed fill lights at the Sponza preset's zero-intensity markers.
    float lamps = 0;
    for (int i = 0; i < int(frame.lampInfo.x); ++i) {
        vec3 delta = frame.lamps[i].xyz-world;
        float d2 = max(dot(delta,delta),.04);
        float falloff = max(1.-d2*d2/625.,0.);
        lamps += max(dot(delta,n),0.)*inversesqrt(d2)*falloff/d2;
    }
    sun += lamps*frame.lampInfo.y*vec3(1,.46,.14)*diffuse/PI;
    vec2 dfg = texture(skyLut,vec2(nv,(rough*62.+.5)/64.)).ba;
    vec3 sky = environment(n.y,63.) * diffuse * (1-f0);
    sky += environment(reflect(-v,n).y,rough*62.) * (f0*dfg.x+dfg.y);
    sky *= frame.ground.w * ao * skylight(n);
    direct = vec4(sun+emission,alpha);
    indirect = vec4(sky,alpha);
    if ((draw.flags & 1u) != 0u) { direct.rgb = base; indirect.rgb = vec3(0); }
    int debug = channel();
    if (debug >= 1 && debug <= 6) {
        if (debug == 1) direct.rgb = base;
        if (debug == 2) direct.rgb = n*.5+.5;
        if (debug == 3) direct.rgb = vec3(mr.y);
        if (debug == 4) direct.rgb = vec3(metal);
        if (debug == 5) direct.rgb = emission;
        if (debug == 6) direct.rgb = vec3(shadow);
        indirect.rgb = vec3(0);
    }
}
