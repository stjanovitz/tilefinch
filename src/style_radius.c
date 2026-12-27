/* The corners of a box in one word: ComputedStyle.border_radius and the
   radius of a command (tilefinch/style.h names the forms). */

#include "tilefinch/style.h"

#include <stdlib.h>

#define RADIUS_FIELD_LIMIT 1023
#define RADIUS_FIELD_PERCENT 1024u
#define RADIUS_FIELD_BITS 11u
#define RADIUS_BLOB UINT32_C(0x08000000)

/* What the corner values past STYLE_BORDER_RADIUS_PIXEL_LIMIT name. */
static const uint8_t radius_percents[] = {
    1, 2, 3, 4, 5, 6, 8, 10, 12, 14, 15, 16, 18, 20, 25, 30, 33, 35, 40, 50,
    70, 80, 100
};
_Static_assert(STYLE_BORDER_RADIUS_PIXEL_LIMIT + 1 + sizeof(radius_percents)
                   == STYLE_BORDER_RADIUS_FULL,
               "every packed corner value has one meaning");

/* A radius as a packed corner value, and back. */
static int corner_value(int radius)
{
    if (radius >= 0) return style_border_radius_pixels(radius);
    size_t best = 0;
    for (size_t i = 1; i < sizeof(radius_percents); i++)
        if (abs(radius_percents[i] * 10 + radius)
            < abs(radius_percents[best] * 10 + radius)) best = i;
    return STYLE_BORDER_RADIUS_PIXEL_LIMIT + 1 + (int) best;
}

static int corner_radius(int value)
{
    return style_border_radius_value_is_percent(value)
        ? -10 * radius_percents[value - STYLE_BORDER_RADIUS_PIXEL_LIMIT - 1]
        : value;
}

/* One radius for a corner that keeps a single one. */
static int smaller_radius(int across, int down)
{
    if (across < 0 && down < 0) return across > down ? across : down;
    return across < 0 ? down : down < 0 || across < down ? across : down;
}

/* The slot in a word of some corners that holds the radius down of
   `corner`: the unused one of the same rank. 4 when there is none. */
static unsigned spare_corner(unsigned present, unsigned corner)
{
    unsigned rank = 0;
    for (unsigned i = 0; i < corner; i++) rank += present >> i & 1u;
    for (unsigned i = 0; i < 4u; i++)
        if ((present >> i & 1u) == 0 && rank-- == 0) return i;
    return 4u;
}

static int ellipse_field(unsigned field)
{
    return (field & RADIUS_FIELD_PERCENT) != 0
        ? -(int) (field & (RADIUS_FIELD_PERCENT - 1u)) : (int) field;
}

