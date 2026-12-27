/* SVG raster parity: the decoder's pixels for a set of SVG documents at
   several raster sizes, against recorded goldens.

   With no arguments it checks the repository-owned fixtures in
   tests/fixtures/svg-raster against golden.tsv there (an FNV-1a hash of
   every RGBA byte, so any pixel change fails). The fixtures are written
   the way exporters write real artwork (8-9 significant digits, exponent
   forms, evenodd counters, strokes, arcs, gradients over curves,
   transforms, clips and nested viewports) without borrowing anyone's
   logo.

   Real-site artwork stays out of the repository; check it from a local
   corpus instead, as a pixel diff:

     tilefinch-svg-raster-parity-tests --record DIR FILE.svg...
     tilefinch-svg-raster-parity-tests --compare DIR [--tolerance N] FILE.svg...

   --record writes each raster to DIR (raw RGBA); --compare decodes again
   and reports, per raster, the pixels that differ and the largest channel
   difference, failing above the tolerance (default 0: identical).
   --print-golden prints golden.tsv for the repository fixtures, and
   --time FILE.svg... reports where decode time goes on this host. */
#include "tilefinch_test_common.h"
#include "../src/image_svg_decode_internal.h"
#include "../src/tilefinch_test_faults.h"

#include <errno.h>
#include <sys/stat.h>

#define FIXTURE_DIR TILEFINCH_TEST_SOURCE_DIR "/tests/fixtures/svg-raster"

static const char *const repository_fixtures[] = {
    FIXTURE_DIR "/wordmark.svg",
    FIXTURE_DIR "/strokes.svg",
    FIXTURE_DIR "/gradients.svg",
    FIXTURE_DIR "/transforms.svg",
    FIXTURE_DIR "/no-viewbox.svg",
    FIXTURE_DIR "/class-styles.svg",
    TILEFINCH_TEST_SOURCE_DIR "/fixtures/unified-mark.svg",
    TILEFINCH_TEST_SOURCE_DIR "/examples/treadline-arena/icon.svg"
};

/* Raster sizes asked for: the document's own size, then boxes that scale
   it down, up and out of proportion. */
static const int raster_sizes[][2] = {{0, 0}, {17, 13}, {64, 64}, {150, 45}};
#define RASTER_SIZE_COUNT (sizeof(raster_sizes) / sizeof(raster_sizes[0]))

static char *read_file(const char *path, size_t *length)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) return NULL;
    char *data = NULL;
    if (fseek(file, 0, SEEK_END) == 0) {
        long size = ftell(file);
        if (size >= 0 && fseek(file, 0, SEEK_SET) == 0) {
            data = malloc((size_t) size + 1u);
            if (data != NULL
                && fread(data, 1, (size_t) size, file) == (size_t) size) {
                data[size] = '\0';
                *length = (size_t) size;
            } else {
                free(data);
                data = NULL;
            }
        }
    }
    fclose(file);
    return data;
}

static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash == NULL ? path : slash + 1;
}

static uint64_t fnv1a(const unsigned char *bytes, size_t length)
{
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < length; i++) {
        hash ^= bytes[i];
        hash *= UINT64_C(0x100000001b3);
    }
    return hash;
}

typedef struct {
    unsigned char *pixels;
    int width, height;
} Raster;

/* Decodes `path` at raster size `size`; pixels NULL when it does not. */
static int decode(Budget *budget, const char *path, size_t size,
                  Raster *raster)
{
    size_t length = 0;
    char *data = read_file(path, &length);
    if (data == NULL) {
        fprintf(stderr, "cannot read %s\n", path);
        return 1;
    }
    raster->width = raster_sizes[size][0];
    raster->height = raster_sizes[size][1];
    raster->pixels = image_svg_decode(data, length, budget, 4u * MIB,
                                      &raster->width, &raster->height);
    free(data);
    if (raster->pixels == NULL) raster->width = raster->height = 0;
    return 0;
}

static size_t raster_bytes(const Raster *raster)
{
    return (size_t) raster->width * (size_t) raster->height * 4u;
}

static int check_repository_fixtures(Budget *budget, bool print)
{
    size_t golden_length = 0;
    char *golden = print ? NULL
        : read_file(FIXTURE_DIR "/golden.tsv", &golden_length);
    CHECK(print || golden != NULL);
    int failures = 0;
    for (size_t i = 0; i < sizeof(repository_fixtures)
                                / sizeof(repository_fixtures[0]); i++) {
        for (size_t size = 0; size < RASTER_SIZE_COUNT; size++) {
            Raster raster;
            CHECK(decode(budget, repository_fixtures[i], size, &raster) == 0);
            CHECK(raster.pixels != NULL);
            char line[192];
            snprintf(line, sizeof(line), "%s\t%dx%d\t%dx%d\t%016llx\n",
                     base_name(repository_fixtures[i]),
                     raster_sizes[size][0], raster_sizes[size][1],
                     raster.width, raster.height,
                     (unsigned long long) fnv1a(raster.pixels,
                                                raster_bytes(&raster)));
            budget_free(budget, raster.pixels);
            CHECK(budget->current == 0u);
            if (print) {
                fputs(line, stdout);
            } else if (strstr(golden, line) == NULL) {
                fprintf(stderr, "raster differs from golden.tsv: %s", line);
                failures++;
            }
        }
    }
    free(golden);
    CHECK(failures == 0);
    return 0;
}

