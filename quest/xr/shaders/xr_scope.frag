#version 450
// Vr-scope: the sniper scope lens (xr_scope_presenter.inc; port of RDR1 native/src/vr/shaders/scope.frag without the
// NEAR MASK). The magnified view along the barrel, sampled from the private copy of the other eye's colour around the
// barrel's vanishing point. axis / right / up = (u*w, v*w, w) of the scope direction and of its right / up offsets (tan
// of the content half-angle) in that copy: uv(disc) = (axis.xy + x*right.xy + y*up.xy) / (axis.z + x*right.z + y*up.z).
// axis.w / right.w = the copied area's uv extent (outside = black). params: x flags (1 reticle duplex, 2 picture
// available (0 = dark glass), 8 FULL ZOOM, bits 4..11 surround alpha, bits 12..19 reticle line width, bit 20 RAW
// output), y brightness, w rim start (fraction of the radius) or the FULL quad scale.
// Colour: the copy holds the eye ring's bytes (R8G8B8A8_UNORM, sRGB-encoded values). The swapchain view is
// R8G8B8A8_SRGB: the attachment encodes what the shader writes, so the shader writes the DECODED value and the stored
// bytes come back unchanged (blending in linear light at the disc's edge). RAW (the UNORM dump image): the bytes as they are.
layout(set=0,binding=0) uniform sampler2D lens;
layout(push_constant) uniform Push {vec4 corner[4];vec4 axis;vec4 right;vec4 up;vec4 params;} push;
layout(location=0) in vec2 disc;
layout(location=0) out vec4 color;
float lineCover(float d,float halfWidth){const float fw=max(fwidth(d),1e-5);return 1.0-smoothstep(halfWidth-fw,halfWidth+fw,d);}
vec3 decode(vec3 c){return mix(c/12.92,pow((c+0.055)/1.055,vec3(2.4)),step(vec3(0.04045),c));}
void main(){
    const float r=length(disc);
    const float fr=max(fwidth(r),1e-5);
    const int flags=int(push.params.x+0.5);
    const bool full=(flags&8)!=0;
    const bool raw=(flags&(1<<20))!=0;
    const float surround=full?float((flags>>4)&255)/255.0:0.0;
    if(r>1.0+fr){
        if(surround<=0.0)discard;
        color=vec4(0.0,0.0,0.0,surround);return;
    }
    const float lineScale=full?float(max((flags>>12)&255,1))/255.0:1.0;
    const float rimStart=full?0.9:push.params.w;
    const vec3 glass=vec3(0.015,0.018,0.022); // dark glass
    vec3 c=glass;
    if((flags&2)!=0){
        const vec3 h=push.axis.xyz+disc.x*push.right.xyz+disc.y*push.up.xyz;
        c=vec3(0.0);
        if(h.z>1e-6){
            const vec2 uv=h.xy/h.z;
            const vec2 hi=vec2(push.axis.w,push.right.w);
            if(all(greaterThanEqual(uv,vec2(0.0)))&&all(lessThanEqual(uv,hi)))c=texture(lens,uv).rgb*push.params.y;
        }
    }
    c*=1.0-smoothstep(rimStart,1.0,r); // the eyepiece's dark rim
    if((flags&1)!=0){ // duplex: thin cross in the middle, thick posts from 0.55 of the radius out
        const vec2 a=abs(disc);
        float ink=max(lineCover(a.x,0.006*lineScale),lineCover(a.y,0.006*lineScale));
        ink=max(ink,max(lineCover(a.x,0.03*lineScale)*step(0.55,a.y),lineCover(a.y,0.03*lineScale)*step(0.55,a.x)));
        c*=1.0-ink;
    }
    const float edge=1.0-smoothstep(1.0-fr,1.0+fr,r);
    c=clamp(c,0.0,1.0);
    color=vec4(raw?c:decode(c),max(edge,surround)); // the rim is black at the edge: the surround continues it
}
