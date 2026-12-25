// addendum: actual all-stage readers, including NDP holders hidden from R4's sixteen-stage view. Called once
// per eligible plan. It neither predicts an unknown future prefix nor validates GPU image aliases.
#pragma once
namespace cx12 {
constexpr uint32_t kAll26=0x03ffffffu;
enum class Window : uint32_t {Prefix, Copy, Tail};
enum class PkWhy : uint32_t {Ok, Range, Null, Draw, Binding, Low, Packed, Handoff, Resolve, Role, Stage,
                             MemberRange, Stale, Texset, Tag, Material, Temporal, NoCopy, NoProof, Opener,
                             CarrierT, Phantom, Decl, LightVs, LightCode, LightOverride, LightMask, LightBinding};
// follow-up, exact final modules. The changed channel of T after r812 is A.
// PS14's cookie at slot 0 displaces RT2 to slot 4. PS9 has no RT2 reader. Slot
// => shared descriptor byte 4*slot. No VS or override may reinterpret T.
struct PkLightRole {
  uint64_t ps,early,late;
  uint32_t mask,slot,rgb;
  bool global;
};
inline constexpr PkLightRole kPkLightRoles[] = {
  {0x7B14CAC2A31D4199ull,0x033D25F9471AED25ull,0xE7906825DDC123C6ull,0x8077u,2,7,true},  // PS0
  {0xFF4B1BA4B364BCD3ull,0x380B995A567380B5ull,0x14DE7EDB0E863F2Eull,0x8077u,2,7,true},  // PS1
  {0x97AC30BA76D5515Full,0x63D0C8781E5FA4A0ull,0x3E035FED66BA4B5Bull,0x0077u,2,7,true},  // PS2
  {0x0A009DBC8BFE9EA9ull,0x8B9A664FB017857Bull,0x26C95735B7127F7Bull,0x0077u,2,7,true},  // PS3
  {0x0326CCB91A35F9C9ull,0x350CB6A1ED6C90DFull,0x9AB1D2C35D179177ull,0x0017u,2,7,false}, // PS4
  {0xAEB7F20FE3E5BEA9ull,0x465F88F321655B36ull,0x6FD67A3B3E72E13Bull,0x0037u,2,3,false}, // PS5
  {0xE500863CDDB98A9Full,0x5C6CA939A948CD24ull,0xD1A0A5DE17998030ull,0x0037u,2,7,false}, // PS6
  {0x30F24B010E355EC8ull,0xDEDD0E0B0275638Full,0x0F8655FB90806563ull,0x0037u,4,7,false}, // PS14
};
template<class Cmd,class Rec>
inline PkWhy PkLightProof(const Cmd& cmd,const Rec& rec,Window part,uint32_t stage,uint64_t t) {
  const auto& pp=*cmd.pipeline_state;
  const auto* ps=pp.pixel_shader_resource;
  const auto* vs=pp.vertex_shader_resource;
  const PkLightRole* r=nullptr;
  for (const auto& x:kPkLightRoles) if(x.ps==rec.ps) { r=&x; break; }
  if (!r || !ps || !vs || !t || !r->rgb || (r->rgb&~7u) || r->slot!=stage ||
      rec.ps!=ps->hash || rec.vs!=vs->hash || part==Window::Copy ||
      (stage==4 && part!=Window::Tail)) return PkWhy::Role;
  // Globals: VS0. Contributions: VS3/6. The new PS14 rule is VS3 only.
  const bool six=vs->hash==kVs6;
  if (r->global ? vs->hash!=0xD6F569E53F3F319Cull
                : (vs->hash!=kVs3 && !(six && stage==2))) return PkWhy::LightVs;
  const bool vs_code_ok = r->global
      ? vs->module_code_hashes[0]==0x2EE151584E7F6D55ull && !vs->module_code_hashes[1]
      : CxVertexBinary(*vs);
  const uint32_t vmask=six?kVM:0u;
  if (!ps->early_module || !ps->late_module || !vs->early_module ||
      ps->module_code_hashes[0]!=r->early || ps->module_code_hashes[1]!=r->late ||
      !vs_code_ok) return PkWhy::LightCode;
  if (ps->override_early_module || ps->override_late_module || ps->override_used_texture_mask ||
      vs->override_early_module || vs->override_late_module || vs->override_used_texture_mask)
    return PkWhy::LightOverride;
  if (ps->used_texture_mask!=r->mask || vs->used_texture_mask!=vmask ||
      cmd.used_texture_mask!=(r->mask|vmask) || !(r->mask&(1u<<stage)) ||
      cmd.temporal_scene_binding || cmd.temporal_composite_mode) return PkWhy::LightMask;
  for(uint32_t m=cmd.used_texture_mask;m;m&=m-1) {
    const uint32_t k=uint32_t(std::countr_zero(m));
    const auto& tex=cmd.textures[k];
    if (!tex || !tex->generation || ((tex->generation==t)!=(k==stage)))return PkWhy::LightBinding;
  }
  const auto& tex=cmd.textures[stage];
  if(!pp.textures[stage] || tex->handle!=pp.textures[stage] || !tex->gpu_produced ||
     tex->packed_depth_source) return PkWhy::LightBinding;
  return PkWhy::Ok;
}
// Paged indexed backend only. Look at the selected descriptor itself,
// not quest_sampled_views (which can name the pre-swap resource).
template<class Cmd,class Pages,class View>
inline uint32_t PkPageProof(const Cmd& c,uint32_t j,uint64_t t,const Pages& pages,const View& expected) {
  if (j>=16 || !expected.view || !expected.lifetime || !t ||
      !c.textures[j] || c.textures[j]->generation!=t)return 6;
  const uint32_t bit=1u<<j;
  if (!(c.used_texture_mask&bit) || (c.failed_texture_mask&bit) ||
      !(c.realized_image_mask&bit) || !(c.realized_sampler_mask&bit) ||
      (c.guest_null_texture_mask&bit))return 7;
  if (c.descriptor_page>=pages.size())return 8;
  const auto& page=pages[c.descriptor_page];
  if (c.texture_descriptor_indices[j]>=page.image_slots.size())return 9;
  const auto& slot=page.image_slots[c.texture_descriptor_indices[j]];
  if (slot.generation!=expected.lifetime || slot.views[0]!=expected.view)return 10;
  // A second low or high active slot must not address the T view under a different generation.
  for(uint32_t m=c.used_texture_mask&~bit;m;m&=m-1) {
    const uint32_t k=uint32_t(std::countr_zero(m));
    if (k>=c.texture_descriptor_indices.size())return 11;
    const uint32_t n=c.texture_descriptor_indices[k];
    if(n>=page.image_slots.size())return 11;
    const auto& alias=page.image_slots[n];
    if(alias.generation==expected.lifetime || alias.views[0]==expected.view)return 12;
  }
  return 0;
}

struct PkStats {
  uint32_t page_tries=0,page_ok=0,page_why=0,page_slots=0,page_ps14=0;
  uint32_t lights14=0;
  uint32_t tries=0,pass=0,draws=0,carriers=0,members=0,expected=0,slots=0,high=0,empty=0;
  uint32_t copy=0,lights=0,cp=0,comp=0,refused=0;
  uint32_t first=0,win=0,idx=0,sub=0,slot=0,at=0;
};
template<class Access,class Plan,class Get,class List,class Decode,class Note=std::nullptr_t>
inline Reason AllReaders(const Access& a,const Plan& p,const Get& get,const List& list,const Decode& decode,
                         PkStats& s,uint32_t frame,uint32_t proven,Note note=nullptr) {
  static_assert(kNdR4MaxTex==16);
  ++s.tries;
  size_t i=0;
  uint32_t sub=~0u,j=~0u;
  Window win=Window::Prefix;
  auto veto=[&](PkWhy why,Reason reason=Stages) {
    if(!s.refused) {s.first=uint32_t(why);s.win=uint32_t(win);s.idx=uint32_t(i);s.sub=sub;s.slot=j;s.at=frame;}
    ++s.refused;
    return reason;
  };
  if(!p.t || !proven || !(p.r768<p.r274 && p.r274<p.ps31 && p.ps31<p.r812 && p.r812<a.size()))
     return veto(PkWhy::Range);
  const uint32_t start_copy=s.copy,start_cp=s.cp;
  auto interval=[&](size_t lo,size_t hi,Window part)->Reason {
    win=part;
    for(i=lo;i<hi;++i) {
      j=sub=~0u;
      const auto* cmd=get(i);
      if(!cmd)return veto(PkWhy::Null);
      using CT=decltype(cmd->type);
      // Must precede a.at(i): one G marker may have a synthetic kDraw record copied from the opener.
      // SH and other carriers can have kOther. Stage pointers are identity-only, take the captured generations.
      if(uint32_t(cmd->type)==63u) {
        ++s.carriers;
        const uint32_t offset=cmd->quest_ndp_first,n=cmd->quest_ndp_count;
        if(offset>list.size() || n>list.size()-offset)return veto(PkWhy::MemberRange);
        s.expected+=n;
        for(sub=0;sub<n;++sub) {
          j=~0u;
          const auto& d=list[offset+sub];
          const auto* lean=decode(d);
          if(!lean || !lean->material || !lean->texset)return veto(PkWhy::Stale);
          ++s.members;
          const auto& mat=*lean->material;
          const uint32_t mask=mat.used_texture_mask|mat.vertex_texture_mask;
          if((mask&~kAll26) || ((d.flags&quest_ndp::kFlagVsTex) && !mat.vertex_texture_mask))
            return veto(PkWhy::Material,Mask);
          uint32_t found=0;
          for(const auto& stage:lean->texset->stages) {
            j=stage.stage;
            if(j>=26u || (found&(1u<<j)))return veto(PkWhy::Tag,Mask);
            found|=1u<<j;
            if(!(mask&(1u<<j)))continue;
            ++s.slots;
            if(j>=16)++s.high;
            if(stage.generation==p.t || stage.packed_generation==p.t)return veto(PkWhy::CarrierT,Alias);
            if(!stage.generation || !stage.resource) {
              if(j>=16 || stage.state_handle || stage.resource || stage.generation || stage.packed_generation ||
                 stage.packed_source)return veto(PkWhy::Binding,Alias);
              ++s.empty;
              continue;
            }
            if(stage.packed_source && !stage.packed_generation)return veto(PkWhy::Packed,Alias);
          }
          if((found&mask)!=mask || (lean->texset->used_mask&mask)!=mask)return veto(PkWhy::Texset,Mask);
        }
        continue;
      }
      const auto& rec=a.at(i);
      if(cmd->type==CT::kDepthSurfaceHandoff || rec.kind==NdR4Kind::kHandoff) {
        const auto& h=cmd->depth_handoff_source;
        if(!h || !h->generation || h->generation==p.t || h->generation!=rec.handoff_source ||
           (h->packed_depth_source && (!h->packed_depth_source->generation || h->packed_depth_source->generation==p.t)))
          return veto(PkWhy::Handoff,Alias);
        continue;
      }
      if(cmd->type==CT::kResolve || rec.kind==NdR4Kind::kResolve) {
        if((cmd->resolve_destination && cmd->resolve_destination->generation==p.t) || rec.destination==p.t)
          return veto(PkWhy::Resolve,Alias);
        continue;
      }
      const bool draw=cmd->type==CT::kDrawPrimitive || cmd->type==CT::kDrawPrimitiveUp ||
                      cmd->type==CT::kDrawIndexedPrimitive;
      if(draw!=rec.IsDraw() || uint32_t(cmd->type)==62u)return veto(PkWhy::Opener);
      if(!draw)continue;
      ++s.draws;
      if(!cmd->pipeline_state || cmd->textures.size()!=26)return veto(PkWhy::Draw);
      const auto& pp=*cmd->pipeline_state;
      const uint32_t mask=cmd->used_texture_mask;
      if(mask&~kAll26)return veto(PkWhy::Material,Mask);
      // The shader's texture mask is allowed to omit or include extra inactive low stages across overrides.
      // An unrepresented VS fetch in the upper stages is not evidence of independence.
      const auto* vs=pp.vertex_shader_resource;
      const auto* ps=pp.pixel_shader_resource;
      if(vs && ((vs->used_texture_mask|vs->override_used_texture_mask)&~mask&0xffff0000u))
         return veto(PkWhy::Decl,Mask);
      if((ps?ps->hash:0ull)!=rec.ps)return veto(PkWhy::Role,Key);
      // Verified HDR VS1 and VS18 contain no image instructions. Neither is a
      // T reader, including under a guest key with an otherwise allowed PS.
      const bool no_reader=CxNoReaderVs(rec.vs) || (vs && CxNoReaderVs(vs->hash));
      if(no_reader) {
        if(!vs || vs->hash!=rec.vs || !CxVertexBinary(*vs))return veto(PkWhy::LightCode,Binary);
        if(vs->override_early_module || vs->override_late_module || vs->override_used_texture_mask)
          return veto(PkWhy::LightOverride,Override);
        if(vs->used_texture_mask || (mask&0xffff0000u))return veto(PkWhy::LightMask,Mask);
      }
      uint32_t low=0;
      for(uint32_t todo=mask;todo;todo&=todo-1) {
        j=uint32_t(std::countr_zero(todo));
        const uint32_t bit=1u<<j;
        ++s.slots;if(j>=16)++s.high;
        const auto& v=cmd->textures[j];
        if(!v) {
          if(j>=16 || pp.textures[j] || (rec.used_texture_mask&bit))return veto(PkWhy::Binding,Alias);
          ++s.empty;continue; // kGuestNull: guest handle and snapshot both absent. No active high nulls.
        }
        const auto gen=v->generation;
        if(!gen)return veto(PkWhy::Binding,Alias);
        if(v->packed_depth_source && (!v->packed_depth_source->generation ||
           v->packed_depth_source->generation==p.t))return veto(PkWhy::Packed,Alias);
        if(j<16) {
          low|=bit;
          if(!(rec.used_texture_mask&bit) || rec.tex[j]!=gen)return veto(PkWhy::Low,Mask);
        }
        if(cmd->temporal_scene_binding && cmd->temporal_scene_stage==j) {
          const auto& src=cmd->temporal_scene_binding->source;
          if(gen==p.t || !src || !src->generation || src->generation==p.t ||
             (src->packed_depth_source && (!src->packed_depth_source->generation ||
              src->packed_depth_source->generation==p.t)))return veto(PkWhy::Temporal,Alias);
        }
        if(gen!=p.t)continue;
        if(no_reader)return veto(PkWhy::Role,Alias);
        if(j>=16 || !ps || (rec.vs && (!vs || vs->hash!=rec.vs)))return veto(PkWhy::Stage,Alias);
        // Never admit an extra T reader, even on a whitelisted light. The proved inputs are
        // PS31 slot 0, the exact T slot per light, and the override GBufferTextureSampler2 at slot 0.
        if(part==Window::Copy) {
          if(i!=p.ps31 || rec.ps!=kNdR4Ps31 || j!=0)return veto(PkWhy::Role,Alias);
          ++s.copy;
        } else if(NdR4IsLightPs(rec.ps)) {
          const PkWhy role=PkLightProof(*cmd,rec,part,j,p.t);
          if(role!=PkWhy::Ok)return veto(role,Alias);
          ++s.lights;
          if(j==4)++s.lights14;
        }
        else if(part==Window::Tail && rec.ps==kPs && j==2)++s.cp; // retry already required exact Proof
        else if(part==Window::Tail && NdR4IsMode4Composite(rec.ps) && j==0)++s.comp;
        else return veto(PkWhy::Role,Alias);
        if constexpr(!std::is_same_v<Note,std::nullptr_t>) {
          if(part==Window::Prefix)return veto(PkWhy::Role,Alias);  // never widen the historical prefix
          if(part==Window::Tail && !note(cmd,j))return veto(PkWhy::Range);
        }
      }
      if(low!=rec.used_texture_mask)return veto(PkWhy::Phantom,Mask);
    }
    return Ok;
  };
  if(auto r=interval(p.r812+1,a.size(),Window::Tail);r!=Ok)return r;
  if(auto r=interval(p.r274+1,p.r812,Window::Copy);r!=Ok)return r;
  if(auto r=interval(0,p.r768,Window::Prefix);r!=Ok)return r;
  if(s.copy-start_copy!=1)return veto(PkWhy::NoCopy);
  if(s.cp-start_cp!=proven)return veto(PkWhy::NoProof);
  ++s.pass;
  return Ok;
}
} // cx12
