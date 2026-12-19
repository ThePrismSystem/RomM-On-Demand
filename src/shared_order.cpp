#include "shared_order.hpp"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>
#include <stdexcept>
namespace romm {
using Json = BlockCache::Json;
namespace {
using SharedOrder::Part;
using SharedOrder::Read;
// More than any game has. A damaged file could claim more.
constexpr std::uint64_t maximum_files = 4096, maximum_names = 1 << 20;

std::uint64_t number(const BlockCache::Bytes& b, std::size_t at, std::size_t size) {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < size; ++i)
        value |= static_cast<std::uint64_t>(b.at(at + i)) << (8 * i);
    return value;
}
BlockCache::Bytes exactly(const Read& read, std::uint64_t offset, std::uint64_t size) {
    auto out = read(offset, static_cast<std::size_t>(size));
    if (out.size() != size)
        throw std::runtime_error("The file ends early");
    return out;
}
bool starts_with(const BlockCache::Bytes& b, std::size_t at, const char* magic) {
    return b.size() >= at + 4 && std::memcmp(b.data() + at, magic, 4) == 0;
}
// The files of a PFS0 (NSP) or HFS0 (XCI) table at `start`, in a file of `end` bytes.
std::vector<Part> table(const Read& read, std::uint64_t start, std::uint64_t end) {
    if (start > end || end - start < 16)
        throw std::runtime_error("No table of contents");
    const auto head = exactly(read, start, 16);
    const bool card = starts_with(head, 0, "HFS0");
    if (!card && !starts_with(head, 0, "PFS0"))
        throw std::runtime_error("No table of contents");
    const std::uint64_t entry = card ? 0x40 : 0x18, count = number(head, 4, 4),
                        names_size = number(head, 8, 4);
    const auto names_at = 16 + count * entry, data = names_at + names_size;
    if (count > maximum_files || names_size > maximum_names || data > end - start)
        throw std::runtime_error("Invalid table of contents");
    const auto all = exactly(read, start, data);
    std::vector<Part> out;
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto row = static_cast<std::size_t>(16 + i * entry);
        const auto offset = number(all, row, 8), size = number(all, row + 8, 8),
                   name = number(all, row + 16, 4), left = end - start - data;
        if (offset > left || size > left - offset || name >= names_size)
            throw std::runtime_error("Invalid table of contents");
        const auto from = all.begin() + static_cast<std::ptrdiff_t>(names_at + name);
        out.push_back(
            {std::string(from, std::find(from, all.end(), 0)), size, start + data + offset});
    }
    return out;
}
std::vector<Part> inner_files(std::uint64_t size, const Read& read) {
    const auto head = read(0, 0x1200);
    if (starts_with(head, 0, "PFS0"))
        return table(read, 0, size);
    // Some XCI files start with a key area.
    for (std::uint64_t start : {0x0, 0x1000}) {
        if (!starts_with(head, static_cast<std::size_t>(start) + 0x100, "HEAD"))
            continue;
        const auto root = number(head, static_cast<std::size_t>(start) + 0x130, 8);
        if (root > size)
            break;
        for (const auto& partition : table(read, start + root, size))
            if (partition.name == "secure") // the one with the game
                return table(read, partition.offset, size);
    }
    return {};
}
struct Place {
    std::uint64_t file = 0, offset = 0;
};
// Where the parts of an order are in the files here, as far as they were found.
std::vector<std::optional<Place>> places(const SharedOrder::Order& order,
                                         const SharedOrder::Found& found) {
    std::vector<const Part*> wanted;
    for (const auto& file : order.files)
        for (const auto& part : file)
            wanted.push_back(&part);
    std::vector<std::optional<Place>> out(wanted.size());
    std::map<std::pair<std::string, std::uint64_t>, Place> by_name;
    for (const auto& file : found)
        for (const auto& part : file.second)
            by_name.emplace(std::make_pair(part.name, part.size), Place{file.first, part.offset});
    std::set<std::pair<std::string, std::uint64_t>> used;
    for (std::size_t i = 0; i < wanted.size(); ++i) {
        auto p = by_name.find({wanted[i]->name, wanted[i]->size});
        if (p != by_name.end()) {
            out[i] = p->second;
            used.insert(p->first);
        }
    }
    // Copies from a game card and from the shop name the same data differently. The size tells
    // which is which, if only one part on each side has it.
    std::map<std::uint64_t, std::vector<std::size_t>> missing;
    std::map<std::uint64_t, std::vector<Place>> unused;
    for (std::size_t i = 0; i < wanted.size(); ++i)
        if (!out[i])
            missing[wanted[i]->size].push_back(i);
    for (const auto& p : by_name)
        if (!used.count(p.first))
            unused[p.first.second].push_back(p.second);
    for (const auto& m : missing) {
        auto u = unused.find(m.first);
        if (m.second.size() == 1 && u != unused.end() && u->second.size() == 1)
            out[m.second.front()] = u->second.front();
    }
    return out;
}
} // namespace

