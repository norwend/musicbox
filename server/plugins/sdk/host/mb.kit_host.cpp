/* mb.kit_host.cpp — хост-зависимая часть mb.kit (реализация, OpenSSL).
 *
 * implementation unit модуля mb.kit: дополняет интерфейс `mb.kit.cppm`
 * функциями, которым нужен C-заголовок (здесь — OpenSSL). Заголовки живут
 * в GMF (`module;`), бизнес-код аддона их не видит (docs/specs/modules.md
 * MOD-2-2). Файл линкуется только в аддоны, которым нужен md5 (lastfm);
 * остальные примеры не тянут ни его, ни OpenSSL.
 *
 * `<string>`/`<string_view>`/`<stdexcept>` стоят в GMF ПЕРЕД OpenSSL
 * намеренно: openssl включает <openssl/e_os2.h> c открытым `extern "C" {`
 * и затем <stdlib.h>, поэтому libstdc++-заголовок, приди он первым из
 * openssl, попал бы в C-линковку и конфликтовал с модулем `std`
 * (GCC 16.2: «conflicting language linkage for imported declaration»).
 * Явный std-заголовок до openssl закрывает эту дверь (проверено).
 */
module;

#include <string>
#include <string_view>
#include <stdexcept>

#include <openssl/evp.h>

module mb.kit;

namespace Mb {

std::string kitMd5Hex(std::string_view input) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;

    EVP_MD_CTX* context = EVP_MD_CTX_new();
    if (context == nullptr) throw std::runtime_error("kitMd5Hex: cannot allocate EVP_MD_CTX");
    const bool ok = EVP_DigestInit_ex(context, EVP_md5(), nullptr) == 1 &&
                    EVP_DigestUpdate(context, input.data(), input.size()) == 1 &&
                    EVP_DigestFinal_ex(context, digest, &length) == 1;
    EVP_MD_CTX_free(context);
    if (!ok) throw std::runtime_error("kitMd5Hex: EVP md5 failed");

    static constexpr char HEX[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(static_cast<std::size_t>(length) * 2);
    for (unsigned i = 0; i < length; ++i) {
        hex.push_back(HEX[digest[i] >> 4]);
        hex.push_back(HEX[digest[i] & 0x0F]);
    }
    return hex;
}

}  // namespace Mb
