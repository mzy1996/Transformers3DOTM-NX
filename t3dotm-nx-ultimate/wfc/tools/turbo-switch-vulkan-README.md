# Turbo Switch Vulkan — 2.0 (Оптимизированный Vulkan для Nintendo Switch)

[![Release v2.0](https://img.shields.io/github/v/release/kkozhelin/turbo-switch-vulkan?label=Release)](https://github.com/kkozhelin/turbo-switch-vulkan/releases/latest)
[![Mesa 26.2.3 NVK](https://img.shields.io/badge/Mesa-26.2.3%20NVK-blue.svg)](https://github.com/danfromtico/mesa-switch)
[![Platform](https://img.shields.io/badge/Nintendo%20Switch-Tegra%20X1%20GM20B%20%7C%20devkitA64-e60012.svg)](VALIDATION.json)
[![License: MIT](https://img.shields.io/badge/License-MIT-green.svg)](LICENSE)

[English](README.en.md) | [Changelog](CHANGELOG.md) | [Скачать готовые сборки (Releases)](https://github.com/kkozhelin/turbo-switch-vulkan/releases/latest)

Автор: [kkozhelin](https://github.com/kkozhelin).

**Turbo Switch Vulkan** — готовый к использованию, автономный и аппаратно проверенный статический драйвер Vulkan **Mesa 26.2.3 NVK** (`libvulkan.a`) для **Nintendo Switch** (`aarch64-none-elf`, Cortex-A57 + NVIDIA Tegra X1 GM20B, Horizon OS / `devkitA64`) поверх [`danfromtico/mesa-switch`](https://github.com/danfromtico/mesa-switch).

Подходит для любых homebrew-приложений, движков, эмуляторов и статических рекомпиляций на Switch с рендером на Vulkan. Репозиторий не содержит игровых ресурсов, ключей консоли или кода конкретных игр.

---

## 1. Где скачать готовый драйвер (раздел GitHub Releases)

Поскольку готовые архивы `libvulkan.a` (~120 МиБ без сжатия) превышают лимит файла Git (100 МБ), бинарные сборки публикуются в разделе **Releases** этого репозитория в двух вариантах:

| Архив в Releases | Кому подходит | Что внутри |
|---|---|---|
| **`turbo-switch-vulkan-v2.0-standard.zip`** | **Всем обычным проектам (рекомендуется по умолчанию)** — стандартный системный аллокатор | `lib/libvulkan.a` (~26.4 МиБ ZIP), `stubs/switch_elf_stubs.c`, `VALIDATION.json`, `INSTALL.txt` |
| **`turbo-switch-vulkan-v2.0-redirect-alloc.zip`** | Проектам со своим менеджером памяти, которым нужно перехватывать вызовы `memalign` / `free` внутри драйвера | `lib/libvulkan.a` (~26.6 МиБ ZIP), `stubs/nvk_bench_shims.c`, `stubs/switch_elf_stubs.c`, `VALIDATION.json`, `INSTALL.txt` |

Если вам нужен минимальный порог входа — скачайте **`turbo-switch-vulkan-v2.0-standard.zip`** из **Releases** и подключите по инструкции ниже (Docker при этом не нужен).

---

## 2. Инструкция по подключению в ваш проект (`devkitA64`)

### Вариант A — Через `Makefile` (`devkitA64` / `libnx`)

Распакуйте архив, например, в `third_party/turbo-vulkan/` вашего проекта и укажите путь к `lib` **до** стандартных `$(PORTLIBS)`:

```makefile
TURBO_VK_DIR := $(CURDIR)/third_party/turbo-vulkan

LIBDIRS := $(TURBO_VK_DIR)/lib $(PORTLIBS) $(LIBNX)
LIBS    := -Wl,--start-group -lvulkan -lexpat -lzstd -lz -lnx -lstdc++ -lm -Wl,--end-group
```

Также добавьте в список исходников `stubs/switch_elf_stubs.c` (это минимальные заглушки `libelf` для модуля `nv_cubin.c.o`, если у вас не слинкован полный `libelf`).

### Вариант B — Через `CMake` (кросс-компиляция с `devkitA64`)

```cmake
set(TURBO_VK_DIR "${CMAKE_SOURCE_DIR}/third_party/turbo-vulkan")

add_library(turbo_vulkan STATIC IMPORTED GLOBAL)
set_target_properties(turbo_vulkan PROPERTIES
    IMPORTED_LOCATION "${TURBO_VK_DIR}/lib/libvulkan.a"
)

# Минимальные заглушки libelf (если не используется системный libelf)
add_library(turbo_vk_stubs STATIC
    "${TURBO_VK_DIR}/stubs/switch_elf_stubs.c"
)

target_link_libraries(your_switch_target PRIVATE
    "$<LINK_GROUP:RESCAN,turbo_vulkan,turbo_vk_stubs,expat,zstd,z,nx,stdc++,m>"
)
```

> [!IMPORTANT]
> **Порядок библиотек при статической линковке важен**: `-lvulkan` должен идти **перед** `-lexpat -lzstd -lz -lnx -lstdc++ -lm` (в старых версиях CMake без `LINK_GROUP` можно использовать `-Wl,--start-group ... -Wl,--end-group`). Заголовки `<vulkan/vulkan.h>` совместимы со стандартными заголовками Mesa 26.2.3 / `devkitPro` `vulkan-headers`.

### Вариант C — Если используете сборку `-RedirectAlloc` (`redirect-alloc.zip`)

При сборке с `-RedirectAlloc` скрипт `build_mesa_inside.sh` запускает `aarch64-none-elf-objcopy --redefine-sym` и переименовывает в `libvulkan.a` **ровно два символа** аллокатора:
- `memalign` → `p2_nvk_memalign(size_t alignment, size_t size)`
- `free` → `p2_nvk_free(void *ptr)`

Готовый образец реализации с точными сигнатурами лежит в [`bench/nvk_bench_shims.c`](bench/nvk_bench_shims.c) (и в `stubs/nvk_bench_shims.c` внутри архива `redirect-alloc.zip`).

### Совместимость дискового кеша шейдеров
В драйвере зафиксирован детерминированный `NVK_BUILD_ID_OVERRIDE = 6e3bcc7a6594e38a3175f10a9495c499a9a53e06`. Благодаря этому при обновлении вашей программы с новой версией библиотеки старые кеши пайплайнов (`VkPipelineCache`) продолжают валидироваться и не вызывают повторного статтера.

### Переключатели для отладки в рантайме
Все оптимизации включены по умолчанию. Для отладки совместимости любую оптимизацию можно отключить отдельно без пересборки драйвера:

1. **Через переменные среды** (`setenv("<ИМЯ>", "0", 1)` **до** `vkCreateInstance` / `vkCreateDevice`):

| Переменная среды | По умолч. | Что отключает при `"0"` |
|---|---:|---|
| `NVK_SWITCH_FAST_MEM_ALLOC` | `1` | Отключает пропуск `memset(0)` на пользовательские аллокации (`NVKMD_MEM_NO_ZERO`); расширение BO-кеша `256 → 512` задаётся при сборке |
| `NVK_SWITCH_FAST_FENCE_POLL` | `1` | Отключает lockless/seqlock быстрый опрос syncpoint и кеш `fast_completed_seq` |
| `NVK_SWITCH_FAST_SUBMIT` | `1` | Возвращает стандартный путь `QueueSubmit2` в `vk_queue` / `nvk_queue` |
| `NVK_SWITCH_FAST_SYNC_LOCKLESS` | `1` | Возвращает полную блокировку при upload-flush |
| `NVK_SWITCH_FAST_BIND_PIPELINE` | `1` | Возвращает стандартный путь привязки графического пайплайна |
| `NVK_SWITCH_FAST_DESC_CBUF` | `1` | Возвращает стандартный путь `nvk_bind_descriptor_sets` |
| `NVK_SWITCH_FAST_CBUF_XGROUP` | `1` | Отключает фильтрацию активных `dirty_cbuf_groups_mask` и non-bindless быстрый путь |
| `NVK_SWITCH_FAST_DYN_HW` / `V3` | `1` | Отключает теневой HW-кеш динамических состояний (`blend_eq`, `ms_valid_mask`, viewport/scissor/VI) |
| `NVK_SWITCH_FAST_CMD_RESET` | `1` | Возвращает полный `memset` при `vkResetCommandBuffer` |
| `NVK_SWITCH_FAST_BARRIERS` / `DIRECT` | `1` | Возвращает стандартную обработку `vkCmdPipelineBarrier2` |
| `NVK_SWITCH_FAST_ZCULL` | `1` | Отключает fast ZCULL |
| `NVK_SWITCH_FAST_PIPE_STATE` | `1` | Отключает кеширование/сжатие проверок pipeline state |
| `NVK_SWITCH_FAST_SHADER_FLUSH` | `1` | Возвращает стандартный `nvk_cmd_flush_gfx_shaders` |
| `NVK_SWITCH_FAST_DRAW_PATH` | `1` | Возвращает стандартный путь `CmdDraw*` |
| `NVK_SWITCH_FAST_ROOT_DESC` / `DESC_UPDATE` / `DESC_POOL` | `1` | Отключают оптимизации root descriptors, `vkUpdateDescriptorSets` и `ResetDescriptorPool` |

2. **Через weak C-переключатели** (без env-переменных; достаточно выставить `0` из C/C++ до создания устройства):
   - `extern int p2_nvk_fast_va_cache;` — `0` отключает 12-бакетный LRU-кеш виртуальных адресов Horizon.
   - `extern int p2_nvk_fast_compute;` — `0` отключает шаблон QMD v00.06 и переиспользование compute root table в `nvk_CmdDispatchBase`.

---

## 3. Ключевые оптимизации (`Turbo v10`, 42 файла Mesa)

- **`P2_NVK_FAST_MEM_ALLOC` (v10)**: пропуск избыточного `memset(..., 0)` для обычных пользовательских Vulkan-аллокаций (`NVKMD_MEM_NO_ZERO`) с безопасным `armDCacheFlush` для CPU-кешируемой памяти и пропуском сброса кеша для write-combined `HOST_COHERENT` staging-буферов (внутренние арены NVK, shared/WSI и явные zero-буферы сохраняют зануление); кеш BO Horizon расширен с `256` до `512` записей (без увеличения лимита `128 МиБ`).
- **NAK / Rust Codegen & SM50 Compile Speed (v10)**: сборка `nak` с `-C target-cpu=cortex-a57` (в `rustc-switch-wrapper.sh`) и ранний пропуск прохода `opt_uniform_instrs` на Maxwell SM50/52/53 (где нет `UGPR`/`UPred`), ускоряющий холодную компиляцию шейдеров без изменения результата.
- **Lockless Fence Completion Cache + чистка горячих путей (v10)**: атомарный кеш завершённого syncpoint (`fast_completed_seq`) в `nvkmd_switch_pdev.c`, закрытие всех счётчиков `p2_nvk_*_stats` под `#ifdef P2_NVK_DIAG_STATS` и удаление `1 003` строк мёртвых `#ifdef`-блоков.
- **`P2_NVK_FAST_BIND_PIPELINE` (v8/v9)**: предвычисленные `p2_fast_vs`, `p2_fast_fs` и `p2_fast_is_vsfs` в `vk_graphics_pipeline`, инлайн-привязка VS/FS в `nvk_CmdBindPipeline` только при реальной смене шейдера.
- **`P2_NVK_FAST_DESC_CBUF` + `CBUF_XGROUP` (v8/v9)**: быстрый 1-сетовый путь и мульти-сетная фильтрация бездействующих вызовов `nvk_bind_descriptor_sets`, обход только активных `dirty_cbuf_groups_mask`, вынос редкой ветки `count >= 3` в `nvk_sw_emit_xgroup_cbufs_many`, прямое чтение non-bindless `dynamic_buffers`.
- **`P2_NVK_FAST_DYN_HW` + `V3` (v8/v9)**: пре-конвертационный кеш `blend_eq_vk[8]` и HW shadow cache `ms_valid_mask` с синхронной инвалидацией во всех точках сброса.
- **`P2_NVK_FAST_VA_CACHE` (v8)**: потокобезопасный LRU-кеш виртуальных адресов Horizon на 12 бакетов (`CAP=512 МиБ`, `MAX_ENTRIES=512`, `MAX_ENTRY=16 МиБ`), с best-fit до `1.25×` и точным хранением `alloc_size_B`.
- **`P2_NVK_FAST_COMPUTE` (v7)**: шаблон QMD v00.06 и переиспользование compute root table в `nvk_CmdDispatchBase`.
- **`FAST_CMD_RESET` / `FAST_SUBMIT` / `FAST_SYNC_LOCKLESS` / `FAST_FENCE_POLL` / `ZCULL` / `PIXEL_SHADER_BARRIER` / NAK `sm50.rs`**: выборочный сброс cmdbuf, стековый `QueueSubmit2`, lockless upload-flush, seqlock-опрос Horizon с ограниченным `yield`, `-O2 -fomit-frame-pointer` (без `P2_NVK_DIAG_STATS` в релизе).

---

## 4. Проверенные результаты на Nintendo Switch

### Честное сравнение Stock Mesa vs Turbo v10 на одной частоте (`nvk_bench_stock` ↔ `nvk_bench_exp`)
Замер на реальной консоли Nintendo Switch (`Tegra X1 GM20B`, title takeover, **одинаковые частоты на обоих бинарниках**: `op_mode=0`, `cpu=1020 МГц`, `gpu=307.2 МГц`, `emc=2133 МГц`):
- **`stock checksum_ok`: `25/25`**, **`exp checksum_ok`: `91/91`**, **`cross_crc_mismatches: 0`**, **`abba_crc_equal: true`**, `nvk_set4.differences: 0`, `nvk_sw_set4_fast.differences: 0` (`validated=329`).

| Тест | Stock Mesa | Turbo v10 (ON) | Ускорение vs Stock | ABBA внутри v10 (`off → on`) |
|---|---:|---:|---:|---:|
| **`fence_poll_ready_x2048`** | 21882.86 мкс | **118.70 мкс** | **184.4× (-99.5%)** | 21904.35 → 118.15 мкс (**185.4×**) |
| **`fence_poll_pending`** | 25148.93 нс | **484.21 нс** | **51.9× (-98.1%)** | 24492.19 → 461.42 нс (**53.1×**) |
| **`submit_small_32x8`** | 551.77 мкс | **45.31 мкс** | **12.18× (-91.8%)** | 590.39 → 45.34 мкс (**13.02×**) |
| **`dispatch_static_x1024`** | 997.10 мкс | **152.60 мкс** | **6.53× (-84.7%)** | 986.07 → 152.71 мкс (**6.46×**) |
| **`submit_pipelined_8x64`** | 154.95 мкс | **33.75 мкс** | **4.59× (-78.2%)** | 162.40 → 33.70 мкс (**4.82×**) |
| **`draw_vi_cb_churn`** | 963.39 мкс | **249.58 мкс** | **3.86× (-74.1%)** | 262.13 → 249.17 мкс (**1.05×**) |
| **`draw_pipe_churn`** | 1316.82 мкс | **593.80 мкс** | **2.22× (-54.9%)** | 1397.06 → 595.31 мкс (**2.35×**) |
| **`dispatch_churn_x1024`** | 1066.40 мкс | **516.40 мкс** | **2.07× (-51.6%)** | 1064.35 → 515.88 мкс (**2.06×**) |
| **`desc_update_x512`** | 191.35 мкс | **94.17 мкс** | **2.03× (-50.8%)** | 209.58 → 94.63 мкс (**2.21×**) |
| **`draw_churn_merged`** | 2132.86 мкс | **1294.27 мкс** | **1.65× (-39.3%)** | 2140.39 → 1290.49 мкс (**1.66×**) |
| **`va_image_churn_x256`** | 29821.70 мкс | **18693.50 мкс** | **1.60× (-37.3%)** | 28429.87 → 18633.99 мкс (**1.53×**) |
| **`draw_pipe256`** | 2537.50 мкс | **1592.97 мкс** | **1.59× (-37.2%)** | 2630.70 → 1599.97 мкс (**1.64×**) |
| **`draw_churn_split`** | 2006.88 мкс | **1272.08 мкс** | **1.58× (-36.6%)** | 1969.58 → 1267.11 мкс (**1.55×**) |
| **`draw_static`** | 153.18 мкс | **111.72 мкс** | **1.37× (-27.1%)** | 261.82 → 112.63 мкс (**2.32×**) |
| **`tex_upload_churn` (весь цикл)** | 4156.30 мкс | **3256.98 мкс** | **1.28× (-21.6%)** | 4237.18 → 3193.54 мкс (**1.33×**) |
| **`tex_upload_churn` (CPU+alloc часть)** | 2491.35 мкс | **1585.47 мкс** | **1.57× (-36.4%)** | 2565.93 → 1510.37 мкс (**1.70×**) |
| **`shader_compile_cold_x4`** | 28225.26 мкс | **26774.58 мкс** | **1.05× (-5.1%)** | — |
| **`gpu_shader_throughput_x256` (GPU ts)** | 8924.42 мкс | **8907.04 мкс** | **1.00× (-0.2%)** | *(без регрессии GPU)* |

*(Прочее: `draw_vb_ib_churn` `1.72×`, `draw_pushconst_churn` `1.48×`, `barrier_direct_x512` `1.18×`, `copy_resolve_x8_1mb` `1.12×`. Единственная статья `+5.5%` к стоку — `cmd_reset_x256`: `2742.8 → 2893.9 мкс` = `+0.59 мкс` на один сброс из-за теневых структур `cmd->state.gfx`, тогда как внутри `exp` `fast_cmd_reset` ускоряет его на `-3.9%`: `3003.2 → 2885.1 мкс`.)*

### Проверка на реальных играх (`1020/537/1600 МГц`)
Драйвер проверен на 3 тяжёлых портах (доля CPU-сэмплов самого NVK снижена до **`4.7%–6.9%`** при `0` ошибках драйвера):
- **Prototype 2**: без вылетов и регрессий, `23 / 334` NVK-сэмплов (`6.9%`), `18.53 FPS`.
- **Prototype 1**: без вылетов, `16 / 344` NVK-сэмплов (`4.7%`), `18.76 FPS` в тяжёлой сцене.
- **Mercenaries 2**: загрузка текстур ускорена со стороны Vulkan (`tex_upload_churn` `1.70×` по CPU), без сбоев драйвера.

---

## 5. Самостоятельная сборка из исходников и тесты

Нужны Git, Docker Desktop (Linux-контейнеры), PowerShell и около 5 ГБ свободного места.

### 1. Подготовка исходников Mesa 26.2.3

```sh
git clone https://github.com/danfromtico/mesa-switch.git mesa-src
git -C mesa-src checkout d4a00ea0ab3f59afb967cc5d779e4263d237bd77
git -C mesa-src apply ../patches/01-mesa-switch-base.patch
git -C mesa-src apply ../patches/02-mesa-26.2.3-turbo-switch-vulkan-v10.patch
```

### 2. Сборка `libvulkan.a` в Docker

```powershell
# Стандартный вариант (рекомендуется по умолчанию)
powershell -NoProfile -ExecutionPolicy Bypass -File build/build_mesa.ps1

# Вариант с перенаправлением аллокаций (memalign -> p2_nvk_memalign, free -> p2_nvk_free)
powershell -NoProfile -ExecutionPolicy Bypass -File build/build_mesa.ps1 -RedirectAlloc
```

Готовая библиотека сохраняется в `out/mesa-sdk/opt/devkitpro/portlibs/switch/lib/libvulkan.a`.

### 3. Сборка аппаратного бенчмарка (`bench/`)
Исходник [`bench/nvk_bench.cpp`](bench/nvk_bench.cpp) можно собрать внутри того же Docker-контейнера скриптом [`bench/build_bench.sh`](bench/build_bench.sh). На Switch бенчмарк сохраняет отчёты `.json` / `.csv` / `.txt` в `sdmc:/switch/nvk_bench/`.

### 4. Автотесты на хосте (Windows, MSVC O2 + ASan)

```bat
tests\run_v10_tests.bat
```

---

## Состав репозитория

| Путь | Назначение |
|---|---|
| [`patches/01-mesa-switch-base.patch`](patches/01-mesa-switch-base.patch) | Базовый патч переключения/оптимизаций поверх `mesa-switch` (`d4a00ea`) |
| [`patches/02-mesa-26.2.3-turbo-switch-vulkan-v10.patch`](patches/02-mesa-26.2.3-turbo-switch-vulkan-v10.patch) | Итоговый 42-файловый патч **Turbo Switch Vulkan (v10)** для Mesa 26.2.3 |
| [`build/`](build/) | `Dockerfile.mesa`, `build_mesa.ps1`, `build_mesa_inside.sh`, `switch_cross_exp.txt`, `mesa-native.ini` |
| [`bench/`](bench/) | Аппаратный ABBA-микробенчмарк `nvk_bench.cpp`, шейдеры, заглушки `switch_elf_stubs.c` / `nvk_bench_shims.c` и `build_bench.sh` |
| [`tests/`](tests/) | Дифференциальные и ASan host-тесты (`v1`, `v3`–`v10`) |
| [`VALIDATION.json`](VALIDATION.json) | Контрольные суммы патчей/библиотек и верифицированные замеры на консоли |
| [`CHANGELOG.md`](CHANGELOG.md) | История изменений по версиям |

*(Каталог `release-assets/` генерируется локально для загрузки в GitHub Releases и исключён из Git через `.gitignore`.)*

## Лицензия и благодарности

Скрипты, тесты и патчи данного репозитория распространяются под лицензией MIT — см. [LICENSE](LICENSE). Сведения об исходниках Mesa 26.2.3, [`danfromtico/mesa-switch`](https://github.com/danfromtico/mesa-switch), SPIRV-Tools и `devkitPro` / `libnx` приведены в [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). Проект независим и не связан с NVIDIA, Khronos Group или Nintendo.
