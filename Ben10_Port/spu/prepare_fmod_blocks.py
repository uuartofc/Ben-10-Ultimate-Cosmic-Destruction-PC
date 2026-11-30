"""Specialize the SPU interpreter for verified FMOD code from the local disc."""

import argparse
import hashlib
from pathlib import Path
import sys


# File offsets in the BLUS30663 PPU ELF and the addresses used by its SPU loader.
IMAGES = (
    ("mixer", 0x836F00, 75504, 0,
     "00117305b3c842f7d824850cd8b8cc45969a814ea60c2aee9d0813a2c238e323"),
    ("decode", 0x853B80, 27984, 0x11FD0,
     "8df2894f3ee181f762b84567a853800ad1de1c7d5bea70738f1e51e08c0b64ea"),
    ("effects", 0x85A900, 13436, 0x16220,
     "22a7771fcfd119d641a99cdc243999c7d4603eeb241d5b7276495c1a73b91e85"),
)

DIRECT_BRANCHES = {"br", "bra", "brz", "brnz", "brhz", "brhnz", "brsl", "brasl"}
ADPCM_GUARDS = {
    "decode": (("ben10_fmod_adpcm_code", 0x15068, 0x15BD0),
               ("ben10_fmod_adpcm_tables", 0x181C0, 0x182C0),
               ("ben10_fmod_adpcm_callers", 0x13310, 0x13C60)),
}
LOADS = {"lqd", "lqx", "lqa", "lqr"}
WRITES = {"stqd", "stqx", "stqa", "stqr"}
HINTS = {"hbr", "hbra", "hbrr", "nop", "lnop"}
# Keep branches, channel ops and traps in the interpreter. These register
# operations lower to the same helpers in both paths.
REGISTER_OPS = set("""
    a ai sf sfi ah ahi sfh sfhi and andi andc andbi andhi
    or ori orc orbi orhi xor xori xorbi xorhi eqv nand nor
    ceq ceqi ceqh ceqhi ceqb ceqbi cgt cgti cgth cgthi cgtb cgtbi
    clgt clgti clgth clgthi clgtb clgtbi
    il ila ilh ilhu iohl fsmbi shl shli shlh shlhi rot roti roth rothi
    rotma rotmai rotm rotmi rotmah rotmahi rothm rothmi
    shlqbi shlqbii shlqby shlqbyi shlqbybi rotqby rotqbyi rotqbybi
    rotqbi rotqbii rotqmbi rotqmbii rotqmby rotqmbyi rotqmbybi
    fsm fsmb fsmh clz cntb gb gbb gbh orx
    cbd cbx chd chx cwd cwx cdd cdx
    cg bg mpy mpyu mpyi mpyui mpyhh mpyhha mpyhhau mpyhhu mpyh mpys mpya
    addx sfx cgx bgx xsbh xshw xswd absdb avgb sumb
    fa fs fm fma fms fnms fceq fcgt fcmeq fcmgt
    cflts cfltu csflt cuflt frest frsqest fi selb shufb
""".split())
SUPPORTED = REGISTER_OPS | LOADS | WRITES | HINTS


def partition(instructions):
    starts = set()
    for instruction in instructions:
        if instruction.mnemonic in DIRECT_BRANCHES:
            displacement = (instruction.raw >> 7) & 0xFFFF
            if displacement & 0x8000:
                displacement -= 0x10000
            base = 0 if instruction.mnemonic in {"bra", "brasl"} else instruction.addr
            starts.add((base + displacement * 4) & 0x3FFFC)

    current = []
    for instruction in instructions:
        boundary = instruction.mnemonic not in SUPPORTED or instruction.addr == 0xA70
        if current and (boundary or instruction.addr in starts or len(current) == 24):
            yield current
            current = []
        if boundary:
            continue
        current.append(instruction)
        # The next dispatch always rechecks code bytes after a branch or store.
        if instruction.mnemonic in WRITES:
            yield current
            current = []
    if current:
        yield current


def write_block(out, name, instructions, translate):
    address = instructions[0].addr
    expected = "".join(f"\\x{byte:02x}" for item in instructions
                       for byte in item.raw.to_bytes(4, "big"))
    out.write(f"\nstatic unsigned {name}(spu_context* ctx, unsigned limit)\n{{\n")
    out.write(f'    if (limit < {len(instructions)} || '
              f'memcmp(ctx->ls + {address:#x}, "{expected}", {len(instructions) * 4})) return 0;\n')
    for item in instructions:
        if item.mnemonic in HINTS:
            continue
        if item.mnemonic in LOADS | WRITES:
            out.write(f"    ctx->pc = {item.addr:#x};\n")
        out.write(f"    {translate(item)}\n")
    out.write(f"    ctx->pc = {(instructions[-1].addr + 4) & 0x3FFFC:#x};\n")
    out.write(f"    return {len(instructions)};\n}}\n")


def escaped_bytes(data):
    return "".join(f"\\x{byte:02x}" for byte in data)


def guard_data(sections, image, relocation, low, high):
    for section in sections:
        first = section["addr"] + relocation
        if section["type"] == 1 and section["flags"] & 2 and first <= low < high <= first + section["size"]:
            start = section["off"] + low - first
            return image[start:start + high - low]
    raise ValueError(f"FMOD guard {low:#x}..{high:#x} is outside the verified ELF sections")


