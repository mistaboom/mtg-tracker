#include "dice_roll.h"
#include <math.h>
#include <stdbool.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
// Each face gives its printed value (zero for an unmarked surface) and its
// outward-winding vertex indices. Derive the frame and adjacent edges once.
#define POLYGON(number, ...) { \
    .value = (number), .vertices = (const uint8_t[]){__VA_ARGS__}, \
    .vertex_count = sizeof((uint8_t[]){__VA_ARGS__}), \
    .neighbors = (uint8_t[sizeof((uint8_t[]){__VA_ARGS__})]){0} \
}

// The coin has two closed caps and a 24-segment rim.
static const dice_vec3_t coin_vertices[] = {
    {1.38f, 0, 0.115f}, {1.3329776f, 0.3571703f, 0.115f}, {1.1951151f, 0.69f, 0.115f},
    {0.9758074f, 0.9758074f, 0.115f}, {0.69f, 1.1951151f, 0.115f}, {0.3571703f, 1.3329776f, 0.115f},
    {0, 1.38f, 0.115f}, {-0.3571703f, 1.3329776f, 0.115f}, {-0.69f, 1.1951151f, 0.115f},
    {-0.9758074f, 0.9758074f, 0.115f}, {-1.1951151f, 0.69f, 0.115f}, {-1.3329776f, 0.3571703f, 0.115f},
    {-1.38f, 0, 0.115f}, {-1.3329776f, -0.3571703f, 0.115f}, {-1.1951151f, -0.69f, 0.115f},
    {-0.9758074f, -0.9758074f, 0.115f}, {-0.69f, -1.1951151f, 0.115f}, {-0.3571703f, -1.3329776f, 0.115f},
    {0, -1.38f, 0.115f}, {0.3571703f, -1.3329776f, 0.115f}, {0.69f, -1.1951151f, 0.115f},
    {0.9758074f, -0.9758074f, 0.115f}, {1.1951151f, -0.69f, 0.115f}, {1.3329776f, -0.3571703f, 0.115f},
    {1.38f, 0, -0.115f}, {1.3329776f, 0.3571703f, -0.115f}, {1.1951151f, 0.69f, -0.115f},
    {0.9758074f, 0.9758074f, -0.115f}, {0.69f, 1.1951151f, -0.115f}, {0.3571703f, 1.3329776f, -0.115f},
    {0, 1.38f, -0.115f}, {-0.3571703f, 1.3329776f, -0.115f}, {-0.69f, 1.1951151f, -0.115f},
    {-0.9758074f, 0.9758074f, -0.115f}, {-1.1951151f, 0.69f, -0.115f}, {-1.3329776f, 0.3571703f, -0.115f},
    {-1.38f, 0, -0.115f}, {-1.3329776f, -0.3571703f, -0.115f}, {-1.1951151f, -0.69f, -0.115f},
    {-0.9758074f, -0.9758074f, -0.115f}, {-0.69f, -1.1951151f, -0.115f}, {-0.3571703f, -1.3329776f, -0.115f},
    {0, -1.38f, -0.115f}, {0.3571703f, -1.3329776f, -0.115f}, {0.69f, -1.1951151f, -0.115f},
    {0.9758074f, -0.9758074f, -0.115f}, {1.1951151f, -0.69f, -0.115f}, {1.3329776f, -0.3571703f, -0.115f},
};
static dice_face_t coin_faces[] = {
    POLYGON(1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23),
    POLYGON(2, 47, 46, 45, 44, 43, 42, 41, 40, 39, 38, 37, 36, 35, 34, 33, 32, 31, 30, 29, 28, 27, 26, 25, 24),
    POLYGON(0, 0, 24, 25, 1),
    POLYGON(0, 1, 25, 26, 2),
    POLYGON(0, 2, 26, 27, 3),
    POLYGON(0, 3, 27, 28, 4),
    POLYGON(0, 4, 28, 29, 5),
    POLYGON(0, 5, 29, 30, 6),
    POLYGON(0, 6, 30, 31, 7),
    POLYGON(0, 7, 31, 32, 8),
    POLYGON(0, 8, 32, 33, 9),
    POLYGON(0, 9, 33, 34, 10),
    POLYGON(0, 10, 34, 35, 11),
    POLYGON(0, 11, 35, 36, 12),
    POLYGON(0, 12, 36, 37, 13),
    POLYGON(0, 13, 37, 38, 14),
    POLYGON(0, 14, 38, 39, 15),
    POLYGON(0, 15, 39, 40, 16),
    POLYGON(0, 16, 40, 41, 17),
    POLYGON(0, 17, 41, 42, 18),
    POLYGON(0, 18, 42, 43, 19),
    POLYGON(0, 19, 43, 44, 20),
    POLYGON(0, 20, 44, 45, 21),
    POLYGON(0, 21, 45, 46, 22),
    POLYGON(0, 22, 46, 47, 23),
    POLYGON(0, 23, 47, 24, 0),
};

