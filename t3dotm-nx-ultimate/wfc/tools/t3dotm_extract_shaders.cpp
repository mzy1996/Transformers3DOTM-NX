#define XXH_FORCE_MEMORY_ACCESS 0
#define XXH_INLINE_ALL
#include <xxhash.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

namespace {

uint32_t be32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

bool Lzo1xDecompressSafe(const uint8_t* in, size_t in_len, uint8_t* out, size_t& out_len) {
  const uint8_t* ip = in;
  const uint8_t* const ip_end = in + in_len;
  uint8_t* op = out;
  uint8_t* const op_end = out + out_len;
  size_t t = 0;
  const uint8_t* m_pos = nullptr;

  if (in_len < 3) return false;
  if (*ip > 17) {
    t = *ip++ - 17;
    if (t < 4) goto match_next;
    if (size_t(op_end - op) < t || size_t(ip_end - ip) < t + 1) return false;
    do { *op++ = *ip++; } while (--t > 0);
    goto first_literal_run;
  }

  while (ip < ip_end) {
    t = *ip++;
    if (t >= 16) goto match;
    if (t == 0) {
      while (ip < ip_end && *ip == 0) {
        t += 255;
        ++ip;
      }
      if (ip >= ip_end) return false;
      t += 15 + *ip++;
    }
    if (size_t(op_end - op) < t + 3 || size_t(ip_end - ip) < t + 4) return false;
    std::memcpy(op, ip, t + 3);
    op += t + 3;
    ip += t + 3;

first_literal_run:
    t = *ip++;
    if (t >= 16) goto match;
    m_pos = op - (1 + 0x0800);
    m_pos -= t >> 2;
    m_pos -= size_t(*ip++) << 2;
    if (m_pos < out || size_t(op_end - op) < 3) return false;
    *op++ = *m_pos++;
    *op++ = *m_pos++;
    *op++ = *m_pos;
    goto match_done;

    do {
match:
      if (t >= 64) {
        m_pos = op - 1;
        m_pos -= (t >> 2) & 7;
        if (ip >= ip_end) return false;
        m_pos -= size_t(*ip++) << 3;
        t = (t >> 5) - 1;
      } else if (t >= 32) {
        t &= 31;
        if (t == 0) {
          while (ip < ip_end && *ip == 0) {
            t += 255;
            ++ip;
          }
          if (ip >= ip_end) return false;
          t += 31 + *ip++;
        }
        if (size_t(ip_end - ip) < 2) return false;
        m_pos = op - 1;
        m_pos -= (size_t(ip[0]) >> 2) + (size_t(ip[1]) << 6);
        ip += 2;
      } else if (t >= 16) {
        m_pos = op;
        m_pos -= (t & 8) << 11;
        t &= 7;
        if (t == 0) {
          while (ip < ip_end && *ip == 0) {
            t += 255;
            ++ip;
          }
          if (ip >= ip_end) return false;
          t += 7 + *ip++;
        }
        if (size_t(ip_end - ip) < 2) return false;
        m_pos -= (size_t(ip[0]) >> 2) + (size_t(ip[1]) << 6);
        ip += 2;
        if (m_pos == op) {
          out_len = size_t(op - out);
          return ip == ip_end;
        }
        m_pos -= 0x4000;
      } else {
        m_pos = op - 1;
        m_pos -= t >> 2;
        if (ip >= ip_end) return false;
        m_pos -= size_t(*ip++) << 2;
        if (m_pos < out || size_t(op_end - op) < 2) return false;
        *op++ = *m_pos++;
        *op++ = *m_pos;
        goto match_done;
      }
      if (m_pos < out || size_t(op_end - op) < t + 2) return false;
      t += 2;
      do { *op++ = *m_pos++; } while (--t > 0);

match_done:
      t = ip[-2] & 3;
      if (t == 0) break;
match_next:
      if (size_t(op_end - op) < t || size_t(ip_end - ip) < t + 1) return false;
      do { *op++ = *ip++; } while (--t > 0);
      if (ip >= ip_end) return false;
      t = *ip++;
    } while (ip < ip_end);
  }
  return false;
}

bool ExpandStreamAt(const uint8_t* d, size_t n, std::vector<uint8_t>& out, size_t& consumed) {
  if (n < 24 || be32(d) != 0x9E2A83C1u) return false;
  const uint32_t block = be32(d + 4);
  const uint32_t total_c = be32(d + 8);
  const uint32_t total_u = be32(d + 12);
  if (block < 0x4000 || block > 0x100000 || (block & (block - 1)) != 0) return false;
  if (total_u == 0 || total_u > (512u << 20) || total_c == 0) return false;
  const uint32_t blocks = (total_u + block - 1) / block;
  const size_t table = 16;
  size_t data = table + size_t(blocks) * 8;
  if (data + total_c > n) return false;

  uint64_t sum_c = 0, sum_u = 0;
  for (uint32_t b = 0; b < blocks; ++b) {
    sum_c += be32(d + table + b * 8);
    sum_u += be32(d + table + b * 8 + 4);
  }
  if (sum_c != total_c || sum_u != total_u) return false;

  const size_t base = out.size();
  out.resize(base + total_u);
  size_t at = base;
  for (uint32_t b = 0; b < blocks; ++b) {
    const uint32_t csize = be32(d + table + b * 8);
    const uint32_t usize = be32(d + table + b * 8 + 4);
    if (data + csize > n || at + usize > out.size()) {
      out.resize(base);
      return false;
    }
    if (csize == usize) {
      std::memcpy(out.data() + at, d + data, usize);
    } else {
      size_t got = usize;
      if (!Lzo1xDecompressSafe(d + data, csize, out.data() + at, got) || got != usize) {
        out.resize(base);
        return false;
      }
    }
    data += csize;
    at += usize;
  }
  consumed = data;
  return true;
}

struct Record {
  bool pixel;
  uint64_t hash;
  std::vector<uint8_t> code;
};

std::mutex g_mu;
std::unordered_set<uint64_t> g_seen_ps, g_seen_vs;
std::vector<Record> g_records;
std::atomic<size_t> g_files{0}, g_chunks_ok{0}, g_containers{0};

void ScanBuffer(const uint8_t* d, size_t n, int depth = 0) {
  std::vector<Record> local;
  for (size_t i = 0; i + 36 <= n; ++i) {
    if (d[i] == 0x10 && d[i + 1] == 0x2A && d[i + 2] == 0x11) {
      const uint8_t flags = d[i + 3];
      if ((flags & ~uint8_t(0x7F)) == 0) {
        const bool is_vs = (flags & 1) != 0;
        const uint32_t vsize = be32(d + i + 4);
        const uint32_t psize = be32(d + i + 8);
        const uint32_t sh_off = be32(d + i + 24);
        if (vsize >= 36 && vsize <= 0x40000 && psize >= 12 && psize <= 0x40000 &&
            i + uint64_t(vsize) + psize <= n && sh_off >= 24 && uint64_t(sh_off) + 28 <= vsize) {
          const uint32_t ucode_off = be32(d + i + sh_off);
          const uint32_t ucode_len = be32(d + i + sh_off + 4);
          if (ucode_len >= 12 && (ucode_len % 12) == 0 && uint64_t(ucode_off) + ucode_len <= psize) {
            const uint8_t* ucode = d + i + vsize + ucode_off;
            const uint64_t h = XXH3_64bits(ucode, ucode_len);
            ++g_containers;
            local.push_back(Record{!is_vs, h, std::vector<uint8_t>(ucode, ucode + ucode_len)});
          }
        }
      }
    }
    // Also detect FCompressedShaderCodeCache 28-byte inner LZO records:
    // [0..20 SHA1][20..24 UncompressedSize][24..28 CompressedSize][28..28+CompressedSize LZO1X]
    // In TArray<BYTE> serialization, preceded at [i-4..i] by TotalBytes == CompressedSize + 28!
    if (depth == 0 && i >= 4 && i + 44 <= n) {
      const uint32_t total_arr = be32(d + i - 4);
      if (total_arr > 40 && total_arr <= 0x40000) {
        const uint32_t clen = be32(d + i + 24);
        if (clen + 28 == total_arr && i + 28 + clen <= n) {
          const uint32_t ulen = be32(d + i + 20);
          if (ulen >= 36 && ulen <= 0x80000) {
            std::vector<uint8_t> inner(ulen);
            size_t got = ulen;
            if (Lzo1xDecompressSafe(d + i + 28, clen, inner.data(), got) && got == ulen) {
              ScanBuffer(inner.data(), inner.size(), 1);
              i += 28 + clen - 1;
            }
          }
        }
      }
    }
  }
  if (!local.empty()) {
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& r : local) {
      auto& set = r.pixel ? g_seen_ps : g_seen_vs;
      if (set.insert(r.hash).second) {
        g_records.push_back(std::move(r));
      }
    }
  }
}

