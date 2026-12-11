/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Packet framing shared by DRP2 packets and scene-call packets                                */
/*************************************************************************************************/

/*
 * Both packet families use the same envelope: a 56-byte header (8-byte magic, header size,
 * version, kind, flags, record count, record bytes, arena size and two u64 ordering slots),
 * 32-byte record prefixes and 8-byte aligned bodies. Only the magic and the vocabulary differ.
 * Every integer is little endian.
 */

#ifndef DVZ_HEADER_DRP2_PACKET_FRAMING
#define DVZ_HEADER_DRP2_PACKET_FRAMING



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "_overflow.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define DVZ_PACKET_FRAMING_MAGIC_SIZE  8
#define DVZ_PACKET_FRAMING_HEADER_SIZE 56
#define DVZ_PACKET_FRAMING_RECORD_SIZE 32
#define DVZ_PACKET_FRAMING_NO_PAYLOAD  UINT64_MAX



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct DvzPacketFramingHeader DvzPacketFramingHeader;
typedef struct DvzPacketFramingRecord DvzPacketFramingRecord;

/* Decoded packet header fields. */
struct DvzPacketFramingHeader
{
    uint16_t header_size;
    uint16_t version_major;
    uint16_t version_minor;
    uint16_t kind;
    uint32_t flags;
    uint32_t record_count;
    uint64_t record_bytes;
    uint64_t arena_size;
    uint64_t slot40; /* DRP2 resource_version, scene-call epoch */
    uint64_t slot48; /* DRP2 frame_index, scene-call sequence */
};

/* Decoded record prefix fields. */
struct DvzPacketFramingRecord
{
    uint32_t type;
    uint32_t flags;
    uint32_t body_size;
    uint32_t reserved;
    uint64_t payload_offset;
    uint64_t payload_size;
};



/*************************************************************************************************/
/*  Little-endian helpers                                                                        */
/*************************************************************************************************/

static inline uint64_t dvz_packet_framing_align8(uint64_t x) { return (x + 7u) & ~UINT64_C(7); }



static inline void dvz_packet_framing_put_u16(uint8_t* dst, uint16_t x)
{
    dst[0] = (uint8_t)(x & 0xffu);
    dst[1] = (uint8_t)((x >> 8) & 0xffu);
}



static inline void dvz_packet_framing_put_u32(uint8_t* dst, uint32_t x)
{
    for (uint32_t i = 0; i < 4; i++)
        dst[i] = (uint8_t)((x >> (8u * i)) & 0xffu);
}



static inline void dvz_packet_framing_put_u64(uint8_t* dst, uint64_t x)
{
    for (uint32_t i = 0; i < 8; i++)
        dst[i] = (uint8_t)((x >> (8u * i)) & 0xffu);
}



static inline uint16_t dvz_packet_framing_get_u16(const uint8_t* src)
{
    return (uint16_t)src[0] | (uint16_t)((uint16_t)src[1] << 8u);
}



static inline uint32_t dvz_packet_framing_get_u32(const uint8_t* src)
{
    uint32_t out = 0;
    for (uint32_t i = 0; i < 4; i++)
        out |= (uint32_t)src[i] << (8u * i);
    return out;
}



static inline uint64_t dvz_packet_framing_get_u64(const uint8_t* src)
{
    uint64_t out = 0;
    for (uint32_t i = 0; i < 8; i++)
        out |= (uint64_t)src[i] << (8u * i);
    return out;
}



/*************************************************************************************************/
/*  Header and record prefixes                                                                   */
/*************************************************************************************************/

/**
 * Write a packet header.
 *
 * @param bytes destination of at least DVZ_PACKET_FRAMING_HEADER_SIZE bytes
 * @param magic 8-byte magic, including its trailing NUL
 * @param header decoded header fields; header_size is forced to the framing size
 */