static void raster_path(char *path, size_t capacity, const char *directory,
                        const char *file, size_t size)
{
    snprintf(path, capacity, "%s/%s.%dx%d.rgba", directory, base_name(file),
             raster_sizes[size][0], raster_sizes[size][1]);
}

static int record(Budget *budget, const char *directory, char **files,
                  int count)
{
    if (mkdir(directory, 0755) != 0 && errno != EEXIST) {
        fprintf(stderr, "cannot create %s\n", directory);
        return 1;
    }
    for (int i = 0; i < count; i++) {
        for (size_t size = 0; size < RASTER_SIZE_COUNT; size++) {
            Raster raster;
            CHECK(decode(budget, files[i], size, &raster) == 0);
            char path[1024];
            raster_path(path, sizeof(path), directory, files[i], size);
            FILE *out = fopen(path, "wb");
            CHECK(out != NULL);
            int header[2] = {raster.width, raster.height};
            CHECK(fwrite(header, sizeof(header), 1, out) == 1);
            CHECK(raster_bytes(&raster) == 0
                  || fwrite(raster.pixels, raster_bytes(&raster), 1, out)
                         == 1);
            fclose(out);
            budget_free(budget, raster.pixels);
            CHECK(budget->current == 0u);
        }
    }
    printf("recorded %d documents x %zu sizes in %s\n", count,
           RASTER_SIZE_COUNT, directory);
    return 0;
}

static int compare(Budget *budget, const char *directory, int tolerance,
                   char **files, int count)
{
    size_t rasters = 0, identical = 0, failed = 0;
    for (int i = 0; i < count; i++) {
        for (size_t size = 0; size < RASTER_SIZE_COUNT; size++) {
            char path[1024];
            raster_path(path, sizeof(path), directory, files[i], size);
            size_t length = 0;
            char *recorded = read_file(path, &length);
            if (recorded == NULL || length < 2u * sizeof(int)) {
                fprintf(stderr, "no recorded raster %s\n", path);
                free(recorded);
                return 1;
            }
            Raster raster;
            CHECK(decode(budget, files[i], size, &raster) == 0);
            int header[2];
            memcpy(header, recorded, sizeof(header));
            const unsigned char *before =
                (const unsigned char *) recorded + sizeof(header);
            size_t differing = 0;
            int largest = 0;
            bool same_size = header[0] == raster.width
                && header[1] == raster.height
                && length == sizeof(header) + raster_bytes(&raster);
            if (same_size) {
                for (size_t p = 0; p < raster_bytes(&raster); p += 4u) {
                    int pixel_largest = 0;
                    for (size_t c = 0; c < 4u; c++) {
                        int delta = abs((int) before[p + c]
                                        - (int) raster.pixels[p + c]);
                        if (delta > pixel_largest) pixel_largest = delta;
                    }
                    if (pixel_largest != 0) differing++;
                    if (pixel_largest > largest) largest = pixel_largest;
                }
            }
            rasters++;
            if (same_size && differing == 0) identical++;
            if (!same_size || largest > tolerance) failed++;
            if (!same_size || differing != 0) {
                printf("%s %dx%d: %s differing=%zu max-channel=%d\n",
                       base_name(files[i]), raster_sizes[size][0],
                       raster_sizes[size][1],
                       same_size ? "pixels" : "SIZE CHANGED", differing,
                       largest);
            }
            budget_free(budget, raster.pixels);
            free(recorded);
            CHECK(budget->current == 0u);
        }
    }
    printf("compared %zu rasters: %zu identical, %zu over tolerance %d\n",
           rasters, identical, failed, tolerance);
    return failed == 0 ? 0 : 1;
}

static int time_decodes(Budget *budget, char **files, int count)
{
    ImageSvgDecodeProfile before, after;
    image_svg_decode_profile(&before);
    for (int round = 0; round < 20; round++) {
        for (int i = 0; i < count; i++) {
            Raster raster;
            CHECK(decode(budget, files[i], 0, &raster) == 0);
            budget_free(budget, raster.pixels);
        }
    }
    image_svg_decode_profile(&after);
    printf("decodes=%zu parse=%lluus raster=%lluus\n",
           after.rasters - before.rasters,
           (unsigned long long) (after.parse_us - before.parse_us),
           (unsigned long long) (after.raster_us - before.raster_us));
    return 0;
}

static bool defer_always(void *opaque, int width, int height)
{
    (void) opaque; (void) width; (void) height;
    return true;
}

/* An <image> holding a PNG: placed, fitted, clipped and layered as a shape,
   whichever way the document is decoded. */
