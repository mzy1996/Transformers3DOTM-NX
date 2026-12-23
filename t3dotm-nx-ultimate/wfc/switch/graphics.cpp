#include "graphics.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <span>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/graphics/command_processor.h>
#include <rex/graphics/graphics_system.h>
#include <rex/logging.h>
#include <rex/types.h>
#include <rex/ui/deko3d/presentador.h>
#include <rex/x360/decodificador.h>
#include <rex/x360/deko/destinos.h>
#include <rex/x360/peticion.h>
#include <rex/x360/shader_entry.h>
#include <xxhash.h>
#if defined(__SWITCH__)
extern "C" bool RexSwitchSetCurrentThreadMask(int preferred, unsigned long long mask);
#endif

REXCVAR_DECLARE(bool, t3dotm_debug_probes);

namespace {

namespace gpu = rex::graphics;

using ShaderKey = std::pair<bool, uint64_t>;

struct PackedShader {
  rex::x360::EntradaShader entry;
  std::vector<uint32_t> spirv;
  uint64_t spirv_offset = 0;
  uint32_t spirv_dwords = 0;
  uint32_t export_count = 0;
};

using ShaderPack = std::map<ShaderKey, PackedShader>;

struct XenosSlotInfo {
  uint32_t slot = 0;
  bool fetch = false;
  uint32_t w0 = 0, w1 = 0, w2 = 0;
};

bool IsXenosExecOp(uint32_t op) {
  return (op >= 1 && op <= 6) || op == 13 || op == 14;
}

bool IsXenosAluNop(uint32_t w0, uint32_t w1, uint32_t w2) {
  return w0 == 0xC8000000u && w1 == 0u && w2 == 0x02000000u;
}

bool ParseXenosMicrocodeSlots(std::span<const uint32_t> host_dwords, std::vector<XenosSlotInfo>& out_slots) {
  out_slots.clear();
  if (host_dwords.empty() || (host_dwords.size() % 3) != 0) {
    return false;
  }
  const uint32_t num_slots = static_cast<uint32_t>(host_dwords.size() / 3);
  uint32_t code_start = num_slots;
  struct ExecClause {
    uint32_t address;
    uint32_t count;
    uint32_t sequence;
  };
  std::vector<ExecClause> execs;
  for (uint32_t idx = 0; idx < num_slots && idx < code_start; ++idx) {
    const uint32_t lo = host_dwords[idx * 3];
    const uint32_t mid = host_dwords[idx * 3 + 1];
    const uint32_t hi = host_dwords[idx * 3 + 2];
    const std::pair<uint32_t, uint32_t> halves[2] = {
        {lo, mid & 0xFFFFu},
        {((hi & 0xFFFFu) << 16) | (mid >> 16), hi >> 16},
    };
    for (const auto& [first, second] : halves) {
      if (IsXenosExecOp(second >> 12)) {
        const uint32_t address = first & 0xFFFu;
        const uint32_t count = (first >> 12) & 0x7u;
        if (address <= idx || address + count > num_slots || count > 6) {
          return false;
        }
        code_start = std::min(code_start, address);
        execs.push_back({address, count, first >> 16});
      }
    }
  }
  if (execs.empty()) {
    return false;
  }
  std::map<uint32_t, bool> slot_types;
  for (const auto& ex : execs) {
    for (uint32_t off = 0; off < ex.count; ++off) {
      const uint32_t s = ex.address + off;
      const bool is_fetch = (ex.sequence & (1u << (off * 2))) != 0;
      auto [it, inserted] = slot_types.emplace(s, is_fetch);
      if (!inserted && it->second != is_fetch) {
        return false;
      }
    }
  }
  out_slots.reserve(slot_types.size());
  for (const auto& [s, is_fetch] : slot_types) {
    out_slots.push_back({s, is_fetch, host_dwords[s * 3], host_dwords[s * 3 + 1], host_dwords[s * 3 + 2]});
  }
  return true;
}

bool ComputeVsAluCoreSignature(std::span<const uint32_t> host_dwords, uint64_t& out_hash, uint32_t& out_exports,
                               std::vector<XenosSlotInfo>* slots_out = nullptr) {
  std::vector<XenosSlotInfo> local_slots;
  std::vector<XenosSlotInfo>& slots = slots_out ? *slots_out : local_slots;
  if (!ParseXenosMicrocodeSlots(host_dwords, slots)) {
    return false;
  }
  std::vector<uint32_t> stream;
  stream.reserve(slots.size() * 4 + 2);
  stream.push_back(static_cast<uint32_t>(host_dwords.size()));
  uint32_t exports = 0;
  for (const auto& s : slots) {
    if (s.fetch) {
      stream.push_back(0x46000000u | (s.slot << 8) | (s.w0 & 0x1Fu));
    } else if ((s.w0 & (1u << 15)) != 0 || IsXenosAluNop(s.w0, s.w1, s.w2)) {
      if ((s.w0 & (1u << 15)) != 0) {
        ++exports;
      }
      stream.push_back(0x45000000u | s.slot);
    } else {
      stream.push_back(0x41000000u | s.slot);
      stream.push_back(s.w0);
      stream.push_back(s.w1);
      stream.push_back(s.w2);
    }
  }
  out_hash = XXH3_64bits(stream.data(), stream.size() * sizeof(uint32_t));
  out_exports = exports;
  return true;
}

uint32_t RewriteSpirvOutputLocations(std::vector<uint32_t>& spv, const std::array<int32_t, 32>& loc_map) {
  if (spv.size() < 5 || spv[0] != 0x07230203u) {
    return 0;
  }
  // Build a conflict-free bijective permutation over all 22 VS output locations [0..21]:
  // every translated VS declares all 22 output varyings (oTexCoord0..15 = 0..15, oColor0..5 = 16..21).
  // Active live exports get their exact target location; all other outputs (NOPed or unused) fill the remaining free
  // slots in [0..21] so two OpVariable outputs never collide on the same Location in uam/Mesa GLSL.
  constexpr uint32_t kNumVaryings = 22;
  std::array<int32_t, kNumVaryings> perm;
  std::array<bool, kNumVaryings> used{};
  perm.fill(-1);
  for (uint32_t old_l = 0; old_l < kNumVaryings; ++old_l) {
    const int32_t mapped = loc_map[old_l];
    if (mapped >= 0 && uint32_t(mapped) < kNumVaryings && !used[uint32_t(mapped)]) {
      perm[old_l] = mapped;
      used[uint32_t(mapped)] = true;
    }
  }
  uint32_t next_free = 0;
  for (uint32_t old_l = 0; old_l < kNumVaryings; ++old_l) {
    if (perm[old_l] < 0) {
      while (next_free < kNumVaryings && used[next_free]) {
        ++next_free;
      }
      perm[old_l] = int32_t(next_free < kNumVaryings ? next_free++ : old_l);
    }
  }

  std::unordered_set<uint32_t> output_vars;
  for (size_t i = 5; i < spv.size();) {
    const uint32_t words = spv[i] >> 16;
    const uint32_t op = spv[i] & 0xFFFFu;
    if (!words || i + words > spv.size()) {
      break;
    }
    // OpVariable: [len|59, result_type, result_id, storage_class, ...]
    if (op == 59 && words >= 4 && spv[i + 3] == 3u) {
      output_vars.insert(spv[i + 2]);
    } else if (op == 54) {  // OpFunction: globals ended
      break;
    }
    i += words;
  }
  uint32_t rewritten = 0;
  for (size_t i = 5; i < spv.size();) {
    const uint32_t words = spv[i] >> 16;
    const uint32_t op = spv[i] & 0xFFFFu;
    if (!words || i + words > spv.size()) {
      break;
    }
    // OpDecorate %target Location <loc>
    if (op == 71 && words >= 4 && spv[i + 2] == 30u && output_vars.count(spv[i + 1]) != 0) {
      const uint32_t old_loc = spv[i + 3];
      if (old_loc < kNumVaryings && uint32_t(perm[old_loc]) != old_loc) {
        spv[i + 3] = uint32_t(perm[old_loc]);
        ++rewritten;
      }
    } else if (op == 54) {
      break;
    }
    i += words;
  }
  return rewritten;
}

class SwitchCommandProcessor final : public gpu::CommandProcessor {
 public:
  explicit SwitchCommandProcessor(gpu::GraphicsSystem* system)
      : CommandProcessor(system, system->kernel_state()) {}

