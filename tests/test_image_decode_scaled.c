/* Decoding at target size: a JPEG, PNG or WebP shown smaller than its
   source is decoded without a source-sized surface, and the Budget peak of
   the decode stays near the target plus a bounded working set. PNG output is
   identical to the previous decode-then-point-sample path; JPEG output,
   whose IDCT blocks are averaged, is closer than that path to an exact area
   average of the full decode. All images are generated here; none is a
   committed photo. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zlib.h>

#include "tilefinch/budget.h"
#include "tilefinch/browser_engine.h"
#include "tilefinch/resources.h"
#include "tilefinch/render.h"
#include "tilefinch/pixel_math.h"
#include "tilefinch/image_retarget.h"
#include "tilefinch/platform.h"
#include "tilefinch/navigation.h"
#include "tilefinch/js_runtime.h"
#include "../src/image_decode_internal.h"
#include "../src/data_url.h"
#include "../src/tilefinch_test_faults.h"

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#include <stb_image.h>

#define CHECK(condition)                                                      \
    do {                                                                      \
        if (!(condition)) {                                                   \
            fprintf(stderr, "CHECK failed at %s:%d: %s\n", __FILE__,          \
                    __LINE__, #condition);                                    \
            return 1;                                                         \
        }                                                                     \
    } while (0)

#define MIB (1024u * 1024u)

typedef struct {
    unsigned char *data;
    size_t length;
    size_t capacity;
} Bytes;

static void bytes_append(Bytes *bytes, const void *data, size_t length)
{
    if (bytes->length + length > bytes->capacity) {
        size_t capacity = bytes->capacity ? bytes->capacity * 2 : 4096;
        while (capacity < bytes->length + length) capacity *= 2;
        bytes->data = realloc(bytes->data, capacity);
        if (bytes->data == NULL) abort();
        bytes->capacity = capacity;
    }
    memcpy(bytes->data + bytes->length, data, length);
    bytes->length += length;
}

static void write_callback(void *context, void *data, int size)
{
    bytes_append(context, data, (size_t) size);
}

/* A deterministic test picture: smooth gradients, a fine checkerboard
   region, thin dark lines and a soft alpha ramp. */
static void synthetic_pixel(int x, int y, int width, int height,
                            unsigned char out[4])
{
    int r = x * 255 / (width - 1);
    int g = y * 255 / (height - 1);
    int b = ((x / 3 + y / 5) & 1) ? 230 : 40;
    if (x > width / 2) b = (x * 7 + y * 3) & 255;
    if ((x % 97) == 0 || (y % 61) == 0) r = g = b = 10;
    out[0] = (unsigned char) r;
    out[1] = (unsigned char) g;
    out[2] = (unsigned char) b;
    out[3] = (unsigned char) (x < width / 4 ? 255 : 255 - (y * 200 / height));
}

static unsigned char *synthetic_image(int width, int height, int channels)
{
    unsigned char *pixels = malloc((size_t) width * height * channels);
    if (pixels == NULL) abort();
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            unsigned char px[4];
            synthetic_pixel(x, y, width, height, px);
            memcpy(pixels + ((size_t) y * width + x) * channels, px,
                   (size_t) channels);
        }
    }
    return pixels;
}

/* An exact area average (fractional coverage, alpha-weighted colour) of an
   RGBA source, in double precision: the reference both decoders approach. */
static unsigned char *area_reference(const unsigned char *source, int width,
                                     int height, int target_width,
                                     int target_height)
{
    unsigned char *out = malloc((size_t) target_width * target_height * 4u);
    double sx = (double) width / target_width;
    double sy = (double) height / target_height;
    for (int ty = 0; ty < target_height; ty++) {
        double y0 = ty * sy, y1 = y0 + sy;
        for (int tx = 0; tx < target_width; tx++) {
            double x0 = tx * sx, x1 = x0 + sx;
            double sum[4] = {0, 0, 0, 0}, area = 0;
            for (int y = (int) y0; y < height && y < y1; y++) {
                double wy = fmin(y + 1, y1) - fmax(y, y0);
                for (int x = (int) x0; x < width && x < x1; x++) {
                    double w = (fmin(x + 1, x1) - fmax(x, x0)) * wy;
                    const unsigned char *p =
                        source + ((size_t) y * width + x) * 4u;
                    double a = p[3] / 255.0;
                    sum[0] += p[0] * a * w;
                    sum[1] += p[1] * a * w;
                    sum[2] += p[2] * a * w;
                    sum[3] += a * w;
                    area += w;
                }
            }
            unsigned char *o = out + ((size_t) ty * target_width + tx) * 4u;
            double alpha = sum[3] / area;
            for (int c = 0; c < 3; c++) {
                double v = sum[3] > 0 ? sum[c] / sum[3] : 0;
                o[c] = (unsigned char) fmin(255, floor(v + 0.5));
            }
            o[3] = (unsigned char) fmin(255, floor(alpha * 255 + 0.5));
        }
    }
    return out;
}

/* PSNR over the colour of visible pixels (colour under alpha 0 is
   meaningless) and over alpha. */
static double psnr(const unsigned char *a, const unsigned char *b,
                   size_t pixels)
{
    double error = 0;
    size_t samples = 0;
    for (size_t i = 0; i < pixels; i++) {
        bool visible = a[i * 4 + 3] > 8 && b[i * 4 + 3] > 8;
        for (int c = 0; c < 4; c++) {
            if (c < 3 && !visible) continue;
            double d = (double) a[i * 4 + c] - b[i * 4 + c];
            error += d * d;
            samples++;
        }
    }
    if (error == 0) return 99.0;
    return 10.0 * log10(255.0 * 255.0 / (error / (double) samples));
}

typedef struct {
    size_t peak_delta;
    size_t output_bytes;
    ImageDecodeStatus status;
    unsigned char *pixels;
} DecodeRun;

static DecodeRun decode_at(Budget *budget, const Bytes *encoded,
                           int source_width, int source_height,
                           int target_width, int target_height)
{
    ImageResource image = {
        .encoded = encoded->data,
        .encoded_length = encoded->length,
        .source_width = source_width,
        .source_height = source_height,
        .width = target_width,
        .height = target_height
    };
    DecodeRun run = {0};
    size_t base = budget->current;
    budget->peak = base;
    run.status = image_resource_decode_checked(&image, budget, &run.pixels);
    run.peak_delta = budget->peak - base;
    run.output_bytes = run.pixels == NULL ? 0 : budget_usable_size(run.pixels);
    return run;
}

/* ---- PNG writer ------------------------------------------------------- */

static unsigned char png_paeth(int a, int b, int c)
{
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return (unsigned char) (pa <= pb && pa <= pc ? a : pb <= pc ? b : c);
}

static void png_chunk(Bytes *out, const char *type, const unsigned char *data,
                      size_t length)
{
    unsigned char header[8] = {
        (unsigned char) (length >> 24), (unsigned char) (length >> 16),
        (unsigned char) (length >> 8), (unsigned char) length,
        (unsigned char) type[0], (unsigned char) type[1],
        (unsigned char) type[2], (unsigned char) type[3]
    };
    bytes_append(out, header, 8);
    if (length) bytes_append(out, data, length);
    uLong crc = crc32(0, header + 4, 4);
    if (length) crc = crc32(crc, data, (uInt) length);
    unsigned char tail[4] = {
        (unsigned char) (crc >> 24), (unsigned char) (crc >> 16),
        (unsigned char) (crc >> 8), (unsigned char) crc
    };
    bytes_append(out, tail, 4);
}

/* Encodes packed scanlines (row_bytes each) with the filter type cycling
   through all five so every unfilter path runs. */
static Bytes png_encode(int width, int height, int depth, int color,
                        int channels, const unsigned char *rows,
                        size_t row_bytes, const unsigned char *palette,
                        int palette_length, const unsigned char *trns,
                        size_t trns_length)
{
    Bytes out = {0};
    static const unsigned char signature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    bytes_append(&out, signature, 8);
    unsigned char ihdr[13] = {
        (unsigned char) (width >> 24), (unsigned char) (width >> 16),
        (unsigned char) (width >> 8), (unsigned char) width,
        (unsigned char) (height >> 24), (unsigned char) (height >> 16),
        (unsigned char) (height >> 8), (unsigned char) height,
        (unsigned char) depth, (unsigned char) color, 0, 0, 0
    };
    png_chunk(&out, "IHDR", ihdr, 13);
    if (palette_length) png_chunk(&out, "PLTE", palette, (size_t) palette_length * 3u);
    if (trns_length) png_chunk(&out, "tRNS", trns, trns_length);
    size_t bpp = (size_t) channels * depth / 8u;
    if (bpp == 0) bpp = 1;
    size_t filtered_length = (row_bytes + 1u) * (size_t) height;
    unsigned char *filtered = malloc(filtered_length);
    for (int y = 0; y < height; y++) {
        const unsigned char *raw = rows + (size_t) y * row_bytes;
        const unsigned char *prior = y ? raw - row_bytes : NULL;
        unsigned char *f = filtered + (size_t) y * (row_bytes + 1u);
        int type = y % 5;
        f[0] = (unsigned char) type;
        for (size_t i = 0; i < row_bytes; i++) {
            int left = i >= bpp ? raw[i - bpp] : 0;
            int up = prior ? prior[i] : 0;
            int ul = prior && i >= bpp ? prior[i - bpp] : 0;
            int predictor = type == 1 ? left : type == 2 ? up
                : type == 3 ? (left + up) / 2
                : type == 4 ? png_paeth(left, up, ul) : 0;
            f[i + 1] = (unsigned char) (raw[i] - predictor);
        }
    }
    uLongf compressed_length = compressBound(filtered_length);
    unsigned char *compressed = malloc(compressed_length);
    if (compress2(compressed, &compressed_length, filtered,
                  filtered_length, 6) != Z_OK) abort();
    /* Split the stream over several IDAT chunks. */
    size_t at = 0;
    while (at < compressed_length) {
        size_t piece = compressed_length - at > 7000 ? 7000
            : compressed_length - at;
        png_chunk(&out, "IDAT", compressed + at, piece);
        at += piece;
    }
    png_chunk(&out, "IEND", NULL, 0);
    free(compressed);
    free(filtered);
    return out;
}

