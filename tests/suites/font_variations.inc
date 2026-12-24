/* The tiny two-master font is authored here, not a captured site resource. */
#include "variable_font_fixture.inc"
static bool test_discard_unconsumed_font_tables(void)
{
#if defined(TILEFINCH_TEST_HAVE_FREETYPE) && defined(TILEFINCH_TEST_WOFF2)
    /* A valid empty GPOS directory with unreachable padding. The bounded
       reader has no kern plan to consume; retain no dead table on the PSP. */
    const size_t padding = 247000;
    size_t old_length = sizeof(variable_font_fixture), length = (old_length+19u)&~(size_t)3u;
    unsigned count = read_be16(variable_font_fixture+4);
    unsigned char *sfnt = calloc(1,length+padding);
    CHECK(sfnt != NULL);
    size_t directory = 12u+count*16u;
    memcpy(sfnt,variable_font_fixture,directory);
    memcpy(sfnt+directory+16,variable_font_fixture+directory,old_length-directory);
    store_be16(sfnt+4,(uint16_t)(count+1));
    for(unsigned i=0;i<count;i++) {
        unsigned char *entry=sfnt+12u+16u*i;
        store_be32(entry+8,read_be32(entry+8)+16u);
    }
    unsigned char *entry=sfnt+directory;
    memcpy(entry,"GPOS",4);store_be32(entry+8,(uint32_t)length);store_be32(entry+12,(uint32_t)padding);
    store_be16(sfnt+length,1);
    store_be16(sfnt+length+4,10);store_be16(sfnt+length+6,12);store_be16(sfnt+length+8,14);
    unsigned char *encoded=NULL;size_t encoded_length=0;
    CHECK(build_null_transform_woff2(sfnt,length+padding,&encoded,&encoded_length));
    Budget budget;budget_init(&budget,4u*MIB);WebFontSet fonts={0};
    CHECK(font_face_load_encoded(&fonts.families[0].faces[0],&budget,encoded,encoded_length,256u*KIB));
    fonts.families[0].weights[0]=400;fonts.families[0].weight_max[0]=700;
    FontFamily web=FONT_SANS;CHECK(font_family_web(0,FONT_SANS,&web));
    const FontFace *face=font_context_face_at_weight(NULL,&fonts,web,false,true,700);
    CHECK(font_text_width_at_size_fixed_mode(face,"AV",2,40*64,false,false)>0);
    CHECK(font_face_backend_bytes(&fonts.families[0].faces[0])<64u*KIB);
    web_font_set_destroy(&fonts);CHECK(budget.current==0);free(sfnt);free(encoded);
#endif
    return true;
}

static bool test_variable_font_weights(void)
{
#ifdef TILEFINCH_TEST_HAVE_FREETYPE
    Budget budget; budget_init(&budget, 4u*MIB);
    WebFontSet fonts = {0};
    WebFontFamilyFaces *family = &fonts.families[0];
    CHECK(font_face_load_encoded(&family->faces[0], &budget,
        variable_font_fixture, sizeof(variable_font_fixture), 256u*KIB));
    family->weights[0] = 400; family->weight_max[0] = 700;
    FontFamily web = FONT_SANS; CHECK(font_family_web(0, FONT_SANS, &web));
    const FontFace *normal = font_context_face_at_weight(NULL, &fonts, web, false, false, 400);
    const FontFace *bold = font_context_face_at_weight(NULL, &fonts, web, false, true, 700);
    CHECK(normal != bold && normal->authored_weight == 400 && bold->authored_weight == 700);
    CHECK(!font_face_needs_synthetic_bold(NULL, &fonts, bold, 700));
    int width = font_text_width_at_size_fixed_mode(normal, "AV", 2, 40*64, false, false);
    int bold_width = font_text_width_at_size_fixed_mode(bold, "AV", 2, 40*64, false, false);
    CHECK(width > 0 && bold_width > width);
    int small = font_text_width_at_size_fixed_mode(normal, "AV", 2, 14*64, false, false);
    CHECK(small > 0 && (int64_t)width * 14 < (int64_t)small * 40);
    CHECK(font_text_width_at_size_fixed_mode(normal, "AV", 2, 40*64, false, false) == width);
    for (unsigned i = 0; i < 40; i++) {
        const FontFace *face = font_context_face_at_weight(NULL, &fonts, web, false, false, 400+i*5);
        CHECK(face != NULL && face->authored_weight >= 400 && face->authored_weight <= 700);
        CHECK(font_text_width_at_size_fixed_mode(face, "A", 1, 20*64, false, false) > 0);
    }
    CHECK(font_text_width_at_size_fixed_mode(bold, "AV", 2, 40*64, false, false) == bold_width);
    CHECK(font_text_width_at_size_fixed_mode(normal, "AV", 2, 40*64, false, false) == width);
    CHECK(font_face_backend_bytes(&family->faces[0]) < 256u*KIB);
    web_font_set_destroy(&fonts); CHECK(budget.current == 0);
    CHECK(sweep_font_allocation_failures(variable_font_fixture,
        sizeof(variable_font_fixture), 256u*KIB));
#endif
    return true;
}

