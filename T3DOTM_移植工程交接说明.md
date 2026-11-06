# T3DOTM 移植工程交接说明

> 用途：把本工程交接给下一位 AI 或工程师继续推进。文中每个数值均标注出处；尚未验证的内容集中在第八节。

## 章节

一、交接总览 ｜ 二、项目目标与约束 ｜ 三、工程位置与仓库 ｜ 四、构建与运行 ｜ 五、产物与交付物 ｜ 六、已完成的修复链 ｜ 七、当前技术结论 ｜ 八、未决事项与待验证 ｜ 九、下一批复测规程 ｜ 十、协作与操作纪律 ｜ 十一、关键入口清单 ｜ 十二、建议的下一步

---

# 一、交接总览

本文件面向接手本工程的下一位 AI 或工程师，说明工程目标、当前进展、构建与交付方式、已经确认的技术结论、未决事项，以及下一批复测的判读规程。文中每个数值都来自本工程的实机日志或产物指纹，出处随文标注；尚未验证的内容集中在第八节。

**现状一句话**：工程已从 codegen、构建、启动崩溃逐轮修复推进到性能通路改造；最新交付是 **fix42d**（= fix42 + 纯诊断，运行时文件 `T3DOTM.nro`，体积与 SHA-256 见 5.1）——它**不改变任何行为**，只给「页为什么没被服务」加上动机码。上一版是 **fix42**（109,463,566 B，SHA-256 `61590f8a9ce6bcab304d4b4b02b4d80dfce36bd5c49f415e8fa4a780c156a228`）。但**设备上实际跑过的一直是 fix40**，fix41、fix42、fix42d 都还没有上机；用户要求的核心指标「不需要超频、流畅 60 帧」**至今没有任何实机数据**。

**当前唯一的实质阻塞**：帧率被压在 **0.2–0.3 fps**（心跳实测均值约 **0.34 fps**），机制已定位为「每一次没有真实映射的 guest 访问都要走一次异常 + 一次影子模拟」的洪流。fix42 就是针对这条通路的补丁，fix42d 是它的**测量版**——第一次上机就能同时判读 fix42 是否成立、以及不成立时卡在哪一级。

**接手人先做的三件事**：

1. 用 **fix42d** 产物（首选；等价于 fix42 加诊断）在设备上冷启动并持续运行 5–10 分钟，回传日志包。若设备上已经在跑 fix42 且不想换包，也可以先跑 fix42，只是少了动机码。
2. 按第九节的判读表核对：`[fix42]` 串是否成长、`[fix40]` 的 `via=sombra` 是否骤降、心跳 `fps` 是否脱离 0；并**新增**核对 `[fix42d]` 的动机码分布（`fi=` 与 `motivo42=`）。
3. 按判读结果选择方向：`motivo42` 以 6 为主 → 先处理 watch/登记生命周期；以 8 为主 → 处理「映射预算 / 同时驻留」；`fi` 以 6 为主 → 修 `view_mapped` 陈旧；以 7 为主 → 转「回 Xbox 侧拆块」。

# 二、项目目标与约束

## 2.1 任务本体

把 Xbox 360 游戏《变形金刚3：月黑之时》（Transformers: Dark of the Moon，T3DOTM）通过**静态重编译**移植到 Nintendo Switch，并保证**不需要超频**即可**流畅 60 帧**运行。技术路线为 `rexglue-sdk` / `XenosRecomp`（PPC 到 C++ 重编译）+ `mesa-switch`（图形后端，NVK），经 devkitPro + libnx 构建为 Switch 的 NRO。

用户提供的原始方法学参考文章：`.dumate/inbox/porting-a-360-game-prompt.md`（上级目录 `J:\XBOX360 port\porting-a-360-game-prompt.md` 为同一份）。

## 2.2 必须遵守的约束

- **不超频**：只通过官方 APM API 申请手持性能配置（GPU 307.2 → 460.8 MHz，内存保持 1600.0 MHz，配置字 `0x92220008`），不得改 KIP 或 sysmodule，不抬内存频率。
- **指定的依赖**：必须使用 `rexglue-sdk`、`XenosRecomp` 与 mesa-switch 的两版实现（`danfromtico/mesa-switch`、`Nagaa95/mesa-switch`）。
- **构建链**：devkitPro + libnx（devkitA64），不允许换成其它工具链。
- **60 帧的判定口径**：统计实机帧时间，观察 `>33.3 ms`（跌到 30 帧档）与 `>50 ms`（跌到 20 帧档）的帧占比。
- **内部渲染分辨率**：1280x720（`video_mode_width=1280`、`video_mode_height=720`），输出跟随实际显示分辨率。
- **成果必须按实测报告**：包括没有验证到的部分，不得用推断代替实测。