/* Packs synthetic samples for any PNG colour type and depth. */
static Bytes png_synthetic(int width, int height, int depth, int color,
                           bool with_trns)
{
    int channels = color == 0 || color == 3 ? 1 : color == 2 ? 3
        : color == 4 ? 2 : 4;
    size_t row_bytes = ((size_t) width * channels * depth + 7u) / 8u;
    unsigned char *rows = calloc((size_t) height, row_bytes);
    unsigned max = (1u << depth) - 1u;
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            unsigned char px[4];
            synthetic_pixel(x, y, width, height, px);
            for (int c = 0; c < channels; c++) {
                unsigned value;
                if (color == 3) value = (unsigned) (x * 7 + y * 3) % 200u % (max + 1u);
                else if (color == 0 || color == 4) {
                    unsigned gray = (px[0] * 3u + px[1] * 5u + px[2]) / 9u;
                    value = c == 0 ? gray : px[3];
                    value = depth == 16 ? value * 257u + (unsigned) (x & 255)
                        : value * max / 255u;
                } else {
                    value = px[c];
                    value = depth == 16 ? value * 257u + (unsigned) (y & 255)
                        : value;
                }
                size_t bit = ((size_t) x * channels + c) * depth;
                unsigned char *row = rows + (size_t) y * row_bytes;
                if (depth == 16) {
                    row[bit / 8] = (unsigned char) (value >> 8);
                    row[bit / 8 + 1] = (unsigned char) value;
                } else if (depth == 8) {
                    row[bit / 8] = (unsigned char) value;
                } else {
                    row[bit / 8] |= (unsigned char) (value << (8 - depth - bit % 8));
                }
            }
        }
    }
    unsigned char palette[256 * 3], trns[256];
    size_t trns_length = 0;
    int palette_length = 0;
    if (color == 3) {
        palette_length = (int) (max + 1u < 200u ? max + 1u : 200u);
        for (int i = 0; i < palette_length; i++) {
            palette[i * 3] = (unsigned char) (i * 37);
            palette[i * 3 + 1] = (unsigned char) (255 - i);
            palette[i * 3 + 2] = (unsigned char) (i * 11);
            trns[i] = (unsigned char) (i * 53);
        }
        trns_length = with_trns ? (size_t) palette_length / 2u : 0;
    } else if (with_trns && (color == 0 || color == 2)) {
        /* Key the value of pixel (0, 0) so some pixels are transparent. */
        const unsigned char *first = rows;
        for (int c = 0; c < channels; c++) {
            unsigned value;
            if (depth == 16) value = (unsigned) ((first[c * 2] << 8) | first[c * 2 + 1]);
            else if (depth == 8) value = first[c];
            else value = (unsigned) (first[0] >> (8 - depth)) & max;
            trns[c * 2] = (unsigned char) (value >> 8);
            trns[c * 2 + 1] = (unsigned char) value;
        }
        trns_length = (size_t) channels * 2u;
    }
    Bytes encoded = png_encode(width, height, depth, color, channels, rows,
                               row_bytes, palette, palette_length, trns,
                               trns_length);
    free(rows);
    return encoded;
}

/* ---- WebP (lossless, solid colour) writer ------------------------------ */

typedef struct {
    unsigned char bytes[64];
    size_t bit;
} BitWriter;

static void put_bits(BitWriter *writer, unsigned value, int count)
{
    for (int i = 0; i < count; i++, writer->bit++) {
        if ((value >> i) & 1u)
            writer->bytes[writer->bit / 8] |= (unsigned char) (1u << (writer->bit % 8));
    }
}

/* A VP8L stream whose five prefix codes each hold one symbol: every pixel is
   (r, g, b) and costs zero bits, whatever the size. */
static Bytes webp_solid(int width, int height, unsigned r, unsigned g,
                        unsigned b)
{
    BitWriter writer = {{0}, 0};
    put_bits(&writer, 0x2f, 8);
    put_bits(&writer, (unsigned) width - 1u, 14);
    put_bits(&writer, (unsigned) height - 1u, 14);
    put_bits(&writer, 0, 1);  /* alpha unused */
    put_bits(&writer, 0, 3);  /* version */
    put_bits(&writer, 0, 1);  /* no transform */
    put_bits(&writer, 0, 1);  /* no colour cache */
    put_bits(&writer, 0, 1);  /* no meta prefix codes */
    unsigned symbols[5] = {g, r, b, 255, 0};
    for (int i = 0; i < 5; i++) {
        put_bits(&writer, 1, 1);  /* simple code */
        put_bits(&writer, 0, 1);  /* one symbol */
        if (i == 4) {
            put_bits(&writer, 0, 1);
            put_bits(&writer, 0, 1);
        } else {
            put_bits(&writer, 1, 1);
            put_bits(&writer, symbols[i], 8);
        }
    }
    size_t payload = (writer.bit + 7u) / 8u;
    size_t padded = payload + (payload & 1u);
    Bytes out = {0};
    unsigned riff = (unsigned) (4u + 8u + padded);
    unsigned char header[20] = {
        'R', 'I', 'F', 'F', (unsigned char) riff, (unsigned char) (riff >> 8),
        (unsigned char) (riff >> 16), (unsigned char) (riff >> 24),
        'W', 'E', 'B', 'P', 'V', 'P', '8', 'L',
        (unsigned char) payload, (unsigned char) (payload >> 8),
        (unsigned char) (payload >> 16), (unsigned char) (payload >> 24)
    };
    bytes_append(&out, header, 20);
    bytes_append(&out, writer.bytes, padded);
    return out;
}

/* The previous reduction: one point sample per target pixel. */
static unsigned char *nearest_reference(const unsigned char *source,
                                        int width, int height,
                                        int target_width, int target_height)
{
    unsigned char *out = malloc((size_t) target_width * target_height * 4u);
    for (int y = 0; y < target_height; y++) {
        int sy = (int) ((int64_t) y * height / target_height);
        for (int x = 0; x < target_width; x++) {
            int sx = (int) ((int64_t) x * width / target_width);
            memcpy(out + ((size_t) y * target_width + x) * 4u,
                   source + ((size_t) sy * width + sx) * 4u, 4u);
        }
    }
    return out;
}

/* ---- tests ------------------------------------------------------------- */

/* Every non-interlaced PNG format decodes bit-exactly as stb does at full
   size, and reduced, exactly as stb's decode point-sampled (the previous
   path). */
static int test_png_formats(Budget *budget)
{
    static const int formats[][3] = {
        /* depth, color, tRNS */
        {1, 0, 1}, {2, 0, 0}, {4, 0, 1}, {8, 0, 1}, {16, 0, 1},
        {8, 2, 0}, {8, 2, 1}, {16, 2, 1},
        {1, 3, 0}, {2, 3, 1}, {4, 3, 1}, {8, 3, 1},
        {8, 4, 0}, {16, 4, 0}, {8, 6, 0}, {16, 6, 0}
    };
    const int width = 157, height = 93;
    for (size_t i = 0; i < sizeof(formats) / sizeof(formats[0]); i++) {
        Bytes png = png_synthetic(width, height, formats[i][0],
                                  formats[i][1], formats[i][2] != 0);
        int w = 0, h = 0, n = 0;
        unsigned char *expected = stbi_load_from_memory(
            png.data, (int) png.length, &w, &h, &n, 4);
        CHECK(expected != NULL && w == width && h == height);
        DecodeRun full = decode_at(budget, &png, width, height, width, height);
        if (full.status != IMAGE_DECODE_SUCCEEDED
            || memcmp(full.pixels, expected, (size_t) width * height * 4u) != 0) {
            fprintf(stderr, "png depth=%d color=%d trns=%d not stb-exact\n",
                    formats[i][0], formats[i][1], formats[i][2]);
            return 1;
        }
        DecodeRun reduced = decode_at(budget, &png, width, height, 61, 37);
        unsigned char *reference = nearest_reference(expected, width, height,
                                                     61, 37);
        if (reduced.status != IMAGE_DECODE_SUCCEEDED
            || reduced.output_bytes != 61u * 37u * 4u
            || memcmp(reduced.pixels, reference, 61u * 37u * 4u) != 0) {
            fprintf(stderr, "png depth=%d color=%d trns=%d reduced differs\n",
                    formats[i][0], formats[i][1], formats[i][2]);
            return 1;
        }
        image_resource_free_decoded(budget, full.pixels);
        image_resource_free_decoded(budget, reduced.pixels);
        free(reference);
        stbi_image_free(expected);
        free(png.data);
    }
    CHECK(budget->current == 0);
    return 0;
}

