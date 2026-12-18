#include "tilefinch/update.h"
#include "storage_space.inc"

bool tilefinch_update_query_free_space_with(
    const char *directory, uint64_t *available,
    TilefinchUpdateSpaceQuery query, void *opaque)
{
    return tilefinch_storage_query_free_space_impl(
        directory, available, query, opaque);
}

bool tilefinch_update_query_free_space(
    const char *directory, uint64_t *available)
{
    return tilefinch_storage_query_free_space_impl(
        directory, available, tilefinch_storage_system_space_query, NULL);
}
