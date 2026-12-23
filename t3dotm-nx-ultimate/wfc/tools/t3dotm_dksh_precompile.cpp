#define XXH_FORCE_MEMORY_ACCESS 0
#define XXH_INLINE_ALL
#include <xxhash.h>

#include <rex/ui/deko3d/cache_dksh.h>
#include <rex/ui/deko3d/glsl.h>
#include "uam_api.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct ShaderRec {
  bool pixel = false;
  uint64_t hash = 0;
  uint32_t outputs = 0;
  uint32_t kills = 0;
  std::vector<uint32_t> spirv;
};

std::vector<uint8_t> ReadFile(const fs::path& p) {
  std::ifstream f(p, std::ios::binary | std::ios::ate);
  if (!f) return {};
  const auto sz = f.tellg();
  if (sz <= 0) return {};
  std::vector<uint8_t> d(static_cast<size_t>(sz));
  f.seekg(0);
  f.read(reinterpret_cast<char*>(d.data()), d.size());
  return d;
}

std::vector<ShaderRec> LoadWfcs(const fs::path& p) {
  std::vector<uint8_t> b = ReadFile(p);
  std::vector<ShaderRec> out;
  if (b.size() < 8 || std::memcmp(b.data(), "WFCS\x01\x00\x00\x00", 8) != 0) return out;
  size_t off = 8;
  while (off + 36 <= b.size()) {
    uint32_t meta[7];
    uint64_t key;
    std::memcpy(meta, b.data() + off, 28);
    std::memcpy(&key, b.data() + off + 28, 8);
    off += 36;
    const uint32_t pixel = meta[0], xdw = meta[1], sdw = meta[2], el = meta[3], sa = meta[4], outs = meta[5], kills = meta[6];
    const size_t body = size_t(el + sa + xdw + sdw) * 4;
    if (off + body > b.size()) break;
    off += size_t(el + sa + xdw) * 4;
    ShaderRec r;
    r.pixel = pixel != 0;
    r.hash = key;
    r.outputs = outs;
    r.kills = kills;
    r.spirv.resize(sdw);
    std::memcpy(r.spirv.data(), b.data() + off, size_t(sdw) * 4);
    off += size_t(sdw) * 4;
    out.push_back(std::move(r));
  }
  return out;
}

void DeclararZTemprana(std::string& glsl) {
  size_t pos = glsl.find("\nlayout(");
  if (pos == std::string::npos) pos = glsl.find("\nvoid main(");
  glsl.insert(pos == std::string::npos ? glsl.size() : pos + 1, "layout(early_fragment_tests) in;\n");
}

struct JobItem {
  size_t shader_idx;
  uint64_t spv_hash;
  uint32_t spec;
  uint32_t variante;
};