/* A 2400x1600 RGBA PNG shown at 480x320 never has a source-sized surface:
   the decode's Budget peak is the 600 KiB target plus zlib's window, a
   16 KiB scanline batch, one RGBA row and the column table, and the pixels
   are the previous path's exactly. That path held stb's inflated stream and
   the 15 MiB RGBA source. */
static int test_large_png_peak(Budget *budget)
{
    const int width = 2400, height = 1600, tw = 480, th = 320;
    unsigned char *source = synthetic_image(width, height, 4);
    Bytes png = png_encode(width, height, 8, 6, 4, source,
                           (size_t) width * 4u, NULL, 0, NULL, 0);
    DecodeRun run = decode_at(budget, &png, width, height, tw, th);
    size_t target_bytes = (size_t) tw * th * 4u;
    fprintf(stderr, "large png: peak=%zu target=%zu working=%zu\n",
            run.peak_delta, target_bytes, run.peak_delta - target_bytes);
    CHECK(run.status == IMAGE_DECODE_SUCCEEDED
          && run.output_bytes == target_bytes);
    CHECK(run.peak_delta <= target_bytes + 192u * 1024u);
    unsigned char *reference = nearest_reference(source, width, height,
                                                 tw, th);
    CHECK(memcmp(run.pixels, reference, target_bytes) == 0);
    image_resource_free_decoded(budget, run.pixels);
    free(reference);
    free(png.data);
    free(source);
    CHECK(budget->current == 0);
    return 0;
}

static Bytes jpeg_synthetic(int width, int height, int channels, int quality)
{
    unsigned char *source = synthetic_image(width, height, channels);
    Bytes jpeg = {0};
    if (stbi_write_jpg_to_func(write_callback, &jpeg, width, height,
                               channels, source, quality) == 0) abort();
    free(source);
    return jpeg;
}

/* stb_image_write emits three-component JPEGs even for one-channel input.
   Build an actual single-component baseline image with varying DC blocks. */
static void jpeg_bits(Bytes *out, unsigned value, unsigned count,
    unsigned *pending, unsigned *pending_count)
{
    for (unsigned bit = count; bit > 0; bit--) {
        *pending = (*pending << 1) | ((value >> (bit - 1)) & 1u);
        if (++*pending_count == 8) {
            unsigned char byte = (unsigned char) *pending;
            bytes_append(out, &byte, 1);
            if (byte == 255) {
                byte = 0;
                bytes_append(out, &byte, 1);
            }
            *pending_count = 0;
            *pending = 0;
        }
    }
}

static Bytes jpeg_gray_blocks(int width, int height)
{
    Bytes out = {0};
    const unsigned char head[] = {255,216,255,219,0,67,0};
    bytes_append(&out, head, sizeof(head));
    unsigned char quant[64];
    memset(quant, 1, sizeof(quant));
    bytes_append(&out, quant, sizeof(quant));
    const unsigned char frame[] = {255,192,0,11,8,
        (unsigned char)(height >> 8),(unsigned char)height,
        (unsigned char)(width >> 8),(unsigned char)width,1,1,17,0};
    bytes_append(&out, frame, sizeof(frame));
    unsigned char tables[51] = {255,196,0,49,0};
    tables[8] = 12; /* DC categories 0..11 all have four-bit codes. */
    for (unsigned i = 0; i < 12; i++) tables[21 + i] = (unsigned char)i;
    tables[33] = 16; /* AC table zero; its sole symbol is EOB. */
    tables[34] = 1;
    bytes_append(&out, tables, sizeof(tables));
    const unsigned char scan[] = {255,218,0,8,1,1,0,0,63,0};
    bytes_append(&out, scan, sizeof(scan));
    unsigned pending = 0, count = 0;
    int previous = 0;
    for (int y = 0; y < height; y += 8) for (int x = 0; x < width; x += 8) {
        int dc = (32 + ((x / 8 * 17 + y / 8 * 31) % 192) - 128) * 8;
        int delta = dc - previous;
        previous = dc;
        unsigned magnitude = (unsigned)(delta < 0 ? -delta : delta), bits = 0;
        for (unsigned n = magnitude; n != 0; n >>= 1) bits++;
        jpeg_bits(&out, bits, 4, &pending, &count);
        if (bits) jpeg_bits(&out, delta < 0
            ? (unsigned)(delta - 1) & ((1u << bits) - 1u) : (unsigned)delta,
            bits, &pending, &count);
        jpeg_bits(&out, 0, 1, &pending, &count);
    }
    if (count) jpeg_bits(&out, 255, 8 - count, &pending, &count);
    const unsigned char end[] = {255,217};
    bytes_append(&out, end, sizeof(end));
    return out;
}

static bool cancel_gray_row(void *context, const char *phase, size_t units)
{
    (void)context;
    (void)units;
    return strcmp(phase,"image-jpeg-decode")!=0;
}

static int test_jpeg_gray_rows(Budget *budget)
{
    static const int sizes[][4] = {{621,877,465,658},{97,65,73,49},
        {9,17,8,13},{64,64,64,49},{1,17,1,13}};
    for (size_t i = 0; i < sizeof(sizes)/sizeof(sizes[0]); i++) {
        int w=sizes[i][0], h=sizes[i][1], tw=sizes[i][2], th=sizes[i][3];
        Bytes jpeg = jpeg_gray_blocks(w,h);
        int rw=0,rh=0,n=0;
        unsigned char *full = stbi_load_from_memory(jpeg.data,
            (int)jpeg.length,&rw,&rh,&n,4);
        CHECK(full != NULL && rw==w && rh==h && n==1);
        unsigned char *reference = nearest_reference(full,w,h,tw,th);
        stbi_image_free(full);
        size_t bytes=(size_t)tw*th*4u, limit=budget->limit;
        budget->limit = bytes + 32u*1024u;
        DecodeRun run=decode_at(budget,&jpeg,w,h,tw,th);
        CHECK(run.status == IMAGE_DECODE_SUCCEEDED);
        CHECK(run.peak_delta <= bytes + 32u*1024u);
        CHECK(memcmp(run.pixels,reference,bytes)==0);
        image_resource_free_decoded(budget,run.pixels);
        budget->limit=limit;
        ImageResource image={.encoded=jpeg.data,.encoded_length=jpeg.length,
            .source_width=w,.source_height=h,.width=tw,.height=th};
        unsigned char *gray=NULL;
        TilefinchPlatformServices services={.cooperate=cancel_gray_row};
        tilefinch_platform_set_services(&services);
        CHECK(image_resource_decode_gray_checked(&image,budget,&gray)
              ==IMAGE_DECODE_TRANSIENT_FAILURE && gray==NULL);
        tilefinch_platform_set_services(NULL);
        CHECK(budget->current==0);
        budget->limit=bytes/4u+32u*1024u;
        CHECK(image_resource_decode_gray_checked(&image,budget,&gray)
              ==IMAGE_DECODE_SUCCEEDED);
        for(size_t pixel=0;pixel<bytes/4u;pixel++)
            CHECK(gray[pixel]==reference[pixel*4u]);
        image_resource_free_decoded(budget,gray);
        budget->limit=limit;
        /* Every optional allocation must roll back and permit a clean retry. */
        for(size_t point=0;point<4;point++) {
            budget_inject_failure_after(budget,point);
            ImageDecodeStatus status=image_resource_decode_gray_checked(
                &image,budget,&gray);
            budget_clear_failure_injection(budget);
            if(status==IMAGE_DECODE_SUCCEEDED)
                image_resource_free_decoded(budget,gray);
            else CHECK(status==IMAGE_DECODE_TRANSIENT_FAILURE && gray==NULL);
            CHECK(budget->current==0);
        }
        if(i==0) {
            /* Render the same samples through the normal RGBA and compact
               pressure paths. Cache hits must remain exact too. */
            uint16_t frames[2][96u*64u];
            for(unsigned lane=0;lane<2;lane++) {
                ImageResource source=image;
                if(lane==0) {
                    source.pixels=reference;
                    source.encoded=NULL;
                    source.width=tw;
                    source.height=th;
                } else {source.width=w;source.height=h;}
                DrawCommand command={.type=DRAW_IMAGE,.image=&source,
                    .x=-19,.y=-31,.width=tw,.height=th,.opacity_scale=193,
                    .image_fit=LAYOUT_IMAGE_FIT_STRETCH};
                LayoutDocument layout={.budget=budget,.commands=&command,
                    .count=1,.width=96,.scroll_width=96,.height=64,
                    .page_background=0x102040};
                TileCache cache={0};
                CHECK(tile_cache_init(&cache,budget,&layout,1));
                CHECK(tile_cache_set_frame(&cache,frames[lane],96u*64u));
                if(lane==1) budget->limit=budget->current+400u*1024u;
                CHECK(tile_cache_render_frame(&cache,0,96,64,NULL));
                if(lane==1) {
                    bool compact=false;
                    for(size_t n=0;n<TILEFINCH_IMAGE_CACHE_ENTRIES;n++)
                        compact|=cache.scaled_images[n].valid
                            && cache.scaled_images[n].grayscale;
                    CHECK(compact);
                    CHECK(memcmp(frames[0],frames[1],sizeof(frames[0]))==0);
                    tile_cache_invalidate_rect(&cache,0,0,96,64);
                    CHECK(tile_cache_render_frame(&cache,0,96,64,NULL));
                    CHECK(memcmp(frames[0],frames[1],sizeof(frames[0]))==0);
                }
                budget->limit=limit;
                tile_cache_destroy(&cache);
                CHECK(budget->current==0);
            }
        }
        free(reference);
        free(jpeg.data);
        CHECK(budget->current==0);
    }
    return 0;
}

