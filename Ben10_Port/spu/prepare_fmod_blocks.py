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


def generate(boot, output, parse_elf, disassemble_spu, translate):
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("w", encoding="ascii", newline="\n") as out:
        out.write("/* Generated for this build from the local PPU ELF. */\n"
                  "typedef unsigned (*fmod_block_fn)(spu_context*, unsigned);\n")
        tables = []
        for image_name, offset, size, relocation, digest in IMAGES:
            image = boot[offset:offset + size]
            if hashlib.sha256(image).hexdigest() != digest:
                continue
            blocks = {}
            for section in parse_elf(image)["shs"]:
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
        out.write("\nstatic unsigned ben10_fmod_block(spu_context* ctx, unsigned limit)\n{\n")
        if tables:
            out.write("    const uint32_t pc = ctx->pc;\n")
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