  ~SwitchCommandProcessor() override {
    ClosePackFile();
  }

 private:
  void ClosePackFile() {
    if (pack_file_) {
      std::fclose(pack_file_);
      pack_file_ = nullptr;
    }
  }

  // Index the shader pack without loading 165+ MB of SPIR-V and PS microcode into Switch RAM upfront.
  // SPIR-V is read on demand the first time each shader is actually bound (~1.5 MB resident directory for 6,513 shaders).
  bool IndexShaderPack(const std::filesystem::path& path) {
    static_assert(std::endian::native == std::endian::little);
    ClosePackFile();
    shaders_.clear();
    vs_templates_.clear();
    next_shader_number_ = 0;

    constexpr std::array<char, 8> signature{'W', 'F', 'C', 'S', 1, 0, 0, 0};
    constexpr uint64_t pack_limit = 256ull * 1024 * 1024;
    std::FILE* f = std::fopen(path.string().c_str(), "rb");
    if (!f) {
      return false;
    }
    if (std::fseek(f, 0, SEEK_END) != 0) {
      std::fclose(f);
      return false;
    }
    const long long file_len = std::ftell(f);
    if (file_len < static_cast<long long>(signature.size()) || uint64_t(file_len) > pack_limit ||
        std::fseek(f, 0, SEEK_SET) != 0) {
      std::fclose(f);
      return false;
    }
    uint64_t remaining = static_cast<uint64_t>(file_len);
    uint64_t cursor = 0;
    const auto read_bytes = [&](void* dst, size_t n) {
      if (n > remaining || std::fread(dst, 1, n, f) != n) {
        return false;
      }
      remaining -= n;
      cursor += n;
      return true;
    };
    const auto skip_bytes = [&](size_t n) {
      if (n > remaining || std::fseek(f, static_cast<long>(n), SEEK_CUR) != 0) {
        return false;
      }
      remaining -= n;
      cursor += n;
      return true;
    };

    std::array<char, signature.size()> header{};
    if (!read_bytes(header.data(), header.size()) || header != signature) {
      std::fclose(f);
      return false;
    }

    while (remaining) {
      std::array<uint32_t, 7> metadata{};
      uint64_t hash = 0;
      if (!read_bytes(metadata.data(), sizeof(metadata)) || !read_bytes(&hash, sizeof(hash))) {
        shaders_.clear();
        std::fclose(f);
        return false;
      }
      const auto [pixel, xenos_dwords, spirv_dwords, elements, samplers, outputs, kills] = metadata;
      if (pixel > 1 || !xenos_dwords || xenos_dwords > 0xFFFF || xenos_dwords % 3 ||
          spirv_dwords < 5 || (uint64_t(xenos_dwords) + spirv_dwords + elements + samplers) * 4 > remaining ||
          elements > 16 || samplers > 16 || outputs > 31 || (pixel && elements)) {
        shaders_.clear();
        std::fclose(f);
        return false;
      }
      const auto [iterator, added] = shaders_.try_emplace({pixel != 0, hash});
      if (!added) {
        shaders_.clear();
        std::fclose(f);
        return false;
      }
      auto& shader = iterator->second;
      auto& entry = shader.entry;
      entry.vertices = !pixel;
      entry.numero = ++next_shader_number_;
      entry.huella = hash;
      entry.salidas = outputs;
      entry.kills = kills;
      entry.descarta = kills > 1;
      for (uint32_t i = 0; i < elements; ++i) {
        uint32_t element = 0;
        if (!read_bytes(&element, sizeof(element)) || (element & 0xFFFF) >= xenos_dwords / 3) {
          shaders_.clear();
          std::fclose(f);
          return false;
        }
        entry.elementos.push_back({uint16_t(element), uint8_t(element >> 16), uint8_t(element >> 24)});
      }
      for (uint32_t i = 0; i < samplers; ++i) {
        uint16_t sampler[2]{};
        if (!read_bytes(sampler, sizeof(sampler)) || sampler[0] >= 16 || sampler[1] < 12 || sampler[1] > 14) {
          shaders_.clear();
          std::fclose(f);
          return false;
        }
        entry.samplers.push_back({sampler[0], sampler[1], false});
      }
      if (!pixel) {
        entry.microcodigo.resize(xenos_dwords);
        if (!read_bytes(entry.microcodigo.data(), size_t(xenos_dwords) * 4)) {
          shaders_.clear();
          std::fclose(f);
          return false;
        }
        for (auto& word : entry.microcodigo) {
          word = rex::byte_swap(word);
        }
        uint64_t alu_hash = 0;
        uint32_t exp_cnt = 0;
        if (ComputeVsAluCoreSignature(entry.microcodigo, alu_hash, exp_cnt)) {
          shader.export_count = exp_cnt;
          vs_templates_[alu_hash].push_back(&shader);
        }
      } else {
        // Pixel shaders never need Xenos microcode at runtime: skip straight to SPIR-V offset.
        if (!skip_bytes(size_t(xenos_dwords) * 4)) {
          shaders_.clear();
          std::fclose(f);
          return false;
        }
      }
      shader.spirv_offset = cursor;
      shader.spirv_dwords = spirv_dwords;
      if (!skip_bytes(size_t(spirv_dwords) * 4)) {
        shaders_.clear();
        std::fclose(f);
        return false;
      }
    }

    // Sort VS template buckets so the most complete unstripped disk template (most exports) is tried first.
    for (auto& [_, list] : vs_templates_) {
      std::sort(list.begin(), list.end(), [](const PackedShader* a, const PackedShader* b) {
        return a->export_count > b->export_count;
      });
    }
    pack_file_ = f;
    return !shaders_.empty();
  }

