#ifndef OBP_MAVLINK_H
#define OBP_MAVLINK_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

/* Shared with Android src/obp_mavlink.h. Unsigned MAVLink 2 common dialect.
   TUNNEL payload_type=0 (opaque), payload starts with "OBP1".
   Fragment header: magic[4], transfer u32, total u16, offset u16.
   All integers little-endian. One transfer contains a complete COBS frame. */
#define OBP_MAV_FRAME_MAX 267
#define OBP_TUNNEL_MAX 384
#define OBP_TUNNEL_CHUNK 116
#define OBP_TUNNEL_BATCH_MAX 580

static inline uint16_t obp_u16(const uint8_t *p) {
    return (uint16_t)p[0] | (uint16_t)p[1] << 8;
}
static inline uint32_t obp_u32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}
static inline void obp_w16(uint8_t *p, uint16_t v) {
    p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8);
}
static inline void obp_w32(uint8_t *p, uint32_t v) {
    for(unsigned i=0;i<4;++i) p[i]=(uint8_t)(v>>(8*i));
}
static inline uint16_t obp_crc_byte(uint16_t crc, uint8_t b) {
    uint8_t t=b^(uint8_t)crc;
    t^=(uint8_t)(t<<4);
    return (crc>>8)^((uint16_t)t<<8)^((uint16_t)t<<3)^(t>>4);
}
static inline int obp_mav_extra(uint32_t id) {
    switch(id) {
    case 0: return 50;
    case 24: return 24;
    case 30: return 39;
    case 33: return 104;
    case 147: return 154;
    case 385: return 147;
    default: return -1;
    }
}
static inline size_t obp_mav_pack(uint32_t id, const uint8_t *payload, uint8_t size,
    uint8_t system, uint8_t component, uint8_t *sequence, uint8_t *out) {
    int extra=obp_mav_extra(id);
    if(extra<0) return 0;
    out[0]=0xfd; out[1]=size; out[2]=out[3]=0;
    out[4]=(*sequence)++; out[5]=system; out[6]=component;
    out[7]=(uint8_t)id; out[8]=(uint8_t)(id>>8); out[9]=(uint8_t)(id>>16);
    memcpy(out+10,payload,size);
    uint16_t crc=0xffff;
    for(size_t i=1;i<10U+size;++i) crc=obp_crc_byte(crc,out[i]);
    crc=obp_crc_byte(crc,(uint8_t)extra);
    obp_w16(out+10+size,crc);
    return size+12U;
}
typedef struct {
    uint8_t bytes[OBP_MAV_FRAME_MAX];
    uint16_t used;
    uint32_t last_ms, errors;
} ObpMavParser;

/* Returns a complete, CRC-checked frame size. Bytes stay valid until next feed.
   Sliding resync keeps following packets after a damaged header/checksum. */
static inline size_t obp_mav_feed(ObpMavParser *p,uint8_t byte,uint32_t now) {
    if(p->used && (uint32_t)(now-p->last_ms)>500) p->used=0;
    p->last_ms=now;
    if(p->used==sizeof(p->bytes)) p->used=0;
    p->bytes[p->used++]=byte;
    while(p->used) {
        if(p->bytes[0]==0xfd) {
            if(p->used<10) return 0;
            size_t n=p->bytes[1]+12U;
            if(!p->bytes[2]) {
                if(p->used<n) return 0;
                uint32_t id=(uint32_t)p->bytes[7]|(uint32_t)p->bytes[8]<<8|(uint32_t)p->bytes[9]<<16;
                int extra=obp_mav_extra(id);
                uint16_t crc=0xffff;
                for(size_t i=1;i<n-2;++i) crc=obp_crc_byte(crc,p->bytes[i]);
                if(extra>=0 && obp_crc_byte(crc,(uint8_t)extra)==obp_u16(p->bytes+n-2)) {
                    p->used=0;
                    return n;
                }
            }
            ++p->errors;
        }
        --p->used;
        memmove(p->bytes,p->bytes+1,p->used);
    }
    return 0;
}
typedef struct {
    uint8_t bytes[OBP_TUNNEL_MAX];
    uint16_t total, used;
    uint32_t transfer, last_ms;
    uint8_t system, component;
} ObpTunnelRx;

static inline size_t obp_tunnel_pack(const uint8_t *data,size_t size,uint32_t transfer,
    uint8_t system,uint8_t component,uint8_t target_system,uint8_t target_component,
    uint8_t *sequence,uint8_t *out) {
    if(!size || size>OBP_TUNNEL_MAX) return 0;
    size_t written=0;
    for(size_t offset=0;offset<size;offset+=OBP_TUNNEL_CHUNK) {
        size_t count=size-offset;
        if(count>OBP_TUNNEL_CHUNK) count=OBP_TUNNEL_CHUNK;
        uint8_t payload[133]={0};
        payload[2]=target_system; payload[3]=target_component;
        payload[4]=(uint8_t)(12+count);
        memcpy(payload+5,"OBP1",4);
        obp_w32(payload+9,transfer); obp_w16(payload+13,(uint16_t)size);
        obp_w16(payload+15,(uint16_t)offset);
        memcpy(payload+17,data+offset,count);
        written+=obp_mav_pack(385,payload,sizeof(payload),system,component,sequence,out+written);
    }
    return written;
}
/* A lost/reordered fragment discards the transfer; the existing OBP request
   timeout retries the whole transaction. Identical duplicate fragments are safe. */
static inline size_t obp_tunnel_accept(ObpTunnelRx *r,const uint8_t *frame,
    uint8_t target_system,uint8_t target_component,uint32_t now) {
    if(frame[7]!=0x81 || frame[8]!=1 || frame[9]!=0) return 0;
    uint8_t payload[133]={0};
    if(frame[1]>sizeof(payload) || frame[1]<14) return 0;
    memcpy(payload,frame+10,frame[1]); /* MAVLink 2 may trim trailing zero bytes. */
    if(obp_u16(payload)!=0 || payload[2]!=target_system || payload[3]!=target_component ||
       payload[4]<=12 || payload[4]>128 || memcmp(payload+5,"OBP1",4)) return 0;
    uint32_t transfer=obp_u32(payload+9);
    uint16_t total=obp_u16(payload+13), offset=obp_u16(payload+15);
    size_t count=payload[4]-12U;
    if(!total || total>OBP_TUNNEL_MAX || offset>total || count>(size_t)(total-offset)) return 0;
    if(r->used && (uint32_t)(now-r->last_ms)>1000) r->used=r->total=0;
    int same=r->total==total && r->transfer==transfer &&
        r->system==frame[5] && r->component==frame[6];
    if(!offset && !same) {
        r->used=0; r->total=total; r->transfer=transfer;
        r->system=frame[5]; r->component=frame[6];
        same=1;
    }
    if(!same) return 0;
    r->last_ms=now;
    if(offset<r->used && offset+count<=r->used &&
       !memcmp(r->bytes+offset,payload+17,count)) return 0;
    if(offset!=r->used) { r->used=r->total=0; return 0; }
    memcpy(r->bytes+offset,payload+17,count);
    r->used+=(uint16_t)count;
    if(r->used==r->total) {
        size_t n=r->total;
        r->used=r->total=0;
        return n;
    }
    return 0;
}
#endif
