#include "dice_render.h"
#include "ui_theme.h"
#include <math.h>
#include <string.h>

typedef struct {
    float x, y, scale;
} viewport_t;

typedef struct {
    const dice_face_t *geometry;
    dice_vec3_t center, normal, right, down;
} projected_face_t;

static lv_point_precise_t face_point(const viewport_t *view, const projected_face_t *face,
                                     float u, float v)
{
    float x = face->center.x + u * face->right.x + v * face->down.x;
    float y = face->center.y + u * face->right.y + v * face->down.y;
    return (lv_point_precise_t){lroundf(view->x + view->scale * x),
                                lroundf(view->y + view->scale * y)};
}

typedef struct { int8_t x, y; } nib_point_t;
typedef struct { const nib_point_t *points; uint8_t count; } glyph_t;

// Single-stroke engravings in a 6 × 10 grid. A lift splits strokes in a
// glyph, and LVGL copies each complete projected path into one draw task.
#define LIFT {-1,-1}
#define GLYPH(...) { (const nib_point_t[]){__VA_ARGS__}, \
                     sizeof((const nib_point_t[]){__VA_ARGS__}) / sizeof(nib_point_t) }
static const glyph_t digits[] = {
    GLYPH({2,0},{4,0},{6,2},{6,8},{4,10},{2,10},{0,8},{0,2},{2,0}),
    GLYPH({1,2},{3,0},{3,10},LIFT,{1,10},{5,10}),
    GLYPH({0,2},{2,0},{4,0},{6,2},{6,4},{0,10},{6,10}),
    GLYPH({0,1},{2,0},{4,0},{6,2},{6,3},{4,5},{2,5},LIFT,{4,5},{6,7},{6,8},{4,10},{2,10},{0,9}),
    GLYPH({5,10},{5,0},{0,7},{6,7}),
    GLYPH({6,0},{1,0},{0,5},{3,4},{5,5},{6,7},{6,8},{4,10},{2,10},{0,9}),
    GLYPH({5,0},{3,0},{1,2},{0,5},{0,8},{2,10},{4,10},{6,8},{6,6},{4,4},{2,4},{0,6}),
    GLYPH({0,0},{6,0},{2,10}),
    GLYPH({2,0},{4,0},{6,2},{6,3},{4,5},{2,5},{0,7},{0,8},{2,10},{4,10},{6,8},{6,7},{4,5},{2,5},{0,3},{0,2},{2,0}),
    GLYPH({6,4},{4,6},{2,6},{0,4},{0,2},{2,0},{4,0},{6,2},{6,5},{5,8},{3,10},{1,10})
};
static const glyph_t letters[] = {
    ['A'-'A'] = GLYPH({0,10},{3,0},{6,10},LIFT,{1,7},{5,7}),
    ['D'-'A'] = GLYPH({0,10},{0,0},{3,0},{6,3},{6,7},{3,10},{0,10}),
    ['E'-'A'] = GLYPH({6,0},{0,0},{0,10},{6,10},LIFT,{0,5},{5,5}),
    ['H'-'A'] = GLYPH({0,0},{0,10},LIFT,{6,0},{6,10},LIFT,{0,5},{6,5}),
    ['I'-'A'] = GLYPH({1,0},{5,0},LIFT,{3,0},{3,10},LIFT,{1,10},{5,10}),
    ['L'-'A'] = GLYPH({0,0},{0,10},{6,10}),
    ['S'-'A'] = GLYPH({6,1},{4,0},{2,0},{0,2},{0,3},{1,4},{5,6},{6,7},{6,8},{4,10},{2,10},{0,9}),
    ['T'-'A'] = GLYPH({0,0},{6,0},LIFT,{3,0},{3,10})
};
#undef GLYPH
#undef LIFT

