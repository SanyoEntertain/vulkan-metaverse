#include "frame.glsl"
#ifdef SPLAT
layout(location=7) in vec2 disk;
layout(location=8) in vec3 barycentric;
#ifndef TRANSLUCENT
layout(binding=12) uniform sampler2D frontDepth;
#endif
#endif
layout(binding=1) uniform sampler2D baseMap;
layout(binding=2) uniform sampler2D normalMap;
layout(binding=3) uniform sampler2D metalMap;
layout(binding=4) uniform sampler2D emissionMap;
layout(binding=5) uniform sampler2D occlusionMap;
layout(binding=6) uniform sampler2D shadowMap;
layout(binding=7) uniform sampler2D skyLut;
layout(binding=8) uniform sampler2D skyDepth;
layout(binding=9) uniform sampler2D lampDepth;

layout(location=0) in vec3 world;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
layout(location=3) in vec4 color;
layout(location=4) in vec4 tangent;
layout(location=5) in vec4 normalMetalUV;
layout(location=6) in vec4 emissionOcclusionUV;
layout(location=0) out vec4 direct;
layout(location=1) out vec4 indirect;
layout(location=2) out vec4 normalOut;
layout(location=3) out vec4 diffuseOut;
#include "probes.glsl"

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
    if ((draw.flags & 65536u) != 0u) map.z = sqrt(max(0.,1.-dot(map.xy,map.xy))); // BC5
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

struct Light { vec4 centerRange, energyInner, directionOuter; };
layout(binding=10,std430) readonly buffer LightGrid { Light lights[16384]; uint refs[]; };

// Match lampMatrix(). Clamp the PCF footprint to this face, never a neighbor.
float lampVisibility(int index, vec3 ray, float farPlane) {
    vec3 a = abs(ray);
    float z = max(a.x,max(a.y,a.z));
    float nearPlane = frame.lampColor.w;
    if (frame.sunColor.w == 0 || z <= nearPlane) return 1.;
    int face;
    vec2 p;
    if (a.x == z) {
        face = ray.x > 0 ? 0 : 1;
        p = vec2(-sign(ray.x)*ray.z,-ray.y);
    } else if (a.y == z) {
        face = ray.y > 0 ? 2 : 3;
        p = vec2(ray.x,sign(ray.y)*ray.z);
    } else {
        face = ray.z > 0 ? 4 : 5;
        p = vec2(sign(ray.z)*ray.x,-ray.y);
    }
    int id = 6*index+face;
    int tile = textureSize(lampDepth,0).x/12;
    ivec2 origin = ivec2(id%12,id/12)*tile;
    vec2 texel = (.5*p/z+.5)*tile-.5;
    float depth = (1.-nearPlane/(z-.003))*farPlane/(farPlane-nearPlane);
    vec2 uv = (origin+clamp(texel,vec2(0),vec2(tile-1.001))+.5)/vec2(textureSize(lampDepth,0));
    vec4 lit = step(vec4(depth),textureGather(lampDepth,uv,0));
    vec2 f = fract(clamp(texel,vec2(0),vec2(tile-1.001)));
    return mix(mix(lit.w,lit.z,f.x),mix(lit.x,lit.y,f.x),f.y);
}

vec3 brdf(vec3 n, vec3 v, vec3 l, vec3 diffuse, vec3 f0, float a2, float nv, float nl) {
    vec3 h = safeUnit(v+l,n);
    vec3 F = f0+(1-f0)*pow5(1-clamp(dot(v,h),0,1));
    float nh = clamp(dot(n,h),0,1), d = nh*nh*(a2-1)+1;
    // Height-correlated Smith visibility includes 1/(4 NoL NoV).
    float G = .5/max(nl*sqrt(nv*nv*(1-a2)+a2)+nv*sqrt(nl*nl*(1-a2)+a2),1e-5);
    return nl*((1-F)*diffuse/PI + F*G*a2/(PI*d*d));
}

vec3 punctual(vec3 n, vec3 v, vec3 diffuse, vec3 f0, float a2, float nv) {
    uint start = 0, count = 0, globals = uint(frame.lampInfo.z);
    if (frame.lampInfo.w > 0) {
        uvec2 tile = uvec2(gl_FragCoord.xy/frame.screen.xy*vec2(48,27));
        uint slice = uint(clamp(dot(world-frame.eye.xyz,frame.viewForward.xyz)*1.6,0.,47.));
        uint cell = (slice*27+tile.y)*48+tile.x;
        start = refs[cell];
        count = refs[cell+1]-start;
    }
    vec3 sum = vec3(0);
    for (uint i=0; i<globals+count; ++i) {
        uint id = i < globals ? i : refs[start+i-globals];
        vec4 center = lights[id].centerRange;
        float r = center.w;
        vec3 delta = center.xyz-world;
        float d2 = max(dot(delta,delta),1e-6);
        if (r>0 && d2>=r*r) continue;
        vec4 axis = lights[id].directionOuter, energy = lights[id].energyInner;
        vec3 l = r<0 ? -axis.xyz : delta*inversesqrt(d2);
        float nl = dot(n,l);
        if (nl<=0) continue;
        float q = r>0 ? d2/(r*r) : 0;
        float att = r<0 ? 1 : (1-q*q)/d2;
        if (axis.w > -1) {
            float cone = clamp((dot(-l,axis.xyz)-axis.w)/max(energy.w-axis.w,1e-6),0.,1.);
            att *= cone*cone;
        }
        float width = a2;
        if (axis.w < -1) {
            int index = int(-axis.w-2);
            // The diffuser is shaded from within below, not by its own point proxy.
            if ((draw.flags & 192u) != 0u && index == int((draw.flags >> 8) & 255u)) continue;
            float ratio = d2/(d2+.015);
            float cap = mix(.065,1.,smoothstep(-.88,.05,l.y));
            att *= ratio*(1.-q*q)*cap*lampVisibility(index,-delta,r);
            width = min(1.,a2+.25*(1.-ratio));
        }
        sum += energy.rgb*att*brdf(n,v,l,diffuse,f0,width,nv,nl);
    }
    return min(sum,vec3(60000));
}

