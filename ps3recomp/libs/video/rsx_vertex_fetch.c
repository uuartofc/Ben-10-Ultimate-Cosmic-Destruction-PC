/*
 * ps3recomp - RSX guest vertex fetch (see rsx_vertex_fetch.h)
 */
#include "rsx_vertex_fetch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__SSE4_1__)
#include <smmintrin.h>
#endif

float rsx_rd_bef(const u8* p)
{
    u32 w; memcpy(&w, p, 4);
    w = ((w >> 24) & 0xFFu) | ((w >> 8) & 0xFF00u) |
        ((w << 8) & 0xFF0000u) | ((w << 24) & 0xFF000000u);
    float f; memcpy(&f, &w, 4); return f;
}

float rsx_rd_half_be(const u8* p)
{
    u16 h = (u16)((p[0] << 8) | p[1]);
    u32 sgn = (h >> 15) & 1u, exp = (h >> 10) & 0x1Fu, man = h & 0x3FFu, f;
    if (exp == 0)        f = sgn << 31;
    else if (exp == 31)  f = (sgn << 31) | 0x7F800000u | (man << 13);
    else                 f = (sgn << 31) | ((exp - 15u + 127u) << 23) | (man << 13);
    float o; memcpy(&o, &f, 4); return o;
}

static inline int ignore_vertex_frequency(void)
{
    static int nofreq = -1;  /* VP_NOFREQ diagnostic */
    if (nofreq < 0) nofreq = getenv("VP_NOFREQ") ? 1 : 0;
    return nofreq;
}

static void fetch_components(u32 type, u32 n, const u8* p, float out[4])
{
#if defined(__SSE4_1__)
    if (type == 2 && n >= 3) {
        const __m128i swap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4,
                                          11, 10, 9, 8, 15, 14, 13, 12);
        if (n == 4) {
            __m128i words = _mm_loadu_si128((const __m128i*)p);
            _mm_storeu_ps(out, _mm_castsi128_ps(_mm_shuffle_epi8(words, swap)));
        } else {
            // Read exactly three components and leave the constant W untouched.
            u32 last;
            memcpy(&last, p + 8, sizeof(last));
            __m128i words = _mm_insert_epi32(_mm_loadl_epi64((const __m128i*)p), (int)last, 2);
            words = _mm_shuffle_epi8(words, swap);
            _mm_storel_epi64((__m128i*)out, words);
            last = (u32)_mm_extract_epi32(words, 2);
            memcpy(out + 2, &last, sizeof(last));
        }
        return;
    }
    if (n == 4 && (type == 4 || type == 7)) {
        u32 packed;
        memcpy(&packed, p, sizeof(packed));
        __m128i bytes = _mm_cvtepu8_epi32(_mm_cvtsi32_si128((int)packed));
        __m128 values = _mm_cvtepi32_ps(bytes);
        if (type == 4) values = _mm_div_ps(values, _mm_set1_ps(255.0f));
        _mm_storeu_ps(out, values);
        return;
    }
#endif
    switch (type) {
    case 2: /* CELL_GCM_VERTEX_F: float32 BE */
        for (u32 k = 0; k < n; k++) out[k] = rsx_rd_bef(p + k * 4);
        break;
    case 3: /* SF: half float BE */
        for (u32 k = 0; k < n; k++) out[k] = rsx_rd_half_be(p + k * 2);
        break;
    case 4: /* UB: u8 normalized [0,1] */
        for (u32 k = 0; k < n; k++) out[k] = p[k] / 255.0f;
        break;
    case 1: /* S1: s16 normalized [-1,1] */
        for (u32 k = 0; k < n; k++) {
            s16 s = (s16)((p[k*2] << 8) | p[k*2+1]);
            out[k] = (float)s / 32767.0f;
        }
        break;
    case 5: /* S32K: s16 integer */
        for (u32 k = 0; k < n; k++)
            out[k] = (float)(s16)((p[k*2] << 8) | p[k*2+1]);
        break;
    case 7: /* UB256: u8 unnormalized */
        for (u32 k = 0; k < n; k++) out[k] = (float)p[k];
        break;
    default:
        for (u32 k = 0; k < n; k++) out[k] = rsx_rd_bef(p + k * 4);
        break;
    }
}

