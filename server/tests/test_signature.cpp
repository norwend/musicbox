// mb-signature-tests: офлайн-проверка HTTP Signatures (RSA-2048, round-trip и тамперинг).
import std;
import mb.federation;

int main() {
    int failures = 0;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) {
            std::cerr << "FAIL: " << what << '\n';
            ++failures;
        }
    };

    const auto dir = std::filesystem::temp_directory_path() / "musicbox-signature-test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    const auto identity = Mb::loadOrCreateIdentity(dir);
    check(identity.private_pem.find("BEGIN PRIVATE KEY") != std::string::npos, "private key pem");
    check(identity.public_pem.find("BEGIN PUBLIC KEY") != std::string::npos, "public key pem");

    const std::string body = R"({"id":"https://remote.example/a/1","type":"Follow"})";
    const std::string key_id = "https://music.example.test/federation/actors/me#main-key";
    const auto signed_headers = Mb::signRequest(identity, key_id, "POST", "/federation/inbox",
                                                "music.example.test", body);
    check(!signed_headers.date.empty(), "http date");
    check(signed_headers.digest.rfind("SHA-256=", 0) == 0, "digest header");

    const auto good = Mb::verifyRequest(identity.public_pem, signed_headers.signature,
                                        signed_headers.digest, "POST", "/federation/inbox",
                                        "music.example.test", signed_headers.date, body);
    check(good.valid, "valid signature accepted");
    check(good.key_id == key_id, "key id extracted");

    const auto tampered = Mb::verifyRequest(identity.public_pem, signed_headers.signature,
                                            signed_headers.digest, "POST", "/federation/inbox",
                                            "music.example.test", signed_headers.date,
                                            body + " ");
    check(!tampered.valid, "tampered body rejected");

    const auto wrong_target = Mb::verifyRequest(identity.public_pem, signed_headers.signature,
                                                signed_headers.digest, "POST", "/federation/other",
                                                "music.example.test", signed_headers.date, body);
    check(!wrong_target.valid, "wrong target rejected");

    check(!Mb::signatureKeyId("no-params").has_value(), "missing keyId");

    const std::time_t now = std::time(nullptr);
    const std::tm* tm_ptr = std::gmtime(&now);
    std::array<char, 64> date_buf{};
    if (tm_ptr) {
        std::strftime(date_buf.data(), date_buf.size(), "%a, %d %b %Y %H:%M:%S GMT", tm_ptr);
    }
    check(Mb::isDateFresh(date_buf.data()), "fresh date accepted");
    check(!Mb::isDateFresh("Thu, 01 Jan 1970 00:00:00 GMT"), "stale date rejected");
    check(!Mb::isDateFresh("not a date"), "malformed date rejected");

    if (failures == 0) {
        std::cout << "mb-signature-tests: OK\n";
        std::filesystem::remove_all(dir, ec);
        return 0;
    }
    std::cerr << "mb-signature-tests: " << failures << " failure(s)\n";
    return 1;
}
