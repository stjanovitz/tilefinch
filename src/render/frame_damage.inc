#ifndef TILEFINCH_LIBRARY_DISPLAY
#error "library display builds only"
#endif
/* Frame damage tracker (src/frame_damage.h): the parts that follow the
   tile cache while it writes the frame. Included by src/render.c.

   A compose at the baseline's scroll position and size, by the baseline's
   cache, is tracked: each tile copy compares the old frame row before it
   overwrites it, so the changed span is exact, and every layer painted
   above the tiles marks its box as ink. Any other compose, and any writer
   that is not modelled, makes the next take report the whole frame.

   A cell whose tile did not change and whose only ink is the unchanged
   cached fixed layer is parked: neither the tile nor the fixed layer is
   written there, so a fixed header is not reported in every paint. Ink
   that reaches a parked cell before the fixed layer is blitted unparks it
   first (the tile is copied in), so the paint order stays the same. */

/* The cache of the running tracked tile compose, or NULL. */
static _Thread_local TileCache *damage_composing;

static RenderTile *find_tile(TileCache *cache, int tile_x, int tile_y);
static RenderTile *ensure_tile(TileCache *cache, int tile_x, int tile_y);
static void copy_tile_to_frame(const RenderTile *tile, uint16_t *frame,
                               int scroll_y, int viewport_width,
                               int viewport_height);

static bool damage_bit(const uint64_t *bits, size_t cell)
{
    return (bits[cell / 64] >> (cell % 64)) & 1u;
}

static void damage_set_bit(uint64_t *bits, size_t cell)
{
    bits[cell / 64] |= UINT64_C(1) << (cell % 64);
}

static bool damage_box_empty(TfCellBox box)
{
    return box.x1 <= box.x0 || box.y1 <= box.y0;
}

static void damage_box_join(TfCellBox *into, TfCellBox box)
{
    if (damage_box_empty(box)) return;
    if (damage_box_empty(*into)) { *into = box; return; }
    if (box.x0 < into->x0) into->x0 = box.x0;
    if (box.y0 < into->y0) into->y0 = box.y0;
    if (box.x1 > into->x1) into->x1 = box.x1;
    if (box.y1 > into->y1) into->y1 = box.y1;
}

void tf_damage_reset(TfFrameDamage *damage)
{
    if (damage == NULL) return;
    uint32_t owners = damage->owners;
    memset(damage, 0, sizeof(*damage));
    damage->owners = owners;
    damage->pending_full = true;
    if (damage_composing != NULL && damage_composing->damage == damage)
        damage_composing = NULL;
}

void tf_damage_bind(TfFrameDamage *damage, TileCache *cache)
{
    if (damage == NULL || cache == NULL) return;
    if (++damage->owners == 0) damage->owners = 1;
    cache->damage = damage;
    cache->damage_owner = damage->owners;
    tf_damage_reset(damage);
}

bool tf_damage_pending(const TfFrameDamage *damage)
{
    if (damage == NULL) return false;
    if (damage->pending_full) return true;
    for (size_t cell = 0; cell < TF_DAMAGE_CELLS; cell++)
        if (!damage_box_empty(damage->pending[cell])) return true;
    return false;
}

/* Copy one tile into its cell, comparing each row first: only the changed
   span is written, and it is recorded as pending damage. */
