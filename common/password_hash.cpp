#include "password_hash.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <array>
#include <random>

namespace impus {

namespace {

constexpr char kSchemePrefix[] = "sha256$";
constexpr size_t kSaltBytes = 16;

std::string ToHex(const unsigned char* data, size_t len) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(len * 2);
  for (size_t i = 0; i < len; ++i) {
    out.push_back(kHex[(data[i] >> 4) & 0x0F]);
    out.push_back(kHex[data[i] & 0x0F]);
  }
  return out;
}

std::string Sha256Hex(const std::string& salt_hex, const std::string& input) {
  std::string material;
  material.reserve(salt_hex.size() + 1 + input.size());
  material.append(salt_hex);
  material.push_back(':');
  material.append(input);

  std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
  unsigned int digest_len = 0;
  EVP_Digest(material.data(), material.size(),
             digest.data(), &digest_len, EVP_sha256(), nullptr);
  return ToHex(digest.data(), digest_len);
}

}  // namespace

std::string HashPassword(const std::string& input) {
  std::array<unsigned char, kSaltBytes> salt{};
  if (RAND_bytes(salt.data(), static_cast<int>(salt.size())) != 1) {
    std::random_device rd;
    for (size_t i = 0; i < salt.size(); ++i) {
      salt[i] = static_cast<unsigned char>(rd() & 0xFF);
    }
  }
  std::string salt_hex = ToHex(salt.data(), salt.size());
  std::string digest_hex = Sha256Hex(salt_hex, input);
  return std::string(kSchemePrefix) + salt_hex + "$" + digest_hex;
}

bool VerifyPassword(const std::string& input, const std::string& stored_hash) {
  const std::string prefix(kSchemePrefix);
  if (stored_hash.size() <= prefix.size() ||
      stored_hash.compare(0, prefix.size(), prefix) != 0) {
    if (input.size() != stored_hash.size()) {
      return false;
    }
    return CRYPTO_memcmp(input.data(), stored_hash.data(), input.size()) == 0;
  }

  size_t sep = stored_hash.find('$', prefix.size());
  if (sep == std::string::npos || sep == prefix.size() ||
      sep + 1 >= stored_hash.size()) {
    return false;
  }

  std::string salt_hex = stored_hash.substr(prefix.size(), sep - prefix.size());
  std::string expected_hex = stored_hash.substr(sep + 1);
  std::string actual_hex = Sha256Hex(salt_hex, input);

  if (actual_hex.size() != expected_hex.size()) {
    return false;
  }
  return CRYPTO_memcmp(actual_hex.data(), expected_hex.data(), actual_hex.size()) == 0;
}

}  // namespace impus
