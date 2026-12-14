#include <jni.h>
#include <romm/romm.h>
#include <vector>
#include <string>
#include <stdexcept>
#include <cstdint>
static romm_engine_t* engine=nullptr;
static void check(romm_result_t r) { if(r!=ROMM_OK) throw std::runtime_error(romm_result_string(r)); }
static void error(JNIEnv* e,const char* s) { e->ThrowNew(e->FindClass("java/lang/IllegalStateException"),s); }
static std::string str(JNIEnv* e,jbyteArray a) {
 if(!a) throw std::runtime_error("Missing input");
 std::string s(e->GetArrayLength(a),'\0');
 e->GetByteArrayRegion(a,0,s.size(),reinterpret_cast<jbyte*>(s.data()));
 if(s.find('\0')!=std::string::npos) throw std::runtime_error("Invalid string");
 return s;
}
static jbyteArray bytes(JNIEnv* e,const void* p,size_t n) {
 auto a=e->NewByteArray(n); if(a&&n)e->SetByteArrayRegion(a,0,n,static_cast<const jbyte*>(p)); return a;
}
#define JNI_FN(name) Java_org_romm_validator_Native_##name
extern "C" JNIEXPORT jstring JNICALL JNI_FN(init)(JNIEnv* e,jclass,jbyteArray root,jbyteArray trustedPem) {
 try { if(romm_abi_version()!=1)throw std::runtime_error("Unexpected ABI");
 auto pem=str(e,trustedPem);check(romm_android_set_ca_bundle(pem.data(),pem.size()));
 if(!engine)check(romm_engine_create(str(e,root).c_str(),nullptr,&engine));
 return e->NewStringUTF(romm_version_string()); }catch(const std::exception& x){error(e,x.what());return nullptr;}
}
extern "C" JNIEXPORT jbyteArray JNICALL JNI_FN(json)(JNIEnv* e,jclass,jint kind) {
 try { auto fn=kind==0?romm_engine_get_settings:kind==1?romm_engine_list_files:romm_engine_stats;
 for(int i=0;i<4;i++){size_t n=0;auto r=fn(engine,nullptr,0,&n);if(r!=12)check(r);
 if(n==0||n>128*1024*1024)throw std::runtime_error("Invalid JSON length");
 std::vector<char>b(n);r=fn(engine,b.data(),b.size(),&n);if(r==12)continue;check(r);
 if(n==0||n>b.size()||b[n-1]!=0)throw std::runtime_error("Invalid JSON");
 return bytes(e,b.data(),n-1);}throw std::runtime_error("JSON changed repeatedly");
 }catch(const std::exception& x){error(e,x.what());return nullptr;}
}
extern "C" JNIEXPORT void JNICALL JNI_FN(connect)(JNIEnv* e,jclass,jbyteArray s,jbyteArray u,jbyteArray p,jboolean allow,jint cache) {
 try{check(romm_engine_disconnect(engine));auto server=str(e,s);int status=-1;
 check(romm_engine_probe_protocol(server.c_str(),&status));
 if(status!=0 && !(status==1&&allow))throw std::runtime_error(("Protocol status "+std::to_string(status)).c_str());
 auto settings=std::string("{\"cache\":{\"max_size_mib\":")+std::to_string(cache)+",\"block_size_mib\":1}}";
 check(romm_engine_set_settings(engine,settings.c_str()));
 check(romm_engine_configure_session(engine,server.c_str(),str(e,u).c_str(),str(e,p).c_str(),allow));check(romm_engine_connect(engine,1));
 }catch(const std::exception& x){error(e,x.what());}
}
extern "C" JNIEXPORT void JNICALL JNI_FN(disconnect)(JNIEnv* e,jclass){try{check(romm_engine_disconnect(engine));}catch(const std::exception& x){error(e,x.what());}}
extern "C" JNIEXPORT jlong JNICALL JNI_FN(open)(JNIEnv* e,jclass,jlong id){try{romm_handle_t h=0;check(romm_engine_open_file(engine,id,&h));return h;}catch(const std::exception& x){error(e,x.what());return 0;}}
extern "C" JNIEXPORT jbyteArray JNICALL JNI_FN(read)(JNIEnv* e,jclass,jlong h,jlong off,jint len){
 try{if(off<0||len<0||len>1048576)throw std::runtime_error("Invalid read");
 std::vector<unsigned char>b(len);size_t n=0;check(romm_engine_read_at(engine,h,off,b.data(),b.size(),&n));if(n>b.size())throw std::runtime_error("Invalid byte count");return bytes(e,b.data(),n);
 }catch(const std::exception& x){error(e,x.what());return nullptr;}
}
extern "C" JNIEXPORT void JNICALL JNI_FN(close)(JNIEnv* e,jclass,jlong h){try{check(romm_engine_close_file(engine,h));}catch(const std::exception& x){error(e,x.what());}}
