<p align="center">
  <img src="docs/header.svg" alt="Droidmony" width="880">
</p>

<p align="center">
  An app that runs HarmonyOS on Android phones, without root or a virtual machine.
</p>

<p align="center">
  <a href="https://droidmony.top/">Website</a> ·
  <a href="#getting-started">Getting started</a> ·
  <a href="#how-it-works">How it works</a> ·
  <a href="docs/building.md">Build</a> ·
  <a href="README.ja.md">日本語</a> ·
  <a href="README.zh.md">简体中文</a>
</p>

---

Droidmony starts HUAWEI's own HarmonyOS 7 on your Android phone. Its programs run directly on the phone's CPU, and Droidmony's runtime takes the kernel's place. Besides the HarmonyOS of the Pura 80 Ultra, it also runs the desktop one of the MateBook Pro.

> **Work in progress.** Expect rough edges. Snapdragon phones are supported; Mali and Immortalis GPUs are on trial: on a Xiaomi 15T Pro (Dimensity 9400+, Immortalis-G925) it starts, and the lock screen, the home screen and the settings are drawn right, and an Honor 30 Pro (Kirin 990 5G, Mali-G76 MP16) reaches the home screen and runs apps on HarmonyOS 4.2 (Linux 5.10). Other Mali phones are untested: [which Mali GPUs may work, and pictures](docs/mali.md).

## What it can do

- **Several containers.** Keep the phone's and the desktop's HarmonyOS side by side, each with its own apps and data.
- **GPU graphics.** The interface, its glass effects and WebGL are drawn by the phone's GPU, on 120 Hz screens too.
- **Sound, cameras, sensors and location.** HarmonyOS uses the phone's speaker, microphone, cameras, flashlight, vibration, motion sensors and GNSS location.
- **In step with your phone.** Network, SIM status, battery, screen brightness, clock and time zone follow Android.
- **Install `.hap` apps.** Unsigned ones too: Droidmony signs them on the phone.
- **Change what is inside.** Edit the model and serial number, open a root shell, read the logs, or start HUAWEI's own recovery.
- **Three-finger menu.** Swipe down for the on-screen PC keyboard, the performance overlay and power options. A button on the screen can open it too.

## Not supported yet

These are the next things to work on, in no fixed order. Help is welcome.

- **Some GPUs.** Phones with Xclipse have not been tried, and older Mali GPUs such as G57, G68, G77 and G78 cannot run HarmonyOS yet ([the list](docs/mali.md)). The PowerVR of the Pixel 10 (Tensor G5) is [on trial](docs/powervr.md), and so is the Maleoon 910 of HUAWEI's Kirin 9000S ([notes](docs/maleoon.md)).
- **Downloads from AppGallery, Themes, commercial Atomic Services, Petal Maps, and DroiTong.** AppGallery, the Themes app, commercial Atomic Services, and Petal Maps' online tiles/search ask for a hardware attestation certificate that only HUAWEI's own devices carry ([why](docs/appgallery.md)). Signing in with a HUAWEI ID works, unencrypted `.hap` files can be installed from Droidmony, and web or third-party map apps can be used instead. **DroiTong** hits the same attestation check and also relies on Huawei's kernel-level Android compatibility container (`anco_hmos`), so nesting Android inside a rootless HarmonyOS-on-Android container is not supported (Droidmony has already tried its best to optimize the experience — please install APKs directly on your Android host).
- **Calls and SMS.** The SIM's status is shown, but HarmonyOS cannot use it to call or text.
- **Bluetooth keyboards, mice and calls.** Headphones paired with Android appear as connected in HarmonyOS and play its sound. Keyboards and mice are only listed as paired there, and their input goes through Android. The microphone of headphones and calls over them do not work.
- **Paying with NFC.** HarmonyOS reads and writes NFC tags while Droidmony is in front, but it cannot act as a card.
- **Fingerprint.**
- **USB.** HarmonyOS does not see devices on the USB port; only keyboards and mice are passed on by Android. Debugging works over Wi-Fi only, and has not been tried in full.
- **Alarms while the phone sleeps.** HarmonyOS cannot wake Android.
- **System updates from inside HarmonyOS.** They have not been confirmed to work.
- **Camera modes.** Portrait, night and pro mode take the same picture as photo mode.
- **HDR.** It can be switched on, but is still on trial.
- **Several containers running at once.** You can keep many, but only one runs at a time.
- **Other models.** Only the firmware of the Pura 80 Ultra, the Pura 70 Pro+, the Mate X7, the MatePad Air, the MatePad Edge and the MateBook Pro has been tried.

