# T3DOTM Switch 移植 · fix42d 派发说明（fix42 + 纯诊断）

> 主题：**不修任何东西的一版**。行为与 fix42 完全一致，只把「这一页为什么没被服务」从"看不出来"变成"日志里有码"。目的是一次上机同时回答交接文档第八节第 3 项（步(2) 为什么每次失败）和第九节 9.3 的读法问题（`RECHAZADA` 是内核挡的还是前置检查挡的）。
>
> 一句话：**fix42 第一次上机，如果 `via=pagina42` 占多数，这一版就当 fix42 用；如果仍然是 `via=sombra`，这一版直接告诉你卡在哪一级，不用再等下一轮改代码。**

---

## 一、这一版是什么、不是什么

| 项 | 内容 |
| --- | --- |
| 基线 | fix42（`T3DOTM.nro` 109,463,566 B，SHA-256 `61590f8a…c156a228`） |
| 改动性质 | **纯诊断**：只新增「动机码」并写日志，**没有改动任何一条判断条件**，没有新增预算、没有新增阶梯 |
| 行为差异 | 无。`RexGmFaultIn`、`RexGmServirPaginaDeBloque` 仍是原来的入口，签名不变，内部改成带 `int* motivo` 的实现，原入口做转发 |
| 为什么值得发 | 设备上的读数稀缺：fix41/fix42 至今没上机。这一版的额外信息是"顺带"的，不额外占用一次实机运行 |

### 1.1 与 fix42 的判读关系

- `[fix42] pagina de bloque servida` 还在，`via=pagina42` 还在 → fix42 的通路仍然生效，读数与 fix42 同义。
- 新增的只有两类串：`[fix42d] fault-in rechazado motivo=N`（一次性，每个码一条），以及 `[fix40]` 周期行尾部新增的 `fi=` / `motivo42=` 两个字段。原计划的 `[fix42d] pagina de bloque: primer rechazo` 一次性串被 linker 回收了，见 5.1——不影响判读。

---

## 二、改动清单

改动仍只落在 `repos/nfsmw-nx/sdk/src/core/` 两个文件（另加一个头文件声明），合计 **+147 行、−23 行**（其中绝大部分是把原函数体按行搬进带 `motivo` 的版本，逻辑逐条对应；新增的净行数是 101 + 26 + 1 = 128 行）。

### 2.1 `guest_memory_switch.cpp`（3,970 → 4,071 行）

| 行 | 内容 |
| --- | --- |
| 2071 | `TextoMotivo42()`：动机码 → 西语短名 |
| 2086 | `AnotarMotivo42()`：每个动机码**只在第一次**打印一条，不刷屏 |
| 2094 | `ServirPaginaDeBloqueMotivo()`：fix42 的六道前置检查原样保留，每道返回前记一个码 |
| 3218 | `extern "C" RexGmServirPaginaDeBloqueMotivo(void*, int*)`：给异常处理器用 |
| 3211 | `extern "C" RexGmServirPaginaDeBloque(void*)` 改成转发，并沿用一次性动机日志 |
| 3508 | `RexGmFaultInMotivo()`：`RexGmFaultIn` 的五个早退点各记一个码 |
| 3560 | `RexGmFaultIn()` 保留为转发（`motivo == nullptr`），调用点不受影响 |

### 2.2 `guest_memory_switch.h`

新增一行声明：`bool RexGmFaultInMotivo(uint64_t window_address, int* motivo);`（`RexGmFaultIn` 声明保留）。

### 2.3 `exception_handler_switch.cpp`（1,549 → 1,571 行）

| 行 | 内容 |
| --- | --- |
| 118 | `extern "C" RexGmServirPaginaDeBloqueMotivo` 声明 |
| 1402–1429 | 步(2)：`RexGmFaultInMotivo` + 失败时按码**首次**打印 `[fix42d] fault-in rechazado motivo=…` |
| 1439–1444 | fix42 一级：改调带码的入口，`motivo42` 留给周期行 |
| 1466–1467 | `[fix40]` 周期行尾部新增 `fi=%d motivo42=%d` |

### 2.4 源码备份

改前基线保留为同名 `.fix42d.bak`（`guest_memory_switch.cpp` 191,890 B、`guest_memory_switch.h`、`exception_handler_switch.cpp` 71,697 B）。补丁脚本：`.dumate/tmp/fix42d_patch.py`（按字节插入，带唯一性断言）。

---

## 三、新增日志怎么读