// The vertex index plus one is its printed d4 tip value.
static const dice_vec3_t d4_vertices[] = {
    {0.96f, -0.96f, 0.96f}, {-0.96f, 0.96f, 0.96f}, {0.96f, 0.96f, -0.96f},
    {-0.96f, -0.96f, -0.96f},
};
static dice_face_t d4_faces[] = {
    POLYGON(0, 1, 0, 2),
    POLYGON(0, 3, 0, 1),
    POLYGON(0, 2, 0, 3),
    POLYGON(0, 3, 1, 2),
};

static const dice_vec3_t d6_vertices[] = {
    {-1, -1, -1}, {-1, -1, 1}, {-1, 1, -1},
    {-1, 1, 1}, {1, -1, -1}, {1, -1, 1},
    {1, 1, -1}, {1, 1, 1},
};
static dice_face_t d6_faces[] = {
    POLYGON(1, 1, 5, 7, 3),
    POLYGON(2, 5, 4, 6, 7),
    POLYGON(3, 0, 4, 5, 1),
    POLYGON(4, 3, 7, 6, 2),
    POLYGON(5, 0, 1, 3, 2),
    POLYGON(6, 4, 0, 2, 6),
};

static const dice_vec3_t d8_vertices[] = {
    {1.67f, 0, 0}, {-1.67f, 0, 0}, {0, 1.67f, 0},
    {0, -1.67f, 0}, {0, 0, 1.67f}, {0, 0, -1.67f},
};
static dice_face_t d8_faces[] = {
    POLYGON(1, 4, 0, 2),
    POLYGON(2, 2, 1, 4),
    POLYGON(3, 3, 0, 4),
    POLYGON(4, 4, 1, 3),
    POLYGON(5, 2, 0, 5),
    POLYGON(6, 5, 1, 2),
    POLYGON(7, 5, 0, 3),
    POLYGON(8, 3, 1, 5),
};

// Pentagonal trapezohedron: the staggered ring makes ten planar kites.
static const dice_vec3_t d10_vertices[] = {
    {0, 0, 1.7f}, {0, 0, -1.7f}, {1.4f, 0, -0.1794738f},
    {1.1326238f, 0.8228994f, 0.1794738f}, {0.4326238f, 1.3314791f, -0.1794738f}, {-0.4326238f, 1.3314791f, 0.1794738f},
    {-1.1326238f, 0.8228994f, -0.1794738f}, {-1.4f, 0, 0.1794738f}, {-1.1326238f, -0.8228994f, -0.1794738f},
    {-0.4326238f, -1.3314791f, 0.1794738f}, {0.4326238f, -1.3314791f, -0.1794738f}, {1.1326238f, -0.8228994f, 0.1794738f},
};
static dice_face_t d10_faces[] = {
    POLYGON(1, 5, 0, 3, 4),
    POLYGON(2, 7, 0, 5, 6),
    POLYGON(3, 2, 3, 0, 11),
    POLYGON(4, 8, 9, 0, 7),
    POLYGON(5, 11, 0, 9, 10),
    POLYGON(6, 5, 4, 1, 6),
    POLYGON(7, 2, 1, 4, 3),
    POLYGON(8, 6, 1, 8, 7),
    POLYGON(9, 11, 10, 1, 2),
    POLYGON(10, 9, 8, 1, 10),
};