#ifdef TILEFINCH_TEST_HAVE_FREETYPE
/* The fixture with a kern table whose A-V pair is -100 units at weight 400
   and -300 at weight 700, padded by `padding` unused bytes. */
static unsigned char *variable_font_with_kerning(unsigned format,
    size_t padding, size_t *size)
{
    unsigned char table[384], gdef[60] = {0};
    make_kerning_table(table, format, false, false, 2, 3);
    for (unsigned lookup = 0; lookup < 2; lookup++) {
        unsigned char *p = table + 128 + 128 * lookup;
        memset(p, 0, 128);
        store_be16(p, (uint16_t) format);
        store_be16(p + 4, 0x44); /* Advance and its variation. */
        unsigned device = format == 1 ? 20 : 32;
        unsigned coverage = format == 1 ? 26 : 38;
        store_be16(p + device + 4, 0x8000);
        store_be16(p + 2, (uint16_t) coverage);
        store_be16(p + coverage, 1);
        store_be16(p + coverage + 2, 1);
        store_be16(p + coverage + 4, 2);
        if (format == 1) {
            store_be16(p + 8, 1);
            store_be16(p + 10, 12);
            store_be16(p + 12, 1);
            store_be16(p + 14, 3);
            store_be16(p + 16, (uint16_t) -100);
            store_be16(p + 18, 8); /* From the pair set. */
        } else {
            store_be16(p + 8, 44);
            store_be16(p + 10, 52);
            store_be16(p + 12, 2);
            store_be16(p + 14, 2);
            store_be16(p + 28, (uint16_t) -100);
            store_be16(p + 30, 32); /* From the subtable. */
            for (unsigned side = 0; side < 2; side++) {
                unsigned char *classes = p + 44 + 8 * side;
                store_be16(classes, 1);
                store_be16(classes + 2, (uint16_t) (2 + side));
                store_be16(classes + 4, 1);
                store_be16(classes + 6, 1);
            }
        }
    }
    store_be16(gdef, 1); store_be16(gdef + 2, 3); store_be32(gdef + 14, 20);
    unsigned char *store = gdef + 20;
    store_be16(store, 1); store_be32(store + 2, 12);
    store_be16(store + 6, 1); store_be32(store + 8, 28);
    store_be16(store + 12, 2); store_be16(store + 14, 1);
    store_be16(store + 18, 0x4000); store_be16(store + 20, 0x4000);
    store_be16(store + 28, 1); store_be16(store + 30, 1);
    store_be16(store + 32, 1); store_be16(store + 36, (uint16_t) -200);

    size_t old_length = sizeof(variable_font_fixture);
    size_t at = (old_length + 32u + 3u) & ~(size_t) 3u;
    size_t gpos_length = sizeof(table) + padding;
    unsigned count = read_be16(variable_font_fixture + 4);
    size_t directory = 12u + count * 16u;
    unsigned char *font = calloc(1, at + sizeof(gdef) + gpos_length);
    if (font == NULL) return NULL;
    memcpy(font, variable_font_fixture, directory);
    memcpy(font + directory + 32, variable_font_fixture + directory,
           old_length - directory);
    for (unsigned i = 0; i < count; i++) {
        unsigned char *entry = font + 12u + 16u * i;
        store_be32(entry + 8, read_be32(entry + 8) + 32u);
    }
    store_be16(font + 4, (uint16_t) (count + 2));
    unsigned char *entry = font + directory;
    memcpy(entry, "GDEF", 4);
    store_be32(entry + 8, (uint32_t) at);
    store_be32(entry + 12, sizeof(gdef));
    memcpy(font + at, gdef, sizeof(gdef));
    at += sizeof(gdef);
    memcpy(entry + 16, "GPOS", 4);
    store_be32(entry + 24, (uint32_t) at);
    store_be32(entry + 28, (uint32_t) gpos_length);
    memcpy(font + at, table, sizeof(table));
    *size = at + gpos_length;
    return font;
}
#endif