### 3.1 `fi=`：步(2)（`RexGmClearProtect` + `RexGmFaultIn`）为什么没成

| 码 | 文本 | 含义 | 指向的下一步 |
| --- | --- | --- | --- |
| 1 | `sin base` | `RexGmInit` 没建起来 | 不该出现；出现即初始化失败 |
| 2 | `sin vista` | 该地址不在任何视图里 | 视图布局问题，不是缺页问题 |
| 3 | `proteccion` | 清了这一页的保护后，**仍然**有保护条目 | 步(2) 的清保护粒度不够（可能是范围条目/被立刻重挂），fix43 应保留 watch 语义去服务，而不是硬清 |
| 4 | `vista nula` | 索引有、`ViewOf` 为空 | 簿记空洞 |
| 5 | `sin bloque` | `ChunkAt` 找不到块 | 该地址没被 commit 过；影子能服务说明走的是另一条路 |
| 6 | `ya en la vista` | `view_mapped` 说整块已进视图 | **交接文档第八节第 3 项的第一说**：`view_mapped` 记录陈旧（fix39 把别名还回去，权限簿记没跟上） |
| 7 | `mapeo bloque` | `MapChunkIntoView` 失败（材料化或 `MapWindowRange` 被拒） | **第 3 项的第二说**：内核不放行；`rc` 看 `fix37`/`fix39` 的既有打印 |

### 3.2 `motivo42=`：fix42 的单页真映射为什么被拒

| 码 | 文本 | 含义 | 指向的下一步 |
| --- | --- | --- | --- |
| 1 | `sin vista` | 同 fi=1/2 | 视图问题 |
| 2 | `proteccion` | 该页此刻有保护条目 | 被 watch 的页不能用"直接映射"服务，需要带 watch 语义的写入路径 |
| 3 | `sin bloque` | 块描述符不在 | 该地址没有 commit |
| 4 | `sin sombra` | 块在但没有影子 | 页没法映射；只能等块材料化 |
| 5 | `desalineada` | 影子页不是 4 KB 对齐 | 不该出现；出现就要先对齐材料化 |
| 6 | `ya registrada` | 这个「视图+页」已经登记过 | **登记陈旧**：登记说已映射、内核其实已把它撤了。已核实：`RexGmProtect()` 装 watch 时会直接 `svcUnmapProcessMemory` 撤页（`guest_memory_switch.cpp:3807`），**不会**同步清 `paginas_vistas`。所以「被 fix42 服务过、之后又被 watch」的页必然落进这一码。fix43 要么在拒绝前用 `svcQueryMemory` 复核一次并在撤销时同步登记，要么（更根本）把 watch 生命周期理顺——watch 在的页本来就不该被直接映射 |
| 7 | `presupuesto` | 登记满 512 且连"换最老一页"都失败 | 预算/驻留问题 |
| 8 | `kernel` | `MapWindowRange` 被内核拒（`rc` 见同批 `[fix42] … RECHAZADA rc=`） | 内核限制；按第九节 9.3 转"降低同时驻留" |

### 3.3 判读顺序（这一版的核心产出）

1. **`via=pagina42` 占比**：>90% ⇒ fix42 成立，直接进性能优化。
2. **仍是 `via=sombra`**：看 `motivo42=` 的分布 ——
   - 以 **6** 为主 ⇒ 登记陈旧，fix43 加"拒绝前复核"，成本一次 `svcQueryMemory`；
   - 以 **8** 为主 ⇒ 内核不让映射，方向改为降低同时驻留；
   - 以 **2** 为主 ⇒ 被 watch 的页，要改服务方式（不能清保护硬映射）；
   - 以 **4** 为主 ⇒ 块没材料化，问题回到 `MaterializarBloque`。
3. **`fi=` 的分布**回答第八节第 3 项：**6 多还是 7 多**，一锤定音。
4. 若 `motivo42` 全部是 0 且 `via=pagina42` 为 0：说明请求根本没走到 fix42 一级（例如先被 `prestamo`/`fault-in` 服务），看 `via=` 落在哪。

---

## 四、复测步骤（与交接文档第九节相同，只多一条）

1. 备份旧档，把本包内的 `T3DOTM.nro` 放到 `sdmc:/switch/Transformers3DOTM/`（与 `game/`、`update/`、`patched/` 同级），先核对 SHA-256。
2. 清掉上一批日志；**不要开超频**。
3. 冷启动后持续 5–10 分钟。
4. 退出后打包回传 `logs/` 下的 `rex_latido*`、`rex_perfil*`、`rex_stderr*`、`rex_crash*` 与 `T3DOTM_00X.log`；若崩溃另附 `sdmc:/atmosphere/crash_reports/`。
5. **新增**：`rex_stderr.log` 里搜 `fix42d`——每个动机码只有第一条，位置很靠前，容易找。