  bool MaterializeSpirv(PackedShader& shader) {
    if (!shader.spirv.empty()) {
      return true;
    }
    if (!pack_file_ || !shader.spirv_dwords) {
      return false;
    }
    shader.spirv.resize(shader.spirv_dwords);
    const size_t bytes = size_t(shader.spirv_dwords) * sizeof(uint32_t);
    if (std::fseek(pack_file_, static_cast<long>(shader.spirv_offset), SEEK_SET) != 0 ||
        std::fread(shader.spirv.data(), 1, bytes, pack_file_) != bytes ||
        shader.spirv[0] != 0x07230203u) {
      shader.spirv.clear();
      return false;
    }
    shader.entry.spirv = shader.spirv;
    return true;
  }

  PackedShader* LinkTemplateVertexShader(uint64_t live_hash, const uint32_t* be_code, uint32_t dwords) {
    std::vector<uint32_t> live_host(dwords);
    for (uint32_t i = 0; i < dwords; ++i) {
      live_host[i] = rex::byte_swap(be_code[i]);
    }
    uint64_t alu_hash = 0;
    uint32_t live_exports = 0;
    std::vector<XenosSlotInfo> live_slots;
    if (!ComputeVsAluCoreSignature(live_host, alu_hash, live_exports, &live_slots)) {
      return nullptr;
    }
    const auto bucket_it = vs_templates_.find(alu_hash);
    if (bucket_it == vs_templates_.end()) {
      return nullptr;
    }

    for (PackedShader* tmpl : bucket_it->second) {
      if (tmpl->entry.microcodigo.size() != live_host.size()) {
        continue;
      }
      std::vector<XenosSlotInfo> tmpl_slots;
      if (!ParseXenosMicrocodeSlots(tmpl->entry.microcodigo, tmpl_slots) ||
          tmpl_slots.size() != live_slots.size()) {
        continue;
      }
      // Verify exact ALU match and build export location remap (old_export_dst -> new_export_dst).
      std::array<int32_t, 32> loc_map;
      loc_map.fill(-1);
      bool compatible = true;
      bool needs_loc_rewrite = false;
      for (size_t k = 0; k < live_slots.size(); ++k) {
        const auto& ls = live_slots[k];
        const auto& ts = tmpl_slots[k];
        if (ls.slot != ts.slot || ls.fetch != ts.fetch) {
          compatible = false;
          break;
        }
        if (ls.fetch) {
          continue;
        }
        const bool l_exp = (ls.w0 & (1u << 15)) != 0;
        const bool t_exp = (ts.w0 & (1u << 15)) != 0;
        const bool l_nop = IsXenosAluNop(ls.w0, ls.w1, ls.w2);
        if (l_exp) {
          if (!t_exp || ls.w1 != ts.w1 || ls.w2 != ts.w2) {
            compatible = false;
            break;
          }
          const uint32_t old_dst = ts.w0 & 0x3Fu;
          const uint32_t new_dst = ls.w0 & 0x3Fu;
          if (old_dst < 32 && new_dst < 32) {
            loc_map[old_dst] = int32_t(new_dst);
            if (old_dst != new_dst) {
              needs_loc_rewrite = true;
            }
          }
        } else if (l_nop && t_exp) {
          const uint32_t old_dst = ts.w0 & 0x3Fu;
          if (old_dst < 32 && loc_map[old_dst] == -1) {
            loc_map[old_dst] = -2;  // pruned export
            needs_loc_rewrite = true;
          }
        } else if (ls.w0 != ts.w0 || ls.w1 != ts.w1 || ls.w2 != ts.w2) {
          compatible = false;
          break;
        }
      }
      if (!compatible || !MaterializeSpirv(*tmpl)) {
        continue;
      }

      auto write_mask = [](uint32_t swiz12) {
        uint32_t m = 0;
        for (uint32_t c = 0; c < 4; ++c) {
          if (((swiz12 >> (c * 3)) & 0x7u) < 4u) {
            m |= (1u << c);
          }
        }
        return m;
      };
      // Match live vfetch slots against template element GPRs (and component write masks when two fetches share a GPR).
      std::vector<rex::x360::ElementoVertice> live_elements;
      live_elements.reserve(tmpl->entry.elementos.size());
      for (const auto& el : tmpl->entry.elementos) {
        const uint32_t tmpl_reg = (tmpl->entry.microcodigo[size_t(el.instruccion) * 3] >> 12) & 0x3Fu;
        const uint32_t tmpl_mask = write_mask(tmpl->entry.microcodigo[size_t(el.instruccion) * 3 + 1] & 0xFFFu);
        uint16_t matched_slot = el.instruccion;
        bool found_slot = false;
        for (const auto& ls : live_slots) {
          if (ls.fetch && (ls.w0 & 0x1Fu) == 0 && ((ls.w0 >> 12) & 0x3Fu) == tmpl_reg) {
            if (!found_slot) {
              matched_slot = uint16_t(ls.slot);
              found_slot = true;
            }
            if (write_mask(ls.w1 & 0xFFFu) == tmpl_mask) {
              matched_slot = uint16_t(ls.slot);
              found_slot = true;
              break;
            }
          }
        }
        if (found_slot) {
          live_elements.push_back({matched_slot, el.uso, el.indice_uso});
        }
      }
      if (live_elements.empty() && !tmpl->entry.elementos.empty()) {
        continue;
      }

      auto [it, inserted] = shaders_.try_emplace({false, live_hash});
      PackedShader& linked = it->second;
      linked.spirv = tmpl->spirv;
      uint32_t rewritten_locs = 0;
      if (needs_loc_rewrite) {
        rewritten_locs = RewriteSpirvOutputLocations(linked.spirv, loc_map);
      }
      linked.entry.vertices = true;
      linked.entry.numero = ++next_shader_number_;
      linked.entry.huella = live_hash;
      linked.entry.salidas = tmpl->entry.salidas;
      linked.entry.kills = 0;
      linked.entry.descarta = false;
      linked.entry.elementos = std::move(live_elements);
      linked.entry.samplers = tmpl->entry.samplers;
      linked.entry.microcodigo = std::move(live_host);
      linked.entry.spirv = linked.spirv;
      if (++linked_vs_logged_ <= 24) {
        REXLOG_INFO("[v262] dynamically linked runtime VS {:016X} from disk template {:016X} (elements {}, rewritten_locs {})",
                    live_hash, tmpl->entry.huella, linked.entry.elementos.size(), rewritten_locs);
      }
      return &linked;
    }
    return nullptr;
  }