static int test_jpeg_incomplete_header(Budget *budget)
{
    Bytes jpeg = jpeg_synthetic(97, 65, 3, 85);
    size_t scan = 2;
    while (scan + 3 < jpeg.length && jpeg.data[scan + 1] != 0xda) {
        CHECK(jpeg.data[scan] == 0xff);
        size_t segment = ((size_t)jpeg.data[scan + 2] << 8)
            | jpeg.data[scan + 3];
        CHECK(segment >= 2 && segment <= jpeg.length - scan - 2);
        scan += segment + 2;
    }
    CHECK(scan + 3 < jpeg.length && jpeg.data[scan + 1] == 0xda);
    /* No entropy scan means no initialized component samples. Reject the
       header instead of publishing arbitrary contents of decoder storage. */
    size_t length = jpeg.length;
    jpeg.length = scan;
    DecodeRun run = decode_at(budget, &jpeg, 97, 65, 49, 33);
    CHECK(run.status == IMAGE_DECODE_DETERMINISTIC_FAILURE && run.pixels == NULL);
    CHECK(budget->current == 0);
    for (size_t prefix = 2; prefix < scan; prefix++) {
        jpeg.length = prefix;
        run = decode_at(budget, &jpeg, 97, 65, 49, 33);
        CHECK(run.status == IMAGE_DECODE_DETERMINISTIC_FAILURE && run.pixels == NULL);
        CHECK(budget->current == 0);
    }
    jpeg.length = length;
    run = decode_at(budget, &jpeg, 97, 65, 49, 33);
    CHECK(run.status == IMAGE_DECODE_SUCCEEDED);
    image_resource_free_decoded(budget, run.pixels);
    CHECK(budget->current == 0);
    free(jpeg.data);
    return 0;
}

/* A JPEG is decoded at 1/2, 1/4 or 1/8 in the IDCT and finished by the
   row sampler: correct size, and a Budget peak of the target plus reduced
   planes instead of full-resolution ones (4:2:0 at 2400x1600: 5.6 MiB of
   planes before). Sampling averaged blocks is closer to an exact area
   average of the full decode than the previous point sampling of that decode
   was; that, plus a floor, is the quality bar. These synthetic pictures are
   adversarial (one-pixel lines, saturated chroma checkerboards). */
static int test_jpeg_scaled(Budget *budget)
{
    static const struct {
        int width, height, channels, quality, tw, th;
        double floor_db;
    } cases[] = {
        {2400, 1600, 3, 85, 480, 320, 22.0},   /* 4:2:0, shift 2 */
        {2400, 1600, 3, 95, 300, 200, 50.0},   /* 4:4:4, shift 3 */
        {333, 251, 3, 85, 100, 76, 22.0},      /* odd sizes, shift 1 */
        {333, 251, 1, 90, 160, 120, 25.0},     /* grayscale, shift 1 */
        /* One dimension, shift 0: the previous path's samples exactly. */
        {640, 480, 3, 90, 640, 200, 23.0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int width = cases[i].width, height = cases[i].height;
        int tw = cases[i].tw, th = cases[i].th;
        Bytes jpeg = jpeg_synthetic(width, height, cases[i].channels,
                                    cases[i].quality);
        CHECK(jpeg.length > 0);
        DecodeRun full = decode_at(budget, &jpeg, width, height, width, height);
        CHECK(full.status == IMAGE_DECODE_SUCCEEDED);
        size_t full_peak = full.peak_delta;
        unsigned char *reference = area_reference(full.pixels, width, height,
                                                  tw, th);
        unsigned char *previous = nearest_reference(full.pixels, width,
                                                    height, tw, th);
        double previous_quality = psnr(previous, reference,
                                       (size_t) tw * th);
        free(previous);
        image_resource_free_decoded(budget, full.pixels);
        DecodeRun run = decode_at(budget, &jpeg, width, height, tw, th);
        size_t target_bytes = (size_t) tw * th * 4u;
        double quality = run.pixels == NULL ? 0
            : psnr(run.pixels, reference, (size_t) tw * th);
        fprintf(stderr, "jpeg %dx%d c=%d q=%d -> %dx%d: peak=%zu "
                "target=%zu full-decode-peak=%zu psnr=%.2f "
                "(point sampling %.2f)\n",
                width, height, cases[i].channels, cases[i].quality, tw, th,
                run.peak_delta, target_bytes, full_peak, quality,
                previous_quality);
        CHECK(run.status == IMAGE_DECODE_SUCCEEDED
              && run.output_bytes == target_bytes);
        CHECK(quality >= cases[i].floor_db && quality >= previous_quality);
        /* Target, plus reduced planes (under 2x the target per dimension,
           at most three bytes per reduced pixel) and decoder state. */
        CHECK(run.peak_delta <= target_bytes + target_bytes * 3u
                                    + 160u * 1024u);
        if (width >= 2000) CHECK(run.peak_delta * 4u < full_peak);
        image_resource_free_decoded(budget, run.pixels);
        free(reference);
        free(jpeg.data);
    }
    CHECK(budget->current == 0);
    return 0;
}

/* libwebp's own scratch is charged to the decode's Budget as it allocates,
   rather than pre-reserved at eight bytes per source pixel. */
static int test_webp_accounting(Budget *budget)
{
    const int width = 1600, height = 1000, tw = 400, th = 250;
    Bytes webp = webp_solid(width, height, 200, 120, 40);
    DecodeRun run = decode_at(budget, &webp, width, height, tw, th);
    size_t target_bytes = (size_t) tw * th * 4u;
    size_t old_reservation = (size_t) width * height * 8u + webp.length;
    fprintf(stderr, "webp lossless %dx%d -> %dx%d: peak=%zu target=%zu "
            "previous reservation=%zu\n", width, height, tw, th,
            run.peak_delta, target_bytes, old_reservation);
    CHECK(run.status == IMAGE_DECODE_SUCCEEDED
          && run.output_bytes == target_bytes);
    CHECK(run.pixels[0] == 200 && run.pixels[1] == 120
          && run.pixels[2] == 40 && run.pixels[3] == 255
          && memcmp(run.pixels, run.pixels + target_bytes - 4u, 4u) == 0);
    /* libwebp's lossless decoder keeps a source-sized ARGB plane: it is
       visible in the peak, which still stays well under the reservation. */
    CHECK(run.peak_delta > target_bytes + (size_t) width * height * 4u);
    CHECK(run.peak_delta < old_reservation);
    image_resource_free_decoded(budget, run.pixels);
    free(webp.data);
    CHECK(budget->current == 0);
    return 0;
}

/* A refused decoder allocation must not publish partial pixels, retain
   scratch, or poison the same resource's next attempt. */
static int test_decode_allocation_refusals(Budget *budget)
{
    const int width = 97, height = 65, tw = 49, th = 33;
    Bytes encoded[] = {
        png_synthetic(width, height, 8, 6, false),
        jpeg_synthetic(width, height, 3, 85),
        webp_solid(width, height, 200, 120, 40)
    };
    const char *const names[] = {"png", "jpeg", "webp"};
    for (size_t format = 0; format < sizeof(encoded)/sizeof(encoded[0]); format++) {
        budget_inject_failure_after(budget, SIZE_MAX);
        DecodeRun control = decode_at(budget, &encoded[format], width, height,
                                      tw, th);
        CHECK(control.status == IMAGE_DECODE_SUCCEEDED && control.pixels != NULL);
        size_t attempts = SIZE_MAX - budget->failure_injection_countdown;
        budget_clear_failure_injection(budget);
        size_t pixels_length = (size_t) tw * th * 4u;
        unsigned char reference[49u * 33u * 4u];
        memcpy(reference, control.pixels, pixels_length);
        image_resource_free_decoded(budget, control.pixels);
        CHECK(budget->current == 0 && attempts > 0 && attempts < 512);
        for (size_t point = 0; point <= attempts; point++) {
            budget_inject_failure_after(budget, point);
            DecodeRun run = decode_at(budget, &encoded[format], width, height,
                                      tw, th);
            bool refused = !budget->failure_injection_enabled;
            budget_clear_failure_injection(budget);
            if (point < attempts) CHECK(refused);
            if (run.status == IMAGE_DECODE_SUCCEEDED) {
                CHECK(run.pixels != NULL
                      && memcmp(run.pixels, reference, pixels_length) == 0);
                image_resource_free_decoded(budget, run.pixels);
            } else {
                CHECK(refused && run.status == IMAGE_DECODE_TRANSIENT_FAILURE
                      && run.pixels == NULL);
            }
            CHECK(budget->current == 0 && budget->accounting_repair_count == 0);
            run = decode_at(budget, &encoded[format], width, height, tw, th);
            CHECK(run.status == IMAGE_DECODE_SUCCEEDED && run.pixels != NULL
                  && memcmp(run.pixels, reference, pixels_length) == 0);
            image_resource_free_decoded(budget, run.pixels);
            CHECK(budget->current == 0 && budget->accounting_repair_count == 0);
        }
        fprintf(stderr, "%s decoder refusal boundaries=%zu\n", names[format],
                attempts + 1u);
    }
    for (size_t i = 0; i < sizeof(encoded)/sizeof(encoded[0]); i++)
        free(encoded[i].data);
    return 0;
}

/* A worker decode's arena stays charged until its result is collected,
   while the page's script, network and layout turns keep allocating. A
   submit that would leave them less than the worker reserve is refused,
   charging nothing, with the arena plus the reserve as the charge an image
   retry waits for. With the reserve free, the same decode runs. */
static int test_worker_arena_leaves_reserve(Budget *budget)
{
    const int width = 1200, height = 800, tw = 600, th = 400;
    Bytes jpeg = jpeg_synthetic(width, height, 3, 85);
    CHECK(jpeg.length > 0);
    unsigned char *copy = budget_malloc(budget, jpeg.length);
    CHECK(copy != NULL);
    memcpy(copy, jpeg.data, jpeg.length);
    BrowserSharedBody *body = browser_shared_body_take(budget, copy,
                                                       jpeg.length);
    CHECK(body != NULL);
    ImageResource image = {
        .encoded = body->data, .encoded_body = body,
        .encoded_length = jpeg.length,
        .source_width = width, .source_height = height,
        .width = tw, .height = th
    };
    size_t arena = 0;
    for (unsigned pass = 0; pass < 2u; pass++) {
        /* The first pass starts the worker; the second measures. */
        size_t base = budget->current;
        budget->peak = base;
        uint32_t token = 0;
        size_t refused = 0;
        CHECK(image_decode_worker_submit(&image, budget, &token, &refused)
                  == IMAGE_DECODE_SUBMIT_ACCEPTED && refused == 0);
        arena = budget->peak - base;
        /* The host worker decodes within the submit. */
        ImageDecodeWorkerResult result = {0};
        CHECK(image_decode_worker_collect(token, &result));
        CHECK(result.status == IMAGE_DECODE_SUCCEEDED
              && result.pixels != NULL);
        budget_free(budget, result.pixels);
        if (pass == 1u) CHECK(budget->current == base);
    }
    size_t limit = budget->limit;
    size_t base = budget->current;
    /* The arena fits, but would leave less than the reserve. */
    budget->limit = base + arena + 64u * 1024u;
    uint32_t token = 0;
    size_t refused = 0;
    ImageDecodeSubmitResult submit =
        image_decode_worker_submit(&image, budget, &token, &refused);
    fprintf(stderr, "worker arena=%zu refused=%zu at %zu free\n", arena,
            refused, budget_remaining(budget));
    CHECK(submit == IMAGE_DECODE_SUBMIT_REJECTED && token == 0
          && budget->current == base
          && refused >= arena + IMAGE_DECODE_WORKER_RESERVE);
    budget->limit = base + refused;
    CHECK(image_decode_worker_submit(&image, budget, &token, &refused)
              == IMAGE_DECODE_SUBMIT_ACCEPTED);
    ImageDecodeWorkerResult result = {0};
    CHECK(image_decode_worker_collect(token, &result));
    CHECK(result.status == IMAGE_DECODE_SUCCEEDED && result.pixels != NULL);
    budget_free(budget, result.pixels);
    budget->limit = limit;
    browser_shared_body_release(body);
    free(jpeg.data);
    CHECK(images_decode_worker_shutdown(budget) && budget->current == 0);
    return 0;
}

#include "suites/image_decode_webp_alpha.inc"
#include "suites/image_decode_progressive.inc"
#include "suites/image_decode_fallback.inc"
#include "suites/image_decode_held.inc"

/* A photograph taken with the camera on its side is shown upright, with its
   sides exchanged, at every size and on both decoders. */
static int test_jpeg_orientation(Budget *budget)
{
    enum { WIDTH = 48, HEIGHT = 32 };
    Bytes plain = jpeg_synthetic(WIDTH, HEIGHT, 3, 90);
    for (unsigned form = 0; form < 32u; form++) {
        unsigned orientation = form % 8u + 1u;
        bool little = (form & 8u) != 0;
        int shrink = (form & 16u) != 0 ? 4 : 1;
        int width = WIDTH / shrink, height = HEIGHT / shrink;
        unsigned char record[] = {
            0xff, 0xe1, 0, 34, 'E', 'x', 'i', 'f', 0, 0,
            'M', 'M', 0, 42, 0, 0, 0, 8, 0, 1,
            0x01, 0x12, 0, 3, 0, 0, 0, 1, 0, (unsigned char) orientation,
            0, 0, 0, 0, 0, 0};
        static const unsigned char other[] = {
            'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0,
            0x12, 0x01, 3, 0, 1, 0, 0, 0, 0, 0};
        if (little) {
            memcpy(record + 10, other, sizeof(other));
            record[28] = (unsigned char) orientation;
        }
        Bytes turned = {0};
        bytes_append(&turned, plain.data, 2);
        bytes_append(&turned, record, sizeof(record));
        bytes_append(&turned, plain.data + 2, plain.length - 2);
        int shown_width = 0, shown_height = 0, components = 0;
        CHECK(image_decode_probe_info(budget, turned.data, turned.length,
                  &shown_width, &shown_height, &components, NULL)
                  == IMAGE_DECODE_PROBE_SUPPORTED);
        bool sideways = orientation >= 5u;
        CHECK(shown_width == (sideways ? HEIGHT : WIDTH)
              && shown_height == (sideways ? WIDTH : HEIGHT));
        DecodeRun stored = decode_at(budget, &plain, WIDTH, HEIGHT, width,
                                     height);
        int across = sideways ? height : width;
        int down = sideways ? width : height;
        DecodeRun upright = decode_at(budget, &turned, shown_width,
                                      shown_height, across, down);
        ImageDecodeWorkerResult worker = jpeg_worker_decode(
            budget, &turned, shown_width, shown_height, across, down, NULL);
        CHECK(stored.pixels != NULL && upright.pixels != NULL
              && worker.pixels != NULL && worker.source_width == shown_width
              && worker.source_height == shown_height
              && memcmp(upright.pixels, worker.pixels,
                        (size_t) across * (size_t) down * 4u) == 0);
        /* Where the picture's upper left corner and the next pixel of its
           first row went (Exif 2.3, 4.6.4). */
        static const int corner[8][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1},
                                         {0, 0}, {1, 0}, {1, 1}, {0, 1}};
        int x = corner[orientation - 1u][0] * (across - 1);
        int y = corner[orientation - 1u][1] * (down - 1);
        int next_x = sideways ? x : x == 0 ? 1 : x - 1;
        int next_y = !sideways ? y : y == 0 ? 1 : y - 1;
        CHECK(memcmp(stored.pixels, upright.pixels + (y * across + x) * 4, 4)
                  == 0
              && memcmp(stored.pixels + 4,
                        upright.pixels + (next_y * across + next_x) * 4, 4)
                  == 0);
        image_resource_free_decoded(budget, stored.pixels);
        image_resource_free_decoded(budget, upright.pixels);
        budget_free(budget, worker.pixels);
        /* A record cut short says nothing. */
        for (size_t cut = 2; form < 16u && cut < 40u; cut++) {
            unsigned char *part = malloc(cut);
            CHECK(part != NULL);
            memcpy(part, turned.data, cut);
            (void) image_decode_probe_info(budget, part, cut, &shown_width,
                                           &shown_height, &components, NULL);
            free(part);
        }
        free(turned.data);
    }
    free(plain.data);
    CHECK(images_decode_worker_shutdown(budget) && budget->current == 0);
    return 0;
}