---

## 五、产物指纹

| 产物 | 体积 | SHA-256 |
| --- | --- | --- |
| `recomp/out/sw8/T3DOTM.nro`（fix42d） | 109,463,566 B | `c958402cc9d3f71610357214a249c42916e244960e279cd2fdbda6987ca9df53` |
| `recomp/out/sw8/T3DOTM`（ELF） | 128,163,952 B | — |
| `recomp/out/sw8/T3DOTM.stripped.elf` | 109,364,360 B | — |
| `T3DOTM_dispatch_fix42d.zip` | 42,137,593 B（内层单一 `T3DOTM.nro`，42,137,475 B） | 内层哈希同第一行 |

- `tools/verify_nro.py` 判 **PASS**：text `0x055d0000`、rodata `0x0056a000`、data `0x00d02000`，合计 109,297,664 B（104.2 MiB），MOD0 bss `0x634e58`（6.2 MiB）。
- **注意体积与 fix42 完全相同（109,463,566 B）**：代码只长了约 480 B，段按页对齐后 NRO 大小不变。**只能按 SHA-256 认版本** —— fix42 是 `61590f8a…c156a228`，fix42d 是 `c958402c…7ca9df53`。
- 版本判别（产物内字符串）：`fix42d` 出现 1 次（`[fix42d] fault-in rechazado motivo=`）、`motivo42` 1 次（周期行格式串）。fix42 产物里这两个串都是 0。
- 符号表：`recomp/out/sw8/syms_fix42d.txt`（150,287 条，7,342,156 B）已归档，`RexGmFaultInMotivo`、`RexGmServirPaginaDeBloqueMotivo`、`(anonymous namespace)::ServirPaginaDeBloqueMotivo` 均在表内。

### 5.1 一个已知的、无害的偏差

`AnotarMotivo42()`（"每个动机码只打印第一条"的那条 `[fix42d] pagina de bloque: primer rechazo motivo=N`）**没有进固件**：它只被 `RexGmServirPaginaDeBloque()` 这个旧入口调用，而异常处理器改调了带码的新入口，旧入口在 `-ffunction-sections` + `--gc-sections` 下被整段回收，`AnotarMotivo42` 与 `TextoMotivo42` 随之一起没了（`syms_fix42d.txt` 里查不到这两个符号，可自证）。

影响：**判读不受影响**。`motivo42=` 仍然出现在每一行 `[fix40]` 周期日志里（`n < 32` 全打 + 之后每 4096 条一条），风暴一开始的前 32 行进日志时就把分布带出来了。只是少了一条"首次即录"的保险。修它需要重链一次（约 55 分钟），本版**故意不改**——诊断信息已经够用，不值得再压一轮实机时间。

## 六、回退

- 回 fix42：`recomp/out/sw8/T3DOTM.fix42.nro`（已在本机另存，哈希 `61590f8a…`）或 `T3DOTM_dispatch_fix42.zip`。
- 回 fix40（设备实测过的那一版）：`T3DOTM_dispatch_fix40.zip`（`3ba8f408…`）。
- 源码回退：`repos/nfsmw-nx/sdk/src/core/*.fix42d.bak` 覆盖回同名文件即可（无其它文件依赖）。

## 七、构建记录

- 增量编译：三个 TU（`exception_handler_switch.cpp`、`memory_switch.cpp`、`guest_memory_switch.cpp`）**0 错误**。
- 链接：`-flto=1 -flto-partition=balanced`，本机约 **55 分钟**（18:52 → 19:47）。第一次尝试在 `lto1.exe: out of memory allocating 420784 bytes` 处失败，重跑成功。
- 链接后的打包步骤最初失败于 `elf2nro: Failed to open input icon!`：`POST_BUILD` 里图标路径是 `recomp/out/sw8/../icon_T3.png`，即 `recomp/icon_T3.png`，而图标实际在工程根目录。已把 `icon_T3.png` 复制到 `recomp/`（149,462 B）后重跑打包步骤，`elf2nro` 返回 0。**下一版构建不会再踩这个坑。**
- 警告仍是历史两条（`using serial compilation of 128 LTRANS jobs`、`creating DT_TEXTREL in a PIE`），判据是错误数为 0。
