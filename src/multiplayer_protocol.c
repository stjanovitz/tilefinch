#include "tilefinch/multiplayer_protocol.h"
#include "tilefinch/binary_cursor.h"

#include <string.h>

#define TILEFINCH_MULTIPLAYER_WIRE_MAGIC UINT32_C(0x54464d50)
#define TILEFINCH_MULTIPLAYER_WIRE_VERSION 1u

static bool multiplayer_packet_kind_valid(unsigned value)
{
    return value >= TILEFINCH_MULTIPLAYER_PACKET_ADVERTISE
        && value <= TILEFINCH_MULTIPLAYER_PACKET_CLOSE;
}

size_t tilefinch_multiplayer_packet_encode(
    TilefinchMultiplayerPacketKind kind, uint32_t game_hash,
    uint32_t sender, uint32_t receiver, uint32_t cookie,
    uint16_t sequence, bool binary, const unsigned char *payload,
    size_t payload_length, unsigned char *output, size_t capacity)
{
    if (!multiplayer_packet_kind_valid((unsigned) kind)
        || game_hash == 0 || sender == 0 || output == NULL
        || payload_length > TILEFINCH_MULTIPLAYER_MESSAGE_LIMIT
        || (payload_length != 0 && payload == NULL)
        || capacity < TILEFINCH_MULTIPLAYER_WIRE_HEADER_BYTES
        || payload_length
               > capacity - TILEFINCH_MULTIPLAYER_WIRE_HEADER_BYTES)
        return 0;
    multiplayer_write_u32(output, TILEFINCH_MULTIPLAYER_WIRE_MAGIC);
    output[4] = TILEFINCH_MULTIPLAYER_WIRE_VERSION;
    output[5] = (unsigned char) kind;
    output[6] = binary ? 1u : 0u;
    output[7] = 0;
    multiplayer_write_u32(output + 8, game_hash);
    multiplayer_write_u32(output + 12, sender);
    multiplayer_write_u32(output + 16, receiver);
    multiplayer_write_u16(output + 20, sequence);
    multiplayer_write_u16(output + 22, (uint16_t) payload_length);
    multiplayer_write_u32(output + 24, cookie);
    if (payload_length != 0)
        memcpy(output + TILEFINCH_MULTIPLAYER_WIRE_HEADER_BYTES,
               payload, payload_length);
    return TILEFINCH_MULTIPLAYER_WIRE_HEADER_BYTES + payload_length;
}

bool tilefinch_multiplayer_packet_decode(
    const unsigned char *bytes, size_t length,
    TilefinchMultiplayerWirePacket *packet)
{
    if (bytes == NULL || packet == NULL
        || length < TILEFINCH_MULTIPLAYER_WIRE_HEADER_BYTES
        || length > TILEFINCH_MULTIPLAYER_WIRE_PACKET_LIMIT)
        return false;
    TfCursor cursor = tf_cursor_init(bytes, length);
    uint32_t magic = 0u, game_hash = 0u, sender = 0u, receiver = 0u, cookie = 0u;
    uint16_t sequence = 0u, payload_length = 0u;
    uint8_t version = 0u, kind = 0u, flags = 0u, reserved = 0u;
    if (!tf_cursor_read_u32_be(&cursor, &magic)
        || !tf_cursor_read_u8(&cursor, &version)
        || !tf_cursor_read_u8(&cursor, &kind)
        || !tf_cursor_read_u8(&cursor, &flags)
        || !tf_cursor_read_u8(&cursor, &reserved)
        || !tf_cursor_read_u32_be(&cursor, &game_hash)
        || !tf_cursor_read_u32_be(&cursor, &sender)
        || !tf_cursor_read_u32_be(&cursor, &receiver)
        || !tf_cursor_read_u16_be(&cursor, &sequence)
        || !tf_cursor_read_u16_be(&cursor, &payload_length)
        || !tf_cursor_read_u32_be(&cursor, &cookie))
        return false;
    if (magic != TILEFINCH_MULTIPLAYER_WIRE_MAGIC
        || version != TILEFINCH_MULTIPLAYER_WIRE_VERSION
        || !multiplayer_packet_kind_valid(kind)
        || (flags & ~1u) != 0 || reserved != 0
        || game_hash == 0 || sender == 0
        || payload_length > TILEFINCH_MULTIPLAYER_MESSAGE_LIMIT
        || payload_length != tf_cursor_remaining(&cursor))
        return false;
    const uint8_t *payload = NULL;
    if (!tf_cursor_read_slice(&cursor, payload_length, &payload))
        return false;
    *packet = (TilefinchMultiplayerWirePacket) {
        .kind = (TilefinchMultiplayerPacketKind) kind,
        .game_hash = game_hash,
        .sender = sender,
        .receiver = receiver,
        .cookie = cookie,
        .sequence = sequence,
        .binary = (flags & 1u) != 0,
        .payload = payload,
        .payload_length = payload_length
    };
    return true;
}