# 三、工程位置与仓库

## 3.1 本地与远端

工程根目录（也是 git 仓库根）：`J:\XBOX360 port\Transformers Dark of the Moon`。

远端仓库：`https://github.com/mzy1996/Transformers3DOTM-NX`（PRIVATE，默认分支 `main`）。当前 `main` HEAD 为 `94d35c9`，其历史为 `664d0a7`（用户原有 Initial commit）→ `2ca49e6`（fix36–fix42 源码与交付文档快照）→ `a126e68`（gitignore 排除参考克隆）→ `94d35c9`（README 双语拆分）。

同机另有一个独立工程 `J:\XBOX360 port\Transformers Revenge of the Fallen`（对应仓库 `Transformers2ROTF-NX`），**不属于本工程**，不要混改。

## 3.2 目录里有什么

| 路径 | 内容 |
| --- | --- |
| `recomp/` | 主工程：`T3DOTM_manifest.toml`、`overrides.toml`（函数覆盖表）、`codegen_t3dotm.sh`、`src/`（应用层）、`generated/`（codegen 产物）、`out/sw8/`（构建产物） |
| `repos/nfsmw-nx/sdk/` | 移植层 SDK 源码，**fix36–fix42 的全部改动都落在这里**（`src/core/guest_memory_switch.cpp`、`src/core/exception_handler_switch.cpp`） |
| `repos/mesa-switch/` | NVK Horizon SDK（已构建） |
| `scripts/` | `build_and_verify.sh`、`build_switch.sh`、`setup_update.sh`、`package.sh`、`patch_fix39*.py` 等 |
| `tools/` | `verify_nro.py`（产物校验）、`xex_analyze.py`、`xex_dump.py`、`xenia_live_unpack.py`、`xex_patcher_cli/`、`switch/`（工具链与链接脚本） |
| `game/`、`update/`、`patched/` | 游戏原始文件、TU 数据、安装时融合后的 xex（**不入库**） |
| `README.md`、`README_zh.md` | 工程说明（英文 / 中文，顶部互有语言切换链接） |
| `README_dispatch_fix36.md` … `README_dispatch_fix42.md` | 各轮修复的交付说明（实机读数、改动落点与行号、指纹、复测步骤） |
| `.dumate/inbox/` | 实机日志回传目录，现有约 184 个文件，含 `README_dispatch_fix29.md` … `fix42.md` 与各轮交付 zip |

## 3.3 git 约定

- `.gitattributes` 为 `* -text`：关闭行尾归一化，**入库文件与工程内基线逐字节一致**，因此入库文件的 SHA-256 可直接与交付文档里的指纹对照。
- `.gitignore` 硬排除：`game/`、`extracted/`、`patched/`、`update/`、`out/`、`recomp/out/`、`recomp/generated/`、`*.nro`、`*.zip`、`*.log`、`*.bak*`、`.dumate/`，以及 `repos/*`（仅放行 `repos/nfsmw-nx/sdk`）、`tools/xenia-canary/`。
- 提交身份用**环境变量**传入（`mzy1996` / `15655277+mzy1996@users.noreply.github.com`），**不得修改 git config**；推送只允许快进，不对 `main` 使用 force。
- 密钥、令牌一律不写入任何文件、不打印。

# 四、构建与运行

## 4.1 环境

| 项 | 值 |
| --- | --- |
| Shell | Git Bash（MSYS POSIX 子集） |
| `DEVKITPRO` | `/opt/devkitpro`（Windows 侧为 `C:\devkitPro`） |
| 编译器 | devkitA64 的 `aarch64-none-elf-g++` |
| CMake / Ninja | CMake ≥ 3.25；本机 ninja 位于 `…\lightsandbox\python-user\Python313\Scripts\ninja` |
| 工具链文件 | `tools/switch/cmake/switch-devkitA64.cmake` |
| NVK SDK | `repos/mesa-switch/mesa-unified-install/opt/devkitpro/portlibs/switch` |
| Python | 3（用于 `verify_nro.py` 等） |

## 4.2 命令

```bash
# 首次或 TU 变更后：重新生成代码
bash recomp/codegen_t3dotm.sh

# 构建 + 校验（推荐入口）
bash scripts/build_and_verify.sh

# 等价于
cmake -S recomp -B recomp/out/sw8 -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=tools/switch/cmake/switch-devkitA64.cmake \
  -DREXSDK_DIR=repos/nfsmw-nx/sdk \
  -DREXGLUE_SWITCH_NVK_SDK=repos/mesa-switch/mesa-unified-install/opt/devkitpro/portlibs/switch \
  -DT3DOTM_LTO=ON
cmake --build recomp/out/sw8 -j 4
python tools/verify_nro.py recomp/out/sw8/T3DOTM.nro
```