  bool SetupContext() override {
#if defined(__SWITCH__)
    // Place the Deko3D PM4 command-recording & upload thread on Core 1 (allowed on 1/2, off Core 0 where Main XThread lives).
    if (RexSwitchSetCurrentThreadMask(1, 0x6u)) {
      REXLOG_INFO("T3DOTM: placed GPU Commands thread on Core 1 (mask 0x6@1)");
    }
#endif
    auto* provider = static_cast<rex::deko3d::ProveedorDeko3d*>(graphics_system_->provider());
    renderer_ = rex::x360::CrearDestinosDeko3d(provider, memory_);
    if (!renderer_) {
      REXLOG_ERROR("T3DOTM: deko3d command processor initialization failed");
      return false;
    }

    const auto folder = rex::filesystem::GetExecutableFolder();
    if (!IndexShaderPack(folder / "t3dotm-shaders.bin")) {
      REXLOG_WARN("T3DOTM: shader pack is missing or invalid");
    } else {
      REXLOG_INFO("T3DOTM: indexed {} translated shaders ({} VS template ALU buckets, lazy on-demand SPIR-V)",
                  shaders_.size(), vs_templates_.size());
    }
    REXLOG_INFO("T3DOTM: deko3d command processor ready");
    return true;
  }

  void ShutdownContext() override {
    shader_capture_.close();
    ClosePackFile();
    renderer_.reset();
  }