/* A variable face kerns by the weight in use, and one that is admitted always
   has the memory left to draw its glyphs. */
static bool test_variable_font_kerning(void)
{
#ifdef TILEFINCH_TEST_HAVE_FREETYPE
    FontFamily web = FONT_SANS; CHECK(font_family_web(0, FONT_SANS, &web));
    for (unsigned format = 1; format <= 2; format++) {
        size_t size = 0;
        unsigned char *font = variable_font_with_kerning(format, 0, &size);
        CHECK(font != NULL);
        Budget budget; budget_init(&budget, 4u*MIB);
        WebFontSet fonts = {0};
        CHECK(font_face_load_encoded(&fonts.families[0].faces[0], &budget,
            font, size, 256u*KIB));
        fonts.families[0].weights[0] = 400; fonts.families[0].weight_max[0] = 700;
        static const struct { unsigned weight; int units; } rows[] = {
            {400, -100}, {700, -300}, {550, -200}, {400, -100}, {700, -300}};
        for (unsigned i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
            const FontFace *face = font_context_face_at_weight(NULL, &fonts,
                web, false, rows[i].weight >= 600, rows[i].weight);
            CHECK(face != NULL);
            int expected = rows[i].units * 40 * 64 / 1000;
            CHECK(font_kerning_at_size_fixed(face, 'A', 'V', 40*64) == expected);
            CHECK(font_kerning_at_size_fixed(face, 'V', 'A', 40*64) == 0);
            CHECK(font_text_width_at_size_fixed_mode(face, "AV", 2, 40*64, false, true)
                == font_text_width_at_size_fixed_mode(face, "AV", 2, 40*64, false, false)
                    + expected);
        }
        web_font_set_destroy(&fonts); CHECK(budget.current == 0);
        CHECK(sweep_font_allocation_failures(font, size, 256u*KIB));
        free(font);
    }
    unsigned admitted = 0, refused = 0;
    for (size_t limit = 8u*KIB; limit <= 128u*KIB; limit += 512u) {
        Budget budget; budget_init(&budget, 4u*MIB);
        WebFontSet fonts = {0};
        if (font_face_load_encoded(&fonts.families[0].faces[0], &budget,
                variable_font_fixture, sizeof(variable_font_fixture), limit)) {
            fonts.families[0].weights[0] = 400;
            fonts.families[0].weight_max[0] = 700;
            const FontFace *face = font_context_face_at_weight(NULL, &fonts,
                web, false, true, 700);
            CHECK(face != NULL && font_text_width_at_size_fixed_mode(
                face, "AV", 2, 40*64, false, false) > 0);
            admitted++;
        } else refused++;
        web_font_set_destroy(&fonts); CHECK(budget.current == 0);
    }
    CHECK(admitted != 0 && refused != 0);
#ifdef TILEFINCH_TEST_WOFF2
    /* Too large with its kerning, the face is kept without it. */
    size_t size = 0, encoded_length = 0;
    unsigned char *encoded = NULL;
    unsigned char *font = variable_font_with_kerning(1, 246000, &size);
    CHECK(font != NULL && build_null_transform_woff2(
        font, size, &encoded, &encoded_length));
    Budget budget; budget_init(&budget, 4u*MIB);
    FontFace face = {0};
    CHECK(font_face_load_encoded(&face, &budget, encoded, encoded_length, 256u*KIB));
    CHECK(font_text_width_at_size_fixed_mode(&face, "AV", 2, 40*64, false, true) > 0);
    CHECK(font_kerning_at_size_fixed(&face, 'A', 'V', 40*64) == 0);
    CHECK(font_face_backend_bytes(&face) < 128u*KIB);
    font_face_destroy(&face); CHECK(budget.current == 0);
    free(font); free(encoded);
#endif
#endif
    return true;
}

/* Every weight instance of a variable page face must paint each glyph at the
   pen position layout measured, even when the declared fallback is a stack
   with compatible Latin advance tables (system-ui, Verdana). */
