/* mb.auth_impl.cpp — KDF паролей владельца (AUTH-2). */
module;

#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/params.h>
#include <openssl/rand.h>

module mb.auth;

import std;

namespace {

constexpr std::size_t kSaltBytes = 16;
constexpr std::size_t kHashBytes = 32;
constexpr unsigned kArgonMemCost = 65536;  // KiB = 64 MiB
constexpr unsigned kArgonIterations = 3;
constexpr unsigned kArgonThreads = 1;
constexpr std::uint64_t kScryptN = 32768;
constexpr std::uint64_t kScryptR = 8;
constexpr std::uint64_t kScryptP = 1;

std::string errorString() {
    const unsigned long code = ERR_get_error();
    if (code == 0) return "openssl error";
    char buffer[256];
    ERR_error_string_n(code, buffer, sizeof buffer);
    return buffer;
}

std::string base64Encode(const std::vector<unsigned char>& data) {
    std::string out;
    out.resize(4 * ((data.size() + 2) / 3) + 1);
    const int written = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(out.data()),
                                        data.data(), static_cast<int>(data.size()));
    if (written < 0) throw std::runtime_error("base64 encode failed");
    out.resize(static_cast<std::size_t>(written));
    return out;
}

std::optional<std::vector<unsigned char>> base64Decode(std::string_view text) {
    if (text.size() % 4 != 0) return std::nullopt;
    std::vector<unsigned char> out(text.size());
    const int written = EVP_DecodeBlock(
        out.data(), reinterpret_cast<const unsigned char*>(text.data()),
        static_cast<int>(text.size()));
    if (written < 0) return std::nullopt;
    std::size_t size = static_cast<std::size_t>(written);
    if (!text.empty() && text.back() == '=') --size;
    if (text.size() >= 2 && text[text.size() - 2] == '=') --size;
    if (size > out.size()) return std::nullopt;
    out.resize(size);
    return out;
}

std::vector<unsigned char> randomBytes(std::size_t count) {
    std::vector<unsigned char> out(count);
    if (RAND_bytes(out.data(), static_cast<int>(count)) != 1) {
        throw std::runtime_error("RAND_bytes failed: " + errorString());
    }
    return out;
}

std::optional<std::uint64_t> parseUint(std::string_view text) {
    if (text.empty()) return std::nullopt;
    std::uint64_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return std::nullopt;
        const auto digit = static_cast<std::uint64_t>(c - '0');
        if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10) return std::nullopt;
        value = value * 10 + digit;
    }
    return value;
}

// Разбор "k=v,k=v" из строки хэша.
std::optional<std::uint64_t> hashParameter(const std::string& params, std::string_view key) {
    std::size_t pos = 0;
    while (pos <= params.size()) {
        const auto comma = params.find(',', pos);
        const auto end = comma == std::string::npos ? params.size() : comma;
        const auto part = std::string_view(params).substr(pos, end - pos);
        const auto eq = part.find('=');
        if (eq != std::string_view::npos && part.substr(0, eq) == key) {
            return parseUint(part.substr(eq + 1));
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return std::nullopt;
}

bool argon2Available() {
#if OPENSSL_VERSION_NUMBER >= 0x30200000L
    static const bool available = [] {
        EVP_KDF* kdf = EVP_KDF_fetch(nullptr, "ARGON2ID", nullptr);
        if (!kdf) return false;
        EVP_KDF_free(kdf);
        return true;
    }();
    return available;
#else
    return false;
#endif
}

std::vector<unsigned char> deriveArgon2id(const std::string& password,
                                          const std::vector<unsigned char>& salt,
                                          unsigned memcost, unsigned iterations,
                                          unsigned parallelism) {
#if OPENSSL_VERSION_NUMBER >= 0x30200000L
    EVP_KDF* kdf = EVP_KDF_fetch(nullptr, "ARGON2ID", nullptr);
    if (!kdf) throw std::runtime_error("argonkdf: " + errorString());
    EVP_KDF_CTX* ctx = EVP_KDF_CTX_new(kdf);
    EVP_KDF_free(kdf);
    if (!ctx) throw std::runtime_error("argon2id ctx: " + errorString());

    std::vector<unsigned char> out(kHashBytes);
    std::size_t out_len = out.size();
    unsigned iter = iterations;
    unsigned mem = memcost;
    unsigned threads = parallelism;
    unsigned lanes = parallelism;
    OSSL_PARAM params[8];
    int n = 0;
    params[n++] = OSSL_PARAM_construct_octet_string(
        OSSL_KDF_PARAM_PASSWORD, const_cast<char*>(password.data()), password.size());
    params[n++] = OSSL_PARAM_construct_octet_string(
        OSSL_KDF_PARAM_SALT, const_cast<unsigned char*>(salt.data()), salt.size());
    params[n++] = OSSL_PARAM_construct_uint(OSSL_KDF_PARAM_ITER, &iter);
    params[n++] = OSSL_PARAM_construct_uint(OSSL_KDF_PARAM_ARGON2_MEMCOST, &mem);
    params[n++] = OSSL_PARAM_construct_uint(OSSL_KDF_PARAM_THREADS, &threads);
    params[n++] = OSSL_PARAM_construct_uint(OSSL_KDF_PARAM_ARGON2_LANES, &lanes);
    params[n++] = OSSL_PARAM_construct_size_t(OSSL_KDF_PARAM_SIZE, &out_len);
    params[n] = OSSL_PARAM_construct_end();
    const int rc = EVP_KDF_derive(ctx, out.data(), out.size(), params);
    EVP_KDF_CTX_free(ctx);
    if (rc <= 0) throw std::runtime_error("argon2id derive: " + errorString());
    return out;
#else
    (void)password;
    (void)salt;
    (void)memcost;
    (void)iterations;
    (void)parallelism;
    throw std::runtime_error("argon2id unavailable");
#endif
}

std::vector<unsigned char> deriveScrypt(const std::string& password,
                                        const std::vector<unsigned char>& salt,
                                        std::uint64_t N, std::uint64_t r, std::uint64_t p) {
    std::vector<unsigned char> out(kHashBytes);
    // maxmem должен покрывать 128*N*r байт (плюс запас); фиксированный предел
    // OpenSSL (32 MiB) для N=32768,r=8 недостаточен.
    const std::uint64_t maxmem = 128ULL * N * r + 1024ULL * 1024;
    if (EVP_PBE_scrypt(password.data(), password.size(), salt.data(), salt.size(), N, r, p,
                       maxmem, out.data(), out.size()) != 1) {
        throw std::runtime_error("scrypt derive: " + errorString());
    }
    return out;
}

struct ParsedHash {
    std::string algorithm;
    std::string params;
    std::vector<unsigned char> salt;
    std::vector<unsigned char> hash;
};

std::optional<ParsedHash> parseStoredHash(const std::string& stored) {
    std::array<std::string_view, 4> parts;
    std::size_t start = 0;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto dollar = stored.find('$', start);
        if (i + 1 == parts.size()) {
            if (dollar != std::string::npos) return std::nullopt;
            parts[i] = std::string_view(stored).substr(start);
        } else {
            if (dollar == std::string::npos) return std::nullopt;
            parts[i] = std::string_view(stored).substr(start, dollar - start);
            start = dollar + 1;
        }
        if (parts[i].empty()) return std::nullopt;
    }
    ParsedHash parsed;
    parsed.algorithm = std::string(parts[0]);
    parsed.params = std::string(parts[1]);
    const auto salt = base64Decode(parts[2]);
    const auto hash = base64Decode(parts[3]);
    if (!salt || !hash) return std::nullopt;
    parsed.salt = *salt;
    parsed.hash = *hash;
    return parsed;
}

}  // namespace