def write_adpcm_dispatch(out, guards):
    out.write("\n#ifdef BEN10_FMOD_ADPCM\n")
    for name, data in guards.items():
        out.write(f"static const uint8_t {name}[{len(data)}] =\n")
        for i in range(0, len(data), 64):
            out.write(f'    "{escaped_bytes(data[i:i + 64])}"\n')
        out.write(";\n")
    out.write('''
#include "ben10_fmod_adpcm.h"

static unsigned ben10_fmod_adpcm_step(spu_context* ctx, unsigned limit)
{
    static _Thread_local int tracing = -1;
    static _Thread_local unsigned logged;
    if (!limit) return 0;
    if (tracing < 0) {
        const char* setting = getenv("BEN10_FMOD_TIMING");
        tracing = setting && setting[0] == '1';
    }
    const uint32_t pc = ctx->pc;
    const unsigned shift = pc == 0x15068u ? 0 : 2;
    if (!tracing || ((logged >> shift) & 3u) == 3u)
        return ben10_fmod_adpcm_decode(ctx, limit);

    const uint32_t lr = ctx->gpr[0]._u32[0];
    uint32_t args[6];
    for (unsigned i = 0; i < 6; ++i) args[i] = ctx->gpr[3 + i]._u32[0];
    const unsigned done = ben10_fmod_adpcm_decode(ctx, limit);
    const unsigned bit = 1u << (shift + done);
    if (!(logged & bit)) {
        logged |= bit;
        fprintf(stderr, "[fmod-adpcm] %s pc=%#x lr=%#x input=%#x output=%#x src_offset=%u dst_offset=%u r5=%u r6=%u r7=%u r8=%u\\n",
                done ? "native" : "fallback", pc, lr, args[0], args[1], args[0] & 15,
                args[1] & 15, args[2], args[3], args[4], args[5]);
    }
    return done;
}
#endif
''')


def generate(boot, output, parse_elf, disassemble_spu, translate):
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("w", encoding="ascii", newline="\n") as out:
        out.write("/* Generated for this build from the local PPU ELF. */\n"
                  "typedef unsigned (*fmod_block_fn)(spu_context*, unsigned);\n")
        tables, adpcm_guards = [], {}
        for image_name, offset, size, relocation, digest in IMAGES:
            image = boot[offset:offset + size]
            if hashlib.sha256(image).hexdigest() != digest:
                continue
            blocks = {}
            sections = parse_elf(image)["shs"]
            for name, low, high in ADPCM_GUARDS.get(image_name, ()):
                adpcm_guards[name] = guard_data(sections, image, relocation, low, high)
            for section in sections:
                if section["type"] != 1 or not section["flags"] & 4 or section["size"] < 16:
                    continue
                start = section["off"]
                instructions = disassemble_spu(image[start:start + section["size"]],
                                               section["addr"] + relocation)
                for block in partition(instructions):
                    if len(block) >= 4:
                        address = block[0].addr
                        name = f"fmod_{image_name}_{address:x}"
                        write_block(out, name, block, translate)
                        blocks[address] = name
            if not blocks:
                continue
            start, end = min(blocks), max(blocks) + 4
            table = f"fmod_{image_name}_blocks"
            out.write(f"\nstatic const fmod_block_fn {table}[] = {{\n")
            for address, name in sorted(blocks.items()):
                out.write(f"    [{(address - start) // 4}] = {name},\n")
            out.write("};\n")
            tables.append((table, start, end))
            print(f"FMOD {image_name}: {len(blocks)} verified block starts")
        have_adpcm = bool(adpcm_guards)
        if have_adpcm:
            write_adpcm_dispatch(out, adpcm_guards)
        out.write("\nstatic unsigned ben10_fmod_block(spu_context* ctx, unsigned limit)\n{\n")
        if tables:
            out.write("    const uint32_t pc = ctx->pc;\n")
        if have_adpcm:
            out.write("#ifdef BEN10_FMOD_ADPCM\n"
                      "    if ((pc == 0x15068 || pc == 0x15680) && ben10_fmod_adpcm_step(ctx, limit))\n"
                      "        return 1;\n"
                      "#endif\n")
        for table, start, end in tables:
            out.write(f"    if (pc >= {start:#x} && pc < {end:#x}) {{\n"
                      f"        fmod_block_fn run = {table}[(pc - {start:#x}) >> 2];\n"
                      "        if (run) {\n"
                      "            const unsigned done = run(ctx, limit);\n"
                      "            if (done) return done;\n"
                      "        }\n"
                      "    }\n")
        out.write("    return 0;\n}\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("eboot", type=Path)
    parser.add_argument("sdk_tools", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.sdk_tools))
    from find_spu_functions import parse_elf
    from spu_disasm import disassemble_spu
    from spu_lifter import LiftedFunction, SPULifter

    lifter = SPULifter()
    function = LiftedFunction()

    def translate(instruction):
        statement = lifter._translate(instruction, function)
        if lifter.unsupported:
            raise ValueError(f"unsupported FMOD instruction at {instruction.addr:#x}")
        return statement

    generate(args.eboot.read_bytes(), args.output, parse_elf, disassemble_spu, translate)


if __name__ == "__main__":
    main()
