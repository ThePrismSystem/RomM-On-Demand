#pragma once
#include <cstddef>
#include <stdexcept>
#include <string>
#ifdef ROMM_CRYPTO_MBEDTLS
#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>
#else
#include <openssl/crypto.h>
#include <openssl/rand.h>
#endif

namespace romm::crypto {
inline void cleanse(void* p, std::size_t n) noexcept {
#ifdef ROMM_CRYPTO_MBEDTLS
    mbedtls_platform_zeroize(p,n);
#else
    OPENSSL_cleanse(p,n);
#endif
}
inline bool random(void* p, std::size_t n) {
#ifdef ROMM_CRYPTO_MBEDTLS
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    const unsigned char personalization[] = "RomM-On-Demand";
    int rc = mbedtls_ctr_drbg_seed(&drbg,mbedtls_entropy_func,&entropy,
                                    personalization,sizeof(personalization)-1);
    auto* out=static_cast<unsigned char*>(p);
    while(rc==0 && n) {
        const auto count=n>256?std::size_t(256):n;
        rc=mbedtls_ctr_drbg_random(&drbg,out,count);
        out+=count; n-=count;
    }
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&entropy);
    return rc==0;
#else
    return RAND_bytes(static_cast<unsigned char*>(p),static_cast<int>(n))==1;
#endif
}
#ifdef ROMM_CRYPTO_MBEDTLS
class Gcm {
    mbedtls_gcm_context ctx;
public:
    explicit Gcm(const std::string& key) {
        mbedtls_gcm_init(&ctx);
        if(mbedtls_gcm_setkey(&ctx,MBEDTLS_CIPHER_ID_AES,
            reinterpret_cast<const unsigned char*>(key.data()),256)!=0) {
            mbedtls_gcm_free(&ctx);
            throw std::runtime_error("AES-GCM initialization failed");
        }
    }
    Gcm(const Gcm&)=delete;
    ~Gcm(){mbedtls_gcm_free(&ctx);}
    void encrypt(const std::string& plain,const std::string& nonce,
                 const char* aad,std::size_t aad_size,std::string& cipher,
                 unsigned char* tag,std::size_t tag_size) {
        if(mbedtls_gcm_crypt_and_tag(&ctx,MBEDTLS_GCM_ENCRYPT,plain.size(),
            reinterpret_cast<const unsigned char*>(nonce.data()),nonce.size(),
            reinterpret_cast<const unsigned char*>(aad),aad_size,
            reinterpret_cast<const unsigned char*>(plain.data()),
            reinterpret_cast<unsigned char*>(cipher.data()),tag_size,tag)!=0)
            throw std::runtime_error("Credential encryption failed");
    }
    void decrypt(const char* cipher,std::size_t length,const char* nonce,
                 std::size_t nonce_size,const char* aad,std::size_t aad_size,
                 const unsigned char* tag,std::size_t tag_size,std::string& plain) {
        if(mbedtls_gcm_auth_decrypt(&ctx,length,
            reinterpret_cast<const unsigned char*>(nonce),nonce_size,
            reinterpret_cast<const unsigned char*>(aad),aad_size,tag,tag_size,
            reinterpret_cast<const unsigned char*>(cipher),
            reinterpret_cast<unsigned char*>(plain.data()))!=0)
            throw std::runtime_error("Credential vault authentication failed");
    }
};
class Md5 {
    mbedtls_md_context_t ctx;
public:
    Md5() {
        mbedtls_md_init(&ctx);
        auto* info=mbedtls_md_info_from_type(MBEDTLS_MD_MD5);
        if(!info || mbedtls_md_setup(&ctx,info,0)!=0 || mbedtls_md_starts(&ctx)!=0){
            mbedtls_md_free(&ctx);
            throw std::runtime_error("MD5 initialization failed");
        }
    }
    Md5(const Md5&)=delete;
    ~Md5(){mbedtls_md_free(&ctx);}
    bool update(const void* p,std::size_t n){
        return mbedtls_md_update(&ctx,static_cast<const unsigned char*>(p),n)==0;
    }
    bool finish(unsigned char* p){return mbedtls_md_finish(&ctx,p)==0;}
};
#endif
}
