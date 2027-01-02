# Why AppGallery cannot download apps

[简体中文](appgallery.zh.md) · [日本語](appgallery.ja.md)

> Note: The [Chinese version](appgallery.zh.md) is the authoritative reference for this document and contains additional technical detail.

Inside a Droidmony container, signing in with a HUAWEI ID and using Cloud in Settings usually works, but the built-in AppGallery still reports an account sign-in error and cannot download or install apps.

This is not caused by a few missing device properties or local hooks. HarmonyOS's official app distribution pipeline relies on HUAWEI hardware security (TEE) and proprietary kernel capabilities across three layers: **device attestation**, **download request signing**, and **application code encryption**.

## 1. HUKS anonymous attestation fails Huawei's cloud check

Droidmony implements HarmonyOS's keystore engine (HUKS) in software under `chip/`. When a container is created, `Chip.kt` generates a local self-signed certificate chain whose issuer is explicitly named `msh software attestation (not a Huawei device)`, stored in `root/dev/msh_tee/huks/`.

When AppGallery or HMS components verify device authenticity, they call HUKS anonymous key attestation (`anonAttestKeyItem`), which contacts Huawei's cloud attestation service via DCM to exchange the local chain for a three-certificate anonymous chain. Huawei's servers only trust device keys and root CAs provisioned in genuine HUAWEI TEE hardware at the factory, so the container's self-signed chain is rejected.

In addition, vendor-specific HUKS interfaces used by HMS (such as `HuksHdiWrapData` and `HuksHdiUnwrapData` in `chip/root_key.c`) and most TEE calls (`chip/teec.c`, which only handles developer mode) have no hardware backing in the container, further breaking AppGallery's local initialization and account sync.

## 2. Download request signing (TSMS) binds hardware and official package identity

Native HarmonyOS download endpoints (such as `client.fetchHarmonyFiles`) do not return package URLs based on model strings or User-Agent headers alone. Each request requires a TSMS access credential and an HMAC-SHA256 signature (`x-msg-ak`, `x-msg-signature`):

1. The client uses the cloud-issued HUKS anonymous attestation chain to request a credential and wrapped signing keys from TSMS.
2. TSMS binds the caller's attested package name and signing identity into the issued credential.
3. The store backend verifies both the signature and that the caller is Huawei's officially signed `com.huawei.hmsapp.appgallery`.

Because of this binding, even a third-party helper app running on an unrooted genuine HUAWEI phone cannot relay or sign downloads for Droidmony: while the helper can obtain a valid TSMS key on the real phone, the store rejects its download requests for identity mismatch (`rtnCode=634001`), and cross-process calls to AppGallery's own download services are blocked by component visibility and UID checks.

## 3. System-level application code encryption (`codeProtect`)

Developers publishing to AppGallery can enable HarmonyOS application encryption (used by most mainstream commercial apps). AppGallery encrypts the package's Ark bytecode (`.abc`) with AES before distribution:

- **At install time**: AppGallery negotiates the decryption key with Huawei's servers through `@hms:security.codeProtect` and a Trusted Application (TA) inside the device's TEE, where the key remains stored.
- **At runtime**: The `.abc` file stays encrypted on disk and is decrypted on demand, page by page in memory, by Huawei's kernel.

Droidmony runs HarmonyOS processes directly on an unmodified Android kernel, with neither Huawei's `codeProtect` TEE TA nor kernel-level page decryption. Even if an encrypted `.hap` file is obtained through another channel, it cannot be decrypted or launched inside the container.

## Other built-in apps affected by the same check

Several other built-in HarmonyOS apps also appear to have "network errors" inside a container for the same reason:

