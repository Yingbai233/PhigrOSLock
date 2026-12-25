# merged_ui · 第九章背景 + 密码界面合并版

双击 `index.html` 即可通过 `file://` 直接运行（资源全部从相对路径 `assets/` 读取）。

## 运行配置：根目录 `config.ini`

锁屏实际使用的是安装根目录的 `<安装目录>\config.ini`（与 `install.bat` 同级），完整中文注释模板在源码 `installer\config.ini`。它沿用上游的扁平点号键格式，**每行 `键=值`，不要写 `[节]`**。安装器仅在文件不存在时复制模板，升级不会覆盖已有设置；每次触发登录重新读取，`performance.backgroundResident` 由守卫约每秒热读取。无需重新编译。

```ini
ui.enabled=true
ui.openMode=map
ui.resolution=auto
performance.fps=auto
performance.backgroundResident=false
```

| 键 | 默认 | 说明 |
|---|---|---|
| `ui.enabled` | `true` | 是否使用自定义登录；`false` 回退 Windows 原生界面。 |
| `ui.openMode` | `map` | `map` 地图起始，或 `password` 直接打开密码页。 |
| `ui.resolution` | `auto` | `auto` 或 `宽x高`，例如 `1920x1080`。只改变内部 WebGL/粒子画布，不修改显示模式；宿主 `auto` 软件光栅上限 1920×1080，与屏幕同宽高比的手动值 1280x720～1920x1080 可调。 |
| `cover.enabled` / `cover.timeoutMs` | `true` / `120000` | 是否启用黑幕及等待宿主显示的超时（毫秒）。 |
| `login.allowedUsers` / `login.defaultUser` | `*` / 空 | 允许自定义界面的账户（`*` 或逗号分隔）；默认账户，空为当前选中的 Windows 账户。 |
| `login.avatarSource` / `login.avatarPath` | `windows` / 空 | `windows` 系统头像、`custom` 自定义图片（PNG/JPG/BMP）、`placeholder` 占位。 |
| `login.hidePassword` | `true` | 输入密码时以 `*` 隐藏；设为 `false` 时明文显示。主程序只把经过相同清理规则掩码后的显示字符交给页面，实际密码留在输入处理闭包和宿主提交通道中。 |
| `ui.parallax.enabled` | `true` | 鼠标视差总开关。 |
| `ui.parallax.mapDepth` | `28` | 地图视差最大位移（逻辑像素）。 |
| `ui.parallax.password.bg` / `.grid` / `.title` / `.side` | `12` / `30` / `24` / `40` | 密码页背景、网格、标题、两侧各层最大位移。 |
| `audio.enabled` / `audio.bgmEnabled` | `true` / `true` | 音频总开关与 BGM 开关；总开关关闭时两类声音都静音。 |
| `audio.bgmVolume` / `audio.sfxVolume` | `0.55` / `1.0` | BGM 与界面音效音量，0.0～1.0。 |
| `audio.passwordLowpassHz` | `520` | 密码页内 BGM 低通截止频率（Hz）。 |
| `performance.fps` | `auto` | `auto` 使用显示器最大刷新率（上限 240），或 1～240 的整数。同时限制页面主动画目标与 CEF OSR 出帧上限。 |
| `performance.backgroundResident` | `false` | `true` 解锁后保留预热隐藏界面，下回更快但占约 325–370MB 私有内存；`false` 解锁后回收只留轻量守卫。 |
| `debug.logLevel` / `debug.logKeepDays` | `info` / `7` | 日志级别与保留天数（`0` 不自动清理）。 |

