// TAA LITE math (shared include): the RDR1 taa_lite.frag functions of nd_taa_lite.comp (mode 3, compute) moved here
// verbatim so nd_taa_lite2.comp (mode 4, the fragment pass on the FULL-direct skeleton) runs the same statements. The
// includer declares before this file: the push block `pc` (ray, hist_proj, m0..m2, tune, range, depth_uv, size, flags,
// win_min, win_max), the samplers eyeDepth / eyeColor / histColor, the flag constants (kReset, kUnorm, kCubic,
// kNoDepth, kApplyOut), kWeightScale / kMaxWeight, kHalf and CountFull(). Hooks (default = nd_taa_lite.comp's own
// expressions, so its SPIR-V stays word for word the checked-in one - quest/tools/nd/build_taa_lite2_shaders.sh checks
// it):
//   ND_TAA_L2               defined: the includer provides StoreLite() (mode 4: the fragment outputs)
//   ND_LITE_REPROJECT(p,w,hp)  the reprojection (mode 4: the cabin-rigid matrix for cabin pixels)
//   ND_LITE_NEAR(w_c)        the near-field term (mode 4: 0 on cabin frames)
#ifndef ND_LITE_REPROJECT
#define ND_LITE_REPROJECT(p,w_c,hp) Reproject(p,w_c,hp)
#endif
#ifndef ND_LITE_NEAR
#define ND_LITE_NEAR(w_c) smoothstep(0.8*pc.range.x,pc.range.x,w_c)
#endif
vec3 RgbToYCoCg(vec3 c){return vec3(dot(c,vec3(0.25,0.5,0.25)),dot(c,vec3(0.5,0.0,-0.5)),dot(c,vec3(-0.25,0.5,-0.25)));}
vec3 YCoCgToRgb(vec3 c){return vec3(c.x+c.y-c.z,c.x+c.z,c.x-c.y-c.z);}
mediump vec3 perceptual(mediump vec3 c){return (pc.flags&kUnorm)!=0u?c:sqrt(max(c,vec3(0.0)));}
mediump vec4 HistoryCatmullRom(vec2 pos,vec2 rcp){
    const vec2 t1=floor(pos-0.5)+0.5,f=pos-t1;
    const vec2 w0=f*(-0.5+f*(1.0-0.5*f)),w1=1.0+f*f*(-2.5+1.5*f);
    const vec2 w2=f*(0.5+f*(2.0-1.5*f)),w3=f*f*(-0.5+0.5*f),w12=w1+w2;
    const vec2 t0=(t1-1.0)*rcp,t3=(t1+2.0)*rcp,t12=(t1+w2/w12)*rcp;
    const mediump vec4 centre=textureLod(histColor,t12,0.0);
    mediump vec3 c=textureLod(histColor,vec2(t12.x,t0.y),0.0).rgb*(w12.x*w0.y)+
                   textureLod(histColor,vec2(t0.x,t12.y),0.0).rgb*(w0.x*w12.y)+
                   centre.rgb*(w12.x*w12.y)+
                   textureLod(histColor,vec2(t3.x,t12.y),0.0).rgb*(w3.x*w12.y)+
                   textureLod(histColor,vec2(t12.x,t3.y),0.0).rgb*(w12.x*w3.y);
    const float wsum=w12.x*w0.y+w0.x*w12.y+w12.x*w12.y+w3.x*w12.y+w12.x*w3.y;
    return vec4(max(c/wsum,vec3(0.0)),centre.a);
}

