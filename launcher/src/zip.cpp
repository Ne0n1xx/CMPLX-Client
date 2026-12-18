#include "core.hpp"

#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace {

uint32_t Crc32(const void* data, size_t size) {
    static uint32_t table[256]{};
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        init = true;
    }
    const auto* p = static_cast<const uint8_t*>(data);
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

void Put16(std::string& out, uint16_t v) {
    out.push_back(static_cast<char>(v & 0xFF));
    out.push_back(static_cast<char>((v >> 8) & 0xFF));
}

void Put32(std::string& out, uint32_t v) {
    out.push_back(static_cast<char>(v & 0xFF));
    out.push_back(static_cast<char>((v >> 8) & 0xFF));
    out.push_back(static_cast<char>((v >> 16) & 0xFF));
    out.push_back(static_cast<char>((v >> 24) & 0xFF));
}

struct Entry {
    std::string name;
    std::string data;
    uint32_t crc = 0;
    uint32_t offset = 0;
};

}  // namespace

bool WriteZip(const std::wstring& path, const std::vector<std::pair<std::string, std::string>>& files,
              std::string& err) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    const uint16_t dos_time = static_cast<uint16_t>((st.wHour << 11) | (st.wMinute << 5) | (st.wSecond / 2));
    const uint16_t dos_date =
        static_cast<uint16_t>(((st.wYear - 1980) << 9) | (st.wMonth << 5) | st.wDay);

    std::string out;
    std::vector<Entry> entries;
    entries.reserve(files.size());

    for (const auto& [name, data] : files) {
        if (name.empty()) continue;
        Entry e;
        e.name = name;
        e.data = data;
        e.crc = Crc32(data.data(), data.size());
        e.offset = static_cast<uint32_t>(out.size());

        Put32(out, 0x04034b50);
        Put16(out, 20);
        Put16(out, 0x0800);  // UTF-8 names
        Put16(out, 0);       // store
        Put16(out, dos_time);
        Put16(out, dos_date);
        Put32(out, e.crc);
        Put32(out, static_cast<uint32_t>(e.data.size()));
        Put32(out, static_cast<uint32_t>(e.data.size()));
        Put16(out, static_cast<uint16_t>(e.name.size()));
        Put16(out, 0);
        out += e.name;
        out += e.data;
        entries.push_back(std::move(e));
    }

    const uint32_t cd_offset = static_cast<uint32_t>(out.size());
    for (const Entry& e : entries) {
        Put32(out, 0x02014b50);
        Put16(out, 20);
        Put16(out, 20);
        Put16(out, 0x0800);
        Put16(out, 0);
        Put16(out, dos_time);
        Put16(out, dos_date);
        Put32(out, e.crc);
        Put32(out, static_cast<uint32_t>(e.data.size()));
        Put32(out, static_cast<uint32_t>(e.data.size()));
        Put16(out, static_cast<uint16_t>(e.name.size()));
        Put16(out, 0);
        Put16(out, 0);
        Put16(out, 0);
        Put16(out, 0);
        Put32(out, 0);
        Put32(out, e.offset);
        out += e.name;
    }
    const uint32_t cd_size = static_cast<uint32_t>(out.size()) - cd_offset;

    Put32(out, 0x06054b50);
    Put16(out, 0);
    Put16(out, 0);
    Put16(out, static_cast<uint16_t>(entries.size()));
    Put16(out, static_cast<uint16_t>(entries.size()));
    Put32(out, cd_size);
    Put32(out, cd_offset);
    Put16(out, 0);

    EnsureDir(LogsDir());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        err = "cannot write " + Utf8(path);
        return false;
    }
    file.write(out.data(), static_cast<std::streamsize>(out.size()));
    if (!file) {
        err = "write failed: " + Utf8(path);
        return false;
    }
    return true;
}
