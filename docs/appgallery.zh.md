# 为什么无法从 AppGallery 下载应用程式

[English](appgallery.md) · [日本語](appgallery.ja.md)

> 本文档以中文版为基准。其他语言版本为摘要译本，如有出入请以本页为准。

在 Droidmony 容器中，系统设置里的 HUAWEI ID 与云端空间通常可以正常登录，但内置的华为应用市场（AppGallery）仍会提示账号登录异常、无法获取登录账号，也无法下载或安装应用程式。

这不是漏改几个设备参数或缺少某个本地 Hook 实作的问题，而是 HarmonyOS 的官方应用分发链路在**设备硬件证明、下载请求签名、应用代码加密**三道关卡上，深度依赖华为真机的可信执行环境（TEE）与专属内核能力。本文整理了目前的技术原理、社区排查结果，以及为什么常见绕过构想无法落地。

**一句话总结：** AppGallery 需要一张只有华为真机出厂时才会写入安全芯片的证书，Droidmony 没有、也不会去伪造这张证书，所以无法从 AppGallery 登录下载；要在容器里使用应用程式，请直接安装未加密的 `.hap` / `.app` 套件。

## 现象对照：为什么系统账号能登，应用市场却不行？

在容器里最常见的困惑是：“既然设置里已经登录了 HUAWEI ID，为什么打开应用市场还是显示账号异常，或者点安装后完全无法下载？”

两者的验证级别并不相同：

| 场景 | 容器内现状 | 原因简述 |
|---|---|---|
| 系统设置登录 HUAWEI ID、同步部分云端状态 | 通常可用 | 主要依赖标准账号认证流程（密码、验证码、扫码等），不强制要求端到端硬件证明 |
| 打开 AppGallery 浏览页面或搜索目录 | 部分可用 | 公开展示与目录查询接口门槛较低 |
| 在 AppGallery 内同步账号并获取原生 HarmonyOS 下载链接 | 不可用 | 需要 HUKS 匿名设备证明与 TSMS 硬件签名凭证，且绑定官方套件身份 |
| 安装并运行 AppGallery 上启用代码加密的商业应用 | 不可用 | 需要 TEE 端云密钥协商与华为内核在内存中按页解密执行 |

因此，即便系统账号页显示已登录，一旦进入 AppGallery 的原生下载或高权限账号校验流程，请求仍会在设备真实性校验环节被华为云端拦截。

## 背景：Droidmony 的安全芯片软件实作边界

在华为真机上，密钥管理、设备真实性证明与部分安全服务运行在独立于普通操作系统的安全世界（TEE）中，并依托出厂时烧录在芯片里的根密钥与硬件证书。

Droidmony 运行在普通 Android 应用沙箱内，既没有 root 权限，也无法访问华为专属安全硬件，因此目前通过 `chip/` 目录以软件方式实作最基础的安全能力，确保系统本身能够正常启动、设置锁屏密码并运行未加密的原生应用：

- **软件 HUKS 引擎（[`chip/build_huks.sh`](../chip/build_huks.sh)、[`chip/root_key.c`](../chip/root_key.c)）**：基于 OpenHarmony 开源的 `security_huks` 编译 `libhuks_ca_hdi.z.so`，取代固件里原本调用 TEE 的厂商库。
- **容器独立自签证书链（[`shared/src/jvmMain/kotlin/Chip.kt`](../shared/src/jvmMain/kotlin/Chip.kt)）**：在创建新容器时，Droidmony 会为该容器本地生成独立的根密钥与自签证书链，存放于容器的 `root/dev/msh_tee/huks/`。这些证书的颁发者名称明确标注为 `msh software attestation (not a Huawei device)`，不会冒充华为真机，也不会复用其他设备的秘密材料。
- **最小化 TEE 接口（[`chip/teec.c`](../chip/teec.c)）**：`libteec.so` 是用户态进程通往 TEE 程序的入口。由于容器内不存在真正的安全芯片，除 `dsmm`（用于记住“开发者选项”开关状态）等极少数必要路径外，其余 TEE 调用都会直接返回 `NOBODY`。