static int test_rebuild_during_detached_decode(Budget *budget)
{
    CHECK(budget_install_lexbor(budget));
    /* Generated solid-color 8x8 JPEG. Pre-encode this fixture rather than
       invoking stb's test writer, whose signed bit-buffer shifts trip UBSan. */
    static const char jpeg[] = "data:image/jpeg;base64,"
        "/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAUDBAQEAwUEBAQFBQUGBwwIBwcHBw8LCwkM"
        "EQ8SEhEPERETFhwXExQaFRERGCEYGh0dHx8fExciJCIeJBweHx7/2wBDAQUFBQcGBw4I"
        "CA4eFBEUHh4eHh4eHh4eHh4eHh4eHh4eHh4eHh4eHh4eHh4eHh4eHh4eHh4eHh4e"
        "Hh4eHh4eHh4eHh7/wAARCAAIAAgDASIAAhEBAxEB/8QAHwAAAQUBAQEBAQEAAAAAAAAA"
        "AAECAwQFBgcICQoL/8QAtRAAAgEDAwIEAwUFBAQAAAF9AQIDAAQRBRIhMUEGE1FhByJx"
        "FDKBkaEII0KxwRVS0fAkM2JyggkKFhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpTVFVW"
        "V1hZWmNkZWZnaGlqc3R1dnd4eXqDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2"
        "t7i5usLDxMXGx8jJytLT1NXW19jZ2uHi4+Tl5ufo6erx8vP09fb3+Pn6/8QAHwEAAwEB"
        "AQEBAQEBAQAAAAAAAAECAwQFBgcICQoL/8QAtREAAgECBAQDBAcFBAQAAQJ3AAECAxEEBSEx"
        "BhJBUQdhcRMiMoEIFEKRobHBCSMzUvAVYnLRChYkNOEl8RcYGRomJygpKjU2Nzg5OkNERUZH"
        "SElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3eHl6goOEhYaHiImKkpOUlZaXmJmaoqOkpaanqKmq"
        "srO0tba3uLm6wsPExcbHyMnK0tPU1dbX2Nna4uPk5ebn6Onq8vP09fb3+Pn6/9oADAMBAAIR"
        "AxEAPwDzmiiiv0U+EP/Z";
    static BrowserSession cache;
    static NavigationSession navigation;
    CHECK(browser_session_init(&cache, budget, MIB));
    unsigned char *copy = NULL;
    size_t length = 0;
    char mime[32];
    CHECK(data_url_decode(budget, jpeg, sizeof(jpeg)-1u, 4096u, &copy,
        &length, mime, sizeof(mime)) == DATA_URL_DECODED);
    BrowserSharedBody *body = browser_shared_body_take(budget, copy, length);
    CHECK(body != NULL);
    TilefinchRequestContext context = {
        .target_url = "https://preload.test/image.jpg",
        .initiator_url = "https://preload.test/",
        .top_level_url = "https://preload.test/", .method = "GET",
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .destination = TILEFINCH_DESTINATION_IMAGE};
    TilefinchResourceGrant grant = {.destination = TILEFINCH_DESTINATION_IMAGE,
        .mode = TILEFINCH_REQUEST_MODE_NO_CORS,
        .credentials = TILEFINCH_CREDENTIALS_INCLUDE,
        .final_same_origin = true, .final_same_site = true};
    CHECK(browser_session_cache_put_http_shared_resource(&cache,
        context.target_url, body, "", "", "image/jpeg", "immutable", "",
        tilefinch_platform_monotonic_time_ns(), &context, &grant)
        && browser_session_cache_set_resource_response_provenance(&cache,
            context.target_url, &context, context.target_url, "")
        && navigation_init(&navigation, budget, 2));
    browser_shared_body_release(body);
    navigation_attach_browser_session(&navigation, &cache);
    navigation_enable_scripts(&navigation, 8u * MIB, 1500);
    navigation_enable_external_resources(&navigation, 2, 32768, 32768,
        4, 65536, 65536, MIB, 1500);
    const char page[] = "<!doctype html><style>p{height:800px}</style>"
        "<a href=/next>Keep reading</a><p>Readable article</p>";
    CHECK(navigation_commit_html(&navigation, navigation_begin(&navigation),
        "https://preload.test/", page, sizeof(page)-1u, 480, NULL, NULL, true));
    CHECK(script_runtime_evaluate_diagnostic(navigation.page.runtime,
        "globalThis.loads=0;globalThis.errors=0;globalThis.preload=new Image();"
        "preload.onload=()=>loads++;preload.onerror=()=>errors++;"
        "preload.src='/image.jpg'", "<detached-decode>",
        &navigation.page.script_result));
    for (size_t i = 0; i < 32u && !image_decode_busy(); i++)
        CHECK(script_runtime_advance(navigation.page.runtime, 0, 0,
                                    &navigation.page.script_result));
    CHECK(image_decode_busy());
    /* The decoder result still belongs to the preload. A generic resource
       consumer must not steal it simply because the host worker is READY. */
    CHECK(!images_decode_worker_wait_cancelled(budget) && image_decode_busy());
    CHECK(navigation_set_scroll(&navigation, 100));
    navigation.style_rebuild_required = true;
    CHECK(navigation_relayout(&navigation)
        && navigation.page.loaded && navigation.page.runtime != NULL
        && navigation.page.layout.count != 0 && !image_decode_busy()
        && navigation_current(&navigation)->scroll_y == 100);
    for (size_t i = 0; i < 64u; i++)
        CHECK(navigation_advance_runtime(&navigation, 16, 4));
    CHECK(script_runtime_evaluate_diagnostic(navigation.page.runtime,
        "pocSummary=JSON.stringify([loads,errors,preload.complete,"
        "preload.naturalWidth,preload.naturalHeight])", "<preload-resumed>",
        &navigation.page.script_result)
        && strcmp(navigation.page.script_result.summary, "[1,0,true,8,8]") == 0);
    navigation_destroy(&navigation);
    CHECK(images_decode_worker_shutdown(budget));
    browser_session_destroy(&cache);
    CHECK(budget->current == 0 && budget_uninstall_lexbor(budget));
    return 0;
}