产物：`recomp/out/sw8/T3DOTM.nro`（同目录另有 `T3DOTM`（ELF）与 `T3DOTM.stripped.elf`）。

## 4.3 构建注意

- **LTO 是默认且正式**：`T3DOTM_LTO=ON`。`--no-lto` 只用于快速诊断，其产物不满足性能目标。
- **绝不可删 `recomp/out/sw8/.ninja_log` 与 `.ninja_deps`**：增量依赖靠它们，删除会导致全量重建（代价极高）。
- 长耗时构建必须**后台派发**（`nohup setsid … & disown`），不要阻塞会话；判断进程存活用 PowerShell，`ps` / `tasklist` 在本环境不可靠。
- 历史固有两类告警可忽略：`lto-wrapper.exe: warning: using serial compilation of 128 LTRANS jobs`、`ld.exe: warning: creating DT_TEXTREL in a PIE`。真正的判据是**错误数为 0**。
- 重建 NRO 后**全镜像地址会位移**，`recomp/out/sw8/syms.txt` 等旧符号表随之失效，**不要用过期符号表给地址命名**。
- 读取含 NUL 字节的 stderr/日志用 `rg -a`；`.dumate/inbox` 文件数上百，**不要整目录 rg**（会超时），只针对指定文件。

## 4.4 设备侧放置

运行目录为 `sdmc:/switch/Transformers3DOTM/`，`T3DOTM.nro` 与 `game/`、`update/`、`patched/` 同级；NRO 会自动发现这三个同级目录。游戏原始数据约 7 GB，不在工程包内。日志落在 `sdmc:/switch/Transformers3DOTM/logs/`。

> 注意：fix40–fix42 的派发说明里把这句简写成 `sd:/switch/T3DOTM.nro`。以「与 `game/`、`update/`、`patched/` 同级」的布局为准（日志路径 `/switch/Transformers3DOTM/logs/T3DOTM_00X.log` 也印证了这一点）。

# 五、产物与交付物

## 5.1 当前产物指纹

| 产物 | 体积 | SHA-256 |
| --- | --- | --- |
| `recomp/out/sw8/T3DOTM.nro`（fix42d） | 109,463,566 B | `c958402cc9d3f71610357214a249c42916e244960e279cd2fdbda6987ca9df53` |
| `recomp/out/sw8/T3DOTM`（ELF） | 128,163,952 B | — |
| `recomp/out/sw8/T3DOTM.stripped.elf` | 109,364,360 B | — |
| `recomp/out/sw8/T3DOTM.fix42.nro`（上一版，另存备回退） | 109,463,566 B | `61590f8a9ce6bcab304d4b4b02b4d80dfce36bd5c49f415e8fa4a780c156a228` |

`tools/verify_nro.py` 对 fix42d 判 **PASS**：text `0x055d0000`、rodata `0x0056a000`、data `0x00d02000`，合计 109,297,664 B（104.2 MiB），MOD0 bss `0x634e58`（6.2 MiB）。

> **fix42d 与 fix42 的 NRO 体积完全相同（109,463,566 B）**：代码只长了约 480 B，段按页对齐后大小不变。**只能按 SHA-256 认版本**。

## 5.2 交付包

- 全量工程包：`T3DOTM-switch-port.zip`（约 323,027,150 B，原地更新，含 `recomp/generated/` 与 codegen 产物）。
- 逐轮派发包：`T3DOTM_dispatch_fix36.zip` … `T3DOTM_dispatch_fix42d.zip`（每个约 40.9–42.1 MB，内层**单一**运行时文件 `T3DOTM.nro`；fix42 为 40,944,276 B，fix42d 为 42,137,593 B）。
- 配套说明：同名 `README_dispatch_fix36.md` … `README_dispatch_fix42d.md`（fix36 起同时落在工程根目录与 `.dumate/inbox`）。
- 符号表：`recomp/out/sw8/syms_fix42.txt`、`syms_fix42d.txt`（每版一份，供日后把日志里的 `imagen+0x…` 解析成函数名）。
- 本批提交：`a5db6c2`（fix42d 源码 + 本说明 + `README_dispatch_fix42d.md` + `recomp/icon_T3.png`）。**尚未推送**——本机到 `github.com:443` 连接不通（`Failed to connect to github.com port 443 after 2011 ms`），下次联网后 `git push origin main` 即可（快进）。

## 5.3 版本指纹表（只能按 SHA-256 认版本）