static inline void dvz_packet_framing_write_header(
    uint8_t* bytes, const char* magic, const DvzPacketFramingHeader* header)
{
    memcpy(bytes, magic, DVZ_PACKET_FRAMING_MAGIC_SIZE);
    dvz_packet_framing_put_u16(bytes + 8, DVZ_PACKET_FRAMING_HEADER_SIZE);
    dvz_packet_framing_put_u16(bytes + 10, header->version_major);
    dvz_packet_framing_put_u16(bytes + 12, header->version_minor);
    dvz_packet_framing_put_u16(bytes + 14, header->kind);
    dvz_packet_framing_put_u32(bytes + 16, header->flags);
    dvz_packet_framing_put_u32(bytes + 20, header->record_count);
    dvz_packet_framing_put_u64(bytes + 24, header->record_bytes);
    dvz_packet_framing_put_u64(bytes + 32, header->arena_size);
    dvz_packet_framing_put_u64(bytes + 40, header->slot40);
    dvz_packet_framing_put_u64(bytes + 48, header->slot48);
}



/**
 * Read a packet header after checking its magic and that it fits in the packet.
 *
 * The caller checks the version, kind, flags and the record span.
 *
 * @param bytes packet bytes
 * @param size packet size
 * @param magic expected 8-byte magic
 * @param out decoded header
 * @return whether the magic matched and the header fits
 */
static inline bool dvz_packet_framing_read_header(
    const uint8_t* bytes, uint64_t size, const char* magic, DvzPacketFramingHeader* out)
{
    if (bytes == NULL || out == NULL || size < DVZ_PACKET_FRAMING_HEADER_SIZE)
        return false;
    if (memcmp(bytes, magic, DVZ_PACKET_FRAMING_MAGIC_SIZE) != 0)
        return false;
    out->header_size = dvz_packet_framing_get_u16(bytes + 8);
    out->version_major = dvz_packet_framing_get_u16(bytes + 10);
    out->version_minor = dvz_packet_framing_get_u16(bytes + 12);
    out->kind = dvz_packet_framing_get_u16(bytes + 14);
    out->flags = dvz_packet_framing_get_u32(bytes + 16);
    out->record_count = dvz_packet_framing_get_u32(bytes + 20);
    out->record_bytes = dvz_packet_framing_get_u64(bytes + 24);
    out->arena_size = dvz_packet_framing_get_u64(bytes + 32);
    out->slot40 = dvz_packet_framing_get_u64(bytes + 40);
    out->slot48 = dvz_packet_framing_get_u64(bytes + 48);
    return true;
}



/**
 * Write one 32-byte record prefix.
 *
 * @param dst destination of at least DVZ_PACKET_FRAMING_RECORD_SIZE bytes
 * @param record record prefix fields
 */
static inline void
dvz_packet_framing_write_record(uint8_t* dst, const DvzPacketFramingRecord* record)
{
    dvz_packet_framing_put_u32(dst + 0, record->type);
    dvz_packet_framing_put_u32(dst + 4, record->flags);
    dvz_packet_framing_put_u32(dst + 8, record->body_size);
    dvz_packet_framing_put_u32(dst + 12, record->reserved);
    dvz_packet_framing_put_u64(dst + 16, record->payload_offset);
    dvz_packet_framing_put_u64(dst + 24, record->payload_size);
}



/**
 * Read one record prefix whose padded body must fit before `end`.
 *
 * @param bytes packet bytes
 * @param offset record offset in the packet
 * @param end end of the record span
 * @param out decoded record prefix
 * @param out_body_padded padded body size
 * @return whether the prefix and its padded body fit
 */
static inline bool dvz_packet_framing_read_record(
    const uint8_t* bytes, uint64_t offset, uint64_t end, DvzPacketFramingRecord* out,
    uint64_t* out_body_padded)
{
    uint64_t body_start = 0;
    if (_dvz_add_u64_overflows(offset, DVZ_PACKET_FRAMING_RECORD_SIZE, &body_start) ||
        body_start > end)
        return false;
    const uint8_t* src = bytes + offset;
    out->type = dvz_packet_framing_get_u32(src + 0);
    out->flags = dvz_packet_framing_get_u32(src + 4);
    out->body_size = dvz_packet_framing_get_u32(src + 8);
    out->reserved = dvz_packet_framing_get_u32(src + 12);
    out->payload_offset = dvz_packet_framing_get_u64(src + 16);
    out->payload_size = dvz_packet_framing_get_u64(src + 24);
    const uint64_t padded = dvz_packet_framing_align8(out->body_size);
    uint64_t body_end = 0;
    if (_dvz_add_u64_overflows(body_start, padded, &body_end) || body_end > end)
        return false;
    *out_body_padded = padded;
    return true;
}



#endif
