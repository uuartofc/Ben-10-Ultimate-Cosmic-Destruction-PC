/* Build the same opcode implementation with vectorized SPU float helpers.
 * spu_interp.c owns the loop, global state and CPU feature check. */
#ifdef PS3RECOMP_SPU_INTERP_AVX2_STEP
#include "spu_interp.c"
#endif