- **自动分辨率**：按窗口实际像素计算，`?lite=1` 软件光栅时等比封顶 1920×1080；显式 `ui.resolution` 会同样用于世界画布和软件渲染。无效值回退 `auto` 并记录 `[config]`。
- **帧率与性能**：`auto` 枚举当前主显示器非隔行模式的最高刷新率（如 1080p@240Hz → 240，不修改系统设置），普通浏览器无检测值时回退 60。宿主把上限写入 CEF `windowless_frame_rate` 和页面 `phigr_hz`；页面主动画按 `performance.fps` 控节奏，鼠标移动时 lite 全屏着色器也按目标重绘，静止才降频。`performance.fps` 是上限，软件光栅渲染不过来时实际帧率会更低，可配合较低 `ui.resolution` 或关闭视差。**本分支另行同步了密码输入/开屏绘制节奏：** 新打开动画与提交后的界面切换错峰，隐藏浏览层不会被视差/着色器抢占，加载开屏仍只在本 boot 首次成功登录显示。
- **音频**：`audio.enabled=false` 静音全部；`audio.bgmEnabled=false` 仅停 BGM，sfx 仍按 `sfxVolume` 播放；关闭 BGM 不建 AudioContext，也不加载解码后的曲线。配置在宿主启动时合并成页面 `phigr_` 运行参数并注入 `RPCN_RUNTIME`。
- **v38 登录与反馈同步（第 1、2、4 条）**：凭据提供程序为 Windows 11 的 Microsoft／Microsoft Entra 账户补充 CloudAP 身份打包，并在微软账户带域限定符且能映射到本地 SAM 账户时优先做本地校验，失败时回退 CloudAP；普通账户原验证路径不变。密码输入默认星号掩码，`login.hidePassword=false` 才明文显示；输入法组合、粘贴、剪切、退格和 Enter repeat 拦截均按掩码、明文两种状态处理。密码正确后，密码页、详情背景与红色遮罩使用 1 秒渐隐再显示加载开屏；错误反馈与退出动画时长不变。**未包含上游第 3 条头像加载等待调整**，本分支原有首帧与头像预热流程保留。
- **兼容旧配置**：宿主先读根目录 `config.ini`；若不存在且以 `--ini/--config=...config.json` 指向旧文件才回退 JSON（旧键 `resolution`、`fps`、`music`、`sfx`、`backgroundResident`）。守卫也读根 INI，无 INI 时沿用旧行为。旧 `merged_ui\config.json` 保留作兼容/浏览器预览，不是新安装的首选配置。
- **浏览器预览**：直接双击 `index.html`（`file://`）不读取任何磁盘配置，使用内置默认值；在该目录运行 `python -m http.server 8080` 打开 `http://localhost:8080/index.html?lite=1` 时只能读取同目录旧 `config.json`，不会读取安装根目录 INI。调试新选项可由宿主日志查看注入的 `phigr_` 参数，或访问带这些参数的本地 URL。