| 版本 | NRO 体积 | SHA-256（前缀） | 实机状态 |
| --- | --- | --- | --- |
| fix42d | 109,463,566 B | `c958402cc9d3f716…` | **尚未上机** |
| fix42 | 109,463,566 B | `61590f8a9ce6bcab…` | **尚未上机** |
| fix41 | 109,455,374 B | `f4cdab82c9639324…` | **尚未上机** |
| fix40 | 109,451,278 B | `3ba8f408667b19e8…` | **设备实测版本** |
| fix39 | 109,451,278 B | `29c14a1b…` | 体积与 fix40 相同 |
| fix26 | 109,434,894 B | `71e6b0c8cefa6e78…` | 历史 |

体积相同、只能靠 SHA-256 区分，**交付前务必核对哈希**（`certutil -hashfile T3DOTM.nro SHA256`）。fix42 与 fix42d **体积逐字节相同**，这条对这两版尤其要紧。

## 5.4 回退

- 回 fix42：`recomp/out/sw8/T3DOTM.fix42.nro`（已另存）或 `T3DOTM_dispatch_fix42.zip` 内的产物（`61590f8a…`）。
- 要复现「静默定格」现场，用 `T3DOTM_dispatch_fix40.zip` 内的产物（`3ba8f408…`）——它就是设备实测跑过的那一版。

# 六、已完成的修复链

## 6.1 三个阶段

| 阶段 | 版本区间 | 主题 |
| --- | --- | --- |
| A 启动 FATAL 收敛 | fix13 – fix29 | 逐个登记「未注册的间接分派地址」，把启动崩溃一步步推后 |
| B 映射预算与黑屏 | fix30 – fix39 | 把 guest 内存的池 / 窗口 / 页级三路做成有账目、有上限的调度，处理黑屏与进入定格 |
| C 缺页通路改造 | fix40 – fix42 | 从「真映射闸门」到「散页真映射」再到「单页真映射」，替换掉「每次访问一次影子模拟」的洪流 |

阶段 A 的手段集中在 `recomp/overrides.toml`：目前共 **91** 条覆盖项、注释标注到 **Batch 31**。它登记的是 codegen 未识别的 thunk / 空隙函数 / 空槽位（典型形态：4 字节 `blr` 空返回、12 字节 this-adjustment thunk、20 字节空隙）。**修改该表后必须重跑 codegen 再构建**。

阶段 A 的地址推进顺序（每轮实机都停在下一个未注册地址）：`0x8328B5C8` → `0x8255B3D8` → `0x830EA420` → `0x833CF038` → `0x8334D6A0` → `0x832F7068` → `0x8334D5C8` → `0x833D6FC8` → 大函数 `0x832F5648` 内部 → `0x82E869A0` → `0x827DC208`。其中 `0x830EA420` 一轮的根因是 overrides **误把一个函数体中间的指令**（`0x830EA410`）当成独立入口声明，反而让真正的入口漏登记——这是一个可复用的教训。

阶段 A 的另一条独立根因是 **TLS/EH**：libnx 的 TLS key 上限为 0..26 且只初始化调用线程的槽位，导致 `std::condition_variable_any::wait` 经 `pthread_getspecific` 读到垃圾值。修法是把 `kernel_state.h:396` 的 `condition_variable_any` 换成普通 `condition_variable` + 独立 mutex，并同步改 `kernel_state.cpp:650-679`（消费者）与 `1223-1246`（生产者）。修后游戏才真正进入 `modo: normal` 并渲染约 33 秒。

## 6.2 阶段 C 逐轮主题（fix36 起有独立派发文档）

| 版本 | 主题 |
| --- | --- |
| fix36 | 给宿主预留池加闲置上限，不在 init 阶段囤内存 |
| fix37 | 把缺页风暴限流到「每块每 2 秒一次」，并给宿主那约 1.6 GB 的占用定名 |
| fix38 | 把 guest 原始物理缓存里「无人读」的页交还给池 |
| fix39 | 让复活阶梯真正服务「落在 arena 的缺页」（无条件进入 + 步内清保护 + fault 路径按需回收） |
| fix40 | 给缺页加**真映射闸门**：无真映射时先借页、再清陈旧保护补缺、再影子仿真，三条都不成才 `svcBreak` 转 SEH 上报 |
| fix41 | 补「既无真映射也无影子」页的最后一级：按**单页 4 KB 散页**粒度真映射（花 2 个窗口条目） |
| fix42 | 改为**单页真映射**（只花 1 个窗口条目），并把预算做成「满了就换最老一页」的自保策略 |
| fix42d | **纯诊断**，不改行为：给 `RexGmFaultIn` 与单页真映射的每个拒绝点加动机码（`fi=` / `motivo42=`），每个码只打印第一条 |

