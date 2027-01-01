# Maleoon: HUAWEI's Kirin 9000S and later

The Mate 60, Pura 70, Mate X5 and their successors have a GPU of HUAWEI's own, the Maleoon. Mesa has no driver for it. As with the [PowerVR](powervr.md) of the Pixel 10, Droidmony takes the driver Android has (HarmonyOS 4.2 is an Android 12): HarmonyOS' Vulkan calls go over a bridge to a small Android program of the app (`drivers/vkbridge/`).

**This is an experiment that one phone has run so far.** It was written from what the driver of a Mate 60 Pro says of itself (driver 1005.78, Vulkan 1.2.309) and tried on a computer, with a software driver that was given the same extensions and nothing else. On 2027-01-01 HarmonyOS 7 (Pura 70 Pro+, 7.0.0.130) got into the system on a phone of the Mate 60 Pro series with HarmonyOS 4.2, by its owner's word. Its driver is an older one (Vulkan 1.2.231). There, programs that draw with OpenGL ended (a video on the web), and the camera showed no picture. Both causes were in its log and are dealt with below, and by its owner's word videos and the camera work there since (commit a0b3834). How fast it draws and a long run have not been looked at.

## What is different from the PowerVR

| The driver has no | What takes its place |
|---|---|
| import of dma-bufs | Every buffer of HarmonyOS' is made by the app as a buffer of Android's, and lent to the program that draws (`native/screen.cc`, `drivers/vkbridge/lent.h`). HarmonyOS goes on naming it by its dma-buf |
| import of a program's memory | Memory that a program maps is a buffer of Android's, too: plain bytes. A short trial at the start tells whether processor and GPU see each other's writes at once; if not, the bridge looks after the processor's caches, and if that does not work either, everything is copied, slowly |
| push descriptors | The blur names its pictures in ordinary sets (`drivers/vulkan/blur.h`) |
| dynamic rendering, the only way in which OpenGL (Mesa's zink: web pages, many games) draws | The bridge makes render passes and framebuffers of it (`drivers/vkbridge/passes.h`) |
| empty descriptors, `maintenance5`, instance divisors, transform feedback | zink does without them (`drivers/mesa/mesa.patch`). A divisor above 1 is taken for 1; what is captured is written by the vertex shader, or not at all if that may not write |
| `VK_EXT_provoking_vertex` (the driver 1.2.231) | zink would add a geometry shader to every draw, only so that flat colours come from a triangle's last corner. It does not here: they come from the first |
| anything known about files for work that waits for a later signal | HarmonyOS waits for each picture until Android has shown it. That costs smoothness |

This driver has no extended dynamic state either, and zink's way for that is hardly taken anywhere else. It read past the end of an array for strips, fans and patches (`zink_draw.cpp`), and a depth test that always passes stayed a "less or equal" after the first draw (`zink_state.c`).

**OpenGL ES** was tried with Khronos' conformance tests ([dEQP](https://github.com/KhronosGroup/VK-GL-CTS)) over the bridge, on a computer, with a software driver that has what the one of the Mate 60 Pro has and nothing else: all 17 165 cases of OpenGL ES 2, all 44 805 of OpenGL ES 3, every third of the 37 802 of OpenGL ES 3.1. None of them ended the program. What fails is what this driver cannot do: transform feedback (and what is tested with it), a colour for the border of a picture read with `textureGather`, divisors above 1, flat colours from the last corner, wide lines to the letter. The phone's own compiler and GPU were not asked by that.

HarmonyOS is not told that the GPU is HUAWEI's: it is made for that GPU with HUAWEI's own driver, and might count on more than Android's has.

Video and camera pictures have no format that both sides know. They are given to the driver as a linear image. The app asks the driver how long it makes the rows of one and at what addresses it puts the second plane, and HarmonyOS' allocator does the same: the Maleoon reads the colours from the next multiple of 4096 bytes behind the brightness, whatever lies there. A film of 1260x2844, the one of the start, had them 2048 bytes before that, and a green stripe from top to bottom. The driver 1.2.231 does not say what such a buffer is good for (-1000072003) if it is asked for the format as well, which plain bytes do not have.

## The compiler

The driver compiles shaders inside the program that draws, and its compiler follows null pointers of its own: one shader that it does not like, and the program is gone. Known is that it dies of geometry and tessellation shaders whose position, size of points and distances to planes are variables of their own, as Mesa writes them, and not in a block, as glslang does. The bridge puts them into one (`drivers/vkbridge/corners.h`).

Of what else it dies nobody knows yet. So a fault in there ends only the call (`drivers/vkbridge/net.h`): the pipeline is made with shaders that draw nothing, something is missing in the picture, and the log has the shaders. `tools/shaders.py` makes files of them. After twelve such faults, or if the compiler does not come back from a later call, the program ends as before.

## When it does not work

**It stops at about 8 %, before anything is drawn.** That is no matter of the GPU. HarmonyOS' programs sign their return addresses with the processor's B key, and on the kernel of HarmonyOS 4.2 a forked child has another one, so that the child ends with SIGILL (`signal : 4` in `kmsg`) as soon as it returns ([#250](https://github.com/NarYuki/Droidmony/issues/250), a Kirin 9000WE; the same on a Mate 60 Pro). #247 helps where the kernel advertises the keys (PACA). The Kirin 9000S checks with the B key and does not advertise it, so that nothing was done there. Now the runtime tries whether a key is on (`pac_setup` in `runtime/filter.cc`) and lets a program go on after such a SIGILL (`tests/pac.cc`). The second line of `rt.log` says what was found: `msh: pac ... keys=2 fork=6` is the B key alone, another one in a child; `msh: fpac-fix` names the programs that were helped and counts how often. `programs.txt` shows where each program waits at the moment the logs are saved.

**Services of HarmonyOS' end now and then, many at once, or all of HarmonyOS starts anew.** That was the other half of the same: the kernel has the keys on again for a while, it seems after a processor has slept. What is signed then and returned from later goes to an address that still has its signature (`SIGSEGV(SEGV_MAPERR)@0x005489f28ac4a768`, the same in `lr` and `pc`; all of the 23 crashes of a day on the Mate 60 Pro). Most functions notice it before they return, because HarmonyOS' compiler keeps the address mixed with a secret and compares (`SIGTRAP(TRAP_BRKPT)`, an `lr` with a signature; four programs at the same moment a day later, among them `samgr`, without which HarmonyOS does not go on). The runtime takes the signature off and the program goes on (`on_fault` in `runtime/filter.cc`; `pac-ret` in `rt.log`).

**HarmonyOS starts anew whenever one comes back to it.** HUAWEI's phones stop an app soon after another one is in front, the service and its notification notwithstanding. HarmonyOS' programs are processes of their own and run on; the next one that needs the app waits for it, and HarmonyOS' watchdog ends it after some seconds, at last with the whole system (`sysfreeze-render_service` among the crashes; seen on the Mate 60 Pro with HarmonyOS 4.2 after less than a minute). What helps is in the phone's settings: app launch managed by hand with activity in the background allowed, no battery optimisation, and the app's card locked among the recent ones.

Droidmony's exported logs have it all. `gpu.log` is new, and is written even where the phone keeps an app's lines out of Android's log:

| Line in `gpu.log` | What it says |
|---|---|
| `memory used together: cached and coherent` | the fastest way works; `NOT possible, everything is copied`: the slow one |
| `GPU Maleoon 910 (vendor=0x19e5 ...) ... lent=1` | the driver was opened, and gets lent buffers |
| `buffer 1260x2720, Android's format 1 ...: imported (0)` | a buffer of HarmonyOS' has reached the driver; `NOT imported (-1000072003)`: the driver does not take it |
| `first picture: 1 layers` | HarmonyOS' picture is on its way to the panel |
| `linear image ... which does NOT fit` | a video picture will be skewed, or show a margin or a green stripe |
| `shader NOT taken`, `graphics pipeline NOT made` | the driver's compiler does not know what the shader asks for; the numbers are SPIR-V's capabilities |
| `the corners of a geometry or tessellation shader are gathered in a block` | a shader was rewritten before the compiler got it |
| `the phone's shader compiler ended with signal 11 at a graphics pipeline` | and the program went on; what this pipeline draws is missing. The lines `spv ...` after it are the shaders |
| `worker ... ended by signal 11` | the driver crashed |
| `Android had stopped this app for 540 s` | see "HarmonyOS starts anew" above; `now/ends.txt` has what Android says about the times it ended the app |

`/data/log/mesa.log` in the container (in the exported logs, too) says why a program of HarmonyOS' could not use the GPU.

## Learnt from

That Maleoon's driver imports Android's buffers and nothing else, that its buffers have a second file with notes, and that its compiler turns shaders down that name the capabilities `...ArrayDynamicIndexing`, was found out by [MaliBridge](https://github.com/ASEbrahim/MaliBridge) and [iDroid](https://github.com/tiann/iDroid). What MaliBridge says of Arm's compiler and geometry shaders was the key to the one here, which dies at the same address. [maleoon13](https://github.com/rrtt217/maleoon13-fcl-plugin) has the same driver 1.2.231 and lists more that its compiler dies of (64-bit integers, atomic floats, `demote`, `terminate`); the driver does not offer any of that by itself. The bridge itself is [lijy91's](https://github.com/NarYuki/Droidmony/pull/51). [#209](https://github.com/NarYuki/Droidmony/pull/209) tries the other way: HUAWEI's own driver out of the firmware, on the phone's kernel driver.
