/* Bodies of the image loader's validation probes (image_probes.h). */
#define TF_PROBE_BODIES 1
#include "image_probes.h"

#include "tilefinch/platform.h"

#include <stdio.h>

void tf_probe_image_memory_refused(size_t free_at_refusal,
                                   size_t refused_charge,
                                   size_t target_count, const char *url)
{
    char message[256];
    snprintf(message, sizeof(message),
             "tilefinch-image-memory-refused: free=%zu required=%zu "
             "targets=%zu url=%.160s", free_at_refusal, refused_charge,
             target_count, url);
    tilefinch_platform_log_message(message);
}

void tf_probe_image_fetch_finished(uint64_t finish_us, bool svg,
                                   size_t bytes, const char *url)
{
    if (finish_us >= 50000u) {
        char message[256];
        snprintf(message, sizeof(message),
               "tilefinch-image-slow-finish: us=%llu svg=%d "
               "bytes=%zu url=%.160s",
               (unsigned long long) finish_us,
               svg ? 1 : 0, bytes,
               url != NULL ? url : "");
        tilefinch_platform_log_message(message);
    }
}
