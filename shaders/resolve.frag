#version 450
#include "frame.glsl"
layout(location=0) in vec2 uv;
layout(binding=1) uniform sampler2D directMap;
layout(binding=2) uniform sampler2D indirectMap;
layout(binding=3) uniform sampler2D depthMap;
layout(binding=4) uniform sampler2D bounceMap;
layout(binding=5) uniform sampler2D diffuseMap;
layout(location=0) out vec4 result;

vec3 ray(vec2 st) {
    return vec3((2*st-1)*vec2(frame.viewRight.w,frame.viewUp.w),1);
}
vec3 position(vec2 st) {
    float z = textureLod(depthMap, st, 0).r;
    float distanceZ = -frame.projection.y / max(-z-frame.projection.x, 1.e-7);
    return ray(st)*distanceZ;
}
vec3 skyColor() {
    vec3 r = ray(uv);
    vec3 dir = normalize(frame.viewForward.xyz + r.x*frame.viewRight.xyz + r.y*frame.viewUp.xyz);
    float mu = clamp(dot(dir,frame.sun.xyz),0.,1.);
    float height = sqrt(max(dir.y,0));
    vec3 sky = mix(horizon(),frame.sky.rgb,height)*frame.sky.w;
    vec3 source = frame.sunColor.rgb*frame.sun.w;
    if (frame.horizon.w > 0.) {
        // A small lunar disk with a faint aureole, no daytime solar glare.
        return sky + source*(.032*pow(mu,160.)+3.*smoothstep(.999965,.999995,mu));
    }
    float dusk = 1.-smoothstep(.12,.65,frame.sun.y);
    sky += source*dusk*(1.-height)*.3*pow(mu,5.);
    return sky + source*(.09*pow(mu,32.)+5*smoothstep(.99992,.99999,mu));
}

// Ground-truth AO approximation: find both horizons of each view-aligned
// slice, then analytically integrate the projected cosine-weighted arc.
float arc(float h, float angle) {
    h = min(h,PI*.5+angle);
    return .25*(cos(angle)-cos(2*h-angle)+2*h*sin(angle));
}
float gtao(vec3 p) {
    vec2 px = 1./vec2(textureSize(depthMap,0));
    vec3 left = p-position(uv-vec2(px.x,0)), right = position(uv+vec2(px.x,0))-p;
    vec3 top = p-position(uv-vec2(0,px.y)), bottom = position(uv+vec2(0,px.y))-p;
    vec3 view = -normalize(p);
    vec3 normal = safeUnit(cross(abs(left.z)<abs(right.z)?left:right, abs(top.z)<abs(bottom.z)?top:bottom),view);
    if (dot(normal,view)<0) normal = -normal;
    float radius = max(.001,frame.postParams.x);
    float pixels = clamp(radius/(-2*frame.viewUp.w*px.y*p.z),3.,90.);
    float total = 0;
    const int slices = 3;
    for (int i=0; i<slices; ++i) {
        float phi = (i+.25)*PI/slices;
        vec2 dir = vec2(cos(phi),sin(phi));
        vec3 t = vec3(dir.x,-dir.y,0);
        t = normalize(t-view*dot(t,view));
        vec2 projected = vec2(dot(normal,view),dot(normal,t));
        float angle = atan(projected.y,max(projected.x,.00001));
        float slice = 0;
        for (int side=-1; side<=1; side+=2) {
            float limit = side*angle;
            float horizonCos = -sin(limit);
            for (int j=1; j<=5; ++j) {
                vec2 off = round(dir*(1.+pixels*float(j*j)/25.))*px*float(side);
                vec2 st = uv+off;
                if (any(lessThan(st,vec2(0))) || any(greaterThan(st,vec2(1)))) continue;
                vec3 delta = position(st)-p;
                float dist2 = max(dot(delta,delta),1.e-9);
                float c = dot(delta,view)*inversesqrt(dist2)-.035;
                float falloff = smoothstep(.1,1.,dist2/(radius*radius));
                horizonCos = max(horizonCos,mix(c,-sin(limit),falloff));
            }
            slice += arc(acos(clamp(horizonCos,-1,1)),limit);
        }
        total += length(projected)*slice;
    }
    return clamp(1.-frame.postParams.y*(1.-total/slices),0.,1.);
}

void main() {
    vec4 direct = texture(directMap,uv);
    vec3 indirect = texture(indirectMap,uv).rgb;
    bool background = texture(depthMap,uv).r >= 1.;
    float ao = (!background && frame.postParams.y > 0) ? gtao(position(uv)) : 1.;
    vec3 bounce=vec3(0);
    if (!background && frame.gi.z>0. && (channel()==0 || channel()==9 || channel()==10 || channel()==13)) {
        float z=position(uv).z;
        float sum=0.;
        for (int i=0;i<4;++i) {
            vec2 at=uv+(vec2(i&1,i>>1)-.5)*2./frame.screen.xy;
            vec4 sampleGI=texture(bounceMap,at);
            float w=1.-smoothstep(.005,.05,abs(sampleGI.w-z)/z);
            bounce+=w*sampleGI.rgb;
            sum+=w;
        }
        // Local correction only: reduce overlap with baked diffuse transport.
        bounce*=texture(diffuseMap,uv).rgb*frame.gi.z/(max(sum,.25)*(1.+frame.gi.x));
        indirect+=bounce;
    }
    vec3 hdr = direct.rgb + ao*indirect;
    if (channel()==13) hdr=bounce;
    if (background && (channel()==0 || channel()==10)) hdr += (1-direct.a)*skyColor();
    if (channel()==7) hdr = vec3(background ? 0 : 1./(1.+position(uv).z*.15));
    if (channel()==8) hdr = vec3(ao);
    if (channel()==9) hdr = indirect;
    result = vec4(hdr,1);
}
