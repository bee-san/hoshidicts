// A word bank whose compressed data is damaged, or whose rows do not parse,
// used to import as an empty bank: the dictionary installed with fewer words
// and no warning. The import now fails and names the bank. A tag bank that
// does not parse stays harmless (tag_bank_test.cpp).
#include "hoshidicts/importer.hpp"

#include <libdeflate.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {

uint32_t crc32(const std::string& data) {
  uint32_t crc = 0xFFFFFFFFu;
  for (unsigned char c : data) {
    crc ^= c;
    for (int i = 0; i < 8; ++i) {
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
  }
  return ~crc;
}

template <typename T>
void put(std::string& out, T value) {
  char buf[sizeof(T)];
  std::memcpy(buf, &value, sizeof(T));
  out.append(buf, sizeof(T));
}

std::string deflate(const std::string& data) {
  libdeflate_compressor* compressor = libdeflate_alloc_compressor(6);
  std::string compressed(libdeflate_deflate_compress_bound(compressor, data.size()), '\0');
  const size_t size = libdeflate_deflate_compress(compressor, data.data(), data.size(), compressed.data(),
                                                  compressed.size());
  libdeflate_free_compressor(compressor);
  if (size == 0) {
    std::fprintf(stderr, "deflate failed\n");
    return {};
  }
  compressed.resize(size);
  return compressed;
}

struct File {
  std::string name;
  std::string data;  // the row's real bytes, and the sizes and CRC the headers declare
  bool compressed = false;
  bool damage_compressed = false;  // overwrite the deflate stream, as a damaged archive has it
};

// A ZIP whose headers agree: only the bytes inside the compressed entry are bad.
std::string build_zip(const std::vector<File>& files) {
  std::string out;
  std::string central;
  for (const auto& file : files) {
    std::string stored = file.compressed ? deflate(file.data) : file.data;
    if (file.damage_compressed) {
      stored.assign(stored.size(), '\xFF');
    }
    const uint32_t offset = static_cast<uint32_t>(out.size());
    const uint32_t crc = crc32(file.data);
    const uint32_t stored_size = static_cast<uint32_t>(stored.size());
    const uint32_t data_size = static_cast<uint32_t>(file.data.size());
    const uint16_t method = file.compressed ? 8 : 0;

    put<uint32_t>(out, 0x04034b50);
    put<uint16_t>(out, 20);
    put<uint16_t>(out, 0x0800);
    put<uint16_t>(out, method);
    put<uint16_t>(out, 0);
    put<uint16_t>(out, 0);
    put<uint32_t>(out, crc);
    put<uint32_t>(out, stored_size);
    put<uint32_t>(out, data_size);
    put<uint16_t>(out, static_cast<uint16_t>(file.name.size()));
    put<uint16_t>(out, 0);
    out += file.name;
    out += stored;

    put<uint32_t>(central, 0x02014b50);
    put<uint16_t>(central, 20);
    put<uint16_t>(central, 20);
    put<uint16_t>(central, 0x0800);
    put<uint16_t>(central, method);
    put<uint16_t>(central, 0);
    put<uint16_t>(central, 0);
    put<uint32_t>(central, crc);
    put<uint32_t>(central, stored_size);
    put<uint32_t>(central, data_size);
    put<uint16_t>(central, static_cast<uint16_t>(file.name.size()));
    put<uint16_t>(central, 0);
    put<uint16_t>(central, 0);
    put<uint16_t>(central, 0);
    put<uint16_t>(central, 0);
    put<uint32_t>(central, 0);
    put<uint32_t>(central, offset);
    central += file.name;
  }
  const uint32_t central_offset = static_cast<uint32_t>(out.size());
  out += central;
  put<uint32_t>(out, 0x06054b50);
  put<uint16_t>(out, 0);
  put<uint16_t>(out, 0);
  put<uint16_t>(out, static_cast<uint16_t>(files.size()));
  put<uint16_t>(out, static_cast<uint16_t>(files.size()));
  put<uint32_t>(out, static_cast<uint32_t>(central.size()));
  put<uint32_t>(out, central_offset);
  put<uint16_t>(out, 0);
  return out;
}

int failures = 0;

void check(bool ok, const std::string& what) {
  if (!ok) {
    ++failures;
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
  }
}

ImportResult import_archive(const std::filesystem::path& root, const std::string& name,
                            const std::vector<File>& files) {
  const std::filesystem::path zip_path = root / (name + ".zip");
  {
    const std::string zip = build_zip(files);
    std::ofstream f(zip_path, std::ios::binary);
    f.write(zip.data(), static_cast<std::streamsize>(zip.size()));
  }
  const std::filesystem::path out_dir = root / "out";
  std::filesystem::create_directories(out_dir);
  return dictionary_importer::import(zip_path.string(), out_dir.string());
}

void check_damaged_bank(const std::filesystem::path& root, const std::string& title,
                        const std::vector<File>& files) {
  const ImportResult result = import_archive(root, title, files);
  check(!result.success, title + ": a damaged bank fails the import, got " +
                             std::to_string(result.summary.counts.terms.total) + " terms");
  check(result.error == "invalid data in 'term_bank_2.json'",
        title + ": the error names the damaged bank, got: " + result.error);
  check(!std::filesystem::exists(root / "out" / title), title + ": no dictionary is left behind");
}

}  // namespace

int main() {
  const std::filesystem::path root =
      std::filesystem::temp_directory_path() / ("hoshidicts-damaged-bank-test-" + std::to_string(std::random_device{}()));
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root);

  const std::vector<File> good = {
      {"index.json", R"({"title":"REPLACED","format":3,"revision":"1"})"},
      {"term_bank_1.json", R"([["猫","ねこ","","",0,["cat"],1,""]])"},
      {"term_bank_2.json", R"([["犬","いぬ","","",0,["dog"],1,""]])"},
  };

  {
    // Compressed bytes overwritten: inflating fails, so the bank reads as nothing.
    auto files = good;
    files[0].data = R"({"title":"damaged-compressed","format":3,"revision":"1"})";
    files[2].compressed = true;
    files[2].damage_compressed = true;
    check_damaged_bank(root, "damaged-compressed", files);
  }

  {
    // Bank data cut short: it reads, but its rows do not parse.
    auto files = good;
    files[0].data = R"({"title":"damaged-json","format":3,"revision":"1"})";
    files[2].data = R"([["犬","いぬ","","",0,["dog"],1,""])";
    check_damaged_bank(root, "damaged-json", files);
  }

  std::filesystem::remove_all(root);
  if (failures == 0) {
    std::puts("damaged bank: ok");
  }
  return failures == 0 ? 0 : 1;
}