void style_border_radius_read(int code, StyleCornerRadii *radii)
{
    uint32_t bits = (uint32_t) code;
    if (style_border_radius_is_packed(code)) {
        unsigned present = style_border_radius_present(code);
        for (unsigned i = 0; i < 4u; i++) {
            int value = corner_radius(
                (int) (bits >> (i * 7u) & STYLE_BORDER_RADIUS_CORNER_MASK));
            bool named = (present >> i & 1u) != 0;
            radii->across[i] = radii->down[i] = (int16_t) (named ? value : 0);
            unsigned spare = named && present != 15u
                ? spare_corner(present, i) : 4u;
            int down = spare == 4u ? 0 : (int) (
                bits >> (spare * 7u) & STYLE_BORDER_RADIUS_CORNER_MASK);
            if (down != 0) radii->down[i] = (int16_t) corner_radius(down);
        }
    } else if (!style_border_radius_is_ellipse(code)) {
        int radius = code < 0 ? 0 : code > INT16_MAX ? INT16_MAX : code;
        for (unsigned i = 0; i < 4u; i++)
            radii->across[i] = radii->down[i] = (int16_t) radius;
    } else if ((bits & RADIUS_BLOB) != 0) {
        /* Top left and bottom left across, top left and top right down. */
        int share[4];
        bits &= RADIUS_BLOB - 1u;
        for (unsigned i = 0; i < 4u; i++, bits /= 101u)
            share[i] = -10 * (int) (bits % 101u);
        radii->across[0] = (int16_t) share[0];
        radii->across[1] = (int16_t) (-1000 - share[0]);
        radii->across[2] = (int16_t) (-1000 - share[1]);
        radii->across[3] = (int16_t) share[1];
        radii->down[0] = (int16_t) share[2];
        radii->down[1] = (int16_t) share[3];
        radii->down[2] = (int16_t) (-1000 - share[3]);
        radii->down[3] = (int16_t) (-1000 - share[2]);
    } else {
        unsigned mask = bits >> (2u * RADIUS_FIELD_BITS) & 15u;
        int down = ellipse_field(bits & ((1u << RADIUS_FIELD_BITS) - 1u));
        int across = ellipse_field(bits >> RADIUS_FIELD_BITS
                                   & ((1u << RADIUS_FIELD_BITS) - 1u));
        for (unsigned i = 0; i < 4u; i++) {
            bool named = (mask >> i & 1u) != 0;
            radii->across[i] = (int16_t) (named ? across : 0);
            radii->down[i] = (int16_t) (named ? down : 0);
        }
    }
}

/* The corners that are not square share both radii. 0 when they do not, or
   when a circle does as well. */
static int ellipse_code(const StyleCornerRadii *radii)
{
    unsigned mask = 0;
    int across = 0, down = 0;
    for (unsigned i = 0; i < 4u; i++) {
        if (radii->across[i] == 0 || radii->down[i] == 0) continue;
        if (mask != 0 && (radii->across[i] != across
                          || radii->down[i] != down)) return 0;
        across = radii->across[i];
        down = radii->down[i];
        mask |= 1u << i;
    }
    if (mask == 0 || (across == down && across >= 0
                      && across <= STYLE_BORDER_RADIUS_PIXEL_LIMIT)) return 0;
    unsigned fields[2];
    for (unsigned i = 0; i < 2u; i++) {
        int radius = i == 0 ? down : across;
        fields[i] = radius < 0
            ? RADIUS_FIELD_PERCENT | (unsigned) (radius < -1000 ? 1000 : -radius)
            : (unsigned) (radius > RADIUS_FIELD_LIMIT
                              ? RADIUS_FIELD_LIMIT : radius);
    }
    return (int) (STYLE_BORDER_RADIUS_ELLIPSE
                  | mask << (2u * RADIUS_FIELD_BITS)
                  | fields[1] << RADIUS_FIELD_BITS | fields[0]);
}

/* Percentages that fill every side: `30% 70% 70% 30% / 30% 30% 70% 70%`. */
static int blob_code(const StyleCornerRadii *radii)
{
    const int16_t *x = radii->across, *y = radii->down;
    const int share[4] = {-x[0], -x[3], -y[0], -y[1]};
    if (x[0] + x[1] != -1000 || x[3] + x[2] != -1000
        || y[0] + y[3] != -1000 || y[1] + y[2] != -1000) return 0;
    uint32_t bits = 0;
    for (unsigned i = 4u; i-- != 0;) {
        if (share[i] < 0 || share[i] > 1000 || share[i] % 10 != 0) return 0;
        bits = bits * 101u + (uint32_t) share[i] / 10u;
    }
    return (int) (RADIUS_BLOB | bits);
}

