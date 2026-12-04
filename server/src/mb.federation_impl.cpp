/* mb.federation_impl.cpp — сборка ActivityPub-документов (JSON-LD). */
module;

#include <nlohmann/json.hpp>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/sha.h>

module mb.federation;

import std;
import mb.core;
import mb.net;

namespace {

using nlohmann::json;

std::string base64Of(const unsigned char* data, std::size_t len) {
    std::string out;
    out.resize(4 * ((len + 2) / 3) + 1);
    const int written = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(out.data()), data,
                                        static_cast<int>(len));
    if (written < 0) return {};
    out.resize(static_cast<std::size_t>(written));
    return out;
}

std::string base64Decode(const std::string& input) {
    std::string out;
    out.resize(input.size());
    const int written = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(out.data()),
                                        reinterpret_cast<const unsigned char*>(input.data()),
                                        static_cast<int>(input.size()));
    if (written < 0) return {};
    std::size_t len = static_cast<std::size_t>(written);
    if (!input.empty() && input.back() == '=') --len;
    if (input.size() >= 2 && input[input.size() - 2] == '=') --len;
    out.resize(std::min(len, out.size()));
    return out;
}

std::string pemFromBio(BIO* bio) {
    BUF_MEM* mem = nullptr;
    BIO_get_mem_ptr(bio, &mem);
    if (!mem) return {};
    return std::string(mem->data, mem->length);
}

std::string signingString(const std::string& method, const std::string& target,
                          const std::string& host, const std::string& date,
                          const std::string& digest) {
    std::string lower_method = method;
    for (auto& c : lower_method) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return "(request-target): " + lower_method + " " + target + "\nhost: " + host +
           "\ndate: " + date + "\ndigest: " + digest;
}

std::optional<std::string> paramValue(const std::string& header, const std::string& name) {
    const std::string key = name + "=\"";
    const auto pos = header.find(key);
    if (pos == std::string::npos) return std::nullopt;
    const auto start = pos + key.size();
    const auto end = header.find('"', start);
    if (end == std::string::npos) return std::nullopt;
    return header.substr(start, end - start);
}

std::string actorUrl(const Mb::FederationConfig& cfg) {
    return cfg.public_url + "/federation/actors/" + cfg.actor_name;
}

bool matchesActor(const Mb::FederationConfig& cfg, const std::string& resource) {
    // acct:me@music.example.test (и acct:me@host:port)
    const std::string acct = "acct:";
    if (resource.rfind(acct, 0) != 0) return false;
    const auto body = resource.substr(acct.size());
    const auto at = body.find('@');
    if (at == std::string::npos) return false;
    return body.substr(0, at) == cfg.actor_name && body.substr(at + 1) == cfg.instance_host;
}

}  // namespace

std::string Mb::webfinger(const FederationConfig& cfg, const std::string& resource) {
    if (!matchesActor(cfg, resource)) return {};

    json document;
    document["subject"] = "acct:" + cfg.actor_name + "@" + cfg.instance_host;
    document["aliases"] = json::array({actorUrl(cfg)});

    json self_link;
    self_link["rel"] = "self";
    self_link["type"] = "application/activity+json";
    self_link["href"] = actorUrl(cfg);

    json page_link;
    page_link["rel"] = "http://webfinger.net/rel/profile-page";
    page_link["type"] = "text/html";
    page_link["href"] = cfg.public_url + "/";

    document["links"] = json::array({self_link, page_link});
    return document.dump();
}

std::string Mb::actorDocument(const FederationConfig& cfg) {
    const std::string id = actorUrl(cfg);

    json document;
    document["@context"] =
        json::array({"https://www.w3.org/ns/activitystreams", "https://w3id.org/security/v1"});
    document["id"] = id;
    document["type"] = "Person";
    document["preferredUsername"] = cfg.actor_name;
    document["name"] = cfg.actor_name;
    document["inbox"] = id + "/inbox";
    document["outbox"] = id + "/outbox";
    document["followers"] = id + "/followers";
    document["following"] = id + "/following";
    document["endpoints"]["sharedInbox"] = cfg.public_url + "/federation/inbox";

    document["publicKey"]["id"] = id + "#main-key";
    document["publicKey"]["owner"] = id;
    document["publicKey"]["publicKeyPem"] = cfg.public_key_pem;
    return document.dump();
}

std::string Mb::nodeinfoDiscovery(const FederationConfig& cfg) {
    json link;
    link["rel"] = "http://nodeinfo.diaspora.software/ns/schema/2.1";
    link["href"] = cfg.public_url + "/nodeinfo/2.1";

    json document;
    document["links"] = json::array({link});
    return document.dump();
}