void main() {
    vec4 albedo = texture(baseMap,uv)*draw.baseColor*color;
    if (albedo.a < draw.factors.w) discard;
    float alpha = (draw.flags & 8u) != 0u ? albedo.a : 1;
#ifdef SPLAT
    float r2=dot(disk,disk);
    if (r2>1. || any(lessThan(barycentric,vec3(-1.e-5)))) discard;
#ifndef TRANSLUCENT
    float weight=exp(-4.5*r2);
    // The chart already bounds the footprint. Only allow depth roundoff,
    // not a pixel-wide slab that mixes parallel leaves and cloth folds.
    float z=texelFetch(frontDepth,ivec2(gl_FragCoord.xy),0).r;
    if (z>=1. || gl_FragCoord.z-z>draw.splatDepthTolerance) discard;
#endif
#endif
    vec3 base = albedo.rgb;
    vec3 geom = safeUnit(normal,vec3(0,1,0));
    vec3 n = surfaceNormal(geom) * (gl_FrontFacing ? 1 : -1);
    vec2 mr = texture(metalMap,normalMetalUV.zw).bg*draw.factors.xy;
    float metal = mr.x, rough = clamp(mr.y,.06,1);
    vec3 emission = texture(emissionMap,emissionOcclusionUV.xy).rgb * draw.emission.rgb;
    float ao = mix(1,texture(occlusionMap,emissionOcclusionUV.zw).r,draw.factors.z);
    vec3 v = safeUnit(frame.eye.xyz-world,n), l = frame.sun.xyz;
    float nl = max(dot(n,l),0), nv = clamp(dot(n,v),.0001,1.);
    if ((draw.flags & 192u) != 0u) {
        vec3 radiance = frame.lampColor.rgb*frame.lampInfo.y;
        if ((draw.flags & 64u) != 0u) {
            // Opaque frosted diffuser approximation: broaden the bulb's hot spot
            // across the panel and retain the reflected environment at grazing angles.
            vec3 delta = frame.lamps[(draw.flags >> 8) & 255u].xyz-world;
            float transmission = .96*(1.-pow5(1.-nv));
            emission = radiance*transmission*(.09+.024/(.012+dot(delta,delta)));
        } else emission = radiance*4.;
    }
    vec3 f0 = mix(vec3(.04),base,metal);
    float a = rough*rough, a2 = a*a;
    vec3 diffuse = base*(1-metal);
    float shadow = visibility();
    vec3 sun = brdf(n,v,l,diffuse,f0,a2,nv,nl);
    if ((draw.flags & 16u) != 0u) sun += .34*base*max(0,-dot(n,l))/PI;
    if ((draw.flags & 32u) != 0u) sun += .22*sqrt(base)*pow5(1-nv)*nl;
    sun *= frame.sunColor.rgb*frame.sun.w*shadow;
    if (frame.lampInfo.z+frame.lampInfo.w>0) sun += punctual(n,v,diffuse,f0,a2,nv);
    vec2 dfg = texture(skyLut,vec2(nv,(rough*62.+.5)/64.)).ba;
    vec3 sky = environment(n.y,63.) * diffuse * (1-f0);
    sky += environment(reflect(-v,n).y,rough*62.) * (f0*dfg.x+dfg.y);
    sky *= frame.ground.w * ao * skylight(n);
    vec3 bounce,localSpec;
    localLight(n,reflect(-v,n),rough,bounce,localSpec);
    bounce*=diffuse*(1.-f0)*ao;
    sky+=bounce+localSpec*(f0*dfg.x+dfg.y)*ao;
    normalOut=vec4(n,alpha);
    diffuseOut=vec4((draw.flags&1u)!=0u?vec3(0):diffuse*(1.-f0)*ao,alpha);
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
    if (debug==12) { direct.rgb=bounce; indirect.rgb=vec3(0); }
    if (debug==11) {
        direct.rgb=indirect.rgb=vec3(0);
#ifdef SPLAT
        direct.rgb=vec3(1);
#endif
    }
#if defined(SPLAT) && !defined(TRANSLUCENT)
    direct*=weight;
    indirect*=weight;
    normalOut*=weight;
    diffuseOut*=weight;
#endif
}
