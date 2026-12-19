#pragma once
// Small NSP and XCI files with made up contents.
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
namespace containers {
using Bytes = std::vector<unsigned char>;
using Files = std::vector<std::pair<std::string, std::size_t>>; // name and size
inline void number(Bytes& b, std::size_t at, std::uint64_t value, std::size_t size) {
    if (b.size() < at + size)
        b.resize(at + size);
    for (std::size_t i = 0; i < size; ++i)
        b[at + i] = static_cast<unsigned char>(value >> (8 * i));
}
// A PFS0 or HFS0 table with its files, each filled with its place in the list.
inline Bytes table(const char* magic, std::size_t entry, const std::vector<std::pair<std::string, Bytes>>& files,
                   std::size_t padding = 0) {
    Bytes out(16), names, data;
    std::memcpy(out.data(), magic, 4);
    for (const auto& f : files) {
        Bytes row;
        number(row, 0, data.size(), 8);
        number(row, 8, f.second.size(), 8);
        number(row, 16, names.size(), 4);
        row.resize(entry);
        out.insert(out.end(), row.begin(), row.end());
        names.insert(names.end(), f.first.begin(), f.first.end());
        names.push_back(0);
        data.insert(data.end(), f.second.begin(), f.second.end());
    }
    names.resize(names.size() + padding);
    number(out, 4, files.size(), 4);
    number(out, 8, names.size(), 4);
    out.insert(out.end(), names.begin(), names.end());
    out.insert(out.end(), data.begin(), data.end());
    return out;
}
inline std::vector<std::pair<std::string, Bytes>> filled(const Files& files) {
    std::vector<std::pair<std::string, Bytes>> out;
    for (const auto& f : files)
        out.emplace_back(f.first, Bytes(f.second, static_cast<unsigned char>('A' + out.size())));
    return out;
}
inline Bytes nsp(const Files& files) {
    return table("PFS0", 0x18, filled(files));
}
// Some dumps start with a key area of 0x1000 bytes.
inline Bytes xci(const Files& files, bool key_area = false) {
    const auto root = table("HFS0", 0x40, {{"update", table("HFS0", 0x40, {})},
                                           {"secure", table("HFS0", 0x40, filled(files), 64)}});
    Bytes out(0x400);
    std::memcpy(out.data() + 0x100, "HEAD", 4);
    number(out, 0x130, out.size(), 8);
    out.insert(out.end(), root.begin(), root.end());
    if (key_area)
        out.insert(out.begin(), 0x1000, 0);
    return out;
}
} // namespace containers
