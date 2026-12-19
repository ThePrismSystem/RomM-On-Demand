#include "containers.hpp"
#include "shared_order.hpp"
#include <gtest/gtest.h>
#include <algorithm>
using namespace romm;
using Blocks = LaunchOrder::Blocks;
namespace {
std::vector<SharedOrder::Part> parts_of(const containers::Bytes& data, const BlockCache::Json& md5 = nullptr) {
    return SharedOrder::parts({{"file_id", 7}, {"size_bytes", data.size()}, {"md5_hash", md5}},
                              [&](std::uint64_t offset, std::size_t size) {
                                  if (offset >= data.size())
                                      throw std::runtime_error("read behind the end");
                                  auto from = data.begin() + static_cast<std::ptrdiff_t>(offset);
                                  return BlockCache::Bytes(from, from + static_cast<std::ptrdiff_t>(std::min<std::uint64_t>(
                                                                           size, data.size() - offset)));
                              });
}
std::string list(const std::vector<SharedOrder::Part>& parts) {
    std::string out;
    for (const auto& p : parts)
        out += p.name + ":" + std::to_string(p.size) + " ";
    return out;
}
// An order for a game of two parts, in units of 4 bytes: b from 8 to 16, a from 0 to 4, b from 0 to 4.
const std::string note = R"({"read_order":1,"unit":4,"files":[[["a.nca",20],["b.nca",30]]],"order":[1,2,2,0,0,1,1,-4,1]})";
} // namespace
TEST(SharedOrder, ListsWhatIsInsideAnNsp) {
    const auto data = containers::nsp({{"a.nca", 20}, {"b.nca", 30}});
    const auto parts = parts_of(data);
    ASSERT_EQ(list(parts), "a.nca:20 b.nca:30 ");
    EXPECT_EQ(data[parts[0].offset], 'A');
    EXPECT_EQ(data[parts[1].offset], 'B');
    EXPECT_EQ(data[parts[1].offset - 1], 'A');
}
TEST(SharedOrder, ListsWhatIsInsideAnXci) {
    for (bool key_area : {false, true}) {
        const auto data = containers::xci({{"a.nca", 20}, {"b.nca", 30}}, key_area);
        const auto parts = parts_of(data);
        ASSERT_EQ(list(parts), "a.nca:20 b.nca:30 ");
        EXPECT_EQ(data[parts[0].offset], 'A');
        EXPECT_EQ(data[parts[1].offset], 'B');
        EXPECT_EQ(data[parts[1].offset - 1], 'A');
    }
}
TEST(SharedOrder, AFileWithAHashIsAPart) {
    const std::string md5 = std::string(31, '0') + "A";
    const auto parts = parts_of(containers::Bytes(5000, 1), md5);
    ASSERT_EQ(list(parts), std::string(31, '0') + "a:5000 ");
    EXPECT_EQ(parts[0].offset, 0u);
    EXPECT_EQ(list(parts_of(containers::nsp({{"a.nca", 20}}), md5)), "a.nca:20 "); // these say more
    EXPECT_TRUE(parts_of(containers::Bytes(5000, 1)).empty());
    EXPECT_TRUE(parts_of(containers::Bytes(3, 1)).empty());
}
TEST(SharedOrder, IgnoresATableThatCannotBeRight) {
    const auto good = containers::nsp({{"a.nca", 20}, {"b.nca", 30}});
    for (const auto& change : std::vector<std::pair<std::size_t, std::uint64_t>>{
             {4, 0xffffffff}, {8, 0xffffffff}, {16, 0xffffffff}, {24, 0xffffffff}, {32, 0xffffffff}}) {
        auto bad = good;
        containers::number(bad, change.first, change.second, 4);
        EXPECT_TRUE(parts_of(bad).empty()) << change.first;
    }
    for (std::size_t size : {17, 40, 70}) // cut off
        EXPECT_TRUE(parts_of(containers::Bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(size))).empty());
    auto card = containers::xci({{"a.nca", 20}});
    containers::number(card, 0x130, 1ULL << 60, 8);
    EXPECT_TRUE(parts_of(card).empty());
}
TEST(SharedOrder, FitsBothFormats) {
    const auto order = SharedOrder::parse(note);
    ASSERT_TRUE(order);
    for (const auto& data : {containers::nsp({{"a.nca", 20}, {"b.nca", 30}}), containers::xci({{"b.nca", 30}, {"a.nca", 20}})}) {
        const auto parts = parts_of(data);
        const auto at = [&](const char* name) {
            return std::find_if(parts.begin(), parts.end(), [&](const auto& p) { return p.name == name; })->offset;
        };
        // One byte is one block, so that each byte shows.
        Blocks expected;
        for (auto b = at("b.nca") + 8; b < at("b.nca") + 16; ++b)
            expected.push_back({7, b});
        for (auto b = at("a.nca"); b < at("a.nca") + 4; ++b)
            expected.push_back({7, b});
        for (auto b = at("b.nca"); b < at("b.nca") + 4; ++b)
            expected.push_back({7, b});
        EXPECT_EQ(SharedOrder::blocks(*order, {{7, parts}}, 1, 1000), expected);
        EXPECT_EQ(SharedOrder::blocks(*order, {{7, parts}}, 1, 3).size(), 3u);
        EXPECT_EQ(SharedOrder::blocks(*order, {{7, parts}}, 1 << 20, 1000), (Blocks{{7, 0}}));
    }
}
TEST(SharedOrder, FindsRenamedPartsByTheirSize) {
    const auto order = SharedOrder::parse(note);
    ASSERT_TRUE(order);
    const auto blocks = [&](const SharedOrder::Found& found) { return SharedOrder::blocks(*order, found, 1, 1000).size(); };
    EXPECT_EQ(blocks({{7, {{"x.nca", 20, 0}, {"y.nca", 30, 100}}}}), 16u);
    EXPECT_EQ(blocks({{7, {{"x.nca", 20, 0}, {"y.nca", 31, 100}}}}), 4u); // another version of b
    EXPECT_EQ(blocks({{7, {{"x.nca", 20, 0}, {"y.nca", 20, 100}}}}), 0u); // which one is a?
    EXPECT_EQ(blocks({{7, {{"x.nca", 20, 0}}}, {8, {{"b.nca", 30, 5}}}}), 16u);
    EXPECT_EQ(blocks({}), 0u);
}
TEST(SharedOrder, RefusesOtherNotes) {
    EXPECT_TRUE(SharedOrder::parse(note));
    for (const char* text :
         {"", "Finished in May", "[]", "{}", R"({"read_order":2,"unit":4,"files":[[["a",1]]],"order":[0,0,1]})",
          R"({"read_order":1,"unit":0,"files":[[["a",1]]],"order":[0,0,1]})",
          R"({"read_order":1,"unit":4,"files":[[["a",1]]],"order":[0,0]})",
          R"({"read_order":1,"unit":4,"files":[[["a",1]]],"order":[1,0,1]})",
          R"({"read_order":1,"unit":4,"files":[[["a",1]]],"order":[0,-1,1]})",
          R"({"read_order":1,"unit":4,"files":[[["a",1]]],"order":[0,0,-1]})",
          R"({"read_order":1,"unit":4,"files":[[["a",1]]],"order":[0,9223372036854775807,9]})",
          R"({"read_order":1,"unit":4,"files":[[["a",1]]],"order":[0,5,1]})", // behind the end of the part
          R"({"read_order":1,"unit":4,"files":[[["a",-1]]],"order":[0,0,1]})",
          R"({"read_order":1,"unit":4,"files":[[[1,"a"]]],"order":[0,0,1]})"})
        EXPECT_FALSE(SharedOrder::parse(text)) << text;
}
TEST(SharedOrder, ChoosesTheOrderForTheFilesThatAreHere) {
    const auto base = SharedOrder::parse(R"({"read_order":1,"unit":4,"files":[[["a",20]]],"order":[0,0,1]})"),
               updated = SharedOrder::parse(R"({"read_order":1,"unit":4,"files":[[["a",20]],[["u",8]]],"order":[0,0,1,1,0,1]})"),
               newer = SharedOrder::parse(R"({"read_order":1,"unit":4,"files":[[["a",20]],[["v",9]]],"order":[0,0,1,1,0,1]})");
    ASSERT_TRUE(base && updated && newer);
    const std::vector<SharedOrder::Order> orders{*base, *updated, *newer};
    const SharedOrder::Found game{{7, {{"a", 20, 0}}}};
    EXPECT_EQ(SharedOrder::choose(orders, game, 1), &orders[0]);
    EXPECT_EQ(SharedOrder::choose(orders, game, 2), &orders[1]); // its update opens in a moment
    EXPECT_EQ(SharedOrder::choose(orders, {{7, {{"a", 20, 0}}}, {8, {{"v", 9, 0}}}}, 2), &orders[2]);
    EXPECT_EQ(SharedOrder::choose(orders, {{7, {{"b", 21, 0}}}}, 2), nullptr);
    EXPECT_EQ(SharedOrder::choose({}, game, 2), nullptr);
}
TEST(SharedOrder, WritesWhatAnotherFormatCanRead) {
    const containers::Files inner{{"a.nca", 300000}, {"b.nca", 500000}};
    const auto nsp = parts_of(containers::nsp(inner)), xci = parts_of(containers::xci(inner));
    const std::vector<SharedOrder::Reading> reads{
        {7, 0, 70}, // the table of contents
        {7, nsp[1].offset + 200000, 70000},
        {7, nsp[0].offset, 10},
        {7, nsp[1].offset + 5, 10},
        {7, nsp[1].offset + 200001, 1}, // again
        {9, 0, 10}};                    // another file
    const auto order = SharedOrder::parse(SharedOrder::write(reads, {{7, nsp}}));
    ASSERT_TRUE(order);
    ASSERT_EQ(order->files.size(), 1u);
    const auto blocks = SharedOrder::blocks(*order, {{8, xci}}, 65536, 1000);
    const auto block = [](std::uint64_t offset) { return offset / 65536; };
    // Ranges are whole units of 64 KiB, so the first one starts at unit 3 of b.
    EXPECT_EQ(blocks.front(), (LaunchOrder::Key{8, block(xci[1].offset + 3 * 65536)}));
    for (auto offset : {xci[1].offset + 200000, xci[1].offset + 269999, xci[0].offset, xci[1].offset + 5})
        EXPECT_EQ(std::count(blocks.begin(), blocks.end(), LaunchOrder::Key{8, block(offset)}), 1) << offset;
    EXPECT_LT(std::find(blocks.begin(), blocks.end(), LaunchOrder::Key{8, block(xci[1].offset + 269999)}),
              std::find(blocks.begin(), blocks.end(), LaunchOrder::Key{8, block(xci[1].offset + 5)}));
    EXPECT_EQ(SharedOrder::write({{9, 0, 10}}, {{7, nsp}}), "");
    EXPECT_EQ(SharedOrder::write({}, {}), "");
}
TEST(SharedOrder, KeepsANoteSmall) {
    const SharedOrder::Found found{{7, {{"a", 4ULL << 30, 0}}}};
    std::vector<SharedOrder::Reading> reads;
    for (std::uint64_t i = 0; i < 20000; ++i)
        reads.push_back({7, (i * 7919 % 20000) * 200000, 4096});
    const auto text = SharedOrder::write(reads, found);
    EXPECT_LE(text.size(), SharedOrder::maximum_note);
    const auto order = SharedOrder::parse(text);
    ASSERT_TRUE(order);
    const auto blocks = SharedOrder::blocks(*order, found, 1 << 20, 100000);
    EXPECT_EQ(blocks.front(), (LaunchOrder::Key{7, 0}));
    for (const auto& r : reads)
        ASSERT_TRUE(std::find(blocks.begin(), blocks.end(), LaunchOrder::Key{7, r.offset >> 20}) != blocks.end());
}
TEST(SharedOrder, KnowsWhenAnOrderIsMissing) {
    const auto base = SharedOrder::parse(R"({"read_order":1,"unit":4,"files":[[["a",20]]],"order":[0,0,1]})"),
               updated = SharedOrder::parse(R"({"read_order":1,"unit":4,"files":[[["a",20]],[["u",8]]],"order":[0,0,1,1,0,1]})");
    ASSERT_TRUE(base && updated);
    const SharedOrder::Found game{{7, {{"a", 20, 0}}}}, both{{7, {{"a", 20, 0}}}, {8, {{"u", 8, 0}}}},
        newer{{7, {{"a", 20, 0}}}, {8, {{"v", 9, 0}}}};
    EXPECT_TRUE(SharedOrder::covers(*base, game, {7}));
    EXPECT_FALSE(SharedOrder::covers(*updated, game, {7}));
    EXPECT_FALSE(SharedOrder::covers(*base, both, {7, 8}));
    EXPECT_TRUE(SharedOrder::covers(*updated, both, {7, 8}));
    EXPECT_TRUE(SharedOrder::covers(*updated, both, {7})); // the update wasn't read this time
    EXPECT_FALSE(SharedOrder::covers(*updated, newer, {7, 8}));
}
