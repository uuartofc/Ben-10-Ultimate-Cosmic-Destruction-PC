/*
 * ps3recomp - RSX FIFO parser test
 *
 * Verifies host-endian command words and method dispatch into the registered
 * backend. The live cellGcm consumer converts guest words before dispatch.
 *
 * No D3D12: a tiny recording backend captures the dispatched calls.
 *
 * Build:
 *   gcc -std=c11 -O2 -I../../../include ../rsx_commands.c test_rsx_fifo.c -o t.exe
 */

#include "rsx_commands.h"
#include "cellGcmSys.h"
#include <stdio.h>
#include <string.h>

/* --- recording backend ------------------------------------------------- */
static int      rec_clear_calls;
static u32      rec_clear_color;
static float    rec_clear_depth;
static u8       rec_clear_stencil;
static int      rec_blend_calls;
static int      rec_blend_enable;
static int      rec_draw_calls;
static u32      rec_draw_prim, rec_draw_first, rec_draw_count;

static void rb_clear(void* ud, u32 flags, u32 color, float depth, u8 stencil)
{
    (void)ud;
    (void)flags;
    rec_clear_calls++;
    rec_clear_color = color;
    rec_clear_depth = depth;
    rec_clear_stencil = stencil;
}
static void rb_set_blend(void* ud, const rsx_state* s)
{ (void)ud; rec_blend_calls++; rec_blend_enable = s->blend_enable; }
static void rb_draw_arrays(void* ud, u32 prim, u32 first, u32 count)
{ (void)ud; rec_draw_calls++; rec_draw_prim = prim; rec_draw_first = first; rec_draw_count = count; }

static rsx_backend g_rec = {0};

static u32 g_fifo[64];
static u32 g_fifo_words;

/* One increasing method + single data word (count = 1). */
static void emit_method(u32 method, u32 data)
{
    u32 header = (1u << 18) | (((method >> 2) & 0x7FF) << 2); /* type 0, count 1 */
    g_fifo[g_fifo_words++] = header;
    g_fifo[g_fifo_words++] = data;
}

#define CHECK(cond, msg) do { \
    if (cond) { printf("[PASS] %s\n", msg); } \
    else { printf("[FAIL] %s\n", msg); failures++; } } while (0)

int main(void)
{
    int failures = 0;

    g_rec.clear        = rb_clear;
    g_rec.set_blend    = rb_set_blend;
    g_rec.draw_arrays  = rb_draw_arrays;
    rsx_set_backend(&g_rec);

    rsx_state st;
    rsx_state_init(&st);
    CHECK(st.cull_face == 0x0405 && st.front_face == 0x0901 && !st.cull_face_enable,
          "RSX starts with back-face culling disabled and CCW front faces");
    CHECK(st.stencil_mask == 0xFF && st.stencil_write_mask == 0xFF && !st.stencil_two_sided &&
          st.back_stencil_mask == 0xFF && st.back_stencil_write_mask == 0xFF &&
          st.back_stencil_op_zfail == 0x1E00,
          "RSX starts with full stencil masks, KEEP and single-sided stencil");

    /* Build a small frame: set clear color, clear, enable blend, draw a tri. */
    emit_method(NV4097_SET_COLOR_CLEAR_VALUE, 0xAABBCCDD);
    emit_method(NV4097_CLEAR_SURFACE,         0xF);
    emit_method(NV4097_SET_BLEND_ENABLE,      1);
    emit_method(NV4097_SET_BEGIN_END,         RSX_PRIMITIVE_TRIANGLES);
    emit_method(NV4097_DRAW_ARRAYS,           (2u << 24) | 0u); /* count 3, first 0 */
    emit_method(NV4097_SET_BEGIN_END,         0);

    int n = rsx_process_command_buffer(&st, g_fifo, g_fifo_words * sizeof(u32));

    printf("methods processed: %d\n", n);
    CHECK(n == 6, "all 6 methods dispatched");
    CHECK(rec_clear_calls == 1 && rec_clear_color == 0xAABBCCDD,
          "clear dispatched with correct color");
    CHECK(rec_clear_depth == 1.0f && rec_clear_stencil == 0,
          "an unwritten clear register starts at the Z24S8 far plane");
    CHECK(rec_blend_calls == 1 && rec_blend_enable == 1,
          "set_blend flushed on BEGIN_END with enable=1");
    CHECK(rec_draw_calls == 1 && rec_draw_prim == RSX_PRIMITIVE_TRIANGLES &&
          rec_draw_first == 0 && rec_draw_count == 3,
          "draw_arrays dispatched (prim=5, first=0, count=3)");

    g_fifo_words = 0;
    emit_method(NV4097_SET_SURFACE_FORMAT, CELL_GCM_SURFACE_Z16 << 5);
    emit_method(NV4097_SET_ZSTENCIL_CLEAR_VALUE, 0xFFFF);
    emit_method(NV4097_CLEAR_SURFACE, 1);
    rsx_process_command_buffer(&st, g_fifo, g_fifo_words * sizeof(u32));
    CHECK(rec_clear_calls == 2 && rec_clear_depth == 1.0f && rec_clear_stencil == 0,
          "Z16 clear preserves far plane");

    g_fifo_words = 0;
    emit_method(NV4097_SET_SURFACE_FORMAT, CELL_GCM_SURFACE_Z24S8 << 5);
    emit_method(NV4097_SET_ZSTENCIL_CLEAR_VALUE, 0x1234567A);
    emit_method(NV4097_CLEAR_SURFACE, 3);
    rsx_process_command_buffer(&st, g_fifo, g_fifo_words * sizeof(u32));
    CHECK(rec_clear_calls == 3 && rec_clear_depth == (float)0x123456 / 16777215.0f &&
          rec_clear_stencil == 0x7A, "Z24S8 clear preserves depth and stencil");

    g_fifo_words = 0;
    emit_method(NV4097_SET_STENCIL_MASK, 0x15);
    emit_method(NV4097_SET_STENCIL_FUNC_MASK, 0xF0);
    emit_method(NV4097_SET_STENCIL_FUNC_REF, 0x40);
    emit_method(NV4097_SET_TWO_SIDED_STENCIL_TEST_ENABLE, 1);
    emit_method(NV4097_SET_BACK_STENCIL_MASK, 0x20);
    emit_method(NV4097_SET_BACK_STENCIL_FUNC_MASK, 0xB0);
    emit_method(NV4097_SET_BACK_STENCIL_FUNC_REF, 0x80);
    emit_method(NV4097_SET_BACK_STENCIL_OP_ZFAIL, 0x8508);
    rsx_process_command_buffer(&st, g_fifo, g_fifo_words * sizeof(u32));
    CHECK(st.stencil_write_mask == 0x15 && st.stencil_mask == 0xF0 && st.stencil_ref == 0x40 &&
          st.stencil_two_sided, "stencil masks, reference and face mode survive FIFO decode");
    CHECK(st.back_stencil_write_mask == 0x20 && st.back_stencil_mask == 0xB0 &&
          st.back_stencil_ref == 0x80 && st.back_stencil_op_zfail == 0x8508 &&
          st.stencil_op_zfail == 0x1E00, "back-face methods do not overwrite front-face stencil");

    printf("\n===========================================\n");
    printf("Results: %s (%d failure(s))\n", failures ? "FAIL" : "OK", failures);
    return failures ? 1 : 0;
}