- **Petal Maps (`com.huawei.hmos.maps.app`, `com.huawei.hms.mapservice`)**: Even when container GNSS positioning works, map tiles stay blank and search/geocoding/offline-map requests fail. Its map tile (`v3`), site search, and offline-map endpoints request `com.huawei.hms.mapservice` credentials via `OUCS`/`TSMS`, failing on the same HUKS anonymous attestation check (`OUCS 631008` / `HUKS 12000012`) and getting `401` (`010017` / `App authentication failed`) from the server. Use web maps in the browser or an unencrypted third-party native HarmonyOS map `.hap` that does not depend on Huawei Map Kit/TSMS.
- **Themes app (#407, #85)**: Downloading themes fails for the same reason as AppGallery — the theme store endpoints verify device attestation and signing identity through HUKS/TSMS.
- **Commercial Atomic Services (#428)**: Atomic Services distributed through Huawei's cloud/store pipeline rely on HUKS anonymous attestation, store delivery, and (where enabled) `codeProtect` encryption, so commercial Atomic Services cannot run inside the container.
- **DroiTong (`com.droi.tong`)**: Fails for **two** reasons. First, its cloud version-check and search APIs directly call `huks.anonAttestKeyItem()` and fail Huawei's attestation check. Second, DroiTong is HarmonyOS's **Anco Android compatibility container**, which requires the skipped ~1.2 GB `anco_hmos` firmware partition plus Huawei's proprietary `virt_service` and kernel-level container support. Droidmony already runs on Android and cannot nest Huawei's kernel-level Android container inside itself — run Android APKs directly on the host Android system instead.
- **Other HMS services & security-sensitive apps**: Services such as `com.huawei.hmos.location:core` cloud config (which does not affect host GNSS bridging) and banking, payment, or digital-certificate apps that require device attestation or TEE apps fail for the same reason.

## Why common workarounds do not work

| Idea | Works? | Why |
|---|---|---|
| Spoofing model, serial number, or adding UDID system parameters | No | May silence some local device-info errors, but cannot pass Huawei cloud verification of the hardware certificate chain |
| Copying AppGallery or certificates from the DevEco Studio emulator | No | The official emulator neither ships AppGallery nor carries genuine device attestation certificates |
| Relaying signing requests over LAN through an unrooted HUAWEI phone | No | TSMS binds credentials to AppGallery's official package signature; third-party helpers are rejected (`634001`) and cannot invoke AppGallery's download services |
| Importing genuine HUAWEI device keys or forging certificates | No | Hardware private keys are protected inside TEE; Droidmony does not accept genuine device keys or forged certificates ([`CONTRIBUTING.md`](../CONTRIBUTING.md)); and encrypted apps still could not be decrypted |

## How to install apps today

Use **unencrypted** native `.hap` or `.app` packages:

- Install them directly from Droidmony's Apps page. Unsigned packages are signed on the phone by `Signer.kt` and added to the container's trusted publisher list automatically.
- If a package is already signed with your own debug or release certificate, you can keep its original signature and import your public root CA certificate if needed.
- Developers can build unencrypted `.hap` packages with DevEco Studio, and users can install unencrypted open-source native HarmonyOS packages published by the community.

## Checking the logs and common questions

- **Is it this limitation?** Open the container's Logs page, choose the HarmonyOS log, try the app again, and search for `appgallery`, `huks`, `attest`, `dcm`, `OUCS`, `631008`, `12000012`, or `teec`. Errors there are the expected result described above, so there is no need to open a new issue. If other parts of HarmonyOS fail too, save all logs and report it on GitHub.
- **Will AppGallery work in the future?** Not as long as it requires a certificate that only HUAWEI's own devices carry. Clearing AppGallery's data, signing in again or making a new container does not change that.
- **Is anything else affected?** Yes — notably built-in **Petal Maps** (map tiles, search, and offline downloads require `OUCS`/`TSMS` credentials), **Themes app** (#407, #85), **commercial Atomic Services** (#428), **DroiTong** (uses `anonAttestKeyItem` on its cloud APIs and also depends on Huawei's kernel-level `anco_hmos` Android container), and other features or apps (such as payment and banking apps) that rely on HUKS anonymous attestation, HUAWEI's device security services, or TEE apps.
- **Installing signed packages:** a signed package is first installed with its original signature. If HarmonyOS does not trust it, Droidmony signs it again on the phone, unless "Keep original signature" is turned on. Debug-signed packages need the container's UDID in their profile and developer mode turned on.

For the full explanation and references, see the [Chinese version](appgallery.zh.md).