int RunWorker(const fs::path& wfcs_path, size_t worker_id, size_t num_workers, const fs::path& out_part) {
  auto shaders = LoadWfcs(wfcs_path);
  if (shaders.empty()) return 1;

  std::vector<JobItem> all_jobs;
  std::set<rex::deko3d::CacheDksh::Clave> seen_keys;
  for (size_t i = 0; i < shaders.size(); ++i) {
    const auto& s = shaders[i];
    const uint64_t h = rex::deko3d::HuellaSpirv(s.spirv);
    const uint32_t mask = rex::deko3d::MascaraEspecializacion(s.spirv);
    if (!s.pixel) {
      for (uint32_t sal : {~0u, 0u, 1u, 3u, 7u, 15u}) {
        rex::deko3d::GlslDeko g = rex::deko3d::SpirvAGlsl(s.spirv, 0, sal);
        if (g.glsl.empty()) continue;
        const uint32_t var = (sal == ~0u) ? ~0u : g.interpoladores;
        const uint32_t sp = 0 & mask;
        if (seen_keys.insert({h, sp, var}).second) {
          all_jobs.push_back({i, h, sp, var});
        }
      }
    } else {
      const uint32_t specs[] = {0x0u, 0x400u, 0x800u, 0xC00u};
      for (uint32_t raw_sp : specs) {
        const uint32_t sp = raw_sp & mask;
        if (seen_keys.insert({h, sp, 0u}).second) {
          all_jobs.push_back({i, h, sp, 0u});
        }
        if (s.kills == 0 && (sp & 0x2u) == 0) {
          if (seen_keys.insert({h, sp, 1u}).second) {
            all_jobs.push_back({i, h, sp, 1u});
          }
        }
      }
    }
  }

  uam::init(true);
  rex::deko3d::CacheDksh part_cache;
  size_t ok = 0, fail = 0;
  for (size_t j = worker_id; j < all_jobs.size(); j += num_workers) {
    const auto& jb = all_jobs[j];
    const auto& s = shaders[jb.shader_idx];
    uint32_t salidas = !s.pixel ? jb.variante : ~0u;
    rex::deko3d::GlslDeko g = rex::deko3d::SpirvAGlsl(s.spirv, jb.spec, salidas);
    if (g.glsl.empty()) {
      ++fail;
      continue;
    }
    uint32_t key_var = !s.pixel ? ((jb.variante == ~0u) ? ~0u : g.interpoladores) : jb.variante;
    if (s.pixel && jb.variante == 1u) {
      DeclararZTemprana(g.glsl);
    }
    uam::Result r = uam::compile(!s.pixel ? uam::Stage::Vertex : uam::Stage::Fragment, g.glsl.c_str());
    if (r.ok && !r.dksh.empty()) {
      part_cache.Anadir({jb.spv_hash, jb.spec, key_var}, std::move(r.dksh));
      ++ok;
    } else {
      ++fail;
    }
  }
  uam::shutdown();

  auto bytes = part_cache.Serializar();
  std::ofstream out(out_part, std::ios::binary);
  out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  std::printf("  worker %zu/%zu: ok=%zu fail=%zu bytes=%zu\n", worker_id, num_workers, ok, fail, bytes.size());
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 6 && std::string(argv[1]) == "--worker") {
    return RunWorker(argv[2], std::stoul(argv[3]), std::stoul(argv[4]), argv[5]);
  }
  if (argc < 3) {
    std::fprintf(stderr, "Usage: %s <t3dotm-shaders-full.bin> <out_shadercache_dksh.bin> [seed_nfsmw_dksh.bin] [workers]\n",
                 argv[0]);
    return 1;
  }
  const auto t0 = std::chrono::steady_clock::now();
  const fs::path wfcs = argv[1];
  const fs::path out_cache = argv[2];
  const fs::path seed_cache = argc >= 4 ? fs::path(argv[3]) : fs::path{};
  const size_t workers = argc >= 5 ? std::stoul(argv[4]) : 16;

  rex::deko3d::CacheDksh merged;
  if (!seed_cache.empty() && fs::exists(seed_cache)) {
    auto sb = ReadFile(seed_cache);
    std::string motivo;
    if (merged.Cargar(sb, motivo)) {
      std::printf("Loaded %zu seed entries from %s\n", merged.size(), seed_cache.string().c_str());
    } else {
      std::printf("Seed cache skipped: %s\n", motivo.c_str());
    }
  }

  fs::path temp_dir = out_cache.parent_path() / "dksh_parts";
  fs::create_directories(temp_dir);
  std::printf("Spawning %zu parallel uam worker processes (compiler id: %s)...\n",
              workers, rex::deko3d::IdCompilador().c_str());

  std::vector<std::thread> threads;
  for (size_t w = 0; w < workers; ++w) {
    threads.emplace_back([&, w]() {
      fs::path part = temp_dir / ("part_" + std::to_string(w) + ".dkshbin");
      std::string cmd = "\"" + fs::absolute(argv[0]).string() + "\" --worker \"" +
                        fs::absolute(wfcs).string() + "\" " + std::to_string(w) + " " +
                        std::to_string(workers) + " \"" + fs::absolute(part).string() + "\"";
      std::system(cmd.c_str());
    });
  }
  for (auto& th : threads) th.join();

  for (size_t w = 0; w < workers; ++w) {
    fs::path part = temp_dir / ("part_" + std::to_string(w) + ".dkshbin");
    auto pb = ReadFile(part);
    rex::deko3d::CacheDksh pc;
    std::string motivo;
    if (pc.Cargar(pb, motivo)) {
      for (const auto& [k, v] : pc.entradas()) {
        if (!merged.Buscar(k)) {
          merged.Anadir(k, v);
        }
      }
    }
  }

  auto final_bytes = merged.Serializar();
  std::ofstream out(out_cache, std::ios::binary);
  out.write(reinterpret_cast<const char*>(final_bytes.data()), final_bytes.size());
  const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::printf("DONE in %.1fs! Wrote %zu precompiled DKSH variants (%zu bytes) -> %s\n",
              sec, merged.size(), final_bytes.size(), out_cache.string().c_str());
  return 0;
}
