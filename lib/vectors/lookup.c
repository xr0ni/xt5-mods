#include "include/x70_vectors.h"

static int same_width(unsigned int entry, unsigned int width)
{
    return !entry || !width || entry == width;
}

const struct x70_vector *x70_vectors_find_painted(const struct x70_vectors *v,
                                                   unsigned int id,
                                                   unsigned int height,
                                                   unsigned int width,
                                                   unsigned int paint_set)
{
    unsigned int i;
    if (!v) return 0;
    for (i = 0; i < v->count; ++i)
        if (v->entries[i].id == id && v->entries[i].height == height &&
            same_width(v->entries[i].width, width) &&
            v->entries[i].paint_set == paint_set)
            return &v->entries[i];
    return 0;
}

const struct x70_vector *x70_vectors_find(const struct x70_vectors *v,
                                          unsigned int id,
                                          unsigned int height)
{
    return x70_vectors_find_painted(v, id, height, 0, 0);
}