static void base64_append(char *out, size_t capacity, size_t *used,
                          const unsigned char *data, size_t length)
{
    static const char digits[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (size_t i = 0; i < length && *used + 4u < capacity; i += 3u) {
        unsigned value = (unsigned) data[i] << 16;
        if (i + 1u < length) value |= (unsigned) data[i + 1u] << 8;
        if (i + 2u < length) value |= data[i + 2u];
        out[(*used)++] = digits[(value >> 18) & 63u];
        out[(*used)++] = digits[(value >> 12) & 63u];
        out[(*used)++] = i + 1u < length ? digits[(value >> 6) & 63u] : '=';
        out[(*used)++] = i + 2u < length ? digits[value & 63u] : '=';
    }
    out[*used] = '\0';
}

static const ImageResource *background_with_source(
    const ImageResources *images, int width, int height)
{
    for (size_t i = 0; i < images->count; i++) {
        const ImageResource *item = &images->items[i];
        if (item->is_background && item->source_width == width
            && item->source_height == height) return item;
    }
    return NULL;
}

/* A CSS background decoded while its element's layout is known is decoded
   at the tile that layout paints, from the box and background-size: a cover
   background in a short, wide box keeps more source width than the viewport
   (the clamp that once made a 1448 px banner blocky), a small box gets a
   small decode, and auto size keeps the natural size. On the first commit,
   before any layout exists, a WebP background stays encoded until the
   commit's layout is built and is then decoded at the tile it paints,
   before that layout is painted. A background target a layout recorded
   (a visual batch, a preview's priority targets) carries its box and
   background-size, so its eager decode takes the same tile rather than a
   viewport-wide copy. */
static int test_background_decodes_at_layout_tile(Budget *budget)
{
    CHECK(budget_install_lexbor(budget));
    Bytes banner = webp_solid(1920, 384, 30, 60, 200);
    Bytes icon = webp_solid(512, 512, 200, 40, 40);
    Bytes natural = webp_solid(64, 32, 40, 200, 40);
    static char page[8192];
    size_t used = (size_t) snprintf(page, sizeof(page),
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0}div{background-repeat:no-repeat}"
        "#banner{width:480px;height:200px;background-size:cover;"
        "background-image:url(data:image/webp;base64,");
    base64_append(page, sizeof(page), &used, banner.data, banner.length);
    used += (size_t) snprintf(page + used, sizeof(page) - used,
        ")}#icon{width:32px;height:32px;background-size:cover;"
        "background-image:url(data:image/webp;base64,");
    base64_append(page, sizeof(page), &used, icon.data, icon.length);
    used += (size_t) snprintf(page + used, sizeof(page) - used,
        ")}#natural{width:200px;height:100px;"
        "background-image:url(data:image/webp;base64,");
    base64_append(page, sizeof(page), &used, natural.data, natural.length);
    used += (size_t) snprintf(page + used, sizeof(page) - used,
        ")}</style><div id=banner></div><div id=icon></div>"
        "<div id=natural></div>");
    CHECK(used + 1u < sizeof(page));
    free(banner.data);
    free(icon.data);
    free(natural.data);
    static NavigationSession navigation;
    CHECK(navigation_init(&navigation, budget, 2));
    navigation_enable_external_resources(&navigation, 2, 32768, 32768,
        8, 4u * MIB, 4u * MIB, 8u * MIB, 1500);
    CHECK(navigation_commit_html(&navigation, navigation_begin(&navigation),
        "https://banner.test/", page, used, 480, NULL, NULL, true));
    const ImageResource *wide = background_with_source(
        &navigation.page.images, 1920, 384);
    const ImageResource *small = background_with_source(
        &navigation.page.images, 512, 512);
    const ImageResource *kept = background_with_source(
        &navigation.page.images, 64, 32);
    CHECK(wide != NULL && wide->pixels != NULL
          && wide->width == 1000 && wide->height == 200
          && wide->full_width == 1920 && wide->full_height == 384
          && (wide->retarget_flags & IMAGE_RETARGET_SHRUNK) != 0
          && (wide->retarget_flags & IMAGE_RETARGET_AWAITING_LAYOUT) == 0);
    CHECK(small != NULL && small->pixels != NULL
          && small->width == 32 && small->height == 32);
    CHECK(kept != NULL && kept->pixels != NULL
          && kept->width == 64 && kept->height == 32);
    CHECK(wide->pixels[2] == 200 && small->pixels[0] == 200);
    CHECK(navigation.page.images.stats.decoded_bytes
          == (1000u * 200u + 32u * 32u + 64u * 32u) * 4u);
    /* A rebuild after layout decodes again, at the painted tile. */
    navigation.style_rebuild_required = true;
    CHECK(navigation_relayout(&navigation) && navigation.page.loaded);
    wide = background_with_source(&navigation.page.images, 1920, 384);
    small = background_with_source(&navigation.page.images, 512, 512);
    kept = background_with_source(&navigation.page.images, 64, 32);
    if (wide == NULL || small == NULL || kept == NULL
        || wide->width != 1000 || wide->height != 200
        || small->width != 32 || small->height != 32
        || kept->width != 64 || kept->height != 32)
        fprintf(stderr, "background tiles %dx%d %dx%d %dx%d\n",
                wide == NULL ? 0 : wide->width, wide == NULL ? 0 : wide->height,
                small == NULL ? 0 : small->width,
                small == NULL ? 0 : small->height,
                kept == NULL ? 0 : kept->width, kept == NULL ? 0 : kept->height);
    CHECK(wide != NULL && wide->pixels != NULL
          && wide->width == 1000 && wide->height == 200
          && wide->full_width == 1920 && wide->full_height == 384);
    CHECK(small != NULL && small->pixels != NULL
          && small->width == 32 && small->height == 32);
    CHECK(kept != NULL && kept->width == 64 && kept->height == 32);
    /* The decoded colour survives the reduction. */
    CHECK(wide->pixels[2] == 200 && small->pixels[0] == 200);

    /* Priority targets: a preview layout without the images records each
       unresolved background with its box and background-size. */
    static ImageResources fresh;
    memset(&fresh, 0, sizeof(fresh));
    LayoutDocument preview = {0};
    bool truncated = false;
    CHECK(layout_build_context_preview(
        &preview, budget, &navigation.page.document,
        &navigation.page.stylesheet, navigation.fonts, &fresh,
        &navigation.viewport, NULL, 4 * navigation.viewport.css_height,
        &truncated));
    CHECK(preview.visual_priority_count == 3);
    ImagePriorityTarget targets[3];
    memcpy(targets, preview.visual_priority_targets, sizeof(targets));
    layout_destroy(&preview);
    for (size_t i = 0; i < 3; i++)
        CHECK(targets[i].kind == IMAGE_PRIORITY_KIND_BACKGROUND
              && targets[i].background_sized);
    CHECK(targets[0].display_width == 480 && targets[0].display_height == 200
          && targets[0].background_fit == LAYOUT_IMAGE_FIT_COVER);
    CHECK(targets[1].display_width == 32 && targets[1].display_height == 32);
    /* Without a scale the loader keeps its viewport clamp. */
    CHECK(images_load_external_priority_targets(
        &navigation.page.document, &navigation.page.stylesheet, &fresh,
        targets, 3, budget, "https://banner.test/", "https://banner.test/",
        NULL, 8, 4u * MIB, 4u * MIB, 8u * MIB, 1500, NULL, NULL));
    wide = background_with_source(&fresh, 1920, 384);
    CHECK(wide != NULL && wide->pixels != NULL
          && wide->width == 480 && wide->height == 96);
    images_destroy(&fresh);
    /* With the page's scale lent, each takes the tile it paints. */
    memset(&fresh, 0, sizeof(fresh));
    ImageLayoutBoxes scale;
    layout_lend_image_scale(&navigation.viewport, &scale);
    images_set_layout_boxes(&fresh, &scale);
    CHECK(images_load_external_priority_targets(
        &navigation.page.document, &navigation.page.stylesheet, &fresh,
        targets, 3, budget, "https://banner.test/", "https://banner.test/",
        NULL, 8, 4u * MIB, 4u * MIB, 8u * MIB, 1500, NULL, NULL));
    images_set_layout_boxes(&fresh, NULL);
    wide = background_with_source(&fresh, 1920, 384);
    small = background_with_source(&fresh, 512, 512);
    kept = background_with_source(&fresh, 64, 32);
    CHECK(wide != NULL && wide->pixels != NULL
          && wide->width == 1000 && wide->height == 200
          && wide->full_width == 1920 && wide->full_height == 384
          && (wide->retarget_flags & IMAGE_RETARGET_SHRUNK) != 0);
    CHECK(small != NULL && small->pixels != NULL
          && small->width == 32 && small->height == 32);
    CHECK(kept != NULL && kept->width == 64 && kept->height == 32);
    CHECK(wide->pixels[2] == 200 && small->pixels[0] == 200);
    images_destroy(&fresh);
    navigation_destroy(&navigation);
    CHECK(budget->current == 0 && budget_uninstall_lexbor(budget));
    return 0;
}

