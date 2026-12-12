"""@file interop.py
@brief Interoperability check for TK4CPP::JWT asymmetric tokens against Python cryptography.

Run by ctest with the interop harness TK4CPP_JWT_interop (see interop.cpp). Needs the `cryptography` package.

  python3 interop.py py-verify-cpp <dir>   verify the tokens C++ issued (<alg>.jwt + <alg>.pub.pem)
  python3 interop.py py-issue <dir>        issue tokens with cryptography (<alg>.jwt + <alg>.pub.pem, kid "py-<alg>")
"""
import base64, json, sys, time
from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, ed25519, padding, rsa
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature, encode_dss_signature

ISSUER, AUDIENCE = "interop-iss", "interop-svc"
ALGS = ["EdDSA", "ES256", "RS256", "PS256"]


def b64url_dec(s):
    return base64.urlsafe_b64decode(s + "=" * (-len(s) % 4))


def b64url_enc(b):
    return base64.urlsafe_b64encode(b).rstrip(b"=").decode()


def verify_sig(alg, pub, signing_input, sig):
    try:
        if alg == "EdDSA":
            pub.verify(sig, signing_input)
        elif alg == "ES256":
            if len(sig) != 64:
                return False
            r, s = int.from_bytes(sig[:32], "big"), int.from_bytes(sig[32:], "big")
            pub.verify(encode_dss_signature(r, s), signing_input, ec.ECDSA(hashes.SHA256()))
        elif alg == "RS256":
            pub.verify(sig, signing_input, padding.PKCS1v15(), hashes.SHA256())
        elif alg == "PS256":
            pub.verify(sig, signing_input,
                       padding.PSS(mgf=padding.MGF1(hashes.SHA256()), salt_length=32), hashes.SHA256())
        return True
    except InvalidSignature:
        return False


def py_verify_cpp(d):
    failures = 0
    for alg in ALGS:
        pem = open(f"{d}/{alg}.pub.pem", "rb").read()
        pub = serialization.load_pem_public_key(pem)
        token = open(f"{d}/{alg}.jwt", "r").read().strip()
        h, p, s = token.split(".")
        header = json.loads(b64url_dec(h))
        payload = json.loads(b64url_dec(p))
        ok = header.get("alg") == alg and verify_sig(alg, pub, f"{h}.{p}".encode(), b64url_dec(s))
        if ok and payload.get("iss") == ISSUER and AUDIENCE in payload.get("aud", []):
            print(f"OK   py verifies C++ {alg} (kid={header.get('kid')}, sub={payload.get('sub')})")
        else:
            print(f"FAIL py rejects C++ {alg}")
            failures += 1
            continue
        # Negative control: flip one signature byte; the signature must no longer verify.
        sig = bytearray(b64url_dec(s))
        sig[0] ^= 0x01
        if verify_sig(alg, pub, f"{h}.{p}".encode(), bytes(sig)):
            print(f"FAIL py accepts a tampered {alg} signature")
            failures += 1
        else:
            print(f"OK   py refuses a tampered {alg} signature")
    return 1 if failures else 0


def sign(alg, key, signing_input):
    if alg == "EdDSA":
        return key.sign(signing_input)
    if alg == "ES256":
        der = key.sign(signing_input, ec.ECDSA(hashes.SHA256()))
        r, s = decode_dss_signature(der)
        return r.to_bytes(32, "big") + s.to_bytes(32, "big")
    if alg == "RS256":
        return key.sign(signing_input, padding.PKCS1v15(), hashes.SHA256())
    if alg == "PS256":
        return key.sign(signing_input, padding.PSS(mgf=padding.MGF1(hashes.SHA256()), salt_length=32),
                        hashes.SHA256())


def py_issue(d):
    now = int(time.time())
    keys = {
        "EdDSA": ed25519.Ed25519PrivateKey.generate(),
        "ES256": ec.generate_private_key(ec.SECP256R1()),
        "RS256": rsa.generate_private_key(65537, 2048),
        "PS256": rsa.generate_private_key(65537, 2048),
    }
    for alg in ALGS:
        key = keys[alg]
        pub = key.public_key()
        open(f"{d}/{alg}.pub.pem", "wb").write(pub.public_bytes(
            serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo))
        header = {"alg": alg, "typ": "JWT", "kid": f"py-{alg}"}
        payload = {"iss": ISSUER, "sub": "op-2", "aud": [AUDIENCE], "jti": f"jti-py-{alg}",
                   "roles": ["admin"], "iat": now, "nbf": now, "exp": now + 300}
        h = b64url_enc(json.dumps(header, separators=(",", ":")).encode())
        p = b64url_enc(json.dumps(payload, separators=(",", ":")).encode())
        sig = sign(alg, key, f"{h}.{p}".encode())
        open(f"{d}/{alg}.jwt", "w").write(f"{h}.{p}.{b64url_enc(sig)}")
        print(f"issued py {alg}")
    return 0


if __name__ == "__main__":
    mode, d = sys.argv[1], sys.argv[2]
    sys.exit(py_verify_cpp(d) if mode == "py-verify-cpp" else py_issue(d))