  void OnGammaRamp256EntryTableValueWritten() override { display_gamma_dirty_ = true; }

  bool ExecutePacketType3_EVENT_WRITE_ZPD(rex::memory::RingBuffer* reader, uint32_t packet,
                                          uint32_t count) override {
    if (!renderer_) {
      return CommandProcessor::ExecutePacketType3_EVENT_WRITE_ZPD(reader, packet, count);
    }
    const uint32_t kQueryFinished = rex::byte_swap(0xFFFFFEEDu);
    const uint32_t initiator = reader->ReadAndSwap<uint32_t>();
    WriteRegister(gpu::XE_GPU_REG_VGT_EVENT_INITIATOR, initiator & 0x3Fu);

    const uint32_t sample_count_addr = register_file_->values[gpu::XE_GPU_REG_RB_SAMPLE_COUNT_ADDR] & 0x1FFFFFFFu;
    auto* sample_counts =
        memory_->TranslatePhysical<gpu::xenos::xe_gpu_depth_sample_counts*>(sample_count_addr);
    if (!sample_counts) {
      return true;
    }
    const bool is_end = uint32_t(sample_counts->ZPass_A) == kQueryFinished ||
                        uint32_t(sample_counts->ZPass_B) == kQueryFinished ||
                        uint32_t(sample_counts->ZFail_A) == kQueryFinished ||
                        uint32_t(sample_counts->ZFail_B) == kQueryFinished;
    if (!is_end) {
      // XDK D3DQuery_Issue(BEGIN) writes begin counts to base + 32, and D3DQuery_Issue(END) writes end counts (marked
      // with 0xFFFFFEED) to base + 0, then subtracts (end - begin). Zero the begin block and start counting for base.
      std::memset(sample_counts, 0, sizeof(*sample_counts));
      const uint32_t base_addr = sample_count_addr >= 32u ? (sample_count_addr - 32u) : sample_count_addr;
      last_occlusion_begin_addr_ = sample_count_addr;
      renderer_->EmpezarOclusion(base_addr);
      return true;
    }

    uint32_t base_addr = sample_count_addr;
    if (last_occlusion_begin_addr_ + 32u == sample_count_addr) {
      base_addr = last_occlusion_begin_addr_;
    }
    uint64_t samples = 0;
    const bool measured = renderer_->TerminarOclusion(base_addr, samples);
    const uint32_t value = measured ? (samples > uint64_t(UINT32_MAX) ? UINT32_MAX : uint32_t(samples)) : 1000u;
    std::memset(sample_counts, 0, sizeof(*sample_counts));
    sample_counts->ZPass_A = value;
    sample_counts->Total_A = value;
    return true;
  }

