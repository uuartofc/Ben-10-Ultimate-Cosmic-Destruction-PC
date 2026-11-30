"""Lift the game's matrix SPURS job from the local, decrypted Ben 10 ELF."""

import argparse
import json
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace


JOB_ADDRESS = 0x007AA780
JOB_SIZE = 0x9EC0
JOB_FINGERPRINT = 0x9C5F04DC2D09D696
# Skip the CRT metadata. Literal data starts at 0x3030 after the final return.
CODE_RANGES = ((0, 0x20), (0x60, 0x3030))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("eboot", type=Path)
    parser.add_argument("sdk_tools", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--avx2-output", type=Path)
    args = parser.parse_args()

    sys.path.insert(0, str(args.sdk_tools))
    from build_spu_workloads import fnv1a64, write_registry
    from elf_parser import ELFFile
    from find_spu_functions import detect_functions
    from wrap_spu_elf import wrap

    elf = ELFFile(str(args.eboot))
    elf.load()
    segment = next((segment for segment in elf.program_headers
                    if segment.p_vaddr <= JOB_ADDRESS
                    and JOB_ADDRESS + JOB_SIZE <= segment.p_vaddr + segment.p_filesz), None)
    if segment is None:
        parser.error("the ELF does not contain the expected matrix workload segment")

    offset = segment.p_offset + JOB_ADDRESS - segment.p_vaddr
    code = elf.raw_data[offset:offset + JOB_SIZE]
    if len(code) != JOB_SIZE or fnv1a64(code) != JOB_FINGERPRINT:
        parser.error("the ELF does not match the Ben 10 matrix workload for this port")

    output = args.output
    images = output / "images"
    image = images / "ben10_matrix_job.elf"
    binary = output / "ben10_matrix_job.bin"
    bounds_file = output / "matrix_job_functions.json"
    lifted = output / "lifted"
    images.mkdir(parents=True, exist_ok=True)
    binary.write_bytes(code)
    wrapped = wrap(code, base=0, entry=0)
    image.write_bytes(wrapped)

    bounds, _ = detect_functions(wrapped, verbose=False)
    functions = [{"start": start, "end": min(end, code_end)}
                 for start, end in bounds for code_start, code_end in CODE_RANGES
                 if code_start <= start < code_end]
    bounds_file.write_text(json.dumps(functions, indent=2) + "\n", encoding="utf-8")

    lift = [sys.executable, str(args.sdk_tools / "spu_lifter.py"), str(binary),
            "--base", "0", "--functions", str(bounds_file)]
    variants = [("ben10_matrix_job", lifted / "ben10_matrix_job", output)]
    if args.avx2_output:
        variants.append(("ben10_matrix_job_avx2", args.avx2_output, args.avx2_output))
    for name, lift_dir, registry_dir in variants:
        prefix = name + "_"
        subprocess.run(lift + ["--symbol-prefix", prefix, "--output", str(lift_dir)], check=True)
        options = SimpleNamespace(out=str(registry_dir / f"{name}_register.c"),
                                  title="Ben 10 Cosmic Destruction matrix job",
                                  register_fn=f"{name}_register_all", constructor=False)
        write_registry(options, [(image.stem, prefix, fnv1a64(wrapped), 0)],
                       {image.stem: JOB_FINGERPRINT})


if __name__ == "__main__":
    main()
