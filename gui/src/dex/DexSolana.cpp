// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
#include "DexSolana.h"

#include <QCryptographicHash>
#include <boost/multiprecision/cpp_int.hpp>
#include <boost/multiprecision/integer.hpp>
#include <vector>

namespace {
const char *Alphabet = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
using boost::multiprecision::cpp_int;

const cpp_int &prime() {
    static const cpp_int p = (cpp_int(1) << 255) - 19;
    return p;
}
// d = -121665/121666 mod p
const cpp_int &curveD() {
    static const cpp_int d = [] {
        const cpp_int &p = prime();
        const cpp_int base = 121666, exp = p - 2;
        const cpp_int inv = cpp_int(boost::multiprecision::powm(base, exp, p));
        return cpp_int((p - (cpp_int(121665) * inv) % p) % p);
    }();
    return d;
}
}

QByteArray DexSolana::decode(const QString &base58) {
    const QByteArray in = base58.toLatin1();
    if (in.isEmpty() || in.size() > 64) return {};
    std::vector<unsigned char> out;   // big-endian
    for (char c : in) {
        const char *at = strchr(Alphabet, c);
        if (!at || c == '\0') return {};
        unsigned carry = unsigned(at - Alphabet);
        for (auto it = out.rbegin(); it != out.rend(); ++it) {
            carry += 58u * *it;
            *it = (unsigned char)(carry & 0xff);
            carry >>= 8;
        }
        while (carry) { out.insert(out.begin(), (unsigned char)(carry & 0xff)); carry >>= 8; }
    }
    int zeros = 0;
    while (zeros < in.size() && in.at(zeros) == '1') ++zeros;
    QByteArray bytes(zeros, '\0');
    bytes.append(reinterpret_cast<const char *>(out.data()), int(out.size()));
    return bytes.size() == 32 ? bytes : QByteArray();
}

QString DexSolana::encode(const QByteArray &bytes) {
    std::vector<unsigned char> digits;   // base 58, little-endian
    for (unsigned char b : bytes) {
        unsigned carry = b;
        for (auto &d : digits) { carry += unsigned(d) << 8; d = (unsigned char)(carry % 58); carry /= 58; }
        while (carry) { digits.push_back((unsigned char)(carry % 58)); carry /= 58; }
    }
    QString out;
    for (int i = 0; i < bytes.size() && bytes.at(i) == '\0'; ++i) out.append('1');
    for (auto it = digits.rbegin(); it != digits.rend(); ++it) out.append(QChar(Alphabet[*it]));
    return out;
}

bool DexSolana::onCurve(const QByteArray &point32) {
    if (point32.size() != 32) return false;
    // y: little-endian, the top bit is x's sign; reduced mod p as curve25519-dalek does
    cpp_int y = 0;
    for (int i = 31; i >= 0; --i) y = (y << 8) | cpp_int(quint8(i == 31 ? (point32.at(i) & 0x7f) : point32.at(i)));
    const cpp_int &p = prime();
    y %= p;
    const cpp_int yy = (y * y) % p;
    const cpp_int u = (yy + p - 1) % p;
    const cpp_int v = (curveD() * yy + 1) % p;
    // x^2 = u/v: a point exactly when that is a square (0 included); v is never 0 (d is not a square)
    const cpp_int pMinus2 = p - 2, half = (p - 1) / 2;
    const cpp_int vInv = cpp_int(boost::multiprecision::powm(v, pMinus2, p));
    const cpp_int w = cpp_int(u * vInv) % p;
    if (w == 0) return true;
    const cpp_int legendre = cpp_int(boost::multiprecision::powm(w, half, p));
    return legendre == 1;
}

QString DexSolana::tokenAccount(const QString &owner, const QString &mint) {
    static const QByteArray tokenProgram = decode(QStringLiteral("TokenkegQfeZyiNwAJbNbGKPFXCWuBvf9Ss623VQ5DA"));
    static const QByteArray ataProgram = decode(QStringLiteral("ATokenGPvbdGVxr1b2hvZbsiqW5xWH25efTNsLJA8knL"));
    const QByteArray o = decode(owner), m = decode(mint);
    if (o.isEmpty() || m.isEmpty()) return {};
    for (int bump = 255; bump >= 0; --bump) {
        QCryptographicHash h(QCryptographicHash::Sha256);
        h.addData(o); h.addData(tokenProgram); h.addData(m);
        h.addData(QByteArray(1, char(bump)));
        h.addData(ataProgram); h.addData(QByteArrayLiteral("ProgramDerivedAddress"));
        const QByteArray candidate = h.result();
        if (!onCurve(candidate)) return encode(candidate);
    }
    return {};
}
