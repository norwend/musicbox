// mb-sign-helper: подписывает запрос локальным ключом и печатает заголовки (для E2E).
// usage: mb-sign-helper <identity_dir> <key_id> <method> <target> <host>  (body — stdin)
import std;
import mb.federation;

int main(int argc, char** argv) {
    if (argc < 6) {
        std::cerr << "usage: mb-sign-helper <dir> <key_id> <method> <target> <host>\n";
        return 2;
    }
    const auto identity = Mb::loadOrCreateIdentity(argv[1]);
    const std::string body((std::istreambuf_iterator<char>(std::cin)),
                           std::istreambuf_iterator<char>());
    const auto signed_headers =
        Mb::signRequest(identity, argv[2], argv[3], argv[4], argv[5], body);
    std::cout << "Date: " << signed_headers.date << "\n"
              << "Digest: " << signed_headers.digest << "\n"
              << "Signature: " << signed_headers.signature << "\n";
    return 0;
}