static float dot(dice_vec3_t a, dice_vec3_t b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static dice_vec2_t face_uv(const dice_face_t *face, dice_vec3_t vertex)
{
    dice_vec3_t d = {vertex.x - face->center.x, vertex.y - face->center.y,
                     vertex.z - face->center.z};
    return (dice_vec2_t){dot(d, face->right), dot(d, face->down)};
}

static void stroke(lv_layer_t *layer, lv_point_precise_t *points, unsigned count,
                   int width, lv_color_t ink)
{
    if (count < 2) return;
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = ink;
    line.width = width;
    if (count == 2) {
        // LVGL can store a single segment directly in its task descriptor.
        line.p1 = points[0];
        line.p2 = points[1];
    } else {
        line.points = points;
        line.point_cnt = count;
    }
    line.round_start = line.round_end = true;
    lv_draw_line(layer, &line);
}

static const lv_point_precise_t pen_lift = {LV_DRAW_LINE_POINT_NONE, LV_DRAW_LINE_POINT_NONE};

static void inscription(lv_layer_t *layer, const viewport_t *view, const projected_face_t *face,
                        const char *text, dice_vec2_t center, dice_vec2_t right, float height,
                        lv_color_t ink)
{
    unsigned length = strlen(text);
    float cap_px = height * view->scale;
    if (cap_px * face->normal.z < 2.8f) return; // Foreshortened to less than a stroke.
    int width = LV_MAX(1, (int)lroundf(cap_px * 0.112f * (0.5f + 0.5f * face->normal.z)));
    for (unsigned c = 0; c < length; ++c) {
        char letter = text[c];
        const glyph_t *glyph = letter <= '9' ? &digits[letter - '0'] : &letters[letter - 'A'];
        lv_point_precise_t points[22]; // Longest glyph is 17 points plus an optional baseline.
        unsigned count = 0;
        float offset = ((float)c - ((float)length - 1) * 0.5f) * 0.88f;
        for (unsigned i = 0; i < glyph->count; ++i) {
            nib_point_t p = glyph->points[i];
            if (p.x < 0) {
                points[count++] = pen_lift;
                continue;
            }
            float x = (p.x * 0.1f - 0.3f + offset) * height;
            float y = (p.y * 0.1f - 0.5f) * height;
            points[count++] = face_point(view, face, center.x + right.x*x - right.y*y,
                                         center.y + right.y*x + right.x*y);
        }
        if (length == 1 && (letter == '6' || letter == '9')) {
            points[count++] = pen_lift;
            for (int end = -1; end <= 1; end += 2) {
                float x = end * 0.23f * height, y = 0.70f * height;
                points[count++] = face_point(view, face, center.x + right.x*x - right.y*y,
                                             center.y + right.y*x + right.x*y);
            }
        }
        stroke(layer, points, count, width, ink);
    }
}

static lv_color_t marking_ink(float up, const mtg_palette_t *palette)
{
    // A tabletop-facing mark catches the light. This singles out the winning
    // plane (or the d4 apex) even when a neighboring facet also faces the viewer.
    float t = fminf(1.0f, fmaxf(0.0f, up));
    float t2 = t*t;
    return lv_color_mix(palette->text, palette->muted, (uint8_t)(255*t2*t2*t2));
}

static void fill_face(lv_layer_t *layer, const dice_face_t *face,
                      const lv_point_precise_t *vertices, lv_color_t color)
{
    lv_draw_triangle_dsc_t tri;
    lv_draw_triangle_dsc_init(&tri);
    tri.color = color;
    unsigned n = face->vertex_count;
    if (n == 3) {
        for (unsigned i = 0; i < 3; ++i) tri.p[i] = vertices[face->vertices[i]];
        lv_draw_triangle(layer, &tri);
        return;
    }
    // Peel alternate corners from the convex polygon. Most internal diagonals
    // now join nearby vertices, especially on the 24-sided coin cap. The old
    // fan repainted nearly a diameter for each internal antialiasing seam.
    uint8_t ring[n];
    memcpy(ring, face->vertices, n);
    lv_point_precise_t seams[3 * (n - 3)];
    unsigned seam_points = 0;
    while (n > 3) {
        unsigned kept = 1;
        for (unsigned i = 1; i + 1 < n; i += 2) {
            tri.p[0] = vertices[ring[i - 1]];
            tri.p[1] = vertices[ring[i]];
            tri.p[2] = vertices[ring[i + 1]];
            lv_draw_triangle(layer, &tri);
            seams[seam_points++] = tri.p[0];
            seams[seam_points++] = tri.p[2];
            seams[seam_points++] = pen_lift;
            ring[kept++] = ring[i + 1];
        }
        if (!(n & 1)) ring[kept++] = ring[n - 1];
        n = kept;
    }
    for (unsigned i = 0; i < 3; ++i) tri.p[i] = vertices[ring[i]];
    lv_draw_triangle(layer, &tri);
    stroke(layer, seams, seam_points - 1, 3, color);
}

static void numbered_face(lv_layer_t *layer, const viewport_t *view,
                          const projected_face_t *face, const dice_shape_t *shape, lv_color_t ink)
{
    const dice_face_t *g = face->geometry;
    unsigned value = g->value;
    char text[3] = {0};
    if (value >= 10) {
        text[0] = '0' + value / 10;
        text[1] = '0' + value % 10;
    } else text[0] = '0' + value;

    // Fit the complete inscription in the actual convex polygon. A kite and a
    // triangle do not have the same space for a two-character number.
    float half_width = value < 10 ? 0.36f : 0.79f;
    float half_height = value == 6 || value == 9 ? 0.73f : 0.55f;
    float height = 100.0f;
    dice_vec2_t prev = face_uv(g, shape->vertices[g->vertices[g->vertex_count-1]]);
    for (unsigned i = 0; i < g->vertex_count; ++i) {
        dice_vec2_t next = face_uv(g, shape->vertices[g->vertices[i]]);
        float nx = prev.y - next.y, ny = next.x - prev.x;
        float extent = fabsf(nx)*half_width + fabsf(ny)*half_height;
        height = fminf(height, fabsf(nx*prev.x + ny*prev.y) / extent);
        prev = next;
    }
    inscription(layer, view, face, text, (dice_vec2_t){0,0}, (dice_vec2_t){1,0}, height*0.77f, ink);
}

static void tip_numbers(lv_layer_t *layer, const viewport_t *view, const projected_face_t *face,
                        const dice_shape_t *shape, const dice_pose_t *pose, dice_vec3_t up,
                        const mtg_palette_t *palette)
{
    const dice_face_t *g = face->geometry;
    for (unsigned i = 0; i < g->vertex_count; ++i) {
        unsigned vertex_id = g->vertices[i];
        dice_vec3_t vertex = shape->vertices[vertex_id];
        dice_vec2_t uv = face_uv(g, vertex);
        float radius = hypotf(uv.x, uv.y);
        dice_vec2_t right = {-uv.y / radius, uv.x / radius};
        dice_vec2_t center = {uv.x * 0.53f, uv.y * 0.53f};
        float top = dot(dice_rotate(&pose->rotation, vertex), up) / sqrtf(dot(vertex,vertex));
        char digit[2] = {(char)('1' + vertex_id), 0};
        inscription(layer, view, face, digit, center, right, 0.34f * radius, marking_ink(top, palette));
    }
}

// Front and back are struck with different emblems. Their lettering and
// engraving use the same face-plane projection as the numbered dice.
static void coin_face(lv_layer_t *layer, const viewport_t *view, const projected_face_t *face,
                      const dice_shape_t *shape, const mtg_palette_t *palette)
{
    const dice_face_t *g = face->geometry;
    dice_vec2_t first = face_uv(g, shape->vertices[g->vertices[0]]);
    float radius = hypotf(first.x, first.y);
    if (face->normal.z < 0.09f) return;

    // Minted ring plus a faceted sun for Heads and a crescent for Tails.
    lv_point_precise_t path[33];
    unsigned count = 0;
    for (unsigned i = 0; i <= 32; ++i) {
        float a = i * (6.28318531f / 32);
        path[i] = face_point(view, face, radius * 0.86f * cosf(a), radius * 0.86f * sinf(a));
    }
    stroke(layer, path, 33, 1, palette->muted);
    float r = radius * 0.27f;
    if (g->value == 1) {
        for (unsigned i = 0; i <= 16; ++i) {
            float a = i * (6.28318531f / 16);
            float arm = i % 2 ? r * 0.52f : r;
            path[count++] = face_point(view, face, arm*sinf(a), -0.27f*radius - arm*cosf(a));
        }
    } else {
        const dice_vec2_t moon[] = {{0.56f,-0.96f},{0,-1},{-0.57f,-0.80f},{-0.94f,-0.33f},
            {-1,0.20f},{-0.72f,0.70f},{-0.25f,1},{0.37f,0.96f},{0.86f,0.53f},{0.34f,0.56f},
            {-0.10f,0.39f},{-0.35f,-0.01f},{-0.32f,-0.46f},{-0.03f,-0.78f},{0.56f,-0.96f}};
        for (unsigned i = 0; i < sizeof(moon) / sizeof(moon[0]); ++i)
            path[count++] = face_point(view, face, moon[i].x*r, -0.27f*radius + moon[i].y*r);
    }
    stroke(layer, path, count, LV_MAX(1,(int)lroundf(view->scale*0.038f)), palette->accent);
    inscription(layer, view, face, g->value == 1 ? "HEADS" : "TAILS",
                (dice_vec2_t){0, 0.30f*radius}, (dice_vec2_t){1,0}, 0.34f*radius, palette->text);
}

static void draw_edges(lv_layer_t *layer, const dice_face_t *g, const float *facing,
                       const lv_point_precise_t *vertices, unsigned index, int width,
                       const mtg_palette_t *palette)
{
    for (unsigned i = 0; i < g->vertex_count; ++i) {
        unsigned neighbor = g->neighbors[i];
        if (facing[neighbor] > facing[index] || (facing[neighbor] == facing[index] && neighbor < index))
            continue;
        bool silhouette = facing[neighbor] <= 0;
        lv_point_precise_t edge[] = {vertices[g->vertices[i]], vertices[g->vertices[(i+1) % g->vertex_count]]};
        stroke(layer, edge, 2, silhouette ? width : LV_MAX(width - 1, 1),
               silhouette ? palette->accent : palette->muted);
    }
}

static float floor_scale(int32_t side)
{
    return side / DICE_TRAY_SIDE;
}

int32_t dice_render_preview_side(const dice_shape_t *shape, int32_t floor_side)
{
    float radius_sq = 0;
    for (unsigned i = 0; i < shape->vertex_count; ++i) {
        dice_vec3_t v = shape->vertices[i];
        radius_sq = fmaxf(radius_sq, dot(v, v));
    }
    float scale = floor_scale(floor_side);
    // Bound all orientations and include the silhouette stroke and antialiasing.
    int32_t radius = (int32_t)ceilf(sqrtf(radius_sq) * scale + dice_outline_width(scale) * 0.5f) + 2;
    return 2 * radius;
}

void dice_render_draw(lv_layer_t *layer, const lv_area_t *tray,
                      const dice_shape_t *shape, const dice_pose_t *pose)
{
    int w = lv_area_get_width(tray), h = lv_area_get_height(tray);
    float scale = floor_scale(LV_MIN(w, h));
    viewport_t view = {tray->x1 + w*0.5f + pose->x*scale,
                       tray->y1 + h*0.5f + pose->y*scale, scale};
    mtg_palette_t palette = mtg_palette();

    // Project each shared vertex once, including on the 20-face die.
    lv_point_precise_t vertices[shape->vertex_count];
    float facing[shape->face_count];
    for (unsigned i = 0; i < shape->vertex_count; ++i) {
        dice_vec3_t v = dice_rotate(&pose->rotation, shape->vertices[i]);
        vertices[i] = (lv_point_precise_t){lroundf(view.x + scale*v.x), lroundf(view.y + scale*v.y)};
    }
    const dice_vec3_t up = dice_tray_up(shape);
    for (unsigned i = 0; i < shape->face_count; ++i) {
        const dice_face_t *g = &shape->faces[i];
        dice_vec3_t n = dice_rotate(&pose->rotation, g->normal);
        facing[i] = n.z;
        if (n.z <= 0) continue;
        projected_face_t face = {
            .geometry = g,
            .center = dice_rotate(&pose->rotation, g->center),
            .normal = n,
            .right = dice_rotate(&pose->rotation, g->right),
            .down = dice_rotate(&pose->rotation, g->down),
        };
        float light = fmaxf(0, -0.36f*n.x - 0.48f*n.y + 0.80f*n.z);
        uint8_t shade = MTG_FACE_SHADOW + (MTG_FACE_HIGHLIGHT - MTG_FACE_SHADOW) * light;
        lv_color_t fill = mtg_material_shade(&palette, shade);
        lv_color_t ink = marking_ink(dot(n,up), &palette);
        fill_face(layer, g, vertices, fill);
        switch (shape->marking) {
            case DICE_FACE_NUMBERS: numbered_face(layer, &view, &face, shape, ink); break;
            case DICE_TIP_NUMBERS: tip_numbers(layer, &view, &face, shape, pose, up, &palette); break;
            case DICE_COIN_SIDES:
                if (g->value) coin_face(layer, &view, &face, shape, &palette);
                break;
        }
    }
    int width = dice_outline_width(scale);
    for (unsigned i = 0; i < shape->face_count; ++i) {
        const dice_face_t *g = &shape->faces[i];
        if (facing[i] <= 0) continue;
        if (shape->marking == DICE_COIN_SIDES && g->value) {
            // The perimeter is the model's actual cap outline, crisp at any size.
            lv_point_precise_t perimeter[g->vertex_count + 1];
            for (unsigned j = 0; j < g->vertex_count; ++j)
                perimeter[j] = vertices[g->vertices[j]];
            perimeter[g->vertex_count] = perimeter[0];
            stroke(layer, perimeter, g->vertex_count + 1, width, palette.accent);
        } else {
            draw_edges(layer, g, facing, vertices, i, width, &palette);
        }
    }
}