void ProcessFile(const fs::path& p, const std::string& dump_out) {
  std::ifstream f(p, std::ios::binary | std::ios::ate);
  if (!f) return;
  const auto sz = f.tellg();
  if (sz <= 0) return;
  std::vector<uint8_t> raw(static_cast<size_t>(sz));
  f.seekg(0);
  if (!f.read(reinterpret_cast<char*>(raw.data()), raw.size())) return;
  ++g_files;

  ScanBuffer(raw.data(), raw.size());

  std::vector<uint8_t> expanded;
  for (size_t i = 0; i + 24 <= raw.size();) {
    const void* hit = std::memchr(raw.data() + i, 0x9E, raw.size() - 24 - i + 1);
    if (!hit) break;
    i = static_cast<const uint8_t*>(hit) - raw.data();
    if (raw[i + 1] == 0x2A && raw[i + 2] == 0x83 && raw[i + 3] == 0xC1) {
      size_t consumed = 0;
      if (ExpandStreamAt(raw.data() + i, raw.size() - i, expanded, consumed) && consumed > 0) {
        ++g_chunks_ok;
        i += consumed;
        continue;
      }
    }
    ++i;
  }
  if (!expanded.empty()) {
    if (!dump_out.empty()) {
      std::ofstream df(dump_out, std::ios::binary);
      df.write(reinterpret_cast<const char*>(expanded.data()), expanded.size());
    }
    ScanBuffer(expanded.data(), expanded.size());
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "Usage: %s <out.xsh> <files_or_dirs...> [--dump-first <file.bin>]\n", argv[0]);
    return 1;
  }
  std::string out_xsh = argv[1];
  std::string dump_first;
  std::vector<fs::path> inputs;
  for (int i = 2; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--dump-first" && i + 1 < argc) {
      dump_first = argv[++i];
    } else {
      fs::path p = a;
      if (fs::is_directory(p)) {
        for (const auto& e : fs::recursive_directory_iterator(p)) {
          if (e.is_regular_file()) inputs.push_back(e.path());
        }
      } else if (fs::is_regular_file(p)) {
        inputs.push_back(p);
      }
    }
  }
  std::sort(inputs.begin(), inputs.end());
  std::printf("Scanning %zu files...\n", inputs.size());

  if (!dump_first.empty() && !inputs.empty()) {
    ProcessFile(inputs[0], dump_first);
    inputs.erase(inputs.begin());
  }

  const unsigned nth = std::max(1u, std::min(12u, std::thread::hardware_concurrency()));
  std::atomic<size_t> idx{0};
  std::vector<std::thread> pool;
  for (unsigned t = 0; t < nth; ++t) {
    pool.emplace_back([&]() {
      while (true) {
        const size_t k = idx.fetch_add(1);
        if (k >= inputs.size()) break;
        ProcessFile(inputs[k], "");
      }
    });
  }
  for (auto& th : pool) th.join();

  std::ofstream out(out_xsh, std::ios::binary);
  const uint8_t hdr[8] = {'X', 'E', 'S', 'H', 0x20, 0x20, 0x12, 0x19};
  out.write(reinterpret_cast<const char*>(hdr), 8);
  for (const auto& r : g_records) {
    const uint32_t dwords = uint32_t(r.code.size() / 4);
    const uint32_t flags = (r.pixel ? (1u << 31) : 0u) | dwords;
    out.write(reinterpret_cast<const char*>(&r.hash), 8);
    out.write(reinterpret_cast<const char*>(&flags), 4);
    out.write(reinterpret_cast<const char*>(r.code.data()), r.code.size());
  }
  out.close();

  std::printf("Done: files=%zu, lzo_streams=%zu, containers=%zu, unique_PS=%zu, unique_VS=%zu, total_unique=%zu\n",
              size_t(g_files), size_t(g_chunks_ok), size_t(g_containers),
              g_seen_ps.size(), g_seen_vs.size(), g_records.size());
  return 0;
}