std::string Mb::nodeinfoDocument(const FederationConfig& cfg, int albums, int tracks) {
    json document;
    document["version"] = "2.1";
    document["software"]["name"] = "musicbox";
    document["software"]["version"] = Mb::version;
    document["protocols"] = json::array({"activitypub"});
    document["services"]["inbound"] = json::array();
    document["services"]["outbound"] = json::array();
    document["openRegistrations"] = false;
    document["usage"]["users"]["total"] = 1;
    document["usage"]["users"]["activeMonth"] = 1;
    document["usage"]["users"]["activeHalfyear"] = 1;
    document["usage"]["localPosts"] = tracks;
    document["usage"]["localComments"] = 0;
    document["metadata"]["instance"] = "personal";
    document["metadata"]["albums"] = albums;
    document["metadata"]["actor"] = cfg.actor_name;
    return document.dump();
}

std::string Mb::sha256Base64(const std::string& data) {
    unsigned char digest[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char*>(data.data()), data.size(), digest);
    return base64Of(digest, SHA256_DIGEST_LENGTH);
}

Mb::FederationIdentity Mb::loadOrCreateIdentity(const std::filesystem::path& dir) {
    FederationIdentity identity;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const auto private_path = dir / "key.pem";
    const auto public_path = dir / "pub.pem";

    const auto readFile = [](const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    if (std::filesystem::exists(private_path, ec) && std::filesystem::exists(public_path, ec)) {
        identity.private_pem = readFile(private_path);
        identity.public_pem = readFile(public_path);
        if (!identity.private_pem.empty() && !identity.public_pem.empty()) return identity;
    }

    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr);
    if (!ctx) throw std::runtime_error("EVP_PKEY_CTX_new_id failed");
    EVP_PKEY* key = nullptr;
    if (EVP_PKEY_keygen_init(ctx) <= 0 || EVP_PKEY_CTX_set_rsa_keygen_bits(ctx, 2048) <= 0 ||
        EVP_PKEY_keygen(ctx, &key) <= 0) {
        EVP_PKEY_CTX_free(ctx);
        throw std::runtime_error("RSA keygen failed");
    }
    BIO* bio = BIO_new(BIO_s_mem());
    PEM_write_bio_PrivateKey(bio, key, nullptr, nullptr, 0, nullptr, nullptr);
    identity.private_pem = pemFromBio(bio);
    BIO_free(bio);
    bio = BIO_new(BIO_s_mem());
    PEM_write_bio_PUBKEY(bio, key);
    identity.public_pem = pemFromBio(bio);
    BIO_free(bio);
    EVP_PKEY_free(key);
    EVP_PKEY_CTX_free(ctx);

    {
        std::ofstream out(private_path, std::ios::binary);
        out << identity.private_pem;
    }
    std::filesystem::permissions(private_path,
                                 std::filesystem::perms::owner_read |
                                     std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::replace);
    {
        std::ofstream out(public_path, std::ios::binary);
        out << identity.public_pem;
    }
    return identity;
}

Mb::SignedHeaders Mb::signRequest(const FederationIdentity& identity, const std::string& key_id,
                                  const std::string& method, const std::string& target,
                                  const std::string& host, const std::string& body) {
    const std::string digest = "SHA-256=" + sha256Base64(body);

    // HTTP-date (RFC 7231), как ожидают пиры.
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
    gmtime_r(&seconds, &tm_buf);
    std::array<char, 64> date_buf{};
    std::strftime(date_buf.data(), date_buf.size(), "%a, %d %b %Y %H:%M:%S GMT", &tm_buf);
    const std::string date = date_buf.data();

    const std::string to_sign = signingString(method, target, host, date, digest);

    BIO* bio = BIO_new_mem_buf(identity.private_pem.data(),
                               static_cast<int>(identity.private_pem.size()));
    EVP_PKEY* key = PEM_read_bio_PrivateKey(bio, nullptr, nullptr, nullptr);
    BIO_free(bio);
    if (!key) throw std::runtime_error("cannot parse private key");
    EVP_MD_CTX* md = EVP_MD_CTX_new();
    if (!md || EVP_DigestSignInit(md, nullptr, EVP_sha256(), nullptr, key) <= 0) {
        EVP_MD_CTX_free(md);
        EVP_PKEY_free(key);
        throw std::runtime_error("sign init failed");
    }
    std::size_t sig_len = 0;
    EVP_DigestSign(md, nullptr, &sig_len,
                   reinterpret_cast<const unsigned char*>(to_sign.data()), to_sign.size());
    std::vector<unsigned char> signature(sig_len);
    EVP_DigestSign(md, signature.data(), &sig_len,
                   reinterpret_cast<const unsigned char*>(to_sign.data()), to_sign.size());
    signature.resize(sig_len);
    EVP_MD_CTX_free(md);
    EVP_PKEY_free(key);

    SignedHeaders headers;
    headers.date = date;
    headers.digest = digest;
    headers.signature = "keyId=\"" + key_id +
                        "\",algorithm=\"rsa-sha256\",headers=\"(request-target) host date digest\"," +
                        "signature=\"" + base64Of(signature.data(), signature.size()) + "\"";
    return headers;
}