static const dice_vec3_t d12_vertices[] = {
    {-0.97f, -0.97f, -0.97f}, {-0.97f, -0.97f, 0.97f}, {-0.97f, 0.97f, -0.97f},
    {-0.97f, 0.97f, 0.97f}, {0.97f, -0.97f, -0.97f}, {0.97f, -0.97f, 0.97f},
    {0.97f, 0.97f, -0.97f}, {0.97f, 0.97f, 0.97f}, {0, -0.599493f, -1.569493f},
    {-0.599493f, -1.569493f, 0}, {-1.569493f, 0, -0.599493f}, {0, -0.599493f, 1.569493f},
    {-0.599493f, 1.569493f, 0}, {1.569493f, 0, -0.599493f}, {0, 0.599493f, -1.569493f},
    {0.599493f, -1.569493f, 0}, {-1.569493f, 0, 0.599493f}, {0, 0.599493f, 1.569493f},
    {0.599493f, 1.569493f, 0}, {1.569493f, 0, 0.599493f},
};
static dice_face_t d12_faces[] = {
    POLYGON(1, 17, 11, 5, 19, 7),
    POLYGON(2, 3, 16, 1, 11, 17),
    POLYGON(3, 18, 12, 3, 17, 7),
    POLYGON(4, 5, 11, 1, 9, 15),
    POLYGON(5, 19, 13, 6, 18, 7),
    POLYGON(6, 3, 12, 2, 10, 16),
    POLYGON(7, 5, 15, 4, 13, 19),
    POLYGON(8, 16, 10, 0, 9, 1),
    POLYGON(9, 6, 14, 2, 12, 18),
    POLYGON(10, 15, 9, 0, 8, 4),
    POLYGON(11, 6, 13, 4, 8, 14),
    POLYGON(12, 14, 8, 0, 10, 2),
};

static const dice_vec3_t d20_vertices[] = {
    {0, -0.88f, -1.4238699f}, {-0.88f, -1.4238699f, 0}, {-1.4238699f, 0, -0.88f},
    {0, -0.88f, 1.4238699f}, {-0.88f, 1.4238699f, 0}, {1.4238699f, 0, -0.88f},
    {0, 0.88f, -1.4238699f}, {0.88f, -1.4238699f, 0}, {-1.4238699f, 0, 0.88f},
    {0, 0.88f, 1.4238699f}, {0.88f, 1.4238699f, 0}, {1.4238699f, 0, 0.88f},
};
static dice_face_t d20_faces[] = {
    POLYGON(1, 9, 3, 11),
    POLYGON(2, 8, 3, 9),
    POLYGON(3, 10, 9, 11),
    POLYGON(4, 9, 4, 8),
    POLYGON(5, 11, 3, 7),
    POLYGON(6, 8, 1, 3),
    POLYGON(7, 10, 4, 9),
    POLYGON(8, 3, 1, 7),
    POLYGON(9, 11, 5, 10),
    POLYGON(10, 4, 2, 8),
    POLYGON(11, 7, 5, 11),
    POLYGON(12, 2, 1, 8),
    POLYGON(13, 6, 4, 10),
    POLYGON(14, 1, 0, 7),
    POLYGON(15, 10, 5, 6),
    POLYGON(16, 6, 2, 4),
    POLYGON(17, 7, 0, 5),
    POLYGON(18, 2, 0, 1),
    POLYGON(19, 5, 0, 6),
    POLYGON(20, 6, 0, 2),
};

