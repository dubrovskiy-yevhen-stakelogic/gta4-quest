# The Vulkan driver proxy

Taken from andrewnakas/skate3-android (MIT), which carries it byte-identical
from AlanConstantino/skate3-pocket at `c9868d4`. The Quest build uses io.github.gta4.quest.DriverBridge and the system Vulkan driver.

`vendor/libadrenotools` is <https://github.com/bylaws/libadrenotools> (BSD-2)
at `8fae8ce254dfc1344527e05301e43f37dea2df80`, with `lib/linkernsbypass`
(<https://github.com/bylaws/liblinkernsbypass>) at
`aa3975893d83ef1bc84c321ec60c65fbf1287887`.

## How it takes over

librexruntime.so opens Vulkan by bare name (`rex::platform::lib_names::
kVulkanLoader`, used from `src/ui/vulkan/vulkan_instance.cpp`). The APK ships
this proxy as `libvulkan.so` in nativeLibraryDir; `DriverBridge` loads it with
`System.load` before SDL loads libmain.so, so the runtime's later
`dlopen("libvulkan.so")` returns the proxy. `nativeInit` verifies that with
`RTLD_NOLOAD`.

Native libraries must be extracted (`useLegacyPackaging = true`): the
adrenotools hook libraries `libmain_hook.so` and `libhook_impl.so` have to be
real files in nativeLibraryDir.
