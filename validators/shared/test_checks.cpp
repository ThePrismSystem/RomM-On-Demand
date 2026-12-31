#include "validator_checks.h"
#include "hash/md5.h"
#include "hash/sha1.h"
#include <nlohmann/json.hpp>
#include <cassert>
#include <cstring>
#include <iostream>
#include <map>
#include <mutex>
#include <list>
using Json=nlohmann::json;
constexpr uint64_t block=1048576;
struct romm_engine {
    uint64_t size=3, id=1, hits=0, bytes=0, requests=0, evictions=0, cached=0;
    std::list<uint64_t> lru;
    std::mutex lock;
    bool corrupt=false, bad_catalog=false;
};
static romm_result_t output(const Json& value,char* b,size_t cap,size_t* n) {
    auto s=value.dump();*n=s.size()+1;
    if(cap<*n)return ROMM_ERROR_BUFFER_TOO_SMALL;
    std::memcpy(b,s.c_str(),*n);return ROMM_OK;
}
static Json item(romm_engine* e) {
    return {{"file_id",e->id},{"rom_id",e->id==1?Json(2):Json(nullptr)},
        {"category",e->id==1?"game":"firmware"},{"size_bytes",e->size},{"filename","fixture.bin"},
        {"md5_hash",e->size==3?"900150983cd24fb0d6963f7d28e17f72":""},
        {"sha1_hash",e->size==3?"a9993e364706816aba3e25717850c26c9cd0d89d":""}};
}
extern "C" romm_result_t romm_engine_list_content(romm_engine_t* e,char* b,size_t c,size_t* n) {
    auto a=Json::array({item(e)});if(e->bad_catalog)a.push_back(item(e));return output(a,b,c,n);
}
extern "C" romm_result_t romm_engine_list_files(romm_engine_t* e,char* b,size_t c,size_t* n) {
    return output(e->id==1?Json::array({item(e)}):Json::array(),b,c,n);
}
extern "C" romm_result_t romm_engine_get_settings(romm_engine_t*,char* b,size_t c,size_t* n) {
    return output(Json{{"cache",{{"max_size_mib",2},{"block_size_mib",1}}}},b,c,n);
}
extern "C" romm_result_t romm_engine_stats(romm_engine_t* e,char* b,size_t c,size_t* n) {
    std::lock_guard<std::mutex> lock(e->lock);
    return output(Json{{"cache",{{"cache_hits",e->hits},{"downloaded_bytes",e->bytes},{"http_requests",e->requests},{"pending_blocks",0},{"evictions",e->evictions},{"cached_bytes",e->cached}}}},b,c,n);
}
extern "C" romm_result_t romm_engine_open_file(romm_engine_t*,romm_file_id_t,romm_handle_t* h){*h=1;return ROMM_OK;}
extern "C" romm_result_t romm_engine_close_file(romm_engine_t*,romm_handle_t){return ROMM_OK;}
extern "C" const char* romm_result_string(romm_result_t){return "fixture error";}
extern "C" romm_result_t romm_engine_read_at(romm_engine_t* e,romm_handle_t,uint64_t off,void* b,size_t len,size_t* n) {
    std::lock_guard<std::mutex> lock(e->lock);
    *n=static_cast<size_t>(off>=e->size?0:std::min<uint64_t>(len,e->size-off));
    for(size_t i=0;i<*n;++i)static_cast<uint8_t*>(b)[i]=static_cast<uint8_t>("abc"[(off+i)%3] + (e->corrupt?1:0));
    if(*n)for(auto index=off/block;index<=(off+*n-1)/block;++index){
        auto it=std::find(e->lru.begin(),e->lru.end(),index);
        const auto size=std::min(block,e->size-index*block);
        if(it!=e->lru.end()){++e->hits;e->lru.erase(it);}
        else{
            ++e->requests;e->bytes+=size;
            while(e->cached+size>2*block){e->cached-=std::min(block,e->size-e->lru.front()*block);e->lru.pop_front();++e->evictions;}
            e->cached+=size;
        }
        e->lru.push_back(index);
    }
    return ROMM_OK;
}
struct Results {std::map<std::string,std::string> rows;};
static void receive(void* context,const char* name,const char* status,const char* detail) {
    static_cast<Results*>(context)->rows[name]=status;
    std::cout<<status<<": "<<name<<" — "<<detail<<"\n";
}
int main(){
    MD5 m;SHA1 s;m.add("a",1);m.add("bc",2);s.add("abc",3);
    assert(m.getHash()=="900150983cd24fb0d6963f7d28e17f72");
    assert(s.getHash()=="a9993e364706816aba3e25717850c26c9cd0d89d");
    romm_engine small;Results a;
    assert(validator_check_catalog(&small,receive,&a)==0);
    assert(a.rows["firmware"]=="SKIP");
    assert(validator_check_file(&small,1,receive,&a)==0);
    assert(a.rows["Complete RAM-cache replay"]=="PASS");
    small.corrupt=true;
    assert(validator_check_file(&small,1,receive,&a)!=0);
    assert(a.rows["md5_hash catalog checksum"]=="FAIL");
    romm_engine firmware;firmware.id=2;Results b;
    assert(validator_check_catalog(&firmware,receive,&b)==0);
    assert(b.rows["firmware"]=="PASS");
    assert(validator_check_file(&firmware,2,receive,&b)==0);
    firmware.bad_catalog=true;assert(validator_check_catalog(&firmware,receive,&b)!=0);
    romm_engine large;large.size=3*block+123;Results c;
    assert(validator_check_file(&large,1,receive,&c)==0);
    assert(c.rows["Progressive sequential and random reads"]=="PASS");
    assert(c.rows["Cache pressure and eviction"]=="PASS");
    std::cout<<"Shared validator regression checks passed\n";
}