#ifndef ND_TAA_L2
// GTA IV: RDR's outColor store -> the history; with kApplyOut also the apply image (the history's rgb, the scene's alpha).
void StoreLite(ivec2 p,vec4 hist,float scene_a){
    imageStore(histOut,p,hist);
    if((pc.flags&kApplyOut)!=0u)imageStore(applyOut,p,vec4(hist.rgb,scene_a));
}
#endif
// GTA IV: the nearest inverse view depth of the gathered 2x2 (RDR: z = min of the gather, w_c = dot(winv, (ndc, z, 1))).
float NearestInvDepth(ivec2 p){
    if((pc.flags&kNoDepth)!=0u)return 0.0;
    const vec4 g=textureGather(eyeDepth,vec2(p+1)*pc.depth_uv,0);
    const vec4 w=pc.range.z*g+pc.range.w;
    return max(max(max(w.x,w.y),max(w.z,w.w)),0.0);
}
// GTA IV: the T1 reprojection (RDR: prev = pc.reproject * (ndc, z, 1), hp = (prev.xy / prev.w * 0.5 + 0.5) * size).
bool Reproject(ivec2 p,float w_c,out vec2 hp){
    hp=vec2(0.0);
    const vec3 dir=vec3(pc.ray.x*(float(p.x)+0.5)+pc.ray.y,pc.ray.z*(float(p.y)+0.5)+pc.ray.w,-1.0);
    const vec3 v=vec3(dot(pc.m0.xyz,dir),dot(pc.m1.xyz,dir),dot(pc.m2.xyz,dir))+vec3(pc.m0.w,pc.m1.w,pc.m2.w)*w_c;
    const float pz=-v.z;
    if(!(pz>1e-6))return false;
    hp=vec2(pc.hist_proj.x*(v.x/pz)+pc.hist_proj.y,pc.hist_proj.z*(v.y/pz)+pc.hist_proj.w);
    return true;
}
// GTA IV: RDR's "lim = margin + 2 (area: stay 2 px inside the resolved rect), him = size - lim" on this eye's rectangle.
bool HistoryInside(vec2 hp,vec2 size){
    const vec2 wmin=vec2(float(pc.win_min&0xFFFFu),float(pc.win_min>>16u));
    const vec2 wmax=vec2(float(pc.win_max&0xFFFFu),float(pc.win_max>>16u));
    const vec2 lim=wmin+mix(vec2(0.0),vec2(2.0),greaterThan(wmin,vec2(0.0)));
    const vec2 him=wmax-mix(vec2(0.0),vec2(2.0),lessThan(wmax,size));
    return all(greaterThanEqual(hp,lim))&&all(lessThanEqual(hp,him));
}

void resolveFull(ivec2 p){
    const ivec2 size=ivec2(pc.size&0xFFFFu,pc.size>>16u),last=size-1;
    const uint flags=pc.flags;
    const vec2 rcp=1.0/vec2(size);
    const vec4 raw=texelFetch(eyeColor,p,0);
    const vec3 cur=RgbToYCoCg(perceptual(raw.rgb));
    // YCoCg moments of the cross (as TAA): mean +- gamma sigma, at least 1/255, grown to contain the
    // current sample. A plain RGB min/max box is wide in every RGB channel on checkered ground and lets
    // a red history survive (LITE has no depth test to drop it); the YCoCg chroma box is tight on grey
    // content.
    vec3 mean=cur,mean2=cur*cur;
    const ivec2 cross[4]=ivec2[4](ivec2(-1,0),ivec2(1,0),ivec2(0,-1),ivec2(0,1));
    for(int k=0;k<4;++k){const vec3 c=RgbToYCoCg(perceptual(texelFetch(eyeColor,clamp(p+cross[k],ivec2(0),last),0).rgb));mean+=c;mean2+=c*c;}
    mean*=0.2;mean2*=0.2;
    const vec3 box=max(pc.tune.x*sqrt(max(mean2-mean*mean,vec3(0.0))),vec3(1.0/255.0));
    const vec3 lo=min(mean-box,cur),hi=max(mean+box,cur);
    const float w_c=NearestInvDepth(p); // GTA IV (RDR: z from the gather, w_c = max(dot(pc.winv, (ndc, z, 1)), 0))
    vec3 hist=cur;
    float n_hist=0.0,speed=0.0,s=0.0; // s = bilinear resampling blur of this history tap (0 on a texel centre .. 2 at a corner)
    bool used=false;float ma_st=0.0;  // GTA IV lite_stats
    if((flags&kReset)==0u){
        vec2 hp;
        if(ND_LITE_REPROJECT(p,w_c,hp)){                          // GTA IV (RDR: prev.w > 1e-6)
            if(HistoryInside(hp,vec2(size))){             // GTA IV (RDR: lim / him of the area margins)
                const mediump vec4 h=(flags&kCubic)!=0u?HistoryCatmullRom(hp,rcp):textureLod(histColor,hp*rcp,0.0);
                const vec2 fr=fract(hp-0.5);s=4.0*(fr.x*(1.0-fr.x)+fr.y*(1.0-fr.y));
                hist=RgbToYCoCg(perceptual(h.rgb));
                n_hist=h.a*kWeightScale;
                // clip towards the centre of the box: rejects disocclusions and movers (no depth test in LITE)
                const vec3 centre=0.5*(lo+hi),extent=max(0.5*(hi-lo),vec3(1e-6));
                const vec3 offset=hist-centre,ratio=abs(offset/extent);
                const float ma=max(ratio.x,max(ratio.y,ratio.z));
                if(ma>1.0)hist=centre+offset/ma;
                n_hist*=clamp(1.5-0.5*ma,0.0,1.0);
                speed=distance(hp,vec2(p)+0.5);
                used=true;ma_st=ma;                       // GTA IV lite_stats
            }
        }
    }
    // Fewer accumulated frames exactly when the history tap lies between texels - every frame of
    // bilinear resampling adds f(1-f) px^2 of blur, the EMA keeps ~n of them (soap under real head motion); a still head (s = 0) keeps n.
    const float n_max=max(min(mix(pc.tune.y,pc.tune.z,clamp(speed*pc.tune.w,0.0,1.0)),kMaxWeight)/(1.0+pc.range.y*s),min(2.0,pc.tune.y));
    const float n_new=min(n_hist+1.0,n_max);
    const vec3 taa=mix(hist,cur,1.0/n_new);
    const float near=ND_LITE_NEAR(w_c);
    const float stored=n_new*(1.0-near);
    const float b=clamp((stored-1.0)*0.5,0.0,1.0);
    const vec3 shown=clamp(YCoCgToRgb(mix(cur,taa,b)),0.0,1.0);
    const vec3 encoded=(flags&kUnorm)!=0u?shown:shown*shown;
    StoreLite(p,vec4(b>0.0?encoded:raw.rgb,stored*(1.0/kWeightScale)),raw.a); // b = 0: the eye texel itself (bit-exact)
    CountFull(used,ma_st,near,b,n_new); // GTA IV lite_stats
}

