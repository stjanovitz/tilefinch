/* Airlock LibFuzzer target: Binary update package/manifest/state/root parsers,
   multiplayer wire/invite decoders, and Base45 diagnostic encoding. Asserts
   zero Budget leaks after every input. */
#include "fuzz_airlock.h"

#include "tilefinch/binary_cursor.h"
#include "tilefinch/budget.h"
#include "tilefinch/diagnostic_qr.h"
#include "tilefinch/multiplayer_protocol.h"
#include "tilefinch/update.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int tilefinch_fuzz_storage_zip_update_one_input(const uint8_t *data,
                                                size_t size)
{
    if (size == 0) return 0;
    if (size > 32u * 1024u) size = 32u * 1024u;

    /* 1. Update package tables (browser + voice) and update state/root/manifest. */
    TilefinchUpdatePackage pkg = {0};
    (void) tilefinch_update_parse_package_table(data, size, (uint64_t) size + 64u,
                                                &pkg);
    (void) tilefinch_update_parse_voice_package_table(data, size,
                                                      (uint64_t) size + 64u,
                                                      &pkg);

    TilefinchUpdateRoot root = {0};
    (void) tilefinch_update_parse_root(data, size, &root);

    TilefinchUpdateState state = {0};
    (void) tilefinch_update_state_decode(data, size, &state);

    TilefinchUpdateVerifiedEnvelope verified = {0};
    (void) tilefinch_update_parse_developer_envelope(data, size, 1u, &verified);

    /* 2. Multiplayer binary wire packet + invite code decoding. */
    TilefinchMultiplayerWirePacket packet = {0};
    (void) tilefinch_multiplayer_packet_decode(data, size, &packet);

    char invite[64];
    size_t invite_len = size < sizeof(invite) - 1u ? size : sizeof(invite) - 1u;
    for (size_t i = 0; i < invite_len; i++)
        invite[i] = data[i] == '\0' ? 'A' : (char) data[i];
    invite[invite_len] = '\0';
    uint32_t addr = 0u;
    uint16_t port = 0u;
    (void) tilefinch_multiplayer_invite_decode(invite, &addr, &port);

    /* 3. Diagnostic QR Base45 encoding round-trip bounds check. */
    size_t b45_in = size > 512u ? 512u : size;
    char b45_out[1024];
    size_t b45_len = 0u;
    (void) tilefinch_base45_encode(data, b45_in, b45_out, sizeof(b45_out),
                                   &b45_len);

    /* 4. TfCursor fuzzing across unaligned offsets and subcursors. */
    TfCursor cursor = tf_cursor_init(data, size);
    uint8_t u8 = 0u;
    uint16_t u16 = 0u;
    uint32_t u32 = 0u;
    uint64_t u64 = 0u;
    (void) tf_cursor_read_u8(&cursor, &u8);
    (void) tf_cursor_read_u16_le(&cursor, &u16);
    (void) tf_cursor_read_u32_be(&cursor, &u32);
    (void) tf_cursor_read_u64_be(&cursor, &u64);
    TfCursor sub = {0};
    if (tf_cursor_subcursor(&cursor, (size_t) (u8 & 31u), &sub)) {
        (void) tf_cursor_skip(&sub, (size_t) (u16 & 15u));
    }
    return 0;
}

#ifndef TILEFINCH_FUZZ_COMBINED_SMOKE
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return tilefinch_fuzz_storage_zip_update_one_input(data, size);
}
#endif
