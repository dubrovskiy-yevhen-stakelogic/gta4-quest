// The GTA4NFG log tag (logcat GTA4NFG:W). Included by graphics_system.cpp inside rex::graphics::gta4_native
// through the first NFG .inc that needs it (quest/nfg/nfg_d5_rc.inc via nd_d5.inc, then quest/nfg/nfg_cvars.inc);
// #pragma once keeps one definition.
#pragma once

inline constexpr const char* kNfgLogTag = "GTA4NFG";
inline void NfgLog(const std::string& line) {
#if REX_PLATFORM_ANDROID
  __android_log_write(ANDROID_LOG_WARN, kNfgLogTag, line.c_str());
#else
  REXLOG_INFO("{}: {}", kNfgLogTag, line);
#endif
}
