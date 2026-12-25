/* Q3S PROFILE: the property shim.
 *
 * FORCE-INCLUDED (-include) into every translation unit of the targets rexui, rexgpu-gta4-native and LibertyRecomp
 * (cmake: gta4_quest_q3s_prop_shim(<target>), quest/q3sprof/q3s_prop_shim.cmake), Android builds only. From here on
 * every __system_property_get(name, value) of the unit is q3s_prop_get(name, value) (quest/q3sprof/q3s_prop.cpp, in
 * librexruntime.so): the real system property first - a non-empty one always wins -, else, on a Quest 3S with the
 * profile on, the value of quest/q3sprof/q3s_profile_table.h. With the profile off it is the real call and nothing else.
 *
 * C and C++; no other dependency. The real declaration is seen first, under its own name; a later
 * #include <sys/system_properties.h> is a no-op (include guard). The coverage proof: quest/q3sprof/tests/
 * q3s_prop_coverage.py. A unit that must call the real function: #undef __system_property_get (q3s_prop.cpp does). */
#ifndef GTA4_QUEST_Q3S_PROP_H_
#define GTA4_QUEST_Q3S_PROP_H_

#if defined(__ANDROID__)

#include <sys/system_properties.h>

#ifdef __cplusplus
extern "C" {
#endif

/* __system_property_get's contract: `value` has PROP_VALUE_MAX bytes, gets the text and its NUL; returns the length
 * (0 = unset or empty). Callable from any thread and from static initializers of any library (no dynamic init). */
__attribute__((visibility("default"))) int q3s_prop_get(const char* name, char* value);

#ifdef __cplusplus
}
#endif

#define __system_property_get q3s_prop_get

#endif /* __ANDROID__ */

#endif /* GTA4_QUEST_Q3S_PROP_H_ */
