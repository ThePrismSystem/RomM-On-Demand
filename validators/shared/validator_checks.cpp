#include "validator_checks.h"
#include "hash/md5.h"
#include "hash/sha1.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <future>
#include <map>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
using Json = nlohmann::json;
using Bytes = std::vector<uint8_t>;
using U64 = uint64_t;
constexpr U64 mib = 1048576;
constexpr size_t chunk = 65536;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
void check(romm_result_t rc) { if (rc != ROMM_OK) throw std::runtime_error(romm_result_string(rc)); }

using Query = romm_result_t (*)(romm_engine_t*, char*, size_t, size_t*);
Json query(romm_engine_t* e, Query fn) {
    for (int attempt = 0; attempt < 4; ++attempt) {
        size_t n = 0;
        auto rc = fn(e, nullptr, 0, &n);
        if (rc != ROMM_ERROR_BUFFER_TOO_SMALL) check(rc);
        require(n > 0 && n <= 128*mib, "Invalid JSON length");
        std::vector<char> buf(n);
        rc = fn(e, buf.data(), buf.size(), &n);
        if (rc == ROMM_ERROR_BUFFER_TOO_SMALL) continue;
        check(rc);
        require(n > 0 && n <= buf.size() && buf[n-1] == 0, "Invalid JSON buffer");
        return Json::parse(buf.data(), buf.data()+n-1);
    }
    throw std::runtime_error("JSON changed repeatedly");
}

struct Report {
    validator_report_fn out;
    void* context;
    int failures = 0;
    void emit(const char* test, const char* status, const std::string& detail) {
        if (std::string(status) == "FAIL") ++failures;
        if (out) out(context, test, status, detail.c_str());
    }
    template<class Fn> void test(const char* name, Fn fn) {
        try { emit(name, "PASS", fn()); }
        catch (const std::exception& e) { emit(name, "FAIL", e.what()); }
    }
    void skip(const char* name, const std::string& why) { emit(name,"SKIP",why); }
};