int style_border_radius_write(const StyleCornerRadii *radii, unsigned present)
{
    if (present == 15u) {
        bool circles = radii->across[0] >= 0;
        for (unsigned i = 0; i < 4u; i++)
            circles = circles && radii->across[i] == radii->across[0]
                && radii->down[i] == radii->across[0];
        if (circles) return radii->across[0];
        int code = ellipse_code(radii);
        if (code == 0) code = blob_code(radii);
        if (code != 0) return code;
    }
    uint32_t packed = (uint32_t) present << STYLE_BORDER_RADIUS_PRESENT_SHIFT;
    for (unsigned i = 0; i < 4u; i++) {
        if ((present >> i & 1u) == 0) continue;
        int across = radii->across[i], down = radii->down[i];
        if (across == 0 || down == 0) continue;
        unsigned spare = across == down ? 4u : spare_corner(present, i);
        if (spare == 4u) across = smaller_radius(across, down);
        else packed |= (uint32_t) corner_value(down) << (spare * 7u);
        packed |= (uint32_t) corner_value(across) << (i * 7u);
    }
    return (int) packed;
}

int style_border_radius_corner(int code, unsigned corner)
{
    if (corner > 3u) corner = 3u;
    if (style_border_radius_is_packed(code))
        return (int) ((uint32_t) code >> (corner * 7u)
                      & STYLE_BORDER_RADIUS_CORNER_MASK);
    if (!style_border_radius_is_ellipse(code)) return code > 0 ? code : 0;
    StyleCornerRadii radii;
    style_border_radius_read(code, &radii);
    return corner_value(smaller_radius(radii.across[corner],
                                       radii.down[corner]));
}

int style_border_radius_merge(int current, int incoming)
{
    unsigned present = style_border_radius_present(incoming);
    if (present == 15u) return incoming;
    unsigned all = present | style_border_radius_present(current);
    StyleCornerRadii under, over;
    style_border_radius_read(current, &under);
    style_border_radius_read(incoming, &over);
    for (unsigned i = 0; i < 4u; i++) {
        if ((present >> i & 1u) == 0) continue;
        under.across[i] = over.across[i];
        under.down[i] = over.down[i];
    }
    return style_border_radius_write(&under, all);
}

int style_border_radius_maximum(int code)
{
    if (style_border_radius_is_plain(code)) return code;
    /* An outline that a clip keeps in the same word (clip_shape.h). */
    if (style_border_radius_present(code) != 15u) return 1;
    StyleCornerRadii radii;
    style_border_radius_read(code, &radii);
    int maximum = 0;
    for (unsigned i = 0; i < 4u; i++) {
        if (radii.across[i] == 0 || radii.down[i] == 0) continue;
        int radius = smaller_radius(radii.across[i], radii.down[i]);
        if (radius < 1) radius = 1;
        if (radius > maximum) maximum = radius;
    }
    return maximum;
}

void style_border_radius_resolve_corners(int code, int width, int height,
                                         int radii[8])
{
    const int side[2] = {width, height};
    if (width <= 0 || height <= 0 || style_border_radius_is_plain(code)) {
        int radius = width <= 0 || height <= 0 ? 0 : code;
        int maximum = width < height ? width / 2 : height / 2;
        if (radius > maximum) radius = maximum;
        for (unsigned i = 0; i < 8u; i++) radii[i] = radius;
        return;
    }
    StyleCornerRadii named;
    style_border_radius_read(code, &named);
    for (unsigned i = 0; i < 8u; i++) {
        int radius = i < 4u ? named.across[i] : named.down[i - 4u];
        radii[i] = radius >= 0 ? radius
            : (int) (((int64_t) side[i / 4u] * -radius + 500) / 1000);
    }
    /* Radii that do not fit beside each other all shrink alike. */
    int64_t room = 1, taken = 1;
    static const uint8_t pairs[4][2] = {{0, 1}, {3, 2}, {4, 7}, {5, 6}};
    for (unsigned i = 0; i < 4u; i++) {
        int64_t sum = (int64_t) radii[pairs[i][0]] + radii[pairs[i][1]];
        if (side[i / 2u] * taken >= room * sum) continue;
        room = side[i / 2u];
        taken = sum;
    }
    if (room < taken)
        for (unsigned i = 0; i < 8u; i++)
            radii[i] = (int) (radii[i] * room / taken);
}