这套设计满足了 HarmonyOS 正常开机与日常本地运行的需求，但同时也决定了容器天然无法通过“必须由华为工厂硬件背书”的云端校验。

## 第一道门槛：HUKS 匿名设备证明无法通过华为云端验证

HarmonyOS 提供的通用密钥库系统（HUKS）包含一项核心能力：**匿名密钥证明（`anonAttestKeyItem`）**，用来向服务端证明某个密钥确实产生于合法设备的 TEE 内，且未被篡改。

在真实设备上，AppGallery（及其内嵌的 `ucs-appauth` 等认证组件）触发匿名证明时，会走一条完整的端云协同链路：

1. 应用程式先在 HUKS 中生成一对新的非对称密钥，并携带服务端下发或本地生成的挑战值（challenge）调用 `huks.anonAttestKeyItem()`。
2. 底层 HUKS 引擎使用设备内预置的证明密钥，对新生成的公钥与套件属性（包含调用方包名、签名摘要、安全级别等信息）签发本地证明证书。
3. 系统的 `huks_service` 调用华为闭源设备证书管理库（DCM）的 `DcmAnonymousAttestKey()`，经由网路将本地证明材料上传至华为云端匿名证明服务器。
4. 华为云端验证该材料是否能追溯至**华为出厂烧录在真机 TEE / 硬件安全区中的设备根 CA**。只有校验通过，云端才会换发一份新的三层匿名证书链（`x5c`），隐藏具体设备唯一标识的同时证明设备来自官方真机。

在 Droidmony 容器中，第 2 步产出的本地证明链是由容器自己的 `msh software attestation (not a Huawei device)` CA 签发的，送到华为云端后会在第 4 步被直接拒绝，从而导致匿名设备证明失败。

除此之外，容器内还存在几处配套缺口会加剧 AppGallery 的异常表现：

- **厂商私有 HUKS 接口未实作**：在 [`chip/root_key.c`](../chip/root_key.c) 中，供部分 HMS 服务使用的封装/迁移接口（如 `HuksHdiWrapData`、`HuksHdiUnwrapData`、`HuksHdiMigrateKey`、`DistributeKeyHdi*` 等）目前统一返回 `HKS_ERROR_NOT_SUPPORTED`。
- **TEE 会话被拒**：部分系统账号权限与安全组件会通过 `libteec.so` 连接 TEE 内的安全应用（TA），在容器内同样无法建立会话。
- **部分启动期设备参数缺失**：容器内若缺少 `const.product.udid`、`ohos.boot.udid` 等参数，AppGallery 读取设备信息时会在日志中反复记录 `14700101`（System parameter not found）。

需要明确的是，即便未来补齐上述系统参数或本地接口，只要过不了华为云端对硬件根证书的校验，AppGallery 的核心认证链路依然无法打通。

## 第二道门槛：下载请求签名（TSMS）同时绑定真机硬件与官方套件身份

即使绕开了普通网页或旧版接口，原生 HarmonyOS 应用套件的下载接口（如 `store-drcn.hispace.dbankcloud.com` 下的 `client.fetchHarmonyFiles`）也有独立的强认证机制，而不是只检查型号、系统版本或 User-Agent。

根据公开的协议分析与真机探测结果，获取原生 `.hap` 下载地址需要完成以下签名流程：

1. **向 TSMS 申请临时凭证**：AppGallery 使用第一道门槛拿到的三层匿名证书链（`x5c`），连同新生成的解封装公钥，发送至华为 TSMS 凭证服务（`OUCS-ANON_CERT`）。
2. **安全导入会话密钥**：TSMS 服务器校验证书链合法性后，返回经设备公钥加密封装的 `secretKey`（用于 HMAC）与 `dataKey`（用于 AES），由客户端通过 HUKS 的 `importWrappedKeyItem()` 导入密钥库。
3. **对每次商店请求签名**：请求 `client.fetchHarmonyFiles` 时，必须在 HTTP 请求头附带 `x-msg-ak`（访问密钥标识）与 `x-msg-signature`（使用 `secretKey` 对 API 方法名与毫秒时间戳计算的 HMAC-SHA256 签名）。若缺少或伪造这些参数，服务端会直接拒绝返回下载地址。