std::string string_field(const Json& j, const char* key) {
    return j.contains(key) && j.at(key).is_string() ? j.at(key).get<std::string>() : "";
}
std::string category(const Json& j) {
    auto c = string_field(j,"category");
    return c.empty() ? "unclassified" : c;
}
std::string lower(std::string s) {
    for (auto& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}
U64 count(const Json& o,const char* key) { return o.at(key).get<U64>(); }
Json cache_stats(romm_engine_t* e) { return query(e,romm_engine_stats).at("cache"); }
Json settled_stats(romm_engine_t* e) {
    using Clock = std::chrono::steady_clock;
    const auto started = Clock::now();
    auto last_progress = started;
    auto previous = cache_stats(e);

    for (;;) {
        auto s = cache_stats(e);
        const auto now = Clock::now();

        if (!count(s,"pending_blocks")) return s;

        if (count(s,"downloaded_bytes") >
                count(previous,"downloaded_bytes") ||
            count(s,"pending_blocks") <
                count(previous,"pending_blocks")) {
            last_progress = now;
        }

        const bool stalled =
            now-last_progress >= std::chrono::seconds(30);
        const bool expired =
            now-started >= std::chrono::minutes(5);

        if (stalled || expired) {
            const auto elapsed =
                std::chrono::duration<double>(now-started).count();

            throw std::runtime_error(
                std::string(stalled ?
                    "Cache requests stalled" :
                    "Cache settling deadline exceeded") +
                " after " + std::to_string(elapsed) +
                " seconds; statistics: " + s.dump());
        }

        previous = s;
        std::this_thread::sleep_for(
            std::chrono::milliseconds(50));
    }
}

int catalog(romm_engine_t* e, Report& r) {
    auto all = query(e,romm_engine_list_content);
    auto legacy = query(e,romm_engine_list_files);
    std::map<std::string,size_t> categories;
    r.test("Unified catalog and legacy compatibility",[&]{
        require(all.is_array() && legacy.is_array(),"Catalog must be an array");
        std::set<U64> ids, rom_ids, legacy_ids;
        for (const auto& f : all) {
            auto id=count(f,"file_id");
            require(id != 0 && ids.insert(id).second,"Invalid or duplicate content ID");
            auto c=category(f);
            require(c=="game" || c=="update" || c=="dlc" || c=="firmware" || c=="unclassified",
                    "Unexpected content category");
            if (c=="firmware") {
                require(f.contains("rom_id") && f.at("rom_id").is_null(),"Firmware must not reference a ROM");
            } else {
                require(f.contains("rom_id") && f.at("rom_id").is_number_unsigned(),"ROM-backed content requires ROM ID");
                rom_ids.insert(id);
            }
            ++categories[c];
        }
        for (const auto& f : legacy) {
            auto id=count(f,"file_id");
            require(legacy_ids.insert(id).second,"Duplicate legacy file ID");
        }
        require(rom_ids==legacy_ids,"Legacy catalog does not match ROM-backed content");
        return std::to_string(all.size())+" accessible files; "+std::to_string(legacy.size())+" ROM-backed files";
    });
    for (auto c : {"game","update","dlc","firmware","unclassified"}) {
        const auto n=categories[c];
        if (n) r.emit(c,"PASS",std::to_string(n)+" files available");
        else r.skip(c,"No matching files on this server");
    }
    return r.failures ? 1 : 0;
}

struct OpenFile {
    romm_engine_t* engine;
    romm_handle_t handle{};
    OpenFile(romm_engine_t* e, romm_file_id_t id):engine(e) { check(romm_engine_open_file(e,id,&handle)); }
    ~OpenFile() { romm_engine_close_file(engine,handle); }
    Bytes read(U64 offset,size_t length) const {
        Bytes b(length); size_t n=0;
        check(romm_engine_read_at(engine,handle,offset,b.data(),length,&n));
        require(n<=length,"Read exceeded buffer");
        b.resize(n); return b;
    }
};
using Digests=std::pair<std::string,std::string>;
Digests digest_file(const OpenFile& f,U64 size) {
    MD5 md5; SHA1 sha1;
    for (U64 off=0;off<size;) {
        const auto n=static_cast<size_t>(std::min<U64>(chunk,size-off));
        auto b=f.read(off,n);
        require(b.size()==n,"Premature EOF");
        md5.add(b.data(),b.size()); sha1.add(b.data(),b.size());
        off+=n;
    }
    return {md5.getHash(),sha1.getHash()};
}

int file(romm_engine_t* e,romm_file_id_t id,Report& r) {
    const auto files=query(e,romm_engine_list_content);
    auto it=std::find_if(files.begin(),files.end(),[&](const Json& f){return count(f,"file_id")==id;});
    require(it!=files.end(),"Selected content no longer exists");
    const auto& meta=*it;
    const auto size=count(meta,"size_bytes");
    require(size>0,"Empty content file");
    auto settings=query(e,romm_engine_get_settings).at("cache");
    const U64 block_mib=count(settings,"block_size_mib"), capacity_mib=count(settings,"max_size_mib");
    require(block_mib>0 && capacity_mib>=block_mib && capacity_mib<=UINT64_MAX/mib,
            "Invalid cache configuration");
    const U64 block=block_mib*mib, capacity=capacity_mib*mib;
    const bool fits=size<=capacity;
    const auto started=std::chrono::steady_clock::now();
    const auto before=query(e,romm_engine_stats);
    r.emit("Selected content","INFO",string_field(meta,"filename")+" | "+category(meta)+" | "+
           std::to_string(size)+" bytes");
    r.emit("Automatic strategy","INFO",std::string(fits?"Complete RAM-cache verification":"Progressive streaming")+
           " | cache "+std::to_string(capacity_mib)+" MiB | block "+std::to_string(block_mib)+" MiB");
    {
        OpenFile f(e,id);
        r.test("EOF and short read",[&]{
            require(f.read(size-1,32).size()==1 && f.read(size,32).empty(),"Incorrect EOF");
            return "Final byte and EOF correct";
        });
        if (size>block+16) r.test("Cross-block read",[&]{
            auto whole=f.read(block-16,32), left=f.read(block-16,16), right=f.read(block,16);
            left.insert(left.end(),right.begin(),right.end());
            require(whole.size()==32 && whole==left,"Cross-block mismatch");
            return "32 bytes agree with separate reads";
        }); else r.skip("Cross-block read","File does not span a complete boundary sample");
        const auto sample=static_cast<size_t>(std::min<U64>(size,2048));
        r.test("Cache reuse",[&]{
            auto a=f.read(0,sample); auto s=settled_stats(e);
            auto b=f.read(0,sample); auto t=settled_stats(e);
            require(a.size()==sample && a==b,"Repeated reads differ");
            require(count(t,"cache_hits")>count(s,"cache_hits"),"Cache hits did not increase");
            require(count(t,"downloaded_bytes")==count(s,"downloaded_bytes"),"Repeated read transferred bytes");
            return "Identical bytes; no additional transfer";
        });
        r.test("Concurrent identical reads",[&]{
            std::vector<std::future<Bytes>> reads;
            for (int i=0;i<4;++i) reads.push_back(std::async(std::launch::async,[&]{return f.read(0,sample);}));
            auto first=reads.front().get();
            require(first.size()==sample,"Short concurrent read");
            for (size_t i=1;i<reads.size();++i) require(reads[i].get()==first,"Concurrent reads differ");
            return "Four concurrent readers returned identical bytes";
        });
        if (fits) {
            Digests first;
            bool complete=false;
            r.test("Complete cached read",[&]{
                first=digest_file(f,size); complete=true;
                return std::to_string(size)+" bytes; MD5 "+first.first+"; SHA1 "+first.second;
            });
            if (complete) {
                for (const auto& entry : {std::make_pair("md5_hash",first.first),std::make_pair("sha1_hash",first.second)}) {
                    auto name=std::string(entry.first)+" catalog checksum";
                    auto expected=lower(string_field(meta,entry.first));
                    if (expected.empty()) r.skip(name.c_str(),"No server checksum");
                    else r.test(name.c_str(),[&]{require(expected==entry.second,"Checksum mismatch");return entry.second;});
                }
                r.test("Complete RAM-cache replay",[&]{
                    const auto a=settled_stats(e);
                    const auto second=digest_file(f,size);
                    const auto b=settled_stats(e);
                    require(first==second,"Replay checksums differ");
                    require(count(b,"downloaded_bytes")==count(a,"downloaded_bytes") &&
                            count(b,"http_requests")==count(a,"http_requests"),"Replay required network requests");
                    return "Identical MD5 and SHA1; no new network requests";
                });
            } else r.skip("Complete RAM-cache replay","Initial complete read failed");
            r.skip("Cache pressure and eviction","Content fits the configured RAM cache");
        } else {
            r.test("Progressive sequential and random reads",[&]{
                for (U64 i=0;i<88;++i) {
                    const U64 off=i<64?std::min<U64>(size-1,i*2048):(i*104729ULL*2048)%size;
                    const size_t n=static_cast<size_t>(std::min<U64>(size-off,2048));
                    auto a=f.read(off,n);
                    require(a.size()==n && a==f.read(off,n),"Inconsistent streaming sample");
                    if (i==7) std::this_thread::sleep_for(std::chrono::milliseconds(600));
                }
                return "64 sequential and 24 deterministic random samples";
            });
            r.skip("Complete catalog checksum","File exceeds cache; bounded streaming test instead of full download");
            r.test("Cache pressure and eviction",[&]{
                const auto a=cache_stats(e);
                for (U64 off=0;off<size && off<=capacity;off+=block) {
                    require(f.read(off,1).size()==1,
                            "Short cache-pressure read");
                    const auto s=cache_stats(e);
                    require(count(s,"cached_bytes")<=capacity,
                            "RAM cache exceeded capacity");
                }
                const auto b=cache_stats(e);
                require(count(b,"cached_bytes")<=capacity,
                        "RAM cache exceeded capacity");
                if (count(b,"evictions")<=count(a,"evictions"))
                    throw std::runtime_error(
                        "No eviction under cache pressure; before: "+
                        a.dump()+"; after: "+b.dump());
                return std::to_string(count(b,"cached_bytes"))+
                    " cached bytes; "+
                    std::to_string(count(b,"evictions")-
                                   count(a,"evictions"))+
                    " additional evictions; "+
                    std::to_string(count(b,"pending_blocks"))+
                    " pending blocks";
            });
        }
        r.test("RAM cache capacity",[&]{
            require(count(cache_stats(e),"cached_bytes")<=capacity,"RAM cache exceeded capacity");
            return "Cache remains within configured limit";
        });
    }
    r.skip("Malformed ranges, remote mutation, cancellation","Covered by controlled engine fixtures, not a live content test");
    const auto elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
    r.emit("Statistics","INFO","Elapsed "+std::to_string(elapsed)+" seconds\nBefore: "+before.dump()+"\nAfter: "+query(e,romm_engine_stats).dump());
    return r.failures ? 1 : 0;
}
}

extern "C" int validator_check_catalog(romm_engine_t* e,validator_report_fn out,void* context) {
    Report r{out,context};
    try { return catalog(e,r); }
    catch (const std::exception& ex) { r.emit("Catalog","FAIL",ex.what()); return 1; }
}
extern "C" int validator_check_file(romm_engine_t* e,romm_file_id_t id,validator_report_fn out,void* context) {
    Report r{out,context};
    try { return file(e,id,r); }
    catch (const std::exception& ex) { r.emit("Validation","FAIL",ex.what()); return 1; }
}
