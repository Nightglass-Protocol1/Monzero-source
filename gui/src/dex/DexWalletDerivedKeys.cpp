// Copyright (c) 2026, The Monzero Project
// Distributed under the BSD 3-Clause license.
#include "DexWalletDerivedKeys.h"
#include <sodium.h>
#include <cctype>
#include <cstring>

namespace {
bool hmac(const char *tag,const unsigned char *msg,size_t length,unsigned char out[crypto_auth_hmacsha512_BYTES]) {
    crypto_auth_hmacsha512_state state;
    if (crypto_auth_hmacsha512_init(&state,reinterpret_cast<const unsigned char*>(tag),std::strlen(tag))!=0) return false;
    crypto_auth_hmacsha512_update(&state,msg,length);
    crypto_auth_hmacsha512_final(&state,out);
    sodium_memzero(&state,sizeof state);
    return true;
}
QByteArray hex(const unsigned char *bytes,size_t length) {
    return QByteArray(reinterpret_cast<const char*>(bytes),int(length)).toHex();
}
// 0 < k < n, n = the secp256k1 group order (big endian)
bool validSecp256k1(const unsigned char k[32]) {
    static const unsigned char n[32]={0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xfe,
                                      0xba,0xae,0xdc,0xe6,0xaf,0x48,0xa0,0x3b,0xbf,0xd2,0x5e,0x8c,0xd0,0x36,0x41,0x41};
    bool zero=true;
    for (int i=0;i<32;++i) if (k[i]) {zero=false;break;}
    if (zero) return false;
    for (int i=0;i<32;++i) {
        if (k[i]<n[i]) return true;
        if (k[i]>n[i]) return false;
    }
    return false;   // equal to n
}
}

DexWalletDerivedKeys::Keys DexWalletDerivedKeys::derive(const QString &spendKeyHex) {
    Keys keys;
    if (sodium_init()<0) return keys;
    const auto text=spendKeyHex.trimmed().toLatin1();
    if (text.size()!=64) return keys;
    for (char c:text) if (!std::isxdigit(static_cast<unsigned char>(c))) return keys;
    QByteArray spend=QByteArray::fromHex(text);
    bool zero=true;
    for (char c:spend) if (c) {zero=false;break;}
    if (zero) {sodium_memzero(spend.data(),size_t(spend.size()));return keys;}
    const auto *s=reinterpret_cast<const unsigned char*>(spend.constData());
    unsigned char out[crypto_auth_hmacsha512_BYTES];
    bool ok=hmac(SwapSeedTag,s,32,out);
    if (ok) keys.swapSeedHex=hex(out,32);
    // EVM key: the first counter that gives a valid scalar (counter 0 = no byte appended)
    unsigned char msg[33];std::memcpy(msg,s,32);
    for (int counter=0;ok && counter<256;++counter) {
        msg[32]=static_cast<unsigned char>(counter);
        ok=hmac(EvmKeyTag,msg,counter==0 ? 32 : 33,out);
        if (ok && validSecp256k1(out)) {keys.evmKeyHex=hex(out,32);break;}
    }
    sodium_memzero(msg,sizeof msg);
    if (ok && hmac(XmzTradingTag,s,32,out)) {
        unsigned char scalar[crypto_core_ed25519_SCALARBYTES];
        crypto_core_ed25519_scalar_reduce(scalar,out);
        bool scalarZero=true;
        for (unsigned char b:scalar) if (b) {scalarZero=false;break;}
        if (!scalarZero) keys.xmzTradingSpendKeyHex=hex(scalar,sizeof scalar);
        sodium_memzero(scalar,sizeof scalar);
    }
    sodium_memzero(out,sizeof out);
    sodium_memzero(spend.data(),size_t(spend.size()));
    keys.ok=keys.swapSeedHex.size()==64 && keys.evmKeyHex.size()==64 && keys.xmzTradingSpendKeyHex.size()==64;
    if (!keys.ok) wipe(keys);
    return keys;
}

void DexWalletDerivedKeys::wipe(Keys &keys) {
    for (auto *b:{&keys.swapSeedHex,&keys.evmKeyHex,&keys.xmzTradingSpendKeyHex}) {
        if (!b->isEmpty()) sodium_memzero(b->data(),size_t(b->size()));
        b->clear();
    }
    keys.ok=false;
}