  void UpdateDisplayGamma(gpu::xenos::TextureFormat format) {
    const bool uses_pwl = format == gpu::xenos::TextureFormat::k_2_10_10_10 ||
                          format == gpu::xenos::TextureFormat::k_2_10_10_10_AS_16_16_16_16;
    if (uses_pwl ? !display_gamma_active_ : !display_gamma_dirty_) {
      return;
    }
    std::array<std::array<uint16_t, 3>, 256> ramp;
    const auto* table = gamma_ramp_256_entry_table();
    int max_delta = 0;
    for (uint32_t i = 0; i < ramp.size(); ++i) {
      const uint16_t linear = uint16_t((i * 1023 + 127) / 255);
      const auto& entry = table[i];
      if (uses_pwl) {
        ramp[i] = {linear, linear, linear};
      } else {
        ramp[i] = {entry.color_10_red, entry.color_10_green, entry.color_10_blue};
        for (const uint16_t channel : ramp[i]) {
          max_delta = std::max(max_delta, std::abs(int(channel) - linear));
        }
      }
    }
    renderer_->RampaGamma(ramp);
    display_gamma_active_ = !uses_pwl;
    display_gamma_dirty_ = uses_pwl;
    if (!uses_pwl) {
      const auto& mid = ramp[128];
      REXLOG_INFO("T3DOTM: applied 256-entry display gamma at swap {}, format {}, "
                  "midpoint RGB {}/{}/{}, max delta from linear {} (10-bit)",
                  frames_, uint32_t(format), mid[0], mid[1], mid[2], max_delta);
    }
  }

  void IssueSwap(uint32_t frontbuffer_ptr, uint32_t width, uint32_t height) override {
    if (!renderer_ || !width || !height) {
      return;
    }
    const auto texture = rex::x360::LeerTexturaSwap(register_file_->values);
    const auto format = gpu::xenos::TextureFormat(texture.dword[1] & 0x3F);
    UpdateDisplayGamma(format);
    const auto presented = renderer_->Presentar(graphics_system_->presenter(), texture, width, height);
    if (!first_swap_) {
      first_swap_ = true;
      REXLOG_INFO("T3DOTM: first GPU swap, front buffer 0x{:08X}, {}x{}, presented={}",
                  frontbuffer_ptr, width, height, presented);
    }
    if (presented && !first_present_) {
      first_present_ = true;
      REXLOG_INFO("T3DOTM: deko3d presented a guest front buffer");
    }
    if (++frames_ % 120 == 0 && missing_shader_draws_) {
      REXLOG_INFO("T3DOTM: {} draws skipped for untranslated shaders in the last 120 frames", missing_shader_draws_);
      missing_shader_draws_ = 0;
    }
  }