static void damage_copy_rows(TfFrameDamage *damage, const RenderTile *tile,
                             uint16_t *frame, size_t cell)
{
    int scroll_y = damage->scroll_y;
    int viewport_width = damage->width;
    int tile_left = tile->tile_x * TILEFINCH_TILE_SIZE;
    int tile_top = tile->tile_y * TILEFINCH_TILE_SIZE;
    int x0 = tile_left < 0 ? 0 : tile_left;
    int y0 = tile_top < scroll_y ? scroll_y : tile_top;
    int x1 = tile_left + TILEFINCH_TILE_SIZE < viewport_width
             ? tile_left + TILEFINCH_TILE_SIZE : viewport_width;
    int y1 = tile_top + TILEFINCH_TILE_SIZE < scroll_y + damage->height
             ? tile_top + TILEFINCH_TILE_SIZE : scroll_y + damage->height;
    TfCellBox changed = {0};
    for (int world_y = y0; world_y < y1; world_y++) {
        int screen_y = world_y - scroll_y;
        int local_y = world_y - tile_top;
        int local_x = x0 - tile_left;
        uint16_t *dst = frame + (size_t) screen_y * viewport_width + x0;
        const uint16_t *src = tile->pixels
            + (size_t) local_y * TILEFINCH_TILE_SIZE + local_x;
        int n = x1 - x0;
        if (memcmp(dst, src, (size_t) n * sizeof(*frame)) == 0) continue;
        /* Skip equal margins in blocks, then refine to the first and last
           changed pixels. A difference is known to exist. */
        enum { BLOCK = 16 };
        int a = 0, b = n;
        while (b - a >= BLOCK && !memcmp(dst + a, src + a, BLOCK * sizeof(*frame)))
            a += BLOCK;
        while (dst[a] == src[a]) a++;
        while (b - a >= BLOCK
               && !memcmp(dst + b - BLOCK, src + b - BLOCK, BLOCK * sizeof(*frame)))
            b -= BLOCK;
        while (dst[b - 1] == src[b - 1]) b--;
        memcpy(dst + a, src + a, (size_t) (b - a) * sizeof(*frame));
        damage_box_join(&changed, (TfCellBox) {
            (uint8_t) (local_x + a), (uint8_t) local_y,
            (uint8_t) (local_x + b), (uint8_t) (local_y + 1)});
    }
    damage_box_join(&damage->pending[cell], changed);
}

/* Ink is about to reach a parked cell before the fixed layer is blitted:
   copy the tile in first, as an unparked cell would have it. */
static void damage_unpark(TileCache *cache, size_t cell)
{
    TfFrameDamage *damage = cache->damage;
    damage->parked[cell / 64] &= ~(UINT64_C(1) << (cell % 64));
    int tile_x = (int) (cell % damage->columns);
    int tile_y = damage->first_ty + (int) (cell / damage->columns);
    RenderTile *tile = find_tile(cache, tile_x, tile_y);
    if (tile == NULL) tile = ensure_tile(cache, tile_x, tile_y);
    if (tile == NULL) {
        /* Not reachable while the capacity covers the viewport (parking
           requires it); report everything if it happens anyway. */
        damage->pending_full = true;
        return;
    }
    damage_copy_rows(damage, tile, cache->frame, cell);
}

typedef enum {
    DAMAGE_MARK_AFTER,  /* Written on top of the last compose. */
    DAMAGE_MARK_INK,    /* A layer of the running compose. */
    DAMAGE_MARK_FIXED   /* The cached fixed layer of the running compose. */
} DamageMark;

/* Apply a rectangle in screen pixels (ends exclusive) to each cell of the
   tracker's grid that it touches. */
