# Maleoon: HUAWEI's Kirin 9000S

The Mate 60, Pura 70, Mate X5 and their successors have a GPU of HUAWEI's own, the Maleoon. Mesa has no driver for it. As with the [PowerVR](powervr.md) of the Pixel 10, Droidmony takes the driver Android has (HarmonyOS 4.2 is an Android 12): HarmonyOS' Vulkan calls go over a bridge to a small Android program of the app (`drivers/vkbridge/`). Nothing has to be copied from the phone, and no root is needed.

## Tried on

| Phone | Android's GPU driver | By | What works |
|---|---|---|---|
| ALN-AL10 (Mate 60 Pro series), Kirin 9000S, Maleoon 910, HarmonyOS 4.2, kernel 5.10.43 | Vulkan 1.2.231 | [seagaruda](https://github.com/seagaruda) | HarmonyOS 7.0.0.130 (Pura 70 Pro+): start, home screen, videos on the web, camera |

No other phone has been tried, and nobody has measured how fast it draws. Much of it was written from what the driver of another Mate 60 Pro says of itself (1005.78, Vulkan 1.2.309) and tried on a computer, with a software driver that was given the same extensions and nothing else.

## What is different from the PowerVR

| The driver has no | What takes its place |
|---|---|
| import of dma-bufs | Every buffer of HarmonyOS' is made by the app as a buffer of Android's, and lent to the program that draws (`native/screen.cc`, `drivers/vkbridge/lent.h`). HarmonyOS goes on naming it by its dma-buf |
| import of a program's memory | Memory that a program maps is a buffer of Android's, too: plain bytes. A short trial at the start tells whether processor and GPU see each other's writes at once; if not, the bridge looks after the processor's caches, and if that does not work either, everything is copied, slowly |
| push descriptors | The blur names its pictures in ordinary sets (`drivers/vulkan/blur.h`) |
| dynamic rendering, the only way in which OpenGL (Mesa's zink: web pages, many games) draws | The bridge makes render passes and framebuffers of it (`drivers/vkbridge/passes.h`) |
| empty descriptors, `maintenance5`, instance divisors, transform feedback | zink does without them (`drivers/mesa/mesa.patch`). A divisor above 1 is taken for 1; what is captured is written by the vertex shader, or not at all if that may not write |
| `VK_EXT_provoking_vertex` (the driver 1.2.231) | zink would add a geometry shader to every draw, only so that flat colours come from a triangle's last corner. It does not here: they come from the first |
| a vertex shader with eight attributes, as Skia draws rounded corners with | zink named the capability `ShaderLayer` for it, because the eighth attribute has the number that the layer has elsewhere. The driver then makes no pipeline (-1), and what is drawn with it is missing |
| `vkCmdBindVertexBuffers2`, which came with extended dynamic state | zink bound the corners of every draw with it, dynamic state or not. The bridge had no such call to make, gave up the whole command buffer, and zink took the device for lost at the first draw and never drew again: every web page stayed black. Without dynamic state it is `vkCmdBindVertexBuffers` now, and the bridge leaves out only the one command that a driver does not have |
| indifference to a picture's layout, which Mesa's own drivers have | zink keeps every picture in the one layout that is good for all (`GENERAL`), as it does on an Adreno. The web engine draws tiles in one thread and puts them together in another, and zink, which counts for both together, let the second read a tile in a layout that it was not in |
| anything known about files for work that waits for a later signal | HarmonyOS waits for each picture until Android has shown it. That costs smoothness |

This driver has no extended dynamic state either, and zink's way for that is hardly taken anywhere else. It read past the end of an array for strips, fans and patches (`zink_draw.cpp`), and a depth test that always passes stayed a "less or equal" after the first draw (`zink_state.c`).

**OpenGL ES** was tried with Khronos' conformance tests ([dEQP](https://github.com/KhronosGroup/VK-GL-CTS)) over the bridge, on a computer, with a software driver that has what the one of the Mate 60 Pro has and nothing else: all 17 165 cases of OpenGL ES 2, all 44 805 of OpenGL ES 3, every third of the 37 802 of OpenGL ES 3.1. None of them ended the program. What fails is what this driver cannot do: transform feedback (and what is tested with it), a colour for the border of a picture read with `textureGather`, divisors above 1, flat colours from the last corner, wide lines to the letter. The phone's own compiler and GPU were not asked by that, and that software driver still had the calls of extensions it did not name: the missing `vkCmdBindVertexBuffers2` went unnoticed. A driver for such tests has to hide the calls, too.

HarmonyOS is not told that the GPU is HUAWEI's: it is made for that GPU with HUAWEI's own driver, and might count on more than Android's has. It hears of a `PowerVR D-Series (Android GPU 910)`, as with a Pixel 10. The name matters: told to draw with Vulkan, the web engine ends the program if a GPU with PowerVR's number has another one.

Video and camera pictures have no format that both sides know. They are given to the driver as a linear image. The app asks the driver how long it makes the rows of one and at what addresses it puts the second plane, and HarmonyOS' allocator does the same (`uv_at` in `drivers/link.h`): the Maleoon reads the colours from the next multiple of 4096 bytes behind the brightness, whatever lies there. A film of 1260x2844, the one of the start, had them 2048 bytes before that, and a green stripe from top to bottom. The driver 1.2.231 does not say what such a buffer is good for (-1000072003) if it is asked for the format as well, which plain bytes do not have.

## The compiler

The driver compiles shaders inside the program that draws, and its compiler follows null pointers of its own: one shader that it does not like, and the program is gone. Known is that it dies of geometry and tessellation shaders whose position, size of points and distances to planes are variables of their own, as Mesa writes them, and not in a block, as glslang does. The bridge puts them into one (`drivers/vkbridge/corners.h`).

Of what else it dies nobody knows yet. So a fault in there ends only the call (`drivers/vkbridge/net.h`): the pipeline is made with shaders that draw nothing, something is missing in the picture, and the log has the shaders. `tools/shaders.py` makes files of them. After twelve such faults, or if the compiler does not come back from a later call, the program ends as before.

## When it does not work

**It stops at about 8 %, before anything is drawn.** That is no matter of the GPU. HarmonyOS' programs sign their return addresses with the processor's B key, and on the kernel of HarmonyOS 4.2 a forked child has another one, so that the child ends with SIGILL (`signal : 4` in `kmsg`) as soon as it returns ([#250](https://github.com/NarYuki/Droidmony/issues/250), a Kirin 9000WE; the same on a Mate 60 Pro). #247 helps where the kernel advertises the keys (PACA). The Kirin 9000S checks with the B key and does not advertise it, so that nothing was done there. Now the runtime tries whether a key is on (`pac_setup` in `runtime/filter.cc`) and lets a program go on after such a SIGILL (`tests/pac.cc`). The second line of `rt.log` says what was found: `msh: pac ... keys=3 fork=7` is both keys, and another B key in a child; `msh: fpac-fix` names the programs that were helped and counts how often.

**Services of HarmonyOS' end now and then, many at once, or all of HarmonyOS starts anew.** That was the other half of the same: the kernel has the keys on again for a while, it seems after a processor has slept. What is signed then and returned from later goes to an address that still has its signature (`SIGSEGV(SEGV_MAPERR)@0x005489f28ac4a768`, the same in `lr` and `pc`; all of the 23 crashes of a day on the Mate 60 Pro). Most functions notice it before they return, because HarmonyOS' compiler keeps the address mixed with a secret and compares (`SIGTRAP(TRAP_BRKPT)`, an `lr` with a signature; four programs at the same moment a day later, among them `samgr`, without which HarmonyOS does not go on). The runtime takes the signature off and the program goes on (`on_fault` in `runtime/filter.cc`; `pac-ret` in `rt.log`).

**HarmonyOS starts anew when one comes back to it, or its start fails while one is elsewhere.** HUAWEI's phones stop an app soon after another one is in front, the service and its notification notwithstanding, and let it run for a second once a minute. HarmonyOS' programs are processes of their own and ran on; one that needed the app waited for it, and HarmonyOS' watchdog ended it after some seconds, at last with the whole system (`sysfreeze-render_service` among the crashes). Now HarmonyOS rests as long as the phone has stopped the app, and goes on when one comes back (`runtime/rest.cc`; `rt.log` says when and for how long). To have it run in the background, music for instance, the phone's settings are needed: app launch managed by hand with activity in the background allowed, no battery optimisation, and the app's card locked among the recent ones.

Droidmony's exported logs have it all. `gpu.log` is new, and is written even where the phone keeps an app's lines out of Android's log:

| Line in `gpu.log` | What it says |
|---|---|
| `memory used together: cached and coherent` | the fastest way works; `NOT possible, everything is copied`: the slow one |
| `GPU Maleoon 910 (vendor=0x19e5 ...) ... lent=1` | the driver was opened, and gets lent buffers |
| `buffer 1260x2720, Android's format 1 ...: imported (0)` | a buffer of HarmonyOS' has reached the driver; `NOT imported (-1000072003)`: the driver does not take it |
| `draws for com.huawei.hmos.browser (8129)` | the program of HarmonyOS' that this worker (`vk` and its number) draws for |
| `first picture: 1 layers` | HarmonyOS' picture is on its way to the panel |
| `look 57, layer 0 of 2: ...: ffffffff ...` | one layer lies under another (a web page, a film), and this is what each of them holds at 24 places of the screen, four across and six down: red, green, blue, alpha. Where a page is black, either its own layer is (`000000ff`), or the one over it has no hole there (an alpha that is not `00`) |
| `linear image ... which does NOT fit` | a video picture will be skewed, or show a margin or a green stripe |
| `shader NOT taken`, `graphics pipeline NOT made` | the driver's compiler does not know what the shader asks for; the numbers are SPIR-V's capabilities. The first three pipelines are written down, too (lines `spv ...`) |
| `the corners of a geometry or tessellation shader are gathered in a block` | a shader was rewritten before the compiler got it |
| `the phone's shader compiler ended with signal 11 at a graphics pipeline` | and the program went on; what this pipeline draws is missing. The lines `spv ...` after it are the shaders |
| `entry unavailable vkCmd...` | the driver has no such command. It was left out, and something may be missing in the picture |
| `worker ... ended by signal 11` | the driver crashed |

With the parameter `msh.layers` set to `0` (the container's page, its parameters; it counts at once) render_service puts the layers together itself. If a black page appears then, it was lost on the way from its layer to the panel, and not while it was drawn.

`/data/log/mesa.log` in the container (in the exported logs, too) says why a program of HarmonyOS' could not use the GPU.

## Learnt from

That Maleoon's driver imports Android's buffers and nothing else, that its buffers have a second file with notes, and that its compiler turns shaders down that name the capabilities `...ArrayDynamicIndexing`, was found out by [MaliBridge](https://github.com/ASEbrahim/MaliBridge) and [iDroid](https://github.com/tiann/iDroid). What MaliBridge says of Arm's compiler and geometry shaders was the key to the one here, which dies at the same address. [maleoon13](https://github.com/rrtt217/maleoon13-fcl-plugin) has the same driver 1.2.231 and lists more that its compiler dies of (64-bit integers, atomic floats, `demote`, `terminate`); the driver does not offer any of that by itself. The bridge itself is [lijy91's](https://github.com/NarYuki/Droidmony/pull/51). [#209](https://github.com/NarYuki/Droidmony/pull/209) tries the other way: HUAWEI's own driver out of the firmware, on the phone's kernel driver.