static void report_unrecognized_format(const rsx_vertex_attrib* attr, int idx)
{
    if (attr->type >= 1 && attr->type <= 7 && attr->type != 6) return;
    static int enabled = -1;
    if (enabled < 0) enabled = getenv("VTX_TYPEDBG") != NULL;
    if (!enabled) return;
    static u32 seen;
    const u32 bit = 1u << (attr->type & 31u);
    if (seen & bit) return;
    seen |= bit;
    fprintf(stderr, "[VTXTYPE] UNHANDLED type=%u attr=%d size=%u stride=%u\n",
            attr->type, idx, attr->size, attr->stride);
}

static inline void fetch_attrib_array(const rsx_state* st, int idx, u32 vi, float out[4])
{
    const rsx_vertex_attrib* a = &st->vertex_attribs[idx];

    /* Vertex frequency divisor (instancing). freq 0/1 = per-vertex. For
     * freq > 1 the element index is either vertex/freq (DIVIDE: per-instance
     * data advances once per freq verts) or vertex%freq (MODULO: a mesh
     * repeats every freq verts). NV4097_SET_FREQUENCY_DIVIDER_OPERATION's
     * per-attribute bit selects MODULO. DeferredShading's cube rings need
     * this: the shared cube mesh is MODULO, the per-instance transform in
     * attrib9 is DIVIDE -- without it attrib9 advanced every vertex and the
     * instanced cubes drew with garbage transforms (only the baseplate,
     * which isn't instanced, survived). */
    u32 ei = vi;
    if (a->frequency > 1 && !ignore_vertex_frequency())
        ei = (st->frequency_divider_op & (1u << idx)) ? vi % a->frequency : vi / a->frequency;

    /* Bit 31 of the vertex-array OFFSET selects the context DMA: 0 = LOCAL
     * (VRAM), 1 = MAIN (IO-mapped system memory). Resolve LOCAL as local --
     * routing it through cellGcmResolveOffset lets the IO table win for any
     * offset whose page the IO region also covers. One title's vertex arrays
     * sit at offsets like 0x4480, shadowed by its 1MB IO window at 0x11100000:
     * the array was uploaded to VRAM 0xC0004480 but resolved to main
     * 0x11104480, which is empty -- so every INDEXED mesh fetched zeros and
     * collapsed to the origin, while non-indexed geometry whose arrays lie
     * outside the shadowed pages drew fine. */
    u32 off = (a->offset & 0x7FFFFFFFu) + ei * a->stride;
    const u8* p = vm_base + cellGcmResolveLocated(!(a->offset & 0x80000000u), off);

    u32 n = a->size ? a->size : 4; if (n > 4) n = 4;
    report_unrecognized_format(a, idx);
    fetch_components(a->type, n, p, out);
}

void rsx_fetch_attrib(const rsx_state* st, int idx, u32 vi, float out[4])
{
    /* Missing array components come from the corresponding current register. */
    memcpy(out, st->vertex_data4f[idx], sizeof(st->vertex_data4f[idx]));
    const rsx_vertex_attrib* attr = &st->vertex_attribs[idx];
    if (vm_base && attr->enabled && attr->stride)
        fetch_attrib_array(st, idx, vi, out);
}

void rsx_fetch_vertex(const rsx_state* st, u32 vi, void* out)
{
    const size_t slot_bytes = sizeof(st->vertex_data4f[0]);
    memcpy(out, st->vertex_data4f, sizeof(st->vertex_data4f));
    if (!vm_base) return;

    for (int idx = 0; idx < RSX_MAX_VERTEX_ATTRIBS; idx++) {
        const rsx_vertex_attrib* attr = &st->vertex_attribs[idx];
        if (attr->enabled && attr->stride)
            fetch_attrib_array(st, idx, vi, (float*)((u8*)out + idx * slot_bytes));
    }
}