# 七、当前技术结论（接手必读）

## 7.1 现场定性：不是崩溃，是静默定格

最近一批 6 份日志（`rex_crash(26)`、`rex_latido(15)`、`rex_perfil(25)`、`rex_stderr(26)`、`T3DOTM_001(25)`、`T3DOTM_002(23)`）经判读指向 **fix40 产物**，且是**定格不是崩溃**：

| 判据 | 读数 |
| --- | --- |
| `[fix40] reintento sin mapeo real` | 569 条，且**只**出现在 `rex_stderr(26).log`；`[fix41]`、`[fix42]` 均为 0 ⇒ 实测版本是 fix40 |
| 569 条的字段 | 全部 `via=sombra`、`real=0`、`manejador=0`、`servido=1`；`escritura` 中 306 写 / 263 读 |
| 计数走势 | `n` 从 0 累计到 **2,211,840**；地址 `0xBF9A0260` → `0xFF4FFCF8` |
| 致命串 | `fatal` / `svcBreak` / `diagAbort` / `page fault` / `Data Abort` **全为 0**，且**无** Atmosphere 崩溃报告 |
| 帧率 | 心跳末行 `t=233.8s fps=1.0 pres=79 lento=218s`，即 233.8 s 内仅 79 帧，**均值约 0.34 fps**，93% 时间被判为卡顿 |
| CPU / 线程 | `CPU total 236–245%`（上限 400%），单线程 `XThread42124AE0` **98.3–99.3%** |
| 缺页处理速率 | `manejador SDK` 稳态 **5,991–8,079 次/s**（起步 22,896） |
| 进程内存 | `proceso 3185/3189 MB`，**只剩约 4 MB**；`limite de mapeo 0/0 MB` |
| 时钟 | `CPU 1020.0 / GPU 460.8 / 1600.0 MHz` ⇒ **未超频**；SoC 45.6 → 46.8 °C ⇒ 排除过热降频 |

量级换算（全部用实测数）：`2,211,840 ÷ 233.8 s ≈ 9,460 次/s`，`233.8 s ÷ 2,211,840 ≈ 106 µs/次`。结论是**引擎在动，但慢到看不见**：不崩、不死锁，纯粹被「每次访问一次异常 + 一次影子模拟」的通路拖死。

## 7.2 fix42 做了什么

改动落在 `repos/nfsmw-nx/sdk/src/core/` 两个文件，合计 13 处、`+180 −8` 行。

`guest_memory_switch.cpp`（改后 3,970 行 / 191,890 B / 纯 CRLF）新增：`State::paginas_vistas`（键为「视图序号 + 页的映射偏移」）、`SoltarUnaPaginaVista`、`SoltarPaginasDeRango`、`ServirPaginaDeBloque`，以及导出符号 `RexGmServirPaginaDeBloque`；预算常量 `kPaginasVistasMax = 512`。

`exception_handler_switch.cpp`（改后 1,549 行 / 71,697 B）在步(2)（`ClearProtect` + `FaultIn`）之后、fix41 的 `suelta` 之前插入 **fix42 一级**（`via40 = "pagina42"`），并删掉与 `EmulateViaShadow` 重复的恒等 `sombra41` 一级。

阶梯的最终形态：

```text
prestamo（只读 watch）
  → fault-in（步(2)：ClearProtect + FaultIn）
    → pagina42（fix42：块已 materializado，单独映射这一页）
      → suelta（fix41：整块不可用时的散页真映射）
        → sombra（地板：影子模拟）
```

`ServirPaginaDeBloque` 有六道前置检查，任一不满足即返回 `false` 且不改变任何状态：地址须落在视图内；窗口偏移上有保护条目就不碰；所在块须已 materializado 且有影子；影子指针须按 4 KB 对齐；该「视图 + 页」已在登记里则不重复映射；登记满 512 条或总条目超上限时先释放**偏移最低**的一页（guest 游走往上走，最低偏移页最不可能回头）。

**fix42 不申请新预算**：512 条页登记约合 2 MB 窗口，写满就换最老的一页，因此在 `proceso 3185/3189 MB`（只剩约 4 MB）这种紧张现场也敢用。

诊断串按「前 32 条 + 每 4096 条」限流落盘：`[fix42] pagina de bloque servida`、`[fix42] pagina de bloque RECHAZADA rc=0x…`、`Hito: primera pagina de bloque servida`。