static int check_svg_raster_image(Budget *budget)
{
    /* A 2x2 PNG: opaque red and green over blue and nothing. */
    static const char png[] =
        "data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAE0lEQVR42mP4"
        "z8DwHwyBNIhgAAA/0gX7f+ZqKwAAAABJRU5ErkJggg==";
    static const uint32_t red = 0xffff0000u, green = 0xff00ff00u,
        blue = 0xff0000ffu, black = 0xff000000u, none = 0;
    /* Each picture is 40x40; %s is the PNG's address. */
    static const struct {
        const char *markup;
        struct { int x, y; uint32_t colour; } points[4];
    } cases[] = {
        {"<image width='40' height='40' href='%s'/>",
         {{2, 2, red}, {37, 2, green}, {2, 37, blue}, {37, 37, none}}},
        /* None of the paint around it, and over what comes before. */
        {"<g fill='#fff' stroke='#fff' stroke-width='9'><rect width='40' "
         "height='40' fill='#000' stroke='none'/><image width='40' "
         "height='40' xlink:href='%s'/></g>",
         {{2, 2, red}, {37, 2, green}, {2, 37, blue}, {37, 37, black}}},
        {"<image width='40' height='20' href='%s'/>",
         {{2, 2, none}, {11, 1, red}, {28, 1, green}, {37, 2, none}}},
        {"<image width='40' height='20' preserveAspectRatio='xMaxYMid' "
         "href='%s'/>",
         {{11, 1, none}, {21, 1, red}, {38, 1, green}, {21, 18, blue}}},
        {"<image width='40' height='20' preserveAspectRatio='xMidYMin slice' "
         "href='%s'/>",
         {{2, 2, red}, {37, 2, green}, {2, 25, none}, {37, 25, none}}},
        {"<image width='40' height='20' preserveAspectRatio='none' "
         "href='%s'/>",
         {{2, 1, red}, {37, 1, green}, {2, 18, blue}, {37, 18, none}}},
        {"<image width='40' height='40' transform='rotate(90 20 20)' "
         "href='%s'/>",
         {{2, 2, blue}, {37, 2, red}, {2, 37, none}, {37, 37, green}}},
        /* Its own size where it gives none. */
        {"<g transform='scale(10)'><image href='%s'/></g>",
         {{1, 1, red}, {18, 1, green}, {1, 18, blue}, {30, 1, none}}},
        /* White and nearly nothing, averaged into one pixel: still white. */
        {"<image width='1' height='1' href='data:image/png;base64,"
         "iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAEUlEQVR42mP4"
         "DwUMQMzIAAQAgJYK9xCiiU8AAAAASUVORK5CYII='/>",
         {{0, 0, 0x7fffffffu}, {1, 0, none}, {0, 1, none}, {9, 9, none}}},
        {"<clipPath id='c'><rect width='20' height='40'/></clipPath>"
         "<image width='40' height='40' clip-path='url(#c)' href='%s'/>",
         {{2, 2, red}, {37, 2, none}, {2, 37, blue}, {37, 37, none}}},
        {"<svg x='20' y='20' width='10' height='10' viewBox='0 0 1 1'>"
         "<image width='2' height='2' href='%s'/></svg>",
         {{21, 21, red}, {35, 21, none}, {21, 35, none}, {2, 2, none}}},
        /* Not artwork, or not shown. */
        {"<defs><image width='40' height='40' href='%s'/></defs>",
         {{2, 2, none}, {37, 2, none}, {2, 37, none}, {37, 37, none}}},
        {"<pattern id='p'><rect width='9' height='9'/><image width='40' height='40' href='%s'/>"
         "</pattern><rect x='30' width='10' height='10' fill='#00f'/>",
         {{2, 2, none}, {37, 2, blue}, {2, 37, none}, {37, 37, none}}},
        {"<g visibility='hidden'><image width='40' height='40' href='%s'/>"
         "<rect style='visibility:visible' x='30' width='10' height='10' "
         "fill='#00f'/><rect width='9' height='9'/></g>",
         {{2, 2, none}, {37, 2, blue}, {2, 37, none}, {37, 37, none}}},
        {"<image width='0' height='40' href='%s'/>"
         "<image width='40' height='40' transform='scale(0)' href='%1$s'/>"
         "<image width='40' height='40' href='data:image/png;base64,iVBO'/>",
         {{2, 2, none}, {37, 2, none}, {2, 37, none}, {37, 37, none}}},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char svg[4096];
        size_t used = (size_t) snprintf(svg, sizeof(svg),
            "<svg xmlns='http://www.w3.org/2000/svg' "
            "xmlns:xlink='http://www.w3.org/1999/xlink' width='40' "
            "height='40'>");
        for (const char *c = cases[i].markup; *c != '\0';) {
            CHECK(used + sizeof(png) + 8u < sizeof(svg));
            size_t skip = strncmp(c, "%s", 2) == 0 ? 2
                : strncmp(c, "%1$s", 4) == 0 ? 4 : 0;
            if (skip != 0) {
                memcpy(svg + used, png, sizeof(png) - 1u);
                used += sizeof(png) - 1u;
                c += skip;
            } else svg[used++] = *c++;
        }
        memcpy(svg + used, "</svg>", 7);
        used += 6;
        size_t before = budget->current;
        /* The kept parse draws the same picture as the one-step decode. */
        int w = 40, h = 40;
        unsigned char *px = image_svg_decode(svg, used, budget, 4u * MIB,
                                             &w, &h);
        CHECK(px != NULL && w == 40 && h == 40);
        for (unsigned n = 0; n < 4; n++) {
            const unsigned char *at = px + (cases[i].points[n].y * 40
                                            + cases[i].points[n].x) * 4;
            uint32_t colour = cases[i].points[n].colour;
            if (at[3] != colour >> 24
                || (colour != 0
                    && (at[0] != (colour >> 16 & 255u)
                        || at[1] != (colour >> 8 & 255u)
                        || at[2] != (colour & 255u)))) {
                fprintf(stderr, "picture %zu at %d,%d: %u %u %u %u\n", i,
                        cases[i].points[n].x, cases[i].points[n].y,
                        at[0], at[1], at[2], at[3]);
                return 1;
            }
        }
        bool limited = false, deferred = false;
        ImageSvgParse *parse = NULL;
        ImageSvgLimit limit;
        w = h = 0;
        CHECK(image_svg_decode_deferrable(svg, used, budget, 4u * MIB, &w, &h,
                  NULL, NULL, defer_always, NULL, NULL, NULL, &limited,
                  &deferred, 4u * MIB, &parse, &limit) == NULL);
        CHECK(deferred && parse != NULL);
        tilefinch_test_faults()->image_decode_busy = true;
        bool waits = image_svg_parse_waits(parse);
        w = h = 40;
        unsigned char *busy = image_svg_decode_deferrable(svg, used, budget,
            4u * MIB, &w, &h, NULL, NULL, NULL, NULL, NULL, NULL, &limited,
            NULL, 0, NULL, &limit);
        if (busy == NULL)
            CHECK(waits && limited && limit.reason == IMAGE_SVG_LIMIT_BUSY);
        else CHECK(memcmp(px, busy, 40u * 40u * 4u) == 0);
        budget_free(budget, busy);
        CHECK(waits
              == (strstr(cases[i].markup, "defs>") == NULL
                  && strstr(cases[i].markup, "pattern") == NULL));
        tilefinch_test_faults()->image_decode_busy = false;
        w = h = 40;
        unsigned char *again = image_svg_parse_rasterize(parse, 4u * MIB,
                                                         &w, &h);
        CHECK(again != NULL && memcmp(px, again, 40u * 40u * 4u) == 0);
        budget_free(budget, again);
        budget_free(budget, px);
        CHECK(budget->current == before);
    }
    return 0;
}