mediump vec3 RgbToYCoCgH(mediump vec3 c){return vec3(dot(c,vec3(0.25,0.5,0.25)),dot(c,vec3(0.5,0.0,-0.5)),dot(c,vec3(-0.25,0.5,-0.25)));}
mediump vec3 YCoCgToRgbH(mediump vec3 c){return vec3(c.x+c.y-c.z,c.x+c.z,c.x-c.y-c.z);}
// Relaxed (fp16) texel results through a mediump sampler parameter (no 2nd descriptor variable); integer coordinates only.
// The history taps (normalised float coordinates) stay highp fetches: a relaxed sample may also truncate its operands, and a
// fp16 coordinate is up to ~0.4 px off at x ~ 1680.
mediump vec4 FetchH(mediump sampler2D t,ivec2 p){return texelFetch(t,p,0);}
mediump vec3 TapH(ivec2 p,ivec2 last){return RgbToYCoCgH(perceptual(FetchH(eyeColor,clamp(p,ivec2(0),last)).rgb));}
// The same 5-tap Catmull-Rom: weights and coordinates highp, the weights normalised in highp (sum 1), the colour sum in fp16;
// the history weight (alpha) is returned highp.
mediump vec3 HistoryCatmullRomH(vec2 pos,vec2 rcp,out float alpha){
    const vec2 t1=floor(pos-0.5)+0.5,f=pos-t1;
    const vec2 w0=f*(-0.5+f*(1.0-0.5*f)),w1=1.0+f*f*(-2.5+1.5*f);
    const vec2 w2=f*(0.5+f*(2.0-1.5*f)),w3=f*f*(-0.5+0.5*f),w12=w1+w2;
    const vec2 t0=(t1-1.0)*rcp,t3=(t1+2.0)*rcp,t12=(t1+w2/w12)*rcp;
    const float a=w12.x*w0.y,b=w0.x*w12.y,c=w12.x*w12.y,d=w3.x*w12.y,e=w12.x*w3.y,r=1.0/(a+b+c+d+e);
    const mediump float wa=a*r,wb=b*r,wc=c*r,wd=d*r,we=e*r;
    const vec4 centre=textureLod(histColor,t12,0.0);alpha=centre.a;
    const mediump vec3 ha=textureLod(histColor,vec2(t12.x,t0.y),0.0).rgb,hb=textureLod(histColor,vec2(t0.x,t12.y),0.0).rgb,hc=centre.rgb;
    const mediump vec3 hd=textureLod(histColor,vec2(t3.x,t12.y),0.0).rgb,he=textureLod(histColor,vec2(t12.x,t3.y),0.0).rgb;
    return max(ha*wa+hb*wb+hc*wc+hd*wd+he*we,vec3(0.0));
}
// resolveFull with `precision mediump float` (every unqualified float below is fp16; highp is spelled out). Differences:
// - variance as the mean of squared deviations (x16 before squaring: no fp16 cancellation of
//   mean2 - mean^2, and the squares stay fp16 normals wherever gamma sigma exceeds the 1/255 floor),
//   box = gamma sigma as in resolveFull;
// - the clip guard 1e-4 (an fp16 normal) instead of 1e-6 (never active: the box makes the extent >= 1/255);
// - b > 0 is decided on the highp b (the b = 0 passthrough stores the fp16 eye texel: exact through the 8-bit SRGB round trip,
//   the fp16 error is < 0.06 LSB).
void resolveHalf(ivec2 p){
    precision mediump float;
    const ivec2 size=ivec2(pc.size&0xFFFFu,pc.size>>16u),last=size-1;
    const uint flags=pc.flags;
    const highp vec2 rcp=1.0/vec2(size);
    const vec4 raw=FetchH(eyeColor,p);
    const vec3 cur=RgbToYCoCgH(perceptual(raw.rgb));
    const vec3 c1=TapH(p+ivec2(-1,0),last),c2=TapH(p+ivec2(1,0),last),c3=TapH(p+ivec2(0,-1),last),c4=TapH(p+ivec2(0,1),last);
    const vec3 mean=(cur+c1+c2+c3+c4)*0.2;
    const vec3 d0=(cur-mean)*16.0,d1=(c1-mean)*16.0,d2=(c2-mean)*16.0,d3=(c3-mean)*16.0,d4=(c4-mean)*16.0;
    const float gamma=pc.tune.x*0.0625; // clip gamma / 16 (the deviations are x16)
    const vec3 box=max(gamma*sqrt((d0*d0+d1*d1+d2*d2+d3*d3+d4*d4)*0.2),vec3(1.0/255.0));
    const vec3 lo=min(mean-box,cur),hi=max(mean+box,cur);
    const highp float w_c=NearestInvDepth(p); // GTA IV (RDR: highp z from the gather, highp w_c)
    vec3 hist=cur;
    highp float n_hist=0.0,speed=0.0,s=0.0;
    bool used=false;highp float ma_st=0.0;  // GTA IV lite_stats
    if((flags&kReset)==0u){
        highp vec2 hp;
        if(ND_LITE_REPROJECT(p,w_c,hp)){                          // GTA IV (RDR: prev.w > 1e-6)
            if(HistoryInside(hp,vec2(size))){             // GTA IV (RDR: lim / him of the area margins)
                highp float alpha;vec3 h;
                if((flags&kCubic)!=0u)h=HistoryCatmullRomH(hp,rcp,alpha);
                else{const highp vec4 t=textureLod(histColor,hp*rcp,0.0);h=t.rgb;alpha=t.a;}
                const highp vec2 fr=fract(hp-0.5);s=4.0*(fr.x*(1.0-fr.x)+fr.y*(1.0-fr.y));
                hist=RgbToYCoCgH(perceptual(h));
                n_hist=alpha*kWeightScale;
                const vec3 centre=0.5*(lo+hi),extent=max(0.5*(hi-lo),vec3(1e-4));
                const vec3 offset=hist-centre,ratio=abs(offset/extent);
                const float ma=max(ratio.x,max(ratio.y,ratio.z));
                if(ma>1.0)hist=centre+offset/ma;
                n_hist*=clamp(1.5-0.5*ma,0.0,1.0);
                speed=distance(hp,vec2(p)+0.5);
                used=true;ma_st=ma;                       // GTA IV lite_stats
            }
        }
    }
    const highp float n_max=max(min(mix(pc.tune.y,pc.tune.z,clamp(speed*pc.tune.w,0.0,1.0)),kMaxWeight)/(1.0+pc.range.y*s),min(2.0,pc.tune.y));
    const highp float n_new=min(n_hist+1.0,n_max);
    const float wcur=1.0/n_new;
    const vec3 taa=mix(hist,cur,wcur);
    const highp float near=ND_LITE_NEAR(w_c);
    const highp float stored=n_new*(1.0-near);
    const highp float bh=clamp((stored-1.0)*0.5,0.0,1.0);
    const float b=bh;
    const vec3 shown=clamp(YCoCgToRgbH(mix(cur,taa,b)),0.0,1.0);
    const vec3 encoded=(flags&kUnorm)!=0u?shown:shown*shown;
    StoreLite(p,vec4(bh>0.0?encoded:raw.rgb,stored*(1.0/kWeightScale)),raw.a); // b = 0: the eye texel itself
    CountFull(used,ma_st,near,bh,n_new); // GTA IV lite_stats (b decided on the highp bh, as the store)
}
