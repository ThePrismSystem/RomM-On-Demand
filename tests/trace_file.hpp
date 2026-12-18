#pragma once
#include "trace.hpp"
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <string>
struct TraceFile {
    explicit TraceFile(const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        std::string data(std::istreambuf_iterator<char>(in), {});
        std::uint32_t version = 0, length = 0;
        if (data.compare(0, 4, "RMTR") != 0 || data.size() < 12)
            throw std::runtime_error("Not a recording");
        std::memcpy(&version, &data[4], 4);
        std::memcpy(&length, &data[8], 4);
        if (version != romm::Trace::version)
            throw std::runtime_error("Unknown version");
        header = nlohmann::json::parse(data.substr(12, length));
        for (std::size_t i = 12 + length; i + sizeof(romm::Trace::Record) <= data.size();
             i += sizeof(romm::Trace::Record)) {
            romm::Trace::Record r;
            std::memcpy(static_cast<void*>(&r), &data[i], sizeof r);
            records.push_back(r);
        }
        text = std::move(data);
    }
    std::vector<romm::Trace::Record> of(romm::Trace::Kind kind) const {
        std::vector<romm::Trace::Record> out;
        for (auto& r : records)
            if (r.kind == kind)
                out.push_back(r);
        return out;
    }
    nlohmann::json header;
    std::vector<romm::Trace::Record> records;
    std::string text;
};