static void damage_grid_mark(TileCache *cache, TfFrameDamage *damage,
                             DamageMark mark, int64_t left, int64_t top,
                             int64_t right, int64_t bottom)
{
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > damage->width) right = damage->width;
    if (bottom > damage->height) bottom = damage->height;
    if (right <= left || bottom <= top) return;
    int64_t world_top = top + damage->scroll_y;
    int64_t world_bottom = bottom + damage->scroll_y;
    int first_row = (int) (world_top / TILEFINCH_TILE_SIZE) - damage->first_ty;
    int last_row = (int) ((world_bottom - 1) / TILEFINCH_TILE_SIZE) - damage->first_ty;
    int first_column = (int) (left / TILEFINCH_TILE_SIZE);
    int last_column = (int) ((right - 1) / TILEFINCH_TILE_SIZE);
    for (int row = first_row; row <= last_row; row++) {
        if (row < 0 || row >= damage->rows) {
            damage->pending_full = true;
            continue;
        }
        int64_t cell_top = (int64_t) (damage->first_ty + row) * TILEFINCH_TILE_SIZE;
        int64_t y0 = world_top > cell_top ? world_top - cell_top : 0;
        int64_t y1 = world_bottom - cell_top < TILEFINCH_TILE_SIZE
            ? world_bottom - cell_top : TILEFINCH_TILE_SIZE;
        for (int column = first_column; column <= last_column; column++) {
            if (column >= damage->columns) {
                damage->pending_full = true;
                continue;
            }
            int64_t cell_left = (int64_t) column * TILEFINCH_TILE_SIZE;
            int64_t x0 = left > cell_left ? left - cell_left : 0;
            int64_t x1 = right - cell_left < TILEFINCH_TILE_SIZE
                ? right - cell_left : TILEFINCH_TILE_SIZE;
            size_t cell = (size_t) row * damage->columns + (size_t) column;
            TfCellBox box = {(uint8_t) x0, (uint8_t) y0, (uint8_t) x1, (uint8_t) y1};
            if (mark == DAMAGE_MARK_AFTER) {
                damage_box_join(&damage->ink_prev[cell], box);
                damage_box_join(&damage->pending[cell], box);
                damage_set_bit(damage->other_prev, cell);
                continue;
            }
            damage_box_join(&damage->ink_now[cell], box);
            if (mark == DAMAGE_MARK_FIXED && !damage->canvas) continue;
            damage_set_bit(damage->other_now, cell);
            if (!damage_bit(damage->parked, cell)) continue;
            if (damage->blitted) damage_box_join(&damage->pending[cell], box);
            else damage_unpark(cache, cell);
        }
    }
}

void tf_damage_mark(TfFrameDamage *damage, int left, int top, int right,
                    int bottom)
{
    if (damage == NULL) return;
    if (damage->owner == 0) {
        damage->pending_full = true;
        return;
    }
    damage_grid_mark(NULL, damage, DAMAGE_MARK_AFTER, left, top, right, bottom);
}

/* A layer above the tiles wrote this rectangle of screen pixels. */
static void damage_ink_as(const TileCache *cache, DamageMark mark, int64_t left,
                          int64_t top, int64_t right, int64_t bottom)
{
    TfFrameDamage *damage = cache->damage;
    if (damage == NULL) return;
    if (damage->composing && damage->compose_owner == cache->damage_owner) {
        /* Only a tracked compose parks cells, and it is the compose of
           this very cache: unparking may use it. */
        damage_grid_mark((TileCache *) cache, damage, mark, left, top, right, bottom);
        return;
    }
    if (left < INT_MIN) left = INT_MIN;
    if (top < INT_MIN) top = INT_MIN;
    if (right > INT_MAX) right = INT_MAX;
    if (bottom > INT_MAX) bottom = INT_MAX;
    tf_damage_mark(damage, (int) left, (int) top, (int) right, (int) bottom);
}

static void damage_ink(const TileCache *cache, int64_t left, int64_t top,
                       int64_t right, int64_t bottom)
{
    damage_ink_as(cache, DAMAGE_MARK_INK, left, top, right, bottom);
}

static bool damage_part_painted(const DrawCommand *command, int64_t left,
                                int64_t top, int64_t right, int64_t bottom)
{
    return right > left && bottom > top
        && intersects(command, (int) left, (int) top, (int) right, (int) bottom);
}

/* A command rasterized with this clip (target coordinates, ends
   exclusive); origin_y converts target rows to screen rows. The box comes
   from the rasterizer's own visibility test: a box grown around the
   command is used when no part of the clip outside it could be painted. */
