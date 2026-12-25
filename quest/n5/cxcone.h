// CXCONe experimental v1. Include in the native graphics_system.cpp TU after n5_plan.h.
// Prune the final UBO tile lists only. Never move a lamp between the title, NEAR and FAR,
// replace a shader, change stereo shifts, change z bins or affect the old oracle's inputs.
#pragma once
namespace cxcone {
using namespace quest_n5;
struct V {
  double x,y,z;
  V operator+(V a) const { return {x+a.x,y+a.y,z+a.z}; }
  V operator*(double s) const { return {x*s,y*s,z*s}; }
  double dot(V a) const { return x*a.x+y*a.y+z*a.z; }
  double length() const { return std::sqrt(dot(*this)); }
};
inline bool Safe(float x,float limit=1e6f) {
  uint32_t b; std::memcpy(&b,&x,4); b &= 0x7fffffffu;
  return !b || (b>=0x00800000u && b<0x7f800000u && std::abs(x)<=limit);
}
template<class Output> inline bool ZeroOutput(const Output& o) {
  for (int i=0;i<3;++i) {
    float k=o.scale[i], a=o.minimum[i], b=o.maximum[i];
    if (!Safe(k,1e10f) || !(k>0) || !Safe(a,1e30f) || !Safe(b,1e30f)
        || !(a>b || (a<=0 && b>=0))) return false;
  }
  return true;
}
struct Range {
  // In tile coordinates. For each of x, y, x+y, x-y keep a closed interval.
  int lo[4],hi[4];
  bool use=false;
  bool Keep(int x,int y) const {
    if (!use) return true;
    return lo[0]<=x && x<=hi[0] && lo[1]<=y && y<=hi[1] &&
           lo[2]<=x+y && x+y<=hi[2] && lo[3]<=x-y && x-y<=hi[3];
  }
};
struct Stats {
  uint32_t active=0, cones=0, listed=0, refs=0, drop=0, drop6=0, nonempty=0, empty=0, bad=0;
  uint64_t z=0, zdrop=0;
};
struct Window {
  uint32_t mode=0, frames=0, calls=0, draws=0, touched=0, bad=0, skipped=0, neg=0;
  uint64_t active=0,cones=0,listed=0,refs=0,drop=0,drop6=0,nonempty=0,empty=0,z=0,zdrop=0,ns=0,max_ns=0;
  void Count(const Stats& s,uint64_t cost) {
    ++calls; active+=s.active; cones+=s.cones; listed+=s.listed; refs+=s.refs;
    drop+=s.drop; drop6+=s.drop6; nonempty+=s.nonempty; empty+=s.empty; z+=s.z; zdrop+=s.zdrop;
    touched+=s.drop!=0; ns+=cost; max_ns=std::max(max_ns,cost); bad+=s.bad;
  }
};
inline bool Admits(const N5View& v) {
  if (v.width!=1440 || v.height!=1488 || !v.right ||
      !(v.vx==0 && v.vy==0 && std::abs(v.vw)==1440 && std::abs(v.vh)==1488) ||
      !Safe(v.o[0],.25f) || !Safe(v.o[1],.25f) || !Safe(v.hx,.002f) || !Safe(v.hy,.002f)) return false;
  return (std::abs(v.o[0])+std::abs(v.o[1]))>.0001f;
}
// A support-plane test. The sector is the RGB support only (the B pipeline writes RGB, not alpha).
// For a finite dot N with the unit cone axis A, the maximum N.P on radius R centered at zero
// equals R|N| if N/|N| lies within the cone. Otherwise use the cone's rim or its apex.
// All accepted points have positive w. Thus once a threshold rules out the whole support,
// increasing it cannot bring any *visible* point back, even if the auxiliary bound crosses w=0.
inline bool Plan(const N5LampSrc& s,const N5View& v,double wmin,Range& out,bool& is_cone) {
  is_cone=false; out.use=false;
  if (s.family<1 || s.family>4 || !std::isfinite(wmin) || !(wmin>=.1 && wmin<=2e4)) return false;
  for (int i=0;i<16;i++) if (!Safe(s.mark_vp[i],2e4f)) return false;
  // Match N5PackLamp, including the unused VS[1,2].w slots replaced by family and z bins.
  for (int i:{0,5,9,10}) if (!Safe(s.vs[i][0],2e4f)) return false;
  for (int i:{1,2,11}) for (int j=0;j<(i==11?4:3);++j) if (!Safe(s.vs[i][j],2e4f)) return false;
  if (!(s.vs[5][0]>0)) return false;
  const double r=std::sqrt(N5SupportK(s.family)/double(s.vs[5][0]))*kN5RadiusMargin;
  if (!(r>=.05 && r<=500)) return false;
  const V c{s.vs[1][0],s.vs[1][1],s.vs[1][2]};
  V axis{-N5Lmul(s.vs[2][0],-1.0f),-N5Lmul(s.vs[2][1],-1.0f),-N5Lmul(s.vs[2][2],-1.0f)};
  const double n=axis.length();
  double co=0,si=0;
  if (n>.95 && n<1.05 && s.vs[10][0]>0) {
    co=double(s.vs[9][0])/n-kN5DConeDotTol;
    if (co>0 && co<.9999) {
      axis=axis*(1.0/n);
      si=std::sqrt(std::max(0.,1.-co*co));
      is_cone=true;
    }
  }
  // Sphere-only path for non-unit axes, nonpositive spot scale and unsupported half-angles.
  const double pad=kN5DConePosRel*(c.length()+r)+kN5DConePosAbs;
  const auto* m=s.mark_vp;
  const V ax{m[0],m[4],m[8]},ay{-m[1],-m[5],-m[9]},aw{m[3],m[7],m[11]};
  if(wmin<=kN5FpWNear+pad*aw.length()) return false;
  // Same displacement as N5DFootOf, the maximum of both eyes in either sign.
  // Include at least one extra pixel + the whole 4x4 coarse-fragment footprint.
  const double mx=21.+(kN5FpMargin+1.25*std::abs(double(v.o[0]))/wmin)*std::abs(v.vw)*.5;
  const double my=21.+(kN5FpMargin+1.25*std::abs(double(v.o[1]))/wmin)*std::abs(v.vh)*.5;
  for (int i=0;i<4;++i) {
    const int u=i==1?0:1, h=i==0?0:(i==3?-1:1);
    for (int sign:{1,-1}) {
      const int dx=sign*u, dy=sign*h;
      const double a=.5*double(v.vw)*dx, b=.5*double(v.vh)*dy;
      const V mxy=ax*a+ay*b;
      const double shift=a+b+dx*(double(v.vx)-16)+dy*(double(v.vy)-16)+std::abs(dx)*mx+std::abs(dy)*my;
      auto outside=[&](int q) {
        double k=shift-32.*q;
        const V M=mxy+aw*k;
        const double l=M.length();
        double f=l;
        if (is_cone) {
          const double p=M.dot(axis);
          if (p<co*l) f=std::max(0.,co*p+si*std::sqrt(std::max(0.,l*l-p*p)));
        }
        const double sup=M.dot(c)+a*m[12]-b*m[13]+k*m[15]+r*f+pad*l;
        return sup < -1e-5*(1.+l);
      };
      // Conservative binary search. lo is retained, hi is outside (or off-grid).
      int lo=(dx<0?-44:0)+(dy<0?-46:0)-1;
      int hi=(dx>0?44:0)+(dy>0?46:0)+1;
      while (hi-lo>1) {
        int mid=lo+(hi-lo)/2;
        if (outside(mid)) hi=mid; else lo=mid;
      }
      if (sign==1) out.hi[i]=lo; else out.lo[i]=-lo;
    }
  }
  out.use=true; return true;
}
// dst never aliases src. Original packed bytes stay immutable even on error, O-N5, demotion or eye replan.
// Old offsets, bounds and bytes retained; the shortened prefix is the only reachable portion of each tile.
inline bool Filter(const N5DPlan& p,const N5View& v,const uint32_t* src,size_t bytes,
                   std::vector<uint32_t>& dst,Stats& stats) {
  const auto& L=p.list;
  static_assert(kN5DTilePx==32u);
  auto refuse=[&]() {stats=Stats{};stats.bad=1;return false;};
  if (!src || src==dst.data() || !Admits(v) || L.why!=kDlwOk || L.lay.xl ||
      L.lay.pool_base!=kN5DPoolBase || L.tiles_x!=45 || L.tiles_y!=47 ||
      L.bytes!=bytes || bytes!=kN5DPoolBase*16u+((L.pool.size()+15u)&~size_t(15u)) ||
      bytes>kN5DListBytes || L.lamp.empty() || L.lamp.size()>kN5DMaxLamps ||
      L.entry.size()!=45*47 || L.bins.size()!=L.lamp.size() || L.pool.size()>kN5DPoolCap) return refuse();
  if(src[18]!=L.lamp.size() || src[19]!=45 || src[20]!=47 || src[21]!=kN5DTileShift ||
     src[22]!=0 || (src[23]&~kN5DFlagDiscard)!=L.flags || src[26]!=L.pool.size() || src[27]!=L.lay.version) return refuse();
  for(int i=0;i<16;++i) { float f;std::memcpy(&f,src+i,4); if(!Safe(f,2e4f)) return refuse(); }
  Range span[kN5DMaxLamps];
  uint8_t family[kN5DMaxLamps]{}; uint16_t z[kN5DMaxLamps]{};
  stats.listed=uint32_t(L.lamp.size());
  for(uint32_t pos=0;pos<L.lamp.size();++pos) {
    uint32_t i=L.lamp[pos];
    if(i>=p.ll.size() || !p.ll[i].src) return refuse();
    const N5DListLamp& a=p.ll[i];
    uint32_t b=L.bins[pos],lo=b&255,hi=b>>8;
    if(lo>hi || hi>=kN5DBins || src[kN5DLampBase*4+pos*16+11]!=b) return refuse();
    z[pos]=uint16_t(1+hi-lo); family[pos]=a.src->family;
    bool cone=false;
    if (Plan(*a.src,v,a.wmin,span[pos],cone)) ++stats.active;
    if (cone) ++stats.cones;
  }
  dst.resize(bytes/4u);
  std::memcpy(dst.data(),src,bytes);
  uint32_t* tile=dst.data()+kN5DTileBase*4;
  auto* pool=reinterpret_cast<uint8_t*>(dst.data()+kN5DPoolBase*4);
  int x=0,y=0;
  for (uint32_t t=0;t<L.entry.size();++t) {
    uint32_t e=tile[t],off=N5DEntryOff(e),n=N5DEntryCount(e);
    if(e!=L.entry[t] || off!=stats.refs || n>kN5DMaxPerTile || off+n>L.pool.size())return refuse();
    if(n){
      ++stats.nonempty;
      uint32_t k=0;
      for(uint32_t j=0;j<n;++j){
        uint8_t l=pool[off+j];
        if(l>=stats.listed || l!=L.pool[off+j]) return refuse();
        stats.z+=z[l];
        if(span[l].Keep(x,y))pool[off+k++]=l;
        else {++stats.drop;stats.drop6+=family[l]==3;stats.zdrop+=z[l];}
      }
      stats.refs+=n;stats.empty+=!k;
      tile[t]=N5DTileEntry(off,k);
    }
    if(++x==45){x=0;++y;}
  }
  if(stats.refs!=L.pool.size())return refuse();
  return stats.drop!=0;
}
} // namespace cxcone

