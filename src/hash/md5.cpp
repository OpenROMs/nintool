#include "nintool/hash.h"

#include <openssl/evp.h>

#include "nintool/common.h"

namespace nintool {

Md5::Md5() {
  EVP_MD_CTX* ctx = EVP_MD_CTX_new();
  if (ctx == nullptr || EVP_DigestInit_ex(ctx, EVP_md5(), nullptr) != 1) {
    EVP_MD_CTX_free(ctx);
    fail("cannot initialise MD5");
  }
  ctx_ = ctx;
}

Md5::~Md5() { EVP_MD_CTX_free(static_cast<EVP_MD_CTX*>(ctx_)); }

void Md5::update(const void* data, size_t len) {
  if (EVP_DigestUpdate(static_cast<EVP_MD_CTX*>(ctx_), data, len) != 1) fail("MD5 update failed");
}

std::array<uint8_t, 16> Md5::value() {
  std::array<uint8_t, 16> out{};
  unsigned int len = 0;
  if (EVP_DigestFinal_ex(static_cast<EVP_MD_CTX*>(ctx_), out.data(), &len) != 1 || len != out.size()) {
    fail("MD5 finalisation failed");
  }
  return out;
}

}  // namespace nintool