这一机制最关键的限制在于：**TSMS 签发的凭证不仅绑定真机硬件，还绑定了调用方的套件名称与签名身份**。

这一点已经在未 root 的商业版 HarmonyOS 真机上得到验证：

- 在真机上自行编写并签名一个第三方辅助应用，确实可以走通真机 HUKS 的匿名证明流程、从 TSMS 拿到合法的封装密钥，并正确算出 32 字节的 HMAC-SHA256 签名；
- 但用这份凭证去请求 `client.fetchHarmonyFiles` 时，应用市场后端会直接返回 `HTTP 206` 与 `rtnCode=634001`（`TSMS identify verify failed.`），因为 HUKS 在签发证明证书时已把该辅助应用自己的包名与签名指纹写进证书扩展字段，商店服务端只放行华为官方签名的 `com.huawei.hmsapp.appgallery`；
- 如果尝试在真机上用第三方应用跨进程连接官方 AppGallery 的下载或安装服务，不可见组件会被系统直接拦截（`16000004`），而公开导出的服务接口也会校验调用方 UID 并以 `Untrusted Source` 拒绝。

也就是说，哪怕手边有一台正常的未 root 华为真机，也无法靠安装一个普通中继应用在区域网路内替 Droidmony 容器代签下载请求。

## 第三道门槛：上架应用程式的系统级代码加密（`codeProtect`）

前两道门槛阻挡的是“登录与获取安装包”，而第三道门槛则直接决定了**即便拿到官方应用市场的 `.hap` 文件，大多数商业应用依然无法在容器内运行**。

HarmonyOS 为上架 AppGallery 的开发者提供了可选的系统级应用代码加密能力，目前绝大多数主流商业应用都已开启：

1. **上架加密分发**：应用通过审核后，应用市场会使用标准 AES 算法，对套件内编译后的方舟字节码文件（`ets/modules.abc`，除文件头外）进行加密。下载和写入磁盘的 `.abc` 文件始终保持密文状态。
2. **安装期端云密钥协商**：安装加密应用时，AppGallery 不会在安装包里拿到明文密钥，而是先向应用市场请求 `client.getCloudChallenge` 与 `client.getNegotiationKey`，携带设备公钥、签名与设备证书链完成挑战应答；在本地则通过 `@hms:security.codeProtect` 系统服务（`libcode_protect_ca.z.so`）交由真机 TEE 内的 `code_protect` TA 完成解密密钥协商，并将密钥安全保存在 TEE 中。
3. **运行期内核按页解密**：当用户启动应用时，文件系统上仍是密文，由华为专属内核在加载执行的过程中，于**内存**中按页实时解密，明文不会落盘。

Droidmony 的运行方式是将 HarmonyOS 的用户态进程直接运行在宿主机未修改的 Android 内核上，通过用户态运行时补齐系统调用与驱动差异。它既不包含华为真机 TEE 里的 `code_protect` TA，也不具备华为内核级的按页实时解密实作。

因此，就算透过抓包、第三方转发或其他途径取得了官方市场分发的 `.hap` 文件：

- **未开启代码加密的应用**：理论上可以在容器内运行；
- **已开启代码加密的应用**：因为无法完成 `codeProtect` 密钥协商与内核解密，在容器内无法启动。

## 如何确认自己遇到的就是这个限制

如果不确定 AppGallery 的异常是本文所述的限制，还是其他 Bug，可以先自行查看日志：