源码改前基线备份在同名 `.fix42.bak`（另存有 `.fix38` / `.fix39a` / `.fix40` / `.fix41.bak`）。改前基线指纹：`guest_memory_switch.cpp` 为 3,805 行 / 183,825 B / `06613b6e911d25a33b0c381fa60219e428823a996f551d24101275b604d0e6e0`；`exception_handler_switch.cpp` 为 1,542 行 / 71,028 B / `028ad459885b15ac6099f6a8928613659ab09303e413c57abdf1b46eeedd42c2`。

## 7.3 为什么不做「一次性上报」

早先设想把致命缺页一次性上报，但本批证明**致命那次已经不存在了**（`fatal` 串为 0），新的瓶颈是**吞吐**而不是「看不看得见」，所以改为限流诊断 + 单页真映射。60 帧需要的是把 `via=sombra` 换成 `via=pagina42`（每页映射一次，之后访问走正常内存，不再进异常）；单纯提频只能线性改善，不会改变量级。

# 八、未决事项与待验证（诚实清单）

1. **60 帧目标始终未取得实机数据**：最新实测仍是 0.2–0.3 fps。
2. **fix41、fix42、fix42d 均未上机**：设备跑的一直是 fix40；fix42 叠加在 fix41 之上，fix42d 又只是 fix42 的诊断版，三者会一起接受第一次实机检验，因此本批读数**不能**用来单独判 fix41。
3. **步(2) 为什么每次失败，仍是两说**：其一，`RexGmFaultIn` 记账门陈旧（`view_mapped` 说块已进过视图）；其二，`MapWindowRange` 因进程只剩约 4 MB 被内核静默拒绝。**fix42d 已把这一项变成一次运行可答**：`fi=6` 即第一说、`fi=7` 即第二说。
4. **剖析热点只定位到地址，没定位到函数名**：停顿窗口的 pc 集中在 `imagen+0x5521xxx` 一小簇（`0x55218E0` 出现 33 次，多线程同簇），但手上没有与 fix40 产物同期的符号表，fix42 重链后地址又位移，故本轮**故意不给该簇命名**。本轮已补：为 fix42 产物另存了一份 `syms_fix42.txt`（150,283 条）；并且实测核对过——**fix42 的符号表与 10/26 的旧符号表在同一批地址上给出完全不同的函数名**（如 `0x55218E0` 在旧表是 `set_ones+0x80`、在 fix42 表是 `select+0x5B0`），所以旧地址簇不能靠任何现存符号表解出。今后每版产物都应同时归档 `syms_<版本>.txt`。
5. **两个地址族只定位到地址、没定位到调用者**：`[fix15]` 的 `far=0x260c401880 / 0x3282401880`、`invitado=0x10401880`，以及 `[fix18]` 的 zero-load 连续 14 条（从 `#1` 到 `#53249`，`invitado=0x36A00000…0x36AD0000`，`instr=0xB9400002`）。
6. **`[fix28] errno=5` 与心跳 `log=0KB(rc 0xFFFFFFFF)` 是否同因未确证**：两份游戏日志本身各有约 58 KB 内容，说明写入是阶段性失败而非全程失败。
7. **883 MB 块（guest `0x46F90000`，`len=0x37080000`）为何一次性 commit 未查**：两份游戏侧日志的**最后一行**都停在 `fix13` / `fix14` 为这块做的预分配上，之后再无任何游戏日志，与定格时间点重合，但「谁要的、为什么要整块」尚未定位到调用者。
8. **快照 `rex_crash(26).log` 的触发条件未确证**：它本批不含致命串（上一批含 2 条），所以无法由内容推出是谁写的；两组 pc 只能证明是两次独立运行。
9. **`[fix32]` 读不到资源上限**：`svcGetInfo(ResourceLimit) rc=0x0000E401`，因此「映射上限到底多少」至今是探针不是事实；fix42 的预算策略因此不靠上限假设，只用自保策略。
10. **落地时踩过的坑（已修，留档）**：fix42 的代码块最初被插进 `/* … */` 注释内，重排后又落到 `} // namespace` 之外。结论是**改这两个文件不要用文本编辑器式的整段替换**，必须按字节精确插入并绕开注释与命名空间边界；改完用 `nm` 确认新符号落在匿名命名空间（如 `_ZZN12_GLOBAL__N_1L20ServirPaginaDeBloqueEmE…`）。

# 九、下一批复测规程

## 9.1 步骤

1. 备份旧档，把 fix42 的 `T3DOTM.nro` 放入 `sdmc:/switch/Transformers3DOTM/`（覆盖旧档），先核对 SHA-256。
2. 清掉上一批日志，避免混淆；`[fix42]` 串本身也可作版本判别。
3. **不要开超频**。
4. 冷启动后让现场至少持续 5–10 分钟，要看到 `[fix42]` 计数成长。
5. 退出后把 `sdmc:/switch/Transformers3DOTM/logs/` 下的 `rex_latido*.log`、`rex_perfil*.log`、`rex_stderr*.log`、`rex_crash*.log` 与 `T3DOTM_00X.log` 打包回传 `.dumate/inbox`；若崩溃，另附 `sdmc:/atmosphere/crash_reports/` 的报告。

