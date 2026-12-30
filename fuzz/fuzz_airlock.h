#ifndef TILEFINCH_FUZZ_AIRLOCK_H
#define TILEFINCH_FUZZ_AIRLOCK_H

#include <stddef.h>
#include <stdint.h>

int tilefinch_fuzz_css_parser_one_input(const uint8_t *data, size_t size);
int tilefinch_fuzz_clip_shape_one_input(const uint8_t *data, size_t size);
int tilefinch_fuzz_image_decode_one_input(const uint8_t *data, size_t size);
int tilefinch_fuzz_csp_security_gate_one_input(const uint8_t *data,
                                               size_t size);
int tilefinch_fuzz_media_demux_one_input(const uint8_t *data, size_t size);
int tilefinch_fuzz_html_layout_render_one_input(const uint8_t *data,
                                                size_t size);
int tilefinch_fuzz_js_dom_runtime_one_input(const uint8_t *data, size_t size);
int tilefinch_fuzz_http_cookies_paths_one_input(const uint8_t *data,
                                                size_t size);
int tilefinch_fuzz_wasm_module_one_input(const uint8_t *data, size_t size);
int tilefinch_fuzz_stateful_dom_gc_one_input(const uint8_t *data, size_t size);
int tilefinch_fuzz_storage_zip_update_one_input(const uint8_t *data,
                                                size_t size);
int tilefinch_fuzz_webgl_reader_svg_one_input(const uint8_t *data,
                                              size_t size);

#endif