static void damage_ink_command(const TileCache *cache, const DrawCommand *command,
                               int left, int top, int right, int bottom,
                               int origin_y)
{
    if (cache->damage == NULL || right <= left || bottom <= top
        || !intersects(command, left, top, right, bottom)) return;
    /* Glyphs and strokes can reach a few pixels past their box; images
       and fills stay inside it. */
    static const int margins[] = {0, 8, 32, 128};
    size_t first = command->type == DRAW_IMAGE
        || command->type == DRAW_FILL_RECT ? 0 : 1;
    for (size_t i = first; i < sizeof(margins) / sizeof(margins[0]); i++) {
        int64_t box_left = (int64_t) command->x - margins[i];
        int64_t box_top = (int64_t) command->y - margins[i];
        int64_t box_right = (int64_t) command->x + command->width + margins[i];
        int64_t box_bottom = (int64_t) command->y + command->height + margins[i];
        if (box_left < left) box_left = left;
        if (box_top < top) box_top = top;
        if (box_right > right) box_right = right;
        if (box_bottom > bottom) box_bottom = bottom;
        if (box_right <= box_left || box_bottom <= box_top) continue;
        if (damage_part_painted(command, left, top, right, box_top)
            || damage_part_painted(command, left, box_bottom, right, bottom)
            || damage_part_painted(command, left, box_top, box_left, box_bottom)
            || damage_part_painted(command, box_right, box_top, right, box_bottom))
            continue;
        damage_ink(cache, box_left, box_top - origin_y, box_right,
                   box_bottom - origin_y);
        return;
    }
    damage_ink(cache, left, (int64_t) top - origin_y, right,
               (int64_t) bottom - origin_y);
}

static void damage_rect_join(TfDamageRect *into, const TfDamageRect *rect)
{
    int right = into->x + into->width, bottom = into->y + into->height;
    if (rect->x + rect->width > right) right = rect->x + rect->width;
    if (rect->y + rect->height > bottom) bottom = rect->y + rect->height;
    if (rect->x < into->x) into->x = rect->x;
    if (rect->y < into->y) into->y = rect->y;
    into->width = right - into->x;
    into->height = bottom - into->y;
}

/* Rectangles of one grid row, left to right: one per pending cell box,
   joined with the run to the left when both reach the shared cell edge and
   their rows overlap. Returns the count. */
static size_t damage_row_runs(const TfFrameDamage *damage, int row, int width,
                              int height, TfDamageRect *runs)
{
    size_t count = 0;
    bool open = false; /* The last run reaches the right edge of its cell. */
    for (int column = 0; column < damage->columns; column++) {
        TfCellBox box = damage->pending[row * damage->columns + column];
        if (damage_box_empty(box)) { open = false; continue; }
        int x = column * TILEFINCH_TILE_SIZE + box.x0;
        int right = column * TILEFINCH_TILE_SIZE + box.x1;
        int y = (damage->first_ty + row) * TILEFINCH_TILE_SIZE - damage->scroll_y + box.y0;
        int bottom = y + (box.y1 - box.y0);
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (right > width) right = width;
        if (bottom > height) bottom = height;
        if (right <= x || bottom <= y) { open = false; continue; }
        TfDamageRect rect = {x, y, right - x, bottom - y};
        TfDamageRect *last = count ? &runs[count - 1] : NULL;
        if (open && last != NULL && box.x0 == 0 && last->y < bottom
            && rect.y < last->y + last->height)
            damage_rect_join(last, &rect);
        else
            runs[count++] = rect;
        open = box.x1 == TILEFINCH_TILE_SIZE;
    }
    return count;
}

static void damage_sort(TfDamageRect *rects, size_t count)
{
    for (size_t i = 1; i < count; i++) {
        TfDamageRect rect = rects[i];
        size_t j = i;
        while (j > 0 && (rects[j - 1].y > rect.y
                         || (rects[j - 1].y == rect.y && rects[j - 1].x > rect.x))) {
            rects[j] = rects[j - 1];
            j--;
        }
        rects[j] = rect;
    }
}