std::optional<std::string> Mb::signatureKeyId(const std::string& signature_header) {
    return paramValue(signature_header, "keyId");
}

Mb::SignatureCheck Mb::verifyRequest(const std::string& public_pem,
                                     const std::string& signature_header,
                                     const std::string& digest_header, const std::string& method,
                                     const std::string& target, const std::string& host,
                                     const std::string& date, const std::string& body) {
    SignatureCheck check;
    const auto key_id = paramValue(signature_header, "keyId");
    if (!key_id) {
        check.reason = "keyId missing";
        return check;
    }
    check.key_id = *key_id;

    // Целостность тела: Digest должен совпадать с sha256(body).
    if (digest_header != "SHA-256=" + sha256Base64(body)) {
        check.reason = "digest mismatch";
        return check;
    }
    const auto signature_b64 = paramValue(signature_header, "signature");
    if (!signature_b64) {
        check.reason = "signature missing";
        return check;
    }
    const std::string signature = base64Decode(*signature_b64);
    if (signature.empty()) {
        check.reason = "signature is not base64";
        return check;
    }

    const std::string to_verify = signingString(method, target, host, date, digest_header);

    BIO* bio = BIO_new_mem_buf(public_pem.data(), static_cast<int>(public_pem.size()));
    EVP_PKEY* key = PEM_read_bio_PUBKEY(bio, nullptr, nullptr, nullptr);
    BIO_free(bio);
    if (!key) {
        check.reason = "cannot parse public key";
        return check;
    }
    EVP_MD_CTX* md = EVP_MD_CTX_new();
    if (!md || EVP_DigestVerifyInit(md, nullptr, EVP_sha256(), nullptr, key) <= 0) {
        EVP_MD_CTX_free(md);
        EVP_PKEY_free(key);
        check.reason = "verify init failed";
        return check;
    }
    const int rc = EVP_DigestVerify(md,
                                    reinterpret_cast<const unsigned char*>(signature.data()),
                                    signature.size(),
                                    reinterpret_cast<const unsigned char*>(to_verify.data()),
                                    to_verify.size());
    EVP_MD_CTX_free(md);
    EVP_PKEY_free(key);
    check.valid = rc == 1;
    if (!check.valid) check.reason = "signature mismatch";
    return check;
}

namespace {

struct UrlParts {
    std::string host;
    std::string target;
};

UrlParts splitUrl(const std::string& url) {
    UrlParts parts;
    const auto scheme = url.find("://");
    std::string rest = scheme == std::string::npos ? url : url.substr(scheme + 3);
    const auto slash = rest.find('/');
    if (slash == std::string::npos) {
        parts.host = rest;
        parts.target = "/";
    } else {
        parts.host = rest.substr(0, slash);
        parts.target = rest.substr(slash);
    }
    return parts;
}

}  // namespace

bool Mb::deliverActivity(const FederationIdentity& identity, const std::string& key_id,
                         const std::string& inbox_url, const std::string& payload,
                         std::string* error) {
    const auto parts = splitUrl(inbox_url);
    try {
        const auto signed_headers =
            signRequest(identity, key_id, "POST", parts.target, parts.host, payload);
        const auto response = Mb::httpPost(
            inbox_url, payload,
            {{"Date", signed_headers.date}, {"Digest", signed_headers.digest},
             {"Signature", signed_headers.signature}});
        if (response.status >= 200 && response.status < 300) return true;
        if (error) *error = "inbox responded with status " + std::to_string(response.status);
    } catch (const std::exception& e) {
        if (error) *error = e.what();
    }
    return false;
}

bool Mb::isDateFresh(const std::string& http_date, int max_skew_seconds) {
    std::tm tm_buf{};
    if (::strptime(http_date.c_str(), "%a, %d %b %Y %H:%M:%S GMT", &tm_buf) == nullptr) return false;
    const std::time_t signed_at = ::timegm(&tm_buf);
    const std::time_t now = std::time(nullptr);
    const auto diff = now > signed_at ? now - signed_at : signed_at - now;
    return diff <= max_skew_seconds;
}