/* A full rebuild keeps the old layout's boxes for its image walk; each
   background's box lookup in them is a sorted search, so a page with many
   boxes and many backgrounds costs a few probes per background rather than
   a scan of every box. */
static int test_background_box_lookup_scales(Budget *budget)
{
    CHECK(budget_install_lexbor(budget));
    Bytes dot = webp_solid(4, 4, 10, 20, 30);
    enum { BOXES = 5000, BACKGROUNDS = 500 };
    size_t capacity = 64u * 1024u + BOXES * 24u;
    char *page = malloc(capacity);
    CHECK(page != NULL);
    size_t used = (size_t) snprintf(page, capacity,
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0}div{height:2px}"
        ".b{background-image:url(data:image/webp;base64,");
    base64_append(page, capacity, &used, dot.data, dot.length);
    used += (size_t) snprintf(page + used, capacity - used, ")}</style>");
    free(dot.data);
    for (int i = 0; i < BOXES; i++)
        used += (size_t) snprintf(page + used, capacity - used,
            i % (BOXES / BACKGROUNDS) == 0 ? "<div class=b></div>"
                                           : "<div></div>");
    CHECK(used + 1u < capacity);
    static NavigationSession navigation;
    CHECK(navigation_init(&navigation, budget, 2));
    navigation_enable_external_resources(&navigation, 2, 32768, 32768,
        8, 4u * MIB, 4u * MIB, 8u * MIB, 1500);
    CHECK(navigation_commit_html(&navigation, navigation_begin(&navigation),
        "https://boxes.test/", page, used, 480, NULL, NULL, true));
    free(page);
    CHECK(navigation.page.layout.node_box_count >= BOXES);
    tilefinch_test_faults()->layout_image_box_probes = 0;
    uint64_t started = tilefinch_platform_monotonic_time_us();
    navigation.style_rebuild_required = true;
    CHECK(navigation_relayout(&navigation) && navigation.page.loaded);
    uint64_t elapsed = tilefinch_platform_monotonic_time_us() - started;
    unsigned long long probes =
        tilefinch_test_faults()->layout_image_box_probes;
    printf("background box lookup: %llu probes, rebuild %llu us\n",
           probes, (unsigned long long) elapsed);
    CHECK(probes != 0 && probes <= BACKGROUNDS * 16u);
    navigation_destroy(&navigation);
    CHECK(budget->current == 0 && budget_uninstall_lexbor(budget));
    return 0;
}

/* With external resources off a full rebuild loads no images, so it frees
   the old layout's boxes with the layout rather than keeping them for an
   image walk: its peak holds one box array, not two. */
static int test_rebuild_without_resources_frees_boxes(Budget *budget)
{
    CHECK(budget_install_lexbor(budget));
    enum { BOXES = 20000 };
    size_t capacity = 1024u + BOXES * 12u;
    char *page = malloc(capacity);
    CHECK(page != NULL);
    size_t used = (size_t) snprintf(page, capacity,
        "<!doctype html><meta name=viewport content='width=device-width'>"
        "<style>body{margin:0}div{height:2px}</style>");
    for (int i = 0; i < BOXES; i++)
        used += (size_t) snprintf(page + used, capacity - used,
                                  "<div></div>");
    CHECK(used + 1u < capacity);
    static NavigationSession navigation;
    CHECK(navigation_init(&navigation, budget, 2));
    CHECK(navigation_commit_html(&navigation, navigation_begin(&navigation),
        "https://boxes.test/", page, used, 480, NULL, NULL, true));
    free(page);
    size_t box_bytes = navigation.page.layout.node_box_capacity
        * sizeof(LayoutNodeBox);
    CHECK(navigation.page.layout.node_box_count >= BOXES);
    /* After a warming rebuild, the next one's peak above its start: the
       replaced layout, boxes included, is freed before the new one is
       built, so this page's rebuild peaks about 1.2 box arrays up. Keeping
       the old array for an image walk that never runs raised it to 2.2. */
    navigation.style_rebuild_required = true;
    CHECK(navigation_relayout(&navigation) && navigation.page.loaded);
    size_t start = budget->current;
    budget->peak = start;
    navigation.style_rebuild_required = true;
    CHECK(navigation_relayout(&navigation) && navigation.page.loaded);
    size_t rise = budget->peak - start;
    if (rise >= box_bytes * 3u / 2u)
        fprintf(stderr, "rebuild rose %zu with %zu-byte box arrays\n",
                rise, box_bytes);
    CHECK(rise < box_bytes * 3u / 2u);
    navigation_destroy(&navigation);
    CHECK(budget->current == 0 && budget_uninstall_lexbor(budget));
    return 0;
}

/* Only web raster formats decode: BMP still does, while Photoshop, Targa,
   Softimage PIC and Netpbm bodies, each a valid 1x1 image of its format,
   are refused by the probe and by the decoder. */
static int test_non_web_formats_refused(Budget *budget)
{
    static const unsigned char bmp[] = {
        'B', 'M', 58, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0,
        40, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 24, 0,
        0, 0, 0, 0, 4, 0, 0, 0, 0x13, 0x0b, 0, 0, 0x13, 0x0b, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 0};
    static const unsigned char pnm[] = "P6\n1 1\n255\n\x01\x02\x03";
    static const unsigned char tga[] = {
        0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 24, 0, 1, 2, 3};
    static const unsigned char psd[] = {
        '8', 'B', 'P', 'S', 0, 1, 0, 0, 0, 0, 0, 0, 0, 3,
        0, 0, 0, 1, 0, 0, 0, 1, 0, 8, 0, 3,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3};
    static const unsigned char pic[] = {
        0x53, 0x80, 0xf6, 0x34, /* then 84 bytes of comment and padding */
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        'P', 'I', 'C', 'T', 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 8, 0, 0xe0, 1, 2, 3};
    static const struct {
        const unsigned char *bytes;
        size_t length;
        bool decodes;
    } cases[] = {
        {bmp, sizeof(bmp), true},
        {pnm, sizeof(pnm) - 1u, false},
        {tga, sizeof(tga), false},
        {psd, sizeof(psd), false},
        {pic, sizeof(pic), false},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int width = 0, height = 0, components = 0;
        ImageDecodeProbeResult probe = image_decode_probe_info(
            budget, cases[i].bytes, cases[i].length,
            &width, &height, &components, NULL);
        if ((probe == IMAGE_DECODE_PROBE_SUPPORTED) != cases[i].decodes) {
            fprintf(stderr, "format case %zu probe=%d\n", i, (int) probe);
            return 1;
        }
        Bytes encoded = {(unsigned char *) cases[i].bytes, cases[i].length,
                         cases[i].length};
        DecodeRun run = decode_at(budget, &encoded, 1, 1, 1, 1);
        CHECK((run.status == IMAGE_DECODE_SUCCEEDED) == cases[i].decodes);
        if (run.pixels != NULL) image_resource_free_decoded(budget, run.pixels);
        CHECK(budget->current == 0);
    }
    return 0;
}

