#pragma once
#include <QByteArray>
#include <QtEndian>
namespace AutopilotWire {
inline quint32 crc32(const QByteArray &data) {
    quint32 c=0xffffffff;
    for (unsigned char b : data) { c^=b; for(int i=0;i<8;++i) c=(c>>1)^((c&1)?0xedb88320:0); }
    return ~c;
}
inline void put16(QByteArray &b,quint16 v) { b.append(char(v)); b.append(char(v>>8)); }
inline void put32(QByteArray &b,quint32 v) { for(int i=0;i<4;++i) b.append(char(v>>(8*i))); }
inline quint16 get16(const QByteArray &b,int at) { return qFromLittleEndian<quint16>(b.constData()+at); }
inline quint32 get32(const QByteArray &b,int at) { return qFromLittleEndian<quint32>(b.constData()+at); }
inline QByteArray encode(const QByteArray &raw) {
    QByteArray out(1,0); int at=0; unsigned code=1;
    for (unsigned char b : raw) {
        if(!b) { out[at]=char(code); at=out.size(); out.append(char(0)); code=1; }
        else { out.append(char(b)); if(++code==255) { out[at]=char(255); at=out.size(); out.append(char(0)); code=1; } }
    }
    out[at]=char(code); out.append(char(0)); return out;
}
inline QByteArray decode(const QByteArray &encoded) {
    QByteArray out; int pos=0;
    while(pos<encoded.size()) {
        unsigned code=quint8(encoded[pos++]);
        if(!code || pos+int(code)-1>encoded.size()) return {};
        for(unsigned i=1;i<code;++i) out.append(encoded[pos++]);
        if(code!=255 && pos<encoded.size()) out.append(char(0));
    }
    return out;
}
inline QByteArray frame(quint8 type,quint32 session,quint32 seq,const QByteArray &payload,quint32 stamp=0) {
    QByteArray b; b.append(char(1)); b.append(char(type)); put16(b,payload.size());
    put32(b,session); put32(b,seq); put32(b,stamp);
    b.append(payload); put32(b,crc32(b)); return encode(b);
}
}