1. 在 Droidmony 中打开容器的“日志”页面，选择 HarmonyOS 日志。如果问题不容易重现，可以在右上角菜单开启“持续记录 HarmonyOS 日志”，这样即使容器异常退出，日志也会保留（耗电会略有增加）。
2. 打开 AppGallery，重复一次登录或下载操作，然后回到日志页面。
3. 在日志中搜索以下关键字：
   - `appgallery`、`huks`、`attest`、`dcm`、`OUCS`、`631008`、`12000012`：与匿名设备证明或 TSMS 凭证申请相关的报错，通常意味着卡在第一道门槛（AppGallery、花瓣地图、卓易通与部分 HMS 服务都会出现同类报错）；
   - `teec`、`TEEC`：TEE 会话无法建立，属于容器内没有安全芯片的预期行为；
   - `14700101`：读取不到部分设备参数，单独出现时一般不影响使用，补齐也无法解决下载问题。

如果日志与上述描述一致，就属于已知限制，不需要再另开 Issue。如果 AppGallery 之外的功能（例如系统设置、HUAWEI ID 登录、未加密应用）也出现异常，或者日志中出现与本文无关的崩溃，欢迎在容器的“日志”页面选择“保存所有日志”后，到 GitHub 提交 Issue。

## 其他同样受此限制的系统应用与组件

不少用户在容器中发现**花瓣地图**、**卓易通**等系统内置应用打开后也表现为“像没联网一样”或持续报错，这与 AppGallery 同样卡在第一、二道门槛的硬件证明校验，并不是容器的网络不通：

| 应用 / 组件 | 容器内常见表现 | 原因说明 | 替代或处理方式 |
|---|---|---|---|
| **花瓣地图（Petal Maps）**（`com.huawei.hmos.maps.app`、`com.huawei.hms.mapservice`） | 即使容器定位本身正常，底图仍空白、搜索提示网络或鉴权失败、离线地图列表无法获取 | 地图的在线瓦片（`v3`）、地点搜索、逆地理编码与离线地图下载均通过 `OUCS` / `TSMS` 申请 `com.huawei.hms.mapservice` 凭证，同样触发 `OUCS 631008` / `HUKS 12000012`，被服务端以 `401`（`010017` / `App authentication failed`）拒绝 | 使用系统浏览器访问网页版地图，或安装不依赖华为 `Map Kit` / `TSMS` 的未加密第三方原生地图 `.hap` |
| **主题商店（Themes）**（#407、#85） | 无法下载在线主题、字体或壁纸资源 | 与 AppGallery 相同，下载接口通过 HUKS / TSMS 校验设备硬件证明与官方套件身份 | 属于已知限制，无须为此单独提交 Issue |
| **商用元服务（Atomic Services）**（#428） | 无法通过商店或云端拉起、下载或运行商用元服务 | 依赖华为云端分发、HUKS 匿名证明及（若开启）`codeProtect` 代码加密，容器内无法完成验签与解密 | 属于已知限制，无须为此单独提交 Issue |
| **卓易通（DroiTong）**（`com.droi.tong`） | 首页／搜索提示网络或服务异常，且无法启动内部兼容环境运行 APK | **双重限制**：① 其版本检查与搜索接口同样直接调用 `huks.anonAttestKeyItem()` 上报 `keyAttestation`，无法通过华为云端匿名证明；② 卓易通本质上是 HarmonyOS 用来运行 Android 应用的 **Anco 兼容容器**，依赖固件中约 1.2 GB 的 `anco_hmos` 分区以及华为私有的 `virt_service` 与内核级容器能力。Droidmony 本身运行在 Android 上，既跳过不解压 `anco_hmos` 分区，也不具备华为内核级 Anco 虚拟化支持，无法在容器内再嵌套运行 Android 容器（卓易蒙已经尽力去优化体验了） | 直接在宿主机 Android 系统中安装并运行 Android APK |
| **部分 HMS 云端服务与高安全等级应用** | 例如网络辅助定位／云配置（`com.huawei.hmos.location:core` 日志出现 `OUCS 631008`），或部分银行、支付、数字证书类应用登录／交易被拒 | 同样依赖 HUKS 匿名密钥证明、设备完整性校验或 TEE 安全应用（注：`com.huawei.hmos.location:core` 的云配置失败不影响 Droidmony 桥接宿主机 GNSS 定位） | 属于已知限制，无须为此单独提交 Issue |