// Screen-space tray up for each camera inclination. A low tetrahedron view
// reveals its tip. A near overhead octahedron view retains all six silhouette
// vertices, where a 22-degree inclination can project the d8 as a square.
static const dice_vec3_t face_up = {0, -0.37460659f, 0.92718385f}; // 22 degrees
static const dice_vec3_t tip_up = {0, -0.78801075f, 0.61566148f};  // 52 degrees
static const dice_vec3_t octa_up = {0, -0.12186934f, 0.99254615f}; // 7 degrees

#define SHAPE(name, geometry, marks, outcomes, view) { \
    .label = (name), .marking = (marks), .outcome_count = (outcomes), .tray_up = &(view), \
    .vertices = geometry##_vertices, .vertex_count = COUNT(geometry##_vertices), \
    .faces = geometry##_faces, .face_count = COUNT(geometry##_faces) \
}

const dice_shape_t dice_catalog[DICE_COUNT] = {
    [DICE_COIN] = SHAPE("Coin", coin, DICE_COIN_SIDES, 2, face_up),
    [DICE_D4]   = SHAPE("d4", d4, DICE_TIP_NUMBERS, 4, tip_up),
    [DICE_D6]   = SHAPE("d6", d6, DICE_FACE_NUMBERS, 6, face_up),
    [DICE_D8]   = SHAPE("d8", d8, DICE_FACE_NUMBERS, 8, octa_up),
    [DICE_D10]  = SHAPE("d10", d10, DICE_FACE_NUMBERS, 10, face_up),
    [DICE_D12]  = SHAPE("d12", d12, DICE_FACE_NUMBERS, 12, face_up),
    [DICE_D20]  = SHAPE("d20", d20, DICE_FACE_NUMBERS, 20, face_up),
};

static dice_vec3_t difference(dice_vec3_t a, dice_vec3_t b)
{
    return (dice_vec3_t){a.x-b.x, a.y-b.y, a.z-b.z};
}

static dice_vec3_t cross(dice_vec3_t a, dice_vec3_t b)
{
    return (dice_vec3_t){a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
}

static dice_vec3_t unit(dice_vec3_t v)
{
    float length = sqrtf(v.x*v.x + v.y*v.y + v.z*v.z);
    return (dice_vec3_t){v.x/length, v.y/length, v.z/length};
}

static void prepare_mesh(const dice_shape_t *shape)
{
    dice_face_t *faces = shape->faces;
    for (unsigned i = 0; i < shape->face_count; ++i) {
        dice_face_t *f = &faces[i];
        dice_vec3_t v0 = shape->vertices[f->vertices[0]];
        dice_vec3_t edge = difference(shape->vertices[f->vertices[1]], v0);
        dice_vec3_t diagonal = difference(shape->vertices[f->vertices[2]], v0);
        f->right = unit(edge);
        f->normal = unit(cross(edge, diagonal));
        f->down = cross(f->normal, f->right);
        dice_vec3_t sum = {0};
        for (unsigned k = 0; k < f->vertex_count; ++k) {
            dice_vec3_t corner = shape->vertices[f->vertices[k]];
            sum.x += corner.x;
            sum.y += corner.y;
            sum.z += corner.z;
        }
        f->center = (dice_vec3_t){sum.x/f->vertex_count, sum.y/f->vertex_count,
                                  sum.z/f->vertex_count};
        // The same physical edge has opposite winding on its two faces.
        // Process pairs once to populate both sides.
        for (unsigned j = 0; j < i; ++j) {
            dice_face_t *other = &faces[j];
            for (unsigned a = 0; a < f->vertex_count; ++a)
                for (unsigned b = 0; b < other->vertex_count; ++b)
                    if (f->vertices[a] == other->vertices[(b+1) % other->vertex_count] &&
                        other->vertices[b] == f->vertices[(a+1) % f->vertex_count]) {
                        f->neighbors[a] = j;
                        other->neighbors[b] = i;
                    }
        }
    }
}

void dice_catalog_init(void)
{
    static bool ready;
    if (ready) return;
    for (unsigned i = 0; i < DICE_COUNT; ++i) prepare_mesh(&dice_catalog[i]);
    ready = true;
}