std::vector<Part> SharedOrder::parts(const Json& file, const Read& read) {
    const auto size = file.at("size_bytes").get<std::uint64_t>();
    try {
        if (auto inner = inner_files(size, read); !inner.empty())
            return inner;
    } catch (const StreamError&) {
        throw; // the server didn't send it
    } catch (const std::exception&) {
        // another format, or damaged
    }
    auto i = file.find("md5_hash");
    if (i == file.end() || !i->is_string() || i->get_ref<const std::string&>().empty())
        return {};
    auto hash = i->get<std::string>();
    std::transform(hash.begin(), hash.end(), hash.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return {{std::move(hash), size, 0}};
}
std::optional<SharedOrder::Order> SharedOrder::parse(const std::string& content) {
    constexpr std::uint64_t maximum_size = 1ULL << 60;
    const auto json = Json::parse(content, nullptr, false);
    if (!json.is_object())
        return std::nullopt;
    try {
        Order out;
        if (json.at("read_order") != 1 || !json.at("unit").is_number_unsigned())
            return std::nullopt;
        const auto unit = json.at("unit").get<std::uint64_t>();
        if (!unit || unit > maximum_size)
            return std::nullopt;
        std::vector<std::uint64_t> sizes;
        for (const auto& file : json.at("files")) {
            out.files.emplace_back();
            for (const auto& part : file) {
                if (!part.at(1).is_number_unsigned() || part[1] > maximum_size)
                    return std::nullopt;
                sizes.push_back(part[1].get<std::uint64_t>());
                out.files.back().push_back({part.at(0).get<std::string>(), sizes.back(), 0});
            }
        }
        // For each range: its part, the units between the end of the last range in that part and
        // its start, and its length in units.
        const auto& order = json.at("order");
        if (!order.is_array() || order.size() % 3)
            return std::nullopt;
        std::vector<std::int64_t> next(sizes.size(), 0);
        for (std::size_t i = 0; i < order.size(); i += 3) {
            for (std::size_t k = 0; k < 3; ++k)
                if (!order[i + k].is_number_integer() ||
                    order[i + k] > static_cast<std::int64_t>(maximum_size) ||
                    order[i + k] < -static_cast<std::int64_t>(maximum_size))
                    return std::nullopt;
            const auto part = order[i].get<std::int64_t>(),
                       count = order[i + 2].get<std::int64_t>();
            if (part < 0 || static_cast<std::uint64_t>(part) >= sizes.size() || count < 1)
                return std::nullopt;
            const auto p = static_cast<std::size_t>(part);
            const auto units = static_cast<std::int64_t>((sizes[p] + unit - 1) / unit);
            const auto first = next[p] + order[i + 1].get<std::int64_t>();
            if (first < 0 || first >= units || count > units - first)
                return std::nullopt;
            next[p] = first + count;
            const auto start = static_cast<std::uint64_t>(first) * unit;
            out.ranges.push_back(
                {p, start, std::min(static_cast<std::uint64_t>(count) * unit, sizes[p] - start)});
        }
        return out;
    } catch (const Json::exception&) {
        return std::nullopt;
    }
}
const SharedOrder::Order* SharedOrder::choose(const std::vector<Order>& orders, const Found& found,
                                              std::size_t files) {
    const Order* best = nullptr;
    std::pair<std::size_t, std::size_t> most{0, 0};
    for (const auto& order : orders) {
        if (order.files.size() > files)
            continue;
        std::size_t count = 0;
        for (const auto& p : places(order, found))
            count += p.has_value();
        const auto fit = std::make_pair(count, order.files.size());
        if (count && fit > most) {
            best = &order;
            most = fit;
        }
    }
    return best;
}
LaunchOrder::Blocks SharedOrder::blocks(const Order& order, const Found& found,
                                        std::size_t block_size, std::size_t limit) {
    const auto here = places(order, found);
    LaunchOrder::Blocks out;
    std::set<LaunchOrder::Key> seen;
    for (const auto& range : order.ranges) {
        const auto& place = here.at(range.part);
        if (!place)
            continue;
        const auto start = place->offset + range.first;
        for (auto b = start / block_size; b <= (start + range.size - 1) / block_size; ++b) {
            if (out.size() >= limit)
                return out;
            if (seen.insert({place->file, b}).second)
                out.emplace_back(place->file, b);
        }
    }
    return out;
}
std::string SharedOrder::write(const std::vector<Reading>& reads, const Found& found) {
    struct Piece {
        std::size_t part;
        std::uint64_t first, size;
    };
    // The parts that were read, numbered file by file as the note lists them.
    std::vector<std::pair<std::uint64_t, std::vector<const Part*>>> files;
    std::map<const Part*, std::size_t> numbers;
    std::vector<std::pair<const Part*, Piece>> pieces;
    for (const auto& r : reads) {
        auto here = found.find(r.file);
        if (here == found.end() || !r.size)
            continue;
        for (const auto& part : here->second) {
            const auto first = std::max(r.offset, part.offset),
                       last = std::min(r.offset + r.size, part.offset + part.size);
            if (first >= last)
                continue;
            pieces.push_back({&part, {0, first - part.offset, last - first}});
            auto f = std::find_if(files.begin(), files.end(),
                                  [&](const auto& x) { return x.first == r.file; });
            if (f == files.end())
                f = files.insert(files.end(), {r.file, {}});
            if (std::find(f->second.begin(), f->second.end(), &part) == f->second.end())
                f->second.push_back(&part);
        }
    }
    if (pieces.empty())
        return {};
    auto list = Json::array();
    for (const auto& f : files) {
        auto parts = Json::array();
        for (const auto* part : f.second) {
            numbers.emplace(part, numbers.size());
            parts.push_back({part->name, part->size});
        }
        list.push_back(std::move(parts));
    }
    for (auto& p : pieces)
        p.second.part = numbers.at(p.first);
    // Larger units make a smaller note, which fetches a little more than the game reads.
    for (auto unit = smallest_unit;; unit *= 2) {
        std::set<std::pair<std::size_t, std::uint64_t>> seen;
        std::vector<Piece> ranges; // in units
        for (const auto& p : pieces) {
            const auto& piece = p.second;
            for (auto u = piece.first / unit; u <= (piece.first + piece.size - 1) / unit; ++u) {
                if (!seen.insert({piece.part, u}).second)
                    continue;
                if (!ranges.empty() && ranges.back().part == piece.part &&
                    ranges.back().first + ranges.back().size == u)
                    ++ranges.back().size;
                else
                    ranges.push_back({piece.part, u, 1});
            }
        }
        std::vector<std::int64_t> next(numbers.size(), 0);
        auto order = Json::array();
        for (const auto& r : ranges) {
            order.push_back(r.part);
            order.push_back(static_cast<std::int64_t>(r.first) - next[r.part]);
            order.push_back(r.size);
            next[r.part] = static_cast<std::int64_t>(r.first + r.size);
        }
        auto text = Json{{"about", "The order in which this game reads its data when it starts. "
                                   "Emulators with RomM-On-Demand use it to load the game faster."},
                         {"read_order", 1},
                         {"unit", unit},
                         {"files", list},
                         {"order", std::move(order)}}
                        .dump(-1, ' ', false, Json::error_handler_t::replace);
        if (text.size() <= maximum_note)
            return text;
        if (ranges.size() <= numbers.size())
            return {}; // the names alone are too long
    }
}
bool SharedOrder::covers(const Order& order, const Found& found,
                         const std::set<std::uint64_t>& files) {
    const auto here = places(order, found);
    std::set<std::uint64_t> covered;
    std::size_t i = 0;
    for (const auto& file : order.files) {
        bool any = false;
        for (std::size_t k = 0; k < file.size(); ++k, ++i)
            if (here[i]) {
                any = true;
                covered.insert(here[i]->file);
            }
        if (!any)
            return false;
    }
    return std::includes(covered.begin(), covered.end(), files.begin(), files.end());
}
} // namespace romm