## How it works

Each HarmonyOS process is an ordinary Linux process inside the app. What Android's kernel lacks, and the system calls an app may not make, are handled by Droidmony's runtime.

Graphics go to the phone's GPU through Mesa's Turnip driver (Adreno) or PanVK (Mali), with a layer added for HarmonyOS. Drivers of Droidmony's own connect the display, touch, sound, video, cameras, sensors, vibration, Wi-Fi and SIM to Android.

More in [docs/how-it-works.md](docs/how-it-works.md).

## Getting started

1. Download the APK from the [releases](https://github.com/NarYuki/Droidmony/releases/latest) and install it, or [build it yourself](docs/building.md).
2. Open Droidmony and lift the limits on battery and processes in its setup. HarmonyOS runs more than 100 processes.
3. Create a container. The app downloads the firmware from HUAWEI's server (13.6 GB for the Pura 80 Ultra, 7.1 GB for the Pura 70 Pro+, 15.6 GB for the Mate X7, 9.8 GB for the MatePad Air, 12.9 GB for the MatePad Edge, or 12 GB for the desktop), or takes an update package you already have.
4. Start it, and go through the setup guide.

Android 12 or newer, Linux 4.19 or newer, and at least 6 GB of physical RAM (8 GB or more recommended) are needed. Making a container needs 17 GB of free storage for the Pura 80 Ultra (about 11 GB kept after unpacking), 13 GB for the Pura 70 Pro+, 19.5 GB for the Mate X7, 16 GB for the MatePad Air, or 22 GB for the MatePad Edge or the desktop.

> **Why is the Pura 80 Ultra package (~13.6 GB) nearly twice the size of the Pura 70 Pro+ (~7.1 GB)?** HUAWEI's official HOTA zip for the Pura 80 Ultra bundles extra hardware-specific payloads that the Pura 70 Pro+ lacks: a 3.4 GB on-device `ai_model` partition, a 1.3 GB `anco_hmos` Android compatibility container image (plus ~417 MB of `anco_spec` overlays), and ~3.6 GB of Kirin NPU/ISP/GPU models (`aigc`, camera `cnnmodel` except `xtcode` colour styles, `smartisp`, `vendor/etc/models`, and Maleoon `super_cache`). Droidmony skips these during extraction, so the installed container takes only ~11 GB; if download size matters, you can pick the Pura 70 Pro+ (~7.1 GB) directly in the model selector.

## Taking part

Faults, requests and phone compatibility problems are welcome as [issues](https://github.com/NarYuki/Droidmony/issues/new/choose); questions and reports of phones that work normally belong in [discussions](https://github.com/NarYuki/Droidmony/discussions). [CONTRIBUTING.md](CONTRIBUTING.md) says how, also for pull requests. Translations into your language are welcome: [how to translate](docs/translating.md). Please report security problems [in private](SECURITY.md).

## Legal

Droidmony is an independent project, not affiliated with or endorsed by Huawei or Google. HarmonyOS, HUAWEI, Pura, MateBook and AppGallery are trademarks of Huawei; Android is a trademark of Google LLC. This repository contains no HUAWEI firmware.

The Android robot is reproduced or modified from work created and shared by Google and used according to terms described in the [Creative Commons 3.0 Attribution License](https://creativecommons.org/licenses/by/3.0/).

## License

[AGPL-3.0](LICENSE). Other people's work stays under its own license: [THIRD_PARTY.md](THIRD_PARTY.md).

## Acknowledgements

Droidmony was inspired by [iDroid](https://github.com/tiann/iDroid). Our heartfelt thanks to its authors.

The port to Mali GPUs is by [adamk324](https://github.com/adamk324). It builds on Mesa's PanVK and on the patches of [panvk-kbase-android](https://github.com/zenithblue-oss/panvk-kbase-android) for Arm's kernel driver.

Optional privileged bridging (such as system-level WLAN scanning and switching) uses RikkaApps' [Shizuku-API](https://github.com/RikkaApps/Shizuku-API), with [HSSkyBoy/Shizuku](https://github.com/HSSkyBoy/Shizuku) as the design reference and recommended Shizuku version.

## Star history

<a href="https://www.star-history.com/?repos=NarYuki%2FDroidmony&type=date&legend=top-left">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/chart?repos=NarYuki/Droidmony&type=date&legend=top-left&theme=dark">
    <img alt="Star history of Droidmony" src="https://api.star-history.com/chart?repos=NarYuki/Droidmony&type=date&legend=top-left" width="640">
  </picture>
</a>
