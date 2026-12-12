/**
 * @file interop.cpp
 * @brief Interoperability harness for TK4CPP::JWT asymmetric tokens, checked against Python cryptography.
 * @details
 * Two modes, driven by ctest together with `interop.py`:
 *  - `issue <dir>`: generates one key per algorithm (EdDSA, ES256, RS256, PS256), writes `<alg>.pub.pem`
 *    and a token `<alg>.jwt` signed with kid `cpp-<alg>`.
 *  - `verify <dir>`: reads `<alg>.pub.pem` and `<alg>.jwt` written by Python (kid `py-<alg>`), verifies each
 *    token, then checks that a copy with one altered signature character is refused.
 * The process exits 0 only when every check passes.
 */
#include <TK4CPP/JWT/Token.h>
#include <TK4CPP/Crypto/Signature.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace J = TK4CPP::JWT;
namespace C = TK4CPP::Crypto;

struct AlgSpec {
    const char* name;
    J::Algorithm alg;
    C::KeyType kt;
};

static const std::vector<AlgSpec> kAlgs = {
    {"EdDSA", J::Algorithm::EdDSA, C::KeyType::Ed25519},
    {"ES256", J::Algorithm::ES256, C::KeyType::EcP256},
    {"RS256", J::Algorithm::RS256, C::KeyType::Rsa},
    {"PS256", J::Algorithm::PS256, C::KeyType::Rsa},
};

static const std::string kIssuer = "interop-iss";
static const std::string kAudience = "interop-svc";

static std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

static void writeFile(const std::string& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
}

static int issue(const std::string& dir) {
    const auto now = std::chrono::time_point_cast<std::chrono::seconds>(std::chrono::system_clock::now());
    for (const auto& a : kAlgs) {
        const std::string kid = std::string("cpp-") + a.name;
        auto priv = C::generatePrivateKey(a.kt, 2048);
        if (!priv) { std::cerr << a.name << ": keygen " << priv.error().message << "\n"; return 1; }
        auto pub = priv->publicKey();
        if (!pub) { std::cerr << a.name << ": publicKey failed\n"; return 1; }
        auto pem = pub->toPem();
        if (!pem) { std::cerr << a.name << ": toPem failed\n"; return 1; }
        writeFile(dir + "/" + a.name + ".pub.pem", *pem);

        auto signer = J::Signer::create(kIssuer);
        if (!signer) { std::cerr << "Signer::create " << signer.error().message << "\n"; return 1; }
        auto added = signer->addKey(kid, *priv, a.alg);
        if (!added) { std::cerr << a.name << ": addKey " << added.error().message << "\n"; return 1; }

        J::Claims claims;
        claims.subject = "op-1";
        claims.audience = {kAudience};
        claims.roles = {"admin"};
        claims.tokenId = std::string("jti-cpp-") + a.name;
        auto token = signer->issue(claims, std::chrono::seconds{300}, now);
        if (!token) { std::cerr << a.name << ": issue " << token.error().message << "\n"; return 1; }
        writeFile(dir + "/" + a.name + ".jwt", *token);
        std::cout << "issued " << a.name << " kid=" << kid << "\n";
    }
    return 0;
}

static int verify(const std::string& dir) {
    const auto now = std::chrono::time_point_cast<std::chrono::seconds>(std::chrono::system_clock::now());
    int failures = 0;
    for (const auto& a : kAlgs) {
        const std::string kid = std::string("py-") + a.name;
        auto pub = C::loadPublicKeyPem(readFile(dir + "/" + a.name + ".pub.pem"));
        if (!pub) { std::cerr << a.name << ": loadPublicKeyPem " << pub.error().message << "\n"; ++failures; continue; }

        auto ver = J::Verifier::create(J::VerifierOptions{kIssuer, kAudience, std::chrono::seconds{30}});
        if (!ver) { std::cerr << "Verifier::create " << ver.error().message << "\n"; return 1; }
        auto added = ver->addKey(kid, *pub, a.alg);
        if (!added) { std::cerr << a.name << ": addKey " << added.error().message << "\n"; ++failures; continue; }

        const std::string token = readFile(dir + "/" + a.name + ".jwt");
        auto claims = ver->verify(token, now);
        if (!claims) {
            std::cout << "FAIL " << a.name << ": " << claims.error().message << "\n";
            ++failures;
            continue;
        }
        std::cout << "OK   " << a.name << " sub=" << claims->subject << " jti=" << claims->tokenId << "\n";

        // Negative control: flip one character of the signature; the token must be refused.
        std::string tampered = token;
        const auto dot = tampered.rfind('.');
        if (dot != std::string::npos && dot + 5 < tampered.size()) {
            tampered[dot + 5] = tampered[dot + 5] == 'A' ? 'B' : 'A';
        }
        auto refused = ver->verify(tampered, now);
        if (refused) {
            std::cout << "FAIL " << a.name << ": tampered token accepted\n";
            ++failures;
        } else {
            std::cout << "OK   " << a.name << " tampered token refused (" << refused.error().message << ")\n";
        }
    }
    return failures == 0 ? 0 : 1;
}

int main(int argc, char** argv) {
    if (argc != 3) { std::cerr << "usage: interop issue|verify <dir>\n"; return 2; }
    const std::string mode = argv[1];
    if (mode == "issue") return issue(argv[2]);
    if (mode == "verify") return verify(argv[2]);
    std::cerr << "unknown mode\n";
    return 2;
}