#define RSX_IO_PAGE_MASK 0xFFF00000u

static inline u32 vertex_element_index(const rsx_vertex_fetch_entry* entry, u32 index)
{
    if (entry->frequency <= 1) return index;
    return entry->modulo ? index % entry->frequency : index / entry->frequency;
}

void rsx_prepare_vertex_fetch(const rsx_state* st, u32 first_vertex, rsx_vertex_fetch_batch* batch)
{
    rsx_prepare_vertex_fetch_masked(st, first_vertex, 0xFFFFu, batch);
}

void rsx_prepare_vertex_fetch_masked(const rsx_state* st, u32 first_vertex, u32 mask,
                                     rsx_vertex_fetch_batch* batch)
{
    batch->state = st;
    batch->count = 0;
    batch->constant_slots = mask & 0xFFFFu;
    if (!vm_base) return;

    batch->local_base = cellGcmResolveLocated(1, 0);
    for (int idx = 0; idx < RSX_MAX_VERTEX_ATTRIBS; ++idx) {
        if (!(mask & (1u << idx))) continue;
        const rsx_vertex_attrib* attr = &st->vertex_attribs[idx];
        if (!attr->enabled || !attr->stride) continue;
        rsx_vertex_fetch_entry* entry = &batch->entries[batch->count++];
        entry->offset = attr->offset & 0x7FFFFFFFu;
        entry->main_memory = (u8)(attr->offset >> 31);
        entry->slot = (u8)idx;
        entry->stride = attr->stride;
        entry->size = attr->size && attr->size < 4 ? (u8)attr->size : 4;
        if (mask != 0xFFFFu && entry->size == 4)
            batch->constant_slots &= ~(1u << idx);
        entry->type = attr->type <= 7 ? (u8)attr->type : 0;
        entry->frequency = attr->frequency > 1 && !ignore_vertex_frequency() ? attr->frequency : 1;
        entry->modulo = (st->frequency_divider_op & (1u << idx)) != 0;
        if (entry->main_memory) {
            entry->first_page = (entry->offset + vertex_element_index(entry, first_vertex) * entry->stride) & RSX_IO_PAGE_MASK;
            entry->page_ea = cellGcmResolveLocated(0, entry->first_page);
        }
        report_unrecognized_format(attr, idx);
    }
}

void rsx_fetch_prepared_vertex(const rsx_vertex_fetch_batch* batch, u32 vi, void* out)
{
    const rsx_state* st = batch->state;
    const size_t slot_bytes = sizeof(st->vertex_data4f[0]);
    if (batch->constant_slots == 0xFFFFu)
        memcpy(out, st->vertex_data4f, sizeof(st->vertex_data4f));
    else for (u32 slots = batch->constant_slots; slots; slots &= slots - 1) {
        const u32 idx = (u32)__builtin_ctz(slots);
        memcpy((u8*)out + idx * slot_bytes, st->vertex_data4f[idx], slot_bytes);
    }
    for (u8 i = 0; i < batch->count; ++i) {
        const rsx_vertex_fetch_entry* entry = &batch->entries[i];
        const u32 offset = entry->offset + vertex_element_index(entry, vi) * entry->stride;
        u32 ea = batch->local_base + offset;
        if (entry->main_memory)
            ea = (offset & RSX_IO_PAGE_MASK) == entry->first_page
                ? entry->page_ea + (offset & ~RSX_IO_PAGE_MASK)
                : cellGcmResolveLocated(0, offset);
        fetch_components(entry->type, entry->size, vm_base + ea, (float*)((u8*)out + entry->slot * slot_bytes));
    }
}