/* What the patched NanoSVG gets right: an empty element, and an edge that
   begins past the right border entering where it crosses it. The
   square's corner at the bottom stays inside, its empty corner outside. */
static int check_svg_edges_past_border(Budget *budget)
{
    /* An empty element without attributes closes itself. */
    static const char empty[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='8' height='8'>"
        "<defs/><g/><g fill='#f00'><g/><rect width='8' height='8'/></g></svg>";
    int side = 8, other = 8;
    unsigned char *square = image_svg_decode(empty, sizeof(empty) - 1u,
                                             budget, MIB, &side, &other);
    CHECK(square != NULL && square[0] == 255 && square[3] == 255);
    budget_free(budget, square);
    /* Without a viewBox, percentages refer to the picture's own size. */
    static const char share[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='8' height='8'>"
        "<rect x='50%' width='50%' height='100%'/></svg>";
    side = other = 8;
    square = image_svg_decode(share, sizeof(share) - 1u, budget, MIB, &side,
                              &other);
    CHECK(square != NULL && square[(7 * 8 + 3) * 4 + 3] == 0
          && square[(7 * 8 + 4) * 4 + 3] == 255
          && square[(7 * 8 + 7) * 4 + 3] == 255);
    budget_free(budget, square);
    static const char svg[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='80' height='80'>"
        "<rect width='60' height='45' transform='translate(40 5) "
        "rotate(35)'/></svg>";
    int w = 80, h = 80;
    unsigned char *px = image_svg_decode(svg, sizeof(svg) - 1u, budget,
                                         4u * MIB, &w, &h);
    CHECK(px != NULL);
    CHECK(px[(60 * 80 + 66) * 4 + 3] == 255);
    CHECK(px[(50 * 80 + 74) * 4 + 3] == 255);
    CHECK(px[(70 * 80 + 74) * 4 + 3] == 0);
    budget_free(budget, px);
    return 0;
}

/* What <defs> holds is not drawn and leaves the paint around it alone, and
   a gradient takes what it lacks from the one it names. Each picture is
   16x8; the colors are those of its two ends in the middle row. */
static int check_svg_definitions(Budget *budget)
{
#define STOPS "<stop stop-color='#f00'/><stop offset='1' stop-color='#00f'/>"
    static const struct {
        const char *markup;
        unsigned char left[4], right[4];
    } cases[] = {
        /* A group's or a gradient's own attributes end with it. */
        {"<g fill='#0f0'><defs><g fill='#f00' transform='scale(9)'><path "
         "d='M0 0h1v1z'/></g></defs><path d='M0 0h16v8H0z'/></g>",
         {0, 255, 0, 255}, {0, 255, 0, 255}},
        {"<g fill='#0f0'><linearGradient id='a' fill='#f00'>" STOPS
         "</linearGradient><path d='M0 0h16v8H0z'/></g>",
         {0, 255, 0, 255}, {0, 255, 0, 255}},
        /* Text and a marker's shapes in it are not artwork. */
        {"<path fill='#0f0' d='M0 0h16v8H0z'/><defs><text y='8' "
         "font-size='30'>MMM</text></defs><marker id='m'>"
         "<path d='M0 0h16v8H0z'/></marker>",
         {0, 255, 0, 255}, {0, 255, 0, 255}},
        /* Stops and coordinates through either spelling of the link. */
        {"<defs><linearGradient id='a' x1='1' x2='0'>" STOPS
         "</linearGradient><linearGradient id='b' href='#a'/></defs>"
         "<path fill='url(#b)' d='M0 0h16v8H0z'/>",
         {8, 0, 247, 255}, {247, 0, 8, 255}},
        {"<defs><linearGradient id='a' x1='1' x2='0'>" STOPS
         "</linearGradient><linearGradient id='b' xlink:href='#a' x1='0' "
         "x2='1'/></defs><path fill='url(#b)' d='M0 0h16v8H0z'/>",
         {247, 0, 8, 255}, {8, 0, 247, 255}},
        /* A loop of links ends. */
        {"<defs><linearGradient id='a' href='#b'/><linearGradient id='b' "
         "href='#a'/></defs><path fill='#0f0' d='M0 0h16v8H0z'/>"
         "<path fill='url(#a)' d='M0 0h16v8H0z'/>",
         {0, 255, 0, 255}, {0, 255, 0, 255}},
        /* Shares of a wide box: the circle becomes an ellipse. */
        {"<defs><radialGradient id='a' cx='0' cy='.5' r='1'>" STOPS
         "</radialGradient></defs><path fill='url(#a)' d='M0 0h16v8H0z'/>",
         {247, 0, 8, 255}, {8, 0, 247, 255}},
        /* The focus of a radial gradient, not its center, has the first
           stop. */
        {"<defs><radialGradient id='a' cx='.5' cy='.5' r='1' fx='0'>" STOPS
         "</radialGradient></defs><path fill='url(#a)' d='M0 0h16v8H0z'/>",
         {255, 0, 0, 255}, {96, 0, 159, 255}},
        /* Rules by type, id, class, compound and place, after a comment,
           before and after the element, in the order of their weight. */
        {"<style>/* .a{} */ rect{fill:#f00} #b{fill:#00f}</style>"
         "<rect width='8' height='8'/><rect id='b' x='8' width='8' "
         "height='8'/>", {255, 0, 0, 255}, {0, 0, 255, 255}},
        {"<g class='g'><rect class='a b' width='8' height='8'/></g>"
         "<rect class='a' x='8' width='8' height='8'/>"
         "<style><![CDATA[.g > rect.a, i{fill:#0f0}.g .b{fill:#f00}"
         ".a{fill:#00f}]]></style>",
         {0, 255, 0, 255}, {0, 0, 255, 255}},
        {"<style>@media (min-width:1px){.a{fill:#0f0}}@media print{.a{fill:"
         "#f00}}@font-face{src:url(x)}svg{--c:#00f}.b{fill:var(--c,#f00)}"
         "</style><rect class='a' width='8' height='8'/>"
         "<rect class='b' x='8' width='8' height='8' fill='#f00'/>",
         {0, 255, 0, 255}, {0, 0, 255, 255}},
        /* The element's own declaration wins, an important rule over it,
           and a circle of variables is no value. */
        {"<style>.a{fill:#f00}.b{fill:#0f0!important}svg{--a:var(--b);"
         "--b:var(--a)}</style><rect class='a' style='fill:#0f0' width='8' "
         "height='8'/><rect class='b' style='fill:#f00' x='8' width='8' "
         "height='8'/><path d='M0 0h1v1z' fill='var(--a)'/>",
         {0, 255, 0, 255}, {0, 255, 0, 255}},
        /* A marker at the end of a line, cut to its size, whose own line
           names it again; and one turned round at the start. */
        {"<marker id='m' markerUnits='userSpaceOnUse' markerWidth='8' "
         "markerHeight='8' refY='4' orient='auto'><path fill='#00f' "
         "marker-end='url(#m)' d='M-9 0h99v9H-9z'/></marker><path "
         "d='M0 4h9' stroke='#0f0' stroke-width='8' marker-end='url(#m)'/>",
         {0, 255, 0, 255}, {0, 0, 255, 255}},
        {"<style>path{marker-start:url(#m)}</style><marker id='m' "
         "viewBox='0 0 4 4' markerWidth='1' markerHeight='1' refY='2' "
         "orient='auto-start-reverse'><rect fill='#00f' width='4' "
         "height='4'/></marker><path d='M8 4h8' stroke='#0f0' "
         "stroke-width='8'/>", {0, 0, 255, 255}, {0, 255, 0, 255}},
        /* Stops and the clip through rules, opacity in percent. */
        {"<style>.s{stop-color:#0f0}.c{clip-path:url(#c)}</style><defs>"
         "<linearGradient id='a'><stop class='s'/></linearGradient>"
         "<clipPath id='c'><path d='M0 0h8v8H0z'/></clipPath></defs>"
         "<path class='c' fill='url(#a)' d='M0 0h16v8H0z'/>",
         {0, 255, 0, 255}, {0, 0, 0, 0}},
        {"<g opacity='.5'><rect width='8' height='8' fill='#f00' "
         "opacity='50%'/></g><rect x='8' width='8' height='8' fill='#00f' "
         "fill-opacity='50%'/>", {255, 0, 0, 64}, {0, 0, 255, 128}},
        /* A transform about a point of the page or of the element. */
        {"<rect x='4' width='8' height='8' fill='#0f0' transform='scale(2 1)'"
         " transform-origin='center'/>", {0, 255, 0, 255}, {0, 255, 0, 255}},
        {"<rect width='4' height='8' fill='#0f0' style='transform:"
         "translate(12px) scale(-1,1);transform-box:fill-box;"
         "transform-origin:50% 50%'/>", {0, 0, 0, 0}, {0, 255, 0, 255}},
    };
#undef STOPS
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char svg[1024];
        int length = snprintf(svg, sizeof(svg),
            "<svg xmlns='http://www.w3.org/2000/svg' width='16' height='8'>"
            "%s</svg>", cases[i].markup);
        CHECK(length > 0 && (size_t) length < sizeof(svg));
        int w = 16, h = 8;
        unsigned char *px = image_svg_decode(svg, (size_t) length, budget,
                                             MIB, &w, &h);
        CHECK(px != NULL && w == 16 && h == 8);
        const unsigned char *left = px + 4 * 16 * 4, *right = left + 15 * 4;
        for (int c = 0; c < 4; c++) {
            if (abs(left[c] - cases[i].left[c]) <= 12
                && abs(right[c] - cases[i].right[c]) <= 12) continue;
            fprintf(stderr, "definitions case %zu: %d,%d,%d,%d %d,%d,%d,%d\n",
                    i, left[0], left[1], left[2], left[3], right[0], right[1],
                    right[2], right[3]);
            CHECK(false);
        }
        budget_free(budget, px);
        CHECK(budget->current == 0u);
    }
    return 0;
}

/* A file draws every <use> it has. */
static int check_svg_many_uses(Budget *budget)
{
    enum { USES = 600 };
    size_t capacity = 256u + USES * 40u, used = 0;
    char *svg = malloc(capacity);
    CHECK(svg != NULL);
    used += (size_t) snprintf(svg, capacity,
        "<svg xmlns='http://www.w3.org/2000/svg' width='%d' height='2'>"
        "<defs><path id='p' d='M0 0h1v2H0z'/></defs>", (int) USES);
    for (int i = 0; i < USES; i++)
        used += (size_t) snprintf(svg + used, capacity - used,
                                  "<use href='#p' x='%d'/>", i);
    used += (size_t) snprintf(svg + used, capacity - used, "</svg>");
    int w = USES, h = 2;
    unsigned char *px = image_svg_decode(svg, used, budget, 4u * MIB, &w, &h);
    free(svg);
    CHECK(px != NULL && w == USES);
    for (int x = 0; x < USES; x++) CHECK(px[x * 4 + 3] > 240);
    budget_free(budget, px);
    CHECK(budget->current == 0u);
    return 0;
}

/* An <image> holding SVG markup is a document of its own: it takes none of
   the paint around it, and nothing it leaves open or closes too often
   changes what follows. */
static int check_svg_embedded_image(Budget *budget)
{
    static const struct {
        const char *markup;
        /* Whether the image's own square is painted. */
        bool drawn;
    } cases[] = {
        {"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 10 10'>"
         "<path d='M0 0h10v10H0z'/></svg>", true},
        /* No viewBox: scaled from its own size. */
        {"<svg width='100' height='100'><rect width='100' height='100'/>"
         "</svg>", true},
        {"<svg viewBox='0 0 10 10'><g fill='#000'><g transform='scale(9)'>"
         "<rect width='10' height='10'/><text x='1'>", true},
        {"<svg viewBox='0 0 10 10'><rect width='10' height='10'/></g></g>"
         "</svg></svg></svg></g>", true},
        /* Not an SVG document. */
        {"<rect width='10' height='10'/>", false},
        {"<g><rect width='10' height='10'/></g>", false},
        {"<g><rect width='10' height='10'/></g>"
         "<svg viewBox='0 0 10 10'></svg>", false},
        /* One root: what follows it is not part of the picture. */
        {"<svg viewBox='0 0 10 10'></svg>"
         "<svg viewBox='0 0 10 10'><rect width='10' height='10'/></svg>",
         false},
        {"", false},
        {"<svg", false},
        {"<svg viewBox='0 0 0 0'><rect width='10' height='10'/></svg>", false},
        /* One level only. */
        {"<svg viewBox='0 0 10 10'><image width='10' height='10' "
         "href=\"data:image/svg+xml,%3Csvg viewBox='0 0 1 1'%3E%3Crect "
         "width='1' height='1'/%3E%3C/svg%3E\"/></svg>", false},
        /* An unfinished clip fails the picture rather than leaking. */
        {"<svg viewBox='0 0 10 10'><clipPath id='c'><rect width='4'", false},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char encoded[2048] = "", svg[4096];
        size_t used = 0;
        for (const char *c = cases[i].markup; *c != '\0'; c++)
            used += (size_t) snprintf(encoded + used, sizeof(encoded) - used,
                                      "%%%02X", (unsigned char) *c);
        int length = snprintf(svg, sizeof(svg),
            "<svg xmlns='http://www.w3.org/2000/svg' width='60' height='20'>"
            "<g fill='#f00'><image x='0' y='0' width='20' height='20' "
            "href='data:image/svg+xml,%s'/>"
            "<rect x='40' width='20' height='20'/></g></svg>", encoded);
        CHECK(length > 0 && (size_t) length < sizeof(svg));
        int w = 60, h = 20;
        unsigned char *px = image_svg_decode(
            svg, (size_t) length, budget, 4u * MIB, &w, &h);
        if (px != NULL) {
            const unsigned char *image = px + (10 * 60 + 10) * 4;
            const unsigned char *after = px + (10 * 60 + 50) * 4;
            CHECK(w == 60 && h == 20);
            CHECK((image[3] == 255) == cases[i].drawn);
            for (size_t at = 0; !cases[i].drawn && at < 400u; at++)
                CHECK(px[(at / 20u * 60u + at % 20u) * 4u + 3u] == 0);
            CHECK(image[0] == 0);
            CHECK(after[0] == 255 && after[1] == 0 && after[3] == 255);
            CHECK(px[(10 * 60 + 30) * 4 + 3] == 0);
            budget_free(budget, px);
        } else {
            CHECK(!cases[i].drawn);
        }
        CHECK(budget->current == 0u);
    }
    return 0;
}

static int check_svg_text_tspan_and_order(Budget *budget)
{
    /* 1. Nested <tspan> preserves its own fill color and advances horizontally
       after the parent run instead of flattening into parent styling. */
    static const char tspan_svg[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='80' height='32'>"
        "<text x='4' y='24' font-size='18' fill='#ff0000'>A"
        "<tspan fill='#0000ff'>B</tspan></text></svg>";
    int w = 80, h = 32;
    unsigned char *px = image_svg_decode(
        tspan_svg, sizeof(tspan_svg) - 1u, budget, 4u * MIB, &w, &h);
    CHECK(px != NULL && w == 80 && h == 32);
    int red_count = 0, blue_count = 0;
    int red_max_x = -1, blue_min_x = 999;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            const unsigned char *p = px + ((size_t) y * (size_t) w + (size_t) x) * 4u;
            if (p[3] > 200 && p[0] > 200 && p[2] < 50) {
                red_count++;
                if (x > red_max_x) red_max_x = x;
            }
            if (p[3] > 200 && p[2] > 200 && p[0] < 50) {
                blue_count++;
                if (x < blue_min_x) blue_min_x = x;
            }
        }
    }
    budget_free(budget, px);
    CHECK(red_count > 10 && blue_count > 10 && red_max_x < blue_min_x);
    CHECK(budget->current == 0u);

    /* A textLength no picture could hold keeps the first letter. */
    static const char spread_svg[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='80' height='32'>"
        "<text x='4' y='24' font-size='18' textLength='1e30'>ABC</text></svg>";
    w = 80; h = 32;
    px = image_svg_decode(
        spread_svg, sizeof(spread_svg) - 1u, budget, 4u * MIB, &w, &h);
    CHECK(px != NULL && w == 80 && h == 32);
    int inked = 0;
    for (int i = 0; i < w * h; i++) inked += px[i * 4 + 3] > 200;
    budget_free(budget, px);
    CHECK(inked > 10);
    CHECK(budget->current == 0u);

    /* 2. Document painting order: an opaque rect AFTER <text> covers the text,
       while an opaque rect BEFORE <text> stays underneath it. */
    static const char text_under_rect[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='48' height='32'>"
        "<text x='4' y='24' font-size='18' fill='#ff0000'>X</text>"
        "<rect x='0' y='0' width='48' height='32' fill='#00ff00'/></svg>";
    w = 48; h = 32;
    px = image_svg_decode(
        text_under_rect, sizeof(text_under_rect) - 1u, budget, 4u * MIB, &w, &h);
    CHECK(px != NULL && w == 48 && h == 32);
    int leaked_red = 0;
    for (int i = 0; i < w * h; i++) {
        if (px[i * 4 + 0] > 50) leaked_red++;
    }
    budget_free(budget, px);
    CHECK(leaked_red == 0);
    CHECK(budget->current == 0u);

    static const char text_over_rect[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='48' height='32'>"
        "<rect x='0' y='0' width='48' height='32' fill='#00ff00'/>"
        "<text x='4' y='24' font-size='18' fill='#ff0000'>X</text></svg>";
    w = 48; h = 32;
    px = image_svg_decode(
        text_over_rect, sizeof(text_over_rect) - 1u, budget, 4u * MIB, &w, &h);
    CHECK(px != NULL && w == 48 && h == 32);
    int visible_red = 0;
    for (int i = 0; i < w * h; i++) {
        if (px[i * 4 + 0] > 200 && px[i * 4 + 1] < 50) visible_red++;
    }
    budget_free(budget, px);
    CHECK(visible_red > 10);
    CHECK(budget->current == 0u);
    return 0;
}

/* The ink of `body` in a 64x64 picture: how much there is and its box. */
static int svg_ink(Budget *budget, const char *body, int box[4])
{
    char svg[1024];
    int length = snprintf(svg, sizeof(svg),
        "<svg xmlns='http://www.w3.org/2000/svg' width='64' height='64'>"
        "%s</svg>", body);
    int w = 64, h = 64, ink = 0;
    unsigned char *px = image_svg_decode(svg, (size_t) length, budget, MIB,
                                         &w, &h);
    box[0] = box[1] = 64;
    box[2] = box[3] = -1;
    for (int i = 0; px != NULL && i < 64 * 64; i++) {
        if (px[i * 4 + 3] < 64) continue;
        int x = i % 64, y = i / 64;
        ink++;
        if (x < box[0]) box[0] = x;
        if (y < box[1]) box[1] = y;
        if (x > box[2]) box[2] = x;
        if (y > box[3]) box[3] = y;
    }
    budget_free(budget, px);
    return ink;
}

static int check_svg_painted_text(Budget *budget)
{
    static const char face[] = TILEFINCH_TEST_SOURCE_DIR
        "/fonts/DejaVuSans-Latin.ttf";
    FontSet fonts = {0};
    CHECK(font_set_load(&fonts, budget, face, face, face, face, face, face,
                        face, MIB));
    font_set_publish(&fonts);
    size_t held = budget->current;
    int box[4], ink = svg_ink(budget,
        "<text x='4' y='40' font-size='16'>WWW</text>", box);
    int width = box[2] - box[0], height = box[3] - box[1];
    CHECK(ink > 40 && width > height * 2);
    /* Turned a quarter, the line runs upwards. */
    svg_ink(budget, "<text font-size='16' transform='translate(40 60) "
                    "rotate(-90)'>WWW</text>", box);
    CHECK(abs(box[3] - box[1] - width) <= 2
          && abs(box[2] - box[0] - height) <= 2 && box[2] <= 41);
    /* A stroke alone shows the outline, which reaches past the fill. */
    ink = svg_ink(budget, "<text x='4' y='40' font-size='16' fill='none' "
                          "stroke='#f00' stroke-width='2'>WWW</text>", box);
    CHECK(ink > 40 && box[2] - box[0] >= width);
    /* Along a path, here one that runs down. */
    ink = svg_ink(budget, "<path id='p' fill='none' d='M20 4V60'/>"
                          "<text font-size='16'><textPath href='#p'>WWW"
                          "</textPath></text>", box);
    CHECK(ink > 40 && box[3] - box[1] > (box[2] - box[0]) * 2);
    /* A place for each character, and references to characters. */
    svg_ink(budget, "<text x='0 40' y='16 60' font-size='16'>&#87;&#x57;"
                    "</text>", box);
    CHECK(box[0] < 8 && box[1] < 16 && box[2] > 45 && box[3] > 50);
    /* As many labels, and as long ones, as the file has. */
    char many[8192];
    int used = snprintf(many, sizeof(many),
        "<svg xmlns='http://www.w3.org/2000/svg' width='64' height='64'>");
    for (int i = 0; i < 100; i++)
        used += snprintf(many + used, sizeof(many) - (size_t) used,
            "<text y='-40' font-size='8'>W</text>");
    used += snprintf(many + used, sizeof(many) - (size_t) used,
        "<text x='-600' y='60' font-size='8'>%0*d</text></svg>", 200, 0);
    int w = 64, h = 64, late = 0;
    unsigned char *px = image_svg_decode(many, (size_t) used, budget, MIB,
                                         &w, &h);
    for (int i = 0; px != NULL && i < 64 * 64; i++) late += px[i * 4 + 3] > 64;
    budget_free(budget, px);
    CHECK(late > 40);
    CHECK(budget->current == held);
    font_set_destroy(&fonts);
    CHECK(budget->current == 0u);
    return 0;
}

/* Strokes that keep their width, and dashes counted in pathLength. */
static int check_svg_stroke_measures(Budget *budget)
{
    int box[4];
    svg_ink(budget, "<path d='M0 2h8' stroke='#f00' stroke-width='2' "
                    "transform='scale(8)' "
                    "vector-effect='non-scaling-stroke'/>", box);
    CHECK(box[3] - box[1] == 1);
    int ink = svg_ink(budget, "<path d='M0 8h64' stroke='#f00' "
                              "stroke-width='2' pathLength='4' "
                              "stroke-dasharray='1'/>", box);
    CHECK(ink == 64 && box[2] == 47);
    /* Unclosed var() with trailing comma must not underflow size_t. */
    {
        static const char unclosed[] =
            "<svg width='10' height='10' style='a:var(--y,var(--b,'></svg>";
        int w = 10, h = 10;
        unsigned char *px = image_svg_decode(unclosed, sizeof(unclosed) - 1u,
                                             budget, MIB, &w, &h);
        budget_free(budget, px);
    }
    /* Presentation transform + CSS style transform must apply once, not twice. */
    {
        int box_once[4];
        svg_ink(budget,
                "<rect width='10' height='10' fill='#f00' "
                "transform='translate(10,0)' style='transform:translate(20px,0)'/>",
                box_once);
        CHECK(box_once[0] >= 18 && box_once[0] <= 22);
    }
    /* Self-referencing <use> with XML character reference must not UB or loop. */
    {
        int cycle_box[4];
        CHECK(svg_ink(budget, "<use id='a' href='&#35;a'/>", cycle_box) == 0);
        /* What refers to its own ancestor is not drawn; the rest is. */
        CHECK(svg_ink(budget, "<g id='a'><rect width='20' height='20' "
                      "fill='#f00'/><use href='#a' x='30'/></g>",
                      cycle_box) == 400);
        CHECK(svg_ink(budget, "<g id='a'><rect width='20' height='20' "
                      "fill='#f00'/><use href='&#35;a' x='30'/></g>",
                      cycle_box) == 400);
    }
    return 0;
}

int main(int argc, char **argv)
{
    Budget budget;
    budget_init(&budget, 32u * MIB);
    if (argc >= 2 && strcmp(argv[1], "--print-golden") == 0)
        return check_repository_fixtures(&budget, true);
    if (argc >= 3 && strcmp(argv[1], "--record") == 0)
        return record(&budget, argv[2], argv + 3, argc - 3);
    if (argc >= 3 && strcmp(argv[1], "--compare") == 0) {
        int first = 3, tolerance = 0;
        if (argc >= 5 && strcmp(argv[3], "--tolerance") == 0) {
            tolerance = atoi(argv[4]);
            first = 5;
        }
        return compare(&budget, argv[2], tolerance, argv + first,
                       argc - first);
    }
    if (argc >= 2 && strcmp(argv[1], "--time") == 0)
        return time_decodes(&budget, argv + 2, argc - 2);
    CHECK(argc == 1);
    CHECK(check_repository_fixtures(&budget, false) == 0);
    CHECK(check_svg_embedded_image(&budget) == 0);
    CHECK(check_svg_many_uses(&budget) == 0);
    CHECK(check_svg_raster_image(&budget) == 0);
    CHECK(check_svg_edges_past_border(&budget) == 0);
    CHECK(check_svg_text_tspan_and_order(&budget) == 0);
    CHECK(check_svg_definitions(&budget) == 0);
    CHECK(check_svg_painted_text(&budget) == 0);
    CHECK(check_svg_stroke_measures(&budget) == 0);
    puts("SVG raster parity passed");
    return 0;
}