## 结构
- **后台预热与首帧**：守卫服务（`phigr_guard`）在开机/解锁后，于 Winlogon 桌面启动隐藏的 `phigr_ui.exe --warm`，把 CEF、页面、字体、头像与世界首帧预热好（完成后挂起渲染）。锁屏时凭据提供程序通过 `WARM_SHOW` 认领该实例；宿主恢复渲染并确认头像，等新的完整帧绘制好才显示窗口，守卫黑幕只盖到这一刻。隐藏预热窗口不显示在用户桌面；若预热宿主不可用则走普通冷启动兜底。
- **系统盘单副本运行时**：安装脚本把运行库与页面直接部署到 `C:\Program Files\PhigrOSLock`，开机预热只启动这一份，不再在 `ProgramData` 重复镜像。只有正式安装目录位于非系统盘时，才额外建立并校验 `C:\ProgramData\PhigrOSCP\runtime_fast` 热缓存；不改变界面效果或配置来源。
- **启动与首帧**：页面启动后向宿主请求当前账户头像，等资源、字体和头像（真实图片、无头像或宿主超时）有结论后绘制并上传世界贴图，避免显示时先露出默认头像再重绘。`PHIGR_INTERNAL ready` 仅用于日志确认完整帧已提交，宿主在该帧真正输出后才揭幕。普通浏览器预览不等待宿主头像。
- **头像缓存**：宿主将账户头像的最终 data URI 缓存在 `C:\ProgramData\PhigrOSCP\avatar_cache.bin`。冷缓存时立即注入内存编码结果，写盘在后台线程完成，不占用界面线程；命中要求来源路径、大小、创建时间和修改时间全部一致，此时不再打开原图或重新 base64 编码。头像文件被替换或来源改变会重建缓存，缓存损坏或写盘失败自动回退原逻辑。环境变量 `PHIGR_AVATAR_CACHE` 仅供本机测试指定缓存位置。
- **首屏加载**：锁屏宿主会给页面追加 `phigr_direct=1`，此时页面直接解码 `assets/` 下的原始 PNG，不再同步加载 7.7MB 的 base64 `resources.js`；两份密码页动画曲线（`anim_details.js`、`anim_open.js`）与首帧渲染并行异步读取，不阻塞首屏。若用户在曲线读完前就点击登录，会等它们读完再完整播放原动画，动画曲线、时长和视觉效果均未改变。普通浏览器预览仍走原来的同步资源脚本。
- **显示与错误反馈**：宿主显示页面或从解锁返回时，在最终帧上叠加 320ms ease-out 渐显；密码错误时由宿主合成红色泛光与 1.07→1 缩放脉冲。页面内原有的曲线与视觉效果保持不变，宿主模式不再逐帧改写整屏透明度/缩放。
- **首次打开与音频预热**：隐藏宿主在正式锁屏显示前无声音地预演一次密码页打开动画，建好遮罩/图层栅格后复位挂起；提前认领会先取消预演。BGM 在首屏后空闲时只解码不播放，首次点击不再同步解码；打开动画仅在样式值确实改变时写入，网格/三角蒙版改为预染黑的同形 PNG，去掉逐帧滤镜并合并透明度，曲线、时长和视觉不变。新预热实例不清理同名的桌面渐显辅助进程。
- **加载开屏仅首次登录显示**：宿主裁决 `accept` 时通过 `boot_splash.id` 记录本次 Windows 启动编号，空/无效时成功写入标记；之后同一启动周期再次解锁会传入 `false`，页面只记录 `Splash_Skip`，不绘制开屏也不闪一下。桌面渐显和密码页原有动画不变。首次显示时页面停止已被遮住的世界/视差动画循环并隐藏背后的全屏合成层，减轻软件渲染负担；隐藏预热期间若动画曲线尚未异步加载完成，预演会等待数据就绪，认领时取消等待，避免预演停在半途或延迟交付。
- **开屏动画与节拍**：底部三条斜条按实际可见宽度对齐舞台中心（此前隔离环境测得包围范围中心从 x=937.5 修正为 x=959.5），改为先缩放/倾斜再平移，去掉上下摆动时的横向漂移；数值未变时不写样式，运动元素加合成层提示。当前可见开屏不再固定降帧或截断逻辑时钟，直接按 rAF 时间戳求值以减少等待、保留完整帧率；入场曲线、时长、摆动速度、相位差及静态外观不变。隔离环境的帧率数据只用于定位绘制节拍，不作为真实首次开机的性能保证。
- **性能与渲染维护（不更换渲染器）**：保留后台常驻关闭时页面空闲一次性准备开屏资源的路径，以及原有 CEF 软件 OSR 与 GDI 输出。宿主 `OnPaint` 在临界区之外写入交替缓冲，锁内只交换已完成的帧；绘制始终读另一张前缓冲，以此缩小发布临界区的范围；CEF 的 `OnPaint` 与 `WM_PAINT` 同在 UI 线程，不将这些改动描述为并行渲染。宿主在 `CefInitialize` 返回后、进入消息循环前分配并触碰帧、交替缓冲和叠色缓冲；分配与已拉起的 CEF 子进程启动重叠，且仍早于首帧，减少首次开屏、渐隐及红幕的扩容/缺页。已移除可见开屏的 48Hz 上限、累积截止时刻调度、40ms 逻辑时钟封顶及临时 HIGH 优先级，恢复由真实 rAF 时间戳驱动。未改 PNG、字体、图层/合成公式、动画时长或输出 API，未新增渲染进程；历史真机记录的贴屏慢帧不等于此次已有真机性能结论。
- **首次启动让路**：凭据提供程序仅在 `performance.backgroundResident=true` 时等待预热宿主握手，后台常驻关闭的冷启动直接拉起宿主，去掉无意义的 200ms 等待。页面在头部解析时即请求首屏 `CustomFont` 与开屏字体；四份音效 WAV 初始 `preload=none`，待 `RPCN_doRender` 首张完整页面就绪后恢复 `preload=auto` 并加载。BGM（首帧后 300ms）与开屏空闲预演（首帧后 1200ms）由首帧就绪事件调度，保留无 WebGL 时的 3500ms 兜底。冷启动时磁盘/解码不再先于首屏被音效和后台预演争抢；字幕/音效视觉、点击播放、开关与原有动画不变。正确密码确认时立即取消尚未完成的不可见预演，不等全屏渐隐开始；BGM 按原音量曲线渐隐到零后再挂起 WebAudio，退出环境不再保留无声循环混音。输入桌面离开 Winlogon、开屏已不可见时，宿主停用置顶重显计时器并调用 `WasHidden(true)` 挂起 CEF 绘制，让渐显叠层使用原本被后台合成争用的 CPU；只改变不再显示的工作何时停止，不改变帧输出路径或进程、线程优先级。
- **桌面淡出改为按合成节拍提交**：Winlogon 窗口退出后的黑色遮罩由轻量 `--fade-overlay` 辅助进程在 Default 桌面维持，使用 DirectComposition 表面。纯黑只画一次，900ms smoothstep 渐显在每次 `DwmFlush` 后用实际经过时间求值并提交当帧透明度，不使用 DWM 自带的关键帧动画。隔离对照里，合成器自播放动画或 1ms 定时过密提交都会让桌面的合成输出从约 240Hz 降到约 180Hz；按 `DwmFlush` 同步提交时大体保持 220–240Hz，但本机实测每 900ms 仅提交约 125–145 次有效透明度变化，效率仍非满帧且尚未经真实开机验证。视觉、曲线和时长不变，不设帧率上限、不改进程或线程优先级；切到 Default 并确认 Shell 可见后只等两帧即开始，不插额外就绪门。若 DirectComposition 不可用，回退到 `DwmFlush` 驱动的分层窗口逐帧更新，仍将呈现间隔最大值与长间隔计数写入 `cefhost.log`。辅助渐显循环用 1ms 计时精度减少等待过冲，结束时恢复。
- **内存占用**：世界画布在 `drawWorld()` 中按需分配，`texImage2D` + `finish` 上传完成后立即把 7680×4320 画布的宽高置零释放 CPU 位图；WebGL 纹理仍为原分辨率。头像变更触发 `needWorldUpdate` 时会重新分配、绘制并上传。宿主把备用渲染进程、独立音频和本地网络服务合入主进程（隐藏预热 7→4 进程，私有内存约 500→325–370MB，压缩 BGM 后实测约 325MB，随运行阶段波动）；独立联网能力仍被启动参数阻断，音效/BGM 与界面表现不变。
- **背景底图**：`assets/Dome_BG.png` 使用 Lanczos 从 4096×2048 缩为 2048×1024（保持 2:1），并去掉全为 255 的 Alpha 通道存成 RGB；文件从 5,584,430 字节降到 2,893,512 字节。源码预览用的 `assets/resources.js` 已用新图重新打包（7,685,540 → 4,097,649 字节）；锁屏宿主走 `phigr_direct=1` 直接读取 PNG。
- **背景层**（原 `chapter9_bg`）：4× 世界画布 + 穹顶底图 + 等边三角网格 + 网格内部三角格填充呼吸 + 动态三角粒子 + 蓝幕 + 暗角 + 鼠标视差 + 中央六边形头像（`user.png` 蒙版 + `collection_locked_border.png` 镂空边框）+ `DOME Back` 按钮。
- **密码界面**（原 `password_ui`）：`assets/anim_details.js` / `anim_open.js` 驱动原版开启动画，代码几乎原样拷贝，仅做接线：
  - 点击中央六边形 → 派发 `Login` → 打开密码界面并播放启动动画（背景层仍在密码界面下方，`Back` 按钮在密码界面上方，始终可点）。
  - 循环 BGM 由背景层持有（`assets/bgm_data.js` 内嵌 `bgm_ambient_loop.ogg` 的 base64，128kbps VBR 立体声 Ogg Opus，WebAudio `AudioBufferSourceNode(loop) → BiquadFilter(lowpass) → Gain → 输出`），首次指针/键盘交互后开始循环。
  - 进入密码界面时将 BGM 低通滤波到 520Hz；退出（回地图）恢复 20kHz。
  - 退出时播放 `assets/Tap3.wav`。

