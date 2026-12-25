// Include after the R4 planner in the native graphics_system.cpp TU only.
// PS12 has one read of stage 2. The one consumer takes XY, in both fragment test variants.
// The shader itself, lamp ordering, all bound views, and the global light whitelist stay untouched.
#pragma once
#define CX12_R4_EXPERIMENT 1
namespace cx12 {
constexpr uint64_t kPs=0x2673e2af61956ecdull, kVs6=0x0872615bd9e7930dull, kVs3=0x636fbe61d31c549aull;
constexpr uint64_t kPE=0x2446f06d99e98b1full, kPL=0x66434f77da4d9b74ull;
constexpr uint64_t kVE6=0x9e4f30e4a2945148ull, kVE3=0x482b13275e29a799ull;
constexpr uint32_t kPM=(1u<<0)|(1u<<1)|(1u<<2)|(1u<<4)|(1u<<14), kVM=1u<<16;

// CX12 pages, verified module/guest pairs. An accepted vertex binary alone
// never grants a light/PS12 role or permission to sample T.
constexpr uint64_t kCxHdrVs1  = 0xA97B1F043F720396ull;
constexpr uint64_t kCxHdrVs18 = 0x1DC6783196D8E8C3ull;
constexpr uint64_t kCxVs3Alt  = 0x74590af7f1716560ull;
constexpr uint64_t kCxVs6Alt  = 0xa09b049e191dc414ull;
inline constexpr bool CxNoReaderVs(uint64_t key) {
  return key == kCxHdrVs1 || key == kCxHdrVs18;
}
inline constexpr bool CxVertexCode(uint64_t key,uint64_t code) {
  switch (key) {
    case kVs3: return code == kVE3 || code == kCxVs3Alt;
    case kVs6: return code == kVE6 || code == kCxVs6Alt;
    case kCxHdrVs1:
      return code == 0x883a4d32413bb1c8ull || code == 0x8775a39514414705ull;
    case kCxHdrVs18:
      return code == 0x623c0751f2d70939ull || code == 0xbe85b453d43fffbdull;
    default: return false;
  }
}
template<class VS> inline bool CxVertexBinary(const VS& vs) {
  return vs.early_module && !vs.late_module && !vs.module_code_hashes[1] &&
         CxVertexCode(vs.hash,vs.module_code_hashes[0]);
}

enum Reason : uint32_t { Ok, Key, Binary, Override, Mask, Alias, Stages, Watch, Fake, Count };
// CX12 only. The legacy planner only represents sampled stages 0..15.
// This additional veto is independent of the pixel shader whitelist. It is
// a check of this command list, not a prediction of the next frame.
template<class Access, class Plan, class Get>
inline Reason UpperReaders(const Access& a, const Plan& p, const Get& get) {
  static_assert(kNdR4MaxTex == 16);
  if(!p.t || p.r812>=a.size() || p.r768>=p.r812)return Stages;
  auto safe=[&](size_t lo,size_t hi)->Reason {
    for(size_t i=lo;i<hi;++i) {
      const auto& record=a.at(i);
      if(record.kind==NdR4Kind::kHandoff && record.handoff_source==p.t)return Alias;
      if(!record.IsDraw())continue;
      const auto* cmd=get(i);
      if(!cmd || !cmd->pipeline_state || cmd->textures.size()!=26)return Stages;
      const auto mask=cmd->used_texture_mask;
      if(mask&~0x03ffffffu)return Mask;
      if(!(mask&0x03ff0000u))continue;
      for(uint32_t j=kNdR4MaxTex;j<26;++j)if(mask&(1u<<j)) {
        const auto& v=cmd->textures[j];
        if(!v || !v->generation || v->generation==p.t)return Alias;
      }
    }
    return Ok;
  };
  const auto tail=safe(p.r812+1,a.size());
  return tail==Ok?safe(0,p.r768):tail;
}

struct Stats {
  uint32_t mode=0,frames=0,retry=0,read=0,v3=0,v6=0,accept=0,applied=0,completed=0,watch=0,decline=0;
  uint32_t why[Count]={};
  bool debug=false;
};
template<class Pipe, class Tex>
inline Reason Proof(const Pipe& pp,uint32_t mask,uint32_t stages,const Tex& tex,uint64_t t) {
  if (!pp || !t || stages!=26u) return Stages;
  auto* vs=pp->vertex_shader_resource; auto* ps=pp->pixel_shader_resource;
  if(!vs || !ps || ps->hash!=kPs || (vs->hash!=kVs6 && vs->hash!=kVs3))return Key;
  // These are the existing descriptor modules' XXH3 fingerprints, computed on the final SPIR-V.
  // No modification, fallback override, wildcard hash or variant inference.
  bool six=vs->hash==kVs6;
  if(!ps->early_module || !ps->late_module || !vs->early_module ||
     ps->module_code_hashes[0]!=kPE || ps->module_code_hashes[1]!=kPL ||
     !CxVertexBinary(*vs))return Binary;
  if (vs->override_early_module || vs->override_late_module || ps->override_early_module || ps->override_late_module ||
      ps->override_used_texture_mask || vs->override_used_texture_mask)return Override;
  if (ps->used_texture_mask!=kPM || vs->used_texture_mask!=(six?kVM:0u) || mask!=(kPM|(six?kVM:0u)))return Mask;
  // Prevent T alias on any stage, INCLUDING VS6 stage 16 which the ordinary R4 planner cannot see.
  // Treat any missing active binding as unsupported, even if the upstream assignment wanted a null view.
  for(uint32_t i=0;i<stages;++i)if(mask&(1u<<i)){
    const auto& q=tex(i);
    if (!q || !q->generation || ((q->generation==t)!=(i==2)))return Alias;
  }
  return Ok;
}
template<class Cmd> inline Reason Check(const Cmd& c,uint64_t t) {
  return Proof(c.pipeline_state,c.used_texture_mask,uint32_t(c.textures.size()),
               [&](uint32_t i)->const auto&{return c.textures[i];},t);
}
template<class State,class Pipe,class Tex> inline bool Observed(State& s,uint64_t ps,const Pipe& pp,
                                                                uint32_t mask,uint32_t count,const Tex& tex,bool observe) {
  if(ps!=kPs || !s.cx_applied || !s.nops41 || s.npw.phase!=kNdR4NpWatchAfter812) return false;
  if(Proof(pp,mask,count,tex,s.npw.t)!=Ok) {
    if(!observe){++s.cx.why[Watch];s.cxstop=true;}
    return false;
  }
  if(!observe)++s.cx.watch;
  return true;
}
} // namespace cx12
