/* mb.auth.cppm — авторизация владельца (AUTH): пароли, токены и сессии. */
export module mb.auth;

export import std;

export namespace Mb::Auth {

// AUTH-2: KDF для пароля владельца. argon2id при OpenSSL >= 3.2, иначе scrypt;
// force_scrypt — только для тестов (проверка scrypt-пути).
std::string hashPassword(const std::string& password, bool force_scrypt = false);

// Сверка пароля с сохранённой строкой (алгоритм — по префиксу, CRYPTO_memcmp).
bool verifyPassword(const std::string& password, const std::string& stored_hash);

// AUTH-2: политика нового пароля — 8..128 символов.
bool validNewPassword(const std::string& password);

}  // namespace Mb::Auth