## 事件（window 上的 CustomEvent）
| 事件 | 触发时机 |
|---|---|
| `Login` | 点击中央六边形 |
| `Back_To_the_Map` | 密码界面点击左上角 Back（或按 Esc）：播放 Tap3、密码页面渐隐退出、恢复音频 |
| `Back_To_the_Menu` | 普通页面点击左上角 Back：整页渐入黑屏并保持，需要刷新页面恢复 |
| `warn` | 密码错误（同时保留原版红色闪烁/光学畸变/TRY AGAIN 反馈） |
| `accept` | 密码正确：密码页与背景板先后渐隐 → 全屏黑屏，淡出结束后派发 |

调试参数：
- `?pw=1`：跳过点击直接打开密码界面；
- `?lite=1`：软件光栅性能模式（关闭 MSAA、自动分辨率封顶 1920×1080、静止时降低全屏着色器重绘频率；宿主固定带此参数）；
- `?instant=1`：跳过开场动画，直接显示终帧；
- `?stats=1`：每 2 秒控制台输出 `[perf] 实测fps | render 画布宽x高 | css 窗口宽x高 | target 目标fps`，宿主模式下会写进 `cefhost.log`（搜索 `[perf]`）；
- `?phigr_cfg=<URL 编码的 JSON>`：手动注入配置（宿主就是这样把 `config.json` 交给页面的）。
- `?phigr_hz=<数字>`：告诉页面显示器最大刷新率（宿主自动追加；配合 `"fps": "auto"` 或 `?lite=1` 调试自动帧率时可用）。

## 重建脚本
- `python tools/pack_assets.py`：把背景层贴图重新打包进 `assets/resources.js`（data URI，供 WebGL 使用）。
- `python tools/pack_bgm.py`：把 `assets/bgm_ambient_loop.ogg` 的 Ogg Opus 音频打包为 `assets/bgm_data.js`（约 1.55MB，原 WAV 打包约 14.77MB）。