## 常见构想为何行不通

社区中经常有用户提出各种尝试方向，下表汇总了这些思路在当前架构下的实际限制：

| 构想 | 能否解决 | 限制说明 |
|---|---|---|
| 修改型号、序列号，或补齐 `const.product.udid` 等系统参数 | 否 | 可减少部分本地读取设备信息报错（如 `14700101`），但无法通过华为云端对硬件证书链的验签 |
| 从 DevEco Studio 官方模拟器提取 AppGallery 或设备证书 | 否 | 官方开发模拟器本身不内置 AppGallery，也不携带真机出厂硬件证书 |
| 用未 root 的华为真机做区域网路中继代签（类似其他平台的真机授权思路） | 否 | TSMS 凭证同时绑定真机硬件与官方 AppGallery 套件签名，第三方中继应用会被后端以 `634001` 拒绝，也无法跨进程调用官方下载服务 |
| 在华为真机上对 AppGallery 进行 HTTPS 抓包以提取 CDN 下载链接 | 极有限，不通用 | 系统应用对用户 CA 证书和网路安全配置有额外限制；即便对个别未加密应用抓到临时链接，也无法解决已启用代码加密的主流商业应用无法在容器内解密运行的问题 |
| 从华为真机导出硬件私钥/证书（keybox）或伪造设备证书 | 否 | 华为真机硬件私钥锁在 TEE 内且商业机型不开放解锁 Bootloader；更重要的是，Droidmony 项目明确不接受华为真机的密钥、证书或任何伪造证书（见 [`CONTRIBUTING.zh.md`](../CONTRIBUTING.zh.md)），而且即便具备硬件证书也依然解不开 `codeProtect` 代码加密 |
| 从华为真机备份或通过普通 `hdc` 直接提取已安装的商业应用 | 否 | 普通 shell（`uid 2000`）无权读取 `/data/app/el1/bundle/public/`；系统备份也不包含应用本体（恢复时仍从应用市场重下）；且提取出的加密商业应用在容器内同样无法解密执行 |

## 目前如何在容器内安装与使用应用程式

目前在 Droidmony 中安装应用程式，正确的方式是使用**未加密**的原生套件。安装器接受 `.hap`、`.hsp`（共享套件），以及把多个 `.hap` / `.hsp` 打包在一起的 `.app` 文件：

1. **通过 Droidmony 内置安装器直接安装**：
   - 先启动容器内的 HarmonyOS，再到容器的“应用”页面选择文件，一次可以选多个。`.app` 文件会被自动拆开，取出其中所有 `.hap` 与 `.hsp` 一起交给 HarmonyOS 自己的套件管理器（`bm install`）安装。
   - 对于未签名的套件，Droidmony 会通过 [`Signer.kt`](../shared/src/jvmMain/kotlin/Signer.kt) 在手机本地自动生成 HAP v3 签名与 fs-verity 哈希树，并将本地签名根证书写入容器的 `trusted_root_ca.json` 与 `trusted_apps_sources.json`，使系统信任并正常安装。签名用的密钥只在本机生成、只在本机使用，不会冒充任何华为证书。
2. **已签名套件与“保留原签名”开关**：
   - 已签名的套件，Droidmony 默认会先用它原本的签名尝试安装。
   - 如果系统因为不信任这个签名而拒绝安装，且**没有**开启“保留原签名”，Droidmony 会改用本地密钥重新签名后再装一次，方便直接体验。
   - 如果开启了“保留原签名”，Droidmony 不会静默重签，而是直接显示失败原因。依赖原签名的能力（例如 Push Kit 等与开发者证书绑定的服务）建议开启这个开关。
   - 需要信任你自己的证书时，可以在“应用”页面选择“导入信任根 CA 证书”，只导入公开的 `.cer` / `.pem`（不含私钥），重启 HarmonyOS 后生效。
