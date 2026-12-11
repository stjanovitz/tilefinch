#ifndef TILEFINCH_UPDATE_MANIFEST_INTERNAL_H
#define TILEFINCH_UPDATE_MANIFEST_INTERNAL_H

#include "tilefinch/update.h"

/* Only for an older launcher slot with no TARGET, whose exact package was
   already approved in the pending journal. update_slot.c enforces that
   binding as well as the existing READY and package checks. Never use
   these parsers for downloaded metadata. */
TilefinchUpdateStatus tilefinch_update_verify_staged_envelope(
    const uint8_t *bytes, size_t length,
    const TilefinchUpdateVerifyOptions *options,
    TilefinchUpdateVerifiedEnvelope *verified);
TilefinchUpdateStatus tilefinch_update_parse_staged_developer_envelope(
    const uint8_t *bytes, size_t length, uint16_t launcher_protocol,
    TilefinchUpdateVerifiedEnvelope *verified);

#endif