unsigned tf_damage_take(TfFrameDamage *damage, int width, int height,
                        TfDamageRect *rects, unsigned limit, bool *full,
                        bool *merged)
{
    *full = false;
    *merged = false;
    if (damage == NULL || limit == 0 || width <= 0 || height <= 0) return 0;
    if (limit > TF_DAMAGE_RECT_LIMIT) limit = TF_DAMAGE_RECT_LIMIT;
    unsigned count = 0;
    if (damage->pending_full) {
        rects[0] = (TfDamageRect) {0, 0, width, height};
        *full = true;
        count = 1;
    } else {
        TfDamageRect list[TF_DAMAGE_CELLS];
        TfDamageRect bands[TF_DAMAGE_ROWS];
        size_t total = 0, band_count = 0;
        for (int row = 0; row < damage->rows; row++) {
            TfDamageRect runs[TF_DAMAGE_COLUMNS];
            size_t n = damage_row_runs(damage, row, width, height, runs);
            if (n == 0) continue;
            /* The bounding box of the row, for the lossy path. */
            bands[band_count] = runs[0];
            for (size_t i = 1; i < n; i++) damage_rect_join(&bands[band_count], &runs[i]);
            band_count++;
            /* A run continues a rectangle of the row above with the same
               columns that it touches: one rectangle for a change that
               crosses a tile row. */
            for (size_t i = 0; i < n; i++) {
                size_t j = 0;
                while (j < total && !(list[j].x == runs[i].x
                                      && list[j].width == runs[i].width
                                      && list[j].y + list[j].height == runs[i].y)) j++;
                if (j < total) list[j].height += runs[i].height;
                else list[total++] = runs[i];
            }
        }
        if (total <= limit) {
            memcpy(rects, list, total * sizeof(*rects));
            count = (unsigned) total;
        } else {
            /* Too many: one rectangle per grid row, then join the two
               neighbouring rows whose union adds the least area. Each
               rectangle keeps a band of rows of its own, so none overlap. */
            *merged = true;
            while (band_count > limit) {
                size_t best = 0;
                int64_t best_cost = INT64_MAX;
                for (size_t i = 0; i + 1 < band_count; i++) {
                    TfDamageRect joined = bands[i];
                    damage_rect_join(&joined, &bands[i + 1]);
                    int64_t cost = (int64_t) joined.width * joined.height
                        - (int64_t) bands[i].width * bands[i].height
                        - (int64_t) bands[i + 1].width * bands[i + 1].height;
                    if (cost < best_cost) { best_cost = cost; best = i; }
                }
                damage_rect_join(&bands[best], &bands[best + 1]);
                memmove(&bands[best + 1], &bands[best + 2],
                        (band_count - best - 2) * sizeof(*bands));
                band_count--;
            }
            memcpy(rects, bands, band_count * sizeof(*rects));
            count = (unsigned) band_count;
        }
        damage_sort(rects, count);
    }
    damage->pending_full = false;
    memset(damage->pending, 0, sizeof(damage->pending));
    return count;
}

/* Consecutive frame rows written over the same columns, marked as one
   rectangle. */
typedef struct {
    int left, right, top, bottom;
} DamageSpanRun;

static void damage_span_flush(const TileCache *cache, DamageSpanRun *run)
{
    if (run->bottom > run->top)
        damage_ink_as(cache, DAMAGE_MARK_FIXED, run->left, run->top, run->right,
                      run->bottom);
    run->top = run->bottom = 0;
}

static void damage_span(const TileCache *cache, DamageSpanRun *run, int left,
                        int right, int y)
{
    if (cache->damage == NULL) return;
    if (run->bottom > run->top && run->bottom == y && run->left == left
        && run->right == right) {
        run->bottom = y + 1;
        return;
    }
    damage_span_flush(cache, run);
    *run = (DamageSpanRun) {left, right, y, y + 1};
}

/* The cached fixed layer is blitted from now on in this compose. */
static void damage_fixed_blit(const TileCache *cache)
{
    TfFrameDamage *damage = cache->damage;
    if (damage != NULL && damage->composing
        && damage->compose_owner == cache->damage_owner)
        damage->blitted = true;
}

