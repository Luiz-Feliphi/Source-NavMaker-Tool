/* 4-wide bounding volume hierarchy, built once with a binned surface area heuristic. Deterministic. */
#include "collision_internal.h"
#include <stdlib.h>

#define LEAF_ITEMS 4
#define BINS 16
typedef struct builder { cl_bvh *b; const cl_box *boxes; uint32_t cap_nodes; } builder;

static cl_box merge(cl_box a, cl_box b) { return (cl_box){ cl_min(a.lo, b.lo), cl_max(a.hi, b.hi) }; }
static float area(cl_box b)
{
    nm_vec3 d = nm_sub(b.hi, b.lo);
    return d.x < 0 ? 0 : d.x * d.y + d.y * d.z + d.z * d.x;
}
static cl_box bounds(const builder *bd, uint32_t first, uint32_t count)
{
    cl_box r = CL_EMPTY_BOX;
    for (uint32_t i = 0; i < count; i++)
        r = merge(r, bd->boxes[bd->b->items[first + i]]);
    return r;
}

/* Reorders items[first, first + count) and returns the size of the first half. */
static uint32_t split(builder *bd, uint32_t first, uint32_t count)
{
    uint32_t *it = bd->b->items + first;
    cl_box cen = CL_EMPTY_BOX;
    for (uint32_t i = 0; i < count; i++)
        cl_box_add(&cen, nm_add(bd->boxes[it[i]].lo, bd->boxes[it[i]].hi));
    float best = 1e38f;
    int best_axis = -1, best_bin = 0;
    for (int ax = 0; ax < 3; ax++) {
        float lo = cl_axis(&cen.lo, ax), len = cl_axis(&cen.hi, ax) - lo;
        if (!(len > 1e-3f))
            continue;
        cl_box bb[BINS];
        uint32_t n[BINS] = { 0 };
        for (int i = 0; i < BINS; i++)
            bb[i] = CL_EMPTY_BOX;
        for (uint32_t i = 0; i < count; i++) {
            const cl_box *b = &bd->boxes[it[i]];
            int k = (int)((cl_axis(&b->lo, ax) + cl_axis(&b->hi, ax) - lo) / len * (BINS - 0.01f));
            n[k]++;
            bb[k] = merge(bb[k], *b);
        }
        float right[BINS];
        cl_box acc = CL_EMPTY_BOX;
        uint32_t cnt = 0;
        for (int i = BINS - 1; i > 0; i--) {
            acc = merge(acc, bb[i]);
            cnt += n[i];
            right[i] = cnt ? area(acc) * (float)cnt : 1e38f;
        }
        acc = CL_EMPTY_BOX;
        cnt = 0;
        for (int i = 0; i + 1 < BINS; i++) {
            acc = merge(acc, bb[i]);
            cnt += n[i];
            float cost = cnt ? area(acc) * (float)cnt + right[i + 1] : 1e38f;
            if (cost < best) {
                best = cost;
                best_axis = ax;
                best_bin = i;
            }
        }
    }
    if (best_axis < 0)
        return count / 2;
    float lo = cl_axis(&cen.lo, best_axis), len = cl_axis(&cen.hi, best_axis) - lo;
    uint32_t m = 0;
    for (uint32_t i = 0; i < count; i++) {
        const cl_box *b = &bd->boxes[it[i]];
        int k = (int)((cl_axis(&b->lo, best_axis) + cl_axis(&b->hi, best_axis) - lo) / len * (BINS - 0.01f));
        if (k <= best_bin) {
            uint32_t t = it[i];
            it[i] = it[m];
            it[m++] = t;
        }
    }
    return m && m < count ? m : count / 2;
}

static int32_t build_node(builder *bd, uint32_t first, uint32_t count, int depth)
{
    cl_bvh *b = bd->b;
    if (!cl_reserve((void **)&b->nodes, &bd->cap_nodes, b->num_nodes + 1, sizeof *b->nodes))
        return -1;
    int32_t id = (int32_t)b->num_nodes++;
    uint32_t f[4] = { first }, n[4] = { count };
    int parts = 1;
    while (parts < 4) {              /* keep halving the largest part */
        int big = 0;
        for (int i = 1; i < parts; i++)
            if (n[i] > n[big]) big = i;
        if (n[big] <= LEAF_ITEMS && parts > 1)
            break;
        if (n[big] < 2)
            break;
        uint32_t m = depth > 48 ? n[big] / 2 : split(bd, f[big], n[big]);
        f[parts] = f[big] + m;
        n[parts] = n[big] - m;
        n[big] = m;
        parts++;
    }
    cl_bvh_node node;
    for (int i = 0; i < 4; i++) {
        cl_box bx = i < parts ? bounds(bd, f[i], n[i]) : CL_EMPTY_BOX;
        for (int a = 0; a < 3; a++) {
            node.lo[a][i] = cl_axis(&bx.lo, a);
            node.hi[a][i] = cl_axis(&bx.hi, a);
        }
        node.child[i] = i < parts ? ~(int32_t)f[i] : CL_NO_CHILD;
        node.count[i] = i < parts ? n[i] : 0;
        if (i < parts && n[i] > LEAF_ITEMS) {
            node.child[i] = build_node(bd, f[i], n[i], depth + 1);
            node.count[i] = 0;
            if (node.child[i] < 0)
                return -1;
        }
    }
    b->nodes[id] = node;
    return id;
}

nm_status cl_bvh_build(cl_bvh *b, const cl_box *boxes, uint32_t count)
{
    *b = (cl_bvh){ 0 };
    if (!count)
        return NM_OK;
    b->items = malloc(count * sizeof *b->items);
    if (!b->items)
        return NM_ERR_MEMORY;
    b->num_items = count;
    for (uint32_t i = 0; i < count; i++)
        b->items[i] = i;
    builder bd = { b, boxes, 0 };
    if (build_node(&bd, 0, count, 0) < 0) {
        cl_bvh_free(b);
        return NM_ERR_MEMORY;
    }
    return NM_OK;
}

void cl_bvh_free(cl_bvh *b)
{
    free(b->nodes);
    free(b->items);
    *b = (cl_bvh){ 0 };
}
