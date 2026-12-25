// The VR steering of the GT2 VR port (DrivingController), copied VERBATIM from it.
//
// Source: sha256 e6599fa1f31a515cb2e34ea76538eef51555dc2d738edb7aaa546f9dc0f684c7. Pose from
// src/platform/xr/vr_rig.h (sha256
// 4f0b829410f4b93f4a3f0721fa70fc7bf3e8f13dd14761ca9de960bbf5d90587). The GT2 class is "Adapted from MiamiVR QuestDrivingVR.cpp"
// (Vice City Quest's car steering) plus the GT2 sensitivity curve / smoothing, toggle grip and wrist-twist mode.
//
// Changes against the original, ONLY to compile here (quest/vr/tests/vr_drive_gt2_oracle_tests.cpp proves the
// behaviour bit-identical to the original source compiled next to it):
//   - namespace gt2::vr -> gta4_gt2::vr;
//   - #include "platform/xr/vr_rig.h" replaced by its Pose struct (copied verbatim; vr_rig.h has nothing else used here);
//   - one read-only accessor DrivingController::GripDown (the XR thread's LB / RB grip ownership asks whether a squeeze
//     starting now could grab: GT2's own `!gripDown_`); it reads state, it changes nothing;
//   - C1: one setter DrivingController::SeedIdle, called by the glue only while NO hand holds, right before Update: it
//     sets GT2's idle wheel angle (and its smoothed output) to the car's current steering, so GT2's own grab rule
//     `reference = atan2 - physicalAngle_` starts the held wheel there instead of at 0 (GT2 has no stick to hand over
//     from; in GTA IV the stick steers until the grab). An Update without a grab puts physicalAngle_ back to 0 exactly
//     as before; uncalled (the oracle) nothing changes.
// Do not edit the code below by hand: re-copy it from the GT2 source and re-run the oracle test.
#pragma once
#include <array>
#include <optional>
#include <cmath>

namespace gta4_gt2::vr {
// ---- from src/platform/xr/vr_rig.h (verbatim) ----
// A rigid pose in the runtime's convention: metres, quaternion (x, y, z, w).
struct Pose {
    float position[3] = {0, 0, 0};
    float orientation[4] = {0, 0, 0, 1};
};
}  // namespace gta4_gt2::vr

// ---- src/platform/xr/vr_driving.h (verbatim below this line, namespace renamed) ----

namespace gta4_gt2::vr {
struct TrackedControllers {
    Pose gripPose[2], aimPose[2];
    bool gripValid[2]{}, aimValid[2]{};
    float grip[2]{}, trigger[2]{};
};
struct DrivingSettings {
    int mode = 0; // 0 stick, 1 virtual wheel, 2 motion
    int motionHand = 1;
    int sensitivity = 100; // Below 100: softer centre and smoothed virtual-wheel response at every turn size; full lock remains.
    int deadZonePercent = 3;
    bool toggleGrip = false; // Virtual wheel only; each hand latches independently.
    int wheelHeightCm = -28, wheelDistanceCm = 38, wheelRadiusCm = 18;
    // Runtime cockpit anchor in recentered tracking metres; never persisted.
    std::optional<std::array<float,3>> cockpitWheelCenter;
    bool authoredWheel = false;
    std::array<float,3> cockpitWheelAxis{0,0,1};
};
inline std::array<std::array<float,3>,3> DrivingWheelBasis(const DrivingSettings& s) {
    auto back=s.cockpitWheelAxis;
    float length=std::sqrt(back[0]*back[0]+back[1]*back[1]+back[2]*back[2]);
    if(!std::isfinite(length) || length<.001f)back={0,0,1};
    else for(auto& v:back)v/=length;
    std::array<float,3> right{back[2],0,-back[0]};
    length=std::sqrt(right[0]*right[0]+right[2]*right[2]);
    if(length<.001f)right={1,0,0};else for(auto& v:right)v/=length;
    return {right,{back[1]*right[2]-back[2]*right[1],back[2]*right[0]-back[0]*right[2],back[0]*right[1]-back[1]*right[0]},back};
}
inline std::array<float,3> DrivingWheelCenter(const DrivingSettings& s) {
    return s.cockpitWheelCenter.value_or(std::array<float,3>{0,s.wheelHeightCm*.01f,-s.wheelDistanceCm*.01f});
}
// Vice City Quest's car steering behavior, independent of its vehicle engine.
class DrivingController {
public:
    static constexpr float maxWheelAngle = 1.3962634f; // 80 degrees
    void Reset();
    float Update(const TrackedControllers& input, const DrivingSettings& settings, bool active, float elapsedSeconds = 1.f/90.f);
    float Angle() const { return physicalAngle_; }
    bool Grabbed(int hand) const { return grabbed_[hand]; }
    bool MotionCalibrated() const { return motionReferenceValid_; }
    bool GripDown(int hand) const { return gripDown_[hand]; } // gta4: read-only accessor (see the header comment)
    void SeedIdle(float angle, float steering) { if (!grabbed_[0] && !grabbed_[1] && std::isfinite(angle) && std::isfinite(steering)) { physicalAngle_ = std::fmax(-maxWheelAngle, std::fmin(maxWheelAngle, angle)); steering_ = std::fmax(-1.f, std::fmin(1.f, steering)); } } // gta4: C1 idle seed (see the header comment)
private:
    float steering_ = 0;
    int mode_ = -1, hand_ = -1;
    bool toggleGrip_ = false;
    bool grabbed_[2]{}, gripDown_[2]{}, angleValid_[2]{}, spokeUsable_[2]{};
    float reference_[2]{}, continuous_[2]{};
    bool twoValid_ = false, motionReferenceValid_ = false;
    float twoReference_ = 0, twoContinuous_ = 0, physicalAngle_ = 0;
    float motionReference_[4]{0,0,0,1}, motionAxis_[3]{0,0,1};
};
// Trigger hysteresis: one menu step per squeeze, rearmed by release.
class MenuTriggers {
public:
    void Begin(float left, float right) { down_ = {left > .2f, right > .2f}; }
    int Update(float left, float right) {
        const float values[2] = {left, right}; int result = 0;
        for (int h = 0; h < 2; ++h) {
            if (values[h] <= .2f) down_[h] = false;
            else if (values[h] >= .65f && !down_[h]) { down_[h] = true; result += h == 0 ? -1 : 1; }
        }
        return result;
    }
private:
    std::array<bool, 2> down_{};
};
}