static bool test_variable_font_paints_measured_advances(void)
{
#ifdef TILEFINCH_TEST_HAVE_FREETYPE
    static const char text[] = "AVAVA";
    const size_t length = sizeof(text) - 1u;
    enum { WIDTH = 320, HEIGHT = 64, SIZE = 40 };
    static const FontFamily fallbacks[] = {FONT_SYSTEM_SANS, FONT_HUMANIST_SANS};
    static const unsigned weights[] = {400, 700};
    Budget budget; budget_init(&budget, 4u*MIB);
    WebFontSet fonts = {0};
    FontSet fallback_fonts = {0};
    CHECK(font_face_load_encoded(&fonts.families[0].faces[0], &budget,
        variable_font_fixture, sizeof(variable_font_fixture), 256u*KIB));
    fonts.families[0].weights[0] = 400; fonts.families[0].weight_max[0] = 700;
    static uint16_t pixels[WIDTH * HEIGHT];
    for (size_t f = 0; f < sizeof(fallbacks)/sizeof(fallbacks[0]); f++) {
        FontFamily web = FONT_SANS;
        CHECK(font_family_web(0, fallbacks[f], &web));
        for (size_t w = 0; w < sizeof(weights)/sizeof(weights[0]); w++) {
            const FontFace *face = font_context_face_at_weight(
                NULL, &fonts, web, false, weights[w] >= 650, weights[w]);
            CHECK(face != NULL && face != &fonts.families[0].faces[0]
                  && face->authored_weight == weights[w]);
            FontFamily metric = font_context_metric_family(&fonts, web, face);
            DrawCommand command = {.type = DRAW_TEXT, .text = text,
                .text_length = length, .x = 4, .y = 4, .width = WIDTH - 8,
                .height = HEIGHT - 8, .font_size = SIZE,
                .font_weight = (uint8_t)(weights[w] / 10u),
                .opacity_scale = 256};
            draw_command_set_text_font_family(&command, web);
            LayoutDocument layout = {.budget = &budget, .commands = &command,
                .count = 1, .width = WIDTH, .height = HEIGHT,
                .fonts = &fallback_fonts, .web_fonts = &fonts,
                .page_background = 0xffffff};
            TileCache tiles;
            CHECK(tile_cache_init(&tiles, &budget, &layout, 1)
                  && tile_cache_set_frame(&tiles, pixels, WIDTH * HEIGHT)
                  && tile_cache_render_frame(&tiles, 0, WIDTH, HEIGHT, NULL));
            /* The authored glyphs are solid boxes separated by blank
               columns, so each inked span starts one glyph. */
            int starts[8]; size_t count = 0; bool inked = false;
            for (int x = 0; x < WIDTH; x++) {
                bool column = false;
                for (int y = 0; y < HEIGHT && !column; y++)
                    column = pixels[(size_t) y * WIDTH + (size_t) x] != 0xffffu;
                if (column && !inked && count < 8) starts[count++] = x;
                inked = column;
            }
            tile_cache_destroy(&tiles);
            CHECK(count == length);
            for (size_t at = 1; at < length; at++) {
                int measured = font_text_width_for_family_at_size_fixed_mode(
                    face, metric, text, at, SIZE * 64, false,
                    weights[w] >= 650, true);
                CHECK(measured > 0);
                int expected = starts[0] + (measured + 32) / 64;
                if (starts[at] < expected - 1 || starts[at] > expected + 1) {
                    fprintf(stderr, "variable paint drift fallback=%u weight=%u "
                        "glyph=%zu painted=%d measured=%d\n",
                        (unsigned) fallbacks[f], weights[w], at, starts[at],
                        expected);
                    return false;
                }
            }
            CHECK(metric == FONT_SANS);
        }
    }
    web_font_set_destroy(&fonts); CHECK(budget.current == 0);
#endif
    return true;
}

/* Mixed-weight and mixed-size prose alternates instances of one shared
   FreeType face. Returning to an instance that was already measured must
   reuse its ASCII advances instead of reloading every outline. */
