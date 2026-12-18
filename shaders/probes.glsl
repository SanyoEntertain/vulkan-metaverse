struct Probe { vec4 sh[4]; vec4 cones[6]; };
layout(binding=11,std430) readonly buffer Field {
    vec4 origin, spacing;
    Probe probes[];
};
int face(vec3 d) {
    vec3 a=abs(d);
    int k=a.x>a.y ? (a.x>a.z?0:2) : (a.y>a.z?1:2);
    return 2*k+int(d[k]<0.);
}
void localLight(vec3 n,vec3 r,float rough,out vec3 bounce,out vec3 reflection) {
    bounce=reflection=vec3(0);
    if (frame.gi.x+frame.gi.y<=0.) return;
    vec3 coord=clamp((world-origin.xyz)/spacing.xyz,vec3(0),vec3(10.999,6.999,10.999));
    vec3 f=fract(coord);
    float sum=0.;
    vec3 lobes=pow(abs(r),vec3(mix(8.,1.,rough)));
    lobes/=max(dot(lobes,vec3(1)),1e-6);
    for (int i=0;i<8;i++) {
        ivec3 offset=ivec3(i&1,(i>>1)&1,i>>2);
        ivec3 cell=ivec3(coord)+offset;
        int j=int(frame.gi.w)*1152+cell.x+12*(cell.y+8*cell.z);
        vec3 dir=world-(origin.xyz+vec3(cell)*spacing.xyz);
        vec3 w=mix(1.-f,f,vec3(offset));
        float limit=probes[j].cones[face(dir)].w+origin.w;
        float visibility=1.-smoothstep(limit,limit+max(origin.w,.001),length(dir));
        float weight=w.x*w.y*w.z*visibility*max(.05,.5-.5*dot(n,safeUnit(dir,n)));
        vec3 l0=probes[j].sh[0].rgb;
        bounce+=weight*max(vec3(0),l0+n.x*probes[j].sh[1].rgb+n.y*probes[j].sh[2].rgb+n.z*probes[j].sh[3].rgb);
        vec3 spec=vec3(0);
        for (int k=0;k<3;k++) spec+=lobes[k]*probes[j].cones[2*k+int(r[k]<0.)].rgb;
        reflection+=weight*mix(spec,l0,rough*rough);
        sum+=weight;
    }
    bounce*=frame.gi.x/max(.08,sum);
    reflection*=frame.gi.y/max(.08,sum);
}