/* The blit leaves a parked cell as it is. */
static bool damage_parked_at(const TileCache *cache, int screen_x, int screen_y)
{
    const TfFrameDamage *damage = cache->damage;
    if (damage == NULL || !damage->any_parked) return false;
    int row = (screen_y + damage->scroll_y) / TILEFINCH_TILE_SIZE - damage->first_ty;
    size_t cell = (size_t) row * damage->columns
        + (size_t) (screen_x / TILEFINCH_TILE_SIZE);
    return damage_bit(damage->parked, cell);
}

/* The cached fixed layer's pixels, alpha or position may have changed. */
static void damage_fixed_changed(TileCache *cache)
{
    cache->damage_fixed_epoch++;
}

/* The tile was rasterized: a tracked compose compares its cell again. */
static void damage_rastered(const TileCache *cache, const RenderTile *tile)
{
    TfFrameDamage *damage = cache->damage;
    if (damage == NULL || damage->owner == 0
        || damage->owner != cache->damage_owner) return;
    int row = tile->tile_y - damage->first_ty;
    if (tile->tile_x < 0 || tile->tile_x >= damage->columns || row < 0
        || row >= damage->rows) return;
    damage_set_bit(damage->rastered,
                   (size_t) row * damage->columns + (size_t) tile->tile_x);
}

/* Before the first write of a compose into the cache's own frame.
   fixed_blit: the compose will blit the cached fixed layer. */
static void damage_compose_begin(TileCache *cache, const uint16_t *frame,
                                 int scroll_y, int viewport_width,
                                 int viewport_height, TfComposeKind kind,
                                 bool fixed_blit)
{
    TfFrameDamage *damage = cache->damage;
    if (damage == NULL || frame != cache->frame) return;
    int first_ty = scroll_y / TILEFINCH_TILE_SIZE;
    int last_ty = (scroll_y + viewport_height - 1) / TILEFINCH_TILE_SIZE;
    bool same = damage->owner != 0 && damage->owner == cache->damage_owner
        && damage->scroll_y == scroll_y && damage->width == viewport_width
        && damage->height == viewport_height;
    damage->composing = true;
    damage->compose_owner = cache->damage_owner;
    damage->canvas = kind == TF_COMPOSE_CANVAS;
    damage->tracked = same && (kind == TF_COMPOSE_CANVAS || !cache->placeholder_missing);
    /* A parked cell's tile must still be resident when ink unparks it. */
    damage->park_ok = damage->tracked && kind == TF_COMPOSE_TILES && fixed_blit
        && !cache->fixed_backdrop
        && cache->damage_fixed_epoch == damage->fixed_epoch
        && (size_t) damage->columns * damage->rows <= cache->tile_capacity;
    damage->any_parked = false;
    damage->blitted = false;
    memset(damage->parked, 0, sizeof(damage->parked));
    memset(damage->ink_now, 0, sizeof(damage->ink_now));
    memset(damage->other_now, 0, sizeof(damage->other_now));
    if (kind == TF_COMPOSE_TILES)
        damage_composing = damage->tracked ? cache : NULL;
    if (damage->tracked) return;
    /* Not tracked: the whole frame changes, and the grid follows this
       compose so that a complete tile compose can become the baseline. */
    damage->pending_full = true;
    damage->owner = 0;
    damage->scroll_y = scroll_y;
    damage->width = viewport_width;
    damage->height = viewport_height;
    damage->first_ty = first_ty;
    int cols = (viewport_width + TILEFINCH_TILE_SIZE - 1)
               / TILEFINCH_TILE_SIZE;
    int rows = last_ty - first_ty + 1;
    if (cols <= 0 || rows <= 0 || cols > 255 || rows > 255
        || (size_t) cols * (size_t) rows > TF_DAMAGE_CELLS) {
        damage->columns = 0;
        damage->rows = 0;
        damage->composing = false;
        return;
    }
    damage->columns = (uint8_t) cols;
    damage->rows = (uint8_t) rows;
    memset(damage->ink_prev, 0, sizeof(damage->ink_prev));
    memset(damage->other_prev, 0, sizeof(damage->other_prev));
    memset(damage->rastered, 0, sizeof(damage->rastered));
}