  bool IssueCopy() override {
    if (!renderer_) {
      return false;
    }
    const auto registers = rex::x360::LeerRegistrosCopia(register_file_->values);
    const auto did_copy = renderer_->Copiar(registers);
    const gpu::reg::RB_COPY_CONTROL control{registers.rb_copy_control};
    if (control.copy_src_select < gpu::xenos::kMaxColorRenderTargets &&
        (control.copy_command == gpu::xenos::CopyCommand::kRaw ||
         control.copy_command == gpu::xenos::CopyCommand::kConvert)) {
      const auto source = (registers.rb_color_info[control.copy_src_select] >> 16) & 0xF;
      const gpu::reg::RB_COPY_DEST_INFO destination{registers.rb_copy_dest_info};
      const auto format = uint32_t(destination.copy_dest_format);
      if (resolve_formats_.size() < 64 && resolve_formats_.emplace(source, format).second) {
        REXLOG_INFO("T3DOTM: color resolve {} to {}, exponent {}, processed={}", source, format,
                    int32_t(destination.copy_dest_exp_bias), did_copy);
      }
    }
    if (!first_copy_) {
      first_copy_ = true;
      REXLOG_INFO("T3DOTM: first GPU clear or resolve, processed={}", did_copy);
    }
    return did_copy;
  }

  bool IssueDraw(gpu::xenos::PrimitiveType primitive, uint32_t index_count, IndexBufferInfo*, bool) override {
    if (rex::x360::EsCopia(register_file_->values)) {
      return IssueCopy();
    }
    const auto mode = register_file_->Get<gpu::reg::RB_MODECONTROL>().edram_mode;
    const bool color_draw = mode == gpu::xenos::EdramMode::kColorDepth;
    if (!renderer_ || (!color_draw && mode != gpu::xenos::EdramMode::kDepthOnly)) {
      return true;
    }
    if (!vertex_ || (color_draw && !pixel_)) {
      if ((!vertex_ && vertex_key_) || (color_draw && !pixel_ && pixel_key_)) {
        ++missing_shader_draws_;
        if (reported_missing_draws_.size() < 64 && reported_missing_draws_.emplace(vertex_key_, pixel_key_).second) {
          REXLOG_INFO("T3DOTM: untranslated draw VS {:016x}, PS {:016x}, primitive {}, color mask {:04x}, depth {:08x}",
                      vertex_key_, pixel_key_, uint32_t(primitive), register_file_->Get<gpu::reg::RB_COLOR_MASK>().value,
                      register_file_->Get<gpu::reg::RB_DEPTHCONTROL>().value);
        }
      }
      return true;
    }
    const uint64_t generation = ++draw_generation_;
    const rex::x360::PeticionDibujo draw{
        .registros = register_file_->values,
        .vs = vertex_,
        .ps = pixel_,
        .vs_microcodigo = vertex_->microcodigo,
        .generacion_vs = vertex_->numero,
        .generacion_constantes_vs = generation,
        .generacion_constantes_ps = generation,
        .generacion_fetch = generation,
        .generacion_encuadre = generation,
    };
    const bool drawn = renderer_->Dibujar(draw);
    if (drawn) {
      if (REXCVAR_GET(t3dotm_debug_probes) && frames_ >= 440 && accepted_draws_logged_ < 600) {
        ++accepted_draws_logged_;
        const auto& surface = register_file_->Get<gpu::reg::RB_SURFACE_INFO>();
        const auto& color_mask = register_file_->Get<gpu::reg::RB_COLOR_MASK>();
        const auto& depth_control = register_file_->Get<gpu::reg::RB_DEPTHCONTROL>();
        REXLOG_INFO("T3DOTM draw swap {} VS n{} {:016X}, PS n{} {:016X}, primitive {}, count {}, mask {:04X}, "
                    "depth {:08X}, pitch {}, msaa {}, color info {:08X}/{:08X}/{:08X}/{:08X}",
                    frames_, vertex_->numero, vertex_key_, pixel_ ? pixel_->numero : 0, pixel_key_,
                    uint32_t(primitive), index_count, color_mask.value, depth_control.value,
                    uint32_t(surface.surface_pitch), uint32_t(surface.msaa_samples),
                    register_file_->values[gpu::XE_GPU_REG_RB_COLOR_INFO],
                    register_file_->values[gpu::XE_GPU_REG_RB_COLOR1_INFO],
                    register_file_->values[gpu::XE_GPU_REG_RB_COLOR2_INFO],
                    register_file_->values[gpu::XE_GPU_REG_RB_COLOR3_INFO]);
      }
      if (!first_draw_) {
        first_draw_ = true;
        REXLOG_INFO("T3DOTM: deko3d accepted a shader draw (VS {:016x}, PS {:016x})",
                    vertex_->huella, pixel_ ? pixel_->huella : 0);
      }
    } else if (!first_rejected_draw_) {
      first_rejected_draw_ = true;
      REXLOG_WARN("T3DOTM: deko3d rejected a shader draw (VS {:016x}, PS {:016x})",
                  vertex_->huella, pixel_ ? pixel_->huella : 0);
    }
    return true;
  }

