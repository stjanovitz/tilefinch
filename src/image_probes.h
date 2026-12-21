/* The image loader's validation probes (src/tf_probe.h). The bodies are
   in image_probes.c, which only PSP validation builds compile. */
#ifndef TILEFINCH_IMAGE_PROBES_H
#define TILEFINCH_IMAGE_PROBES_H

#include "tf_probe.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A raster decode the memory budget refused. */
void tf_probe_image_memory_refused(size_t free_at_refusal,
                                   size_t refused_charge,
                                   size_t target_count, const char *url);

/* One finished image fetch. It runs between two cooperate checkpoints, so
   the body names the resource when it alone is a visible stall. */
void tf_probe_image_fetch_finished(uint64_t finish_us, bool svg,
                                   size_t bytes, const char *url);

#endif