namespace Mb::Auth {

std::string hashPassword(const std::string& password, bool force_scrypt) {
    const auto salt = randomBytes(kSaltBytes);
    if (!force_scrypt && argon2Available()) {
        const auto hash = deriveArgon2id(password, salt, kArgonMemCost, kArgonIterations,
                                         kArgonThreads);
        return "argon2id$m=" + std::to_string(kArgonMemCost) +
               ",t=" + std::to_string(kArgonIterations) +
               ",p=" + std::to_string(kArgonThreads) + "$" + base64Encode(salt) + "$" +
               base64Encode(hash);
    }
    const auto hash = deriveScrypt(password, salt, kScryptN, kScryptR, kScryptP);
    return "scrypt$N=" + std::to_string(kScryptN) + ",r=" + std::to_string(kScryptR) +
           ",p=" + std::to_string(kScryptP) + "$" + base64Encode(salt) + "$" +
           base64Encode(hash);
}

bool verifyPassword(const std::string& password, const std::string& stored_hash) {
    const auto parsed = parseStoredHash(stored_hash);
    if (!parsed) return false;
    std::vector<unsigned char> computed;
    try {
        if (parsed->algorithm == "argon2id") {
            const auto memcost = hashParameter(parsed->params, "m");
            const auto iterations = hashParameter(parsed->params, "t");
            const auto parallelism = hashParameter(parsed->params, "p");
            if (!memcost || !iterations || !parallelism || *memcost == 0 || *iterations == 0 ||
                *parallelism == 0 || *memcost > std::numeric_limits<unsigned>::max() ||
                *iterations > std::numeric_limits<unsigned>::max() ||
                *parallelism > std::numeric_limits<unsigned>::max()) {
                return false;
            }
            if (!argon2Available()) return false;
            computed = deriveArgon2id(password, parsed->salt,
                                      static_cast<unsigned>(*memcost),
                                      static_cast<unsigned>(*iterations),
                                      static_cast<unsigned>(*parallelism));
        } else if (parsed->algorithm == "scrypt") {
            const auto N = hashParameter(parsed->params, "N");
            const auto r = hashParameter(parsed->params, "r");
            const auto p = hashParameter(parsed->params, "p");
            if (!N || !r || !p || *N == 0) return false;
            computed = deriveScrypt(password, parsed->salt, *N, *r, *p);
        } else {
            return false;
        }
    } catch (const std::exception&) {
        return false;
    }
    if (computed.size() != parsed->hash.size()) return false;
    return CRYPTO_memcmp(computed.data(), parsed->hash.data(), computed.size()) == 0;
}

bool validNewPassword(const std::string& password) {
    std::size_t count = 0;
    for (const unsigned char byte : password) {
        if ((byte & 0xC0) != 0x80) ++count;
    }
    return count >= 8 && count <= 128;
}

}  // namespace Mb::Auth