  gpu::Shader* LoadShader(gpu::xenos::ShaderType type, uint32_t, const uint32_t* code,
                          uint32_t dwords) override {
    const bool pixel = type == gpu::xenos::ShaderType::kPixel;
    auto*& active = pixel ? pixel_ : vertex_;
    auto& active_key = pixel ? pixel_key_ : vertex_key_;
    active = nullptr;
    active_key = 0;
    if (!dwords || dwords > 0xFFFF) {
      return nullptr;
    }
    const size_t byte_size = size_t(dwords) * sizeof(*code);
    const ShaderKey key{pixel, XXH3_64bits(code, byte_size)};
    active_key = key.second;
    if (const auto it = shaders_.find(key); it != shaders_.end()) {
      if (MaterializeSpirv(it->second)) {
        active = &it->second.entry;
        return nullptr;
      }
    }
    if (!pixel) {
      if (PackedShader* linked = LinkTemplateVertexShader(key.second, code, dwords)) {
        active = &linked->entry;
        return nullptr;
      }
    }

    // Only open and write the SD capture file if an unknown untranslated shader is actually encountered.
    constexpr size_t capture_limit = 8 * 1024 * 1024;
    constexpr size_t record_header_size = sizeof(uint64_t) + sizeof(uint32_t);
    if (capture_bytes_ + record_header_size + byte_size > capture_limit) {
      return nullptr;
    }
    if (captured_.insert(key).second) {
      if (!shader_capture_.is_open()) {
        const auto folder = rex::filesystem::GetExecutableFolder();
        const auto path = folder / "logs" /
                          ("t3dotm-shaders-" + std::to_string(T3DOTM_BUILD_ATTEMPT) + ".xsh");
        shader_capture_.open(path, std::ios::binary | std::ios::trunc);
        if (shader_capture_) {
          constexpr std::array<unsigned char, 8> header{'X', 'E', 'S', 'H', 0x20, 0x20, 0x12, 0x19};
          shader_capture_.write(reinterpret_cast<const char*>(header.data()), header.size());
        }
      }
      if (shader_capture_) {
        REXLOG_WARN("T3DOTM: captured untranslated {} {:016x}", pixel ? "PS" : "VS", key.second);
        const uint32_t type_and_size = (uint32_t(pixel) << 31) | dwords;
        shader_capture_.write(reinterpret_cast<const char*>(&key.second), sizeof(key.second));
        shader_capture_.write(reinterpret_cast<const char*>(&type_and_size), sizeof(type_and_size));
        shader_capture_.write(reinterpret_cast<const char*>(code), byte_size);
        shader_capture_.flush();
        capture_bytes_ += record_header_size + byte_size;
      }
    }
    return nullptr;
  }

  std::unique_ptr<rex::x360::DestinosNativos> renderer_;
  std::FILE* pack_file_ = nullptr;
  ShaderPack shaders_;
  std::unordered_map<uint64_t, std::vector<PackedShader*>> vs_templates_;
  uint32_t next_shader_number_ = 0;
  uint32_t linked_vs_logged_ = 0;
  const rex::x360::EntradaShader* vertex_ = nullptr;
  const rex::x360::EntradaShader* pixel_ = nullptr;
  std::ofstream shader_capture_;
  std::set<ShaderKey> captured_;
  std::set<std::pair<uint32_t, uint32_t>> resolve_formats_;
  std::set<std::pair<uint64_t, uint64_t>> reported_missing_draws_;
  size_t capture_bytes_ = 0;
  uint64_t draw_generation_ = 0;
  uint64_t vertex_key_ = 0;
  uint64_t pixel_key_ = 0;
  uint64_t frames_ = 0;
  uint64_t missing_shader_draws_ = 0;
  uint32_t last_occlusion_begin_addr_ = 0;
  bool display_gamma_dirty_ = false;
  bool display_gamma_active_ = false;
  bool first_swap_ = false;
  bool first_present_ = false;
  bool first_copy_ = false;
  bool first_draw_ = false;
  bool first_rejected_draw_ = false;
  uint32_t accepted_draws_logged_ = 0;
};

class SwitchGraphicsSystem final : public gpu::GraphicsSystem {
 public:
  std::string name() const override { return "T3DOTM deko3d"; }

 private:
  void CreateProvider(bool) override {
    provider_ = rex::deko3d::ProveedorDeko3d::Crear();
  }

  std::unique_ptr<gpu::CommandProcessor> CreateCommandProcessor() override {
    return std::make_unique<SwitchCommandProcessor>(this);
  }
};

}  // namespace

std::unique_ptr<rex::system::IGraphicsSystem> CreateSwitchGraphicsSystem() {
  return std::make_unique<SwitchGraphicsSystem>();
}
