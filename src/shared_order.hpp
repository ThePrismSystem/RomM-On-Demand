#pragma once
// Read orders that are shared through RomM, as notes of a game. Another device, or a PC, recorded
// them. The same game can be packed in another way there, so they name the parts inside a file.
#include "launch.hpp"
namespace romm {
namespace SharedOrder {
// The tag of a note that holds one.
inline constexpr const char* tag = "read-order";
// Something inside a game file that is the same in every copy of the game.
struct Part {
    std::string name;
    std::uint64_t size = 0, offset = 0;
};
using Read = std::function<BlockCache::Bytes(std::uint64_t offset, std::size_t size)>;
// The files inside an NSP or XCI, from its table of contents, which isn't encrypted. Another file
// is one part, named by its hash, if RomM has one.
std::vector<Part> parts(const BlockCache::Json& file, const Read&);

struct Order {
    struct Range {
        std::size_t part = 0; // counted through all files
        std::uint64_t first = 0, size = 0;
    };
    std::vector<std::vector<Part>> files; // without offsets
    std::vector<Range> ranges;
};
// Reads the content of a note. Anyone who can write notes may have written it.
std::optional<Order> parse(const std::string& content);

// The parts of the open files, by id.
using Found = std::map<std::uint64_t, std::vector<Part>>;
// The order that fits best: the one with the most parts found, then the one for more files. Leaves
// out those for more files than the game has here, such as an order with an update that is missing.
const Order* choose(const std::vector<Order>&, const Found&, std::size_t files);
// Up to `limit` blocks of the files that were found.
LaunchOrder::Blocks blocks(const Order&, const Found&, std::size_t block_size, std::size_t limit);

struct Reading {
    std::uint64_t file = 0, offset = 0, size = 0;
};
// The smallest unit of an order, and the most bytes a note may have. RomM keeps up to 64 KB.
inline constexpr std::uint64_t smallest_unit = 65536;
inline constexpr std::size_t maximum_note = 32768;
// The content of a note with these reads, or nothing when none of them was in a part.
std::string write(const std::vector<Reading>&, const Found&);
// Whether an order was made for the files that are here, of which the game read `files`.
bool covers(const Order&, const Found&, const std::set<std::uint64_t>& files);
} // namespace SharedOrder
} // namespace romm
