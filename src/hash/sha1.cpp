#include "nintool/hash.h"

#include <openssl/evp.h>

#include "nintool/common.h"

namespace nintool {

Sha1::Sha1() {
  EVP_MD_CTX* ctx = EVP_MD_CTX_new();
  if (ctx == nullptr || EVP_DigestInit_ex(ctx, EVP_sha1(), nullptr) != 1) {
    EVP_MD_CTX_free(ctx);
    fail("cannot initialise SHA1");
  }
  ctx_ = ctx;
}

Sha1::~Sha1() { EVP_MD_CTX_free(static_cast<EVP_MD_CTX*>(ctx_)); }

void Sha1::update(const void* data, size_t len) {
  if (EVP_DigestUpdate(static_cast<EVP_MD_CTX*>(ctx_), data, len) != 1) fail("SHA1 update failed");
}

std::array<uint8_t, 20> Sha1::value() {
  std::array<uint8_t, 20> out{};
  unsigned int len = 0;
  if (EVP_DigestFinal_ex(static_cast<EVP_MD_CTX*>(ctx_), out.data(), &len) != 1 || len != out.size()) {
    fail("SHA1 finalisation failed");
  }
  return out;
}

}  // namespace nintool