**这一批要看三件事：`[fix42]` 串的成长、`[fix40]` 串里 `via=` 的比例、以及 `fps` 有没有动。**

## 9.2 判读表

| 串 / 读数 | 医好长什么样 | fix40 现场读数 |
| --- | --- | --- |
| `[fix42]` 串总数 | 出现，且 `n` 持续增长 | 0 |
| `[fix40] … via=pagina42` | 占多数（>90%） | 0（该级不存在），`via=sombra` 569/569 |
| `[fix40] … via=sombra` | 骤降 | 569 条（全部） |
| `[fix42] pagina de bloque RECHAZADA` | 不出现或极少 | 0 |
| `[fix42] … entradas=x/…` 的 `x` | 稳定在 512 内，`soltadas` 同步增长 | 0 |
| `manejador SDK` 次/s | 降一个量级 | 6.0k–8.1k（起步 22.9k） |
| 心跳 `fps` | 稳定非 0，且随内容变化 | 0.0（末段 1.0），均值约 0.34 |
| 心跳 `lento` | 不再占满时长 | 218 s / 233.8 s（93%） |
| `[fix39] fatal sin servir` | 不出现 | 0 |
| `[fix28]` / 心跳 `log=` | `rc=0`、`log` 有 KB | `errno=5`、`log=0KB(rc 0xFFFFFFFF)` |
| `[fix32] limite de mapeo` | 能读到上限 | `rc=0x0000E401`（读不到） |
| 时钟 `relojes:` | `CPU 1020 / GPU 460.8 / 1600` = 未超频 | 本批即此 |
| `[fix42d] fault-in rechazado motivo=N`（一次性，每个码一条） | 看分布；理想是没有（步(2) 不再失败） | fix42/fix40 无此串（0） |
| `fi=`（周期行内） | 同一动机码主导时按 3.1 表定位 | — |
| `motivo42=`（周期行内） | 6 = 登记陈旧 / 2 = 被 watch / 8 = 内核拒绝 / 4 = 块未材料化 | — |

> `fi` 与 `motivo42` 的码表见 `README_dispatch_fix42d.md` 第三节。**判读优先级**：先看 `via=pagina42` 占比，再看 `motivo42` 分布，最后用 `fi` 定步(2) 的根因。

## 9.3 崩溃若重现时的读法

1. `[fix42]` 有且 `n` 在涨、但仍崩：页已落地，仍有别的形态没被服务；核对新的 `[fix39] fatal sin servir` 里的 `off=` / `pag=` / `trozo=` 是否已不再是本批地址族（`0xBF9A0260…0xFF4FFCF8`）。
2. 一条 `[fix42]` 都没有且崩溃：请求根本没走到新阶梯，看 `[fix40]` 的 `via=` 落到哪一级，以及 `RECHAZADA` 的 `rc=`。
3. `RECHAZADA rc=0x0000CE01` 之类内核拒绝码大量出现：内核不让映射，方向转为「降低同时驻留」或「回 Xbox 侧拆块」。
4. `RECHAZADA rc=0x00000000`：拒绝不是内核给的，而是前置检查挡的（保护条目 / 无影子 / 不对齐 / 已登记）。**fix42d 起不用再靠猜**：周期行里的 `motivo42=` 直接给出是哪一道检查（码表见 `README_dispatch_fix42d.md` 3.2；注意每个码"只报第一条"的那条一次性串被 linker 回收了，见 5.1 的说明，判读仍靠采样行）。

# 十、协作与操作纪律

以下约定是历轮实机排查沉淀下来的，接手时请沿用：

- **判定设备实际跑的版本前，先向用户核实**，不要基于推断直接下结论；版本判别优先用产物内新增串（如 `[fix42]`、`via=pagina42`）与 SHA-256。
- **实验纪律**：改文件前先停进程；对照实验串行执行（不要并发跑对照）；结束时结束脚本自身 PID；每轮实验前恢复存档、清残留；判读用量化口径（如以 red%/cyan% 判死态），不靠观感。
- **不删 `.ninja_log` / `.ninja_deps`**；长构建后台跑并落地日志；日志落地要确认（曾出现心跳全程 `log=0KB` 的情况）。
- **给用户充足阅读与思考时间**：抛出方案后完整静态呈现并等待明确作答，不催促、不默认通过；用户尚未写完答复时不抢先推进。
- **工程包原地更新**：交付 zip 与 README 同名更新、不累积多份；校验工程包完整性时严格核对缺失或未更新项。
- **`repos/` 下的参考克隆与 `tools/xenia-canary/` 已被 gitignore 排除**，不要把它们提交上去。
- **游戏原始素材、TU/DLC、构建产物一律不入库**。

