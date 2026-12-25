// Q3SCOPY (quest/q3scopy/q3s_copy_logic.h -- what the lever does and why the bytes are the same). Included by
// graphics_system.cpp inside rex::graphics::gta4_native, after namespace tree1. The recorder thread only (no
// locks).
//
// debug.gta4.q3s_copy is read at the frame's start (Begin); RecordDepthSurfaceHandoff asks Want + Area right before
// its scope begins and, when both agree and the one-touch pipeline exists, begins the scope with load ops DONT_CARE
// and binds that pipeline. Unset / "0": Begin reads the property, nothing else runs, no line is printed.
namespace q3scopy {
static_assert(quest_q3scopy::kEmptyStencil == kForwardEmptySceneStencil &&
              quest_q3scopy::kCoveredStencil == kForwardCoveredSceneStencil,
              "q3s_copy_p8_ps.glsl exports the handoff's two stencil bytes (forward_stencil.h)");
struct State {
  quest_q3scopy::Mode mode{};  // the property's value at this frame's start
  bool on{};                   // this frame (A/B: phase 1 only)
  bool pipe_failed{};          // the one-touch pipeline could not be created: not asked for again
  bool fov{};                  // the scope Area looked at begins with the VRS rate map
  quest_q3scopy::Counts c{};
};
static State s;
inline void Begin(uint32_t frame){
  char buf[PROP_VALUE_MAX]={};
  const int len=__system_property_get(quest_q3scopy::kProp,buf);
  s.mode=quest_q3scopy::Parse(len,buf);
  // (q3s A/B: "ab" = on in phase 1 of the pair, quest/xr/q3s_ab.h; the REC token exists: the frame's Begin is past)
  s.on=quest_q3scopy::Resolve(s.mode,s.mode==quest_q3scopy::kAb && quest_q3s_ab::Q3sAbPhase(frame,quest_xr::DtRecToken()));
  ++s.c.frames;
  if(s.mode!=quest_q3scopy::kOff)++s.c.asked;
}
// The frame's end: a line every 120 frames in which the lever was asked for.
inline void End(){
  if(s.c.frames<120)return;
  char line[320];
  if(quest_q3scopy::Format(line,sizeof line,s.mode,s.c)>0)__android_log_print(ANDROID_LOG_WARN,"GTA4ND","%s",line);
  s.c={};
}
// A depth handoff about to record its scope (only called while the property asks for the lever).
inline bool Want(bool rebuild,bool single_sample,bool d3_frame,bool ext){
  ++s.c.handoffs;
  quest_q3scopy::In in{};
  in.on=s.on;in.ext=ext;in.rebuild=rebuild;in.single_sample=single_sample;in.d3_frame=d3_frame;in.pipe_failed=s.pipe_failed;
  const quest_q3scopy::Why why=quest_q3scopy::Decide(in);
  if(why!=quest_q3scopy::kTake){++s.c.why[why];return false;}
  return true;
}
// The stereo layer's treatment of that scope: taken only when the area is the whole target in both eyes.
inline bool Area(VkCommandBuffer command_buffer,const VkRenderingInfo& info,uint32_t width,uint32_t height){
  const quest_stereo::ScopeTreatment t=quest_stereo::GetScopeTreatment(command_buffer,info);
  const auto rect=[](const VkRect2D& a){return quest_q3scopy::Rect{a.offset.x,a.offset.y,a.extent.width,a.extent.height};};
  const quest_q3scopy::Why why=quest_q3scopy::AreaWhy(t.kind,t.multiview,rect(t.left_area),rect(t.right_area),width,height);
  if(why!=quest_q3scopy::kTake){++s.c.why[why];return false;}
  s.fov=t.foveated;
  return true;
}
inline void Taken(){++s.c.taken;if(s.fov)++s.c.fov;}
inline void PipeFailed(){
  ++s.c.why[quest_q3scopy::kWhyPipe];
  if(!s.pipe_failed)__android_log_print(ANDROID_LOG_WARN,"GTA4ND","Q3SCOPY pipeline creation failed: the lever stays off until the restart");
  s.pipe_failed=true;
}
} // namespace q3scopy
