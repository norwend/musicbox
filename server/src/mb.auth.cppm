/* mb.auth.cppm — авторизация владельца (AUTH): пароли, токены и сессии. */
export module mb.auth;

export import std;
import mb.core;
import mb.db;

export namespace Mb::Auth {

// AUTH-2: KDF для пароля владельца. argon2id при OpenSSL >= 3.2, иначе scrypt;
// force_scrypt — только для тестов (проверка scrypt-пути).
std::string hashPassword(const std::string& password, bool force_scrypt = false);

// Сверка пароля с сохранённой строкой (алгоритм — по префиксу, CRYPTO_memcmp).
bool verifyPassword(const std::string& password, const std::string& stored_hash);

// AUTH-2: политика нового пароля — 8..128 символов.
bool validNewPassword(const std::string& password);

// AUTH-3: токен сессии — 32 случайных байта base64url без '='; в БД — SHA-256 hex.
std::string generateToken();
std::string tokenHash(const std::string& token);
std::int64_t nowUnix();
std::int64_t sessionExpiresAt(std::int64_t now);

enum class TokenStatus {
    ok,
    missing_token,
    invalid_token,
    session_expired,
};

struct AuthResult {
    TokenStatus status{TokenStatus::missing_token};
    bool bootstrap{false};
    std::string token;
    std::optional<std::int64_t> user_id;
};

// Разбор Authorization: "Bearer <token>"; nullopt — нет/битый заголовок.
std::optional<std::string> bearerToken(std::string_view authorization_header);

// AUTH-3: единая проверка Bearer. Порядок: bootstrap (constant-time), затем
// сессия с revoked=0 и expires_at > now.
AuthResult authenticate(const Mb::Config& cfg, Mb::Db& db,
                        std::string_view authorization_header);
AuthResult authenticateToken(const Mb::Config& cfg, Mb::Db& db, std::string_view token);

}  // namespace Mb::Auth