static int test_distant_scan_yield(Budget *standard_budget)
{
    (void) standard_budget;
    enum { W = 64, H = 48, COUNT = 5, FIRST = 1, YIELDED = 3 };
    Budget budget;
    budget_init(&budget, 2u * MIB);
    unsigned char *source = synthetic_image(W, H, 4);
    Bytes png = {0};
    CHECK(stbi_write_png_to_func(write_callback, &png, W, H, 4, source, W * 4));
    free(source);
    lxb_dom_node_t nodes[COUNT] = {0};
    LayoutNodeBox geometry[COUNT] = {0};
    DrawCommand commands[COUNT] = {0};
    ImageResources images = {.budget = &budget, .count = COUNT, .capacity = COUNT};
    images.items = budget_calloc(&budget, COUNT, sizeof(*images.items));
    CHECK(images.items != NULL);
    for (size_t i = 0; i < COUNT; i++) {
        const int top = i == 1 ? 5 : 2048 + (int) i * H;
        geometry[i] = (LayoutNodeBox) {
            .node = &nodes[i], .y = top, .width = W, .height = H
        };
        commands[i] = (DrawCommand) {
            .type = DRAW_IMAGE, .image = &images.items[i], .y = top,
            .width = W, .height = H, .image_fit = LAYOUT_IMAGE_FIT_STRETCH
        };
        if (i == 2) continue; /* A near alias of the last entry. */
        unsigned char *encoded = budget_malloc(&budget, png.length);
        CHECK(encoded != NULL);
        memcpy(encoded, png.data, png.length);
        images.items[i] = (ImageResource) {
            .node = &nodes[i], .encoded = encoded, .encoded_length = png.length,
            .width = W, .height = H, .source_width = W, .source_height = H,
            .owns_encoded = true, .owns_pixels = true
        };
        images.items[i].pixels = image_resource_decode(&images.items[i], &budget);
        CHECK(images.items[i].pixels != NULL);
        images.stats.decoded_bytes += W * H * 4u;
    }
    free(png.data);
    images.items[2] = images.items[4];
    images.items[2].node = &nodes[2];
    images.items[2].owns_pixels = images.items[2].owns_encoded = false;
    geometry[2].y = commands[2].y = 10;
    unsigned long expected = crc32(0, images.items[YIELDED].pixels, W * H * 4u);
    ImageLayoutBoxes boxes = {
        .taken = geometry, .taken_count = COUNT, .reader_known = true,
        .reader_top = 0, .reader_bottom = 272, .reader_near = 544
    };
    images_set_layout_boxes(&images, &boxes);
    size_t released = images_reclaim_rebuildable_rasters(
        &images, NULL, 2u * W * H * 4u, FIRST);
    CHECK(released >= W * H * 4u && images.stats.decoded_bytes == 3u * W * H * 4u);
    CHECK(images.items[0].pixels != NULL && images.items[1].pixels != NULL
        && images.items[2].pixels == images.items[4].pixels
        && images.items[4].pixels != NULL);
    CHECK(images.items[YIELDED].pixels == NULL
        && image_resource_available(&images.items[YIELDED])
        && images.items[YIELDED].source_width == W
        && (images.items[YIELDED].retarget_flags & IMAGE_RETARGET_DISTANT) != 0);
    images_set_layout_boxes(&images, NULL);
    const LayoutDocument layout = {.commands = commands, .count = COUNT};
    const ImageRetargetReader reader = {.top = 0, .bottom = 272, .near = 544, .far = 1088};
    budget_inject_failure_after(&budget, 0);
    CHECK(images_retarget_display_step(&images, &layout, NULL, 1, &reader)
        == IMAGE_RETARGET_RETRY);
    CHECK(images.items[YIELDED].pixels == NULL);
    budget_clear_failure_injection(&budget);
    CHECK(images_retarget_display_step(&images, &layout, NULL, 1, &reader)
        == IMAGE_RETARGET_CHANGED);
    CHECK(images.items[YIELDED].pixels != NULL
        && crc32(0, images.items[YIELDED].pixels, W * H * 4u) == expected
        && (images.items[YIELDED].retarget_flags & IMAGE_RETARGET_DISTANT) == 0);
    /* A jump before the idle step must also restore the original pixels. */
    images_set_layout_boxes(&images, &boxes);
    CHECK(images_reclaim_rebuildable_rasters(&images, NULL, 1, FIRST)
        >= W * H * 4u);
    images_set_layout_boxes(&images, NULL);
    ImageRetargetReader jump = reader;
    jump.top = geometry[YIELDED].y;
    jump.bottom = jump.top + 272;
    CHECK(images_retarget_restore_near(&images, &layout, NULL, &jump, 2) == 1
        && images.items[YIELDED].pixels != NULL
        && crc32(0, images.items[YIELDED].pixels, W * H * 4u) == expected);
    images_destroy(&images);
    CHECK(budget.current == 0 && budget_categories_reconcile(&budget));
    return 0;
}

/* Closing a sibling view must not discard the survivor's uncollected JPEG. */
static int test_sibling_close_preserves_decode(Budget *budget)
{
    BrowserConfig config;
    char error[128];
    CHECK(browser_config_init_embedded(&config, 320, 180, budget->limit, false));
    BrowserEngine *first = browser_engine_create_shared(&config, budget, error, sizeof(error));
    CHECK(first);
    BrowserEngine *second = browser_engine_create_shared(&config, budget, error, sizeof(error));
    CHECK(second);
    FallbackWorkerHold hold;
    CHECK(fallback_hold_worker(budget, &hold));
    browser_engine_destroy(second);
    CHECK(fallback_release_worker(budget, &hold));
    browser_engine_destroy(first);
    CHECK(!budget->current && !budget_lexbor_is_installed(budget));
    return 0;
}

int main(int argc, char **argv)
{
    Budget budget;
    budget_init(&budget, 96u * MIB);
    const char *only = argc == 3 && strcmp(argv[1], "--only") == 0
        ? argv[2] : NULL;
    static const struct {
        const char *name;
        int (*run)(Budget *);
    } tests[] = {
        {"png-formats", test_png_formats},
        {"non-web-formats", test_non_web_formats_refused},
        {"large-png", test_large_png_peak},
        {"jpeg", test_jpeg_scaled},
        {"jpeg-gray-rows", test_jpeg_gray_rows},
        {"jpeg-incomplete-header", test_jpeg_incomplete_header},
        {"jpeg-orientation", test_jpeg_orientation},
        {"webp", test_webp_accounting},
        {"allocation-refusals", test_decode_allocation_refusals},
        {"worker-arena-reserve", test_worker_arena_leaves_reserve},
        {"worker-sibling", test_sibling_close_preserves_decode},
        {"progressive-cut", test_progressive_matches_cut_baseline},
        {"progressive-memory", test_progressive_scaled_memory},
        {"progressive-quality", test_progressive_scaled_quality},
        {"progressive-hostile", test_progressive_scaled_hostile},
        {"progressive-cut-short", test_progressive_cut_short_is_neutral},
        {"paint-fallback-half", test_paint_falls_back_to_half},
        {"paint-refusal-waits", test_refused_paint_waits_for_memory},
        {"paint-reduced-busy", test_busy_reduced_decode_retries},
        {"paint-upgrade-busy", test_busy_upgrade_keeps_reduced},
        {"paint-refused-png-cached", test_refused_png_paints_cached_decode},
        {"paint-reduced-uncacheable", test_uncacheable_reduced_decode_waits},
        {"worker-fallback-aligned", test_worker_fallback_matches_submit},
        {"reduced-load-grows", test_reduced_load_grows_when_it_fits},
        {"held-decode-once", test_large_picture_decoded_once_per_pass},
        {"layered-photo", test_layered_photo_decode},
        {"held-decode-pressure", test_pressure_frees_held_decode},
        {"held-paint-ahead", test_paint_ahead_holds_no_decode_between_runs},
        {"held-unreached-cache", test_unreached_cache_holds_no_decode},
        {"held-end-pass", test_end_paint_pass_frees_pending_hold},
        {"webp-alpha", test_webp_alpha_byte_history},
        {"webp-alpha-filters", test_webp_alpha_filters},
        {"rebuild-preload", test_rebuild_during_detached_decode},
        {"background-layout-tile", test_background_decodes_at_layout_tile},
        {"background-box-lookup", test_background_box_lookup_scales},
        {"rebuild-frees-boxes", test_rebuild_without_resources_frees_boxes},
        {"distant-scan-yield", test_distant_scan_yield},
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        if (only != NULL && strcmp(only, tests[i].name) != 0) continue;
        if (tests[i].run(&budget) != 0) return 1;
    }
    puts("image decode scaled tests passed");
    return 0;
}