# 十一、关键入口清单

| 用途 | 路径 |
| --- | --- |
| 工程根 / git 仓库根 | `J:\XBOX360 port\Transformers Dark of the Moon` |
| 远端仓库 | `https://github.com/mzy1996/Transformers3DOTM-NX` |
| 本轮改动落点 | `repos/nfsmw-nx/sdk/src/core/guest_memory_switch.cpp`、`exception_handler_switch.cpp` |
| 函数覆盖表 | `recomp/overrides.toml`（91 条，注释到 Batch 31） |
| codegen 入口 | `recomp/codegen_t3dotm.sh` |
| 构建入口 | `scripts/build_and_verify.sh`；工具链 `tools/switch/cmake/switch-devkitA64.cmake` |
| 产物校验 | `tools/verify_nro.py` |
| 产物 | `recomp/out/sw8/T3DOTM.nro` |
| 实机日志回传 | `.dumate/inbox/`（约 184 个文件） |
| 设备日志目录 | `sdmc:/switch/Transformers3DOTM/logs/` |
| 崩溃报告 | `sdmc:/atmosphere/crash_reports/` |
| 最新派发说明 | `README_dispatch_fix42.md` |
| 工程说明 | `README.md`（英文）、`README_zh.md`（中文） |
| 方法学参考 | `.dumate/inbox/porting-a-360-game-prompt.md` |
| 游戏原始文件 / TU 融合 | `game/`、`update/`、`patched/`；TU 源在 `J:\XBOX360 port\TFDOTM TU` |

# 十二、建议的下一步

1. **先跑 fix42d 复测**（等价于 fix42 + 诊断），按第九节判读；若 `via=pagina42` 占多数且 `fps` 脱离 0，说明通路改造方向正确，继续做预算与驻留优化。
2. 若 `motivo42=6`（登记陈旧）占多数：fix43 应在拒绝前用 `svcQueryMemory` 复核该页是否真的还在映射里，并在 `RexGmProtect` 撤页时同步清 `paginas_vistas`（已核实 `guest_memory_switch.cpp:3807` 的 watch 撤页不做同步）。这是不改语义的补漏，优先级高于加新阶梯。
3. 若 `motivo42=2`（被 watch 的页）占多数：这些页本来就不该用「直接映射」服务；方向是理顺 watch 生命周期（谁装、何时可撤），或用带 watch 语义的写路径，而不是继续加映射阶梯。
4. 若 `RECHAZADA` / `motivo42=8` 大量带内核拒绝码，优先处理「同时驻留过高」，而不是继续加阶梯。
5. 若性能提升后仍离 60 帧远，再按 `CPU 1020 / GPU 460.8 / 1600` 这套**官方上限口径**做帧率优化，不越界超频。
6. 每次改动沿用「按字节精确插入 + 备份 `.bak` + 增量构建 + `verify_nro.py` + 产物内 `strings` / `nm` 核对 + 归档 `syms_<版本>.txt` + 更新同名单轮 README」的闭环，并在完成后原位更新交付 zip。
7. **构建注意（本轮新增的坑）**：(a) 本机只有 `ninja` 的原生 Windows 版在 `C:\Users\Administrator\AppData\Roaming\qianfan-desktop-app\lightsandbox\python-user\Python313\Scripts\ninja.exe`，`c:\devkitPro\msys2\usr\bin\ninja.exe` 会走 `/bin/sh` 把 Windows 反斜杠路径吃掉（`C:UsersAdministrator… command not found`），不可用；(b) 在 DSH 沙箱的 `workspace-write` 下 ninja 驱动构建会挂住（它给子进程建管道），需要 `danger-full-access` 才能跑；也可绕过 ninja，直接用链接命令行单跑链接步骤（沙箱内可行，本轮的 `recomp/out/sw8/fix42d_link.bat` 就是）；(c) LTO 链接内存吃紧，出现过 `lto1.exe: out of memory allocating 420784 bytes`，重试即可；(d) `POST_BUILD` 的 `elf2nro --icon=` 指向 `recomp/icon_T3.png`，而图标实际在工程根，缺了会以 `Failed to open input icon!` 失败并留下 109,297,664 B 的半成品 NRO —— 已把 `icon_T3.png` 复制到 `recomp/` 修好，看到这个长度就知道是打包没跑完。