#pragma once

#include <string>

namespace impus {

// 使用 OpenSSL SHA-256 + 16 字节随机盐生成服务端密码哈希，格式：sha256$<salt_hex>$<digest_hex>。
// 即使前端已做一次摘要，服务端仍必须再次加随机盐哈希，防止数据库泄露后被彩虹表撞库。
std::string HashPassword(const std::string& input);

// 使用常量时间比较（CRYPTO_memcmp）校验输入密码是否匹配存储哈希，防止时序侧信道攻击。
bool VerifyPassword(const std::string& input, const std::string& stored_hash);

}  // namespace impus