3. **调试签名应用的常见报错**：
   - 调试签名的 Profile 需要包含当前容器的 UDID。若提示证书、Profile 或 UDID 不匹配，请把容器 UDID 加进 Profile，或改用发布（Release）签名。
   - 若 UDID 已通过但卡在 `9568404`（传递签名 Profile 失败），请先确认已在容器的“系统 → 开发者模式”中开启开发者模式，并重启 HarmonyOS 后再试。
4. **未加密原生套件的常见来源**：
   - **自行编译**：使用 DevEco Studio 编译开发中的项目，直接导出未加密的 `.hap` 测试。
   - **开源社区应用**：许多面向 HarmonyOS 生态的开源应用与第三方客户端会在其项目发布页直接提供未加密的原生 `.hap` 安装包，可直接交给 Droidmony 安装体验。
   - 请只安装来源可信、你有权使用的套件。Droidmony 无法帮你判断第三方套件是否安全。

## 常见问题

**问：将来会支持从 AppGallery 下载吗？**

答：只要 AppGallery 仍要求华为真机出厂证书，Droidmony 就无法自行解决。项目不会接受华为真机的密钥或证书，也不会伪造证书（见 [`CONTRIBUTING.zh.md`](../CONTRIBUTING.zh.md)）。除非华为日后提供面向非真机环境的官方分发方式，否则这一限制会一直存在。

**问：清除 AppGallery 数据、重新登录 HUAWEI ID 或重建容器有用吗？**

答：没有用。问题不在账号状态或本地缓存，而在于容器拿不出华为云端认可的设备证明。新建容器时 Droidmony 会生成一套新的本地证书，但同样标注为非华为设备，结果不会改变。

**问：网页版应用市场能下载 HarmonyOS 应用吗？**

答：不能直接下载。网页上的安装按钮只会尝试唤起设备上的 AppGallery（`store://` 之类的链接），并不会给出 `.hap` 下载地址，最终仍要回到 AppGallery 的下载流程。

**问：除了 AppGallery，还有哪些功能可能受影响？**

答：凡是依赖 HUKS 匿名密钥证明（`anonAttestKeyItem` / `OUCS` / `TSMS`）、华为设备安全服务或 TEE 安全应用的功能，在容器内都可能无法使用——最常见的包括内置的**花瓣地图**（在线底图、搜索、离线地图下载均依赖 `TSMS` 凭证）、**主题商店**（#407、#85）、**商用元服务**（#428）、**卓易通**（云端接口校验 `anonAttestKeyItem`，且其底层还依赖华为内核级 `anco_hmos` Android 兼容容器），以及部分对设备真实性有要求的支付、银行、数字证书类应用。这和 AppGallery 是同一个根本原因，详见上文“其他同样受此限制的系统应用与组件”一节，不属于单独的 Bug。

**问：AppGallery 打开后会卡住或过一会儿自己退出，是不是 Bug？**

答：在认证失败之后，AppGallery 可能会反复重试、显示账号异常或自行退出，这些通常都是同一个限制的表现。如果其他应用也出现类似的卡死或退出，请按上一节的方法保存日志并提交 Issue。

## 参考资料

- [Droidmony 工作原理（英文）](how-it-works.md)
- [OpenHarmony `security_huks` 源代码](https://gitee.com/openharmony/security_huks)：Droidmony 软件 HUKS 引擎的基础
- [华为开发者文档：匿名密钥证明（ArkTS）](https://developer.huawei.com/consumer/cn/doc/harmonyos-guides/huks-key-anon-attestation-arkts)
- [华为开发者文档：应用加密](https://developer.huawei.com/consumer/cn/doc/harmonyos-guides/code-protect)
