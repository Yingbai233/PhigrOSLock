# PhigrOSLock

**基于 Phigros 视觉风格的 Windows 自定义登录界面**

**v38b 优化版 · 社区维护分支**

- 原始项目：[SeaSinvo/PhigrOSLock](https://github.com/SeaSinvo/PhigrOSLock)
- 原作者：SeaSinvo
- 本修改版维护者：Yingbai233
- 上游基线：v38
- 发布页：[GitHub Releases](https://github.com/Yingbai233/PhigrOSLock/releases)

> **版本与署名说明：** 本仓库是 Yingbai233 基于 SeaSinvo 的 PhigrOSLock 所作的独立社区修改版，不是上游作者的官方发布，也不代表上游作者对本修改版的认可、授权或背书。修改版保留上游的 MIT 许可证、版权声明及第三方资源声明，并在此基础上补充功能、性能优化与文档。本优化分支基于上游 v38，与上游分别维护。

PhigrOSLock 是一个非官方粉丝项目，以 Phigros 第九章视觉风格为设计基础，将界面复原为可交互的 HTML 页面，并通过 Windows 凭据提供程序与 CEF 全屏宿主在 Windows 10 上呈现自定义登录画面。

> **实现方式说明：**
> 本项目不修改 Windows 原生登录界面的文件或界面内容，也不替换系统自带的 LogonUI；自定义界面以独立全屏置顶窗口的形式覆盖在原生登录界面之上。登录验证仍由 Windows 原生凭据流程完成。
> 本项目与 Phigros 官方及南京鸽游网络有限公司无关。游戏图片、字体及相关素材资源的版权归南京鸽游网络有限公司所有，请勿用于商业用途。

> **系统兼容性说明：** 本项目目前仅在 Windows 10 上完成测试，尚未在 Windows 11 或其他 Windows 版本上进行适配与验证，无法保证在 Windows 11 上正常运行；其他系统请自行测试并谨慎使用。

## 本版概述

本发布为 **v38b 优化版**，在上游 v38 的基础上主要包含以下修改：

- 同步上游登录可靠性修复：长按按键只计一次、每次按 Enter 均可提交、密码交给 Windows 原生验证；保留本分支的隐藏预热，并新增密码页错峰节拍、隐藏时不抢渲染等性能选项。
- 同步上游 v38 的登录改进（不包含上游第 3 条头像加载等待调整）：补充 Windows 11 微软／Microsoft Entra 账户的 CloudAP 身份打包，并为带域限定符的微软账户提供本地 SAM 校验及 CloudAP 回退路径；密码输入默认以 `*` 隐藏，可通过配置改回明文；密码正确后，密码页、详情背景与红色遮罩以 1 秒渐隐进入开屏。普通本地账户继续使用 Windows 验证，所有验证结果仍由 Windows 凭据流程决定。
- 新增统一中文 `config.ini`（沿用上游的扁平点号键格式），可配置界面、账户、头像、遮罩、视差、音频与性能；安装器首次安装复制模板，升级不覆盖已有设置。旧安装的 `merged_ui\config.json` 仍可回退读取。
- 优化首次开机、锁屏显示、密码校验、首次打开动画、桌面渐隐与加载开屏的响应和绘制效率；加载开屏仅在本次系统启动后的首次成功登录时显示。v38b 进一步针对开机时 CPU 紧张、后台常驻关闭的冷启动：密码页空闲时一次性准备开屏字形、位图与变换层；从凭据返回 `accept` 起就把无窗口渲染器的帧预算降到冷启动开屏档位（最高 48Hz，240Hz 面板上每 5 个屏幕节拍一帧），并在这段最后一次展示内临时提高宿主及浏览器子进程的调度优先级，减少与系统登录组件争抢导致的整屏贴屏停顿。页面按截止时刻均匀绘制，以有上限的逻辑时钟防止长停顿后跳过整段动画。不要求开启后台常驻，也不修改用户的低内存配置。
- 合并后台服务并延迟释放世界画布位图，减少 CEF 辅助进程与内存占用；提供头像缓存、BGM 预解码、隐藏预热与快速回退路径。
- 统一部署至系统盘单份运行时；非系统盘安装保留自动校验的快速缓存。
- 清理未引用素材，将原始字体裁剪为所需字符子集，穹顶底图由 4096×2048 缩放为 2048×1024，并将循环 BGM 由 PCM WAV 重编码为 Ogg Opus。
- 保留原有界面视觉、动效曲线与音频循环；修正底部加载条的居中与绘制节拍，改进动画平滑度。

详细的安装、配置、构建与第三方许可信息见下文。安装前请完整阅读本说明及 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)。

## 安装与卸载



1. 下载 Release 中的安装包并解压。

2. 双击 `install.bat`，按提示允许管理员权限。

3. 安装程序会把运行文件部署到 `C:\Program Files\PhigrOSLock`（系统盘），不在安装包里原地运行，也不会额外复制第二份运行时。安装完成后可以删除解压出的安装包目录；不要移动或删除 Program Files 下的安装目录。

4. 双击 `C:\Program Files\PhigrOSLock\uninstall.bat` 即可卸载；也可以重新运行安装包里的新版 `install.bat` 进行覆盖安装。

`install.bat` 主要会完成以下操作：



* 关闭旧版本相关进程；

* 部署登录界面所需文件；

* 注册 Windows 凭据提供程序；

* 关闭 Windows 原生锁屏；

* 创建并启动登录保护服务，避免开机时露出原生登录界面；

* 检查安装是否完整。

`uninstall.bat` 会停止相关服务、移除凭据提供程序与保护服务、恢复 Windows 默认锁屏 / 登录设置，并清理安装目录中的程序文件。

如果自定义界面无法使用，可以点击界面左上角的返回按钮，或按 `Esc` / `F12` / `Alt+F4` 退回原生登录界面。

## 工作原理

项目由四个部分组成：



* **凭据提供程序（Credential Provider）**：由 LogonUI 加载，负责在 Windows 登录流程中启动自定义界面、转发密码输入、接收校验结果，并在展示期间覆盖原生界面。

* **CEF 宿主（phigr\_ui.exe）**：全屏无边框窗口，通过 Chromium Embedded Framework 加载 `merged_ui/index.html`，并与凭据提供程序通过命名管道通信。

* **登录界面页面（merged\_ui）**：负责地图主界面、密码输入页与 SaturnOS 开屏动画的全部绘制和交互。

* **黑幕守护（phigr\_guard.exe/phigr\_cover.exe）**：在开机或锁屏阶段、自定义页面尚未显示时遮挡 Windows 原生界面；宿主窗口可见后自动撤下，不干扰 Ctrl+Alt+Del 与 UAC 界面。

整体调用流程：



```
Winlogon / LogonUI
        │  加载
        ▼
phigr_guard（SYSTEM 服务）
        │  开机 / 解锁后在 Winlogon 桌面提前拉起隐藏宿主
        ▼
phigr_ui.exe --warm（后台预热，不显示）
        │  加载 CEF、页面、头像与首帧，随后挂起渲染等待锁屏
        ▼
PhigrOSCredentialProvider.dll
        │  锁屏时盖黑幕，向预热宿主发送 WARM_SHOW 认领
        ▼
phigr_ui.exe（恢复渲染、确认头像后立即显示完整页面）
        ▼
merged_ui/index.html
  ├─ 地图主界面（点击六边形或按任意键进入）
  ├─ 密码输入页
  └─ SaturnOS 开屏动画
        │
        ├─ 密码正确 → 系统校验通过 → 开屏盖住欢迎界面 → 用户桌面平滑渐显
        └─ 返回 / Esc / F12 / Alt+F4 → 本次退回原生 LogonUI
```

锁屏显示优先使用预热宿主：`phigr_guard` 开机或解锁后在 Winlogon 桌面启动一个隐藏的 `phigr_ui.exe --warm`，提前完成 CEF 初始化、页面资源解码、头像读取和世界画布首帧上传，完成后通过 `WasHidden(true)` 挂起渲染，并通过命名管道上报 `WARM_HELLO`。用户锁屏时，凭据提供程序先盖黑幕，再接管这个已预热的实例并发送 `WARM_SHOW`；宿主恢复渲染、确认头像，等确认后的完整帧绘制出来才显示窗口，守卫黑幕在那一刻撤下。因此锁屏不必再等 CEF / 页面冷启动，也不会先露出空白页或默认头像。预热实例只创建隐藏窗口，不显示在用户桌面，也不阻塞原生登录；如果它被退出、尚未就绪或认领超时，仍回退到原来的冷启动路径。

底层运行时统一部署在系统 SSD 的 `C:\Program Files\PhigrOSLock`，开机预热直接启动这份唯一的运行时，不再经过 `E:` 机械盘，也不在 `ProgramData` 重复保存同样的运行库。安装包中的 `payload` 只是分发源，安装后会被复制到正式目录而不会随安装包一起运行。仅当用户把目标改到非系统盘时，安装脚本才会建立 `C:\ProgramData\PhigrOSCP\runtime_fast` 热缓存；守卫会校验文件大小和修改时间，匹配才使用，否则自动回退正式安装目录。配置、日志与头像缓存仍保存在 `C:\ProgramData\PhigrOSCP`，卸载脚本会一并清理程序与数据。

页面在启动时主动向宿主请求当前账户头像，拿到头像后才绘制世界贴图，因此直接显示时也不会先露出默认头像再重画。锁屏宿主加载页面时使用 `phigr_direct=1`，直接解码原始 PNG、跳过首屏不需要的 7.7MB base64 资源包，并异步读取密码页动画曲线；动画效果保持原样。冷启动时宿主窗口创建后即可见，CEF 交出第一帧就立即绘制，不再按非黑像素比例推迟揭幕。

页面显示或从解锁返回锁屏时，宿主在最终画面上叠一层从纯黑到透明的 320ms 渐显（ease-out），不改变页面自身的打开动画和鼠标视差。密码错误时，红色泛光与先放大再回弹的效果由宿主直接合成到已经绘制好的帧上；锁屏模式下页面不再逐帧改写整屏透明度和缩放，避免软件合成反复重排，红幕曲线与原版保持一致。

密码页首次打开前，隐藏的预热宿主会无声音、无 BGM 滤波地预演一次开启动画，让软件渲染器提前建好动态遮罩和图层栅格，再复位并挂起；若用户提前锁屏，宿主会取消预演后按正常流程打开。BGM 脚本在首屏后空闲时预加载并只解码、不播放，第一次点击不再同步解码约 1.55MB 音频。动画只在值变化时写样式；网格与三角蒙版改成预染黑的同形 PNG，去掉了逐帧 `brightness()` 滤镜（最终亮度不变）。解锁后新拉起的预热实例不再清理同映像名的其它进程，避免误杀正在完成桌面渐显的辅助实例。

账户头像由宿主缓存最终 data URI 到 `C:\ProgramData\PhigrOSCP\avatar_cache.bin`。某账户首次加载仍会读取并编码一次原图，但编码结果先放内存立即注入页面，后台线程再原子写缓存，不阻塞首屏。后续启动会核对来源路径、文件大小、创建时间和修改时间，全部一致才直接复用（不读原图、不重新编码）；头像被替换或删除时自动重建并替换缓存。缓存损坏、缺失或写盘失败只回退为读取原图，不影响登录。

加载开屏只在本次 Windows 启动后的首次成功登录显示：宿主把当前启动编号原子写入 `C:\ProgramData\PhigrOSCP\boot_splash.id`，同一启动周期内再次锁屏解锁会直接跳过开屏，避免来不及展示就闪一下。首次显示时页面停止已不可见的世界/视差动画循环并隐藏被开屏遮住的全屏图层，减少软件合成的负担。开屏底部三条斜条按实际可见宽度以舞台中心轴对称定位，修正原先整体偏左约 22px；斜条改为先倾斜再上下浮动，消除浮动带来的轻微横移。开屏只在样式值变化时写入，并给合成层提示；软件宿主原先按 240Hz 重绘整屏，随后限制为 60Hz，当前冷启动档进一步取 48Hz（减少约八成多余整屏合成，较 60Hz 再少两成），保留原入场曲线、时长、摆动速度与相位差。

v38b 针对“开机时资源紧张、但用户没有开启后台常驻”的场景补上冷启动路径。此前隐藏开屏预演只在 `performance.backgroundResident=true` 的隐藏宿主中执行，关闭该选项时首次显示仍要临时加载字形、解码位图并建立变换层。现在可见页面在首屏稳定后借浏览器空闲时段一次性准备这些资源，仅以极低透明度的准备层画五个代表状态，随即移除，不常驻、不循环、不额外启动进程，若用户已开始登录则立即取消。真实首次登录的宿主日志显示，即使名义上限降到 60Hz，开机期间软件整屏贴屏仍偶发数百毫秒停顿。当前修正把降帧提前到宿主收到 `VERDICT accept` 的同一刻，不再等 1 秒淡出后收到 `Splash_Start` 才生效；冷启动开屏上限只设置一次并取 48Hz（配置值更低时尊重配置），在这段最后一次展示内临时提高宿主进程和浏览器子进程的调度优先级并把定时器精度提到 1ms，降低被 LogonUI、Shell 等同时唤醒的系统任务挤占的概率。页面在 rAF 内按累积截止时刻均匀输出目标帧，若环境给 60Hz 也能均匀取 48 帧；逻辑时钟在卡顿时最多前进 40ms，恢复后接续而不跳到新相位。慢帧日志将分别记录等待帧锁、宿主叠色、GDI 贴屏、`EndPaint` 的耗时，便于根据真实开机记录继续定位；这些改动不改变界面、入场曲线、时长或用户的低内存选项，也不声称能消除 Windows 启动阶段的全部系统级停顿。

密码不会保存在页面或程序中：页面只负责收集输入并交给凭据提供程序，由 Windows 原生凭据流程校验。校验失败时只触发界面错误反馈，不会进入系统的错误确认状态；校验通过后，宿主保持在最上层播放开屏动画，直到系统切换到用户桌面。

桌面切换时，宿主窗口（属于 Winlogon 安全桌面）会随登录界面一起消失，无法直接给用户桌面做淡出。所以校验通过后宿主会拉起同一 `phigr_ui.exe` 的轻量辅助实例（`--fade-overlay`，运行在 `WinSta0\Default`，只用 GDI、不初始化 CEF）。它先在用户桌面盖一层置顶、鼠标穿透的纯黑分层窗口，保证欢迎界面结束后不会先闪出桌面；待输入桌面切到 `Default` 且 Explorer 桌面窗口可见后，用 smoothstep 曲线在 900ms 内把黑色渐隐到透明，完成“开屏 → 桌面”的平滑渐显。淡出期间只更新分层窗口透明度，不再逐帧重排置顶窗口的 Z 序，避免桌面图标在开始渐隐时顿一下。透明度更新由 DWM 合成器节拍驱动：保持原有曲线与时长，在纯黑准备阶段先等两个合成节拍，每次更新后等下一次桌面合成，避免旧的 1ms 定时器在单个显示帧内重复改透明度、造成肉眼可见的停顿；若系统关闭 DWM 合成或接口不可用，会退回原有的 1ms 高精度计时。淡出期间仅临时提高定时器精度，结束后恢复。辅助实例独立于宿主退出，不拦截键鼠，也不修改系统显示设置。

## 项目结构



```
PhigrOSLock/
├─ merged_ui/                     # 登录界面页面与资源
│  ├─ index.html                  # 主页面：地图、密码页、开屏动画
│  ├─ config.json                 # 运行配置：分辨率 / 帧率 / 音乐与音效开关
│  ├─ assets/                     # 贴图、字体、音频、动画脚本、打包后的资源
│  │  ├─ resources.js
│  │  ├─ bgm_data.js
│  │  └─ ...
│  ├─ tools/
│  │  ├─ pack_assets.py           # 打包贴图/动画资源为 resources.js
│  │  └─ pack_bgm.py              # 打包背景音乐为 bgm_data.js
│  └─ README.md                   # 页面层详细说明
├─ native/
│  ├─ credential-provider/        # Windows 凭据提供程序
│  │  ├─ src/PhigrOSCredentialProvider.cpp
│  │  ├─ src/PhigrOSCredentialProvider.def
│  │  ├─ CMakeLists.txt
│  │  └─ build.bat
│  ├─ cef-host/                   # CEF OSR 全屏宿主
│  │  ├─ src/phigr_ui.cpp
│  │  ├─ src/phigr_ui.manifest
│  │  ├─ build_wrapper.bat        # 编译 libcef_dll_wrapper.lib
│  │  └─ build_phigr_ui.bat
│  ├─ guard/                      # 开机/锁屏黑幕守护服务
│  │  ├─ phigr_guard.cpp
│  │  └─ build_guard.bat
│  └─ cover/                      # 兜底遮挡窗口
│     ├─ phigr_cover.cpp
│     └─ build_cover.bat
├─ installer/                     # 安装与卸载脚本
│  ├─ install.bat
│  ├─ uninstall.bat
│  └─ 使用说明.txt
├─ .gitattributes
├─ .gitignore
├─ LICENSE
├─ THIRD_PARTY_NOTICES.md
└─ README.md
```

## 直接运行页面

页面不依赖服务器，浏览器直接打开即可预览：



```
merged_ui/index.html
```

可用参数：



* `?pw=1`：跳过点击，直接打开密码输入页；

* `?lite=1`：软件光栅性能模式（关闭 WebGL 抗锯齿、限制自动分辨率与全屏着色器刷新频率，适合虚拟机和锁屏宿主）；

* `?instant=1`：跳过开场动画，直接显示终帧。

* `?stats=1`：每 2 秒在控制台输出一次 `[perf]` 帧率/分辨率统计（宿主模式写入 `cefhost.log`）。

页面资源和事件说明见 [merged\_ui/README.md](merged_ui/README.md)。

## 运行配置（config.ini）

统一配置位于安装根目录 `<安装目录>\config.ini`，与 `install.bat` 同级。`installer\config.ini` 是完整的中文注释模板；安装器只在目标不存在时复制，升级不会覆盖已有设置。

格式沿用上游：**每行 `键=值`，键名保留点号，不使用 `[分节]`**；`#` 开头为注释，值两端空白会被忽略。修改后下一次锁屏/登录重新读取（`performance.backgroundResident` 由守卫约每秒热读取）；无需重新编译，也无需手动重启服务。

```ini
ui.enabled=true
ui.openMode=map
ui.resolution=auto
performance.fps=auto
performance.backgroundResident=false
```

| 配置项 | 默认值 | 说明 |
|---|---|---|
| `ui.enabled` | `true` | 是否接管自定义登录；`false` 使用 Windows 原生登录界面。 |
| `ui.openMode` | `map` | 进入后的页面：`map` 地图，或 `password` 直接打开密码页。 |
| `ui.resolution` | `auto` | `auto`，或 `宽x高`（例如 `1920x1080`）。控制页面内部 WebGL/粒子画布，不改变显示器模式。宿主 `auto` 在软件光栅下等比封顶 1920×1080。 |
| `cover.enabled` | `true` | 是否启用启动/锁屏时的黑幕遮挡。 |
| `cover.timeoutMs` | `120000` | 等待宿主显示的最长时间，超时回退到原生登录界面。 |
| `login.allowedUsers` | `*` | 允许使用自定义界面的账户：`*` 全部，或逗号分隔的账户名。 |
| `login.defaultUser` | 空 | 默认账户；留空使用当前选中的 Windows 账户。 |
| `login.avatarSource` | `windows` | `windows` 系统头像、`custom` 自定义图片、`placeholder` 占位头像。 |
| `login.avatarPath` | 空 | `login.avatarSource=custom` 时的图片路径（PNG/JPG/BMP）。 |
| `login.hidePassword` | `true` | 密码输入是否以 `*` 隐藏；设为 `false` 时显示明文。两种方式都保留按键清理、粘贴、组合输入与提交拦截。 |
| `ui.parallax.enabled` | `true` | 是否启用鼠标视差；关闭后不更新视差位移。 |
| `ui.parallax.mapDepth` | `28` | 地图视差最大位移。 |
| `ui.parallax.password.bg` | `12` | 密码页背景、`grid` 网格、`title` 标题、`side` 两侧各层最大位移。 |
| `ui.parallax.password.grid` | `30` | 同上。 |
| `ui.parallax.password.title` | `24` | 同上。 |
| `ui.parallax.password.side` | `40` | 同上。 |
| `audio.enabled` | `true` | 音频总开关；关闭后 BGM 与界面音效均静音。 |
| `audio.bgmEnabled` | `true` | 是否启用循环 BGM；`false` 时不播放。 |
| `audio.bgmVolume` | `0.55` | BGM 音量，0.0～1.0。 |
| `audio.sfxVolume` | `1.0` | 界面音效音量，0.0～1.0。 |
| `audio.passwordLowpassHz` | `520` | 密码页内 BGM 低通截止频率（Hz）。 |
| `performance.fps` | `auto` | `auto` 跟随显示器最高刷新率（上限 240）；或写 1～240 的整数，同时限制页面主动画与宿主 OSR 出帧。 |
| `performance.backgroundResident` | `false` | `true` 解锁后保留隐藏的预热界面（更快，但多占约 325–370MB 私有内存）；`false` 解锁后回收，仅保留守卫。守卫约每秒热读取此键。 |
| `debug.logLevel` | `info` | `debug` / `info` / `warn` / `error`。 |
| `debug.logKeepDays` | `7` | 日志保留天数；`0` 不自动清理。 |

* `ui.resolution`、`performance.fps` 是本分支为原 `config.json` 提供的等价选项；原 `resolution`、`fps`、`music`、`sfx`、`backgroundResident` 已分别映射到上表的新键。`music`/`sfx` 等价于 `audio.enabled && audio.bgmEnabled` 与 `audio.enabled`；不支持或损坏的项回退默认并记录 `[config]` 警告。
* 凭据提供程序、登录宿主、守卫共用同一份解析器与默认值。宿主优先读取根目录 `config.ini`，仅在它不存在且通过 `--config=...config.json` 启动的旧安装中回退读取旧 JSON。
* 普通浏览器预览不会读取根目录 INI：仍可读取 `merged_ui\config.json`（旧格式）或使用 URL 参数。锁屏宿主实际加载值会写入 `C:\ProgramData\PhigrOSCP\cefhost.log` 的 `config: loaded INI ...` 与 `phigr_ui start ... url=`；详细说明见 [merged\_ui/README.md](merged_ui/README.md)。
* 直接双击 `index.html`（`file://`）或 `http(s)` 预览与锁屏宿主是不同运行方式；`auto` 在普通浏览器预览回退 60fps，在宿主使用显示器最大刷新率（上限 240）。
* 详细说明、登录修复和调试参数见 [merged\_ui/README.md](merged_ui/README.md)。

## 构建原生组件

### 环境要求



* Windows 10 x64

* Visual Studio 2022 Build Tools（安装 “使用 C++ 的桌面开发” 工作负载）

* CEF 二进制发行版：`cef_binary_160.1.0+g2ac1e63+chromium-160.0.8195.19_windows64_beta`


  * 由于 CEF 体积较大，本仓库不包含该二进制包，请自行下载对应版本。

### 环境变量



* `VS_VCVARS`（可选）：指向 `vcvars64.bat`。未设置时会尝试 `D:\VSBuildTools\...`，也可以直接在 “x64 Native Tools Command Prompt” 中运行脚本。

* `CEF_ROOT`（编译 CEF 宿主时必需）：指向 CEF 二进制发行版根目录，该目录下应包含 `include\cef_app.h`、`Release\libcef.lib` 和 `libcef_dll\`。

### 编译

在仓库根目录执行：



```
call native\cef-host\build_wrapper.bat
call native\cef-host\build_phigr_ui.bat
call native\credential-provider\build.bat
call native\guard\build_guard.bat
call native\cover\build_cover.bat
```

产物位置：



| 组件     | 产物                                                               |
| ------ | ---------------------------------------------------------------- |
| 凭据提供程序 | `native\credential-provider\build\PhigrOSCredentialProvider.dll` |
| CEF 宿主 | `native\cef-host\src\build\phigr_ui.exe`                         |
| 黑幕守护服务 | `native\guard\build\phigr_guard.exe`                             |
| 兜底遮挡窗口 | `native\cover\build\phigr_cover.exe`                             |

制作安装包时，需要将上述产物与 CEF 运行时文件、`merged_ui\` 一起放入 `payload\` 对应目录：



```
payload/
├─ cef/                         # phigr_ui.exe、phigr_guard.exe、phigr_cover.exe 与 CEF 运行时
├─ cp_probe/                    # PhigrOSCredentialProvider.dll、probe.on
└─ merged_ui/                   # index.html、config.json 与 assets/
```

安装脚本 `installer/install.bat` 会以自身所在目录为安装根目录进行部署。

### 重新打包页面资源

修改 `merged_ui\assets` 中的贴图或音频后，可执行：



```
cd merged_ui
python tools\pack_assets.py
python tools\pack_bgm.py
```

> 页面通过
> `file://`
> 直接打开，WebGL 贴图与背景音乐已打包为 data URI 形式，因此不依赖本地服务器。

> 资源瘦身：未引用的地图素材和冗余字体字形已清理；穹顶底图 `Dome_BG.png` 从 4096×2048 用 Lanczos 缩到 2048×1024（保持 2:1），原图 Alpha 全为 255，因此保存为 RGB。底图从 5,584,430 字节降到 2,893,512 字节；源码预览用的 `resources.js` 已同步重打包（7,685,540 → 4,097,649 字节）。锁屏宿主直接读取原始 PNG，不需要也不携带 `resources.js`。循环 BGM 主文件改为 `assets/bgm_ambient_loop.ogg`（128kbps VBR 立体声 Ogg Opus），`pack_bgm.py` 将其打包为约 1.55MB 的 `bgm_data.js`（原 PCM WAV 版约 14.77MB），此 Ogg 只留在源码里供重新打包。运行包不携带未使用的 Vulkan/SwiftShader 回退库 `vk_swiftshader.dll`、`vulkan-1.dll`、`vk_swiftshader_icd.json`（共 6,506,602 字节；本机实际 WebGL 由 D3D 软件路径承载）。若替换底图或音乐，记得重新执行上面的打包命令。

> 后台内存占用：预热宿主不再额外起备用渲染、独立音频或独立网络服务进程，改由主进程承载音效与本地资源加载，后台从 7 个进程减少到 4 个；页面在把 7680×4320 世界画布上传到 WebGL 后立即释放 CPU 位图，需要更新头像时再重建。隐藏预热实测私有内存合计约 325–370MB（本轮进一步压缩 BGM 后实测约 325MB，原约 500MB，随运行阶段波动）。剩余主要是 CEF 的软件 GPU 进程与全分辨率纹理、渲染进程，以及常驻的存储服务和 2 个轻量守卫；没有引入外部组件或改变画面。

## 适配与二次开发



* 页面逻辑集中在 `merged_ui/index.html` 与 `merged_ui/assets/anim_*.js`；

* 背景图、六边形头像、字体和音效均位于 `merged_ui/assets/`；

* 原生宿主与凭据提供程序之间通过命名管道通信；

* 详细的页面事件与结构说明见 [merged\_ui/README.md](merged_ui/README.md)。

## 第三方资源与许可

本项目**源代码**基于 MIT License 开源，详见 [LICENSE](LICENSE)。

但以下内容**不属于 MIT 许可范围**：



* `merged_ui/assets/` 中的 Phigros 游戏图片、字体及相关素材资源，版权归南京鸽游网络有限公司所有；

* 其他图标及第三方组件遵循各自原始许可；

* 游戏名称、角色、视觉设定等相关权利归南京鸽游网络有限公司所有。

本项目为非官方粉丝项目，仅用于个人学习、研究与界面复原展示，不得用于商业用途。第三方资源的详细说明与许可见 [THIRD\_PARTY\_NOTICES.md](THIRD_PARTY_NOTICES.md)。

## 致谢



* 南京鸽游网络有限公司：Phigros 原作及视觉设定；

* Chromium Embedded Framework（CEF）：全屏网页宿主能力；

* 所有开源工具的作者。

## AI 使用声明

原始项目在开发、代码编写、界面复原、文档整理与安装脚本编写过程中使用了 AI 工具辅助制作，原作者披露的工具包括：



* 豆包工作

* DeepSeek V4.1 Flash

本修改版的后续功能变更、性能优化、发布整理与文档编写同样使用了 AI 编程工具辅助。相关内容由对应维护者审阅、修改和测试后发布；原始项目的最终责任归属原作者，本修改版的内容由修改版维护者负责。

## 声明



* 本项目不是 Phigros 官方项目，也未获得官方认可或授权；

* 修改 Windows 登录界面存在一定系统风险，请自行评估；

* 使用本项目即表示你了解并自行承担相关风险。