static bool test_variable_font_instance_advances_survive_switches(void)
{
#ifdef TILEFINCH_TEST_HAVE_FREETYPE
    Budget budget; budget_init(&budget, 4u*MIB);
    WebFontSet fonts = {0};
    CHECK(font_face_load_encoded(&fonts.families[0].faces[0], &budget,
        variable_font_fixture, sizeof(variable_font_fixture), 256u*KIB));
    fonts.families[0].weights[0] = 400; fonts.families[0].weight_max[0] = 700;
    FontFamily web = FONT_SANS; CHECK(font_family_web(0, FONT_SANS, &web));
    const FontFace *regular = font_context_face_at_weight(NULL, &fonts, web, false, false, 400);
    const FontFace *medium = font_context_face_at_weight(NULL, &fonts, web, false, false, 500);
    const FontFace *bold = font_context_face_at_weight(NULL, &fonts, web, false, true, 700);
    const FontFace *faces[] = {regular, medium, bold, regular, bold};
    static const int sizes[] = {16 * 64, 16 * 64, 16 * 64, 14 * 64, 20 * 64};
    int widths[5] = {0};
    for (size_t i = 0; i < 5; i++) {
        widths[i] = font_text_width_at_size_fixed_mode(
            faces[i], "AV AV", 5, sizes[i], false, false);
        CHECK(widths[i] > 0);
    }
    CHECK(widths[2] > widths[1] && widths[1] > widths[0]);
    tilefinch_test_faults()->web_font_advance_loads = 0;
    for (unsigned round = 0; round < 20; round++) {
        for (size_t i = 0; i < 5; i++)
            CHECK(font_text_width_at_size_fixed_mode(
                faces[i], "AV AV", 5, sizes[i], false, false) == widths[i]);
    }
    unsigned loads = tilefinch_test_faults()->web_font_advance_loads;
    if (loads != 0) {
        fprintf(stderr, "variable instance advance reloads=%u\n", loads);
        return false;
    }
    web_font_set_destroy(&fonts); CHECK(budget.current == 0);
#endif
    return true;
}

static bool test_variable_font_descriptors(void)
{
    static const char html[] = "<style>"
        "@font-face{font-family:Variable;src:url(v.woff2);font-weight:100 900}"
        "@font-face{font-family:Variable;src:url(bad.woff2);font-weight:900 100}"
        "@font-face{font-family:Variable;src:url(bad2.woff2);font-weight:100 900 950}"
        "</style><p>range</p>";
    Budget budget; budget_init(&budget, 4u*MIB);CHECK(budget_install_lexbor(&budget));
    PocDocument document = {0}; Stylesheet sheet = {0};
    CHECK(document_parse(&document, &budget, html, sizeof(html)-1, 10)
        && stylesheet_build(&sheet, &budget, &document, 480));
    CHECK(stylesheet_web_font_source_count(&sheet) == 1);
    const WebFontSet *fonts = stylesheet_web_font_set(&sheet);
    CHECK(fonts != NULL && fonts->families[0].weights[0] == 100
        && fonts->families[0].weight_max[0] == 900);
    for (unsigned weight = 100; weight <= 900; weight += 100)
        CHECK(font_family_face_slot_at_weight(&fonts->families[0],weight,false) == 0);
    stylesheet_destroy(&sheet);document_destroy(&document);
    CHECK(budget.current == 0 && budget_uninstall_lexbor(&budget));
    return true;
}

static bool test_variable_weight_refusals(void)
{
#ifdef TILEFINCH_TEST_HAVE_FREETYPE
    bool reached = false;
    for (unsigned failure = 0; failure < 128; failure++) {
        Budget budget; budget_init(&budget, 4u*MIB);
        WebFontSet fonts = {0};
        CHECK(font_face_load_encoded(&fonts.families[0].faces[0], &budget,
            variable_font_fixture, sizeof(variable_font_fixture), 256u*KIB));
        fonts.families[0].weights[0] = 400; fonts.families[0].weight_max[0] = 700;
        FontFamily web = FONT_SANS; CHECK(font_family_web(0, FONT_SANS, &web));
        budget_inject_failure_after(&budget, failure);
        const FontFace *bold = font_context_face_at_weight(NULL,&fonts,web,false,true,700);
        (void)font_text_width_at_size_fixed_mode(bold,"AV",2,40*64,false,false);
        FontGlyph glyph = {0};
        (void)font_glyph_load_at_size(bold,'A',40*64,false,&glyph);
        font_glyph_destroy(bold,&glyph);
        bool injected = budget.injected_failure_count != 0;
        budget_clear_failure_injection(&budget);
        web_font_set_destroy(&fonts);
        if (budget.current) fprintf(stderr,"variation refusal step=%u remaining=%zu\n",failure,budget.current);
        CHECK(budget.current == 0);
        if (!injected) { reached = true; break; }
    }
    CHECK(reached);
#endif
    return true;
}