int style_border_radius_adjust(int code, int delta)
{
    if (style_border_radius_is_plain(code)) {
        int value = code + delta;
        return value > 0 ? value : 0;
    }
    StyleCornerRadii radii;
    style_border_radius_read(code, &radii);
    for (unsigned i = 0; i < 8u; i++) {
        int16_t *radius = i < 4u ? &radii.across[i] : &radii.down[i - 4u];
        if (*radius < 0) continue;
        int value = *radius + delta;
        *radius = (int16_t) (value < 0 ? 0 : value > INT16_MAX ? INT16_MAX
                             : value);
    }
    return style_border_radius_write(&radii, 15u);
}

/* The CSS outset correction: sharp corners stay sharp, small ones grow by
   part of the outset, round ones by all of it. */
static int outset_radius(int radius, int outset, int edge)
{
    if (radius <= 0) return radius;
    if (radius > outset) return radius + outset;
    int64_t coverage = (int64_t) 2 * radius * INT64_C(32768) / edge;
    if (coverage > INT64_C(32768)) return radius + outset;
    int64_t ratio = (int64_t) radius * INT64_C(32768) / outset;
    int64_t inverse = INT64_C(32768) - ratio;
    int64_t inverse_cube = ((inverse * inverse) >> 15) * inverse >> 15;
    int64_t coverage_cube = ((coverage * coverage) >> 15) * coverage >> 15;
    int64_t factor = INT64_C(32768)
        - ((inverse_cube * (INT64_C(32768) - coverage_cube)) >> 15);
    return radius
        + (int) (((int64_t) outset * factor + INT64_C(16384)) >> 15);
}

int style_border_radius_outset(int code, int outset, int edge_width,
                               int edge_height)
{
    if (outset <= 0) return style_border_radius_adjust(code, outset);
    int edge = edge_width > edge_height ? edge_width : edge_height;
    if (edge <= 0) return code;
    if (style_border_radius_is_plain(code))
        return outset_radius(code, outset, edge);
    StyleCornerRadii radii;
    style_border_radius_read(code, &radii);
    for (unsigned i = 0; i < 8u; i++) {
        int16_t *radius = i < 4u ? &radii.across[i] : &radii.down[i - 4u];
        int value = outset_radius(*radius, outset, edge);
        *radius = (int16_t) (value > INT16_MAX ? INT16_MAX : value);
    }
    return style_border_radius_write(&radii, 15u);
}

int style_border_radius_scale(int code, int numerator, int denominator)
{
    if (denominator <= 0 || numerator <= 0) return 0;
    StyleCornerRadii radii;
    if (style_border_radius_is_plain(code)) {
        int64_t scaled = ((int64_t) code * numerator + denominator - 1)
            / denominator;
        return scaled > INT16_MAX ? INT16_MAX : (int) scaled;
    }
    style_border_radius_read(code, &radii);
    for (unsigned i = 0; i < 8u; i++) {
        int16_t *radius = i < 4u ? &radii.across[i] : &radii.down[i - 4u];
        if (*radius <= 0) continue;
        int64_t scaled = ((int64_t) *radius * numerator + denominator - 1)
            / denominator;
        *radius = (int16_t) (scaled > INT16_MAX ? INT16_MAX : scaled);
    }
    return style_border_radius_write(&radii, 15u);
}

int style_border_radius_turn(int code, unsigned quadrants, bool mirrored)
{
    if (style_border_radius_is_plain(code)) return code;
    StyleCornerRadii from, to;
    style_border_radius_read(code, &from);
    for (unsigned i = 0; i < 4u; i++) {
        unsigned at = mirrored ? i ^ 1u : (i + 4u - quadrants) & 3u;
        bool sideways = !mirrored && (quadrants & 1u) != 0;
        to.across[i] = sideways ? from.down[at] : from.across[at];
        to.down[i] = sideways ? from.across[at] : from.down[at];
    }
    return style_border_radius_write(&to, 15u);
}