/* After the last write of a compose; ok is false when it stopped midway. */
static void damage_compose_end(TileCache *cache, const uint16_t *frame,
                               bool ok, TfComposeKind kind)
{
    TfFrameDamage *damage = cache->damage;
    if (damage_composing == cache) damage_composing = NULL;
    if (damage == NULL || frame != cache->frame || !damage->composing
        || damage->compose_owner != cache->damage_owner) return;
    damage->composing = false;
    /* A parked cell relies on the blit having run; anything else is not
       modelled. */
    if (!ok || (damage->any_parked && !damage->blitted)) {
        tf_damage_reset(damage);
        return;
    }
    if (kind == TF_COMPOSE_CANVAS) {
        /* No tile was copied: the canvas and the layers above it are ink
           over the previous frame. The fixed layer counts as other ink
           here, so that no later compose parks a cell it blitted over. */
        if (!damage->tracked) return;
        for (size_t cell = 0; cell < TF_DAMAGE_CELLS; cell++) {
            damage_box_join(&damage->pending[cell], damage->ink_now[cell]);
            damage_box_join(&damage->ink_prev[cell], damage->ink_now[cell]);
        }
        for (size_t word = 0; word < TF_DAMAGE_WORDS; word++)
            damage->other_prev[word] |= damage->other_now[word];
        return;
    }
    if (!damage->tracked) {
        if (cache->placeholder_missing || cache->placeholder_tiles != 0) return;
        damage->owner = cache->damage_owner;
    }
    for (size_t cell = 0; cell < TF_DAMAGE_CELLS; cell++) {
        if (damage_bit(damage->parked, cell)) {
            /* Unchanged: its ink stays. Ink after the blit is pending. */
            damage_box_join(&damage->ink_prev[cell], damage->ink_now[cell]);
            continue;
        }
        if (damage->tracked)
            damage_box_join(&damage->pending[cell], damage->ink_now[cell]);
        damage->ink_prev[cell] = damage->ink_now[cell];
    }
    /* A parked cell had no other ink before, so the new bits are exact. */
    memcpy(damage->other_prev, damage->other_now, sizeof(damage->other_prev));
    memset(damage->rastered, 0, sizeof(damage->rastered));
    memset(damage->parked, 0, sizeof(damage->parked));
    damage->any_parked = false;
    damage->fixed_epoch = cache->damage_fixed_epoch;
}

/* A writer the tracker does not model. */
static void damage_untracked_write(TileCache *cache)
{
    if (cache->damage != NULL) tf_damage_reset(cache->damage);
}

/* The body of copy_tile_to_frame in a tracked compose. A cell whose tile
   was not rasterized since the baseline and that holds no ink already
   shows the tile, and is skipped. So is a parked cell. Any other cell
   compares each row before it is overwritten, copies only the changed
   span, and records it: the frame holds the previous frame's pixels, so
   the comparison is exact inside old ink too. */
static void damage_copy_tile(TileCache *cache, const RenderTile *tile,
                             uint16_t *frame, int scroll_y,
                             int viewport_width, int viewport_height)
{
    TfFrameDamage *damage = cache->damage;
    int row = tile->tile_y - damage->first_ty;
    int column = tile->tile_x;
    if (row < 0 || row >= damage->rows || column < 0 || column >= damage->columns) {
        /* Outside the grid: copy as the engine does and report everything. */
        damage->pending_full = true;
        damage_composing = NULL;
        copy_tile_to_frame(tile, frame, scroll_y, viewport_width, viewport_height);
        damage_composing = cache;
        return;
    }
    size_t cell = (size_t) row * damage->columns + (size_t) column;
    if (!damage_bit(damage->rastered, cell)) {
        if (damage_box_empty(damage->ink_prev[cell])) return;
        if (damage->park_ok && !damage_bit(damage->other_prev, cell)) {
            damage_set_bit(damage->parked, cell);
            damage->any_parked = true;
            return;
        }
    }
    damage_copy_rows(damage, tile, frame, cell);
}
